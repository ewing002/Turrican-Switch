"""Find the callers of an imported function in an NSO and disassemble around each call.

Usage: python -I tools/callers.py <nso> <symbol> [--before N] [--after N]
Imports are reached through PLT stubs (adrp x16 / ldr x17, [x16, #off] / add / br x17) that load the symbol's
JUMP_SLOT. Prints every `bl <stub>` site with N instructions before and after it.
"""
import argparse
import struct
import sys

import capstone

sys.path.insert(0, __file__.rsplit('\\', 1)[0].rsplit('/', 1)[0])
from nso import Nso  # noqa: E402  (LAS Recomp's NSO reader, tools/nso.py)

R_JUMP_SLOT = 1026


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('nso')
    ap.add_argument('symbol')
    ap.add_argument('--before', type=int, default=24)
    ap.add_argument('--after', type=int, default=12)
    a = ap.parse_args()
    n = Nso(a.nso)
    img = bytes(n.image)
    slot = None
    for off, typ, sym, add in n.relocs:
        if typ == R_JUMP_SLOT and sym is not None and n.syms[sym][0] == a.symbol:
            slot = off
    if slot is None:
        sys.exit(f'{a.symbol}: no JUMP_SLOT')
    text_lo, text_hi = n.text[0], n.text[0] + n.text[1]
    words = struct.unpack_from(f'<{n.text[1] // 4}I', img, text_lo)
    stub = None
    for i in range(len(words) - 1):
        w, w2 = words[i], words[i + 1]
        if (w & 0x9F00001F) == 0x90000010 and (w2 & 0xFFC003FF) == 0xF9400211:  # adrp x16 / ldr x17, [x16, #imm]
            pc = text_lo + i * 4
            imm = ((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)
            if imm & (1 << 20):
                imm -= 1 << 21
            page = (pc & ~0xFFF) + (imm << 12)
            if page + ((w2 >> 10) & 0xFFF) * 8 == slot:
                stub = pc
                break
    if stub is None:
        sys.exit(f'{a.symbol}: no PLT stub for slot {slot:#x}')
    print(f'{a.symbol}: slot {slot:#x}, stub {stub:#x}')
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    for i, w in enumerate(words):
        if (w & 0xFC000000) == 0x94000000:
            pc = text_lo + i * 4
            d = w & 0x3FFFFFF
            if d & 0x2000000:
                d -= 0x4000000
            if pc + d * 4 == stub:
                lo = max(text_lo, pc - a.before * 4)
                hi = min(text_hi, pc + (a.after + 1) * 4)
                print(f'\n--- call at {pc:#x}')
                for ins in md.disasm(img[lo:hi], lo):
                    mark = '>>' if ins.address == pc else '  '
                    print(f'{mark} {ins.address:#08x}  {ins.mnemonic:8s} {ins.op_str}')


if __name__ == '__main__':
    main()
