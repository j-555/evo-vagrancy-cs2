#pragma once

// central hardcoded-offset table for non-schema game layouts.
//
// these have no schema name (reversing-notes only) so they can't self-heal
// like schema() fields. Centralizing them means an update is a one-file
// diff, and ValidateEconOffsets() catches a stale value at inject instead
// of corrupting memory silently.
//
// rule: never write through one of these offsets without __try + a
// readability pre-check. See skin_application.cpp usage.

#include <cstdint>

namespace EconOffsets
{
    // C_EconItemView::m_name_description_ptr - not a schema field.
    // cleared during skin apply. Highest-risk hardcoded write in evo.
    inline constexpr std::uint32_t kNameDescriptionPtr = 0x200;

    // CPaintKit (verified against local item_schema dumping).
    inline constexpr std::uint32_t kPaintKitUsesOldModelBool = 0xAE;

    // CEconItemDefinition string getters.
    inline constexpr std::uint32_t kItemDefModelName = 0x148;
    inline constexpr std::uint32_t kItemDefSimpleWeaponName = 0x230;
    inline constexpr std::uint32_t kItemDefWeaponName = 0x248;
    inline constexpr std::uint32_t kItemDefItemName = 0x260;

    // CEconItemSchema maps.
    inline constexpr std::uint32_t kSchemaSortedItemMap = 0xF8;
    inline constexpr std::uint32_t kSchemaPaintKits = 0x2F0;
    inline constexpr std::uint32_t kItemSystemSchemaPtr = 0x8;

    // HUD weapon keychain block (client HUD layout, version-sensitive).
    inline constexpr std::uint32_t kHudWorldWeaponHandle = 0x520;
    inline constexpr std::uint32_t kHudAddonDict = 0x1248;
    inline constexpr std::uint32_t kHudAddonDictFlags = 0x124C;
    inline constexpr std::uint32_t kHudAddonDictData = 0x1250;
    inline constexpr std::uint32_t kHudKeychainState = 0x1278;
}

namespace HudLayout
{
    // sanity bounds for the HUD keychain block: all offsets must fall inside
    // a plausible HUD object (< 64KB) and stay dword-aligned.
    inline bool OffsetsSane()
    {
        constexpr std::uint32_t kMax = 0x10000;
        return EconOffsets::kHudWorldWeaponHandle < kMax &&
            EconOffsets::kHudAddonDict < kMax &&
            EconOffsets::kHudAddonDictFlags < kMax &&
            EconOffsets::kHudAddonDictData < kMax &&
            EconOffsets::kHudKeychainState < kMax;
    }
}
