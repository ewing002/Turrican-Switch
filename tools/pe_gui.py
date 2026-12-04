# pe_gui.py <exe>: make a Windows exe a GUI program (subsystem 2, IMAGE_SUBSYSTEM_WINDOWS_GUI): started from Explorer
# or the launcher it opens no console window. The runtime keeps its log either way (runtime/platform/windows.c: the
# caller's pipe when it has one, else lasrecomp.log in the data folder). The build's own exe stays a console program.
import struct
import sys

path = sys.argv[1]
b = bytearray(open(path, 'rb').read())
pe = struct.unpack_from('<I', b, 0x3C)[0]
if b[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', b, pe + 24)[0] != 0x20B:
    sys.exit(f'{path}: not a PE32+ image')
off = pe + 24 + 68  # optional header: Subsystem
old = struct.unpack_from('<H', b, off)[0]
if old != 2:
    struct.pack_into('<H', b, off, 2)
    open(path, 'wb').write(b)
print(f'{path}: subsystem {old} -> 2')
