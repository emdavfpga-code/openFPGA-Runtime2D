/* Random test of the save box against a simple model. */
#include "../pocket/gmrt/savebox.h"
#include <stdio.h>
int main(void) {
    static uint8_t mem[BOX_SIZE], ref[8][70000]; static int len[8]; Box b = { mem, 0 }; if (box_open(&b)) return puts("empty slot accepted"), 1; for (int i = 0; i < 8; i++) len[i] = -1; srand(1); int full = 0;
    for (int k = 0; k < 3000; k++) {
        char n[16]; int i = rand() % 8; snprintf(n, 16, "f%d", i); int op = rand() % 10;
        if (op < 6) { int l = rand() % 3 ? rand() % 3000 : rand() % 70000; static uint8_t d[70000]; for (int j = 0; j < l; j++) d[j] = (uint8_t)rand(); int tot = BOX_HEAD + 7 + l; for (int j = 0; j < 8; j++) if (j != i && len[j] >= 0) tot += len[j] + 7; int r = box_put(&b, n, d, (uint32_t)l); if (r != (tot > BOX_SIZE ? -1 : 0)) return puts("wrong answer from put"), 1; if (!r) { memcpy(ref[i], d, l); len[i] = l; } else full++; }
        else if (op < 7) { if (box_del(&b, n) != (len[i] >= 0 ? 0 : -1)) return puts("wrong answer from delete"), 1; len[i] = -1; }
        if (k % 10 == 0 && !box_open(&b)) return puts("reopen failed"), 1;
        for (int j = 0; j < 8; j++) { uint32_t z; snprintf(n, 16, "f%d", j); uint32_t p = box_find(&b, n, &z, 0); if ((p != 0) != (len[j] >= 0) || (p && ((int)z != len[j] || memcmp(mem + p, ref[j], z)))) return printf("file %d differs at step %d\n", j, k), 1; }
    }
    for (int k = 0; k < 20000; k++) { static uint8_t c[BOX_SIZE]; memcpy(c, mem, BOX_SIZE); Box x = { c, 0 }; c[rand() % 40] ^= 1 << rand() % 8; box_open(&x); uint32_t z; box_find(&x, "f1", &z, 0); }
    mem[b.n / 2] ^= 1; if (box_open(&b) || b.n != BOX_HEAD) return puts("damage not noticed"), 1; if (!full) return puts("the full case was never reached"), 1; puts("save box: 3000 random steps correct"); return 0;
}
