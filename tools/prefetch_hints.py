#!/usr/bin/env python3
"""Adds prefetches to a few loops of the recompiled game where it waits for memory.

The game walks lists of records spread over its memory, one after the other, and each one costs a trip to RAM
(100-200 ns on the Switch). The next records are known early: this asks for them ahead. A prefetch changes no
value and cannot fault; the loads used to find an address stay inside the list or node being walked.

Found by console stack sampling (collector_usa, 2026-12-23), as a share of the thread's samples:
  scenery culling   the preparer: 1.7 % on one load of the object's record, 1.1 % on its visibility byte
  model parts       the preparer: 0.5 % on the next part (the game's own dcbt, which the generator leaves out)
  draw records      the render execution thread: 1.5 % + 1.3 % + 0.9 % + 0.6 % on a record and what it points to

A second sampling (the same day, with these in) showed the first one halved, and the next places:
  scenery culling   the preparer: 0.5 % on the second cache line of a visible object's record, and its nodes
  model textures    the preparer: 0.6 % on the seven textures of a model part, read one after the other
  animation list    the preparer: 0.5 % on a linked list's next node and the object it holds

Three more changes of the same kind (the finished code, found by its instructions) are here:
  checksum          the scenery culling ends with a CRC-32 over the 64-byte matrix of every visible object, added
                    to a global that nothing in the game reads (every load and store of all functions looked
                    through): 1.2 % of the preparer. The loop is given a count of 0. The count comes from an asm
                    statement so that the compiler keeps the loop, and with it the function's flow and profile.
  headlight         where the game has chosen whose headlight the world's second one is: app/src/headlight_hold.cpp
                    keeps it with its car for a few frames (the race flash). A call, no branch.
  visibility test   the box against the view's six planes: app/src/frustum_native.cpp, called at the start of the
                    recompiled function while nfscarbon_frustum_native is set. This one adds a branch: GCC leaves
                    that function's own profile out (its callers keep theirs), and it only runs with the switch off.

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

# r30: a visible object's record. Its number of the model (+84) and the end of its matrix are on the next line.
RECORD_SECOND_LINE = "__builtin_prefetch(base + uint32_t(r30.u32 + 84));"
# r11: a node (48 bytes) put on the stack of nodes to look at.
PUSHED_NODE = "__builtin_prefetch(base + r11.u32); __builtin_prefetch(base + uint32_t(r11.u32 + 47));"
# 128(r1) on: the seven textures of the part. The draw record's first step reads each one's pointer at +0.
PART_TEXTURES = " ".join("__builtin_prefetch(base + REX_LOAD_U32(ctx.r1.u32 + %d));" % (128 + 4 * k) for k in range(7))
# r31: a node of a ring (+0: the next, +8: its object, whose byte +37 is read first). The next node's object and the
# node after it. The ring's head is a node too, inside an object: reading its +8 is harmless and only a prefetch uses it.
NEXT_IN_RING = ("{ const uint32_t n_ = REX_LOAD_U32(r31.u32); __builtin_prefetch(base + REX_LOAD_U32(n_)); "
                "__builtin_prefetch(base + uint32_t(REX_LOAD_U32(n_ + 8) + 37)); }")
# r29: the list of cars; r26: how many of the two headlights are players'.
HEADLIGHT = ("{ uint32_t nfscarbon_headlight_hold(uint8_t*, uint32_t, uint32_t, uint32_t) noexcept; "
             "r26.u64 = nfscarbon_headlight_hold(base, ctx.r1.u32, r26.u32, r29.u32); }")
NO_CHECKSUM = '{ uint32_t none_; __asm__("mov %w0, wzr" : "=r"(none_)); r11.u64 = none_; }'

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
    ("scenery culling, record", ["lwz r11,12(r30)", "rlwinm r10,r11,0,4,4", "cmpwi cr6,r10,0", "bne *",
                                 "rlwinm r10,r11,0,24,24", "cmpwi cr6,r10,0", "beq *", "oris r11,r11,2048"], 0,
     RECORD_SECOND_LINE),
    ("scenery culling, nodes", ["neg r11,r4", "lwz r10,44(r28)", "stb r29,0(r30)", "addi r30,r30,1", "extsh r11,r11",
                                "rlwinm r9,r11,1,0,30", "add r11,r11,r9", "rlwinm r11,r11,4,0,27", "add r11,r11,r10",
                                "stw r11,0(r31)"], 8, PUSHED_NODE),
    ("model textures", ["lwz r10,4(r7)", "stw r10,144(r1)", "lwz r10,4(r8)", "stw r10,148(r1)", "beq *",
                        "rlwinm r11,r25,0,6,6"], 3, PART_TEXTURES),
    ("animation list", ["lwz r3,8(r31)", "lbz r11,37(r3)", "cmplwi cr6,r11,0", "bne *", "lwz r11,0(r3)", "fmr f1,f31",
                        "lwz r11,24(r11)", "mtctr r11", "bctrl", "lwz r31,0(r31)"], 0, NEXT_IN_RING),
    ("headlight", ["cmplw cr6,r30,r11", "bne *", "stw r25,80(r1)", "stw r27,84(r1)", "mr r27,r26", "cmplwi cr6,r26,2",
                   "bge *", "lis *", "rlwinm r9,r26,4,0,27"], 4, HEADLIGHT),
    ("checksum", ["lwz r11,960(r30)", "li r5,0", "cmpwi cr6,r11,0", "ble *", "rotlwi r29,r11,0", "lis *",
                  "addi r31,r30,12", "addi *", "li r4,-1", "lwz r6,-4(r31)"], 0, NO_CHECKSUM),
]

# The visibility test: its first instructions, and where the two constants it loads come from.
TEST = ["mflr r12", "stw r12,-8(r1)", "stfd f31,-16(r1)", "stwu r1,-128(r1)", "lfs f0,0(r4)", "mr r8,r3", "stfs f0,96(r1)",
        "cmplwi cr6,r6,0"]
TEST_HEAD = re.compile(r'^extern "C" uint64_t __fast_sub_[0-9A-F]{8}\(.*uint64_t p_r3, uint64_t p_r4, uint64_t p_r5, '
                       r'uint64_t p_r6(?:, uint64_t p_lr)?\) \{$')


def visibility_test(lines, code, i):
    """The call at the start of the recompiled function (line number, text), or why not."""
    head = code[i][0]
    while head > 0 and not lines[head].endswith(") {"):
        head -= 1
    if not TEST_HEAD.match(lines[head]):
        return None, "its arguments are not in registers in this edition"
    body = [(op, args or "") for _, op, args in code[i:i + 60]]
    high = [a for op, a in body if op == "lis" and a.startswith("r10,")]
    low = [a for op, a in body if op == "addi" and a.startswith("r10,r10,")]
    half = [a for op, a in body if op == "lfs" and re.fullmatch(r"f0,-?\d+\(r10\)", a)]
    zero = [a for op, a in body if op == "lfs" and re.fullmatch(r"f5,-?\d+\(r10\)", a)]
    if not (len(high) == len(low) == len(half) == len(zero) == 1):
        return None, "its constants were not found"
    base = (int(high[0].split(",")[1]) << 16) + int(low[0].split(",")[2])
    at = [(base + int(a.split(",")[1].split("(")[0])) & 0xFFFFFFFF for a in (half[0], zero[0])]
    return (head, " { extern bool nfscarbon_frustum_native; uint64_t nfscarbon_frustum_test(const uint8_t*, uint32_t, "
            "uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); if (nfscarbon_frustum_native) return "
            "nfscarbon_frustum_test(base, uint32_t(p_r3), uint32_t(p_r4), uint32_t(p_r5), uint32_t(p_r6), "
            f"0x{at[0]:08X}u, 0x{at[1]:08X}u); }} " + MARK), None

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
    tests = []
    first_ops = {r[1][0].split(" ")[0] for r in RULES} | {"mflr"}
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
            if op == "mflr" and i + len(TEST) <= len(code) and all(
                    matches(s, code[i + k][1], code[i + k][2]) for k, s in enumerate(TEST)):
                tests.append((path, visibility_test(lines, code, i)))
                texts[path] = lines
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
    if len(tests) != 1:
        print(f"prefetch hints: visibility test: found {len(tests)} times, left out")
        return
    path, (place, why) = tests[0]
    if not place:
        print(f"prefetch hints: visibility test: left out, {why}")
        return
    texts[path][place[0]] += place[1]
    path.write_text("\n".join(texts[path]), encoding="utf-8", newline="")
    print(f"prefetch hints: visibility test: {path.name}:{place[0] + 1}")


if __name__ == "__main__":
    main()
