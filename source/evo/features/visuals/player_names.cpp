#include "player_names.h"
#include "player_names_draw.h"
#include "visual_snapshot.h"
#include "kill_effects.h"
#include "../aimbot/aimbot.h"
#include "../../hooks/includeHooks.h"
#include "../../menu/fonts/LoadFonts.h"
#include "../../evo.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/schema/schema.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../utils/crypto/strcrypt.h"
#include "../../utils/poly/poly.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"
#include <Windows.h>
#include <atomic>
#include <mutex>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace
{
    using PlayerNames::Detail::Label;
    using PlayerNames::Detail::Matrix;
    constexpr int maxPlayers=64;
    struct Fields {
        std::uint32_t pawn=0,controller=0,name=0,health=0,team=0,scene=0,origin=0,
            collision=0,maxs=0,mins=0,transform=0,dormant=0,sanitizedName=0;
    } fields;
    using MatrixFn=void(__fastcall*)(void*,void*,void*,void*,Matrix*,void*);
    CInlineHookObj<MatrixFn> matrixHook;
    std::atomic_bool ready=false,gameplayInput=true,enabled=false,aimPreview=false;
    std::atomic_uint inFlight=0;
    std::atomic_int viewportWidth=0,viewportHeight=0;
    struct Frame {
        Matrix matrix{};
        Label labels[maxPlayers]{};
        int count=0;
        ImVec2 viewport{};
        Config::visuals_t settings{};
        ULONGLONG captured=0;
    };
    Frame* frame=nullptr;
    std::mutex frameLock;
    struct PanoramaPanel2D { void* vtable; void* uiPanel; };
    using RunScriptFn=void(__fastcall*)(void*,void*,const char*,const char*,std::uint64_t);
    void** uiEnginePointer=nullptr;
    PanoramaPanel2D** hudPanelPointer=nullptr;
    RunScriptFn runScript=nullptr;
    void* retiredHud=nullptr;

    template<class T> T Read(const void* object,std::uint32_t offset)
    {
        return *reinterpret_cast<const T*>(static_cast<const std::uint8_t*>(object)+offset);
    }

    bool ReadPlayer(int index,C_CSPlayerPawn* local,bool enemiesOnly,Label& result)
    {
        __try
        {
            const auto controller=I::GameEntity->Instance->Get<void>(index);
            if (!controller) return false;
            const auto handle=Read<CBaseHandle>(controller,fields.pawn);
            if (!handle.valid()) return false;
            const auto pawn=I::GameEntity->Instance->Get<C_CSPlayerPawn>(handle);
            if (!pawn || pawn==local || Read<int>(pawn,fields.health)<=0) return false;
            const auto owner=Read<CBaseHandle>(pawn,fields.controller);
            if (!owner.valid() || owner.index()!=index) return false;
            const auto team=Read<std::uint8_t>(pawn,fields.team);
            if (team!=2 && team!=3) return false;
            if (enemiesOnly && local && team==Read<std::uint8_t>(local,fields.team)) return false;
            const auto scene=Read<void*>(pawn,fields.scene);
            const auto collision=Read<void*>(pawn,fields.collision);
            if (!scene || !collision || (fields.dormant && Read<bool>(scene,fields.dormant))) return false;
            const auto maxs=Read<Vector_t>(collision,fields.maxs);
            const auto mins=Read<Vector_t>(collision,fields.mins);
            if (!std::isfinite(maxs.z) || maxs.z<=0 || maxs.z>128) return false;
            result.feet=Read<Vector_t>(scene,fields.origin);
            result.hasFeet=std::isfinite(result.feet.x) && std::isfinite(result.feet.y) && std::isfinite(result.feet.z);
            result.aboveHead=result.feet;
            result.aboveHead.z+=maxs.z;
            struct Transform { Vector_t position; float pad; float quaternion[4]; };
            const auto transform=Read<Transform>(scene,fields.transform);
            const auto* q=transform.quaternion;
            const float norm=q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3];
            if(!std::isfinite(norm) || norm<0.9f || norm>1.1f) return false;
            for(int i=0;i<8;++i) {
                const Vector_t corner(i&1?maxs.x:mins.x,i&2?maxs.y:mins.y,i&4?maxs.z:mins.z);
                result.corners[i]=PlayerNames::Detail::Transform(corner,transform.position,q);
            }
            result.health=std::clamp(Read<int>(pawn,fields.health),0,100);
            result.slot=index;
            result.pawnKey=Read<std::uint32_t>(controller,fields.pawn);
            auto name=static_cast<const char*>(controller)+fields.name;
            if(fields.sanitizedName) {
                const auto sanitized=Read<const char*>(controller,fields.sanitizedName);
                if(sanitized && *sanitized) name=sanitized;
            }
            for (int i=0;i<127;++i)
            {
                const char c=name[i];
                result.name[i]=static_cast<unsigned char>(c)<0x20 && c ? ' ' : c;
                if (!c) break;
            }
            result.name[127]='\0';
            return result.name[0]!='\0';
        }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    int Collect(Label* labels,bool enemiesOnly)
    {
        int count=0;
        __try
        {
            if (!I::GameEntity || !I::GameEntity->Instance || !I::IsInGame()) return 0;
            auto local=I::GetLocalPawn();
            for (int i=1;i<=maxPlayers;++i)
            {
                Label label{};
                if (ReadPlayer(i,local,enemiesOnly,label)) labels[count++]=label;
            }
        }
        __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
        return count;
    }


    bool CopyMainMatrix(void* setup,const Matrix* matrix,Matrix& result,ImVec2& viewport)
    {
        __try {
            if(!setup || !matrix) return false;
            // these view-setup fields are verified in the installed GetMatrixForView.
            // reject orthographic/preview targets so they cannot replace the camera.
            const int width=Read<int>(setup,0x430),height=Read<int>(setup,0x438);
            if(width!=viewportWidth.load(std::memory_order_relaxed) ||
                height!=viewportHeight.load(std::memory_order_relaxed) ||
                width<=0 || height<=0 || Read<bool>(setup,0x450)) return false;
            result=*matrix; viewport=ImVec2(float(width),float(height));
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void __fastcall CaptureView(void* self,void* setup,void* worldToView,void* viewToProjection,
        Matrix* worldToProjection,void* worldToPixels)
    {
        EVO_POLY();
        inFlight.fetch_add(1,std::memory_order_acq_rel);
        const auto original=matrixHook.GetOriginal();
        if(original) original(self,setup,worldToView,viewToProjection,worldToProjection,worldToPixels);
        if(ready.load(std::memory_order_acquire) && enabled.load(std::memory_order_relaxed) &&
            (gameplayInput.load(std::memory_order_relaxed) || aimPreview.load(std::memory_order_relaxed))) {
            Frame next{};
            if(CopyMainMatrix(setup,worldToProjection,next.matrix,next.viewport)) {
                next.settings=VisualSnapshot::Read();
                if(gameplayInput.load(std::memory_order_relaxed) && (next.settings.box || next.settings.name || next.settings.health))
                    next.count=Collect(next.labels,next.settings.enemiesOnly);
                next.captured=GetTickCount64();
                // copy the camera and current render poses together. Never interpolate
                // screen coordinates or reuse a matrix from a previous HUD layout.
                std::lock_guard guard(frameLock);
                if(frame) *frame=next;
            }
        }
        inFlight.fetch_sub(1,std::memory_order_acq_rel);
    }

    bool RetireHud()
    {
        // POD-only across __try (C2712): strings stay outside.
        void* hud = nullptr;
        void* engine = nullptr;
        RunScriptFn rs = nullptr;
        __try {
            if(!uiEnginePointer || !*uiEnginePointer || !hudPanelPointer || !*hudPanelPointer ||
                !(*hudPanelPointer)->uiPanel || !runScript) return false;
            hud=(*hudPanelPointer)->uiPanel;
            if(hud==retiredHud) return true;
            engine=*uiEnginePointer;
            rs=runScript;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
        if(!hud || !engine || !rs) return false;
        // retired: executing JavaScript into the panorama UI (panel deletion)
        // from the frame thread raced the engine's own UI thread and corrupted
        // shared UI state (deterministic main-thread AV on menu transitions).
        // the current ESP is ImGui-only and creates no panorama layers, so
        // there is nothing to delete. Record the panel, run no script.
        (void)engine; (void)rs;
        retiredHud=hud;
        return true;
    }
}

bool PlayerNames::Initialize()
{
    KillEffects::Initialize();
    const auto field=[](const char* name) {
        const auto offset=SchemaFinder::Get(hash_32_fnv1a_const(name));
        return offset && offset<0x10000 ? offset : 0;
    };
    fields.pawn=field("CCSPlayerController->m_hPlayerPawn");
    fields.controller=field("C_BasePlayerPawn->m_hController");
    fields.name=field("CBasePlayerController->m_iszPlayerName");
    fields.health=field("C_BaseEntity->m_iHealth");
    fields.team=field("C_BaseEntity->m_iTeamNum");
    fields.scene=field("C_BaseEntity->m_pGameSceneNode");
    fields.origin=field("CGameSceneNode->m_vecAbsOrigin");
    fields.collision=field("C_BaseEntity->m_pCollision");
    fields.maxs=field("CCollisionProperty->m_vecMaxs");
    fields.mins=field("CCollisionProperty->m_vecMins");
    fields.transform=field("CGameSceneNode->m_nodeToWorld");
    fields.sanitizedName=field("CCSPlayerController->m_sSanitizedPlayerName");
    fields.dormant=field("CGameSceneNode->m_bDormant");
    uiEnginePointer=Sigs::GetAbsolute<void**>("UiEnginePointer",7);
    hudPanelPointer=Sigs::GetAbsolute<PanoramaPanel2D**>("HudPanelPointer",3);
    runScript=Sigs::GetAs<RunScriptFn>("RunPanoramaScript");
    const auto matrixTarget=Sigs::Get("GetMatrixForView");
    if(!matrixTarget || !fields.pawn || !fields.controller || !fields.name || !fields.health ||
        !fields.team || !fields.scene || !fields.origin || !fields.collision || !fields.maxs ||
        !fields.mins || !fields.transform) return false;
    // storage owned explicitly by the callback, rather than an internal global
    // aggregate which whole-program optimization placed in read-only memory.
    frame=new Frame{};
    if(!matrixHook.Add(matrixTarget,reinterpret_cast<void*>(&CaptureView))) {
        delete frame;frame=nullptr;return false;
    }
    ready.store(true,std::memory_order_release);
    return true;
}

void PlayerNames::Update()
{
    if(ready.load(std::memory_order_acquire)) RetireHud();
}

void PlayerNames::SetGameplayInput(bool active)
{
    gameplayInput.store(active,std::memory_order_relaxed);
}

void PlayerNames::Render()
{
    VisualSnapshot::Publish();
    auto* viewport=ImGui::GetMainViewport();
    viewportWidth.store(int(viewport->Size.x),std::memory_order_relaxed);
    viewportHeight.store(int(viewport->Size.y),std::memory_order_relaxed);
    const bool requested=Config::visuals.box || Config::visuals.name || Config::visuals.health || Config::aimbot.legit.aimPoints;
    enabled.store(requested,std::memory_order_relaxed);
    aimPreview.store(Config::aimbot.legit.aimPoints,std::memory_order_relaxed);
    if(!requested || !ready.load(std::memory_order_acquire) || !g_FontRegular ||
        (!gameplayInput.load(std::memory_order_relaxed) && !Config::aimbot.legit.aimPoints)) return;
    Frame current;
    { std::lock_guard guard(frameLock); if(!frame) return; current=*frame; }
    if(GetTickCount64()-current.captured>250 ||
        current.viewport.x!=viewport->Size.x || current.viewport.y!=viewport->Size.y) return;
    thread_local Detail::HealthAnimation healthAnimations[maxPlayers+1];
    if(Config::visuals.health) for(int i=0;i<current.count;++i) {
        auto& label=current.labels[i];
        if(label.slot>0 && label.slot<=maxPlayers)
            label.displayedHealth=healthAnimations[label.slot].Update(label.pawnKey,label.health,
                ImGui::GetIO().DeltaTime,ImGui::GetFrameCount());
    }
    // live options/colours apply on this Present; only geometry comes from CaptureView.
    if(gameplayInput.load(std::memory_order_relaxed))
        Detail::DrawVisuals(ImGui::GetBackgroundDrawList(),g_FontRegular,viewport->Pos,viewport->Size,
            current.matrix,{current.labels,size_t(current.count)},Config::visuals);
    const auto aim=Aimbot::ReadHistory();
    if(Config::aimbot.legit.aimPoints && GetTickCount64()-aim->captured<250) {
        auto* draw=ImGui::GetBackgroundDrawList();
        for(const auto& point:aim->points) {
            ImVec2 screen;
            const auto p=point.position;
            if(!Detail::Project(current.matrix,Vector_t(p.x,p.y,p.z),viewport->Size,screen)) continue;
            screen.x+=viewport->Pos.x;screen.y+=viewport->Pos.y;
            for(int radius=8;radius>=3;--radius)
                draw->AddCircleFilled(screen,float(radius),IM_COL32(70,255,105,point.selected?15:7),16);
            draw->AddCircleFilled(screen,point.selected?2.5f:1.5f,IM_COL32(125,255,145,240),12);
        }
    }
}

void PlayerNames::Shutdown()
{
    ready.store(false,std::memory_order_release);
    if(!matrixHook.Restore() && matrixHook.IsHooked()) return;
    while(inFlight.load(std::memory_order_acquire)) Sleep(1);
    matrixHook.Remove();
    { std::lock_guard guard(frameLock); delete frame;frame=nullptr; }
    KillEffects::Shutdown();
}
