// Sherman - Stage 3: the recompiled code's helpers that need no more than the processor
// (string moves, the x87's operations). On i386 the x87 itself does the work, so the results
// are exactly the game's own.
#include "rc.h"
#include <math.h>

void rc_movs1(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n) {
    (void)c;
    // byte by byte forwards, as the processor does (overlapping copies behave the same)
    uint8_t* d = (uint8_t*)RC_P(*edi); const uint8_t* s = (const uint8_t*)RC_P(*esi);
    for (uint32_t k = 0; k < n; k++) d[k] = s[k];
    *esi += n; *edi += n;
}
void rc_movs4(RcCpu* c, uint32_t* esi, uint32_t* edi, uint32_t n) {
    (void)c;
    rc_u32* d = (rc_u32*)RC_P(*edi); const rc_u32* s = (const rc_u32*)RC_P(*esi);
    for (uint32_t k = 0; k < n; k++) d[k] = s[k];
    *esi += 4 * n; *edi += 4 * n;
}
void rc_stos1(uint32_t* edi, uint32_t v, uint32_t n) { memset((void*)RC_P(*edi), (int)(v & 0xff), n); *edi += n; }
void rc_stos4(uint32_t* edi, uint32_t v, uint32_t n) {
    rc_u32* d = (rc_u32*)RC_P(*edi);
    for (uint32_t k = 0; k < n; k++) d[k] = v;
    *edi += 4 * n;
}

#if defined(__i386__)
uint32_t rc_fsw(RcCpu* c) {
    uint16_t sw;
    __asm__ __volatile__("fnstsw %0" : "=a"(sw));
    return (uint32_t)(c->fcc | (c->ftop << 11) | (sw & 0x3fu));
}
void rc_fnclex(RcCpu* c) { (void)c; __asm__ __volatile__("fnclex"); }
fp_t RF80(uint32_t a) { fp_t v; memcpy(&v, (const void*)RC_P(a), 10); return v; }
void WF80(uint32_t a, fp_t v) { memcpy((void*)RC_P(a), &v, 10); }

void rc_fcom(RcCpu* c, fp_t a, fp_t b) {
    uint32_t cc;
    if (a != a || b != b) cc = 0x4500u;      // unordered: C3, C2, C0
    else if (a > b) cc = 0;
    else if (a < b) cc = 0x100u;
    else cc = 0x4000u;
    c->fcc = cc;                              // (C1 cleared)
}
void rc_fxam(RcCpu* c, fp_t v) {
    uint16_t sw;
    if (!c->fdepth) { c->fcc = 0x4100u; return; }        // empty: C3 and C0
    __asm__ __volatile__("fxam\n\tfnstsw %0" : "=a"(sw) : "t"(v));
    c->fcc = sw & 0x4700u;
}
void rc_fldcw(RcCpu* c, uint32_t cw) {
    c->fcw = cw & 0xffff;
    uint16_t w = (uint16_t)cw;
    __asm__ __volatile__("fldcw %0" : : "m"(w));
}
void rc_fninit(RcCpu* c) { c->ftop = 0; c->fdepth = 0; c->fcc = 0; rc_fldcw(c, 0x37f); }
int16_t rc_fist16(RcCpu* c, fp_t v) { (void)c; int16_t r; __asm__ __volatile__("fists %0" : "=m"(r) : "t"(v)); return r; }
int32_t rc_fist32(RcCpu* c, fp_t v) { (void)c; int32_t r; __asm__ __volatile__("fistl %0" : "=m"(r) : "t"(v)); return r; }
int64_t rc_fist64(RcCpu* c, fp_t v) { (void)c; return llrintl(v); }     // (fistp: the rounding the control word asks for)
fp_t rc_fabs(fp_t v) { __asm__("fabs" : "+t"(v)); return v; }
fp_t rc_fsqrt(fp_t v) { __asm__("fsqrt" : "+t"(v)); return v; }
fp_t rc_fsin(fp_t v) { __asm__("fsin" : "+t"(v)); return v; }
fp_t rc_fcos(fp_t v) { __asm__("fcos" : "+t"(v)); return v; }
int rc_fptan_inrange(fp_t v) { return v < 9223372036854775808.0L && v > -9223372036854775808.0L; }
fp_t rc_fptan(fp_t v) { fp_t one; __asm__("fptan" : "=t"(one), "=u"(v) : "0"(v)); return v; }
fp_t rc_fpatan(fp_t y, fp_t x) { fp_t r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
fp_t rc_fyl2x(fp_t y, fp_t x) { fp_t r; __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
fp_t rc_f2xm1(fp_t v) { __asm__("f2xm1" : "+t"(v)); return v; }
fp_t rc_fscale(fp_t v, fp_t s) { __asm__("fscale" : "+t"(v) : "u"(s)); return v; }
fp_t rc_frndint(RcCpu* c, fp_t v) { (void)c; __asm__("frndint" : "+t"(v)); return v; }
fp_t rc_fldpi(void) { fp_t v; __asm__("fldpi" : "=t"(v)); return v; }
fp_t rc_fldlg2(void) { fp_t v; __asm__("fldlg2" : "=t"(v)); return v; }
fp_t rc_fldl2e(void) { fp_t v; __asm__("fldl2e" : "=t"(v)); return v; }
// fprem: the partial remainder of a / b, its quotient's low bits and C2 (not finished) in fcc
fp_t rc_fprem(RcCpu* c, fp_t a, fp_t b) {
    uint16_t sw;
    __asm__ __volatile__("fprem\n\tfnstsw %1" : "+t"(a), "=a"(sw) : "u"(b));
    c->fcc = sw & 0x4700u;
    return a;
}
// fnsave / frstor: the x87's whole state in memory (108 bytes: control, status and tag words,
// the instruction and operand pointers, then st(0)..st(7)), as the processor writes it
static void SaveEnv(RcCpu* c, uint8_t* p);
void rc_fnsave(RcCpu* c, uint32_t a) {
    uint8_t* p = (uint8_t*)RC_P(a);
    memset(p, 0, 108);
    SaveEnv(c, p);
    for (int i = 0; i < 8; i++) memcpy(p + 28 + 10 * i, &c->st[(c->ftop + i) & 7], 10);
    __asm__ __volatile__("fnclex");
    rc_fninit(c);
}
// fnstenv / fldenv: the same without the registers (28 bytes); fnstenv then masks every exception
static void SaveEnv(RcCpu* c, uint8_t* p) {
    memset(p, 0, 28);
    uint16_t cw = (uint16_t)c->fcw, sw = (uint16_t)rc_fsw(c), tw = 0;
    for (int r = 0; r < 8; r++) if (((uint32_t)(r - (int)c->ftop) & 7) >= c->fdepth) tw |= (uint16_t)(3u << (2 * r));
    memcpy(p, &cw, 2); memcpy(p + 4, &sw, 2); memcpy(p + 8, &tw, 2);
}
void rc_fnstenv(RcCpu* c, uint32_t a) {
    SaveEnv(c, (uint8_t*)RC_P(a));
    rc_fldcw(c, c->fcw | 0x3fu);
}
void rc_fldenv(RcCpu* c, uint32_t a) {
    const uint8_t* p = (const uint8_t*)RC_P(a);
    uint16_t cw, sw, tw;
    memcpy(&cw, p, 2); memcpy(&sw, p + 4, 2); memcpy(&tw, p + 8, 2);
    c->ftop = (sw >> 11) & 7;
    c->fcc = sw & 0x4700u;
    uint32_t d = 0;
    while (d < 8 && ((tw >> (2 * ((c->ftop + d) & 7))) & 3) != 3) d++;
    c->fdepth = d;
    uint32_t env[7] = { cw, (uint32_t)(sw & 0x80ffu), 0xffffu, 0, 0, 0, 0 };
    __asm__ __volatile__("fldenv %0" : : "m"(env));
    c->fcw = cw;
}
void rc_frstor(RcCpu* c, uint32_t a) {
    const uint8_t* p = (const uint8_t*)RC_P(a);
    uint16_t cw, sw, tw;
    memcpy(&cw, p, 2); memcpy(&sw, p + 4, 2); memcpy(&tw, p + 8, 2);
    c->ftop = (sw >> 11) & 7;
    c->fcc = sw & 0x4700u;
    uint32_t d = 0;
    while (d < 8 && ((tw >> (2 * ((c->ftop + d) & 7))) & 3) != 3) d++;
    c->fdepth = d;
    for (int i = 0; i < 8; i++) { fp_t v = 0; memcpy(&v, p + 28 + 10 * i, 10); c->st[(c->ftop + i) & 7] = v; }
    // the processor's own: control word and exception flags (its stack stays empty: ours is in c)
    uint32_t env[7] = { cw, (uint32_t)(sw & 0x80ffu), 0xffffu, 0, 0, 0, 0 };
    __asm__ __volatile__("fldenv %0" : : "m"(env));
    c->fcw = cw;
}
#endif
