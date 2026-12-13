#include <Windows.h>
#include <windowsx.h>
#include <TlHelp32.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "../source/evo/menu/menu.h"
#include "../source/research_trace.h"
#include "evo/version/version.h"
#include "evo/version/build_seed.h"
#include "evo/utils/crypto/strcrypt.h"
#include "updater.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// real build identity for the information panel (version truth + per-build
// seed/counter). The loader is rebuilt alongside the payload so these match.
static std::string BuildSeedHexShort()
{
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%08llX",
        static_cast<unsigned long long>(BuildSeed::kSeed & 0xFFFFFFFFull));
    return buf;
}
static std::string BuildVersionLong()
{
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%s (build %lu)", EVO_VERSION_STRING,
        static_cast<unsigned long>(BuildSeed::kBuildCount));
    return buf;
}

namespace
{
    constexpr int kWidth = 600;
    constexpr int kHeight = 420;
    // canonical release identifier ("1.4.0+1"); see source/evo/version/version.h
    // and version.json. Windows FILEVERSION stays numeric in version.rc.

    enum class GameChannel { Live, Beta };

    HWND g_window = nullptr;
    ID3D11Device* g_device = nullptr;
    ID3D11DeviceContext* g_context = nullptr;
    IDXGISwapChain* g_swapChain = nullptr;
    ID3D11RenderTargetView* g_renderTarget = nullptr;
    ID3D11ShaderResourceView* g_gameIconTexture = nullptr;

    struct AppState
    {
        GameChannel selectedChannel = GameChannel::Beta;
        std::string notice;
        std::atomic<bool> busy{ false };
        std::atomic<bool> cancelInitialization{ false };
        std::mutex resultMutex;
        std::thread worker;
        DWORD gamePid = 0;
        double nextProcessScan = 0.0;
        std::string updateStatus;
        std::string updateVersion;
        bool updateStaged = false;
        bool exeStaged = false;
        bool restartRequired = false;
        bool updateAvailable = false;
        double nextUpdateScan = 0.0;
    } g_app;
    std::mutex g_loaderLogMutex;

    void CreateRenderTarget()
    {
        ID3D11Texture2D* backBuffer = nullptr;
        if (SUCCEEDED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
        {
            g_device->CreateRenderTargetView(backBuffer, nullptr, &g_renderTarget);
            backBuffer->Release();
        }
    }

    void CleanupRenderTarget()
    {
        if (g_renderTarget)
        {
            g_renderTarget->Release();
            g_renderTarget = nullptr;
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam))
            return TRUE;

        switch (message)
        {
        case WM_NCHITTEST:
        {
            const LRESULT hit = DefWindowProcW(window, message, wParam, lParam);
            if (hit != HTCLIENT)
                return hit;
            POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(window, &point);
            if (point.y < 78 && point.x < kWidth - 76)
                return HTCAPTION;
            return HTCLIENT;
        }
        case WM_SIZE:
            if (g_device && g_swapChain && wParam != SIZE_MINIMIZED)
            {
                CleanupRenderTarget();
                g_swapChain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
                CreateRenderTarget();
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    bool CreateDevice(HWND window)
    {
        DXGI_SWAP_CHAIN_DESC description{};
        description.BufferCount = 2;
        description.BufferDesc.Width = kWidth;
        description.BufferDesc.Height = kHeight;
        description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.OutputWindow = window;
        description.SampleDesc.Count = 1;
        description.Windowed = TRUE;
        description.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
        D3D_FEATURE_LEVEL level{};
        const HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            levels, 2, D3D11_SDK_VERSION, &description, &g_swapChain, &g_device, &level, &g_context);
        if (FAILED(result))
            return false;
        CreateRenderTarget();
        return g_renderTarget != nullptr;
    }

    bool LoadGameIcon()
    {
        const HMODULE module = GetModuleHandleW(nullptr);
        const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(101), RT_RCDATA);
        if (!resource)
            return false;
        const HGLOBAL loaded = LoadResource(module, resource);
        const DWORD size = SizeofResource(module, resource);
        auto* bytes = static_cast<BYTE*>(LockResource(loaded));
        if (!bytes || !size)
            return false;

        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(bytes, size)) ||
            FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) ||
            FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return false;

        UINT width = 0, height = 0;
        if (FAILED(converter->GetSize(&width, &height)) || !width || !height)
            return false;
        std::vector<BYTE> pixels(static_cast<std::size_t>(width) * height * 4);
        if (FAILED(converter->CopyPixels(nullptr, width * 4,
            static_cast<UINT>(pixels.size()), pixels.data())))
            return false;
        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{};
        initial.pSysMem = pixels.data();
        initial.SysMemPitch = width * 4;
        ComPtr<ID3D11Texture2D> texture;
        return SUCCEEDED(g_device->CreateTexture2D(&description, &initial, &texture)) &&
            SUCCEEDED(g_device->CreateShaderResourceView(texture.Get(), nullptr, &g_gameIconTexture));
    }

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

    std::wstring DllPath()
    {
        // getModuleFileNameW returns the buffer size when the path is truncated.
        // never construct an injection path from a partial launcher path.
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
        return path.substr(0, slash + 1) + L"evo.dll";
    }

    bool DllExists()
    {
        const std::wstring path = DllPath();
        if (path.empty())
            return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    enum class RemoteModuleState { Loaded, NotLoaded, QueryFailed };

    struct RemoteModuleCheck
    {
        RemoteModuleState state = RemoteModuleState::QueryFailed;
        DWORD error = ERROR_SUCCESS;
    };

    bool SameFile(const std::wstring& left, const std::wstring& right)
    {
        if (left.empty() || right.empty())
            return false;
        if (_wcsicmp(left.c_str(), right.c_str()) == 0)
            return true;

        // Module32First may report a different spelling when Windows loaded
        // the same image through a junction, a device path, or an 8.3 name.
        // compare the underlying file identity before calling it a mismatch.
        const auto identity = [](const std::wstring& path, BY_HANDLE_FILE_INFORMATION& info)
        {
            HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return false;
            const bool ok = GetFileInformationByHandle(file, &info) != FALSE;
            CloseHandle(file);
            return ok;
        };
        BY_HANDLE_FILE_INFORMATION a{}, b{};
        return identity(left, a) && identity(right, b) &&
            a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
            a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
    }

    RemoteModuleCheck CheckRemoteModule(DWORD pid, const std::wstring& path)
    {
        // the module list can change while CS2 loads an image. Windows documents
        // ERROR_BAD_LENGTH for this snapshot API; retry that transient case
        // instead of interpreting one failed snapshot as proof that evo.dll is
        // absent. Callers distinguish a query failure from a negative result.
        constexpr unsigned kSnapshotAttempts = 8;
        for (unsigned attempt = 0; attempt < kSnapshotAttempts; ++attempt)
        {
            const HANDLE snapshot = CreateToolhelp32Snapshot(
                TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
            if (snapshot == INVALID_HANDLE_VALUE)
            {
                const DWORD error = GetLastError();
                if (error == ERROR_BAD_LENGTH && attempt + 1 < kSnapshotAttempts)
                {
                    Sleep(1);
                    continue;
                }
                return { RemoteModuleState::QueryFailed, error };
            }

            MODULEENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            bool loaded = false;
            SetLastError(ERROR_SUCCESS);
            if (Module32FirstW(snapshot, &entry))
            {
                do
                {
                    if (_wcsicmp(entry.szModule, L"evo.dll") == 0 &&
                        SameFile(entry.szExePath, path))
                    {
                        loaded = true;
                        break;
                    }
                    SetLastError(ERROR_SUCCESS);
                } while (Module32NextW(snapshot, &entry));
            }
            const DWORD enumerationError = loaded ? ERROR_SUCCESS : GetLastError();
            CloseHandle(snapshot);

            if (loaded)
                return { RemoteModuleState::Loaded, ERROR_SUCCESS };
            if (enumerationError == ERROR_BAD_LENGTH && attempt + 1 < kSnapshotAttempts)
            {
                Sleep(1);
                continue;
            }
            if (enumerationError != ERROR_SUCCESS && enumerationError != ERROR_NO_MORE_FILES)
                return { RemoteModuleState::QueryFailed, enumerationError };
            return { RemoteModuleState::NotLoaded, ERROR_SUCCESS };
        }
        return { RemoteModuleState::QueryFailed, ERROR_BAD_LENGTH };
    }

    void LogLoaderCheck(const char* event, DWORD pid, std::uintptr_t base,
        DWORD state, DWORD detail, std::uintptr_t allocationBase = 0)
    {
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
            return;
        std::wstring path(temp, length);
        path += CRYPT_W(L"evo_launcher_load.log");
        std::lock_guard guard(g_loaderLogMutex);
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"a") || !file)
            return;
        std::fprintf(file, "%llu pid=%lu %s base=0x%llx state=%lu detail=%lu allocation=0x%llx\n",
            static_cast<unsigned long long>(GetTickCount64()), pid, event,
            static_cast<unsigned long long>(base), state, detail,
            static_cast<unsigned long long>(allocationBase));
        std::fclose(file);
    }

    // attachable debug log: one human-readable file per machine that records
    // every loader decision with the GetLastError captured at that instant.
    // path is surfaced in failure notices so users can attach it directly.
    std::wstring DebugLogPath()
    {
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
            return {};
        return std::wstring(temp, length) + CRYPT_W(L"evo_debug.log");
    }

    void WriteDebugLine(DWORD pid, const char* stage, const std::string& detail)
    {
        const std::wstring logPath = DebugLogPath();
        if (logPath.empty() || !stage)
            return;
        std::lock_guard guard(g_loaderLogMutex);
        FILE* file = nullptr;
        if (_wfopen_s(&file, logPath.c_str(), L"a") || !file)
            return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(file, "[%02u:%02u:%02u.%03u] pid=%lu %s %s\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            static_cast<unsigned long>(pid), stage, detail.c_str());
        std::fclose(file);
    }

    // thread-borrowing strategies (single APC, hijack) execute loader code on
    // a thread the game owns. After the crash report these stay OFF unless the
    // user explicitly opts in with EVO_LOADER_AGGRESSIVE=1. Direct/Nt create a
    // dedicated loader thread (same as the legacy path, minus the RWX stub)
    // and are safe to always try.

    void LogLoaderPath(DWORD pid, const std::wstring& dllPath)
    {
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            dllPath.data(), static_cast<int>(dllPath.size()), nullptr, 0, nullptr, nullptr);
        if (bytes <= 0)
            return;
        std::string utf8(static_cast<std::size_t>(bytes), '\0');
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, dllPath.data(),
            static_cast<int>(dllPath.size()), utf8.data(), bytes, nullptr, nullptr))
            return;
        wchar_t temp[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH)
            return;
        std::wstring logPath(temp, length);
        logPath += CRYPT_W(L"evo_launcher_load.log");
        std::lock_guard guard(g_loaderLogMutex);
        FILE* file = nullptr;
        if (_wfopen_s(&file, logPath.c_str(), L"a") || !file)
            return;
        std::fprintf(file, "%llu pid=%lu dll_path_utf8=%s\n",
            static_cast<unsigned long long>(GetTickCount64()), pid, utf8.c_str());
        std::fclose(file);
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

    // build-ID gate: fingerprint the game's client.dll (size + mtime) and
    // compare against known_builds.txt beside the launcher. Unknown builds
    // still inject (safe mode: DLL degrades per-feature), but the user is
    // told instead of silently running blind. Mirrors the "hold" flag idea
    // without needing a server.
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
        snprintf(buf, sizeof(buf), "%llu.%llu",
            static_cast<unsigned long long>(size), static_cast<unsigned long long>(mtime));
        return buf;
    }

    bool IsKnownBuild(const std::string& fingerprint)
    {
        if (fingerprint.empty())
            return false;
        wchar_t dir[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr, dir, MAX_PATH))
            return false;
        std::wstring path(dir);
        const std::size_t slash = path.find_last_of(L"\\/");
        const std::wstring listPath = (slash == std::wstring::npos ? L"known_builds.txt"
            : path.substr(0, slash + 1) + L"known_builds.txt");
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

    // --- Local-manifest updater (v1: evo.dll only, prompted, no network). ---
    // validation order: parse -> schema==1 -> channel match -> filename
    // allowlist -> path in launcher dir -> sizes sane -> hashes. SHA-256 is
    // authoritative for artifact identity; version is display/ordering.

    std::wstring UpdateManifestPath()
    {
        return Updater::DirOfModule() + L"evo-manifest.json";
    }

    const char* SelectedChannelName()
    {
        return g_app.selectedChannel == GameChannel::Live ? "live" : "beta";
    }

    bool VerifyFileAgainstManifest(const std::wstring& path, const Updater::ManifestFile& want)
    {
        if (!Updater::IsAllowedStageName(want.name) && !Updater::IsAllowedExeName(want.name))
            return false;
        if (want.sha256.size() != 64 || !want.size || want.size > Updater::kMaxSaneFileBytes)
            return false;
        std::string hex;
        std::uint64_t size = 0;
        if (!Updater::Sha256File(path, hex, size))
            return false;
        return size == want.size && hex == want.sha256;
    }

    struct UpdateCheck
    {
        std::string status;
        std::string version;
        bool staged = false;
        bool exeStaged = false;
        bool restartRequired = false;
        // true when any covered file differs from the manifest (staged or not).
        // the hold rule: Initialize stays disabled until the update is applied.
        bool available = false;
    };

    // never performs work inside the injection worker; called from the UI
    // thread (throttled) and once at startup for the staged swap.
    UpdateCheck CheckForUpdate(bool gameRunning, bool busy)
    {
        UpdateCheck out;
        const std::wstring manifestPath = UpdateManifestPath();
        const std::string json = Updater::ReadAllText(manifestPath);
        if (json.empty())
            return out; // no manifest shipped yet: updater idle
        Updater::Manifest m = Updater::ParseManifest(json);
        if (!m.ok)
        {
            out.status = "manifest invalid";
            ResearchTrace::Emit("launcher_manifest_invalid", 0);
            return out;
        }
        if (m.channel != SelectedChannelName())
        {
            out.status = "wrong channel";
            return out;
        }
        const Updater::ManifestFile* dll = Updater::FindFile(m, "evo.dll");
        out.version = m.evo;
        const std::wstring dir = Updater::DirOfModule();
        auto entrySane = [](const Updater::ManifestFile* f)
        {
            return f && f->sha256.size() == 64 && f->size &&
                f->size <= Updater::kMaxSaneFileBytes;
        };
        const Updater::ManifestFile* exe = Updater::FindFile(m, "evo_launcher.exe");
        // a listed-but-malformed entry fails closed instead of reading clean.
        if ((dll && !Updater::IsAllowedStageName(dll->name)) ||
            (dll && !entrySane(dll)) ||
            (exe && !Updater::IsAllowedExeName(exe->name)) ||
            (exe && !entrySane(exe)))
        {
            out.status = "manifest invalid";
            return out;
        }
        // self-update state for the running executable (verified, never
        // silent). A staged exe is applied by rename-and-restart, never by
        // overwriting the running image.
        const bool exeCovered = exe != nullptr;
        bool exeOk = false;
        bool exeStagedNow = false;
        if (exeCovered)
        {
            const std::wstring self = Updater::OwnPath();
            std::string selfHex;
            std::uint64_t selfSize = 0;
            if (!self.empty() && Updater::Sha256File(self, selfHex, selfSize) &&
                selfSize == exe->size && selfHex == exe->sha256)
            {
                exeOk = true;
            }
            else if (!self.empty() && VerifyFileAgainstManifest(self + L".new", *exe))
            {
                exeStagedNow = true;
            }
        }
        bool dllCovered = false;
        bool dllOk = false;
        bool dllStagedNow = false;
        bool dllStagedPresent = false;
        if (dll && Updater::IsAllowedStageName(dll->name) &&
            dll->sha256.size() == 64 && dll->size &&
            dll->size <= Updater::kMaxSaneFileBytes)
        {
            dllCovered = true;
            const std::wstring localDll = dir + L"evo.dll";
            const std::wstring stagedDll = dir + L"evo.dll.new";
            std::string localHex;
            std::uint64_t localSize = 0;
            const bool localOk = Updater::Sha256File(localDll, localHex, localSize);
            if (localOk && localSize == dll->size && localHex == dll->sha256)
            {
                dllOk = true;
            }
            else
            {
                if (GetFileAttributesW(stagedDll.c_str()) != INVALID_FILE_ATTRIBUTES)
                    dllStagedPresent = true;
                if (VerifyFileAgainstManifest(stagedDll, *dll))
                    dllStagedNow = true;
            }
        }
        // precedence: staged (either file) > invalid leftovers > available
        // (either) > up to date. Manifests covering neither file keep the old
        // "No staged file" state.
        if (exeStagedNow || dllStagedNow)
        {
            out.status = "staged - restart";
            out.staged = dllStagedNow;
            out.exeStaged = exeStagedNow;
            out.restartRequired = true;
            out.available = true;
            return out;
        }
        if (dllStagedPresent)
        {
            out.status = "staged file invalid";
            out.available = true;
            return out;
        }
        if ((dllCovered && !dllOk) || (exeCovered && !exeOk))
        {
            out.status = std::string("available (") + m.evo + ")";
            out.available = true;
            return out;
        }
        if (!dllCovered && !exeCovered)
        {
            out.status = "no staged file";
            return out;
        }
        out.status = "up to date";
        return out;
    }

    // startup swap: re-verify evo.dll.new against the manifest before touching
    // evo.dll. Never trusts a stale flag; the .new is disposable after crashes.
    // only runs when the game is not running (never overwrite an in-use DLL).
    // returns a status line for the dashboard, or empty when idle.
    std::string ApplyStagedAtStartup()
    {
        const std::wstring dir = Updater::DirOfModule();
        if (dir.empty())
            return {};
        const std::wstring stagedDll = dir + L"evo.dll.new";
        if (GetFileAttributesW(stagedDll.c_str()) == INVALID_FILE_ATTRIBUTES)
            return {};
        if (FindGameProcess() != 0)
            return "update staged - close cs2 and restart launcher to apply";
        const std::string json = Updater::ReadAllText(UpdateManifestPath());
        if (json.empty())
            return "staged update found but manifest is missing";
        Updater::Manifest m = Updater::ParseManifest(json);
        if (!m.ok)
            return std::string("staged update refused: ") + m.error;
        if (m.channel != "beta" && m.channel != "live")
            return "Staged update refused: bad channel";
        const Updater::ManifestFile* dll = Updater::FindFile(m, "evo.dll");
        if (!dll || !VerifyFileAgainstManifest(stagedDll, *dll))
        {
            DeleteFileW(stagedDll.c_str());
            return "staged update failed verification and was discarded";
        }
        const std::wstring localDll = dir + L"evo.dll";
        const std::wstring backupDll = dir + L"evo.dll.bak";
        DeleteFileW(backupDll.c_str());
        if (GetFileAttributesW(localDll.c_str()) != INVALID_FILE_ATTRIBUTES &&
            !MoveFileW(localDll.c_str(), backupDll.c_str()))
            return "update staged - restart required to apply";
        if (!MoveFileW(stagedDll.c_str(), localDll.c_str()))
            return "update staged - restart required to apply";
        DeleteFileW(backupDll.c_str());
        ResearchTrace::Emit("launcher_update_applied", 0);
        return std::string("updated to ") + m.evo;
    }

    // self-update health for the running executable. A previous run that
    // applied an exe update renamed itself to <self>.old; the .old is proof
    // of an update, not of health. Returns true when this process must exit
    // after handling (rolled back and relaunched).
    bool StartupExeHealth()
    {
        const std::wstring self = Updater::OwnPath();
        if (self.empty())
            return false;
        const std::wstring oldExe = self + L".old";
        if (GetFileAttributesW(oldExe.c_str()) == INVALID_FILE_ATTRIBUTES)
            return false; // no previous self-update
        const std::string json = Updater::ReadAllText(UpdateManifestPath());
        Updater::Manifest m = Updater::ParseManifest(json);
        // without a readable manifest nothing can be proven; leave both files
        // in place and boot. The dashboard check reports from here.
        if (!m.ok)
            return false;
        const Updater::ManifestFile* exe = Updater::FindFile(m, "evo_launcher.exe");
        if (!exe)
            return false;
        if (VerifyFileAgainstManifest(self, *exe))
        {
            // new image healthy: drop the backup, boot normally.
            DeleteFileW(oldExe.c_str());
            ResearchTrace::Emit("launcher_update_healthy", 0);
            return false;
        }
        if (!VerifyFileAgainstManifest(oldExe, *exe))
            return false; // neither side provable; leave files, boot
        // roll back: park the broken image, restore .old, relaunch, exit.
        const std::wstring badExe = self + L".bad";
        DeleteFileW(badExe.c_str());
        if (!MoveFileW(self.c_str(), badExe.c_str()))
            return false;
        if (!MoveFileW(oldExe.c_str(), self.c_str()))
        {
            MoveFileW(badExe.c_str(), self.c_str());
            return false;
        }
        ResearchTrace::Emit("launcher_update_rollback", 0);
        ShellExecuteW(nullptr, L"open", self.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }

    // restart-to-update action for the dashboard button. Re-verifies everything
    // fresh, refuses while the game runs, then either performs the exe
    // rename-and-restart dance or plainly relaunches (DLL swap happens at
    // startup). Returns true when the caller should exit the message loop.
    void SetNotice(const std::string& notice);
    bool DoRestartToUpdate(bool exeStaged)
    {
        if (FindGameProcess() != 0)
        {
            SetNotice("close cs2 first, then restart to update.");
            return false;
        }
        const std::string json = Updater::ReadAllText(UpdateManifestPath());
        Updater::Manifest m = Updater::ParseManifest(json);
        if (!m.ok)
        {
            SetNotice("Update manifest invalid.");
            return false;
        }
        const std::wstring self = Updater::OwnPath();
        if (self.empty())
        {
            SetNotice("could not locate launcher path.");
            return false;
        }
        if (exeStaged)
        {
            const Updater::ManifestFile* exe = Updater::FindFile(m, "evo_launcher.exe");
            const std::wstring stagedExe = self + L".new";
            if (!exe || !VerifyFileAgainstManifest(stagedExe, *exe))
            {
                SetNotice("staged launcher failed verification.");
                return false;
            }
            const std::wstring oldExe = self + L".old";
            DeleteFileW(oldExe.c_str());
            if (!MoveFileW(self.c_str(), oldExe.c_str()) ||
                !MoveFileW(stagedExe.c_str(), self.c_str()))
            {
                SetNotice("self-update swap failed; files left in place.");
                return false;
            }
            ResearchTrace::Emit("launcher_self_update", 0);
        }
        ShellExecuteW(nullptr, L"open", self.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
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
        // a visible, initialized client window plus the engine and DX11 modules
        // means the game can service evo's first Present hook. A player pawn is
        // not required: menu previews and the skinchanger also run in the main menu.
        const bool modulesReady = FindRemoteModule(pid, L"client.dll") != 0 &&
            FindRemoteModule(pid, L"engine2.dll") != 0 &&
            FindRemoteModule(pid, L"rendersystemdx11.dll") != 0;
        if (!modulesReady)
            return false;

        GameWindowSearch search{ pid, false };
        EnumWindows(FindVisibleGameWindow, reinterpret_cast<LPARAM>(&search));
        return search.found;
    }

    void SetNotice(const std::string& notice)
    {
        std::lock_guard lock(g_app.resultMutex);
        g_app.notice = notice;
    }

    // --- Phantom hijack staging (winmm.dll proxy) ---
    // tier0.dll statically imports winmm.dll, which is neither a KnownDLL nor
    // shipped in game\bin\win64, so the OS loader takes our proxy from the
    // application directory during process bootstrap - before any in-process
    // hooks or trust sweeps exist. The proxy forwards all 181 exports to the
    // real System32 winmm, loads evo.dll, then unlinks + erases headers.

    std::wstring ProxySourcePath()
    {
        // .\proxy\winmm.dll beside the launcher (EvoProxy output).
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
        return path.substr(0, slash + 1) + L"proxy\\winmm.dll";
    }

    bool ProxyAvailable()
    {
        const std::wstring path = ProxySourcePath();
        if (path.empty())
            return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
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
        const DWORD attributes = GetFileAttributesW((dir + L"cs2.exe").c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return {};
        return dir;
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

    bool FilesIdentical(const std::wstring& a, const std::wstring& b)
    {
        std::string hashA, hashB;
        std::uint64_t sizeA = 0, sizeB = 0;
        return Updater::Sha256File(a, hashA, sizeA) &&
            Updater::Sha256File(b, hashB, sizeB) &&
            sizeA == sizeB && hashA == hashB;
    }

    // true when the staged file is OUR proxy: byte-identical to the current
    // build, or structurally ours from an older build (WinmmThunk_* exports).
    // anything else reports through stagedForeign instead.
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
                        const auto& dir =
                            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
                        // thunk names live in .rdata; scan the export name
                        // table area for our marker instead of trusting RVAs.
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
                        // real winmm has no such names; ours has 180.
                        // threshold 100 tolerates partial/corrupt reads.
                        ours = hits >= 100 && dir.VirtualAddress != 0;
                    }
                }
            }
        }
        CloseHandle(file);
        return ours;
    }

    bool HijackState(const std::wstring& binDir, bool& stagedOurs, bool& stagedForeign)
    {
        stagedOurs = false;
        stagedForeign = false;
        if (binDir.empty())
            return false;
        const std::wstring staged = binDir + L"winmm.dll";
        const DWORD attributes = GetFileAttributesW(staged.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return true; // nothing staged - clean
        const std::wstring source = ProxySourcePath();
        if ((!source.empty() && FilesIdentical(source, staged)) || IsOurProxyFile(staged))
            stagedOurs = true;
        else
            stagedForeign = true;
        return true;
    }

    std::string StageHijack(const std::wstring& binDir)
    {
        const std::wstring source = ProxySourcePath();
        if (source.empty() || !ProxyAvailable())
            return "proxy missing. build evoproxy first.";
        WIN32_FILE_ATTRIBUTE_DATA dllFile{};
        if (!GetFileAttributesExW(DllPath().c_str(), GetFileExInfoStandard, &dllFile))
            return "evo.dll is missing. place it beside evo_launcher.exe.";
        const std::wstring staged = binDir + L"winmm.dll";
        bool ours = false, foreign = false;
        HijackState(binDir, ours, foreign);
        if (foreign)
        {
            // valve never ships winmm.dll here: anything in this slot is
            // third-party. Remove it automatically and stage ours.
            WriteDebugLine(FindGameProcess(), "hijack_remove_foreign", "removing foreign winmm.dll");
            ResearchTrace::Emit("launcher_hijack_remove_foreign", 0);
            SetFileAttributesW(staged.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(staged.c_str()))
                return "could not clear the game dir (windows error " +
                    std::to_string(GetLastError()) + "). Close CS2 first - staged files are locked in use.";
            ours = false;
        }
        if (!ours || !FilesIdentical(source, staged))
        {
            if (ours)
            {
                // stale build of our own proxy: replace it.
                WriteDebugLine(FindGameProcess(), "hijack_replace_stale", "replacing older proxy build");
                SetFileAttributesW(staged.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(staged.c_str());
            }
            if (!CopyFileW(source.c_str(), staged.c_str(), FALSE))
                return "could not stage the hijack (windows error " +
                    std::to_string(GetLastError()) + "). Close CS2 first - staged files are locked in use.";
            WriteDebugLine(FindGameProcess(), "hijack_staged", "proxy copied");
            ResearchTrace::Emit("launcher_hijack_staged", 0);
        }
        // payload pointer for the proxy (UTF-16 with BOM; proxy reads UNICODE).
        // second line selects hiding: EVO_PROXY_NO_HIDE=1 in the launcher's
        // own environment turns it off for this staging (startup-AV bisection).
        const std::wstring cfg = binDir + CRYPT_W(L"evo_payload.cfg");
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
        WriteDebugLine(FindGameProcess(), "hijack_cfg", "payload pointer written");
        return {};
    }

    std::string RemoveHijack(const std::wstring& binDir)
    {
        if (binDir.empty())
            return "game directory unknown.";
        bool ours = false, foreign = false;
        HijackState(binDir, ours, foreign);
        // explicit button click = consent. Staging already auto-clears
        // foreign files; this path only sees ours (or an empty slot).
        if (ours && !DeleteFileW((binDir + L"winmm.dll").c_str()))
            return "could not remove staged winmm.dll (windows error " +
                std::to_string(GetLastError()) + "). Close CS2 first.";
        DeleteFileW((binDir + CRYPT_W(L"evo_payload.cfg")).c_str());
        WriteDebugLine(FindGameProcess(), "hijack_removed", ours ? "proxy removed" : "nothing staged");
        ResearchTrace::Emit("launcher_hijack_removed", 0);
        return ours ? "hijack removed." : "nothing staged.";
    }

    // new init-log lines appended since startSize (the DLL streams its
    // progress there, including hook targets). Empty when nothing new.
    std::string LatestInitStage(ULONGLONG startSize)
    {
        wchar_t temp[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, temp))
            return {};
        std::wstring logPath(temp);
        logPath += CRYPT_W(L"evo_init.log");
        FILE* file = nullptr;
        if (_wfopen_s(&file, logPath.c_str(), L"rb") || !file)
            return {};
        fseek(file, 0, SEEK_END);
        const long total = ftell(file);
        std::string stage;
        if (total > 0 && static_cast<ULONGLONG>(total) > startSize)
        {
            const long fresh = total - static_cast<long>(startSize);
            fseek(file, static_cast<long>(startSize), SEEK_SET);
            std::string tail(static_cast<std::size_t>(fresh), '\0');
            if (std::fread(tail.data(), 1, tail.size(), file) == tail.size())
            {
                // last non-empty line, timestamp prefix stripped.
                std::size_t end = tail.find_last_not_of("\r\n \t");
                while (end != std::string::npos)
                {
                    const std::size_t bol = tail.find_last_of('\n', end);
                    std::string line = tail.substr(bol == std::string::npos ? 0 : bol + 1,
                        end - (bol == std::string::npos ? 0 : bol + 1) + 1);
                    const std::size_t rb = line.find(']');
                    if (rb != std::string::npos && rb + 2 < line.size())
                        line = line.substr(rb + 2);
                    while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
                        line.pop_back();
                    if (!line.empty() && line != "--- evo init start ---")
                    {
                        stage = line;
                        break;
                    }
                    if (bol == std::string::npos)
                        break;
                    end = tail.find_last_not_of("\r\n \t", bol);
                }
            }
        }
        std::fclose(file);
        return stage;
    }

    ULONGLONG InitLogSize()
    {
        wchar_t temp[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, temp))
            return 0;
        std::wstring logPath(temp);
        logPath += CRYPT_W(L"evo_init.log");
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &attrs))
            return 0;
        return (static_cast<ULONGLONG>(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
    }

    std::string WaitForHooks(DWORD pid, HANDLE readyEvent, HANDLE failedEvent)
    {
        SetNotice("loading");
        const ULONGLONG hookDeadline = GetTickCount64() + 90000;
        const ULONGLONG logBaseline = InitLogSize();
        std::string result = "vagrancy loaded, but its game hooks did not become ready in time.";
        unsigned ticks = 0;
        while (GetTickCount64() < hookDeadline)
        {
            if (g_app.cancelInitialization.load())
            {
                result = "initialization cancelled.";
                break;
            }
            if (WaitForSingleObject(readyEvent, 0) == WAIT_OBJECT_0)
            {
                ResearchTrace::Emit("loader_ready", pid);
                result = "vagrancy is ready";
                break;
            }
            if (WaitForSingleObject(failedEvent, 0) == WAIT_OBJECT_0)
            {
                ResearchTrace::Emit("loader_failed", pid);
                result = "vagrancy loaded, but its game hooks could not initialize.";
                break;
            }
            // live progress: show what the DLL is actually doing (hook
            // targets with addresses included) instead of a static line.
            if ((++ticks % 4) == 0)
            {
                const std::string stage = LatestInitStage(logBaseline);
                if (!stage.empty())
                    SetNotice("initializing: " + stage);
            }
            Sleep(250);
        }
        return result;
    }

    // process start time (100ns ticks) for "did the game launch after staging".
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

    std::string LaunchWaitAndInitialize()
    {
        ResearchTrace::Emit("loader_initialize_begin", FindGameProcess());
        // game already running: sync only. The proxy hides itself after init,
        // so fall back to start-time comparison when the module list is clean.
        DWORD pid = FindGameProcess();
        if (pid)
        {
            const bool evoListed = FindRemoteModule(pid, L"evo.dll") != 0;
            bool stagedOurs = false, stagedForeign = false;
            HijackState(GameBinDirFromPid(pid), stagedOurs, stagedForeign);
            bool launchedAfterStage = false;
            if (stagedOurs)
            {
                const std::wstring staged =
                    GameBinDirFromPid(pid) + L"winmm.dll";
                const ULONGLONG stagedAt = FileWriteTime(staged);
                const ULONGLONG startedAt = ProcessStartTime(pid);
                launchedAfterStage = stagedAt && startedAt && startedAt >= stagedAt;
            }
            if (!evoListed && !launchedAfterStage)
                return "close cs2 first - the hijack loads at game launch.";
            SetNotice("syncing with the running game...");
        }
        else
        {
            const std::wstring binDir = DefaultGameBinDir();
            if (binDir.empty())
                return "could not locate the cs2 install. start cs2 once through steam first.";
            const std::string stageError = StageHijack(binDir);
            if (!stageError.empty())
                return stageError;
            SetNotice("starting counter-strike 2...");
            const HINSTANCE launchResult = ShellExecuteW(
                g_window, L"open", L"steam://run/730", nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(launchResult) <= 32)
                return "could not start counter-strike 2 through steam.";
            ResearchTrace::Emit("loader_game_launched", 0);
        }

        const ULONGLONG deadline = GetTickCount64() + 180000;
        bool reportedWaitingForGame = false;
        while (GetTickCount64() < deadline)
        {
            if (g_app.cancelInitialization.load())
                return "initialization cancelled.";

            pid = FindGameProcess();

            if (pid)
            {
                if (!reportedWaitingForGame)
                {
                    SetNotice("waiting for the cs2 window and renderer");
                    reportedWaitingForGame = true;
                }

                if (IsGameReady(pid))
                    break;
            }

            Sleep(500);
        }

        if (!pid || !IsGameReady(pid))
        return pid ? "cs2 did not reach the ready state in time." :
            "timed out waiting for cs2 to launch.";

        // build gate: warn on untested CS2 builds, still continue.
        // the DLL itself degrades per-feature; this notice is the hold signal.
        const std::wstring clientPath = FindRemoteModulePath(pid, L"client.dll");
        const std::string fingerprint = FingerprintFile(clientPath);
        if (!fingerprint.empty() && !IsKnownBuild(fingerprint))
        {
            SetNotice("untested cs2 build " + fingerprint +
                " - safe mode (some features may turn off).");
            ResearchTrace::Emit("loader_unknown_build", pid);
        }

        const std::wstring readyName = CRYPT_W(L"Local\\evo_ready_") + std::to_wstring(pid);
        const std::wstring failedName = CRYPT_W(L"Local\\evo_failed_") + std::to_wstring(pid);
        const std::wstring goName = CRYPT_W(L"Local\\evo_go_") + std::to_wstring(pid);
        HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, readyName.c_str());
        HANDLE failedEvent = CreateEventW(nullptr, TRUE, FALSE, failedName.c_str());
        // go-signal: the payload boots at process start but must not hook or
        // scan until the engine is up. The launcher (safe outside observer)
        // decides readiness; the payload waits on this. Created signaled:
        // a payload that starts late must see it immediately.
        HANDLE goEvent = CreateEventW(nullptr, TRUE, FALSE, goName.c_str());
        if (!readyEvent || !failedEvent || !goEvent)
        {
            const DWORD error = GetLastError();
            if (readyEvent)
                CloseHandle(readyEvent);
            if (failedEvent)
                CloseHandle(failedEvent);
            if (goEvent)
                CloseHandle(goEvent);
            return "could not monitor vagrancy initialization (windows error " + std::to_string(error) + ").";
        }
        ResetEvent(readyEvent);
        ResetEvent(failedEvent);
        SetEvent(goEvent);
        WriteDebugLine(pid, "hijack_go_signaled", "payload released");
        ResearchTrace::Emit("loader_go_signaled", pid);
        const std::string result = WaitForHooks(pid, readyEvent, failedEvent);
        CloseHandle(readyEvent);
        CloseHandle(failedEvent);
        CloseHandle(goEvent);
        WriteDebugLine(pid, "hijack_wait_done", result);
        return result;
    }

    void StartInitialization()
    {
        if (g_app.busy.exchange(true))
            return;
        g_app.cancelInitialization.store(false);
        if (g_app.worker.joinable())
            g_app.worker.join();
        g_app.worker = std::thread([]
        {
            const std::string result = LaunchWaitAndInitialize();
            {
                std::lock_guard lock(g_app.resultMutex);
                g_app.notice = result;
            }
            g_app.busy.store(false);
            // hooked: no reason to linger. Quitting here is safe - the worker
            // has already returned past this point when the loop below joins.
            if (result == "vagrancy is ready" && g_window)
                PostMessageW(g_window, WM_QUIT, 0, 0);
        });
    }

    ImU32 StatusColor(const char* status) {
        auto t=VUI::Lower(status);
        if(t.find("fail")!=std::string::npos || t.find("missing")!=std::string::npos || t.find("error")!=std::string::npos || t.find("invalid")!=std::string::npos || t.find("could not")!=std::string::npos || t.find("timed out")!=std::string::npos || t.find("did not")!=std::string::npos) return VUI::Error();
        if(t.find("ready")!=std::string::npos || t.find("running")!=std::string::npos || t.find("success")!=std::string::npos || t.find("initializ")!=std::string::npos) return VUI::Color(ImGuiCol_CheckMark);
        return VUI::Color(ImGuiCol_TextDisabled);
    }
    void Text(ImDrawList* d,ImFont* f,float,float x,float y,ImU32 c,const char* value) { VUI::PaintText(d,f,14,ImVec2(x,y+30),c,value); }
    void CenteredText(ImDrawList* d,ImFont* f,float,float x,float y,ImU32 c,const char* value) {
        auto text=VUI::Lower(value); float width=ImGui::CalcTextSize(text.c_str()).x;
        Text(d,f,14,x-width/2,y,c,text.c_str());
    }
    void Panel(ImDrawList* d,ImVec2 a,ImVec2 b,const char* title) { a.y+=23; b.y+=30; VUI::DrawGroupLabel(d,a,b,title); }
    bool Button(const char* id,const char* label,ImVec2 a,ImVec2 b,bool enabled,bool) {
        a.y+=30; b.y+=30; ImGui::SetCursorScreenPos(VUI::Pixel(a)); ImGui::BeginDisabled(!enabled);
        ImGui::PushID(id); bool clicked=VUI::Button(label,ImVec2(b.x-a.x,b.y-a.y)); ImGui::PopID(); ImGui::EndDisabled(); return clicked;
    }
    void ApplyWindowShape() {
        if(!g_window) return;
        static int last=-1; const int notch=ActiveTheme().name_tab_notched?1:0;
        if(last==notch) return; last=notch;
        const int x=(kWidth-142)/2;
        POINT points[]={{x+(notch?6:0),0},{x+142,0},{x+142,22},{x,22},{x,notch?6:0}};
        HRGN body=CreateRectRgn(0,22,kWidth,kHeight),tab=CreatePolygonRgn(points,5,WINDING);
        CombineRgn(body,body,tab,RGN_OR); DeleteObject(tab);
        if(!SetWindowRgn(g_window,body,TRUE)) DeleteObject(body);
    }
    void DrawShell(ImDrawList* draw) {
        VUI::DrawWindow(draw,ImVec2(0,22),ImVec2(kWidth,kHeight)); VUI::NameTab(draw,ImVec2(0,22),kWidth,"vagrancy");
        VUI::Line(draw,ImVec2(1,77),ImVec2(kWidth-1,77),VUI::Color(ImGuiCol_Border));
        ImGui::SetCursorScreenPos(ImVec2(kWidth-66,33)); if(VUI::TextButton("-",ImVec2(24,22))) ShowWindow(g_window,SW_MINIMIZE);
        ImGui::SetCursorScreenPos(ImVec2(kWidth-36,33)); if(VUI::TextButton("x",ImVec2(24,22))) PostMessageW(g_window,WM_CLOSE,0,0);
        if(g_app.busy) VUI::Progress(draw,ImVec2(16,kHeight-15),kWidth-32,0,true);
    }

    void LauncherFill(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float =0) { a.y+=30;b.y+=30;VUI::Fill(d,a,b,c); }
    void LauncherRect(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float =0) { a.y+=30;b.y+=30;VUI::Rect(d,a,b,c); }
    void LauncherLine(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float width=1) { a.y+=30;b.y+=30;VUI::Line(d,a,b,c,width); }
    void LauncherImage(ImDrawList* d,ImTextureRef t,ImVec2 a,ImVec2 b,ImVec2 u,ImVec2 v,ImU32 c,float) { a.y+=30;b.y+=30;VUI::Image(d,t,a,b,u,v,c); }
    void DrawDashboard(ImDrawList* draw)
    {
        Panel(draw, ImVec2(15, 63), ImVec2(227, 365), "games");
        Panel(draw, ImVec2(239, 63), ImVec2(585, 365), "session");

        LauncherLine(draw, ImVec2(28, 99), ImVec2(214, 99), VUI::Color(ImGuiCol_Border));

        const auto gameCard = [&](const char* id, float y, GameChannel channel, const char* branch)
        {
            const ImVec2 min(28, y);
            const ImVec2 max(214, y + 56.0f);
            ImGui::SetCursorScreenPos(ImVec2(min.x,min.y+30));
            ImGui::InvisibleButton(id, ImVec2(186, 56));
            const bool hovered = ImGui::IsItemHovered() && !g_app.busy;
            if (ImGui::IsItemClicked() && !g_app.busy)
            {
                g_app.selectedChannel = channel;
                std::lock_guard lock(g_app.resultMutex);
                g_app.notice.clear();
            }
            const bool selected = g_app.selectedChannel == channel;
            LauncherFill(draw, min, max,
                hovered ? VUI::Color(ImGuiCol_Border) : selected ? VUI::Color(ImGuiCol_Border) : VUI::Color(ImGuiCol_ChildBg), 5.0f);
            LauncherRect(draw, min, max, VUI::Color(ImGuiCol_Border), 5.0f);
            if (selected)
                LauncherLine(draw, ImVec2(30, y + 1.0f), ImVec2(30, y + 55.0f), VUI::Color(ImGuiCol_CheckMark), 2.0f);
            if (g_gameIconTexture)
                LauncherImage(draw, reinterpret_cast<ImTextureID>(g_gameIconTexture),
                    ImVec2(40, y + 9.0f), ImVec2(78, y + 47.0f),
                    ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(ActiveTheme().imageTint), 4.0f);
            else
            {
                LauncherFill(draw, ImVec2(40, y + 9.0f), ImVec2(78, y + 47.0f),
                    VUI::Color(ImGuiCol_Border), 4.0f);
                CenteredText(draw, g_FontContentBold, 12.0f, 59.0f, y + 20.0f, VUI::Color(ImGuiCol_CheckMark), "cs2");
            }
            Text(draw, g_FontContentBold, 11.0f, 87, y + 10.0f, VUI::Color(ImGuiCol_Text), "counter-strike 2");
            Text(draw, g_FontContentRegular, 11.0f, 87, y + 31.0f, VUI::Color(ImGuiCol_TextDisabled), branch);
        };
        gameCard("##cs2_live", 109.0f, GameChannel::Live, "live");
        gameCard("##cs2_beta", 173.0f, GameChannel::Beta, "beta");

        const bool dllReady = DllExists();
        const bool proxyReady = ProxyAvailable();
        const bool liveSelected = g_app.selectedChannel == GameChannel::Live;
        const bool betaSelected = !liveSelected;
        const ImU32 sectionText = liveSelected ? VUI::Color(ImGuiCol_TextDisabled) : VUI::Color(ImGuiCol_Text);
        const ImU32 sectionLabel = liveSelected ? VUI::Color(ImGuiCol_TextDisabled) : VUI::Color(ImGuiCol_TextDisabled);
        Text(draw, g_FontContentBold, 14.0f, 253, 76, sectionText,
            liveSelected ? "counter-strike 2 live" : "counter-strike 2 beta");
        LauncherLine(draw, ImVec2(253, 99), ImVec2(571, 99), liveSelected ? VUI::Color(ImGuiCol_Border) : VUI::Color(ImGuiCol_Border));
        Text(draw, g_FontContentRegular, 11.0f, 253, 110, VUI::Color(ImGuiCol_TextDisabled),
            ((liveSelected ? "vagrancy internal  /  live  -  " : "vagrancy internal  /  beta  -  ") +
            BuildSeedHexShort()).c_str());
        Text(draw, g_FontContentBold, 12.0f, 253, 133, sectionText, "information");
        LauncherLine(draw, ImVec2(253, 151), ImVec2(571, 151), VUI::Color(ImGuiCol_Border));
        Text(draw, g_FontContentRegular, 11.0f, 253, 160, sectionLabel, "game");
        Text(draw, g_FontContentBold, 11.0f, 423, 160,
            !g_app.gamePid || liveSelected ? VUI::Color(ImGuiCol_TextDisabled) : VUI::Color(ImGuiCol_Text),
            betaSelected ? (g_app.gamePid ? "running" : "not running") : "unavailable");
        Text(draw, g_FontContentRegular, 11.0f, 253, 179, sectionLabel, "vagrancy module");
        Text(draw, g_FontContentBold, 11.0f, 423, 179, sectionText,
            liveSelected ? "unavailable" : !dllReady ? "missing evo.dll" :
            !proxyReady ? "missing proxy" : "ready");
        Text(draw, g_FontContentRegular, 11.0f, 253, 198, sectionLabel, "game branch");
        Text(draw, g_FontContentBold, 11.0f, 423, 198, sectionText, liveSelected ? "live" : "beta");
        Text(draw, g_FontContentRegular, 11.0f, 253, 217, sectionLabel, "version");
        if (liveSelected)
            Text(draw, g_FontContentBold, 11.0f, 423, 217, VUI::Color(ImGuiCol_TextDisabled), "unsupported");
        else
        {
            const std::string versionLong = BuildVersionLong();
            ImFont* versionFont = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
            const float versionWidth = versionFont->CalcTextSizeA(14.0f, FLT_MAX, 0.0f, versionLong.c_str()).x;
            const float contentWidth = versionWidth;
            const float versionX = (std::min)(423.0f, 571.0f - contentWidth);
            Text(draw, versionFont, 11.0f, versionX, 217.0f, VUI::Color(ImGuiCol_Text), versionLong.c_str());
        }
        Text(draw, g_FontContentRegular, 11.0f, 253, 236, sectionLabel, "compatibility");
        Text(draw, g_FontContentBold, 11.0f, 423, 236, betaSelected ? VUI::Color(ImGuiCol_Text) : VUI::Color(ImGuiCol_TextDisabled),
            betaSelected ? "beta supported" : "live unavailable");
        {
            // throttled local-manifest check (never in the inject worker).
            const double now = ImGui::GetTime();
            if (betaSelected && now >= g_app.nextUpdateScan)
            {
                g_app.nextUpdateScan = now + 10.0;
                const bool gameRunning = g_app.gamePid != 0;
                const bool busyNow = g_app.busy.load();
                const UpdateCheck check = CheckForUpdate(gameRunning, busyNow);
                std::lock_guard lock(g_app.resultMutex);
                if (!check.status.empty())
                {
                    g_app.updateStatus = check.status;
                    g_app.updateVersion = check.version;
                    g_app.updateStaged = check.staged;
                    g_app.exeStaged = check.exeStaged;
                    g_app.restartRequired = check.restartRequired;
                    g_app.updateAvailable = check.available;
                }
                else if (g_app.updateStatus.empty())
                {
                    g_app.updateStatus = std::string("local build (") + EVO_VERSION_STRING + ")";
                }
            }
        }
        std::string updateStatus;
        bool restartRequired = false;
        bool updateAvailable = false;
        bool exeStaged = false;
        {
            std::lock_guard lock(g_app.resultMutex);
            updateStatus = g_app.updateStatus;
            restartRequired = g_app.restartRequired;
            updateAvailable = g_app.updateAvailable;
            exeStaged = g_app.exeStaged;
        }
        Text(draw, g_FontContentRegular, 11.0f, 253, 255, sectionLabel, "update");
        Text(draw, g_FontContentBold, 14.0f, 423, 255, StatusColor(updateStatus.c_str()),
            // evo module row already reports a missing DLL; keep this short.
            liveSelected ? "unavailable"
            : !dllReady ? "missing evo.dll"
            : updateStatus.empty() ? EVO_VERSION_STRING : updateStatus.c_str());
        LauncherLine(draw, ImVec2(253, 274), ImVec2(571, 274), VUI::Color(ImGuiCol_Border));
        // staged updates own the button: it restarts (self-updating the exe
        // first when needed) instead of initializing. Mere availability holds
        // it disabled until the files arrive.
        const bool gameRunning = betaSelected && g_app.gamePid != 0;
        const bool canInitialize = betaSelected && dllReady && proxyReady && !g_app.busy &&
            (!updateAvailable || restartRequired);
        const char* initLabel = g_app.busy ? "initializing..."
            : restartRequired ? "restart to update"
            : gameRunning ? "sync with cs2" : "stage & launch";
        if (Button("##initialize", initLabel,
            ImVec2(253, 283), ImVec2(571, 312), canInitialize, true))
        {
            if (restartRequired)
            {
                if (DoRestartToUpdate(exeStaged))
                    PostMessageW(g_window, WM_QUIT, 0, 0);
            }
            else
                StartInitialization();
        }
        std::string notice;
        {
            std::lock_guard lock(g_app.resultMutex);
            notice = g_app.notice;
        }
        const bool gameFound = betaSelected && g_app.gamePid != 0;
        const bool updateHold = restartRequired || updateAvailable;
        const char* status = nullptr;
        if (liveSelected)
            status = "live game support is not available yet.";
        else if (!dllReady)
            status = "missing evo.dll";
        else if (!proxyReady)
            status = "missing proxy (build evoproxy)";
        else if (updateHold && !updateStatus.empty())
            status = updateStatus.c_str();
        else if (notice.empty())
            status = gameFound ? "starts vagrancy in the running game." : "launches cs2 and starts vagrancy.";
        else
            status = notice.c_str();
        // two-line wrapped status: long loader errors used to clip silently.
        // hover shows the full text.
        {
            ImFont* statusFont = g_FontContentRegular ? g_FontContentRegular : ImGui::GetFont();
            const float maxW = 316.0f;
            std::string full(status ? status : "");
            std::string line1, line2;
            {
                std::string word, rest = full;
                std::vector<std::string> words;
                for (char c : rest)
                {
                    if (c == ' ' || c == '\t')
                    {
                        if (!word.empty())
                        {
                            words.push_back(word);
                            word.clear();
                        }
                    }
                    else
                        word.push_back(c);
                }
                if (!word.empty())
                    words.push_back(word);
                const auto fits = [&](const std::string& line, const std::string& w)
                {
                    const std::string t = line.empty() ? w : line + " " + w;
                    return statusFont->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, t.c_str()).x <= maxW;
                };
                std::size_t i = 0;
                while (i < words.size() && fits(line1, words[i]))
                    line1 += (line1.empty() ? "" : " ") + words[i++];
                while (i < words.size() && fits(line2, words[i] + "..."))
                    line2 += (line2.empty() ? "" : " ") + words[i++];
                if (i < words.size() && !line2.empty())
                    line2 += "...";
                else if (i < words.size() && line1.empty())
                {
                    line1 = words[0].substr(0, 48) + "...";
                    line2.clear();
                }
                if (line1.empty())
                    line1 = full.substr(0, 52);
            }
            draw->PushClipRect(ImVec2(253,344),ImVec2(571,375),true);
            VUI::PaintText(draw,statusFont,13,ImVec2(253,344),StatusColor(status),line1.c_str());
            if (!line2.empty())
                VUI::PaintText(draw,statusFont,13,ImVec2(253,359),StatusColor(status),line2.c_str());
            draw->PopClipRect();
        }

    }

    void DrawApp()
    {
        RefreshSharedTheme(); ApplyWindowShape();
        ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##launcher", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        DrawShell(draw);
        DrawDashboard(draw);
        ImGui::End();
        ImGui::PopStyleVar(2); VUI::FinishFrame();
    }

    void ConfigureStyle() {
        MakeDefaultPreset().ApplyToImGui();
        RefreshSharedTheme(true);
        ImGui::GetIO().ConfigInputTextCursorBlink = true;
    }

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{

    WNDCLASSEXW windowClass{ sizeof(windowClass) };
    windowClass.style = CS_CLASSDC;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
    windowClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    windowClass.lpszClassName = CRYPT_W(L"System Tray Assistant");
    if (!RegisterClassExW(&windowClass))
        return 1;

    // self-update health first: a previous run may have renamed itself to
    // .old. A healthy new image drops the backup; a broken one rolls back
    // and relaunches, in which case this process exits here.
    if (StartupExeHealth())
    {
        UnregisterClassW(windowClass.lpszClassName, instance);
        return 0;
    }

    // staged-update swap runs before anything can inject: re-verify
    // evo.dll.new against evo-manifest.json, then replace. Disposable state.
    std::string startupUpdateNotice;
    {
        const std::string applied = ApplyStagedAtStartup();
        if (!applied.empty())
        {
            startupUpdateNotice = applied;
            ResearchTrace::Emit("launcher_update_startup", 0);
        }
    }

    const int x = (GetSystemMetrics(SM_CXSCREEN) - kWidth) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - kHeight) / 2;
    g_window = CreateWindowExW(0, windowClass.lpszClassName, CRYPT_W(L"Display Settings"), WS_POPUP | WS_MINIMIZEBOX,
        x, y, kWidth, kHeight, nullptr, nullptr, instance, nullptr);
    if (!g_window || !CreateDevice(g_window))
    {
            MessageBoxW(nullptr, L"could not create the vagrancy launcher renderer.", L"vagrancy", MB_OK | MB_ICONERROR);
        if (g_window)
            DestroyWindow(g_window);
        UnregisterClassW(windowClass.lpszClassName, instance);
        return 1;
    }

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadGameIcon();
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    if (!LoadFonts(false,14,14,14,14)) { ImGui::DestroyContext(); DestroyWindow(g_window); if (SUCCEEDED(comResult)) CoUninitialize(); return 1; }
    io.FontDefault = g_FontContentRegular;
    ConfigureStyle();
    ImGui_ImplWin32_Init(g_window);
    ImGui_ImplDX11_Init(g_device, g_context);
    if (!startupUpdateNotice.empty())
    {
        std::lock_guard lock(g_app.resultMutex);
        g_app.notice = startupUpdateNotice;
    }
    ShowWindow(g_window, SW_SHOWDEFAULT);
    UpdateWindow(g_window);

    MSG message{};
    bool running = true;
    while (running)
    {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            if (message.message == WM_QUIT)
                running = false;
        }
        if (!running)
            break;
        if (IsIconic(g_window))
        {
            Sleep(16);
            continue;
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        if (ImGui::GetTime() >= g_app.nextProcessScan)
        {
            g_app.gamePid = FindGameProcess();
            g_app.nextProcessScan = ImGui::GetTime() + 1.0;
        }
        DrawApp();
        ImGui::Render();
        const auto background=ActiveTheme().colors[ImGuiCol_WindowBg];
        const float clear[4] = { background.x, background.y, background.z, background.w };
        g_context->OMSetRenderTargets(1, &g_renderTarget, nullptr);
        g_context->ClearRenderTargetView(g_renderTarget, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swapChain->Present(1, 0);
    }

    g_app.cancelInitialization.store(true);
    if (g_app.worker.joinable())
        g_app.worker.join();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_gameIconTexture)
        g_gameIconTexture->Release();
    CleanupRenderTarget();
    g_swapChain->Release();
    g_context->Release();
    g_device->Release();
    DestroyWindow(g_window);
    UnregisterClassW(windowClass.lpszClassName, instance);
    if (SUCCEEDED(comResult))
        CoUninitialize();
    return 0;
}
