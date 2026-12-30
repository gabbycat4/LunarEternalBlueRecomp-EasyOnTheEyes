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
#include <stdlib.h>
#include <string.h>
#include "segacd_coordinator.h"
#include "video/genesis_bus.h"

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

static void disc_guard_install(void);           /* end of this file */
void lunar_mods_init(void)
{
    disc_guard_install();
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
static unsigned long long s_busy_frames;
static unsigned long long s_statue_found;
static unsigned long long s_disc_stale;
void lunar_mods_report(void)
{
    if (s_disc_stale) fprintf(stderr, "[LUNAR-DISC] leftover sectors refused: %llu\n", s_disc_stale);
    if (s_statue_found) fprintf(stderr, "[LUNAR-MODS] healing statues: event found in %llu maps\n", s_statue_found);
    if (s_busy_frames) fprintf(stderr, "[LUNAR-MODS] busy areas: Sub CPU faster in %llu walking frames\n", s_busy_frames);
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

/* BUSY AREAS (Dec 27, bugs-1227-2159: the carnival). The game's logic runs on the Sub CPU. With a
 * long party and many people it does not finish in time, and the whole game skips a frame: the map
 * moved 2,2,0,2,2,2,0 instead of 2,2,2,2 (20 % of the walking frames; the real console does the same).
 * Measured from her state 6: Sub CPU at 200 % -> 1 skipped frame in 57 (Main CPU at 150 %: no change).
 * So the Sub CPU runs at 200 % while the player walks: a direction held in the last 30 frames, no
 * battle. Everything else (story scenes, voices, movies, battles) keeps the original timing.
 * PRG $1D69A-$1D6B4 = the loops that wait until the Main CPU hands over the Word RAM; checked, because
 * the code there could be another program. LUNAR_BUSY=percent (100 = off) wins over the menu. */
#define WAIT_FIRST 0x1D69Au
#define WAIT_LAST  0x1D6B4u
static int s_busy_on = 1, s_busy_env = -1, s_busy_left;
static unsigned long long s_busy_frames;
void lunar_mods_set_busy(int on) { s_busy_on = on != 0; }
void lunar_mods_busy_frame(const uint8_t *prg, unsigned prg_bytes, unsigned pad, int in_battle)
{
    static const uint8_t code[] = {0x08,0x39,0x00,0x00,0x00,0xFF,0x80,0x0E,0x66,0xF6,0x2F,0x00,0x10,0x39,0x00,0xFF,0x80,0x03,
                                   0x02,0x00,0x00,0x07,0x0C,0x00,0x00,0x02,0x66,0xF0};
    if (s_busy_env < 0) {
        const char *e = getenv("LUNAR_BUSY");
        s_busy_env = e && *e ? atoi(e) : 0;
        if (s_busy_env && (s_busy_env < 100 || s_busy_env > 400)) s_busy_env = 100;
    }
    unsigned percent = s_busy_env ? (unsigned)s_busy_env : s_busy_on ? 200u : 100u;
    if (pad & 15u) s_busy_left = 30; else if (s_busy_left > 0) --s_busy_left;
    int on = percent > 100u && s_busy_left > 0 && !in_battle && prg && prg_bytes >= WAIT_FIRST + sizeof code &&
             !memcmp(prg + WAIT_FIRST, code, sizeof code);
    segacd_sub_wait_first = WAIT_FIRST; segacd_sub_wait_last = WAIT_LAST;
    segacd_sub_boost = on ? percent : 0u;
    s_busy_frames += (unsigned)on;
}

/* QUICK TAPS WHILE WALKING (Dec 28, bugs-1228-0133: "I couldn't click on him"). The game looks at the talk
 * and menu buttons only between two steps. Measured with a robot at Ronfar in the ice cave, the same at the
 * original speed: standing, a tap of 1 frame always works; with a direction held, a tap of 2 frames never did
 * (0 of 54) and one of 5 frames mostly. So a tap of A or C that is let go while a direction is held stays
 * down until it has lasted TAP frames. Standing, in battles and for B (dash) nothing changes. */
#define TAP 10
unsigned lunar_mods_tap(unsigned pad, int in_battle)
{
    static unsigned char held[2];
    static const unsigned bit[2] = {GPAD_A, GPAD_C};
    for (int i = 0; i < 2; ++i) {
        if (pad & bit[i]) { if (held[i] < TAP) ++held[i]; }
        else if (held[i] && held[i] < TAP && (pad & 15u) && !in_battle) { ++held[i]; pad |= bit[i]; }
        else held[i] = 0;
    }
    return pad;
}

/* CALM HEALING STATUES (Dec 28, RestoreHitPointsAtStatueWhiteFlash.mp4 and state 4). Healing at a statue
 * takes the map's 16 colours to pure white and back, twice, 8 steps each way. It is one event script that
 * all 80 map files (M??.GRP) carry, byte for byte the same:
 *     4401 0000                             keep the colours
 *     5000 0055  5000 0005                  sound
 *     EC04 0010 5 words, EC04 6 words, CC04 5 words     colours 0-15 fade to these: 16 x 0777 = white
 *     4F00 2048  4100 0008                  wait 8
 *     4401 8000  5000 0056 ...              fade back to the kept colours, sound, wait 8
 * The waits are fixed and do not look at the colours. So the white words get the map's own colours: the
 * event runs as always (sound, healing, length) and there is nothing to fade. The colours the map fades
 * to are Word RAM $2A080 (the shown ones $2A000); script words are half of the video chip's.
 * Other white flashes (magic, story) are other scripts and stay. Off puts the white words back, also in
 * a save state made with On. The event is data, no program code, so the recompiled code is not touched. */
#define ST_LEN   60u          /* bytes from 4401 0000 to 5000 0056 */
#define ST_COLS  0x2A080u
#define ST_MAX   4
static const uint8_t st_word[16] = {16, 18, 20, 22, 24, 28, 30, 32, 34, 36, 38, 42, 44, 46, 48, 50};   /* where the colours are */
static int s_statue_on = 1, s_statue_env = -1, s_statue_wait, s_statue_n;
static unsigned s_statue_at[ST_MAX];
void lunar_mods_set_statue(int on) { s_statue_on = on != 0; }
void lunar_mods_statue_look(void) { s_statue_wait = 0; }
static int statue_here(const uint8_t *p)      /* the whole event, whatever its colours are */
{
    static const uint8_t head[16] = {0x44,0x01,0x00,0x00,0x50,0x00,0x00,0x55,0x50,0x00,0x00,0x05,0xEC,0x04,0x00,0x10};
    static const uint8_t tail[8] = {0x4F,0x00,0x20,0x48,0x41,0x00,0x00,0x08};
    return !memcmp(p, head, sizeof head) && p[26] == 0xEC && p[27] == 0x04 && p[40] == 0xCC && p[41] == 0x04 &&
           !memcmp(p + 52, tail, sizeof tail);
}
void lunar_mods_statue_frame(uint8_t *prg, unsigned prg_bytes, const uint8_t *word, unsigned word_bytes, int in_battle)
{
    if (!prg || !word || prg_bytes < 0x80000u || word_bytes < ST_COLS + 32u || in_battle) return;
    if (s_statue_env < 0) { const char *e = getenv("LUNAR_CALM_STATUES"); s_statue_env = !e || !*e ? 2 : *e != '0'; }
    int on = s_statue_env == 2 ? s_statue_on : s_statue_env;
    if (s_statue_wait-- <= 0) {               /* 4 times a second: a new map puts it somewhere else */
        unsigned old = s_statue_n ? s_statue_at[0] : 0;
        s_statue_wait = 15; s_statue_n = 0;
        for (const uint8_t *p = prg, *end = prg + prg_bytes - ST_LEN; p < end && s_statue_n < ST_MAX; ++p) {
            p = (const uint8_t *)memchr(p, 0x44, (size_t)(end - p));
            if (!p) break;
            if (!((p - prg) & 1) && statue_here(p)) s_statue_at[s_statue_n++] = (unsigned)(p - prg);
        }
        if (s_statue_n && s_statue_at[0] != old) ++s_statue_found;
    }
    for (int n = 0; n < s_statue_n; ++n) {
        uint8_t *p = prg + s_statue_at[n];
        if (!statue_here(p)) continue;        /* another map is loading */
        for (int i = 0; i < 16; ++i) {
            unsigned c = on ? ((unsigned)word[ST_COLS + 2 * i] << 8 | word[ST_COLS + 2 * i + 1]) >> 1 & 0x777u : 0x777u;
            p[st_word[i]] = (uint8_t)(c >> 8); p[st_word[i] + 1] = (uint8_t)c;
        }
    }
}

/* LEFTOVER DISC SECTORS (Dec 30, bugs-1230-1202: stop at Sub $10E44 when a random battle began).
 * The map music is streamed from the disc. When a battle starts, up to 5 music sectors can still wait in
 * the CD buffer, and the game's file loader (Sub $6A0E) is offered them first. It compares only the FRAME
 * number of the sector's address (0-74), not minute and second. Normally that differs and it reads again;
 * 1 time in 75 it is equal by luck, and music becomes the first sectors of the battle file. A mistake in
 * the original game: it also happens at the original disc speed.
 * Here: only when the frame number is the wanted one but the whole address is not, the frame number is made
 * invalid ($7F), so the game's own check says no and its own retry reads the right sector. */
extern void (*segacd_cdc_transfer_guard)(SegaCD *);
static void disc_guard(SegaCD *s)
{
    static const uint8_t code[10] = {0x10, 0x2A, 0x00, 0x16, 0xB0, 0x2A, 0x00, 0x10, 0x66, 0x98};  /* the loader's check */
    const uint8_t *p = s->prg;
    if (!(s->cdc.ifctrl & 2u) || s->cdc.transfer_active || (s->cdc.dbc & 0xFFFu) + 1u != 2052u) return;
    if (!(p[0x618C] | p[0x618D] | p[0x618E] | p[0x618F])) return;            /* the loader has nothing left to read */
    if (p[0xEE18] || (p[0xEE19] && p[0xEE19] != 4)) return;                  /* the music is reading, not the loader */
    if (memcmp(p + 0x6AEE, code, sizeof code)) return;
    uint8_t *r = s->cdc.ram;
    unsigned at = s->cdc.dac & 16383u, m = r[at], sec = r[(at + 1) & 16383u], f = r[(at + 2) & 16383u];
    if (f != p[0x6190]) return;                                              /* the game refuses it by itself */
    unsigned long lba = ((m >> 4) * 10u + (m & 15u)) * 4500ul + ((sec >> 4) * 10u + (sec & 15u)) * 75ul + (f >> 4) * 10u + (f & 15u);
    unsigned long want = ((unsigned long)p[0x6184] << 24 | p[0x6185] << 16 | p[0x6186] << 8 | p[0x6187]) + 150ul;
    if (lba == want) return;
    r[(at + 2) & 16383u] = 0x7F;
    if (++s_disc_stale <= 20)
        fprintf(stderr, "[LUNAR-DISC] leftover sector %lu refused (the game wanted %lu)\n", lba - 150ul, want - 150ul);
}
static void disc_guard_install(void)
{
    const char *e = getenv("LUNAR_DISC_GUARD");                               /* 0 = the original mistake (tests) */
    if (!e || *e != '0') segacd_cdc_transfer_guard = disc_guard;
}
