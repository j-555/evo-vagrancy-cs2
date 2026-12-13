#pragma once

#include <D3D11.h>
#include <vector>

#include "../../../features/skinchanger/item_schema.h"

namespace SkinImages
{
    struct Image
    {
        ID3D11ShaderResourceView* texture = nullptr;
        unsigned int width = 0;
        unsigned int height = 0;

        [[nodiscard]] explicit operator bool() const
        {
            return texture != nullptr;
        }
    };

    bool Initialize(ID3D11Device* device);
    void Shutdown();

    // advance the browser image-cache frame and prune old textures if needed.
    // call before drawing compact item tiles.
    void BeginItemImageFrame();

    const Image* GetItemIcon(const ItemDefinitionInfo& item);
    const Image* GetPaintKitImage(const ItemDefinitionInfo& item, const PaintKitInfo& paintKit, float wear = 0.0f);
    const Image* GetModelPreview(const ItemDefinitionInfo& item);

    void UpdateStickerCache(
        const std::vector<const StickerKitInfo*>& stickers,
        const std::vector<const StickerKitInfo*>& pinnedStickers = {});
    void ClearStickerCache();
    const Image* GetStickerImage(const StickerKitInfo& sticker);
    const Image* GetStickerThumbnailImage(const StickerKitInfo& sticker);

}
