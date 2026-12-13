#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace Config
{
    struct ui_t
    {
        std::string themePreset = "__DEFAULT__";
        std::array<float, 4> accentColor{ 193.0f / 255.0f, 154.0f / 255.0f, 164.0f / 255.0f, 1.0f };
        bool darkenBackground = false;
        float backgroundDarkness = 0.45f;
    };

    inline ui_t ui{};

    // slot 7 is retired; keep the remaining saved material IDs stable.
    inline constexpr const char* chamsMaterialNames[]{"original","textured","glow","ghost","flat","chrome","hologram",nullptr,"pearlescent"};
    inline constexpr int chamsMaterialCount=int(sizeof(chamsMaterialNames)/sizeof(chamsMaterialNames[0]));
    inline constexpr bool ValidChamsMaterial(int value) {return value>=0 && value<chamsMaterialCount && chamsMaterialNames[value];}
    struct chams_t
    {
        bool enabled = false;
        int visibleMaterial = 1; // stable IDs follow chamsMaterialNames.
        int occludedMaterial = 1;
        bool occluded = false;
        bool visibleGlow = false, occludedGlow = false;
        std::array<float, 4> visibleColor{0.0f, 1.0f, 0.0f, 1.0f};
        std::array<float, 4> occludedColor{1.0f, 0.0f, 0.0f, 1.0f};
        std::array<float, 4> visibleGlowColor{0.0f, 1.0f, 0.0f, 1.0f};
        std::array<float, 4> occludedGlowColor{1.0f, 0.0f, 0.0f, 1.0f};
    };

    struct world_t
    {
        bool enabled=false, lighting=false, sky=false, exposure=false;
        std::array<float,4> worldColor{1,1,1,1}, lightColor{1,1,1,1};
        std::array<float,4> skyColor{1,1,1,1}, sunColor{1,1,1,1}, cloudColor{1,1,1,1};
        float brightness=1.0f;
    };

    struct kill_effect_t
    {
        bool enabled=false;
        bool customColour=false;
        int type=0; // native energy burst / spark shower.
        std::array<float,4> color{0.65f,0.8f,1.0f,1.0f};
        float duration=1.4f, size=1.0f;
    };

    struct weather_t
    {
        bool floatingParticles=false, stars=false;
        float floatingDensity=4.0f;
        std::array<float,4> floatingColor{1,1,1,1}, starsColor{1,1,1,1};
    };
    struct postprocess_t
    {
        bool chromaticAberration=false, motionBlur=false;
        float chromaticPixels=1.5f, blurStrength=0.5f;
    };

    struct visuals_t
    {
        bool box = false;
        std::array<float, 4> boxColor{1,1,1,1};
        bool name = false;
        std::array<float, 4> nameColor{1,1,1,220.0f/255.0f};
        bool health = false;
        bool enemiesOnly = true;
        bool healthGradient = false;
        std::array<float, 4> healthColor{54.0f/255.0f, 153.0f/255.0f, 34.0f/255.0f, 1.0f};
        std::array<float, 4> healthGradientColor{1, 1, 1, 1};
        // enemy, local player, first-person arms, first-person weapon.
        std::array<chams_t, 4> chams{};
        world_t world{};
        kill_effect_t killEffect{};
        weather_t weather{};
        postprocess_t postprocess{};
    };

    inline visuals_t visuals{};

    struct aim_mode_t
    {
        bool enabled=false, backtrack=false;
        int key=5, activationMode=1; // windows virtual key; always / hold / toggle.
        float fov=5.0f, smoothing=4.0f;
        unsigned hitboxes=1; // head, neck, chest, stomach, arms, legs
        bool aimPoints=false;
    };
    struct history_chams_t
    {
        bool enabled=false, occluded=false;
        int material=3;
        std::array<float,4> color{0.65f,0.8f,1.0f,0.45f};
    };
    struct aimbot_t
    {
        aim_mode_t legit{};
        history_chams_t history{};
        bool debug=false;
    };
    inline aimbot_t aimbot{};

    struct movement_t {
        bool autoBhop=false,autoStrafe=false;
        int strafeMode=0; // WASD / view direction. Both require movement input.
    };
    inline movement_t movement{};

    struct skin_sticker_t
    {
        bool enabled = false;
        int kit = 0;
        float wear = 0.0f;
        float scale = 1.0f;
        float rotation = 0.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
    };

    struct skin_keychain_t
    {
        bool enabled = false;
        int id = 0;
        int seed = 0;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float offsetZ = 0.0f;
    };

    struct item_skin_t
    {
        bool enabled = false;
        int paintKit = 0;
        int seed = 0;
        float wear = 0.0001f;
        bool statTrakEnabled = false;
        int statTrakKills = 0;
        std::string customName;
        std::array<skin_sticker_t, 5> stickers{};
        skin_keychain_t keychain{};
    };

    struct skin_changer_t
    {
        bool enabled = false;
        std::unordered_map<std::uint16_t, item_skin_t> weapons;
        std::uint16_t knifeDefinition = 0;
        std::unordered_map<std::uint16_t, item_skin_t> knives;
        std::uint16_t gloveDefinition = 0;
        std::unordered_map<std::uint16_t, item_skin_t> gloves;
        std::uint16_t agentDefinition = 0;
    };

    inline skin_changer_t skin_changer{};
}
