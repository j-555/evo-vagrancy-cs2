#pragma once

#include <cstdint>

struct SchemaClassFieldData_t
{
    const char* szName = nullptr;
    void* pSchemaType = nullptr;
    std::uint32_t nSingleInheritanceOffset = 0;
    std::int32_t nMetadataSize = 0;
    void* pMetaData = nullptr;
};

struct SchemaClassInfoData_t
{
    void* pVtable = nullptr;
    const char* szName = nullptr;
    const char* szModuleName = nullptr;
    char pad_0x18[0x8]{};
    int m_nSize = 0;
    std::int16_t nFieldSize = 0;
    std::int16_t pad_0x26 = 0;
    std::int16_t nStaticSize = 0;
    std::int16_t nMetadataSize = 0;
    std::uint8_t nAlignOf = 0;
    std::uint8_t nBaseClassesCount = 0;
    std::int16_t pad_0x2E = 0;
    SchemaClassFieldData_t* pFields = nullptr;
};

class CSchemaSystemTypeScope
{
};

class ISchemaSystem
{
public:
    CSchemaSystemTypeScope* FindTypeScopeForModule(const char* moduleName);
};
