#pragma once
#include "source.h"
#include <random>

namespace Music {
struct Preferences {
    std::string folder;
    float volume=0.65f;
    bool shuffle=false;
    Repeat repeat=Repeat::Off;
    bool enabled=true;
    float dockOpacity=1.0f;
    bool showWhenMenuClosed=true;
    bool autoAdvance=true;
    float dockSize=1.0f;
};
Preferences LoadPreferences();
bool SavePreferences(const Preferences&);

// Transport/queue policy is shared by every source. Filtering the library does
// not mutate the queue. Source implementations report EOF through completion.
class Player {
public:
    explicit Player(std::unique_ptr<Source>, Preferences);
    Source& Provider() { return *source; }
    const Preferences& Options() const { return preferences; }
    const Snapshot& View() const { return snapshot; }
    void Update();
    void Play(const std::string& id);
    void Toggle();
    void Next(bool automatic=false);
    void Previous();
    void Seek(double seconds);
    void Volume(float);
    void Shuffle(bool);
    void SetRepeat(Repeat);
    void Folder(std::string);
    void SetEnabled(bool);
    void DockOpacity(float);
    void DockSize(float);
    void ShowWhenMenuClosed(bool);
    void AutoAdvance(bool);
private:
    std::unique_ptr<Source> source;
    Preferences preferences;
    Snapshot snapshot;
    std::shared_ptr<const Library> queueLibrary;
    std::string selected;
    std::vector<std::string> bag, history;
    std::size_t historyPosition=0;
    std::uint64_t completion=0;
    std::mt19937 random{std::random_device{}()};
    const Track* Find(const std::string&) const;
    void Refill();
    void Start(const std::string&, bool record);
};
}
