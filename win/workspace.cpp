#define NOMINMAX
#include <windows.h>
#include <memory>
#include <vector>
#include <string>
#include <algorithm>

bool restoreImage(HBITMAP,bool);
bool saveImage(HWND,HBITMAP);
void showCollage(HWND);
bool addCollage(HBITMAP);
namespace {
struct Item {
    HBITMAP image;
    LONG w,h;
    ~Item(){ DeleteObject(image); }
};
std::vector<std::unique_ptr<Item>> items;
HWND shelf=nullptr;
void refresh() {
    if(!shelf) return;
    HWND list=GetDlgItem(shelf,1);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    for(auto& item:items) {
        auto text=std::to_wstring(item->w)+L" × "+std::to_wstring(item->h);
        SendMessageW(list,LB_ADDSTRING,0,LPARAM(text.c_str()));
    }
    SendMessageW(list,LB_SETSEL,TRUE,0);
    InvalidateRect(shelf,nullptr,TRUE);
}
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    HWND list=GetDlgItem(w,1);
    int index=list ? int(SendMessageW(list,LB_GETCARETINDEX,0,0)) : -1;
    Item* selected=index>=0 && index<int(items.size()) ? items[index].get() : nullptr;
    switch(msg) {
    case WM_CREATE: {
        CreateWindowW(L"LISTBOX",nullptr,WS_VISIBLE|WS_CHILD|WS_BORDER|WS_VSCROLL|LBS_EXTENDEDSEL|LBS_NOTIFY,10,12,154,254,w,(HMENU)1,nullptr,nullptr);
        int i=0;
        for(auto text:{L"复制",L"贴图",L"保存",L"加入拼图",L"清空"}) {
            CreateWindowW(L"BUTTON",text,WS_VISIBLE|WS_CHILD,10+i*112,278,105,30,w,HMENU(INT_PTR(i+2)),nullptr,nullptr); ++i;
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(w,&ps);
        if(selected) {
            HDC src=CreateCompatibleDC(dc); auto old=SelectObject(src,selected->image);
            double scale=std::min(380./selected->w,250./selected->h);
            SetStretchBltMode(dc,HALFTONE);
            StretchBlt(dc,178,12,std::max(1,int(selected->w*scale)),std::max(1,int(selected->h*scale)),src,0,0,selected->w,selected->h,SRCCOPY);
            SelectObject(src,old); DeleteDC(src);
        } else TextOutW(dc,180,30,L"复制截图后会在这里暂存",11);
        EndPaint(w,&ps); return 0;
    }
    case WM_COMMAND: {
        int id=LOWORD(wp);
        if(id==1 && HIWORD(wp)==LBN_DBLCLK) id=2;
        bool ok=true;
        if(id==6) { items.clear(); refresh(); }
        else if(id==5) {
            showCollage(GetWindow(w,GW_OWNER));
            for(int i=0;i<int(items.size());++i) if(SendMessageW(list,LB_GETSEL,i,0)>0 && !addCollage(items[i]->image)) { ok=false; break; }
        } else if(selected && id==4) ok=saveImage(w,selected->image);
        else if(selected && (id==2 || id==3)) ok=restoreImage(selected->image,id==3);
        if(!ok) MessageBoxW(w,L"操作失败，请检查图片数量、尺寸或保存路径。",L"BloodSnap",MB_ICONWARNING);
        InvalidateRect(w,nullptr,TRUE); return 0;
    }
    case WM_NCDESTROY: shelf=nullptr; break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
void rememberImage(HBITMAP image) {
    BITMAP b{};
    if(!GetObjectW(image,sizeof b,&b)) return;
    long long area=1LL*b.bmWidth*b.bmHeight;
    if(area>64000000) return;
    auto copy=static_cast<HBITMAP>(CopyImage(image,IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION));
    if(!copy) return;
    for(auto& item:items) area+=1LL*item->w*item->h;
    while(area>64000000 || items.size()>=40) {
        area-=1LL*items.back()->w*items.back()->h;
        items.pop_back();
    }
    items.insert(items.begin(),std::unique_ptr<Item>(new Item{copy,b.bmWidth,b.bmHeight})); refresh();
}
void showShelf(HWND owner) {
    if(!shelf) {
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr); c.lpszClassName=L"BloodSnap.Shelf";
        c.hCursor=LoadCursorW(nullptr,IDC_ARROW); c.hbrBackground=GetSysColorBrush(COLOR_WINDOW); RegisterClassW(&c);
        shelf=CreateWindowW(c.lpszClassName,L"BloodSnap · 暂存架（Ctrl 多选）",WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,600,370,owner,nullptr,c.hInstance,nullptr);
        refresh();
    }
    ShowWindow(shelf,SW_SHOWNORMAL); SetForegroundWindow(shelf);
}
