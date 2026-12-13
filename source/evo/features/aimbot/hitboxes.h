#pragma once
#include "lagcomp.h"
namespace Hitboxes {
    // native CUtlVector<CTransform> header used by GetTransformsForHitboxList.
    // the owned vector remains alive for the entire scoped game trace.
    struct Pose {int count=0,pad=0;std::uint64_t reserved=0;const LagComp::Transform* transforms=nullptr;int capacity=0,flags=0;};
    class Rewind {
        Pose pose;
        Pose** slot;
        Pose* original;
    public:
        Rewind(Pose** overrideSlot,const LagComp::Record& record):
            pose{int(record.transforms.size()),0,0,record.transforms.data(),int(record.transforms.size()),0x40000000},
            slot(overrideSlot),original(slot?*slot:nullptr) {if(slot) *slot=&pose;}
        ~Rewind() {if(slot) *slot=original;}
        Rewind(const Rewind&)=delete;Rewind& operator=(const Rewind&)=delete;
    };
}
