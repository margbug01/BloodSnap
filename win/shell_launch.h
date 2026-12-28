#pragma once
#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>

namespace shellLaunch {
using Microsoft::WRL::ComPtr;

inline bool elevated() {
    HANDLE token = nullptr;
    TOKEN_ELEVATION value{};
    DWORD size = sizeof value;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    bool result = GetTokenInformation(token, TokenElevation, &value, size, &size) && value.TokenIsElevated;
    CloseHandle(token);
    return result;
}

// Launchers and file managers stay the parent of what they start. Task managers
// then list BloodSnap under them as soon as its window hides in the tray.
inline bool startedByAnotherApp() {
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return false;
    auto find = [&](DWORD pid, PROCESSENTRY32W& entry) {
        entry.dwSize = sizeof entry;
        for (BOOL ok = Process32FirstW(list, &entry); ok; ok = Process32NextW(list, &entry))
            if (entry.th32ProcessID == pid) return true;
        return false;
    };
    PROCESSENTRY32W self{}, parent{};
    bool result = find(GetCurrentProcessId(), self) && find(self.th32ParentProcessID, parent) &&
                  _wcsicmp(parent.szExeFile, L"explorer.exe");
    CloseHandle(list);
    return result;
}

// Ask the desktop's own Explorer to start this program, as a double-click would.
inline bool throughExplorer(const wchar_t* arguments) {
    wchar_t path[MAX_PATH]{};
    DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> desktop, background, application;
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> folder;
    ComPtr<IShellDispatch2> shell;
    VARIANT location{}, none{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long window = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))) ||
        windows->FindWindowSW(&location, &none, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH, &desktop) != S_OK ||
        FAILED(desktop.As(&services)) ||
        FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) ||
        FAILED(background.As(&folder)) || FAILED(folder->get_Application(&application)) ||
        FAILED(application.As(&shell))) return false;
    VARIANT args{};
    args.vt = VT_BSTR;
    args.bstrVal = SysAllocString(arguments);
    BSTR file = SysAllocString(path);
    AllowSetForegroundWindow(ASFW_ANY);
    bool ok = file && args.bstrVal && SUCCEEDED(shell->ShellExecute(file, args, none, none, none));
    SysFreeString(file);
    VariantClear(&args);
    return ok;
}
} // namespace shellLaunch
