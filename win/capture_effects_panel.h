#pragma once
// Included by capture_effects.h after Effects. A child rather than a popup
// keeps the full-screen capture editor active while editing a watermark.
#include <windowsx.h>
#include <commctrl.h>
#include <new>

namespace captureEffects::detail {

inline constexpr int panelId = 0x4658;

struct Panel {
    Effects& fx;
    int slot;
    UINT dpi;
    HWND window = nullptr, input = nullptr;
    WNDPROC editProc = nullptr;
    ui::FontGuard font;
    HBRUSH brush = nullptr;
    bool darkMode = false, composing = false, updating = false;
    int hover = 0, drag = 0;

    Panel(Effects& effects, int kind, UINT density) : fx(effects), slot(kind), dpi(density) {}
    ~Panel() { if (brush) DeleteObject(brush); }
    int px(int v) const { return ui::px(v, dpi); }
    int width() const { return slot == 0 ? 178 : 236; }
    int height() const { return slot == 0 ? 36 : slot == 1 ? 108 : 98; }
    Gdiplus::RectF well() const {
        return slot == 0 ? Gdiplus::RectF(123, 6, 48, 24) : Gdiplus::RectF(8, slot == 1 ? 34 : 67, 220, 24);
    }
    float trackX() const { return slot == 0 ? 14.f : 68.f; }
    float trackW() const { return slot == 0 ? 96.f : 112.f; }
    float trackY(int row) const { return slot == 0 ? 18.f : row == 1 ? 72.f : 94.f; }
    double value(int row) const {
        return slot == 0 ? fx.radiusRatio : row == 1 ? (fx.sizeLevel - 1) / 99. : (fx.opacity - .15) / .85;
    }
    int hit(float x, float y) const {
        if (well().Contains(x, y)) return 3;
        if (slot == 3) {
            if (x < 8 || x >= 228) return 0;
            if (y >= 5 && y <= 33) return 10 + int((x - 8) / 37);
            if (y >= 37 && y <= 62) return 20 + int((x - 8) / 55);
            return 0;
        }
        if (slot == 1 && y >= 6 && y <= 30) {
            if (x >= 165 && x < 228) return 4;
            if (x >= 8 && x < 158) return 5 + int((x - 8) / 50);
        }
        if (x >= trackX() - 8 && x <= trackX() + trackW() + 8) {
            if (std::abs(y - trackY(1)) <= 10) return 1;
            if (slot == 1 && std::abs(y - trackY(2)) <= 10) return 2;
        }
        return 0;
    }
    void sync() {
        if (slot == 0) {
            updating = true;
            SetWindowTextW(input, std::to_wstring(std::lround(fx.radiusRatio * 100)).c_str());
            updating = false;
        }
        InvalidateRect(window, nullptr, FALSE);
    }
    void publish() {
        ++fx.revision;
        InvalidateRect(window, nullptr, FALSE);
        InvalidateRect(GetParent(window), nullptr, FALSE);
    }
    void adjust(int row, double ratio) {
        ratio = std::clamp(ratio, 0., 1.);
        if (slot == 0) {
            fx.radiusRatio = ratio;
            sync();
        } else {
            if (!fx.mark) fx.mark = fx.preferredMark;
            if (row == 1) fx.sizeLevel = 1 + int(std::lround(ratio * 99));
            else fx.opacity = .15 + .85 * ratio;
        }
        publish();
    }
    void edit() {
        wchar_t buf[257]{};
        GetWindowTextW(input, buf, 257);
        if (slot == 0) {
            wchar_t* end = nullptr;
            long n = std::wcstol(buf, &end, 10);
            if (!*end) fx.radiusRatio = std::clamp(n / 100., 0., 1.);
            if (*end || n < 0 || n > 100) sync();
        } else if (slot == 1) {
            fx.text = buf;
            if (!fx.mark && *buf) fx.mark = fx.preferredMark;
        } else fx.caption = buf;
        publish();
    }
    void click(int target, float x) {
        if (target == 3) { SetFocus(input); return; }
        SetFocus(GetParent(window));
        if (target == 1 || target == 2) {
            drag = target;
            SetCapture(window);
            adjust(target, (x - trackX()) / trackW());
            return;
        }
        if (target >= 20) {
            fx.aspect = target - 20;
            if (!fx.backdrop) fx.backdrop = 1;
        } else if (target >= 10) fx.backdrop = target - 10;
        else if (target >= 5) {
            fx.mark = target - 5;
            if (fx.mark) fx.preferredMark = fx.mark;
        } else if (target == 4) {
            fx.date = !fx.date;
            if (fx.date && !fx.mark) fx.mark = fx.preferredMark;
        } else return;
        publish();
    }

    void paint(HDC dc) const {
        using namespace Gdiplus;
        ui::DoubleBuffer buffer(dc, px(width()), px(height()));
        Graphics g(buffer.dc());
        ui::initGraphics(g, true);
        const float scale = dpi / 96.f;
        g.ScaleTransform(scale, scale);
        const Color primary(darkMode ? 0xfff2f5fa : 0xff141923), secondary(darkMode ? 0xffc7cedc : 0xff515b6d);
        const Color accent(darkMode ? 0xff4a96ff : 0xff0c6ef3), selected(darkMode ? 0xffabcfff : 0xff095dd5);
        const Color track(darkMode ? 0xff333844 : 0xffedeff4);
        auto label = [&](RectF r, const wchar_t* s, Color color, bool bold = false) {
            ui::drawTextGdip(g, r, s, 96, 11.5f, bold, color, StringAlignmentCenter, StringAlignmentCenter, nullptr, false);
        };
        RectF frame(0, 0, float(width()), float(height()));
        LinearGradientBrush wash(PointF(0, 0), PointF(0, frame.Height), Color(darkMode ? 0xff252932 : 0xffffffff),
                                 Color(darkMode ? 0xff1a1d25 : 0xfff4f7fa));
        g.FillRectangle(&wash, frame);
        ui::strokeRoundedRect(g, frame, 9, Color(darkMode ? 0x40ffffff : 0x40141f38));
        ui::fillRoundedRect(g, well(), 6, Color(darkMode ? 0xff11141a : 0xffedeff4));
        if (GetFocus() == input || hover == 3) ui::strokeRoundedRect(g, well(), 6, accent);
        if (slot == 0) label({151, 6, 18, 24}, L"%", primary);
        if (slot == 3) {
            for (int i = 0; i < 6; ++i) {
                RectF swatch(9.f + 37 * i, 8, 32, 22);
                if (i) {
                    const Pixel* stops = gradients[i - 1];
                    Color colors[] = {Color(0xff000000 | stops[0]), Color(0xff000000 | stops[1]), Color(0xff000000 | stops[2])};
                    REAL positions[] = {0, .5f, 1};
                    LinearGradientBrush gradient(PointF(swatch.X, 8), PointF(swatch.GetRight(), 30), colors[0], colors[2]);
                    gradient.SetInterpolationColors(colors, positions, 3);
                    GraphicsPath path;
                    ui::roundedRectPath(path, swatch, 5);
                    g.FillPath(&gradient, &path);
                } else label(swatch, L"关", primary);
                swatch.Inflate(2, 2);
                if (fx.backdrop == i || hover == 10 + i) ui::strokeRoundedRect(g, swatch, 7, accent, fx.backdrop == i ? 2 : 1);
            }
            const wchar_t* aspects[] = {L"自动", L"16:9", L"4:3", L"1:1"};
            for (int i = 0; i < 4; ++i) {
                RectF r(8.f + 55 * i, 37, 54, 24);
                if (fx.aspect == i || hover == 20 + i)
                    ui::fillRoundedRect(g, r, 5, Color(fx.aspect == i ? 44 : 22, accent.GetR(), accent.GetG(), accent.GetB()));
                label(r, aspects[i], fx.aspect == i ? selected : secondary);
            }
            return;
        }
        if (slot == 1) {
            ui::fillRoundedRect(g, {8, 6, 150, 24}, 6, track);
            const wchar_t* styles[] = {L"关", L"角标", L"平铺"};
            for (int i = 0; i < 3; ++i) {
                RectF r(10.f + 50 * i, 8, 46, 20);
                if (fx.mark == i) ui::fillRoundedRect(g, r, 5, Color(darkMode ? 0xff464e5e : 0xffffffff));
                else if (hover == 5 + i) ui::fillRoundedRect(g, r, 5, Color(25, 128, 128, 128));
                label(r, styles[i], fx.mark == i ? selected : secondary, fx.mark == i);
            }
            if (fx.date) {
                ui::fillRoundedRect(g, {169, 11, 14, 14}, 4, accent);
                Pen check(Color(255, 255, 255), 1.6f);
                PointF points[] = {{172, 18}, {175, 21}, {180, 15}};
                g.DrawLines(&check, points, 3);
            } else ui::strokeRoundedRect(g, {169, 11, 14, 14}, 4, hover == 4 ? accent : secondary);
            label({185, 6, 43, 24}, L"加日期", hover == 4 ? selected : primary);
        }
        for (int row = 1; row <= (slot == 0 ? 1 : 2); ++row) {
            const float x = trackX(), w = trackW(), y = trackY(row), fill = float(value(row)) * w;
            ui::fillRoundedRect(g, {x, y - 2, w, 4}, 2, Color(darkMode ? 0xff454c59 : 0xffd7dfe9));
            if (fill > 1) ui::fillRoundedRect(g, {x, y - 2, fill, 4}, 2, accent);
            const float radius = drag == row || hover == row ? 7 : 6;
            RectF thumb(x + fill - radius, y - radius, radius * 2, radius * 2);
            ui::fillRoundedRect(g, thumb, radius, Color(255, 255, 255));
            ui::strokeRoundedRect(g, thumb, radius, drag == row ? accent : Color(65, 18, 25, 52));
            if (slot == 1) {
                label({6, y - 10, 56, 20}, row == 1 ? L"文字大小" : L"不透明度", secondary);
                const auto s = row == 1 ? std::to_wstring(fx.sizeLevel) : std::to_wstring(std::lround(fx.opacity * 100)) + L"%";
                label({188, y - 10, 40, 20}, s.c_str(), drag == row ? accent : primary);
            }
        }
    }

    static Panel* get(HWND w) { return reinterpret_cast<Panel*>(GetWindowLongPtrW(w, GWLP_USERDATA)); }
    static LRESULT CALLBACK editMessage(HWND w, UINT msg, WPARAM key, LPARAM data) {
        HWND parent = GetParent(w);
        auto* p = get(parent);
        if (msg == WM_IME_STARTCOMPOSITION) p->composing = true;
        if (msg == WM_IME_ENDCOMPOSITION) p->composing = false;
        if (!p->composing && (key == VK_ESCAPE || key == VK_RETURN)) {
            if (msg == WM_KEYDOWN) { PostMessageW(parent, WM_CLOSE, 0, 0); return 0; }
            if (msg == WM_CHAR) return 0;
        }
        return CallWindowProcW(p->editProc, w, msg, key, data);
    }
    bool create() {
        DWORD light = 1, bytes = sizeof(light);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes) == ERROR_SUCCESS) darkMode = !light;
        font = ui::FontGuard(dpi, 12, FW_MEDIUM);
        brush = CreateSolidBrush(darkMode ? RGB(17, 20, 26) : RGB(237, 239, 244));
        const auto r = well();
        const bool corner = slot == 0;
        input = CreateWindowExW(0, L"EDIT", corner ? L"" : slot == 1 ? fx.text.c_str() : fx.caption.c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | (corner ? ES_NUMBER | ES_CENTER : ES_LEFT),
            px(int(r.X) + (corner ? 3 : 6)), px(int(r.Y) + 3), px(corner ? 27 : 208), px(18),
            window, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!input) return false;
        editProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(input, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(editMessage)));
        SendMessageW(input, WM_SETFONT, reinterpret_cast<WPARAM>(font.handle), FALSE);
        SendMessageW(input, EM_SETLIMITTEXT, corner ? 3 : 256, 0);
        if (!corner) SendMessageW(input, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(
            slot == 1 ? L"输入水印文字（默认 BloodSnap）" : L"右下角水印（可选）"));
        sync();
        return true;
    }
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM key, LPARAM data) {
        Panel* p = get(w);
        if (msg == WM_NCCREATE) {
            auto* init = static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams);
            p = new (std::nothrow) Panel(init->fx, init->slot, init->dpi);
            if (!p) return FALSE;
            p->window = w;
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
        }
        if (!p) return DefWindowProcW(w, msg, key, data);
        switch (msg) {
        case WM_CREATE: return p->create() ? 0 : -1;
        case WM_NCDESTROY:
            SetWindowLongPtrW(w, GWLP_USERDATA, 0);
            delete p;
            break;
        case WM_CLOSE: p->fx.dismiss(GetParent(w)); return 0;
        case WM_COMMAND:
            if (p->input && reinterpret_cast<HWND>(data) == p->input) {
                if (HIWORD(key) == EN_CHANGE && !p->updating) p->edit();
                if (HIWORD(key) == EN_KILLFOCUS || HIWORD(key) == EN_SETFOCUS) p->sync();
            }
            return 0;
        case WM_CTLCOLOREDIT: {
            auto dc = reinterpret_cast<HDC>(key);
            SetTextColor(dc, p->darkMode ? RGB(242, 245, 250) : RGB(20, 25, 35));
            SetBkColor(dc, p->darkMode ? RGB(17, 20, 26) : RGB(237, 239, 244));
            return reinterpret_cast<LRESULT>(p->brush);
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            p->paint(BeginPaint(w, &ps));
            EndPaint(w, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN: case WM_MOUSEMOVE: case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
            if (msg == WM_MOUSEWHEEL) {
                ScreenToClient(w, &pt);
                RECT bounds{};
                GetClientRect(w, &bounds);
                if (!PtInRect(&bounds, pt)) return DefWindowProcW(w, msg, key, data);
            }
            float x = pt.x * 96.f / p->dpi, y = pt.y * 96.f / p->dpi;
            int target = p->hit(x, y);
            if (msg == WM_LBUTTONDOWN) p->click(target, x);
            else if (msg == WM_MOUSEWHEEL) {
                if (target == 1 || target == 2) {
                    double steps = GET_WHEEL_DELTA_WPARAM(key) / double(WHEEL_DELTA);
                    p->adjust(target, p->value(target) + steps / (p->slot == 0 ? 100. : target == 1 ? 99. : 85.));
                }
            } else if (p->drag) p->adjust(p->drag, (x - p->trackX()) / p->trackW());
            else if (p->hover != target) {
                p->hover = target;
                TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, w, 0};
                TrackMouseEvent(&event);
                InvalidateRect(w, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: if (GetCapture() == w) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: p->drag = 0; InvalidateRect(w, nullptr, FALSE); return 0;
        case WM_MOUSELEAVE: p->hover = 0; InvalidateRect(w, nullptr, FALSE); return 0;
        }
        return DefWindowProcW(w, msg, key, data);
    }

    void show(HWND owner, RECT anchor) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"BloodSnapCaptureEffects";
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        HMONITOR display = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(display, &monitor)) return;
        // The owning window spans the virtual desktop. Its DPI can differ
        // from that of the monitor holding the side buttons.
        if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            using Query = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
            auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
            UINT x = 0, y = 0;
            if (query && SUCCEEDED(query(display, 0, &x, &y)) && x) dpi = x;
            FreeLibrary(shcore);
        }
        RECT r = monitor.rcMonitor;
        InflateRect(&r, -px(6), -px(6));
        const int w = px(width()), h = px(height());
        POINT pos{anchor.right + px(8), (anchor.top + anchor.bottom - h) / 2};
        if (pos.x + w > r.right) pos.x = anchor.left - px(8) - w;
        pos.x = std::max(r.left, std::min(pos.x, r.right - w));
        pos.y = std::max(r.top, std::min(pos.y, r.bottom - h));
        ScreenToClient(owner, &pos);
        HWND child = CreateWindowExW(0, cls.lpszClassName, nullptr, WS_CHILD | WS_CLIPCHILDREN,
            pos.x, pos.y, w, h, owner, reinterpret_cast<HMENU>(panelId), cls.hInstance, this);
        if (!child) return;
        HRGN region = CreateRoundRectRgn(0, 0, w + 1, h + 1, px(18), px(18));
        if (region && !SetWindowRgn(child, region, FALSE)) DeleteObject(region);
        ShowWindow(child, SW_SHOWNOACTIVATE);
    }
};

} // namespace captureEffects::detail

namespace captureEffects {

inline int Effects::panelSlot(HWND owner) const {
    auto* p = owner ? detail::Panel::get(GetDlgItem(owner, detail::panelId)) : nullptr;
    return p ? p->slot : -1;
}

inline bool Effects::dismiss(HWND owner) {
    HWND child = owner ? GetDlgItem(owner, detail::panelId) : nullptr;
    if (!child) return false;
    if (IsChild(child, GetFocus())) SetFocus(owner);
    DestroyWindow(child);
    InvalidateRect(owner, nullptr, FALSE);
    return true;
}

inline void Effects::configure(HWND owner, RECT anchor, int slot, double delta, bool alt) {
    if (slot != 0 && slot != 1 && slot != 3) return;
    bool same = panelSlot(owner) == slot;
    if (!same || !delta) dismiss(owner);
    if (alt && !delta) {
        if (slot == 0) radiusRatio = 0;
        if (slot == 1) mark = 0;
        if (slot == 3) backdrop = 0;
    } else {
        if (same && !delta) return;
        if (slot == 0) radiusRatio = std::clamp(radiusRatio + delta, 0., 1.);
        if (slot == 1) {
            if (!mark) mark = preferredMark;
            if (alt) opacity = std::clamp(opacity + delta, .15, 1.);
            else if (delta) {
                int step = int(std::lround(delta * 60));
                sizeLevel = std::clamp(sizeLevel + (step ? step : delta > 0 ? 1 : -1), 1, 100);
            }
        }
        if (slot == 3 && !backdrop) backdrop = 1;
        if (owner) {
            if (same) detail::Panel::get(GetDlgItem(owner, detail::panelId))->sync();
            else detail::Panel(*this, slot, detail::ui::windowDpi(owner)).show(owner, anchor);
        }
    }
    ++revision;
    if (owner) InvalidateRect(owner, nullptr, FALSE);
}

} // namespace captureEffects
