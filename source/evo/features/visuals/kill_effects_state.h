#pragma once
#include "../../config/config.h"
#include "../../utils/math/vector/vector.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace KillEffects::Detail
{
    inline std::uint32_t PackedColour(const std::array<float,4>& colour) {
        std::uint32_t result=0;
        for(unsigned i=0;i<4;++i) {
            const float value=std::isfinite(colour[i])?std::clamp(colour[i],0.0f,1.0f):0.0f;
            result|=std::uint32_t(value*255.0f+0.5f)<<(i*8);
        }
        return result;
    }
    inline constexpr const char* names[]{"energy burst","spark shower"};
    inline constexpr int effectCount=int(std::size(names));
    inline constexpr const char* resources[]{
        "particles/explosions_fx/bumpmine_detonate.vpcf",
        "particles/pet_photo/sparks/photo_solo_sparks.vpcf"};
    static_assert(std::size(resources)==effectCount);
    struct Burst {
        Vector_t origin{};
        std::uint64_t started=0;
        std::uintptr_t victim=0;
        Config::kill_effect_t settings{};
        bool pending=false;
    };
    struct Pool {
        std::array<Burst,8> bursts{};
        bool Add(Vector_t origin,std::uintptr_t victim,std::uint64_t time,const Config::kill_effect_t& settings)
        {
            if(!settings.enabled || !victim || !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) return false;
            // keep dedup records after draining: both event-manager entry
            // points can report the same death on opposite sides of a frame.
            for(const auto& b:bursts) if(b.victim==victim && time>=b.started && time-b.started<200) return false;
            auto target=std::min_element(bursts.begin(),bursts.end(),[](const Burst& a,const Burst& b){return a.started<b.started;});
            *target={origin,time,victim,settings,true};return true;
        }
        std::array<Burst,8> Drain() {
            auto result=bursts;
            for(auto& burst:bursts) burst.pending=false;
            return result;
        }
        void Clear() {bursts={};}
    };
    struct Instance {
        std::uint32_t id=~0u;
        std::uint64_t expires=0;
        bool tinted=false;
    };
    struct Instances {
        std::array<Instance,8> entries{};
        bool Empty() const {return std::all_of(entries.begin(),entries.end(),[](const Instance& i){return i.id==~0u;});}
        template<class Stop> void Clear(Stop stop) {
            for(auto& entry:entries) {if(entry.id!=~0u) stop(entry.id);entry={};}
        }
        template<class Stop> void Expire(std::uint64_t now,Stop stop) {
            for(auto& entry:entries) if(entry.id!=~0u && now>=entry.expires) {stop(entry.id);entry={};}
        }
        template<class Stop> void Add(std::uint32_t id,std::uint64_t expires,Stop stop) {
            if(id==~0u) return;
            auto slot=std::find_if(entries.begin(),entries.end(),[](const Instance& i){return i.id==~0u;});
            if(slot==entries.end()) {
                slot=std::min_element(entries.begin(),entries.end(),[](const Instance& a,const Instance& b){return a.expires<b.expires;});
                stop(slot->id);
            }
            *slot={id,expires};
        }
    };
}
