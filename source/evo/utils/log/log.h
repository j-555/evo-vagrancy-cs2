#pragma once

#include <cstdio>
#include <cstdarg>
#include <string>
#include <Windows.h>

// append-only temp-dir logging shared by every evo log file. One open/write/close
// per call: no shared handle state, no lock needed, and a crashed writer can't
// leave a truncated file behind. Filenames go through CRYPT() at the call site.
namespace EvoLog
{
    // %TEMP%\<name> as a narrow string; empty on failure.
    inline std::string TempPath(const char* name)
    {
        char temp[MAX_PATH]{};
        if (!GetTempPathA(MAX_PATH, temp))
            return {};
        char path[MAX_PATH * 2]{};
        if (sprintf_s(path, "%s%s", temp, name) < 0)
            return {};
        return path;
    }

    // truncate %TEMP%\<name> for a fresh run.
    inline void Truncate(const char* name)
    {
        const std::string path = TempPath(name);
        if (path.empty())
            return;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "w") == 0 && f)
            std::fclose(f);
    }

    // "[ tag ] message" - the compact console stream. no timestamp.
    inline void Tagged(const char* name, const char* tag, const char* fmt, ...)
    {
        const std::string path = TempPath(name);
        if (path.empty())
            return;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "a") != 0 || !f)
            return;
        std::fprintf(f, "[ %s ] ", tag ? tag : "evo");
        va_list args;
        va_start(args, fmt);
        std::vfprintf(f, fmt, args);
        va_end(args);
        std::fputc('\n', f);
        std::fclose(f);
    }

    // one raw line to %TEMP%\<name>; a trailing newline is added.
    inline void File(const char* name, const char* fmt, ...)
    {
        const std::string path = TempPath(name);
        if (path.empty())
            return;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "a") != 0 || !f)
            return;
        va_list args;
        va_start(args, fmt);
        std::vfprintf(f, fmt, args);
        va_end(args);
        std::fputc('\n', f);
        std::fclose(f);
    }

    // "[HH:MM:SS] <line>" - the evo_init.log stage format the launcher parses.
    inline void FileStamp(const char* name, const char* fmt, ...)
    {
        const std::string path = TempPath(name);
        if (path.empty())
            return;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "a") != 0 || !f)
            return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(f, "[%02u:%02u:%02u] ", st.wHour, st.wMinute, st.wSecond);
        va_list args;
        va_start(args, fmt);
        std::vfprintf(f, fmt, args);
        va_end(args);
        std::fputc('\n', f);
        std::fclose(f);
    }
}
