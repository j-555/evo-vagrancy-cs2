#pragma once
#include "chams_draw.h"
#include <atomic>
#include <string_view>
namespace WorldVisuals::Detail
{
    enum class Kind { Skip, World, Sun, Cloud };
    // our own material prefix is randomized per session (see chams material
    // creation) so it never sits in the binary as a static signature.
    inline char g_ownTag[16]{};
    inline std::atomic<unsigned> g_ownTagLen{0};
    inline void SetOwnTag(const char* tag)
    {
        unsigned len = 0;
        while (len + 1 < sizeof(g_ownTag) && tag && tag[len])
        {
            g_ownTag[len] = tag[len];
            ++len;
        }
        g_ownTag[len] = '\0';
        g_ownTagLen.store(len, std::memory_order_release);
    }
    inline Kind Classify(std::string_view name)
    {
        if(name.empty()) return Kind::Skip;
        const unsigned tagLen = g_ownTagLen.load(std::memory_order_acquire);
        if(tagLen && name.size() >= tagLen &&
            name.compare(0, tagLen, g_ownTag, tagLen) == 0)
            return Kind::Skip;
        for(const auto token:{"sprays","stickers","patches","glass","blood","weapons","characters",
            "bombsite_","compmat_","_ignorez","skybox"})
            if(name.find(token)!=name.npos) return Kind::Skip;
        if(name.find("sun")!=name.npos) return Kind::Sun;
        if(name.find("cloud")!=name.npos) return Kind::Cloud;
        return Kind::World;
    }
    inline std::array<std::uint8_t,4> Tint(const std::array<std::uint8_t,4>& base,const std::array<float,4>& color)
    {
        // modulate the original colour, including its alpha, rather than replacing
        // material opacity or accumulating the tint across frames.
        auto result=base;
        for(size_t i=0;i<4;++i) result[i]=std::uint8_t(base[i]*std::clamp(color[i],0.0f,1.0f)+0.5f);
        return result;
    }
    inline std::array<float,3> SkyTint(const std::array<float,3>& base,const std::array<float,4>& color)
    {
        const float blend=std::clamp(color[3],0.0f,1.0f);
        auto result=base;
        for(size_t i=0;i<3;++i) result[i]=base[i]+(std::clamp(color[i],0.0f,1.0f)-base[i])*blend;
        return result;
    }
}
