#pragma once

// central signature registry for evo.
//
// goal: every byte pattern in patterns.h is resolved ONCE at inject,
// with diagnostics (0 hits / multi-hit / outside .text), instead of
// lazy `static const auto fn = M::scan(...)` scattered across 15 files
// that fail silently and crash later.
//
// policy:
//  - core    = required, ResolveAll() fails if any core sig is unhealthy.
//  - weapons / gloves / keychain / preview / panorama_image = optional.
//    a dead optional sig greys out only its feature via IsFeatureAlive().
//  - Each entry supports up to 3 recipes (primary + 2 fallbacks).
//    today most entries carry 1 recipe; fallbacks get added as updates
//    break primaries (see InputPointer + ClearHudWeapon precedent).

#include <cstddef>
#include <cstdint>

#include "../patternscan/patternscan.h"

namespace Sigs
{
    inline constexpr std::size_t kMaxRecipes = 3;
    inline constexpr std::size_t kMaxAnchors = 2;

    // resolution may become more permissive in discovery, never more
    // permissive in acceptance. A resolver returns a validated unique target
    // or a typed failure - never a "best guess".
    enum class ResolveStatus
    {
        Ok,
        Missing,        // discovery problem: 0 candidates
        Multi,          // uniqueness problem: 2+ valid candidates
        BudgetExceeded, // resolver complexity problem
        Invalid,        // candidate rejected by validator
    };

    enum class RecipeKind
    {
        None,
        Byte,
        Anchor,
        Cache,
        PointerFallback,
    };

    enum class ResolveKind
    {
        Function, // strict-unique: hooking wrong copy = crash
        Pointer,  // RIP-validated fallback allowed
    };

    struct ResolveResult
    {
        ResolveStatus status = ResolveStatus::Missing;
        std::uint8_t* address = nullptr;
        RecipeKind recipe = RecipeKind::None;
        const char* validation = nullptr; // stable tag, e.g. "exec+prologue"
        int recipeIndex = -1;
    };

    // budgets: per-recipe, per-resolver, global. Exceeding any level yields
    // budgetExceeded (distinct from MISSING/MULTI in logs).
    inline constexpr std::size_t kMaxCandidatesPerRecipe = 16;
    inline constexpr std::size_t kMaxAnchorXrefs = 32;
    inline constexpr std::size_t kMaxWorkPerResolver = 64;
    inline constexpr std::size_t kMaxWorkGlobal = 512;

    // string-anchored discovery recipe: find `anchorString` in the module,
    // collect LEA xrefs in .text, walk each back to a function start.
    // validators decide acceptance; this only generates candidates.
    struct AnchorRecipe
    {
        const char* anchorString = nullptr; // e.g. "RunScript"
        const char* sectionHint = nullptr;  // e.g. ".rdata" (nullptr = scan image)
    };

    // single deterministic validator shared by fresh + cache paths:
    // validator.Validate(module, address) -> true iff acceptable.
    // cache supplies the address as just another candidate.
    using ValidatorFn = bool (*)(const char* module, std::uint8_t* address);

    bool ValidateFunctionTarget(const char* module, std::uint8_t* address);
    bool ValidatePointerTarget(const char* module, std::uint8_t* address, int preOffset);

    struct Entry
    {
        const char* name = nullptr;     // e.g. "FrameStageNotify"
        const char* module = nullptr;   // e.g. "client.dll"
        const char* recipes[kMaxRecipes] = {}; // null-terminated list
        const char* feature = nullptr;  // "core","weapons","gloves","keychain","preview","panorama_image"
        bool required = false;          // only core entries are required

        // A1 resolver fields (no call-site changes needed):
        ResolveKind kind = ResolveKind::Function;
        int pointerPreOffset = 0; // used when kind == Pointer
        AnchorRecipe anchors[kMaxAnchors] = {};
        // fallback-interior rewind (bytes): recipes[1] may point *inside* the
        // same function recipes[0] starts (e.g. PreviewPlayerConstructor).
        // used for DEDUPE comparison only; the raw hit + recipe string are
        // still reported so call-site rewind logic is unaffected.
        std::size_t fallbackRewind = 0;

        // resolve output (filled by ResolveAll):
        std::uint8_t* resolved = nullptr;
        const char* usedRecipe = nullptr;
        std::size_t hits = 0;
        bool healthy = false;
        ResolveStatus status = ResolveStatus::Missing;
        RecipeKind usedKind = RecipeKind::None;
        const char* validation = nullptr;
    };

    // resolve every registered entry. Logs one line per sig via printf.
    // returns true if all `required` entries are healthy.
    // optional failures do NOT fail the return value; query them with IsFeatureAlive().
    bool ResolveAll();

    // raw pointer by sig name, or nullptr if unknown/unhealthy.
    // if ResolveAll() hasn't run yet (or entry unhealthy), falls back to a
    // live on-demand scan so lazy call sites never crash on ordering.
    std::uint8_t* Get(const char* name);

    // typed helper: reinterpret_cast the resolved match to a fn pointer.
    template <typename T>
    inline T GetAs(const char* name)
    {
        return reinterpret_cast<T>(Get(name));
    }

    // equivalent of M::scan_absolute for a registered sig: resolves the match
    // then applies GetAbsoluteAddress(match, preOffset, postOffset).
    // t is the final pointer type (e.g. a Fn alias). Use:
    //   sigs::GetAbsolute<GetInventoryManagerFn>("InventoryManagerGetCall", 1)
    template <typename T>
    inline T GetAbsolute(const char* name, int preOffset = 0, int postOffset = 0)
    {
        return reinterpret_cast<T>(M::GetAbsoluteAddress(Get(name), preOffset, postOffset));
    }

    // true if every entry tagged with `feature` resolved healthy.
    // unknown feature => false. "core" reflects required set.
    bool IsFeatureAlive(const char* feature);

    // number of registered entries / healthy entries (for status UI).
    std::size_t Count();
    std::size_t HealthyCount();

    // read-only access to the registry (for diagnostics UI).
    const Entry* Entries(std::size_t& outCount);

    // which recipe string won for `name` (nullptr if unhealthy/unknown).
    // used when primary + fallback have different LEA/call offsets.
    // compare with strcmp (not pointer equality): inline constexpr strings
    // may not share one address across TUs on every toolchain.
    const char* UsedRecipe(const char* name);

    // first-hit fallback for POINTER patterns with N hits (e.g. MainMenu x4).
    // tries every candidate: first whose RIP-decoded pointer lands in committed
    // readable memory wins. Returns nullptr if none valid. Use ONLY for pointer
    // resolves, never for function hooks (hooking the wrong of N is a crash).
    std::uint8_t* GetFirstValidPointer(const char* name, int preOffset);
}
