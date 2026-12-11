/* what 3dsrecomp's recomp.h needs from GCC that TinyCC lacks (docs/CTR_RUNTIME.md); passed with -include */
#define __builtin_bswap32(x) prm_bswap32(x)
#define __builtin_clz(x) prm_clz(x)
static unsigned prm_bswap32(unsigned v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }
static int prm_clz(unsigned v) { int n = 0; if (!v) return 32; /* ARM clz of 0; gcc's builtin leaves it undefined */ while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
