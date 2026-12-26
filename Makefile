CXX = i686-w64-mingw32-g++
CXXFLAGS = -Ibuild -Isrc/third_party/ffmpeg/include -Ithird_party/sdl3/include -O2 -msse2 -mfpmath=sse -std=c++17 -Wall -Wno-unused-function -Wno-missing-braces -Wno-misleading-indentation -Wno-delete-non-virtual-dtor -fno-exceptions -DNDEBUG
LDFLAGS = -s -mwindows -static -static-libgcc -static-libstdc++ -T sherman.ld \
          -Wl,--image-base=0x400000 -Wl,--disable-dynamicbase -Wl,--disable-reloc-section -Wl,--enable-stdcall-fixup -Wl,-Map,build/sherman.map
LIBS = -Lthird_party/sdl3/lib -lSDL3 -lsetupapi -limm32 -lversion -lcfgmgr32 -loleaut32 -lwinmm -lwsock32 -lole32 -ld3d11 -ldxgi -ldxguid -luuid -lgdi32 -luser32
SRC = src/util.cpp src/renderer.cpp src/gpu.cpp src/gpu_d3d11.cpp src/gpu_gl.cpp src/ddraw.cpp src/d3d.cpp src/input.cpp src/registry.cpp src/voice.cpp src/camera.cpp src/cdaudio.cpp src/menu.cpp src/video.cpp src/dsound.cpp src/platform_win32.cpp src/gameapi.cpp src/gameapi_runtime.cpp src/gameapi_window.cpp src/gameapi_net.cpp src/gameapi_system.cpp src/gameapi_libs.cpp src/gamelib.cpp src/screenshot.cpp src/texanim.cpp src/mpfix.cpp src/platform_sdl_window.cpp src/textdraw.cpp src/platform_win32_audio.cpp src/training.cpp src/wavefile.cpp src/gamepad.cpp src/enhance.cpp src/loader.cpp src/missionpack.cpp src/amstream.cpp src/pixellight.cpp src/lang.cpp \
      src/recomp/rc_runtime.cpp src/recomp/rc_elf.cpp
VERSION := $(shell sed -n 's/^#define SHERMAN_VERSION "\(.*\)"/\1/p' src/common.h)
TOOL_VERSION := 1.0
TOOL := build/TextureTool-v$(TOOL_VERSION)-Windows-x86.exe
SETUP = build/Sherman-v$(VERSION)-Windows-x86.exe

# Sherman's translations (its menus and the setup): lang/<language>.txt, built in (tools/lang_build.py
# also checks each translation keeps the English text's placeholders)
LANG_TXT = $(wildcard lang/*.txt)
build/lang_tables.inc: $(LANG_TXT) tools/lang_build.py
	mkdir -p build
	python3 tools/lang_build.py $@ $(LANG_TXT)

FFDLLS = $(wildcard third_party/ffmpeg/bin/*.dll)
TCC_WIN = third_party/tinycc/win32/tcc.exe third_party/tinycc/libtcc1.a

all: build/Sherman.exe $(SETUP) $(TOOL)

# the installer: carries Sherman.exe and builds the user's own game into it
build/setup_res.o: res/setup.rc res/setup.manifest res/sherman.ico res/sherman_guy.bgra build/Sherman.exe $(FFDLLS) $(TCC_WIN)
	i686-w64-mingw32-windres -I res -I build -I third_party/ffmpeg/bin -I third_party/tinycc res/setup.rc -O coff -o $@
# Stage 3: the setup recompiles the player's own game (src/setup_recomp.cpp, src/recomp) and
# compiles it with TinyCC (LGPL 2.1, third_party/tinycc: built by tools/build_tcc.sh from its source
# there), which it carries as a program of its own
RECOMP_SRC = src/recomp/rc_analyze.cpp src/recomp/rc_lift.cpp src/recomp/rc_retire.cpp src/recomp/x86dec.cpp
RECOMP_H = src/recomp/rc_analyze.h src/recomp/rc_lift.h src/recomp/rc_retire.h src/recomp/x86dec.h src/recomp/rc_game.h src/gameaddrs.h build/rc_headers.h
build/rc_headers.h: src/recomp/rc_gen.h src/recomp/rc_abi.h tools/embed_text.py
	mkdir -p build
	python3 tools/embed_text.py $@ kRcGenH=src/recomp/rc_gen.h kRcAbiH=src/recomp/rc_abi.h
# the GOG installer reader's decompressors: LZMA SDK (public domain) and tinf (zlib licence), as C
UNPACK_C = src/third_party/lzma/LzmaDec.c src/third_party/lzma/Lzma2Dec.c src/third_party/tinf/tinflate.c \
           src/third_party/tinf/tinfzlib.c src/third_party/tinf/adler32.c src/third_party/tinf/crc32.c
UNPACK_O = $(patsubst src/third_party/%.c,build/unpack/%.o,$(UNPACK_C))
build/unpack/%.o: src/third_party/%.c
	mkdir -p $(dir $@)
	i686-w64-mingw32-gcc -O2 -c $< -o $@
$(SETUP): src/common.h src/lang.cpp src/lang.h build/lang_tables.inc src/setup.cpp src/setup_core.cpp src/setup_core.h src/discimage.cpp src/discimage.h src/setup_recomp.cpp src/gameimage.h src/gogsetup.cpp src/gogsetup.h build/setup_res.o $(UNPACK_O) $(RECOMP_SRC) $(RECOMP_H)
	$(CXX) -O2 -std=c++17 -Wall -Ibuild -Isrc -DSHERMAN_VERSION='"$(VERSION)"' src/setup.cpp src/setup_core.cpp src/lang.cpp src/discimage.cpp src/setup_recomp.cpp $(RECOMP_SRC) src/gogsetup.cpp build/setup_res.o $(UNPACK_O) -o $@ -Wl,--large-address-aware -s -mwindows -static -static-libgcc -static-libstdc++ -lcomctl32 -lcomdlg32 -lshell32 -lole32 -luuid -lmsimg32

# TextureTool.exe: RSB <-> BMP converter for texture packs
build/texturetool_res.o: res/texturetool.rc res/setup.manifest res/sherman.ico
	mkdir -p build
	i686-w64-mingw32-windres -I res res/texturetool.rc -O coff -o $@
TINF_O = build/unpack/tinf/tinflate.o build/unpack/tinf/tinfzlib.o build/unpack/tinf/adler32.o build/unpack/tinf/crc32.o
$(TOOL): src/texturetool.cpp src/texturetool_core.cpp src/texturetool.h src/lang.cpp src/lang.h build/lang_tables.inc build/texturetool_res.o $(TINF_O)
	$(CXX) -O2 -std=c++17 -Wall -Ibuild -DTOOL_VERSION='"$(TOOL_VERSION)"' src/texturetool.cpp src/texturetool_core.cpp src/lang.cpp build/texturetool_res.o $(TINF_O) -o $@ -s -mwindows -static -static-libgcc -static-libstdc++ -lcomdlg32 -lshell32 -lole32

# libsmacker (LGPL 2.1), the .smk film decoder, compiled as C
build/smacker.o: src/third_party/libsmacker/smacker.c src/third_party/libsmacker/smacker.h
	mkdir -p build
	i686-w64-mingw32-gcc -O2 -msse2 -mfpmath=sse -c $< -o $@

# Stage 3: the recompiled code's x87 helpers (as C; the recompiled game itself is made by the setup)
build/rc_ops.o: src/recomp/rc_ops.c src/recomp/rc.h src/recomp/rc_abi.h
	mkdir -p build
	i686-w64-mingw32-gcc -O1 -w -c $< -o $@

# Optional, for your own build only: make CONSTANTS=/path/to/Constants.txt builds your copy of the
# game's Constants.txt into Sherman.exe (used when none is beside Sherman.exe or in Data).
CONSTANTS ?=
RCDEFS = $(if $(CONSTANTS),-DEMBED_CONSTANTS -I build)
build/res.o: res/sherman.rc res/sherman.ico $(CONSTANTS)
	mkdir -p build
	rm -f build/embedded_constants.txt
	$(if $(CONSTANTS),cp "$(CONSTANTS)" build/embedded_constants.txt)
	i686-w64-mingw32-windres -I res $(RCDEFS) res/sherman.rc -O coff -o $@

WINE ?= WINEDEBUG=-all wine

# stage 1 compiles the shaders (under Wine) into src/shaders.inc; stage 2 carries them inside
src/shaders.inc: src/gpu_d3d11.cpp src/loader.cpp build/smacker.o build/rc_ops.o | build/lang_tables.inc
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(SRC) build/smacker.o build/rc_ops.o -o build/ShermanStage.exe $(LDFLAGS) $(LIBS)
	python3 tools_fixgame.py build/ShermanStage.exe
	cd build && $(WINE) ShermanStage.exe --dump-shaders shaders.inc && mv shaders.inc ../src/shaders.inc

build/Sherman.exe: $(SRC) src/*.h src/recomp/*.h src/shaders.inc sherman.ld build/res.o build/smacker.o build/rc_ops.o build/lang_tables.inc
	mkdir -p build
	$(CXX) $(CXXFLAGS) -DHAVE_SHADER_BLOBS $(SRC) build/res.o build/smacker.o build/rc_ops.o -o $@ $(LDFLAGS) $(LIBS)
	python3 tools_fixgame.py $@
clean:
	rm -rf build

# ---- Linux (32-bit x86, as the game's code): make linux
# SDL3 for 32-bit Linux is built from SDL's source by tools/build_sdl3_linux.sh (static, its
# system libraries opened at run time); the game image is placed at 0x400000 at start-up.
LCXX = g++
LCC = gcc
LFLAGS_COMMON = -m32 -O2 -msse2 -mfpmath=sse -mincoming-stack-boundary=2 -fno-pie -DNDEBUG
LCXXFLAGS = $(LFLAGS_COMMON) -std=c++17 -fno-exceptions -Wall -Wno-unused-function -Wno-missing-braces \
            -Wno-misleading-indentation -Wno-delete-non-virtual-dtor -Wno-unused-result \
            -Isrc -Ibuild -Isrc/third_party/ffmpeg/include -Ithird_party/sdl3/linux-i686/include
LSRC = $(filter-out src/platform_win32.cpp src/platform_win32_audio.cpp src/gpu_d3d11.cpp,$(SRC)) src/platform_linux.cpp src/platform_linux_seh.cpp
LOBJ = $(patsubst src/%.cpp,build/linux/%.o,$(LSRC)) build/linux/smacker.o build/linux/rc_ops.o
build/linux/rc_ops.o: src/recomp/rc_ops.c src/recomp/rc.h src/recomp/rc_abi.h
	mkdir -p build/linux
	$(LCC) -m32 -O1 -fno-pie -mincoming-stack-boundary=2 -w -c $< -o $@
build/linux/lang.o: build/lang_tables.inc
build/linux/%.o: src/%.cpp src/*.h src/winabi/*.h src/recomp/*.h
	mkdir -p $(dir $@)
	$(LCXX) $(LCXXFLAGS) -c $< -o $@
build/linux/smacker.o: src/third_party/libsmacker/smacker.c src/third_party/libsmacker/smacker.h
	mkdir -p build/linux
	$(LCC) $(LFLAGS_COMMON) -c $< -o $@
build/linux/Sherman: $(LOBJ) third_party/sdl3/linux-i686/libSDL3.a
	$(LCXX) -m32 -no-pie -static-libstdc++ -static-libgcc $(LOBJ) -o $@ -Lthird_party/sdl3/linux-i686 -lSDL3 -ldl -lpthread -lm \
	    -Wl,--defsym=_game_area_start=0x401000 -Wl,--defsym=_game_area_end=0x956000 -Wl,-Map,build/linux/sherman.map
linux: build/linux/Sherman
.PHONY: linux

# ---- Stage 3, for testing here: make linux-recomp GAME=<RainbowSix.exe or RainbowSixMP.exe>
# The setup's recompiler as a command (build/linux/sherman-recomp) and TinyCC make the library the
# setup would make (build/linux-recomp/Sherman-recomp-<game>.so): from the game's own code, so
# never part of a release. tools/recomp (Python) is the same recompiler, for checking this one.
TCC_LINUX = third_party/tinycc/linux-i686/tcc
build/linux/sherman-recomp: tools/recomp/sherman_recomp.cpp $(RECOMP_SRC) $(RECOMP_H)
	mkdir -p build/linux
	$(LCXX) -m32 -O2 -std=c++17 -Wall -Isrc tools/recomp/sherman_recomp.cpp $(RECOMP_SRC) -o $@
linux-recomp: build/linux/sherman-recomp
	mkdir -p build/linux-recomp/work
	cp src/recomp/rc_gen.h src/recomp/rc_abi.h third_party/tinycc/libtcc1.a build/linux-recomp/work/
	build/linux/sherman-recomp $(GAME) build/linux-recomp/work/rc_game.c
	cd build/linux-recomp/work && ../../../$(TCC_LINUX) -nostdinc -nostdlib -shared -I. rc_game.c libtcc1.a -o recompiled.so
	mv build/linux-recomp/work/recompiled.so build/linux-recomp/$(if $(findstring MP,$(notdir $(GAME))),Sherman-recomp-EagleWatch.so,Sherman-recomp-RainbowSix.so)
.PHONY: linux-recomp

# ---- the Linux setup, an AppImage (Sherman-vX.XX-Linux-x86.AppImage): make linux-setup
# The setup (32-bit, as Sherman) carries Sherman and FFmpeg's libraries; appimagetool and the
# AppImage runtime (third_party/appimage, MIT) pack them.
LSETUP_C = src/third_party/lzma/LzmaDec.c src/third_party/lzma/Lzma2Dec.c src/third_party/tinf/tinflate.c \
           src/third_party/tinf/tinfzlib.c src/third_party/tinf/adler32.c src/third_party/tinf/crc32.c
LSETUP_O = $(patsubst src/third_party/%.c,build/linux/unpack/%.o,$(LSETUP_C))
LSETUP_APP = build/Sherman-v$(VERSION)-Linux-x86.AppImage
build/linux/unpack/%.o: src/third_party/%.c
	mkdir -p $(dir $@)
	$(LCC) $(LFLAGS_COMMON) -c $< -o $@
build/linux/sherman_icon.png: res/sherman.ico
	mkdir -p build/linux
	convert 'res/sherman.ico[7]' $@
build/linux/sherman-setup: src/common.h src/lang.cpp src/lang.h build/lang_tables.inc src/setup_linux.cpp src/setup_core.cpp src/setup_core.h src/discimage.cpp src/discimage.h src/setup_recomp.cpp src/gogsetup.cpp src/gogsetup.h src/gameimage.h \
                           build/linux/sherman_icon.png res/sherman_guy.bgra $(LSETUP_O) third_party/sdl3/linux-i686/libSDL3.a $(RECOMP_SRC) $(RECOMP_H)
	$(LCXX) $(LCXXFLAGS) -fexceptions -Ibuild -DSHERMAN_VERSION='"$(VERSION)"' src/setup_linux.cpp src/setup_core.cpp src/lang.cpp src/discimage.cpp src/setup_recomp.cpp $(RECOMP_SRC) src/gogsetup.cpp $(LSETUP_O) \
	    -o $@ -no-pie -static-libstdc++ -static-libgcc -Lthird_party/sdl3/linux-i686 -lSDL3 -ldl -lpthread -lm
	strip $@
$(LSETUP_APP): build/linux/sherman-setup build/linux/Sherman build/linux/sherman_icon.png third_party/ffmpeg/linux-i686/libavcodec.so.61 $(TCC_LINUX)
	rm -rf build/linux/AppDir
	mkdir -p build/linux/AppDir/usr/bin build/linux/AppDir/usr/share/sherman
	cp build/linux/sherman-setup build/linux/AppDir/usr/bin/
	strip -o build/linux/AppDir/usr/share/sherman/Sherman build/linux/Sherman
	cp third_party/ffmpeg/linux-i686/lib*.so.* build/linux/AppDir/usr/share/sherman/
	mkdir -p build/linux/AppDir/usr/share/sherman/tcc
	cp $(TCC_LINUX) third_party/tinycc/libtcc1.a third_party/tinycc/COPYING third_party/tinycc/COPYING.GPL-2 third_party/tinycc/README.txt build/linux/AppDir/usr/share/sherman/tcc/
	cp build/linux/sherman_icon.png build/linux/AppDir/sherman-setup.png
	printf '#!/bin/sh\nexec "$$(dirname "$$(readlink -f "$$0")")/usr/bin/sherman-setup" "$$@"\n' > build/linux/AppDir/AppRun
	chmod 755 build/linux/AppDir/AppRun
	printf '[Desktop Entry]\nType=Application\nName=Sherman Setup\nExec=sherman-setup\nIcon=sherman-setup\nCategories=Game;\nTerminal=false\n' > build/linux/AppDir/sherman-setup.desktop
	rm -f $@
	ARCH=x86_64 third_party/appimage/appimagetool-x86_64 --appimage-extract-and-run --no-appstream \
	    --runtime-file third_party/appimage/runtime-x86_64 build/linux/AppDir $@
linux-setup: $(LSETUP_APP)
.PHONY: linux-setup

# ---- TextureTool for Linux (32-bit, as Sherman; SDL3 built in): make linux-texturetool
LTOOL = build/TextureTool-v$(TOOL_VERSION)-Linux-x86
LTOOL_TINF = build/linux/unpack/tinf/tinflate.o build/linux/unpack/tinf/tinfzlib.o build/linux/unpack/tinf/adler32.o build/linux/unpack/tinf/crc32.o
$(LTOOL): src/texturetool_linux.cpp src/texturetool_core.cpp src/texturetool.h src/lang.cpp src/lang.h build/lang_tables.inc $(LTOOL_TINF) third_party/sdl3/linux-i686/libSDL3.a
	$(LCXX) $(LCXXFLAGS) -DTOOL_VERSION='"$(TOOL_VERSION)"' src/texturetool_linux.cpp src/texturetool_core.cpp src/lang.cpp $(LTOOL_TINF) \
	    -o $@ -no-pie -static-libstdc++ -static-libgcc -Lthird_party/sdl3/linux-i686 -lSDL3 -ldl -lpthread -lm
	strip $@
# ... as an AppImage (TextureTool-vX.X-Linux-x86.AppImage), as the setup is
LTOOL_APP = $(LTOOL).AppImage
$(LTOOL_APP): $(LTOOL) build/linux/sherman_icon.png
	rm -rf build/linux/ToolDir
	mkdir -p build/linux/ToolDir/usr/bin
	cp $(LTOOL) build/linux/ToolDir/usr/bin/sherman-texturetool
	cp build/linux/sherman_icon.png build/linux/ToolDir/sherman-texturetool.png
	printf '#!/bin/sh\nexec "$$(dirname "$$(readlink -f "$$0")")/usr/bin/sherman-texturetool" "$$@"\n' > build/linux/ToolDir/AppRun
	chmod 755 build/linux/ToolDir/AppRun
	printf '[Desktop Entry]\nType=Application\nName=Sherman TextureTool\nExec=sherman-texturetool\nIcon=sherman-texturetool\nCategories=Graphics;\nTerminal=false\n' > build/linux/ToolDir/sherman-texturetool.desktop
	rm -f $@
	ARCH=x86_64 third_party/appimage/appimagetool-x86_64 --appimage-extract-and-run --no-appstream \
	    --runtime-file third_party/appimage/runtime-x86_64 build/linux/ToolDir $@
linux-texturetool: $(LTOOL_APP)
.PHONY: linux-texturetool

# ---- the release zips (GitHub takes no .AppImage): make release
# Windows: the setup, TextureTool, README.txt (and its translations, LISEZMOI.txt and LIESMICH.txt)
# and TinyCC's licences; Linux: the same with the
# AppImages (the setup's, TextureTool's) in place of the Windows programs. Both go to build/release.
REL = build/release
# README.txt: dist/ here, the top of the folder in the source package (the translations beside it)
README_TXT = $(firstword $(wildcard dist/README.txt) README.txt)
README_TR = $(dir $(README_TXT))LISEZMOI.txt $(dir $(README_TXT))LIESMICH.txt
RELWIN = $(REL)/Sherman-v$(VERSION)-Windows-x86.zip
RELLIN = $(REL)/Sherman-v$(VERSION)-Linux-x86.zip
release: all $(LSETUP_APP) $(LTOOL_APP)
	rm -rf $(REL)/win $(REL)/lin $(RELWIN) $(RELLIN)
	mkdir -p $(REL)/win/TinyCC $(REL)/lin/TinyCC
	for d in win lin; do cp $(README_TXT) $(REL)/$$d/README.txt; cp $(README_TR) $(REL)/$$d/; \
	  cp third_party/tinycc/COPYING third_party/tinycc/COPYING.GPL-2 third_party/tinycc/README.txt $(REL)/$$d/TinyCC/; done
	cp $(SETUP) $(TOOL) $(REL)/win/
	cp -p $(LSETUP_APP) $(LTOOL_APP) $(REL)/lin/ && chmod +x $(REL)/lin/*.AppImage
	cd $(REL)/win && zip -qr -X ../$(notdir $(RELWIN)) .
	cd $(REL)/lin && zip -qr -X ../$(notdir $(RELLIN)) .
	@echo "release: $(RELWIN) $(RELLIN)"
.PHONY: release
