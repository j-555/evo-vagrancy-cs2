#pragma once
#include "lagcomp.h"
#include <array>
#include <cstddef>
#include <cstring>

namespace Aimbot::ShotTrace {
    // gameTrace and Ray_t are opaque here. Only fields verified in the native
    // direct-hitbox routine are exposed; each invocation starts with fresh data.
    struct alignas(16) Result {
        std::array<std::byte,256> bytes{};
        template<class T> T Read(std::size_t offset) const {
            T value;std::memcpy(&value,bytes.data()+offset,sizeof(value));return value;
        }
        template<class T> void Write(std::size_t offset,T value) {
            std::memcpy(bytes.data()+offset,&value,sizeof(value));
        }
        Result() {Write(0xac,1.0f);}
    };
    using ClipFn=bool(*)(void*,void*,void*,void*,LagComp::Vec*,LagComp::Vec*,unsigned);
    using FilterFn=void*(*)(void*,void*,std::uint64_t,unsigned char,unsigned char);
    struct alignas(16) Filter {
        std::array<std::byte,128> bytes{};
        void Initialize(FilterFn init,void* local,void* skip=nullptr) {
            init(bytes.data(),local,0x1c300b,3,15);
            if(skip) {
                Filter other;init(other.bytes.data(),skip,0x1c300b,3,15);
                // two entity handles, two owner handles, two hierarchy IDs.
                // keep the firing filter's first (local) skip and owner intact.
                std::memcpy(bytes.data()+0x24,other.bytes.data()+0x20,4);
                std::memcpy(bytes.data()+0x2c,other.bytes.data()+0x28,4);
                std::memcpy(bytes.data()+0x32,other.bytes.data()+0x30,2);
            }
            bytes[0x39]|=std::byte{2};
            std::uint64_t flags;std::memcpy(&flags,bytes.data()+0x10,8);
            flags|=0x4000000000ull;std::memcpy(bytes.data()+0x10,&flags,8);
        }
    };
    template<class Group,class Clear> bool Intersects(ClipFn clip,void* target,
        LagComp::Vec start,LagComp::Vec end,unsigned selected,Group group,Clear clear) {
        if(!clip || !target || !selected || !start.Finite() || !end.Finite()) return false;
        alignas(16) std::byte ray[64]{};Result result;
        auto delta=end-start;
        // clipRayToHitboxes takes a delta, unlike TraceShape's absolute end.
        // its unused service argument is not dereferenced by this implementation.
        if(!clip(nullptr,result.bytes.data(),target,ray,&start,&delta,0)) return false;
        const float fraction=result.Read<float>(0xac);
        const auto definition=result.Read<void*>(0x10);
        if(result.Read<void*>(8)!=target || !definition || !std::isfinite(fraction) ||
           fraction<0 || fraction>=1 || !(group(definition)&selected)) return false;
        // physics is used only for blockers up to the actual historical impact.
        // the target's current body is skipped; it is not this record's geometry.
        return clear(start,start+delta*fraction,target);
    }
}
