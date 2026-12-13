#include "patternscan.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

std::uint8_t* M::FindPattern(const char* moduleName, const std::string& byteSequence)
{
    const HMODULE module = GetModuleHandleA(moduleName);
    if (!module)
        return nullptr;

    const auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(module);
    MEMORY_BASIC_INFORMATION headerRegion{};
    if (VirtualQuery(module, &headerRegion, sizeof(headerRegion)) != sizeof(headerRegion) ||
        headerRegion.State != MEM_COMMIT ||
        headerRegion.RegionSize < sizeof(IMAGE_NT_HEADERS) ||
        dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        static_cast<std::size_t>(dos->e_lfanew) > headerRegion.RegionSize - sizeof(IMAGE_NT_HEADERS))
        return nullptr;

    const auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<std::uint8_t*>(module) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return nullptr;

    const auto imageSize = static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage);
    const auto codeStart = static_cast<std::size_t>(nt->OptionalHeader.BaseOfCode);
    const auto codeSize = static_cast<std::size_t>(nt->OptionalHeader.SizeOfCode);
    if (!imageSize || codeStart >= imageSize || codeSize > imageSize - codeStart)
        return nullptr;

    auto* codeBegin = reinterpret_cast<std::uint8_t*>(module) + nt->OptionalHeader.BaseOfCode;
    auto* codeEnd = codeBegin + nt->OptionalHeader.SizeOfCode;

    using PatternByte = std::pair<std::uint8_t, bool>;
    std::vector<PatternByte> sequence;
    std::stringstream stream(byteSequence);
    std::string token;

    while (stream >> token)
    {
        if (token == "?" || token == "??")
        {
            sequence.emplace_back(0, true);
            continue;
        }

        if (token.size() != 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) ||
            !std::isxdigit(static_cast<unsigned char>(token[1])))
            return nullptr;

        sequence.emplace_back(static_cast<std::uint8_t>(std::strtoul(token.c_str(), nullptr, 16)), false);
    }

    if (sequence.empty())
        return nullptr;

    const auto result = std::search(codeBegin, codeEnd, sequence.begin(), sequence.end(), [](std::uint8_t byte, const PatternByte& patternByte)
    {
        return patternByte.second || byte == patternByte.first;
    });

    return result == codeEnd ? nullptr : result;
}

std::uint8_t* M::scan(const char* moduleName, const char* pattern)
{
    return FindPattern(moduleName, pattern ? pattern : "");
}

std::uint8_t* M::scan_absolute(const char* moduleName, const char* pattern, int preOffset, int postOffset)
{
    return GetAbsoluteAddress(FindPattern(moduleName, pattern ? pattern : ""), preOffset, postOffset);
}

namespace
{
    bool ParsePattern(const std::string& byteSequence, std::vector<std::pair<std::uint8_t, bool>>& out)
    {
        std::stringstream stream(byteSequence);
        std::string token;

        while (stream >> token)
        {
            if (token == "?" || token == "??")
            {
                out.emplace_back(0, true);
                continue;
            }

            if (token.size() != 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) ||
                !std::isxdigit(static_cast<unsigned char>(token[1])))
                return false;

            out.emplace_back(static_cast<std::uint8_t>(std::strtoul(token.c_str(), nullptr, 16)), false);
        }

        return !out.empty();
    }

    bool GetCodeBounds(const char* moduleName, std::uint8_t*& begin, std::uint8_t*& end)
    {
        begin = nullptr;
        end = nullptr;

        const HMODULE module = GetModuleHandleA(moduleName);
        if (!module)
            return false;

        const auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(module);
        MEMORY_BASIC_INFORMATION headerRegion{};
        if (VirtualQuery(module, &headerRegion, sizeof(headerRegion)) != sizeof(headerRegion) ||
            headerRegion.State != MEM_COMMIT ||
            headerRegion.RegionSize < sizeof(IMAGE_NT_HEADERS) ||
            dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
            static_cast<std::size_t>(dos->e_lfanew) > headerRegion.RegionSize - sizeof(IMAGE_NT_HEADERS))
            return false;

        const auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<std::uint8_t*>(module) + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return false;

        const auto imageSize = static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage);
        const auto codeStart = static_cast<std::size_t>(nt->OptionalHeader.BaseOfCode);
        const auto codeSize = static_cast<std::size_t>(nt->OptionalHeader.SizeOfCode);
        if (!imageSize || codeStart >= imageSize || codeSize > imageSize - codeStart)
            return false;

        begin = reinterpret_cast<std::uint8_t*>(module) + codeStart;
        end = begin + codeSize;
        return true;
    }
}

bool M::GetCodeRange(const char* moduleName, std::uint8_t*& begin, std::uint8_t*& end)
{
    return GetCodeBounds(moduleName, begin, end);
}

bool M::IsInCodeSection(const char* moduleName, const void* address)
{
    if (!address)
        return false;

    std::uint8_t* begin = nullptr;
    std::uint8_t* end = nullptr;
    if (!GetCodeBounds(moduleName, begin, end))
        return false;

    const auto* p = static_cast<const std::uint8_t*>(address);
    return p >= begin && p < end;
}

bool M::IsExecutableAddress(const void* address)
{
    if (!address)
        return false;

    MEMORY_BASIC_INFORMATION memoryInfo{};
    if (VirtualQuery(address, &memoryInfo, sizeof(memoryInfo)) != sizeof(memoryInfo))
        return false;

    if (memoryInfo.State != MEM_COMMIT)
        return false;

    constexpr DWORD executableProtection =
        PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

    return (memoryInfo.Protect & executableProtection) != 0;
}

std::size_t M::CountMatches(const char* moduleName, const std::string& byteSequence, std::size_t maxResults)
{
    std::uint8_t* begin = nullptr;
    std::uint8_t* end = nullptr;
    if (!GetCodeBounds(moduleName, begin, end))
        return 0;

    using PatternByte = std::pair<std::uint8_t, bool>;
    std::vector<PatternByte> sequence;
    if (!ParsePattern(byteSequence, sequence))
        return 0;

    std::size_t hits = 0;
    auto* cursor = begin;

    while (cursor < end && hits < maxResults)
    {
        auto* found = std::search(cursor, end, sequence.begin(), sequence.end(),
            [](std::uint8_t byte, const PatternByte& patternByte)
            {
                return patternByte.second || byte == patternByte.first;
            });

        if (found == end)
            break;

        ++hits;
        cursor = found + 1;
    }

    return hits;
}
