/* The companion file of a game (NAME.dat), made on the PC by tools/addgame.py: the game's extra files, its sounds as 4-bit ADPCM, and
 * settings. Optional: without it a game runs from data.win alone. Layout: docs/companion-file.md */
#ifndef PAK_H
#define PAK_H
#include <stdint.h>
#include <stddef.h>
typedef struct {
    int32_t group, audio;                           /* audio group and number in it; group -1: a sound file, found by its name */
    uint32_t name, pos, bytes, len, rate;           /* pos: in the file; len: frames */
    uint16_t ch, align, spb, flags;                 /* IMA ADPCM as in WAV files: bytes and frames per block */
} PakSnd;
#define PAK_BLOCKS 32                               /* long sounds are read in pieces of this many blocks */
typedef struct Pak {
    int (*rd)(void *, uint32_t, void *, uint32_t); void *f;     /* 0 = ok */
    uint32_t nfile, nlazy, nsnd, game, fxpos, fxbytes, held;    /* game: size of data.win; fx: the short sounds lie together; held: bytes in memory */
    const struct PakFile { uint32_t name, at, zn, n; } *file; const struct PakText { uint32_t at, zn, n; } *lazy; const PakSnd *snd;
    const char *names; const uint8_t *blob; uint8_t *mem; char *conf; const char *err; unsigned opened;
} Pak;
int pak_open(Pak *p, int (*rd)(void *, uint32_t, void *, uint32_t), void *f, uint32_t game);        /* 0 = ok, else p->err */
uint8_t *pak_file(Pak *p, const char *name, uint32_t *len);     /* unpacked, with a zero behind it, to be freed by the caller; 0 = not there */
int pak_text(Pak *p, unsigned id, char *dst, uint32_t *n);      /* a text that was moved out of a file; dst 0: only its length. 1 = ok */
const char *pak_conf(Pak *p, const char *key);                  /* a setting, 0 = not set; valid until the next call */
int pak_conf_has(Pak *p, const char *key, const char *word);    /* is word in the comma separated list? */
const PakSnd *pak_sound(Pak *p, int group, int audio), *pak_stream(Pak *p, const char *name); int pak_group(Pak *p, int group);
#endif
