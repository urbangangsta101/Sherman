// Sherman - Stage 3: the runtime of the game's recompiled code (tools/recomp/lift.py makes it).
//
// A recompiled function is   void RCF_<address>(RcCpu* c)   working on the game's registers, its
// own stack and memory (the same addresses as the original code: the image stays where it is),
// and an x87 stack kept in c. Calls go between recompiled functions directly; anything else
// (Sherman, the system, game code not recompiled) through rc_call.
#pragma once
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RC_HAVE_STDINT
#include "rc_abi.h"

typedef uint8_t  __attribute__((may_alias)) rc_u8;
typedef uint16_t __attribute__((may_alias, aligned(1))) rc_u16;
typedef uint32_t __attribute__((may_alias, aligned(1))) rc_u32;
typedef uint64_t __attribute__((may_alias, aligned(1))) rc_u64;
typedef float    __attribute__((may_alias, aligned(1))) rc_f32;
typedef double   __attribute__((may_alias, aligned(1))) rc_f64;

#define RC_P(a) ((uintptr_t)(uint32_t)(a))
#define R8(a)  (*(rc_u8*)RC_P(a))
#define R16(a) (*(rc_u16*)RC_P(a))
#define R32(a) (*(rc_u32*)RC_P(a))
#define R64(a) (*(rc_u64*)RC_P(a))
#define W8(a, v)  (*(rc_u8*)RC_P(a) = (uint8_t)(v))
#define W16(a, v) (*(rc_u16*)RC_P(a) = (uint16_t)(v))
#define W32(a, v) (*(rc_u32*)RC_P(a) = (uint32_t)(v))
#define W64(a, v) (*(rc_u64*)RC_P(a) = (uint64_t)(v))
#define RF32(a) (*(rc_f32*)RC_P(a))
#define RF64(a) (*(rc_f64*)RC_P(a))
#define WF32(a, v) (*(rc_f32*)RC_P(a) = (v))
#define WF64(a, v) (*(rc_f64*)RC_P(a) = (v))
fp_t RF80(uint32_t a);
void WF80(uint32_t a, fp_t v);

#define SAVE do { c->eax = eax; c->ecx = ecx; c->edx = edx; c->ebx = ebx; c->esp = esp; c->ebp = ebp; c->esi = esi; c->edi = edi; } while (0)
#define LOAD do { eax = c->eax; ecx = c->ecx; edx = c->edx; ebx = c->ebx; esp = c->esp; ebp = c->ebp; esi = c->esi; edi = c->edi; } while (0)

#define ST(k) (c->st[(c->ftop + (k)) & 7])
#define FPUSH(v) do { fp_t _v = (v); c->ftop = (c->ftop - 1) & 7; c->st[c->ftop] = _v; c->fdepth++; } while (0)
#define FPOP do { c->ftop = (c->ftop + 1) & 7; c->fdepth--; } while (0)
#define FSW rc_fsw(c)
uint32_t rc_fsw(RcCpu* c);         // the status word: the condition bits and TOP kept here, the exception bits the processor's own
void rc_fnclex(RcCpu* c);
#define FCOM(a, b) rc_fcom(c, (a), (b))

static inline uint32_t rc_parity(uint32_t v) { v &= 0xffu; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return (~v) & 1u; }   // PF: an even number of bits set in the low byte

uint32_t rc_fsbase(RcCpu* c);
void rc_call(RcCpu* c, uint32_t target);            // a call (the return address is pushed already), or a jump to a function's start
void rc_jump(RcCpu* c, uint32_t target);            // a jump anywhere (a function's start, or into one: a C++ catch's continuation)
int rc_is_function(uint32_t a);                     // (all the game's functions, recompiled or not)
void rc_unsupported(RcCpu* c, uint32_t at, const char* what) __attribute__((noreturn));
void rc_trap(RcCpu* c, uint32_t at) __attribute__((noreturn));
void rc_divide_error(RcCpu* c, uint32_t at) __attribute__((noreturn));
void rc_rdtsc(RcCpu* c);
void rc_cpuid(RcCpu* c);
void rc_movs1(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n);
void rc_movs4(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n);
void rc_stos1(uint32_t* edi, uint32_t v, uint32_t n);
void rc_stos4(uint32_t* edi, uint32_t v, uint32_t n);

void rc_fcom(RcCpu* c, fp_t a, fp_t b);
void rc_fxam(RcCpu* c, fp_t v);
void rc_fldcw(RcCpu* c, uint32_t cw);
void rc_fninit(RcCpu* c);
int16_t rc_fist16(RcCpu* c, fp_t v);
int32_t rc_fist32(RcCpu* c, fp_t v);
int64_t rc_fist64(RcCpu* c, fp_t v);
fp_t rc_fabs(fp_t v);
fp_t rc_fsqrt(fp_t v);
fp_t rc_fsin(fp_t v);
fp_t rc_fcos(fp_t v);
fp_t rc_fptan(fp_t v);
int rc_fptan_inrange(fp_t v);      // |v| < 2^63 (else fptan leaves it, and sets C2)
fp_t rc_fpatan(fp_t y, fp_t x);
fp_t rc_fyl2x(fp_t y, fp_t x);
fp_t rc_f2xm1(fp_t v);
fp_t rc_fscale(fp_t v, fp_t s);
fp_t rc_frndint(RcCpu* c, fp_t v);
fp_t rc_fldpi(void);
fp_t rc_fldlg2(void);
fp_t rc_fldl2e(void);
fp_t rc_fprem(RcCpu* c, fp_t a, fp_t b);
void rc_fnsave(RcCpu* c, uint32_t a);
void rc_frstor(RcCpu* c, uint32_t a);
void rc_fnstenv(RcCpu* c, uint32_t a);
void rc_fldenv(RcCpu* c, uint32_t a);

#ifdef __cplusplus
}
#endif
