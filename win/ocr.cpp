#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <roapi.h>
#include <robuffer.h>
#include <winstring.h>
#include <algorithm>
#include <cstdint>
// MinGW aliases boolean to BYTE, duplicating the IReference<BYTE> specialization.
#ifdef __MINGW32__
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#endif
#include <windows.storage.streams.h>
#include <asyncinfo.h>
#include <wrl/client.h>
#include <memory>
#include <string>

void historyRecord(const wchar_t*);
void showTranslation(HWND,const wchar_t*);
namespace BloodSnapOcr {
using Microsoft::WRL::ComPtr;
// Older MinGW lacks Imaging. Keep the first four slots before the buffer method.
using ISoftwareBitmap = IInspectable;
constexpr int BitmapPixelFormat_Bgra8=87, BitmapAlphaMode_Ignore=2;
constexpr IID bitmapStaticsId={0xdf0385db,0x672f,0x4a9d,{0x80,0x6e,0xc2,0x44,0x2f,0x34,0x3e,0x86}};
struct ISoftwareBitmapStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy()=0;
    virtual HRESULT STDMETHODCALLTYPE Convert()=0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha()=0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer()=0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyWithAlphaFromBuffer(ABI::Windows::Storage::Streams::IBuffer*,int,int,int,int,ISoftwareBitmap**)=0;
};
using namespace ABI::Windows::Storage::Streams;

// MinGW lacks windows.media.ocr.h. Keep the Windows.Media.Ocr ABI order,
// including slots for methods we don't call.
struct Line : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(IInspectable**) = 0;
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
}

namespace {
using namespace BloodSnapOcr;
constexpr IID engineStaticsId = {0x5bffa85a, 0x3384, 0x3540, {0x99,0x40,0x69,0x91,0x20,0xd4,0x28,0xa8}};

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

    void start(HBITMAP source) {
        auto engines = factory<EngineStatics>(L"Windows.Media.Ocr.OcrEngine", engineStaticsId);
        check(engines->TryCreateFromUserProfileLanguages(&engine));
        if (!engine) throw L"未找到可用的识字语言。请在 Windows 设置 → 时间和语言 → 语言和区域中添加目标语言，并在语言选项中安装光学字符识别（OCR）组件。";
        BITMAP bm{};
        if (!GetObjectW(source, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0)
            throw L"截图无效，请重新截图。";
        UINT32 limit;
        check(engines->get_MaxImageDimension(&limit));
        const UINT32 w = bm.bmWidth, h = bm.bmHeight;
        if (w > limit || h > limit || w > UINT32_MAX / 4 / h)
            throw L"截图超过 Windows 识字尺寸上限，请缩小选区。";
        const UINT32 bytes = w * h * 4;
        auto buffers = factory<IBufferFactory>(L"Windows.Storage.Streams.Buffer", __uuidof(IBufferFactory));
        ComPtr<IBuffer> buffer;
        check(buffers->Create(bytes, &buffer));
        check(buffer->put_Length(bytes));
        ComPtr<Windows::Storage::Streams::IBufferByteAccess> access;
        check(buffer.As(&access));
        BYTE* pixels;
        check(access->Buffer(&pixels));
        BITMAPINFO bitmap{};
        bitmap.bmiHeader = {sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB, bytes, 0, 0, 0, 0};
        HDC dc = GetDC(nullptr);
        if (!dc) throw L"无法读取截图。";
        int rows = GetDIBits(dc, source, 0, h, pixels, &bitmap, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        if (rows != bm.bmHeight) throw L"无法读取完整截图。";
        auto images = factory<ISoftwareBitmapStatics>(L"Windows.Graphics.Imaging.SoftwareBitmap", bitmapStaticsId);
        check(images->CreateCopyWithAlphaFromBuffer(buffer.Get(), BitmapPixelFormat_Bgra8, w, h, BitmapAlphaMode_Ignore, &image));
        check(engine->RecognizeAsync(image.Get(), &operation));
        check(operation.As(&info));
    }

    std::wstring text() {
        ComPtr<Result> result;
        check(operation->GetResults(&result));
        ComPtr<Lines> lines;
        check(result->get_Lines(&lines));
        UINT32 count;
        check(lines->get_Size(&count));
        std::wstring output;
        for (UINT32 i = 0; i < count; ++i) {
            if (i) output += L"\r\n";
            ComPtr<Line> line;
            check(lines->GetAt(i, &line));
            HSTRING value = nullptr;
            check(line->get_Text(&value));
            std::unique_ptr<std::remove_pointer_t<HSTRING>, decltype(&WindowsDeleteString)> release(value, WindowsDeleteString);
            output += WindowsGetStringRawBuffer(value, nullptr);
        }
        return output;
    }
};

struct Window {
    HWND edit{}, copy{}, translate{};
    bool openTranslation=false;
    HRESULT initialized = RoInitialize(RO_INIT_SINGLETHREADED);
    std::unique_ptr<Job> job;
    ~Window() {
        if (job && job->info) job->info->Cancel();
        job.reset();
        if (SUCCEEDED(initialized)) RoUninitialize();
    }

    void update(HWND hwnd, HBITMAP source) {
        bool recognized = false;
        try {
            if (source) {
                if (initialized != RPC_E_CHANGED_MODE) check(initialized);
                job = std::make_unique<Job>();
                job->start(source);
                if (!SetTimer(hwnd, 1, 75, nullptr)) throw L"无法启动识字计时器。";
                return;
            }
            if (!job) return;
            AsyncStatus status;
            check(job->info->get_Status(&status));
            if (status == Started) return;
            auto text = job->text();
            recognized = !text.empty();
            if (recognized) {
                historyRecord(text.c_str());
                if (openTranslation) {
                    showTranslation(GetWindow(hwnd,GW_OWNER),text.c_str());
                    PostMessageW(hwnd,WM_CLOSE,0,0);
                }
            }
            SetWindowTextW(edit, recognized ? text.c_str() : L"没有识别到文字，请尝试截取更清晰的文字区域。若缺少目标语言，请在 Windows 语言选项中安装对应的 OCR 组件。");
        } catch (const wchar_t* message) {
            SetWindowTextW(edit, message);
        } catch (HRESULT hr) {
            wchar_t message[256];
            swprintf(message, 256, L"Windows 本地识字失败（0x%08lX）。请检查系统是否支持 OCR，并在 Windows 设置 → 时间和语言中安装目标语言的识字组件。", static_cast<unsigned long>(hr));
            SetWindowTextW(edit, message);
        } catch (const std::bad_alloc&) {
            SetWindowTextW(edit, L"内存不足，请缩小选区。");
        }
        KillTimer(hwnd, 1);
        job.reset();
        SendMessageW(edit, EM_SETREADONLY, !recognized, 0);
        EnableWindow(copy, recognized);
        EnableWindow(translate, recognized);
    }
};

LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto state = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        state = new(std::nothrow) Window;
        if (!state) return -1;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        auto instance = GetModuleHandleW(nullptr);
        state->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"正在本地识字…", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY, 0,0,0,0, hwnd, nullptr, instance, nullptr);
        state->copy = CreateWindowW(L"BUTTON", L"复制全部", WS_CHILD | WS_VISIBLE | WS_DISABLED, 0,0,0,0, hwnd, reinterpret_cast<HMENU>(1), instance, nullptr);
        state->translate = CreateWindowW(L"BUTTON", L"翻译…", WS_CHILD | WS_VISIBLE | WS_DISABLED, 0,0,0,0, hwnd, reinterpret_cast<HMENU>(2), instance, nullptr);
        if (!state->edit || !state->copy || !state->translate) return -1;
        for (HWND control : {state->edit, state->copy, state->translate})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        SendMessageW(state->edit, EM_SETLIMITTEXT, 0, 0);
        state->update(hwnd, static_cast<HBITMAP>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return 0;
    }
    if (state) switch (msg) {
    case WM_SIZE:
        MoveWindow(state->edit, 10, 10, std::max(0, LOWORD(lp)-20), std::max(0, HIWORD(lp)-60), TRUE);
        MoveWindow(state->translate, 10, std::max(0, HIWORD(lp)-40), 100, 30, TRUE);
        MoveWindow(state->copy, std::max(0, LOWORD(lp)-110), std::max(0, HIWORD(lp)-40), 100, 30, TRUE);
        return 0;
    case WM_SETFOCUS:
        SetFocus(state->edit);
        return 0;
    case WM_TIMER:
        if (wp == 1) state->update(hwnd, nullptr);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp)==2 && HIWORD(wp)==BN_CLICKED) {
            std::wstring text(GetWindowTextLengthW(state->edit)+1,0);
            GetWindowTextW(state->edit,text.data(),int(text.size()));
            showTranslation(GetWindow(hwnd,GW_OWNER),text.c_str());
        } else if (LOWORD(wp) == 1 && HIWORD(wp) == BN_CLICKED) {
            SetFocus(state->edit);
            SendMessageW(state->edit, EM_SETSEL, 0, -1);
            SendMessageW(state->edit, WM_COPY, 0, 0);
        }
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete state;
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

void showOcr(HWND owner, HBITMAP cropped, bool translate) {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"BloodSnap.Ocr";
    wc.lpfnWndProc = procedure;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    HWND window=nullptr;
    if (cropped && (RegisterClassW(&wc) || GetLastError()==ERROR_CLASS_ALREADY_EXISTS))
        window=CreateWindowW(wc.lpszClassName, L"BloodSnap · 本地识字", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
                       CW_USEDEFAULT, CW_USEDEFAULT, 600, 420, owner, nullptr, wc.hInstance, cropped);
    if (window) reinterpret_cast<Window*>(GetWindowLongPtrW(window,GWLP_USERDATA))->openTranslation=translate;
    else
        MessageBoxW(owner, L"无法打开识字窗口。", L"BloodSnap", MB_ICONERROR);
}
