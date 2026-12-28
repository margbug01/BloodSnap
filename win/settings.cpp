#include "service.h"
#include "version.h"
#include "ui_theme.h"
#include "preferences.h"
#include "editor_menu.h"
#include <shellapi.h>
#include <wincred.h>
#include <algorithm>
#include <vector>
#include <string>

bool microphoneEnabled = false, systemAudioEnabled = false;
bool historyEnabled();
void historySetEnabled(bool);

namespace {
namespace theme = bloodsnap::ui;
namespace clr = bloodsnap::ui::colors;

constexpr wchar_t kRegKey[] = L"Software\\BloodSnap";
constexpr UINT kEmSetCueBanner = 0x1501;
constexpr DWORD settingsStyle = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;

RECT windowBounds(UINT dpi) {
    RECT r{0, 0, theme::px(bsui::settingsWidth, dpi), theme::px(bsui::settingsHeight, dpi)};
    AdjustWindowRectExForDpi(&r, settingsStyle, FALSE, 0, dpi);
    return r;
}

// Preserve exact legacy control IDs for automated regression tests:
// ID 2: history toggle, ID 3: endpoint edit, ID 4: model edit, ID 5: secret edit,
// ID 6: delete-key toggle, ID 7: save button, ID 8: mic toggle, ID 9: system audio toggle.
constexpr int kIdHistory  = 2;
constexpr int kIdUrl      = 3;
constexpr int kIdModel    = 4;
constexpr int kIdSecret   = 5;
constexpr int kIdDelKey   = 6;
constexpr int kIdSave     = 7;
constexpr int kIdMic      = 8;
constexpr int kIdSysAudio = 9;
constexpr int kIdCancel   = 10;
enum Page { General, Capture, Recognition, Shortcuts, Services, Appearance, PageCount, AllPages };
enum {
    Language = 11, Startup, Thumbnail, Permissions, Magnifier, Coordinates, SmartWindow,
    PenWidth, FontSize, OpenServices, Preferences, Nav, Shortcut = Nav + PageCount,
    ShortcutCount = shortcutPageSize, FontChoice = Shortcut + ShortcutCount, PrimaryKeys, ExtraKeys, SaveFolder, ControlCount
};
constexpr const wchar_t* languages[] = {L"简体中文", L"繁體中文", L"English"};
constexpr COLORREF sidebar = RGB(216, 226, 240), footer = RGB(201, 215, 235);
constexpr COLORREF secondary = RGB(71, 87, 110), accent = RGB(0, 120, 245);

Service load() {
    Service cfg;
    auto read = [](const wchar_t* name) {
        wchar_t text[1024]{};
        DWORD bytes = sizeof(text);
        if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, name, RRF_RT_REG_SZ, nullptr, text, &bytes) != ERROR_SUCCESS)
            return std::wstring();
        return std::wstring(text);
    };
    cfg.url = read(L"Endpoint");
    cfg.model = read(L"Model");
    auto lang = read(L"Language");
    LANGID id = GetUserDefaultUILanguage();
    cfg.language = lang.empty()
        ? (PRIMARYLANGID(id) == LANG_ENGLISH ? 2 : (id == 0x0404 || id == 0x0c04 || id == 0x1404) ? 1 : 0)
        : (lang == L"2" ? 2 : lang == L"1" ? 1 : 0);
    return cfg;
}

Service& currentService() {
    static Service config = load();
    return config;
}

bool store(const Service& s, const std::wstring& secret, bool remove) {
    if (!s.url.empty() && !validEndpoint(s.url)) return false;
    if (!secret.empty() || remove) {
        if (s.url.empty() || secret.find_first_of(L"\r\n") != std::wstring::npos) return false;
        std::wstring name = L"BloodSnap/" + s.url;
        if (remove) {
            if (!CredDeleteW(name.c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
                return false;
        } else {
            CREDENTIALW cred{};
            cred.Type = CRED_TYPE_GENERIC;
            cred.TargetName = name.data();
            cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
            cred.CredentialBlobSize = DWORD(secret.size() * sizeof(wchar_t));
            cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<wchar_t*>(secret.data()));
            if (!CredWriteW(&cred, 0)) return false;
        }
    }
    auto put = [](const wchar_t* name, const std::wstring& value) {
        return RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, name, REG_SZ, value.c_str(),
                               DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    };
    if (!put(L"Endpoint", s.url) || !put(L"Model", s.model) || !put(L"Language", std::to_wstring(s.language)))
        return false;
    currentService() = s;
    return true;
}

constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring startupCommand() {
    wchar_t path[MAX_PATH]{};
    DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return L"\"" + std::wstring(path) + L"\" --autostart";
}

bool startsAtLogin() {
    wchar_t value[MAX_PATH + 16]{};
    DWORD bytes = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, runKey, L"BloodSnap", RRF_RT_REG_SZ, nullptr, value, &bytes)
        == ERROR_SUCCESS && *value && startupCommand() == value;
}

bool setStartup(bool enable) {
    if (!enable) {
        if (!startsAtLogin()) return true;
        LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, L"BloodSnap");
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
    const auto command = startupCommand();
    return !command.empty() && command.size() <= MAX_PATH &&
        RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"BloodSnap", REG_SZ, command.c_str(),
                        DWORD((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

struct Draft {
    CapturePrefs capture{};
    int language = 0;
    bool startup = false, mic = false, audio = false, history = false, deleteKey = false;
    std::wstring folder;

    bool* toggle(int id) {
        switch (id) {
        case kIdHistory: return &history;
        case kIdMic: return &mic;
        case kIdSysAudio: return &audio;
        case kIdDelKey: return &deleteKey;
        case Startup: return &startup;
        case Thumbnail: return &capture.thumbnail;
        case Magnifier: return &capture.magnifier;
        case Coordinates: return &capture.coordinates;
        case SmartWindow: return &capture.smartWindow;
        default: return nullptr;
        }
    }
};

struct Control {
    Page page;
    RECT bounds;
    std::wstring title;
    const wchar_t* hint;
};

struct Group {
    Page page;
    RECT bounds;
    const wchar_t* title;
    int count;
};

bool isEdit(int id) { return id >= kIdUrl && id <= kIdSecret; }

// Positions are local to the generated sidebar, content and footer slots.
// Native child windows and the off-screen preview use the same rectangles.
struct Layout {
    UINT dpi;
    RECT side, content, bottom;
    const wchar_t* brand = nullptr;
    const wchar_t* manage = nullptr;
    const wchar_t* configure = nullptr;
    const wchar_t* privacy = nullptr;
    std::wstring autoFont;
    Control controls[ControlCount]{};
    std::vector<int> order;
    std::vector<Group> groups;

    int px(int value) const { return theme::px(value, dpi); }
    RECT rect(RECT slot, int x, int y, int w, int h) const {
        return {slot.left + px(x), slot.top + px(y), slot.left + px(x + w), slot.top + px(y + h)};
    }

    void build(UINT scale, int language) {
        dpi = scale;
        side = theme::slotRect(bsui::settingsSlots[0], dpi);
        content = theme::slotRect(bsui::settingsSlots[1], dpi);
        bottom = theme::slotRect(bsui::settingsSlots[2], dpi);
        order.clear();
        groups.clear();
        auto tr = [language](const wchar_t* zh, const wchar_t* tw, const wchar_t* en) {
            return language == 2 ? en : language == 1 ? tw : zh;
        };
        autoFont = std::wstring(tr(L"自动", L"自動", L"Auto")) + L" · " + theme::uiFontFamily(0);
        brand = tr(L"截图工作台", L"截圖工作台", L"Capture Studio");
        manage = tr(L"管理权限…", L"管理權限…", L"Manage…");
        configure = tr(L"配置服务…", L"設定服務…", L"Configure…");
        privacy = tr(L"翻译时，所选服务会收到待译文本和用于认证的密钥。",
                     L"翻譯時，所選服務會收到待譯文字和用於驗證的金鑰。",
                     L"Translations send text and the API key to the selected service.");
        const wchar_t* pages[] = {
            tr(L"通用", L"一般", L"General"), tr(L"截图", L"截圖", L"Capture"),
            tr(L"识字与翻译", L"辨識與翻譯", L"OCR & Translation"), tr(L"快捷键", L"快捷鍵", L"Shortcuts"),
            tr(L"模型与服务", L"模型與服務", L"Services"), tr(L"外观与交互", L"外觀與互動", L"Appearance")
        };
        auto add = [&](int id, Page page, RECT bounds, const wchar_t* title, const wchar_t* hint = nullptr) {
            controls[id] = {page, bounds, title, hint};
            order.push_back(id);
        };
        for (int i = 0; i < PageCount; ++i)
            add(Nav + i, AllPages, rect(side, 10, 113 + 41 * i, 170, 35), pages[i]);

        int y = 0, step = 62;
        auto group = [&](Page page, int top, int count, const wchar_t* title, int height = 62) {
            groups.push_back({page, rect(content, 30, top, 490, count * height), title, count});
            y = top;
            step = height;
        };
        auto row = [&](int id, const wchar_t* title, const wchar_t* hint) {
            const int height = std::min(56, step - 2);
            add(id, groups.back().page, rect(content, 39, y + (step - height) / 2, 472, height), title, hint);
            y += step;
        };
        group(General, 121, 3, tr(L"使用偏好", L"使用偏好", L"Preferences"));
        row(Language, tr(L"界面语言", L"介面語言", L"Language"),
            tr(L"用于设置和翻译窗口", L"用於設定與翻譯視窗", L"Settings and translation windows"));
        row(Startup, tr(L"登录时启动", L"登入時啟動", L"Open at login"),
            tr(L"登录 Windows 后在系统托盘运行 BloodSnap", L"登入 Windows 後在系統匣執行 BloodSnap",
               L"Start BloodSnap in the system tray when you sign in"));
        row(Thumbnail, tr(L"显示截图缩略图", L"顯示截圖縮圖", L"Show a thumbnail"),
            tr(L"复制截图后，在屏幕右下角短暂预览", L"複製截圖後，在螢幕右下角短暫預覽",
               L"Briefly preview copied screenshots in the lower right"));
        group(General, 356, 1, tr(L"隐私与安全", L"隱私權與安全性", L"Privacy & Security"));
        row(Permissions, tr(L"系统权限", L"系統權限", L"System permissions"),
            tr(L"在 Windows 设置中管理麦克风访问权限", L"在 Windows 設定中管理麥克風存取權限",
               L"Manage microphone access in Windows Settings"));

        group(Capture, 108, 3, tr(L"保存与选区", L"儲存與選取", L"Saving & selection"), 56);
        row(SaveFolder, tr(L"默认保存位置", L"預設儲存位置", L"Default save folder"),
            tr(L"截图和录屏直接存到这里，按住 Shift 可另选", L"截圖和錄影直接存到這裡，按住 Shift 可另選",
               L"Captures and recordings. Hold Shift to choose."));
        row(Magnifier, tr(L"像素放大镜", L"像素放大鏡", L"Pixel magnifier"),
            tr(L"放大指针周围的画面，方便精确选取", L"放大游標周圍的畫面，方便精確選取",
               L"Enlarge the area around the pointer for precise selection"));
        row(Coordinates, tr(L"显示坐标", L"顯示座標", L"Show coordinates"),
            tr(L"在放大镜和选区尺寸旁显示坐标", L"在放大鏡和選取尺寸旁顯示座標", L"Show coordinates in the magnifier and beside the selection size"));
        group(Capture, 311, 2, tr(L"录屏音频 · 仅本次运行", L"錄影音訊 · 僅本次執行", L"Recording audio · This session only"), 56);
        row(kIdMic, tr(L"MP4 麦克风", L"MP4 麥克風", L"MP4 microphone"),
            tr(L"录制麦克风声音，默认关闭", L"錄製麥克風聲音，預設關閉", L"Record microphone audio (off by default)"));
        row(kIdSysAudio, tr(L"MP4 系统声音", L"MP4 系統聲音", L"MP4 system audio"),
            tr(L"录制电脑播放的声音，默认关闭", L"錄製電腦播放的聲音，預設關閉", L"Record desktop audio (off by default)"));

        group(Recognition, 121, 1, tr(L"文字识别", L"文字辨識", L"Text recognition"));
        row(kIdHistory, tr(L"启用识字历史记录", L"啟用辨識歷史記錄", L"Keep OCR history"),
            tr(L"仅在本次运行期间保留识字文本，关闭将清空记录", L"僅在本次執行期間保留辨識文字，關閉將清空記錄",
               L"Keep text in memory for this session. Turning this off clears it."));
        group(Recognition, 232, 1, tr(L"文本翻译", L"文字翻譯", L"Translation"));
        row(OpenServices, tr(L"翻译服务", L"翻譯服務", L"Translation service"),
            tr(L"翻译时会将待译文本发送到所选服务", L"翻譯時會將待譯文字傳送到所選服務",
               L"The selected service receives text for translation"));

        add(PrimaryKeys, Shortcuts, rect(content, 318, 39, 100, 28), tr(L"常用操作", L"常用操作", L"Common"));
        add(ExtraKeys, Shortcuts, rect(content, 418, 39, 100, 28), tr(L"更多操作", L"更多操作", L"More"));
        group(Shortcuts, 103, ShortcutCount, tr(L"点击一项，按下新快捷键。应用后立即生效。",
              L"點選一項，按下新快速鍵。套用後立即生效。", L"Select an action and press a shortcut. Apply to save immediately."), 35);
        for (int i = 0; i < ShortcutCount; ++i)
            add(Shortcut + i, Shortcuts, rect(content, 39, y + i * 35 + 2, 472, 31), L"");

        group(Services, 121, 4, tr(L"翻译服务 · OpenAI 兼容接口", L"翻譯服務 · OpenAI 相容介面", L"Translation · OpenAI-compatible API"));
        row(kIdUrl, tr(L"接口地址", L"介面位址", L"Endpoint URL"),
            tr(L"HTTPS 或本机地址", L"HTTPS 或本機位址", L"HTTPS or loopback only"));
        row(kIdModel, tr(L"模型名称", L"模型名稱", L"Model name"), L"OpenAI API · Ollama");
        row(kIdSecret, tr(L"API 密钥", L"API 金鑰", L"API key"),
            tr(L"存入 Windows 凭据管理器", L"存入 Windows 認證管理員", L"Credential Manager"));
        row(kIdDelKey, tr(L"删除已存密钥", L"刪除已存金鑰", L"Delete saved key"),
            tr(L"保存设置时删除此地址的密钥，留空且不删除则保留原值", L"儲存設定時刪除此網址的金鑰，留空且不刪除則保留原值",
               L"Delete this URL’s key on save. Otherwise a blank field keeps it."));

        group(Appearance, 121, 2, tr(L"界面与选区", L"介面與選取", L"Interface & selection"));
        row(FontChoice, tr(L"界面字体", L"介面字型", L"Font family"),
            tr(L"用于界面和文字标注，选择后即时预览", L"用於介面和文字標註，選擇後即時預覽",
               L"Live preview for UI and annotations"));
        row(SmartWindow, tr(L"智能捕获窗口", L"智慧擷取視窗", L"Window detection"),
            tr(L"悬停高亮窗口，单击选取，拖动自由框选", L"懸停標示視窗，按一下選取，拖曳自由框選", L"Click a window or drag to select an area"));
        group(Appearance, 294, 2, tr(L"截图标注", L"截圖標註", L"Annotations"));
        row(PenWidth, tr(L"画笔粗细", L"畫筆粗細", L"Pen width"),
            tr(L"设置标注的默认线宽", L"設定標註的預設線寬", L"Default stroke width for annotations"));
        row(FontSize, tr(L"文字大小", L"文字大小", L"Text size"),
            tr(L"设置文字标注的默认字号", L"設定文字標註的預設字級", L"Default size for text annotations"));

        add(Preferences, AllPages, rect(bottom, 28, 16, 146, 28), tr(L"偏好管理", L"偏好管理", L"Preferences"));
        add(kIdCancel, AllPages, rect(bottom, 294, 16, 92, 28), tr(L"取消", L"取消", L"Cancel"));
        add(kIdSave, AllPages, rect(bottom, 390, 16, 134, 28), tr(L"保存设置", L"儲存設定", L"Save Changes"));
    }
};

struct SettingsState {
    HWND win = nullptr;
    Page page = General;
    Draft draft;
    Layout layout{};
    bool originalStartup = false;
    int hover = 0;
    bool extraKeys = false;
    theme::FontGuard editFont;
    WNDPROC buttonProc = nullptr, editProc = nullptr;
};
SettingsState g;

void navIcon(Gdiplus::Graphics& gr, int index, Gdiplus::RectF bounds, bool selected) {
    using Icon = theme::Icon;
    constexpr Icon icons[] = {Icon::Gear, Icon::Region, Icon::Translate, Icon::None, Icon::None, Icon::Brush};
    constexpr COLORREF colors[] = {secondary, clr::BlueIcon, RGB(0, 150, 164), RGB(220, 128, 0),
                                   RGB(84, 78, 202), RGB(236, 47, 98)};
    auto ink = theme::gpColor(selected ? clr::TextOnAccent : colors[index]);
    if (icons[index] != Icon::None) {
        theme::drawIcon(gr, icons[index], bounds, ink);
        return;
    }
    const float u = bounds.Width / 20;
    auto box = [&](float x, float y, float w, float h) {
        return Gdiplus::RectF(bounds.X + x * u, bounds.Y + y * u, w * u, h * u);
    };
    Gdiplus::SolidBrush fill(ink);
    if (index == Shortcuts) {
        theme::strokeRoundedRect(gr, box(1, 4, 18, 12), 2 * u, ink, 1.4f * u);
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 2; ++j) gr.FillRectangle(&fill, box(3 + i * 3, 6 + j * 3, 1.7f, 1.6f));
        gr.FillRectangle(&fill, box(5, 12, 10, 1.6f));
    } else {
        for (int y : {3, 10}) {
            theme::strokeRoundedRect(gr, box(2, y, 16, 7), 1.7f * u, ink, 1.4f * u);
            gr.FillEllipse(&fill, box(13, y + 2.5f, 2, 2));
        }
    }
}

RECT editFrame(const Layout& layout, RECT row) { return layout.rect(row, 178, 12, 285, 32); }

void drawControl(HDC dc, const Layout& layout, Page page, Draft& draft, int id, RECT r,
                 bool hover = false, bool pressed = false, bool focus = false) {
    const auto& item = layout.controls[id];
    const auto dpi = layout.dpi;
    Gdiplus::Graphics gr(dc);
    theme::initGraphics(gr, true);
    auto text = [&](RECT area, const wchar_t* label, int size, int weight, COLORREF color, UINT align = DT_LEFT) {
        // Draw opaque settings text at the monitor's integer pixel size, with
        // the same Windows hinting and face selection as the native controls.
        HDC target = gr.GetHDC();
        if (!target) return;
        auto face = theme::uiFontFamily(draft.capture.fontChoice);
        if (weight == FW_MEDIUM && !wcscmp(face, L"MiSans")) {
            // Medium is a separate family. Asking GDI for weight 500 on the
            // regular family can synthesize bold strokes on small Chinese text.
            if (theme::fontInstalled(2)) face = theme::fontFamilies[2];
            weight = FW_NORMAL;
        }
        theme::drawText(target, area, label, dpi, size, weight, color,
                        align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, face);
        gr.ReleaseHDC(target);
    };
    auto rounded = [&](RECT area, float radius, COLORREF fill) {
        theme::fillRoundedRect(gr, theme::toRectF(area), theme::pxf(radius, dpi), theme::gpColor(fill));
    };
    auto arrow = [&](RECT area) {
        RECT icon{area.right - layout.px(24), area.top, area.right - layout.px(8), area.bottom};
        theme::drawIcon(gr, theme::Icon::ChevronDown, theme::toRectF(icon), theme::gpColor(secondary));
    };
    const bool nav = id >= Nav && id < Shortcut;
    const bool foot = !nav && item.page == AllPages;
    const bool selected = nav && id == Nav + page;
    Gdiplus::SolidBrush base(theme::gpColor(nav ? sidebar : foot ? footer : clr::CardBg));
    gr.FillRectangle(&base, theme::toRectF(r));
    if (nav) {
        if (selected || hover || pressed)
            rounded(r, 8, pressed ? clr::AccentPressed : selected ? accent : RGB(231, 239, 250));
        navIcon(gr, id - Nav, theme::toRectF(layout.rect(r, 12, 8, 19, 19)), selected);
        text(layout.rect(r, 39, 0, 128, 35), item.title.c_str(), 13, selected ? FW_BOLD : FW_NORMAL,
             selected ? clr::TextOnAccent : clr::TextPrimary);
    } else if (foot) {
        bool save = id == kIdSave;
        rounded(r, 6, save ? (pressed ? clr::AccentPressed : hover ? clr::AccentHover : accent)
                           : (pressed ? RGB(165, 184, 211) : hover ? RGB(178, 198, 225) : RGB(187, 204, 227)));
        if (id == Preferences) {
            text(layout.rect(r, 12, 0, 108, 28), item.title.c_str(), 13, FW_MEDIUM, clr::TextPrimary);
            arrow(r);
        } else {
            text(r, item.title.c_str(), 13, save ? FW_BOLD : FW_MEDIUM, save ? clr::TextOnAccent : clr::TextPrimary, DT_CENTER);
        }
    } else if (id == PrimaryKeys || id == ExtraKeys) {
        bool active = (id == ExtraKeys) == g.extraKeys;
        rounded(r, 6, active ? accent : hover || pressed ? clr::CardHover : clr::CardBg);
        text(r, item.title.c_str(), 12, FW_SEMIBOLD, active ? clr::TextOnAccent : secondary, DT_CENTER);
    } else if (id >= Shortcut && id < Shortcut + ShortcutCount) {
        if (hover || pressed) rounded(r, 6, pressed ? clr::CardPressed : clr::CardHover);
        const auto split = item.title.find(L'\t');
        text(layout.rect(r, 9, 0, 195, 31), item.title.substr(0, split).c_str(), 13, FW_MEDIUM, clr::TextPrimary);
        if (split != std::wstring::npos) {
            auto label = item.title.substr(split + 1);
            const bool unavailable = label.find(L'·') != std::wstring::npos;
            RECT key = layout.rect(r, 208, 4, 229, 23);
            rounded(key, 5, unavailable ? RGB(255, 241, 215) : RGB(240, 244, 249));
            text(key, label.c_str(), 13, FW_MEDIUM, unavailable ? RGB(156, 78, 0) : secondary, DT_CENTER);
        }
        arrow(r);
    } else {
        bool* checked = draft.toggle(id);
        bool choice = id == Language || id == PenWidth || id == FontSize || id == FontChoice || id == SaveFolder;
        int width = checked ? 44 : isEdit(id) ? 285 : id == FontChoice ? 204 : id == Language ? 148 : 110;
        const int left = 463 - width;
        COLORREF color = id == kIdDelKey && draft.deleteKey ? clr::Danger : clr::TextPrimary;
        text(layout.rect(r, 9, 8, left - 18, 20), item.title.c_str(), 13, FW_MEDIUM, color);
        text(layout.rect(r, 9, 28, left - 18, 19), item.hint, 12, FW_NORMAL, clr::TextSecondary);
        if (checked) {
            auto track = theme::toRectF(layout.rect(r, left, 17, width, 22));
            theme::drawToggle(gr, track, *checked, hover || pressed);
        } else if (isEdit(id)) {
            theme::drawInputFrame(gr, theme::toRectF(editFrame(layout, r)), theme::pxf(6, dpi), focus);
            return;
        } else {
            RECT action = layout.rect(r, left, 15, width, 26);
            rounded(action, 6, pressed ? clr::CardBorderStrong : hover ? clr::ControlHover : RGB(237, 240, 245));
            if (choice) {
                auto value = id == Language ? std::wstring(languages[draft.language])
                    : id == SaveFolder ? editorMenu::folderName(draft.folder)
                    : id == FontChoice ? (draft.capture.fontChoice ? theme::uiFontFamily(draft.capture.fontChoice) : layout.autoFont)
                    : std::to_wstring(id == PenWidth ? draft.capture.penWidth : draft.capture.fontSize) + L" px";
                text(layout.rect(action, 11, 0, width - 38, 26), value.c_str(), 13, FW_NORMAL, clr::TextPrimary);
                arrow(action);
            } else {
                text(action, id == Permissions ? layout.manage : layout.configure, 12, FW_MEDIUM, clr::TextPrimary, DT_CENTER);
            }
        }
    }
    if (focus) {
        auto ring = theme::toRectF(r);
        ring.Inflate(-1.0f, -1.0f);
        theme::strokeRoundedRect(gr, ring, theme::pxf(6, dpi),
            theme::gpColor(selected || id == kIdSave ? clr::TextOnAccent : clr::Accent, 190), theme::pxf(1.3f, dpi));
    }
}

bool drawSettings(HDC dc, const Layout& layout, Page page, Draft& draft, HWND window) {
    const UINT dpi = layout.dpi;
    const RECT side = layout.side, content = layout.content;
    {
        Gdiplus::Graphics gr(dc);
        theme::initGraphics(gr);
        if (gr.GetLastStatus() != Gdiplus::Ok) return false;
        Gdiplus::SolidBrush panel(theme::gpColor(sidebar)), bar(theme::gpColor(footer));
        gr.FillRectangle(&panel, theme::toRectF(side));
        gr.FillRectangle(&bar, theme::toRectF(layout.bottom));
        Gdiplus::LinearGradientBrush wash(theme::toRectF(content), theme::gpColor(RGB(177, 206, 238)),
                                        theme::gpColor(RGB(222, 223, 241)), 38.0f);
        gr.FillRectangle(&wash, theme::toRectF(content));
        Gdiplus::Pen edge(Gdiplus::Color(34, 47, 72, 105));
        gr.DrawLine(&edge, (int)side.right - 1, 0, (int)side.right - 1, (int)side.bottom);
        gr.DrawLine(&edge, (int)content.left, (int)content.bottom, (int)content.right, (int)content.bottom);
        for (const auto& group : layout.groups) {
            if (group.page != page) continue;
            auto card = theme::toRectF(group.bounds);
            theme::drawCard(gr, card, theme::pxf(12, dpi), clr::CardBg, RGB(227, 234, 244));
            Gdiplus::Pen divider(theme::gpColor(clr::Divider));
            for (int i = 1; i < group.count; ++i) {
                float y = card.Y + std::round(card.Height * i / group.count);
                gr.DrawLine(&divider, card.X + layout.px(17), y, card.GetRight() - layout.px(17), y);
            }
        }
    }
    int size = layout.px(40);
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               size, size, LR_DEFAULTCOLOR));
    if (icon) {
        DrawIconEx(dc, side.left + layout.px(19), side.top + layout.px(51), icon, size, size, 0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
    }
    {
        const auto* family = theme::uiFontFamily(draft.capture.fontChoice);
        auto caption = [&](RECT area, const wchar_t* value, int size, bool bold, COLORREF color) {
            theme::drawText(dc, area, value, dpi, size, bold ? FW_BOLD : FW_NORMAL, color,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, family);
        };
        caption(layout.rect(side, 68, 47, 117, 25), L"BloodSnap", 18, true, clr::TextPrimary);
        caption(layout.rect(side, 69, 72, 112, 17), layout.brand, 11, false, secondary);
        caption(layout.rect(side, 23, 451, 155, 19), L"BloodSnap  " BLOODSNAP_VERSION, 11, false, secondary);
        caption(layout.rect(content, 33, 37, 470, 35), layout.controls[Nav + page].title.c_str(), 23, true, clr::TextPrimary);
        for (const auto& group : layout.groups) {
            if (group.page == page)
                caption(layout.rect(group.bounds, 5, -29, 480, 20), group.title, 12, true, secondary);
        }
        if (page == Services)
            caption(layout.rect(content, 35, 381, 480, 28), layout.privacy, 12, false, secondary);
    }
    // Real windows paint button children in WM_DRAWITEM. The preview has no HWNDs.
    for (int id : layout.order) {
        const auto& item = layout.controls[id];
        if (item.page != page && item.page != AllPages) continue;
        if (!window || isEdit(id))
            drawControl(dc, layout, page, draft, id, item.bounds, false, false, window && GetFocus() == GetDlgItem(window, id));
    }
    return true;
}

void refreshShortcuts(HWND w) {
    for (int i = 0; i < ShortcutCount; ++i) {
        auto& title = g.layout.controls[Shortcut + i].title;
        title = shortcutDescription(i + (g.extraKeys ? ShortcutCount : 0));
        SetDlgItemTextW(w, Shortcut + i, title.c_str());
        InvalidateRect(GetDlgItem(w, Shortcut + i), nullptr, FALSE);
    }
}

void placeControls(HWND w) {
    if (g.page == Shortcuts) refreshShortcuts(w);
    for (int id : g.layout.order) {
        HWND child = GetDlgItem(w, id);
        const auto& item = g.layout.controls[id];
        if (item.page != AllPages && item.page != g.page) {
            ShowWindow(child, SW_HIDE);
            continue;
        }
        RECT r = item.bounds;
        if (isEdit(id)) {
            r = editFrame(g.layout, r);
            InflateRect(&r, -g.layout.px(8), -g.layout.px(6));
        }
        SetWindowPos(child, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void selectPage(HWND w, Page page) {
    g.page = page;
    g.hover = 0;
    SetFocus(GetDlgItem(w, Nav + page));
    placeControls(w);
}

LRESULT CALLBACK childProc(HWND child, UINT msg, WPARAM wp, LPARAM lp) {
    const int id = GetDlgCtrlID(child);
    const bool edit = isEdit(id);
    HWND w = GetParent(child);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) { SendMessageW(w, WM_CLOSE, 0, 0); return 0; }
        if (wp == VK_RETURN) {
            SendMessageW(edit ? GetDlgItem(w, kIdSave) : child, BM_CLICK, 0, 0);
            return 0;
        }
        if (id >= Nav && id < Shortcut && (wp == VK_UP || wp == VK_DOWN)) {
            selectPage(w, Page((id - Nav + (wp == VK_UP ? PageCount - 1 : 1)) % PageCount));
            return 0;
        }
    }
    if (edit) return CallWindowProcW(g.editProc, child, msg, wp, lp);
    switch (msg) {
    case BM_GETCHECK:
        if (auto checked = g.draft.toggle(id)) return *checked ? BST_CHECKED : BST_UNCHECKED;
        break;
    case BM_SETCHECK:
        if (auto checked = g.draft.toggle(id)) {
            *checked = wp == BST_CHECKED;
            InvalidateRect(child, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE:
        if (g.hover != id) {
            g.hover = id;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, child, 0};
            TrackMouseEvent(&track);
            InvalidateRect(child, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (g.hover == id) {
            g.hover = 0;
            InvalidateRect(child, nullptr, FALSE);
        }
        break;
    }
    return CallWindowProcW(g.buttonProc, child, msg, wp, lp);
}

bool createControls(HWND w) {
    const auto& config = settings();
    g.layout.build(theme::windowDpi(w), config.language);
    g.draft = {capturePrefs, config.language, startsAtLogin(), microphoneEnabled, systemAudioEnabled, historyEnabled(), false,
               editorMenu::defaultFolder()};
    g.originalStartup = g.draft.startup;
    g.editFont.reset(theme::createFont(g.layout.dpi, 13));
    for (int id : g.layout.order) {
        const auto& item = g.layout.controls[id];
        HWND child;
        if (isEdit(id)) {
            const wchar_t* value = id == kIdUrl ? config.url.c_str() : id == kIdModel ? config.model.c_str() : L"";
            const wchar_t* cue = id == kIdUrl ? L"https://api.example.com/v1/chat/completions" : id == kIdModel ? L"gpt-4o-mini"
                : ui(L"留空保留现有密钥", L"留空保留現有金鑰", L"Leave blank to keep existing key");
            child = theme::createFlatEdit(w, id, id == kIdSecret ? ES_PASSWORD : 0, value);
            if (!child) return false;
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(g.editFont.handle), FALSE);
            SendMessageW(child, EM_SETLIMITTEXT, 1000, 0);
            SendMessageW(child, kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM>(cue));
        } else {
            child = CreateWindowW(L"BUTTON", item.title.c_str(), WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                                  0, 0, 0, 0, w, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            if (!child) return false;
        }
        auto& original = isEdit(id) ? g.editProc : g.buttonProc;
        original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(childProc)));
        if (!original) return false;
    }
    placeControls(w);
    return true;
}

void refreshEditFont(HWND w) {
    theme::FontGuard font(g.layout.dpi, 13, FW_NORMAL, theme::uiFontFamily(g.draft.capture.fontChoice));
    for (int id : {kIdUrl, kIdModel, kIdSecret})
        SendDlgItemMessageW(w, id, WM_SETFONT, reinterpret_cast<WPARAM>(font.handle), TRUE);
    g.editFont = std::move(font);
}

void chooseValue(HWND w, int id) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto& draft = g.draft;
    int& choice = id == Language ? draft.language : id == FontChoice ? draft.capture.fontChoice
        : id == PenWidth ? draft.capture.penWidth : draft.capture.fontSize;
    const int first = id == Language ? 0 : id == PenWidth ? 1 : 12;
    const int last = id == Language ? 2 : id == PenWidth ? 18 : 64;
    if (id == Preferences) {
        AppendMenuW(menu, MF_STRING, 1, ui(L"恢复缩略图、选区、字体和标注默认值", L"還原縮圖、選取、字型和標註預設值",
                                         L"Reset thumbnail, selection, font and annotation defaults"));
    } else if (id == FontChoice) {
        for (int i = 0; i < theme::fontCount; ++i) {
            if (i && !theme::fontInstalled(i)) continue;
            AppendMenuW(menu, MF_STRING | (i == choice ? MF_CHECKED : 0), i + 1,
                        i ? theme::fontFamilies[i] : g.layout.autoFont.c_str());
        }
    } else {
        for (int i = first; i <= last; ++i) {
            UINT flags = MF_STRING | (i == choice ? MF_CHECKED : 0);
            if (i > first && (i - first) % 14 == 0 && id == FontSize) flags |= MF_MENUBARBREAK;
            auto label = id == Language ? std::wstring(languages[i]) : std::to_wstring(i) + L" px";
            AppendMenuW(menu, flags, i + 1, label.c_str());
        }
    }
    RECT r{};
    GetWindowRect(GetDlgItem(w, id), &r);
    const bool reset = id == Preferences;
    int result = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | (reset ? TPM_LEFTALIGN : TPM_RIGHTALIGN),
                                reset ? r.left : r.right - g.layout.px(9), r.bottom, 0, w, nullptr);
    DestroyMenu(menu);
    if (!result) return;
    if (reset) draft.capture = CapturePrefs{};
    else choice = result - 1;
    if (reset || id == FontChoice) refreshEditFont(w);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void saveSettings(HWND w) {
    auto& draft = g.draft;
    Service s{readText(GetDlgItem(w, kIdUrl)), readText(GetDlgItem(w, kIdModel)), draft.language};
    auto secret = readText(GetDlgItem(w, kIdSecret));
    const auto& original = settings();
    const bool changed = s.url != original.url || s.model != original.model || s.language != original.language
        || !secret.empty() || draft.deleteKey;
    const bool saved = !changed || store(s, secret, draft.deleteKey);
    SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
    if (!saved) {
        selectPage(w, Services);
        MessageBoxW(w, ui(L"保存失败，请检查服务地址和系统凭据权限。", L"儲存失敗，請檢查服務網址和認證權限。",
                          L"Check the service URL and credential permissions."), L"BloodSnap", MB_ICONWARNING);
        return;
    }
    // A retry after a later write failure must not apply this secret to another URL.
    SetDlgItemTextW(w, kIdSecret, L"");
    CheckDlgButton(w, kIdDelKey, BST_UNCHECKED);
    if (draft.startup != g.originalStartup && !setStartup(draft.startup)) {
        selectPage(w, General);
        MessageBoxW(w, ui(L"无法更改登录启动项。", L"無法變更登入啟動項目。", L"Could not update the Windows startup entry."),
                    L"BloodSnap", MB_ICONWARNING);
        return;
    }
    g.originalStartup = draft.startup;
    if (!saveCapturePrefs(draft.capture)) {
        MessageBoxW(w, ui(L"无法保存截图偏好。", L"無法儲存截圖偏好。", L"Could not save capture preferences."),
                    L"BloodSnap", MB_ICONWARNING);
        return;
    }
    capturePrefs = draft.capture;
    if (draft.folder != editorMenu::defaultFolder() && !editorMenu::setDefaultFolder(draft.folder)) {
        selectPage(w, Capture);
        MessageBoxW(w, ui(L"无法设置默认目录，请检查路径长度和权限。", L"無法設定預設目錄，請檢查路徑長度和權限。",
                          L"Could not set the default folder. Check the path length and permissions."),
                    L"BloodSnap", MB_ICONWARNING);
        return;
    }
    if (theme::activeFontChoice != capturePrefs.fontChoice) {
        theme::activeFontChoice = capturePrefs.fontChoice;
        EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
            wchar_t name[64]{};
            GetClassNameW(window, name, int(std::size(name)));
            if (!wcsncmp(name, L"BloodSnap.", 10)) {
                SendMessageW(window, theme::fontChangedMessage, 0, 0);
                RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
            }
            return TRUE;
        }, 0);
    }
    microphoneEnabled = draft.mic;
    systemAudioEnabled = draft.audio;
    historySetEnabled(draft.history);
    DestroyWindow(w);
}

void clicked(HWND w, int id) {
    if (id >= Nav && id < Shortcut) selectPage(w, Page(id - Nav));
    else if (id == PrimaryKeys || id == ExtraKeys) {
        g.extraKeys = id == ExtraKeys;
        refreshShortcuts(w);
        InvalidateRect(GetDlgItem(w, PrimaryKeys), nullptr, FALSE);
        InvalidateRect(GetDlgItem(w, ExtraKeys), nullptr, FALSE);
    } else if (id >= Shortcut && id < Shortcut + ShortcutCount) {
        manageShortcuts(w, GetDlgItem(w, id), id - Shortcut + (g.extraKeys ? ShortcutCount : 0));
        if (IsWindow(w)) refreshShortcuts(w);
    } else if (auto checked = g.draft.toggle(id)) {
        CheckDlgButton(w, id, *checked ? BST_UNCHECKED : BST_CHECKED);
    } else if (id == Language || id == PenWidth || id == FontSize || id == FontChoice || id == Preferences) {
        chooseValue(w, id);
    } else if (id == SaveFolder) {
        auto path = editorMenu::browse(w);
        if (path.empty() || !IsWindow(w)) return;
        g.draft.folder = std::move(path);
        InvalidateRect(GetDlgItem(w, id), nullptr, FALSE);
    } else if (id == Permissions) {
        auto result = ShellExecuteW(w, L"open", L"ms-settings:privacy-microphone", nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
            MessageBoxW(w, ui(L"无法打开 Windows 麦克风隐私设置。", L"無法開啟 Windows 麥克風隱私權設定。",
                              L"Could not open Windows microphone privacy settings."), L"BloodSnap", MB_ICONWARNING);
    } else if (id == OpenServices) selectPage(w, Services);
    else if (id == kIdSave) saveSettings(w);
    else if (id == kIdCancel) DestroyWindow(w);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        theme::applyModernWindow(w, sidebar, true);
        return createControls(w) ? 0 : -1;
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, clr::TextPrimary);
        SetBkColor(dc, clr::InputBg);
        return reinterpret_cast<LRESULT>(theme::whiteBrush());
    }
    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        const RECT bounds = windowBounds(HIWORD(wp));
        SetWindowPos(w, nullptr, suggested->left, suggested->top,
                     bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g.layout.build(HIWORD(wp), settings().language);
        refreshEditFont(w);
        placeControls(w);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto& d = *reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (d.CtlType != ODT_BUTTON || d.CtlID >= ControlCount) break;
        theme::DoubleBuffer buf(d.hDC, d.rcItem);
        drawControl(buf.dc(), g.layout, g.page, g.draft, d.CtlID, buf.bounds(), g.hover == int(d.CtlID),
                    d.itemState & ODS_SELECTED, (d.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS);
        return TRUE;
    }
    case WM_LBUTTONDOWN:
        if (g.page == Services) {
            POINT point{short(LOWORD(lp)), short(HIWORD(lp))};
            for (int id : {kIdUrl, kIdModel, kIdSecret})
                if (PtInRect(&g.layout.controls[id].bounds, point)) SetFocus(GetDlgItem(w, id));
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(w);
        else if (wp == VK_RETURN) saveSettings(w);
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (isEdit(id)) {
            if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(w, &g.layout.controls[id].bounds, FALSE);
        } else if (code == BN_CLICKED) clicked(w, id);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(w, &ps);
        RECT r{};
        GetClientRect(w, &r);
        theme::DoubleBuffer buf(target, r);
        drawSettings(buf.dc(), g.layout, g.page, g.draft, w);
        buf.present();
        EndPaint(w, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        g = SettingsState{};
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace

bool renderSettingsPreview(HDC dc, int dpi, int page) {
    if (!dc || dpi <= 0 || page < 0 || page >= PageCount) return false;
    Layout layout{};
    layout.build(dpi, 0);
    Draft demo{};
    demo.folder = editorMenu::folder(FOLDERID_Downloads);
    if (page == Shortcuts) {
        for (int i = 0; i < ShortcutCount; ++i)
            layout.controls[Shortcut + i].title = shortcutDescription(i, true);
    }
    return drawSettings(dc, layout, Page(page), demo, nullptr);
}

const Service& settings() { return currentService(); }

const wchar_t* ui(const wchar_t* zh, const wchar_t* tw, const wchar_t* en) {
    const int language = settings().language;
    return language == 2 ? en : language == 1 ? tw : zh;
}

std::wstring readText(HWND control) {
    std::wstring value(GetWindowTextLengthW(control) + 1, 0);
    value.resize(GetWindowTextW(control, value.data(), int(value.size())));
    return value;
}

void showSettings(HWND owner) {
    if (!g.win) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW c{};
        c.lpfnWndProc = proc;
        c.hInstance = inst;
        c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        c.lpszClassName = L"BloodSnap.Settings";
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.hbrBackground = nullptr;
        RegisterClassW(&c);

        UINT dpi = theme::windowDpi(owner);
        const RECT r = windowBounds(dpi);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        const int width = r.right - r.left, height = r.bottom - r.top;
        int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
        if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const RECT work = monitor.rcWork;
            x = work.left + std::max(0L, (work.right - work.left - width) / 2);
            y = work.top + std::max(0L, (work.bottom - work.top - height) / 2);
        }
        g.win = CreateWindowW(c.lpszClassName,
                              ui(L"BloodSnap · 设置", L"BloodSnap · 設定", L"BloodSnap · Settings"),
                              settingsStyle, x, y, width, height,
                              owner, nullptr, inst, nullptr);
    }
    if (!g.win) return;
    ShowWindow(g.win, SW_SHOWNORMAL);
    SetForegroundWindow(g.win);
}

void showShortcutSettings(HWND owner) {
    showSettings(owner);
    if (g.win) selectPage(g.win, Shortcuts);
}
