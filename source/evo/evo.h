#pragma once

#include "config/config.h"
#include "hooks/hooks.h"
#include "interfaces/interfaces.h"
#include "renderer/renderer.h"
#include "utils/schema/schema.h"

class Evo
{
public:
    bool init(HWND& window, ID3D11Device* pDevice, ID3D11DeviceContext* pContext, ID3D11RenderTargetView* mainRenderTargetView);

    Schema schema;
    Renderer renderer;
    H::Hooks hooks;
    I::Interfaces interfaces;
};

extern Evo evo;

// Detailed init-progress sink (%TEMP%\evo_init.log); evo_cmd tails it only
// in verbose mode. Normal console status comes from evo_status.log.
void LogInitLine(const char* line);
