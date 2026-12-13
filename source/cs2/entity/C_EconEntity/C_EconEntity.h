#pragma once

#include <cstdint>
#include "../C_BaseEntity/C_BaseEntity.h"
#include "../../../evo/utils/schema/schema.h"
#include "../../../evo/utils/memory/vfunc/vfunc.h"
#include "../../../evo/utils/memory/vtable/vtable.h"
#include "../../../evo/utils/memory/offsets/econ_offsets.h"
#include "../../../evo/utils/memory/patternscan/patternscan.h"
#include "../../../evo/utils/memory/signatures/signatures.h"
#include "patterns.h"

class CAttributeList
{
public:
    schema(std::uintptr_t, m_Attributes, "CAttributeList->m_Attributes");
};

class C_EconItemView
{
public:
    schema(std::uint16_t, m_iItemDefinitionIndex, "C_EconItemView->m_iItemDefinitionIndex");
    schema(std::int32_t, m_iEntityQuality, "C_EconItemView->m_iEntityQuality");
    schema(std::uint64_t, m_iItemID, "C_EconItemView->m_iItemID");
    schema(std::uint32_t, m_iItemIDHigh, "C_EconItemView->m_iItemIDHigh");
    schema(std::uint32_t, m_iItemIDLow, "C_EconItemView->m_iItemIDLow");
    schema(std::uint32_t, m_iAccountID, "C_EconItemView->m_iAccountID");
    schema(bool, m_bInitialized, "C_EconItemView->m_bInitialized");
    schema(bool, m_bDisallowSOC, "C_EconItemView->m_bDisallowSOC");
    schema(bool, m_bRestoreCustomMaterialAfterPrecache, "C_EconItemView->m_bRestoreCustomMaterialAfterPrecache");
    SCHEMA_ARRAY(CAttributeList, m_AttributeList, "C_EconItemView->m_AttributeList");
    SCHEMA_ARRAY(CAttributeList, m_NetworkedDynamicAttributes, "C_EconItemView->m_NetworkedDynamicAttributes");
    SCHEMA_ARRAY(char, m_szCustomName, "C_EconItemView->m_szCustomName");
    // no schema name - centralized in EconOffsets::kNameDescriptionPtr.
    SCHEMA_ADD_OFFSET(std::uintptr_t, m_name_description_ptr, EconOffsets::kNameDescriptionPtr);
};

class C_AttributeContainer
{
public:
    SCHEMA_ARRAY(C_EconItemView, m_Item, "C_AttributeContainer->m_Item");
};

class C_EconEntity;

using EconUpdateCompositeFn = void(__fastcall*)(C_EconEntity*, bool);
using EconUpdateSkinFn = void(__fastcall*)(C_EconEntity*, bool);

// lazy cached lookups live here (not in the guarded callers below):
// function-local statics and __try cannot share a function (C2712).
inline EconUpdateCompositeFn GetUpdateCompositeMaterialFn()
{
    static const EconUpdateCompositeFn fn =
        Sigs::GetAs<EconUpdateCompositeFn>("WeaponUpdateCompositeMaterial");
    return fn;
}

inline EconUpdateSkinFn GetUpdateSkinFn()
{
    static const EconUpdateSkinFn fn =
        Sigs::GetAs<EconUpdateSkinFn>("WeaponUpdateSkin");
    return fn;
}

class C_EconEntity : public C_BaseEntity
{
public:
    SCHEMA_ARRAY(C_AttributeContainer, m_AttributeManager, "C_EconEntity->m_AttributeManager");
    schema(int, m_nFallbackPaintKit, "C_EconEntity->m_nFallbackPaintKit");
    schema(int, m_nFallbackSeed, "C_EconEntity->m_nFallbackSeed");
    schema(float, m_flFallbackWear, "C_EconEntity->m_flFallbackWear");
    schema(int, m_nFallbackStatTrak, "C_EconEntity->m_nFallbackStatTrak");

    void UpdateCompositeMaterial(bool force = true)
    {
        // SEH-guarded: a stale target or a recycled entity must skip the
        // feature for a frame, never kill the process (USP-toggle AV).
        const EconUpdateCompositeFn fn = GetUpdateCompositeMaterialFn();
        __try
        {
            if (fn)
            {
                fn(this, force);
                return;
            }

            VTable::CallVoid<VTableIndex::kEconEntityUpdateComposite>(this, force);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void UpdateSkin(bool force = true)
    {
        const EconUpdateSkinFn fn = GetUpdateSkinFn();
        __try
        {
            if (fn)
            {
                fn(this, force);
                return;
            }

            VTable::CallVoid<VTableIndex::kEconEntityUpdateSkin>(this, force);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    void UpdateWeaponData() { VTable::Call<void*, VTableIndex::kEconEntityUpdateWeaponData>(this, nullptr); }
};
