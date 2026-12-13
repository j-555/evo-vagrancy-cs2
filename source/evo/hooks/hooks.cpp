#include "hooks.h"
#include "mouse_mode.h"
#include "../utils/crypto/strcrypt.h"
#include "../utils/poly/poly.h"
#include "../utils/log/log.h"

#include <cstdio>

#include "../../patterns.h"
#include "../evo.h"
#include "../features/model_preview/model_preview.h"
#include "../features/visuals/player_names.h"
#include "../features/visuals/chams.h"
#include "../features/aimbot/aimbot.h"
#include "../features/movement/movement.h"
#include "../features/visuals/world_visuals.h"
#include "../features/visuals/kill_effects.h"
#include "../features/viewmodel_render/viewmodel_render.h"
#include "../features/skinchanger/glove_changer.h"
#include "../features/skinchanger/killfeed_fix.h"
#include "../features/skinchanger/skinchanger.h"
#include "../globals/globals.h"
#include "../interfaces/interfaces.h"
#include "../utils/memory/patternscan/patternscan.h"
#include "../utils/memory/signatures/signatures.h"
#include "../utils/memory/vfunc/vfunc.h"

#include <cstdio>

namespace
{
    H::MouseModePolicy mouseMode;
    constexpr int FRAME_RENDER_END = 6;
    constexpr int FRAME_RENDER_START = 5;
    constexpr int FRAME_NET_UPDATE_END = 7;

    bool IsExecutableAddress(const void* address)
    {
        if (!address)
            return false;

        MEMORY_BASIC_INFORMATION memoryInfo{};
        if (VirtualQuery(address, &memoryInfo, sizeof(memoryInfo)) != sizeof(memoryInfo))
            return false;

        if (memoryInfo.State != MEM_COMMIT)
            return false;

        constexpr DWORD executableProtection =
            PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

        return (memoryInfo.Protect & executableProtection) != 0;
    }

    // bisection flags (%TEMP%\evo_no_<name>.flag): skip a hook group entirely
    // so crash triage can isolate frame/present/mouse paths. Never ship set.
    bool HasFlagFile(const wchar_t* name)
    {
        wchar_t path[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, path))
            return false;
        if (wcscat_s(path, name) != 0)
            return false;
        const DWORD attributes = GetFileAttributesW(path);
        return attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }
}

void __fastcall H::hkFrameStageNotify(void* instance, int stage)
{
    EVO_POLY();
    static const auto original = FrameStageNotify.GetOriginal();

    if (!original)
        return;

    if (stage == FRAME_NET_UPDATE_END)
    {
        const bool inGame = I::IsInGame();
        g_ctx->local_pawn = inGame ? I::GetLocalPawn() : nullptr;

        static bool loggedFrameState = false;
        static bool loggedLocalPawn = false;

        if (!loggedFrameState)
        {
            std::printf("[ evo ] frame state: connected=%s inGame=%s localPawn=%p\n",
                I::EngineClient && I::EngineClient->connected() ? "yes" : "no",
                inGame ? "yes" : "no",
                g_ctx->local_pawn);
            std::fflush(stdout);
            loggedFrameState = true;
        }

        if (g_ctx->local_pawn && !loggedLocalPawn)
        {
            std::printf("[ evo ] local pawn resolved: %p\n", g_ctx->local_pawn);
            std::fflush(stdout);
            loggedLocalPawn = true;
        }

        if (g_ctx->local_pawn)
            SkinChanger::Run();
    }

    if (stage == FRAME_RENDER_START) {
        Aimbot::Capture();
        KillEffects::Update();
        Chams::Update(); // publish owners/settings before scene workers generate meshes.
        WorldVisuals::Update();
    }

    if (stage == FRAME_RENDER_END)
        SkinChanger::RunAgentChanger();

    original(instance, stage);

    if (stage == FRAME_NET_UPDATE_END)
    {
        SkinChanger::ProcessPendingKeychains();

        // apply gloves after CS2's original network-update work so the engine
        // cannot overwrite the item before the frame is rendered.
        if (g_ctx->local_pawn)
            GloveChanger::Run(g_ctx->local_pawn);

        const bool inGame = I::IsInGame();
        g_ctx->local_pawn = inGame ? I::GetLocalPawn() : nullptr;
    }

    if (stage == FRAME_RENDER_END)
    {
        PlayerNames::Update();
    }

    if (stage == FRAME_RENDER_END)
        ModelPreview::ProcessMainThread();
}

bool __fastcall H::hkMouseInputEnabled(void* instance)
{
    EVO_POLY();
    const auto original = MouseInputEnabled.GetOriginal();
    // in menus the engine already frees the mouse: stay fully transparent
    // there (all observed close crashes happen out of game). Only suppress
    // while in-game with the menu open.
    if (!I::IsInGame())
        return original(instance);
    return evo.renderer.menu.IsOpenForInput() ? false : original(instance);
}

void* H::hkIsRelativeMouseMode(void* instance, bool active)
{
    EVO_POLY();
    const auto original = IsRelativeMouseMode.GetOriginal();
    mouseMode.Requested(active);
    PlayerNames::SetGameplayInput(active);
    // same menu-only transparency: never steer engine input out of game.
    if (!I::IsInGame())
        return original(instance, active);
    if (evo.renderer.menu.IsOpenForInput())
        return original(instance, false);
    return original(instance, active);
}

bool H::SetMenuMouseMode(bool open)
{
    const bool relative=mouseMode.Effective(open, I::IsInGame());
    // close-crash guard: the direct trampoline call runs on the window thread
    // with a cached InputSystem that menu transitions can stale-out, and the
    // hooked path already enforces the effective mode on the next engine
    // request. Skip redundant calls, skip menu-state forcing entirely, and
    // SEH-guard the rest. Fixes instant crash on Delete-close in menus.
    static int lastApplied = -1;
    const auto breadcrumb = [](const char* stage)
    {
        EvoLog::File(CRYPT("evo_menu_toggle.log"), "%llu %s", GetTickCount64(), stage);
    };
    // skip redundant calls only out of game: in-match the engine owns its own
    // mode state, so intent tracking can't prove the call is redundant there.
    if(relative == (lastApplied != 0) && !I::IsInGame())
    {
        breadcrumb("mouse_unchanged");
        return relative;
    }
    if(!I::IsInGame())
    {
        // menu-state forcing is both unnecessary (no gameplay input) and the
        // observed crash site. Record the intent; the hook applies it later.
        lastApplied = relative ? 1 : 0;
        breadcrumb("mouse_skipped_menu");
        return relative;
    }
    const auto original=IsRelativeMouseMode.GetOriginal();
    if(I::InputSystem && original)
    {
        // in-game toggles need the mode applied immediately: the engine does
        // not re-request on our behalf, so hook-only enforcement leaves the
        // cursor captured. This ran for years without issue; menus stay
        // call-free (previous close-crash guard) and only in-match toggles
        // take this path, SEH-guarded.
        __try { original(I::InputSystem, relative); }
        __except (EXCEPTION_EXECUTE_HANDLER) { breadcrumb("mouse_call_fault"); return relative; }
        lastApplied = relative ? 1 : 0;
        breadcrumb("mouse_applied");
        return relative;
    }
    lastApplied = relative ? 1 : 0;
    breadcrumb("mouse_deferred");
    return relative;
}

bool H::Hooks::initMouseOnly()
{
    const auto relativeMouseTarget = VTable::Get<VTableIndex::kInputSystemRelativeMouseMode>(I::InputSystem);

    const bool relativeMouseHooked =
        IsExecutableAddress(relativeMouseTarget) &&
        IsRelativeMouseMode.Add(relativeMouseTarget, reinterpret_cast<void*>(&hkIsRelativeMouseMode));

    std::printf("[ evo ] diagnostic mouse hook: relative=%s\n",
        relativeMouseHooked ? "OK" : "FAILED");
    std::fflush(stdout);

    return relativeMouseHooked;
}

bool H::Hooks::init()
{
    const auto frameStageTarget = Sigs::Get("FrameStageNotify");
    const auto mouseInputTarget = VTable::Get<VTableIndex::kInputMouseInputEnabled>(I::Input);
    const auto relativeMouseTarget = VTable::Get<VTableIndex::kInputSystemRelativeMouseMode>(I::InputSystem);

    std::printf("[ evo ] gameplay hook targets: frame=%p mouse=%p relative=%p\n",
        frameStageTarget, mouseInputTarget, relativeMouseTarget);
    {
        char line[128]{};
        std::snprintf(line, sizeof(line),
            "hooks: frame=0x%llX mouse=0x%llX relative=0x%llX",
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(frameStageTarget)),
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(mouseInputTarget)),
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(relativeMouseTarget)));
        LogInitLine(line);
    }

    const bool skipFrame = HasFlagFile(L"evo_no_frame.flag");
    LogInitLine(skipFrame ? "hooks: frame SKIPPED by flag" : "hooks: installing frame");
    const bool frameStageHooked = skipFrame ||
        (IsExecutableAddress(frameStageTarget) &&
        FrameStageNotify.Add(frameStageTarget, reinterpret_cast<void*>(&hkFrameStageNotify)));
    LogInitLine(skipFrame ? "hooks: frame skipped" : (frameStageHooked ? "hooks: frame ok" : "hooks: frame FAILED"));

    const bool skipMouse = HasFlagFile(L"evo_no_mouse.flag");
    LogInitLine(skipMouse ? "hooks: mouse SKIPPED by flag" : "hooks: installing mouse");
    const bool mouseInputHooked = skipMouse ||
        (IsExecutableAddress(mouseInputTarget) &&
        MouseInputEnabled.Add(mouseInputTarget, reinterpret_cast<void*>(&hkMouseInputEnabled)));
    LogInitLine(skipMouse ? "hooks: mouse skipped" : (mouseInputHooked ? "hooks: mouse ok" : "hooks: mouse FAILED"));

    LogInitLine(skipMouse ? "hooks: relative SKIPPED by flag" : "hooks: installing relative");
    const bool relativeMouseHooked = skipMouse ||
        (IsExecutableAddress(relativeMouseTarget) &&
        IsRelativeMouseMode.Add(relativeMouseTarget, reinterpret_cast<void*>(&hkIsRelativeMouseMode)));
    LogInitLine(skipMouse ? "hooks: relative skipped" : (relativeMouseHooked ? "hooks: relative ok" : "hooks: relative FAILED"));

    std::printf("[ evo ] gameplay hooks: frame=%s mouse=%s (optional) relative=%s\n",
        frameStageHooked ? "OK" : "FAILED",
        mouseInputHooked ? "OK" : "FAILED",
        relativeMouseHooked ? "OK" : "FAILED");
    std::fflush(stdout);
    if (!skipFrame && !skipMouse && frameStageHooked && mouseInputHooked && relativeMouseHooked)
    {
        EvoLog::Tagged(CRYPT("evo_status.log"), "hooks", "frame mouse relative ok");
    }
    else
    {
        EvoLog::Tagged(CRYPT("evo_status.log"), "hooks", "frame=%s mouse=%s relative=%s",
            skipFrame ? "skipped" : (frameStageHooked ? "ok" : "failed"),
            skipMouse ? "skipped" : (mouseInputHooked ? "ok" : "failed"),
            skipMouse ? "skipped" : (relativeMouseHooked ? "ok" : "failed"));
    }

    // cosmetic only: killfeed knife icons. Never fail init over it.
    const bool killfeedOk = KillfeedFix::Install();
    KillfeedFix::AnnounceReady(killfeedOk);
    Movement::Initialize();Aimbot::Initialize();

    if (!frameStageHooked || !relativeMouseHooked)
    {
        shutdown();
        return false;
    }

    return true;
}

void H::Hooks::shutdown()
{
    Aimbot::Shutdown();
    Movement::Shutdown();
    KillEffects::PrepareShutdown();
    Chams::Shutdown();
    ViewmodelRender::Shutdown();
    auto disable = [](auto& hook)
    {
        if (hook.IsHooked() && !hook.Restore())
            std::printf("[ evo ] gameplay hook disable failed\n");
    };

    disable(IsRelativeMouseMode);
    disable(MouseInputEnabled);
    disable(FrameStageNotify);
    WorldVisuals::Shutdown();
    KillfeedFix::Shutdown();
}

