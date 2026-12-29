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
#include <signal.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <netinet/in.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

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
//! The system calls that fail: a document needs no socket, no other program and no other process
/** io_uring_setup() is one of them as its requests do not pass this filter.
*/
const uint32_t refused_calls[] = {
    __NR_socket, __NR_connect, __NR_execve, __NR_execveat, __NR_kill, __NR_tkill, __NR_rt_sigqueueinfo,
    __NR_rt_tgsigqueueinfo, __NR_ptrace, __NR_process_vm_readv, __NR_process_vm_writev, __NR_unshare, __NR_setns,
    424 /* pidfd_send_signal */, 425 /* io_uring_setup */, 434 /* pidfd_open */, 438 /* pidfd_getfd */,
};

//! Those that fail for another process: the argument with its ID can be the own one, or 0
const uint32_t own_calls[] = {__NR_tgkill, __NR_prlimit64};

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
    for (uint32_t call : own_calls) {
        // the kernel takes the lower half of the argument as the ID
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 5));
        code.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(getpid()), 2, 0));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, refuse));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    sock_fprog prog = {static_cast<unsigned short>(code.size()), code.data()};
    return !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
}
#else
bool set_calls() {
    return false;
}
#endif

//! Returns true if the file cannot be opened because the program has no right to
bool refuses(const std::string& path) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        close(fd);
        return false;
    }
    return errno == EACCES;
}

//! Returns true if a call failed with the given error
bool failed(long rc, int err) {
    return rc < 0 && errno == err;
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
    if ((fences & CSF_FILES) && !(refuses("/") && refuses("/proc/self/environ") && refuses(parent + "/environ")
            && refuses(parent + "/mem") && refuses("/etc/hosts"))) {
        fences &= ~CSF_FILES;
    }
    if (fences & CSF_CALLS) {
        char* const none[] = {nullptr};
        struct rlimit rl;
        if (!(failed(socket(AF_INET, SOCK_STREAM, 0), EPERM) && failed(connect(-1, nullptr, 0), EPERM)
                && failed(execve("/nonexistent", none, none), EPERM) && failed(kill(getppid(), 0), EPERM)
                && failed(syscall(SYS_tgkill, getppid(), getppid(), 0), EPERM)
                && !syscall(SYS_tgkill, getpid(), getpid(), 0)
                && failed(syscall(SYS_ptrace, 16 /* PTRACE_ATTACH */, getppid(), 0, 0), EPERM)
                && failed(prlimit(getppid(), RLIMIT_CORE, nullptr, &rl), EPERM)
                && !prlimit(0, RLIMIT_CORE, nullptr, &rl))) {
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
            if (!failed(connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)), EACCES)) {
                fences &= ~CSF_NETWORK;
            }
            close(fd);
        }
    }
    return fences;
}
