/* Copyright 2026 Qore Technologies, s.r.o.; SPDX-License-Identifier: MIT */
/* Test interposer for svg-child.qtest: one function that gets memory fails once in the program qore-cairo-svg.

   NO_MEMORY_FUNCTION names the function, and NO_MEMORY_CALL the call that fails, where 1 is the first one.  The program
   has functions with the same names, which call these.

   OPEN_DESCRIPTORS names a file: then the program has no close_range(), as with an older kernel, and starts with open
   descriptors, one of them above its limit.  When the program changes its directory, which it does after it has closed
   them, the file gets the number of those that are left.
*/
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

/* returns 1 if this is the call that fails */
static int fails(const char* name) {
    static long calls;
    const char* function = getenv("NO_MEMORY_FUNCTION");
    const char* call = getenv("NO_MEMORY_CALL");
    if (!function || !call || strcmp(function, name)
            || __atomic_add_fetch(&calls, 1, __ATOMIC_RELAXED) != atol(call)) {
        return 0;
    }
    errno = ENOMEM;
    return 1;
}

void* malloc(size_t size) {
    void* (*next)(size_t) = (void* (*)(size_t))dlsym(RTLD_NEXT, "malloc");
    return fails("malloc") ? NULL : next(size);
}

void* calloc(size_t count, size_t size) {
    void* (*next)(size_t, size_t) = (void* (*)(size_t, size_t))dlsym(RTLD_NEXT, "calloc");
    return fails("calloc") ? NULL : next(count, size);
}

void* realloc(void* p, size_t size) {
    void* (*next)(void*, size_t) = (void* (*)(void*, size_t))dlsym(RTLD_NEXT, "realloc");
    return size && fails("realloc") ? NULL : next(p, size);
}

void* mmap(void* addr, size_t size, int prot, int flags, int fd, off_t offset) {
    void* (*next)(void*, size_t, int, int, int, off_t)
        = (void* (*)(void*, size_t, int, int, int, off_t))dlsym(RTLD_NEXT, "mmap");
    return fails("mmap") ? MAP_FAILED : next(addr, size, prot, flags, fd, offset);
}

#ifdef __GLIBC__
void* mmap64(void* addr, size_t size, int prot, int flags, int fd, off64_t offset) {
    void* (*next)(void*, size_t, int, int, int, off64_t)
        = (void* (*)(void*, size_t, int, int, int, off64_t))dlsym(RTLD_NEXT, "mmap64");
    return fails("mmap") ? MAP_FAILED : next(addr, size, prot, flags, fd, offset);
}
#endif

enum { HighDescriptor = 300 };

__attribute__((constructor)) static void open_descriptors(void) {
    struct rlimit rl;
    if (!getenv("OPEN_DESCRIPTORS") || getrlimit(RLIMIT_NOFILE, &rl)) {
        return;
    }
    rl.rlim_cur = rl.rlim_max;
    int fd = open("/dev/zero", O_RDONLY);
    if (setrlimit(RLIMIT_NOFILE, &rl) || fd < 0 || dup2(fd, 9) < 0 || dup2(fd, HighDescriptor) < 0) {
        _exit(1);
    }
    rl.rlim_cur = 64;
    setrlimit(RLIMIT_NOFILE, &rl);
}

long syscall(long number, ...) {
    long a[6];
    va_list args;
    va_start(args, number);
    for (int i = 0; i < 6; ++i) {
        a[i] = va_arg(args, long);
    }
    va_end(args);
#ifdef SYS_close_range
    if (number == SYS_close_range && getenv("OPEN_DESCRIPTORS")) {
        errno = ENOSYS;
        return -1;
    }
#endif
    long (*next)(long, ...) = (long (*)(long, ...))dlsym(RTLD_NEXT, "syscall");
    return next(number, a[0], a[1], a[2], a[3], a[4], a[5]);
}

int chdir(const char* path) {
    const char* file = getenv("OPEN_DESCRIPTORS");
    if (file) {
        int left = 0;
        for (int fd = 3; fd <= HighDescriptor; ++fd) {
            left += fcntl(fd, F_GETFD) >= 0;
        }
        FILE* f = fopen(file, "w");
        if (f) {
            fprintf(f, "%d", left);
            fclose(f);
        }
    }
    int (*next)(const char*) = (int (*)(const char*))dlsym(RTLD_NEXT, "chdir");
    return next(path);
}
