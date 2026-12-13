#include <atomic>
#include <cstdio>
#include <mutex>
#include <cstring>
#include <new>
#include <dxgi1_5.h>
#include <winternl.h>
#include <Psapi.h>

#pragma comment(lib, "Psapi.lib")

#include "includes.h"
#include "evo/evo.h"
#include "evo/utils/memory/vfunc/vfunc.h"
#include "evo/utils/memory/vtable/vtable.h"
#include "evo/utils/crypto/strcrypt.h"
#include "evo/utils/log/log.h"
#include "evo/utils/poly/poly.h"
#include "evo/menu/skinchanger/images/skin_images.h"
#include "evo/menu/music/music_player.h"
#include "evo/features/model_preview/model_preview.h"
#include "evo/features/visuals/player_names.h"
#include "evo/features/visuals/postprocess.h"
#include "research_trace.h"

#include "../external/kiero/minhook/include/MinHook.h"

namespace
{
    void EnsureTlsForCurrentThread();
}

#include <d3dcompiler.h>

extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

Evo evo;

bool init = false;
// first-Present stash handshake: hkPresent stores device/context/window/RTV
// and raises this; MainThread runs the heavy evo.init on the worker so this
// present returns in microseconds (a multi-second init here desyncs engine
// startup: proven main-thread AV seconds after inject).
std::atomic_bool g_initRequested{ false };
IDXGISwapChain* g_stashedSwapChain = nullptr;
struct ImGuiContext;
ImGuiContext* g_renderImGuiContext = nullptr;

std::atomic_bool g_Unloading = false;
std::atomic_bool g_ImGuiReady = false;
std::atomic_bool g_InitializationFailed = false;
std::atomic_uint32_t g_PresentCalls = 0;
std::atomic_uint32_t g_WndProcCalls = 0;
// close-crash triage: briefly tracks post-close Present stages to identify
// whether failure is in UI draw submission or the game's original Present.
std::atomic<int> g_logClosedFrames{0};
std::recursive_mutex g_ImGuiMutex;

void SignalLauncherEvent(const wchar_t* state)
{
    // event namespace is encrypted at rest; agreed with the launcher/proxy.
    wchar_t prefix[32]{};
    CRYPT_W_INTO(L"Local\\evo_", prefix);
    wchar_t eventName[96]{};
    if (swprintf_s(eventName, L"%s%s_%lu", prefix, state, GetCurrentProcessId()) < 0)
        return;

    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
    if (event)
    {
        SetEvent(event);
        CloseHandle(event);
    }
}

static bool IsPassiveDiagnosticRequested()
{
    wchar_t markerPath[MAX_PATH]{};
    const DWORD tempLength = GetTempPathW(MAX_PATH, markerPath);
    if (!tempLength || tempLength >= MAX_PATH ||
        wcscat_s(markerPath, MAX_PATH, L"evo_passive_diagnostic.flag") != 0)
        return false;

    const DWORD attributes = GetFileAttributesW(markerPath);
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// track in-flight callbacks so the DLL is not unloaded while one is still executing.
struct CallbackGuard
{
    std::atomic_uint32_t& counter;

    CallbackGuard(std::atomic_uint32_t& c) : counter(c)
    {
        counter.fetch_add(1, std::memory_order_acq_rel);
    }

    ~CallbackGuard()
    {
        counter.fetch_sub(1, std::memory_order_acq_rel);
    }
};

Present oPresent = nullptr;
ResizeBuffers oResizeBuffers = nullptr;

HWND window = NULL;
WNDPROC oWndProc = nullptr;
ID3D11Device* pDevice = NULL;
ID3D11DeviceContext* pContext = NULL;
ID3D11RenderTargetView* mainRenderTargetView = nullptr;
void TraceMenuCloseFrame(int frame, const char* stage);

void LogMemoryTelemetry()
{
    static ULONGLONG lastSample = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastSample < 15000)
        return;
    lastSample = now;

    MEMORYSTATUSEX system{};
    system.dwLength = sizeof(system);
    PROCESS_MEMORY_COUNTERS_EX process{};
    const bool haveSystem = GlobalMemoryStatusEx(&system) != FALSE;
    const bool haveProcess = GetProcessMemoryInfo(
        GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),
        sizeof(process)) != FALSE;

    wchar_t tempPath[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, tempPath);
    if (!length || length >= MAX_PATH ||
        wcscat_s(tempPath, MAX_PATH, L"evo_memory.log") != 0)
        return;

    FILE* file = nullptr;
    if (_wfopen_s(&file, tempPath, L"a") != 0 || !file)
        return;

    std::fprintf(file,
        "pid=%lu uptime_ms=%llu evo_private_mb=%llu evo_working_mb=%llu "
        "system_commit_mb=%llu commit_limit_mb=%llu avail_commit_mb=%llu avail_phys_mb=%llu\n",
        GetCurrentProcessId(), now,
        haveProcess ? static_cast<unsigned long long>(process.PrivateUsage / (1024 * 1024)) : 0ull,
        haveProcess ? static_cast<unsigned long long>(process.WorkingSetSize / (1024 * 1024)) : 0ull,
        haveSystem ? static_cast<unsigned long long>((system.ullTotalPageFile - system.ullAvailPageFile) / (1024 * 1024)) : 0ull,
        haveSystem ? static_cast<unsigned long long>(system.ullTotalPageFile / (1024 * 1024)) : 0ull,
        haveSystem ? static_cast<unsigned long long>(system.ullAvailPageFile / (1024 * 1024)) : 0ull,
        haveSystem ? static_cast<unsigned long long>(system.ullAvailPhys / (1024 * 1024)) : 0ull);
    std::fclose(file);
}


static bool IsMouseInputMessage(UINT uMsg)
{
    switch (uMsg)
    {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:

    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:

    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:

    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_MOUSEMOVE:

    case WM_INPUT:
        return true;

    default:
        return false;
    }
}

static bool IsKeyboardInputMessage(UINT uMsg)
{
    switch (uMsg)
    {
    case WM_KEYDOWN:
    case WM_KEYUP:

    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:

    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_UNICHAR:
        return true;

    default:
        return false;
    }
}

static void ApplyMenuMouseMode(bool open)
{
    H::SetMenuMouseMode(open);
}

LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CallbackGuard guard(g_WndProcCalls);
    EVO_POLY();

    WNDPROC originalWndProc = oWndProc;

    if (g_Unloading.load(std::memory_order_acquire))
    {
        if (originalWndProc)
            return CallWindowProc(originalWndProc, hWnd, uMsg, wParam, lParam);

        return DefWindowProc(hWnd, uMsg, wParam, lParam);
    }

    // handle Delete before input suppression so the menu can always be toggled.
    if (uMsg == WM_KEYDOWN && !(lParam & (1 << 30)) && static_cast<int>(wParam) == VK_DELETE)
    {
        std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);
        evo.renderer.menu.toggleMenu();
        Menu::MarkUserToggle();
        std::printf("[ evo ] Delete pressed, menu=%s\n",
            evo.renderer.menu.IsOpenForInput() ? "open" : "closed");
        std::fflush(stdout);

        ApplyMenuMouseMode(evo.renderer.menu.IsOpenForInput());
        if (!evo.renderer.menu.IsOpenForInput())
            TraceMenuCloseFrame(0, "wndproc close complete");

        return 0;
    }

    if (evo.renderer.menu.IsOpenForInput() && g_ImGuiReady.load(std::memory_order_acquire))
    {
        LRESULT handled=0;
        {
            std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);

            if (ImGui::GetCurrentContext())
                handled=ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
        }

        // give input to ImGui only while its menu is active, then keep game
        // input isolated from widgets. WM_CHAR is required for InputText.
        if (IsMouseInputMessage(uMsg) || IsKeyboardInputMessage(uMsg))
            return 0;
        if (uMsg==WM_SETCURSOR && handled)
            return handled;
    }

    if (originalWndProc)
        return CallWindowProc(originalWndProc, hWnd, uMsg, wParam, lParam);

    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}


Present g_BootstrapOriginalPresent = nullptr;
void* g_BootstrapPresentTarget = nullptr;
void* g_ResizeBuffersTarget = nullptr;

std::atomic_bool g_BootstrapEnabled = false;
std::atomic_bool g_ResizeBuffersEnabled = false;
std::atomic_bool g_ShadowInstalled = false;
std::atomic_bool g_SwapChainTransition = false;
std::atomic_uint32_t g_BootstrapPresentCalls = 0;
std::atomic_uint32_t g_ResizeBuffersCalls = 0;

IDXGISwapChain* g_ShadowSwapChain = nullptr;
void** g_OriginalSwapChainVTable = nullptr;
void** g_ShadowSwapChainVTable = nullptr;
std::size_t g_ShadowSwapChainVTableSize = 0;

HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
HRESULT __stdcall hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags);
HRESULT __stdcall hkBootstrapPresentFn(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);

bool IsProcessSwapChain(IDXGISwapChain* pSwapChain)
{
    if (!pSwapChain)
        return false;

    DXGI_SWAP_CHAIN_DESC desc{};

    if (FAILED(pSwapChain->GetDesc(&desc)) || !desc.OutputWindow)
        return false;

    DWORD processId = 0;
    GetWindowThreadProcessId(desc.OutputWindow, &processId);

    return processId == GetCurrentProcessId();
}

bool IsGameWindowSwapChain(IDXGISwapChain* pSwapChain)
{
    if (!IsProcessSwapChain(pSwapChain))
        return false;

    DXGI_SWAP_CHAIN_DESC desc{};

    if (FAILED(pSwapChain->GetDesc(&desc)) || !desc.OutputWindow)
        return false;

    // before ImGui has initialized, process ownership is the best filter we
    // have. Afterwards, require the same HWND as the swapchain we render to.
    return window == nullptr || desc.OutputWindow == window;
}

std::size_t GetSwapChainVTableSize(IDXGISwapChain* pSwapChain)
{
    IDXGISwapChain4* swapChain4 = nullptr;

    if (SUCCEEDED(pSwapChain->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(&swapChain4))))
    {
        swapChain4->Release();
        return 41;
    }

    IDXGISwapChain3* swapChain3 = nullptr;

    if (SUCCEEDED(pSwapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapChain3))))
    {
        swapChain3->Release();
        return 40;
    }

    IDXGISwapChain2* swapChain2 = nullptr;

    if (SUCCEEDED(pSwapChain->QueryInterface(__uuidof(IDXGISwapChain2), reinterpret_cast<void**>(&swapChain2))))
    {
        swapChain2->Release();
        return 36;
    }

    IDXGISwapChain1* swapChain1 = nullptr;

    if (SUCCEEDED(pSwapChain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&swapChain1))))
    {
        swapChain1->Release();
        return 29;
    }

    return 18;
}

bool InstallShadowSwapChain(IDXGISwapChain* pSwapChain)
{
    if (!pSwapChain)
        return false;

    if (g_ShadowInstalled.load(std::memory_order_acquire))
        return g_ShadowSwapChain == pSwapChain;

    void** originalVTable = *reinterpret_cast<void***>(pSwapChain);

    if (!originalVTable)
        return false;

    const std::size_t vtableSize = GetSwapChainVTableSize(pSwapChain);

    if (vtableSize <= 8)
        return false;

    void** shadowVTable = new (std::nothrow) void* [vtableSize];

    if (!shadowVTable)
        return false;

    std::memcpy(shadowVTable, originalVTable, vtableSize * sizeof(void*));

    Present originalPresent = reinterpret_cast<Present>(originalVTable[8]);

    if (!originalPresent)
    {
        delete[] shadowVTable;
        return false;
    }

    // only Present is shadow-vtable hooked. ResizeBuffers uses its own
    // minHook detour so resolution changes follow the path that worked
    // reliably with the previous Kiero index 13 hook.
    shadowVTable[8] = reinterpret_cast<void*>(hkPresent);

    g_ShadowSwapChain = pSwapChain;
    g_OriginalSwapChainVTable = originalVTable;
    g_ShadowSwapChainVTable = shadowVTable;
    g_ShadowSwapChainVTableSize = vtableSize;
    oPresent = originalPresent;

    std::atomic_thread_fence(std::memory_order_release);

    void* previousVTable = InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile*>(pSwapChain), shadowVTable, originalVTable);

    if (previousVTable != originalVTable)
    {
        g_ShadowSwapChain = nullptr;
        g_OriginalSwapChainVTable = nullptr;
        g_ShadowSwapChainVTable = nullptr;
        g_ShadowSwapChainVTableSize = 0;
        oPresent = nullptr;
        delete[] shadowVTable;
        return false;
    }

    // keep the COM object alive for as long as its vptr points at our
    // private table. This makes a later restore safe even if CS2 has already
    // stopped using this swapchain.
    pSwapChain->AddRef();

    g_ShadowInstalled.store(true, std::memory_order_release);
    ResearchTrace::Emit("shadow_present_install", reinterpret_cast<std::uintptr_t>(pSwapChain));


    return true;
}

bool RestoreShadowSwapChain()
{
    if (!g_ShadowInstalled.load(std::memory_order_acquire))
        return true;

    IDXGISwapChain* swapChain = g_ShadowSwapChain;
    void** originalVTable = g_OriginalSwapChainVTable;
    void** shadowVTable = g_ShadowSwapChainVTable;

    if (!swapChain || !originalVTable || !shadowVTable)
        return false;

    void* previousVTable = InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile*>(swapChain), originalVTable, shadowVTable);

    if (previousVTable != shadowVTable)
    {
        return false;
    }

    g_ShadowInstalled.store(false, std::memory_order_release);
    ResearchTrace::Emit("shadow_present_restore", reinterpret_cast<std::uintptr_t>(swapChain));

    // balances the AddRef taken by InstallShadowSwapChain().
    swapChain->Release();


    return true;
}

HRESULT CallOriginalPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags)
{
    Present originalPresent = g_BootstrapEnabled.load(std::memory_order_acquire) ? g_BootstrapOriginalPresent : oPresent;

    if (!originalPresent)
        return DXGI_ERROR_INVALID_CALL;

    return originalPresent(pSwapChain, SyncInterval, Flags);
}

void TraceMenuCloseFrame(int frame, const char* stage)
{
    EvoLog::File(CRYPT("evo_menu_toggle.log"), "%llu frame=%d %s",
        GetTickCount64(), frame, stage);
}

LRESULT CALLBACK BootstrapWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool GetD3D11HookTargets(void** presentTarget, void** resizeBuffersTarget)
{
    if (!presentTarget || !resizeBuffersTarget)
        return false;

    *presentTarget = nullptr;
    *resizeBuffersTarget = nullptr;

    HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BootstrapWndProc;
    wc.hInstance = instance;
    wc.lpszClassName = CRYPT_W(L"D3D11 Bootstrap Client");

    ATOM classAtom = RegisterClassExW(&wc);

    if (!classAtom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    HWND dummyWindow = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, instance, nullptr);

    if (!dummyWindow)
    {
        if (classAtom)
            UnregisterClassW(wc.lpszClassName, instance);

        return false;
    }

    DXGI_SWAP_CHAIN_DESC swapChainDesc{};
    swapChainDesc.BufferCount = 2;
    swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.OutputWindow = dummyWindow;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.Windowed = TRUE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    IDXGISwapChain* dummySwapChain = nullptr;
    ID3D11Device* dummyDevice = nullptr;
    ID3D11DeviceContext* dummyContext = nullptr;
    D3D_FEATURE_LEVEL selectedFeatureLevel{};

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, featureLevels, ARRAYSIZE(featureLevels), D3D11_SDK_VERSION, &swapChainDesc, &dummySwapChain, &dummyDevice, &selectedFeatureLevel, &dummyContext);

    if (SUCCEEDED(hr) && dummySwapChain)
    {
        void** vtable = *reinterpret_cast<void***>(dummySwapChain);

        if (vtable)
        {
            *presentTarget = vtable[8];
            *resizeBuffersTarget = vtable[13];
        }
    }

    if (dummyContext)
        dummyContext->Release();

    if (dummyDevice)
        dummyDevice->Release();

    if (dummySwapChain)
        dummySwapChain->Release();

    DestroyWindow(dummyWindow);

    if (classAtom)
        UnregisterClassW(wc.lpszClassName, instance);

    return *presentTarget != nullptr && *resizeBuffersTarget != nullptr;
}

bool InstallPresentBootstrap()
{
    if (g_BootstrapPresentTarget && g_ResizeBuffersTarget)
        return true;

    void* presentTarget = nullptr;
    void* resizeBuffersTarget = nullptr;

    if (!GetD3D11HookTargets(&presentTarget, &resizeBuffersTarget))
    {
        std::printf("[ evo ] failed to locate D3D11 hook targets\n");
        return false;
    }

    std::printf("[ evo ] D3D11 targets: Present=%p ResizeBuffers=%p\n", presentTarget, resizeBuffersTarget);

    MH_STATUS status = MH_Initialize();
    ResearchTrace::Emit("minhook_initialize", 0, status);

    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        std::printf("[ evo ] MH_Initialize failed: %d\n", static_cast<int>(status));
        return false;
    }

    status = MH_CreateHook(presentTarget, reinterpret_cast<void*>(hkBootstrapPresentFn), reinterpret_cast<void**>(&g_BootstrapOriginalPresent));
    ResearchTrace::Emit("bootstrap_present_create", reinterpret_cast<std::uintptr_t>(presentTarget), status);

    if (status != MH_OK)
    {
        std::printf("[ evo ] Present hook creation failed: %d\n", static_cast<int>(status));
        return false;
    }

    status = MH_CreateHook(resizeBuffersTarget, reinterpret_cast<void*>(hkResizeBuffers), reinterpret_cast<void**>(&oResizeBuffers));
    ResearchTrace::Emit("resize_create", reinterpret_cast<std::uintptr_t>(resizeBuffersTarget), status);

    if (status != MH_OK)
    {
        std::printf("[ evo ] ResizeBuffers hook creation failed: %d\n", static_cast<int>(status));
        MH_RemoveHook(presentTarget);
        g_BootstrapOriginalPresent = nullptr;
        return false;
    }

    g_BootstrapPresentTarget = presentTarget;
    g_ResizeBuffersTarget = resizeBuffersTarget;

    status = MH_EnableHook(resizeBuffersTarget);

    if (status != MH_OK && status != MH_ERROR_ENABLED)
    {
        MH_RemoveHook(resizeBuffersTarget);
        MH_RemoveHook(presentTarget);
        g_BootstrapPresentTarget = nullptr;
        g_ResizeBuffersTarget = nullptr;
        g_BootstrapOriginalPresent = nullptr;
        oResizeBuffers = nullptr;
        return false;
    }

    g_ResizeBuffersEnabled.store(true, std::memory_order_release);
    ResearchTrace::Emit("resize_enable", reinterpret_cast<std::uintptr_t>(resizeBuffersTarget));

    status = MH_EnableHook(presentTarget);

    if (status != MH_OK && status != MH_ERROR_ENABLED)
    {
        MH_DisableHook(resizeBuffersTarget);
        g_ResizeBuffersEnabled.store(false, std::memory_order_release);
        MH_RemoveHook(resizeBuffersTarget);
        MH_RemoveHook(presentTarget);
        g_BootstrapPresentTarget = nullptr;
        g_ResizeBuffersTarget = nullptr;
        g_BootstrapOriginalPresent = nullptr;
        oResizeBuffers = nullptr;
        return false;
    }

    g_BootstrapEnabled.store(true, std::memory_order_release);
    ResearchTrace::Emit("bootstrap_present_enable", reinterpret_cast<std::uintptr_t>(presentTarget));


    return true;
}

bool DisablePresentBootstrap()
{
    if (!g_BootstrapPresentTarget || !g_BootstrapEnabled.load(std::memory_order_acquire))
        return true;

    MH_STATUS status = MH_DisableHook(g_BootstrapPresentTarget);

    if (status != MH_OK && status != MH_ERROR_DISABLED)
        return false;

    g_BootstrapEnabled.store(false, std::memory_order_release);
    ResearchTrace::Emit("bootstrap_present_disable", reinterpret_cast<std::uintptr_t>(g_BootstrapPresentTarget));


    return true;
}

bool DisableResizeBuffersHook()
{
    if (!g_ResizeBuffersTarget || !g_ResizeBuffersEnabled.load(std::memory_order_acquire))
        return true;

    MH_STATUS status = MH_DisableHook(g_ResizeBuffersTarget);

    if (status != MH_OK && status != MH_ERROR_DISABLED)
        return false;

    g_ResizeBuffersEnabled.store(false, std::memory_order_release);
    ResearchTrace::Emit("resize_disable", reinterpret_cast<std::uintptr_t>(g_ResizeBuffersTarget));


    return true;
}

void CleanupRenderTarget()
{
    PostProcess::Reset();
    if (mainRenderTargetView)
    {
        mainRenderTargetView->Release();
        mainRenderTargetView = nullptr;
    }
}

bool CreateRenderTarget(IDXGISwapChain* pSwapChain)
{
    if (!pSwapChain || !pDevice)
        return false;

    ID3D11Texture2D* backBuffer = nullptr;
    HRESULT hr = pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));

    if (FAILED(hr))
        return false;

    hr = pDevice->CreateRenderTargetView(backBuffer, nullptr, &mainRenderTargetView);
    backBuffer->Release();

    return SUCCEEDED(hr);
}

HRESULT __stdcall hkBootstrapPresentFn(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags)
{
    CallbackGuard guard(g_BootstrapPresentCalls);
    EVO_POLY();

    if (!g_Unloading.load(std::memory_order_acquire) && IsProcessSwapChain(pSwapChain) && !g_ShadowInstalled.load(std::memory_order_acquire))
        InstallShadowSwapChain(pSwapChain);

    if (!g_BootstrapOriginalPresent)
        return DXGI_ERROR_INVALID_CALL;

    return g_BootstrapOriginalPresent(pSwapChain, SyncInterval, Flags);
}

extern "C" void* __guard_check_icall_fptr;
extern "C" void* __guard_dispatch_icall_fptr;
extern "C" void* __guard_xfg_check_icall_fptr;
extern "C" void* __guard_xfg_dispatch_icall_fptr;

extern "C" decltype(&D3DCompile) __imp_D3DCompile;

HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags)
{
    CallbackGuard guard(g_PresentCalls);
    LogMemoryTelemetry();
    const int closeEntryRemaining = g_logClosedFrames.load(std::memory_order_acquire);
    const int closeEntryFrame = 601 - closeEntryRemaining;
    const bool closeEntryDetail = !evo.renderer.menu.IsOpenForInput() && closeEntryRemaining > 0 &&
        (closeEntryFrame <= 12 || closeEntryFrame % 30 == 0);
    if (closeEntryDetail)
        TraceMenuCloseFrame(closeEntryFrame, "present hook entered");
    EVO_POLY();
    if (closeEntryDetail)
        TraceMenuCloseFrame(closeEntryFrame, "present hook prologue complete");

    if (g_Unloading.load(std::memory_order_acquire))
        return CallOriginalPresent(pSwapChain, SyncInterval, Flags);

    if (g_SwapChainTransition.load(std::memory_order_acquire))
        return CallOriginalPresent(pSwapChain, SyncInterval, Flags);

    if (g_InitializationFailed.load(std::memory_order_acquire))
        return CallOriginalPresent(pSwapChain, SyncInterval, Flags);

    // engine-readiness gate: the first Presents can fire while Source2 is
    // still initializing (splash/loading). Initializing our hooks + scans
    // then races engine init and AVs the game ~25s in (proven by dumps).
    // wait for the engine modules, a real window, and a settle delay.
    // POD-only locals for the SEH-free path.
    static bool engineReadyNoted = false;
    static ULONGLONG engineReadyAt = 0;
    if (!init)
    {
        const bool mods = GetModuleHandleW(L"engine2.dll") &&
            GetModuleHandleW(L"client.dll") &&
            GetModuleHandleW(L"rendersystemdx11.dll");
        if (!mods)
            return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
        if (!engineReadyNoted)
        {
            engineReadyNoted = true;
            engineReadyAt = GetTickCount64();
            std::printf("[ evo ] engine modules present, settling before init\n");
            std::fflush(stdout);
        }
        if (GetTickCount64() - engineReadyAt < 2000)
            return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
        EnsureTlsForCurrentThread(); // manual-mapped: cover render thread if born late
        std::printf("[ evo ] first game Present received\n");
        if (SUCCEEDED(pSwapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&pDevice))))
        {
            pDevice->GetImmediateContext(&pContext);

            DXGI_SWAP_CHAIN_DESC sd{};
            pSwapChain->GetDesc(&sd);
            window = sd.OutputWindow;

            if (!CreateRenderTarget(pSwapChain))
            {
                if (pContext)
                {
                    pContext->Release();
                    pContext = nullptr;
                }

                if (pDevice)
                {
                    pDevice->Release();
                    pDevice = nullptr;
                }

                return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
            }

            SetLastError(ERROR_SUCCESS);
            oWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
            if (!oWndProc && GetLastError() != ERROR_SUCCESS)
            {
                ResearchTrace::Emit("wndproc_install_failed", reinterpret_cast<std::uintptr_t>(window),
                    static_cast<long>(GetLastError()));
                g_InitializationFailed.store(true, std::memory_order_release);
                SignalLauncherEvent(CRYPT_W(L"failed"));
                return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
            }

            init = true;
            g_stashedSwapChain = pSwapChain;
            {
                char line[128]{};
                std::snprintf(line, sizeof(line), "present: swapchain=0x%llX",
                    static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pSwapChain)));
                LogInitLine(line);
            }
            // hand the heavy init to MainThread (RunWorkerInit): scans, hook
            // patching and UI init stall this Present for seconds when run
            // here. Device/context/window/RTV are already stored above.
            g_initRequested.store(true, std::memory_order_release);
            return CallOriginalPresent(pSwapChain, SyncInterval, Flags);

        }
        else
        {
            return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
        }
    }

    if (!mainRenderTargetView)
    {
        if (!CreateRenderTarget(pSwapChain))
            return CallOriginalPresent(pSwapChain, SyncInterval, Flags);
    }

    bool traceClosedPresent = false;
    int traceClosedFrame = 0;
    bool traceClosedDetail = false;
    {
        std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);

        // the ImGui context is created on the worker (RunWorkerInit), so bind
        // it to this render thread once before use (TLS is per-thread).
        if (g_ImGuiReady.load(std::memory_order_acquire) &&
            ImGui::GetCurrentContext() != g_renderImGuiContext)
            ImGui::SetCurrentContext(g_renderImGuiContext);
        if (
            g_ImGuiReady.load(std::memory_order_acquire) &&
            ImGui::GetCurrentContext())
        {
            const int remaining = g_logClosedFrames.load(std::memory_order_acquire);
            traceClosedPresent = !evo.renderer.menu.IsOpenForInput() && remaining > 0;
            traceClosedFrame = 601 - remaining;
            traceClosedDetail = traceClosedPresent && traceClosedFrame <= 600;
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "present frame entered");

            // keep the last Panorama preview alive while the menu is hidden so
            // reopening it can reuse the already-rendered agent composition.
            if (!evo.renderer.menu.IsOpenForInput())
                ModelPreview::KeepAlive();
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "preview keepalive complete");

            if(!(Flags & DXGI_PRESENT_TEST)) PostProcess::Render(pDevice,pContext,pSwapChain,mainRenderTargetView);
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "postprocess complete");
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "imgui new frame complete");

            // D3D11-only preview work. This may snapshot/promote SRVs, so run it
            // BEFORE the menu creates ImGui draw commands that reference them.
            // Panorama/V8 RunScript is never called from Present.
            ModelPreview::TickRenderThread();
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "preview render-thread tick complete");
            evo.renderer.menu.render(I::IsInGame());
            PlayerNames::Render();

            ImGui::Render();
            if (traceClosedDetail)
                TraceMenuCloseFrame(traceClosedFrame, "imgui rendered");

            if (mainRenderTargetView && pContext)
            {
                pContext->OMSetRenderTargets(
                    1,
                    &mainRenderTargetView,
                    nullptr
                );

                ImGui_ImplDX11_RenderDrawData(
                    ImGui::GetDrawData()
                );
                if (traceClosedDetail)
                    TraceMenuCloseFrame(traceClosedFrame, "dx11 draw submitted");
            }
        }
    }

    if (traceClosedDetail)
        TraceMenuCloseFrame(traceClosedFrame, "original present begin");
    const HRESULT result = CallOriginalPresent(pSwapChain, SyncInterval, Flags);
    if (traceClosedDetail)
        TraceMenuCloseFrame(traceClosedFrame, "original present returned");
    if (traceClosedPresent)
        g_logClosedFrames.fetch_sub(1, std::memory_order_acq_rel);
    return result;
}

HRESULT __stdcall hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags)
{
    CallbackGuard guard(g_ResizeBuffersCalls);
    EVO_POLY();

    if (!oResizeBuffers)
        return DXGI_ERROR_INVALID_CALL;

    if (g_Unloading.load(std::memory_order_acquire))
        return oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);

    const bool gameWindowSwapChain = IsGameWindowSwapChain(pSwapChain);
    const bool currentSwapChain = pSwapChain == g_ShadowSwapChain;


    // ignore swapchains that do not belong to the CS2 render window.
    if (!gameWindowSwapChain)
        return oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);

    g_SwapChainTransition.store(true, std::memory_order_release);

    // if ResizeBuffers arrived on a different swapchain for the same game
    // window, CS2 has replaced the object. Move the per-object Present shadow
    // hook before allowing rendering to resume.
    if (!currentSwapChain && g_ShadowInstalled.load(std::memory_order_acquire))
    {

        CleanupRenderTarget();

        // restore the old object's original vptr. InstallShadowSwapChain held
        // an AddRef, so the object is guaranteed to remain valid here.
        if (!RestoreShadowSwapChain())
        {
            g_SwapChainTransition.store(false, std::memory_order_release);
            return oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        }

        // the old private table is intentionally not freed here. A Present
        // call may already have dispatched through it. It is now unreferenced
        // by the old COM object and can safely be leaked until process exit.
        g_ShadowSwapChain = nullptr;
        g_OriginalSwapChainVTable = nullptr;
        g_ShadowSwapChainVTable = nullptr;
        g_ShadowSwapChainVTableSize = 0;
        oPresent = nullptr;

        if (!InstallShadowSwapChain(pSwapChain))
        {
            g_SwapChainTransition.store(false, std::memory_order_release);
            return oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        }

    }
    else
    {
        CleanupRenderTarget();
    }

    HRESULT hr = oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);

    if (SUCCEEDED(hr) && pSwapChain == g_ShadowSwapChain)
    {
        bool created = CreateRenderTarget(pSwapChain);

    }

    g_SwapChainTransition.store(false, std::memory_order_release);
    return hr;
}


// heavy init on the worker (moved off the first Present, which must return
// in microseconds): WndProc is already installed by hkPresent; everything
// below uses the stashed device/context/window/RTV globals. D3D work here is
// device-only (thread-safe); the immediate context is only stored for the
// render thread.
static void RunWorkerInit()
{
    if (!evo.init(window, pDevice, pContext, mainRenderTargetView))
    {
        std::printf("[ evo ] initialization failed; see binding/pattern diagnostics\n");
        ResearchTrace::Emit("dll_initialization_failed");
        g_InitializationFailed.store(true, std::memory_order_release);
        SignalLauncherEvent(CRYPT_W(L"failed"));
        OutputDebugStringA("Evo: initialization failed; leaving the game hooks inactive.\n");

        CleanupRenderTarget();

        if (pContext)
        {
            pContext->Release();
            pContext = nullptr;
        }

        if (pDevice)
        {
            pDevice->Release();
            pDevice = nullptr;
        }

        return;
    }

    g_renderImGuiContext = ImGui::GetCurrentContext();
    g_ImGuiReady.store(true, std::memory_order_release);
    ResearchTrace::Emit("dll_ready", reinterpret_cast<std::uintptr_t>(g_stashedSwapChain));
    SignalLauncherEvent(CRYPT_W(L"ready"));
    // no auto-open: the menu stays closed until the user presses Delete.
    std::printf("[ evo ] initialization succeeded, ImGui is ready\n");
    std::fflush(stdout);
}

DWORD WINAPI MainThread(LPVOID lpReserved)
{
    EnsureTlsForCurrentThread(); // manual-mapped: self-install TLS for this worker
    ResearchTrace::Emit("dll_worker_start");
    std::printf("[ evo ] worker thread started\n");
    std::fflush(stdout);

    // readiness wait: mapping happened at bootstrap (pre-enforcement), but
    // hooking Present and scanning engine memory during Source2 init races
    // it and AVs the game ~25s in (proven by dumps). The launcher signals
    // Local\evo_go_<pid> once its out-of-process readiness check passes.
    // falls back to proceeding after a timeout (manual game starts).
    {
        wchar_t goName[64]{};
        {
            const wchar_t* prefix = CRYPT_W(L"Local\\evo_go_");
            SIZE_T i = 0;
            while (prefix[i] && i < 40)
            {
                goName[i] = prefix[i];
                ++i;
            }
            DWORD pid = GetCurrentProcessId();
            char digits[12]{};
            int dcnt = 0;
            if (!pid)
            {
                digits[0] = '0';
                dcnt = 1;
            }
            else
            {
                while (pid && dcnt < 11)
                {
                    digits[dcnt++] = (char)('0' + pid % 10);
                    pid /= 10;
                }
            }
            for (int j = dcnt - 1; j >= 0 && i < 63; --j)
                goName[i++] = (wchar_t)digits[j];
            goName[i] = L'\0';
        }
        std::printf("[ evo ] waiting for launcher go-signal\n");
        std::fflush(stdout);
        // test lever, not product behavior: EVO_GO_TIMEOUT_SEC bounds the
        // wait (default 240). The real launcher flow signals within seconds.
        DWORD goTimeoutSec = 240;
        {
            wchar_t timeoutValue[16]{};
            if (GetEnvironmentVariableW(L"EVO_GO_TIMEOUT_SEC", timeoutValue, 16) > 0)
            {
                const unsigned long parsed = wcstoul(timeoutValue, nullptr, 10);
                if (parsed >= 10 && parsed <= 600)
                    goTimeoutSec = parsed;
            }
        }
        const ULONGLONG deadline = GetTickCount64() + goTimeoutSec * 1000ull;
        bool released = false;
        while (GetTickCount64() < deadline)
        {
            if (g_Unloading.load(std::memory_order_acquire))
                return 0;
            HANDLE go = OpenEventW(SYNCHRONIZE, FALSE, goName);
            if (go)
            {
                released = WaitForSingleObject(go, 500) == WAIT_OBJECT_0;
                CloseHandle(go);
                if (released)
                    break;
            }
            else
            {
                Sleep(500);
            }
        }
        std::printf("[ evo ] go-signal %s\n", released ? "received" : "timeout, proceeding");
        std::fflush(stdout);
        ResearchTrace::Emit(released ? "dll_go_received" : "dll_go_timeout", 0);
    }

    // opt-in bisect: leave the payload loaded but skip all engine scanning,
    // swap-chain hooks, feature hooks, and UI initialization. The launcher still
    // receives ready, so a short run distinguishes payload presence from hooks.
    if (IsPassiveDiagnosticRequested())
    {
        ResearchTrace::Emit("dll_passive_ready");
        std::printf("[ evo ] passive diagnostic mode; hooks skipped\n");
        std::fflush(stdout);
        SignalLauncherEvent(CRYPT_W(L"ready"));
        return 0;
    }

    // passive triage mode (EVO_PASSIVE=1): resolve nothing, hook nothing,
    // run no features. Proves whether mere presence destabilizes the game
    // versus hook/feature behavior. Never ship enabled.
    {
        wchar_t passiveValue[8]{};
        if (GetEnvironmentVariableW(L"EVO_PASSIVE", passiveValue, 8) > 0 &&
            passiveValue[0] == L'1')
        {
            std::printf("[ evo ] passive mode: mapped and idle, no hooks\n");
            std::fflush(stdout);
            while (!g_Unloading.load(std::memory_order_acquire))
                Sleep(1000);
            return 0;
        }
    }

    bool bootstrapInstalled = false;
    bool bootstrapFailureReported = false;
    bool workerInitDone = false;
    bool timerEngaged = false;
    bool autoOpened = false;

    // high bit only: the low "pressed since last call" bit is unreliable on
    // first call and would instantly unload a freshly injected DLL.
    while (!(GetAsyncKeyState(VK_NEXT) & 0x8000) && !g_InitializationFailed.load(std::memory_order_acquire))
    {
        EVO_POLY();

        if (!bootstrapInstalled)
        {
            // bisection: %TEMP%\evo_no_present.flag skips the Present hook
            // entirely (no overlay, no menu). Soak-test only.
            static const bool noPresent = [] {
                wchar_t path[MAX_PATH]{};
                if (!GetTempPathW(MAX_PATH, path)) return false;
                if (wcscat_s(path, L"evo_no_present.flag") != 0) return false;
                const DWORD attrs = GetFileAttributesW(path);
                return attrs != INVALID_FILE_ATTRIBUTES &&
                    (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
            }();
            if (noPresent && !bootstrapFailureReported)
            {
                LogInitLine("present: SKIPPED by flag");
                std::printf("[ evo ] present hook skipped by flag\n");
                std::fflush(stdout);
                bootstrapFailureReported = true;
            }
            if (!noPresent)
                bootstrapInstalled = InstallPresentBootstrap();

            if (!bootstrapInstalled && !bootstrapFailureReported)
            {
                std::printf("[ evo ] waiting for D3D11 bootstrap installation\n");
                std::fflush(stdout);
                bootstrapFailureReported = true;
            }

        }

        if (bootstrapInstalled && g_ShadowInstalled.load(std::memory_order_acquire) && g_BootstrapEnabled.load(std::memory_order_acquire))
            DisablePresentBootstrap();

        // first-Present stash handed init to us: run it once on this worker.
        // starts on first Delete, or automatically 60s after the stash when
        // idle in menus (never forced mid-match). Late starts land on a
        // settled engine, like injecting into an already-running game; the
        // launcher's 90s wait only changes its status line.
        if (!workerInitDone && g_initRequested.load(std::memory_order_acquire))
        {
            if (!Menu::UserEngaged())
            {
                static ULONGLONG stashFirstSeen = 0;
                if (!stashFirstSeen)
                    stashFirstSeen = GetTickCount64();
                if (!I::IsInGame() && GetTickCount64() - stashFirstSeen > 25000)
                {
                    Menu::MarkUserToggle();
                    timerEngaged = true;
                }
            }
            if (Menu::UserEngaged())
            {
                workerInitDone = true;
                RunWorkerInit();
            }
        }
        // auto-open once for timer engagements so no Delete press is needed
        // at all. Manual openers already have their menu.
        if (timerEngaged && !autoOpened && g_ImGuiReady.load(std::memory_order_acquire) &&
            !evo.renderer.menu.IsOpenForInput())
        {
            std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);
            evo.renderer.menu.toggleMenu();
            ApplyMenuMouseMode(true);
            autoOpened = true;
        }

        Sleep(10);
    }

    if (I::InputSystem)
    {
        bool closeMenu = false;
        {
            std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);
            if (evo.renderer.menu.IsOpenForInput())
            {
                evo.renderer.menu.showMenu = false;
                evo.renderer.menu.SetOpenForInput(false);
                closeMenu = true;
            }
        }
        if (closeMenu)
            ApplyMenuMouseMode(false);
    }


    g_Unloading.store(true, std::memory_order_release);
    ResearchTrace::Emit("dll_unload_begin");
    std::printf("[ evo ] unload requested\n");
    g_ImGuiReady.store(false, std::memory_order_release);

    if (!DisablePresentBootstrap())
    {
        g_Unloading.store(false, std::memory_order_release);
        g_ImGuiReady.store(init, std::memory_order_release);
        return 0;
    }

    if (!DisableResizeBuffersHook())
    {
        g_Unloading.store(false, std::memory_order_release);
        g_ImGuiReady.store(init, std::memory_order_release);
        return 0;
    }

    if (!RestoreShadowSwapChain())
    {
        g_Unloading.store(false, std::memory_order_release);
        g_ImGuiReady.store(init, std::memory_order_release);
        return 0;
    }

    if (window != nullptr && oWndProc != nullptr)
    {
        WNDPROC currentWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));

        if (currentWndProc != WndProc)
        {
            return 0;
        }

        SetLastError(ERROR_SUCCESS);

        LONG_PTR wndProcResult = SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oWndProc));
        DWORD wndProcError = GetLastError();

        if (wndProcResult == 0 && wndProcError != ERROR_SUCCESS)
        {
            return 0;
        }

    }


    int stableZeroCount = 0;

    while (stableZeroCount < 100)
    {
        const uint32_t bootstrapCalls = g_BootstrapPresentCalls.load(std::memory_order_acquire);
        const uint32_t presentCalls = g_PresentCalls.load(std::memory_order_acquire);
        const uint32_t resizeCalls = g_ResizeBuffersCalls.load(std::memory_order_acquire);
        const uint32_t wndProcCalls = g_WndProcCalls.load(std::memory_order_acquire);

        if (bootstrapCalls == 0 && presentCalls == 0 && resizeCalls == 0 && wndProcCalls == 0)
            ++stableZeroCount;
        else
            stableZeroCount = 0;

        Sleep(1);
    }


    H::Hooks hookManager;
    hookManager.shutdown();
    PlayerNames::Shutdown();

    ModelPreview::Shutdown();
    SkinImages::Shutdown();
    MusicDock::Shutdown();

    const MH_STATUS minHookShutdown = MH_Uninitialize();
    ResearchTrace::Emit("minhook_uninitialize", 0, minHookShutdown);
    if (minHookShutdown != MH_OK && minHookShutdown != MH_ERROR_NOT_INITIALIZED)
    {
        OutputDebugStringA("Evo: MinHook cleanup failed; retaining DLL to avoid dangling detours.\n");
        return 0;
    }


    if (init)
    {
        ImGui_ImplDX11_Shutdown();

        ImGui_ImplWin32_Shutdown();

        if (ImGui::GetCurrentContext() != nullptr)
        {
            ImGui::DestroyContext();
        }

        init = false;
    }

    CleanupRenderTarget();

    if (pContext)
    {
        pContext->Release();
        pContext = nullptr;
    }

    if (pDevice)
    {
        pDevice->Release();
        pDevice = nullptr;
    }

    oWndProc = nullptr;
    window = nullptr;

    if (g_ShadowSwapChainVTable)
    {
        delete[] g_ShadowSwapChainVTable;
        g_ShadowSwapChainVTable = nullptr;
    }

    g_ShadowSwapChain = nullptr;
    g_OriginalSwapChainVTable = nullptr;
    g_ShadowSwapChainVTableSize = 0;
    oPresent = nullptr;
    oResizeBuffers = nullptr;
    g_ResizeBuffersTarget = nullptr;

    Sleep(10);

    FreeLibraryAndExitThread(reinterpret_cast<HMODULE>(lpReserved), EXIT_SUCCESS);
    return 0;
}


// manual-map TLS support: when loaded without the OS loader, ntdll never
// assigns our static-TLS slot or per-thread blocks. The launcher installs
// both for pre-existing threads and passes the slot via lpReserved
// (EntryContext* with magic); threads created later self-install below.
namespace
{
    constexpr std::uint64_t kMmTlsMagic = 0x456F764D6D6150ull;
    DWORD g_mmTlsSlot = 0xFFFFFFFFu;
    HMODULE g_mmBase = nullptr;

    struct MmTlsInfo
    {
        std::uint64_t pdataBase; std::uint32_t pdataCount, pad0;
        std::uint64_t imageBase, rtlAddTable, entryPoint, entryResult;
        std::uint32_t rtlStatus, stage; std::uint64_t cbArray;
        std::uint32_t tlsSlot, tlsPresent; std::uint64_t magic;
    };

    void EnsureTlsForCurrentThread()
    {
        const DWORD slot = g_mmTlsSlot;
        const HMODULE base = g_mmBase;
        if (slot == 0xFFFFFFFFu || !base)
            return;
        __try
        {
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE)
                return;
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                reinterpret_cast<const std::uint8_t*>(base) + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE ||
                nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
                nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_TLS)
                return;
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
            if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_TLS_DIRECTORY64))
                return;
            const auto* rec = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(
                reinterpret_cast<const std::uint8_t*>(base) + dir.VirtualAddress);
            const std::uint64_t pref = reinterpret_cast<std::uint64_t>(base);
            if (rec->StartAddressOfRawData < pref ||
                rec->EndAddressOfRawData < rec->StartAddressOfRawData)
                return;
            const SIZE_T rawSize = static_cast<SIZE_T>(
                rec->EndAddressOfRawData - rec->StartAddressOfRawData);
            const SIZE_T total = rawSize + rec->SizeOfZeroFill;
            if (!total || total > 1024 * 1024)
                return;
            // TEB.ThreadLocalStoragePointer is at +0x58 on x64 (stable
            // across Win7..Win11); the SDK's winternl.h _TEB is partial and
            // omits the member, so use the raw offset.
            BYTE* teb = reinterpret_cast<BYTE*>(NtCurrentTeb());
            void** array = *reinterpret_cast<void***>(teb + 0x58);
            const SIZE_T need = (static_cast<SIZE_T>(slot) + 1) * sizeof(void*);
            if (array)
            {
                const SIZE_T have = HeapSize(GetProcessHeap(), 0, array);
                if (have != static_cast<SIZE_T>(-1) && have >= need && array[slot])
                    return; // already installed for this thread
            }
            void* block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
            if (!block)
                return;
            std::memcpy(block,
                reinterpret_cast<const void*>(rec->StartAddressOfRawData), rawSize);
            void** fresh = static_cast<void**>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, need));
            if (!fresh)
            {
                HeapFree(GetProcessHeap(), 0, block);
                return;
            }
            if (array)
            {
                const SIZE_T have = HeapSize(GetProcessHeap(), 0, array);
                if (have != static_cast<SIZE_T>(-1) && have > 0)
                    std::memcpy(fresh, array,
                        have < static_cast<SIZE_T>(slot) * sizeof(void*)
                            ? have : static_cast<SIZE_T>(slot) * sizeof(void*));
            }
            fresh[slot] = block;
            *reinterpret_cast<void***>(teb + 0x58) = fresh;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}

BOOL WINAPI DllMain(HMODULE hMod, DWORD dwReason, LPVOID lpReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        // manual-map handshake: lpReserved carries EntryContext* (magic).
        // normal LoadLibrary passes NULL here and skips this entirely.
        __try
        {
            const auto* info = static_cast<const MmTlsInfo*>(lpReserved);
            if (info && info->magic == kMmTlsMagic && info->tlsPresent)
            {
                g_mmTlsSlot = info->tlsSlot;
                g_mmBase = hMod;
                EnsureTlsForCurrentThread();
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        // bisection: %TEMP%\evo_dead.flag makes attach a no-op (no marker
        // event, no worker thread). Tests the CRT/static/TLS/import
        // footprint of this binary alone. Soak-test only, never ship set.
        {
            wchar_t deadPath[MAX_PATH]{};
            if (GetTempPathW(MAX_PATH, deadPath) &&
                wcscat_s(deadPath, L"evo_dead.flag") == 0)
            {
                const DWORD deadAttrs = GetFileAttributesW(deadPath);
                if (deadAttrs != INVALID_FILE_ATTRIBUTES &&
                    (deadAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
                {
                    DisableThreadLibraryCalls(hMod);
                    return TRUE;
                }
            }
        }

        // mapped-marker: proves the OS loader (or manual map) reached our
        // entry point, even if the image is unloaded milliseconds later
        // (e.g. Trusted Mode unsigned-module enforcement). Launcher polls
        // Local\evo_mapped_<pid>; no CRT heap, SEH-guarded, never fails init.
        __try
        {
            wchar_t name[64]{};
            // swprintf_s pulls in CRT; build the name manually instead.
            // prefix is encrypted at rest (SEH-safe stack decrypt).
            wchar_t encPrefix[32]{};
            CRYPT_W_INTO(L"Local\\evo_mapped_", encPrefix);
            const wchar_t* prefix = encPrefix;
            SIZE_T i = 0;
            while (prefix[i] && i < 32)
            {
                name[i] = prefix[i];
                ++i;
            }
            DWORD pid = GetCurrentProcessId();
            wchar_t digits[12]{};
            int digitsCount = 0;
            if (!pid)
            {
                digits[0] = L'0';
                digitsCount = 1;
            }
            else
            {
                while (pid && digitsCount < 11)
                {
                    digits[digitsCount++] = static_cast<wchar_t>(L'0' + pid % 10);
                    pid /= 10;
                }
            }
            for (int j = digitsCount - 1; j >= 0 && i < 63; --j)
                name[i++] = digits[j];
            name[i] = L'\0';
            HANDLE mapped = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
            if (mapped)
            {
                SetEvent(mapped);
                CloseHandle(mapped);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        DisableThreadLibraryCalls(hMod);

        HANDLE thread = CreateThread(nullptr, 0, MainThread, hMod, 0, nullptr);

        if (!thread)
            return FALSE;
        CloseHandle(thread);
    }
    else if (dwReason == DLL_PROCESS_DETACH)
    {
        // orderly-shutdown marker: kernel32 only (loader lock may be held),
        // so a missing line means hard death, not clean exit.
        __try
        {
            wchar_t temp[MAX_PATH]{};
            DWORD tempLen = GetTempPathW(MAX_PATH, temp);
            if (tempLen && tempLen < MAX_PATH)
            {
                wchar_t logPath[MAX_PATH * 2]{};
                SIZE_T pos = 0;
                for (SIZE_T i = 0; temp[i] && pos + 1 < MAX_PATH * 2; ++i)
                    logPath[pos++] = temp[i];
                wchar_t encTail[32]{};
                CRYPT_W_INTO(L"evo_menu_toggle.log", encTail);
                for (SIZE_T i = 0; encTail[i] && pos + 1 < MAX_PATH * 2; ++i)
                    logPath[pos++] = encTail[i];
                logPath[pos] = L'\0';
                HANDLE log = CreateFileW(logPath, FILE_APPEND_DATA, 0, nullptr,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (log != INVALID_HANDLE_VALUE)
                {
                    SetFilePointer(log, 0, nullptr, FILE_END);
                    char line[64]{};
                    ULONGLONG tick = GetTickCount64();
                    int len = 0;
                    char digits[24]{};
                    int dcnt = 0;
                    if (!tick)
                    {
                        digits[0] = '0';
                        dcnt = 1;
                    }
                    else
                    {
                        while (tick && dcnt < 23)
                        {
                            digits[dcnt++] = (char)('0' + tick % 10);
                            tick /= 10;
                        }
                    }
                    for (int j = dcnt - 1; j >= 0 && len < 60; --j)
                        line[len++] = digits[j];
                    const char* suffix = " detach\n";
                    for (int j = 0; suffix[j] && len < 63; ++j)
                        line[len++] = suffix[j];
                    DWORD written = 0;
                    WriteFile(log, line, (DWORD)len, &written, nullptr);
                    CloseHandle(log);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    return TRUE;
}

