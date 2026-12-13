#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Music {
struct Track {
    // opaque source-owned identifier. The UI never opens or decodes this value.
    std::string id, title, artist, album;
    std::vector<unsigned char> cover;
};
using Library = std::vector<Track>;
enum class State { Stopped, Loading, Playing, Paused, Error };
enum class Repeat { Off, All, One };
struct Snapshot {
    std::shared_ptr<const Library> library = std::make_shared<Library>();
    std::shared_ptr<const Track> current;
    State state = State::Stopped;
    double position = 0, duration = 0;
    std::uint64_t completion = 0;
    bool scanning = false;
    std::string error, libraryError;
};
struct Capabilities { bool seek = true, volume = true, library = true; };

// implement this boundary for another provider. Queue, preferences, search and
// dock rendering depend only on this interface, not on local paths or codecs.
class Source {
public:
    virtual ~Source() = default;
    virtual const char* Name() const = 0;
    virtual Capabilities GetCapabilities() const = 0;
    virtual Snapshot Read() const = 0;
    virtual void Refresh(const std::string& location) = 0;
    virtual void Play(const Track&) = 0;
    virtual void SetPaused(bool) = 0;
    virtual void Seek(double seconds) = 0;
    virtual void SetVolume(float) = 0;
};
std::unique_ptr<Source> MakeLocalSource();
std::string Utf8(const std::filesystem::path&);
std::filesystem::path Path(const std::string& utf8);
std::string Fold(const std::string& utf8);
bool Matches(const Track&, const std::string& query);
bool IsAudioFile(const std::filesystem::path&);
Track ReadMetadata(const std::filesystem::path&, bool includeCover = true);
}
