#pragma once

#include <cstdint>

#include "../../utils/memory/vfunc/vfunc.h"
#include "../../utils/memory/vtable/vtable.h"

// killfeed knife icon fix.
//
// why this exists: KnifeModelChanger only rewrites the local weapon entity.
// the killfeed icon comes from the server-sent player_death event's "weapon"
// string (default knife), so custom knives never show up there.
//
// fix: hook the client game event manager's fire paths and rewrite "weapon"
// to the equipped knife's item name before listeners (HUD) see the event.
//
// reversing notes (game build 24/09/2026):
// - client.dll exposes GAMEEVENTSMANAGER002 (classic IGameEventManager2
//   layout; vtable[3] == AddListener confirmed via in-tree callers, e.g.
//   the code around client.dll+0xD15957 calling [rax+0x18] with
//   (listener, "player_death", false)).
// - IGameEvent / IGameEventManager2 vtable order below is taken from
//   alliedmodders/hl2sdk (cs2 branch) public/igameevents.h and cross-checked
//   against local disassembly: [1] GetName returns the event name with no
//   args, [2] returns an int, [3]/[4] return single bytes, [6]/[7] and [24]
//   take a 16-byte key struct (hash, sym, name ptr).
// - GameEventKeySymbol_t == CKV3MemberName { u32 hash; u32 sym; const char* }
//   (16 bytes); hash = MurmurHash2LowerCase(name, seed 0x31415926),
//   sym = UTL_INVAL_SYMBOL_LARGE (game code default-constructs temporaries
//   exactly this way, so lookups must work with an invalid sym).

struct GameEventKeySymbol_t
{
    std::uint32_t hash = 0;
    std::uint32_t symId = 0xFFFFFFFFu;
    const char* name = "";
};

class IGameEvent
{
public:
    const char* GetName() const
    {
        return VTable::Call<const char*, VTableIndex::kKvGetString>(const_cast<IGameEvent*>(this), "");
    }

    int GetInt(const GameEventKeySymbol_t& key, int defaultValue = 0)
    {
        return VTable::Call<int, VTableIndex::kKvGetInt>(const_cast<IGameEvent*>(this), defaultValue, key, defaultValue);
    }

    const char* GetString(const GameEventKeySymbol_t& key, const char* defaultValue = "")
    {
        return VTable::Call<const char*, VTableIndex::kKvGetStringDefault>(const_cast<IGameEvent*>(this), defaultValue, key, defaultValue);
    }

    void* GetPlayerPawn(const GameEventKeySymbol_t& key)
    {
        return VTable::Call<void*, VTableIndex::kKvFindKey>(const_cast<IGameEvent*>(this), nullptr, key);
    }

    void SetString(const GameEventKeySymbol_t& key, const char* value)
    {
        VTable::CallVoid<VTableIndex::kKvSetString>(this, key, value);
    }
};

namespace KillfeedFix
{
    // installs FireEvent[7] + FireEventClientSide[8] hooks on the client
    // game event manager. Optional: returns false (non-fatal) if the
    // manager is unavailable.
    bool Install();
    void Shutdown();

    // clears the in-game developer console and prints a styled banner.
    // always safe to call; purely cosmetic.
    void AnnounceReady(bool killfeedActive);
}
