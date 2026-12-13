#include "LoadFonts.h"
#include <Windows.h>
#include <filesystem>
#include <cstdio>
#include <stdexcept>
ImFont* g_FontRegular = nullptr;
ImFont* g_FontBold = nullptr;
ImFont* g_FontContentRegular = nullptr;
ImFont* g_FontContentBold = nullptr;
ImFont* g_FontName = nullptr;
ImFont* g_FontIcons = nullptr;
bool LoadFonts(bool, float, float, float, float)
{
    // resolve alongside either module, independent of the host application's cwd.
    HMODULE module{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&LoadFonts), &module);
    wchar_t filename[32768]{};
    GetModuleFileNameW(module, filename, 32768);
    auto path = std::filesystem::path(filename).parent_path() / "fonts" / "TerminusTTF-4.49.3.ttf";
    if (!std::filesystem::exists(path)) {
        const std::string error = "vagrancy: required font missing: " + path.string();
        OutputDebugStringA(error.c_str()); std::fprintf(stderr, "%s\n", error.c_str());
        MessageBoxA(nullptr, error.c_str(), "vagrancy font error", MB_OK | MB_ICONERROR);
        return false;
    }
    ImGuiIO& io = ImGui::GetIO(); io.Fonts->Clear();
    ImFontConfig config{};
    config.OversampleH = config.OversampleV = 1; config.PixelSnapH = true;
    g_FontRegular = io.Fonts->AddFontFromFileTTF(path.string().c_str(), 14.0f, &config);
    if (!g_FontRegular) {
        MessageBoxA(nullptr, "vagrancy: failed to load TerminusTTF-4.49.3.ttf", "vagrancy font error", MB_OK | MB_ICONERROR);
        return false;
    }
    // ESP and menu share the exact same Terminus face.
    g_FontName = g_FontRegular;
    g_FontBold = g_FontContentRegular = g_FontContentBold = g_FontRegular;
    g_FontIcons = nullptr; io.FontDefault = g_FontRegular; io.FontGlobalScale = 1.0f;
    return true;
}
