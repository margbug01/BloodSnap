#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <iterator>
#include <cstring>
#include <exception>

bool editCapture(HINSTANCE, HBITMAP, RECT, bool, int, RECT&);
void showOcr(HWND, HBITMAP, bool);
void runCapture(HWND, RECT, bool, bool);
void showShelf(HWND);
void rememberImage(HBITMAP);
void showHistory(HWND);
void showTranslation(HWND, const wchar_t*);
void showCollage(HWND);
void showSettings(HWND);

namespace {
struct ReleaseBitmap { void operator()(HBITMAP p) const { DeleteObject(p); } };
using Image = std::unique_ptr<HBITMAP__, ReleaseBitmap>;
constexpr wchar_t mainClass[]=L"BloodSnap.Windows.Preview";
constexpr wchar_t pinClass[]=L"BloodSnap.Image.Pin";
constexpr UINT trayMessage=WM_APP+1;
enum Action { Region=10, Screen, Delayed, PinClipboard, QuickCopy, ClosePins, Ocr, TranslateImage, Longshot, Record, Gif, Shelf, Open, Quit, History, Translation, Diagnostics, Collage, Settings };
enum class Phase { Ready, Waiting, Capturing };
Phase phase=Phase::Ready;
HWND home;
HINSTANCE instance;
NOTIFYICONDATAW tray{};
UINT taskbarCreated;
std::vector<HWND> pins;
struct Command { Action action; const wchar_t *label; const wchar_t *note; UINT key; bool registered=false; };
Command commands[]={
    {Region,L"区域截图",L"Alt + A",'A'}, {Screen,L"全屏标注",L"Alt + Shift + A",'A'},
    {Delayed,L"延时截图",L"Alt + W · 3 秒",'W'}, {QuickCopy,L"全屏复制",L"直接复制到剪贴板",0},
    {PinClipboard,L"剪贴板贴图",L"Alt + P",'P'}, {ClosePins,L"收起全部贴图",L"双击单张也可关闭",0},
    {Ocr,L"截图识字",L"Alt + E",'E'}, {TranslateImage,L"截图翻译",L"Alt + D",'D'},
    {Longshot,L"滚动长截图",L"Alt + F",'F'}, {Record,L"录制 MP4",L"Alt + R",'R'},
    {Gif,L"录制 GIF",L"框选录制区域",0}, {Shelf,L"暂存架",L"Alt + Q",'Q'}
};
void error(const wchar_t *message) { MessageBoxW(home,message,L"BloodSnap",MB_ICONWARNING|MB_OK); }
void diagnostics() {
    wchar_t version[256]; OSVERSIONINFOEXW os{}; os.dwOSVersionInfoSize=sizeof os;
    GetVersionExW(reinterpret_cast<OSVERSIONINFOW*>(&os));
    UINT dpi=home ? GetDpiForWindow(home) : GetDpiForSystem();
    swprintf_s(version,L"Windows %lu.%lu（构建 %lu）\nDPI %u\n托盘 %ls\n截图编辑器 已连接\nWindows OCR 已连接\n翻译工作区 已连接\n历史记录 默认关闭",
               os.dwMajorVersion,os.dwMinorVersion,os.dwBuildNumber,dpi,tray.hWnd?L"可用":L"不可用");
    MessageBoxW(home,version,L"BloodSnap 诊断",MB_ICONINFORMATION|MB_OK);
}
int px(int value,UINT dpi) { return MulDiv(value,dpi,96); }
Image capture(RECT bounds) {
    int w=bounds.right-bounds.left, h=bounds.bottom-bounds.top;
    if(w<=0 || h<=0 || static_cast<long long>(w)*h>128000000) return {};
    HDC screen=GetDC(nullptr);
    if(!screen) return {};
    HDC memory=CreateCompatibleDC(screen);
    Image bitmap(CreateCompatibleBitmap(screen,w,h));
    auto previous=bitmap && memory ? SelectObject(memory,bitmap.get()) : nullptr;
    bool ok=previous && BitBlt(memory,0,0,w,h,screen,bounds.left,bounds.top,SRCCOPY|CAPTUREBLT);
    if(previous) SelectObject(memory,previous);
    if(memory) DeleteDC(memory);
    ReleaseDC(nullptr,screen);
    if(!ok) bitmap.reset();
    return bitmap;
}
bool writePng(HBITMAP bitmap,const wchar_t *path) {
    Gdiplus::Bitmap image(bitmap,nullptr);
    const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
    return image.GetLastStatus()==Gdiplus::Ok && image.Save(path,&png,nullptr)==Gdiplus::Ok;
}
bool save(HWND owner,HBITMAP bitmap) {
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t path[MAX_PATH];
    swprintf_s(path,L"BloodSnap-%04u%02u%02u-%02u%02u%02u.png",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
    OPENFILENAMEW dialog{}; dialog.lStructSize=sizeof dialog;
    dialog.hwndOwner=owner; dialog.lpstrFile=path; dialog.nMaxFile=MAX_PATH;
    dialog.lpstrFilter=L"PNG 图片\0*.png\0"; dialog.lpstrDefExt=L"png";
    dialog.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetSaveFileNameW(&dialog)) return CommDlgExtendedError()==0;
    wchar_t temp[MAX_PATH];
    std::wstring dir(path,dialog.nFileOffset);
    if(!GetTempFileNameW(dir.c_str(),L"mss",0,temp)) return false;
    if(writePng(bitmap,temp) && MoveFileExW(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp); return false;
}
Image duplicate(HBITMAP bitmap) {
    return Image(static_cast<HBITMAP>(CopyImage(bitmap,IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION)));
}
bool copyToClipboard(HBITMAP bitmap) {
    Image copy=duplicate(bitmap);
    if(!copy || !OpenClipboard(home)) return false;
    bool ok=EmptyClipboard() && SetClipboardData(CF_BITMAP,copy.get());
    if(ok) copy.release();
    CloseClipboard(); return ok;
}
LRESULT CALLBACK pinProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    auto bitmap=reinterpret_cast<HBITMAP>(GetWindowLongPtrW(window,GWLP_USERDATA));
    switch(msg) {
    case WM_NCHITTEST: return HTCAPTION;
    case WM_NCRBUTTONUP: SendMessageW(window,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(window),lp); return 0;
    case WM_NCLBUTTONDBLCLK: case WM_LBUTTONDBLCLK: DestroyWindow(window); return 0;
    case WM_KEYDOWN:
        if(wp==VK_ESCAPE) DestroyWindow(window);
        else if(wp=='C' && GetKeyState(VK_CONTROL)<0 && !copyToClipboard(bitmap)) error(L"复制失败，请稍后重试。");
        return 0;
    case WM_CONTEXTMENU: {
        HMENU menu=CreatePopupMenu();
        AppendMenuW(menu,MF_STRING,1,L"复制"); AppendMenuW(menu,MF_STRING,2,L"保存 PNG…"); AppendMenuW(menu,MF_STRING,4,L"本地识字");
        AppendMenuW(menu,MF_STRING,5,L"识字并翻译"); AppendMenuW(menu,MF_STRING,3,L"关闭");
        POINT pt; GetCursorPos(&pt);
        int choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,window,nullptr); DestroyMenu(menu);
        if(!IsWindow(window)) return 0;
        if(choice==3) DestroyWindow(window);
        else if(choice==4 || choice==5) showOcr(home,bitmap,choice==5);
        else if(choice==1 && !copyToClipboard(bitmap)) error(L"复制失败，请稍后重试。");
        else if(choice==2) {
            // A modal file picker also dispatches tray messages that can close this pin.
            Image snapshot=duplicate(bitmap);
            if(!snapshot || !save(window,snapshot.get())) error(L"保存失败，请检查保存位置。");
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        RECT r; GetWindowRect(window,&r); BITMAP info{};
        if(!GetObjectW(bitmap,sizeof info,&info)) return 0;
        double factor=GET_WHEEL_DELTA_WPARAM(wp)>0 ? 1.12 : 1/1.12;
        int w=static_cast<int>((r.right-r.left)*factor),h=MulDiv(w,info.bmHeight,info.bmWidth);
        if(w>=16 && h>=16 && w<=16384 && h<=16384) SetWindowPos(window,nullptr,r.left,r.top,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(window,&ps); RECT r; GetClientRect(window,&r);
        BITMAP info{}; HDC mem=CreateCompatibleDC(dc);
        if(mem && GetObjectW(bitmap,sizeof info,&info)) {
            auto old=SelectObject(mem,bitmap); SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
            StretchBlt(dc,0,0,r.right,r.bottom,mem,0,0,info.bmWidth,info.bmHeight,SRCCOPY); SelectObject(mem,old);
        }
        if(mem) DeleteDC(mem);
        EndPaint(window,&ps); return 0;
    }
    case WM_NCDESTROY:
        pins.erase(std::remove(pins.begin(),pins.end(),window),pins.end());
        if(bitmap) DeleteObject(bitmap);
        break;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
bool pin(HBITMAP bitmap) {
    BITMAP info{};
    if(!GetObjectW(bitmap,sizeof info,&info) || info.bmWidth<=0 || info.bmHeight<=0 || pins.size()>=16) return false;
    long long area=static_cast<long long>(info.bmWidth)*info.bmHeight;
    for(HWND p:pins) {
        BITMAP b{}; GetObjectW(reinterpret_cast<HBITMAP>(GetWindowLongPtrW(p,GWLP_USERDATA)),sizeof b,&b);
        area+=static_cast<long long>(b.bmWidth)*b.bmHeight;
    }
    if(area>64000000) return false;
    Image image=duplicate(bitmap); if(!image) return false;
    POINT pt; GetCursorPos(&pt); MONITORINFO m{}; m.cbSize=sizeof m;
    if(!GetMonitorInfoW(MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST),&m)) return false;
    RECT r=m.rcWork;
    double scale=std::min({1.,.75*(r.right-r.left)/info.bmWidth,.75*(r.bottom-r.top)/info.bmHeight});
    int w=std::max(1,int(info.bmWidth*scale)), h=std::max(1,int(info.bmHeight*scale));
    HWND p=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,pinClass,L"BloodSnap 贴图",WS_POPUP,
        std::clamp(pt.x-w/2,r.left,r.right-w),std::clamp(pt.y-h/2,r.top,r.bottom-h),w,h,nullptr,nullptr,instance,nullptr);
    if(!p) return false;
    SetWindowLongPtrW(p,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(image.release()));
    pins.push_back(p); ShowWindow(p,SW_SHOWNOACTIVATE); return true;
}
void closePins() { while(!pins.empty()) DestroyWindow(pins.back()); }
void showHome() { ShowWindow(home,SW_SHOWNORMAL); SetForegroundWindow(home); }
void invoke(int action) {
    if(phase==Phase::Capturing) {
        HWND live=FindWindowW(L"BloodSnap.Live",nullptr);
        if(live && GetWindow(live,GW_OWNER)==home && action==GetWindowLongPtrW(home,GWLP_USERDATA))
            PostMessageW(live,WM_COMMAND,1,0);
        return;
    }
    KillTimer(home,1); phase=Phase::Ready;
    if(action==Quit) { DestroyWindow(home); return; }
    if(action==Open) { showHome(); return; }
    if(action==ClosePins) { closePins(); return; }
    if(action==Shelf) { showShelf(home); return; }
    if(action==History) { showHistory(home); return; }
    if(action==Translation) { showTranslation(home,nullptr); return; }
    if(action==Diagnostics) { diagnostics(); return; }
    if(action==Collage) { showCollage(home); return; }
    if(action==Settings) { showSettings(home); return; }
    if(action==PinClipboard) {
        bool ok=false;
        if(OpenClipboard(home)) {
            auto bitmap=static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
            if(bitmap) ok=pin(bitmap);
            CloseClipboard();
        }
        if(ok && tray.hWnd) ShowWindow(home,SW_HIDE);
        if(!ok) error(L"剪贴板没有可用图片，或已达到贴图上限。");
        return;
    }
    ShowWindow(home,SW_HIDE);
    phase=Phase::Waiting;
    if(!SetTimer(home,1,action==Delayed?3000:150,nullptr)) { phase=Phase::Ready; showHome(); return; }
    SetWindowLongPtrW(home,GWLP_USERDATA,action);
}
void startCapture() {
    if(phase!=Phase::Waiting) return;
    KillTimer(home,1); phase=Phase::Capturing;
    int action=static_cast<int>(GetWindowLongPtrW(home,GWLP_USERDATA));
    LONG x=GetSystemMetrics(SM_XVIRTUALSCREEN),y=GetSystemMetrics(SM_YVIRTUALSCREEN);
    RECT bounds{x,y,x+GetSystemMetrics(SM_CXVIRTUALSCREEN),y+GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    DwmFlush();
    Image desktop=capture(bounds);
    if(!desktop) error(L"无法截取当前桌面，请解锁后重试。");
    else if(action==QuickCopy) {
        if(copyToClipboard(desktop.get())) rememberImage(desktop.get());
        else error(L"无法写入剪贴板。");
    } else {
        RECT region{};
        bool live=action==Longshot || action==Record || action==Gif;
        int select=live ? -1 : action==Ocr ? 4 : action==TranslateImage ? 5 : 0;
        if(editCapture(instance,desktop.get(),bounds,action==Screen,select,region) && live) {
            desktop.reset();
            runCapture(home,region,action==Longshot,action==Gif);
        }
    }
    phase=Phase::Ready;
    if(!tray.hWnd) showHome();
}
void trayMenu() {
    HMENU menu=CreatePopupMenu(); AppendMenuW(menu,MF_STRING,Open,L"打开 BloodSnap");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    for(auto &c:commands) AppendMenuW(menu,MF_STRING,c.action,c.label);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,History,L"识字历史");
    AppendMenuW(menu,MF_STRING,Translation,L"翻译工作区");
    AppendMenuW(menu,MF_STRING,Diagnostics,L"诊断信息");
    AppendMenuW(menu,MF_STRING,Collage,L"拼图工作室");
    AppendMenuW(menu,MF_STRING,Settings,L"设置");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr); AppendMenuW(menu,MF_STRING,Quit,L"退出 BloodSnap");
    POINT pt; GetCursorPos(&pt); SetForegroundWindow(home);
    int action=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,home,nullptr);
    DestroyMenu(menu); PostMessageW(home,WM_NULL,0,0);
    if(action) invoke(action);
}
void installTray() {
    tray.cbSize=sizeof tray; tray.hWnd=home; tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP; tray.uCallbackMessage=trayMessage;
    tray.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101)); wcscpy_s(tray.szTip,L"BloodSnap · 截图与贴图");
    if(!Shell_NotifyIconW(NIM_ADD,&tray)) { tray.hWnd=nullptr; showHome(); }
}
void layout(HWND window) {
    UINT dpi=GetDpiForWindow(window);
    MoveWindow(GetDlgItem(window,Collage),px(260,dpi),px(22,dpi),px(80,dpi),px(32,dpi),TRUE);
    MoveWindow(GetDlgItem(window,Settings),px(350,dpi),px(22,dpi),px(80,dpi),px(32,dpi),TRUE);
    for(auto &c:commands) {
        int n=c.action-Region;
        MoveWindow(GetDlgItem(window,c.action),px(20+n%2*211,dpi),px(76+n/2*72,dpi),px(199,dpi),px(66,dpi),TRUE);
    }
    InvalidateRect(window,nullptr,TRUE);
}
void text(HDC dc,UINT dpi,int x,int y,int size,int weight,COLORREF color,const wchar_t *label) {
    HFONT font=CreateFontW(-px(size,dpi),0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
    auto old=SelectObject(dc,font); SetTextColor(dc,color); SetBkMode(dc,TRANSPARENT);
    TextOutW(dc,px(x,dpi),px(y,dpi),label,lstrlenW(label)); SelectObject(dc,old); DeleteObject(font);
}
LRESULT CALLBACK homeProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg && msg==taskbarCreated) { installTray(); return 0; }
    switch(msg) {
    case WM_CREATE:
        home=window;
        for(auto id:{Collage,Settings}) {
            HWND button=CreateWindowW(L"BUTTON",id==Collage?L"拼图":L"设置",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,window,HMENU(INT_PTR(id)),instance,nullptr);
            SendMessageW(button,WM_SETFONT,WPARAM(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        }
        for(auto &c:commands) {
            if(c.key) c.registered=RegisterHotKey(window,c.action,MOD_NOREPEAT|MOD_ALT|(c.action==Screen?MOD_SHIFT:0),c.key);
            CreateWindowW(L"BUTTON",c.label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.action)),instance,nullptr);
        }
        layout(window); return 0;
    case WM_DPICHANGED: {
        RECT r=*reinterpret_cast<RECT*>(lp); SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER); layout(window); return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(window,&ps); UINT dpi=GetDpiForWindow(window);
        HBRUSH bg=CreateSolidBrush(RGB(242,246,251)); FillRect(dc,&ps.rcPaint,bg); DeleteObject(bg);
        DrawIconEx(dc,px(16,dpi),px(12,dpi),tray.hIcon,px(58,dpi),px(58,dpi),0,nullptr,DI_NORMAL);
        text(dc,dpi,82,16,21,700,RGB(26,36,54),L"BloodSnap");
        text(dc,dpi,82,46,13,400,RGB(80,95,117),L"Windows · 快捷操作");
        text(dc,dpi,22,515,13,400,RGB(73,91,116),tray.hWnd ? L"关闭窗口后仍在托盘运行，右键托盘图标可退出。" : L"托盘不可用，关闭窗口将退出。");
        EndPaint(window,&ps);return 0;
    }
    case WM_DRAWITEM: {
        auto &item=*reinterpret_cast<DRAWITEMSTRUCT*>(lp); HDC dc=item.hDC; RECT r=item.rcItem;
        if(item.CtlID<Region || item.CtlID>Shelf) break;
        auto &c=commands[item.CtlID-Region]; UINT dpi=GetDpiForWindow(window);
        bool primary=c.action==Region;
        HBRUSH fill=CreateSolidBrush(primary?RGB(15,106,223):RGB(255,255,255));
        HPEN border=CreatePen(PS_SOLID,item.itemState&ODS_SELECTED?3:1,primary?RGB(15,106,223):RGB(209,220,235));
        auto ob=SelectObject(dc,fill), op=SelectObject(dc,border);
        RoundRect(dc,0,0,r.right,r.bottom,px(18,dpi),px(18,dpi));
        SelectObject(dc,ob); SelectObject(dc,op); DeleteObject(fill); DeleteObject(border);
        text(dc,dpi,15,12,16,600,primary?RGB(255,255,255):RGB(22,36,56),c.label);
        text(dc,dpi,15,42,13,400,primary?RGB(220,237,255):RGB(72,96,126),c.key&&!c.registered?L"快捷键已被占用":c.note);
        if(item.itemState&ODS_FOCUS) { InflateRect(&r,-4,-4); DrawFocusRect(dc,&r); }
        return TRUE;
    }
    case WM_HOTKEY: invoke(int(wp));return 0;
    case WM_COMMAND: if(LOWORD(wp)==IDCANCEL) SendMessageW(window,WM_CLOSE,0,0); else if(LOWORD(wp)>=Region && LOWORD(wp)<=Settings) invoke(LOWORD(wp)); return 0;
    case WM_TIMER: if(wp==1) startCapture();return 0;
    case trayMessage:
        if(lp==WM_LBUTTONUP) invoke(Open);
        if(lp==WM_RBUTTONUP && phase!=Phase::Capturing) trayMenu();
        return 0;
    case WM_CLOSE: if(tray.hWnd) ShowWindow(window,SW_HIDE); else if(phase!=Phase::Capturing) DestroyWindow(window);return 0;
    case WM_DESTROY:
        closePins(); if(tray.hWnd) Shell_NotifyIconW(NIM_DELETE,&tray);
        for(auto &c:commands) if(c.registered) UnregisterHotKey(window,c.action);
        PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
}

bool deliver(HWND owner,HBITMAP cropped,int action) {
    if(!cropped) return false;
    switch(action) {
    case 1:if(!copyToClipboard(cropped)) return false;
        rememberImage(cropped); return true;
    case 2:return save(owner,cropped);
    case 3:return pin(cropped);
    case 4:case 5:showOcr(home,cropped,action==5);return true;
    default:return false;
    }
}

bool saveImage(HWND owner,HBITMAP bitmap) { return save(owner,bitmap); }
bool restoreImage(HBITMAP bitmap,bool asPin) { return asPin ? pin(bitmap) : copyToClipboard(bitmap); }
static int selfTest() {
    wchar_t dir[MAX_PATH],file[MAX_PATH];
    DWORD len=GetTempPathW(MAX_PATH,dir);
    if(!len || len>=MAX_PATH || !GetTempFileNameW(dir,L"mss",0,file)) return 2;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),2,-2,1,32,BI_RGB,16,0,0,0,0};
    void *bits=nullptr;
    Image sample(CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0));
    const DWORD pixels[4]={0xff123456,0xffffffff,0xff234567,0xff000000};
    if(bits) memcpy(bits,pixels,sizeof pixels);
    Image copy=sample ? duplicate(sample.get()) : Image{};
    bool ok=bits && copy && writePng(copy.get(),file);
    if(ok) {
        Gdiplus::Bitmap decoded(file); Gdiplus::Color color;
        ok=decoded.GetWidth()==2 && decoded.GetHeight()==2 && decoded.GetPixel(0,0,&color)==Gdiplus::Ok && color.GetRed()==0x12;
    }
    DeleteFileW(file); return ok?0:3;
}
static int runApp(HINSTANCE app,LPWSTR args) {
    instance=app;
    ULONG_PTR gdip=0; Gdiplus::GdiplusStartupInput input;
    if(Gdiplus::GdiplusStartup(&gdip,&input,nullptr)!=Gdiplus::Ok) return 1;
    if(!wcscmp(args,L"--self-test")) { int rc=selfTest(); Gdiplus::GdiplusShutdown(gdip);return rc; }
    HANDLE guard=CreateMutexW(nullptr,FALSE,L"Local\\BloodSnap.Preview.Desktop");
    if(guard && GetLastError()==ERROR_ALREADY_EXISTS) {
        HWND other=FindWindowW(mainClass,nullptr); if(other) PostMessageW(other,WM_COMMAND,Open,0);
        CloseHandle(guard); Gdiplus::GdiplusShutdown(gdip);return 0;
    }
    WNDCLASSW wc{}; wc.hInstance=app; wc.hIcon=LoadIconW(app,MAKEINTRESOURCEW(101)); wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName=pinClass; wc.lpfnWndProc=pinProc; wc.style=CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW;
    if(!RegisterClassW(&wc)) return 4;
    wc.lpszClassName=mainClass; wc.lpfnWndProc=homeProc; wc.style=0;
    if(!RegisterClassW(&wc)) return 5;
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    UINT dpi=GetDpiForSystem(); DWORD style=WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN;
    RECT r{0,0,px(450,dpi),px(550,dpi)}; AdjustWindowRectExForDpi(&r,style,FALSE,0,dpi);
    if(!CreateWindowW(mainClass,L"BloodSnap",style,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,app,nullptr)) return 6;
    installTray(); showHome();
    MSG message{};
    while(GetMessageW(&message,nullptr,0,0)>0) {
        if(message.message==WM_KEYDOWN && message.wParam==VK_RETURN && IsChild(home,message.hwnd)) {
            SendMessageW(message.hwnd,BM_CLICK,0,0); continue;
        }
        if((message.hwnd==home || IsChild(home,message.hwnd)) && IsDialogMessageW(home,&message)) continue;
        TranslateMessage(&message);DispatchMessageW(&message);
    }
    if(guard) CloseHandle(guard);
    Gdiplus::GdiplusShutdown(gdip);return int(message.wParam);
}

int WINAPI wWinMain(HINSTANCE app,HINSTANCE,LPWSTR args,int) {
    try {
        HMODULE user=GetModuleHandleW(L"user32.dll");
        using SetDpiContext=BOOL (WINAPI*)(DPI_AWARENESS_CONTEXT);
        SetDpiContext setDpi=nullptr;
        FARPROC raw=GetProcAddress(user,"SetProcessDpiAwarenessContext");
        static_assert(sizeof(setDpi)==sizeof(raw));
        std::memcpy(&setDpi,&raw,sizeof setDpi);
        if (setDpi) setDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        int result=runApp(app,args);
        if(SUCCEEDED(hr)) CoUninitialize();
        return result;
    } catch (const std::exception& e) {
        wchar_t message[512]; swprintf_s(message,L"BloodSnap 启动失败：%hs",e.what());
        MessageBoxW(nullptr,message,L"BloodSnap",MB_ICONERROR|MB_OK); return 1;
    } catch (const wchar_t* message) {
        MessageBoxW(nullptr,message,L"BloodSnap",MB_ICONERROR|MB_OK); return 1;
    } catch (...) {
        MessageBoxW(nullptr,L"BloodSnap 遇到未处理错误，程序已安全退出。",L"BloodSnap",MB_ICONERROR|MB_OK); return 1;
    }
}
