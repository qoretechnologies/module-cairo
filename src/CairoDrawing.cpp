/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoDrawing.cpp limits for surfaces that are drawn to other surfaces */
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

#include "CairoDrawing.h"

#include <algorithm>
#include <cmath>

// the size of the rectangle around a rectangle that is transformed, in whole numbers, as cairo calculates it
static void transformed_size(const cairo_matrix_t& m, double x, double y, double width, double height, double& w,
        double& h) {
    double x1 = x, y1 = y;
    cairo_matrix_transform_point(&m, &x1, &y1);
    double left = x1 + std::min(m.xx * width, 0.0) + std::min(m.xy * height, 0.0);
    double top = y1 + std::min(m.yx * width, 0.0) + std::min(m.yy * height, 0.0);
    w = ceil(left + fabs(m.xx) * width + fabs(m.xy) * height) - floor(left);
    h = ceil(top + fabs(m.yx) * width + fabs(m.yy) * height) - floor(top);
}

// how much larger something can become in any direction
static double get_scale(const cairo_matrix_t& m) {
    // the squares of large numbers would not fit
    double unit = std::max({fabs(m.xx), fabs(m.yx), fabs(m.xy), fabs(m.yy)});
    if (!(unit > 0)) {
        return 0;
    }
    double xx = m.xx / unit, yx = m.yx / unit, xy = m.xy / unit, yy = m.yy / unit;
    double squares = xx * xx + yx * yx + xy * xy + yy * yy;
    double det = xx * yy - xy * yx;
    return unit * sqrt((squares + sqrt(std::max(squares * squares - 4 * det * det, 0.0))) / 2);
}

static cairo_pattern_t* copy_pattern(cairo_pattern_t* pattern, cairo_surface_t* surface, cairo_extend_t extend,
        const cairo_matrix_t& matrix) {
    cairo_pattern_t* rv = cairo_pattern_create_for_surface(surface);
    cairo_pattern_set_extend(rv, extend);
    cairo_pattern_set_filter(rv, cairo_pattern_get_filter(pattern));
    cairo_pattern_set_matrix(rv, &matrix);
    return rv;
}

CairoDrawing::CairoDrawing(cairo_t* cr, const cairo_matrix_t& source_matrix, cairo_pattern_t* mask,
        cairo_surface_t* page, ExceptionSink* xsink) : cr(cr), source_matrix(source_matrix), mask(mask),
        target(cairo_get_group_target(cr)), image(cairo_surface_get_type(target) == CAIRO_SURFACE_TYPE_IMAGE) {
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
        // cairo does not draw, and the caller raises the exception
        return;
    }
    if (image && CairoSurfaceInfo::change(target, xsink)) {
        return;
    }
    if (page && target != page) {
        // a group of a page
        double y;
        cairo_surface_get_fallback_resolution(page, &resolution, &y);
        resolution = std::max(resolution / 72, 1.0);
    }
    new_source = prepare(cairo_get_source(cr), source_matrix, source_memory, xsink);
    if (*xsink) {
        return;
    }
    if (mask) {
        cairo_matrix_t matrix;
        cairo_get_matrix(cr, &matrix);
        new_mask = prepare(mask, matrix, mask_memory, xsink);
        if (*xsink) {
            return;
        }
        if (new_mask) {
            this->mask = new_mask;
        }
    }
    if (new_source) {
        old_source = cairo_pattern_reference(cairo_get_source(cr));
        // the new pattern belongs to the same coordinates as the old one
        cairo_matrix_t matrix;
        cairo_get_matrix(cr, &matrix);
        cairo_set_matrix(cr, &source_matrix);
        cairo_set_source(cr, new_source);
        cairo_set_matrix(cr, &matrix);
    }
}

CairoDrawing::~CairoDrawing() {
    if (old_source) {
        cairo_matrix_t matrix;
        cairo_get_matrix(cr, &matrix);
        cairo_set_matrix(cr, &source_matrix);
        cairo_set_source(cr, old_source);
        cairo_set_matrix(cr, &matrix);
        cairo_pattern_destroy(old_source);
    }
    if (new_source) {
        cairo_pattern_destroy(new_source);
    }
    if (new_mask) {
        cairo_pattern_destroy(new_mask);
    }
}

cairo_pattern_t* CairoDrawing::prepare(cairo_pattern_t* pattern, const cairo_matrix_t& matrix,
        CairoReservation& memory, ExceptionSink* xsink) {
    cairo_surface_t* surface;
    if (cairo_pattern_get_surface(pattern, &surface) != CAIRO_STATUS_SUCCESS
        || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        // a color, a gradient, or an error that cairo reports
        return nullptr;
    }
    CairoSurfaceInfo* info = CairoSurfaceInfo::get(surface, xsink);
    CairoSurfaceInfo* target_info = info ? CairoSurfaceInfo::get(target, xsink) : nullptr;
    if (!target_info) {
        return nullptr;
    }
    cairo_surface_type_t type = cairo_surface_get_type(surface);
    if (type == CAIRO_SURFACE_TYPE_IMAGE) {
        if (!image) {
            target_info->keep(info->memory);
        }
        return nullptr;
    }
    if (type != CAIRO_SURFACE_TYPE_RECORDING) {
        // cairo draws the page to an image of its own, which is copied here
        double w = ceil(info->width);
        double h = ceil(info->height);
        return makeImage(pattern, 0, 0, w, h, w, h, info->getLevels() + 1, xsink);
    }

    // from the coordinates of the recording to the target
    cairo_matrix_t pattern_matrix, m;
    cairo_pattern_get_matrix(pattern, &pattern_matrix);
    m = pattern_matrix;
    // the matrix of a pattern can always be inverted
    cairo_matrix_invert(&m);
    cairo_matrix_multiply(&m, &m, &matrix);

    cairo_extend_t extend = cairo_pattern_get_extend(pattern);
    cairo_rectangle_t extents;
    bool has_extents = cairo_recording_surface_get_extents(surface, &extents);
    double x = 0, y = 0, width = 0, height = 0;
    if (has_extents) {
        // cairo uses whole numbers, too
        x = floor(extents.x);
        y = floor(extents.y);
        width = ceil(extents.x + extents.width) - x;
        height = ceil(extents.y + extents.height) - y;
    }
    bool page = !image && cairo_surface_get_type(target) != CAIRO_SURFACE_TYPE_RECORDING;
    double scale = get_scale(m);
    // a recording without borders, or without a size, is not repeated
    bool once = extend == CAIRO_EXTEND_NONE || !(width > 0) || !(height > 0);
    if ((page || (image && once)) && info->checkText(scale, xsink)) {
        return nullptr;
    }
    if (once) {
        if (image) {
            // each image that cairo makes is as large as the part of the target that is drawn to
            cairo_matrix_t user;
            cairo_get_matrix(cr, &user);
            cairo_identity_matrix(cr);
            double x1, y1, x2, y2;
            cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
            cairo_set_matrix(cr, &user);
            double w = x2 - x1, h = y2 - y1;
            if (has_extents) {
                double tw, th;
                transformed_size(m, x, y, fabs(width), fabs(height), tw, th);
                w = std::min(w, tw);
                h = std::min(h, th);
            }
            if (w > 0 && h > 0 && memory.reserve(ceil(w) * ceil(h) * 4 * info->getLevels(), "drawing the recording",
                xsink)) {
                return nullptr;
            }
        } else {
            target_info->addRecording(*info, scale, 0, 0);
            if (page) {
                cairo_limit_fallback(target, *target_info);
            }
        }
        return nullptr;
    }

    if (page) {
        // the page repeats the recording itself; only a part of the page that is written as an image needs one
        double w, h;
        transformed_size(m, x, y, width, height, w, h);
        target_info->addRecording(*info, scale, w, h);
        cairo_limit_fallback(target, *target_info);
        return nullptr;
    }

    double pixel_width, pixel_height;
    transformed_size(m, x, y, width, height, pixel_width, pixel_height);
    double larger = std::min(resolution, std::max(info->getMaxScale() / scale, 1.0));
    double large_width = ceil(pixel_width * larger);
    double large_height = ceil(pixel_height * larger);
    if (large_width <= CairoMaxSide && large_height <= CairoMaxSide && large_width * large_height <= CairoMaxPixels) {
        pixel_width = large_width;
        pixel_height = large_height;
    }
    cairo_pattern_t* rv = makeImage(pattern, x, y, width, height, std::max(pixel_width, 1.0),
        std::max(pixel_height, 1.0), info->getLevels(), xsink);
    // the image can have more pixels than the target: it is smoothed only if the recording is made smaller, as cairo
    // does it
    if (rv && cairo_pattern_get_filter(pattern) == CAIRO_FILTER_GOOD && !cairo_matrix_invert(&m)
        && hypot(m.xx, m.xy) < 1 / 0.75 && hypot(m.yx, m.yy) < 1 / 0.75) {
        cairo_pattern_set_filter(rv, CAIRO_FILTER_BILINEAR);
    }
    return rv;
}

cairo_pattern_t* CairoDrawing::makeImage(cairo_pattern_t* pattern, double x, double y, double width, double height,
        double pixel_width, double pixel_height, double levels, ExceptionSink* xsink) {
    // also refuses values that are not a number
    if (!(pixel_width <= CairoMaxSide) || !(pixel_height <= CairoMaxSide)) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "an image can have up to " QLLD " pixels on each side, not %g x %g; "
            "it is needed to draw a page, or a recording that is repeated", +CairoMaxSide, pixel_width, pixel_height);
        return nullptr;
    }
    int w = static_cast<int>(pixel_width);
    int h = static_cast<int>(pixel_height);
    if (cairo_check_image_size(w, h, xsink)) {
        return nullptr;
    }
    cairo_surface_t* surface;
    cairo_pattern_get_surface(pattern, &surface);
    CairoSurfaceInfo* info = CairoSurfaceInfo::get(surface, xsink);
    if (!info || info->checkText(std::max(w / width, h / height), xsink)) {
        return nullptr;
    }
    double bytes = pixel_width * pixel_height * 4;
    CairoReservation memory, drawing;
    if (memory.reserve(bytes, "the image of a surface that is drawn", xsink)
        || drawing.reserve(bytes * levels, "drawing the surface to an image", xsink)) {
        return nullptr;
    }
    cairo_surface_t* new_image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    ON_BLOCK_EXIT(cairo_surface_destroy, new_image);
    cairo_t* image_cr = cairo_create(new_image);
    ON_BLOCK_EXIT(cairo_destroy, image_cr);
    cairo_scale(image_cr, w / width, h / height);
    cairo_set_source_surface(image_cr, surface, -x, -y);
    cairo_pattern_set_filter(cairo_get_source(image_cr), cairo_pattern_get_filter(pattern));
    cairo_set_operator(image_cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(image_cr);
    cairo_status_t status = cairo_status(image_cr);
    if (status != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "failed to draw a surface to an image: %s",
            cairo_status_to_string(status));
        return nullptr;
    }
    if (memory.attach(new_image, xsink)) {
        return nullptr;
    }
    if (!image) {
        CairoSurfaceInfo::get(target, xsink)->keep(CairoSurfaceInfo::get(new_image, xsink)->memory);
    }
    cairo_matrix_t matrix, step;
    cairo_pattern_get_matrix(pattern, &matrix);
    cairo_matrix_init(&step, w / width, 0, 0, h / height, -x * w / width, -y * h / height);
    cairo_matrix_multiply(&matrix, &matrix, &step);
    return copy_pattern(pattern, new_image, cairo_pattern_get_extend(pattern), matrix);
}
