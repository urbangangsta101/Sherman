// Sherman - the SDL3 window backend's functions (platform_sdl_window.cpp), as platform.h's.
// In the Windows build they take over from the Windows ones when Sherman.ini [Platform]
// Window=SDL (sdlw::g_on).
#pragma once
#include <cstdint>
#include <utility>
#include <vector>
#include "platform.h"
namespace sdlw {
extern bool g_on;
uint16_t RegisterWindowClass(const void* wcx);
uint16_t RegisterWindowClassPlain(const void* wcp);
bool UnregisterWindowClass(const char* name, void* inst);
void* WindowCreatePlain(uint32_t ex, const char* cls, const char* title, uint32_t style, int x, int y, int w, int h, void* parent, void* menu, void* inst, void* param);
bool WindowShow(void* h, int how);
bool WindowUpdate(void* h);
void* WindowFocus(void* h);
bool WindowDestroy(void* h);
long WindowLong(void* h, int i);
long WindowLongSet(void* h, int i, long v);
uint32_t SetWindowClassLong(void* h, int i, long v);
void* SetPointerShape(void* c);
void* PaintBegin(void* h, void* ps);
bool PaintEnd(void* h, const void* ps);
bool MessagePeek(void* m, void* h, uint32_t first, uint32_t last, uint32_t flags);
bool WindowPost(void* h, uint32_t m, uintptr_t wp, intptr_t lp);
void PostQuit(int code);
intptr_t MessageSend(void* h, uint32_t m, uintptr_t wp, intptr_t lp);
intptr_t DispatchWindowMessage(const void* mp);
intptr_t DefaultWindowProc(void* h, uint32_t m, uintptr_t wp, intptr_t lp);
void* WindowProcReplace(void* h, void* proc);
intptr_t WindowProcCall(void* proc, void* h, uint32_t m, uintptr_t wp, intptr_t lp);
bool TranslateMessageKeys(const void* mp);
bool PointerPos(int32_t& x, int32_t& y);
bool PointerMove(int32_t x, int32_t y);
bool ClientToScreenPoint(void* h, int32_t& x, int32_t& y);
bool ScreenToClientPoint(void* h, int32_t& x, int32_t& y);
bool WindowClientRect(void* h, int32_t r[4]);
bool WindowScreenRect(void* h, int32_t r[4]);
bool WindowPlace(void* h, void* after, int x, int y, int cx, int cy, uint32_t flags);
void* WindowForeground();
bool WindowExists(void* h);
bool WindowIsOurs(void* h);
bool WindowOfThisThread(void* h);
bool WindowTitleSet(void* h, const char* t);
bool WindowMonitor(void* h, int32_t mon[4], int32_t work[4]);
void DisplayModes(std::vector<std::pair<int, int>>& sizes);
int MessageBoxText(void* owner, const char* text, const char* caption, uint32_t flags);
bool RawMouseRegister(void* h);
bool PointerLock(void* h, bool on);
bool ScreenKeyboard(void* h, bool show, int x, int y, int w, int h2);
bool RawMouseTestFeed(int dx, int dy);
uint32_t KeyScanCode(uint32_t vk);
uint32_t KeyVirtualFromScan(uint32_t scan, bool ext);
bool KeyNameText(uint32_t scan, bool ext, char* buf, int size);
void KeysCompare(uint32_t (*winVk)(uint32_t, bool), uint32_t (*winScan)(uint32_t), bool (*winName)(uint32_t, bool, char*, int));
bool PadTestFeed(const plat::PadState& t);
bool PadRead(int slot, plat::PadState& s);
void PadVibrate(int slot, float low, float high);
bool RawMouseRead(intptr_t lp, int32_t& dx, int32_t& dy);
}
