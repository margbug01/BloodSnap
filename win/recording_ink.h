#pragma once
#include "record_bar.h"
#include <windowsx.h>
#include <vector>

namespace recordBar {
// The outline and controls are excluded. Only this transparent window is
// intentionally included by CAPTUREBLT, so the preview and encoded marks match.
struct Ink {
    struct Stroke {
        Item tool = Pointer;
        Gdiplus::PointF a{}, b{};
        std::vector<Gdiplus::PointF> path;
        std::wstring label;
        unsigned number = 0;
        ULONGLONG fadeAt = 0;

        void paint(Gdiplus::Graphics& g, Gdiplus::RectF bounds, ULONGLONG now) const {
            using namespace Gdiplus;
            BYTE alpha = !fadeAt || fadeAt > now+500 ? 255 : fadeAt <= now ? 0 : BYTE((fadeAt-now)*255/500);
            Color red(alpha,255,59,48);
            Gdiplus::Pen pen(tool == Marker ? Color(BYTE(alpha*.45),255,204,0) : red, tool == Marker ? 18.f : 4.f);
            pen.SetLineJoin(LineJoinRound);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            RectF rect(std::min(a.X,b.X),std::min(a.Y,b.Y),std::abs(a.X-b.X),std::abs(a.Y-b.Y));
            switch (tool) {
            case Pen: case Marker:
                if (path.size() > 1) g.DrawLines(&pen,path.data(),int(path.size()));
                else {
                    float d = pen.GetWidth();
                    Color c; pen.GetColor(&c);
                    SolidBrush dot(c);
                    g.FillEllipse(&dot,a.X-d/2,a.Y-d/2,d,d);
                }
                break;
            case Box: g.DrawRectangle(&pen,rect); break;
            case Ellipse: g.DrawEllipse(&pen,rect); break;
            case Arrow: {
                float angle = std::atan2(a.Y-b.Y,a.X-b.X);
                g.DrawLine(&pen,a,b);
                for (float d : {-.5f,.5f}) g.DrawLine(&pen,b,PointF(b.X+15*std::cos(angle+d),b.Y+15*std::sin(angle+d)));
                break;
            }
            case Step: {
                float size = std::max(30.f,10.f+10*label.size());
                RectF badge(b.X-size/2,b.Y-size/2,size,size);
                SolidBrush fill(red);
                g.FillEllipse(&fill,badge);
                ui::drawTextGdip(g,badge,label.c_str(),96,16,true,Color(alpha,255,255,255),
                    StringAlignmentCenter,StringAlignmentCenter,ui::latinFontFamily(),false);
                break;
            }
            case Text:
                ui::drawTextGdip(g,RectF(b.X,b.Y-20,bounds.Width,40),label.c_str(),96,22,true,red);
                break;
            case Spotlight: {
                GraphicsPath mask(FillModeAlternate);
                mask.AddRectangle(bounds);
                mask.AddEllipse(rect);
                SolidBrush shadow(Color(BYTE(alpha*.55),0,0,0));
                g.FillPath(&shadow,&mask);
                break;
            }
            default: break;
            }
        }
    };

    Bar& bar;
    HWND window = nullptr, control = nullptr, edit = nullptr;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    BYTE* data = nullptr;
    SIZE size{};
    float scale = 1;
    Stroke draft;
    std::vector<Stroke> marks;
    bool failed = false;

    explicit Ink(Bar& parent) : bar(parent) {}
    ~Ink() {
        if (window) DestroyWindow(window);
        if (old) SelectObject(dc,old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    void refresh() {
        if (!window) return;
        if (bar.hasMarks != !marks.empty()) {
            bar.hasMarks = !marks.empty();
            InvalidateRect(control,nullptr,FALSE);
        }
        bool off = bar.tool == Pointer || bar.confirming;
        if (off && marks.empty()) { ShowWindow(window,SW_HIDE); return; }
        LONG_PTR style = GetWindowLongPtrW(window,GWL_EXSTYLE);
        if (bool(style & WS_EX_TRANSPARENT) != off)
            SetWindowLongPtrW(window,GWL_EXSTYLE,off ? style|WS_EX_TRANSPARENT : style&~WS_EX_TRANSPARENT);
        {
            using namespace Gdiplus;
            Bitmap pixels(size.cx,size.cy,size.cx*4,PixelFormat32bppPARGB,data);
            Graphics g(&pixels);
            ui::initGraphics(g,true);
            // Alpha zero normally passes clicks through layered windows. While
            // drawing, a one-step alpha keeps even blank pixels interactive.
            g.Clear(Color(off ? 0 : 1,0,0,0));
            g.ScaleTransform(scale,scale);
            RectF bounds(0,0,size.cx/scale,size.cy/scale);
            ULONGLONG now = GetTickCount64();
            for (const auto& s : marks) s.paint(g,bounds,now);
            draft.paint(g,bounds,now);
        }
        POINT zero{};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(window,nullptr,nullptr,&size,dc,&zero,0,&blend,ULW_ALPHA)) {
            failed = true;
            ShowWindow(window,SW_HIDE);
            return;
        }
        if (!IsWindowVisible(window)) {
            ShowWindow(window,SW_SHOWNOACTIVATE);
            SetWindowPos(control,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        }
    }
    void remove(bool all) {
        if (all) marks.clear();
        else if (!marks.empty()) marks.pop_back();
        refresh();
    }
    void animate() {
        auto now = GetTickCount64();
        bool pending = false, redraw = false;
        marks.erase(std::remove_if(marks.begin(),marks.end(),[&](const Stroke& s) {
            if (!s.fadeAt) return false;
            if (s.fadeAt <= now+500) redraw = true;
            if (s.fadeAt > now) pending = true;
            return s.fadeAt <= now;
        }),marks.end());
        if (!pending) KillTimer(window,1);
        if (redraw) refresh();
    }
    void mouse(UINT message, LPARAM lp) {
        Gdiplus::PointF p(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale);
        if (message == WM_LBUTTONDOWN) {
            if (bar.tool == Pointer || bar.confirming) return;
            draft = {};
            if (bar.tool == Text) {
                wchar_t value[512]{};
                if (!GetWindowTextW(edit,value,512)) { SetFocus(edit); return; }
                draft.label = value;
            } else if (bar.tool == Step) {
                draft.number = 1;
                for (auto& m : marks) if (m.tool == Step) draft.number = m.number+1;
                draft.label = std::to_wstring(draft.number);
            }
            draft.tool = bar.tool;
            draft.a = draft.b = p;
            if (bar.tool == Pen || bar.tool == Marker) draft.path.push_back(p);
            SetCapture(window);
        } else {
            if (draft.tool == Pointer || GetCapture() != window) return;
            if (!draft.path.empty() && !draft.b.Equals(p)) draft.path.push_back(p);
            draft.b = p;
            if (message == WM_LBUTTONUP) {
                if (bar.fade && SetTimer(window,1,33,nullptr)) draft.fadeAt = GetTickCount64()+2600;
                marks.push_back(std::move(draft));
                draft = {};
                ReleaseCapture();
            }
        }
        refresh();
    }
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        auto* ink = reinterpret_cast<Ink*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if (ink) try {
            switch (msg) {
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE: ink->mouse(msg,lp); return 0;
            case WM_CAPTURECHANGED:
                if (ink->draft.tool != Pointer) { ink->draft = {}; ink->refresh(); }
                return 0;
            case WM_TIMER: ink->animate(); return 0;
            case WM_CLOSE: return 0;
            }
        } catch (...) { ink->failed = true; }
        return DefWindowProcW(w,msg,wp,lp);
    }
    bool create(HWND panel, RECT r, UINT dpi) {
        control = panel;
        scale = dpi/96.f;
        size = {r.right-r.left,r.bottom-r.top};
        if (1LL*size.cx*size.cy > 16000000) return false;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER),size.cx,-size.cy,1,32,BI_RGB,0,0,0,0,0};
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&data),nullptr,0);
        if (!dc || !bitmap || !(old = SelectObject(dc,bitmap))) return false;
        WNDCLASSW cls{};
        cls.lpfnWndProc = proc;
        cls.lpszClassName = L"BloodSnap.RecordingInk";
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr,IDC_CROSS);
        RegisterClassW(&cls);
        window = CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOPMOST|WS_EX_TOOLWINDOW,
            cls.lpszClassName,L"",WS_POPUP,r.left,r.top,size.cx,size.cy,GetWindow(panel,GW_OWNER),nullptr,cls.hInstance,nullptr);
        if (window) SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        return window != nullptr;
    }
};
} // namespace recordBar
