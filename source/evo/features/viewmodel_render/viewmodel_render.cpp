#include "viewmodel_render.h"
#include "../../hooks/includeHooks.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/signatures/signatures.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace
{
    // best-effort prototypes (see header). First 4 args per the research
    // report (draw: desc/ctx/prims/count; generate: desc/sceneObj/genArgs/
    // output); trailing stack slots forwarded opaquely. If the true
    // arrangement differs this crashes loudly on enable - report, don't heal.
    using DrawArrayFn = void(__fastcall*)(void* desc, void* ctx, void* prims,
        std::uint32_t count,
        std::uint64_t s5, std::uint64_t s6, std::uint64_t s7, std::uint64_t s8);
    using GenerateFn = void*(__fastcall*)(void* desc, void* sceneObj, void* genArgs,
        void* output,
        std::uint64_t s5, std::uint64_t s6);

    // must match the observed CMeshDrawPrimitive_t stride under test.
    inline constexpr std::size_t kPrimitiveStride = 0x70;
    inline constexpr std::uint32_t kMaxSaneCount = 4096;

    // phase 2 tint (TEST colors, hardcoded - menu pickers come after the
    // write path is proven live; see report-out before shipping these).
    // layout at entry+0x50: RGBA8 bytes then float multiplier (observed
    // default FF FF FF FF 00 00 80 3F = white * 1.0).
    inline constexpr std::uint8_t kTestTintR = 0xFF;
    inline constexpr std::uint8_t kTestTintG = 0x20;
    inline constexpr std::uint8_t kTestTintB = 0x20;
    inline constexpr std::uint8_t kTestTintA = 0xFF;

    // dynamic allowlist, cumulative (no expiry): descriptors mapped to every
    // scene object they ever generated, session-local addresses, never
    // persisted. A draw is tinted only if its (desc, sceneObj) is on the list
    // and its descriptor was never excluded (exclusion = served more than
    // kMaxObjsPerDesc distinct objects, i.e. world noise). The first-person
    // cluster serves ~3 and stays tinted indefinitely once validated.
    inline constexpr std::size_t kMaxTrackedDescs = 8;
    inline constexpr std::size_t kMaxObjsPerDesc = 64;
    inline constexpr std::uint32_t kMaxTintEntries = 4;

    struct DescWindow
    {
        void* desc = nullptr;
        bool excluded = false;
        std::size_t count = 0;
        void* objs[kMaxObjsPerDesc]{};
    };

    DescWindow g_windows[kMaxTrackedDescs]{};
    // plain mutex: render-thread only in practice, but never assume it.
    // locked outside __try only; SEH blocks touch POD snapshots instead.
    CRITICAL_SECTION g_windowsLock{};
    bool g_windowsLockInit = false;

    CInlineHookObj<DrawArrayFn> g_DrawHook{};
    CInlineHookObj<GenerateFn> g_GenerateHook{};
    std::atomic_bool g_Active{ false };

    // forward declarations (detours below use them; definitions follow).
    bool TintArmedCached();
    void RecordGenerate(void* desc, void* sceneObj);
    bool ShouldTint(void* desc, void* sceneObj);
    bool ReadEntrySceneObj(const void* prims, std::uint64_t& sceneObj);
    bool WriteEntryTint(void* entry);
    void EnsureWindowsLock();
    void ClearTables();

    bool ProbeArmed()
    {
        char tempPath[MAX_PATH]{};
        if (GetTempPathA(MAX_PATH, tempPath) == 0)
            return false;
        std::string path = std::string(tempPath) + "evo_viewmodel_probe";
        DWORD attrs = GetFileAttributesA(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES;
    }

    // tint arming is a separate sentinel, re-checked at most once per second
    // so no restart is needed to flip it. Hooks still require the probe
    // sentinel at init (observation must exist before mutation). Toggling
    // the tint sentinel off and back on (≥1s apart) clears all tables - the
    // reset hatch for a hypothetical session that overflows the guest list.
    bool TintArmedCached()
    {
        static unsigned long lastCheck = 0;
        static bool armed = false;
        static bool wasArmed = false;
        const unsigned long now = GetTickCount();
        if (now - lastCheck < 1000u && lastCheck != 0)
            return armed;
        lastCheck = now;
        char tempPath[MAX_PATH]{};
        if (GetTempPathA(MAX_PATH, tempPath) == 0)
            return armed = false;
        std::string path = std::string(tempPath) + "evo_viewmodel_tint";
        DWORD attrs = GetFileAttributesA(path.c_str());
        armed = attrs != INVALID_FILE_ATTRIBUTES;
        if (armed && !wasArmed)
            ClearTables();
        wasArmed = armed;
        return armed;
    }

    void EnsureWindowsLock()
    {
        if (!g_windowsLockInit)
        {
            InitializeCriticalSection(&g_windowsLock);
            g_windowsLockInit = true;
        }
    }

    void ClearTables()
    {
        if (!g_windowsLockInit)
            return;
        EnterCriticalSection(&g_windowsLock);
        for (std::size_t i = 0; i < kMaxTrackedDescs; ++i)
        {
            g_windows[i].desc = nullptr;
            g_windows[i].excluded = false;
            g_windows[i].count = 0;
        }
        LeaveCriticalSection(&g_windowsLock);
    }

    void RecordGenerate(void* desc, void* sceneObj)
    {
        if (!desc || !sceneObj)
            return;
        EnsureWindowsLock();
        EnterCriticalSection(&g_windowsLock);
        DescWindow* slot = nullptr;
        for (std::size_t i = 0; i < kMaxTrackedDescs; ++i)
        {
            if (g_windows[i].desc == desc)
            {
                slot = &g_windows[i];
                break;
            }
            if (!slot && !g_windows[i].desc)
                slot = &g_windows[i];
        }
        if (slot && !slot->excluded)
        {
            if (!slot->desc)
                slot->desc = desc;
            bool present = false;
            for (std::size_t k = 0; k < slot->count; ++k)
            {
                if (slot->objs[k] == sceneObj)
                {
                    present = true;
                    break;
                }
            }
            if (!present)
            {
                if (slot->count < kMaxObjsPerDesc)
                    slot->objs[slot->count++] = sceneObj;
                else
                    slot->excluded = true; // world noise: never tint this desc
            }
        }
        LeaveCriticalSection(&g_windowsLock);
    }

    // snapshot check under lock; the actual entry write happens from the
    // caller's POD snapshot (never touch the table inside __try).
    bool ShouldTint(void* desc, void* sceneObj)
    {
        if (!desc || !sceneObj || !g_windowsLockInit)
            return false;
        bool ok = false;
        EnterCriticalSection(&g_windowsLock);
        for (std::size_t i = 0; i < kMaxTrackedDescs; ++i)
        {
            if (g_windows[i].desc != desc || g_windows[i].excluded)
                continue;
            for (std::size_t k = 0; k < g_windows[i].count; ++k)
            {
                if (g_windows[i].objs[k] == sceneObj)
                {
                    ok = true;
                    break;
                }
            }
            break;
        }
        LeaveCriticalSection(&g_windowsLock);
        return ok;
    }

    // scene object of entry 0. POD-only (C2712).
    bool ReadEntrySceneObj(const void* prims, std::uint64_t& sceneObj)
    {
        sceneObj = 0;
        if (!prims)
            return false;
        __try
        {
            std::memcpy(&sceneObj,
                static_cast<const std::uint8_t*>(prims) + 0x18, sizeof(sceneObj));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        return sceneObj != 0;
    }

    // write the TEST tint into entry+0x50 (RGBA8 + float mult). Returns false
    // on any fault. POD-only (C2712).
    bool WriteEntryTint(void* entry)
    {
        if (!entry)
            return false;
        __try
        {
            std::uint8_t* color = static_cast<std::uint8_t*>(entry) + 0x50;
            color[0] = kTestTintR;
            color[1] = kTestTintG;
            color[2] = kTestTintB;
            color[3] = kTestTintA;
            float one = 1.0f;
            std::memcpy(color + 4, &one, sizeof(one));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        return true;
    }

    void __fastcall hkAnimatableDrawArray(void* desc, void* ctx, void* prims,
        std::uint32_t count,
        std::uint64_t s5, std::uint64_t s6, std::uint64_t s7, std::uint64_t s8)
    {
        const DrawArrayFn original = g_DrawHook.GetOriginal();
        if (!original)
            return;
        // phase 2 tint: mutate first, original draws the result. Gated on the
        // tint sentinel + dynamic allowlist; every write is SEH-guarded and
        // bounded. Disabled by default (no sentinel file = zero writes).
        // the entry-0 read is independent of diagnostic output.
        std::uint64_t tintSo = 0;
        if (TintArmedCached() && prims && count > 0 && count < kMaxSaneCount &&
            ReadEntrySceneObj(prims, tintSo) && ShouldTint(desc, reinterpret_cast<void*>(tintSo)))
        {
            const std::uint32_t tintN = count < kMaxTintEntries ? count : kMaxTintEntries;
            __try
            {
                std::uint8_t* base = static_cast<std::uint8_t*>(prims);
                for (std::uint32_t i = 0; i < tintN; ++i)
                {
                    WriteEntryTint(base + static_cast<std::size_t>(i) * kPrimitiveStride);
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
        original(desc, ctx, prims, count, s5, s6, s7, s8);
    }

    void* __fastcall hkAnimatableGenerate(void* desc, void* sceneObj, void* genArgs,
        void* output,
        std::uint64_t s5, std::uint64_t s6)
    {
        const GenerateFn original = g_GenerateHook.GetOriginal();
        if (!original)
            return nullptr;
        // keep the allowlist feed active on every generate call.
        RecordGenerate(desc, sceneObj);
        return original(desc, sceneObj, genArgs, output, s5, s6);
    }

    bool TargetExecutable(const void* address)
    {
        if (!address)
            return false;
        MEMORY_BASIC_INFORMATION mi{};
        if (VirtualQuery(address, &mi, sizeof(mi)) != sizeof(mi))
            return false;
        if (mi.State != MEM_COMMIT)
            return false;
        constexpr DWORD kExec = PAGE_EXECUTE | PAGE_EXECUTE_READ |
            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        return (mi.Protect & kExec) != 0;
    }
}

namespace ViewmodelRender
{
    bool Initialize()
    {
        Shutdown();
        if (!ProbeArmed())
            return false;
        if (!Sigs::IsFeatureAlive("viewmodel_render"))
            return false;

        std::uint8_t* drawAt = Sigs::Get("AnimatableDrawArray");
        std::uint8_t* genAt = Sigs::Get("AnimatableGeneratePrimitives");
        if (!TargetExecutable(drawAt) || !TargetExecutable(genAt))
            return false;

        const bool drawOk = g_DrawHook.Add(drawAt, reinterpret_cast<void*>(&hkAnimatableDrawArray));
        const bool genOk = g_GenerateHook.Add(genAt, reinterpret_cast<void*>(&hkAnimatableGenerate));
        if (!drawOk || !genOk)
        {
            Shutdown();
            return false;
        }
        g_Active.store(true, std::memory_order_release);
        return true;
    }

    void Shutdown()
    {
        g_Active.store(false, std::memory_order_release);
        g_DrawHook.Remove();
        g_GenerateHook.Remove();
    }

    bool IsActive()
    {
        return g_Active.load(std::memory_order_acquire);
    }
}

