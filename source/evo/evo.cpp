#include "evo.h"

#include "features/model_preview/model_preview.h"
#include "features/skinchanger/item_schema.h"
#include "features/viewmodel_render/viewmodel_render.h"
#include "features/visuals/player_names.h"
#include "features/visuals/chams.h"
#include "features/visuals/world_visuals.h"
#include "menu/skinchanger/images/skin_images.h"
#include "utils/memory/signatures/signatures.h"
#include "utils/crypto/strcrypt.h"
#include "utils/log/log.h"
#include "utils/memory/vtable/vtable.h"
#include "utils/schema/schema.h"
#include "version/version.h"

#include <cstdio>
#include <string>

namespace
{
    bool IsUiOnlyDiagnosticRequested()
    {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, path);
        if (!length || length >= MAX_PATH ||
            wcscat_s(path, MAX_PATH, L"evo_ui_only_diagnostic.flag") != 0)
            return false;

        const DWORD attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            return false;

        // consume the marker so the next launch returns to normal mode.
        DeleteFileW(path);
        return true;
    }

    void AppendInitLog(const char* line)
    {
        EvoLog::FileStamp(CRYPT("evo_init.log"), "%s", line ? line : "");
    }

} // namespace

void LogInitLine(const char* line)
{
    AppendInitLog(line);
}

namespace
{

    bool TryInitializeBindings(Evo* instance)
    {
        AppendInitLog("--- evo init start ---");
        __try
        {
            const bool schemaReady = instance->schema.init("client.dll", 0);
            std::printf("[ evo ] schema initialization: %s\n", schemaReady ? "OK" : "FAILED");
            std::fflush(stdout);
            AppendInitLog(schemaReady ? "schema: OK" : "schema: FAILED");

            if (!schemaReady)
            {
                EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: schema");
                return false;
            }

            // central sig resolver: resolves every patterns.h entry once,
            // requires exactly 1 hit inside .text + executable. Core failure
            // aborts init; optional failures only grey out their feature
            // (see Sigs::IsFeatureAlive("gloves"/"weapons"/...)).
            const bool sigsReady = Sigs::ResolveAll();
            std::printf("[ evo ] signature initialization: %s\n", sigsReady ? "OK (core)" : "FAILED (core)");
            std::fflush(stdout);
            AppendInitLog(sigsReady ? "sigs core: OK" : "sigs core: FAILED");

            if (!sigsReady)
            {
                EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: signatures");
                return false;
            }

            VTable::LogSlotHealth();
            AppendInitLog("vtable health logged");

            // validator is diagnostics-only for now: schema.init already
            // proved the type scope works. A missing optional field must
            // never abort init by itself.
            const bool schemaFieldsOk = SchemaValidator::ValidateCritical();
            AppendInitLog(schemaFieldsOk ? "schema fields: OK" : "schema fields: WARN (continuing)");
            std::printf("[ evo ] schema fields: %s\n", schemaFieldsOk ? "OK" : "WARN (continuing anyway)");
            std::fflush(stdout);

            const bool interfacesReady = instance->interfaces.init();
            std::printf("[ evo ] interface initialization: %s\n", interfacesReady ? "OK" : "FAILED");
            std::fflush(stdout);
            AppendInitLog(interfacesReady ? "interfaces: OK" : "interfaces: FAILED");
            if (!interfacesReady)
            {
                EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: interfaces");
                return false;
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            OutputDebugStringA("Evo: game binding initialization raised an access violation.\n");
            AppendInitLog("bindings: ACCESS VIOLATION");
            EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: access violation");
            return false;
        }
    }

    bool TryInitializeItemSchema()
    {
        __try
        {
            return Skins::g_ItemSchema.Initialize();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            OutputDebugStringA("Evo: item schema initialization raised an access violation.\n");
            return false;
        }
    }

    // in-game console greeting: clear the dev console, then leave a few
    // status lines. Lines go through tier0 Msg (direct print, no vtable slot
    // involved). The "clear" is a blank scroll: slot 51 (ExecuteClientCmd)
    // proved dead on the 28/09 build (neither clear nor echo executed), so no
    // engine command path is used until that slot is re-reversed.
    // POD-only locals for the SEH block (C2712).
    void PrintConsoleGreeting()
    {
        __try
        {
            if (!I::Tier0Msg)
                return;
            I::Tier0Msg("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n");
            I::Tier0Msg("[evo] %s hooked - press delete for menu\n", EVO_VERSION_STRING);
            I::Tier0Msg("[evo] weapons=%s gloves=%s keychain=%s preview=%s\n",
                Sigs::IsFeatureAlive("weapons") ? "on" : "off",
                Sigs::IsFeatureAlive("gloves") ? "on" : "off",
                Sigs::IsFeatureAlive("keychain") ? "on" : "off",
                Sigs::IsFeatureAlive("preview") ? "on" : "off");
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void LogOptionalFeaturesOff(bool previewReady, bool playerNamesReady, bool chamsReady,
        bool worldReady, bool skinImagesReady)
    {
        std::string optionalOff;
        const auto appendOff = [&optionalOff](const char* name, bool ready)
        {
            if (ready)
                return;
            if (!optionalOff.empty())
                optionalOff += ", ";
            optionalOff += name;
        };
        appendOff("weapons", Sigs::IsFeatureAlive("weapons"));
        appendOff("gloves", Sigs::IsFeatureAlive("gloves"));
        appendOff("keychain", Sigs::IsFeatureAlive("keychain"));
        appendOff("preview", previewReady);
        appendOff("panorama image", Sigs::IsFeatureAlive("panorama_image"));
        appendOff("player names", playerNamesReady);
        appendOff("chams", chamsReady);
        appendOff("world visuals", worldReady);
        appendOff("skin images", skinImagesReady);
        if (!optionalOff.empty())
            EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "optional off: %s", optionalOff.c_str());
    }
}

bool Evo::init(HWND& window, ID3D11Device* pDevice, ID3D11DeviceContext* pContext, ID3D11RenderTargetView* mainRenderTargetView)
{
    EvoLog::Truncate(CRYPT("evo_status.log"));

    if (!pDevice || !pContext)
    {
        EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: graphics device unavailable");
        return false;
    }

    if (!TryInitializeBindings(this))
        return false;

    const bool itemSchemaReady = TryInitializeItemSchema();
    std::printf("[ evo ] item schema initialization: %s\n", itemSchemaReady ? "OK" : "FAILED");
    std::fflush(stdout);
    AppendInitLog(itemSchemaReady ? "item schema: OK" : "item schema: FAILED");

    if (!itemSchemaReady)
    {
        EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: item schema");
        return false;
    }

    if (!renderer.menu.init(window, pDevice, pContext, mainRenderTargetView))
    {
        EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: menu renderer");
        return false;
    }

    // diagnostic isolation: keep cosmetic browsing and the D3D preview alive,
    // while skipping game-facing render/gameplay hooks. Install only the mouse
    // hooks so the menu can release CS2's captured cursor during the test.
    if (IsUiOnlyDiagnosticRequested())
    {
        const bool skinImagesReady = SkinImages::Initialize(pDevice);
        const bool mouseHooksReady = hooks.initMouseOnly();
        std::printf("[ evo ] diagnostic images: %s; game hooks skipped\n",
            skinImagesReady ? "OK" : "unavailable");
        AppendInitLog("diagnostic: item images enabled; render/gameplay feature hooks skipped");
        AppendInitLog(mouseHooksReady ? "diagnostic: mouse hooks OK" : "diagnostic: relative mouse hook unavailable");
        AppendInitLog("evo init: SUCCESS (item-image diagnostic)");
        EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init ok");
        return true;
    }

    // panorama preview restored behind the safety gates added since (no
    // auto-open, no startup prewarm, close-parked drive, no panel-deletion
    // scripts). Hooks install for observation; builds run only on explicit
    // user selection while the menu is open.
    const bool previewReady = ModelPreview::Initialize(pDevice, pContext);
    const bool playerNamesReady = PlayerNames::Initialize();
    const bool chamsReady = Chams::Initialize(pDevice);
    const bool worldReady = WorldVisuals::Initialize();
    AppendInitLog(worldReady ? "world visuals: OK" : "world visuals: partially unavailable");
    AppendInitLog(chamsReady ? "chams: OK" : "chams: unavailable");
    AppendInitLog(playerNamesReady ? "player names: OK" : "player names: unavailable");
    const bool skinImagesReady = SkinImages::Initialize(pDevice);
    // observe-only render probe. Arms itself solely via the
    // %TEMP%\evo_viewmodel_probe sentinel; a missing/unhealthy resolve is a
    // silent no-op and never fails init.
    __try
    {
        if (!chamsReady)
            ViewmodelRender::Initialize();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    char optionalLine[128]{};
    snprintf(optionalLine, sizeof(optionalLine), "optional: preview=%s images=%s",
        previewReady ? "OK" : "disabled", skinImagesReady ? "OK" : "FAIL");
    AppendInitLog(optionalLine);

    LogOptionalFeaturesOff(previewReady, playerNamesReady, chamsReady,
        worldReady, skinImagesReady);

    if (!hooks.init())
    {
        AppendInitLog("hooks: FAILED");
        PlayerNames::Shutdown();
        Chams::Shutdown();
        ViewmodelRender::Shutdown();
        ModelPreview::Shutdown();
        SkinImages::Shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init failed: hooks");
        return false;
    }

    AppendInitLog("evo init: SUCCESS");
    EvoLog::Tagged(CRYPT("evo_status.log"), "evo", "init ok");
    PrintConsoleGreeting();
    return true;
}

