/* saves like DELTARUNE's: many text files of mostly zeros, more than fits unpacked. Also damaged packed data */
#include <stdio.h>
#include <stdlib.h>
#include "../pocket/gmrt/savebox.h"
int main(void) {
    static uint8_t mem[BOX_SIZE], c[BOX_SIZE]; static char *ref[24]; static uint32_t len[24]; Box b = { mem, 0 }; box_open(&b); srand(7); int packed = 0, refused = 0; char n[24]; uint32_t most = 0;
    for (int k = 0; k < 3000; k++) {
        int i = rand() % 24; snprintf(n, sizeof n, "filech%d_%d", i / 5 + 1, i % 5); int op = rand() % 10;
        if (op == 0) { if (box_del(&b, n) != (ref[i] ? 0 : -1)) return puts("wrong answer from delete"), 1; free(ref[i]); ref[i] = 0; }
        else {
            uint32_t m = 0, lines = rand() % 14 ? 9000 + rand() % 3000 : 0; char *t = malloc(140000); int r = rand() % 40 ? 60 : 1; for (uint32_t j = 0; j < lines; j++) m += (uint32_t)(rand() % r ? sprintf(t + m, "0\r\n") : sprintf(t + m, " %d.%d\r\n", rand() % 9999, rand() % 99));
            if (box_put(&b, n, t, m)) { free(t); refused++; } else { free(ref[i]); ref[i] = t; len[i] = m; }
        }
        uint32_t total = 0; if (k % 16 == 0 && !box_open(&b)) return puts("reopen failed"), 1;
        for (int j = 0; j < 24; j++) { snprintf(n, sizeof n, "filech%d_%d", j / 5 + 1, j % 5); uint32_t z = 0; uint8_t *d = box_get(&b, n, &z); if (!d != !ref[j] || (d && (z != len[j] || memcmp(d, ref[j], z)))) return printf("file %s is wrong at step %d\n", n, k), 1; if (d) total += z; free(d); }
        if (total > BOX_SIZE) packed++; if (total > most) most = total;
    }
    for (int k = 0; k < 30000; k++) { uint32_t p = 12 + (uint32_t)rand() % (b.n - 12), z; memcpy(c, mem, b.n); Box x = { c, b.n }; c[p] ^= (uint8_t)(1 << rand() % 8); snprintf(n, sizeof n, "filech%d_%d", rand() % 5 + 1, rand() % 5); free(box_get(&x, n, &z)); }
    if (!packed) return puts("never more than fits unpacked"), 1; printf("packed saves: 3000 steps, up to %u KB of files in 256 KB, refused %d, 30000 damaged boxes\n", most / 1024, refused); return 0;
}
