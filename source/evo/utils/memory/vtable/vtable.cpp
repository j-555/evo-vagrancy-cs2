#include "vtable.h"

#include "../patternscan/patternscan.h"

#include <Windows.h>
#include <cstdint>
#include <cstdio>

namespace VTable
{
    std::size_t CountSlotCallers(const char* moduleName, std::size_t slotIndex)
    {
        std::uint8_t* begin = nullptr;
        std::uint8_t* end = nullptr;
        if (!M::GetCodeRange(moduleName, begin, end) || !begin || !end || begin >= end)
            return 0;

        // disp32 for call [rax+disp] referencing slot N is N*8.
        const std::uint32_t want = static_cast<std::uint32_t>(slotIndex * 8u);
        std::size_t hits = 0;

        for (std::uint8_t* p = begin; p + 6 < end; ++p)
        {
            // FF 90 disp32 (call [rax+disp]) or FF 93 disp32 (call [rbx+disp]).
            if (p[0] != 0xFF || (p[1] != 0x90 && p[1] != 0x93))
                continue;
            std::uint32_t disp = 0;
            __try
            {
                disp = *reinterpret_cast<std::uint32_t*>(p + 2);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            if (disp == want)
                ++hits;
            if (hits >= 64)
                break;
        }
        return hits;
    }

    void LogSlotHealth()
    {
        struct Slot
        {
            const char* name;
            const char* module;
            std::size_t index;
        };
        const Slot slots[] = {
            { "skeleton:13", "client.dll", VTableIndex::kSkeletonGetSkeletonInstance },
            { "econ:10", "client.dll", VTableIndex::kEconEntityUpdateComposite },
            { "econ:110", "client.dll", VTableIndex::kEconEntityUpdateSkin },
            { "econ:195", "client.dll", VTableIndex::kEconEntityUpdateWeaponData },
            { "inventory:70", "client.dll", VTableIndex::kInventoryGetLocalInventory },
            { "src2client:128", "client.dll", VTableIndex::kSource2ClientGetEconItemSystemFallback },
        };

        for (const Slot& s : slots)
        {
            const std::size_t callers = CountSlotCallers(s.module, s.index);
            std::printf("[ evo ] vtable %-14s callers=%u %s\n",
                s.name, static_cast<unsigned>(callers),
                callers > 0 ? "OK" : "WARN(no xref, may have moved)");
        }
        std::fflush(stdout);
    }
}
