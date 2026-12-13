#include "movement.h"
#include "../../utils/crypto/strcrypt.h"
#include "command_writer.h"
#include "bunnyhop.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/Interface/Interface.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/schema/schema.h"
#include <Windows.h>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <mutex>
namespace {
    using namespace Movement;
    using CreateFn=Subtick*(__fastcall*)(std::uint64_t);
    using AppendFn=Subtick*(__fastcall*)(Repeated<Subtick>*,Subtick*);
    CreateFn createStep=nullptr;AppendFn appendStep=nullptr;
    float jumpSpeedScale=0;
    int hopLogBudget=384,hopLogSequence=-1;
    void LogHop(const UserCmd& cmd,bool grounded,bool held,bool nativeAutoHop,bool written,int nativeCount,
        LagComp::Vec velocity,LagComp::Vec network,float stamina,float cap,int tick,float penalty,bhop::Action action,
        double nativePress,int jumpTick) {
        if(hopLogBudget<=0 || hopLogSequence==cmd.sequence) return;
        const bool space=(GetAsyncKeyState(VK_SPACE)&0x8000)!=0;
        if(!held && !space) return;
        if(!grounded && written && (cmd.sequence&7)) return;
        char directory[MAX_PATH]{},path[MAX_PATH]{};
        if(!GetTempPathA(MAX_PATH,directory)) return;
        std::snprintf(path,sizeof(path),"%s%s",directory,CRYPT("evo_movement.log"));
        FILE* file=nullptr;
        if(!fopen_s(&file,path,"a") && file) {
            int presses=0,releases=0;
            for(int i=0;i<cmd.proto.base->moves.count;++i) {
                const auto step=cmd.proto.base->moves.Get(i);
                if(step && (step->button&Jump)) {presses+=step->pressed;releases+=!step->pressed;}
            }
            std::fprintf(file,"hop v=6 seq=%d tick=%d action=%d penalty=%.6f ground=%d native_held=%d space=%d server_auto=%d written=%d press=%d native_steps=%d final_steps=%d timed_presses=%d timed_releases=%d vz=%.1f speed=%.1f network_speed=%.1f network_vz=%.1f stamina=%.2f cap=%.1f actual_press=%.6f jump_tick=%d\n",
                cmd.sequence,tick,int(action),penalty,grounded,held,space,nativeAutoHop,written,JumpPressed(cmd,nativeAutoHop),
                nativeCount,cmd.proto.base->moves.count,presses,releases,velocity.z,std::hypot(velocity.x,velocity.y),
                std::hypot(network.x,network.y),network.z,stamina,cap,nativePress,jumpTick);
            std::fclose(file);--hopLogBudget;hopLogSequence=cmd.sequence;
        }
    }
    struct Fields {unsigned health=0,flags=0,velocity=0,type=0,water=0,services=0,
        friction=0,speed=0,forward=0,left=0,controller=0,tickBase=0,networkVelocity=0,stamina=0,modernJump=0,actualPressTick=0,actualPressFrac=0,jumpTick=0;} fields;
    std::mutex lock;
    strafe::Controller controller;TailWriter writer;bhop::Controller hops;bhop::PacketWriter hop;
    void* pawn=nullptr;
    template<class T> T Read(const void* object,unsigned offset) {
        return *reinterpret_cast<const T*>(static_cast<const std::byte*>(object)+offset);
    }
    const void* CvarValue(const char* name) {
        auto system=I::Get<void>("tier0.dll","VEngineCvar007");if(!system) return 0;
        auto entries=Read<const std::byte*>(system,0x50);if(!entries) return 0;
        unsigned index=0;
        for(unsigned visited=0;visited<65535 && index!=65535;++visited) {
            auto entry=entries+index*16;auto value=Read<void*>(entry,0);
            if(value) {auto label=Read<const char*>(value,0);
                if(label && !std::strcmp(label,name)) return static_cast<const std::byte*>(value)+0x58;}
            index=Read<std::uint16_t>(entry,10);
        }
        return 0;
    }
    float CvarFloat(const char* name) {auto value=CvarValue(name);return value?Read<float>(value,0):0;}
    int PlayerTick(void* local) {
        const auto handle=Read<CBaseHandle>(local,fields.controller);
        if(!handle.valid() || !I::GameEntity || !I::GameEntity->Instance) return -1;
        const auto player=I::GameEntity->Instance->Get<void>(handle);
        return player?Read<int>(player,fields.tickBase):-1;
    }
    void Run(UserCmd& cmd,void* local,const Config::movement_t& config,bool available,bool aimOwnsBasis) {
        if(!cmd.proto.base || !cmd.proto.base->angles || !ValidMoves(cmd.proto.base->moves)) return;
        std::lock_guard guard(lock);
        // retire our strafe tail first, then owned jump summary. This keeps
        // both writers idempotent when prediction processes a command again.
        writer.Remove(cmd);
        hop.Remove(cmd);
        if(pawn!=local) {writer.Remove(cmd);hop.Remove(cmd);controller.reset();hops.Reset();pawn=local;}
        if(!ready || !available || (!config.autoBhop && !config.autoStrafe) || cmd.sequence<0) {
            writer.Remove(cmd);hop.Remove(cmd);controller.reset();hops.Reset();return;
        }
        const auto type=Read<std::uint8_t>(local,fields.type);
        const float water=Read<float>(local,fields.water);
        if(Read<int>(local,fields.health)<=0 || !Walking(type,water)) {
            writer.Remove(cmd);hop.Remove(cmd);controller.reset();hops.Reset();return;
        }
        const bool grounded=(Read<unsigned>(local,fields.flags)&1)!=0;
        auto serverHop=CvarValue("sv_autobunnyhopping");
        const bool nativeAutoHop=serverHop && CvarBool(serverHop);
        auto service=Read<void*>(local,fields.services);
        if(config.autoBhop && serverHop && !nativeAutoHop && service && fields.modernJump &&
           fields.actualPressTick && fields.actualPressFrac && fields.jumpTick) {
            const bool held=(cmd.buttons&Jump)!=0;
            const int nativeCount=cmd.proto.base->moves.count;
            const auto penaltyValue=CvarValue("sv_jump_spam_penalty_time");
            const auto legacyValue=CvarValue("sv_legacy_jump");
            const bool legacy=legacyValue && CvarBool(legacyValue);
            const float penalty=legacy?0:(penaltyValue?Read<float>(penaltyValue,0):-1);
            const int tick=PlayerTick(local);
            const auto modern=static_cast<const std::byte*>(service)+fields.modernJump;
            const int actualTick=Read<int>(modern,fields.actualPressTick);
            const float actualFrac=Read<float>(modern,fields.actualPressFrac);
            const bool validStamp=actualTick>=-1 && (actualTick<0 ||
                (std::isfinite(actualFrac) && actualFrac>=0 && actualFrac<1));
            const double nativePress=legacy?-std::numeric_limits<double>::infinity():
                (legacyValue && validStamp?(actualTick<0?-std::numeric_limits<double>::infinity():
                (actualTick+double(actualFrac))*LagComp::Interval):std::numeric_limits<double>::quiet_NaN());
            bool written=false;
            const auto action=hops.Run({cmd.sequence,tick,held,grounded,penalty,nativePress},[&](bhop::Action candidate) {
                return written=hop.Write(cmd,candidate);
            });
            const auto velocity=Read<LagComp::Vec>(local,fields.velocity);
            const auto network=fields.networkVelocity?Read<LagComp::Vec>(local,fields.networkVelocity):velocity;
            auto bunny=CvarValue("sv_enablebunnyhopping");
            LogHop(cmd,grounded,held,nativeAutoHop,written,nativeCount,
                velocity,network,service && fields.stamina?Read<float>(service,fields.stamina):-1,
                service && bunny && !CvarBool(bunny)?Read<float>(service,fields.speed)*jumpSpeedScale:0,
                tick,penalty,action,nativePress,Read<int>(service,fields.jumpTick));
        }
        else {hop.Remove(cmd);hops.Reset();}
        if(!config.autoStrafe) {writer.Remove(cmd);controller.reset();return;}
        if(!service) {writer.Remove(cmd);controller.reset();return;}
        const int prefix=writer.Prefix(cmd);
        std::array<strafe::NativeStep,32> native{};
        int analogCount=0;
        for(int i=0;i<prefix;++i) {
            const auto step=cmd.proto.base->moves.Get(i);
            if(!step) {writer.Remove(cmd);return;}
            // button-only times must not consume the opening air-acceleration
            // interval. They do not turn or change the movement wish direction.
            if(!AnalogStep(*step)) continue;
            native[analogCount++]={step->fields&4?step->when:0,step->fields&64?step->yaw:0,
                step->fields&8?step->forward:0,step->fields&16?step->left:0};
        }
        // absolute velocity can still describe the previous airborne state on
        // the landing command. Plan from current movement velocity rather than
        // feeding that stale speed through takeoff clamp.
        auto velocity=Read<LagComp::Vec>(local,fields.networkVelocity);
        const bool takeoff=grounded && JumpPressed(cmd,nativeAutoHop);
        const float maxSpeed=Read<float>(service,fields.speed);
        if(takeoff) {
            const auto serverBunny=CvarValue("sv_enablebunnyhopping");
            if(!serverBunny) {writer.Remove(cmd);return;}
            velocity=TakeoffVelocity(velocity,maxSpeed,CvarBool(serverBunny),jumpSpeedScale);
        }
        strafe::Frame frame;
        frame.command=unsigned(cmd.sequence);frame.readable=velocity.Finite();frame.enabled=true;
        // a grounded command with a fresh jump press starts air movement after
        // the native jump handler. Do not drop a full strafe interval per hop.
        frame.airborne=!grounded || takeoff;frame.movement_allowed=true;frame.contact_this_tick=grounded && !takeoff;
        frame.using_item=(cmd.buttons&((1ull<<0)|(1ull<<5)|(1ull<<11)))!=0 || cmd.Attack()!=nullptr;
        frame.basis_owned_elsewhere=aimOwnsBasis;
        frame.directional=config.strafeMode==1;
        frame.velocity={velocity.x,velocity.y};frame.command_yaw=cmd.proto.base->angles->value.y;
        frame.opening_forward=Read<float>(service,fields.forward);frame.opening_left=Read<float>(service,fields.left);
        frame.forward=cmd.proto.base->forward;frame.left=cmd.proto.base->side;
        frame.air_accelerate=CvarFloat("sv_airaccelerate");frame.air_cap=CvarFloat("sv_air_max_wishspeed");
        frame.speed_bound=maxSpeed;frame.friction=Read<float>(service,fields.friction);
        frame.interval=LagComp::Interval;
        frame.reserved_steps=prefix-analogCount;
        const auto result=controller.run(frame,{native.data(),std::size_t(analogCount)},[&](const strafe::Plan& plan) {
            return writer.Write(cmd,prefix,plan,createStep,appendStep);
        });
        if(result!=strafe::Result::written) writer.Remove(cmd);
        if(result==strafe::Result::restore_required) controller.reset();
    }
}
bool Movement::Initialize() {
    ready=false;
    hopLogBudget=384;hopLogSequence=-1;
    if(!Sigs::IsFeatureAlive("movement")) {reason="movement bindings unavailable";return false;}
    auto field=[](const char* name){return SchemaFinder::Get(hash_32_fnv1a_const(name));};
    fields.health=field("C_BaseEntity->m_iHealth");fields.flags=field("C_BaseEntity->m_fFlags");
    fields.velocity=field("C_BaseEntity->m_vecAbsVelocity");fields.type=field("C_BaseEntity->m_nActualMoveType");
    fields.water=field("C_BaseEntity->m_flWaterLevel");fields.services=field("C_BasePlayerPawn->m_pMovementServices");
    fields.friction=field("CPlayer_MovementServices_Humanoid->m_flSurfaceFriction");
    fields.speed=field("CPlayer_MovementServices->m_flMaxspeed");
    fields.forward=field("CPlayer_MovementServices->m_flCmdForwardMove");
    fields.left=field("CPlayer_MovementServices->m_flCmdLeftMove");
    fields.controller=field("C_BasePlayerPawn->m_hController");
    fields.tickBase=field("CBasePlayerController->m_nTickBase");
    fields.networkVelocity=field("C_BaseEntity->m_vecVelocity");
    fields.stamina=field("CCSPlayer_MovementServices->m_flStamina");
    fields.modernJump=field("CCSPlayer_MovementServices->m_ModernJump");
    fields.actualPressTick=field("CCSPlayerModernJump->m_nLastActualJumpPressTick");
    fields.actualPressFrac=field("CCSPlayerModernJump->m_flLastActualJumpPressFrac");
    fields.jumpTick=field("CCSPlayer_MovementServices->m_nLastJumpTick");
    if(!fields.health || !fields.flags || !fields.velocity || !fields.type || !fields.water ||
       !fields.services || !fields.friction || !fields.speed || !fields.forward || !fields.left ||
       !fields.controller || !fields.tickBase || !fields.networkVelocity || !fields.modernJump ||
       !fields.actualPressTick || !fields.actualPressFrac || !fields.jumpTick ||
       fields.modernJump>=0x10000 || fields.actualPressTick>=0x100 || fields.actualPressFrac>=0x100 || fields.jumpTick>=0x10000) {
        reason="movement schema unavailable";return false;
    }
    const auto createAddress=M::GetAbsoluteAddress(Sigs::Get("MoveCreateStep"),4);
    if(!M::IsInCodeSection("client.dll",createAddress) || !M::IsExecutableAddress(createAddress)) {
        reason="movement allocator target unavailable";return false;
    }
    createStep=reinterpret_cast<CreateFn>(createAddress);appendStep=Sigs::GetAs<AppendFn>("MoveAppendStep");
    if(!createStep || !appendStep) {reason="movement input allocation unavailable";return false;}
    const auto scaleAddress=M::GetAbsoluteAddress(Sigs::Get("MoveJumpSpeedScale"),12);
    MEMORY_BASIC_INFORMATION region{};
    if(!scaleAddress || !VirtualQuery(scaleAddress,&region,sizeof(region)) || region.State!=MEM_COMMIT ||
       (region.Protect&(PAGE_NOACCESS|PAGE_GUARD)) || region.AllocationBase!=GetModuleHandleA("client.dll")) {
        reason="native jump speed scale unavailable";return false;
    }
    jumpSpeedScale=Read<float>(scaleAddress,0);
    if(!std::isfinite(jumpSpeedScale) || jumpSpeedScale<=0 || jumpSpeedScale>4) {
        reason="native jump speed scale invalid";return false;
    }
    reason="";ready=true;return true;
}
void Movement::Process(UserCmd& cmd,void* local,const Config::movement_t& settings,bool available,bool aimOwnsBasis) {
    __try {Run(cmd,local,settings,available,aimOwnsBasis);}
    __except(EXCEPTION_EXECUTE_HANDLER) {ready=false;reason="movement input fault; disabled";}
}
void Movement::Shutdown() {
    ready=false;std::lock_guard guard(lock);controller.reset();writer.Reset();hop.Reset();hops.Reset();pawn=nullptr;
}
