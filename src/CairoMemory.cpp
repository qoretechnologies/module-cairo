/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file CairoMemory.cpp limits for the memory of pictures and documents */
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

#include "CairoMemory.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

static const cairo_user_data_key_t info_key = {0};
static const cairo_user_data_key_t output_key = {0};

// more than this is not asked for: the number would not fit
constexpr double CairoMaxReservation = 9e18;

static void free_info(void* info) {
    delete static_cast<CairoSurfaceInfo*>(info);
}

static void free_output(void* out) {
    delete static_cast<CairoOutput*>(out);
}

// q_sb_malloc() ends the process if the system has no memory, so this is tried before
static bool can_allocate(size_t size) {
    // volatile: a compiler can remove an allocation that nothing uses
    void* volatile p = malloc(size);
    bool rv = p != nullptr;
    free(p);
    return rv;
}

double cairo_get_memory_limit() {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
    return smh ? static_cast<double>(std::max(smh->getMemoryLimit(), static_cast<int64>(0))) : 0;
}

int CairoReservation::reserve(double bytes, const char* what, ExceptionSink* xsink) {
    q_sb_free(block);
    block = nullptr;
    this->size = 0;
    size_t size = bytes < 1 ? 1 : static_cast<size_t>(bytes);
    if (!(bytes < CairoMaxReservation) || !can_allocate(size)) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "%s needs %.0f bytes of memory, which the system does not have",
            what, bytes);
        return -1;
    }
    block = q_sb_malloc(size, xsink);
    if (!block) {
        return -1;
    }
    this->size = bytes;
    return 0;
}

int CairoReservation::attach(cairo_surface_t* surface, ExceptionSink* xsink) {
    CairoSurfaceInfo* info = CairoSurfaceInfo::get(surface, xsink);
    if (!info) {
        return -1;
    }
    info->memory = std::make_shared<CairoReservation>(std::move(*this));
    return 0;
}

CairoSurfaceInfo* CairoSurfaceInfo::get(cairo_surface_t* surface, ExceptionSink* xsink) {
    auto* info = static_cast<CairoSurfaceInfo*>(cairo_surface_get_user_data(surface, &info_key));
    if (info) {
        return info;
    }
    std::unique_ptr<CairoSurfaceInfo> new_info(new CairoSurfaceInfo);
    if (cairo_surface_set_user_data(surface, &info_key, new_info.get(), free_info) != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "surface error: %s",
            cairo_status_to_string(cairo_surface_status(surface)));
        return nullptr;
    }
    return new_info.release();
}

int CairoSurfaceInfo::change(cairo_surface_t* surface, ExceptionSink* xsink) {
    CairoSurfaceInfo* info = get(surface, xsink);
    if (!info) {
        return -1;
    }
    if (info->memory && info->memory.use_count() > 1) {
        CairoReservation memory;
        if (memory.reserve(info->memory->getSize(), "a copy of the image", xsink)) {
            return -1;
        }
        info->memory = std::make_shared<CairoReservation>(std::move(memory));
    }
    return 0;
}

void CairoSurfaceInfo::clear(cairo_surface_t* surface) {
    auto* info = static_cast<CairoSurfaceInfo*>(cairo_surface_get_user_data(surface, &info_key));
    if (info) {
        info->images.clear();
        info->text_size = 0;
    }
}

void CairoSurfaceInfo::nextPage(cairo_surface_t* surface) {
    clear(surface);
    auto* info = static_cast<CairoSurfaceInfo*>(cairo_surface_get_user_data(surface, &info_key));
    if (info) {
        cairo_limit_fallback(surface, *info);
    }
}

double CairoSurfaceInfo::getMaxScale() const {
    return text_size > 0 && cairo_get_memory_limit() ? CairoMaxGlyphSize / text_size : HUGE_VAL;
}

int CairoSurfaceInfo::checkText(double scale, ExceptionSink* xsink) const {
    // the reserve is for the last digits of the matrix
    if (scale <= getMaxScale() * 1.001) {
        return 0;
    }
    xsink->raiseException("CAIRO-LIMIT-ERROR", "text in a recording surface or a page would be drawn with a size of %g "
        "pixels; with a memory limit, up to %g are possible: use textPath() and fill() for text that is drawn larger",
        text_size * scale, +CairoMaxGlyphSize);
    return -1;
}

void CairoSurfaceInfo::addRecording(const CairoSurfaceInfo& recording, double scale, double tile_width,
        double tile_height) {
    addText(recording.text_size * scale);
    if (this != &recording) {
        images.insert(recording.images.begin(), recording.images.end());
    }
    if (tile_width > 0) {
        tiles = std::max(tiles, tile_width * tile_height * recording.getLevels());
        tile_side = std::max(tile_side, std::max(tile_width, tile_height));
    } else {
        levels = std::max(levels, recording.getLevels() + 1);
    }
}

int CairoOutput::attach(CairoOutput* out, cairo_surface_t* surface, ExceptionSink* xsink) {
    if (cairo_surface_set_user_data(surface, &output_key, out, free_output) != CAIRO_STATUS_SUCCESS) {
        xsink->raiseException("CAIRO-ERROR", "surface error: %s",
            cairo_status_to_string(cairo_surface_status(surface)));
        // the surface can live longer than the object that it writes to
        cairo_surface_finish(surface);
        delete out;
        return -1;
    }
    return 0;
}

cairo_status_t CairoOutput::write(void* closure, const unsigned char* data, unsigned int length) {
    auto* out = static_cast<CairoOutput*>(closure);
    if (out->failed) {
        return CAIRO_STATUS_WRITE_ERROR;
    }
    if (length > out->capacity - out->size) {
        size_t capacity = out->capacity + out->capacity / 2;
        if (capacity < out->size + length) {
            capacity = out->size + length;
        }
        if (capacity < 4096) {
            capacity = 4096;
        }
        // the callback can be called while the last user of the surface goes away: the error is raised by check()
        ExceptionSink xsink;
        void* p = can_allocate(capacity) ? q_sb_realloc(out->data, capacity, &xsink) : nullptr;
        xsink.clear();
        if (!p) {
            out->failed = true;
            return CAIRO_STATUS_WRITE_ERROR;
        }
        out->data = static_cast<unsigned char*>(p);
        out->capacity = capacity;
    }
    if (length) {
        memcpy(out->data + out->size, data, length);
        out->size += length;
    }
    return CAIRO_STATUS_SUCCESS;
}

int CairoOutput::check(ExceptionSink* xsink) const {
    if (!failed) {
        return 0;
    }
    xsink->raiseException("CAIRO-LIMIT-ERROR", "there is not enough memory for the output, or the memory limit of the "
        "sandbox does not allow it, after " QLLD " bytes", static_cast<int64>(size));
    return -1;
}

BinaryNode* CairoOutput::get() const {
    BinaryNode* rv = new BinaryNode;
    if (size) {
        rv->append(data, size);
    }
    return rv;
}

int cairo_check_image_size(int64 width, int64 height, ExceptionSink* xsink) {
    if (width <= 0 || height <= 0) {
        xsink->raiseException("CAIRO-ERROR", "image dimensions must be positive (" QLLD " x " QLLD ")", width, height);
        return -1;
    }
    if (width > CairoMaxSide || height > CairoMaxSide || width * height > CairoMaxPixels) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "an image can have up to " QLLD " pixels on each side and " QLLD
            " in all, not " QLLD " x " QLLD, +CairoMaxSide, +CairoMaxPixels, width, height);
        return -1;
    }
    return 0;
}

int cairo_check_page_size(double width, double height, ExceptionSink* xsink) {
    // also refuses values that are not a number
    if (!(width > 0) || !(height > 0)) {
        xsink->raiseException("CAIRO-ERROR", "surface dimensions must be positive (%.2f x %.2f)", width, height);
        return -1;
    }
    if (width > CairoMaxPageSide || height > CairoMaxPageSide) {
        xsink->raiseException("CAIRO-LIMIT-ERROR", "a page can have up to %.0f points on each side, not %g x %g",
            +CairoMaxPageSide, width, height);
        return -1;
    }
    return 0;
}

void cairo_limit_fallback(cairo_surface_t* surface, const CairoSurfaceInfo& info) {
    // the default of cairo; the size is in points, of which an inch has 72
    double resolution = 300;
    // cairo needs such an image, and one for each recording in a recording, or a copy; it doesn't say when it makes
    // them: with a memory limit, they are at most a quarter of it
    double max_memory = CairoMaxFallbackMemory;
    double limit = cairo_get_memory_limit();
    if (limit > 0) {
        max_memory = std::min(max_memory, limit / 4);
    }
    double max_pixels = std::min(+CairoMaxFallbackPixels, max_memory / (4 * (1 + info.getLevels())));
    double pixels = (info.width * resolution / 72) * (info.height * resolution / 72);
    if (pixels > max_pixels) {
        resolution *= sqrt(max_pixels / pixels);
    }
    // no side longer than cairo's largest image
    double side = std::max(std::max(info.width, info.height), info.getTileSide()) * resolution / 72;
    if (side > CairoMaxSide - 2) {
        resolution *= (CairoMaxSide - 2) / side;
    }
    // cairo keeps the image of each character that it draws to such an image
    if (limit > 0 && info.getTextSize() * resolution / 72 > CairoMaxGlyphSize) {
        // cairo takes no 0
        resolution = std::max(CairoMaxGlyphSize * 72 / info.getTextSize(), 1e-30);
    }
    cairo_surface_set_fallback_resolution(surface, resolution, resolution);
}

int cairo_pixel_size(cairo_format_t format) {
    switch (format) {
        case CAIRO_FORMAT_A8:
        case CAIRO_FORMAT_A1:
            return 1;
        case CAIRO_FORMAT_RGB16_565:
            return 2;
        case CAIRO_FORMAT_ARGB32:
        case CAIRO_FORMAT_RGB24:
        case CAIRO_FORMAT_RGB30:
            return 4;
        default:
            // the formats with floating-point values, which cairo has since 1.17
            return 16;
    }
}
