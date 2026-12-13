#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "config.h"
#include "visuals_config.h"
#include "aimbot_config.h"
#include "movement_config.h"
#include "profile_root.h"
#include "../../../external/json/json.hpp"

namespace internal_config
{
    class ConfigManager
    {
    public:
        using json = nlohmann::json;

        static std::filesystem::path GetConfigDirectory()
        {
            std::filesystem::path folder = ProfileRoot() / "configs";

            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            return folder;
        }

        static bool Save(const std::string& configName)
        {
            if (configName.empty())
                return false;

            json root;
            root["skins"] = Serialize(Config::skin_changer);
            root["visuals"] = Config::VisualsJson::Save(Config::visuals);
            root["aimbot"] = Config::AimbotJson::Save(Config::aimbot);
            root["movement"] = Config::MovementJson::Save(Config::movement);
            root["ui"] = json{
                { "theme", Config::ui.themePreset },
                { "accent", Config::ui.accentColor },
                { "darken_background", Config::ui.darkenBackground },
                { "background_darkness", Config::ui.backgroundDarkness }
            };

            std::ofstream file(GetConfigPath(configName));
            if (!file)
                return false;

            file << root.dump(4);
            return true;
        }

        static bool Load(const std::string& configName)
        {
            std::ifstream file(GetConfigPath(configName));
            if (!file)
                return false;

            json root;

            try
            {
                file >> root;
            }
            catch (...)
            {
                return false;
            }

            if (const auto skins = root.find("skins"); skins != root.end())
            {
                if (skins->is_object() && skins->contains("config"))
                    Deserialize((*skins)["config"], Config::skin_changer);
                else
                    Deserialize(*skins, Config::skin_changer);
            }
            else if (const auto legacy = root.find("skins.config"); legacy != root.end())
            {
                Deserialize(*legacy, Config::skin_changer);
            }

            Config::visuals = Config::visuals_t{};
            Config::aimbot = Config::aimbot_t{};
            Config::movement = Config::movement_t{};
            if (const auto movement = root.find("movement"); movement != root.end())
                Config::MovementJson::Load(*movement, Config::movement);
            if (const auto aim = root.find("aimbot"); aim != root.end())
                Config::AimbotJson::Load(*aim, Config::aimbot);
            if (const auto visuals = root.find("visuals"); visuals != root.end() && visuals->is_object())
            {
                Config::VisualsJson::Load(*visuals, Config::visuals);
            }

            Config::ui.darkenBackground = false;
            Config::ui.backgroundDarkness = 0.45f;
            if (const auto ui = root.find("ui"); ui != root.end() && ui->is_object())
            {
                Config::VisualsJson::Boolean(*ui,"darken_background",Config::ui.darkenBackground);
                Config::VisualsJson::Number(*ui,"background_darkness",Config::ui.backgroundDarkness,0.0f,0.85f);
                Config::ui.themePreset = ui->value("theme", Config::ui.themePreset);
                if (const auto accent = ui->find("accent"); accent != ui->end() && accent->is_array() && (accent->size() == 3 || accent->size() == 4))
                {
                    Config::ui.accentColor[3] = 1.0f; // legacy RGB configs were fully opaque.
                    for (std::size_t i = 0; i < accent->size(); ++i)
                        if ((*accent)[i].is_number())
                            Config::ui.accentColor[i] = std::clamp((*accent)[i].get<float>(), 0.0f, 1.0f);
                }
            }
            else if (const auto legacyTheme = root.find("ui.theme"); legacyTheme != root.end() && legacyTheme->is_string())
                Config::ui.themePreset = legacyTheme->get<std::string>();

            return true;
        }

        static bool Delete(const std::string& configName)
        {
            std::error_code ec;
            return std::filesystem::remove(GetConfigPath(configName), ec) && !ec;
        }

        static std::vector<std::string> ListConfigs()
        {
            std::vector<std::string> result;
            const auto folder = GetConfigDirectory();

            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
            {
                if (ec)
                    break;

                if (!entry.is_regular_file())
                    continue;

                const auto path = entry.path();
                if (path.extension() == ".json")
                    result.emplace_back(path.stem().string());
            }

            std::sort(result.begin(), result.end());
            return result;
        }

    private:
        static std::filesystem::path GetConfigPath(const std::string& name)
        {
            return GetConfigDirectory() / (name + ".json");
        }

        static json Serialize(const Config::skin_sticker_t& value)
        {
            return json{
                { "enabled", value.enabled },
                { "kit", value.kit },
                { "wear", value.wear },
                { "scale", value.scale },
                { "rotation", value.rotation },
                { "offset_x", value.offsetX },
                { "offset_y", value.offsetY }
            };
        }

        static void Deserialize(const json& value, Config::skin_sticker_t& target)
        {
            if (!value.is_object())
                return;

            target.enabled = value.value("enabled", target.enabled);
            target.kit = value.value("kit", target.kit);
            target.wear = value.value("wear", target.wear);
            target.scale = value.value("scale", target.scale);
            target.rotation = value.value("rotation", target.rotation);
            target.offsetX = std::clamp(value.value("offset_x", target.offsetX), -0.5f, 0.5f);
            target.offsetY = std::clamp(value.value("offset_y", target.offsetY), -0.5f, 0.5f);
        }

        static json Serialize(const Config::skin_keychain_t& value)
        {
            return json{
                { "enabled", value.enabled },
                { "id", value.id },
                { "seed", value.seed },
                { "offset_x", value.offsetX },
                { "offset_y", value.offsetY },
                { "offset_z", value.offsetZ }
            };
        }

        static void Deserialize(const json& value, Config::skin_keychain_t& target)
        {
            if (!value.is_object())
                return;

            target.enabled = value.value("enabled", target.enabled);
            target.id = value.value("id", target.id);
            target.seed = value.value("seed", target.seed);
            target.offsetX = value.value("offset_x", target.offsetX);
            target.offsetY = value.value("offset_y", target.offsetY);
            target.offsetZ = value.value("offset_z", target.offsetZ);
        }

        static json Serialize(const Config::item_skin_t& value)
        {
            json stickers = json::array();
            for (const auto& sticker : value.stickers)
                stickers.push_back(Serialize(sticker));

            return json{
                { "enabled", value.enabled },
                { "paint_kit", value.paintKit },
                { "seed", value.seed },
                { "wear", value.wear },
                { "stattrak_enabled", value.statTrakEnabled },
                { "stattrak_kills", value.statTrakKills },
                { "custom_name", value.customName },
                { "stickers", stickers },
                { "keychain", Serialize(value.keychain) }
            };
        }

        static void Deserialize(const json& value, Config::item_skin_t& target)
        {
            if (!value.is_object())
                return;

            target.enabled = value.value("enabled", target.enabled);
            target.paintKit = value.value("paint_kit", target.paintKit);
            target.seed = value.value("seed", target.seed);
            target.wear = value.value("wear", target.wear);
            target.statTrakEnabled = value.value("stattrak_enabled", target.statTrakEnabled);
            target.statTrakKills = value.value("stattrak_kills", target.statTrakKills);
            target.customName = value.value("custom_name", target.customName);

            if (const auto stickers = value.find("stickers"); stickers != value.end() && stickers->is_array())
            {
                const std::size_t count = (std::min)(stickers->size(), target.stickers.size());
                for (std::size_t i = 0; i < count; ++i)
                    Deserialize((*stickers)[i], target.stickers[i]);
            }

            if (const auto keychain = value.find("keychain"); keychain != value.end())
                Deserialize(*keychain, target.keychain);
        }

        static json Serialize(const Config::skin_changer_t& value)
        {
            json weapons = json::array();
            for (const auto& [definitionIndex, skin] : value.weapons)
                weapons.push_back({ { "definition_index", definitionIndex }, { "skin", Serialize(skin) } });

            json knives = json::array();
            for (const auto& [definitionIndex, skin] : value.knives)
                knives.push_back({ { "definition_index", definitionIndex }, { "skin", Serialize(skin) } });

            json gloves = json::array();
            for (const auto& [definitionIndex, skin] : value.gloves)
                gloves.push_back({ { "definition_index", definitionIndex }, { "skin", Serialize(skin) } });

            return json{
                { "enabled", value.enabled },
                { "weapons", weapons },
                { "knife_definition", value.knifeDefinition },
                { "knives", knives },
                { "glove_definition", value.gloveDefinition },
                { "gloves", gloves },
                { "agent_definition", value.agentDefinition }
            };
        }

        static void Deserialize(const json& value, Config::skin_changer_t& target)
        {
            if (!value.is_object())
                return;

            target.enabled = value.value("enabled", target.enabled);
            target.knifeDefinition = value.value("knife_definition", target.knifeDefinition);
            target.gloveDefinition = value.value("glove_definition", target.gloveDefinition);
            target.agentDefinition = value.value("agent_definition", target.agentDefinition);

            if (target.agentDefinition == 0)
            {
                const std::uint16_t legacyT = value.value("terrorist_agent_definition", static_cast<std::uint16_t>(0));
                const std::uint16_t legacyCt = value.value("counter_terrorist_agent_definition", static_cast<std::uint16_t>(0));
                target.agentDefinition = legacyT != 0 ? legacyT : legacyCt;
            }

            LoadSkinMap(value, "weapons", target.weapons, false);
            LoadSkinMap(value, "knives", target.knives, true);
            LoadSkinMap(value, "gloves", target.gloves, false);
        }

        static void LoadSkinMap(const json& root, const char* key, std::unordered_map<std::uint16_t, Config::item_skin_t>& output, bool knivesOnly)
        {
            output.clear();
            const auto list = root.find(key);
            if (list == root.end() || !list->is_array())
                return;

            for (const auto& entry : *list)
            {
                if (!entry.is_object())
                    continue;

                const std::uint16_t definitionIndex = entry.value("definition_index", static_cast<std::uint16_t>(0));
                if (definitionIndex == 0 || (knivesOnly && definitionIndex < 500))
                    continue;

                const auto skin = entry.find("skin");
                if (skin == entry.end())
                    continue;

                Config::item_skin_t parsed;
                Deserialize(*skin, parsed);
                output[definitionIndex] = std::move(parsed);
            }
        }
    };
}
