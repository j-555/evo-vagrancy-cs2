#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace M
{
    std::uint8_t* FindPattern(const char* moduleName, const std::string& byteSequence);
    std::uint8_t* scan(const char* moduleName, const char* pattern);
    std::uint8_t* scan_absolute(const char* moduleName, const char* pattern, int preOffset = 0, int postOffset = 0);

    // --- Self-healing helpers (central resolver support) ---
    // count matches in the module code section, capped at maxResults.
    // require exactly 1 for a healthy resolve; 0 = dead sig, >1 = ambiguous.
    std::size_t CountMatches(const char* moduleName, const std::string& byteSequence, std::size_t maxResults = 4);
    bool GetCodeRange(const char* moduleName, std::uint8_t*& begin, std::uint8_t*& end);
    bool IsInCodeSection(const char* moduleName, const void* address);
    bool IsExecutableAddress(const void* address);

    template <typename T = std::uint8_t>
    T* GetAbsoluteAddress(T* relativeAddress, int preOffset = 0, int postOffset = 0)
    {
        if (!relativeAddress)
            return nullptr;

        relativeAddress += preOffset;
        relativeAddress += sizeof(std::int32_t) + *reinterpret_cast<std::int32_t*>(relativeAddress);
        relativeAddress += postOffset;
        return relativeAddress;
    }
}
