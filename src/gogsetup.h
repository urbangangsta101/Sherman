// Sherman - reading the game's files straight out of the GOG installer
// (setup_tom_clancys_rainbow_six_*.exe, an Inno Setup 5.5 installer).
#pragma once
#include <functional>
#include <string>

// Is this file an Inno Setup installer Sherman can read? (quick: looks for its loader header)
bool GogIsInstaller(const std::string& path);

// Writes the game's own files from the installer into outDir (which must exist): RainbowSix.exe,
// Constants.txt, data\... and MUSIC\... (the rest of what it installs, GOG's own files and the
// redistributables, is left out). progress(done, total) is called as files are written.
// false: error says why.
bool GogExtract(const std::string& installer, const std::string& outDir,
                const std::function<void(int, int)>& progress, std::string& error);
