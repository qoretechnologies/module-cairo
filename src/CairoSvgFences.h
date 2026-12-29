/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgFences.h what the program qore-cairo-svg gives up before it reads a document */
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

#ifndef QORE_CAIRO_SVG_FENCES_H
#define QORE_CAIRO_SVG_FENCES_H

#include "CairoSvgProtocol.h"

#include <string>
#include <vector>

//! Takes the rights from the calling thread, and from all that it starts, that a document does not need
/** They cannot be got back.  Two parts of the Linux kernel are used, each only as far as the kernel has it:
    - Landlock: files can be opened only below the directories given, for reading; TCP ports cannot be used; and other
      processes cannot be inspected, nor reached with a signal
    - seccomp: the system calls for sockets, for other programs and processes, new ones too, and for the rights, times
      and attributes of files fail
*/
class CairoSvgFences {
public:
    CairoSvgFences();

    //! Lets files below a directory be read
    void allow(const char* dir) {
        dirs.push_back(dir);
    }

    //! Sets the fences; returns those that stand (CairoSvgFence)
    uint32_t set() const;

    //! Tries what the fences refuse; returns those of the given ones that refuse all of it
    static uint32_t test(uint32_t fences);

private:
    std::vector<std::string> dirs;
};

#endif
