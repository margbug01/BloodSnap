#define NOMINMAX
#include "ui_theme.h"
#include <windowsx.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

bool restoreImage(HBITMAP, bool);
bool saveImage(HWND, HBITMAP, bool ask);
void showCollage(HWND);
bool addCollage(HBITMAP);

namespace {
namespace ui = bloodsnap::ui;
namespace clr = bloodsnap::ui::colors;

struct Item {
    HBITMAP image = nullptr;
    LONG w = 0;
    LONG h = 0;
    std::wstring stamp;
    bool selected = false;
    ~Item() {
        if (image) DeleteObject(image);
    }
};

struct ShelfState {
    HWND win = nullptr;
    std::vector<std::unique_ptr<Item>> items;
    int scrollY = 0;
    int hoverTopBtn = 0;  // 1=selectAll, 2=clear, 3=collage
    int pressedTopBtn = 0;
    int hoverCard = -1;
    int hoverCardAction = 0; // 1=check, 2=copy, 3=pin, 4=save
    int pressedCard = -1;
    int pressedCardAction = 0;
    bool trackingMouse = false;
    std::wstring toast;

    RECT topBar{};
    RECT gridViewport{};
    RECT selectAllBtn{};
    RECT clearBtn{};
    RECT collageBtn{};
    int gridCols = 3;
    int cardW = 220;
    int cardH = 196;
    int gridGap = 14;
};

ShelfState g;

constexpr UINT_PTR kToastTimer = 101;

std::wstring currentTimeStamp() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02u:%02u", t.wHour, t.wMinute);
    return buf;
}

int selectedCount() {
    int c = 0;
    for (const auto& it : g.items) if (it->selected) ++c;
    return c;
}

void showToast(const wchar_t* msg) {
    g.toast = msg ? msg : L"";
    if (g.win) {
        KillTimer(g.win, kToastTimer);
        if (!g.toast.empty()) SetTimer(g.win, kToastTimer, 1800, nullptr);
        InvalidateRect(g.win, nullptr, FALSE);
    }
}

void clampScroll(UINT dpi) {
    (void)dpi;
    const int n = static_cast<int>(g.items.size());
    const int rows = n > 0 ? (n + g.gridCols - 1) / g.gridCols : 0;
    const int contentH = rows > 0 ? rows * g.cardH + (rows - 1) * g.gridGap : 0;
    const int viewH = (std::max)(0, static_cast<int>(g.gridViewport.bottom - g.gridViewport.top));
    g.scrollY = std::clamp(g.scrollY, 0, (std::max)(0, contentH - viewH));
}

void computeMetrics(HWND w) {
    RECT rc{};
    GetClientRect(w, &rc);
    const UINT dpi = ui::windowDpi(w);
    const int dx = rc.right - ui::px(bsui::shelfWidth, dpi);
    const int dy = rc.bottom - ui::px(bsui::shelfHeight, dpi);
    g.topBar = ui::slotRect(bsui::shelfSlots[0], dpi, dx);
    g.gridViewport = ui::slotRect(bsui::shelfSlots[1], dpi, dx, dy);

    const int btnH = ui::px(32, dpi);
    const int btnY = g.topBar.top + ((g.topBar.bottom - g.topBar.top) - btnH) / 2;
    const int colW = ui::px(110, dpi);
    const int clrW = ui::px(88, dpi);
    const int allW = ui::px(76, dpi);
    const int bGap = ui::px(8, dpi);

    g.collageBtn = RECT{g.topBar.right - colW, btnY, g.topBar.right, btnY + btnH};
    g.clearBtn = RECT{g.collageBtn.left - bGap - clrW, btnY, g.collageBtn.left - bGap, btnY + btnH};
    g.selectAllBtn = RECT{g.clearBtn.left - bGap - allW, btnY, g.clearBtn.left - bGap, btnY + btnH};

    g.gridGap = ui::px(14, dpi);
    g.cardH = ui::px(196, dpi);
    const int fullW = (std::max)(ui::px(200, dpi), static_cast<int>(g.gridViewport.right - g.gridViewport.left));
    const int targetCardW = ui::px(214, dpi);
    g.gridCols = std::clamp((fullW + g.gridGap) / targetCardW, 2, 5);
    const int n = static_cast<int>(g.items.size());
    const int rows = n > 0 ? (n + g.gridCols - 1) / g.gridCols : 0;
    const int contentH = rows > 0 ? rows * g.cardH + (rows - 1) * g.gridGap : 0;
    const int viewH = g.gridViewport.bottom - g.gridViewport.top;
    const int scrollReserve = (contentH > viewH) ? ui::px(8, dpi) : 0;
    const int usableW = (std::max)(ui::px(200, dpi), fullW - scrollReserve);
    g.cardW = (usableW - g.gridGap * (g.gridCols - 1)) / g.gridCols;

    clampScroll(dpi);
}

void getCardRects(int index, UINT dpi, RECT& card, RECT& checkRc, RECT& copyRc, RECT& pinRc, RECT& saveRc) {
    const int col = index % g.gridCols;
    const int row = index / g.gridCols;
    const int x = g.gridViewport.left + col * (g.cardW + g.gridGap);
    const int y = g.gridViewport.top + row * (g.cardH + g.gridGap) - g.scrollY;
    card = RECT{x, y, x + g.cardW, y + g.cardH};

    const int chkSz = ui::px(22, dpi);
    const int chkPad = ui::px(14, dpi);
    checkRc = RECT{card.right - chkPad - chkSz, card.top + chkPad, card.right - chkPad, card.top + chkPad + chkSz};

    const int actH = ui::px(30, dpi);
    const int actPad = ui::px(8, dpi);
    const int actGap = ui::px(4, dpi);
    const int ay = card.bottom - actH - ui::px(6, dpi);
    const int innerW = (card.right - card.left) - actPad * 2;
    const int bw = (innerW - actGap * 2) / 3;
    copyRc = RECT{card.left + actPad, ay, card.left + actPad + bw, ay + actH};
    pinRc = RECT{copyRc.right + actGap, ay, copyRc.right + actGap + bw, ay + actH};
    saveRc = RECT{pinRc.right + actGap, ay, card.right - actPad, ay + actH};
}

void refreshUI() {
    if (!g.win) return;
    clampScroll(ui::windowDpi(g.win));
    InvalidateRect(g.win, nullptr, FALSE);
}

void drawTopPrimaryButton(Gdiplus::Graphics& gr, HDC dc, const RECT& rc, UINT dpi,
                          const wchar_t* label, ui::Icon icon, bool hovered, bool pressed, bool disabled) {
    Gdiplus::RectF rf = ui::toRectF(rc);
    const float rad = rf.Height * 0.5f;
    COLORREF bg = disabled ? ui::blendRgb(clr::Accent, clr::CardBg, 0.58f)
                : pressed  ? clr::AccentPressed
                : hovered  ? clr::AccentHover
                           : clr::Accent;
    if (!disabled) ui::drawSoftShadow(gr, rf, rad, 0.8f, hovered ? 16 : 10);
    ui::fillRoundedRect(gr, rf, rad, ui::gpColor(bg));

    const int textW = ui::measureTextWidth(dc, label, dpi, 12, FW_SEMIBOLD);
    const int iconSz = ui::px(14, dpi);
    const int gap = ui::px(5, dpi);
    const int sx = rc.left + ((rc.right - rc.left) - (iconSz + gap + textW)) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    ui::drawIcon(gr, icon, Gdiplus::RectF(static_cast<float>(sx), static_cast<float>(cy - iconSz / 2),
                                          static_cast<float>(iconSz), static_cast<float>(iconSz)),
                 ui::gpColor(clr::TextOnAccent));
    RECT tr{sx + iconSz + gap, rc.top, rc.right - ui::px(6, dpi), rc.bottom};
    ui::drawText(dc, tr, label, dpi, 12, FW_SEMIBOLD, clr::TextOnAccent);
}

void drawCardActionBtn(Gdiplus::Graphics& gr, HDC dc, const RECT& rc, UINT dpi,
                       const wchar_t* label, ui::Icon icon, bool hovered, bool pressed) {
    Gdiplus::RectF rf = ui::toRectF(rc);
    const float rad = ui::pxf(7.0f, dpi);
    if (pressed) ui::fillRoundedRect(gr, rf, rad, ui::gpColor(clr::AccentSoft));
    else if (hovered) ui::fillRoundedRect(gr, rf, rad, ui::gpColor(clr::ControlBg));

    COLORREF fg = (hovered || pressed) ? clr::Accent : clr::TextSecondary;
    const int textW = ui::measureTextWidth(dc, label, dpi, 11, FW_MEDIUM);
    const int iconSz = ui::px(12, dpi);
    const int gap = ui::px(4, dpi);
    const int totalW = iconSz + gap + textW;
    const int sx = rc.left + (std::max)(2, (static_cast<int>(rc.right - rc.left) - totalW) / 2);
    const int cy = (rc.top + rc.bottom) / 2;
    ui::drawIcon(gr, icon, Gdiplus::RectF(static_cast<float>(sx), static_cast<float>(cy - iconSz / 2),
                                          static_cast<float>(iconSz), static_cast<float>(iconSz)),
                 ui::gpColor(fg));
    RECT tr{sx + iconSz + gap, rc.top, rc.right - ui::px(2, dpi), rc.bottom};
    ui::drawText(dc, tr, label, dpi, 11, FW_MEDIUM, fg);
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

    ui::fillCanvasWash(gr, buf.boundsF(), clr::CanvasTop, clr::CanvasBg);

    // === Top Toolbar ===
    const int selCnt = selectedCount();
    const int n = static_cast<int>(g.items.size());
    {
        const int badgeSz = ui::px(30, dpi);
        const int by = g.topBar.top + ((g.topBar.bottom - g.topBar.top) - badgeSz) / 2;
        Gdiplus::RectF iconBadge(static_cast<float>(g.topBar.left), static_cast<float>(by),
                                 static_cast<float>(badgeSz), static_cast<float>(badgeSz));
        ui::drawIconBadge(gr, iconBadge, ui::pxf(8.0f, dpi), clr::OrangeBadge, ui::Icon::Shelf, clr::OrangeIcon, 0.58f);

        int x = g.topBar.left + badgeSz + ui::px(10, dpi);
        int titleW = ui::measureTextWidth(dc, L"暂存架", dpi, 17, FW_BOLD);
        RECT tr{x, g.topBar.top, x + titleW + ui::px(4, dpi), g.topBar.bottom};
        ui::drawText(dc, tr, L"暂存架", dpi, 17, FW_BOLD, clr::TextPrimary);
        x = tr.right + ui::px(8, dpi);

        // Count badge
        std::wstring cntText = std::to_wstring(n) + L" 项";
        int cntW = ui::measureTextWidth(dc, cntText.c_str(), dpi, 11, FW_SEMIBOLD) + ui::px(16, dpi);
        const int pillH = ui::px(22, dpi);
        const int pillY = g.topBar.top + ((g.topBar.bottom - g.topBar.top) - pillH) / 2;
        RECT cntRc{x, pillY, x + cntW, pillY + pillH};
        ui::fillRoundedRect(gr, ui::toRectF(cntRc), pillH * 0.5f, ui::gpColor(clr::CardBg));
        ui::strokeRoundedRect(gr, ui::toRectF(cntRc), pillH * 0.5f, ui::gpColor(clr::CardBorder), 1.0f);
        ui::drawText(dc, cntRc, cntText.c_str(), dpi, 11, FW_SEMIBOLD, clr::TextSecondary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x = cntRc.right + ui::px(8, dpi);

        // Selection or toast status hint
        const int maxHintR = (n > 0 ? g.selectAllBtn.left : g.clearBtn.left) - ui::px(10, dpi);
        if (!g.toast.empty() && x + ui::px(60, dpi) < maxHintR) {
            int tw = ui::measureTextWidth(dc, g.toast.c_str(), dpi, 11, FW_SEMIBOLD) + ui::px(18, dpi);
            RECT toastRc{x, pillY, (std::min)(maxHintR, x + tw), pillY + pillH};
            ui::fillRoundedRect(gr, ui::toRectF(toastRc), pillH * 0.5f, ui::gpColor(RGB(0xE8, 0xF8, 0xEE)));
            ui::drawText(dc, toastRc, g.toast.c_str(), dpi, 11, FW_SEMIBOLD, clr::Success,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (selCnt > 0 && x + ui::px(60, dpi) < maxHintR) {
            std::wstring s = L"已选 " + std::to_wstring(selCnt) + L" 项";
            int sw = ui::measureTextWidth(dc, s.c_str(), dpi, 11, FW_SEMIBOLD) + ui::px(18, dpi);
            RECT selRc{x, pillY, (std::min)(maxHintR, x + sw), pillY + pillH};
            ui::fillRoundedRect(gr, ui::toRectF(selRc), pillH * 0.5f, ui::gpColor(clr::AccentSoft));
            ui::drawText(dc, selRc, s.c_str(), dpi, 11, FW_SEMIBOLD, clr::Accent,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (n > 0 && x + ui::px(80, dpi) < maxHintR) {
            RECT hintRc{x, g.topBar.top, maxHintR, g.topBar.bottom};
            ui::drawText(dc, hintRc, L"点击多选 · 双击复制", dpi, 12, FW_NORMAL, clr::TextMuted);
        }

        // Right toolbar buttons
        if (n > 0) {
            ui::ButtonState ast{};
            ast.hovered = (g.hoverTopBtn == 1);
            ast.pressed = (g.pressedTopBtn == 1);
            ui::drawButton(gr, ui::toRectF(g.selectAllBtn), dpi,
                           (selCnt == n) ? L"取消全选" : L"全选",
                           ui::ButtonStyle::Ghost, ast, ui::Icon::None, ui::pxf(8.0f, dpi));
        }

        ui::ButtonState cst{};
        cst.hovered = (g.hoverTopBtn == 2);
        cst.pressed = (g.pressedTopBtn == 2);
        cst.disabled = (n == 0);
        ui::drawButton(gr, ui::toRectF(g.clearBtn), dpi, L"清空",
                       ui::ButtonStyle::Secondary, cst, ui::Icon::Trash, ui::pxf(16.0f, dpi));

        drawTopPrimaryButton(gr, dc, g.collageBtn, dpi, L"加入拼图", ui::Icon::Collage,
                             g.hoverTopBtn == 3, g.pressedTopBtn == 3, selCnt == 0);
    }

    // Subtle divider under toolbar
    {
        Gdiplus::Pen div(ui::gpColor(clr::Divider), 1.0f);
        gr.DrawLine(&div, static_cast<float>(g.topBar.left), static_cast<float>(g.topBar.bottom + ui::px(4, dpi)),
                    static_cast<float>(g.topBar.right), static_cast<float>(g.topBar.bottom + ui::px(4, dpi)));
    }

    // === Grid Content or Empty State ===
    if (n == 0) {
        const int ew = (std::min)(ui::px(380, dpi), static_cast<int>(g.gridViewport.right - g.gridViewport.left) - ui::px(24, dpi));
        const int eh = ui::px(200, dpi);
        const int cx = (g.gridViewport.left + g.gridViewport.right) / 2;
        const int cy = (g.gridViewport.top + g.gridViewport.bottom) / 2;
        RECT ec{cx - ew / 2, cy - eh / 2, cx + ew / 2, cy + eh / 2};

        ui::drawCard(gr, ui::toRectF(ec), ui::pxf(16.0f, dpi), clr::CardBg, clr::CardBorder, true, 1.0f);

        const int ibSz = ui::px(52, dpi);
        Gdiplus::RectF ib(static_cast<float>(cx - ibSz / 2), static_cast<float>(ec.top + ui::px(28, dpi)),
                          static_cast<float>(ibSz), static_cast<float>(ibSz));
        ui::drawIconBadge(gr, ib, ui::pxf(14.0f, dpi), clr::OrangeBadge, ui::Icon::Shelf, clr::OrangeIcon, 0.56f);

        RECT et1{ec.left + ui::px(20, dpi), ec.top + ui::px(92, dpi), ec.right - ui::px(20, dpi), ec.top + ui::px(118, dpi)};
        ui::drawText(dc, et1, L"暂存架为空", dpi, 16, FW_BOLD, clr::TextPrimary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        RECT et2{ec.left + ui::px(24, dpi), et1.bottom + ui::px(6, dpi), ec.right - ui::px(24, dpi), ec.bottom - ui::px(20, dpi)};
        ui::drawText(dc, et2, L"截图并复制后会自动暂存在这里\n支持多选一键加入拼图、贴图或保存 PNG", dpi, 12, FW_NORMAL,
                     clr::TextSecondary, DT_CENTER | DT_WORDBREAK);
    } else {
        Gdiplus::GraphicsState clipSt = gr.Save();
        gr.SetClip(ui::toRectF(g.gridViewport));
        HRGN rgn = CreateRectRgnIndirect(&g.gridViewport);
        SelectClipRgn(dc, rgn);

        const float cardRad = ui::pxf(12.0f, dpi);
        for (int i = 0; i < n; ++i) {
            RECT cardRc{}, chkRc{}, copyRc{}, pinRc{}, saveRc{};
            getCardRects(i, dpi, cardRc, chkRc, copyRc, pinRc, saveRc);
            if (cardRc.bottom < g.gridViewport.top || cardRc.top > g.gridViewport.bottom) continue;

            const auto& item = g.items[i];
            const bool isSel = item->selected;
            const bool isHov = (i == g.hoverCard);
            Gdiplus::RectF cf = ui::toRectF(cardRc);

            if (isSel) {
                ui::drawSoftShadow(gr, cf, cardRad, 1.4f, 16);
                ui::fillRoundedRect(gr, cf, cardRad, ui::gpColor(clr::CardBg));
                ui::strokeRoundedRect(gr, cf, cardRad, ui::gpColor(clr::Accent), ui::pxf(2.0f, dpi));
            } else {
                ui::drawCard(gr, cf, cardRad,
                             isHov ? clr::CardHover : clr::CardBg,
                             isHov ? clr::CardBorderHover : clr::CardBorder,
                             true, isHov ? 1.25f : 1.0f);
            }

            // Thumbnail well
            const int thPad = ui::px(8, dpi);
            const int thH = ui::px(118, dpi);
            Gdiplus::RectF well(static_cast<float>(cardRc.left + thPad), static_cast<float>(cardRc.top + thPad),
                                static_cast<float>((cardRc.right - cardRc.left) - thPad * 2), static_cast<float>(thH));
            const float wellRad = ui::pxf(8.0f, dpi);
            ui::fillRoundedRect(gr, well, wellRad, ui::gpColor(clr::CanvasWell));

            {
                Gdiplus::Bitmap bmp(item->image, nullptr);
                if (bmp.GetLastStatus() == Gdiplus::Ok && item->w > 0 && item->h > 0) {
                    const float innerPad = ui::pxf(4.0f, dpi);
                    float aw = (std::max)(1.0f, well.Width - innerPad * 2.0f);
                    float ah = (std::max)(1.0f, well.Height - innerPad * 2.0f);
                    float sc = (std::min)(aw / static_cast<float>(item->w), ah / static_cast<float>(item->h));
                    float dw = (std::max)(1.0f, item->w * sc);
                    float dh = (std::max)(1.0f, item->h * sc);
                    Gdiplus::RectF dr(well.X + (well.Width - dw) * 0.5f,
                                      well.Y + (well.Height - dh) * 0.5f, dw, dh);
                    Gdiplus::GraphicsState ws = gr.Save();
                    Gdiplus::GraphicsPath wp;
                    ui::roundedRectPath(wp, well, wellRad);
                    gr.SetClip(&wp, Gdiplus::CombineModeIntersect);
                    gr.DrawImage(&bmp, dr);
                    gr.Restore(ws);
                }
            }
            ui::strokeRoundedRect(gr, well, wellRad, Gdiplus::Color(26, 15, 23, 42), 0.8f);

            // Top-right selection dot / check badge
            {
                Gdiplus::RectF chf = ui::toRectF(chkRc);
                const float r = chf.Width * 0.5f;
                if (isSel) {
                    ui::fillRoundedRect(gr, chf, r, ui::gpColor(clr::Accent));
                    ui::strokeRoundedRect(gr, chf, r, Gdiplus::Color(255, 255, 255, 255), ui::pxf(1.5f, dpi));
                    Gdiplus::RectF ic = chf;
                    ic.Inflate(-ui::pxf(4.5f, dpi), -ui::pxf(4.5f, dpi));
                    ui::drawIcon(gr, ui::Icon::Check, ic, ui::gpColor(clr::TextOnAccent));
                } else {
                    const bool chkHov = isHov && g.hoverCardAction == 1;
                    ui::fillRoundedRect(gr, chf, r, Gdiplus::Color(isHov ? 225 : 165, 255, 255, 255));
                    ui::strokeRoundedRect(gr, chf, r,
                                          ui::gpColor(chkHov ? clr::Accent : clr::CardBorderStrong),
                                          ui::pxf(1.4f, dpi));
                }
            }

            // Dimensions + time strip
            const int infoTop = cardRc.top + thPad + thH + ui::px(6, dpi);
            const int infoBot = copyRc.top - ui::px(5, dpi);
            std::wstring dim = std::to_wstring(item->w) + L" × " + std::to_wstring(item->h);
            RECT dimRc{cardRc.left + ui::px(10, dpi), infoTop, cardRc.right - ui::px(54, dpi), infoBot};
            ui::drawText(dc, dimRc, dim.c_str(), dpi, 11, FW_SEMIBOLD, clr::TextPrimary);

            RECT timeRc{cardRc.right - ui::px(52, dpi), infoTop, cardRc.right - ui::px(10, dpi), infoBot};
            ui::drawText(dc, timeRc, item->stamp.c_str(), dpi, 11, FW_NORMAL, clr::TextMuted,
                         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            // Subtle divider above action strip
            {
                float dy = static_cast<float>(copyRc.top - ui::px(3, dpi));
                Gdiplus::Pen sep(ui::gpColor(clr::Divider), 1.0f);
                gr.DrawLine(&sep, static_cast<float>(cardRc.left + ui::px(8, dpi)), dy,
                            static_cast<float>(cardRc.right - ui::px(8, dpi)), dy);
            }

            // Bottom action buttons: 复制 / 贴图 / 保存
            drawCardActionBtn(gr, dc, copyRc, dpi, L"复制", ui::Icon::Copy,
                              isHov && g.hoverCardAction == 2, g.pressedCard == i && g.pressedCardAction == 2);
            drawCardActionBtn(gr, dc, pinRc, dpi, L"贴图", ui::Icon::Pin,
                              isHov && g.hoverCardAction == 3, g.pressedCard == i && g.pressedCardAction == 3);
            drawCardActionBtn(gr, dc, saveRc, dpi, L"保存", ui::Icon::Save,
                              isHov && g.hoverCardAction == 4, g.pressedCard == i && g.pressedCardAction == 4);
        }

        // Slim overlay scrollbar
        const int rows = (n + g.gridCols - 1) / g.gridCols;
        const int contentH = rows * g.cardH + (rows - 1) * g.gridGap;
        const int viewH = g.gridViewport.bottom - g.gridViewport.top;
        if (contentH > viewH && viewH > 0) {
            float ratio = static_cast<float>(viewH) / static_cast<float>(contentH);
            float thumbH = (std::max)(ui::pxf(28.0f, dpi), viewH * ratio);
            float maxScroll = static_cast<float>(contentH - viewH);
            float ty = g.gridViewport.top + (viewH - thumbH) * (g.scrollY / maxScroll);
            float bw = ui::pxf(4.5f, dpi);
            Gdiplus::RectF bar(g.gridViewport.right - bw, ty, bw, thumbH);
            ui::fillRoundedRect(gr, bar, bw * 0.5f, Gdiplus::Color(110, 100, 116, 139));
        }

        SelectClipRgn(dc, nullptr);
        DeleteObject(rgn);
        gr.Restore(clipSt);
    }

    buf.present();
    EndPaint(w, &ps);
}

void hitTest(POINT pt, UINT dpi, int& topBtn, int& cardIdx, int& cardAct) {
    topBtn = 0;
    cardIdx = -1;
    cardAct = 0;

    if (!g.items.empty() && PtInRect(&g.selectAllBtn, pt)) { topBtn = 1; return; }
    if (!g.items.empty() && PtInRect(&g.clearBtn, pt)) { topBtn = 2; return; }
    if (selectedCount() > 0 && PtInRect(&g.collageBtn, pt)) { topBtn = 3; return; }

    if (PtInRect(&g.gridViewport, pt)) {
        for (int i = 0; i < static_cast<int>(g.items.size()); ++i) {
            RECT cardRc{}, chkRc{}, copyRc{}, pinRc{}, saveRc{};
            getCardRects(i, dpi, cardRc, chkRc, copyRc, pinRc, saveRc);
            if (PtInRect(&cardRc, pt)) {
                cardIdx = i;
                if (PtInRect(&chkRc, pt)) cardAct = 1;
                else if (PtInRect(&copyRc, pt)) cardAct = 2;
                else if (PtInRect(&pinRc, pt)) cardAct = 3;
                else if (PtInRect(&saveRc, pt)) cardAct = 4;
                return;
            }
        }
    }
}

void sendSelectedToCollage(HWND w) {
    if (selectedCount() == 0) return;
    showCollage(GetWindow(w, GW_OWNER));
    bool ok = true;
    int added = 0;
    for (const auto& item : g.items) {
        if (!item->selected) continue;
        if (!addCollage(item->image)) { ok = false; break; }
        ++added;
    }
    if (!ok) {
        MessageBoxW(w, L"操作失败，请检查图片数量、尺寸或保存路径。", L"BloodSnap", MB_ICONWARNING);
    } else if (added > 0) {
        showToast(L"已加入拼图工作室");
    }
}

void runCardAction(HWND w, int idx, int act) {
    if (idx < 0 || idx >= static_cast<int>(g.items.size())) return;
    Item* it = g.items[idx].get();
    bool ok = true;
    if (act == 2) {
        ok = restoreImage(it->image, false);
        if (ok) showToast(L"已复制到剪贴板");
    } else if (act == 3) {
        ok = restoreImage(it->image, true);
        if (ok) showToast(L"已创建贴图");
    } else if (act == 4) {
        ok = saveImage(w, it->image, false); // Shows where the file went.
    }
    if (!ok) {
        MessageBoxW(w, L"操作失败，请检查图片数量、尺寸或保存路径。", L"BloodSnap", MB_ICONWARNING);
    }
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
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
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {ui::px(560, dpi), ui::px(380, dpi)};
        return 0;
    }

    case WM_TIMER:
        if (wp == kToastTimer) {
            KillTimer(w, kToastTimer);
            g.toast.clear();
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;

    case WM_MOUSEWHEEL: {
        UINT dpi = ui::windowDpi(w);
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        g.scrollY -= MulDiv(delta, ui::px(48, dpi), WHEEL_DELTA);
        clampScroll(dpi);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!g.trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, w, 0};
            TrackMouseEvent(&tme);
            g.trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int tb, ci, ca;
        hitTest(pt, ui::windowDpi(w), tb, ci, ca);
        if (tb != g.hoverTopBtn || ci != g.hoverCard || ca != g.hoverCardAction) {
            g.hoverTopBtn = tb;
            g.hoverCard = ci;
            g.hoverCardAction = ca;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g.trackingMouse = false;
        g.hoverTopBtn = 0;
        g.hoverCard = -1;
        g.hoverCardAction = 0;
        InvalidateRect(w, nullptr, FALSE);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(w, &pt);
            int tb, ci, ca;
            hitTest(pt, ui::windowDpi(w), tb, ci, ca);
            SetCursor(LoadCursorW(nullptr, (tb > 0 || ci >= 0) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN: {
        SetFocus(w);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int tb, ci, ca;
        hitTest(pt, ui::windowDpi(w), tb, ci, ca);
        if (tb > 0) {
            g.pressedTopBtn = tb;
            SetCapture(w);
            InvalidateRect(w, nullptr, FALSE);
        } else if (ci >= 0) {
            g.pressedCard = ci;
            g.pressedCardAction = ca;
            SetCapture(w);
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int tb, ci, ca;
        hitTest(pt, ui::windowDpi(w), tb, ci, ca);

        if (g.pressedTopBtn) {
            int pressed = g.pressedTopBtn;
            g.pressedTopBtn = 0;
            ReleaseCapture();
            if (tb == pressed) {
                if (tb == 1) {
                    bool selectAll = selectedCount() < static_cast<int>(g.items.size());
                    for (auto& it : g.items) it->selected = selectAll;
                } else if (tb == 2) {
                    g.items.clear();
                    g.scrollY = 0;
                } else if (tb == 3) {
                    sendSelectedToCollage(w);
                }
            }
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }

        if (g.pressedCard >= 0) {
            int pc = g.pressedCard;
            int pa = g.pressedCardAction;
            g.pressedCard = -1;
            g.pressedCardAction = 0;
            ReleaseCapture();
            if (ci == pc && ci < static_cast<int>(g.items.size())) {
                if (pa >= 2 && ca == pa) {
                    runCardAction(w, ci, pa);
                } else if (pa <= 1) {
                    g.items[ci]->selected = !g.items[ci]->selected;
                }
            }
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int tb, ci, ca;
        hitTest(pt, ui::windowDpi(w), tb, ci, ca);
        if (ci >= 0 && ca <= 1) {
            runCardAction(w, ci, 2); // double-click copies image
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 6) {
            g.items.clear();
            refreshUI();
        } else if (id == 5) {
            sendSelectedToCollage(w);
        } else if (!g.items.empty() && (id == 2 || id == 3 || id == 4)) {
            int target = 0;
            for (int i = 0; i < static_cast<int>(g.items.size()); ++i) {
                if (g.items[i]->selected) { target = i; break; }
            }
            runCardAction(w, target, id);
        }
        return 0;
    }

    case WM_PAINT:
        paint(w);
        return 0;

    case WM_NCDESTROY:
        KillTimer(w, kToastTimer);
        g.win = nullptr;
        g.trackingMouse = false;
        g.pressedTopBtn = 0;
        g.pressedCard = -1;
        g.toast.clear();
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace

void rememberImage(HBITMAP image) {
    BITMAP b{};
    if (!GetObjectW(image, sizeof(b), &b)) return;
    long long area = 1LL * b.bmWidth * b.bmHeight;
    if (area > 64000000) return;
    auto copy = static_cast<HBITMAP>(CopyImage(image, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
    if (!copy) return;
    for (const auto& item : g.items) area += 1LL * item->w * item->h;
    while (area > 64000000 || g.items.size() >= 40) {
        area -= 1LL * g.items.back()->w * g.items.back()->h;
        g.items.pop_back();
    }
    g.items.insert(g.items.begin(), std::unique_ptr<Item>(new Item{copy, b.bmWidth, b.bmHeight, currentTimeStamp(), true}));
    refreshUI();
}

void showShelf(HWND owner) {
    if (!g.win) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW c{};
        c.lpfnWndProc = proc;
        c.hInstance = inst;
        c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        c.lpszClassName = L"BloodSnap.Shelf";
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.hbrBackground = nullptr;
        c.style = CS_DBLCLKS;
        RegisterClassW(&c);

        UINT dpi = ui::windowDpi(owner);
        DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        RECT r{0, 0, ui::px(bsui::shelfWidth, dpi), ui::px(bsui::shelfHeight, dpi)};
        AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
        g.win = CreateWindowW(c.lpszClassName, L"BloodSnap · 暂存架", style,
                              CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                              owner, nullptr, inst, nullptr);
        refreshUI();
    }
    ShowWindow(g.win, SW_SHOWNORMAL);
    SetForegroundWindow(g.win);
}
