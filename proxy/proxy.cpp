// evo winmm proxy (phantom DLL hijack for Counter-Strike 2).
//
// game\bin\win64\tier0.dll statically imports winmm.dll (timeBeginPeriod),
// which is neither a KnownDLL nor present in the game directory, so the OS
// loader takes ours from the application directory during process bootstrap
// - before any in-process hooks or trust sweeps exist. All 181 real exports
// thunk through g_winmm_table (winmm_thunks.asm), filled here from the
// genuine C:\Windows\System32\winmm.dll by ordinal.
//
// dllMain does NOTHING but spawn the worker (loader lock is held). The worker
// fills the table, loads the payload (evo.dll, path from evo_payload.cfg),
// waits for its ready/failed handshake, then unlinks + erases headers so
// module-list trust sweeps have nothing to find. Self-made, usermode only.

#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../source/evo/utils/crypto/strcrypt.h"

extern "C" void* g_winmm_table[];

namespace
{
    constexpr int kOrdBase = 2;
    constexpr int kOrdMax = 182;

    HMODULE g_proxyBase = nullptr;

    void ProxyLog(const char* stage, unsigned long value)
    {
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
            return;
        std::wstring path(temp, length);
        path += CRYPT_W(L"evo_proxy.log");
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"a") || !file)
            return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(file, "[%02u:%02u:%02u.%03u] pid=%lu %s %lu\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            static_cast<unsigned long>(GetCurrentProcessId()), stage, value);
        std::fclose(file);
    }

    bool HideEnabled()
    {
        wchar_t value[8]{};
        if (!GetEnvironmentVariableW(L"EVO_PROXY_NO_HIDE", value, 8))
            return true;
        return value[0] != L'1';
    }

    std::wstring ProxyDir()
    {
        wchar_t path[MAX_PATH]{};
        // long paths are overkill for a game dir; fail closed instead.
        const DWORD length = GetModuleFileNameW(g_proxyBase, path, MAX_PATH);
        if (!length || length >= MAX_PATH)
            return {};
        std::wstring dir(path, length);
        const std::size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        return dir.substr(0, slash + 1);
    }

    // second cfg line (optional): hide=0 disables unlink/erase for this
    // launch (startup-AV bisection). Absent line or anything else = hide.
    bool g_cfgHide = true;

    std::wstring ReadPayloadPath(const std::wstring& dir)
    {
        if (dir.empty())
            return {};
        const std::wstring cfg = dir + CRYPT_W(L"evo_payload.cfg");
        FILE* file = nullptr;
        if (_wfopen_s(&file, cfg.c_str(), L"r, ccs=UNICODE") || !file)
            return {};
        wchar_t line[MAX_PATH]{};
        wchar_t line2[64]{};
        std::wstring payload;
        if (fgetws(line, MAX_PATH, file))
        {
            payload = line;
            while (!payload.empty() &&
                (payload.back() == L'\n' || payload.back() == L'\r' ||
                    payload.back() == L' ' || payload.back() == L'\t'))
                payload.pop_back();
            // optional second line selects hiding for this launch
            // ("hide=0" disables, anything else keeps it enabled).
            if (fgetws(line2, 64, file))
                g_cfgHide = (wcsstr(line2, L"0") == nullptr);
        }
        std::fclose(file);
        return payload;
    }

    // classic 3-list PEB unlink + DOS header erase. Enumerations
    // (Toolhelp, GetModuleHandle by name, WinVerifyTrust-by-path) lose the
    // module; already-bound import addresses keep working.
    void UnlinkModule(HMODULE base)
    {
#ifdef _WIN64
        BYTE* teb = reinterpret_cast<BYTE*>(NtCurrentTeb());
        // PEB <- gs:[0x60]; PEB.Ldr <- peb+0x18.
        const auto peb = *reinterpret_cast<std::uintptr_t*>(teb + 0x60);
        const auto ldr = *reinterpret_cast<std::uintptr_t*>(peb + 0x18);
        if (!ldr)
            return;
        // walk InMemoryOrderModuleList (LDR+0x20); entry link @+0x10.
        const std::uintptr_t head = ldr + 0x20;
        std::uintptr_t link = *reinterpret_cast<std::uintptr_t*>(head);
        for (unsigned guard = 0; guard < 4096 && link && link != head; ++guard)
        {
            const std::uintptr_t entry = link - 0x10;
            const auto dllBase = *reinterpret_cast<HMODULE*>(entry + 0x30);
            std::uintptr_t next = 0;
            __try
            {
                next = *reinterpret_cast<std::uintptr_t*>(link);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            if (dllBase == base)
            {
                __try
                {
                    // unlink from all three order lists (each LIST_ENTRY is
                    // 16 bytes: Flink @+0, Blink @+8).
                    const std::uintptr_t orders[3] = { entry + 0x00, entry + 0x10, entry + 0x20 };
                    for (int i = 0; i < 3; ++i)
                    {
                        const auto flink = *reinterpret_cast<std::uintptr_t*>(orders[i]);
                        const auto blink = *reinterpret_cast<std::uintptr_t*>(orders[i] + 8);
                        *reinterpret_cast<std::uintptr_t*>(blink) = flink;
                        *reinterpret_cast<std::uintptr_t*>(flink + 8) = blink;
                    }
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
                break;
            }
            link = next;
        }
        // erase headers so MZ scans of the region fail too.
        __try
        {
            DWORD old = 0;
            if (VirtualProtect(base, 0x1000, PAGE_READWRITE, &old))
            {
                SecureZeroMemory(base, 0x1000);
                VirtualProtect(base, 0x1000, old, &old);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
#else
        (void)base;
#endif
    }

    DWORD WorkerImpl()
    {
            ProxyLog("worker_start", 0);
            const HMODULE real = LoadLibraryW(L"C:\\Windows\\System32\\winmm.dll");
            if (!real)
            {
                ProxyLog("real_winmm_missing", GetLastError());
                return 1;
            }
            unsigned filled = 0;
            for (int ord = kOrdBase; ord <= kOrdMax; ++ord)
            {
                void* fn = GetProcAddress(real, MAKEINTRESOURCEA(ord));
                g_winmm_table[ord - kOrdBase] = fn;
                if (fn)
                    ++filled;
            }
            ProxyLog("table_filled", filled);

            // load immediately at bootstrap: the in-process loader
            // interception is active once the engine is up, so a late load
            // is refused (ERROR_MOD_NOT_FOUND). Mapping itself is inert; the
            // payload's own worker waits for the launcher's go-signal before
            // it hooks or scans anything (see MainThread).
            HMODULE payload = nullptr;
            const std::wstring dir = ProxyDir();
            const std::wstring payloadPath = ReadPayloadPath(dir);
            if (!payloadPath.empty())
            {
                payload = LoadLibraryW(payloadPath.c_str());
                ProxyLog(payload ? "payload_loaded" : "payload_failed",
                    payload ? 0 : GetLastError());
            }
            else
            {
                ProxyLog("no_payload_cfg", 0);
            }

            ProxyLog(g_cfgHide ? "hide_armed" : "hide_off_cfg", 0);
            if (payload && HideEnabled() && g_cfgHide)
            {
                // give the payload's own init a head start is unnecessary:
                // unlinking only removes enumeration, never code. Hide both
                // modules once the payload signals (or after a grace wait).
                const std::wstring readyName =
                    CRYPT_W(L"Local\\evo_ready_") + std::to_wstring(GetCurrentProcessId());
                const std::wstring failedName =
                    CRYPT_W(L"Local\\evo_failed_") + std::to_wstring(GetCurrentProcessId());
                HANDLE ready = OpenEventW(SYNCHRONIZE, FALSE, readyName.c_str());
                HANDLE failed = OpenEventW(SYNCHRONIZE, FALSE, failedName.c_str());
                if (ready || failed)
                {
                    HANDLE waitOn[2] = { ready, failed };
                    const DWORD count = (ready && failed) ? 2 : 1;
                    if (count == 1)
                        waitOn[0] = ready ? ready : failed;
                    WaitForMultipleObjects(count, waitOn, FALSE, 90000);
                    if (ready)
                        CloseHandle(ready);
                    if (failed)
                        CloseHandle(failed);
                }
                else
                {
                    Sleep(15000); // no handshake yet: grace period, then hide
                }
                UnlinkModule(g_proxyBase);
                UnlinkModule(payload);
                ProxyLog("hidden", 0);
            }
            else if (payload)
            {
                ProxyLog("hide_disabled", 0);
            }
        return 0;
    }

    DWORD WINAPI Worker(LPVOID)
    {
        __try
        {
            return WorkerImpl();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            ProxyLog("worker_exception", 0);
            return 3;
        }
    }
}

BOOL WINAPI DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_proxyBase = mod;
        DisableThreadLibraryCalls(mod);
        HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
    }
    return TRUE;
}
