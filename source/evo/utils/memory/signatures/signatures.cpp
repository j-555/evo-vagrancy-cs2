#include "signatures.h"

#include "patterns.h"
#include "../patternscan/patternscan.h"
#include "anchors.h"
#include "../../crypto/strcrypt.h"
#include "../../log/log.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Sigs
{
    // Resolution may become more permissive in discovery, never more
    // permissive in acceptance. Candidate generation (bytes/anchors/cache)
    // feeds one shared validator; only a validated unique target is accepted.

    namespace
    {
        // Feature tags. Keep stable strings: IsFeatureAlive() callers use them.
        constexpr const char* kCore = "core";
        constexpr const char* kBacktrack = "backtrack";
        constexpr const char* kSpread = "spread";
        constexpr const char* kMovement = "movement";
        constexpr const char* kPrediction = "prediction";
        constexpr const char* kHistoryChams = "history_chams";
        constexpr const char* kPawnFallback = "pawn_fallback";
        constexpr const char* kVisuals = "visuals";
        constexpr const char* kWeapons = "weapons";
        constexpr const char* kGloves = "gloves";
        constexpr const char* kKeychain = "keychain";
        constexpr const char* kPreview = "preview";
        constexpr const char* kPanoramaImage = "panorama_image";
        constexpr const char* kViewmodelRender = "viewmodel_render";
        constexpr const char* kWeaponColor = "weapon_color";
        constexpr const char* kGloveColor = "glove_color";
        constexpr const char* kHandsChams = "hands_chams";
        constexpr const char* kKillEffects = "kill_effects";
        constexpr const char* kKillEffectColour = "kill_effect_colour";
        constexpr const char* kWeather = "weather";

        // Short-core fallbacks: truncated prefixes of the fragile long
        // prologues above. Shorter = survives tail recompile; resolver still
        // requires exactly 1 hit inside .text so a non-unique prefix is
        // safely rejected instead of mis-resolving.
        constexpr const char* kFbFrameStage = "48 89 5C 24 18 48 89 6C 24 20 57";
        constexpr const char* kFbGetBaseEntity = "4C 8D 49 10 81 FA FE 7F 00 00";
        constexpr const char* kFbAgentSetModel = "40 53 48 83 EC ? 48 8B D9";
        constexpr const char* kFbWeaponComposite = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20";
        constexpr const char* kFbWeaponSkin = "40 55 53 41 57 48 8D AC 24 00 FE FF FF";
        constexpr const char* kFbSetMeshGroup = "48 89 5C 24 ? 48 89 74 24 ? 57";
        constexpr const char* kFbRegen = "48 83 EC ? E8 ? ? ? ? 48 85 C0";
        constexpr const char* kFbFindHud = "40 53 48 83 EC ? 48 8B 05 ? ? ? ?";
        constexpr const char* kFbKeychainFind = "4C 89 4C 24 20 48 89 54 24 10 53 55 56 57";
        constexpr const char* kFbKeychainRemove = "48 83 EC 28 48 85 C9 0F 84 ? ? ? ?";
        constexpr const char* kFbStickerPreview = "48 85 D2 0F 84 ? ? ? ? 48 89 6C 24 18";
        constexpr const char* kFbReleaseComp = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57";
        constexpr const char* kFbRunScript = "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10";
        constexpr const char* kFbCreateRt = "4C 8B DC 55 57 41 55 49 8D AB 68 FD FF FF";
        constexpr const char* kFbAcquireRt = "40 53 56 48 83 EC 78 48 FF 81 A0 00 00 00";
        constexpr const char* kFbGetResView = "48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ?";
        constexpr const char* kFbRasterSvg = "48 8B C4 48 89 58 ? 48 89 70 ? 48 89 78 ?";
        constexpr const char* kFbItemSystem = "48 83 EC 28 48 8B 05 ? ? ? ?";
        constexpr const char* kFbLocalCtrl = "48 39 1D ? ? ? ? 75 04";
        constexpr const char* kFbHudPanel = "48 89 35 ? ? ? ? E8 ? ? ? ?";
        constexpr const char* kFbUiEngine = "48 89 78 ? 48 89 0D ? ? ? ?";
        constexpr const char* kFbAddKeychain = "44 88 44 24 ? 48 89 54 24 ? 48 89 4C 24 ?";
        constexpr const char* kFbKnifeSubclass = "4C 8B DC 53 48 81 EC ? ? ? ?";
        constexpr const char* kFbGlovePaint = "48 89 5C 24 ? 56 48 83 EC ?";
        constexpr const char* kFbMainMenu = "48 8B 05 ? ? ? ? 48 8D 15 ? ? ? ?";
        constexpr const char* kFbAgentPrecache = "40 53 55 57 48 81 EC 80 00 00 00";
        constexpr const char* kFbBuildSkin = "48 85 C9 0F 84 ? ? ? ? 48 8B C4";

        // Registry mirrors source/patterns.h. Recipes beyond [0] are existing
        // in-tree fallbacks; new fallbacks get appended here as updates
        // break primaries (no call-site changes needed).
        // NOTE: GetLocalPawn is fallback-only (primary path is LocalPlayerController).
        // It must NEVER be required: 2026-09-28 build shows 0 hits and it
        // was blocking all of init despite the controller path working.
        Entry g_entries[] = {
            { "MoveCreateStep", "client.dll", { Patterns::MoveCreateStep, nullptr }, kMovement, false },
            { "MoveAppendStep", "client.dll", { Patterns::MoveAppendStep, nullptr }, kMovement, false },
            { "MoveStepLayout", "client.dll", { Patterns::MoveStepLayout, nullptr }, kMovement, false },
            { "MoveJumpSpeedScale", "client.dll", { Patterns::MoveJumpSpeedScale, nullptr }, kMovement, false },
            { "PredictionBoxLayout", "client.dll", { Patterns::PredictionBoxLayout, nullptr }, kPrediction, false },
            { "PredictionTraceLayout", "client.dll", { Patterns::PredictionTraceLayout, nullptr }, kPrediction, false },
            { "PredictionMovementOrigin", "client.dll", { Patterns::PredictionMovementOrigin, nullptr }, kPrediction, false },
            { "PredictionMovementFilter", "client.dll", { Patterns::PredictionMovementFilter, nullptr }, kPrediction, false },
            { "PredictionMovementMask", "client.dll", { Patterns::PredictionMovementMask, nullptr }, kPrediction, false },
            { "PredictionGroundProbe", "client.dll", { Patterns::PredictionGroundProbe, nullptr }, kPrediction, false },
            { "PredictionGroundLift", "client.dll", { Patterns::PredictionGroundLift, nullptr }, kPrediction, false },
            { "HistoryUploadBoundary", "scenesystem.dll", { Patterns::HistoryUploadBoundary, nullptr }, kHistoryChams, false },
            { "HistorySceneLayout", "scenesystem.dll", { Patterns::HistorySceneLayout, nullptr }, kHistoryChams, false },
            { "HistoryFrameCacheLayout", "scenesystem.dll", { Patterns::HistoryFrameCacheLayout, nullptr }, kHistoryChams, false },
            { "HistoryMeshCacheLayout", "scenesystem.dll", { Patterns::HistoryMeshCacheLayout, nullptr }, kHistoryChams, false },
            { "AimHitboxGroupLayout", "animationsystem.dll", { Patterns::AimHitboxGroupLayout, nullptr }, kBacktrack, false },
            { "AimSetViewAngles", "client.dll", { Patterns::AimSetViewAngles, nullptr }, kBacktrack, false },
            { "AimBoneIndex", "client.dll", { Patterns::AimBoneIndex, nullptr }, kBacktrack, false },

            { "AimCreateMove", "client.dll", { Patterns::AimCreateMove, nullptr }, kBacktrack, false },
            { "AimCommandManager", "client.dll", { Patterns::AimCommandManager, nullptr }, kBacktrack, false },
            { "AimCommandLayout", "client.dll", { Patterns::AimCommandLayout, nullptr }, kBacktrack, false },
            { "AimHistoryLayout", "client.dll", { Patterns::AimHistoryLayout, nullptr }, kBacktrack, false },
            { "AimRewindLayout", "client.dll", { Patterns::AimRewindLayout, nullptr }, kBacktrack, false },
            { "AimHitboxList", "client.dll", { Patterns::AimHitboxList, nullptr }, kBacktrack, false },
            { "AimBoneCount", "client.dll", { Patterns::AimBoneCount, nullptr }, kBacktrack, false },
            { "AimBoneStorage", "client.dll", { Patterns::AimBoneStorage, nullptr }, kBacktrack, false },
            { "AimPhysicsWorld", "client.dll", { Patterns::AimPhysicsWorld, nullptr }, kBacktrack, false },
            { "AimTraceShape", "client.dll", { Patterns::AimTraceShape, nullptr }, kBacktrack, false },
            { "AimClipHitboxes", "client.dll", { Patterns::AimClipHitboxes, nullptr }, kBacktrack, false },
            { "AimTraceFilter", "client.dll", { Patterns::AimTraceFilter, nullptr }, kBacktrack, false },
            { "SpreadGetInaccuracy", "client.dll", { Patterns::SpreadGetInaccuracy, nullptr }, kSpread, false },
            { "SpreadTickAngles", "client.dll", { Patterns::SpreadTickAngles, nullptr }, kSpread, false },
            { "SpreadCalcSite", "client.dll", { Patterns::SpreadCalcSite, nullptr }, kSpread, false },

            { "KillParticleTint", "client.dll", { Patterns::KillParticleTint, nullptr }, kKillEffectColour, false },
            { "KillParticleManager", "client.dll", { Patterns::KillParticleManager, nullptr }, kKillEffects, false },
            { "KillParticleCreate", "client.dll", { Patterns::KillParticleCreate, nullptr }, kKillEffects, false },
            { "KillParticleControl", "client.dll", { Patterns::KillParticleControl, nullptr }, kKillEffects, false },
            { "KillParticleDestroy", "client.dll", { Patterns::KillParticleDestroy, nullptr }, kKillEffects, false },
            { "WeatherFindDefinition", "particles.dll", { Patterns::WeatherFindDefinition, nullptr }, kWeather, false },
            { "WorldDrawArray", "scenesystem.dll", { Patterns::WorldDrawArray, nullptr }, "world_geometry", false },
            { "WorldAggregate", "scenesystem.dll", { Patterns::WorldAggregate, nullptr }, "world_geometry", false },
            { "WorldColorBuffer", "scenesystem.dll", { Patterns::WorldColorBuffer, nullptr }, "world_geometry", false },
            { "WorldLight", "scenesystem.dll", { Patterns::WorldLight, nullptr }, "world_lighting", false },
            { "WorldSky", "scenesystem.dll", { Patterns::WorldSky, nullptr }, "world_sky", false },
            { "WorldTonemap", "scenesystem.dll", { Patterns::WorldTonemap, nullptr }, "world_exposure", false },
            // --- core (required) ---
            { "InputPointer", "client.dll", { Patterns::InputPointer, Patterns::InputPointerLegacy, nullptr }, kCore, true },
            { "LocalPlayerController", "client.dll", { Patterns::LocalPlayerController, kFbLocalCtrl, nullptr }, kCore, true },
            { "GetLocalPawn", "client.dll", { Patterns::GetLocalPawn, "E8 ? ? ? ? 48 8B F0 48 85 C0", nullptr }, kPawnFallback, false },
            { "FrameStageNotify", "client.dll", { Patterns::FrameStageNotify, kFbFrameStage, nullptr }, kCore, true },
            { "GetBaseEntity", "client.dll", { Patterns::GetBaseEntity, kFbGetBaseEntity, nullptr }, kCore, true },
            { "ViewMatrix", "client.dll", { Patterns::ViewMatrix, nullptr }, kVisuals, false },
            { "GetMatrixForView", "client.dll", { Patterns::GetMatrixForView, nullptr }, kVisuals, false },

            // --- weapons ---
            { "AgentSetModel", "client.dll", { Patterns::AgentSetModel, kFbAgentSetModel, nullptr }, kWeapons, false },
            { "AgentPrecache", "resourcesystem.dll", { Patterns::AgentPrecache, kFbAgentPrecache, nullptr }, kWeapons, false },
            { "ItemSystem", "client.dll", { Patterns::ItemSystem, kFbItemSystem, nullptr }, kWeapons, false },
            { "WeaponUpdateCompositeMaterial", "client.dll", { Patterns::WeaponUpdateCompositeMaterial, kFbWeaponComposite, nullptr }, kWeapons, false },
            { "WeaponUpdateSkin", "client.dll", { Patterns::WeaponUpdateSkin, kFbWeaponSkin, nullptr }, kWeapons, false },
            { "SetAttributeValueByNameCall", "client.dll", { Patterns::SetAttributeValueByNameCall, nullptr }, kWeapons, false },
            { "RegenerateSkins", "client.dll", { Patterns::RegenerateSkins, kFbRegen, nullptr }, kWeapons, false },
            { "FindHudElement", "client.dll", { Patterns::FindHudElement, kFbFindHud, nullptr }, kWeapons, false },
            // Legacy recipe removed 2026-10: it matches a lookalike loop in
            // current client.dll (union MULTI), and its +8 rel32-follow lands
            // past its own call. Primary is unique and lands on the call.
            { "ClearHudWeapon", "client.dll", { Patterns::ClearHudWeapon, nullptr }, kWeapons, false },
            { "BuildModernSkin", "client.dll", { Patterns::BuildModernSkin, kFbBuildSkin, nullptr }, kWeapons, false },

            // --- gloves ---
            { "GloveCreatePaintKit", "client.dll", { Patterns::GloveCreatePaintKit, kFbGlovePaint, nullptr }, kGloves, false },
            { "InventoryManagerGetCall", "client.dll", { Patterns::InventoryManagerGetCall, nullptr }, kGloves, false },
            { "GetItemInLoadout", "client.dll", { Patterns::GetItemInLoadout, nullptr }, kGloves, false },
            { "PlayerSetBodyGroupCall", "client.dll", { Patterns::PlayerSetBodyGroupCall, nullptr }, kGloves, false },
            { "UpdateBodyGroupChoiceCall", "client.dll", { Patterns::UpdateBodyGroupChoiceCall, nullptr }, kGloves, false },

            // --- keychain ---
            { "KnifeUpdateSubclass", "client.dll", { Patterns::KnifeUpdateSubclass, kFbKnifeSubclass, nullptr }, kKeychain, false },
            { "AddKeyChainEntity", "client.dll", { Patterns::AddKeyChainEntity, kFbAddKeychain, nullptr }, kKeychain, false },
            { "SetMeshGroupMask", "client.dll", { Patterns::SetMeshGroupMask, kFbSetMeshGroup, nullptr }, kKeychain, false },
            { "FindHudKeychainAddon", "client.dll", { Patterns::FindHudKeychainAddon, kFbKeychainFind, nullptr }, kKeychain, false },
            { "RemoveHudKeychainAddon", "client.dll", { Patterns::RemoveHudKeychainAddon, kFbKeychainRemove, nullptr }, kKeychain, false },

            // --- preview ---
            { "CreatePreviewItem", "client.dll", { Patterns::CreatePreviewItem, nullptr }, kPreview, false },
            { "DecodePreviewString", "client.dll", { Patterns::DecodePreviewString, nullptr }, kPreview, false },
            { "PreviewStickerInModelPanel", "client.dll", { Patterns::PreviewStickerInModelPanel, kFbStickerPreview, nullptr }, kPreview, false },
            { "ReleaseCompositeMaterials", "client.dll", { Patterns::ReleaseCompositeMaterials, kFbReleaseComp, nullptr }, kPreview, false },
            { "UiEnginePointer", "client.dll", { Patterns::UiEnginePointer, kFbUiEngine, nullptr }, kPreview, false },
            { "MainMenuPanelPointer", "client.dll", { Patterns::MainMenuPanelPointer, kFbMainMenu, nullptr }, kPreview, false },
            { "HudPanelPointer", "client.dll", { Patterns::HudPanelPointer, kFbHudPanel, nullptr }, kPreview, false },
            { "RunPanoramaScript", "panorama.dll", { Patterns::RunPanoramaScript, kFbRunScript, nullptr }, kPreview, false },
            { "PanoramaCreateRenderTargets", "panorama.dll", { Patterns::PanoramaCreateRenderTargets, kFbCreateRt, nullptr }, kPreview, false },
            { "PanoramaAcquireLayerRt", "panorama.dll", { Patterns::PanoramaAcquireLayerRt, kFbAcquireRt, nullptr }, kPreview, false },
            { "TextureManagerGetResourceView", "rendersystemdx11.dll", { Patterns::TextureManagerGetResourceView, kFbGetResView, nullptr }, kPreview, false },
            { "PreviewPlayerConstructor", "client.dll", { Patterns::PreviewPlayerConstructor, Patterns::PreviewPlayerConstructorFallback, nullptr }, kPreview, false },

            // --- optional render registry (exact recipes, no call sites) ---
            { "RenderWeaponUpdateSkin", "client.dll", { Patterns::RenderWeaponUpdateSkin, nullptr }, kWeaponColor, false },
            { "RenderWeaponUpdateCompositeMaterial", "client.dll", { Patterns::RenderWeaponUpdateCompositeMaterial, nullptr }, kWeaponColor, false },
            { "GloveEconChangedCallback", "client.dll", { Patterns::GloveEconChangedCallback, nullptr }, kGloveColor, false },
            { "RenderGloveCreatePaintKit", "client.dll", { Patterns::RenderGloveCreatePaintKit, nullptr }, kGloveColor, false },
            { "AnimatableDrawArray", "scenesystem.dll", { Patterns::AnimatableDrawArray, nullptr }, kViewmodelRender, false },
            { "AnimatableGeneratePrimitives", "scenesystem.dll", { Patterns::AnimatableGeneratePrimitives, nullptr }, kViewmodelRender, false },
            { "SceneGeneratePrimitivesBatch", "scenesystem.dll", { Patterns::SceneGeneratePrimitivesBatch, nullptr }, kViewmodelRender, false },
            { "SceneGeneratePrimitivesBase", "scenesystem.dll", { Patterns::SceneGeneratePrimitivesBase, nullptr }, kViewmodelRender, false },
            { "ChamsRenderLayer", "scenesystem.dll", { Patterns::ChamsRenderLayer, nullptr }, kHandsChams, false },
            { "ChamsFlushBatch", "scenesystem.dll", { Patterns::ChamsFlushBatch, nullptr }, kHandsChams, false },
            { "MaterialSystemCreateFromKV3", "materialsystem2.dll", { Patterns::MaterialSystemCreateFromKV3, nullptr }, kHandsChams, false },
            { "SetTypeKV3", "tier0.dll", { Patterns::SetTypeKV3, nullptr }, kHandsChams, false },

            // --- panorama images ---
            { "RasteriseSvg", "panorama.dll", { Patterns::RasteriseSvg, kFbRasterSvg, nullptr }, kPanoramaImage, false },
        };

        constexpr std::size_t kEntryCount = sizeof(g_entries) / sizeof(g_entries[0]);
        bool g_resolved = false;
        bool g_configured = false;
        std::size_t g_workUsed = 0;

        const Entry* FindEntry(const char* name)
        {
            if (!name)
                return nullptr;
            for (std::size_t i = 0; i < kEntryCount; ++i)
            {
                if (g_entries[i].name && std::strcmp(g_entries[i].name, name) == 0)
                    return &g_entries[i];
            }
            return nullptr;
        }

        Entry* FindEntryMut(const char* name)
        {
            if (!name)
                return nullptr;
            for (std::size_t i = 0; i < kEntryCount; ++i)
            {
                if (g_entries[i].name && std::strcmp(g_entries[i].name, name) == 0)
                    return &g_entries[i];
            }
            return nullptr;
        }

        // A1 anchor + kind wiring. Best-effort strings; validators decide
        // acceptance, so a wrong/missing string can only yield MISSING, never
        // a wrong hook. Pointer kinds carry their RIP preOffset.
        void ConfigureResolvers()
        {
            if (g_configured)
                return;
            g_configured = true;
            auto setAnchor = [](const char* name, const char* s0, const char* s1 = nullptr)
            {
                Entry* e = FindEntryMut(name);
                if (!e)
                    return;
                if (s0)
                    e->anchors[0] = AnchorRecipe{ s0, ".rdata" };
                if (s1)
                    e->anchors[1] = AnchorRecipe{ s1, ".rdata" };
            };
            auto setPointer = [](const char* name, int pre)
            {
                Entry* e = FindEntryMut(name);
                if (!e)
                    return;
                e->kind = ResolveKind::Pointer;
                e->pointerPreOffset = pre;
            };
            setAnchor("InputPointer", "csgo_input");
            setAnchor("FrameStageNotify", "FrameStageNotify");
            setAnchor("GetBaseEntity", "GetBaseEntity");
            setAnchor("RunPanoramaScript", "RunScript", "CUIEngine::RunScript");
            setAnchor("PreviewPlayerConstructor", "PreviewPlayer");
            // Fallback points 0x23 inside the ctor (see
            // PREVIEW_PLAYER_CONSTRUCTOR_FALLBACK_BACK_OFFSET); dedupe treats
            // primary hit and rewound fallback hit as one candidate.
            if (Entry* ctor = FindEntryMut("PreviewPlayerConstructor"))
                ctor->fallbackRewind = 0x23;
            setPointer("InputPointer", 7);
            setPointer("LocalPlayerController", 3);
            setPointer("ViewMatrix", 3);
            setPointer("UiEnginePointer", 7);
            setPointer("MainMenuPanelPointer", 5);
            setPointer("HudPanelPointer", 3);
            setPointer("WorldColorBuffer", 3);
            setPointer("KillParticleManager", 3);
        }

        const char* StatusName(ResolveStatus s)
        {
            switch (s)
            {
            case ResolveStatus::Ok: return "OK";
            case ResolveStatus::Missing: return "MISSING";
            case ResolveStatus::Multi: return "MULTI";
            case ResolveStatus::BudgetExceeded: return "BUDGET";
            case ResolveStatus::Invalid: return "INVALID";
            }
            return "?";
        }
    }

    // --- Shared validators: single function used by fresh + cache paths. ---

    bool ValidateFunctionTarget(const char* module, std::uint8_t* address)
    {
        // POD-only locals: safe inside/around __try (C2712).
        if (!module || !address)
            return false;
        if (!M::IsInCodeSection(module, address))
            return false;
        if (!M::IsExecutableAddress(address))
            return false;
        std::uint8_t b0 = 0, b1 = 0;
        __try
        {
            b0 = address[0];
            b1 = address[1];
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        // Plausible x64 function starts (prologue set + common fallbacks).
        if (b0 == 0xCC)
            return false;
        const bool ok = (b0 == 0x40 && b1 == 0x53) || (b0 == 0x40 && b1 == 0x55) ||
            (b0 == 0x48 && (b1 == 0x89 || b1 == 0x83 || b1 == 0x8B || b1 == 0x85)) ||
            (b0 == 0x4C && (b1 == 0x89 || b1 == 0x8B || b1 == 0x8D)) ||
            (b0 == 0x49 && b1 == 0x8B) || (b0 == 0x44 && (b1 == 0x88 || b1 == 0x89)) ||
            (b0 == 0x55) || (b0 == 0x53) ||
            (b0 == 0x83 && b1 == 0xFA) || // Native particle destroy begins cmp edx, -1.
            (b0 == 0xE8) || (b0 == 0xE9); // call-site recipes point at E8
        return ok;
    }

    bool ValidatePointerTarget(const char* module, std::uint8_t* address, int preOffset)
    {
        if (!module || !address)
            return false;
        if (!M::IsInCodeSection(module, address))
            return false;
        std::uint8_t* decoded = M::GetAbsoluteAddress(address, preOffset);
        if (!decoded)
            return false;
        MEMORY_BASIC_INFORMATION mi{};
        if (VirtualQuery(decoded, &mi, sizeof(mi)) != sizeof(mi) || mi.State != MEM_COMMIT)
            return false;
        if ((mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
            return false;
        void* cell = nullptr;
        __try
        {
            cell = *reinterpret_cast<void**>(decoded);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        (void)cell; // null pre-init is fine; cell readability is the invariant
        return true;
    }

    namespace
    {
        bool ValidateEntryTarget(const Entry& e, std::uint8_t* address, const char*& outTag)
        {
            outTag = nullptr;
            if (e.kind == ResolveKind::Pointer)
            {
                if (!ValidatePointerTarget(e.module, address, e.pointerPreOffset))
                    return false;
                outTag = "ptr-readable";
                return true;
            }
            if (!ValidateFunctionTarget(e.module, address))
                return false;
            outTag = "exec+prologue";
            return true;
        }

        // Byte-recipe acceptance: in-code + executable only. The pattern bytes
        // themselves are the human-verified identity; the stricter prologue
        // allowlist applies to anchor/cache candidates only. (The allowlist
        // cannot enumerate every legit entry - 4C 8D, 49 8B, 48 85, 44 88
        // are all real function starts - so gating byte hits on it caused
        // false-negative core failures on the 2026-09-28 build.)
        bool ValidateByteHit(const Entry& e, std::uint8_t* address, const char*& outTag)
        {
            outTag = nullptr;
            if (!address)
                return false;
            if (e.kind == ResolveKind::Pointer)
                return ValidateEntryTarget(e, address, outTag);
            if (!M::IsInCodeSection(e.module, address))
                return false;
            if (!M::IsExecutableAddress(address))
                return false;
            outTag = "exec+bytes";
            return true;
        }

        // Raw multi-match scan: returns up to maxOut candidates in .text.
        std::size_t CollectCandidates(const char* moduleName, const char* recipe,
            std::uint8_t** out, std::size_t maxOut)
        {
            if (!moduleName || !recipe || !out || !maxOut)
                return 0;
            std::uint8_t* begin = nullptr;
            std::uint8_t* end = nullptr;
            if (!M::GetCodeRange(moduleName, begin, end) || !begin || !end || begin >= end)
                return 0;

            using PatternByte = std::pair<std::uint8_t, bool>;
            std::vector<PatternByte> sequence;
            {
                std::stringstream stream(recipe);
                std::string token;
                while (stream >> token)
                {
                    if (token == "?" || token == "??")
                    {
                        sequence.emplace_back(0, true);
                        continue;
                    }
                    if (token.size() != 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) ||
                        !std::isxdigit(static_cast<unsigned char>(token[1])))
                        return 0;
                    sequence.emplace_back(static_cast<std::uint8_t>(std::strtoul(token.c_str(), nullptr, 16)), false);
                }
            }
            if (sequence.empty())
                return 0;

            std::size_t found = 0;
            auto* cursor = begin;
            while (cursor < end && found < maxOut)
            {
                auto* hit = std::search(cursor, end, sequence.begin(), sequence.end(),
                    [](std::uint8_t byte, const PatternByte& pb) { return pb.second || byte == pb.first; });
                if (hit == end)
                    break;
                out[found++] = hit;
                cursor = hit + 1;
            }
            return found;
        }

        // --- Minimal SHA-256 (module-content identity for the cache). ---
        // Compact public-domain-style implementation; avoids new lib links.
        struct Sha256
        {
            std::uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
            std::uint64_t total = 0;
            std::uint8_t buf[64]{};
            std::size_t buflen = 0;
            static std::uint32_t Rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
            void Block(const std::uint8_t* p)
            {
                static const std::uint32_t k[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
                    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
                    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
                    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138,
                    0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624,
                    0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
                    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f,
                    0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
                std::uint32_t w[64]{};
                for (int i = 0; i < 16; ++i)
                    w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
                        (std::uint32_t(p[i * 4 + 2]) << 8) | std::uint32_t(p[i * 4 + 3]);
                for (int i = 16; i < 64; ++i)
                {
                    const std::uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                    const std::uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
                }
                std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
                for (int i = 0; i < 64; ++i)
                {
                    const std::uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
                    const std::uint32_t ch = (e & f) ^ (~e & g);
                    const std::uint32_t t1 = hh + S1 + ch + k[i] + w[i];
                    const std::uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
                    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
                    const std::uint32_t t2 = S0 + maj;
                    hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
                }
                h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
            }
            void Update(const std::uint8_t* data, std::size_t len)
            {
                total += len;
                while (len)
                {
                    const std::size_t take = (std::min)(sizeof(buf) - buflen, len);
                    std::memcpy(buf + buflen, data, take);
                    buflen += take;
                    data += take;
                    len -= take;
                    if (buflen == sizeof(buf))
                    {
                        Block(buf);
                        buflen = 0;
                    }
                }
            }
            std::string Hex()
            {
                std::uint64_t bits = total * 8;
                std::uint8_t pad = 0x80;
                Update(&pad, 1);
                std::uint8_t zero = 0;
                while (buflen != 56)
                    Update(&zero, 1);
                std::uint8_t lenb[8]{};
                for (int i = 0; i < 8; ++i)
                    lenb[i] = static_cast<std::uint8_t>(bits >> (56 - i * 8));
                // Append length without affecting total (manual block write).
                std::memcpy(buf + buflen, lenb, 8);
                Block(buf);
                char out[65]{};
                for (int i = 0; i < 8; ++i)
                    std::snprintf(out + i * 8, 9, "%08x", h[i]);
                return std::string(out, 64);
            }
        };

        // Module-content identity: SHA-256 over the executable code range
        // (bounded). Stronger than size.mtime: a copied binary with preserved
        // timestamps cannot inherit resolutions.
        // NOTE (C2712): the SEH probe lives in HashTextRange, which holds
        // only POD locals. ModuleCodeSha owns the Sha256/std::string state
        // outside __try.
        bool HashTextRange(const std::uint8_t* begin, std::size_t len, Sha256* out)
        {
            if (!begin || !out || !len)
                return false;
            std::size_t done = 0;
            __try
            {
                while (done < len)
                {
                    const std::size_t take = (std::min)(std::size_t{ 1u << 20 }, len - done);
                    out->Update(begin + done, take);
                    done += take;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
            return done == len;
        }

        std::string ModuleCodeSha(const char* moduleName)
        {
            std::uint8_t* begin = nullptr;
            std::uint8_t* end = nullptr;
            if (!M::GetCodeRange(moduleName, begin, end) || !begin || !end || begin >= end)
                return {};
            const std::size_t cap = 32u * 1024u * 1024u;
            std::size_t len = static_cast<std::size_t>(end - begin);
            if (len > cap)
                len = cap;
            Sha256 s;
            if (!HashTextRange(begin, len, &s))
                return {};
            return s.Hex();
        }

        // --- Validated cache (schema v1, disposable). ---
        inline constexpr int kCacheSchema = 1;

        std::string CachePath()
        {
            char tempPath[MAX_PATH]{};
            if (GetTempPathA(MAX_PATH, tempPath) == 0)
                return {};
            return std::string(tempPath) + CRYPT("evo_sigcache_v1.txt");
        }

        struct CacheLine
        {
            std::string moduleSha;
            std::string name;
            std::uint64_t offset = 0;
            int recipeKind = 0;
            std::string validation;
        };

        // Best-effort load: any parse/schema/hash problem => empty (rescan).
        std::vector<CacheLine> CacheLoad(const std::string& path)
        {
            std::vector<CacheLine> out;
            FILE* f = nullptr;
            if (path.empty() || fopen_s(&f, path.c_str(), "r") != 0 || !f)
                return out;
            char line[512]{};
            // First line: "schema <n>"
            if (!fgets(line, sizeof(line), f))
            {
                std::fclose(f);
                return out;
            }
            if (std::atoi(line + 7) != kCacheSchema)
            {
                std::fclose(f);
                return out; // schema mismatch: disposable, rescan
            }
            while (fgets(line, sizeof(line), f))
            {
                // moduleSha|name|offsetHex|recipeKind|validation
                std::string s(line);
                while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
                    s.pop_back();
                if (s.empty() || s[0] == '#')
                    continue;
                std::vector<std::string> parts;
                std::size_t pos = 0;
                while (parts.size() < 4)
                {
                    const std::size_t bar = s.find('|', pos);
                    if (bar == std::string::npos)
                        break;
                    parts.push_back(s.substr(pos, bar - pos));
                    pos = bar + 1;
                }
                if (parts.size() != 4)
                    continue;
                parts.push_back(s.substr(pos));
                CacheLine cl;
                cl.moduleSha = parts[0];
                cl.name = parts[1];
                cl.offset = std::strtoull(parts[2].c_str(), nullptr, 16);
                cl.recipeKind = std::atoi(parts[3].c_str());
                cl.validation = parts[4];
                if (!cl.moduleSha.empty() && !cl.name.empty())
                    out.push_back(cl);
            }
            std::fclose(f);
            return out;
        }

        void CacheSave(const std::string& path, const std::vector<CacheLine>& lines)
        {
            if (path.empty())
                return;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "w") != 0 || !f)
                return;
            std::fprintf(f, "schema %d\n", kCacheSchema);
            for (const auto& cl : lines)
            {
                std::fprintf(f, "%s|%s|%llx|%d|%s\n", cl.moduleSha.c_str(), cl.name.c_str(),
                    static_cast<unsigned long long>(cl.offset), cl.recipeKind, cl.validation.c_str());
            }
            std::fclose(f);
        }

        const CacheLine* CacheFind(const std::vector<CacheLine>& lines, const std::string& moduleSha, const char* name)
        {
            if (!name)
                return nullptr;
            for (const auto& cl : lines)
            {
                if (cl.moduleSha == moduleSha && cl.name == name)
                    return &cl;
            }
            return nullptr;
        }

        // Anchor discovery: string -> .rdata hits -> LEA xrefs -> function
        // starts. Bounded; appends validated-unique outcome to trace.
        ResolveResult ResolveViaAnchors(const Entry& e, std::string& trace, std::size_t& workBudget)
        {
            ResolveResult rr;
            const std::uint8_t* codeBeginRaw = nullptr;
            const std::uint8_t* codeEndRaw = nullptr;
            {
                std::uint8_t* b = nullptr;
                std::uint8_t* en = nullptr;
                if (!M::GetCodeRange(e.module, b, en) || !b || !en || b >= en)
                    return rr;
                codeBeginRaw = b;
                codeEndRaw = en;
            }
            std::uint8_t* validHits[Anchors::kMaxCandidates]{};
            std::size_t validCount = 0;
            std::size_t anchorIdx = 0;
            for (; anchorIdx < kMaxAnchors && e.anchors[anchorIdx].anchorString; ++anchorIdx)
            {
                const AnchorRecipe& ar = e.anchors[anchorIdx];
                const char* needle = ar.anchorString;
                const std::size_t needleLen = std::strlen(needle);
                if (!needleLen)
                {
                    trace += "  anchor[" + std::to_string(anchorIdx) + "] empty\n";
                    continue;
                }
                // Search .rdata first, then fall back to whole-image readable
                // range via section hints. Keep it simple: .rdata + .data.
                const char* sections[3] = { ar.sectionHint ? ar.sectionHint : ".rdata", ".data", nullptr };
                const std::uint8_t* strHits[Anchors::kMaxStringHits]{};
                std::size_t nStr = 0;
                for (int si = 0; si < 2 && nStr == 0; ++si)
                {
                    const std::uint8_t* sb = nullptr;
                    const std::uint8_t* se = nullptr;
                    if (!Anchors::FindSection(e.module, sections[si], sb, se) || !sb || !se || sb >= se)
                        continue;
                    nStr = Anchors::FindBytes(sb, se, needle, needleLen,
                        strHits, Anchors::kMaxStringHits);
                }
                char abuf[128]{};
                std::snprintf(abuf, sizeof(abuf), "  anchor[%u] \"%s\" strHits=%u\n",
                    static_cast<unsigned>(anchorIdx), needle, static_cast<unsigned>(nStr));
                trace += abuf;
                if (!nStr)
                    continue;
                for (std::size_t s = 0; s < nStr; ++s)
                {
                    if (workBudget == 0)
                    {
                        rr.status = ResolveStatus::BudgetExceeded;
                        trace += "  anchor budget exceeded\n";
                        return rr;
                    }
                    std::uint8_t* xrefs[Anchors::kMaxXrefs]{};
                    const std::size_t nX = Anchors::CollectLeaXrefs(codeBeginRaw, codeEndRaw,
                        strHits[s], xrefs, Anchors::kMaxXrefs);
                    char xbuf[128]{};
                    std::snprintf(xbuf, sizeof(xbuf), "    str[%u] xrefs=%u\n",
                        static_cast<unsigned>(s), static_cast<unsigned>(nX));
                    trace += xbuf;
                    for (std::size_t x = 0; x < nX; ++x)
                    {
                        if (workBudget == 0)
                        {
                            rr.status = ResolveStatus::BudgetExceeded;
                            trace += "  anchor budget exceeded\n";
                            return rr;
                        }
                        --workBudget;
                        if (++g_workUsed > kMaxWorkGlobal)
                        {
                            rr.status = ResolveStatus::BudgetExceeded;
                            trace += "  global budget exceeded\n";
                            return rr;
                        }
                        // Pointer kind: the LEA itself is the candidate.
                        // Function kind: walk back to the enclosing start.
                        std::uint8_t* cand = (e.kind == ResolveKind::Pointer)
                            ? xrefs[x]
                            : Anchors::WalkBackToFunctionStart(xrefs[x]);
                        if (!cand)
                        {
                            trace += "    candidate: no function start (skip)\n";
                            continue;
                        }
                        const char* tag = nullptr;
                        if (!ValidateEntryTarget(e, cand, tag))
                        {
                            trace += "    candidate REJECTED: validator\n";
                            continue;
                        }
                        // De-dupe identical starts from multiple xrefs.
                        bool dup = false;
                        for (std::size_t v = 0; v < validCount; ++v)
                        {
                            if (validHits[v] == cand)
                            {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup && validCount < Anchors::kMaxCandidates)
                            validHits[validCount++] = cand;
                    }
                }
            }
            if (validCount == 1)
            {
                rr.status = ResolveStatus::Ok;
                rr.address = validHits[0];
                rr.recipe = RecipeKind::Anchor;
                rr.validation = "anchor+validator";
                rr.recipeIndex = 100; // anchor space (distinct from byte indices)
                trace += "  anchor result: OK (1 valid)\n";
            }
            else if (validCount > 1)
            {
                rr.status = ResolveStatus::Multi;
                trace += "  anchor result: MULTI valid=" + std::to_string(validCount) + "\n";
            }
            return rr;
        }

        // Full pipeline for one entry: cache -> byte recipes -> anchors.
        // Uniqueness is judged AFTER validation (2 raw xrefs with 1 valid ==
        // OK; 2 valid == MULTI).
        ResolveResult ResolveEntry(const Entry& e, const std::vector<CacheLine>& cache,
            const std::string& moduleSha, std::string& trace, std::size_t& workBudget)
        {
            ResolveResult rr;
            // 1) Cache candidate through the SAME validator.
            // Render entries require a fresh exactly-one byte hit even with a cache.
            const bool exactRenderRecipe = e.feature &&
                (std::strcmp(e.feature, kViewmodelRender) == 0 ||
                 std::strcmp(e.feature, kWeaponColor) == 0 ||
                 std::strcmp(e.feature, kGloveColor) == 0 ||
                 std::strcmp(e.feature, kHandsChams) == 0);
            if (!moduleSha.empty() && !exactRenderRecipe)
            {
                const CacheLine* cl = CacheFind(cache, moduleSha, e.name);
                if (!cl)
                {
                    trace += "  cache MISS\n";
                }
                else
                {
                    HMODULE mod = GetModuleHandleA(e.module);
                    std::uint8_t* addr = mod ? reinterpret_cast<std::uint8_t*>(mod) + cl->offset : nullptr;
                    const char* tag = nullptr;
                    if (addr && ValidateEntryTarget(e, addr, tag))
                    {
                        rr.status = ResolveStatus::Ok;
                        rr.address = addr;
                        rr.recipe = RecipeKind::Cache;
                        rr.validation = tag;
                        trace += "  cache HIT validated\n";
                        return rr;
                    }
                    trace += "  cache REJECTED (stale)\n";
                }
            }
            // 2) Byte recipes: collect-then-validate, uniqueness after filter.
            // Dedupe key normalizes recipes[1] interior hits by fallbackRewind
            // so a primary start and its own fallback interior count as one.
            // Ties prefer the lower recipe index (primary first).
            {
                std::uint8_t* valid[16]{};
                int validRecipe[16]{};
                std::size_t nValid = 0;
                int winRecipe = -1;
                const char* winTag = nullptr;
                bool sawMulti = false;
                bool sawBudget = false;
                auto normKey = [&](std::uint8_t* cand, std::size_t r) -> std::uint8_t*
                {
                    if (r == 1 && e.fallbackRewind && cand)
                        return cand - e.fallbackRewind;
                    return cand;
                };
                for (std::size_t r = 0; r < kMaxRecipes && e.recipes[r]; ++r)
                {
                    if (workBudget == 0)
                    {
                        sawBudget = true;
                        break;
                    }
                    --workBudget;
                    const std::size_t hits = M::CountMatches(e.module, e.recipes[r], 4);
                    char bbuf[128]{};
                    std::snprintf(bbuf, sizeof(bbuf), "  byte[%u] raw=%u\n",
                        static_cast<unsigned>(r), static_cast<unsigned>(hits));
                    trace += bbuf;
                    if (hits == 0)
                        continue;
                    if (hits > 1 && e.kind == ResolveKind::Function)
                    {
                        // Don't stop: a later (more specific) recipe or anchor
                        // may still yield a unique validated target. Record it.
                        sawMulti = true;
                        continue;
                    }
                    std::uint8_t* cands[16]{};
                    const std::size_t n = CollectCandidates(e.module, e.recipes[r], cands, 16);
                    for (std::size_t c = 0; c < n; ++c)
                    {
                        const char* tag = nullptr;
                        if (!ValidateByteHit(e, cands[c], tag))
                        {
                            trace += "    byte candidate REJECTED: validator\n";
                            continue;
                        }
                        std::uint8_t* key = normKey(cands[c], r);
                        bool dup = false;
                        for (std::size_t v = 0; v < nValid; ++v)
                        {
                            if (normKey(valid[v], static_cast<std::size_t>(validRecipe[v])) == key)
                            {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup && nValid < 16)
                        {
                            valid[nValid] = cands[c];
                            validRecipe[nValid] = static_cast<int>(r);
                            ++nValid;
                            // Prefer the lowest recipe index on ties.
                            if (winRecipe < 0 || static_cast<int>(r) < winRecipe)
                            {
                                winRecipe = static_cast<int>(r);
                                winTag = tag;
                            }
                        }
                        if (e.kind == ResolveKind::Pointer && nValid >= 1)
                            break; // pointer: first validated wins
                    }
                    if (e.kind == ResolveKind::Pointer && nValid >= 1)
                        break;
                }
                if (nValid == 1)
                {
                    rr.status = ResolveStatus::Ok;
                    // Return the raw hit of the winning recipe (call-site
                    // rewind logic keys off the recipe string, unchanged).
                    for (std::size_t v = 0; v < nValid; ++v)
                    {
                        if (validRecipe[v] == winRecipe)
                        {
                            rr.address = valid[v];
                            break;
                        }
                    }
                    rr.recipe = RecipeKind::Byte;
                    rr.validation = winTag;
                    rr.recipeIndex = winRecipe;
                    trace += "  byte result: OK\n";
                    return rr;
                }
                if (nValid > 1)
                {
                    // Function hooks: ambiguous even after validation.
                    // Pointers already returned at first valid above.
                    rr.status = ResolveStatus::Multi;
                    trace += "  byte result: MULTI valid=" + std::to_string(nValid) + "\n";
                    return rr;
                }
                if (sawBudget)
                {
                    rr.status = ResolveStatus::BudgetExceeded;
                    trace += "  byte result: BUDGET\n";
                    return rr;
                }
                if (sawMulti)
                    trace += "  byte raw MULTI (trying anchors)\n";
            }
            // 3) Anchors expand discovery; acceptance stays strict.
            {
                ResolveResult ar = ResolveViaAnchors(e, trace, workBudget);
                if (ar.status == ResolveStatus::Ok || ar.status == ResolveStatus::Multi ||
                    ar.status == ResolveStatus::BudgetExceeded)
                    return ar;
            }
            rr.status = ResolveStatus::Missing;
            return rr;
        }
    }

    bool ResolveAll()
    {
        ConfigureResolvers();
        bool coreOk = true;
        g_workUsed = 0;

        // Failure-only detail lives in %TEMP%\evo_sigs.log. Successful entries
        // stay silent; the console gets one compact summary line.
        char tempPath[MAX_PATH]{};
        std::string sigLogPath;
        if (GetTempPathA(MAX_PATH, tempPath) != 0)
        {
            sigLogPath = std::string(tempPath) + CRYPT("evo_sigs.log");
            FILE* clear = nullptr;
            if (fopen_s(&clear, sigLogPath.c_str(), "w") == 0 && clear)
            {
                std::fprintf(clear, "--- evo sig resolve start ---\n");
                std::fclose(clear);
            }
        }
        auto logFailure = [&](const std::string& block)
        {
            if (!sigLogPath.empty())
            {
                FILE* f = nullptr;
                if (fopen_s(&f, sigLogPath.c_str(), "a") == 0 && f)
                {
                    std::fprintf(f, "%s", block.c_str());
                    std::fclose(f);
                }
            }
            OutputDebugStringA(block.c_str());
        };

        // Load validated cache once per ResolveAll (disposable on any error).
        const std::string cachePath = CachePath();
        std::vector<CacheLine> cache = CacheLoad(cachePath);
        // Module SHA per module (memoized within this call).
        std::string shaClient, shaPanorama, shaDx11, shaRes;
        auto shaFor = [&](const char* mod) -> const std::string&
        {
            if (std::strcmp(mod, "client.dll") == 0)
            {
                if (shaClient.empty())
                    shaClient = ModuleCodeSha(mod);
                return shaClient;
            }
            if (std::strcmp(mod, "panorama.dll") == 0)
            {
                if (shaPanorama.empty())
                    shaPanorama = ModuleCodeSha(mod);
                return shaPanorama;
            }
            if (std::strcmp(mod, "rendersystemdx11.dll") == 0)
            {
                if (shaDx11.empty())
                    shaDx11 = ModuleCodeSha(mod);
                return shaDx11;
            }
            if (shaRes.empty())
                shaRes = ModuleCodeSha(mod);
            return shaRes;
        };

        std::vector<CacheLine> cacheOut;
        cacheOut.reserve(kEntryCount);

        for (std::size_t i = 0; i < kEntryCount; ++i)
        {
            Entry& e = g_entries[i];
            e.resolved = nullptr;
            e.usedRecipe = nullptr;
            e.hits = 0;
            e.healthy = false;
            e.status = ResolveStatus::Missing;
            e.usedKind = RecipeKind::None;
            e.validation = nullptr;

            std::string trace = std::string("[") + (e.name ? e.name : "?") + "]\n";
            std::size_t workBudget = kMaxWorkPerResolver;
            const std::string& msha = shaFor(e.module ? e.module : "");
            ResolveResult rr = ResolveEntry(e, cache, msha, trace, workBudget);

            if (rr.status == ResolveStatus::Ok && rr.address)
            {
                e.resolved = rr.address;
                e.healthy = true;
                e.status = ResolveStatus::Ok;
                e.usedKind = rr.recipe;
                e.validation = rr.validation;
                e.hits = 1;
                // usedRecipe keeps legacy meaning for offset-switch call
                // sites (strcmp): byte recipe string, else anchor marker.
                if (rr.recipe == RecipeKind::Byte && rr.recipeIndex >= 0 &&
                    e.recipes[rr.recipeIndex])
                    e.usedRecipe = e.recipes[rr.recipeIndex];
                else
                    e.usedRecipe = "__anchor_or_cache__";
                // Stage validated result for cache save.
                HMODULE mod = GetModuleHandleA(e.module);
                if (mod && !msha.empty())
                {
                    CacheLine cl;
                    cl.moduleSha = msha;
                    cl.name = e.name ? e.name : "";
                    cl.offset = static_cast<std::uint64_t>(rr.address - reinterpret_cast<std::uint8_t*>(mod));
                    cl.recipeKind = static_cast<int>(rr.recipe);
                    cl.validation = rr.validation ? rr.validation : "";
                    cacheOut.push_back(cl);
                }
            }
            else
            {
                e.status = rr.status;
            }

            char line[256]{};
            std::snprintf(line, sizeof(line), "[ evo ] sig %-28s %-20s %s recipe=%d",
                e.name ? e.name : "?",
                e.module ? e.module : "?",
                e.healthy ? "OK" : (e.required ? "FAILED(required)" : "missing(optional)"),
                e.healthy ? (e.usedKind == RecipeKind::Byte && e.usedRecipe == e.recipes[0] ? 0 : 1) : -1);
            trace += std::string("  result ") + StatusName(rr.status) + "\n";
            if (!e.healthy)
            {
                logFailure(trace + line + "\n");
            }
            if (e.required && !e.healthy)
                coreOk = false;
            if (g_workUsed > kMaxWorkGlobal)
                break; // global budget: stop, rest stay MISSING
        }

        if (coreOk && !cacheOut.empty())
            CacheSave(cachePath, cacheOut);

        if (coreOk)
            EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "signatures %u/%u",
                static_cast<unsigned>(HealthyCount()), static_cast<unsigned>(kEntryCount));
        else
            EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "signatures %u/%u core failed",
                static_cast<unsigned>(HealthyCount()), static_cast<unsigned>(kEntryCount));

        g_resolved = true;
        return coreOk;
    }

    std::uint8_t* Get(const char* name)
    {
        ConfigureResolvers();
        Entry* e = nullptr;
        for (std::size_t i = 0; i < kEntryCount; ++i)
        {
            if (g_entries[i].name && name && std::strcmp(g_entries[i].name, name) == 0)
            {
                e = &g_entries[i];
                break;
            }
        }
        if (!e)
            return nullptr;
        if (e->healthy && e->resolved)
            return e->resolved;

        // On-demand fallback through the same pipeline (no cache write, no
        // logging spam); healthy result is cached.
        std::vector<CacheLine> empty;
        std::string trace;
        std::size_t workBudget = kMaxWorkPerResolver;
        ResolveResult rr = ResolveEntry(*e, empty, {}, trace, workBudget);
        if (rr.status == ResolveStatus::Ok && rr.address)
        {
            const char* tag = nullptr;
            if (ValidateEntryTarget(*e, rr.address, tag))
            {
                e->resolved = rr.address;
                e->usedKind = rr.recipe;
                e->validation = tag;
                if (rr.recipe == RecipeKind::Byte && rr.recipeIndex >= 0 && e->recipes[rr.recipeIndex])
                    e->usedRecipe = e->recipes[rr.recipeIndex];
                e->hits = 1;
                e->healthy = true;
                e->status = ResolveStatus::Ok;
                return rr.address;
            }
        }
        return nullptr;
    }

    bool IsFeatureAlive(const char* feature)
    {
        if (!feature)
            return false;

        bool any = false;
        for (std::size_t i = 0; i < kEntryCount; ++i)
        {
            if (!g_entries[i].feature || std::strcmp(g_entries[i].feature, feature) != 0)
                continue;
            any = true;
            if (!g_entries[i].healthy)
                return false;
        }
        return any;
    }

    std::size_t Count()
    {
        return kEntryCount;
    }

    std::size_t HealthyCount()
    {
        std::size_t n = 0;
        for (std::size_t i = 0; i < kEntryCount; ++i)
            n += g_entries[i].healthy ? 1 : 0;
        return n;
    }

    const Entry* Entries(std::size_t& outCount)
    {
        outCount = kEntryCount;
        return g_entries;
    }

    const char* UsedRecipe(const char* name)
    {
        for (std::size_t i = 0; i < kEntryCount; ++i)
        {
            if (g_entries[i].name && name && std::strcmp(g_entries[i].name, name) == 0)
                return g_entries[i].healthy ? g_entries[i].usedRecipe : nullptr;
        }
        return nullptr;
    }

    std::uint8_t* GetFirstValidPointer(const char* name, int preOffset)
    {
        ConfigureResolvers();
        Entry* entry = nullptr;
        for (std::size_t i = 0; i < kEntryCount; ++i)
        {
            if (g_entries[i].name && name && std::strcmp(g_entries[i].name, name) == 0)
            {
                entry = &g_entries[i];
                break;
            }
        }
        if (!entry)
            return nullptr;
        if (entry->healthy && entry->resolved)
            return entry->resolved;

        // Try every recipe, every candidate: first with a sane RIP target wins.
        for (std::size_t r = 0; r < kMaxRecipes && entry->recipes[r]; ++r)
        {
            std::uint8_t* candidates[16]{};
            const std::size_t n = CollectCandidates(entry->module, entry->recipes[r], candidates, 16);
            for (std::size_t c = 0; c < n; ++c)
            {
                const int pre = (entry->kind == ResolveKind::Pointer) ? entry->pointerPreOffset : preOffset;
                if (!ValidatePointerTarget(entry->module, candidates[c], pre))
                    continue;
                return candidates[c];
            }
        }
        return nullptr;
    }
}
