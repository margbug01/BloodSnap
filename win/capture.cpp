#define NOMINMAX
#include "media.h"
#include <gdiplus.h>
#include <algorithm>
#include <cwctype>

namespace bloodsnap::win {
namespace {
struct GdiToken { ULONG_PTR value{}; GdiToken() { Gdiplus::GdiplusStartupInput i; Gdiplus::GdiplusStartup(&value,&i,nullptr); } ~GdiToken(){ if(value) Gdiplus::GdiplusShutdown(value); } };
GdiToken& gdip() { static GdiToken token; return token; }
int encoder(const wchar_t* path, CLSID* id) {
    std::wstring p(path ? path : L""); std::transform(p.begin(),p.end(),p.begin(),[](wchar_t c){return (wchar_t)towlower(c);});
    auto suffix=[&](const wchar_t* s){ size_t n=wcslen(s); return p.size()>=n && p.compare(p.size()-n,n,s)==0; };
    const wchar_t* mime = suffix(L".jpg") || suffix(L".jpeg") ? L"image/jpeg" : L"image/png";
    UINT n=0, bytes=0; Gdiplus::GetImageEncodersSize(&n,&bytes); if(!bytes) return 0;
    std::vector<BYTE> buf(bytes); auto info=reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data()); Gdiplus::GetImageEncoders(n,bytes,info);
    for(UINT i=0;i<n;i++) {
        if(wcscmp(info[i].MimeType,mime)==0){*id=info[i].Clsid; return 1;}
    }
    return 0;
}
}
HBITMAP capture(const RECT& r) {
    const int w=r.right-r.left,h=r.bottom-r.top;
    if(w<1 || h<1 || w>32768 || h>32768 || (long long)w*h>128000000) return nullptr;
    HDC src=GetDC(nullptr), dst=src?CreateCompatibleDC(src):nullptr;
    HBITMAP out=nullptr;
    if(!src || !dst) {
        if(dst) DeleteDC(dst);
        if(src) ReleaseDC(nullptr,src);
        return nullptr;
    }
    BITMAPINFO bi{}; bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=w; bi.bmiHeader.biHeight=-h; bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr; DeleteObject(out); out=CreateDIBSection(src,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    HGDIOBJ old=out?SelectObject(dst,out):nullptr;
    bool ok=old && BitBlt(dst,0,0,w,h,src,r.left,r.top,SRCCOPY|CAPTUREBLT);
    if(old) SelectObject(dst,old);
    DeleteDC(dst);
    ReleaseDC(nullptr,src);
    if(!ok){DeleteObject(out); return nullptr;}
    return out;
}
HBITMAP capture_screen() { RECT r{GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),0,0}; r.right=r.left+GetSystemMetrics(SM_CXVIRTUALSCREEN); r.bottom=r.top+GetSystemMetrics(SM_CYVIRTUALSCREEN); return capture(r); }
HBITMAP capture_region(const RECT& r) { return capture(r); }
bool export_image(HBITMAP bitmap,const wchar_t* path,int quality) {
    if(!bitmap || !path || !*path) return false;
    (void)gdip();
    CLSID id{};
    if(!encoder(path,&id)) return false;
    Gdiplus::Bitmap image(bitmap,nullptr);
    if(image.GetLastStatus()!=Gdiplus::Ok) return false;
    Gdiplus::EncoderParameters params{}; ULONG q=(ULONG)std::clamp(quality,1,100); params.Count=1; params.Parameter[0]={Gdiplus::EncoderQuality,Gdiplus::EncoderParameterValueTypeLong,1,&q};
    std::wstring p(path); auto suffix=[&](const wchar_t* s){size_t n=wcslen(s);return p.size()>=n&&p.compare(p.size()-n,n,s)==0;}; bool jpg=suffix(L".jpg")||suffix(L".jpeg"); return image.Save(path,&id,jpg?&params:nullptr)==Gdiplus::Ok;
}
} // namespace bloodsnap::win
