/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoSvgSize.h the size of an SVG document in pixels */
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

#ifndef QORE_CAIRO_SVG_SIZE_H
#define QORE_CAIRO_SVG_SIZE_H

#include <librsvg/rsvg.h>

//! The pixels of an inch in CSS and SVG; librsvg uses 90 if nothing is set
constexpr double CairoSvgDpi = 96;

//! Returns a length in pixels
/** @param length what the document has
    @param whole what 100% is
*/
inline double cairo_svg_get_pixels(const RsvgLength& length, double whole) {
    switch (length.unit) {
        case RSVG_UNIT_PERCENT:
            return length.length * whole;
        case RSVG_UNIT_IN:
            return length.length * CairoSvgDpi;
        case RSVG_UNIT_CM:
            return length.length * CairoSvgDpi / 2.54;
        case RSVG_UNIT_MM:
            return length.length * CairoSvgDpi / 25.4;
        case RSVG_UNIT_PT:
            return length.length * CairoSvgDpi / 72;
        case RSVG_UNIT_PC:
            return length.length * CairoSvgDpi / 6;
        case RSVG_UNIT_PX:
            return length.length;
        default:
            // relative to the font, whose size librsvg only uses if neither length is a percentage: its default is 12
            return length.length * (length.unit == RSVG_UNIT_EM ? 12 : 6);
    }
}

//! Returns the size of a document that librsvg cannot calculate
inline void cairo_svg_get_relative_size(RsvgHandle* handle, double& width, double& height) {
    gboolean has_width, has_height, has_box;
    // librsvg before 2.54 does not set a length that the document does not have
    RsvgLength rw = {1, RSVG_UNIT_PERCENT};
    RsvgLength rh = {1, RSVG_UNIT_PERCENT};
    RsvgRectangle box = {0, 0, 0, 0};
    rsvg_handle_get_intrinsic_dimensions(handle, &has_width, &rw, &has_height, &rh, &has_box, &box);
    const bool valid_box = has_box && box.width > 0 && box.height > 0;
    if (!valid_box) {
        box.width = 300;
        box.height = 150;
    }
    width = cairo_svg_get_pixels(rw, box.width);
    height = cairo_svg_get_pixels(rh, box.height);
    if (valid_box) {
        const bool relative_width = rw.unit == RSVG_UNIT_PERCENT;
        const bool relative_height = rh.unit == RSVG_UNIT_PERCENT;
        if (relative_width && rw.length == 1 && !relative_height) {
            width = height * box.width / box.height;
        } else if (relative_height && rh.length == 1 && !relative_width) {
            height = width * box.height / box.width;
        }
    }
}

//! Sets the resolution of a document, and returns its size in pixels
/** The module and the program qore-cairo-svg both use this function, so a document has the same size in both.

    A percentage, or no size, which librsvg reports as 100%, refers to the view box, and without one to 300 x 150
    pixels, as in CSS.  If only one side has a size, the other one follows from the proportions of the view box.

    The result is a finite number: librsvg reads each number as a 32-bit float, and ignores those beyond its range.
*/
inline void cairo_svg_get_size(RsvgHandle* handle, double& width, double& height) {
    rsvg_handle_set_dpi(handle, CairoSvgDpi);
    if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &width, &height)) {
        cairo_svg_get_relative_size(handle, width, height);
    }
}

#endif
