#pragma once

#include "capture_effects_image.h"
#include "capture_effects_pixels.h"
#include "ui_theme.h"
#include <cwchar>
#include <string>

namespace captureEffects {

struct Effects {
    double radiusRatio = 0, opacity = .78;
    int mark = 0, preferredMark = 1, sizeLevel = 40; // off, corner badge, tiled
    int backdrop = 0, aspect = 0;                     // auto, 16:9, 4:3, 1:1
    bool date = false;
    std::wstring text, caption;
    unsigned revision = 0;

    bool enabled(int slot) const {
        return (slot == 0 && radiusRatio > .005) || (slot == 1 && mark) || (slot == 3 && backdrop);
    }
    bool active() const { return enabled(0) || enabled(1) || enabled(3); }
    // Modeless child of the editor. Keep this Effects object at a stable address
    // until dismiss() or owner destruction. A wheel notch is +/- .05; 0 clicks.
    void configure(HWND owner, RECT screenAnchor, int slot, double delta, bool alt);
    int panelSlot(HWND owner) const;
    bool dismiss(HWND owner);
    // source must be deselected. The caller owns the returned bitmap.
    HBITMAP compose(HBITMAP source, int dpi) const;
    // Where compose() previews inside the selection, at its own proportions.
    RECT canvas(RECT selection, int dpi) const;
};

inline bool drawPreview(Gdiplus::Graphics& g, HBITMAP composed, RECT canvas) {
    using namespace Gdiplus;
    auto image = imageView(composed);
    if (!image || IsRectEmpty(&canvas)) return false;
    const auto dest = bloodsnap::ui::toRectF(canvas);
    const float w = float(image->GetWidth()), h = float(image->GetHeight());
    auto state = g.Save();
    g.SetCompositingMode(CompositingModeSourceOver);
    g.SetInterpolationMode(dest.Width == w && dest.Height == h ? InterpolationModeNearestNeighbor : InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    ImageAttributes attrs;
    attrs.SetWrapMode(WrapModeTileFlipXY);
    const bool ok = g.DrawImage(image.get(), dest, 0.f, 0.f, w, h, UnitPixel, &attrs) == Ok;
    g.Restore(state);
    return ok;
}

namespace detail {
namespace ui = bloodsnap::ui;

inline std::wstring trimmed(const std::wstring& s) {
    const wchar_t* space = L" \r\n\t\u3000";
    size_t first = s.find_first_not_of(space);
    return first == std::wstring::npos ? L"" : s.substr(first, s.find_last_not_of(space) - first + 1);
}

// The badge must clear both arcs, even when the crop is a capsule.
inline Gdiplus::PointF badgeInset(double w, double h, double radius, double margin, double height) {
    const double ph = std::min(height, std::max(1., h - 2 * margin)), rp = .48 * ph;
    const double diff = radius - margin - rp;
    if (diff <= .5) return {float(margin), float(margin)};
    const double limit = std::max(margin, (h - ph) * .5);
    double y = std::min(limit, margin + diff * (1 - std::sqrt(.5)));
    for (;;) {
        const double dy = std::max({0., radius - y - rp, y + ph - rp - h + radius});
        const double x = std::max(margin, radius - rp - std::sqrt(std::max(0., diff * diff - dy * dy)));
        if (w - 2 * x >= std::min(w - 2 * margin, 48.) || y >= std::min(limit, radius - rp))
            return {float(x), float(y)};
        y = std::min(limit, radius - rp);
    }
}

// Coordinates here are logical pixels, as in mac/overlay_effects.h. Draw on
// the opaque crop first; applying the rounded mask last clips text as well.
inline bool watermark(Gdiplus::Graphics& g, const Effects& fx, const Layout& l, bool darkCrop) {
    using namespace Gdiplus;
    std::wstring text = trimmed(fx.text);
    if (text.empty()) text = L"BloodSnap";
    if (fx.date) {
        SYSTEMTIME today{};
        GetLocalTime(&today);
        wchar_t suffix[32]{};
        std::swprintf(suffix, 32, L" · %04d.%02d.%02d", today.wYear, today.wMonth, today.wDay);
        text += suffix;
    }
    const double w = l.w / l.scale, h = l.h / l.scale, ref = std::min(std::sqrt(w * h), std::min(w, h) * 2.2);
    const double mul = fx.sizeLevel == 40 ? 1 : .32 * std::pow(5.8 / .32, (fx.sizeLevel - 1) / 99.);
    const double margin = std::max(4., std::min(std::round(10 * std::pow(ref / 520, .55)), std::floor(std::min(w, h) * .08)));
    const double maxH = std::max(12., h - margin * 2);
    const bool tiled = fx.mark == 2;
    double base = tiled ? 20 * std::sqrt(ref / 520) : 13.5 * std::pow(ref / 520, .46);
    if (ref > 1600) base *= std::pow(ref / 1600, tiled ? .22 : .25);
    const double cap = tiled ? std::clamp(std::round(std::min(std::max(w, h) * .24, ref * .30)), 10., 260.)
                             : std::clamp(std::floor(maxH * .58), 7., 200.);
    double size = std::clamp(std::round(base * mul * 2) / 2, 6., cap);
    auto alpha = [&](double strength) { return BYTE(std::round(strength * std::clamp(fx.opacity, .15, 1.) * 255)); };
    SolidBrush ink(tiled && !darkCrop ? Color(alpha(.20), 26, 31, 46) : Color(alpha(tiled ? .24 : .92), 255, 255, 255));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.ScaleTransform(float(l.scale), float(l.scale));
    StringFormat center(StringFormat::GenericTypographic());
    center.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
    center.SetAlignment(StringAlignmentCenter);
    center.SetLineAlignment(StringAlignmentCenter);
    for (int attempt = 0; ; ++attempt) {
        auto font = ui::gdipFont(float(size), true);
        RectF bounds;
        if (g.MeasureString(text.c_str(), -1, &font, PointF(), &center, &bounds) != Ok) return false;
        if (tiled) {
            const double diag = std::hypot(w, h), tw = std::max(16., double(bounds.Width));
            const double maxWidth = std::max(44., diag * (.68 + .24 * std::clamp((mul - 1) / 2, 0., 1.)));
            if (!attempt && tw > maxWidth && size > 6) {
                size = std::max(6., std::floor(size * maxWidth / tw * 2) / 2);
                continue;
            }
            const double dx = std::max(tw + size * 1.8, size * 4.8), dy = std::max(size * 3.2, 22.);
            g.TranslateTransform(float(w * .5), float(h * .5));
            g.RotateTransform(24);
            // Intersect each rotated row with the crop instead of painting a
            // diagonal-sized square of text for long, narrow screenshots.
            const double c = std::cos(24 * 3.141592653589793 / 180), s = std::sin(24 * 3.141592653589793 / 180);
            const int rows = int(std::ceil((w * s + h * c) * .5 / dy)) + 1;
            for (int row = -rows; row <= rows; ++row) {
                const double y = row * dy, offset = (row & 1) * dx * .5;
                const double lo = std::max((y * s - w / 2 - size) / c, (-h / 2 - y * c - size) / s) - tw / 2;
                const double hi = std::min((y * s + w / 2 + size) / c, (h / 2 - y * c + size) / s) + tw / 2;
                for (int col = int(std::ceil((lo - offset) / dx)); col * dx + offset <= hi; ++col) {
                    PointF pos(float(col * dx + offset), float(y));
                    if (g.DrawString(text.c_str(), -1, &font, pos, &center, &ink) != Ok) return false;
                }
            }
            return true;
        }
        const double fullW = bounds.Width + 2 * std::max(4., std::round(size * .54));
        const double fullH = std::max(12., std::round(size * 1.41)), ph = std::min(fullH, maxH);
        const auto inset = badgeInset(w, h, l.radius / l.scale, margin, ph);
        const double maxW = std::max(16., std::min(w - 2 * inset.X, std::floor(w * (.82 + .18 * std::clamp((mul - 1) / 1.5, 0., 1.)))));
        if (size > 5 && attempt < 4 && ((fullW > maxW && attempt < 3) || fullH > maxH)) {
            const double fit = fullW > maxW && attempt < 3 ? (maxW - 2) / fullW : maxH / fullH;
            size = std::max(5., std::floor(size * fit * 2) / 2);
            continue;
        }
        const double pw = std::min(maxW, std::max(16., std::round(fullW)));
        const RectF pill(float(w - inset.X - pw), float(h - inset.Y - ph), float(pw), float(ph));
        GraphicsPath path;
        ui::roundedRectPath(path, pill, float(ph * .48));
        SolidBrush fill(Color(alpha(darkCrop ? .58 : .48), 15, 20, 31));
        Pen border(Color(alpha(.22), 255, 255, 255), .8f);
        if (g.FillPath(&fill, &path) != Ok || g.DrawPath(&border, &path) != Ok || g.SetClip(&path) != Ok) return false;
        PointF pos(pill.X + pill.Width / 2, pill.Y + pill.Height / 2);
        return g.DrawString(text.c_str(), -1, &font, pos, &center, &ink) == Ok;
    }
}

inline bool drawCaption(Pixel* pixels, const Effects& fx, const Layout& l) {
    using namespace Gdiplus;
    const auto text = trimmed(fx.caption);
    if (text.empty()) return true;
    Bitmap canvas(l.width, l.height, l.width * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(pixels));
    Graphics g(&canvas);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    auto font = ui::gdipFont(float(11.5 * l.scale), true);
    SolidBrush ink(fx.backdrop == 4 ? Color(143, 31, 41, 61) : Color(173, 255, 255, 255));
    StringFormat format;
    format.SetAlignment(StringAlignmentFar);
    format.SetLineAlignment(StringAlignmentFar);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    RectF rect(float(14 * l.scale), 0, float(l.width - 28 * l.scale), float(l.height - 10 * l.scale));
    return g.DrawString(text.c_str(), -1, &font, rect, &format, &ink) == Ok;
}

} // namespace detail

inline RECT Effects::canvas(RECT selection, int dpi) const {
    const int w = selection.right - selection.left, h = selection.bottom - selection.top;
    const auto l = detail::layout(w, h, dpi, radiusRatio, backdrop, aspect);
    if (!l.width) return selection;
    const double fit = std::min(double(w) / l.width, double(h) / l.height);
    const int cw = std::max(1L, std::lround(l.width * fit)), ch = std::max(1L, std::lround(l.height * fit));
    const int x = selection.left + (w - cw) / 2, y = selection.top + (h - ch) / 2;
    return {x, y, x + cw, y + ch};
}

inline HBITMAP Effects::compose(HBITMAP source, int dpi) const {
    BITMAP b{};
    if (!source || !GetObjectW(source, sizeof(b), &b)) return nullptr;
    const auto l = detail::layout(b.bmWidth, b.bmHeight, dpi, radiusRatio, backdrop, aspect);
    if (!l.width) return nullptr;
    BITMAPV4HEADER header{};
    header.bV4Size = sizeof(header);
    header.bV4Width = l.width;
    header.bV4Height = -l.height;
    header.bV4Planes = 1;
    header.bV4BitCount = 32;
    header.bV4V4Compression = BI_BITFIELDS;
    header.bV4RedMask = 0xff0000;
    header.bV4GreenMask = 0xff00;
    header.bV4BlueMask = 0xff;
    header.bV4AlphaMask = 0xff000000;
    header.bV4CSType = 0x73524742; // LCS_sRGB (MinGW defines it as a multi-character literal)
    void* bits = nullptr;
    std::unique_ptr<HBITMAP__, decltype(&DeleteObject)> out(CreateDIBSection(nullptr,
        reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0), DeleteObject);
    if (!out || !bits) return nullptr;
    auto* pixels = static_cast<detail::Pixel*>(bits);
    auto* crop = pixels + l.top() * l.width + l.left();
    // Read once, then expand rows backwards in the same allocation. A GDI
    // capture is opaque regardless of what BitBlt left in the unused byte.
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = l.w;
    info.bmiHeader.biHeight = -l.h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return nullptr;
    int rows = GetDIBits(dc, source, 0, l.h, bits, &info, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (rows != l.h) return nullptr;
    for (int y = l.h - 1; y >= 0; --y) {
        auto* dest = crop + y * l.width;
        auto* src = pixels + y * l.w;
        for (int x = l.w - 1; x >= 0; --x) dest[x] = src[x] | 0xff000000u;
    }
    if (mark) {
        Gdiplus::Bitmap canvas(l.w, l.h, l.width * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(crop));
        Gdiplus::Graphics g(&canvas);
        if (!detail::watermark(g, *this, l, detail::dark(crop, l))) return nullptr;
    }
    detail::decorate(pixels, l, backdrop);
    if (backdrop && !detail::drawCaption(pixels, *this, l)) return nullptr;
    return out.release();
}

} // namespace captureEffects

#include "capture_effects_panel.h"
