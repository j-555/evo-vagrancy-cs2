// keep this implementation in one translation unit. Dependencies are pinned,
// vendored and licensed under external/{miniaudio,stb}.
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <propvarutil.h>
#define STB_VORBIS_HEADER_ONLY
#include "../external/stb/stb_vorbis.c"
#define MA_NO_ENCODING
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "../external/miniaudio/miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "../external/stb/stb_vorbis.c"
#undef R
#undef L
#include "audio.h"
#include "source.h"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace Music {
namespace {
using Microsoft::WRL::ComPtr;
// the stock Vorbis backend has no wide-path entry point and falls back to
// push mode (unknown duration and linear seeking). Supply a pull-mode adapter
// for Windows filenames while retaining miniaudio's converter and data source.
ma_result OpenVorbisW(void*,const wchar_t* path,const ma_decoding_backend_config* config,const ma_allocation_callbacks* allocation,ma_data_source** out) {
    if(!ma_path_extension_equal_w(path,L"ogg")) return MA_NO_BACKEND;
    FILE* file=_wfopen(path,L"rb"); if(!file) return MA_INVALID_FILE;
    auto* vorbis=(ma_stbvorbis*)ma_malloc(sizeof(ma_stbvorbis),allocation);
    if(!vorbis) { fclose(file); return MA_OUT_OF_MEMORY; }
    auto result=ma_stbvorbis_init_internal(config,vorbis);
    if(result!=MA_SUCCESS) { fclose(file); ma_free(vorbis,allocation); return result; }
    vorbis->stb=stb_vorbis_open_file(file,TRUE,nullptr,nullptr); // owns file, even on failure.
    if(!vorbis->stb) { ma_data_source_uninit(&vorbis->ds); ma_free(vorbis,allocation); return MA_INVALID_FILE; }
    vorbis->usingPushMode=MA_FALSE;
    result=ma_stbvorbis_post_init(vorbis);
    if(result!=MA_SUCCESS) { ma_stbvorbis_uninit(vorbis,allocation); ma_free(vorbis,allocation); return result; }
    *out=vorbis; return MA_SUCCESS;
}
ma_decoding_backend_vtable vorbisW={ma_decoding_backend_init__stbvorbis,ma_decoding_backend_init_file__stbvorbis,OpenVorbisW,ma_decoding_backend_init_memory__stbvorbis,ma_decoding_backend_uninit__stbvorbis};
ma_decoding_backend_vtable* customDecoders[]={&vorbisW};
class MiniDecoder final : public Decoder {
    ma_decoder decoder{};
    bool ready=false, failed=false;
    double duration=0;
public:
    explicit MiniDecoder(const std::filesystem::path& path) {
        auto config=ma_decoder_config_init(ma_format_f32,2,SampleRate);
        config.ppCustomBackendVTables=customDecoders; config.customBackendCount=1;
        ready=ma_decoder_init_file_w(path.c_str(),&config,&decoder)==MA_SUCCESS;
        ma_uint64 frames=0; if(ready && ma_decoder_get_length_in_pcm_frames(&decoder,&frames)==MA_SUCCESS) duration=(double)frames/SampleRate;
    }
    ~MiniDecoder() { if(ready) ma_decoder_uninit(&decoder); }
    bool Ready() const { return ready; }
    std::size_t Read(float* out,std::size_t frames) override {
        ma_uint64 read=0; auto result=ma_decoder_read_pcm_frames(&decoder,out,frames,&read);
        failed=result!=MA_SUCCESS && result!=MA_AT_END; return (std::size_t)read;
    }
    bool Seek(double seconds) override { failed=false; return ma_decoder_seek_to_pcm_frame(&decoder,(ma_uint64)(seconds*SampleRate))==MA_SUCCESS; }
    double Duration() const override { return duration; }
    bool Failed() const override { return failed; }
};
class MFDecoder final : public Decoder {
    ComPtr<IMFSourceReader> reader;
    std::vector<float> pending;
    std::size_t cursor=0;
    bool started=false, ready=false, eos=false, failed=false;
    double duration=0, seekTarget=-1;
public:
    explicit MFDecoder(const std::filesystem::path& path) {
        started=SUCCEEDED(MFStartup(MF_VERSION,MFSTARTUP_FULL)); if(!started) return;
        if(FAILED(MFCreateSourceReaderFromURL(path.c_str(),nullptr,&reader))) return;
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE);
        if(FAILED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM,TRUE))) return;
        ComPtr<IMFMediaType> type; if(FAILED(MFCreateMediaType(&type))) return;
        type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio); type->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_Float);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2); type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,SampleRate);
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,32); type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,8);
        type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,SampleRate*8);
        if(FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM,nullptr,type.Get()))) return;
        PROPVARIANT value; PropVariantInit(&value);
        if(SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE,MF_PD_DURATION,&value)) && value.vt==VT_UI8) duration=value.uhVal.QuadPart/10000000.0;
        PropVariantClear(&value); ready=true;
    }
    ~MFDecoder() { reader.Reset(); if(started) MFShutdown(); }
    bool Ready() const { return ready; }
    std::size_t Read(float* out,std::size_t frames) override {
        std::size_t written=0;
        for(int attempts=0;written<frames && attempts<256;++attempts) {
            auto available=(pending.size()-cursor)/2;
            if(available) { auto n=std::min(available,frames-written); std::memcpy(out+written*2,pending.data()+cursor,n*8); cursor+=n*2; written+=n; continue; }
            pending.clear(); cursor=0; if(eos || failed) break;
            DWORD flags=0; LONGLONG stamp=0; ComPtr<IMFSample> sample;
            auto hr=reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM,0,nullptr,&flags,&stamp,&sample);
            if(FAILED(hr) || (flags&MF_SOURCE_READERF_ERROR)) { failed=true; break; }
            if(flags&MF_SOURCE_READERF_ENDOFSTREAM) eos=true;
            if(!sample) continue;
            ComPtr<IMFMediaBuffer> buffer;
            if(FAILED(sample->ConvertToContiguousBuffer(&buffer))) { failed=true; break; }
            BYTE* bytes=nullptr; DWORD length=0;
            if(FAILED(buffer->Lock(&bytes,nullptr,&length))) { failed=true; break; }
            std::size_t skip=0, count=length/8;
            // source Reader may seek to an earlier AAC packet. Trim to the
            // requested timestamp instead of exposing the packet boundary.
            if(seekTarget>=0) {
                skip=(std::size_t)std::min<double>(count,std::max(0.0,(seekTarget-stamp/10000000.0)*SampleRate));
                if(skip<count) seekTarget=-1;
            }
            pending.resize((count-skip)*2);
            if(!pending.empty()) std::memcpy(pending.data(),bytes+skip*8,pending.size()*4);
            buffer->Unlock();
        }
        return written;
    }
    bool Seek(double seconds) override {
        PROPVARIANT value; PropVariantInit(&value); value.vt=VT_I8; value.hVal.QuadPart=(LONGLONG)(seconds*10000000);
        auto result=reader->SetCurrentPosition(GUID_NULL,value); PropVariantClear(&value);
        if(FAILED(result)) return false;
        pending.clear(); cursor=0; eos=failed=false; seekTarget=seconds; return true;
    }
    double Duration() const override { return duration; }
    bool Failed() const override { return failed; }
};
}
std::unique_ptr<Decoder> OpenAudio(const std::filesystem::path& path) {
    if(Fold(Utf8(path.extension()))==".m4a") { auto d=std::make_unique<MFDecoder>(path); if(d->Ready()) return d; }
    else { auto d=std::make_unique<MiniDecoder>(path); if(d->Ready()) return d; }
    return {};
}
struct Output::Impl {
    static constexpr std::size_t capacity=SampleRate; // one second, bounded memory.
    ma_device device{};
    bool ready=false, active=false;
    mutable std::mutex mutex;
    std::vector<float> ring=std::vector<float>(capacity*2);
    std::size_t head=0,count=0;
    std::uint64_t consumed=0;
    float volume=0.65f;
    static void Callback(ma_device* device,void* output,const void*,ma_uint32 frames) {
        auto& self=*(Impl*)device->pUserData; auto* out=(float*)output;
        std::memset(out,0,frames*8);
        // never wait on file I/O, decoding, scan or UI work in the audio callback.
        std::unique_lock lock(self.mutex,std::try_to_lock);
        if(!lock || !self.active) return;
        auto n=std::min<std::size_t>(frames,self.count);
        for(std::size_t i=0;i<n;++i) {
            auto p=((self.head+i)%capacity)*2;
            out[i*2]=self.ring[p]*self.volume; out[i*2+1]=self.ring[p+1]*self.volume;
        }
        self.head=(self.head+n)%capacity; self.count-=n; self.consumed+=n;
    }
};
Output::Output():impl(std::make_unique<Impl>()) {}
Output::~Output() { if(impl->ready) ma_device_uninit(&impl->device); }
bool Output::Start() {
    if(impl->ready) return true;
    auto config=ma_device_config_init(ma_device_type_playback);
    config.playback.format=ma_format_f32; config.playback.channels=2; config.sampleRate=SampleRate;
    config.dataCallback=Impl::Callback; config.pUserData=impl.get();
    if(ma_device_init(nullptr,&config,&impl->device)!=MA_SUCCESS) return false;
    impl->ready=true;
    if(ma_device_start(&impl->device)!=MA_SUCCESS) { ma_device_uninit(&impl->device); impl->ready=false; return false; }
    return true;
}
void Output::Active(bool active) { std::lock_guard lock(impl->mutex); impl->active=active; }
void Output::Flush(double position) { std::lock_guard lock(impl->mutex); impl->head=impl->count=0; impl->consumed=(std::uint64_t)(position*SampleRate); }
void Output::Volume(float value) { std::lock_guard lock(impl->mutex); impl->volume=std::clamp(value,0.0f,1.0f); }
std::size_t Output::Free() const { std::lock_guard lock(impl->mutex); return Impl::capacity-impl->count; }
std::size_t Output::Buffered() const { std::lock_guard lock(impl->mutex); return impl->count; }
double Output::Position() const { std::lock_guard lock(impl->mutex); return (double)impl->consumed/SampleRate; }
void Output::Write(const float* data,std::size_t frames) {
    std::lock_guard lock(impl->mutex); auto n=std::min(frames,Impl::capacity-impl->count);
    for(std::size_t i=0;i<n;++i) { auto p=((impl->head+impl->count+i)%Impl::capacity)*2; impl->ring[p]=data[i*2]; impl->ring[p+1]=data[i*2+1]; }
    impl->count+=n;
}
}
