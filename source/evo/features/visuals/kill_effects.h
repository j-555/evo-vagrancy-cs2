#pragma once
namespace KillEffects
{
    void Initialize();
    void Shutdown();
    void OnKill(void* attacker,void* victim);
    void Clear();
    void Update(); // game thread: owns all native particle calls.
    void PrepareShutdown(); // drain before disabling the game-thread hook.
    bool Available();
    bool ColourAvailable();
    bool WeatherAvailable();
}
