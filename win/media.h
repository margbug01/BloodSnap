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

// Recording is deliberately explicit about unsupported formats. MP4 uses Media Foundation.
enum class MediaFormat { MP4, GIF };
struct RecordingConfig { RECT bounds{}; UINT fps = 30; MediaFormat format = MediaFormat::MP4; };
class RecordingSession {
public:
    RecordingSession();
    ~RecordingSession();
    RecordingSession(const RecordingSession&) = delete;
    bool start(const RecordingConfig&, const wchar_t* path, std::wstring* error = nullptr);
    bool push_frame(HBITMAP frame, std::wstring* error = nullptr);
    bool stop(std::wstring* error = nullptr);
    bool active() const { return writer_ != nullptr; }
private:
    void* writer_ = nullptr;
    void* mediaType_ = nullptr;
    LONGLONG frame_ = 0;
    UINT fps_ = 0;
};

} // namespace bloodsnap::win
