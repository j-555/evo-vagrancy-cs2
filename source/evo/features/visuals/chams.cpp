#include "chams.h"
#include "../../utils/crypto/strcrypt.h"
#include "../../utils/log/log.h"
#include "chams_draw.h"
#include "chams_mask.h"
#include "world_draw.h"
#include "../../utils/poly/poly.h"
#include "history_chams_draw.h"
#include "../aimbot/aimbot.h"
#include "materials.h"
#include "visual_snapshot.h"
#include "../../hooks/includeHooks.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../utils/memory/vtable/vtable.h"
#include "../../utils/schema/schema.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"
#include <Windows.h>
#include <intrin.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
    using DrawFn=Chams::Detail::DrawFn;
    using SetTypeFn=void*(__fastcall*)(void*,unsigned,unsigned);
    struct Kv3Id { const char* name; std::uint64_t low,high; };
    // current tier0 export has six arguments, unlike the old nine-argument signature.
    using LoadFn=bool(__fastcall*)(void*,void*,const char*,const Kv3Id&,const char*,unsigned);
    using GetAttributeFn=int(__fastcall*)(void*,std::uint32_t,int);
    GetAttributeFn getAttribute=nullptr;
    using CreateFn=std::int64_t(__fastcall*)(void*,void*,const char*,void*,unsigned,unsigned);
    struct Handle { void** binding=nullptr; const void* name=nullptr; };
    CInlineHookObj<DrawFn> hook;
    using LayerFn=void(__fastcall*)(void*,void*,void*,void*,unsigned,void*);
    using FlushFn=void(__fastcall*)(void*);
    CInlineHookObj<LayerFn> layerHook;
    CInlineHookObj<FlushFn> flushHook;
    using UploadFn=void(__fastcall*)(void*,void*);
    CInlineHookObj<UploadFn> uploadHook;
    std::mutex packetsLock;
    std::vector<std::shared_ptr<Chams::History::Packet>> pendingPackets;
    std::atomic_bool historyReady=false;
    void* sealReturn=nullptr;
    thread_local Chams::Detail::DrawQueue* currentQueue=nullptr;
    // coordinate historical submissions with the upload boundary. Historical
    // scenes and meshes are owned copies; live scene fields are never replaced.
    std::recursive_mutex sceneDrawLock;
    std::atomic_uint completedLists=0,queueFaults=0;
    std::atomic_uint maskedLists=0;
    std::atomic_uint suppressedGhostDepth=0;
    Chams::Detail::MaskStates maskStates;
    bool maskReady=false;

    SetTypeFn setType=nullptr;
    LoadFn loadKv3=nullptr;
    CreateFn createMaterial=nullptr;
    Handle handles[Config::chamsMaterialCount][2]{};
    Chams::Detail::MaterialSet materials{};
    std::atomic_bool active=false,materialsReady=false;
    std::atomic_uint inFlight=0;
    std::atomic_uint seenTargets=0;
    std::atomic_uint emittedPasses=0;
    bool materialAttempted=false;
    struct Fields { unsigned team=0,health=0,controller=0,pawn=0,identity=0,identityFlags=0,
        arms=0,scene=0,child=0,sibling=0,nodeOwner=0; } fields;
    struct Frame {
        Chams::Detail::Owners owners;
        Chams::Detail::Plan plans[4];
    } published;
    std::mutex frameLock;
    std::atomic_uint generation=0;
    std::atomic_bool enabled=false;
    std::unordered_map<void*,int> classCache; // game thread only, bounded by class count.


    void Log(const char* message)
    {
        EvoLog::File(CRYPT("evo_chams.log"), "%s", message);
    }
    template<class T> T Read(const void* p,unsigned offset)
    { return *reinterpret_cast<const T*>(static_cast<const std::byte*>(p)+offset); }

    bool MaskContext(void* context)
    {
        if(!maskReady || !materials[4][0] || !context) return false;
        __try {
            auto table=*static_cast<void***>(context);
            // verified shared implementation for the installed immediate and
            // software-command-list DX11 contexts. Do not use these offsets or
            // COM pointers on another renderer/context layout.
            constexpr unsigned char depth[]{0x48,0x89,0x91,0x58,0x0a,0,0,0x44,0x89,0x81,0x60,0x0a,0,0,0xc3};
            constexpr unsigned char blend[]{0x48,0x89,0x91,0x68,0x0a,0,0,0x4d,0x85,0xc0};
            constexpr unsigned char applyDepth[]{0x48,0x8b,0x81,0x58,0x0a,0,0,0x48,0x85,0xc0};
            constexpr unsigned char applyBlend[]{0x48,0x8b,0x81,0x68,0x0a,0,0,0x48,0x85,0xc0};
            const auto module=GetModuleHandleW(L"rendersystemdx11.dll");
            MEMORY_BASIC_INFORMATION region{};
            return module && VirtualQuery(table[44],&region,sizeof(region)) && region.AllocationBase==module &&
                !std::memcmp(table[44],depth,sizeof(depth)) && !std::memcmp(table[47],blend,sizeof(blend)) &&
                !std::memcmp(table[43],applyDepth,sizeof(applyDepth)) && !std::memcmp(table[46],applyBlend,sizeof(applyBlend));
        } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    class MaskScope
    {
        using DepthFn=void(__fastcall*)(void*,ID3D11DepthStencilState*,unsigned);
        using BlendFn=void(__fastcall*)(void*,ID3D11BlendState*,const float*,unsigned);
        void* context;
        DepthFn setDepth,applyDepth;
        BlendFn setBlend,applyBlend;
        ID3D11DepthStencilState *depthOverride,*depth;
        ID3D11BlendState *blendOverride,*blend;
        unsigned depthReference,overrideReference,blendMask,overrideMask;
        std::array<float,4> blendFactor,overrideFactor;
    public:
        MaskScope(void* value,Chams::Detail::MaskStage stage):context(value)
        {
            auto table=*static_cast<void***>(context);
            setDepth=reinterpret_cast<DepthFn>(table[44]);applyDepth=reinterpret_cast<DepthFn>(table[43]);
            setBlend=reinterpret_cast<BlendFn>(table[47]);applyBlend=reinterpret_cast<BlendFn>(table[46]);
            depthOverride=Read<ID3D11DepthStencilState*>(context,0xa58);overrideReference=Read<unsigned>(context,0xa60);
            depth=Read<ID3D11DepthStencilState*>(context,0xa20);depthReference=Read<unsigned>(context,0xa28);
            blendOverride=Read<ID3D11BlendState*>(context,0xa68);overrideFactor=Read<std::array<float,4>>(context,0xa70);
            overrideMask=Read<unsigned>(context,0xa80);
            blend=Read<ID3D11BlendState*>(context,0xa30);blendFactor=Read<std::array<float,4>>(context,0xa38);
            blendMask=Read<unsigned>(context,0xa48);
            // native states are engine-owned, and remain valid throughout this
            // synchronous callback. The installed CS2 camera uses reverse depth;
            // honour a populated context's comparison when another view differs.
            bool reverse=true;
            if(depth) {
                D3D11_DEPTH_STENCIL_DESC d{};depth->GetDesc(&d);
                if(d.DepthFunc==D3D11_COMPARISON_LESS || d.DepthFunc==D3D11_COMPARISON_LESS_EQUAL) reverse=false;
            }
            ID3D11DepthStencilState* state=stage==Chams::Detail::MaskStage::Hidden?maskStates.hidden.Get():
                stage==Chams::Detail::MaskStage::Mark?maskStates.mark[reverse].Get():
                stage==Chams::Detail::MaskStage::Depth?maskStates.depth[reverse].Get():maskStates.clear[reverse].Get();
            const auto reference=Chams::Detail::MaskReference(stage);
            setDepth(context,state,reference);applyDepth(context,state,reference);
            if(stage!=Chams::Detail::MaskStage::Hidden) {
                setBlend(context,maskStates.noColour.Get(),nullptr,~0u);
                applyBlend(context,maskStates.noColour.Get(),nullptr,~0u);
            }
        }
        ~MaskScope()
        {
            setDepth(context,depthOverride,overrideReference);
            applyDepth(context,depth,depthReference);
            setBlend(context,blendOverride,overrideFactor.data(),overrideMask);
            applyBlend(context,blend,blendFactor.data(),blendMask);
        }
    };

    void MaskGeometry(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                      void* drawData,void* view,void* stats,Chams::Detail::MaskStage stage)
    {
        MaskScope scope(context,stage);
        Chams::Detail::Plan plan{};plan.count=1;plan.passes[0]={4,false,{1,1,1,1}};
        Chams::Detail::DrawPasses(hook.GetOriginal(),desc,context,primitives,count,drawData,view,stats,plan,materials);
    }
    void __fastcall MarkGeometry(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                                 void* drawData,void* view,void* stats)
    { MaskGeometry(desc,context,primitives,count,drawData,view,stats,Chams::Detail::MaskStage::Mark); }
    void __fastcall ClearGeometry(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                                  void* drawData,void* view,void* stats)
    { MaskGeometry(desc,context,primitives,count,drawData,view,stats,Chams::Detail::MaskStage::Clear); }
    void __fastcall GhostDepth(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                               void* drawData,void* view,void* stats)
    { MaskGeometry(desc,context,primitives,count,drawData,view,stats,Chams::Detail::MaskStage::Depth); }
    void __fastcall MaskedHidden(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                                 void* drawData,void* view,void* stats)
    {
        MaskScope scope(context,Chams::Detail::MaskStage::Hidden);
        hook.GetOriginal()(desc,context,primitives,count,drawData,view,stats);
    }
    const Chams::Detail::MaskCallbacks maskCallbacks{MaskContext,MarkGeometry,MaskedHidden,ClearGeometry,GhostDepth};

    bool MakeMaterial(const char* name,const char* text,Handle& handle,void*& material)
    {
        // retain each KV3 arena for the engine's material lifetime. There are only
        // a bounded material catalog; never free storage while the renderer references it.
        void* storage=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,4480);
        if(!storage) return false;
        __try {
            void* kv=setType(storage,1,6);
            // match the generic UUID in the KV3 text headers, in little-endian halves.
            const Kv3Id id{"generic",0x469806E97412167CULL,0xE73790B53EE6F2AFULL};
            if(!kv || !loadKv3(kv,nullptr,text,id,"",0)) return false;
            createMaterial(nullptr,&handle,name,kv,0,1);
            material=handle.binding?*handle.binding:nullptr;
            return material!=nullptr;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    int ClassTarget(void* entity)
    {
        __try {
            if(!entity) return -1;
            auto vtable=*reinterpret_cast<void***>(entity);
            const auto cached=classCache.find(vtable);
            if(cached!=classCache.end()) return cached->second;
            auto getClass=VTable::Get<VTableIndex::kEntitySchemaClassInfo>(entity);
            if(!getClass || !Chams::Detail::IsClassGetter({static_cast<const std::uint8_t*>(getClass),12})) return -1;
            void* binding=nullptr;
            reinterpret_cast<void(__fastcall*)(void*,void**)>(getClass)(entity,&binding);
            const char* name=binding?Read<const char*>(binding,8):nullptr;
            if(!name) return -1;
            const int target=!std::strcmp(name,"C_CS2HudModelArms")?2:
                (!std::strcmp(name,"C_CS2HudModelWeapon")?3:-1);
            classCache.emplace(vtable,target);
            return target;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    void AddOwner(Chams::Detail::Owners& owners,void* entity,int target)
    {
        if(!entity) return;
        auto identity=Read<void*>(entity,fields.identity);
        if(!identity) return;
        const auto raw=Read<std::uint32_t>(identity,0x10);
        if(raw==0xffffffff) return;
        // match the installed client's scene-object owner writer, including its
        // serial adjustment for identities flagged as a predicted entity.
        const auto serial=(raw>>15)-(Read<std::uint32_t>(identity,fields.identityFlags)&1u);
        owners.Add((raw&0x7fff)|(serial<<15),target);
    }

    void CollectOwners(Chams::Detail::Owners& owners,const Config::visuals_t& settings,bool history)
    {
        __try {
            if(!I::GameEntity || !I::GameEntity->Instance || !I::IsInGame()) return;
            auto local=I::GetLocalPawn();
            if(!local) return;
            const auto localTeam=Read<std::uint8_t>(local,fields.team);
            for(int index=1;index<=64;++index) {
                auto controller=I::GameEntity->Instance->Get<void>(index);
                if(!controller) continue;
                const auto handle=Read<CBaseHandle>(controller,fields.pawn);
                auto pawn=I::GameEntity->Instance->Get<void>(handle);
                if(!pawn || Read<int>(pawn,fields.health)<=0) continue;
                const auto back=Read<CBaseHandle>(pawn,fields.controller);
                if(!back.valid() || back.index()!=index) continue;
                const auto team=Read<std::uint8_t>(pawn,fields.team);
                const int target=pawn==local?1:((team==2 || team==3) && team!=localTeam?0:-1);
                if(target>=0 && (settings.chams[target].enabled || (target==0 && history))) AddOwner(owners,pawn,target);
            }
            if(!fields.arms || (!settings.chams[2].enabled && !settings.chams[3].enabled)) return;
            auto arms=I::GameEntity->Instance->Get<void>(Read<CBaseHandle>(local,fields.arms));
            if(!arms || ClassTarget(arms)!=2) return;
            if(settings.chams[2].enabled) AddOwner(owners,arms,2);
            if(!settings.chams[3].enabled || !fields.scene || !fields.child || !fields.sibling || !fields.nodeOwner) return;
            auto node=Read<void*>(arms,fields.scene);
            if(!node) return;
            // the HUD weapon is a child of the arms scene node. No full entity scan.
            auto child=Read<void*>(node,fields.child);
            for(int i=0;child && i<32;++i,child=Read<void*>(child,fields.sibling)) {
                auto entity=Read<void*>(child,fields.nodeOwner);
                if(ClassTarget(entity)==3) AddOwner(owners,entity,3);
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) { owners.count=0; }
    }

    int Target(void* object,const Chams::Detail::Owners& owners)
    {
        __try {
            // verified at client RVA 1c566f: mov [scene+0xc0], normalized handle.
            // serial-aware lookup excludes stale/recycled entities without game calls.
            return object?owners.Find(Read<std::uint32_t>(object,0xc0)):-1;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    std::uint32_t ViewMode(void* context,void* view)
    {
        __try {
            if(!context || !view || !getAttribute) return 0;
            // exactly the mode resolution in installed AnimatableDrawArray:
            // render-context override first, then the view's shader-mode token.
            const auto overrideMode=getAttribute(static_cast<std::byte*>(context)+0x120,0x8a1c6045u,0);
            const auto mode=overrideMode?std::uint32_t(overrideMode):Read<std::uint32_t>(view,0x30);
            return mode;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    void Submitted(int target,const Chams::Detail::Plan& plan,int phase)
    {
        seenTargets.fetch_or(1u<<target,std::memory_order_relaxed);
        unsigned mask=0;
        for(int i=0;i<plan.count;++i) {
            const auto& pass=plan.passes[i];
            if(pass.occluded!=(phase==0)) continue;
            if(!pass.material || materials[pass.material][pass.occluded?1:0])
                mask|=1u<<((pass.occluded?2:0)+(pass.overlay?1:0));
        }
        emittedPasses.fetch_or(mask,std::memory_order_relaxed);
    }
    struct FlightGuard {
        FlightGuard(){inFlight.fetch_add(1,std::memory_order_acq_rel);}
        ~FlightGuard(){inFlight.fetch_sub(1,std::memory_order_acq_rel);}
    };
    void __fastcall UploadHistory(void* manager,void* context) {
        FlightGuard guard;
        // fa730 drains the bone jobs, drains the morph jobs, then submits their
        // buffers. Holding owners until it returns covers both deferred reads.
        std::vector<std::shared_ptr<Chams::History::Packet>> consumed;
        {std::lock_guard draws(sceneDrawLock);std::lock_guard lock(packetsLock);consumed.swap(pendingPackets);}
        if(auto original=uploadHook.GetOriginal()) original(manager,context);
    }
    bool PreparePacketNative(Chams::History::Packet* packet,void* source,
                             Chams::Detail::Primitive* primitives,int count) {
        __try {
            // bypass the live frame-data cache. The native worker must read this
            // scene's world-bone matrices and apply the model's inverse bind pose.
            packet->CopyScene(source);
            for(int i=0;i<count;++i) {
                auto& mesh=*packet->meshes[i];
                auto original=Read<void*>(primitives+i,0);
                if(!original) return false;
                auto cache=Read<void*>(original,0x60);if(!cache) return false;
                // the mesh's packed cache key otherwise reuses this frame's GPU
                // palette. A separate cache also keeps the live draw untouched.
                packet->CopyMesh(mesh,original,cache,packet->primitives[i]);
                packet->primitives[i].scene=packet->scene.data();
            }
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    bool ReadScenePose(void* scene,Chams::History::SceneState* pose,std::uint32_t* owner) {
        __try {
            *owner=Read<std::uint32_t>(scene,0xc0);
            pose->count=Read<int>(scene,0xd0);pose->bones=Read<Chams::History::Matrix*>(scene,0xd8);
            std::memcpy(&pose->transform,static_cast<std::byte*>(scene)+0x30,sizeof(pose->transform));
            return pose->count>0 && pose->count<=256 && pose->bones;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    void DrawHistorical(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                        void* drawData,void* view,void* stats,int phase) {
        if(!historyReady || count<1 || count>256 || !primitives || !primitives[0].scene) return;
        const auto frame=Aimbot::ReadHistory();const auto& setting=frame->settings;
        if(!setting.enabled || setting.occluded!=(phase==0) || !Config::ValidChamsMaterial(setting.material) || !setting.material) return;
        auto material=materials[setting.material][setting.occluded?1:0];if(!material) return;
        auto scene=primitives[0].scene;
        Chams::History::SceneState pose{};std::uint32_t owner=0;
        if(!ReadScenePose(scene,&pose,&owner)) return;
        const auto record=std::find_if(frame->ghosts.begin(),frame->ghosts.end(),[&](const auto& ghost){return ghost.pawn==owner;});
        if(record==frame->ghosts.end()) return;
        auto packet=std::make_shared<Chams::History::Packet>();
        packet->primitives.assign(primitives,primitives+count);
        for(int i=0;i<count;++i) packet->meshes.push_back(std::make_unique<Chams::History::Packet::Mesh>());
        if(!PreparePacketNative(packet.get(),scene,primitives,count) || !packet->Pose(pose,record->record)) return;
        for(auto& primitive:packet->primitives) {
            primitive.material=primitive.material2=material;primitive.color=Chams::Detail::Rgba(setting.color);
        }
        std::lock_guard lock(sceneDrawLock);
        {
            std::lock_guard owners(packetsLock);
            // a missing upload boundary fails closed; never recycle a queued pose.
            if(pendingPackets.size()>=2048) {historyReady=false;Aimbot::historyBinding="uploads are not draining";return;}
            pendingPackets.push_back(packet);
        }
        hook.GetOriginal()(desc,context,packet->primitives.data(),count,material,view,stats);
        ++Aimbot::ghostDraws;
    }
    void __fastcall FlushBatch(void* batch)
    {
        FlightGuard guard;
        const bool sealing=_ReturnAddress()==sealReturn;
        const auto original=flushHook.GetOriginal();
        if(!original) return;
        original(batch); // captures the last pending native material batch too.
        if(sealing && currentQueue && !currentQueue->Empty()) {
            std::lock_guard lock(sceneDrawLock);
            if(currentQueue->Flush(hook.GetOriginal(),materials,Submitted,&maskCallbacks,DrawHistorical))
                maskedLists.fetch_add(1,std::memory_order_relaxed);
            completedLists.fetch_add(1,std::memory_order_relaxed);
        }
    }
    void __fastcall RenderLayer(void* system,void* drawList,void* layer,void* batches,
                                unsigned flags,void* vector)
    {
        EVO_POLY();
        FlightGuard guard;
        const auto original=layerHook.GetOriginal();
        if(!original) return;
        thread_local Chams::Detail::DrawQueue queues[4];
        thread_local unsigned depth=0;
        if(!active.load(std::memory_order_acquire) || !enabled.load(std::memory_order_relaxed) || depth>=4) {
            original(system,drawList,layer,batches,flags,vector);return;
        }
        auto& queue=queues[depth++];queue.Clear();
        const auto previous=currentQueue;
        currentQueue=&queue;
        struct Restore {
            Chams::Detail::DrawQueue& queue;
            Chams::Detail::DrawQueue* previous;
            unsigned& depth;
            ~Restore() {
                // do not replay after the engine has sealed/recycled its context.
                if(!queue.Empty()) {queueFaults.fetch_add(1,std::memory_order_relaxed);queue.Clear();}
                currentQueue=previous;--depth;
            }
        } restore{queue,previous,depth};
        original(system,drawList,layer,batches,flags,vector);
    }

    void __fastcall Draw(void* desc,void* context,Chams::Detail::Primitive* primitives,int count,
                         void* drawData,void* view,void* stats)
    {
        FlightGuard guard;
        std::lock_guard sceneLock(sceneDrawLock);
        const auto original=hook.GetOriginal();
        if(!original) return;
        if(!active.load(std::memory_order_acquire) || !materialsReady.load(std::memory_order_acquire) ||
            !enabled.load(std::memory_order_relaxed) || !primitives || count<1 || count>65536) {
            original(desc,context,primitives,count,drawData,view,stats); return;
        }
        const auto mode=ViewMode(context,view);
        const bool ghostDepth=Chams::Detail::IsDepthMode(mode) && MaskContext(context);
        if(!Chams::Detail::IsColourMode(mode) && !ghostDepth) {
            original(desc,context,primitives,count,drawData,view,stats);return;
        }
        thread_local Frame cached;
        thread_local unsigned cachedGeneration=~0u;
        const auto current=generation.load(std::memory_order_acquire);
        if(current!=cachedGeneration) {
            std::lock_guard lock(frameLock);
            cached=published;
            cachedGeneration=generation.load(std::memory_order_relaxed);
        }
        if(ghostDepth) {
            Chams::Detail::DrawDepthBatch(original,desc,context,primitives,count,drawData,view,stats,
                cached.plans,materials,[&](void* scene) {
                    const auto target=Target(scene,cached.owners);
                    if(target>=0 && Chams::Detail::GhostBase(cached.plans[target]) && materials[3][0])
                        suppressedGhostDepth.fetch_add(1,std::memory_order_relaxed);
                    return target;
                });
            return;
        }
        Chams::Detail::DrawBatch(original,desc,context,primitives,count,drawData,view,stats,
            cached.plans,materials,[&](void* scene){return Target(scene,cached.owners);},
            Submitted,currentQueue,&maskCallbacks,DrawHistorical);
    }

}

bool Chams::Initialize(ID3D11Device* device)
{
    maskReady=maskStates.Initialize(device);
    if(!maskReady) {maskStates.Reset();Log("ghost stencil mask unavailable; ordered colour passes retained");}
    auto field=[](const char* name){return SchemaFinder::Get(hash_32_fnv1a_const(name));};
    fields.team=field("C_BaseEntity->m_iTeamNum");fields.health=field("C_BaseEntity->m_iHealth");
    fields.controller=field("C_BasePlayerPawn->m_hController");fields.pawn=field("CCSPlayerController->m_hPlayerPawn");
    fields.identity=field("CEntityInstance->m_pEntity");fields.identityFlags=field("CEntityIdentity->m_flags");
    fields.arms=field("C_CSPlayerPawn->m_hHudModelArms");fields.scene=field("C_BaseEntity->m_pGameSceneNode");
    fields.child=field("CGameSceneNode->m_pChild");fields.sibling=field("CGameSceneNode->m_pNextSibling");
    fields.nodeOwner=field("CGameSceneNode->m_pOwner");
    setType=Sigs::GetAs<SetTypeFn>("SetTypeKV3");
    createMaterial=Sigs::GetAs<CreateFn>("MaterialSystemCreateFromKV3");
    const auto tier=GetModuleHandleW(L"tier0.dll");
    loadKv3=tier?reinterpret_cast<LoadFn>(GetProcAddress(tier,
        "?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z")):nullptr;
    const auto draw=Sigs::Get("AnimatableDrawArray");
    const auto layer=Sigs::Get("ChamsRenderLayer");
    const auto flush=Sigs::Get("ChamsFlushBatch");
    // verify the exact final flush call before installing the deferred boundary.
    // the following block seals the command list via context vtable slot 11.
    if(layer && flush && layer[0x97f]==0xe8) {
        std::int32_t displacement=0;std::memcpy(&displacement,layer+0x980,4);
        if(layer+0x984+displacement==flush) sealReturn=layer+0x984;
    }
    // resolve the attribute getter from the verified rel32 call at draw+0x34c;
    // no absolute address and no separate unchecked recipe.
    constexpr std::uint8_t attributeCall[]{0x45,0x33,0xc0,0xba,0x45,0x60,0x1c,0x8a,0xe8};
    if(draw && !std::memcmp(draw+0x344,attributeCall,sizeof(attributeCall))) {
        std::int32_t displacement=0; std::memcpy(&displacement,draw+0x34d,sizeof(displacement));
        auto target=draw+0x351+displacement;
        MEMORY_BASIC_INFORMATION region{};
        if(VirtualQuery(target,&region,sizeof(region)) && region.State==MEM_COMMIT &&
            (region.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))
            getAttribute=reinterpret_cast<GetAttributeFn>(target);
    }
    if(!fields.team || !fields.health || !fields.controller || !fields.pawn ||
        !fields.identity || !fields.identityFlags || !setType || !createMaterial || !loadKv3 || !draw || !getAttribute || !layer || !flush || !sealReturn) {
        Log("bindings unavailable; original rendering retained");return false;
    }
    if(!layerHook.Add(layer,reinterpret_cast<void*>(&RenderLayer)) ||
       !flushHook.Add(flush,reinterpret_cast<void*>(&FlushBatch)) ||
       !hook.Add(draw,reinterpret_cast<void*>(&Draw))) {
        layerHook.Remove();flushHook.Remove();hook.Remove();
        Log("draw-list hooks unavailable; original rendering retained");return false;
    }
    if(Sigs::IsFeatureAlive("history_chams")) if(auto upload=Sigs::Get("HistoryUploadBoundary"))
        historyReady=uploadHook.Add(upload,reinterpret_cast<void*>(&UploadHistory));
    Aimbot::historyBinding=historyReady?"ready":"upload/layout binding unavailable";
    active.store(true,std::memory_order_release);
    Log("draw-list hooks installed; materials will be created on the game thread when enabled");
    return true;
}

void Chams::Update()
{
    struct FlightGuard {
        FlightGuard(){inFlight.fetch_add(1,std::memory_order_acq_rel);}
        ~FlightGuard(){inFlight.fetch_sub(1,std::memory_order_acq_rel);}
    } guard;
    if(!active.load(std::memory_order_acquire)) return;
    const auto settings=VisualSnapshot::Read();
    const bool history=!Aimbot::ReadHistory()->ghosts.empty();
    bool any=history;for(const auto& c:settings.chams) any|=c.enabled;
    Frame next{};
    if(any) {
        for(int i=0;i<4;++i) next.plans[i]=Detail::MakePlan(settings.chams[i]);
        CollectOwners(next.owners,settings,history);next.owners.Sort();
    }
    {
        std::lock_guard lock(frameLock);
        published=next;
        generation.fetch_add(1,std::memory_order_release);
    }
    enabled.store(next.owners.count>0,std::memory_order_relaxed);
    // report only transitions on the game thread, never open files on render workers.
    static unsigned logged=0;
    const auto seen=seenTargets.load(std::memory_order_relaxed);
    for(int i=0;i<4;++i) if((seen&~logged)&(1u<<i)) {
        char message[80]{};std::snprintf(message,sizeof(message),"model target %d classified; custom passes active",i);Log(message);
    }
    logged|=seen;
    static unsigned loggedPasses=0;
    const auto passes=emittedPasses.load(std::memory_order_relaxed);
    constexpr const char* names[]{"visible base","visible glow","occluded base","occluded glow"};
    for(int i=0;i<4;++i) if((passes&~loggedPasses)&(1u<<i)) {
        char message[80]{};std::snprintf(message,sizeof(message),"ordered draw pass submitted: %s",names[i]);Log(message);
    }
    loggedPasses|=passes;
    static bool loggedList=false;
    if(!loggedList && completedLists.load(std::memory_order_relaxed)) {
        Log("whole colour draw list submitted: all occluded meshes before all visible meshes");loggedList=true;
    }
    static bool loggedMask=false;
    if(!loggedMask && maskedLists.load(std::memory_order_relaxed)) {
        Log("ghost coverage mask active: hidden colour excludes visible model pixels; mask cleared per list");loggedMask=true;
    }
    static unsigned loggedFaults=0;
    static bool loggedGhostDepth=false;
    if(!loggedGhostDepth && suppressedGhostDepth.load(std::memory_order_relaxed)) {
        Log("ghost native depth silhouette removed; colourless depth rebuilt after background rendering");loggedGhostDepth=true;
    }
    const auto faults=queueFaults.load(std::memory_order_relaxed);
    if(faults!=loggedFaults) { Log("draw-list boundary mismatch: queued descriptors discarded before recycle");loggedFaults=faults; }
    if(!any || materialAttempted) return;
    // never build materials from the client thread while the engine is in
    // menus/startup: MaterialSystem creation races the main thread's own
    // material work and corrupts shared state (deterministic main-thread AV
    // seconds after inject). Menu scenes publish no owners, so deferring to
    // the first frame with a live local pawn loses nothing.
    if(!I::IsInGame() || !I::GetLocalPawn()) return;
    materialAttempted=true;
    const char* sources[4][2]{
        {Materials::textured_vmat,Materials::textured_vmat_invis},
        {Materials::glow_vmat,Materials::glow_vmat_invis},
        {Materials::ghost_vmat,Materials::ghost_vmat_invis},
        {Materials::flat_vmat,Materials::flat_vmat_invis}};
    int created=0,attempted=0;
    const auto instance=GetTickCount64();
    for(int type=1;type<Config::chamsMaterialCount;++type) for(int occluded=0;occluded<2;++occluded) {
        if(!Config::ValidChamsMaterial(type)) continue;
        ++attempted;
        // per-session material prefix: never a static binary signature.
        // published to the world-draw filter before first creation.
        static char sessionTag[8]{};
        static bool tagPublished = false;
        if(!tagPublished)
        {
            const unsigned long long salt =
                instance ^ (static_cast<unsigned long long>(GetCurrentProcessId()) * 2654435761ull);
            std::snprintf(sessionTag, sizeof(sessionTag), "q%04llx_",
                salt & 0xFFFFull);
            WorldVisuals::Detail::SetOwnTag(sessionTag);
            tagPublished = true;
        }
        char name[96]{};
        std::snprintf(name,sizeof(name),"%s%llu_%d_%d.vmat",sessionTag,instance,type,occluded);
        const auto additional=type>4?Materials::Additional(type,occluded!=0):std::string{};
        const char* source=type<=4?sources[type-1][occluded]:additional.c_str();
        if(MakeMaterial(name,source,handles[type][occluded],materials[type][occluded])) ++created;
    }
    char diagnostic[80]{};std::snprintf(diagnostic,sizeof(diagnostic),"materials created: %d/%d",created,attempted);Log(diagnostic);
    materialsReady.store(created>0,std::memory_order_release);
}

void Chams::Shutdown()
{
    active.store(false,std::memory_order_release);
    if(!layerHook.Restore() && layerHook.IsHooked()) return;
    if(!hook.Restore() && hook.IsHooked()) return;
    if(!flushHook.Restore() && flushHook.IsHooked()) return;
    // disabling the entry hook prevents new calls. Drain existing detours before
    // releasing their trampoline, so unloading cannot strand a render worker.
    while(inFlight.load(std::memory_order_acquire)) Sleep(1);
    hook.Remove();
    historyReady=false;
    if(!uploadHook.Restore() && uploadHook.IsHooked()) return;
    Aimbot::historyBinding="not initialized";
    while(inFlight.load()) Sleep(1);
    uploadHook.Remove();
    // outstanding native jobs may still reference packets during shutdown.
    // transfer such owners to process-lifetime storage instead of freeing them.
    {std::lock_guard lock(packetsLock);
        if(!pendingPackets.empty()) new decltype(pendingPackets)(std::move(pendingPackets));}
    flushHook.Remove();layerHook.Remove();
    maskReady=false;maskStates.Reset();
}

