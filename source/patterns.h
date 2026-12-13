#pragma once

namespace Patterns
{
    // Optional hull prediction layout evidence, verified offline in client.dll.
    inline constexpr const char* PredictionBoxLayout="C6 41 28 02 0F 10 02 0F 11 01 F2 0F 10 4A 10 F2 0F 11 49 10 C3";
    inline constexpr const char* PredictionTraceLayout="F2 41 0F 10 46 1C F2 0F 11 83 90 00 00 00 41 8B 46 24 89 83 98 00 00 00";
    inline constexpr const char* PredictionMovementOrigin="40 53 48 83 EC 20 48 8B 99 ? ? ? ? 90 80 BB ? ? ? ? 00 74 ? 48 8B CB E8 ? ? ? ? 48 8D 83 C8 00 00 00 48 83 C4 20 5B C3";
    inline constexpr const char* PredictionMovementFilter="48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 0F B6 41 39 33 FF C7 41 34 FF FF 00 0F";
    inline constexpr const char* PredictionMovementMask="48 8B 88 ? ? ? ? 4C 8B D1 49 83 CA 20 84 D2 4C 0F 44 D1";
    inline constexpr const char* PredictionGroundProbe="F3 0F 10 44 24 58 F3 0F 58 05 ? ? ? ? F3 0F 11 44 24 58 4C 39 6F 38";
    inline constexpr const char* PredictionGroundLift="F3 0F 10 44 24 68 F3 0F 58 05 ? ? ? ? F3 0F 11 44 24 78 E8 ? ? ? ? 48 8B 45 A0";
    inline constexpr const char* MoveCreateStep = "48 8B 0E E8 ? ? ? ? 48 8B D0 48 8B CE E8 ? ? ? ? 48 8B C8 8B 51 10 F3 0F 10 47 F0 83 CA 04";
    inline constexpr const char* MoveAppendStep = "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 48 8B FA 48 8B 49 10 48 85 C9 74 07 8B 01 3B 43 0C";
    inline constexpr const char* MoveStepLayout = "83 49 10 40 F3 0F 11 41 34 F3 0F 10 47 0C F3 0F 11 44 24 4C";
    inline constexpr const char* MoveJumpSpeedScale = "F3 0F 10 B1 ? ? ? ? F3 0F 59 35 ? ? ? ? 0F 2F C6 73 ? 48 89 5C 24 30";
    inline constexpr const char* HistoryUploadBoundary = "48 89 54 24 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 08 FF FF FF 48 81 EC F8 01 00 00";
    inline constexpr const char* HistorySceneLayout = "49 8B 46 08 49 8B 5E 10 4C 8B A0 D8 00 00 00 44 8B A8 D0 00 00 00 48 8B 42 08";
    inline constexpr const char* HistoryFrameCacheLayout = "4C 8B A2 08 01 00 00 49 8B E8 48 8B F2 41 89 5D 00 4D 85 E4";
    inline constexpr const char* HistoryMeshCacheLayout = "49 8B 5F 40 33 D2 8B 05 ? ? ? ? 89 45 90 49 8B 47 08";
    inline constexpr const char* AimHitboxGroupLayout = "48 8D 05 ? ? ? ? C7 45 E0 C3 5B FD 69 4D 8D 4D 38 48 89 45 E8";
    inline constexpr const char* AimSetViewAngles = "85 D2 75 3D 48 63 81 50 0B 00 00 F2 41 0F 10 00";
    inline constexpr const char* AimBoneIndex = "44 8B 42 08 48 8B 12 E9 ? ? ? ? CC CC CC CC 8B 52 34";

    inline constexpr const char* AimCreateMove = "85 D2 0F 85 ? ? ? ? 48 8B C4 44 88 40 18 89 50 10 48 89 48 08 55 53 56 41 54";
    inline constexpr const char* AimCommandManager = "41 56 41 57 48 83 EC 48 48 8D 54 24 68 E8 ? ? ? ? 8B 44 24 68 83 F8 FF";
    inline constexpr const char* AimCommandLayout = "48 8D 8F 28 59 00 00 89 B7 10 59 00 00 48 89 B7 18 59 00 00 89 B7 20 59 00 00 E8 ? ? ? ? 4C 8B 74 24 70";
    inline constexpr const char* AimHistoryLayout = "8B 8F A4 30 00 00 8B 96 D0 10 00 00 FF C9 03 D1 81 E2 03 00 00 80";
    inline constexpr const char* AimRewindLayout = "48 89 B5 40 04 00 00 48 8B 74 24 50 48 8B 6C 24 58";
    inline constexpr const char* AimHitboxList = "48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B F9 41 8B C1 48 8B 89 E0 01 00 00";
    inline constexpr const char* AimBoneCount = "85 D2 74 27 83 EA 01 74 1B 83 FA 01 75 13 48 8B 81 50 03 00 00";
    inline constexpr const char* AimBoneStorage = "49 8B 87 C0 01 00 00 49 8D 9F 80 01 00 00 48 8B 0B";
    inline constexpr const char* AimPhysicsWorld = "4C 8B 25 ? ? ? ? 24 C9 0C 49 66 0F 7F 45 B0 88 45 D9 48 8B CB";
    inline constexpr const char* AimTraceShape = "48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 F0 DB FF FF";
    inline constexpr const char* AimClipHitboxes = "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 53 56 57 48 8D AC 24 C8 F3 FF FF 48 81 EC 38 0D 00 00 49 8B 00";
    inline constexpr const char* AimTraceFilter = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 0F B6 41 39 33 FF 24 C9 C7 41 34 FF FF 00 0F 0C 49 C6 41 38 03";
    // Spread primitives (verified offline against installed client.dll via
    // rizin disassembly; velocity-derived shapes corrected to true bytes):
    // - GetInaccuracy: weapon inaccuracy getter (function start).
    // - TickViewAngles: spread seed from (angles, tick); calls into hashing.
    // - CalcSpreadSite: call site into weapon_calculate_spread; the E8 at
    //   +8 resolves the target (GetAbsoluteAddress(site, 9, 0)).
    inline constexpr const char* SpreadGetInaccuracy = "48 89 5C 24 10 55 56 57 48 81 EC B0 00 00 00 44 0F 29 84 24 80 00 00 00 49 8B F0 48 8B EA 48 8B F9 E8 ? ? ? ?";
    inline constexpr const char* SpreadTickAngles = "48 89 5C 24 08 57 48 81 EC F0 00 00 00 F3 0F 10 0A 48 8D 8C 24 10 01 00 00 41 8B D8 48 8B FA E8 ? ? ? ?";
    inline constexpr const char* SpreadCalcSite = "F3 44 0F 11 44 24 20 E8 ? ? ? ? 48 8D 85 B0 00 00 00";

    inline constexpr const char* KillParticleTint = "44 89 44 24 18 55 53 56 48 8D 6C 24 C0 48 81 EC 40 01 00 00 0F 29 BC 24 00 01 00 00 0F 28 FB 41 8B D8";
    // The post-update csgo_input reference is loaded by LEA at byte offset 7.
    inline constexpr const char* InputPointer = "84 C0 74 0C 48 8D 0D ? ? ? ? E8 ? ? ? ?";
    inline constexpr const char* InputPointerLegacy = "48 8B 0D ? ? ? ? 8B D3 E8 ? ? ? ? ? ? ? ? F2 0F 11 45";
    inline constexpr const char* LocalPlayerController = "48 39 1D ? ? ? ? 75 04 B0 01";
    inline constexpr const char* GetLocalPawn = "E8 ? ? ? ? 48 8B F0 48 85 C0 74 ? 48 8D 15 ? ? ? ? B9";
    inline constexpr const char* FrameStageNotify = "48 89 5C 24 18 48 89 6C 24 20 57 48 83 EC 40 48 8B F9";
    inline constexpr const char* GetBaseEntity = "4C 8D 49 10 81 FA FE 7F 00 00 ? ? 8B CA C1 F9 09 83 F9 3F ? ? 48 63 C1 4D";
    // Verified unique in the installed client. LEA +3 resolves the first view's
    // 4x4 world-to-clip matrix, also consumed by the native projection helper.
    inline constexpr const char* ViewMatrix = "48 8D 0D ? ? ? ? 48 C1 E0 06 48 03 C1 C3";
    inline constexpr const char* GetMatrixForView = "48 8B C4 48 89 68 ? 48 89 70 ? 57 48 81 EC ? ? ? ? 0F 29 70 ? 49 8B F1";

    inline constexpr const char* AgentSetModel = "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24";
    inline constexpr const char* AgentPrecache = "40 53 55 57 48 81 EC 80 00 00 00";
    inline constexpr const char* ItemSystem = "48 83 EC 28 48 8B 05 ? ? ? ? 48 85 C0 0F 85 81";
    inline constexpr const char* WeaponUpdateCompositeMaterial = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 44 0F B6 F2 48 8B F9";
    // 2026-09-28 build: old primary lost its tail (0 hits); re-anchored on the
    // larger stack frame + item-system LEA + distinctive reg sequence.
    // 2026-10-08 build: prologue recompiled (0 hits on both primary and
    // kFbWeaponSkin prefix). Re-anchored on the new frame setup at
    // client.dll .text+0x12ed5a0 (verified unique offline).
    inline constexpr const char* WeaponUpdateSkin = "4C 8B DC 45 88 43 18 88 54 24 10 53 41 57 48 83 EC 48";
    inline constexpr const char* SetAttributeValueByNameCall = "E8 ? ? ? ? 66 41 0F 6E D4";
    inline constexpr const char* UpdateBodyGroupChoiceCall = "E8 ? ? ? ? 48 8B 9C 24 ? ? ? ? 4C 8B B4 24 ? ? ? ? 48 83 C4";
    // Unique current-client callsite for C_CSPlayerPawn::SetBodyGroup. At the
    // callsite RCX is pawn, RDX is the group name and R8D is its value.
    inline constexpr const char* PlayerSetBodyGroupCall = "E8 ? ? ? ? EB 0C 48 8B CF";
    inline constexpr const char* GloveCreatePaintKit = "48 89 5C 24 ? 56 48 83 EC ? 48 8B 01 FF 50";
    // Unique current-client callsite for CCSInventoryManager::Get(); resolve its
    // first relative call (verified against the installed client.dll).
    inline constexpr const char* InventoryManagerGetCall = "E8 ? ? ? ? 48 8B D8 E8 ? ? ? ? 8B 70";
    // CCSPlayerInventory::GetItemInLoadout(int team, int slot): current-client
    // prologue validates team in EDX and slot in R8D.
    inline constexpr const char* GetItemInLoadout = "40 55 48 83 EC ? 49 63 E8";
    inline constexpr const char* KnifeUpdateSubclass = "4C 8B DC 53 48 81 EC ? ? ? ? 48 8B 41";
    inline constexpr const char* AddKeyChainEntity = "44 88 44 24 ? 48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24";
    inline constexpr const char* SetMeshGroupMask = "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 99 ? ? ? ? 48 8B 71";

    inline constexpr const char* RegenerateSkins = "48 83 EC ? E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 10";
    inline constexpr const char* FindHudElement = "40 53 48 83 EC ? 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24";
    inline constexpr const char* ClearHudWeapon = "49 8B E3 5F C3 48 8B CB E8 ? ? ? ? 48 8B CB E8 ? ? ? ?";
    // ClearHudWeaponLegacy retired 2026-10 (matched a lookalike loop in current
    // client.dll, breaking the recipe-union dedupe). Kept out of the entry on purpose.
    inline constexpr const char* BuildModernSkin = "48 85 C9 0F 84 ? ? ? ? 48 8B C4 48 89 50 10";
    // 2026-09-29 build: old prologue mutated (0 hits). Re-anchored IIA-style:
    // two independent game call sites pass ("keychain", 0x0AA5272A, nullptr)
    // into file+0x10bcab0, whose body is a hash-dict find (16-byte stride,
    // bool* out-param) matching the AddonDictFindFn typedef. Verified 1 hit.
    inline constexpr const char* FindHudKeychainAddon = "48 89 5C 24 18 57 41 56 41 57 48 83 EC 20 49 8B F9 45 8B F0 45 33 C9 4C 8B FA 48 8B D9";
    inline constexpr const char* RemoveHudKeychainAddon = "48 83 EC 28 48 85 C9 0F 84 ? ? ? ? 48 8B 51 10 8B 42 30 0F BA E0 0B 73 07 C1 E8";

    inline constexpr const char* RasteriseSvg = "48 8B C4 48 89 58 ? 48 89 70 ? 48 89 78 ? 55 41 54 41 55 41 56 41 57 48 8D 68 ? 48 81 EC ? ? ? ? 4C 8B AD";

    inline constexpr const char* CreatePreviewItem =
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 "
        "48 B8 FF 7F FF 7F FF 7F FF 7F 48 8B FA 48 39 05 ? ? ? ? 48 8B F1 75 1A";
    inline constexpr const char* DecodePreviewString =
        "40 55 41 54 41 55 41 56 41 57 48 81 EC 00 01 00 00 "
        "48 8D 6C 24 20 48 89 9D 18 01 00 00 4D 8B F8";

    // Native helpers used for the final-sticker transition. PreviewStickerInModelPanel
    // exposes the preview panel pointer; ReleaseCompositeMaterials clears stale materials.
    // Both signatures were verified unique against client_latest_28-08-26.dll.
    inline constexpr const char* PreviewStickerInModelPanel =
        "48 85 D2 0F 84 ? ? ? ? 48 89 6C 24 18 57 48 83 EC 40 "
        "48 8B CA 48 89 5C 24 50 49 8B F9";
    inline constexpr const char* ReleaseCompositeMaterials =
        "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 "
        "44 0F B6 F2 48 8B F9 E8 ? ? ? ? 45 33 FF 48 8B F0";

    inline constexpr const char* UiEnginePointer = "48 89 78 ? 48 89 0D ? ? ? ?";
    // CUIEngineSource2::RunScript, vtable slot 77 (verified: references
    // "RunScript" + "CUIEngine::RunScript (compile+run)" profile scopes,
    // enters v8 Isolate/HandleScope/Context). Prologue bytes unique in panorama.dll.
    inline constexpr const char* RunPanoramaScript =
        "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 53 56 57 41 54 41 56 41 57 "
        "48 8D 6C 24 90 48 81 EC 70 01 00 00";
    // The shorter prefix also matches an unrelated panel helper. The trailing
    // [rcx+8] load anchors the menu panel accessor used by the preview root.
    inline constexpr const char* MainMenuPanelPointer = "EC ? 48 8B 05 ? ? ? ? 48 8D 15 ? ? ? ? 48 8B 48 08";
    inline constexpr const char* HudPanelPointer = "48 89 35 ? ? ? ? E8 ? ? ? ? 48 85";
    inline constexpr const char* PanoramaCreateRenderTargets =
        "4C 8B DC 55 57 41 55 49 8D AB 68 FD FF FF 48 81 EC 80 03 00 00 "
        "48 83 B9 98 00 00 00 00 48 8B F9 0F 85 ? ? ? ?";
    inline constexpr const char* PanoramaAcquireLayerRt =
        "40 53 56 48 83 EC 78 48 FF 81 A0 00 00 00 48 8D B1 D0 02 00 00 "
        "48 89 7C 24 68 48 8B F9 4C 89 64 24 60 4C 89 6C 24 58 "
        "4C 8B EA 4C 89 74 24 50";
    // CTextureManagerDx11::GetResourceView, used to identify the preview's
    // composition SRV by its unique Panorama texture name instead of dimensions.
    // 2026-09-28 build: PGO-duplicated (2 copies, ~0x640 apart, differ only in
    // disp32s). Pinned to the first copy via its JCC displacement - same copy
    // the pre-registry hook used. If this goes MISSING again, re-probe both
    // copies; dual-hooking is the follow-up if the game routes via copy #2.
    inline constexpr const char* TextureManagerGetResourceView =
        "48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 48 89 4C 24 ? 55 41 54 41 55 41 56 41 57 "
        "48 8D 6C 24 ? 48 81 EC ? ? ? ? 33 FF 4D 0F BE F8 89 7D ? 45 0F B6 E1 4C 8B 2D "
        "? ? ? ? 48 8B DA 48 85 D2 0F 84 B1 04 00 00";
    inline constexpr const char* PreviewPlayerConstructor =
        "48 89 5C 24 10 57 48 83 EC 20 48 8B F9 E8 ? ? ? ? "
        "C7 87 ? ? 00 00 00 00 80 3F 48 8D 05 ? ? ? ? 48 89 07";
    inline constexpr const char* PreviewPlayerConstructorFallback =
        "48 89 07 48 8D 0D ? ? ? ? C7 87 ? ? 00 00 FF FF FF FF "
        "48 8D 05 ? ? ? ? 48 89 87 ? ? 00 00";
    // Optional render evidence, client fp 39184024.134351092353489756.
    // Exact recipes from research/render-pattern-verification.json; no fallbacks.
    // Separate client entries preserve the proven econ composite callers.
    // 2026-10-08 build: same prologue recompile as WeaponUpdateSkin (kept in
    // sync; verified unique offline at client.dll .text+0x12ed5a0).
    inline constexpr const char* RenderWeaponUpdateSkin = "4C 8B DC 45 88 43 18 88 54 24 10 53 41 57 48 83 EC 48";
    inline constexpr const char* RenderWeaponUpdateCompositeMaterial = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 44 0F B6 F2 48 8B F9 E8 ? ? ? ?";
    // 2026-10-08 build: old prologue mutated (0 hits). Re-anchored on the
    // call-then-store shape at client.dll .text+0xc8e970 (verified unique).
    inline constexpr const char* GloveEconChangedCallback = "40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 8B CB C6 83 6D 17 00 00 01";
    inline constexpr const char* RenderGloveCreatePaintKit = "48 89 5C 24 10 56 48 83 EC 20 48 8B 01 FF 50 18 48 8B 1D ? ? ? ? 8B F0 48 85 DB 75 60 B9 10 00 00 00";
    inline constexpr const char* AnimatableDrawArray = "48 8B C4 48 89 50 10 48 89 48 08 53 56 41 57 48 81 EC C0 00 00 00 49 63 F1 49 8B D8 4C 8B FA 83 FE 01";
    // Colour draw-list boundary and batch flush; verified in the installed scenesystem.
    inline constexpr const char* ChamsRenderLayer = "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 F8 48 81 EC 08 01 00 00";
    inline constexpr const char* ChamsFlushBatch = "4C 8B DC 53 48 81 EC D0 00 00 00 83 79 30 01 48 8B D9 0F 8C ? ? ? ? 48 8B 49 20 48 8D 15 ? ? ? ? 49 89 6B 10";
    inline constexpr const char* AnimatableGeneratePrimitives = "48 8B C4 48 89 58 20 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 D8 FE FF FF";
    inline constexpr const char* SceneGeneratePrimitivesBatch = "4C 89 4C 24 20 4C 89 44 24 18 55 48 8D AC 24 F0 FB FF FF 48 81 EC 10 05 00 00 48 8B 05 ? ? ? ?";
    inline constexpr const char* SceneGeneratePrimitivesBase = "48 8B C4 48 89 58 08 48 89 50 10 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 90 01 00 00 44 0F 29 40 98";
    inline constexpr const char* MaterialSystemCreateFromKV3 = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 81 EC 10 01 00 00 48 8B 05 ? ? ? ? 48 8B F2";
    // Current tier0 KV3 initialiser, unique and exercised with all eight materials.
    inline constexpr const char* SetTypeKV3 = "40 53 48 83 EC 30 80 FA 06 0F B6 C2 41 B9 16 00 00 00 48 8B D9 44 0F 45 C8";

    // Optional world rendering, verified against the installed 01/10 scenesystem.
    inline constexpr const char* WorldDrawArray="48 83 EC 48 41 83 F9 01 7C ? B8 00 20 00 00 66 41 85 40 62";
    inline constexpr const char* WorldAggregate="48 8B C4 48 89 50 ? 48 89 48 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70";
    inline constexpr const char* WorldColorBuffer="4C 8B 35 ? ? ? ? C1 E0 05 48 63 D0 49 03 56 18 49 3B 56 08 76 17";
    inline constexpr const char* WorldLight="48 89 54 24 ? 55 57 41 56 48 83 EC";
    inline constexpr const char* WorldSky="45 85 C9 0F 8E ? ? ? ? 4C 8B DC 55";
    inline constexpr const char* WorldTonemap="40 53 48 81 EC ? ? ? ? F2 0F 10 51";
    // Native game-particle calls verified in the installed client.dll.
    inline constexpr const char* WeatherFindDefinition="48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 81 EC 40 01 00 00 48 8D 05 ? ? ? ? 48 C7 44 24 28 0B 04 00 00";
    inline constexpr const char* KillParticleManager="48 8B 0D ? ? ? ? 41 B8 1C 00 00 00 F3 0F 11 74 24 20 48 C7 44 24 40 00 00 80 3F";
    inline constexpr const char* KillParticleCreate="4C 8B DC 53 48 81 EC 90 00 00 00 F2 0F 10 05 ? ? ? ? 48 8B DA 48 8B 84 24 C0 00 00 00";
    inline constexpr const char* KillParticleControl="48 83 EC 58 F3 41 0F 10 51 04 F3 41 0F 10 09 F3 41 0F 10 59 08 4C 8D 4C 24 30";
    inline constexpr const char* KillParticleDestroy="83 FA FF 0F 84 ? ? ? ? 41 54 41 56 41 57 48 83 EC 40 48 89 5C 24 60 45 0F B6 E1 33 DB 48 89 74 24 38";
}
