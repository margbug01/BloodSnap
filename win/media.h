#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>

namespace bloodsnap::win {

struct CaptureOptions { RECT bounds{}; bool includeLayeredWindows = true; };

// Captures a desktop rectangle into a top-down 32-bit DIB. The caller owns the bitmap.
HBITMAP capture(const RECT& bounds);
HBITMAP capture_screen();
HBITMAP capture_region(const RECT& bounds);

// Encodes the bitmap atomically. Format is selected by the file extension (.png or .jpg/.jpeg).
bool export_image(HBITMAP bitmap, const wchar_t* path, int jpeg_quality = 92);

class LongshotSession {
public:
    explicit LongshotSession(bool horizontal=false): horizontal_(horizontal) {}
    // Added pixels, zero for duplicates, -1 for lost overlap, -2 for size limit, -3 for invalid input.
    int add_frame(HBITMAP frame);
    HBITMAP image(int maxWidth=0, int maxHeight=0) const;
    int length() const { return width_ ? int(pixels_.size()/width_) : 0; }
    int width() const { return horizontal_ ? length() : width_; }
    int height() const { return horizontal_ ? width_ : length(); }
    bool canUndo() const { return lastShift_ != 0; }
    bool undo();
private:
    bool horizontal_;
    int width_=0, height_=0, lastShift_=0;
    // Keep raw viewports separate from the composite, which loses sticky bars at seams.
    // After undo, alternate_ holds the rejected viewport until the next scroll.
    std::vector<DWORD> pixels_, overwritten_, reference_, alternate_;
};
enum class MediaFormat { MP4, GIF };
struct RecordingConfig { RECT bounds{}; UINT fps = 30; MediaFormat format = MediaFormat::MP4; bool audio=false; };
class RecordingSession {
public:
    RecordingSession();
    ~RecordingSession();
    RecordingSession(const RecordingSession&) = delete;
    bool start(const RecordingConfig&, const wchar_t* path, std::wstring* error = nullptr);
    // Optional elapsed 100 ns media time, excluding pauses and sharing the audio clock.
    bool push_frame(HBITMAP frame, std::wstring* error = nullptr, LONGLONG timestamp = -1);
    // Interleaved stereo 16-bit PCM at 48 kHz.
    bool push_audio(const short* samples,UINT frames);
    bool stop(std::wstring* error = nullptr);
    bool active() const { return writer_ != nullptr; }
private:
    void* writer_ = nullptr;
};

int livePreviewWidth(int stage);
int livePreviewHeight(int stage);
bool renderLivePreview(HDC dc, int dpi, int stage);

} // namespace bloodsnap::win
