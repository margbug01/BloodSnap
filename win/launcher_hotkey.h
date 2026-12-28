#pragma once
#include <windows.h>
#include <string>

namespace bloodsnap::launcher {

// Assign a different ID to each choice. Registering a replacement must not
// release the working shortcut until the new combination has been claimed.
struct Hotkey {
    int action;
    UINT key;
    UINT original;
    UINT mods = original;
    bool registered = false;

    static constexpr UINT choices[] = {MOD_ALT, MOD_ALT | MOD_SHIFT,
                                        MOD_CONTROL | MOD_ALT, MOD_CONTROL | MOD_SHIFT};
    static constexpr wchar_t path[] = L"Software\\BloodSnap\\Hotkeys";
    int id(UINT modifiers) const { return action + 100 * modifiers; }
    std::wstring label(UINT modifiers) const {
        std::wstring result;
        if (modifiers & MOD_CONTROL) result += L"Ctrl+";
        if (modifiers & MOD_ALT) result += L"Alt+";
        if (modifiers & MOD_SHIFT) result += L"Shift+";
        return result + static_cast<wchar_t>(key);
    }
    std::wstring label() const { return label(mods); }

    void load() {
        DWORD stored = 0, size = sizeof stored;
        if (RegGetValueW(HKEY_CURRENT_USER, path, std::to_wstring(action).c_str(),
                         RRF_RT_REG_DWORD, nullptr, &stored, &size) != ERROR_SUCCESS) return;
        for (UINT choice : choices) if (choice == stored) mods = choice;
    }
    bool retry(HWND window) {
        if (registered) return true;
        registered = RegisterHotKey(window, id(mods), mods | MOD_NOREPEAT, key) != FALSE;
        return registered;
    }
    void release(HWND window) {
        if (registered) UnregisterHotKey(window, id(mods));
        registered = false;
    }
    enum class Result { Ok, Unavailable, SaveFailed };
    Result change(HWND window, UINT choice) {
        if (mods == choice) return retry(window) ? Result::Ok : Result::Unavailable;
        if (!RegisterHotKey(window, id(choice), choice | MOD_NOREPEAT, key)) return Result::Unavailable;
        DWORD value = choice;
        if (RegSetKeyValueW(HKEY_CURRENT_USER, path, std::to_wstring(action).c_str(),
                            REG_DWORD, &value, sizeof value) != ERROR_SUCCESS) {
            UnregisterHotKey(window, id(choice));
            return Result::SaveFailed;
        }
        release(window);
        mods = choice;
        registered = true;
        return Result::Ok;
    }
};
} // namespace bloodsnap::launcher
