#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace SkinChanger
{
    void Run();
    void RunAgentChanger();
    void ForceUpdate();
    void ForceUpdateOnce();
    void ForceAgentUpdate();
    bool IsAgentDefinitionRejected(std::uint16_t definitionIndex);
    void PrecacheAgentModels();
    void PrecachePreviewModel(const std::string& modelName);
    void Reset();

    // hold live application until the current continuous UI edit is committed.
    void SetInteractiveEditActive(bool active);
    [[nodiscard]] bool IsInteractiveEditActive();
    [[nodiscard]] bool IsUpdatePending();
    void ProcessPendingKeychains();

    [[nodiscard]] std::uint16_t GetActiveWeaponDefinitionIndex();
    [[nodiscard]] std::vector<std::uint16_t> GetOwnedWeaponDefinitionIndices();
}
