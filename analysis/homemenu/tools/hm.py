"""HOME Menu code.bin helper (JPN v31 layout by default).

Usage:
  py -3 hm.py words 00020082 [...]        literal pool hits and the code that loads them
  py -3 hm.py dis 10e73c [count] [arm|thumb]
  py -3 hm.py callers 10e73c [...]        direct BL callers
  py -3 hm.py stackret dump.txt           return-address candidates in a GDB `x/256wx $sp` dump

Set HM_CODE to use another code.bin.  BASE/TEXT_END must match the dump
(see homemenu-info.bin of the same title version).
"""
import os
import re
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB

HERE = os.path.dirname(os.path.abspath(__file__))
CODE_PATH = os.environ.get(
    "HM_CODE", os.path.join(HERE, "..", "jpn_v31", "homemenu-code.bin"))
BASE = 0x100000
TEXT_END = 0x30514C
code = open(CODE_PATH, "rb").read()
arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)


def word(addr):
    return struct.unpack_from("<I", code, addr - BASE)[0]


def find_words(value, start=BASE, end=None):
    end = end or BASE + len(code)
    hits = []
    for off in range(start - BASE, end - BASE - 3, 4):
        if struct.unpack_from("<I", code, off)[0] == value:
            hits.append(BASE + off)
    return hits


def literal_refs(literal_addr):
    """ARM `ldr rX, [pc, #imm]` instructions that load literal_addr."""
    refs = []
    lo = max(BASE, literal_addr - 0x1000)
    for a in range(lo, literal_addr, 4):
        w = word(a)
        if (w & 0x0F7F0000) == 0x051F0000:
            imm = w & 0xFFF
            target = a + 8 + (imm if w & 0x00800000 else -imm)
            if target == literal_addr:
                refs.append(a)
    return refs


def bl_callers(target):
    callers = []
    for off in range(0, TEXT_END - BASE, 4):
        w = struct.unpack_from("<I", code, off)[0]
        if (w & 0x0F000000) == 0x0B000000:
            imm = w & 0xFFFFFF
            if imm & 0x800000:
                imm -= 0x1000000
            if BASE + off + 8 + imm * 4 == target:
                callers.append(BASE + off)
    return callers


def function_start(addr):
    for a in range(addr, max(BASE, addr - 0x2000), -4):
        if (word(a) & 0xFFFF0000) == 0xE92D0000 and (word(a) & 0x4000):
            return a
    return None


def dis(start, count=40, mode="arm"):
    md = arm if mode == "arm" else thumb
    blob = code[start - BASE:start - BASE + count * 4]
    for insn in md.disasm(blob, start):
        print(f"  {insn.address:08x}: {insn.mnemonic:8s} {insn.op_str}")


def is_call_return(value):
    """True if value is a plausible return address (preceded by BL/BLX)."""
    if value & 1:
        addr = value & ~1
        if not (BASE + 4 <= addr < TEXT_END):
            return False
        hw1, hw2 = struct.unpack_from("<HH", code, addr - 4 - BASE)
        return (hw1 & 0xF800) == 0xF000 and (hw2 & 0xC000) == 0xC000
    if value & 3 or not (BASE + 4 <= value < TEXT_END):
        return False
    prev = word(value - 4)
    if (prev & 0x0F000000) == 0x0B000000:          # BL
        return True
    if (prev & 0xFE000000) == 0xFA000000:          # BLX imm
        return True
    return (prev & 0x0FFFFFF0) == 0x012FFF30       # BLX reg


def stack_returns(path):
    pattern = re.compile(r"^(0x[0-9a-fA-F]+)[^:]*:\s*(.*)$")
    for line in open(path, encoding="utf-8", errors="replace"):
        m = pattern.match(line.strip())
        if not m:
            continue
        addr = int(m.group(1), 16)
        for i, token in enumerate(m.group(2).split()):
            try:
                value = int(token, 16)
            except ValueError:
                continue
            if is_call_return(value):
                site = (value & ~1) - 4
                print(f"[{addr + 4 * i:08x}] {value:08x}  call site {site:08x}"
                      f"  function {function_start(site) or 0:08x}")


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "words":
        for v in sys.argv[2:]:
            value = int(v, 16)
            hits = find_words(value)
            print(f"{value:08x}: " + ", ".join(f"{h:08x}" for h in hits[:40]))
            for h in hits[:20]:
                for r in literal_refs(h):
                    print(f"    loaded at {r:08x} (function {function_start(r) or 0:08x})")
    elif cmd == "dis":
        dis(int(sys.argv[2], 16), int(sys.argv[3]) if len(sys.argv) > 3 else 40,
            sys.argv[4] if len(sys.argv) > 4 else "arm")
    elif cmd == "callers":
        for t in sys.argv[2:]:
            target = int(t, 16)
            print(f"{target:08x}: " + ", ".join(f"{c:08x}" for c in bl_callers(target)))
    elif cmd == "stackret":
        stack_returns(sys.argv[2])
