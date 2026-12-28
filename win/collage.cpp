#define NOMINMAX
#include "ui_theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

bool saveImage(HWND, HBITMAP, bool ask);

namespace {
namespace ui = bloodsnap::ui;
namespace clr = bloodsnap::ui::colors;

struct Picture {
    HBITMAP image = nullptr;
    int w = 0;
    int h = 0;
    std::wstring name;
    ~Picture() {
        if (image) DeleteObject(image);
    }
};

constexpr int kMaxItems = 16;
constexpr long long kMaxPixels = 32000000LL;
constexpr int kMaxDim = 16384;

enum class BgMode { LightGray = 0, White = 1, Charcoal = 2, Transparent = 3 };

struct CollageState {
    HWND win = nullptr;
    std::vector<std::unique_ptr<Picture>> items;
    int selected = 0;
    int layoutMode = 0; // 0: 横向, 1: 纵向, 2: 2×2 网格, 3: 自适应
    int gapPx = 12;     // 0..64
    int padPx = 16;     // 0..64
    BgMode bgMode = BgMode::LightGray;
    int listScroll = 0;
    int autoSeq = 0;

    // Interactive hit-test & hover state
    int hoverSeg = -1;
    int hoverBg = -1;
    int hoverRow = -1;
    int hoverRowBtn = 0; // 1=up, 2=down, 3=del
    int hoverBtn = 0;    // 1=import, 2=clear, 3=export, 4=emptyImport, 5=gapMinus, 6=gapPlus, 7=padMinus, 8=padPlus
    int pressedBtn = 0;
    int dragSlider = 0;  // 1=gap, 2=pad
    bool trackingMouse = false;
    bool dragHover = false;

    // Cached layout rects (in client pixels)
    RECT leftCard{};
    RECT rightHeader{};
    RECT previewCard{};
    RECT segRect{};
    RECT gapTrack{};
    RECT gapMinus{};
    RECT gapPlus{};
    RECT padTrack{};
    RECT padMinus{};
    RECT padPlus{};
    RECT bgSwatches[4]{};
    RECT importBtn{};
    RECT clearBtn{};
    RECT listViewport{};
    RECT exportBtn{};
    RECT emptyActionRect{};
    RECT emptyCardRect{};
};

CollageState g;

long long totalPixels() {
    long long sum = 0;
    for (const auto& item : g.items) sum += 1LL * item->w * item->h;
    return sum;
}

bool acceptImage(int w, int h) {
    return static_cast<int>(g.items.size()) < kMaxItems &&
           w > 0 && h > 0 && w <= kMaxDim && h <= kMaxDim &&
           totalPixels() + 1LL * w * h <= kMaxPixels;
}

std::wstring fileBaseName(const wchar_t* path) {
    if (!path || !*path) return L"图片";
    std::wstring s(path);
    size_t pos = s.find_last_of(L"\\/");
    return pos == std::wstring::npos ? s : s.substr(pos + 1);
}

struct CollageLayout {
    int w = 0;
    int h = 0;
    std::vector<RECT> cells;

    CollageLayout() {
        const int n = static_cast<int>(g.items.size());
        if (n <= 0) return;

        int cols = 1;
        if (g.layoutMode == 0) cols = n;
        else if (g.layoutMode == 1) cols = 1;
        else if (g.layoutMode == 2) cols = (std::min)(2, n);
        else cols = (std::max)(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n)))));

        const int rows = (n + cols - 1) / cols;
        const int gap = (std::max)(0, g.gapPx);
        const int pad = (std::max)(0, g.padPx);

        if (g.layoutMode == 0) {
            // Horizontal single row, vertically centered
            int maxH = 0;
            int curX = pad;
            for (int i = 0; i < n; ++i) maxH = (std::max)(maxH, g.items[i]->h);
            for (int i = 0; i < n; ++i) {
                int y = pad + (maxH - g.items[i]->h) / 2;
                cells.push_back(RECT{curX, y, curX + g.items[i]->w, y + g.items[i]->h});
                curX += g.items[i]->w + (i + 1 < n ? gap : 0);
            }
            w = curX + pad;
            h = maxH + pad * 2;
        } else if (g.layoutMode == 1) {
            // Vertical single column, horizontally centered
            int maxW = 0;
            int curY = pad;
            for (int i = 0; i < n; ++i) maxW = (std::max)(maxW, g.items[i]->w);
            for (int i = 0; i < n; ++i) {
                int x = pad + (maxW - g.items[i]->w) / 2;
                cells.push_back(RECT{x, curY, x + g.items[i]->w, curY + g.items[i]->h});
                curY += g.items[i]->h + (i + 1 < n ? gap : 0);
            }
            w = maxW + pad * 2;
            h = curY + pad;
        } else {
            // Grid / Adaptive: align columns and rows cleanly, center image inside each cell
            std::vector<int> colW(cols, 0);
            std::vector<int> rowH(rows, 0);
            for (int i = 0; i < n; ++i) {
                int r = i / cols;
                int c = i % cols;
                colW[c] = (std::max)(colW[c], g.items[i]->w);
                rowH[r] = (std::max)(rowH[r], g.items[i]->h);
            }
            std::vector<int> colX(cols, pad);
            for (int c = 1; c < cols; ++c) colX[c] = colX[c - 1] + colW[c - 1] + gap;
            std::vector<int> rowY(rows, pad);
            for (int r = 1; r < rows; ++r) rowY[r] = rowY[r - 1] + rowH[r - 1] + gap;

            for (int i = 0; i < n; ++i) {
                int r = i / cols;
                int c = i % cols;
                int x = colX[c] + (colW[c] - g.items[i]->w) / 2;
                int y = rowY[r] + (rowH[r] - g.items[i]->h) / 2;
                cells.push_back(RECT{x, y, x + g.items[i]->w, y + g.items[i]->h});
            }
            w = colX.back() + colW.back() + pad;
            h = rowY.back() + rowH.back() + pad;
        }
    }

    bool validForExport() const {
        return w > 0 && h > 0 && w <= kMaxDim && h <= kMaxDim && 1LL * w * h <= kMaxPixels;
    }

    void drawGdip(Gdiplus::Graphics& gr, float ox, float oy, float scale, bool forExport) const {
        if (w <= 0 || h <= 0) return;
        Gdiplus::RectF canvasRect(ox, oy, w * scale, h * scale);

        // Background fill
        if (g.bgMode != BgMode::Transparent || forExport) {
            Gdiplus::Color fill(255, 242, 244, 247);
            if (g.bgMode == BgMode::White || (g.bgMode == BgMode::Transparent && forExport)) {
                fill = Gdiplus::Color(255, 255, 255, 255);
            } else if (g.bgMode == BgMode::Charcoal) {
                fill = Gdiplus::Color(255, 27, 31, 42);
            }
            Gdiplus::SolidBrush br(fill);
            gr.FillRectangle(&br, canvasRect);
        }

        const bool roundCells = g.gapPx > 0;
        for (size_t i = 0; i < g.items.size() && i < cells.size(); ++i) {
            const auto& p = g.items[i];
            const RECT& c = cells[i];
            Gdiplus::RectF dest(
                ox + c.left * scale,
                oy + c.top * scale,
                (std::max)(1.0f, (c.right - c.left) * scale),
                (std::max)(1.0f, (c.bottom - c.top) * scale));

            Gdiplus::Bitmap bmp(p->image, nullptr);
            if (bmp.GetLastStatus() != Gdiplus::Ok) continue;

            Gdiplus::GraphicsState saved = gr.Save();
            if (roundCells) {
                float rad = (std::min)(12.0f * scale, (std::min)(dest.Width, dest.Height) * 0.12f);
                if (rad >= 1.5f) {
                    Gdiplus::GraphicsPath clip;
                    ui::roundedRectPath(clip, dest, rad);
                    gr.SetClip(&clip, Gdiplus::CombineModeIntersect);
                }
            }
            gr.DrawImage(&bmp, dest);
            gr.Restore(saved);
        }
    }
};

int rowHeightPx(UINT dpi) { return ui::px(54, dpi); }
int rowGapPx(UINT dpi) { return ui::px(6, dpi); }

void clampScroll(UINT dpi) {
    const int n = static_cast<int>(g.items.size());
    const int step = rowHeightPx(dpi) + rowGapPx(dpi);
    const int contentH = n > 0 ? n * step - rowGapPx(dpi) : 0;
    const int viewH = (std::max)(0, static_cast<int>(g.listViewport.bottom - g.listViewport.top));
    const int maxScroll = (std::max)(0, contentH - viewH);
    g.listScroll = std::clamp(g.listScroll, 0, maxScroll);
}

void computeMetrics(HWND w) {
    RECT rc{};
    GetClientRect(w, &rc);
    const UINT dpi = ui::windowDpi(w);
    const int dx = rc.right - ui::px(bsui::collageWidth, dpi);
    const int dy = rc.bottom - ui::px(bsui::collageHeight, dpi);
    g.leftCard = ui::slotRect(bsui::collageSlots[0], dpi, 0, dy);
    const auto right = ui::slotRect(bsui::collageSlots[1], dpi, dx, dy);
    const int margin = right.top, rightX = right.left, rightR = right.right;
    const int pad = ui::px(14, dpi);
    g.rightHeader = RECT{rightX, margin, rightR, margin + ui::px(32, dpi)};
    g.previewCard = RECT{rightX, g.rightHeader.bottom + ui::px(8, dpi), rightR, g.leftCard.bottom};

    const int ix = g.leftCard.left + pad;
    const int ir = g.leftCard.right - pad;
    int y = g.leftCard.top + ui::px(14, dpi);

    // Section 1: Layout header (22px) + segmented (32px)
    y += ui::px(28, dpi);
    g.segRect = RECT{ix, y, ir, y + ui::px(32, dpi)};
    y = g.segRect.bottom + ui::px(16, dpi);

    // Section 2: Canvas params (divider + header + gap slider + pad slider + bg swatches)
    y += ui::px(30, dpi); // divider + section header

    // Gap slider row: label row (20px) + slider row (22px)
    y += ui::px(20, dpi);
    const int stepBtn = ui::px(22, dpi);
    g.gapMinus = RECT{ix, y, ix + stepBtn, y + stepBtn};
    g.gapPlus = RECT{ir - stepBtn, y, ir, y + stepBtn};
    g.gapTrack = RECT{g.gapMinus.right + ui::px(8, dpi), y, g.gapPlus.left - ui::px(8, dpi), y + stepBtn};
    y += stepBtn + ui::px(10, dpi);

    // Padding slider row
    y += ui::px(20, dpi);
    g.padMinus = RECT{ix, y, ix + stepBtn, y + stepBtn};
    g.padPlus = RECT{ir - stepBtn, y, ir, y + stepBtn};
    g.padTrack = RECT{g.padMinus.right + ui::px(8, dpi), y, g.padPlus.left - ui::px(8, dpi), y + stepBtn};
    y += stepBtn + ui::px(12, dpi);

    // Background swatches row (right aligned on single row of height 24)
    const int swSz = ui::px(22, dpi);
    const int swGap = ui::px(8, dpi);
    int sx = ir - (swSz * 4 + swGap * 3);
    for (int i = 0; i < 4; ++i) {
        g.bgSwatches[i] = RECT{sx + i * (swSz + swGap), y, sx + i * (swSz + swGap) + swSz, y + swSz};
    }
    y += swSz + ui::px(14, dpi);

    // Section 3: Images header + Import & Clear buttons
    y += ui::px(10, dpi); // divider gap
    const int hdrH = ui::px(28, dpi);
    const int impW = ui::px(90, dpi);
    const int clrW = ui::px(54, dpi);
    g.importBtn = RECT{ir - impW, y, ir, y + hdrH};
    g.clearBtn = RECT{g.importBtn.left - ui::px(6, dpi) - clrW, y, g.importBtn.left - ui::px(6, dpi), y + hdrH};
    y += hdrH + ui::px(8, dpi);

    // Bottom export button pinned inside left card
    const int expH = ui::px(38, dpi);
    g.exportBtn = RECT{ix, g.leftCard.bottom - pad - expH, ir, g.leftCard.bottom - pad};

    // List viewport sits between header and export button
    g.listViewport = RECT{ix, y, ir, (std::max)(y + ui::px(40, dpi), static_cast<int>(g.exportBtn.top) - ui::px(12, dpi))};

    // Empty drop card inside preview
    const int ecW = (std::min)(ui::px(310, dpi), (std::max)(ui::px(200, dpi), static_cast<int>(g.previewCard.right - g.previewCard.left) - ui::px(48, dpi)));
    const int ecH = ui::px(188, dpi);
    const int pcx = (g.previewCard.left + g.previewCard.right) / 2;
    const int pcy = (g.previewCard.top + g.previewCard.bottom) / 2;
    g.emptyCardRect = RECT{pcx - ecW / 2, pcy - ecH / 2, pcx + ecW / 2, pcy + ecH / 2};
    const int eaW = ui::px(116, dpi);
    const int eaH = ui::px(32, dpi);
    g.emptyActionRect = RECT{pcx - eaW / 2, g.emptyCardRect.bottom - ui::px(48, dpi), pcx + eaW / 2, g.emptyCardRect.bottom - ui::px(48, dpi) + eaH};

    clampScroll(dpi);
}

void updateUI() {
    if (!g.win) return;
    if (g.items.empty()) g.selected = 0;
    else g.selected = std::clamp(g.selected, 0, static_cast<int>(g.items.size()) - 1);
    clampScroll(ui::windowDpi(g.win));
    InvalidateRect(g.win, nullptr, FALSE);
}

void importFile(const wchar_t* path) {
    Gdiplus::Bitmap bitmap(path);
    int w = static_cast<int>(bitmap.GetWidth());
    int h = static_cast<int>(bitmap.GetHeight());
    HBITMAP image = nullptr;
    if (bitmap.GetLastStatus() != Gdiplus::Ok || !acceptImage(w, h) ||
        bitmap.GetHBITMAP(Gdiplus::Color::White, &image) != Gdiplus::Ok) {
        MessageBoxW(g.win, L"图片无效或超过 16 张、3200 万像素的限制。", L"BloodSnap", MB_ICONWARNING);
        return;
    }
    g.items.emplace_back(new Picture{image, w, h, fileBaseName(path)});
    g.selected = static_cast<int>(g.items.size()) - 1;
}

void promptImport(HWND w) {
    wchar_t paths[8192]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = w;
    dialog.lpstrFilter = L"图片\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0";
    dialog.lpstrFile = paths;
    dialog.nMaxFile = 8192;
    dialog.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) {
        auto file = paths + wcslen(paths) + 1;
        if (!*file) {
            importFile(paths);
        } else {
            while (*file && static_cast<int>(g.items.size()) < kMaxItems) {
                importFile((std::wstring(paths) + L"\\" + file).c_str());
                file += wcslen(file) + 1;
            }
        }
        updateUI();
    }
}

bool exportImage() {
    CollageLayout layout;
    if (!layout.validForExport()) return false;
    HDC dc = GetDC(g.win);
    HDC target = CreateCompatibleDC(dc);
    HBITMAP output = CreateCompatibleBitmap(dc, layout.w, layout.h);
    ReleaseDC(g.win, dc);
    if (!target || !output) {
        if (target) DeleteDC(target);
        if (output) DeleteObject(output);
        return false;
    }
    HGDIOBJ old = SelectObject(target, output);
    bool ok = false;
    if (old) {
        {
            Gdiplus::Graphics gr(target);
            ui::initGraphics(gr);
            layout.drawGdip(gr, 0.0f, 0.0f, 1.0f, true);
        }
        ok = true;
        SelectObject(target, old);
    }
    DeleteDC(target);
    ok = ok && saveImage(g.win, output, true);
    DeleteObject(output);
    return ok;
}

void getRowRects(int index, UINT dpi, RECT& rowRect, RECT& upBtn, RECT& downBtn, RECT& delBtn) {
    const int rh = rowHeightPx(dpi);
    const int rg = rowGapPx(dpi);
    const int y = g.listViewport.top + index * (rh + rg) - g.listScroll;
    const int n = static_cast<int>(g.items.size());
    const int contentH = n > 0 ? n * (rh + rg) - rg : 0;
    const int viewH = g.listViewport.bottom - g.listViewport.top;
    const int scrollReserve = (contentH > viewH) ? ui::px(8, dpi) : 0;
    rowRect = RECT{g.listViewport.left, y, g.listViewport.right - scrollReserve, y + rh};

    const int bSz = ui::px(24, dpi);
    const int bGap = ui::px(3, dpi);
    const int by = rowRect.top + (rh - bSz) / 2;
    const int bx = rowRect.right - ui::px(6, dpi);
    delBtn = RECT{bx - bSz, by, bx, by + bSz};
    downBtn = RECT{delBtn.left - bGap - bSz, by, delBtn.left - bGap, by + bSz};
    upBtn = RECT{downBtn.left - bGap - bSz, by, downBtn.left - bGap, by + bSz};
}

void drawSlider(Gdiplus::Graphics& gr, const RECT& track, const RECT& minusRc, const RECT& plusRc,
                UINT dpi, int value, int maxVal, bool minusHover, bool plusHover, bool dragging) {
    auto drawStepBtn = [&](const RECT& rc, bool hovered, bool isPlus) {
        Gdiplus::RectF rf = ui::toRectF(rc);
        ui::fillRoundedRect(gr, rf, ui::pxf(6.0f, dpi),
            ui::gpColor(hovered ? clr::ControlHover : clr::ControlBg));
        Gdiplus::Pen p(ui::gpColor(hovered ? clr::TextPrimary : clr::TextSecondary), ui::pxf(1.5f, dpi));
        p.SetStartCap(Gdiplus::LineCapRound);
        p.SetEndCap(Gdiplus::LineCapRound);
        float cx = rf.X + rf.Width * 0.5f;
        float cy = rf.Y + rf.Height * 0.5f;
        float arm = ui::pxf(3.8f, dpi);
        gr.DrawLine(&p, cx - arm, cy, cx + arm, cy);
        if (isPlus) gr.DrawLine(&p, cx, cy - arm, cx, cy + arm);
    };
    drawStepBtn(minusRc, minusHover, false);
    drawStepBtn(plusRc, plusHover, true);

    const float t = maxVal > 0 ? std::clamp(static_cast<float>(value) / static_cast<float>(maxVal), 0.0f, 1.0f) : 0.0f;
    const float th = ui::pxf(5.0f, dpi);
    const float thumbR = ui::pxf(7.5f, dpi);
    const float x0 = static_cast<float>(track.left) + thumbR;
    const float x1 = static_cast<float>(track.right) - thumbR;
    const float cy = static_cast<float>(track.top + track.bottom) * 0.5f;
    const float fillW = (std::max)(0.0f, (x1 - x0) * t);

    // Base track
    ui::fillRoundedRect(gr, Gdiplus::RectF(x0, cy - th * 0.5f, (std::max)(1.0f, x1 - x0), th),
                        th * 0.5f, ui::gpColor(clr::ControlHover));
    // Active track
    if (fillW > 0.5f) {
        ui::fillRoundedRect(gr, Gdiplus::RectF(x0, cy - th * 0.5f, fillW, th),
                            th * 0.5f, ui::gpColor(clr::Accent));
    }
    // Thumb
    const float tx = x0 + (x1 - x0) * t;
    Gdiplus::SolidBrush sh(Gdiplus::Color(dragging ? 42 : 24, 15, 23, 42));
    gr.FillEllipse(&sh, tx - thumbR, cy - thumbR + ui::pxf(1.2f, dpi), thumbR * 2.0f, thumbR * 2.0f);
    Gdiplus::SolidBrush tb(ui::gpColor(clr::CardBg));
    gr.FillEllipse(&tb, tx - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f);
    Gdiplus::Pen tp(ui::gpColor(dragging ? clr::Accent : clr::CardBorderStrong), ui::pxf(dragging ? 1.8f : 1.1f, dpi));
    gr.DrawEllipse(&tp, tx - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f);
}

void drawCheckerboard(Gdiplus::Graphics& gr, const Gdiplus::RectF& r, float radius, UINT dpi) {
    Gdiplus::GraphicsState st = gr.Save();
    Gdiplus::GraphicsPath clip;
    ui::roundedRectPath(clip, r, radius);
    gr.SetClip(&clip, Gdiplus::CombineModeIntersect);

    Gdiplus::SolidBrush c1(Gdiplus::Color(255, 245, 247, 250));
    Gdiplus::SolidBrush c2(Gdiplus::Color(255, 234, 238, 245));
    gr.FillRectangle(&c1, r);

    const int tile = (std::max)(8, ui::px(12, dpi));
    const int x0 = static_cast<int>(std::floor(r.X));
    const int y0 = static_cast<int>(std::floor(r.Y));
    const int x1 = static_cast<int>(std::ceil(r.X + r.Width));
    const int y1 = static_cast<int>(std::ceil(r.Y + r.Height));

    for (int ty = y0, row = 0; ty < y1; ty += tile, ++row) {
        for (int tx = x0 + (row % 2) * tile; tx < x1; tx += tile * 2) {
            gr.FillRectangle(&c2, static_cast<float>(tx), static_cast<float>(ty),
                             static_cast<float>(tile), static_cast<float>(tile));
        }
    }
    gr.Restore(st);
}

void drawCenteredPrimaryButton(Gdiplus::Graphics& gr, HDC dc, const RECT& rc, UINT dpi,
                               const wchar_t* label, ui::Icon icon, bool hovered, bool pressed, bool disabled) {
    Gdiplus::RectF rf = ui::toRectF(rc);
    const float rad = rf.Height * 0.5f;
    COLORREF bg = disabled ? ui::blendRgb(clr::Accent, clr::CardBg, 0.58f)
                : pressed  ? clr::AccentPressed
                : hovered  ? clr::AccentHover
                           : clr::Accent;
    if (!disabled) ui::drawSoftShadow(gr, rf, rad, 1.0f, hovered ? 18 : 12);
    ui::fillRoundedRect(gr, rf, rad, ui::gpColor(bg));

    const int textW = ui::measureTextWidth(dc, label, dpi, 13, FW_SEMIBOLD);
    const int iconSz = ui::px(15, dpi);
    const int gap = ui::px(6, dpi);
    const int totalW = iconSz + gap + textW;
    const int sx = rc.left + ((rc.right - rc.left) - totalW) / 2;
    const int cy = (rc.top + rc.bottom) / 2;

    ui::drawIcon(gr, icon, Gdiplus::RectF(static_cast<float>(sx), static_cast<float>(cy - iconSz / 2),
                                          static_cast<float>(iconSz), static_cast<float>(iconSz)),
                 ui::gpColor(clr::TextOnAccent));
    RECT tr{sx + iconSz + gap, rc.top, rc.right - ui::px(8, dpi), rc.bottom};
    ui::drawText(dc, tr, label, dpi, 13, FW_SEMIBOLD, clr::TextOnAccent);
}

void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC paintDc = BeginPaint(w, &ps);
    RECT rc{};
    GetClientRect(w, &rc);
    const UINT dpi = ui::windowDpi(w);
    computeMetrics(w);

    ui::DoubleBuffer buf(paintDc, rc);
    HDC dc = buf.dc();

    Gdiplus::Graphics gr(dc);
    ui::initGraphics(gr);

    // Seamless light wash canvas
    ui::fillCanvasWash(gr, buf.boundsF(), clr::CanvasTop, clr::CanvasBg);

    // === Left Control Sidebar Card ===
    const float cardRad = ui::pxf(14.0f, dpi);
    ui::drawCard(gr, ui::toRectF(g.leftCard), cardRad, clr::CardBg, clr::CardBorder, true, 1.0f);

    const int pad = ui::px(14, dpi);
    const int ix = g.leftCard.left + pad;
    const int ir = g.leftCard.right - pad;

    // 1. Layout Mode section header
    RECT sec1{ix, g.leftCard.top + ui::px(14, dpi), ir - ui::px(60, dpi), g.leftCard.top + ui::px(36, dpi)};
    ui::drawSectionHeaderCrisp(dc, sec1, dpi, clr::BlueIcon, L"布局模式");

    // Count pill on top right of sidebar
    {
        std::wstring cnt = std::to_wstring(g.items.size()) + L" / 16";
        RECT pill{ir - ui::px(54, dpi), sec1.top + ui::px(1, dpi), ir, sec1.bottom - ui::px(1, dpi)};
        ui::fillRoundedRect(gr, ui::toRectF(pill), ui::pxf(10.0f, dpi),
                            ui::gpColor(g.items.empty() ? clr::ControlBg : clr::AccentSoft));
        ui::drawText(dc, pill, cnt.c_str(), dpi, 11, FW_SEMIBOLD,
                     g.items.empty() ? clr::TextSecondary : clr::Accent,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    // 4-way segmented control
    static const wchar_t* const kLayouts[4] = {L"横向", L"纵向", L"2×2 网格", L"自适应"};
    ui::drawSegmented(gr, ui::toRectF(g.segRect), dpi, kLayouts, 4, g.layoutMode, g.hoverSeg);

    // Hairline divider 1
    {
        const float dy = static_cast<float>(g.segRect.bottom + ui::px(12, dpi));
        Gdiplus::Pen div(ui::gpColor(clr::Divider), 1.0f);
        gr.DrawLine(&div, static_cast<float>(ix), dy, static_cast<float>(ir), dy);
    }

    // 2. Spacing & Padding section
    RECT sec2{ix, g.segRect.bottom + ui::px(20, dpi), ir, g.segRect.bottom + ui::px(42, dpi)};
    ui::drawSectionHeaderCrisp(dc, sec2, dpi, clr::TealIcon, L"画布参数");

    // Gap label & value
    {
        RECT lbl{ix, g.gapTrack.top - ui::px(20, dpi), ir - ui::px(56, dpi), g.gapTrack.top - ui::px(2, dpi)};
        ui::drawText(dc, lbl, L"图片间距", dpi, 12, FW_MEDIUM, clr::TextSecondary);
        std::wstring val = std::to_wstring(g.gapPx) + L" px";
        RECT vrc{ir - ui::px(54, dpi), lbl.top, ir, lbl.bottom};
        ui::drawText(dc, vrc, val.c_str(), dpi, 12, FW_SEMIBOLD, clr::TextPrimary, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        drawSlider(gr, g.gapTrack, g.gapMinus, g.gapPlus, dpi, g.gapPx, 64,
                   g.hoverBtn == 5, g.hoverBtn == 6, g.dragSlider == 1);
    }

    // Padding label & value
    {
        RECT lbl{ix, g.padTrack.top - ui::px(20, dpi), ir - ui::px(56, dpi), g.padTrack.top - ui::px(2, dpi)};
        ui::drawText(dc, lbl, L"画布内边距", dpi, 12, FW_MEDIUM, clr::TextSecondary);
        std::wstring val = std::to_wstring(g.padPx) + L" px";
        RECT vrc{ir - ui::px(54, dpi), lbl.top, ir, lbl.bottom};
        ui::drawText(dc, vrc, val.c_str(), dpi, 12, FW_SEMIBOLD, clr::TextPrimary, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        drawSlider(gr, g.padTrack, g.padMinus, g.padPlus, dpi, g.padPx, 64,
                   g.hoverBtn == 7, g.hoverBtn == 8, g.dragSlider == 2);
    }

    // Background swatches
    {
        RECT bgLbl{ix, g.bgSwatches[0].top, g.bgSwatches[0].left - ui::px(8, dpi), g.bgSwatches[0].bottom};
        ui::drawText(dc, bgLbl, L"画布背景", dpi, 12, FW_MEDIUM, clr::TextSecondary);
        const COLORREF swColors[3] = {RGB(0xF2, 0xF4, 0xF7), RGB(0xFF, 0xFF, 0xFF), RGB(0x1B, 0x1F, 0x2A)};
        for (int i = 0; i < 4; ++i) {
            Gdiplus::RectF sf = ui::toRectF(g.bgSwatches[i]);
            float r = sf.Width * 0.5f;
            if (i < 3) {
                ui::fillRoundedRect(gr, sf, r, ui::gpColor(swColors[i]));
            } else {
                drawCheckerboard(gr, sf, r, dpi);
            }
            const bool active = static_cast<int>(g.bgMode) == i;
            if (active) {
                Gdiplus::RectF ring = sf;
                ring.Inflate(ui::pxf(2.0f, dpi), ui::pxf(2.0f, dpi));
                ui::strokeRoundedRect(gr, ring, ring.Width * 0.5f, ui::gpColor(clr::Accent), ui::pxf(2.0f, dpi));
            } else {
                ui::strokeRoundedRect(gr, sf, r,
                    ui::gpColor(g.hoverBg == i ? clr::CardBorderHover : clr::CardBorderStrong), 1.0f);
            }
        }
    }

    // Hairline divider 2
    {
        const float dy = static_cast<float>(g.bgSwatches[0].bottom + ui::px(12, dpi));
        Gdiplus::Pen div(ui::gpColor(clr::Divider), 1.0f);
        gr.DrawLine(&div, static_cast<float>(ix), dy, static_cast<float>(ir), dy);
    }

    // 3. Image Order List header + Import / Clear buttons
    {
        RECT sec3{ix, g.importBtn.top, g.clearBtn.left - ui::px(6, dpi), g.importBtn.bottom};
        ui::drawSectionHeaderCrisp(dc, sec3, dpi, clr::OrangeIcon, L"图片顺序");

        if (!g.items.empty()) {
            ui::ButtonState cst{};
            cst.hovered = (g.hoverBtn == 2);
            cst.pressed = (g.pressedBtn == 2);
            ui::drawButton(gr, ui::toRectF(g.clearBtn), dpi, L"清空", ui::ButtonStyle::Ghost, cst,
                           ui::Icon::None, ui::pxf(7.0f, dpi));
        }

        ui::ButtonState ist{};
        ist.hovered = (g.hoverBtn == 1);
        ist.pressed = (g.pressedBtn == 1);
        ist.disabled = static_cast<int>(g.items.size()) >= kMaxItems;
        ui::drawButton(gr, ui::toRectF(g.importBtn), dpi, L"导入", ui::ButtonStyle::Secondary, ist,
                       ui::Icon::Plus, ui::pxf(7.0f, dpi));
    }

    // Scrollable image order list
    {
        Gdiplus::GraphicsState clipSt = gr.Save();
        gr.SetClip(ui::toRectF(g.listViewport));
        HRGN rgn = CreateRectRgnIndirect(&g.listViewport);
        SelectClipRgn(dc, rgn);

        if (g.items.empty()) {
            Gdiplus::RectF er = ui::toRectF(g.listViewport);
            ui::fillRoundedRect(gr, er, ui::pxf(10.0f, dpi), ui::gpColor(clr::CanvasWell));
            RECT t1 = g.listViewport;
            t1.top = (g.listViewport.top + g.listViewport.bottom) / 2 - ui::px(18, dpi);
            t1.bottom = t1.top + ui::px(20, dpi);
            ui::drawText(dc, t1, L"暂无图片", dpi, 13, FW_SEMIBOLD, clr::TextSecondary,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT t2{g.listViewport.left + ui::px(8, dpi), t1.bottom + ui::px(2, dpi),
                    g.listViewport.right - ui::px(8, dpi), t1.bottom + ui::px(22, dpi)};
            ui::drawText(dc, t2, L"可从右侧拖入或点击上方导入", dpi, 11, FW_NORMAL, clr::TextMuted,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int n = static_cast<int>(g.items.size());
            for (int i = 0; i < n; ++i) {
                RECT rowRc{}, upRc{}, dnRc{}, delRc{};
                getRowRects(i, dpi, rowRc, upRc, dnRc, delRc);
                if (rowRc.bottom < g.listViewport.top || rowRc.top > g.listViewport.bottom) continue;

                const bool isSel = (i == g.selected);
                const bool isHov = (i == g.hoverRow);
                Gdiplus::RectF rf = ui::toRectF(rowRc);
                const float rRad = ui::pxf(9.0f, dpi);

                COLORREF bg = isSel ? clr::BlueTint : (isHov ? clr::CardHover : clr::CanvasWell);
                COLORREF bd = isSel ? clr::Accent : (isHov ? clr::CardBorderHover : clr::CardBorder);
                ui::fillRoundedRect(gr, rf, rRad, ui::gpColor(bg));
                ui::strokeRoundedRect(gr, rf, rRad, ui::gpColor(bd), isSel ? 1.4f : 1.0f);

                // Thumbnail box
                const int thW = ui::px(42, dpi);
                const int thH = ui::px(34, dpi);
                const int thX = rowRc.left + ui::px(10, dpi);
                const int thY = rowRc.top + ((rowRc.bottom - rowRc.top) - thH) / 2;
                Gdiplus::RectF thRect(static_cast<float>(thX), static_cast<float>(thY),
                                      static_cast<float>(thW), static_cast<float>(thH));
                ui::fillRoundedRect(gr, thRect, ui::pxf(5.0f, dpi), ui::gpColor(clr::CardBg));
                {
                    Gdiplus::Bitmap bmp(g.items[i]->image, nullptr);
                    if (bmp.GetLastStatus() == Gdiplus::Ok) {
                        float sc = (std::min)(thRect.Width / static_cast<float>(g.items[i]->w),
                                              thRect.Height / static_cast<float>(g.items[i]->h));
                        float dw = (std::max)(1.0f, g.items[i]->w * sc);
                        float dh = (std::max)(1.0f, g.items[i]->h * sc);
                        Gdiplus::RectF dr(thRect.X + (thRect.Width - dw) * 0.5f,
                                          thRect.Y + (thRect.Height - dh) * 0.5f, dw, dh);
                        Gdiplus::GraphicsState ts = gr.Save();
                        Gdiplus::GraphicsPath tp;
                        ui::roundedRectPath(tp, thRect, ui::pxf(5.0f, dpi));
                        gr.SetClip(&tp, Gdiplus::CombineModeIntersect);
                        gr.DrawImage(&bmp, dr);
                        gr.Restore(ts);
                    }
                }
                ui::strokeRoundedRect(gr, thRect, ui::pxf(5.0f, dpi), ui::gpColor(clr::CardBorder), 0.8f);

                // Index badge
                {
                    std::wstring idxStr = std::to_wstring(i + 1);
                    const int bW = ui::px(16, dpi);
                    Gdiplus::RectF br(thRect.X - ui::pxf(2.0f, dpi), thRect.Y - ui::pxf(2.0f, dpi),
                                      static_cast<float>(bW), static_cast<float>(bW));
                    ui::fillRoundedRect(gr, br, br.Width * 0.5f,
                                        ui::gpColor(isSel ? clr::Accent : clr::TextSecondary));
                    ui::drawTextGdip(gr, br, idxStr.c_str(), dpi, 10.0f, true,
                                     ui::gpColor(clr::TextOnAccent),
                                     Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                }

                // Name & Dimensions
                const int textX = thX + thW + ui::px(10, dpi);
                const int textR = upRc.left - ui::px(6, dpi);
                RECT titleRc{textX, rowRc.top + ui::px(8, dpi), textR, rowRc.top + ui::px(27, dpi)};
                ui::drawText(dc, titleRc, g.items[i]->name.c_str(), dpi, 12, FW_SEMIBOLD, clr::TextPrimary);

                std::wstring dim = std::to_wstring(g.items[i]->w) + L" × " + std::to_wstring(g.items[i]->h) + L" px";
                RECT subRc{textX, rowRc.top + ui::px(28, dpi), textR, rowRc.bottom - ui::px(6, dpi)};
                ui::drawText(dc, subRc, dim.c_str(), dpi, 11, FW_NORMAL, clr::TextSecondary);

                // Row mini icon buttons (Up, Down, Delete)
                auto drawMiniIcon = [&](const RECT& brc, ui::Icon ico, bool enabled, bool hov, bool danger) {
                    Gdiplus::RectF bf = ui::toRectF(brc);
                    if (enabled && hov) {
                        ui::fillRoundedRect(gr, bf, ui::pxf(6.0f, dpi),
                                            ui::gpColor(danger ? clr::DangerSoft : clr::ControlHover));
                    }
                    COLORREF ic = !enabled ? clr::CardBorderStrong
                                : (danger && hov) ? clr::Danger
                                : hov ? clr::TextPrimary : clr::TextBrand;
                    const float isz = ui::pxf(13.0f, dpi);
                    Gdiplus::RectF ir2(bf.X + (bf.Width - isz) * 0.5f, bf.Y + (bf.Height - isz) * 0.5f, isz, isz);
                    ui::drawIcon(gr, ico, ir2, ui::gpColor(ic));
                };
                drawMiniIcon(upRc, ui::Icon::ChevronUp, i > 0, isHov && g.hoverRowBtn == 1, false);
                drawMiniIcon(dnRc, ui::Icon::ChevronDown, i + 1 < n, isHov && g.hoverRowBtn == 2, false);
                drawMiniIcon(delRc, ui::Icon::Close, true, isHov && g.hoverRowBtn == 3, true);
            }

            // Slim overlay scrollbar
            const int step = rowHeightPx(dpi) + rowGapPx(dpi);
            const int contentH = n * step - rowGapPx(dpi);
            const int viewH = g.listViewport.bottom - g.listViewport.top;
            if (contentH > viewH && viewH > 0) {
                float ratio = static_cast<float>(viewH) / static_cast<float>(contentH);
                float thumbH = (std::max)(ui::pxf(24.0f, dpi), viewH * ratio);
                float maxScroll = static_cast<float>(contentH - viewH);
                float ty = g.listViewport.top + (viewH - thumbH) * (g.listScroll / maxScroll);
                float bw = ui::pxf(4.0f, dpi);
                Gdiplus::RectF bar(g.listViewport.right - bw - ui::pxf(1.0f, dpi), ty, bw, thumbH);
                ui::fillRoundedRect(gr, bar, bw * 0.5f, Gdiplus::Color(110, 100, 116, 139));
            }
        }

        SelectClipRgn(dc, nullptr);
        DeleteObject(rgn);
        gr.Restore(clipSt);
    }

    // Export PNG primary CTA at bottom of left sidebar
    drawCenteredPrimaryButton(gr, dc, g.exportBtn, dpi, L"导出 PNG", ui::Icon::Save,
                              g.hoverBtn == 3, g.pressedBtn == 3, g.items.empty());

    // === Right Live Preview Area ===
    {
        RECT hdrLeft = g.rightHeader;
        hdrLeft.right -= ui::px(180, dpi);
        ui::drawSectionHeaderCrisp(dc, hdrLeft, dpi, clr::PurpleIcon, L"实时预览");

        std::wstring info;
        if (g.items.empty()) {
            info = L"支持 PNG · JPEG · BMP";
        } else {
            CollageLayout layout;
            info = std::to_wstring(layout.w) + L" × " + std::to_wstring(layout.h) + L" px · " +
                   std::to_wstring(g.items.size()) + L" 张";
        }
        int tw = ui::measureTextWidth(dc, info.c_str(), dpi, 12, FW_MEDIUM);
        RECT badge{g.rightHeader.right - tw - ui::px(22, dpi), g.rightHeader.top + ui::px(3, dpi),
                   g.rightHeader.right, g.rightHeader.bottom - ui::px(3, dpi)};
        ui::fillRoundedRect(gr, ui::toRectF(badge), ui::pxf(12.0f, dpi), ui::gpColor(clr::CardBg));
        ui::strokeRoundedRect(gr, ui::toRectF(badge), ui::pxf(12.0f, dpi), ui::gpColor(clr::CardBorder), 1.0f);
        ui::drawText(dc, badge, info.c_str(), dpi, 12, FW_MEDIUM, clr::TextSecondary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    // Preview card with soft checkerboard
    Gdiplus::RectF pvRect = ui::toRectF(g.previewCard);
    ui::drawSoftShadow(gr, pvRect, cardRad, 1.0f, 12);
    drawCheckerboard(gr, pvRect, cardRad, dpi);
    ui::strokeRoundedRect(gr, pvRect, cardRad,
                          ui::gpColor(g.dragHover ? clr::Accent : clr::CardBorder),
                          g.dragHover ? 2.0f : 1.0f);

    if (g.items.empty()) {
        Gdiplus::RectF ec = ui::toRectF(g.emptyCardRect);
        ui::drawSoftShadow(gr, ec, ui::pxf(14.0f, dpi), 1.0f, 10);
        ui::fillRoundedRect(gr, ec, ui::pxf(14.0f, dpi), ui::gpColor(clr::CardBg, 244));
        {
            Gdiplus::GraphicsPath dp;
            Gdiplus::RectF din = ec;
            din.Inflate(-1.0f, -1.0f);
            ui::roundedRectPath(dp, din, ui::pxf(13.0f, dpi));
            Gdiplus::Pen dashPen(ui::gpColor(g.hoverBtn == 4 ? clr::Accent : clr::CardBorderStrong), 1.25f);
            dashPen.SetDashStyle(Gdiplus::DashStyleDash);
            gr.DrawPath(&dashPen, &dp);
        }

        const int badgeSz = ui::px(48, dpi);
        Gdiplus::RectF iconBadge(
            ec.X + (ec.Width - badgeSz) * 0.5f,
            ec.Y + ui::pxf(22.0f, dpi),
            static_cast<float>(badgeSz), static_cast<float>(badgeSz));
        ui::drawIconBadge(gr, iconBadge, ui::pxf(12.0f, dpi), clr::BlueBadge, ui::Icon::Collage, clr::BlueIcon, 0.56f);

        RECT et1{g.emptyCardRect.left + ui::px(14, dpi), g.emptyCardRect.top + ui::px(80, dpi),
                 g.emptyCardRect.right - ui::px(14, dpi), g.emptyCardRect.top + ui::px(104, dpi)};
        ui::drawText(dc, et1, L"拖入图片或点击导入", dpi, 15, FW_BOLD, clr::TextPrimary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        RECT et2{g.emptyCardRect.left + ui::px(14, dpi), et1.bottom + ui::px(2, dpi),
                 g.emptyCardRect.right - ui::px(14, dpi), et1.bottom + ui::px(22, dpi)};
        ui::drawText(dc, et2, L"支持 PNG、JPEG、BMP 或从暂存架加入", dpi, 12, FW_NORMAL, clr::TextSecondary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        ui::ButtonState est{};
        est.hovered = (g.hoverBtn == 4);
        est.pressed = (g.pressedBtn == 4);
        ui::drawButton(gr, ui::toRectF(g.emptyActionRect), dpi, L"选择图片…",
                       ui::ButtonStyle::Primary, est, ui::Icon::None, -1.0f);
    } else {
        CollageLayout layout;
        if (layout.w > 0 && layout.h > 0) {
            const float pvPad = ui::pxf(22.0f, dpi);
            const float availW = (std::max)(1.0f, pvRect.Width - pvPad * 2.0f);
            const float availH = (std::max)(1.0f, pvRect.Height - pvPad * 2.0f);
            const float scale = (std::min)(availW / static_cast<float>(layout.w),
                                           availH / static_cast<float>(layout.h));
            const float drawW = layout.w * scale;
            const float drawH = layout.h * scale;
            const float ox = pvRect.X + (pvRect.Width - drawW) * 0.5f;
            const float oy = pvRect.Y + (pvRect.Height - drawH) * 0.5f;

            Gdiplus::GraphicsState pvClip = gr.Save();
            Gdiplus::GraphicsPath pclip;
            ui::roundedRectPath(pclip, pvRect, cardRad);
            gr.SetClip(&pclip, Gdiplus::CombineModeIntersect);

            Gdiplus::RectF sheet(ox, oy, drawW, drawH);
            if (g.bgMode != BgMode::Transparent) {
                ui::drawSoftShadow(gr, sheet, ui::pxf(4.0f, dpi), 2.5f, 22);
            }
            layout.drawGdip(gr, ox, oy, scale, false);
            if (g.bgMode != BgMode::Transparent) {
                ui::strokeRoundedRect(gr, sheet, 0.0f, Gdiplus::Color(32, 15, 23, 42), 1.0f);
            }
            gr.Restore(pvClip);
        }
    }

    buf.present();
    EndPaint(w, &ps);
}

void updateSliderFromX(int sliderId, int mouseX, UINT dpi) {
    const RECT& track = (sliderId == 1) ? g.gapTrack : g.padTrack;
    const float thumbR = ui::pxf(7.5f, dpi);
    const float x0 = static_cast<float>(track.left) + thumbR;
    const float x1 = static_cast<float>(track.right) - thumbR;
    if (x1 <= x0) return;
    float t = std::clamp((static_cast<float>(mouseX) - x0) / (x1 - x0), 0.0f, 1.0f);
    int val = static_cast<int>(std::lround(t * 16.0f)) * 4; // 0..64 in steps of 4px
    if (sliderId == 1) {
        if (g.gapPx != val) { g.gapPx = val; InvalidateRect(g.win, nullptr, FALSE); }
    } else {
        if (g.padPx != val) { g.padPx = val; InvalidateRect(g.win, nullptr, FALSE); }
    }
}

void hitTest(POINT pt, UINT dpi, int& outSeg, int& outBg, int& outBtn, int& outRow, int& outRowBtn) {
    outSeg = ui::hitTestSegmented(g.segRect, 4, pt);
    outBg = -1;
    for (int i = 0; i < 4; ++i) {
        if (PtInRect(&g.bgSwatches[i], pt)) { outBg = i; break; }
    }
    outBtn = 0;
    if (PtInRect(&g.importBtn, pt)) outBtn = 1;
    else if (!g.items.empty() && PtInRect(&g.clearBtn, pt)) outBtn = 2;
    else if (!g.items.empty() && PtInRect(&g.exportBtn, pt)) outBtn = 3;
    else if (g.items.empty() && (PtInRect(&g.emptyActionRect, pt) || PtInRect(&g.emptyCardRect, pt))) outBtn = 4;
    else if (PtInRect(&g.gapMinus, pt)) outBtn = 5;
    else if (PtInRect(&g.gapPlus, pt)) outBtn = 6;
    else if (PtInRect(&g.padMinus, pt)) outBtn = 7;
    else if (PtInRect(&g.padPlus, pt)) outBtn = 8;

    outRow = -1;
    outRowBtn = 0;
    if (PtInRect(&g.listViewport, pt)) {
        for (int i = 0; i < static_cast<int>(g.items.size()); ++i) {
            RECT rowRc{}, upRc{}, dnRc{}, delRc{};
            getRowRects(i, dpi, rowRc, upRc, dnRc, delRc);
            if (PtInRect(&rowRc, pt)) {
                outRow = i;
                if (PtInRect(&upRc, pt)) outRowBtn = 1;
                else if (PtInRect(&dnRc, pt)) outRowBtn = 2;
                else if (PtInRect(&delRc, pt)) outRowBtn = 3;
                break;
            }
        }
    }
}

void executeCommand(HWND w, int id) {
    if (id == 3) {
        promptImport(w);
        return;
    }
    if (g.selected >= 0 && g.selected < static_cast<int>(g.items.size())) {
        if (id == 4 && g.selected > 0) {
            std::swap(g.items[g.selected], g.items[g.selected - 1]);
            --g.selected;
            updateUI();
        } else if (id == 5 && g.selected + 1 < static_cast<int>(g.items.size())) {
            std::swap(g.items[g.selected], g.items[g.selected + 1]);
            ++g.selected;
            updateUI();
        } else if (id == 6) {
            g.items.erase(g.items.begin() + g.selected);
            updateUI();
        }
    }
    if (id == 7) {
        g.items.clear();
        updateUI();
    }
    if (id == 8) {
        if (!exportImage()) {
            MessageBoxW(w, L"请检查图片、保存路径和输出尺寸（单边 ≤ 16384，最多 3200 万像素）。",
                        L"BloodSnap", MB_ICONWARNING);
        }
    }
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        DragAcceptFiles(w, TRUE);
        ui::applyModernWindow(w, clr::CanvasTop, true);
        computeMetrics(w);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        computeMetrics(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(w, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        computeMetrics(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        UINT dpi = ui::windowDpi(w);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {ui::px(820, dpi), ui::px(520, dpi)};
        return 0;
    }

    case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(wp);
        UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
        for (UINT i = 0; i < count && static_cast<int>(g.items.size()) < kMaxItems; ++i) {
            wchar_t path[MAX_PATH]{};
            if (DragQueryFileW(drop, i, path, MAX_PATH)) importFile(path);
        }
        DragFinish(drop);
        g.dragHover = false;
        updateUI();
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(w, &pt);
        UINT dpi = ui::windowDpi(w);
        if (PtInRect(&g.listViewport, pt)) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            g.listScroll -= MulDiv(delta, ui::px(36, dpi), WHEEL_DELTA);
            clampScroll(dpi);
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!g.trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, w, 0};
            TrackMouseEvent(&tme);
            g.trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        UINT dpi = ui::windowDpi(w);
        if (g.dragSlider) {
            updateSliderFromX(g.dragSlider, pt.x, dpi);
            return 0;
        }
        int seg, bg, btn, row, rbtn;
        hitTest(pt, dpi, seg, bg, btn, row, rbtn);
        if (seg != g.hoverSeg || bg != g.hoverBg || btn != g.hoverBtn ||
            row != g.hoverRow || rbtn != g.hoverRowBtn) {
            g.hoverSeg = seg;
            g.hoverBg = bg;
            g.hoverBtn = btn;
            g.hoverRow = row;
            g.hoverRowBtn = rbtn;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g.trackingMouse = false;
        g.hoverSeg = -1;
        g.hoverBg = -1;
        g.hoverBtn = 0;
        g.hoverRow = -1;
        g.hoverRowBtn = 0;
        InvalidateRect(w, nullptr, FALSE);
        return 0;

    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(w, &pt);
            UINT dpi = ui::windowDpi(w);
            int seg, bg, btn, row, rbtn;
            hitTest(pt, dpi, seg, bg, btn, row, rbtn);
            bool hand = (seg >= 0 || bg >= 0 || btn > 0 || row >= 0 ||
                         PtInRect(&g.gapTrack, pt) || PtInRect(&g.padTrack, pt));
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        SetFocus(w);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        UINT dpi = ui::windowDpi(w);

        if (PtInRect(&g.gapTrack, pt)) {
            g.dragSlider = 1;
            SetCapture(w);
            updateSliderFromX(1, pt.x, dpi);
            return 0;
        }
        if (PtInRect(&g.padTrack, pt)) {
            g.dragSlider = 2;
            SetCapture(w);
            updateSliderFromX(2, pt.x, dpi);
            return 0;
        }

        int seg, bg, btn, row, rbtn;
        hitTest(pt, dpi, seg, bg, btn, row, rbtn);
        if (seg >= 0) {
            if (g.layoutMode != seg) {
                g.layoutMode = seg;
                InvalidateRect(w, nullptr, FALSE);
            }
            return 0;
        }
        if (bg >= 0) {
            g.bgMode = static_cast<BgMode>(bg);
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (row >= 0) {
            g.selected = row;
            if (rbtn == 1 && row > 0) {
                std::swap(g.items[row], g.items[row - 1]);
                g.selected = row - 1;
            } else if (rbtn == 2 && row + 1 < static_cast<int>(g.items.size())) {
                std::swap(g.items[row], g.items[row + 1]);
                g.selected = row + 1;
            } else if (rbtn == 3) {
                g.items.erase(g.items.begin() + row);
            }
            updateUI();
            return 0;
        }
        if (btn > 0) {
            g.pressedBtn = btn;
            SetCapture(w);
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g.dragSlider) {
            g.dragSlider = 0;
            ReleaseCapture();
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (g.pressedBtn) {
            int pressed = g.pressedBtn;
            g.pressedBtn = 0;
            ReleaseCapture();
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int seg, bg, btn, row, rbtn;
            hitTest(pt, ui::windowDpi(w), seg, bg, btn, row, rbtn);
            InvalidateRect(w, nullptr, FALSE);
            if (btn == pressed) {
                if (btn == 1 || btn == 4) executeCommand(w, 3);
                else if (btn == 2) executeCommand(w, 7);
                else if (btn == 3) executeCommand(w, 8);
                else if (btn == 5) { g.gapPx = (std::max)(0, g.gapPx - 4); InvalidateRect(w, nullptr, FALSE); }
                else if (btn == 6) { g.gapPx = (std::min)(64, g.gapPx + 4); InvalidateRect(w, nullptr, FALSE); }
                else if (btn == 7) { g.padPx = (std::max)(0, g.padPx - 4); InvalidateRect(w, nullptr, FALSE); }
                else if (btn == 8) { g.padPx = (std::min)(64, g.padPx + 4); InvalidateRect(w, nullptr, FALSE); }
            }
            return 0;
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wp == VK_DELETE && !g.items.empty()) {
            executeCommand(w, 6);
            return 0;
        }
        if (wp == VK_UP && g.selected > 0) {
            --g.selected;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_DOWN && g.selected + 1 < static_cast<int>(g.items.size())) {
            ++g.selected;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (wp == 'O' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            executeCommand(w, 3);
            return 0;
        }
        if (wp == 'S' && (GetKeyState(VK_CONTROL) & 0x8000) && !g.items.empty()) {
            executeCommand(w, 8);
            return 0;
        }
        return 0;

    case WM_COMMAND:
        executeCommand(w, LOWORD(wp));
        return 0;

    case WM_PAINT:
        paint(w);
        return 0;

    case WM_NCDESTROY:
        g.win = nullptr;
        g.items.clear();
        g.selected = 0;
        g.listScroll = 0;
        g.dragSlider = 0;
        g.pressedBtn = 0;
        g.trackingMouse = false;
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace

bool addCollage(HBITMAP image) {
    BITMAP b{};
    if (!g.win || !GetObjectW(image, sizeof(b), &b) || !acceptImage(b.bmWidth, b.bmHeight)) return false;
    auto copy = static_cast<HBITMAP>(CopyImage(image, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
    if (!copy) return false;
    ++g.autoSeq;
    g.items.emplace_back(new Picture{copy, b.bmWidth, b.bmHeight, L"截图 #" + std::to_wstring(g.autoSeq)});
    g.selected = static_cast<int>(g.items.size()) - 1;
    updateUI();
    return true;
}

void showCollage(HWND owner) {
    if (!g.win) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW c{};
        c.lpfnWndProc = proc;
        c.hInstance = inst;
        c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        c.lpszClassName = L"BloodSnap.Collage";
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.hbrBackground = nullptr;
        RegisterClassW(&c);

        UINT dpi = ui::windowDpi(owner);
        DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        RECT r{0, 0, ui::px(bsui::collageWidth, dpi), ui::px(bsui::collageHeight, dpi)};
        AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
        g.win = CreateWindowW(c.lpszClassName, L"BloodSnap · 拼图工作室", style,
                              CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                              owner, nullptr, inst, nullptr);
    }
    ShowWindow(g.win, SW_SHOWNORMAL);
    SetForegroundWindow(g.win);
}
