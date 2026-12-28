#include "audio.h"
extern bool microphoneEnabled,systemAudioEnabled;
#include <commdlg.h>
#include <dwmapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <memory>

bool saveImage(HWND,HBITMAP);
bool restoreImage(HBITMAP,bool);
void rememberImage(HBITMAP);
namespace {
using namespace bloodsnap::win;
struct Release { void operator()(HBITMAP b) const { DeleteObject(b); } };
using Image=std::unique_ptr<HBITMAP__,Release>;
struct Live {
    RECT bounds{};
    bool scroll=false, horizontal=false, automatic=false, done=false, save=false, copy=false;
    LongshotSession shot;
    RecordingSession recording;
    std::wstring error;
    HWND target=nullptr;
    int still=0;
    ULONGLONG start=0,epoch=0;
    bool mic=false,desktop=false;
    AudioInput microphone,loopback;
    LONGLONG written=0;
    bool audio(bool final=false) {
        if(!epoch) return true;
        LONGLONG end=(audioClock()-epoch)*48/10000;
        if(!final) end-=2400;
        while(written<end) {
            UINT count=UINT(std::min(4800LL,end-written));
            short pcm[9600]{};
            int divisor=mic && desktop ? 2 : 1;
            if(!microphone.mix(pcm,written,count,epoch,divisor) || !loopback.mix(pcm,written,count,epoch,divisor) ||
               !recording.push_audio(pcm,count)) return false;
            written+=count;
        }
        return true;
    }
    void tick(HWND window) {
        Image frame(capture_region(bounds));
        if(!frame) { error=L"屏幕采集失败。"; done=true; return; }
        if(!scroll) {
            if(!audio()) { error=L"录音设备中断，录制已停止。"; done=true; save=true; return; }
            if(!recording.push_frame(frame.get(),&error)) { done=true; return; }
            auto seconds=(GetTickCount64()-start)/1000;
            SetWindowTextW(window,(L"BloodSnap · 录制中  "+std::to_wstring(seconds)+L" 秒"+(mic?L" · 麦克风":L"")+(desktop?L" · 系统":L"")).c_str());
            return;
        }
        int added=shot.add_frame(frame.get());
        still=added ? 0 : still+1;
        if(added<0 || still>=4) automatic=false;
        if(added==-2) KillTimer(window,1);
        std::wstring title=L"BloodSnap · "+std::to_wstring(shot.length())+L" px · ";
        title+=added==-2 ? L"已达限制，请保存" : added<0 ? L"重叠不足，请回滚" : automatic ? L"自动滚动" : horizontal ? L"手动向右滚动" : L"手动向下滚动";
        SetWindowTextW(window,title.c_str());
        SetDlgItemTextW(window,3,automatic?L"手动接管":L"自动滚动");
        if(automatic) {
            POINT p{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
            if(!target || WindowFromPoint(p)!=target || !PostMessageW(target,horizontal?WM_MOUSEHWHEEL:WM_MOUSEWHEEL,
                    MAKEWPARAM(0,horizontal?WHEEL_DELTA:-WHEEL_DELTA),MAKELPARAM(p.x,p.y))) automatic=false;
        }
    }
};
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto live=reinterpret_cast<Live*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(msg==WM_CREATE) {
        live=static_cast<Live*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(live));
        auto button=[&](int id,int x,const wchar_t* label) {
            CreateWindowW(L"BUTTON",label,WS_VISIBLE|WS_CHILD,x,6,92,30,w,reinterpret_cast<HMENU>(INT_PTR(id)),nullptr,nullptr);
        };
        button(1,6,live->scroll?L"保存 PNG":L"停止并保存");
        button(2,104,L"取消");
        if(live->scroll) { button(3,202,L"自动滚动"); button(4,300,L"复制"); }
        return 0;
    }
    if(live) switch(msg) {
    case WM_TIMER:
        try { live->tick(w); } catch(...) { live->error=L"采集资源不足。"; live->done=true; }
        return 0;
    case WM_COMMAND:
        if(LOWORD(wp)==3) { live->automatic=!live->automatic; live->still=0; return 0; }
        live->save=LOWORD(wp)==1;
        live->copy=LOWORD(wp)==4;
        live->done=true; return 0;
    case WM_WTSSESSION_CHANGE:
        if(wp!=WTS_SESSION_LOCK && wp!=WTS_REMOTE_DISCONNECT && wp!=WTS_CONSOLE_DISCONNECT) break;
        [[fallthrough]];
    case WM_DISPLAYCHANGE: case WM_CLOSE:
        live->done=true; return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
void runCapture(HWND owner,RECT r,bool scroll,bool gif) {
    Live live;
    auto warn=[&](const wchar_t* s){ MessageBoxW(owner,s,L"BloodSnap",MB_ICONWARNING); };
    if(!scroll && !gif) { r.right-=(r.right-r.left)%2; r.bottom-=(r.bottom-r.top)%2; }
    if(r.right-r.left<16 || r.bottom-r.top<16) { warn(L"请框选至少 16 × 16 像素。"); return; }
    live.bounds=r; live.scroll=scroll;
    wchar_t path[MAX_PATH]{},temp[MAX_PATH]{};
    std::wstring output;
    if(scroll) {
        int direction=MessageBoxW(owner,L"向下拼接请选“是”，向右拼接请选“否”。\n选好后可手动滚动或点击自动滚动。",L"BloodSnap · 长截图",MB_YESNOCANCEL);
        if(direction==IDCANCEL) return;
        live.horizontal=direction==IDNO;
        live.shot=LongshotSession(live.horizontal);
    } else {
        OPENFILENAMEW dialog{}; dialog.lStructSize=sizeof dialog; dialog.hwndOwner=owner;
        dialog.lpstrFile=path; dialog.nMaxFile=MAX_PATH;
        dialog.lpstrFilter=gif?L"GIF 动图\0*.gif\0":L"MP4 视频\0*.mp4\0";
        dialog.lpstrDefExt=gif?L"gif":L"mp4";
        dialog.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(!GetSaveFileNameW(&dialog)) return;
        if(!GetTempFileNameW(std::wstring(path,dialog.nFileOffset).c_str(),L"bss",0,temp)) { warn(L"无法创建录制临时文件。"); return; }
        output=std::wstring(temp)+(gif?L".gif":L".mp4");
        if(!MoveFileW(temp,output.c_str())) { DeleteFileW(temp); warn(L"无法准备录制文件。"); return; }
        live.mic=!gif && microphoneEnabled; live.desktop=!gif && systemAudioEnabled;
        if(!live.recording.start({r,gif?10u:30u,gif?MediaFormat::GIF:MediaFormat::MP4,live.mic || live.desktop},output.c_str(),&live.error)) {
            DeleteFileW(output.c_str()); warn(live.error.c_str()); return;
        }
    }
    DwmFlush();
    live.target=WindowFromPoint({(r.left+r.right)/2,(r.top+r.bottom)/2});
    WNDCLASSW cls{}; cls.lpfnWndProc=proc; cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=L"BloodSnap.Live"; cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.hbrBackground=GetSysColorBrush(COLOR_BTNFACE); RegisterClassW(&cls);
    MONITORINFO monitor{}; monitor.cbSize=sizeof monitor;
    GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&monitor);
    RECT work=monitor.rcWork;
    int width=scroll?430:340;
    int x=std::max<LONG>(work.left,std::min<LONG>(work.right-width,r.left));
    int y=r.bottom+90<work.bottom?r.bottom+4:std::max<LONG>(work.top,r.top-90);
    HWND window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,cls.lpszClassName,L"BloodSnap · 准备采集",WS_CAPTION|WS_SYSMENU,
        x,y,width,84,owner,nullptr,cls.hInstance,&live);
    if(!window || !SetTimer(window,1,scroll?350:gif?100:33,nullptr)) live.error=L"无法启动采集控制栏。";
    else {
        SetWindowDisplayAffinity(window,0x11); // WDA_EXCLUDEFROMCAPTURE on Windows 10 2004+
        WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
        ShowWindow(window,SW_SHOWNOACTIVATE); DwmFlush();
        live.start=GetTickCount64();
        if((live.mic && !live.microphone.start(false)) || (live.desktop && !live.loopback.start(true))) {
            live.error=L"无法打开录音设备，请检查麦克风权限和默认音频设备，或在设置中关闭录音。";
            live.done=true;
        } else {
            if(live.mic || live.desktop) live.epoch=audioClock();
            SendMessageW(window,WM_TIMER,1,0);
        }
        MSG m{};
        while(!live.done) {
            int status=GetMessageW(&m,nullptr,0,0);
            if(status<=0) { if(!status) PostQuitMessage(int(m.wParam)); break; }
            if(m.message==WM_KEYDOWN && m.wParam==VK_ESCAPE && (m.hwnd==window || IsChild(window,m.hwnd))) break;
            TranslateMessage(&m); DispatchMessageW(&m);
        }
        WTSUnRegisterSessionNotification(window);
    }
    if(window) DestroyWindow(window);
    if(scroll && live.error.empty() && (live.save || live.copy)) {
        Image result(live.shot.image());
        if(!result || !(live.copy?restoreImage(result.get(),false):saveImage(owner,result.get()))) live.error=L"长截图输出失败。";
        else if(live.copy) rememberImage(result.get());
    } else if(!scroll) {
        if(live.save && live.error.empty() && !live.audio(true)) live.error=L"录音中断，部分声音可能缺失。";
        live.microphone.stop(); live.loopback.stop();
        bool ok=live.recording.stop(live.save?&live.error:nullptr);
        if(ok && live.save) {
            if(!MoveFileExW(output.c_str(),path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) live.error=L"保存失败，录制保留于\n"+output;
        } else DeleteFileW(output.c_str());
    }
    if(!live.error.empty()) warn(live.error.c_str());
}
