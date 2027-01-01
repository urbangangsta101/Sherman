SHERMAN - version 1.3
Rainbow Six (1998) v1.04 for modern Windows and SteamOS
=====================================================

Sherman contains no game files. It runs your own copy of Rainbow Six v1.04.

Full disclosure: Sherman was made almost entirely with AI, and that is no secret. The code, the
recompiler, the documentation and the HD packs were produced with AI tools, under my direction
and with my testing. If you don't like the idea of a program written with AI, Sherman may not
be for you.


INSTALL
-------
1. Run Sherman-v1.3-Windows-x86.exe (the setup).
2. Rainbow Six folder: your "Tom Clancy's Rainbow Six" folder (the one with RainbowSix.exe,
   v1.04, unprotected, such as the one in the GOG version of the game; the SafeDisc-protected
   RainbowSix.exe installed by the official v1.04 patch cannot be used, nor the v1.00
   RainbowSix.exe from the retail CD). Or the GOG installer itself
   (setup_tom_clancys_rainbow_six_....exe): choose it with "Installer...". The setup takes the
   game's files straight out of it (into a folder inside the destination, deleted afterwards),
   so the game does not need installing first. The line above the box says what was found:
   "Rainbow Six v1.04 found" or "Rainbow Six v1.04 GOG installer found".
   Install Sherman in: a Sherman folder beside the setup is suggested, and made when you
   click Build. A folder of your own choosing must already exist (Browse can make one). Keep
   it outside Program Files (Windows blocks the game's writes to its data folder there).
   Any folder name works, spaces and dots included.
3. Tick "Migrate saved campaigns" to bring your saved campaigns over. Only the campaigns
   come (data\save\<name>.cmp and its folder); key maps and settings do not. Leave it
   unticked to start fresh. Tick "Migrate custom plans" to bring over the plans you made
   (any file in data\plan that is not one of the game's own).
4. Eagle Watch (optional, the mission pack): if it is installed in your Rainbow Six folder,
   the setup says "Eagle Watch found in the Rainbow Six folder" and ticks "Install Eagle
   Watch". If not, choose the Eagle Watch CD (or a copy of it: the folder with
   ENGLISH\RainbowSixMP.exe and data) with Browse..., or a disc image of it with Disc
   Image... (a .cue with its .bin file or files, a single .bin, or an .iso: the files are
   copied from it while Sherman is built, and nothing of it is kept).
   In the Eagle Watch box, "Migrate saved campaigns" and "Migrate custom plans" bring over
   what you saved and planned in Eagle Watch, the same way as for Rainbow Six.
   Available Languages (the box under Eagle Watch): the language the game will be in, for
   both games. Once your game is chosen it lists the languages your copy of Rainbow Six has
   (the GOG version: English only, as GOG's installer has no other).
5. Click Build. The setup recompiles the game's code for your computer first (about a minute,
   two with Eagle Watch), then copies the game's files. The box at the bottom
   shows what is being done. When it has finished it says
   "Installation complete!", Build is greyed out and Cancel becomes Close. If something stops
   it, the reason is shown in red and the progress bar turns red. Then run Sherman.exe in the
   new folder, or the "Eagle Watch" shortcut there for the mission pack.

The new folder holds Sherman.exe, Sherman-recomp-RainbowSix.so, data, music and mods (and
mpack and Sherman-recomp-EagleWatch.so with Eagle Watch, plus Sherman.ini and logs once you
play). Sherman.exe contains Sherman and the game's own code and data, taken from your
RainbowSix.exe on your computer by the setup; Sherman-recomp-RainbowSix.so is that code,
recompiled by the setup, and Sherman runs the game from it. Neither is distributed
with Sherman. Your Rainbow Six folder is not changed.

The setup copies: the data folder (of data\save only dummy.sav, and the saved campaigns if
migrating); the music folder (if there is no music, an empty music folder with a note saying
what to put there); Constants.txt into the new data folder.

(Without the window: Sherman-v1.3-Windows-x86.exe --source <folder> --dest <folder> [--migrate]
[--plans] [--eaglewatch [<CD folder, or disc image>]] [--ewmigrate] [--ewplans] [--language english|french|german].
--source can also be the GOG installer.)


LINUX AND STEAMOS
-----------------
Sherman-v1.3-Linux-x86.AppImage is Sherman's setup for Linux and SteamOS (on a Steam Deck: in
Desktop Mode). It works as the Windows setup does: choose your Rainbow Six folder (or the GOG
installer), and Eagle Watch if you have it, and click Build. It builds Sherman for Linux itself:
no Wine or Proton, the game's code runs directly, with SDL3 for the window, input, controllers
and sound, OpenGL for the picture and Sherman's own text drawing.
1. Make the AppImage runnable (in Dolphin: right-click > Properties > Permissions > "Is
   executable"; or chmod +x Sherman-v1.3-Linux-x86.AppImage) and open it.
2. Install Sherman in: ~/.local/share/Sherman is suggested (made when you click Build). The
   rest is as in INSTALL above (the folder choosers are your desktop's own). Without the window:
   Sherman-v1.3-Linux-x86.AppImage --source <folder> --dest <folder> and the same options as
   the Windows setup.
3. Run Sherman in the new folder, or open "Rainbow Six.desktop" there ("Eagle Watch.desktop",
   or Sherman -missionpack, for the mission pack). On SteamOS add Sherman to Steam as a
   non-Steam game (without Proton; -missionpack in its launch options for Eagle Watch).
Everything the setup and Sherman write stays in Sherman's folder: the program "Sherman" (with
the game's code and data from your RainbowSix.exe after it), the films' libraries (lib*.so.*),
the voice codec (VCT32150.dll and MVoice.vxp, from your Rainbow Six folder), the game's files,
the two launchers and their icon, and once you play: Sherman.ini, the logs, saves, and a folder
"windows" (where the game thinks Windows is: its temporary files, and the graphics driver's
shader cache). Sherman needs the 32-bit system libraries Steam itself uses (on SteamOS they are
there already). On Linux the [Platform] settings do not apply. Sherman for Linux also runs from
a folder the Windows setup made (beside its Sherman.exe), taking the game from Sherman.exe.
On a Steam Deck, Steam's on-screen keyboard opens by itself only for naming a campaign and for
SAVE PLAN; the multiplayer screens' boxes (address, port, name, chat) are left to a keyboard, or
to Steam's keyboard opened by hand (STEAM + X).


NEW IN SHERMAN 1.3
------------------
Fixes for switching to another window (ALT+TAB) and back:
- Windows' mouse pointer no longer stays on screen over the game afterwards (in missions and on
  the planning map).
- During a mission the pointer is no longer held in the middle of the screen while you are in
  the other window, and the view no longer jumps when you come back.
- Keys held down as you switch away are let go of (on Windows): the character no longer stays
  crouched, or stuck in any other held action, afterwards.


NEW IN SHERMAN 1.2
------------------
- French and German: the ADVANCED page, the in-game advanced menu, both setups, TextureTool and
  this readme (see LANGUAGES).
- Depth of field: the distance softly blurred, sharp where the crosshair is, in the scope's zoom
  too. On by default: DEPTH OF FIELD on the ADVANCED page and the in-game advanced menu.
- Weapon and item controls: NEXT WEAPON and NEXT ITEM, each going back first to the weapon or
  item chosen last (MODERN: the wheel up and down), and NEXT / PREVIOUS WEAPON/ITEM for every
  slot in turn.
- The mouse wheel and mouse buttons 4 and 5 can be any action's key.
- The in-game advanced menu (F9, the graphics menu before) shows a setting's notes, as the
  ADVANCED page does.
- Fixed on REMAP CONTROLS: a key could turn up on another action unasked (some actions have a
  second key the screen doesn't show, such as Delete for Change Magazine); CANCEL could leave an
  action without its key; a key given to one of Sherman's controls could stay on another control
  too.
- Fixed: the planning keys follow AZERTY and other keyboard layouts; the Multiplayer screen's
  defunct M PLAYER button no longer flashes up as the screen opens.
- The Windows files are named x86 (Sherman is a 32-bit program).


WHAT'S IN SHERMAN
-----------------
In short:
- The whole game recompiled: the setup turns the code of your own RainbowSix.exe (and Eagle
  Watch's RainbowSixMP.exe) into C and compiles it for your computer. Sherman runs the game from
  that, and the original machine code is left out of the copy Sherman carries. The game plays
  exactly as it did: the same mission gives the same saves, byte for byte.
- Windows 10/11 and Linux / SteamOS (Steam Deck), native on both: Direct3D 11 on Windows,
  OpenGL and SDL3 on Linux. No Wine or Proton needed.
- One setup for each system: point it at your Rainbow Six folder or the GOG installer, and at
  Eagle Watch if you have it; it builds a complete, self-contained Sherman folder, and can bring
  over your saved campaigns and custom plans.
- Any resolution and aspect ratio: widescreen missions with a wider view (Hor+), menus, films
  and the HUD in their original shape, borderless or windowed, VSync, frame-rate limit.
- Better pictures: MSAA, anisotropic filtering, water shader, sky dome and smoothed sky
  gradients, full draw distance, characters always at full detail, depth of field (can be
  turned off).
- Game controllers (with rumble), the Steam Deck's controls and on-screen keyboard, MODERN and
  CLASSIC key presets, the GOCODE MENU, raw mouse input and mouse smoothing.
- An ADVANCED page of settings on the Options screen; everything is kept in Sherman.ini in the
  Sherman folder (no registry), so the folder can be moved or copied anywhere.
- Its own sound mixer (surround on 4, 5.1 and 7.1 speakers, from the game's own 3D sound),
  CD-music player (the music folder) and film player (FFmpeg), with multiplayer voice
  compression working on today's installs.
- Mods made for the original game, in the mods folder, which leave the game's own files alone
  (see MODS).
- Multiplayer on a local network or the internet by address (MANUAL JOIN: the host's address,
  port 2346), on Windows and on Linux / Steam Deck. Every player's firewall (the host's and
  those joining) must let the game in (TCP 2346 and UDP 2347-2348; on Windows, allow Sherman
  when Windows asks). When the connection is lost during a mission, the game's
  message has no pointer of its own: Sherman draws one, so its OK can be clicked (or Enter).
  A fault of the original game is fixed: on the players who joined, hostages (and other
  characters) cried out as if hit whenever anyone fired (the host's unchanged health reports
  taken as new hits).
- Mod support: replacement textures and films (ALT. ASSETS), with TextureTool to make texture
  packs, and the optional 2x HD texture and film packs (see the project's page).


WHAT SHERMAN DOES
-----------------
- Runs the game's own code (built into Sherman.exe by the setup) with Direct3D 11 in place of
  the game's DirectX 5 drawing, at your screen's resolution, borderless or in a window.
- Missions fill a widescreen with a wider view (Hor+); menus, films and the HUD keep their
  original shape, never stretched.
- Its own sound mixer, film player (FFmpeg) and CD music player (the music folder).
- Game controllers, key presets (CLASSIC, MODERN, CUSTOM), the GOCODE MENU and the ADVANCED
  page of settings on the Options screen.
- The mouse wheel and mouse buttons 4 and 5 can be any action's key: choose the action on
  REMAP CONTROLS, then turn the wheel or press the button.
- Weapons and items (REMAP CONTROLS, ACTION; each can also be set on a controller button):
  NEXT WEAPON (weapons 1 and 2; MODERN: the wheel up) and NEXT ITEM (items 3 and 4; MODERN: the
  wheel down) each go back to the weapon or item chosen last, then on to the other one. NEXT
  WEAPON/ITEM and PREVIOUS WEAPON/ITEM go through every slot in turn (1, 2, 3, 4 ...); they have
  no key until one is set.
- Switching to another window (ALT+TAB) and back leaves the game as it was: no mouse pointer
  left over it, no jump in the view, and no key left held down.
- No registry use: all game options are stored in Sherman.ini in the Sherman folder, with
  folder paths stored relative to it, so the folder can be moved or copied anywhere.
- Works without the Voxware voice DLL (multiplayer voice compression is simply off if it is
  missing). With it, Sherman loads it itself.
- Needs: the data folder (with Constants.txt in it, or beside Sherman.exe) and, for music,
  the music folder. SMACKW32.DLL, wincd.dll and wincd.ini are not needed.
Your options from the original install (stored in the registry) are not carried over; the
game starts with its defaults. Saved campaigns come over if the setup's migrate boxes are
ticked.


IN-GAME ADVANCED MENU (F9)
--------------------------
F9 opens a small menu at the top left during a mission, to switch Sherman's settings while
playing and see (or screenshot) the difference. It has four pages, of settings that take
effect at once:
  GRAPHICS  ANTI-ALIASING, TEXTURE FILTERING, SKY, WATER, PIXEL LIGHTING, DEPTH OF FIELD
  DISPLAY   VSYNC, FRAME RATE LIMIT, SHOW FPS, HUD POSITION, HUD SCALE
  CONTROLS  MOUSE-LOOK SPEED, RAW MOUSE INPUT, MOUSE SMOOTHING, GAMEPAD LOOK, GAMEPAD Y-AXIS,
            STICK SMOOTHING, GAMEPAD MOVEMENT, GAMEPAD RUMBLE
  SOUND     MUSIC VOLUME (the CD music), SPEAKERS
Up and Down choose, Left and Right (or Enter) change. The top row is the page's name: on it,
Left and Right turn the page (as do Tab, Page Up and Page Down). F9 or Esc close it (Esc only
closes the menu: press it again for the game's pause menu). On this menu HUD POSITION goes in
the order the HUD moves across the screen: BOTTOM LEFT, MIDDLE, BOTTOM RIGHT, HIDDEN. The line
at the bottom shows the picture's resolution, the renderer (OpenGL or Direct3D 11; "(SW)" when
the game's Force Software option is on, which Sherman draws on the graphics card just the same)
and the frame rate. While it is open the game does not see the keyboard. Changes are kept, as on
the ADVANCED page (where the same settings are, on the game's own screens, which have no
in-game advanced menu: there F9 stays the game's).
Its key can be changed on REMAP CONTROLS (OPTION: Advanced Menu). A controller button can be set
for it there too, on the GAMEPAD page (none by default; on a Steam Deck, Steam can put that
button on a back button): the D-pad or left stick then chooses and changes, A changes too, LB
and RB turn the page, and B or START closes it.


LANGUAGES
---------
Sherman's own text is in English, French or German (this file: README.txt, LISEZMOI.txt in
French, LIESMICH.txt in German).
- The ADVANCED page and the in-game advanced menu (F9) are in the game's language: the one
  chosen in the setup's Available Languages. For any other language they are in English. In
  French the menus are written without accents, as French players asked.
- The French translation was checked by a French player. The German one has not been checked by
  a native speaker (the author doesn't speak German and has no German copy of the game):
  corrections to it are welcome on the project's page.
- The setup and TextureTool are in your computer's language (English for any language other
  than French or German). The setup can be told which: --ui-language english, french or german
  (on Windows: Sherman-v1.3-Windows-x86.exe --ui-language french, from a command prompt).
- To change a translation of the menus, make a folder lang in the Sherman folder and in it a
  text file (UTF-8) named french.txt or german.txt, with one line for each text to change:
  the English text, " = ", then your own (for example: HUD SCALE = TAILLE HUD). Its lines are
  used in place of Sherman's own; ShermanCore.log says which language the menus are in.
  Sherman's own translations are the files in the lang folder of the source package.


SETTINGS (Sherman.ini, created on first run)
--------------------------------------------
[Display]
Windowed=0        DISPLAY: 0 = borderless (a window without a frame covering the monitor), 1 = window
WindowScale=2     window size = 640x480 x this (a window with RESOLUTION DESKTOP)
VSync=1           1 = sync to the display
SmoothUpscale=1   1 = smooth scaling, 0 = sharp pixels
Stretch=0         1 = stretch to fill the screen (not recommended)
Widescreen=1      1 = missions use the full screen width with a wider field of view
FrameRateLimit=0  lock the frame rate, e.g. 60 (0 = no limit)
FullScreen3D=1    1 = missions fill the screen, HUD floats; 0 = 3D above a band for the HUD
MSAA=2            anti-aliasing of the 3D view: 0 = off, 2, 4 or 8
WaterShader=1     WATER: 1 = SHADER (open water ripples and moves), 0 = ORIGINAL
PixelLighting=1   PIXEL LIGHTING: 1 = LIGHT SOURCES (the light of each map's lamps,
                  chandeliers, bulbs and windows worked out for every pixel of the building's
                  walls, floors and ceilings: light pools in the middle of big surfaces, with
                  the game's own lighting kept as the base), 2 = ALL LIGHTS (also the lights
                  the maps put in rooms for ambience, with nothing there that gives light),
                  0 = DISABLED
DepthOfField=1    DEPTH OF FIELD: 1 = the distance softly blurred, sharp where the crosshair is
                  (in the scope's zoom too: behind the target blurred; the default); 0 = DISABLED
AnisotropicFiltering=16  texture filtering 1-16 (0 = original, no mipmaps)
DrawDistance=Original  Original (each mission's own) or Unlimited; the menu's DRAW DISTANCE
                  sets this and RoomCulling together
RoomCulling=1     1 = the game's own culling; 0 = always draw every reachable room
Resolution=Desktop  render resolution, e.g. 1920x1080 (Desktop = the screen's size);
                  in a window, the window's size
ShowFPS=0         1 = frame rate in the window title and the top right corner
SkyDome=1         SKY: 1 = DOME (the cloud sky on a dome fixed in the world, painted sky
                  gradients smoothed); 0 = ORIGINAL
Movies=Full       films: Original, Full (no black bars, own shape; the default), Stretch,
                  or Skip (the films before the title screen are skipped)
DisableLOD=1      1 = characters always use their most detailed model
[Input]
MouseLookRaw=1    1 = mouse-look speed as in the original
MouseLookScale=1  mouse-look speed multiplier (0.25 to 4 on the menu's bar)
RawMouse=1        RAW MOUSE INPUT: mouse-look from the mouse itself (no pointer acceleration)
MouseSmoothing=0  0 = off, 1 = low, 2 = high
[Gamepad]
A=Manipulate ...  one line per controller input: the game action it does (None = nothing);
                  set on REMAP CONTROLS > GAMEPAD. Sherman's own: GoCodeMenu, WeaponCycle,
                  PreviousWeapon (NEXT / PREVIOUS WEAPON/ITEM), NextWeaponOnly (NEXT WEAPON),
                  NextEquipment (NEXT ITEM), GraphicsMenu (the in-game advanced menu)
DPadUpLong=ROESpeed  an input's action when held (a long press); no line = none
Layout=2          the controller's current default layout has been set up
Rumble=1          GAMEPAD RUMBLE: 0 = off
LookSpeed=0.315   right-stick look speed multiplier (GAMEPAD LOOK; 0.315 = 31%)
InvertLook=0      1 = pushing up looks down
Movement=Analogue GAMEPAD MOVEMENT: Analogue or AlwaysRun
Smoothing=1       STICK SMOOTHING for the right stick: 0 = off, 1 = low, 2 = high
Enabled=1         0 = game controllers are not used
[Keyboard]
GoCodeMenu=0      the key (virtual-key code) or mouse button held for the GOCODE MENU (0 = none)
GraphicsMenu=120  the key (or mouse button) for the in-game ADVANCED MENU (120 = F9; 0 = none)
[Audio]
CDMusic=1         1 = play the soundtrack from the music folder (built in)
MusicVolume=100   0-100
Speakers=Surround Surround: the game's 3D sound spread over the speakers when the sound output
                  has 4, 5.1 or 7.1 of them (stereo on a stereo output); Stereo: always stereo
                  (SPEAKERS on the ADVANCED page and the in-game advanced menu's SOUND page)
[HUD]
Position=Middle   Middle, BottomLeft, BottomRight or Hidden (the HUD only)
Scale=Medium      Large (original size), Medium (65%) or Small (35%): HUD, dialogs,
                  prompts and crosshair
[Mods]
UseAlternativeAssets=1  ALT. ASSETS: 1 = files in mods\data (Eagle Watch: mods\mpack) are used
                  in place of the game's own, and files a mod adds are used as the game's
                  own (on by default: with nothing in mods, nothing changes; 0 = the game's
                  own files only)
[Compatibility]
FPUSinglePrecision=1  1 = floating-point precision as Direct3D 5 set it (keep at 1)
VertexFog=1       1 = fog worked out from distance, as Direct3D 5 did (keep at 1)
[Debug]
LogLevel=1        2 = detailed logging (for problem reports)
LoadProfiler=1    logs where the game is busy whenever the picture stops for 1.5 s
GLDebug=0         1 = the graphics driver's own reports in the log (with Renderer=OpenGL)
SoundLog=0        1 = every sound the game plays, stops and loads, in ShermanSound.log;
                  F11 (or both controller sticks clicked together) puts a marker in it
WaterTest=0       (for a graphics driver's fault) a part of WATER: SHADER left out: 1 the ripples
                  moving the texture, 2 their shading, 3 their fading with distance, 4 all;
                  5 (OpenGL) the water coloured by what goes wrong where: magenta, cyan,
                  yellow or red a fault, green none (dark green: ripples faded out);
                  6 (OpenGL) its texture position: magenta or cyan a fault, otherwise bands
OneCPU=0          1 = the game on one processor core only, as on the computers of 1998
                  (with SoundLog=1: to find whether a sound fault comes from the game's threads)
[Platform]        for testing the Linux version's parts on Windows (none of them is needed;
                  they are written in switched off, with a ; in front):
                  Window=SDL (window and input through SDL3), Text=Sherman (the game's text
                  drawn by Sherman), Renderer=OpenGL (with Window=SDL)
[Game]            the game's own options (what used to be in the registry)
                  (Language=dword:0 English, 1 French, 2 German: set by Sherman to the
                  language of the game text that is installed, if it is missing or names a
                  language that is not installed)
[FilmAreas]       where the picture is in each film (worked out by Sherman; delete to redo)


TEXTURETOOL
-----------
TextureTool (TextureTool-v1.0-Windows-x86.exe on Windows, TextureTool-v1.0-Linux-x86.AppImage on
Linux and SteamOS; it has its own version number) converts Rainbow Six .RSB pictures to .PNG and back. It
never changes the game's own files. Both versions make exactly the same files, and a folder
converted on one system converts back on the other.
- RSB to PNG (a folder, with its subfolders, or single files): the PNGs go to a folder
  Converted_to_PNG inside the folder converted, in the same subfolders (data\texture ->
  data\texture\Converted_to_PNG). Exactly, with no loss. The few textures the game ships as BMPs
  are copied there as they are, so editing that folder covers every texture.
  Converted_to_PNG\Sherman_TextureTool.txt records what each picture was (its layout, size and
  see-through colour).
- See-through pictures come as PNGs with transparency, which upscalers and editors handle well:
  - the game's 4444 pictures (fire, mist, glass...) with their own transparency;
  - the colour-keyed ones (trees, railings, grilles, flowers, fences...): the game leaves one
    colour of each out, as its data\texture\Sherman.CXP lists (Eagle Watch's
    mpack\texture\Sherman.CXP too). TextureTool reads that list (it looks in the
    folders above the pictures, and beside itself): those pixels are see-through in the PNG, with
    the colours of the picture around them underneath, so an upscaler has no background colour to
    blend into the edges.
- PNG (or BMP) to RSB (a Converted_to_PNG folder, or single files from it): the RSBs go to a
  folder Game_Ready_Textures beside it (data\texture\Game_Ready_Textures), in the same subfolders
  and the same layout as the originals (paletted or not, 565 or 4444); pictures that were BMPs are
  copied as they are. Its contents are ready for mods\data (USE ALTERNATIVE ASSETS), in the same
  place under mods\data as under data (Eagle Watch's: mods\mpack, as under mpack).
  - Colour-keyed pictures: every pixel under half opaque becomes the game's see-through colour
    exactly, single stray pixels left in the see-through parts are dropped, and a visible pixel that
    would come out as that colour is moved one shade off it (or the game would leave it out).
  - A picture given transparency it did not have becomes 4444. Transparent pixels take the colour
    of the picture next to them, so no dark or light fringe shows where the game blends edges.
  - BMPs from earlier TextureTools (Converted_to_BMP) still convert back; a see-through picture in a
    BMP has no transparency of its own and is read by its colours, which an upscaler blurs: for
    those, convert the RSB to PNG again and upscale the PNG.
- Bigger pictures work: a texture can be replaced by one of a different size. Keep the same shape
  (a 64x128 picture as 128x256), as the game places textures by proportion.
- Buttons for single files or whole folders; files can also be dropped on the window (on Windows,
  on the program itself too). From a command prompt: TextureTool-v1.0-Windows-x86.exe
  [-topng | -torsb] <files or folders>; on Linux, from a terminal: ./TextureTool-v1.0-Linux-x86.AppImage
  [-topng | -torsb] <files or folders>.
- Linux: make it runnable first (in Dolphin: right-click > Properties > Permissions > "Is
  executable"; or chmod +x TextureTool-v1.0-Linux-x86.AppImage), then open it. It needs the same
  32-bit system libraries as Sherman (on SteamOS they are there already).
- It keeps no settings or cache: it writes only the converted pictures, and in each
  Converted_to_PNG folder a list of what each picture was (Sherman_TextureTool.txt).

MODS
----
A mod made for the original game (new weapons, sounds, text) goes in mods\data the way it would
have gone in data: a mod zipped with a data folder at its top is extracted into the mods folder
(its data\kit\primary.itm becomes mods\data\kit\primary.itm). Its files replace the game's of the
same name, and the files it adds are found as the game's own (in its lists of weapons, pictures
and sounds); the game's own data folder is left as it is, so emptying mods (or ADVANCED > ALT.
ASSETS off) gives the original game back. Eagle Watch: mods\mpack.

MAKING A TEXTURE PACK
---------------------
A texture pack is a folder of replacement textures that mirrors the game's data folder:
  mods\data\map\m01\drawer.RSB          replaces  data\map\m01\drawer.RSB
  mods\data\character\...\x.RSB         replaces  data\character\...\x.RSB
Eagle Watch's pack goes in mods\mpack, laid out the same way (for its own textures, which are
in mpack, and the Rainbow Six ones it uses: while Eagle Watch runs, only mods\mpack is read).
ADVANCED > ALT. ASSETS is on by default, so a pack works as soon as it is in place (for what
the game loads after that). Only the files in the pack are replaced, so a pack can hold as
few textures as it likes. A pack zipped with the mods folder at its top
(mods\data\... or mods\mpack\...) is installed by extracting it into the Sherman folder.
1. Convert the originals to PNG with TextureTool (see TEXTURETOOL).
2. Edit or upscale the PNGs: any size, as long as the shape stays the same (64x128 -> 128x256).
3. Convert them back to RSB with TextureTool and put Game_Ready_Textures' contents in mods\data
   (Eagle Watch: mods\mpack).
Nothing else is needed. Sherman treats each picture of a pack as the original it replaces: if
the original is water, the replacement gets WATER: SHADER; if the original is one of the sky
(or other) gradients Sherman smooths, the replacement is smoothed too; everything else is left
as it is. Keep a replacement in the same place and with the same file name as its original.
ShermanCore.log lists the replacements in use ("mods: ...") and those treated as water or
gradients ("as its original").
Leave out the 2D artwork (data\bitmap, data\shell, data\font and the loading screens): the
game places its menus and HUD by those pictures' sizes, so enlarging them breaks the menus.


THIRD-PARTY CODE
----------------
libsmacker (Greg Kennedy, LGPL 2.1) decodes .smk films; stb_vorbis, dr_mp3 and dr_flac
(public domain / MIT) decode the music. Their sources and licences are in the source package
(src/third_party); you may rebuild Sherman with a modified libsmacker using the Makefile.

The setup reads the GOG installer with the LZMA SDK's decoders (Igor Pavlov, public domain)
and tinf (Joergen Ibsen, zlib licence: "tinf - tiny inflate library, Copyright (c) 2003-2019
Joergen Ibsen"), in src/third_party/lzma and src/third_party/tinf. Its reading of the Inno Setup
format follows innoextract (Daniel Scharrer, zlib licence); no innoextract code is included.
TextureTool reads PNGs with the same tinf.

FFmpeg 7.1 (https://ffmpeg.org, LGPL 2.1 or later) plays the films and their replacements:
avcodec-61.dll, avformat-61.dll, avutil-59.dll, swresample-5.dll and swscale-8.dll beside
Sherman.exe, built from the unmodified FFmpeg n7.1 source as described in
third_party/ffmpeg/BUILD.txt. That source (ffmpeg-n7.1-source.tar.gz) is in Sherman's source
package. Sherman loads these DLLs at run time, so you may replace them with your own build of
FFmpeg 7.1. FFmpeg is a trademark of Fabrice Bellard.

TinyCC 0.9.28rc (Tiny C Compiler, https://repo.or.cz/tinycc.git, LGPL 2.1) compiles the
recompiled game during setup. It is a program of its own that the setup runs (tcc.exe, carried
inside the Windows setup and written into a folder in the destination while it is needed; tcc in
the Linux AppImage), together with its run-time library libtcc1.a (GPL 2 or later, with an
exception that leaves what is linked with it unrestricted); nothing of it is linked into Sherman
or the setup. It was built from the source of commit 6b8bc7f with one change of Sherman's
(register variables, third_party/tinycc/sherman-regvars.patch); the source, the change, its
licence and how it was built (tools/build_tcc.sh) are in Sherman's source package
(third_party/tinycc). You may rebuild it and the setup with it.

SDL 3.2 (Simple DirectMedia Layer, https://libsdl.org, zlib licence: "Copyright (C) 1997-2025
Sam Lantinga") is built into Sherman.exe, for the window, input and controllers when [Platform]
Window=SDL is set (and in the Linux version). Its headers and licence are in
third_party/sdl3 in the source package.

Sherman Text, the font Sherman draws the game's interface text with when [Platform] Text=Sherman
is set (and in the Linux version), is derived from Liberation Sans 2.1.5 (Digitized data
copyright (c) 2010 Google Corporation; Copyright (c) 2012 Red Hat, Inc.) and is licensed under
the SIL Open Font License 1.1: third_party/fonts/LICENSE-ShermanText.txt in the source package.


PROBLEMS?
---------
Send ShermanCore.log (Sherman's log) and Sherman.log (the game's own log) from the game
folder. Every 10 seconds ShermanCore.log records the frame rate.

Requirements: Windows 10 or 11 (or SteamOS/Linux via Proton) and a Direct3D 11 graphics card.
