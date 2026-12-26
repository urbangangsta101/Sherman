# Developer notes

A short guide to working on Sherman: how the source is laid out, how to build it, how changes are
checked and how a release is made. It is written so the work can be picked up from this
repository alone. [STAGE2.md](STAGE2.md) (the platform layer and Linux) and
[STAGE3.md](STAGE3.md) (the static recompilation) go into the design in depth.

## Ground rules

- **No game files, ever.** Nothing taken from Rainbow Six or Eagle Watch goes into the repository
  or a release: no data, no code, and no recompiled C or library made from the game's code. The
  setup reads the player's own copy and builds everything on their computer.
- **The game plays exactly as it did.** A change that touches the game's code or data must leave
  the same mission giving the same saves, byte for byte (see Checking a change).
- **Fix what the game gets wrong only when it is clearly a bug**, and compare with the original
  game first. Sherman's improvements are settings that can be switched off.
- **A fix that players have confirmed stays fixed.** Re-run the checks below before every build
  that goes out.
- **Installs are made fresh.** A new version is installed with its setup into a new folder; there
  is no conversion of older installs (campaigns and plans come over through the setup's boxes).
- **Texture and mod packs must be easy:** extract into the Sherman folder (or run the pack's
  installer) and they work.
- Sherman works only with the unprotected v1.04 RainbowSix.exe (the GOG version's). It does not
  remove, accept or work around the SafeDisc protection, and the documentation never describes it
  as a "No-CD" fix.

## The source

| Where | What |
|---|---|
| `src/loader.cpp` | Start-up: loads the game's image from Sherman.exe, installs the hooks, runs the recompiled code |
| `src/gameapi*.cpp`, `src/platform*.cpp` | The platform layer: every call the game makes to Windows, answered by Sherman (Win32 and Linux/SDL3) |
| `src/ddraw.cpp`, `src/d3d.cpp`, `src/renderer.cpp`, `src/gpu*.cpp` | DirectDraw/Direct3D 5 for the game, drawn with Direct3D 11 or OpenGL |
| `src/dsound.cpp`, `src/cdaudio.cpp`, `src/video.cpp`, `src/voice.cpp` | Sound mixer (DirectSound for the game), CD music, films (FFmpeg), the voice codec |
| `src/input.cpp`, `src/gamepad.cpp`, `src/menu.cpp`, `src/remapswap.h` | Keyboard, mouse, controllers, REMAP CONTROLS, the ADVANCED page and the in-game advanced menu (F9) |
| `src/lang.cpp`, `lang/`, `tools/lang_build.py` | Sherman's own text in French and German (see Translations) |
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

The version is `SHERMAN_VERSION` in `src/common.h`, with `FILEVERSION`/`PRODUCTVERSION` (and the
setup's `OriginalFilename`) in `res/sherman.rc` and `res/setup.rc`, and the first line and the
setup's file names in `README.txt`, `LISEZMOI.txt` and `LIESMICH.txt`. Release candidates are
named `1.2-RC1`, `1.2-RC2` and so on; the release drops the suffix. Sherman is a 32-bit program,
and its Windows files are named `x86`.

## Checking a change

- **Saves, byte for byte.** The same mission is played by script (mouse input on a virtual
  display) with Rainbow Six on Windows (under Wine), on Linux, and with Eagle Watch; the files it
  writes are compared with those of a known-good build. Any change in them is explained or the
  change is wrong. The scripts are in [test/scripts](../test/scripts) (below).
- **Fresh installs.** The setup decides which game functions Sherman hooks when it recompiles, so a
  change to the hooks (`src/recomp/rc_game.h`, `tools/recomp/gameaddrs.py`) needs a new install to
  test. ShermanCore.log says for each hook whether it goes on to the recompiled function.
- **Multiplayer** is tested between two Linux network namespaces joined by a virtual Ethernet
  link (one hosting, one joining), and between Windows and Linux.
- **The packages:** unzip them, and check that the AppImage and the Windows setup carry exactly the
  programs just built.
- **REMAP CONTROLS**, after any change to it or to the key presets: the full remap test (see
  Controls).
- **Every language on screen** after changing a translation (see Translations).

## Translations

Sherman's own text (the ADVANCED page, the in-game advanced menu, both setups, TextureTool and the
readme: `README.txt`, `LISEZMOI.txt`, `LIESMICH.txt`) is in English, French or German. The French
was checked by a French player; the German has not been checked by a native speaker.

- `lang/<language>.txt`: UTF-8, one text a line, `English text = translation`. `#` starts a
  comment, `\n` is a line break. Placeholders (`%s`, `%d`, `%u` ...) must be the same and in the
  same order as in the English: the build stops otherwise.
- `tools/lang_build.py` builds them into `build/lang_tables.inc` (included by `src/lang.cpp`).
  `python3 tools/lang_build.py --missing lang/french.txt <sources>` lists the texts that have no
  translation yet (every `TR("...")`/`TRF("...")` literal, and the all-capital literals of
  menu.cpp). Texts passed through variables (setup notes, game-image reasons, TextureTool's file
  errors, button arrays) are not found by it: check those by hand.
- In code: `TR("English")` returns the translation (or the English); `TRF("format", ...)`
  formats a translated format into a std::string. Keep whole sentences with placeholders, not
  pieces joined together, so a translation can order them.
- Which language: the menus follow the game's language (`GameLanguageName()` in registry.cpp:
  the game's Language setting if its text is installed, else the text folder installed); the
  setups and TextureTool follow the computer's (`lang::SystemLanguage()`; the setups also take
  `--ui-language english|french|german`).
- The menus' font is the game's (CP437 codes 32-168): `lang::ForGameFont` maps UTF-8 to it. The
  French menu texts are written without accents (lines 9 onwards of `lang/french.txt`), as French
  players asked; the setups, TextureTool and the readme keep them. The setups' and Linux
  TextureTool's font covers Latin-1 only: no œ and no „ “ quotes in translations (Windows text
  goes through the system code page).
- Space: the ADVANCED page's name column fits about 16 characters and its value boxes about 17
  at 1280x720; a note under the panel fits about 42 (the in-game advanced menu wraps its notes).
  Setup buttons are 90 units wide. Check every language on screen (menus at 1280x720), notes
  included, after changing a translation.
- Testing a language without a French or German copy: copy an install and rename every
  `english` folder under data\text\* to `french` (or `german`), and data\sound\English to
  French (or German). Renaming only the text\interface and text\mission folders makes missions
  crash (the briefing text is missing).
- Players can override menu texts with `<Sherman folder>\lang\french.txt` (or german.txt), same
  format; lines with wrong placeholders are ignored.
- `menu.cpp`: `Font::Width()` measures the translated text, `WidthRaw()` text already converted.
  Anything drawn with the raw drawing functions (the in-game advanced menu's) must be converted
  with `Disp()` first, and measured with `WidthRaw()`.

## Controls

- **Presets.** CLASSIC is the game's own key table; MODERN is CLASSIC with Sherman's changes over
  it (`ModernOver` in camera.cpp), so some actions keep a second key the screen doesn't show
  (MODERN: the arrows under W, A, S, D, Delete under Change Magazine; CLASSIC: keypad period under
  Change Rate of Fire). Sherman's own actions (GOCODE MENU, NEXT WEAPON, NEXT ITEM, NEXT /
  PREVIOUS WEAPON/ITEM, ADVANCED MENU) have their own keys (`kShModern`, `kShClassic` in
  gamepad.cpp; Sherman.ini `[Keyboard]`). A table that matches neither preset is CUSTOM.
- **An older MODERN.** When MODERN changes, a player whose keys are exactly the earlier MODERN is
  brought to the new one (`MigrateModern`, `KeyShermanModernUpdate` in camera.cpp, and when REMAP
  CONTROLS opens); a player who changed any key keeps their keys.
- **REMAP CONTROLS.** The game swaps keys on its own rows: the key pressed goes to the row, and the
  row's old key to the action that had the key. When that action keeps another key (one of the
  hidden second keys), the swap would give it a key unasked, so the row's old key is left free
  instead (`RemapKeysToFree`, `src/remapswap.h`; only the edited row's old key can ever be freed).
  A key given to one of Sherman's rows moves there: any other row with it, Sherman's or the
  game's, loses it (`SetShKey`, `ClearMouseGameKey`; `VkGameCode` gives the game's code for a key:
  letters and digits as themselves, the others from 0x80 in the order training.cpp names them).
  A game row given a key that one of Sherman's rows had takes it from that row. Delete or
  Backspace on one of Sherman's rows clears it. CANCEL always puts back the keys as they were when
  the screen opened (`s_openKeys`): the game's own CANCEL goes back to its last DEFAULT, which
  Sherman's refresh of the screen (the game's DEFAULT with `g_keyPresetReq` 3) also is.
- **The mouse wheel and buttons 4 and 5** are game key codes 0xf0-0xf3 (`MouseGameCode`); a game
  action given one gets it alone.
- **Weapons and items** (gamepad.cpp): NEXT / PREVIOUS WEAPON/ITEM go through slots 1-4; NEXT
  WEAPON (1, 2) and NEXT ITEM (3, 4) first go back to the weapon or item chosen last
  (`s_lastWeapon`, `s_lastItem`), noted however it was chosen (`NoteSlot`: the keys 1-4, the
  cycles, mouse codes).
- **The full remap test.** A build that logs the whole key table and Sherman's keys whenever they
  change on REMAP CONTROLS, and a script that, for every row of the keyboard page, clicks the row,
  presses one key, records the table, then CANCELs and reopens the screen. A checker compares each
  result with the rules above (only the row, the key's previous owner and the row's old key may
  change; CANCEL must restore everything). It was run for v1.2 on MODERN and CLASSIC with keys of
  every kind (a swap, a hidden second key, Sherman's keys, the wheel up and down, unbound keys):
  624 remaps, no problems.

## The test scripts (test/scripts)

They need a Linux machine with Xvfb, xdotool, ImageMagick, Wine (for Windows) and the game.
The click positions assume a 1280x720 display and Sherman's default settings.

| Script | What it does |
|---|---|
| `virtual_display.sh` | Starts the virtual display (`:5` by default; `:6` too for multiplayer) |
| `play_mission.sh` | Plays Steel Wind by script (or Eagle Watch's first mission) and prints its load time |
| `regression.sh` | Copies a saved install, puts the new build in it, plays the mission and compares every file the game wrote with a known-good build's: `IDENTICAL`, `DIFFERENT`, or `FAILED` if the mission did not really run |
| `swap_program.py` | Puts a new Sherman program into an install, keeping the game data the setup appended to it |
| `multiplayer_netns.sh` | Two network namespaces (10.9.0.1 and 10.9.0.2) as two computers on a LAN |
| `multiplayer_game.sh` | A scripted game between them: host, join by address, teams, mission start |
| `find_callers.py` | Direct callers and disassembly of a function in RainbowSix.exe (pefile, capstone) |
| `find_recompiled.py` | Where a game function's recompiled code is in a running Sherman, for gdb |

**Making the references (once, with a known-good build):** install Rainbow Six with the setup on
Linux and on Windows (under Wine), and Eagle Watch on Linux. In each Rainbow Six install make one
campaign by hand and leave it at Steel Wind. Copy each install untouched: that is its *start*
folder. Copy the start folder again, run `play_mission.sh` on the copy, and keep the result: that
is its *expected* folder. For Rainbow Six one folder can be both (resuming the same campaign
rewrites the same files); Eagle Watch makes a new campaign on each run, so it needs both. Each
start folder must hold its recompiled library (`Sherman-recomp-RainbowSix.so`, and
`-EagleWatch.so` for Eagle Watch).

**Checking a build:**

```
sh test/scripts/virtual_display.sh
sh test/scripts/regression.sh ~/ref/linux    ~/ref/linux       /tmp/work linux      build/linux/Sherman
sh test/scripts/regression.sh ~/ref/windows  ~/ref/windows     /tmp/work windows    build/Sherman.exe
sh test/scripts/regression.sh ~/ref/ew-start ~/ref/ew-expected /tmp/work eaglewatch build/linux/Sherman
```

Swapping only the program is valid while the recompiler and the hook list are unchanged. After
changing either, make fresh installs with the new setup and pass their `Sherman-recomp-*.so` as
the last argument (or remake the references).

## Making a release

1. Work happens in release candidates: `1.2-RC1`, `1.2-RC2` and so on. Each one is built, checked
   and tested by players, and nothing is published until the release is approved. The release is
   the last candidate with the suffix dropped.
2. Set the version in all four places (see Building), then `make release`.
3. Check the build: the three regression runs give `IDENTICAL`, and the zips hold the programs
   just built. Check that **every** program reports the new version and no candidate's:
   `strings -a <program> | grep RC` on the setups, Sherman and TextureTool (unzip the zips and
   extract the AppImages with `--appimage-extract`).
4. The release zips: Windows (setup, TextureTool, README.txt, LISEZMOI.txt, LIESMICH.txt, TinyCC's
   licences) and Linux (the same with the two AppImages). Add a source zip: the repository's files under
   `Sherman-vX.Y-source/` (without `.gitignore` and `README.md`), plus
   `third_party/ffmpeg/ffmpeg-n7.1-source.tar.gz` (FFmpeg's source, which its licence requires and
   README.txt promises; from https://ffmpeg.org, tag n7.1).
5. The release notes list what is new and what was fixed, in headlines, and say that some
   antivirus programs may flag Sherman as a false positive, and why: it is new and unsigned, its
   setup compiles code on the player's computer with TinyCC and runs it, and it changes the game's
   code in memory as it runs.
6. README.txt keeps its full disclosure that Sherman was made with AI.
7. Commit the source, then create the release on GitHub with the tag `vX.Y` on that commit, and
   update the download links in README.md.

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
- **Depth of field** (renderer.cpp `DepthOfField`) reads the 3D view's depth buffer, made
  readable only when the setting is on. Distances come from the game's projection, which is
  scaled: divide by `P._34` (the scope's zoom makes `P._34` smaller; near 10, far about 15000).
  Focus is the depth at the crosshair.
- **The Multiplayer screen's M PLAYER button** (Mplayer.com, long gone) is hidden. The screen draws
  its first picture before the controller polling runs, so the flip that would show it asks
  first (`PadHideBeforeFlip`, gamepad.cpp, from ddraw.cpp `DoFlip`): the button is hidden there and
  that picture held back until the screen is redrawn.
- **Mods are merged, not copied.** Opening a file looks in the mods folder first, and folder
  listings (which the game uses to find weapons, pictures and models) include the mods' files.

## Development log

### v1.2 (13 release candidates)

- **Translations (RC1-RC6).** French and German for Sherman's menus, both setups, TextureTool and
  the readme (`lang/`, `src/lang.cpp`, `tools/lang_build.py`; see Translations). French wording
  from Choum28 (#7); the French menus are unaccented, as French players asked. The Windows files
  are now named `x86`.
- **AZERTY planning keys (RC2).** MODERN's planning keys are matched by scan code (`kPlanScan` in
  input.cpp: the QWERTY places of W S A D E Q F G), and named for the layout in use.
- **REMAP CONTROLS (RC3, RC9-RC11).** The game swapped a hidden second key onto the row's old key
  (#11, envyeleven22); now only the edited row's old key can be freed (`src/remapswap.h`), checked
  against a model of the game's swap over every row, key and old key on both presets (25,403
  cases). Sherman's rows no longer share keys with each other or the game's. CANCEL always restores
  the keys from when the screen opened. Then the full remap test (see Controls): 624 remaps on
  MODERN and CLASSIC, no problems.
- **The mouse wheel and buttons 4 and 5 on any action (RC4, #10).** Game key codes 0xf0-0xf3,
  drawn by Sherman on REMAP CONTROLS, kept in the game's own key file. The game saves its keys only
  when it quits normally.
- **Depth of field (RC7-RC10).** Tried with three strengths, kept as on/off, on by default from
  RC10. On the ADVANCED page and the in-game advanced menu's GRAPHICS page.
- **The in-game advanced menu (RC8, RC10).** F9's menu renamed from "graphics menu" (Choum28's
  suggestion: it holds more than graphics); it now shows a setting's note under its rows. The
  Sherman.ini key stays `GraphicsMenu`.
- **Weapons and items (RC9-RC12).** NEXT ITEM (#12, envyeleven22) and NEXT WEAPON, with memory of
  the last weapon and item; the old cycles renamed NEXT / PREVIOUS WEAPON/ITEM. MODERN puts NEXT
  WEAPON and NEXT ITEM on the wheel; players with the earlier MODERN keys are brought to it.
- **The M PLAYER button (RC10)** showed for one frame when the Multiplayer screen opened: hidden at
  flip time now (see Things worth knowing). Checked by recording at 60 fps.
- **Setup (RC10, RC13).** The intro line moved into the message box, the boxes moved up and the
  picture resized.
- **Tried and removed:** a 60 fps cap while in a multiplayer game (RC5-RC8), for #9's teleporting.
  The teleporting happened at 60 fps too; #9 turned out to be a firewall on the joining computer,
  and README.txt now says every player's firewall must allow the game.
