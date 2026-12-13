#include "widgets.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <optional>

namespace VUI {
namespace { std::string search; std::optional<ImVec4> copiedColor; }
ImVec2 Pixel(ImVec2 p) { return ImVec2(std::floor(p.x), std::floor(p.y)); }
std::string Lower(const char* t, const char* end) {
    if (!t) return {};
    std::string s(t, end ? end : t + std::strlen(t));
    for (char& c : s) if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
ImU32 Color(ImGuiCol token, float alpha) { return ImGui::GetColorU32(token, alpha); }
ImU32 Active(float alpha) { auto c = ActiveTheme().activeText; c.w *= alpha; return ImGui::GetColorU32(c); }
ImU32 Error() { return ImGui::GetColorU32(ActiveTheme().errorColor); }
void PaintText(ImDrawList* d, ImVec2 p, ImU32 c, const char* t, const char* end) {
    auto s = Lower(t, end); d->AddText(Pixel(p), c, s.c_str());
}
void PaintText(ImDrawList* d, ImFont* f, float, ImVec2 p, ImU32 c, const char* t, const char* end, float wrap, const ImVec4* clip) {
    auto s = Lower(t, end); d->AddText(f, 14.0f, Pixel(p), c, s.c_str(), nullptr, wrap, clip);
}
void TextUnformatted(const char* t, const char* end) { auto s = Lower(t, end); ImGui::TextUnformatted(s.c_str()); }
static std::string Format(const char* fmt, va_list args) {
    va_list copy; va_copy(copy, args); int n = _vscprintf(fmt, copy); va_end(copy);
    if (n < 0) return {};
    std::string out(static_cast<size_t>(n) + 1, '\0'); vsnprintf(out.data(), out.size(), fmt, args); out.resize(n);
    return Lower(out.c_str());
}
void Text(const char* fmt, ...) { va_list a; va_start(a, fmt); auto s = Format(fmt, a); va_end(a); ImGui::TextUnformatted(s.c_str()); }
void TextDisabled(const char* fmt, ...) { va_list a; va_start(a, fmt); auto s = Format(fmt, a); va_end(a); ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); ImGui::TextUnformatted(s.c_str()); ImGui::PopStyleColor(); }
void TextWrapped(const char* fmt, ...) { va_list a; va_start(a, fmt); auto s = Format(fmt, a); va_end(a); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(s.c_str()); ImGui::PopTextWrapPos(); }
void SetTooltip(const char* fmt, ...) {
    va_list a;va_start(a,fmt);auto s=Format(fmt,a);va_end(a);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,0);
    ImGui::SetTooltip("%s",s.c_str());
    ImGui::PopStyleVar(2);
}
static std::string Label(const char* t) { const char* end = std::strstr(t, "##"); return Lower(t, end); }

bool Button(const char* label, ImVec2 size) {
    auto text = Label(label); auto ts = ImGui::CalcTextSize(text.c_str());
    size = ImGui::CalcItemSize(size, ts.x + 10, 22);
    bool pressed = ImGui::InvisibleButton(label, Pixel(size), ImGuiButtonFlags_EnableNav);
    auto min = Pixel(ImGui::GetItemRectMin()), max = Pixel(ImGui::GetItemRectMax());
    auto d = ImGui::GetWindowDrawList(); bool hover = ImGui::IsItemHovered();
    VUI::Fill(d,min, max, Color(ImGui::IsItemActive() ? ImGuiCol_ButtonActive : hover ? ImGuiCol_ButtonHovered : ImGuiCol_Button));
    VUI::Rect(d,min, max, Color(hover ? ImGuiCol_SeparatorHovered : ImGuiCol_Border));
    PaintText(d, ImVec2(min.x + (max.x-min.x-ts.x)/2, min.y+(max.y-min.y-14)/2), hover ? Active() : Color(ImGuiCol_Text), text.c_str());
    return pressed;
}
bool TextButton(const char* label,ImVec2 size) {
    auto text=Label(label); auto ts=ImGui::CalcTextSize(text.c_str()); bool p=ImGui::InvisibleButton(label,size);
    auto min=ImGui::GetItemRectMin(); PaintText(ImGui::GetWindowDrawList(),ImVec2(min.x+(size.x-ts.x)/2,min.y+(size.y-14)/2),ImGui::IsItemHovered()?Active():Color(ImGuiCol_TextDisabled),text.c_str()); return p;
}
bool Checkbox(const char* label, bool* value) {
    auto* w = ImGui::GetCurrentWindow(); if (w->SkipItems) return false;
    auto& g = *GImGui;
    const auto text = Label(label);
    const float rowHeight = std::max(17.0f, ImGui::GetTextLineHeight());
    const bool pressed = ImGui::InvisibleButton(label,
        ImVec2(17.0f + ImGui::CalcTextSize(text.c_str()).x, rowHeight), ImGuiButtonFlags_EnableNav);
    const ImGuiID id = ImGui::GetItemID();
    if (pressed) { *value = !*value; ImGui::MarkItemEdited(id); }

    auto* state = w->DC.StateStorage;
    const ImGuiID fadeKey = ImHashStr("##checkbox.fade", 0, id);
    const ImGuiID frameKey = ImHashStr("##checkbox.frame", 0, id);
    const float target = *value ? 1.0f : 0.0f;
    const float speed = 1.0f - std::exp(-18.0f * g.IO.DeltaTime);
    const bool continuous = state->GetInt(frameKey, -2) == g.FrameCount - 1;
    const float fade = continuous
        ? ImLerp(state->GetFloat(fadeKey, target), target, speed) : target;
    const ImGuiID hoverKey = ImHashStr("##checkbox.hover",0,id);
    const float hoverTarget = ImGui::IsItemHovered() ? 1.0f : 0.0f;
    const float hover = continuous ? ImLerp(state->GetFloat(hoverKey,hoverTarget),hoverTarget,speed) : hoverTarget;
    state->SetFloat(hoverKey,hover);
    state->SetFloat(fadeKey, fade); state->SetInt(frameKey, g.FrameCount);

    // picker output is RGB. Read it every draw; fade the state, never the accent.
    const ImVec4 accent = ActiveTheme().colors[ImGuiCol_CheckMark];
    const ImVec4 white(1, 1, 1, accent.w);
    // edge = accent + (white - accent) * lift. Both endpoints retain accent alpha.
    const ImVec4 edge = ImLerp(accent, white, 0.16f+0.16f*hover);
    const ImVec4 offEdge = ImGui::GetStyleColorVec4(ImGuiCol_Border);
    const ImVec4 outline = ImLerp(offEdge, edge,
        std::max(0.20f*hover, fade));
    const ImVec4 offFill = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    ImVec4 start = accent;
    if (std::min({start.x,start.y,start.z}) > 0.92f) {
        start.x *= 0.78f; start.y *= 0.78f; start.z *= 0.78f;
    }
    const ImVec4 leftFill = ImLerp(offFill,start,fade);
    const ImVec4 rightFill = ImLerp(offFill,white,fade);
    ImVec4 textColor = ImLerp(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
        ImGui::GetStyleColorVec4(ImGuiCol_Text), fade);
    // animate the amount of live-accent tint, not the accent colour itself.
    const ImVec4 textTint = ImLerp(accent,white,0.65f);
    textColor.x += (1-textColor.x)*textTint.x*hover*0.35f;
    textColor.y += (1-textColor.y)*textTint.y*hover*0.35f;
    textColor.z += (1-textColor.z)*textTint.z*hover*0.35f;

    const ImVec2 p = Pixel(ImGui::GetItemRectMin());
    const ImVec2 box(p.x, std::floor(p.y + (rowHeight - 11.0f) * 0.5f));
    auto* d = w->DrawList;
    // only the checkbox interior gets a left-to-right accent-to-white ramp.
    const ImU32 left = ImGui::GetColorU32(leftFill), right = ImGui::GetColorU32(rightFill);
    d->AddRectFilledMultiColor(box,ImVec2(box.x+11,box.y+11),left,right,right,left);
    VUI::Rect(d, box, ImVec2(box.x + 11, box.y + 11), ImGui::GetColorU32(outline));
    PaintText(d, ImVec2(p.x + 17, p.y), ImGui::GetColorU32(textColor), text.c_str());
    return pressed;
}
// use ImGui's scalar behavior for keyboard navigation and ctrl-click text entry,
// retaining its numeric precision/clamping while replacing only the geometry.
static bool Slider(const char* label, ImGuiDataType type, void* value, const void* low, const void* high, const char* fmt, ImGuiSliderFlags flags, bool displayPercent = false) {
    auto w = ImGui::GetCurrentWindow(); if (w->SkipItems) return false;
    auto& g = *GImGui; const ImGuiID id = w->GetID(label);
    if (!fmt || !*fmt) fmt = type == ImGuiDataType_Float ? "%.6f" : "%d";
    auto text = Label(label); bool show = !text.empty();
    const float width = std::max(1.0f, std::floor(ImGui::CalcItemWidth()));
    const float labelHeight = show ? ImGui::GetTextLineHeight() : 0.0f;
    const ImVec2 p = Pixel(w->DC.CursorPos);
    ImRect total(p, ImVec2(p.x + width, p.y + labelHeight + (show ? 15 : 12)));
    ImRect bb(ImVec2(p.x, p.y + labelHeight + (show ? 3 : 0)), total.Max);
    ImGui::ItemSize(total); if (!ImGui::ItemAdd(total,id,&bb,ImGuiItemFlags_Inputable)) return false;
    char buf[64];
    const auto formatValue=[&] {
        if(displayPercent) std::snprintf(buf,sizeof(buf),"%.0f%%",*static_cast<float*>(value));
        else ImGui::DataTypeFormatString(buf,sizeof(buf),type,value,fmt);
    };
    formatValue();
    const float valueWidth=std::max(42.0f,ImGui::CalcTextSize(buf).x+8.0f);
    const ImRect inputBB=show?ImRect(ImVec2(std::max(p.x,total.Max.x-valueWidth),p.y),ImVec2(total.Max.x,p.y+labelHeight)):bb;
    bool hover = ImGui::ItemHoverable(total,id,g.LastItemData.ItemFlags);
    const bool trackHover=hover && bb.Contains(g.IO.MousePos);
    const bool valueHover=hover && show && inputBB.Contains(g.IO.MousePos);
    bool temp = ImGui::TempInputIsActive(id);
    if (!temp && (((trackHover || valueHover) && ImGui::IsMouseClicked(0, ImGuiInputFlags_None, id)) || g.NavActivateId == id)) {
        if (!(flags & ImGuiSliderFlags_NoInput) && (valueHover || (hover && g.IO.KeyCtrl) || (g.NavActivateFlags & ImGuiActivateFlags_PreferInput))) temp = true;
        else {
            ImGui::SetActiveID(id,w); ImGui::SetFocusID(id,w); ImGui::FocusWindow(w);
            if (trackHover && ImGui::IsMouseClicked(0)) ImGui::SetKeyOwner(ImGuiKey_MouseLeft,id);
            g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
    }
    const double lo = type == ImGuiDataType_Float ? *static_cast<const float*>(low) : *static_cast<const int*>(low);
    const double hi = type == ImGuiDataType_Float ? *static_cast<const float*>(high) : *static_cast<const int*>(high);
    // cancel ImGui's grab padding so mouse positions and the full-width track agree.
    const float grabSize = type == ImGuiDataType_S32 && hi != lo
        ? std::max(4.0f, width / static_cast<float>(std::abs(hi - lo))) : 4.0f;
    const float padding = 2.0f + grabSize * 0.5f;
    const ImRect behaviorBB(ImVec2(bb.Min.x-padding,bb.Min.y),ImVec2(bb.Max.x+padding,bb.Max.y));
    ImRect grab; bool changed;
    if(temp) {
        // editing the value must not move the following controls or repeat the label.
        const auto layout=w->DC;
        ImGui::PushOverrideID(id);
        changed=ImGui::TempInputScalar(inputBB,id,"",type,value,fmt,low,high);
        ImGui::PopID(); w->DC=layout;
    } else changed=false;
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 4.0f);
    // a separate inactive ID calculates the grab without clearing the text editor's active ID.
    if (temp) ImGui::SliderBehavior(behaviorBB,ImHashStr("##slider.geometry",0,id),type,value,low,high,fmt,flags | ImGuiSliderFlags_ReadOnly,&grab);
    else changed=ImGui::SliderBehavior(behaviorBB,id,type,value,low,high,fmt,flags,&grab);
    ImGui::PopStyleVar();
    if (changed) ImGui::MarkItemEdited(id);
    const double v = type == ImGuiDataType_Float ? *static_cast<float*>(value) : *static_cast<int*>(value);
    const float numericTarget = hi != lo ? std::clamp(static_cast<float>((v-lo)/(hi-lo)),0.0f,1.0f) : 0;
    const float fillTarget = hi != lo ? std::clamp(((grab.Min.x+grab.Max.x)*0.5f-p.x)/width,0.0f,1.0f) : 0;
    auto* state = w->DC.StateStorage;
    const ImGuiID fillKey = ImHashStr("##slider.fill",0,id);
    const ImGuiID valueKey = ImHashStr("##slider.value",0,id);
    const ImGuiID frameKey = ImHashStr("##slider.frame",0,id);
    const bool continuous = state->GetInt(frameKey,-2) == g.FrameCount-1;
    const float speed = 1.0f-std::exp(-18.0f*g.IO.DeltaTime);
    const auto smooth = [&](ImGuiID key, float target) {
        float f = continuous ? ImLerp(state->GetFloat(key,target),target,speed) : target;
        if (std::abs(f-target)<0.00001f) f=target;
        state->SetFloat(key,f); return f;
    };
    const float fill = smooth(fillKey,fillTarget);
    const float number = smooth(valueKey,numericTarget);
    const float hoverFade = smooth(ImHashStr("##slider.hover",0,id),hover || g.ActiveId==id ? 1.0f : 0.0f);
    state->SetInt(frameKey,g.FrameCount);

    // read fresh RGB each frame. Derived tints preserve the picker's own alpha.
    const ImVec4 accent = ActiveTheme().colors[ImGuiCol_CheckMark];
    const ImVec4 white(1,1,1,accent.w);
    ImVec4 startColor = accent;
    // near-white accents need a small RGB darkening to keep the ramp visible.
    if (std::min({accent.x,accent.y,accent.z}) > 0.92f) {
        startColor.x *= 0.78f; startColor.y *= 0.78f; startColor.z *= 0.78f;
    }
    const ImVec4 hoverTint = ImLerp(accent,white,0.25f);
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    ImVec4 valueColor = dim;
    valueColor.x += (1.0f-dim.x)*hoverTint.x*0.18f*hoverFade;
    valueColor.y += (1.0f-dim.y)*hoverTint.y*0.18f*hoverFade;
    valueColor.z += (1.0f-dim.z)*hoverTint.z*0.18f*hoverFade;
    auto* d = w->DrawList;
    const float y = std::floor((bb.Min.y+bb.Max.y)*0.5f);
    const float knob = p.x+width*fill;
    VUI::Fill(d,ImVec2(p.x,y),ImVec2(total.Max.x,y+1),Color(ImGuiCol_Border,0.55f));
    if (knob>p.x) {
        // u=(x-left)/filledWidth; RGB(x)=lerp(liveAccent,white,u).
        // use the FILLED rectangle, so its right edge is white at every value.
        const ImU32 left=ImGui::GetColorU32(startColor), right=ImGui::GetColorU32(white);
        d->AddRectFilledMultiColor(ImVec2(p.x,y),ImVec2(knob,y+1),left,right,right,left);
    }
    d->AddCircleFilled(ImVec2(knob,y+0.5f),2.5f+0.65f*hoverFade,ImGui::GetColorU32(ImVec4(1,1,1,1)),16);
    if (show) {
        const double displayed = number == numericTarget ? v : lo+(hi-lo)*number;
        const float displayedFloat = static_cast<float>(displayed);
        const int displayedInt = type==ImGuiDataType_S32 ? static_cast<int>(std::round(displayed)) : 0;
        if (displayPercent) std::snprintf(buf,sizeof(buf),"%.0f%%",displayedFloat);
        else ImGui::DataTypeFormatString(buf,sizeof(buf),type,
            type==ImGuiDataType_Float ? static_cast<const void*>(&displayedFloat) : static_cast<const void*>(&displayedInt),fmt);
        const auto ts = ImGui::CalcTextSize(buf);
        d->PushClipRect(p,ImVec2(std::max(p.x,total.Max.x-(temp?valueWidth:ts.x)-6),p.y+labelHeight),true);
        PaintText(d,p,ImGui::GetColorU32(ImLerp(dim,valueColor,0.6f)),text.c_str());
        d->PopClipRect();
        if (!temp) PaintText(d,ImVec2(total.Max.x-ts.x,p.y),ImGui::GetColorU32(valueColor),buf);
    }
    return changed;
}
bool SliderFloat(const char* s,float* v,float a,float b,const char* f,ImGuiSliderFlags flags) { return Slider(s,ImGuiDataType_Float,v,&a,&b,f,flags); }
bool SliderFloatPercent(const char* s,float* v,float a,float b) {
    float percent=*v*100.0f;
    const float minPercent=a*100.0f,maxPercent=b*100.0f;
    const bool changed=Slider(s,ImGuiDataType_Float,&percent,&minPercent,&maxPercent,"%.4f%%",0,true);
    if(changed) *v=std::clamp(percent/100.0f,a,b);
    return changed;
}
bool SliderInt(const char* s,int* v,int a,int b,const char* f,ImGuiSliderFlags flags) { return Slider(s,ImGuiDataType_S32,v,&a,&b,f,flags); }
static ImVec4 ComboOutline(bool raised) {
    const ImVec4 accent = ActiveTheme().colors[ImGuiCol_CheckMark];
    const auto border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
    const float grey = std::clamp((border.x+border.y+border.z)/3.0f,0.10f,0.22f);
    ImVec4 result(grey,grey,grey,border.w);
    if (raised) {
        // fresh RGB each draw. Darken/clamp the accent before a subtle 16% lift.
        // alpha comes from the accent; even white accents cannot make a white edge.
        const ImVec4 tint(std::clamp(accent.x*0.32f,grey+0.05f,0.32f),
                          std::clamp(accent.y*0.32f,grey+0.05f,0.32f),
                          std::clamp(accent.z*0.32f,grey+0.05f,0.32f),accent.w);
        result = ImLerp(result,tint,0.16f); result.w = accent.w;
    }
    return result;
}
static ImVec4 ComboHighlight() {
    // keep the live accent's alpha as a factor; cap RGB for white accents.
    const ImVec4 accent=ActiveTheme().colors[ImGuiCol_CheckMark];
    return ImVec4(std::min(accent.x,0.65f),std::min(accent.y,0.65f),
                  std::min(accent.z,0.65f),accent.w*0.14f);
}
static void PopupOutline(ImGuiWindow* window,bool raised) {
    const auto a=Pixel(window->Pos),b=Pixel(ImVec2(a.x+window->Size.x,a.y+window->Size.y));
    auto* draw=window->DrawList;
    // Content/hover highlights must not clip or cover the outer top edge.
    draw->PushClipRect(window->OuterRectClipped.Min,window->OuterRectClipped.Max,false);
    const ImU32 edge=ImGui::GetColorU32(ComboOutline(raised));
    Fill(draw,a,ImVec2(b.x,a.y+1),edge);
    Fill(draw,ImVec2(a.x,b.y-1),b,edge);
    Fill(draw,ImVec2(a.x,a.y+1),ImVec2(a.x+1,b.y-1),edge);
    Fill(draw,ImVec2(b.x-1,a.y+1),ImVec2(b.x,b.y-1),edge);
    draw->PopClipRect();
    window->StateStorage.SetInt(ImHashStr("##popup.outlined.frame"),GImGui->FrameCount);
}
bool BeginContextPopup(const char* id,float width) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(width,0),ImVec2(width,FLT_MAX));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(1,1));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);
    if(!ImGui::BeginPopupContextItem(id)) {ImGui::PopStyleVar(4);return false;}
    auto* window=ImGui::GetCurrentWindow();
    window->StateStorage.SetInt(ImHashStr("##combo.custom"),1);
    window->StateStorage.SetInt(ImHashStr("##combo.id"),static_cast<int>(window->PopupId));
    return true;
}
void EndContextPopup() {
    PopupOutline(ImGui::GetCurrentWindow(),true);
    ImGui::EndPopup();ImGui::PopStyleVar(4);
}
bool BeginCombo(const char* id,const char* preview,ImGuiComboFlags flags) {
    auto* parent = ImGui::GetCurrentWindow(); if (parent->SkipItems) return false;
    auto& g = *GImGui;
    const float width = std::max(24.0f,std::floor(ImGui::CalcItemWidth()));
    const auto label = Label(id);
    const ImVec2 labelPos = Pixel(ImGui::GetCursorScreenPos());
    if (!label.empty()) {
        PaintText(parent->DrawList,labelPos,Color(ImGuiCol_TextDisabled),label.c_str());
        ImGui::SetCursorScreenPos(ImVec2(labelPos.x,labelPos.y+ImGui::GetTextLineHeight()+3));
    }
    // suppress ImGui's separate navigation outline; draw the same dim edge on focus.
    ImGui::PushStyleColor(ImGuiCol_NavCursor,ImVec4(0,0,0,0));
    const bool pressed = ImGui::InvisibleButton(id,ImVec2(width,20),ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    const bool focused = g.NavId==ImGui::GetItemID() && g.NavCursorVisible;
    const ImVec2 min = Pixel(ImGui::GetItemRectMin()), max = Pixel(ImGui::GetItemRectMax());
    const bool hover = ImGui::IsItemHovered();
    ImGui::PushID(id); const ImGuiID popup = ImGui::GetID("##choices"); ImGui::PopID();
    if (pressed) ImGui::OpenPopup(popup);
    const bool open = ImGui::IsPopupOpen(popup,ImGuiPopupFlags_None);

    auto* d = parent->DrawList;
    auto boxColor = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    boxColor.x = std::min(boxColor.x,0.08f);
    boxColor.y = std::min(boxColor.y,0.08f);
    boxColor.z = std::min(boxColor.z,0.08f);
    VUI::Fill(d,min,max,ImGui::GetColorU32(boxColor));
    VUI::Rect(d,min,max,ImGui::GetColorU32(ComboOutline(hover||focused||open)));
    d->PushClipRect(ImVec2(min.x+5,min.y+1),ImVec2(max.x-18,max.y-1),true);
    PaintText(d,ImVec2(min.x+5,min.y+(20-ImGui::GetTextLineHeight())*0.5f),
              Color(ImGuiCol_Text),preview);
    d->PopClipRect();
    const float x = max.x-9, y = min.y+10;
    d->AddTriangleFilled(ImVec2(x-3,y+(open?2:-2)),ImVec2(x+3,y+(open?2:-2)),
                         ImVec2(x,y+(open?-2:2)),Color(ImGuiCol_TextDisabled));

    if (!open) {
        return false;
    }

    float maxHeight=200;
    if (flags & ImGuiComboFlags_HeightSmall) maxHeight=82;
    else if (flags & ImGuiComboFlags_HeightLarge) maxHeight=402;
    else if (flags & ImGuiComboFlags_HeightLargest) maxHeight=g.IO.DisplaySize.y;
    ImGui::SetNextWindowPos(ImVec2(min.x,max.y));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width,0),ImVec2(width,maxHeight));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(1,1));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);
    const bool visible=ImGui::BeginPopupEx(popup,ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    if (!visible) { ImGui::PopStyleVar(4); return false; }
    auto* window=ImGui::GetCurrentWindow();
    window->StateStorage.SetInt(ImHashStr("##combo.id"),static_cast<int>(popup));
    window->StateStorage.SetInt(ImHashStr("##combo.custom"),1);
    ImVec4 bg=boxColor; bg.x*=0.90f; bg.y*=0.90f; bg.z*=0.90f;
    VUI::Fill(window->DrawList,window->Pos,
        ImVec2(window->Pos.x+window->Size.x,window->Pos.y+window->Size.y),ImGui::GetColorU32(bg));
    return true;
}
void EndCombo() {
    auto* window=ImGui::GetCurrentWindow();
    PopupOutline(window,true);
    ImGui::PushStyleColor(ImGuiCol_NavCursor,ImVec4(0,0,0,0));
    Scrollbar(); ImGui::PopStyleColor();
    ImGui::EndPopup(); ImGui::PopStyleVar(4);
}
void EndChild() { Scrollbar(); ImGui::EndChild(); }
bool Selectable(const char* label,bool selected,ImGuiSelectableFlags flags,ImVec2 size) {
    auto* window=ImGui::GetCurrentWindow();
    if ((window->Flags & ImGuiWindowFlags_Popup) && window->StateStorage.GetInt(ImHashStr("##combo.custom"))) {
        const auto text=Label(label);
        ImGui::PushID(label);
        ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_NavCursor,ImVec4(0,0,0,0));
        const bool pressed=ImGui::Selectable("##option",selected,flags,
            ImVec2(size.x>0?size.x:ImGui::GetContentRegionAvail().x,20));
        ImGui::PopStyleColor(4); ImGui::PopID();
        const bool hover=ImGui::IsItemHovered();
        const auto min=ImGui::GetItemRectMin(),max=ImGui::GetItemRectMax();
        if (hover) VUI::Fill(window->DrawList,min,max,ImGui::GetColorU32(ComboHighlight()));
        PaintText(window->DrawList,ImVec2(min.x+4,min.y+(20-ImGui::GetTextLineHeight())*0.5f),
                  Color(hover||selected?ImGuiCol_Text:ImGuiCol_TextDisabled,
                        (flags & ImGuiSelectableFlags_Disabled)?0.5f:1.0f),text.c_str());
        return pressed;
    }
    ImGui::PushID(label); auto text=Label(label);
    if(selected) ImGui::PushStyleColor(ImGuiCol_Text,ActiveTheme().activeText);
    bool pressed=ImGui::Selectable(text.c_str(),selected,flags,size);
    if(selected) ImGui::PopStyleColor();
    ImGui::PopID(); return pressed;
}
bool MenuItem(const char* label,const char* shortcut,bool selected,bool enabled) {
    auto t=Lower(label), s=Lower(shortcut); ImGui::PushID(label);
    bool p=ImGui::MenuItem(t.c_str(),shortcut?s.c_str():nullptr,selected,enabled); ImGui::PopID(); return p;
}
bool InputText(const char* id,std::string* s,ImGuiInputTextFlags f,ImGuiInputTextCallback c,void* d) { return ImGui::InputText(id,s,f,c,d); }
bool InputTextWithHint(const char* id,const char* hint,std::string* s,ImGuiInputTextFlags f,ImGuiInputTextCallback c,void* d) { auto h=Lower(hint); return ImGui::InputTextWithHint(id,h.c_str(),s,f,c,d); }
bool InputTextWithHint(const char* id,const char* hint,char* s,size_t n,ImGuiInputTextFlags f,ImGuiInputTextCallback c,void* d) { auto h=Lower(hint); return ImGui::InputTextWithHint(id,h.c_str(),s,n,f,c,d); }
bool ColorPopup(const char* id,ImVec4& c,const ImVec4* preview) {
    ImGui::PushID(id);
    const bool pressed=ImGui::InvisibleButton("##swatch",ImVec2(12,14));
    const ImVec2 buttonMin=Pixel(ImGui::GetItemRectMin()),buttonMax=Pixel(ImGui::GetItemRectMax());
    const ImVec2 swatchMin(buttonMin.x,buttonMin.y+3),swatchMax(buttonMax.x,buttonMin.y+11);
    auto* draw=ImGui::GetWindowDrawList();
    VUI::Fill(draw,swatchMin,swatchMax,ImGui::GetColorU32(preview?*preview:c));
    VUI::Rect(draw,swatchMin,swatchMax,ImGui::GetColorU32(ComboOutline(ImGui::IsItemHovered())));
    if (pressed) ImGui::OpenPopup("##color");
    bool changed=false;
    if(BeginContextPopup("##color_actions")) {
        if(Selectable("copy")) {copiedColor=c;ImGui::CloseCurrentPopup();}
        if(Selectable("paste",false,copiedColor?ImGuiSelectableFlags_None:ImGuiSelectableFlags_Disabled)) {
            const auto next=*copiedColor;
            changed=c.x!=next.x || c.y!=next.y || c.z!=next.z || c.w!=next.w;
            c=next;ImGui::CloseCurrentPopup();
        }
        EndContextPopup();
    }
    constexpr float popupWidth=212,popupHeight=190,svWidth=174,svHeight=134,hueWidth=10;
    const auto* viewport=ImGui::GetMainViewport();
    const float left=viewport->WorkPos.x+4,top=viewport->WorkPos.y+4;
    const float right=viewport->WorkPos.x+viewport->WorkSize.x-4;
    const float bottom=viewport->WorkPos.y+viewport->WorkSize.y-4;
    const float x=std::clamp(buttonMax.x-popupWidth,left,std::max(left,right-popupWidth));
    const float y=buttonMax.y+4+popupHeight>bottom
        ? std::max(top,buttonMin.y-popupHeight-4) : buttonMax.y+4;
    ImGui::SetNextWindowPos(ImVec2(x,y),ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(popupWidth,popupHeight));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(10,10));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,0);
    ImGui::PushStyleColor(ImGuiCol_Border,ComboOutline(false));
    if(ImGui::BeginPopup("##color",ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        auto* w=ImGui::GetCurrentWindow(); draw=w->DrawList;
        const ImVec2 a=Pixel(ImGui::GetCursorScreenPos()),b(a.x+svWidth,a.y+svHeight);
        float hue,saturation,brightness;
        ImGui::ColorConvertRGBtoHSV(c.x,c.y,c.z,hue,saturation,brightness);
        const ImGuiID hueKey=ImGui::GetID("##saved_hue");
        if (saturation==0 || brightness==0) hue=w->StateStorage.GetFloat(hueKey,hue);
        const ImVec4 original=c;
        ImGui::InvisibleButton("##saturation_value",ImVec2(svWidth,svHeight));
        if (ImGui::IsItemActive()) {
            saturation=std::clamp((ImGui::GetIO().MousePos.x-a.x)/svWidth,0.0f,1.0f);
            brightness=1-std::clamp((ImGui::GetIO().MousePos.y-a.y)/svHeight,0.0f,1.0f);
        }
        const ImVec2 hueMin(b.x+8,a.y),hueMax(hueMin.x+hueWidth,b.y);
        ImGui::SetCursorScreenPos(hueMin);
        ImGui::InvisibleButton("##hue",ImVec2(hueWidth,svHeight));
        if (ImGui::IsItemActive()) hue=std::clamp((ImGui::GetIO().MousePos.y-a.y)/svHeight,0.0f,1.0f);
        w->StateStorage.SetFloat(hueKey,hue);
        // RGB remains the public value; HSV is only used to position picker controls.
        if (ImGui::IsItemActive() || ImGui::GetActiveID()==w->GetID("##saturation_value")) {
            ImGui::ColorConvertHSVtoRGB(hue,saturation,brightness,c.x,c.y,c.z);
            changed=c.x!=original.x || c.y!=original.y || c.z!=original.z;
        }
        float r,g,bHue; ImGui::ColorConvertHSVtoRGB(hue,1,1,r,g,bHue);
        const ImU32 hueColor=ImGui::GetColorU32(ImVec4(r,g,bHue,1));
        const ImU32 white=ImGui::GetColorU32(ImVec4(1,1,1,1));
        const ImU32 clearWhite=ImGui::GetColorU32(ImVec4(1,1,1,0));
        const ImU32 black=ImGui::GetColorU32(ImVec4(0,0,0,1)),clearBlack=ImGui::GetColorU32(ImVec4(0,0,0,0));
        draw->AddRectFilled(a,b,hueColor);
        draw->AddRectFilledMultiColor(a,b,white,clearWhite,clearWhite,white);
        draw->AddRectFilledMultiColor(a,b,clearBlack,clearBlack,black,black);
        for(int i=0;i<6;++i) {
            float r0,g0,b0,r1,g1,b1;
            ImGui::ColorConvertHSVtoRGB(i/6.0f,1,1,r0,g0,b0);
            ImGui::ColorConvertHSVtoRGB((i+1)/6.0f,1,1,r1,g1,b1);
            const ImU32 c0=ImGui::GetColorU32(ImVec4(r0,g0,b0,1)),c1=ImGui::GetColorU32(ImVec4(r1,g1,b1,1));
            draw->AddRectFilledMultiColor(ImVec2(hueMin.x,a.y+svHeight*i/6),
                ImVec2(hueMax.x,a.y+svHeight*(i+1)/6),c0,c0,c1,c1);
        }
        VUI::Rect(draw,a,b,Color(ImGuiCol_Border));
        const ImVec2 cursor(std::clamp(a.x+saturation*svWidth,a.x+3,b.x-3),
                            std::clamp(a.y+(1-brightness)*svHeight,a.y+3,b.y-3));
        draw->AddCircleFilled(cursor,3.5f,black,16);
        draw->AddCircle(cursor,2.5f,white,16,1);
        const float hueY=std::clamp(a.y+hue*svHeight,a.y+1,b.y-2);
        VUI::Fill(draw,ImVec2(hueMin.x-1,hueY-1),ImVec2(hueMax.x+1,hueY+2),black);
        VUI::Fill(draw,ImVec2(hueMin.x,hueY),ImVec2(hueMax.x,hueY+1),white);
        const ImVec2 opacityMin(a.x,a.y+156),opacityMax(a.x+192,a.y+168);
        ImGui::SetCursorScreenPos(opacityMin);
        ImGui::InvisibleButton("##opacity",ImVec2(192,12),ImGuiButtonFlags_EnableNav);
        const ImGuiID opacityId=ImGui::GetItemID();
        if(ImGui::IsItemActive()) {
            const float next=std::clamp((ImGui::GetIO().MousePos.x-opacityMin.x)/(opacityMax.x-opacityMin.x),0.0f,1.0f);
            if(next!=c.w) { c.w=next; changed=true; ImGui::MarkItemEdited(opacityId); }
        }
        if(ImGui::IsItemFocused()) {
            const float step=ImGui::GetIO().KeyShift ? 0.10f : 0.01f;
            const float direction=ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1.0f :
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? -1.0f : 0.0f;
            if(direction) {
                const float next=std::clamp(c.w+step*direction,0.0f,1.0f);
                if(next!=c.w) { c.w=next; changed=true; ImGui::MarkItemEdited(opacityId); }
            }
        }
        char opacityValue[8]; std::snprintf(opacityValue,sizeof(opacityValue),"%.0f%%",c.w*100.0f);
        const auto opacityTextWidth=ImGui::CalcTextSize(opacityValue).x;
        PaintText(draw,ImVec2(a.x,a.y+140),Color(ImGuiCol_TextDisabled),"opacity");
        PaintText(draw,ImVec2(opacityMax.x-opacityTextWidth,a.y+140),Color(ImGuiCol_Text),opacityValue);
        // checkerboard shows transparency; the current RGB rises from zero to full alpha.
        constexpr float cell=6.0f;
        const ImU32 dark=Color(ImGuiCol_FrameBg),light=Color(ImGuiCol_ButtonHovered);
        for(int row=0;row<2;++row) for(int column=0;column<32;++column) {
            const ImVec2 tile(opacityMin.x+column*cell,opacityMin.y+row*cell);
            draw->AddRectFilled(tile,ImVec2(tile.x+cell,tile.y+cell),
                (row+column)&1 ? light : dark);
        }
        const ImU32 transparent=ImGui::GetColorU32(ImVec4(c.x,c.y,c.z,0));
        const ImU32 opaque=ImGui::GetColorU32(ImVec4(c.x,c.y,c.z,1));
        draw->AddRectFilledMultiColor(opacityMin,opacityMax,transparent,opaque,opaque,transparent);
        VUI::Rect(draw,opacityMin,opacityMax,Color(ImGuiCol_Border));
        const float marker=std::floor(opacityMin.x+1+c.w*(opacityMax.x-opacityMin.x-3));
        VUI::Fill(draw,ImVec2(marker-1,opacityMin.y),ImVec2(marker+2,opacityMax.y),black);
        VUI::Fill(draw,ImVec2(marker,opacityMin.y),ImVec2(marker+1,opacityMax.y),white);
        PopupOutline(w,false);
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(); ImGui::PopStyleVar(3);
    ImGui::PopID(); return changed;
}
bool Tab(const char* id,const char* label,bool selected,float width) {
    auto t=Lower(label); auto ts=ImGui::CalcTextSize(t.c_str()); if(width<=0) width=ts.x+16;
    bool p=ImGui::InvisibleButton(id,ImVec2(width,27)); auto a=Pixel(ImGui::GetItemRectMin()), b=Pixel(ImGui::GetItemRectMax());
    auto d=ImGui::GetWindowDrawList(); PaintText(d,ImVec2(a.x+8,a.y+4),selected?Active():Color(ImGui::IsItemHovered()?ImGuiCol_Text:ImGuiCol_TextDisabled),t.c_str());
    float h=selected?static_cast<float>(ActiveTheme().tab_underline_px):1;
    VUI::Fill(d,ImVec2(a.x+3,b.y-h),ImVec2(b.x-3,b.y),Color(selected?ImGuiCol_CheckMark:ImGuiCol_Border)); return p;
}
static void GroupOutline(ImDrawList* d,ImVec2 min,ImVec2 max) {
    // tweak this single constant for the live-accent tint (0.15-0.25 is subtle).
    constexpr float accentTint=0.20f;
    const ImVec4 accent=ActiveTheme().colors[ImGuiCol_CheckMark]; // live RGB, every draw.
    const auto border=ImGui::GetStyleColorVec4(ImGuiCol_Border);
    const float grey=std::clamp((border.x+border.y+border.z)/3.0f,0.10f,0.22f);
    ImVec4 color=ImLerp(ImVec4(grey,grey,grey,accent.w),accent,accentTint);
    // cap bright/white accents while retaining their own alpha.
    color.x=std::clamp(color.x,0.10f,0.28f);
    color.y=std::clamp(color.y,0.10f,0.28f);
    color.z=std::clamp(color.z,0.10f,0.28f);
    const ImU32 packed=ImGui::GetColorU32(color);
    min=Pixel(min); max=Pixel(max);
    if(max.x<=min.x || max.y<=min.y) return;
    // four crisp 1px strips; sides exclude corners to avoid double-blended alpha.
    d->AddRectFilled(min,ImVec2(max.x,min.y+1),packed);
    if(max.y-min.y>1) d->AddRectFilled(ImVec2(min.x,max.y-1),max,packed);
    if(max.y-min.y>2) {
        d->AddRectFilled(ImVec2(min.x,min.y+1),ImVec2(min.x+1,max.y-1),packed);
        if(max.x-min.x>1) d->AddRectFilled(ImVec2(max.x-1,min.y+1),ImVec2(max.x,max.y-1),packed);
    }
}
void GroupBorder(ImDrawList* d,const char* label,ImVec2 min,ImVec2 max,bool fill) {
    min=Pixel(min); max=Pixel(max); auto t=Lower(label); auto ts=ImGui::CalcTextSize(t.c_str()); const auto& skin=ActiveTheme();
    if(fill) VUI::Fill(d,min,max,Color(ImGuiCol_ChildBg));
    GroupOutline(d,min,max); float x=skin.label_centered?std::floor((min.x+max.x-ts.x-(skin.accent_tick?8:0))/2):min.x+10;
    VUI::Fill(d,ImVec2(x-4,min.y-7),ImVec2(x+ts.x+5+(skin.accent_tick?8:0),min.y+8),Color(ImGuiCol_ChildBg));
    if(skin.accent_tick) { VUI::Fill(d,ImVec2(x,min.y-2),ImVec2(x+2,min.y+3),Color(ImGuiCol_CheckMark)); x+=8; }
    PaintText(d,ImVec2(x,min.y-7),Color(ImGuiCol_Text),t.c_str());
}
bool BeginGroup(const char* label,ImVec2 size) {
    ImGui::PushID(label); ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(8,8));
    const bool v=ImGui::BeginChild("##group",Pixel(size),ImGuiChildFlags_AlwaysUseWindowPadding | (size.y==0?ImGuiChildFlags_AutoResizeY:ImGuiChildFlags_None),ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    auto* w=ImGui::GetCurrentWindow();
    w->StateStorage.SetInt(ImHashStr("##group.header"),1);
    w->StateStorage.SetInt(ImHashStr("##group.kind"),static_cast<int>(ImHashStr(label)));
    DrawGroupLabel(w->DrawList,w->Pos,ImVec2(w->Pos.x+w->Size.x,w->Pos.y+w->Size.y),label);
    ImGui::SetCursorScreenPos(Pixel(ImVec2(w->Pos.x+8,w->Pos.y+19-w->Scroll.y)));
    return v;
}
void EndGroup() { Scrollbar(); ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopID(); }
void DrawWindow(ImDrawList* d,ImVec2 a,ImVec2 b) {
    a=Pixel(a); b=Pixel(b); const auto& t=ActiveTheme(); auto top=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg), bottom=top;
    bottom.x=std::min(1.0f,top.x+t.gradient_lift); bottom.y=std::min(1.0f,top.y+t.gradient_lift); bottom.z=std::min(1.0f,top.z+t.gradient_lift);
    VUI::Gradient(d,a,b,ImGui::GetColorU32(top),ImGui::GetColorU32(top),ImGui::GetColorU32(bottom),ImGui::GetColorU32(bottom));
    VUI::Rect(d,a,ImVec2(b.x-1,b.y-1),Color(ImGuiCol_Border));
    if(t.scanlines) for(float y=a.y+2;y<b.y;y+=3) VUI::Fill(d,ImVec2(a.x+1,y),ImVec2(b.x-1,y+1),Color(ImGuiCol_Border,0.18f));
}
void NameTab(ImDrawList* d,ImVec2 a,float width,const char* name) {
    a=Pixel(a); const auto& t=ActiveTheme();
    constexpr float tabWidth=142,tabHeight=22,cornerRadius=5,gap=8;
    const float x=std::floor(a.x+(width-tabWidth)*0.5f),y=a.y-tabHeight;
    const auto outlinePath=[&](float inset) {
        const float left=x+inset,right=x+tabWidth-inset,top=y+inset,bottom=a.y-inset;
        const float notch=t.name_tab_notched?6.0f:0.0f,radius=cornerRadius-inset;
        d->PathLineTo(ImVec2(left+notch,top));
        d->PathLineTo(ImVec2(right-radius,top));
        d->PathArcTo(ImVec2(right-radius,top+radius),radius,-IM_PI*0.5f,0,6);
        d->PathLineTo(ImVec2(right,bottom));
        d->PathLineTo(ImVec2(left,bottom));
        d->PathLineTo(ImVec2(left,top+notch));
    };
    outlinePath(0); d->PathFillConvex(Color(ImGuiCol_WindowBg));
    outlinePath(0.5f); d->PathStroke(Color(ImGuiCol_Border),ImDrawFlags_Closed,1.0f);

    const ImVec2 nameSize=ImGui::CalcTextSize(name),versionSize=ImGui::CalcTextSize("v0.1");
    const float contentWidth=nameSize.x+gap+1+gap+versionSize.x;
    const float contentX=std::floor(x+(tabWidth-contentWidth)*0.5f);
    PaintText(d,ImVec2(contentX,y+(tabHeight-nameSize.y)*0.5f),Active(),name);
    const float separatorX=contentX+nameSize.x+gap;
    // read the live menu accent on every draw; the separator retains its alpha.
    Fill(d,ImVec2(separatorX,y+6),ImVec2(separatorX+1,y+tabHeight-6),
        ImGui::GetColorU32(t.colors[ImGuiCol_CheckMark]));
    PaintText(d,ImVec2(separatorX+1+gap,y+(tabHeight-versionSize.y)*0.5f),
        Color(ImGuiCol_TextDisabled),"v0.1");
}
void Progress(ImDrawList* d,ImVec2 a,float width,float f,bool indeterminate) {
    a=Pixel(a); VUI::Fill(d,a,ImVec2(a.x+std::floor(width),a.y+2),Color(ImGuiCol_Border));
    float start=0, end=std::clamp(f,0.0f,1.0f);
    if(indeterminate) { start=static_cast<float>(std::fmod(ImGui::GetTime()*0.5,1.0))*0.75f; end=start+0.25f; }
    VUI::Fill(d,ImVec2(std::floor(a.x+width*start),a.y),ImVec2(std::floor(a.x+width*end),a.y+2),Color(ImGuiCol_SliderGrab));
}
void FinishFrame() {
    // snap generated ImGui geometry too (inputs, popup chrome and scrollbars).
    // texture UVs and image data are untouched.
    auto& g=*GImGui;
    for(auto* w:g.Windows) if(w->Active && !w->Hidden && !w->SkipItems &&
        (w->Flags&(ImGuiWindowFlags_Popup|ImGuiWindowFlags_Tooltip)) &&
        !(w->Flags&ImGuiWindowFlags_NoBackground) &&
        w->StateStorage.GetInt(ImHashStr("##popup.outlined.frame"),-1)!=g.FrameCount)
        PopupOutline(w,false);
    for(auto* w:g.Windows) if(w->Active) for(auto& v:w->DrawList->VtxBuffer) v.pos=Pixel(v.pos);
}
void SetSearch(const char* s) { search=Lower(s); }
bool MatchesSearch(const char* s) { return search.empty() || Lower(s).find(search)!=std::string::npos; }
}

namespace VUI {
ImU32 ActiveText() { return Active(); }
bool Tab(const char* s,bool selected,float width) { return Tab(s,s,selected,width); }
bool ColorSwatch(const char* id,ImVec4& c,const ImVec4* preview) { return ColorPopup(id,c,preview); }
bool InputInt(const char* s,int* v,int a,int b,ImGuiInputTextFlags f) {
    ImGui::PushID(s); const auto l=Label(s); bool r=ImGui::InputInt(l.c_str(),v,a,b,f); ImGui::PopID(); return r;
}
bool InputScalar(const char* s,ImGuiDataType t,void* v,const void* a,const void* b,const char* fmt,ImGuiInputTextFlags f) {
    ImGui::PushID(s); const auto l=Label(s); bool r=ImGui::InputScalar(l.c_str(),t,v,a,b,fmt,f); ImGui::PopID(); return r;
}
void Rect(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float,ImDrawFlags,float width) {
    a=Pixel(a); b=Pixel(b); float w=std::max(1.0f,std::floor(width));
    Fill(d,a,ImVec2(b.x,a.y+w),c); Fill(d,ImVec2(a.x,b.y-w),b,c);
    Fill(d,a,ImVec2(a.x+w,b.y),c); Fill(d,ImVec2(b.x-w,a.y),b,c);
}
void Fill(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float,ImDrawFlags) { d->AddRectFilled(Pixel(a),Pixel(b),c); }
void Line(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 c,float width) {
    a=Pixel(a); b=Pixel(b); const float w=std::max(1.0f,std::floor(width));
    if(a.y==b.y) Fill(d,ImVec2(std::min(a.x,b.x),a.y),ImVec2(std::max(a.x,b.x),a.y+w),c);
    else if(a.x==b.x) Fill(d,ImVec2(a.x,std::min(a.y,b.y)),ImVec2(a.x+w,std::max(a.y,b.y)),c);
    else d->AddLine(a,b,c,w);
}
void Gradient(ImDrawList* d,ImVec2 a,ImVec2 b,ImU32 x,ImU32 y,ImU32 z,ImU32 v) { d->AddRectFilledMultiColor(Pixel(a),Pixel(b),x,y,z,v); }
void Image(ImDrawList* d,ImTextureRef t,ImVec2 a,ImVec2 b,ImVec2 u,ImVec2 v,ImU32 c) { d->AddImage(t,Pixel(a),Pixel(b),u,v,c); }
void Image(ImDrawList* d,ImTextureRef t,ImVec2 a,ImVec2 b,ImVec2 u,ImVec2 v) { Image(d,t,a,b,u,v,ImGui::GetColorU32(ActiveTheme().imageTint)); }
void DrawGroupLabel(ImDrawList* d,ImVec2 a,ImVec2 b,const char* label) {
    a=Pixel(a); b=Pixel(b); const auto l=Lower(label); const auto& t=ActiveTheme();
    Fill(d,ImVec2(a.x,a.y+7),b,Color(ImGuiCol_ChildBg)); GroupOutline(d,ImVec2(a.x,a.y+7),b);
    const float tw=ImGui::CalcTextSize(l.c_str()).x, tick=t.accent_tick?7.0f:0;
    const float x=t.label_centered?a.x+(b.x-a.x-tw-tick)/2:a.x+10;
    Fill(d,ImVec2(x-4,a.y),ImVec2(x+tw+tick+4,a.y+14),Color(ImGuiCol_ChildBg));
    if(t.accent_tick) Fill(d,ImVec2(x,a.y+5),ImVec2(x+2,a.y+10),Color(ImGuiCol_CheckMark));
    PaintText(d,ImVec2(x+tick,a.y),Color(ImGuiCol_Text),l.c_str());
}
void Scrollbar() {
    auto* w=ImGui::GetCurrentWindow(); if(w->SkipItems || w->ScrollMax.y<=0.5f || (w->Flags & ImGuiWindowFlags_NoScrollWithMouse)) return;
    if(w->StateStorage.GetInt(ImGui::GetID("##scroll_frame"),-1)==ImGui::GetFrameCount()) return;
    w->StateStorage.SetInt(ImGui::GetID("##scroll_frame"),ImGui::GetFrameCount());
    const auto preceding=GImGui->LastItemData;
    const float top=w->StateStorage.GetInt(ImHashStr("##group.header"))?w->Pos.y+20:w->InnerRect.Min.y+2;
    const float bottom=w->InnerRect.Max.y-2,x=w->Pos.x+w->Size.x-5;
    const float height=std::max(1.0f,bottom-top),visible=w->InnerRect.GetHeight();
    const ImGuiID id=w->GetID("##thin_scroll");
    ImS64 scroll=static_cast<ImS64>(w->Scroll.y);
    w->DrawList->PushClipRect(w->OuterRectClipped.Min,w->OuterRectClipped.Max,false);
    // use native thumb dragging without submitting a layout item or a second bar.
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarPadding,0);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize,14);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding,0);
    for(ImGuiCol token:{ImGuiCol_ScrollbarBg,ImGuiCol_ScrollbarGrab,ImGuiCol_ScrollbarGrabHovered,ImGuiCol_ScrollbarGrabActive})
        ImGui::PushStyleColor(token,ImVec4(0,0,0,0));
    const bool held=ImGui::ScrollbarEx(ImRect(ImVec2(x-2,top),ImVec2(x+4,bottom)),id,ImGuiAxis_Y,
        &scroll,static_cast<ImS64>(visible),static_cast<ImS64>(visible+std::ceil(w->ScrollMax.y)));
    ImGui::PopStyleColor(4); ImGui::PopStyleVar(3);
    if (scroll!=static_cast<ImS64>(w->Scroll.y)) ImGui::SetScrollY(static_cast<float>(scroll));
    const float thumb=std::clamp(height*visible/(visible+w->ScrollMax.y),std::min(14.0f,height),height);
    const float y=top+(height-thumb)*std::clamp(static_cast<float>(scroll)/w->ScrollMax.y,0.0f,1.0f);
    auto grab=ImGui::GetStyleColorVec4(ImGuiCol_ScrollbarGrab);
    if (held || ImGui::IsMouseHoveringRect(ImVec2(x-2,top),ImVec2(x+4,bottom)))
        grab=ImLerp(grab,ImLerp(ActiveTheme().colors[ImGuiCol_CheckMark],ImVec4(1,1,1,grab.w),0.3f),0.25f);
    Fill(w->DrawList,ImVec2(x,top),ImVec2(x+2,bottom),Color(ImGuiCol_ScrollbarBg));
    Fill(w->DrawList,ImVec2(x,y),ImVec2(x+2,y+thumb),ImGui::GetColorU32(grab));
    w->DrawList->PopClipRect(); GImGui->LastItemData=preceding;
}
}
namespace MenuUI {
void BeginCompactContent() {}
void EndCompactContent() {}
void BeginTwoColumnGrid(const char* id) {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(4,0));
    ImGui::BeginTable(id,2,ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX);
    ImGui::TableSetupColumn("##left"); ImGui::TableSetupColumn("##right"); ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
}
void NextGridColumn() { ImGui::TableSetColumnIndex(1); }
void EndTwoColumnGrid() { ImGui::EndTable(); ImGui::PopStyleVar(); }
bool BeginCard(const char* id,const char* title) { ImGui::PushID(id); return VUI::BeginGroup(title); }
void EndCard() { VUI::EndGroup(); ImGui::PopID(); ImGui::Dummy(ImVec2(0,3)); }
bool BeginSizedCard(const char* id,const char* title,const ImVec2& size,ImGuiWindowFlags) { ImGui::PushID(id); return VUI::BeginGroup(title,size); }
void EndSizedCard() { VUI::EndGroup(); ImGui::PopID(); }
bool SliderFloat(const char* id,const char* l,float* v,float a,float b,const char* f) { ImGui::PushID(id); ImGui::SetNextItemWidth(-FLT_MIN); bool r=VUI::SliderFloat(l,v,a,b,f); ImGui::PopID(); return r; }
float RightAlignedControlX(float width,float reserve) { return std::max(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-width-reserve); }
bool ColorRow(const char* id,const char* label,ImVec4& c,const ImVec4* preview) {
    // one layout and picker for accent, ESP, chams, and theme colours.
    ImGui::PushID(id);
    VUI::TextDisabled("%s",label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(RightAlignedControlX(12));
    const bool changed=VUI::ColorPopup("##color",c,preview);
    ImGui::PopID();
    return changed;
}
}
