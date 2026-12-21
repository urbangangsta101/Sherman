// Sherman setup - CD images (discimage.cpp): the files of a disc image's first track, which holds
// the disc's data (ISO 9660, with Joliet's long names where the disc has them). An image is a
// .cue sheet with the .bin file (or one .bin per track) it names, a .bin alone, or an .iso.
// Paths are written Windows' way ("folder\file"), as the setup's own (setup_core.h).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace disc {

struct Entry {
    std::string path;                // relative, "folder\file"
    bool dir = false;
    uint64_t size = 0;
    std::vector<std::pair<uint32_t, uint32_t>> extents;   // (first sector, bytes) of each part of the file
};

// a file the setup may take as an image (by its name: .cue, .bin, .img, .iso)
bool IsImageName(const std::string& path);
// every folder and file on the image's data track; false: err says why
bool List(const std::string& image, std::vector<Entry>& out, std::string& err);
// every folder and file copied into dest (a folder that exists); false: err says why
bool Extract(const std::string& image, const std::string& dest, const std::function<void(int, int)>& progress, std::string& err);

}
