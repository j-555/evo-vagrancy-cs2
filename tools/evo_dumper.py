#!/usr/bin/env python3
"""evo offline sig dumper / health checker (bulk).

Usage:
    python tools/evo_dumper.py <path-to-client.dll> [panorama.dll ...]
    python tools/evo_dumper.py --strings <dll> [...] [--max-hits N]

What it does (no IDA needed, no game, fully offline):
  - parses source/patterns.h for every `inline constexpr const char* Name = "...";`
  - locates the executable code range (.text preferred) of each DLL, so hits
    outside code don't count
  - scans for each pattern (with ? wildcards) and reports 0 / 1 / N hits
  - optionally (--strings) uses `rizin -qc "izzj"` for a general string
    inventory used to manually re-anchor a dead sig

This mirrors the in-game Sigs::ResolveAll policy: exactly 1 hit in
executable code = OK. Run it on a new CS2 build's DLLs
(SteamCMD/DepotDownloader, no game launch needed) before approving the
build in version.json cs2_known_builds.
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import evo_siglib as S

ROOT = Path(__file__).resolve().parent.parent
PATTERNS_H = ROOT / "source" / "patterns.h"
SIGMAP = ROOT / "tools" / "sigmap.json"


def load_sigmap():
    """Home module + required flag per pattern (mirrors signatures.cpp)."""
    try:
        m = json.loads(SIGMAP.read_text(encoding="utf-8"))
        pats = m.get("patterns", {})
        if not isinstance(pats, dict) or not pats:
            raise ValueError("empty patterns map")
        return pats
    except Exception as e:
        print(f"[evo-dumper] cannot load {SIGMAP.name}: {e}")
        raise SystemExit(2)


def rizin_strings(dll: Path, limit=30):
    try:
        p = subprocess.run(["rizin", "-qc", "izzj", str(dll)],
                           capture_output=True, timeout=120)
        if p.returncode != 0 or not p.stdout:
            return []
        try:
            text = p.stdout.decode("utf-8", errors="replace")
        except Exception:
            return []
        if not text.strip():
            return []
        j = json.loads(text)
        strs = j.get("strings", j) if isinstance(j, dict) else j
        return [s.get("string", "") for s in strs if isinstance(s, dict)][:limit]
    except FileNotFoundError:
        return ["<rizin not installed; skipping string inventory>"]
    except Exception as e:
        return [f"<rizin unavailable: {e}>"]


def main(argv=None):
    ap = argparse.ArgumentParser(description="evo offline sig health checker")
    ap.add_argument("dlls", nargs="+", help="DLL paths to scan")
    ap.add_argument("--strings", action="store_true",
                    help="include rizin string inventory for unhealthy DLLs")
    ap.add_argument("--max-hits", type=int, default=S.DEFAULT_MAX_HITS,
                    help="hit cap (default 4); overflow reports as MULTI(<cap>+)")
    ap.add_argument("--required-only", action="store_true",
                    help="exit code reflects required signatures only "
                         "(release gate; everything is still printed)")
    args = ap.parse_args(argv)
    if args.max_hits < 1:
        ap.error("--max-hits must be >= 1")

    try:
        patterns = S.parse_patterns_h(PATTERNS_H)
    except S.PatternError as e:
        print(f"[evo-dumper] patterns.h error: {e}")
        return 2
    compiled = []
    for name, pat, line in patterns:
        try:
            compiled.append((name, S.compile_pattern(pat, name=name)))
        except S.PatternError as e:
            print(f"[evo-dumper] {e}")
            return 2
    print(f"[evo-dumper] {len(compiled)} patterns from {PATTERNS_H.name}")

    sigmap = load_sigmap()
    # Fail closed on drift: every patterns.h entry needs a home module.
    unmapped = [n for n, _ in compiled if n not in sigmap]
    if unmapped:
        for n in unmapped:
            print(f"  !! UNMAPPED (add to tools/sigmap.json): {n}")
        return 2

    # Index provided DLLs by filename; each pattern scans its home module.
    by_name = {}
    for dll_arg in args.dlls:
        dll = Path(dll_arg)
        if not dll.exists():
            print(f"  !! missing {dll}")
            continue
        by_name[dll.name.lower()] = dll

    any_bad = False
    required_bad = False
    shown = {}  # dll.name -> [code, section, fallback]
    for dll_arg in args.dlls:
        dll = Path(dll_arg)
        if not dll.exists():
            print(f"  !! missing {dll}")
            any_bad = True
            continue
        data = dll.read_bytes()
        code_off, code_size, section, fallback = S.pe_code_range(data)
        where = ("whole-file fallback scan (no usable executable section)"
                 if fallback
                 else f"{section} file-offset {code_off:#x}, size {code_size:#x}")
        print(f"\n== {dll.name} ({where}) ==")
        shown[dll] = (data[code_off:code_off + code_size], section, fallback)
        ok = missing = multi = 0
        for name, seq in compiled:
            home = sigmap[name]["module"]
            required = bool(sigmap[name].get("required"))
            if home.lower() != dll.name.lower():
                continue  # evaluated under its home module only
            hits, overflow = S.count_hits(shown[dll][0], seq, cap=args.max_hits)
            status = S.classify_hit_count(len(hits), overflow, cap=args.max_hits)
            if status == "OK":
                ok += 1
            elif status == "MISSING":
                missing += 1
                any_bad = True
                if required:
                    required_bad = True
            else:
                multi += 1
                any_bad = True
                if required:
                    required_bad = True
            req = "required" if required else "optional"
            print(f"  {name:32s} hits={len(hits):2d} {status:10s} [{req}]")
        print(f"  -- {dll.name}: {ok} OK, {missing} MISSING, {multi} MULTI --")
        if args.strings and (missing or multi):
            print(f"  [hint] general string inventory for manual re-anchoring (rizin izzj):")
            for s in rizin_strings(dll):
                print(f"    - {s[:100]}")

    # Home modules never provided, and patterns without a home, fail closed.
    for name, _ in compiled:
        home = sigmap[name]["module"]
        if home.lower() not in (d.name.lower() for d in shown):
            required = bool(sigmap[name].get("required"))
            any_bad = True
            if required:
                required_bad = True
            print(f"  {name:32s} SKIP       (home module {home} not provided)")

    print(f"\n[evo-dumper] done. "
          f"{'Unhealthy signatures present.' if any_bad else 'All healthy.'} "
          f"Required: {'FAIL' if required_bad else 'OK'}.")
    if args.required_only:
        return 1 if required_bad else 0
    return 1 if any_bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
