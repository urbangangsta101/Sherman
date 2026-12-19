// Sherman - Stage 3: what Sherman and the recompiled game (a library the setup makes with TinyCC)
// share: the registers, memory access, and the table of Sherman's functions the game's code
// calls. Self-contained (no system headers: the setup's compiler has none on a player's machine).
#ifndef RC_ABI_H
#define RC_ABI_H

#ifndef RC_HAVE_STDINT
typedef signed char int8_t;   typedef unsigned char uint8_t;
typedef short int16_t;        typedef unsigned short uint16_t;
typedef int int32_t;          typedef unsigned int uint32_t;
typedef long long int64_t;    typedef unsigned long long uint64_t;
typedef unsigned int uintptr_t;
#define INT32_MAX 2147483647
#define INT32_MIN (-INT32_MAX - 1)
#define INT64_MIN (-9223372036854775807LL - 1)
#endif

#define RC_ABI_VERSION 2

#if defined(__i386__)
typedef long double fp_t;          // the x87's own 80-bit values: the same results as the game's
#else
typedef double fp_t;
#endif

typedef struct RcCpu {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;   // 0x00..0x1c (the stubs use these places)
    uint32_t df;                                        // 0x20 direction flag
    uint32_t ftop;                                      // x87: the top of its stack (as the status word's TOP)
    uint32_t fdepth;                                    // how many values are on it
    uint32_t fcc;                                       // its condition bits (C0 0x100, C1 0x200, C2 0x400, C3 0x4000)
    uint32_t fcw;                                       // its control word (as the game set it)
    uint32_t pad;                                       // (fast C: the AC and ID flags, 0x40000 and 0x200000)
    fp_t st[8];
} RcCpu;

typedef void (*RcFn)(RcCpu*);

// a function with places inside it that a catch continues at: its activation, kept while it runs,
// so that such a continuation goes on in it (its C frame), as the game's own code does
typedef struct RcTry {
    uint32_t jb[6];                                     // rt->sj: ebx, esi, edi, ebp, esp, eip
    uint32_t fn, esp, target, ncalls, hostsp;
    struct RcTry* prev;
    RcCpu* c;
} RcTry;
typedef struct RcEntry { uint32_t addr; RcFn fn; } RcEntry;

// Sherman's functions, for the recompiled code
typedef struct RcRuntime {
    uint32_t size;                                      // sizeof (RcRuntime)
    void (*call)(RcCpu* c, uint32_t target);            // a call (the return address pushed already), or a jump to a function's start
    void (*jump)(RcCpu* c, uint32_t target);            // a jump anywhere
    uint32_t (*fsbase)(RcCpu* c);
    void (*unsupported)(RcCpu* c, uint32_t at, const char* what);
    void (*trap)(RcCpu* c, uint32_t at);
    void (*divide_error)(RcCpu* c, uint32_t at);
    void (*rdtsc)(RcCpu* c);
    void (*cpuid)(RcCpu* c);
    void (*movs1)(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n);
    void (*movs4)(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n);
    void (*stos1)(uint32_t* edi, uint32_t v, uint32_t n);
    void (*stos4)(uint32_t* edi, uint32_t v, uint32_t n);
    fp_t (*rf80)(uint32_t a);
    void (*wf80)(uint32_t a, fp_t v);
    void (*fcom)(RcCpu* c, fp_t a, fp_t b);
    void (*fxam)(RcCpu* c, fp_t v);
    void (*fldcw)(RcCpu* c, uint32_t cw);
    void (*fninit)(RcCpu* c);
    uint32_t (*fsw)(RcCpu* c);
    void (*fnclex)(RcCpu* c);
    int16_t (*fist16)(RcCpu* c, fp_t v);
    int32_t (*fist32)(RcCpu* c, fp_t v);
    int64_t (*fist64)(RcCpu* c, fp_t v);
    fp_t (*fabs_)(fp_t v);
    fp_t (*fsqrt)(fp_t v);
    fp_t (*fsin)(fp_t v);
    fp_t (*fcos)(fp_t v);
    int (*fptan_inrange)(fp_t v);
    fp_t (*fptan)(fp_t v);
    fp_t (*fpatan)(fp_t y, fp_t x);
    fp_t (*fyl2x)(fp_t y, fp_t x);
    fp_t (*f2xm1)(fp_t v);
    fp_t (*fscale)(fp_t v, fp_t s);
    fp_t (*frndint)(RcCpu* c, fp_t v);
    fp_t (*fldpi)(void);
    fp_t (*fldlg2)(void);
    fp_t (*fldl2e)(void);
    fp_t (*fprem)(RcCpu* c, fp_t a, fp_t b);
    void (*fnsave)(RcCpu* c, uint32_t a);
    void (*frstor)(RcCpu* c, uint32_t a);
    void (*fnstenv)(RcCpu* c, uint32_t a);
    void (*fldenv)(RcCpu* c, uint32_t a);
    int (*sj)(uint32_t* jb);                            // setjmp: 0, then the value a continuation comes back with
    void (*try_push)(RcCpu* c, RcTry* t, uint32_t fn);
    void (*try_pop)(RcTry* t);
} RcRuntime;

// what the library gives Sherman
typedef struct RcModule {
    uint32_t abi;                                       // RC_ABI_VERSION
    uint32_t gameStamp;                                 // the game's PE timestamp (which game it was made from)
    uint32_t gameSize;                                  // the game's image size
    uint32_t count; const RcEntry* fns;                 // the recompiled functions, by address
    uint32_t nall; const uint32_t* all;                 // every function's start
    uint32_t ninner; const RcEntry* inner;              // places inside functions with entries of their own (not patched)
    const uint32_t* innerParent;                        // ... the function each is in (0: a function too short to patch)
    void (*bind)(const RcRuntime* rt);
} RcModule;

#endif
