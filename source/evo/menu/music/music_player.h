#pragma once
#include <memory>
#include "../../features/music/player.h"
struct ID3D11Device;
namespace MusicDock {
void Initialize(ID3D11Device*);
void Initialize(std::unique_ptr<Music::Source>, Music::Preferences, ID3D11Device* = nullptr);
void Render(bool interactive);
void RenderSettings();
void Shutdown();
}
