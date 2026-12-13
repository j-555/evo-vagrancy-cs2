#pragma once
#include "../../config/config.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <cstring>
#include <vector>

namespace Chams::Detail
{
    // current client getters use a redundant REX prefix (40 53 = push rbx).
    // check this once per class, never once per generated mesh.
    inline bool IsClassGetter(std::span<const std::uint8_t> code)
    {
        constexpr std::uint8_t prefix[]{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xda,0x48,0x8d,0x15};
        return code.size()>=sizeof(prefix) && !std::memcmp(code.data(),prefix,sizeof(prefix));
    }
    struct Owner { std::uint32_t handle=0xffffffff; int target=-1; };
    struct Owners
    {
        std::array<Owner,128> entries{};
        int count=0;
        void Add(std::uint32_t handle,int target)
        {
            if(handle==0xffffffff || !(handle&0x7fff) || target<0 || target>=4 || count>=int(entries.size())) return;
            entries[count++]={handle,target};
        }
        void Sort() { std::sort(entries.begin(),entries.begin()+count,[](const Owner& a,const Owner& b){return a.handle<b.handle;}); }
        int Find(std::uint32_t handle) const
        {
            const auto end=entries.begin()+count;
            const auto it=std::lower_bound(entries.begin(),end,handle,[](const Owner& a,std::uint32_t b){return a.handle<b;});
            return it!=end && it->handle==handle?it->target:-1;
        }
    };
    // verified against the installed scenesystem's two primitive vectors.
    struct Primitive
    {
        std::byte prefix[0x18];
        void* scene;
        void* material;
        void* material2;
        std::byte middle[0x20];
        std::array<std::uint8_t,4> color;
        float multiplier;
        std::byte suffix[0x18];
    };
    static_assert(sizeof(Primitive)==0x70);
    static_assert(offsetof(Primitive,color)==0x50);
    struct Buffer
    {
        Primitive* primary;
        int primaryCapacity,primaryCount;
        int secondaryCount,pad;
        Primitive* secondary;
        int secondaryCapacity,secondaryFlags;
    };
    static_assert(offsetof(Buffer,secondary)==0x18);
    struct Pass { int material=0; bool occluded=false; std::array<float,4> color{}; bool overlay=false; };
    struct Plan { Pass passes[4]{}; int count=0; };
    inline Plan MakePlan(const Config::chams_t& c)
    {
        Plan result;
        if(!c.enabled) return result;
        if(c.occluded) {
            if(c.occludedMaterial>0 && Config::ValidChamsMaterial(c.occludedMaterial))
                result.passes[result.count++]={c.occludedMaterial,true,c.occludedColor};
            if(c.occludedGlow) result.passes[result.count++]={2,true,c.occludedGlowColor,true};
        }
        // always generate the visible base; original material is index zero.
        result.passes[result.count++]={Config::ValidChamsMaterial(c.visibleMaterial)?c.visibleMaterial:1,false,c.visibleColor};
        if(c.visibleGlow) result.passes[result.count++]={2,false,c.visibleGlowColor,true};
        return result;
    }
    inline std::array<std::uint8_t,4> Rgba(const std::array<float,4>& c)
    {
        std::array<std::uint8_t,4> out{};
        for(size_t i=0;i<4;++i)
            out[i]=std::isfinite(c[i])?static_cast<std::uint8_t>(std::clamp(c[i],0.0f,1.0f)*255+0.5f):0;
        return out;
    }
    inline bool ValidRange(int begin,int end,int capacity)
    {
        return begin>=0 && begin<=end && end-begin<=4096 && end<=capacity && capacity<=1048576;
    }
    inline bool ValidCount(int count,int capacity)
    {
        return count>=0 && count<=capacity && capacity<=1048576;
    }
    using VectorAllocFn=void*(__fastcall*)(void*,bool,std::size_t,std::size_t);
    inline bool ReserveCopies(Buffer& buffer,int additional,VectorAllocFn allocate)
    {
        if(!ValidCount(buffer.primaryCount,buffer.primaryCapacity) ||
            !ValidCount(buffer.secondaryCount,buffer.secondaryCapacity) || additional<0 || additional>4096)
            return false;
        const int secondaryNeeded=buffer.secondaryCount+
            std::max(0,additional-(buffer.primaryCapacity-buffer.primaryCount));
        if(secondaryNeeded<=buffer.secondaryCapacity) return true;
        if(!allocate || (buffer.secondaryFlags&0x40000000)) return false;
        const int capacity=std::max({32,secondaryNeeded,buffer.secondaryCapacity*2});
        if(capacity>1048576) return false;
        // use the exact allocator/ownership flags used by this scene buffer's grow path.
        void* next=allocate(buffer.secondary,(buffer.secondaryFlags&0xc0000000)==0,
            std::size_t(capacity)*sizeof(Primitive),std::size_t(buffer.secondaryCapacity)*sizeof(Primitive));
        if(!next) return false;
        buffer.secondary=static_cast<Primitive*>(next);
        buffer.secondaryCapacity=capacity;buffer.secondaryFlags&=0x3fffffff;
        return true;
    }
    inline void AppendReserved(Buffer& buffer,const Primitive& primitive)
    {
        if(buffer.primaryCount<buffer.primaryCapacity)
            buffer.primary[buffer.primaryCount++]=primitive;
        else buffer.secondary[buffer.secondaryCount++]=primitive;
    }
    inline void Apply(Primitive* begin,Primitive* end,void* scene,void* material,const std::array<float,4>& color)
    {
        const auto rgba=Rgba(color);
        for(auto p=begin;p!=end;++p) if(p->scene==scene) {
            p->material=p->material2=material;
            p->color=rgba;
        }
    }
    // CUtlStringToken (case-insensitive Murmur2, seed 0x31415926).
    // installed shader feature metadata declares these colour modes.
    inline bool IsColourMode(std::uint32_t mode)
    {
        return mode==0xbd79f698u || mode==0x75de364eu; // csgoForward / Default
    }
    inline bool IsDepthMode(std::uint32_t mode) { return mode==0x37233ba9u; }
    using DrawFn=void(__fastcall*)(void*,void*,Primitive*,int,void*,void*,void*);
    using HistoryFn=void(*)(void*,void*,Primitive*,int,void*,void*,void*,int);
    using MaterialSet=void*[Config::chamsMaterialCount][2];
    struct MaskCallbacks
    {
        bool (*ready)(void* context);
        DrawFn mark,hidden,clear;
        DrawFn depth=nullptr;
    };
    inline bool SparseMaterial(int material) {return material==3 || material==6;}
    inline bool GhostBase(const Plan& plan)
    {
        for(int i=0;i<plan.count;++i)
            if(!plan.passes[i].occluded && !plan.passes[i].overlay && SparseMaterial(plan.passes[i].material)) return true;
        return false;
    }
    template<class FindTarget>
    void DrawDepthBatch(DrawFn original,void* desc,void* context,Primitive* primitives,int count,
                        void* drawData,void* view,void* stats,const Plan (&plans)[4],
                        const MaterialSet& materials,FindTarget targetOf)
    {
        // a native early depth silhouette prevents the background from being
        // shaded beneath additive ghost chams. Keep it only for other models.
        for(int begin=0;begin<count;) {
            const int target=targetOf(primitives[begin].scene);
            int end=begin+1;
            while(end<count && targetOf(primitives[end].scene)==target) ++end;
            if(target<0 || !materials[3][0] || !GhostBase(plans[target]))
                original(desc,context,primitives+begin,end-begin,drawData,view,stats);
            begin=end;
        }
    }
    inline bool NeedsMask(const Plan& plan)
    {
        bool ghost=false,hidden=false;
        for(int i=0;i<plan.count;++i) {
            const auto& pass=plan.passes[i];
            hidden|=pass.occluded;
            ghost|=!pass.occluded && !pass.overlay && SparseMaterial(pass.material);
        }
        return ghost && hidden;
    }
    inline void DrawPasses(DrawFn original,void* desc,void* context,Primitive* primitives,int count,
                           void* drawData,void* view,void* stats,const Plan& plan,const MaterialSet& materials,int phase=-1)
    {
        // native scene sorting happens BEFORE this callback. Submit each pass
        // synchronously here, rather than queueing duplicates that can be sorted
        // after (or merged with) the visible geometry. Never tint native buffers.
        constexpr int capacity=256;
        if(!original) return;
        if(!primitives || count<1 || count>capacity || !plan.count) {
            if(phase!=0) original(desc,context,primitives,count,drawData,view,stats); return;
        }
        std::array<Primitive,capacity> copy;
        for(int i=0;i<plan.count;++i) {
            const auto& pass=plan.passes[i];
            if(phase>=0 && pass.occluded!=(phase==0)) continue;
            void* material=materials[pass.material][pass.occluded?1:0];
            if(pass.material && !material && (pass.occluded || pass.overlay)) continue;
            std::copy_n(primitives,count,copy.begin());
            if(material) for(int mesh=0;mesh<count;++mesh) {
                copy[mesh].material=copy[mesh].material2=material;
                copy[mesh].color=Rgba(pass.color);
            }
            // argument five is the batch material, used by native mode checks.
            original(desc,context,copy.data(),count,material?material:drawData,view,stats);
        }
    }

    class DrawQueue
    {
        struct Run {
            void *desc,*context,*drawData,*view,*stats;
            int begin,count,target;
            Plan plan;
        };
        std::vector<Primitive> meshes;
        std::vector<Run> runs;
    public:
        void Clear() { meshes.clear(); runs.clear(); }
        bool Empty() const { return runs.empty(); }
        bool Append(void* desc,void* context,const Primitive* primitives,int count,
                    void* drawData,void* view,void* stats,int target,const Plan& plan)
        {
            if(!primitives || count<1 || count>256 || meshes.size()+count>65536) return false;
            const int begin=int(meshes.size());
            try {
                // allocate the record first so a failed mesh allocation can roll
                // back without losing any previously recorded draw.
                runs.push_back({desc,context,drawData,view,stats,begin,count,target,plan});
                try { meshes.insert(meshes.end(),primitives,primitives+count); }
                catch(...) { runs.pop_back();throw; }
                return true;
            } catch(...) { return false; }
        }
        template<class Submitted> bool Flush(DrawFn original,const MaterialSet& materials,Submitted submitted,
                                              const MaskCallbacks* mask=nullptr,HistoryFn history=nullptr)
        {
            // the list includes different native callbacks/material batches.
            // flush before the native command list is sealed, while the view,
            // context, stats and referenced geometry are still alive.
            const bool ready=mask && !runs.empty() &&
                std::all_of(runs.begin(),runs.end(),[&](const Run& run){return mask->ready(run.context);});
            // the background has now rendered without a native ghost silhouette.
            // rebuild ghost depth without colour before either chams phase, so
            // front/rear models still occlude one another correctly.
            if(ready && mask->depth && materials[3][0]) for(const auto& run:runs)
                if(GhostBase(run.plan)) mask->depth(run.desc,run.context,meshes.data()+run.begin,run.count,
                    run.drawData,run.view,run.stats);
            const bool masked=ready &&
                std::any_of(runs.begin(),runs.end(),[](const Run& run){return NeedsMask(run.plan);}) &&
                materials[3][0];
            // mark ALL visible models first, including models in separate native
            // batches. Hidden additive surfaces must not shine through a front
            // ghost model, or through another visible part of the same model.
            if(masked) for(const auto& run:runs)
                mask->mark(run.desc,run.context,meshes.data()+run.begin,run.count,
                    run.drawData,run.view,run.stats);
            for(int phase=0;phase<2;++phase) for(const auto& run:runs) {
                if(history && run.target==0) history(run.desc,run.context,meshes.data()+run.begin,
                    run.count,run.drawData,run.view,run.stats,phase);
                DrawPasses(masked && phase==0?mask->hidden:original,
                    run.desc,run.context,meshes.data()+run.begin,run.count,
                    run.drawData,run.view,run.stats,run.plan,materials,phase);
                submitted(run.target,run.plan,phase);
            }
            if(masked) for(const auto& run:runs)
                mask->clear(run.desc,run.context,meshes.data()+run.begin,run.count,
                    run.drawData,run.view,run.stats);
            Clear();
            return masked;
        }
    };

    template<class FindTarget,class Submitted>
    void DrawBatch(DrawFn original,void* desc,void* context,Primitive* primitives,int count,
                   void* drawData,void* view,void* stats,const Plan (&plans)[4],
                   const MaterialSet& materials,FindTarget targetOf,Submitted submitted,DrawQueue* queue=nullptr,
                   const MaskCallbacks* mask=nullptr,HistoryFn history=nullptr)
    {
        if(!queue && mask && mask->depth && materials[3][0] && mask->ready(context)) {
            for(int begin=0;begin<count;) {
                void* object=primitives[begin].scene;
                const int target=targetOf(object);
                int end=begin+1;
                while(end<count && primitives[end].scene==object && end-begin<256) ++end;
                if(target>=0 && GhostBase(plans[target]))
                    mask->depth(desc,context,primitives+begin,end-begin,drawData,view,stats);
                begin=end;
            }
        }
        // phase the whole batch, including discontiguous meshes and multiple
        // owners. A later hidden owner must never overwrite a visible one.
        for(int phase=0;phase<2;++phase) for(int begin=0;begin<count;) {
            void* object=primitives[begin].scene;
            const int target=targetOf(object);
            int end=begin+1;
            if(target<0) {
                while(end<count && targetOf(primitives[end].scene)<0) ++end;
                if(phase==1) original(desc,context,primitives+begin,end-begin,drawData,view,stats);
            } else {
                while(end<count && primitives[end].scene==object && end-begin<256) ++end;
                if(queue) {
                    if(phase==0 && !queue->Append(desc,context,primitives+begin,end-begin,
                        drawData,view,stats,target,plans[target]))
                        original(desc,context,primitives+begin,end-begin,drawData,view,stats);
                } else {
                    if(history && target==0) history(desc,context,primitives+begin,end-begin,drawData,view,stats,phase);
                    DrawPasses(original,desc,context,primitives+begin,end-begin,
                        drawData,view,stats,plans[target],materials,phase);
                    submitted(target,plans[target],phase);
                }
            }
            begin=end;
        }
    }

}
