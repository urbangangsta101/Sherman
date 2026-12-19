// Sherman - Stage 3: loads the recompiled game the setup made (an i386 ELF shared library, from
// TinyCC) into Sherman, on Windows and on Linux alike. TinyCC's Windows target keeps long double
// at 64 bits, where the recompiled x87 code needs the processor's 80: so both systems' setups
// make the same library (TinyCC's i386 target) and this loads it, without the system's loader.
// Only what TinyCC writes is taken: the loadable segments, and relocations of the kinds below
// against symbols the library defines itself.
#include "rc_elf.h"
#include "../common.h"
#include "../platform.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace {
struct Ehdr { uint8_t ident[16]; uint16_t type, machine; uint32_t version, entry, phoff, shoff, flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct Phdr { uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align; };
struct Sym { uint32_t name, value, size; uint8_t info, other; uint16_t shndx; };
struct Rel { uint32_t offset, info; };
enum { PT_LOAD = 1, PT_DYNAMIC = 2 };
enum { DT_NULL = 0, DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_REL = 17, DT_RELSZ = 18, DT_RELENT = 19, DT_JMPREL = 23, DT_PLTRELSZ = 2 };
enum { R_386_NONE = 0, R_386_32 = 1, R_386_PC32 = 2, R_386_GLOB_DAT = 6, R_386_JMP_SLOT = 7, R_386_RELATIVE = 8 };
}

void* RcElfLoad(const std::string& path, std::string& err, uint8_t** baseOut, uint32_t* spanOut) {
    uint32_t e = 0;
    plat::File* f = plat::FileOpen(path, 1, 1, plat::OpenExisting, 0, e);
    if (!f) { err = "could not be opened"; return nullptr; }
    uint64_t size = 0;
    plat::FileSize(f, size);
    if (size < sizeof(Ehdr) || size > (512u << 20)) { plat::FileClose(f); err = "is not a library made by Sherman's setup"; return nullptr; }
    std::vector<uint8_t> d((size_t)size);
    uint32_t got = 0;
    bool ok = plat::FileRead(f, d.data(), (uint32_t)size, got) && got == size;
    plat::FileClose(f);
    if (!ok) { err = "could not be read"; return nullptr; }

    const Ehdr& h = *(const Ehdr*)d.data();
    if (memcmp(h.ident, "\x7f" "ELF\x01\x01", 6) || h.type != 3 || h.machine != 3 || h.phentsize != sizeof(Phdr) ||
        h.phoff + (uint64_t)h.phnum * sizeof(Phdr) > size) { err = "is not a library made by Sherman's setup"; return nullptr; }
    const Phdr* ph = (const Phdr*)(d.data() + h.phoff);
    uint32_t span = 0;
    const Phdr* dyn = nullptr;
    for (int k = 0; k < h.phnum; k++) {
        if (ph[k].type == PT_LOAD) {
            if (ph[k].filesz > ph[k].memsz || ph[k].offset + (uint64_t)ph[k].filesz > size || ph[k].vaddr + (uint64_t)ph[k].memsz > (1u << 30)) { err = "is damaged"; return nullptr; }
            span = std::max(span, ph[k].vaddr + ph[k].memsz);
        }
        if (ph[k].type == PT_DYNAMIC) dyn = &ph[k];
    }
    if (!span || !dyn) { err = "is damaged"; return nullptr; }
    uint8_t* base = (uint8_t*)plat::CodeAllocate(span);
    if (!base) { err = "could not be loaded (there was no memory for it)"; return nullptr; }
    memset(base, 0, span);
    for (int k = 0; k < h.phnum; k++)
        if (ph[k].type == PT_LOAD) memcpy(base + ph[k].vaddr, d.data() + ph[k].offset, ph[k].filesz);
    auto fail = [&](const char* why) -> void* { plat::CodeFree(base); err = why; return nullptr; };
    auto in = [&](uint32_t at, uint32_t n) { return at <= span && n <= span - at; };

    uint32_t symtab = 0, strtab = 0, hash = 0, rel = 0, relsz = 0, jmprel = 0, pltsz = 0;
    if (!in(dyn->vaddr, dyn->memsz)) return fail("is damaged");
    for (const uint32_t* t = (const uint32_t*)(base + dyn->vaddr); (const uint8_t*)t + 8 <= base + dyn->vaddr + dyn->memsz && t[0] != DT_NULL; t += 2) {
        switch (t[0]) {
        case DT_SYMTAB: symtab = t[1]; break;
        case DT_STRTAB: strtab = t[1]; break;
        case DT_HASH: hash = t[1]; break;
        case DT_REL: rel = t[1]; break;
        case DT_RELSZ: relsz = t[1]; break;
        case DT_JMPREL: jmprel = t[1]; break;
        case DT_PLTRELSZ: pltsz = t[1]; break;
        case DT_RELENT: if (t[1] != sizeof(Rel)) return fail("is damaged"); break;
        }
    }
    if (!symtab || !strtab || !hash || !in(hash, 8)) return fail("is damaged");
    uint32_t nsyms = ((const uint32_t*)(base + hash))[1];
    if (!in(symtab, nsyms * (uint32_t)sizeof(Sym))) return fail("is damaged");
    const Sym* syms = (const Sym*)(base + symtab);
    auto symAddr = [&](uint32_t idx, uint32_t& v) {
        if (idx >= nsyms || syms[idx].shndx == 0) return false;     // (undefined: it would need another library)
        v = (uint32_t)(uintptr_t)base + syms[idx].value;
        return true;
    };
    auto apply = [&](uint32_t at, uint32_t n) -> bool {
        if (!n) return true;
        if (!in(at, n)) return false;
        for (const Rel* r = (const Rel*)(base + at); r < (const Rel*)(base + at + n); r++) {
            if (!in(r->offset, 4)) return false;
            uint32_t* p = (uint32_t*)(base + r->offset);
            uint32_t type = r->info & 0xff, s = 0;
            switch (type) {
            case R_386_NONE: break;
            case R_386_RELATIVE: *p += (uint32_t)(uintptr_t)base; break;
            case R_386_32: if (!symAddr(r->info >> 8, s)) return false; *p += s; break;
            case R_386_PC32: if (!symAddr(r->info >> 8, s)) return false; *p += s - (uint32_t)(uintptr_t)p; break;
            case R_386_GLOB_DAT: case R_386_JMP_SLOT: if (!symAddr(r->info >> 8, s)) return false; *p = s; break;
            default: return false;
            }
        }
        return true;
    };
    if (!apply(rel, relsz) || !apply(jmprel, pltsz)) return fail("has a reference Sherman cannot follow");
    for (uint32_t k = 1; k < nsyms; k++) {
        if (!in(strtab + syms[k].name, 10)) continue;
        if (!strcmp((const char*)base + strtab + syms[k].name, "rc_module") && syms[k].shndx) {
            if (baseOut) *baseOut = base;
            if (spanOut) *spanOut = span;
            return base + syms[k].value;
        }
    }
    return fail("is not a recompiled game");
}
