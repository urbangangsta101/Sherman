#define _GNU_SOURCE
#include "recomp_insntest.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <signal.h>
#include <setjmp.h>

static RcCpu g_in, g_out; static uint32_t g_fin, g_fout, g_hostesp;
static uint8_t g_fvals[8][16]; static uint8_t g_fsave[108]; static uint16_t g_cw = 0x27f; static int g_fdepth;
#define SCR_LO 0x1ff00000u
#define SCR_SZ 0x00200000u
static uint8_t* scratch_copy; static uint8_t* data_copy; static uint32_t data_lo, data_sz;
static uint8_t* res_scratch; static uint8_t* res_data;

static void load_image(const char* path) {
    FILE* f = fopen(path, "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* d = malloc(n); fread(d, 1, n, f); fclose(f);
    uint32_t pe = *(uint32_t*)(d + 0x3c); uint16_t ns = *(uint16_t*)(d + pe + 6), os = *(uint16_t*)(d + pe + 20);
    uint32_t base = *(uint32_t*)(d + pe + 24 + 28), size = *(uint32_t*)(d + pe + 24 + 56);
    if (mmap((void*)base, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED) { perror("mmap"); exit(1); }
    for (int k = 0; k < ns; k++) {
        uint8_t* s = d + pe + 24 + os + 40 * k;
        uint32_t va = *(uint32_t*)(s + 12), rs = *(uint32_t*)(s + 16), ro = *(uint32_t*)(s + 20), vs = *(uint32_t*)(s + 8);
        memcpy((void*)(base + va), d + ro, rs < vs || !vs ? rs : vs);
        if (!memcmp(s, ".data", 6)) { data_lo = base + va; data_sz = vs; }
    }
}

static uint32_t rnd32(void) { return ((uint32_t)rand() << 16) ^ (uint32_t)rand() ^ ((uint32_t)rand() << 30); }
static sigjmp_buf jb; static volatile int in_native;
static void onsig(int s) { (void)s; siglongjmp(jb, 1); }

static uint8_t* exe;
static void (*build(const RcTest* t))(void) {
    uint8_t* p = exe;
#define B(x) (*p++ = (uint8_t)(x))
#define D(x) do { uint32_t v_ = (uint32_t)(x); memcpy(p, &v_, 4); p += 4; } while (0)
    B(0x60);                                       // pushad
    B(0x89); B(0x25); D(&g_hostesp);               // mov [hostesp], esp
    if (t->x87) {
        B(0xdb); B(0xe3);                          // fninit
        B(0xd9); B(0x2d); D(&g_cw);                // fldcw [cw]
        for (int k = g_fdepth - 1; k >= 0; k--) { B(0xdb); B(0x2d); D(&g_fvals[k][0]); }   // fld tword
    }
    B(0xff); B(0x35); D(&g_fin); B(0x9d);          // push [fin]; popfd
    B(0xa1); D(&g_in.eax);
    B(0x8b); B(0x0d); D(&g_in.ecx); B(0x8b); B(0x15); D(&g_in.edx); B(0x8b); B(0x1d); D(&g_in.ebx);
    B(0x8b); B(0x2d); D(&g_in.ebp); B(0x8b); B(0x35); D(&g_in.esi); B(0x8b); B(0x3d); D(&g_in.edi);
    B(0x8b); B(0x25); D(&g_in.esp);
    memcpy(p, t->code, t->size); p += t->size;
    B(0x89); B(0x25); D(&g_out.esp);
    B(0x8b); B(0x25); D(&g_hostesp);
    B(0x9c); B(0x8f); B(0x05); D(&g_fout);         // pushfd; pop [fout]
    B(0xa3); D(&g_out.eax);
    B(0x89); B(0x0d); D(&g_out.ecx); B(0x89); B(0x15); D(&g_out.edx); B(0x89); B(0x1d); D(&g_out.ebx);
    B(0x89); B(0x2d); D(&g_out.ebp); B(0x89); B(0x35); D(&g_out.esi); B(0x89); B(0x3d); D(&g_out.edi);
    if (t->x87) { B(0xdd); B(0x35); D(g_fsave); }   // fnsave
    B(0x61); B(0xc3);
    return (void (*)(void))exe;
}

int main(int argc, char** argv) {
    load_image(argv[1]);
    int trials = argc > 2 ? atoi(argv[2]) : 64;
    if (mmap((void*)SCR_LO, SCR_SZ, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED) { perror("scratch"); return 1; }
    exe = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    scratch_copy = malloc(SCR_SZ); res_scratch = malloc(SCR_SZ);
    data_copy = malloc(data_sz); res_data = malloc(data_sz);
    memcpy(data_copy, (void*)data_lo, data_sz);
    srand(1234);
    for (uint32_t k = 0; k < SCR_SZ; k++) scratch_copy[k] = (uint8_t)rand();
    signal(SIGSEGV, onsig); signal(SIGFPE, onsig); signal(SIGBUS, onsig);
    int bad = 0, crashes = 0, total = 0;
    uint16_t cw = 0x27f; __asm__ __volatile__("fldcw %0" : : "m"(cw));
    for (int n = 0; n < rc_test_count; n++) {
        const RcTest* t = &rc_tests[n];
        int fails = 0, cr0 = crashes;
        for (int r = 0; r < trials; r++) {
            uint32_t* regs = &g_in.eax;
            for (int k = 0; k < 8; k++) {
                uint32_t bit = 1u << k;
                uint32_t v = rnd32();
                if (r < 8) v = (uint32_t[]){0, 1, 0xffffffffu, 0x80000000u, 0x7fffffffu, 0xff, 0x80, 0x7f}[(r + k) & 7];
                if (t->idx & bit) v = rnd32() & (k == 1 ? 63 : 255);
                if (t->ptr & bit) v = SCR_LO + 0x100000u + (rnd32() & 0x3fffu);
                regs[k] = v;
            }
            if (t->special == 2) g_in.edx = 0;
            if (t->special == 1) { g_in.edx = (rnd32() & 1) ? 0 : 0xffffffffu; if (g_in.edx) g_in.eax |= 0x80000000u; else g_in.eax &= 0x7fffffffu; }
            g_fin = (rnd32() & 0x8d5u) | 2u;      // CF PF AF ZF SF OF, DF clear
            g_fdepth = t->x87 ? 2 + (int)(rnd32() % 5) : 0;
            if (t->special >= 100 && g_fdepth < t->special - 100) g_fdepth = t->special - 100;
            static const double nice[] = {0.0, -0.0, 1.0, -1.0, 0.5, 3.14159, -2.75, 1e10, -1e-10, 123456.789, 0.1, 2.0, 1e300, -7.0};
            for (int k = 0; k < 8; k++) {
                long double v;
                uint32_t r = rnd32() % 4;
                if (r == 0) v = nice[rnd32() % 14];
                else if (r == 1) v = (long double)(int32_t)rnd32() / 65536.0L;
                else if (r == 2) v = ((long double)rnd32() / 4294967296.0L) * 2.0L - 1.0L;
                else v = (long double)(double)(float)(((long double)(int32_t)rnd32()) / 1000.0L);
                memset(g_fvals[k], 0, 16); memcpy(g_fvals[k], &v, 10);
            }
            void (*fn)(void) = build(t);
            // native
            memcpy((void*)SCR_LO, scratch_copy, SCR_SZ); memcpy((void*)data_lo, data_copy, data_sz);
            int crashed = 0;
            if (sigsetjmp(jb, 1)) { crashed = 1; __asm__ __volatile__("fldcw %0" : : "m"(cw)); }
            else fn();
            if (crashed) {
                // the inputs were invalid for this instruction (a divide error, an address): skip
                crashes++; continue;
            }
            RcCpu nat = g_out; uint32_t nf = g_fout;
            uint8_t nsave[108]; memcpy(nsave, g_fsave, 108);
            __asm__ __volatile__("fninit; fldcw %0" : : "m"(cw));
            memcpy(res_scratch, (void*)SCR_LO, SCR_SZ); memcpy(res_data, (void*)data_lo, data_sz);
            // lifted
            memcpy((void*)SCR_LO, scratch_copy, SCR_SZ); memcpy((void*)data_lo, data_copy, data_sz);
            RcCpu lc = g_in; lc.df = 0; uint32_t lf = g_fin;
            lc.ftop = (8 - g_fdepth) & 7; lc.fdepth = g_fdepth; lc.fcc = 0; lc.fcw = 0x27f;
            for (int k = 0; k < g_fdepth; k++) memcpy(&lc.st[(lc.ftop + k) & 7], g_fvals[k], 10);
            if (sigsetjmp(jb, 1)) { printf("LIFTED CRASH %s at %x (%s)\n", t->form, t->at, t->text); fails++; continue; }
            t->lifted(&lc, &lf);
            uint32_t mask = 0x8d5u & ~t->undef;
            int ok = 1;
            const char* nm[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
            for (int k = 0; k < 8; k++) if ((&lc.eax)[k] != (&nat.eax)[k]) { if (fails < 3) printf("  %s: %s %08x lifted %08x (in %08x)\n", t->text, nm[k], (&nat.eax)[k], (&lc.eax)[k], (&g_in.eax)[k]); ok = 0; }
            if ((lf & mask) != (nf & mask)) { if (fails < 3) printf("  %s: flags %03x lifted %03x (in %03x, eax %08x ecx %08x)\n", t->text, nf & mask, lf & mask, g_fin & 0x8d5, g_in.eax, g_in.ecx); ok = 0; }
            if (t->x87) {
                uint32_t nsw = *(uint16_t*)(nsave + 4), ntag = *(uint16_t*)(nsave + 8);
                uint32_t ntop = (nsw >> 11) & 7;
                int ndepth = 0; for (int k = 0; k < 8; k++) if (((ntag >> (2 * k)) & 3) != 3) ndepth++;
                if (ntop != lc.ftop || ndepth != (int)lc.fdepth) { if (fails < 3) printf("  %s: x87 top %u depth %d lifted %u %u\n", t->text, ntop, ndepth, lc.ftop, lc.fdepth); ok = 0; }
                else for (int k = 0; k < ndepth; k++) {
                    const uint8_t* nv = nsave + 28 + 10 * k; long double lv = lc.st[(lc.ftop + k) & 7];
                    if (memcmp(nv, &lv, 10)) { long double nn; memcpy(&nn, nv, 10); if (fails < 3) printf("  %s: st(%d) %.20Lg lifted %.20Lg\n", t->text, k, nn, lv); ok = 0; }
                }
                if (t->x87 == 2 && ((nsw & 0x4500u) != (lc.fcc & 0x4500u))) { if (fails < 3) printf("  %s: C0 C2 C3 %04x lifted %04x\n", t->text, nsw & 0x4500, lc.fcc & 0x4500); ok = 0; }
            }
            if (t->x87 == 3) { lc.eax &= ~0x0200u; nat.eax &= ~0x0200u; }    // (C1: not kept)
            if (memcmp(res_scratch, (void*)SCR_LO, SCR_SZ)) { if (fails < 3) printf("  %s: scratch memory differs\n", t->text); ok = 0; }
            if (memcmp(res_data, (void*)data_lo, data_sz)) { if (fails < 3) printf("  %s: game data differs\n", t->text); ok = 0; }
            if (!ok) fails++;
            total++;
        }
        if (crashes - cr0 > trials / 2) printf("MOSTLY CRASHED %s at %x: %s (%d)\n", t->form, t->at, t->text, crashes - cr0);
        if (fails) { printf("FAIL %s at %x: %s (%d of %d)\n", t->form, t->at, t->text, fails, trials); bad++; }
    }
    printf("%d tests, %d runs compared, %d failing tests, %d native crashes skipped\n", rc_test_count, total, bad, crashes);
    return bad != 0;
}
// stubs the lifted code may name
uint32_t rc_fsbase(RcCpu* c) { (void)c; return 0; }
void rc_call(RcCpu* c, uint32_t t) { (void)c; (void)t; abort(); }
void rc_unsupported(RcCpu* c, uint32_t at, const char* w) { (void)c; printf("unsupported %x %s\n", at, w); abort(); }
void rc_trap(RcCpu* c, uint32_t at) { (void)c; (void)at; abort(); }
void rc_divide_error(RcCpu* c, uint32_t at) { (void)c; (void)at; raise(SIGFPE); }
void rc_rdtsc(RcCpu* c) { (void)c; }
void rc_cpuid(RcCpu* c) { (void)c; }
