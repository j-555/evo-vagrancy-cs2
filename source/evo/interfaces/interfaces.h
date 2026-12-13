#pragma once

#include <cstddef>
#include <cstdint>

#include "IEngineClient/IEngineClient.h"
#include "CGameEntitySystem/CGameEntitySystem.h"
#include "CEconItemSystem/CEconItemSystem.h"
#include "IFileSystem/IFileSystem.h"
#include "ILocalize/ILocalize.h"
#include "../../cs2/datatypes/cutlbuffer/cutlbuffer.h"

class C_CSPlayerPawn;

namespace I
{
    inline CUtlBuffer* (__fastcall* ConstructUtlBuffer)(CUtlBuffer*, int, int, int) = nullptr;
    inline void* (__fastcall* DetachUtlBufferMemory)(CUtlBuffer*) = nullptr;
    inline void* (__fastcall* MemAlloc)(std::size_t) = nullptr;
    inline void(__fastcall* MemFree)(void*) = nullptr;
    // tier0 Msg: direct console print, no vtable slot involved. Optional
    // (never gates init); the greeting prefers it over echo commands.
    inline void(__cdecl* Tier0Msg)(const char*, ...) = nullptr;

    inline IEngineClient* EngineClient = nullptr;
    inline IGameResourceService* GameEntity = nullptr;
    inline void* Input = nullptr;
    inline void* InputSystem = nullptr;
    inline CSource2Client* Source2Client = nullptr;
    inline IFileSystem* FileSystem = nullptr;
    inline ILocalize* Localize = nullptr;

    C_CSPlayerPawn* GetLocalPawn();
    bool IsInGame();

    class Interfaces
    {
    public:
        bool init();
    };
}
