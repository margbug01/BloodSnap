#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <algorithm>

namespace {
struct Entry { std::wstring text; bool favorite=false; };
std::vector<Entry> entries;
bool enabled=false;
HWND listWindow=nullptr;
void refresh() {
    if (!listWindow) return;
    HWND list=GetDlgItem(listWindow,1); SendMessageW(list,LB_RESETCONTENT,0,0);
    for (const auto &e:entries) {
        std::wstring line=(e.favorite?L"★ ":L"") + e.text;
        SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(line.c_str()));
    }
}
LRESULT CALLBACK proc(HWND w,UINT m,WPARAM p,LPARAM l) {
    switch(m) {
    case WM_CREATE: {
        CreateWindowW(L"STATIC",L"历史记录默认关闭。开启后仅保存本次运行内的识字文本。",WS_CHILD|WS_VISIBLE,12,12,500,24,w,nullptr,nullptr,nullptr);
        CreateWindowW(L"LISTBOX",nullptr,WS_CHILD|WS_VISIBLE|WS_VSCROLL|LBS_NOTIFY|WS_BORDER,12,44,560,260,w,(HMENU)1,nullptr,nullptr);
        CreateWindowW(L"BUTTON",L"收藏/取消收藏",WS_CHILD|WS_VISIBLE,12,314,130,30,w,(HMENU)2,nullptr,nullptr);
        CreateWindowW(L"BUTTON",L"清空",WS_CHILD|WS_VISIBLE,152,314,90,30,w,(HMENU)3,nullptr,nullptr);
        refresh(); return 0;
    }
    case WM_SIZE: {
        HWND list=GetDlgItem(w,1); if(list) MoveWindow(list,12,44,LOWORD(l)-24,HIWORD(l)-92,TRUE); return 0;
    }
    case WM_COMMAND:
        if (LOWORD(p)==2) { int i=(int)SendMessageW(GetDlgItem(w,1),LB_GETCURSEL,0,0); if(i>=0&&i<(int)entries.size()){entries[i].favorite=!entries[i].favorite;refresh();} }
        else if(LOWORD(p)==3){entries.clear();refresh();}
        return 0;
    case WM_CLOSE: DestroyWindow(w); return 0;
    case WM_NCDESTROY: if(listWindow==w) listWindow=nullptr; break;
    }
    return DefWindowProcW(w,m,p,l);
}
}
void historyRecord(const wchar_t *text) { if(enabled && text && *text) entries.insert(entries.begin(),Entry{text,false}); }
void historySetEnabled(bool value) { enabled=value; if(!enabled) entries.clear(); }
void showHistory(HWND owner) {
    if(listWindow){ShowWindow(listWindow,SW_SHOWNORMAL);SetForegroundWindow(listWindow);return;}
    WNDCLASSW c{}; c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"BloodSnap.History";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);
    RegisterClassW(&c); listWindow=CreateWindowW(c.lpszClassName,L"BloodSnap · 历史",WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,610,400,owner,nullptr,c.hInstance,nullptr);
}
