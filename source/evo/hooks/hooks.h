#pragma once

#include "includeHooks.h"

namespace H
{
    void __fastcall hkFrameStageNotify(void* instance, int stage);
    bool __fastcall hkMouseInputEnabled(void* instance);
    void* hkIsRelativeMouseMode(void* instance, bool active);
    bool SetMenuMouseMode(bool open);

    inline CInlineHookObj<decltype(&hkFrameStageNotify)> FrameStageNotify{};
    inline CInlineHookObj<decltype(&hkMouseInputEnabled)> MouseInputEnabled{};
    inline CInlineHookObj<decltype(&hkIsRelativeMouseMode)> IsRelativeMouseMode{};

    class Hooks
    {
    public:
        bool initMouseOnly();
        bool init();
        void shutdown();
    };
}
