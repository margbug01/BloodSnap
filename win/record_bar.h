#pragma once
#include "ui_theme.h"
#include "../ui/bloodui_layout.h"
#include <array>
#include <cwchar>

namespace recordBar {
namespace ui = bloodsnap::ui;
enum Item { Clock, Rate, Record, Pause, Speaker, Mic, Device, Box, Ellipse, Pen, Marker, Arrow, Text,
            Spotlight, Step, Fade, Clear, Undo, Pointer, Move, Cancel, Reselect, Back, Discard, None };
static_assert(std::size(bsui::recordingSlots) == Back);

struct Bar {
    UINT fps = 30;
    unsigned seconds = 0;
    bool gif = false, desktop = false, mic = false, desktopMuted = false, micMuted = false;
    bool running = false, paused = false, confirming = false, fade = false, hasMarks = false;
    Item hover = None, tool = Pointer;
    int width = 0, height = 0;
    std::array<bsui::Rect, None> slots{};
    bsui::Rect question{}, input{};

    void layout(int limit = bsui::recordingWidth) {
        slots = {};
        input = {};
        int x = BSUI_GRIP, y = BSUI_PAD;
        width = 0;
        for (int i = Clock; i < Back; ++i) {
            if ((i == Device && !(running && mic)) || (gif && (i == Mic || i == Speaker)) ||
                (running && (i == Move || i == Reselect))) continue;
            const auto& r = bsui::recordingSlots[i];
            int gap = i ? r.x - bsui::recordingSlots[i-1].x - bsui::recordingSlots[i-1].w : 0;
            if (x + gap + r.w + BSUI_PAD > limit && x > BSUI_GRIP) {
                x = BSUI_GRIP;
                y += BSUI_BUTTON + 2;
            } else x += gap;
            slots[i] = {x, y, r.w, r.h};
            x += r.w;
            width = std::max(width, x + BSUI_PAD);
        }
        height = y + BSUI_BUTTON + BSUI_PAD;
        if (confirming) {
            slots = {};
            width = std::max(width, std::min(320, limit));
            int span = std::min(width, 320), left = (width - span + 1) / 2;
            question = {left, BSUI_PAD, span - 150, BSUI_BUTTON};
            slots[Back] = {left + span - 150, BSUI_PAD, 66, BSUI_BUTTON};
            slots[Discard] = {left + span - 84, BSUI_PAD, 84, BSUI_BUTTON};
            height = bsui::recordingHeight;
        } else if (tool == Text) {
            input = {BSUI_GRIP, height, width - BSUI_GRIP - 10, 25};
            height += 32;
        }
    }

    bool enabled(Item i) const {
        if (i == None || i == Clock || !slots[i].w) return false;
        if (i == Pause) return running;
        if (i == Rate) return !running;
        if (i == Speaker || i == Mic) return !gif && (!running || (i == Mic ? mic : desktop));
        if (i == Device) return paused;
        if (i == Clear || i == Undo) return hasMarks;
        return true;
    }

    Item hit(POINT p, UINT dpi) const {
        for (int i = Rate; i < None; ++i) {
            RECT r = ui::slotRect(slots[i], dpi);
            if (PtInRect(&r, p) && enabled(Item(i))) return Item(i);
        }
        return None;
    }

    const wchar_t* tip(Item item) const {
        if (item == Record) return running ? L"完成并保存" : gif ? L"开始录制 GIF" : L"开始录制 MP4";
        if (item == Pause) return paused ? L"继续" : L"暂停";
        if (item == Speaker) return desktop && !desktopMuted ? L"静音系统声音" : L"开启系统声音";
        if (item == Mic) return mic && !micMuted ? L"静音麦克风" : L"开启麦克风";
        static constexpr const wchar_t* labels[] = {L"", L"录制帧率", L"", L"", L"", L"", L"切换麦克风", L"矩形", L"椭圆",
            L"画笔", L"荧光笔", L"箭头", L"文字", L"聚光灯", L"步骤序号", L"新标注 2.6 秒后消失", L"清空标注", L"撤销标注",
            L"操作屏幕", L"拖动录制区域", L"取消录制", L"重新框选", L"返回", L"放弃", L""};
        return labels[item];
    }

    UINT menuChoice(HWND w, HMENU menu, Item item) const {
        auto r = ui::slotRect(slots[item], ui::windowDpi(w));
        POINT p{r.left, r.bottom};
        ClientToScreen(w, &p);
        UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, w, nullptr);
        DestroyMenu(menu);
        return choice;
    }

    void selectRate(HWND w) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (UINT rate : {10u, 15u, 24u, 30u, 60u}) {
            if (rate == (gif ? 60u : 10u)) continue;
            wchar_t label[16];
            std::swprintf(label, 16, L"%u FPS", rate);
            AppendMenuW(menu, MF_STRING | (rate == fps ? MF_CHECKED : 0), rate, label);
        }
        if (UINT choice = menuChoice(w, menu, Rate)) fps = choice;
    }

    void icon(Gdiplus::Graphics& g, Item item, Gdiplus::Color color) const {
        using namespace Gdiplus;
        using I = ui::Icon;
        auto r = slots[item];
        auto state = g.Save();
        g.TranslateTransform(r.x + r.w / 2.f, r.y + r.h / 2.f);
        Gdiplus::Pen line(color, 1.85f);
        line.SetStartCap(LineCapRound);
        line.SetEndCap(LineCapRound);
        line.SetLineJoin(LineJoinRound);
        SolidBrush fill(color);
        auto symbol = [&](I i, float size = 24) { ui::drawIcon(g, i, RectF(-size/2, -size/2, size, size), color); };
        switch (item) {
        case Record:
            g.DrawEllipse(&line, -10, -10, 20, 20);
            if (running) ui::fillRoundedRect(g, {-5,-5,10,10}, 1.8f, color);
            else g.FillEllipse(&fill, -6, -6, 12, 12);
            break;
        case Pause: {
            g.DrawEllipse(&line, -10, -10, 20, 20);
            PointF triangle[] = {{-3,-5},{5,0},{-3,5}};
            if (paused) g.FillPolygon(&fill, triangle, 3);
            else for (float x : {-4.f, 1.f}) ui::fillRoundedRect(g, {x,-5,3,10}, 1, color);
            break;
        }
        case Speaker: symbol(desktop && !desktopMuted ? I::Speaker : I::SpeakerOff, 27); break;
        case Mic: symbol(mic && !micMuted ? I::Mic : I::MicOff, 26); break;
        case Device: symbol(I::ChevronDown, 17); break;
        case Box: symbol(I::Rect); break;
        case Ellipse: symbol(I::Oval); break;
        case Pen: symbol(I::Brush); break;
        case Marker: {
            PointF body[] = {{-7,1},{3,-9},{9,-3},{-1,7},{-3,5},{-5,7},{-7,5},{-5,3}};
            g.DrawPolygon(&line, body, 8);
            g.DrawLine(&line, -4,-2,2,4);
            g.FillRectangle(&fill,-10,8,13,2);
            break;
        }
        case Arrow: symbol(I::Arrow); break;
        case Text:
            g.FillRectangle(&fill, -7.5f,-8.5f,15.f,2.7f);
            g.FillRectangle(&fill, -1.5f,-6.f,3.f,14.5f);
            break;
        case Spotlight:
            g.DrawEllipse(&line,-9,-9,18,18);
            g.FillPie(&fill,-9,-9,18,18,90,180);
            break;
        case Step:
            g.DrawEllipse(&line,-9,-9,18,18);
            g.DrawLine(&line,-2,-2,1,-5);
            g.DrawLine(&line,1,-5,1,5);
            break;
        case Fade:
            g.DrawArc(&line,-9,-8,18,18,-90,320);
            g.DrawLine(&line,0,1,4,-3);
            g.DrawLine(&line,0,-8,0,-10);
            g.DrawLine(&line,-2,-10,2,-10);
            break;
        case Clear: {
            PointF eraser[] = {{-9,3},{2,-8},{9,-1},{0,8},{-4,8}};
            g.DrawPolygon(&line, eraser, 5);
            g.DrawLine(&line, -4,-2,3,5);
            g.DrawLine(&line, 0,8,9,8);
            break;
        }
        case Undo: symbol(I::Undo); break;
        case Pointer: symbol(I::Cursor); break;
        case Move: symbol(I::Move); break;
        case Cancel: symbol(I::Close, 22); break;
        case Reselect:
            g.DrawArc(&line,-8,-8,16,16,-145,280);
            g.DrawLine(&line,-7,-4,-7,-10);
            g.DrawLine(&line,-7,-4,-1,-4);
            break;
        default: break;
        }
        g.Restore(state);
    }

    bool draw(HDC dc, int dpi) const {
        using namespace Gdiplus;
        if (!dc || dpi <= 0 || !width) return false;
        Graphics g(dc);
        if (g.GetLastStatus() != Ok) return false;
        ui::initGraphics(g, true);
        g.SetPageUnit(UnitPixel);
        g.ScaleTransform(dpi / 96.f, dpi / 96.f);
        const Color white(255,255,255), red(255,74,69), edge(53,53,55);
        RectF body(.5f,.5f,width-1.f,height-1.f);
        ui::fillRoundedRect(g, body, BSUI_RADIUS, Color(25,25,28));
        ui::strokeRoundedRect(g, body, BSUI_RADIUS, edge);
        SolidBrush dots(Color(80,80,83)), line(edge);
        for (int x : {9,14}) for (int y : {19,24,29}) g.FillEllipse(&dots, x-1,y-1,2,2);
        auto text = [&](bsui::Rect r, const wchar_t* value, Color color, const wchar_t* face, float size = 14) {
            ui::drawTextGdip(g, RectF(r.x,r.y,r.w,r.h), value, 96, size, false, color,
                             StringAlignmentCenter, StringAlignmentCenter, face, false);
        };
        const bool localized = ui::hasChineseFont();
        auto face = ui::uiFontFamily();
        if (confirming) text(question, localized ? L"放弃本次录制？" : L"Discard recording?", white, face);
        bsui::Rect prev{};
        for (int i = Clock; i < None; ++i) {
            auto r = slots[i];
            if (!r.w) continue;
            if (prev.y == r.y && prev.x + prev.w < r.x) g.FillRectangle(&line, (prev.x+prev.w+r.x)/2,r.y+9,1,20);
            prev = r;
            bool selected = (i == tool && i != Pointer) || (i == Fade && fade);
            if (selected || (i == hover && enabled(Item(i))))
                ui::fillRoundedRect(g, RectF(r.x+1,r.y+1,r.w-2,r.h-2), 6, selected ? Color(23,120,237) : Color(55,55,58));
            wchar_t label[24];
            if (i == Clock) {
                if (seconds >= 3600) std::swprintf(label,24,L"%02u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
                else std::swprintf(label,24,L"%02u:%02u",seconds/60,seconds%60);
                text(r, label, paused ? Color(255,159,10) : white, ui::monoFontFamily(), seconds >= 3600 ? 14 : 15);
            } else if (i == Rate) {
                std::swprintf(label,24,L"%u FPS",fps);
                text(r, label, white, ui::latinFontFamily());
            } else if (i == Back) text(r, localized ? L"返回" : L"Back", white, face);
            else if (i == Discard) text(r, localized ? L"放弃" : L"Discard", red, face);
            else icon(g, Item(i), i == Record ? red : enabled(Item(i)) ? white : Color(94,94,96));
        }
        return g.GetLastStatus() == Ok;
    }
};
} // namespace recordBar
