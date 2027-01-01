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

#include <cstring>

//! The pixels of an inch in CSS and SVG; librsvg uses 90 if nothing is set
constexpr double CairoSvgDpi = 96;

//! Sets a length of the outermost element with a style sheet of the user
inline bool cairo_svg_set_length(RsvgHandle* handle, const char* name, const char* value, const char* priority) {
    gchar* css = g_strconcat(":root { ", name, ": ", value, priority, "; }", nullptr);
    const bool rv = rsvg_handle_set_stylesheet(handle, reinterpret_cast<const guint8*>(css), strlen(css), nullptr);
    g_free(css);
    return rv;
}

//! Returns the font size of the outermost element in pixels, which librsvg has no function for
/** @param handle the document; its resolution must be set
    @param name the side that is a percentage, "width" or "height"; it has the size of the font while librsvg calculates
    the size of the document, which it can do then
    @param percentage the length of that side
*/
inline double cairo_svg_get_font_size(RsvgHandle* handle, const char* name, double percentage) {
    double width, height;
    const bool ok = cairo_svg_set_length(handle, name, "1em", " !important")
        && rsvg_handle_get_intrinsic_size_in_pixels(handle, &width, &height);
    char number[G_ASCII_DTOSTR_BUF_SIZE + 1];
    // it does not depend on the locale
    g_ascii_dtostr(number, G_ASCII_DTOSTR_BUF_SIZE, percentage * 100);
    strcat(number, "%");
    cairo_svg_set_length(handle, name, number, "");
    // the default of librsvg, if the document insists on the percentage
    return !ok ? 12 : *name == 'w' ? width : height;
}

//! Returns a length in pixels
/** @param length what the document has
    @param whole what 100% is
    @param font_size what an em is
*/
inline double cairo_svg_get_pixels(const RsvgLength& length, double whole, double font_size) {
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
        case RSVG_UNIT_EM:
            return length.length * font_size;
        default:
            // librsvg takes half an em for the other units that depend on the font
            return length.length * font_size / 2;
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
    const bool relative_width = rw.unit == RSVG_UNIT_PERCENT;
    const bool relative_height = rh.unit == RSVG_UNIT_PERCENT;
    double font_size = 0;
    if (relative_width != relative_height) {
        font_size = relative_width ? cairo_svg_get_font_size(handle, "width", rw.length)
            : cairo_svg_get_font_size(handle, "height", rh.length);
    }
    width = cairo_svg_get_pixels(rw, box.width, font_size);
    height = cairo_svg_get_pixels(rh, box.height, font_size);
    if (valid_box) {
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
