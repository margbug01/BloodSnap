#pragma once
#include "editor_actions.h"
#include "preferences.h"
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace editorMenu {
using Microsoft::WRL::ComPtr;
constexpr wchar_t key[] = L"Software\\BloodSnap";

inline std::wstring folder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &raw))) return {};
    std::wstring path(raw);
    CoTaskMemFree(raw);
    return path;
}

inline std::wstring defaultFolder() {
    wchar_t path[MAX_PATH]{};
    DWORD bytes = sizeof path;
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"ScreenshotFolder", RRF_RT_REG_SZ, nullptr,
                     path, &bytes) == ERROR_SUCCESS && *path) return path;
    return folder(FOLDERID_Downloads);
}

inline bool setDefaultFolder(const std::wstring& path) {
    return !path.empty() && path.size() < MAX_PATH &&
        RegSetKeyValueW(HKEY_CURRENT_USER, key, L"ScreenshotFolder", REG_SZ, path.c_str(),
                        DWORD((path.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

// Explorer's localized name, such as 下载 for Downloads.
inline std::wstring folderName(const std::wstring& path) {
    SHFILEINFOW info{};
    if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof info, SHGFI_DISPLAYNAME) && *info.szDisplayName)
        return info.szDisplayName;
    return path.substr(path.find_last_of(L"\\/") + 1);
}

inline std::wstring browse(HWND owner) {
    ComPtr<IFileOpenDialog> dialog;
    ComPtr<IShellItem> item;
    FILEOPENDIALOGOPTIONS flags{};
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        FAILED(dialog->GetOptions(&flags)) ||
        FAILED(dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST))) return {};
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item))) return {};
    PWSTR raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) return {};
    std::wstring path(raw);
    CoTaskMemFree(raw);
    return path;
}

// Keep the current selection and annotations intact for preference changes or dismissal.
inline CaptureAction show(HWND owner, RECT anchor, std::wstring& destination) {
    HMENU menu = CreatePopupMenu(), defaults = CreatePopupMenu();
    if (!menu || !defaults) {
        if (menu) DestroyMenu(menu);
        if (defaults) DestroyMenu(defaults);
        return CaptureAction::None;
    }
    std::wstring current = defaultFolder();
    std::vector<std::wstring> folders;
    auto add = [&](const std::wstring& path, std::wstring name) {
        if (path.empty()) return;
        for (const auto& other : folders) if (!_wcsicmp(path.c_str(), other.c_str())) return;
        folders.push_back(path);
        UINT flags = MF_STRING | (!_wcsicmp(current.c_str(), path.c_str()) ? MF_CHECKED : 0);
        for (size_t i = 0; (i = name.find(L'&', i)) != std::wstring::npos; i += 2) name.insert(i, 1, L'&');
        AppendMenuW(menu, flags, folders.size(), (L"保存到" + name).c_str());
        AppendMenuW(defaults, flags, 100 + folders.size(), name.c_str());
    };
    add(folder(FOLDERID_Downloads), L"下载");
    add(folder(FOLDERID_Desktop), L"桌面");
    add(folder(FOLDERID_Pictures), L"图片");
    add(folder(FOLDERID_Documents), L"文档");
    add(current, current.substr(current.find_last_of(L"\\/") + 1));
    AppendMenuW(menu, MF_STRING, 10, L"保存到其他目录…");
    AppendMenuW(defaults, MF_STRING, 110, L"其他目录…");
    if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(defaults), L"设置默认目录")) DestroyMenu(defaults);
    AppendMenuW(menu, MF_STRING, 11, L"另存为…\tCtrl+S");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 12, L"录制选区 GIF\tAlt+点击录屏");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    auto prefs = capturePrefs;
    auto toggle = [&](int id, const wchar_t* name, bool on) {
        AppendMenuW(menu, MF_STRING | (on ? MF_CHECKED : 0), id, name);
    };
    toggle(20, L"显示坐标", prefs.coordinates);
    toggle(21, L"框选时显示放大镜", prefs.magnifier);
    toggle(22, L"智能捕获窗口", prefs.smartWindow);
    toggle(23, L"复制后显示缩略图", prefs.thumbnail);
    MapWindowPoints(owner, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
    TPMPARAMS params{sizeof(params), anchor};
    int id = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_VERTICAL,
                              anchor.right, anchor.bottom, owner, &params);
    DestroyMenu(menu);
    if (!id) return CaptureAction::None;
    if (id == 11) return CaptureAction::SaveAs;
    if (id == 12) return CaptureAction::Gif;
    if (id >= 20 && id <= 23) {
        bool* settings[] = {&prefs.coordinates, &prefs.magnifier, &prefs.smartWindow, &prefs.thumbnail};
        *settings[id - 20] = !*settings[id - 20];
        if (saveCapturePrefs(prefs)) capturePrefs = prefs;
        else MessageBoxW(owner, L"无法保存截图偏好。", L"BloodSnap", MB_ICONWARNING);
        return CaptureAction::None;
    }
    int index = id % 100;
    std::wstring path;
    if (index == 10) path = browse(owner);
    else if (index > 0 && index <= int(folders.size())) path = folders[index - 1];
    if (path.empty()) return CaptureAction::None;
    if (id >= 100) {
        if (!setDefaultFolder(path))
            MessageBoxW(owner, L"无法设置默认目录，请检查路径长度和权限。", L"BloodSnap", MB_ICONWARNING);
        return CaptureAction::None;
    }
    destination = std::move(path);
    return CaptureAction::Save;
}
} // namespace editorMenu
