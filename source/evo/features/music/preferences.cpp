#include "player.h"
#include "../../config/profile_root.h"
#include <Windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include "../external/json/json.hpp"

namespace Music {
namespace {
std::filesystem::path Known(REFKNOWNFOLDERID id) {
    PWSTR value=nullptr; std::filesystem::path path;
    if(SUCCEEDED(SHGetKnownFolderPath(id,0,nullptr,&value))) { path=value; CoTaskMemFree(value); }
    return path;
}
std::filesystem::path SettingsPath() {
    return ProfileRoot()/L"music.json";
}
}
Preferences LoadPreferences() {
    Preferences p; p.folder=Utf8(Known(FOLDERID_Music));
    try {
        std::ifstream file(SettingsPath()); if(!file) return p;
        auto j=nlohmann::json::parse(file);
        if(j.contains("folder") && j["folder"].is_string() && !j["folder"].get<std::string>().empty()) p.folder=j["folder"].get<std::string>();
        if(j.contains("volume") && j["volume"].is_number()) { auto v=j["volume"].get<float>(); if(std::isfinite(v)) p.volume=std::clamp(v,0.0f,1.0f); }
        if(j.contains("shuffle") && j["shuffle"].is_boolean()) p.shuffle=j["shuffle"].get<bool>();
        if(j.contains("enabled") && j["enabled"].is_boolean()) p.enabled=j["enabled"].get<bool>();
        if(j.contains("dockOpacity") && j["dockOpacity"].is_number()) { auto v=j["dockOpacity"].get<float>(); if(std::isfinite(v)) p.dockOpacity=std::clamp(v,0.2f,1.0f); }
        if(j.contains("dockSize") && j["dockSize"].is_number()) { auto v=j["dockSize"].get<float>(); if(std::isfinite(v)) p.dockSize=std::clamp(v,0.6f,1.2f); }
        if(j.contains("showWhenMenuClosed") && j["showWhenMenuClosed"].is_boolean()) p.showWhenMenuClosed=j["showWhenMenuClosed"].get<bool>();
        if(j.contains("autoAdvance") && j["autoAdvance"].is_boolean()) p.autoAdvance=j["autoAdvance"].get<bool>();
        if(j.contains("repeat") && j["repeat"].is_number_integer()) { int r=j["repeat"].get<int>(); if(r>=0 && r<=2) p.repeat=(Repeat)r; }
    } catch(const std::exception&) { /* Keep valid defaults for missing/malformed preferences. */ }
    return p;
}
bool SavePreferences(const Preferences& p) {
    try {
        auto path=SettingsPath(),temp=path; temp+=L".tmp";
        std::error_code ec; std::filesystem::create_directories(path.parent_path(),ec); if(ec) return false;
        nlohmann::json j={{"folder",p.folder},{"volume",p.volume},{"shuffle",p.shuffle},{"repeat",(int)p.repeat},{"enabled",p.enabled},
                          {"dockOpacity",p.dockOpacity},{"dockSize",p.dockSize},{"showWhenMenuClosed",p.showWhenMenuClosed},{"autoAdvance",p.autoAdvance}};
        { std::ofstream file(temp,std::ios::trunc); if(!file) return false; file<<j.dump(2); file.flush(); if(!file) return false; }
        return MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
    } catch(const std::exception&) { return false; }
}
}
