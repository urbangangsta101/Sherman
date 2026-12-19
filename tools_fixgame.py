# Post-link step: mark Sherman.exe's reserved game area as uninitialised read/write/execute memory.
import sys, struct
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsize = struct.unpack_from('<H', d, pe + 20)[0]
sec = pe + 24 + optsize
for i in range(nsec):
    o = sec + i * 40
    if d[o:o + 8].rstrip(b'\0') == b'.game':
        struct.pack_into('<I', d, o + 36, 0xE0000080)   # UNINITIALIZED_DATA | EXECUTE | READ | WRITE
        open(p, 'wb').write(d)
        print('fixed .game section flags')
        break
else:
    sys.exit('no .game section')
