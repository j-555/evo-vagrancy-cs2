#pragma once
#include "../../config/config.h"
#include "../../menu/shared/widgets.h"
#include <algorithm>
#include "kill_effects_state.h"
#include "kill_effects.h"

inline void RenderVisualsSettings()
{
    const auto color=[](const char* id,const char* label,std::array<float,4>& value) {
        ImVec4 c(value[0],value[1],value[2],value[3]);
        MenuUI::ColorRow(id,label,c);
        value={c.x,c.y,c.z,c.w};
    };
    const auto material=[](const char* label,int& value) {
        const auto& names=Config::chamsMaterialNames;
        if(!Config::ValidChamsMaterial(value)) value=1;
        ImGui::SetNextItemWidth(-1);
        if(VUI::BeginCombo(label,names[value])) {
            for(int i=0;i<Config::chamsMaterialCount;++i) if(names[i] && VUI::Selectable(names[i],value==i)) {
                value=i; ImGui::CloseCurrentPopup();
            }
            VUI::EndCombo();
        }
    };
    const auto colorCheckbox=[](const char* label,bool& enabled,const char* id,std::array<float,4>& value,bool colorAvailable=true) {
        const float swatchX=ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x-12;
        VUI::Checkbox(label,&enabled);
        ImGui::SameLine(swatchX);
        ImGui::BeginDisabled(!colorAvailable);
        ImVec4 c(value[0],value[1],value[2],value[3]);
        if(VUI::ColorSwatch(id,c)) value={c.x,c.y,c.z,c.w};
        ImGui::EndDisabled();
    };
    static int page=0;
    if(VUI::Tab("##visuals_players","players",page==0)) page=0;
    ImGui::SameLine(0,6);
    if(VUI::Tab("##visuals_world","world",page==1)) page=1;
    ImGui::Dummy(ImVec2(0,4));
    // measure before entering the table: both columns share the same bottom.
    const float height=std::max(1.0f,ImGui::GetContentRegionAvail().y);
    constexpr float panelGap=8;
    if(page==1) {
        auto& w=Config::visuals.world;
        constexpr float topHeight=200;
        const float bottomHeight=std::max(1.0f,height-topHeight-panelGap);
        MenuUI::BeginTwoColumnGrid("##world_columns");
        const ImVec2 leftStart=ImGui::GetCursorScreenPos();
        if(VUI::BeginGroup("environment",ImVec2(0,topHeight))) {
            colorCheckbox("world modulation",w.enabled,"##world_color",w.worldColor);
            colorCheckbox("lighting modulation",w.lighting,"##light_color",w.lightColor);
            VUI::Checkbox("custom exposure",&w.exposure);
            ImGui::SetNextItemWidth(-1);
            VUI::SliderFloat("brightness",&w.brightness,0.1f,3.0f,"%.2fx");
        }
        VUI::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(leftStart.x,leftStart.y+topHeight+panelGap));
        if(VUI::BeginGroup("weather",ImVec2(0,bottomHeight))) {
            auto& a=Config::visuals.weather;
            colorCheckbox("floating particles",a.floatingParticles,"##floating_color",a.floatingColor,KillEffects::ColourAvailable());
            ImGui::SetNextItemWidth(-1);VUI::SliderFloat("particle density",&a.floatingDensity,.25f,8,"%.2fx");
            colorCheckbox("stars",a.stars,"##stars_color",a.starsColor);
            if(!KillEffects::WeatherAvailable()) VUI::TextDisabled("weather unavailable for this game build");
        }
        VUI::EndGroup();MenuUI::NextGridColumn();
        const ImVec2 rightStart=ImGui::GetCursorScreenPos();
        if(VUI::BeginGroup("sky",ImVec2(0,topHeight))) {
            colorCheckbox("sky modulation",w.sky,"##sky_color",w.skyColor);
            color("##sun_color","sun colour",w.sunColor);
            color("##cloud_color","cloud colour",w.cloudColor);
        }
        VUI::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(rightStart.x,rightStart.y+topHeight+panelGap));
        if(VUI::BeginGroup("post processing",ImVec2(0,bottomHeight))) {
            auto& e=Config::visuals.postprocess;
            VUI::Checkbox("chromatic aberration",&e.chromaticAberration);
            ImGui::SetNextItemWidth(-1);VUI::SliderFloat("separation",&e.chromaticPixels,0,6,"%.1fpx");
            VUI::Checkbox("motion blur",&e.motionBlur);
            ImGui::SetNextItemWidth(-1);VUI::SliderFloat("shutter strength",&e.blurStrength,0,1,"%.2f");
        }
        VUI::EndGroup();MenuUI::EndTwoColumnGrid();return;
    }
    MenuUI::BeginTwoColumnGrid("##visuals_columns");
    const ImVec2 leftStart=ImGui::GetCursorScreenPos();
    constexpr float playersHeight=142;
    if(VUI::BeginGroup("players",ImVec2(0,playersHeight))) {
        colorCheckbox("bounding box",Config::visuals.box,"##box_color",Config::visuals.boxColor);
        colorCheckbox("name",Config::visuals.name,"##name_color",Config::visuals.nameColor);
        VUI::Checkbox("enemies only",&Config::visuals.enemiesOnly);
        colorCheckbox("health bar",Config::visuals.health,"##health_color",Config::visuals.healthColor);
        colorCheckbox("health gradient",Config::visuals.healthGradient,"##health_gradient",Config::visuals.healthGradientColor);
    }
    VUI::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(leftStart.x,leftStart.y+playersHeight+panelGap));
    if(VUI::BeginGroup("kill effects",ImVec2(0,std::max(1.0f,height-playersHeight-panelGap)))) {
        auto& k=Config::visuals.killEffect;
        VUI::Checkbox("enabled",&k.enabled);
        k.type=std::clamp(k.type,0,KillEffects::Detail::effectCount-1);
        ImGui::SetNextItemWidth(-1);
        if(VUI::BeginCombo("effect",KillEffects::Detail::names[k.type])) {
            for(int i=0;i<KillEffects::Detail::effectCount;++i) if(VUI::Selectable(KillEffects::Detail::names[i],k.type==i)) {
                k.type=i;ImGui::CloseCurrentPopup();
            }
            VUI::EndCombo();
        }
        ImGui::BeginDisabled(!KillEffects::ColourAvailable());
        colorCheckbox("custom colour",k.customColour,"##kill_colour",k.color);
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(-1);VUI::SliderFloat("duration",&k.duration,0.4f,3.0f,"%.1fs");
        if(!KillEffects::Available()) VUI::TextDisabled("effects unavailable for this game build");
    }
    VUI::EndGroup(); MenuUI::NextGridColumn();
    static int target=0;
    if(VUI::BeginGroup("chams",ImVec2(0,height))) {
        constexpr const char* targets[]{"enemy","local player","arms","weapon"};
        ImGui::SetNextItemWidth(-1);
        if(VUI::BeginCombo("model",targets[target])) {
            for(int i=0;i<4;++i) if(VUI::Selectable(targets[i],target==i)) {
                target=i; ImGui::CloseCurrentPopup();
            }
            VUI::EndCombo();
        }
        ImGui::PushID(target);
        auto& c=Config::visuals.chams[target];
        VUI::Checkbox("enabled",&c.enabled);
        material("visible material",c.visibleMaterial);
        color("##visible_color","visible colour",c.visibleColor);
        colorCheckbox("visible glow",c.visibleGlow,"##visible_glow_color",c.visibleGlowColor);
        VUI::Checkbox("occluded pass",&c.occluded);
        if(c.occluded) {
            material("occluded material",c.occludedMaterial);
            color("##occluded_color","occluded colour",c.occludedColor);
            colorCheckbox("occluded glow",c.occludedGlow,"##occluded_glow_color",c.occludedGlowColor);
        }
        ImGui::PopID();
        ImGui::Dummy(ImVec2(0,6));ImGui::Separator();ImGui::Dummy(ImVec2(0,3));
        auto& h=Config::aimbot.history;
        colorCheckbox("history chams",h.enabled,"##history_color",h.color);
        VUI::Checkbox("history through walls",&h.occluded);
        ImGui::SetNextItemWidth(-1);
        if(!Config::ValidChamsMaterial(h.material) || !h.material) h.material=3;
        if(VUI::BeginCombo("history material",Config::chamsMaterialNames[h.material])) {
            for(int i=1;i<Config::chamsMaterialCount;++i)
                if(Config::ValidChamsMaterial(i) && VUI::Selectable(Config::chamsMaterialNames[i],h.material==i)) {
                    h.material=i;ImGui::CloseCurrentPopup();
                }
            VUI::EndCombo();
        }
    }
    VUI::EndGroup();MenuUI::EndTwoColumnGrid();
}
