#pragma once
#include "visuals_config.h"
namespace Config::MovementJson {
    inline nlohmann::json Save(const movement_t& v) {
        return {{"auto_bhop",v.autoBhop},{"auto_strafe",v.autoStrafe},{"strafe_mode",v.strafeMode}};
    }
    inline void Load(const nlohmann::json& j,movement_t& v) {
        v={};if(!j.is_object()) return;
        VisualsJson::Boolean(j,"auto_bhop",v.autoBhop);
        VisualsJson::Boolean(j,"auto_strafe",v.autoStrafe);
        VisualsJson::Choice(j,"strafe_mode",v.strafeMode,1);
    }
}
