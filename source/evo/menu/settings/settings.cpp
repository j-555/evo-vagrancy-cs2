#include "settings.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <Windows.h>
#include <shellapi.h>

#include "../../config/config.h"
#include "../../config/configmanager.h"
#include "../../features/skinchanger/skinchanger.h"
#include "../../features/skinchanger/glove_changer.h"

namespace
{
    using internal_config::ConfigManager;

    bool RenderAccentPicker() {
        auto color=ActiveTheme().colors[ImGuiCol_CheckMark];
        if(!MenuUI::ColorRow("accent","menu accent",color)) return false;
        Config::ui.accentColor={color.x,color.y,color.z,color.w}; SetThemeAccent(Config::ui.accentColor.data());
        PublishThemePreview(); return true;
    }

    std::filesystem::path LastUsedConfigPath()
    {
        return ConfigManager::GetConfigDirectory() / "last_used_config.txt";
    }

    void SaveLastUsedConfigName(const std::string& name)
    {
        std::ofstream out(LastUsedConfigPath(), std::ios::trunc);
        if (out)
            out << name;
    }

    bool LoadLastUsedConfigName(std::string& name)
    {
        std::ifstream in(LastUsedConfigPath());
        if (!in)
            return false;
        std::getline(in, name);
        return !name.empty();
    }

    void RefreshConfigList(std::vector<std::string>& configs)
    {
        configs = ConfigManager::ListConfigs();
        std::sort(configs.begin(), configs.end());
    }

    void OpenConfigFolder()
    {
        const std::filesystem::path folder = ConfigManager::GetConfigDirectory();
        ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void RefreshCosmetics()
    {
        SkinChanger::ForceUpdate();
        SkinChanger::ForceAgentUpdate();
        GloveChanger::ForceUpdate();
    }

    void ResetConfigToDefaults()
    {
        Config::skin_changer = Config::skin_changer_t{};
        Config::ui = Config::ui_t{};
        ApplyThemePresetByName("__DEFAULT__");
        RefreshCosmetics();
    }
}

void RenderSettingsEditor()
{
    static bool initialized = false;
    static char configName[128] = "Default";
    static int selected = -1;
    static std::vector<std::string> configs;
    static std::string activeConfig;

    if (!initialized)
    {
        RefreshConfigList(configs);

        std::string last;
        if (LoadLastUsedConfigName(last))
        {
            if (last == "__DEFAULT__")
            {
                selected = -2;
                activeConfig = "Default";
            }
            else
            {
                const auto it = std::find(configs.begin(), configs.end(), last);
                if (it != configs.end())
                {
                    selected = static_cast<int>(std::distance(configs.begin(), it));
                    activeConfig = last;
                }
            }
        }

        initialized = true;
    }

    MenuUI::BeginCompactContent();
    MenuUI::BeginTwoColumnGrid("##SettingsConfigGrid");

    if (MenuUI::BeginSizedCard("##SaveConfigCard", "Save Config",ImVec2(0,64)))
    {
        {
            ImGui::SetCursorPosY(ImGui::GetCursorPosY()+6);
            // keep this compact row independent of imported preset padding/table baselines.
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(5,4));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
            ImGui::SetNextItemWidth(std::max(1.0f,ImGui::GetContentRegionAvail().x-46));
            VUI::InputTextWithHint("##config_name", "Config name", configName, IM_ARRAYSIZE(configName));
            // filled 1px strips survive the menu's pixel snapping on all four edges.
            VUI::Rect(ImGui::GetWindowDrawList(),ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),
                ImGui::GetColorU32(ImGuiCol_Border));
            ImGui::PopStyleVar(2); ImGui::SameLine(0,6);

            if (VUI::Button("save##save_config",ImVec2(40,22)) && configName[0] != '\0' && ConfigManager::Save(configName))
            {
                activeConfig = configName;
                SaveLastUsedConfigName(activeConfig);
                RefreshConfigList(configs);
                const auto it = std::find(configs.begin(), configs.end(), activeConfig);
                selected = it != configs.end() ? static_cast<int>(std::distance(configs.begin(), it)) : -1;
            }

            if (ImGui::IsItemHovered())
                VUI::SetTooltip("Save config");

        }
    }
    MenuUI::EndSizedCard();
    MenuUI::NextGridColumn();
    if (MenuUI::BeginSizedCard("##CurrentConfigCard", "Current",ImVec2(0,64))) {
        RenderAccentPicker();
        VUI::TextDisabled("%s",activeConfig.empty()?"no config loaded":activeConfig.c_str());
    }
    MenuUI::EndSizedCard();
    MenuUI::EndTwoColumnGrid();
    ImGui::Dummy(ImVec2(0,3));

    if (MenuUI::BeginSizedCard("##ManageConfigsCard", "Manage Configs",ImVec2(0,84)))
    {
        const char* current = selected == -2 ? "Default (Built-in)" : selected >= 0 && selected < static_cast<int>(configs.size()) ? configs[selected].c_str() : "Select config";
        ImGui::SetNextItemWidth(-FLT_MIN);

        if (VUI::BeginCombo("##config_combo", current))
        {
            if (VUI::Selectable("Default (Built-in)", selected == -2))
                selected = -2;

            if (!configs.empty())
                ImGui::Separator();

            for (int i = 0; i < static_cast<int>(configs.size()); ++i)
            {
                if (VUI::Selectable(configs[i].c_str(), selected == i))
                    selected = i;
            }
            VUI::EndCombo();
        }

        const float iconSize = 48.0f;
        if (IconButton("refresh_configs", ICON_RELOAD_SPINNER, ImVec2(iconSize, iconSize)))
            RefreshConfigList(configs);

        if (ImGui::IsItemHovered())
            VUI::SetTooltip("Refresh config list");

        ImGui::SameLine();

        if (IconButton("load_config", ICON_LOAD, ImVec2(iconSize, iconSize)))
        {
            if (selected == -2)
            {
                ResetConfigToDefaults();
                activeConfig = "Default";
                SaveLastUsedConfigName("__DEFAULT__");
            }
            else if (selected >= 0 && selected < static_cast<int>(configs.size()) && ConfigManager::Load(configs[selected]))
            {
                activeConfig = configs[selected];
                SaveLastUsedConfigName(activeConfig);
                if (!ApplyThemePresetByName(Config::ui.themePreset))
                    ApplyThemePresetByName("__DEFAULT__");
                SetThemeAccent(Config::ui.accentColor.data()); PublishThemePreview();
                RefreshCosmetics();
            }
        }

        if (ImGui::IsItemHovered())
            VUI::SetTooltip("Load config");

        ImGui::SameLine();

        if (IconButton("delete_config", ICON_CANCEL_CROSS, ImVec2(iconSize, iconSize)) && selected >= 0 && selected < static_cast<int>(configs.size()))
        {
            const std::string name = configs[selected];
            if (ConfigManager::Delete(name))
            {
                if (activeConfig == name)
                    activeConfig.clear();
                RefreshConfigList(configs);
                selected = -1;
            }
        }
        ImGui::SameLine();

        if (ImGui::IsItemHovered())
            VUI::SetTooltip("Delete config");

        if (IconButton("open_config_folder", ICON_FOLDER_OPEN, ImVec2(iconSize, iconSize)))
            OpenConfigFolder();

        if (ImGui::IsItemHovered())
            VUI::SetTooltip("Open config folder");
    }

    MenuUI::EndSizedCard();

    MenuUI::EndCompactContent();
}
