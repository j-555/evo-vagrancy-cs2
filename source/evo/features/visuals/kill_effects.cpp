#include "kill_effects.h"
#include "../../utils/crypto/strcrypt.h"
#include "kill_effects_state.h"
#include "weather_state.h"
#include "weather_assets.h"
#include "weather_engine.h"
#include "postprocess.h"
#include "visual_snapshot.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/schema/schema.h"
#include "../../utils/memory/signatures/signatures.h"
#include <Windows.h>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
    using CreateFn=std::uint32_t*(__fastcall*)(void*,std::uint32_t*,const char*,int,void*,const char*,void*,unsigned);
    using ControlFn=bool(__fastcall*)(void*,std::uint32_t,int,const Vector_t*,float);
    using DestroyFn=void(__fastcall*)(void*,std::uint32_t,bool,bool);
    using TintFn=bool(__fastcall*)(void*,std::uint32_t,std::uint32_t,float);
    struct State {
        std::mutex lock;
        KillEffects::Detail::Pool pending;
        KillEffects::Detail::Instances instances; // game thread only.
        Weather::Detail::Scene weather;
        Weather::Native::Engine weatherEngine;
        std::array<int,Weather::Detail::presetCount> weatherLoadStatus{-1,-1};
        std::uint32_t health=0;
        bool weatherAnchored=false;
        Vector_t weatherOrigin{};
        void* scenePawn=nullptr;
        Vector_t sceneOrigin{};
        bool sceneKnown=false;
        std::array<bool,Weather::Detail::presetCount> weatherLogged{};
        std::uint32_t scene=0,origin=0;
        void** managerPointer=nullptr;
        void* manager=nullptr;
        CreateFn create=nullptr;
        ControlFn control=nullptr;
        DestroyFn destroy=nullptr;
        TintFn tint=nullptr;
        std::atomic_bool clear=false,stopping=false,drained=true;
        bool loggedSpawn=false;
    };
    std::atomic<State*> particleState=nullptr;
    std::atomic_bool particlesAvailable=false;
    std::atomic_bool particleColourAvailable=false;
    std::atomic_bool weatherAvailable=false;
    std::mutex particleAccess;
    void Log(const char* message) {
        char directory[MAX_PATH]{},path[MAX_PATH]{};
        if(!GetTempPathA(MAX_PATH,directory)) return;
        std::snprintf(path,sizeof(path),"%s%s",directory,CRYPT("evo_particles.log"));
        FILE* file=nullptr;
        if(!fopen_s(&file,path,"a") && file) {std::fprintf(file,"%s\n",message);std::fclose(file);}
    }
    void* Manager(State* s) {
        __try {
            void* value=s->managerPointer?*s->managerPointer:nullptr;
            if(!value) return nullptr;
            auto table=*static_cast<void***>(value);
            constexpr unsigned char create[]{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,
                0x48,0x89,0x7c,0x24,0x18,0x41,0x56,0x48,0x81,0xec,0x70,0x01,0,0};
            MEMORY_BASIC_INFORMATION region{};
            return VirtualQuery(table[8],&region,sizeof(region)) && region.AllocationBase==GetModuleHandleW(L"client.dll") &&
                !std::memcmp(table[8],create,sizeof(create))?value:nullptr;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return nullptr;}
    }
    bool Origin(State* s,void* attacker,void* victim,Vector_t& origin) {
        __try {
            if(!attacker || !victim || attacker==victim || !I::IsInGame() || attacker!=I::GetLocalPawn()) return false;
            auto node=*reinterpret_cast<void**>(static_cast<std::byte*>(victim)+s->scene);
            if(!node) return false;
            origin=*reinterpret_cast<Vector_t*>(static_cast<std::byte*>(node)+s->origin);origin.z+=42;
            return std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z);
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    bool Stop(State* s,std::uint32_t id) {
        __try {s->destroy(s->manager,id,true,false);return true;}
        __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    bool WeatherOrigin(State* s,void*& pawn,Vector_t& origin) {
        __try {
            pawn=I::GetLocalPawn();if(!pawn) return false;
            auto base=static_cast<std::byte*>(pawn);
            if(*reinterpret_cast<int*>(base+s->health)<=0) return false;
            auto node=*reinterpret_cast<std::byte**>(base+s->scene);if(!node) return false;
            // Velocity's authored spawn volumes are centred on pawn origin.
            origin=*reinterpret_cast<Vector_t*>(node+s->origin);
            return std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z);
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    std::uint32_t WeatherSpawn(State* s,int slot) {
        const auto status=s->weatherEngine.Lookup(Weather::Detail::resources[slot]);
        if(s->weatherLoadStatus[slot]!=int(status)) {
            s->weatherLoadStatus[slot]=int(status);
            char message[256]{};
            constexpr const char* reasons[]{"definition validated","definition missing","definition loading","error-effect fallback rejected","engine lookup unavailable"};
            std::snprintf(message,sizeof(message),"ParticleSystemMgr003: %s: %s",Weather::Detail::resources[slot],reasons[int(status)]);Log(message);
        }
        if(status==Weather::Native::Status::fault) weatherAvailable.store(false,std::memory_order_release);
        if(status!=Weather::Native::Status::ready) return ~0u;
        std::uint32_t id=~0u;
        // engine-loaded definitions still need the client's scene registration
        // and effect-ID lifecycle to participate in normal game rendering.
        // velocity uses attachment mode 2. The installed CP-registration path
        // branches modes 2 and 8 to the same explicit-origin handling.
        __try {s->create(s->manager,&id,Weather::Detail::resources[slot],slot==0?8:2,nullptr,nullptr,nullptr,0);}
        __except(EXCEPTION_EXECUTE_HANDLER) {if(id!=~0u) Stop(s,id);id=~0u;}
        return id;
    }
    bool WeatherMove(State* s,std::uint32_t id,const Vector_t& origin,const Vector_t& parameters) {
        __try {return s->control(s->manager,id,0,&origin,0.0f) && s->control(s->manager,id,1,&parameters,0.0f);}
        __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    bool Tint(State* s,std::uint32_t id,std::uint32_t rgba,float desaturation) {
        __try {return s->tint(s->manager,id,rgba,desaturation);}
        __except(EXCEPTION_EXECUTE_HANDLER) {
            particleColourAvailable.store(false,std::memory_order_release);
            Log("native particle tint unavailable after engine exception");return false;
        }
    }
    std::uint32_t Spawn(State* s,const KillEffects::Detail::Burst& burst) {
        std::uint32_t id=~0u;
        __try {
            // native eight-argument creator; custom origin (8) has no entity
            // attachment lifetime. Set CP0 before the engine simulates it.
            s->create(s->manager,&id,KillEffects::Detail::resources[std::clamp(burst.settings.type,0,KillEffects::Detail::effectCount-1)],8,nullptr,nullptr,nullptr,0);
            if(id!=~0u && !s->control(s->manager,id,0,&burst.origin,0.0f)) {
                s->destroy(s->manager,id,true,false);id=~0u;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {if(id!=~0u) Stop(s,id);id=~0u;}
        return id;
    }
}
void KillEffects::Initialize() {
    std::lock_guard access(particleAccess);
    auto s=new State{};
    s->scene=SchemaFinder::Get(hash_32_fnv1a_const("C_BaseEntity->m_pGameSceneNode"));
    s->origin=SchemaFinder::Get(hash_32_fnv1a_const("CGameSceneNode->m_vecAbsOrigin"));
    s->health=SchemaFinder::Get(hash_32_fnv1a_const("C_BaseEntity->m_iHealth"));
    s->managerPointer=Sigs::GetAbsolute<void**>("KillParticleManager",3);
    s->create=Sigs::GetAs<CreateFn>("KillParticleCreate");
    s->control=Sigs::GetAs<ControlFn>("KillParticleControl");
    s->destroy=Sigs::GetAs<DestroyFn>("KillParticleDestroy");
    s->tint=Sigs::GetAs<TintFn>("KillParticleTint");
    const bool ready=s->scene && s->origin && s->managerPointer && s->create && s->control && s->destroy;
    particleState.store(s,std::memory_order_release);particlesAvailable.store(ready,std::memory_order_release);
    particleColourAvailable.store(ready && s->tint,std::memory_order_release);
    const bool engineWeather=s->weatherEngine.Initialize(Sigs::Get("WeatherFindDefinition"));
    weatherAvailable.store(ready && s->health && engineWeather && Weather::Assets::Deploy(),std::memory_order_release);
    Log(ready?"native kill effects ready: energy burst / spark shower":"native kill effects unavailable: bindings incomplete");
    Log(WeatherAvailable()?"native world weather ready: ParticleSystemMgr003 definitions, registered scene particles":"native world weather unavailable: engine binding or resource deployment failed");
}
bool KillEffects::Available() {return particlesAvailable.load(std::memory_order_acquire);}
bool KillEffects::ColourAvailable() {return particleColourAvailable.load(std::memory_order_acquire);}
bool KillEffects::WeatherAvailable() {return weatherAvailable.load(std::memory_order_acquire);}
void KillEffects::OnKill(void* attacker,void* victim) {
    std::lock_guard access(particleAccess);
    auto s=particleState.load(std::memory_order_acquire);
    if(!s || !Available() || s->stopping.load()) return;
    const auto settings=VisualSnapshot::Read().killEffect;
    if(!settings.enabled) return;
    Vector_t origin;if(!Origin(s,attacker,victim,origin)) return;
    std::lock_guard guard(s->lock);
    s->pending.Add(origin,reinterpret_cast<std::uintptr_t>(victim),GetTickCount64(),settings);
}
void KillEffects::Clear() {
    std::lock_guard access(particleAccess);
    if(auto s=particleState.load(std::memory_order_acquire)) s->clear.store(true,std::memory_order_release);
}
void KillEffects::Update() {
    std::lock_guard access(particleAccess);
    auto s=particleState.load(std::memory_order_acquire);if(!s || !Available()) return;
    const auto settings=VisualSnapshot::Read().killEffect;
    const auto manager=Manager(s);
    const bool inGame=I::IsInGame();
    // world teardown owns particles from the retired manager/map. Never replay
    // IDs against another manager or a newly entered map.
    if(!inGame || manager!=s->manager) {
        if(s->scenePawn) PostProcess::SceneChanged();s->scenePawn=nullptr;s->sceneKnown=false;
        s->weatherLogged={};
        s->weatherLoadStatus={-1,-1};
        s->instances.entries={};s->weather.Forget();s->weatherAnchored=false;s->manager=manager;
        std::lock_guard guard(s->lock);s->pending.Clear();
        s->drained.store(true,std::memory_order_release);
    }
    if(!inGame || !manager) return;
    const auto stop=[&](std::uint32_t id){if(!Stop(s,id)) Log("native particle cleanup failed");};
    const bool clearing=s->clear.exchange(false);
    if(s->stopping.load() || clearing) {
        s->instances.Clear(stop);
        s->weather.Clear(stop);s->weatherAnchored=false;
        {std::lock_guard guard(s->lock);s->pending.Clear();}
        s->drained.store(true,std::memory_order_release);return;
    }
    const auto weather=VisualSnapshot::Read().weather;
    Vector_t origin{};void* pawn=nullptr;
    const bool localKnown=WeatherAvailable() && WeatherOrigin(s,pawn,origin);
    const float sx=origin.x-s->sceneOrigin.x,sy=origin.y-s->sceneOrigin.y,sz=origin.z-s->sceneOrigin.z;
    if(pawn!=s->scenePawn || localKnown!=s->sceneKnown || (localKnown && sx*sx+sy*sy+sz*sz>256.0f*256.0f)) PostProcess::SceneChanged();
    s->scenePawn=pawn;s->sceneOrigin=origin;s->sceneKnown=localKnown;
    if(localKnown) {s->weatherOrigin=origin;s->weatherAnchored=true;}
    const auto centre=s->weatherOrigin;
    const auto now=GetTickCount64();
    const bool weatherReady=s->weatherAnchored && WeatherAvailable();
    s->weather.Update(centre.x,centre.y,centre.z,
        {weatherReady && weather.floatingParticles,weatherReady && weather.stars},now,
        [&](int slot){return WeatherSpawn(s,slot);},
        [&](std::uint32_t id,int preset,const std::array<float,3>& position) {
            const Vector_t point{position[0],position[1],position[2]};
            Vector_t parameters{};
            if(preset==0) parameters.x=64*std::clamp(weather.floatingDensity,.25f,8.0f);
            else {
                const auto rgb=Weather::Detail::ColourControlPoint(weather.starsColor);
                parameters={rgb[0],rgb[1],rgb[2]};
            }
            if(!WeatherMove(s,id,point,parameters)) return false;
            // stars colour is handled by their own CP1 operator. Applying
            // the optional tint as well would multiply the colour twice.
            if(preset==0 && ColourAvailable()) Tint(s,id,Detail::PackedColour(weather.floatingColor),1.0f);
            if(!s->weatherLogged[preset]) {
                constexpr const char* messages[]{"world floating tile created","Velocity stars created: authored sprite and bloom passes"};
                Log(messages[preset]);s->weatherLogged[preset]=true;
            }
            return true;
        },stop);
    if(!settings.enabled) {
        s->instances.Clear(stop);{std::lock_guard guard(s->lock);s->pending.Clear();}
        s->drained.store(s->weather.Empty(),std::memory_order_release);return;
    }
    s->instances.Expire(now,stop);
    std::array<Detail::Burst,8> requests;
    {std::lock_guard guard(s->lock);requests=s->pending.Drain();}
    for(const auto& burst:requests) {
        if(!burst.pending || !burst.victim || now<burst.started || now-burst.started>500) continue;
        const auto id=Spawn(s,burst);
        if(id==~0u) {Log("native particle creation failed");continue;}
        s->instances.Add(id,now+std::uint64_t(std::clamp(burst.settings.duration,0.4f,3.0f)*1000),stop);
        if(!s->loggedSpawn) {Log("native kill particle spawned at victim origin; engine simulation active");s->loggedSpawn=true;}
    }
    if(ColourAvailable()) for(auto& instance:s->instances.entries) {
        if(instance.id==~0u || (!settings.customColour && !instance.tinted)) continue;
        // the native routine walks the whole effect, including child renderers.
        // reapply while alive: asynchronous loading can create those after CP0.
        // desaturate authored colour before tinting so blue assets can become red.
        if(Tint(s,instance.id,settings.customColour?Detail::PackedColour(settings.color):~0u,
                settings.customColour?1.0f:0.0f)) instance.tinted=settings.customColour;
        if(!ColourAvailable()) break;
    }
    s->drained.store(s->instances.Empty() && s->weather.Empty(),std::memory_order_release);
}
void KillEffects::PrepareShutdown() {
    auto s=particleState.load(std::memory_order_acquire);if(!s) return;
    s->stopping.store(true,std::memory_order_release);
    // still-installed frame hook retires emitters on the game thread. The
    // effects contain no DLL callbacks; world teardown owns their final cleanup.
    for(int i=0;i<200 && !s->drained.load(std::memory_order_acquire);++i) Sleep(5);
}
void KillEffects::Shutdown() {
    std::lock_guard access(particleAccess);
    particlesAvailable.store(false,std::memory_order_release);
    particleColourAvailable.store(false,std::memory_order_release);
    weatherAvailable.store(false,std::memory_order_release);
    delete particleState.exchange(nullptr,std::memory_order_acq_rel);
}
