#pragma once
#include "../../config/config.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <vector>

namespace LagComp {
    constexpr int TickRate=64, Capacity=64;
    constexpr unsigned DamageGroups=63; // all native damaging player hitgroups
    constexpr float Interval=1.0f/TickRate;
    struct Vec {
        float x=0,y=0,z=0;
        Vec operator+(Vec b) const {return {x+b.x,y+b.y,z+b.z};}
        Vec operator-(Vec b) const {return {x-b.x,y-b.y,z-b.z};}
        Vec operator*(float s) const {return {x*s,y*s,z*s};}
        float Dot(Vec b) const {return x*b.x+y*b.y+z*b.z;}
        float LengthSquared() const {return Dot(*this);}
        bool Finite() const {return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z);}
    };
    inline int Tick(float time) {
        const double tick=std::round(double(time)*TickRate);
        return std::isfinite(tick)&&tick>=0&&tick<std::numeric_limits<int>::max()?int(tick):-1;
    }
    struct alignas(16) Transform {
        Vec position; float scale=1; std::array<float,4> rotation{0,0,0,1};
        bool Finite() const {return position.Finite() && std::isfinite(scale) &&
            std::all_of(rotation.begin(),rotation.end(),[](float v){return std::isfinite(v);});}
    };
    static_assert(sizeof(Transform)==32);
    // the engine bridge owns the native hitbox transforms; records never keep
    // pointers into a pawn's circular buffer or its interpolated screen bones.
    struct Record {
        int tick=-1;
        Vec origin,velocity;
        std::vector<Transform> transforms;
        std::vector<Vec> centres;
        std::vector<unsigned> groups;
        std::vector<Transform> renderBones;
    };
    struct Track {
        std::uint32_t controller=0xffffffff;
        std::deque<Record> records; // newest first; pawn changes do not re-key it
        void Clear() {records.clear();}
        bool Capture(std::uint32_t owner,float simulationTime,float animTime,float ringTime,
                     Record pose) {
            if(controller!=owner) {Clear();controller=owner;}
            const int tick=Tick(simulationTime);
            if(tick<0 || Tick(animTime)!=Tick(ringTime) || tick!=Tick(ringTime) || !pose.origin.Finite() ||
               pose.transforms.empty() || pose.transforms.size()!=pose.centres.size() ||
               !std::all_of(pose.transforms.begin(),pose.transforms.end(),[](const auto& t){return t.Finite();}) ||
               !std::all_of(pose.centres.begin(),pose.centres.end(),[](const auto& v){return v.Finite();})) return false;
            if(!records.empty() && tick<=records.front().tick) return false;
            pose.tick=tick;pose.velocity={};
            if(!records.empty()) {
                const auto delta=pose.origin-records.front().origin;
                if(delta.LengthSquared()>64.0f*64.0f) Clear();
                else pose.velocity=delta*(float(TickRate)/float(tick-records.front().tick));
            }
            records.push_front(std::move(pose));
            while(records.size()>Capacity) records.pop_back();
            return true;
        }
    };
    struct WindowState {bool bindings=false,legitHeld=false;float maxUnlag=0;};
    inline int Window(const Config::aimbot_t& settings,WindowState state) {
        if(!state.bindings || !std::isfinite(state.maxUnlag) || state.maxUnlag<=0) return 0;
        const auto& bot=settings.legit;
        if(!bot.enabled || !bot.backtrack || !state.legitHeld) return 0;
        return std::min(Capacity,int(std::floor(std::min(state.maxUnlag,1.0f)*TickRate)));
    }
    inline int HistoryWindow(const Config::aimbot_t& settings,WindowState state) {
        if(!settings.history.enabled) return 0;
        // preview the configured shot window continuously. Activation controls
        // command changes, not whether the stored network pose is visible.
        state.legitHeld=true;
        return Window(settings,state);
    }
    inline bool Usable(const Record& record,int currentPoseTick,int tickcount,int window) {
        return window>0 && record.tick>=0 && record.tick<currentPoseTick &&
            record.tick<=tickcount && std::int64_t(record.tick)>=std::int64_t(tickcount)-window;
    }
    inline const Record* Oldest(const Track& track,int currentPoseTick,int tickcount,int window) {
        const Record* oldest=nullptr;
        for(const auto& r:track.records) if(Usable(r,currentPoseTick,tickcount,window)) oldest=&r;
        return oldest;
    }
    inline Vec Forward(Vec angles) {
        constexpr float radians=3.14159265358979323846f/180;
        const float p=angles.x*radians,y=angles.y*radians;
        return {std::cos(p)*std::cos(y),std::cos(p)*std::sin(y),-std::sin(p)};
    }
    inline bool Rewound(Vec eye,Vec baseAngles,Vec target,float maxUnlag,float maxSpeed) {
        if(!eye.Finite() || !baseAngles.Finite() || !target.Finite()) return false;
        const auto delta=target-eye; const float distance=std::sqrt(delta.LengthSquared());
        return distance<=std::max(0.0f,maxUnlag)*1.5f*std::max(0.0f,maxSpeed) ||
            (distance>0 && Forward(baseAngles).Dot(delta)*(1.0f/distance)>=0.70710678f);
    }
    inline float ShotDistanceSquared(Vec eye,Vec forward,Vec point) {
        const auto delta=point-eye; const float projection=delta.Dot(forward);
        return projection>0?(delta-forward*projection).LengthSquared():std::numeric_limits<float>::infinity();
    }
    struct Choice {const Record* record=nullptr;int controller=0;float distance=std::numeric_limits<float>::infinity();};
    inline unsigned GroupMask(int nativeGroup) {
        switch(nativeGroup) {case 1:return 1;case 8:return 2;case 2:return 4;
            case 3:return 8;case 4:case 5:return 16;case 6:case 7:return 32;default:return 0;}
    }
    inline bool Selected(const Record& pose,std::size_t i,unsigned mask) {
        return i<pose.groups.size() && (pose.groups[i]&mask)!=0;
    }
    inline void Consider(Choice& choice,const Record& pose,int controller,Vec eye,Vec forward,bool historical,unsigned mask=63) {
        for(std::size_t i=0;i<pose.centres.size();++i) {
            if(!Selected(pose,i,mask)) continue;
            const auto point=pose.centres[i];
            const float distance=ShotDistanceSquared(eye,forward,point);
            // live wins ties; never steer the legit shot towards a historical pose.
            if(distance<choice.distance || (!historical && distance==choice.distance))
                choice={historical?&pose:nullptr,controller,distance};
        }
    }
    template<class Intersects> void ConsiderIntersection(Choice& choice,const Record& pose,int controller,
        Vec eye,Vec forward,bool historical,unsigned mask,Intersects intersects) {
        Choice candidate;
        Consider(candidate,pose,controller,eye,forward,historical,mask);
        if(!candidate.controller || candidate.distance>choice.distance ||
           (historical && candidate.distance==choice.distance)) return;
        if(intersects()) choice=candidate;
    }
}
