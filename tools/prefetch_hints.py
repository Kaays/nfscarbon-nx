#!/usr/bin/env python3
"""Adds prefetches to a few loops of the recompiled game where it waits for memory.

The game walks lists of records spread over its memory, one after the other, and each one costs a trip to RAM
(100-200 ns on the Switch). The next records are known early: this asks for them ahead. A prefetch changes no
value and cannot fault; the loads used to find an address stay inside the list or node being walked.

Found by console stack sampling (collector_usa, 2026-12-23), as a share of the thread's samples:
  scenery culling   the preparer: 1.7 % on one load of the object's record, 1.1 % on its visibility byte
  model parts       the preparer: 0.5 % on the next part (the game's own dcbt, which the generator leaves out)
  draw records      the render execution thread: 1.5 % + 1.3 % + 0.9 % + 0.6 % on a record and what it points to

A rule is found by the PowerPC instructions around it (the comments of the generated code), so it holds for every
edition; one that is not found exactly once is left out and said so. The code goes on the line of the last
instruction and has no branches: the functions keep their lines and their flow, so their PGO profiles still match.

Run by tools/codegen.sh after the other passes:  python3 tools/prefetch_hints.py [generated/default]
"""
import re
import sys
from pathlib import Path

MARK = "/* prefetch_hints */"


def scenery_children():
    # r26: the node, r28: the section (+32: its objects, 96 bytes each). Up to ten children, their numbers at +28.
    one = "__builtin_prefetch(base + uint32_t(o_ + int16_t(REX_LOAD_U16(r26.u32 + %d)) * 96));"
    return "{ const uint32_t o_ = REX_LOAD_U32(r28.u32 + 32) + 28; " + " ".join(one % (28 + 2 * k) for k in range(10)) + " }"


# The visibility byte of the child after this one: its number (inside the node; the node's own count if there is none or
# it is a node), its record's +28, then the byte the culling will look at (section +52, 128 bytes a number, camera / 8).
NEXT_CHILD = (
    "{ const int32_t n_ = int16_t(REX_LOAD_U16(r26.u32 + 12)) - 1 - r25.s32; "
    "const uint32_t more_ = uint32_t(-n_ >> 31); "
    "const int32_t i_ = int16_t(REX_LOAD_U16(r27.u32 + (more_ & 2))); "
    "const uint32_t m_ = more_ & ~uint32_t(i_ >> 31); "
    "const uint32_t a_ = ((REX_LOAD_U32(r28.u32 + 32) + uint32_t(i_ * 96) + 28) & m_) | ((r26.u32 + 12) & ~m_); "
    "__builtin_prefetch(base + uint32_t(REX_LOAD_U32(r28.u32 + 52) + uint32_t(int16_t(REX_LOAD_U16(a_)) * 128) + "
    "uint32_t(int32_t(REX_LOAD_U32(r23.u32 + 68)) >> 3))); }"
)

# r31 - 8: this entry's record number, 8 bytes an entry; r30: entries left, this one included; r29 + 4: the records,
# 112 bytes each. The record three entries on, and what the next entry's record points to (at most the last entry).
DRAW_RECORDS = (
    "{ const int32_t l_ = r30.s32 - 1; "
    "const int32_t far_ = 3 + ((l_ - 3) & ((l_ - 3) >> 31)), near_ = 1 + ((l_ - 1) & ((l_ - 1) >> 31)); "
    "const uint32_t f_ = r29.u32 + 4 + REX_LOAD_U32(r31.u32 - 8 + uint32_t(far_ * 8)) * 112; "
    "const uint32_t c_ = r29.u32 + 4 + REX_LOAD_U32(r31.u32 - 8 + uint32_t(near_ * 8)) * 112; "
    "const uint32_t p_ = REX_LOAD_U32(c_); "
    "__builtin_prefetch(base + f_); __builtin_prefetch(base + uint32_t(f_ + 56)); __builtin_prefetch(base + uint32_t(f_ + 111)); "
    "__builtin_prefetch(base + p_); __builtin_prefetch(base + uint32_t(p_ + 122)); "
    "__builtin_prefetch(base + REX_LOAD_U32(c_ + 20)); }"
)

# (name, instructions in a row ("*": any operands), code)
RULES = [
    ("scenery culling, objects", ["lhz r11,12(r26)", "li r25,0", "extsh r11,r11", "cmpwi cr6,r11,0", "ble *",
                                  "addi r27,r26,28", "lhz r11,0(r27)", "extsh r4,r11"], 5, scenery_children()),
    ("scenery culling, visibility", ["addi r27,r26,28", "lhz r11,0(r27)", "extsh r4,r11", "cmpwi cr6,r4,0", "blt *",
                                     "mr r6,r24", "mr r5,r23", "mr r3,r28"], 2, NEXT_CHILD),
    ("model parts", ["lwz r11,20(r27)", "add r11,r11,r26", "addi r11,r11,128", "dcbt r0,r11", "lwz r10,20(r27)"], 3,
     "__builtin_prefetch(base + r11.u32);"),
    ("draw records", ["addi r31,r27,20", "addi r11,r31,-4", "li r10,128", "dcbt r10,r11", "lwz r11,0(r31)",
                      "addi r10,r29,4", "mulli r11,r11,112"], 3, DRAW_RECORDS),
]

COMMENT = re.compile(r"^\t// ([a-z][a-z0-9.]*)(?: (\S.*?))?\s*$")


def matches(want, op, args):
    w_op, _, w_args = want.partition(" ")
    return op == w_op and (w_args == "*" or w_args == (args or ""))


def main():
    root = Path(__file__).resolve().parent.parent
    folder = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "app" / "generated" / "default"
    files = sorted(folder.glob("*_recomp.*.cpp"))
    if not files:
        sys.exit(f"no generated sources in {folder}")
    found = {name: [] for name, *_ in RULES}
    texts = {}
    first_ops = {r[1][0].split(" ")[0] for r in RULES}
    for path in files:
        lines = path.read_text(encoding="utf-8").split("\n")
        code = []  # (line, op, args)
        for n, line in enumerate(lines):
            if line.startswith("\t// "):
                m = COMMENT.match(line)
                if m:
                    code.append((n, m.group(1), m.group(2)))
            elif MARK in line:
                sys.exit(f"{path.name} has the hints already: run tools/codegen.sh again")
        for i, (_, op, _) in enumerate(code):
            if op not in first_ops:
                continue
            for name, shape, at, text in RULES:
                if i + len(shape) <= len(code) and all(matches(s, code[i + k][1], code[i + k][2]) for k, s in enumerate(shape)):
                    # The last line of the instruction: the one before the next comment or label.
                    n = code[i + at][0]
                    end = n
                    while end + 1 < len(lines) and lines[end + 1].startswith("\t") and not lines[end + 1].startswith("\t//"):
                        end += 1
                    found[name].append((path, n, end, text))
                    texts[path] = lines
    for name, places in found.items():
        if len(places) != 1:
            print(f"prefetch hints: {name}: found {len(places)} times, left out")
            continue
        path, n, end, text = places[0]
        lines = texts[path]
        if end == n:  # an instruction without code (dcbt): its comment becomes a block comment
            lines[n] = "\t/* " + lines[n][4:].strip() + " */ " + text + " " + MARK
        else:
            lines[end] += " " + text + " " + MARK
        path.write_text("\n".join(lines), encoding="utf-8", newline="")
        print(f"prefetch hints: {name}: {path.name}:{end + 1}")


if __name__ == "__main__":
    main()
