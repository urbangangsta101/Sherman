// Sherman setup - CD images: see discimage.h.
//
// The data track: a .cue sheet's TRACK 01 (its FILE, and where INDEX 01 starts in it), or a .bin
// whose first sector starts with a CD sector's sync bytes, or an .iso (plain 2048-byte sectors).
// Raw sectors (2352 bytes) carry their 2048 bytes of data after a 16-byte header (mode 1) or 24
// bytes (mode 2, form 1, as CD-ROM XA discs are). The file system: the volume descriptors from
// sector 16, Joliet's (UCS-2 names) chosen over the primary one when there is one, then the
// folders read from the root down. The image comes from anyone, so every name is checked
// (no folder separators, no "..") and every size and sector against the track.
#ifndef _WIN32
#define _FILE_OFFSET_BITS 64
#endif
#include "lang.h"
#include "discimage.h"
#include "setup_core.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <set>

namespace disc {
using namespace sfs;

namespace {

std::string Ext(const std::string& p) {
    size_t s = p.find_last_of("\\/"), d = p.find_last_of('.');
    return d == std::string::npos || (s != std::string::npos && d < s) ? std::string() : Lower(p.substr(d));
}
std::string Dir(const std::string& p) { size_t s = p.find_last_of("\\/"); return s == std::string::npos ? std::string() : p.substr(0, s + 1); }
std::string Base(const std::string& p) { size_t s = p.find_last_of("\\/"); return s == std::string::npos ? p : p.substr(s + 1); }

// the data track: which file, where its first sector is, and how its sectors are laid out
struct Track {
    std::string file;
    uint64_t start = 0;              // the byte where the track's sector 0 begins
    int sectorSize = 2048, dataAt = 0;
    uint64_t sectors = 0;            // how many sectors the file holds from there
};

FILE* Open(const std::string& p) { return fopen(Native(p).c_str(), "rb"); }
bool Seek(FILE* f, uint64_t at) {
#ifdef _WIN32
    return _fseeki64(f, (long long)at, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)at, SEEK_SET) == 0;
#endif
}
uint64_t FileSize(FILE* f) {
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END); long long n = _ftelli64(f);
#else
    fseeko(f, 0, SEEK_END); long long n = (long long)ftello(f);
#endif
    return n > 0 ? (uint64_t)n : 0;
}

// a raw sector's layout from its own header (the sync bytes, then the mode)
bool RawLayout(const uint8_t* h, int& dataAt) {
    static const uint8_t sync[12] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
    if (memcmp(h, sync, 12) != 0) return false;
    dataAt = h[15] == 2 ? 24 : 16;
    return true;
}

// a .cue sheet: the FILE that TRACK 01 is in, its mode, and its INDEX 01
bool ReadCue(const std::string& cue, Track& t, std::string& err) {
    std::vector<uint8_t> b;
    if (!ReadAll(cue, b) || b.size() > (1 << 20)) { err = TR("the cue sheet could not be read"); return false; }
    std::string text(b.begin(), b.end()), file, mode;
    bool inTrack1 = false, found = false;
    long index1 = -1;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find_first_of("\r\n", pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        size_t i = line.find_first_not_of(" \t");
        if (i == std::string::npos) continue;
        line = line.substr(i);
        std::string up = line; for (auto& c : up) c = (char)toupper((unsigned char)c);
        if (up.compare(0, 5, "FILE ") == 0) {
            if (found) break;                                   // (track 1's file is done)
            std::string rest = line.substr(5);
            size_t q = rest.find_first_not_of(" \t");
            if (q == std::string::npos) continue;
            if (rest[q] == '"') { size_t q2 = rest.find('"', q + 1); file = rest.substr(q + 1, q2 == std::string::npos ? std::string::npos : q2 - q - 1); }
            else { size_t q2 = rest.find_last_of(" \t"); file = rest.substr(q, q2 != std::string::npos && q2 > q ? q2 - q : std::string::npos); }
        } else if (up.compare(0, 6, "TRACK ") == 0) {
            if (found) break;
            int n = 0; char m[32] = {};
            if (sscanf(up.c_str() + 6, "%d %31s", &n, m) == 2 && n == 1) { inTrack1 = true; mode = m; }
            else inTrack1 = false;
        } else if (inTrack1 && up.compare(0, 6, "INDEX ") == 0) {
            int n = 0, mm = 0, ss = 0, ff = 0;
            if (sscanf(up.c_str() + 6, "%d %d:%d:%d", &n, &mm, &ss, &ff) == 4 && n == 1) { index1 = (mm * 60 + ss) * 75 + ff; found = true; }
        }
    }
    if (!found || file.empty()) { err = TR("the cue sheet has no first track"); return false; }
    if (mode == "AUDIO") { err = TR("the disc's first track is music, not data"); return false; }
    if (mode == "MODE1/2048" || mode == "MODE2/2048") { t.sectorSize = 2048; t.dataAt = 0; }
    else if (mode == "MODE1/2352") { t.sectorSize = 2352; t.dataAt = 16; }
    else if (mode == "MODE2/2352") { t.sectorSize = 2352; t.dataAt = 24; }
    else if (mode == "MODE2/2336") { t.sectorSize = 2336; t.dataAt = 8; }
    else { err = TRF("the cue sheet's first track is of a kind Sherman does not read (%s)", mode.c_str()); return false; }
    // the file beside the cue sheet (a full path in it, as some programs write: its name alone)
    std::string dir = Dir(cue);
    for (auto& c : file) if (c == '/') c = '\\';
    t.file = dir + file;
    if (!IsFile(t.file)) t.file = dir + Base(file);
    if (!IsFile(t.file)) { err = TRF("the file the cue sheet names (%s) is not beside it", Base(file).c_str()); return false; }
    t.start = (uint64_t)index1 * t.sectorSize;
    return true;
}

bool OpenTrack(const std::string& image, Track& t, std::string& err) {
    std::string ext = Ext(image);
    if (ext == ".cue") { if (!ReadCue(image, t, err)) return false; }
    else {
        t.file = image;
        FILE* f = Open(image);
        if (!f) { err = TR("the file could not be opened"); return false; }
        uint8_t h[16] = {};
        size_t n = fread(h, 1, 16, f);
        fclose(f);
        int dataAt = 0;
        if (n == 16 && RawLayout(h, dataAt)) { t.sectorSize = 2352; t.dataAt = dataAt; }
        else { t.sectorSize = 2048; t.dataAt = 0; }
    }
    FILE* f = Open(t.file);
    if (!f) { err = TRF("the file %s could not be opened", Base(t.file).c_str()); return false; }
    uint64_t size = FileSize(f);
    fclose(f);
    t.sectors = size > t.start ? (size - t.start) / t.sectorSize : 0;
    if (t.sectors < 17) { err = TR("the file is too short for a CD"); return false; }
    return true;
}

// reads sectors of the track (their 2048 bytes of data each)
struct Reader {
    Track t; FILE* f = nullptr;
    std::vector<uint8_t> raw;
    ~Reader() { if (f) fclose(f); }
    bool Read(uint32_t lba, uint32_t count, uint8_t* out) {
        if ((uint64_t)lba + count > t.sectors) return false;
        if (!Seek(f, t.start + (uint64_t)lba * t.sectorSize)) return false;
        if (t.sectorSize == 2048) return fread(out, 2048, count, f) == count;
        raw.resize((size_t)count * t.sectorSize);
        if (fread(raw.data(), t.sectorSize, count, f) != count) return false;
        for (uint32_t i = 0; i < count; i++) memcpy(out + (size_t)i * 2048, raw.data() + (size_t)i * t.sectorSize + t.dataAt, 2048);
        return true;
    }
};

uint32_t U32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// a name as it is on the disc: Joliet's UCS-2 (big-endian) as UTF-8, the primary volume's as it is;
// without the version (";1") and a lone trailing dot; "" if it cannot be a file's name here
std::string Name(const uint8_t* p, int n, bool joliet) {
    std::string s;
    if (joliet) {
        for (int i = 0; i + 1 < n; i += 2) {
            unsigned c = (p[i] << 8) | p[i + 1];
            if (c < 0x80) s += (char)c;
            else if (c < 0x800) { s += (char)(0xc0 | (c >> 6)); s += (char)(0x80 | (c & 0x3f)); }
            else { s += (char)(0xe0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 0x3f)); s += (char)(0x80 | (c & 0x3f)); }
        }
    } else s.assign((const char*)p, n);
    size_t v = s.find(';');
    if (v != std::string::npos) s.erase(v);
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s.empty() || s == "." || s == "..") return "";
    for (char c : s) if (c == '/' || c == '\\' || c == ':' || (unsigned char)c < 32) return "";
    return s;
}

struct Walker {
    Reader& r; bool joliet; std::vector<Entry>& out; std::string& err;
    std::set<uint32_t> seen;
    bool Dir(uint32_t lba, uint32_t size, const std::string& prefix, int depth) {
        if (depth > 16 || !seen.insert(lba).second) return true;          // (a folder met again: not walked twice)
        uint32_t n = (size + 2047) / 2048;
        if (n == 0 || n > 4096) { err = TR("a folder on the disc is damaged"); return false; }
        std::vector<uint8_t> d((size_t)n * 2048);
        if (!r.Read(lba, n, d.data())) { err = TR("a folder on the disc could not be read"); return false; }
        std::string lastName; size_t lastIndex = 0; bool lastMore = false;
        for (uint32_t s = 0; s < n; s++) {
            size_t o = (size_t)s * 2048, end = o + 2048;
            while (o + 34 <= end) {
                const uint8_t* rec = d.data() + o;
                int len = rec[0];
                if (len == 0) break;                                       // (the rest of this sector: none)
                if (len < 34 || o + len > end) { err = TR("a folder on the disc is damaged"); return false; }
                int nl = rec[32];
                if (33 + nl > len) { err = TR("a folder on the disc is damaged"); return false; }
                uint32_t ext = U32(rec + 2), bytes = U32(rec + 10);
                uint8_t flags = rec[25];
                o += len;
                if (nl == 1 && (rec[33] == 0 || rec[33] == 1)) continue;   // (. and ..)
                std::string name = Name(rec + 33, nl, joliet);
                if (name.empty()) continue;
                if (out.size() > 200000) { err = TR("the disc has too many files"); return false; }
                if (flags & 2) {
                    Entry e; e.path = prefix + name; e.dir = true;
                    out.push_back(e);
                    if (!Dir(ext, bytes, e.path + "\\", depth + 1)) return false;
                    lastMore = false;
                    continue;
                }
                if ((uint64_t)ext + (bytes + 2047ull) / 2048 > r.t.sectors) { err = TRF("a file on the disc lies past the end of the image (%s)", (prefix + name).c_str()); return false; }
                if (lastMore && name == lastName) {                       // (the next part of a file in several parts)
                    out[lastIndex].extents.push_back({ ext, bytes }); out[lastIndex].size += bytes;
                } else {
                    Entry e; e.path = prefix + name; e.size = bytes; e.extents.push_back({ ext, bytes });
                    out.push_back(e); lastIndex = out.size() - 1; lastName = name;
                }
                lastMore = (flags & 0x80) != 0;
            }
        }
        return true;
    }
};

bool Open(const std::string& image, Reader& r, std::string& err) {
    if (!OpenTrack(image, r.t, err)) return false;
    r.f = Open(r.t.file);
    if (!r.f) { err = TRF("the file %s could not be opened", Base(r.t.file).c_str()); return false; }
    return true;
}

}  // namespace

bool IsImageName(const std::string& path) {
    std::string e = Ext(path);
    return e == ".cue" || e == ".bin" || e == ".img" || e == ".iso";
}

bool List(const std::string& image, std::vector<Entry>& out, std::string& err) {
    out.clear();
    Reader r;
    if (!Open(image, r, err)) return false;
    // the volume descriptors: the primary one, and Joliet's (its escape sequence %/@, %/C or %/E)
    uint8_t vd[2048], root[34] = {}; bool have = false, joliet = false;
    for (uint32_t s = 16; s < 48; s++) {
        if (!r.Read(s, 1, vd)) break;
        if (memcmp(vd + 1, "CD001", 5) != 0) break;
        if (vd[0] == 255) break;
        if (vd[0] == 1 && !have) { memcpy(root, vd + 156, 34); have = true; }
        if (vd[0] == 2 && vd[88] == 0x25 && vd[89] == 0x2f && (vd[90] == 0x40 || vd[90] == 0x43 || vd[90] == 0x45)) {
            memcpy(root, vd + 156, 34); have = true; joliet = true;
        }
    }
    if (!have) { err = TR("no CD file system was found in it (its first track is not a data track)"); return false; }
    Walker w{ r, joliet, out, err };
    return w.Dir(U32(root + 2), U32(root + 10), "", 0);
}

bool Extract(const std::string& image, const std::string& dest, const std::function<void(int, int)>& progress, std::string& err) {
    std::vector<Entry> list;
    if (!List(image, list, err)) return false;
    Reader r;
    if (!Open(image, r, err)) return false;
    uint64_t total = 0, done = 0;
    for (auto& e : list) total += e.size;
    std::string base = Slash(dest);
    std::vector<uint8_t> buf(64 * 2048);
    auto report = [&] { if (progress) progress((int)(done >> 16), (int)(total >> 16) > 0 ? (int)(total >> 16) : 1); };
    for (auto& e : list) {
        std::string to = base + e.path;
        if (e.dir) { if (!MakeDirs(to)) { err = TRF("could not create %s", to.c_str()); return false; } continue; }
        MakeDirs(Dir(to));
        FILE* o = fopen(Native(to).c_str(), "wb");
        if (!o) { err = TRF("could not write %s", to.c_str()); return false; }
        bool ok = true;
        for (auto& x : e.extents) {
            uint32_t lba = x.first; uint64_t left = x.second;
            while (left > 0 && ok) {
                uint32_t n = (uint32_t)std::min<uint64_t>((left + 2047) / 2048, 64);
                if (!r.Read(lba, n, buf.data())) { err = TRF("the image could not be read (%s)", e.path.c_str()); ok = false; break; }
                size_t bytes = (size_t)std::min<uint64_t>(left, (uint64_t)n * 2048);
                if (fwrite(buf.data(), 1, bytes, o) != bytes) { err = TRF("could not write %s", to.c_str()); ok = false; break; }
                lba += n; left -= bytes; done += bytes;
                report();
            }
            if (!ok) break;
        }
        if (fclose(o) != 0 && ok) { err = TRF("could not write %s", to.c_str()); ok = false; }
        if (!ok) return false;
    }
    return true;
}

}  // namespace disc
