#include "ISchemaClass.h"
#include "evo/utils/memory/vfunc/vfunc.h"
#include "evo/utils/memory/vtable/vtable.h"

CSchemaSystemTypeScope* ISchemaSystem::FindTypeScopeForModule(const char* moduleName)
{
    return VTable::Call<CSchemaSystemTypeScope*, VTableIndex::kSchemaScopeFind>(this, nullptr, moduleName, nullptr);
}
