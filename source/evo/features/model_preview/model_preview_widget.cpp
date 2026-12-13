#include "model_preview_widget.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include "../../menu/shared/widgets.h"
#include <imgui_internal.h>

#include "../../menu/skinchanger/images/skin_images.h"
#include "../skinchanger/item_schema.h"
#include "../skinchanger/sticker_placement.h"

namespace ModelPreviewWidget
{
    namespace
    {
        bool RenderStaticWeapon(const ModelPreview::Request& request, float maxWidth, float maxHeight,
            StickerPlacementEditor* stickerEditor)
        {
            const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(request.definitionIndex);
            const SkinImages::Image* image = nullptr;
            if (item)
            {
                if (request.paintKit > 0)
                {
                    if (const PaintKitInfo* paintKit = Skins::g_ItemSchema.GetPaintKit(request.paintKit))
                        image = SkinImages::GetPaintKitImage(*item, *paintKit, request.wear);
                }
                if (!image)
                    image = SkinImages::GetModelPreview(*item);
                if (!image)
                    image = SkinImages::GetItemIcon(*item);
            }

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const float width = (std::max)(1.0f, maxWidth > 0.0f ? (std::min)(maxWidth, available.x) : available.x);
            const float height = (std::max)(1.0f, maxHeight > 0.0f ? (std::min)(maxHeight, available.y) : available.y);
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus;

            ImGui::PushID(static_cast<int>(request.definitionIndex));
            ImGui::PushID("static weapon preview");
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            const bool visible = ImGui::BeginChild("##StaticWeapon", ImVec2(width, height), ImGuiChildFlags_None, flags);
            bool committed = false;
            if (visible)
            {
                const ImVec2 viewportMin = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("##WeaponInteraction", ImVec2(width, height), ImGuiButtonFlags_MouseButtonLeft);

                if (image && image->texture && image->width && image->height)
                {
                    const float scale = (std::min)(width / static_cast<float>(image->width),
                        height / static_cast<float>(image->height));
                    const ImVec2 imageSize(image->width * scale, image->height * scale);
                    const ImVec2 imageMin(viewportMin.x + (width - imageSize.x) * 0.5f,
                        viewportMin.y + (height - imageSize.y) * 0.5f);
                    const ImVec2 imageMax(imageMin.x + imageSize.x, imageMin.y + imageSize.y);
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    VUI::Image(draw,reinterpret_cast<ImTextureID>(image->texture), imageMin, imageMax);

                    constexpr std::array<ImVec2, 5> anchors = {{
                        {0.37f, 0.52f}, {0.45f, 0.52f}, {0.53f, 0.52f},
                        {0.61f, 0.52f}, {0.69f, 0.52f}
                    }};
                    const bool canPlace = stickerEditor && stickerEditor->offsetX && stickerEditor->offsetY &&
                        stickerEditor->slot >= 0 && stickerEditor->slot < static_cast<int>(request.stickers.size()) &&
                        request.stickers[stickerEditor->slot].enabled && request.stickers[stickerEditor->slot].kit > 0;
                    const int selectedSlot = canPlace ? stickerEditor->slot : -1;
                    static std::uint32_t dragIdentity = 0;
                    static int dragSlot = -1;
                    static bool dragging = false;
                    static ImVec2 grabOffset{};
                    static StickerPlacement::Vec2 candidate{};
                    const std::uint32_t identity = request.definitionIndex;
                    if (identity != dragIdentity || selectedSlot != dragSlot)
                    {
                        dragIdentity = identity;
                        dragSlot = selectedSlot;
                        dragging = false;
                    }

                    const auto stickerCenter = [&](int slot, float offsetX, float offsetY)
                    {
                        return ImVec2(imageMin.x + (anchors[slot].x + offsetX) * imageSize.x,
                            imageMin.y + (anchors[slot].y - offsetY) * imageSize.y);
                    };

                    const ImVec2 mouse = ImGui::GetIO().MousePos;
                    if (canPlace && ImGui::IsItemClicked(ImGuiMouseButton_Left) &&
                        mouse.x >= imageMin.x && mouse.x <= imageMax.x &&
                        mouse.y >= imageMin.y && mouse.y <= imageMax.y)
                    {
                        dragging = true;
                        const ImVec2 center = stickerCenter(selectedSlot,
                            *stickerEditor->offsetX, *stickerEditor->offsetY);
                        const float stickerSize = (std::clamp)(imageSize.x * 0.085f, 18.0f, 42.0f);
                        const bool grabbedSticker = std::abs(mouse.x - center.x) <= stickerSize &&
                            std::abs(mouse.y - center.y) <= stickerSize;
                        grabOffset = grabbedSticker ? ImVec2(mouse.x - center.x, mouse.y - center.y) : ImVec2(0.0f, 0.0f);
                    }

                    if (dragging && canPlace)
                    {
                        const float u = (mouse.x - grabOffset.x - imageMin.x) / imageSize.x;
                        const float v = (mouse.y - grabOffset.y - imageMin.y) / imageSize.y;
                        candidate = StickerPlacement::ClampOffsets(
                            u - anchors[selectedSlot].x,
                            anchors[selectedSlot].y - v);
                        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        {
                            committed = candidate.x != *stickerEditor->offsetX ||
                                candidate.y != *stickerEditor->offsetY;
                            *stickerEditor->offsetX = candidate.x;
                            *stickerEditor->offsetY = candidate.y;
                            dragging = false;
                        }
                    }

                    draw->PushClipRect(imageMin, imageMax, true);
                    for (int slot = 0; slot < static_cast<int>(request.stickers.size()); ++slot)
                    {
                        const ModelPreview::Sticker& sticker = request.stickers[slot];
                        if (!sticker.enabled || sticker.kit <= 0)
                            continue;
                        const StickerKitInfo* kit = Skins::g_ItemSchema.GetStickerKit(sticker.kit);
                        const SkinImages::Image* stickerImage = kit ? SkinImages::GetStickerImage(*kit) : nullptr;
                        if (!stickerImage || !stickerImage->texture)
                            continue;

                        const bool moving = (dragging || committed) && slot == selectedSlot;
                        const ImVec2 center = stickerCenter(slot,
                            moving ? candidate.x : sticker.offsetX,
                            moving ? candidate.y : sticker.offsetY);
                        const float stickerSize = (std::clamp)(imageSize.x * 0.085f, 18.0f, 42.0f) *
                            (std::clamp)(sticker.scale, 0.5f, 2.0f);
                        const float half = stickerSize * 0.5f;
                        const float radians = sticker.rotation * (3.14159265f / 180.0f);
                        const float cosine = std::cos(radians);
                        const float sine = std::sin(radians);
                        const auto corner = [&](float x, float y)
                        {
                            return ImVec2(center.x + x * cosine - y * sine,
                                center.y + x * sine + y * cosine);
                        };
                        draw->AddImageQuad(reinterpret_cast<ImTextureID>(stickerImage->texture),
                            corner(-half, -half), corner(half, -half),
                            corner(half, half), corner(-half, half));
                    }
                    draw->PopClipRect();
                }
                else
                {
                    ImGui::Dummy(ImVec2(1.0f, 1.0f));
                }
            }
            VUI::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopID();
            ImGui::PopID();
            return committed;
        }
    }

    void UpdateRequest(const ModelPreview::Request& request, bool committedStickerDrag)
    {
        static bool hasSubmittedIdentity = false;
        static ModelPreview::Presentation lastSubmittedPresentation = ModelPreview::Presentation::Weapon;
        static std::uint16_t lastSubmittedDefinitionIndex = 0;

        const bool identityChanged =
            !hasSubmittedIdentity ||
            request.presentation != lastSubmittedPresentation ||
            request.definitionIndex != lastSubmittedDefinitionIndex;

        // while editing sliders/text fields, keep the existing preview alive instead of
        // rebuilding it for every intermediate value. Identity changes are different:
        // submit them immediately even if the click that selected a new model/tab is
        // still the active ImGui item, otherwise a previous presentation can remain
        // visible for one extra frame.
        if (!identityChanged && !committedStickerDrag && ImGui::IsAnyItemActive())
        {
            ModelPreview::KeepAlive();
            return;
        }

        ModelPreview::Submit(request);
        hasSubmittedIdentity = true;
        lastSubmittedPresentation = request.presentation;
        lastSubmittedDefinitionIndex = request.definitionIndex;
    }

    bool Render(const ModelPreview::Request& request, float maxWidth, float maxHeight,
        StickerPlacementEditor* stickerEditor, bool allowStaticFallback,
        bool showControls, bool preferStaticWeapon)
    {
        static std::uint32_t lastIdentity = 0;
        static float rotationX = 0.0f;
        static float rotationY = 0.0f;
        static float zoom = 1.0f;
        static float viewCenterU = 0.5f;
        static float viewCenterV = 0.5f;
        static bool rotating = false;
        static bool panning = false;
        static bool placingSticker = false;
        static int placingSlot = -1;
        static ImVec2 placementStartMouse{};
        static ImVec2 placementVisibleSpan{};
        static StickerPlacement::Vec2 placementStartOffset{};
        static StickerPlacement::Vec2 placementCandidate{};

        const bool placementEnabled = request.presentation == ModelPreview::Presentation::Weapon &&
            stickerEditor && stickerEditor->offsetX && stickerEditor->offsetY &&
            stickerEditor->slot >= 0 && stickerEditor->slot < static_cast<int>(request.stickers.size());
        bool placementCommitted = false;

        // player previews now use MapPlayerPreviewPanel with the native loadout camera,
        // so both weapon and player presentations start from neutral rotation.
        constexpr float kDefaultPitch = 0.0f;
        const float defaultRotationY = kDefaultPitch;

        const std::uint32_t identity =
            (static_cast<std::uint32_t>(request.presentation) << 16) |
            static_cast<std::uint32_t>(request.definitionIndex);

        if (lastIdentity != identity)
        {
            lastIdentity = identity;
            rotationX = 0.0f;
            rotationY = defaultRotationY;
            zoom = 1.0f;
            viewCenterU = 0.5f;
            viewCenterV = 0.5f;
            rotating = false;
            panning = false;
            placingSticker = false;
            ModelPreview::SetRotation(rotationX, rotationY);
        }

        if (!placementEnabled || (placingSticker && placingSlot != stickerEditor->slot))
            placingSticker = false;

        const ModelPreview::Frame frame = preferStaticWeapon ? ModelPreview::Frame{} : ModelPreview::GetFrame();

        if (!frame.valid)
        {
            placingSticker = false;

            if (request.presentation == ModelPreview::Presentation::Weapon &&
                (allowStaticFallback || preferStaticWeapon))
                return RenderStaticWeapon(request, maxWidth, maxHeight, stickerEditor);

            if (request.presentation == ModelPreview::Presentation::Player &&
                ModelPreview::GetStatus() == ModelPreview::Status::AgentModelMismatch)
            {
                const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(request.definitionIndex);
                const SkinImages::Image* image = item ? SkinImages::GetModelPreview(*item) : nullptr;
                if (!image && item)
                    image = SkinImages::GetItemIcon(*item);
                const ImVec2 available = ImGui::GetContentRegionAvail();
                const float width = std::max(1.0f, maxWidth > 0.0f ? std::min(maxWidth, available.x) : available.x);
                const float height = std::max(1.0f, maxHeight > 0.0f ? std::min(maxHeight, available.y) : available.y);
                if (image && image->texture && image->width && image->height)
                {
                    const float scale = std::min(width / static_cast<float>(image->width),
                        height / static_cast<float>(image->height));
                    const ImVec2 size(image->width * scale, image->height * scale);
                    const ImVec2 origin = ImGui::GetCursorScreenPos();
                    VUI::Image(ImGui::GetWindowDrawList(),reinterpret_cast<ImTextureID>(image->texture),
                        ImVec2(origin.x + (width - size.x) * 0.5f, origin.y + (height - size.y) * 0.5f),
                        ImVec2(origin.x + (width + size.x) * 0.5f, origin.y + (height + size.y) * 0.5f));
                }
                ImGui::Dummy(ImVec2(width, height));
                return false;
            }

            // player panels warm in the background; keep the viewport visually
            // empty until their live composition is ready.
            ImGui::Dummy(ImGui::GetContentRegionAvail());
            return false;
        }

        const ImVec2 contentAvailable = ImGui::GetContentRegionAvail();
        float viewportWidth = maxWidth > 0.0f ? std::min(maxWidth, contentAvailable.x) : contentAvailable.x;
        float viewportHeight = maxHeight > 0.0f ? std::min(maxHeight, contentAvailable.y) : 0.0f;

        viewportWidth = std::max(viewportWidth, 1.0f);

        const float sourceAspect = static_cast<float>(frame.width) / static_cast<float>(frame.height);

        if (viewportHeight <= 0.0f)
            viewportHeight = viewportWidth / sourceAspect;

        viewportHeight = std::max(viewportHeight, 1.0f);

        // fill the entire preview widget while preserving the source texture's aspect
        // ratio. We crop unused background in UV space instead of drawing a smaller
        // 4:3 rectangle inside the card, so zoom/pan can use the whole visible panel.
        const float viewportAspect = viewportWidth / viewportHeight;
        float baseVisibleU = 1.0f;
        float baseVisibleV = 1.0f;

        if (viewportAspect > sourceAspect)
            baseVisibleV = sourceAspect / viewportAspect;
        else if (viewportAspect < sourceAspect)
            baseVisibleU = viewportAspect / sourceAspect;

        ImGuiIO& io = ImGui::GetIO();
        ImGui::PushID(static_cast<int>(request.presentation));
        ImGui::PushID(static_cast<int>(request.definitionIndex));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, ImGui::GetStyle().ChildBorderSize);

        const ImGuiWindowFlags viewportWindowFlags = ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus;

        const bool viewportVisible = ImGui::BeginChild("##ModelPreviewViewport", ImVec2(viewportWidth, viewportHeight), ImGuiChildFlags_None, viewportWindowFlags);

        if (viewportVisible)
        {
            const ImVec2 imageMin = ImGui::GetCursorScreenPos();
            const ImVec2 imageMax(imageMin.x + viewportWidth, imageMin.y + viewportHeight);

            ImGui::InvisibleButton("##ModelPreviewInteraction", ImVec2(viewportWidth, viewportHeight),
                ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);

            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();

            // claim the wheel while this interaction surface is hovered. Directly
            // zeroing io.MouseWheel after handling it is too late to reliably stop a
            // scrollable ancestor from also consuming wheel-down on modern ImGui.
            // input ownership prevents both wheel directions from leaking upward.
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY, 0);

            const auto getVisibleSize = [&]()
            {
                return ImVec2(baseVisibleU / zoom, baseVisibleV / zoom);
            };

            const auto clampViewCenter = [&]()
            {
                const ImVec2 visible = getVisibleSize();
                const float halfU = visible.x * 0.5f;
                const float halfV = visible.y * 0.5f;
                viewCenterU = std::clamp(viewCenterU, halfU, 1.0f - halfU);
                viewCenterV = std::clamp(viewCenterV, halfV, 1.0f - halfV);
            };

            clampViewCenter();

            if (hovered && io.MouseWheel != 0.0f)
            {
                const ImVec2 oldVisible = getVisibleSize();
                const float mouseNormX = std::clamp((io.MousePos.x - imageMin.x) / viewportWidth, 0.0f, 1.0f);
                const float mouseNormY = std::clamp((io.MousePos.y - imageMin.y) / viewportHeight, 0.0f, 1.0f);
                const float oldMinU = viewCenterU - oldVisible.x * 0.5f;
                const float oldMinV = viewCenterV - oldVisible.y * 0.5f;
                const float anchorU = oldMinU + mouseNormX * oldVisible.x;
                const float anchorV = oldMinV + mouseNormY * oldVisible.y;

                zoom *= std::pow(1.15f, io.MouseWheel);
                zoom = std::clamp(zoom, 1.0f, 3.0f);

                const ImVec2 newVisible = getVisibleSize();
                viewCenterU = anchorU - (mouseNormX - 0.5f) * newVisible.x;
                viewCenterV = anchorV - (mouseNormY - 0.5f) * newVisible.y;
                clampViewCenter();

                // keep the wheel exclusively owned by the preview this frame as well.
                io.MouseWheel = 0.0f;
            }

            const bool shiftHeld = io.KeyShift;

            if (placementEnabled && !shiftHeld && ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                placingSticker = true;
                placingSlot = stickerEditor->slot;
                placementStartMouse = io.MousePos;
                placementVisibleSpan = getVisibleSize();
                placementStartOffset = StickerPlacement::ClampOffsets(*stickerEditor->offsetX, *stickerEditor->offsetY);
                placementCandidate = placementStartOffset;
                rotating = false;
                panning = false;
            }
            else if (ImGui::IsItemClicked(ImGuiMouseButton_Middle))
            {
                panning = true;
                rotating = false;
            }
            else if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                rotating = true;
                panning = false;
            }

            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                rotating = false;

            if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle))
                panning = false;

            if (placingSticker)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                {
                    placingSticker = false;
                }
                else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    // the visible image is cropped and zoomed in texture space. Use its
                    // current visible span so zooming gives finer placement control.
                    placementCandidate = StickerPlacement::ClampOffsets(
                        placementStartOffset.x +
                            (io.MousePos.x - placementStartMouse.x) * placementVisibleSpan.x / viewportWidth,
                        placementStartOffset.y -
                            (io.MousePos.y - placementStartMouse.y) * placementVisibleSpan.y / viewportHeight);
                }
                else
                {
                    const bool changed = placementCandidate.x != placementStartOffset.x ||
                        placementCandidate.y != placementStartOffset.y;
                    if (changed)
                    {
                        *stickerEditor->offsetX = placementCandidate.x;
                        *stickerEditor->offsetY = placementCandidate.y;
                        placementCommitted = true;
                    }
                    placingSticker = false;
                }
            }

            if (panning && active)
            {
                const ImVec2 visible = getVisibleSize();
                viewCenterU -= (io.MouseDelta.x / viewportWidth) * visible.x;
                viewCenterV -= (io.MouseDelta.y / viewportHeight) * visible.y;
                clampViewCenter();
            }
            else if (rotating && active && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                rotationX += io.MouseDelta.x * 0.55f;
                rotationY -= io.MouseDelta.y * 0.45f;
                rotationX = std::fmod(rotationX, 360.0f);

                if (rotationX < -180.0f)
                    rotationX += 360.0f;
                else if (rotationX > 180.0f)
                    rotationX -= 360.0f;

                rotationY = std::clamp(rotationY, -80.0f, 80.0f);
                ModelPreview::SetRotation(rotationX, rotationY);
            }

            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                rotationX = 0.0f;
                rotationY = defaultRotationY;
                zoom = 1.0f;
                viewCenterU = 0.5f;
                viewCenterV = 0.5f;
                rotating = false;
                panning = false;
                ModelPreview::SetRotation(rotationX, rotationY);
            }

            const ImVec2 visible = getVisibleSize();
            constexpr float PLAYER_PREVIEW_SHIFT_LEFT_PIXELS = 16.0f;
            const float playerShiftU = request.presentation == ModelPreview::Presentation::Player
                ? (PLAYER_PREVIEW_SHIFT_LEFT_PIXELS / viewportWidth) * visible.x
                : 0.0f;
            const ImVec2 uvMin(viewCenterU - visible.x * 0.5f + playerShiftU, viewCenterV - visible.y * 0.5f);
            const ImVec2 uvMax(viewCenterU + visible.x * 0.5f + playerShiftU, viewCenterV + visible.y * 0.5f);

            VUI::Image(ImGui::GetWindowDrawList(),reinterpret_cast<ImTextureID>(frame.texture), imageMin, imageMax, uvMin, uvMax);

            if (placementEnabled && showControls)
            {
                ImDrawList* draw = ImGui::GetWindowDrawList();
                const ImU32 labelColor = ImGui::GetColorU32(ImGuiCol_Text);
                const char* hint = placingSticker ? "Release to update preview" : "Drag to adjust selected sticker";
                const ImVec2 textSize = ImGui::CalcTextSize(hint);
                const ImVec2 labelMin(imageMin.x + 10.0f, imageMax.y - textSize.y - 22.0f);
                VUI::Fill(draw, labelMin,
                    ImVec2(labelMin.x + textSize.x + 20.0f, labelMin.y + textSize.y + 12.0f),
                    VUI::Color(ImGuiCol_ChildBg), 5.0f);
                VUI::PaintText(draw, ImVec2(labelMin.x + 10.0f, labelMin.y + 6.0f), labelColor, hint);

            }

            if (placementEnabled && placingSticker)
            {
                ImDrawList* draw = ImGui::GetWindowDrawList();
                const ImU32 accentColor = ImGui::GetColorU32(ImGuiCol_SeparatorActive);
                VUI::Line(draw, placementStartMouse, io.MousePos, accentColor, 2.0f);
                draw->AddCircleFilled(placementStartMouse, 3.0f, accentColor);
                draw->AddCircle(io.MousePos, 7.0f, accentColor, 0, 2.0f);
            }

            if (showControls && !placementEnabled && !active && !rotating && !panning &&
                ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().WindowRounding);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, ImGui::GetStyle().WindowBorderSize);
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemSpacing);
                ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
                ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Border));
                ImGui::BeginTooltip();
                VUI::TextUnformatted("Preview controls");
                ImGui::Separator();

                const float actionOffset = ImGui::CalcTextSize("MMB / Shift + drag").x + 24.0f;
                const auto drawControl = [actionOffset](const char* input, const char* action)
                {
                    VUI::TextDisabled("%s", input);
                    ImGui::SameLine(actionOffset);
                    VUI::TextUnformatted(action);
                };

                drawControl("Left drag", "Rotate");
                drawControl("Wheel", "Zoom");
                drawControl("MMB / Shift + drag", "Pan");
                drawControl("Right click", "Reset");
                ImGui::EndTooltip();
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar(4);
            }
        }

        VUI::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopID();
        ImGui::PopID();
        return placementCommitted;
    }
}
