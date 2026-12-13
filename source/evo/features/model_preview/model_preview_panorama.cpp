#include "model_preview_panorama.h"
#include "../../menu/menu.h"
#include "../../utils/crypto/strcrypt.h"
#include "../../../patterns.h"
#include "model_preview_item.h"
#include "model_preview.h"
#include "../skinchanger/skinchanger.h"
#include "../skinchanger/item_schema.h"
#include "../../config/config.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <Windows.h>
#include <d3d11.h>

#include "../../hooks/includeHooks.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include "../../utils/memory/signatures/signatures.h"

namespace
{
    // panorama panel/resource names.
    constexpr const char* PANEL_ID_PREFIX = "Evo_model_preview";
    constexpr const char* TEXTURE_NAME_PREFIX = "Evo_model_preview_texture";

    // createRenderTargets only runs when a target needs realizing. The optional
    // acquireLayerRT hook also lets us reacquire an existing target after reinjection.
    constexpr std::uint32_t PREVIEW_PANEL_WIDTH = 1024;
    constexpr std::uint32_t PREVIEW_PANEL_HEIGHT = 768;

    // the diagnostic run found one stable portrait layer (300x500) across every
    // matching observation. Resume capture for the existing portrait candidate
    // filter and log binding/SRV resolution if the D3D texture is still absent.
    constexpr bool PREVIEW_CAPTURE_DIAGNOSTIC_ONLY = false;

    // fallback cleanup if the menu lifecycle does not explicitly close the preview.
    constexpr ULONGLONG REQUEST_TIMEOUT_MS = 5000;

    // C_CSGO_PreviewPlayer constructor signatures recovered from the current client.dll.
    // the primary signature starts at the constructor entry. The fallback signature
    // starts 0x23 bytes into the constructor at the primary-vtable/uimodel setup block.
    constexpr std::size_t PREVIEW_PLAYER_CONSTRUCTOR_FALLBACK_BACK_OFFSET = 0x23;

    // keep the old frame visible while the replacement composite finishes building.
    constexpr ULONGLONG SIMPLE_SWAP_WARMUP_MS = 170;
    constexpr ULONGLONG COMPLEX_SWAP_WARMUP_MS = 340;
    // mapPlayerPreviewPanel publishes its target before the asynchronous agent
    // model is necessarily drawn. Keep the static portrait visible through that
    // first clear frame so it cannot replace the fallback with a blank capture.
    // player builds promote from observed content. The timeout is only a safety
    // cap for an active portrait whose image changes too slowly to satisfy the
    // normal two-frame content gate. A dim frame gets extra time to settle
    // without destroying and recreating its model panel.
    constexpr ULONGLONG PLAYER_CONTENT_GATE_CAP_MS = 750;
    constexpr ULONGLONG PLAYER_DIM_SETTLE_MS = 1500;
    constexpr unsigned int PLAYER_CONTENT_GATE_FRAMES = 2;

    // let the old scene retire before its temporary item slot is reused.
    constexpr ULONGLONG SIMPLE_RETIRE_GRACE_MS = 100;
    constexpr ULONGLONG COMPLEX_RETIRE_GRACE_MS = 220;

    struct PanoramaUiPanel;
    struct PanoramaUiEngine;

    struct PanoramaPanel2D
    {
        const void* vmt = nullptr;
        PanoramaUiPanel* uiPanel = nullptr;
    };

    using RunScriptFn = void(__fastcall*)(PanoramaUiEngine*, PanoramaUiPanel*, const char*, const char*, std::uint64_t);
    using CreatePanoramaRenderTargetsFn = void(__fastcall*)(void*);
    using AcquirePanoramaLayerRTFn = void* (__fastcall*)(void*, void*);
    using GetResourceViewFn = ID3D11ShaderResourceView* (__fastcall*)(void*, int**, char, char, const char*);

    // extra arguments are forwarded defensively. On Win64, passing unused register
    // arguments is harmless if the current constructor only consumes RCX=this.
    using PreviewPlayerConstructorFn = void* (__fastcall*)(void*, void*, void*, void*);
    using PreviewStickerInModelPanelFn = void(__fastcall*)(void*, const char*, int, void*);
    using ReleaseCompositeMaterialsFn = void(__fastcall*)(void*, bool);

    CInlineHookObj<CreatePanoramaRenderTargetsFn> g_CreatePanoramaRenderTargetsHook{};
    CInlineHookObj<AcquirePanoramaLayerRTFn> g_AcquirePanoramaLayerRTHook{};
    CInlineHookObj<GetResourceViewFn> g_GetResourceViewHook{};
    CInlineHookObj<PreviewPlayerConstructorFn> g_PreviewPlayerConstructorHook{};
    CInlineHookObj<PreviewStickerInModelPanelFn> g_PreviewStickerInModelPanelHook{};

    // previewStickerInModelPanel exposes the actual CUI_Item3dPanel pointer. We keep
    // the latest weapon panel so a 1 -> 0 sticker transition can release the stale
    // composite on the currently displayed preview entity before the replacement builds.
    std::atomic<void*> g_Item3dPanel{ nullptr };
    std::atomic_int g_PanelCaptureStickerSlot{ -1 };
    std::atomic_bool g_PreviewPanelCaptureArmed{ false };
    std::atomic_bool g_ZeroStickerReleasePending{ false };
    std::atomic_int g_LastEffectiveStickerCount{ 0 };
    std::atomic<std::uint16_t> g_LastStickerDefinitionIndex{ 0 };
    ReleaseCompositeMaterialsFn g_ReleaseCompositeMaterials = nullptr;

    ID3D11Device* g_Device = nullptr;
    ID3D11DeviceContext* g_Context = nullptr;

    PanoramaUiEngine** g_UiEnginePointer = nullptr;
    PanoramaPanel2D** g_MainMenuPanelPointer = nullptr;
    PanoramaPanel2D** g_HudPanelPointer = nullptr;
    RunScriptFn g_RunScript = nullptr;

    std::atomic_bool g_Initialized{ false };
    std::atomic<ModelPreview::Status> g_Status{ ModelPreview::Status::Uninitialized };
    std::atomic_uint32_t g_CreateRenderTargetCallbackCount{ 0 };
    std::atomic_uint32_t g_AcquireLayerRtCallbackCount{ 0 };
    std::atomic_uint32_t g_BuildCaptureProbeCount{ 0 };
    std::atomic_uint32_t g_LayerDescriptorCandidateCount{ 0 };
    std::atomic_bool g_LoggedStagedSrv{ false };
    std::atomic_bool g_LoggedMatchedRenderTarget{ false };
    std::atomic_bool g_LoggedNamedTextureMatch{ false };
    std::atomic_bool g_LoggedNamedTextureFallback{ false };
    std::atomic_bool g_NamedTextureHookInstalled{ false };
    std::atomic_uint32_t g_ResourceViewDiagnosticCount{ 0 };
    std::atomic_uint32_t g_ResourceViewInterestingCount{ 0 };
    std::atomic<ULONGLONG> g_BuildStartedAt{ 0 };

    std::atomic<std::uint16_t> g_RequestedDefinitionIndex{ 0 };
    std::atomic<ModelPreview::Presentation> g_RequestedPresentation{ ModelPreview::Presentation::Weapon };
    std::atomic<ULONGLONG> g_LastRequestAt{ 0 };

    // Stable/displayed panel.
    PanoramaUiPanel* g_CurrentContext = nullptr;
    std::uint16_t g_AppliedDefinitionIndex = 0;
    std::uint64_t g_AppliedItemId = 0;
    std::uint64_t g_AppliedRevision = 0;
    bool g_AppliedComplexCosmetics = false;
    ModelPreview::Presentation g_AppliedPresentation = ModelPreview::Presentation::Weapon;

    std::uint64_t g_PanelSessionId = 0;
    char g_CurrentPanelId[96]{};
    std::atomic_bool g_PanelActive{ false };
    std::atomic_bool g_CurrentPanelParked{ false };

    // hidden candidate panel.
    PanoramaUiPanel* g_BuildContext = nullptr;
    char g_BuildPanelId[96]{};
    char g_BuildTextureName[96]{};
    std::uint16_t g_BuildDefinitionIndex = 0;
    std::uint64_t g_BuildItemId = 0;
    std::atomic_uint64_t g_BuildRevision{ 0 };
    bool g_BuildComplexCosmeticsValue = false;
    ModelPreview::Presentation g_BuildPresentation = ModelPreview::Presentation::Weapon;
    std::atomic_bool g_BuildComplexCosmetics{ false };
    std::atomic_bool g_BuildActive{ false };
    std::atomic_bool g_BuildPromoted{ false };
    bool g_BuildWasPrewarm = false;
    bool g_BuildCounterTerrorist = false;
    bool g_BuildInGame = false;
    bool g_MenuPrewarmAttempted = false;
    bool g_MenuPrewarmActive = false;
    std::uint16_t g_MenuPrewarmDefinitionIndex = 0;
    bool g_AgentModelsPrecached = false;
    // model path for the in-flight player candidate (main thread only). Used to
    // re-kick the precache if the first creation races resource recognition.
    char g_BuildModelPath[260]{};
    // rebuild state for player candidates that never realize a composition
    // layer (main thread only). A panel under a hidden root never lays out
    // (0x0, no layer, eventual GC), so the first retry goes directly to the
    // alternate root when one is available. Same-root rebuild is only a
    // fallback when no alternate root exists (slow first-time streaming).
    std::uint64_t g_RetryForRevision = 0;
    int g_BuildRetryCount = 0;
    PanoramaUiPanel* g_ForcedBuildContext = nullptr;
    // per-environment root cache ("hud"/"mainmenu") that produced the last
    // promoted player frame. Tried first on the next build in the same
    // environment so steady-state browsing skips the dead first attempt
    // instead of paying the realize timeout on every select. Kept separate
    // because menu prefers mainmenu while in-game prefers hud; a single
    // shared cache would flip-flop on every environment transition.
    const char* g_LastWorkingMenuRoot = nullptr;
    const char* g_LastWorkingInGameRoot = nullptr;
    // fast-fail timeout polled every main-thread tick (FrameStageNotify).
    // success is defined by the actual composition/render-target condition
    // (candidate count / staged SRV / binding present), not elapsed time.
    // in-game composition appears in ~10ms; a dead root shows hundreds of
    // non-matching layers within ~500ms with zero candidates, so 500ms is
    // ample to declare failure. Hard safety net, substantially shorter than
    // the previous fixed 1500ms wait.
    constexpr ULONGLONG PREVIEW_LAYER_REALIZE_TIMEOUT_MS = 500;
    constexpr int PREVIEW_LAYER_REALIZE_MAX_RETRIES = 2;
    // timing diagnostics (GetTickCount64 ms) for the in-flight player build.
    // g_BuildStartedAt remains the base; these mark each pipeline stage so
    // startup latency can be read as [preview] deltas instead of a fixed wait.
    std::atomic<ULONGLONG> g_PreviewFirstCandidateTick{ 0 };
    std::atomic<ULONGLONG> g_PreviewRenderTargetMatchedTick{ 0 };

    ULONGLONG PreviewBuildElapsedMs(ULONGLONG now);

    ULONGLONG g_RetireReleaseAt = 0;

    // freeze old pixels before the candidate touches the shared vanity scene.
    std::atomic_bool g_FreezeRequested{ false };
    std::atomic_bool g_FreezeComplete{ false };
    std::atomic_bool g_ResetFrameRequested{ false };

    std::atomic_uint32_t g_ActiveGeneration{ 0 };

    // raw Source2 ResourceBinding_t*. Panorama owns the strong handle. We never
    // mutate its refcount; it is only used as a short pointer chain to the D3D11 SRV.
    std::atomic<void*> g_PreviewBinding{ nullptr };
    std::atomic<void*> g_PreviewRenderTarget{ nullptr };
    constexpr std::size_t PREVIEW_RT_CANDIDATE_CAPACITY = 1024;
    std::array<std::atomic<void*>, PREVIEW_RT_CANDIDATE_CAPACITY> g_PreviewRtCandidates{};
    std::atomic_uint32_t g_PreviewRtCandidateCount{ 0 };

    std::uint64_t PreviewWallClockMs()
    {
        FILETIME fileTime{};
        GetSystemTimeAsFileTime(&fileTime);
        ULARGE_INTEGER ticks{};
        ticks.LowPart = fileTime.dwLowDateTime;
        ticks.HighPart = fileTime.dwHighDateTime;
        constexpr std::uint64_t WINDOWS_TO_UNIX_EPOCH_100NS = 116444736000000000ULL;
        return ticks.QuadPart >= WINDOWS_TO_UNIX_EPOCH_100NS
            ? (ticks.QuadPart - WINDOWS_TO_UNIX_EPOCH_100NS) / 10000ULL
            : 0ULL;
    }

    // unlike ResourceBinding_t, the published ImGui SRV is COM-refcounted by us.
    std::atomic<ID3D11ShaderResourceView*> g_CurrentTexture{ nullptr };
    std::atomic_uint32_t g_CurrentTextureWidth{ 0 };
    std::atomic_uint32_t g_CurrentTextureHeight{ 0 };
    std::atomic<ModelPreview::Presentation> g_PublishedPresentation{ ModelPreview::Presentation::Weapon };
    std::atomic<std::uint16_t> g_PublishedDefinitionIndex{ 0 };
    std::atomic_bool g_PublishedPresentationValid{ false };

    // a newly-created MapItemPreviewPanel can briefly render the stock weapon or an
    // empty item while its custom material is being precached/composited. Capture the
    // new SRV immediately, but promote it to ImGui only after a short warm-up.
    std::atomic<ID3D11ShaderResourceView*> g_StagedTexture{ nullptr };
    std::atomic_uint32_t g_StagedTextureWidth{ 0 };
    std::atomic_uint32_t g_StagedTextureHeight{ 0 };
    std::atomic<ULONGLONG> g_StagedTextureAt{ 0 };
    std::atomic<ULONGLONG> g_PlayerSequenceIssuedAt{ 0 };
    std::atomic_uint32_t g_PlayerContentFrames{ 0 };
    std::atomic_uint64_t g_PlayerContentFingerprint{ 0 };
    std::atomic_bool g_LoggedPlayerContentReady{ false };
    ID3D11Texture2D* g_PlayerContentReadback = nullptr;
    ID3D11Texture2D* g_PlayerContentSource = nullptr;
    D3D11_TEXTURE2D_DESC g_PlayerContentReadbackDesc{};
    bool g_PlayerContentReadbackPending = false;
    std::uint64_t g_PlayerPreviousContentFingerprint = 0;
    bool g_PlayerPreviousContentFingerprintValid = false;
    std::atomic_uint32_t g_StagedGeneration{ 0 };
    std::atomic_uint32_t g_PromotedGeneration{ 0 };

    std::atomic<float> g_RotationX{ 0.0f };
    std::atomic<float> g_RotationY{ 0.0f };
    std::atomic_bool g_RotationDirty{ false };

    // panorama preview players are client-only and do not appear in the normal
    // gameEntity enumeration. Keep only the newest constructor-captured player. Old
    // preview players are destroyed/reused when the selected model changes, so retaining
    // a ring of historical pointers eventually writes into retired objects.
    std::atomic<void*> g_CurrentPreviewPlayer{ nullptr };
    std::atomic<void*> g_CurrentPreviewPlayerVtable{ nullptr };
    std::atomic_uint32_t g_CurrentPreviewPlayerGeneration{ 0 };
    std::atomic<ULONGLONG> g_CurrentPreviewPlayerCapturedAt{ 0 };
    std::atomic_bool g_BuildPlayerModelVerified{ false };
    std::atomic_bool g_BuildPlayerIdentityLogged{ false };
    std::atomic_bool g_BuildPlayerMatchLogged{ false };
    std::atomic_bool g_BuildPlayerUnavailableLogged{ false };

    // the state below is consumed only from the main-thread preview update. A new
    // constructor generation resets it before that player is touched.
    std::uint32_t g_PlayerRotationObservedGeneration = 0;
    void* g_PlayerRotationSceneNode = nullptr;
    float g_PlayerPreviewBaseYaw = 0.0f;
    bool g_PlayerPreviewBaseYawValid = false;
    float g_PlayerPreviewLastTargetYaw = 0.0f;
    bool g_PlayerPreviewLastTargetYawValid = false;

    // wait for Valve to establish the preview player's native facing before treating it
    // as the baseline for user rotation.
    constexpr ULONGLONG PLAYER_ROTATION_MIN_SETTLE_MS = 220;
    constexpr ULONGLONG PLAYER_ROTATION_STABLE_MS = 80;
    constexpr ULONGLONG PLAYER_ROTATION_ZERO_FALLBACK_MS = 550;
    constexpr float PLAYER_ROTATION_STABLE_EPSILON = 0.15f;
    ULONGLONG g_PlayerRotationStableSince = 0;
    float g_PlayerRotationStableYaw = 0.0f;
    bool g_PlayerRotationStableYawValid = false;

    const char* PreviewStatusName(ModelPreview::Status status)
    {
        switch (status)
        {
        case ModelPreview::Status::Uninitialized: return "uninitialized";
        case ModelPreview::Status::MissingPatterns: return "missing-patterns";
        case ModelPreview::Status::WaitingForRequest: return "waiting-request";
        case ModelPreview::Status::WaitingForItem: return "waiting-item";
        case ModelPreview::Status::WaitingForPanel: return "waiting-panel";
        case ModelPreview::Status::WaitingForTexture: return "waiting-texture";
        case ModelPreview::Status::Ready: return "ready";
        case ModelPreview::Status::AgentModelMismatch: return "agent-model-mismatch";
        default: return "unknown";
        }
    }

    void SetPreviewStatus(ModelPreview::Status status)
    {
        const ModelPreview::Status previous =
            g_Status.exchange(status, std::memory_order_acq_rel);

        if (previous == status)
            return;

        std::printf("[ evo ] preview status: %s definition=%u presentation=%s panel=%s build=%s texture=%p %ux%u createRt=%u acquireRt=%u captureProbes=%u observedLayers=%u\n",
            PreviewStatusName(status),
            static_cast<unsigned int>(g_RequestedDefinitionIndex.load(std::memory_order_acquire)),
            g_RequestedPresentation.load(std::memory_order_acquire) == ModelPreview::Presentation::Player ? "player" : "weapon",
            g_PanelActive.load(std::memory_order_acquire) ? "active" : "none",
            g_BuildActive.load(std::memory_order_acquire) ? "active" : "none",
            g_CurrentTexture.load(std::memory_order_acquire),
            g_CurrentTextureWidth.load(std::memory_order_acquire),
            g_CurrentTextureHeight.load(std::memory_order_acquire),
            g_CreateRenderTargetCallbackCount.load(std::memory_order_acquire),
            g_AcquireLayerRtCallbackCount.load(std::memory_order_acquire),
            g_BuildCaptureProbeCount.load(std::memory_order_acquire),
            g_LayerDescriptorCandidateCount.load(std::memory_order_acquire));
        std::fflush(stdout);

        // printf from the injected DLL is invisible - mirror to file.
        char tempPath[MAX_PATH]{};
        if (GetTempPathA(MAX_PATH, tempPath) != 0)
        {
            std::string logPath = std::string(tempPath) + CRYPT("evo_preview.log");
            FILE* f = nullptr;
            if (fopen_s(&f, logPath.c_str(), "a") == 0 && f)
            {
                SYSTEMTIME st{};
                GetLocalTime(&st);
                std::fprintf(f, "[%02u:%02u:%02u] %s -> %s def=%u tex=%p %ux%u createRt=%u acquireRt=%u probes=%u layers=%u runScript=%p ui=%p mainMenu=%p hud=%p\n",
                    st.wHour, st.wMinute, st.wSecond,
                    PreviewStatusName(previous), PreviewStatusName(status),
                    static_cast<unsigned>(g_RequestedDefinitionIndex.load(std::memory_order_acquire)),
                    g_CurrentTexture.load(std::memory_order_acquire),
                    g_CurrentTextureWidth.load(std::memory_order_acquire),
                    g_CurrentTextureHeight.load(std::memory_order_acquire),
                    g_CreateRenderTargetCallbackCount.load(std::memory_order_acquire),
                    g_AcquireLayerRtCallbackCount.load(std::memory_order_acquire),
                    g_BuildCaptureProbeCount.load(std::memory_order_acquire),
                    g_LayerDescriptorCandidateCount.load(std::memory_order_acquire),
                    reinterpret_cast<void*>(g_RunScript),
                    g_UiEnginePointer, g_MainMenuPanelPointer, g_HudPanelPointer);
                std::fclose(f);
            }
        }
    }

    float NormalizePreviewYaw(float yaw)
    {
        while (yaw > 180.0f)
            yaw -= 360.0f;

        while (yaw < -180.0f)
            yaw += 360.0f;

        return yaw;
    }

    struct PlayerSceneNodeRotationData
    {
        std::uint8_t* sceneNode = nullptr;
        float localYaw = 0.0f;
        float absoluteYaw = 0.0f;
        std::uint8_t dirty = 0;
    };

    bool TryReadPlayerSceneNodeRotationData(void* entity, PlayerSceneNodeRotationData& data)
    {
        data = {};

        __try
        {
            auto* entityBytes = reinterpret_cast<std::uint8_t*>(entity);
            data.sceneNode = *reinterpret_cast<std::uint8_t**>(entityBytes + 0x330);

            if (!data.sceneNode)
                return false;

            data.localYaw = *reinterpret_cast<float*>(data.sceneNode + 0xF4);
            data.absoluteYaw = *reinterpret_cast<float*>(data.sceneNode + 0xD8);
            data.dirty = *reinterpret_cast<std::uint8_t*>(data.sceneNode + 0x110);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            data = {};
            return false;
        }
    }

    bool TryWritePlayerSceneNodeYaw(std::uint8_t* sceneNode, float targetYaw)
    {
        if (!sceneNode)
            return false;

        __try
        {
            *reinterpret_cast<float*>(sceneNode + 0xF4) = targetYaw;
            *reinterpret_cast<std::uint8_t*>(sceneNode + 0x110) = 1;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool TryReadObjectVtable(void* object, void*& vtable)
    {
        vtable = nullptr;

        if (!object)
            return false;

        __try
        {
            vtable = *reinterpret_cast<void**>(object);
            return vtable != nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            vtable = nullptr;
            return false;
        }
    }

    void WriteAgentPreviewIdentity(const char* result, const char* expected, const char* actual)
    {
        char directory[MAX_PATH]{};
        const DWORD length = GetTempPathA(MAX_PATH, directory);
        if (length == 0 || length >= MAX_PATH)
            return;

        char path[MAX_PATH]{};
        if (strcpy_s(path, directory) != 0 ||
            strcat_s(path, "evo-agent-preview.log") != 0)
            return;

        FILE* file = nullptr;
        if (fopen_s(&file, path, "a") != 0 || !file)
            return;

        std::fprintf(file, "%llu def=%u %s expected=%s actual=%s\n",
            static_cast<unsigned long long>(GetTickCount64()),
            static_cast<unsigned int>(g_BuildDefinitionIndex), result,
            expected ? expected : "", actual ? actual : "");
        std::fclose(file);
    }

    bool TryReadPreviewPlayerModel(char* output, std::size_t outputSize)
    {
        if (!output || outputSize == 0)
            return false;
        output[0] = '\0';

        void* player = g_CurrentPreviewPlayer.load(std::memory_order_acquire);
        void* expectedVtable = g_CurrentPreviewPlayerVtable.load(std::memory_order_acquire);
        void* actualVtable = nullptr;
        if (!player || !expectedVtable ||
            !TryReadObjectVtable(player, actualVtable) || actualVtable != expectedVtable)
            return false;

        __try
        {
            // the same scene-node pointer is already used for preview rotation.
            // read the engine's active model rather than trusting image brightness.
            auto* sceneNode = *reinterpret_cast<CGameSceneNode**>(
                static_cast<std::uint8_t*>(player) + 0x330);
            if (!sceneNode)
                return false;
            CSkeletonInstance* skeleton = sceneNode->GetSkeletonInstance();
            if (!skeleton)
                return false;
            C_ModelState* state = skeleton->m_model_state();
            if (!state)
                return false;
            C_Model* model = state->m_model();
            if (!model || !model->perm_model_data.name)
                return false;
            return strncpy_s(output, outputSize, model->perm_model_data.name, _TRUNCATE) == 0 &&
                output[0] != '\0';
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            output[0] = '\0';
            return false;
        }
    }

    void UpdateBuildPlayerModelIdentity(ULONGLONG now)
    {
        if (!g_BuildActive.load(std::memory_order_acquire) ||
            g_BuildPresentation != ModelPreview::Presentation::Player)
            return;

        const ULONGLONG startedAt = g_BuildStartedAt.load(std::memory_order_acquire);
        const ULONGLONG capturedAt = g_CurrentPreviewPlayerCapturedAt.load(std::memory_order_acquire);
        if (!startedAt || capturedAt < startedAt)
            return;

        char actual[512]{};
        if (!TryReadPreviewPlayerModel(actual, sizeof(actual)))
            return;

        const bool matches = _stricmp(actual, g_BuildModelPath) == 0;
        g_BuildPlayerModelVerified.store(matches, std::memory_order_release);
        if (matches && !g_BuildPlayerMatchLogged.exchange(true, std::memory_order_acq_rel))
            WriteAgentPreviewIdentity("match", g_BuildModelPath, actual);
        else if (!matches && now - startedAt >= 500 &&
            !g_BuildPlayerIdentityLogged.exchange(true, std::memory_order_acq_rel))
            WriteAgentPreviewIdentity("mismatch", g_BuildModelPath, actual);
    }

    void ResetCurrentPreviewPlayerCapture()
    {
        g_CurrentPreviewPlayer.store(nullptr, std::memory_order_release);
        g_CurrentPreviewPlayerVtable.store(nullptr, std::memory_order_release);
        g_CurrentPreviewPlayerCapturedAt.store(0, std::memory_order_release);
        g_CurrentPreviewPlayerGeneration.fetch_add(1, std::memory_order_acq_rel);
    }

    void* __fastcall hkPreviewPlayerConstructor(void* previewPlayer, void* arg2, void* arg3, void* arg4)
    {
        const auto original = g_PreviewPlayerConstructorHook.GetOriginal();
        void* result = original ? original(previewPlayer, arg2, arg3, arg4) : previewPlayer;

        if (previewPlayer)
        {
            void* vtable = nullptr;
            TryReadObjectVtable(previewPlayer, vtable);
            g_CurrentPreviewPlayerVtable.store(vtable, std::memory_order_release);
            g_CurrentPreviewPlayer.store(previewPlayer, std::memory_order_release);
            g_CurrentPreviewPlayerCapturedAt.store(GetTickCount64(), std::memory_order_release);
            g_CurrentPreviewPlayerGeneration.fetch_add(1, std::memory_order_acq_rel);
        }

        return result;
    }

    bool ApplyPlayerSceneNodeRotation(float requestedYaw)
    {
        const std::uint32_t generation = g_CurrentPreviewPlayerGeneration.load(std::memory_order_acquire);
        void* entity = g_CurrentPreviewPlayer.load(std::memory_order_acquire);
        void* expectedVtable = g_CurrentPreviewPlayerVtable.load(std::memory_order_acquire);

        if (generation != g_PlayerRotationObservedGeneration)
        {
            g_PlayerRotationObservedGeneration = generation;
            g_PlayerRotationSceneNode = nullptr;
            g_PlayerPreviewBaseYaw = 0.0f;
            g_PlayerPreviewBaseYawValid = false;
            g_PlayerPreviewLastTargetYaw = 0.0f;
            g_PlayerPreviewLastTargetYawValid = false;
            g_PlayerRotationStableSince = 0;
            g_PlayerRotationStableYaw = 0.0f;
            g_PlayerRotationStableYawValid = false;
        }

        if (!entity)
            return false;

        void* actualVtable = nullptr;
        if (!TryReadObjectVtable(entity, actualVtable) || !expectedVtable || actualVtable != expectedVtable)
            return false;

        PlayerSceneNodeRotationData data{};
        if (!TryReadPlayerSceneNodeRotationData(entity, data))
            return false;

        // values outside the expected scene-node state indicate a retired or reused
        // constructor-captured preview object. Never write through that chain.
        if (data.dirty > 1 || !std::isfinite(data.localYaw) || !std::isfinite(data.absoluteYaw) ||
            std::fabs(data.localYaw) > 3600.0f || std::fabs(data.absoluteYaw) > 3600.0f)
            return false;

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG capturedAt = g_CurrentPreviewPlayerCapturedAt.load(std::memory_order_acquire);
        const ULONGLONG captureAge = capturedAt && now >= capturedAt ? now - capturedAt : 0;

        if (g_PlayerRotationSceneNode != data.sceneNode)
        {
            g_PlayerRotationSceneNode = data.sceneNode;
            g_PlayerPreviewBaseYaw = 0.0f;
            g_PlayerPreviewBaseYawValid = false;
            g_PlayerPreviewLastTargetYaw = 0.0f;
            g_PlayerPreviewLastTargetYawValid = false;
            g_PlayerRotationStableSince = now;
            g_PlayerRotationStableYaw = data.localYaw;
            g_PlayerRotationStableYawValid = true;
        }

        if (!g_PlayerPreviewBaseYawValid)
        {
            if (!g_PlayerRotationStableYawValid ||
                std::fabs(NormalizePreviewYaw(data.localYaw - g_PlayerRotationStableYaw)) >= PLAYER_ROTATION_STABLE_EPSILON)
            {
                g_PlayerRotationStableYaw = data.localYaw;
                g_PlayerRotationStableSince = now;
                g_PlayerRotationStableYawValid = true;
            }

            const ULONGLONG stableFor = now >= g_PlayerRotationStableSince ? now - g_PlayerRotationStableSince : 0;
            const bool constructorZero = std::fabs(data.localYaw) < 0.01f && std::fabs(data.absoluteYaw) < 0.01f;
            const bool oldEnough = captureAge >= PLAYER_ROTATION_MIN_SETTLE_MS;
            const bool stableEnough = stableFor >= PLAYER_ROTATION_STABLE_MS;
            const bool zeroAccepted = !constructorZero || captureAge >= PLAYER_ROTATION_ZERO_FALLBACK_MS;

            if (!oldEnough || !stableEnough || !zeroAccepted)
                return false;

            g_PlayerPreviewBaseYaw = data.localYaw;
            g_PlayerPreviewBaseYawValid = true;
            g_PlayerPreviewLastTargetYaw = 0.0f;
            g_PlayerPreviewLastTargetYawValid = false;
        }

        const float targetYaw = NormalizePreviewYaw(g_PlayerPreviewBaseYaw + requestedYaw);
        if (!TryWritePlayerSceneNodeYaw(data.sceneNode, targetYaw))
            return false;

        g_PlayerPreviewLastTargetYaw = targetYaw;
        g_PlayerPreviewLastTargetYawValid = true;
        return true;
    }

    bool CopyPanoramaRenderTargetName(void* renderTarget, char(&output)[256])
    {
        output[0] = '\0';

        if (!renderTarget)
            return false;

        __try
        {
            auto* bytes = static_cast<std::uint8_t*>(renderTarget);

            // CBufferString begins at RT+0x08.
            // Flags/length live at CBufferString+0x04 == RT+0x0C.
            const std::uint32_t flags = *reinterpret_cast<std::uint32_t*>(bytes + 0x0C);
            const char* name = nullptr;

            if (flags & 0x40000000u)
            {
                // inline CBufferString payload.
                name = reinterpret_cast<const char*>(bytes + 0x10);
            }
            else if (flags & 0x3FFFFFFFu)
            {
                // heap-backed CBufferString payload.
                name = *reinterpret_cast<const char**>(bytes + 0x10);
            }

            if (!name || !*name)
                return false;

            strncpy_s(output, sizeof(output), name, _TRUNCATE);
            return output[0] != '\0';
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            output[0] = '\0';
            return false;
        }
    }

    bool DescribeSrv(ID3D11ShaderResourceView* view, std::uint32_t& width, std::uint32_t& height)
    {
        width = 0;
        height = 0;

        if (!view)
            return false;

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);

        if (!resource)
            return false;

        ID3D11Texture2D* texture = nullptr;
        const HRESULT result = resource->QueryInterface(
            __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(&texture));

        resource->Release();

        if (FAILED(result) || !texture)
            return false;

        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        texture->Release();

        width = desc.Width;
        height = desc.Height;
        return width != 0 && height != 0;
    }

    ID3D11ShaderResourceView* CreateSnapshotSrv(ID3D11ShaderResourceView* source)
    {
        if (!source || !g_Device || !g_Context)
            return nullptr;

        ID3D11Resource* resource = nullptr;
        source->GetResource(&resource);

        if (!resource)
            return nullptr;

        ID3D11Texture2D* sourceTexture = nullptr;

        const HRESULT queryResult = resource->QueryInterface(
            __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(&sourceTexture));

        resource->Release();

        if (FAILED(queryResult) || !sourceTexture)
            return nullptr;

        D3D11_TEXTURE2D_DESC textureDesc{};
        sourceTexture->GetDesc(&textureDesc);

        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        source->GetDesc(&viewDesc);

        // same resource shape/format as the composition RT, but owned only as a
        // shader-resource snapshot. It is never bound as Panorama's render target.
        textureDesc.Usage = D3D11_USAGE_DEFAULT;
        textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        textureDesc.CPUAccessFlags = 0;
        textureDesc.MiscFlags = 0;

        ID3D11Texture2D* snapshotTexture = nullptr;

        const HRESULT createTextureResult =
            g_Device->CreateTexture2D(&textureDesc, nullptr, &snapshotTexture);

        if (FAILED(createTextureResult) || !snapshotTexture)
        {
            sourceTexture->Release();
            return nullptr;
        }

        g_Context->CopyResource(snapshotTexture, sourceTexture);
        sourceTexture->Release();

        ID3D11ShaderResourceView* snapshotView = nullptr;

        const HRESULT createViewResult =
            g_Device->CreateShaderResourceView(
                snapshotTexture,
                &viewDesc,
                &snapshotView);

        snapshotTexture->Release();

        if (FAILED(createViewResult))
            return nullptr;

        return snapshotView;
    }

    void FreezeCurrentFrame()
    {
        ID3D11ShaderResourceView* current =
            g_CurrentTexture.load(std::memory_order_acquire);

        if (!current)
        {
            g_FreezeComplete.store(true, std::memory_order_release);
            return;
        }

        ID3D11ShaderResourceView* snapshot = CreateSnapshotSrv(current);

        if (!snapshot)
        {
            // failing to snapshot is not fatal. Keep the existing AddRef'd SRV and
            // allow the main-thread state machine to continue.
            g_FreezeComplete.store(true, std::memory_order_release);
            return;
        }

        ID3D11ShaderResourceView* previous =
            g_CurrentTexture.exchange(snapshot, std::memory_order_acq_rel);

        if (previous)
            previous->Release();

        g_FreezeComplete.store(true, std::memory_order_release);
    }

    ID3D11ShaderResourceView* ReadSrvFromBinding(void* binding, bool srgb)
    {
        if (!binding)
            return nullptr;

        __try
        {
            auto* bindingBytes = static_cast<std::uint8_t*>(binding);

            // ResourceBinding_t +0x20 is its Source2 strong-handle refcount.
            if (*reinterpret_cast<int*>(bindingBytes + 0x20) <= 0)
                return nullptr;

            void* textureDx11 = *reinterpret_cast<void**>(bindingBytes + 0x00);

            if (!textureDx11)
                return nullptr;

            auto* textureBytes = static_cast<std::uint8_t*>(textureDx11);

            // CTextureDx11:
            // +0x10 = linear SRV
            // +0x18 = sRGB SRV
            return *reinterpret_cast<ID3D11ShaderResourceView**>(
                textureBytes + (srgb ? 0x18 : 0x10));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    void ClearStagedFrame()
    {
        ID3D11ShaderResourceView* previous =
            g_StagedTexture.exchange(nullptr, std::memory_order_acq_rel);

        g_StagedTextureWidth.store(0, std::memory_order_release);
        g_StagedTextureHeight.store(0, std::memory_order_release);
        g_StagedTextureAt.store(0, std::memory_order_release);
        g_StagedGeneration.store(0, std::memory_order_release);

        if (previous)
            previous->Release();
    }

    void StageSrv(ID3D11ShaderResourceView* view, bool namedComposition = false)
    {
        if (!view)
            return;

        std::uint32_t width = 0;
        std::uint32_t height = 0;

        if (!DescribeSrv(view, width, height))
            return;

        // a named player composition is tied to this build's unique layer name.
        // once it arrives, do not let a later size-only match (often another
        // portrait or a shared composition target) replace it before promotion.
        if (g_BuildPresentation == ModelPreview::Presentation::Player &&
            !namedComposition &&
            g_LoggedNamedTextureMatch.load(std::memory_order_acquire))
        {
            return;
        }

        // the player panel's output is explicitly 1024x1024. Panorama can also
        // return a large composition atlas for an individual 1024 layer; sampling
        // that whole atlas produces a seemingly random agent from another region.
        if (g_BuildPresentation == ModelPreview::Presentation::Player &&
            (width != 1024 || height != 1024))
        {
            return;
        }

        const std::uint32_t generation =
            g_ActiveGeneration.load(std::memory_order_acquire);

        // acquireLayerRT fires continuously while the panel is alive. Once this
        // generation is already visible in ImGui, ignore further staging attempts.
        if (!namedComposition &&
            g_PromotedGeneration.load(std::memory_order_acquire) == generation &&
            g_CurrentTexture.load(std::memory_order_acquire) != nullptr)
        {
            return;
        }

        ID3D11ShaderResourceView* current =
            g_StagedTexture.load(std::memory_order_acquire);

        if (current == view &&
            g_StagedGeneration.load(std::memory_order_acquire) == generation)
        {
            return;
        }

        view->AddRef();

        ID3D11ShaderResourceView* previous =
            g_StagedTexture.exchange(view, std::memory_order_acq_rel);

        g_StagedTextureWidth.store(width, std::memory_order_release);
        g_StagedTextureHeight.store(height, std::memory_order_release);

        if (g_StagedGeneration.exchange(generation, std::memory_order_acq_rel) != generation ||
            g_StagedTextureAt.load(std::memory_order_acquire) == 0)
        {
            g_StagedTextureAt.store(GetTickCount64(), std::memory_order_release);
        }

        if (previous)
            previous->Release();

        if (!g_LoggedStagedSrv.exchange(true, std::memory_order_acq_rel))
        {
            std::printf("[ evo ] preview render target staged: timeMs=%llu srv=%p size=%ux%u generation=%u\n",
                static_cast<unsigned long long>(PreviewWallClockMs()), view, width, height, generation);
            std::fflush(stdout);
        }

    }

    void ClearPreviewRtCandidates()
    {
        for (auto& candidate : g_PreviewRtCandidates)
            candidate.store(nullptr, std::memory_order_release);
        g_PreviewRtCandidateCount.store(0, std::memory_order_release);
        g_PreviewRenderTarget.store(nullptr, std::memory_order_release);
    }

    bool IsPreviewRtCandidate(void* renderTarget)
    {
        if (!renderTarget)
            return false;

        const std::uint32_t count = std::min<std::uint32_t>(
            g_PreviewRtCandidateCount.load(std::memory_order_acquire),
            static_cast<std::uint32_t>(PREVIEW_RT_CANDIDATE_CAPACITY));

        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (g_PreviewRtCandidates[i].load(std::memory_order_acquire) == renderTarget)
                return true;
        }

        return false;
    }

    bool IsPreviewCompositionSize(float width, float height)
    {
        if (!std::isfinite(width) || !std::isfinite(height) ||
            width < 256.0f || height < 192.0f ||
            width > 4096.0f || height > 3072.0f)
            return false;

        const float aspect = width / height;
        // the player container is 1024x1024. Panorama packs small layers
        // (512 and below) into the shared panorama_rt_composition_atlas, where
        // the per-panel texture name never appears as a D3D resource name.
        // a large unique square layer forces the dedicated layer-texture path
        // (see "%llu layer textures ... %llu in atlas" counters) so the size
        // filter below identifies our own render target instead of the atlas.
        // require near-square and >=800 to reject small HUD fragments
        // (256x256 icons, the unrelated 300x500 portrait panel).
        if (g_BuildPresentation == ModelPreview::Presentation::Player)
            return aspect >= 0.90f && aspect <= 1.10f && width >= 800.0f && height >= 800.0f;

        return aspect >= 1.20f && aspect <= 1.47f;
    }

    bool ShouldPreferNamedPlayerTexture()
    {
        // before an exact name is observed, size-based capture remains the
        // fallback for roots that batch composition layers into an atlas. Once
        // the exact generated name arrives, it becomes authoritative for this
        // build and size-only captures stop.
        return g_BuildPresentation == ModelPreview::Presentation::Player &&
            g_LoggedNamedTextureMatch.load(std::memory_order_acquire);
    }

    void RecordPreviewRtCandidate(void* renderTarget, float width, float height)
    {
        if (!renderTarget || !g_BuildActive.load(std::memory_order_acquire) ||
            !IsPreviewCompositionSize(width, height))
            return;

        const std::uint32_t count = std::min<std::uint32_t>(
            g_PreviewRtCandidateCount.load(std::memory_order_acquire),
            static_cast<std::uint32_t>(PREVIEW_RT_CANDIDATE_CAPACITY));

        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (g_PreviewRtCandidates[i].load(std::memory_order_acquire) == renderTarget)
                return;
        }

        const std::uint32_t slot =
            g_PreviewRtCandidateCount.fetch_add(1, std::memory_order_acq_rel);

        if (slot >= PREVIEW_RT_CANDIDATE_CAPACITY)
            return;

        g_PreviewRtCandidates[slot].store(renderTarget, std::memory_order_release);

        if (slot == 0)
        {
            ULONGLONG expected = 0;
            if (g_PreviewFirstCandidateTick.compare_exchange_strong(
                expected, GetTickCount64(), std::memory_order_acq_rel))
            {
                std::printf("[preview] composition 1024x1024 +%llums\n",
                    static_cast<unsigned long long>(
                        PreviewBuildElapsedMs(g_PreviewFirstCandidateTick.load(
                            std::memory_order_acquire))));
                std::fflush(stdout);
            }
        }

    }

    void LogProbeToFile(std::uint32_t n, float width, float height, bool sizeCandidate,
        bool useNamedPlayerCapture, bool isPlayer, bool buildActive, unsigned defIndex)
    {
        char tempPath[MAX_PATH]{};
        if (GetTempPathA(MAX_PATH, tempPath) == 0)
            return;
        char logPath[MAX_PATH + 32]{};
        _snprintf_s(logPath, sizeof(logPath), _TRUNCATE, "%s%s", tempPath, CRYPT("evo_preview.log"));
        FILE* f = nullptr;
        if (fopen_s(&f, logPath, "a") != 0 || !f)
            return;
        const float aspect = (height != 0.0f) ? (width / height) : 0.0f;
        std::fprintf(f, "[probe #%u] %.1fx%.1f aspect=%.3f sizeCand=%d named=%d pres=%s build=%d def=%u\n",
            n + 1, width, height, aspect,
            sizeCandidate ? 1 : 0, useNamedPlayerCapture ? 1 : 0,
            isPlayer ? "player" : "weapon",
            buildActive ? 1 : 0, defIndex);
        std::fclose(f);
    }

    void ProbeLayerDescriptor(void* layerDesc, void* renderTarget)
    {
        if (!layerDesc || !g_BuildActive.load(std::memory_order_acquire))
            return;

        float width = 0.0f;
        float height = 0.0f;
        bool sizeCandidate = false;
        bool useNamedPlayerCapture = false;
        bool probed = false;
        __try
        {
            const auto* bytes = static_cast<const std::uint8_t*>(layerDesc);
            // acquireLayerRT reads dimensions at +0x1C/+0x20. The qword at +0x10
            // is numeric geometry/cache-key data, never a texture-name pointer.
            std::memcpy(&width, bytes + 0x1C, sizeof(width));
            std::memcpy(&height, bytes + 0x20, sizeof(height));
            sizeCandidate = IsPreviewCompositionSize(width, height);
            useNamedPlayerCapture = ShouldPreferNamedPlayerTexture();
            if (!PREVIEW_CAPTURE_DIAGNOSTIC_ONLY && sizeCandidate && !useNamedPlayerCapture)
                RecordPreviewRtCandidate(renderTarget, width, height);

            g_LayerDescriptorCandidateCount.fetch_add(1, std::memory_order_acq_rel);
            probed = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        if (probed)
        {
            const std::uint32_t n = g_LayerDescriptorCandidateCount.load(std::memory_order_acquire);
            // dimension diagnostic: first 30 probes per process go to file so a
            // layout shift (+0x1C/+0x20 stale) or threshold mismatch is visible
            // without a debugger. printf is invisible in-game.
            if (n <= 30)
            {
                LogProbeToFile(n - 1, width, height, sizeCandidate, useNamedPlayerCapture,
                    g_BuildPresentation == ModelPreview::Presentation::Player,
                    g_BuildActive.load(std::memory_order_acquire),
                    static_cast<unsigned>(g_BuildDefinitionIndex));
            }
        }
    }

    void StageSrvFromBinding()
    {
        void* binding = g_PreviewBinding.load(std::memory_order_acquire);

        if (!binding)
            return;

        ID3D11ShaderResourceView* view = ReadSrvFromBinding(binding, false);

        if (!view)
            view = ReadSrvFromBinding(binding, true);

        if (view)
            StageSrv(view);
    }

    // case-insensitive substring search. Panorama lowercases the session hex in
    // the realized vtex name (panorama_rt_..._107d405c1c_5.vtex) while our
    // build texture name uses uppercase hex (%llX), so strstr never matches.
    bool NameContainsInsensitive(const char* haystack, const char* needle)
    {
        if (!haystack || !needle || !*needle)
            return false;

        const std::size_t needleLen = std::strlen(needle);

        for (const char* h = haystack; *h; ++h)
        {
            std::size_t i = 0;

            for (; i < needleLen && h[i]; ++i)
            {
                const char hc = h[i];
                const char nc = needle[i];
                const char hcLow =
                    (hc >= 'A' && hc <= 'Z') ? static_cast<char>(hc + ('a' - 'A')) : hc;
                const char ncLow =
                    (nc >= 'A' && nc <= 'Z') ? static_cast<char>(nc + ('a' - 'A')) : nc;

                if (hcLow != ncLow)
                    break;
            }

            if (i == needleLen)
                return true;
        }

        return false;
    }

    ID3D11ShaderResourceView* __fastcall hkGetResourceView(
        void* textureManager, int** texture, char a3, char a4, const char* a5)
    {
        const GetResourceViewFn original = g_GetResourceViewHook.GetOriginal();
        if (!original)
            return nullptr;

        ID3D11ShaderResourceView* view = original(textureManager, texture, a3, a4, a5);
        if (!view ||
            !g_BuildActive.load(std::memory_order_acquire) ||
            g_BuildPresentation != ModelPreview::Presentation::Player)
            return view;

        bool nameMatches = false;
        char observedName[97]{};
        __try
        {
            if (texture && g_BuildTextureName[0] != '\0')
            {
                const auto textureFields = reinterpret_cast<const char***>(texture);
                const char** nameField = textureFields[1];
                const char* textureName = nameField ? nameField[0] : nullptr;
                if (textureName)
                {
                    std::strncpy(observedName, textureName, sizeof(observedName) - 1);
                    nameMatches = NameContainsInsensitive(observedName, g_BuildTextureName);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            nameMatches = false;
            observedName[0] = '\0';
        }

        const std::uint32_t diagnosticIndex =
            g_ResourceViewDiagnosticCount.fetch_add(1, std::memory_order_acq_rel);
        if (diagnosticIndex < 16)
        {
            std::printf("[ evo ] preview resource view #%u: texture=%p srv=%p a3=%d a4=%d a5=%p name='%s' expected='%s'\n",
                diagnosticIndex + 1, texture, view, static_cast<int>(a3), static_cast<int>(a4),
                a5, observedName, g_BuildTextureName);
            std::fflush(stdout);
        }

        if (std::strstr(observedName, "preview") ||
            std::strstr(observedName, "composition"))
        {
            const std::uint32_t interestingIndex =
                g_ResourceViewInterestingCount.fetch_add(1, std::memory_order_acq_rel);
            if (interestingIndex < 12)
            {
                std::printf("[ evo ] preview resource view named candidate #%u: srv=%p a4=%d name='%s' expected='%s'\n",
                    interestingIndex + 1, view, static_cast<int>(a4), observedName, g_BuildTextureName);
                std::fflush(stdout);
            }
        }

        if (nameMatches)
        {
            if (!g_LoggedNamedTextureMatch.exchange(true, std::memory_order_acq_rel))
            {
                std::printf("[ evo ] preview named composition SRV matched: timeMs=%llu name=%s srv=%p generation=%u\n",
                    static_cast<unsigned long long>(PreviewWallClockMs()),
                    g_BuildTextureName,
                    view,
                    g_ActiveGeneration.load(std::memory_order_acquire));
                std::fflush(stdout);
            }
            StageSrv(view, true);
        }

        return view;
    }

    // read the current composition without blocking Present. The staging copy is
    // mapped with DO_NOT_WAIT, so an unfinished GPU copy simply gets checked on
    // the next frame. Sampling a coarse grid keeps the CPU check small while still
    // rejecting the all-clear portrait frame and observing the idle sequence.
    bool InspectPlayerContent(
        ID3D11ShaderResourceView* view,
        bool& hasContent,
        bool& changed,
        float& averageBrightness)
    {
        hasContent = false;
        changed = false;
        averageBrightness = 0.0f;
        if (!view || !g_Device || !g_Context)
            return false;

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        if (!resource)
            return false;

        ID3D11Texture2D* sourceTexture = nullptr;
        const HRESULT queryResult = resource->QueryInterface(
            __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&sourceTexture));
        resource->Release();
        if (FAILED(queryResult) || !sourceTexture)
            return false;

        D3D11_TEXTURE2D_DESC sourceDesc{};
        sourceTexture->GetDesc(&sourceDesc);
        const bool supportedFormat =
            sourceDesc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
            sourceDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            sourceDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
            sourceDesc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
            sourceDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
            sourceDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        if (!supportedFormat || sourceDesc.SampleDesc.Count != 1)
        {
            sourceTexture->Release();
            return false;
        }

        const bool sourceChanged = g_PlayerContentSource != sourceTexture;
        const bool descChanged =
            !g_PlayerContentReadback ||
            g_PlayerContentReadbackDesc.Width != sourceDesc.Width ||
            g_PlayerContentReadbackDesc.Height != sourceDesc.Height ||
            g_PlayerContentReadbackDesc.Format != sourceDesc.Format;
        if (sourceChanged || descChanged)
        {
            if (g_PlayerContentReadback)
            {
                g_PlayerContentReadback->Release();
                g_PlayerContentReadback = nullptr;
            }
            if (g_PlayerContentSource)
            {
                g_PlayerContentSource->Release();
                g_PlayerContentSource = nullptr;
            }

            D3D11_TEXTURE2D_DESC readbackDesc = sourceDesc;
            readbackDesc.MipLevels = 1;
            readbackDesc.ArraySize = 1;
            readbackDesc.Usage = D3D11_USAGE_STAGING;
            readbackDesc.BindFlags = 0;
            readbackDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            readbackDesc.MiscFlags = 0;
            readbackDesc.SampleDesc.Count = 1;
            readbackDesc.SampleDesc.Quality = 0;
            if (FAILED(g_Device->CreateTexture2D(
                &readbackDesc, nullptr, &g_PlayerContentReadback)))
            {
                sourceTexture->Release();
                return false;
            }
            g_PlayerContentReadbackDesc = readbackDesc;
            g_PlayerContentSource = sourceTexture;
            sourceTexture = nullptr;
            g_PlayerContentReadbackPending = false;
            g_PlayerPreviousContentFingerprintValid = false;
            g_PlayerContentFrames.store(0, std::memory_order_release);
        }

        if (sourceTexture)
            sourceTexture->Release();

        if (!g_PlayerContentReadbackPending)
        {
            g_Context->CopyResource(g_PlayerContentReadback, g_PlayerContentSource);
            g_PlayerContentReadbackPending = true;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT mapResult = g_Context->Map(
            g_PlayerContentReadback, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (mapResult == DXGI_ERROR_WAS_STILL_DRAWING)
            return true; // supported, but this frame's copy has not completed yet.
        if (FAILED(mapResult))
        {
            g_PlayerContentReadbackPending = false;
            return false;
        }
        g_PlayerContentReadbackPending = false;

        std::uint64_t fingerprint = 1469598103934665603ull;
        unsigned int visibleSamples = 0;
        unsigned int opaqueSamples = 0;
        std::uint64_t brightnessSum = 0;
        const auto* pixels = static_cast<const std::uint8_t*>(mapped.pData);
        for (std::uint32_t y = sourceDesc.Height / 4; y < sourceDesc.Height * 3 / 4; y += 16)
        {
            const auto* row = pixels + static_cast<std::size_t>(y) * mapped.RowPitch;
            for (std::uint32_t x = sourceDesc.Width / 4; x < sourceDesc.Width * 3 / 4; x += 16)
            {
                const std::uint8_t* pixel = row + static_cast<std::size_t>(x) * 4;
                const std::uint8_t maxRgb = (std::max)({ pixel[0], pixel[1], pixel[2] });
                if (pixel[3] > 8)
                {
                    ++opaqueSamples;
                    brightnessSum += (static_cast<unsigned int>(pixel[0]) + pixel[1] + pixel[2]) / 3;
                }
                if (maxRgb > 28 && pixel[3] > 8)
                    ++visibleSamples;
                for (unsigned int channel = 0; channel < 4; ++channel)
                {
                    fingerprint ^= pixel[channel];
                    fingerprint *= 1099511628211ull;
                }
            }
        }
        g_Context->Unmap(g_PlayerContentReadback, 0);

        if (opaqueSamples != 0)
            averageBrightness = static_cast<float>(brightnessSum) / static_cast<float>(opaqueSamples);
        hasContent = visibleSamples >= 4;
        changed = hasContent && g_PlayerPreviousContentFingerprintValid &&
            fingerprint != g_PlayerPreviousContentFingerprint;
        if (hasContent)
        {
            std::uint32_t frames = g_PlayerContentFrames.load(std::memory_order_acquire);
            frames = changed ? frames + 1 : 1;
            g_PlayerContentFrames.store(frames, std::memory_order_release);
            g_PlayerContentFingerprint.store(fingerprint, std::memory_order_release);
        }
        else
        {
            g_PlayerContentFrames.store(0, std::memory_order_release);
        }
        g_PlayerPreviousContentFingerprint = fingerprint;
        g_PlayerPreviousContentFingerprintValid = hasContent;
        return true;
    }

    void PromoteStagedSrvIfReady()
    {
        if (SkinChanger::IsUpdatePending())
            return;

        const std::uint64_t buildRevision =
            g_BuildRevision.load(std::memory_order_acquire);

        const std::uint64_t latestRevision =
            ModelPreviewItem::GetLatestRevision();

        // never publish an intermediate candidate that became obsolete while it was
        // building. The main-thread state machine will discard it and consume the
        // newest queued protobuf instead.
        if (buildRevision == 0 ||
            (latestRevision != 0 && buildRevision != latestRevision))
        {
            return;
        }

        ID3D11ShaderResourceView* staged =
            g_StagedTexture.load(std::memory_order_acquire);

        if (!staged)
            return;

        const std::uint32_t generation =
            g_ActiveGeneration.load(std::memory_order_acquire);

        if (g_StagedGeneration.load(std::memory_order_acquire) != generation)
            return;

        const ULONGLONG stagedAt =
            g_StagedTextureAt.load(std::memory_order_acquire);

        const ULONGLONG now = GetTickCount64();

        if (!stagedAt)
            return;

        if (g_BuildPresentation == ModelPreview::Presentation::Player)
        {
            // a moving fallback character is still the wrong agent. Publish only
            // when the preview player's active model matches this request.
            if (!g_BuildPlayerModelVerified.load(std::memory_order_acquire))
                return;
            const ULONGLONG buildStartedAt =
                g_BuildStartedAt.load(std::memory_order_acquire);
            if (!buildStartedAt)
                return;
            const bool capReached = now - buildStartedAt >= PLAYER_CONTENT_GATE_CAP_MS;
            const ULONGLONG sequenceIssuedAt =
                g_PlayerSequenceIssuedAt.load(std::memory_order_acquire);
            const ULONGLONG playerCapturedAt =
                g_CurrentPreviewPlayerCapturedAt.load(std::memory_order_acquire);
            const bool currentBuildPlayerCaptured =
                playerCapturedAt != 0 && playerCapturedAt >= buildStartedAt;
            const bool sequenceIssued = sequenceIssuedAt && sequenceIssuedAt >= buildStartedAt;
            if ((!sequenceIssued || !currentBuildPlayerCaptured) && !capReached)
                return;

            bool hasContent = false;
            bool changed = false;
            float averageBrightness = 0.0f;
            const bool contentObservable = InspectPlayerContent(staged, hasContent, changed, averageBrightness);
            (void)changed;
            const bool contentReady = contentObservable && hasContent &&
                g_PlayerContentFrames.load(std::memory_order_acquire) >= PLAYER_CONTENT_GATE_FRAMES;

            // materials and lighting can settle after the first moving frames.
            // keep sampling the same panel rather than recreating it: a second
            // panel can bind the engine's default character for this item ID.
            constexpr float DARK_PLAYER_PREVIEW_BRIGHTNESS = 48.0f;
            if (contentReady && averageBrightness < DARK_PLAYER_PREVIEW_BRIGHTNESS &&
                now - buildStartedAt < PLAYER_DIM_SETTLE_MS)
                return;

            if (contentReady && !g_LoggedPlayerContentReady.exchange(true, std::memory_order_acq_rel))
            {
                std::printf("[preview] content ready +%llums (frames=%u brightness=%.1f)\n",
                    static_cast<unsigned long long>(now - buildStartedAt),
                    g_PlayerContentFrames.load(std::memory_order_acquire), averageBrightness);
                std::fflush(stdout);
            }

            // content is the normal promotion signal. The cap must always release
            // a staged candidate, including when a build signal or readback fails.
            if (!contentReady && !capReached)
                return;
            if (capReached && !contentReady)
                std::printf("[preview] content gate cap +%llums (content-ready=%s observable=%s sequence=%s player=%s)\n",
                    static_cast<unsigned long long>(now - buildStartedAt),
                    hasContent ? "yes" : "no", contentObservable ? "yes" : "no",
                    sequenceIssued ? "yes" : "no", currentBuildPlayerCaptured ? "yes" : "no");
        }
        else
        {
            const ULONGLONG warmupMs = g_BuildComplexCosmetics.load(std::memory_order_acquire)
                ? COMPLEX_SWAP_WARMUP_MS
                : SIMPLE_SWAP_WARMUP_MS;
            if (now - stagedAt < warmupMs)
                return;
        }

        // recheck immediately before publishing. Request() runs on the render/UI
        // thread too, so this closes the practical race where a new committed state
        // arrives between the first revision check and the SRV exchange below.
        if (buildRevision != ModelPreviewItem::GetLatestRevision())
            return;

        staged = g_StagedTexture.exchange(nullptr, std::memory_order_acq_rel);

        if (!staged)
            return;

        const std::uint32_t width =
            g_StagedTextureWidth.exchange(0, std::memory_order_acq_rel);

        const std::uint32_t height =
            g_StagedTextureHeight.exchange(0, std::memory_order_acq_rel);

        g_StagedTextureAt.store(0, std::memory_order_release);
        g_StagedGeneration.store(0, std::memory_order_release);

        // publish presentation and texture as one logical frame. Mark it invalid while
        // replacing the SRV so a concurrent GetFrame() can only see the old complete
        // publication or the new complete publication, never a cross-presentation mix.
        g_PublishedPresentationValid.store(false, std::memory_order_release);

        ID3D11ShaderResourceView* previous =
            g_CurrentTexture.exchange(staged, std::memory_order_acq_rel);

        g_CurrentTextureWidth.store(width, std::memory_order_release);
        g_CurrentTextureHeight.store(height, std::memory_order_release);
        g_PublishedPresentation.store(g_BuildPresentation, std::memory_order_release);
        g_PublishedDefinitionIndex.store(g_BuildDefinitionIndex, std::memory_order_release);
        g_PromotedGeneration.store(generation, std::memory_order_release);
        g_PublishedPresentationValid.store(true, std::memory_order_release);
        SetPreviewStatus(ModelPreview::Status::Ready);

        if (previous)
            previous->Release();

        g_BuildPromoted.store(true, std::memory_order_release);
    }

    constexpr std::ptrdiff_t PANEL_RENDER_HANDLE_OFFSET = 0x8D0;
    constexpr std::ptrdiff_t COMPOSITE_OWNER_OFFSET = 0x608;

    // CCompositeMaterialOwner is a secondary base of C_BaseModelEntity. Weapon
    // classes override its virtuals, so each derived class has its own secondary-base
    // vtable. The Complete Object Locator is the reliable way to validate +0x608.
    bool HasCompositeMaterialOwner(void* entity)
    {
        if (!entity)
            return false;

        __try
        {
            auto* bytes = static_cast<std::uint8_t*>(entity);
            const std::uintptr_t entityVtable = *reinterpret_cast<const std::uintptr_t*>(bytes);
            const std::uintptr_t ownerVtable = *reinterpret_cast<const std::uintptr_t*>(bytes + COMPOSITE_OWNER_OFFSET);

            if (!entityVtable || !ownerVtable)
                return false;

            const std::uintptr_t entityCol = *reinterpret_cast<const std::uintptr_t*>(entityVtable - sizeof(std::uintptr_t));
            const std::uintptr_t ownerCol = *reinterpret_cast<const std::uintptr_t*>(ownerVtable - sizeof(std::uintptr_t));

            if (!entityCol || !ownerCol)
                return false;

            const std::uint32_t entitySignature = *reinterpret_cast<const std::uint32_t*>(entityCol + 0x00);
            const std::uint32_t entityOffset = *reinterpret_cast<const std::uint32_t*>(entityCol + 0x04);
            const std::uint32_t entityTypeDescriptorRva = *reinterpret_cast<const std::uint32_t*>(entityCol + 0x0C);
            const std::uint32_t ownerSignature = *reinterpret_cast<const std::uint32_t*>(ownerCol + 0x00);
            const std::uint32_t ownerOffset = *reinterpret_cast<const std::uint32_t*>(ownerCol + 0x04);
            const std::uint32_t ownerTypeDescriptorRva = *reinterpret_cast<const std::uint32_t*>(ownerCol + 0x0C);

            return entitySignature == 1 && ownerSignature == 1 &&
                entityOffset == 0 && ownerOffset == COMPOSITE_OWNER_OFFSET &&
                entityTypeDescriptorRva != 0 && entityTypeDescriptorRva == ownerTypeDescriptorRva;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void* ResolvePreviewEntityFromPanel(void* panel)
    {
        if (!panel || !I::GameEntity || !I::GameEntity->Instance)
            return nullptr;

        __try
        {
            const std::int32_t rawHandle = *reinterpret_cast<const std::int32_t*>(
                static_cast<std::uint8_t*>(panel) + PANEL_RENDER_HANDLE_OFFSET);

            if (rawHandle == -1 || rawHandle == -2)
                return nullptr;

            return I::GameEntity->Instance->Get<void>(rawHandle & ENT_ENTRY_MASK);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    void ReleasePreviewCompositeForZeroStickerTransition()
    {
        if (!g_ZeroStickerReleasePending.exchange(false, std::memory_order_acq_rel))
            return;

        void* entity = ResolvePreviewEntityFromPanel(g_Item3dPanel.load(std::memory_order_acquire));

        if (!entity || !g_ReleaseCompositeMaterials || !HasCompositeMaterialOwner(entity))
            return;

        __try
        {
            // the sticker builder returns without replacing the old material when the
            // list becomes empty. Releasing the current preview owner's composites first
            // lets the derived weapon callback reapply the clean material immediately.
            g_ReleaseCompositeMaterials(
                static_cast<std::uint8_t*>(entity) + COMPOSITE_OWNER_OFFSET,
                true);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void __fastcall hkPreviewStickerInModelPanel(void* inventoryApi, const char* itemId, int slot, void* panel)
    {
        const PreviewStickerInModelPanelFn original = g_PreviewStickerInModelPanelHook.GetOriginal();

        if (!original)
            return;

        if (panel && g_PreviewPanelCaptureArmed.exchange(false, std::memory_order_acq_rel))
            g_Item3dPanel.store(panel, std::memory_order_release);

        original(inventoryApi, itemId, slot, panel);
    }

    void CaptureKnownPreviewRenderTarget(void* renderTarget)
    {
        if (PREVIEW_CAPTURE_DIAGNOSTIC_ONLY || !renderTarget ||
            ShouldPreferNamedPlayerTexture() ||
            (g_BuildPresentation == ModelPreview::Presentation::Player &&
                g_LoggedNamedTextureMatch.load(std::memory_order_acquire)) ||
            !IsPreviewRtCandidate(renderTarget) ||
            !g_BuildActive.load(std::memory_order_acquire))
            return;

        const std::uint32_t probeIndex =
            g_BuildCaptureProbeCount.fetch_add(1, std::memory_order_acq_rel);

        __try
        {
            auto* bytes = static_cast<std::uint8_t*>(renderTarget);
            // panorama.dll's CreateRenderTargets accesses and writes its ResourceBinding
            // at this offset (confirmed from the installed build's disassembly).
            void* binding = *reinterpret_cast<void**>(bytes + 0x98);

            if (!binding)
            {
                if (probeIndex < 4)
                {
                    std::printf("[ evo ] preview candidate has no ResourceBinding yet: target=%p binding=null\n",
                        renderTarget);
                    std::fflush(stdout);
                }
                return;
            }

            ID3D11ShaderResourceView* view = ReadSrvFromBinding(binding, false);
            if (!view)
                view = ReadSrvFromBinding(binding, true);
            if (!view)
            {
                if (probeIndex < 16)
                {
                    std::printf("[ evo ] preview candidate SRV unresolved #%u timeMs=%llu target=%p binding=%p\n",
                        probeIndex + 1,
                        static_cast<unsigned long long>(PreviewWallClockMs()),
                        renderTarget, binding);
                    std::fflush(stdout);
                }
                return;
            }

            g_PreviewBinding.store(binding, std::memory_order_release);
            g_PreviewRenderTarget.store(renderTarget, std::memory_order_release);
            if (!g_LoggedMatchedRenderTarget.exchange(true, std::memory_order_acq_rel))
            {
                std::uint32_t width = 0;
                std::uint32_t height = 0;
                DescribeSrv(view, width, height);
                const ULONGLONG matchedAt = GetTickCount64();
                g_PreviewRenderTargetMatchedTick.store(matchedAt, std::memory_order_release);
                std::printf("[preview] render target matched +%llums\n",
                    static_cast<unsigned long long>(PreviewBuildElapsedMs(matchedAt)));
                std::fflush(stdout);
                std::printf("[ evo ] preview render target matched: target=%p binding=%p srv=%p texture=%ux%u\n",
                    renderTarget, binding, view, width, height);
                std::fflush(stdout);
            }
            StageSrv(view);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return;
        }
    }

    void __fastcall hkCreatePanoramaRenderTargets(void* renderTarget)
    {
        const std::uint32_t callIndex =
            g_CreateRenderTargetCallbackCount.fetch_add(1, std::memory_order_acq_rel);
        if (callIndex == 0)
        {
            std::printf("[ evo ] preview CreateRenderTargets first callback: target=%p\n", renderTarget);
            std::fflush(stdout);
        }

        const CreatePanoramaRenderTargetsFn original =
            g_CreatePanoramaRenderTargetsHook.GetOriginal();

        if (!original)
            return;

        original(renderTarget);
        // acquireLayerRT returns this same render-target object. Match by pointer
        // identity and retry after its binding has been initialized.
        CaptureKnownPreviewRenderTarget(renderTarget);
    }

    void* __fastcall hkAcquirePanoramaLayerRT(void* cache, void* layerDesc)
    {
        const std::uint32_t callIndex =
            g_AcquireLayerRtCallbackCount.fetch_add(1, std::memory_order_acq_rel);
        if (callIndex == 0)
        {
            std::printf("[ evo ] preview AcquireLayerRT first callback: timeMs=%llu cache=%p layer=%p\n",
                static_cast<unsigned long long>(PreviewWallClockMs()), cache, layerDesc);
            std::fflush(stdout);
        }

        const AcquirePanoramaLayerRTFn original =
            g_AcquirePanoramaLayerRTHook.GetOriginal();

        if (!original)
            return nullptr;

        void* renderTarget = original(cache, layerDesc);
        ProbeLayerDescriptor(layerDesc, renderTarget);
        CaptureKnownPreviewRenderTarget(renderTarget);
        return renderTarget;
    }

    PanoramaPanel2D* SafeReadPanel(PanoramaPanel2D** panelPointer)
    {
        if (!panelPointer)
            return nullptr;

        __try
        {
            return *panelPointer;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    PanoramaUiPanel* SafeGetUiPanel(PanoramaPanel2D* panel)
    {
        if (!panel)
            return nullptr;

        __try
        {
            return panel->uiPanel;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    PanoramaUiPanel* GetActiveContext()
    {
        const bool inGame =
            I::EngineClient &&
            I::EngineClient->connected() &&
            I::IsInGame();

        PanoramaPanel2D* root = nullptr;

        if (inGame)
            root = SafeReadPanel(g_HudPanelPointer);

        if (!root)
            root = SafeReadPanel(g_MainMenuPanelPointer);

        if (!root)
            root = SafeReadPanel(g_HudPanelPointer);

        return SafeGetUiPanel(root);
    }

    const char* ContextKindName(PanoramaUiPanel* context)
    {
        if (!context)
            return "none";

        __try
        {
            if (g_HudPanelPointer &&
                SafeGetUiPanel(SafeReadPanel(g_HudPanelPointer)) == context)
                return "hud";

            if (g_MainMenuPanelPointer &&
                SafeGetUiPanel(SafeReadPanel(g_MainMenuPanelPointer)) == context)
                return "mainmenu";
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        return "unknown";
    }

    bool IsInGameContext()
    {
        return I::EngineClient &&
            I::EngineClient->connected() &&
            I::IsInGame();
    }

    ULONGLONG PreviewBuildElapsedMs(ULONGLONG now)
    {
        const ULONGLONG startedAt =
            g_BuildStartedAt.load(std::memory_order_acquire);
        if (startedAt == 0 || now < startedAt)
            return 0;
        return now - startedAt;
    }

    void ResetPreviewBuildTiming(ULONGLONG buildStartedAt)
    {
        (void)buildStartedAt;
        g_PreviewFirstCandidateTick.store(0, std::memory_order_release);
        g_PreviewRenderTargetMatchedTick.store(0, std::memory_order_release);
    }

    // a panel parented under a hidden root never lays out (0x0, no composition
    // layer) no matter how often it is rebuilt. If the active root produced
    // nothing, the only remaining move is trying the other root.
    PanoramaUiPanel* GetAlternateContext(PanoramaUiPanel* current)
    {
        PanoramaUiPanel* hud = SafeGetUiPanel(SafeReadPanel(g_HudPanelPointer));
        PanoramaUiPanel* menu = SafeGetUiPanel(SafeReadPanel(g_MainMenuPanelPointer));

        if (current && hud && current == hud && menu)
            return menu;

        if (current && menu && current == menu && hud)
            return hud;

        return nullptr;
    }

    bool RunScript(PanoramaUiPanel* context, const char* script)
    {
        if (!context || !script || !g_UiEnginePointer || !g_RunScript)
            return false;

        __try
        {
            PanoramaUiEngine* engine = *g_UiEnginePointer;

            if (!engine)
                return false;

            static std::atomic_bool loggedFirstRunScriptCall{ false };
            if (!loggedFirstRunScriptCall.exchange(true, std::memory_order_acq_rel))
            {
                std::printf("[ evo ] preview RunScript first call: engine=%p context=%p function=%p\n",
                    engine, context, reinterpret_cast<void*>(g_RunScript));
                std::fflush(stdout);
            }

            static const char originFile = '\0';
            g_RunScript(engine, context, script, &originFile, 1);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            static std::atomic_bool loggedRunScriptException{ false };
            if (!loggedRunScriptException.exchange(true, std::memory_order_acq_rel))
            {
                std::printf("[ evo ] preview RunScript call raised an access violation\n");
                std::fflush(stdout);
            }
            return false;
        }
    }

bool CreatePanel(
        PanoramaUiPanel* context,
        const char* panelId,
        const char* textureName,
        std::uint64_t itemId,
        std::uint32_t definitionIndex,
        ModelPreview::Presentation presentation,
        const std::string& modelPath,
        bool counterTerrorist,
        bool inGameContext,
        int captureStickerSlot)
    {
        if (presentation == ModelPreview::Presentation::Player)
            ResetCurrentPreviewPlayerCapture();

        char script[18432]{};

        const float rotationX = g_RotationX.load(std::memory_order_acquire);
        const float rotationY = g_RotationY.load(std::memory_order_acquire);
        // use the buy-menu portrait scene and bind the model at creation, as
        // mapPlayerPreviewPanel expects. Reassigning it later emits a resource
        // warning and can leave the preview player's composition empty.
        // ui/buy_menu has the loadout CT camera. The inferred T variant does
        // not exist and leaves the menu portrait empty for terrorist agents.
        (void)counterTerrorist;
        constexpr const char* playerCamera = "cam_loadoutmenu_ct";

        const int written = std::snprintf(
            script,
            sizeof(script),
            R"JS((function(){
const root=$.GetContextPanel();
function previewDiag(message){}
previewDiag('script start');

if(typeof InventoryAPI==='undefined'){
    previewDiag('stopped: InventoryAPI unavailable in this panel context');
    return;
}

if(typeof GameInterfaceAPI==='undefined' || typeof GameInterfaceAPI.GetSettingString!=='function'){
    previewDiag('stopped: GameInterfaceAPI.GetSettingString unavailable in this panel context');
    return;
}

const panelId='%s';
const containerId=panelId+'_container';
const textureName='%s';
const itemId=BigInt('%llu');
const definitionIndex=%u;
const rotationX=%f;
const rotationY=%f;
const playerPreview=%s;
const playerModel='%s';
const playerTeam='%s';
const playerSequence=playerTeam==='ct' ?
    'ct_main_menu_rifle_awp_lookat' : 't_main_menu_rifle02_idle_awp_galil';
const playerCamera='%s';
const inGameContext=%s;
const captureStickerSlot=%d;

let validItemId=false;
try{validItemId=InventoryAPI.IsValidItemID(itemId);}catch(e){
    previewDiag('stopped: IsValidItemID threw '+String(e));
}
if(!validItemId){
    previewDiag('stopped: InventoryAPI rejected temporary item ID '+String(itemId));
    return;
}

previewDiag('request accepted: '+(playerPreview?'player':'weapon')+' model='+playerModel+' texture='+textureName);

function createContainer(){
    // keep the render-only panel on-screen at a tiny non-zero opacity so Panorama
    // does not cull the composition layer, but zero brightness so the on-screen
    // copy renders black and never leaks into the game HUD. the captured
    // composition texture is unaffected by this display-time filter.
    const containerStyle=playerPreview ?
        'width: 1024px; height: 1024px; opacity: 0.01; brightness: 0.0; wash-color: #00000000; position: 0px 0px 0px; z-index: -99999;' :
        'width: %upx; height: %upx; opacity: 0.01; brightness: 0.0; wash-color: #00000000; x: 0px; y: 0px; z-index: -99999;';
    const container=$.CreatePanel('Panel',root,containerId,{
        hittest:false,
        style:containerStyle
    });

    if(container){
        container.hittest=false;
        container.hittestchildren=false;
        previewDiag('container created: '+containerId);
    }else{
        previewDiag('container creation returned null: '+containerId);
    }

    return container;
}

function configurePanel(panel){
    if(!panel){
        return;
    }

    panel.hittest=false;
    panel.hittestchildren=false;

    try{
        if(typeof panel.SetRenderInterval==='function'){
            panel.SetRenderInterval(1);
        }
    }catch(e){
    }

    panel.SetAttributeString('Evo_model_preview_source','native-model-preview');

    try{
        // The faux inventory ID resolves the selected agent. Hide the map so
        // the portrait contains only the character.
        panel.SetHideStaticGeometry(true);
        previewDiag('static geometry hide enabled');
        panel.SetHideParticles(true);
        previewDiag('particle hide enabled');
        panel.SetTransparentBackground(true);
        previewDiag('transparent background enabled');
    }catch(e){
    }
}

function applyRotation(panel,entityName){
    if(!panel){
        return;
    }

    try{
        panel.SetRotation(rotationX,rotationY,0.0);
    }catch(e){
    }

    if(entityName){
        try{
            panel.FireEntityInput(entityName,'SetAngles',String(rotationY)+' '+String(rotationX)+' 0');
        }catch(e){
        }
    }
}

function createPlayerPreview(){
    if(!playerModel){
        previewDiag('stopped: player model path is empty');
        return;
    }

    const container=createContainer();

    if(!container){
        return;
    }

    const playerMap='ui/buy_menu';
    previewDiag('player preview map='+playerMap+' camera='+playerCamera);
    const panel=$.CreatePanel('MapPlayerPreviewPanel',container,panelId,{
        'require-composition-layer':true,
        'composition-layer-texture-name':textureName,
        'transparent-background':false,
        map:playerMap,
        camera:playerCamera,
        playermodel:playerModel,
        pose_sequence:playerSequence,
        playername:'vanity_character',
        animgraphcharactermode:'main-menu',
        player:true,
        mouse_rotate:true,
        sync_spawn_addons:true,
        'pin-fov':'vertical',
        csm_split_plane0_distance_override:'120.0',
        hittest:false,
        style:'width: 100%%; height: 100%%; opacity: 1.0; brightness: 1.35;'
    });

    if(!panel){
        previewDiag('MapPlayerPreviewPanel creation returned null: '+panelId);
        try{container.DeleteAsync(0.0);}catch(e){}
        return;
    }

    previewDiag('MapPlayerPreviewPanel created: '+panelId);

    panel.Data().loadedMap=playerMap;
    panel.Data().itemId=itemId;
    panel.hittest=false;
    panel.hittestchildren=false;

    // No weapon is equipped on purpose: the agent preview renders unarmed.
    // (Previously an AWP placeholder was equipped here via EquipPlayerWithItem.)

    // Pose sequence is already supplied in the creation attributes. Issue the
    // explicit sequence immediately as well; native promotion waits for this
    // script call, the current build's player constructor, and changing pixels.
    try{
        panel.SetReadyForDisplay(true);
        if(typeof panel.PlaySequence==='function')
            panel.PlaySequence(playerSequence);
        previewDiag('agent sequence issued: '+playerSequence);

        // Keep the named composition layer alive while its asynchronous render
        // target settles. Toggle only opacity by a tiny amount; do not restart
        // the model or animation graph. Also reports time-of-death: container
        // alive + panel dead means the panel self-destructed (scene failure);
        // both dead means the parent wiped our subtree.
        let keepAliveFlip=false;
        const bornAt=Date.now();
        let keepAliveDeathLogged=false;
        const keepPreviewAlive=()=>{
            try{
                if(!panel || !panel.IsValid()){
                    if(!keepAliveDeathLogged){
                        keepAliveDeathLogged=true;
                        let containerState='?';
                        try{containerState=(container && container.IsValid())?'alive':'dead';}catch(e){}
                        let foundState='?';
                        try{foundState=root.FindChildTraverse(panelId)?'found':'gone';}catch(e){}
                        previewDiag('keep-alive lost panel after '+String(Date.now()-bornAt)+
                            'ms container='+containerState+' find='+foundState);
                    }
                    return;
                }
                panel.SetReadyForDisplay(true);
                keepAliveFlip=!keepAliveFlip;
                panel.style.opacity=keepAliveFlip?'1.0':'0.999';
                $.Schedule(0.25,keepPreviewAlive);
            }catch(e){
                previewDiag('preview keep-alive stopped: '+String(e));
            }
        };
        $.Schedule(0.25,keepPreviewAlive);
        previewDiag('composition keep-alive scheduled');

        // Differential probe: reports whether the portrait scene itself is alive
        // in this UI context (menu vs in-match). Everything is typeof-guarded;
        // unknown methods are reported, never called blindly.
        const probePanelState=(label)=>{
            try{
                let containerState='?';
                try{containerState=(container && container.IsValid())?'alive':'dead';}catch(e){}
                if(!panel || !panel.IsValid()){
                    previewDiag(label+': panel invalid container='+containerState);
                    return;
                }
                const bits=[];
                bits.push('valid=true');
                try{bits.push('type='+panel.paneltype);}catch(e){}
                try{
                    const pos=panel.GetPositionWithinWindow();
                    bits.push('pos='+Math.round(pos.x)+','+Math.round(pos.y));
                }catch(e){bits.push('pos=?');}
                try{bits.push('size='+panel.actuallayoutwidth+'x'+panel.actuallayoutheight);}catch(e){}
                try{bits.push('visible='+panel.visible);}catch(e){}
                try{bits.push('opacity='+panel.style.opacity);}catch(e){}
                try{bits.push('children='+panel.GetChildCount());}catch(e){}
                const methods=['IsReadyForDisplay','GetMapName','GetActiveCamera','GetPlayerModelName',
                    'GetPreviewPlayer','HasCompositionLayer','GetCompositionLayerTextureName',
                    'BIsChildOfPanel','IsVisible'];
                for(const m of methods){
                    try{bits.push(m+'='+(typeof panel[m]));}catch(e){}
                }
                try{
                    if(typeof panel.IsReadyForDisplay==='function')
                        bits.push('ready='+panel.IsReadyForDisplay());
                }catch(e){bits.push('ready=?');}
                try{
                    if(typeof panel.GetMapName==='function')
                        bits.push('map='+panel.GetMapName());
                }catch(e){bits.push('map=?');}
                try{
                    if(typeof panel.GetActiveCamera==='function')
                        bits.push('cam='+panel.GetActiveCamera());
                }catch(e){bits.push('cam=?');}
                try{
                    const ctx=$.GetContextPanel();
                    bits.push('ctx='+ctx.id+':'+ctx.paneltype);
                }catch(e){}
                previewDiag(label+': '+bits.join(' '));
            }catch(e){
                previewDiag(label+' probe threw '+String(e));
            }
        };
        try{
            $.Schedule(1.5,()=>probePanelState('player state @1.5s'));
            $.Schedule(4.0,()=>probePanelState('player state @4s'));
        }catch(e){}
    }catch(e){
        previewDiag('delayed preview startup scheduling threw '+String(e));
    }
    previewDiag('player preview setup complete: '+panelId);
}

function getMapName(){
    // The main-menu movie scene can render its map without an item spawn. Use
    // the dedicated inspect scene while the user is at the main menu.
    if(!inGameContext){
        return 'warehouse_vanity';
    }

    let mapName=GameInterfaceAPI.GetSettingString('ui_inspect_bkgnd_map');

    if(!mapName || mapName==='mainmenu'){
        mapName='warehouse';
    }

    if(!mapName.endsWith('_vanity')){
        mapName=mapName+'_vanity';
    }

    return mapName;
}

function bindItem(panel,ready){
    if(!panel || !panel.IsValid()){
        return;
    }

    const panoramaItemId=String(itemId);
    panel.Data().itemId=panoramaItemId;
    panel.Data().active_item_idx=0;

    try{
        panel.SetActiveItem(0);
        // Panorama's item-preview binding consumes a decimal item-id string. BigInt
        // works for InventoryAPI, but is not a supported argument type for this panel
        // method; the swallowed conversion error otherwise leaves only the vanity map.
        panel.SetItemItemId(panoramaItemId,'');
    }catch(e){
    }

    applyRotation(panel,'item');

    try{
        panel.SetReadyForDisplay(ready);
    }catch(e){
    }
}

function createWeaponPreview(){
    const mapName=getMapName();

    const container=createContainer();

    if(!container){
        return;
    }

    const panel=$.CreatePanel('MapItemPreviewPanel',container,panelId,{
        'require-composition-layer':'true',
        'composition-layer-texture-name':textureName,
        'transparent-background':'false',
        'disable-depth-of-field':'false',
        hide_while_waiting_for_composite_materials:'true',
        'pin-fov':'vertical',
        camera:'cam_default',
        player:'true',
        map:mapName,
        initial_entity:'item',
        mouse_rotate:'false',
        rotation_limit_x:'360',
        rotation_limit_y:'90',
        auto_rotate_x:'0',
        auto_rotate_y:'0',
        auto_rotate_period_x:'15',
        auto_rotate_period_y:'25',
        auto_recenter:false,
        panzoom_enabled:'true',
        tabindex:'auto',
        selectionpos:'auto',
        style:'width: 100%%; height: 100%%; opacity: 1.0;'
    });

    if(!panel){
        try{container.DeleteAsync(0.0);}catch(e){}
        return;
    }

    configurePanel(panel);
    panel.Data().loadedMap=mapName;

    try{
        panel.SetReadyForDisplay(false);
    }catch(e){
    }

    // Capture the native CUI_Item3dPanel before binding the item. Once bound, CS2 can
    // skip PreviewStickerInModelPanel when the cached sticker kit already matches, which
    // would leave us without the panel pointer needed for the final-sticker cleanup.
    if(captureStickerSlot>=0){
        try{
            if(typeof InventoryAPI.PreviewStickerInModelPanel==='function'){
                InventoryAPI.PreviewStickerInModelPanel(String(itemId),captureStickerSlot,panel);
            }
        }catch(e){
        }
    }

    // Bind exactly once. Repeated SetItemItemId calls restart/overlap Source 2's
    // asynchronous composite-material work and can transiently drop stickers or show
    // the base weapon. The panel's native waiting flag handles the unfinished period.
    bindItem(panel,true);

    for(let i=0;i<=10;i++){
        const suffix=i===0?'':String(i);

        if(i!==0){
            panel.FireEntityInput('light_item'+suffix,'Disable');
            panel.FireEntityInput('light_item_new'+suffix,'Disable');
        }else{
            panel.FireEntityInput('light_item_new','Disable');
        }
    }

    try{
        const category=InventoryAPI.GetLoadoutCategory(itemId);

        if(category==='secondary'){
            panel.SetCSMSplitPlane0DistanceOverride(30.0);
        }else if(category==='smg'){
            panel.SetCSMSplitPlane0DistanceOverride(40.0);
        }else if(category==='rifle'){
            panel.SetCSMSplitPlane0DistanceOverride(55.0);
        }

        if(mapName==='warehouse_vanity' || mapName==='de_train_vanity' || mapName==='ui/acknowledge_item'){
            panel.SetBarnlightShadowScaleOverride(1.0);
        }else{
            panel.SetBarnlightShadowScaleOverride(4.0);
        }
    }catch(e){
        previewDiag('weapon panel setup warning: '+String(e));
    }

    function getWeaponCamera(){
        let defName='';

        try{
            defName=InventoryAPI.GetItemDefinitionName(itemId);
        }catch(e){
        }

        const cameras={
            weapon_awp:'7',
            weapon_aug:'3',
            weapon_sg556:'4',
            weapon_ssg08:'6',
            weapon_ak47:'4',
            weapon_m4a1_silencer:'6',
            weapon_famas:'4',
            weapon_g3sg1:'5',
            weapon_galilar:'3',
            weapon_m4a1:'4',
            weapon_scar20:'5',
            weapon_mp5sd:'3',
            weapon_xm1014:'4',
            weapon_m249:'6',
            weapon_ump45:'3',
            weapon_bizon:'3',
            weapon_mag7:'3',
            weapon_nova:'5',
            weapon_sawedoff:'3',
            weapon_negev:'5',
            weapon_usp_silencer:'2',
            weapon_elite:'2',
            weapon_tec9:'2',
            weapon_revolver:'2',
            weapon_c4:'3',
            weapon_taser:'0'
        };

        if(cameras[defName]!==undefined){
            return cameras[defName];
        }

        let category='';

        try{
            category=InventoryAPI.GetLoadoutCategory(itemId);
        }catch(e){
        }

        if(category==='secondary'){
            return '0';
        }

        if(category==='smg'){
            return '2';
        }

        return '3';
    }

    const camera=getWeaponCamera();

    try{
        panel.TransitionToCamera('cam_'+camera,0);
    }catch(e){
    }
}

function createNow(){
    if(root.FindChildTraverse(panelId) || root.FindChildTraverse(containerId)){
        return;
    }

    if(playerPreview){
        createPlayerPreview();
    }else{
        createWeaponPreview();
    }
}

try{
    createNow();
}catch(e){
    previewDiag('createNow threw '+String(e));
}
})();)JS",
panelId,
            textureName,
            static_cast<unsigned long long>(itemId),
            definitionIndex,
            rotationX,
rotationY,
presentation == ModelPreview::Presentation::Player ? "true" : "false",
modelPath.c_str(),
counterTerrorist ? "ct" : "t",
playerCamera,
inGameContext ? "true" : "false",
captureStickerSlot,
PREVIEW_PANEL_WIDTH,
PREVIEW_PANEL_HEIGHT);

        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(script))
            return false;

        static std::atomic_uint32_t loggedPanelCount{ 0 };
        const std::uint32_t panelIndex = loggedPanelCount.fetch_add(1, std::memory_order_acq_rel);
        if (panelIndex < 4)
        {
            std::printf("[ evo ] preview CreatePanel request #%u timeMs=%llu: presentation=%s itemId=%llu panel=%s texture=%s model=%s context=%p root=%s\n",
                panelIndex + 1,
                static_cast<unsigned long long>(PreviewWallClockMs()),
                presentation == ModelPreview::Presentation::Player ? "player" : "weapon",
                static_cast<unsigned long long>(itemId), panelId, textureName,
                modelPath.c_str(), context, ContextKindName(context));
            std::fflush(stdout);
        }

        const bool scriptCalled = RunScript(context, script);
        if (scriptCalled && presentation == ModelPreview::Presentation::Player)
            g_PlayerSequenceIssuedAt.store(GetTickCount64(), std::memory_order_release);
        if (panelIndex < 4)
        {
            std::printf("[ evo ] preview CreatePanel RunScript result: %s\n", scriptCalled ? "called" : "failed");
            std::fflush(stdout);
        }
        return scriptCalled;
    }

    bool ApplyRotation(PanoramaUiPanel* context, const char* panelId, ModelPreview::Presentation presentation, float rotationX, float rotationY)
    {
        if (!context || !panelId || !*panelId)
            return false;

        const bool playerPreview = presentation == ModelPreview::Presentation::Player;

        if (playerPreview)
        {
            // CUI_Player3dPanel has no continuous SetRotation method. Drive the
            // constructor-captured preview player's CGameSceneNode local yaw directly
            // and mark the transform dirty so Source 2 rebuilds its world transform.
            return ApplyPlayerSceneNodeRotation(rotationX);
        }

        char script[1536]{};

        const int written = std::snprintf(
            script,
            sizeof(script),
            R"JS((function(){
const p=$.GetContextPanel().FindChildTraverse('%s');
if(!p||!p.IsValid())return;
const yaw=%f;
const pitch=%f;
try{p.SetRotation(yaw,pitch,0.0);}catch(e){}
try{p.SetRotation(yaw,pitch);}catch(e){}
try{p.FireEntityInput('item','SetAngles',String(pitch)+' '+String(yaw)+' 0');}catch(e){}
})();)JS",
panelId,
rotationX,
rotationY);

        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(script))
            return false;

        return RunScript(context, script);
    }

    bool ParkPanel(PanoramaUiPanel* context, const char* panelId)
    {
        if (!context || !panelId || !*panelId)
            return false;

        char script[1024]{};

        const int written = std::snprintf(
            script,
            sizeof(script),
            R"JS((function(){
const root=$.GetContextPanel();
const panelId='%s';
const p=root.FindChildTraverse(panelId);
const c=root.FindChildTraverse(panelId+'_container');
if(p && p.IsValid()){
    try{p.SetReadyForDisplay(false);}catch(e){}
}
if(c && c.IsValid()){
    try{c.style.visibility='collapse';}catch(e){}
}else if(p && p.IsValid()){
    try{p.style.visibility='collapse';}catch(e){}
}
})();)JS",
panelId);

        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(script))
            return false;

        return RunScript(context, script);
    }

    void DeletePanel(PanoramaUiPanel* context, const char* panelId)
    {
        // retired: DeleteAsync into the panorama UI from our threads raced UI
        // teardown (same class as the removed RetireHud script: deterministic
        // main-thread AV on menu close / tab switches with a build in flight).
        // surrounding state cleanup still runs; orphaned hidden panels are
        // reclaimed by the engine's own UI teardown. Creation/rotation/park
        // scripts are untouched (non-destructive, run with the menu open).
        (void)context;
        (void)panelId;
    }

    void ResetActiveFrame()
    {
        // invalidate the publication metadata first so GetFrame() can never associate
        // an old presentation's texture with a newly-requested presentation.
        g_PublishedPresentationValid.store(false, std::memory_order_release);
        ClearPreviewRtCandidates();
        g_LayerDescriptorCandidateCount.store(0, std::memory_order_release);
        g_BuildCaptureProbeCount.store(0, std::memory_order_release);
        g_LoggedMatchedRenderTarget.store(false, std::memory_order_release);
        g_LoggedNamedTextureMatch.store(false, std::memory_order_release);
        g_PreviewBinding.store(nullptr, std::memory_order_release);
        ClearStagedFrame();

        ID3D11ShaderResourceView* previous =
            g_CurrentTexture.exchange(nullptr, std::memory_order_acq_rel);

        g_CurrentTextureWidth.store(0, std::memory_order_release);
        g_CurrentTextureHeight.store(0, std::memory_order_release);
        g_PublishedDefinitionIndex.store(0, std::memory_order_release);
        g_PromotedGeneration.store(0, std::memory_order_release);

        if (previous)
            previous->Release();
    }

    template <typename T>
    void RemoveHookIfInstalled(T& hook)
    {
        if (hook.IsHooked())
            hook.Restore();
    }

    // interface-anchored RunScript resolution: the live UI engine object is a
    // CUIEngineSource2 whose vtable slot 77 is RunScript (verified: "RunScript"
    // profile scopes plus v8 Isolate/HandleScope/Context enter). Kept in a
    // helper without C++ objects so SEH can guard the foreign vtable read.
    RunScriptFn ResolveRunScriptFromEngineVtable(PanoramaUiEngine** uiEnginePointer)
    {
        if (!uiEnginePointer)
            return nullptr;

        __try
        {
            constexpr std::size_t kRunScriptVtableSlot = 77;

            void* engine = *reinterpret_cast<void**>(uiEnginePointer);

            if (!engine)
                return nullptr;

            void* slot = (*reinterpret_cast<void***>(engine))[kRunScriptVtableSlot];

            MEMORY_BASIC_INFORMATION slotInfo{};
            if (slot &&
                VirtualQuery(slot, &slotInfo, sizeof(slotInfo)) == sizeof(slotInfo) &&
                slotInfo.State == MEM_COMMIT &&
                (slotInfo.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0)
            {
                return reinterpret_cast<RunScriptFn>(slot);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }

        return nullptr;
    }

}

bool ModelPreviewPanorama::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!device || !context)
        return false;

    Shutdown();

    g_PanelSessionId =
        (static_cast<std::uint64_t>(GetTickCount64()) << 16) ^
        static_cast<std::uint64_t>(GetCurrentProcessId());

    g_Device = device;
    g_Context = context;
    g_Device->AddRef();
    g_Context->AddRef();

    // pointer patterns may resolve MULTI (e.g. MainMenu x4). Route them via
    // getFirstValidPointer (RIP-target validated); function hooks below stay
    // strict-unique. PreOffsets match the GetAbsoluteAddress call below.
    const std::uint8_t* uiEnginePattern = Sigs::Get("UiEnginePointer");
    if (!uiEnginePattern)
        uiEnginePattern = Sigs::GetFirstValidPointer("UiEnginePointer", 7);
    const std::uint8_t* mainMenuPattern = Sigs::Get("MainMenuPanelPointer");
    if (!mainMenuPattern)
        mainMenuPattern = Sigs::GetFirstValidPointer("MainMenuPanelPointer", 5);
    const std::uint8_t* hudPattern = Sigs::Get("HudPanelPointer");
    if (!hudPattern)
        hudPattern = Sigs::GetFirstValidPointer("HudPanelPointer", 3);
    const std::uint8_t* runScriptPattern = Sigs::Get("RunPanoramaScript");

    std::printf("[ evo ] preview signatures: ui=%s mainMenu=%s hud=%s runScript=%s\n",
        uiEnginePattern ? "found" : "missing",
        mainMenuPattern ? "found" : "missing",
        hudPattern ? "found" : "missing",
        runScriptPattern ? "found" : "missing");
    std::fflush(stdout);

    if (uiEnginePattern)
        g_UiEnginePointer = reinterpret_cast<PanoramaUiEngine**>(M::GetAbsoluteAddress(const_cast<std::uint8_t*>(uiEnginePattern), 7));

    if (mainMenuPattern)
        g_MainMenuPanelPointer = reinterpret_cast<PanoramaPanel2D**>(M::GetAbsoluteAddress(const_cast<std::uint8_t*>(mainMenuPattern), 5));

    if (hudPattern)
        g_HudPanelPointer = reinterpret_cast<PanoramaPanel2D**>(M::GetAbsoluteAddress(const_cast<std::uint8_t*>(hudPattern), 3));

    if (runScriptPattern)
        g_RunScript = reinterpret_cast<RunScriptFn>(const_cast<std::uint8_t*>(runScriptPattern));

    // interface-anchored fallback if the byte signature drifts again.
    if (!g_RunScript)
    {
        g_RunScript = ResolveRunScriptFromEngineVtable(g_UiEnginePointer);

        if (g_RunScript)
        {
            std::printf("[ evo ] preview runScript resolved from CUIEngineSource2 vtable slot 77\n");
            std::fflush(stdout);
        }
    }

    if (!g_UiEnginePointer || !g_RunScript || (!g_MainMenuPanelPointer && !g_HudPanelPointer))
    {
        std::printf("[ evo ] preview initialization stopped: uiPointer=%p runScript=%p mainMenu=%p hud=%p\n",
            g_UiEnginePointer, reinterpret_cast<void*>(g_RunScript),
            g_MainMenuPanelPointer, g_HudPanelPointer);
        std::fflush(stdout);
        Shutdown();
        SetPreviewStatus(ModelPreview::Status::MissingPatterns);
        return false;
    }

    if (!ModelPreviewItem::Initialize())
    {
        std::printf("[ evo ] preview initialization stopped: native preview item bindings failed\n");
        std::fflush(stdout);
        Shutdown();
        SetPreviewStatus(ModelPreview::Status::MissingPatterns);
        return false;
    }

    const std::uint8_t* constructorPattern = Sigs::Get("PreviewPlayerConstructor");
    void* constructorAddress = constructorPattern ? const_cast<std::uint8_t*>(constructorPattern) : nullptr;

    // fallback recipe points inside the ctor; rewind to function start.
    // strcmp, not pointer equality: inline constexpr strings may not share
    // one address across translation units on every toolchain.
    {
        const char* used = Sigs::UsedRecipe("PreviewPlayerConstructor");
        if (constructorAddress && used && std::strcmp(used, Patterns::PreviewPlayerConstructorFallback) == 0)
            constructorAddress = static_cast<std::uint8_t*>(constructorAddress) - PREVIEW_PLAYER_CONSTRUCTOR_FALLBACK_BACK_OFFSET;
    }

    if (constructorAddress)
    {
        MEMORY_BASIC_INFORMATION memoryInfo{};
        const bool executableTarget =
            VirtualQuery(constructorAddress, &memoryInfo, sizeof(memoryInfo)) == sizeof(memoryInfo) &&
            memoryInfo.State == MEM_COMMIT &&
            (memoryInfo.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;

        if (executableTarget)
            g_PreviewPlayerConstructorHook.Add(constructorAddress, reinterpret_cast<void*>(&hkPreviewPlayerConstructor));
    }

    const std::uint8_t* previewStickerInModelPanelPattern = Sigs::Get("PreviewStickerInModelPanel");

    g_ReleaseCompositeMaterials = Sigs::GetAs<ReleaseCompositeMaterialsFn>("ReleaseCompositeMaterials");

    if (previewStickerInModelPanelPattern)
    {
        g_PreviewStickerInModelPanelHook.Add(
            const_cast<std::uint8_t*>(previewStickerInModelPanelPattern),
            reinterpret_cast<void*>(&hkPreviewStickerInModelPanel));
    }

    const std::uint8_t* createRenderTargetsPattern = Sigs::Get("PanoramaCreateRenderTargets");

    const std::uint8_t* acquireLayerRTPattern = Sigs::Get("PanoramaAcquireLayerRt");
    const std::uint8_t* getResourceViewPattern = Sigs::Get("TextureManagerGetResourceView");
    // function hooks must stay exactly-1-hit. No first-match fallback here:
    // hooking the wrong copy of a MULTI prologue is a crash. If this goes
    // MULTI, narrow the sig (longer bytes + trailing immediate) per runbook;
    // size-based capture remains available while the hook is unresolved.

    if (getResourceViewPattern)
    {
        const bool installed = g_GetResourceViewHook.Add(
            const_cast<std::uint8_t*>(getResourceViewPattern),
            reinterpret_cast<void*>(&hkGetResourceView));
        g_NamedTextureHookInstalled.store(installed, std::memory_order_release);
    }

    if (!createRenderTargetsPattern)
    {
        std::printf("[ evo ] preview initialization stopped: render-target signature missing\n");
        std::fflush(stdout);
        Shutdown();
        SetPreviewStatus(ModelPreview::Status::MissingPatterns);
        return false;
    }

    if (!g_CreatePanoramaRenderTargetsHook.Add(
        const_cast<std::uint8_t*>(createRenderTargetsPattern),
        reinterpret_cast<void*>(&hkCreatePanoramaRenderTargets)))
    {
        std::printf("[ evo ] preview initialization stopped: render-target hook install failed\n");
        std::fflush(stdout);
        Shutdown();
        SetPreviewStatus(ModelPreview::Status::MissingPatterns);
        return false;
    }

    // optional cache-hit hook; the creation hook remains sufficient if unavailable.
    if (acquireLayerRTPattern)
    {
        g_AcquirePanoramaLayerRTHook.Add(
            const_cast<std::uint8_t*>(acquireLayerRTPattern),
            reinterpret_cast<void*>(&hkAcquirePanoramaLayerRT));
    }

    std::printf("[ evo ] preview composition capture: %s\n",
        g_NamedTextureHookInstalled.load(std::memory_order_acquire)
            ? "dedicated layer-texture capture; named hook bonus-only"
            : "dedicated layer-texture capture; named hook unavailable");
    std::fflush(stdout);

    g_Initialized.store(true, std::memory_order_release);
    SetPreviewStatus(ModelPreview::Status::WaitingForRequest);
    g_CreateRenderTargetCallbackCount.store(0, std::memory_order_release);
    g_AcquireLayerRtCallbackCount.store(0, std::memory_order_release);
    g_BuildCaptureProbeCount.store(0, std::memory_order_release);
    g_LayerDescriptorCandidateCount.store(0, std::memory_order_release);
    g_LoggedStagedSrv.store(false, std::memory_order_release);
    g_LoggedMatchedRenderTarget.store(false, std::memory_order_release);

    std::printf("[ evo ] preview initialized: uiPointer=%p runScript=%p createRenderTargets=%p acquireLayerRt=%s\n",
        g_UiEnginePointer, reinterpret_cast<void*>(g_RunScript),
        const_cast<std::uint8_t*>(createRenderTargetsPattern),
        acquireLayerRTPattern ? "found" : "missing (optional)");
    std::fflush(stdout);

    return true;
}

void ModelPreviewPanorama::Shutdown()
{
    g_Initialized.store(false, std::memory_order_release);

    // do not call Panorama RunScript from the DLL unload thread. All V8 interaction
    // is confined to ProcessMainThread(); the hidden preview panel can be discarded by
    // Panorama/root teardown naturally during unload.
    g_PanelActive.store(false, std::memory_order_release);
    g_CurrentPanelParked.store(false, std::memory_order_release);
    SetPreviewStatus(ModelPreview::Status::Uninitialized);

    ResetActiveFrame();

    RemoveHookIfInstalled(g_GetResourceViewHook);
    g_NamedTextureHookInstalled.store(false, std::memory_order_release);
    RemoveHookIfInstalled(g_AcquirePanoramaLayerRTHook);
    RemoveHookIfInstalled(g_CreatePanoramaRenderTargetsHook);
    RemoveHookIfInstalled(g_PreviewPlayerConstructorHook);
    RemoveHookIfInstalled(g_PreviewStickerInModelPanelHook);

    if (g_PlayerContentReadback)
    {
        g_PlayerContentReadback->Release();
        g_PlayerContentReadback = nullptr;
    }
    if (g_PlayerContentSource)
    {
        g_PlayerContentSource->Release();
        g_PlayerContentSource = nullptr;
    }
    g_PlayerContentReadbackDesc = {};
    g_PlayerContentReadbackPending = false;
    g_PlayerContentFrames.store(0, std::memory_order_release);
    g_PlayerContentFingerprint.store(0, std::memory_order_release);
    g_LoggedPlayerContentReady.store(false, std::memory_order_release);
    g_PlayerPreviousContentFingerprint = 0;
    g_PlayerPreviousContentFingerprintValid = false;
    g_PlayerSequenceIssuedAt.store(0, std::memory_order_release);

    ModelPreviewItem::Shutdown();

    if (g_Context)
    {
        g_Context->Release();
        g_Context = nullptr;
    }

    if (g_Device)
    {
        g_Device->Release();
        g_Device = nullptr;
    }

    g_UiEnginePointer = nullptr;
    g_MainMenuPanelPointer = nullptr;
    g_HudPanelPointer = nullptr;
    g_RunScript = nullptr;

    g_CurrentContext = nullptr;
    g_AppliedDefinitionIndex = 0;
    g_AppliedItemId = 0;
    g_AppliedRevision = 0;
    g_AppliedComplexCosmetics = false;
    g_AppliedPresentation = ModelPreview::Presentation::Weapon;
    g_PanelSessionId = 0;
    g_CurrentPanelId[0] = '\0';

    g_BuildContext = nullptr;
    g_BuildPanelId[0] = '\0';
    g_BuildTextureName[0] = '\0';
    g_BuildModelPath[0] = '\0';
    g_RetryForRevision = 0;
    g_BuildRetryCount = 0;
    g_ForcedBuildContext = nullptr;
    g_LastWorkingMenuRoot = nullptr;
    g_LastWorkingInGameRoot = nullptr;
    g_PreviewFirstCandidateTick.store(0, std::memory_order_release);
    g_PreviewRenderTargetMatchedTick.store(0, std::memory_order_release);
    g_BuildDefinitionIndex = 0;
    g_BuildItemId = 0;
    g_BuildRevision.store(0, std::memory_order_release);
    g_BuildComplexCosmeticsValue = false;
    g_BuildPresentation = ModelPreview::Presentation::Weapon;
    g_BuildComplexCosmetics.store(false, std::memory_order_release);
    g_BuildActive.store(false, std::memory_order_release);
    g_BuildPromoted.store(false, std::memory_order_release);
    g_BuildWasPrewarm = false;
    g_BuildCounterTerrorist = false;
    g_BuildInGame = false;
    g_MenuPrewarmAttempted = false;
    g_MenuPrewarmActive = false;
    g_MenuPrewarmDefinitionIndex = 0;
    g_AgentModelsPrecached = false;
    g_RetireReleaseAt = 0;

    g_RotationX.store(0.0f, std::memory_order_release);
    g_RotationY.store(0.0f, std::memory_order_release);
    g_RotationDirty.store(false, std::memory_order_release);
    g_CurrentPreviewPlayer.store(nullptr, std::memory_order_release);
    g_CurrentPreviewPlayerVtable.store(nullptr, std::memory_order_release);
    g_CurrentPreviewPlayerGeneration.store(0, std::memory_order_release);
    g_CurrentPreviewPlayerCapturedAt.store(0, std::memory_order_release);
    g_PlayerRotationObservedGeneration = 0;
    g_PlayerRotationSceneNode = nullptr;
    g_PlayerPreviewBaseYaw = 0.0f;
    g_PlayerPreviewBaseYawValid = false;
    g_PlayerPreviewLastTargetYaw = 0.0f;
    g_PlayerPreviewLastTargetYawValid = false;
    g_PlayerRotationStableSince = 0;
    g_PlayerRotationStableYaw = 0.0f;
    g_PlayerRotationStableYawValid = false;

    g_PublishedPresentation.store(ModelPreview::Presentation::Weapon, std::memory_order_release);
    g_PublishedPresentationValid.store(false, std::memory_order_release);

    g_RequestedDefinitionIndex.store(0, std::memory_order_release);
    g_RequestedPresentation.store(ModelPreview::Presentation::Weapon, std::memory_order_release);
    g_LastRequestAt.store(0, std::memory_order_release);
    g_ActiveGeneration.store(0, std::memory_order_release);
    g_PromotedGeneration.store(0, std::memory_order_release);
    g_FreezeRequested.store(false, std::memory_order_release);
    g_FreezeComplete.store(false, std::memory_order_release);
    g_ResetFrameRequested.store(false, std::memory_order_release);

    g_Item3dPanel.store(nullptr, std::memory_order_release);
    g_PanelCaptureStickerSlot.store(-1, std::memory_order_release);
    g_PreviewPanelCaptureArmed.store(false, std::memory_order_release);
    g_ZeroStickerReleasePending.store(false, std::memory_order_release);
    g_LastEffectiveStickerCount.store(0, std::memory_order_release);
    g_LastStickerDefinitionIndex.store(0, std::memory_order_release);
    g_ReleaseCompositeMaterials = nullptr;
}

void ModelPreviewPanorama::ProcessMainThread()
{
    if (!g_Initialized.load(std::memory_order_acquire))
        return;

    // startup fragility: precaching models and building panorama panels from
    // the client thread while the engine initializes corrupts shared UI state
    // (deterministic main-thread AV seconds after inject). Touch nothing until
    // the user presses Delete at least once.
    if (!Menu::UserEngaged())
        return;

    // close-transition fragility: advancing panel builds or touching preview
    // objects while the menu (and its UI context) is closed races teardown
    // (deterministic main-thread AV on close with a build in flight). Park
    // everything except passive observation while closed; stored requests and
    // staged captures resume on reopen.
    if (!Menu::IsOpen())
        return;

    ReleasePreviewCompositeForZeroStickerTransition();

    const ULONGLONG now = GetTickCount64();
    UpdateBuildPlayerModelIdentity(now);
    if (g_BuildActive.load(std::memory_order_acquire) &&
        g_BuildPresentation == ModelPreview::Presentation::Player &&
        !g_BuildPlayerModelVerified.load(std::memory_order_acquire))
    {
        const ULONGLONG startedAt = g_BuildStartedAt.load(std::memory_order_acquire);
        if (startedAt && now - startedAt >= 1500 &&
            !g_BuildPlayerIdentityLogged.load(std::memory_order_acquire) &&
            !g_BuildPlayerUnavailableLogged.exchange(true, std::memory_order_acq_rel))
            WriteAgentPreviewIdentity("unavailable", g_BuildModelPath, "");
    }

    // automatic model prewarming removed: precaching every agent and queuing
    // a startup agent build touched engine UI/model state without any user
    // action and stranded mid-flight builds across menu closes (a standing
    // main-thread crash suspect). Builds now start only from explicit user
    // selection while the menu is open; per-request precache retries cover
    // first selections.

    if (g_MenuPrewarmActive)
    {
        if (IsInGameContext() ||
            g_RequestedPresentation.load(std::memory_order_acquire) != ModelPreview::Presentation::Player ||
            g_RequestedDefinitionIndex.load(std::memory_order_acquire) != g_MenuPrewarmDefinitionIndex)
        {
            g_MenuPrewarmActive = false;
        }
        else
        {
            // keep the hidden startup composition alive until the agent tab is
            // opened. A later explicit request takes over this lease.
            g_LastRequestAt.store(now, std::memory_order_release);
        }
    }

    const ULONGLONG lastRequest = g_LastRequestAt.load(std::memory_order_acquire);

    if (g_RetireReleaseAt != 0 && now >= g_RetireReleaseAt)
    {
        g_RetireReleaseAt = 0;
        ModelPreviewItem::ReleaseForNextRequest();
    }

    if (!lastRequest || now - lastRequest > REQUEST_TIMEOUT_MS)
    {
        PanoramaUiPanel* activeContext = GetActiveContext();

        if (g_BuildActive.exchange(false, std::memory_order_acq_rel) &&
            g_BuildContext == activeContext)
        {
            DeletePanel(g_BuildContext, g_BuildPanelId);
        }

        if (g_PanelActive.exchange(false, std::memory_order_acq_rel) &&
            g_CurrentContext == activeContext)
        {
            DeletePanel(g_CurrentContext, g_CurrentPanelId);
        }

        g_BuildPromoted.store(false, std::memory_order_release);
        g_BuildComplexCosmetics.store(false, std::memory_order_release);
        g_CurrentPanelParked.store(false, std::memory_order_release);

        g_CurrentContext = nullptr;
        g_BuildContext = nullptr;

        g_AppliedDefinitionIndex = 0;
            g_AppliedItemId = 0;
        g_AppliedRevision = 0;
        g_AppliedComplexCosmetics = false;
        g_AppliedPresentation = ModelPreview::Presentation::Weapon;

        g_BuildDefinitionIndex = 0;
        g_BuildItemId = 0;
        g_BuildRevision.store(0, std::memory_order_release);
        g_BuildComplexCosmeticsValue = false;
        g_BuildPresentation = ModelPreview::Presentation::Weapon;

        g_CurrentPanelId[0] = '\0';
            g_BuildPanelId[0] = '\0';
        g_BuildTextureName[0] = '\0';
        g_BuildModelPath[0] = '\0';
        g_RetryForRevision = 0;
        g_BuildRetryCount = 0;
        g_ForcedBuildContext = nullptr;

        g_RetireReleaseAt = 0;
        g_PreviewBinding.store(nullptr, std::memory_order_release);
        g_Item3dPanel.store(nullptr, std::memory_order_release);
        g_PanelCaptureStickerSlot.store(-1, std::memory_order_release);
        g_PreviewPanelCaptureArmed.store(false, std::memory_order_release);
        g_ZeroStickerReleasePending.store(false, std::memory_order_release);
        g_LastEffectiveStickerCount.store(0, std::memory_order_release);
        g_LastStickerDefinitionIndex.store(0, std::memory_order_release);
        ClearStagedFrame();

        g_ResetFrameRequested.store(true, std::memory_order_release);
        ModelPreviewItem::ReleaseForNextRequest();
        SetPreviewStatus(ModelPreview::Status::WaitingForRequest);
        return;
    }

    // hold player yaw every main-thread update, not only while the mouse is moving.
    // the preview animation can rewrite local yaw between updates, so the requested
    // rotation has to be reapplied while the player preview is active.
    const bool playerPreviewActive =
        (g_PanelActive.load(std::memory_order_acquire) &&
            g_AppliedPresentation == ModelPreview::Presentation::Player) ||
        (g_BuildActive.load(std::memory_order_acquire) &&
            g_BuildPresentation == ModelPreview::Presentation::Player);

    if (playerPreviewActive)
        ApplyPlayerSceneNodeRotation(g_RotationX.load(std::memory_order_acquire));

    // freeze the current preview while the live weapon is refreshing. Both paths touch
    // custom-material state, so keep the last completed SRV visible until the replacement
    // preview has finished building.
    if (SkinChanger::IsUpdatePending())
    {
        const std::uint64_t latestRevision = ModelPreviewItem::GetLatestRevision();
        const bool hasPendingPreviewChange =
            latestRevision != 0 && latestRevision != g_AppliedRevision;

        if (hasPendingPreviewChange &&
            g_CurrentTexture.load(std::memory_order_acquire) &&
            g_PanelActive.load(std::memory_order_acquire) &&
            !g_CurrentPanelParked.load(std::memory_order_acquire))
        {
            // Request() normally performs this snapshot immediately from Present. Keep
            // this fallback in case the request arrived before a valid displayed SRV.
            if (!g_FreezeComplete.load(std::memory_order_acquire))
            {
                g_FreezeRequested.store(true, std::memory_order_release);
            }
            else
            {
                PanoramaUiPanel* activeContext = GetActiveContext();

                if (g_CurrentContext &&
                    activeContext &&
                    g_CurrentContext == activeContext &&
                    g_CurrentPanelId[0] != '\0')
                {
                    ParkPanel(g_CurrentContext, g_CurrentPanelId);
                    g_CurrentPanelParked.store(true, std::memory_order_release);
                    g_FreezeComplete.store(false, std::memory_order_release);

                }
            }
        }

        if (g_CurrentTexture.load(std::memory_order_acquire))
            SetPreviewStatus(ModelPreview::Status::Ready);
        else
            SetPreviewStatus(ModelPreview::Status::WaitingForItem);

        return;
    }

    PanoramaUiPanel* context = g_ForcedBuildContext
        ? g_ForcedBuildContext
        : GetActiveContext();

    // fast path: the root that produced the last promoted player frame in
    // this environment is overwhelmingly likely to still be the visible one,
    // so skip the dead first attempt instead of paying the realize timeout on
    // every select. Menu and in-game caches are separate: menu prefers
    // mainmenu while in-game prefers hud.
    if (!g_ForcedBuildContext &&
        g_RequestedPresentation.load(std::memory_order_acquire) ==
            ModelPreview::Presentation::Player)
    {
        const bool inGameFastPath = IsInGameContext();
        const char* cachedRoot = inGameFastPath
            ? g_LastWorkingInGameRoot
            : g_LastWorkingMenuRoot;

        if (cachedRoot)
        {
            PanoramaUiPanel* preferred =
                std::strcmp(cachedRoot, "mainmenu") == 0
                ? SafeGetUiPanel(SafeReadPanel(g_MainMenuPanelPointer))
                : SafeGetUiPanel(SafeReadPanel(g_HudPanelPointer));

            if (preferred)
                context = preferred;
        }
    }

    if (!context)
    {
        SetPreviewStatus(ModelPreview::Status::WaitingForPanel);
        return;
    }

    // a newer request can arrive while the hidden candidate is still compositing. Drop
    // that candidate, keep the current frame visible and let ProcessPending build the
    // latest request instead.
    if (g_BuildActive.load(std::memory_order_acquire))
    {
        const std::uint64_t buildRevision =
            g_BuildRevision.load(std::memory_order_acquire);

        const std::uint64_t latestRevision =
            ModelPreviewItem::GetLatestRevision();

        if (buildRevision != 0 &&
            latestRevision != 0 &&
            buildRevision != latestRevision)
        {
            const bool staleWasComplex = g_BuildComplexCosmeticsValue;

            if (g_BuildContext == context && g_BuildPanelId[0] != '\0')
                DeletePanel(g_BuildContext, g_BuildPanelId);

            const ULONGLONG graceMs =
                staleWasComplex ? COMPLEX_RETIRE_GRACE_MS : SIMPLE_RETIRE_GRACE_MS;

            g_BuildPromoted.store(false, std::memory_order_release);
            g_BuildActive.store(false, std::memory_order_release);
            g_BuildComplexCosmetics.store(false, std::memory_order_release);
            g_BuildComplexCosmeticsValue = false;
            g_BuildPresentation = ModelPreview::Presentation::Weapon;
            g_BuildContext = nullptr;
            g_BuildPanelId[0] = '\0';
            g_BuildTextureName[0] = '\0';
            g_BuildDefinitionIndex = 0;
        g_BuildItemId = 0;
            g_BuildRevision.store(0, std::memory_order_release);
            g_PreviewBinding.store(nullptr, std::memory_order_release);
            ClearStagedFrame();

            // deleteAsync retires the scene asynchronously. Keep the temp-item slot locked
            // for a short grace period so rapid sticker edits cannot reuse it while the
            // discarded scene still references its material state.
            const ULONGLONG releaseAt = now + graceMs;
            if (g_RetireReleaseAt == 0 || releaseAt > g_RetireReleaseAt)
                g_RetireReleaseAt = releaseAt;

            if (g_CurrentTexture.load(std::memory_order_acquire))
                SetPreviewStatus(ModelPreview::Status::Ready);
            else
                SetPreviewStatus(ModelPreview::Status::WaitingForItem);

            return;
        }
    }

    if (g_BuildPromoted.exchange(false, std::memory_order_acq_rel))
    {
        const bool oldWasComplex = g_AppliedComplexCosmetics;
        const bool hadOldPanel = g_PanelActive.load(std::memory_order_acquire);

        if (hadOldPanel &&
            g_CurrentContext &&
            g_CurrentContext == g_BuildContext &&
            g_CurrentPanelId[0] != '\0')
        {
            DeletePanel(g_CurrentContext, g_CurrentPanelId);
        }

        g_CurrentContext = g_BuildContext;
        g_AppliedDefinitionIndex = g_BuildDefinitionIndex;
        g_AppliedItemId = g_BuildItemId;
        g_AppliedRevision = g_BuildRevision.load(std::memory_order_acquire);
        g_AppliedComplexCosmetics = g_BuildComplexCosmeticsValue;
        g_AppliedPresentation = g_BuildPresentation;

        strncpy_s(g_CurrentPanelId, sizeof(g_CurrentPanelId), g_BuildPanelId, _TRUNCATE);

        g_PanelActive.store(true, std::memory_order_release);
        g_CurrentPanelParked.store(false, std::memory_order_release);

        // remember which root produced this frame in this environment so the
        // next build in the same environment tries it first instead of paying
        // the realize timeout on every select. Panel reuse note: a different
        // agent model requires recreating the MapPlayerPreviewPanel because
        // playermodel/sequence are bound at creation; identical requests skip
        // the rebuild entirely via needsCandidate below.
        if (g_AppliedPresentation == ModelPreview::Presentation::Player)
        {
            const char* workingRoot = ContextKindName(g_BuildContext);

            if (workingRoot && (std::strcmp(workingRoot, "hud") == 0 ||
                std::strcmp(workingRoot, "mainmenu") == 0))
            {
                if (IsInGameContext())
                    g_LastWorkingInGameRoot = workingRoot;
                else
                    g_LastWorkingMenuRoot = workingRoot;
            }
        }
        std::printf("[preview] ready +%llums (root=%s panel=%s)\n",
            static_cast<unsigned long long>(PreviewBuildElapsedMs(GetTickCount64())),
            ContextKindName(g_BuildContext),
            g_CurrentPanelId);
        std::fflush(stdout);
        if (g_BuildWasPrewarm)
        {
            std::printf("[preview] prewarm finished +%llums (def=%u root=%s)\n",
                static_cast<unsigned long long>(PreviewBuildElapsedMs(GetTickCount64())),
                static_cast<unsigned int>(g_AppliedDefinitionIndex),
                ContextKindName(g_BuildContext));
            std::fflush(stdout);
        }
        else if (g_AppliedPresentation == ModelPreview::Presentation::Player)
        {
            std::printf("[preview] promoted on content in +%llums (cap %llums)\n",
                static_cast<unsigned long long>(PreviewBuildElapsedMs(GetTickCount64())),
                static_cast<unsigned long long>(PLAYER_CONTENT_GATE_CAP_MS));
            std::fflush(stdout);
        }
        std::printf("[ evo ] preview panel promoted: timeMs=%llu active=yes panel=%s definition=%u generation=%u texture=%p size=%ux%u\n",
            static_cast<unsigned long long>(PreviewWallClockMs()),
            g_CurrentPanelId,
            static_cast<unsigned int>(g_AppliedDefinitionIndex),
            g_ActiveGeneration.load(std::memory_order_acquire),
            g_CurrentTexture.load(std::memory_order_acquire),
            g_CurrentTextureWidth.load(std::memory_order_acquire),
            g_CurrentTextureHeight.load(std::memory_order_acquire));
        std::fflush(stdout);
        g_BuildActive.store(false, std::memory_order_release);
        g_BuildComplexCosmetics.store(false, std::memory_order_release);
        g_PreviewBinding.store(nullptr, std::memory_order_release);

        g_BuildContext = nullptr;
        g_BuildPanelId[0] = '\0';
        g_BuildTextureName[0] = '\0';
        g_BuildDefinitionIndex = 0;
        g_BuildItemId = 0;
        g_BuildRevision.store(0, std::memory_order_release);
        g_BuildComplexCosmeticsValue = false;
        g_BuildPresentation = ModelPreview::Presentation::Weapon;
        g_BuildWasPrewarm = false;

        const bool complexRetirement =
            hadOldPanel && (oldWasComplex || g_AppliedComplexCosmetics);

        const ULONGLONG graceMs =
            complexRetirement ? COMPLEX_RETIRE_GRACE_MS : SIMPLE_RETIRE_GRACE_MS;

        g_RetireReleaseAt = now + graceMs;

        SetPreviewStatus(ModelPreview::Status::Ready);
        return;
    }

    if (g_BuildActive.load(std::memory_order_acquire))
    {
        if (g_RotationDirty.exchange(false, std::memory_order_acq_rel))
        {
            const float rotationX = g_RotationX.load(std::memory_order_acquire);
            const float rotationY = g_RotationY.load(std::memory_order_acquire);

            if (g_PanelActive.load(std::memory_order_acquire))
                ApplyRotation(g_CurrentContext, g_CurrentPanelId, g_AppliedPresentation, rotationX, rotationY);

            ApplyRotation(g_BuildContext, g_BuildPanelId, g_BuildPresentation, rotationX, rotationY);
        }

        // a panel that never realizes a composition layer leaves no 1024
        // candidate behind. Success is the actual composition condition
        // (candidate / staged SRV / binding); this block only fires while all
        // of those are still absent. Polled every main-thread tick, so a dead
        // root fails fast (~500ms) instead of sleeping a fixed 1500ms.
        // first retry goes directly to the alternate root when available (a
        // panel under a hidden root never lays out); same-root rebuild is only
        // a fallback when no alternate root exists (slow first-time streaming).
        // past max retries, rebuilding cannot help.
        const std::uint64_t activeBuildRevision =
            g_BuildRevision.load(std::memory_order_acquire);

        if (activeBuildRevision != 0 && activeBuildRevision != g_RetryForRevision)
        {
            g_RetryForRevision = activeBuildRevision;
            g_BuildRetryCount = 0;
        }

        if (g_BuildRetryCount < PREVIEW_LAYER_REALIZE_MAX_RETRIES &&
            g_StagedTexture.load(std::memory_order_acquire) == nullptr &&
            g_PreviewRenderTarget.load(std::memory_order_acquire) == nullptr &&
            g_PreviewBinding.load(std::memory_order_acquire) == nullptr &&
            g_PreviewRtCandidateCount.load(std::memory_order_acquire) == 0)
        {
            const ULONGLONG buildStartedAt =
                g_BuildStartedAt.load(std::memory_order_acquire);

            if (buildStartedAt != 0 && now - buildStartedAt >= PREVIEW_LAYER_REALIZE_TIMEOUT_MS)
            {
                PanoramaUiPanel* alternate = GetAlternateContext(g_BuildContext);
                // prefer the alternate root whenever one exists; only rebuild
                // under the same root when no alternate exists.
                const bool takeAlternate = alternate != nullptr;

                if (!takeAlternate && g_BuildRetryCount >= 1)
                {
                    std::printf("[preview] fallback triggered +%llums: no alternate root, giving up (root=%s)\n",
                        static_cast<unsigned long long>(PreviewBuildElapsedMs(now)),
                        ContextKindName(g_BuildContext));
                    std::fflush(stdout);
                    std::printf("[ evo ] preview layer never realized after %llu ms; no alternate root available, giving up\n",
                        static_cast<unsigned long long>(PreviewBuildElapsedMs(now)));
                    std::fflush(stdout);
                    g_BuildRetryCount = PREVIEW_LAYER_REALIZE_MAX_RETRIES;
                }
                else
                {
                    PanoramaUiPanel* nextContext = takeAlternate ? alternate : nullptr;
                    std::printf("[preview] fallback triggered +%llums: %s (root=%s -> %s, attempt %d)\n",
                        static_cast<unsigned long long>(PreviewBuildElapsedMs(now)),
                        takeAlternate ? "retry under alternate root" : "re-kick under same root",
                        ContextKindName(g_BuildContext),
                        takeAlternate ? ContextKindName(nextContext) : ContextKindName(g_BuildContext),
                        g_BuildRetryCount + 1);
                    std::fflush(stdout);
                    std::printf("[ evo ] preview layer never realized after %llu ms; rebuilding panel %s (attempt %d)\n",
                        static_cast<unsigned long long>(PreviewBuildElapsedMs(now)),
                        takeAlternate ? "under alternate root" : "under same root",
                        g_BuildRetryCount + 1);
                    std::fflush(stdout);

                    // re-kick the precache on every retry (slow streaming can
                    // race the first creation) regardless of which root is next.
                    if (g_BuildModelPath[0] != '\0')
                        SkinChanger::PrecachePreviewModel(g_BuildModelPath);

                    if (g_BuildContext && g_BuildPanelId[0] != '\0')
                        DeletePanel(g_BuildContext, g_BuildPanelId);

                    ++g_BuildRetryCount;
                    g_ForcedBuildContext = nextContext;
                    g_BuildActive.store(false, std::memory_order_release);
                    g_BuildComplexCosmetics.store(false, std::memory_order_release);
                    g_BuildContext = nullptr;
                    g_BuildPanelId[0] = '\0';
                    g_BuildTextureName[0] = '\0';
                    g_BuildModelPath[0] = '\0';
                    g_BuildDefinitionIndex = 0;
                    g_BuildItemId = 0;
                    g_BuildRevision.store(0, std::memory_order_release);
                    g_BuildComplexCosmeticsValue = false;
                    g_BuildPresentation = ModelPreview::Presentation::Weapon;
                    g_PreviewBinding.store(nullptr, std::memory_order_release);
                    ClearStagedFrame();
                    SetPreviewStatus(ModelPreview::Status::WaitingForTexture);
                    return;
                }
            }
        }

        if (g_CurrentTexture.load(std::memory_order_acquire))
            SetPreviewStatus(ModelPreview::Status::Ready);
        else
            SetPreviewStatus(ModelPreview::Status::WaitingForTexture);

        return;
    }

    const std::uint16_t requestedDefinitionIndex =
        g_RequestedDefinitionIndex.load(std::memory_order_acquire);

    if (requestedDefinitionIndex == 0)
    {
        SetPreviewStatus(ModelPreview::Status::WaitingForRequest);
        return;
    }

    const ModelPreviewItem::Result nativeItem = ModelPreviewItem::GetResult();

    if (!nativeItem.valid || nativeItem.itemId == 0)
    {
        if (!g_PanelActive.load(std::memory_order_acquire))
            SetPreviewStatus(ModelPreview::Status::WaitingForItem);

        return;
    }

    if (!nativeItem.current)
    {
        // a stale candidate may already be inside DeleteAsync retirement. Keep the
        // native result locked until that grace expires; otherwise the next creation
        // can reuse one of Valve's two temp slots while the old scene still owns it.
        if (g_RetireReleaseAt != 0)
        {
            if (g_CurrentTexture.load(std::memory_order_acquire))
                SetPreviewStatus(ModelPreview::Status::Ready);
            else
                SetPreviewStatus(ModelPreview::Status::WaitingForItem);

            return;
        }

        // if Panorama never consumed the obsolete item, the next temp-item allocation can
        // rotate back onto the ID used by the displayed panel. Freeze/park it first so
        // that reuse cannot change the visible frame.
        const bool hasDisplayedFrame =
            g_CurrentTexture.load(std::memory_order_acquire) != nullptr;

        if (hasDisplayedFrame &&
            g_PanelActive.load(std::memory_order_acquire) &&
            !g_CurrentPanelParked.load(std::memory_order_acquire))
        {
            if (!g_FreezeComplete.load(std::memory_order_acquire))
            {
                g_FreezeRequested.store(true, std::memory_order_release);
                return;
            }

            if (g_FreezeComplete.exchange(false, std::memory_order_acq_rel) &&
                g_CurrentContext == context)
            {
                ParkPanel(g_CurrentContext, g_CurrentPanelId);
                g_CurrentPanelParked.store(true, std::memory_order_release);
            }
        }

        if (ModelPreviewItem::IsResultLocked())
        {

            ModelPreviewItem::ReleaseForNextRequest();
        }

        if (g_CurrentTexture.load(std::memory_order_acquire))
            SetPreviewStatus(ModelPreview::Status::Ready);
        else
            SetPreviewStatus(ModelPreview::Status::WaitingForItem);

        return;
    }

    const bool needsCandidate =
        !g_PanelActive.load(std::memory_order_acquire) ||
        context != g_CurrentContext ||
        nativeItem.itemId != g_AppliedItemId ||
        nativeItem.revision != g_AppliedRevision ||
        nativeItem.definitionIndex != g_AppliedDefinitionIndex ||
        nativeItem.presentation != g_AppliedPresentation;

    if (needsCandidate)
    {
        const bool hasDisplayedFrame =
            g_CurrentTexture.load(std::memory_order_acquire) != nullptr;

        if (hasDisplayedFrame &&
            g_PanelActive.load(std::memory_order_acquire) &&
            !g_CurrentPanelParked.load(std::memory_order_acquire) &&
            !g_FreezeComplete.load(std::memory_order_acquire))
        {
            g_FreezeRequested.store(true, std::memory_order_release);
            return;
        }

        if (g_FreezeComplete.exchange(false, std::memory_order_acq_rel) &&
            g_PanelActive.load(std::memory_order_acquire) &&
            g_CurrentContext == context)
        {
            ParkPanel(g_CurrentContext, g_CurrentPanelId);
            g_CurrentPanelParked.store(true, std::memory_order_release);
        }

        g_BuildContext = context;
        g_ForcedBuildContext = nullptr;
        g_BuildDefinitionIndex = nativeItem.definitionIndex;
        g_BuildItemId = nativeItem.itemId;
        g_BuildRevision.store(nativeItem.revision, std::memory_order_release);
        g_BuildComplexCosmeticsValue = nativeItem.complexCosmetics;
        g_BuildPresentation = nativeItem.presentation;
        g_BuildCounterTerrorist = nativeItem.counterTerrorist;
        g_BuildInGame = IsInGameContext();
        g_BuildWasPrewarm = nativeItem.presentation == ModelPreview::Presentation::Player &&
            !g_CurrentTexture.load(std::memory_order_acquire) &&
            !g_PanelActive.load(std::memory_order_acquire);
        strncpy_s(g_BuildModelPath, sizeof(g_BuildModelPath), nativeItem.modelPath.c_str(), _TRUNCATE);

        g_BuildComplexCosmetics.store(g_BuildComplexCosmeticsValue, std::memory_order_release);

        const std::uint32_t generation =
            g_ActiveGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;

        std::snprintf(
            g_BuildPanelId,
            sizeof(g_BuildPanelId),
            "%s_%llX_%u",
            PANEL_ID_PREFIX,
            static_cast<unsigned long long>(g_PanelSessionId),
            generation);

        std::snprintf(
            g_BuildTextureName,
            sizeof(g_BuildTextureName),
            "%s_%llX_%u",
            TEXTURE_NAME_PREFIX,
            static_cast<unsigned long long>(g_PanelSessionId),
            generation);

        ClearPreviewRtCandidates();
        g_LayerDescriptorCandidateCount.store(0, std::memory_order_release);
        g_BuildCaptureProbeCount.store(0, std::memory_order_release);
        g_LoggedMatchedRenderTarget.store(false, std::memory_order_release);
        g_PreviewBinding.store(nullptr, std::memory_order_release);
        ClearStagedFrame();
        g_BuildPromoted.store(false, std::memory_order_release);
        g_LoggedStagedSrv.store(false, std::memory_order_release);
        g_LoggedNamedTextureMatch.store(false, std::memory_order_release);
        g_LoggedNamedTextureFallback.store(false, std::memory_order_release);
        g_ResourceViewDiagnosticCount.store(0, std::memory_order_release);
        g_ResourceViewInterestingCount.store(0, std::memory_order_release);
        const ULONGLONG buildStartTick = GetTickCount64();
        g_BuildStartedAt.store(buildStartTick, std::memory_order_release);
        g_BuildPlayerModelVerified.store(false, std::memory_order_release);
        g_BuildPlayerIdentityLogged.store(false, std::memory_order_release);
        g_BuildPlayerMatchLogged.store(false, std::memory_order_release);
        g_BuildPlayerUnavailableLogged.store(false, std::memory_order_release);
        g_PlayerSequenceIssuedAt.store(0, std::memory_order_release);
        g_PlayerContentFrames.store(0, std::memory_order_release);
        g_PlayerContentFingerprint.store(0, std::memory_order_release);
        g_LoggedPlayerContentReady.store(false, std::memory_order_release);
        g_PlayerPreviousContentFingerprintValid = false;
        ResetPreviewBuildTiming(buildStartTick);
        g_BuildActive.store(true, std::memory_order_release);

        // timing diagnostics: request received + root chosen. Model binding
        // starts immediately below (precache + RunScript); no arbitrary sleep
        // is inserted before CreatePanel.
        std::printf("[preview] request def=%u presentation=%s\n",
            static_cast<unsigned int>(nativeItem.definitionIndex),
            nativeItem.presentation == ModelPreview::Presentation::Player ? "player" : "weapon");
        std::printf("[preview] root=%s (inGame=%s)\n",
            ContextKindName(context),
            IsInGameContext() ? "yes" : "no");
        std::fflush(stdout);
        if (g_BuildWasPrewarm)
        {
            std::printf("[preview] prewarm started +0ms (def=%u root=%s)\n",
                static_cast<unsigned int>(nativeItem.definitionIndex), ContextKindName(context));
            std::fflush(stdout);
        }

        const int captureStickerSlot =
            g_PanelCaptureStickerSlot.load(std::memory_order_acquire);

        g_PreviewPanelCaptureArmed.store(
            captureStickerSlot >= 0,
            std::memory_order_release);

        // agent world models are only precached when applied to the local
        // player. Precache the preview model first so the portrait scene
        // recognizes it instead of reporting an unrecognized resource type.
        if (nativeItem.presentation == ModelPreview::Presentation::Player &&
            !nativeItem.modelPath.empty())
            SkinChanger::PrecachePreviewModel(nativeItem.modelPath);

        const bool panelCreated = CreatePanel(
            context,
            g_BuildPanelId,
            g_BuildTextureName,
            nativeItem.itemId,
            nativeItem.definitionIndex,
            nativeItem.presentation,
            nativeItem.modelPath,
            nativeItem.counterTerrorist,
            g_BuildInGame,
            captureStickerSlot);

        if (!panelCreated)
        {
            std::printf("[preview] panel creation failed (root=%s)\n",
                ContextKindName(context));
            std::fflush(stdout);
            g_PreviewPanelCaptureArmed.store(false, std::memory_order_release);
            g_BuildActive.store(false, std::memory_order_release);
            g_BuildComplexCosmetics.store(false, std::memory_order_release);
            g_BuildPanelId[0] = '\0';
            g_BuildTextureName[0] = '\0';
            g_BuildContext = nullptr;
            g_BuildRevision.store(0, std::memory_order_release);
            g_BuildComplexCosmeticsValue = false;
            g_BuildPresentation = ModelPreview::Presentation::Weapon;

            if (g_CurrentTexture.load(std::memory_order_acquire))
                SetPreviewStatus(ModelPreview::Status::Ready);
            else
                SetPreviewStatus(ModelPreview::Status::WaitingForPanel);

            return;
        }

        // model and sequence requests are issued in the creation script. Readiness
        // is determined by the staged image and constructor capture, not a timer.
        std::printf("[preview] panel created +%llums (model and sequence issued)\n",
            static_cast<unsigned long long>(PreviewBuildElapsedMs(GetTickCount64())));
        std::fflush(stdout);

        if (g_CurrentTexture.load(std::memory_order_acquire))
            SetPreviewStatus(ModelPreview::Status::Ready);
        else
            SetPreviewStatus(ModelPreview::Status::WaitingForTexture);

        return;
    }

    if (g_RotationDirty.exchange(false, std::memory_order_acq_rel))
    {
        ApplyRotation(
            g_CurrentContext,
            g_CurrentPanelId,
            g_AppliedPresentation,
            g_RotationX.load(std::memory_order_acquire),
            g_RotationY.load(std::memory_order_acquire));
    }

    if (g_CurrentTexture.load(std::memory_order_acquire))
        SetPreviewStatus(ModelPreview::Status::Ready);
    else
        SetPreviewStatus(ModelPreview::Status::WaitingForTexture);
}

void ModelPreviewPanorama::TickRenderThread()
{
    if (!g_Initialized.load(std::memory_order_acquire))
        return;

    // heartbeat to file every ~10s of Present frames: proves render-thread
    // pump is alive and shows where the pipeline stalls (waiting-item vs
    // waiting-panel vs waiting-texture vs ready).
    {
        static std::atomic_uint s_ticks{ 0 };
        const unsigned tick = s_ticks.fetch_add(1, std::memory_order_relaxed);
        if ((tick % 600) == 0)
        {
            char tempPath[MAX_PATH]{};
            if (GetTempPathA(MAX_PATH, tempPath) != 0)
            {
            std::string logPath = std::string(tempPath) + CRYPT("evo_preview.log");
                FILE* f = nullptr;
                if (fopen_s(&f, logPath.c_str(), "a") == 0 && f)
                {
                    std::fprintf(f, "[heartbeat] status=%s def=%u tex=%p %ux%u createRt=%u acquireRt=%u probes=%u layers=%u panel=%d runScript=%p\n",
                        PreviewStatusName(g_Status.load(std::memory_order_acquire)),
                        static_cast<unsigned>(g_RequestedDefinitionIndex.load(std::memory_order_acquire)),
                        g_CurrentTexture.load(std::memory_order_acquire),
                        g_CurrentTextureWidth.load(std::memory_order_acquire),
                        g_CurrentTextureHeight.load(std::memory_order_acquire),
                        g_CreateRenderTargetCallbackCount.load(std::memory_order_acquire),
                        g_AcquireLayerRtCallbackCount.load(std::memory_order_acquire),
                        g_BuildCaptureProbeCount.load(std::memory_order_acquire),
                        g_LayerDescriptorCandidateCount.load(std::memory_order_acquire),
                        g_PanelActive.load(std::memory_order_acquire) ? 1 : 0,
                        reinterpret_cast<void*>(g_RunScript));
                    std::fclose(f);
                }
            }
        }
    }

    if (g_ResetFrameRequested.exchange(false, std::memory_order_acq_rel))
        ResetActiveFrame();

    if (g_FreezeRequested.load(std::memory_order_acquire))
    {
        FreezeCurrentFrame();
        g_FreezeRequested.store(false, std::memory_order_release);
    }

    // the hook callbacks usually stage immediately. This fallback handles cache-hit
    // cases where the ResourceBinding exists but no fresh CreateRenderTargets callback
    // occurs in the current Present interval. Parked while the menu is closed.
    if (!Menu::IsOpen())
        return;
    StageSrvFromBinding();
    PromoteStagedSrvIfReady();
}

void ModelPreviewPanorama::Request(const ModelPreview::Request& request)
{
    const ModelPreview::Presentation previousPresentation =
        g_RequestedPresentation.exchange(request.presentation, std::memory_order_acq_rel);
    const std::uint16_t previousDefinitionIndex =
        g_RequestedDefinitionIndex.exchange(request.definitionIndex, std::memory_order_acq_rel);

    const bool presentationChanged = previousPresentation != request.presentation;
    const bool playerDefinitionChanged =
        request.presentation == ModelPreview::Presentation::Player &&
        previousPresentation == ModelPreview::Presentation::Player &&
        previousDefinitionIndex != request.definitionIndex;

    g_LastRequestAt.store(GetTickCount64(), std::memory_order_release);

    int captureStickerSlot = -1;
    int effectiveStickerCount = 0;

    if (request.presentation == ModelPreview::Presentation::Weapon)
    {
        for (std::size_t slot = 0; slot < request.stickers.size(); ++slot)
        {
            if (!request.stickers[slot].enabled || request.stickers[slot].kit <= 0)
                continue;

            ++effectiveStickerCount;

            if (captureStickerSlot < 0)
                captureStickerSlot = static_cast<int>(slot);
        }
    }

    const int previousStickerCount =
        g_LastEffectiveStickerCount.exchange(effectiveStickerCount, std::memory_order_acq_rel);
    const std::uint16_t previousStickerDefinition =
        g_LastStickerDefinitionIndex.exchange(request.definitionIndex, std::memory_order_acq_rel);

    // CS2's sticker builder does not replace the existing composite when the new
    // sticker list is empty, so queue one native release for a same-weapon N -> 0.
    const bool finalStickerRemoved =
        request.presentation == ModelPreview::Presentation::Weapon &&
        previousPresentation == ModelPreview::Presentation::Weapon &&
        previousDefinitionIndex == request.definitionIndex &&
        previousStickerDefinition == request.definitionIndex &&
        previousStickerCount > 0 &&
        effectiveStickerCount == 0;

    if (finalStickerRemoved)
    {
        g_ZeroStickerReleasePending.store(true, std::memory_order_release);
    }

    g_PanelCaptureStickerSlot.store(captureStickerSlot, std::memory_order_release);

    // a texture from a different presentation or a different agent must never be
    // reused as the selected preview. Weapon edits may retain their previous frame
    // while cosmetics rebuild, but agent selection changes need a fresh player model.
    if (presentationChanged || playerDefinitionChanged)
    {
        g_FreezeRequested.store(false, std::memory_order_release);
        g_FreezeComplete.store(false, std::memory_order_release);
        ResetActiveFrame();
        SetPreviewStatus(ModelPreview::Status::WaitingForItem);
    }

    const std::uint64_t previousRevision = ModelPreviewItem::GetLatestRevision();
    ModelPreviewItem::Request(request);
    const std::uint64_t latestRevision = ModelPreviewItem::GetLatestRevision();

    // Request() runs from Present, so snapshot the displayed RT before the next client
    // frame can start rebuilding shared custom-material state. Same-presentation requests
    // keep that completed frame until the replacement is promoted.
    if (!presentationChanged && !playerDefinitionChanged &&
        latestRevision != 0 &&
        latestRevision != previousRevision &&
        g_CurrentTexture.load(std::memory_order_acquire) &&
        g_PanelActive.load(std::memory_order_acquire) &&
        !g_CurrentPanelParked.load(std::memory_order_acquire))
    {
        g_FreezeRequested.store(false, std::memory_order_release);
        g_FreezeComplete.store(false, std::memory_order_release);
        FreezeCurrentFrame();
    }
}

void ModelPreviewPanorama::SetRotation(float rotationX, float rotationY)
{
    rotationX = std::fmod(rotationX, 360.0f);

    if (rotationX < -180.0f)
        rotationX += 360.0f;
    else if (rotationX > 180.0f)
        rotationX -= 360.0f;

    rotationY = std::clamp(rotationY, -80.0f, 80.0f);

    g_RotationX.store(rotationX, std::memory_order_release);
    g_RotationY.store(rotationY, std::memory_order_release);
    g_RotationDirty.store(true, std::memory_order_release);
}

void ModelPreviewPanorama::KeepAlive()
{
    if (!g_Initialized.load(std::memory_order_acquire))
        return;

    g_LastRequestAt.store(GetTickCount64(), std::memory_order_release);
}

void ModelPreviewPanorama::Close()
{
    if (!g_Initialized.load(std::memory_order_acquire))
        return;

    // closing the ImGui menu only hides the widget. Preserve its Panorama panel
    // and composition so reopening the menu can show the same agent immediately.
    // the timeout still retires previews when the user navigates away and stops
    // keeping the preview alive.
    g_LastRequestAt.store(GetTickCount64(), std::memory_order_release);
}

ModelPreview::Frame ModelPreviewPanorama::GetFrame()
{
    ModelPreview::Frame frame{};

    if (!g_PublishedPresentationValid.load(std::memory_order_acquire))
        return frame;

    const ModelPreview::Presentation requestedPresentation =
        g_RequestedPresentation.load(std::memory_order_acquire);

    const ModelPreview::Presentation publishedPresentation =
        g_PublishedPresentation.load(std::memory_order_acquire);
    const std::uint16_t publishedDefinitionIndex =
        g_PublishedDefinitionIndex.load(std::memory_order_acquire);

    if (publishedPresentation != requestedPresentation ||
        publishedDefinitionIndex != g_RequestedDefinitionIndex.load(std::memory_order_acquire))
        return frame;

    frame.texture = g_CurrentTexture.load(std::memory_order_acquire);
    frame.width = g_CurrentTextureWidth.load(std::memory_order_acquire);
    frame.height = g_CurrentTextureHeight.load(std::memory_order_acquire);

    // recheck publication validity after reading the SRV/dimensions. Promotion and
    // reset explicitly invalidate before mutating these fields.
    frame.valid =
        g_PublishedPresentationValid.load(std::memory_order_acquire) &&
        frame.texture != nullptr &&
        frame.width != 0 &&
        frame.height != 0;

    return frame;
}

ModelPreview::Status ModelPreviewPanorama::GetStatus()
{
    const ModelPreview::Status status = g_Status.load(std::memory_order_acquire);
    const ULONGLONG startedAt = g_BuildStartedAt.load(std::memory_order_acquire);
    if (g_BuildActive.load(std::memory_order_acquire) &&
        g_RequestedPresentation.load(std::memory_order_acquire) == ModelPreview::Presentation::Player &&
        !g_BuildPlayerModelVerified.load(std::memory_order_acquire) &&
        startedAt && GetTickCount64() - startedAt >= 1500)
        return ModelPreview::Status::AgentModelMismatch;

    if (status == ModelPreview::Status::Ready)
    {
        if (!g_PublishedPresentationValid.load(std::memory_order_acquire) ||
            g_PublishedPresentation.load(std::memory_order_acquire) !=
            g_RequestedPresentation.load(std::memory_order_acquire) ||
            g_PublishedDefinitionIndex.load(std::memory_order_acquire) !=
            g_RequestedDefinitionIndex.load(std::memory_order_acquire))
        {
            return ModelPreview::Status::WaitingForTexture;
        }
    }

    return status;
}

const char* ModelPreviewPanorama::GetStatusText()
{
    switch (GetStatus())
    {
    case ModelPreview::Status::MissingPatterns:
        return "3D preview: Panorama signatures are out of date.";
    case ModelPreview::Status::WaitingForRequest:
        return "3D preview: waiting for preview request...";
    case ModelPreview::Status::WaitingForItem:
        return "3D preview: building native preview item...";
    case ModelPreview::Status::WaitingForPanel:
        return "3D preview: waiting for active Panorama root...";
    case ModelPreview::Status::WaitingForTexture:
        return "3D preview: waiting for Panorama composition texture...";
    case ModelPreview::Status::Ready:
        return "3D preview: ready";
    case ModelPreview::Status::AgentModelMismatch:
        return "3D preview: selected agent model could not be verified.";
    default:
        return "3D preview: not initialized.";
    }
}
