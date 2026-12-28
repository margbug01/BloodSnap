#pragma once
#include <windows.h>
#include <string>

namespace bloodsnap::launcher {

struct Chord {
    UINT key = 0, mods = 0;
    bool operator==(Chord other) const { return key == other.key && mods == other.mods; }
    bool valid() const {
        if (!key) return !mods; // explicitly unassigned
        if (mods & ~(MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN)) return false;
        // Windows reserves F12 for debuggers. Require a modifier for ordinary keys.
        if (key == VK_F12) return false;
        if ((key >= VK_F1 && key <= VK_F24) || key == VK_SNAPSHOT) return true;
        if (!mods) return false;
        return (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') ||
               (key >= VK_NUMPAD0 && key <= VK_DIVIDE) || (key >= VK_SPACE && key <= VK_DOWN) ||
               key == VK_INSERT || key == VK_DELETE || key == VK_BACK || key == VK_RETURN ||
               key == VK_TAB || key == VK_PAUSE || (key >= VK_OEM_1 && key <= VK_OEM_3) ||
               (key >= VK_OEM_4 && key <= VK_OEM_8) || key == VK_OEM_102;
    }
    // A distinct ID for each key combination lets us claim a replacement first.
    int id() const { return int(0x1000 + (mods << 8) + key); }
    std::wstring label() const {
        if (!key) return {};
        std::wstring result;
        if (mods & MOD_CONTROL) result += L"Ctrl+";
        if (mods & MOD_ALT) result += L"Alt+";
        if (mods & MOD_SHIFT) result += L"Shift+";
        if (mods & MOD_WIN) result += L"Win+";
        if (key >= VK_F1 && key <= VK_F24) return result + L"F" + std::to_wstring(key - VK_F1 + 1);
        if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return result + wchar_t(key);
        if (key == VK_SNAPSHOT) return result + L"PrtSc";
        if (key == VK_PRIOR) return result + L"PgUp";
        if (key == VK_NEXT) return result + L"PgDn";
        UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
        wchar_t name[64]{};
        if (scan && GetKeyNameTextW(((scan & 255) << 16) | ((scan >> 8) == 0xe0 ? 1 << 24 : 0), name, 64))
            return result + name;
        return result + L"VK" + std::to_wstring(key);
    }
};

struct Hotkey {
    int action;
    Chord original;
    Chord binding = original;
    bool registered = false;
    bool unavailable() const { return binding.key && !registered; }
    static constexpr wchar_t path[] = L"Software\\BloodSnap\\Hotkeys";
    static constexpr DWORD custom = 0x10000;
    void load() {
        DWORD stored = 0, size = sizeof stored;
        if (RegGetValueW(HKEY_CURRENT_USER, path, std::to_wstring(action).c_str(),
                         RRF_RT_REG_DWORD, nullptr, &stored, &size) != ERROR_SUCCESS) return;
        // Old releases stored only one of four modifier masks per action.
        if ((stored & 0xffff0000) == custom) {
            Chord saved{(stored >> 8) & 255, stored & 255};
            if (saved.valid()) binding = saved;
        } else if (original.key && (stored == MOD_ALT || stored == (MOD_ALT | MOD_SHIFT) ||
                   stored == (MOD_CONTROL | MOD_ALT) || stored == (MOD_CONTROL | MOD_SHIFT))) {
            binding.mods = stored;
        }
    }
    bool retry(HWND window) {
        if (!unavailable()) return true;
        registered = RegisterHotKey(window, binding.id(), binding.mods | MOD_NOREPEAT, binding.key) != FALSE;
        return registered;
    }
    void release(HWND window) {
        if (registered) UnregisterHotKey(window, binding.id());
        registered = false;
    }
    enum class Result { Ok, Invalid, Unavailable, SaveFailed };
    Result change(HWND window, Chord choice) {
        if (!choice.valid()) return Result::Invalid;
        if (binding == choice) return retry(window) ? Result::Ok : Result::Unavailable;
        if (choice.key && !RegisterHotKey(window, choice.id(), choice.mods | MOD_NOREPEAT, choice.key))
            return Result::Unavailable;
        DWORD value = custom | (choice.key << 8) | choice.mods;
        if (RegSetKeyValueW(HKEY_CURRENT_USER, path, std::to_wstring(action).c_str(),
                            REG_DWORD, &value, sizeof value) != ERROR_SUCCESS) {
            if (choice.key) UnregisterHotKey(window, choice.id());
            return Result::SaveFailed;
        }
        release(window);
        binding = choice;
        registered = choice.key != 0;
        return Result::Ok;
    }
};
} // namespace bloodsnap::launcher
