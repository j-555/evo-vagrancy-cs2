#include "interfaces.h"

#include "../../patterns.h"
#include "../utils/memory/Interface/Interface.h"
#include "../utils/memory/patternscan/patternscan.h"
#include "../utils/memory/signatures/signatures.h"
#include "../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"

#include <cstdio>

namespace
{
    using LegacyLocalPawnFn = C_CSPlayerPawn* (__fastcall*)(int);

    C_CSPlayerController** g_LocalController = nullptr;
    LegacyLocalPawnFn g_LegacyLocalPawn = nullptr;
    bool g_LoggedLocalPawnPattern = false;
}

bool I::Interfaces::init()
{
    const HMODULE tier0Base = GetModuleHandleA("tier0.dll");
    if (!tier0Base)
        return false;

    EngineClient = I::Get<IEngineClient>("engine2.dll", "Source2EngineToClient00");
    GameEntity = I::Get<IGameResourceService>("engine2.dll", "GameResourceServiceClientV00");
    InputSystem = I::Get<void>("inputsystem.dll", "InputSystemVersion001");
    Source2Client = I::Get<CSource2Client>("client.dll", "Source2Client002");
    FileSystem = I::Get<IFileSystem>("filesystem_stdio.dll", "VFileSystem017");
    Localize = I::Get<ILocalize>("localize.dll", "Localize_001");

    // central registry already validated these at Evo::init; reuse the
    // cached match here so interfaces + sig health never disagree.
    // NOTE: primary InputPointer LEA is at +7, legacy layout LEA is at +3.
    const auto inputPattern = Sigs::Get("InputPointer");
    if (inputPattern)
    {
        const char* usedInput = Sigs::UsedRecipe("InputPointer");
        const bool isLegacy = usedInput && std::strcmp(usedInput, Patterns::InputPointerLegacy) == 0;
        const auto resolved=M::GetAbsoluteAddress(inputPattern,isLegacy?0x3:0x7);
        // LEA names the static input object itself; the legacy MOV names a
        // pointer cell. Dereferencing the LEA produces the vtable, not input.
        Input=isLegacy?*reinterpret_cast<void**>(resolved):resolved;
    }

    const auto localControllerPattern = Sigs::Get("LocalPlayerController");
    g_LocalController = localControllerPattern
        ? reinterpret_cast<C_CSPlayerController**>(M::GetAbsoluteAddress(localControllerPattern, 0x3))
        : nullptr;

    g_LegacyLocalPawn = Sigs::GetAbsolute<LegacyLocalPawnFn>("GetLocalPawn", 0x1);

    std::printf("[ evo ] interfaces: engine=%p entity=%p input=%p inputSystem=%p client=%p filesystem=%p localize=%p\n",
        EngineClient, GameEntity, Input, InputSystem, Source2Client, FileSystem, Localize);
    std::printf("[ evo ] interfaces: input pattern=%s localController=%s localPawn=%s\n",
        inputPattern ? "matched" : "missing",
        localControllerPattern ? "matched" : "missing",
        g_LegacyLocalPawn ? "matched" : "missing");
    std::fflush(stdout);

    ConstructUtlBuffer = reinterpret_cast<decltype(ConstructUtlBuffer)>(GetProcAddress(tier0Base, "??0CUtlBuffer@@QEAA@HHW4BufferFlags_t@0@@Z"));
    DetachUtlBufferMemory = reinterpret_cast<decltype(DetachUtlBufferMemory)>(GetProcAddress(tier0Base, "?DetachMemory@CUtlBuffer@@QEAAPEAXXZ"));
    MemAlloc = reinterpret_cast<decltype(MemAlloc)>(GetProcAddress(tier0Base, "MemAlloc_AllocFunc"));
    MemFree = reinterpret_cast<decltype(MemFree)>(GetProcAddress(tier0Base, "MemAlloc_FreeFunc"));
    // optional: greeting print path. Never gates init.
    Tier0Msg = reinterpret_cast<decltype(Tier0Msg)>(GetProcAddress(tier0Base, "Msg"));

    return EngineClient && GameEntity && Input && InputSystem && Source2Client && FileSystem && Localize && ConstructUtlBuffer && DetachUtlBufferMemory && MemAlloc && MemFree;
}

C_CSPlayerPawn* I::GetLocalPawn()
{
    __try
    {
        if (g_LocalController && *g_LocalController && GameEntity && GameEntity->Instance)
        {
            const CBaseHandle pawnHandle = (*g_LocalController)->m_hPlayerPawn();

            if (pawnHandle.valid())
            {
                if (C_CSPlayerPawn* pawn = GameEntity->Instance->Get<C_CSPlayerPawn>(pawnHandle.index()))
                    return pawn;
            }
        }

        if (!g_LoggedLocalPawnPattern)
        {
            std::printf("[ evo ] local pawn controller=%p legacy function=%p\n", g_LocalController, g_LegacyLocalPawn);
            std::fflush(stdout);
            g_LoggedLocalPawnPattern = true;
        }

        return g_LegacyLocalPawn ? g_LegacyLocalPawn(0) : nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        std::printf("[ evo ] local pawn resolution raised an access violation\n");
        std::fflush(stdout);
        return nullptr;
    }
}

bool I::IsInGame()
{
    if (!EngineClient || !EngineClient->connected())
        return false;

    if (EngineClient->in_game())
        return true;

    return GetLocalPawn() != nullptr;
}
