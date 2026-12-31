/* Random numbers from 53 random bits r. The value is always that of the plain formula in doubles, (r / 2^53) * n and so on. The Pocket's CPU has no
 * doubles and works them out in software, so its build uses whole numbers, and the formula itself only where rounding could make a difference.
 * Included by builtins.c. */
static __attribute__((noinline)) gm_real rnd_between_d(uint64_t r, gm_real a, gm_real d) { return (gm_real)(a + (double)r / 9007199254740992.0 * d); }
static __attribute__((noinline)) double rnd_floor_d(uint64_t r, double n) { return floor((double)r / 9007199254740992.0 * n); }
#ifdef GM_REAL32
static inline int rnd_pick(uint64_t r, int n) {                 /* the whole part of r / 2^53 * n */
    if ((unsigned)n >> 24) return (int)rnd_floor_d(r, n);
    uint64_t lo = (uint64_t)(uint32_t)r * (uint32_t)n, hi = (uint64_t)((uint32_t)(r >> 32) * (uint64_t)(uint32_t)n) + (lo >> 32);     /* the product is hi * 2^32 + the low half of lo */
    if (((uint32_t)hi & 0x1FFFFF) == 0x1FFFFF) return (int)rnd_floor_d(r, n);        /* so close to the next number that the double may be it */
    return (int)(hi >> 21);
}
static inline gm_real rnd_upto(uint64_t r, double l, double n) {
    gm_real fl = (gm_real)l, fn = (gm_real)n; if (fn == n && fl == l && fn > 0 && fn < 8388608.0f && fl > -8388608.0f && fl < 8388608.0f) return fl + (gm_real)rnd_pick(r, (int)fn);
    return (gm_real)(l + rnd_floor_d(r, n));
}
static gm_real rnd_between(uint64_t r, gm_real a, gm_real d) {  /* a + r / 2^53 * d, in whole numbers of 2^(e - 36), e = the larger exponent */
    union { float f; uint32_t u; } A = { a }, D = { d }; int ea = A.u >> 23 & 255, ed = D.u >> 23 & 255, e; if (ed < 64 || ed > 190 || (ea ? ea < 64 || ea > 190 : A.u << 1)) return rnd_between_d(r, a, d);
    uint32_t ma = ea ? (A.u & 0x7FFFFF) | 0x800000 : 0, md = (D.u & 0x7FFFFF) | 0x800000; e = ea > ed ? ea : ed;
    int64_t s = (int64_t)(((uint64_t)md * (uint32_t)(r >> 32) << 15) + ((uint64_t)md * (uint32_t)r >> 17)), t = (int64_t)((uint64_t)ma << 36);
    if (e - ed > 40 || (ea && e - ea > 40)) return rnd_between_d(r, a, d);
    s >>= e - ed; if (ea) t >>= e - ea; if (D.u >> 31) s = -s; if (A.u >> 31) t = -t; s += t;
    uint32_t sign = 0; if (s < 0) { s = -s; sign = 0x80000000u; } if (s >> 36 == 0) return rnd_between_d(r, a, d);
    int k = 40 - __builtin_clzll((uint64_t)s); int64_t half = (int64_t)1 << (k - 1), low = s & (2 * half - 1), off = low - half; if (off > -1024 && off < 1024) return rnd_between_d(r, a, d);     /* near the middle of two floats */
    union { uint32_t u; float f; } R = { sign | (((uint32_t)(e - 36 + k) << 23) + (uint32_t)(s >> k) - 0x800000u + (off > 0)) }; return R.f;
}
#else
static inline int rnd_pick(uint64_t r, int n) { return (int)rnd_floor_d(r, n); }
static inline gm_real rnd_upto(uint64_t r, double l, double n) { return (gm_real)(l + rnd_floor_d(r, n)); }
static inline gm_real rnd_between(uint64_t r, gm_real a, gm_real d) { return rnd_between_d(r, a, d); }
#endif
