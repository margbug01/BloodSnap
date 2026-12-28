#pragma once
#include "ui_theme.h"
#include <algorithm>
#include <cmath>

namespace editorPills {
namespace ui = bloodsnap::ui;
static_assert(std::size(bsui::pillsSlots) == 4);
struct Column {
    RECT frame{};
    UINT dpi = 96;
    int hover = -1;
    void layout(UINT scale, RECT selection, RECT monitor, RECT bar, RECT style) {
        dpi = scale;
        auto px = [scale](int n) { return LONG(ui::px(n, scale)); };
        LONG w = px(bsui::pillsWidth), h = px(bsui::pillsHeight), gap = px(12);
        InflateRect(&monitor, -px(6), -px(6));
        LONG x = selection.right + gap, y = selection.top;
        if (x + w > monitor.right) {
            x = selection.left - gap - w;
            if (x < monitor.left) { x = selection.right - gap - w; y += gap; }
        }
        x = std::clamp(x, monitor.left, std::max(monitor.left, monitor.right - w));
        y = std::clamp(y, monitor.top, std::max(monitor.top, monitor.bottom - h));
        frame = {x, y, x + w, y + h};
        RECT blocked{}, overlap{};
        UnionRect(&blocked, &bar, &style);
        InflateRect(&blocked, px(8), px(8));
        if (IntersectRect(&overlap, &blocked, &frame)) {
            LONG above = blocked.top - h, below = blocked.bottom;
            if (above >= monitor.top && (below + h > monitor.bottom || y - above <= below - y))
                OffsetRect(&frame, 0, above - y);
            else if (below + h <= monitor.bottom) OffsetRect(&frame, 0, below - y);
            else if (blocked.left - w >= monitor.left) OffsetRect(&frame, blocked.left - w - x, 0);
            else if (blocked.right + w <= monitor.right) OffsetRect(&frame, blocked.right - x, 0);
        }
    }
    RECT slot(int i) const {
        auto r = ui::slotRect(bsui::pillsSlots[i], dpi);
        OffsetRect(&r, frame.left, frame.top);
        return r;
    }
    int hit(POINT p) const {
        if (!PtInRect(&frame, p)) return -1;
        for (int i = 0; i < 4; ++i) {
            auto r = slot(i);
            if (std::hypot(2 * p.x - r.left - r.right, 2 * p.y - r.top - r.bottom) <= r.right - r.left) return i;
        }
        return -1;
    }
    static void icon(Gdiplus::Graphics& g, int i, Gdiplus::RectF r) {
        using namespace Gdiplus;
        auto saved = g.Save();
        g.TranslateTransform(r.X + r.Width / 4, r.Y + r.Height / 4);
        g.ScaleTransform(r.Width / 42, r.Height / 42);
        Pen pen(Color(0xffffffff), 1.65f);
        pen.SetLineJoin(LineJoinRound);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        if (!i) {
            GraphicsPath path;
            path.AddLine(2, 18, 2, 10);
            path.AddArc(2, 3, 14, 14, 180, 90);
            path.AddLine(9, 3, 19, 3);
            path.AddLine(19, 3, 19, 18);
            path.CloseFigure();
            g.DrawPath(&pen, &path);
        } else if (i == 1) {
            g.DrawBezier(&pen, 1, 15, 11, 8, 10, -3, 6, 6);
            g.DrawBezier(&pen, 6, 6, 2, 17, 6, 17, 11, 10);
            g.DrawBezier(&pen, 11, 10, 9, 18, 14, 10, 15, 12);
            g.DrawBezier(&pen, 15, 12, 16, 15, 18, 11, 20, 12);
            g.DrawLine(&pen, 2, 18, 19, 18);
        } else if (i == 2) {
            ui::strokeRoundedRect(g, RectF(1, 3, 19, 15), 2.5f, Color(0xffffffff), 1.65f);
            g.DrawLine(&pen, 1, 8, 20, 8);
            SolidBrush ink(Color(0xffffffff));
            for (int x : {4, 7, 10}) g.FillEllipse(&ink, float(x) - .8f, 4.7f, 1.6f, 1.6f);
        } else {
            g.DrawLine(&pen, 6, 4, 6, 2);
            g.DrawLine(&pen, 6, 2, 20, 2);
            g.DrawLine(&pen, 20, 2, 20, 14);
            g.DrawLine(&pen, 20, 14, 18, 14);
            ui::strokeRoundedRect(g, RectF(1, 6, 15, 13), 2, Color(0xffffffff), 1.65f);
            g.DrawLine(&pen, 2, 16, 6, 12);
            g.DrawLine(&pen, 6, 12, 12, 18);
            SolidBrush ink(Color(0xffffffff));
            g.FillEllipse(&ink, 10, 9, 3, 3);
        }
        g.Restore(saved);
    }
    template<class Effects> void draw(Gdiplus::Graphics& g, RECT monitor, const Effects& effects, int panel) const {
        using namespace Gdiplus;
        for (int i = 0; i < 4; ++i) {
            auto r = ui::toRectF(slot(i));
            bool active = (hover >= 0 ? hover : panel) == i;
            SolidBrush fill(active ? Color(0xff0989f8) : Color(220, 35, 35, 38));
            g.FillEllipse(&fill, r);
            icon(g, i, r);
            if (i != 2 && effects.enabled(i)) {
                SolidBrush dot(active ? Color(0xffffffff) : Color(0xff56adff));
                g.FillEllipse(&dot, r.X + .45f*r.Width, r.Y + .82f*r.Height, .1f*r.Width, .1f*r.Height);
            }
        }
        if (hover < 0 || panel >= 0) return;
        const wchar_t* tips[] = {L"圆角 · 滚轮微调 · Alt 点击重置", L"水印 · 滚轮调大小 · Alt 滚轮调透明度",
                                 L"对齐底层窗口 · 右键设置背景", L"背景美化 · Alt 点击关闭"};
        RECT r = slot(hover);
        int h = ui::px(28, dpi), gap = ui::px(8, dpi);
        int w = std::min<int>(monitor.right - monitor.left - 2*gap, ui::px(hover == 1 ? 232 : 194, dpi));
        if (w <= 0) return;
        int x = r.right + gap + w <= monitor.right - gap ? r.right + gap : r.left - gap - w;
        x = std::clamp<int>(x, monitor.left + gap, monitor.right - gap - w);
        RectF tip(float(x), float((r.top + r.bottom - h) / 2), float(w), float(h));
        ui::fillRoundedRect(g, tip, ui::pxf(8, dpi), ui::colors::hudBgElevated(248));
        ui::drawTextGdip(g, tip, tips[hover], dpi, 11.5f, false, Color(0xffffffff), StringAlignmentCenter);
    }
};
} // namespace editorPills
