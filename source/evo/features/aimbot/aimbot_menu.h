#pragma once
#include "aimbot.h"
#include "../../menu/shared/widgets.h"
#include <Windows.h>
#include <algorithm>
namespace AimbotMenu {
    inline std::string KeyName(int key) {
        switch(key) {case 0:return "none";case 1:return "m1";case 2:return "m2";
            case 4:return "m3";case 5:return "m4";case 6:return "m5";}
        char name[64]{};UINT scan=MapVirtualKeyA(key,MAPVK_VK_TO_VSC);
        if(key==VK_LEFT || key==VK_RIGHT || key==VK_UP || key==VK_DOWN || key==VK_RCONTROL ||
           key==VK_RMENU || key==VK_INSERT || key==VK_DELETE || key==VK_HOME || key==VK_END ||
           key==VK_PRIOR || key==VK_NEXT || key==VK_DIVIDE) scan|=0x100;
        if(GetKeyNameTextA(LONG(scan<<16),name,64)) return VUI::Lower(name);
        return "key "+std::to_string(key);
    }
    inline void Bind(Config::aim_mode_t& bot) {
        static std::array<bool,256> previous{};
        ImGui::SameLine(0,8);
        const auto fullName=KeyName(bot.key);
        const auto text=Aimbot::capturingKey?std::string("?"):bot.key==0?std::string("-"):
            fullName.size()<=3?fullName:fullName.substr(0,2);
        const auto label="["+text+"]";
        const float width=std::max(28.0f,ImGui::CalcTextSize(label.c_str()).x+6.0f);
        if(VUI::Button((label+"##aim_bind").c_str(),ImVec2(width,17))) {
            Aimbot::capturingKey=true;
            for(int k=1;k<256;++k) previous[k]=(GetAsyncKeyState(k)&0x8000)!=0;
        }
        const bool hovered=ImGui::IsItemHovered();
        if(VUI::BeginContextPopup("##aim_bind_mode")) {
            constexpr const char* modes[]{"always","hold","toggle"};
            for(int i=0;i<3;++i) if(VUI::Selectable(modes[i],bot.activationMode==i)) {
                bot.activationMode=i;Aimbot::capturingKey=false;ImGui::CloseCurrentPopup();
            }
            VUI::EndContextPopup();
        }
        if(hovered) VUI::SetTooltip("%s",fullName.c_str());
        if(Aimbot::capturingKey) for(int k=1;k<256;++k) {
            const bool down=(GetAsyncKeyState(k)&0x8000)!=0;
            if(down && !previous[k]) {
                bot.key=k==VK_ESCAPE || k==VK_DELETE?0:k;
                Aimbot::capturingKey=false;break;
            }
            previous[k]=down;
        }
    }
}
inline void RenderAimbotSettings() {
    auto& a=Config::aimbot;auto& bot=a.legit;
    const float height=std::max(1.0f,ImGui::GetContentRegionAvail().y);
    constexpr float legitHeight=204,panelGap=8;
    MenuUI::BeginTwoColumnGrid("##aim_columns");
    const ImVec2 leftStart=ImGui::GetCursorScreenPos();
    if(VUI::BeginGroup("legit",ImVec2(0,legitHeight))) {
        VUI::Checkbox("enabled",&bot.enabled);AimbotMenu::Bind(bot);
        ImGui::SetNextItemWidth(-1);VUI::SliderFloat("field of view",&bot.fov,0.1f,30,"%.1f deg");
        ImGui::SetNextItemWidth(-1);VUI::SliderFloat("smoothing",&bot.smoothing,1,20,"%.1fx");
        constexpr const char* names[]{"head","neck","chest","stomach / pelvis","arms","legs / feet"};
        std::string selected;
        for(int i=0;i<6;++i) if(bot.hitboxes&(1u<<i)) {if(!selected.empty()) selected+=", ";selected+=names[i];}
        if(selected.empty()) selected="none";
        ImGui::SetNextItemWidth(-1);
        if(VUI::BeginCombo("aim hitboxes",selected.c_str())) {
            for(int i=0;i<6;++i) if(VUI::Selectable(names[i],(bot.hitboxes&(1u<<i))!=0,ImGuiSelectableFlags_DontClosePopups)) bot.hitboxes^=1u<<i;
            VUI::EndCombo();
        }
        VUI::Checkbox("visualise aim points",&bot.aimPoints);
    }
    VUI::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(leftStart.x,leftStart.y+legitHeight+panelGap));
    if(VUI::BeginGroup("backtrack",ImVec2(0,std::max(1.0f,height-legitHeight-panelGap)))) {
        VUI::Checkbox("backtrack",&bot.backtrack);
    }
    VUI::EndGroup();MenuUI::NextGridColumn();
    if(VUI::BeginGroup("debug",ImVec2(0,height))) {
        VUI::Checkbox("indicators",&a.debug);
        if(a.debug && Aimbot::status.load()==Aimbot::Status::Ready) {
            VUI::TextDisabled("activation: %s",Aimbot::bindActive.load()?"active (aim paused in menu)":"inactive");
            VUI::TextDisabled("window: %d / %d | records: %d",Aimbot::effectiveWindow.load(),Aimbot::historyWindow.load(),Aimbot::recordCount.load());
            VUI::TextDisabled("frame / record: %d / %d",Aimbot::historyTick.load(),Aimbot::newestTick.load());
            VUI::TextDisabled("captures / commands / aim: %llu / %llu / %llu",Aimbot::captures.load(),Aimbot::commands.load(),Aimbot::aimUpdates.load());
            VUI::TextDisabled("interp writes: %llu | ghost draws: %llu",Aimbot::rewindShots.load(),Aimbot::ghostDraws.load());
            VUI::TextDisabled("shot: %s",Aimbot::lastShot.load());
            if(Aimbot::lastShotTick.load()>=0)
                VUI::TextDisabled("shot tick: %d | age: %d",Aimbot::lastShotTick.load(),Aimbot::lastShotAge.load());
            VUI::TextDisabled("history: %s",Aimbot::historyBinding.load());
        } else if(a.debug) {
            VUI::TextWrapped("backtrack unavailable");VUI::TextWrapped("%s",Aimbot::failureReason.load());
        }
    }
    VUI::EndGroup();MenuUI::EndTwoColumnGrid();
}
