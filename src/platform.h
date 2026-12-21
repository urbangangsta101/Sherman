// Sherman - platform layer.
//
// What Sherman needs from the operating system, in its own terms. The game's calls for these
// areas go through here (gameapi.cpp), so another operating system needs only a new backend
// (platform_win32.cpp is the Windows one).
//   time:    one clock, the system tick, periodic timers, the date and time
//   files:   open/read/write/seek/size/close, find, attributes, directories, copy, delete
//   threads: threads, locks and events
//   memory:  reserving and committing address space
//   system:  command line, program path, environment, version
//   input:   game controllers
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <utility>
#include <atomic>
#include <cstdio>

namespace plat {

// ---- time
uint64_t Micros();                         // since Sherman started; never goes back
uint32_t Millis();                         // a millisecond clock (wraps after 49 days)
uint32_t TickCount();                      // the system's coarse tick (as GetTickCount)
void SetTimerResolution(uint32_t ms, bool on);   // finer sleeps/timers while on
// a periodic or one-shot timer calling cb(id, user) on a Sherman thread; 0 on failure
typedef void (*TimerCallback)(uint32_t id, uintptr_t user);
uint32_t TimerStart(uint32_t delayMs, bool periodic, TimerCallback cb, uintptr_t user);
bool TimerStop(uint32_t id);

// ---- files
struct File;                               // an open file
enum OpenMode { OpenExisting, CreateAlways, CreateNew, OpenAlways, TruncateExisting };
// access: bit 0 read, bit 1 write. err: the system's error code on failure
File* FileOpen(const std::string& path, int access, int share, OpenMode mode, uint32_t attrs, uint32_t& err);
bool FileRead(File* f, void* buf, uint32_t n, uint32_t& got);
bool FileWrite(File* f, const void* buf, uint32_t n, uint32_t& put);
bool FileSeek(File* f, int64_t off, int whence, uint64_t& pos);  // whence: 0 begin, 1 current, 2 end
bool FileSize(File* f, uint64_t& size);
bool FileFlush(File* f);
bool FileTruncate(File* f);                // at the current position
void FileClose(File* f);

struct FindEntry { std::string name; bool dir = false; uint64_t size = 0; uint32_t attrs = 0;
                   uint64_t created = 0, accessed = 0, written = 0; /* system file times */ };
struct Find;
Find* FindFirst(const std::string& pattern, FindEntry& e, uint32_t& err);
bool FindNext(Find* f, FindEntry& e, uint32_t& err);
void FindClose(Find* f);

uint32_t Attributes(const std::string& path, uint32_t& err);   // 0xFFFFFFFF if missing
bool FileStamp(const std::string& path, uint64_t& size, uint64_t& written);   // size and last write (system file time)
std::string TextToUtf8(const std::string& text);              // the system's code page to UTF-8
FILE* StdioOpen(const std::string& path, const char* mode);  // the C library's FILE for a file (fopen)
std::string NativePath(const std::string& path);             // a path as the system's own libraries take it (FFmpeg): UTF-8
bool Exists(const std::string& path);
bool MakeDir(const std::string& path, uint32_t& err);
bool RemoveDir(const std::string& path, uint32_t& err);
bool Rename(const std::string& from, const std::string& to, uint32_t& err);   // a file or folder, on the same drive
bool Remove(const std::string& path, uint32_t& err);
bool Copy(const std::string& from, const std::string& to, bool failIfExists, uint32_t& err);
std::string FullPath(const std::string& path);
std::string CurrentDir();

// ---- date and time
uint64_t SystemTime();                     // now, UTC, in 100 ns units since 1601 (as a FILETIME)
int32_t LocalOffsetMinutes();              // local time minus UTC, now (summer time included)

// ---- threads, locks and events
struct Mutex;                              // a lock its owner may take again (recursive)
Mutex* MutexCreate(uint32_t spin = 0);          // spin: times to try before waiting (0: the system's choice)
void MutexLock(Mutex* m);
void MutexUnlock(Mutex* m);
void MutexDestroy(Mutex* m);
struct Event;                              // signalled / not signalled
Event* EventCreate(bool manualReset, bool initiallySet);
void EventSet(Event* e);
void EventReset(Event* e);
void EventDestroy(Event* e);
const uint32_t kWaitForever = 0xFFFFFFFF;
// waits for any (all = false) or all of the events: the index of the event that ended the wait
// (0 when all), -1 on time-out, -2 on failure
int WaitEvents(Event* const* events, int n, bool all, uint32_t timeoutMs);
struct Thread;
typedef uint32_t (*ThreadProc)(void* arg);
Thread* ThreadStart(ThreadProc fn, void* arg, uint32_t& id);
void ThreadClose(Thread* t);               // forget the thread (it keeps running)
bool ThreadWait(Thread* t, uint32_t timeoutMs);   // true: it has ended
void ThreadBackground();                   // this thread: below normal priority (background work)
void SleepMs(uint32_t ms);                 // this thread waits
void* ThreadNativeHandle(Thread* t);       // (diagnostics only: the system's handle, or nullptr)

// ---- memory: a private heap (the game's own; kept apart from Sherman's memory, as old code
// may write a little past its blocks or use them after freeing them)
struct Heap;
Heap* HeapNew();
void* HeapAllocate(Heap* h, size_t n, bool zero);
void* HeapResize(Heap* h, void* p, size_t n, bool zero, bool inPlaceOnly);   // nullptr: failed
bool HeapRelease(Heap* h, void* p);
size_t HeapBlockSize(Heap* h, const void* p);                               // (size_t)-1: not a block
bool HeapDelete(Heap* h);

// ---- memory (address space, as the game's C runtime manages it)
void* MemReserve(void* at, size_t n);      // reserve address space (at may be nullptr)
void* MemCommit(void* at, size_t n);       // make reserved pages usable (read/write, zeroed when new)
void* MemReserveCommit(void* at, size_t n);
bool MemDecommit(void* at, size_t n);
bool MemRelease(void* base);               // a whole reservation

// ---- system
std::string CommandLine();                 // as the program was started
std::string ProgramPath();                 // full path of the running program
std::string EnvironmentBlock();            // NAME=value\0 ... \0 (the system's code page)
bool SetEnvironment(const std::string& name, const std::string* value);   // value nullptr: remove
uint32_t SystemVersion();
void OneCpuOnly();                          // this thread and those it starts on one processor core ([Debug] OneCPU=1)                  // as GetVersion reports it
[[noreturn]] void ExitNow(uint32_t code);  // end the program at once (no clean-up), as the game's C runtime does
// can n bytes at p be read / written / run? (the game's C runtime checks pointers this way)
// code: Sherman's own small pieces of machine code (hooks' trampolines, import stubs), and
// changes to the game's code once it is in memory
void* CodeAllocate(size_t n);                                   // read/write/execute memory; nullptr: failed
bool CodePatch(void* at, const void* bytes, size_t n);         // writes over code (its protection kept)
bool CodeOpen(void* at, size_t n);                              // makes code writable for good (the game's image)
void CodeFree(void* at);                                        // memory from CodeAllocate

// settings files (Sherman.ini, the game's settings): section/key text, as Windows' profile files
std::string IniGet(const std::string& file, const char* section, const char* key, const char* def);
int IniGetInt(const std::string& file, const char* section, const char* key, int def);
bool IniSet(const std::string& file, const char* section, const char* key, const char* value);
std::string IniSection(const std::string& file, const char* section);   // its "key=value" lines, each ended by a 0   // value nullptr: removes the key

enum MemAccess { MemRead, MemWrite, MemExecute };
bool MemAccessible(const void* p, size_t n, MemAccess how);

// ---- the window's size: what the system's desktop and window frames measure
int SystemMetric(int index);               // as GetSystemMetrics (0/1: screen width/height, 4: caption,
                                           // 7/8: dialog frame width/height, ...)
// the outer rectangle of a window with this client rectangle, style and extended style
bool WindowRectForClient(int32_t rect[4], uint32_t style, uint32_t exStyle, bool menu);

// ---- the window and its messages (the game's own calls; handles and messages are opaque here:
// a window, a cursor, a message (MSG), a window class (WNDCLASSEXA), paint state (PAINTSTRUCT))
uint16_t RegisterWindowClass(const void* wndClassEx);          // 0: failed
bool WindowShow(void* wnd, int how);
bool WindowUpdate(void* wnd);
void* WindowFocus(void* wnd);                                  // the window that had the focus
bool WindowDestroy(void* wnd);
long WindowLong(void* wnd, int index);
uint32_t SetWindowClassLong(void* wnd, int index, long value);  // the old value
void* SetPointerShape(void* cursor);                           // the previous one
void* PaintBegin(void* wnd, void* paint);                      // a device context, or null
bool PaintEnd(void* wnd, const void* paint);
bool TranslateMessageKeys(const void* msg);
intptr_t DispatchWindowMessage(const void* msg);
intptr_t DefaultWindowProc(void* wnd, uint32_t msg, uintptr_t wp, intptr_t lp);
void PostQuit(int code);
bool WindowPost(void* wnd, uint32_t msg, uintptr_t wp, intptr_t lp);   // into the window's queue (as PostMessage)
int MessageBoxText(void* owner, const char* text, const char* caption, uint32_t flags);

// ---- the game's text drawing (its fonts drawn into bitmaps; handles and structures are opaque
// here: a device context, a bitmap, a font, BITMAPINFO, LOGFONTA, PALETTEENTRY, RECT)
void* DrawContextFor(void* wnd);                                // GetDC
int DrawContextRelease(void* wnd, void* dc);
void* DrawContextLike(void* dc);                                // CreateCompatibleDC
bool DrawContextDelete(void* dc);
void* BitmapLike(void* dc, int w, int h);                       // CreateCompatibleBitmap
void* BitmapWithBits(void* dc, const void* info, uint32_t usage, void** bits, void* section, uint32_t offset);
int BitmapBits(void* dc, void* bmp, uint32_t start, uint32_t lines, void* bits, void* info, uint32_t usage);
void* FontFrom(const void* logFont);
void* DrawSelect(void* dc, void* obj);                          // the object it replaces
bool DrawDelete(void* obj);
void DrawFlush();                                               // GdiFlush: drawing finished before the bits are read
uint32_t DrawBackColour(void* dc, uint32_t colour);             // the previous colour
uint32_t DrawTextColour(void* dc, uint32_t colour);
int DrawTextIn(void* dc, const char* text, int count, void* rect, uint32_t format);
int DrawCaps(void* dc, int index);                              // GetDeviceCaps
uint32_t SystemPalette(void* dc, uint32_t start, uint32_t count, void* entries);

// ---- libraries, errors, processes and the system (opaque Windows structures are void*)
void* LibraryLoad(const char* name);                            // null if missing
void* LibrarySymbol(void* lib, const char* name);               // name may be an ordinal (< 0x10000)
bool LibraryFree(void* lib);
void* ModuleFind(const char* name);                             // an already loaded library (null: the program)
uint32_t LastError();
uint32_t ErrorText(uint32_t flags, const void* source, uint32_t code, uint32_t lang, char* buf, uint32_t size, void* args);
uint32_t TimeZone(void* info);                                  // TIME_ZONE_INFORMATION; returns its id
uint32_t WindowsFolder(char* buf, uint32_t size);
bool ProcessStart(const char* app, char* cmdLine, void* procAttr, void* threadAttr, bool inherit, uint32_t flags,
                  void* env, const char* dir, void* startup, void* info);
void RaiseError(uint32_t code, uint32_t flags, uint32_t n, const uintptr_t* args);
void* CrashHandlerSet(void* fn);                                // the last-chance handler; returns the previous one
long CrashHandlerDefault(void* exceptionPointers);              // the system's own last-chance handling
void* UnwindEntry();                                            // the system's exception unwinding (called by a jump: see gameapi_system.cpp)
bool VolumeInfo(const char* root, char* name, uint32_t nameSize, uint32_t* serial, uint32_t* maxComp, uint32_t* flags, char* fs, uint32_t fsSize);
bool Beep(uint32_t type);
long ComStart(void* reserved);                                  // COM for this thread (Eagle Watch's films)
long ComCreate(const void* clsid, void* outer, uint32_t ctx, const void* iid, void** out);   // another of the system's COM objects (CoCreateInstance)
void ComStop();

// ---- the game's window: the pointer, its window's place and size, and its messages (input.cpp).
// The game speaks Windows' messages (WM_KEYDOWN, WM_MOUSEMOVE...: docs/STAGE2.md lists them);
// another backend makes the same messages from its own events. Points and rectangles in pixels
// of the screen or of the window's inside (client area); rects as left, top, right, bottom.
bool PointerPos(int32_t& x, int32_t& y);                        // on the screen
bool PointerMove(int32_t x, int32_t y);
bool ClientToScreenPoint(void* wnd, int32_t& x, int32_t& y);
bool ScreenToClientPoint(void* wnd, int32_t& x, int32_t& y);
bool WindowClientRect(void* wnd, int32_t r[4]);
bool WindowScreenRect(void* wnd, int32_t r[4]);
bool WindowPlace(void* wnd, void* after, int x, int y, int w, int h, uint32_t flags);   // (SetWindowPos)
void* WindowForeground();
bool WindowExists(void* wnd);                                   // (IsWindow)
bool WindowIsOurs(void* wnd);                                   // one of this program's windows (a message box...)
bool WindowOfThisThread(void* wnd);                             // made by (and so served by) the calling thread
bool WindowTitleSet(void* wnd, const char* title);
bool RunningOnWine();                                           // (Proton, Wine: a few things work differently there)
void WideToUtf8(const WCHAR* text, char* buf, int size);
void WideToText(const WCHAR* text, char* buf, int size);      // in the system's code page (the game's file names)
bool WindowMonitor(void* wnd, int32_t monitor[4], int32_t work[4]);    // the screen it is on, and its work area
bool MessagePeek(void* msg, void* wnd, uint32_t first, uint32_t last, uint32_t flags);   // MSG; (PeekMessage)
intptr_t MessageSend(void* wnd, uint32_t msg, uintptr_t wp, intptr_t lp);
void* WindowProcReplace(void* wnd, void* proc);                // the procedure it had
intptr_t WindowProcCall(void* proc, void* wnd, uint32_t msg, uintptr_t wp, intptr_t lp);
uint32_t KeyScanCode(uint32_t vk);                              // a virtual key's scan code
uint32_t KeyVirtualFromScan(uint32_t scan, bool extended);     // the virtual key of a key's place, on the layout in use
bool KeyNameText(uint32_t scan, bool extended, char* buf, int size);   // the keyboard's name for a key
void DisplayModes(std::vector<std::pair<int, int>>& sizes);    // every screen size the display offers (repeats possible)
bool RawMouseRegister(void* wnd);                               // WM_INPUT with the mouse's own movement
bool RawMouseRead(intptr_t lp, int32_t& dx, int32_t& dy);       // a WM_INPUT's relative movement (false: none)
bool PointerLock(void* wnd, bool on);
bool ScreenKeyboard(void* wnd, bool show, int x, int y, int w, int h);   // Steam Deck: Steam's on-screen keyboard, beside a text box (client pixels)
bool RawMouseTestFeed(int dx, int dy);                          // test input as the mouse's movement (false: not through the system)                           // hold the pointer for mouse-look: raw movement only
                                                                // (false: not needed or not possible; Windows' raw input needs none)
void* ProgramModule();                                          // Sherman's own (its resources)
void* IconLoad(void* module, const char* name);
void* CursorLoad(void* module, const char* name);
void* ImageLoad(void* module, const char* name, uint32_t type, int cx, int cy, uint32_t flags);

// ---- what the game's own libraries need beyond the game itself (the Voxware voice codec,
// vct32150.dll, and its codec plug-in MVoice.vxp, which Sherman loads itself: gamelib.cpp)
void LastErrorSet(uint32_t code);
uint32_t ThreadCurrentId();
uint32_t SystemFolder(char* buf, uint32_t size);                // (GetSystemDirectory)
uint32_t ErrorModeSet(uint32_t mode);                           // the previous mode
void SystemInfo(void* info);                                    // SYSTEM_INFO
int LocaleInfo(uint32_t lcid, uint32_t type, void* buf, int size, bool wide);
uint32_t TlsSlotAlloc();                                        // 0xffffffff: none left
bool TlsSlotFree(uint32_t slot);
bool TlsSlotSet(uint32_t slot, void* value);
void* TlsSlotGet(uint32_t slot);
void* SemaphoreCreate(void* attrs, long initial, long maximum, const char* name);
bool SemaphoreRelease(void* sem, long count, long* previous);
uint32_t HandleWait(void* handle, uint32_t timeoutMs);          // as WaitForSingleObject
bool HandleSignal(void* handle);                                // as SetEvent (an event of the system's)
uint32_t HandlesWait(uint32_t n, void* const* handles, bool all, uint32_t timeoutMs);   // as WaitForMultipleObjects
uint32_t ModuleFileName(void* module, char* buf, uint32_t size);   // a loaded library's file (GetModuleFileName)
// handles of the system's own (not Sherman's files, finds, events or threads: the game is not
// expected to have any, but if it does, they work as the system's calls)
bool SysRead(void* h, void* buf, uint32_t n, uint32_t* got, void* overlapped);
bool SysWrite(void* h, const void* buf, uint32_t n, uint32_t* put, void* overlapped);
uint32_t SysSeek(void* h, int32_t lo, int32_t* hi, uint32_t method);   // (SetFilePointer)
uint32_t SysSize(void* h, uint32_t* hi);
uint32_t SysFileType(void* h);
bool SysFlush(void* h);
bool SysTruncate(void* h);
bool SysClose(void* h);
bool SysFindNext(void* h, void* findData);                      // WIN32_FIND_DATAA
bool SysFindClose(void* h);
void CodeFlush(void* at, size_t n);                             // after writing code (FlushInstructionCache)
void ProcessExit(uint32_t code);

// ---- Sherman's start-up and its diagnostics (loader.cpp)
bool ResourceData(const char* name, int type, const void*& data, uint32_t& size);   // Sherman's own (type 10: raw data)
std::string TempFolder();                                       // ends with a separator
void* LibraryLoadAsData(const std::string& path);               // a program's resources only (its icons)
void DpiAware();                                                // the program draws at the display's real pixels
bool CurrentDirSet(const std::string& dir);
struct CrashInfo {
    uint32_t code, eip, esp, ebp, eax, ebx, ecx, edx, esi, edi;
    uint32_t accessKind, address;                               // (for an access violation)
};
// fn is told of every serious exception (access violation, illegal or privileged instruction,
// division by zero, stack overflow) as it happens, before anything handles it
void CrashWatch(void (*fn)(const CrashInfo&));
void* ThreadSelf();                                             // a handle to this thread, usable from others
void* ThreadDuplicate(void* thread);                            // another handle to a thread
// stops a thread for a moment and copies where it is: its instruction and the top of its stack
bool ThreadSample(void* thread, uint32_t& eip, uint32_t* stack, int maxWords, int& words);
std::string ModuleAt(uint32_t address, uint32_t& base);         // the file of the code at an address ("?" if none)
void* GlobalMemAlloc(uint32_t flags, uint32_t size);            // movable or fixed memory (GlobalAlloc)
void* GlobalMemReAlloc(void* mem, uint32_t size, uint32_t flags);
void* GlobalMemFree(void* mem);                                 // null: freed
void* GlobalMemLock(void* mem);
bool GlobalMemUnlock(void* mem);
void* GlobalMemHandle(const void* p);
// windows and wave devices, for the codec's own recording and playback (the game does its own:
// it uses only the codec's compression and decompression)
uint16_t RegisterWindowClassPlain(const void* wndClass);        // (WNDCLASSA)
bool UnregisterWindowClass(const char* name, void* instance);
void* WindowCreatePlain(uint32_t exStyle, const char* cls, const char* name, uint32_t style, int x, int y, int w, int h,
                        void* parent, void* menu, void* instance, void* param);
long WindowLongSet(void* wnd, int index, long value);           // the old value
uint32_t WaveOpen(bool input, void** device, uint32_t id, const void* format, uintptr_t callback, uintptr_t user, uint32_t flags);
uint32_t WaveClose(bool input, void* device);
// header: 0 prepare, 1 unprepare, 2 write (output) or add (input). control: 0 reset, 1 pause, 2 restart, 3 start
uint32_t WaveHeader(bool input, void* device, void* header, uint32_t size, int op);
uint32_t WaveControl(bool input, void* device, int op);

// ---- the sound device. Sherman mixes the sound itself (dsound.cpp); the device pulls the mix:
// fill writes frames of interleaved float (not yet clipped) at the device's rate, in the
// device's channels: their number and their speakers (a Windows channel mask: front left 0x1,
// front right 0x2, centre 0x4, LFE 0x8, back left 0x10, back right 0x20, side left 0x200,
// side right 0x400, in that order). The device asks for 2 channels (stereo) unless [Audio]
// Speakers is Surround and it has 4, 6 or 8; it is opened again when that setting changes.
// AudioDeviceRun plays until *stop: 0 no device could be opened, 1 the device was lost (or stop),
// 2 stopped. AudioThreadBegin/End prepare and finish the thread that runs it.
typedef void (*AudioFill)(float* out, int frames, int rate, int channels, uint32_t mask);
void AudioThreadBegin();
void AudioThreadEnd();
int AudioDeviceRun(AudioFill fill, const std::atomic<bool>* stop);

// ---- networking (the original's multiplayer, Winsock 1.1; addresses and host entries are opaque
// here: sockaddr, hostent, WSADATA). Sockets are numbers.
int NetStartup(uint16_t version, void* data);
int NetCleanup();
int NetLastError();
uintptr_t NetSocket(int family, int type, int protocol);
int NetClose(uintptr_t s);
int NetBind(uintptr_t s, const void* addr, int len);
int NetListen(uintptr_t s, int backlog);
uintptr_t NetAccept(uintptr_t s, void* addr, int* len);
int NetConnect(uintptr_t s, const void* addr, int len);
int NetSend(uintptr_t s, const char* buf, int len, int flags);
int NetRecv(uintptr_t s, char* buf, int len, int flags);
int NetSendTo(uintptr_t s, const char* buf, int len, int flags, const void* to, int toLen);
int NetRecvFrom(uintptr_t s, char* buf, int len, int flags, void* from, int* fromLen);
int NetSetOption(uintptr_t s, int level, int name, const char* value, int len);
int NetIoctl(uintptr_t s, long cmd, unsigned long* arg);
int NetPeerName(uintptr_t s, void* addr, int* len);
int NetSockName(uintptr_t s, void* addr, int* len);
int NetHostName(char* name, int len);
void* NetHostByName(const char* name);                          // a hostent, or null
void* NetHostByAddr(const char* addr, int len, int type);
uint32_t NetParseAddress(const char* text);                     // inet_addr (network order)
char* NetAddressText(uint32_t addr);                            // inet_ntoa

// ---- game controllers, in the Xbox layout (XInput on Windows; on a Steam Deck, and on any
// computer where Steam runs the game, Steam Input presents every controller this way)
enum PadButtons : uint16_t {
    PadUp = 0x0001, PadDown = 0x0002, PadLeft = 0x0004, PadRight = 0x0008,
    PadStart = 0x0010, PadBack = 0x0020, PadLS = 0x0040, PadRS = 0x0080,
    PadLB = 0x0100, PadRB = 0x0200, PadA = 0x1000, PadB = 0x2000, PadX = 0x4000, PadY = 0x8000,
};
struct PadState {
    bool connected = false;
    uint16_t buttons = 0;                   // PadButtons
    float lx = 0, ly = 0, rx = 0, ry = 0;   // sticks, -1..1 (up is positive), dead zone not applied
    float lt = 0, rt = 0;                   // triggers, 0..1
};
const int kPadSlots = 4;
bool PadRead(int slot, PadState& s);       // false (and connected = false) when nothing is there
void PadVibrate(int slot, float low, float high);   // rumble motors, 0..1 (low: the heavy one)
bool PadTestFeed(const PadState& t);       // test input as a controller of the system's (false: test input is read directly)
void KeysCompareWithWindows();
void TextCompareWithWindows();             // (Windows build, [Platform] Text=Sherman: Sherman's text drawing against Windows', in the log)             // (Windows build, SDL mode: the SDL key functions against Windows', in the log)

}  // namespace plat
