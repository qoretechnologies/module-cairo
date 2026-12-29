/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgReader.cpp CairoSvgReader implementation */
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

#include "CairoSvgReader.h"
#include "CairoContext.h"
#include "CairoSurface.h"
#include "cairo-module.h"

#ifdef HAVE_RSVG

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>

#ifndef QORE_CAIRO_SVG_CHILD
static void raise_platform(ExceptionSink* xsink) {
    xsink->raiseException("CAIRO-LIMIT-ERROR", "SVG documents cannot be used on this platform, or with this version of "
        "Qore, if a sandbox governs the calling code");
}
#endif

//! Returns true if the calling code is sandboxed
/** Such code has a sandbox manager; the mark of its Program is asked as well, so that it could not draw in this process
    if there were code without one.
*/
static bool is_sandboxed() {
    return QoreSandboxManagerHelper(QoreSandboxManagerHelper::All)
        || QoreModuleCommandRestrictions::getCallerRestrictions().isSandboxed();
}

bool QoreCairoSvgReader::useChild(ExceptionSink* xsink) const {
    // what librsvg needs depends on the document, and cannot be limited in this process
#ifdef QORE_CAIRO_SVG_CHILD
    if (loaded && !handle) {
        return true;
    }
    if (!is_sandboxed()) {
        return false;
    }
    if (loaded && !document) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "this SVG document cannot be used if a sandbox governs the calling "
            "code, as it was read from a file without one; give it to the reader as binary data");
        return false;
    }
    return true;
#else
    if (is_sandboxed()) {
        raise_platform(xsink);
    }
    return false;
#endif
}

void QoreCairoSvgReader::readSize() {
    // Get intrinsic dimensions
    gboolean has_width, has_height;
    RsvgLength rsvg_width, rsvg_height;
    rsvg_handle_get_intrinsic_dimensions(handle, &has_width, &rsvg_width, &has_height, &rsvg_height,
        nullptr, nullptr);

    if (has_width) {
        width = rsvg_width.length;
    }
    if (has_height) {
        height = rsvg_height.length;
    }

    // If no intrinsic dimensions, try viewport
    if (width == 0 || height == 0) {
        gdouble out_width, out_height;
        rsvg_handle_get_intrinsic_size_in_pixels(handle, &out_width, &out_height);
        if (width == 0) {
            width = out_width;
        }
        if (height == 0) {
            height = out_height;
        }
    }
    loaded = true;
}

#ifdef QORE_CAIRO_SVG_CHILD
int QoreCairoSvgReader::readFile(const std::string& path, ExceptionSink* xsink) {
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_READ, xsink)) {
            return -1;
        }
    }
    // a FIFO is refused below, without waiting for its other end
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        xsink->raiseErrnoException("CAIRO-ERROR", errno, "failed to load SVG from '%s'", path.c_str());
        return -1;
    }
    ON_BLOCK_EXIT(close, fd);
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        xsink->raiseException("CAIRO-ERROR", "failed to load SVG from '%s': it is not a regular file", path.c_str());
        return -1;
    }
    if (st.st_size > static_cast<off_t>(CairoMaxSvgSize)) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "an SVG document can have up to " QLLD " bytes, and '%s' has " QLLD,
            static_cast<int64>(CairoMaxSvgSize), path.c_str(), static_cast<int64>(st.st_size));
        return -1;
    }
    // a file that grows meanwhile is read up to this size; Qore counts the bytes for the sandbox
    size_t size = static_cast<size_t>(st.st_size);
    document = new BinaryNode;
    char buf[65536];
    while (document->size() < size) {
        if (qore_check_cancel(xsink, "SVG file load")) {
            return -1;
        }
        ssize_t rc = read(fd, buf, std::min(sizeof(buf), size - document->size()));
        if (!rc) {
            break;
        }
        if (rc > 0) {
            document->append(buf, static_cast<size_t>(rc));
        } else if (errno != EINTR) {
            xsink->raiseErrnoException("CAIRO-ERROR", errno, "failed to load SVG from '%s'", path.c_str());
            return -1;
        }
    }
    return 0;
}

void QoreCairoSvgReader::load(ExceptionSink* xsink) {
    CairoSvgRequest request = {};
    request.operation = CSO_SIZE;
    double values[4];
    if (!CairoSvgChild::run(request, document->getPtr(), document->size(), values, nullptr, xsink)) {
        width = values[0];
        height = values[1];
        loaded = true;
    }
}
#endif

QoreCairoSvgReader::QoreCairoSvgReader(const std::string& path, ExceptionSink* xsink) {
#ifdef QORE_CAIRO_SVG_CHILD
    if (useChild(xsink)) {
        if (!readFile(path, xsink)) {
            load(xsink);
        }
        return;
    }
#else
    useChild(xsink);
#endif
    if (*xsink || qore_check_cancel(xsink, "SVG file load")) {
        return;
    }
    GError* error = nullptr;
    GFile* file = g_file_new_for_path(path.c_str());
    handle = rsvg_handle_new_from_gfile_sync(file, RSVG_HANDLE_FLAGS_NONE, nullptr, &error);
    g_object_unref(file);

    if (!handle) {
        xsink->raiseException("CAIRO-ERROR", "failed to load SVG from '%s': %s",
            path.c_str(), error ? error->message : "unknown error");
        if (error) {
            g_error_free(error);
        }
        return;
    }
    readSize();
}

QoreCairoSvgReader::QoreCairoSvgReader(const BinaryNode* data, ExceptionSink* xsink) {
#ifdef QORE_CAIRO_SVG_CHILD
    document = const_cast<BinaryNode*>(data);
    document->ref();
    if (useChild(xsink)) {
        load(xsink);
        return;
    }
#else
    useChild(xsink);
#endif
    if (*xsink) {
        return;
    }
    GError* error = nullptr;
    GInputStream* stream = g_memory_input_stream_new_from_data(data->getPtr(), data->size(), nullptr);
    handle = rsvg_handle_new_from_stream_sync(stream, nullptr, RSVG_HANDLE_FLAGS_NONE, nullptr, &error);
    g_object_unref(stream);

    if (!handle) {
        xsink->raiseException("CAIRO-ERROR", "failed to load SVG from binary data: %s",
            error ? error->message : "unknown error");
        if (error) {
            g_error_free(error);
        }
        return;
    }
    readSize();
}

QoreCairoSvgReader::~QoreCairoSvgReader() {
    if (handle) {
        g_object_unref(handle);
        handle = nullptr;
    }
}

double QoreCairoSvgReader::getWidth(ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return 0;
    }
    return width;
}

double QoreCairoSvgReader::getHeight(ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return 0;
    }
    return height;
}

QoreHashNode* QoreCairoSvgReader::getDimensions(ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    if (*xsink) {
        return nullptr;
    }
    h->setKeyValue("width", width, xsink);
    h->setKeyValue("height", height, xsink);

    return h.release();
}

#ifdef QORE_CAIRO_SVG_CHILD
void QoreCairoSvgReader::drawDocument(QoreCairoContext* ctx, ExceptionSink* xsink) const {
    cairo_t* cr = ctx->getContext();
    ctx->save(xsink);
    if (*xsink) {
        return;
    }
    ON_BLOCK_EXIT_OBJ(*ctx, &QoreCairoContext::restore, xsink);

    // the rectangle of the document in units of the target, as far as something can be drawn there
    cairo_matrix_t matrix;
    cairo_get_matrix(cr, &matrix);
    cairo_identity_matrix(cr);
    double x1, y1, x2, y2;
    cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
    double left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
    for (int i = 0; i < 4; ++i) {
        double x = i & 1 ? width : 0;
        double y = i & 2 ? height : 0;
        cairo_matrix_transform_point(&matrix, &x, &y);
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    left = std::max(left, x1);
    top = std::max(top, y1);
    right = std::min(right, x2);
    bottom = std::min(bottom, y2);
    // also if one of them is not a number
    if (!(left < right && top < bottom)) {
        return;
    }

    // the document becomes an image, also on a page or a recording: with 300 pixels for each inch, or fewer if it is
    // large
    double scale = 1;
    if (cairo_surface_get_type(cairo_get_group_target(cr)) != CAIRO_SURFACE_TYPE_IMAGE) {
        scale = std::min(300.0 / 72, std::sqrt(CairoMaxFallbackPixels / ((right - left) * (bottom - top))));
        scale = std::min(scale, (CairoMaxSvgSide - 1) / std::max(right - left, bottom - top));
    }
    // a rounding error must not add a line
    constexpr double epsilon = 1e-6;
    left = std::floor(left * scale + epsilon);
    top = std::floor(top * scale + epsilon);
    double image_width = std::max(std::ceil(right * scale - epsilon) - left, 1.0);
    double image_height = std::max(std::ceil(bottom * scale - epsilon) - top, 1.0);
    if (!(image_width <= CairoMaxSvgSide && image_height <= CairoMaxSvgSide
            && image_width * image_height <= static_cast<double>(CairoMaxSvgPixels))) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "the SVG document is not drawn: it would need an image of %.0f x "
            "%.0f pixels, and up to " QLLD " are possible", image_width, image_height,
            static_cast<int64>(CairoMaxSvgPixels));
        return;
    }

    // it is counted for the sandbox, and is allocated before the program starts
    ReferenceHolder<QoreCairoSurface> image(new QoreCairoSurface(static_cast<int64>(image_width),
        static_cast<int64>(image_height), CAIRO_FORMAT_ARGB32, xsink), xsink);
    if (*xsink) {
        return;
    }
    cairo_surface_t* surface = image->getSurface();
    CairoSvgRequest request = {};
    request.operation = CSO_DRAW;
    request.document_width = width;
    request.document_height = height;
    request.image_width = static_cast<int32_t>(image_width);
    request.image_height = static_cast<int32_t>(image_height);
    if (cairo_image_surface_get_stride(surface) != request.image_width * 4) {
        xsink->raiseException("CAIRO-ERROR", "the SVG document cannot be drawn: unexpected image format");
        return;
    }
    const double values[] = {matrix.xx * scale, matrix.yx * scale, matrix.xy * scale, matrix.yy * scale,
        matrix.x0 * scale - left, matrix.y0 * scale - top};
    std::copy_n(values, 6, request.matrix);
    double unused[4];
    if (CairoSvgChild::run(request, document->getPtr(), document->size(), unused,
            cairo_image_surface_get_data(surface), xsink)) {
        return;
    }
    cairo_surface_mark_dirty(surface);

    if (scale != 1) {
        cairo_scale(cr, 1 / scale, 1 / scale);
    }
    ctx->setSourceSurface(*image, left, top, xsink);
    if (!*xsink) {
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        ctx->paint(xsink);
    }
}
#endif

void QoreCairoSvgReader::renderTo(QoreCairoContext* ctx, ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return;
    }
#ifdef QORE_CAIRO_SVG_CHILD
    if (useChild(xsink)) {
        drawDocument(ctx, xsink);
        return;
    }
#else
    useChild(xsink);
#endif
    if (*xsink || ctx->change(xsink)) {
        return;
    }

    RsvgRectangle viewport = {0, 0, width, height};
    GError* error = nullptr;
    gboolean ok = rsvg_handle_render_document(handle, ctx->getContext(), &viewport, &error);
    if (!ok) {
        xsink->raiseException("CAIRO-ERROR", "failed to render SVG: %s",
            error ? error->message : "unknown error");
        if (error) {
            g_error_free(error);
        }
    }
}

static QoreHashNode* get_extents(double x1, double y1, double x2, double y2, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclCairoPathExtents, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("x1", x1, xsink);
    rv->setKeyValue("y1", y1, xsink);
    rv->setKeyValue("x2", x2, xsink);
    rv->setKeyValue("y2", y2, xsink);
    return rv.release();
}

QoreHashNode* QoreCairoSvgReader::getInkRect(ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return nullptr;
    }
#ifdef QORE_CAIRO_SVG_CHILD
    if (useChild(xsink)) {
        if (!(width > 0 && std::isfinite(width) && height > 0 && std::isfinite(height))) {
            xsink->raiseException("CAIRO-ERROR", "failed to get SVG ink geometry: the document has no valid size");
            return nullptr;
        }
        CairoSvgRequest request = {};
        request.operation = CSO_INK;
        request.document_width = width;
        request.document_height = height;
        double values[4];
        return CairoSvgChild::run(request, document->getPtr(), document->size(), values, nullptr, xsink)
            ? nullptr : get_extents(values[0], values[1], values[2], values[3], xsink);
    }
#else
    useChild(xsink);
#endif
    if (*xsink) {
        return nullptr;
    }

    RsvgRectangle viewport = {0, 0, width, height};
    RsvgRectangle ink_rect = {0, 0, 0, 0};
    RsvgRectangle logical_rect = {0, 0, 0, 0};
    GError* error = nullptr;
    gboolean ok = rsvg_handle_get_geometry_for_layer(handle, nullptr, &viewport,
        &ink_rect, &logical_rect, &error);
    if (!ok) {
        xsink->raiseException("CAIRO-ERROR", "failed to get SVG ink geometry: %s",
            error ? error->message : "unknown error");
        if (error) {
            g_error_free(error);
        }
        return nullptr;
    }

    return get_extents(ink_rect.x, ink_rect.y, ink_rect.x + ink_rect.width, ink_rect.y + ink_rect.height, xsink);
}

QoreHashNode* QoreCairoSvgReader::getMetadata(ExceptionSink* xsink) {
    if (!loaded) {
        xsink->raiseException("CAIRO-ERROR", "SVG handle is not initialized");
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    if (*xsink) {
        return nullptr;
    }

    // librsvg 2.52+ has rsvg_handle_get_title/description as deprecated but still available
    // For now just return dimensions as metadata
    h->setKeyValue("width", width, xsink);
    h->setKeyValue("height", height, xsink);

    return h.release();
}

bool QoreCairoSvgReader::isAvailable() {
    return true;
}

QoreListNode* QoreCairoSvgReader::getSandboxFences(ExceptionSink* xsink) {
#ifdef QORE_CAIRO_SVG_CHILD
    uint32_t fences = CairoSvgChild::getFences(xsink);
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    if (fences & CSF_FILES) {
        rv->push(new QoreStringNode("files"), xsink);
    }
    if (fences & CSF_NETWORK) {
        rv->push(new QoreStringNode("network"), xsink);
    }
    if (fences & CSF_CALLS) {
        rv->push(new QoreStringNode("calls"), xsink);
    }
    return *xsink ? nullptr : rv.release();
#else
    raise_platform(xsink);
    return nullptr;
#endif
}

#else // !HAVE_RSVG

QoreCairoSvgReader::QoreCairoSvgReader(const std::string& path, ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available; SVG reading is disabled");
}

QoreCairoSvgReader::QoreCairoSvgReader(const BinaryNode* data, ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available; SVG reading is disabled");
}

QoreCairoSvgReader::~QoreCairoSvgReader() {
}

double QoreCairoSvgReader::getWidth(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return 0;
}

double QoreCairoSvgReader::getHeight(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return 0;
}

QoreHashNode* QoreCairoSvgReader::getDimensions(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return nullptr;
}

void QoreCairoSvgReader::renderTo(QoreCairoContext* ctx, ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
}

QoreHashNode* QoreCairoSvgReader::getInkRect(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return nullptr;
}

QoreHashNode* QoreCairoSvgReader::getMetadata(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return nullptr;
}

bool QoreCairoSvgReader::isAvailable() {
    return false;
}

QoreListNode* QoreCairoSvgReader::getSandboxFences(ExceptionSink* xsink) {
    xsink->raiseException("MISSING-FEATURE-ERROR", "librsvg is not available");
    return nullptr;
}

#endif // HAVE_RSVG
