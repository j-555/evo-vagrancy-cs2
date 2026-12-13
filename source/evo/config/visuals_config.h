#pragma once
#include "config.h"
#include "../../../external/json/json.hpp"
#include <algorithm>
#include <cmath>

namespace Config::VisualsJson
{
    using Json = nlohmann::json;
    inline Json Save(const visuals_t& value)
    {
        Json result{{"box",value.box},{"box_color",value.boxColor},{"name",value.name},{"name_color",value.nameColor},{"health",value.health},{"enemies_only",value.enemiesOnly},
            {"health_gradient",value.healthGradient},{"health_color",value.healthColor},
            {"health_gradient_color",value.healthGradientColor}};
        result["chams"]=Json::array();
        for (const auto& c:value.chams)
            result["chams"].push_back(Json{{"enabled",c.enabled},{"visible_material",c.visibleMaterial},
                {"occluded_material",c.occludedMaterial},{"occluded",c.occluded},
                {"visible_glow",c.visibleGlow},{"occluded_glow",c.occludedGlow},
                {"visible_color",c.visibleColor},{"occluded_color",c.occludedColor},
                {"visible_glow_color",c.visibleGlowColor},{"occluded_glow_color",c.occludedGlowColor}});
        const auto& w=value.world;
        result["world"]={{"enabled",w.enabled},{"lighting",w.lighting},{"sky",w.sky},{"exposure",w.exposure},
            {"world_color",w.worldColor},{"light_color",w.lightColor},{"sky_color",w.skyColor},
            {"sun_color",w.sunColor},{"cloud_color",w.cloudColor},{"brightness",w.brightness}};
        const auto& k=value.killEffect;
        result["kill_effect"]={{"enabled",k.enabled},{"custom_colour",k.customColour},{"type",k.type},{"color",k.color},
            {"duration",k.duration},{"size",k.size}};
        const auto& a=value.weather;
        result["weather"]={{"floating_particles",a.floatingParticles},{"stars",a.stars},
            {"floating_color",a.floatingColor},{"stars_color",a.starsColor},
            {"floating_density",a.floatingDensity}};
        const auto& p=value.postprocess;
        result["postprocess"]={{"chromatic_aberration",p.chromaticAberration},{"motion_blur",p.motionBlur},
            {"chromatic_pixels",p.chromaticPixels},{"blur_strength",p.blurStrength}};
        return result;
    }
    inline void Boolean(const Json& j,const char* key,bool& value)
    {
        auto p=j.find(key);
        if(p!=j.end() && p->is_boolean()) value=p->get<bool>();
    }
    inline void Material(const Json& j,const char* key,int& value)
    {
        auto p=j.find(key);
        if(p!=j.end() && p->is_number_integer()) {
            const auto v=p->get<double>();
            if(v>=0 && v<chamsMaterialCount && ValidChamsMaterial(static_cast<int>(v))) value=static_cast<int>(v);
        }
    }
    inline void Color(const Json& j,const char* key,std::array<float,4>& value)
    {
        auto p=j.find(key);
        if(p==j.end() || !p->is_array() || p->size()!=4) return;
        for(size_t i=0;i<4;++i) if((*p)[i].is_number()) {
            const double v=(*p)[i].get<double>();
            if(std::isfinite(v)) value[i]=static_cast<float>(std::clamp(v,0.0,1.0));
        }
    }
    inline void Number(const Json& j,const char* key,float& value,float low,float high)
    {
        auto p=j.find(key);
        if(p!=j.end() && p->is_number()) {
            const double v=p->get<double>();
            if(std::isfinite(v)) value=float(std::clamp(v,double(low),double(high)));
        }
    }
    inline void Choice(const Json& j,const char* key,int& value,int maximum)
    {
        auto p=j.find(key);
        if(p!=j.end() && p->is_number_integer()) {
            const double v=p->get<double>();
            if(v>=0 && v<=maximum) value=int(v);
        }
    }
    inline void Load(const Json& j,visuals_t& value)
    {
        value=visuals_t{};
        if(!j.is_object()) return;
        Boolean(j,"box",value.box); Color(j,"box_color",value.boxColor);
        Boolean(j,"name",value.name); Color(j,"name_color",value.nameColor); Boolean(j,"health",value.health);
        Boolean(j,"enemies_only",value.enemiesOnly); Boolean(j,"health_gradient",value.healthGradient);
        Color(j,"health_color",value.healthColor); Color(j,"health_gradient_color",value.healthGradientColor);
        if(auto p=j.find("world");p!=j.end() && p->is_object()) {
            auto& w=value.world;
            Boolean(*p,"enabled",w.enabled); Boolean(*p,"lighting",w.lighting);
            Boolean(*p,"sky",w.sky); Boolean(*p,"exposure",w.exposure);
            Color(*p,"world_color",w.worldColor); Color(*p,"light_color",w.lightColor);
            Color(*p,"sky_color",w.skyColor);             Color(*p,"sun_color",w.sunColor); Color(*p,"cloud_color",w.cloudColor);
            Number(*p,"brightness",w.brightness,0.1f,3.0f);
        }
        if(auto p=j.find("kill_effect");p!=j.end() && p->is_object()) {
            auto& k=value.killEffect;
            Boolean(*p,"enabled",k.enabled); Boolean(*p,"custom_colour",k.customColour);
            Choice(*p,"type",k.type,1); Color(*p,"color",k.color);
            // retired effect IDs must not activate a different preset.
            if(auto type=p->find("type");type!=p->end() && type->is_number_integer() && type->get<double>()>1)
                k.enabled=false;
            Number(*p,"duration",k.duration,0.4f,3.0f); Number(*p,"size",k.size,0.3f,2.0f);
        }
        if(auto p=j.find("weather");p!=j.end() && p->is_object()) {
            auto& w=value.weather;
            Boolean(*p,"floating_particles",w.floatingParticles);
            Boolean(*p,"stars",w.stars);
            Color(*p,"floating_color",w.floatingColor);Color(*p,"stars_color",w.starsColor);
            Number(*p,"floating_density",w.floatingDensity,0.25f,8);
        }
        if(auto p=j.find("postprocess");p!=j.end() && p->is_object()) {
            auto& e=value.postprocess;
            Boolean(*p,"chromatic_aberration",e.chromaticAberration);Boolean(*p,"motion_blur",e.motionBlur);
            Number(*p,"chromatic_pixels",e.chromaticPixels,0,6);Number(*p,"blur_strength",e.blurStrength,0,1);
        }
        auto list=j.find("chams");
        if(list==j.end() || !list->is_array()) return;
        for(size_t i=0;i<std::min(list->size(),value.chams.size());++i) {
            const auto& item=(*list)[i]; if(!item.is_object()) continue;
            auto& c=value.chams[i];
            Boolean(item,"enabled",c.enabled); Boolean(item,"occluded",c.occluded);
            Boolean(item,"visible_glow",c.visibleGlow); Boolean(item,"occluded_glow",c.occludedGlow);
            Material(item,"visible_material",c.visibleMaterial); Material(item,"occluded_material",c.occludedMaterial);
            Color(item,"visible_color",c.visibleColor); Color(item,"occluded_color",c.occludedColor);
            // legacy configs inherit the former shared glow colours until edited.
            c.visibleGlowColor=c.visibleColor; c.occludedGlowColor=c.occludedColor;
            Color(item,"visible_glow_color",c.visibleGlowColor); Color(item,"occluded_glow_color",c.occludedGlowColor);
        }
    }
}
