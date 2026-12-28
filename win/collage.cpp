#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <memory>
#include <vector>
#include <cmath>
#include <string>

bool saveImage(HWND,HBITMAP);
namespace {
struct Picture {
    HBITMAP image;
    int w,h;
    ~Picture(){ DeleteObject(image); }
};
HWND win=nullptr;
std::vector<std::unique_ptr<Picture>> items;
int selected=0;
long long total() {
    long long sum=0;
    for(auto& item:items) sum+=1LL*item->w*item->h;
    return sum;
}
bool accept(int w,int h) {
    return items.size()<16 && w>0 && h>0 && w<=16384 && h<=16384 && total()+1LL*w*h<=32000000;
}
void update() {
    HWND list=GetDlgItem(win,1);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    for(auto& p:items) {
        auto text=std::to_wstring(p->w)+L" × "+std::to_wstring(p->h);
        SendMessageW(list,LB_ADDSTRING,0,LPARAM(text.c_str()));
    }
    selected=std::clamp(selected,0,std::max(0,int(items.size())-1));
    SendMessageW(list,LB_SETCURSEL,selected,0);
    InvalidateRect(win,nullptr,TRUE);
}
void importFile(const wchar_t* path) {
    Gdiplus::Bitmap bitmap(path);
    int w=bitmap.GetWidth(),h=bitmap.GetHeight(); HBITMAP image=nullptr;
    if(!accept(w,h) || bitmap.GetHBITMAP(Gdiplus::Color::White,&image)!=Gdiplus::Ok) {
        MessageBoxW(win,L"图片无效或超过 16 张、3200 万像素的限制。",L"BloodSnap",MB_ICONWARNING); return;
    }
    items.emplace_back(new Picture{image,w,h});
}
struct Layout {
    int w=0,h=0;
    std::vector<POINT> positions;
    explicit Layout(HWND window) {
        int mode=int(SendDlgItemMessageW(window,2,CB_GETCURSEL,0,0));
        int columns=mode==0?int(items.size()):mode==1?1:mode==2?2:int(std::ceil(std::sqrt(items.size())));
        int x=0,y=0;
        for(int i=0;i<int(items.size());++i) {
            if(i%columns==0) { x=0; y=h; }
            positions.push_back({x,y});
            x+=items[i]->w; w=std::max(w,x); h=std::max(h,y+items[i]->h);
        }
    }
    bool draw(HDC dc,int left,int top,double scale) {
        HDC src=CreateCompatibleDC(dc);
        if(!src) return false;
        SetStretchBltMode(dc,HALFTONE);
        bool ok=true;
        for(size_t i=0;i<items.size();++i) {
            auto& p=items[i]; auto old=SelectObject(src,p->image);
            if(!old || !StretchBlt(dc,left+int(positions[i].x*scale),top+int(positions[i].y*scale),
                std::max(1,int(p->w*scale)),std::max(1,int(p->h*scale)),src,0,0,p->w,p->h,SRCCOPY)) ok=false;
            SelectObject(src,old);
        }
        DeleteDC(src); return ok;
    }
};
bool exportImage() {
    Layout layout(win);
    if(!layout.w || layout.w>16384 || layout.h>16384 || 1LL*layout.w*layout.h>32000000) return false;
    HDC dc=GetDC(win), target=CreateCompatibleDC(dc);
    HBITMAP output=CreateCompatibleBitmap(dc,layout.w,layout.h); ReleaseDC(win,dc);
    auto old=SelectObject(target,output);
    bool ok=old && PatBlt(target,0,0,layout.w,layout.h,WHITENESS) && layout.draw(target,0,0,1);
    SelectObject(target,old); DeleteDC(target);
    ok=ok && saveImage(win,output); DeleteObject(output); return ok;
}
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: {
        DragAcceptFiles(w,TRUE);
        CreateWindowW(L"LISTBOX",nullptr,WS_VISIBLE|WS_CHILD|WS_BORDER|WS_VSCROLL|LBS_NOTIFY,10,50,154,288,w,(HMENU)1,nullptr,nullptr);
        HWND box=CreateWindowW(L"COMBOBOX",nullptr,WS_VISIBLE|WS_CHILD|CBS_DROPDOWNLIST,10,10,154,180,w,(HMENU)2,nullptr,nullptr);
        for(auto s:{L"横排",L"竖排",L"双列",L"网格"}) SendMessageW(box,CB_ADDSTRING,0,LPARAM(s));
        SendMessageW(box,CB_SETCURSEL,0,0);
        int i=0;
        for(auto s:{L"添加图片",L"上移",L"下移",L"移除",L"清空",L"导出 PNG"}) {
            CreateWindowW(L"BUTTON",s,WS_VISIBLE|WS_CHILD,174+i*94,8,90,30,w,HMENU(INT_PTR(i+3)),nullptr,nullptr); ++i;
        }
        return 0;
    }
    case WM_DROPFILES: {
        auto drop=HDROP(wp); UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);
        for(UINT i=0;i<count && items.size()<16;++i) {
            wchar_t path[MAX_PATH]{};
            if(DragQueryFileW(drop,i,path,MAX_PATH)) importFile(path);
        }
        DragFinish(drop); update(); return 0;
    }
    case WM_COMMAND: {
        int id=LOWORD(wp);
        if(id==1) selected=int(SendDlgItemMessageW(w,1,LB_GETCURSEL,0,0));
        if(id==3) {
            wchar_t paths[8192]{};
            OPENFILENAMEW dialog{}; dialog.lStructSize=sizeof dialog; dialog.hwndOwner=w;
            dialog.lpstrFilter=L"图片\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0"; dialog.lpstrFile=paths; dialog.nMaxFile=8192;
            dialog.Flags=OFN_ALLOWMULTISELECT|OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetOpenFileNameW(&dialog)) {
                auto file=paths+wcslen(paths)+1;
                if(!*file) importFile(paths);
                else while(*file && items.size()<16) { importFile((std::wstring(paths)+L"\\"+file).c_str()); file+=wcslen(file)+1; }
            }
        }
        if(selected>=0 && selected<int(items.size())) {
            int dest=selected+(id==4?-1:1);
            if((id==4 || id==5) && dest>=0 && dest<int(items.size())) { std::swap(items[selected],items[dest]); selected=dest; }
            if(id==6) items.erase(items.begin()+selected);
        }
        if(id==7) items.clear();
        if(id==8 && !exportImage()) MessageBoxW(w,L"请检查图片、保存路径和输出尺寸（单边 ≤ 16384，最多 3200 万像素）。",L"BloodSnap",MB_ICONWARNING);
        if(id!=1) update();
        return 0;
    }
    case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={770,400}; return 0;
    case WM_SIZE: InvalidateRect(w,nullptr,TRUE); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(w,&ps); RECT r{}; GetClientRect(w,&r);
        if(items.empty()) DrawTextW(dc,L"拖入 PNG、JPEG 或从暂存架添加图片",-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        else { Layout layout(w); layout.draw(dc,176,50,std::min((r.right-190.)/layout.w,(r.bottom-66.)/layout.h)); }
        EndPaint(w,&ps); return 0;
    }
    case WM_NCDESTROY: win=nullptr; items.clear(); selected=0; break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
bool addCollage(HBITMAP image) {
    BITMAP b{};
    if(!win || !GetObjectW(image,sizeof b,&b) || !accept(b.bmWidth,b.bmHeight)) return false;
    auto copy=static_cast<HBITMAP>(CopyImage(image,IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION));
    if(!copy) return false;
    items.emplace_back(new Picture{copy,b.bmWidth,b.bmHeight}); update(); return true;
}
void showCollage(HWND owner) {
    if(!win) {
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr); c.lpszClassName=L"BloodSnap.Collage";
        c.hCursor=LoadCursorW(nullptr,IDC_ARROW); c.hbrBackground=GetSysColorBrush(COLOR_WINDOW); RegisterClassW(&c);
        win=CreateWindowW(c.lpszClassName,L"BloodSnap · 拼图工作室",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,900,500,owner,nullptr,c.hInstance,nullptr);
    }
    ShowWindow(win,SW_SHOWNORMAL); SetForegroundWindow(win);
}
