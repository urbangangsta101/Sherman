// Sherman - Stage 3: loads the recompiled game's library (see rc_elf.cpp).
#pragma once
#include <cstdint>
#include <string>

// the library's rc_module function, or nullptr (err: why)
void* RcElfLoad(const std::string& path, std::string& err, uint8_t** base = nullptr, uint32_t* span = nullptr);
