// Sherman setup - what the setup does, the same on Windows (setup.cpp) and Linux
// (setup_linux.cpp): checks the Rainbow Six folder (or the GOG installer), builds Sherman with
// the game's code and data from it, and copies the game's files. Paths are written Windows'
// way ("folder\file"); on Linux the file functions below turn the separators round and find
// each name whatever its letter case, as Windows does.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct SetupOptions {
    std::string src, dst;            // the Rainbow Six folder (or the GOG installer), where Sherman goes
    std::string defaultDst;          // the suggested destination (made if missing; any other must exist)
    std::string ewDir;               // the Eagle Watch CD (or a copy, or its disc image); empty: installed in the Rainbow Six folder
    std::string language;            // english, french or german ("" = from the Rainbow Six folder)
    bool migrate = false, plans = false, ew = false, ewSaves = false, ewPlans = false;
    bool quiet = false;              // no window (a destination of the user's own may then be made)
};

// what differs between the two: how the program is written and what starts it
struct SetupHost {
    void (*status)(const std::string& line, bool error);
    void (*progress)(int done, int total);
    const char* programName;         // "Sherman.exe" or "Sherman"
    // writes the program into dst (a folder name ending in its separator) with the game's
    // images after it (tail); then the film decoder's libraries. false: it has said why
    bool (*writeProgram)(const std::string& dst, const std::vector<uint8_t>& tail);
    bool (*writeLibraries)(const std::string& dst);
    // the Eagle Watch launcher (Windows: a shortcut); the line to show, empty if none was made
    std::string (*makeLaunchers)(const std::string& dst, bool eagleWatch);
    const char* runText;             // the last line: how to play
    const char* runTextEw;           // ... with Eagle Watch
    bool copyVoiceCodec;             // the voice codec (VCT32150.dll, MVoice.vxp) from the Rainbow Six folder too
    // TinyCC, for the recompiled game (setup_recomp.cpp): puts what it needs into work (a folder
    // name ending in its separator; at least its library, libtcc1.a); false: this setup has none
    bool (*writeCompiler)(const std::string& work);
    // runs it in work with these arguments; false: it could not be run or it failed (output: what it said)
    bool (*runCompiler)(const std::string& work, const std::vector<std::string>& args, std::string& output);
};

bool SetupInstall(const SetupOptions& o, const SetupHost& h);   // from a folder or the GOG installer
// the game's code recompiled into dst (setup_recomp.cpp); false: it has said why (in red)
struct GameImage;
// the game's code recompiled (setup_recomp.cpp), and its original instructions then taken out of
// the copies Sherman carries (img: Rainbow Six's; ewImg: Eagle Watch's, or none)
bool SetupRecompile(const std::string& dst, const std::vector<uint8_t>& exe, const std::vector<uint8_t>* ewExe, const SetupHost& h,
                    GameImage& img, GameImage* ewImg);

// for the window: what the chosen folders hold
extern const char* const kSetupLanguages[3];
bool SetupEagleWatchInstalledIn(const std::string& r6);
bool SetupEagleWatchMedia(const std::string& dir);
bool SetupEagleWatchImage(const std::string& path);   // a disc image of the Eagle Watch CD (.cue, .bin, .iso)
// the Rainbow Six box: 0 nothing usable, 1 a folder with a usable v1.04 RainbowSix.exe, 2 the GOG installer,
// 3 a folder whose RainbowSix.exe cannot be used (why: the reason)
int SetupRainbowSixKind(const std::string& path, std::string* why = nullptr);
void SetupRainbowSixLanguages(const std::string& path, bool have[3]);   // the languages it has text in
std::string SetupDetectLanguage(const std::string& r6);
std::string SetupDetectEwLanguage(const std::string& r6, int* languagesPresent = nullptr);
bool SetupHasCampaigns(const std::string& data, const char* ext);
bool SetupHasOwnPlans(const std::string& data, bool eagleWatch);

// the file functions (Windows-style paths)
namespace sfs {
bool IsDir(const std::string& p);
bool IsFile(const std::string& p);
std::string FullPath(const std::string& p);
std::string Slash(std::string p);                // ends with the separator
std::string Lower(std::string s);
bool MakeDirs(const std::string& p);
bool ReadAll(const std::string& p, std::vector<uint8_t>& out);
bool WriteAll(const std::string& p, const void* data, size_t n);
bool Copy(const std::string& from, const std::string& to);
bool DateAfter(const std::string& file, const std::string& other);   // file older than other: dated 2 s after it (true if changed)
bool Remove(const std::string& p);
bool Rename(const std::string& from, const std::string& to);
std::string ActualName(const std::string& p);   // the name of p's last part as the folder spells it ("" if missing)
void ListTree(const std::string& root, const std::string& rel, std::vector<std::string>& files, std::vector<std::string>& dirs);
void List(const std::string& dir, std::vector<std::string>& files, std::vector<std::string>& dirs);   // one level
void DeleteTree(const std::string& dir);
std::string Native(const std::string& p);        // the system's own spelling (Linux: '/' and the case found)
}
