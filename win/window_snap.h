#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <vector>
#include "snap_accessibility.h"
#include "snap_pixels.h"

// Keep the Z order and visible frame bounds of the frozen desktop. Looking up
// WindowFromPoint after showing the topmost editor would find the editor itself.
namespace windowSnap {
struct Candidate { HWND window; RECT rect; };
struct Index {
    RECT desktop{};
    std::vector<Candidate> windows;

    static BOOL CALLBACK collect(HWND window, LPARAM param) {
        auto& index = *reinterpret_cast<Index*>(param);
        if (!(GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE) || IsIconic(window) ||
            window == GetShellWindow() || (GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) return TRUE;
        wchar_t cls[128]{};
        GetClassNameW(window, cls, 128);
        for (auto name : {L"Progman", L"WorkerW", L"SysShadow", L"tooltips_class32", L"BloodSnap.CaptureEditor"})
            if (!lstrcmpiW(name, cls)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
        RECT frame{};
        if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame)) || IsRectEmpty(&frame)) {
            if (!GetWindowRect(window, &frame)) return TRUE;
        }
        if (IntersectRect(&frame, &frame, &index.desktop) && frame.right - frame.left >= 8 && frame.bottom - frame.top >= 8) {
            OffsetRect(&frame, -index.desktop.left, -index.desktop.top);
            index.windows.push_back({window, frame});
        }
        return TRUE;
    }
    void scan(RECT bounds) {
        desktop = bounds;
        windows.clear();
        EnumWindows(collect, reinterpret_cast<LPARAM>(this));
    }
    Candidate at(POINT local) const {
        for (const auto& entry : windows) if (PtInRect(&entry.rect, local)) return entry;
        return {};
    }
    // ChildWindowFromPointEx works relative to a particular HWND even while
    // our topmost overlay covers it. Follow the frontmost visible branch.
    HWND nativePanes(Candidate root, POINT local, std::vector<RECT>& boxes) const {
        auto [parent, frame] = root;
        POINT screen{local.x + desktop.left, local.y + desktop.top};
        for (int i = 0; parent && i < 24; ++i) {
            POINT client = screen;
            if (!ScreenToClient(parent, &client)) break;
            HWND child = ChildWindowFromPointEx(parent, client, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
            RECT r{};
            if (!child || child == parent || !GetWindowRect(child, &r)) break;
            OffsetRect(&r, -desktop.left, -desktop.top);
            if (!IntersectRect(&r, &frame, &r) || !PtInRect(&r, local) || r.right-r.left < 8 || r.bottom-r.top < 8) break;
            parent = child;
            if (!EqualRect(&frame,&r)) boxes.push_back(r);
            frame = r;
        }
        return parent;
    }
};

inline long long area(RECT r) { return 1LL*(r.right-r.left)*(r.bottom-r.top); }
// Two scans of one soft border can land a pixel or two apart.
inline bool nearlySame(RECT a, RECT b) {
    RECT both{};
    return IntersectRect(&both,&a,&b) && area(both)*100 > std::max(area(a),area(b))*90;
}
struct Detector {
    Pixels pixels;
    Candidate root{};
    HWND pane{};
    RECT manual{}, visual{};
    std::vector<RECT> boxes, levels, controls, blocks;
    UINT dpi = 96;
    std::shared_ptr<Query> pending;

    void clear() {
        root = {};
        pane = nullptr;
        manual = {};
        visual = {};
        controls.clear();
        blocks.clear();
        levels.clear();
    }
    void request(HWND owner, POINT p, RECT desktop) {
        if (pending || !root.window || !PtInRect(&root.rect, p)) return;
        DWORD pid = 0;
        if (GetWindowThreadProcessId(pane, &pid) && pid != GetCurrentProcessId())
            pending = Query::start(owner,pane,p,desktop);
    }
    bool receive(POINT p) {
        if (!pending || !pending->done.load(std::memory_order_acquire)) return false;
        auto result = std::move(pending);
        if (!root.window || result->target != pane || result->point.x != p.x || result->point.y != p.y) return false;
        controls = std::move(result->boxes);
        return true;
    }
    bool isBlock(RECT r) const {
        const double scale = dpi / 96.0;
        return bs_snap_is_block((r.right-r.left)/scale,(r.bottom-r.top)/scale,area(root.rect)/(scale*scale));
    }
    // Keep only a chain of nested rectangles. A wheel choice sticks while the
    // pointer stays within that level, including when late UIA geometry arrives.
    // Otherwise start on the smallest meaningful block. Fragments stay one step deeper.
    RECT choose(POINT p, int minimum) {
        levels.clear();
        std::sort(boxes.begin(),boxes.end(),[](RECT a, RECT b) { return area(a) < area(b); });
        for (RECT box : boxes) {
            if (!PtInRect(&box,p) || box.right-box.left < minimum || box.bottom-box.top < minimum ||
                area(box)*100 >= area(root.rect)*98) continue;
            if (!levels.empty()) {
                auto inner = levels.back();
                if (box.left > inner.left || box.top > inner.top || box.right < inner.right || box.bottom < inner.bottom ||
                    EqualRect(&box,&inner)) continue;
            }
            levels.push_back(box);
        }
        levels.push_back(root.rect);
        for (auto& level : levels) if (EqualRect(&manual,&level)) return manual;
        manual = {};
        for (auto& level : levels) if (isBlock(level)) return level;
        return root.rect;
    }
    RECT detect(const Index& index, POINT p, HDC source, RECT bounds, UINT scale, int minimum) {
        dpi = scale;
        auto candidate = index.at(p);
        if (IsRectEmpty(&candidate.rect)) { clear(); return {}; }
        if (candidate.window != root.window || !EqualRect(&candidate.rect,&root.rect)) clear();
        root = candidate;
        boxes.clear();
        HWND next = index.nativePanes(root,p,boxes);
        if (next != pane) {
            controls.clear();
            visual = {};
        }
        pane = next;
        blocks.erase(std::remove_if(blocks.begin(),blocks.end(),[p](RECT r) { return !PtInRect(&r,p); }),blocks.end());
        for (RECT box : controls) {
            if (IntersectRect(&box,&box,&root.rect) && PtInRect(&box,p)) boxes.push_back(box);
        }
        // A card in a custom-drawn surface may not have a corresponding HWND.
        // Test pixels within the frontmost window, never across its boundary.
        // On a frozen image a previously confirmed card is still there when
        // text obscures a scan line. Keep it as a level until the pointer exits.
        if (!PtInRect(&visual, p)) visual = {};
        RECT found = pixels.find(source,bounds,p,root.rect,dpi);
        const bool known = nearlySame(found,visual) ||
            std::any_of(blocks.begin(),blocks.end(),[&](RECT r) { return nearlySame(found,r); });
        if (!IsRectEmpty(&found) && !known) {
            if (!IsRectEmpty(&visual) && area(found) > area(visual)) boxes.push_back(found);
            else visual = found;
        }
        if (!IsRectEmpty(&visual)) boxes.push_back(visual);
        // A button drawn without an HWND says nothing about the card around it.
        // Remember that card too, so crossing its text cannot drop the outline.
        if (blocks.empty() && std::none_of(boxes.begin(),boxes.end(),[&](RECT r) {
                return isBlock(r) && area(r)*100 < area(root.rect)*15; }))
            pixels.enclosing(p,visual,root.rect,dpi,area(root.rect)*96.0*96/(double(dpi)*dpi),blocks);
        boxes.insert(boxes.end(),blocks.begin(),blocks.end());
        return choose(p,minimum);
    }
    RECT step(RECT current, bool deeper) {
        for (size_t i=0; i<levels.size(); ++i) {
            if (!EqualRect(&current,&levels[i])) continue;
            if (deeper && i) --i;
            else if (!deeper && i+1 < levels.size()) ++i;
            manual = levels[i];
            return manual;
        }
        return current;
    }
};
} // namespace windowSnap
