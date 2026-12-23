#!/usr/bin/env python3
"""Turns the recompiled game's single precision multiply-adds into single precision ones of the host.

fmadds, fmsubs, fnmsubs and fnmadds multiply, add and round once, to single precision. The code generator, which keeps
every float register as a double, writes them as a double precision fma whose result is then rounded to single: two
roundings, and on the Switch's Cortex-A57 a chain of fcvt, fmadd, fcvt where one fmadd would do (about half of the time a
sum waits for the one before it; every other single precision operation the compiler already turns into the host's own).

Where the three operands are known to be single precision values, the host's single precision fma gives exactly what the
PowerPC does: one rounding of the exact result. It is known here by following every float register of a function through
all its paths: the registers last written by a load of a single, a single precision operation, or a copy, negation or
absolute value of such a one. An argument, a value returned by a call and a double do not count, and what uses them stays
as it is.

No branch is added or taken away, so the functions' PGO profiles still match.

Run by tools/codegen.sh, last:  python3 tools/single_fma.py [generated/default]
"""
import re
import sys
from pathlib import Path

HEAD = re.compile(r'^(?:DEFINE_REX_FUNC\(\w+\)|extern "C" (?:uint64_t|void) __fast_\w+\(.*\)) \{')
LABEL = re.compile(r"^(loc_[0-9A-F]+):")
JUMP = re.compile(r"\bgoto (loc_[0-9A-F]+);")
F = r"f(\d+)"
WRITE = re.compile(r"(?<![\w.])" + F + r"\.\w+ = (?!=)")
SINGLE = re.compile(r"^" + F + r"\.f64 = double\((?:float\(.*\)|temp\.f32)\);$")
COPY = re.compile(r"^" + F + r"\.(?:f64 = -?|u64 = )" + F + r"\.(?:f64|u64)(?: (?:\^|&|\|) ~?0x8000000000000000)?;$")
SELECT = re.compile(r"^" + F + r"\.f64 = \S+ >= 0\.0 \? " + F + r"\.f64 : " + F + r"\.f64;$")
FMA = re.compile(r"^(\t" + F + r"\.f64 = double\()float\((-?)std::fma\(" + F + r"\.f64, " + F + r"\.f64, (-?)" + F +
                 r"\.f64\)\)\);(.*)$")
ALL = (1 << 32) - 1


def step(text, state):
    """The set of registers that hold singles after a line of code."""
    m = SINGLE.match(text)
    if m:
        return state | 1 << int(m[1])
    m = COPY.match(text)
    if m:
        d, s = int(m[1]), int(m[2])
        return state | 1 << d if state >> s & 1 else state & ~(1 << d)
    m = SELECT.match(text)
    if m:
        d, a, b = int(m[1]), int(m[2]), int(m[3])
        return state | 1 << d if state >> a & state >> b & 1 else state & ~(1 << d)
    for m in WRITE.finditer(text):  # any other write
        state &= ~(1 << int(m[1]))
    return state


def blocks(text, state, held):
    """A block in braces may be left out: after it, what holds with and without it. A switch's cases start alike."""
    if text.startswith("}"):
        state &= held.pop()
    elif text.startswith(("case ", "default:")):
        state = held[-1]
    if text.endswith("{"):
        held.append(state)
    return state


def function(lines, first, last):
    """Rewrites lines[first:last]; returns (rewritten, all)."""
    code = []  # (line number, text, label or None, jump targets, ends here)
    any_fma = False
    for n in range(first, last):
        text = lines[n].strip()
        if not text or text.startswith("//"):
            continue
        text = text.split(" /* ")[0].split(" // ")[0] if not text.startswith("/*") else text
        label = LABEL.match(text)
        code.append((n, text, label[1] if label else None, JUMP.findall(text),
                     text.startswith(("goto ", "return")) or text == "__builtin_unreachable();"))
        any_fma = any_fma or "float(std::fma(" in text or "float(-std::fma(" in text
    if not any_fma:
        return 0, 0
    at = {}  # label -> the registers that hold singles on every path to it
    changed = True
    while changed:
        changed = False
        state = 0
        held = []
        for n, text, label, jumps, ends in code:
            state = blocks(text, state, held)
            if label:
                before = at.get(label, ALL)
                state &= before
                if state != before:
                    at[label] = state
                    changed = True
            for j in jumps:
                before = at.get(j, ALL)
                if before & state != before:
                    at[j] = before & state
                    changed = True
            state = ALL if ends else step(text, state)
    done = total = 0
    state = 0
    held = []
    for n, text, label, jumps, ends in code:
        state = blocks(text, state, held)
        if label:
            state &= at.get(label, ALL)
        m = FMA.match(lines[n])
        if m:
            total += 1
            if state >> int(m[4]) & state >> int(m[5]) & state >> int(m[7]) & 1:
                done += 1
                lines[n] = (f"{m[1]}{m[3]}std::fma(float(f{m[4]}.f64), float(f{m[5]}.f64), {m[6]}float(f{m[7]}.f64)));{m[8]}")
        state = ALL if ends else step(text, state)
    return done, total


def main():
    root = Path(__file__).resolve().parent.parent
    folder = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "app" / "generated" / "default"
    files = sorted(folder.glob("*_recomp.*.cpp"))
    if not files:
        sys.exit(f"no generated sources in {folder}")
    done = total = 0
    for path in files:
        lines = path.read_text(encoding="utf-8").split("\n")
        here = 0
        n = 0
        while n < len(lines):
            if HEAD.match(lines[n]):
                end = n + 1
                while end < len(lines) and lines[end] != "}":
                    end += 1
                d, t = function(lines, n + 1, end)
                here += d
                done += d
                total += t
                n = end
            n += 1
        if here:
            path.write_text("\n".join(lines), encoding="utf-8", newline="")
    print(f"single precision multiply-adds: {done} of {total}")


if __name__ == "__main__":
    main()
