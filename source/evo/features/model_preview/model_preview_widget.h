#pragma once

#include "model_preview.h"

namespace ModelPreviewWidget
{
    struct StickerPlacementEditor
    {
        int slot = 0;
        float* offsetX = nullptr;
        float* offsetY = nullptr;
    };

    // draws the currently published frame. maxWidth/maxHeight <= 0 means unbounded
    // on that axis. Returns true when a sticker placement drag was committed.
    bool Render(const ModelPreview::Request& request, float maxWidth = 0.0f, float maxHeight = 0.0f,
        StickerPlacementEditor* stickerEditor = nullptr, bool allowStaticFallback = true,
        bool showControls = true, bool preferStaticWeapon = false);

    // submit only after the caller's controls have produced their final state.
    void UpdateRequest(const ModelPreview::Request& request, bool committedStickerDrag = false);
}
