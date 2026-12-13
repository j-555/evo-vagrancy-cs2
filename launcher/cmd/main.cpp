// evo_cmd: console companion to evo_launcher.exe. same hijack staging,
// go-signal handshake and ready/failed events, but the progress that the
// gui paints on screen is printed here as plain lowercase lines, followed
// by a live tail of the %TEMP% logs the payload streams during init.

#include <Windows.h>
#include <TlHelp32.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../updater.h"
#include "../../source/evo/version/version.h"
#include "../../source/evo/version/build_seed.h"

namespace
{
    bool g_verbose = false;

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    void Print(const std::string& text)
    {
        std::printf("%s\n", text.c_str());
        std::fflush(stdout);
    }

    void PrintVerbose(const std::string& text)
    {
        if (g_verbose)
            Print(text);
    }

    // game process scan
    DWORD FindGameProcess()
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return 0;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        DWORD pid = 0;
        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szExeFile, L"cs2.exe") == 0)
                {
                    pid = entry.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return pid;
    }

    std::wstring ModuleDir()
    {
        std::vector<wchar_t> buffer(MAX_PATH);
        DWORD length = 0;
        for (;;)
        {
            length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length)
                return {};
            if (length < buffer.size())
                break;
            if (buffer.size() >= 32768)
                return {};
            buffer.resize(buffer.size() * 2);
        }
        std::wstring path(buffer.data(), length);
        const std::size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        return path.substr(0, slash + 1);
    }

    std::wstring DllPath() { return ModuleDir() + L"evo.dll"; }
    std::wstring ProxySourcePath() { return ModuleDir() + L"proxy\\winmm.dll"; }

    bool FileExists(const std::wstring& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    bool FilesIdentical(const std::wstring& a, const std::wstring& b)
    {
        std::string hashA, hashB;
        std::uint64_t sizeA = 0, sizeB = 0;
        return Updater::Sha256File(a, hashA, sizeA) &&
            Updater::Sha256File(b, hashB, sizeB) &&
            sizeA == sizeB && hashA == hashB;
    }

    // true when the staged file is our proxy: byte-identical to the current
    // build, or structurally ours from an older build (WinmmThunk_* exports).
    bool IsOurProxyFile(const std::wstring& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size{};
        bool ours = false;
        if (GetFileSizeEx(file, &size) && size.QuadPart > 0x1000 &&
            size.QuadPart < 8ull * 1024 * 1024)
        {
            std::vector<std::uint8_t> data(static_cast<std::size_t>(size.QuadPart));
            DWORD read = 0;
            if (ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) &&
                read == data.size() && data.size() > sizeof(IMAGE_DOS_HEADER))
            {
                const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(data.data());
                if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 &&
                    static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) <= data.size())
                {
                    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                        data.data() + dos->e_lfanew);
                    if (nt->Signature == IMAGE_NT_SIGNATURE &&
                        nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                        nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_EXPORT)
                    {
                        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
                        // thunk names live in .rdata; scan the export name table
                        // area for our marker instead of trusting RVAs. real
                        // winmm has no such names; ours has 180.
                        const std::string marker = "WinmmThunk_";
                        unsigned hits = 0;
                        for (std::size_t i = 0; i + marker.size() <= data.size(); ++i)
                        {
                            if (std::memcmp(data.data() + i, marker.data(), marker.size()) == 0)
                            {
                                ++hits;
                                i += marker.size();
                            }
                        }
                        ours = hits >= 100 && dir.VirtualAddress != 0;
                    }
                }
            }
        }
        CloseHandle(file);
        return ours;
    }

    void HijackState(const std::wstring& binDir, bool& stagedOurs, bool& stagedForeign)
    {
        stagedOurs = false;
        stagedForeign = false;
        const std::wstring staged = binDir + L"winmm.dll";
        const DWORD attributes = GetFileAttributesW(staged.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return; // nothing staged - clean
        const std::wstring source = ProxySourcePath();
        if ((!source.empty() && FilesIdentical(source, staged)) || IsOurProxyFile(staged))
            stagedOurs = true;
        else
            stagedForeign = true;
    }

    std::string StageHijack(const std::wstring& binDir)
    {
        const std::wstring source = ProxySourcePath();
        if (source.empty() || !FileExists(source))
            return "proxy missing. build evoproxy first.";
        if (!FileExists(DllPath()))
            return "evo.dll is missing. place it beside evo_cmd.exe.";
        const std::wstring staged = binDir + L"winmm.dll";
        bool ours = false, foreign = false;
        HijackState(binDir, ours, foreign);
        if (foreign)
        {
            // valve never ships winmm.dll here: anything in this slot is
            // third-party. remove it automatically and stage ours.
            PrintVerbose("foreign winmm.dll in the game dir - replacing it");
            SetFileAttributesW(staged.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(staged.c_str()))
                return "could not clear the game dir (windows error " +
                    std::to_string(GetLastError()) + "). close cs2 first - staged files are locked in use.";
            ours = false;
        }
        if (!ours || !FilesIdentical(source, staged))
        {
            if (ours)
                PrintVerbose("stale proxy build staged - replacing it");
            SetFileAttributesW(staged.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(staged.c_str());
            if (!CopyFileW(source.c_str(), staged.c_str(), FALSE))
                return "could not stage the hijack (windows error " +
                    std::to_string(GetLastError()) + "). close cs2 first - staged files are locked in use.";
            PrintVerbose("hijack staged");
        }
        else
        {
            PrintVerbose("hijack already staged");
        }
        // payload pointer for the proxy (utf-16 with bom; proxy reads unicode).
        // second line selects hiding: EVO_PROXY_NO_HIDE=1 in this process's
        // environment turns it off for this staging (startup-av bisection).
        const std::wstring cfg = binDir + L"evo_payload.cfg";
        const std::wstring payload = DllPath();
        FILE* file = nullptr;
        if (_wfopen_s(&file, cfg.c_str(), L"wb") || !file)
            return "could not write the payload pointer (windows error " +
                std::to_string(GetLastError()) + ").";
        wchar_t hideEnv[8]{};
        const bool hideOff = GetEnvironmentVariableW(L"EVO_PROXY_NO_HIDE",
            hideEnv, 8) > 0 && hideEnv[0] == L'1';
        const wchar_t* hideLine = hideOff ? L"hide=0\n" : L"hide=1\n";
        const unsigned char bom[2] = { 0xFF, 0xFE };
        const bool wrote = std::fwrite(bom, 1, 2, file) == 2 &&
            std::fwrite(payload.data(), sizeof(wchar_t), payload.size(), file) == payload.size() &&
            std::fwrite(L"\n", sizeof(wchar_t), 1, file) == 1 &&
            std::fwrite(hideLine, sizeof(wchar_t), wcslen(hideLine), file) == wcslen(hideLine);
        std::fclose(file);
        if (!wrote)
            return "could not write the payload pointer.";
        PrintVerbose("payload pointer written");
        return {};
    }

    std::wstring GameBinDirFromPid(DWORD pid)
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process)
            return {};
        wchar_t image[MAX_PATH]{};
        DWORD size = MAX_PATH;
        const bool ok = QueryFullProcessImageNameW(process, 0, image, &size) && size;
        CloseHandle(process);
        if (!ok)
            return {};
        std::wstring path(image, size);
        const std::size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        return path.substr(0, slash + 1);
    }

    std::wstring GameBinInLibrary(const std::wstring& steamRoot)
    {
        std::wstring dir = steamRoot;
        if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/')
            dir += L'\\';
        dir += L"steamapps\\common\\Counter-Strike Global Offensive\\game\\bin\\win64\\";
        return FileExists(dir + L"cs2.exe") ? dir : std::wstring{};
    }

    std::wstring DefaultGameBinDir()
    {
        wchar_t steam[MAX_PATH]{};
        DWORD size = sizeof(steam);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
            RRF_RT_REG_SZ, nullptr, steam, &size) != ERROR_SUCCESS || !steam[0])
            return {};
        const std::wstring root(steam);
        if (const std::wstring dir = GameBinInLibrary(root); !dir.empty())
            return dir;
        // cs2 may live in a secondary steam library: scan libraryfolders.vdf
        std::wstring vdfPath = root;
        if (!vdfPath.empty() && vdfPath.back() != L'\\' && vdfPath.back() != L'/')
            vdfPath += L'\\';
        const std::string vdf = Updater::ReadAllText(vdfPath + L"steamapps\\libraryfolders.vdf");
        std::size_t at = 0;
        while ((at = vdf.find("\"path\"", at)) != std::string::npos)
        {
            const std::size_t q1 = vdf.find('"', at + 6);
            const std::size_t q2 = q1 == std::string::npos ? q1 : vdf.find('"', q1 + 1);
            if (q2 == std::string::npos)
                break;
            std::string raw = vdf.substr(q1 + 1, q2 - q1 - 1);
            for (std::size_t i = 0; i + 1 < raw.size(); ++i)
                if (raw[i] == '\\' && raw[i + 1] == '\\')
                {
                    raw.erase(i, 1);
                    --i;
                }
            const std::wstring candidate(raw.begin(), raw.end());
            if (candidate != root)
                if (const std::wstring dir = GameBinInLibrary(candidate); !dir.empty())
                    return dir;
            at = q2 + 1;
        }
        return {};
    }

    std::uintptr_t FindRemoteModule(DWORD pid, const wchar_t* name)
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot == INVALID_HANDLE_VALUE)
            return 0;
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        std::uintptr_t base = 0;
        if (Module32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szModule, name) == 0)
                {
                    base = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return base;
    }

    std::wstring FindRemoteModulePath(DWORD pid, const wchar_t* name)
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot == INVALID_HANDLE_VALUE)
            return {};
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        std::wstring path;
        if (Module32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szModule, name) == 0)
                {
                    path = entry.szExePath;
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return path;
    }

    struct GameWindowSearch
    {
        DWORD pid = 0;
        bool found = false;
    };

    BOOL CALLBACK FindVisibleGameWindow(HWND window, LPARAM parameter)
    {
        auto* search = reinterpret_cast<GameWindowSearch*>(parameter);
        DWORD windowPid = 0;
        GetWindowThreadProcessId(window, &windowPid);
        if (windowPid != search->pid || !IsWindowVisible(window) || IsIconic(window) ||
            GetWindow(window, GW_OWNER))
            return TRUE;
        RECT clientRect{};
        if (GetClientRect(window, &clientRect) &&
            clientRect.right > clientRect.left && clientRect.bottom > clientRect.top)
        {
            search->found = true;
            return FALSE;
        }
        return TRUE;
    }

    bool IsGameReady(DWORD pid)
    {
        // a visible, initialized client window plus the engine and dx11
        // modules means the game can service evo's first present hook.
        const bool modulesReady = FindRemoteModule(pid, L"client.dll") != 0 &&
            FindRemoteModule(pid, L"engine2.dll") != 0 &&
            FindRemoteModule(pid, L"rendersystemdx11.dll") != 0;
        if (!modulesReady)
            return false;
        GameWindowSearch search{ pid, false };
        EnumWindows(FindVisibleGameWindow, reinterpret_cast<LPARAM>(&search));
        return search.found;
    }

    // build-id gate: fingerprint the game's client.dll (size + mtime) and
    // compare against known_builds.txt beside evo_cmd.exe. unknown builds
    // still inject (safe mode), but the user is told.
    std::string FingerprintFile(const std::wstring& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs))
            return {};
        const std::uint64_t size =
            (static_cast<std::uint64_t>(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
        const std::uint64_t mtime =
            (static_cast<std::uint64_t>(attrs.ftLastWriteTime.dwHighDateTime) << 32) |
            attrs.ftLastWriteTime.dwLowDateTime;
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "%llu.%llu",
            static_cast<unsigned long long>(size), static_cast<unsigned long long>(mtime));
        return buf;
    }

    bool IsKnownBuild(const std::string& fingerprint)
    {
        if (fingerprint.empty())
            return false;
        const std::wstring listPath = ModuleDir() + L"known_builds.txt";
        FILE* f = nullptr;
        if (_wfopen_s(&f, listPath.c_str(), L"r") != 0 || !f)
            return false; // no list yet => treat as unknown, warn once
        char line[128]{};
        bool known = false;
        while (fgets(line, sizeof(line), f))
        {
            std::string s(line);
            s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) { return c <= ' '; }), s.end());
            if (!s.empty() && s[0] != '#' && s == fingerprint)
            {
                known = true;
                break;
            }
        }
        fclose(f);
        return known;
    }

    ULONGLONG ProcessStartTime(DWORD pid)
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process)
            return 0;
        FILETIME created{}, exited{}, kernel{}, user{};
        const bool ok = GetProcessTimes(process, &created, &exited, &kernel, &user) != FALSE;
        CloseHandle(process);
        if (!ok)
            return 0;
        return (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    }

    ULONGLONG FileWriteTime(const std::wstring& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs))
            return 0;
        return (static_cast<ULONGLONG>(attrs.ftLastWriteTime.dwHighDateTime) << 32) |
            attrs.ftLastWriteTime.dwLowDateTime;
    }

    // live tail of a %TEMP% payload log; new complete lines are lowercased
    // and printed.
    struct LogTailer
    {
        std::wstring path;
        ULONGLONG offset = 0;
        std::string pending;
        bool open = false;

        void Reset()
        {
            pending.clear();
            offset = 0;
            open = false;
        }

        void Read(const std::string& skipMarker)
        {
            if (path.empty())
                return;
            if (!open)
            {
                WIN32_FILE_ATTRIBUTE_DATA attrs{};
                if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs))
                    return; // not created yet
                open = true;
                const ULONGLONG size =
                    (static_cast<ULONGLONG>(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
                offset = 0;
                // logs are truncated at each init run ("w" mode); if this
                // tailer attaches to an existing run, start from its start
                // marker instead of replaying a previous run's lines.
                if (size > 0 && !skipMarker.empty())
                {
                    FILE* file = nullptr;
                    if (_wfopen_s(&file, path.c_str(), L"rb") == 0 && file)
                    {
                        std::string head(4096, '\0');
                        const std::size_t got = std::fread(head.data(), 1, head.size(), file);
                        head.resize(got);
                        std::fclose(file);
                        const std::size_t marker = head.find(skipMarker);
                        if (marker != std::string::npos)
                        {
                            const std::size_t eol = head.find('\n', marker);
                            if (eol != std::string::npos)
                                offset = static_cast<ULONGLONG>(eol + 1);
                        }
                    }
                }
            }
            FILE* file = nullptr;
            if (_wfopen_s(&file, path.c_str(), L"rb") || !file)
                return;
            if (fseek(file, 0, SEEK_END) != 0)
            {
                std::fclose(file);
                return;
            }
            const long total = ftell(file);
            if (total < 0 || static_cast<ULONGLONG>(total) < offset)
            {
                // truncated by a new run: restart from the top
                offset = 0;
                pending.clear();
                if (fseek(file, 0, SEEK_SET) != 0)
                {
                    std::fclose(file);
                    return;
                }
            }
            else if (fseek(file, static_cast<long>(offset), SEEK_SET) != 0)
            {
                std::fclose(file);
                return;
            }
            std::string chunk(4096, '\0');
            std::size_t got;
            while ((got = std::fread(chunk.data(), 1, chunk.size(), file)) > 0)
            {
                pending += std::string(chunk.data(), got);
                for (;;)
                {
                    const std::size_t eol = pending.find('\n');
                    if (eol == std::string::npos)
                        break;
                    std::string line = pending.substr(0, eol);
                    pending.erase(0, eol + 1);
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();
                    while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
                        line.pop_back();
                    if (line.empty() || line == skipMarker)
                        continue;
                    Print(Lower(line));
                }
                offset += static_cast<ULONGLONG>(got);
            }
            std::fclose(file);
        }
    };

    std::wstring TempLogPath(const wchar_t* name)
    {
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
            return {};
        return std::wstring(temp, length) + name;
    }

    void TruncateTempLog(const wchar_t* name)
    {
        const std::wstring path = TempLogPath(name);
        if (path.empty())
            return;
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") == 0 && file)
            std::fclose(file);
    }

    void PrintLogPaths()
    {
        char temp[MAX_PATH]{};
        const DWORD length = GetTempPathA(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
        {
            Print("[ evo ] logs: %TEMP%\\evo_status.log %TEMP%\\evo_init.log %TEMP%\\evo_sigs.log %TEMP%\\evo_proxy.log");
            return;
        }
        Print(std::string("[ evo ] logs: ") + temp + "evo_status.log " + temp +
            "evo_init.log " + temp + "evo_sigs.log " + temp + "evo_proxy.log");
    }
}

    bool LaunchedByExplorer()
    {
        DWORD parent = 0;
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snap, &entry))
        {
            do
            {
                if (entry.th32ProcessID == GetCurrentProcessId())
                {
                    parent = entry.th32ParentProcessID;
                    break;
                }
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
        if (!parent)
            return false;
        const HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
        if (!proc)
            return false;
        wchar_t image[MAX_PATH]{};
        DWORD size = MAX_PATH;
        const bool ok = QueryFullProcessImageNameW(proc, 0, image, &size) != FALSE;
        CloseHandle(proc);
        if (!ok)
            return false;
        const std::wstring path(image, size);
        const std::size_t slash = path.find_last_of(L"\\/");
        const std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
        return _wcsicmp(name.c_str(), L"explorer.exe") == 0;
    }

    int Fail(int code)
    {
        if (LaunchedByExplorer())
        {
            Print("press enter to close.");
            std::getchar();
        }
        return code;
    }

int wmain(int argc, wchar_t** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (_wcsicmp(argv[i], L"--verbose") == 0)
            g_verbose = true;
        else
        {
            Print("usage: evo_cmd [--verbose]");
            return Fail(2);
        }
    }

    char banner[96]{};
    std::snprintf(banner, sizeof(banner), "evo_cmd %s (build %lu) seed %08llx",
        EVO_VERSION_STRING, static_cast<unsigned long>(BuildSeed::kBuildCount),
        static_cast<unsigned long long>(BuildSeed::kSeed & 0xFFFFFFFFull));
    Print(banner);

    // local manifest: report identity drift, never update from here.
    // the gui launcher owns the verify/restart/replace dance.
    const std::wstring manifestPath = ModuleDir() + L"evo-manifest.json";
    const std::wstring dllPath = DllPath();
    if (FileExists(manifestPath))
    {
        const std::string json = Updater::ReadAllText(manifestPath);
        const Updater::Manifest manifest = Updater::ParseManifest(json);
        if (manifest.ok)
            PrintVerbose("local manifest channel: " + Lower(manifest.channel) +
                " version: " + Lower(manifest.evo));
        std::string dllHash;
        std::uint64_t dllSize = 0;
        if (FileExists(dllPath) && Updater::Sha256File(dllPath, dllHash, dllSize))
        {
            bool match = false;
            for (const auto& file : manifest.files)
            {
                if (_stricmp(file.name.c_str(), "evo.dll") == 0)
                {
                    match = file.sha256 == dllHash && file.size == dllSize;
                    break;
                }
            }
            if (manifest.ok && !match)
                Print("warning: evo.dll does not match the local manifest - run evo_launcher.exe to update.");
        }
    }

    if (!FileExists(dllPath))
    {
        Print("evo.dll is missing. place evo_cmd.exe beside evo_launcher.exe and evo.dll.");
        return Fail(1);
    }

    // sync with an already-running game, or stage + launch
    DWORD pid = FindGameProcess();
    if (pid)
    {
        Print("game found (pid " + std::to_string(pid) + ")");
        const bool evoListed = FindRemoteModule(pid, L"evo.dll") != 0;
        const std::wstring binDir = GameBinDirFromPid(pid);
        bool stagedOurs = false, stagedForeign = false;
        HijackState(binDir, stagedOurs, stagedForeign);
        bool launchedAfterStage = false;
        if (stagedOurs)
        {
            const std::wstring staged = binDir + L"winmm.dll";
            const ULONGLONG stagedAt = FileWriteTime(staged);
            const ULONGLONG startedAt = ProcessStartTime(pid);
            launchedAfterStage = stagedAt && startedAt && startedAt >= stagedAt;
        }
        if (!evoListed && !launchedAfterStage)
        {
            Print("close cs2 first - the hijack loads at game launch.");
            return Fail(1);
        }
        PrintVerbose("syncing with the running game (pid " + std::to_string(pid) + ")");
    }
    else
    {
        const std::wstring binDir = DefaultGameBinDir();
        if (binDir.empty())
        {
            Print("could not locate the cs2 install. start cs2 once through steam first.");
            return Fail(1);
        }
        const std::string stageError = StageHijack(binDir);
        if (!stageError.empty())
        {
            Print(stageError);
            return Fail(1);
        }
        Print("starting counter-strike 2 through steam...");
        const HINSTANCE launchResult = ShellExecuteW(
            nullptr, L"open", L"steam://run/730", nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(launchResult) <= 32)
        {
            Print("could not start counter-strike 2 through steam.");
            return Fail(1);
        }
    }

    // wait for the game to reach a hookable state
    const ULONGLONG deadline = GetTickCount64() + 180000;
    bool reportedReady = false;
    while (GetTickCount64() < deadline)
    {
        pid = FindGameProcess();
        if (pid && IsGameReady(pid))
        {
            reportedReady = true;
            break;
        }
        Sleep(500);
    }
    if (!pid || !reportedReady)
    {
        Print(pid ? "cs2 did not reach the ready state in time."
            : "timed out waiting for cs2 to launch.");
        return Fail(1);
    }

    // build gate: warn on untested cs2 builds, still continue. the dll itself
    // degrades per-feature; this is the hold signal.
    const std::wstring clientPath = FindRemoteModulePath(pid, L"client.dll");
    const std::string fingerprint = FingerprintFile(clientPath);
    if (!fingerprint.empty() && !IsKnownBuild(fingerprint))
        Print("safe mode: untested cs2 build " + fingerprint);

    // same named events the gui launcher uses. the go-signal is created
    // signaled: a payload that starts late must see it immediately.
    const std::wstring readyName = L"Local\\evo_ready_" + std::to_wstring(pid);
    const std::wstring failedName = L"Local\\evo_failed_" + std::to_wstring(pid);
    const std::wstring goName = L"Local\\evo_go_" + std::to_wstring(pid);
    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, readyName.c_str());
    HANDLE failedEvent = CreateEventW(nullptr, TRUE, FALSE, failedName.c_str());
    HANDLE goEvent = CreateEventW(nullptr, TRUE, FALSE, goName.c_str());
    if (!readyEvent || !failedEvent || !goEvent)
    {
        if (readyEvent)
            CloseHandle(readyEvent);
        if (failedEvent)
            CloseHandle(failedEvent);
        if (goEvent)
            CloseHandle(goEvent);
        Print("could not monitor evo initialization (windows error " +
            std::to_string(GetLastError()) + ").");
        return Fail(1);
    }
    ResetEvent(readyEvent);
    ResetEvent(failedEvent);
    // normal mode tails only the compact status stream.
    LogTailer statusLog{ TempLogPath(L"evo_status.log") };
    LogTailer initLog{ TempLogPath(L"evo_init.log") };
    LogTailer sigLog{ TempLogPath(L"evo_sigs.log") };
    LogTailer proxyLog{ TempLogPath(L"evo_proxy.log") };
    // Clear any previous run before the payload receives its init signal.
    TruncateTempLog(L"evo_status.log");
    SetEvent(goEvent);
    PrintVerbose("go signal sent");

    const ULONGLONG hookDeadline = GetTickCount64() + 90000;
    std::string result;
    while (GetTickCount64() < hookDeadline)
    {
        statusLog.Read("");
        if (g_verbose)
        {
            initLog.Read("--- evo init start ---");
            sigLog.Read("--- evo sig resolve start ---");
            proxyLog.Read("--- evo proxy start ---");
        }
        if (WaitForSingleObject(readyEvent, 0) == WAIT_OBJECT_0)
        {
            result = "ready";
            break;
        }
        if (WaitForSingleObject(failedEvent, 0) == WAIT_OBJECT_0)
        {
            result = "failed";
            break;
        }
        Sleep(250);
    }
    statusLog.Read("");
    if (g_verbose)
    {
        initLog.Read("--- evo init start ---");
        sigLog.Read("--- evo sig resolve start ---");
        proxyLog.Read("--- evo proxy start ---");
    }
    CloseHandle(readyEvent);
    CloseHandle(failedEvent);
    CloseHandle(goEvent);
    if (result.empty())
        result = "timeout";

    if (result != "ready")
    {
        Print("[ evo ] init failed");
        PrintLogPaths();
        return Fail(1);
    }

    Print("[ evo ] ready");

    // Stay attached after success so late status lines remain visible.
    if (g_verbose)
        Print("tailing detailed logs - ctrl+c to detach");
    for (;;)
    {
        if (!FindGameProcess())
        {
            Print("cs2 closed");
            return 0;
        }
        statusLog.Read("");
        if (g_verbose)
        {
            initLog.Read("--- evo init start ---");
            sigLog.Read("--- evo sig resolve start ---");
            proxyLog.Read("--- evo proxy start ---");
        }
        Sleep(250);
    }
}
