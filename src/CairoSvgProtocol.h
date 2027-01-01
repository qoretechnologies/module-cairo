/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgProtocol.h what the module and the program qore-cairo-svg send each other */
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

#ifndef QORE_CAIRO_SVG_PROTOCOL_H
#define QORE_CAIRO_SVG_PROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <type_traits>

/** The module sends a CairoSvgRequest and the document; the program sends a CairoSvgAnswer, and the pixels of an image
    if the request asks for one.  Both run on the same host from the same package, so the structures are sent as they
    are.  Each side checks what it gets, and refuses another version.
*/

//! The first four bytes of a request and of an answer
constexpr uint32_t CairoSvgMagic = 0x43535631;

//! The largest document in bytes
constexpr uint64_t CairoMaxSvgSize = 16 * 1024 * 1024;

//! The most pixels of an image that a document is drawn to
constexpr uint64_t CairoMaxSvgPixels = 40000000;

//! The longest side of such an image
constexpr int32_t CairoMaxSvgSide = 32767;

//! The CPU time for one request in seconds
constexpr uint32_t CairoSvgSeconds = 10;

//! The address space of the program in bytes
constexpr uint64_t CairoSvgMemory = 512ull * 1024 * 1024;

//! The least address space that the program starts with
/** A document with a text needs about 45 MB, and more with a large font.
*/
constexpr uint64_t CairoMinSvgMemory = 128ull * 1024 * 1024;

//! What the program is to do with a document
enum CairoSvgOperation : uint32_t {
    //! returns its size
    CSO_SIZE = 1,
    //! returns the rectangle that its shapes are in
    CSO_INK = 2,
    //! draws it
    CSO_DRAW = 3,
    //! tries its fences, and returns those that stand; there is no document
    CSO_FENCES = 4,
};

//! The result of a request
enum CairoSvgStatus : uint32_t {
    CSS_OK = 0,
    //! the request is not valid, or is from another version
    CSS_REQUEST = 1,
    //! the limits could not be set
    CSS_LIMITS = 2,
    //! librsvg does not read the document
    CSS_DOCUMENT = 3,
    //! librsvg reads the document, but cannot draw or measure it
    CSS_DRAW = 4,
    //! a library has reported that something is missing in the result
    CSS_INCOMPLETE = 5,
    //! there is not enough memory
    CSS_MEMORY = 6,
    //! the system does not offer CSF_FILES
    CSS_FENCE = 7,
};

//! What the program can no longer do when it reads a document
enum CairoSvgFence : uint32_t {
    //! open files, except those that fonts and libraries need; nothing is read without this one
    CSF_FILES = 1 << 0,
    //! connect to a TCP port or listen at one
    CSF_NETWORK = 1 << 1,
    //! make the system calls for sockets, other programs and other processes
    CSF_CALLS = 1 << 2,
};

struct CairoSvgRequest {
    uint32_t magic;
    uint32_t operation;
    char version[24];
    //! the number of bytes of the document, which follows
    uint64_t document_size;
    //! the address space that the program can use
    uint64_t memory;
    //! the size of the document in pixels, and its place in the image
    double document_width;
    double document_height;
    double matrix[6];
    //! the size of the image
    int32_t image_width;
    int32_t image_height;
    //! the process that sends the request and has started the program
    int32_t caller;
    int32_t unused;
};

struct CairoSvgAnswer {
    uint32_t magic;
    uint32_t status;
    char version[24];
    //! the size, or the rectangle
    double values[4];
    //! the number of bytes of the pixels, which follow
    uint64_t image_size;
    //! the fences (CairoSvgFence)
    uint32_t fences;
    uint32_t unused;
};

static_assert(std::is_trivially_copyable<CairoSvgRequest>::value && std::is_trivially_copyable<CairoSvgAnswer>::value,
    "sent as they are");

#endif
