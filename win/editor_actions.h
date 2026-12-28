#pragma once
#include <windows.h>
#include <string>

// Live actions return the selected screen coordinates after closing the overlay.
// Image actions deliver the flattened bitmap while its backing store is alive.
enum class CaptureAction { None, Copy, SaveAs, Pin, Ocr, Translate, Formula, Longshot, Record, Gif, Save };

inline bool liveAction(CaptureAction action) {
    return action == CaptureAction::Longshot || action == CaptureAction::Record || action == CaptureAction::Gif;
}

CaptureAction editCapture(HINSTANCE, HBITMAP, RECT, bool, CaptureAction, RECT&);
bool deliver(HWND, HBITMAP, CaptureAction);
bool saveSelection(HWND, HBITMAP, const std::wstring&, bool);
// Saves to the default folder. Holding Shift, ask, or a failed write opens the dialog.
bool saveImage(HWND, HBITMAP, bool ask = false);
// Renames a finished temporary file in place without replacing another capture.
// Returns the new path, or an empty string.
std::wstring publishCapture(const std::wstring& temp, const wchar_t* extension);
void announceSaved(const std::wstring& path);
