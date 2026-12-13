#pragma once
struct ID3D11Device;
namespace Chams
{
    bool Initialize(ID3D11Device* device=nullptr);
    void Update();
    void Shutdown();
}
