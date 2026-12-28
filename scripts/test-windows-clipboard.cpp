// Exercise Win32 clipboard conversion without ever opening the user's clipboard.
#include "image_clipboard.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>

using namespace bloodsnap::win;

int main() {
    auto name=L"BloodSnapClipboardTest"+std::to_wstring(GetCurrentProcessId());
    auto station=CreateWindowStationW(name.c_str(),CWF_CREATE_ONLY,WINSTA_ALL_ACCESS,nullptr);
    if (!station || !SetProcessWindowStation(station)) {
        std::printf("SKIP isolated clipboard unavailable (%lu)\n",GetLastError());
        return 0;
    }
    auto desktop=CreateDesktopW(L"Test",nullptr,nullptr,0,GENERIC_ALL,nullptr);
    assert(desktop && SetThreadDesktop(desktop));
    assert(GetProcessWindowStation()==station);
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token=0;
    assert(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    HWND owner=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner);
    // Odd width exercises scanline padding. BI_RGB's high byte must not hide the image.
    constexpr int w=321,h=241;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB,0,0,0,0,0};
    void* bits=nullptr;
    auto frame=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    assert(frame && bits);
    for (int i=0;i<w*h;++i) static_cast<DWORD*>(bits)[i]=i;
    std::atomic<bool> locked=false;
    std::thread worker([&] {
        assert(SetThreadDesktop(desktop) && OpenClipboard(nullptr));
        locked=true;
        Sleep(45);
        CloseClipboard();
    });
    while (!locked) Sleep(1);
    assert(imageClipboard::write(owner,frame));
    worker.join();
    DeleteObject(frame);
    assert(!imageClipboard::write(owner,nullptr));
    assert(OpenClipboard(owner));
    auto data=GetClipboardData(CF_DIB);
    auto header=static_cast<BITMAPINFOHEADER*>(GlobalLock(data));
    assert(header && header->biWidth==w && header->biHeight==h && header->biBitCount==24 && header->biCompression==BI_RGB);
    auto pixels=reinterpret_cast<BYTE*>(header+1);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        auto p=pixels+(h-1-y)*((w*3+3)&~3)+x*3;
        assert((p[0]+(p[1]<<8)+(p[2]<<16))==y*w+x);
    }
    GlobalUnlock(data);
    BITMAP b{};
    assert(GetObjectW(GetClipboardData(CF_BITMAP),sizeof b,&b) && b.bmWidth==w && b.bmHeight==h);
    CloseClipboard();

    struct { BITMAPINFOHEADER header; DWORD masks[3]; } fx{info.bmiHeader,{0xff0000,0xff00,0xff}};
    fx.header.biCompression=BI_BITFIELDS;
    frame=CreateDIBSection(nullptr,reinterpret_cast<BITMAPINFO*>(&fx),DIB_RGB_COLORS,&bits,nullptr,0);
    assert(frame && bits);
    auto bgra=static_cast<DWORD*>(bits);
    bgra[0]=0;
    bgra[w*h-1]=0xff234567;
    assert(imageClipboard::write(owner,frame));
    DeleteObject(frame);
    assert(OpenClipboard(owner));
    auto png=GetClipboardData(RegisterClipboardFormatW(L"PNG"));
    IStream* stream=nullptr;
    assert(png && SUCCEEDED(CreateStreamOnHGlobal(png,FALSE,&stream)));
    {
        Gdiplus::Bitmap image(stream);
        Gdiplus::Color pixel;
        assert(image.GetPixel(0,0,&pixel)==Gdiplus::Ok && pixel.GetA()==0);
        assert(image.GetPixel(w-1,h-1,&pixel)==Gdiplus::Ok && pixel.GetValue()==0xff234567);
    }
    stream->Release();
    assert(GetClipboardData(CF_DIB));
    CloseClipboard();
    DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    // This short-lived process owns the private window station and desktop.
    std::puts("PASS private clipboard contention, DIB pixels, bitmap conversion and transparent PNG");
}
