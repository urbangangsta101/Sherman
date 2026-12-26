// Sherman - reading the game's files straight out of the GOG installer.
//
// The GOG installer of Rainbow Six is an Inno Setup 5.5.7 (Unicode) installer: one .exe with
// everything inside it. Its layout (as documented by innoextract, which this follows):
//   - a loader table (found by its magic) giving where the setup's header and its data are;
//   - at the header: a 64-byte version string, then two blocks, each a CRC32-checked series of
//     4 KB pieces holding an LZMA1 stream: the first has the setup's header and its entries
//     (languages, messages, ..., directories, files, ...), the second the data entries (where each
//     file's bytes are, 74 bytes each);
//   - at the data: chunks ("zlb\x1a"), stored or LZMA1-compressed, holding the files' bytes.
// GOG ships most files in "GOG Galaxy" form: each file is stored zlib-compressed under a
// temporary name, in one or more parts, and its real name is in the arguments of the scripts the
// installer runs for it: before_install('<md5>', '<name>', <parts>) on the first part and
// after_install('<md5>', <compressed size>, <size>) on every part.
//
// Only the header's strings and counts are read field by field; the file entries are found by
// their own structure: the one place in the first block where exactly as many well-formed file
// entries as the header counts follow one another (the entries before them are of other kinds
// whose layout Sherman does not need).
#include "lang.h"
#include "gogsetup.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cerrno>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif
extern "C" {
#include "third_party/lzma/LzmaDec.h"
#include "third_party/lzma/Lzma2Dec.h"
#include "third_party/tinf/tinf.h"
}

namespace {

uint32_t U32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
uint64_t U64(const uint8_t* p) { return U32(p) | (uint64_t)U32(p + 4) << 32; }

struct Reader {
    FILE* f = nullptr;
    uint64_t size = 0;
    ~Reader() { if (f) fclose(f); }
    bool Open(const std::string& path) {
        f = fopen(path.c_str(), "rb");
        if (!f) return false;
#ifdef _WIN32
        _fseeki64(f, 0, SEEK_END); size = (uint64_t)_ftelli64(f);
#else
        fseeko(f, 0, SEEK_END); size = (uint64_t)ftello(f);
#endif
        return true;
    }
    bool Read(uint64_t off, size_t n, std::vector<uint8_t>& out) {
        out.resize(n);
        if (off + n > size) return false;
#ifdef _WIN32
        if (_fseeki64(f, (long long)off, SEEK_SET) != 0) return false;
#else
        if (fseeko(f, (off_t)off, SEEK_SET) != 0) return false;
#endif
        return n == 0 || fread(out.data(), 1, n, f) == n;
    }
};

void* LzAlloc(ISzAllocPtr, size_t n) { return malloc(n); }
void LzFree(ISzAllocPtr, void* p) { free(p); }
const ISzAlloc kLzAlloc = { LzAlloc, LzFree };

// an LZMA1 stream as Inno writes it: 5 bytes of properties, then the data (no size, maybe no end mark)
bool Lzma1(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t expect = 0) {
    if (n < 5) return false;
    CLzmaDec dec; LzmaDec_Construct(&dec);
    if (LzmaDec_Allocate(&dec, in, LZMA_PROPS_SIZE, &kLzAlloc) != SZ_OK) return false;
    LzmaDec_Init(&dec);
    out.clear();
    size_t inPos = 5;
    std::vector<uint8_t> buf(1 << 20);
    bool ok = true;
    for (;;) {
        SizeT outLen = buf.size(), inLen = n - inPos;
        ELzmaStatus st;
        SRes r = LzmaDec_DecodeToBuf(&dec, buf.data(), &outLen, in + inPos, &inLen, LZMA_FINISH_ANY, &st);
        if (r != SZ_OK) { ok = false; break; }
        inPos += inLen;
        out.insert(out.end(), buf.begin(), buf.begin() + outLen);
        if (st == LZMA_STATUS_FINISHED_WITH_MARK) break;
        if (expect && out.size() >= expect) break;
        if (inPos >= n && outLen == 0) break;            // all the input used
        if (inLen == 0 && outLen == 0) { ok = false; break; }
    }
    LzmaDec_Free(&dec, &kLzAlloc);
    if (expect && out.size() < expect) return false;
    return ok;
}

// an LZMA2 stream as Inno writes it: 1 byte of properties (the dictionary size), then the data
bool Lzma2(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t expect) {
    if (n < 1) return false;
    CLzma2Dec dec; Lzma2Dec_CONSTRUCT(&dec);
    if (Lzma2Dec_Allocate(&dec, in[0], &kLzAlloc) != SZ_OK) return false;
    Lzma2Dec_Init(&dec);
    out.clear();
    size_t inPos = 1;
    std::vector<uint8_t> buf(1 << 20);
    bool ok = true;
    for (;;) {
        SizeT outLen = buf.size(), inLen = n - inPos;
        ELzmaStatus st;
        SRes r = Lzma2Dec_DecodeToBuf(&dec, buf.data(), &outLen, in + inPos, &inLen, LZMA_FINISH_ANY, &st);
        if (r != SZ_OK) { ok = false; break; }
        inPos += inLen;
        out.insert(out.end(), buf.begin(), buf.begin() + outLen);
        if (st == LZMA_STATUS_FINISHED_WITH_MARK) break;
        if (expect && out.size() >= expect) break;
        if (inLen == 0 && outLen == 0) { if (inPos < n) ok = false; break; }
    }
    Lzma2Dec_Free(&dec, &kLzAlloc);
    if (out.size() < expect) return false;
    return ok;
}

// one of the header's blocks at off; next: where the one after it starts
bool ReadBlock(Reader& r, uint64_t off, std::vector<uint8_t>& out, uint64_t& next, std::string& err) {
    std::vector<uint8_t> h;
    if (!r.Read(off, 9, h)) { err = TR("the installer is cut short"); return false; }
    uint32_t crc = U32(h.data()), stored = U32(h.data() + 4);
    bool compressed = h[8] != 0;
    if (tinf_crc32(h.data() + 4, 5) != crc) { err = TR("the installer's header is damaged (checksum)"); return false; }
    std::vector<uint8_t> raw;
    if (!r.Read(off + 9, stored, raw)) { err = TR("the installer is cut short"); return false; }
    std::vector<uint8_t> data; data.reserve(stored);
    for (size_t p = 0; p < raw.size();) {
        if (raw.size() - p < 4) { err = TR("the installer's header is damaged"); return false; }
        uint32_t c = U32(&raw[p]);
        size_t len = std::min<size_t>(4096, raw.size() - p - 4);
        if (tinf_crc32(&raw[p + 4], (unsigned)len) != c) { err = TR("the installer's header is damaged (checksum)"); return false; }
        data.insert(data.end(), raw.begin() + p + 4, raw.begin() + p + 4 + len);
        p += 4 + len;
    }
    next = off + 9 + stored;
    if (!compressed) { out.swap(data); return true; }
    if (!Lzma1(data.data(), data.size(), out)) { err = TR("the installer's header could not be unpacked"); return false; }
    return true;
}

struct Strm {
    const std::vector<uint8_t>& b; size_t p;
    bool Str(std::string* s) {                       // a Unicode (UTF-16) string: u32 byte count, then the text
        if (p + 4 > b.size()) return false;
        uint32_t n = U32(&b[p]);
        if (n > 0x10000 || (n & 1) || p + 4 + n > b.size()) return false;
        if (s) {
            s->clear();
            for (uint32_t i = 0; i < n; i += 2) {
                unsigned c = b[p + 4 + i] | b[p + 5 + i] << 8;
                s->push_back(c < 0x80 ? (char)c : '\x01');   // (only plain ASCII names are used)
            }
        }
        p += 4 + n;
        return true;
    }
    bool Bytes() {                                   // bytes (licence text, the compiled script): u32 count, then them
        if (p + 4 > b.size()) return false;
        uint32_t n = U32(&b[p]);
        if (n > b.size() - p - 4) return false;
        p += 4 + n;
        return true;
    }
};

struct FileEntry { std::string dest, check, after, before; uint32_t location; uint8_t type; };

// one file entry (Inno Setup 5.5.7, Unicode): 10 strings (source, destination, font name, assembly
// name, components, tasks, languages, check, after install, before install), Windows versions
// (20 bytes), location u32, attributes u32, external size u64, permission i16, 32 flags (4 bytes),
// type u8
bool ParseFile(const std::vector<uint8_t>& b, size_t& p, uint32_t dataCount, FileEntry& e) {
    Strm s{ b, p };
    std::string* dst[10] = { nullptr, &e.dest, nullptr, nullptr, nullptr, nullptr, nullptr, &e.check, &e.after, &e.before };
    for (int i = 0; i < 10; i++) if (!s.Str(dst[i])) return false;
    if (s.p + 43 > b.size()) return false;
    e.location = U32(&b[s.p + 20]);
    e.type = b[s.p + 42];
    if (e.type > 2 || (e.location >= dataCount && e.location != 0xffffffffu)) return false;
    if (!(e.dest.size() > 1 && e.dest[0] == '{') && !(e.dest.empty() && e.type == 1)) return false;
    p = s.p + 43;
    return true;
}

// the arguments of a script call "name('a', 'b', 3)" (empty if it is not that call)
std::vector<std::string> Call(const std::string& s, const char* name) {
    std::vector<std::string> a;
    size_t n = strlen(name);
    if (s.compare(0, n, name) != 0 || s.size() < n + 2 || s[n] != '(' || s.back() != ')') return a;
    size_t i = n + 1, end = s.size() - 1;
    while (i < end) {
        while (i < end && s[i] == ' ') i++;
        std::string v;
        if (s[i] == '\'') {
            i++;
            while (i < end && s[i] != '\'') v += s[i++];
            i++;
        } else while (i < end && s[i] != ',') v += s[i++];
        while (i < end && s[i] == ' ') i++;
        a.push_back(v);
        if (i < end && s[i] == ',') i++;
    }
    return a;
}

std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

bool MakeDir(const std::string& d) {
#ifdef _WIN32
    return CreateDirectoryA(d.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
#else
    return mkdir(d.c_str(), 0777) == 0 || errno == EEXIST;
#endif
}
const char kSep =
#ifdef _WIN32
    '\\';
#else
    '/';
#endif

struct DataEntry { uint32_t chunkOff; uint64_t fileOff, fileSize, chunkSize; uint16_t flags; };

// the bytes of a data entry (the chunk unpacked if it is compressed; the last one is kept)
bool DataBytes(Reader& r, uint64_t dataBase, const DataEntry& d, std::vector<uint8_t>& out, std::string& err) {
    static uint32_t cachedOff = 0xffffffffu; static std::vector<uint8_t> cached;
    std::vector<uint8_t> m;
    if (!r.Read(dataBase + d.chunkOff, 4, m) || memcmp(m.data(), "zlb\x1a", 4) != 0) { err = TR("a file in the installer is not where it should be"); return false; }
    if (d.flags & 0x40) { err = TR("the installer is encrypted"); return false; }
    if (d.fileSize == 0) { out.clear(); return true; }
    if (d.flags & 0x80) {                              // ChunkCompressed: LZMA2 (GOG's) or LZMA1
        if (cachedOff != d.chunkOff) {
            std::vector<uint8_t> raw;
            if (!r.Read(dataBase + d.chunkOff + 4, (size_t)d.chunkSize, raw)) { err = TR("the installer is cut short"); return false; }
            cachedOff = 0xffffffffu;
            size_t want = (size_t)(d.fileOff + d.fileSize);
            // (the first byte: LZMA2's dictionary size is at most 40; LZMA1's properties byte is larger in practice)
            bool lz2 = !raw.empty() && raw[0] <= 40;
            if (!(lz2 ? Lzma2(raw.data(), raw.size(), cached, want) : Lzma1(raw.data(), raw.size(), cached, want))) { err = TR("a file in the installer could not be unpacked"); return false; }
            cachedOff = d.chunkOff;
        }
        if (d.fileOff + d.fileSize > cached.size()) { err = TR("a file in the installer could not be unpacked"); return false; }
        out.assign(cached.begin() + d.fileOff, cached.begin() + d.fileOff + d.fileSize);
    } else if (!r.Read(dataBase + d.chunkOff + 4 + d.fileOff, (size_t)d.fileSize, out)) { err = TR("the installer is cut short"); return false; }
    if (d.flags & 0x10) {                              // CallInstructionOptimized (Inno 5.3.9+ x86 call filter)
        size_t n = out.size(), i = 0;
        uint8_t* b = out.data();
        while (i < n) {
            uint8_t c = b[i++];
            if (c != 0xe8 && c != 0xe9) continue;
            if (0x10000 - ((i - 1) % 0x10000) < 5) continue;
            if (i + 4 > n) break;
            if (b[i + 3] == 0x00 || b[i + 3] == 0xff) {
                uint32_t addr = (uint32_t)(i + 4) & 0xffffff;
                uint32_t rel = (b[i] | b[i + 1] << 8 | b[i + 2] << 16) - addr;
                b[i] = (uint8_t)rel; b[i + 1] = (uint8_t)(rel >> 8); b[i + 2] = (uint8_t)(rel >> 16);
                if (rel & 0x800000) b[i + 3] = (uint8_t)~b[i + 3];
            }
            i += 4;
        }
    }
    return true;
}

// the loader table: where the header and the data are
bool FindLoader(Reader& r, uint64_t& header, uint64_t& data) {
    static const uint8_t kMagic[2][12] = { { 'r', 'D', 'l', 'P', 't', 'S', 0xcd, 0xe6, 0xd7, '{', 0x0b, '*' },
                                           { 'n', 'S', '5', 'W', '7', 'd', 'T', 0x83, 0xaa, 0x1b, 0x0f, 'j' } };
    std::vector<uint8_t> b;
    size_t n = (size_t)std::min<uint64_t>(r.size, 8u << 20);
    if (!r.Read(0, n, b)) return false;
    for (size_t p = 0; p + 44 <= n; p++) {
        if (b[p] != 'r' && b[p] != 'n') continue;
        if (memcmp(&b[p], kMagic[0], 12) != 0 && memcmp(&b[p], kMagic[1], 12) != 0) continue;
        // magic, revision, (unused), exe offset, exe size, exe crc, header offset, data offset; crc of all that
        if (tinf_crc32(&b[p], 40) != U32(&b[p + 40])) continue;
        header = U32(&b[p + 32]); data = U32(&b[p + 36]);
        return header < r.size && data < r.size;
    }
    return false;
}

} // namespace

bool GogIsInstaller(const std::string& path) {
    Reader r;
    if (!r.Open(path)) return false;
    uint64_t h, d;
    return FindLoader(r, h, d);
}

bool GogExtract(const std::string& installer, const std::string& outDir,
                const std::function<void(int, int)>& progress, std::string& err) {
    Reader r;
    if (!r.Open(installer)) { err = TRF("could not open %s", installer.c_str()); return false; }
    uint64_t hdrOff, dataBase;
    if (!FindLoader(r, hdrOff, dataBase)) { err = TR("it is not an Inno Setup installer"); return false; }
    std::vector<uint8_t> id;
    if (!r.Read(hdrOff, 64, id)) { err = TR("the installer is cut short"); return false; }
    std::string ver((const char*)id.data(), strnlen((const char*)id.data(), 64));
    // the versions with this layout (the header's strings and the entries read below)
    int a = 0, b = 0, c = 0;
    char u[8] = {};
    if (sscanf(ver.c_str(), "Inno Setup Setup Data (%d.%d.%d) %7s", &a, &b, &c, u) != 4 || strcmp(u, "(u)") != 0 ||
        !((a == 5 && b == 5 && c >= 7) || (a == 5 && b == 6 && c == 0))) {
        err = TRF("this installer is a version Sherman cannot read (%s)", ver.c_str()); return false;
    }
    std::vector<uint8_t> b1, b2;
    uint64_t next, next2;
    if (!ReadBlock(r, hdrOff + 64, b1, next, err) || !ReadBlock(r, next, b2, next2, err)) return false;
    // the header: 28 strings, the licence and information texts and the compiled script, then the entry counts
    Strm s{ b1, 0 };
    std::string appName;
    for (int i = 0; i < 32; i++) if (!(i < 28 ? s.Str(i == 0 ? &appName : nullptr) : s.Bytes())) { err = TR("the installer's header could not be read"); return false; }
    if (s.p + 64 > b1.size()) { err = TR("the installer's header could not be read"); return false; }
    uint32_t cnt[16];
    for (int i = 0; i < 16; i++) cnt[i] = U32(&b1[s.p + 4 * i]);
    uint32_t fileCount = cnt[7], dataCount = cnt[8];
    if (b2.size() != (size_t)dataCount * 74 || fileCount == 0 || fileCount > 1000000) { err = TR("the installer's header could not be read (entries)"); return false; }
    // the file entries
    std::vector<FileEntry> files;
    size_t start = 0; int starts = 0;
    for (size_t p = s.p + 64; p + 51 < b1.size(); p++) {
        size_t q = p; uint32_t k = 0; FileEntry e;
        for (; k < fileCount; k++) if (!ParseFile(b1, q, dataCount, e)) break;
        if (k == fileCount) { if (!starts++) start = p; p = q - 1; }   // (on past them: none may start inside)
    }
    if (starts != 1) { err = TR("the installer's list of files could not be found"); return false; }
    files.resize(fileCount);
    for (size_t q = start, k = 0; k < fileCount; k++) ParseFile(b1, q, dataCount, files[k]);
    std::vector<DataEntry> data(dataCount);
    for (uint32_t k = 0; k < dataCount; k++) {
        const uint8_t* d = &b2[k * 74];
        data[k] = { U32(d + 8), U64(d + 12), U64(d + 20), U64(d + 28), (uint16_t)(d[72] | d[73] << 8) };
    }
    // what to write: name (relative, '\'), and its parts (data entry, zlib size or 0 for raw)
    struct Part { uint32_t entry; bool zlib; uint64_t size; };
    struct Out { std::string name; std::vector<Part> parts; uint64_t size = 0; };
    std::vector<Out> outs;
    auto wanted = [](std::string n) {
        for (auto& ch : n) if (ch == '/') ch = '\\';
        std::string l = Lower(n);
        // (a part of the path that is ".." would leave the folder; ".." inside a name is fine:
        // the game has mps_lrg_dropdown..RSB)
        std::string w = "\\" + l + "\\";
        if (w.find("\\..\\") != std::string::npos || w.find("\\.\\") != std::string::npos || l.find(':') != std::string::npos || l.find('\x01') != std::string::npos || l.empty() || l[0] == '\\') return std::string();
        if (l == "rainbowsix.exe" || l == "constants.txt" || l == "vct32150.dll" || l == "mvoice.vxp" || l.compare(0, 5, "data\\") == 0 || l.compare(0, 6, "music\\") == 0) return n;
        return std::string();
    };
    for (size_t k = 0; k < files.size(); k++) {
        const FileEntry& e = files[k];
        std::vector<std::string> st = Call(e.before, "before_install");
        if (!st.empty()) {
            if (st.size() < 3) { err = TRF("the installer's list of files could not be read (%s)", e.before.c_str()); return false; }
            int parts = atoi(st[2].c_str()); if (parts < 1) parts = 1;
            Out o; o.name = wanted(st[1]);
            for (int i = 0; i < parts; i++) {
                if (k + i >= files.size()) { err = TR("the installer's list of files is incomplete"); return false; }
                const FileEntry& pe = files[k + i];
                std::vector<std::string> pi = Call(pe.after, "after_install");
                if (pi.size() < 3 || pe.location >= dataCount) { err = TRF("the installer's list of files could not be read (%s)", pe.after.c_str()); return false; }
                uint64_t csz = strtoull(pi[1].c_str(), nullptr, 10), usz = strtoull(pi[2].c_str(), nullptr, 10);
                if (data[pe.location].fileSize != csz) { err = TR("the installer's list of files does not match its contents"); return false; }
                o.parts.push_back({ pe.location, true, usz }); o.size += usz;
            }
            if (!o.name.empty()) outs.push_back(o);
            k += parts - 1;
            continue;
        }
        if (!Call(e.before, "before_install_dependency").empty()) continue;   // (redistributables)
        // a file installed as it is: "{app}\<name>"
        std::string ld = Lower(e.dest);
        if (e.location < dataCount && (ld.compare(0, 6, "{app}\\") == 0 || ld.compare(0, 6, "{app}/") == 0)) {
            Out o; o.name = wanted(e.dest.substr(6));
            o.parts.push_back({ e.location, false, data[e.location].fileSize }); o.size = data[e.location].fileSize;
            if (!o.name.empty()) outs.push_back(o);
        }
    }
    bool haveExe = false;
    for (auto& o : outs) if (Lower(o.name) == "rainbowsix.exe") haveExe = true;
    if (!haveExe) { err = TR("there is no RainbowSix.exe in this installer: is it the Rainbow Six installer?"); return false; }
    // write them
    std::string root = outDir;
    if (!root.empty() && root.back() != kSep) root += kSep;
    int done = 0;
    for (auto& o : outs) {
        std::string rel = o.name;
        for (auto& ch : rel) if (ch == '\\') ch = kSep;
        for (size_t p = rel.find(kSep); p != std::string::npos; p = rel.find(kSep, p + 1)) MakeDir(root + rel.substr(0, p));
        std::vector<uint8_t> all; all.reserve((size_t)o.size);
        for (auto& part : o.parts) {
            std::vector<uint8_t> raw;
            if (!DataBytes(r, dataBase, data[part.entry], raw, err)) return false;
            if (part.zlib) {                                  // GOG Galaxy part: zlib
                size_t at = all.size();
                all.resize(at + (size_t)part.size);
                unsigned len = (unsigned)part.size;
                if (raw.empty() && part.size == 0) continue;
                if (tinf_zlib_uncompress(all.data() + at, &len, raw.data(), (unsigned)raw.size()) != TINF_OK || len != part.size) {
                    err = TRF("could not unpack %s from the installer", o.name.c_str()); return false;
                }
            } else all.insert(all.end(), raw.begin(), raw.end());
        }
        if (all.size() != o.size) { err = TRF("could not unpack %s from the installer (size)", o.name.c_str()); return false; }
        FILE* f = fopen((root + rel).c_str(), "wb");
        if (!f) { err = TRF("could not write %s", (root + rel).c_str()); return false; }
        bool ok = all.empty() || fwrite(all.data(), 1, all.size(), f) == all.size();
        if (fclose(f) != 0) ok = false;
        if (!ok) { err = TRF("could not write %s (is the disk full?)", (root + rel).c_str()); return false; }
        if (progress) progress(++done, (int)outs.size());
    }
    return true;
}
