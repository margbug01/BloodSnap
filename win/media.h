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
    explicit LongshotSession(bool horizontal=false);
    ~LongshotSession();
    LongshotSession(LongshotSession&&) noexcept;
    LongshotSession& operator=(LongshotSession&&) noexcept;
    // Added pixels, zero for duplicates, -1 for lost overlap, -2 for size limit, -3 for invalid input.
    int add_frame(HBITMAP frame);
    HBITMAP image(int maxWidth=0, int maxHeight=0) const;
    int length() const;
    int width() const { return horizontal_ ? length() : breadth_; }
    int height() const { return horizontal_ ? breadth_ : length(); }
    bool canUndo() const;
    bool undo();
private:
    unsigned long long session_;
    bool horizontal_;
    int breadth_=0;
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
