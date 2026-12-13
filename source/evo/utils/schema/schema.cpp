#include "schema.h"

#include <string>
#include <vector>
#include <cstdio>
#include "../memory/Interface/Interface.h"

namespace
{
    struct SchemaField
    {
        std::uint32_t hash = 0;
        std::uint32_t offset = 0;
    };

    std::vector<SchemaField> g_Fields;
}

bool Schema::init(const char* moduleName, int)
{
    schema_system = I::Get<ISchemaSystem>("schemasystem.dll", "SchemaSystem_00");
    if (!schema_system)
    {
        std::printf("[ evo ] SchemaSystem_00 was not found\n");
        return false;
    }

    CSchemaSystemTypeScope* typeScope = schema_system->FindTypeScopeForModule(moduleName);
    if (!typeScope)
    {
        std::printf("[ evo ] schema type scope was not found for %s\n", moduleName);
        return false;
    }

    g_Fields.clear();

    auto* scope = reinterpret_cast<std::uint8_t*>(typeScope);
    const std::uint16_t classCount = *reinterpret_cast<std::uint16_t*>(scope + 0x470);
    void* classArray = *reinterpret_cast<void**>(scope + 0x478);
    if (!classCount || !classArray)
    {
        std::printf("[ evo ] schema class table is unavailable (count=%u, table=%p)\n", classCount, classArray);
        return false;
    }

    auto* entries = reinterpret_cast<std::uint8_t*>(classArray);
    for (std::uint16_t i = 0; i < classCount; ++i)
    {
        auto* entry = entries + (static_cast<std::size_t>(i) * 0x18);
        void* declaration = *reinterpret_cast<void**>(entry + 0x10);
        if (!declaration)
            continue;

        const char* className = *reinterpret_cast<const char**>(reinterpret_cast<std::uint8_t*>(declaration) + 0x08);
        SchemaClassInfoData_t* classInfo = *reinterpret_cast<SchemaClassInfoData_t**>(reinterpret_cast<std::uint8_t*>(declaration) + 0x20);
        if (!className || !classInfo || !classInfo->pFields)
            continue;

        for (int fieldIndex = 0; fieldIndex < classInfo->nFieldSize; ++fieldIndex)
        {
            const SchemaClassFieldData_t& field = classInfo->pFields[fieldIndex];
            if (!field.szName)
                continue;

            const std::string qualifiedName = std::string(className) + "->" + field.szName;
            g_Fields.push_back({ hash_32_fnv1a_const(qualifiedName.c_str()), field.nSingleInheritanceOffset });
        }
    }

    const bool initialized = !g_Fields.empty();
    std::printf("[ evo ] schema fields discovered: %zu\n", g_Fields.size());
    return initialized;
}

std::uint32_t SchemaFinder::Get(std::uint32_t hashedName)
{
    for (const SchemaField& field : g_Fields)
    {
        if (field.hash == hashedName)
            return field.offset;
    }

    return 0;
}

namespace SchemaValidator
{
    bool ValidateCritical()
    {
        struct Field
        {
            const char* name;
            bool required;
        };
        // required = abort init if missing. Optional = warn, feature degrades.
        const Field fields[] = {
            { "C_BaseEntity->m_iHealth", true },
            { "C_BaseEntity->m_iTeamNum", true },
            { "C_BaseEntity->m_pGameSceneNode", true },
            { "C_BasePlayerPawn->m_pWeaponServices", true },
            { "CCSPlayerController->m_hPlayerPawn", true },
            { "C_EconEntity->m_nFallbackPaintKit", true },
            { "C_EconEntity->m_nFallbackSeed", true },
            { "C_EconEntity->m_flFallbackWear", true },
            { "C_EconItemView->m_iItemDefinitionIndex", true },
            { "C_EconItemView->m_iItemID", true },
            { "C_EconItemView->m_AttributeList", true },
            { "C_EconItemView->m_szCustomName", true },
            { "CAttributeList->m_Attributes", true },
            { "C_CSPlayerPawn->m_EconGloves", false },
            { "C_CSPlayerPawn->m_bNeedToReApplyGloves", false },
            { "C_CSPlayerPawn->m_nEconGlovesChanged", false },
            { "C_CSPlayerPawnBase->m_flLastSpawnTimeIndex", false },
            { "CPlayer_WeaponServices->m_hMyWeapons", false },
            { "CPlayer_WeaponServices->m_hActiveWeapon", false },
        };

        bool coreOk = true;
        for (const Field& f : fields)
        {
            const std::uint32_t off = SchemaFinder::Get(hash_32_fnv1a_const(f.name));
            const bool ok = off != 0 && off < 0x10000;
            std::printf("[ evo ] schema %-48s 0x%04x %s\n",
                f.name, off, ok ? "OK" : (f.required ? "FAILED(required)" : "missing(optional)"));
            if (f.required && !ok)
                coreOk = false;
        }
        std::fflush(stdout);
        return coreOk;
    }
}
