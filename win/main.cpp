#define NOMINMAX
#include "service.h"
#include "ui_theme.h"
#include "shortcut_recorder.h"
#include "editor_actions.h"
#include "editor_menu.h"
#include "preferences.h"
#include "shell_launch.h"
#include "tray_icon.h"
#include "media.h"
#include "image_clipboard.h"
#include "updater.h"
#include "version.h"
#include "../stitch/session.h"
#include "../ui/annotation_geometry.h"
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

void showFormula(HWND, HBITMAP);
void showOcr(HWND, HBITMAP, bool);
bool runCapture(HWND, RECT, bool, bool);
void showShelf(HWND);
void rememberImage(HBITMAP);
void showHistory(HWND);
void showTranslation(HWND, const wchar_t*);
void showCollage(HWND);
void showSettings(HWND);
bool renderEditorPreview(HDC, int);
bool renderSelectionPreview(HDC, int, int);
template<int stage> static bool renderSelection(HDC dc, int dpi) {
    return renderSelectionPreview(dc, dpi, stage);
}
template<int stage> static bool renderLive(HDC dc, int dpi) {
    return bloodsnap::win::renderLivePreview(dc, dpi, stage);
}
bool renderWorkspacePreview(HDC, int);
bool renderSettingsPreview(HDC, int, int);
template<int page> static bool renderSettingsPage(HDC dc, int dpi) {
    return renderSettingsPreview(dc, dpi, page);
}
bool renderAnnotationPreview(HDC, int);

CapturePrefs capturePrefs;
static constexpr wchar_t prefsKey[] = L"Software\\BloodSnap";

// Keep the three DWORD CaptureV1 layout. Old profiles have zero (automatic) in the font byte.
static constexpr DWORD fontMask = 0xff00;
static_assert(bloodsnap::ui::fontCount <= 256);
static CapturePrefs loadCapturePrefs() {
    DWORD data[3]{}, size = sizeof data;
    if (RegGetValueW(HKEY_CURRENT_USER, prefsKey, L"CaptureV1", RRF_RT_REG_BINARY,
                     nullptr, data, &size) != ERROR_SUCCESS || size != sizeof data || (data[0] & ~fontMask) > 31 ||
        data[1] < 1 || data[1] > 18 || data[2] < 12 || data[2] > 64) return {};
    int choice = int((data[0] & fontMask) >> 8);
    return {bool(data[0] & 1), bool(data[0] & 2), bool(data[0] & 4), !(data[0] & 16),
            int(data[1]), int(data[2]), bloodsnap::ui::fontInstalled(choice) ? choice : 0};
}

bool saveCapturePrefs(const CapturePrefs& p) {
    if (p.penWidth < 1 || p.penWidth > 18 || p.fontSize < 12 || p.fontSize > 64) return false;
    // Ignore the former guide bit (8). Opt out with bit 16 so old profiles get window detection.
    DWORD flags = p.thumbnail | (p.magnifier << 1) | (p.coordinates << 2) | (!p.smartWindow << 4);
    if (p.fontChoice < 0 || p.fontChoice >= bloodsnap::ui::fontCount) return false;
    DWORD data[] = {flags | (DWORD(p.fontChoice) << 8), DWORD(p.penWidth), DWORD(p.fontSize)};
    return RegSetKeyValueW(HKEY_CURRENT_USER, prefsKey, L"CaptureV1", REG_BINARY,
                           data, sizeof data) == ERROR_SUCCESS;
}

namespace {
namespace ui = bloodsnap::ui;

struct ReleaseBitmap { void operator()(HBITMAP p) const { DeleteObject(p); } };
using Image = std::unique_ptr<HBITMAP__, ReleaseBitmap>;

constexpr wchar_t mainClass[] = L"BloodSnap.Windows.Preview";
constexpr wchar_t pinClass[]  = L"BloodSnap.Image.Pin";
constexpr UINT trayMessage    = WM_APP + 1;
constexpr UINT captureMessage = WM_APP + 3;
constexpr UINT updateMessage  = WM_APP + 4;

// Preserve exact Action command IDs (10..28) for automation & GetDlgItem compatibility.
enum Action {
    Region = 10,
    Screen,
    Delayed,
    PinClipboard,
    QuickCopy,
    ClosePins,
    Ocr,
    TranslateImage,
    Longshot,
    Record,
    Gif,
    Shelf,
    Open,
    Quit,
    History,
    Translation,
    Diagnostics,
    Collage,
    Settings,
    CheckUpdate
};

enum class Phase { Ready, Waiting, Capturing };
Phase phase = Phase::Ready;
HWND home = nullptr;
HINSTANCE instance = nullptr;
NOTIFYICONDATAW tray{};
UINT taskbarCreated = 0;
std::vector<HWND> pins;
WNDPROC origTileBtnProc = nullptr;
int hoveredTileId = 0;

// AppKit includes its transparent titlebar inside the BloodUI canvas. Win32
// draws a standard caption above the client, so omit the top inset once.
constexpr int kCaptionInset = 24;
constexpr int kHomeClientW = bsui::launcherWidth;
constexpr int kHomeClientH = bsui::launcherHeight - kCaptionInset;

using bloodsnap::launcher::Hotkey;
constexpr int manageHotkeys = 101;
Hotkey hotkeys[] = {
    {Region, {'A', MOD_ALT}}, {Screen, {'A', MOD_ALT | MOD_SHIFT}}, {Longshot, {'F', MOD_ALT}},
    {Ocr, {'E', MOD_ALT}}, {TranslateImage, {'D', MOD_ALT}}, {PinClipboard, {'P', MOD_ALT}},
    {Record, {'R', MOD_ALT}}, {Shelf, {'Q', MOD_ALT}}, {Delayed, {'W', MOD_ALT}},
    {Gif, {}}, {QuickCopy, {}}, {History, {}}, {Collage, {}}, {Translation, {}},
    {ClosePins, {}}, {Settings, {}}, {Open, {}}, {Diagnostics, {}}
};
static_assert(std::size(hotkeys) == 2 * shortcutPageSize);

const Hotkey* binding(int action) {
    for (const auto& hk : hotkeys) if (hk.action == action) return &hk;
    return nullptr;
}

int unavailableCount() {
    return static_cast<int>(std::count_if(std::begin(hotkeys), std::end(hotkeys),
                                         [](const Hotkey& hk) { return hk.unavailable(); }));
}

struct TileSpec {
    Action action;
    const wchar_t* label;
    ui::Icon icon;
    COLORREF iconColor;
    COLORREF badgeBg;
};

// 3x4 Quick Actions grid strictly matching Resources/QuickActions.png
constexpr TileSpec kLauncherTiles[] = {
    // Row 1 - Blue
    {Region,         L"区域截图",   ui::Icon::Region,    ui::colors::BlueIcon,   ui::colors::BlueBadge},
    {Screen,         L"全屏截图",   ui::Icon::Full,      ui::colors::BlueIcon,   ui::colors::BlueBadge},
    {Longshot,       L"滚动长截图", ui::Icon::Longshot,  ui::colors::BlueIcon,   ui::colors::BlueBadge},
    // Row 2 - Teal
    {Ocr,            L"截图识字",   ui::Icon::Ocr,       ui::colors::TealIcon,   ui::colors::TealBadge},
    {TranslateImage, L"截图翻译",   ui::Icon::Translate, ui::colors::TealIcon,   ui::colors::TealBadge},
    {PinClipboard,   L"剪贴板贴图", ui::Icon::Pin,       ui::colors::TealIcon,   ui::colors::TealBadge},
    // Row 3 - Purple
    {Record,         L"录屏 MP4",   ui::Icon::Video,     ui::colors::PurpleIcon, ui::colors::PurpleBadge},
    {Gif,            L"录屏 GIF",   ui::Icon::Gif,       ui::colors::PurpleIcon, ui::colors::PurpleBadge},
    {Collage,        L"拼图工作室", ui::Icon::Collage,   ui::colors::PurpleIcon, ui::colors::PurpleBadge},
    // Row 4 - Orange
    {History,        L"识字历史",   ui::Icon::History,   ui::colors::OrangeIcon, ui::colors::OrangeBadge},
    {Shelf,          L"暂存架",     ui::Icon::Shelf,     ui::colors::OrangeIcon, ui::colors::OrangeBadge},
    {Settings,       L"设置",       ui::Icon::Settings,  ui::colors::OrangeIcon, ui::colors::OrangeBadge},
};

struct TrayEntry {
    Action action;
    const wchar_t* label;
};

constexpr TrayEntry kTrayCommands[] = {
    {Region,         L"区域截图"},
    {Screen,         L"全屏截图"},
    {Delayed,        L"延时截图 · 3 秒"},
    {QuickCopy,      L"全屏复制"},
    {PinClipboard,   L"剪贴板贴图"},
    {ClosePins,      L"收起全部贴图"},
    {Ocr,            L"截图识字"},
    {TranslateImage, L"截图翻译"},
    {Longshot,       L"滚动长截图"},
    {Record,         L"录屏 MP4"},
    {Gif,            L"录屏 GIF"},
    {Shelf,          L"暂存架"},
};

const TileSpec* findTile(int id) {
    for (const auto& t : kLauncherTiles) {
        if (static_cast<int>(t.action) == id) return &t;
    }
    return nullptr;
}

void error(const wchar_t* message) {
    MessageBoxW(home, message, L"BloodSnap", MB_ICONWARNING | MB_OK);
}

void diagnostics() {
    wchar_t version[384];
    OSVERSIONINFOEXW os{};
    os.dwOSVersionInfoSize = sizeof os;
    GetVersionExW(reinterpret_cast<OSVERSIONINFOW*>(&os));
    UINT dpi = ui::windowDpi(home);
    int regCount = 0;
    for (const auto& h : hotkeys) {
        if (h.registered) ++regCount;
    }
    swprintf_s(version,
        L"Windows %lu.%lu（构建 %lu）\nDPI %u\n托盘 %ls\n全局快捷键 %d / %d 已注册\n截图编辑器 已连接\nWindows OCR 已连接\n翻译工作区 已连接\n历史记录 默认关闭",
        os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, dpi,
        tray.hWnd ? L"可用" : L"不可用",
        regCount, regCount + unavailableCount());
    MessageBoxW(home, version, L"BloodSnap 诊断", MB_ICONINFORMATION | MB_OK);
}

Image capture(RECT bounds) {
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0 || static_cast<long long>(w) * h > 128000000) return {};
    HDC screen = GetDC(nullptr);
    if (!screen) return {};
    HDC memory = CreateCompatibleDC(screen);
    Image bitmap(CreateCompatibleBitmap(screen, w, h));
    auto previous = bitmap && memory ? SelectObject(memory, bitmap.get()) : nullptr;
    bool ok = previous && BitBlt(memory, 0, 0, w, h, screen, bounds.left, bounds.top, SRCCOPY | CAPTUREBLT);
    if (previous) SelectObject(memory, previous);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    if (!ok) bitmap.reset();
    return bitmap;
}

bool writePng(HBITMAP bitmap, const wchar_t* path) {
    const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    if (auto fx = captureEffects::imageView(bitmap)) return fx->Save(path, &png, nullptr) == Gdiplus::Ok;
    Gdiplus::Bitmap image(bitmap, nullptr);
    return image.GetLastStatus() == Gdiplus::Ok && image.Save(path, &png, nullptr) == Gdiplus::Ok;
}

bool save(HWND owner, HBITMAP bitmap, bool* canceled = nullptr) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"BloodSnap-%04u%02u%02u-%02u%02u%02u.png",
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = owner;
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    const auto folder = editorMenu::defaultFolder();
    dialog.lpstrInitialDir = folder.c_str();
    dialog.lpstrFilter = L"PNG 图片\0*.png\0";
    dialog.lpstrDefExt = L"png";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) {
        bool dismissed = CommDlgExtendedError() == 0;
        if (canceled) *canceled = dismissed;
        return dismissed;
    }
    wchar_t temp[MAX_PATH];
    std::wstring dir(path, dialog.nFileOffset);
    if (!GetTempFileNameW(dir.c_str(), L"mss", 0, temp)) return false;
    if (writePng(bitmap, temp) && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp);
    return false;
}

Image duplicate(HBITMAP bitmap) {
    return Image(static_cast<HBITMAP>(CopyImage(bitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION)));
}

void previewCopy(HBITMAP image, const std::wstring& message = {});

bool copyToClipboard(HBITMAP bitmap) {
    return bloodsnap::win::imageClipboard::write(home,bitmap);
}

// ============================================================================
// Floating Pin Window (macOS overlay_pin + overlay_pin_bar style)
// ============================================================================
enum PinBarAction {
    PinActCopy = 0,
    PinActOcr,
    PinActTranslate,
    PinActSave,
    PinActZoomReset,
    PinActClose,
    PinActCount
};

struct PinBarLayout {
    bool visible = false;
    RECT bar{};
    RECT slots[PinActCount]{};
    int divider1X = 0;
    int divider2X = 0;
};

struct PinState {
    HBITMAP bitmap = nullptr;
    std::unique_ptr<Gdiplus::Bitmap> gpImage;
    int imgW = 0;
    int imgH = 0;
    double zoom = 1.0;
    bool hovered = false;
    bool tracking = false;
    int hoverBtn = -1;
    int pressedBtn = -1;

    ~PinState() {
        gpImage.reset();
        if (bitmap) DeleteObject(bitmap);
    }
};

PinBarLayout computePinBar(const RECT& client, UINT dpi) {
    PinBarLayout l{};
    const int cw = client.right - client.left;
    const int ch = client.bottom - client.top;
    const int barH = ui::px(34, dpi);
    const int btnW = ui::px(30, dpi);
    const int btnH = ui::px(26, dpi);
    const int zoomW = ui::px(48, dpi);
    const int padX = ui::px(6, dpi);
    const int gap = ui::px(2, dpi);
    const int divGap = ui::px(9, dpi);

    const int barW = padX * 2 + btnW * 4 + gap * 3 + divGap + zoomW + divGap + btnW;
    if (cw < barW + ui::px(12, dpi) || ch < barH + ui::px(16, dpi)) {
        // Compact fallback when pin is small: show copy + save + close only if it fits
        const int compactW = padX * 2 + btnW * 3 + gap * 2;
        if (cw < compactW + ui::px(8, dpi) || ch < barH + ui::px(10, dpi)) {
            l.visible = false;
            return l;
        }
        l.visible = true;
        int x0 = (cw - compactW) / 2;
        int y0 = ch - barH - ui::px(8, dpi);
        l.bar = {x0, y0, x0 + compactW, y0 + barH};
        int cy = y0 + (barH - btnH) / 2;
        int x = x0 + padX;
        l.slots[PinActCopy] = {x, cy, x + btnW, cy + btnH}; x += btnW + gap;
        l.slots[PinActSave] = {x, cy, x + btnW, cy + btnH}; x += btnW + gap;
        l.slots[PinActClose] = {x, cy, x + btnW, cy + btnH};
        return l;
    }

    l.visible = true;
    int x0 = (cw - barW) / 2;
    int y0 = ch - barH - ui::px(10, dpi);
    l.bar = {x0, y0, x0 + barW, y0 + barH};
    int cy = y0 + (barH - btnH) / 2;
    int x = x0 + padX;

    l.slots[PinActCopy]      = {x, cy, x + btnW, cy + btnH}; x += btnW + gap;
    l.slots[PinActOcr]       = {x, cy, x + btnW, cy + btnH}; x += btnW + gap;
    l.slots[PinActTranslate] = {x, cy, x + btnW, cy + btnH}; x += btnW + gap;
    l.slots[PinActSave]      = {x, cy, x + btnW, cy + btnH}; x += btnW;

    l.divider1X = x + divGap / 2;
    x += divGap;

    l.slots[PinActZoomReset] = {x, cy, x + zoomW, cy + btnH}; x += zoomW;

    l.divider2X = x + divGap / 2;
    x += divGap;

    l.slots[PinActClose]     = {x, cy, x + btnW, cy + btnH};
    return l;
}

int hitTestPinBar(const PinBarLayout& layout, POINT pt) {
    if (!layout.visible || !PtInRect(&layout.bar, pt)) return -1;
    for (int i = 0; i < PinActCount; ++i) {
        if (!IsRectEmpty(&layout.slots[i]) && PtInRect(&layout.slots[i], pt)) return i;
    }
    return -1;
}

void resetPinZoom(HWND window, PinState* state) {
    if (!state || state->imgW <= 0 || state->imgH <= 0) return;
    RECT wr{};
    GetWindowRect(window, &wr);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi)) return;
    RECT work = mi.rcWork;
    double scale = (std::min)({1.0,
        0.75 * (work.right - work.left) / state->imgW,
        0.75 * (work.bottom - work.top) / state->imgH});
    int nw = (std::max)(16, static_cast<int>(std::lround(state->imgW * scale)));
    int nh = (std::max)(16, static_cast<int>(std::lround(state->imgH * scale)));
    int cx = (wr.left + wr.right) / 2;
    int cy = (wr.top + wr.bottom) / 2;
    int nx = std::clamp<int>(cx - nw / 2, work.left, (std::max)(work.left, work.right - nw));
    int ny = std::clamp<int>(cy - nh / 2, work.top, (std::max)(work.top, work.bottom - nh));
    state->zoom = static_cast<double>(nw) / state->imgW;
    SetWindowPos(window, nullptr, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(window, nullptr, FALSE);
}

void runPinAction(HWND window, PinState* state, int action) {
    if (!state || !state->bitmap) return;
    switch (action) {
    case PinActCopy:
        if (copyToClipboard(state->bitmap)) previewCopy(state->bitmap);
        else error(L"复制失败，请稍后重试。");
        break;
    case PinActOcr:
        showOcr(home, state->bitmap, false);
        break;
    case PinActTranslate:
        showOcr(home, state->bitmap, true);
        break;
    case PinActSave: {
        // Modal save dialog can dispatch tray messages that destroy this pin.
        Image snapshot = duplicate(state->bitmap);
        if (!snapshot || !saveImage(window, snapshot.get())) error(L"保存失败，请检查保存位置。");
        break;
    }
    case PinActZoomReset:
        resetPinZoom(window, state);
        break;
    case PinActClose:
        DestroyWindow(window);
        break;
    }
}

const wchar_t* pinButtonTooltip(int action) {
    switch (action) {
    case PinActCopy:      return L"复制";
    case PinActOcr:       return L"识字";
    case PinActTranslate: return L"翻译";
    case PinActSave:      return L"保存 PNG";
    case PinActZoomReset: return L"重置缩放";
    case PinActClose:     return L"关闭";
    default:              return L"";
    }
}

LRESULT CALLBACK pinProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<PinState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && state) {
            SetCursor(LoadCursorW(nullptr, state->hoverBtn >= 0 ? IDC_HAND : IDC_SIZEALL));
            return TRUE;
        }
        break;

    case WM_MOUSEMOVE: {
        if (!state) return 0;
        if (!state->tracking) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof tme;
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = window;
            TrackMouseEvent(&tme);
            state->tracking = true;
        }
        RECT rc{};
        GetClientRect(window, &rc);
        PinBarLayout layout = computePinBar(rc, ui::windowDpi(window));
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = hitTestPinBar(layout, pt);
        if (!state->hovered || state->hoverBtn != hit) {
            state->hovered = true;
            state->hoverBtn = hit;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        if (state) {
            state->tracking = false;
            state->hovered = false;
            state->hoverBtn = -1;
            state->pressedBtn = -1;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        if (!state) return 0;
        RECT rc{};
        GetClientRect(window, &rc);
        PinBarLayout layout = computePinBar(rc, ui::windowDpi(window));
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = hitTestPinBar(layout, pt);
        if (hit >= 0) {
            state->pressedBtn = hit;
            SetCapture(window);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        // Drag pin smoothly anywhere outside the floating bar.
        ReleaseCapture();
        SendMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (!state || state->pressedBtn < 0) return 0;
        int pressed = state->pressedBtn;
        state->pressedBtn = -1;
        if (GetCapture() == window) ReleaseCapture();
        RECT rc{};
        GetClientRect(window, &rc);
        PinBarLayout layout = computePinBar(rc, ui::windowDpi(window));
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = hitTestPinBar(layout, pt);
        state->hoverBtn = hit;
        InvalidateRect(window, nullptr, FALSE);
        if (hit == pressed) {
            runPinAction(window, state, hit);
            if (IsWindow(window)) {
                POINT cur{};
                RECT wr{};
                if (GetCursorPos(&cur) && GetWindowRect(window, &wr) && !PtInRect(&wr, cur)) {
                    state->hovered = false;
                    state->hoverBtn = -1;
                    state->tracking = false;
                    InvalidateRect(window, nullptr, FALSE);
                }
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (state && state->pressedBtn >= 0) {
            state->pressedBtn = -1;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDBLCLK: {
        if (!state) { DestroyWindow(window); return 0; }
        RECT rc{};
        GetClientRect(window, &rc);
        PinBarLayout layout = computePinBar(rc, ui::windowDpi(window));
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (hitTestPinBar(layout, pt) < 0) DestroyWindow(window);
        return 0;
    }

    case WM_RBUTTONUP:
        SendMessageW(window, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window), lp);
        return 0;

    case WM_KEYDOWN:
        if (!state) return 0;
        if (wp == VK_ESCAPE) DestroyWindow(window);
        else if (wp == 'C' && GetKeyState(VK_CONTROL) < 0) runPinAction(window, state, PinActCopy);
        else if (wp == 'S' && GetKeyState(VK_CONTROL) < 0) runPinAction(window, state, PinActSave);
        else if (wp == '0' && GetKeyState(VK_CONTROL) < 0) runPinAction(window, state, PinActZoomReset);
        return 0;

    case WM_CONTEXTMENU: {
        if (!state || !state->bitmap) return 0;
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"复制");
        AppendMenuW(menu, MF_STRING, 2, L"保存 PNG…");
        AppendMenuW(menu, MF_STRING, 4, L"本地识字");
        AppendMenuW(menu, MF_STRING, 5, L"识字并翻译");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 6, L"重置缩放");
        AppendMenuW(menu, MF_STRING, 3, L"关闭");
        POINT pt;
        GetCursorPos(&pt);
        int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(menu);
        if (!IsWindow(window)) return 0;
        if (choice == 1) runPinAction(window, state, PinActCopy);
        else if (choice == 2) runPinAction(window, state, PinActSave);
        else if (choice == 3) DestroyWindow(window);
        else if (choice == 4) runPinAction(window, state, PinActOcr);
        else if (choice == 5) runPinAction(window, state, PinActTranslate);
        else if (choice == 6) runPinAction(window, state, PinActZoomReset);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (!state || state->imgW <= 0 || state->imgH <= 0) return 0;
        RECT r{};
        GetWindowRect(window, &r);
        double factor = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1.12 : 1.0 / 1.12;
        int oldW = r.right - r.left;
        int oldH = r.bottom - r.top;
        int w = static_cast<int>(std::lround(oldW * factor));
        int h = MulDiv(w, state->imgH, state->imgW);
        if (w >= 24 && h >= 24 && w <= 16384 && h <= 16384) {
            int nx = r.left - (w - oldW) / 2;
            int ny = r.top - (h - oldH) / 2;
            state->zoom = static_cast<double>(w) / state->imgW;
            SetWindowPos(window, nullptr, nx, ny, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rc{};
        GetClientRect(window, &rc);
        UINT dpi = ui::windowDpi(window);
        ui::DoubleBuffer buf(dc, rc);

        {
            Gdiplus::Graphics g(buf.dc());
            ui::initGraphics(g, true);
            Gdiplus::RectF bounds = buf.boundsF();
            Gdiplus::SolidBrush baseFill(ui::gpColor(ui::colors::CardBg));
            g.FillRectangle(&baseFill, bounds);

            if (state && state->gpImage && state->gpImage->GetLastStatus() == Gdiplus::Ok) {
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                g.DrawImage(state->gpImage.get(), bounds);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            } else if (state && state->bitmap) {
                HDC mem = CreateCompatibleDC(buf.dc());
                if (mem) {
                    auto old = SelectObject(mem, state->bitmap);
                    SetStretchBltMode(buf.dc(), HALFTONE);
                    SetBrushOrgEx(buf.dc(), 0, 0, nullptr);
                    StretchBlt(buf.dc(), 0, 0, rc.right, rc.bottom, mem, 0, 0, state->imgW, state->imgH, SRCCOPY);
                    SelectObject(mem, old);
                    DeleteDC(mem);
                }
            }

            // Crisp macOS hairline framing so white-on-white & dark-on-dark pins stay clearly defined
            float rCorner = ui::pxf(8.0f, dpi);
            ui::strokeRoundedRect(g, bounds, rCorner,
                Gdiplus::Color(state && state->hovered ? 120 : 75, 15, 23, 42), 1.0f);
            Gdiplus::RectF inner = bounds;
            inner.Inflate(-1.0f, -1.0f);
            ui::strokeRoundedRect(g, inner, (std::max)(1.0f, rCorner - 1.0f),
                Gdiplus::Color(state && state->hovered ? 140 : 85, 255, 255, 255), 1.0f);

            // Hover floating dark translucent action bar (matching mac/overlay_pin_bar.h)
            if (state && state->hovered) {
                PinBarLayout layout = computePinBar(rc, dpi);
                if (layout.visible) {
                    Gdiplus::RectF barF = ui::toRectF(layout.bar);
                    float barRad = ui::pxf(10.0f, dpi);
                    ui::drawSoftShadow(g, barF, barRad, 1.5f, 34);
                    ui::fillRoundedRect(g, barF, barRad, ui::colors::hudBg(228));
                    ui::strokeRoundedRect(g, barF, barRad, ui::colors::hudBorder(52), 1.0f);

                    auto drawDivider = [&](int x) {
                        if (x <= 0) return;
                        Gdiplus::SolidBrush div(ui::colors::hudDivider(46));
                        g.FillRectangle(&div,
                            static_cast<float>(x),
                            barF.Y + ui::pxf(7.0f, dpi),
                            1.0f,
                            barF.Height - ui::pxf(14.0f, dpi));
                    };
                    drawDivider(layout.divider1X);
                    drawDivider(layout.divider2X);

                    auto drawActionBtn = [&](int idx, ui::Icon icon, ui::ButtonStyle style) {
                        if (IsRectEmpty(&layout.slots[idx])) return;
                        ui::ButtonState bs{};
                        bs.hovered = (state->hoverBtn == idx);
                        bs.pressed = (state->pressedBtn == idx);
                        ui::drawButton(g, ui::toRectF(layout.slots[idx]), dpi, nullptr,
                                       style, bs, icon, ui::pxf(6.5f, dpi));
                    };

                    drawActionBtn(PinActCopy,      ui::Icon::Copy,      ui::ButtonStyle::DarkGhost);
                    drawActionBtn(PinActOcr,       ui::Icon::Ocr,       ui::ButtonStyle::DarkGhost);
                    drawActionBtn(PinActTranslate, ui::Icon::Translate, ui::ButtonStyle::DarkGhost);
                    drawActionBtn(PinActSave,      ui::Icon::Save,      ui::ButtonStyle::DarkGhost);
                    drawActionBtn(PinActClose,     ui::Icon::Close,     ui::ButtonStyle::DarkDanger);

                    if (!IsRectEmpty(&layout.slots[PinActZoomReset])) {
                        Gdiplus::RectF zr = ui::toRectF(layout.slots[PinActZoomReset]);
                        if (state->pressedBtn == PinActZoomReset) {
                            ui::fillRoundedRect(g, zr, ui::pxf(6.5f, dpi), ui::colors::hudPressed());
                        } else if (state->hoverBtn == PinActZoomReset) {
                            ui::fillRoundedRect(g, zr, ui::pxf(6.5f, dpi), ui::colors::hudHover());
                        }
                        wchar_t zText[16];
                        int pct = (std::max)(1, static_cast<int>(std::lround(state->zoom * 100.0)));
                        swprintf_s(zText, L"%d%%", pct);
                        ui::drawTextGdip(g, zr, zText, dpi, 11.5f, false, ui::colors::hudText(235),
                                         Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter,
                                         ui::latinFontFamily());
                    }

                    // Compact floating tooltip above hovered bar icon
                    if (state->hoverBtn >= 0 && !IsRectEmpty(&layout.slots[state->hoverBtn]) &&
                        layout.bar.top >= ui::px(34, dpi)) {
                        const wchar_t* tip = pinButtonTooltip(state->hoverBtn);
                        if (tip && *tip) {
                            int tw = ui::measureTextWidth(buf.dc(), tip, dpi, 11, FW_MEDIUM) + ui::px(14, dpi);
                            int th = ui::px(22, dpi);
                            const RECT& sr = layout.slots[state->hoverBtn];
                            int tx = std::clamp<int>((sr.left + sr.right - tw) / 2,
                                                     ui::px(6, dpi), (std::max)(ui::px(6, dpi), static_cast<int>(rc.right) - tw - ui::px(6, dpi)));
                            int ty = layout.bar.top - th - ui::px(6, dpi);
                            Gdiplus::RectF tr(static_cast<float>(tx), static_cast<float>(ty),
                                              static_cast<float>(tw), static_cast<float>(th));
                            ui::fillRoundedRect(g, tr, ui::pxf(6.0f, dpi), ui::colors::hudBgElevated(236));
                            ui::strokeRoundedRect(g, tr, ui::pxf(6.0f, dpi), ui::colors::hudBorder(44), 1.0f);
                            ui::drawTextGdip(g, tr, tip, dpi, 11.0f, false, ui::colors::hudText(),
                                             Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter);
                        }
                    }
                }
            }
        }

        buf.present();
        EndPaint(window, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        pins.erase(std::remove(pins.begin(), pins.end(), window), pins.end());
        delete state;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

bool pin(HBITMAP bitmap) {
    BITMAP info{};
    if (!GetObjectW(bitmap, sizeof info, &info) || info.bmWidth <= 0 || info.bmHeight <= 0 || pins.size() >= 16) {
        return false;
    }
    long long area = static_cast<long long>(info.bmWidth) * info.bmHeight;
    for (HWND p : pins) {
        auto* ps = reinterpret_cast<PinState*>(GetWindowLongPtrW(p, GWLP_USERDATA));
        if (ps) area += static_cast<long long>(ps->imgW) * ps->imgH;
    }
    if (area > 64000000) return false;

    Image image = duplicate(bitmap);
    if (!image) return false;
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO m{};
    m.cbSize = sizeof m;
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &m)) return false;
    RECT r = m.rcWork;
    double scale = (std::min)({1.0,
        0.75 * (r.right - r.left) / info.bmWidth,
        0.75 * (r.bottom - r.top) / info.bmHeight});
    int w = (std::max)(24, static_cast<int>(std::lround(info.bmWidth * scale)));
    int h = (std::max)(24, static_cast<int>(std::lround(info.bmHeight * scale)));
    int x = std::clamp<int>(pt.x - w / 2, r.left, (std::max)(r.left, r.right - w));
    int y = std::clamp<int>(pt.y - h / 2, r.top, (std::max)(r.top, r.bottom - h));

    HWND p = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, pinClass, L"BloodSnap 贴图", WS_POPUP,
                             x, y, w, h, nullptr, nullptr, instance, nullptr);
    if (!p) return false;

    auto state = std::make_unique<PinState>();
    state->bitmap = image.release();
    state->imgW = info.bmWidth;
    state->imgH = info.bmHeight;
    state->zoom = static_cast<double>(w) / info.bmWidth;
    state->gpImage = std::make_unique<Gdiplus::Bitmap>(state->bitmap, nullptr);

    SetWindowLongPtrW(p, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state.release()));
    ui::applyFloatingWindow(p, false);
    pins.push_back(p);
    ShowWindow(p, SW_SHOWNOACTIVATE);
    return true;
}

void closePins() {
    while (!pins.empty()) DestroyWindow(pins.back());
}

void showHome() {
    ShowWindow(home, SW_SHOWNORMAL);
    SetForegroundWindow(home);
}

HWND thumbnail = nullptr;
std::wstring thumbnailText;

LRESULT CALLBACK thumbnailProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(w, &ps);
        RECT r{};
        GetClientRect(w, &r);
        if (auto bmp = reinterpret_cast<HBITMAP>(GetWindowLongPtrW(w, GWLP_USERDATA))) {
            {
                Gdiplus::Bitmap image(bmp, nullptr);
                Gdiplus::Graphics g(dc);
                g.DrawImage(&image, 0, 0, int(r.right), int(r.bottom));
            }
            FrameRect(dc, &r, GetSysColorBrush(COLOR_WINDOWFRAME));
        } else {
            SetDCBrushColor(dc, RGB(31,36,46));
            FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            ui::drawText(dc, r, thumbnailText.c_str(), ui::windowDpi(w), 13, FW_SEMIBOLD, RGB(255,255,255),
                         DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        }
        EndPaint(w, &ps);
        return 0;
    } else if (msg == WM_TIMER || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
        DestroyWindow(w);
        return 0;
    } else if (msg == WM_NCDESTROY && w == thumbnail) {
        DeleteObject(reinterpret_cast<HBITMAP>(GetWindowLongPtrW(w, GWLP_USERDATA)));
        thumbnail = nullptr;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void previewCopy(HBITMAP image, const std::wstring& message) {
    if (thumbnail) DestroyWindow(thumbnail);
    thumbnailText = !message.empty() ? message : ui::hasChineseFont() ? L"已复制到剪贴板" : L"Image copied";
    POINT point{};
    GetCursorPos(&point);
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor,&info)) return;
    RECT work = info.rcWork;
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = thumbnailProc;
    wc.lpszClassName = L"BloodSnap.Thumbnail";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    thumbnail = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
        wc.lpszClassName, L"", WS_POPUP, work.left, work.top, 1, 1, home, nullptr, instance, nullptr);
    if (!thumbnail) return;
    const UINT dpi = ui::windowDpi(thumbnail);
    int width = ui::px(156,dpi), height = ui::px(36,dpi);
    if (HDC dc = GetDC(thumbnail)) {
        int text = ui::measureTextWidth(dc, thumbnailText.c_str(), dpi, 13, FW_SEMIBOLD) + ui::px(32,dpi);
        width = std::clamp(text, width, ui::px(420,dpi));
        ReleaseDC(thumbnail, dc);
    }
    BITMAP b{};
    Image copy;
    if (image && capturePrefs.thumbnail && GetObjectW(image,sizeof b,&b) && b.bmWidth>0 && b.bmHeight>0) {
        double scale = std::min({1., double(ui::px(220, dpi)) / b.bmWidth,
                                double(ui::px(144, dpi)) / b.bmHeight});
        int w = std::max(1, int(b.bmWidth * scale)), h = std::max(1, int(b.bmHeight * scale));
        copy.reset(static_cast<HBITMAP>(CopyImage(image, IMAGE_BITMAP, w, h, LR_CREATEDIBSECTION)));
        if (copy) { width = w; height = h; }
    }
    UINT timeout = copy || !message.empty() ? 2500 : 1250;
    if (copy) SetWindowLongPtrW(thumbnail, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(copy.release()));
    else {
        int radius = ui::px(16,dpi);
        HRGN shape = CreateRoundRectRgn(0,0,width+1,height+1,radius,radius);
        if (shape && !SetWindowRgn(thumbnail,shape,FALSE)) DeleteObject(shape);
    }
    int inset = ui::px(20, dpi);
    SetWindowPos(thumbnail,nullptr,work.right-width-inset,work.bottom-height-inset,width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    if (!SetTimer(thumbnail, 1, timeout, nullptr)) DestroyWindow(thumbnail);
    else ShowWindow(thumbnail, SW_SHOWNOACTIVATE);
}

bool checkingUpdate = false;
bool restartUpdated = false;

void checkUpdate() {
    if (checkingUpdate) return;
    checkingUpdate = true;
    std::thread([window = home] {
        auto report = [window](Update found) {
            auto message = std::make_unique<Update>(std::move(found));
            if (PostMessageW(window, updateMessage, 0, reinterpret_cast<LPARAM>(message.get()))) message.release();
        };
        const auto found = findUpdate();
        report(found);
        if (found.state == Update::Downloading) report(downloadUpdate(found.version));
    }).detach();
    previewCopy(nullptr, ::ui(L"正在检查更新…", L"正在檢查更新…", L"Checking for updates…"));
    // Stay until the result replaces it. A failed lookup can take a while.
    if (thumbnail) SetTimer(thumbnail, 1, 60000, nullptr);
}

bool askUpdate(const std::wstring& title, const wchar_t* text, const wchar_t* accept) {
    if (thumbnail) DestroyWindow(thumbnail);
    const TASKDIALOG_BUTTON buttons[] = {{IDOK, accept}, {IDCANCEL, ::ui(L"以后再说", L"以後再說", L"Later")}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof dialog;
    dialog.hwndParent = IsWindowVisible(home) ? home : nullptr;
    dialog.hInstance = instance;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    dialog.pszWindowTitle = L"BloodSnap";
    dialog.pszMainIcon = MAKEINTRESOURCEW(101);
    dialog.pszMainInstruction = title.c_str();
    dialog.pszContent = text;
    dialog.cButtons = UINT(std::size(buttons));
    dialog.pButtons = buttons;
    dialog.nDefaultButton = IDOK;
    dialog.pfCallback = [](HWND w, UINT event, WPARAM, LPARAM, LONG_PTR) -> HRESULT {
        if (event == TDN_CREATED) SetForegroundWindow(w);
        return S_OK;
    };
    int chosen = 0;
    return SUCCEEDED(TaskDialogIndirect(&dialog, &chosen, nullptr, nullptr)) && chosen == IDOK;
}

void showUpdate(const Update& update) {
    if (update.state == Update::Downloading) {
        if (phase != Phase::Ready) return;
        previewCopy(nullptr, ::ui(L"正在下载 ", L"正在下載 ", L"Downloading ") + update.version + L"…");
        if (thumbnail) SetTimer(thumbnail, 1, 120000, nullptr);
        return;
    }
    // A capture started meanwhile must not contain these windows.
    if (phase != Phase::Ready) {
        discardUpdate();
    } else if (update.state == Update::Offline) {
        previewCopy(nullptr, ::ui(L"检查更新失败，请检查网络后重试", L"檢查更新失敗，請檢查網路後重試", L"Could not check for updates"));
    } else if (update.state == Update::Current) {
        previewCopy(nullptr, std::wstring(::ui(L"已是最新版本 ", L"已是最新版本 ", L"Up to date · ")) + BLOODSNAP_VERSION);
    } else if (update.state == Update::Ready) {
        const bool accepted = askUpdate(::ui(L"新版本 ", L"新版本 ", L"BloodSnap ") + update.version + ::ui(L" 已下载好", L" 已下載完成", L" is ready"),
            ::ui(L"重启后完成更新，设置会保留。桌面贴图和暂存图片会清空，需要的请先保存。",
                 L"重新啟動後完成更新，設定會保留。桌面貼圖和暫存圖片會清空，需要的請先儲存。",
                 L"Restart to finish. Settings stay. Pinned and shelved images are cleared, so save what you need."),
            ::ui(L"重启更新", L"重新啟動並更新", L"Restart"));
        // A shortcut can start a capture while the question is open.
        if (!accepted || phase != Phase::Ready) discardUpdate();
        else if (installUpdate()) {
            restartUpdated = true;
            DestroyWindow(home);
        } else {
            discardUpdate();
            error(::ui(L"无法替换程序文件，仍在使用原来的版本。", L"無法取代程式檔案，仍在使用原本的版本。",
                       L"Could not replace the program. The current version is unchanged."));
        }
    } else {
        const bool readOnly = update.state == Update::ReadOnly;
        const bool accepted = askUpdate(::ui(L"发现新版本 ", L"發現新版本 ", L"Update available · ") + update.version,
            readOnly ? ::ui(L"BloodSnap 所在的文件夹不能写入，无法自动更新。请手动下载后替换。", L"BloodSnap 所在的資料夾無法寫入，不能自動更新。請手動下載後取代。",
                            L"BloodSnap cannot write to its own folder. Download the update and replace the files yourself.")
                     : ::ui(L"自动下载没有完成，或文件没有通过校验。原来的版本不受影响，可以稍后重试或手动下载。", L"自動下載未完成，或檔案未通過驗證。原本的版本不受影響，可以稍後重試或手動下載。",
                            L"The download failed or did not pass verification. Your current version is unchanged. Try again later or download it yourself."),
            ::ui(L"手动下载", L"手動下載", L"Download"));
        if (accepted && reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", releasePage, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            error(::ui(L"无法打开 GitHub 发布页。", L"無法開啟 GitHub 發布頁。", L"Could not open GitHub Releases."));
    }
    checkingUpdate = false;
}

void invoke(int action) {
    if (phase == Phase::Capturing) {
        HWND live = FindWindowW(L"BloodSnap.Live", nullptr);
        if (live && GetWindow(live, GW_OWNER) == home && action == GetWindowLongPtrW(home, GWLP_USERDATA)) {
            PostMessageW(live, WM_COMMAND, 1, 0);
        }
        return;
    }
    KillTimer(home, 1);
    phase = Phase::Ready;
    if (action == Quit) { DestroyWindow(home); return; }
    if (action == Open) { showHome(); return; }
    if (action == ClosePins) { closePins(); return; }
    if (action == Shelf) { showShelf(home); return; }
    if (action == History) { showHistory(home); return; }
    if (action == Translation) { showTranslation(home, nullptr); return; }
    if (action == Diagnostics) { diagnostics(); return; }
    if (action == Collage) { showCollage(home); return; }
    if (action == Settings) { showSettings(home); return; }
    if (action == CheckUpdate) { checkUpdate(); return; }
    if (action == PinClipboard) {
        bool ok = false;
        if (OpenClipboard(home)) {
            auto bitmap = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
            if (bitmap) ok = pin(bitmap);
            CloseClipboard();
        }
        if (ok && tray.hWnd) ShowWindow(home, SW_HIDE);
        if (!ok) error(L"剪贴板没有可用图片，或已达到贴图上限。");
        return;
    }
    if (thumbnail) DestroyWindow(thumbnail);
    // Hide without a fade. The next message runs after this button/hotkey handler
    // unwinds, and startCapture waits for the compositor before reading pixels.
    if (IsWindowVisible(home)) {
        BOOL disable = TRUE;
        HRESULT changed = DwmSetWindowAttribute(home, DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof disable);
        ShowWindow(home, SW_HIDE);
        if (SUCCEEDED(changed)) {
            disable = FALSE;
            DwmSetWindowAttribute(home, DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof disable);
        }
    }
    phase = Phase::Waiting;
    SetWindowLongPtrW(home, GWLP_USERDATA, action);
    if (action == Delayed ? !SetTimer(home, 1, 3000, nullptr) : !PostMessageW(home, captureMessage, action, 0)) {
        phase = Phase::Ready;
        showHome();
    }
}

void startCapture() {
    if (phase != Phase::Waiting) return;
    KillTimer(home, 1);
    phase = Phase::Capturing;
    int action = static_cast<int>(GetWindowLongPtrW(home, GWLP_USERDATA));
    LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    LONG y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    RECT bounds{x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    DwmFlush();
    Image desktop = capture(bounds);
    if (!desktop) {
        error(L"无法截取当前桌面，请解锁后重试。");
    } else if (action == QuickCopy) {
        if (copyToClipboard(desktop.get())) {
            rememberImage(desktop.get());
            previewCopy(desktop.get());
        }
        else error(L"无法写入剪贴板。");
    } else {
        RECT region{};
        using Result = CaptureAction;
        Result select = action == Longshot ? Result::Longshot : action == Record ? Result::Record :
                        action == Gif ? Result::Gif : action == Ocr ? Result::Ocr :
                        action == TranslateImage ? Result::Translate : Result::None;
        auto result = editCapture(instance, desktop.get(), bounds, action == Screen, select, region);
        if (liveAction(result)) {
            desktop.reset();
            // Route the matching global shortcut to this capture, even when started from Region.
            SetWindowLongPtrW(home, GWLP_USERDATA, result == Result::Longshot ? Longshot :
                                                  result == Result::Gif ? Gif : Record);
            if (runCapture(home, region, result == Result::Longshot, result == Result::Gif)) {
                phase = Phase::Waiting;
                if (PostMessageW(home, captureMessage, GetWindowLongPtrW(home, GWLP_USERDATA), 0)) return;
            }
        }
    }
    phase = Phase::Ready;
    if (!tray.hWnd) showHome();
}

const wchar_t* shortcutName(int action) {
    if (const auto* tile = findTile(action)) return tile->label;
    for (const auto& item : kTrayCommands) if (item.action == action) return item.label;
    if (action == Open) return L"打开 BloodSnap";
    if (action == Translation) return L"翻译工作区";
    return L"诊断信息";
}

void trayMenu() {
    HMENU menu = CreatePopupMenu();
    auto append = [&](int action, const wchar_t* label) {
        std::wstring title = label;
        if (const auto* hk = binding(action); hk && hk->binding.key) {
            title += L"\t" + hk->binding.label();
            if (hk->unavailable()) title += L"（不可用）";
        }
        AppendMenuW(menu, MF_STRING, action, title.c_str());
    };
    append(Open, shortcutName(Open));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (const auto& c : kTrayCommands) append(c.action, c.label);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (auto action : {History, Translation, Diagnostics, Collage, Settings}) append(action, shortcutName(action));
    append(CheckUpdate, ::ui(L"检查更新…", L"檢查更新…", L"Check for Updates…"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Quit, L"退出 BloodSnap");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(home);
    int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, home, nullptr);
    DestroyMenu(menu);
    PostMessageW(home, WM_NULL, 0, 0);
    if (action) invoke(action);
}

void installTray() {
    tray.cbSize = sizeof tray;
    tray.hWnd = home;
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray.uCallbackMessage = trayMessage;
    HICON mark = trayIcon::create();
    tray.hIcon = mark ? mark : LoadIconW(instance, MAKEINTRESOURCEW(101));
    wcscpy_s(tray.szTip, L"BloodSnap · 截图与贴图");
    if (!Shell_NotifyIconW(NIM_ADD, &tray)) {
        tray.hWnd = nullptr;
        showHome();
    }
    if (mark) DestroyIcon(mark); // The taskbar keeps its own copy.
}

// The taskbar can change color or scale while the app is running.
void refreshTray() {
    HICON mark = tray.hWnd ? trayIcon::create() : nullptr;
    if (!mark) return;
    NOTIFYICONDATAW change = tray;
    change.uFlags = NIF_ICON;
    change.hIcon = mark;
    Shell_NotifyIconW(NIM_MODIFY, &change);
    DestroyIcon(mark);
}

// ============================================================================
// Main Quick Actions Launcher Window (BloodSnap.Windows.Preview)
// ============================================================================
LRESULT CALLBACK tileBtnProc(HWND btn, UINT msg, WPARAM wp, LPARAM lp) {
    int id = GetDlgCtrlID(btn);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE:
        if (hoveredTileId != id) {
            int prevId = hoveredTileId;
            hoveredTileId = id;
            if (prevId) {
                if (HWND prev = GetDlgItem(GetParent(btn), prevId)) InvalidateRect(prev, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof tme;
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = btn;
            TrackMouseEvent(&tme);
            InvalidateRect(btn, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (hoveredTileId == id) {
            hoveredTileId = 0;
            InvalidateRect(btn, nullptr, FALSE);
        }
        break;
    }
    return CallWindowProcW(origTileBtnProc, btn, msg, wp, lp);
}

void refreshShortcuts(HWND window) {
    const int count = unavailableCount();
    std::wstring label = L"管理快捷键";
    if (count) label += L"，" + std::to_wstring(count) + L" 个快捷键不可用";
    SetDlgItemTextW(window, manageHotkeys, label.c_str());
    for (const auto& tile : kLauncherTiles) {
        const auto* hk = binding(tile.action);
        if (!hk) continue;
        std::wstring text = std::wstring(tile.label) + L"  " + hk->binding.label();
        if (hk->unavailable()) text += L" 不可用";
        SetDlgItemTextW(window, tile.action, text.c_str());
    }
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

static_assert(std::size(kLauncherTiles) == std::size(bsui::launcherSlots));
RECT tileBounds(size_t i, UINT dpi) {
    auto slot = bsui::launcherSlots[i];
    slot.y -= kCaptionInset;
    return ui::slotRect(slot, dpi);
}

RECT shortcutBounds(UINT dpi) {
    return ui::slotRect({kHomeClientW - 24 - 126, 16, 126, 30}, dpi);
}

void layoutHome(HWND window) {
    const UINT dpi = ui::windowDpi(window);
    const RECT button = shortcutBounds(dpi);
    MoveWindow(GetDlgItem(window, manageHotkeys), button.left, button.top,
               button.right - button.left, button.bottom - button.top, TRUE);
    for (size_t i = 0; i < std::size(kLauncherTiles); ++i) {
        const RECT r = tileBounds(i, dpi);
        HWND child = GetDlgItem(window, kLauncherTiles[i].action);
        MoveWindow(child, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
    }
    InvalidateRect(window, nullptr, FALSE);
}

// GDI ClearType in the bitmap backing store produces coloured fringes at
// fractional scaling. Use grayscale outlines for both the window and PNGs.
void launcherGraphics(Gdiplus::Graphics& g, UINT dpi) {
    ui::initGraphics(g, true);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    g.SetPageUnit(Gdiplus::UnitPixel);
    g.ScaleTransform(dpi / 96.f, dpi / 96.f);
}

void drawShortcutButton(HDC target, RECT bounds, UINT dpi, UINT state, int unavailable) {
    using namespace Gdiplus;
    ui::DoubleBuffer buf(target, bounds);
    const bool active = hoveredTileId == manageHotkeys || (state & ODS_SELECTED);
    {
        Graphics g(buf.dc());
        launcherGraphics(g, dpi);
        const auto top = ui::blendRgb(ui::colors::CanvasTop, ui::colors::CanvasBottom, 16.f / kHomeClientH);
        const auto bottom = ui::blendRgb(ui::colors::CanvasTop, ui::colors::CanvasBottom, 46.f / kHomeClientH);
        ui::fillCanvasWash(g, RectF(0, 0, 127, 31), top, bottom);
        const float left = unavailable ? 1.f : 36.f;
        RectF body(left, 1, 125 - left, 28);
        ui::fillRoundedRect(g, body, 9, active ? Color(255, 255, 255) : Color(190, 255, 255, 255));
        ui::strokeRoundedRect(g, body, 9, ui::gpColor((state & ODS_FOCUS) ? ui::colors::Accent : ui::colors::CardBorder));
        Color ink = ui::gpColor(active ? ui::colors::Accent : ui::colors::TextBrand);
        ui::strokeRoundedRect(g, RectF(left + 11, 9.5f, 17, 11), 2, ink, 1.2f);
        SolidBrush keys(ink);
        for (int row : {0, 1}) for (int col = 0; col < 5; ++col)
            g.FillRectangle(&keys, left + 13.3f + col * 2.8f, 11.7f + row * 2.5f, 1.3f, 1.3f);
        g.FillRectangle(&keys, left + 16, 17.1f, 7.f, 1.2f);
        ui::drawTextGdip(g, RectF(left + 34, 0, 49, 30), L"快捷键", 96, 13, false, ink);
        if (unavailable) {
            ui::fillRoundedRect(g, RectF(82, 6, 19, 18), 6, Color(255, 239, 213));
            ui::drawTextGdip(g, RectF(82, 5.5f, 19, 18), std::to_wstring(unavailable).c_str(), 96, 12, true,
                             Color(153, 82, 7), StringAlignmentCenter, StringAlignmentCenter, ui::latinFontFamily());
        }
        const float x = unavailable ? 113.f : 115.f;
        Pen pen(ink, 1.4f);
        g.DrawLine(&pen, x - 3, 14.f, x, 17.f);
        g.DrawLine(&pen, x, 17.f, x + 3, 14.f);
    }
}

void drawActionTile(HDC target, const RECT& inParent, UINT dpi, UINT state, const TileSpec& tile,
                    const Hotkey* shortcut, bool preview) {
    const float parentH = static_cast<float>(ui::px(kHomeClientH, dpi));
    float t0 = std::clamp(static_cast<float>(inParent.top) / parentH, 0.0f, 1.0f);
    float t1 = std::clamp(static_cast<float>(inParent.bottom) / parentH, 0.0f, 1.0f);
    COLORREF bgTop = ui::blendRgb(ui::colors::CanvasTop, ui::colors::CanvasBottom, t0);
    COLORREF bgBot = ui::blendRgb(ui::colors::CanvasTop, ui::colors::CanvasBottom, t1);

    const bool hovered = (hoveredTileId == tile.action);
    const bool pressed = (state & ODS_SELECTED) != 0;
    const bool focused = (state & ODS_FOCUS) != 0;

    // Native child DCs start at (0, 0); the offscreen DC spans the entire panel.
    const RECT local{0, 0, inParent.right - inParent.left, inParent.bottom - inParent.top};
    ui::DoubleBuffer buf(target, preview ? inParent : local);
    const int bw = buf.width();
    const int bh = buf.height();

    {
        Gdiplus::Graphics g(buf.dc());
        launcherGraphics(g, dpi);
        const float width = bw * 96.f / dpi, height = bh * 96.f / dpi;
        ui::fillCanvasWash(g, Gdiplus::RectF(0, 0, width + 1, height + 1), bgTop, bgBot);
        const Gdiplus::RectF card(0.6f, 0.6f, width - 1.2f, height - 1.2f);
        const float tint = pressed ? 0.16f : hovered ? 0.075f : 0.024f;
        ui::fillRoundedRect(g, card, 14, ui::gpColor(ui::blendRgb(ui::colors::CardBg, tile.iconColor, tint)));
        const bool highlight = hovered || pressed || focused;
        ui::strokeRoundedRect(g, card, 14, ui::gpColor(highlight ? tile.iconColor : RGB(222, 228, 235)),
                              focused ? 1.6f : 1.f);
        ui::drawIconBadge(g, Gdiplus::RectF(14, 11, 31, 31), 9, tile.badgeBg, tile.icon, tile.iconColor, 0.69f);
        if (shortcut && shortcut->binding.key) {
            const bool available = shortcut->registered;
            const auto label = shortcut->binding.label();
            const float w = std::clamp(14.f + 6.6f * label.size(), 46.f, width - 62.f);
            const float size = std::clamp((w - 6.f) * 1.8f / label.size(), 9.f, 12.f);
            Gdiplus::RectF pill(width - w - 13, 15, w, 22);
            ui::fillRoundedRect(g, pill, 6, available ? Gdiplus::Color(13, 51, 74, 110) : Gdiplus::Color(255, 240, 217));
            ui::drawTextGdip(g, pill, label.c_str(), 96, size, false,
                             available ? Gdiplus::Color(82, 97, 119) : Gdiplus::Color(150, 79, 6),
                             Gdiplus::StringAlignmentCenter, Gdiplus::StringAlignmentCenter, ui::latinFontFamily());
        }
        ui::drawTextGdip(g, Gdiplus::RectF(13, 46, width - 24, 26), tile.label, 96, 14, true,
                         ui::gpColor(ui::colors::TextPrimary));
    }
    buf.present();
}

void drawHomeCanvas(HDC dc, RECT rc, UINT dpi, bool showTrayHint) {
    ui::DoubleBuffer buf(dc, rc);
    {
        Gdiplus::Graphics g(buf.dc());
        launcherGraphics(g, dpi);
        ui::fillCanvasWash(g, Gdiplus::RectF(0, 0, kHomeClientW + 1, kHomeClientH + 1),
                           ui::colors::CanvasTop, ui::colors::CanvasBottom);
        ui::drawTextGdip(g, Gdiplus::RectF(22, 11, 340, 40), L"快捷操作", 96, 21, true,
                         ui::gpColor(ui::colors::TextPrimary));
    }

    if (showTrayHint) {
        RECT hintRc{ui::px(24, dpi), rc.bottom - ui::px(22, dpi), rc.right - ui::px(24, dpi), rc.bottom - ui::px(4, dpi)};
        ui::drawText(buf.dc(), hintRc, L"系统托盘不可用，关闭窗口将退出应用。", dpi, 11, FW_NORMAL,
                     ui::colors::TextMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    buf.present();
}

template<bool conflicts>
bool renderHomePreview(HDC dc, int dpi) {
    RECT client{0, 0, ui::px(kHomeClientW, dpi), ui::px(kHomeClientH, dpi)};
    drawHomeCanvas(dc, client, dpi, false);
    drawShortcutButton(dc, shortcutBounds(dpi), dpi, 0, conflicts ? 2 : 0);
    for (size_t i = 0; i < std::size(kLauncherTiles); ++i) {
        const RECT r = tileBounds(i, dpi);
        if (r.left < 0 || r.top < 0 || r.right > client.right || r.bottom > client.bottom) return false;
        const auto& tile = kLauncherTiles[i];
        const auto* hk = binding(tile.action);
        Hotkey sample = hk ? *hk : Hotkey{0, {}};
        sample.registered = !conflicts || (tile.action != Region && tile.action != Record);
        drawActionTile(dc, r, dpi, 0, tile, hk ? &sample : nullptr, true);
    }
    return true;
}

LRESULT CALLBACK homeProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg && msg == taskbarCreated) {
        installTray();
        return 0;
    }
    switch (msg) {
    case WM_CREATE: {
        home = window;
        ui::applyModernWindow(window, ui::colors::CanvasTop, true, ui::colors::TextBrand);
        for (auto& hk : hotkeys) {
            hk.load();
            hk.retry(window);
        }
        for (const auto& t : kLauncherTiles) {
            HWND btn = CreateWindowW(
                L"BUTTON", t.label,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 0, 0, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(t.action)),
                instance, nullptr);
            if (btn) {
                WNDPROC prev = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrW(btn, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tileBtnProc)));
                if (!origTileBtnProc) origTileBtnProc = prev;
            }
        }
        HWND shortcuts = CreateWindowW(L"BUTTON", L"快捷键", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       0, 0, 0, 0, window, HMENU(INT_PTR(manageHotkeys)), instance, nullptr);
        if (!shortcuts) return -1;
        SetWindowLongPtrW(shortcuts, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tileBtnProc));
        refreshShortcuts(window);
        layoutHome(window);
        return 0;
    }
    case WM_SHOWWINDOW:
        if (wp && unavailableCount()) {
            for (auto& hk : hotkeys) hk.retry(window);
            refreshShortcuts(window);
        }
        break;
    case WM_ERASEBKGND:
        return 1;

    case WM_DPICHANGED: {
        RECT r = *reinterpret_cast<RECT*>(lp);
        SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER);
        layoutHome(window);
        return 0;
    }

    case WM_SETTINGCHANGE:
        if (lp && !wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet")) refreshTray();
        break;
    case WM_DISPLAYCHANGE:
        refreshTray();
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rc{};
        GetClientRect(window, &rc);
        UINT dpi = ui::windowDpi(window);

        drawHomeCanvas(dc, rc, dpi, !tray.hWnd);
        EndPaint(window, &ps);
        return 0;
    }

    case WM_DRAWITEM: {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (item.CtlID == manageHotkeys) {
            drawShortcutButton(item.hDC, item.rcItem, ui::windowDpi(window), item.itemState, unavailableCount());
            return TRUE;
        }
        if (const TileSpec* tile = findTile(static_cast<int>(item.CtlID))) {
            const UINT dpi = ui::windowDpi(window);
            const RECT r = tileBounds(tile - kLauncherTiles, dpi);
            drawActionTile(item.hDC, r, dpi, item.itemState, *tile, binding(tile->action), false);
            return TRUE;
        }
        break;
    }

    case WM_HOTKEY:
        for (const auto& hk : hotkeys) {
            if (hk.registered && hk.binding.id() == static_cast<int>(wp) &&
                hk.binding.key == HIWORD(lp) && hk.binding.mods == LOWORD(lp)) { invoke(hk.action); break; }
        }
        return 0;

    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) SendMessageW(window, WM_CLOSE, 0, 0);
        else if (LOWORD(wp) == manageHotkeys && phase == Phase::Ready) showShortcutSettings(window);
        else if (LOWORD(wp) >= Region && LOWORD(wp) <= Settings) invoke(LOWORD(wp));
        return 0;

    case captureMessage:
        if (wp != Delayed && wp == WPARAM(GetWindowLongPtrW(window, GWLP_USERDATA))) startCapture();
        return 0;
    case WM_TIMER:
        if (wp == 1 && GetWindowLongPtrW(window, GWLP_USERDATA) == Delayed) startCapture();
        return 0;

    case updateMessage: {
        std::unique_ptr<Update> update(reinterpret_cast<Update*>(lp));
        showUpdate(*update);
        return 0;
    }
    case trayMessage:
        if (lp == WM_LBUTTONUP) invoke(Open);
        if (lp == WM_RBUTTONUP && phase != Phase::Capturing) trayMenu();
        return 0;

    case WM_CLOSE:
        if (tray.hWnd) ShowWindow(window, SW_HIDE);
        else if (phase != Phase::Capturing) DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        closePins();
        if (tray.hWnd) Shell_NotifyIconW(NIM_DELETE, &tray);
        for (auto& hk : hotkeys) hk.release(window);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}
} // namespace

std::wstring shortcutDescription(int index, bool preview) {
    if (index < 0 || index >= int(std::size(hotkeys))) return {};
    const auto& hk = hotkeys[index];
    std::wstring result = shortcutName(hk.action);
    result += L"\t";
    result += hk.binding.key ? hk.binding.label() : L"未设置";
    if (preview ? (hk.action == Region || hk.action == Record) : hk.unavailable()) result += L"  ·  不可用";
    return result;
}

void manageShortcuts(HWND window, HWND button, int index) {
    if (index < 0 || index >= int(std::size(hotkeys)) || phase != Phase::Ready) return;
    bloodsnap::launcher::ShortcutRecorder recorder{window,home,hotkeys[index],hotkeys,std::size(hotkeys),shortcutName};
    recorder.run();
    if (IsWindow(button)) SetFocus(button);
    if (IsWindow(home)) refreshShortcuts(home);
}

std::wstring publishCapture(const std::wstring& temp, const wchar_t* extension) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t name[80];
    swprintf_s(name, L"BloodSnap-%04u%02u%02u-%02u%02u%02u-%03u",
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    const auto base = temp.substr(0, temp.find_last_of(L"\\/") + 1) + name;
    for (int n = 0; n < 100; ++n) {
        auto path = base + (n ? L"-" + std::to_wstring(n) : L"") + extension;
        if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return path;
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS && err != ERROR_FILE_EXISTS) break;
    }
    return {};
}

void announceSaved(const std::wstring& path) {
    previewCopy(nullptr, L"已保存到 " + editorMenu::folderName(path.substr(0, path.find_last_of(L"\\/"))));
}

// Encode once and publish without replacing any existing screenshot.
static bool quickSave(HBITMAP bitmap, const std::wstring& folder) {
    wchar_t temp[MAX_PATH]{};
    if (folder.empty() || !GetTempFileNameW(folder.c_str(), L"bss", 0, temp)) return false;
    const auto path = writePng(bitmap, temp) ? publishCapture(temp, L".png") : std::wstring();
    if (path.empty()) {
        DeleteFileW(temp);
        return false;
    }
    announceSaved(path);
    return true;
}

bool saveSelection(HWND owner, HBITMAP bitmap, const std::wstring& folder, bool ask) {
    if (!ask && quickSave(bitmap, folder)) return true;
    bool canceled = false;
    if (save(owner, bitmap, &canceled)) return !canceled;
    MessageBoxW(owner, L"保存失败，请检查保存位置。", L"BloodSnap", MB_ICONWARNING);
    return false;
}

bool deliver(HWND owner, HBITMAP cropped, CaptureAction action) {
    if (!cropped) return false;
    switch (action) {
    case CaptureAction::Copy:
        if (!copyToClipboard(cropped)) {
            MessageBoxW(owner,L"无法写入剪贴板，请重试或另存为 PNG。",L"BloodSnap",MB_ICONWARNING);
            return false;
        }
        rememberImage(cropped);
        previewCopy(cropped);
        return true;
    case CaptureAction::Pin:
        return pin(cropped);
    case CaptureAction::Ocr:
    case CaptureAction::Translate:
        showOcr(home, cropped, action == CaptureAction::Translate);
        return true;
    case CaptureAction::Formula:
        showFormula(home, cropped);
        return true;
    default:
        return false;
    }
}

bool saveImage(HWND owner, HBITMAP bitmap, bool ask) {
    if (!ask && GetKeyState(VK_SHIFT) >= 0 && quickSave(bitmap, editorMenu::defaultFolder())) return true;
    return save(owner, bitmap);
}
bool restoreImage(HBITMAP bitmap, bool asPin) { return asPin ? pin(bitmap) : copyToClipboard(bitmap); }

static int selfTest() {
    const auto b = bs_annotation_rect(9, 2, 6, 10);
    const auto h = bs_annotation_arrow(0, 0, 40, 0, 4);
    if (bs_annotation_check() || bs_stitch_check() || b.x != 6 || b.w != 3 || b.h != 8 || h.ax != 22 || h.by <= 0 ||
        bs_annotation_tool('D', 1) != BSInkHighlight) return 7;
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    DWORD len = GetTempPathW(MAX_PATH, dir);
    if (!len || len >= MAX_PATH || !GetTempFileNameW(dir, L"mss", 0, file)) return 2;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), 2, -2, 1, 32, BI_RGB, 16, 0, 0, 0, 0};
    void* bits = nullptr;
    Image sample(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    const DWORD pixels[4] = {0xff123456, 0xffffffff, 0xff234567, 0xff000000};
    if (bits) memcpy(bits, pixels, sizeof pixels);
    Image copy = sample ? duplicate(sample.get()) : Image{};
    bool ok = bits && copy && writePng(copy.get(), file);
    if (ok) {
        Gdiplus::Bitmap decoded(file);
        Gdiplus::Color color;
        ok = decoded.GetWidth() == 2 && decoded.GetHeight() == 2 &&
             decoded.GetPixel(0, 0, &color) == Gdiplus::Ok && color.GetRed() == 0x12;
    }
    DeleteFileW(file);
    return ok ? 0 : 3;
}

// Render before registering a window class, tray icon or hotkeys. No desktop
// pixels, clipboard data, user settings or network services are needed.
static int renderPreviews() {
    struct Sample { const wchar_t* name; int w, h; bool (*paint)(HDC, int); };
    const Sample samples[] = {
        {L"launcher", kHomeClientW, kHomeClientH, renderHomePreview<false>},
        {L"launcher-conflicts", kHomeClientW, kHomeClientH, renderHomePreview<true>},
        {L"settings", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<0>},
        {L"settings-capture", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<1>},
        {L"settings-ocr", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<2>},
        {L"settings-shortcuts", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<3>},
        {L"settings-services", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<4>},
        {L"settings-appearance", bsui::settingsWidth, bsui::settingsHeight, renderSettingsPage<5>},
        {L"annotations", 740, 380, renderAnnotationPreview},
        {L"editor", bsui::editorWidth, bsui::editorHeight, renderEditorPreview},
        {L"selection", 992, 520, renderSelection<0>},
        {L"detection", 992, 520, renderSelection<1>},
        {L"nested", 992, 520, renderSelection<2>},
        {L"recording", bloodsnap::win::livePreviewWidth(0), bloodsnap::win::livePreviewHeight(0), renderLive<0>},
        {L"recording-active", bloodsnap::win::livePreviewWidth(1), bloodsnap::win::livePreviewHeight(1), renderLive<1>},
        {L"recording-confirm", bloodsnap::win::livePreviewWidth(2), bloodsnap::win::livePreviewHeight(2), renderLive<2>},
        {L"longshot", bloodsnap::win::livePreviewWidth(3), bloodsnap::win::livePreviewHeight(3), renderLive<3>},
        {L"recording-paused", bloodsnap::win::livePreviewWidth(4), bloodsnap::win::livePreviewHeight(4), renderLive<4>},
        {L"recording-gif", bloodsnap::win::livePreviewWidth(5), bloodsnap::win::livePreviewHeight(5), renderLive<5>},
        {L"longshot-horizontal", bloodsnap::win::livePreviewWidth(6), bloodsnap::win::livePreviewHeight(6), renderLive<6>},
        {L"workspace", bsui::workspaceWidth, bsui::workspaceHeight, renderWorkspacePreview},
    };
    if (!CreateDirectoryW(L"BloodSnap-previews", nullptr)) return 10;
    for (int dpi : {96, 120, 144, 192}) {
        for (const auto& sample : samples) {
            const int w = ui::px(sample.w, dpi), h = ui::px(sample.h, dpi);
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            void* bits = nullptr;
            Image image(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
            if (!image || !bits) return 11;
            HDC dc = CreateCompatibleDC(nullptr);
            if (!dc) return 12;
            auto old = SelectObject(dc, image.get());
            bool ok = old && PatBlt(dc, 0, 0, w, h, WHITENESS) && sample.paint(dc, dpi);
            if (old) SelectObject(dc, old);
            DeleteDC(dc);
            wchar_t path[128];
            swprintf_s(path, L"BloodSnap-previews\\%ls-%d.png", sample.name, dpi);
            if (!ok || !writePng(image.get(), path)) return 13;
        }
    }
    return 0;
}

static int runApp(HINSTANCE app, LPWSTR args) {
    instance = app;
    // The argument keeps a relaunch from repeating. Elevated runs stay elevated.
    if (!*args && !FindWindowW(mainClass, nullptr) && !shellLaunch::elevated() &&
        shellLaunch::startedByAnotherApp() && shellLaunch::throughExplorer(L"--from-shell")) return 0;
    ULONG_PTR gdip = 0;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gdip, &input, nullptr) != Gdiplus::Ok) return 1;
    if (!wcscmp(args, L"--self-test") || !wcscmp(args, L"--debug-render")) {
        int rc = !wcscmp(args, L"--self-test") ? selfTest() : renderPreviews();
        Gdiplus::GdiplusShutdown(gdip);
        return rc;
    }

    const bool autostart = !wcscmp(args, L"--autostart");
    HANDLE guard = CreateMutexW(nullptr, FALSE, L"Local\\BloodSnap.Preview.Desktop");
    if (guard && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(mainClass, nullptr);
        if (other && !autostart) PostMessageW(other, WM_COMMAND, Open, 0);
        CloseHandle(guard);
        Gdiplus::GdiplusShutdown(gdip);
        return 0;
    }

    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    capturePrefs = loadCapturePrefs();
    ui::activeFontChoice = capturePrefs.fontChoice;
    WNDCLASSW wc{};
    wc.hInstance = app;
    wc.hIcon = LoadIconW(app, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = pinClass;
    wc.lpfnWndProc = pinProc;
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    if (!RegisterClassW(&wc)) return 4;

    wc.lpszClassName = mainClass;
    wc.lpfnWndProc = homeProc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    if (!RegisterClassW(&wc)) return 5;

    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    UINT dpi = GetDpiForSystem();
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r{0, 0, ui::px(kHomeClientW, dpi), ui::px(kHomeClientH, dpi)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    int winW = r.right - r.left;
    int winH = r.bottom - r.top;

    // Center launcher nicely on primary monitor work area
    RECT work{};
    int startX = CW_USEDEFAULT, startY = CW_USEDEFAULT;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        startX = work.left + ((work.right - work.left) - winW) / 2;
        startY = work.top + ((work.bottom - work.top) - winH) / 2;
    }

    if (!CreateWindowW(mainClass, L"BloodSnap", style, startX, startY, winW, winH,
                       nullptr, nullptr, app, nullptr)) {
        return 6;
    }

    installTray();
    if (!autostart && tray.hWnd) showHome();
    if (!wcscmp(args, L"--updated")) {
        std::thread(removeOldVersion).detach();
        previewCopy(nullptr, std::wstring(::ui(L"已更新到 ", L"已更新到 ", L"Updated to ")) + BLOODSNAP_VERSION);
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN && IsChild(home, message.hwnd)) {
            SendMessageW(message.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_TAB) {
            HWND root = GetAncestor(message.hwnd, GA_ROOT);
            wchar_t name[64]{};
            GetClassNameW(root, name, static_cast<int>(std::size(name)));
            if ((!wcscmp(name, L"BloodSnap.Ocr") || !wcscmp(name, L"BloodSnap.Translation") ||
                 !wcscmp(name, L"BloodSnap.Settings")) && IsDialogMessageW(root, &message)) continue;
        }
        if ((message.hwnd == home || IsChild(home, message.hwnd)) && IsDialogMessageW(home, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    closePins();
    if (guard) CloseHandle(guard); // The new version may only start once this is released.
    if (restartUpdated) startInstalledVersion();
    Gdiplus::GdiplusShutdown(gdip);
    return static_cast<int>(message.wParam);
}

int WINAPI wWinMain(HINSTANCE app, HINSTANCE, LPWSTR args, int) {
    try {
        HMODULE user = GetModuleHandleW(L"user32.dll");
        using SetDpiContext = BOOL (WINAPI*)(DPI_AWARENESS_CONTEXT);
        SetDpiContext setDpi = nullptr;
        FARPROC raw = GetProcAddress(user, "SetProcessDpiAwarenessContext");
        static_assert(sizeof(setDpi) == sizeof(raw));
        std::memcpy(&setDpi, &raw, sizeof setDpi);
        if (setDpi) setDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        int result = runApp(app, args);
        if (SUCCEEDED(hr)) CoUninitialize();
        return result;
    } catch (const std::exception& e) {
        wchar_t message[512];
        swprintf_s(message, L"BloodSnap 启动失败：%hs", e.what());
        MessageBoxW(nullptr, message, L"BloodSnap", MB_ICONERROR | MB_OK);
        return 1;
    } catch (const wchar_t* message) {
        MessageBoxW(nullptr, message, L"BloodSnap", MB_ICONERROR | MB_OK);
        return 1;
    } catch (...) {
        MessageBoxW(nullptr, L"BloodSnap 遇到未处理错误，程序已安全退出。", L"BloodSnap", MB_ICONERROR | MB_OK);
        return 1;
    }
}
