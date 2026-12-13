#!/usr/bin/env python3
"""sigmap consistency check: tools/sigmap.json vs the authoritative registry.

Authoritative source: g_entries[] in
source/evo/utils/memory/signatures/signatures.cpp (name, module, required).

Fails (exit 1) on any of:
  - pattern in sigmap.json missing from signatures.cpp (stale entry)
  - registry entry missing from sigmap.json (unmapped pattern)
  - module mismatch for the same name
  - required-state mismatch for the same name

Fully offline, reads two local files. Run by tools/release.ps1 before the
dumper gate so the map can never silently drift from the registry.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SIGS_CPP = ROOT / "source" / "evo" / "utils" / "memory" / "signatures" / "signatures.cpp"
SIGMAP = ROOT / "tools" / "sigmap.json"

# { "Name", "module.dll", { recipes... }, kFeature, true|false },
# Recipe lists contain no braces, so [^}]* is safe for that field.
# Feature may be a kConstant or a quoted string ("world_geometry", ...).
ENTRY_RE = re.compile(
    r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*\{([^}]*)\}\s*,\s*(?:\w+|"[^"]+")\s*,\s*(true|false)\s*\}')


def parse_registry():
    text = SIGS_CPP.read_text(encoding="utf-8", errors="replace")
    entries = {}
    recipe_parent = {}  # Patterns::X token -> parent entry name
    for m in ENTRY_RE.finditer(text):
        name, module, recipes, required = m.group(1), m.group(2), m.group(3), m.group(4)
        entries[name] = {"module": module, "required": required == "true"}
        for tok in re.findall(r'Patterns::(\w+)', recipes):
            recipe_parent[tok] = name
    return entries, recipe_parent


def main():
    if not SIGS_CPP.exists():
        print(f"[check-sigmap] missing authoritative source: {SIGS_CPP}")
        return 2
    if not SIGMAP.exists():
        print(f"[check-sigmap] missing map: {SIGMAP}")
        return 2
    try:
        sigmap = json.loads(SIGMAP.read_text(encoding="utf-8"))["patterns"]
    except Exception as e:
        print(f"[check-sigmap] {SIGMAP.name} is not valid JSON: {e}")
        return 2

    registry, recipe_parent = parse_registry()
    if not registry:
        print("[check-sigmap] no entries parsed from signatures.cpp (regex miss?)")
        return 2

    def want_for(name):
        # Primary entry: exact mapping. Fallback recipe token
        # (InputPointerLegacy, ...Fallback): inherits the parent entry.
        if name in registry:
            return registry[name], "entry"
        parent = recipe_parent.get(name)
        if parent is not None:
            return registry[parent], f"recipe-of-{parent}"
        return None, None

    errors = []
    for name in sorted(set(registry) | set(sigmap)):
        want, kind = want_for(name)
        got = sigmap.get(name)
        if want is None:
            errors.append(f"stale sigmap.json entry (not in signatures.cpp): {name}")
            continue
        if got is None:
            errors.append(f"missing from sigmap.json: {name} "
                          f"(module={want['module']} required={want['required']} [{kind}])")
            continue
        if got.get("module") != want["module"]:
            errors.append(f"module mismatch: {name} "
                          f"(sigmap={got.get('module')} registry={want['module']} [{kind}])")
        if bool(got.get("required")) != want["required"]:
            errors.append(f"required mismatch: {name} "
                          f"(sigmap={got.get('required')} registry={want['required']} [{kind}])")
    print(f"[check-sigmap] registry={len(registry)} map={len(sigmap)}")
    if errors:
        for e in errors:
            print(f"  !! {e}")
        print(f"[check-sigmap] FAILED ({len(errors)} mismatch(es))")
        return 1
    print("[check-sigmap] OK (map matches registry)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
