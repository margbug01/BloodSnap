#include "audio.h"
#include "recording_ink.h"
#include "longshot_panel.h"
#include "editor_actions.h"
#include "editor_menu.h"
#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <wtsapi32.h>
#include <propsys.h>

extern bool microphoneEnabled, systemAudioEnabled;

namespace {
using namespace bloodsnap::win;
namespace ui = bloodsnap::ui;
using Panel = LongshotPanel;

bool exclude(HWND window) {
    constexpr DWORD affinity = 0x11; // WDA_EXCLUDEFROMCAPTURE, Windows 10 2004+
    DWORD actual = 0;
    return SetWindowDisplayAffinity(window, affinity) && GetWindowDisplayAffinity(window, &actual) && actual == affinity;
}

// The click-through outline stays outside the region even without display affinity.
HWND showFrame(HWND owner, RECT bounds, int edge) {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"BloodSnap.RecordingFrame";
    cls.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(w, &ps);
            SetDCBrushColor(dc, RGB(51, 135, 255));
            FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            EndPaint(w, &ps);
            return 0;
        }
        return DefWindowProcW(w, msg, wp, lp);
    };
    RegisterClassW(&cls);
    InflateRect(&bounds, edge, edge);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    HWND frame = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                                 cls.lpszClassName, L"", WS_POPUP, bounds.left, bounds.top, width, height,
                                 owner, nullptr, cls.hInstance, nullptr);
    if (!frame) return nullptr;
    HRGN outer = CreateRectRgn(0, 0, width, height);
    HRGN inner = CreateRectRgn(edge, edge, width - edge, height - edge);
    bool ok = outer && inner && CombineRgn(outer, outer, inner, RGN_DIFF) != ERROR && SetWindowRgn(frame, outer, FALSE);
    if (inner) DeleteObject(inner);
    if (!ok && outer) DeleteObject(outer);
    if (!ok || !SetLayeredWindowAttributes(frame, 0, 255, LWA_ALPHA)) {
        DestroyWindow(frame);
        return nullptr;
    }
    exclude(frame);
    ShowWindow(frame, SW_SHOWNOACTIVATE);
    return frame;
}

struct Live : recordBar::Bar {
    HWND window = nullptr, frame = nullptr, target = nullptr, tooltip = nullptr;
    RECT bounds{}, screen{};
    UINT dpi = 96, captureDpi = 96;
    bool scroll = false, done = false, save = false, reselect = false;
    bool requested = false, busy = false, excluded = false, moved = false, placing = false;
    recordBar::Item pressed = recordBar::None;
    POINT drag{};
    Panel panel;
    recordBar::Ink ink{*this};
    ui::FontGuard editFont;
    RecordingSession recording;
    AudioInput microphone, loopback;
    ULONGLONG epoch = 0, pauseTime = 0;
    LONGLONG written = 0;
    wchar_t path[MAX_PATH]{}; // Chosen in the dialog. Empty saves to the default folder.
    std::wstring error, output, micId;

    int px(int value) const { return ui::px(value, dpi); }
    bool safe() const {
        RECT bar{}, overlap{};
        return excluded || (GetWindowRect(window, &bar) && !IntersectRect(&overlap, &bar, &bounds));
    }
    void redraw() const { InvalidateRect(window, nullptr, FALSE); }

    void place(const RECT* suggested = nullptr) {
        if (placing) return;
        placing = true;
        RECT pos{};
        GetWindowRect(window, &pos);
        if (suggested) pos = *suggested;
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(MonitorFromRect(moved || suggested ? &pos : &bounds, MONITOR_DEFAULTTONEAREST), &info);
        RECT work = info.rcWork;
        InflateRect(&work, -px(5), -px(5));
        int w, h, x = pos.left, y = pos.top;
        if (scroll) {
            panel.height = std::clamp<int>((work.bottom-work.top)*96/dpi - 42, 240, bsui::longshotHeight);
            RECT outer{0,0,px(bsui::longshotWidth),px(panel.height)};
            AdjustWindowRectExForDpi(&outer, GetWindowLongW(window,GWL_STYLE), FALSE, GetWindowLongW(window,GWL_EXSTYLE), dpi);
            w = outer.right - outer.left;
            h = outer.bottom - outer.top;
            if (!moved) {
                x = bounds.left+bounds.right > work.left+work.right ? work.left+px(19) : work.right-w-px(19);
                y = (work.top+work.bottom-h)/2;
            }
            if (!panel.refresh(dpi)) { error = L"无法生成长截图预览。"; done = true; }
        } else {
            layout(int((work.right-work.left)*96/dpi));
            w = px(width);
            h = px(height);
            if (!moved) {
                x = bounds.right - w;
                y = bounds.bottom + px(8);
                if (y+h > work.bottom) y = bounds.top - px(8) - h;
                if (y < work.top) y = work.bottom - h - px(8);
            }
        }
        x = std::clamp<int>(x, work.left, std::max(work.left,work.right-w));
        y = std::clamp<int>(y, work.top, std::max(work.top,work.bottom-h));
        SetWindowPos(window,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        if (!scroll) {
            HRGN shape = CreateRoundRectRgn(0,0,w+1,h+1,px(2*BSUI_RADIUS),px(2*BSUI_RADIUS));
            if (shape && !SetWindowRgn(window,shape,TRUE)) DeleteObject(shape);
            if (input.w && ink.edit) {
                RECT r = ui::slotRect(input,dpi);
                editFont = ui::FontGuard(dpi,14);
                SendMessageW(ink.edit,WM_SETFONT,reinterpret_cast<WPARAM>(editFont.handle),TRUE);
                SetWindowPos(ink.edit,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_SHOWWINDOW);
            } else if (ink.edit) ShowWindow(ink.edit,SW_HIDE);
        }
        placing = false;
        redraw();
    }

    void moveSelection() {
        POINT p{};
        GetCursorPos(&p);
        int dx = std::clamp<LONG>(p.x-drag.x,screen.left-bounds.left,screen.right-bounds.right);
        int dy = std::clamp<LONG>(p.y-drag.y,screen.top-bounds.top,screen.bottom-bounds.bottom);
        drag = p;
        if (!dx && !dy) return;
        OffsetRect(&bounds,dx,dy);
        int edge = ui::px(3,captureDpi);
        constexpr UINT flags = SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE;
        SetWindowPos(frame,nullptr,bounds.left-edge,bounds.top-edge,0,0,flags);
        if (ink.window) SetWindowPos(ink.window,nullptr,bounds.left,bounds.top,0,0,flags);
        if (!moved) place();
    }

    void setHover(recordBar::Item next) {
        if (next == hover) return;
        hover = next;
        if (tooltip) {
            TOOLINFOW t{};
            t.cbSize = sizeof t;
            t.hwnd = window;
            t.uId = 1;
            t.uFlags = TTF_SUBCLASS;
            SendMessageW(tooltip,TTM_DELTOOLW,0,reinterpret_cast<LPARAM>(&t));
            if (next != recordBar::None) {
                t.rect = ui::slotRect(slots[next],dpi);
                t.lpszText = const_cast<wchar_t*>(tip(next));
                SendMessageW(tooltip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&t));
            }
        }
        redraw();
    }

    void chooseMic() {
        using Microsoft::WRL::ComPtr;
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDeviceCollection> inputs;
        UINT count = 0;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) ||
            FAILED(devices->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&inputs)) || FAILED(inputs->GetCount(&count))) return;
        std::vector<std::wstring> ids{L""}, names{L"系统默认麦克风"};
        constexpr PROPERTYKEY friendlyName{{0xa45c254e,0xdf1c,0x4efd,{0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0}},14};
        for (UINT i=0; i<count; ++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> props;
            LPWSTR id = nullptr;
            PROPVARIANT name{};
            if (SUCCEEDED(inputs->Item(i,&device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ,&props)) &&
                SUCCEEDED(props->GetValue(friendlyName,&name)) && name.vt == VT_LPWSTR && SUCCEEDED(device->GetId(&id))) {
                ids.emplace_back(id);
                names.emplace_back(name.pwszVal);
            }
            PropVariantClear(&name);
            CoTaskMemFree(id);
        }
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (size_t i=0; i<ids.size(); ++i)
            AppendMenuW(menu,MF_STRING | (micId == ids[i] ? MF_CHECKED : 0),i+1,names[i].c_str());
        if (UINT i = menuChoice(window,menu,recordBar::Device)) micId = ids.at(i-1);
    }

    bool startInputs() {
        if ((!mic || microphone.start(false,micId.empty() ? nullptr : micId.c_str())) && (!desktop || loopback.start(true))) return true;
        microphone.stop();
        loopback.stop();
        MessageBoxW(window,L"无法打开录音设备，请检查麦克风权限和音频设备。",L"BloodSnap",MB_ICONWARNING);
        return false;
    }
    bool audio(bool final = false) {
        if (!epoch || !(mic || desktop) || paused) return true;
        LONGLONG end = (audioClock()-epoch)*48/10000;
        if (!final) end -= 2400;
        while (written < end) {
            UINT count = UINT(std::min(4800LL,end-written));
            short pcm[9600]{};
            int divisor = mic && desktop && !micMuted && !desktopMuted ? 2 : 1;
            if (!microphone.mix(pcm,written,count,epoch,divisor,micMuted) ||
                !loopback.mix(pcm,written,count,epoch,divisor,desktopMuted) || !recording.push_audio(pcm,count)) return false;
            written += count;
        }
        return true;
    }
    void pause() {
        if (paused) {
            if (!startInputs()) return;
            epoch += audioClock()-pauseTime;
            paused = false;
        } else {
            pauseTime = audioClock();
            if (!audio(true)) { error = L"录音设备中断，录制已停止。"; done = save = true; return; }
            paused = true;
            microphone.stop();
            loopback.stop();
        }
        SetWindowTextW(window,paused ? L"BloodSnap · 已暂停" : L"BloodSnap · 录制中");
    }
    void begin() {
        if (!safe()) {
            MessageBoxW(window,L"无法从录屏中排除控制栏，请将控制栏拖到选区外再开始。",L"BloodSnap",MB_ICONWARNING);
            return;
        }
        const auto folder = editorMenu::defaultFolder();
        wchar_t temp[MAX_PATH]{};
        path[0] = 0;
        if (GetKeyState(VK_SHIFT) < 0 || folder.empty() || !GetTempFileNameW(folder.c_str(),L"bss",0,temp)) {
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof dialog;
            dialog.hwndOwner = window;
            dialog.lpstrFile = path;
            dialog.nMaxFile = MAX_PATH;
            dialog.lpstrInitialDir = folder.c_str();
            dialog.lpstrFilter = gif ? L"GIF 动图\0*.gif\0" : L"MP4 视频\0*.mp4\0";
            dialog.lpstrDefExt = gif ? L"gif" : L"mp4";
            dialog.Flags = OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if (!GetSaveFileNameW(&dialog) || done) return;
            if (!GetTempFileNameW(std::wstring(path,dialog.nFileOffset).c_str(),L"bss",0,temp)) {
                error = L"无法创建录制临时文件。";
                return;
            }
        }
        std::wstring file = std::wstring(temp) + (gif ? L".gif" : L".mp4");
        if (!MoveFileW(temp,file.c_str())) {
            DeleteFileW(temp);
            error = L"无法准备录制文件。";
            return;
        }
        output.swap(file);
        if (!recording.start({bounds,fps,gif ? MediaFormat::GIF : MediaFormat::MP4,mic || desktop},output.c_str(),&error)) return;
        if (!startInputs()) { done = true; return; }
        if (done) return;
        running = true;
        place();
        SetWindowTextW(window,gif ? L"BloodSnap · 正在录制 GIF" : L"BloodSnap · 正在录制 MP4");
        DwmFlush();
        if (!SetTimer(window,1,(1000+fps/2)/fps,nullptr)) { error = L"无法启动录制定时器。"; return; }
        epoch = audioClock();
        tick();
    }

    void action(recordBar::Item item) {
        using namespace recordBar;
        if (busy || done || !enabled(item)) return;
        setHover(None);
        if (item >= Box && item <= Step && !ink.window && !ink.create(window,bounds,captureDpi)) {
            error = L"无法创建实时标注图层。";
            done = true;
            return;
        }
        if ((item >= Box && item <= Step) || item == Pointer) {
            tool = tool == item ? Pointer : item;
            place();
            ink.refresh();
            if (tool == Text) SetFocus(ink.edit);
        } else switch (item) {
        case Record:
            if (running) save = done = true;
            else requested = true;
            break;
        case Rate: case Device: case Pause:
            busy = true;
            if (item == Rate) selectRate(window);
            else if (item == Device) chooseMic();
            else pause();
            busy = false;
            break;
        case Speaker: case Mic: {
            // Drain the 50 ms mixing queue with the *old* mute state. In
            // particular, unmuting must not reveal any samples from before the click.
            if (running && !audio(true)) { error = L"录音设备中断，录制已停止。"; done = save = true; break; }
            bool& value = running ? (item == Mic ? micMuted : desktopMuted) : (item == Mic ? mic : desktop);
            value = !value;
            break;
        }
        case Fade: fade = !fade; break;
        case Undo: case Clear: ink.remove(item == Clear); break;
        case Reselect: reselect = done = true; break;
        case Cancel: case Back:
            if (running) { confirming = item == Cancel; place(); ink.refresh(); }
            else done = true;
            break;
        case Discard: done = true; break;
        default: return;
        }
        redraw();
    }

    ULONGLONG nextWheel = 0, settled = 0;
    int missedFrames = 0;
    void longAction(Panel::Item item) {
        if (done || busy || !panel.enabled(item)) return;
        panel.automatic = item == Panel::Auto;
        panel.still = missedFrames = 0;
        nextWheel = 0;
        switch (item) {
        case Panel::Vertical: case Panel::Horizontal:
            if (panel.horizontal != (item == Panel::Horizontal)) {
                panel.horizontal = item == Panel::Horizontal;
                panel.shot = LongshotSession(panel.horizontal);
                panel.preview.reset();
                panel.lastAdded = 0;
                tick();
            }
            break;
        case Panel::Undo:
            panel.shot.undo();
            panel.lastAdded = 0;
            if (!panel.refresh(dpi)) { error = L"无法生成长截图预览。"; done = true; }
            break;
        case Panel::Copy: {
            // Keep the stitched canvas and preview available if the clipboard is busy.
            busy = true;
            LiveBitmap result(panel.shot.image());
            if (result) done = deliver(window,result.get(),CaptureAction::Copy);
            else MessageBoxW(window,L"无法生成长截图，请重试。",L"BloodSnap",MB_ICONWARNING);
            busy = false;
            break;
        }
        case Panel::Save: save = done = true; break;
        case Panel::Stop: done = true; break;
        default: break;
        }
        redraw();
    }
    void stitch(HBITMAP frameBitmap) {
        int added = panel.shot.add_frame(frameBitmap);
        // A partially painted frame must not advance the wheel or end auto mode.
        if (added == -1 && missedFrames < 2) { ++missedFrames; return; }
        if (added != -1) missedFrames = 0;
        bool changed = panel.lastAdded != added || added > 0;
        panel.lastAdded = added;
        if (added > 0) {
            panel.still = 0;
            if (!panel.refresh(dpi)) { error = L"无法生成长截图预览。"; done = true; return; }
        }
        // Sample during smooth scrolling, but leave time for each wheel step to settle.
        ULONGLONG now = GetTickCount64();
        if (panel.automatic && (added < 0 || now >= nextWheel)) {
            if (!added) ++panel.still;
            nextWheel = now + 220;
            POINT p{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
            if (added < 0 || panel.still >= 4 || !target || WindowFromPoint(p) != target ||
                !PostMessageW(target,panel.horizontal ? WM_MOUSEHWHEEL : WM_MOUSEWHEEL,
                    MAKEWPARAM(0,panel.horizontal ? WHEEL_DELTA : -WHEEL_DELTA),MAKELPARAM(p.x,p.y))) {
                panel.automatic = false;
                changed = true;
            }
        }
        if (changed) redraw();
    }
    void tick() {
        if (paused || done) return;
        if (!safe()) {
            if (scroll) { panel.automatic = false; panel.obstructed = true; redraw(); }
            else { error = L"控制栏移入选区，录制已停止。"; done = save = true; }
            return;
        }
        if (panel.obstructed) { panel.obstructed = false; redraw(); }
        if (scroll && (panel.lastAdded == -2 || GetTickCount64() < settled)) return;
        LONGLONG time = scroll ? 0 : LONGLONG(audioClock()-epoch);
        LiveBitmap bitmap(capture_region(bounds));
        if (!bitmap) { error = L"屏幕采集失败。"; done = true; save = running; return; }
        if (scroll) { stitch(bitmap.get()); return; }
        if (!audio()) { error = L"录音设备中断，录制已停止。"; done = save = true; return; }
        if (!recording.push_frame(bitmap.get(),&error,time)) { done = true; return; }
        unsigned elapsed = unsigned(time/10000000);
        if (seconds != elapsed) { seconds = elapsed; redraw(); }
    }

    void key(UINT key) {
        bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (scroll) {
            if (key == VK_ESCAPE) longAction(Panel::Stop);
            else if (key == VK_RETURN || (ctrl && key == 'C')) longAction(Panel::Copy);
            else if (ctrl && key == 'S') longAction(Panel::Save);
            else if (ctrl && key == 'Z') longAction(Panel::Undo);
        } else if (confirming) {
            if (key == VK_ESCAPE || key == VK_RETURN || key == VK_SPACE) action(recordBar::Back);
        } else if (key == VK_ESCAPE) action(recordBar::Cancel);
        else if (key == VK_SPACE && running) action(recordBar::Pause);
        else if (key == VK_RETURN || key == VK_SPACE) action(recordBar::Record);
        else if (ctrl && key == 'Z') action(recordBar::Undo);
    }
    LRESULT dispatch(UINT msg, WPARAM wp, LPARAM lp) {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_NCHITTEST:
            if (scroll && DefWindowProcW(window,msg,wp,lp) != HTCLIENT) break;
            ScreenToClient(window,&p);
            if (scroll) return p.y < px(panel.slot(3).y) ? HTCAPTION : HTCLIENT;
            if (p.x < px(BSUI_GRIP) && (!running || excluded)) return HTCAPTION;
            return HTCLIENT;
        case WM_ENTERSIZEMOVE: moved = true; break;
        case WM_EXITSIZEMOVE: place(); break;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (hover != recordBar::None || panel.hover != Panel::None)) {
                SetCursor(LoadCursorW(nullptr,hover == recordBar::Move ? IDC_SIZEALL : IDC_HAND));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE: case WM_MOUSELEAVE: {
            if (pressed == recordBar::Move && GetCapture() == window) { moveSelection(); return 0; }
            if (msg == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,window,0};
                TrackMouseEvent(&track);
            }
            if (scroll) {
                auto next = msg == WM_MOUSELEAVE ? Panel::None : panel.hit(p,dpi);
                if (next != panel.hover) { panel.hover = next; redraw(); }
            } else setHover(msg == WM_MOUSELEAVE ? recordBar::None : hit(p,dpi));
            return 0;
        }
        case WM_LBUTTONDOWN:
            if (scroll) panel.pressed = panel.hit(p,dpi);
            else pressed = hit(p,dpi);
            if (pressed == recordBar::Move) GetCursorPos(&drag);
            if (pressed != recordBar::None || panel.pressed != Panel::None) { SetCapture(window); redraw(); }
            return 0;
        case WM_CAPTURECHANGED:
            pressed = recordBar::None;
            panel.pressed = Panel::None;
            redraw();
            break;
        case WM_LBUTTONUP:
            if (GetCapture() == window) {
                auto button = pressed;
                auto control = panel.pressed;
                ReleaseCapture();
                if (scroll && control == panel.hit(p,dpi)) longAction(control);
                else if (!scroll && button == hit(p,dpi)) action(button);
            }
            return 0;
        case WM_DPICHANGED:
            dpi = LOWORD(wp);
            place(reinterpret_cast<const RECT*>(lp));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(window,&ps);
            {
                ui::DoubleBuffer buffer(dc,px(scroll ? bsui::longshotWidth : width),px(scroll ? panel.height : height));
                if (scroll) panel.draw(buffer.dc(),dpi);
                else draw(buffer.dc(),dpi);
            }
            EndPaint(window,&ps);
            return 0;
        }
        case WM_INPUT:
            // PostMessage scrolls never generate raw mouse input. Physical
            // wheels and drags take over even while another app has focus.
            if (scroll && panel.automatic) {
                RAWINPUT inputData{};
                UINT n = sizeof inputData;
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,&inputData,&n,sizeof(RAWINPUTHEADER)) == sizeof inputData &&
                    inputData.header.dwType == RIM_TYPEMOUSE &&
                    ((inputData.data.mouse.usButtonFlags & (RI_MOUSE_WHEEL|RI_MOUSE_HWHEEL)) ||
                     ((inputData.data.mouse.lLastX || inputData.data.mouse.lLastY) && GetAsyncKeyState(VK_LBUTTON)<0)))
                    longAction(Panel::Manual);
            }
            break;
        case WM_TIMER:
            if (wp == 1 && (scroll || running) && !busy) tick();
            return 0;
        case WM_KEYDOWN:
            if (!(lp & (1L<<30))) key(UINT(wp));
            return 0;
        case WM_COMMAND:
            if (lp) break;
            if (LOWORD(wp) == 1) {
                if (scroll) longAction(Panel::Save);
                else action(confirming ? recordBar::Back : recordBar::Record);
            } else if (LOWORD(wp) == 2) key(VK_ESCAPE);
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wp != WTS_SESSION_LOCK && wp != WTS_REMOTE_DISCONNECT && wp != WTS_CONSOLE_DISCONNECT) break;
            [[fallthrough]];
        case WM_DISPLAYCHANGE:
            save = running;
            done = true;
            return 0;
        case WM_CLOSE: key(VK_ESCAPE); return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        auto* live = reinterpret_cast<Live*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if (!live) return DefWindowProcW(w,msg,wp,lp);
        try { return live->dispatch(msg,wp,lp); }
        catch (...) { live->error = L"采集资源不足。"; live->done = true; return 0; }
    }

    void run(HWND owner) {
        DwmFlush();
        target = WindowFromPoint({(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2});
        WNDCLASSW cls{};
        cls.lpfnWndProc = proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"BloodSnap.Live";
        cls.hCursor = LoadCursorW(nullptr,IDC_ARROW);
        RegisterClassW(&cls);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(MonitorFromRect(&bounds,MONITOR_DEFAULTTONEAREST),&info);
        screen = info.rcMonitor;
        if (bounds.left < screen.left || bounds.right > screen.right || bounds.top < screen.top || bounds.bottom > screen.bottom) {
            LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
            screen = {x,y,x+GetSystemMetrics(SM_CXVIRTUALSCREEN),y+GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        }
        DWORD style = WS_POPUP|WS_CLIPCHILDREN|(scroll ? WS_CAPTION|WS_SYSMENU : 0);
        window = CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,cls.lpszClassName,
            scroll ? L"BloodSnap · 长截图" : L"BloodSnap · 准备录制",style,info.rcWork.left,info.rcWork.top,100,48,
            owner,nullptr,cls.hInstance,nullptr);
        if (!window) { error = L"无法创建采集窗口。"; return; }
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        dpi = captureDpi = ui::windowDpi(window);
        place();
        RAWINPUTDEVICE mouse{1,2,RIDEV_INPUTSINK,window};
        bool watching = false;
        if (scroll) {
            ui::applyModernWindow(window);
            watching = RegisterRawInputDevices(&mouse,1,sizeof mouse);
            if (!SetTimer(window,1,80,nullptr)) { error = L"无法启动长截图。"; done = true; }
        } else {
            frame = showFrame(owner,bounds,px(3));
            ink.edit = CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,
                0,0,0,0,window,nullptr,cls.hInstance,nullptr);
            if (!frame || !ink.edit) { error = L"无法创建录制控件。"; done = true; }
            SendMessageW(ink.edit,EM_SETLIMITTEXT,511,0);
            SendMessageW(ink.edit,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"输入文字再点击画面"));
            tooltip = CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                0,0,0,0,window,nullptr,cls.hInstance,nullptr);
            if (tooltip && !exclude(tooltip)) { DestroyWindow(tooltip); tooltip = nullptr; }
        }
        WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
        excluded = exclude(window);
        ShowWindow(window,SW_SHOW);
        if (scroll) SetFocus(window);
        DwmFlush();
        // The confirmation box and the editor fade out over the page. Sample once they are gone.
        settled = GetTickCount64()+300;
        MSG m{};
        while (!done) {
            int status = GetMessageW(&m,nullptr,0,0);
            if (status <= 0) { if (!status) PostQuitMessage(int(m.wParam)); break; }
            if (ink.edit && m.hwnd == ink.edit && m.message == WM_KEYDOWN && (m.wParam == VK_RETURN || m.wParam == VK_ESCAPE)) {
                SetFocus(window);
                if (m.wParam == VK_ESCAPE) action(recordBar::Pointer);
                continue;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (requested && !done) {
                requested = false;
                busy = true;
                try { begin(); } catch (...) { error = L"采集资源不足。"; }
                busy = false;
                if (!error.empty()) done = true;
            }
            if (ink.failed) { error = L"无法更新实时标注。"; save = running; done = true; }
        }
        KillTimer(window,1);
        if (watching) {
            mouse.dwFlags = RIDEV_REMOVE;
            mouse.hwndTarget = nullptr;
            RegisterRawInputDevices(&mouse,1,sizeof mouse);
        }
        if (ink.window) { DestroyWindow(ink.window); ink.window = nullptr; }
        if (frame) DestroyWindow(frame);
        WTSUnRegisterSessionNotification(window);
        DestroyWindow(window);
    }
};
} // namespace

bool runCapture(HWND owner, RECT r, bool scroll, bool gif) {
    Live live;
    auto warn = [&](const wchar_t* s) { MessageBoxW(owner,s,L"BloodSnap",MB_ICONWARNING); };
    if (!scroll && !gif) {
        r.right -= (r.right-r.left)%2;
        r.bottom -= (r.bottom-r.top)%2;
    }
    if (r.right-r.left < 16 || r.bottom-r.top < 16) { warn(L"请框选至少 16 × 16 像素。"); return false; }
    live.bounds = r;
    live.scroll = scroll;
    live.gif = gif;
    live.fps = gif ? 15 : 30;
    live.mic = !scroll && !gif && microphoneEnabled;
    live.desktop = !scroll && !gif && systemAudioEnabled;
    live.run(owner);
    if (scroll && live.error.empty() && live.save) {
        LiveBitmap result(live.panel.shot.image());
        if (!result || !saveImage(owner,result.get())) live.error = L"长截图输出失败。";
    } else if (!live.output.empty()) {
        if (live.save && live.error.empty() && !live.audio(true)) live.error = L"录音中断，部分声音可能缺失。";
        live.microphone.stop();
        live.loopback.stop();
        bool ok = live.recording.stop(live.save ? &live.error : nullptr);
        if (ok && live.save) {
            std::wstring saved = live.path;
            if (saved.empty()) saved = publishCapture(live.output,gif ? L".gif" : L".mp4");
            else if (!MoveFileExW(live.output.c_str(),live.path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) saved.clear();
            if (saved.empty()) live.error = L"保存失败，录制保留于\n" + live.output;
            else announceSaved(saved);
        } else DeleteFileW(live.output.c_str());
    }
    if (!live.error.empty()) warn(live.error.c_str());
    return live.reselect;
}

namespace bloodsnap::win {
namespace {
recordBar::Bar previewBar(int stage) {
    recordBar::Bar bar;
    bar.gif = stage == 5;
    bar.fps = bar.gif ? 15 : 30;
    bar.confirming = stage == 2;
    bar.paused = stage == 4;
    bar.running = stage == 1 || bar.confirming || bar.paused;
    bar.mic = bar.running || (!bar.gif && microphoneEnabled);
    bar.desktop = bar.running || (!bar.gif && systemAudioEnabled);
    bar.micMuted = bar.paused;
    bar.seconds = bar.running ? 83 : 0;
    bar.hasMarks = bar.running;
    if (bar.running) bar.tool = recordBar::Pen;
    bar.layout();
    return bar;
}

// Exercise the same stitch, thumbnail and panel paint paths as a live capture,
// without sampling the user's desktop in the preview export command.
bool previewShot(HDC dc, int dpi, bool horizontal) {
    Panel panel;
    panel.horizontal = horizontal;
    panel.shot = LongshotSession(horizontal);
    panel.automatic = !horizontal;
    constexpr int side = 320;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER),side,-side,1,32,BI_RGB,0,0,0,0,0};
    void* bits = nullptr;
    LiveBitmap frame(CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0));
    if (!frame) return false;
    for (int offset : {0,139,278}) {
        for (int y=0; y<side; ++y) for (int x=0; x<side; ++x) {
            int u = horizontal ? x+offset : x, v = horizontal ? y : y+offset;
            int col = u%150, row = v%96, index = u/150 + v/96;
            DWORD color = 0xfff4f6fa;
            if (col >= 10 && col < 146 && row >= 8 && row < 92) {
                color = 0xffffffff;
                if (col >= 17 && col < 139 && row >= 14 && row < 64)
                    color = RGB(195-index*8,120+row,55+col);
                else if (col >= 17 && col < 112-index*4 && row >= 70 && row < 75) color = 0xff39495c;
                else if (col >= 17 && col < 132 && row >= 80 && row < 83) color = 0xffcdd6e1;
            }
            static_cast<DWORD*>(bits)[y*side+x] = color;
        }
        if (panel.shot.add_frame(frame.get()) <= 0) return false;
    }
    return panel.refresh(dpi) && panel.draw(dc,dpi);
}
} // namespace
int livePreviewWidth(int stage) {
    return stage < 0 || stage > 6 ? 0 : stage == 3 || stage == 6 ? bsui::longshotWidth : previewBar(stage).width;
}
int livePreviewHeight(int stage) {
    return stage < 0 || stage > 6 ? 0 : stage == 3 || stage == 6 ? bsui::longshotHeight : previewBar(stage).height;
}
bool renderLivePreview(HDC dc, int dpi, int stage) {
    if (!dc || dpi <= 0 || stage < 0 || stage > 6) return false;
    if (stage == 3 || stage == 6) return previewShot(dc,dpi,stage == 6);
    return previewBar(stage).draw(dc,dpi);
}
} // namespace bloodsnap::win
