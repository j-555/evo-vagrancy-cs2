#pragma once
#include "visuals_config.h"
namespace Config::AimbotJson {
    using Json=nlohmann::json;
    inline Json Mode(const aim_mode_t& v) {
        return {{"enabled",v.enabled},{"backtrack",v.backtrack},
            {"key",v.key},{"activation_mode",v.activationMode},{"fov",v.fov},{"smoothing",v.smoothing},
            {"hitboxes",v.hitboxes},{"aim_points",v.aimPoints}};
    }
    inline Json Save(const aimbot_t& v) {
        return {{"legit",Mode(v.legit)},{"debug",v.debug},
            {"history",{{"enabled",v.history.enabled},{"occluded",v.history.occluded},
            {"material",v.history.material},{"color",v.history.color}}}};
    }
    inline void LoadMode(const Json& j,aim_mode_t& v) {
        if(!j.is_object()) return;
        using namespace VisualsJson;
        Boolean(j,"enabled",v.enabled);Boolean(j,"backtrack",v.backtrack);
        Choice(j,"key",v.key,255);
        Choice(j,"activation_mode",v.activationMode,2);
        Number(j,"fov",v.fov,0.1f,30);Number(j,"smoothing",v.smoothing,1,20);
        int hitboxes=int(v.hitboxes);Choice(j,"hitboxes",hitboxes,63);v.hitboxes=unsigned(hitboxes);
        Boolean(j,"aim_points",v.aimPoints);
    }
    inline void Load(const Json& j,aimbot_t& v) {
        v=aimbot_t{};if(!j.is_object()) return;
        VisualsJson::Boolean(j,"debug",v.debug);
        if(auto p=j.find("legit");p!=j.end()) LoadMode(*p,v.legit);
        if(auto p=j.find("history");p!=j.end() && p->is_object()) {
            VisualsJson::Boolean(*p,"enabled",v.history.enabled);
            VisualsJson::Boolean(*p,"occluded",v.history.occluded);
            VisualsJson::Material(*p,"material",v.history.material);
            VisualsJson::Color(*p,"color",v.history.color);
        }
    }
}
