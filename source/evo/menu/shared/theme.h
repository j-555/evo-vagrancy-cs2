#pragma once
#include <imgui.h>
#include <string>
#include <vector>

// the original preset schema and ImGui palette remain the skin architecture.
// legacy geometry keys are retained for lossless import/export, but the new
// presentation always uses square corners and a 14 px font.
struct ThemePreset
{
    float alpha = 1, aWin = 1, aChild = 1, aFrame = 1, aTitle = 1, aPopup = 1, aMenu = 1;
    float rWin = 0, rChild = 0, rFrame = 0, rPopup = 0, rScroll = 0, rGrab = 0, rTab = 0;
    ImVec2 framePadding = ImVec2(5, 3);
    ImVec4 colors[ImGuiCol_COUNT]{};
    float fontScale = 1;
    bool label_centered = true, checkbox_filled = true, name_tab_notched = true;
    bool accent_tick = true, scanlines = false;
    int tab_underline_px = 1;
    ImVec4 activeText{}, errorColor{}, imageTint{};
    float gradient_lift = 0.04f;
    // unknown extension keys survive an import/export round trip.
    std::vector<std::string> extensionLines;
    void FromCurrentStyle();
    void ApplyToImGui() const;
};
ThemePreset MakeDefaultPreset();
const ThemePreset& ActiveTheme();
bool SavePresetToFile(const ThemePreset&, const std::string&);
bool LoadPresetFromFile(ThemePreset&, const std::string&);
void ListPresetFiles(std::vector<std::string>&);
bool ApplyThemePresetByName(const std::string&);
void SaveLastUsedName(const std::string&);
bool LoadLastUsedName(std::string&);
// read only the visual keys from shared config; never load feature configuration.
void RefreshSharedTheme(bool force = false);
void SetThemeAccent(const float* rgba);

// persist only a preview of the visual state; feature config is never written here.
void PublishThemePreview();
