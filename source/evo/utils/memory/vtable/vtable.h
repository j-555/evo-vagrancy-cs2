#pragma once

// central vtable index table for evo.
//
// before: ~20 hardcoded slot numbers scattered across headers
// (CallVFunc<..., 13>, GetVFunc<19>, ...). A Valve insert above your slot
// silently called the wrong function.
//
// after: one table to diff on update + validated accessors. Accessors check
// the object/vtable/index/target before dispatch and return nullptr/default
// instead of crashing. Risky game slots (inventory 70, skeleton 13,
// econ 10/110/195, item-system 128) also get a caller-xref health check:
// VTable::IsSlotReferencedByCall(module, index) searches .text for
// FF 90 <disp32> / FF 93 <disp32> call [rax+disp] with disp/8 == index.
// zero xrefs after an update = "slot probably moved, investigate".

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <Windows.h>

namespace VTableIndex
{
    // game object slots (volatile across updates - check first).
    inline constexpr std::size_t kSkeletonGetSkeletonInstance = 13;
    // october client RTTI tables: pawn, HUD arms and HUD weapon all shifted +1.
    inline constexpr std::size_t kEntitySchemaClassInfo = 47;
    inline constexpr std::size_t kEconEntityUpdateComposite = 10;
    inline constexpr std::size_t kEconEntityUpdateSkin = 110;
    inline constexpr std::size_t kEconEntityUpdateWeaponData = 195;
    inline constexpr std::size_t kInventoryGetLocalInventory = 70;
    inline constexpr std::size_t kSource2ClientGetEconItemSystemFallback = 128;
    inline constexpr std::size_t kSchemaScopeFind = 13;

    // engine interfaces (stable, rarely move).
    // original mapping: in_game=39, connected=40. Names match functions.
    inline constexpr std::size_t kInputMouseInputEnabled = 19;
    inline constexpr std::size_t kInputSystemRelativeMouseMode = 76;
    inline constexpr std::size_t kEngineInGame = 39;
    inline constexpr std::size_t kEngineConnected = 40;
    inline constexpr std::size_t kParticleSystemFindDefinition = 15;
    // UNVERIFIED (28/09 build): neither "clear" nor "echo" executed through
    // this slot while tier0 Msg worked fine. Nothing calls it right now; do
    // not trust it for engine commands until re-reversed.
    inline constexpr std::size_t kEngineExecuteClientCmd = 51;
    inline constexpr std::size_t kLocalizeFind = 17;
    inline constexpr std::size_t kFileOpen = 13;
    inline constexpr std::size_t kFileRead = 11;
    inline constexpr std::size_t kFileClose = 14;
    inline constexpr std::size_t kFileSeek = 15;
    inline constexpr std::size_t kFileTell = 16;
    inline constexpr std::size_t kFileSize = 17;
    inline constexpr std::size_t kFileExists = 21;

    // Panorama/KV (cosmetic only).
    inline constexpr std::size_t kKvGetString = 1;
    inline constexpr std::size_t kKvGetInt = 7;
    inline constexpr std::size_t kKvGetStringDefault = 10;
    inline constexpr std::size_t kKvFindKey = 17;
    inline constexpr std::size_t kKvSetString = 24;
}

namespace VTable
{
    // max slots walked when probing vtable size.
    inline constexpr std::size_t kMaxSlots = 512;

    // validated vfunc fetch. Returns nullptr on bad object/vtable/index/target.
    template <std::size_t kIndex, class T>
    [[nodiscard]] inline void* Get(T* obj)
    {
        if (!obj)
            return nullptr;
        __try
        {
            void** vtable = *reinterpret_cast<void***>(obj);
            if (!vtable)
                return nullptr;
            void* target = vtable[kIndex];
            if (!target)
                return nullptr;
            MEMORY_BASIC_INFORMATION mi{};
            if (VirtualQuery(target, &mi, sizeof(mi)) != sizeof(mi) || mi.State != MEM_COMMIT)
                return nullptr;
            constexpr DWORD kExec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if ((mi.Protect & kExec) == 0)
                return nullptr;
            return target;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // validated call. Returns defaultValue if slot unhealthy.
    template <typename Ret, std::size_t kIndex, class T, typename... Args>
    inline Ret Call(T* obj, Ret defaultValue, Args... args)
    {
        static_assert(!std::is_void_v<Ret>, "use CallVoid for void returns");
        void* target = Get<kIndex>(obj);
        if (!target)
            return defaultValue;
        __try
        {
            using Fn = Ret(__thiscall*)(const void*, Args...);
            return (*reinterpret_cast<Fn* const*>(reinterpret_cast<std::uintptr_t>(obj)))[kIndex](obj, args...);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return defaultValue;
        }
    }

    // validated void call. No-op if slot unhealthy.
    template <std::size_t kIndex, class T, typename... Args>
    inline void CallVoid(T* obj, Args... args)
    {
        void* target = Get<kIndex>(obj);
        if (!target)
            return;
        __try
        {
            using Fn = void(__thiscall*)(const void*, Args...);
            (*reinterpret_cast<Fn* const*>(reinterpret_cast<std::uintptr_t>(obj)))[kIndex](obj, args...);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    // count FF 90/93 caller xrefs for a slot in a module's code section.
    // used at init to warn when a game vtable slot likely moved.
    std::size_t CountSlotCallers(const char* moduleName, std::size_t slotIndex);

    // true if at least one caller references the slot (healthy sign).
    inline bool IsSlotReferencedByCall(const char* moduleName, std::size_t slotIndex)
    {
        return CountSlotCallers(moduleName, slotIndex) > 0;
    }

    // log health of the volatile game slots. Never fails init; diagnostics only.
    void LogSlotHealth();
}
