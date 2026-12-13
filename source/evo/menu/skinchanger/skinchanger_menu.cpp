#include "skinchanger_menu.h"
#include "images/skin_images.h"

#include <algorithm>
#include <imgui_internal.h>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../config/config.h"
#include "../../features/skinchanger/glove_changer.h"
#include "../../features/skinchanger/item_schema.h"
#include "../../features/skinchanger/skinchanger.h"
#include "../../features/skinchanger/sticker_placement.h"
#include "../../features/model_preview/model_preview.h"
#include "../../features/model_preview/model_preview_widget.h"


namespace
{
    int g_selectedSkinTab = 0;
    std::uint16_t g_lastStickerDefinitionIndex = 0;
    int g_selectedStickerSlot = 0;
    std::optional<Config::skin_sticker_t> g_copiedSticker;
    bool g_stickerPlacementMode = false;
    constexpr float SKIN_PREVIEW_SCALE = 1.15f;
    constexpr float ASSET_CARD_HEIGHT = 132.0f;
    constexpr int STICKER_CACHE_OVERSCAN_ROWS = 2;

    struct StickerBrowserState
    {
        bool open = false;
        std::uint16_t weaponDefinition = 0;
        int slot = 0;
        std::string search;
        std::string appliedSearch;
        std::vector<const StickerKitInfo*> filtered;
        bool filterInitialized = false;
        bool resetScroll = false;
    };

    StickerBrowserState g_stickerBrowser;

    void SyncSkinChangerMasterState()
    {
        const auto hasEnabledItem = [](const auto& configs)
        {
            for (const auto& [definition, config] : configs)
            {
                (void)definition;
                if (config.enabled)
                    return true;
            }
            return false;
        };

        const bool enabled = Config::skin_changer.agentDefinition != 0 ||
            hasEnabledItem(Config::skin_changer.weapons) ||
            hasEnabledItem(Config::skin_changer.knives) ||
            hasEnabledItem(Config::skin_changer.gloves);
        if (Config::skin_changer.enabled == enabled)
            return;

        Config::skin_changer.enabled = enabled;
        SkinChanger::ForceUpdate();
        SkinChanger::ForceAgentUpdate();
        GloveChanger::ForceUpdate();
    }

    enum class WeaponCategory
    {
        Pistols = 0,
        Rifles,
        SniperRifles,
        SMGs,
        Shotguns,
        MachineGuns,
        Other
    };

    struct CategoryInfo
    {
        WeaponCategory category;
        const char* name;
    };

    constexpr CategoryInfo kWeaponCategories[] =
    {
        { WeaponCategory::Rifles,       "Rifles" },
        { WeaponCategory::Pistols,      "Pistols" },
        { WeaponCategory::SniperRifles, "Snipers" },
        { WeaponCategory::SMGs,         "SMGs" },
        { WeaponCategory::Shotguns,     "Shotguns" },
        { WeaponCategory::MachineGuns,  "LMGs" },
        { WeaponCategory::Other,        "Slime" }
    };

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });

        return value;
    }

    bool MatchesSearch(const std::string& search,const std::string& value) {
        return VUI::MatchesSearch(value.c_str()) && (search.empty() || ToLower(value).find(ToLower(search))!=std::string::npos);
    }

    bool DisplayNameLess(const std::string& lhs, const std::string& rhs)
    {
        return ToLower(lhs) < ToLower(rhs);
    }

    std::string HumanizeInternalName(std::string value)
    {
        if (value.empty())
            return "Unknown";

        static constexpr const char* prefixes[] =
        {
            "weapon_",
            "cu_",
            "gs_",
            "hy_",
            "sp_",
            "am_",
            "aa_",
            "aq_",
            "an_",
            "so_",
            "ht_",
            "hye_",
            "cue_"
        };

        for (const char* prefix : prefixes)
        {
            if (value.rfind(prefix, 0) == 0)
            {
                value.erase(0, std::strlen(prefix));
                break;
            }
        }

        for (char& c : value)
        {
            if (c == '_' || c == '-')
                c = ' ';
        }

        bool upperNext = true;

        for (char& c : value)
        {
            if (c == ' ')
            {
                upperNext = true;
                continue;
            }

            if (upperNext)
            {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                upperNext = false;
            }
        }

        return value;
    }

    const char* GetWeaponDisplayName(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 1:  return "Desert Eagle";
        case 2:  return "Dual Berettas";
        case 3:  return "Five-SeveN";
        case 4:  return "Glock-18";
        case 7:  return "AK-47";
        case 8:  return "AUG";
        case 9:  return "AWP";
        case 10: return "FAMAS";
        case 11: return "G3SG1";
        case 13: return "Galil AR";
        case 14: return "M249";
        case 16: return "M4A4";
        case 17: return "MAC-10";
        case 19: return "P90";
        case 23: return "MP5-SD";
        case 24: return "UMP-45";
        case 25: return "XM1014";
        case 26: return "PP-Bizon";
        case 27: return "MAG-7";
        case 28: return "Negev";
        case 29: return "Sawed-Off";
        case 30: return "Tec-9";
        case 32: return "P2000";
        case 33: return "MP7";
        case 34: return "MP9";
        case 35: return "Nova";
        case 36: return "P250";
        case 38: return "SCAR-20";
        case 39: return "SG 553";
        case 40: return "SSG 08";
        case 60: return "M4A1-S";
        case 61: return "USP-S";
        case 63: return "CZ75-Auto";
        case 64: return "R8 Revolver";
        default: return nullptr;
        }
    }

    const char* GetKnifeDisplayName(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 500: return "Bayonet";
        case 503: return "Classic Knife";
        case 505: return "Flip Knife";
        case 506: return "Gut Knife";
        case 507: return "Karambit";
        case 508: return "M9 Bayonet";
        case 509: return "Huntsman Knife";
        case 512: return "Falchion Knife";
        case 514: return "Bowie Knife";
        case 515: return "Butterfly Knife";
        case 516: return "Shadow Daggers";
        case 517: return "Paracord Knife";
        case 518: return "Survival Knife";
        case 519: return "Ursus Knife";
        case 520: return "Navaja Knife";
        case 521: return "Nomad Knife";
        case 522: return "Stiletto Knife";
        case 523: return "Talon Knife";
        case 525: return "Skeleton Knife";
        case 526: return "Kukri Knife";
        default: return nullptr;
        }
    }

    const char* GetGloveDisplayName(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 4725: return "Broken Fang Gloves";
        case 5027: return "Bloodhound Gloves";
        case 5030: return "Sport Gloves";
        case 5031: return "Driver Gloves";
        case 5032: return "Hand Wraps";
        case 5033: return "Moto Gloves";
        case 5034: return "Specialist Gloves";
        case 5035: return "Hydra Gloves";
        default: return nullptr;
        }
    }

    std::string GetItemDisplayName(const ItemDefinitionInfo& item)
    {
        if (item.isKnife)
        {
            if (const char* name = GetKnifeDisplayName(item.definitionIndex))
                return name;
        }

        if (item.isGlove)
        {
            if (const char* name = GetGloveDisplayName(item.definitionIndex))
                return name;
        }

        if (item.isAgent && !item.displayName.empty())
            return item.displayName;

        if (const char* name = GetWeaponDisplayName(item.definitionIndex))
            return name;

        return HumanizeInternalName(item.itemName);
    }

    std::string GetPaintKitDisplayName(const PaintKitInfo& paintKit)
    {
        if (paintKit.id == 0)
            return "Default";

        switch (paintKit.id)
        {
        case 415:  return "Doppler - Ruby";
        case 416:  return "Doppler - Sapphire";
        case 417:  return "Doppler - Black Pearl";
        case 418:  return "Doppler - Phase 1";
        case 419:  return "Doppler - Phase 2";
        case 420:  return "Doppler - Phase 3";
        case 421:  return "Doppler - Phase 4";
        case 568:  return "Gamma Doppler - Emerald";
        case 569:  return "Gamma Doppler - Phase 1";
        case 570:  return "Gamma Doppler - Phase 2";
        case 571:  return "Gamma Doppler - Phase 3";
        case 572:  return "Gamma Doppler - Phase 4";
        case 1119: return "Gamma Doppler - Emerald";
        case 1120: return "Gamma Doppler - Phase 1";
        case 1121: return "Gamma Doppler - Phase 2";
        case 1122: return "Gamma Doppler - Phase 3";
        case 1123: return "Gamma Doppler - Phase 4";
        default: break;
        }

        if (!paintKit.displayName.empty())
            return paintKit.displayName;

        return HumanizeInternalName(paintKit.name);
    }

    const std::string& GetStickerDisplayName(const StickerKitInfo& sticker)
    {
        return sticker.displayName;
    }

    const std::vector<const StickerKitInfo*>& GetAlphabeticalStickerKits()
    {
        static std::vector<const StickerKitInfo*> sorted;
        static const StickerKitInfo* cachedData = nullptr;
        static std::size_t cachedSize = 0;

        const auto& stickers = Skins::g_ItemSchema.GetStickerKits();
        const StickerKitInfo* data = stickers.empty() ? nullptr : stickers.data();

        if (cachedData == data && cachedSize == stickers.size())
            return sorted;

        sorted.clear();
        sorted.reserve(stickers.size());

        for (const StickerKitInfo& sticker : stickers)
            sorted.emplace_back(&sticker);

        std::sort(sorted.begin(), sorted.end(), [](const StickerKitInfo* lhs, const StickerKitInfo* rhs)
        {
            if (!lhs || !rhs)
                return lhs != nullptr;

            return lhs->sortName < rhs->sortName;
        });

        cachedData = data;
        cachedSize = stickers.size();
        return sorted;
    }

    WeaponCategory GetWeaponCategory(const ItemDefinitionInfo& item)
    {
        const std::string& type = item.typeName;

        if (type.find("Pistol") != std::string::npos)
            return WeaponCategory::Pistols;

        if (type.find("Sniper") != std::string::npos)
            return WeaponCategory::SniperRifles;

        if (type.find("Rifle") != std::string::npos)
            return WeaponCategory::Rifles;

        if (type.find("SubMachinegun") != std::string::npos || type.find("SMG") != std::string::npos)
            return WeaponCategory::SMGs;

        if (type.find("Shotgun") != std::string::npos)
            return WeaponCategory::Shotguns;

        if (type.find("Machinegun") != std::string::npos || type.find("MachineGun") != std::string::npos)
            return WeaponCategory::MachineGuns;

        return WeaponCategory::Other;
    }

    void DrawImagePlaceholder(const ImVec2& min, const ImVec2& max)
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();

        ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        bg.w *= 0.65f;

        VUI::Fill(draw, min, max, ImGui::GetColorU32(bg), 6.0f);
        VUI::Rect(draw, min, max, ImGui::GetColorU32(ImGuiCol_Border), 6.0f);

        DrawCenteredIcon(
            draw,
            ImGui::GetFont(),
            ImGui::GetFontSize() * 1.35f,
            ICON_SKINS,
            min,
            max,
            ImGui::GetColorU32(ImGuiCol_TextDisabled)
        );
    }

    void DrawAssetImage(const SkinImages::Image* image, const ImVec2& min, const ImVec2& max, float imageScale = 1.0f)
    {
        if (!image || !image->texture || image->width == 0 || image->height == 0)
        {
            DrawImagePlaceholder(min, max);
            return;
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();

        ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        bg.w *= 0.65f;

        VUI::Fill(draw, min, max, ImGui::GetColorU32(bg), 6.0f);

        const float availableWidth = max.x - min.x - 10.0f;
        const float availableHeight = max.y - min.y - 10.0f;
        const float imageWidth = static_cast<float>(image->width);
        const float imageHeight = static_cast<float>(image->height);
        const float scale = (std::min)(availableWidth / imageWidth, availableHeight / imageHeight) * imageScale;

        const ImVec2 drawSize(imageWidth * scale, imageHeight * scale);
        const ImVec2 drawMin(
            min.x + ((max.x - min.x) - drawSize.x) * 0.5f,
            min.y + ((max.y - min.y) - drawSize.y) * 0.5f
        );
        const ImVec2 drawMax(drawMin.x + drawSize.x, drawMin.y + drawSize.y);

        draw->PushClipRect(min, max, true);
        VUI::Image(draw, reinterpret_cast<ImTextureID>(image->texture), drawMin, drawMax);
        draw->PopClipRect();

        VUI::Rect(draw, min, max, ImGui::GetColorU32(ImGuiCol_Border), 6.0f);
    }

    void DrawCenteredAssetImage(const SkinImages::Image* image, const ImVec2& min, const ImVec2& max,
        float maxWidthScale = 0.92f, float maxHeightScale = 0.82f)
    {
        if (!image || !image->texture || image->width == 0 || image->height == 0)
            return;

        const float availableWidth = (max.x - min.x) * maxWidthScale;
        const float availableHeight = (max.y - min.y) * maxHeightScale;
        const float scale = (std::min)(availableWidth / static_cast<float>(image->width),
            availableHeight / static_cast<float>(image->height));
        const ImVec2 size(image->width * scale, image->height * scale);
        const ImVec2 imageMin(min.x + ((max.x - min.x) - size.x) * 0.5f,
            min.y + ((max.y - min.y) - size.y) * 0.5f);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);
        VUI::Image(draw, reinterpret_cast<ImTextureID>(image->texture), imageMin,
            ImVec2(imageMin.x + size.x, imageMin.y + size.y));
        draw->PopClipRect();
    }

    std::string TruncateCardText(const std::string& text, float maxWidth)
    {
        if (text.empty() || maxWidth <= 0.0f)
            return {};

        if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
            return text;

        constexpr const char* ELLIPSIS = "...";

        if (ImGui::CalcTextSize(ELLIPSIS).x >= maxWidth)
            return ELLIPSIS;

        const char* begin = text.data();
        const char* end = begin + text.size();
        const char* cursor = begin;
        const char* lastFit = begin;

        while (cursor < end)
        {
            const char* next = cursor + 1;

            while (next < end && (static_cast<unsigned char>(*next) & 0xC0) == 0x80)
                ++next;

            std::string candidate(begin, next);
            candidate += ELLIPSIS;

            if (ImGui::CalcTextSize(candidate.c_str()).x > maxWidth)
                break;

            lastFit = next;
            cursor = next;
        }

        std::string result(begin, lastFit);

        while (!result.empty() && result.back() == ' ')
            result.pop_back();

        result += ELLIPSIS;
        return result;
    }

    bool AssetCard(
        const char* id,
        const std::string& title,
        const std::string& subtitle,
        bool selected,
        float width,
        const SkinImages::Image* image = nullptr,
        float imageScale = 1.0f)
    {
        ImGui::PushID(id);

        constexpr float padding = 7.0f;
        constexpr float imageHeight = 76.0f;

        ImGui::InvisibleButton("##AssetCard", ImVec2(width, ASSET_CARD_HEIGHT));

        const bool hovered = ImGui::IsItemHovered();
        const bool pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);

        ImDrawList* draw = ImGui::GetWindowDrawList();

        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();

        ImVec4 bg;

        if (selected)
            bg = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        else if (hovered)
            bg = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        else
        {
            bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
            bg.w *= 0.70f;
        }

        VUI::Fill(draw, min, max, ImGui::GetColorU32(bg), 8.0f);
        VUI::Rect(draw, min, max, ImGui::GetColorU32(selected ? ImGuiCol_ButtonActive : ImGuiCol_Border), 8.0f);

        const ImVec2 imageMin(min.x + padding, min.y + padding);
        const ImVec2 imageMax(max.x - padding, min.y + padding + imageHeight);

        DrawAssetImage(image, imageMin, imageMax, imageScale);

        const float textWidth = (max.x - min.x) - padding * 2.0f;
        const std::string visibleTitle = TruncateCardText(title, textWidth);
        const ImVec2 titleSize = ImGui::CalcTextSize(visibleTitle.c_str());
        const float titleX = min.x + ((max.x - min.x) - titleSize.x) * 0.5f;

        draw->PushClipRect(ImVec2(min.x + padding, imageMax.y + 5.0f), ImVec2(max.x - padding, max.y), true);
        VUI::PaintText(draw, ImVec2(titleX, imageMax.y + 5.0f), ImGui::GetColorU32(ImGuiCol_Text), visibleTitle.c_str());

        if (!subtitle.empty())
        {
            const std::string visibleSubtitle = TruncateCardText(subtitle, textWidth);
            const ImVec2 subtitleSize = ImGui::CalcTextSize(visibleSubtitle.c_str());
            const float subtitleX = min.x + ((max.x - min.x) - subtitleSize.x) * 0.5f;

            VUI::PaintText(draw, ImVec2(subtitleX, imageMax.y + 24.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled), visibleSubtitle.c_str());
        }

        draw->PopClipRect();

        if (hovered)
        {
            ImGui::BeginTooltip();
            VUI::TextUnformatted(title.c_str());

            if (!subtitle.empty())
                VUI::TextDisabled("%s", subtitle.c_str());

            ImGui::EndTooltip();
        }

        ImGui::PopID();
        return pressed;
    }



    void RenderSearchBox(const char* id, std::string& search, const char* hint)
    {
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(-FLT_MIN);
        VUI::InputTextWithHint("##Search", hint, &search);
        ImGui::PopID();
    }

    void RenderMutedWrappedText(const char* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(0.0f);
        VUI::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }



    void OpenStickerBrowser(std::uint16_t weaponDefinition, int slot)
    {
        if (g_stickerBrowser.weaponDefinition != weaponDefinition)
        {
            g_stickerBrowser.search.clear();
            g_stickerBrowser.appliedSearch.clear();
            g_stickerBrowser.filtered.clear();
            g_stickerBrowser.filterInitialized = false;
            g_stickerBrowser.resetScroll = true;
        }

        g_stickerBrowser.open = true;
        g_stickerBrowser.weaponDefinition = weaponDefinition;
        g_stickerBrowser.slot = slot;
        g_selectedStickerSlot = slot;
        g_stickerPlacementMode = false;
    }

    bool EnsureStickerSlotHasInitialOffset(Config::item_skin_t& skin, int slot)
    {
        if (slot != static_cast<int>(skin.stickers.size()) - 1)
            return false;

        auto& sticker = skin.stickers[slot];
        if (!sticker.enabled || sticker.kit <= 0 || sticker.offsetX != 0.0f || sticker.offsetY != 0.0f)
            return false;

        // slot 5 has no legacy preset location. Give a new or old zero-offset
        // slot a small rightward offset so it does not land on slot 1 by default.
        sticker.offsetX = 0.12f;
        return true;
    }

    void CloseStickerBrowser()
    {
        g_stickerBrowser.open = false;
        g_stickerBrowser.filtered.clear();
        g_stickerBrowser.filterInitialized = false;
        g_stickerBrowser.resetScroll = false;
    }

    void RefreshStickerFilter()
    {
        if (g_stickerBrowser.filterInitialized && g_stickerBrowser.appliedSearch == g_stickerBrowser.search)
            return;

        g_stickerBrowser.appliedSearch = g_stickerBrowser.search;
        g_stickerBrowser.filtered.clear();
        g_stickerBrowser.filterInitialized = true;

        const auto& sorted = GetAlphabeticalStickerKits();
        const std::string search = ToLower(g_stickerBrowser.search);
        g_stickerBrowser.filtered.reserve(sorted.size());

        for (const StickerKitInfo* sticker : sorted)
        {
            if (!sticker)
                continue;

            if (!search.empty() && sticker->searchText.find(search) == std::string::npos)
                continue;

            g_stickerBrowser.filtered.emplace_back(sticker);
        }
    }

    bool RenderVirtualStickerGrid(
        const std::vector<const StickerKitInfo*>& entries,
        int selectedKit,
        int& selectedKitOut,
        const Config::item_skin_t& skin)
    {
        selectedKitOut = selectedKit;

        if (entries.empty())
        {
            RenderMutedWrappedText("No stickers match the current search.");
            return false;
        }

        const ImGuiStyle& style = ImGui::GetStyle();
        const float spacingX = style.ItemSpacing.x;
        const float spacingY = style.ItemSpacing.y;
        constexpr float desiredWidth = 145.0f;

        const float childHeight = (std::max)(280.0f, ImGui::GetContentRegionAvail().y);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
        const bool visible = ImGui::BeginChild(
            "##StickerGridViewport",
            ImVec2(0.0f, childHeight),
            ImGuiChildFlags_Borders,
            ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar);

        bool changed = false;

        if (visible)
        {
            if (g_stickerBrowser.resetScroll)
            {
                ImGui::SetScrollY(0.0f);
                g_stickerBrowser.resetScroll = false;
            }

            const float available = ImGui::GetContentRegionAvail().x;
            const int columns = (std::max)(1, static_cast<int>((available + spacingX) / (desiredWidth + spacingX)));
            const float cardWidth = (available - spacingX * static_cast<float>(columns - 1)) / static_cast<float>(columns);
            const float rowStride = ASSET_CARD_HEIGHT + spacingY;
            const int rowCount = static_cast<int>((entries.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));

            const float scrollY = ImGui::GetScrollY();
            const float viewportHeight = ImGui::GetWindowHeight() - style.WindowPadding.y * 2.0f;
            const int firstVisibleRow = std::clamp(static_cast<int>(std::floor(scrollY / rowStride)), 0, (std::max)(0, rowCount - 1));
            const int lastVisibleRow = std::clamp(static_cast<int>(std::floor((scrollY + viewportHeight) / rowStride)), firstVisibleRow, (std::max)(0, rowCount - 1));
            const int firstCacheRow = (std::max)(0, firstVisibleRow - STICKER_CACHE_OVERSCAN_ROWS);
            const int lastCacheRow = (std::min)(rowCount - 1, lastVisibleRow + STICKER_CACHE_OVERSCAN_ROWS);

            std::vector<const StickerKitInfo*> cacheWindow;
            cacheWindow.reserve(static_cast<std::size_t>((lastCacheRow - firstCacheRow + 1) * columns));

            const auto appendRows = [&](int firstRow, int lastRow)
            {
                for (int row = firstRow; row <= lastRow; ++row)
                {
                    for (int column = 0; column < columns; ++column)
                    {
                        const std::size_t index = static_cast<std::size_t>(row * columns + column);

                        if (index >= entries.size())
                            break;

                        cacheWindow.emplace_back(entries[index]);
                    }
                }
            };

            // load visible cards first, then the two-row overscan above and below.
            appendRows(firstVisibleRow, lastVisibleRow);

            if (firstCacheRow < firstVisibleRow)
                appendRows(firstCacheRow, firstVisibleRow - 1);

            if (lastVisibleRow < lastCacheRow)
                appendRows(lastVisibleRow + 1, lastCacheRow);

            std::vector<const StickerKitInfo*> pinnedStickers;
            pinnedStickers.reserve(skin.stickers.size());
            for (const Config::skin_sticker_t& sticker : skin.stickers)
            {
                if (!sticker.enabled || sticker.kit <= 0)
                    continue;
                if (const StickerKitInfo* kit = Skins::g_ItemSchema.GetStickerKit(sticker.kit))
                    pinnedStickers.emplace_back(kit);
            }
            SkinImages::UpdateStickerCache(cacheWindow, pinnedStickers);

            const float baseX = ImGui::GetCursorPosX();
            const float baseY = ImGui::GetCursorPosY();

            for (int row = firstVisibleRow; row <= lastVisibleRow; ++row)
            {
                for (int column = 0; column < columns; ++column)
                {
                    const std::size_t index = static_cast<std::size_t>(row * columns + column);

                    if (index >= entries.size())
                        break;

                    const StickerKitInfo* sticker = entries[index];

                    if (!sticker)
                        continue;

                    ImGui::SetCursorPos(ImVec2(
                        baseX + static_cast<float>(column) * (cardWidth + spacingX),
                        baseY + static_cast<float>(row) * rowStride));

                    char id[48]{};
                    snprintf(id, sizeof(id), "Sticker_%d", sticker->id);

                    const std::string title = GetStickerDisplayName(*sticker);
                    const std::string subtitle = "ID " + std::to_string(sticker->id);
                    const SkinImages::Image* image = SkinImages::GetStickerImage(*sticker);

                    if (AssetCard(id, title, subtitle, selectedKit == sticker->id, cardWidth, image))
                    {
                        selectedKitOut = sticker->id;
                        changed = true;
                    }
                }
            }

            ImGui::SetCursorPos(ImVec2(baseX, baseY + static_cast<float>(rowCount) * rowStride));
            ImGui::Dummy(ImVec2(1.0f, 1.0f));
        }

        VUI::EndChild();
        ImGui::PopStyleVar();
        return changed;
    }

    void RenderStickerBrowser(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        g_stickerBrowser.slot = std::clamp(
            g_stickerBrowser.slot,
            0,
            static_cast<int>(skin.stickers.size()) - 1);

        if (VUI::Button("Back to Weapon", ImVec2(-FLT_MIN, 0.0f)))
        {
            CloseStickerBrowser();
            return;
        }

        ImGui::Spacing();

        constexpr float slotTileH = 30.0f;
        constexpr float slotGap = 5.0f;
        constexpr float clearW = 62.0f;
        const int slotCount = static_cast<int>(skin.stickers.size());
        const float tileW = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - clearW - slotGap * static_cast<float>(slotCount)) / static_cast<float>((std::max)(1, slotCount));
        const ImU32 slotAccent = ImGui::GetColorU32(ImGuiCol_Separator);
        for (int i = 0; i < slotCount; ++i)
        {
            if (i > 0)
                ImGui::SameLine(0.0f, slotGap);

            ImGui::PushID(i);
            const bool isCurrent = g_stickerBrowser.slot == i;
            const bool applied = skin.stickers[i].enabled && skin.stickers[i].kit > 0;
            ImGui::InvisibleButton("##slot", ImVec2(tileW, slotTileH));
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                g_stickerBrowser.slot = i;
                g_selectedStickerSlot = i;
            }
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            ImDrawList* slotDraw = ImGui::GetWindowDrawList();
            VUI::Fill(slotDraw, min, max,
                ImGui::GetColorU32(isCurrent ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered) :
                    hovered ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered) : ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)), 6.0f);
            VUI::Rect(slotDraw, min, max, isCurrent ? slotAccent : VUI::Color(ImGuiCol_ButtonHovered),
                6.0f, ImDrawFlags_None, isCurrent ? 1.5f : 1.0f);
            char num[8]{};
            snprintf(num, sizeof(num), "%d", i + 1);
            const ImVec2 numSize = ImGui::CalcTextSize(num);
            VUI::PaintText(slotDraw, ImVec2((min.x + max.x - numSize.x) * 0.5f, (min.y + max.y - numSize.y) * 0.5f),
                ImGui::GetColorU32(isCurrent ? ImGuiCol_Text : ImGuiCol_TextDisabled), num);
            if (applied)
                slotDraw->AddCircleFilled(ImVec2((min.x + max.x) * 0.5f, max.y - 5.0f), 2.0f, slotAccent);
            if (hovered)
            {
                if (const StickerKitInfo* hoveredKit = applied ? Skins::g_ItemSchema.GetStickerKit(skin.stickers[i].kit) : nullptr)
                    VUI::SetTooltip("Slot %d - %s", i + 1, GetStickerDisplayName(*hoveredKit).c_str());
                else
                    VUI::SetTooltip("Sticker slot %d", i + 1);
            }
            ImGui::PopID();
        }

        auto& sticker = skin.stickers[g_stickerBrowser.slot];

        ImGui::SameLine(0.0f, slotGap);

        if (VUI::Button("Clear", ImVec2(clearW, slotTileH)))
        {
            const bool wasEffective = sticker.enabled && sticker.kit > 0;
            sticker = Config::skin_sticker_t{};

            if (wasEffective)
            {
                skin.enabled = true;
                SkinChanger::ForceUpdateOnce();
            }
        }

        const StickerKitInfo* current = Skins::g_ItemSchema.GetStickerKit(sticker.kit);

        if (current)
        {
            const std::string currentText =
                "Current: " + GetStickerDisplayName(*current) + " (ID " + std::to_string(current->id) + ")";
            RenderMutedWrappedText(currentText.c_str());
        }
        else if (sticker.kit > 0)
        {
            const std::string currentText = "Current ID: " + std::to_string(sticker.kit);
            RenderMutedWrappedText(currentText.c_str());
        }

        ImGui::Spacing();

        const std::string previousSearch = g_stickerBrowser.search;
        RenderSearchBox("StickerBrowserSearch", g_stickerBrowser.search, "Search stickers by name or ID...");

        if (previousSearch != g_stickerBrowser.search)
        {
            g_stickerBrowser.filterInitialized = false;
            g_stickerBrowser.resetScroll = true;
        }

        RefreshStickerFilter();

        if (Skins::g_ItemSchema.GetStickerKits().empty())
        {
            ImGui::Spacing();
            RenderMutedWrappedText(
                "The sticker catalogue could not be loaded from scripts/items/items_game.txt. "
                "Sticker Kit ID entry remains available in the weapon settings.");
            return;
        }

        ImGui::Spacing();
        VUI::TextDisabled("%zu stickers - A-Z", g_stickerBrowser.filtered.size());
        ImGui::Spacing();

        int selectedKit = sticker.kit;

        if (RenderVirtualStickerGrid(g_stickerBrowser.filtered, sticker.kit, selectedKit, skin))
        {
            sticker.kit = selectedKit;
            sticker.enabled = true;
            EnsureStickerSlotHasInitialOffset(skin, g_stickerBrowser.slot);
            skin.enabled = true;
            SkinChanger::ForceUpdateOnce();
            g_selectedStickerSlot = g_stickerBrowser.slot;
            CloseStickerBrowser();
        }
    }

    bool RenderStickerSettings(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        g_selectedStickerSlot = std::clamp(g_selectedStickerSlot, 0, static_cast<int>(skin.stickers.size()) - 1);
        bool changed = false;

        if (MenuUI::BeginCard("##Stickers", "Stickers"))
        {
            RenderMutedWrappedText("Choose a sticker slot, then adjust its placement in the preview or with the offsets here.");
            ImGui::Spacing();

            VUI::TextUnformatted("Sticker Slot");

            for (int i = 0; i < static_cast<int>(skin.stickers.size()); ++i)
            {
                if (i > 0)
                    ImGui::SameLine();

                ImGui::PushID(i);

                char label[8]{};
                snprintf(label, sizeof(label), "%d", i + 1);

                if (ImGui::RadioButton(label, g_selectedStickerSlot == i))
                    g_selectedStickerSlot = i;

                ImGui::PopID();
            }

            ImGui::Spacing();

            auto& sticker = skin.stickers[g_selectedStickerSlot];
            ImGui::PushID(g_selectedStickerSlot);

            const bool stickerWasEffective = sticker.enabled && sticker.kit > 0;
            const bool toggleChanged = MenuUI::ToggleRow("Enabled", "Enabled", &sticker.enabled);
            const bool stickerIsEffective = sticker.enabled && sticker.kit > 0;

            if (toggleChanged && stickerWasEffective != stickerIsEffective)
                changed = true;

            ImGui::AlignTextToFramePadding();
            VUI::TextUnformatted("Sticker Kit ID");
            ImGui::SameLine();

            constexpr float inputWidth = 120.0f;
            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool kitEdited = VUI::InputInt("##StickerKit", &sticker.kit);
            const bool kitCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (kitEdited)
                sticker.kit = (std::max)(0, sticker.kit);

            if (kitCommitted && sticker.enabled)
                changed = true;

            if (const StickerKitInfo* stickerInfo = Skins::g_ItemSchema.GetStickerKit(sticker.kit))
                RenderMutedWrappedText(GetStickerDisplayName(*stickerInfo).c_str());
            else if (sticker.kit > 0)
                RenderMutedWrappedText("Unknown sticker ID. It will still be applied directly if the game accepts it.");

            if (VUI::Button("Browse Stickers...", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                OpenStickerBrowser(item.definitionIndex, g_selectedStickerSlot);

            ImGui::BeginDisabled(!sticker.enabled || sticker.kit <= 0);

            const bool stickerEffectiveNow = sticker.enabled && sticker.kit > 0;

            MenuUI::SliderFloat("StickerWear", "Wear", &sticker.wear, 0.0f, 1.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerRotation", "Rotation", &sticker.rotation, -180.0f, 180.0f, "%.0f deg");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerOffsetX", "Offset X", &sticker.offsetX, StickerPlacement::MIN_OFFSET, StickerPlacement::MAX_OFFSET, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerOffsetY", "Offset Y", &sticker.offsetY, StickerPlacement::MIN_OFFSET, StickerPlacement::MAX_OFFSET, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            if (VUI::Button("Reset Position"))
            {
                if (sticker.offsetX != 0.0f || sticker.offsetY != 0.0f)
                {
                    sticker.offsetX = 0.0f;
                    sticker.offsetY = 0.0f;

                    if (stickerEffectiveNow)
                        changed = true;
                }
            }

            ImGui::EndDisabled();
            ImGui::PopID();
        }

        MenuUI::EndCard();
        return changed;
    }

    bool RenderAttachmentSettings(Config::item_skin_t& skin)
    {
        bool changed = false;
        auto& keychain = skin.keychain;

        if (MenuUI::BeginCard("##Attachments", "Charm"))
        {
            const bool keychainWasEffective = keychain.enabled && keychain.id > 0;
            const bool keychainToggleChanged = MenuUI::ToggleRow("KeychainEnabled", "Enabled", &keychain.enabled);
            const bool keychainIsEffective = keychain.enabled && keychain.id > 0;

            // match sticker semantics: ID 0 is an empty charm slot and should not
            // trigger either the live weapon or the native preview item.
            if (keychainToggleChanged && keychainWasEffective != keychainIsEffective)
                changed = true;

            ImGui::BeginDisabled(!keychain.enabled);

            ImGui::AlignTextToFramePadding();
            VUI::TextUnformatted("Charm ID");
            ImGui::SameLine();

            constexpr float inputWidth = 120.0f;

            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool keychainIdEdited = VUI::InputInt("##KeychainID", &keychain.id);
            const bool keychainIdCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (keychainIdEdited)
                keychain.id = (std::max)(0, keychain.id);

            if (keychainIdCommitted && keychain.enabled)
                changed = true;

            if (keychain.enabled && keychain.id <= 0)
                VUI::TextDisabled("Select a charm ID above 0 to apply this slot.");

            const bool keychainEffectiveNow = keychain.enabled && keychain.id > 0;

            ImGui::AlignTextToFramePadding();
            VUI::TextUnformatted("Pattern Seed");
            ImGui::SameLine();

            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool keychainSeedEdited = VUI::InputInt("##KeychainSeed", &keychain.seed);
            const bool keychainSeedCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (keychainSeedEdited)
                keychain.seed = std::clamp(keychain.seed, 0, 100000);

            if (keychainSeedCommitted && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetX", "Offset X", &keychain.offsetX, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetY", "Offset Y", &keychain.offsetY, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetZ", "Offset Z", &keychain.offsetZ, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            ImGui::BeginDisabled(true);
            ImGui::EndDisabled();

            RenderMutedWrappedText(
                "Highlight is disabled until its native uint32 representation is verified.");

            ImGui::EndDisabled();
        }

        MenuUI::EndCard();
        return changed;
    }











    void RenderEvoWeaponTile(const ItemDefinitionInfo& item, std::uint16_t& selectedWeapon, float width)
    {
        ImGui::PushID(item.definitionIndex);
        constexpr float tileHeight = 28.0f;
        ImGui::InvisibleButton("##weapon", ImVec2(width, tileHeight));
        const bool hovered = ImGui::IsItemHovered();
        const bool selected = selectedWeapon == item.definitionIndex;
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (selected)
            VUI::Fill(draw, min, max, ImGui::GetColorU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)), 3.0f);
        if (selected || hovered)
            VUI::Rect(draw, min, max, selected
                ? ImGui::GetColorU32(ImGuiCol_Separator)
                : ImGui::GetColorU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)), 3.0f);

        // match knife and glove selection tiles by using the item's color thumbnail.
        const SkinImages::Image* image = SkinImages::GetModelPreview(item);
        if (!image)
            image = SkinImages::GetItemIcon(item);
        if (image && image->texture && image->width && image->height)
        {
            const float scale = (std::min)((width - 10.0f) / static_cast<float>(image->width), 24.0f / static_cast<float>(image->height));
            const ImVec2 size(image->width * scale, image->height * scale);
            const ImVec2 imageMin(min.x + (width - size.x) * 0.5f, min.y + (tileHeight - size.y) * 0.5f);
            VUI::Image(draw, reinterpret_cast<ImTextureID>(image->texture), imageMin,
                ImVec2(imageMin.x + size.x, imageMin.y + size.y), ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(ActiveTheme().imageTint));
        }
        else
        {
            DrawCenteredIcon(draw, ImGui::GetFont(), 20.0f, ICON_SKINS, min, max,
                ImGui::GetColorU32(selected ? ImGuiCol_Text : ImGuiCol_TextDisabled));
        }

        if (hovered)
            VUI::SetTooltip("%s", GetItemDisplayName(item).c_str());
        if (ImGui::IsItemClicked())
        {
            selectedWeapon = item.definitionIndex;
            CloseStickerBrowser();
        }
        ImGui::PopID();
    }

    void RenderEvoWeaponBrowser(std::uint16_t& selectedWeapon)
    {
        const auto& items = Skins::g_ItemSchema.GetItems();
        std::vector<std::pair<const CategoryInfo*, std::vector<const ItemDefinitionInfo*>>> groups;
        for (const CategoryInfo& category : kWeaponCategories)
        {
            std::vector<const ItemDefinitionInfo*> weapons;
            for (const ItemDefinitionInfo& item : items)
                if (item.isWeapon && GetWeaponCategory(item) == category.category)
                    weapons.emplace_back(&item);
            if (weapons.empty())
                continue;
            std::sort(weapons.begin(), weapons.end(), [](const ItemDefinitionInfo* a, const ItemDefinitionInfo* b)
            {
                return DisplayNameLess(GetItemDisplayName(*a), GetItemDisplayName(*b));
            });
            groups.emplace_back(&category, std::move(weapons));
        }

        const float available = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - 8.0f);
        constexpr float columnGap = 4.0f;
        const float tileWidth = (available - columnGap * 3.0f) / 4.0f;
        constexpr float rowPitch = 32.0f;
        constexpr float headingHeight = 18.0f;
        constexpr float tileHeight = 28.0f;
        // the layout cursor includes the child scroll offset; a window-position
        // anchor keeps the tiles stationary even when its scrollbar moves.
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        const ImVec2 browserStart = VUI::Pixel(ImVec2(cursor.x + 1.0f, cursor.y + 1.0f));
        float sectionY = browserStart.y;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        // keep the live RGB gradient, but lower both endpoints' opacity to dim it.
        constexpr float dividerOpacity = 0.28f;
        const ImVec4 accent = ActiveTheme().colors[ImGuiCol_CheckMark];
        ImVec4 dividerStart = accent;
        if ((std::min)({accent.x, accent.y, accent.z}) > 0.92f) {
            dividerStart.x *= 0.78f; dividerStart.y *= 0.78f; dividerStart.z *= 0.78f;
        }
        dividerStart.w *= dividerOpacity;
        const ImU32 dividerLeft = ImGui::GetColorU32(dividerStart);
        const ImU32 dividerRight = ImGui::GetColorU32(ImVec4(1, 1, 1, accent.w * dividerOpacity));
        const auto divider = [&](float left, float right, float y) {
            const ImVec2 min = VUI::Pixel(ImVec2(left, y)), max = VUI::Pixel(ImVec2(right, y + 1));
            if (max.x <= min.x) return;
            // each visible line gets its own ramp: u=(x-left)/(right-left).
            draw->AddRectFilledMultiColor(min, max, dividerLeft, dividerRight, dividerRight, dividerLeft);
        };
        for (std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex)
        {
            const auto& weapons = groups[groupIndex].second;
            const int rows = (static_cast<int>(weapons.size()) + 3) / 4;
            const float heading = headingHeight;
            const float sectionHeight = heading + rows * rowPitch;
            VUI::Fill(draw, ImVec2(browserStart.x, sectionY),
                ImVec2(browserStart.x + available, sectionY + sectionHeight),
                VUI::Color(ImGuiCol_ChildBg));
            {
                const std::string label = VUI::Lower(groups[groupIndex].first->name);
                ImFont* font = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
                const float fontSize = ImGui::GetFontSize();
                const ImVec2 size = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label.c_str());
                const float labelX = browserStart.x + (available - size.x) * 0.5f;
                const float labelY = sectionY + (headingHeight - size.y) * 0.5f;
                const float dividerY = sectionY + headingHeight * 0.5f;
                divider(browserStart.x + 8.0f, labelX - 5.0f, dividerY);
                divider(labelX + size.x + 5.0f, browserStart.x + available - 8.0f, dividerY);
                VUI::PaintText(draw, font, fontSize, ImVec2(labelX, labelY), VUI::Color(ImGuiCol_Text), label.c_str());
            }
            for (std::size_t index = 0; index < weapons.size(); ++index)
            {
                const int row = static_cast<int>(index) / 4;
                const int column = static_cast<int>(index) % 4;
                ImGui::SetCursorScreenPos(ImVec2(browserStart.x + (tileWidth + columnGap) * column,
                    sectionY + heading + row * rowPitch + (rowPitch - tileHeight) * 0.5f));
                RenderEvoWeaponTile(*weapons[index], selectedWeapon, tileWidth);
            }
            sectionY += sectionHeight;
            VUI::Line(draw, ImVec2(browserStart.x, sectionY),
                ImVec2(browserStart.x + available, sectionY), VUI::Color(ImGuiCol_WindowBg), 1.0f);
        }
        ImGui::SetCursorScreenPos(ImVec2(browserStart.x, sectionY));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    }

    void RenderEvoGunConfig(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        const std::string heading = "Weapon Config: " + GetItemDisplayName(item);

        const bool enabledChanged = VUI::Checkbox("Enabled##weapon", &skin.enabled);
        bool settingsChanged = false;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (VUI::SliderFloatPercent("wear##fw0", &skin.wear, 0.0001f, 1.0f)) settingsChanged = true;

        ImGui::SetNextItemWidth(-FLT_MIN);
        if (MenuUI::SliderIntWithFill("seed##fs1", &skin.seed, 0, 1000, "%d")) settingsChanged = true;
        VUI::TextUnformatted("Nametag");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (VUI::InputTextWithHint("##fn2", "Enter text...", &skin.customName))
        {
            if (skin.customName.size() > 160) skin.customName.resize(160);
            settingsChanged = true;
        }
        if (settingsChanged)
            skin.enabled = true;
        if (enabledChanged || settingsChanged)
        {
            SkinChanger::ForceUpdate();
        }
    }

    // existing cosmetic controls are now reachable from the compact item popup.
    void RenderEvoOptionalCosmeticControls(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        VUI::TextDisabled("Stickers");
        const float slotWidth = (ImGui::GetContentRegionAvail().x - 4.0f * 5.0f) / 5.0f;
        for (int slot = 0; slot < static_cast<int>(skin.stickers.size()); ++slot)
        {
            if (slot > 0) ImGui::SameLine(0.0f, 5.0f);
            ImGui::PushID(slot);
            const bool hasSticker = skin.stickers[slot].enabled && skin.stickers[slot].kit > 0;
            if (VUI::Button(hasSticker ? "*" : "+", ImVec2(slotWidth, 31.0f)))
                OpenStickerBrowser(item.definitionIndex, slot);
            if (ImGui::IsItemHovered()) VUI::SetTooltip("Sticker slot %d", slot + 1);
            ImGui::PopID();
        }

        ImGui::Separator();
        VUI::TextDisabled("StatTrak");
        bool statTrakChanged = VUI::Checkbox("Enabled##EvoStatTrak", &skin.statTrakEnabled);
        if (skin.statTrakEnabled)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(105.0f);
            if (VUI::InputInt("Kills##EvoStatTrak", &skin.statTrakKills, 1, 100))
            {
                skin.statTrakKills = (std::max)(0, skin.statTrakKills);
                statTrakChanged = true;
            }
        }

        if (statTrakChanged)
        {
            if (skin.statTrakEnabled)
                skin.enabled = true;
            SkinChanger::ForceUpdate();
        }

        const bool stickerChanged = RenderStickerSettings(item, skin);
        const bool charmChanged = RenderAttachmentSettings(skin);
        if (stickerChanged || charmChanged)
        {
            skin.enabled = true;
            SkinChanger::ForceUpdate();
        }
    }

    int GetPaintKitRarityTier(const PaintKitInfo* kit)
    {
        if (!kit || kit->id == 0)
            return 0;
        // case rarity takes precedence over the paint kit's base rarity.
        return std::clamp(kit->caseTier > 0 ? kit->caseTier : kit->rarity - 2, 0, 4);
    }

    ImU32 GetPreviewRarityColor(const PaintKitInfo* kit)
    {
        switch (GetPaintKitRarityTier(kit))
        {
        case 1: return IM_COL32(75, 100, 177, 255);
        case 2: return IM_COL32(132, 59, 180, 255);
        case 3: return IM_COL32(169, 35, 183, 255);
        case 4: return IM_COL32(184, 52, 67, 255);
        default: return IM_COL32(116, 116, 120, 255);
        }
    }

    void RenderEvoPreviewTitle(const std::string& title, const PaintKitInfo* kit)
    {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float availableWidth = ImGui::GetContentRegionAvail().x;
        const std::string visibleTitle = VUI::Lower(TruncateCardText(title, availableWidth).c_str());
        const float titleWidth = ImGui::CalcTextSize(visibleTitle.c_str()).x;
        const float titleX = std::floor(origin.x + (std::max)(0.0f, (availableWidth - titleWidth) * 0.5f));
        ImGui::SetCursorScreenPos(ImVec2(titleX, origin.y));
        VUI::TextDisabled("%s",visibleTitle.c_str());
        const float lineY=origin.y+ImGui::GetTextLineHeight()+3;
        // the underline follows the title width and the currently selected finish's rarity.
        VUI::Fill(ImGui::GetWindowDrawList(), ImVec2(titleX, lineY),
            ImVec2((std::min)(titleX + titleWidth, origin.x + availableWidth), lineY + 1),
            GetPreviewRarityColor(kit));
        ImGui::SetCursorScreenPos(ImVec2(origin.x,lineY+5));
    }

    void RenderStickerSlotContextMenu(Config::item_skin_t& skin, int slot)
    {
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##StickerSlotActions");
        if (!ImGui::IsPopupOpen("##StickerSlotActions"))
            return;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().WindowRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, ImGui::GetStyle().WindowBorderSize);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemSpacing);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Border));
        ImGui::SetNextWindowSizeConstraints(ImVec2(205.0f, 0.0f), ImVec2(205.0f, FLT_MAX));

        if (ImGui::BeginPopup("##StickerSlotActions", ImGuiWindowFlags_NoSavedSettings))
        {
            const auto& sticker = skin.stickers[slot];
            const bool hasSticker = sticker.enabled && sticker.kit > 0;
            VUI::Text("Sticker %d", slot + 1);
            if (const StickerKitInfo* kit = hasSticker ? Skins::g_ItemSchema.GetStickerKit(sticker.kit) : nullptr)
            {
                const std::string name = TruncateCardText(GetStickerDisplayName(*kit), 181.0f);
                VUI::TextDisabled("%s", name.c_str());
            }
            else if (hasSticker)
                VUI::TextDisabled("Sticker ID %d", sticker.kit);
            else
                VUI::TextDisabled("Empty slot");

            ImGui::Separator();
            if (VUI::MenuItem("Copy sticker", nullptr, false, hasSticker))
                g_copiedSticker = sticker;

            if (VUI::MenuItem("Paste sticker", nullptr, false, g_copiedSticker.has_value()))
            {
                skin.stickers[slot] = *g_copiedSticker;
                EnsureStickerSlotHasInitialOffset(skin, slot);
                skin.enabled = true;
                SkinChanger::ForceUpdateOnce();
            }

            ImGui::Separator();
            if (VUI::MenuItem("Remove sticker", nullptr, false, hasSticker))
            {
                skin.stickers[slot] = Config::skin_sticker_t{};
                skin.enabled = true;
                SkinChanger::ForceUpdateOnce();
            }
            ImGui::EndPopup();
        }

        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(4);
    }

    void RenderEvoGunPreview(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        if (EnsureStickerSlotHasInitialOffset(skin, static_cast<int>(skin.stickers.size()) - 1))
        {
            skin.enabled = true;
            SkinChanger::ForceUpdateOnce();
        }

        if (g_lastStickerDefinitionIndex != item.definitionIndex)
        {
            g_lastStickerDefinitionIndex = item.definitionIndex;
            g_selectedStickerSlot = 0;
            for (int slot = 0; slot < static_cast<int>(skin.stickers.size()); ++slot)
            {
                if (skin.stickers[slot].enabled && skin.stickers[slot].kit > 0)
                {
                    g_selectedStickerSlot = slot;
                    break;
                }
            }
        }

        g_selectedStickerSlot = std::clamp(g_selectedStickerSlot, 0,
            static_cast<int>(skin.stickers.size()) - 1);
        const PaintKitInfo* kit = Skins::g_ItemSchema.GetPaintKit(skin.paintKit);
        const std::string skinName = kit ? GetPaintKitDisplayName(*kit) : "Default";
        const std::string title = !skin.customName.empty()
            ? "\"" + skin.customName + "\""
            : GetItemDisplayName(item) + " | " + skinName;
        RenderEvoPreviewTitle(title, kit);

        const float availableHeight = ImGui::GetContentRegionAvail().y;
        constexpr float slotWidth = 30.0f;
        constexpr float slotHeight = 26.0f;
        constexpr float slotSpacing = 5.0f;
        const float previewHeight = (std::max)(1.0f,
            availableHeight - slotHeight - slotSpacing - ImGui::GetStyle().ItemSpacing.y);
        const SkinImages::Image* previewImage = skin.paintKit > 0 && kit
            ? SkinImages::GetPaintKitImage(item, *kit, skin.wear) : nullptr;
        if (!previewImage)
            previewImage = SkinImages::GetModelPreview(item);
        if (!previewImage)
            previewImage = SkinImages::GetItemIcon(item);
        const ImVec2 imageMin = ImGui::GetCursorScreenPos();
        const ImVec2 imageMax(imageMin.x + ImGui::GetContentRegionAvail().x,
            imageMin.y + previewHeight);
        DrawCenteredAssetImage(previewImage, imageMin, imageMax, 1.0f, 1.0f);
        ImGui::Dummy(ImVec2(0.0f, previewHeight));

        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + slotSpacing);
        const float rowWidth = slotWidth * static_cast<float>(skin.stickers.size()) +
            slotSpacing * static_cast<float>(skin.stickers.size() - 1);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
            (std::max)(0.0f, (ImGui::GetContentRegionAvail().x - rowWidth) * 0.5f));
        for (int slot = 0; slot < static_cast<int>(skin.stickers.size()); ++slot)
        {
            if (slot > 0)
                ImGui::SameLine(0.0f, slotSpacing);

            ImGui::PushID(slot);
            const ImVec2 buttonMin = ImGui::GetCursorScreenPos();
            const bool hasSticker = skin.stickers[slot].enabled && skin.stickers[slot].kit > 0;
            const bool selected = g_selectedStickerSlot == slot;
            ImGui::InvisibleButton("##StickerSlot", ImVec2(slotWidth, slotHeight));
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                g_selectedStickerSlot = slot;
                OpenStickerBrowser(item.definitionIndex, slot);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                g_selectedStickerSlot = slot;
            RenderStickerSlotContextMenu(skin, slot);

            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 buttonMax = ImGui::GetItemRectMax();
            auto slotColor=ImGui::GetStyleColorVec4(hovered?ImGuiCol_ButtonHovered:ImGuiCol_FrameBg);
            if(selected) slotColor=ImLerp(slotColor,ActiveTheme().colors[ImGuiCol_CheckMark],0.12f);
            VUI::Fill(draw, buttonMin, buttonMax,ImGui::GetColorU32(slotColor));

            const StickerKitInfo* selectedKit = hasSticker
                ? Skins::g_ItemSchema.GetStickerKit(skin.stickers[slot].kit) : nullptr;
            const SkinImages::Image* stickerImage = selectedKit
                ? SkinImages::GetStickerThumbnailImage(*selectedKit) : nullptr;
            if (stickerImage && stickerImage->texture && stickerImage->width > 0 && stickerImage->height > 0)
            {
                const float imageArea = slotHeight - 6.0f;
                const float imageScale = (std::min)(imageArea / static_cast<float>(stickerImage->width),
                    imageArea / static_cast<float>(stickerImage->height));
                const ImVec2 imageSize(std::round(stickerImage->width * imageScale),
                    std::round(stickerImage->height * imageScale));
                const ImVec2 imageMin(std::round(buttonMin.x + (slotWidth - imageSize.x) * 0.5f),
                    std::round(buttonMin.y + (slotHeight - imageSize.y) * 0.5f));
                VUI::Image(draw, reinterpret_cast<ImTextureID>(stickerImage->texture), imageMin,
                    ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y));
            }
            else
            {
                const ImVec2 textSize = ImGui::CalcTextSize("+");
                VUI::PaintText(draw, ImVec2(buttonMin.x + (slotWidth - textSize.x) * 0.5f,
                    buttonMin.y + (slotHeight - textSize.y) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_Text), "+");
            }
            VUI::Rect(draw, buttonMin, buttonMax,
                selected ? ImGui::GetColorU32(ActiveTheme().colors[ImGuiCol_CheckMark]) : VUI::Color(ImGuiCol_Border));
            if (hovered && !ImGui::IsPopupOpen("##StickerSlotActions"))
            {
                if (selectedKit)
                    VUI::SetTooltip("Sticker slot %d - %s", slot + 1,
                        GetStickerDisplayName(*selectedKit).c_str());
                else
                    VUI::SetTooltip("Sticker slot %d", slot + 1);
            }
            ImGui::PopID();
        }

    }

    void RenderEvoSkinBrowser(const ItemDefinitionInfo& item, Config::item_skin_t& skin, bool gloveUpdate = false)
    {
        static std::string search;
        static bool rarestFirst = true;
        const ImVec2 panelMin = ImGui::GetWindowPos();
        const ImVec2 panelSize = ImGui::GetWindowSize();
        ImDrawList* panelDraw = ImGui::GetWindowDrawList();
        VUI::Fill(panelDraw, ImVec2(panelMin.x + 1.0f, panelMin.y + 1.0f),
            ImVec2(panelMin.x + panelSize.x - 1.0f, panelMin.y + 28.0f),
            VUI::Color(ImGuiCol_Border), 7.0f, ImDrawFlags_RoundCornersTop);
        VUI::Fill(panelDraw, ImVec2(panelMin.x + 1.0f, panelMin.y + 27.0f),
            ImVec2(panelMin.x + panelSize.x - 1.0f, panelMin.y + 29.0f),
            ImGui::GetColorU32(ImGuiCol_Separator));
        ImGui::SetCursorScreenPos(ImVec2(panelMin.x + 8.0f, panelMin.y + 5.0f));
        ImGui::PushID("EvoFinishSearch");
        const float sortWidth = ImGui::CalcTextSize("sort").x + 10.0f;
        ImGui::SetNextItemWidth((std::min)(160.0f, panelSize.x - 16.0f - 5.0f - sortWidth));
        VUI::InputTextWithHint("##Search", "Search...", &search);
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::SetCursorScreenPos(ImVec2(panelMin.x + panelSize.x - 8.0f - sortWidth, panelMin.y + 5.0f));
        if (VUI::Button("sort##FinishSort", ImVec2(sortWidth, 22.0f)))
            rarestFirst = !rarestFirst;
        if (ImGui::IsItemHovered())
            VUI::SetTooltip("Sort: %s", rarestFirst ? "rarest first" : "name A-Z");
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(panelMin.x + 8.0f, panelMin.y + 39.0f));
        const std::vector<PaintKitInfo>* kits = Skins::g_ItemSchema.GetPaintKitsForItem(item.definitionIndex);
        if (!kits)
        {
            VUI::TextDisabled("No compatible finishes found.");
            return;
        }
        std::vector<const PaintKitInfo*> filtered;
        filtered.reserve(kits->size());
        for (const PaintKitInfo& kit : *kits)
            if (MatchesSearch(search, GetPaintKitDisplayName(kit)) || MatchesSearch(search, kit.name) || MatchesSearch(search, kit.descriptionTag))
                filtered.emplace_back(&kit);
        if (filtered.empty())
        {
            VUI::TextDisabled("No finishes match the search.");
            return;
        }

        // default finish stays pinned first; everything else sorts flat so
        // rarity mode is a true global rarity order instead of per-collection.
        const PaintKitInfo* defaultKit = nullptr;
        std::vector<const PaintKitInfo*> orderable;
        orderable.reserve(filtered.size());
        for (const PaintKitInfo* kit : filtered)
        {
            if (kit->id == 0)
            {
                defaultKit = kit;
                continue;
            }
            orderable.push_back(kit);
        }

        const bool sortByRarity = rarestFirst;
        const auto finishLess = [sortByRarity](const PaintKitInfo* a, const PaintKitInfo* b)
        {
            if (sortByRarity)
            {
                if (a->caseTier != b->caseTier)
                    return a->caseTier > b->caseTier;
                if (a->rarity != b->rarity)
                    return a->rarity > b->rarity;
            }
            return DisplayNameLess(GetPaintKitDisplayName(*a), GetPaintKitDisplayName(*b));
        };
        std::sort(orderable.begin(), orderable.end(), finishLess);

        // scrollable list region below the sticky search header. The header
        // above is positioned absolutely, so the chips must live in their own
        // child or wheel scrolling has no visible effect.
        const float listHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::BeginChild("##EvoFinishList", ImVec2(0.0f, listHeight), false, ImGuiWindowFlags_NoScrollbar);

        const float panelWidth = ImGui::GetContentRegionAvail().x;
        const float right = ImGui::GetCursorScreenPos().x + panelWidth;
        const auto drawKit = [&](const PaintKitInfo* kit)
        {
            const std::string name = GetPaintKitDisplayName(*kit);
            const std::string visibleName = TruncateCardText(name, panelWidth - 15.0f);
            ImFont* font = g_FontContentBold ? g_FontContentBold : ImGui::GetFont();
            const float fontSize = ImGui::GetFontSize();
            const float width = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, visibleName.c_str()).x + 13.0f;
            if (ImGui::GetCursorScreenPos().x + width > right && ImGui::GetCursorPosX() > ImGui::GetStyle().WindowPadding.x + 1.0f)
                ImGui::NewLine();
            ImGui::PushID(kit->id);
            ImGui::InvisibleButton("##finish", ImVec2(width, 22.0f));
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = skin.paintKit == kit->id;
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            VUI::Fill(draw, min, max, selected ? VUI::Color(ImGuiCol_Border) :
                hovered ? VUI::Color(ImGuiCol_ButtonHovered) : VUI::Color(ImGuiCol_ChildBg), 2.0f);
            VUI::Line(draw, ImVec2(min.x + 1.0f, min.y + 0.5f),
                ImVec2(max.x - 1.0f, min.y + 0.5f), VUI::Color(ImGuiCol_Border), 1.0f);
            VUI::PaintText(draw, font, fontSize, ImVec2(min.x + 6.0f, min.y + 3.0f),
                VUI::Color(ImGuiCol_Text), visibleName.c_str());
            if (hovered && visibleName != name) VUI::SetTooltip("%s", name.c_str());
            // use the same vivid rarity palette as the preview underline so
            // finish chips stay recognizable in weapon, knife, and glove lists.
            const ImU32 bar = GetPreviewRarityColor(kit);
            VUI::Fill(draw, ImVec2(min.x + 2.0f, max.y - 2.0f), ImVec2(max.x - 2.0f, max.y), bar);
            if (ImGui::IsItemClicked() && skin.paintKit != kit->id)
            {
                skin.paintKit = kit->id;
                if (kit->id != 0)
                    skin.enabled = true;
                if (gloveUpdate) GloveChanger::ForceUpdate();
                else SkinChanger::ForceUpdate();
            }
            ImGui::PopID();
            if (max.x + 9.0f < right)
                ImGui::SameLine(0.0f, 5.0f);
        };
        if (defaultKit)
            drawKit(defaultKit);
        for (const PaintKitInfo* kit : orderable)
            drawKit(kit);
        ImGui::NewLine();
        VUI::EndChild();
        ImGui::PopStyleVar();
    }

    void RenderGuns()
    {
        static std::uint16_t selectedWeapon = 7;
        static std::uint16_t lastActiveWeapon = 0;
        const std::uint16_t activeWeapon = SkinChanger::GetActiveWeaponDefinitionIndex();

        // follow actual weapon switches, but preserve manual browsing between
        // switches. Tracking all active definitions also handles switching
        // through a knife before returning to a previously held gun.
        if (activeWeapon != lastActiveWeapon)
        {
            lastActiveWeapon = activeWeapon;
            const ItemDefinitionInfo* activeItem = Skins::g_ItemSchema.GetItem(activeWeapon);
            if (activeItem && activeItem->isWeapon)
                selectedWeapon = activeWeapon;
        }

        const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(selectedWeapon);
        if (!item || !item->isWeapon)
        {
            item = nullptr;
            for (const ItemDefinitionInfo& candidate : Skins::g_ItemSchema.GetItems())
                if (candidate.isWeapon) { selectedWeapon = candidate.definitionIndex; item = &candidate; break; }
        }
        if (!item)
        {
            VUI::TextDisabled("Weapon data is not available yet.");
            return;
        }

        const float height=(std::max)(1.0f,ImGui::GetContentRegionAvail().y);
        static int browser=0;
        MenuUI::BeginTwoColumnGrid("##guns_columns");
        if(VUI::BeginGroup("browser",ImVec2(0,height))) {
            if(VUI::Button("items")) { browser=0; if(g_stickerBrowser.open) CloseStickerBrowser(); }
            ImGui::SameLine(); if(VUI::Button("finishes")) { browser=1; if(g_stickerBrowser.open) CloseStickerBrowser(); }
            ImGui::SameLine(); if(VUI::Button("stickers")) browser=2;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
            ImGui::BeginChild("##browser_content",ImVec2(0,0),0,ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            if(g_stickerBrowser.open && g_stickerBrowser.weaponDefinition==selectedWeapon) browser=2;
            if(browser==0) RenderEvoWeaponBrowser(selectedWeapon);
            else if(item=Skins::g_ItemSchema.GetItem(selectedWeapon);item) {
                auto& skin=Config::skin_changer.weapons[selectedWeapon];
                if(browser==2) { if(!g_stickerBrowser.open) OpenStickerBrowser(selectedWeapon,g_selectedStickerSlot); RenderStickerBrowser(*item,skin); if(!g_stickerBrowser.open) browser=1; }
                else RenderEvoSkinBrowser(*item,skin);
            }
            VUI::Scrollbar(); VUI::EndChild();
            ImGui::PopStyleVar();
        }
        VUI::EndGroup(); MenuUI::NextGridColumn();
        item=Skins::g_ItemSchema.GetItem(selectedWeapon);
        if(item) {
            auto& skin=Config::skin_changer.weapons[selectedWeapon];
            const ImVec2 columnStart=ImGui::GetCursorScreenPos();
            constexpr float settingsHeight=185,panelGap=8;
            if(MenuUI::BeginSizedCard("##gun_config","item settings",ImVec2(0,settingsHeight))) {
                RenderEvoGunConfig(*item,skin);
                if(VUI::Button("cosmetics...",ImVec2(-FLT_MIN,20))) ImGui::OpenPopup("##optional_cosmetics");
                ImGui::SetNextWindowSizeConstraints(ImVec2(320,0),ImVec2(340,420));
                if(ImGui::BeginPopup("##optional_cosmetics",ImGuiWindowFlags_NoScrollbar)) { RenderEvoOptionalCosmeticControls(*item,skin); VUI::Scrollbar(); ImGui::EndPopup(); }
            }
            MenuUI::EndSizedCard();
            ImGui::SetCursorScreenPos(ImVec2(columnStart.x,columnStart.y+settingsHeight+panelGap));
            if(MenuUI::BeginSizedCard("##gun_preview","preview",ImVec2(0,(std::max)(1.0f,height-settingsHeight-panelGap)))) RenderEvoGunPreview(*item,skin);
            MenuUI::EndSizedCard();
        }
        MenuUI::EndTwoColumnGrid();
    }



    const SkinImages::Image* GetEvoPreviewImage(const ItemDefinitionInfo& item, const Config::item_skin_t& skin)
    {
        // a selected Default finish should show the unpainted item art, never a
        // hard-coded showcase finish (the knife/glove fallback in GetModelPreview).
        if (skin.paintKit == 0)
        {
            if (item.isWeapon || item.isKnife || item.isGlove)
                return SkinImages::GetModelPreview(item);
            return SkinImages::GetItemIcon(item);
        }

        const PaintKitInfo* paintKit = Skins::g_ItemSchema.GetPaintKit(skin.paintKit);
        return paintKit ? SkinImages::GetPaintKitImage(item, *paintKit, skin.wear) : SkinImages::GetItemIcon(item);
    }

    void RenderEvoCompactItemTile(const ItemDefinitionInfo& item, std::uint16_t& selected, float width)
    {
        ImGui::PushID(item.definitionIndex);
        ImGui::InvisibleButton("##item", ImVec2(width, 36.0f));
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        const bool active = selected == item.definitionIndex;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (active)
            VUI::Fill(draw, min, max, ImGui::GetColorU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)), 3.0f);
        if (active || hovered)
            VUI::Rect(draw, min, max,
                active ? ImGui::GetColorU32(ImGuiCol_Separator)
                : ImGui::GetColorU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)), 3.0f);

        const SkinImages::Image* image = SkinImages::GetModelPreview(item);
        if (!image)
            image = SkinImages::GetItemIcon(item);
        if (image && image->texture && image->width && image->height)
        {
            const float scale = (std::min)((width - 10.0f) / image->width, 29.0f / image->height);
            const ImVec2 size(image->width * scale, image->height * scale);
            const ImVec2 imageMin(min.x + (width - size.x) * 0.5f, min.y + (36.0f - size.y) * 0.5f);
            VUI::Image(draw, reinterpret_cast<ImTextureID>(image->texture), imageMin,
                ImVec2(imageMin.x + size.x, imageMin.y + size.y), ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(ActiveTheme().imageTint));
        }
        else
            DrawCenteredIcon(draw, ImGui::GetFont(), 20.0f, ICON_SKINS, min, max,
                ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_TextDisabled));

        if (hovered)
            VUI::SetTooltip("%s", GetItemDisplayName(item).c_str());
        if (ImGui::IsItemClicked())
            selected = item.definitionIndex;
        ImGui::PopID();
    }

    template<typename FilterFn>
    void RenderEvoCompactItemBrowser(std::uint16_t& selected, FilterFn filter)
    {
        std::vector<const ItemDefinitionInfo*> items;
        for (const ItemDefinitionInfo& item : Skins::g_ItemSchema.GetItems())
        {
            if (filter(item) && VUI::MatchesSearch(GetItemDisplayName(item).c_str()))
                items.push_back(&item);
        }
        std::sort(items.begin(), items.end(), [](const ItemDefinitionInfo* a, const ItemDefinitionInfo* b)
        {
            return DisplayNameLess(GetItemDisplayName(*a), GetItemDisplayName(*b));
        });

        const float available = ImGui::GetContentRegionAvail().x;
        const int columns = (std::max)(1, static_cast<int>((available + 5.0f) / 58.0f));
        const float gap = 5.0f;
        const float tileWidth = (available - gap * static_cast<float>(columns - 1)) / columns;
        constexpr float tileHeight = 36.0f;
        constexpr float rowGap = 5.0f;
        constexpr int overscanRows = 2;
        const float rowStride = tileHeight + rowGap;
        const int rowCount = static_cast<int>((items.size() + static_cast<std::size_t>(columns) - 1) /
            static_cast<std::size_t>(columns));
        const ImVec2 base = ImGui::GetCursorPos();
        const float viewportHeight = (std::max)(1.0f,
            ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y * 2.0f);
        const float scrollY = ImGui::GetScrollY();
        const int firstVisibleRow = std::clamp(static_cast<int>(std::floor(scrollY / rowStride)),
            0, (std::max)(0, rowCount - 1));
        const int lastVisibleRow = std::clamp(static_cast<int>(std::floor((scrollY + viewportHeight) / rowStride)),
            firstVisibleRow, (std::max)(0, rowCount - 1));
        const int firstRow = (std::max)(0, firstVisibleRow - overscanRows);
        const int lastRow = (std::min)(rowCount - 1, lastVisibleRow + overscanRows);

        // only request textures for visible tiles and a small scroll buffer.
        // the image cache separately prunes stale textures across long scrolls.
        SkinImages::BeginItemImageFrame();
        for (int row = firstRow; row <= lastRow; ++row)
        {
            for (int column = 0; column < columns; ++column)
            {
                const std::size_t index = static_cast<std::size_t>(row * columns + column);
                if (index >= items.size())
                    break;

                ImGui::SetCursorPos(ImVec2(base.x + static_cast<float>(column) * (tileWidth + gap),
                    base.y + static_cast<float>(row) * rowStride));
                RenderEvoCompactItemTile(*items[index], selected, tileWidth);
            }
        }

        // reserve the full logical height so the parent child can scroll even
        // though rows outside the viewport were not emitted this frame.
        ImGui::SetCursorPos(ImVec2(base.x, base.y + static_cast<float>(rowCount) * rowStride));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        if (items.empty())
            VUI::TextDisabled("No items match the search.");
    }

    void RenderEvoModelConfig(const ItemDefinitionInfo& item, Config::item_skin_t& skin, bool glove)
    {
        const std::string heading = GetItemDisplayName(item);

        if (VUI::Checkbox("Enabled", &skin.enabled))
        {
            if (glove) GloveChanger::ForceUpdate();
            else SkinChanger::ForceUpdate();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (VUI::SliderFloatPercent("wear##model_wear", &skin.wear, 0.0001f, 1.0f))
        {
            skin.enabled = true;
            if (glove) GloveChanger::ForceUpdate();
            else SkinChanger::ForceUpdate();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (MenuUI::SliderIntWithFill("seed##model_seed_slider", &skin.seed, 0, 1000, "%d"))
        {
            skin.enabled = true;
            if (glove) GloveChanger::ForceUpdate();
            else SkinChanger::ForceUpdate();
        }
        VUI::TextUnformatted("Nametag");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (VUI::InputTextWithHint("##model_name", "Enter text...", &skin.customName))
        {
            if (skin.customName.size() > 160) skin.customName.resize(160);
            skin.enabled = true;
            if (glove) GloveChanger::ForceUpdate();
            else SkinChanger::ForceUpdate();
        }
    }

    template<typename FilterFn>
    void RenderEvoModelMode(const char* childPrefix, std::uint16_t& selected,
        std::unordered_map<std::uint16_t, Config::item_skin_t>& configs,
        FilterFn filter, bool glove)
    {
        const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(selected);
        if (!item || !filter(*item))
        {
            selected = 0;
            for (const ItemDefinitionInfo& candidate : Skins::g_ItemSchema.GetItems())
            {
                if (filter(candidate)) { selected = candidate.definitionIndex; break; }
            }
            item = Skins::g_ItemSchema.GetItem(selected);
        }
        if (!item)
        {
            VUI::TextDisabled("Item data is not available yet.");
            return;
        }

        const float height=(std::max)(1.0f,ImGui::GetContentRegionAvail().y);
        static int browser=0;
        MenuUI::BeginTwoColumnGrid(childPrefix);
        if(VUI::BeginGroup("browser",ImVec2(0,height))) {
            if(VUI::Button("items")) { browser=0; if(g_stickerBrowser.open) CloseStickerBrowser(); } ImGui::SameLine(); if(VUI::Button("finishes")) { browser=1; if(g_stickerBrowser.open) CloseStickerBrowser(); }
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
            ImGui::BeginChild("##model_list",ImVec2(0,0),0,ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            if(browser==0) RenderEvoCompactItemBrowser(selected,filter);
            else if(item=Skins::g_ItemSchema.GetItem(selected);item) RenderEvoSkinBrowser(*item,configs[selected],glove);
            VUI::Scrollbar(); VUI::EndChild();
            ImGui::PopStyleVar();
        }
        VUI::EndGroup(); MenuUI::NextGridColumn();
        item=Skins::g_ItemSchema.GetItem(selected);
        if(item) {
            auto& skin=configs[selected];
            const ImVec2 columnStart=ImGui::GetCursorScreenPos();
            constexpr float settingsHeight=164,panelGap=8;
            if(MenuUI::BeginSizedCard("##model_config","item settings",ImVec2(0,settingsHeight))) RenderEvoModelConfig(*item,skin,glove);
            MenuUI::EndSizedCard();
            ImGui::SetCursorScreenPos(ImVec2(columnStart.x,columnStart.y+settingsHeight+panelGap));
            if(MenuUI::BeginSizedCard("##model_preview","preview",ImVec2(0,(std::max)(1.0f,height-settingsHeight-panelGap)))) {
                const PaintKitInfo* kit=Skins::g_ItemSchema.GetPaintKit(skin.paintKit);
                const std::string skinName=kit?GetPaintKitDisplayName(*kit):"default";
                const std::string title=!skin.customName.empty()?skin.customName:GetItemDisplayName(*item)+" | "+skinName;
                RenderEvoPreviewTitle(title,kit);
                const ImVec2 a=ImGui::GetCursorScreenPos(),avail=ImGui::GetContentRegionAvail();
                DrawCenteredAssetImage(GetEvoPreviewImage(*item,skin),a,ImVec2(a.x+avail.x,a.y+avail.y),1.0f,1.0f);
                ImGui::Dummy(avail);
            }
            MenuUI::EndSizedCard();
        }
        MenuUI::EndTwoColumnGrid();
    }

    void RenderKnives()
    {
        static std::uint16_t selected = 0;
        RenderEvoModelMode("##EvoKnifeColumns", selected,
            Config::skin_changer.knives,
            [](const ItemDefinitionInfo& item) { return item.isKnife && item.definitionIndex >= 500; }, false);
        if (selected != 0 && Config::skin_changer.knifeDefinition != selected)
        {
            Config::skin_changer.knifeDefinition = selected;
            SkinChanger::ForceUpdate();
        }
    }

    void RenderGloves()
    {
        static std::uint16_t selected = 0;
        RenderEvoModelMode("##EvoGloveColumns", selected,
            Config::skin_changer.gloves,
            [](const ItemDefinitionInfo& item)
            {
                return item.isGlove && item.definitionIndex != 5028 && item.definitionIndex != 5029;
            }, true);
        if (selected != 0 && Config::skin_changer.gloveDefinition != selected)
        {
            Config::skin_changer.gloveDefinition = selected;
            GloveChanger::ForceUpdate();
        }
    }

    void RenderAgents()
    {
        static int selectedTeam = 0;
        static std::uint16_t lastSelected = 0;


        std::uint16_t& selected = Config::skin_changer.agentDefinition;
        if (selected != lastSelected)
        {
            lastSelected = selected;
            SkinChanger::ForceAgentUpdate();
        }
        int teamForFilter = selectedTeam;
        const float height = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);
        MenuUI::BeginTwoColumnGrid("##EvoAgentColumns");
        if (VUI::BeginGroup("browser",ImVec2(0,height))) {
            if(VUI::Tab("terrorists",selectedTeam==0,100)) selectedTeam=0;
            ImGui::SameLine(0,4);
            if(VUI::Tab("counter-terrorists",selectedTeam==1,147)) selectedTeam=1;
            teamForFilter=selectedTeam;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
            ImGui::BeginChild("##agent_list",ImVec2(0,0),0,ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            RenderEvoCompactItemBrowser(selected,[teamForFilter](const ItemDefinitionInfo& item) {
                return item.isAgent && item.hasUsableAgentModel &&
                    !SkinChanger::IsAgentDefinitionRejected(item.definitionIndex) &&
                    (teamForFilter==0 ? item.isTerroristAgent : item.isCounterTerroristAgent);
            });
            VUI::EndChild(); ImGui::PopStyleVar();
        }
        VUI::EndGroup(); MenuUI::NextGridColumn();
        const ImVec2 columnStart=ImGui::GetCursorScreenPos();
        const float previewHeight=(std::max)(1.0f,height-80);
        const ItemDefinitionInfo* item=selected?Skins::g_ItemSchema.GetItem(selected):nullptr;
        if(MenuUI::BeginSizedCard("##agent_preview","preview",ImVec2(0,previewHeight))) {
            RenderEvoPreviewTitle(item?GetItemDisplayName(*item):"default agent",nullptr);
            if(item && item->isAgent && item->hasUsableAgentModel &&
                !SkinChanger::IsAgentDefinitionRejected(item->definitionIndex)) {
                const auto request=ModelPreview::MakeAgentRequest(item->definitionIndex);
                ModelPreviewWidget::UpdateRequest(request);
                ModelPreviewWidget::Render(request,0,ImGui::GetContentRegionAvail().y);
            } else {
                VUI::TextDisabled("default team model");
            }
        }
        MenuUI::EndSizedCard();
        ImGui::SetCursorScreenPos(ImVec2(columnStart.x,columnStart.y+previewHeight+8));
        if(MenuUI::BeginSizedCard("##agent_options","agent",ImVec2(0,72))) {
            if(VUI::Button("use default",ImVec2(-FLT_MIN,20)) && selected!=0) {
                selected=0; SkinChanger::ForceAgentUpdate();
            }
            VUI::TextDisabled("team: %s",selectedTeam==0?"terrorist":"counter-terrorist");
        }
        MenuUI::EndSizedCard(); MenuUI::EndTwoColumnGrid();
    }

}

void SetSkinCategory(int category)
{
    g_selectedSkinTab = std::clamp(category, 0, 3);
}

int GetSkinCategory()
{
    return g_selectedSkinTab;
}

void RenderSkinChangerMenu()
{
    int& selectedTab = g_selectedSkinTab;

    if (selectedTab != 0 && g_stickerBrowser.open) CloseStickerBrowser();

    switch (selectedTab)
    {
    case 0:
        RenderGuns();
        break;

    case 1:
        RenderKnives();
        break;

    case 2:
        RenderGloves();
        break;

    case 3:
        RenderAgents();
        break;

    default:
        selectedTab = 0;
        break;
    }

    // commit expensive live cosmetic updates after continuous UI edits finish.
    SkinChanger::SetInteractiveEditActive(ImGui::IsAnyItemActive());

    // the former global checkbox is now derived from per-item Enabled controls
    // (and the selected agent). This preserves the runtime master gate without
    // exposing a second, global switch in the menu.
    SyncSkinChangerMasterState();



}
