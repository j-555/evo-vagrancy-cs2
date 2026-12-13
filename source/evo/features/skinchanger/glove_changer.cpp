#include "glove_changer.h"
#include "../../../patterns.h"
#include "skinchanger.h"

#include "econ_item_attribute_manager.h"
#include "item_schema.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <Windows.h>

#include "../../config/config.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../utils/memory/vtable/vtable.h"

#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"
#include "../../../cs2/entity/C_EconEntity/C_EconEntity.h"

namespace
{
    constexpr std::uint16_t DEFAULT_T_GLOVES = 5028;
    constexpr std::uint16_t DEFAULT_CT_GLOVES = 5029;

    constexpr std::uint8_t TEAM_T = 2;
    constexpr std::uint8_t TEAM_CT = 3;
    using CreatePaintKitFn = CPaintKit * (__fastcall*)(void*);
    using SetBodyGroupFn = void(__fastcall*)(C_CSPlayerPawn*, const char*, int);
    using UpdateBodyGroupChoiceFn = void(__fastcall*)(void*);
    using GetInventoryManagerFn = void* (__fastcall*)();
    using GetItemInLoadoutFn = C_EconItemView* (__fastcall*)(void*, int, int);

    constexpr int LOADOUT_SLOT_CLOTHING_HANDS = 41;
    // single source of truth lives in VTableIndex::kInventoryGetLocalInventory.
    // kept alias so old logs/comments still read correctly.
    constexpr std::size_t INVENTORY_GET_LOCAL_INVENTORY_VTABLE_INDEX = VTableIndex::kInventoryGetLocalInventory;

    std::atomic_bool g_forceUpdate{ true };

    C_CSPlayerPawn* g_lastPawn = nullptr;

    std::uint16_t g_lastDefinition = 0;
    int g_lastPaintKit = -1;
    int g_lastSeed = -1;
    float g_lastWear = -1.0f;
    float g_lastSpawnTime = -1.0f;
    std::uint8_t g_lastTeam = 0xFF;

    bool g_appliedCustomGloves = false;
    std::uint8_t g_reapplyFrames = 0;

    CreatePaintKitFn GetCreatePaintKit()
    {
        static const auto fn = Sigs::GetAs<CreatePaintKitFn>("GloveCreatePaintKit");
        return fn;
    }

    CPaintKit* SafeCreatePaintKit(CreatePaintKitFn fn, C_EconItemView* item)
    {
        if (!fn || !item)
            return nullptr;

        __try
        {
            return fn(item);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    bool SafeUpdateBodyGroupChoice(UpdateBodyGroupChoiceFn fn, C_CSPlayerPawn* pawn)
    {
        if (!fn || !pawn)
            return false;

        __try
        {
            fn(pawn);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeSetBodyGroup(SetBodyGroupFn fn, C_CSPlayerPawn* pawn)
    {
        if (!fn || !pawn)
            return false;

        __try
        {
            fn(pawn, "first_or_third_person", 1);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::uint16_t GetDefaultGloveDefinition(std::uint8_t team)
    {
        if (team == TEAM_T)
            return DEFAULT_T_GLOVES;

        if (team == TEAM_CT)
            return DEFAULT_CT_GLOVES;

        return 0;
    }

    C_EconItemView* SafeGetLoadoutGlove(GetInventoryManagerFn getManager, GetItemInLoadoutFn getItemInLoadout, std::uint8_t team, int& lookupStage)
    {
        lookupStage = 1; // function resolution
        if (!getManager || !getItemInLoadout)
            return nullptr;

        __try
        {
            void* manager = getManager();
            if (!manager)
            {
                lookupStage = 2; // manager getter returned null
                return nullptr;
            }

            // validated dispatch through the centralized inventory slot.
            // returns nullptr instead of crashing if Valve moved the slot.
            void* inventory = VTable::Call<void*, VTableIndex::kInventoryGetLocalInventory>(manager, nullptr);
            if (!inventory)
            {
                lookupStage = 3; // manager had no local inventory
                return nullptr;
            }

            C_EconItemView* item = getItemInLoadout(inventory, static_cast<int>(team), LOADOUT_SLOT_CLOTHING_HANDS);
            lookupStage = item ? 5 : 4; // loadout item found / hands slot empty
            return item;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            lookupStage = 6; // invalid call/object layout
            return nullptr;
        }
    }

    C_EconItemView* GetLoadoutGlove(std::uint8_t team)
    {
        if (!Sigs::IsFeatureAlive("gloves"))
            return nullptr;

        static const auto getManager = Sigs::GetAbsolute<GetInventoryManagerFn>("InventoryManagerGetCall", 1);
        static const auto getItemInLoadout = Sigs::GetAs<GetItemInLoadoutFn>("GetItemInLoadout");

        int lookupStage = 0;
        C_EconItemView* item = SafeGetLoadoutGlove(getManager, getItemInLoadout, team, lookupStage);
        static int lastLoggedStage = -1;
        if (lookupStage != lastLoggedStage)
        {
            std::printf("[ evo ] glove loadout lookup: stage=%d managerFn=%s itemFn=%s\n",
                lookupStage,
                getManager ? "resolved" : "missing",
                getItemInLoadout ? "resolved" : "missing");
            std::fflush(stdout);
            lastLoggedStage = lookupStage;
        }
        return item;
    }

    bool ApplyGloves(C_CSPlayerPawn* pawn, std::uint16_t definitionIndex, int paintKit, int seed, float wear)
    {
        if (!pawn || definitionIndex == 0)
            return false;

        C_EconItemView* item = pawn->m_EconGloves();

        if (!item)
            return false;

        std::printf("[ evo ] glove apply: pawn=%p item=%p definition=%u paintKit=%d\n",
            pawn, item, definitionIndex, paintKit);
        std::printf("[ evo ] glove item identity before apply: id=%llu high=%u low=%u account=%u\n",
            static_cast<unsigned long long>(item->m_iItemID()),
            item->m_iItemIDHigh(),
            item->m_iItemIDLow(),
            item->m_iAccountID());
        C_EconItemView* loadoutItem = GetLoadoutGlove(pawn->m_iTeamNum());
        if (loadoutItem)
        {
            std::printf("[ evo ] glove loadout source=%p definition=%u id=%llu high=%u low=%u account=%u\n",
                loadoutItem,
                loadoutItem->m_iItemDefinitionIndex(),
                static_cast<unsigned long long>(loadoutItem->m_iItemID()),
                loadoutItem->m_iItemIDHigh(),
                loadoutItem->m_iItemIDLow(),
                loadoutItem->m_iAccountID());
        }
        else
        {
            std::printf("[ evo ] glove loadout source=missing\n");
        }
        std::fflush(stdout);

        // the native paint-kit factory is optional. The attribute path below is
        // sufficient to apply the glove material; the factory only supplies a
        // generated paint-kit name and its signature changed in the latest build.
        const CreatePaintKitFn createPaintKit = paintKit > 0 ? GetCreatePaintKit() : nullptr;

        EconItemAttributeManager::Remove(item);
        EconItemAttributeManager::RemoveNetworked(item);

        item->m_iItemDefinitionIndex() = definitionIndex;
        item->m_bDisallowSOC() = false;
        item->m_bRestoreCustomMaterialAfterPrecache() = true;
        if (loadoutItem)
        {
            item->m_iItemID() = loadoutItem->m_iItemID();
            item->m_iItemIDHigh() = loadoutItem->m_iItemIDHigh();
            item->m_iItemIDLow() = loadoutItem->m_iItemIDLow();
            item->m_iAccountID() = loadoutItem->m_iAccountID();
        }

        if (paintKit > 0)
        {
            // use the same standard paint/seed/wear attribute records as working
            // weapon skins. Named dynamic-attribute calls only proved that their
            // wrappers ran; they did not prove the glove item view stored the
            // records consumed by glove material generation.
            EconItemAttributeManager::Create(item, paintKit, wear, seed);

            CPaintKit* generatedPaintKit = nullptr;

            generatedPaintKit = SafeCreatePaintKit(createPaintKit, item);

            if (generatedPaintKit)
            {
                if (const PaintKitInfo* paintKitInfo = Skins::g_ItemSchema.GetPaintKit(paintKit))
                    generatedPaintKit->m_Name = paintKitInfo->name.c_str();
            }
        }

        item->m_bInitialized() = true;

        // the live client registers OnEconGlovesChanged for m_EconGloves and
        // m_nEconGlovesChanged. Advance the associated change marker after the item
        // view is fully populated, then request the engine's glove reapply below.
        auto& changed = pawn->m_nEconGlovesChanged();
        const std::uint8_t previousChanged = changed;
        changed = static_cast<std::uint8_t>(previousChanged + 1u);

        std::printf("[ evo ] glove change marker: %u -> %u\n",
            static_cast<unsigned int>(previousChanged), static_cast<unsigned int>(changed));
        std::fflush(stdout);
        return true;
    }

    void RequestGloveReapply(C_CSPlayerPawn* pawn)
    {
        if (!pawn)
            return;

        if (!Sigs::IsFeatureAlive("gloves"))
            return;

        static const SetBodyGroupFn setBodyGroup = Sigs::GetAbsolute<SetBodyGroupFn>("PlayerSetBodyGroupCall", 1);
        static const UpdateBodyGroupChoiceFn updateBodyGroupChoice =
            Sigs::GetAbsolute<UpdateBodyGroupChoiceFn>("UpdateBodyGroupChoiceCall", 1);

        const bool bodyGroupSet = SafeSetBodyGroup(setBodyGroup, pawn);
        const bool updateCalled = SafeUpdateBodyGroupChoice(updateBodyGroupChoice, pawn);
        pawn->m_bNeedToReApplyGloves() = true;

        static bool loggedReapply = false;
        if (!loggedReapply)
        {
            std::printf("[ evo ] glove reapply: SetBodyGroup=%s call=%s UpdateBodyGroupChoice=%s call=%s flag=%s marker=%d\n",
                setBodyGroup ? "resolved" : "missing",
                bodyGroupSet ? "OK" : "skipped",
                updateBodyGroupChoice ? "resolved" : "missing",
                updateCalled ? "OK" : "skipped",
                pawn->m_bNeedToReApplyGloves() ? "set" : "unset",
                static_cast<unsigned int>(pawn->m_nEconGlovesChanged()));
            std::fflush(stdout);
            loggedReapply = true;
        }
    }

    void ClearCachedState()
    {
        g_lastPawn = nullptr;
        g_lastDefinition = 0;
        g_lastPaintKit = -1;
        g_lastSeed = -1;
        g_lastWear = -1.0f;
        g_lastSpawnTime = -1.0f;
        g_lastTeam = 0xFF;
    }
}

void GloveChanger::Run(C_CSPlayerPawn* localPawn)
{
    if (!localPawn || localPawn->m_iHealth() <= 0)
        return;

    // keep glove/model material regeneration consistent with weapons: continuous
    // menu drags commit once on release instead of rebuilding every frame.
    if (SkinChanger::IsInteractiveEditActive())
        return;

    const std::uint8_t team = localPawn->m_iTeamNum();
    const float spawnTime = localPawn->m_flLastSpawnTimeIndex();

    std::uint16_t definitionIndex = Config::skin_changer.gloveDefinition;

    int paintKit = 0;
    int seed = 0;
    float wear = 0.0001f;

    bool customSelection = Config::skin_changer.enabled && definitionIndex != 0;

    static bool loggedSelection = false;
    if (!loggedSelection)
    {
        std::printf("[ evo ] glove state: enabled=%s definition=%u customSelection=%s\n",
            Config::skin_changer.enabled ? "yes" : "no",
            definitionIndex,
            customSelection ? "yes" : "no");
        std::fflush(stdout);
        loggedSelection = true;
    }

    if (customSelection)
    {
        const ItemDefinitionInfo* itemInfo = Skins::g_ItemSchema.GetItem(definitionIndex);

        if (!itemInfo || !itemInfo->isGlove)
            customSelection = false;
    }

    if (customSelection)
    {
        const auto configIt = Config::skin_changer.gloves.find(definitionIndex);

        if (configIt != Config::skin_changer.gloves.end())
        {
            const Config::item_skin_t& config = configIt->second;

            if (config.enabled && config.paintKit > 0)
            {
                paintKit = config.paintKit;
                seed = (std::clamp)(config.seed, 0, 1000);
                wear = (std::clamp)(config.wear, 0.0001f, 1.0f);
            }
        }
    }
    else
    {
        if (!g_appliedCustomGloves)
            return;

        definitionIndex = GetDefaultGloveDefinition(team);

        if (definitionIndex == 0)
            return;
    }

    const bool stateChanged =
        localPawn != g_lastPawn ||
        definitionIndex != g_lastDefinition ||
        paintKit != g_lastPaintKit ||
        seed != g_lastSeed ||
        wear != g_lastWear ||
        spawnTime != g_lastSpawnTime ||
        team != g_lastTeam;

    const bool needsApply = stateChanged || g_forceUpdate.load(std::memory_order_acquire);

    if (!needsApply && g_reapplyFrames == 0)
        return;

    if (needsApply)
    {
        if (!ApplyGloves(localPawn, definitionIndex, paintKit, seed, wear))
            return;

        g_lastPawn = localPawn;
        g_lastDefinition = definitionIndex;
        g_lastPaintKit = paintKit;
        g_lastSeed = seed;
        g_lastWear = wear;
        g_lastSpawnTime = spawnTime;
        g_lastTeam = team;
        g_appliedCustomGloves = customSelection;

        g_reapplyFrames = 3;
        g_forceUpdate.store(false, std::memory_order_release);
    }

    if (g_reapplyFrames > 0)
    {
        RequestGloveReapply(localPawn);
        --g_reapplyFrames;
    }
}

void GloveChanger::ForceUpdate()
{
    g_forceUpdate.store(true, std::memory_order_release);
    g_reapplyFrames = 0;
}

void GloveChanger::Reset()
{
    g_forceUpdate.store(true, std::memory_order_release);
    ClearCachedState();
    g_appliedCustomGloves = false;
}
