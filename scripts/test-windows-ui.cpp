// Exercise production hit testing without a desktop, capture or microphone.
#include "editor_bar.h"
#include "record_bar.h"
#include "editor_pills.h"
#include <cassert>
#include <cstdio>

static POINT center(RECT r) { return {(r.left + r.right) / 2, (r.top + r.bottom) / 2}; }

int main() {
    Command cmd{};
    static_assert(kToolbarCount==20);
    assert(editorShortcut('K', false, false, cmd) && cmd == Command::BlackFill);
    for (const auto& item : kToolbarItems) assert(item.command != Command::BlackFill);
    assert(editorShortcut('F', false, false, cmd) && cmd == Command::Longshot);
    assert(editorShortcut('T', false, true, cmd) && cmd == Command::Formula);
    assert(editorShortcut('T', false, false, cmd) && cmd == Command::Label);
    assert(editorShortcut('S', false, false, cmd) && cmd == Command::Save);
    assert(editorShortcut('S', true, false, cmd) && cmd == Command::SaveAs);
    assert(kToolbarItems[kToolbarCount - 1].command == Command::More);
    assert(editorShortcut('D', false, true, cmd) && cmd == Command::Highlight);
    assert(editorShortcut('M', false, false, cmd) && cmd == Command::Mosaic);
    assert(editorShortcut('M', false, true, cmd) && cmd == Command::Blur && toolbarTool(cmd) == Command::Mosaic);
    assert(editorShortcut('7', false, false, cmd) && cmd == Command::Step);
    assert(editorShortcut('W', false, false, cmd) && cmd == Command::Label);
    assert(editorShortcut('Z', true, true, cmd) && cmd == Command::Redo);
    assert(editorShortcut('Y', true, false, cmd) && cmd == Command::Redo);
    assert(editorShortcut('Z', true, false, cmd) && cmd == Command::Undo);
    assert(!editorShortcut('D', true, true, cmd));
    for (UINT dpi : {96, 120, 144, 192}) {
        for (int width : {320, 480, bsui::editorWidth - 1, bsui::editorWidth, 1200}) {
            EditorBar toolbar;
            toolbar.layout(dpi, ui::px(width, dpi));
            assert(toolbar.frame.right <= ui::px(width, dpi));
            assert((toolbar.frame.bottom == ui::px(bsui::editorHeight, dpi)) == (width >= bsui::editorWidth));
            toolbar.move(-250, -120, {-1600, -900, 0, 0});
            assert(toolbar.grip({toolbar.frame.left + 2, toolbar.frame.top + 6}));
            for (int i = 0; i < kToolbarCount; ++i) {
                RECT r = toolbar.slots[i], overlap{};
                assert(IntersectRect(&overlap, &toolbar.frame, &r) && EqualRect(&overlap, &r));
                assert(toolbar.hit(center(r), true, true) == i);
                assert(toolbar.hit(center(r), false, false) == (disabledTool(kToolbarItems[i].command, false, false) ? -1 : i));
                for (int j = 0; j < i; ++j) assert(!IntersectRect(&overlap, &toolbar.slots[j], &r));
            }
        }
        for (RECT selection : {RECT{120, 200, 1240, 650}, RECT{110, 110, 1599, 870}, RECT{0, 0, 1600, 900}}) {
            editorPills::Column column;
            RECT monitor{0, 0, 1600, 900}, bar{80, 760, 1584, 856}, overlap{};
            column.layout(dpi, selection, monitor, bar, {});
            assert(!IntersectRect(&overlap, &column.frame, &bar));
            assert(IntersectRect(&overlap, &column.frame, &monitor) && EqualRect(&overlap, &column.frame));
            for (int i = 0; i < 4; ++i) assert(column.hit(center(column.slot(i))) == i);
            assert(column.hit({column.frame.left, column.frame.top}) == -1);
        }
        using namespace recordBar;
        for (int limit : {320, 480, 840, bsui::recordingWidth}) {
            Bar bar;
            auto point = [&](Item i) { return center(ui::slotRect(bar.slots[i], dpi)); };
            auto hit = [&](Item i) { return bar.hit(point(i), dpi); };
            bar.layout(limit);
            assert(bar.width <= limit);
            for (Item i : {Rate, Record, Speaker, Mic, Cancel, Move, Reselect, Marker, Spotlight, Pointer}) assert(hit(i) == i);
            assert(hit(Pause) == None);
            bar.gif = true;
            bar.layout(limit);
            assert(!bar.slots[Mic].w && !bar.slots[Speaker].w && hit(Rate) == Rate);
            bar.gif = false;
            bar.running = true;
            bar.layout(limit);
            assert(hit(Mic) == None && hit(Speaker) == None && hit(Rate) == None);
            assert(hit(Record) == Record && hit(Cancel) == Cancel && hit(Pause) == Pause);
            bar.mic = bar.desktop = bar.hasMarks = true;
            bar.layout(limit);
            assert(hit(Mic) == Mic && hit(Speaker) == Speaker && hit(Device) == None && hit(Undo) == Undo);
            bar.paused = true;
            bar.layout(limit);
            assert(hit(Device) == Device);
            auto close = point(Cancel);
            bar.confirming = true;
            bar.layout(limit);
            assert(hit(Back) == Back && hit(Discard) == Discard && bar.hit(close, dpi) != Discard);
        }
    }
    puts("PASS editor wrapping, undo/redo, shared shortcuts, drag bounds, recording controls and discard confirmation");
}
