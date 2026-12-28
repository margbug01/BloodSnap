// Exercise the production editor with a synthetic desktop. Inspect the back buffer
// synchronously after each input so a one-event repaint delay fails the test.
#include "ui_theme.h"
#include <commdlg.h>
#include <cassert>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <tuple>

static HDC output;

// A noninteractive window station discards WM_PAINT. Substitute only the repaint
// queue, using the editor's own dirty bounds, event procedure and renderer.
static HWND target;
static RECT pending{};
static HRGN updates;
static BOOL invalidate(HWND w, const RECT* rect, BOOL erase) {
    if (w != target) return InvalidateRect(w, rect, erase);
    RECT client{}, clipped{};
    GetClientRect(w, &client);
    IntersectRect(&clipped, &client, rect ? rect : &client);
    if (!updates) updates = CreateRectRgnIndirect(&pending);
    HRGN add = CreateRectRgnIndirect(&clipped);
    assert(CombineRgn(updates, updates, add, RGN_OR) != ERROR);
    DeleteObject(add);
    UnionRect(&pending, &pending, &clipped);
    return TRUE;
}
static BOOL hasUpdate(HWND w, RECT* r, BOOL erase) {
    return w == target ? !IsRectEmpty(&pending) : GetUpdateRect(w, r, erase);
}
static BOOL present(HWND);
static int menuChoice = 0;
static int choose(HMENU menu, UINT flags, int, int, HWND, TPMPARAMS*) {
    assert(flags & TPM_RETURNCMD);
    assert(GetMenuState(menu, 11, MF_BYCOMMAND) != UINT(-1));
    assert(GetMenuState(menu, 12, MF_BYCOMMAND) != UINT(-1));
    assert(GetMenuState(menu, 20, MF_BYCOMMAND) != UINT(-1));
    return menuChoice;
}
// Drive the hover timer deterministically without sleeping in the paint tests.
static ULONGLONG testTick = 10000;
static bool acceptColor = false;
static BOOL chooseColor(CHOOSECOLORW* color) {
    assert(color->hwndOwner==target && color->lpCustColors && (color->Flags & CC_RGBINIT));
    color->rgbResult = RGB(21,59,107);
    return acceptColor;
}
#define ChooseColorW chooseColor
#define GetTickCount64() testTick
#define TrackPopupMenuEx choose
#define InvalidateRect invalidate
#define GetUpdateRect hasUpdate
#define UpdateWindow present
#include "editor.cpp"
#undef InvalidateRect
#undef GetUpdateRect
#undef UpdateWindow
#undef TrackPopupMenuEx
#undef GetTickCount64
#undef ChooseColorW

static void advanceHover(HWND w, UINT ms) {
    testTick += ms;
    SendMessageW(w, WM_TIMER, windowSnap::queryTimer, 0);
    SendMessageW(w, WM_TIMER, Editor::edgeTimer, 0);
    assert(IsRectEmpty(&pending));
}

static BOOL present(HWND w) {
    if (w != target) return UpdateWindow(w);
    auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    assert(editor && editor->backbuf);
    bool complex = SelectClipRgn(output, updates) == COMPLEXREGION;
    editor->preview(w, output, pending, complex ? updates : nullptr);
    SelectClipRgn(output, nullptr);
    if (updates) DeleteObject(updates);
    updates = nullptr;
    pending = {};
    return TRUE;
}

CapturePrefs capturePrefs;
bool saveCapturePrefs(const CapturePrefs&) { return true; }
bool saveSelection(HWND, HBITMAP, const std::wstring&, bool) { return false; }
static int copyAttempts = 0;
bool deliver(HWND, HBITMAP bitmap, CaptureAction action) {
    assert(bitmap && action == CaptureAction::Copy);
    return ++copyAttempts == 2;
}

static POINT center(RECT r) { return {(r.left + r.right) / 2, (r.top + r.bottom) / 2}; }

// Compare the accumulated partial paints against a clean full repaint. Includes
// old handles, moving badges and the lens flipping at the edges of the monitor.
static void checkFrame(HWND w, Editor& e) {
    int width = e.bounds.right, height = e.bounds.bottom;
    Surface diff(e.source, width, height);
    auto saved = std::move(e.backbuf);
    e.preview(w, diff.dc, e.bounds);
    e.backbuf = std::move(saved);
    assert(BitBlt(diff.dc, 0, 0, width, height, output, 0, 0, SRCINVERT));
    diff.detach();
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    std::vector<DWORD> pixels(width * height);
    assert(GetDIBits(diff.dc, diff.bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS) == height);
    for (int i = 0; i < width * height; ++i) {
        if (!(pixels[i] & 0xffffff)) continue;
        std::fprintf(stderr, "partial repaint mismatch at %d,%d dpi=%u cursor=%ld,%ld xor=%lx\n",
                     i % width, i / width, e.dpi, e.cursor.x, e.cursor.y, pixels[i]);
        std::abort();
    }
}
static void adjustSelection(HWND w, Editor& e, UINT dpi) {
    const RECT initial{200,160,540,340};
    auto reset = [&] {
        e.dpi = dpi;
        e.phase = Phase::Ready;
        e.action = CaptureAction::None;
        e.tool = Command::Select;
        e.selection = initial;
        e.pills = {}; e.bar = {}; e.stylebar = {};
        invalidate(w, nullptr, FALSE);
    };
    auto send = [&](UINT msg, POINT pt) {
        SendMessageW(w, msg, msg == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(pt.x,pt.y));
        assert(IsRectEmpty(&pending));
    };
    for (int i=0; i<8; ++i) {
        reset();
        auto pts = e.handles();
        POINT start{pts[i].x+2,pts[i].y+2}, anchor = pts[(i+4)%8];
        send(WM_LBUTTONDOWN,start);
        assert(e.handleIndex==i && EqualRect(&e.selection,&initial));
        send(WM_MOUSEMOVE,{anchor.x+2,anchor.y+2});
        assert(!IsRectEmpty(&e.selection));
        checkFrame(w,e);
        const LONG x = pts[i].x<anchor.x ? 640 : 100, y = pts[i].y<anchor.y ? 440 : 60;
        send(WM_MOUSEMOVE,{x+2,start.y});
        assert(e.selection.top==initial.top && e.selection.bottom==initial.bottom);
        send(WM_MOUSEMOVE,{x+2,y+2});
        RECT want = initial;
        if (pts[i].x!=anchor.x) { want.left=std::min(anchor.x,x); want.right=std::max(anchor.x,x); }
        if (pts[i].y!=anchor.y) { want.top=std::min(anchor.y,y); want.bottom=std::max(anchor.y,y); }
        assert(EqualRect(&e.selection,&want));
        checkFrame(w,e);
        send(WM_MOUSEMOVE,start);
        assert(EqualRect(&e.selection,&initial));
        send(WM_LBUTTONUP,start);
        assert(e.phase==Phase::Ready && e.handleIndex==-1);
        checkFrame(w,e);
    }
    for (LONG x : {100,370,720}) for (LONG y : {40,250,500}) {
        reset();
        send(WM_LBUTTONDOWN,{x,y});
        RECT want{std::min(x,200L),std::min(y,160L),std::max(x+1,540L),std::max(y+1,340L)};
        assert(EqualRect(&e.selection,&want));
        send(WM_LBUTTONUP,{x,y});
        assert(EqualRect(&e.selection,&want));
        checkFrame(w,e);
    }
    reset();
    send(WM_LBUTTONDOWN,{720,250});
    send(WM_LBUTTONUP,{100,200});
    assert(e.selection.left==101 && e.selection.right==200 && e.selection.top==160 && e.selection.bottom==340);
    reset();
    send(WM_LBUTTONDOWN,{370,250});
    send(WM_LBUTTONUP,{0,639});
    assert(e.selection.left==0 && e.selection.right==340 && e.selection.top==460 && e.selection.bottom==640);
    invalidate(w, nullptr, FALSE);
}

static void exercise(HWND w, Editor& e, UINT dpi) {
    e.dpi = dpi;
    e.barMonitor = e.bounds;
    e.bar.layout(dpi, e.bounds.right - e.px(16));
    e.bar.move(10, 350, e.bounds);
    e.selection = {60, 55, 580, 320};
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    e.tool = Command::Select;
    e.layoutStyleBar(e.bounds);
    auto pointer = [&](UINT msg, POINT p, WPARAM flags = 0) {
        SendMessageW(w, msg, flags, MAKELPARAM(p.x, p.y));
        if (e.phase != Phase::Done) assert(IsRectEmpty(&pending));
    };
    auto click = [&](POINT p) {
        pointer(WM_LBUTTONDOWN, p, MK_LBUTTON);
        if (e.phase != Phase::Done) pointer(WM_LBUTTONUP, p);
    };
    auto slot = [&](Command cmd) {
        for (int i = 0; i < kToolbarCount; ++i) if (kToolbarItems[i].command == cmd) return i;
        std::abort();
    };
    auto hoverColor = [&](int i) {
        auto r = e.bar.slots[i];
        return GetPixel(e.backbuf->dc, r.left + e.px(6), center(r).y);
    };
    int previous = -1;
    for (Command cmd : {Command::Box, Command::Record, Command::Longshot, Command::Formula, Command::More}) {
        int i = slot(cmd);
        pointer(WM_MOUSEMOVE, center(e.bar.slots[i]));
        assert(e.hover == i && hoverColor(i) == RGB(57, 57, 63));
        if (previous >= 0) assert(hoverColor(previous) == RGB(25, 25, 28));
        previous = i;
    }
    SendMessageW(w, WM_MOUSELEAVE, 0, 0);
    assert(e.hover == -1 && hoverColor(previous) == RGB(25, 25, 28));
    auto more = center(e.bar.slots[slot(Command::More)]);
    menuChoice = 0;
    click(more);
    assert(e.phase == Phase::Ready && e.action == CaptureAction::None);
    menuChoice = 20;
    bool before = capturePrefs.coordinates;
    click(more);
    assert(e.phase == Phase::Ready && capturePrefs.coordinates != before);
    click(more);
    assert(capturePrefs.coordinates == before);
    menuChoice = 11;
    click(more);
    assert(e.phase == Phase::Ready && e.action == CaptureAction::None);
    menuChoice = 12;
    click(more);
    assert(e.phase == Phase::Done && e.action == CaptureAction::Gif);
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    click(center(e.bar.slots[slot(Command::Box)]));
    pointer(WM_LBUTTONDOWN, {120, 155}, MK_LBUTTON);
    pointer(WM_MOUSEMOVE, {250, 215}, MK_LBUTTON);
    auto pixel = [&](int x, int y) { return GetPixel(e.backbuf->dc, x, y); };
    assert(pixel(250, 190) == kPalette[0]);
    pointer(WM_MOUSEMOVE, {360, 260}, MK_LBUTTON);
    assert(pixel(250, 190) == RGB(255, 255, 255) && pixel(360, 190) == kPalette[0]);
    checkFrame(w, e);
    pointer(WM_LBUTTONUP, {360, 260});
    checkFrame(w, e);
    for (const auto& item : e.styleItems) {
        if (item.kind == StyleItem::Kind::Color && item.value == 4) click(center(item.rect));
    }
    assert(e.marks.size() == 1 && pixel(360, 190) == kPalette[4]);
    auto historySize = e.undo.size();
    pointer(WM_LBUTTONDOWN, center(e.slider), MK_LBUTTON);
    pointer(WM_MOUSEMOVE, {e.slider.right, center(e.slider).y}, MK_LBUTTON);
    assert(e.marks.back().thickness == 18 && pixel(367, 190) == kPalette[4]);
    pointer(WM_LBUTTONUP, {e.slider.right, center(e.slider).y});
    assert(e.undo.size() == historySize + 1);
    click(center(e.bar.slots[slot(Command::Undo)]));
    assert(e.marks.back().thickness == 3 && pixel(367, 190) == RGB(255, 255, 255));
    click(center(e.bar.slots[slot(Command::Undo)]));
    assert(pixel(360, 190) == kPalette[0]);
    auto savedUndo = e.undo.size(), savedRedo = e.redo.size();
    click({800,190});
    assert(e.selection.left==60 && e.selection.right==801 && e.tool==Command::Box);
    assert(e.undo.size()==savedUndo && e.redo.size()==savedRedo && e.marks.size()==1);
    checkFrame(w,e);
    click(center(e.bar.slots[slot(Command::Redo)]));
    assert(pixel(360, 190) == kPalette[4]);
    click(center(e.bar.slots[slot(Command::Redo)]));
    assert(e.marks.back().thickness == 18);
    SendMessageW(w, WM_KEYDOWN, 'S', 0); // Synthetic save returns false, as on cancellation.
    assert(e.phase == Phase::Ready && e.marks.size() == 1);
    copyAttempts = 0;
    auto selection = e.selection;
    click(center(e.bar.slots[slot(Command::Copy)]));
    assert(copyAttempts == 1 && e.phase == Phase::Ready && e.action == CaptureAction::None);
    assert(e.marks.size() == 1 && EqualRect(&selection, &e.selection));
    SendMessageW(w, WM_KEYDOWN, VK_RETURN, 0);
    assert(copyAttempts == 2 && e.phase == Phase::Done && e.action == CaptureAction::Copy);
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    for (int n = 0; n < 3; ++n) click(center(e.bar.slots[slot(Command::Undo)]));
    assert(e.marks.empty());
    click(center(e.bar.slots[slot(Command::Brush)]));
    pointer(WM_LBUTTONDOWN, {124, 162}, MK_LBUTTON);
    for (int i = 0; i < 26; ++i) pointer(WM_MOUSEMOVE, {125 + i * 8, 162 + (i%6) * 6}, MK_LBUTTON);
    checkFrame(w, e);
    pointer(WM_LBUTTONUP, {337, 196});
    checkFrame(w, e);
    POINT grip{e.bar.frame.left + 3, e.bar.frame.top + e.px(12)};
    pointer(WM_LBUTTONDOWN, grip, MK_LBUTTON);
    assert(e.draggingBar);
    pointer(WM_MOUSEMOVE, {grip.x + 6, grip.y + 55}, MK_LBUTTON);
    checkFrame(w, e);
    pointer(WM_LBUTTONUP, {grip.x + 8, grip.y + 40});
    checkFrame(w, e);
    click(center(e.bar.slots[slot(Command::Undo)]));
    assert(e.marks.empty());
    for (auto [cmd, out] : {std::pair{Command::Longshot, CaptureAction::Longshot},
                           std::pair{Command::Record, CaptureAction::Record},
                           std::pair{Command::Formula, CaptureAction::Formula}}) {
        e.phase = Phase::Ready;
        e.action = CaptureAction::None;
        click(center(e.bar.slots[slot(cmd)]));
        assert(e.phase == Phase::Done && e.action == out);
    }
}

static void fillRectangles(HWND w, Editor& e, UINT dpi) {
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    e.dpi = dpi;
    e.tool = Command::Select;
    e.selection = {40,40,900,350};
    e.barMonitor = e.bounds;
    e.bar.layout(dpi, 940);
    e.bar.move(10,370,e.bounds);
    e.marks.clear(); e.undo.clear(); e.redo.clear();
    e.inkColor = kPalette[0];
    invalidate(w,nullptr,FALSE);
    auto send = [&](UINT msg, int x, int y) {
        SendMessageW(w,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(x,y));
    };
    auto clickStyle = [&](StyleItem::Kind kind, int value) {
        for (auto item : e.styleItems) {
            if (item.kind!=kind || item.value!=value) continue;
            POINT p=center(item.rect);
            send(WM_LBUTTONDOWN,p.x,p.y);
            send(WM_LBUTTONUP,p.x,p.y);
            checkFrame(w,e);
            return;
        }
        std::abort();
    };
    auto pixel = [&](int x,int y) { return GetPixel(e.backbuf->dc,x,y); };
    SendMessageW(w,WM_KEYDOWN,'R',0);
    assert(e.tool==Command::Box && !e.fillBox);
    clickStyle(StyleItem::Kind::BoxMode,1);
    assert(e.solidBox() && IsRectEmpty(&e.slider));
    send(WM_LBUTTONDOWN,420,260);
    send(WM_MOUSEMOVE,120,130);
    assert(pixel(121,131)==RGB(0,0,0));
    send(WM_MOUSEMOVE,180,160);
    assert(pixel(121,131)==RGB(255,255,255));
    checkFrame(w,e);
    send(WM_LBUTTONUP,180,160);
    assert(e.marks.back().filled && pixel(420,260)==RGB(0,0,0));
    clickStyle(StyleItem::Kind::Color,4);
    assert(pixel(300,210)==kPalette[4] && e.inkColor==kPalette[0]);
    acceptColor=false;
    clickStyle(StyleItem::Kind::CustomColor,0);
    assert(e.undo.size()==2 && pixel(300,210)==kPalette[4]);
    acceptColor=true;
    clickStyle(StyleItem::Kind::CustomColor,0);
    assert(pixel(300,210)==RGB(21,59,107));
    clickStyle(StyleItem::Kind::BoxMode,0);
    assert(!e.solidBox() && pixel(300,210)==RGB(255,255,255));
    assert(pixel(300,160)==kPalette[0]);
    e.command(w,Command::Undo);
    assert(e.solidBox() && e.marks[0].color==RGB(21,59,107));
    e.command(w,Command::Redo);
    assert(!e.solidBox() && e.marks[0].color==kPalette[0]);
    clickStyle(StyleItem::Kind::BoxMode,1);
    SendMessageW(w,WM_KEYDOWN,'K',0);
    assert(e.solidBox() && e.activeColor()==RGB(0,0,0));
    send(WM_LBUTTONDOWN,525,190);
    send(WM_LBUTTONUP,575,240);
    auto crop=e.flatten(); assert(crop);
    Surface result(e.source,0,0,crop->bitmap);
    for(int y=159;y<=261;++y) for(int x=179;x<=421;++x) {
        bool inside=x>=180 && x<=420 && y>=160 && y<=260;
        assert(GetPixel(result.dc,x-40,y-40)==(inside ? RGB(21,59,107) : RGB(255,255,255)));
    }
    assert(GetPixel(result.dc,525-40,190-40)==RGB(0,0,0));
    assert(GetPixel(result.dc,575-40,240-40)==RGB(0,0,0));
    SendMessageW(w,WM_KEYDOWN,'R',0);
    assert(e.tool==Command::Box && !e.solidBox());
}

static void editText(HWND w, Editor& e, UINT dpi) {
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    e.dpi = dpi;
    e.tool = Command::Label;
    e.selection = {40,40,900,420};
    e.barMonitor = e.bounds;
    e.bar.layout(dpi, 940);
    e.bar.move(10, 450, e.bounds);
    e.layoutStyleBar(e.bounds);
    e.fontSize = 19;
    e.inkColor = kPalette[0];
    e.marks.clear(); e.undo.clear(); e.redo.clear();
    invalidate(w,nullptr,FALSE);
    const POINT start{128,105};
    auto press = [&](int x, int y) {
        SendMessageW(w,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
        assert(e.input && GetFocus()==e.input);
    };
    auto replace = [&](const wchar_t* value) {
        SendMessageW(e.input,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(value));
    };
    auto open = [&] {
        press(start.x+3,start.y+6);
        assert(e.editingLabel==0);
        SendMessageW(e.input,WM_LBUTTONUP,0,MAKELPARAM(3,6));
    };
    auto finish = [&](bool accept) {
        e.endLabel(w,accept);
        assert(!e.input && !e.inputBrush && !e.editingLabel);
        present(w);
        checkFrame(w,e);
    };
    // Check a real EDIT painting over two different colors, including an
    // existing annotation in desktop rather than child coordinates.
    e.marks.push_back({Command::Box,{{start.x,start.y+1},{start.x+12,start.y+3}}, {}, 3, RGB(0,0,0), 19, 1, 1.f, true});
    e.committed();
    press(start.x,start.y);
    RECT rc{}; GetClientRect(e.input,&rc);
    Surface field(e.source,rc.right,rc.bottom);
    PatBlt(field.dc,0,0,rc.right,rc.bottom,BLACKNESS);
    SendMessageW(e.input,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(field.dc),PRF_CLIENT);
    assert(GetPixel(field.dc,5,2)==RGB(0,0,0));
    assert(GetPixel(field.dc,21,2)==RGB(255,255,255));
    finish(false);
    e.command(w,Command::Undo);
    assert(e.marks.empty());
    press(start.x,start.y);
    const std::wstring original=L"截图文字修改\r\n第二行";
    replace(original.c_str());
    assert(SendMessageW(e.input,EM_GETLINECOUNT,0,0)==2);
    finish(true);
    assert(e.marks.size()==1 && e.undo.size()==1 && e.redo.empty());
    assert(!e.labelAt({start.x+e.px(230),start.y+8}));
    int oldFont=e.marks[0].fontSize;
    press(530,260); replace(L"later"); finish(true);
    e.command(w,Command::Select);
    press(start.x+2,start.y+8);
    assert(e.tool==Command::Label && e.editingLabel==0 && e.labelText()==original);
    SendMessageW(e.input,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(oldFont*2,8));
    SendMessageW(e.input,WM_LBUTTONUP,0,MAKELPARAM(oldFont*2,8));
    DWORD lo=0,hi=0;
    SendMessageW(e.input,EM_GETSEL,reinterpret_cast<WPARAM>(&lo),reinterpret_cast<LPARAM>(&hi));
    assert(lo==0 && hi>lo && hi<original.size());
    replace(L"更改");
    auto changed=L"更改"+original.substr(hi);
    assert(e.labelText()==changed);
    e.inkColor=kPalette[4]; e.setSize(24); e.updateStyle(w);
    finish(true);
    assert(e.marks.size()==2 && e.marks[0].label==changed && e.marks[1].label==L"later");
    assert(e.marks[0].color==kPalette[4] && e.marks[0].fontSize==e.px(24) && e.undo.size()==3);
    assert(e.marks[0].points.front().x==start.x && e.marks[0].points.front().y==start.y);
    e.command(w,Command::Undo);
    assert(e.marks[0].label==original && e.marks[0].color==kPalette[0] && e.marks[0].fontSize==oldFont);
    open(); replace(L"discard"); finish(false);
    assert(e.marks[0].label==original && e.redo.size()==1);
    e.command(w,Command::Redo);
    assert(e.marks[0].label==changed && e.marks[0].color==kPalette[4]);
    open(); finish(true);
    assert(e.undo.size()==3);
    open();
    SendMessageW(e.input,WM_CHAR,1,0); // Ctrl+A
    replace(L""); finish(true);
    assert(e.marks.size()==1 && e.marks[0].label==L"later");
    e.command(w,Command::Undo);
    assert(e.marks.size()==2 && e.marks[0].label==changed && e.marks[1].label==L"later");
    e.command(w,Command::Redo);
    assert(e.marks.size()==1 && e.marks[0].label==L"later");
    for (int i=0;i<4;++i) e.command(w,Command::Undo);
    assert(e.marks.empty() && e.undo.empty());
    for (int i=0;i<4;++i) e.command(w,Command::Redo);
    assert(e.marks.size()==1 && e.marks[0].label==L"later" && e.redo.empty());
}

static void blurRedaction(HWND w, Editor& e, UINT dpi) {
    e.phase = Phase::Ready;
    e.action = CaptureAction::None;
    e.dpi = dpi;
    e.tool = Command::Select;
    e.selection = {40,40,900,350};
    e.barMonitor = e.bounds;
    e.bar.layout(dpi, 940);
    e.bar.move(10,370,e.bounds);
    e.marks.clear(); e.undo.clear(); e.redo.clear();
    e.thickness = 3;
    // A high-contrast checkerboard with cells about as wide as a letter stroke.
    const int cell = e.px(4);
    // It reaches past the blur radius on every side, so the average stays mid gray.
    for (int y = 0; y < 420; ++y) for (int x = 0; x < 540; ++x)
        SetPixelV(e.source, x, y, (x/cell + y/cell) % 2 ? RGB(0,0,0) : RGB(255,255,255));
    invalidate(w,nullptr,FALSE);
    auto send = [&](UINT msg, int x, int y) {
        SendMessageW(w,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(x,y));
    };
    auto click = [&](POINT p) { send(WM_LBUTTONDOWN,p.x,p.y); send(WM_LBUTTONUP,p.x,p.y); };
    auto toolbar = [&](Command cmd) {
        for (int i = 0; i < kToolbarCount; ++i) if (kToolbarItems[i].command == cmd) return click(center(e.bar.slots[i]));
    };
    auto choose = [&](Command cmd) {
        for (auto item : e.styleItems)
            if (item.kind == StyleItem::Kind::Tool && item.value == int(cmd)) return click(center(item.rect));
        std::abort();
    };
    // The export must match the live frame, hide the checkerboard on every pixel
    // of the inclusive span and leave every other pixel alone.
    auto check = [&](RECT hidden) {
        checkFrame(w,e);
        auto crop = e.flatten();
        assert(crop);
        Surface result(e.source,0,0,crop->bitmap);
        for (int y = 130; y < 270; ++y) for (int x = 90; x < 420; ++x) {
            COLORREF out = GetPixel(result.dc, x-e.selection.left, y-e.selection.top);
            assert(out == GetPixel(e.backbuf->dc,x,y));
            if (PtInRect(&hidden,{x,y})) {
                for (int value : {GetRValue(out), GetGValue(out), GetBValue(out)}) assert(std::abs(value-128) <= 4);
            } else assert(out == GetPixel(e.source,x,y));
        }
    };
    BYTE keys[256]{};
    keys[VK_SHIFT] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(w,WM_KEYDOWN,'M',0);
    keys[VK_SHIFT] = 0;
    SetKeyboardState(keys);
    assert(e.tool == Command::Blur);
    choose(Command::Mosaic);
    assert(e.tool == Command::Mosaic);
    choose(Command::Blur);
    assert(e.tool == Command::Blur);
    toolbar(Command::Box);
    toolbar(Command::Mosaic); // The button returns to the last choice.
    assert(e.tool == Command::Blur);
    send(WM_LBUTTONDOWN,140,150);
    send(WM_MOUSEMOVE,380,250);
    checkFrame(w,e);
    send(WM_MOUSEMOVE,330,260);
    checkFrame(w,e);
    send(WM_LBUTTONUP,360,240);
    const RECT hidden{140,150,361,241};
    check(hidden);
    e.command(w,Command::Undo);
    present(w);
    check({});
    e.command(w,Command::Redo);
    present(w);
    check(hidden);
}

static void detectWindows(HWND w, Editor& e, UINT dpi) {
    e.dpi = dpi;
    e.detectorMonitor = e.bounds;
    auto send = [&](UINT msg, int x, int y, WPARAM key = 0) {
        SendMessageW(w, msg, key, MAKELPARAM(x,y));
        if (e.phase != Phase::Done) assert(IsRectEmpty(&pending));
    };
    auto click = [&](POINT p) {
        send(WM_LBUTTONDOWN, p.x, p.y, MK_LBUTTON);
        send(WM_LBUTTONUP, p.x, p.y);
    };
    auto first = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE, 40, 45, 480, 310, nullptr, nullptr, nullptr, nullptr);
    auto front = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE, 120, 85, 450, 240, nullptr, nullptr, nullptr, nullptr);
    auto child = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 30, 20, 150, 80, front, nullptr, nullptr, nullptr);
    auto small = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE, 16, 12, 52, 24, child, nullptr, nullptr, nullptr);
    auto popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE, 425, 180, 96, 51, nullptr, nullptr, nullptr, nullptr);
    assert(first && front && child && small && popup);
    e.targets.scan({-60, -20, 900, 620});
    auto hit = e.targets.at({245,155});
    assert(hit.window == front && hit.rect.left == 180 && hit.rect.top == 105);
    e.targets.scan(e.bounds);
    RECT back{40,45,520,355}, top{120,85,570,325}, pane{150,105,300,185};
    send(WM_MOUSEMOVE, 76, 110);
    assert(EqualRect(&e.suggested, &back) && IsRectEmpty(&e.selection));
    RECT tiny{166,117,218,141}, floating{425,180,521,231};
    // The button is a fragment. Its pane counts as a block unless scaling makes it one too.
    const RECT usual = dpi <= 120 ? pane : top;
    auto zoom = [&](int x, int y, int steps) {
        for (int i = 0; i < std::abs(steps); ++i)
            send(WM_MOUSEWHEEL, x, y, MAKEWPARAM(0, steps > 0 ? WHEEL_DELTA : -WHEEL_DELTA));
    };
    // Crossing directly into a new window or child takes one input event.
    send(WM_MOUSEMOVE, 458, 200);
    assert(EqualRect(&e.suggested, &floating));
    checkFrame(w, e);
    // Moving back and forth across the last pixel must not flash the window behind.
    for (int i = 0; i < 12; ++i) {
        send(WM_MOUSEMOVE, 520 + i%2, 200);
        advanceHover(w, 8);
        assert(EqualRect(&e.suggested, &floating));
    }
    // Continued motion within the larger window cannot keep extending the deadline.
    send(WM_MOUSEMOVE, 528, 200);
    advanceHover(w, 8);
    send(WM_MOUSEMOVE, 533, 200);
    advanceHover(w, 8);
    assert(EqualRect(&e.suggested, &top));
    send(WM_MOUSEMOVE, 253, 167);
    advanceHover(w, Editor::edgeDelay);
    assert(EqualRect(&e.suggested, &usual));
    // Crossing the button inside does not change the outline.
    send(WM_MOUSEMOVE, 185, 135);
    advanceHover(w, Editor::edgeDelay);
    assert(EqualRect(&e.suggested, &usual));
    checkFrame(w, e);
    zoom(185, 135, -2);
    assert(EqualRect(&e.suggested, &tiny));
    checkFrame(w, e);
    send(WM_MOUSEWHEEL, 185, 135, MAKEWPARAM(0, WHEEL_DELTA));
    assert(EqualRect(&e.suggested, &pane));
    send(WM_MOUSEMOVE, 188, 134);
    assert(EqualRect(&e.suggested, &pane));
    send(WM_MOUSEWHEEL, 188, 134, MAKEWPARAM(0, -WHEEL_DELTA));
    assert(EqualRect(&e.suggested, &tiny));
    send(WM_MOUSEWHEEL, 188, 134, MAKEWPARAM(0, WHEEL_DELTA));
    send(WM_MOUSEWHEEL, 188, 134, MAKEWPARAM(0, WHEEL_DELTA));
    assert(EqualRect(&e.suggested, &top));
    // A late reply must neither hijack a different point nor undo a wheel choice.
    auto result = std::make_shared<windowSnap::Query>();
    result->target = small;
    result->point = {188,134};
    RECT virtualItem{175,125,202,139};
    result->boxes.push_back(virtualItem);
    result->done = true;
    e.detector.pending = result;
    SendMessageW(w, windowSnap::readyMessage, 0, 0);
    assert(EqualRect(&e.suggested, &top));
    result->point = {300,155};
    e.detector.pending = result;
    SendMessageW(w, windowSnap::readyMessage, 0, 0);
    assert(EqualRect(&e.suggested, &top));
    capturePrefs.smartWindow = false;
    send(WM_MOUSEMOVE, 190, 142);
    assert(IsRectEmpty(&e.suggested));
    capturePrefs.smartWindow = true;
    send(WM_MOUSEMOVE, 185, 135);
    advanceHover(w, Editor::probeDelay);
    assert(EqualRect(&e.suggested, &usual));
    zoom(185, 135, -2);
    result->point = {185,135};
    result->boxes = {virtualItem};
    e.detector.pending = result;
    assert(EqualRect(&e.suggested, &tiny));
    SendMessageW(w, windowSnap::readyMessage, 0, 0);
    assert(EqualRect(&e.suggested, &tiny)); // Never jump to a smaller item on its own.
    zoom(185, 135, -1);
    assert(EqualRect(&e.suggested, &virtualItem));
    send(WM_MOUSEMOVE, 253, 167);
    advanceHover(w, Editor::edgeDelay);
    advanceHover(w, Editor::probeDelay);
    result->point = {253,167};
    result->target = child;
    result->boxes = {{242,158,282,179}};
    result->done = false;
    e.detector.pending = result;
    advanceHover(w, 120);
    assert(!e.hoverDue && EqualRect(&e.suggested, &usual));
    result->point = {244,170}; // Stale provider reply must not replace the pane.
    result->done = true;
    SendMessageW(w, windowSnap::readyMessage, 0, 0);
    assert(EqualRect(&e.suggested, &usual));
    send(WM_MOUSEMOVE, 185, 135);
    send(WM_MOUSELEAVE, 0, 0);
    advanceHover(w, 200);
    assert(IsRectEmpty(&e.suggested));
    send(WM_MOUSEMOVE, 458, 200);
    send(WM_MOUSEMOVE, 151, 135);
    assert(EqualRect(&e.suggested, &floating));
    send(WM_LBUTTONDOWN, 151, 135, MK_LBUTTON);
    advanceHover(w, 200);
    assert(!e.hoverDue && EqualRect(&e.selection, &usual));
    send(WM_LBUTTONUP, 152, 136);
    assert(EqualRect(&e.selection, &usual));
    click(center(e.pills.slot(2)));
    assert(EqualRect(&e.selection, &top));
    for (int i : {0, 1, 3}) {
        auto pt = center(e.pills.slot(i));
        send(WM_MOUSEMOVE, pt.x, pt.y);
        assert(e.pills.hover == i);
        click(pt);
        assert(e.effects.panelSlot(w) == i);
        if (i == 0) send(WM_MOUSEWHEEL, pt.x, pt.y, MAKEWPARAM(0, WHEEL_DELTA));
        assert(e.effects.enabled(i));
        if (i == 3) {
            // No matte beside the preview. Its surroundings match the dimmed desktop.
            const RECT canvas = e.effects.canvas(e.selection, e.dpi);
            const int x = e.selection.left + 6, y = (e.selection.top + e.selection.bottom) / 2;
            assert(canvas.left > x + 4 && canvas.top == e.selection.top && canvas.bottom == e.selection.bottom);
            assert(e.dimmed && GetPixel(output, x, y) == GetPixel(e.dimmed->dc, x, y));
            checkFrame(w, e);
        }
        if (i == 0) {
            auto rounded = e.flatten();
            assert(rounded);
            auto image = captureEffects::imageView(rounded->bitmap);
            Gdiplus::Color corner, centerPixel;
            assert(image && image->GetPixel(0, 0, &corner) == Gdiplus::Ok && corner.GetA() == 0);
            assert(image->GetPixel(120, 130, &centerPixel) == Gdiplus::Ok && centerPixel.GetA() == 255);
        }
        click(pt);
        assert(e.effects.panelSlot(w) == -1);
    }
    auto crop = e.flatten();
    BITMAP bm{};
    assert(crop && GetObjectW(crop->bitmap, sizeof bm, &bm) && bm.bmWidth > 450 && bm.bmHeight > 240);
    e.effects = {};
    e.selection = {185, 135, 399, 310};
    click(center(e.pills.slot(2)));
    assert(EqualRect(&e.selection, &top));
    e.selection = {}; e.bar = {}; e.pills = {};
    invalidate(w, nullptr, FALSE);
    send(WM_LBUTTONDOWN, 185, 135, MK_LBUTTON);
    for (POINT p : {POINT{520,344}, POINT{524,349}, POINT{920,608}, POINT{180,127}, POINT{23,27}}) {
        send(WM_MOUSEMOVE, p.x, p.y, MK_LBUTTON);
        checkFrame(w, e);
    }
    send(WM_MOUSEMOVE, 337, 223, MK_LBUTTON);
    send(WM_LBUTTONUP, 337, 223);
    checkFrame(w, e);
    RECT drag{185,135,338,224};
    assert(EqualRect(&e.selection, &drag));
    e.selection = {}; e.bar = {}; e.pills = {};
    e.onSelect = CaptureAction::Record;
    e.dpi = dpi; // Toolbar layout above may have adopted the monitor's scale.
    e.detectorMonitor = e.bounds;
    click({185,135});
    assert(e.phase == Phase::Done && e.action == CaptureAction::Record && EqualRect(&e.selection, &usual));
    DestroyWindow(popup);
    DestroyWindow(front);
    DestroyWindow(first);
    e.onSelect = CaptureAction::None;
    invalidate(w, nullptr, FALSE);
}

static void visualPanels(HDC display, UINT dpi) {
    Surface source(display, 2000, 1200);
    RECT bounds{0,0,2000,1200};
    PatBlt(source.dc, 0, 0, 2000, 1200, WHITENESS);
    Editor e(source.dc, bounds, true);
    e.dpi = dpi;
    int x = bounds.right - e.px(8) - e.px(164) - e.px(18);
    int y = bounds.bottom - e.px(8) - e.px(124) - e.px(20);
    auto lens = [&](int d) { return e.lensRect(nullptr, {x+d,y+d}, &e.lensSide); };
    assert(lens(0).left > x && lens(0).top > y);
    assert(lens(1).right < x && lens(1).bottom < y);
    assert(lens(-1).right < x && lens(-1).bottom < y);
    lens(-e.px(25));
    assert(!e.lensSide.left && !e.lensSide.above);
    RECT card{120, 87, 120+e.px(224), 87+e.px(130)}, tile{1880-e.px(240), 950-e.px(105), 1880, 950};
    for (auto r : {card, tile}) {
        SetDCBrushColor(source.dc, RGB(37,49,64));
        FillRect(source.dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    // A single stroke inside a panel must not be mistaken for its boundary.
    PatBlt(source.dc, 190, 110, 2, 16, WHITENESS);
    windowSnap::Index index;
    index.windows.push_back({nullptr, bounds});
    windowSnap::Detector detector;
    auto at = [&](POINT p) { return detector.detect(index, p, source.dc, bounds, dpi, 8); };
    RECT r = at({220,120});
    assert(EqualRect(&r, &card));
    r = at({1711,912});
    assert(EqualRect(&r, &tile));
    r = at({220,152});
    assert(EqualRect(&r, &card));
    for (POINT point : {POINT{0,0}, POINT{1999,1199}, POINT{419,518}}) {
        r = at(point);
        assert(EqualRect(&r, &bounds));
    }
    // A custom-drawn card with a title, body lines and two buttons.
    auto fill = [&](RECT r, COLORREF color) {
        SetDCBrushColor(source.dc, color);
        FillRect(source.dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const int s = e.px(100);
    auto box = [&](int x, int y, int w, int h) { return RECT{700+x*s/100, 300+y*s/100, 700+(x+w)*s/100, 300+(y+h)*s/100}; };
    const RECT post = box(0,0,360,240), ok = box(250,190,90,30);
    fill(post, RGB(226,234,246));
    for (int i = 0; i < 12; ++i) fill(box(20+i*16,24,9,16), RGB(30,40,60));
    for (int line = 0; line < 3; ++line)
        for (int i = 0; i < 26; ++i) fill(box(20+i*11,70+line*28,6,10), RGB(70,80,100));
    fill(box(150,190,90,30), RGB(255,255,255));
    fill(ok, RGB(0,120,245));
    windowSnap::Detector drawn; // The first one caches the frozen desktop.
    auto look = [&](POINT p) { return drawn.detect(index, p, source.dc, bounds, dpi, 8); };
    r = look(center(ok));
    assert(EqualRect(&r, &post));
    r = drawn.step(r, true);
    assert(EqualRect(&r, &ok));
    r = drawn.step(r, false);
    assert(EqualRect(&r, &post));
    // The outline holds while the pointer travels over text and gaps.
    drawn.clear();
    look(center(ok));
    for (int y = 6; y < 236; y += 9) for (int x = 6; x < 356; x += 13) {
        RECT spot = box(x,y,1,1);
        r = look({spot.left, spot.top});
        assert(EqualRect(&r, &post));
    }
    assert(!bs_snap_is_block(90,30,2e6) && !bs_snap_is_block(1200,40,2e6) && !bs_snap_is_block(130,70,2e6));
    assert(bs_snap_is_block(300,180,2e6) && bs_snap_is_block(320,180,6e6) && bs_snap_is_block(150,80,1e5));
}

// Optional repeatable latency probe. No screen pixels or external HWNDs are sampled.
static void benchmark(const WNDCLASSW& cls) {
    constexpr int width = 5120, height = 1600;
    HDC display = GetDC(nullptr);
    Surface source(display, width, height), frame(display, width, height);
    ReleaseDC(nullptr, display);
    assert(source.previous && frame.previous);
    PatBlt(source.dc, 0, 0, width, height, WHITENESS);
    for (int x = 100; x < 2200; x += 300) PatBlt(source.dc, x, 150, 270, 180, BLACKNESS);
    Editor e(source.dc, {0,0,width,height});
    HWND w = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"", WS_POPUP,
                             0, 0, width, height, nullptr, nullptr, cls.hInstance, &e);
    assert(w && e.backbuf);
    target = w;
    output = frame.dc;
    invalidate(w, nullptr, FALSE);
    e.dpi = 120;
    e.detectorMonitor = e.bounds;
    e.targets.desktop = e.bounds;
    e.targets.windows.push_back({nullptr, {0,0,2560,1440}});
    auto event = [&](UINT msg, int x, int y) {
        SendMessageW(w, msg, msg == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(x,y));
        GdiFlush();
    };
    auto measure = [&](const char* name, auto move) {
        using clock = std::chrono::steady_clock;
        std::vector<double> ms;
        for (int i = 0; i < 105; ++i) {
            auto start = clock::now();
            move(i);
            double elapsed = std::chrono::duration<double, std::milli>(clock::now()-start).count();
            if (i >= 5) ms.push_back(elapsed);
        }
        std::sort(ms.begin(),ms.end());
        std::printf("%-16s median %.3f ms   p95 %.3f ms   max %.3f ms\n", name, ms[49], ms[94], ms[99]);
        std::fflush(stdout);
    };
    auto settle = [&] {
        advanceHover(w, Editor::edgeDelay);
        GdiFlush();
    };
    event(WM_MOUSEMOVE, 180, 220);
    settle();
    RECT card = e.suggested;
    assert(card.left == 100 && card.right == 370);
    measure("hover", [&](int i){ event(WM_MOUSEMOVE, 180+i, 220); });
    int switches = 0, parentFlashes = 0;
    measure("rapid sweep", [&](int i){
        RECT old = e.suggested;
        testTick += 8;
        event(WM_MOUSEMOVE, 180+(i%3)*300, (i%2) ? 355 : 315);
        if (EqualRect(&e.suggested, &e.targets.windows.front().rect)) ++parentFlashes;
        if (!EqualRect(&old, &e.suggested)) ++switches;
        if (!(i%2)) assert(e.suggested.left == 100+(i%3)*300);
    });
    assert(!parentFlashes && switches == 52 && e.suggested.left == 700);
    std::printf("PASS 105 moves, %d direct card changes, %d parent flashes\n", switches, parentFlashes);
    measure("switch cards", [&](int i){ event(WM_MOUSEMOVE, 180+(i%3)*300, 220); settle(); });
    measure("card to window", [&](int i){ event(WM_MOUSEMOVE, 180, (i%2) ? 355 : 315); settle(); });
    event(WM_LBUTTONDOWN, 60, 80);
    measure("drag region", [&](int i){ event(WM_MOUSEMOVE, 1300+i*7, 700+i*4); });
    event(WM_LBUTTONUP, 2030, 1120);
    assert(e.phase == Phase::Ready && e.selection.right == 2031);
    e.barMonitor = e.bounds;
    e.dpi = 120;
    e.bar.layout(e.dpi, 2500);
    e.bar.move(350, 1190, e.bounds);
    e.layoutStyleBar(e.bounds);
    invalidate(w, nullptr, FALSE);
    event(WM_LBUTTONDOWN, 354, 1210);
    assert(e.draggingBar);
    measure("move toolbar", [&](int i){ event(WM_MOUSEMOVE, 360+i*4, 1210+i); });
    event(WM_LBUTTONUP, 780, 1315);
    e.tool = Command::Box;
    event(WM_LBUTTONDOWN, 200, 220);
    measure("rectangle", [&](int i){ event(WM_MOUSEMOVE, 1100+i*6, 600+i*3); });
    event(WM_LBUTTONUP, 1750, 930);
    e.tool = Command::Brush;
    event(WM_LBUTTONDOWN, 130, 470);
    measure("brush", [&](int i){ event(WM_MOUSEMOVE, 140+i*6, 470+(i%8)*3); });
    event(WM_LBUTTONUP, 780, 470);
    for (int j = 0; j < 20; ++j) {
        Mark m{Command::Brush, {}};
        for (int i = 0; i < 180; ++i) m.points.push_back({210+i*6, 240+j*12+(i%7)*3});
        e.marks.push_back(std::move(m));
    }
    event(WM_LBUTTONDOWN, 150, 640);
    measure("brush over ink", [&](int i){ event(WM_MOUSEMOVE, 160+i*6, 640+(i%8)*3); });
    event(WM_LBUTTONUP, 810, 640);
    e.selection = e.bounds;
    e.marks.clear(); e.undo.clear();
    for (auto [cmd, name, wheel] : {std::tuple{Command::Mosaic, "mosaic", "mosaic wheel"},
                                   std::tuple{Command::Blur, "blur", "blur wheel"}}) {
        e.tool = cmd;
        e.thickness = 5;
        event(WM_LBUTTONDOWN, 60, 60);
        assert(e.phase == Phase::Drawing);
        event(WM_MOUSEMOVE, 4500, 1000);
        measure(name, [&](int i){ event(WM_MOUSEMOVE, 4500+i*5, 1000+i*5); });
        event(WM_LBUTTONUP, 5020, 1520);
        measure(wheel, [&](int i){
            SendMessageW(w, WM_MOUSEWHEEL, MAKEWPARAM(0, i%2 ? -WHEEL_DELTA : WHEEL_DELTA), MAKELPARAM(2500,800));
            GdiFlush();
            assert(e.marks.back().thickness == (i%2 ? 5 : 6));
        });
        e.marks.clear(); e.undo.clear();
    }
    target = nullptr;
    DestroyWindow(w);
}

int main(int argc, char** argv) {
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput startup;
    assert(Gdiplus::GdiplusStartup(&token, &startup, nullptr) == Gdiplus::Ok);
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"BloodSnap.EditorTest";
    cls.lpfnWndProc = procedure;
    assert(RegisterClassW(&cls));
    if (argc == 2 && !std::strcmp(argv[1], "--benchmark")) {
        benchmark(cls);
        Gdiplus::GdiplusShutdown(token);
        return 0;
    }
    for (UINT dpi : {96, 120, 144, 192}) {
        HDC display = GetDC(nullptr); // Format only, never sample the desktop.
        visualPanels(display, dpi);
        Surface source(display, 960, 640), frame(display, 960, 640);
        output = frame.dc;
        ReleaseDC(nullptr, display);
        assert(source.previous && PatBlt(source.dc, 0, 0, 960, 640, WHITENESS));
        Editor editor(source.dc, {0, 0, 960, 640});
        HWND w = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"", WS_POPUP,
                                 0, 0, 960, 640, nullptr, nullptr, cls.hInstance, &editor);
        assert(w && editor.backbuf);
        target = w;
        invalidate(w, nullptr, FALSE);
        detectWindows(w, editor, dpi);
        adjustSelection(w, editor, dpi);
        exercise(w, editor, dpi);
        fillRectangles(w, editor, dpi);
        editText(w, editor, dpi);
        blurRedaction(w, editor, dpi);
        if (updates) DeleteObject(updates);
        updates = nullptr;
        pending = {};
        target = nullptr;
        DestroyWindow(w);
    }
    Gdiplus::GdiplusShutdown(token);
    puts("PASS small popups, automatic child/button picking, drawn cards, wheel, stale queries, manual selection, eight reversible handles, outside expansion, side effects, immediate hover, drag pixels, current style, solid rectangle colors and export, blur choice, privacy and export, text selection, image-backed input, in-place edits, grouped undo/redo and toolbar routing at four DPIs");
    return 0;
}
