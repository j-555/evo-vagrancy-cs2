#pragma once
#include "../../utils/memory/vtable/vtable.h"
#include <cstddef>
#include <cstdint>

namespace Weather::Native {
    // read-only resource binding used by both engine and client creation.
    struct Binding {
        void* definition=nullptr;
        void* name=nullptr;
        std::byte metadata[16]{};
        std::int32_t references=0;
    };
    static_assert(offsetof(Binding,references)==0x20);
    enum class Status {ready,missing,pending,errorEffect,fault};
    inline Status Inspect(const Binding* binding,const Binding* error) {
        if(!binding) return Status::missing;
        if(binding==error || (error && binding->definition && binding->definition==error->definition)) return Status::errorEffect;
        if(binding->references<=0 || !binding->definition) return Status::pending;
        return Status::ready;
    }
    template<class Find> Status Resolve(void* manager,const char* resource,Find find) {
        void* error=nullptr;void* binding=nullptr;
        auto errorResult=find(manager,&error,"particles/error/error.vpcf",false);
        auto result=find(manager,&binding,resource,false);
        if(errorResult!=&error || result!=&binding) return Status::fault;
        auto errorBinding=static_cast<const Binding*>(error);
        if(Inspect(errorBinding,nullptr)!=Status::ready) return Status::pending;
        return Inspect(static_cast<const Binding*>(binding),errorBinding);
    }
    class Engine {
        using FindFn=void**(__fastcall*)(void*,void**,const char*,bool);
        void* manager_=nullptr;
        FindFn find_=nullptr;
    public:
        bool Initialize(void* verifiedFind) {
            manager_=nullptr;find_=nullptr;
            __try {
                auto module=GetModuleHandleW(L"particles.dll");
                auto factory=module?reinterpret_cast<void*(__cdecl*)(const char*,int*)>(GetProcAddress(module,"CreateInterface")):nullptr;
                if(!factory || !verifiedFind) return false;
                auto manager=factory("ParticleSystemMgr003",nullptr);
                auto target=VTable::Get<VTableIndex::kParticleSystemFindDefinition>(manager);
                MEMORY_BASIC_INFORMATION region{};
                if(target!=verifiedFind || !VirtualQuery(target,&region,sizeof(region)) || region.AllocationBase!=module) return false;
                manager_=manager;find_=reinterpret_cast<FindFn>(target);return true;
            } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
        }
        bool Ready() const {return manager_ && find_;}
        Status Lookup(const char* resource) {
            if(!Ready()) return Status::fault;
            __try {
                // output-reference ABI matches the engine's name-based creator.
                // borrowed resource bindings remain owned by the resource system.
                return Resolve(manager_,resource,find_);
            } __except(EXCEPTION_EXECUTE_HANDLER) {manager_=nullptr;find_=nullptr;return Status::fault;}
        }
    };
}
