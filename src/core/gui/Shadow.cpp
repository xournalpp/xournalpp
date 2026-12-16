#include "Shadow.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <graphene.h>

#include "util/Assert.h"

#include "ShadowCode.c"

namespace {
using u8ptr = const unsigned char*;

constexpr int PATTERN_LENGTH = 200;  ///< Why not?

constexpr uint32_t premulArgb32(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const auto premul = [a](uint8_t c) -> uint32_t { return (static_cast<uint32_t>(c) * a + 127U) / 255U; };
    return (static_cast<uint32_t>(a) << 24) | (premul(r) << 16) | (premul(g) << 8) | premul(b);
}

xoj::util::CairoSurfaceSPtr createShadowEdgeSurface(int halfWidth, int halfHeight, const unsigned char* edge,
                                                    uint8_t r = 0, uint8_t g = 0, uint8_t b = 0) {
    const int w = halfWidth * 2;
    const int h = halfHeight * 2;
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h), xoj::util::adopt);
    cairo_surface_flush(surf.get());
    uint8_t* data = cairo_image_surface_get_data(surf.get());
    const int stride = cairo_image_surface_get_stride(surf.get());
    xoj_assert(data != nullptr && stride >= w * 4);

    for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(data + static_cast<std::ptrdiff_t>(y) * stride);
        const unsigned char* srcRow = edge + static_cast<std::ptrdiff_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            row[x] = premulArgb32(r, g, b, srcRow[x]);
        }
    }
    cairo_surface_mark_dirty(surf.get());
    return surf;
}

xoj::util::CairoSurfaceSPtr createShadowStripSurface(int width, int height, const unsigned char* alphas, int count,
                                                     bool horizontal, uint8_t r = 0, uint8_t g = 0, uint8_t b = 0) {
    xoj_assert(horizontal ? (height == count) : (width == count));
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height), xoj::util::adopt);
    cairo_surface_flush(surf.get());
    uint8_t* data = cairo_image_surface_get_data(surf.get());
    const int stride = cairo_image_surface_get_stride(surf.get());
    xoj_assert(data != nullptr && stride >= width * 4);

    if (horizontal) {
        for (int y = 0; y < count; ++y) {
            auto* row = reinterpret_cast<uint32_t*>(data + static_cast<std::ptrdiff_t>(y) * stride);
            std::fill_n(row, width, premulArgb32(r, g, b, alphas[y]));
        }
    } else {
        for (int y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<uint32_t*>(data + static_cast<std::ptrdiff_t>(y) * stride);
            for (int x = 0; x < count; ++x) {
                row[x] = premulArgb32(r, g, b, alphas[x]);
            }
        }
    }
    cairo_surface_mark_dirty(surf.get());
    return surf;
}

void setPattern(cairo_t* cr, cairo_surface_t* patt, double offsetX, double offsetY) {
    cairo_pattern_t* p = cairo_pattern_create_for_surface(patt);
    cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
    cairo_matrix_t m;
    cairo_matrix_init_translate(&m, -offsetX, -offsetY);
    cairo_pattern_set_matrix(p, &m);
    cairo_set_source(cr, p);
    cairo_pattern_destroy(p);
}

xoj::util::GObjectSPtr<GdkTexture> textureFromCairoSurface(cairo_surface_t* surf) {
    cairo_surface_flush(surf);
    const int w = cairo_image_surface_get_width(surf);
    const int h = cairo_image_surface_get_height(surf);
    const auto stride = static_cast<gsize>(cairo_image_surface_get_stride(surf));
    const gsize totalBytes = stride * static_cast<gsize>(h);
    auto* copy = static_cast<uint8_t*>(g_malloc(totalBytes));
    std::memcpy(copy, cairo_image_surface_get_data(surf), totalBytes);
    auto* bytes = g_bytes_new_take(copy, totalBytes);
    xoj::util::GObjectSPtr<GdkTexture> tex(gdk_memory_texture_new(w, h, GDK_MEMORY_DEFAULT, bytes, stride),
                                           xoj::util::adopt);
    g_bytes_unref(bytes);
    return tex;
}

xoj::util::GObjectSPtr<GdkTexture> makeShadowStripTexture(const unsigned char* alphas, int count, bool horizontal) {
    const int w = horizontal ? 1 : count;
    const int h = horizontal ? count : 1;
    auto surf = createShadowStripSurface(w, h, alphas, count, horizontal);
    return textureFromCairoSurface(surf.get());
}
}  // namespace

Shadow& Shadow::getInstance() {
    static Shadow instance;
    return instance;
}

Shadow::Shadow() {
    const int sBrSize = shadowBottomRightSize;
    const int sTlSize = shadowTopLeftSize;

    this->edgeTopLeft = createShadowEdgeSurface(sTlSize, sTlSize, reinterpret_cast<u8ptr>(shadowEdge1));
    this->edgeTopRight = createShadowEdgeSurface(sBrSize, sTlSize, reinterpret_cast<u8ptr>(shadowEdge2));
    this->edgeBottomRight = createShadowEdgeSurface(sBrSize, sBrSize, reinterpret_cast<u8ptr>(shadowEdge3));
    this->edgeBottomLeft = createShadowEdgeSurface(sTlSize, sBrSize, reinterpret_cast<u8ptr>(shadowEdge4));
}

auto Shadow::getShadowBottomRightSize() -> int { return shadowBottomRightSize; }

auto Shadow::getShadowTopLeftSize() -> int { return shadowTopLeftSize; }

void Shadow::paintEdge(cairo_t* cr, cairo_surface_t* image, int x, int y, int width, int height) {
    cairo_set_source_surface(cr, image, x - width, y - height);
    cairo_rectangle(cr, x - width, y - height, width * 2, height * 2);
    cairo_fill(cr);
}

void Shadow::drawShadowTop(cairo_t* cr, int x, int y, int width) {
    if (!this->top) {
        this->top = createShadowStripSurface(PATTERN_LENGTH, shadowTopLeftSize, shadowTopLeft, shadowTopLeftSize, true);
    }

    setPattern(cr, this->top.get(), x + shadowTopLeftSize, y - shadowTopLeftSize);
    cairo_rectangle(cr, x + shadowTopLeftSize, y - shadowTopLeftSize, width - 2 * shadowTopLeftSize, shadowTopLeftSize);
    cairo_fill(cr);
}

void Shadow::drawShadowLeft(cairo_t* cr, int x, int y, int height) {
    if (!this->left) {
        this->left =
                createShadowStripSurface(shadowTopLeftSize, PATTERN_LENGTH, shadowTopLeft, shadowTopLeftSize, false);
    }

    setPattern(cr, this->left.get(), x - shadowTopLeftSize, y + shadowTopLeftSize);
    cairo_rectangle(cr, x - shadowTopLeftSize, y + shadowTopLeftSize, shadowTopLeftSize,
                    height - 2 * shadowTopLeftSize);
    cairo_fill(cr);
}

void Shadow::drawShadowRight(cairo_t* cr, int x, int y, int height) {
    if (!this->right) {
        this->right = createShadowStripSurface(shadowBottomRightSize, PATTERN_LENGTH, shadowBottomRight,
                                               shadowBottomRightSize, false);
    }

    setPattern(cr, this->right.get(), x, y + shadowBottomRightSize);
    cairo_rectangle(cr, x, y + shadowBottomRightSize, shadowBottomRightSize, height - 2 * shadowBottomRightSize);
    cairo_fill(cr);
}

void Shadow::drawShadowBottom(cairo_t* cr, int x, int y, int width) {
    if (!this->bottom) {
        this->bottom = createShadowStripSurface(PATTERN_LENGTH, shadowBottomRightSize, shadowBottomRight,
                                                shadowBottomRightSize, true);
    }

    setPattern(cr, this->bottom.get(), x + shadowBottomRightSize, y);
    cairo_rectangle(cr, x + shadowBottomRightSize, y, width - 2 * shadowBottomRightSize, shadowBottomRightSize);
    cairo_fill(cr);
}

void Shadow::drawShadowImpl(cairo_t* cr, int x, int y, int width, int height) {
    const int sBrSize = shadowBottomRightSize;
    const int sTlSize = shadowTopLeftSize;

    drawShadowTop(cr, x, y, width - 3);
    drawShadowLeft(cr, x, y, height - 3);
    drawShadowRight(cr, x + width, y - 4, height + 5);
    drawShadowBottom(cr, x - 4, y + height, width + 5);

    paintEdge(cr, this->edgeTopLeft.get(), x, y, sTlSize, sTlSize);
    paintEdge(cr, this->edgeTopRight.get(), x + width + 1, y, sBrSize, sTlSize);
    paintEdge(cr, this->edgeBottomLeft.get(), x, y + height + 1, sTlSize, sBrSize);
    paintEdge(cr, this->edgeBottomRight.get(), x + width + 1, y + height + 1, sBrSize, sBrSize);
}

void Shadow::drawShadow(cairo_t* cr, int x, int y, int width, int height) {
    getInstance().drawShadowImpl(cr, x, y, width, height);
}

void Shadow::ensureTextures() {
    if (this->texEdgeTopLeft) {
        return;
    }
    this->texEdgeTopLeft = textureFromCairoSurface(this->edgeTopLeft.get());
    this->texEdgeTopRight = textureFromCairoSurface(this->edgeTopRight.get());
    this->texEdgeBottomLeft = textureFromCairoSurface(this->edgeBottomLeft.get());
    this->texEdgeBottomRight = textureFromCairoSurface(this->edgeBottomRight.get());
    this->texTop = makeShadowStripTexture(shadowTopLeft, shadowTopLeftSize, true);
    this->texLeft = makeShadowStripTexture(shadowTopLeft, shadowTopLeftSize, false);
    this->texRight = makeShadowStripTexture(shadowBottomRight, shadowBottomRightSize, false);
    this->texBottom = makeShadowStripTexture(shadowBottomRight, shadowBottomRightSize, true);
}

void Shadow::drawShadowNodesImpl(GtkSnapshot* snapshot, double x, double y, int width, int height) {
    const int sBrSize = shadowBottomRightSize;
    const int sTlSize = shadowTopLeftSize;

    const int topW = width - 3 - 2 * sTlSize;
    const int leftH = height - 3 - 2 * sTlSize;
    const int rightH = height + 5 - 2 * sBrSize;
    const int bottomW = width + 5 - 2 * sBrSize;

    if (topW <= 0 || leftH <= 0 || rightH <= 0 || bottomW <= 0) {
        const auto bounds = GRAPHENE_RECT_INIT(static_cast<float>(x - sTlSize), static_cast<float>(y - sTlSize),
                                               static_cast<float>(width + sTlSize + sBrSize + 2),
                                               static_cast<float>(height + sTlSize + sBrSize + 2));
        auto* cr = gtk_snapshot_append_cairo(snapshot, &bounds);
        cairo_translate(cr, x, y);
        drawShadowImpl(cr, 0, 0, width, height);
        cairo_destroy(cr);
        return;
    }

    ensureTextures();

    const auto appendStrip = [&](GdkTexture* tex, double rx, double ry, int rw, int rh) {
        const auto rect = GRAPHENE_RECT_INIT(static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rw),
                                             static_cast<float>(rh));
        gtk_snapshot_append_scaled_texture(snapshot, tex, GSK_SCALING_FILTER_LINEAR, &rect);
    };
    const auto appendCorner = [&](GdkTexture* tex, double cx, double cy, int cw, int ch) {
        const auto rect = GRAPHENE_RECT_INIT(static_cast<float>(cx - cw), static_cast<float>(cy - ch),
                                             static_cast<float>(cw * 2), static_cast<float>(ch * 2));
        gtk_snapshot_append_texture(snapshot, tex, &rect);
    };

    appendStrip(this->texTop.get(), x + sTlSize, y - sTlSize, topW, sTlSize);
    appendStrip(this->texLeft.get(), x - sTlSize, y + sTlSize, sTlSize, leftH);
    appendStrip(this->texRight.get(), x + width, y - 4 + sBrSize, sBrSize, rightH);
    appendStrip(this->texBottom.get(), x - 4 + sBrSize, y + height, bottomW, sBrSize);

    appendCorner(this->texEdgeTopLeft.get(), x, y, sTlSize, sTlSize);
    appendCorner(this->texEdgeTopRight.get(), x + width + 1, y, sBrSize, sTlSize);
    appendCorner(this->texEdgeBottomLeft.get(), x, y + height + 1, sTlSize, sBrSize);
    appendCorner(this->texEdgeBottomRight.get(), x + width + 1, y + height + 1, sBrSize, sBrSize);
}

void Shadow::drawShadowNodes(GtkSnapshot* snapshot, double x, double y, int width, int height) {
    getInstance().drawShadowNodesImpl(snapshot, x, y, width, height);
}
