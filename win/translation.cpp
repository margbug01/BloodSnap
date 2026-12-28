#include "service.h"
#include <future>
#include <thread>
#include <algorithm>

namespace {
HWND windowHandle=nullptr,sourceEdit=nullptr,resultEdit=nullptr,toBox=nullptr;
std::future<std::wstring> pending;
void reset(HWND w) {
    KillTimer(w,1); pending={};
    EnableWindow(GetDlgItem(w,3),TRUE);
    SetWindowTextW(resultEdit,L"");
}
void translate(HWND w) {
    auto source=readText(sourceEdit);
    if(source.empty()) { SetWindowTextW(resultEdit,ui(L"请输入原文。",L"請輸入原文。",L"Enter source text.")); return; }
    Service service=settings();
    if(service.url.empty() || service.model.empty()) {
        SetWindowTextW(resultEdit,ui(L"请先设置翻译服务地址和模型。",L"請先設定翻譯服務網址和模型。",L"Set the service URL and model first."));
        showSettings(GetWindow(w,GW_OWNER)); return;
    }
    auto confirmation=std::wstring(ui(L"将原文发送到以下服务？\n",L"將原文傳送到以下服務？\n",L"Send source text to this service?\n"))+service.url;
    if(MessageBoxW(w,confirmation.c_str(),L"BloodSnap",MB_OKCANCEL|MB_ICONINFORMATION)!=IDOK) return;
    int id=int(SendMessageW(toBox,CB_GETCURSEL,0,0));
    std::wstring target=id==1?L"Simplified Chinese":id==2?L"Traditional Chinese":id==3?L"English":L"English if the text is Chinese, otherwise Simplified Chinese";
    try {
        std::packaged_task<std::wstring(Service,std::wstring,std::wstring)> task(translateText);
        pending=task.get_future();
        if(!SetTimer(w,1,100,nullptr)) throw L"timer";
        std::thread(std::move(task),std::move(service),std::move(source),std::move(target)).detach();
        EnableWindow(GetDlgItem(w,3),FALSE);
        SetWindowTextW(resultEdit,ui(L"翻译中…",L"翻譯中…",L"Translating…"));
    } catch(...) { reset(w); SetWindowTextW(resultEdit,L"无法启动翻译任务。"); }
}
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE:
        CreateWindowW(L"STATIC",ui(L"原文",L"原文",L"Source"),WS_CHILD|WS_VISIBLE,12,12,100,22,w,nullptr,nullptr,nullptr);
        sourceEdit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",nullptr,WS_CHILD|WS_VISIBLE|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL,12,38,540,130,w,(HMENU)1,nullptr,nullptr);
        toBox=CreateWindowW(L"COMBOBOX",nullptr,WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,12,176,164,200,w,(HMENU)2,nullptr,nullptr);
        for(auto s:{ui(L"自动",L"自動",L"Auto"),L"简体中文",L"繁體中文",L"English"}) SendMessageW(toBox,CB_ADDSTRING,0,LPARAM(s));
        SendMessageW(toBox,CB_SETCURSEL,0,0);
        CreateWindowW(L"BUTTON",ui(L"翻译",L"翻譯",L"Translate"),WS_CHILD|WS_VISIBLE,440,176,110,30,w,(HMENU)3,nullptr,nullptr);
        resultEdit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",nullptr,WS_CHILD|WS_VISIBLE|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY,12,220,540,120,w,(HMENU)4,nullptr,nullptr);
        CreateWindowW(L"BUTTON",ui(L"设置",L"設定",L"Settings"),WS_CHILD|WS_VISIBLE,190,176,110,30,w,(HMENU)5,nullptr,nullptr);
        CreateWindowW(L"BUTTON",ui(L"复制译文",L"複製譯文",L"Copy"),WS_CHILD|WS_VISIBLE,315,176,110,30,w,(HMENU)6,nullptr,nullptr);
        return 0;
    case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={600,400}; return 0;
    case WM_SIZE: {
        int height=std::max(100,(HIWORD(lp)-102)/2);
        MoveWindow(sourceEdit,12,38,LOWORD(lp)-24,height,TRUE);
        for(int id:{2,3,5,6}) SetWindowPos(GetDlgItem(w,id),nullptr,id==2?12:id==3?440:id==5?190:315,46+height,0,0,SWP_NOSIZE|SWP_NOZORDER);
        MoveWindow(resultEdit,12,90+height,LOWORD(lp)-24,height,TRUE); return 0;
    }
    case WM_COMMAND:
        if((LOWORD(wp)==1 && HIWORD(wp)==EN_CHANGE) || (LOWORD(wp)==2 && HIWORD(wp)==CBN_SELCHANGE)) reset(w);
        if(LOWORD(wp)==3 && HIWORD(wp)==BN_CLICKED && !pending.valid()) translate(w);
        if(LOWORD(wp)==5) showSettings(GetWindow(w,GW_OWNER));
        if(LOWORD(wp)==6) { SendMessageW(resultEdit,EM_SETSEL,0,-1); SendMessageW(resultEdit,WM_COPY,0,0); }
        return 0;
    case WM_TIMER:
        if(pending.valid() && pending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            KillTimer(w,1); EnableWindow(GetDlgItem(w,3),TRUE);
            try { SetWindowTextW(resultEdit,pending.get().c_str()); } catch(...) { SetWindowTextW(resultEdit,L"翻译失败。"); }
        }
        return 0;
    case WM_NCDESTROY: windowHandle=nullptr; pending={}; break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
void showTranslation(HWND owner,const wchar_t* text) {
    if(!windowHandle) {
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr); c.lpszClassName=L"BloodSnap.Translation";
        c.hCursor=LoadCursorW(nullptr,IDC_ARROW); c.hbrBackground=GetSysColorBrush(COLOR_WINDOW); RegisterClassW(&c);
        windowHandle=CreateWindowW(c.lpszClassName,ui(L"BloodSnap · 翻译工作区",L"BloodSnap · 翻譯工作區",L"BloodSnap · Translation"),WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,660,510,owner,nullptr,c.hInstance,nullptr);
    }
    if(text) SetWindowTextW(sourceEdit,text);
    ShowWindow(windowHandle,SW_SHOWNORMAL); SetForegroundWindow(windowHandle);
}
