/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgFences.cpp what the program qore-cairo-svg gives up before it reads a document */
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

#include "CairoSvgFences.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <netinet/in.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <iterator>

namespace {
// The numbers and structures of Landlock are written out here: the headers of the system can be older than its kernel.
// The numbers of these system calls are the same on all architectures with Landlock.
constexpr long SysCreateRuleset = 444;
constexpr long SysAddRule = 445;
constexpr long SysRestrictSelf = 446;
constexpr uint32_t CreateRulesetVersion = 1;
constexpr int RulePathBeneath = 1;

constexpr uint64_t AccessReadFile = 1ull << 2;
constexpr uint64_t AccessReadDir = 1ull << 3;

struct RulesetAttr {
    uint64_t handled_access_fs;
    uint64_t handled_access_net;
    uint64_t scoped;
};

struct __attribute__((packed)) PathBeneathAttr {
    uint64_t allowed_access;
    int32_t parent_fd;
};

#if defined(__x86_64__)
#define CAIRO_SVG_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && defined(__AARCH64EL__)
#define CAIRO_SVG_ARCH AUDIT_ARCH_AARCH64
#endif

#ifdef CAIRO_SVG_ARCH
//! The system calls that fail: a document needs none of them
/** Those with a number are missing in the headers of older systems; their numbers are the same on both architectures.
*/
constexpr uint32_t refused_calls[] = {
    // sockets
    __NR_socket, __NR_socketpair, __NR_connect,
    // other programs and processes
    __NR_execve, __NR_execveat, __NR_kill, __NR_tkill, __NR_rt_sigqueueinfo, __NR_rt_tgsigqueueinfo, __NR_ptrace,
    __NR_process_vm_readv, __NR_process_vm_writev, __NR_unshare, __NR_setns, 424 /* pidfd_send_signal */,
    434 /* pidfd_open */, 438 /* pidfd_getfd */, 440 /* process_madvise */, 448 /* process_mrelease */,
    // how other processes run
    __NR_setpriority, __NR_ioprio_set, __NR_sched_setaffinity, __NR_sched_setattr, __NR_sched_setparam,
    __NR_sched_setscheduler, __NR_migrate_pages, __NR_move_pages,
    // the size, the rights, the times and the attributes of files; Landlock does not know all of them
    __NR_truncate, __NR_fchmod, __NR_fchmodat, 452 /* fchmodat2 */, __NR_fchown, __NR_fchownat, __NR_utimensat,
    __NR_setxattr, __NR_lsetxattr, __NR_fsetxattr, __NR_removexattr, __NR_lremovexattr, __NR_fremovexattr,
    463 /* setxattrat */, 466 /* removexattrat */, 469 /* file_setattr */, __NR_ioctl,
    // what the processes of a user share
    __NR_shmget, __NR_shmat, __NR_shmctl, __NR_msgget, __NR_msgsnd, __NR_msgrcv, __NR_msgctl, __NR_semget, __NR_semop,
    __NR_semtimedop, __NR_semctl, __NR_mq_open, __NR_mq_unlink, __NR_add_key, __NR_request_key, __NR_keyctl,
    // programs in the kernel, what it measures, and page faults that a process handles itself
    __NR_bpf, __NR_perf_event_open, __NR_userfaultfd,
    // the requests of io_uring do not pass this filter
    425 /* io_uring_setup */,
#ifdef __x86_64__
    __NR_fork, __NR_vfork, __NR_chmod, __NR_chown, __NR_lchown, __NR_utime, __NR_utimes, __NR_futimesat,
#endif
};

#ifdef __x86_64__
constexpr bool refuses(uint32_t wanted) {
    for (uint32_t call : refused_calls) {
        if (call == wanted) {
            return true;
        }
    }
    return false;
}

// not tried when the program starts: if it was not refused, the new process would run on the stack of this one
static_assert(refuses(__NR_vfork), "vfork() must be refused");
#endif

//! It fails as if the kernel did not have it, as its arguments cannot be seen here; clone() is used instead
constexpr uint32_t SysClone3 = 435;

//! Those that fail for another process: the argument with its ID can be the own one, or 0
const uint32_t own_calls[] = {__NR_tgkill, __NR_prlimit64};

//! The commands of fcntl() that fail: they choose a process that gets a signal, and which one
/** Landlock knows this only from its version 6.
*/
const uint32_t refused_commands[] = {F_SETOWN, F_SETOWN_EX, F_SETSIG};

bool set_calls() {
    const uint32_t refuse = SECCOMP_RET_ERRNO | EPERM;
    std::vector<sock_filter> code = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, CAIRO_SVG_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, refuse),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
#ifdef __x86_64__
        // the numbers of the x32 ABI
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, refuse),
#endif
    };
    for (uint32_t call : refused_calls) {
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 1));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, refuse));
    }
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SysClone3, 0, 1));
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS));
    // only a new thread; the flags are the first argument on both architectures
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 0, 4));
    code.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])));
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 1, 0));
    code.push_back(BPF_STMT(BPF_RET | BPF_K, refuse));
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    for (uint32_t call : own_calls) {
        // the kernel takes the lower half of the argument as the ID
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 5));
        code.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(getpid()), 2, 0));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, refuse));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
    constexpr uint8_t commands = std::size(refused_commands);
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_fcntl, 0, commands + 3));
    // the kernel takes the lower half of the second argument as the command
    code.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[1])));
    for (uint8_t i = 0; i < commands; ++i) {
        // to the last statement of this block
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, refused_commands[i],
            static_cast<uint8_t>(commands - i), 0));
    }
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    code.push_back(BPF_STMT(BPF_RET | BPF_K, refuse));
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    sock_fprog prog = {static_cast<unsigned short>(code.size()), code.data()};
    return !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
}

//! Returns true if a call failed with the given error
bool failed(long rc, int err) {
    return rc < 0 && errno == err;
}

//! Returns true if a call that would make a new process fails with the given error
bool no_process(long rc, int err) {
    if (!rc) {
        // this is the new process
        _exit(0);
    }
    return failed(rc, err);
}

//! Tries the commands of fcntl() that must fail, and those that must not
bool test_commands() {
    int pair[2];
    struct f_owner_ex owner = {F_OWNER_PID, getpid()};
    int flags = fcntl(STDIN_FILENO, F_GETFD);
    // without a descriptor nothing is set if a command is not refused
    return failed(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair), EPERM)
        && failed(fcntl(-1, F_SETOWN, getpid()), EPERM) && failed(fcntl(-1, F_SETOWN_EX, &owner), EPERM)
        && failed(fcntl(-1, F_SETSIG, SIGIO), EPERM)
        // the kernel ignores the upper half of the command
        && failed(syscall(__NR_fcntl, -1L, (1L << 32) | F_SETOWN, static_cast<long>(getpid())), EPERM)
        && failed(fcntl(-1, F_GETFD), EBADF) && fcntl(STDIN_FILENO, F_GETFL) >= 0 && flags >= 0
        && !fcntl(STDIN_FILENO, F_SETFD, flags);
}

//! Tries all calls that must fail, and those that must not
bool test_calls() {
    // the arguments do nothing if a call is not refused
    for (uint32_t call : refused_calls) {
#ifdef __x86_64__
        if (call == __NR_vfork) {
            continue;
        }
#endif
        if (!no_process(syscall(call, -1L, -1L, -1L, -1L, -1L, -1L), EPERM)) {
            return false;
        }
    }
    // some of them once more by name, so that one that is missing in the list is noticed
    char* const none[] = {nullptr};
    const char* path = "/nonexistent";
    struct rlimit rl;
    return test_commands() && no_process(fork(), EPERM)
        && failed(chmod(path, 0600), EPERM) && failed(fchmod(-1, 0600), EPERM)
        && failed(chown(path, 0, 0), EPERM) && failed(fchown(-1, 0, 0), EPERM)
        && failed(utimensat(AT_FDCWD, path, nullptr, 0), EPERM)
        && failed(setxattr(path, "user.a", "", 0, 0), EPERM) && failed(removexattr(path, "user.a"), EPERM)
        && failed(truncate(path, 0), EPERM) && failed(setpriority(PRIO_PROCESS, getppid(), 20), EPERM)
        && failed(sched_setaffinity(getppid(), 0, nullptr), EPERM) && failed(shmget(IPC_PRIVATE, 0, 0), EPERM)
        && failed(socket(AF_INET, SOCK_STREAM, 0), EPERM) && failed(connect(-1, nullptr, 0), EPERM)
        && failed(syscall(__NR_perf_event_open, nullptr, 0, -1, -1, 0L), EPERM)
        && failed(syscall(__NR_userfaultfd, -1), EPERM)
        && failed(execve(path, none, none), EPERM) && failed(kill(getppid(), 0), EPERM)
#ifdef __x86_64__
        && no_process(syscall(__NR_fork), EPERM)
#endif
        && no_process(syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0), EPERM)
        && no_process(syscall(SysClone3, nullptr, 0), ENOSYS)
        // an invalid thread: it is not refused here
        && failed(syscall(__NR_clone, CLONE_THREAD, 0, 0, 0, 0), EINVAL)
        && failed(syscall(__NR_tgkill, getppid(), getppid(), 0), EPERM)
        && !syscall(__NR_tgkill, getpid(), getpid(), 0)
        && failed(prlimit(getppid(), RLIMIT_CORE, nullptr, &rl), EPERM) && !prlimit(0, RLIMIT_CORE, nullptr, &rl);
}
#else
bool set_calls() {
    return false;
}

bool test_calls() {
    return false;
}
#endif

//! Returns true if the file cannot be opened
/** This is also so if the system does not have the file, or does not show the process: that is no sign that the fence
    is missing.
*/
bool refuses(const std::string& path) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        close(fd);
        return false;
    }
    return errno == EACCES || errno == EPERM || errno == ENOENT;
}
} // namespace

CairoSvgFences::CairoSvgFences() {
    // libraries that are loaded when they are needed, and what belongs to them; also the targets of links to fonts
    for (const char* dir : {"/lib", "/lib64", "/usr/lib", "/usr/lib64", "/usr/share", "/etc/fonts", "/etc/ld.so.cache",
        "/etc/ld-musl-x86_64.path", "/etc/ld-musl-aarch64.path"}) {
        allow(dir);
    }
}

uint32_t CairoSvgFences::set() const {
    uint32_t rv = 0;
    long abi = syscall(SysCreateRuleset, nullptr, 0, CreateRulesetVersion);
    if (abi >= 1) {
        RulesetAttr attr = {};
        // each right that this version knows is handled, and so refused unless a rule gives it
        attr.handled_access_fs = (1ull << (abi >= 5 ? 16 : abi >= 3 ? 15 : abi >= 2 ? 14 : 13)) - 1;
        size_t size = sizeof(attr.handled_access_fs);
        if (abi >= 4) {
            attr.handled_access_net = 3;
            size += sizeof(attr.handled_access_net);
        }
        if (abi >= 6) {
            // abstract sockets, and signals to processes outside
            attr.scoped = 3;
            size += sizeof(attr.scoped);
        }
        int ruleset = static_cast<int>(syscall(SysCreateRuleset, &attr, size, 0));
        if (ruleset >= 0) {
            for (const std::string& dir : dirs) {
                int fd = open(dir.c_str(), O_PATH | O_CLOEXEC);
                // what does not exist needs no rule
                if (fd >= 0) {
                    PathBeneathAttr rule = {AccessReadFile | AccessReadDir, fd};
                    // a file has no right for directories
                    if (syscall(SysAddRule, ruleset, RulePathBeneath, &rule, 0) && errno == EINVAL) {
                        rule.allowed_access = AccessReadFile;
                        syscall(SysAddRule, ruleset, RulePathBeneath, &rule, 0);
                    }
                    close(fd);
                }
            }
            if (!syscall(SysRestrictSelf, ruleset, 0)) {
                rv |= CSF_FILES;
                if (abi >= 4) {
                    rv |= CSF_NETWORK;
                }
            }
            close(ruleset);
        }
    }
    if (set_calls()) {
        rv |= CSF_CALLS;
    }
    return rv;
}

uint32_t CairoSvgFences::test(uint32_t fences) {
    const std::string parent = "/proc/" + std::to_string(getppid());
    // the root directory exists on each system
    int root = open("/", O_RDONLY | O_CLOEXEC);
    if (root >= 0) {
        close(root);
        fences &= ~CSF_FILES;
    }
    if ((fences & CSF_FILES) && !(refuses("/proc/self/environ") && refuses(parent + "/environ")
            && refuses(parent + "/mem") && refuses("/etc/hosts"))) {
        fences &= ~CSF_FILES;
    }
    if (fences & CSF_CALLS) {
        if (!test_calls()) {
            fences &= ~CSF_CALLS;
        }
    } else if (fences & CSF_NETWORK) {
        // with the other fence there is no socket to try it with
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd >= 0) {
            struct sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(9);
            if (!connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) || errno != EACCES) {
                fences &= ~CSF_NETWORK;
            }
            close(fd);
        }
    }
    return fences;
}
