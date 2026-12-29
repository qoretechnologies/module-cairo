/* Copyright 2026 Qore Technologies, s.r.o.; SPDX-License-Identifier: MIT */
/* Test interposer for svg-child.qtest: one function that gets memory fails once in the program qore-cairo-svg.

   NO_MEMORY_FUNCTION names the function, and NO_MEMORY_CALL the call that fails, where 1 is the first one.  The program
   has functions with the same names, which call these.
*/
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>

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
