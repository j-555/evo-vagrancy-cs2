#pragma once

#include <imgui.h>
#include <cfloat>
#include <cmath>
#include <span>
#include <algorithm>
#include "../../config/config.h"
#include "../../utils/math/vector/vector.h"

namespace PlayerNames::Detail
{
    inline constexpr float nameFontSize=11.0f;
    struct Matrix
    {
        float m[4][4]{};
    };

    struct Label
    {
        Vector_t aboveHead{};
        Vector_t feet{};
        char name[128]{};
        Vector_t corners[8]{};
        int health=100;
        int slot=0;
        std::uint32_t pawnKey=0xffffffff;
        float displayedHealth=-1;
        bool hasFeet=false;
    };

    struct HealthAnimation
    {
        std::uint32_t pawnKey=0xffffffff;
        float value=100;
        int frame=-2;
        float Update(std::uint32_t key,int health,float dt,int currentFrame)
        {
            const float target=float(std::clamp(health,0,100));
            if(key!=pawnKey || frame!=currentFrame-1 || target>=value) value=target;
            else {
                // smooth only damage, independently of camera/box coordinates.
                value+=(target-value)*(1-std::exp(-16.0f*std::max(0.0f,dt)));
                if(value-target<0.05f) value=target;
            }
            pawnKey=key;frame=currentFrame;return value;
        }
    };

    inline bool Project(const Matrix& matrix, const Vector_t& world, ImVec2 size, ImVec2& screen, bool clip=true)
    {
        if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x <= 0 || size.y <= 0 ||
            !std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z))
            return false;
        const auto row = [&](int i) {
            return matrix.m[i][0]*world.x + matrix.m[i][1]*world.y + matrix.m[i][2]*world.z + matrix.m[i][3];
        };
        const float w=row(3),x=row(0),y=row(1);
        if (!std::isfinite(w) || !std::isfinite(x) || !std::isfinite(y) || w <= 0.001f)
            return false;
        const float nx=x/w,ny=y/w;
        if (clip && (nx < -1 || nx > 1 || ny < -1 || ny > 1))
            return false;
        screen=ImVec2((nx+1)*size.x*0.5f,(1-ny)*size.y*0.5f);
        return true;
    }

    // the reference uses all eight collision corners, transformed by nodeToWorld.
    // this keeps labels and the bar aligned with crouching/rotated player bounds.
    inline Vector_t Transform(const Vector_t& p,const Vector_t& position,const float* q)
    {
        const float x=q[0],y=q[1],z=q[2],w=q[3];
        return Vector_t(
            (1-2*(y*y+z*z))*p.x+2*(x*y-w*z)*p.y+2*(x*z+w*y)*p.z+position.x,
            2*(x*y+w*z)*p.x+(1-2*(x*x+z*z))*p.y+2*(y*z-w*x)*p.z+position.y,
            2*(x*z-w*y)*p.x+2*(y*z+w*x)*p.y+(1-2*(x*x+y*y))*p.z+position.z);
    }
    inline bool Bounds(const Matrix& matrix,const Label& label,ImVec2 size,ImVec2& min,ImVec2& max)
    {
        min=ImVec2(FLT_MAX,FLT_MAX); max=ImVec2(-FLT_MAX,-FLT_MAX);
        for(const auto& corner:label.corners) {
            ImVec2 p;
            if(!Project(matrix,corner,size,p,false)) return false;
            min.x=std::min(min.x,p.x); min.y=std::min(min.y,p.y);
            max.x=std::max(max.x,p.x); max.y=std::max(max.y,p.y);
        }
        if(max.x<0 || min.x>size.x || max.y<0 || min.y>size.y ||
            max.x-min.x<1 || max.y-min.y<1) return false;
        min=ImVec2(std::floor(min.x),std::floor(min.y));
        max=ImVec2(std::floor(max.x),std::floor(max.y));
        return true;
    }

    inline void Draw(ImDrawList* draw, ImFont* menuFont, float fontSize,
        ImVec2 viewportPos, ImVec2 viewportSize, const Matrix& matrix, std::span<const Label> labels)
    {
        if (!draw || !menuFont)
            return;
        for (const auto& label:labels)
        {
            if (!label.name[0]) continue;
            ImVec2 head;
            if (!Project(matrix,label.aboveHead,viewportSize,head)) continue;
            const ImVec2 textSize=menuFont->CalcTextSizeA(fontSize,FLT_MAX,0,label.name);
            const ImVec2 pos(std::floor(viewportPos.x+head.x-textSize.x*0.5f),
                std::floor(viewportPos.y+head.y-textSize.y-1));
            // The full outline uses eight neighbours with fading opacity.
            int stroke=0;
            for (const ImVec2 offset: {ImVec2(-1,-1),ImVec2(-1,1),ImVec2(1,-1),ImVec2(1,1),
                ImVec2(0,1),ImVec2(1,0),ImVec2(0,-1),ImVec2(-1,0)})
                draw->AddText(menuFont,fontSize,ImVec2(pos.x+offset.x,pos.y+offset.y),
                    IM_COL32(0,0,0,static_cast<int>(150*(1-stroke++/8.0f))),label.name);
            draw->AddText(menuFont,fontSize,pos,IM_COL32(255,255,255,220),label.name);
        }
    }

    inline void OutlinedText(ImDrawList* draw,ImFont* font,ImVec2 pos,const char* text,bool fadeOutline=false,
        ImU32 textColor=IM_COL32(255,255,255,220))
    {
        const float opacity=std::min(1.0f,float((textColor>>IM_COL32_A_SHIFT)&255)/220.0f);
        int stroke=0;
        for(const auto offset:{ImVec2(-1,-1),ImVec2(-1,1),ImVec2(1,-1),ImVec2(1,1),
            ImVec2(0,1),ImVec2(1,0),ImVec2(0,-1),ImVec2(-1,0)})
            draw->AddText(font,nameFontSize,{pos.x+offset.x,pos.y+offset.y},
                IM_COL32(0,0,0,int(opacity*(fadeOutline?150*(1-stroke++/8.0f):180))),text);
        draw->AddText(font,nameFontSize,pos,textColor,text);
    }

    struct EspPlacement { float barX=0,top=0,bottom=0; };
    inline EspPlacement PlaceBar(const Matrix&,const Label&,ImVec2,ImVec2,
        ImVec2 min,ImVec2 max)
    {
        EspPlacement place{};
        place.top=min.y;place.bottom=max.y;
        // The left-side bar is one pixel wide at bbox.min.x - 7, with
        // a one-pixel expanded backing on both sides.
        place.barX=std::floor(min.x-8);
        return place;
    }

    inline void DrawVisuals(ImDrawList* draw,ImFont* font,ImVec2 origin,ImVec2 size,
        const Matrix& matrix,std::span<const Label> labels,const Config::visuals_t& settings)
    {
        if(!draw || !font || (!settings.box && !settings.name && !settings.health)) return;
        const auto color=[](const std::array<float,4>& c) {
            return ImGui::ColorConvertFloat4ToU32({c[0],c[1],c[2],c[3]});
        };
        for(const auto& label:labels) {
            ImVec2 min,max;
            if(!Bounds(matrix,label,size,min,max)) continue;
            min.x+=origin.x;min.y+=origin.y;max.x+=origin.x;max.y+=origin.y;
            if(settings.box) {
                // The 1px foreground rectangle has an inner and outer dark outline.
                const ImU32 outline=IM_COL32(0,0,0,static_cast<int>(settings.boxColor[3]*255));
                draw->AddRect({min.x+1,min.y+1},{max.x-1,max.y-1},outline,0,0,1);
                draw->AddRect({min.x-1,min.y-1},{max.x+1,max.y+1},outline,0,0,1);
                draw->AddRect(min,max,color(settings.boxColor),0,0,1);
            }
            if(settings.name && label.name[0]) {
                const auto textSize=font->CalcTextSizeA(nameFontSize,FLT_MAX,0,label.name);
                OutlinedText(draw,font,{std::floor((min.x+max.x-textSize.x)/2),min.y-12},label.name,true,color(settings.nameColor));
            }
            if(settings.health) {
                    const auto bar=PlaceBar(matrix,label,origin,size,min,max);
                    const float fraction=std::clamp(label.displayedHealth>=0 ? label.displayedHealth : float(label.health),0.0f,100.0f)/100.0f;
                    const float top=std::floor(bar.bottom-(bar.bottom-bar.top)*fraction);
                    const float x=bar.barX;
                    // The default background alpha is 120; the fill is 1px.
                    draw->AddRectFilled({x,bar.top-1},{x+3,bar.bottom+1},IM_COL32(0,0,0,120));
                    if(top<bar.bottom) {
                        const auto base=color(settings.healthColor);
                        if(settings.healthGradient) {
                            const auto end=color(settings.healthGradientColor);
                            draw->AddRectFilledMultiColor({x+1,top},{x+2,bar.bottom},end,end,base,base);
                        } else draw->AddRectFilled({x+1,top},{x+2,bar.bottom},base);
                    }
                    if(label.health>0 && label.health<100) {
                        char number[4]{};
                        if(label.health>=10) { number[0]=char('0'+label.health/10);number[1]=char('0'+label.health%10); }
                        else number[0]=char('0'+label.health);
                        const auto textSize=font->CalcTextSizeA(nameFontSize,FLT_MAX,0,number);
                        OutlinedText(draw,font,{std::floor(x+1.5f-textSize.x/2),std::floor(top-4.5f)},number);
                    }
            }
        }
    }
}
