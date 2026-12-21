# Developer notes

A short guide to working on Sherman: how the source is laid out, how to build it, how changes are
checked and how a release is made. [STAGE2.md](STAGE2.md) (the platform layer and Linux) and
[STAGE3.md](STAGE3.md) (the static recompilation) go into the design in depth.

## Ground rules

- **No game files, ever.** Nothing taken from Rainbow Six or Eagle Watch goes into the repository
  or a release: no data, no code, and no recompiled C or library made from the game's code. The
  setup reads the player's own copy and builds everything on their computer.
- **The game plays exactly as it did.** A change that touches the game's code or data must leave
  the same mission giving the same saves, byte for byte (see Checking a change).
- **Fix what the game gets wrong only when it is clearly a bug**, and compare with the original
  game first. Sherman's improvements are settings that can be switched off.

## The source

| Where | What |
|---|---|
| `src/loader.cpp` | Start-up: loads the game's image from Sherman.exe, installs the hooks, runs the recompiled code |
| `src/gameapi*.cpp`, `src/platform*.cpp` | The platform layer: every call the game makes to Windows, answered by Sherman (Win32 and Linux/SDL3) |
| `src/ddraw.cpp`, `src/d3d.cpp`, `src/renderer.cpp`, `src/gpu*.cpp` | DirectDraw/Direct3D 5 for the game, drawn with Direct3D 11 or OpenGL |
| `src/dsound.cpp`, `src/cdaudio.cpp`, `src/video.cpp`, `src/voice.cpp` | Sound mixer (DirectSound for the game), CD music, films (FFmpeg), the voice codec |
| `src/input.cpp`, `src/gamepad.cpp`, `src/menu.cpp` | Keyboard, mouse, controllers, the ADVANCED page and the F9 graphics menu |
| `src/camera.cpp`, `src/enhance.cpp`, `src/pixellight.cpp`, `src/texanim.cpp` | Widescreen, sky, water, pixel lighting, texture animation |
| `src/missionpack.cpp` | Eagle Watch, and the mods folders (`mods\data`, `mods\mpack`) |
| `src/mpfix.cpp` | Fixes to the original game's multiplayer |
| `src/setup*.cpp`, `src/gogsetup.cpp`, `src/discimage.cpp` | The setup: GOG installer and disc image reading, copying, recompiling |
| `src/setup_recomp.cpp`, `src/recomp/` | The recompiler (C++, in the setup) and the run-time the recompiled C uses |
| `src/texturetool*.cpp` | TextureTool (RSB to PNG and back) |
| `tools/recomp/` | The recompiler's Python original (Capstone), kept as the reference |
| `third_party/` | FFmpeg, SDL3, TinyCC, libsmacker, the LZMA SDK, tinf, the font; each with its licence |

## Building

On Linux (the releases are built on Ubuntu):

- **Windows:** MinGW-w64 for i686 (`i686-w64-mingw32-g++`) and Wine (the build runs a staged
  Sherman.exe once to write `src/shaders.inc`).
- **Linux:** g++ with `-m32` and the 32-bit system libraries. The Linux setup also needs
  `appimagetool-x86_64` in `third_party/appimage` (see the README there).
- Python 3.

```
make all            # Sherman.exe, the Windows setup and TextureTool
make linux          # Sherman for Linux
make linux-setup    # the Linux setup (AppImage)
make release        # both release zips, in build/release
```

The version is `SHERMAN_VERSION` in `src/common.h`, with `FILEVERSION`/`PRODUCTVERSION` in
`res/sherman.rc` and `res/setup.rc` and the first line of `README.txt`. Release candidates are
named `1.1-RC1`, `1.1-RC2` and so on; the release drops the suffix.

## Checking a change

- **Saves, byte for byte.** The same missions are played by script (keyboard and mouse input on
  a virtual display) with Rainbow Six on Windows (under Wine), on Linux, and with Eagle Watch;
  the save files they write are compared with those of the build before. Any change in them is
  explained or the change is wrong.
- **Fresh installs.** The setup decides which game functions Sherman hooks when it recompiles, so a
  change to the hooks (`src/recomp/rc_game.h`, `tools/recomp/gameaddrs.py`) needs a new install to
  test. ShermanCore.log says for each hook whether it goes on to the recompiled function.
- **Multiplayer** is tested between two Linux network namespaces joined by a virtual Ethernet
  link (one hosting, one joining), and between Windows and Linux.
- **The packages:** unzip them, and check that the AppImage and the Windows setup carry exactly the
  programs just built.

## Debugging

- `ShermanCore.log` (Sherman) and `Sherman.log` (the game's own) are in the Sherman folder.
- `[Debug]` in Sherman.ini: `LogLevel=2` (detail), `SoundLog=1` (every sound, in ShermanSound.log),
  `LoadProfiler` and `LoadProfilerGapMs` (where the game is busy when the picture stalls, by game
  function), `GLDebug=1`, `OneCPU=1`.
- The game's functions are named by their address in RainbowSix.exe v1.04 (`RCF_005d2fa0`).
  `tools/portmap.py` maps an address to Eagle Watch's executables.

## Things worth knowing

- **Keep the last error.** Some of the game's libraries (the Voxware voice codec) read
  `GetLastError` after calls that succeeded, so Sherman's own work inside a call the game makes
  must leave it as it was.
- **Linux sockets differ from Winsock** in ways the game notices: a connect in progress
  (`EINPROGRESS` is `WSAEWOULDBLOCK`), accepted sockets not inheriting non-blocking mode, the
  computer's own name resolving to 127.x, and UDP sockets bound to an address not receiving
  broadcasts. `src/platform_linux.cpp` handles each.
- **DirectSound distances are in the game's units** (centimetres): the distance factor only
  affects Doppler. `DSBCAPS_MUTE3DATMAXDISTANCE` silences a sound beyond its maximum distance.
- **Map room files.** The game rebuilds a map's `.SHT` when it is dated older than its `.map`
  (about 10 s); the setup dates each one after its map so the shipped file is used.
- **Mods are merged, not copied.** Opening a file looks in the mods folder first, and folder
  listings (which the game uses to find weapons, pictures and models) include the mods' files.
