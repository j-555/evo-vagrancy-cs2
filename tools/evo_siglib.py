#!/usr/bin/env python3
"""evo shared signature-scan library (offline static analysis only).

Single implementation of PE executable-section detection and IDA-style
byte-pattern handling, consumed by tools/evo_dumper.py (bulk health check)
and tools/evo_probe.py (detailed investigation).

Reads local DLL bytes, scans bytes, builds local metadata. No game,
injection, hooking, or server interaction.
"""
import re
import struct

# Machine-readable hit-cap default. Matches the in-game resolver policy
# (exactly 1 hit in executable code = healthy). Scans run to cap + 1 so
# overflow can be reported honestly as MULTI(<cap>+) instead of implying
# that <cap> means exactly <cap>.
DEFAULT_MAX_HITS = 4

PATTERN_DECL_RE = re.compile(
    r'inline constexpr const char\*\s+(\w+)\s*=\s*((?:"[^"]*"\s*)+);')

HEX_BYTE_RE = re.compile(r'^[0-9a-fA-F]{2}$')


class PatternError(ValueError):
    """Malformed pattern with source identity (name/token/location)."""


def parse_patterns_h(path):
    """Parse patterns.h declarations.

    Returns [(name, pattern, line_no)]. Adjacent C++ string literals are
    joined. Raises PatternError naming the declaration on malformed input.
    """
    text = path.read_text(encoding="utf-8", errors="replace")
    out = []
    for m in PATTERN_DECL_RE.finditer(text):
        name = m.group(1)
        line_no = text.count("\n", 0, m.start()) + 1
        blob = m.group(2)
        pat = " ".join(re.findall(r'"([^"]*)"', blob)).strip()
        # patterns.h keeps notes above lines; a stray comment tail is not
        # pattern data. Hex patterns cannot contain '/', so anything from
        # '//' on is commentary, never bytes.
        if "//" in pat:
            pat = pat.split("//", 1)[0].strip()
        if not pat:
            raise PatternError(f"{path}:{line_no}: {name}: empty pattern")
        compile_pattern(pat, name=name, location=f"{path}:{line_no}")
        out.append((name, pat, line_no))
    if not out:
        raise PatternError(f"{path}: no pattern declarations found")
    return out


def compile_pattern(pat, name="?", location=None):
    """Compile "48 8B ? ..." into [byte-or-None]. Strict token validation."""
    where = f"{location}: {name}" if location else name
    toks = pat.split()
    if not toks:
        raise PatternError(f"{where}: empty pattern")
    seq = []
    for t in toks:
        if t in ("?", "??"):
            seq.append(None)
        elif HEX_BYTE_RE.match(t):
            seq.append(int(t, 16))
        else:
            raise PatternError(f"{where}: bad token {t!r} in {pat!r}")
    return seq


def pattern_to_regex(seq):
    """Compile a sequence to a bytes regex (C-speed scan, '.' = wildcard)."""
    parts = [b"." if b is None else re.escape(bytes([b])) for b in seq]
    return re.compile(b"".join(parts), re.DOTALL)


def count_hits(buf, seq, cap=DEFAULT_MAX_HITS):
    """Scan buf, return (hits, overflow).

    Collects up to `cap` hit offsets, then probes for one more so callers
    can distinguish MULTI(<cap>) from MULTI(<cap>+). Validates cap.
    """
    if cap is not None and (not isinstance(cap, int) or isinstance(cap, bool) or cap < 1):
        raise PatternError(f"bad max-hits cap {cap!r} (need int >= 1)")
    rx = pattern_to_regex(seq)
    hits = []
    pos = 0
    while len(hits) < cap:
        m = rx.search(buf, pos)
        if not m:
            return hits, False
        hits.append(m.start())
        pos = m.start() + 1
    # Overflow probe: one more search decides exact vs "+" reporting.
    overflow = rx.search(buf, pos) is not None
    return hits, overflow


def classify_hit_count(n, overflow, cap=DEFAULT_MAX_HITS):
    """Machine-readable status: OK (exactly 1), MISSING (0), MULTI(k/k+)."""
    if n == 1 and not overflow:
        return "OK"
    if n == 0:
        return "MISSING"
    return f"MULTI({cap}+)" if overflow else f"MULTI({n})"


def pe_code_range(data):
    """Locate the executable code range of a PE image.

    Returns (file_offset, size, section_name, whole_file_fallback).
    Prefers .text; falls back to the first executable section with raw
    data; falls back to the whole file (reported via the flag) when no
    usable executable section exists. All header/section offsets are
    bounds-checked; truncated or non-PE input yields the whole-file
    fallback instead of an exception.
    """
    size = len(data)

    def whole(reason):
        return 0, size, None, True

    if size < 0x40 or data[0:2] != b"MZ":
        return whole("not-pe")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0 or e_lfanew + 6 > size:
        return whole("bad-e_lfanew")
    if data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        return whole("bad-pe-magic")
    num_sections = struct.unpack_from("<H", data, e_lfanew + 6)[0]
    opt_size = struct.unpack_from("<H", data, e_lfanew + 20)[0]
    sect_base = e_lfanew + 24 + opt_size
    if num_sections <= 0 or num_sections > 96:
        return whole("bad-section-count")
    if sect_base < 0 or sect_base + num_sections * 40 > size:
        return whole("section-table-out-of-bounds")
    first_exec = None
    for i in range(num_sections):
        off = sect_base + i * 40
        try:
            name, _, _, raw_size, raw_ptr, _, _, _, _, chars = struct.unpack_from(
                "<8sIIIIIIHHI", data, off)
        except struct.error:
            return whole("section-entry-out-of-bounds")
        if not (chars & 0x20000000):
            continue
        if not raw_size or not raw_ptr:
            continue
        if raw_ptr + raw_size > size:
            continue  # corrupt entry: must not slice outside the file
        sname = name.split(b"\x00")[0].decode(errors="replace")
        if first_exec is None:
            first_exec = (raw_ptr, raw_size, sname)
        if sname == ".text":
            return raw_ptr, raw_size, sname, False
    if first_exec is not None:
        return first_exec[0], first_exec[1], first_exec[2], False
    return whole("no-executable-section")


def scan_range_for_dll(dll_path):
    """Read a DLL and return (dll_name, code_bytes, code_off, section, fallback)."""
    from pathlib import Path
    data = Path(dll_path).read_bytes()
    off, size, section, fallback = pe_code_range(data)
    return Path(dll_path).name, data[off:off + size], off, section, fallback
