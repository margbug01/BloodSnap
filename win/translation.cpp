#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>
#include <sstream>

namespace {
HWND windowHandle=nullptr, sourceEdit=nullptr, resultEdit=nullptr, toBox=nullptr;
std::wstring ui(const wchar_t *zh,const wchar_t *tw,const wchar_t *en) { LANGID id=PRIMARYLANGID(GetUserDefaultUILanguage()); return id==LANG_CHINESE_TRADITIONAL?tw:id==LANG_ENGLISH?en:zh; }
void translate() {
    int n=GetWindowTextLengthW(sourceEdit); std::wstring source(n,L'\0'); GetWindowTextW(sourceEdit,source.data(),n+1);
    if(source.empty()){SetWindowTextW(resultEdit,ui(L"请输入原文。",L"請輸入原文。",L"Enter source text.").c_str());return;}
    SetWindowTextW(resultEdit,ui(L"Windows 本地翻译接口在当前系统中不可用。请安装支持翻译的 Windows 语言包，或使用 macOS 版本的翻译服务。",L"Windows 本機翻譯介面在目前系統中不可用。請安裝支援翻譯的 Windows 語言套件，或使用 macOS 版本的翻譯服務。",L"Windows local translation is unavailable on this system. Install a supported Windows language pack, or use the translation service in the macOS version.").c_str());
}
LRESULT CALLBACK proc(HWND w,UINT m,WPARAM p,LPARAM l){
 switch(m){case WM_CREATE:
  CreateWindowW(L"STATIC",ui(L"原文",L"原文",L"Source").c_str(),WS_CHILD|WS_VISIBLE,12,12,100,22,w,nullptr,nullptr,nullptr);
  sourceEdit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",nullptr,WS_CHILD|WS_VISIBLE|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL,12,38,540,130,w,(HMENU)1,nullptr,nullptr);
  CreateWindowW(L"STATIC",ui(L"目标语言",L"目標語言",L"Target language").c_str(),WS_CHILD|WS_VISIBLE,12,180,100,22,w,nullptr,nullptr,nullptr);
  toBox=CreateWindowW(L"COMBOBOX",nullptr,WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,110,176,180,200,w,(HMENU)2,nullptr,nullptr); for(auto s:{L"自动",L"简体中文",L"繁體中文",L"English"})SendMessageW(toBox,CB_ADDSTRING,0,(LPARAM)s);SendMessageW(toBox,CB_SETCURSEL,0,0);
  CreateWindowW(L"BUTTON",ui(L"翻译",L"翻譯",L"Translate").c_str(),WS_CHILD|WS_VISIBLE,440,176,110,30,w,(HMENU)3,nullptr,nullptr);
  resultEdit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",nullptr,WS_CHILD|WS_VISIBLE|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY,12,220,540,120,w,(HMENU)4,nullptr,nullptr); return 0;
 case WM_SIZE: MoveWindow(sourceEdit,12,38,LOWORD(l)-24,130,TRUE);MoveWindow(resultEdit,12,220,LOWORD(l)-24,HIWORD(l)-232,TRUE);return 0;
 case WM_COMMAND: if(LOWORD(p)==3)translate();return 0;
 case WM_CLOSE:DestroyWindow(w);return 0; case WM_NCDESTROY:if(windowHandle==w)windowHandle=nullptr;break; }
 return DefWindowProcW(w,m,p,l);
}
}
void showTranslation(HWND owner,const wchar_t *text) {
 if(windowHandle){ShowWindow(windowHandle,SW_SHOWNORMAL);SetForegroundWindow(windowHandle);if(text)SetWindowTextW(sourceEdit,text);return;}
 WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"BloodSnap.Translation";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);RegisterClassW(&c);
 windowHandle=CreateWindowW(c.lpszClassName,L"BloodSnap · 翻译工作区",WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,590,390,owner,nullptr,c.hInstance,nullptr); if(text)SetWindowTextW(sourceEdit,text);
}
