#pragma once
#include <d3d11.h>
#include <dxgi.h>
namespace PostProcess {
    void Render(ID3D11Device*,ID3D11DeviceContext*,IDXGISwapChain*,ID3D11RenderTargetView*);
    void Reset(); // render thread, before ResizeBuffers/device teardown.
    void SceneChanged(); // game thread notification; invalidates render history.
}
