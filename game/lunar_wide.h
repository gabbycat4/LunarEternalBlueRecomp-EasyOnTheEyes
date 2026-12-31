/* Widescreen, the map beyond the 256 px picture (Dec 26 2026, step 4).
 * The game keeps the whole map in Word RAM and only draws a strip of it into video
 * memory. This module finds that map, proves against the picture's own tile tables that
 * it is the one on screen, and gives any tile of it. It never changes the game. */
#ifndef LUNAR_WIDE_H
#define LUNAR_WIDE_H
#include <stdint.h>
#include "machine.h"

enum { LUNAR_WIDE_SIDE = 71 };               /* 398 - 256 = 142: 71 px on each side */
typedef enum {
    LUNAR_WIDE_NONE = 0,                      /* no map in memory / not this kind of picture */
    LUNAR_WIDE_DIFFERENT,                     /* a map is there, but the picture shows something else */
    LUNAR_WIDE_COVERED,                       /* the map, with a text box or menu inside: the picture's edge is the map's */
    LUNAR_WIDE_EXACT                          /* every visible tile of both planes is the map's */
} LunarWideState;
typedef struct {
    LunarWideState state;
    int map_w, map_h;                         /* map size in px */
    int lo, hi;                               /* px from left to right that count as map: 0, map_w, or more past an end (also: ground that goes on) */
    int bot;                                  /* the same downwards: map_h, or more past the bottom */
    int x, y;                                 /* map px at the picture's top left */
    int cam_x, cam_y;                         /* the game's camera in Sub RAM (may be a frame ahead) */
    int cells, bad_b, bad_a;                  /* visible tiles, and how many differ */
    int ring_bad;                             /* of them in the first / last column or the last row */
    int bad_x0, bad_y0, bad_x1, bad_y1;       /* where, in tiles of the picture */
    int relearned;                            /* 1 = a new map or a new place in video memory */
} LunarWideFrame;

/* v = the video chip at the end of the picture; word / prg = memory after the frame. */
LunarWideState lunar_wide_find(const GVDP *v, const uint8_t *word, const uint8_t *prg, int width, int height,
                               LunarWideFrame *out);
/* Tile word of the map, ready for the video chip. plane 0 = B (ground), 1 = A. tx, ty in
 * 8 px tiles. Outside the map (see lo, hi): 0 and *inside = 0. */
uint16_t lunar_wide_tile(const uint8_t *word, int plane, int tx, int ty, int *inside);
/* Fingerprint of the picture's edge (first / last columns, last row, scroll; not the colours): as long
 * as it is the same, what lies beside the picture is still the same place. */
uint64_t lunar_wide_edge(const GVDP *v, int width, int height);
/* Battles (step 6): is the 272 x 256 background in memory the one in the video chip? Everything but
 * the boxes inside it must be the same. 1 = yes, 2 = not quite, but it was proven for this battle. */
enum { LUNAR_BATTLE_W = 272, LUNAR_BATTLE_H = 256 };
int  lunar_wide_battle(const GVDP *v, const uint8_t *word, int width, int height);
void lunar_wide_forget(void);                 /* after a save-state load */
/* Plane pixel bytes of the map as the video chip gives them (64 = opaque, 128 = high priority,
 * low 6 bits = colour) for w x h px from map px (x, y). Outside the map: 0. */
void lunar_wide_pixels(const GVDP *v, const uint8_t *word, int plane, int x, int y, int w, int h, uint8_t *out, int stride);

/* LUNAR_WIDE_CHECK=file.csv: one line per game frame; a, b = the picture's plane bytes. */
int  lunar_wide_check_on(void);
void lunar_wide_check(const SegaCDMachine *m, const GVDP *v, int width, int height, int field_ok,
                      const uint8_t *a, const uint8_t *b, int stride);
void lunar_wide_close(void);
#endif
