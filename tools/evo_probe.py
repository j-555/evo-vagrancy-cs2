#!/usr/bin/env python3
"""evo probe: hex context around pattern hits for update-day narrowing.

Usage:
    python tools/evo_probe.py <dll> <pattern...> [--before N] [--after N]
                                                 [--max-hits N]

Prints file offsets + hexdump of each hit so a MULTI can be narrowed with
longer bytes / a distinguishing immediate, and a MISSING primary can be
re-anchored from nearby LEA/call targets. Fully offline: reads local DLL
bytes only, no game interaction.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import evo_siglib as S


def hexdump(data: bytes, base: int, width=16):
    for i in range(0, len(data), width):
        chunk = data[i:i + width]
        hexs = " ".join(f"{b:02X}" for b in chunk)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        print(f"    {base + i:08X}  {hexs:<{width * 3}} {asc}")


def nonnegative_int(value: str) -> int:
    try:
        ivalue = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError(f"not an integer: {value!r}")
    if ivalue < 0:
        raise argparse.ArgumentTypeError(f"must be >= 0, got {ivalue}")
    return ivalue


def positive_int(value: str) -> int:
    ivalue = nonnegative_int(value)
    if ivalue < 1:
        raise argparse.ArgumentTypeError(f"must be >= 1, got {ivalue}")
    return ivalue


def main(argv=None):
    ap = argparse.ArgumentParser(description="evo pattern hit investigator")
    ap.add_argument("dll", help="DLL path to scan")
    ap.add_argument("patterns", nargs="+", help="byte patterns (hex + ?/??)")
    ap.add_argument("--before", type=nonnegative_int, default=64,
                    help="context bytes before each hit (default 64)")
    ap.add_argument("--after", type=nonnegative_int, default=96,
                    help="context bytes after each hit (default 96)")
    ap.add_argument("--max-hits", type=positive_int, default=S.DEFAULT_MAX_HITS,
                    help="hits shown per pattern (default 4)")
    args = ap.parse_args(argv)

    dll = Path(args.dll)
    if not dll.exists():
        print(f"evo-probe: no such file: {dll}")
        return 2
    data = dll.read_bytes()
    code_off, code_size, section, fallback = S.pe_code_range(data)
    code = data[code_off:code_off + code_size]
    where = ("whole-file fallback scan (no usable executable section)"
             if fallback else f"{section} file-offset {code_off:#x}, size {code_size:#x}")
    print(f"[evo-probe] {dll.name} ({where})")

    rc = 0
    for idx, pat in enumerate(args.patterns):
        try:
            seq = S.compile_pattern(pat, name=f"pattern[{idx}]")
        except S.PatternError as e:
            print(f"  !! {e}")
            rc = 2
            continue
        rx = S.pattern_to_regex(seq)
        print(f"== pattern: {pat[:80]}")
        pos, n = 0, 0
        while n < args.max_hits:
            m = rx.search(code, pos)
            if not m:
                break
            n += 1
            start = m.start()
            print(f"  hit#{n} {section or 'file'}+{start:#x} "
                  f"(file+{code_off + start:#x}) len={m.end() - m.start()}")
            lo = max(0, start - args.before)
            hi = min(len(code), m.end() + args.after)
            hexdump(code[lo:hi], code_off + lo)
            pos = start + 1
        # Overflow probe so capped output can't hide a MULTI.
        more = rx.search(code, pos) is not None if n else False
        if not n:
            print("  (no hits -- MISSING)")
        else:
            print(f"  {n} hit(s) shown" + (" (more exist -- MULTI)" if more else ""))
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
