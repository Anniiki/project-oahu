#pragma once

#include "tdur/mod/perf_panel_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

// What the panels of the mod draw with (perf_panel_core, graphics_menu_core):
// one palette, boxes, text and a curve in a premultiplied A8R8G8B8 image.
// Private to these files.
namespace tdur::mod::perf_panel {

struct Colour {
    std::uint8_t r, g, b, a = 255;
};
inline constexpr Colour white{240, 247, 252}, grey{150, 176, 198},
    cyan{56, 189, 248}, amber{251, 191, 36}, rule{38, 66, 92},
    border{56, 120, 170};
enum class Align { left, right };

class Painter {
  public:
    Painter(Image& image, double scale, const Fonts& fonts)
        : image_(image), scale_(scale), fonts_(fonts) {}

    // `coverage` from 0 to 1, over what is already there.
    void blend(int x, int y, Colour colour, double coverage) {
        if (x < 0 || y < 0 || x >= image_.width || y >= image_.height ||
            coverage <= 0)
            return;
        auto& pixel = image_.pixels[static_cast<std::size_t>(y) *
                                        static_cast<std::size_t>(image_.width) +
                                    static_cast<std::size_t>(x)];
        const double alpha = std::min(1.0, coverage) * colour.a / 255.0;
        const auto mix = [&](unsigned shift, double value) {
            const double under = (pixel >> shift) & 255u;
            return static_cast<std::uint32_t>(std::lround(std::clamp(
                       value * alpha + under * (1 - alpha), 0.0, 255.0)))
                   << shift;
        };
        pixel = mix(24, 255) | mix(16, colour.r) | mix(8, colour.g) |
                mix(0, colour.b);
    }

    void box(double x, double y, double w, double h, Colour colour,
             double radius = 0, double outline = 0) {
        x *= scale_, y *= scale_, w *= scale_, h *= scale_;
        radius = std::min({radius * scale_, w / 2, h / 2});
        outline *= scale_;
        for (int py = static_cast<int>(y); py < std::ceil(y + h); ++py)
            for (int px = static_cast<int>(x); px < std::ceil(x + w); ++px) {
                const double d = distance(px + 0.5 - x - w / 2,
                                          py + 0.5 - y - h / 2, w, h, radius);
                double part = std::clamp(0.5 - d, 0.0, 1.0);
                if (outline > 0)
                    part -= std::clamp(0.5 - d - outline, 0.0, 1.0);
                blend(px, py, colour, part);
            }
    }

    // Keeps what is inside the rounded panel.
    void clip(double radius) {
        const double w = image_.width, h = image_.height;
        radius *= scale_;
        for (int y = 0; y < image_.height; ++y)
            for (int x = 0; x < image_.width; ++x) {
                const double part =
                    std::clamp(0.5 - distance(x + 0.5 - w / 2, y + 0.5 - h / 2,
                                              w, h, radius),
                               0.0, 1.0);
                if (part >= 1)
                    continue;
                auto& pixel =
                    image_
                        .pixels[static_cast<std::size_t>(y * image_.width + x)];
                std::uint32_t kept = 0;
                for (unsigned shift = 0; shift < 32; shift += 8)
                    kept |= static_cast<std::uint32_t>(
                                std::lround(((pixel >> shift) & 255u) * part))
                            << shift;
                pixel = kept;
            }
    }

    // Text centred on `y` by its capitals; returns its end, at scale 1.
    double text(double x, double y, std::u32string_view words, Face face,
                Colour colour, Align align = Align::left) {
        const auto& font = fonts_[static_cast<std::size_t>(face)];
        int at = static_cast<int>(std::lround(x * scale_));
        if (align == Align::right)
            at -= font.width(words);
        const int baseline =
            static_cast<int>(std::lround(y * scale_ + font.capital / 2.0));
        for (const auto letter : words) {
            const auto found = font.glyphs.find(letter);
            if (found == font.glyphs.end())
                continue;
            const auto& glyph = found->second;
            for (int gy = 0; gy < glyph.height; ++gy)
                for (int gx = 0; gx < glyph.width; ++gx)
                    blend(at + glyph.left + gx, baseline - glyph.top + gy,
                          colour,
                          glyph.coverage[static_cast<std::size_t>(
                              gy * glyph.width + gx)] /
                              255.0);
            at += glyph.advance;
        }
        return at / scale_;
    }

    // The curve of the intervals: filled, then its line, slow parts amber.
    void curve(std::span<const std::uint32_t> values, double left, double top,
               double width, double height, double highest_ms) {
        if (values.size() < 2)
            return;
        const double x0 = left * scale_, w = width * scale_;
        const double bottom = (top + height) * scale_;
        const auto level = [&](double ms) {
            return bottom - 3 * scale_ -
                   (height - 8) * scale_ * std::min(ms, highest_ms) /
                       highest_ms;
        };
        const auto at = [&](double column) { // interval under a column
            const double index =
                std::clamp(column / w * static_cast<double>(values.size() - 1),
                           0.0, static_cast<double>(values.size() - 1));
            const auto first = static_cast<std::size_t>(index);
            const auto second = std::min(first + 1, values.size() - 1);
            const double part = index - static_cast<double>(first);
            return (values[first] * (1 - part) + values[second] * part) /
                   1000.0;
        };
        const double half = 0.8 * scale_;
        for (int column = 0; column < static_cast<int>(w); ++column) {
            const double a = at(column), b = at(column + 1.0);
            const double high = std::min(level(a), level(b));
            const double low = std::max(level(a), level(b));
            const int x = static_cast<int>(x0) + column;
            for (int y = static_cast<int>(high - half) - 1;
                 y < static_cast<int>(bottom); ++y) {
                const double centre = y + 0.5;
                if (centre > low)
                    blend(x, y, {56, 189, 248, 46}, 1);
                const double away =
                    std::max({high - centre, centre - low, 0.0});
                blend(x, y, std::max(a, b) > 1000.0 / 60.0 ? amber : cyan,
                      std::clamp(half + 0.5 - away, 0.0, 1.0));
            }
        }
    }

  private:
    static double distance(double x, double y, double w, double h,
                           double radius) {
        const double dx = std::abs(x) - w / 2 + radius;
        const double dy = std::abs(y) - h / 2 + radius;
        return std::hypot(std::max(dx, 0.0), std::max(dy, 0.0)) +
               std::min(std::max(dx, dy), 0.0) - radius;
    }
    Image& image_;
    double scale_;
    const Fonts& fonts_;
};

// The dark blue background, then the panel's border at the end.
inline void paint_background(Painter& paint, const Image& image) {
    for (int y = 0; y < image.height; ++y) {
        const double k = static_cast<double>(y) / image.height;
        const Colour back{static_cast<std::uint8_t>(7 + 3 * k),
                          static_cast<std::uint8_t>(20 - 6 * k),
                          static_cast<std::uint8_t>(38 - 12 * k), 232};
        for (int x = 0; x < image.width; ++x)
            paint.blend(x, y, back, 1);
    }
}

} // namespace tdur::mod::perf_panel
