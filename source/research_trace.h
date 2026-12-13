#pragma once

#include <Windows.h>
#include <cstdint>
#include <cstdio>

// opt-in lab trace. Set EVO_RESEARCH_TRACE=1 in the launcher and target process
// environments. Capture OutputDebugStringA in the test harness. Events describe
// this component's actions; they do not imply that an anti-cheat observed them.
namespace ResearchTrace
{
    inline bool Enabled()
    {
        char value[2]{};
        return GetEnvironmentVariableA("EVO_RESEARCH_TRACE", value, sizeof(value)) == 1 &&
            value[0] == '1';
    }

    inline void Emit(const char* event, std::uintptr_t subject = 0, long status = 0)
    {
        if (!Enabled())
            return;

        char line[256]{};
        std::snprintf(line, sizeof(line), "EVO_TRACE|1|%lu|%lu|%llu|%s|0x%llx|%ld\n",
            GetCurrentProcessId(), GetCurrentThreadId(),
            static_cast<unsigned long long>(GetTickCount64()), event,
            static_cast<unsigned long long>(subject), status);
        OutputDebugStringA(line);
    }
}
