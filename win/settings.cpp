#define NOMINMAX
#include <windows.h>
#include <string>
void historySetEnabled(bool);
namespace { HWND win=nullptr; HWND lang=nullptr; std::wstring ui(const wchar_t*z,const wchar_t*t,const wchar_t*e){LANGID id=PRIMARYLANGID(GetUserDefaultUILanguage());return id==LANG_CHINESE_TRADITIONAL?t:id==LANG_ENGLISH?e:z;} LRESULT CALLBACK proc(HWND w,UINT m,WPARAM p,LPARAM l){switch(m){case WM_CREATE:
 CreateWindowW(L"STATIC",L"BloodSnap",WS_CHILD|WS_VISIBLE,20,18,300,28,w,nullptr,nullptr,nullptr);
 CreateWindowW(L"STATIC",ui(L"界面语言",L"介面語言",L"Interface language").c_str(),WS_CHILD|WS_VISIBLE,20,65,180,24,w,nullptr,nullptr,nullptr);
 lang=CreateWindowW(L"COMBOBOX",nullptr,WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,220,61,180,200,w,(HMENU)1,nullptr,nullptr);for(auto x:{L"简体中文",L"繁體中文",L"English"})SendMessageW(lang,CB_ADDSTRING,0,(LPARAM)x);SendMessageW(lang,CB_SETCURSEL,0,0);
 CreateWindowW(L"STATIC",ui(L"历史记录默认关闭。可在此窗口启用本次运行内记录。",L"歷史記錄預設關閉。可在此視窗啟用本次執行內記錄。",L"History is disabled by default. Enable in this window for this session.").c_str(),WS_CHILD|WS_VISIBLE,20,110,520,24,w,nullptr,nullptr,nullptr);
 CreateWindowW(L"BUTTON",ui(L"启用历史",L"啟用歷史",L"Enable history").c_str(),WS_CHILD|WS_VISIBLE,20,150,130,30,w,(HMENU)2,nullptr,nullptr);CreateWindowW(L"BUTTON",ui(L"保存",L"儲存",L"Save").c_str(),WS_CHILD|WS_VISIBLE,400,210,100,30,w,(HMENU)3,nullptr,nullptr);return 0;
 case WM_COMMAND:if(LOWORD(p)==2){historySetEnabled(true);}else if(LOWORD(p)==3)DestroyWindow(w);return 0;case WM_CLOSE:DestroyWindow(w);return 0;case WM_NCDESTROY:if(win==w)win=nullptr;break;}return DefWindowProcW(w,m,p,l);}}
void showSettings(HWND owner){if(win){ShowWindow(win,SW_SHOWNORMAL);SetForegroundWindow(win);return;}WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"BloodSnap.Settings";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);RegisterClassW(&c);win=CreateWindowW(c.lpszClassName,L"BloodSnap · 设置",WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,560,290,owner,nullptr,c.hInstance,nullptr);}
