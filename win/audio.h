#pragma once
#include "media.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <algorithm>

namespace bloodsnap::win {
class AudioInput {
    Microsoft::WRL::ComPtr<IAudioClient> client;
    Microsoft::WRL::ComPtr<IAudioCaptureClient> capture;
public:
    bool start(bool loopback, const wchar_t* id = nullptr) {
        stop();
        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> devices;
        Microsoft::WRL::ComPtr<IMMDevice> device;
        WAVEFORMATEX pcm{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        DWORD flags=AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if(loopback) flags|=AUDCLNT_STREAMFLAGS_LOOPBACK;
        return SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) &&
            SUCCEEDED(id ? devices->GetDevice(id,&device) : devices->GetDefaultAudioEndpoint(loopback?eRender:eCapture,eConsole,&device)) &&
            SUCCEEDED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf()))) &&
            SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,10000000,0,&pcm,nullptr)) &&
            SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) && SUCCEEDED(client->Start());
    }
    void stop() {
        if(client) client->Stop();
        capture.Reset(); client.Reset();
    }
    ~AudioInput(){ stop(); }
    // QPC timestamps from WASAPI use 100 ns units. Position packets against the
    // video clock so a silent loopback device cannot delay microphone samples.
    bool mix(short* output,LONGLONG first,UINT frames,ULONGLONG epoch,int divisor,bool muted=false) {
        if(!capture) return true;
        for(;;) {
            BYTE* bytes=nullptr; UINT count=0; DWORD flags=0; UINT64 stamp=0;
            HRESULT hr=capture->GetBuffer(&bytes,&count,&flags,nullptr,&stamp);
            if(hr==AUDCLNT_S_BUFFER_EMPTY) return true;
            if(FAILED(hr)) return false;
            LONGLONG offset=(LONGLONG(stamp)-LONGLONG(epoch))*48/10000-first;
            if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) offset=0;
            if(offset>=frames) return SUCCEEDED(capture->ReleaseBuffer(0));
            if(!muted && !(flags&AUDCLNT_BUFFERFLAGS_SILENT)) {
                const auto* samples=reinterpret_cast<const short*>(bytes);
                for(LONGLONG i=std::max(0LL,-offset);i<count && offset+i<frames;i++) {
                    for(int c=0;c<2;++c) {
                        auto& value=output[(offset+i)*2+c];
                        value=short(std::clamp(value+samples[i*2+c]/divisor,-32768,32767));
                    }
                }
            }
            if(offset+count>frames && !(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)) return SUCCEEDED(capture->ReleaseBuffer(0));
            if(FAILED(capture->ReleaseBuffer(count))) return false;
        }
    }
};
inline ULONGLONG audioClock() {
    LARGE_INTEGER now,freq; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&freq);
    return now.QuadPart/freq.QuadPart*10000000+(now.QuadPart%freq.QuadPart)*10000000/freq.QuadPart;
}
}
