<p align="center">
  <img src="res/Sherman_Guy.png" alt="Sherman" width="320">
</p>

<h1 align="center">Sherman</h1>

<p align="center">
A static recompilation of <i>Tom Clancy's Rainbow Six</i> (PC, 1998) and <i>Mission Pack: Eagle Watch</i> (PC, 1999)<br>
for Windows 10/11 and Linux / SteamOS (Steam Deck)
</p>

---

Sherman takes your own copy of Rainbow Six v1.04 (and Eagle Watch, if you have it), recompiles the
game's code for your computer, and runs it natively on today's systems with modern graphics,
widescreen, controller support and much more. The game plays exactly as it always did.

**Sherman contains no game files.** You need your own copy of Rainbow Six v1.04, such as the GOG
release. The setup reads the game from your copy on your computer; nothing of the game is
distributed here.

## Full disclosure

Sherman was made almost entirely with AI. I don't hide that. The code, the recompiler, the
documentation and the HD packs were produced with AI tools, under my direction and with my
testing. If you don't like the idea of a program written with AI, Sherman may not be for you.

## Download

| | |
|---|---|
| **Windows 10/11** | [Sherman-v1.3-Windows-x86.zip](https://github.com/urbangangsta101/Sherman/releases/download/v1.3/Sherman-v1.3-Windows-x86.zip) (setup, TextureTool and readme) |
| **Linux / SteamOS** | [Sherman-v1.3-Linux-x86.zip](https://github.com/urbangangsta101/Sherman/releases/download/v1.3/Sherman-v1.3-Linux-x86.zip) (the setup and TextureTool, AppImages, and readme) |
| **Source code** | [Sherman-v1.3-source.zip](https://github.com/urbangangsta101/Sherman/releases/download/v1.3/Sherman-v1.3-source.zip) (also this repository) |

All releases: [Releases](https://github.com/urbangangsta101/Sherman/releases)

### Optional HD packs

Extract a pack into your Sherman folder, then turn on **Options > ADVANCED > ALT. ASSETS**.

| Pack | Rainbow Six | Eagle Watch |
|---|---|---|
| **2x HD Textures**: every 3D texture upscaled to twice its size, with hand-redrawn lettering | [Download](https://github.com/urbangangsta101/Sherman/releases/download/hd-packs-v1.0/Sherman-2x-HD-Textures-RainbowSix_v1.0.zip) (52 MB) | [Download](https://github.com/urbangangsta101/Sherman/releases/download/hd-packs-v1.0/Sherman-2x-HD-Textures-EagleWatch_v1.0.zip) (68 MB) |
| **2x HD Movies**: the game's films at twice their size | [Download](https://github.com/urbangangsta101/Sherman/releases/download/hd-packs-v1.0/Sherman-2x-HD-Films-RainbowSix_v1.0.zip) (44 MB) | [Download](https://github.com/urbangangsta101/Sherman/releases/download/hd-packs-v1.0/Sherman-2x-HD-Films-EagleWatch_v1.0.zip) (32 MB) |

The packs work only with Sherman and a copy of the game of your own.

### Old skool mod packs

Two classic 1998 weapon mods, repackaged with simple installers for **Sherman v1.1 or later**: each
zip holds an installer for Windows (.exe) and one for Linux and the Steam Deck (.AppImage). To change
your options later, run the installer again.

| Mod | What it adds | |
|---|---|---|
| **Nato v1.10** | 45 new weapons, plus multiplayer and co-op maps, game modes and sounds | [Download](https://github.com/urbangangsta101/Sherman/releases/download/Old-skool-mod-packs/Nato.v1.10.for.Sherman.zip) (7 MB) |
| **Bean 2-5** | 40 new weapons | [Download](https://github.com/urbangangsta101/Sherman/releases/download/Old-skool-mod-packs/Bean.2-5.for.Sherman.zip) (4 MB) |

For multiplayer, everyone in the game needs the same mod. Credits, what each mod contains and
what was fixed in them are on the [Old skool mod packs](https://github.com/urbangangsta101/Sherman/releases/tag/Old-skool-mod-packs)
release page. These are fan mods by their original authors; they are not made or supported by
Red Storm Entertainment.

## Features

- **The whole game recompiled.** The setup turns the game's x86 code into C and compiles it for
  your computer. Sherman runs the game from that; the original machine code is left out.
  The same mission gives the same saves, byte for byte, as the original game.
- **Native on Windows and Linux.** Direct3D 11 on Windows; OpenGL and SDL3 on Linux and SteamOS.
  No Wine or Proton needed.
- **One-click setup.** Point it at your Rainbow Six folder or the GOG installer (and Eagle Watch if you
  have it), and it builds a self-contained Sherman folder. It can also bring over your saved campaigns and
  custom plans.
- **Any resolution, widescreen.** Missions fill a widescreen with a wider view (Hor+). Menus, films and the HUD
  keep their original shape. You can play borderless or windowed, with VSync and a frame-rate limit.
- **Better pictures.** You get MSAA, anisotropic filtering, a water shader, a sky dome with smoothed gradients,
  pixel lighting from each map's lamps and windows, depth of field (sharp where you aim, in the scope's zoom
  too), unlimited draw distance and characters at full detail.
- **An advanced menu in missions.** Press F9 to change the graphics, display, controls and sound settings
  while you play, with the resolution, renderer and frame rate shown.
- **English, French and German.** Sherman's menus, both setups, TextureTool and the readme are translated;
  the menus follow the game's language.
- **Controllers and the Steam Deck.** Gamepads are supported, with rumble, remappable buttons, the GOCODE MENU, and the Deck's
  on-screen keyboard for text boxes. There are also MODERN and CLASSIC key presets, raw mouse input and mouse smoothing.
- **Weapon and item controls.** NEXT WEAPON and NEXT ITEM remember the weapon and item you chose last (MODERN puts
  them on the mouse wheel), and the mouse wheel and buttons 4 and 5 can be any action's key.
- **Settings in one place.** An ADVANCED page on the Options screen, and Sherman.ini in the Sherman folder
  (no registry), so the folder can be moved or copied anywhere.
- **Clean window switching.** ALT+TAB away and back without a mouse pointer left over the game, a jump in the view
  or a key left held down.
- **Sound and films.** Sherman has its own sound mixer, with surround sound on 4, 5.1 and 7.1 speakers, a CD-music
  player and a film player (FFmpeg). Multiplayer voice compression works on today's installs.
- **Multiplayer.** Join by address on a local network or the internet, with Windows, Linux and the Steam Deck
  playing together.
- **Mods.** Mods made for the original game (weapons, maps, sounds) go in the mods folder and leave the game's own
  files alone. Replacement textures and films work the same way, with **TextureTool v1.0** to make texture packs.

![Rainbow Six running on Sherman: a team approaching an embassy, in a widescreen view with the HUD at the bottom right](docs/images/screenshot.png)

## Installing

**Windows:** unzip, run `Sherman-v1.3-Windows-x86.exe`, choose your Rainbow Six folder (or the GOG
installer) and click **Build**. Then run `Sherman.exe` in the new folder.

**Linux / SteamOS** (on a Steam Deck, in Desktop Mode): unzip, make the AppImage executable, open it, and do the same. Run
`Sherman` in the new folder. On SteamOS, add it to Steam as a non-Steam game, without Proton
(add `-missionpack` to the launch options for Eagle Watch).

The setup recompiles the game first, which takes about a minute (two with Eagle Watch). The full instructions, all the
settings and the texture-pack guide are in [README.txt](README.txt) (in French: [LISEZMOI.txt](LISEZMOI.txt); in German:
[LIESMICH.txt](LIESMICH.txt)).

## Building from source

The Windows build uses MinGW-w64 (i686). The Linux build uses g++ with `-m32`. See the
[developer notes](docs/Development.md), the [Makefile](Makefile) and [docs](docs).

```
make all          # Sherman.exe, the Windows setup and TextureTool
make linux        # Sherman for Linux
make linux-setup  # the Linux setup (AppImage)
```

## Third-party code

FFmpeg 7.1 (LGPL 2.1), SDL 3.2 (zlib), TinyCC (LGPL 2.1, with one change of Sherman's, included as a patch),
libsmacker (LGPL 2.1), stb_vorbis, dr_mp3 and dr_flac, the LZMA SDK, tinf, and a font derived from Liberation Sans
(SIL OFL 1.1). Their licences and sources are in [third_party](third_party); details are in
[README.txt](README.txt).

*Rainbow Six and Eagle Watch are trademarks of their respective owners. Sherman is an unofficial
fan project and is not affiliated with or endorsed by them.*
