#pragma once
#include "capture_effects_image.h"
#include <initializer_list>
#include <objidl.h>

namespace bloodsnap::win {
namespace imageClipboard {

// Copy the RGB pixels into a conventional bottom-up DIB. Capture bitmaps have
// an undefined high byte, which some consumers interpret as zero opacity.
inline HGLOBAL makeDib(HBITMAP bitmap) {
    BITMAP b{};
    if (!GetObjectW(bitmap,sizeof b,&b) || b.bmWidth<=0 || b.bmHeight<=0) return nullptr;
    const auto size=((3ULL*b.bmWidth+3)&~3ULL)*b.bmHeight;
    if (size>MAXDWORD) return nullptr;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),b.bmWidth,b.bmHeight,1,24,BI_RGB,DWORD(size),0,0,0,0};
    HGLOBAL mem=GlobalAlloc(GHND,sizeof(BITMAPINFOHEADER)+size);
    if (!mem) return nullptr;
    auto header=static_cast<BITMAPINFOHEADER*>(GlobalLock(mem));
    bool ok=false;
    if (header) {
        *header=info.bmiHeader;
        HDC dc=GetDC(nullptr);
        if (dc) {
            ok=GetDIBits(dc,bitmap,0,b.bmHeight,header+1,&info,DIB_RGB_COLORS)==b.bmHeight;
            ReleaseDC(nullptr,dc);
        }
        GlobalUnlock(mem);
    }
    if (ok) return mem;
    GlobalFree(mem);
    return nullptr;
}

// Preserve real transparency for rounded corners. Ordinary screenshots and
// longshots need no PNG compression on the UI thread.
inline HGLOBAL effectPng(HBITMAP bitmap) {
    auto view=captureEffects::imageView(bitmap);
    if (!view) return nullptr;
    IStream* stream=nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr,FALSE,&stream))) return nullptr;
    const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    HGLOBAL mem=nullptr;
    auto status=view->Save(stream,&png,nullptr);
    GetHGlobalFromStream(stream,&mem);
    stream->Release();
    if (status==Gdiplus::Ok) return mem;
    if (mem) GlobalFree(mem);
    return nullptr;
}

inline bool write(HWND owner,HBITMAP bitmap) {
    if (!owner) return false;
    const UINT pngFormat=RegisterClipboardFormatW(L"PNG");
    HGLOBAL png=pngFormat ? effectPng(bitmap) : nullptr;
    HGLOBAL dib=makeDib(bitmap);
    if (!dib && !png) return false;
    bool copied=false;
    // Clipboard managers briefly hold the clipboard open after other changes.
    // Prepare data first and never empty it while waiting for access.
    for (DWORD delay : {0u,8u,16u,32u,64u}) {
        if (delay) Sleep(delay);
        if (!OpenClipboard(owner)) continue;
        if (EmptyClipboard()) {
            if (png && SetClipboardData(pngFormat,png)) { png=nullptr; copied=true; }
            if (dib && SetClipboardData(CF_DIB,dib)) { dib=nullptr; copied=true; }
        }
        CloseClipboard();
        break;
    }
    if (dib) GlobalFree(dib);
    if (png) GlobalFree(png);
    return copied;
}
} // namespace imageClipboard
} // namespace bloodsnap::win
