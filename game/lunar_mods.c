/* lunar_mods.c: Lunar gameplay mods, applied between frames (Easy on the Eyes).
 *
 * Phase 1: NONE yet. The Vay template patched code bytes at fixed Main RAM addresses
 * (calmer dash $FF391A, encounter refill $FF932C); those addresses mean nothing in Lunar,
 * so this file keeps only the interface and never writes RAM. Lunar's own movement /
 * enemy / battle options are found by measurement in Phase 6 (VayRecomp/game/vay_mods.c
 * is the pattern: guarded byte writes + variant native images, Normal = original). */
#include "lunar_mods.h"
#include <stdio.h>

void lunar_mods_init(void) { fprintf(stderr, "[LUNAR-MODS] no gameplay mods yet (Phase 1)\n"); }
void lunar_mods_set_calm_dash(int on) { (void)on; }
void lunar_mods_set_encounters(int level) { (void)level; }
void lunar_mods_frame(void) {}
void lunar_mods_report(void) {}
