#include "postprocess.h"
#include "postprocess_renderer.h"
#include "../../config/config.h"
#include "../../interfaces/interfaces.h"
#include <cstdio>
#include <atomic>

namespace {
    PostProcess::Detail::Renderer renderer;
    std::uint64_t previousTime=0,retryAfter=0;
    bool previousBlur=false;
    void* previousPawn=nullptr;
    std::atomic_uint64_t sceneEpoch=0;
    std::uint64_t renderedEpoch=0;
}
void PostProcess::SceneChanged() {sceneEpoch.fetch_add(1,std::memory_order_release);}
void PostProcess::Reset() {
    renderer.Reset();previousTime=retryAfter=0;previousBlur=false;previousPawn=nullptr;
}
void PostProcess::Render(ID3D11Device* device,ID3D11DeviceContext* context,IDXGISwapChain* swapchain,ID3D11RenderTargetView* target) {
    const auto settings=Config::visuals.postprocess;
    // present and menu config edits share the ImGui mutex. Particle options use
    // visualSnapshot separately because their native calls run on the game thread.
    if((!settings.chromaticAberration && !settings.motionBlur) || !I::IsInGame()) {
        renderer.InvalidateHistory();previousTime=0;previousBlur=false;return;
    }
    LARGE_INTEGER now{},frequency{};QueryPerformanceCounter(&now);QueryPerformanceFrequency(&frequency);
    const auto milliseconds=GetTickCount64();if(milliseconds<retryAfter) return;
    const auto pawn=I::GetLocalPawn();
    const double interval=previousTime?double(now.QuadPart-previousTime)/double(frequency.QuadPart):0;
    // scene entry, pauses and pawn changes seed a fresh history. A blur toggle
    // must not reuse an arbitrarily old frame captured while it was disabled.
    const auto epoch=sceneEpoch.load(std::memory_order_acquire);
    const bool continuous=previousBlur && previousPawn==pawn && renderedEpoch==epoch && interval>0 && interval<0.1;
    PostProcess::Detail::ComPtr<ID3D11Texture2D> frame;
    if(FAILED(swapchain->GetBuffer(0,IID_PPV_ARGS(&frame)))) {renderer.InvalidateHistory();return;}
    if(!renderer.Render(device,context,frame.Get(),target,
            settings.chromaticAberration?settings.chromaticPixels:0,
            settings.motionBlur?settings.blurStrength:0,continuous)) {
        retryAfter=milliseconds+5000;renderer.Reset();
        OutputDebugStringA("Evo: postprocessing unavailable for this frame/device; retrying in five seconds.\n");
    }
    previousTime=now.QuadPart;previousBlur=settings.motionBlur;previousPawn=pawn;renderedEpoch=epoch;
}
