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
// for QORE_HAVE_SANDBOX_MEMBER_IDS
#include <qore/QoreSandboxManager.h>

#include "CairoSvgProtocol.h"

// the memory of a process can only be limited reliably on Linux; the programs of a sandbox can only be counted with
// qore_sandbox_member_ids()
#if defined(HAVE_CAIRO_SVG_PROGRAM) && defined(__linux__) && defined(QORE_HAVE_SANDBOX_MEMBER_IDS)
#define QORE_CAIRO_SVG_CHILD 1

//! Reads, measures or draws one SVG document in a process of its own, which has limits for its time and its memory
/** What librsvg needs for a document depends on what is in it.  So a document that is used under a sandbox goes to the
    program \c qore-cairo-svg, which is installed beside the module and ends after one request.

    - The program gets its request and the document over a socket, and no descriptor, signal setting, working directory
      or environment of this process, except the variables that fonts and the locale need.
    - Before it reads the document, it gives up the right to open other files than those that fonts and libraries need;
      without a kernel that offers this (Landlock), no document is used.  Where the kernel offers it, it also gives up
      TCP ports, and the system calls for sockets, other programs and other processes.
    - This process waits for the answer up to CairoSvgTimeout milliseconds; the wait ends with a cancel and with the
      limits of the sandbox.  Whatever ends it, the program is ended and collected.
    - What the program sends is not trusted: only an answer of the expected form and size counts, and only numbers and
      pixels are taken from it.
    - Two programs can run at the same time for a sandbox, and as many as the process has CPUs.  If more than one
      sandbox governs the calling code, the program counts for each of them.  Its memory does not count for them.
    - A child process created with fork() starts with no program: it has none of the threads that wait for one.
*/
class CairoSvgChild {
public:
    //! Finds the program beside the module; called once when the module is initialized
    DLLLOCAL static void init();

    //! Removes what init() has registered
    DLLLOCAL static void del();

    //! Starts the program without a document to try its fences; returns those that stand (CairoSvgFence)
    /** An exception is raised if there is no program, or if it could not use a document here
    */
    DLLLOCAL static uint32_t getFences(ExceptionSink* xsink);

    //! Runs a request
    /** @param request what to do; the version, the size of the document and the memory are set here; there is a
        document except for CSO_FENCES
        @param document the document
        @param size its size in bytes
        @param values the numbers of the answer
        @param pixels the image for CSO_DRAW: four bytes for each pixel, without a gap between the lines
        @param xsink for exceptions
        @param fences the fences of the answer

        @return 0 for OK, -1 if an exception was raised; \a pixels can have been changed then
    */
    DLLLOCAL static int run(CairoSvgRequest& request, const void* document, size_t size, double (&values)[4],
        unsigned char* pixels, ExceptionSink* xsink, uint32_t* fences = nullptr);
};

#endif

#endif
