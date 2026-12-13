#pragma once

namespace PlayerNames
{
    // optional binding: missing game fields never prevent the menu starting.
    bool Initialize();
    void Update(); // game thread: remove any stale Panorama ESP layer.
    void Render(); // present thread: draw ESP through ImGui, like the reference implementation.
    void SetGameplayInput(bool active); // Engine's requested relative mouse mode.
    void Shutdown();
}
