#pragma once
#include "../../config/config.h"
#include <mutex>
namespace VisualSnapshot
{
    inline std::mutex lock;
    inline Config::visuals_t settings{};
    inline void Publish()
    {
        std::lock_guard guard(lock);
        settings=Config::visuals;
    }
    inline Config::visuals_t Read()
    {
        std::lock_guard guard(lock);
        return settings;
    }
}
