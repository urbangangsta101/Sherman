# The game's PE image: sections, reading by virtual address, imports.
import struct

class Image:
    def __init__(self, path):
        self.data = d = open(path, 'rb').read()
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        assert d[pe:pe+4] == b'PE\0\0'
        nsec = struct.unpack_from('<H', d, pe + 6)[0]
        optsz = struct.unpack_from('<H', d, pe + 20)[0]
        opt = pe + 24
        self.entry_rva = struct.unpack_from('<I', d, opt + 16)[0]
        self.stamp = struct.unpack_from('<I', d, pe + 8)[0]
        self.image_size = struct.unpack_from('<I', d, opt + 56)[0]
        self.base = struct.unpack_from('<I', d, opt + 28)[0]
        self.entry = self.base + self.entry_rva
        self.sections = []
        so = opt + optsz
        for i in range(nsec):
            name, vsize, va, rsize, roff, _, _, _, _, chars = struct.unpack_from('<8sIIIIIIHHI', d, so + 40 * i)
            self.sections.append(dict(name=name.rstrip(b'\0').decode(), va=self.base + va,
                                      vsize=vsize, rsize=rsize, roff=roff, chars=chars))
        # the image as it is in memory (zero past the raw data)
        top = max(s['va'] + max(s['vsize'], s['rsize']) for s in self.sections)
        self.mem = bytearray(top - self.base)
        self.mem[0:0x400] = d[0:0x400]
        for s in self.sections:
            n = min(s['rsize'], s['vsize']) if s['vsize'] else s['rsize']
            o = s['va'] - self.base
            self.mem[o:o + n] = d[s['roff']:s['roff'] + n]
        self.text = next(s for s in self.sections if s['name'] == '.text')
        self.text_lo = self.text['va']; self.text_hi = self.text['va'] + max(self.text['vsize'], self.text['rsize'])
        # imports: IAT slot address -> "DLL!name"
        self.imports = {}
        dd = opt + 96
        imp_rva = struct.unpack_from('<I', d, dd + 8)[0]
        if imp_rva:
            o = imp_rva
            while True:
                oft, _, _, name_rva, ft = struct.unpack_from('<IIIII', self.mem, o)
                if not ft: break
                dll = self.cstr(self.base + name_rva)
                t = oft or ft
                i = 0
                while True:
                    ent = struct.unpack_from('<I', self.mem, t + 4 * i)[0]
                    if not ent: break
                    nm = ('#%d' % (ent & 0xffff)) if ent & 0x80000000 else self.cstr(self.base + ent + 2)
                    self.imports[self.base + ft + 4 * i] = dll + '!' + nm
                    i += 1
                o += 20

    def cstr(self, va):
        o = va - self.base; e = self.mem.index(b'\0', o)
        return self.mem[o:e].decode('latin-1')
    def u32(self, va): return struct.unpack_from('<I', self.mem, va - self.base)[0]
    def inside(self, va): return 0 <= va - self.base < len(self.mem)
    def in_text(self, va): return self.text_lo <= va < self.text_hi
    def section_of(self, va):
        for s in self.sections:
            if s['va'] <= va < s['va'] + max(s['vsize'], s['rsize']): return s['name']
        return None
    def bytes_at(self, va, n): o = va - self.base; return bytes(self.mem[o:o + n])
