#pragma once
#include <d3d11.h>
#include <wrl/client.h>

namespace Chams::Detail
{
    // bit zero is the native colour-pass stencil exclusion. The temporary
    // player mask uses bit seven and is cleared again before the list retires.
    inline constexpr UINT PlayerMaskBit=0x80;
    enum class MaskStage { Mark, Hidden, Clear, Depth };

    inline D3D11_DEPTH_STENCIL_DESC MaskDepth(MaskStage stage,bool reverseDepth)
    {
        D3D11_DEPTH_STENCIL_DESC d{};
        d.DepthEnable=stage!=MaskStage::Hidden;
        d.DepthWriteMask=stage==MaskStage::Depth?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc=reverseDepth?D3D11_COMPARISON_GREATER_EQUAL:D3D11_COMPARISON_LESS_EQUAL;
        d.StencilEnable=TRUE;
        d.StencilReadMask=stage==MaskStage::Hidden?PlayerMaskBit|1:1;
        d.StencilWriteMask=stage==MaskStage::Hidden || stage==MaskStage::Depth?0:PlayerMaskBit;
        d.FrontFace.StencilFunc=stage==MaskStage::Hidden?D3D11_COMPARISON_EQUAL:D3D11_COMPARISON_NOT_EQUAL;
        d.FrontFace.StencilFailOp=d.FrontFace.StencilDepthFailOp=D3D11_STENCIL_OP_KEEP;
        d.FrontFace.StencilPassOp=stage==MaskStage::Hidden || stage==MaskStage::Depth?D3D11_STENCIL_OP_KEEP:D3D11_STENCIL_OP_REPLACE;
        d.BackFace=d.FrontFace;
        return d;
    }
    inline UINT MaskReference(MaskStage stage)
    {
        return stage==MaskStage::Hidden?0:stage==MaskStage::Mark?PlayerMaskBit|3:3;
    }
    inline D3D11_BLEND_DESC MaskBlend()
    {
        D3D11_BLEND_DESC d{};
        // zero writes on every target; stencil coverage must not depend on
        // ghost opacity, Fresnel or additive blending.
        for(auto& target:d.RenderTarget) {
            target.SrcBlend=target.SrcBlendAlpha=D3D11_BLEND_ONE;
            target.DestBlend=target.DestBlendAlpha=D3D11_BLEND_ZERO;
            target.BlendOp=target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        }
        return d;
    }
    struct MaskStates
    {
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mark[2],clear[2],depth[2],hidden;
        Microsoft::WRL::ComPtr<ID3D11BlendState> noColour;
        bool Initialize(ID3D11Device* device)
        {
            if(!device) return false;
            for(int reverse=0;reverse<2;++reverse) {
                auto d=MaskDepth(MaskStage::Mark,reverse!=0);
                if(FAILED(device->CreateDepthStencilState(&d,mark[reverse].GetAddressOf()))) return false;
                d=MaskDepth(MaskStage::Clear,reverse!=0);
                if(FAILED(device->CreateDepthStencilState(&d,clear[reverse].GetAddressOf()))) return false;
                d=MaskDepth(MaskStage::Depth,reverse!=0);
                if(FAILED(device->CreateDepthStencilState(&d,depth[reverse].GetAddressOf()))) return false;
            }
            auto d=MaskDepth(MaskStage::Hidden,true);
            auto b=MaskBlend();
            return SUCCEEDED(device->CreateDepthStencilState(&d,hidden.GetAddressOf())) &&
                SUCCEEDED(device->CreateBlendState(&b,noColour.GetAddressOf()));
        }
        void Reset()
        {
            for(auto& state:mark) state.Reset();
            for(auto& state:clear) state.Reset();
            for(auto& state:depth) state.Reset();
            hidden.Reset();noColour.Reset();
        }
    };
}
