/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file qore-cairo-svg.cpp reads, measures and draws one SVG document for the cairo module */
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

/** This program reads one request from its standard input and writes one answer to it, which is a socket.  See
    CairoSvgProtocol.h for both, and CairoSvgChild.h for the caller.

    The document can be made to do harm, so the program limits itself before it reads one: its CPU time, its memory,
    what it can open (see CairoSvgFences.h), and no file is written.  librsvg gets no address of the document, and then
    opens no other file or address that the document names.
*/

#include "CairoSvgFences.h"
#include "CairoSvgMemory.h"
#include "CairoSvgProtocol.h"
#include "CairoSvgSize.h"

#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <librsvg/rsvg.h>

#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <dirent.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
//! Set if a library reports a problem, such as a font that could not be loaded: a part of the result is missing then
std::atomic<bool> incomplete{false};

//! The fences that stand; the thread that writes the answer reads it
std::atomic<uint32_t> fences{0};

//! Set by the thread that writes the answer
std::atomic<bool> answered{false};

GLogWriterOutput write_log(GLogLevelFlags level, const GLogField*, gsize, gpointer) {
    if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) {
        incomplete = true;
    }
    return G_LOG_WRITER_HANDLED;
}

bool read_all(void* data, size_t size) {
    char* p = static_cast<char*>(data);
    while (size) {
        ssize_t rc = read(STDIN_FILENO, p, size);
        if (rc > 0) {
            p += rc;
            size -= static_cast<size_t>(rc);
        } else if (!rc || errno != EINTR) {
            return false;
        }
    }
    return true;
}

bool write_all(const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size) {
        ssize_t rc = write(STDOUT_FILENO, p, size);
        if (rc > 0) {
            p += rc;
            size -= static_cast<size_t>(rc);
        } else if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

int answer(uint32_t status, const double* values = nullptr, uint64_t image_size = 0) {
    if (answered.exchange(true)) {
        // another thread got no memory, and ends the program
        while (true) {
            pause();
        }
    }
    CairoSvgAnswer rv;
    memset(&rv, 0, sizeof(rv));
    rv.magic = CairoSvgMagic;
    rv.status = status;
    strncpy(rv.version, QORE_CAIRO_VERSION, sizeof(rv.version) - 1);
    if (values) {
        std::copy_n(values, 4, rv.values);
    }
    rv.image_size = image_size;
    rv.fences = fences;
    return write_all(&rv, sizeof(rv)) ? 0 : 1;
}

//! Sets a limit that cannot be raised again
template<typename Resource>
bool set_limit(Resource resource, rlim_t soft, rlim_t hard) {
    struct rlimit old;
    if (getrlimit(resource, &old)) {
        return false;
    }
    struct rlimit rl;
    rl.rlim_max = std::min(hard, old.rlim_max);
    rl.rlim_cur = std::min(soft, rl.rlim_max);
    return !setrlimit(resource, &rl);
}

//! Closes what another thread of the caller has opened without a mark that it is not for child processes
/** @return true if none is left
*/
bool close_descriptors() {
#ifdef SYS_close_range
    if (!syscall(SYS_close_range, 3u, ~0u, 0u)) {
        return true;
    }
#endif
    // there can be some above the limit, which can have been lowered after they were opened
    DIR* dir = opendir("/proc/self/fd");
    if (!dir) {
        return false;
    }
    int own = dirfd(dir);
    bool rv = false;
    while (true) {
        errno = 0;
        const struct dirent* entry = readdir(dir);
        if (!entry) {
            // the list has at least the directory itself
            rv = rv && !errno;
            break;
        }
        if (entry->d_name[0] == '.') {
            continue;
        }
        int fd = atoi(entry->d_name);
        if (fd == own) {
            rv = true;
        } else if (fd > STDERR_FILENO) {
            close(fd);
        }
    }
    closedir(dir);
    return rv;
}

bool limit_process(const CairoSvgRequest& request) {
    // a write to a file fails then; the signal would end the program when fontconfig wants to write its cache
    signal(SIGXFSZ, SIG_IGN);
    // one heap and one thread: each other one would need address space
#ifdef __GLIBC__
    mallopt(M_ARENA_MAX, 1);
#endif
    setenv("RAYON_NUM_THREADS", "1", 1);
    return !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)
        // the first one ends the program, the second one is for the case that something catches the signal
        && set_limit(RLIMIT_CPU, CairoSvgSeconds, CairoSvgSeconds + 1)
        && set_limit(RLIMIT_AS, request.memory, request.memory)
        && set_limit(RLIMIT_FSIZE, 0, 0)
        && set_limit(RLIMIT_CORE, 0, 0)
        && set_limit(RLIMIT_NOFILE, 64, 64);
}

//! Lets the program open only what fonts and libraries need; returns the fences that stand
uint32_t set_fences() {
    // fontconfig reads its configuration here, and the directories of the fonts are known after it
    CairoSvgFences rv;
    if (FcInit()) {
        for (FcStrList* list : {FcConfigGetConfigDirs(nullptr), FcConfigGetFontDirs(nullptr),
            FcConfigGetCacheDirs(nullptr)}) {
            if (list) {
                while (const FcChar8* dir = FcStrListNext(list)) {
                    rv.allow(reinterpret_cast<const char*>(dir));
                }
                FcStrListDone(list);
            }
        }
    }
    return rv.set();
}

bool check_request(const CairoSvgRequest& r) {
    if (r.magic != CairoSvgMagic || r.version[sizeof(r.version) - 1] || strcmp(r.version, QORE_CAIRO_VERSION)
            || (r.operation == CSO_FENCES ? r.document_size : !r.document_size)
            || r.document_size > CairoMaxSvgSize
            || r.memory < CairoMinSvgMemory || r.memory > CairoSvgMemory) {
        return false;
    }
    if (r.operation == CSO_SIZE || r.operation == CSO_FENCES) {
        return true;
    }
    if (!(r.document_width > 0 && std::isfinite(r.document_width) && r.document_height > 0
            && std::isfinite(r.document_height))) {
        return false;
    }
    if (r.operation == CSO_INK) {
        return true;
    }
    return r.operation == CSO_DRAW && r.image_width > 0 && r.image_width <= CairoMaxSvgSide
        && r.image_height > 0 && r.image_height <= CairoMaxSvgSide
        && static_cast<uint64_t>(r.image_width) * static_cast<uint64_t>(r.image_height) <= CairoMaxSvgPixels
        && std::all_of(r.matrix, r.matrix + 6, [](double v) { return std::isfinite(v); });
}

int draw(RsvgHandle* handle, const CairoSvgRequest& request) {
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, request.image_width,
        request.image_height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        return answer(CSS_MEMORY);
    }
    cairo_t* cr = cairo_create(surface);
    const double* m = request.matrix;
    cairo_matrix_t matrix = {m[0], m[1], m[2], m[3], m[4], m[5]};
    cairo_set_matrix(cr, &matrix);
    RsvgRectangle viewport = {0, 0, request.document_width, request.document_height};
    gboolean ok = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
    cairo_status_t status = cairo_status(cr);
    cairo_surface_flush(surface);
    if (status == CAIRO_STATUS_SUCCESS) {
        status = cairo_surface_status(surface);
    }
    if (status == CAIRO_STATUS_NO_MEMORY) {
        return answer(CSS_MEMORY);
    }
    if (!ok || status != CAIRO_STATUS_SUCCESS) {
        return answer(CSS_DRAW);
    }
    if (incomplete) {
        return answer(CSS_INCOMPLETE);
    }
    size_t line = static_cast<size_t>(request.image_width) * 4;
    if (answer(CSS_OK, nullptr, static_cast<uint64_t>(line) * static_cast<uint64_t>(request.image_height))) {
        return 1;
    }
    const unsigned char* data = cairo_image_surface_get_data(surface);
    size_t stride = static_cast<size_t>(cairo_image_surface_get_stride(surface));
    for (int32_t y = 0; y < request.image_height; ++y) {
        if (!write_all(data + stride * static_cast<size_t>(y), line)) {
            return 1;
        }
    }
    return 0;
}

int run() {
    CairoSvgRequest request;
    if (!read_all(&request, sizeof(request))) {
        return 1;
    }
    if (!check_request(request)) {
        return answer(CSS_REQUEST);
    }
    // if the caller had ended before this program asked for the signal, there is none
    if (getppid() != request.caller) {
        return answer(CSS_REQUEST);
    }
    if (!limit_process(request)) {
        return answer(CSS_LIMITS);
    }
    fences = set_fences();
    if (!(fences & CSF_FILES)) {
        return answer(CSS_FENCE);
    }
    if (request.operation == CSO_FENCES) {
        fences = CairoSvgFences::test(fences);
        return answer(fences & CSF_FILES ? CSS_OK : CSS_FENCE);
    }
    void* document = malloc(request.document_size);
    if (!read_all(document, request.document_size)) {
        return 1;
    }
    g_log_set_writer_func(write_log, nullptr, nullptr);
    GInputStream* stream = g_memory_input_stream_new_from_data(document, static_cast<gssize>(request.document_size),
        nullptr);
    // without an address of the document, librsvg opens nothing that the document names
    RsvgHandle* handle = rsvg_handle_new_from_stream_sync(stream, nullptr, RSVG_HANDLE_FLAGS_NONE, nullptr, nullptr);
    if (!handle) {
        return answer(CSS_DOCUMENT);
    }
    double values[4] = {};
    // this also sets the resolution, which the lengths inside of the document depend on
    cairo_svg_get_size(handle, values[0], values[1]);
    if (request.operation == CSO_DRAW) {
        return draw(handle, request);
    }
    if (request.operation == CSO_INK) {
        RsvgRectangle viewport = {0, 0, request.document_width, request.document_height};
        RsvgRectangle ink = {0, 0, 0, 0};
        RsvgRectangle logical = {0, 0, 0, 0};
        if (!rsvg_handle_get_geometry_for_layer(handle, nullptr, &viewport, &ink, &logical, nullptr)) {
            return answer(CSS_DRAW);
        }
        const double rect[] = {ink.x, ink.y, ink.x + ink.width, ink.y + ink.height};
        std::copy_n(rect, 4, values);
    }
    return answer(incomplete ? static_cast<uint32_t>(CSS_INCOMPLETE) : static_cast<uint32_t>(CSS_OK), values);
}
} // namespace

void cairo_svg_no_memory() {
    // if the answer has been written already, the pixels that are missing after it show the caller that it is not valid
    _exit(answered ? 1 : answer(CSS_MEMORY));
}

int main() {
    // it ends with the thread that has started it and waits for it; run() finds out if that is gone already
    if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0)) {
        return 1;
    }
    bool closed = close_descriptors();
    if (chdir("/")) {
        return 1;
    }
    int rc = closed ? run() : answer(CSS_LIMITS);
    // no destructors and no handlers: the answer has been written, and the kernel frees the rest
    _exit(rc);
}
