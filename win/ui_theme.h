#ifndef BLOODSNAP_WIN_UI_THEME_H
#define BLOODSNAP_WIN_UI_THEME_H

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include "../ui/bloodui_layout.h"
#include <gdiplus.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace bloodsnap::ui {

// ============================================================================
// Color Palette (sampled from Resources/QuickActions.png & Workspace.png)
// ============================================================================
namespace colors {
inline constexpr COLORREF CanvasTop        = RGB(0xEC, 0xF5, 0xFF); // #ECF5FF top soft wash
inline constexpr COLORREF CanvasBg         = RGB(0xF4, 0xF7, 0xFB); // #F4F7FB ice-gray canvas
inline constexpr COLORREF CanvasBottom     = RGB(0xFF, 0xFF, 0xFF); // #FFFFFF bottom wash
inline constexpr COLORREF WorkspaceBg      = RGB(0xF2, 0xF7, 0xFC); // #F2F7FC workspace canvas
inline constexpr COLORREF CanvasWell       = RGB(0xF5, 0xF6, 0xF8); // #F5F6F8 image preview well

inline constexpr COLORREF CardBg           = RGB(0xFF, 0xFF, 0xFF); // #FFFFFF pure white card
inline constexpr COLORREF CardHover        = RGB(0xF7, 0xFA, 0xFF); // #F7FAFF subtle blue hover
inline constexpr COLORREF CardPressed      = RGB(0xEE, 0xF5, 0xFF); // #EEF5FF subtle press
inline constexpr COLORREF CardBorder       = RGB(0xE3, 0xE8, 0xF0); // #E3E8F0 soft 1px border
inline constexpr COLORREF CardBorderStrong = RGB(0xD2, 0xD8, 0xE2); // #D2D8E2 input/box border
inline constexpr COLORREF CardBorderHover  = RGB(0x8C, 0xC2, 0xFF); // #8CC2FF hover border
inline constexpr COLORREF Divider          = RGB(0xEA, 0xEE, 0xF5); // #EAEEF5 subtle separator

inline constexpr COLORREF InputBg          = RGB(0xFF, 0xFF, 0xFF); // #FFFFFF flat edit fill
inline constexpr COLORREF ControlBg        = RGB(0xF1, 0xF4, 0xF8); // #F1F4F8 segmented/pill track
inline constexpr COLORREF ControlHover     = RGB(0xE6, 0xEC, 0xF4); // #E6ECF4 hover pill

inline constexpr COLORREF TextPrimary      = RGB(0x17, 0x1C, 0x26); // #171C26 deep charcoal
inline constexpr COLORREF TextSecondary    = RGB(0x66, 0x70, 0x85); // #667085 muted secondary
inline constexpr COLORREF TextMuted        = RGB(0x88, 0x92, 0xA4); // #8892A4 shortcuts/hints
inline constexpr COLORREF TextBrand        = RGB(0x47, 0x51, 0x5E); // #47515E header brand
inline constexpr COLORREF TextOnAccent     = RGB(0xFF, 0xFF, 0xFF); // #FFFFFF

inline constexpr COLORREF Accent           = RGB(0x19, 0x76, 0xE9); // #1976E9 action blue
inline constexpr COLORREF AccentHover      = RGB(0x00, 0x6E, 0xE6); // #006EE6
inline constexpr COLORREF AccentPressed    = RGB(0x00, 0x5D, 0xC7); // #005DC7
inline constexpr COLORREF AccentSoft       = RGB(0xE8, 0xF3, 0xFF); // #E8F3FF

inline constexpr COLORREF Danger           = RGB(0xE5, 0x39, 0x35); // #E53935
inline constexpr COLORREF DangerHover      = RGB(0xD3, 0x2F, 0x2F); // #D32F2F
inline constexpr COLORREF DangerPressed    = RGB(0xB7, 0x1C, 0x1C); // #B71C1C
inline constexpr COLORREF DangerSoft       = RGB(0xFD, 0xED, 0xEC); // #FDEDEC
inline constexpr COLORREF Success          = RGB(0x16, 0xA3, 0x4A); // #16A34A

// Category badge & section header palette (Blue, Teal, Purple, Orange)
inline constexpr COLORREF BlueIcon         = RGB(0x00, 0x7D, 0xFF); // #007DFF
inline constexpr COLORREF BlueBadge        = RGB(0xD9, 0xEB, 0xFF); // #D9EBFF
inline constexpr COLORREF BlueTint         = RGB(0xF6, 0xFA, 0xFF); // #F6FAFF
inline constexpr COLORREF BlueBorder       = RGB(0xC7, 0xE0, 0xFF); // #C7E0FF

inline constexpr COLORREF TealIcon         = RGB(0x00, 0xBB, 0xCA); // #00BBCA
inline constexpr COLORREF TealBadge        = RGB(0xD9, 0xF5, 0xF7); // #D9F5F7
inline constexpr COLORREF TealTint         = RGB(0xF4, 0xFC, 0xFD); // #F4FCFD (Workspace Apple card)
inline constexpr COLORREF TealBorder       = RGB(0xCC, 0xF2, 0xF4); // #CCF2F4

inline constexpr COLORREF PurpleIcon       = RGB(0x56, 0x4B, 0xF3); // #564BF3
inline constexpr COLORREF PurpleBadge      = RGB(0xE6, 0xE5, 0xFE); // #E6E5FE
inline constexpr COLORREF PurpleTint       = RGB(0xF8, 0xF7, 0xFF); // #F8F7FF (Workspace Model card)
inline constexpr COLORREF PurpleBorder     = RGB(0xDC, 0xDA, 0xFD); // #DCDAFD

inline constexpr COLORREF OrangeIcon       = RGB(0xFF, 0x82, 0x24); // #FF8224
inline constexpr COLORREF OrangeBadge      = RGB(0xFF, 0xEC, 0xDF); // #FFECDF
inline constexpr COLORREF OrangeTint       = RGB(0xFF, 0xFA, 0xF5); // #FFFAF5
inline constexpr COLORREF OrangeBorder     = RGB(0xFF, 0xDB, 0xC0); // #FFDBC0

// Dark translucent HUD / floating capsule palette (Overlay / Pin bar / Live HUD)
inline Gdiplus::Color hudBg(BYTE alpha = 232)        { return Gdiplus::Color(alpha, 24, 28, 36); }
inline Gdiplus::Color hudBgElevated(BYTE alpha = 242){ return Gdiplus::Color(alpha, 32, 37, 48); }
inline Gdiplus::Color hudBorder(BYTE alpha = 46)     { return Gdiplus::Color(alpha, 255, 255, 255); }
inline Gdiplus::Color hudHover(BYTE alpha = 36)      { return Gdiplus::Color(alpha, 255, 255, 255); }
inline Gdiplus::Color hudPressed(BYTE alpha = 54)    { return Gdiplus::Color(alpha, 255, 255, 255); }
inline Gdiplus::Color hudDivider(BYTE alpha = 40)    { return Gdiplus::Color(alpha, 255, 255, 255); }
inline Gdiplus::Color hudActive(BYTE alpha = 255)    { return Gdiplus::Color(alpha, 10, 132, 255); }
inline Gdiplus::Color hudText(BYTE alpha = 245)      { return Gdiplus::Color(alpha, 244, 247, 252); }
inline Gdiplus::Color hudTextMuted(BYTE alpha = 185) { return Gdiplus::Color(alpha, 196, 206, 222); }
inline Gdiplus::Color hudDanger(BYTE alpha = 255)    { return Gdiplus::Color(alpha, 246, 93, 97); }
inline Gdiplus::Color hudRecordDot(BYTE alpha = 255) { return Gdiplus::Color(alpha, 255, 69, 58); }

// Light floating pill palette
inline Gdiplus::Color floatLightBg(BYTE alpha = 244)     { return Gdiplus::Color(alpha, 255, 255, 255); }
inline Gdiplus::Color floatLightBorder(BYTE alpha = 220) { return Gdiplus::Color(alpha, 214, 222, 234); }
} // namespace colors

inline Gdiplus::Color gpColor(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

inline COLORREF blendRgb(COLORREF a, COLORREF b, float t) {
    t = (std::max)(0.0f, (std::min)(1.0f, t));
    auto mix = [t](int u, int v) -> BYTE {
        return static_cast<BYTE>(u + static_cast<int>(std::lround((v - u) * t)));
    };
    return RGB(mix(GetRValue(a), GetRValue(b)),
               mix(GetGValue(a), GetGValue(b)),
               mix(GetBValue(a), GetBValue(b)));
}

inline Gdiplus::Color blendColor(COLORREF a, COLORREF b, float t, BYTE alpha = 255) {
    return gpColor(blendRgb(a, b, t), alpha);
}

// ============================================================================
// DPI & Typography
// ============================================================================
inline UINT windowDpi(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : GetDpiForSystem();
    return dpi ? dpi : 96u;
}

inline int px(int value, UINT dpi) {
    return MulDiv(value, static_cast<int>(dpi ? dpi : 96u), 96);
}

// Scale edges, not widths: fractional DPI must not introduce gaps between
// adjacent hit regions. Only flexible edges absorb a resized client area.
inline RECT slotRect(bsui::Rect slot, UINT dpi, int growX = 0, int growY = 0) {
    return {px(slot.x, dpi), px(slot.y, dpi), px(slot.x + slot.w, dpi) + growX,
            px(slot.y + slot.h, dpi) + growY};
}

inline float pxf(float value, UINT dpi) {
    return value * (static_cast<float>(dpi ? dpi : 96u) / 96.0f);
}

// CaptureV1 stores these indices. Append new families without renumbering existing ones.
inline constexpr const wchar_t* fontFamilies[] = {
    nullptr, L"MiSans", L"MiSans Medium", L"MiSans Semibold", L"MiSans Demibold",
    L"Microsoft YaHei UI", L"Microsoft YaHei", L"Microsoft JhengHei UI",
    L"Noto Sans SC", L"Source Han Sans SC", L"DengXian", L"Segoe UI"
};
inline constexpr int fontCount = int(std::size(fontFamilies));
inline int activeFontChoice = 0;
inline constexpr UINT fontChangedMessage = WM_APP + 2;

inline bool fontInstalled(int choice) {
    // Probe after GdiplusStartup. Cache only values, never GDI+ objects past shutdown.
    static const auto installed = [] {
        std::array<bool, fontCount> available{};
        for (int i = 1; i < fontCount; ++i) {
            Gdiplus::FontFamily family(fontFamilies[i]);
            available[i] = family.GetLastStatus() == Gdiplus::Ok && family.IsStyleAvailable(Gdiplus::FontStyleRegular);
        }
        return available;
    }();
    return choice > 0 && choice < fontCount && installed[choice];
}

inline const wchar_t* uiFontFamily(int choice = activeFontChoice) {
    if (fontInstalled(choice)) return fontFamilies[choice];
    for (int i = 1; i < fontCount; ++i)
        if (fontInstalled(i)) return fontFamilies[i];
    return L"Arial";
}

inline const wchar_t* latinFontFamily() { return uiFontFamily(); }
inline const wchar_t* monoFontFamily() { return L"Consolas"; }

inline bool hasChineseFont() {
    const auto* automatic = uiFontFamily(0);
    return wcscmp(automatic, L"Segoe UI") && wcscmp(automatic, L"Arial");
}

// Windows exposes MiSans intermediate weights as separate regular families.
inline const wchar_t* weightedFamily(const wchar_t* face, int& weight) {
    if (!face) face = uiFontFamily();
    if (weight >= FW_SEMIBOLD && (!wcscmp(face, L"MiSans") || !wcscmp(face, L"MiSans Medium"))) {
        constexpr int semibold = 3, demibold = 4;
        if (fontInstalled(semibold)) face = fontFamilies[semibold];
        else if (fontInstalled(demibold)) face = fontFamilies[demibold];
    }
    if (!wcsncmp(face, L"MiSans ", 7)) weight = FW_NORMAL;
    return face;
}

inline Gdiplus::Font gdipFont(float size, bool bold, const wchar_t* face = nullptr) {
    using namespace Gdiplus;
    int weight = bold ? FW_BOLD : FW_NORMAL;
    FontFamily family(weightedFamily(face, weight));
    const auto* usable = family.GetLastStatus() == Ok ? &family : FontFamily::GenericSansSerif();
    const bool hasBold = weight == FW_BOLD && usable && usable->IsStyleAvailable(FontStyleBold);
    return Font(usable, size, hasBold ? FontStyleBold : FontStyleRegular, UnitPixel);
}

inline HFONT createFont(UINT dpi, int sizePx, int weight = FW_NORMAL,
                        const wchar_t* family = nullptr, bool italic = false, BYTE quality = CLEARTYPE_QUALITY) {
    family = weightedFamily(family, weight);
    return CreateFontW(
        -px(sizePx, dpi), 0, 0, 0, weight,
        italic ? TRUE : FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        quality, DEFAULT_PITCH | FF_DONTCARE, family);
}

struct FontGuard {
    HFONT handle = nullptr;
    FontGuard() = default;
    explicit FontGuard(HFONT f) : handle(f) {}
    FontGuard(UINT dpi, int sizePx, int weight = FW_NORMAL, const wchar_t* family = nullptr)
        : handle(createFont(dpi, sizePx, weight, family)) {}
    ~FontGuard() { if (handle) DeleteObject(handle); }
    FontGuard(const FontGuard&) = delete;
    FontGuard& operator=(const FontGuard&) = delete;
    FontGuard(FontGuard&& other) noexcept : handle(other.handle) { other.handle = nullptr; }
    FontGuard& operator=(FontGuard&& other) noexcept {
        if (this != &other) {
            if (handle) DeleteObject(handle);
            handle = other.handle;
            other.handle = nullptr;
        }
        return *this;
    }
    void reset(HFONT f = nullptr) {
        if (handle) DeleteObject(handle);
        handle = f;
    }
    operator HFONT() const { return handle; }
    explicit operator bool() const { return handle != nullptr; }
};

inline void drawText(HDC dc, const RECT& rc, const wchar_t* text, UINT dpi,
                     int sizePx, int weight, COLORREF color,
                     UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS,
                     const wchar_t* family = nullptr) {
    if (!dc || !text || !*text) return;
    FontGuard font(dpi, sizePx, weight, family);
    HGDIOBJ old = SelectObject(dc, font.handle);
    COLORREF oldColor = SetTextColor(dc, color);
    int oldBk = SetBkMode(dc, TRANSPARENT);
    RECT r = rc;
    DrawTextW(dc, text, -1, &r, format | DT_NOPREFIX);
    SetBkMode(dc, oldBk);
    SetTextColor(dc, oldColor);
    SelectObject(dc, old);
}

inline int measureTextWidth(HDC dc, const wchar_t* text, UINT dpi,
                            int sizePx, int weight = FW_NORMAL,
                            const wchar_t* family = nullptr) {
    if (!dc || !text || !*text) return 0;
    FontGuard font(dpi, sizePx, weight, family);
    HGDIOBJ old = SelectObject(dc, font.handle);
    RECT r{0, 0, 0, 0};
    DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    return r.right - r.left;
}

inline void drawTextGdip(Gdiplus::Graphics& g, const Gdiplus::RectF& rc, const wchar_t* text,
                         UINT dpi, float sizePx, bool bold, Gdiplus::Color color,
                         Gdiplus::StringAlignment hAlign = Gdiplus::StringAlignmentNear,
                         Gdiplus::StringAlignment vAlign = Gdiplus::StringAlignmentCenter,
                         const wchar_t* family = nullptr,
                         bool ellipsis = true) {
    if (!text || !*text) return;
    auto font = gdipFont(pxf(sizePx, dpi), bold, family);
    Gdiplus::SolidBrush brush(color);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(hAlign);
    fmt.SetLineAlignment(vAlign);
    if (ellipsis) {
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    }
    g.DrawString(text, -1, &font, rc, &fmt, &brush);
}

// ============================================================================
// DWM Modern Window Helpers (Win11 rounded corners + light caption, Win10 safe)
// ============================================================================
inline HRESULT setDwmAttribute(HWND hwnd, DWORD attr, const void* value, DWORD size) {
    if (!hwnd) return E_INVALIDARG;
    HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
    if (!dwm) dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return E_FAIL;
    using Fn = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    Fn fn = nullptr;
    FARPROC raw = GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (!raw) return E_NOTIMPL;
    static_assert(sizeof(fn) == sizeof(raw));
    std::memcpy(&fn, &raw, sizeof(fn));
    return fn(hwnd, attr, value, size);
}

inline void applyModernWindow(HWND hwnd, COLORREF captionBg = colors::CanvasBg,
                              bool rounded = true, COLORREF textColor = colors::TextPrimary) {
    if (!hwnd) return;
    constexpr DWORD kUseDarkMode = 20;
    constexpr DWORD kCornerPref  = 33;
    constexpr DWORD kCaptionClr  = 35;
    constexpr DWORD kTextClr     = 36;
    BOOL dark = FALSE;
    setDwmAttribute(hwnd, kUseDarkMode, &dark, sizeof(dark));
    DWORD corner = rounded ? 2u : 1u; // DWMWCP_ROUND = 2, DWMWCP_DONOTROUND = 1
    setDwmAttribute(hwnd, kCornerPref, &corner, sizeof(corner));
    setDwmAttribute(hwnd, kCaptionClr, &captionBg, sizeof(captionBg));
    setDwmAttribute(hwnd, kTextClr, &textColor, sizeof(textColor));
}

inline void applyFloatingWindow(HWND hwnd, bool smallRound = false,
                                COLORREF borderColor = 0xFFFFFFFF) {
    if (!hwnd) return;
    constexpr DWORD kCornerPref = 33;
    constexpr DWORD kBorderClr  = 34;
    DWORD corner = smallRound ? 3u : 2u; // DWMWCP_ROUNDSMALL = 3, DWMWCP_ROUND = 2
    setDwmAttribute(hwnd, kCornerPref, &corner, sizeof(corner));
    if (borderColor != 0xFFFFFFFF) {
        setDwmAttribute(hwnd, kBorderClr, &borderColor, sizeof(borderColor));
    }
}

// ============================================================================
// GDI+ Graphics Initialization & Double Buffering
// ============================================================================
inline void initGraphics(Gdiplus::Graphics& g, bool antiAliasText = false) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    g.SetTextRenderingHint(antiAliasText
        ? Gdiplus::TextRenderingHintAntiAliasGridFit
        : Gdiplus::TextRenderingHintClearTypeGridFit);
}

inline Gdiplus::RectF toRectF(const RECT& r) {
    return Gdiplus::RectF(
        static_cast<float>(r.left),
        static_cast<float>(r.top),
        static_cast<float>(r.right - r.left),
        static_cast<float>(r.bottom - r.top));
}

inline RECT toRect(const Gdiplus::RectF& r) {
    return RECT{
        static_cast<LONG>(std::lround(r.X)),
        static_cast<LONG>(std::lround(r.Y)),
        static_cast<LONG>(std::lround(r.X + r.Width)),
        static_cast<LONG>(std::lround(r.Y + r.Height))};
}

class DoubleBuffer {
public:
    DoubleBuffer(HDC targetDc, const RECT& rc)
        : target_(targetDc), x_(rc.left), y_(rc.top),
          w_((std::max)(1, static_cast<int>(rc.right - rc.left))),
          h_((std::max)(1, static_cast<int>(rc.bottom - rc.top))) {
        init();
    }
    DoubleBuffer(HDC targetDc, int width, int height)
        : target_(targetDc), x_(0), y_(0),
          w_((std::max)(1, width)), h_((std::max)(1, height)) {
        init();
    }
    ~DoubleBuffer() {
        if (!presented_) present();
        if (mem_) {
            if (old_) SelectObject(mem_, old_);
            DeleteDC(mem_);
        }
        if (bmp_) DeleteObject(bmp_);
    }
    DoubleBuffer(const DoubleBuffer&) = delete;
    DoubleBuffer& operator=(const DoubleBuffer&) = delete;

    HDC dc() const { return mem_ ? mem_ : target_; }
    int width() const { return w_; }
    int height() const { return h_; }
    RECT bounds() const { return RECT{0, 0, w_, h_}; }
    Gdiplus::RectF boundsF() const { return Gdiplus::RectF(0.0f, 0.0f, static_cast<float>(w_), static_cast<float>(h_)); }

    void present() {
        if (presented_) return;
        presented_ = true;
        if (mem_ && target_) {
            BitBlt(target_, x_, y_, w_, h_, mem_, 0, 0, SRCCOPY);
        }
    }

private:
    void init() {
        if (!target_) return;
        mem_ = CreateCompatibleDC(target_);
        if (!mem_) return;
        bmp_ = CreateCompatibleBitmap(target_, w_, h_);
        if (!bmp_) {
            DeleteDC(mem_);
            mem_ = nullptr;
            return;
        }
        old_ = SelectObject(mem_, bmp_);
    }

    HDC target_ = nullptr;
    HDC mem_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    int x_ = 0, y_ = 0, w_ = 1, h_ = 1;
    bool presented_ = false;
};

// ============================================================================
// Rounded Shapes, Shadows & Cards
// ============================================================================
inline void roundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
    path.Reset();
    if (r.Width <= 0.0f || r.Height <= 0.0f) return;
    float maxR = (std::min)(r.Width, r.Height) * 0.5f;
    float rad = (std::max)(0.0f, (std::min)(radius, maxR));
    if (rad <= 0.05f) {
        path.AddRectangle(r);
        path.CloseFigure();
        return;
    }
    float d = rad * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

inline void roundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float radius) {
    roundedRectPath(path, Gdiplus::RectF(x, y, w, h), radius);
}

inline void fillRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, Gdiplus::Color fill) {
    Gdiplus::GraphicsPath path;
    roundedRectPath(path, r, radius);
    Gdiplus::SolidBrush brush(fill);
    g.FillPath(&brush, &path);
}

inline void strokeRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
                              Gdiplus::Color stroke, float width = 1.0f) {
    if (width <= 0.0f || stroke.GetAlpha() == 0) return;
    Gdiplus::RectF inset = r;
    float half = width * 0.5f;
    inset.Inflate(-half, -half);
    if (inset.Width <= 0.0f || inset.Height <= 0.0f) return;
    Gdiplus::GraphicsPath path;
    roundedRectPath(path, inset, (std::max)(0.0f, radius - half));
    Gdiplus::Pen pen(stroke, width);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    g.DrawPath(&pen, &path);
}

inline void fillCanvasWash(Gdiplus::Graphics& g, const Gdiplus::RectF& r,
                           COLORREF top = colors::CanvasTop,
                           COLORREF bottom = colors::CanvasBottom) {
    Gdiplus::LinearGradientBrush grad(
        Gdiplus::PointF(r.X, r.Y),
        Gdiplus::PointF(r.X, r.Y + (std::max)(1.0f, r.Height)),
        gpColor(top), gpColor(bottom));
    g.FillRectangle(&grad, r);
}

inline void drawSoftShadow(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
                           float spread = 1.0f, BYTE strength = 14) {
    Gdiplus::RectF s2(r.X - spread, r.Y + spread * 1.4f, r.Width + spread * 2.0f, r.Height + spread * 1.4f);
    fillRoundedRect(g, s2, radius + spread, Gdiplus::Color(static_cast<BYTE>(strength / 2), 15, 23, 42));
    Gdiplus::RectF s1(r.X - spread * 0.3f, r.Y + spread * 0.7f, r.Width + spread * 0.6f, r.Height + spread * 0.5f);
    fillRoundedRect(g, s1, radius + spread * 0.3f, Gdiplus::Color(strength, 15, 23, 42));
}

inline void drawCard(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
                     COLORREF fill = colors::CardBg,
                     COLORREF border = colors::CardBorder,
                     bool shadow = true,
                     float borderWidth = 1.0f) {
    if (shadow) drawSoftShadow(g, r, radius, 1.0f, 12);
    fillRoundedRect(g, r, radius, gpColor(fill));
    if (borderWidth > 0.0f) strokeRoundedRect(g, r, radius, gpColor(border), borderWidth);
}

// ============================================================================
// Vector Icons (normalized 24x24 design space, crisp anti-aliased strokes)
// ============================================================================
enum class Icon {
    None = 0,
    // Launcher 12 actions
    Region,
    Full,
    Longshot,
    Ocr,
    Translate,
    Pin,
    Video,
    Gif,
    Collage,
    History,
    Shelf,
    Settings,
    // Common UI & Actions
    Copy,
    Save,
    Close,
    Check,
    Undo,
    ZoomIn,
    ZoomOut,
    Fit,
    Hand,
    Move,
    Search,
    Star,
    StarFilled,
    Trash,
    Plus,
    Gear,
    Swap,
    // Annotation Tools
    Rect,
    Oval,
    Line,
    Arrow,
    Brush,
    Mosaic,
    Drop,
    Text,
    // Media & Studio Controls
    Stop,
    Mic,
    MicOff,
    Speaker,
    SpeakerOff,
    ChevronUp,
    ChevronDown,
    Image,
    Import,
    Cursor,
    Edit
};

inline void drawIcon(Gdiplus::Graphics& g, Icon icon, const Gdiplus::RectF& bounds, Gdiplus::Color color) {
    if (icon == Icon::None || bounds.Width <= 1.0f || bounds.Height <= 1.0f) return;

    const float side = (std::min)(bounds.Width, bounds.Height);
    const float ox = bounds.X + (bounds.Width - side) * 0.5f;
    const float oy = bounds.Y + (bounds.Height - side) * 0.5f;
    const float u = side / 24.0f;
    auto X = [&](float v) { return ox + v * u; };
    auto Y = [&](float v) { return oy + v * u; };
    auto R = [&](float x, float y, float w, float h) { return Gdiplus::RectF(X(x), Y(y), w * u, h * u); };

    const float sw = (std::max)(1.35f, 1.9f * u);
    Gdiplus::Pen pen(color, sw);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::Pen thin(color, (std::max)(1.15f, 1.55f * u));
    thin.SetStartCap(Gdiplus::LineCapRound);
    thin.SetEndCap(Gdiplus::LineCapRound);
    thin.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush fill(color);

    auto drawCornerBrackets = [&](float m, float len) {
        float b = 24.0f - m;
        // Top-left
        g.DrawLine(&pen, X(m), Y(m + len), X(m), Y(m + 1.2f));
        g.DrawArc(&pen, X(m), Y(m), 2.4f * u, 2.4f * u, 180.0f, 90.0f);
        g.DrawLine(&pen, X(m + 1.2f), Y(m), X(m + len), Y(m));
        // Top-right
        g.DrawLine(&pen, X(b - len), Y(m), X(b - 1.2f), Y(m));
        g.DrawArc(&pen, X(b - 2.4f), Y(m), 2.4f * u, 2.4f * u, 270.0f, 90.0f);
        g.DrawLine(&pen, X(b), Y(m + 1.2f), X(b), Y(m + len));
        // Bottom-right
        g.DrawLine(&pen, X(b), Y(b - len), X(b), Y(b - 1.2f));
        g.DrawArc(&pen, X(b - 2.4f), Y(b - 2.4f), 2.4f * u, 2.4f * u, 0.0f, 90.0f);
        g.DrawLine(&pen, X(b - 1.2f), Y(b), X(b - len), Y(b));
        // Bottom-left
        g.DrawLine(&pen, X(m + len), Y(b), X(m + 1.2f), Y(b));
        g.DrawArc(&pen, X(m), Y(b - 2.4f), 2.4f * u, 2.4f * u, 90.0f, 90.0f);
        g.DrawLine(&pen, X(m), Y(b - 1.2f), X(m), Y(b - len));
    };

    switch (icon) {
    case Icon::None:
        break;

    case Icon::Region:
        drawCornerBrackets(3.5f, 4.6f);
        break;

    case Icon::Full: {
        Gdiplus::GraphicsPath p;
        roundedRectPath(p, R(3.0f, 4.5f, 18.0f, 15.0f), 2.6f * u);
        g.DrawPath(&pen, &p);
        g.DrawLine(&thin, X(3.4f), Y(8.8f), X(20.6f), Y(8.8f));
        g.FillEllipse(&fill, R(5.4f, 6.1f, 1.3f, 1.3f));
        g.FillEllipse(&fill, R(7.8f, 6.1f, 1.3f, 1.3f));
        break;
    }

    case Icon::Longshot: {
        // Scroll / document roll
        Gdiplus::GraphicsPath body;
        roundedRectPath(body, R(6.0f, 3.2f, 12.0f, 16.2f), 2.2f * u);
        g.DrawPath(&pen, &body);
        g.DrawLine(&thin, X(9.2f), Y(8.0f), X(14.8f), Y(8.0f));
        g.DrawLine(&thin, X(9.2f), Y(11.4f), X(14.8f), Y(11.4f));
        g.DrawLine(&thin, X(9.2f), Y(14.8f), X(12.8f), Y(14.8f));
        // Bottom roll curl
        Gdiplus::GraphicsPath roll;
        roundedRectPath(roll, R(4.0f, 17.6f, 14.2f, 3.2f), 1.6f * u);
        g.FillPath(&fill, &roll);
        break;
    }

    case Icon::Ocr:
        drawCornerBrackets(3.5f, 4.0f);
        g.DrawLine(&thin, X(8.0f), Y(9.0f), X(16.0f), Y(9.0f));
        g.DrawLine(&thin, X(8.0f), Y(12.0f), X(16.0f), Y(12.0f));
        g.DrawLine(&thin, X(8.0f), Y(15.0f), X(13.2f), Y(15.0f));
        break;

    case Icon::Translate: {
        // Speech bubble + crisp 'A'
        Gdiplus::GraphicsPath bubble;
        roundedRectPath(bubble, R(3.2f, 4.0f, 17.6f, 13.6f), 3.0f * u);
        g.DrawPath(&pen, &bubble);
        Gdiplus::PointF tail[3] = {
            {X(8.0f), Y(17.5f)}, {X(6.4f), Y(20.6f)}, {X(11.4f), Y(17.5f)}
        };
        g.DrawLines(&pen, tail, 3);
        // 'A' glyph inside bubble
        g.DrawLine(&thin, X(9.5f), Y(14.0f), X(12.0f), Y(7.5f));
        g.DrawLine(&thin, X(12.0f), Y(7.5f), X(14.5f), Y(14.0f));
        g.DrawLine(&thin, X(10.3f), Y(12.2f), X(13.7f), Y(12.2f));
        break;
    }

    case Icon::Pin: {
        // Classic upright macOS pushpin
        Gdiplus::GraphicsPath cap;
        roundedRectPath(cap, R(8.2f, 3.2f, 7.6f, 2.8f), 1.2f * u);
        g.FillPath(&fill, &cap);
        Gdiplus::PointF neck[4] = {
            {X(9.4f), Y(5.8f)}, {X(14.6f), Y(5.8f)},
            {X(16.6f), Y(13.4f)}, {X(7.4f), Y(13.4f)}
        };
        g.FillPolygon(&fill, neck, 4);
        Gdiplus::GraphicsPath brim;
        roundedRectPath(brim, R(6.4f, 12.2f, 11.2f, 2.8f), 1.3f * u);
        g.FillPath(&fill, &brim);
        g.DrawLine(&pen, X(12.0f), Y(14.8f), X(12.0f), Y(21.0f));
        break;
    }

    case Icon::Video: {
        Gdiplus::GraphicsPath cam;
        roundedRectPath(cam, R(3.0f, 6.4f, 12.6f, 11.2f), 2.6f * u);
        g.FillPath(&fill, &cam);
        Gdiplus::PointF lens[3] = {
            {X(15.2f), Y(10.8f)}, {X(21.0f), Y(7.2f)}, {X(21.0f), Y(16.8f)}
        };
        Gdiplus::PointF lens4[4] = {
            {X(15.0f), Y(10.2f)}, {X(20.8f), Y(7.0f)}, {X(20.8f), Y(17.0f)}, {X(15.0f), Y(13.8f)}
        };
        (void)lens;
        g.FillPolygon(&fill, lens4, 4);
        break;
    }

    case Icon::Gif: {
        // Filmstrip
        Gdiplus::GraphicsPath frame;
        roundedRectPath(frame, R(3.2f, 5.2f, 17.6f, 13.6f), 2.2f * u);
        g.DrawPath(&pen, &frame);
        g.DrawLine(&thin, X(7.4f), Y(5.6f), X(7.4f), Y(18.4f));
        g.DrawLine(&thin, X(16.6f), Y(5.6f), X(16.6f), Y(18.4f));
        g.DrawLine(&thin, X(3.6f), Y(9.8f), X(7.2f), Y(9.8f));
        g.DrawLine(&thin, X(3.6f), Y(14.2f), X(7.2f), Y(14.2f));
        g.DrawLine(&thin, X(16.8f), Y(9.8f), X(20.4f), Y(9.8f));
        g.DrawLine(&thin, X(16.8f), Y(14.2f), X(20.4f), Y(14.2f));
        g.DrawLine(&thin, X(7.6f), Y(12.0f), X(16.4f), Y(12.0f));
        break;
    }

    case Icon::Collage: {
        // 2x2 filled rounded grid
        float gSz = 7.4f, r = 1.9f * u;
        Gdiplus::GraphicsPath p;
        for (float gy : {4.0f, 12.6f}) {
            for (float gx : {4.0f, 12.6f}) {
                roundedRectPath(p, R(gx, gy, gSz, gSz), r);
                g.FillPath(&fill, &p);
            }
        }
        break;
    }

    case Icon::History: {
        // Circular arrow + clock hands (exact join at 205 deg: x=4.93, y=8.70)
        g.DrawArc(&pen, R(4.2f, 4.2f, 15.6f, 15.6f), -155.0f, 310.0f);
        g.DrawLine(&pen, X(4.3f), Y(5.3f), X(4.95f), Y(8.7f));
        g.DrawLine(&pen, X(4.95f), Y(8.7f), X(8.3f), Y(8.1f));
        // Clock hands
        g.DrawLine(&thin, X(12.0f), Y(7.8f), X(12.0f), Y(12.2f));
        g.DrawLine(&thin, X(12.0f), Y(12.2f), X(15.2f), Y(14.0f));
        break;
    }

    case Icon::Shelf: {
        // Open inbox tray with top stack bar
        Gdiplus::GraphicsPath tray;
        roundedRectPath(tray, R(3.2f, 5.2f, 17.6f, 13.6f), 2.8f * u);
        g.DrawPath(&pen, &tray);
        Gdiplus::PointF shelfFill[6] = {
            {X(3.6f), Y(12.8f)}, {X(8.2f), Y(12.8f)}, {X(9.6f), Y(15.0f)},
            {X(14.4f), Y(15.0f)}, {X(15.8f), Y(12.8f)}, {X(20.4f), Y(12.8f)}
        };
        g.DrawLines(&pen, shelfFill, 6);
        g.DrawLine(&thin, X(7.4f), Y(8.8f), X(16.6f), Y(8.8f));
        break;
    }

    case Icon::Settings:
    case Icon::Gear: {
        constexpr float kPi = 3.14159265358979323846f;
        const bool filled = (icon == Icon::Settings);
        const float cx = X(12.0f), cy = Y(12.0f);
        const float outerR = 8.8f * u;
        const float midR   = 6.4f * u;
        const float holeR  = 3.1f * u;
        if (filled) {
            Gdiplus::GraphicsPath gear;
            constexpr int teeth = 8;
            Gdiplus::PointF pts[teeth * 4];
            for (int i = 0; i < teeth; ++i) {
                float a0 = (i * 2.0f * kPi) / teeth;
                float step = (2.0f * kPi) / (teeth * 4.0f);
                pts[i * 4 + 0] = {cx + std::cos(a0 - step * 0.7f) * midR,   cy + std::sin(a0 - step * 0.7f) * midR};
                pts[i * 4 + 1] = {cx + std::cos(a0 - step * 0.45f) * outerR, cy + std::sin(a0 - step * 0.45f) * outerR};
                pts[i * 4 + 2] = {cx + std::cos(a0 + step * 0.45f) * outerR, cy + std::sin(a0 + step * 0.45f) * outerR};
                pts[i * 4 + 3] = {cx + std::cos(a0 + step * 0.7f) * midR,   cy + std::sin(a0 + step * 0.7f) * midR};
            }
            gear.AddClosedCurve(pts, teeth * 4, 0.15f);
            gear.SetFillMode(Gdiplus::FillModeAlternate);
            gear.AddEllipse(cx - holeR, cy - holeR, holeR * 2.0f, holeR * 2.0f);
            g.FillPath(&fill, &gear);
        } else {
            g.DrawEllipse(&pen, cx - holeR, cy - holeR, holeR * 2.0f, holeR * 2.0f);
            g.DrawEllipse(&thin, cx - midR, cy - midR, midR * 2.0f, midR * 2.0f);
            for (int i = 0; i < 8; ++i) {
                float a = (i * kPi) / 4.0f;
                g.DrawLine(&pen,
                    cx + std::cos(a) * (midR + 0.3f * u), cy + std::sin(a) * (midR + 0.3f * u),
                    cx + std::cos(a) * outerR, cy + std::sin(a) * outerR);
            }
        }
        break;
    }

    case Icon::Copy: {
        // Clean non-overlapping back sheet L-contour + rounded front sheet
        Gdiplus::GraphicsPath back;
        back.AddLine(X(6.8f), Y(16.2f), X(6.2f), Y(16.2f));
        back.AddArc(R(4.2f, 12.2f, 4.0f, 4.0f), 90.0f, 90.0f);
        back.AddLine(X(4.2f), Y(14.2f), X(4.2f), Y(6.2f));
        back.AddArc(R(4.2f, 4.2f, 4.0f, 4.0f), 180.0f, 90.0f);
        back.AddLine(X(6.2f), Y(4.2f), X(13.4f), Y(4.2f));
        back.AddArc(R(11.4f, 4.2f, 4.0f, 4.0f), 270.0f, 70.0f);
        g.DrawPath(&thin, &back);
        Gdiplus::GraphicsPath front;
        roundedRectPath(front, R(8.4f, 7.6f, 11.2f, 12.4f), 2.2f * u);
        g.DrawPath(&pen, &front);
        break;
    }

    case Icon::Save: {
        // Down arrow into tray (macOS square.and.arrow.down style)
        g.DrawLine(&pen, X(12.0f), Y(4.0f), X(12.0f), Y(14.6f));
        g.DrawLine(&pen, X(8.2f), Y(11.0f), X(12.0f), Y(14.8f));
        g.DrawLine(&pen, X(15.8f), Y(11.0f), X(12.0f), Y(14.8f));
        Gdiplus::PointF tray[4] = {
            {X(4.5f), Y(14.8f)}, {X(4.5f), Y(19.2f)},
            {X(19.5f), Y(19.2f)}, {X(19.5f), Y(14.8f)}
        };
        g.DrawLines(&pen, tray, 4);
        break;
    }

    case Icon::Close:
        g.DrawLine(&pen, X(6.2f), Y(6.2f), X(17.8f), Y(17.8f));
        g.DrawLine(&pen, X(17.8f), Y(6.2f), X(6.2f), Y(17.8f));
        break;

    case Icon::Check: {
        Gdiplus::PointF pts[3] = {
            {X(5.2f), Y(12.4f)}, {X(10.0f), Y(17.2f)}, {X(18.8f), Y(7.2f)}
        };
        g.DrawLines(&pen, pts, 3);
        break;
    }

    case Icon::Undo: {
        g.DrawLine(&pen, X(6.0f), Y(9.5f), X(9.6f), Y(6.0f));
        g.DrawLine(&pen, X(6.0f), Y(9.5f), X(9.6f), Y(13.0f));
        g.DrawLine(&pen, X(6.4f), Y(9.5f), X(14.2f), Y(9.5f));
        g.DrawArc(&pen, R(9.8f, 9.5f, 8.6f, 8.6f), 270.0f, 180.0f);
        g.DrawLine(&pen, X(14.1f), Y(18.1f), X(10.0f), Y(18.1f));
        break;
    }

    case Icon::ZoomIn:
    case Icon::ZoomOut:
    case Icon::Search: {
        g.DrawEllipse(&pen, R(4.2f, 4.2f, 12.2f, 12.2f));
        g.DrawLine(&pen, X(14.8f), Y(14.8f), X(19.8f), Y(19.8f));
        if (icon == Icon::ZoomIn || icon == Icon::ZoomOut) {
            g.DrawLine(&thin, X(7.8f), Y(10.3f), X(12.8f), Y(10.3f));
            if (icon == Icon::ZoomIn) {
                g.DrawLine(&thin, X(10.3f), Y(7.8f), X(10.3f), Y(12.8f));
            }
        }
        break;
    }

    case Icon::Fit:
        drawCornerBrackets(4.2f, 4.2f);
        break;

    case Icon::Hand: {
        // Stylized open palm / pan hand
        Gdiplus::GraphicsPath palm;
        roundedRectPath(palm, R(6.4f, 10.6f, 11.2f, 9.4f), 4.2f * u);
        g.DrawPath(&pen, &palm);
        g.DrawLine(&thin, X(8.2f), Y(11.2f), X(8.2f), Y(5.6f));
        g.DrawLine(&thin, X(11.0f), Y(10.6f), X(11.0f), Y(4.4f));
        g.DrawLine(&thin, X(13.8f), Y(10.6f), X(13.8f), Y(5.0f));
        g.DrawLine(&thin, X(16.6f), Y(11.6f), X(16.6f), Y(7.2f));
        g.DrawLine(&thin, X(6.4f), Y(15.2f), X(4.4f), Y(12.6f));
        break;
    }

    case Icon::Move: {
        // 4-way drag arrows
        g.DrawLine(&thin, X(12.0f), Y(4.2f), X(12.0f), Y(19.8f));
        g.DrawLine(&thin, X(4.2f), Y(12.0f), X(19.8f), Y(12.0f));
        g.DrawLine(&thin, X(9.6f), Y(6.6f), X(12.0f), Y(4.2f));
        g.DrawLine(&thin, X(14.4f), Y(6.6f), X(12.0f), Y(4.2f));
        g.DrawLine(&thin, X(9.6f), Y(17.4f), X(12.0f), Y(19.8f));
        g.DrawLine(&thin, X(14.4f), Y(17.4f), X(12.0f), Y(19.8f));
        g.DrawLine(&thin, X(6.6f), Y(9.6f), X(4.2f), Y(12.0f));
        g.DrawLine(&thin, X(6.6f), Y(14.4f), X(4.2f), Y(12.0f));
        g.DrawLine(&thin, X(17.4f), Y(9.6f), X(19.8f), Y(12.0f));
        g.DrawLine(&thin, X(17.4f), Y(14.4f), X(19.8f), Y(12.0f));
        break;
    }

    case Icon::Star:
    case Icon::StarFilled: {
        constexpr float kPi = 3.14159265358979323846f;
        Gdiplus::PointF pts[10];
        const float cx = X(12.0f), cy = Y(12.2f);
        const float ro = 8.4f * u, ri = 3.8f * u;
        for (int i = 0; i < 10; ++i) {
            float a = -kPi * 0.5f + i * (kPi / 5.0f);
            float rad = (i % 2 == 0) ? ro : ri;
            pts[i] = {cx + std::cos(a) * rad, cy + std::sin(a) * rad};
        }
        if (icon == Icon::StarFilled) g.FillPolygon(&fill, pts, 10);
        else g.DrawPolygon(&pen, pts, 10);
        break;
    }

    case Icon::Trash: {
        g.DrawLine(&pen, X(4.8f), Y(6.6f), X(19.2f), Y(6.6f));
        g.DrawLine(&pen, X(9.4f), Y(4.2f), X(14.6f), Y(4.2f));
        Gdiplus::PointF bin[4] = {
            {X(6.6f), Y(6.8f)}, {X(7.6f), Y(19.6f)},
            {X(16.4f), Y(19.6f)}, {X(17.4f), Y(6.8f)}
        };
        g.DrawLines(&pen, bin, 4);
        g.DrawLine(&thin, X(10.2f), Y(10.0f), X(10.2f), Y(16.4f));
        g.DrawLine(&thin, X(13.8f), Y(10.0f), X(13.8f), Y(16.4f));
        break;
    }

    case Icon::Plus:
        g.DrawLine(&pen, X(12.0f), Y(5.2f), X(12.0f), Y(18.8f));
        g.DrawLine(&pen, X(5.2f), Y(12.0f), X(18.8f), Y(12.0f));
        break;

    case Icon::Swap: {
        // Right arrow top, left arrow bottom
        g.DrawLine(&pen, X(5.2f), Y(8.6f), X(18.8f), Y(8.6f));
        g.DrawLine(&pen, X(15.4f), Y(5.4f), X(18.8f), Y(8.6f));
        g.DrawLine(&pen, X(15.4f), Y(11.8f), X(18.8f), Y(8.6f));
        g.DrawLine(&pen, X(18.8f), Y(15.4f), X(5.2f), Y(15.4f));
        g.DrawLine(&pen, X(8.6f), Y(12.2f), X(5.2f), Y(15.4f));
        g.DrawLine(&pen, X(8.6f), Y(18.6f), X(5.2f), Y(15.4f));
        break;
    }

    case Icon::Rect: {
        Gdiplus::GraphicsPath p;
        roundedRectPath(p, R(4.2f, 5.4f, 15.6f, 13.2f), 2.0f * u);
        g.DrawPath(&pen, &p);
        break;
    }

    case Icon::Oval:
        g.DrawEllipse(&pen, R(3.8f, 5.4f, 16.4f, 13.2f));
        break;

    case Icon::Line:
        g.DrawLine(&pen, X(5.2f), Y(18.8f), X(18.8f), Y(5.2f));
        break;

    case Icon::Arrow: {
        g.DrawLine(&pen, X(5.4f), Y(18.6f), X(18.4f), Y(5.6f));
        g.DrawLine(&pen, X(11.6f), Y(5.4f), X(18.6f), Y(5.4f));
        g.DrawLine(&pen, X(18.6f), Y(5.4f), X(18.6f), Y(12.4f));
        break;
    }

    case Icon::Brush:
    case Icon::Edit: {
        // Diagonal pencil / brush nib
        Gdiplus::PointF body[5] = {
            {X(5.2f), Y(18.8f)}, {X(6.4f), Y(14.4f)}, {X(15.6f), Y(5.2f)},
            {X(18.8f), Y(8.4f)}, {X(9.6f), Y(17.6f)}
        };
        g.DrawPolygon(&pen, body, 5);
        g.DrawLine(&thin, X(13.6f), Y(7.2f), X(16.8f), Y(10.4f));
        break;
    }

    case Icon::Mosaic: {
        // 3x3 pixel grid checkerboard
        float cell = 4.6f;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                if ((row + col) % 2 == 0) {
                    g.FillRectangle(&fill, R(5.1f + col * cell, 5.1f + row * cell, cell - 0.6f, cell - 0.6f));
                } else {
                    Gdiplus::SolidBrush half(Gdiplus::Color(static_cast<BYTE>(color.GetAlpha() * 0.35f),
                                                            color.GetR(), color.GetG(), color.GetB()));
                    g.FillRectangle(&half, R(5.1f + col * cell, 5.1f + row * cell, cell - 0.6f, cell - 0.6f));
                }
            }
        }
        break;
    }

    case Icon::Drop: {
        // Filled water drop in a circle, like the macOS blur tool
        g.DrawEllipse(&pen, R(3.0f, 3.0f, 18.0f, 18.0f));
        Gdiplus::GraphicsPath drop;
        drop.AddArc(R(8.2f, 9.4f, 7.6f, 7.6f), -30.0f, 240.0f);
        drop.AddLine(X(8.7f), Y(11.3f), X(12.0f), Y(6.0f));
        drop.CloseFigure();
        g.FillPath(&fill, &drop);
        break;
    }

    case Icon::Text: {
        g.DrawLine(&pen, X(5.6f), Y(6.0f), X(18.4f), Y(6.0f));
        g.DrawLine(&pen, X(12.0f), Y(6.0f), X(12.0f), Y(18.6f));
        g.DrawLine(&pen, X(9.0f), Y(18.6f), X(15.0f), Y(18.6f));
        break;
    }

    case Icon::Stop: {
        Gdiplus::GraphicsPath p;
        roundedRectPath(p, R(6.0f, 6.0f, 12.0f, 12.0f), 2.4f * u);
        g.FillPath(&fill, &p);
        break;
    }

    case Icon::Mic:
    case Icon::MicOff: {
        Gdiplus::GraphicsPath cap;
        roundedRectPath(cap, R(9.0f, 4.0f, 6.0f, 9.6f), 3.0f * u);
        g.DrawPath(&pen, &cap);
        g.DrawArc(&pen, R(6.2f, 7.6f, 11.6f, 9.2f), 0.0f, 180.0f);
        g.DrawLine(&pen, X(12.0f), Y(16.8f), X(12.0f), Y(20.0f));
        g.DrawLine(&pen, X(8.6f), Y(20.0f), X(15.4f), Y(20.0f));
        if (icon == Icon::MicOff) {
            g.DrawLine(&pen, X(4.8f), Y(4.8f), X(19.2f), Y(19.2f));
        }
        break;
    }

    case Icon::Speaker:
    case Icon::SpeakerOff: {
        Gdiplus::PointF cone[6] = {
            {X(4.4f), Y(9.6f)}, {X(8.0f), Y(9.6f)}, {X(12.6f), Y(5.8f)},
            {X(12.6f), Y(18.2f)}, {X(8.0f), Y(14.4f)}, {X(4.4f), Y(14.4f)}
        };
        g.DrawPolygon(&pen, cone, 6);
        if (icon == Icon::Speaker) {
            g.DrawArc(&thin, R(13.6f, 8.6f, 3.6f, 6.8f), -55.0f, 110.0f);
            g.DrawArc(&thin, R(15.2f, 6.2f, 5.2f, 11.6f), -55.0f, 110.0f);
        } else {
            g.DrawLine(&pen, X(15.8f), Y(9.4f), X(20.4f), Y(14.6f));
            g.DrawLine(&pen, X(20.4f), Y(9.4f), X(15.8f), Y(14.6f));
        }
        break;
    }

    case Icon::ChevronUp: {
        Gdiplus::PointF pts[3] = {{X(6.4f), Y(14.8f)}, {X(12.0f), Y(9.2f)}, {X(17.6f), Y(14.8f)}};
        g.DrawLines(&pen, pts, 3);
        break;
    }

    case Icon::ChevronDown: {
        Gdiplus::PointF pts[3] = {{X(6.4f), Y(9.2f)}, {X(12.0f), Y(14.8f)}, {X(17.6f), Y(9.2f)}};
        g.DrawLines(&pen, pts, 3);
        break;
    }

    case Icon::Image: {
        Gdiplus::GraphicsPath p;
        roundedRectPath(p, R(3.6f, 4.8f, 16.8f, 14.4f), 2.4f * u);
        g.DrawPath(&pen, &p);
        g.FillEllipse(&fill, R(7.0f, 7.6f, 2.4f, 2.4f));
        Gdiplus::PointF mtn[4] = {
            {X(5.2f), Y(16.8f)}, {X(10.0f), Y(12.0f)}, {X(13.2f), Y(15.0f)}, {X(16.4f), Y(11.4f)}
        };
        g.DrawLines(&thin, mtn, 4);
        break;
    }

    case Icon::Import: {
        g.DrawLine(&pen, X(12.0f), Y(14.8f), X(12.0f), Y(4.4f));
        g.DrawLine(&pen, X(8.2f), Y(8.2f), X(12.0f), Y(4.4f));
        g.DrawLine(&pen, X(15.8f), Y(8.2f), X(12.0f), Y(4.4f));
        Gdiplus::PointF tray[4] = {
            {X(4.5f), Y(14.6f)}, {X(4.5f), Y(19.2f)},
            {X(19.5f), Y(19.2f)}, {X(19.5f), Y(14.6f)}
        };
        g.DrawLines(&pen, tray, 4);
        break;
    }

    case Icon::Cursor: {
        Gdiplus::PointF ptr[7] = {
            {X(6.4f), Y(4.2f)}, {X(6.4f), Y(18.6f)}, {X(10.2f), Y(15.0f)},
            {X(13.0f), Y(20.2f)}, {X(15.4f), Y(19.0f)}, {X(12.6f), Y(13.8f)},
            {X(17.6f), Y(13.4f)}
        };
        g.DrawPolygon(&pen, ptr, 7);
        break;
    }
    }
}

// ============================================================================
// High-Level macOS Controls (Buttons, Segmented, Toggle, Section Header, Input)
// ============================================================================
enum class ButtonStyle {
    Primary,
    Secondary,
    Ghost,
    Danger,
    DarkGhost,
    DarkPrimary,
    DarkDanger
};

struct ButtonState {
    bool hovered  = false;
    bool pressed  = false;
    bool selected = false;
    bool disabled = false;
    bool focused  = false;
};

inline void drawButton(Gdiplus::Graphics& g, const Gdiplus::RectF& r, UINT dpi,
                       const wchar_t* label, ButtonStyle style, const ButtonState& st,
                       Icon icon = Icon::None, float radius = -1.0f) {
    float rad = radius >= 0.0f
        ? radius
        : (style == ButtonStyle::Primary || style == ButtonStyle::Danger || style == ButtonStyle::DarkPrimary
            ? r.Height * 0.5f
            : pxf(8.0f, dpi));

    Gdiplus::Color bg(0, 0, 0, 0);
    Gdiplus::Color border(0, 0, 0, 0);
    Gdiplus::Color fg = gpColor(colors::TextPrimary);

    switch (style) {
    case ButtonStyle::Primary:
        bg = st.disabled ? gpColor(blendRgb(colors::Accent, colors::CardBg, 0.55f))
           : st.pressed  ? gpColor(colors::AccentPressed)
           : st.hovered  ? gpColor(colors::AccentHover)
                         : gpColor(colors::Accent);
        fg = gpColor(colors::TextOnAccent);
        break;
    case ButtonStyle::Secondary:
        bg = st.disabled ? gpColor(colors::ControlBg)
           : st.pressed  ? gpColor(colors::CardPressed)
           : st.hovered  ? gpColor(colors::CardHover)
           : st.selected ? gpColor(colors::AccentSoft)
                         : gpColor(colors::CardBg);
        border = st.selected ? gpColor(colors::Accent)
               : st.hovered  ? gpColor(colors::CardBorderHover)
                             : gpColor(colors::CardBorderStrong);
        fg = st.disabled ? gpColor(colors::TextMuted)
           : st.selected ? gpColor(colors::Accent)
                         : gpColor(colors::TextPrimary);
        break;
    case ButtonStyle::Ghost:
        bg = st.pressed  ? gpColor(colors::ControlHover)
           : st.selected ? gpColor(colors::AccentSoft)
           : st.hovered  ? gpColor(colors::ControlBg)
                         : Gdiplus::Color(0, 0, 0, 0);
        fg = st.disabled ? gpColor(colors::TextMuted)
           : st.selected ? gpColor(colors::Accent)
                         : gpColor(colors::TextSecondary);
        break;
    case ButtonStyle::Danger:
        bg = st.disabled ? gpColor(blendRgb(colors::Danger, colors::CardBg, 0.55f))
           : st.pressed  ? gpColor(colors::DangerPressed)
           : st.hovered  ? gpColor(colors::DangerHover)
                         : gpColor(colors::Danger);
        fg = gpColor(colors::TextOnAccent);
        break;
    case ButtonStyle::DarkGhost:
        bg = st.selected ? colors::hudActive()
           : st.pressed  ? colors::hudPressed()
           : st.hovered  ? colors::hudHover()
                         : Gdiplus::Color(0, 0, 0, 0);
        fg = st.disabled ? colors::hudTextMuted(110) : colors::hudText();
        break;
    case ButtonStyle::DarkPrimary:
        bg = st.pressed ? gpColor(colors::AccentPressed)
           : st.hovered ? gpColor(colors::AccentHover)
                        : colors::hudActive();
        fg = gpColor(colors::TextOnAccent);
        break;
    case ButtonStyle::DarkDanger:
        bg = st.pressed ? Gdiplus::Color(255, 210, 56, 60)
           : st.hovered ? Gdiplus::Color(235, 246, 93, 97)
                        : Gdiplus::Color(0, 0, 0, 0);
        fg = (st.hovered || st.pressed) ? gpColor(colors::TextOnAccent) : colors::hudDanger();
        break;
    }

    if (bg.GetAlpha() > 0) fillRoundedRect(g, r, rad, bg);
    if (border.GetAlpha() > 0) strokeRoundedRect(g, r, rad, border, 1.0f);
    if (st.focused) strokeRoundedRect(g, r, rad, gpColor(colors::Accent, 140), 1.5f);

    const bool hasIcon = icon != Icon::None;
    const bool hasLabel = label && *label;
    const float iconSize = (std::min)(r.Height * 0.56f, pxf(16.0f, dpi));

    if (hasIcon && !hasLabel) {
        Gdiplus::RectF ir(
            r.X + (r.Width - iconSize) * 0.5f,
            r.Y + (r.Height - iconSize) * 0.5f,
            iconSize, iconSize);
        drawIcon(g, icon, ir, fg);
    } else if (hasIcon && hasLabel) {
        const float gap = pxf(5.0f, dpi);
        const float pad = pxf(10.0f, dpi);
        Gdiplus::RectF ir(r.X + pad, r.Y + (r.Height - iconSize) * 0.5f, iconSize, iconSize);
        drawIcon(g, icon, ir, fg);
        Gdiplus::RectF tr(ir.X + ir.Width + gap, r.Y, (std::max)(0.0f, r.Width - pad * 2.0f - iconSize - gap), r.Height);
        drawTextGdip(g, tr, label, dpi, 13.0f,
                     style == ButtonStyle::Primary || style == ButtonStyle::Danger || style == ButtonStyle::DarkPrimary,
                     fg, Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
    } else if (hasLabel) {
        drawTextGdip(g, r, label, dpi, 13.0f,
                     style == ButtonStyle::Primary || style == ButtonStyle::Danger || style == ButtonStyle::DarkPrimary,
                     fg, Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
    }
}

inline void drawSegmented(Gdiplus::Graphics& g, const Gdiplus::RectF& r, UINT dpi,
                          const wchar_t* const* labels, int count,
                          int selectedIndex, int hoverIndex = -1) {
    if (count <= 0 || !labels) return;
    const float rad = pxf(8.0f, dpi);
    fillRoundedRect(g, r, rad, gpColor(colors::ControlBg));
    strokeRoundedRect(g, r, rad, gpColor(colors::CardBorder), 1.0f);

    const float pad = pxf(3.0f, dpi);
    const float segW = (r.Width - pad * 2.0f) / static_cast<float>(count);
    const float segH = r.Height - pad * 2.0f;
    const float segRad = (std::max)(2.0f, rad - pad * 0.6f);

    for (int i = 0; i < count; ++i) {
        Gdiplus::RectF cell(r.X + pad + segW * i, r.Y + pad, segW, segH);
        if (i == selectedIndex) {
            drawSoftShadow(g, cell, segRad, 0.7f, 12);
            fillRoundedRect(g, cell, segRad, gpColor(colors::CardBg));
            strokeRoundedRect(g, cell, segRad, gpColor(colors::CardBorder, 180), 0.75f);
        } else if (i == hoverIndex) {
            fillRoundedRect(g, cell, segRad, gpColor(colors::CardBg, 130));
        }
        drawTextGdip(g, cell, labels[i], dpi, 12.5f, i == selectedIndex,
                     gpColor(i == selectedIndex ? colors::TextPrimary : colors::TextSecondary),
                     Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
    }
}

inline int hitTestSegmented(const RECT& r, int count, POINT pt) {
    if (count <= 0 || !PtInRect(&r, pt)) return -1;
    int w = r.right - r.left;
    if (w <= 0) return -1;
    int idx = static_cast<int>((pt.x - r.left) * count / w);
    return (std::max)(0, (std::min)(count - 1, idx));
}

inline void drawToggle(Gdiplus::Graphics& g, const Gdiplus::RectF& r,
                       bool checked, bool hovered = false, bool disabled = false) {
    const float h = r.Height;
    const float rad = h * 0.5f;
    COLORREF track = disabled
        ? (checked ? blendRgb(colors::Accent, colors::CardBg, 0.55f) : RGB(0xE2, 0xE6, 0xEE))
        : (checked ? (hovered ? colors::AccentHover : colors::Accent)
                   : (hovered ? RGB(0xC0, 0xC7, 0xD4) : RGB(0xD2, 0xD7, 0xE1)));
    fillRoundedRect(g, r, rad, gpColor(track));

    const float margin = (std::max)(2.0f, h * 0.11f);
    const float thumbD = h - margin * 2.0f;
    const float tx = checked ? (r.X + r.Width - margin - thumbD) : (r.X + margin);
    const float ty = r.Y + margin;
    Gdiplus::RectF thumb(tx, ty, thumbD, thumbD);
    Gdiplus::RectF shadow(tx, ty + 1.0f, thumbD, thumbD);
    Gdiplus::SolidBrush sb(Gdiplus::Color(28, 15, 23, 42));
    g.FillEllipse(&sb, shadow);
    Gdiplus::SolidBrush tb(gpColor(colors::CardBg));
    g.FillEllipse(&tb, thumb);
}

inline void drawSectionHeader(Gdiplus::Graphics& g, const Gdiplus::RectF& r, UINT dpi,
                              COLORREF barColor, const wchar_t* title) {
    const float barW = pxf(4.0f, dpi);
    const float barH = (std::min)(r.Height * 0.72f, pxf(15.0f, dpi));
    Gdiplus::RectF bar(r.X, r.Y + (r.Height - barH) * 0.5f, barW, barH);
    fillRoundedRect(g, bar, barW * 0.5f, gpColor(barColor));

    const float gap = pxf(8.0f, dpi);
    Gdiplus::RectF tr(r.X + barW + gap, r.Y, (std::max)(0.0f, r.Width - barW - gap), r.Height);
    drawTextGdip(g, tr, title, dpi, 14.0f, true, gpColor(colors::TextPrimary),
                 Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentCenter);
}

inline void drawSectionHeaderCrisp(HDC dc, const RECT& r, UINT dpi,
                                   COLORREF barColor, const wchar_t* title) {
    const int barW = (std::max)(3, px(4, dpi));
    const int barH = (std::min)(static_cast<int>(r.bottom - r.top), px(15, dpi));
    {
        Gdiplus::Graphics g(dc);
        initGraphics(g);
        Gdiplus::RectF bar(static_cast<float>(r.left),
                           static_cast<float>(r.top + ((r.bottom - r.top) - barH) / 2),
                           static_cast<float>(barW), static_cast<float>(barH));
        fillRoundedRect(g, bar, static_cast<float>(barW) * 0.5f, gpColor(barColor));
    }
    RECT tr = r;
    tr.left += barW + px(8, dpi);
    drawText(dc, tr, title, dpi, 14, FW_BOLD, colors::TextPrimary);
}

// ============================================================================
// Flat Borderless Input Controls (no legacy WS_EX_CLIENTEDGE 3D sunken edges)
// ============================================================================
inline void drawInputFrame(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
                           bool focused = false, bool hovered = false,
                           COLORREF bg = colors::InputBg,
                           COLORREF border = colors::CardBorderStrong) {
    fillRoundedRect(g, r, radius, gpColor(bg));
    if (focused) {
        Gdiplus::RectF ring = r;
        ring.Inflate(1.0f, 1.0f);
        strokeRoundedRect(g, ring, radius + 1.0f, gpColor(colors::Accent, 60), 2.0f);
        strokeRoundedRect(g, r, radius, gpColor(colors::Accent), 1.25f);
    } else {
        strokeRoundedRect(g, r, radius, gpColor(hovered ? colors::CardBorderHover : border), 1.0f);
    }
}

inline HWND createFlatEdit(HWND parent, int id, DWORD extraStyle = 0,
                           const wchar_t* initialText = L"", HINSTANCE inst = nullptr) {
    HINSTANCE hInst = inst ? inst : reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
    return CreateWindowExW(
        0, L"EDIT", initialText ? initialText : L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
}

inline HWND createFlatMultilineEdit(HWND parent, int id, bool readOnly = false, HINSTANCE inst = nullptr) {
    HINSTANCE hInst = inst ? inst : reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL;
    if (readOnly) style |= ES_READONLY;
    return CreateWindowExW(
        0, L"EDIT", L"", style,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
}

inline void setEditPadding(HWND edit, UINT dpi, int horizPx = 6) {
    if (!edit) return;
    int m = px(horizPx, dpi);
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(m, m));
}

inline HBRUSH whiteBrush() {
    static HBRUSH b = CreateSolidBrush(colors::CardBg);
    return b;
}

inline HBRUSH canvasBrush() {
    static HBRUSH b = CreateSolidBrush(colors::CanvasBg);
    return b;
}

inline HBRUSH purpleTintBrush() {
    static HBRUSH b = CreateSolidBrush(colors::PurpleTint);
    return b;
}

inline HBRUSH tealTintBrush() {
    static HBRUSH b = CreateSolidBrush(colors::TealTint);
    return b;
}

// ============================================================================
// Subtle Action Badge Helper (rounded square pastel fill + centered icon)
// ============================================================================
inline void drawIconBadge(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
                          COLORREF badgeBg, Icon icon, COLORREF iconColor, float iconScale = 0.60f) {
    fillRoundedRect(g, r, radius, gpColor(badgeBg));
    const float s = (std::min)(r.Width, r.Height) * iconScale;
    Gdiplus::RectF ir(r.X + (r.Width - s) * 0.5f, r.Y + (r.Height - s) * 0.5f, s, s);
    drawIcon(g, icon, ir, gpColor(iconColor));
}

} // namespace bloodsnap::ui

#endif // BLOODSNAP_WIN_UI_THEME_H
