// Opens the real collage window on synthetic images and checks what the export button saves.
#include "../win/collage.cpp"
#include "../win/capture_effects_image.h"
#include <cassert>
#include <cstdio>

static HBITMAP saved;
bool saveImage(HWND, HBITMAP image, bool) {
    if (saved) DeleteObject(saved);
    saved = HBITMAP(CopyImage(image, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
    // The app's PNG writer reads alpha only from this kind of bitmap.
    assert(captureEffects::imageView(image));
    return true;
}
static DWORD at(int x, int y) {
    BITMAP b{};
    assert(GetObjectW(saved, sizeof b, &b) && x < b.bmWidth && y < b.bmHeight);
    // CopyImage may flip the rows; ask GDI for a top-down copy instead.
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), b.bmWidth, -b.bmHeight, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    std::vector<DWORD> p(size_t(b.bmWidth) * b.bmHeight);
    HDC dc = GetDC(nullptr);
    assert(GetDIBits(dc, saved, 0, b.bmHeight, p.data(), &info, DIB_RGB_COLORS) == b.bmHeight);
    ReleaseDC(nullptr, dc);
    return p[size_t(y) * b.bmWidth + x];
}
static SIZE size() { BITMAP b{}; GetObjectW(saved, sizeof b, &b); return {b.bmWidth, b.bmHeight}; }
static void add(int w, int h, COLORREF color) {
    HDC dc = GetDC(nullptr), mem = CreateCompatibleDC(dc);
    HBITMAP image = CreateCompatibleBitmap(dc, w, h);
    HGDIOBJ old = SelectObject(mem, image);
    RECT r{0, 0, w, h};
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(mem, &r, brush);
    DeleteObject(brush);
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(nullptr, dc);
    assert(addCollage(image));
    DeleteObject(image);
}
static void click(const RECT& r) {
    LPARAM p = MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    SendMessageW(g.win, WM_LBUTTONDOWN, MK_LBUTTON, p);
    SendMessageW(g.win, WM_LBUTTONUP, 0, p);
}
static void choose(int mode) {
    RECT r = g.segRect;
    int w = (r.right - r.left) / 4;
    click({r.left + w * mode, r.top, r.left + w * (mode + 1), r.bottom});
    assert(g.layoutMode == mode);
}

int main(int argc, char** argv) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    HWND owner = CreateWindowW(L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
    showCollage(owner);
    assert(g.win);
    computeMetrics(g.win);
    add(200, 400, RGB(200, 30, 30));
    add(100, 100, RGB(30, 160, 60));
    g.gapPx = 20; g.padPx = 10;

    // A row: the small square grows to the height of its neighbor.
    choose(0);
    click(g.exportBtn);
    assert(size().cx == 10 + 200 + 20 + 400 + 10 && size().cy == 420);
    assert((at(110, 200) & 0xffffff) == 0xc81e1e && (at(250, 200) & 0xffffff) == 0x1ea03c && (at(620, 200) & 0xffffff) == 0x1ea03c);
    assert(at(220, 200) == 0xfff2f4f7 && at(2, 2) == 0xfff2f4f7);

    // Transparent stays transparent, images stay opaque up to the edge.
    click(g.bgSwatches[3]);
    click(g.exportBtn);
    assert(at(220, 200) >> 24 == 0 && at(2, 2) >> 24 == 0);
    assert(at(110, 200) == 0xffc81e1e && at(10, 200) == 0xffc81e1e && at(209, 200) == 0xffc81e1e);

    choose(1);
    click(g.exportBtn);
    assert(size().cx == 220 && size().cy == 10 + 400 + 20 + 200 + 10);

    // Masonry puts the third image under the shorter second one. A grid starts a new row.
    add(200, 100, RGB(40, 60, 200));
    choose(3);
    click(g.exportBtn);
    assert(size().cx == 440 && size().cy == 420 && (at(330, 280) & 0xffffff) == 0x283cc8);
    choose(2);
    click(g.exportBtn);
    assert(size().cx == 440 && size().cy == 840 && (at(110, 630) & 0xffffff) == 0x283cc8);

    // Images that would exceed the export limit together are scaled down, not refused.
    add(9000, 900, RGB(90, 90, 90));
    choose(0);
    click(g.exportBtn);
    assert(size().cx <= 16384 && 1LL * size().cx * size().cy <= 32000000);

    if (argc > 1) { // Screenshots for a look at the window: test-collage.exe PREFIX
        CLSID png;
        CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
        g.items.pop_back();
        add(320, 180, RGB(240, 170, 40));
        add(180, 260, RGB(130, 80, 200));
        for (int mode = 0; mode < 4; ++mode) {
            choose(mode);
            RECT r{};
            GetClientRect(g.win, &r);
            HDC dc = GetDC(nullptr), mem = CreateCompatibleDC(dc);
            HBITMAP shot = CreateCompatibleBitmap(dc, r.right, r.bottom);
            HGDIOBJ old = SelectObject(mem, shot);
            paint(g.win, mem);
            SelectObject(mem, old);
            wchar_t path[260];
            _snwprintf(path, 260, L"%hs-%d.png", argv[1], mode);
            assert(Gdiplus::Bitmap(shot, nullptr).Save(path, &png, nullptr) == Gdiplus::Ok);
            DeleteObject(shot);
            DeleteDC(mem);
            ReleaseDC(nullptr, dc);
        }
    }
    DestroyWindow(g.win);
    std::puts("PASS collage row, column, grid, masonry, transparency and export limit");
    std::fflush(stdout);
    ExitProcess(0);
}
