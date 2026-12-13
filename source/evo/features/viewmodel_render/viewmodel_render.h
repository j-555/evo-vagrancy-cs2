#pragma once

// viewmodel render probe + Phase 2 cluster tint (observe by default).
//
// arming (both are %TEMP% sentinel files, no menu toggle on purpose):
//   evo_viewmodel_probe - installs the draw-array + generate hooks.
//   evo_viewmodel_tint  - additionally tints validated cluster draws red.
// without the probe sentinel: zero hooks, zero behavior change.
// without the tint sentinel: observation only, zero writes.
//
// safety posture (read the whole comment before touching this file):
// - The complete stack-arg types of both targets are UNPROVED (see the
//   research report). Detour prototypes below forward 4 registers + bounded
//   stack slots on a best-effort basis. If the arrangement differs, the
//   process crashes fast inside a render hot path instead of corrupting
//   silently - that outcome is itself the falsifier, so report it.
// - Arming requires intent: the probe installs hooks ONLY when the sentinel
//   file %TEMP%\evo_viewmodel_probe exists. No sentinel = zero hooks, zero
//   behavior change. There is no menu toggle on purpose.
// - Hooks are removed only by Shutdown, never from inside a detour - MinHook
//   deadlocks on same-thread disable.
// - Every read of game memory is SEH-guarded with POD-only locals (C2712).
// - A missing/ambiguous/invalid resolve installs nothing and returns false.

namespace ViewmodelRender
{
    bool Initialize();
    void Shutdown();
    bool IsActive();
}
