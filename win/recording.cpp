#define NOMINMAX
#include "media.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <objbase.h>
#include <vector>
#include <cstring>

namespace bloodsnap::win {
namespace { struct Writer { IMFSinkWriter* sink=nullptr; DWORD stream=0; UINT w=0,h=0; }; void seterr(std::wstring* e,const wchar_t* s){if(e)*e=s;} }
RecordingSession::RecordingSession() = default;
RecordingSession::~RecordingSession(){ stop(nullptr); }
bool RecordingSession::start(const RecordingConfig& c,const wchar_t* path,std::wstring* error) {
    if(writer_) {seterr(error,L"录制已经开始");return false;} if(c.format==MediaFormat::GIF){seterr(error,L"GIF 录制尚未提供编码器，已拒绝伪支持");return false;} if(!path||!c.fps||c.bounds.right<=c.bounds.left||c.bounds.bottom<=c.bounds.top){seterr(error,L"录制区域或帧率无效");return false;}
    HRESULT hr=MFStartup(MF_VERSION); if(FAILED(hr)){seterr(error,L"Media Foundation 初始化失败");return false;}
    Writer* w=new Writer; w->w=c.bounds.right-c.bounds.left; w->h=c.bounds.bottom-c.bounds.top; fps_=c.fps;
    hr=MFCreateSinkWriterFromURL(path,nullptr,nullptr,&w->sink); IMFMediaType* out=nullptr; IMFMediaType* in=nullptr;
    if(SUCCEEDED(hr)) hr=MFCreateMediaType(&out);
    if(SUCCEEDED(hr)) {
        out->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE,w->w*w->h*4);
        MFSetAttributeSize(out,MF_MT_FRAME_SIZE,w->w,w->h);
        MFSetAttributeRatio(out,MF_MT_FRAME_RATE,c.fps,1);
        MFSetAttributeRatio(out,MF_MT_PIXEL_ASPECT_RATIO,1,1);
        hr=w->sink->AddStream(out,&w->stream);
    }
    if(SUCCEEDED(hr)) hr=MFCreateMediaType(&in);
    if(SUCCEEDED(hr)) {
        in->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32);
        MFSetAttributeSize(in,MF_MT_FRAME_SIZE,w->w,w->h);
        MFSetAttributeRatio(in,MF_MT_FRAME_RATE,c.fps,1);
        MFSetAttributeRatio(in,MF_MT_PIXEL_ASPECT_RATIO,1,1);
        hr=w->sink->SetInputMediaType(w->stream,in,nullptr);
    }
    if(SUCCEEDED(hr)) hr=w->sink->BeginWriting();
    if(out) out->Release();
    if(in) in->Release();
    if(FAILED(hr)) {
        if(w->sink) w->sink->Release();
        delete w; MFShutdown(); seterr(error,L"Media Foundation H.264 编码器不可用"); return false;
    }
    writer_=w; frame_=0; return true;
}
bool RecordingSession::push_frame(HBITMAP frame,std::wstring* error){
    Writer* w=reinterpret_cast<Writer*>(writer_); if(!w||!frame){seterr(error,L"录制未开始或帧为空");return false;} BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=w->w;bi.bmiHeader.biHeight=-static_cast<LONG>(w->h);bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;std::vector<BYTE> pixels((size_t)w->w*w->h*4);HDC dc=GetDC(nullptr);int got=GetDIBits(dc,frame,0,w->h,pixels.data(),&bi,DIB_RGB_COLORS);ReleaseDC(nullptr,dc);if(got!=static_cast<int>(w->h)){seterr(error,L"无法读取屏幕帧");return false;} IMFMediaBuffer* buf=nullptr;HRESULT hr=MFCreateMemoryBuffer((DWORD)pixels.size(),&buf);BYTE* dst=nullptr;DWORD max=0,cur=0;if(SUCCEEDED(hr))hr=buf->Lock(&dst,&max,&cur);if(SUCCEEDED(hr))memcpy(dst,pixels.data(),pixels.size());if(SUCCEEDED(hr))buf->Unlock();if(SUCCEEDED(hr))hr=buf->SetCurrentLength((DWORD)pixels.size());IMFSample* sample=nullptr;if(SUCCEEDED(hr))hr=MFCreateSample(&sample);if(SUCCEEDED(hr))hr=sample->AddBuffer(buf);if(SUCCEEDED(hr))hr=sample->SetSampleTime(frame_*10000000LL/fps_);if(SUCCEEDED(hr))hr=sample->SetSampleDuration(10000000LL/fps_);if(SUCCEEDED(hr))hr=w->sink->WriteSample(w->stream,sample);if(sample)sample->Release();if(buf)buf->Release();if(FAILED(hr)){seterr(error,L"写入 MP4 帧失败");return false;}frame_++;return true;
}
bool RecordingSession::stop(std::wstring* error){Writer* w=reinterpret_cast<Writer*>(writer_);if(!w)return true;HRESULT hr=w->sink->Finalize();w->sink->Release();delete w;writer_=nullptr;MFShutdown();if(FAILED(hr)){seterr(error,L"MP4 完成失败");return false;}return true;}
} // namespace bloodsnap::win
