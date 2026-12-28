#include "util/Recolor.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "util/Color.h"

namespace {
// RGB weights for computing lightness. Must sum to one (same as Zathura's recolor-keephue)
constexpr double WEIGHTS[3] = {0.30, 0.59, 0.11};

// Maximum possible saturation for given h and l, forcing u=0 on l1 and l2
double colorumax(const double h[3], double l, double l1, double l2) {
    if (std::fabs(h[0]) <= DBL_EPSILON && std::fabs(h[1]) <= DBL_EPSILON && std::fabs(h[2]) <= DBL_EPSILON) {
        return 0;
    }

    const double denom = l2 - l1;
    if (std::fabs(denom) <= DBL_EPSILON) {
        return 0;
    }

    const double lv = (l - l1) / denom;  // Remap l to the whole interval [0,1]
    double u = DBL_MAX;
    double v = DBL_MAX;
    for (unsigned int k = 0; k < 3; ++k) {
        if (h[k] > DBL_EPSILON) {
            u = std::min(std::fabs((1 - l) / h[k]), u);
            v = std::min(std::fabs((1 - lv) / h[k]), v);
        } else if (h[k] < -DBL_EPSILON) {
            u = std::min(std::fabs(l / h[k]), u);
            v = std::min(std::fabs(lv / h[k]), v);
        }
    }

    v = std::fabs(denom) * v;
    return std::min(u, v);
}

uint8_t toByte(double value) { return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0)); }

// Hue preserving recoloring matching Zathura's recolor-keephue algorithm
class KeepHueConverter {
public:
    KeepHueConverter(const ColorU8& light, const ColorU8& dark) {
        const double darkRgb[3] = {dark.red / 255.0, dark.green / 255.0, dark.blue / 255.0};
        const double lightRgb[3] = {light.red / 255.0, light.green / 255.0, light.blue / 255.0};
        const double darkAlpha = dark.alpha / 255.0;
        const double lightAlpha = light.alpha / 255.0;

        l1 = WEIGHTS[0] * darkRgb[0] + WEIGHTS[1] * darkRgb[1] + WEIGHTS[2] * darkRgb[2];
        l2 = WEIGHTS[0] * lightRgb[0] + WEIGHTS[1] * lightRgb[1] + WEIGHTS[2] * lightRgb[2];
        negalphDark = 1.0 - darkAlpha;
        negalphLight = 1.0 - lightAlpha;

        for (unsigned int k = 0; k < 3; ++k) {
            hDark[k] = darkRgb[k] * darkAlpha - l1;
            hLight[k] = lightRgb[k] * lightAlpha - l2;
        }
    }

    ColorU8 convert(double r, double g, double b) const {
        const double rgb[3] = {r, g, b};
        const double lightness = WEIGHTS[0] * r + WEIGHTS[1] * g + WEIGHTS[2] * b;
        const double h[3] = {r - lightness, g - lightness, b - lightness};

        const double u = colorumax(h, lightness, 0.0, 1.0);
        const double s = std::fabs(u) > DBL_EPSILON ? 1.0 / u : 0.0;
        const double l = lightness * (l2 - l1) + l1;
        const double su = s * colorumax(h, l, l1, l2);

        const double tr1 = 1.0 - std::max({r, g, b});
        const double tr2 = std::min({r, g, b});
        const double alpha = 1.0 - tr1 * negalphDark - tr2 * negalphLight;

        auto channel = [&](unsigned int k) {
            return toByte(tr1 * hDark[k] + tr2 * hLight[k] + (l + su * h[k]));
        };
        return ColorU8{channel(0), channel(1), channel(2), toByte(alpha)};
    }

private:
    double l1 = 0;
    double l2 = 0;
    double negalphDark = 0;
    double negalphLight = 0;
    double hDark[3] = {};
    double hLight[3] = {};
};
}  // namespace

Recolor::Recolor(const ColorU8& light, const ColorU8& dark, bool keepHue):
        dark(dark), light(light), keepHue(keepHue) {
    recalcDiffAndOff();
}

const ColorU8& Recolor::getDark() const { return dark; }

const ColorU8& Recolor::getLight() const { return light; }

bool Recolor::isKeepHue() const { return keepHue; }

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
    if (keepHue) {
        return KeepHueConverter(light, dark).convert(other.red / 255.0, other.green / 255.0, other.blue / 255.0);
    }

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
    if (keepHue) {
        cairo_surface_t* target = cairo_get_target(cr);

        double x1 = 0;
        double y1 = 0;
        double x2 = 0;
        double y2 = 0;
        cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
        cairo_user_to_device(cr, &x1, &y1);
        cairo_user_to_device(cr, &x2, &y2);

        const int devX1 = static_cast<int>(std::floor(std::min(x1, x2)));
        const int devY1 = static_cast<int>(std::floor(std::min(y1, y2)));
        const int devX2 = static_cast<int>(std::ceil(std::max(x1, x2)));
        const int devY2 = static_cast<int>(std::ceil(std::max(y1, y2)));
        const int width = devX2 - devX1;
        const int height = devY2 - devY1;
        if (width <= 0 || height <= 0) {
            return;
        }

        cairo_rectangle_list_t* clipList = cairo_copy_clip_rectangle_list(cr);
        if (clipList->status != CAIRO_STATUS_SUCCESS || clipList->num_rectangles == 0) {
            cairo_rectangle_list_destroy(clipList);
            return;
        }

        const cairo_rectangle_int_t extents{devX1, devY1, width, height};
        cairo_surface_t* image = cairo_surface_map_to_image(target, &extents);
        if (cairo_surface_status(image) != CAIRO_STATUS_SUCCESS) {
            cairo_rectangle_list_destroy(clipList);
            cairo_surface_destroy(image);
            return;
        }

        cairo_surface_flush(image);
        unsigned char* data = cairo_image_surface_get_data(image);
        const int stride = cairo_image_surface_get_stride(image);
        const int imageWidth = cairo_image_surface_get_width(image);
        const int imageHeight = cairo_image_surface_get_height(image);
        const KeepHueConverter converter(light, dark);

        for (int r = 0; r < clipList->num_rectangles; ++r) {
            const cairo_rectangle_t& rect = clipList->rectangles[r];
            double rx1 = rect.x;
            double ry1 = rect.y;
            double rx2 = rect.x + rect.width;
            double ry2 = rect.y + rect.height;
            cairo_user_to_device(cr, &rx1, &ry1);
            cairo_user_to_device(cr, &rx2, &ry2);

            const int px1 = std::max(0, static_cast<int>(std::ceil(std::min(rx1, rx2) - 0.5)) - devX1);
            const int py1 = std::max(0, static_cast<int>(std::ceil(std::min(ry1, ry2) - 0.5)) - devY1);
            const int px2 = std::min(imageWidth, static_cast<int>(std::ceil(std::max(rx1, rx2) - 0.5)) - devX1);
            const int py2 = std::min(imageHeight, static_cast<int>(std::ceil(std::max(ry1, ry2) - 0.5)) - devY1);

            for (int y = py1; y < py2; ++y) {
                uint32_t* row = reinterpret_cast<uint32_t*>(data + y * stride);
                for (int x = px1; x < px2; ++x) {
                    const uint32_t pixel = row[x];
                    const ColorU8 converted = converter.convert(((pixel >> 16) & 0xff) / 255.0,
                                                                ((pixel >> 8) & 0xff) / 255.0,
                                                                (pixel & 0xff) / 255.0);
                    row[x] = (uint32_t(converted.alpha) << 24) | (uint32_t(converted.red) << 16) |
                             (uint32_t(converted.green) << 8) | uint32_t(converted.blue);
                }
            }
        }

        cairo_surface_mark_dirty(image);
        cairo_surface_unmap_image(target, image);
        cairo_rectangle_list_destroy(clipList);
        return;
    }

    // Apply inversion
    cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
    Util::cairo_set_source_rgbi(cr, ref);
    cairo_paint(cr);

    // Scale the spectrum
    cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
    Util::cairo_set_source_rgbi(cr, difference);
    cairo_paint(cr);

    // Move the spectrum
    cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
    Util::cairo_set_source_rgbi(cr, offset);
    cairo_paint(cr);
}
