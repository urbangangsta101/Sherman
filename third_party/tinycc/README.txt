TinyCC (Tiny C Compiler) - https://repo.or.cz/tinycc.git
Version 0.9.28rc, commit 6b8bc7fc03fc49d4bbf85bf675b17a3eba4ff634 (15 December 2026).
Licence: GNU Lesser General Public License 2.1 (COPYING, beside this file). Its run-time library
(lib/libtcc1.c, built into libtcc1.a) is under the GNU General Public License 2 or later with the
"runtime" exception (COPYING.GPL-2; the exception is in libtcc1.c's header): code linked with it,
such as the recompiled game, is under no restriction from it.
Its complete source, as used: tinycc-6b8bc7f.tar.gz (beside this file, in Sherman's source).

Sherman's setup uses it to compile the recompiled game it makes from your own copy of Rainbow
Six (and Eagle Watch) into Sherman-recomp-RainbowSix.so (Sherman-recomp-EagleWatch.so). It is a
program of its own that the setup runs; nothing of it is linked into Sherman or the setup.

The programs here (linux-i686/tcc, win32/tcc.exe) and its run-time library (libtcc1.a) were built
from that source by Sherman's tools/build_tcc.sh: TinyCC's i386 target, with these settings
(config.h): CONFIG_TCC_STATIC, CONFIG_TCC_PREDEFS, no backtrace or bounds checking, and one change
of Sherman's (sherman-regvars.patch, beside this file, in Sherman's source): up to three
"register" variables of a function are kept in the processor's ebx, esi and edi registers in
place of memory, which makes the recompiled game faster. The patch describes it in full.
