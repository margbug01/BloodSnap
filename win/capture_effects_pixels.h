#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace captureEffects::detail {

using Pixel = std::uint32_t;
inline constexpr Pixel gradients[][3] = {
    {0x4338ca, 0x7e22ce, 0x0ea5e9}, {0xf43f5e, 0xf97316, 0xfbbf24}, {0x0d9488, 0x10b981, 0x6ee7b7},
    {0xecf0f6, 0xd6deeb, 0xc9d3e3}, {0x222734, 0x141720, 0x0d0f16}
};

struct Layout {
    int w, h, width, height;
    double scale, radius;
    int left() const { return (width - w) / 2; }
    int top() const { return (height - h) / 2; }
};

inline Layout layout(int w, int h, int dpi, double radiusRatio, int backdrop, int aspect) {
    constexpr int limit = 128 * 1024 * 1024;
    if (w <= 0 || h <= 0 || w > limit / h || backdrop < 0 || backdrop > 5 || aspect < 0 || aspect > 3) return {};
    const double scale = std::max(1., dpi / 96.);
    const double side = std::min(w, h);
    double radius = radiusRatio > .005 ? std::min(1., radiusRatio) * side / 2 : 0;
    if (radius <= scale / 2) radius = backdrop ? std::min(12 * scale, side / 2) : 0;
    const double pad = backdrop ? std::round(std::round(std::clamp(side * .12 / scale, 32., 68.)) * scale) : 0;
    double width = w + 2 * pad, height = h + 2 * pad;
    if (backdrop && aspect) {
        const double ratio = aspect == 1 ? 16. / 9 : aspect == 2 ? 4. / 3 : 1.;
        if (width < height * ratio) width = std::round(height * ratio);
        else height = std::round(width / ratio);
    }
    if (width * height > limit) return {};
    return {w, h, int(width), int(height), scale, radius};
}

inline bool dark(const Pixel* crop, const Layout& l) {
    double sum = 0;
    for (int y = 1; y < 12; y += 2) for (int x = 1; x < 12; x += 2) {
        const Pixel c = crop[(y * l.h / 12) * l.width + x * l.w / 12];
        sum += .2126 * (c >> 16 & 255) + .7152 * (c >> 8 & 255) + .0722 * (c & 255);
    }
    return sum < .52 * 36 * 255;
}

inline Pixel mix(Pixel a, Pixel b, double t) {
    auto channel = [=](int shift) {
        const double start = (a >> shift) & 255;
        return Pixel(start + (((b >> shift) & 255) - start) * t + .5) << shift;
    };
    return 0xff000000u | channel(16) | channel(8) | channel(0);
}

// Signed distance to the card, evaluated at pixel centers. Only the border
// and the padding need blending; leave the screenshot's interior bit-exact.
inline double distance(double dx, double dy, double radius) {
    if (dx <= 0 || dy <= 0) return std::max(dx, dy) - radius;
    return std::sqrt(dx * dx + dy * dy) - radius;
}

inline void decorate(Pixel* pixels, const Layout& l, int backdrop) {
    if (!backdrop && !l.radius) return;
    const double outline = std::max(1., .85 * l.scale) / 2;
    const double inv = 2. / (double(l.width) * l.width + double(l.height) * l.height);
    const int inset = int(std::ceil(l.radius + (backdrop ? outline : 0)));
    const int edge = l.left() + inset;
    for (int y = 0; y < l.height; ++y) {
        const double cy = y + .5 - l.top() - l.h * .5;
        const double dy = std::abs(cy) - l.h * .5 + l.radius;
        const double sy = std::abs(cy - 10 * l.scale) - l.h * .5 + l.radius;
        const bool middle = std::abs(cy) <= l.h * .5 - inset;
        if (!backdrop && middle) continue;
        Pixel* row = pixels + y * l.width;
        for (int x = 0; x < l.width; ++x) {
            if (x == edge && y >= l.top() + outline && y + 1 <= l.top() + l.h - outline)
                x = std::max(x, l.left() + l.w - inset);
            const double dx = std::abs(x + .5 - l.left() - l.w * .5) - l.w * .5 + l.radius;
            const double d = distance(dx, dy, l.radius);
            if (!backdrop) {
                // Straight alpha for PNG. White RGB under zero alpha keeps
                // legacy GDI/CF_BITMAP consumers from showing black corners.
                if (d > -.5) {
                    const Pixel alpha = d >= .5 ? 0 : Pixel((.5 - d) * 255 + .5);
                    row[x] = alpha ? (row[x] & 0xffffff) | (alpha << 24) : 0x00ffffff;
                }
                continue;
            }
            if (d <= -.5 - outline) continue;
            const double t = ((x + .5) * l.width + (y + .5) * l.height) * inv;
            const Pixel* stops = gradients[backdrop - 1] + (t >= 1);
            Pixel bg = mix(stops[0], stops[1], t >= 1 ? t - 1 : t);
            // Smooth falloff approximating the Mac 28pt blur, offset 10pt down.
            double shadow = std::clamp(.5 - distance(dx, sy, l.radius) / (56 * l.scale), 0., 1.);
            if (shadow > 0) bg = mix(bg, 0, .36 * shadow * shadow * (3 - 2 * shadow));
            Pixel color = d >= .5 ? bg : mix(bg, row[x], std::clamp(.5 - d, 0., 1.));
            const double line = .5 + outline - std::abs(d);
            row[x] = line > 0 ? mix(color, 0xffffff, .24 * std::min(line, 1.)) : color;
        }
    }
}

} // namespace captureEffects::detail
