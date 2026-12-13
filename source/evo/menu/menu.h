#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <atomic>
#include <span>
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../../../external/imgui/imgui.h"
#include "../../../external/imgui/imgui_impl_dx11.h"
#include "../../../external/imgui/imgui_impl_win32.h"

#include "fonts/LoadFonts.h"

struct IconGlyph
{
	ImWchar codepoint;
	ImVec2 offset = ImVec2(0.0f, 0.0f);
};

// general UI
inline constexpr IconGlyph ICON_INFO = { 0xE88E };
inline constexpr IconGlyph ICON_EDIT_PENCIL = { 0xF097 };
inline constexpr IconGlyph ICON_EDIT_SLIDERS = { 0xE429 };
inline constexpr IconGlyph ICON_RELOAD_SPINNER = { 0xE5D5 };
inline constexpr IconGlyph ICON_RELOAD_SPINNER_2 = { 0xF053 };
inline constexpr IconGlyph ICON_SETTINGS_COG = { 0xE8B8 };
inline constexpr IconGlyph ICON_CLOSE = { 0xE5CD };

// navigation
inline constexpr IconGlyph ICON_CHEVRON_DOWN = { 0xE5CF };
inline constexpr IconGlyph ICON_CHEVRON_LEFT = { 0xE5CB };
inline constexpr IconGlyph ICON_CHEVRON_RIGHT = { 0xE5CC };
inline constexpr IconGlyph ICON_CHEVRON_UP = { 0xE5CE };
inline constexpr IconGlyph ICON_CANCEL_CROSS = { 0xE5CD };

// notifications

// presets
inline constexpr IconGlyph ICON_SAVE = { 0xE161 };
inline constexpr IconGlyph ICON_FOLDER_OPEN = { 0xE2C8 };
inline constexpr IconGlyph ICON_LOAD = { 0xE2C4 };

// CS2 menu tabs
inline constexpr IconGlyph ICON_SKINS = { 0xE273 };
inline constexpr IconGlyph ICON_SETTINGS = { 0xE8B8 };

class Menu
{
public:
	Menu();

	bool init(HWND& window, ID3D11Device* pDevice, ID3D11DeviceContext* pContext, ID3D11RenderTargetView* mainRenderTargetView);
	void render(bool liveGame = false);
	void toggleMenu();
	bool IsOpenForInput() const noexcept { return inputOpenState.load(std::memory_order_acquire); }
	void SetOpenForInput(bool open) noexcept { inputOpenState.store(open, std::memory_order_release); SetOpen(open); }
	// no panorama/model/preview work until the user presses Delete at least
	// once: engine startup is too fragile for cross-thread panel building.
	static void MarkUserToggle() noexcept { s_userEngaged.store(true, std::memory_order_release); }
	static bool UserEngaged() noexcept { return s_userEngaged.load(std::memory_order_acquire); }
	// Panorama/model pipeline parks while the menu is closed: building or
	// touching preview panels across a close transition races UI teardown
	// (deterministic main-thread AV on menu close with a build in flight).
	static void SetOpen(bool open) noexcept { s_open.store(open, std::memory_order_release); }
	static bool IsOpen() noexcept { return s_open.load(std::memory_order_acquire); }

	bool showMenu;

private:
	std::atomic_bool inputOpenState{ false };
	static inline std::atomic_bool s_userEngaged{ false };
	static inline std::atomic_bool s_open{ false };
	void RenderMenu();
	void CenterCursor();

	int activeTab;

	HWND gameWindow = nullptr;
	bool centerCursorPending = false;
	// Open/close animation: eases 0 (shut) to 1 (open) so the window fades
	// and slides instead of popping. Rendered while above epsilon.
	float openAmount = 0.0f;
};

#include "shared/widgets.h"
inline void DrawCenteredIcon(ImDrawList* d, ImFont*, float, const IconGlyph& icon, const ImVec2& a, const ImVec2& b, ImU32 c) {
    const char* s=icon.codepoint==ICON_CLOSE.codepoint?"x":"+";
    const auto size=ImGui::CalcTextSize(s);
    VUI::PaintText(d,ImVec2(a.x+(b.x-a.x-size.x)/2,a.y+(b.y-a.y-size.y)/2),c,s);
}
inline bool IconButton(const char* id,const IconGlyph&,const ImVec2&) {
    const std::string key=id;
    const char* label=key.find("save")!=std::string::npos?"save":key.find("refresh")!=std::string::npos?"refresh":
        key.find("load")!=std::string::npos?"load":key.find("delete")!=std::string::npos?"delete":
        key.find("folder")!=std::string::npos?"folder":key.find("sort")!=std::string::npos?"sort":"default";
    ImGui::PushID(id); bool pressed=VUI::Button(label); ImGui::PopID(); return pressed;
}
