#pragma once

#include <cstdint>
#include <memory>
#include "../fnv1a/fnv1a.h"
#include "../../../cs2/datatypes/schema/ISchemaClass/ISchemaClass.h"

#define SCHEMA_ADD_OFFSET(TYPE, NAME, OFFSET) \
    [[nodiscard]] inline std::add_lvalue_reference_t<TYPE> NAME() \
    { \
        static const std::uint32_t uOffset = OFFSET; \
        return *reinterpret_cast<std::add_pointer_t<TYPE>>(reinterpret_cast<std::uint8_t*>(this) + uOffset); \
    }

#define SCHEMA_ARRAY(TYPE, NAME, FIELD) \
    [[nodiscard]] inline TYPE* NAME() \
    { \
        static const std::uint32_t uOffset = SchemaFinder::Get(hash_32_fnv1a_const(FIELD)); \
        return reinterpret_cast<TYPE*>(reinterpret_cast<std::uint8_t*>(this) + uOffset); \
    }

#define schema(TYPE, NAME, FIELD) SCHEMA_ADD_OFFSET(TYPE, NAME, SchemaFinder::Get(hash_32_fnv1a_const(FIELD)))

class Schema
{
public:
    bool init(const char* moduleName, int moduleType);
    ISchemaSystem* schema_system = nullptr;
};

namespace SchemaFinder
{
    [[nodiscard]] std::uint32_t Get(std::uint32_t hashedName);
}

namespace SchemaValidator
{
    // checks every gameplay-critical schema field resolved non-zero.
    // logs each field + offset. Returns false only if a core field is
    // missing (abort init); optional cosmetic fields only warn.
    // call after Schema::init, before interfaces.
    bool ValidateCritical();
}
