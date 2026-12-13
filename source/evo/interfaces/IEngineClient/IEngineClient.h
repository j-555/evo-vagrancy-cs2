#pragma once

#include "../../utils/memory/vfunc/vfunc.h"
#include "../../utils/memory/vtable/vtable.h"

class IEngineClient
{
public:
    // NOTE: original mapping is in_game=39, connected=40 (do not swap:
    // isInGame depends on connected() gating in_game()).
    bool in_game()
    {
        return VTable::Call<bool, VTableIndex::kEngineInGame>(this, false);
    }

    bool connected()
    {
        return VTable::Call<bool, VTableIndex::kEngineConnected>(this, false);
    }

    // ISource2EngineToClient::ExecuteClientCmd(int, const char*, bool),
    // vtable slot 51. Used for harmless client-side commands (e.g. "clear").
    // callers must SEH-guard: the slot is version-sensitive.
    void execute_client_cmd(const char* command)
    {
        VTable::CallVoid<VTableIndex::kEngineExecuteClientCmd>(this, 0, command, true);
    }

};
