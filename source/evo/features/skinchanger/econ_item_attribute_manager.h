#pragma once

#include <array>
#include <cstddef>

class C_EconItemView;
class CAttributeList;

namespace EconItemAttributeManager
{
    constexpr std::size_t STICKER_SLOT_COUNT = 5;

    struct StickerData
    {
        bool enabled = false;
        int kit = 0;

        float wear = 0.0f;
        float scale = 1.0f;
        float rotation = 0.0f;

        float offsetX = 0.0f;
        float offsetY = 0.0f;
    };

    struct KeychainData
    {
        bool enabled = false;
        int id = 0;
        int seed = 0;

        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float offsetZ = 0.0f;
    };

    using StickerArray = std::array<StickerData, STICKER_SLOT_COUNT>;

    void Create(C_EconItemView* item, int paintKit, float wear, int seed, int statTrak = -1, int statTrakScoreType = 0, const StickerArray* stickers = nullptr, const KeychainData* keychain = nullptr);
    bool SetAttributeValueByName(C_EconItemView* item, const char* name, float value);
    bool SetAttributeListValueByName(CAttributeList* attributes, const char* name, float value);
    void Remove(C_EconItemView* item);
    void RemoveNetworked(C_EconItemView* item);

    // replaces only sticker-related attributes on an existing item while preserving
    // paint, StatTrak, keychain and any other attributes already populated by the game.
    bool SyncStickers(C_EconItemView* item, const StickerArray& stickers);

    // updates the existing raw keychain-ID attribute without reallocating the list.
    bool SetKeychainId(C_EconItemView* item, int id);
}
