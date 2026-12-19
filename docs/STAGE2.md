# Stage 2: Sherman without Windows

Stage 1 put every call the game makes behind Sherman's platform layer
(`src/platform.h`; `platform_win32*.cpp` is the Windows backend). Stage 2 gives Sherman a
second backend built on SDL3 (`third_party/sdl3`, 3.2.28, static, i686), so that the same
game code runs on Linux. The Windows backend stays until the SDL one matches it in testing.

## The game's window messages

The game is a Win32 program: it reads messages from its queue (PeekMessageA, Sherman's) and
hands them to its window procedure (0x413910 in Rainbow Six 1.04), which first offers each to
its renderer (0x471610). These are the messages either of them acts on; an SDL backend has to
produce exactly these (from SDL events), with Windows' meaning of wParam and lParam:

| message | value | who | what for |
|---|---|---|---|
| WM_DESTROY | 0x02 | window | PostQuitMessage |
| WM_MOVE | 0x03 | renderer | the client area's screen position |
| WM_SIZE | 0x05 | renderer | (only while it is not fullscreen) |
| WM_ACTIVATE | 0x06 | renderer | restores its surfaces when activated |
| WM_PAINT | 0x0f | renderer | BeginPaint/EndPaint, redraw |
| WM_QUIT | 0x12 | window | the renderer shuts down |
| WM_ACTIVATEAPP | 0x1c | renderer | pauses/resumes |
| WM_GETMINMAXINFO | 0x24 | renderer | window limits |
| WM_NCPAINT | 0x85 | renderer | |
| WM_KEYDOWN / WM_KEYUP | 0x100 / 0x101 | window | keys (virtual-key codes; bit 30 of lParam: repeat) |
| WM_CHAR | 0x102 | window | typed text (Windows-1252) |
| WM_SYSKEYDOWN / WM_SYSKEYUP | 0x104 / 0x105 | window | as WM_KEYDOWN/UP (Alt, F10) |
| WM_MOUSEMOVE | 0x200 | window | pointer, in the game's 640x480 |
| WM_LBUTTON*, WM_RBUTTON*, WM_MBUTTON* | 0x201-0x208 | window | buttons (down, up; not double-click 0x203/0x206) |
| WM_MOVING | 0x216 | renderer | |
| MM_MCINOTIFY | 0x3b9 | window | CD music ended (Sherman's CD audio posts it) |

Sherman's own window procedure (input.cpp) also uses WM_INPUT (raw mouse movement),
WM_MOUSEWHEEL and WM_XBUTTON*; in SDL these come from SDL_EVENT_MOUSE_MOTION (relative),
SDL_EVENT_MOUSE_WHEEL and the X buttons.

## Progress

- the game's window, pointer and messages (input.cpp) on the platform layer.
- everything else of Sherman's own code too: controllers, menus (key names, display
  modes), settings, films (their clock, cache and paths), DirectDraw's drawing contexts, the
  start-up (the built-in game image, Constants.txt), the crash logger and the load profiler,
  and the renderer's helpers. What still calls Windows directly is the Windows backend itself
  (platform_win32*.cpp), Direct3D 11 (renderer.cpp, d3d.cpp: step 4), Eagle Watch's films
  through DirectShow (amstream.cpp: on Linux they go through the FFmpeg player instead) and the
  program's entry point (WinMain).
- the SDL3 backend for the game's window, its messages, the keyboard, the mouse and the
  pointer (platform_sdl_window.cpp), chosen in the Windows build with Sherman.ini [Platform]
  Window=SDL (the default stays Windows'). SDL's events become the game's Windows messages in
  Sherman's own queue; window classes, window procedures and window data are Sherman's. Checked
  on SDL: the regression mission gives byte-for-byte the same saves, Eagle Watch plays, the
  controller, typed keys, REMAP CONTROLS (names and binding) and Alt+F4 work. Still from Windows
  in SDL mode: raw mouse movement (mouse-look uses the pointer's movement, as without raw
  input), key names and the layout's virtual keys (MapVirtualKey/GetKeyNameText), the
  controllers (XInput/HID), and the game's text drawing (GDI).
- the rest of the input on SDL. Mouse-look and the GOCODE MENU hold the pointer (SDL's
  relative mode: the mouse's own movement, posted to the game as WM_INPUT; the pointer stays
  where the game last put it). Key names (Windows' English names; a character key by the
  character it types on the layout in use), virtual keys and scan codes are Sherman's own
  tables; in SDL mode the Windows build compares them with Windows' at start-up
  (ShermanCore.log "keys:"). Controllers through SDL_Gamepad, with rumble. The test input
  ([Debug] PadInput) now goes through the system: an SDL virtual controller, and "mouse DX DY"
  as raw mouse movement (on Windows straight into Sherman's raw-movement sum). Checked: the
  regression (identical saves) on both backends; mouse-look by the same raw movement turns the
  view the same on both; walking, turning, the GOCODE MENU and the menu by controller on SDL.
  Under Wine with xdotool the raw mouse values are not usable on either backend, so real mouse
  movement through SDL's relative mode is to be checked on real Windows.
  Still Windows' in SDL mode: the game's text drawing (GDI).
- the game's text drawing without Windows (textdraw.cpp, chosen with [Platform]
  Text=Sherman). The game only makes its interface font with GDI: one Arial font (height -11,
  weight 500); for each character DrawText DT_CALCRECT|DT_SINGLELINE, then DrawText
  DT_SINGLELINE in yellow on magenta into a compatible bitmap of a memory DC holding a 24-bit DIB
  section (so the bitmap is 24-bit, zeroed), read back with GetDIBits. textdraw.cpp is that part
  of GDI (DCs, compatible bitmaps, DIB sections in 1/4/8/16/24/32 bits, fonts, colours, DrawText
  with prefixes, alignment, clipping, word breaks, GetDIBits, GetDeviceCaps, the system palette),
  drawing from Sherman Text (src/textfont_data.h, made by tools/textfont.py from Liberation Sans:
  the hinted outline filled one bit deep with FT_Outline_Get_Bitmap, widths unhinted, which is
  how Wine draws Arial). test/gdiref.c draws the characters through Windows for comparison;
  at start-up Sherman compares both ways: 0 of 256 differ. Checked: the regression with
  Window=SDL and Text=Sherman together gives identical saves; Eagle Watch plays with both.
  With this, everything the game and Sherman need from Windows has a non-Windows path except
  Direct3D 11 (step 4), Eagle Watch's films through DirectShow, and WinMain.
- step 4, the renderer. renderer.cpp no longer calls Direct3D: what it draws goes through
  gpu.h (pictures, depth buffers, draws with their whole state, 2D quads, the screen), with two
  backends: gpu_d3d11.cpp (all of Direct3D 11 and the HLSL shaders, moved unchanged: the
  precompiled shaders came out byte-for-byte the same, the regression's saves identical, and F2
  screenshots differ from before no more than two runs of the same build differ from each other)
  and gpu_gl.cpp (OpenGL 3.3 core through SDL3, the shaders in GLSL), chosen in the Windows build
  with Sherman.ini [Platform] Renderer=OpenGL (with Window=SDL). OpenGL keeps Direct3D's
  conventions by drawing into pictures upside down (each picture's first row stays its top one)
  and converting z; the constants keep their layout (std140). OpenGL runs on a thread of its own,
  as the game draws from two (its loading screens, and the textures its loading thread loads):
  every call is queued in order with copies of what it needs; callers wait only for answers. Checked
  under Wine (Mesa llvmpipe, OpenGL 4.5): the title, menus and missions look as with Direct3D 11;
  the regression with Window=SDL, Text=Sherman and Renderer=OpenGL together gives identical saves.
  Left on Windows: Eagle Watch's films (DirectShow's interfaces), then windows.h and WinMain (step 5).
- Sherman Text takes Windows 11's own character widths (tools/textfont_widths.txt, measured
  on Windows by test/gdiref.c with its default smoothing, ClearType) and a 14-pixel cell with the
  baseline at 11, as Windows' TEXTMETRIC; its characters are smoothed (16 levels of coverage, from
  Liberation Sans placed in the middle of Windows' cell) and drawn mixed between the text and
  background colours. Widths now match Windows exactly; which pixels have ink differs where the
  shapes and ClearType's spread differ (TextCompare logs both). On the SDL window, the pointer
  held for mouse-look is let go as soon as the game stops looking, also when the game no longer
  asks where the pointer is (its dialogs follow WM_MOUSEMOVE).
- Eagle Watch's films need nothing of DirectShow. They were already decoded by Sherman's
  FFmpeg player (amstream.cpp answers the game's IAMMultiMediaStream); what was left
  was Windows' headers for the interfaces, SetEvent and the fallback to Windows' CoCreateInstance.
  The interfaces are now Sherman's own declarations (amstream_types.h, checked method by method
  against Windows' headers by test/amstream_layout.cpp), the event goes through
  plat::HandleSignal, the file name through plat::WideToText and any other COM object through
  plat::ComCreate. OpenGL: a present that may be dropped (the game's 2D drawing to the screen,
  DXGI_PRESENT_DO_NOT_WAIT on Direct3D) is left out while the last one isn't done (a fence after
  each swap marks it done), and new textures start out zeroed. SDL: events are pumped only on the
  window's thread. Left before Stage 3: windows.h out of the shared code, WinMain (step 5).

- the first Linux build (make linux: build/linux/Sherman, 32-bit, with g++ -m32). The
  shared code is the Windows build's; the Linux backend is platform_linux.cpp (files, paths,
  threads, waits, memory, settings files, libraries, sockets, sound through SDL3, the window and
  input through platform_sdl_window.cpp, text through textdraw.cpp) and platform_linux_seh.cpp.
  How the game's code runs as on Windows:
  - Its image goes at 0x400000 (reserved before anything else is mapped; the program itself is
    linked at 0x08048000), from the Sherman.exe beside it, its own tail or RainbowSix.exe.
  - Addresses from 0x80000000 up are kept out of use (the game and Sherman.exe are not "large
    address aware"), and the game's first thread runs with its stack below 2 GB.
  - Each thread Sherman starts gets Windows' thread block at fs (set_thread_area; the C library
    keeps its own at gs), and Windows' floating-point control word, 0x27f.
  - Structured exceptions: RaiseException walks the fs:[0] chain calling each handler,
    RtlUnwind calls the handlers of the frames it leaves, and a fault (SIGSEGV, SIGILL, SIGFPE)
    becomes an exception with Windows' code, dispatched on the faulting thread's own stack after
    the signal handler returns; a handler's continue resumes from its context.
    test/seh_linux.cpp checks all three.
  - Paths are Windows paths on drive Z: (as under Wine), in code page 1252; each part not there
    as written is looked up in its folder whatever its case (folder listings kept while the
    folder is unchanged).
  - Sherman's code assumes only 4-byte stack alignment (-mincoming-stack-boundary=2: the game
    calls it with Windows' stack), and realigns before calling the system's libraries.
  SDL3 for 32-bit Linux is built by tools/build_sdl3_linux.sh (static, its system libraries
  opened at run time), FFmpeg 7.1 for 32-bit Linux as for Windows (third_party/ffmpeg/BUILD.txt).
  Checked: the regression mission on Linux gives the same saves as Windows' Sherman.exe (and
  loads in 0.8 s, against 1.4-2.0 s for Sherman.exe under Wine on the same machine); Eagle Watch
  starts; the voice codec and its plug-in load as on Windows.

- the setup for Linux (make linux-setup: an AppImage). The setup's work moved to
  setup_core.cpp, shared by both setups (file functions behind sfs::; on Linux they turn '\' round
  and find names whatever their case); setup.cpp keeps the Windows window and setup_linux.cpp is
  the Linux one (SDL3, drawn by itself, text by stb_truetype in Liberation Sans, the desktop's own
  folder and file choosers). Checked: the Windows setup builds the same folder as the Windows build (every
  file the same but Sherman.exe's program part and the shortcut's dates); the Linux setup builds
  the same data, mpack and music. The Linux Sherman keeps its "Windows folder" and the drivers'
  shader caches in its own folder ("windows").

## Order of work

1. Sherman's own message queue: the game's PeekMessageA/DispatchMessageA read from it; the
   Windows backend fills it from Windows' queue (behaviour unchanged, checked by the
   regression), the SDL backend from SDL events.
2. The window (SDL_Window) and the cursor/pointer calls (GetCursorPos, SetCursorPos,
   ClientToScreen... in input.cpp) on the platform layer.
3. Keyboard and mouse from SDL (scancodes to Windows virtual-key codes), then controllers
   (SDL_Gamepad in place of XInput/HID).
4. The renderer: a Vulkan or OpenGL backend beside Direct3D 11 (renderer.cpp, the shaders).
5. `windows.h` out of the shared code (the Windows types the game's structures need are
   declared by Sherman itself).
   Started with an i686 Linux compiler (g++ -m32) checks the shared code with empty
   Windows headers. Without them 32 files name about 800 things of Windows':
   the Win32 types and structures (HWND, DWORD, RECT, POINT, HRESULT, GUID...),
   DirectDraw's and Direct3D 5's interfaces and structures (about 120 names: the game talks to
   Sherman through them, so they are part of the game's ABI on Linux too), DirectSound's, GDI's
   (textdraw.cpp), Winsock's and the window messages' constants. The plan: Sherman's own
   declarations in one header per area (Win32 base types, DirectDraw/Direct3D 5, DirectSound,
   GDI, Winsock), used in place of Windows' headers when not building for Windows, each checked
   against Windows' headers like amstream_types.h (sizes, field offsets, method places), so the
   Windows build stays byte-for-byte as it is.
   Done: the shared code includes Windows' headers only through src/winabi.h,
   src/winabi_mm.h, winabi_net.h and winabi_dsound.h, which on Windows include Windows' own and
   elsewhere Sherman's: winabi/base.h (Win32 types and structures, the PE image's, COM's IUnknown
   and GUID, calling conventions as GCC attributes), winabi/dx.h (DirectDraw, Direct3D 5 and
   DirectSound structures), winabi/dx_interfaces.h (26 interfaces, made by
   tools/winabi_interfaces.py: method order and argument types), winabi/mm.h, winabi/net.h, and
   winabi/consts.h (648 constants and 20 interface IDs, their values printed by a program built
   against Windows' headers: tools/winabi_consts.py, names in tools/winabi_names.txt and
   tools/winabi_guids.txt). WCHAR is 16 bits everywhere (char16_t off Windows); d3d11.h and
   dxgi.h are now included by gpu_d3d11.cpp alone. Checked: all 31 shared source files compile
   for 32-bit Linux (g++ -m32), and test/winabi_layout.py finds the 88 structures (size and every
   field's offset) and the 26 interfaces (every method's place) the same as Windows' headers.
6. A first Linux build that loads the game's image as Sherman does now; then
   Stage 3, the static recompilation of the game's code (and the voice codec's).
