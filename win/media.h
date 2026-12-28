#pragma once
#define NOMINMAX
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
    // Added pixels, zero for duplicates, -1 for lost overlap, -2 for size limit.
    int add_frame(HBITMAP frame);
    HBITMAP image() const;
    int length() const { return width_ ? int(pixels_.size()/width_) : 0; }
private:
    bool horizontal_;
    int width_=0, height_=0;
    std::vector<DWORD> pixels_;
};
enum class MediaFormat { MP4, GIF };
struct RecordingConfig { RECT bounds{}; UINT fps = 30; MediaFormat format = MediaFormat::MP4; bool audio=false; };
class RecordingSession {
public:
    RecordingSession();
    ~RecordingSession();
    RecordingSession(const RecordingSession&) = delete;
    bool start(const RecordingConfig&, const wchar_t* path, std::wstring* error = nullptr);
    bool push_frame(HBITMAP frame, std::wstring* error = nullptr);
    // Interleaved stereo 16-bit PCM at 48 kHz.
    bool push_audio(const short* samples,UINT frames);
    bool stop(std::wstring* error = nullptr);
    bool active() const { return writer_ != nullptr; }
private:
    void* writer_ = nullptr;
};

} // namespace bloodsnap::win
