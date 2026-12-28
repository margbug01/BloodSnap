#include "editor_bar.h"
#include "preferences.h"
#include "editor_menu.h"
#include "window_snap.h"
#include "editor_pills.h"
#include "capture_effects.h"
#include "../ui/annotation_geometry.h"
#include <windowsx.h>
#include <commdlg.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <memory>
#include <optional>
#include <variant>
#include <string>
#include <vector>

namespace {

enum class Phase { Ready, Selecting, Drawing, Done };
const auto kPalette = [] {
    std::array<COLORREF, 7> colors{};
    for (int i = 0; i < static_cast<int>(colors.size()) - 1; ++i) {
        auto rgb = bs_annotation_palette(i);
        colors[i] = RGB(rgb >> 16, rgb >> 8, rgb);
    }
    colors.back() = RGB(0,0,0);
    return colors;
}();

constexpr int kThicknessPresets[3] = {2, 5, 10};

bool freehand(Command tool) {
    return tool == Command::Brush || tool == Command::Highlight;
}

bool toolUsesColor(Command cmd) {
    switch (cmd) {
    case Command::Box:
    case Command::Oval:
    case Command::Line:
    case Command::Arrow:
    case Command::Brush:
    case Command::Highlight:
    case Command::Step:
    case Command::Label:
        return true;
    default:
        return false;
    }
}

bool toolHasStyleBar(Command cmd) {
    return toolUsesColor(cmd) || toolbarTool(cmd) == Command::Mosaic;
}

RECT span(POINT a, POINT b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1};
}

struct Surface {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    bool owned;
    Surface(HDC reference, int width, int height, HBITMAP source = nullptr)
        : dc(CreateCompatibleDC(reference)),
          bitmap(source ? source : CreateCompatibleBitmap(reference, width, height)),
          previous(dc && bitmap ? SelectObject(dc, bitmap) : nullptr),
          owned(!source) {}
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    void detach() {
        if (previous) SelectObject(dc, previous);
        previous = nullptr;
    }
    ~Surface() {
        detach();
        if (dc) DeleteDC(dc);
        if (owned && bitmap) DeleteObject(bitmap);
    }
};

#include "mark_renderer.h"

struct StyleItem {
    enum class Kind { Thickness, Slider, Color, Tool, BoxMode, CustomColor };
    Kind kind;
    int value;
    RECT rect;
};

struct Editor {
    HDC source;
    RECT bounds;
    std::unique_ptr<Surface> backbuf;
    std::unique_ptr<Surface> dimmed;
    RECT selection{};
    EditorBar bar;
    editorPills::Column pills;
    captureEffects::Effects effects;
    windowSnap::Index targets;
    windowSnap::Detector detector;
    RECT suggested{}, pendingClick{};
    RECT detectorMonitor{};
    // A short grace period bridges gaps between controls. Its deadline belongs
    // to the candidate, so motion within that candidate cannot postpone it.
    static constexpr UINT edgeDelay = 24, probeDelay = 16;
    static constexpr UINT_PTR edgeTimer = 75;
    RECT deferred{};
    ULONGLONG hoverDue = 0;
    bool probeScheduled = false;
    struct LensSide { bool left = false, above = false; } lensSide;
    bool draggingBar = false;
    POINT gripOffset{};
    RECT barMonitor{};
    RECT stylebar{};
    RECT inputBox{};
    std::vector<StyleItem> styleItems;

    Phase phase = Phase::Ready;
    Command tool = Command::Select;
    Command redaction = Command::Mosaic; // Last choice under the mosaic button.
    POINT origin{};
    POINT cursor{};
    bool hasCursor = false;
    bool trackingLeave = false;
    std::vector<Mark> marks;
    // Edits keep the original layer index. Only store displaced marks, never
    // copy the canvas or the points of unrelated strokes.
    struct Style { int width, font; COLORREF color; bool filled; };
    struct Change {
        size_t index;
        std::optional<Mark> saved;
        bool replace = false;
    };
    using History = std::vector<std::variant<Style, Change>>;
    History undo, redo;
    bool editingLast = false, sliderCheckpoint = false;

    void committed() {
        undo.emplace_back(Change{marks.size()-1, std::nullopt});
        redo.clear();
        editingLast = true;
    }

    static Style styleOf(const Mark& m) { return {m.thickness, m.fontSize, m.color, m.filled}; }
    void restore(HWND window, bool forward) {
        History& from = forward ? redo : undo;
        History& to = forward ? undo : redo;
        if (from.empty()) return;
        if (auto style = std::get_if<Style>(&from.back())) {
            Mark& m = marks.back();
            std::swap(m.thickness, style->width);
            std::swap(m.fontSize, style->font);
            m.textSize = {};
            std::swap(m.color, style->color);
            std::swap(m.filled, style->filled);
            editingLast = m.tool == tool;
        } else {
            auto& change = std::get<Change>(from.back());
            auto it = marks.begin() + change.index;
            if (change.replace) {
                std::swap(*it, *change.saved);
            } else if (change.saved) {
                marks.insert(it, std::move(*change.saved));
                change.saved.reset();
            } else {
                change.saved.emplace(std::move(*it));
                marks.erase(it);
            }
            if (change.replace || change.index + 1 < marks.size() || (change.saved && change.index < marks.size()))
                InvalidateRect(window, &selection, FALSE);
            editingLast = (change.replace || !change.saved) && change.index+1 == marks.size() && marks.back().tool == tool;
        }
        if (editingLast) {
            const auto& m = marks.back();
            if (tool == Command::Label) fontSize = int(std::lround(m.fontSize / m.scale));
            else thickness = m.thickness;
            if (tool == Command::Box && fillBox != m.filled) {
                fillBox = m.filled;
                layoutStyleBar(barMonitor);
            }
            activeColor() = m.color;
        }
        to.push_back(std::move(from.back()));
        from.pop_back();
    }
    // Conservative bounds for repainting only. Export always renders every mark,
    // including redactions. Wrapped text can extend to the bottom of the crop.
    RECT markBounds(const Mark& mark) const {
        if (mark.points.empty() || mark.tool == Command::Label) return selection;
        RECT box = span(mark.points.front(), mark.points.back());
        if (freehand(mark.tool)) {
            for (POINT p : mark.points) {
                box.left = std::min(box.left, p.x);
                box.top = std::min(box.top, p.y);
                box.right = std::max(box.right, p.x + 1);
                box.bottom = std::max(box.bottom, p.y + 1);
            }
        }
        int pad = int(std::ceil(mark.scale * (mark.thickness * 6 + 16)));
        InflateRect(&box, pad, pad);
        RECT result{};
        IntersectRect(&result, &box, &selection);
        return result;
    }
    void invalidateLast(HWND window) const {
        if (marks.empty()) return;
        RECT r = markBounds(marks.back());
        InvalidateRect(window, &r, FALSE);
    }
    void updateStyle(HWND window) {
        if (input) { resizeLabel(window); SetFocus(input); }
        if (editingLast && !input && !marks.empty() && marks.back().tool == tool) {
            auto& m = marks.back();
            int width = tool == Command::Label ? m.thickness : thickness;
            int font = tool == Command::Label ? int(std::lround(fontSize * m.scale)) : m.fontSize;
            if (m.color != activeColor() || width != m.thickness || font != m.fontSize || m.filled != solidBox()) {
                if (!draggingSize || !sliderCheckpoint) {
                    undo.emplace_back(styleOf(m));
                    redo.clear();
                    sliderCheckpoint = draggingSize;
                }
                invalidateLast(window);
                m.color = activeColor();
                m.filled = solidBox();
                m.thickness = width;
                m.fontSize = font;
                m.textSize = {};
                invalidateLast(window);
                InvalidateRect(window, &bar.frame, FALSE);
            }
        }
        InvalidateRect(window, &stylebar, FALSE);
    }
    int nextStep() const {
        for (auto i = marks.rbegin(); i != marks.rend(); ++i) {
            if (i->tool == Command::Step) return i->number + 1;
        }
        return 1;
    }
    int hover = -1;
    int styleHover = -1;
    CaptureAction action = CaptureAction::None;
    CaptureAction onSelect = CaptureAction::None;
    bool inDialog = false;
    int thickness = std::clamp(capturePrefs.penWidth, 1, 18);
    int fontSize = std::clamp(capturePrefs.fontSize, 12, 64);
    COLORREF inkColor = kPalette[0];
    COLORREF highlightColor = kPalette[2];
    bool fillBox = false;
    COLORREF fillColor = RGB(0,0,0);
    COLORREF customColors[16]{};
    bool solidBox() const { return tool == Command::Box && fillBox; }
    COLORREF& activeColor() {
        if (solidBox()) return fillColor;
        return tool == Command::Highlight ? highlightColor : inkColor;
    }
    void chooseBoxColor(HWND window) {
        CHOOSECOLORW choice{};
        choice.lStructSize = sizeof choice;
        choice.hwndOwner = window;
        choice.rgbResult = activeColor();
        choice.lpCustColors = customColors;
        choice.Flags = CC_FULLOPEN | CC_RGBINIT | CC_SOLIDCOLOR;
        inDialog = true;
        if (ChooseColorW(&choice)) activeColor() = choice.rgbResult;
        inDialog = false;
    }
    int activeSize() const { return tool == Command::Label ? fontSize : thickness; }
    int presetSize(int width) const { return tool == Command::Label ? bs_annotation_font_size(width) : width; }
    void setSize(int value) {
        if (tool == Command::Label) fontSize = std::clamp(value, 12, 64);
        else thickness = std::clamp(value, 1, 18);
    }
    RECT slider{};
    bool draggingSize = false;
    void slide(int x) {
        int w = slider.right - slider.left;
        int pos = std::clamp<int>(x - slider.left, 0, w);
        setSize(tool == Command::Label ? 12 + MulDiv(pos, 52, w) : 1 + MulDiv(pos, 17, w));
    }

    HWND input = nullptr;
    HFONT inputFont = nullptr;
    HBRUSH inputBrush = nullptr;
    WNDPROC editProc = nullptr;
    bool composing = false;
    std::optional<size_t> editingLabel;
    float editScale = 1.f;
    int editContentWidth = 0;
    int editFontSize = 0;

    UINT dpi = 96;
    int handleIndex = -1;
    RECT original{};

    bool dim(HDC target, const RECT& r) const {
        int w = r.right - r.left, h = r.bottom - r.top;
        return PatBlt(target, r.left, r.top, w, h, BLACKNESS) &&
               AlphaBlend(target, r.left, r.top, w, h, source, r.left, r.top, w, h, {AC_SRC_OVER, 0, 135, 0});
    }

    Editor(HDC dc, RECT area, bool fullScreen = false) : source(dc), bounds(area) {
        int w = area.right - area.left;
        int h = area.bottom - area.top;
        if (w > 0 && h > 0) {
            auto bb = std::make_unique<Surface>(dc, w, h);
            if (bb->previous) backbuf = std::move(bb);
            // Cache the stationary veil for transitions between a control and a
            // whole window. Bound extra storage to 64 MiB on a 32-bit desktop.
            if (!fullScreen && backbuf && 1LL * w * h <= 16 * 1024 * 1024) {
                auto layer = std::make_unique<Surface>(dc, w, h);
                if (layer->previous && dim(layer->dc, bounds)) dimmed = std::move(layer);
            }
        }
    }
    ~Editor() {
        if (inputFont) DeleteObject(inputFont);
        if (inputBrush) DeleteObject(inputBrush);
    }

    int px(int n) const { return ui::px(n, dpi); }
    float pxf(float n) const { return ui::pxf(n, dpi); }

    // The capture window spans the virtual desktop. Its own DPI can belong to
    // a different monitor from the selection or the dragged toolbar.
    void layoutBar(HWND window, POINT p) {
        barMonitor = monitorBoundsAt(window, p);
        dpi = monitorDpi(window, p);
        bar.layout(dpi, barMonitor.right - barMonitor.left - 2 * px(8));
    }

    static UINT monitorDpi(HWND window, POINT p) {
        UINT result = ui::windowDpi(window);
        HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (shcore) {
            using MonitorDpi = HRESULT (WINAPI*)(HMONITOR, int, UINT*, UINT*);
            auto query = reinterpret_cast<MonitorDpi>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
            ClientToScreen(window, &p);
            UINT x = 0, y = 0;
            if (query && SUCCEEDED(query(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), 0, &x, &y)) && x) result = x;
            FreeLibrary(shcore);
        }
        return result;
    }

    RECT monitorBoundsAt(HWND window, POINT p) const {
        if (!window) return bounds;
        POINT screenPt = p;
        ClientToScreen(window, &screenPt);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        if (!GetMonitorInfoW(MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST), &info)) {
            return bounds;
        }
        RECT m = info.rcMonitor;
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&m), 2);
        return m;
    }

    std::array<POINT, 8> handles() const {
        auto [l, t, r, b] = selection;
        LONG x = (l + r) / 2;
        LONG y = (t + b) / 2;
        return {{{l, t}, {x, t}, {r, t}, {r, y}, {r, b}, {x, b}, {l, b}, {l, y}}};
    }

    int handleAt(POINT p) const {
        if (IsRectEmpty(&selection)) return -1;
        int best = -1;
        double bestDist = px(10);
        auto pts = handles();
        for (int i = 0; i < 8; ++i) {
            double d = std::hypot(p.x - pts[i].x, p.y - pts[i].y);
            if (d < bestDist) {
                best = i;
                bestDist = d;
            }
        }
        return best;
    }

    void layoutStyleBar(const RECT& mon) {
        layoutStyles(mon);
        pills.layout(dpi, selection, mon, bar.frame, stylebar);
    }

    void layoutStyles(const RECT& mon) {
        styleItems.clear();
        stylebar = {};
        if (IsRectEmpty(&selection) || IsRectEmpty(&bar.frame) || !toolHasStyleBar(tool)) return;

        const bool hasColor = toolUsesColor(tool);
        int pad = px(4), h = px(32), gapX = px(1);
        int available = mon.right - mon.left - 2 * px(8);
        int x = pad, row = 0, totalW = 0;
        auto item = [&](StyleItem::Kind kind, int value, int w) {
            RECT r{x, row + pad, x + px(w), row + h - pad};
            styleItems.push_back({kind, value, r});
            x = r.right + gapX;
            totalW = std::max(totalW, x + pad - gapX);
        };
        auto group = [&](int width) {
            if (x > pad && x + width + px(7) + pad > available) {
                x = pad;
                row += h - pad;
            } else if (x > pad) x += px(7);
        };
        if (freehand(tool)) {
            item(StyleItem::Kind::Tool, int(Command::Brush), 25);
            item(StyleItem::Kind::Tool, int(Command::Highlight), 25);
        }
        if (toolbarTool(tool) == Command::Mosaic) {
            item(StyleItem::Kind::Tool, int(Command::Mosaic), 25);
            item(StyleItem::Kind::Tool, int(Command::Blur), 25);
        }
        if (tool == Command::Box) {
            item(StyleItem::Kind::BoxMode, 0, 42);
            item(StyleItem::Kind::BoxMode, 1, 42);
        }
        auto palette = [&](int count) {
            group(count * (px(18) + gapX) - gapX + (tool == Command::Box ? px(25) + gapX : 0));
            for (int i = 0; i < count; ++i) item(StyleItem::Kind::Color, i, 18);
            if (tool == Command::Box) item(StyleItem::Kind::CustomColor, 0, 25);
        };
        if (tool == Command::Box) palette(int(kPalette.size()));
        slider = {};
        if (!solidBox()) {
            group(3 * (px(17) + gapX) + px(86));
            for (int width : kThicknessPresets) item(StyleItem::Kind::Thickness, width, 17);
            item(StyleItem::Kind::Slider, 0, 86);
        }
        if (hasColor && tool != Command::Box) palette(6);
        int totalH = row + h;

        // Anchor centered beneath the active tool button.
        int anchorCenter = (bar.frame.left + bar.frame.right) / 2;
        for (int i = 0; i < kToolbarCount; ++i) {
            if (kToolbarItems[i].command == toolbarTool(tool)) {
                anchorCenter = (bar.slots[i].left + bar.slots[i].right) / 2;
                break;
            }
        }
        // Keep the rectangle mode switch still as the width controls appear or disappear.
        int left = tool == Command::Box ? bar.frame.left : anchorCenter - totalW / 2;
        int sx = std::clamp<int>(left, mon.left + px(8), std::max(mon.left + px(8), mon.right - totalW - px(8)));
        int gap = px(6);
        int sy = bar.frame.bottom + gap;
        bool toolbarAboveSelection = bar.frame.bottom <= selection.top;
        if (toolbarAboveSelection && bar.frame.top - gap - totalH >= mon.top + px(8)) {
            sy = bar.frame.top - gap - totalH;
        } else if (sy + totalH > mon.bottom - px(8)) {
            sy = bar.frame.top - gap - totalH;
        }
        sy = std::clamp<int>(sy, mon.top + px(8), std::max(mon.top + px(8), mon.bottom - totalH - px(8)));
        stylebar = {sx, sy, sx + totalW, sy + totalH};

        for (auto& item : styleItems) {
            OffsetRect(&item.rect, sx, sy);
            if (item.kind == StyleItem::Kind::Slider) {
                slider = item.rect;
                slider.left += px(6);
                slider.right -= px(26);
            }
        }
    }

    void position(HWND window, POINT p) {
        layoutBar(window, p);
        RECT m = barMonitor;
        int w = bar.frame.right, h = bar.frame.bottom;
        int y = selection.bottom + px(12);
        if (y + h + px(8) > m.bottom) y = selection.top - h - px(12);
        if (y < m.top + px(8)) y = std::min<int>(selection.bottom, m.bottom) - h - px(10);
        bar.move(selection.right - w, y, m);
        layoutStyleBar(m);
    }

    int hitStyleBar(POINT p) const {
        if (IsRectEmpty(&stylebar) || !PtInRect(&stylebar, p)) return -1;
        for (int i = 0; i < static_cast<int>(styleItems.size()); ++i) {
            if (PtInRect(&styleItems[i].rect, p)) return i;
        }
        return -1;
    }

    // Composition messages are sent directly to the edit control, not queued
    // through our modal loop. Keep Return/Escape available to the IME until it ends.
    static LRESULT CALLBACK labelProc(HWND edit, UINT msg, WPARAM key, LPARAM data) {
        auto* self = reinterpret_cast<Editor*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
        if (msg == WM_PAINT && !key) {
            // Repaint text and the image together, including when a selection
            // shrinks and the native control invalidates only the old highlight.
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(edit, &paint);
            RECT client{};
            GetClientRect(edit, &client);
            if (dc && !IsRectEmpty(&client)) {
                ui::DoubleBuffer buffer(dc, client);
                SendMessageW(edit, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(buffer.dc()), PRF_CLIENT);
            }
            EndPaint(edit, &paint);
            return 0;
        }
        if (msg == WM_ERASEBKGND || msg == WM_PRINTCLIENT) {
            RECT client{};
            GetClientRect(edit, &client);
            FillRect(reinterpret_cast<HDC>(key), &client, self->inputBrush ? self->inputBrush : GetSysColorBrush(COLOR_WINDOW));
            if (msg == WM_ERASEBKGND) return TRUE;
        }
        if (msg == WM_CHAR && key == 1 && !self->composing) { // Ctrl+A in a multiline EDIT
            SendMessageW(edit, EM_SETSEL, 0, -1);
            return 0;
        }
        if (msg == WM_IME_STARTCOMPOSITION) self->composing = true;
        if (msg == WM_IME_ENDCOMPOSITION) self->composing = false;
        return CallWindowProcW(self->editProc, edit, msg, key, data);
    }

    std::wstring labelText() const {
        int len = GetWindowTextLengthW(input);
        std::wstring text(size_t(len + 1), L'\0');
        text.resize(GetWindowTextW(input, text.data(), len + 1));
        return text;
    }

    std::optional<size_t> labelAt(POINT p) const {
        if (!PtInRect(&selection,p) || (tool != Command::Label && tool != Command::Select)) return {};
        for (size_t i = marks.size(); i-- > 0;) {
            const auto& m = marks[i];
            if (m.tool != Command::Label || m.points.empty() || i == editingLabel) continue;
            POINT a = m.points.front();
            if (p.y < a.y || p.x < a.x || (m.points.back().x > a.x && p.x >= m.points.back().x + px(2))) continue;
            int width = m.points.back().x > a.x ? m.points.back().x-a.x : bounds.right-a.x;
            // Hover and cursor requests can fire hundreds of times a second.
            if (!m.textSize.cy) m.textSize = measureMarkLabel(source, m.label, m.fontSize, width);
            SIZE text = m.textSize;
            if (p.x < a.x+text.cx+px(2) && p.y < a.y+text.cy) return i;
        }
        return {};
    }

    // Classic EDIT uses a background brush to erase text, including the old
    // selection after a drag. Cache the pixels under this field, without the
    // label being edited. Rebuild only when the control changes size.
    void refreshLabelBrush(int w, int h) {
        Surface under(source, w, h);
        if (!under.previous || !BitBlt(under.dc, 0, 0, w, h, source, origin.x, origin.y, SRCCOPY)) return;
        if (!render(under.dc, origin.x, origin.y, true)) return;
        under.detach();
        HBRUSH brush = CreatePatternBrush(under.bitmap);
        if (brush) {
            if (inputBrush) DeleteObject(inputBrush);
            inputBrush = brush;
        }
    }

    void resizeLabel(HWND window) {
        if (!input) return;
        int height = int(std::lround(fontSize * editScale));
        if (editFontSize != height) {
            HFONT font = markLabelFont(height);
            if (font) {
                editFontSize = height;
                SendMessageW(input, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                if (inputFont) DeleteObject(inputFont);
                inputFont = font;
            }
        }
        SIZE measured = measureMarkLabel(source, labelText(), editFontSize, editContentWidth);
        int w = std::min<int>(editContentWidth, std::max<int>({px(48), editFontSize + px(8), int(measured.cx) + px(10)}));
        int h = std::min<int>(selection.bottom - origin.y, std::max<int>(editFontSize * 3 / 2, measured.cy + px(6)));
        RECT old = inputBox;
        inputBox = {origin.x, origin.y, origin.x + w, origin.y + h};
        InflateRect(&inputBox, px(4), px(3));
        if (!EqualRect(&old, &inputBox)) {
            refreshLabelBrush(w,h);
            SetWindowPos(input, nullptr, origin.x, origin.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            RECT format{0, 0, w, h};
            SendMessageW(input, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&format));
            SendMessageW(input, EM_SCROLLCARET, 0, 0);
            InvalidateRect(window, &old, FALSE);
            InvalidateRect(window, &inputBox, FALSE);
        }
        InvalidateRect(input, nullptr, TRUE);
    }

    void beginLabel(HWND window, POINT p, std::optional<size_t> index = {}) {
        const Mark* existing = index ? &marks[*index] : nullptr;
        if (existing) {
            origin = existing->points.front();
            editContentWidth = existing->points.back().x - origin.x;
            if (editContentWidth <= 0) editContentWidth = selection.right - origin.x;
        } else {
            int minWidth = std::min<int>(px(100), selection.right - selection.left);
            origin.x = std::min<LONG>(p.x, selection.right - minWidth);
            origin.y = std::max<LONG>(selection.top, std::min<LONG>(p.y, selection.bottom - px(fontSize * 3 / 2)));
            editContentWidth = std::min<int>(px(340), selection.right - origin.x);
        }
        input = CreateWindowExW(0, L"EDIT", existing ? existing->label.c_str() : nullptr,
                                WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                                origin.x, origin.y, editContentWidth, px(fontSize * 2),
                                window, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!input) return;
        editingLabel = index;
        editingLast = false;
        editScale = existing ? existing->scale : dpi / 96.f;
        if (existing) {
            invalidateChrome(window);
            tool = Command::Label;
            fontSize = int(std::lround(existing->fontSize / editScale));
            inkColor = existing->color;
            layoutStyleBar(barMonitor);
            invalidateChrome(window);
            InvalidateRect(window, &selection, FALSE);
        }
        SetWindowLongPtrW(input, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        editProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(input, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(labelProc)));
        SendMessageW(input, EM_SETLIMITTEXT, 4096, 0);
        SendMessageW(input, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        resizeLabel(window);
        ShowWindow(input, SW_SHOW);
        SetFocus(input);
        if (existing) {
            // Give the first press to EDIT so the same gesture can select a range.
            SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x-origin.x,p.y-origin.y));
        }
    }

    void endLabel(HWND window, bool accept) {
        if (!input) return;
        std::wstring value = labelText();
        if (editingLabel) {
            size_t i = *editingLabel;
            auto& m = marks[i];
            if (accept && (value != m.label || m.color != inkColor || m.fontSize != editFontSize)) {
                undo.emplace_back(Change{i, m, !value.empty()});
                redo.clear();
                if (value.empty()) marks.erase(marks.begin()+i);
                else {
                    m.label = std::move(value);
                    m.color = inkColor;
                    m.fontSize = editFontSize;
                    m.textSize = {};
                    editingLast = i+1 == marks.size();
                }
            }
            editingLabel.reset();
        } else if (accept && !value.empty()) {
            POINT limit{origin.x + editContentWidth, origin.y};
            marks.push_back({Command::Label, {origin, limit}, std::move(value), thickness, inkColor, editFontSize, 1, editScale});
            committed();
        }
        DestroyWindow(input);
        input = nullptr;
        composing = false;
        editFontSize = 0;
        InvalidateRect(window, &inputBox, FALSE);
        inputBox = {};
        if (inputBrush) { DeleteObject(inputBrush); inputBrush = nullptr; }
        if (inputFont) { DeleteObject(inputFont); inputFont = nullptr; }
        SetFocus(window);
        InvalidateRect(window, &selection, FALSE);
        invalidateChrome(window);
    }

    bool render(HDC dc, int ox, int oy, bool previewOnly = false) const {
        if (marks.empty()) return true;
        int saved = SaveDC(dc);
        if (!saved) return false;
        IntersectClipRect(dc, selection.left - ox, selection.top - oy, selection.right - ox, selection.bottom - oy);
        bool ok = true;
        for (const auto& mark : marks) {
            if (previewOnly) {
                if (editingLabel && &mark == &marks[*editingLabel]) continue;
                RECT r = markBounds(mark);
                OffsetRect(&r, -ox, -oy);
                if (!RectVisible(dc, &r)) continue;
            }
            if (!mark.paint(dc, source, ox, oy, bounds)) {
                ok = false;
                break;
            }
        }
        RestoreDC(dc, saved);
        return ok;
    }

    RECT sizePill(HWND window, RECT selection, wchar_t (&label)[64]) const {
        RECT m = monitorBoundsAt(window, {selection.left, selection.top});
        if (capturePrefs.coordinates) {
            std::swprintf(label, std::size(label), L"%ld,%ld  %ld × %ld  px",
                          selection.left, selection.top, selection.right - selection.left, selection.bottom - selection.top);
        } else {
            std::swprintf(label, std::size(label), L"%ld × %ld  px",
                          selection.right - selection.left, selection.bottom - selection.top);
        }
        const int margin = px(6), gap = px(8);
        const int textW = ui::measureTextWidth(source, label, dpi, 14, FW_MEDIUM, ui::monoFontFamily());
        const int w = std::min<int>(textW + px(24), std::max<int>(1, m.right - m.left - 2 * margin));
        const int h = px(32);
        int x = std::clamp<int>(selection.left, m.left + margin, std::max<int>(m.left + margin, m.right - w - margin));
        RECT occupied{};
        if (phase == Phase::Ready) UnionRect(&occupied, &bar.frame, &stylebar);
        RECT badge{x, m.top + margin, x + w, m.top + margin + h};
        for (int y : {int(selection.top) - h - gap, int(selection.top) + gap,
                      int(occupied.top) - h - gap, int(occupied.bottom) + gap}) {
            if (y < m.top + margin || y + h > m.bottom - margin) continue;
            RECT r{x, y, x + w, y + h}, overlap{};
            if (!IntersectRect(&overlap, &r, &occupied)) { badge = r; break; }
        }
        RECT intersection{};
        if (phase == Phase::Ready && IntersectRect(&intersection, &badge, &pills.frame)) {
            int left = pills.frame.left - gap - w;
            x = left >= m.left + margin ? left : pills.frame.right + gap;
            OffsetRect(&badge, std::min<int>(x, m.right - margin - w) - badge.left, 0);
        }
        return badge;
    }

    void drawSizePill(Gdiplus::Graphics& g, HWND window, RECT selection) const {
        wchar_t label[64];
        auto rf = ui::toRectF(sizePill(window, selection, label));
        if (!g.IsVisible(rf)) return;
        ui::fillRoundedRect(g, rf, pxf(8.0f), Gdiplus::Color(190, 26, 26, 29));
        ui::drawTextGdip(g, rf, label, dpi, 14.0f, false, ui::colors::hudText(250),
                         Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter,
                         ui::monoFontFamily(), false);
    }

    RECT lensRect(HWND window, POINT p, LensSide* remember = nullptr) const {
        RECT m = monitorBoundsAt(window, p);
        int cardW = px(164);
        int cardH = px(capturePrefs.coordinates ? 124 : 104);
        // Once flipped, require extra clearance before switching back. A one-pixel
        // wobble near the screen edge must not throw the lens across the cursor.
        int rightRoom = m.right - px(8) - (p.x + px(18) + cardW);
        int bottomRoom = m.bottom - px(8) - (p.y + px(20) + cardH);
        bool left = rightRoom < 0 || (lensSide.left && rightRoom < px(24) && p.x - px(18) - cardW >= m.left + px(8));
        bool above = bottomRoom < 0 || (lensSide.above && bottomRoom < px(24) && p.y - px(20) - cardH >= m.top + px(8));
        if (remember) *remember = {left, above};
        int lx = left ? p.x - cardW - px(18) : p.x + px(18);
        int ly = above ? p.y - cardH - px(20) : p.y + px(20);
        lx = std::clamp<int>(lx, m.left + px(8), std::max(m.left + px(8), m.right - cardW - px(8)));
        ly = std::clamp<int>(ly, m.top + px(8), std::max(m.top + px(8), m.bottom - cardH - px(8)));

        return {lx, ly, lx + cardW, ly + cardH};
    }

    void drawMagnifier(HDC bufDc, Gdiplus::Graphics& g, HWND window) const {
        if (!capturePrefs.magnifier || !hasCursor || (!IsRectEmpty(&selection) && phase != Phase::Selecting)) return;
        if (phase == Phase::Ready && (PtInRect(&bar.frame, cursor) || PtInRect(&stylebar, cursor))) return;
        RECT lens = lensRect(window, cursor);
        int lx = lens.left, ly = lens.top, cardW = lens.right - lx, cardH = lens.bottom - ly;
        int pad = px(4), zoomW = cardW - pad * 2, zoomH = px(70);
        auto card = ui::toRectF(lens);
        float rad = pxf(10.0f);
        ui::drawSoftShadow(g, card, rad, pxf(2.5f), 58);
        ui::fillRoundedRect(g, card, rad, ui::colors::hudBgElevated(244));
        ui::strokeRoundedRect(g, card, rad, ui::colors::hudBorder(52), 1.0f);

        // Zoomed 15x7 pixel patch centered on cursor.
        int cx = std::clamp<int>(cursor.x, bounds.left, bounds.right - 1);
        int cy = std::clamp<int>(cursor.y, bounds.top, bounds.bottom - 1);
        constexpr int cols = 15;
        constexpr int rows = 7;
        int zx = lx + pad;
        int zy = ly + pad;

        Gdiplus::RectF zrf(static_cast<float>(zx), static_cast<float>(zy),
                           static_cast<float>(zoomW), static_cast<float>(zoomH));
        ui::fillRoundedRect(g, zrf, pxf(6.0f), Gdiplus::Color(255, 14, 17, 23));

        int sx0 = cx - cols / 2;
        int sy0 = cy - rows / 2;
        int srcL = std::max<int>(bounds.left, sx0);
        int srcT = std::max<int>(bounds.top, sy0);
        int srcR = std::min<int>(bounds.right, sx0 + cols);
        int srcB = std::min<int>(bounds.bottom, sy0 + rows);
        if (srcR > srcL && srcB > srcT) {
            int dstL = zx + (srcL - sx0) * zoomW / cols;
            int dstT = zy + (srcT - sy0) * zoomH / rows;
            int dstR = zx + (srcR - sx0) * zoomW / cols;
            int dstB = zy + (srcB - sy0) * zoomH / rows;
            g.Flush(Gdiplus::FlushIntentionSync);
            SetStretchBltMode(bufDc, COLORONCOLOR);
            StretchBlt(bufDc, dstL, dstT, dstR - dstL, dstB - dstT,
                       source, srcL, srcT, srcR - srcL, srcB - srcT, SRCCOPY);
        }

        // Highlight only the sampled pixel, leaving its neighbours unmodified.
        float cellWf = static_cast<float>(zoomW) / cols;
        float cellHf = static_cast<float>(zoomH) / rows;
        float centerX = zx + (cols / 2) * cellWf;
        float centerY = zy + (rows / 2) * cellHf;

        Gdiplus::Pen darkBox(Gdiplus::Color(230, 0, 0, 0), 1.5f);
        Gdiplus::Pen whiteBox(Gdiplus::Color(255, 255, 255, 255), 1.2f);
        g.DrawRectangle(&darkBox, centerX - 1.0f, centerY - 1.0f, cellWf + 2.0f, cellHf + 2.0f);
        g.DrawRectangle(&whiteBox, centerX, centerY, cellWf, cellHf);

        Gdiplus::Pen zBorder(Gdiplus::Color(60, 255, 255, 255), 1.0f);
        g.DrawRectangle(&zBorder, static_cast<float>(zx), static_cast<float>(zy),
                        static_cast<float>(zoomW), static_cast<float>(zoomH));

        // Sample center pixel color & display coordinates + HEX readout.
        COLORREF sample = GetPixel(source, cx, cy);
        BYTE sr = (sample == CLR_INVALID) ? 0 : GetRValue(sample);
        BYTE sg = (sample == CLR_INVALID) ? 0 : GetGValue(sample);
        BYTE sb = (sample == CLR_INVALID) ? 0 : GetBValue(sample);

        wchar_t coordText[48];
        std::swprintf(coordText, std::size(coordText), L"POS %d, %d", cx, cy);
        wchar_t hexText[24];
        std::swprintf(hexText, std::size(hexText), L"#%02X%02X%02X", sr, sg, sb);

        const float top = float(zy + zoomH + px(3));
        if (capturePrefs.coordinates) {
            Gdiplus::RectF row(float(lx), top, float(cardW), pxf(19));
            ui::drawTextGdip(g, row, coordText, dpi, 11.5f, false, ui::colors::hudTextMuted(235),
                             Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, ui::monoFontFamily());
        }
        // GDI and GDI+ have different glyph metrics. Measure and draw with the
        // same font and format so the last HEX digit cannot wrap at 125% DPI.
        Gdiplus::Font font(ui::monoFontFamily(), pxf(12), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::RectF extent;
        g.MeasureString(hexText, -1, &font, Gdiplus::PointF(0,0), &fmt, &extent);
        float cyText = ly + cardH - pxf(17), sw = pxf(11), space = pxf(7);
        float x = lx + (cardW - extent.Width - sw - space) / 2;
        Gdiplus::RectF swatch(x, cyText - sw / 2, sw, sw);
        ui::fillRoundedRect(g, swatch, pxf(3), Gdiplus::Color(255, sr, sg, sb));
        ui::strokeRoundedRect(g, swatch, pxf(3), Gdiplus::Color(150, 255, 255, 255), 1);
        Gdiplus::SolidBrush ink(ui::colors::hudText(250));
        g.DrawString(hexText, -1, &font, Gdiplus::RectF(x + sw + space, cyText - pxf(11), pxf(90), pxf(22)), &fmt, &ink);
    }

    void drawToolbar(Gdiplus::Graphics& g) const {
        if (phase != Phase::Ready || IsRectEmpty(&bar.frame)) return;

        bar.paint(g, tool, hover, !undo.empty(), !redo.empty(), nextStep());

        // Secondary style bar (overlay_style_bar.h style).
        if (!IsRectEmpty(&stylebar) && !styleItems.empty()) {
            Gdiplus::RectF sbar = ui::toRectF(stylebar);
            float srad = pxf(9.0f);
            ui::drawSoftShadow(g, sbar, srad, pxf(2.0f), 54);
            ui::fillRoundedRect(g, sbar, srad, Gdiplus::Color(0xff19191c));
            ui::strokeRoundedRect(g, sbar, srad, ui::colors::hudBorder(46), 1.0f);

            const Gdiplus::Color blue(0xff4a96ff), white(0xfff2f5fa);
            for (int i = 0; i < static_cast<int>(styleItems.size()); ++i) {
                const auto& si = styleItems[static_cast<size_t>(i)];
                Gdiplus::RectF ir = ui::toRectF(si.rect);
                float cx = ir.X + ir.Width * 0.5f;
                float cy = ir.Y + ir.Height * 0.5f;
                bool hov = (i == styleHover);

                if (si.kind == StyleItem::Kind::BoxMode) {
                    bool selected = fillBox == bool(si.value);
                    if (selected || hov) ui::fillRoundedRect(g, ir, pxf(5), selected ? Gdiplus::Color(0xff1679ec) : ui::colors::hudHover(34));
                    ui::drawTextGdip(g, ir, si.value ? L"填充" : L"描边", dpi, 12.f, selected, white,
                                     Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, ui::uiFontFamily(), false);
                } else if (si.kind == StyleItem::Kind::CustomColor) {
                    COLORREF current = fillBox ? fillColor : inkColor;
                    bool custom = std::find(kPalette.begin(), kPalette.end(), current) == kPalette.end();
                    if (hov || custom) ui::fillRoundedRect(g, ir, pxf(5), ui::colors::hudHover(42));
                    float r = pxf(7);
                    Gdiplus::SolidBrush brush(custom ? ui::gpColor(current) : Gdiplus::Color(0xff44464e));
                    g.FillEllipse(&brush, cx-r, cy-r, 2*r, 2*r);
                    Gdiplus::Pen rim(custom ? blue : white, pxf(1.25f));
                    g.DrawEllipse(&rim, cx-r, cy-r, 2*r, 2*r);
                    Gdiplus::Pen plus(custom && GetRValue(current)*3 + GetGValue(current)*6 + GetBValue(current) > 1450
                                       ? Gdiplus::Color(0xff111111) : white, pxf(1.4f));
                    g.DrawLine(&plus, cx-r/2, cy, cx+r/2, cy);
                    g.DrawLine(&plus, cx, cy-r/2, cx, cy+r/2);
                } else if (si.kind == StyleItem::Kind::Slider) {
                    float t = tool == Command::Label ? (fontSize - 12) / 52.f : (thickness - 1) / 17.f;
                    float w = float(slider.right - slider.left);
                    float thumb = slider.left + t * w;
                    Gdiplus::RectF track(float(slider.left), cy - pxf(2), w, pxf(4));
                    ui::fillRoundedRect(g, track, pxf(2), Gdiplus::Color(0xff44464e));
                    track.Width *= t;
                    if (track.Width > pxf(1)) ui::fillRoundedRect(g, track, pxf(2), blue);
                    Gdiplus::SolidBrush knob(white);
                    float radius = pxf(hov || draggingSize ? 6.f : 5.f);
                    g.FillEllipse(&knob, thumb - radius, cy - radius, 2 * radius, 2 * radius);
                    Gdiplus::RectF readout(float(slider.right + px(5)), ir.Y, pxf(21), ir.Height);
                    ui::drawTextGdip(g, readout, std::to_wstring(activeSize()).c_str(), dpi, 11.5f, true, white,
                                     Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter,
                                     ui::monoFontFamily(), false);
                } else if (si.kind != StyleItem::Kind::Color) {
                    bool selected = si.kind == StyleItem::Kind::Thickness ? presetSize(si.value) == activeSize() :
                                    tool == Command(si.value);
                    if (selected || hov) {
                        ui::fillRoundedRect(g, ir, pxf(5.5f), selected ? Gdiplus::Color(51, 71, 144, 255) : ui::colors::hudHover(34));
                    }
                    auto color = selected ? blue : white;
                    if (si.kind == StyleItem::Kind::Thickness) {
                        float radius = pxf(si.value == 2 ? 2.f : si.value == 5 ? 3.5f : 5.f);
                        Gdiplus::SolidBrush dot(color);
                        g.FillEllipse(&dot, cx - radius, cy - radius, 2 * radius, 2 * radius);
                    } else if (si.value == int(Command::Highlight)) {
                        drawHighlighter(g, cx, cy, pxf(16), color);
                    } else {
                        auto icon = si.value == int(Command::Brush) ? ui::Icon::Brush :
                                    si.value == int(Command::Mosaic) ? ui::Icon::Mosaic : ui::Icon::Drop;
                        drawEditorIcon(g, icon, cx, cy, pxf(17), color);
                    }
                } else {
                    COLORREF col = kPalette[si.value];
                    bool sel = col == (solidBox() ? fillColor : tool == Command::Highlight ? highlightColor : inkColor);
                    float dotR = pxf(hov && !sel ? 6.5f : 5.8f);
                    Gdiplus::SolidBrush cb(ui::gpColor(col));
                    g.FillEllipse(&cb, cx - dotR, cy - dotR, dotR * 2.0f, dotR * 2.0f);
                    Gdiplus::Pen rim(Gdiplus::Color(70, 255, 255, 255), 1.0f);
                    g.DrawEllipse(&rim, cx - dotR, cy - dotR, dotR * 2.0f, dotR * 2.0f);
                    if (sel) {
                        Gdiplus::Pen ring(Gdiplus::Color(255, 74, 150, 255), pxf(1.8f));
                        float rr = dotR + pxf(2.2f);
                        g.DrawEllipse(&ring, cx - rr, cy - rr, rr * 2.0f, rr * 2.0f);
                    }
                }
            }

        }

        // Hover tooltip pill for main toolbar.
        if (hover >= 0 && hover < kToolbarCount) {
            RECT m = barMonitor;
            const wchar_t* tip = kToolbarItems[hover].tip;
            int tipW = std::min<int>(m.right - m.left - 2 * px(8),
                                     ui::measureTextWidth(source, tip, dpi, 12, FW_MEDIUM, ui::uiFontFamily()) + px(22));
            int tipH = px(26);
            int center = (bar.slots[hover].left + bar.slots[hover].right) / 2;
            int tx = std::clamp<int>(center - tipW / 2, m.left + px(8), m.right - tipW - px(8));
            bool styleAbove = !IsRectEmpty(&stylebar) && stylebar.bottom <= bar.frame.top;
            int ty = styleAbove ? (stylebar.top - tipH - px(6)) : (bar.frame.top - tipH - px(6));
            if (ty < m.top + px(8)) {
                bool styleBelow = !IsRectEmpty(&stylebar) && stylebar.top >= bar.frame.bottom;
                ty = styleBelow ? (stylebar.bottom + px(6)) : (bar.frame.bottom + px(6));
            }
            ty = std::clamp<int>(ty, m.top + px(8), m.bottom - tipH - px(8));
            Gdiplus::RectF tr(static_cast<float>(tx), static_cast<float>(ty),
                              static_cast<float>(tipW), static_cast<float>(tipH));
            float trad = pxf(7.5f);
            ui::drawSoftShadow(g, tr, trad, pxf(1.8f), 50);
            ui::fillRoundedRect(g, tr, trad, ui::colors::hudBgElevated(246));
            ui::strokeRoundedRect(g, tr, trad, ui::colors::hudBorder(48), 1.0f);
            ui::drawTextGdip(g, tr, tip, dpi, 11.5f, false, ui::colors::hudText(250),
                             Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter,
                             ui::uiFontFamily(), false);
        }
    }

    void preview(HWND window, HDC dc, RECT dirty, HRGN update = nullptr) const {
        const bool detecting = phase == Phase::Ready && IsRectEmpty(&selection);
        const int panel = window ? effects.panelSlot(window) : -1;
        const bool finished = panel >= 0 && effects.active() && !IsRectEmpty(&selection);
        // Outline the finished image and dim everything around it, including
        // the corners it rounds off. It rarely has the selection's proportions.
        const RECT visible = detecting ? suggested : finished ? effects.canvas(selection, dpi) : selection;
        int dw = dirty.right - dirty.left;
        int dh = dirty.bottom - dirty.top;
        if (dw <= 0 || dh <= 0) return;

        HDC target = backbuf ? backbuf->dc : dc;
        int savedTarget = SaveDC(target);
        IntersectClipRect(target, dirty.left, dirty.top, dirty.right, dirty.bottom);
        if (update) ExtSelectClipRgn(target, update, RGN_AND);

        // Blend the frozen image 1:1 over black. Stretching a single black pixel
        // across a multi-monitor DC is much slower even with a small clip region.
        RECT clear{};
        bool inside = !finished && IntersectRect(&clear, &dirty, &visible);
        if (!inside || !EqualRect(&clear, &dirty)) {
            int saved = SaveDC(target);
            if (inside) ExcludeClipRect(target, clear.left, clear.top, clear.right, clear.bottom);
            if (dimmed || !dim(target, dirty)) {
                BitBlt(target, dirty.left, dirty.top, dw, dh, dimmed ? dimmed->dc : source, dirty.left, dirty.top, SRCCOPY);
            }
            RestoreDC(target, saved);
        }
        if (inside) BitBlt(target, clear.left, clear.top, clear.right-clear.left, clear.bottom-clear.top,
                           source, clear.left, clear.top, SRCCOPY);

        // 3. Rendered annotations clipped to selection.
        RECT inkArea{};
        if (IntersectRect(&inkArea, &dirty, &selection) && !finished) {
            render(target, 0, 0, true);
        }

        // 4. High-DPI anti-aliased GDI+ chrome overlay.
        {
            Gdiplus::Graphics g(target);
            ui::initGraphics(g, true);
            // Keep edge and text antialiasing without gamma-correcting every HUD pixel.
            g.SetCompositingQuality(Gdiplus::CompositingQualityAssumeLinear);
            if (update) g.SetClip(update);
            else g.SetClip(ui::toRectF(dirty));

            if (!IsRectEmpty(&visible)) {
                if (finished && !IsRectEmpty(&inkArea)) {
                    if (auto output = flatten()) captureEffects::drawPreview(g, output->bitmap, visible);
                }
                // A stroked GDI+ path rasterizes its entire bounding box even for a
                // thin outline. Four pixel-aligned strips cost only the perimeter.
                int stroke = px(2);
                int l = std::max<LONG>(bounds.left, visible.left - stroke);
                int t = std::max<LONG>(bounds.top, visible.top - stroke);
                int r = std::min<LONG>(bounds.right, visible.right + stroke);
                int b = std::min<LONG>(bounds.bottom, visible.bottom + stroke);
                Gdiplus::Rect edges[] = {{l,t,r-l,stroke}, {l,b-stroke,r-l,stroke},
                                         {l,t,stroke,b-t}, {r-stroke,t,stroke,b-t}};
                Gdiplus::SolidBrush blueFrame(Gdiplus::Color(255, 51, 136, 255));
                g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
                g.FillRectangles(&blueFrame, edges, 4);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

                // Blue handles with a white outer rim, matching the AppKit selection.
                if (phase != Phase::Drawing && !finished &&
                    (selection.right - selection.left) >= px(10) &&
                    (selection.bottom - selection.top) >= px(10)) {
                    float hr = pxf(5.25f);
                    Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(88, 0, 0, 0));
                    Gdiplus::SolidBrush handleFill(Gdiplus::Color(255, 51, 136, 255));
                    Gdiplus::Pen handleRing(Gdiplus::Color(255, 255, 255, 255), pxf(1.5f));
                    for (POINT pt : handles()) {
                        float x = static_cast<float>(pt.x);
                        float y = static_cast<float>(pt.y);
                        g.FillEllipse(&shadowBrush, x - hr - 0.5f, y - hr + 1.0f, (hr + 0.5f) * 2.0f, (hr + 0.5f) * 2.0f);
                        g.FillEllipse(&handleFill, x - hr, y - hr, hr * 2.0f, hr * 2.0f);
                        g.DrawEllipse(&handleRing, x - hr, y - hr, hr * 2.0f, hr * 2.0f);
                    }
                }

                if (input && !IsRectEmpty(&inputBox)) {
                    ui::strokeRoundedRect(g, ui::toRectF(inputBox), pxf(4),
                                          Gdiplus::Color(185, 51, 136, 255), pxf(1));
                }

                drawSizePill(g, window, detecting ? visible : selection);
                if (!detecting && phase == Phase::Ready) {
                    drawToolbar(g);
                    pills.draw(g, barMonitor, effects, panel);
                }
            }

            drawMagnifier(target, g, window);
        }

        RestoreDC(target, savedTarget);
        if (backbuf) {
            BitBlt(dc, dirty.left, dirty.top, dw, dh, backbuf->dc, dirty.left, dirty.top, SRCCOPY);
        }
    }

    std::unique_ptr<Surface> flatten() const {
        const int w = selection.right - selection.left, h = selection.bottom - selection.top;
        auto crop = std::make_unique<Surface>(source, w, h);
        if (!crop->previous || !BitBlt(crop->dc, 0, 0, w, h, source, selection.left, selection.top, SRCCOPY) ||
            !render(crop->dc, selection.left, selection.top)) return nullptr;
        crop->detach();
        if (effects.active()) {
            auto image = effects.compose(crop->bitmap, dpi);
            if (!image) return nullptr;
            DeleteObject(crop->bitmap);
            crop->bitmap = image;
        }
        return crop;
    }

    bool snapshot(HWND window, CaptureAction output, const std::wstring& folder = {}) const {
        auto crop = flatten();
        if (!crop) {
            MessageBoxW(window, L"无法生成截图，请重试。", L"BloodSnap", MB_ICONWARNING);
            return false;
        }
        if (output == CaptureAction::Save || output == CaptureAction::SaveAs)
            return saveSelection(window, crop->bitmap, folder, output == CaptureAction::SaveAs);
        return deliver(window, crop->bitmap, output);
    }

    void usePill(HWND window, int slot, double step = 0) {
        endLabel(window, true);
        if (slot == 2) {
            effects.dismiss(window);
            POINT center{(selection.left + selection.right) / 2, (selection.top + selection.bottom) / 2};
            RECT frame = targets.at(center).rect;
            if (IsRectEmpty(&frame)) { MessageBeep(MB_ICONINFORMATION); return; }
            selection = frame;
            position(window, center);
        } else {
            RECT anchor = pills.slot(slot);
            MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
            effects.configure(window, anchor, slot, step, GetKeyState(VK_MENU) < 0);
        }
        updateHover(window, cursor, true);
        InvalidateRect(window, nullptr, FALSE);
    }

    void command(HWND window, Command cmd) {
        effects.dismiss(window);
        if (cmd == Command::Cancel) {
            action = CaptureAction::None;
            phase = Phase::Done;
            return;
        }
        if (phase != Phase::Ready || IsRectEmpty(&selection) || inDialog) return;
        endLabel(window, true);
        std::wstring destination;
        invalidateChrome(window, false);
        bool history = cmd == Command::Undo || cmd == Command::Redo;
        if (history) invalidateLast(window);
        switch (cmd) {
        case Command::Copy:      action = CaptureAction::Copy; break;
        case Command::Save:      action = CaptureAction::Save; destination = editorMenu::defaultFolder(); break;
        case Command::SaveAs:    action = CaptureAction::SaveAs; break;
        case Command::Pin:       action = CaptureAction::Pin; break;
        case Command::Text:      action = CaptureAction::Ocr; break;
        case Command::Formula:   action = CaptureAction::Formula; break;
        case Command::Translate: action = CaptureAction::Translate; break;
        case Command::Longshot:  action = CaptureAction::Longshot; break;
        case Command::Record:    action = CaptureAction::Record; break;
        case Command::Gif:       action = CaptureAction::Gif; break;
        case Command::More:
            inDialog = true;
            action = editorMenu::show(window, bar.slots.back(), destination);
            inDialog = false;
            hover = styleHover = -1;
            break;
        case Command::Undo: restore(window, false); break;
        case Command::Redo: restore(window, true); break;
        case Command::BlackFill:
            editingLast = false;
            tool = Command::Box;
            fillBox = true;
            fillColor = RGB(0,0,0);
            layoutStyleBar(barMonitor);
            break;
        case Command::Select:
            editingLast = false;
            tool = Command::Select;
            stylebar = {};
            styleItems.clear();
            break;
        default:
            editingLast = false;
            if (cmd == Command::Box && solidBox()) fillBox = false;
            else {
                tool = (tool == cmd) ? Command::Select : cmd;
                if (tool == Command::Box) fillBox = false;
                if (toolbarTool(tool) == Command::Mosaic) redaction = tool;
            }
            layoutStyleBar(barMonitor);
            break;
        }
        if (hover >= 0 && disabledTool(kToolbarItems[hover].command, !undo.empty(), !redo.empty())) hover = -1;
        if (phase == Phase::Done) return;
        if (hasCursor) { updateHover(window, cursor, true); setPointer(cursor); }
        if (liveAction(action)) {
            inDialog = true;
            if (selection.right - selection.left < 16 || selection.bottom - selection.top < 16) {
                MessageBoxW(window, L"请框选至少 16 × 16 像素。", L"BloodSnap", MB_ICONINFORMATION);
                action = CaptureAction::None;
            } else if ((!marks.empty() || effects.active()) && MessageBoxW(window,
                    L"长截图和录屏将重新采集选区内的桌面，当前标注、遮挡及美化效果不会保留。继续吗？",
                    L"BloodSnap", MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONWARNING) != IDOK) {
                action = CaptureAction::None;
            }
            inDialog = false;
        } else if (action == CaptureAction::Save || action == CaptureAction::SaveAs || action == CaptureAction::Copy) {
            inDialog = true;
            if (!snapshot(window, action, destination)) action = CaptureAction::None;
            inDialog = false;
        }
        if (action != CaptureAction::None) phase = Phase::Done;
        else {
            if (history) invalidateLast(window);
            invalidateChrome(window, false);
        }
    }

    void drag(POINT p, bool constrain = false) {
        p.x = std::clamp(p.x, 0L, bounds.right - 1);
        p.y = std::clamp(p.y, 0L, bounds.bottom - 1);
        if (phase == Phase::Selecting && handleIndex >= 0) {
            // Always measure from the initial grab, including its offset from the handle.
            auto [l,t,r,b] = original;
            auto box = bs_annotation_resize(handleIndex, l,t,r,b, p.x-origin.x, p.y-origin.y,
                                            bounds.right, bounds.bottom);
            selection = {LONG(box.x), LONG(box.y), LONG(box.x+box.w), LONG(box.y+box.h)};
        } else if (phase == Phase::Selecting) {
            if (std::abs(p.x - origin.x) >= px(4) || std::abs(p.y - origin.y) >= px(4)) pendingClick = {};
            selection = IsRectEmpty(&pendingClick) ? span(origin, p) : pendingClick;
        } else {
            auto& points = marks.back().points;
            if (freehand(tool)) {
                if (points.back().x != p.x || points.back().y != p.y) points.push_back(p);
            } else {
                if (constrain) {
                    const auto a = points.front();
                    auto delta = bs_annotation_constrain(int(tool), p.x - a.x, p.y - a.y);
                    p = {a.x + std::lround(delta.x), a.y + std::lround(delta.y)};
                }
                points.back() = p;
            }
        }
    }

    void setPointer(POINT p) const {
        const LPCWSTR cursors[] = {IDC_SIZENWSE, IDC_SIZENS, IDC_SIZENESW, IDC_SIZEWE};
        LPCWSTR shape = tool == Command::Select ? IDC_ARROW : IDC_CROSS;
        if (draggingBar) shape = IDC_SIZEALL;
        else if (draggingSize) shape = IDC_SIZEWE;
        else if (phase == Phase::Selecting && handleIndex >= 0) {
            if (handleIndex == 8) shape = IDC_SIZEALL;
            else if (handleIndex % 2) shape = cursors[handleIndex % 4];
            else {
                bool left = selection.right == (handleIndex == 0 || handleIndex == 6 ? original.right : original.left);
                bool top = selection.bottom == (handleIndex <= 2 ? original.bottom : original.top);
                shape = left == top ? IDC_SIZENWSE : IDC_SIZENESW;
            }
        } else if (phase == Phase::Ready && !IsRectEmpty(&selection)) {
            if (pills.hit(p) >= 0) shape = IDC_HAND;
            else if (bar.grip(p)) shape = IDC_SIZEALL;
            else if (bar.hit(p, !undo.empty(), !redo.empty()) >= 0 || hitStyleBar(p) >= 0) shape = IDC_HAND;
            else if (PtInRect(&bar.frame, p) || PtInRect(&stylebar, p)) shape = IDC_ARROW;
            else if (int edge = handleAt(p); edge >= 0) {
                shape = cursors[edge % 4];
            } else if ((tool == Command::Label && PtInRect(&selection, p)) || labelAt(p)) shape = IDC_IBEAM;
            else if (tool == Command::Select && PtInRect(&selection, p)) shape = IDC_SIZEALL;
        }
        SetCursor(LoadCursorW(nullptr, shape));
    }

    void updateHover(HWND window, POINT p, bool inside) {
        bool ready = inside && !draggingBar && !draggingSize && !inDialog && phase == Phase::Ready;
        int next = ready ? bar.hit(p, !undo.empty(), !redo.empty()) : -1;
        int style = ready ? hitStyleBar(p) : -1;
        int pill = ready ? pills.hit(p) : -1;
        if (pills.hover != pill) {
            pills.hover = pill;
            RECT column = pills.frame;
            InflateRect(&column, px(250), px(4));
            InvalidateRect(window, &column, FALSE);
        }
        if (hover == next && styleHover == style) return;
        hover = next;
        styleHover = style;
        RECT dirty{};
        UnionRect(&dirty, &bar.frame, &stylebar);
        // Include old and new tooltip pills, including when the style row is above the bar.
        InflateRect(&dirty, px(240), px(46));
        InvalidateRect(window, &dirty, FALSE);
    }

    RECT targetAt(POINT p) {
        if (!capturePrefs.smartWindow) { detector.clear(); return {}; }
        return detector.detect(targets, p, source, bounds, dpi, liveAction(onSelect) ? 16 : 8);
    }

    void cancelEdge(HWND window) {
        if (hoverDue) KillTimer(window, edgeTimer);
        hoverDue = 0;
    }

    void cancelDetection(HWND window) {
        cancelEdge(window);
        if (probeScheduled) KillTimer(window, windowSnap::queryTimer);
        probeScheduled = false;
    }

    bool detecting() const {
        return capturePrefs.smartWindow && hasCursor && phase == Phase::Ready && IsRectEmpty(&selection);
    }

    // Sample accessibility independently of drawing. Never wait for a provider
    // before presenting a native window, button or visual card.
    void scheduleDetection(HWND window) {
        if (detecting() && detector.root.window && !probeScheduled && !detector.pending)
            probeScheduled = SetTimer(window, windowSnap::queryTimer, probeDelay, nullptr) != 0;
    }

    void followTarget(HWND window, RECT next) {
        if (!IsRectEmpty(&suggested) && !EqualRect(&suggested, &next)) {
            RECT overlap{};
            bool expands = IsRectEmpty(&next) ||
                (IntersectRect(&overlap, &suggested, &next) && EqualRect(&overlap, &suggested));
            // A narrow boundary band absorbs pointer jitter. Keep a usable
            // center even on tiny native controls at high DPI.
            RECT center = next;
            int inset = std::min<int>(px(2), std::min(next.right-next.left, next.bottom-next.top) / 4);
            InflateRect(&center, -inset, -inset);
            if (expands || !PtInRect(&center, cursor)) {
                ULONGLONG now = GetTickCount64();
                if (!hoverDue || !EqualRect(&deferred, &next)) {
                    deferred = next;
                    hoverDue = now + edgeDelay;
                    if (SetTimer(window, edgeTimer, edgeDelay, nullptr)) return;
                } else if (now < hoverDue) return;
            }
        }
        cancelEdge(window);
        suggested = next;
    }

    void refreshTarget(HWND window) {
        RECT old = suggested;
        followTarget(window, targetAt(cursor));
        if (!EqualRect(&old, &suggested)) invalidateSelection(window, old, suggested, cursor);
    }

    // Repaint the part of r outside the unchanged interior. Keep each strip
    // separate so a moving corner never dirties the whole virtual desktop.
    static void invalidateOutside(HWND window, RECT r, RECT interior) {
        RECT keep{};
        if (!IntersectRect(&keep, &r, &interior)) {
            InvalidateRect(window, &r, FALSE);
            return;
        }
        for (RECT strip : {RECT{r.left,r.top,r.right,keep.top}, RECT{r.left,keep.bottom,r.right,r.bottom},
                           RECT{r.left,keep.top,keep.left,keep.bottom}, RECT{keep.right,keep.top,r.right,keep.bottom}})
            if (!IsRectEmpty(&strip)) InvalidateRect(window, &strip, FALSE);
    }

    // Call before and after changing mode or relocating controls. The size
    // badge can move when either toolbar would cover it.
    void invalidateChrome(HWND window, bool includeHandles = true) const {
        if (IsRectEmpty(&selection)) return;
        auto damage = [&](RECT r, int dx, int dy) {
            if (IsRectEmpty(&r)) return;
            InflateRect(&r, px(dx), px(dy));
            InvalidateRect(window, &r, FALSE);
        };
        wchar_t label[64];
        damage(sizePill(window, selection, label), 2, 2);
        if (phase == Phase::Ready) {
            RECT row{};
            UnionRect(&row, &bar.frame, &stylebar);
            damage(row, hover >= 0 ? 240 : 10, hover >= 0 ? 46 : 10);
            damage(pills.frame, pills.hover >= 0 ? 250 : 4, 4);
        }
        if (includeHandles && phase != Phase::Drawing) {
            for (POINT pt : handles()) damage(span(pt, pt), 10, 10);
        }
    }

    void invalidateSelection(HWND window, RECT before, RECT after, POINT previousCursor) {
        if (!EqualRect(&before, &after)) {
            int pad = px(10);
            RECT interior{};
            if (IntersectRect(&interior, &before, &after)) InflateRect(&interior, -pad, -pad);
            for (RECT r : {before, after}) {
                if (IsRectEmpty(&r)) continue;
                wchar_t label[64];
                RECT badge = sizePill(window, r, label);
                InflateRect(&badge, 2, 2);
                InvalidateRect(window, &badge, FALSE);
                InflateRect(&r, pad, pad);
                invalidateOutside(window, r, interior);
            }
        }
        if (capturePrefs.magnifier) {
            RECT oldLens = lensRect(window, previousCursor);
            for (RECT lens : {oldLens, lensRect(window, cursor, &lensSide)}) {
                InflateRect(&lens, px(10), px(10));
                InvalidateRect(window, &lens, FALSE);
            }
        }
    }

    void moveDetector(HWND window, POINT before, bool wasInside) {
        bool changedMonitor = !PtInRect(&detectorMonitor, cursor);
        if (changedMonitor) {
            detectorMonitor = monitorBoundsAt(window, cursor);
            dpi = monitorDpi(window, cursor);
            lensSide = {};
            lensRect(window, cursor, &lensSide);
        }
        RECT old = suggested;
        if (!capturePrefs.smartWindow) {
            cancelDetection(window);
            detector.clear();
            suggested = {};
        } else if (changedMonitor || before.x != cursor.x || before.y != cursor.y || !wasInside) {
            followTarget(window, targetAt(cursor));
            scheduleDetection(window);
        }
        if (changedMonitor) InvalidateRect(window, nullptr, FALSE);
        else invalidateSelection(window, old, suggested, before);
    }

    LRESULT handle(HWND window, UINT msg, WPARAM key, LPARAM data) {
        POINT p{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        const POINT previousCursor = cursor;
        const bool wasInside = hasCursor;
        switch (msg) {
        case WM_DPICHANGED:
            detectorMonitor = {};
            if (!IsRectEmpty(&bar.frame)) {
                POINT at{bar.frame.left, bar.frame.top};
                layoutBar(window, at);
                bar.move(at.x, at.y, barMonitor);
                layoutStyleBar(barMonitor);
                if (input) resizeLabel(window);
                hover = styleHover = -1;
            }
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(key) == window && LOWORD(data) == HTCLIENT) {
                POINT point{};
                if (GetCursorPos(&point) && ScreenToClient(window, &point)) {
                    setPointer(point);
                    return TRUE;
                }
            }
            break;
        case WM_TIMER:
            if (key == edgeTimer) {
                if (hoverDue && detecting() && GetTickCount64() >= hoverDue) refreshTarget(window);
                return 0;
            }
            if (key != windowSnap::queryTimer) break;
            KillTimer(window, windowSnap::queryTimer);
            if (probeScheduled && detecting()) detector.request(window, cursor, targets.desktop);
            probeScheduled = false;
            return 0;
        case windowSnap::readyMessage: {
            bool current = detector.receive(cursor);
            if (detecting()) {
                if (current) refreshTarget(window);
                else scheduleDetection(window);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            cancelDetection(window);
            trackingLeave = hasCursor = false;
            updateHover(window, {}, false);
            if (IsRectEmpty(&selection)) {
                invalidateSelection(window, suggested, {}, cursor);
                detector.clear();
                suggested = {};
            } else if (phase == Phase::Selecting) {
                invalidateSelection(window, selection, selection, cursor);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            // BeginPaint clips the window DC but rcPaint loses the holes between
            // dirty strips. Keep them on the offscreen buffer as well.
            HRGN update = CreateRectRgn(0, 0, 0, 0);
            bool complex = update && GetUpdateRgn(window, update, FALSE) == COMPLEXREGION;
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            if (IsRectEmpty(&bar.frame) && IsRectEmpty(&detectorMonitor)) dpi = ui::windowDpi(window);
            preview(window, dc, paint.rcPaint, complex ? update : nullptr);
            EndPaint(window, &paint);
            if (update) DeleteObject(update);
            return 0;
        }
        case WM_COMMAND:
            if (input && reinterpret_cast<HWND>(data) == input && HIWORD(key) == EN_CHANGE) {
                resizeLabel(window);
                return 0;
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC edc = reinterpret_cast<HDC>(key);
            SetTextColor(edc, inkColor);
            SetBkMode(edc, TRANSPARENT);
            SetBrushOrgEx(edc, 0, 0, nullptr);
            return reinterpret_cast<LRESULT>(inputBrush ? inputBrush : GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_ACTIVATE:
            if (LOWORD(key) == WA_INACTIVE && !inDialog && phase != Phase::Done) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            break;
        case WM_WTSSESSION_CHANGE:
            if (key == WTS_SESSION_LOCK || key == WTS_REMOTE_DISCONNECT || key == WTS_CONSOLE_DISCONNECT) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_CLOSE:
            command(window, Command::Cancel);
            return 0;
        case WM_RBUTTONDOWN:
            if (phase == Phase::Ready && pills.hit(p) == 2) { usePill(window, 3); return 0; }
            if (effects.dismiss(window)) return 0;
            if (input) {
                endLabel(window, false);
                return 0;
            }
            command(window, Command::Cancel);
            return 0;
        case WM_KEYDOWN: {
            // Holding Enter after committing a label must not also copy the capture.
            if ((data & (1L << 30)) && (key == VK_RETURN || key == VK_ESCAPE)) return 0;
            if (key == VK_ESCAPE && effects.dismiss(window)) return 0;
            if (phase == Phase::Ready && !IsRectEmpty(&selection) && !draggingBar && !draggingSize &&
                GetKeyState(VK_CONTROL) >= 0 && (key == 'J' || key == 'G' || (key == 'F' && GetKeyState(VK_SHIFT) < 0))) {
                usePill(window, key == 'J' ? 1 : key == 'G' ? 3 : 2);
                return 0;
            }
            Command cmd{};
            if (editorShortcut(static_cast<int>(key), GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0, cmd)) {
                if ((!draggingBar && !draggingSize) || cmd == Command::Cancel) command(window, cmd);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            if (phase == Phase::Ready) {
                ScreenToClient(window, &p);
                int delta = GET_WHEEL_DELTA_WPARAM(key);
                if (IsRectEmpty(&selection)) {
                    if (capturePrefs.smartWindow) {
                        RECT previous = suggested;
                        cancelDetection(window);
                        suggested = detector.step(targetAt(p), delta < 0);
                        invalidateSelection(window, previous, suggested, cursor);
                    }
                    return 0;
                }
                if (int i = pills.hit(p); i >= 0) {
                    if (i < 2 && delta) usePill(window, i, .05 * delta / WHEEL_DELTA);
                    return 0;
                }
                if (effects.panelSlot(window) >= 0 || solidBox()) return 0;
                setSize(activeSize() + (delta > 0 ? 1 : -1));
                updateStyle(window);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            if (phase != Phase::Ready || inDialog) return 0;
            cursor = p;
            hasCursor = true;
            updateHover(window, p, true);
            if (input && PtInRect(&inputBox, p)) return 0;
            // A wrapped toolbar can overlap the vertical effect pills at high DPI.
            // Keep toolbar and style controls reachable when their rectangles meet.
            const bool onBar = PtInRect(&bar.frame, p);
            const bool onStyleBar = !IsRectEmpty(&stylebar) && PtInRect(&stylebar, p);
            if (!onBar && !onStyleBar) {
                if (int i = pills.hit(p); i >= 0) { usePill(window, i); return 0; }
            }
            if (effects.dismiss(window) && !onBar && !onStyleBar) return 0;
            if (onStyleBar) {
                int si = hitStyleBar(p);
                if (si >= 0) {
                    const auto item = styleItems[static_cast<size_t>(si)];
                    switch (item.kind) {
                    case StyleItem::Kind::Thickness: setSize(presetSize(item.value)); break;
                    case StyleItem::Kind::Slider:
                        sliderCheckpoint = false;
                        draggingSize = true;
                        SetCapture(window);
                        slide(p.x);
                        break;
                    case StyleItem::Kind::BoxMode:
                        invalidateChrome(window, false);
                        fillBox = item.value != 0;
                        layoutStyleBar(barMonitor);
                        invalidateChrome(window, false);
                        break;
                    case StyleItem::Kind::CustomColor: chooseBoxColor(window); break;
                    case StyleItem::Kind::Color: activeColor() = kPalette[item.value]; break;
                    case StyleItem::Kind::Tool:
                        editingLast = false;
                        tool = Command(item.value);
                        if (toolbarTool(tool) == Command::Mosaic) redaction = tool;
                        InvalidateRect(window, &bar.frame, FALSE);
                        break;
                    }
                    updateStyle(window);
                }
                return 0;
            }
            endLabel(window, true);
            if (bar.grip(p)) {
                invalidateChrome(window, false);
                draggingBar = true;
                gripOffset = {p.x - bar.frame.left, p.y - bar.frame.top};
                hover = styleHover = -1;
                SetCapture(window);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return 0;
            }
            if (!IsRectEmpty(&bar.frame) && PtInRect(&bar.frame, p)) {
                int i = bar.hit(p, !undo.empty(), !redo.empty());
                if (i >= 0) {
                    auto cmd = kToolbarItems[i].command;
                    if (cmd == Command::Record && GetKeyState(VK_MENU) < 0) cmd = Command::Gif;
                    if (cmd == Command::Mosaic) cmd = redaction;
                    command(window, cmd);
                }
                return 0;
            }

            RECT previous = IsRectEmpty(&selection) ? suggested : selection;
            handleIndex = handleAt(p);
            if (handleIndex < 0) {
                if (auto index = labelAt(p)) {
                    beginLabel(window, p, index);
                    return 0;
                }
            }
            if (!IsRectEmpty(&selection) && (handleIndex >= 0 || tool == Command::Select || !PtInRect(&selection, p))) {
                invalidateChrome(window);
                if (handleIndex < 0) {
                    auto [l,t,r,b] = selection;
                    handleIndex = bs_annotation_handle(l,t,r,b,p.x,p.y);
                    // Include the clicked pixel. A subsequent drag keeps the far edge fixed.
                    RECT pixel = span(p,p);
                    UnionRect(&selection, &selection, &pixel);
                }
                original = selection;
                origin = p;
                phase = Phase::Selecting;
                setPointer(p);
            } else if (IsRectEmpty(&selection)) {
                invalidateChrome(window);
                if (!marks.empty()) InvalidateRect(window, &selection, FALSE);
                editingLast = false;
                marks.clear();
                undo.clear();
                redo.clear();
                stylebar = {};
                styleItems.clear();
                origin = p;
                pendingClick = {};
                if (capturePrefs.smartWindow) {
                    // During a gap or edge crossing, click the actual point even
                    // if the previous outline is still on screen.
                    bool settled = !hoverDue && wasInside && previousCursor.x == p.x && previousCursor.y == p.y;
                    pendingClick = settled && PtInRect(&suggested, p) ? suggested : targetAt(p);
                }
                cancelDetection(window);
                detector.clear(); suggested = {};
                pills = {};
                bar = {};
                hover = styleHover = -1;
                selection = IsRectEmpty(&pendingClick) ? span(p, p) : pendingClick;
                phase = Phase::Selecting;
            } else if (tool == Command::Label) {
                editingLast = false;
                beginLabel(window, p);
                return 0;
            } else {
                editingLast = false;
                invalidateChrome(window);
                int number = tool == Command::Step ? nextStep() : 1;
                marks.push_back({tool, {p}, {}, thickness, activeColor(), px(fontSize), number, dpi / 96.f, solidBox()});
                if (!freehand(tool)) marks.back().points.push_back(p);
                phase = Phase::Drawing;
            }
            SetCapture(window);
            invalidateChrome(window);
            if (phase == Phase::Selecting) invalidateSelection(window, previous, selection, previousCursor);
            else {
                RECT dot = span(p, p);
                int pad = px(std::max(28, thickness * 6 + 16));
                InflateRect(&dot, pad, pad);
                InvalidateRect(window, &dot, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!trackingLeave) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                trackingLeave = TrackMouseEvent(&track) != FALSE;
            }
            [[fallthrough]];
        case WM_LBUTTONUP:
            cursor = p;
            hasCursor = true;
            if (draggingSize) {
                slide(p.x);
                updateStyle(window);
                if (msg == WM_LBUTTONUP) {
                    draggingSize = false;
                    ReleaseCapture();
                    updateHover(window, p, true);
                    setPointer(p);
                }
                return 0;
            }
            if (draggingBar) {
                UINT previousDpi = dpi;
                invalidateChrome(window, false);
                if (!PtInRect(&barMonitor, p)) {
                    layoutBar(window, p);
                    gripOffset.x = MulDiv(gripOffset.x, dpi, previousDpi);
                    gripOffset.y = std::min(bar.frame.bottom - 1, LONG(MulDiv(gripOffset.y, dpi, previousDpi)));
                }
                bar.move(p.x - gripOffset.x, p.y - gripOffset.y, barMonitor);
                layoutStyleBar(barMonitor);
                if (msg == WM_LBUTTONUP) {
                    draggingBar = false;
                    ReleaseCapture();
                    updateHover(window, p, true);
                    setPointer(p);
                }
                if (dpi != previousDpi) InvalidateRect(window, nullptr, FALSE);
                else invalidateChrome(window, false);
                return 0;
            }
            if (phase == Phase::Ready) {
                if (IsRectEmpty(&selection)) {
                    moveDetector(window, previousCursor, wasInside);
                    setPointer(p);
                    return 0;
                }
                updateHover(window, p, true);
                setPointer(p);
            } else if (phase == Phase::Selecting || phase == Phase::Drawing) {
                if (phase == Phase::Drawing) {
                    const auto& points = marks.back().points;
                    POINT last = points.back();
                    drag(p, (key & MK_SHIFT) != 0);
                    if (tool == Command::Box && !marks.back().filled) {
                        int pad = px(marks.back().thickness + 3);
                        for (POINT end : {last, points.back()}) {
                            RECT outer = span(points.front(), end), inner = outer;
                            InflateRect(&outer, pad, pad);
                            InflateRect(&inner, -pad, -pad);
                            invalidateOutside(window, outer, inner);
                        }
                    } else if (tool == Command::Blur) {
                        // Pixels blurred before and after the move are the same.
                        RECT before = span(points.front(), last), after = span(points.front(), points.back());
                        invalidateOutside(window, before, after);
                        invalidateOutside(window, after, before);
                    } else {
                        RECT dirty = span(last, points.back());
                        if (!freehand(tool)) {
                            RECT previous = span(points.front(), last);
                            UnionRect(&dirty, &dirty, &previous);
                        }
                        int pad = px(std::max(28, marks.back().thickness * 6 + 16));
                        InflateRect(&dirty, pad, pad);
                        InvalidateRect(window, &dirty, FALSE);
                    }
                    if (msg == WM_LBUTTONUP) {
                        invalidateChrome(window);
                        // A click without a drawable shape must not consume an undo or discard redo.
                        LONG dx = points.back().x - points.front().x;
                        LONG dy = points.back().y - points.front().y;
                        // A filled redaction can be a single pixel wide or high.
                        if (marks.back().filled ? (!dx && !dy) : !bs_annotation_keep(int(tool), dx, dy)) {
                            marks.pop_back();
                        } else {
                            committed();
                        }
                        phase = Phase::Ready;
                        hover = -1;
                        styleHover = -1;
                        ReleaseCapture();
                        invalidateChrome(window);
                    }
                } else {
                    RECT previous = selection;
                    drag(p);
                    if (handleIndex >= 0) setPointer(p);
                    invalidateSelection(window, previous, selection, previousCursor);
                    if (msg == WM_LBUTTONUP) {
                        invalidateChrome(window);
                        UINT previousDpi = dpi;
                        handleIndex = -1;
                        pendingClick = {};
                        if (onSelect != CaptureAction::None) {
                            action = onSelect;
                        } else {
                            position(window, p);
                        }
                        phase = action != CaptureAction::None ? Phase::Done : Phase::Ready;
                        hover = -1;
                        styleHover = -1;
                        ReleaseCapture();
                        if (phase == Phase::Ready) {
                            updateHover(window, p, true);
                            setPointer(p);
                            if (dpi != previousDpi) InvalidateRect(window, nullptr, FALSE);
                            else invalidateChrome(window);
                        }
                    }
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            draggingSize = draggingBar = false;
            if (phase == Phase::Selecting || phase == Phase::Drawing) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_DESTROY:
            phase = Phase::Done;
            return 0;
        }
        return DefWindowProcW(window, msg, key, data);
    }
};

LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM key, LPARAM data) {
    if (msg == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(data);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!editor) return DefWindowProcW(window, msg, key, data);
    LRESULT result = editor->handle(window, msg, key, data);
    // WM_PAINT normally waits behind queued input. Present the latest pointer state
    // before dispatching the next event, without invalidating an unchanged frame.
    if (editor->phase != Phase::Done && (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE ||
        msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN ||
        msg == windowSnap::readyMessage || (msg == WM_TIMER && key == Editor::edgeTimer))) {
        if (GetUpdateRect(window, nullptr, FALSE)) UpdateWindow(window);
    }
    return result;
}

CaptureAction failure() {
    MessageBoxW(nullptr, L"截图处理失败，请重试。", L"BloodSnap", MB_OK | MB_ICONERROR | MB_TOPMOST);
    return CaptureAction::None;
}
} // namespace

bool renderEditorPreview(HDC dc, int dpi) {
    if (!dc || dpi <= 0) return false;
    EditorBar bar;
    bar.layout(dpi, ui::px(bsui::editorWidth, dpi));
    Gdiplus::Graphics g(dc);
    if (g.GetLastStatus() != Gdiplus::Ok) return false;
    ui::initGraphics(g, true);
    bar.paint(g, Command::Select, -1, false, false, 1);
    return g.GetLastStatus() == Gdiplus::Ok;
}

bool renderSelectionPreview(HDC dc, int dpi, int stage) {
    auto px = [dpi](int n) { return ui::px(n, dpi); };
    RECT bounds{0, 0, px(992), px(520)};
    Surface desktop(dc, bounds.right, bounds.bottom);
    if (!desktop.previous) return false;
    RECT frame{px(194), px(84), px(872), px(393)};
    {
        using namespace Gdiplus;
        Graphics g(desktop.dc);
        ui::initGraphics(g, true);
        g.Clear(Color(0xffdae6f4));
        auto card = ui::toRectF(frame);
        ui::drawSoftShadow(g, card, float(px(12)), float(px(8)), 85);
        ui::fillRoundedRect(g, card, float(px(12)), Color(0xfffafafa));
        auto text = [&](int y, const wchar_t* label, bool title) {
            RectF row(float(px(232)),float(px(y)),float(px(575)),float(px(50)));
            ui::drawTextGdip(g, row, label, dpi, title ? 24 : 17, title, Color(0xff233a55));
        };
        text(109, L"周末徒步计划", true);
        text(183, L"集合时间         星期六  08:30", false);
        text(246, L"集合地点         湖畔公园北门", false);
        text(309, L"随身物品         水壶、雨衣、地图", false);
        SolidBrush rule(Color(0xffe4eaf1));
        g.FillRectangle(&rule, px(232), px(166), px(594), px(1));
        if (stage == 2) {
            // A custom-drawn card without a native child or accessibility node.
            RectF panel(float(px(568)),float(px(197)),float(px(252)),float(px(135)));
            ui::fillRoundedRect(g, panel, float(px(9)), Color(0xffd1e5ff));
            ui::drawTextGdip(g, RectF(float(px(588)),float(px(213)),float(px(202)),float(px(35))),
                             L"出发提醒", dpi, 18, true, Color(0xff163662));
            ui::drawTextGdip(g, RectF(float(px(588)),float(px(267)),float(px(202)),float(px(32))),
                             L"提前 10 分钟到达", dpi, 15, false, Color(0xff375777));
        }
    }
    Editor editor(desktop.dc, bounds);
    editor.dpi = dpi;
    editor.cursor = stage == 2 ? POINT{px(786), px(250)} : POINT{px(620), px(189)};
    editor.hasCursor = true;
    if (stage) {
        editor.targets.windows.push_back({nullptr, frame});
        editor.suggested = editor.targetAt(editor.cursor);
    } else {
        editor.selection = frame;
        editor.barMonitor = bounds;
        editor.bar.layout(dpi, bounds.right - px(16));
        editor.bar.move(frame.right - editor.bar.frame.right, frame.bottom + px(12), bounds);
        editor.layoutStyleBar(bounds);
    }
    editor.preview(nullptr, dc, bounds);
    return true;
}

bool renderAnnotationPreview(HDC dc, int dpi) {
    if (!dc || dpi <= 0) return false;
    auto px = [dpi](int v) { return ui::px(v, dpi); };
    RECT canvas{0, 0, px(740), px(380)};
    {
        using namespace Gdiplus;
        Graphics g(dc);
        if (g.GetLastStatus() != Ok) return false;
        ui::initGraphics(g, true);
        g.Clear(Color(0xffeef4fb));
        float scale = dpi / 96.f;
        auto rect = [scale](int x, int y, int w, int h) { return RectF(x * scale, y * scale, w * scale, h * scale); };
        ui::fillRoundedRect(g, rect(20, 20, 700, 340), 16 * scale, Color(0xffffffff));
        auto text = [&](int x, int y, const wchar_t* label, int size, bool bold, Color color) {
            ui::drawTextGdip(g, rect(x, y, 320, 36), label, dpi, float(size), bold, color,
                             StringAlignmentNear, StringAlignmentCenter, ui::uiFontFamily(), false);
        };
        Color title(0xff172f4d), muted(0xff64758a);
        text(58, 45, L"周末徒步计划", 26, true, title);
        SolidBrush rule(Color(0xffe2eaf3));
        g.FillRectangle(&rule, rect(58, 101, 622, 1));
        text(58, 133, L"集合时间", 17, false, muted);
        text(170, 133, L"星期六  08:30", 19, true, title);
        text(58, 206, L"集合地点", 17, false, muted);
        text(170, 206, L"湖畔公园北门", 19, true, title);
        text(58, 279, L"随身物品", 17, false, muted);
        text(170, 279, L"水壶、雨衣、地图", 19, true, title);
        if (g.GetLastStatus() != Ok) return false;
    }

    // Use the same Mark path as the interactive preview and exported crop.
    Mark samples[] = {
        {Command::Brush, {{58, 87}, {84, 85}, {118, 86}, {147, 84}, {170, 85}, {191, 84}, {211, 87}}, {}, 3, kPalette[4]},
        {Command::Box, {{156, 127}, {314, 175}}, {}, 3, kPalette[0]},
        {Command::Step, {{424, 151}, {329, 151}}, {}, 4, kPalette[0], 19, 1},
        {Command::Label, {{452, 136}, {701, 136}}, L"提前十分钟到达", 3, kPalette[0], 19},
        {Command::Oval, {{150, 196}, {306, 252}}, {}, 3, kPalette[4]},
        {Command::Arrow, {{396, 224}, {321, 224}}, {}, 4, kPalette[4]},
        {Command::Step, {{424, 224}}, {}, 4, kPalette[4], 19, 2},
        {Command::Label, {{452, 210}, {701, 210}}, L"从北门进入\r\n在指示牌旁集合", 3, kPalette[4], 19},
        {Command::Highlight, {{168, 300}, {224, 299}, {279, 300}, {322, 298}}, {}, 5, kPalette[2]},
        {Command::Brush, {{347, 295}, {356, 305}, {367, 291}, {382, 279}}, {}, 4, kPalette[3]}
    };
    for (auto& mark : samples) {
        mark.scale = dpi / 96.f;
        mark.fontSize = px(mark.fontSize);
        for (auto& p : mark.points) p = {px(p.x), px(p.y)};
        if (!mark.paint(dc, dc, 0, 0, canvas)) return false;
    }
    return true;
}

CaptureAction editCapture(HINSTANCE instance, HBITMAP desktop, RECT virtualBounds, bool fullScreen, CaptureAction onSelect, RECT& region) {
    int w = virtualBounds.right - virtualBounds.left;
    int h = virtualBounds.bottom - virtualBounds.top;
    if (!desktop || w <= 0 || h <= 0) return failure();
    Surface source(nullptr, w, h, desktop);
    if (!source.previous) return failure();

    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = procedure;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"BloodSnap.CaptureEditor";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return failure();

    Editor editor(source.dc, {0, 0, w, h}, fullScreen);
    editor.onSelect = onSelect;
    editor.targets.scan(virtualBounds);
    HWND window = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls.lpszClassName, L"BloodSnap 截图", WS_POPUP | WS_CLIPCHILDREN,
        virtualBounds.left, virtualBounds.top, w, h, nullptr, nullptr, instance, &editor);
    if (!window) return failure();

    POINT initialCursor{};
    if (GetCursorPos(&initialCursor)) {
        ScreenToClient(window, &initialCursor);
        editor.cursor = initialCursor;
        editor.hasCursor = true;
        if (!fullScreen) {
            editor.detectorMonitor = editor.monitorBoundsAt(window, initialCursor);
            editor.dpi = editor.monitorDpi(window, initialCursor);
            editor.lensRect(window, initialCursor, &editor.lensSide);
            editor.suggested = editor.targetAt(initialCursor);
            editor.scheduleDetection(window);
        }
    }

    if (fullScreen) {
        editor.selection = editor.bounds;
        editor.position(window, editor.hasCursor ? editor.cursor : POINT{w / 2, h / 2});
    }

    HMODULE wts = LoadLibraryExW(L"wtsapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (wts) {
        auto subscribe = reinterpret_cast<decltype(&WTSRegisterSessionNotification)>(
            reinterpret_cast<void*>(GetProcAddress(wts, "WTSRegisterSessionNotification")));
        if (subscribe) subscribe(window, NOTIFY_FOR_THIS_SESSION);
    }

    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(window);
    UpdateWindow(window);

    MSG message{};
    bool failed = false;
    while (editor.phase != Phase::Done) {
        int status = GetMessageW(&message, nullptr, 0, 0);
        if (status <= 0) {
            if (!status) PostQuitMessage(static_cast<int>(message.wParam));
            else failed = true;
            break;
        }
        if (editor.input && message.hwnd == editor.input && !editor.composing && message.message == WM_KEYDOWN &&
            (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE)) {
            if (message.wParam == VK_RETURN && GetKeyState(VK_SHIFT) < 0) {
                SendMessageW(editor.input, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"\r\n"));
            } else {
                editor.endLabel(window, message.wParam == VK_RETURN);
            }
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (GetCapture() == window) ReleaseCapture();
    ShowWindow(window, SW_HIDE);

    if (wts) {
        auto unsubscribe = reinterpret_cast<decltype(&WTSUnRegisterSessionNotification)>(
            reinterpret_cast<void*>(GetProcAddress(wts, "WTSUnRegisterSessionNotification")));
        if (unsubscribe) unsubscribe(window);
        FreeLibrary(wts);
    }

    const auto result = editor.action;
    if (liveAction(result)) {
        region = editor.selection;
        OffsetRect(&region, virtualBounds.left, virtualBounds.top);
    } else if (result != CaptureAction::None && result != CaptureAction::Copy &&
               result != CaptureAction::Save && result != CaptureAction::SaveAs) {
        if (!editor.snapshot(window, result)) failed = true;
    }
    DestroyWindow(window);
    return failed ? failure() : result;
}
