#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <gdiplus.h>
#include <memory>

namespace captureEffects {

// compose() uses explicit RGB masks on a top-down DIB, unlike the editor's
// DDBs and BI_RGB screenshots whose high byte is undefined. FromHBITMAP
// discards alpha. Borrow the original straight BGRA buffer for preview/PNG;
// the caller must keep the HBITMAP alive for the lifetime of this view.
inline std::unique_ptr<Gdiplus::Bitmap> imageView(HBITMAP bitmap) {
    DIBSECTION dib{};
    const auto& b = dib.dsBm;
    if (!bitmap || GetObjectW(bitmap, sizeof(dib), &dib) != sizeof(dib) ||
        !b.bmBits || b.bmBitsPixel != 32 || dib.dsBmih.biCompression != BI_BITFIELDS ||
        dib.dsBitfields[0] != 0xff0000 || dib.dsBitfields[1] != 0xff00 || dib.dsBitfields[2] != 0xff)
        return {};
    auto view = std::make_unique<Gdiplus::Bitmap>(b.bmWidth, b.bmHeight, b.bmWidthBytes,
                                                 PixelFormat32bppARGB, static_cast<BYTE*>(b.bmBits));
    if (view->GetLastStatus() != Gdiplus::Ok) return {};
    return view;
}

} // namespace captureEffects
