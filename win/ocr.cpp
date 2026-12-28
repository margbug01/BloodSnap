#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "text_workspace.h"
#include <windowsx.h>
#include <roapi.h>
#include <robuffer.h>
#include <winstring.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
// MinGW aliases boolean to BYTE, duplicating the IReference<BYTE> specialization.
#ifdef __MINGW32__
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#endif
#include <windows.storage.streams.h>
#include <asyncinfo.h>
#include <wrl/client.h>

void historyRecord(const wchar_t*);
void showTranslation(HWND, const wchar_t*);

namespace BloodSnapOcr {
using Microsoft::WRL::ComPtr;
// Older MinGW lacks Imaging. Keep the first four slots before the buffer method.
using ISoftwareBitmap = IInspectable;
constexpr int BitmapPixelFormat_Bgra8 = 87;
constexpr int BitmapAlphaMode_Ignore = 2;
constexpr IID bitmapStaticsId = {0xdf0385db, 0x672f, 0x4a9d, {0x80, 0x6e, 0xc2, 0x44, 0x2f, 0x34, 0x3e, 0x86}};

struct ISoftwareBitmapStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy() = 0;
    virtual HRESULT STDMETHODCALLTYPE Convert() = 0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyWithAlphaFromBuffer(
        ABI::Windows::Storage::Streams::IBuffer*, int, int, int, int, ISoftwareBitmap**) = 0;
};

using namespace ABI::Windows::Storage::Streams;

// Matches ABI::Windows::Foundation::Rect memory layout.
struct OcrRect {
    float x;
    float y;
    float w;
    float h;
};

// MinGW lacks windows.media.ocr.h. Keep exact Windows.Media.Ocr ABI vtable order.
struct Word : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BoundingRect(OcrRect*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING*) = 0;
};
struct Words : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32, Word**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32*) = 0;
};
struct Line : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(Words**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING*) = 0;
};
struct Lines : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32, Line**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32*) = 0;
};
struct Result : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(Lines**) = 0;
};
struct Operation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(Result**) = 0;
};
struct Engine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(ISoftwareBitmap*, Operation**) = 0;
};
struct EngineStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(IInspectable**) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(IInspectable*, boolean*) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(IInspectable*, Engine**) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(Engine**) = 0;
};
} // namespace BloodSnapOcr

namespace {
namespace theme = bloodsnap::ui;
using namespace BloodSnapOcr;

using namespace bloodsnap::text;
constexpr IID engineStaticsId = {0x5bffa85a, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xd4, 0x28, 0xa8}};

struct LineBox {
    float nx = 0.0f;
    float ny = 0.0f;
    float nw = 0.0f;
    float nh = 0.0f;
    int charStart = 0;
    int charEnd = 0;
};

struct OcrOutput {
    std::wstring text;
    std::vector<LineBox> boxes;
};

void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}

template<class T, size_t N>
ComPtr<T> factory(const wchar_t (&name)[N], REFIID iid) {
    HSTRING_HEADER header;
    HSTRING id;
    check(WindowsCreateStringReference(name, N - 1, &header, &id));
    ComPtr<T> value;
    check(RoGetActivationFactory(id, iid, reinterpret_cast<void**>(value.GetAddressOf())));
    return value;
}

struct Job {
    ComPtr<Engine> engine;
    ComPtr<ISoftwareBitmap> image;
    ComPtr<Operation> operation;
    ComPtr<IAsyncInfo> info;
    UINT32 width = 0;
    UINT32 height = 0;

    void start(const BYTE* bgraPixels, UINT32 w, UINT32 h) {
        auto engines = factory<EngineStatics>(L"Windows.Media.Ocr.OcrEngine", engineStaticsId);
        check(engines->TryCreateFromUserProfileLanguages(&engine));
        if (!engine) {
            throw L"未找到可用的识字语言。请在 Windows 设置 → 时间和语言 → 语言和区域中添加目标语言，并在语言选项中安装光学字符识别（OCR）组件。";
        }
        if (!bgraPixels || w == 0 || h == 0) {
            throw L"截图无效，请重新截图。";
        }
        UINT32 limit = 0;
        check(engines->get_MaxImageDimension(&limit));
        if (w > limit || h > limit || w > UINT32_MAX / 4u / h) {
            throw L"截图超过 Windows 识字尺寸上限，请缩小选区。";
        }
        width = w;
        height = h;
        const UINT32 bytes = w * h * 4u;
        auto buffers = factory<IBufferFactory>(L"Windows.Storage.Streams.Buffer", __uuidof(IBufferFactory));
        ComPtr<IBuffer> buffer;
        check(buffers->Create(bytes, &buffer));
        check(buffer->put_Length(bytes));
        ComPtr<Windows::Storage::Streams::IBufferByteAccess> access;
        check(buffer.As(&access));
        BYTE* dst = nullptr;
        check(access->Buffer(&dst));
        std::memcpy(dst, bgraPixels, bytes);

        auto images = factory<ISoftwareBitmapStatics>(L"Windows.Graphics.Imaging.SoftwareBitmap", bitmapStaticsId);
        check(images->CreateCopyWithAlphaFromBuffer(
            buffer.Get(), BitmapPixelFormat_Bgra8, static_cast<int>(w), static_cast<int>(h),
            BitmapAlphaMode_Ignore, &image));
        check(engine->RecognizeAsync(image.Get(), &operation));
        check(operation.As(&info));
    }

    OcrOutput collect() {
        OcrOutput out;
        ComPtr<Result> result;
        check(operation->GetResults(&result));
        ComPtr<Lines> lines;
        check(result->get_Lines(&lines));
        UINT32 count = 0;
        check(lines->get_Size(&count));

        for (UINT32 i = 0; i < count; ++i) {
            if (i) out.text += L"\r\n";
            ComPtr<Line> line;
            check(lines->GetAt(i, &line));
            HSTRING value = nullptr;
            check(line->get_Text(&value));
            std::unique_ptr<std::remove_pointer_t<HSTRING>, decltype(&WindowsDeleteString)>
                release(value, WindowsDeleteString);

            const int startIdx = static_cast<int>(out.text.size());
            out.text += WindowsGetStringRawBuffer(value, nullptr);
            const int endIdx = static_cast<int>(out.text.size());

            ComPtr<Words> words;
            if (width > 0 && height > 0 && SUCCEEDED(line->get_Words(&words)) && words) {
                UINT32 wCount = 0;
                if (SUCCEEDED(words->get_Size(&wCount)) && wCount > 0) {
                    float minX = static_cast<float>(width);
                    float minY = static_cast<float>(height);
                    float maxX = 0.0f;
                    float maxY = 0.0f;
                    bool hasRect = false;
                    for (UINT32 j = 0; j < wCount; ++j) {
                        ComPtr<Word> word;
                        OcrRect wr{};
                        if (SUCCEEDED(words->GetAt(j, &word)) && word &&
                            SUCCEEDED(word->get_BoundingRect(&wr)) && wr.w > 0.0f && wr.h > 0.0f) {
                            minX = (std::min)(minX, wr.x);
                            minY = (std::min)(minY, wr.y);
                            maxX = (std::max)(maxX, wr.x + wr.w);
                            maxY = (std::max)(maxY, wr.y + wr.h);
                            hasRect = true;
                        }
                    }
                    if (hasRect && maxX > minX && maxY > minY) {
                        LineBox box;
                        box.nx = std::clamp(minX / static_cast<float>(width), 0.0f, 1.0f);
                        box.ny = std::clamp(minY / static_cast<float>(height), 0.0f, 1.0f);
                        box.nw = std::clamp((maxX - minX) / static_cast<float>(width), 0.0f, 1.0f - box.nx);
                        box.nh = std::clamp((maxY - minY) / static_cast<float>(height), 0.0f, 1.0f - box.ny);
                        box.charStart = startIdx;
                        box.charEnd = endIdx;
                        out.boxes.push_back(box);
                    }
                }
            }
        }
        return out;
    }
};

enum class Mode { Text, Translate, Formula };

struct CreatePayload {
    HBITMAP bitmap;
    Mode mode;
};

// Only convert explicit glyphs on copy. Keep the OCR text and its line offsets intact.
std::wstring latexSymbols(std::wstring_view text) {
    constexpr std::wstring_view upper = L"⁰¹²³⁴⁵⁶⁷⁸⁹⁺⁻";
    constexpr std::wstring_view lower = L"₀₁₂₃₄₅₆₇₈₉₊₋";
    static constexpr struct { wchar_t glyph; const wchar_t* command; } symbols[] = {
        {L'×', L"\\times"}, {L'÷', L"\\div"}, {L'±', L"\\pm"}, {L'⋅', L"\\cdot"},
        {L'≤', L"\\leq"}, {L'≥', L"\\geq"}, {L'≠', L"\\neq"}, {L'≈', L"\\approx"},
        {L'∞', L"\\infty"}, {L'∑', L"\\sum"}, {L'∏', L"\\prod"}, {L'∫', L"\\int"},
        {L'√', L"\\sqrt"}, {L'∂', L"\\partial"}, {L'→', L"\\rightarrow"},
        {L'π', L"\\pi"}, {L'θ', L"\\theta"}, {L'α', L"\\alpha"}, {L'β', L"\\beta"},
        {L'γ', L"\\gamma"}, {L'Δ', L"\\Delta"}, {L'λ', L"\\lambda"}, {L'σ', L"\\sigma"}
    };
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const wchar_t ch = text[i];
        const bool superscript = upper.find(ch) != upper.npos;
        if (superscript || lower.find(ch) != lower.npos) {
            const auto digits = superscript ? upper : lower;
            out += superscript ? L"^{" : L"_{";
            while (i < text.size()) {
                const auto index = digits.find(text[i]);
                if (index == digits.npos) break;
                out += L"0123456789+-"[index];
                ++i;
            }
            out += L'}';
            continue;
        }
        ++i;
        const auto symbol = std::find_if(std::begin(symbols), std::end(symbols),
                                         [ch](auto entry) { return entry.glyph == ch; });
        if (symbol == std::end(symbols)) {
            out += ch == L'−' ? L'-' : ch;
            continue;
        }
        out += symbol->command;
        // TeX would parse πr as a single command without a separator.
        if (i < text.size() && ((text[i] >= L'a' && text[i] <= L'z') ||
                                (text[i] >= L'A' && text[i] <= L'Z'))) out += L' ';
    }
    return out;
}

float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

struct Window : Workspace {
    explicit Window(Mode value) : Workspace(true), mode(value) {}
    const Mode mode;

    // Declare pixels BEFORE Gdiplus::Bitmap so Bitmap is destroyed first.
    std::vector<BYTE> imagePixels;
    int imgW = 0;
    int imgH = 0;
    std::unique_ptr<Gdiplus::Bitmap> imageBitmap;

    // OCR state
    HRESULT roInit = RoInitialize(RO_INIT_SINGLETHREADED);
    std::unique_ptr<Job> ocrJob;
    std::vector<LineBox> boxes;
    bool sourceModified = false;

    // Preview zoom/pan & selection
    bool showBoxes = true;
    bool handTool = false;
    float zoom = 1.0f;
    float panX = 0.0f;
    float panY = 0.0f;
    int hoveredBox = -1;
    int selectedBox = -1;
    bool draggingImage = false;
    bool dragMoved = false;
    POINT dragStart{};
    POINT dragPrev{};

    bool mouseTracked = false;

    ~Window() override {
        if (ocrJob && ocrJob->info) ocrJob->info->Cancel();
        ocrJob.reset();
        if (SUCCEEDED(roInit)) RoUninitialize();
    }

    void captureBitmapCopy(HBITMAP source) {
        if (!source) return;
        BITMAP bm{};
        if (!GetObjectW(source, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return;
        if (bm.bmWidth > 16384 || bm.bmHeight > 16384) return;
        const size_t total = static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4u;
        if (total > 256u * 1024u * 1024u) return;

        imagePixels.resize(total);
        BITMAPINFO bi{};
        bi.bmiHeader = {
            sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB,
            static_cast<DWORD>(total), 0, 0, 0, 0
        };
        HDC dc = GetDC(nullptr);
        int rows = 0;
        if (dc) {
            rows = GetDIBits(dc, source, 0, static_cast<UINT>(bm.bmHeight), imagePixels.data(), &bi, DIB_RGB_COLORS);
            ReleaseDC(nullptr, dc);
        }
        if (rows != bm.bmHeight) {
            imagePixels.clear();
            return;
        }
        // Screen captures often leave alpha as 0x00; force opaque alpha for GDI+ rendering.
        for (size_t i = 3; i < total; i += 4) imagePixels[i] = 0xFF;
        imgW = bm.bmWidth;
        imgH = bm.bmHeight;
        imageBitmap = std::make_unique<Gdiplus::Bitmap>(
            imgW, imgH, imgW * 4, PixelFormat32bppPARGB, imagePixels.data());
        if (imageBitmap->GetLastStatus() != Gdiplus::Ok) {
            imageBitmap.reset();
        }
    }

    Gdiplus::RectF imageFitRect() {
        Gdiplus::RectF out = theme::toRectF(rcImageCard);
        if (imgW <= 0 || imgH <= 0) return out;
        const float pad = theme::pxf(2.0f, dpi);
        const float bx = static_cast<float>(rcImageCard.left) + pad;
        const float by = static_cast<float>(rcImageCard.top) + pad;
        const float bw = (std::max)(1.0f, static_cast<float>(rcImageCard.right - rcImageCard.left) - pad * 2.0f);
        const float bh = (std::max)(1.0f, static_cast<float>(rcImageCard.bottom - rcImageCard.top) - pad * 2.0f);

        const float baseScale = (std::min)(bw / static_cast<float>(imgW), bh / static_cast<float>(imgH));
        const float dw = static_cast<float>(imgW) * baseScale * zoom;
        const float dh = static_cast<float>(imgH) * baseScale * zoom;
        const float maxPanX = (std::max)(0.0f, (dw - bw) * 0.5f);
        const float maxPanY = (std::max)(0.0f, (dh - bh) * 0.5f);
        panX = clampf(panX, -maxPanX, maxPanX);
        panY = clampf(panY, -maxPanY, maxPanY);
        out.X = bx + (bw - dw) * 0.5f + panX;
        out.Y = by + (bh - dh) * 0.5f + panY;
        out.Width = dw;
        out.Height = dh;
        return out;
    }

    Gdiplus::RectF lineBoxRect(size_t idx, const Gdiplus::RectF& fit) const {
        const auto& b = boxes[idx];
        const float padX = theme::pxf(3.0f, dpi);
        const float padY = theme::pxf(1.5f, dpi);
        return Gdiplus::RectF(
            fit.X + b.nx * fit.Width - padX,
            fit.Y + b.ny * fit.Height - padY,
            b.nw * fit.Width + padX * 2.0f,
            b.nh * fit.Height + padY * 2.0f);
    }

    void zoomBy(float factor, POINT anchor) {
        if (imgW <= 0 || imgH <= 0) return;
        if (factor <= 0.0f) {
            zoom = 1.0f;
            panX = 0.0f;
            panY = 0.0f;
        } else {
            const float pad = theme::pxf(2.0f, dpi);
            const float bx = static_cast<float>(rcImageCard.left) + pad;
            const float by = static_cast<float>(rcImageCard.top) + pad;
            const float bw = (std::max)(1.0f, static_cast<float>(rcImageCard.right - rcImageCard.left) - pad * 2.0f);
            const float bh = (std::max)(1.0f, static_cast<float>(rcImageCard.bottom - rcImageCard.top) - pad * 2.0f);
            const float cx = bx + bw * 0.5f + panX;
            const float cy = by + bh * 0.5f + panY;
            const float oldZoom = zoom;
            zoom = clampf(zoom * factor, 1.0f, 16.0f);
            panX += (static_cast<float>(anchor.x) - cx) * (1.0f - zoom / oldZoom);
            panY += (static_cast<float>(anchor.y) - cy) * (1.0f - zoom / oldZoom);
        }
        (void)imageFitRect();
        InvalidateRect(hwnd, &rcImageCard, FALSE);
    }

    int hitTestBox(POINT pt) {
        if (sourceModified || !showBoxes || boxes.empty() || !PtInRect(&rcImageCard, pt)) return -1;
        Gdiplus::RectF fit = imageFitRect();
        const float fx = static_cast<float>(pt.x);
        const float fy = static_cast<float>(pt.y);
        for (size_t i = 0; i < boxes.size(); ++i) {
            Gdiplus::RectF r = lineBoxRect(i, fit);
            if (fx >= r.X && fx <= r.X + r.Width && fy >= r.Y && fy <= r.Y + r.Height) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void selectLine(POINT point) {
        int index = hitTestBox(point);
        if (index < 0) return;
        selectedBox = index;
        SetFocus(sourceEdit);
        SendMessageW(sourceEdit, EM_SETSEL, boxes[index].charStart, boxes[index].charEnd);
        SendMessageW(sourceEdit, EM_SCROLLCARET, 0, 0);
        InvalidateRect(hwnd, &rcImageCard, FALSE);
    }

    bool imageToolEnabled(int id) const override {
        return id == CtrlToggleBoxes ? !boxes.empty() : imageBitmap != nullptr;
    }

    bool imageToolActive(int id) const override {
        return id == CtrlToggleBoxes ? showBoxes && !boxes.empty() : id == CtrlHandTool && handTool;
    }

    void sourceChanged() override {
        // A user edit invalidates the offsets returned by the OCR engine.
        sourceModified = true;
        selectedBox = hoveredBox = -1;
        InvalidateRect(hwnd, &rcImageCard, FALSE);
    }

    void startOcr() {
        boxes.clear();
        setStatus(::ui(L"正在本地识字…", L"正在本地辨識…", L"Recognizing text locally…"));
        setSource(::ui(L"正在本地识字…", L"正在本地辨識…", L"Recognizing text…"));
        SendMessageW(sourceEdit, EM_SETREADONLY, TRUE, 0);

        try {
            if (roInit != RPC_E_CHANGED_MODE) check(roInit);
            if (imagePixels.empty() || imgW <= 0 || imgH <= 0) {
                throw L"截图无效，请重新截图。";
            }
            ocrJob = std::make_unique<Job>();
            ocrJob->start(imagePixels.data(), static_cast<UINT32>(imgW), static_cast<UINT32>(imgH));
            if (!SetTimer(hwnd, kTimerOcr, 75, nullptr)) throw L"无法启动识字计时器。";
        } catch (const wchar_t* message) {
            finishOcrError(message);
        } catch (HRESULT hr) {
            wchar_t message[256];
            swprintf(message, 256,
                     L"Windows 本地识字失败（0x%08lX）。请检查系统是否支持 OCR，并在 Windows 设置 → 时间和语言中安装目标语言的识字组件。",
                     static_cast<unsigned long>(hr));
            finishOcrError(message);
        } catch (const std::bad_alloc&) {
            finishOcrError(L"内存不足，请缩小选区。");
        }
    }

    void finishOcrError(const wchar_t* message) {
        KillTimer(hwnd, kTimerOcr);
        ocrJob.reset();
        sourceReady = false;
        setSource(message);
        SendMessageW(sourceEdit, EM_SETREADONLY, TRUE, 0);
        refreshActions();
        setStatus(::ui(L"识字未完成", L"辨識未完成", L"Recognition failed"), true);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void pollOcr() {
        if (!ocrJob) return;
        try {
            AsyncStatus status = Started;
            check(ocrJob->info->get_Status(&status));
            if (status == Started) return;

            OcrOutput result = ocrJob->collect();
            KillTimer(hwnd, kTimerOcr);
            ocrJob.reset();
            sourceReady = !result.text.empty();
            boxes = std::move(result.boxes);
            sourceModified = false;

            if (sourceReady) {
                historyRecord(result.text.c_str());
                setSource(result.text.c_str());
                SendMessageW(sourceEdit, EM_SETREADONLY, FALSE, 0);
                wchar_t msg[128];
                if (!boxes.empty()) {
                    swprintf(msg, 128,
                             ::ui(L"识别完成 · 共 %zu 行", L"辨識完成 · 共 %zu 行", L"Recognized · %zu lines"),
                             boxes.size());
                } else {
                    swprintf(msg, 128, L"%ls", ::ui(L"识别完成", L"辨識完成", L"Recognition complete"));
                }
                reset();
                if (mode != Mode::Formula) setStatus(msg);
                if (mode == Mode::Translate) startTranslate(true);
            } else {
                setSource(
                    L"没有识别到文字，请尝试截取更清晰的文字区域。若缺少目标语言，请在 Windows 语言选项中安装对应的 OCR 组件。");
                SendMessageW(sourceEdit, EM_SETREADONLY, TRUE, 0);
                setStatus(::ui(L"未识别到文字", L"未辨識到文字", L"No text recognized"), false);
            }
            refreshActions();
            InvalidateRect(hwnd, nullptr, FALSE);
        } catch (const wchar_t* message) {
            finishOcrError(message);
        } catch (HRESULT hr) {
            wchar_t message[256];
            swprintf(message, 256,
                     L"Windows 本地识字失败（0x%08lX）。请检查系统是否支持 OCR，并在 Windows 设置 → 时间和语言中安装目标语言的识字组件。",
                     static_cast<unsigned long>(hr));
            finishOcrError(message);
        } catch (const std::bad_alloc&) {
            finishOcrError(L"内存不足，请缩小选区。");
        }
    }

    void syncBoxSelectionFromEdit() override {
        if (sourceModified || boxes.empty() || !sourceEdit) return;
        DWORD selStart = 0, selEnd = 0;
        SendMessageW(sourceEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        int nextSel = -1;
        if (selEnd > selStart) {
            for (size_t i = 0; i < boxes.size(); ++i) {
                if (static_cast<int>(selStart) < boxes[i].charEnd &&
                    static_cast<int>(selEnd) > boxes[i].charStart) {
                    nextSel = static_cast<int>(i);
                    break;
                }
            }
        }
        if (nextSel != selectedBox) {
            selectedBox = nextSel;
            InvalidateRect(hwnd, &rcImageCard, FALSE);
        }
    }

    void imageAction(int id) override {
        switch (id) {
        case CtrlToggleBoxes:
            showBoxes = !showBoxes;
            refreshActions();
            InvalidateRect(hwnd, &rcImageCard, FALSE);
            break;
        case CtrlHandTool:
            handTool = !handTool;
            refreshActions();
            break;
        case CtrlZoomOut: {
            POINT c{(rcImageCard.left + rcImageCard.right) / 2, (rcImageCard.top + rcImageCard.bottom) / 2};
            zoomBy(1.0f / 1.35f, c);
            break;
        }
        case CtrlFitImage: {
            POINT c{(rcImageCard.left + rcImageCard.right) / 2, (rcImageCard.top + rcImageCard.bottom) / 2};
            zoomBy(0.0f, c);
            break;
        }
        case CtrlZoomIn: {
            POINT c{(rcImageCard.left + rcImageCard.right) / 2, (rcImageCard.top + rcImageCard.bottom) / 2};
            zoomBy(1.35f, c);
            break;
        }
        case CtrlOpenStandalone: {
            std::wstring text = readText(sourceEdit);
            showTranslation(GetWindow(hwnd, GW_OWNER), text.c_str());
            break;
        }
        default:
            break;
        }
    }

    void paintImage(Gdiplus::Graphics& g) override {
        const float cardRad = theme::pxf(12.0f, dpi);
        Gdiplus::RectF imgCardF = theme::toRectF(rcImageCard);
        theme::fillRoundedRect(g, imgCardF, cardRad, theme::gpColor(theme::colors::CardBg));

        if (imageBitmap) {
            Gdiplus::GraphicsPath clipPath;
            Gdiplus::RectF innerClip = imgCardF;
            innerClip.Inflate(-1.0f, -1.0f);
            theme::roundedRectPath(clipPath, innerClip, (std::max)(2.0f, cardRad - 1.0f));
            Gdiplus::GraphicsState saved = g.Save();
            g.SetClip(&clipPath);

            Gdiplus::RectF fit = imageFitRect();
            const float scaleRatio = (imgW > 0) ? (fit.Width / static_cast<float>(imgW)) : 1.0f;
            g.SetInterpolationMode(scaleRatio >= 4.0f
                                       ? Gdiplus::InterpolationModeNearestNeighbor
                                       : Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(imageBitmap.get(), fit);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

            // Overlay OCR line bounding boxes (Workspace.png style: light-blue rounded thin frames)
            if (showBoxes && !boxes.empty()) {
                for (size_t i = 0; i < boxes.size(); ++i) {
                    Gdiplus::RectF br = lineBoxRect(i, fit);
                    const bool isSel = (static_cast<int>(i) == selectedBox);
                    const bool isHov = (static_cast<int>(i) == hoveredBox);
                    const float boxRad = theme::pxf(4.0f, dpi);
                    if (isSel || isHov) {
                        theme::fillRoundedRect(g, br, boxRad, theme::gpColor(theme::colors::Accent, isSel ? 54 : 32));
                        theme::strokeRoundedRect(g, br, boxRad, theme::gpColor(theme::colors::Accent, 235), theme::pxf(1.35f, dpi));
                    } else {
                        theme::fillRoundedRect(g, br, boxRad, theme::gpColor(theme::colors::Accent, 14));
                        theme::strokeRoundedRect(g, br, boxRad, theme::gpColor(theme::colors::Accent, 145), theme::pxf(1.1f, dpi));
                    }
                }
            }

            // Subtle zoom percentage badge when zoomed in
            if (zoom > 1.02f) {
                wchar_t zText[24];
                swprintf(zText, 24, L"%d%%", static_cast<int>(std::lround(zoom * 100.0f)));
                const float zw = theme::pxf(48.0f, dpi);
                const float zh = theme::pxf(22.0f, dpi);
                Gdiplus::RectF zr(imgCardF.X + imgCardF.Width - zw - theme::pxf(10.0f, dpi),
                                  imgCardF.Y + imgCardF.Height - zh - theme::pxf(10.0f, dpi), zw, zh);
                theme::fillRoundedRect(g, zr, zh * 0.5f, theme::colors::hudBg(200));
                theme::drawTextGdip(g, zr, zText, dpi, 11.5f, true, theme::colors::hudText(),
                                 Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
            }
            g.Restore(saved);
        }
        theme::strokeRoundedRect(g, imgCardF, cardRad, theme::gpColor(theme::colors::CardBorder), 1.0f);
    }
};

bool copyFormulaSymbols(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    bool copied = false;
    if (void* dest = GlobalLock(memory)) {
        std::memcpy(dest, text.c_str(), bytes);
        GlobalUnlock(memory);
        if (OpenClipboard(owner)) {
            copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
            CloseClipboard();
        }
    }
    if (!copied) GlobalFree(memory);
    return copied;
}

struct FormulaWindow final : Window {
    FormulaWindow() : Window(Mode::Formula) { showTransPane = false; }

    void layout(const RECT& client) override {
        Workspace::layout(client);
        SetWindowTextW(sourceLabel, ::ui(L"公式文本", L"公式文字", L"Formula text"));
        for (int id : {CtrlCollapseTrans, CtrlLangPicker, CtrlSettings}) {
            ctrlRects[id] = {};
            ShowWindow(GetDlgItem(hwnd, id), SW_HIDE);
        }
        // The two copy actions fit even at the minimum width without the language picker.
        RECT& copy = ctrlRects[CtrlCopyBottom];
        copy = ctrlRects[CtrlTranslatePrimary];
        copy.right = copy.left - theme::px(8, dpi);
        copy.left = copy.right - theme::px(112, dpi);
        SetWindowPos(GetDlgItem(hwnd, CtrlCopyBottom), nullptr, copy.left, copy.top,
                     copy.right - copy.left, copy.bottom - copy.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    bool isCtrlEnabled(int id) const override {
        switch (id) {
        case CtrlCollapseTrans:
        case CtrlOpenStandalone: // Also blocks the legacy standalone translation command.
        case CtrlLangPicker:
        case CtrlSettings: return false;
        case CtrlTranslatePrimary: return Workspace::isCtrlEnabled(CtrlCopySource);
        default: return Workspace::isCtrlEnabled(id);
        }
    }

    std::wstring caption(int id) const override {
        if (id == CtrlTranslatePrimary) return ::ui(L"复制 LaTeX", L"複製 LaTeX", L"Copy LaTeX");
        return Workspace::caption(id);
    }

    const wchar_t* ctrlTooltip(int id) const override {
        if (id == CtrlNone || id == CtrlTranslatePrimary)
            return ::ui(L"Ctrl + Enter 复制 LaTeX 符号", L"Ctrl + Enter 複製 LaTeX 符號", L"Ctrl + Enter to copy LaTeX");
        return Workspace::ctrlTooltip(id);
    }

    void showFormulaHint() {
        setStatus(::ui(L"请核对公式，LaTeX 仅转换常用符号",
                       L"請核對公式，LaTeX 僅轉換常用符號",
                       L"Check the formula. LaTeX copy converts symbols only."));
    }

    void sourceChanged() override {
        Window::sourceChanged();
        showFormulaHint();
    }

    void reset() override {
        copyFlashCtrl = CtrlNone;
        refreshActions();
        showFormulaHint();
    }

    // Both the primary button and Ctrl+Enter reach this hook in the shared workspace.
    void startTranslate(bool = false) override {
        if (!isCtrlEnabled(CtrlTranslatePrimary)) return;
        bool copied = false;
        try {
            copied = copyFormulaSymbols(hwnd, latexSymbols(readText(sourceEdit)));
        } catch (const std::bad_alloc&) {
            copied = false;
        }
        setStatus(copied ? ::ui(L"已复制公式 · 仅转换常用符号", L"已複製公式 · 僅轉換常用符號",
                                 L"Formula copied with common LaTeX symbols")
                         : ::ui(L"复制失败，请重试", L"複製失敗，請重試", L"Copy failed. Try again."), !copied);
    }
};

LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (msg == WM_GETMINMAXINFO) {
        minimumBounds(hwnd, lp, true);
        return 0;
    }

    if (msg == WM_CREATE) {
        auto* payload = static_cast<CreatePayload*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        state = payload->mode == Mode::Formula ? new (std::nothrow) FormulaWindow
                                               : new (std::nothrow) Window(payload->mode);
        if (!state) return -1;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (!state->create(hwnd)) return -1;
        try {
            state->captureBitmapCopy(payload->bitmap);
            state->startOcr();
        } catch (const std::bad_alloc&) {
            state->finishOcrError(L"内存不足，请缩小选区。");
        }
        state->refreshActions();
        return 0;
    }

    if (!state) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (PtInRect(&state->rcImageCard, pt) && state->imageBitmap) {
                if (state->draggingImage || state->handTool || state->zoom > 1.01f) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                    return TRUE;
                }
                if (state->hitTestBox(pt) >= 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (!state->mouseTracked) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            state->mouseTracked = true;
        }
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (state->draggingImage) {
            if (std::abs(pt.x - state->dragStart.x) > 3 || std::abs(pt.y - state->dragStart.y) > 3) {
                state->dragMoved = true;
            }
            state->panX += static_cast<float>(pt.x - state->dragPrev.x);
            state->panY += static_cast<float>(pt.y - state->dragPrev.y);
            state->dragPrev = pt;
            state->imageFitRect();
            InvalidateRect(hwnd, &state->rcImageCard, FALSE);
            return 0;
        }
        int nextBox = state->hitTestBox(pt);
        if (nextBox != state->hoveredBox) {
            state->hoveredBox = nextBox;
            InvalidateRect(hwnd, &state->rcImageCard, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        state->mouseTracked = false;
        if (state->hoveredBox != -1) {
            state->hoveredBox = -1;
            InvalidateRect(hwnd, &state->rcImageCard, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (PtInRect(&state->rcImageCard, pt) && state->imageBitmap) {
            bool canPan = state->handTool || state->zoom > 1.01f || (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (canPan) {
                state->draggingImage = true;
                state->dragMoved = false;
                state->dragStart = pt;
                state->dragPrev = pt;
                SetCapture(hwnd);
                return 0;
            }
            state->selectLine(pt);
            return 0;
        }
        break;
    }
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (state->draggingImage) {
            ReleaseCapture();
            state->draggingImage = false;
            if (!state->dragMoved) state->selectLine(pt);
            return 0;
        }
        break;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (PtInRect(&state->rcImageCard, pt) && state->imageBitmap) {
            state->zoomBy(0.0f, pt);
            return 0;
        }
        break;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        if (PtInRect(&state->rcImageCard, pt) && state->imageBitmap) {
            short delta = GET_WHEEL_DELTA_WPARAM(wp);
            state->zoomBy(delta > 0 ? 1.2f : (1.0f / 1.2f), pt);
            return 0;
        }
        break;
    }
    case WM_CAPTURECHANGED:
        state->draggingImage = false;
        return 0;
    case WM_TIMER:
        if (wp == kTimerOcr) {
            state->pollOcr();
            return 0;
        }
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete state;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return state->dispatch(msg, wp, lp);
}

void openWorkspace(HWND owner, HBITMAP cropped, Mode mode) {
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"BloodSnap.Ocr";
    wc.lpfnWndProc = procedure;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = theme::whiteBrush();

    HWND window = nullptr;
    if (cropped && (RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)) {
        RECT bounds = initialBounds(owner, true);
        CreatePayload payload{cropped, mode};
        window = CreateWindowW(
            wc.lpszClassName,
            mode == Mode::Formula
                ? ::ui(L"BloodSnap · 识别公式文本", L"BloodSnap · 辨識公式文字", L"BloodSnap · Formula text")
                : ::ui(L"BloodSnap · 本地识字", L"BloodSnap · 本地辨識", L"BloodSnap · Local OCR"),
            windowStyle | WS_VISIBLE,
            bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
            owner, nullptr, wc.hInstance, &payload);
    }
    if (!window) {
        MessageBoxW(owner, L"无法打开识字窗口。", L"BloodSnap", MB_ICONERROR);
    } else {
        SetForegroundWindow(window);
    }
}
} // namespace

void showOcr(HWND owner, HBITMAP cropped, bool translate) {
    openWorkspace(owner, cropped, translate ? Mode::Translate : Mode::Text);
}

void showFormula(HWND owner, HBITMAP cropped) {
    openWorkspace(owner, cropped, Mode::Formula);
}
