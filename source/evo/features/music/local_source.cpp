#include "source.h"
#include "audio.h"
#include <Windows.h>
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace Music {
namespace {
class LocalSource final : public Source {
    enum class Action { Play, Pause, Seek, Volume };
    struct Command { Action action; Track track; double value=0; };
    mutable std::mutex mutex;
    std::condition_variable wake, scanWake;
    Snapshot snapshot;
    std::deque<Command> commands;
    std::string folder;
    std::atomic_uint64_t scanVersion{0};
    std::atomic_bool stopping{false};
    std::thread playback, scanner;
    void Queue(Command command) { { std::lock_guard lock(mutex); commands.push_back(std::move(command)); } wake.notify_one(); }
    void Scan() {
        std::uint64_t completed=0;
        while(!stopping) {
            std::string location; std::uint64_t version;
            { std::unique_lock lock(mutex); scanWake.wait(lock,[&]{return stopping || scanVersion!=completed;}); if(stopping) break; location=folder; version=scanVersion; }
            auto library=std::make_shared<Library>(); std::string error;
            try {
                std::error_code ec; auto path=std::filesystem::absolute(Path(location),ec);
                if(!std::filesystem::is_directory(path,ec)) error="music folder is unavailable";
                else {
                    std::filesystem::recursive_directory_iterator it(path,std::filesystem::directory_options::skip_permission_denied,ec),end;
                    for(;it!=end && !stopping && version==scanVersion;it.increment(ec)) {
                        if(ec) { error="some folders could not be read"; ec.clear(); }
                        std::error_code fileError;
                        if(it->is_regular_file(fileError) && IsAudioFile(it->path())) library->push_back(ReadMetadata(it->path(),false));
                    }
                    if(ec) error="some folders could not be read";
                }
                std::sort(library->begin(),library->end(),[](const Track& a,const Track& b){ auto x=Fold(a.title),y=Fold(b.title); return x==y?a.id<b.id:x<y; });
            } catch(const std::exception&) { error="could not read the music folder"; }
            { std::lock_guard lock(mutex); if(version==scanVersion) { snapshot.library=std::move(library); snapshot.libraryError=error; snapshot.scanning=false; } }
            completed=version;
        }
    }
    void Run() {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        {
            Output output; std::unique_ptr<Decoder> decoder;
            bool paused=false,eof=false; State state=State::Stopped;
            std::vector<float> buffer(4096*2);
            auto error=[&](const char* message) { output.Active(false); state=State::Error; std::lock_guard lock(mutex); snapshot.error=message; };
            while(!stopping) {
                std::deque<Command> pending;
                { std::unique_lock lock(mutex); wake.wait_for(lock,std::chrono::milliseconds(10),[&]{return stopping || !commands.empty();}); pending.swap(commands); }
                if(stopping) break;
                for(auto& c:pending) {
                    try {
                        if(c.action==Action::Volume) output.Volume((float)c.value);
                        else if(c.action==Action::Play) {
                            output.Active(false); output.Flush(); decoder.reset(); paused=eof=false;
                            { std::lock_guard lock(mutex); snapshot.state=State::Loading; snapshot.current=std::make_shared<Track>(c.track); snapshot.error.clear(); snapshot.position=snapshot.duration=0; }
                            auto path=Path(c.track.id); decoder=OpenAudio(path);
                            if(!decoder) { error("could not decode this track; it may be damaged or unsupported"); continue; }
                            auto track=std::make_shared<Track>(ReadMetadata(path,true));
                            { std::lock_guard lock(mutex); snapshot.current=std::move(track); snapshot.duration=decoder->Duration(); }
                            if(!output.Start()) { error("audio output unavailable; select a track to retry"); continue; }
                            state=State::Playing; output.Active(true);
                        } else if(c.action==Action::Pause && decoder && (state==State::Playing || state==State::Paused)) {
                            paused=c.value!=0; output.Active(!paused); state=paused?State::Paused:State::Playing;
                        } else if(c.action==Action::Seek && decoder && state!=State::Error) {
                            double seconds=std::max(0.0,c.value); if(decoder->Duration()>0) seconds=std::min(seconds,decoder->Duration());
                            output.Active(false);
                            if(decoder->Seek(seconds)) { output.Flush(seconds); eof=false; state=paused?State::Paused:State::Playing; }
                            else error("this track could not be seeked");
                            if(state!=State::Error) output.Active(!paused);
                        }
                    } catch(const std::exception&) { error("could not open this track"); }
                }
                if(decoder && !eof && (state==State::Playing || state==State::Paused)) {
                    auto n=std::min<std::size_t>(4096,output.Free());
                    if(n) {
                        try {
                            auto read=decoder->Read(buffer.data(),n); output.Write(buffer.data(),read);
                            if(decoder->Failed()) error("an error occurred while decoding this track");
                            else if(!read) eof=true;
                        } catch(const std::exception&) { error("an error occurred while decoding this track"); }
                    }
                }
                if(eof && state==State::Playing && output.Buffered()==0) {
                    state=State::Stopped; output.Active(false);
                    std::lock_guard lock(mutex); ++snapshot.completion;
                }
                { std::lock_guard lock(mutex); snapshot.state=state; snapshot.position=output.Position(); }
            }
            output.Active(false); decoder.reset();
        }
        if(SUCCEEDED(com)) CoUninitialize();
    }
public:
    LocalSource() {
        playback=std::thread([this]{Run();});
        try { scanner=std::thread([this]{Scan();}); }
        catch(...) { stopping=true; wake.notify_all(); playback.join(); throw; }
    }
    ~LocalSource() override { stopping=true; wake.notify_all(); scanWake.notify_all(); if(scanner.joinable()) scanner.join(); if(playback.joinable()) playback.join(); }
    const char* Name() const override { return "local"; }
    Capabilities GetCapabilities() const override { return {}; }
    Snapshot Read() const override { std::lock_guard lock(mutex); return snapshot; }
    void Refresh(const std::string& location) override { { std::lock_guard lock(mutex); folder=location; ++scanVersion; snapshot.scanning=true; snapshot.libraryError.clear(); } scanWake.notify_one(); }
    void Play(const Track& track) override { Queue({Action::Play,track}); }
    void SetPaused(bool value) override { Queue({Action::Pause,{},value?1.0:0.0}); }
    void Seek(double seconds) override { if(std::isfinite(seconds)) Queue({Action::Seek,{},seconds}); }
    void SetVolume(float value) override { if(std::isfinite(value)) Queue({Action::Volume,{},std::clamp(value,0.0f,1.0f)}); }
};
}
std::unique_ptr<Source> MakeLocalSource() { return std::make_unique<LocalSource>(); }
}
