#include "killfeed_fix.h"

#include "item_schema.h"
#include "../visuals/kill_effects.h"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include <Windows.h>
#include <excpt.h>

#include "../../config/config.h"
#include "../../globals/globals.h"
#include "../../hooks/includeHooks.h"
#include "../../utils/memory/Interface/Interface.h"
#include "../../utils/memory/patternscan/patternscan.h"

class C_CSPlayerPawn;

namespace
{
    constexpr std::uint32_t kStringTokenSeed = 0x31415926u;
    constexpr std::uint32_t kMurmurM = 0x5bd1e995u;
    constexpr int kMurmurR = 24;

    std::uint32_t MurmurHash2LowerCase(const char* key, int len, std::uint32_t seed)
    {
        std::uint32_t h = seed ^ static_cast<std::uint32_t>(len);
        const unsigned char* data = reinterpret_cast<const unsigned char*>(key);

        const auto toLower = [](unsigned char c) -> unsigned char
        {
            return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
        };

        while (len >= 4)
        {
            std::uint32_t k = static_cast<std::uint32_t>(toLower(data[0])) |
                (static_cast<std::uint32_t>(toLower(data[1])) << 8) |
                (static_cast<std::uint32_t>(toLower(data[2])) << 16) |
                (static_cast<std::uint32_t>(toLower(data[3])) << 24);

            k *= kMurmurM;
            k ^= k >> kMurmurR;
            k *= kMurmurM;

            h *= kMurmurM;
            h ^= k;

            data += 4;
            len -= 4;
        }

        switch (len)
        {
        case 3: h ^= static_cast<std::uint32_t>(toLower(data[2])) << 16; [[fallthrough]];
        case 2: h ^= static_cast<std::uint32_t>(toLower(data[1])) << 8; [[fallthrough]];
        case 1: h ^= static_cast<std::uint32_t>(toLower(data[0])); h *= kMurmurM;
        }

        h ^= h >> 13;
        h *= kMurmurM;
        h ^= h >> 15;
        return h;
    }

    GameEventKeySymbol_t MakeKey(const char* name)
    {
        GameEventKeySymbol_t key{};
        key.hash = MurmurHash2LowerCase(name, static_cast<int>(std::strlen(name)), kStringTokenSeed);
        key.symId = 0xFFFFFFFFu;
        key.name = name;
        return key;
    }

    bool IsKnifeWeaponString(const char* weapon)
    {
        if (!weapon || !*weapon)
            return false;

        // stock knives ("knife", "knife_t", "knife_ct") and every custom
        // knife definition name ("knife_karambit", ...) contain "knife".
        // bayonet is the only outlier ("bayonet").
        return std::strstr(weapon, "knife") != nullptr || std::strcmp(weapon, "bayonet") == 0;
    }

    // event "weapon" strings are item definition names without the weapon_
    // prefix ("knife_karambit", "knife_m9_bayonet", ...).
    // NOTE: item.simpleWeaponName / item.weaponName read back truncated to 12
    // chars on the current game build (stale +0x230/+0x248 offsets), while
    // item.itemName is full and correct ("weapon_knife_m9_bayonet"), so the
    // replacement is derived from itemName only.
    const std::string& KnifeEventName(const ItemDefinitionInfo& item)
    {
        static std::string cached;
        cached.clear();

        if (item.itemName.rfind("weapon_", 0) == 0)
            cached = item.itemName.substr(7);
        else
            cached = item.itemName;

        return cached;
    }

    void KillfeedLog(const char* format, ...);

    void FixKnifeKillfeed(IGameEvent* event)
    {
        if (!event)
            return;

        const char* name = event->GetName();
        if (!name || std::strcmp(name, "player_death") != 0)
            return;

        // mirror the live skinchanger gating: with the master switch off no
        // custom knife is applied, so there is nothing truthful to rewrite.
        if (!Config::skin_changer.enabled)
            return;

        const std::uint16_t knifeDefinition = Config::skin_changer.knifeDefinition;
        if (knifeDefinition < 500)
            return;

        C_CSPlayerPawn* localPawn = g_ctx ? g_ctx->local_pawn : nullptr;
        if (!localPawn)
            return;

        static const GameEventKeySymbol_t attackerKey = MakeKey("attacker");
        static const GameEventKeySymbol_t weaponKey = MakeKey("weapon");

        void* attackerPawn = event->GetPlayerPawn(attackerKey);
        if (!attackerPawn || attackerPawn != static_cast<void*>(localPawn))
            return;

        const char* weapon = event->GetString(weaponKey, "");
        if (!IsKnifeWeaponString(weapon))
            return;

        const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(knifeDefinition);
        if (!item || !item->isKnife)
            return;

        const std::string& replacement = KnifeEventName(*item);
        if (replacement.empty() || std::strcmp(weapon, replacement.c_str()) == 0)
            return;

        event->SetString(weaponKey, replacement.c_str());
        KillfeedLog("killfeed: rewrote weapon '%s' -> '%s'", weapon, replacement.c_str());
    }

    using FireEventFn = bool(__fastcall*)(void*, IGameEvent*, bool);
    void NotifyVisualEvent(IGameEvent* event)
    {
        if(!event) return;
        const char* name=event->GetName();
        if(!name) return;
        // round transitions can retire scene effects without changing the
        // manager pointer. Recreate our persistent weather on the game thread.
        if(!std::strcmp(name,"round_start")) {KillEffects::Clear();return;}
        if(std::strcmp(name,"player_death")) return;
        KillEffects::OnKill(event->GetPlayerPawn(MakeKey("attacker")),event->GetPlayerPawn(MakeKey("userid")));
    }
    using FireEventClientSideFn = bool(__fastcall*)(void*, IGameEvent*);

    CInlineHookObj<FireEventFn> FireEventHook{};
    CInlineHookObj<FireEventClientSideFn> FireEventClientSideHook{};

    bool __fastcall hkFireEvent(void* manager, IGameEvent* event, bool dontBroadcast)
    {
        __try
        {
            FixKnifeKillfeed(event);
            NotifyVisualEvent(event);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        const auto original = FireEventHook.GetOriginal();
        return original ? original(manager, event, dontBroadcast) : true;
    }

    bool __fastcall hkFireEventClientSide(void* manager, IGameEvent* event)
    {
        __try
        {
            FixKnifeKillfeed(event);
            NotifyVisualEvent(event);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        const auto original = FireEventClientSideHook.GetOriginal();
        return original ? original(manager, event) : true;
    }

    // all console output removed for clean builds: no attached window, no
    // in-game developer console spam. The calls below stay in place (zero
    // output) so logging can be re-enabled in one spot later.
    void KillfeedLog(const char* format, ...)
    {
        (void)format;
    }

    // client.dll game-event-listener registration block (seen around the
    // player_death / bomb_* registrations):
    //   lea r8, [event name]      4C 8D 05 ? ? ? ?
    //   mov rcx, [g_Manager]      48 8B 0D ? ? ? ?
    //   lea rdx, [rdi+0x10]       48 8D 57 10
    //   xor r9d, r9d              45 33 C9
    //   mov rax, [rcx]            48 8B 01
    //   call qword [rax+0x18]     FF 50 18   (AddListener, vtable[3])
    // the rip-relative disp at +10 resolves the manager global, exactly like
    // the game code reads it. Verified against client.dll 24/09/2026.
    inline constexpr const char* kManagerCallSite =
        "4C 8D 05 ? ? ? ? 48 8B 0D ? ? ? ? 48 8D 57 10 45 33 C9 48 8B 01 FF 50 18";

    bool NameMentionsEvent(const char* name)
    {
        // case-insensitive search for "event", bounded so garbage pointers
        // cannot overrun. No allocations: this runs inside __try below.
        for (int i = 0; i < 128 && name[i] != '\0'; ++i)
        {
            const char c0 = name[i];
            const char c1 = name[i + 1];
            const char c2 = name[i + 2];
            const char c3 = name[i + 3];
            const char c4 = name[i + 4];
            const auto low = [](char c) -> char
            {
                return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
            };
            if (low(c0) == 'e' && low(c1) == 'v' && low(c2) == 'e' &&
                low(c3) == 'n' && low(c4) == 't')
                return true;
        }
        return false;
    }

    void DumpEventInterfaces()
    {
        __try
        {
            for (const char* module : { "client.dll", "engine2.dll" })
            {
                int walked = 0;
                for (const I::CInterfaceReg* reg = I::Find(module);
                    reg && walked < 512; reg = reg->m_next, ++walked)
                {
                    const char* name = reg->m_name;
                    if (!name || !*name)
                        continue;

                    if (NameMentionsEvent(name))
                        KillfeedLog("killfeed: iface %s!%s", module, name);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void* ResolveManagerFromGameCode()
    {
        auto* site = M::scan("client.dll", kManagerCallSite);
        if (!site)
        {
            KillfeedLog("killfeed: manager call-site pattern not found");
            return nullptr;
        }

        void** global = reinterpret_cast<void**>(M::GetAbsoluteAddress(site, 10));
        if (!global)
            return nullptr;

        __try
        {
            return *global;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    bool VTableInModule(void** vtable, const char* moduleName)
    {
        const HMODULE module = GetModuleHandleA(moduleName);
        if (!module || !vtable)
            return false;

        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(vtable, &info, sizeof(info)) != sizeof(info))
            return false;

        return info.AllocationBase == module;
    }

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
}

bool KillfeedFix::Install()
{
    __try
    {
        DumpEventInterfaces();

        const char* managerSource = "factory";
        void* manager = I::Get<void>("client.dll", "GAMEEVENTSMANAGER");
        if (!manager)
        {
            managerSource = "gamecode-global";
            manager = ResolveManagerFromGameCode();
        }

        if (!manager)
        {
            KillfeedLog("[ evo ] killfeed fix: game event manager not found, skipped");
            return false;
        }

        void** vtable = *reinterpret_cast<void***>(manager);
        if (!vtable)
        {
            KillfeedLog("[ evo ] killfeed fix: manager vtable missing, skipped");
            return false;
        }

        // the rewrite targets the classic client manager layout ([7]/[8]).
        // refuse to hook if the vtable lives anywhere unexpected.
        if (!VTableInModule(vtable, "client.dll"))
        {
            KillfeedLog("[ evo ] killfeed fix: manager vtable outside client.dll, skipped");
            return false;
        }

        KillfeedLog("[ evo ] killfeed fix: manager=%p via %s", manager, managerSource);

        // IGameEventManager2: [7] FireEvent, [8] FireEventClientSide.
        void* fireEvent = vtable[7];
        void* fireEventClientSide = vtable[8];

        if (!IsExecutableAddress(fireEvent) || !IsExecutableAddress(fireEventClientSide))
        {
            KillfeedLog("[ evo ] killfeed fix: unexpected vtable slots, skipped");
            return false;
        }

        const bool hookedEvent = FireEventHook.Add(fireEvent, reinterpret_cast<void*>(&hkFireEvent));
        const bool hookedClientSide =
            FireEventClientSideHook.Add(fireEventClientSide, reinterpret_cast<void*>(&hkFireEventClientSide));

        KillfeedLog("[ evo ] killfeed fix hooks: fire=%s clientside=%s",
            hookedEvent ? "OK" : "FAILED", hookedClientSide ? "OK" : "FAILED");

        if (!hookedEvent && !hookedClientSide)
            return false;

        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        KillfeedLog("[ evo ] killfeed fix: install raised, skipped");
        return false;
    }
}

void KillfeedFix::AnnounceReady(bool killfeedActive)
{
    (void)killfeedActive;
}

void KillfeedFix::Shutdown()
{
    auto disable = [](auto& hook)
    {
        if (hook.IsHooked())
            hook.Restore();
    };

    disable(FireEventClientSideHook);
    disable(FireEventHook);
}
