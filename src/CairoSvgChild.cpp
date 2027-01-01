/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgChild.cpp runs a request about an SVG document in a process of its own */
/*
    Qore cairo module

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#include "CairoSvgChild.h"

#ifdef QORE_CAIRO_SVG_CHILD

#include <qore/QoreCondition.h>
#include <qore/QoreForkHandler.h>
#include <qore/QoreSandboxManager.h>
#include <qore/SystemEnvironment.h>
#include <qore/qore_thread.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
//! The longest time for a request in milliseconds, also for the wait until it can start
constexpr int64 CairoSvgTimeout = 30000;

//! The programs that can run at the same time for one sandbox
constexpr unsigned CairoSvgSandboxPrograms = 2;

const char* const what = "the SVG document";

//! The path of the program, or empty
std::string program;

//! The time that is left for a request
class Deadline {
public:
    //! Returns the number of milliseconds, at least 0
    int left() const {
        int64 ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now())
            .count();
        return static_cast<int>(std::max<int64>(ms, 0));
    }

    static int raise(ExceptionSink* xsink) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "the SVG document was not finished within " QLLD " seconds",
            CairoSvgTimeout / 1000);
        return -1;
    }

private:
    std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(CairoSvgTimeout);
};

//! For the numbers of programs
QoreThreadLock places_lock;
QoreCondition places_free;
unsigned places_used = 0;
//! By the numbers of qore_sandbox_member_ids()
std::map<uint64_t, unsigned> sandbox_places;

//! Held while a program is started, so that no fork() of another thread copies the end of the socket that is for it:
//! the end of an answer would not be seen as long as such a process runs
QoreThreadLock start_lock;

QoreForkHandlerRegistration* places_handler = nullptr;
QoreForkHandlerRegistration* start_handler = nullptr;

//! In a child process after fork(): the threads that hold places or wait for them are not there
void fork_child_places(void* lock) {
    new (&places_free) QoreCondition;
    places_used = 0;
    sandbox_places.clear();
    qore_fork_child_thread_lock(lock);
}

//! Returns the number of CPUs that this process can use
unsigned get_cpus() {
    cpu_set_t set;
    CPU_ZERO(&set);
    int rv = sched_getaffinity(getpid(), sizeof(set), &set) ? 0 : CPU_COUNT(&set);
    // there can be more CPUs than fit in the set
    return rv > 0 ? static_cast<unsigned>(rv) : std::max(std::thread::hardware_concurrency(), 1u);
}

//! The place of a program among those that can run at the same time
class Place {
public:
    //! Waits for a place, for each sandbox with one of the numbers
    Place(std::vector<uint64_t>&& sandboxes, const Deadline& deadline, ExceptionSink* xsink)
            : sandboxes(std::move(sandboxes)) {
        static const unsigned max = get_cpus();
        AutoLocker al(places_lock);
        while (places_used >= max || isFull()) {
            // a wait of 0 ms would have no end
            int ms = deadline.left();
            if (!ms) {
                Deadline::raise(xsink);
                return;
            }
            if (places_free.waitWithInterrupt(places_lock, ms, xsink) == QORE_COND_RESULT_INTERRUPTED) {
                return;
            }
        }
        size_t done = 0;
        try {
            for (; done < this->sandboxes.size(); ++done) {
                ++sandbox_places[this->sandboxes[done]];
            }
        } catch (...) {
            release(done);
            throw;
        }
        ++places_used;
        taken = true;
    }

    ~Place() {
        if (taken) {
            AutoLocker al(places_lock);
            --places_used;
            release(sandboxes.size());
            // the next one can be waiting for its sandbox, so all of them look
            places_free.broadcast();
        }
    }

    Place(const Place&) = delete;
    Place& operator=(const Place&) = delete;

    explicit operator bool() const {
        return taken;
    }

private:
    std::vector<uint64_t> sandboxes;
    bool taken = false;

    //! Returns true if one of the sandboxes has all of its programs
    bool isFull() const {
        return std::any_of(sandboxes.begin(), sandboxes.end(), [](uint64_t id) {
            auto i = sandbox_places.find(id);
            return i != sandbox_places.end() && i->second >= CairoSvgSandboxPrograms;
        });
    }

    //! Gives back the places of the first sandboxes
    void release(size_t count) {
        for (size_t n = 0; n < count; ++n) {
            auto i = sandbox_places.find(sandboxes[n]);
            if (!--i->second) {
                sandbox_places.erase(i);
            }
        }
    }
};

//! The variables that the program gets: for the fonts and the locale
std::vector<std::string> get_environment() {
    std::vector<std::string> rv;
    for (const char* name : {"HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "FONTCONFIG_FILE",
        "FONTCONFIG_PATH", "FONTCONFIG_SYSROOT", "LANG", "LC_ALL", "LC_CTYPE"}) {
        std::unique_ptr<QoreString> value(SystemEnvironment::get(name));
        if (value) {
            rv.push_back(std::string(name) + "=" + value->c_str());
        }
    }
    return rv;
}

//! A running program
class Program {
public:
    Program() = default;

    ~Program() {
        end();
    }

    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;

    int start(ExceptionSink* xsink) {
        if (program.empty()) {
            return raiseStart(ENOENT, xsink);
        }
        int rc = connectAndSpawn();
        return rc ? raiseStart(rc, xsink) : 0;
    }

    int getDescriptor() const {
        return fd;
    }

    //! Ends the program if it still runs, and returns its status, or -1 if it is not known
    /** The kernel sets the status before it closes the descriptors of a process that ends, so a program that has ended
        on its own keeps its status here.
    */
    int end() {
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
        int status = -1;
        if (pid > 0) {
            // another part of the process can have collected it, although it is not its child: then there is no process
            // with this ID, or another one
            pid_t rc = waitpid(pid, &status, WNOHANG);
            if (!rc) {
                kill(pid, SIGKILL);
                do {
                    rc = waitpid(pid, &status, 0);
                } while (rc < 0 && errno == EINTR);
            }
            if (rc != pid) {
                status = -1;
            }
            pid = 0;
        }
        return status;
    }

private:
    pid_t pid = 0;
    int fd = -1;

    static int raiseStart(int err, ExceptionSink* xsink) {
        xsink->raiseErrnoException("CAIRO-ERROR", err, "SVG documents cannot be used here: the program qore-cairo-svg "
            "of the cairo module cannot be started");
        return -1;
    }

    int connectAndSpawn() {
        AutoLocker al(start_lock);
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds)) {
            return errno;
        }
        ON_BLOCK_EXIT(close, fds[1]);
        fd = fds[0];
        return fcntl(fd, F_SETFL, O_NONBLOCK) ? errno : spawn(fds[1]);
    }

    //! Starts the program with the given socket; returns 0 or an error code
    int spawn(int socket) {
        std::vector<std::string> variables = get_environment();
        std::vector<char*> env;
        for (std::string& i : variables) {
            env.push_back(&i[0]);
        }
        env.push_back(nullptr);
        char name[] = "qore-cairo-svg";
        char* const argv[] = {name, nullptr};

        posix_spawn_file_actions_t actions;
        if (int rc = posix_spawn_file_actions_init(&actions)) {
            return rc;
        }
        ON_BLOCK_EXIT(posix_spawn_file_actions_destroy, &actions);
        posix_spawnattr_t attr;
        if (int rc = posix_spawnattr_init(&attr)) {
            return rc;
        }
        ON_BLOCK_EXIT(posix_spawnattr_destroy, &attr);

        // no signal is blocked, and each one has its default action
        sigset_t none, all;
        sigemptyset(&none);
        sigfillset(&all);
        sigdelset(&all, SIGKILL);
        sigdelset(&all, SIGSTOP);
        int rc = posix_spawnattr_setsigmask(&attr, &none);
        if (!rc) {
            rc = posix_spawnattr_setsigdefault(&attr, &all);
        }
        if (!rc) {
            rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        }
        // the program closes all other descriptors itself, before it reads anything
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&actions, socket, STDIN_FILENO);
        }
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&actions, STDIN_FILENO, STDOUT_FILENO);
        }
        if (!rc) {
            rc = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        }
        if (!rc) {
            rc = posix_spawn(&pid, program.c_str(), &actions, &attr, argv, env.data());
            if (rc) {
                pid = 0;
            }
        }
        return rc;
    }
};

//! Waits until something can be read or written; returns the events, or -1 if an exception was raised
int wait_for(int fd, short events, const Deadline& deadline, ExceptionSink* xsink) {
    while (true) {
        struct pollfd pfd = {fd, events, 0};
        int rc = qore_cancellable_poll(&pfd, 1, deadline.left(), xsink, what);
        if (rc == QORE_POLL_CANCELLED || *xsink) {
            return -1;
        }
        if (rc > 0) {
            return pfd.revents;
        }
        if (!rc) {
            return Deadline::raise(xsink);
        }
        if (errno != EINTR) {
            xsink->raiseErrnoException("CAIRO-ERROR", errno, "error while waiting for the SVG document");
            return -1;
        }
    }
}

//! Sends data; a program that has ended is noticed when its answer is read
int send_all(int fd, const void* data, size_t size, const Deadline& deadline, ExceptionSink* xsink) {
    const char* p = static_cast<const char*>(data);
    while (size) {
        ssize_t rc = send(fd, p, size, MSG_NOSIGNAL);
        if (rc > 0) {
            p += rc;
            size -= static_cast<size_t>(rc);
        } else if (rc < 0 && errno == EAGAIN) {
            if (wait_for(fd, POLLOUT, deadline, xsink) < 0) {
                return -1;
            }
        } else if (errno != EINTR) {
            return 0;
        }
    }
    return 0;
}

//! Reads up to the given number of bytes; it is fewer only if the program has ended; returns -1 for an exception
ssize_t receive(int fd, void* data, size_t size, const Deadline& deadline, ExceptionSink* xsink) {
    char* p = static_cast<char*>(data);
    size_t done = 0;
    while (done < size) {
        ssize_t rc = recv(fd, p + done, size - done, 0);
        if (rc > 0) {
            done += static_cast<size_t>(rc);
        } else if (rc < 0 && errno == EAGAIN) {
            if (wait_for(fd, POLLIN, deadline, xsink) < 0) {
                return -1;
            }
        } else if (!rc || errno != EINTR) {
            break;
        }
    }
    return static_cast<ssize_t>(done);
}

int raise_status(uint32_t status, uint64_t memory, ExceptionSink* xsink) {
    switch (status) {
        case CSS_REQUEST:
        case CSS_LIMITS:
            xsink->raiseException("CAIRO-ERROR", "SVG documents cannot be used here: the program qore-cairo-svg does "
                "not fit to the cairo module");
            break;
        case CSS_DOCUMENT:
            xsink->raiseException("CAIRO-ERROR", "failed to load SVG: the document cannot be read");
            break;
        case CSS_DRAW:
            xsink->raiseException("CAIRO-ERROR", "failed to render SVG: the document cannot be drawn");
            break;
        case CSS_FENCE:
            xsink->raiseException("CAIRO-LIMIT-ERROR", "SVG documents cannot be used here if a sandbox governs the "
                "calling code: the system does not offer Landlock, which keeps them from the files of this process");
            break;
        default:
            xsink->raiseException("CAIRO-LIMIT-ERROR", "the SVG document cannot be used: it needs more than " QLLD
                " MB of memory, or cannot be drawn completely", static_cast<int64>(memory / (1024 * 1024)));
            break;
    }
    return -1;
}

int raise_end(int status, uint64_t memory, ExceptionSink* xsink) {
    if (status != -1 && WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "the SVG document cannot be used: it needs more than %u seconds",
            static_cast<unsigned>(CairoSvgSeconds));
        return -1;
    }
    if (status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        return raise_status(CSS_REQUEST, memory, xsink);
    }
    return raise_status(CSS_MEMORY, memory, xsink);
}
} // namespace

void CairoSvgChild::init() {
    places_handler = qore_register_fork_handler(QFR_MODULE_CANCELLABLE, "cairo_svg_places",
        qore_fork_prepare_thread_lock, qore_fork_parent_thread_lock, fork_child_places, &places_lock);
    start_handler = qore_register_fork_handler(QFR_MODULE_LEAF, "cairo_svg_start", qore_fork_prepare_thread_lock,
        qore_fork_parent_thread_lock, qore_fork_child_thread_lock, &start_lock);
    Dl_info info;
    if (!dladdr(reinterpret_cast<const void*>(&CairoSvgChild::init), &info) || !info.dli_fname) {
        return;
    }
    // the path can be relative, and the working directory can change
    if (char* path = realpath(info.dli_fname, nullptr)) {
        ON_BLOCK_EXIT(free, path);
        program = path;
        program.replace(program.rfind('/') + 1, std::string::npos, "qore-cairo-svg");
    }
}

void CairoSvgChild::del() {
    qore_unregister_fork_handler(start_handler);
    qore_unregister_fork_handler(places_handler);
    start_handler = places_handler = nullptr;
}

uint32_t CairoSvgChild::getFences(ExceptionSink* xsink) {
    CairoSvgRequest request = {};
    request.operation = CSO_FENCES;
    double values[4];
    uint32_t rv = 0;
    return run(request, nullptr, 0, values, nullptr, xsink, &rv) ? 0 : rv;
}

int CairoSvgChild::run(CairoSvgRequest& request, const void* document, size_t size, double (&values)[4],
        unsigned char* pixels, ExceptionSink* xsink, uint32_t* fences) {
    if (qore_check_cancel(xsink, what)) {
        return -1;
    }
    if ((!size && request.operation != CSO_FENCES) || size > CairoMaxSvgSize) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "an SVG document can have up to " QLLD " bytes, and this one has "
            QLLD, static_cast<int64>(CairoMaxSvgSize), static_cast<int64>(size));
        return -1;
    }
    QoreSandboxManagerHelper sandbox(QoreSandboxManagerHelper::All);
    uint64_t memory = CairoSvgMemory;
    if (sandbox) {
        int64 limit = sandbox->getMemoryLimit();
        if (limit > 0) {
            memory = std::min(memory, static_cast<uint64_t>(limit));
        }
        if (memory < CairoMinSvgMemory) {
            xsink->raiseException("CAIRO-LIMIT-ERROR", "SVG documents need a memory limit of at least " QLLD " MB, and "
                "the sandbox allows " QLLD, static_cast<int64>(CairoMinSvgMemory / (1024 * 1024)),
                limit / (1024 * 1024));
            return -1;
        }
    }
    request.magic = CairoSvgMagic;
    memset(request.version, 0, sizeof(request.version));
    strncpy(request.version, QORE_CAIRO_VERSION, sizeof(request.version) - 1);
    request.document_size = size;
    request.memory = memory;
    request.caller = static_cast<int32_t>(getpid());

    uint64_t image_size = request.operation == CSO_DRAW
        ? static_cast<uint64_t>(request.image_width) * static_cast<uint64_t>(request.image_height) * 4 : 0;
    try {
        Deadline deadline;
        Place place(qore_sandbox_member_ids(), deadline, xsink);
        if (!place) {
            return -1;
        }
        Program child;
        if (child.start(xsink)) {
            return -1;
        }
        int fd = child.getDescriptor();
        if (send_all(fd, &request, sizeof(request), deadline, xsink)
                || send_all(fd, document, size, deadline, xsink)) {
            return -1;
        }
        CairoSvgAnswer answer;
        ssize_t rc = receive(fd, &answer, sizeof(answer), deadline, xsink);
        if (rc < 0) {
            return -1;
        }
        if (rc != static_cast<ssize_t>(sizeof(answer))) {
            return raise_end(child.end(), memory, xsink);
        }
        if (answer.magic != CairoSvgMagic || memcmp(answer.version, request.version, sizeof(answer.version))) {
            return raise_status(CSS_REQUEST, memory, xsink);
        }
        if (answer.status != CSS_OK) {
            return raise_status(answer.status, memory, xsink);
        }
        // no answer counts from a program that could open other files
        if (answer.image_size != image_size || !(answer.fences & CSF_FILES)
                || !std::all_of(answer.values, answer.values + 4, [](double v) { return std::isfinite(v); })) {
            return raise_status(CSS_REQUEST, memory, xsink);
        }
        if (image_size) {
            rc = receive(fd, pixels, image_size, deadline, xsink);
            if (rc < 0) {
                return -1;
            }
        }
        // the answer counts only if it is complete, and nothing comes after it
        char more;
        ssize_t last = !image_size || static_cast<uint64_t>(rc) == image_size
            ? receive(fd, &more, 1, deadline, xsink) : 0;
        if (last < 0) {
            return -1;
        }
        int status = child.end();
        if ((image_size && static_cast<uint64_t>(rc) != image_size) || last
                || (status != -1 && (!WIFEXITED(status) || WEXITSTATUS(status)))) {
            return raise_end(status, memory, xsink);
        }
        std::copy_n(answer.values, 4, values);
        if (fences) {
            *fences = answer.fences;
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "there is not enough memory for the SVG document");
        return -1;
    }
    return 0;
}

#endif
