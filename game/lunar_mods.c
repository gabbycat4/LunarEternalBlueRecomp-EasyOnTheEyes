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
    if (s_steps || s_locks)
        fprintf(stderr, "[LUNAR-MODS] random battles %s: counter found %llu times, steps %llu, put back %llu\n",
                s_level == 0 ? "Normal" : s_level == 1 ? "Half" : s_level == 2 ? "Quarter" : "Eighth", s_locks, s_steps, s_put_back);
}
