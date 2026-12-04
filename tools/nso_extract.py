"""Decompress Switch NSO modules into flat images plus a JSON layout file.

Usage: python -I tools/nso_extract.py <exefs_dir> <out_dir>

For every NSO (main, rtld, sdk, subsdk*) writes:
  <name>.bin   flat image (text/rodata/data at their memory offsets, bss not included)
  <name>.json  segment layout, module id, bss size, embedded dynamic info offsets
"""
import hashlib
import json
import os
import struct
import sys

import lz4.block

FLAG_COMPRESSED = (1, 2, 4)
FLAG_HASHED = (8, 16, 32)
SEG_NAMES = ("text", "rodata", "data")


def parse_nso(raw):
    if raw[:4] != b"NSO0":
        raise ValueError("not an NSO0 file")
    flags = struct.unpack_from("<I", raw, 0xC)[0]
    segs = []
    for i in range(3):
        file_off, mem_off, dec_size = struct.unpack_from("<III", raw, 0x10 + i * 0x10)
        comp_size = struct.unpack_from("<I", raw, 0x60 + i * 4)[0]
        seg_hash = raw[0xA0 + i * 0x20: 0xC0 + i * 0x20]
        segs.append(dict(name=SEG_NAMES[i], file_off=file_off, mem_off=mem_off,
                         size=dec_size, comp_size=comp_size, hash=seg_hash))
    module_name_off, module_name_size = struct.unpack_from("<II", raw, 0x1C)
    bss_size = struct.unpack_from("<I", raw, 0x3C)[0]
    module_id = raw[0x40:0x60]
    api_info = struct.unpack_from("<II", raw, 0x88)
    dynstr = struct.unpack_from("<II", raw, 0x90)
    dynsym = struct.unpack_from("<II", raw, 0x98)

    out = {}
    for i, s in enumerate(segs):
        blob = raw[s["file_off"]: s["file_off"] + s["comp_size"]]
        if flags & FLAG_COMPRESSED[i]:
            blob = lz4.block.decompress(blob, uncompressed_size=s["size"])
        if len(blob) != s["size"]:
            raise ValueError(f"{s['name']}: size {len(blob)} != {s['size']}")
        if flags & FLAG_HASHED[i]:
            if hashlib.sha256(blob).digest() != s["hash"]:
                raise ValueError(f"{s['name']}: sha256 mismatch")
        out[s["name"]] = blob

    image_size = max(s["mem_off"] + s["size"] for s in segs)
    image = bytearray(image_size)
    for s in segs:
        image[s["mem_off"]: s["mem_off"] + s["size"]] = out[s["name"]]

    layout = dict(
        module_id=module_id.hex(),
        flags=flags,
        bss_size=bss_size,
        image_size=image_size,
        segments=[{k: v for k, v in s.items() if k != "hash"} for s in segs],
        rodata_rel=dict(api_info=api_info, dynstr=dynstr, dynsym=dynsym),
    )
    # MOD0 header: text+4 holds offset of MOD0 relative to image base
    mod0_off = struct.unpack_from("<I", image, 4)[0]
    if image[mod0_off:mod0_off + 4] == b"MOD0":
        fields = struct.unpack_from("<iiiiii", image, mod0_off + 4)
        names = ("dynamic", "bss_start", "bss_end", "eh_start", "eh_end", "module_obj")
        layout["mod0"] = {"offset": mod0_off,
                          **{n: mod0_off + v for n, v in zip(names, fields)}}
    return bytes(image), layout


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    for name in sorted(os.listdir(src)):
        path = os.path.join(src, name)
        if not os.path.isfile(path):
            continue
        with open(path, "rb") as f:
            raw = f.read()
        if raw[:4] != b"NSO0":
            continue
        image, layout = parse_nso(raw)
        with open(os.path.join(dst, name + ".bin"), "wb") as f:
            f.write(image)
        with open(os.path.join(dst, name + ".json"), "w") as f:
            json.dump(layout, f, indent=2)
        segs = ", ".join(f"{s['name']}@{s['mem_off']:#x}+{s['size']:#x}" for s in layout["segments"])
        print(f"{name:8s} id={layout['module_id'][:16]} bss={layout['bss_size']:#x} {segs}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
