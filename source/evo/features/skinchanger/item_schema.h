#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../interfaces/CEconItemSystem/CEconItemSystem.h"

struct ItemDefinitionInfo
{
    std::uint16_t definitionIndex = 0;

    std::string baseName;
    std::string typeName;

    std::string modelName;
    std::string schemaModelName;
    std::string simpleWeaponName;
    std::string weaponName;
    std::string itemName;
    std::string displayName;

    bool isWeapon = false;
    bool isKnife = false;
    bool isGlove = false;
    bool isAgent = false;
    bool hasUsableAgentModel = false;
    bool isTerroristAgent = false;
    bool isCounterTerroristAgent = false;
};

struct PaintKitInfo
{
    int id = 0;
    int rarity = 0;
    int caseOrder = 0;
    int caseTier = 0;

    std::string name;
    std::string descriptionTag;
    std::string displayName;
    std::string collectionName;

    bool usesOldModel = false;
};

struct StickerKitInfo
{
    int id = 0;

    std::string name;
    std::string itemName;
    std::string displayName;
    std::string material;
    std::string sortName;
    std::string searchText;
};

class ItemSchema
{
public:
    bool Initialize();
    void Reset();

    [[nodiscard]] bool IsInitialized() const
    {
        return m_initialized;
    }

    [[nodiscard]] const std::vector<ItemDefinitionInfo>& GetItems() const
    {
        return m_items;
    }

    [[nodiscard]] const std::vector<PaintKitInfo>& GetPaintKits() const
    {
        return m_paintKits;
    }

    [[nodiscard]] const std::vector<StickerKitInfo>& GetStickerKits() const
    {
        return m_stickerKits;
    }

    [[nodiscard]] const ItemDefinitionInfo* GetItem(std::uint16_t definitionIndex) const;
    [[nodiscard]] const PaintKitInfo* GetPaintKit(int paintKitId) const;
    [[nodiscard]] const StickerKitInfo* GetStickerKit(int stickerKitId) const;
    [[nodiscard]] const std::vector<PaintKitInfo>* GetPaintKitsForItem(std::uint16_t definitionIndex);

private:
    bool BuildItemList();
    bool BuildPaintKitList();
    bool BuildPaintKitListFromItemsGame();
    void BuildPaintKitCollectionList();
    void BuildStickerKitList();
    bool BuildCompatiblePaintKitList(std::uint16_t definitionIndex);

    [[nodiscard]] bool IsPaintKitForItem(const char* itemName, const char* paintKitName) const;
    void WriteItemsDiag();

private:
    bool m_initialized = false;

    CSource2Client* m_source2Client = nullptr;
    CEconItemSystem* m_itemSystem = nullptr;
    CEconItemSchema* m_schema = nullptr;

    std::vector<ItemDefinitionInfo> m_items;
    std::vector<PaintKitInfo> m_paintKits;
    std::vector<StickerKitInfo> m_stickerKits;

    std::unordered_map<std::uint16_t, std::vector<PaintKitInfo>> m_itemPaintKits;
};

namespace Skins
{
    inline ItemSchema g_ItemSchema;
}
