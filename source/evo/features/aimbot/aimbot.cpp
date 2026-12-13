#include "aimbot.h"
#include "../../utils/crypto/strcrypt.h"
#include "../../utils/log/log.h"
#include "hitboxes.h"
#include "activation.h"
#include "usercmd.h"
#include "shot_trace.h"
#include "../movement/movement.h"
#include "../../hooks/includeHooks.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/Interface/Interface.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/vtable/vtable.h"
#include "../../utils/schema/schema.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>

namespace {
    using namespace LagComp;
    using MoveFn=void(__fastcall*)(void*,int,bool);
    using ManagerFn=void*(__fastcall*)(void*);
    using ListFn=void*(__fastcall*)(void*,void*,Hitboxes::Pose*,unsigned);
    using BoneCountFn=int(__fastcall*)(void*,int);
    using BoneIndexFn=int(__fastcall*)(void*,void*);
    using TraceFn=bool(__fastcall*)(void*,void*,Vec*,Vec*,void*,void*);
    using FilterFn=void*(__fastcall*)(void*,void*,std::uint64_t,unsigned char,unsigned char);
    using SetAnglesFn=void(__fastcall*)(void*,int,const Vec*);
    CInlineHookObj<MoveFn> moveHook;
    ManagerFn manager=nullptr;ListFn hitboxList=nullptr;BoneCountFn boneCount=nullptr;
    BoneIndexFn boneIndex=nullptr;TraceFn traceShape=nullptr;FilterFn traceFilter=nullptr;
    SetAnglesFn setAngles=nullptr;
    Aimbot::ShotTrace::ClipFn clipHitboxes=nullptr;
    void** physics=nullptr;
    std::atomic_bool active=false,inputReady=false;
    std::atomic_uint inFlight=0;
    std::mutex tracksLock,historyLock;
    std::array<Track,65> tracks;
    std::array<std::uint32_t,65> pawns{};
    std::shared_ptr<const Aimbot::HistoryFrame> historyFrame=std::make_shared<Aimbot::HistoryFrame>();
    int lastFrameTick=-1;
    struct Fields {unsigned scene=0,pawn=0,controller=0,identity=0,team=0,health=0,sim=0,anim=0,
        origin=0,viewOffset=0,immunity=0,dormant=0,identityFlags=0,tickBase=0;} fields;
    template<class T> T Read(const void* p,unsigned offset) {return *reinterpret_cast<const T*>(static_cast<const std::byte*>(p)+offset);}
    struct Flight {Flight(){++inFlight;}~Flight(){--inFlight;}};
    bool Fail(const char* reason) {
        Aimbot::failureReason=reason;Aimbot::status=Aimbot::Status::Unavailable;
        std::printf("[ evo ] backtrack unavailable: %s\n",reason);std::fflush(stdout);
        EvoLog::File(CRYPT("evo_backtrack.log"),"backtrack unavailable: %s",reason);
        return false;
    }
    Aimbot::Snapshot Settings() {std::lock_guard lock(Aimbot::settingsLock);return Aimbot::settingsSnapshot;}
    void* Skeleton(void* pawn) {
        auto node=Read<void*>(pawn,fields.scene);
        return node?VTable::Call<void*,VTableIndex::kSkeletonGetSkeletonInstance>(node,nullptr):nullptr;
    }
    // guard small POD bridges with SEH; never unwind a C++ record through SEH.
    struct Native {
        std::uint32_t controller=0xffffffff,pawn=0xffffffff;
        void* entity=nullptr;void* skeleton=nullptr;
        int tick=-1,count=0,bones=0;
        float sim=0,anim=0;Vec origin{};bool eligible=false;
        Transform transforms[32],renderBones[256];Vec centres[32];unsigned groups[32]{};
    };
    Vec TransformPoint(const Transform& t,Vec v) {
        const Vec q{t.rotation[0],t.rotation[1],t.rotation[2]};
        auto cross=[](Vec a,Vec b){return Vec{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};};
        v=v*t.scale;const auto twice=cross(q,v)*2;
        return t.position+v+twice*t.rotation[3]+cross(q,twice);
    }
    bool CaptureNative(int index,void* local,Native* out,bool history=true) {
        __try {
            auto controller=I::GameEntity->Instance->Get<void>(index);
            if(!controller) return false;
            const auto pawnHandle=Read<CBaseHandle>(controller,fields.pawn);
            auto pawn=I::GameEntity->Instance->Get<void>(pawnHandle);
            if(!pawn || pawn==local || Read<int>(local,fields.health)<=0 || Read<int>(pawn,fields.health)<=0 || Read<bool>(pawn,fields.immunity)) return false;
            const auto pawnIdentity=Read<void*>(pawn,fields.identity);
            if(!pawnIdentity || Read<std::uint32_t>(pawnIdentity,0x10)!=Read<std::uint32_t>(controller,fields.pawn)) return false;
            const auto team=Read<std::uint8_t>(pawn,fields.team);
            if((team!=2 && team!=3) || team==Read<std::uint8_t>(local,fields.team)) return false;
            const auto back=Read<CBaseHandle>(pawn,fields.controller);
            if(!back.valid() || back.index()!=index) return false;
            auto node=Read<void*>(pawn,fields.scene);
            if(!node || Read<bool>(node,fields.dormant)) return false;
            out->skeleton=Skeleton(pawn);if(!out->skeleton) return false;
            const auto identity=Read<void*>(controller,fields.identity);
            if(!identity) return false;
            out->controller=Read<std::uint32_t>(identity,0x10);
            const auto raw=Read<std::uint32_t>(pawnIdentity,0x10);
            out->pawn=(raw&0x7fff)|(((raw>>15)-(Read<unsigned>(pawnIdentity,fields.identityFlags)&1u))<<15);
            out->eligible=true;
            out->entity=pawn;out->sim=Read<float>(pawn,fields.sim);out->anim=Read<float>(pawn,fields.anim);
            out->origin=Read<Vec>(node,fields.origin);
            if(history) {
                // verified four-entry ring: oldest index + count - 1 modulo four.
                const int head=Read<int>(pawn,0x30a0),count=Read<int>(pawn,0x30a4);
                if(head<0 || head>3 || count<1 || count>4) return false;
                const auto record=static_cast<const std::byte*>(pawn)+0x1fe0+((head+count-1)&3)*0x430;
                out->tick=Read<int>(record,0);
                if(out->tick!=Tick(out->anim)) return false;
                auto pose=reinterpret_cast<const Hitboxes::Pose*>(record+0x10);
                if(pose->count<1 || pose->count>32 || !pose->transforms) return false;
                out->count=pose->count;
                std::memcpy(out->transforms,pose->transforms,out->count*sizeof(Transform));
            } else out->tick=Tick(out->sim);
            // ask the model for its hitbox definitions and bone mapping instead
            // of the reference hardcoded nineteen bone indices and model offsets.
            alignas(16) std::byte list[64]{};
            alignas(16) Transform scratch[32]{};
            Hitboxes::Pose temporary{0,0,0,scratch,32,0x40000000};
            hitboxList(out->skeleton,list,&temporary,0);
            if(!history) {
                if(temporary.count<1 || temporary.count>32 || !temporary.transforms) return false;
                out->count=temporary.count;
                std::memcpy(out->transforms,temporary.transforms,out->count*sizeof(Transform));
            }
            if(Read<int>(list,0)!=out->count) return false;
            auto entries=Read<const std::byte*>(list,8);if(!entries) return false;
            auto modelBinding=Read<void**>(out->skeleton,0x1e0);
            auto boneModelBinding=Read<void**>(out->skeleton,0x180);
            const int bones=boneModelBinding && *boneModelBinding?boneCount(*boneModelBinding,0):0;
            const auto sourceBones=Read<const Transform*>(out->skeleton,0x1c0);
            if(bones>0 && bones<=256 && sourceBones) {
                out->bones=bones;std::memcpy(out->renderBones,sourceBones,bones*sizeof(Transform));
            }
            for(int i=0;i<out->count;++i) {
                const auto definition=Read<void*>(entries+i*16,0);if(!definition) return false;
                const auto min=Read<Vec>(definition,0x18),max=Read<Vec>(definition,0x24);
                out->groups[i]=GroupMask(Read<int>(definition,0x38));
                out->centres[i]=TransformPoint(out->transforms[i],(min+max)*0.5f);
                if(!out->transforms[i].Finite() || !out->centres[i].Finite()) return false;
                if(out->bones && modelBinding && *modelBinding && boneIndex) {
                    const int bone=boneIndex(*modelBinding,const_cast<std::byte*>(entries+i*16));
                    if(bone>=0 && bone<out->bones) out->renderBones[bone]=out->transforms[i];
                }
            }
            return out->origin.Finite() && out->controller!=0xffffffff;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    float Cvar(const char* name,float fallback) {
        __try {
            auto system=I::Get<void>("tier0.dll","VEngineCvar007");if(!system) return fallback;
            auto entries=Read<const std::byte*>(system,0x50);if(!entries) return fallback;
            unsigned index=0;
            for(unsigned visits=0;visits<65535 && index!=65535;++visits) {
                const auto entry=entries+index*16;
                auto var=Read<void*>(entry,0);
                if(var) {const auto label=Read<const char*>(var,0);if(label && !std::strcmp(label,name)) {
                    const float value=Read<float>(var,0x58);return std::isfinite(value)?value:fallback;
                }}
                index=Read<std::uint16_t>(entry,10);
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        return fallback;
    }
    bool Trace(Vec start,Vec end,void* local,void* target,unsigned selectedGroups=0,void* skip=nullptr) {
        __try {
            if(!physics || !*physics || !traceShape || !traceFilter) return false;
            alignas(16) std::byte ray[64]{},result[256]{};
            Aimbot::ShotTrace::Filter filter;
            // match the installed client's firing trace (8881b6..888206),
            // including hitboxes; the movement mask omits that collision bit.
            filter.Initialize(traceFilter,local,skip);
            // the native return value means "hit something"; a clear wall
            // probe returns false but still writes fraction=1 to the result.
            traceShape(*physics,ray,&start,&end,filter.bytes.data(),result);
            if(!target) {
                const float fraction=Read<float>(result,0xac);
                // a historical impact probe must not admit the last 0.1% of
                // an obstructed ray merely because the old visibility rule did.
                return std::isfinite(fraction) && fraction>=(skip?1.0f:0.999f) &&
                    (!skip || !Read<bool>(result,0xbb));
            }
            if(Read<void*>(result,8)!=target) return false;
            if(!selectedGroups) return true;
            // native GameTrace carries the model hitbox definition at +0x10.
            // its group at +0x38 is covered by AimHitboxGroupLayout.
            const auto hitbox=Read<void*>(result,0x10);
            return hitbox && (GroupMask(Read<int>(hitbox,0x38))&selectedGroups)!=0;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    Aimbot::Cmd::UserCmd* Command(void* local) {
        __try {
            const auto controllerHandle=Read<CBaseHandle>(local,fields.controller);
            auto controller=I::GameEntity->Instance->Get<void>(controllerHandle);
            auto storage=controller?manager(controller):nullptr;if(!storage) return nullptr;
            const int sequence=Read<int>(storage,0x5910);if(sequence<0) return nullptr;
            auto cmd=reinterpret_cast<Aimbot::Cmd::UserCmd*>(static_cast<std::byte*>(storage)+(sequence%150)*0x98);
            return cmd->sequence==sequence && cmd->proto.base && cmd->proto.base->angles?cmd:nullptr;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return nullptr;}
    }
    int FrameTick(void* local) {
        __try {
            const auto handle=Read<CBaseHandle>(local,fields.controller);
            if(!handle.valid()) return -1;
            auto controller=I::GameEntity->Instance->Get<void>(handle);
            if(!controller) return -1;
            const int tick=Read<int>(controller,fields.tickBase);
            return tick>=0?tick:-1;
        } __except(EXCEPTION_EXECUTE_HANDLER) {return -1;}
    }
    std::vector<Aimbot::AimPoint> aimPoints;
    int aimController=0;std::size_t aimHitbox=0;
    std::uint64_t aimUpdated=0;
    bool ReadEye(void* local,Vec* eye) {
        __try {
            auto node=Read<void*>(local,fields.scene);if(!node) return false;
            *eye=Read<Vec>(node,fields.origin)+Read<Vec>(local,fields.viewOffset);
            return eye->Finite();
        } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    }
    void CaptureAimPoints(void* local,const Aimbot::Snapshot& config) {
        aimPoints.clear();
        const auto& mode=config.settings.legit;Vec eye;
        if(!active || !local || !mode.aimPoints || !mode.hitboxes || !ReadEye(local,&eye)) return;
        const bool highlight=config.legitHeld && !config.menuOpen && GetTickCount64()-aimUpdated<250;
        // visualisation owns a fresh frame scan. Neither the activation key,
        // command/attack history nor the aim FOV controls which points are shown.
        for(int i=1;i<=64;++i) {
            Native native{};if(!CaptureNative(i,local,&native,false)) continue;
            for(int h=0;h<native.count;++h) {
                const auto centre=native.centres[h];
                if(!(native.groups[h]&mode.hitboxes) || !Trace(eye,centre,local,native.entity)) continue;
                aimPoints.push_back({centre,highlight && aimController==i && aimHitbox==std::size_t(h)});
            }
        }
    }
    void SubmitHistory(const Aimbot::Snapshot& config,int tick,int window) {
        auto next=std::make_shared<Aimbot::HistoryFrame>();next->settings=config.settings.history;next->captured=GetTickCount64();
        if(active && config.settings.legit.aimPoints) next->points=aimPoints;
        if(next->settings.enabled && window>0) for(int i=1;i<=64;++i) {
            const auto& t=tracks[i];if(t.records.empty()) continue;
            const auto selected=Oldest(t,t.records.front().tick,tick,window);
            if(selected && !selected->renderBones.empty()) next->ghosts.push_back({pawns[i],*selected});
        }
        std::lock_guard lock(historyLock);historyFrame=std::move(next);
    }
    void Process(Aimbot::Cmd::UserCmd& cmd,void* local,const Aimbot::Snapshot& config) {
        const float maxUnlag=Cvar("sv_maxunlag",0);
        const float maxSpeed=Cvar("sv_maxspeed",0);
        ++Aimbot::commands;
        const int tick=FrameTick(local);
        const auto attackEntry=cmd.Attack();
        const bool attack=attackEntry!=nullptr;
        std::lock_guard lock(tracksLock);
        const int window=Window(config.settings,{tick>=0,config.legitHeld,maxUnlag});
        Aimbot::effectiveWindow=window;
        aimController=0;
        // only Capture publishes ghosts. An inactive bind or a sparse command
        // tick must not replace the render frame with an empty history snapshot.
        if(attack) {Aimbot::lastShot="no historical intersection";Aimbot::lastShotTick=-1;Aimbot::lastShotAge=0;}
        if(config.menuOpen) {if(attack) Aimbot::lastShot="menu open";return;}
        const auto& mode=config.settings.legit;
        if(!mode.enabled || !config.legitHeld) {
            if(attack) Aimbot::lastShot="activation inactive";
            return;
        }
        if(attack && !window) Aimbot::lastShot="backtrack window unavailable";
        const auto baseAngles=cmd.proto.base->angles->value;
        if(!baseAngles.Finite()) return;
        auto node=Read<void*>(local,fields.scene);if(!node) return;
        Vec eye=Read<Vec>(node,fields.origin)+Read<Vec>(local,fields.viewOffset);
        // protobuf arenas retain allocated submessages after their presence
        // bits are cleared. A non-null pointer alone can contain a stale value.
        if(attackEntry) eye=attackEntry->ShotOrigin(eye);
        const auto shotAngles=attackEntry?attackEntry->ShotAngles(baseAngles):baseAngles;
        const auto forward=Forward(shotAngles);
        const auto shotEnd=eye+forward*8192.0f;
        Choice choice;
        float aimScore=mode.fov;Vec bestAngles{};bool haveAim=false;
        for(int i=1;i<=64;++i) {
            const auto& track=tracks[i];
            Native native{};if(!CaptureNative(i,local,&native,false)) continue;
            Record live;live.tick=Tick(native.sim);live.origin=native.origin;
            live.transforms.assign(native.transforms,native.transforms+native.count);
            live.centres.assign(native.centres,native.centres+native.count);
            live.groups.assign(native.groups,native.groups+native.count);
            const bool haveHistory=!track.records.empty() && native.controller==track.controller;
            if(attack && window>0) {
                auto considerHit=[&](const Record& pose,bool historical) {
                    // TraceShape's physics query still sees the live body's
                    // bounds/cache. Clip the selected pawn's hitboxes directly
                    // so every record really uses its own pose override.
                    // aim target selection does not limit what an unsteered
                    // backtrack shot can damage (e.g. head aim + a body shot).
                    ConsiderIntersection(choice,pose,i,eye,forward,historical,DamageGroups,[&] {
                        Hitboxes::Rewind rewind(reinterpret_cast<Hitboxes::Pose**>(static_cast<std::byte*>(native.skeleton)+0x440),pose);
                        return Aimbot::ShotTrace::Intersects(clipHitboxes,native.entity,eye,shotEnd,DamageGroups,
                            [](void* definition){return GroupMask(Read<int>(definition,0x38));},
                            [&](Vec start,Vec impact,void* skip){return Trace(start,impact,local,nullptr,0,skip);});
                    });
                };
                considerHit(live,false);
                if(haveHistory && Rewound(eye,baseAngles,live.origin,maxUnlag,maxSpeed))
                    // try the displayed oldest pose first; geometric rejection
                    // then avoids extra traces once a closer hit is established.
                    for(auto r=track.records.rbegin();r!=track.records.rend();++r)
                        if(Usable(*r,live.tick,tick,window)) considerHit(*r,true);
            }
            const Record* scans[]{&live};
            for(const auto pose:scans) if(pose) {
                Hitboxes::Rewind rewind(reinterpret_cast<Hitboxes::Pose**>(static_cast<std::byte*>(native.skeleton)+0x440),*pose);
                for(std::size_t h=0;h<pose->centres.size();++h) {
                    if(!Selected(*pose,h,mode.hitboxes)) continue;
                    const auto centre=pose->centres[h];
                    const auto delta=centre-eye;const float distance=std::sqrt(delta.LengthSquared());
                    if(distance<0.001f) continue;
                    const float angle=std::acos(std::clamp(forward.Dot(delta)/distance,-1.0f,1.0f))*180.0f/3.14159265358979323846f;
                    if(angle>=mode.fov || !Trace(eye,centre,local,native.entity)) continue;
                    if(angle>=aimScore) continue;
                    aimScore=angle;haveAim=true;aimController=i;aimHitbox=h;
                    bestAngles={-std::atan2(delta.z,std::hypot(delta.x,delta.y))*180/3.14159265358979323846f,
                        std::atan2(delta.y,delta.x)*180/3.14159265358979323846f,0};
                }
            }
        }
        // legit timing follows the shot's original direction. A current pose
        // closer to that ray defeats every historical candidate, even another enemy's.
        if(attack && choice.record) {
            if(cmd.SetBacktrack(choice.record->tick)) {
                ++Aimbot::rewindShots;Aimbot::lastShot="interpolation written";
                Aimbot::lastShotTick=choice.record->tick;Aimbot::lastShotAge=tick-choice.record->tick;
            } else Aimbot::lastShot="interpolation missing";
        } else if(attack && choice.controller) Aimbot::lastShot="current pose wins";
        if(haveAim) aimUpdated=GetTickCount64();
        if(!haveAim) return;
        const float smoothing=std::max(1.0f,mode.smoothing);
        Vec angles{baseAngles.x+(bestAngles.x-baseAngles.x)/smoothing,
            baseAngles.y+std::remainder(bestAngles.y-baseAngles.y,360.0f)/smoothing,0};
        angles.x=std::clamp(angles.x,-89.0f,89.0f);angles.y=std::remainder(angles.y,360.0f);
        // a legit firing command must keep the direction used for selecting its
        // history entry. Live aim assistance operates on the other commands.
        if(cmd.Attack()) return;
        // preserve world-space movement when the command's yaw changes.
        const float yaw=(angles.y-baseAngles.y)*3.14159265358979323846f/180;
        const float forwardMove=cmd.proto.base->forward,sideMove=cmd.proto.base->side;
        cmd.proto.base->forward=std::clamp(std::cos(yaw)*forwardMove+std::sin(yaw)*sideMove,-1.0f,1.0f);
        cmd.proto.base->side=std::clamp(-std::sin(yaw)*forwardMove+std::cos(yaw)*sideMove,-1.0f,1.0f);
        cmd.proto.base->fields|=(1ull<<5)|(1ull<<6);
        cmd.proto.base->angles->value=angles;cmd.proto.base->angles->fields|=7;
        cmd.proto.base->fields|=1ull<<2;
        if(setAngles) setAngles(I::Input,0,&angles);
        ++Aimbot::aimUpdates;
    }
    void SafeProcess(Aimbot::Cmd::UserCmd* cmd,void* local,const Aimbot::Snapshot* config) {
        __try {
            Movement::Process(*cmd,local,config->movement,config->inputAvailable,
                config->settings.legit.enabled && config->legitHeld);
            if(active) Process(*cmd,local,*config);
        }
        __except(EXCEPTION_EXECUTE_HANDLER) {Fail("command processing raised an access violation");active=false;Aimbot::effectiveWindow=0;}
    }
    void __fastcall CreateMove(void* input,int slot,bool enabled) {
        Flight flight;auto original=moveHook.GetOriginal();if(!original) return;
        original(input,slot,enabled);
        if(!inputReady || slot!=0 || !enabled || !I::IsInGame()) return;
        auto local=I::GetLocalPawn();if(!local) return;
        auto cmd=Command(local);if(!cmd) return;
        const auto config=Settings();SafeProcess(cmd,local,&config);
    }
}

void Aimbot::Publish(bool menuOpen) {
    if(!menuOpen) capturingKey=false;
    Snapshot next;next.settings=Config::aimbot;next.movement=Config::movement;next.menuOpen=menuOpen;
    // present may run on a different thread from the game's window. Compare PID.
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    next.inputAvailable=!menuOpen && !capturingKey && pid==GetCurrentProcessId();
    // process pauses command changes in the menu. History is published by the
    // frame capture regardless of activation; hold/toggle stay disarmed here.
    const bool available=(!menuOpen || next.settings.legit.activationMode==0) && !capturingKey && pid==GetCurrentProcessId();
    const bool down=next.settings.legit.key>0 && next.settings.legit.key<256 &&
        (GetAsyncKeyState(next.settings.legit.key)&0x8000)!=0;
    static Activation activation;
    next.legitHeld=activation.Update(next.settings.legit,down,available);
    bindActive=next.legitHeld;
    std::lock_guard lock(settingsLock);settingsSnapshot=next;
}
bool Aimbot::Initialize() {
    auto field=[](const char* name){return SchemaFinder::Get(hash_32_fnv1a_const(name));};
    fields.scene=field("C_BaseEntity->m_pGameSceneNode");fields.pawn=field("CCSPlayerController->m_hPlayerPawn");
    fields.controller=field("C_BasePlayerPawn->m_hController");fields.identity=field("CEntityInstance->m_pEntity");
    fields.team=field("C_BaseEntity->m_iTeamNum");fields.health=field("C_BaseEntity->m_iHealth");
    fields.sim=field("C_BaseEntity->m_flSimulationTime");fields.anim=field("C_BaseEntity->m_flAnimTime");
    fields.origin=field("CGameSceneNode->m_vecAbsOrigin");fields.dormant=field("CGameSceneNode->m_bDormant");
    fields.viewOffset=field("C_BaseModelEntity->m_vecViewOffset");
    fields.immunity=field("C_CSPlayerPawn->m_bGunGameImmunity");
    fields.identityFlags=field("CEntityIdentity->m_flags");
    fields.tickBase=field("CBasePlayerController->m_nTickBase");
    // keep the shared command bridge alive when only aim bindings fail.
    manager=Sigs::GetAs<ManagerFn>("AimCommandManager");
    const auto target=Sigs::Get("AimCreateMove");
    if(!manager || !Sigs::Get("AimCommandLayout") || !fields.controller || !target || target!=VTable::Get<5>(I::Input)) {
        Movement::ready=false;Movement::reason="command input bindings unavailable";
        return Fail("command input bindings unavailable");
    }
    if(!moveHook.Add(target,reinterpret_cast<void*>(&CreateMove))) {
        Movement::ready=false;Movement::reason="command input hook unavailable";
        return Fail("CreateMove hook installation failed");
    }
    inputReady=true;
    if(!Sigs::IsFeatureAlive("backtrack")) {
        std::size_t count=0;const auto entries=Sigs::Entries(count);
        for(std::size_t i=0;i<count;++i) if(entries[i].feature && !std::strcmp(entries[i].feature,"backtrack") && !entries[i].healthy)
            return Fail(entries[i].name);
        return Fail("signature resolution failed");
    }
    const struct {unsigned offset;const char* name;} required[]{
        {fields.scene,"C_BaseEntity->m_pGameSceneNode"},{fields.pawn,"CCSPlayerController->m_hPlayerPawn"},
        {fields.controller,"C_BasePlayerPawn->m_hController"},{fields.identity,"CEntityInstance->m_pEntity"},
        {fields.team,"C_BaseEntity->m_iTeamNum"},{fields.health,"C_BaseEntity->m_iHealth"},
        {fields.sim,"C_BaseEntity->m_flSimulationTime"},{fields.anim,"C_BaseEntity->m_flAnimTime"},
        {fields.origin,"CGameSceneNode->m_vecAbsOrigin"},{fields.dormant,"CGameSceneNode->m_bDormant"},
        {fields.viewOffset,"C_BaseModelEntity->m_vecViewOffset"},
        {fields.immunity,"C_CSPlayerPawn->m_bGunGameImmunity"},{fields.identityFlags,"CEntityIdentity->m_flags"},
        {fields.tickBase,"CBasePlayerController->m_nTickBase"}};
    for(const auto& requiredField:required) if(!requiredField.offset) return Fail(requiredField.name);
    manager=Sigs::GetAs<ManagerFn>("AimCommandManager");hitboxList=Sigs::GetAs<ListFn>("AimHitboxList");
    boneCount=Sigs::GetAs<BoneCountFn>("AimBoneCount");traceShape=Sigs::GetAs<TraceFn>("AimTraceShape");
    traceFilter=Sigs::GetAs<FilterFn>("AimTraceFilter");
    clipHitboxes=Sigs::GetAs<Aimbot::ShotTrace::ClipFn>("AimClipHitboxes");
    physics=reinterpret_cast<void**>(M::GetAbsoluteAddress(Sigs::Get("AimPhysicsWorld"),3));
    
    boneIndex=Sigs::GetAs<BoneIndexFn>("AimBoneIndex");
    setAngles=Sigs::GetAs<SetAnglesFn>("AimSetViewAngles");
    failureReason="";active=true;status=Status::Ready;
    std::printf("[ evo ] backtrack: tick-keyed network history and CreateMove ready\n");
    return true;
}
void Aimbot::Capture() {
    Flight flight;const auto config=Settings();
    std::lock_guard lock(tracksLock);
    auto local=I::IsInGame()?I::GetLocalPawn():nullptr;
    const bool requested=config.settings.legit.enabled;
    // read the live controller clock every render frame, not the last command
    // or attack entry. Reading tick base never changes it.
    const int tick=active && local?FrameTick(local):-1;
    if(!local || (tick>=0 && lastFrameTick>=0 && tick<lastFrameTick)) {
        for(auto& track:tracks) track.Clear();
        aimPoints.clear();
    }
    lastFrameTick=tick;historyTick=tick;
    int total=0;
    for(int i=1;i<=64;++i) {
        Native native{};
        if(!active || !local || !requested || !CaptureNative(i,local,&native)) {
            if(native.eligible && native.controller==tracks[i].controller) {
                // a late ring must skip the update, preserving earlier valid records.
                pawns[i]=native.pawn;total+=int(tracks[i].records.size());
            } else {tracks[i].Clear();pawns[i]=0xffffffff;}
            continue;
        }
        Record record;record.origin=native.origin;
        record.transforms.assign(native.transforms,native.transforms+native.count);
        record.centres.assign(native.centres,native.centres+native.count);
        record.groups.assign(native.groups,native.groups+native.count);
        record.renderBones.assign(native.renderBones,native.renderBones+native.bones);
        if(tracks[i].Capture(native.controller,native.sim,native.anim,native.tick*Interval,std::move(record))) {
            ++captures;newestTick=tracks[i].records.front().tick;
        }
        pawns[i]=native.pawn;total+=int(tracks[i].records.size());
    }
    recordCount=total;
    CaptureAimPoints(local,config);
    if(!total) newestTick=-1;
    const WindowState state{active && tick>=0,config.legitHeld,Cvar("sv_maxunlag",0)};
    effectiveWindow=Window(config.settings,state);
    const int preview=HistoryWindow(config.settings,state);
    historyWindow=preview;SubmitHistory(config,tick,preview);
}
std::shared_ptr<const Aimbot::HistoryFrame> Aimbot::ReadHistory() {std::lock_guard lock(historyLock);return historyFrame;}
void Aimbot::Shutdown() {
    active=false;inputReady=false;status=Status::Unavailable;effectiveWindow=0;
    if(!moveHook.Restore() && moveHook.IsHooked()) return;
    while(inFlight.load()) Sleep(1);
    moveHook.Remove();
    std::lock_guard lock(tracksLock);for(auto& track:tracks) track.Clear();
    recordCount=0;newestTick=-1;historyWindow=0;historyTick=-1;lastFrameTick=-1;
    aimPoints.clear();aimController=0;SubmitHistory({},0,0);
}

