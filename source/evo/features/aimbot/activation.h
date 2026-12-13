#pragma once
#include "../../config/config.h"
namespace Aimbot {
    struct Activation {
        int key=-1,mode=-1;
        bool previous=false,latched=false,enabled=false,blocked=true;
        bool Update(const Config::aim_mode_t& setting,bool down,bool available) {
            const bool changed=key!=setting.key || mode!=setting.activationMode || enabled!=setting.enabled;
            if(changed || !available || !setting.enabled) {
                key=setting.key;mode=setting.activationMode;enabled=setting.enabled;
                latched=false;previous=down;blocked=true;
                return available && setting.enabled && (mode==0 || (mode==1 && key>0 && down));
            }
            // opening the menu / rebinding cannot leave a latent toggle armed.
            if(blocked) {previous=down;blocked=down;return mode==0 || (mode==1 && down);}
            if(mode==2 && down && !previous) latched=!latched;
            previous=down;
            return mode==0 || (key>0 && (mode==1?down:latched));
        }
    };
}
