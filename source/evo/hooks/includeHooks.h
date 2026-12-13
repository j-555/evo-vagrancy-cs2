#pragma once

#include "../../../external/kiero/minhook/include/MinHook.h"
#include "../../research_trace.h"

template <typename T>
class CInlineHookObj
{
public:
    bool Add(void* function, void* detour)
    {
        if (!function || !detour || m_Function)
            return false;

        void* original = nullptr;
        const MH_STATUS createStatus = MH_CreateHook(function, detour, &original);
        ResearchTrace::Emit("hook_create", reinterpret_cast<std::uintptr_t>(function), createStatus);
        if (createStatus != MH_OK)
            return false;

        m_Function = function;
        m_Original = original;
        if (Replace())
            return true;

        // a failed enable must not leave a created hook that prevents a retry.
        Remove();
        return false;
    }

    bool Replace()
    {
        if (!m_Function || m_Hooked)
            return false;

        const MH_STATUS status = MH_EnableHook(m_Function);
        ResearchTrace::Emit("hook_enable", reinterpret_cast<std::uintptr_t>(m_Function), status);
        if (status != MH_OK)
            return false;

        m_Hooked = true;
        return true;
    }

    bool Remove()
    {
        if (!m_Function)
            return true;

        if (m_Hooked && !Restore())
            return false;

        const MH_STATUS status = MH_RemoveHook(m_Function);
        ResearchTrace::Emit("hook_remove", reinterpret_cast<std::uintptr_t>(m_Function), status);
        if (status != MH_OK)
            return false;

        m_Function = nullptr;
        m_Original = nullptr;
        m_Hooked = false;

        return true;
    }

    bool Restore()
    {
        if (!m_Hooked)
            return false;

        const MH_STATUS status = MH_DisableHook(m_Function);
        ResearchTrace::Emit("hook_disable", reinterpret_cast<std::uintptr_t>(m_Function), status);
        if (status != MH_OK)
            return false;

        m_Hooked = false;
        return true;
    }

    [[nodiscard]] T GetOriginal() const
    {
        return reinterpret_cast<T>(m_Original);
    }

    [[nodiscard]] bool IsHooked() const
    {
        return m_Hooked;
    }

    [[nodiscard]] bool IsCreated() const
    {
        return m_Function != nullptr;
    }

private:
    bool m_Hooked = false;
    void* m_Function = nullptr;
    void* m_Original = nullptr;
};
