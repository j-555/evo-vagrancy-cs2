#pragma once
#include "theme.h"
#include <imgui_stdlib.h>
#include <cfloat>
#include <string>

namespace VUI {
    std::string Lower(const char* text, const char* end = nullptr);
    ImVec2 Pixel(ImVec2 p);
    ImU32 Color(ImGuiCol token, float alpha = 1);
    ImU32 ActiveText();
    ImU32 Active(float alpha = 1);
    ImU32 Error();
    void PaintText(ImDrawList*, ImVec2, ImU32, const char*, const char* end = nullptr);
    void PaintText(ImDrawList*, ImFont*, float, ImVec2, ImU32, const char*, const char* end = nullptr, float wrap = 0, const ImVec4* clip = nullptr);
    void Rect(ImDrawList*, ImVec2, ImVec2, ImU32, float unusedRounding = 0, ImDrawFlags unusedFlags = 0, float width = 1);
    void Fill(ImDrawList*, ImVec2, ImVec2, ImU32, float unusedRounding = 0, ImDrawFlags unusedFlags = 0);
    void Line(ImDrawList*, ImVec2, ImVec2, ImU32, float width = 1);
    void Gradient(ImDrawList*, ImVec2, ImVec2, ImU32, ImU32, ImU32, ImU32);
    void Image(ImDrawList*, ImTextureRef, ImVec2, ImVec2, ImVec2 uv0 = ImVec2(0,0), ImVec2 uv1 = ImVec2(1,1));
    void Image(ImDrawList*, ImTextureRef, ImVec2, ImVec2, ImVec2, ImVec2, ImU32 tint);
    void Text(const char* fmt, ...);
    void TextDisabled(const char* fmt, ...);
    void TextWrapped(const char* fmt, ...);
    void TextUnformatted(const char*, const char* end = nullptr);
    void SetTooltip(const char* fmt, ...);
    bool Button(const char*, ImVec2 size = ImVec2(0,0));
    bool TextButton(const char*, ImVec2);
    bool Checkbox(const char*, bool*);
    bool Selectable(const char*, bool selected = false, ImGuiSelectableFlags flags = 0, ImVec2 size = ImVec2(0,0));
    bool BeginCombo(const char*, const char*, ImGuiComboFlags flags = 0);
    void EndCombo();
    bool BeginContextPopup(const char* id, float width = 104);
    void EndContextPopup();
    void EndChild();
    bool SliderFloat(const char*, float*, float, float, const char* fmt = "%.3f", ImGuiSliderFlags flags = 0);
    bool SliderFloatPercent(const char*, float*, float, float);
    bool SliderInt(const char*, int*, int, int, const char* fmt = "%d", ImGuiSliderFlags flags = 0);
    bool InputTextWithHint(const char*, const char*, char*, size_t, ImGuiInputTextFlags flags = 0, ImGuiInputTextCallback cb = nullptr, void* data = nullptr);
    bool InputTextWithHint(const char*, const char*, std::string*, ImGuiInputTextFlags flags = 0, ImGuiInputTextCallback cb = nullptr, void* data = nullptr);
    bool InputText(const char*, std::string*, ImGuiInputTextFlags flags = 0, ImGuiInputTextCallback cb = nullptr, void* data = nullptr);
    bool InputInt(const char*, int*, int step = 1, int fast = 100, ImGuiInputTextFlags flags = 0);
    bool InputScalar(const char*, ImGuiDataType, void*, const void* step = nullptr, const void* fast = nullptr, const char* fmt = nullptr, ImGuiInputTextFlags flags = 0);
    bool MenuItem(const char*, const char* shortcut = nullptr, bool selected = false, bool enabled = true);
    bool Tab(const char*, bool selected, float width = 0);
    bool Tab(const char* id, const char* label, bool selected, float width = 0);
    bool ColorPopup(const char*, ImVec4&, const ImVec4* preview = nullptr);
    void GroupBorder(ImDrawList*, const char*, ImVec2, ImVec2, bool fill = true);
    void Progress(ImDrawList*, ImVec2, float, float, bool indeterminate = false);
    void FinishFrame();
    bool ColorSwatch(const char*, ImVec4&, const ImVec4* preview = nullptr);
    void DrawGroupLabel(ImDrawList*, ImVec2 min, ImVec2 max, const char* label);
    bool BeginGroup(const char* label, ImVec2 size = ImVec2(0,0));
    void EndGroup();
    void DrawWindow(ImDrawList*, ImVec2 min, ImVec2 max);
    void NameTab(ImDrawList*, ImVec2 windowMin, float width, const char* name = "vagrancy");
    void Scrollbar();
    void SetSearch(const char*);
    bool MatchesSearch(const char*);
}

// existing MenuUI call sites retain their public helpers and variable bindings.
namespace MenuUI {
    inline bool SliderIntWithFill(const char* l, int* v, int a, int b, const char* f) { return VUI::SliderInt(l,v,a,b,f); }
    void BeginCompactContent();
    void EndCompactContent();
    void BeginTwoColumnGrid(const char*);
    void NextGridColumn();
    void EndTwoColumnGrid();
    bool BeginCard(const char*, const char*);
    void EndCard();
    bool BeginSizedCard(const char*, const char*, const ImVec2&, ImGuiWindowFlags flags = 0);
    void EndSizedCard();
    inline bool ToggleRow(const char* id, const char* label, bool* v) { ImGui::PushID(id); bool r=VUI::Checkbox(label,v); ImGui::PopID(); return r; }
    bool SliderFloat(const char*, const char*, float*, float, float, const char*);
    float RightAlignedControlX(float, float reserve = 0);
    bool ColorRow(const char*, const char*, ImVec4&, const ImVec4* preview = nullptr);
}
