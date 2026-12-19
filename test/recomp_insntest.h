#include "../src/recomp/rc.h"
typedef struct RcTest { const char* form; uint32_t at; const char* text; const uint8_t* code; int size;
    void (*lifted)(RcCpu*, uint32_t*); uint32_t undef, ptr, idx; int special, x87; } RcTest;
extern const RcTest rc_tests[]; extern const int rc_test_count;
