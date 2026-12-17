#include "util/Recolor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>

#include "util/Color.h"
#include "util/raii/CairoWrappers.h"

Recolor::Recolor(const ColorU8& light, const ColorU8& dark): dark(dark), light(light) { recalcDiffAndOff(); }

const ColorU8& Recolor::getDark() const { return dark; }

const ColorU8& Recolor::getLight() const { return light; }

void Recolor::recalcDiffAndOff() {
    difference = ColorU8{
            static_cast<uint8_t>(std::abs(static_cast<int16_t>(dark.red) - static_cast<int16_t>(light.red))),
            static_cast<uint8_t>(std::abs(static_cast<int16_t>(dark.green) - static_cast<int16_t>(light.green))),
            static_cast<uint8_t>(std::abs(static_cast<int16_t>(dark.blue) - static_cast<int16_t>(light.blue)))};

    offset = ColorU8{std::min(dark.red, light.red), std::min(dark.green, light.green), std::min(dark.blue, light.blue)};
    ref = ColorU8{
            static_cast<uint8_t>((light.red < dark.red ? 255 : 0)),
            static_cast<uint8_t>((light.green < dark.green ? 255 : 0)),
            static_cast<uint8_t>((light.blue < dark.blue ? 255 : 0)),
    };
}

ColorU8 Recolor::convertColor(const ColorU8& other) const {
    return ColorU8{
            static_cast<uint8_t>(
                    std::min(255, std::min(255, std::abs(static_cast<int>(ref.red) - static_cast<int>(other.red)) *
                                                        static_cast<int>(difference.red) / 255) +
                                          offset.red)),
            static_cast<uint8_t>(
                    std::min(255, std::min(255, std::abs(static_cast<int>(ref.green) - static_cast<int>(other.green)) *
                                                        static_cast<int>(difference.green) / 255) +
                                          offset.green)),
            static_cast<uint8_t>(
                    std::min(255, std::min(255, std::abs(static_cast<int>(ref.blue) - static_cast<int>(other.blue)) *
                                                        static_cast<int>(difference.blue) / 255) +
                                          offset.blue)),
    };
}

void Recolor::recolorCurrentCairoRegion(cairo_t* cr) const {
    const bool doDiff = (ref.red != 0 || ref.green != 0 || ref.blue != 0);
    const bool doMul = (difference.red != 255 || difference.green != 255 || difference.blue != 255);
    const bool doAdd = (offset.red != 0 || offset.green != 0 || offset.blue != 0);
    if (!doDiff && !doMul && !doAdd) {
        return;
    }

    cairo_surface_t* target = cairo_get_target(cr);
    cairo_matrix_t ctm{};
    cairo_get_matrix(cr, &ctm);

    if (target && cairo_surface_get_type(target) == CAIRO_SURFACE_TYPE_IMAGE &&
        cairo_image_surface_get_format(target) == CAIRO_FORMAT_ARGB32 && ctm.xy == 0.0 && ctm.yx == 0.0) {
        std::unique_ptr<cairo_rectangle_list_t, decltype(&cairo_rectangle_list_destroy)> clipList(
                cairo_copy_clip_rectangle_list(cr), cairo_rectangle_list_destroy);

        if (clipList && clipList->status == CAIRO_STATUS_SUCCESS) {
            const int surfW = cairo_image_surface_get_width(target);
            const int surfH = cairo_image_surface_get_height(target);
            const int stride = cairo_image_surface_get_stride(target);
            cairo_surface_flush(target);
            unsigned char* data = cairo_image_surface_get_data(target);

            if (data && surfW > 0 && surfH > 0 && stride > 0) {
                double devScaleX = 1.0;
                double devScaleY = 1.0;
                double devOffX = 0.0;
                double devOffY = 0.0;
                cairo_surface_get_device_scale(target, &devScaleX, &devScaleY);
                cairo_surface_get_device_offset(target, &devOffX, &devOffY);

                std::unique_ptr<cairo_region_t, decltype(&cairo_region_destroy)> region(cairo_region_create(),
                                                                                        cairo_region_destroy);
                for (int i = 0; i < clipList->num_rectangles; ++i) {
                    const cairo_rectangle_t& r = clipList->rectangles[i];
                    if (r.width <= 0.0 || r.height <= 0.0) {
                        continue;
                    }
                    double x1 = r.x;
                    double y1 = r.y;
                    double x2 = r.x + r.width;
                    double y2 = r.y + r.height;
                    cairo_user_to_device(cr, &x1, &y1);
                    cairo_user_to_device(cr, &x2, &y2);
                    if (x1 > x2) {
                        std::swap(x1, x2);
                    }
                    if (y1 > y2) {
                        std::swap(y1, y2);
                    }
                    const int px1 = std::max(0, static_cast<int>(std::floor(x1 * devScaleX + devOffX + 1e-9)));
                    const int py1 = std::max(0, static_cast<int>(std::floor(y1 * devScaleY + devOffY + 1e-9)));
                    const int px2 = std::min(surfW, static_cast<int>(std::ceil(x2 * devScaleX + devOffX - 1e-9)));
                    const int py2 = std::min(surfH, static_cast<int>(std::ceil(y2 * devScaleY + devOffY - 1e-9)));
                    if (px2 > px1 && py2 > py1) {
                        const cairo_rectangle_int_t intRect{px1, py1, px2 - px1, py2 - py1};
                        cairo_region_union_rectangle(region.get(), &intRect);
                    }
                }

                const int numRects = cairo_region_num_rectangles(region.get());
                if (numRects == 0) {
                    return;
                }

                auto computeChannel = [&](uint8_t c, uint8_t a, uint8_t rf, uint8_t df, uint8_t of) -> uint8_t {
                    int val = c;
                    int curA = a;
                    if (doDiff) {
                        if (rf != 0) {
                            val = 255 - val;
                        }
                        curA = 255;
                    }
                    if (doMul) {
                        val = ((255 - curA + val) * static_cast<int>(df) + 127) / 255;
                    }
                    if (doAdd) {
                        val = std::min(255, val + static_cast<int>(of));
                    }
                    return static_cast<uint8_t>(val);
                };

                std::array<uint8_t, 256> lutR{};
                std::array<uint8_t, 256> lutG{};
                std::array<uint8_t, 256> lutB{};
                for (int i = 0; i < 256; ++i) {
                    const auto c = static_cast<uint8_t>(i);
                    lutR[i] = computeChannel(c, 255, ref.red, difference.red, offset.red);
                    lutG[i] = computeChannel(c, 255, ref.green, difference.green, offset.green);
                    lutB[i] = computeChannel(c, 255, ref.blue, difference.blue, offset.blue);
                }

                for (int ri = 0; ri < numRects; ++ri) {
                    cairo_rectangle_int_t rect{};
                    cairo_region_get_rectangle(region.get(), ri, &rect);
                    for (int y = rect.y; y < rect.y + rect.height; ++y) {
                        auto* row = reinterpret_cast<uint32_t*>(data +
                                                                static_cast<size_t>(y) * static_cast<size_t>(stride));
                        for (int x = rect.x; x < rect.x + rect.width; ++x) {
                            const uint32_t px = row[x];
                            const uint8_t a = static_cast<uint8_t>(px >> 24U);
                            const uint8_t r = static_cast<uint8_t>((px >> 16U) & 0xffU);
                            const uint8_t g = static_cast<uint8_t>((px >> 8U) & 0xffU);
                            const uint8_t b = static_cast<uint8_t>(px & 0xffU);
                            if (a == 255) {
                                row[x] = 0xff000000U | (static_cast<uint32_t>(lutR[r]) << 16U) |
                                         (static_cast<uint32_t>(lutG[g]) << 8U) | static_cast<uint32_t>(lutB[b]);
                            } else {
                                const uint8_t nr = computeChannel(r, a, ref.red, difference.red, offset.red);
                                const uint8_t ng = computeChannel(g, a, ref.green, difference.green, offset.green);
                                const uint8_t nb = computeChannel(b, a, ref.blue, difference.blue, offset.blue);
                                row[x] = 0xff000000U | (static_cast<uint32_t>(nr) << 16U) |
                                         (static_cast<uint32_t>(ng) << 8U) | static_cast<uint32_t>(nb);
                            }
                        }
                    }
                    cairo_surface_mark_dirty_rectangle(target, rect.x, rect.y, rect.width, rect.height);
                }
                return;
            }
        }
    }

    xoj::util::CairoSaveGuard guard(cr);

    // Fallback for non-image/non-ARGB32 surfaces, rotated CTMs, or non-rectangular clips
    if (doDiff) {
        cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
        Util::cairo_set_source_rgbi(cr, ref);
        cairo_paint(cr);
    }

    if (doMul) {
        cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
        Util::cairo_set_source_rgbi(cr, difference);
        cairo_paint(cr);
    }

    if (doAdd) {
        cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
        Util::cairo_set_source_rgbi(cr, offset);
        cairo_paint(cr);
    }
}

void Recolor::toGrapheneColorMatrix(graphene_matrix_t& matrix, graphene_vec4_t& offsetVec) const {
    const float sr = (static_cast<float>(light.red) - static_cast<float>(dark.red)) / 255.0f;
    const float sg = (static_cast<float>(light.green) - static_cast<float>(dark.green)) / 255.0f;
    const float sb = (static_cast<float>(light.blue) - static_cast<float>(dark.blue)) / 255.0f;
    const float m[16] = {
            sr,  0.f, 0.f, 0.f,  //
            0.f, sg,  0.f, 0.f,  //
            0.f, 0.f, sb,  0.f,  //
            0.f, 0.f, 0.f, 1.f,  //
    };
    graphene_matrix_init_from_float(&matrix, m);
    graphene_vec4_init(&offsetVec, static_cast<float>(dark.red) / 255.0f, static_cast<float>(dark.green) / 255.0f,
                       static_cast<float>(dark.blue) / 255.0f, 0.f);
}
