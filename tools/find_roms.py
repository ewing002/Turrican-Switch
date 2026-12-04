"""Scan a decompressed NSO image for embedded Mega Drive / SNES / Amiga ROM images.

Usage: python -I tools/find_roms.py <image.bin> [<image.json>]
"""
import json
import re
import sys


def snes_header_ok(buf, hdr):
    # $FFC0 title (21 bytes ASCII), $FFDC checksum complement, $FFDE checksum
    title = buf[hdr:hdr + 21]
    if not all(0x20 <= c < 0x7F for c in title):
        return None
    comp = int.from_bytes(buf[hdr + 0x1C:hdr + 0x1E], "little")
    chk = int.from_bytes(buf[hdr + 0x1E:hdr + 0x20], "little")
    if comp ^ chk != 0xFFFF:
        return None
    rom_size = 0x400 << buf[hdr + 0x17] if buf[hdr + 0x17] < 16 else 0
    return title.decode().strip(), chk, rom_size


def main():
    image = open(sys.argv[1], "rb").read()
    seg_of = lambda off: "?"
    if len(sys.argv) > 2:
        segs = json.load(open(sys.argv[2]))["segments"]
        def seg_of(off):
            for s in segs:
                if s["mem_off"] <= off < s["mem_off"] + s["size"]:
                    return s["name"]
            return "-"

    print("== Mega Drive headers (SEGA at +0x100)")
    for m in re.finditer(rb"SEGA (MEGA DRIVE|GENESIS)|SEGA MEGADRIVE|SEGA_GENESIS", image):
        base = m.start() - 0x100
        name = image[base + 0x150:base + 0x180].decode("latin1").strip()
        end = int.from_bytes(image[base + 0x1A4:base + 0x1A8], "big")
        print(f"  base={base:#x} ({seg_of(base)}) name={name!r} rom_end={end:#x}")

    print("== SNES headers (LoROM +0x7FC0 / HiROM +0xFFC0)")
    for base in range(0, len(image) - 0x10000, 0x8000):
        for kind, off in (("LoROM", 0x7FC0), ("HiROM", 0xFFC0)):
            r = snes_header_ok(image, base + off)
            if r:
                print(f"  base={base:#x} ({seg_of(base)}) {kind} title={r[0]!r} chk={r[1]:#06x} size={r[2]:#x}")

    print("== Amiga markers")
    for pat in (rb"DOS\x00", rb"\x00\x00\x03\xf3"):  # bootblock, hunk header
        for m in list(re.finditer(pat, image))[:10]:
            print(f"  {pat!r} at {m.start():#x} ({seg_of(m.start())})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
