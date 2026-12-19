# Stage 3: the game's code recompiled

Stage 2 gave Sherman a Linux build that runs the game's original x86 code. Stage 3 turns that
code into C (a static recompilation), so that in the end the game no longer needs an x86
processor running its 1998 machine code.

## How it works

The recompiler is in the setup (`src/setup_recomp.cpp`, `src/recomp/`, C++): `x86dec.cpp`
decodes, `rc_analyze.cpp` finds the functions, `rc_lift.cpp` writes the C. It was first written
in Python (`tools/recomp/`, with Capstone for decoding), and the C++ is a port of it that gives
the same C byte for byte for all three games (Rainbow Six v1.04, Eagle Watch English/French and
German); its decoder was checked against Capstone at every byte offset of
Rainbow Six's code. The steps, as the Python has them (`tools/recomp/`):

- `pe.py` reads the game's image (sections, imports).
- `analyze.py` finds the functions: from the entry point, every call target, the pointers in the
  data (vtables, callback tables) and the code addresses the code itself pushes or stores
  (window procedures, thread procedures). Each candidate is tried as a whole (it and everything
  it reaches) and kept only if it decodes cleanly and overlaps nothing already found; a start must
  look like one (after padding or the end of a function, never on padding itself: data such as
  the text "nnn" looks like an address). Jump tables (MSVC's, also two-level with a byte index)
  are read to their bounds and marked as data, and the analysis runs again with them marked.
  Rainbow Six v1.04: 131,351 functions, 1,060,442 instructions, 210 jump tables, 85.9 % of the
  code section reached (the rest: padding, data in the code, and about 15 KB never referenced).
- `lift.py` writes each function as C: `void RCF_<address>(RcCpu* c)`. The registers are
  locals (written back around calls), memory is the game's own (the same addresses), flags are
  computed only where something reads them (liveness over the function), and the x87 works on
  `long double` (on x86 the x87 itself, so every result is the game's own, also in its
  single-precision mode). Calls between recompiled functions are direct C calls; anything else
  goes through `rc_call`. `gameaddrs.py` reads src/gameaddrs.h: the functions Sherman hooks stay
  original, and the call sites it redirects are followed at run time.
- `gen.py` writes the C files (about 90 of 1,500 functions each) and the table of functions.
- `insntest.py` checks the lifter against the processor: every form of instruction the game
  uses (by mnemonic and operand kinds; 789 tests: integer, string and x87) runs on random
  registers, flags, x87 stacks and memory both ways, and the registers, flags (those Intel
  defines), memory and x87 stack must come out the same. All pass.

The runtime (`src/recomp/`): `rc.h` (the registers, memory access, the x87 stack), `rc_ops.c`
(string moves, the x87's operations through the x87 itself) and `rc_runtime.cpp`, which runs the
recompiled code in place of the original on 32-bit x86: each recompiled function's entry in the
game's image gets a jump to a stub, so calls from anywhere (the game's own original code, Sherman,
pointers) arrive in the recompiled one. The recompiled code works on the game's own stack; its C
frames are on a stack of each thread's own. Calls to other code switch stacks and carry the x87
stack across (the C runtime's `_ftol` and friends take st(0)). A C++ exception or `longjmp` may
leave calls without their returning: each call is recorded with where it left the game's stack,
and a call that comes back finds its own record (the outermost one at or below the stack pointer
it comes back with); jumps into the middle of code (a catch's continuation) go to the original
code, which carries on from there.

## In the setup

After installing, the setup recompiles the player's own RainbowSix.exe (and RainbowSixMP.exe):
analysis (about 7 s), C (about 5 s; 108 MB, one file, every function `static`), then TinyCC
(`third_party/tinycc`, built by `tools/build_tcc.sh`, a program of its own the setup runs:
about 4 s) makes `Sherman-recomp-RainbowSix.so` (`-EagleWatch.so`) in Sherman's folder. Both
setups use TinyCC's i386 target, on Windows too (its Windows target keeps `long double` at 64
bits; the x87 code needs 80): the library is the same file on both, and Sherman loads it itself
(`rc_elf.cpp`: its segments, and relocations against its own symbols), on Windows and Linux.
`rc_module()` gives the game's timestamp and size (a library from another copy is not used), the
functions, and a `bind` that takes Sherman's table of functions (`RcRuntime`, `rc_abi.h`): the
library needs nothing from Sherman by name. Sherman runs the game only from it: the
setup stops if it cannot make it, and Sherman will not start without a library made from the
same copy of the game (`Refuse` in `rc_runtime.cpp`). `[Debug] RecompLibrary` names another file
(for testing); `RecompProfile=1` (Linux) logs where the game's thread spends its time every 5 s.

The C is made for TinyCC, which keeps every variable in memory (`GenOptions::fast`; `--slow`
gives the Python's C, line for line, to check the two against each other):
- registers: each instruction's C is read for the registers it mentions (written as a whole
  statement of its own, or read, or perhaps written); from that, forward, what may have changed
  since the last copy to the CPU state, and backward, what is read later. A call copies to the
  CPU state only what may have changed, and back only what is read later; the start reads only
  what is read before it is written.
- flags: an instruction whose flags nobody reads is plain C (`esi = (esi + 1u);`); a `cmp` or
  `test` whose flags only its conditional jump reads (with up to three `mov`/`lea` between that
  change nothing it compares) becomes the jump's own test (`if ((int32_t)(ecx) < (int32_t)(edx))`).
- x87: within a run of x87 instructions the stack's places are locals, `fxch` only renames them,
  and the changed places, the top and the depth go back at the run's end.
Rainbow Six's mission loads in about 1.9 s (it was 3.6 s; the original code 0.7 s, gcc -O1 1.3 s);
the library is 39 MB (it was 93 MB).

On Windows the thread state is in a TLS slot the system gives (`TlsAlloc`; the stubs read it
through the thread block at fs:), and a thread the game starts itself gets its state the first
time it enters recompiled code. On Linux it is the slot Sherman's own thread block keeps.

## Test builds

`make linux-recomp GAME=<RainbowSix.exe or RainbowSixMP.exe>` makes the library the setup would
(with `build/linux/sherman-recomp`, the setup's recompiler as a command) into
`build/linux-recomp/`. It contains the game's code and is for testing only: never part of a
release. Put it beside Sherman.ini; `RecompLibrary` names another file. `RecompFrom`/`RecompTo`
(hex) choose a range of functions and `RecompSkip` lists addresses to keep original (to find a
fault by halving: the Python `gen.py --no-direct` makes every call go through `rc_call`, so the
range decides).

## Progress

- In the setup: the analysis and lifter in C++ (the same C as the Python for all
  three games), TinyCC built for both setups, the library loaded by Sherman itself on Windows and
  Linux. The Windows setup (under Wine) makes the same libraries, byte for byte, as Linux. The
  regression mission gives the same saves with the recompiled code as with the original on
  Windows (Wine; mission load 4.4 s, original 1.4 s) and Linux (4.2 s, original 0.7 s).
  Eagle Watch: 131,341 of its 131,399 functions recompiled.
- the whole game recompiled. 131,290 of the 131,351 functions run recompiled (left
  original: 44 that are jumped into within their first five bytes, the 12 Sherman hooks, 5 with
  odd instructions); the regression mission gives the same saves as the original code
  (byte for byte) and loads in 1.3 s (1.0 s original). Faults found and fixed on the way: an
  indirect `call [esp+n]` reads its target before pushing the return address; code shared before
  a function's entry (the C runtime's string functions) must be entered at the entry; the
  x87 stack crosses calls to other code; data that looks like an address into padding is not
  a function.

## The whole game

Every function is recompiled. The functions Sherman hooks keep Sherman's jump at their entry
(calls to them reach Sherman's code); the trampolines Sherman's hooks go on through become jumps
to the recompiled functions (`RecompRedirectTrampoline`). Functions with a jump target in their
first five bytes are patched all the same: their original bytes never run. Places inside
functions that code may jump to (`Analysis::inner`: code addresses in immediates, such as the
continuation a catch block returns, and in the data) get entries of their own, and a function
that has such places registers its activation (`RcTry`, with a setjmp of its C frame) while it
runs: a jump to one of its places (`rc_jump`, from the C runtime's `_JumpToContinuation`) goes
back into that activation's C frame at that place, leaving what lies between, as the game's own
code leaves its frames. A jump from recompiled code to code outside the game (an import's thunk)
is a call whose return comes back. The Python prototype is no longer the reference: the C++
reads the image as Windows maps it (the GOG exe has code past `.text`'s VirtualSize).

## The original code left out

The setup recompiles first and then writes the game into Sherman with its instructions
replaced by 0xF4 (HLT, which user code cannot run: Sherman's fault handler stops with a
message naming the place). The generator records which bytes of the code section are
instructions (`GenStats::code`) and what instructions name as data there (memory operands,
whole jump tables and their index tables, immediates that point into an instruction);
`rc_retire.cpp` keeps: every byte that is not an instruction, instructions named as data (only
the first entry of MSVC's memmove tables, which lies in the jump before them: 64 bytes in
Rainbow Six, 79 in Eagle Watch), the first 16 bytes of the hooked functions (Sherman checks
them), the redirected call sites (the recompiled code follows their target), and any function
whose entry is not patched (none in either game). Each entry still gets its jump to the
recompiled code at start-up. The projection hook's trampoline now goes to the recompiled
function too (it ran the original code). The regression missions give the same saves.

## Catch continuations and atexit thunks

A catch block ends `mov eax, continuation; ret`; the continuation is code of the function the try
is in, often reached by nothing but the exception. The analysis used to take it for a function
of its own (69 of 114 in Rainbow Six), so a catch there went on in a separate C function and
returned into the exception dispatch. It now follows each function's exception data (the
handler thunk its prologue pushes, `mov eax, FuncInfo; jmp __CxxFrameHandler`, then the
FuncInfo's try blocks and catch blocks) and explores every continuation as part of that
function (an inner entry, reached through its activation). A word of the data that only looked
like an address, taken for a function over code an instruction names (Eagle Watch's atexit
thunk at 006e6f60), is now set aside and the analysis run again without it.

## Next

1. Faster still: pushes combined, flags of a comparison used by two jumps, the SEH frame's
   `fs:` base kept per function.
2. 64-bit and other processors: the game's memory at a base address, Sherman's functions called
   with their arguments read from the game's stack, the x87 on doubles.
