/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoMemory.h limits for the memory of pictures and documents */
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

#ifndef QORE_CAIRO_MEMORY_H
#define QORE_CAIRO_MEMORY_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <cairo.h>

#include <cstddef>
#include <memory>
#include <set>

//! The longest side of an image in pixels; the most that cairo can handle
constexpr int64 CairoMaxSide = 32767;

//! The most pixels of an image
constexpr int64 CairoMaxPixels = 256 * 1024 * 1024;

//! The longest side of a page or an SVG document in points
constexpr double CairoMaxPageSide = 1000000;

//! The most pixels of a part of a page that is written as an image: A3 with 300 pixels per inch
constexpr double CairoMaxFallbackPixels = 18000000;

//! The most memory for the images that are needed for such a part of a page
constexpr double CairoMaxFallbackMemory = 256.0 * 1024 * 1024;

//! Text that is larger than this, in pixels, is drawn as shapes: cairo keeps the image of each character that it draws
constexpr double CairoMaxGlyphSize = 64;

//! Memory that another library allocates, counted for the memory limit of the sandbox that governs the calling code
/** The library's own allocation can't be counted, so a block of the same size is allocated here and never touched: it
    needs address space only.  The block is allocated first, so what does not fit is refused before the library
    allocates it.
*/
class CairoReservation {
public:
    DLLLOCAL CairoReservation() = default;
    DLLLOCAL CairoReservation(const CairoReservation&) = delete;
    DLLLOCAL CairoReservation& operator=(const CairoReservation&) = delete;

    DLLLOCAL CairoReservation(CairoReservation&& old) noexcept : block(old.block), size(old.size) {
        old.block = nullptr;
        old.size = 0;
    }

    DLLLOCAL ~CairoReservation() {
        q_sb_free(block);
    }

    //! Counts the given number of bytes
    /** @return 0 = OK, -1 = an exception was raised: \c SANDBOX-MEMORY-LIMIT, or \c CAIRO-LIMIT-ERROR if there is not
        so much memory
    */
    DLLLOCAL int reserve(double bytes, const char* what, ExceptionSink* xsink);

    //! Leaves the memory to a surface: it counts until cairo has freed the surface, whoever still uses it
    /** @return 0 = OK, -1 = an exception was raised
    */
    DLLLOCAL int attach(cairo_surface_t* surface, ExceptionSink* xsink);

    //! Returns the number of bytes that are counted
    DLLLOCAL double getSize() const { return size; }

private:
    void* block = nullptr;
    double size = 0;
};

//! What the module knows of a cairo surface; it belongs to the cairo surface
class CairoSurfaceInfo {
public:
    //! The memory of an image; cairo makes a copy of an image for a recording or a page only when the image changes or
    //! is freed, so until then this counts once for all of them
    std::shared_ptr<CairoReservation> memory;

    //! The size of a page
    double width = 0;
    double height = 0;

    //! Returns the object of a surface; it is made if there is none
    /** @return nullptr = an exception was raised
    */
    DLLLOCAL static CairoSurfaceInfo* get(cairo_surface_t* surface, ExceptionSink* xsink);

    //! Must be called before an image is changed: a surface that refers to it keeps a copy of what it is now
    /** @return 0 = OK, -1 = an exception was raised
    */
    DLLLOCAL static int change(cairo_surface_t* surface, ExceptionSink* xsink);

    //! Must be called when a surface is finished: it doesn't refer to anything anymore
    DLLLOCAL static void clear(cairo_surface_t* surface);

    //! Must be called when a page was written: what was drawn to it has no effect on the next one
    DLLLOCAL static void nextPage(cairo_surface_t* surface);

    //! The memory of an image counts as long as this surface refers to the image
    DLLLOCAL void keep(const std::shared_ptr<CairoReservation>& image) {
        if (image) {
            images.insert(image);
        }
    }

    //! A recording is drawn to this recording or page
    /** @param recording the recording
        @param scale how much larger it is here
        @param tile_width the width of the recording on this page if it is repeated, otherwise 0
        @param tile_height its height
    */
    DLLLOCAL void addRecording(const CairoSurfaceInfo& recording, double scale, double tile_width,
        double tile_height);

    //! Text is drawn to this recording or page as characters
    /** @param size the size of the font in units of the surface
    */
    DLLLOCAL void addText(double size) {
        // also ignores a value that is not a number
        if (size > text_size) {
            text_size = size;
        }
    }

    //! Returns the size of the largest text in this recording or page that is not drawn as a path
    DLLLOCAL double getTextSize() const { return text_size; }

    //! Returns how much larger this recording or page can be drawn
    /** cairo keeps an image of each character, which nothing counts: there are no large ones if there is a memory limit
    */
    DLLLOCAL double getMaxScale() const;

    //! Checks the text before this recording or page is drawn to an image or a page
    /** @param scale how much larger it is there
        @param xsink for exceptions

        @return 0 = OK, -1 = an exception was raised
    */
    DLLLOCAL int checkText(double scale, ExceptionSink* xsink) const;

    //! Returns the number of images that cairo needs at the same time to draw this recording or page to an image
    /** Each of them is as large as the part of the image that is drawn to.
    */
    DLLLOCAL double getLevels() const {
        return levels + (width > 0 && height > 0 ? tiles / width / height : 0);
    }

    //! Returns the longest side of a recording that is repeated on this page
    DLLLOCAL double getTileSide() const { return tile_side; }

private:
    //! The memory of the images that are drawn to this recording or page, also those in recordings
    std::set<std::shared_ptr<CairoReservation>> images;
    double levels = 1;
    //! The area of the images of recordings that are repeated on this page
    double tiles = 0;
    double tile_side = 0;
    double text_size = 0;
};

//! The data that a surface writes; it belongs to the cairo surface, which can write until its last user is gone
class CairoOutput {
public:
    DLLLOCAL CairoOutput() = default;
    DLLLOCAL CairoOutput(const CairoOutput&) = delete;
    DLLLOCAL CairoOutput& operator=(const CairoOutput&) = delete;

    DLLLOCAL ~CairoOutput() {
        q_sb_free(data);
    }

    //! Leaves the object to the surface that writes to it
    /** The object is deleted here if this is not possible.

        @return 0 = OK, -1 = an exception was raised
    */
    DLLLOCAL static int attach(CairoOutput* out, cairo_surface_t* surface, ExceptionSink* xsink);

    //! The write callback; the closure is a CairoOutput object
    DLLLOCAL static cairo_status_t write(void* closure, const unsigned char* data, unsigned int length);

    //! Raises an exception if data did not fit; returns -1 in this case, otherwise 0
    DLLLOCAL int check(ExceptionSink* xsink) const;

    DLLLOCAL BinaryNode* get() const;

private:
    unsigned char* data = nullptr;
    size_t size = 0;
    size_t capacity = 0;
    bool failed = false;
};

//! Checks the size of an image
/** @return 0 = OK, -1 = an exception was raised
*/
DLLLOCAL int cairo_check_image_size(int64 width, int64 height, ExceptionSink* xsink);

//! Checks the size of a page or a vector image
/** @return 0 = OK, -1 = an exception was raised
*/
DLLLOCAL int cairo_check_page_size(double width, double height, ExceptionSink* xsink);

//! Returns the memory limit of the sandbox that governs the calling code; 0 = there is none
DLLLOCAL double cairo_get_memory_limit();

//! Limits the resolution of the parts of a page that are written as images, as the output format does not have them
DLLLOCAL void cairo_limit_fallback(cairo_surface_t* surface, const CairoSurfaceInfo& info);

//! Returns the number of bytes for a pixel of the given format, at least 1
DLLLOCAL int cairo_pixel_size(cairo_format_t format);

#endif
