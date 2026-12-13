#include "world_visuals.h"
#include "../../utils/crypto/strcrypt.h"
#include "world_draw.h"
#include "world_sky.h"
#include "visual_snapshot.h"
#include "../../hooks/includeHooks.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/signatures/signatures.h"
#include <Windows.h>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <string>
#include <cstdio>

namespace
{
    using Primitive=Chams::Detail::Primitive;
    using DrawFn=void(__fastcall*)(void*,void*,Primitive*,int,void*,void*,void*);
    using AggregateFn=std::int64_t(__fastcall*)(void*,void*,void*);
    using LightFn=void*(__fastcall*)(void*,void*,void*);
    // the second argument is a floating-point time, not the obsolete pointer.
    using TonemapFn=void(__fastcall*)(void*,double);
    CInlineHookObj<DrawFn> drawHook,skyHook;
    CInlineHookObj<AggregateFn> aggregateHook;
    CInlineHookObj<LightFn> lightHook;
    CInlineHookObj<TonemapFn> tonemapHook;
    std::atomic_bool ready=false,enabled=false;
    std::atomic_uint inFlight=0,generation=0;
    std::atomic_uint64_t skyCalls{0};
    WorldVisuals::Detail::SkyDrawDiagnostics skyDiagnostics;
    void** colorBuffer=nullptr;
    struct State {
        std::mutex lock;
        Config::world_t settings{};
    };
    State* state=nullptr;
    struct Scope { Scope(){inFlight.fetch_add(1);} ~Scope(){inFlight.fetch_sub(1);} };
    struct Frame { Config::world_t settings{}; };
    Frame Current()
    {
        thread_local unsigned seen=~0u;
        thread_local Frame cached;
        const auto gen=generation.load(std::memory_order_acquire);
        if(seen!=gen && state) {
            std::lock_guard guard(state->lock);
            cached.settings=state->settings; seen=gen;
        }
        return cached;
    }
    template<class T> T& Field(void* p,unsigned offset)
    { return *reinterpret_cast<T*>(static_cast<std::byte*>(p)+offset); }

    WorldVisuals::Detail::Kind MaterialKind(void* material)
    {
        if(!material) return WorldVisuals::Detail::Kind::Skip;
        __try {
            using Fn=const char*(__fastcall*)(void*);
            const auto getName=reinterpret_cast<Fn>((*static_cast<void***>(material))[0]);
            const char* name=getName?getName(material):nullptr;
            return name?WorldVisuals::Detail::Classify(name):WorldVisuals::Detail::Kind::Skip;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return WorldVisuals::Detail::Kind::Skip; }
    }
    void __fastcall Draw(void* desc,void* context,Primitive* primitives,int count,void* view,void* layer,void* stats)
    {
        Scope flight;
        const auto original=drawHook.GetOriginal();
        if(!original) return;
        if(!ready.load() || !enabled.load() || !primitives || count<1 || count>65536) {
            original(desc,context,primitives,count,view,layer,stats);return;
        }
        const auto current=Current();const auto& w=current.settings;
        if(!w.enabled && !w.sky) {original(desc,context,primitives,count,view,layer,stats);return;}
        // copy descriptors, never leave the engine's reusable primitives tinted.
        // reuse allocation and material classification on each scene worker.
        thread_local std::vector<Primitive> copy;
        thread_local std::unordered_map<void*,WorldVisuals::Detail::Kind> kinds;
        if(kinds.size()>4096) kinds.clear();
        copy.assign(primitives,primitives+count);
        for(auto& p:copy) {
            auto [it,inserted]=kinds.try_emplace(p.material,WorldVisuals::Detail::Kind::Skip);
            if(inserted) it->second=MaterialKind(p.material);
            using enum WorldVisuals::Detail::Kind;
            const std::array<float,4>* tint=nullptr;
            if(it->second==Sun && w.sky) tint=&w.sunColor;
            else if(it->second==Cloud && w.sky) tint=&w.cloudColor;
            else if(it->second==World && w.enabled) tint=&w.worldColor;
            if(tint) p.color=WorldVisuals::Detail::Tint(p.color,*tint);
        }
        original(desc,context,copy.data(),count,view,layer,stats);
    }
    void TintAggregate(void* data,const Config::world_t& w)
    {
        __try {
            if(!data || !colorBuffer || !*colorBuffer) return;
            // current builder consumes data+8, count+4 and index+38. It emits
            // 32-byte entries with packed RGBA at +0, not the three floats.
            auto object=Field<void*>(data,8);
            if(!object) return;
            const int count=Field<int>(object,4),index=Field<int>(object,0x38);
            auto begin=Field<std::byte*>(*colorBuffer,0x18);
            auto end=Field<std::byte*>(*colorBuffer,8);
            if(!begin || !end || count<1 || count>65536 || index<0 || index>1048576 ||
                std::uintptr_t(end)<std::uintptr_t(begin)+(std::size_t(index)+count)*32) return;
            for(int i=0;i<count;++i) {
                auto& rgba=*reinterpret_cast<std::array<std::uint8_t,4>*>(begin+(std::size_t(index)+i)*32);
                rgba=WorldVisuals::Detail::Tint(rgba,w.worldColor);
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    std::int64_t __fastcall Aggregate(void* a,void* b,void* data)
    {
        Scope flight;
        const auto original=aggregateHook.GetOriginal();
        const auto result=original?original(a,b,data):0;
        if(ready.load() && enabled.load()) {
            const auto w=Current().settings;
            if(w.enabled) TintAggregate(data,w);
        }
        return result;
    }
    void* DrawLight(LightFn original,void* a,void* object,void* c,const Config::world_t* w)
    {
        if(!original) return nullptr;
        if(!object || !w || !w->lighting) return original(a,object,c);
        std::array<float,3> saved{};
        bool changed=false;
        __try {
            saved=Field<std::array<float,3>>(object,0xe4);
            auto& rgb=Field<std::array<float,3>>(object,0xe4);
            for(int i=0;i<3;++i) rgb[i]=saved[i]*
                (1.0f+(w->lightColor[i]-1.0f)*w->lightColor[3]);
            changed=true;
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        void* result=nullptr;
        __try {result=original(a,object,c);}
        __finally {if(changed) Field<std::array<float,3>>(object,0xe4)=saved;}
        return result;
    }
    void* __fastcall Light(void* a,void* object,void* c)
    {
        Scope flight;
        const auto w=Current().settings;
        return DrawLight(lightHook.GetOriginal(),a,object,c,ready.load() && enabled.load()?&w:nullptr);
    }
    void __fastcall Sky(void* a,void* b,Primitive* p,int count,void* drawData,void* view,void* stats)
    {
        Scope flight;
        skyCalls.fetch_add(1,std::memory_order_relaxed);
        const auto original=skyHook.GetOriginal();
        if(!original) return;
        if(!ready.load() || !enabled.load() || !p || count<1 || count>65536) {
            original(a,b,p,count,drawData,view,stats);return;
        }
        const auto frame=Current();
        if(!frame.settings.sky) {original(a,b,p,count,drawData,view,stats);return;}
        WorldVisuals::Detail::DrawSky(original,a,b,p,count,drawData,view,stats,frame.settings,nullptr,&skyDiagnostics);
    }
    void DrawTonemap(TonemapFn original,void* object,double time,const Config::world_t* w)
    {
        if(!original) return;
        original(object,time);
        if(!object || !w || !w->exposure) return;
        __try {
            // verified CTonemapSystem::SetExposure (slot 5) writes these three
            // values and disables its interpolation. Do not rewrite its time.
            Field<float>(object,8)=Field<float>(object,0xc)=Field<float>(object,0x10)=w->brightness;
            Field<int>(object,0x14)=Field<int>(object,0x20)=0;
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    void __fastcall Tonemap(void* object,double time)
    {
        Scope flight;
        const auto w=Current().settings;
        DrawTonemap(tonemapHook.GetOriginal(),object,time,ready.load() && enabled.load()?&w:nullptr);
    }

}

bool WorldVisuals::Initialize()
{
    state=new State{};
    colorBuffer=Sigs::GetAbsolute<void**>("WorldColorBuffer",3);
    const bool draw=drawHook.Add(Sigs::Get("WorldDrawArray"),reinterpret_cast<void*>(&Draw));
    const bool aggregate=colorBuffer && aggregateHook.Add(Sigs::Get("WorldAggregate"),reinterpret_cast<void*>(&Aggregate));
    const bool light=lightHook.Add(Sigs::Get("WorldLight"),reinterpret_cast<void*>(&Light));
    const bool sky=skyHook.Add(Sigs::Get("WorldSky"),reinterpret_cast<void*>(&Sky));
    const bool tonemap=tonemapHook.Add(Sigs::Get("WorldTonemap"),reinterpret_cast<void*>(&Tonemap));
    std::printf("[ evo ] world hooks: geometry=%s aggregate=%s lighting=%s sky=%s exposure=%s\n",
        draw?"OK":"unavailable",aggregate?"OK":"unavailable",light?"OK":"unavailable",sky?"OK":"unavailable",tonemap?"OK":"unavailable");
    ready.store(true);return draw && aggregate && light && sky && tonemap;
}
void WorldVisuals::Update()
{
    Scope flight;
    if(!ready.load() || !state) return;
    const auto w=VisualSnapshot::Read().world;
    const bool inGame=I::IsInGame();
    {
        std::lock_guard guard(state->lock);
        state->settings=w;
        generation.fetch_add(1,std::memory_order_release);
    }
    enabled.store(inGame && (w.enabled || w.lighting || w.sky || w.exposure));
    // log on the game thread only; draw workers merely update counters. A
    // resolved detour does not prove the visible sky is using that draw path.
    static ULONGLONG nextLog=0;
    const auto now=GetTickCount64();
    if(w.sky && now>=nextLog) {
        nextLog=now+5000;
        wchar_t path[MAX_PATH]{};
        if(GetTempPathW(MAX_PATH,path)) {
            std::wstring file(path); file += CRYPT_W(L"evo_world.log");
            FILE* log=nullptr;
            if(_wfopen_s(&log,file.c_str(),L"a")==0 && log) {
                std::fprintf(log,"sky in_game=%d requested=%d hooked=%d draws=%llu applied=%llu faults=%llu scene=%p rgba=%.3f,%.3f,%.3f,%.3f\n",
                    inGame,w.sky,skyHook.IsHooked(),skyCalls.load(),skyDiagnostics.applied.load(),skyDiagnostics.faults.load(),
                    reinterpret_cast<void*>(skyDiagnostics.object.load()),w.skyColor[0],w.skyColor[1],w.skyColor[2],w.skyColor[3]);
                std::fclose(log);
            }
        }
    }
}
void WorldVisuals::Shutdown()
{
    ready.store(false);enabled.store(false);
    drawHook.Restore();aggregateHook.Restore();lightHook.Restore();skyHook.Restore();tonemapHook.Restore();
    while(inFlight.load()) Sleep(1);
    drawHook.Remove();aggregateHook.Remove();lightHook.Remove();skyHook.Remove();tonemapHook.Remove();
    delete state;state=nullptr;
}
