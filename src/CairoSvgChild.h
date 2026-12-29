/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgChild.h runs a request about an SVG document in a process of its own */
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

#ifndef QORE_CAIRO_SVG_CHILD_H
#define QORE_CAIRO_SVG_CHILD_H

#include <qore/Qore.h>

#include "CairoSvgProtocol.h"

// the memory of a process can only be limited reliably on Linux
#if defined(HAVE_RSVG) && defined(__linux__)
#define QORE_CAIRO_SVG_CHILD 1

//! Reads, measures or draws one SVG document in a process of its own, which has limits for its time and its memory
/** What librsvg needs for a document depends on what is in it.  So a document that is used under a sandbox goes to the
    program \c qore-cairo-svg, which is installed beside the module and ends after one request.

    - The program gets its request and the document over a socket, and no descriptor, signal setting, working directory
      or environment of this process, except the variables that fonts and the locale need.
    - This process waits for the answer up to CairoSvgTimeout milliseconds; the wait ends with a cancel and with the
      limits of the sandbox.  Whatever ends it, the program is ended and collected.
    - What the program sends is not trusted: only an answer of the expected form and size counts, and only numbers and
      pixels are taken from it.
    - Two programs can run at the same time for a sandbox, and as many as the process has CPUs.  Their memory
      does not count for the sandbox.
*/
class CairoSvgChild {
public:
    //! Finds the program beside the module; called once when the module is initialized
    DLLLOCAL static void init();

    //! Runs a request
    /** @param request what to do; the version, the size of the document and the memory are set here
        @param document the document
        @param size its size in bytes
        @param values the numbers of the answer
        @param pixels the image for CSO_DRAW: four bytes for each pixel, without a gap between the lines
        @param xsink for exceptions

        @return 0 for OK, -1 if an exception was raised; \a pixels can have been changed then
    */
    DLLLOCAL static int run(CairoSvgRequest& request, const void* document, size_t size, double (&values)[4],
        unsigned char* pixels, ExceptionSink* xsink);
};

#endif

#endif
