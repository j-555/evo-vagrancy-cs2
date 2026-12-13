#pragma once

// anchor discovery helpers (A1 milestone).
//
// string -> LEA xref -> function-start walker. Bounded by design: every scan
// takes a max budget and bails with 0 results instead of walking all of .text.
// all helpers are header-inline so no .vcxproj change is needed. No C++
// objects with destructors are held across __try (C2712): callers keep
// std::string/vector locals outside the SEH probe.

#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace Anchors
{
    inline constexpr std::size_t kMaxStringHits = 8;
    inline constexpr std::size_t kMaxXrefs = 32;
    inline constexpr std::size_t kMaxWalkBack = 0x400;
    inline constexpr std::size_t kMaxCandidates = 16;

    // module section range (raw bytes, no copy).
    struct SectionRange
    {
        const std::uint8_t* begin = nullptr;
        const std::uint8_t* end = nullptr;
    };

    // find PE section bytes by name (e.g. ".text", ".rdata"). Returns false
    // when the module/section is absent. POD-only, no exceptions.
    inline bool FindSection(const char* moduleName, const char* sectionName,
        const std::uint8_t*& outBegin, const std::uint8_t*& outEnd)
    {
        outBegin = nullptr;
        outEnd = nullptr;
        if (!moduleName || !sectionName)
            return false;
        HMODULE mod = GetModuleHandleA(moduleName);
        if (!mod)
            return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            reinterpret_cast<const std::uint8_t*>(mod) + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return false;
        const auto* sect = IMAGE_FIRST_SECTION(nt);
        const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(mod);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            char name[9]{};
            for (int k = 0; k < 8; ++k)
                name[k] = static_cast<char>(sect[i].Name[k]);
            bool match = true;
            for (int k = 0; sectionName[k] != '\0'; ++k)
            {
                if (name[k] != sectionName[k])
                {
                    match = false;
                    break;
                }
            }
            if (!match)
                continue;
            const std::uint32_t vsize = sect[i].Misc.VirtualSize;
            const std::uint32_t size = vsize ? vsize : sect[i].SizeOfRawData;
            if (!size)
                continue;
            outBegin = base + sect[i].VirtualAddress;
            outEnd = outBegin + size;
            return true;
        }
        return false;
    }

    // raw memmem over [begin, end). Returns up to maxOut hits. POD scan.
    inline std::size_t FindBytes(const std::uint8_t* begin, const std::uint8_t* end,
        const char* needle, std::size_t needleLen,
        const std::uint8_t** out, std::size_t maxOut)
    {
        if (!begin || !end || begin >= end || !needle || !needleLen || !out || !maxOut)
            return 0;
        std::size_t found = 0;
        const std::uint8_t* cursor = begin;
        while (cursor + needleLen <= end && found < maxOut)
        {
            bool eq = true;
            for (std::size_t k = 0; k < needleLen; ++k)
            {
                if (cursor[k] != static_cast<std::uint8_t>(needle[k]))
                {
                    eq = false;
                    break;
                }
            }
            if (eq)
            {
                out[found++] = cursor;
                cursor += needleLen ? needleLen : 1;
            }
            else
            {
                ++cursor;
            }
            // hard budget: never walk more than 64MB per needle.
            if (static_cast<std::size_t>(cursor - begin) > 64u * 1024u * 1024u)
                break;
        }
        return found;
    }

    // scan .text for `LEA reg, [RIP+disp32]` whose target == want, i.e.
    // 48 8D /XX disp32 with ModRM.mod == 00 && r/m == 101. Collects the LEA
    // instruction addresses (up to maxOut, bounded walk).
    inline std::size_t CollectLeaXrefs(const std::uint8_t* codeBegin, const std::uint8_t* codeEnd,
        const std::uint8_t* want, std::uint8_t** out, std::size_t maxOut)
    {
        if (!codeBegin || !codeEnd || codeBegin >= codeEnd || !want || !out || !maxOut)
            return 0;
        std::size_t found = 0;
        for (const std::uint8_t* p = codeBegin; p + 7 <= codeEnd && found < maxOut; ++p)
        {
            if (p[0] != 0x48 || p[1] != 0x8D)
                continue;
            const std::uint8_t modrm = p[2];
            if ((modrm & 0xC7) != 0x05) // mod==00, r/m==101 (RIP-relative)
                continue;
            std::int32_t disp = 0;
            // POD copy only; the .text range is already validated committed.
            disp = static_cast<std::int32_t>(p[3] | (p[4] << 8) | (p[5] << 16) | (p[6] << 24));
            const std::uint8_t* target = p + 7 + disp;
            if (target == want)
                out[found++] = const_cast<std::uint8_t*>(p);
        }
        return found;
    }

    // walk back from an xref to the enclosing function start: scan back up to
    // kMaxWalkBack for INT3 padding followed by a plausible prologue.
    // returns the candidate start or nullptr. Heuristic only - the validator
    // decides acceptance, never this helper.
    inline std::uint8_t* WalkBackToFunctionStart(std::uint8_t* xref)
    {
        if (!xref)
            return nullptr;
        std::uint8_t* lo = xref - kMaxWalkBack;
        if (lo > xref) // underflow guard
            lo = xref;
        for (std::uint8_t* p = xref; p > lo; --p)
        {
            // require CC padding immediately before a prologue.
            if (p[-1] != 0xCC)
                continue;
            const bool prologue40_53 = (p[0] == 0x40 && p[1] == 0x53);
            const bool prologue48_89 = (p[0] == 0x48 && p[1] == 0x89);
            const bool prologue48_83 = (p[0] == 0x48 && p[1] == 0x83);
            const bool prologue4C_89 = (p[0] == 0x4C && p[1] == 0x89);
            const bool prologue55 = (p[0] == 0x55);
            if (prologue40_53 || prologue48_89 || prologue48_83 || prologue4C_89 || prologue55)
                return p;
        }
        return nullptr;
    }
}
