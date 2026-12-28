#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <wtsapi32.h>
#include <vector>
#include <string>

bool deliver(HWND owner, HBITMAP cropped, int action);

namespace {
enum class Phase { Ready, Selecting, Drawing, Done };
enum class Command { Select, Box, Oval, Line, Arrow, Brush, Mosaic, Cover, Label, Undo, Text, Translate, Pin, Save, Copy, Cancel };
struct Button {
    Command command;
    const wchar_t* title;
    const wchar_t* glyph;
    int key;
    bool ctrl;
};
// Segoe MDL2 Assets ships with both supported Windows versions.
constexpr Button buttons[] = {
    {Command::Select,L"框选 V",L"\uE8B0",'V',false}, {Command::Box,L"矩形 R",L"\uE739",'R',false},
    {Command::Oval,L"椭圆 E",L"○",'E',false}, {Command::Line,L"直线 L",L"╱",'L',false},
    {Command::Label,L"文字 T",L"T",'T',false}, {Command::Cover,L"遮挡 K",L"■",'K',false},
    {Command::Translate,L"翻译 Y",L"译",'Y',false},
    {Command::Brush,L"画笔 B",L"\uE70F",'B',false}, {Command::Arrow,L"箭头 A",L"↗",'A',false},
    {Command::Mosaic,L"马赛克 M",L"\uE80A",'M',false}, {Command::Undo,L"撤销 Ctrl+Z",L"\uE7A7",'Z',true},
    {Command::Text,L"识字 O",L"A",'O',false}, {Command::Pin,L"贴图 P",L"\uE718",'P',false},
    {Command::Save,L"保存 Ctrl+S",L"\uE896",'S',true}, {Command::Cancel,L"取消 Esc",L"\uE711",VK_ESCAPE,false},
    {Command::Copy,L"复制 Ctrl+C",L"\uE8C8",'C',true}
};
constexpr int count = sizeof buttons / sizeof *buttons;
constexpr COLORREF accent = RGB(51,136,255);
constexpr COLORREF ink = RGB(255,70,63);

RECT span(POINT a, POINT b) {
    return {std::min(a.x,b.x), std::min(a.y,b.y), std::max(a.x,b.x)+1, std::max(a.y,b.y)+1};
}

struct Surface {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    bool owned;
    Surface(HDC reference, int width, int height, HBITMAP source = nullptr)
        : dc(CreateCompatibleDC(reference)), bitmap(source ? source : CreateCompatibleBitmap(reference,width,height)),
          previous(dc && bitmap ? SelectObject(dc,bitmap) : nullptr), owned(!source) {}
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    void detach() {
        if (previous) SelectObject(dc,previous);
        previous = nullptr;
    }
    ~Surface() {
        detach();
        if (dc) DeleteDC(dc);
        if (owned && bitmap) DeleteObject(bitmap);
    }
};

struct Mark {
    Command tool;
    std::vector<POINT> points;
    std::wstring label{};
    int thickness=3;

    bool paint(HDC out, HDC source) const {
        POINT a = points.front(), b = points.back();
        RECT r = span(a,b);
        if (tool == Command::Mosaic) {
            int w = r.right-r.left, h = r.bottom-r.top;
            int sw = (w+13)/14, sh = (h+13)/14;
            Surface pixels(source,sw,sh);
            if (!pixels.previous) return false;
            SetStretchBltMode(pixels.dc,HALFTONE);
            SetBrushOrgEx(pixels.dc,0,0,nullptr);
            return StretchBlt(pixels.dc,0,0,sw,sh,source,r.left,r.top,w,h,SRCCOPY) &&
                   StretchBlt(out,r.left,r.top,w,h,pixels.dc,0,0,sw,sh,SRCCOPY);
        }
        if (tool == Command::Label) {
            HFONT font=CreateFontW(-thickness*4-12,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
            auto previous=SelectObject(out,font);
            SetBkMode(out,TRANSPARENT); SetTextColor(out,ink);
            bool ok=TextOutW(out,a.x,a.y,label.c_str(),int(label.size()));
            SelectObject(out,previous); DeleteObject(font); return ok;
        }
        if (tool == Command::Cover) return FillRect(out,&r,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        if (tool == Command::Oval) return Ellipse(out,r.left,r.top,r.right,r.bottom);
        if (tool == Command::Box) return Rectangle(out,r.left,r.top,r.right,r.bottom);
        if (tool == Command::Brush || tool == Command::Line) return Polyline(out,points.data(),static_cast<int>(points.size()));
        double angle = std::atan2(b.y-a.y,b.x-a.x);
        double size = std::min(18.0, std::hypot(b.x-a.x,b.y-a.y)*0.6);
        auto wing = [&](double offset) -> POINT {
            return {b.x-std::lround(size*std::cos(angle+offset)), b.y-std::lround(size*std::sin(angle+offset))};
        };
        POINT arrow[] = {a,b,wing(0.46),b,wing(-0.46)};
        return Polyline(out,arrow,5);
    }
};

void panel(HDC dc, RECT r, COLORREF background, const wchar_t* title = nullptr, COLORREF text = RGB(244,247,250)) {
    SetDCBrushColor(dc,background);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,12,12);
    if (title) {
        SetTextColor(dc,text);
        DrawTextW(dc,title,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    }
}

struct Editor {
    HDC source;
    RECT bounds;
    RECT selection{};
    RECT toolbar{};
    Phase phase = Phase::Ready;
    Command tool = Command::Select;
    POINT origin{};
    std::vector<Mark> marks;
    int hover = -1;
    int action = 0;
    int onSelect = 0;
    int thickness = 3;
    HWND input = nullptr;
    void endLabel(HWND window,bool accept) {
        if(!input) return;
        std::wstring value(GetWindowTextLengthW(input)+1,0);
        value.resize(GetWindowTextW(input,value.data(),int(value.size())));
        if(accept && !value.empty()) marks.push_back({Command::Label,{origin},value,thickness});
        DestroyWindow(input); input=nullptr;
        SetFocus(window); InvalidateRect(window,nullptr,FALSE);
    }
    int cell = 34, dpi = 96;
    HFONT font = nullptr, icons = nullptr;
    int handleIndex = -1;
    RECT original{};
    Editor(HDC dc, RECT area) : source(dc), bounds(area) {}
    ~Editor() {
        if (font) DeleteObject(font);
        if (icons) DeleteObject(icons);
    }
    int px(int n) const { return MulDiv(n,dpi,96); }
    void metrics(HWND window) {
        int next = GetDpiForWindow(window);
        if (font && icons && dpi == next) return;
        dpi = next ? next : 96;
        if (font) DeleteObject(font);
        if (icons) DeleteObject(icons);
        font = CreateFontW(-px(13),0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        icons = CreateFontW(-px(16),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe MDL2 Assets");
    }
    std::array<POINT,8> handles() const {
        auto [l,t,r,b] = selection;
        LONG x=(l+r)/2, y=(t+b)/2;
        return {{{l,t},{x,t},{r,t},{r,y},{r,b},{x,b},{l,b},{l,y}}};
    }
    int handleAt(POINT p) const {
        if (IsRectEmpty(&selection)) return -1;
        int best=-1;
        double distance=px(9);
        auto points=handles();
        for (int i=0;i<8;++i) {
            double d=std::hypot(p.x-points[i].x,p.y-points[i].y);
            if (d<distance) { best=i; distance=d; }
        }
        return best;
    }

    void position(HWND window, POINT p) {
        ClientToScreen(window,&p);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        if (!GetMonitorInfoW(MonitorFromPoint(p,MONITOR_DEFAULTTONEAREST),&info)) return;
        RECT m = info.rcMonitor;
        MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&m),2);
        metrics(window);
        cell = std::min<int>(px(34),(m.right-m.left-24)/count);
        int w = count*cell+8, h = px(40);
        int x = std::clamp<int>(selection.right-w,m.left+8,m.right-w-8);
        int y = selection.bottom+px(12);
        if (y+h+8 > m.bottom) y = selection.top-h-px(12);
        if (y < m.top+8) y = std::min(selection.bottom,m.bottom)-h-12;
        y = std::clamp<int>(y,m.top+8,m.bottom-h-8);
        toolbar = {x,y,x+w,y+h};
    }

    int hit(POINT p) const {
        RECT inside = toolbar;
        InflateRect(&inside,-4,-4);
        if (!PtInRect(&inside,p)) return -1;
        int i=(p.x-inside.left)/cell;
        return buttons[i].command==Command::Undo && marks.empty() ? -1 : i;
    }

    bool render(HDC dc) const {
        if (marks.empty()) return true;
        int saved = SaveDC(dc);
        if (!saved) return false;
        IntersectClipRect(dc,selection.left,selection.top,selection.right,selection.bottom);
        HPEN pen=nullptr;
        int width=0;
        SelectObject(dc,GetStockObject(NULL_BRUSH));
        SetStretchBltMode(dc,COLORONCOLOR);
        bool ok=true;
        for(const auto& mark:marks) {
            if(width!=mark.thickness) {
                width=mark.thickness;
                HPEN next=CreatePen(PS_SOLID,width,ink);
                if(!next) { ok=false; break; }
                SelectObject(dc,next);
                if(pen) DeleteObject(pen);
                pen=next;
            }
            if(!mark.paint(dc,source)) { ok=false; break; }
        }
        RestoreDC(dc,saved);
        if (pen) DeleteObject(pen);
        return ok;
    }

    void preview(HDC dc, RECT dirty) const {
        BitBlt(dc,dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top,source,dirty.left,dirty.top,SRCCOPY);
        int saved = SaveDC(dc);
        ExcludeClipRect(dc,selection.left,selection.top,selection.right,selection.bottom);
        Surface shade(source,1,1);
        if (shade.previous) {
            PatBlt(shade.dc,0,0,1,1,BLACKNESS);
            AlphaBlend(dc,dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top,
                       shade.dc,0,0,1,1,{AC_SRC_OVER,0,120,0});
        }
        RestoreDC(dc,saved);
        if (IsRectEmpty(&selection)) return;
        render(dc);
        SelectObject(dc,GetStockObject(DC_BRUSH));
        SelectObject(dc,GetStockObject(NULL_PEN));
        SelectObject(dc,font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc,TRANSPARENT);
        SetDCBrushColor(dc,accent);
        RECT frame = selection;
        auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        int stroke=px(2);
        InflateRect(&frame,stroke/2,stroke/2);
        for (int i=0;i<stroke;++i) {
            FrameRect(dc,&frame,brush);
            InflateRect(&frame,-1,-1);
        }
        if (phase==Phase::Drawing) return;
        for (auto pt : handles()) {
            int r=px(6);
            SetDCBrushColor(dc,RGB(255,255,255));
            Ellipse(dc,pt.x-r,pt.y-r,pt.x+r+1,pt.y+r+1);
            r=px(4);
            SetDCBrushColor(dc,accent);
            Ellipse(dc,pt.x-r,pt.y-r,pt.x+r+1,pt.y+r+1);
        }
        const auto dark = RGB(25,25,28);
        wchar_t size[80];
        swprintf(size,80,L"%ld,%ld  %ld × %ld  px",selection.left,selection.top,
                 selection.right-selection.left,selection.bottom-selection.top);
        SIZE measured{};
        GetTextExtentPoint32W(dc,size,static_cast<int>(wcslen(size)),&measured);
        int w=measured.cx+px(22), h=px(28);
        int x=std::max<int>(0,std::min<int>(selection.left,bounds.right-w));
        int y=selection.top-h-px(7);
        if (y<0) y=selection.top+px(8);
        RECT badge{x,y,x+w,y+h}, overlap{};
        if (phase==Phase::Ready && IntersectRect(&overlap,&badge,&toolbar)) {
            int top=toolbar.top-h-px(6);
            OffsetRect(&badge,0,(top>=0 ? top : toolbar.bottom+px(6))-y);
        }
        SetDCBrushColor(dc,RGB(52,52,56));
        RoundRect(dc,badge.left,badge.top,badge.right,badge.bottom,h,h);
        SetTextColor(dc,RGB(248,248,250));
        DrawTextW(dc,size,-1,&badge,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        if (phase!=Phase::Ready) return;
        panel(dc,toolbar,dark);
        for (int i=0;i<count;++i) {
            int left=toolbar.left+4+i*cell;
            RECT button{left+1,toolbar.top+4,left+cell-1,toolbar.bottom-4};
            auto cmd=buttons[i].command;
            COLORREF bg=cmd==tool ? RGB(22,121,236) : i==hover ? RGB(57,57,63) : dark;
            COLORREF fg=cmd==Command::Undo && marks.empty() ? RGB(86,86,92) : RGB(246,246,248);
            bool symbol=buttons[i].glyph[0]>=0xE000 && buttons[i].glyph[0]<=0xF8FF;
            SelectObject(dc,symbol && icons ? icons : font);
            panel(dc,button,bg,buttons[i].glyph,fg);
        }
        if (hover>=0) {
            SelectObject(dc,font);
            int center=toolbar.left+4+hover*cell+cell/2;
            int left=std::clamp<int>(center-px(56),toolbar.left,toolbar.right-px(112));
            int top=toolbar.top>px(36) ? toolbar.top-px(34) : toolbar.bottom+px(6);
            panel(dc,{left,top,left+px(112),top+h},dark,buttons[hover].title);
        }
    }

    void command(HWND window, Command cmd) {
        if (cmd == Command::Cancel) { phase = Phase::Done; return; }
        if (phase != Phase::Ready || IsRectEmpty(&selection)) return;
        switch (cmd) {
        case Command::Copy: action = 1; break;
        case Command::Save: action = 2; break;
        case Command::Pin: action = 3; break;
        case Command::Text: action = 4; break;
        case Command::Translate: action = 5; break;
        case Command::Undo: if (!marks.empty()) marks.pop_back(); break;
        default: tool = cmd; break;
        }
        if (action) phase = Phase::Done;
        else InvalidateRect(window,nullptr,FALSE);
    }

    void drag(POINT p) {
        p.x = std::clamp(p.x,0L,bounds.right-1);
        p.y = std::clamp(p.y,0L,bounds.bottom-1);
        if (phase==Phase::Selecting && handleIndex>=0) {
            // Use the mouse delta so grabbing a handle off-center doesn't shift the edge.
            LONG dx=p.x-origin.x, dy=p.y-origin.y;
            selection=original;
            if (handleIndex==0 || handleIndex>=6) selection.left=std::clamp(original.left+dx,0L,original.right-1);
            if (handleIndex>=2 && handleIndex<=4) selection.right=std::clamp(original.right+dx,original.left+1,bounds.right);
            if (handleIndex<=2) selection.top=std::clamp(original.top+dy,0L,original.bottom-1);
            if (handleIndex>=4 && handleIndex<=6) selection.bottom=std::clamp(original.bottom+dy,original.top+1,bounds.bottom);
        } else if (phase == Phase::Selecting) selection = span(origin,p);
        else {
            auto& points = marks.back().points;
            if (tool == Command::Brush) points.push_back(p);
            else points.back() = p;
        }
    }

    LRESULT handle(HWND window, UINT msg, WPARAM key, LPARAM data) {
        POINT p{GET_X_LPARAM(data),GET_Y_LPARAM(data)};
        switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window,&paint);
            preview(dc,paint.rcPaint);
            EndPaint(window,&paint);
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(key) == WA_INACTIVE && phase != Phase::Done) PostMessageW(window,WM_CLOSE,0,0);
            break;
        case WM_WTSSESSION_CHANGE:
            if (key == WTS_SESSION_LOCK || key == WTS_REMOTE_DISCONNECT || key == WTS_CONSOLE_DISCONNECT)
                PostMessageW(window,WM_CLOSE,0,0);
            return 0;
        case WM_CLOSE: case WM_RBUTTONDOWN:
            command(window,Command::Cancel);
            return 0;
        case WM_KEYDOWN:
            if (key == VK_RETURN) command(window,Command::Copy);
            else for (auto button : buttons) {
                if (button.key == static_cast<int>(key) && (key == VK_ESCAPE || button.ctrl == (GetKeyState(VK_CONTROL)<0)))
                    command(window,button.command);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if(!input) thickness=std::clamp(thickness+(GET_WHEEL_DELTA_WPARAM(key)>0?1:-1),1,12);
            return 0;
        case WM_LBUTTONDOWN:
            if (phase != Phase::Ready) return 0;
            endLabel(window,true);
            if (PtInRect(&toolbar,p)) {
                int i = hit(p);
                if (i >= 0) command(window,buttons[i].command);
                return 0;
            }
            metrics(window);
            handleIndex=handleAt(p);
            if (handleIndex>=0) {
                original=selection;
                origin=p;
                phase=Phase::Selecting;
            } else if (tool == Command::Select || IsRectEmpty(&selection)) {
                marks.clear();
                origin = p;
                selection = span(p,p);
                phase = Phase::Selecting;
            } else if (!PtInRect(&selection,p)) {
                return 0;
            } else if(tool==Command::Label) {
                origin=p;
                input=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",nullptr,WS_CHILD|WS_VISIBLE|ES_AUTOHSCROLL,p.x,p.y,
                    std::min<LONG>(360,bounds.right-p.x),32,window,nullptr,GetModuleHandleW(nullptr),nullptr);
                if(input) { SendMessageW(input,EM_SETLIMITTEXT,512,0); SetFocus(input); }
                return 0;
            } else {
                marks.push_back({tool,{p,p},{},thickness});
                phase = Phase::Drawing;
            }
            SetCapture(window);
            InvalidateRect(window,nullptr,FALSE);
            return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONUP:
            if (phase == Phase::Ready) {
                int i = hit(p);
                int edge=handleAt(p);
                const LPCWSTR cursors[]={IDC_SIZENWSE,IDC_SIZENS,IDC_SIZENESW,IDC_SIZEWE};
                SetCursor(LoadCursorW(nullptr,i>=0 ? IDC_HAND : edge>=0 ? cursors[edge%4] : IDC_CROSS));
                if (i!=hover) {
                    hover=i;
                    RECT dirty=toolbar;
                    InflateRect(&dirty,0,px(36));
                    InvalidateRect(window,&dirty,FALSE);
                }
            } else if (phase == Phase::Selecting || phase == Phase::Drawing) {
                RECT dirty = selection;
                if (phase == Phase::Drawing) {
                    const auto& points = marks.back().points;
                    dirty = span(points.back(),p);
                    if (tool != Command::Brush) {
                        RECT previous = span(points.front(),points.back());
                        UnionRect(&dirty,&dirty,&previous);
                    }
                    InflateRect(&dirty,22,22);
                }
                drag(p);
                if (phase == Phase::Selecting) {
                    UnionRect(&dirty,&dirty,&selection);
                    InflateRect(&dirty,px(320),px(44));
                }
                if (msg == WM_LBUTTONUP) {
                    if (phase == Phase::Selecting) {
                        if (onSelect) action = onSelect;
                        else position(window,p);
                    }
                    // Restore controls outside the last stroke's dirty rectangle.
                    RECT chrome=selection;
                    InflateRect(&chrome,px(8),px(8));
                    InvalidateRect(window,&chrome,FALSE);
                    chrome={selection.left-px(320),selection.top-px(100),selection.left+px(320),selection.top+px(44)};
                    InvalidateRect(window,&chrome,FALSE);
                    phase = action ? Phase::Done : Phase::Ready;
                    hover = -1;
                    ReleaseCapture();
                    InvalidateRect(window,&toolbar,FALSE);
                }
                InvalidateRect(window,&dirty,FALSE);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (phase == Phase::Selecting || phase == Phase::Drawing) PostMessageW(window,WM_CLOSE,0,0);
            return 0;
        case WM_DESTROY: phase = Phase::Done; return 0;
        }
        return DefWindowProcW(window,msg,key,data);
    }
};

LRESULT CALLBACK procedure(HWND window,UINT msg,WPARAM key,LPARAM data) {
    if (msg == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(data);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    return editor ? editor->handle(window,msg,key,data) : DefWindowProcW(window,msg,key,data);
}

bool failure() {
    MessageBoxW(nullptr,L"截图处理失败，请重试。",L"BloodSnap",MB_OK|MB_ICONERROR|MB_TOPMOST);
    return false;
}
} // namespace

bool editCapture(HINSTANCE instance, HBITMAP desktop, RECT virtualBounds, bool fullScreen, int onSelect, RECT& region) {
    int w = virtualBounds.right-virtualBounds.left, h = virtualBounds.bottom-virtualBounds.top;
    if (!desktop || w <= 0 || h <= 0) return failure();
    Surface source(nullptr,w,h,desktop);
    if (!source.previous) return failure();
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = procedure;
    cls.hCursor = LoadCursorW(nullptr,IDC_CROSS);
    cls.lpszClassName = L"BloodSnap.CaptureEditor";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return failure();
    Editor editor(source.dc,{0,0,w,h});
    editor.onSelect = onSelect;
    HWND window = CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,cls.lpszClassName,L"BloodSnap 截图",WS_POPUP,
                                  virtualBounds.left,virtualBounds.top,w,h,nullptr,nullptr,instance,&editor);
    if (!window) return failure();
    if (fullScreen) {
        editor.selection = editor.bounds;
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(window,&cursor);
        editor.position(window,cursor);
    }
    HMODULE wts = LoadLibraryExW(L"wtsapi32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (wts) {
        auto subscribe = reinterpret_cast<decltype(&WTSRegisterSessionNotification)>(
            reinterpret_cast<void*>(GetProcAddress(wts,"WTSRegisterSessionNotification")));
        if (subscribe) subscribe(window,NOTIFY_FOR_THIS_SESSION);
    }
    ShowWindow(window,SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(window);
    MSG message{};
    bool failed = false;
    while (editor.phase != Phase::Done) {
        int status = GetMessageW(&message,nullptr,0,0);
        if (status <= 0) {
            if (!status) PostQuitMessage(static_cast<int>(message.wParam));
            else failed = true;
            break;
        }
        if(editor.input && message.hwnd==editor.input && message.message==WM_KEYDOWN &&
           (message.wParam==VK_RETURN || message.wParam==VK_ESCAPE)) {
            editor.endLabel(window,message.wParam==VK_RETURN); continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (GetCapture() == window) ReleaseCapture();
    ShowWindow(window,SW_HIDE);
    if (wts) {
        auto unsubscribe = reinterpret_cast<decltype(&WTSUnRegisterSessionNotification)>(
            reinterpret_cast<void*>(GetProcAddress(wts,"WTSUnRegisterSessionNotification")));
        if (unsubscribe) unsubscribe(window);
        FreeLibrary(wts);
    }
    bool ok = false;
    if (editor.action == -1) {
        region = editor.selection;
        OffsetRect(&region,virtualBounds.left,virtualBounds.top);
        ok = true;
    } else if (editor.action) {
        RECT r = editor.selection;
        int width = r.right-r.left, height = r.bottom-r.top;
        Surface crop(source.dc,width,height);
        if (crop.previous && BitBlt(crop.dc,0,0,width,height,source.dc,r.left,r.top,SRCCOPY) &&
            SetViewportOrgEx(crop.dc,-r.left,-r.top,nullptr) && editor.render(crop.dc)) {
            crop.detach();
            ok = deliver(window,crop.bitmap,editor.action);
        }
    }
    DestroyWindow(window);
    if ((!ok && editor.action) || failed) return failure();
    return ok;
}
