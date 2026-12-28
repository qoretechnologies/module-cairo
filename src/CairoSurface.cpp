/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSurface.cpp CairoSurface implementation */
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

#include "CairoSurface.h"
#include "CairoPng.h"
#include "cairo-module.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <memory>

// SVG surface to file
QoreCairoSurface::QoreCairoSurface(const std::string& path, double width, double height,
        ExceptionSink* xsink) : type(CST_SVG), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }
    if (qore_check_cancel(xsink, "SVG surface create")) {
        return;
    }
    initVector(cairo_svg_surface_create(path.c_str(), width, height), nullptr, xsink);
}

// SVG surface to memory
QoreCairoSurface::QoreCairoSurface(double width, double height, bool svg, ExceptionSink* xsink)
        : type(CST_SVG_STREAM), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    std::unique_ptr<CairoOutput> out(new CairoOutput);
    cairo_surface_t* s = cairo_svg_surface_create_for_stream(CairoOutput::write, out.get(), width, height);
    initVector(s, out.release(), xsink);
}

// PS surface to file
QoreCairoSurface::QoreCairoSurface(const std::string& path, double width, double height, bool ps,
        ExceptionSink* xsink) : type(CST_PS), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }
    if (qore_check_cancel(xsink, "PostScript surface create")) {
        return;
    }
    initVector(cairo_ps_surface_create(path.c_str(), width, height), nullptr, xsink);
}

// PS surface to memory
QoreCairoSurface::QoreCairoSurface(double width, double height, ExceptionSink* xsink)
        : type(CST_PS_STREAM), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    std::unique_ptr<CairoOutput> out(new CairoOutput);
    cairo_surface_t* s = cairo_ps_surface_create_for_stream(CairoOutput::write, out.get(), width, height);
    initVector(s, out.release(), xsink);
}

// Image surface
QoreCairoSurface::QoreCairoSurface(int64 width, int64 height, cairo_format_t format, ExceptionSink* xsink)
        : type(CST_IMAGE), surface_width(width), surface_height(height) {
    if (cairo_check_image_size(width, height, xsink)) {
        return;
    }
    // cairo uses a byte or more for each pixel when it draws to an image with one bit for each
    double line = std::max(static_cast<double>(cairo_format_stride_for_width(format, static_cast<int>(width))),
        static_cast<double>(width));
    CairoReservation memory;
    if (memory.reserve(line * height, "the image", xsink)) {
        return;
    }
    surface = cairo_image_surface_create(format, static_cast<int>(width), static_cast<int>(height));
    checkStatus(xsink);
    if (!*xsink) {
        memory.attach(surface, xsink);
    }
}

// Image surface from PNG file
QoreCairoSurface::QoreCairoSurface(const std::string& path, ExceptionSink* xsink) : type(CST_IMAGE) {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_READ, xsink)) {
        return;
    }
    if (qore_check_cancel(xsink, "PNG file load")) {
        return;
    }
    PngSource source(path, xsink);
    if (!*xsink) {
        loadPng(source, ("from '" + path + "'").c_str(), xsink);
    }
}

// Image surface from PNG binary data
QoreCairoSurface::QoreCairoSurface(const BinaryNode* data, ExceptionSink* xsink) : type(CST_IMAGE) {
    PngSource source(data->getPtr(), data->size());
    loadPng(source, "from binary data", xsink);
}

void QoreCairoSurface::loadPng(PngSource& source, const char* desc, ExceptionSink* xsink) {
    int64 width, height;
    int pixel_size;
    if (source.readHeader(width, height, pixel_size)) {
        xsink->raiseException("CAIRO-ERROR", "failed to load PNG %s: the data is not a PNG image", desc);
        return;
    }
    if (cairo_check_image_size(width, height, xsink)) {
        return;
    }
    // cairo keeps the PNG data together with the image
    CairoReservation memory;
    if (memory.reserve(static_cast<double>(width) * height * pixel_size + static_cast<double>(source.getSize()),
        "the image", xsink)) {
        return;
    }
    surface = cairo_image_surface_create_from_png_stream(PngSource::read, &source);
    cairo_status_t status = cairo_surface_status(surface);
    if (status != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "failed to load PNG %s: %s", desc, cairo_status_to_string(status));
    } else if (!memory.attach(surface, xsink)) {
        surface_width = cairo_image_surface_get_width(surface);
        surface_height = cairo_image_surface_get_height(surface);
        return;
    }
    cairo_surface_destroy(surface);
    surface = nullptr;
}

void QoreCairoSurface::initVector(cairo_surface_t* new_surface, CairoOutput* new_output, ExceptionSink* xsink) {
    surface = new_surface;
    // an error surface takes no data, and never writes to the output
    if (new_output && !CairoOutput::attach(new_output, surface, xsink)) {
        output = new_output;
    }
    if (*xsink) {
        return;
    }
    limitPage(xsink);
}

void QoreCairoSurface::limitPage(ExceptionSink* xsink) {
    checkStatus(xsink);
    if (*xsink) {
        return;
    }
    CairoSurfaceInfo* info = CairoSurfaceInfo::get(surface, xsink);
    if (info) {
        info->width = surface_width;
        info->height = surface_height;
        cairo_limit_fallback(surface, *info);
        checkStatus(xsink);
    }
}

int QoreCairoSurface::reserveImage(CairoReservation& memory, ExceptionSink* xsink) const {
    if (type != CST_RECORDING) {
        // an image with one bit for each pixel is copied to one with a byte for each
        return cairo_image_surface_get_format(surface) == CAIRO_FORMAT_A1
            ? memory.reserve(surface_width * surface_height, "a copy of the image", xsink) : 0;
    }
    cairo_rectangle_t extents;
    if (!cairo_recording_surface_get_extents(surface, &extents)) {
        // cairo raises an error for a surface without a size
        return 0;
    }
    if (!(fabs(extents.width) <= CairoMaxSide) || !(fabs(extents.height) <= CairoMaxSide)) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "an image can have up to " QLLD " pixels on each side, not %g x %g",
            +CairoMaxSide, extents.width, extents.height);
        return -1;
    }
    int64 width = static_cast<int64>(ceil(fabs(extents.width))) + 1;
    int64 height = static_cast<int64>(ceil(fabs(extents.height))) + 1;
    if (width * height > CairoMaxPixels) {
        return cairo_check_image_size(width, height, xsink);
    }
    // the image itself, and those of the recordings in the recording
    CairoSurfaceInfo* info = CairoSurfaceInfo::get(surface, xsink);
    if (!info || info->checkText(1, xsink)) {
        return -1;
    }
    return memory.reserve(static_cast<double>(width) * height * 4 * info->getLevels(), "the image", xsink);
}

#ifdef HAVE_CAIRO_PDF
// PDF surface to file
QoreCairoSurface::QoreCairoSurface(const std::string& path, double width, double height,
        PdfTag, ExceptionSink* xsink) : type(CST_PDF), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }
    if (qore_check_cancel(xsink, "PDF surface create")) {
        return;
    }
    initVector(cairo_pdf_surface_create(path.c_str(), width, height), nullptr, xsink);
}

// PDF surface to memory
QoreCairoSurface::QoreCairoSurface(double width, double height, PdfTag, ExceptionSink* xsink)
        : type(CST_PDF_STREAM), surface_width(width), surface_height(height) {
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    std::unique_ptr<CairoOutput> out(new CairoOutput);
    cairo_surface_t* s = cairo_pdf_surface_create_for_stream(CairoOutput::write, out.get(), width, height);
    initVector(s, out.release(), xsink);
}
#endif

// Recording surface
QoreCairoSurface::QoreCairoSurface(double x, double y, double width, double height, bool has_extents,
        ExceptionSink* xsink) : type(CST_RECORDING) {
    if (has_extents) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height)) {
            xsink->raiseException("CAIRO-ERROR", "the extents of a recording must be numbers (%g, %g, %g x %g)", x, y,
                width, height);
            return;
        }
        cairo_rectangle_t extents = {x, y, width, height};
        surface = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, &extents);
        surface_width = width;
        surface_height = height;
    } else {
        surface = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, nullptr);
    }
    checkStatus(xsink);
}

QoreCairoSurface::~QoreCairoSurface() {
    if (surface) {
        cairo_surface_destroy(surface);
        surface = nullptr;
    }
}

void QoreCairoSurface::finish(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    cairo_surface_finish(surface);
    CairoSurfaceInfo::clear(surface);
    checkStatus(xsink);
}

void QoreCairoSurface::flush(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    cairo_surface_flush(surface);
    checkStatus(xsink);
}

void QoreCairoSurface::writeToPng(const std::string& path, ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    if (type != CST_IMAGE && type != CST_RECORDING) {
        xsink->raiseException("CAIRO-ERROR", "writeToPng is only available for image and recording surfaces");
        return;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }
    if (qore_check_cancel(xsink, "PNG file write")) {
        return;
    }
    CairoReservation memory;
    if (reserveImage(memory, xsink)) {
        return;
    }
    cairo_status_t status = cairo_surface_write_to_png(surface, path.c_str());
    if (status != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "failed to write PNG to '%s': %s",
            path.c_str(), cairo_status_to_string(status));
    }
}

BinaryNode* QoreCairoSurface::writeToPngData(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return nullptr;
    }
    if (type != CST_IMAGE && type != CST_RECORDING) {
        xsink->raiseException("CAIRO-ERROR", "writeToPngData is only available for image and recording surfaces");
        return nullptr;
    }

    CairoReservation memory;
    if (reserveImage(memory, xsink)) {
        return nullptr;
    }
    CairoOutput out;
    cairo_status_t status = cairo_surface_write_to_png_stream(surface, CairoOutput::write, &out);
    if (out.check(xsink)) {
        return nullptr;
    }
    if (status != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "failed to write PNG to memory: %s",
            cairo_status_to_string(status));
        return nullptr;
    }
    return out.get();
}

BinaryNode* QoreCairoSurface::getData(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return nullptr;
    }
    if (type != CST_SVG_STREAM && type != CST_PS_STREAM && type != CST_PDF_STREAM) {
        xsink->raiseException("CAIRO-ERROR", "getData is only available for stream-based surfaces");
        return nullptr;
    }

    // Flush to ensure all data is written to the stream
    cairo_surface_flush(surface);

    if (output->check(xsink)) {
        return nullptr;
    }
    return output->get();
}

int QoreCairoSurface::getWidth(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return 0;
    }
    if (type == CST_IMAGE) {
        return cairo_image_surface_get_width(surface);
    }
    return static_cast<int>(surface_width);
}

int QoreCairoSurface::getHeight(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return 0;
    }
    if (type == CST_IMAGE) {
        return cairo_image_surface_get_height(surface);
    }
    return static_cast<int>(surface_height);
}

QoreHashNode* QoreCairoSurface::getInfo(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclCairoSurfaceInfo, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    const char* type_str;
    switch (type) {
        case CST_SVG:
        case CST_SVG_STREAM:
            type_str = "svg";
            break;
        case CST_PS:
        case CST_PS_STREAM:
            type_str = "ps";
            break;
        case CST_IMAGE:
            type_str = "image";
            break;
        case CST_RECORDING:
            type_str = "recording";
            break;
        case CST_PDF:
        case CST_PDF_STREAM:
            type_str = "pdf";
            break;
        default:
            type_str = "unknown";
    }

    h->setKeyValue("type", new QoreStringNode(type_str), xsink);
    h->setKeyValue("width", surface_width, xsink);
    h->setKeyValue("height", surface_height, xsink);

    if (type == CST_IMAGE) {
        cairo_format_t fmt = cairo_image_surface_get_format(surface);
        const char* fmt_str;
        switch (fmt) {
            case CAIRO_FORMAT_ARGB32:
                fmt_str = "ARGB32";
                break;
            case CAIRO_FORMAT_RGB24:
                fmt_str = "RGB24";
                break;
            case CAIRO_FORMAT_A8:
                fmt_str = "A8";
                break;
            case CAIRO_FORMAT_A1:
                fmt_str = "A1";
                break;
            default:
                fmt_str = "unknown";
        }
        h->setKeyValue("format", new QoreStringNode(fmt_str), xsink);
    }

    return h.release();
}

QoreHashNode* QoreCairoSurface::inkExtents(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return nullptr;
    }
    if (type != CST_RECORDING) {
        xsink->raiseException("CAIRO-ERROR", "inkExtents is only available for recording surfaces");
        return nullptr;
    }

    double x0, y0, w, h;
    cairo_recording_surface_ink_extents(surface, &x0, &y0, &w, &h);

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclCairoPathExtents, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("x1", x0, xsink);
    rv->setKeyValue("y1", y0, xsink);
    rv->setKeyValue("x2", x0 + w, xsink);
    rv->setKeyValue("y2", y0 + h, xsink);
    return rv.release();
}

void QoreCairoSurface::setEps(bool eps, ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    if (type != CST_PS && type != CST_PS_STREAM) {
        xsink->raiseException("CAIRO-ERROR", "setEps is only available for PostScript surfaces");
        return;
    }
    cairo_ps_surface_set_eps(surface, eps ? 1 : 0);
    checkStatus(xsink);
}

void QoreCairoSurface::setPsSize(double width, double height, ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    if (type != CST_PS && type != CST_PS_STREAM) {
        xsink->raiseException("CAIRO-ERROR", "setPsSize is only available for PostScript surfaces");
        return;
    }
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    cairo_ps_surface_set_size(surface, width, height);
    surface_width = width;
    surface_height = height;
    limitPage(xsink);
}

#ifdef HAVE_CAIRO_PDF
void QoreCairoSurface::setPdfSize(double width, double height, ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    if (type != CST_PDF && type != CST_PDF_STREAM) {
        xsink->raiseException("CAIRO-ERROR", "setPdfSize is only available for PDF surfaces");
        return;
    }
    if (cairo_check_page_size(width, height, xsink)) {
        return;
    }
    cairo_pdf_surface_set_size(surface, width, height);
    surface_width = width;
    surface_height = height;
    limitPage(xsink);
}

bool QoreCairoSurface::isPdfAvailable() {
    return true;
}
#else
void QoreCairoSurface::setPdfSize(double width, double height, ExceptionSink* xsink) {
    xsink->raiseException("CAIRO-ERROR", "PDF surface support not available");
}

bool QoreCairoSurface::isPdfAvailable() {
    return false;
}
#endif

void QoreCairoSurface::showPage(ExceptionSink* xsink) {
    if (!surface) {
        xsink->raiseException("CAIRO-ERROR", "surface is not initialized");
        return;
    }
    cairo_surface_show_page(surface);
    if (type != CST_RECORDING) {
        CairoSurfaceInfo::nextPage(surface);
    }
    checkStatus(xsink);
}

void QoreCairoSurface::checkStatus(ExceptionSink* xsink) const {
    if (!surface || (output && output->check(xsink))) {
        return;
    }
    cairo_status_t status = cairo_surface_status(surface);
    if (status != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "surface error: %s", cairo_status_to_string(status));
    }
}
