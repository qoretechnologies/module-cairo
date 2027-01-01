/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgMemory.cpp ends the program qore-cairo-svg if it gets no memory */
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

/** The libraries that read and draw a document often go on without a part of it if they get no memory, for example
    without a font, and not all of them report that.  All of them use the functions below in place of those of the C
    library, which are called here; if one of them gets no memory, the program ends at once.

    What the C library takes from the kernel for itself is not seen here; malloc() fails then, or its caller gets
    another error.
*/

// both mmap() and mmap64() are defined below: mmap() must not be another name of mmap64() here
#undef _FILE_OFFSET_BITS
#undef _TIME_BITS

#include "CairoSvgMemory.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/types.h>

#include <atomic>

#ifdef __GLIBC__
#define CAIRO_SVG_NOEXCEPT noexcept
#else
#define CAIRO_SVG_NOEXCEPT
#endif

namespace {
//! The function of the C library with the same name as one of those below
/** It is needed before the constructors of the program have run, so this object must not have one that runs then.
*/
template<typename Function>
class NextFunction {
public:
    constexpr explicit NextFunction(const char* name) : name(name) {
    }

    Function get() {
        // each thread that finds none here gets the same address
        Function rv = function.load(std::memory_order_acquire);
        if (!rv) {
            rv = reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
            if (!rv) {
                cairo_svg_no_memory();
            }
            function.store(rv, std::memory_order_release);
        }
        return rv;
    }

private:
    const char* name;
    std::atomic<Function> function{nullptr};
};

NextFunction<void* (*)(size_t)> next_malloc("malloc");
NextFunction<void* (*)(size_t, size_t)> next_calloc("calloc");
NextFunction<void* (*)(void*, size_t)> next_realloc("realloc");
NextFunction<void* (*)(size_t, size_t)> next_aligned_alloc("aligned_alloc");
NextFunction<int (*)(void**, size_t, size_t)> next_posix_memalign("posix_memalign");
NextFunction<void* (*)(void*, size_t, int, int, int, off_t)> next_mmap("mmap");
#ifdef __GLIBC__
NextFunction<void* (*)(void*, size_t, int, int, int, off64_t)> next_mmap64("mmap64");
#endif

//! Returns the address, or ends the program if there is none for a reason other than an argument that is not valid
void* check(void* p) {
    if (!p && errno != EINVAL) {
        cairo_svg_no_memory();
    }
    return p;
}

//! The same for the address of a mapping
void* check_mapping(void* p) {
    if (p == MAP_FAILED && errno == ENOMEM) {
        cairo_svg_no_memory();
    }
    return p;
}
} // namespace

extern "C" {
void* malloc(size_t size) CAIRO_SVG_NOEXCEPT {
    return check(next_malloc.get()(size));
}

void* calloc(size_t count, size_t size) CAIRO_SVG_NOEXCEPT {
    return check(next_calloc.get()(count, size));
}

void* realloc(void* p, size_t size) CAIRO_SVG_NOEXCEPT {
    void* rv = next_realloc.get()(p, size);
    // the memory can have been freed if the size is 0
    return size ? check(rv) : rv;
}

void* reallocarray(void* p, size_t count, size_t size) CAIRO_SVG_NOEXCEPT {
    size_t bytes;
    if (__builtin_mul_overflow(count, size, &bytes)) {
        cairo_svg_no_memory();
    }
    return realloc(p, bytes);
}

void* aligned_alloc(size_t alignment, size_t size) CAIRO_SVG_NOEXCEPT {
    return check(next_aligned_alloc.get()(alignment, size));
}

void* memalign(size_t alignment, size_t size) CAIRO_SVG_NOEXCEPT {
    return aligned_alloc(alignment, size);
}

int posix_memalign(void** p, size_t alignment, size_t size) CAIRO_SVG_NOEXCEPT {
    int rc = next_posix_memalign.get()(p, alignment, size);
    if (rc == ENOMEM) {
        cairo_svg_no_memory();
    }
    return rc;
}

// fonts and what fontconfig knows about them are mapped
void* mmap(void* addr, size_t size, int prot, int flags, int fd, off_t offset) CAIRO_SVG_NOEXCEPT {
    return check_mapping(next_mmap.get()(addr, size, prot, flags, fd, offset));
}

#ifdef __GLIBC__
// off_t can have 32 bits
void* mmap64(void* addr, size_t size, int prot, int flags, int fd, off64_t offset) CAIRO_SVG_NOEXCEPT {
    return check_mapping(next_mmap64.get()(addr, size, prot, flags, fd, offset));
}
#endif
}
