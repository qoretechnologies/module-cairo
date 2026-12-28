/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoPng.h reading PNG images */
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

#ifndef QORE_CAIRO_PNG_H
#define QORE_CAIRO_PNG_H

#include <qore/Qore.h>

#include <cairo.h>

#include <string>

//! The data of a PNG image for cairo, without the parts that cairo has no use for
/** Only the parts for the image itself are passed on: libpng decompresses texts and color profiles without a limit for
    all of them together.
*/
class PngSource {
public:
    //! Reads from a file
    DLLLOCAL PngSource(const std::string& path, ExceptionSink* xsink);

    //! Reads from memory, which must be valid as long as the object
    DLLLOCAL PngSource(const void* data, size_t size) : data(static_cast<const unsigned char*>(data)), size(size) {
    }

    DLLLOCAL PngSource(const PngSource&) = delete;
    DLLLOCAL PngSource& operator=(const PngSource&) = delete;

    DLLLOCAL ~PngSource();

    //! Reads the start of the image
    /** @param width the width in pixels
        @param height the height in pixels
        @param pixel_size the bytes for a pixel in memory

        @return 0 = OK, -1 = the data is not a PNG image
    */
    DLLLOCAL int readHeader(int64& width, int64& height, int& pixel_size);

    //! The number of bytes of the file or the data
    DLLLOCAL size_t getSize() const {
        return size;
    }

    //! The read callback; the closure is a PngSource object
    DLLLOCAL static cairo_status_t read(void* closure, unsigned char* buf, unsigned int length);

private:
    // the signature, and the first part with its length, type and checksum
    static constexpr size_t HeaderSize = 8 + 8 + 13 + 4;

    const unsigned char* data = nullptr;
    size_t size = 0;
    size_t offset = 0;
    int fd = -1;

    // bytes to give to cairo before anything else is read
    unsigned char pending[HeaderSize];
    size_t pending_size = 0;
    size_t pending_offset = 0;
    // the rest of the current part, with its checksum
    size_t chunk = 0;

    //! Reads the given number of bytes; returns -1 if there are not so many
    DLLLOCAL int get(unsigned char* buf, size_t length);

    //! Goes on without the given number of bytes; returns -1 if there are not so many
    DLLLOCAL int skip(size_t length);
};

#endif
