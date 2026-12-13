#include "player.h"
#include <algorithm>
#include <cmath>

namespace Music {
Player::Player(std::unique_ptr<Source> provider,Preferences options):source(std::move(provider)),preferences(std::move(options)) {
    DockSize(preferences.dockSize);
    source->SetVolume(preferences.volume); if(preferences.enabled) source->Refresh(preferences.folder); Update();
}
const Track* Player::Find(const std::string& id) const {
    for(auto& t:*snapshot.library) if(t.id==id) return &t;
    return nullptr;
}
void Player::Refill() {
    bag.clear(); for(auto& t:*snapshot.library) if(t.id!=selected) bag.push_back(t.id);
    std::shuffle(bag.begin(),bag.end(),random);
}
void Player::Update() {
    snapshot=source->Read();
    if(queueLibrary!=snapshot.library) {
        queueLibrary=snapshot.library; Refill();
        std::vector<std::string> retained; std::size_t position=0;
        for(std::size_t i=0;i<history.size();++i) if(Find(history[i])) {
            retained.push_back(history[i]); if(i<=historyPosition) position=retained.size()-1;
        }
        history=std::move(retained); historyPosition=history.empty()?0:position;
    }
    if(snapshot.completion!=completion) { completion=snapshot.completion; Next(true); }
}
void Player::Start(const std::string& id,bool record) {
    if(!preferences.enabled) return;
    auto* track=Find(id); if(!track) return;
    selected=id;
    if(record) {
        if(!history.empty()) history.resize(historyPosition+1);
        history.push_back(id); historyPosition=history.size()-1;
        if(history.size()>512) { history.erase(history.begin()); --historyPosition; }
    }
    bag.erase(std::remove(bag.begin(),bag.end(),id),bag.end()); source->Play(*track);
}
void Player::Play(const std::string& id) { Start(id,true); }
void Player::Toggle() {
    if(!preferences.enabled) return;
    if(snapshot.state==State::Playing || snapshot.state==State::Paused) source->SetPaused(snapshot.state==State::Playing);
    else if(Find(selected)) Start(selected,false);
    else if(snapshot.current) { selected=snapshot.current->id; source->Play(*snapshot.current); }
    else if(!snapshot.library->empty()) Start(snapshot.library->front().id,true);
}
void Player::Next(bool automatic) {
    if(!preferences.enabled || (automatic && !preferences.autoAdvance)) return;
    if(automatic && preferences.repeat==Repeat::One && snapshot.current) { selected=snapshot.current->id; source->Play(*snapshot.current); return; }
    if(snapshot.library->empty()) return;
    if(!automatic && historyPosition+1<history.size()) { Start(history[++historyPosition],false); return; }
    std::string next;
    if(preferences.shuffle) {
        if(bag.empty()) {
            if(automatic && preferences.repeat==Repeat::Off) return;
            Refill();
        }
        if(!bag.empty()) next=bag.back(); else next=snapshot.library->front().id;
    } else {
        auto it=std::find_if(snapshot.library->begin(),snapshot.library->end(),[&](auto& t){return t.id==selected;});
        if(it!=snapshot.library->end()) ++it;
        if(it==snapshot.library->end()) {
            if(automatic && preferences.repeat==Repeat::Off) return;
            it=snapshot.library->begin();
        }
        next=it->id;
    }
    Start(next,true);
}
void Player::Previous() {
    if(!preferences.enabled) return;
    if(snapshot.current && snapshot.current->id==selected && snapshot.position>3 && source->GetCapabilities().seek) { source->Seek(0); return; }
    if(historyPosition>0) { Start(history[--historyPosition],false); return; }
    if(!preferences.shuffle && !snapshot.library->empty()) {
        auto it=std::find_if(snapshot.library->begin(),snapshot.library->end(),[&](auto& t){return t.id==selected;});
        if(it==snapshot.library->end() || it==snapshot.library->begin()) it=snapshot.library->end();
        Start((--it)->id,true);
    } else if(Find(selected)) Start(selected,false);
}
void Player::Seek(double seconds) { if(source->GetCapabilities().seek && std::isfinite(seconds)) source->Seek(std::clamp(seconds,0.0,std::max(0.0,snapshot.duration))); }
void Player::Volume(float value) { if(std::isfinite(value)) { preferences.volume=std::clamp(value,0.0f,1.0f); if(source->GetCapabilities().volume) source->SetVolume(preferences.volume); } }
void Player::Shuffle(bool value) { preferences.shuffle=value; Refill(); }
void Player::SetRepeat(Repeat value) { preferences.repeat=value; }
void Player::DockOpacity(float value) { if(std::isfinite(value)) preferences.dockOpacity=std::clamp(value,0.2f,1.0f); }
void Player::DockSize(float value) { preferences.dockSize=std::isfinite(value)?std::clamp(value,0.6f,1.2f):1.0f; }
void Player::ShowWhenMenuClosed(bool value) { preferences.showWhenMenuClosed=value; }
void Player::AutoAdvance(bool value) { preferences.autoAdvance=value; }
void Player::Folder(std::string value) { preferences.folder=std::move(value); if(preferences.enabled) source->Refresh(preferences.folder); }
void Player::SetEnabled(bool value) {
    if(preferences.enabled==value) return;
    preferences.enabled=value;
    if(value) source->Refresh(preferences.folder);
    else source->SetPaused(true);
}
}
