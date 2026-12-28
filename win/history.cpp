#define NOMINMAX
#include "ui_theme.h"
#include <windowsx.h>
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

void showTranslation(HWND, const wchar_t*);

namespace {
namespace ui = bloodsnap::ui;
namespace clr = bloodsnap::ui::colors;

constexpr int kSearchEditId = 10;
constexpr UINT_PTR kToastTimer = 201;
constexpr UINT kEmSetCueBanner = 0x1501;

struct Entry {
    std::wstring text;
    std::wstring stamp;
    bool favorite = false;
};

struct HistoryState {
    std::vector<Entry> entries;
    std::vector<int> filtered;
    bool enabled = false;
    HWND win = nullptr;
    HWND searchEdit = nullptr;
    ui::FontGuard editFont;
    std::wstring query;
    int filterTab = 0; // 0=全部, 1=收藏
    int scrollY = 0;

    bool searchFocused = false;
    bool searchHover = false;
    int hoverSeg = -1;
    int hoverTopBtn = 0;   // 1=toggleEnabled, 2=clear, 3=clearSearch, 4=emptyEnableBtn
    int pressedTopBtn = 0;
    int hoverCard = -1;
    int hoverCardBtn = 0;  // 1=star, 2=copy, 3=translate
    int pressedCard = -1;
    int pressedCardBtn = 0;
    bool trackingMouse = false;
    std::wstring toast;

    RECT headerRect{};
    RECT statusPillRect{};
    RECT clearAllRect{};
    RECT searchPillRect{};
    RECT searchClearRect{};
    RECT segRect{};
    RECT listViewport{};
    RECT emptyEnableRect{};
};

HistoryState g;

std::wstring nowTime() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02u:%02u:%02u", t.wHour, t.wMinute, t.wSecond);
    return buf;
}

std::wstring toLower(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    return out;
}

std::wstring summarize(const std::wstring& src) {
    std::wstring out;
    out.reserve((std::min)(src.size(), static_cast<size_t>(260)));
    bool prevSpace = false;
    for (wchar_t ch : src) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (!out.empty() && !prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else {
            out.push_back(ch);
            prevSpace = (ch == L' ');
        }
        if (out.size() >= 240) break;
    }
    return out;
}

bool copyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    bool ok = false;
    if (EmptyClipboard()) {
        size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            void* ptr = GlobalLock(mem);
            if (ptr) {
                std::memcpy(ptr, text.c_str(), bytes);
                GlobalUnlock(mem);
                if (SetClipboardData(CF_UNICODETEXT, mem)) {
                    ok = true;
                } else {
                    GlobalFree(mem);
                }
            } else {
                GlobalFree(mem);
            }
        }
    }
    CloseClipboard();
    return ok;
}

void showToast(const wchar_t* msg) {
    g.toast = msg ? msg : L"";
    if (g.win) {
        KillTimer(g.win, kToastTimer);
        if (!g.toast.empty()) SetTimer(g.win, kToastTimer, 1600, nullptr);
        InvalidateRect(g.win, nullptr, FALSE);
    }
}

int cardHeightPx(UINT dpi) { return ui::px(92, dpi); }
int cardGapPx(UINT dpi) { return ui::px(10, dpi); }

void rebuildFilter() {
    g.filtered.clear();
    std::wstring q = toLower(g.query);
    for (int i = 0; i < static_cast<int>(g.entries.size()); ++i) {
        const auto& e = g.entries[i];
        if (g.filterTab == 1 && !e.favorite) continue;
        if (!q.empty() && toLower(e.text).find(q) == std::wstring::npos) continue;
        g.filtered.push_back(i);
    }
}

void clampScroll(UINT dpi) {
    const int n = static_cast<int>(g.filtered.size());
    const int step = cardHeightPx(dpi) + cardGapPx(dpi);
    const int contentH = n > 0 ? n * step - cardGapPx(dpi) : 0;
    const int viewH = (std::max)(0, static_cast<int>(g.listViewport.bottom - g.listViewport.top));
    g.scrollY = std::clamp(g.scrollY, 0, (std::max)(0, contentH - viewH));
}

void refresh() {
    rebuildFilter();
    if (!g.win) return;
    clampScroll(ui::windowDpi(g.win));
    InvalidateRect(g.win, nullptr, FALSE);
}

void layoutWindow(HWND w) {
    RECT rc{};
    GetClientRect(w, &rc);
    const UINT dpi = ui::windowDpi(w);
    const int dx = rc.right - ui::px(bsui::historyWidth, dpi);
    const int dy = rc.bottom - ui::px(bsui::historyHeight, dpi);
    g.headerRect = ui::slotRect(bsui::historySlots[0], dpi, dx);
    const auto search = ui::slotRect(bsui::historySlots[1], dpi, dx);
    g.listViewport = ui::slotRect(bsui::historySlots[2], dpi, dx, dy);
    const int pad = search.left, right = search.right;
    const int btnH = ui::px(30, dpi);
    const int btnY = g.headerRect.top + ((g.headerRect.bottom - g.headerRect.top) - btnH) / 2;
    const int clrW = ui::px(90, dpi);
    const int stW = ui::px(108, dpi);
    g.clearAllRect = RECT{right - clrW, btnY, right, btnY + btnH};
    g.statusPillRect = RECT{g.clearAllRect.left - ui::px(8, dpi) - stW, btnY, g.clearAllRect.left - ui::px(8, dpi), btnY + btnH};

    // Row 2: Search pill + Segmented filter
    const int barTop = search.top, barH = search.bottom - search.top;
    const int segW = ui::px(140, dpi);
    g.segRect = RECT{right - segW, barTop, right, barTop + barH};
    g.searchPillRect = RECT{pad, barTop, g.segRect.left - ui::px(10, dpi), barTop + barH};

    const int xBtnSz = ui::px(22, dpi);
    g.searchClearRect = RECT{g.searchPillRect.right - ui::px(8, dpi) - xBtnSz,
                             barTop + (barH - xBtnSz) / 2,
                             g.searchPillRect.right - ui::px(8, dpi),
                             barTop + (barH + xBtnSz) / 2};

    if (g.searchEdit) {
        const int editH = ui::px(20, dpi);
        const int editY = barTop + (barH - editH) / 2;
        const int editL = g.searchPillRect.left + ui::px(34, dpi);
        const int editR = g.searchClearRect.left - ui::px(4, dpi);
        MoveWindow(g.searchEdit, editL, editY, (std::max)(40, editR - editL), editH, TRUE);
    }

    // Empty enable CTA rect
    const int cx = (g.listViewport.left + g.listViewport.right) / 2;
    const int cy = (g.listViewport.top + g.listViewport.bottom) / 2;
    const int ebW = ui::px(136, dpi);
    const int ebH = ui::px(34, dpi);
    g.emptyEnableRect = RECT{cx - ebW / 2, cy + ui::px(42, dpi), cx + ebW / 2, cy + ui::px(42, dpi) + ebH};

    clampScroll(dpi);
}

void getCardRects(int visIndex, UINT dpi, RECT& card, RECT& starRc, RECT& copyRc, RECT& transRc) {
    const int ch = cardHeightPx(dpi);
    const int cg = cardGapPx(dpi);
    const int y = g.listViewport.top + visIndex * (ch + cg) - g.scrollY;
    const int n = static_cast<int>(g.filtered.size());
    const int contentH = n > 0 ? n * (ch + cg) - cg : 0;
    const int viewH = g.listViewport.bottom - g.listViewport.top;
    const int scrollReserve = (contentH > viewH) ? ui::px(8, dpi) : 0;
    card = RECT{g.listViewport.left, y, g.listViewport.right - scrollReserve, y + ch};

    const int bSz = ui::px(32, dpi);
    const int bGap = ui::px(6, dpi);
    const int by = card.top + (ch - bSz) / 2;
    const int br = card.right - ui::px(12, dpi);
    transRc = RECT{br - bSz, by, br, by + bSz};
    copyRc = RECT{transRc.left - bGap - bSz, by, transRc.left - bGap, by + bSz};
    starRc = RECT{copyRc.left - bGap - bSz, by, copyRc.left - bGap, by + bSz};
}

void drawActionIconBtn(Gdiplus::Graphics& gr, const RECT& rc, UINT dpi, ui::Icon ico,
                       bool active, bool hovered, bool pressed, COLORREF activeFg, COLORREF activeBg, COLORREF hoverFg) {
    Gdiplus::RectF rf = ui::toRectF(rc);
    const float rad = ui::pxf(8.0f, dpi);
    if (active) {
        ui::fillRoundedRect(gr, rf, rad, ui::gpColor(pressed ? ui::blendRgb(activeBg, activeFg, 0.2f) : activeBg));
    } else if (pressed) {
        ui::fillRoundedRect(gr, rf, rad, ui::gpColor(clr::ControlHover));
    } else if (hovered) {
        ui::fillRoundedRect(gr, rf, rad, ui::gpColor(clr::ControlBg));
    }

    COLORREF fg = active ? activeFg : (hovered ? hoverFg : clr::TextSecondary);
    const float isz = ui::pxf(16.0f, dpi);
    Gdiplus::RectF ir(rf.X + (rf.Width - isz) * 0.5f, rf.Y + (rf.Height - isz) * 0.5f, isz, isz);
    ui::drawIcon(gr, ico, ir, ui::gpColor(fg));
}

void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC paintDc = BeginPaint(w, &ps);
    RECT rc{};
    GetClientRect(w, &rc);
    const UINT dpi = ui::windowDpi(w);
    layoutWindow(w);

    ui::DoubleBuffer buf(paintDc, rc);
    HDC dc = buf.dc();

    Gdiplus::Graphics gr(dc);
    ui::initGraphics(gr);

    ui::fillCanvasWash(gr, buf.boundsF(), clr::CanvasTop, clr::CanvasBg);

    // === Header Row ===
    {
        const int badgeSz = ui::px(30, dpi);
        const int by = g.headerRect.top + ((g.headerRect.bottom - g.headerRect.top) - badgeSz) / 2;
        Gdiplus::RectF ib(static_cast<float>(g.headerRect.left), static_cast<float>(by),
                          static_cast<float>(badgeSz), static_cast<float>(badgeSz));
        ui::drawIconBadge(gr, ib, ui::pxf(8.0f, dpi), clr::OrangeBadge, ui::Icon::History, clr::OrangeIcon, 0.58f);

        int x = g.headerRect.left + badgeSz + ui::px(10, dpi);
        int titleW = ui::measureTextWidth(dc, L"识字历史", dpi, 17, FW_BOLD);
        RECT tr{x, g.headerRect.top, x + titleW + ui::px(4, dpi), g.headerRect.bottom};
        ui::drawText(dc, tr, L"识字历史", dpi, 17, FW_BOLD, clr::TextPrimary);
        x = tr.right + ui::px(8, dpi);

        std::wstring cntStr = std::to_wstring(g.entries.size()) + L" 条";
        int cntW = ui::measureTextWidth(dc, cntStr.c_str(), dpi, 11, FW_SEMIBOLD) + ui::px(16, dpi);
        const int pillH = ui::px(22, dpi);
        const int pillY = g.headerRect.top + ((g.headerRect.bottom - g.headerRect.top) - pillH) / 2;
        RECT cntRc{x, pillY, x + cntW, pillY + pillH};
        ui::fillRoundedRect(gr, ui::toRectF(cntRc), pillH * 0.5f, ui::gpColor(clr::CardBg));
        ui::strokeRoundedRect(gr, ui::toRectF(cntRc), pillH * 0.5f, ui::gpColor(clr::CardBorder), 1.0f);
        ui::drawText(dc, cntRc, cntStr.c_str(), dpi, 11, FW_SEMIBOLD, clr::TextSecondary,
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x = cntRc.right + ui::px(8, dpi);

        if (!g.toast.empty() && x + ui::px(60, dpi) < g.statusPillRect.left) {
            int tw = ui::measureTextWidth(dc, g.toast.c_str(), dpi, 11, FW_SEMIBOLD) + ui::px(18, dpi);
            RECT toastRc{x, pillY, (std::min)(static_cast<int>(g.statusPillRect.left) - ui::px(8, dpi), x + tw), pillY + pillH};
            ui::fillRoundedRect(gr, ui::toRectF(toastRc), pillH * 0.5f, ui::gpColor(RGB(0xE8, 0xF8, 0xEE)));
            ui::drawText(dc, toastRc, g.toast.c_str(), dpi, 11, FW_SEMIBOLD, clr::Success,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        // Recording status toggle pill
        {
            Gdiplus::RectF sr = ui::toRectF(g.statusPillRect);
            const float rad = sr.Height * 0.5f;
            const bool hov = (g.hoverTopBtn == 1);
            COLORREF fill = g.enabled
                ? (hov ? RGB(0xDC, 0xF5, 0xE5) : RGB(0xE8, 0xF8, 0xEE))
                : (hov ? clr::ControlHover : clr::CardBg);
            COLORREF border = g.enabled ? RGB(0xA6, 0xE3, 0xBE) : clr::CardBorderStrong;
            ui::fillRoundedRect(gr, sr, rad, ui::gpColor(fill));
            ui::strokeRoundedRect(gr, sr, rad, ui::gpColor(border), 1.0f);

            const float dotD = ui::pxf(7.0f, dpi);
            Gdiplus::SolidBrush dotBr(ui::gpColor(g.enabled ? clr::Success : clr::TextMuted));
            gr.FillEllipse(&dotBr, sr.X + ui::pxf(11.0f, dpi), sr.Y + (sr.Height - dotD) * 0.5f, dotD, dotD);

            RECT strRc{g.statusPillRect.left + ui::px(22, dpi), g.statusPillRect.top,
                       g.statusPillRect.right - ui::px(8, dpi), g.statusPillRect.bottom};
            ui::drawText(dc, strRc, g.enabled ? L"记录已开启" : L"记录已关闭", dpi, 11, FW_SEMIBOLD,
                         g.enabled ? clr::Success : clr::TextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        // Clear all button
        ui::ButtonState cst{};
        cst.hovered = (g.hoverTopBtn == 2);
        cst.pressed = (g.pressedTopBtn == 2);
        cst.disabled = g.entries.empty();
        ui::drawButton(gr, ui::toRectF(g.clearAllRect), dpi, L"清空",
                       ui::ButtonStyle::Secondary, cst, ui::Icon::Trash, ui::pxf(15.0f, dpi));
    }

    // === Search White Capsule + Segmented Filter ===
    {
        Gdiplus::RectF sp = ui::toRectF(g.searchPillRect);
        const float spRad = sp.Height * 0.5f;
        ui::drawSoftShadow(gr, sp, spRad, 0.8f, 10);
        ui::drawInputFrame(gr, sp, spRad, g.searchFocused, g.searchHover, clr::CardBg, clr::CardBorder);

        const float icoSz = ui::pxf(15.0f, dpi);
        Gdiplus::RectF sir(sp.X + ui::pxf(12.0f, dpi), sp.Y + (sp.Height - icoSz) * 0.5f, icoSz, icoSz);
        ui::drawIcon(gr, ui::Icon::Search, sir, ui::gpColor(g.searchFocused ? clr::Accent : clr::TextMuted));

        if (!g.query.empty()) {
            Gdiplus::RectF cr = ui::toRectF(g.searchClearRect);
            if (g.hoverTopBtn == 3) {
                ui::fillRoundedRect(gr, cr, cr.Width * 0.5f, ui::gpColor(clr::ControlBg));
            }
            Gdiplus::RectF cir = cr;
            cir.Inflate(-ui::pxf(5.0f, dpi), -ui::pxf(5.0f, dpi));
            ui::drawIcon(gr, ui::Icon::Close, cir,
                         ui::gpColor(g.hoverTopBtn == 3 ? clr::TextPrimary : clr::TextMuted));
        }

        static const wchar_t* const kTabs[2] = {L"全部", L"收藏"};
        ui::drawSegmented(gr, ui::toRectF(g.segRect), dpi, kTabs, 2, g.filterTab, g.hoverSeg);
    }

    // === Card List or Empty State ===
    if (g.filtered.empty()) {
        const int ew = (std::min)(ui::px(380, dpi), static_cast<int>(g.listViewport.right - g.listViewport.left) - ui::px(24, dpi));
        const int eh = (!g.enabled && g.entries.empty()) ? ui::px(212, dpi) : ui::px(176, dpi);
        const int cx = (g.listViewport.left + g.listViewport.right) / 2;
        const int cy = (g.listViewport.top + g.listViewport.bottom) / 2;
        RECT ec{cx - ew / 2, cy - eh / 2, cx + ew / 2, cy + eh / 2};

        ui::drawCard(gr, ui::toRectF(ec), ui::pxf(16.0f, dpi), clr::CardBg, clr::CardBorder, true, 1.0f);

        const bool isOff = (!g.enabled && g.entries.empty());
        const bool isEmptyAll = (g.enabled && g.entries.empty());

        const int ibSz = ui::px(48, dpi);
        Gdiplus::RectF ib(static_cast<float>(cx - ibSz / 2), static_cast<float>(ec.top + ui::px(24, dpi)),
                          static_cast<float>(ibSz), static_cast<float>(ibSz));
        if (isOff) {
            ui::drawIconBadge(gr, ib, ui::pxf(13.0f, dpi), clr::OrangeBadge, ui::Icon::History, clr::OrangeIcon, 0.56f);
        } else if (isEmptyAll) {
            ui::drawIconBadge(gr, ib, ui::pxf(13.0f, dpi), clr::BlueBadge, ui::Icon::Ocr, clr::BlueIcon, 0.56f);
        } else {
            ui::drawIconBadge(gr, ib, ui::pxf(13.0f, dpi), clr::ControlBg, ui::Icon::Search, clr::TextSecondary, 0.56f);
        }

        const wchar_t* head = isOff ? L"识字历史默认关闭"
                            : isEmptyAll ? L"暂无识字记录"
                            : L"没有匹配的历史记录";
        const wchar_t* desc = isOff ? L"开启后仅保存本次运行内的识字文本\n关闭或退出应用时自动清空"
                            : isEmptyAll ? L"使用「截图识字」后，识别到的文本\n会自动归档在这里方便检索与复用"
                            : L"尝试更换搜索关键词或切换回「全部」";

        RECT t1{ec.left + ui::px(20, dpi), ec.top + ui::px(82, dpi), ec.right - ui::px(20, dpi), ec.top + ui::px(106, dpi)};
        ui::drawText(dc, t1, head, dpi, 15, FW_BOLD, clr::TextPrimary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        RECT t2{ec.left + ui::px(22, dpi), t1.bottom + ui::px(6, dpi), ec.right - ui::px(22, dpi), t1.bottom + ui::px(46, dpi)};
        ui::drawText(dc, t2, desc, dpi, 12, FW_NORMAL, clr::TextSecondary, DT_CENTER | DT_WORDBREAK);

        if (isOff) {
            g.emptyEnableRect = RECT{cx - ui::px(68, dpi), ec.bottom - ui::px(48, dpi),
                                     cx + ui::px(68, dpi), ec.bottom - ui::px(14, dpi)};
            ui::ButtonState bst{};
            bst.hovered = (g.hoverTopBtn == 4);
            bst.pressed = (g.pressedTopBtn == 4);
            ui::drawButton(gr, ui::toRectF(g.emptyEnableRect), dpi, L"开启本次记录",
                           ui::ButtonStyle::Primary, bst, ui::Icon::None, -1.0f);
        }
    } else {
        Gdiplus::GraphicsState clipSt = gr.Save();
        gr.SetClip(ui::toRectF(g.listViewport));
        HRGN rgn = CreateRectRgnIndirect(&g.listViewport);
        SelectClipRgn(dc, rgn);

        const float cardRad = ui::pxf(12.0f, dpi);
        const int n = static_cast<int>(g.filtered.size());
        for (int vi = 0; vi < n; ++vi) {
            RECT cardRc{}, starRc{}, copyRc{}, transRc{};
            getCardRects(vi, dpi, cardRc, starRc, copyRc, transRc);
            if (cardRc.bottom < g.listViewport.top || cardRc.top > g.listViewport.bottom) continue;

            const Entry& e = g.entries[g.filtered[vi]];
            const bool isHov = (vi == g.hoverCard);
            Gdiplus::RectF cf = ui::toRectF(cardRc);

            ui::drawCard(gr, cf, cardRad,
                         isHov ? clr::CardHover : clr::CardBg,
                         isHov ? clr::CardBorderHover : clr::CardBorder,
                         true, isHov ? 1.25f : 1.0f);

            // Warm amber accent bar on left edge for favorites
            if (e.favorite) {
                Gdiplus::RectF bar(cf.X + ui::pxf(4.0f, dpi), cf.Y + ui::pxf(14.0f, dpi),
                                   ui::pxf(3.5f, dpi), cf.Height - ui::pxf(28.0f, dpi));
                ui::fillRoundedRect(gr, bar, ui::pxf(2.0f, dpi), ui::gpColor(RGB(0xF5, 0x9E, 0x0B)));
            }

            // Left text column
            const int textL = cardRc.left + ui::px(16, dpi);
            const int textR = starRc.left - ui::px(14, dpi);

            // Top metadata row: timestamp + char count + favorite tag
            {
                int mx = textL;
                const int my = cardRc.top + ui::px(10, dpi);
                const int mh = ui::px(18, dpi);
                int tw = ui::measureTextWidth(dc, e.stamp.c_str(), dpi, 11, FW_MEDIUM);
                RECT timeRc{mx, my, mx + tw + ui::px(4, dpi), my + mh};
                ui::drawText(dc, timeRc, e.stamp.c_str(), dpi, 11, FW_MEDIUM, clr::TextMuted);
                mx = timeRc.right + ui::px(8, dpi);

                std::wstring lenStr = std::to_wstring(e.text.size()) + L" 字";
                int lw = ui::measureTextWidth(dc, lenStr.c_str(), dpi, 10, FW_MEDIUM) + ui::px(12, dpi);
                RECT lenRc{mx, my + ui::px(1, dpi), mx + lw, my + mh - ui::px(1, dpi)};
                ui::fillRoundedRect(gr, ui::toRectF(lenRc), ui::pxf(7.0f, dpi), ui::gpColor(clr::ControlBg));
                ui::drawText(dc, lenRc, lenStr.c_str(), dpi, 10, FW_MEDIUM, clr::TextSecondary,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                mx = lenRc.right + ui::px(6, dpi);

                if (e.favorite) {
                    const int fw = ui::px(42, dpi);
                    RECT favRc{mx, my + ui::px(1, dpi), mx + fw, my + mh - ui::px(1, dpi)};
                    ui::fillRoundedRect(gr, ui::toRectF(favRc), ui::pxf(7.0f, dpi), ui::gpColor(RGB(0xFE, 0xF3, 0xC7)));
                    ui::drawText(dc, favRc, L"已收藏", dpi, 10, FW_SEMIBOLD, RGB(0xD9, 0x77, 0x06),
                                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
            }

            // Multi-line summary (2 lines with ellipsis)
            std::wstring preview = summarize(e.text);
            RECT bodyRc{textL, cardRc.top + ui::px(33, dpi), textR, cardRc.bottom - ui::px(10, dpi)};
            ui::drawText(dc, bodyRc, preview.c_str(), dpi, 13, FW_NORMAL, clr::TextPrimary,
                         DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);

            // Right action icon buttons: Star / Copy / Translate
            drawActionIconBtn(gr, starRc, dpi,
                              e.favorite ? ui::Icon::StarFilled : ui::Icon::Star,
                              e.favorite,
                              isHov && g.hoverCardBtn == 1,
                              g.pressedCard == vi && g.pressedCardBtn == 1,
                              RGB(0xF5, 0x9E, 0x0B), RGB(0xFE, 0xF3, 0xC7), RGB(0xD9, 0x77, 0x06));

            drawActionIconBtn(gr, copyRc, dpi,
                              ui::Icon::Copy,
                              false,
                              isHov && g.hoverCardBtn == 2,
                              g.pressedCard == vi && g.pressedCardBtn == 2,
                              clr::Accent, clr::AccentSoft, clr::TextPrimary);

            drawActionIconBtn(gr, transRc, dpi,
                              ui::Icon::Translate,
                              false,
                              isHov && g.hoverCardBtn == 3,
                              g.pressedCard == vi && g.pressedCardBtn == 3,
                              clr::Accent, clr::AccentSoft, clr::Accent);
        }

        // Slim overlay scrollbar
        const int step = cardHeightPx(dpi) + cardGapPx(dpi);
        const int contentH = n * step - cardGapPx(dpi);
        const int viewH = g.listViewport.bottom - g.listViewport.top;
        if (contentH > viewH && viewH > 0) {
            float ratio = static_cast<float>(viewH) / static_cast<float>(contentH);
            float thumbH = (std::max)(ui::pxf(28.0f, dpi), viewH * ratio);
            float maxScroll = static_cast<float>(contentH - viewH);
            float ty = g.listViewport.top + (viewH - thumbH) * (g.scrollY / maxScroll);
            float bw = ui::pxf(4.5f, dpi);
            Gdiplus::RectF bar(g.listViewport.right - bw, ty, bw, thumbH);
            ui::fillRoundedRect(gr, bar, bw * 0.5f, Gdiplus::Color(110, 100, 116, 139));
        }

        SelectClipRgn(dc, nullptr);
        DeleteObject(rgn);
        gr.Restore(clipSt);
    }

    buf.present();
    EndPaint(w, &ps);
}

void hitTest(POINT pt, UINT dpi, int& outSeg, int& outTopBtn, bool& outSearchHov, int& outCard, int& outCardBtn) {
    outSeg = ui::hitTestSegmented(g.segRect, 2, pt);
    outTopBtn = 0;
    outSearchHov = PtInRect(&g.searchPillRect, pt) != FALSE;
    outCard = -1;
    outCardBtn = 0;

    if (PtInRect(&g.statusPillRect, pt)) { outTopBtn = 1; return; }
    if (!g.entries.empty() && PtInRect(&g.clearAllRect, pt)) { outTopBtn = 2; return; }
    if (!g.query.empty() && PtInRect(&g.searchClearRect, pt)) { outTopBtn = 3; return; }
    if (!g.enabled && g.entries.empty() && PtInRect(&g.emptyEnableRect, pt)) { outTopBtn = 4; return; }

    if (PtInRect(&g.listViewport, pt)) {
        for (int vi = 0; vi < static_cast<int>(g.filtered.size()); ++vi) {
            RECT cardRc{}, starRc{}, copyRc{}, transRc{};
            getCardRects(vi, dpi, cardRc, starRc, copyRc, transRc);
            if (PtInRect(&cardRc, pt)) {
                outCard = vi;
                if (PtInRect(&starRc, pt)) outCardBtn = 1;
                else if (PtInRect(&copyRc, pt)) outCardBtn = 2;
                else if (PtInRect(&transRc, pt)) outCardBtn = 3;
                return;
            }
        }
    }
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        ui::applyModernWindow(w, clr::CanvasTop, true);
        UINT dpi = ui::windowDpi(w);
        g.searchEdit = ui::createFlatEdit(w, kSearchEditId, 0, L"");
        g.editFont.reset(ui::createFont(dpi, 13, FW_NORMAL));
        SendMessageW(g.searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g.editFont.handle), FALSE);
        SendMessageW(g.searchEdit, EM_SETLIMITTEXT, 200, 0);
        SendMessageW(g.searchEdit, kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM>(L"搜索识字内容…"));
        layoutWindow(w);
        rebuildFilter();
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, clr::TextPrimary);
        SetBkColor(dc, clr::CardBg);
        return reinterpret_cast<LRESULT>(ui::whiteBrush());
    }

    case WM_SIZE:
        layoutWindow(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(w, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        [[fallthrough]];
    }
    case ui::fontChangedMessage: {
        ui::FontGuard font(ui::windowDpi(w), 13);
        if (g.searchEdit) SendMessageW(g.searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(font.handle), TRUE);
        g.editFont = std::move(font);
        layoutWindow(w);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        UINT dpi = ui::windowDpi(w);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {ui::px(540, dpi), ui::px(380, dpi)};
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
        g.scrollY -= MulDiv(delta, ui::px(42, dpi), WHEEL_DELTA);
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
        int seg, tb, ci, cb;
        bool sh;
        hitTest(pt, ui::windowDpi(w), seg, tb, sh, ci, cb);
        if (seg != g.hoverSeg || tb != g.hoverTopBtn || sh != g.searchHover ||
            ci != g.hoverCard || cb != g.hoverCardBtn) {
            g.hoverSeg = seg;
            g.hoverTopBtn = tb;
            g.searchHover = sh;
            g.hoverCard = ci;
            g.hoverCardBtn = cb;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g.trackingMouse = false;
        g.hoverSeg = -1;
        g.hoverTopBtn = 0;
        g.searchHover = false;
        g.hoverCard = -1;
        g.hoverCardBtn = 0;
        InvalidateRect(w, nullptr, FALSE);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(w, &pt);
            int seg, tb, ci, cb;
            bool sh;
            hitTest(pt, ui::windowDpi(w), seg, tb, sh, ci, cb);
            bool hand = (seg >= 0 || tb > 0 || cb > 0);
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : (sh ? IDC_IBEAM : IDC_ARROW)));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int seg, tb, ci, cb;
        bool sh;
        hitTest(pt, ui::windowDpi(w), seg, tb, sh, ci, cb);

        if (seg >= 0) {
            if (g.filterTab != seg) {
                g.filterTab = seg;
                g.scrollY = 0;
                refresh();
            }
            return 0;
        }
        if (tb > 0) {
            g.pressedTopBtn = tb;
            SetCapture(w);
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (sh && g.searchEdit) {
            SetFocus(g.searchEdit);
            return 0;
        }
        if (ci >= 0 && cb > 0) {
            g.pressedCard = ci;
            g.pressedCardBtn = cb;
            SetCapture(w);
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        SetFocus(w);
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int seg, tb, ci, cb;
        bool sh;
        hitTest(pt, ui::windowDpi(w), seg, tb, sh, ci, cb);

        if (g.pressedTopBtn) {
            int pressed = g.pressedTopBtn;
            g.pressedTopBtn = 0;
            ReleaseCapture();
            if (tb == pressed) {
                if (tb == 1 || tb == 4) {
                    g.enabled = !g.enabled;
                    if (!g.enabled) g.entries.clear();
                    refresh();
                } else if (tb == 2) {
                    g.entries.clear();
                    g.scrollY = 0;
                    refresh();
                } else if (tb == 3 && g.searchEdit) {
                    SetWindowTextW(g.searchEdit, L"");
                    SetFocus(g.searchEdit);
                }
            }
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }

        if (g.pressedCard >= 0) {
            int pc = g.pressedCard;
            int pb = g.pressedCardBtn;
            g.pressedCard = -1;
            g.pressedCardBtn = 0;
            ReleaseCapture();
            if (ci == pc && cb == pb && ci < static_cast<int>(g.filtered.size())) {
                int idx = g.filtered[ci];
                if (pb == 1) {
                    g.entries[idx].favorite = !g.entries[idx].favorite;
                    refresh();
                } else if (pb == 2) {
                    if (copyTextToClipboard(w, g.entries[idx].text)) showToast(L"已复制到剪贴板");
                } else if (pb == 3) {
                    showTranslation(GetWindow(w, GW_OWNER), g.entries[idx].text.c_str());
                }
            }
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int seg, tb, ci, cb;
        bool sh;
        hitTest(pt, ui::windowDpi(w), seg, tb, sh, ci, cb);
        if (ci >= 0 && cb == 0 && ci < static_cast<int>(g.filtered.size())) {
            showTranslation(GetWindow(w, GW_OWNER), g.entries[g.filtered[ci]].text.c_str());
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == kSearchEditId) {
            if (code == EN_CHANGE && g.searchEdit) {
                int len = GetWindowTextLengthW(g.searchEdit);
                std::wstring val(static_cast<size_t>(len) + 1, 0);
                val.resize(static_cast<size_t>(GetWindowTextW(g.searchEdit, val.data(), len + 1)));
                g.query = std::move(val);
                g.scrollY = 0;
                refresh();
            } else if (code == EN_SETFOCUS) {
                g.searchFocused = true;
                InvalidateRect(w, nullptr, FALSE);
            } else if (code == EN_KILLFOCUS) {
                g.searchFocused = false;
                InvalidateRect(w, nullptr, FALSE);
            }
            return 0;
        }
        if (id == 3) {
            g.entries.clear();
            refresh();
        }
        return 0;
    }

    case WM_PAINT:
        paint(w);
        return 0;

    case WM_CLOSE:
        DestroyWindow(w);
        return 0;

    case WM_NCDESTROY:
        KillTimer(w, kToastTimer);
        if (g.win == w) {
            g.win = nullptr;
            g.searchEdit = nullptr;
            g.editFont.reset();
            g.query.clear();
            g.toast.clear();
            g.trackingMouse = false;
            g.searchFocused = false;
            g.pressedTopBtn = 0;
            g.pressedCard = -1;
        }
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace

bool historyEnabled() { return g.enabled; }

void historyRecord(const wchar_t* text) {
    if (!g.enabled || !text || !*text) return;
    g.entries.insert(g.entries.begin(), Entry{text, nowTime(), false});
    if (g.entries.size() > 100) g.entries.pop_back();
    refresh();
}

void historySetEnabled(bool value) {
    g.enabled = value;
    if (!g.enabled) g.entries.clear();
    refresh();
}

void showHistory(HWND owner) {
    if (g.win) {
        ShowWindow(g.win, SW_SHOWNORMAL);
        SetForegroundWindow(g.win);
        return;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    c.lpszClassName = L"BloodSnap.History";
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = nullptr;
    c.style = CS_DBLCLKS;
    RegisterClassW(&c);

    UINT dpi = ui::windowDpi(owner);
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT r{0, 0, ui::px(bsui::historyWidth, dpi), ui::px(bsui::historyHeight, dpi)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    g.win = CreateWindowW(c.lpszClassName, L"BloodSnap · 识字历史", style | WS_VISIBLE,
                          CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                          owner, nullptr, inst, nullptr);
    refresh();
}
