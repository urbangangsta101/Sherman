// Sherman - the game's text drawing done by Sherman (textdraw.cpp), as platform.h's functions.
// In the Windows build they take over from Windows' when Sherman.ini [Platform] Text=Sherman
// (textdraw::g_on).
#pragma once
#include <cstdint>
namespace textdraw {
extern bool g_on;
void* DrawContextFor(void* wnd);
int DrawContextRelease(void* wnd, void* dc);
void* DrawContextLike(void* dc);
bool DrawContextDelete(void* dc);
void* BitmapLike(void* dc, int w, int h);
void* BitmapWithBits(void* dc, const void* info, uint32_t usage, void** bits, void* section, uint32_t offset);
int BitmapBits(void* dc, void* bmp, uint32_t start, uint32_t lines, void* bits, void* info, uint32_t usage);
void* FontFrom(const void* logFont);
void* DrawSelect(void* dc, void* obj);
bool DrawDelete(void* obj);
uint32_t DrawBackColour(void* dc, uint32_t colour);
uint32_t DrawTextColour(void* dc, uint32_t colour);
int DrawTextIn(void* dc, const char* text, int count, void* rect, uint32_t format);
int DrawCaps(void* dc, int index);
uint32_t SystemPalette(void* dc, uint32_t start, uint32_t count, void* entries);
// the game's way of making its font, by a set of these functions (for the comparison with Windows)
struct Ops {
    void* (*dcFor)(void*); int (*dcRelease)(void*, void*); void* (*dcLike)(void*); bool (*dcDelete)(void*);
    void* (*bmpLike)(void*, int, int); void* (*bmpBits)(void*, const void*, uint32_t, void**, void*, uint32_t);
    int (*getBits)(void*, void*, uint32_t, uint32_t, void*, void*, uint32_t); void* (*font)(const void*);
    void* (*select)(void*, void*); bool (*del)(void*); uint32_t (*back)(void*, uint32_t); uint32_t (*fore)(void*, uint32_t);
    int (*draw)(void*, const char*, int, void*, uint32_t); void (*flush)();
};
void Compare(const Ops& windows);
}  // namespace textdraw
