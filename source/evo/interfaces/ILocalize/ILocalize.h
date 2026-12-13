#pragma once

#include "../../utils/memory/vfunc/vfunc.h"
#include "../../utils/memory/vtable/vtable.h"

class ILocalize
{
public:
    [[nodiscard]] const char* FindSafe(const char* tokenName)
    {
        if (!tokenName || !*tokenName)
            return "";

        return VTable::Call<const char*, VTableIndex::kLocalizeFind>(this, "", tokenName);
    }
};