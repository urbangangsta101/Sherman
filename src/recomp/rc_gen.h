// Sherman - Stage 3: the header of the recompiled game's C (written by the setup next to it).
// See rc_abi.h; the runtime's functions through the table Sherman binds.
#ifndef RC_GEN_H
#define RC_GEN_H
#include "rc_abi.h"

static const RcRuntime* rt;

#define RC_P(a) ((uintptr_t)(uint32_t)(a))
#define R8(a)  (*(uint8_t*)RC_P(a))
#define R16(a) (*(uint16_t*)RC_P(a))
#define R32(a) (*(uint32_t*)RC_P(a))
#define R64(a) (*(uint64_t*)RC_P(a))
#define W8(a, v)  (*(uint8_t*)RC_P(a) = (uint8_t)(v))
#define W16(a, v) (*(uint16_t*)RC_P(a) = (uint16_t)(v))
#define W32(a, v) (*(uint32_t*)RC_P(a) = (uint32_t)(v))
#define W64(a, v) (*(uint64_t*)RC_P(a) = (uint64_t)(v))
#define RF32(a) (*(float*)RC_P(a))
#define RF64(a) (*(double*)RC_P(a))
#define WF32(a, v) (*(float*)RC_P(a) = (v))
#define WF64(a, v) (*(double*)RC_P(a) = (v))

#define SAVE do { c->eax = eax; c->ecx = ecx; c->edx = edx; c->ebx = ebx; c->esp = esp; c->ebp = ebp; c->esi = esi; c->edi = edi; } while (0)
#define LOAD do { eax = c->eax; ecx = c->ecx; edx = c->edx; ebx = c->ebx; esp = c->esp; ebp = c->ebp; esi = c->esi; edi = c->edi; } while (0)

#define ST(k) (c->st[(c->ftop + (k)) & 7])
#define FPUSH(v) do { fp_t _v = (v); c->ftop = (c->ftop - 1) & 7; c->st[c->ftop] = _v; c->fdepth++; } while (0)
#define FPOP do { c->ftop = (c->ftop + 1) & 7; c->fdepth--; } while (0)
#define FSW rt->fsw(c)
#define FCOM(a, b) rt->fcom(c, (a), (b))

static uint32_t rc_parity(uint32_t v) { v &= 0xffu; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return (~v) & 1u; }

#define rc_call(c, t) rt->call(c, t)
#define rc_jump(c, t) rt->jump(c, t)
#define rc_fsbase(c) rt->fsbase(c)
#define rc_unsupported(c, a, w) rt->unsupported(c, a, w)
#define rc_trap(c, a) rt->trap(c, a)
#define rc_divide_error(c, a) rt->divide_error(c, a)
#define rc_rdtsc(c) rt->rdtsc(c)
#define rc_cpuid(c) rt->cpuid(c)
#define rc_movs1(c, s, d, n) rt->movs1(c, s, d, n)
#define rc_movs4(c, s, d, n) rt->movs4(c, s, d, n)
#define rc_stos1(d, v, n) rt->stos1(d, v, n)
#define rc_stos4(d, v, n) rt->stos4(d, v, n)
#define RF80(a) rt->rf80(a)
#define WF80(a, v) rt->wf80(a, v)
#define rc_fxam(c, v) rt->fxam(c, v)
#define rc_fldcw(c, w) rt->fldcw(c, w)
#define rc_fninit(c) rt->fninit(c)
#define rc_fnclex(c) rt->fnclex(c)
#define rc_fist16(c, v) rt->fist16(c, v)
#define rc_fist32(c, v) rt->fist32(c, v)
#define rc_fist64(c, v) rt->fist64(c, v)
#define rc_fabs(v) rt->fabs_(v)
#define rc_fsqrt(v) rt->fsqrt(v)
#define rc_fsin(v) rt->fsin(v)
#define rc_fcos(v) rt->fcos(v)
#define rc_fptan_inrange(v) rt->fptan_inrange(v)
#define rc_fptan(v) rt->fptan(v)
#define rc_fpatan(y, x) rt->fpatan(y, x)
#define rc_fyl2x(y, x) rt->fyl2x(y, x)
#define rc_f2xm1(v) rt->f2xm1(v)
#define rc_fscale(v, s) rt->fscale(v, s)
#define rc_frndint(c, v) rt->frndint(c, v)
#define rc_fldpi() rt->fldpi()
#define rc_fldlg2() rt->fldlg2()
#define rc_fldl2e() rt->fldl2e()
#define rc_fprem(c, a, b) rt->fprem(c, a, b)
#define rc_fnsave(c, a) rt->fnsave(c, a)
#define rc_frstor(c, a) rt->frstor(c, a)
#define rc_fnstenv(c, a) rt->fnstenv(c, a)
#define rc_fldenv(c, a) rt->fldenv(c, a)

#if defined(_WIN32)
#define RC_EXPORT __declspec(dllexport)
#else
#define RC_EXPORT
#endif
#endif
