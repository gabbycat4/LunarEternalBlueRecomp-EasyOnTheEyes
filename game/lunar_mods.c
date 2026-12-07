/* lunar_mods.c: Lunar gameplay mods, applied between frames (Easy on the Eyes).
 *
 * RANDOM BATTLES (Dec 6, measured with LUNAR_RAMDIFF in the forest after the Destiny):
 * the party leader's field object keeps a step counter at offset $2F. While you walk it goes
 * down by 1 about every 4 frames (~100 at the start, 0x63-0x65), and at 0 a battle starts;
 * after the battle the game sets it again. The objects are 0xD0-byte slots in Word RAM
 * (array index $2C500 + n * $D0 seen: n = 0 and n = 3), and which slot is the leader
 * changes between maps, so the counter is found while you walk: the slot whose byte $2F
 * goes down by exactly 1 several steps in a row (2-8 frames apart, outside battles).
 * Half / Quarter / Eighth then put back 1 of 2 / 3 of 4 / 7 of 8 of those steps, so a
 * battle comes 2 / 4 / 8 times later. The step to 0 itself is never touched, and nothing
 * is written while no counter is found or in battles. Normal = never writes. */
#include "lunar_mods.h"
#include <stdio.h>

#define SLOT0  0x2C500u
#define SLOTSZ 0xD0u
#define NSLOT  24
#define FIRST  (-8)          /* slots from SLOT0 - 8 * SLOTSZ */
#define CNT    0x2Fu

static int s_level;
static int s_last[NSLOT], s_run[NSLOT], s_gap[NSLOT];
static int s_lock = -1;
static unsigned long long s_steps, s_put_back, s_locks;
static unsigned s_frame;
static int s_dash_on = 1, s_dashing;             /* world map dash, below */
static unsigned long long s_dash_frames, s_dash_starts;

void lunar_mods_init(void)
{
    for (int i = 0; i < NSLOT; ++i) s_last[i] = -1;
    fprintf(stderr, "[LUNAR-MODS] random battles: %s\n", s_level == 0 ? "Normal" : s_level == 1 ? "Half" : s_level == 2 ? "Quarter" : "Eighth");
}
void lunar_mods_set_calm_dash(int on) { (void)on; }
void lunar_mods_set_encounters(int level)
{
    if (level < 0) level = 0;
    if (level > 3) level = 3;
    if (level != s_level && s_frame)
        fprintf(stderr, "[LUNAR-MODS] random battles: %s\n", level == 0 ? "Normal" : level == 1 ? "Half" : level == 2 ? "Quarter" : "Eighth");
    s_level = level;
}
void lunar_mods_reset(void)
{
    for (int i = 0; i < NSLOT; ++i) { s_last[i] = -1; s_run[i] = 0; s_gap[i] = 0; }
    s_lock = -1;
}
void lunar_mods_frame(uint8_t *word, unsigned word_bytes, int in_battle)
{
    ++s_frame;
    if (!word || word_bytes < SLOT0 + (NSLOT + FIRST) * SLOTSZ) return;
    if (in_battle) { lunar_mods_reset(); return; }
    for (int i = 0; i < NSLOT; ++i) {
        unsigned at = SLOT0 + (unsigned)((i + FIRST) * (int)SLOTSZ) + CNT;
        int v = word[at], last = s_last[i];
        ++s_gap[i];
        if (last < 0 || v == last) { s_last[i] = v; continue; }
        if (v == last - 1) {
            if (i == s_lock) {
                ++s_steps;
                /* keep 1 step of every 2^level; never the step to 0 */
                if (s_level && last >= 2 && (s_steps & ((1u << s_level) - 1u)) != 0) {
                    word[at] = (uint8_t)last; v = last; ++s_put_back;
                }
            } else {
                s_run[i] = (s_gap[i] >= 2 && s_gap[i] <= 8) ? s_run[i] + 1 : 1;
                if (s_run[i] >= 6 && s_lock != i && last <= 0x80) {
                    s_lock = i; ++s_locks;
                    if (s_locks <= 20)
                        fprintf(stderr, "[LUNAR-MODS] step counter found: Word RAM +0x%05X (value %d)\n", at, v);
                }
            }
        } else {                       /* set again (after a battle, new map): find it again */
            s_run[i] = 0;
            if (i == s_lock) s_lock = -1;
        }
        s_gap[i] = 0;
        s_last[i] = v;
    }
}
void lunar_mods_report(void)
{
    if (s_dash_starts)
        fprintf(stderr, "[LUNAR-MODS] world map dash: used %llu times, %llu frames\n", s_dash_starts, s_dash_frames);
    if (s_steps || s_locks)
        fprintf(stderr, "[LUNAR-MODS] random battles %s: counter found %llu times, steps %llu, put back %llu\n",
                s_level == 0 ? "Normal" : s_level == 1 ? "Half" : s_level == 2 ? "Quarter" : "Eighth", s_locks, s_steps, s_put_back);
}

/* WORLD MAP DASH (Dec 6, measured with LUNAR_RAMDIFF: world map -> town -> world map):
 * PRG RAM $2E41E = the party's walking speed in pixels per frame: 1 on the world map, 2 in
 * towns and dungeons; the game also copies it into Word RAM ($29F23/25/27/29) when a map
 * loads. Those copies tell us we are on the world map (1) even while our own 2 is in
 * $2E41E. Dec 6 test: $2E41E alone moved only the party - the camera stayed at 1 and the
 * party walked off the screen - so the four Word RAM copies (camera/party) are set too. Holding B (Cross / keyboard X) on the world map sets $2E41E to 2 - town speed -
 * but only on a frame where the party stands on an even pixel (x $2E6C7, y $2E6C9), so it
 * still lands exactly on the map's grid. Letting go puts 1 back (any pixel is fine at 1).
 * If the copies stop saying "world map" (a town loads) the game owns the value again. */
static uint8_t s_dash_state;                  /* $2E41F when the dash started */
void lunar_mods_set_dash(int on) { s_dash_on = on != 0; }
static const unsigned dash_word[4] = { 0x29F23u, 0x29F25u, 0x29F27u, 0x29F29u };
static void dash_set(uint8_t *prg, uint8_t *word, uint8_t v)
{
    prg[0x2E41E] = v;
    for (int i = 0; i < 4; ++i) word[dash_word[i]] = v;
}
void lunar_mods_dash_frame(uint8_t *prg, unsigned prg_bytes, uint8_t *word, unsigned word_bytes, int held, int in_battle)
{
    if (!prg || !word || prg_bytes < 0x2E800u || word_bytes < 0x29F30u) return;
    if (s_dashing) {
        /* $2E41F drops to 0 while a map loads: the new map's speeds are the game's */
        if (prg[0x2E41F] != s_dash_state) { s_dashing = 0; return; }   /* a map load / another map */
        if (!held || !s_dash_on || in_battle) {
            if (prg[0x2E41E] == 2) dash_set(prg, word, 1);
            s_dashing = 0;
            return;
        }
        ++s_dash_frames;
        return;
    }
    /* Dec 6 (dash3): $2E41F = 4 on the first world map area, 5 past Takkar; 0 while a map loads.
     * Any loaded map counts; the dash ends when the value changes. */
    int world = prg[0x2E41E] == 1 && word[0x29F23] == 1 && word[0x29F25] == 1 && prg[0x2E41F] != 0;
    /* Dec 6 diagnosis (user: dash stopped working on the world map after Takkar): while B is
     * held and no dash starts, log the values the test looks at whenever they change (max 30). */
    if (held && s_dash_on && !in_battle && !world) {
        static unsigned last = 0xFFFFFFFFu, lines;
        unsigned key = (unsigned)prg[0x2E41E] | (unsigned)prg[0x2E41F] << 8 | (unsigned)word[0x29F23] << 16 | (unsigned)word[0x29F25] << 24;
        if (key != last && lines < 30) {
            last = key; ++lines;
            fprintf(stderr, "[LUNAR-MODS] dash not started: speed $2E41E=%u $2E41F=%u, Word RAM copies %u %u %u %u, x %u y %u\n",
                    prg[0x2E41E], prg[0x2E41F], word[0x29F23], word[0x29F25], word[0x29F27], word[0x29F29], prg[0x2E6C7], prg[0x2E6C9]);
        }
    }
    if (held && s_dash_on && world && !in_battle && !(prg[0x2E6C7] & 1) && !(prg[0x2E6C9] & 1)) {
        dash_set(prg, word, 2); s_dashing = 1; s_dash_state = prg[0x2E41F]; ++s_dash_starts;
        if (s_dash_starts <= 3) fprintf(stderr, "[LUNAR-MODS] world map dash: on (B held)\n");
    }
}
