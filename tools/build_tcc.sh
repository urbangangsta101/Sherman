#!/bin/sh
# Builds TinyCC for the setups from its source in third_party/tinycc (tinycc-<commit>.tar.gz):
#   third_party/tinycc/linux-i686/tcc   (32-bit Linux, static)
#   third_party/tinycc/win32/tcc.exe    (32-bit Windows, static; i686-w64-mingw32-gcc)
#   third_party/tinycc/libtcc1.a        (TinyCC's own run-time library, made by it)
# with Sherman's change (third_party/tinycc/sherman-regvars.patch) applied to the source.
# Both compilers make i386 ELF code (TinyCC's i386 target, not its Windows one: that keeps long
# double at 64 bits, and the recompiled x87 code needs 80); Sherman loads the library itself.
set -e
cd "$(dirname "$0")/.."
T=third_party/tinycc
SRC=$(ls $T/tinycc-*.tar.gz | head -n 1)
B=$(mktemp -d)
tar -xzf "$SRC" -C "$B"
S=$(ls -d "$B"/tinycc-*)
# Sherman's change: "register" variables in ebx, esi and edi (see the patch's own notes)
patch -p1 -d "$S" < $T/sherman-regvars.patch
cat > "$S/config.h" <<'CFG'
#define TCC_VERSION "0.9.28rc"
#define CC_NAME CC_gcc
#define GCC_MAJOR 13
#define GCC_MINOR 3
#define TCC_TARGET_I386 1
#define CONFIG_TRIPLET "i386-linux-gnu"
#define CONFIG_TCCDIR "."
#define CONFIG_TCC_PREDEFS 1
#define CONFIG_TCC_STATIC 1
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCC_BCHECK 0
CFG
(cd "$S" && gcc -DC2STR conftest.c -o c2str && ./c2str include/tccdefs.h tccdefs_.h)
gcc -m32 -O2 -s -static -DONE_SOURCE=1 -w "$S/tcc.c" -o $T/linux-i686/tcc -lm
i686-w64-mingw32-gcc -O2 -s -static -DONE_SOURCE=1 -w "$S/tcc.c" -o $T/win32/tcc.exe
$T/linux-i686/tcc -nostdinc -I"$S/include" -Dregister= -c "$S/lib/libtcc1.c" -o "$B/libtcc1.o"   # (its own "register" words: as before the change)
rm -f $T/libtcc1.a
$T/linux-i686/tcc -ar rcs $T/libtcc1.a "$B/libtcc1.o"
rm -rf "$B"
ls -l $T/linux-i686/tcc $T/win32/tcc.exe $T/libtcc1.a
