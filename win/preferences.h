#pragma once
#include <windows.h>
#include <string>

struct CapturePrefs {
    bool thumbnail = false;
    bool magnifier = true;
    bool coordinates = true;
    bool smartWindow = true;
    int penWidth = 3;
    int fontSize = 19;
    int fontChoice = 0; // Automatic. Other IDs are stable indices in ui::fontFamilies.
};
extern CapturePrefs capturePrefs;
bool saveCapturePrefs(const CapturePrefs& prefs);
inline constexpr int shortcutPageSize = 9;
void showShortcutSettings(HWND owner);
std::wstring shortcutDescription(int index, bool preview = false);
void manageShortcuts(HWND settingsWindow, HWND button, int index);
