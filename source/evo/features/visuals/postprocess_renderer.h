#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace PostProcess::Detail {
    using Microsoft::WRL::ComPtr;
    inline constexpr char shader[]=R"(
Texture2D currentFrame : register(t0);
Texture2D previousFrame : register(t1);
Texture2D flowFrame : register(t2);
SamplerState linearClamp : register(s0);
cbuffer Parameters : register(b0) { float2 inverseSize; float chromatic; float strength; float history; float initialFlow; float2 maximumMotion; };
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex VS(uint id : SV_VertexID) {
    Vertex v; v.uv=float2((id<<1)&2,id&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1); return v;
}
float Luma(float3 c) {return dot(c,float3(0.2126,0.7152,0.0722));}
float4 Downsample(Vertex v) : SV_Target {
    float3 c=0;
    [unroll] for(int y=-1;y<=1;y+=2) [unroll] for(int x=-1;x<=1;x+=2)
        c+=currentFrame.SampleLevel(linearClamp,v.uv+float2(x,y)*inverseSize*.25,0).rgb;
    return Luma(c*.25).xxxx;
}
float4 DownsampleFour(Vertex v) : SV_Target {
    float3 c=0;
    [unroll] for(int y=0;y<4;++y) [unroll] for(int x=0;x<4;++x)
        c+=currentFrame.SampleLevel(linearClamp,v.uv+(float2(x,y)-1.5)*inverseSize*.25,0).rgb;
    return Luma(c/16).xxxx;
}
float4 Flow(Vertex v) : SV_Target {
    float2 motion=initialFlow?flowFrame.SampleLevel(linearClamp,v.uv,0).xy/inverseSize:0;
    float error=0,energy=0;
    [unroll] for(int iteration=0;iteration<3;++iteration) {
        float xx=0,xy=0,yy=0; float2 b=0;error=0;
        [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x) {
            float2 uv=v.uv+float2(x,y)*inverseSize;
            float2 old=uv-motion*inverseSize;
            float previous=previousFrame.SampleLevel(linearClamp,old,0).r;
            float2 g=.5*float2(
                previousFrame.SampleLevel(linearClamp,old+float2(inverseSize.x,0),0).r-previousFrame.SampleLevel(linearClamp,old-float2(inverseSize.x,0),0).r,
                previousFrame.SampleLevel(linearClamp,old+float2(0,inverseSize.y),0).r-previousFrame.SampleLevel(linearClamp,old-float2(0,inverseSize.y),0).r);
            float residual=currentFrame.SampleLevel(linearClamp,uv,0).r-previous;
            xx+=g.x*g.x;xy+=g.x*g.y;yy+=g.y*g.y;b+=g*residual;error+=abs(residual);
        }
        energy=xx+yy;
        // Regularisation also stabilises single edges (the aperture problem).
        float regulariser=.0001;xx+=regulariser;yy+=regulariser;
        float determinant=xx*yy-xy*xy;
        float2 step=float2(yy*b.x-xy*b.y,xx*b.y-xy*b.x)/max(determinant,1e-8);
        motion-=clamp(step,-2,2);
        motion=clamp(motion,-maximumMotion,maximumMotion);
    }
    float confidence=saturate(1-error/2.0)*saturate(energy*2000);
    return float4(motion*inverseSize,confidence,0);
}
float4 Composite(Vertex v) : SV_Target {
    float4 flow=flowFrame.SampleLevel(linearClamp,v.uv,0);
    float2 motion=history?flow.xy*flow.z*strength:0;
    // Cap pathological optical-flow estimates independently of resolution.
    float magnitude=length(motion/inverseSize);
    motion*=min(1,64/max(magnitude,1e-5));
    float2 radial=(v.uv-.5)*2;
    float2 split=radial*dot(radial,radial)*chromatic*inverseSize;
    float3 result=0;
    [unroll] for(int i=0;i<9;++i) {
        float2 uv=v.uv+motion*(float(i)/8-.5);
        result.r+=currentFrame.SampleLevel(linearClamp,uv+split,0).r;
        result.g+=currentFrame.SampleLevel(linearClamp,uv,0).g;
        result.b+=currentFrame.SampleLevel(linearClamp,uv-split,0).b;
    }
    return float4(max(result/9,0),currentFrame.SampleLevel(linearClamp,v.uv,0).a);
}
)";

    // save every binding modified by our fullscreen draws. Stream-output frames
    // are skipped because D3D11 cannot query their current write offsets.
    struct Pipeline {
        ID3D11DeviceContext* context;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        std::array<ID3D11ClassInstance*,256> vi{},pi{},gi{},hi{},di{};
        UINT vn=256,pn=256,gn=256,hn=256,dn=256;
        ComPtr<ID3D11InputLayout> layout;D3D11_PRIMITIVE_TOPOLOGY topology{};
        ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11BlendState> blend;ComPtr<ID3D11DepthStencilState> depth;
        FLOAT factor[4]{};UINT mask=0,reference=0;
        std::array<D3D11_VIEWPORT,16> viewports{};UINT viewportCount=16;
        std::array<ID3D11RenderTargetView*,8> targets{};
        std::array<ID3D11UnorderedAccessView*,8> uavs{};ComPtr<ID3D11DepthStencilView> dsv;
        std::array<ID3D11ShaderResourceView*,3> srvs{};ComPtr<ID3D11SamplerState> sampler;ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11Predicate> predicate;BOOL predication=FALSE;
        explicit Pipeline(ID3D11DeviceContext* c):context(c) {
            c->VSGetShader(&vs,vi.data(),&vn);c->PSGetShader(&ps,pi.data(),&pn);
            c->GSGetShader(&gs,gi.data(),&gn);c->HSGetShader(&hs,hi.data(),&hn);c->DSGetShader(&ds,di.data(),&dn);
            c->IAGetInputLayout(&layout);c->IAGetPrimitiveTopology(&topology);
            c->RSGetState(&raster);c->RSGetViewports(&viewportCount,viewports.data());
            c->OMGetBlendState(&blend,factor,&mask);c->OMGetDepthStencilState(&depth,&reference);
            c->OMGetRenderTargets(8,targets.data(),&dsv);
            c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,8,uavs.data());
            c->PSGetShaderResources(0,3,srvs.data());c->PSGetSamplers(0,1,&sampler);c->PSGetConstantBuffers(0,1,&buffer);
            c->GetPredication(&predicate,&predication);
        }
        ~Pipeline() {
            auto c=context;ID3D11ShaderResourceView* empty[3]{};c->PSSetShaderResources(0,3,empty);
            UINT count=0;for(UINT i=0;i<8;++i) if(targets[i]) count=i+1;
            UINT counters[8];std::fill_n(counters,8,~0u);
            c->OMSetRenderTargetsAndUnorderedAccessViews(count,targets.data(),dsv.Get(),count,8-count,uavs.data()+count,counters);
            c->VSSetShader(vs.Get(),vi.data(),vn);c->PSSetShader(ps.Get(),pi.data(),pn);
            c->GSSetShader(gs.Get(),gi.data(),gn);c->HSSetShader(hs.Get(),hi.data(),hn);c->DSSetShader(ds.Get(),di.data(),dn);
            c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(topology);
            c->RSSetState(raster.Get());c->RSSetViewports(viewportCount,viewports.data());
            c->OMSetBlendState(blend.Get(),factor,mask);c->OMSetDepthStencilState(depth.Get(),reference);
            c->PSSetShaderResources(0,3,srvs.data());auto s=sampler.Get();c->PSSetSamplers(0,1,&s);
            auto b=buffer.Get();c->PSSetConstantBuffers(0,1,&b);c->SetPredication(predicate.Get(),predication);
            for(auto p:targets) if(p) p->Release();for(auto p:uavs) if(p) p->Release();for(auto p:srvs) if(p) p->Release();
            for(auto p:vi) if(p) p->Release();for(auto p:pi) if(p) p->Release();for(auto p:gi) if(p) p->Release();
            for(auto p:hi) if(p) p->Release();for(auto p:di) if(p) p->Release();
        }
    };
    struct Surface {
        ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;
        bool Create(ID3D11Device* device,UINT width,UINT height,DXGI_FORMAT format,bool render=true) {
            D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=format;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(render?D3D11_BIND_RENDER_TARGET:0);
            return SUCCEEDED(device->CreateTexture2D(&d,nullptr,&texture)) &&
                SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,&srv)) &&
                (!render || SUCCEEDED(device->CreateRenderTargetView(texture.Get(),nullptr,&rtv)));
        }
    };
    class Renderer {
        ComPtr<ID3D11Device> owner;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> downsample,downsampleFour,flow,composite;
        ComPtr<ID3D11Buffer> constants;ComPtr<ID3D11SamplerState> sampler;
        ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11DepthStencilState> depth;
        Surface image;
        std::array<Surface,3> current,previous,motion;
        UINT width=0,height=0;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
        bool validHistory=false;
        struct Parameters {float inverse[2],chromatic,strength,history,initial,padding[2];};
        bool Initialize(ID3D11Device* device,const D3D11_TEXTURE2D_DESC& d) {
            Reset();owner=device;width=d.Width;height=d.Height;format=d.Format;
            const auto module=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!module) return false;
            const auto compile=reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(module,"D3DCompile"));
            const auto shaderCode=[&](const char* entry,const char* profile,ComPtr<ID3DBlob>& code) {
                ComPtr<ID3DBlob> error;
                const auto result=compile?compile(shader,sizeof(shader),"post_chain",nullptr,nullptr,entry,profile,
                    D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error):E_FAIL;
                if(FAILED(result) && error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
                return SUCCEEDED(result);
            };
            ComPtr<ID3DBlob> code;
            bool ok=shaderCode("VS","vs_5_0",code) && SUCCEEDED(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vertex));
            const auto pixel=[&](const char* name,ComPtr<ID3D11PixelShader>& ps) {
                code.Reset();return shaderCode(name,"ps_5_0",code) && SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps));
            };
            ok=ok && pixel("Downsample",downsample) && pixel("DownsampleFour",downsampleFour) && pixel("Flow",flow) && pixel("Composite",composite);
            // Blobs' COM implementations live in the compiler module.
            code.Reset();FreeLibrary(module);if(!ok) return false;
            D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(Parameters);b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
            D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
            D3D11_DEPTH_STENCIL_DESC z{};z.DepthEnable=FALSE;z.StencilEnable=FALSE;
            if(FAILED(device->CreateBuffer(&b,nullptr,&constants)) || FAILED(device->CreateSamplerState(&s,&sampler)) ||
                FAILED(device->CreateRasterizerState(&r,&raster)) || FAILED(device->CreateDepthStencilState(&z,&depth)) ||
                !image.Create(device,width,height,format,false)) return false;
            for(int i=0;i<3;++i) {
                const UINT divisor=16u>>i,w=std::max(1u,width/divisor),h=std::max(1u,height/divisor);
                if(!current[i].Create(device,w,h,DXGI_FORMAT_R16_FLOAT) || !previous[i].Create(device,w,h,DXGI_FORMAT_R16_FLOAT) ||
                    !motion[i].Create(device,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
            }
            return true;
        }
        void Draw(ID3D11DeviceContext* c,ID3D11RenderTargetView* target,UINT w,UINT h,ID3D11PixelShader* ps,
                ID3D11ShaderResourceView* a,ID3D11ShaderResourceView* b,ID3D11ShaderResourceView* f,const Parameters& p) {
            ID3D11ShaderResourceView* empty[3]{};c->PSSetShaderResources(0,3,empty);
            // clear pixel UAV bindings to avoid old outputs aliasing our inputs.
            ID3D11UnorderedAccessView* emptyUavs[7]{};
            c->OMSetRenderTargetsAndUnorderedAccessViews(1,&target,nullptr,1,7,emptyUavs,nullptr);
            D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};c->RSSetViewports(1,&viewport);
            c->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);
            ID3D11ShaderResourceView* inputs[]{a,b,f};c->PSSetShaderResources(0,3,inputs);c->PSSetShader(ps,nullptr,0);c->Draw(3,0);
        }
    public:
        void Reset() {*this=Renderer{};}
        void InvalidateHistory() {validHistory=false;}
        ID3D11Texture2D* MotionTexture() const {return motion[2].texture.Get();}
        // destination must be an unmodified game frame. Previous luma is captured
        // BEFORE our composite, so blur never accumulates its own output or UI.
        bool Render(ID3D11Device* device,ID3D11DeviceContext* c,ID3D11Texture2D* destination,ID3D11RenderTargetView* target,
                float chromaticPixels,float blurStrength,bool continuous=true) {
            if(!device || !c || !destination || !target) return false;
            D3D11_TEXTURE2D_DESC d{};destination->GetDesc(&d);
            if(d.ArraySize!=1 || d.Width<16 || d.Height<16) return false;
            // swap chains normally use UNORM or sRGB; explicitly reject typeless
            // and unsupported views instead of interpreting their bytes wrongly.
            if(d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
                d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM && d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
                d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT && d.Format!=DXGI_FORMAT_R10G10B10A2_UNORM) return false;
            ID3D11Buffer* output[4]{};c->SOGetTargets(4,output);bool streaming=false;
            for(auto p:output) if(p) {streaming=true;p->Release();}if(streaming) {InvalidateHistory();return false;}
            if(owner.Get()!=device || width!=d.Width || height!=d.Height || format!=d.Format || !composite) {
                if(!Initialize(device,d)) {Reset();return false;}
            }
            if(!continuous || blurStrength<=0) InvalidateHistory();
            Pipeline restore(c);
            c->SetPredication(nullptr,FALSE);c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(vertex.Get(),nullptr,0);c->GSSetShader(nullptr,nullptr,0);c->HSSetShader(nullptr,nullptr,0);c->DSSetShader(nullptr,nullptr,0);
            c->RSSetState(raster.Get());c->OMSetBlendState(nullptr,nullptr,~0u);c->OMSetDepthStencilState(depth.Get(),0);
            auto buffer=constants.Get();c->PSSetConstantBuffers(0,1,&buffer);auto sample=sampler.Get();c->PSSetSamplers(0,1,&sample);
            ID3D11ShaderResourceView* empty[3]{};c->PSSetShaderResources(0,3,empty);
            c->OMSetRenderTargets(0,nullptr,nullptr);
            if(d.SampleDesc.Count>1) c->ResolveSubresource(image.texture.Get(),0,destination,0,format);
            else c->CopyResource(image.texture.Get(),destination);
            Parameters p{{1.0f/width,1.0f/height},std::clamp(chromaticPixels,0.0f,6.0f),std::clamp(blurStrength,0.0f,1.0f),validHistory?1.0f:0.0f,0,{}};
            // build a filtered pyramid fine-to-coarse; directly sampling the
            // full frame at the coarsest level aliases fine texture into motion.
            if(blurStrength>0) for(int i=2;i>=0;--i) {
                const UINT divisor=16u>>i,w=std::max(1u,width/divisor),h=std::max(1u,height/divisor);
                p.inverse[0]=1.0f/w;p.inverse[1]=1.0f/h;
                Draw(c,current[i].rtv.Get(),w,h,i==2?downsampleFour.Get():downsample.Get(),i==2?image.srv.Get():current[i+1].srv.Get(),nullptr,nullptr,p);
            }
            if(blurStrength>0 && validHistory) for(int i=0;i<3;++i) {
                const UINT divisor=16u>>i,w=std::max(1u,width/divisor),h=std::max(1u,height/divisor);
                p.inverse[0]=1.0f/w;p.inverse[1]=1.0f/h;
                p.padding[0]=64.0f*w/width;p.padding[1]=64.0f*h/height;
                p.initial=i?1.0f:0.0f;Draw(c,motion[i].rtv.Get(),w,h,flow.Get(),current[i].srv.Get(),previous[i].srv.Get(),i?motion[i-1].srv.Get():nullptr,p);
            }
            p.inverse[0]=1.0f/width;p.inverse[1]=1.0f/height;
            Draw(c,target,width,height,composite.Get(),image.srv.Get(),nullptr,validHistory?motion[2].srv.Get():nullptr,p);
            c->PSSetShaderResources(0,3,empty);c->OMSetRenderTargets(0,nullptr,nullptr);
            if(blurStrength>0) {for(int i=0;i<3;++i) std::swap(current[i],previous[i]);validHistory=true;}
            return true;
        }
    };
}
