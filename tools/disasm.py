"""Disassemble a range of an NSO with import names on calls and strings on adrp/add pairs.

Usage: python -I tools/disasm.py <nso> <start hex> <end hex>
"""
import struct
import sys

import capstone

sys.path.insert(0, __file__.replace('\\', '/').rsplit('/', 1)[0])
from nso import Nso  # noqa: E402

R_JUMP_SLOT = 1026


def plt_names(n, img):
    slots = {off: n.syms[sym][0] for off, typ, sym, add in n.relocs if typ == R_JUMP_SLOT}
    names = {}
    lo, hi = n.text[0], n.text[0] + n.text[1]
    for a in range(lo, hi - 8, 4):
        w, w2 = struct.unpack_from('<II', img, a)
        if (w & 0x9F00001F) == 0x90000010 and (w2 & 0xFFC003FF) == 0xF9400211:
            imm = ((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)
            if imm & (1 << 20):
                imm -= 1 << 21
            s = (a & ~0xFFF) + (imm << 12) + ((w2 >> 10) & 0xFFF) * 8
            if s in slots:
                names[a] = slots[s]
    for name, info, shndx, value, size in n.syms:  # the module's own exports
        if shndx and name and (info & 0xF) == 2:
            names.setdefault(value, name)
    return names


def cstr(img, a, limit=120):
    if not (0 <= a < len(img)):
        return None
    e = img.find(b'\0', a, a + limit)
    s = img[a:e if e >= 0 else a + limit]
    if len(s) >= 3 and all(32 <= c < 127 or c in (9, 10) for c in s):
        return s.decode()
    return None


def main():
    n = Nso(sys.argv[1])
    img = bytes(n.image)
    lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
    names = plt_names(n, img)
    regs = {}
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    for i in md.disasm(img[lo:hi], lo):
        note = ''
        ops = [x.strip() for x in i.op_str.split(',')]
        if i.mnemonic == 'adrp':
            regs[ops[0]] = int(ops[1][1:], 16)
        elif i.mnemonic == 'add' and len(ops) == 3 and ops[2].startswith('#') and ops[1] in regs:
            a = regs[ops[1]] + int(ops[2][1:], 16)
            s = cstr(img, a)
            note = f'"{s}"' if s else f'-> {a:#x}'
        elif i.mnemonic in ('bl', 'b') and i.op_str.startswith('#'):
            note = names.get(int(i.op_str[1:], 16), '')
        print(f'{i.address:#08x}  {i.mnemonic:8s} {i.op_str:40s} {note}')


if __name__ == '__main__':
    main()
