/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoDrawing.h limits for surfaces that are drawn to other surfaces */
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

#ifndef QORE_CAIRO_DRAWING_H
#define QORE_CAIRO_DRAWING_H

#include "CairoMemory.h"

#include <qore/Qore.h>

#include <cairo.h>

//! One drawing call: what cairo makes images of is checked and counted before
/** cairo makes images of recordings and pages when they are drawn, and copies of the images that a recording or a page
    refers to.  It doesn't tell their size, so this class
    - draws a recording that is repeated, and a page, to an image itself; the image is used in their place;
    - counts the images that cairo makes while it draws a recording, one for each recording in a recording;
    - lets the memory of an image count for each surface that refers to it.

    The source of the context is the one of the caller again when the object is destroyed.
*/
class CairoDrawing {
public:
    //! Prepares the call
    /** @param cr the context
        @param source_matrix the matrix of the context when its source was set
        @param mask the pattern that the source is drawn through, if any
        @param page the page that the context was made for, if any
        @param xsink an exception is raised if the call must not be made
    */
    DLLLOCAL CairoDrawing(cairo_t* cr, const cairo_matrix_t& source_matrix, cairo_pattern_t* mask,
        cairo_surface_t* page, ExceptionSink* xsink);
    DLLLOCAL CairoDrawing(const CairoDrawing&) = delete;
    DLLLOCAL CairoDrawing& operator=(const CairoDrawing&) = delete;

    DLLLOCAL ~CairoDrawing();

    //! Returns the pattern to use as the mask
    DLLLOCAL cairo_pattern_t* getMask() const { return mask; }

private:
    cairo_t* cr;
    cairo_matrix_t source_matrix;
    cairo_pattern_t* mask;
    cairo_surface_t* target;
    bool image;
    //! The pixels for a unit of the target in images that a page keeps
    double resolution = 1;
    //! What takes the place of the patterns of the caller
    cairo_pattern_t* new_source = nullptr;
    cairo_pattern_t* new_mask = nullptr;
    cairo_pattern_t* old_source = nullptr;
    //! What cairo needs while it draws
    CairoReservation source_memory;
    CairoReservation mask_memory;

    //! Checks a pattern
    /** @param pattern the pattern
        @param matrix the matrix from the user's coordinates of the pattern to the target
        @param memory counts what cairo needs while it draws
        @param xsink for exceptions

        @return the pattern to use in its place, or nullptr
    */
    DLLLOCAL cairo_pattern_t* prepare(cairo_pattern_t* pattern, const cairo_matrix_t& matrix,
        CairoReservation& memory, ExceptionSink* xsink);

    //! Draws a surface to an image, and returns a pattern with it
    /** @param pattern the pattern with the surface
        @param x the left side of the part to draw
        @param y the upper side of the part to draw
        @param width the width of this part
        @param height the height of this part
        @param pixel_width the width of the image
        @param pixel_height the height of the image
        @param levels the number of images that cairo needs while it draws
        @param xsink for exceptions
    */
    DLLLOCAL cairo_pattern_t* makeImage(cairo_pattern_t* pattern, double x, double y, double width, double height,
        double pixel_width, double pixel_height, double levels, ExceptionSink* xsink);
};

#endif
