/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoPng.cpp reading PNG images */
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

#include "CairoPng.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

static size_t get_number(const unsigned char* p) {
    return (static_cast<size_t>(p[0]) << 24) | (static_cast<size_t>(p[1]) << 16) | (static_cast<size_t>(p[2]) << 8)
        | p[3];
}

PngSource::PngSource(const std::string& path, ExceptionSink* xsink) {
    // a FIFO is refused below, without waiting for its other end
    fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        xsink->raiseErrnoException("CAIRO-ERROR", errno, "failed to load PNG from '%s'", path.c_str());
        return;
    }
    if (!S_ISREG(st.st_mode)) {
        xsink->raiseException("CAIRO-ERROR", "failed to load PNG from '%s': it is not a regular file", path.c_str());
        return;
    }
    size = static_cast<size_t>(st.st_size);
}

PngSource::~PngSource() {
    if (fd >= 0) {
        close(fd);
    }
}

int PngSource::get(unsigned char* buf, size_t length) {
    // not more than the size that was counted, also if the file grows
    if (length > size - offset) {
        return -1;
    }
    if (fd < 0) {
        memcpy(buf, data + offset, length);
        offset += length;
        return 0;
    }
    while (length) {
        ssize_t rc = pread(fd, buf, length, static_cast<off_t>(offset));
        if (rc < 0 && errno == EINTR) {
            continue;
        }
        if (rc <= 0) {
            return -1;
        }
        buf += rc;
        offset += static_cast<size_t>(rc);
        length -= static_cast<size_t>(rc);
    }
    return 0;
}

int PngSource::skip(size_t length) {
    if (length > size - offset) {
        return -1;
    }
    offset += length;
    return 0;
}

int PngSource::readHeader(int64& width, int64& height, int& pixel_size) {
    static const unsigned char start[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (get(pending, HeaderSize) || memcmp(pending, start, sizeof(start))) {
        return -1;
    }
    pending_size = HeaderSize;
    width = static_cast<int64>(get_number(pending + 16));
    height = static_cast<int64>(get_number(pending + 20));
    // an image with 16 bits for each color has floating-point values in memory
    pixel_size = pending[24] == 16 ? 16 : 4;
    return 0;
}

cairo_status_t PngSource::read(void* closure, unsigned char* buf, unsigned int length) {
    PngSource& source = *static_cast<PngSource*>(closure);
    while (length) {
        if (source.pending_offset < source.pending_size) {
            size_t n = std::min(source.pending_size - source.pending_offset, static_cast<size_t>(length));
            memcpy(buf, source.pending + source.pending_offset, n);
            source.pending_offset += n;
            buf += n;
            length -= static_cast<unsigned int>(n);
            continue;
        }
        if (source.chunk) {
            size_t n = std::min(source.chunk, static_cast<size_t>(length));
            if (source.get(buf, n)) {
                return CAIRO_STATUS_READ_ERROR;
            }
            source.chunk -= n;
            buf += n;
            length -= static_cast<unsigned int>(n);
            continue;
        }
        // the next part: its length, its type, its data and a checksum
        if (source.get(source.pending, 8)) {
            return CAIRO_STATUS_READ_ERROR;
        }
        size_t size = get_number(source.pending) + 4;
        const unsigned char* type = source.pending + 4;
        // a lower-case letter: libpng can read the image without this part; transparency is needed for the colors
        if ((type[0] & 0x20) && memcmp(type, "tRNS", 4)) {
            if (source.skip(size)) {
                return CAIRO_STATUS_READ_ERROR;
            }
            continue;
        }
        source.pending_offset = 0;
        source.pending_size = 8;
        source.chunk = size;
    }
    return CAIRO_STATUS_SUCCESS;
}
