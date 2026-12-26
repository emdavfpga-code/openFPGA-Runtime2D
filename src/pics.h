/* The picture file of a game (NAMEpic.dat), made on the PC by tools/addgame.py: every picture of the texture pages on its own, packed so that
 * it unpacks fast. Without it whole pages are unpacked from data.win. Layout: docs/companion-file.md. Included by gfx_int.h. */
#ifndef PICS_H
#define PICS_H
#define PIC_WIDE 1          /* more than 256 colours: RGB565, then alpha */
#define PIC_CLEAR 2         /* wide only: there is alpha */
#define PIC_PLAIN 4         /* not packed */
typedef struct { uint16_t w, h; uint32_t cell, ncell, of, nof; } PicPage;
typedef struct { uint16_t x, y, w, h; uint32_t pos, zn; uint16_t npal, flags; } PicCell;     /* pos: from the start of the data; there are npal colours, then zn bytes */
typedef struct { Gfx *G; int (*rd)(void *, uint32_t, void *, uint32_t); void *f; uint32_t base, held, npage, ncell, nof; const PicPage *page; const PicCell *cell; const CellOf *of; uint8_t *mem, *data, *bad; } Pics;
#endif
