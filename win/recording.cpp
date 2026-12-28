#include "media.h"
#include <gdiplus.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>
#include <cstdio>

namespace bloodsnap::win {
namespace {
using Microsoft::WRL::ComPtr;
bool fail(std::wstring* error,const wchar_t* message) {
    if(error) *error=message;
    return false;
}
struct Writer {
    ComPtr<IMFSinkWriter> sink;
    DWORD stream=0,audioStream=DWORD(-1);
    LONGLONG audioFrames=0;
    int w=0,h=0;
    UINT fps=0;
    ULONGLONG start=0;
    LONGLONG last=-1;
    bool mf=false;
    FILE* gif=nullptr;
    ~Writer() {
        if(gif) fclose(gif);
        sink.Reset();
        if(mf) MFShutdown();
    }
    HRESULT init(const wchar_t* path,bool audio) {
        HRESULT hr=MFStartup(MF_VERSION);
        if(FAILED(hr)) return hr;
        mf=true;
        hr=MFCreateSinkWriterFromURL(path,nullptr,nullptr,&sink);
        for(bool output:{true,false}) {
            ComPtr<IMFMediaType> type;
            if(SUCCEEDED(hr)) hr=MFCreateMediaType(&type);
            if(FAILED(hr)) return hr;
            type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
            type->SetGUID(MF_MT_SUBTYPE,output ? MFVideoFormat_H264 : MFVideoFormat_RGB32);
            type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
            MFSetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,w,h);
            MFSetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,fps,1);
            MFSetAttributeRatio(type.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1);
            if(output) {
                type->SetUINT32(MF_MT_AVG_BITRATE,std::max(512000,w*h*5));
                hr=sink->AddStream(type.Get(),&stream);
            } else hr=sink->SetInputMediaType(stream,type.Get(),nullptr);
        }
        if(audio) for(bool output:{true,false}) {
            ComPtr<IMFMediaType> type;
            if(SUCCEEDED(hr)) hr=MFCreateMediaType(&type);
            if(FAILED(hr)) return hr;
            type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio);
            type->SetGUID(MF_MT_SUBTYPE,output ? MFAudioFormat_AAC : MFAudioFormat_PCM);
            type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2);
            type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,48000);
            type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16);
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,output?16000:192000);
            if(output) hr=sink->AddStream(type.Get(),&audioStream);
            else {
                type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4);
                hr=sink->SetInputMediaType(audioStream,type.Get(),nullptr);
            }
        }
        return FAILED(hr) ? hr : sink->BeginWriting();
    }
    bool videoFrame(HBITMAP frame,LONGLONG time) {
        const DWORD size=w*h*4;
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* dst=nullptr;
        if(FAILED(MFCreateMemoryBuffer(size,&buffer)) || FAILED(buffer->Lock(&dst,nullptr,nullptr))) return false;
        BITMAPINFO bi{};
        // RGB32 in Media Foundation defaults to bottom-up rows.
        bi.bmiHeader={sizeof(BITMAPINFOHEADER),w,h,1,32,BI_RGB,size,0,0,0,0};
        HDC dc=GetDC(nullptr);
        int rows=GetDIBits(dc,frame,0,h,dst,&bi,DIB_RGB_COLORS);
        ReleaseDC(nullptr,dc);
        buffer->Unlock();
        return rows==h && SUCCEEDED(buffer->SetCurrentLength(size)) && SUCCEEDED(MFCreateSample(&sample)) &&
            SUCCEEDED(sample->AddBuffer(buffer.Get())) && SUCCEEDED(sample->SetSampleTime(time)) &&
            SUCCEEDED(sample->SetSampleDuration(10000000LL/fps)) && SUCCEEDED(sink->WriteSample(stream,sample.Get()));
    }
    // Use Windows' GIF quantizer and LZW encoder. Move its global palette into each
    // frame's local table so frames with different colors can share one stream.
    bool gifFrame(HBITMAP frame,LONGLONG time) {
        ComPtr<IStream> data;
        if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&data))) return false;
        Gdiplus::Bitmap bitmap(frame,nullptr);
        const CLSID encoder{0x557cf402,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        if(bitmap.Save(data.Get(),&encoder,nullptr)!=Gdiplus::Ok) return false;
        STATSTG stat{};
        if(FAILED(data->Stat(&stat,STATFLAG_NONAME)) || stat.cbSize.QuadPart>64000000) return false;
        std::vector<BYTE> bytes(stat.cbSize.LowPart);
        ULONG n=0;
        if(FAILED(data->Seek({},STREAM_SEEK_SET,nullptr)) || FAILED(data->Read(bytes.data(),DWORD(bytes.size()),&n)) || n<25 || bytes[n-1]!=0x3b) return false;
        size_t palette=(bytes[10]&128) ? 6u<<(bytes[10]&7) : 0;
        size_t pos=13+palette;
        while(pos+2<n && bytes[pos]==0x21) {
            pos+=2;
            while(pos<n && bytes[pos]) pos+=1+bytes[pos];
            ++pos;
        }
        if(pos+11>=n || bytes[pos]!=0x2c) return false;
        if(last<0) {
            fwrite("GIF89a",1,6,gif);
            fwrite(bytes.data()+6,1,4,gif);
            fwrite("\x70\0\0\x21\xff\x0bNETSCAPE2.0\x03\x01\0\0\0",1,22,gif);
        }
        int delay=last<0 ? 100/int(fps) : int(std::clamp<LONGLONG>((time-last+50000)/100000,2,65535));
        fwrite("\x21\xf9\x04\x04",1,4,gif);
        fputc(delay&255,gif); fputc(delay>>8,gif); fputc(0,gif); fputc(0,gif);
        fwrite(bytes.data()+pos,1,9,gif);
        BYTE flags=bytes[pos+9];
        if(flags&128) fputc(flags,gif);
        else {
            if(!palette) return false;
            fputc((flags&0x40)|128|(bytes[10]&7),gif);
            fwrite(bytes.data()+13,1,palette,gif);
        }
        fwrite(bytes.data()+pos+10,1,n-pos-11,gif);
        return !ferror(gif);
    }
};
}
RecordingSession::RecordingSession()=default;
RecordingSession::~RecordingSession(){ stop(); }
bool RecordingSession::start(const RecordingConfig& c,const wchar_t* path,std::wstring* error) {
    if(active() || !path || !*path || !c.fps || c.fps>60) return fail(error,L"录制参数无效");
    auto writer=std::make_unique<Writer>();
    int w=c.bounds.right-c.bounds.left,h=c.bounds.bottom-c.bounds.top;
    if(w<16 || h<16 || w>8192 || h>8192 || 1LL*w*h>16000000) return fail(error,L"请缩小录制区域，最小尺寸为 16 × 16。");
    writer->w=w; writer->h=h; writer->fps=c.fps;
    if(c.format==MediaFormat::GIF) {
        writer->gif=_wfopen(path,L"wb");
        if(!writer->gif) return fail(error,L"无法创建 GIF 文件");
    } else if((w|h)&1 || FAILED(writer->init(path,c.audio))) return fail(error,L"无法启动 H.264，请检查媒体功能包、文件路径和选区尺寸。");
    writer_=writer.release(); return true;
}
bool RecordingSession::push_frame(HBITMAP frame,std::wstring* error,LONGLONG timestamp) {
    auto writer=static_cast<Writer*>(writer_);
    BITMAP bm{};
    if(!writer || !GetObjectW(frame,sizeof bm,&bm) || bm.bmWidth!=writer->w || bm.bmHeight!=writer->h) return fail(error,L"录制画面尺寸不匹配");
    auto now=GetTickCount64();
    if(writer->last<0) writer->start=now;
    if(timestamp < 0) timestamp = (now - writer->start) * 10000;
    LONGLONG time=std::max(writer->last+1, timestamp);
    if(!(writer->gif ? writer->gifFrame(frame,time) : writer->videoFrame(frame,time))) return fail(error,L"写入录制帧失败");
    writer->last=time; return true;
}
bool RecordingSession::push_audio(const short* samples,UINT frames) {
    auto writer=static_cast<Writer*>(writer_);
    if(!writer || writer->audioStream==DWORD(-1) || !samples || !frames || frames>48000) return false;
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE* dst=nullptr;
    if(FAILED(MFCreateMemoryBuffer(frames*4,&buffer)) || FAILED(buffer->Lock(&dst,nullptr,nullptr))) return false;
    memcpy(dst,samples,frames*4);
    buffer->Unlock();
    LONGLONG start=writer->audioFrames*10000000/48000;
    writer->audioFrames+=frames;
    return SUCCEEDED(buffer->SetCurrentLength(frames*4)) && SUCCEEDED(MFCreateSample(&sample)) &&
        SUCCEEDED(sample->AddBuffer(buffer.Get())) && SUCCEEDED(sample->SetSampleTime(start)) &&
        SUCCEEDED(sample->SetSampleDuration(writer->audioFrames*10000000/48000-start)) &&
        SUCCEEDED(writer->sink->WriteSample(writer->audioStream,sample.Get()));
}
bool RecordingSession::stop(std::wstring* error) {
    std::unique_ptr<Writer> writer(static_cast<Writer*>(writer_));
    writer_=nullptr;
    if(!writer) return true;
    bool ok;
    if(writer->gif) {
        ok=fputc(0x3b,writer->gif)!=EOF;
        if(fclose(writer->gif)) ok=false;
        writer->gif=nullptr;
    } else ok=SUCCEEDED(writer->sink->Finalize());
    return (ok && writer->last>=0) || fail(error,L"未能完成录制文件，请检查可用磁盘空间。");
}
}
