// TextureTool - the conversions (texturetool_core.cpp), shared by the Windows program
// (texturetool.cpp) and the Linux one (texturetool_linux.cpp). See texturetool_core.cpp.
#pragma once
#include <string>
#include <vector>

#ifndef TOOL_VERSION
#define TOOL_VERSION "1.0"
#endif

extern void (*s_log)(const std::string&);   // where the lines of the log go
extern void (*s_pump)();                    // called after each file of a folder (the Windows window's messages)
extern int s_ok, s_failed, s_copied;         // the counts of the last conversion
void Log(const std::string& s);
bool IsDir(const std::string& p);
std::string Ext(const std::string& p);       // ".rsb" (lower case), or ""
void FolderToPng(const std::string& d);      // RSBs (and the game's BMPs) of a folder and its subfolders -> its Converted_to_PNG
void FolderToRsb(const std::string& d);      // a Converted_to_PNG folder (or any of PNGs/BMPs) -> Game_Ready_Textures
void FilesToPng(const std::vector<std::string>& fs);
void FilesToRsb(const std::vector<std::string>& fs);
void Finish(const char* what);               // logs the counts
int RunCommandLine(int argc, char** argv);   // files and folders given on the command line (-topng / -torsb)
