#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "../../utils/memory/vfunc/vfunc.h"
#include "../../utils/memory/vtable/vtable.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/offsets/econ_offsets.h"
#include "../../utils/memory/signatures/signatures.h"
#include "../../../patterns.h"

template<typename K, typename V>
class C_EconUtlMap
{
public:
    struct Node_t
    {
        int m_Left;
        int m_Right;
        V m_Value;
        int m_Flag;
        K m_Key;
    };

    [[nodiscard]] int Count() const
    {
        return m_Count;
    }

    [[nodiscard]] Node_t& Element(int index)
    {
        return m_Elements[index];
    }

    int m_Count;
    int m_CapacityFlags;
    Node_t* m_Elements;
};

class CPaintKit
{
public:
    [[nodiscard]] bool UsesOldModel() const
    {
        return *reinterpret_cast<const bool*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kPaintKitUsesOldModelBool);
    }

    int m_ID;                         // 0x0000
    std::uint32_t m_Pad04;            // 0x0004
    const char* m_Name;               // 0x0008
    const char* m_DescriptionString;  // 0x0010
    const char* m_DescriptionTag;     // 0x0018
    std::byte m_Pad20[0x24];          // 0x0020
    int m_Rarity;                     // 0x0044
};

static_assert(offsetof(CPaintKit, m_ID) == 0x0);
static_assert(offsetof(CPaintKit, m_Name) == 0x8);
static_assert(offsetof(CPaintKit, m_DescriptionString) == 0x10);
static_assert(offsetof(CPaintKit, m_DescriptionTag) == 0x18);
static_assert(offsetof(CPaintKit, m_Rarity) == 0x44);

template<>
class C_EconUtlMap<int, CPaintKit*>
{
public:
    struct Node_t
    {
        int m_Left;
        int m_Right;
        int m_Pad08;
        int m_Pad0C;
        int m_Key;
        int m_Pad14;
        CPaintKit* m_Value;
    };

    [[nodiscard]] int Count() const
    {
        return m_Count;
    }

    [[nodiscard]] Node_t& Element(int index)
    {
        return m_Elements[index];
    }

    int m_Count;
    int m_CapacityFlags;
    Node_t* m_Elements;
};

class CEconItemDefinition
{
public:
    [[nodiscard]] bool IsKnife(bool excludeDefault = false) const
    {
        if (!m_ItemTypeName || std::strcmp(m_ItemTypeName, "#CSGO_Type_Knife") != 0)
            return false;

        return !excludeDefault || m_DefinitionIndex >= 500;
    }

    [[nodiscard]] bool IsGlove(bool excludeDefault = false) const
    {
        if (!m_ItemTypeName || std::strcmp(m_ItemTypeName, "#Type_Hands") != 0)
            return false;

        return !excludeDefault || (m_DefinitionIndex != 5028 && m_DefinitionIndex != 5029);
    }

    [[nodiscard]] bool IsAgent() const
    {
        return m_ItemTypeName && std::strcmp(m_ItemTypeName, "#Type_CustomPlayer") == 0;
    }

    [[nodiscard]] const char* GetModelName() const
    {
        return *reinterpret_cast<const char* const*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kItemDefModelName);
    }

    [[nodiscard]] const char* GetSimpleWeaponName() const
    {
        return *reinterpret_cast<const char* const*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kItemDefSimpleWeaponName);
    }

    [[nodiscard]] const char* GetWeaponName() const
    {
        return *reinterpret_cast<const char* const*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kItemDefWeaponName);
    }

    [[nodiscard]] const char* GetItemName() const
    {
        return *reinterpret_cast<const char* const*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kItemDefItemName);
    }

    std::byte m_Pad00[0x10];          // 0x0000
    std::uint16_t m_DefinitionIndex;  // 0x0010
    std::byte m_Pad12[0x5E];          // 0x0012
    char* m_ItemBaseName;             // 0x0070
    std::byte m_Pad78[0x8];           // 0x0078
    char* m_ItemTypeName;             // 0x0080
};

static_assert(offsetof(CEconItemDefinition, m_DefinitionIndex) == 0x10);
static_assert(offsetof(CEconItemDefinition, m_ItemBaseName) == 0x70);
static_assert(offsetof(CEconItemDefinition, m_ItemTypeName) == 0x80);

class CEconItemSchema
{
public:
    [[nodiscard]] C_EconUtlMap<int, CEconItemDefinition*>& GetSortedItemDefinitionMap()
    {
        return *reinterpret_cast<C_EconUtlMap<int, CEconItemDefinition*>*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kSchemaSortedItemMap);
    }

    [[nodiscard]] C_EconUtlMap<int, CPaintKit*>& GetPaintKits()
    {
        return *reinterpret_cast<C_EconUtlMap<int, CPaintKit*>*>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kSchemaPaintKits);
    }
};

class CEconItemSystem
{
public:
    [[nodiscard]] CEconItemSchema* GetEconItemSchema()
    {
        return *reinterpret_cast<CEconItemSchema**>(reinterpret_cast<std::uintptr_t>(this) + EconOffsets::kItemSystemSchemaPtr);
    }
};

class CSource2Client
{
public:
    [[nodiscard]] CEconItemSystem* GetEconItemSystem()
    {
        using Fn = CEconItemSystem* (__fastcall*)();
        static const Fn fn = Sigs::GetAs<Fn>("ItemSystem");

        if (fn)
            return fn();

        return VTable::Call<CEconItemSystem*, VTableIndex::kSource2ClientGetEconItemSystemFallback>(this, nullptr);
    }
};
