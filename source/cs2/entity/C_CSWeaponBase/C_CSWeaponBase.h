#pragma once

#include "../C_EconEntity/C_EconEntity.h"
#include "../handle.h"
#include "../../../evo/utils/math/utlvector/utlvector.h"
#include "../../../evo/utils/memory/patternscan/patternscan.h"
#include "../../../evo/utils/memory/signatures/signatures.h"
#include "../../../evo/utils/schema/schema.h"
#include "patterns.h"

class CCSPlayer_WeaponServices
{
public:
    schema(c_utl_vector<CBaseHandle>, m_hMyWeapons, "CPlayer_WeaponServices->m_hMyWeapons");
    schema(CBaseHandle, m_hActiveWeapon, "CPlayer_WeaponServices->m_hActiveWeapon");
};

class C_CSWeaponBase : public C_EconEntity
{
public:
    bool AddKeyChainEntity()
    {
        using Fn = bool(__fastcall*)(C_CSWeaponBase*, C_EconItemView*, bool);
        static const auto fn = Sigs::GetAs<Fn>("AddKeyChainEntity");
        if (!fn)
            return false;

        C_AttributeContainer* attributeManager = m_AttributeManager();
        C_EconItemView* item = attributeManager ? attributeManager->m_Item() : nullptr;
        return item ? fn(this, item, false) : false;
    }
};
