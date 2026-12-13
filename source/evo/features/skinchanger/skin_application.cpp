#include "skin_application.h"
#include "../../../patterns.h"
#include "econ_item_attribute_manager.h"
#include "item_schema.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <excpt.h>

#include "../../config/config.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/offsets/econ_offsets.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/signatures/signatures.h"

#include <cs2/entity/C_BaseEntity/C_BaseEntity.h>
#include <cs2/entity/C_EntityInstance/C_EntityInstance.h>
#include <cs2/entity/C_EconEntity/C_EconEntity.h>
#include <cs2/entity/C_CSWeaponBase/C_CSWeaponBase.h>
#include <cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h>

namespace
{
    // SEH-safe raw memory helpers. Kept free of C++ objects with destructors
    // so they can use __try (C2712 forbids __try in functions that unwind).
    bool SafeReadU32(std::uintptr_t address, std::uint32_t& out)
    {
        __try
        {
            out = *reinterpret_cast<const std::uint32_t*>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeReadPtr(std::uintptr_t address, std::uintptr_t& out)
    {
        __try
        {
            out = *reinterpret_cast<const std::uintptr_t*>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeWriteU8(std::uintptr_t address, std::uint8_t value)
    {
        __try
        {
            *reinterpret_cast<std::uint8_t*>(address) = value;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeWriteU32(std::uintptr_t address, std::uint32_t value)
    {
        __try
        {
            *reinterpret_cast<std::uint32_t*>(address) = value;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeClearNameDescription(C_EconItemView* item)
    {
        if (!item)
            return false;
        __try
        {
            // the offset is hardcoded (no schema name). If the game shifted
            // the layout, blindly zeroing 8 bytes corrupts whatever now lives
            // there and the engine AVs later in unrelated code. Only clear
            // when the slot already holds null or a readable pointer.
            const std::uintptr_t current = item->m_name_description_ptr();
            if (current == 0)
                return true;
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(reinterpret_cast<LPCVOID>(current), &info, sizeof(info)) != sizeof(info) ||
                !(info.State & MEM_COMMIT) ||
                (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                return false;
            volatile char probe = *reinterpret_cast<const volatile char*>(current);
            (void)probe;
            item->m_name_description_ptr() = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    constexpr int ITEM_QUALITY_NORMAL = 0;
    constexpr int ITEM_QUALITY_UNUSUAL = 3;
    constexpr int ITEM_QUALITY_STRANGE = 9;

    using BuildModernWeaponSkinMaterialFn = void(__fastcall*)(C_EconItemView*, void*, std::int64_t, int, char, char, void*);
    struct WeaponStickerState
    {
        std::uint16_t definitionIndex = 0;
        int effectiveCount = 0;
    };

    // CS2 does not clear the old sticker composite when the sticker list becomes
    // empty. Track the previous count so the native release is only used for N -> 0.
    std::unordered_map<std::uintptr_t, WeaponStickerState> g_WeaponStickerStates;

    int GetEffectiveStickerCount(const Config::item_skin_t& config)
    {
        int count = 0;

        for (const auto& sticker : config.stickers)
        {
            if (sticker.enabled && sticker.kit > 0)
                ++count;
        }

        return count;
    }

    bool UpdateStickerState(C_CSWeaponBase* weapon, C_EconItemView* item, int effectiveCount)
    {
        if (!weapon || !item)
            return false;

        const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(weapon);
        const std::uint16_t definitionIndex = item->m_iItemDefinitionIndex();
        const auto it = g_WeaponStickerStates.find(key);

        bool finalStickerRemoved = false;

        if (it != g_WeaponStickerStates.end() && it->second.definitionIndex == definitionIndex)
            finalStickerRemoved = it->second.effectiveCount > 0 && effectiveCount == 0;

        g_WeaponStickerStates[key] = { definitionIndex, effectiveCount };
        return finalStickerRemoved;
    }

    int GetBaseQuality(SkinApplication::ItemKind kind)
    {
        return kind == SkinApplication::ItemKind::Knife ? ITEM_QUALITY_UNUSUAL : ITEM_QUALITY_NORMAL;
    }

    int GetDesiredQuality(const Config::item_skin_t& config, SkinApplication::ItemKind kind)
    {
        return config.statTrakEnabled ? ITEM_QUALITY_STRANGE : GetBaseQuality(kind);
    }

    int GetDesiredStatTrak(const Config::item_skin_t& config)
    {
        return config.statTrakEnabled ? (std::max)(0, config.statTrakKills) : -1;
    }

    float GetDesiredWear(const Config::item_skin_t& config)
    {
        return std::clamp(config.wear, 0.0001f, 1.0f);
    }

    int GetDesiredSeed(const Config::item_skin_t& config)
    {
        return std::clamp(config.seed, 0, 1000);
    }

    C_BaseEntity* FindHudWeapon(C_BaseEntity* weapon, C_CSPlayerPawn* localPawn)
    {
        if (!weapon || !localPawn || !I::GameEntity || !I::GameEntity->Instance)
            return nullptr;

        const CBaseHandle armsHandle = localPawn->m_hHudModelArms();

        if (!armsHandle.valid())
            return nullptr;

        C_BaseEntity* hudArms = I::GameEntity->Instance->Get<C_BaseEntity>(armsHandle.index());

        if (!hudArms)
            return nullptr;

        CGameSceneNode* armsNode = hudArms->m_pGameSceneNode();

        if (!armsNode)
            return nullptr;

        for (CGameSceneNode* node = armsNode->GetChild(); node; node = node->GetNextSibling())
        {
            CEntityInstance* nodeOwner = node->GetOwner();

            if (!nodeOwner)
                continue;

            C_BaseEntity* hudEntity = reinterpret_cast<C_BaseEntity*>(nodeOwner);
            const CBaseHandle ownerHandle = hudEntity->m_hOwnerEntity();

            if (!ownerHandle.valid())
                continue;

            C_BaseEntity* ownerEntity = I::GameEntity->Instance->Get<C_BaseEntity>(ownerHandle.index());

            if (ownerEntity == weapon)
                return hudEntity;
        }

        return nullptr;
    }

    std::uintptr_t FindHudElement(const char* name)
    {
        using Fn = std::uintptr_t(__fastcall*)(const char*);

        static const auto fn = Sigs::GetAs<Fn>("FindHudElement");
        return fn ? fn(name) : 0;
    }

    void ClearHudWeaponIconAtIndex(std::uintptr_t hudWeapons, std::int32_t index, std::int64_t unknown)
    {
        // single primary recipe (legacy retired: lookalike match in current builds).
        static const auto callAddress = Sigs::Get("ClearHudWeapon");
        const auto instruction = callAddress ? callAddress + 8 : nullptr;

        if (!instruction)
            return;

        using Fn = std::int64_t(__fastcall*)(std::uintptr_t, std::int32_t, std::int64_t);

        const auto fn = reinterpret_cast<Fn>(
            reinterpret_cast<std::uintptr_t>(instruction) +
            5 +
            *reinterpret_cast<std::int32_t*>(instruction + 1)
            );

        fn(hudWeapons, index, unknown);
    }

    BuildModernWeaponSkinMaterialFn GetBuildModernWeaponSkinMaterial()
    {
        static const auto fn = Sigs::GetAs<BuildModernWeaponSkinMaterialFn>("BuildModernSkin");
        return fn;
    }

    void BuildModernWeaponSkinMaterial(C_EconItemView* item, void* model)
    {
        if (!item || !model)
            return;

        const auto fn = GetBuildModernWeaponSkinMaterial();

        if (!fn)
            return;

        __try
        {
            fn(item, model, 0, 2048, 0, 0, nullptr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void SetCustomName(C_EconItemView* item, const std::string& name)
    {
        if (!item)
            return;

        char* customName = item->m_szCustomName();

        if (!customName)
            return;

        if (name.empty())
        {
            customName[0] = '\0';
            return;
        }

        strncpy_s(customName, 161, name.c_str(), _TRUNCATE);
    }

    std::uint64_t GetMeshMask(int paintKit)
    {
        const PaintKitInfo* paintKitInfo = Skins::g_ItemSchema.GetPaintKit(paintKit);
        return paintKitInfo && paintKitInfo->usesOldModel ? 2ULL : 1ULL;
    }

    void SetMeshGroup(C_BaseEntity* entity, std::uint64_t meshMask)
    {
        if (!entity)
            return;

        if (CGameSceneNode* sceneNode = entity->m_pGameSceneNode())
            sceneNode->SetMeshGroupMask(meshMask);
    }

    void ApplyWeaponMaterial(C_CSWeaponBase* weapon, C_EconItemView* item, C_CSPlayerPawn* localPawn, std::uint64_t meshMask)
    {
        C_BaseEntity* hudWeapon = FindHudWeapon(weapon, localPawn);

        SetMeshGroup(weapon, meshMask);
        SetMeshGroup(hudWeapon, meshMask);

        BuildModernWeaponSkinMaterial(item, weapon);

        if (hudWeapon)
            BuildModernWeaponSkinMaterial(item, hudWeapon);

        weapon->UpdateSkin(true);
        weapon->UpdateWeaponData();
    }

    void ApplyKnifeMaterial(C_CSWeaponBase* weapon, C_EconItemView* item, C_CSPlayerPawn* localPawn, std::uint64_t meshMask)
    {
        SetMeshGroup(weapon, meshMask);
        BuildModernWeaponSkinMaterial(item, weapon);

        weapon->UpdateSkin(true);

        C_BaseEntity* hudWeapon = FindHudWeapon(weapon, localPawn);

        SetMeshGroup(hudWeapon, meshMask);

        if (hudWeapon)
            BuildModernWeaponSkinMaterial(item, hudWeapon);

        weapon->UpdateWeaponData();
    }
}

bool SkinApplication::RebuildHudKeychainAddon(C_BaseEntity* weapon, C_CSPlayerPawn* localPawn)
{
    C_BaseEntity* hudWeapon = FindHudWeapon(weapon, localPawn);

    if (!hudWeapon || !weapon || !I::GameEntity || !I::GameEntity->Instance)
        return false;

    constexpr std::uint32_t KEYCHAIN_HASH = 0x0AA5272A;
    constexpr std::uint32_t INVALID_HANDLE = 0xFFFFFFFFu;

    using AddonDictFindFn = std::uint32_t(__fastcall*)(void*, const char*, std::uint32_t, bool*);
    using UtilRemoveFn = void(__fastcall*)(C_BaseEntity*);

    if (!Sigs::IsFeatureAlive("keychain"))
        return false;

    if (!HudLayout::OffsetsSane())
        return false;

    static const auto findAddon = Sigs::GetAs<AddonDictFindFn>("FindHudKeychainAddon");

    static const auto utilRemove = Sigs::GetAs<UtilRemoveFn>("RemoveHudKeychainAddon");

    if (!findAddon || !utilRemove)
        return false;

    const std::uintptr_t hudAddress = reinterpret_cast<std::uintptr_t>(hudWeapon);
    std::uint32_t rawWorldWeaponHandle = INVALID_HANDLE;
    if (!SafeReadU32(hudAddress + EconOffsets::kHudWorldWeaponHandle, rawWorldWeaponHandle))
        return false;

    if (rawWorldWeaponHandle == INVALID_HANDLE)
        return false;

    C_BaseEntity* resolvedWorldWeapon =
        I::GameEntity->Instance->Get<C_BaseEntity>(rawWorldWeaponHandle & ENT_ENTRY_MASK);

    if (resolvedWorldWeapon != weapon)
        return false;

    const std::uint32_t addonIndex = findAddon(
        reinterpret_cast<void*>(hudAddress + EconOffsets::kHudAddonDict),
        "keychain",
        KEYCHAIN_HASH,
        nullptr);

    if (addonIndex != INVALID_HANDLE)
    {
        std::uint32_t dictAllocation = 0;
        std::uintptr_t dictData = 0;
        std::uint32_t flagsRaw = 0;
        if (!SafeReadU32(hudAddress + EconOffsets::kHudAddonDictFlags, flagsRaw))
            return false;
        dictAllocation = flagsRaw & 0x7FFFFFFFu;
        if (!SafeReadPtr(hudAddress + EconOffsets::kHudAddonDictData, dictData))
            return false;

        if (!dictData)
            return false;

        if (dictAllocation == 0 || addonIndex >= dictAllocation)
            return false;

        std::uint32_t addonValue = INVALID_HANDLE;
        auto* addonHandle = reinterpret_cast<std::uint32_t*>(
            dictData + static_cast<std::uintptr_t>(addonIndex) * 16u + 12u);
        if (!SafeReadU32(reinterpret_cast<std::uintptr_t>(addonHandle), addonValue))
            return false;

        if (addonValue != INVALID_HANDLE)
        {
            if (C_BaseEntity* addon =
                I::GameEntity->Instance->Get<C_BaseEntity>(addonValue & ENT_ENTRY_MASK))
            {
                utilRemove(addon);
            }

            SafeWriteU32(reinterpret_cast<std::uintptr_t>(addonHandle), INVALID_HANDLE);
        }
    }

    if (!SafeWriteU8(hudAddress + EconOffsets::kHudKeychainState, 0xFFu))
        return false;
    return true;
}

bool SkinApplication::NeedsUpdate(C_CSWeaponBase* weapon, C_EconItemView* item, const Config::item_skin_t& config, bool forceUpdate, ItemKind kind)
{
    if (!weapon || !item)
        return false;

    if (forceUpdate)
        return true;

    if (weapon->m_nFallbackPaintKit() != config.paintKit)
        return true;

    if (weapon->m_nFallbackSeed() != GetDesiredSeed(config))
        return true;

    if (weapon->m_flFallbackWear() != GetDesiredWear(config))
        return true;

    if (weapon->m_nFallbackStatTrak() != GetDesiredStatTrak(config))
        return true;

    if (item->m_iEntityQuality() != GetDesiredQuality(config, kind))
        return true;

    char* customName = item->m_szCustomName();

    if (!customName)
        return !config.customName.empty();

    return std::strncmp(customName, config.customName.c_str(), 160) != 0;
}

bool SkinApplication::IsDefaultState(C_CSWeaponBase* weapon, C_EconItemView* item, ItemKind kind)
{
    if (!weapon || !item)
        return true;

    if (weapon->m_nFallbackPaintKit() != 0)
        return false;

    if (weapon->m_nFallbackSeed() != 0)
        return false;

    if (weapon->m_flFallbackWear() != 0.0f)
        return false;

    if (weapon->m_nFallbackStatTrak() != -1)
        return false;

    if (item->m_iEntityQuality() != GetBaseQuality(kind))
        return false;

    char* customName = item->m_szCustomName();

    return !customName || customName[0] == '\0';
}

void SkinApplication::Apply(C_CSWeaponBase* weapon, C_EconItemView* item, const Config::item_skin_t& config, C_CSPlayerPawn* localPawn, ItemKind kind)
{
    if (!weapon || !item || !localPawn)
        return;

    std::printf("[ evo ] applying %s: weapon=%p paintKit=%d seed=%d wear=%.4f\n",
        kind == ItemKind::Knife ? "knife" : "weapon",
        weapon,
        config.paintKit,
        config.seed,
        config.wear);
    std::fflush(stdout);

    if (kind == ItemKind::Weapon)
        UpdateStickerState(weapon, item, GetEffectiveStickerCount(config));

    const float wear = GetDesiredWear(config);
    const int seed = GetDesiredSeed(config);
    const int statTrak = GetDesiredStatTrak(config);

    EconItemAttributeManager::Remove(item);

    item->m_iItemIDHigh() = 0xFFFFFFFFu;
    item->m_bInitialized() = true;
    item->m_bDisallowSOC() = false;
    item->m_bRestoreCustomMaterialAfterPrecache() = true;
    item->m_iEntityQuality() = GetDesiredQuality(config, kind);

    weapon->m_nFallbackPaintKit() = config.paintKit;
    weapon->m_nFallbackSeed() = seed;
    weapon->m_flFallbackWear() = wear;
    weapon->m_nFallbackStatTrak() = statTrak;

    EconItemAttributeManager::StickerArray stickers{};
    EconItemAttributeManager::KeychainData keychain{};

    if (kind == ItemKind::Weapon)
    {
        for (std::size_t i = 0; i < stickers.size() && i < config.stickers.size(); ++i)
        {
            stickers[i].enabled = config.stickers[i].enabled;
            stickers[i].kit = config.stickers[i].kit;
            stickers[i].wear = config.stickers[i].wear;
            stickers[i].scale = config.stickers[i].scale;
            stickers[i].rotation = config.stickers[i].rotation;
            stickers[i].offsetX = config.stickers[i].offsetX;
            stickers[i].offsetY = config.stickers[i].offsetY;
        }

        keychain.enabled = config.keychain.enabled && config.keychain.id > 0;
        keychain.id = config.keychain.id;
        keychain.seed = config.keychain.seed;
        keychain.offsetX = config.keychain.offsetX;
        keychain.offsetY = config.keychain.offsetY;
        keychain.offsetZ = config.keychain.offsetZ;
    }

    EconItemAttributeManager::Create(
        item,
        config.paintKit,
        wear,
        seed,
        statTrak,
        0,
        kind == ItemKind::Weapon ? &stickers : nullptr,
        kind == ItemKind::Weapon ? &keychain : nullptr);

    // keep the live keychain hidden from the normal HUD/material refresh; the
    // deferred keychain pass restores the ID and rebuilds the native world/HUD charm.
    if (kind == ItemKind::Weapon && keychain.enabled)
        EconItemAttributeManager::SetKeychainId(item, 0);

    SetCustomName(item, config.customName);
    // hardcoded econ offset (no schema name). Guarded: weapons feature must
    // be alive; helper is SEH-protected so a stale offset can't crash.
    if (Sigs::IsFeatureAlive("weapons"))
        SafeClearNameDescription(item);

    const std::uint64_t meshMask = GetMeshMask(config.paintKit);

    if (kind == ItemKind::Knife)
    {
        ApplyKnifeMaterial(weapon, item, localPawn, meshMask);
        return;
    }

    ApplyWeaponMaterial(weapon, item, localPawn, meshMask);
}

void SkinApplication::ApplyDefault(C_CSWeaponBase* weapon, C_EconItemView* item, C_CSPlayerPawn* localPawn, ItemKind kind)
{
    if (!weapon || !item || !localPawn)
        return;

    const bool finalStickerRemoved =
        kind == ItemKind::Weapon && UpdateStickerState(weapon, item, 0);

    EconItemAttributeManager::Remove(item);

    item->m_iEntityQuality() = GetBaseQuality(kind);
    item->m_bInitialized() = true;
    item->m_bDisallowSOC() = false;
    item->m_bRestoreCustomMaterialAfterPrecache() = true;

    weapon->m_nFallbackPaintKit() = 0;
    weapon->m_nFallbackSeed() = 0;
    weapon->m_flFallbackWear() = 0.0f;
    weapon->m_nFallbackStatTrak() = -1;

    SetCustomName(item, {});
    if (Sigs::IsFeatureAlive("weapons"))
        SafeClearNameDescription(item);

    if (kind == ItemKind::Knife)
    {
        SetMeshGroup(weapon, 1ULL);
        weapon->UpdateSkin(true);

        C_BaseEntity* hudWeapon = FindHudWeapon(weapon, localPawn);

        SetMeshGroup(hudWeapon, 1ULL);
        weapon->UpdateWeaponData();
        return;
    }

    C_BaseEntity* hudWeapon = FindHudWeapon(weapon, localPawn);

    if (finalStickerRemoved)
    {
        // rebuild from the now sticker-free item data instead of invoking the
        // composite-owner teardown path that can crash while the weapon is live.
        BuildModernWeaponSkinMaterial(item, weapon);
        if (hudWeapon)
            BuildModernWeaponSkinMaterial(item, hudWeapon);
    }
    else
    {
        weapon->UpdateCompositeMaterial(true);
    }

    SetMeshGroup(weapon, 1ULL);
    SetMeshGroup(hudWeapon, 1ULL);

    weapon->UpdateSkin(true);
    weapon->UpdateWeaponData();
}

void SkinApplication::ClearHudWeaponIconFor(C_BaseEntity* weapon)
{
    if (!weapon || !I::GameEntity || !I::GameEntity->Instance)
        return;

    __try
    {
        const std::uintptr_t hud = FindHudElement("HudWeaponSelection");

        if (!hud)
            return;

        constexpr std::uintptr_t HUD_BASE_OFFSET = 0x98;
        constexpr std::uintptr_t HUD_DATA_OFFSET = 0x58;
        constexpr std::uintptr_t HUD_COUNT_OFFSET = 0x50;
        constexpr std::uintptr_t HUD_ENTRY_STRIDE = 72;
        constexpr std::uintptr_t HUD_HANDLE_OFFSET = 0x38;

        const std::uintptr_t base = hud - HUD_BASE_OFFSET;
        const std::uintptr_t data = *reinterpret_cast<std::uintptr_t*>(base + HUD_DATA_OFFSET);
        const std::int32_t count = *reinterpret_cast<std::int32_t*>(base + HUD_COUNT_OFFSET);

        if (!data || count <= 0 || count > 64)
            return;

        for (std::int32_t i = count - 1; i >= 0; --i)
        {
            const std::int32_t handle = *reinterpret_cast<std::int32_t*>(data + HUD_ENTRY_STRIDE * i + HUD_HANDLE_OFFSET);

            if (handle < 0)
                continue;

            C_BaseEntity* hudWeapon = I::GameEntity->Instance->Get<C_BaseEntity>(handle & 0x7FFF);

            if (hudWeapon == weapon)
            {
                ClearHudWeaponIconAtIndex(base, i, 0);
                return;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void SkinApplication::RegenerateSkins()
{
    using Fn = void(__fastcall*)();

    static const Fn fn = Sigs::GetAs<Fn>("RegenerateSkins");

    if (fn)
        fn();
}
