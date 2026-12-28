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
