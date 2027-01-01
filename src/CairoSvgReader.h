/* -*- mode: c++; indent-tabs-mode: nil -*- */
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

#ifndef QORE_CAIRO_SVG_READER_H
#define QORE_CAIRO_SVG_READER_H

#include <qore/Qore.h>

#include "CairoSvgChild.h"

#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>
#endif

#include <string>

class QoreCairoContext;

class QoreCairoSvgReader : public AbstractPrivateData {
public:
    //! Load SVG from file
    QoreCairoSvgReader(const std::string& path, ExceptionSink* xsink);

    //! Load SVG from binary data
    QoreCairoSvgReader(const BinaryNode* data, ExceptionSink* xsink);

    ~QoreCairoSvgReader();

    double getWidth(ExceptionSink* xsink);
    double getHeight(ExceptionSink* xsink);
    QoreHashNode* getDimensions(ExceptionSink* xsink);
    QoreHashNode* getInkRect(ExceptionSink* xsink);
    void renderTo(QoreCairoContext* ctx, ExceptionSink* xsink);
    QoreHashNode* getMetadata(ExceptionSink* xsink);

    static bool isAvailable();

    //! Returns the names of the fences of the program for documents under a sandbox
    DLLLOCAL static QoreListNode* getSandboxFences(ExceptionSink* xsink);

private:
#ifdef HAVE_RSVG
    //! Not set if the document was read under a sandbox: librsvg only gets it in a process of its own then
    RsvgHandle* handle = nullptr;
#endif
#ifdef QORE_CAIRO_SVG_CHILD
    //! The document, for a call under a sandbox; not set if it was read from a file without one
    SimpleRefHolder<BinaryNode> document;

    //! Reads a file; returns -1 if an exception was raised
    DLLLOCAL int readFile(const std::string& path, ExceptionSink* xsink);

    //! Reads the size of the document
    DLLLOCAL void load(ExceptionSink* xsink);

    //! Draws the document in a process of its own
    DLLLOCAL void drawDocument(QoreCairoContext* ctx, ExceptionSink* xsink) const;
#endif
#ifdef HAVE_RSVG
    //! Set if the constructor has read the document
    bool loaded = false;

    //! Returns true if the calling code uses the document in a process of its own, and raises an exception if it cannot
    DLLLOCAL bool useChild(ExceptionSink* xsink) const;

    //! Reads the size from the handle
    DLLLOCAL void readSize();
#endif

    double width = 0;
    double height = 0;
};

#endif
