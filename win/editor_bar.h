#pragma once
#include "ui_theme.h"
#include "../ui/annotation_geometry.h"
#include "../ui/bloodui_layout.h"
#include <algorithm>
#include <array>
#include <iterator>
#include <string>

namespace {
namespace ui = bloodsnap::ui;

enum class Command {
    Select = BSInkSelect, Box = BSInkRect, Oval = BSInkEllipse,
    Arrow = BSInkArrowTool, Line = BSInkLine, Brush = BSInkPen,
    Mosaic = BSInkMosaic, Blur = BSInkBlur, Step = BSInkStep, Label = BSInkText,
    Highlight = BSInkHighlight,
    BlackFill,
    Undo,
    Redo,
    Longshot, Record, Gif, Formula, More, SaveAs,
    Text,
    Translate,
    Pin,
    Save,
    Cancel,
    Copy
};

struct ToolButton {
    Command command;
    const wchar_t* tip;
    ui::Icon icon;
    int key;
    bool ctrl;
};

constexpr ToolButton kToolbarItems[] = {
    {Command::Box,       L"矩形 · 描边 / 填充 (R / 1)",                  ui::Icon::Rect,      'R',       false},
    {Command::Oval,      L"椭圆 (E / Shift+R / 2)",        ui::Icon::Oval,      'E',       false},
    {Command::Line,      L"直线 (L / 4)",                  ui::Icon::Line,      'L',       false},
    {Command::Brush,     L"画笔 (B / D / 5) · 荧光笔 (Shift+D / 6)", ui::Icon::Brush, 'B', false},
    {Command::Arrow,     L"箭头 (A / 3)",                  ui::Icon::Arrow,     'A',       false},
    {Command::Label,     L"文字 (T / W / 0) · Shift+回车换行", ui::Icon::Text,      'T',       false},
    {Command::Step,      L"步骤序号 (N / 7) · 拖出箭头",   ui::Icon::None,      'N',       false},
    {Command::Mosaic,    L"马赛克 (M / 8) · 毛玻璃 (Shift+M / 9)", ui::Icon::Mosaic, 'M',     false},
    {Command::Undo,      L"撤销 (Ctrl+Z)",                 ui::Icon::Undo,      'Z',       true},
    {Command::Redo,      L"重做 (Ctrl+Shift+Z / Ctrl+Y)",  ui::Icon::Undo,      'Y',       true},
    {Command::Longshot,  L"滚动长截图 (F)",                ui::Icon::Longshot,  'F',       false},
    {Command::Record,    L"选区录屏 · Alt+点击录制 GIF",   ui::Icon::Video,     0,         false},
    {Command::Text,      L"识字 (O)",                      ui::Icon::Ocr,       'O',       false},
    {Command::Formula,   L"识别公式文本 (Shift+T)",       ui::Icon::None,      0,         false},
    {Command::Translate, L"翻译 (Y)",                      ui::Icon::Translate, 'Y',       false},
    {Command::Pin,       L"贴图 (P)",                      ui::Icon::Pin,       'P',       false},
    {Command::Save,      L"保存到默认目录 (S)",            ui::Icon::Save,      'S',       false},
    {Command::Cancel,    L"取消 (Esc)",                    ui::Icon::Close,     VK_ESCAPE, false},
    {Command::Copy,      L"复制 (Enter / Ctrl+C)",         ui::Icon::Copy,      'C',       true},
    {Command::More,      L"保存目录、另存为与截图偏好",     ui::Icon::None,      0,         false}
};

bool editorShortcut(int key, bool ctrl, bool shift, Command& cmd) {
    if (key == VK_RETURN) cmd = Command::Copy;
    else if (key == VK_ESCAPE) cmd = Command::Cancel;
    else if (!ctrl && key == 'K') cmd = Command::BlackFill;
    else if (!ctrl && shift && key == 'T') cmd = Command::Formula;
    else if (ctrl && key == 'S') cmd = Command::SaveAs;
    else if (ctrl && shift && key == 'Z') cmd = Command::Redo;
    else {
        // B is a Windows alias for D. Keep native accelerators outside the shared map.
        int tool = ctrl ? -1 : bs_annotation_tool(key == 'B' ? 'D' : key, shift);
        if (tool >= 0) {
            cmd = static_cast<Command>(tool);
            return true;
        }
        for (const auto& item : kToolbarItems) {
            if (item.key && item.key == key && item.ctrl == ctrl) {
                cmd = item.command;
                return true;
            }
        }
        return false;
    }
    return true;
}

Command toolbarTool(Command tool) {
    return tool == Command::Highlight ? Command::Brush : tool == Command::Blur ? Command::Mosaic : tool;
}

bool disabledTool(Command cmd, bool canUndo, bool canRedo) {
    return (cmd == Command::Undo && !canUndo) || (cmd == Command::Redo && !canRedo);
}

constexpr int kToolbarCount = static_cast<int>(std::size(kToolbarItems));

static_assert(std::size(kToolbarItems) == std::size(bsui::editorSlots));

// Render at device resolution. Align filled strokes and mosaic cells to pixel
// boundaries, leaving curved and diagonal paths antialiased.
void drawEditorIcon(Gdiplus::Graphics& g, ui::Icon icon, float cx, float cy, float size, Gdiplus::Color color) {
    using namespace Gdiplus;
    if (icon == ui::Icon::Text || icon == ui::Icon::Mosaic) {
        SolidBrush ink(color);
        if (icon == ui::Icon::Text) {
            int w = std::lround(size * .78f), h = std::lround(size * .86f);
            int stroke = std::lround(size * .15f), y = std::lround(cy - h / 2.f);
            g.FillRectangle(&ink, int(std::lround(cx - w / 2.f)), y, w, stroke);
            g.FillRectangle(&ink, int(std::lround(cx - stroke / 2.f)), y + stroke, stroke, h - stroke);
        } else {
            SolidBrush shade(Color(color.GetAlpha() / 3, color.GetR(), color.GetG(), color.GetB()));
            int cell = std::lround(size * .24f);
            int x = std::lround(cx - 1.5f * cell), y = std::lround(cy - 1.5f * cell);
            for (int i = 0; i < 9; ++i)
                g.FillRectangle(i % 2 ? &shade : &ink, x + i % 3 * cell, y + i / 3 * cell, cell, cell);
        }
        return;
    }
    if (icon != ui::Icon::Translate) {
        float side = std::round(size * (24.f / 19.f));
        ui::drawIcon(g, icon, RectF(std::round(cx - side / 2), std::round(cy - side / 2), side, side), color);
        return;
    }
    GraphicsState saved = g.Save();
    g.TranslateTransform(cx - size / 2, cy - size / 2);
    g.ScaleTransform(size / 20, size / 20);
    {
        Pen pen(color, 1.55f);
        pen.SetLineJoin(LineJoinRound);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        GraphicsPath path;
        path.AddArc(1, 1, 4, 4, 180, 90);
        path.AddArc(9, 1, 4, 4, 270, 90);
        path.AddArc(9, 7, 4, 4, 0, 90);
        path.AddLine(7, 11, 3, 14);
        path.AddArc(1, 7, 4, 4, 90, 90);
        path.CloseFigure();
        g.DrawPath(&pen, &path);
        path.Reset();
        path.AddArc(15, 7, 4, 4, 270, 90);
        path.AddArc(15, 12, 4, 4, 0, 90);
        path.AddLine(17, 19, 13, 16);
        path.AddArc(7, 12, 4, 4, 90, 90);
        g.DrawPath(&pen, &path);
        pen.SetWidth(1.3f);
        PointF letter[] = {{4.8f, 8.4f}, {7, 3.5f}, {9.2f, 8.4f}};
        g.DrawLines(&pen, letter, 3);
        g.DrawLine(&pen, 5.6f, 7.f, 8.4f, 7.f);
    }
    g.Restore(saved);
}

void drawHighlighter(Gdiplus::Graphics& g, float cx, float cy, float size, Gdiplus::Color color) {
    using namespace Gdiplus;
    GraphicsState saved = g.Save();
    g.TranslateTransform(cx - size / 2, cy - size / 2);
    g.ScaleTransform(size / 20, size / 20);
    Pen pen(color, 1.8f);
    pen.SetLineJoin(LineJoinRound);
    PointF body[] = {{3, 11}, {13, 1}, {19, 7}, {9, 17}, {7, 15}, {5, 17}, {3, 15}, {5, 13}};
    g.DrawPolygon(&pen, body, 8);
    g.DrawLine(&pen, 6, 8, 12, 14);
    SolidBrush yellow(Color(0xffffcc00));
    g.FillRectangle(&yellow, 0, 18, 13, 2);
    g.Restore(saved);
}

struct EditorBar {
    RECT frame{};
    std::array<RECT, kToolbarCount> slots{};
    UINT dpi = 96;
    int px(int n) const { return ui::px(n, dpi); }

    void layout(UINT resolution, int availableWidth) {
        dpi = resolution;
        constexpr auto first = bsui::editorSlots[0], last = bsui::editorSlots[kToolbarCount - 1];
        constexpr int padding = bsui::editorWidth - last.x - last.w;
        int offset = 0, row = 0, width = 0;
        for (int i = 0; i < kToolbarCount; ++i) {
            auto r = bsui::editorSlots[i];
            if (i && px(r.x - offset + r.w + padding) > availableWidth) {
                offset = r.x - first.x;
                row += first.h + 2;
            }
            r.x -= offset;
            r.y += row;
            // Scale edges so adjacent slots meet exactly at fractional DPI.
            slots[i] = {px(r.x), px(r.y), px(r.x + r.w), px(r.y + r.h)};
            width = std::max(width, px(r.x + r.w + padding));
        }
        frame = {0, 0, width, px(bsui::editorHeight + row)};
    }

    void move(int x, int y, RECT area) {
        InflateRect(&area, -px(8), -px(8));
        int w = frame.right - frame.left, h = frame.bottom - frame.top;
        x = std::clamp<int>(x, area.left, std::max(area.left, area.right - w));
        y = std::clamp<int>(y, area.top, std::max(area.top, area.bottom - h));
        for (RECT& r : slots) OffsetRect(&r, x - frame.left, y - frame.top);
        frame = {x, y, x + w, y + h};
    }

    bool grip(POINT p) const {
        return PtInRect(&frame, p) && p.x < slots[0].left;
    }

    int hit(POINT p, bool canUndo, bool canRedo) const {
        for (int i = 0; i < kToolbarCount; ++i) {
            if (PtInRect(&slots[i], p)) return disabledTool(kToolbarItems[i].command, canUndo, canRedo) ? -1 : i;
        }
        return -1;
    }

    void paint(Gdiplus::Graphics& g, Command tool, int hover, bool canUndo, bool canRedo, int nextStep) const {
        using namespace Gdiplus;
        float scale = dpi / 96.f;
        RectF bg = ui::toRectF(frame);
        ui::drawSoftShadow(g, bg, BSUI_RADIUS * scale, 2.5f * scale, 64);
        ui::fillRoundedRect(g, bg, BSUI_RADIUS * scale, Color(0xff19191c));
        SolidBrush dots(Color(0xff505056)), divider(Color(0xff353539));
        for (int dx : {-2, 2}) for (int dy : {-5, 0, 5}) {
            g.FillEllipse(&dots, (frame.left + slots[0].left) / 2.f + (dx - 1) * scale,
                          bg.Y + bg.Height / 2 + (dy - 1) * scale, 2 * scale, 2 * scale);
        }
        for (int i = 0; i < kToolbarCount; ++i) {
            const auto& item = kToolbarItems[i];
            const RECT& r = slots[i];
            float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
            bool active = item.command == toolbarTool(tool);
            bool disabled = disabledTool(item.command, canUndo, canRedo);
            if (active || (hover == i && !disabled)) {
                RectF highlight = ui::toRectF(r);
                highlight.Inflate(-scale, -scale);
                ui::fillRoundedRect(g, highlight, 6 * scale, Color(active ? 0xff1679ec : 0xff39393f));
            }
            const float iconSize = std::round(17.5f * scale);
            const float unit = iconSize / 19.f;
            Color color(disabled ? 0xff555557 : 0xfff6f6f8);
            if (item.command == Command::More) {
                SolidBrush dot(color);
                for (int i : {-1, 0, 1})
                    g.FillEllipse(&dot, cx + (i * 6.f - 1.7f) * unit, cy - 1.7f * unit, 3.4f * unit, 3.4f * unit);
            } else if (item.command == Command::Formula) {
                Pen pen(color, 1.9f * unit);
                pen.SetStartCap(LineCapRound);
                pen.SetEndCap(LineCapRound);
                g.DrawBezier(&pen, cx + 6 * unit, cy - 8 * unit, cx - 3 * unit, cy - 12 * unit,
                             cx + 3 * unit, cy + 12 * unit, cx - 6 * unit, cy + 8 * unit);
                g.DrawLine(&pen, cx - 4 * unit, cy - 2 * unit, cx + 5 * unit, cy - 2 * unit);
            } else if (item.command == Command::Step) {
                Pen pen(color, 1.8f * unit);
                float radius = 9 * unit;
                g.DrawEllipse(&pen, cx - radius, cy - radius, radius * 2, radius * 2);
                std::wstring number = std::to_wstring(nextStep);
                ui::drawTextGdip(g, ui::toRectF(r), number.c_str(), dpi, nextStep < 10 ? 11.f : 9.f, true, color,
                                 StringAlignmentCenter, StringAlignmentCenter, ui::uiFontFamily(), false);
            } else if (item.command == Command::Redo) {
                GraphicsState saved = g.Save();
                g.TranslateTransform(2 * cx, 0.f);
                g.ScaleTransform(-1.f, 1.f);
                drawEditorIcon(g, item.icon, cx, cy, iconSize, color);
                g.Restore(saved);
            } else if (active && tool == Command::Highlight) {
                drawHighlighter(g, cx, cy, iconSize, color);
            } else {
                drawEditorIcon(g, active && tool == Command::Blur ? ui::Icon::Drop : item.icon, cx, cy, iconSize, color);
            }
            if (i + 1 < kToolbarCount && slots[i + 1].top == r.top && slots[i + 1].left > r.right) {
                int x = (r.right + slots[i + 1].left - px(1)) / 2;
                g.FillRectangle(&divider, x, int(cy) - px(10), px(1), px(20));
            }
        }
    }
};
} // namespace
