#pragma once
#include "ui_theme.h"
#include <algorithm>

namespace trayIcon {
inline bool lightTaskbar() {
    DWORD light = 0, size = sizeof light;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS && light;
}

// The small mark of mac/capture_mark.h as a line icon, without the app icon's tile.
inline bool draw(Gdiplus::Bitmap& bitmap, bool light) {
    Gdiplus::Graphics gr(&bitmap);
    gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    const float size = float(bitmap.GetWidth());
    // The mark spans 578 units. Fill the whole notification area slot.
    const float scale = size / 580;
    gr.TranslateTransform(size / 2, size / 2);
    gr.ScaleTransform(scale, -scale);
    const Gdiplus::Color ink = light ? Gdiplus::Color(255, 26, 26, 26) : Gdiplus::Color(255, 255, 255, 255);
    Gdiplus::Pen pen(ink, std::max(46.f, 1.35f / scale));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    const float edge = 289 - pen.GetWidth() / 2;
    for (int i = 0; i < 2; ++i) {
        Gdiplus::GraphicsPath corner;
        corner.AddLine(-edge, 70.f, -edge, edge - 104);
        corner.AddBezier(-edge, edge - 104, -edge, edge - 35, 35 - edge, edge, 104 - edge, edge);
        corner.AddLine(104 - edge, edge, -70.f, edge);
        gr.DrawPath(&pen, &corner);
        gr.RotateTransform(180);
    }
    const Gdiplus::PointF splash[] = {
        {-115, 55}, {-215, 172}, {-128, 193}, {-76, 146}, {-12, 87}, {5, 115}, {47, 193},
        {83, 249}, {121, 220}, {105, 171}, {84, 103}, {135, 102}, {199, 139},
        {269, 178}, {287, 106}, {220, 77}, {121, 36}, {121, 11}, {151, -55},
        {188, -130}, {144, -157}, {92, -127}, {29, -92}, {-4, -119}, {-36, -181},
        {-75, -250}, {-126, -224}, {-102, -158}, {-76, -89}, {-142, -102}, {-201, -137},
        {-264, -172}, {-290, -104}, {-226, -77}, {-168, -52}, {-73, -9}, {-115, 55}};
    Gdiplus::GraphicsPath path;
    path.AddBeziers(splash, int(std::size(splash)));
    path.CloseFigure();
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    return gr.DrawPath(&pen, &path) == Gdiplus::Ok;
}

// The caller destroys the icon.
inline HICON create() {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    const UINT dpi = taskbar ? GetDpiForWindow(taskbar) : GetDpiForSystem();
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : 96);
    Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);
    HICON icon = nullptr;
    if (!draw(bitmap, lightTaskbar()) || bitmap.GetHICON(&icon) != Gdiplus::Ok) return nullptr;
    return icon;
}
} // namespace trayIcon
