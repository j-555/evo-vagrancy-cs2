#pragma once
#include "../../config/config.h"
#include "../aimbot/usercmd.h"
#include <atomic>
namespace Movement {
    inline std::atomic_bool ready=false;
    inline std::atomic<const char*> reason{"not initialized"};
    bool Initialize();
    void Process(Aimbot::Cmd::UserCmd& cmd,void* local,const Config::movement_t& settings,
        bool inputAvailable,bool aimOwnsBasis);
    void Shutdown();
}
