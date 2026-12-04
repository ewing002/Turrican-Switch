"""List dynamic symbols (imports/exports) of decompressed NSO images.

Usage: python -I tools/nso_symbols.py <nso_dir> [module ...]
Writes <module>.syms.txt next to each image: "IMP|EXP  value  size  type  name".
"""
import json
import os
import struct
import sys

DT = dict(NULL=0, NEEDED=1, PLTRELSZ=2, STRTAB=5, SYMTAB=6, RELA=7, RELASZ=8,
          STRSZ=10, SYMENT=11, JMPREL=23)
STT = {0: "NOTYPE", 1: "OBJECT", 2: "FUNC", 3: "SECTION", 4: "FILE", 6: "TLS"}


def read_dynamic(image, off):
    entries = {}
    needed = []
    while True:
        tag, val = struct.unpack_from("<qQ", image, off)
        if tag == 0:
            break
        if tag == DT["NEEDED"]:
            needed.append(val)
        else:
            entries.setdefault(tag, val)
        off += 16
    return entries, needed


def cstr(image, off):
    end = image.index(b"\0", off)
    return image[off:end].decode("utf-8", "replace")


def symbols(image, layout):
    dyn, needed = read_dynamic(image, layout["mod0"]["dynamic"])
    strtab, symtab = dyn[DT["STRTAB"]], dyn[DT["SYMTAB"]]
    syment = dyn.get(DT["SYMENT"], 24)
    # symtab ends where strtab starts (standard layout in Nintendo NSOs)
    count = (strtab - symtab) // syment
    out = []
    for i in range(1, count):
        name_off, info, other, shndx, value, size = struct.unpack_from(
            "<IBBHQQ", image, symtab + i * syment)
        name = cstr(image, strtab + name_off)
        kind = "IMP" if shndx == 0 else "EXP"
        out.append((kind, value, size, STT.get(info & 0xF, str(info & 0xF)), name))
    return out, [cstr(image, strtab + n) for n in needed]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    d = sys.argv[1]
    mods = sys.argv[2:] or [f[:-5] for f in sorted(os.listdir(d)) if f.endswith(".json")]
    for m in mods:
        with open(os.path.join(d, m + ".bin"), "rb") as f:
            image = f.read()
        with open(os.path.join(d, m + ".json")) as f:
            layout = json.load(f)
        if "mod0" not in layout:
            print(f"{m}: no MOD0")
            continue
        syms, needed = symbols(image, layout)
        with open(os.path.join(d, m + ".syms.txt"), "w", encoding="utf-8") as f:
            for k, v, s, t, n in syms:
                f.write(f"{k} {v:#010x} {s:#08x} {t:6s} {n}\n")
        imp = sum(1 for s in syms if s[0] == "IMP")
        print(f"{m:8s} symbols={len(syms)} imports={imp} exports={len(syms) - imp} needed={needed}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
