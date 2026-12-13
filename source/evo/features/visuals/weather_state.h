#pragma once
#include <array>
#include <cstdint>
#include <cmath>
#include <algorithm>

namespace Weather::Detail {
    inline constexpr const char* resources[]{"particles/vagrancy/world_floating_v4.vpcf",
        "particles/vagrancy/velocity_stars.vpcf"};
    inline constexpr int presetCount=2;
    // Velocity's CP1 remaps RGB 0..255 into the particle colour attribute.
    // its emitter rate is authored in the asset, not supplied through this CP.
    inline std::array<float,3> ColourControlPoint(const std::array<float,4>& colour) {
        std::array<float,3> result{};
        for(int i=0;i<3;++i) result[i]=std::isfinite(colour[i])?255*std::clamp(colour[i],0.0f,1.0f):255;
        return result;
    }
    // one persistent native emitter per preset. Failed creation is rate limited;
    // disabling or failed control updates retires exactly the ID we own.
    struct Emitters {
        static constexpr std::uint32_t invalid=~0u;
        struct Entry {std::uint32_t id=invalid;std::uint64_t retry=0;};
        std::array<Entry,presetCount> entries{};
        template<class Spawn,class Move,class Stop>
        void Update(int slot,bool enabled,std::uint64_t now,Spawn spawn,Move move,Stop stop) {
            auto& e=entries[slot];
            if(!enabled) {if(e.id!=invalid) stop(e.id);e={};return;}
            if(e.id==invalid && now>=e.retry) {
                e.id=spawn(slot);e.retry=now+1000;
            }
            if(e.id!=invalid && !move(e.id)) {stop(e.id);e.id=invalid;e.retry=now+1000;}
        }
        template<class Stop> void Clear(Stop stop) {
            for(auto& e:entries) {if(e.id!=invalid) stop(e.id);e={};}
        }
        void Forget() {entries={};} // retired map/manager owns its own teardown.
        bool Empty() const {for(const auto& e:entries) if(e.id!=invalid) return false;return true;}
    };
    struct Grid {
        struct Cell {bool active=false;int x=0,y=0,z=0;Emitters emitters;};
        std::array<Cell,9> cells{};
        template<class Stop> void Clear(Stop stop) {for(auto& c:cells) {c.emitters.Clear(stop);c.active=false;}}
        void Forget() {cells={};}
        bool Empty() const {for(const auto& c:cells) if(!c.emitters.Empty()) return false;return true;}
        int Count(int preset) const {int n=0;for(const auto& c:cells) n+=c.emitters.entries[preset].id!=Emitters::invalid;return n;}
        template<class Spawn,class Control,class Stop>
        void Update(float px,float py,float pz,bool floating,std::uint64_t now,Spawn spawn,Control control,Stop stop) {
            if(!floating) {Clear(stop);return;}
            if(!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) ||
               std::abs(px)>100000 || std::abs(py)>100000 || std::abs(pz)>100000) return;
            const int cx=int(std::floor(px/2048)),cy=int(std::floor(py/2048)),cz=int(std::floor(pz/1024+.5f));
            for(auto& c:cells) if(c.active && (std::abs(c.x-cx)>1 || std::abs(c.y-cy)>1 || c.z!=cz)) {
                c.emitters.Clear(stop);c.active=false;
            }
            for(int y=cy-1;y<=cy+1;++y) for(int x=cx-1;x<=cx+1;++x) {
                Cell* cell=nullptr;for(auto& c:cells) if(c.active && c.x==x && c.y==y && c.z==cz) {cell=&c;break;}
                if(!cell) for(auto& c:cells) if(!c.active) {cell=&c;c.active=true;c.x=x;c.y=y;c.z=cz;break;}
                if(!cell) continue;
                const std::array<float,3> origin{(x+.5f)*2048,(y+.5f)*2048,cz*1024.0f};
                cell->emitters.Update(0,true,now,
                    [&](int preset){return spawn(preset);},
                    [&](std::uint32_t id){return control(id,0,origin);},stop);
            }
        }
    };
    struct Scene {
        Grid floating;
        Emitters velocity;
        template<class Stop> void Clear(Stop stop) {floating.Clear(stop);velocity.Clear(stop);}
        void Forget() {floating.Forget();velocity.Forget();}
        bool Empty() const {return floating.Empty() && velocity.Empty();}
        int Count(int preset) const {return preset==0?floating.Count(0):int(velocity.entries[preset].id!=Emitters::invalid);}
        template<class Spawn,class Control,class Stop>
        void Update(float x,float y,float z,const std::array<bool,presetCount>& enabled,std::uint64_t now,
                    Spawn spawn,Control control,Stop stop) {
            floating.Update(x,y,z,enabled[0],now,spawn,control,stop);
            const bool valid=std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                std::abs(x)<=100000 && std::abs(y)<=100000 && std::abs(z)<=100000;
            const std::array<float,3> origin{x,y,z};
            for(int preset=1;preset<presetCount;++preset)
                velocity.Update(preset,enabled[preset] && valid,now,spawn,
                    [&](std::uint32_t id){return control(id,preset,origin);},stop);
        }
    };
}
