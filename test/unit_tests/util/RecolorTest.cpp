#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <cairo.h>
#include <graphene.h>
#include <gtest/gtest.h>

#include "util/Color.h"
#include "util/Recolor.h"
#include "util/raii/CairoWrappers.h"

namespace {

ColorU8 recolorViaCairo(const Recolor& recolor, ColorU8 src) {
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    Util::cairo_set_source_rgbi(cr.get(), src);
    cairo_paint(cr.get());

    // Set a distinct operator/source beforehand to verify CairoSaveGuard preserves them.
    cairo_set_operator(cr.get(), CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr.get(), 0.25, 0.5, 0.75, 0.5);
    recolor.recolorCurrentCairoRegion(cr.get());
    EXPECT_EQ(cairo_get_operator(cr.get()), CAIRO_OPERATOR_SOURCE);

    cairo_surface_flush(surf.get());
    const uint32_t px = *reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf.get()));
    return ColorU8{static_cast<uint8_t>((px >> 16) & 0xffU), static_cast<uint8_t>((px >> 8) & 0xffU),
                   static_cast<uint8_t>(px & 0xffU), static_cast<uint8_t>((px >> 24) & 0xffU)};
}

ColorU8 recolorViaGrapheneMatrix(const Recolor& recolor, ColorU8 src) {
    graphene_matrix_t matrix;
    graphene_vec4_t offset;
    recolor.toGrapheneColorMatrix(matrix, offset);

    graphene_vec4_t input;
    graphene_vec4_init(&input, src.red / 255.0f, src.green / 255.0f, src.blue / 255.0f, 1.0f);
    graphene_vec4_t out;
    graphene_matrix_transform_vec4(&matrix, &input, &out);
    graphene_vec4_add(&out, &offset, &out);

    auto toByte = [](float v) -> uint8_t {
        const float clamped = std::clamp(v, 0.0f, 1.0f);
        return static_cast<uint8_t>(std::lround(clamped * 255.0f));
    };
    return ColorU8{toByte(graphene_vec4_get_x(&out)), toByte(graphene_vec4_get_y(&out)),
                   toByte(graphene_vec4_get_z(&out)), toByte(graphene_vec4_get_w(&out))};
}

}  // namespace

TEST(RecolorTest, GrapheneColorMatrixMatchesCairoThreePassAcrossRgbCube) {
    const std::vector<Recolor> palettes{
            Recolor(ColorU8{245, 240, 230}, ColorU8{20, 30, 40}),           // normal light >= dark
            Recolor(ColorU8{0x1e, 0x1e, 0x2e}, ColorU8{0xe6, 0xe6, 0xee}),  // dark-inverted light < dark
            Recolor(ColorU8{20, 240, 128}, ColorU8{220, 30, 128}),          // mixed per-channel
            Recolor(ColorU8{255, 255, 255}, ColorU8{0, 0, 0}),              // identity
            Recolor(ColorU8{0, 0, 0}, ColorU8{255, 255, 255}),              // full inversion
    };

    for (const auto& palette: palettes) {
        for (int r = 0; r <= 255; r += 51) {
            for (int g = 0; g <= 255; g += 51) {
                for (int b = 0; b <= 255; b += 51) {
                    const ColorU8 src{static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
                    const ColorU8 cairoOut = recolorViaCairo(palette, src);
                    const ColorU8 gpuOut = recolorViaGrapheneMatrix(palette, src);
                    EXPECT_LE(std::abs(static_cast<int>(cairoOut.red) - static_cast<int>(gpuOut.red)), 1);
                    EXPECT_LE(std::abs(static_cast<int>(cairoOut.green) - static_cast<int>(gpuOut.green)), 1);
                    EXPECT_LE(std::abs(static_cast<int>(cairoOut.blue) - static_cast<int>(gpuOut.blue)), 1);
                    EXPECT_EQ(gpuOut.alpha, 255);
                }
            }
        }
    }
}

TEST(RecolorTest, IdentityPassSkipsModificationAndPreservesCairoState) {
    const Recolor identity(ColorU8{255, 255, 255}, ColorU8{0, 0, 0});
    xoj::util::CairoSurfaceSPtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4), xoj::util::adopt);
    xoj::util::CairoSPtr cr(cairo_create(surf.get()), xoj::util::adopt);
    cairo_set_source_rgba(cr.get(), 0.2, 0.4, 0.6, 0.5);
    cairo_set_operator(cr.get(), CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr.get());
    cairo_surface_flush(surf.get());

    const auto* px = reinterpret_cast<const uint32_t*>(cairo_image_surface_get_data(surf.get()));
    const uint32_t before = px[0];

    cairo_set_operator(cr.get(), CAIRO_OPERATOR_OVER);
    identity.recolorCurrentCairoRegion(cr.get());
    EXPECT_EQ(cairo_get_operator(cr.get()), CAIRO_OPERATOR_OVER);
    cairo_surface_flush(surf.get());
    EXPECT_EQ(px[0], before);
}
