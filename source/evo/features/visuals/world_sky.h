#pragma once
#include "world_draw.h"
#include <Windows.h>
#include <atomic>

namespace WorldVisuals::Detail {
struct SkyDrawDiagnostics {
    std::atomic_uint64_t applied{0}, faults{0};
    std::atomic_uintptr_t object{0};
};
using SkyDrawFn=void(__fastcall*)(void*,void*,Chams::Detail::Primitive*,int,void*,void*,void*);
template<class T> T& SkyField(void* p,unsigned offset)
{ return *reinterpret_cast<T*>(static_cast<std::byte*>(p)+offset); }

inline void DrawSky(SkyDrawFn original,void* a,void* b,Chams::Detail::Primitive* p,int count,
                    void* drawData,void* view,void* stats,const Config::world_t& settings,void** binding,
                    SkyDrawDiagnostics* diagnostics=nullptr)
{
    if(!original) return;
    if(!p || count<1 || count>65536) { original(a,b,p,count,drawData,view,stats); return; }
    void* object=nullptr;
    void** savedBinding=nullptr;
    void** savedOverride=nullptr;
    std::array<float,3> savedRgb{};
    bool changed=false,overrideChanged=false;
    __try {
        // installed renderer: last primitive +0x18, sky material +0xd0,
        // RGB +0xe8. The view is argument SIX (entry rsp+0x30), not five.
        object=p[count-1].scene;
        if(diagnostics) diagnostics->object.store(reinterpret_cast<std::uintptr_t>(object),std::memory_order_relaxed);
        if(object) {
            savedBinding=SkyField<void**>(object,0xd0);
            savedRgb=SkyField<std::array<float,3>>(object,0xe8);
            changed=true;
            if(settings.sky) {
                SkyField<std::array<float,3>>(object,0xe8)=SkyTint(savedRgb,settings.skyColor);
                if(diagnostics) diagnostics->applied.fetch_add(1,std::memory_order_relaxed);
            }
            if(binding && *binding && SkyField<int>(binding,0x20)>0) {
                SkyField<void**>(object,0xd0)=binding;
                if(view) {
                    savedOverride=SkyField<void**>(view,0x6e0);
                    if(savedOverride) {
                        SkyField<void**>(view,0x6e0)=binding; overrideChanged=true;
                    }
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if(diagnostics) diagnostics->faults.fetch_add(1,std::memory_order_relaxed);
    }
    __try { original(a,b,p,count,drawData,view,stats); }
    __finally {
        if(overrideChanged) SkyField<void**>(view,0x6e0)=savedOverride;
        if(changed) {
            SkyField<void**>(object,0xd0)=savedBinding;
            SkyField<std::array<float,3>>(object,0xe8)=savedRgb;
        }
    }
}
}
