#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <algorithm>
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
    int key;
    bool ctrl;
};
constexpr Button buttons[] = {
    {Command::Select,L"框选 V",'V',false}, {Command::Box,L"矩形 R",'R',false},
    {Command::Oval,L"椭圆 E",'E',false}, {Command::Line,L"直线 L",'L',false},
    {Command::Arrow,L"箭头 A",'A',false}, {Command::Brush,L"画笔 B",'B',false},
    {Command::Label,L"文字 T",'T',false}, {Command::Cover,L"遮挡 K",'K',false},
    {Command::Mosaic,L"马赛克 M",'M',false}, {Command::Undo,L"撤销",'Z',true},
    {Command::Text,L"识字 O",'O',false}, {Command::Translate,L"翻译 Y",'Y',false},
    {Command::Pin,L"贴图 P",'P',false},
    {Command::Save,L"保存",'S',true}, {Command::Copy,L"复制",'C',true},
    {Command::Cancel,L"取消",VK_ESCAPE,false}
};
constexpr int count = sizeof buttons / sizeof *buttons;
constexpr COLORREF accent = RGB(40,204,183);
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
    int cell = 68;
    int height = 38;
    HFONT font = nullptr;
    Editor(HDC dc, RECT area) : source(dc), bounds(area) {}
    ~Editor() { if (font) DeleteObject(font); }

    void position(HWND window, POINT p) {
        ClientToScreen(window,&p);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        if (!GetMonitorInfoW(MonitorFromPoint(p,MONITOR_DEFAULTTONEAREST),&info)) return;
        RECT m = info.rcMonitor;
        MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&m),2);
        HDC dc = GetDC(window);
        int dpi = GetDeviceCaps(dc,LOGPIXELSX);
        ReleaseDC(window,dc);
        cell = std::min<int>(MulDiv(70,dpi,96),(m.right-m.left-24)/count);
        height = cell*4/7;
        if (font) DeleteObject(font);
        font = CreateFontW(-cell/5,0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        int w = count*cell+8, h = height+8;
        int x = std::clamp<int>(selection.right-w,m.left+8,m.right-w-8);
        int y = selection.bottom+10;
        if (y+h+8 > m.bottom) y = selection.top-h-10;
        if (y < m.top+8) y = std::min(selection.bottom,m.bottom)-h-12;
        y = std::clamp<int>(y,m.top+8,m.bottom-h-8);
        toolbar = {x,y,x+w,y+h};
    }

    int hit(POINT p) const {
        RECT inside = toolbar;
        InflateRect(&inside,-4,-4);
        return PtInRect(&inside,p) ? (p.x-inside.left)/cell : -1;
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
                       shade.dc,0,0,1,1,{AC_SRC_OVER,0,108,0});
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
        InflateRect(&frame,1,1);
        FrameRect(dc,&frame,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        const auto dark = RGB(29,34,43);
        if (phase == Phase::Selecting) {
            wchar_t size[48];
            swprintf(size,48,L"%ld × %ld",selection.right-selection.left,selection.bottom-selection.top);
            int y = selection.top > 34 ? selection.top-32 : selection.top+4;
            int x = std::min<int>(selection.left,bounds.right-120);
            panel(dc,{x,y,x+120,y+28},dark,size);
        } else if (phase == Phase::Ready) {
            panel(dc,toolbar,dark);
            for (int i=0; i<count; ++i) {
                int left = toolbar.left+4+i*cell;
                RECT button{left+1,toolbar.top+4,left+cell-1,toolbar.bottom-4};
                auto cmd = buttons[i].command;
                COLORREF bg = cmd == tool ? RGB(21,99,95) : i == hover ? RGB(66,75,90) : dark;
                COLORREF fg = cmd == Command::Undo && marks.empty() ? RGB(130,139,151) : RGB(245,248,251);
                if (cmd == Command::Copy) { bg = i == hover ? RGB(84,227,201) : accent; fg = dark; }
                panel(dc,button,bg,buttons[i].title,fg);
            }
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
        if (phase == Phase::Selecting) selection = span(origin,p);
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
            if (tool == Command::Select || IsRectEmpty(&selection)) {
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
                SetCursor(LoadCursorW(nullptr,i >= 0 ? IDC_HAND : IDC_CROSS));
                if (i != hover) { hover = i; InvalidateRect(window,&toolbar,FALSE); }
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
                    InflateRect(&dirty,124,36);
                }
                if (msg == WM_LBUTTONUP) {
                    if (phase == Phase::Selecting) {
                        if (onSelect) action = onSelect;
                        else position(window,p);
                    }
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
