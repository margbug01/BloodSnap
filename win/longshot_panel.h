#pragma once
#include "media.h"
#include "ui_theme.h"
#include <memory>

namespace bloodsnap::win {
struct DeleteBitmap { void operator()(HBITMAP b) const { DeleteObject(b); } };
using LiveBitmap = std::unique_ptr<HBITMAP__, DeleteBitmap>;

struct LongshotPanel {
    enum Item { None, Vertical, Horizontal, Auto, Manual, Undo, Stop, Copy, Save };
    LongshotSession shot;
    LiveBitmap preview;
    int height = bsui::longshotHeight, lastAdded = 0, still = 0;
    bool automatic = false, horizontal = false, obstructed = false;
    Item hover = None, pressed = None;

    bsui::Rect slot(int i) const {
        auto r = bsui::longshotSlots[i];
        int delta = height - bsui::longshotHeight;
        if (i == 2) r.h += delta;
        if (i > 2) r.y += delta;
        return r;
    }
    bool enabled(Item i) const {
        if (i == Auto) return !obstructed && lastAdded >= 0 && shot.length();
        if (i == Copy || i == Save) return shot.length() > 0;
        if (i == Undo) return shot.canUndo();
        return i != None;
    }
    Item hit(POINT p, UINT dpi) const {
        for (int i = 3; i < 10; ++i) {
            auto r = slot(i);
            RECT box = ui::slotRect(r, dpi);
            if (!PtInRect(&box, p)) continue;
            if (i == 3) return p.x < ui::px(r.x + r.w / 2, dpi) ? Vertical : Horizontal;
            Item item = Item(i - 1);
            return enabled(item) ? item : None;
        }
        return None;
    }
    bool refresh(UINT dpi) {
        auto r = slot(2);
        preview.reset(shot.image(ui::px(r.w * 2, dpi), ui::px(r.h * 2, dpi)));
        return !shot.length() || preview;
    }
    bool draw(HDC dc, int dpi) const {
        using namespace Gdiplus;
        if (!dc || dpi <= 0) return false;
        Graphics g(dc);
        if (g.GetLastStatus() != Ok) return false;
        ui::initGraphics(g, true);
        g.SetPageUnit(UnitPixel);
        g.ScaleTransform(dpi/96.f, dpi/96.f);
        g.Clear(ui::gpColor(ui::colors::CanvasBg));
        auto box = [&](int i) { auto r = slot(i); return RectF(r.x, r.y, r.w, r.h); };
        const bool zh = ui::hasChineseFont();
        auto text = [&](RectF r, const wchar_t* value, float size, COLORREF color, bool bold = false) {
            ui::drawTextGdip(g, r, value, 96, size, bold, ui::gpColor(color), StringAlignmentCenter,
                StringAlignmentCenter);
        };
        wchar_t dimensions[48];
        std::swprintf(dimensions, 48, L"%d × %d px", shot.width(), shot.height());
        const wchar_t* status = shot.length() ? dimensions : zh ? L"滚动以拼接" : L"Scroll to stitch";
        if (obstructed) status = zh ? L"请将预览拖到选区外" : L"Move preview outside selection";
        else if (lastAdded == -2) status = zh ? L"已达限制，请保存" : L"Limit reached. Save now.";
        else if (lastAdded == -3) status = zh ? L"画面读取失败，正在重试" : L"Retrying frame capture";
        else if (lastAdded < 0) status = zh ? L"未能对齐，请稍微回滚" : L"Scroll back a little to realign";
        text(box(0), status, 14, obstructed || lastAdded < 0 ? RGB(205,99,0) : ui::colors::TextPrimary, true);
        const wchar_t* hint = (hover == Horizontal || hover == Vertical) ?
            (zh ? L"切换方向会重新开始拼接" : L"Changing direction restarts capture") :
            (zh ? L"自动滚动时可随时手动接管" : L"Scroll manually at any time to take over");
        text(box(1), hint, 11, ui::colors::TextSecondary);
        auto area = box(2);
        ui::fillRoundedRect(g, area, 8, Color(231,234,239));
        if (preview) {
            Bitmap bitmap(preview.get(), nullptr);
            float w = float(bitmap.GetWidth()), h = float(bitmap.GetHeight());
            if (!w || !h) return false;
            float scale = std::min(area.Width/w, area.Height/h);
            RectF dest(area.X+(area.Width-w*scale)/2, area.Y+(area.Height-h*scale)/2, w*scale, h*scale);
            GraphicsPath clip;
            ui::roundedRectPath(clip, area, 8);
            auto saved = g.Save();
            g.SetClip(&clip);
            g.DrawImage(&bitmap, dest);
            g.Restore(saved);
        }
        ui::strokeRoundedRect(g, area, 8, ui::gpColor(ui::colors::CardBorderStrong));
        const wchar_t* cn[] = {L"",L"纵向",L"横向",L"自动",L"手动",L"撤销",L"停止",L"复制",L"保存"};
        const wchar_t* en[] = {L"",L"Vertical",L"Horizontal",L"Auto",L"Manual",L"Undo",L"Stop",L"Copy",L"Save"};
        ui::fillRoundedRect(g, box(3), 7, Color(226,229,235));
        for (int i = Vertical; i <= Save; ++i) {
            auto r = box(i <= Horizontal ? 3 : i+1);
            bool active = enabled(Item(i)), selected = i == (horizontal ? Horizontal : Vertical);
            bool primary = i == Copy && active;
            bool highlighted = i == (automatic ? Auto : Manual) && active;
            if (i <= Horizontal) {
                r.Width /= 2;
                if (i == Horizontal) r.X += r.Width;
                r.Inflate(-1,-1);
            }
            bool over = active && hover == i;
            COLORREF bg = primary ? (over ? ui::colors::AccentHover : ui::colors::Accent) :
                over && pressed == i ? ui::colors::CardPressed : over || highlighted ? ui::colors::AccentSoft : ui::colors::CardBg;
            if (selected || over || i > Horizontal) {
                ui::fillRoundedRect(g,r,6,ui::gpColor(bg));
                if (!primary) ui::strokeRoundedRect(g,r,6,ui::gpColor(highlighted ? ui::colors::Accent : ui::colors::CardBorder));
            }
            text(r, zh ? cn[i] : en[i], i <= Horizontal ? 12 : 11.5f, primary ? ui::colors::TextOnAccent :
                 !active ? ui::colors::TextMuted : highlighted ? ui::colors::Accent : ui::colors::TextPrimary, selected || primary);
        }
        return g.GetLastStatus() == Ok;
    }
};
} // namespace bloodsnap::win
