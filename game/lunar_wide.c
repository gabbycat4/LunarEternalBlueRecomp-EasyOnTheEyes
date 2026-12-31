/* lunar_wide.c: see lunar_wide.h. Measured Dec 26 2026 (LunarEternalBlue_NewFeatures_plan.txt 2a):
 *   Word RAM $18000 / $1F100   plane A / B: $8000 + width, height (16 px blocks), then the blocks
 *   Word RAM $26200            4 tile words a block: top left, top right, bottom left, bottom right
 *   Sub RAM  $2E6C6 / $2E6C8   camera in map px
 * Block word: bits 2-10 = block, bit 0 = mirrored, bit 1 = upside down. */
#include "lunar_wide.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAP_A = 0x18000, MAP_B = 0x1F100, BLOCKS = 0x26200, CAM_X = 0x2E6C6, CAM_Y = 0x2E6C8 };
static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static int mod(int a, int n) { a %= n; return a < 0 ? a + n : a; }

static int map_size(const uint8_t *word, int *w, int *h)         /* in blocks */
{
    unsigned aw = be16(word + MAP_A), ah = be16(word + MAP_A + 2);
    if (!(aw & 0x8000u) || aw != be16(word + MAP_B) || ah != be16(word + MAP_B + 2)) return 0;
    *w = (int)(aw & 0x7FFFu); *h = (int)ah;
    return *w >= 16 && *h >= 14 && *w <= 512 && *h <= 512 && *w * *h * 2 <= MAP_B - MAP_A - 4;
}

/* Place of the picture in the map = scroll + offset. The offset (where the game started to
 * fill the 64 x 32 tile strip) stays the same for as long as a map is shown. lo..hi (px) = what counts
 * as map from left to right: 0..width, more when the game's own picture went past an end.
 * bot (px) = the same downwards: 0..height, more when the picture went past the bottom.
 * open = the ground goes on past the left and right end (see open_end). */
static struct { int known, w, h, ox, oy, lo, hi, bot, open; } s_at;

/* PAST THE END (Dec 28, the ice cave before the boss, bugs-1228-0038): a 512 px wide room, and the game puts
 * its camera at 288, so 32 px of its picture lie beyond the map. It reads the blocks in one straight line, so
 * the end of a row runs on into the next one: that is what it shows there (all 1,792 tiles checked).
 * PAST THE BOTTOM (Dec 30, the item shop in Vane): a 480 px high room, camera at 304 when you come in, so 48 px of
 * the picture lie below the map. The same straight line: the memory after the last row (empty blocks there). */
static uint16_t tile_at(const uint8_t *word, int plane, int tx, int ty, int lo, int hi, int bot, int *inside)
{
    const uint8_t *map = word + (plane ? MAP_A : MAP_B);
    int w = (int)(be16(map) & 0x7FFFu), h = (int)be16(map + 2), at = (ty >> 1) * w + (tx >> 1), room = ((plane ? MAP_B - MAP_A : BLOCKS - MAP_B) - 4) / 2;
    if (tx * 8 < lo || ty < 0 || tx * 8 >= hi || ty * 8 >= bot || at < 0 ||
        (at >= w * h && (ty < h * 2 || at >= room))) { *inside = 0; return 0; }
    *inside = 1;
    unsigned b = be16(map + 4 + at * 2);
    int cx = tx & 1, cy = ty & 1;
    if (b & 1u) cx ^= 1;
    if (b & 2u) cy ^= 1;
    unsigned t = be16(word + BLOCKS + (b & 0x7FCu) * 2u + (unsigned)(cy * 2 + cx) * 2u);
    return (uint16_t)(t ^ (b & 1u ? 0x0800u : 0u) ^ (b & 2u ? 0x1000u : 0u));
}

/* NARROW MAPS (Dec 31, the deck of the Destiny, bugs-1231-0157): the whole map is 256 px wide, so nothing is stored
 * beside the picture. But its two outermost columns are one and the same ground block from top to bottom, in both
 * planes: that ground is simply repeated. Any other block there (walls, furniture) = nothing is made up, black sides.
 * Only when both ends are like that: some rooms have it at one end, and one filled side would look odd. */
static int open_end(const uint8_t *word, int w, int h, int right)
{
    for (int p = 0; p < 2; ++p) {
        const uint8_t *map = word + (p ? MAP_A : MAP_B) + 4;
        unsigned one = be16(map + (right ? w - 1 : 0) * 2);
        for (int y = 0; y < h; ++y) for (int c = 0; c < 2; ++c)
            if (be16(map + (y * w + (right ? w - 1 - c : c)) * 2) != one) return 0;
    }
    return 1;
}

uint16_t lunar_wide_tile(const uint8_t *word, int plane, int tx, int ty, int *inside)
{
    int w = (int)(be16(word + MAP_B) & 0x7FFFu), h = (int)be16(word + (plane ? MAP_A : MAP_B) + 2), more = s_at.known && s_at.w == w && s_at.h == (int)be16(word + MAP_B + 2);
    if (more && s_at.open && tx * 8 < s_at.lo) return tile_at(word, plane, tx & 1, ty, 0, w * 16, s_at.bot, inside);
    if (more && s_at.open && tx * 8 >= s_at.hi) return tile_at(word, plane, (w - 1) * 2 + (tx & 1), ty, 0, w * 16, s_at.bot, inside);
    return tile_at(word, plane, tx, ty, more ? s_at.lo : 0, more ? s_at.hi : (int)(be16(word + (plane ? MAP_A : MAP_B)) & 0x7FFFu) * 16,
                   more ? s_at.bot : h * 16, inside);
}
static uint64_t s_battle;                      /* the proven battle background, 0 = none */
void lunar_wide_forget(void) { s_at.known = 0; s_battle = 0; }

static void compare(const GVDP *v, const uint8_t *word, int W, int H, int sx, int sy, int mx, int my,
                    LunarWideFrame *o)
{
    uint32_t base[2] = {((uint32_t)v->reg[4] & 7u) << 13, ((uint32_t)v->reg[2] & 0x38u) << 10};
    int cols = (W + (sx & 7) + 7) / 8, rows = (H + (sy & 7) + 7) / 8, tx0 = (mx - (sx & 7)) / 8, ty0 = (my - (sy & 7)) / 8;
    o->cells = cols * rows; o->bad_a = o->bad_b = o->ring_bad = 0;
    o->bad_x0 = o->bad_y0 = 999; o->bad_x1 = o->bad_y1 = -1;
    for (int r = 0; r < rows; ++r) for (int c = 0; c < cols; ++c) {
        uint32_t at = (uint32_t)(((sy / 8 + r) & 31) * 64 + ((sx / 8 + c) & 63)) * 2u;
        int in, bad = 0;
        for (int p = 0; p < 2; ++p) {
            unsigned want = tile_at(word, p, tx0 + c, ty0 + r, -W, o->map_w + W, o->map_h + H, &in);
            if (!in || want != be16(&v->vram[(base[p] + at) & 0xFFFFu])) { bad = 1; if (p) ++o->bad_a; else ++o->bad_b; }
        }
        if (bad) {
            o->ring_bad += c == 0 || c >= cols - 1 || r >= rows - 1;
            if (c < o->bad_x0) o->bad_x0 = c;
            if (c > o->bad_x1) o->bad_x1 = c;
            if (r < o->bad_y0) o->bad_y0 = r;
            if (r > o->bad_y1) o->bad_y1 = r;
        }
    }
}

uint64_t lunar_wide_edge(const GVDP *v, int W, int H)
{
    uint64_t id = 14695981039346656037ull;
    uint32_t hs = ((uint32_t)v->reg[13] & 0x3Fu) << 10;
    #define MIX(x) (id = (id ^ (uint64_t)(x)) * 1099511628211ull)
    MIX(W); MIX(H); MIX(v->reg[2]); MIX(v->reg[4]); MIX(v->reg[11] & 7u); MIX(v->reg[16]);
    for (int p = 0; p < 2; ++p) {
        uint32_t base = p ? ((uint32_t)v->reg[2] & 0x38u) << 10 : ((uint32_t)v->reg[4] & 7u) << 13;
        int sx = mod(-(int)be16(&v->vram[(hs + (p ? 0 : 2)) & 0xFFFFu]), 512), sy = mod(v->vsram[p ? 0 : 1], 256);
        int cols = (W + (sx & 7) + 7) / 8, rows = (H + (sy & 7) + 7) / 8;
        MIX(sx); MIX(sy);
        for (int r = 0; r < rows; ++r) for (int c = 0; c < cols; ++c) {
            if (c && c < cols - 1 && r < rows - 1) continue;
            MIX(be16(&v->vram[(base + (uint32_t)(((sy / 8 + r) & 31) * 64 + ((sx / 8 + c) & 63)) * 2u) & 0xFFFFu]));
        }
    }
    #undef MIX
    return id;
}

LunarWideState lunar_wide_find(const GVDP *v, const uint8_t *word, const uint8_t *prg, int W, int H, LunarWideFrame *o)
{
    int bw, bh;
    memset(o, 0, sizeof *o);
    o->cam_x = (int16_t)be16(prg + CAM_X); o->cam_y = (int16_t)be16(prg + CAM_Y);
    if (W != 256 || H != 224 || (v->reg[11] & 7u) || (v->reg[16] & 0x33u) != 0x01u || !map_size(word, &bw, &bh)) return o->state;
    o->map_w = o->hi = bw * 16; o->map_h = o->bot = bh * 16;
    uint32_t hs = ((uint32_t)v->reg[13] & 0x3Fu) << 10;
    int bx = mod(-(int)be16(&v->vram[(hs + 2) & 0xFFFFu]), 512), by = mod(v->vsram[1], 256);
    int ax = mod(-(int)be16(&v->vram[hs & 0xFFFFu]), 512), ay = mod(v->vsram[0], 256);
    o->state = LUNAR_WIDE_DIFFERENT;
    if (ax != bx || ay != by) return o->state;                   /* battles, story scenes */
    int best = -1; LunarWideFrame t = *o, b = *o;
    /* k = 0: the known offset. k = 1..4: a new one, from the game's camera. While walking the camera is a
     * step ahead of the picture, so of the two places within 8 px that fit the scroll, on each axis, both. */
    for (int k = 0; k < 5; ++k) {
        int mx, my;
        if (!k) {
            if (!s_at.known || s_at.w != bw || s_at.h != bh) continue;
            mx = mod(bx + s_at.ox, 512); my = mod(by + s_at.oy, 256);         /* nearest to the game's camera */
            mx += (o->cam_x - mx + 256 + 512 * 64) / 512 * 512 - 512 * 64;
            my += (o->cam_y - my + 128 + 256 * 64) / 256 * 256 - 256 * 64;
        } else {
            mx = o->cam_x - mod(o->cam_x - bx, 8) + ((k - 1) & 1 ? 8 : 0);
            my = o->cam_y - mod(o->cam_y - by, 8) + ((k - 1) & 2 ? 8 : 0);
        }
        if (mx < -W / 2 || my < 0 || mx + W > o->map_w + W / 2 || my + H > o->map_h + H / 2) continue;
        compare(v, word, W, H, bx, by, mx, my, &t);
        t.x = mx; t.y = my; t.relearned = k != 0;
        int bad = t.bad_a + t.bad_b;
        if (best < 0 || bad < best) { best = bad; b = t; }
        if (!best) break;
        if (!k && !t.ring_bad) break;                            /* known place, a menu inside: keep it */
    }
    if (best < 0) return o->state;
    *o = b;
    o->state = !best ? LUNAR_WIDE_EXACT : !o->ring_bad ? LUNAR_WIDE_COVERED : LUNAR_WIDE_DIFFERENT;
    if (o->state == LUNAR_WIDE_EXACT) {
        if (!s_at.known || o->relearned || s_at.w != bw || s_at.h != bh) { s_at.lo = 0; s_at.hi = o->map_w; s_at.bot = o->map_h; }
        s_at.known = 1; s_at.w = bw; s_at.h = bh; s_at.ox = mod(o->x - bx, 512); s_at.oy = mod(o->y - by, 256);
        /* + 16 px: the steady camera trails, so a little more of it can show */
        if (o->x < 0 && s_at.lo > (o->x & ~7) - 16) s_at.lo = (o->x & ~7) - 16;
        if (o->x + W > o->map_w && s_at.hi < ((o->x + W + 7) & ~7) + 16) s_at.hi = ((o->x + W + 7) & ~7) + 16;
        if (o->y + H > o->map_h && s_at.bot < ((o->y + H + 7) & ~7) + 16) s_at.bot = ((o->y + H + 7) & ~7) + 16;
    } else if (o->relearned) o->state = LUNAR_WIDE_DIFFERENT;    /* a new place counts only when exact */
    if (o->state >= LUNAR_WIDE_COVERED) {
        s_at.open = o->map_w < W + 2 * LUNAR_WIDE_SIDE && open_end(word, bw, bh, 0) && open_end(word, bw, bh, 1);
        o->lo = s_at.open ? -2 * W : s_at.lo; o->hi = s_at.open ? o->map_w + 2 * W : s_at.hi; o->bot = s_at.bot;
    }
    return o->state;
}

/* A battle keeps its background, 17 x 16 blocks, at MAP_B; plane B holds it in columns 0..33 with the
 * boxes drawn over columns 1..30, and once more, never covered, in columns 34..63, two rows higher. */
int lunar_wide_battle(const GVDP *v, const uint8_t *word, int W, int H)
{
    if (W != 256 || H != 224 || (v->reg[16] & 0x33u) != 0x01u || be16(word + MAP_A) != 0x8010u || be16(word + MAP_A + 2) != 16 ||
        be16(word + MAP_B) != 0x8011u || be16(word + MAP_B + 2) != 16) return 0;
    uint32_t base = ((uint32_t)v->reg[4] & 7u) << 13;
    uint64_t id = 14695981039346656037ull;
    int edge = 0, copy = 0, in;
    for (int i = 0; i < 17 * 16 * 2; ++i) id = (id ^ word[MAP_B + 4 + i]) * 1099511628211ull;
    for (int r = 0; r < 32; ++r) for (int c = 0; c < 34; ++c) {
        unsigned t = lunar_wide_tile(word, 0, c, r, &in);
        if (c == 0 || c > 30) edge += t != be16(&v->vram[(base + (uint32_t)(r * 64 + c) * 2u) & 0xFFFFu]);
        if (c < 30 && r >= 2) copy += t != be16(&v->vram[(base + (uint32_t)((r - 2) * 64 + 34 + c) * 2u) & 0xFFFFu]);
    }
    if (!edge && !copy) { s_battle = id; return 1; }
    return id == s_battle && (edge <= 64 || copy <= 450) ? 2 : 0;
}

void lunar_wide_pixels(const GVDP *v, const uint8_t *word, int plane, int x, int y, int w, int h, uint8_t *out, int stride)
{
    for (int ty = y >> 3; ty * 8 < y + h; ++ty) for (int tx = x >> 3; tx * 8 < x + w; ++tx) {
        int in; unsigned t = lunar_wide_tile(word, plane, tx, ty, &in);
        for (int py = 0; py < 8; ++py) {
            int oy = ty * 8 + py - y;
            if (oy < 0 || oy >= h) continue;
            const uint8_t *row = &v->vram[(t & 0x7FFu) * 32u + (unsigned)(t & 0x1000u ? 7 - py : py) * 4u];
            for (int px = 0; px < 8; ++px) {
                int ox = tx * 8 + px - x, q = t & 0x0800u ? 7 - px : px;
                if (ox < 0 || ox >= w) continue;
                unsigned c = q & 1 ? row[q >> 1] & 15u : row[q >> 1] >> 4;
                out[oy * stride + ox] = in && c ? (uint8_t)(64u | (t & 0x8000u ? 128u : 0u) | ((t >> 13) & 3u) << 4 | c) : 0u;
            }
        }
    }
}

/* ---- check mode ----------------------------------------------------------- */
static FILE *s_log; static int s_tried;
static unsigned long long s_n[4], s_frames, s_side_px[2], s_side_bad[2], s_side_first;
static unsigned char s_plane[2][4096][4096];                     /* what we would draw, by map px (bit 7 = drawn) */
int lunar_wide_check_on(void)
{
    if (!s_tried) {
        const char *e = getenv("LUNAR_WIDE_CHECK");
        s_tried = 1;
        if (e && *e && (s_log = fopen(e, "w")))
            fprintf(s_log, "frame,field,state,map_w,map_h,x,y,cam_x,cam_y,cells,bad_b,bad_a,bx0,by0,bx1,by1,relearned,side_px,side_bad,dark\n");
    }
    return s_log != NULL;
}
static unsigned pixel(const GVDP *v, unsigned t, int px, int py)  /* palette * 16 + colour, + 64 opaque */
{
    if (t & 0x0800u) px = 7 - px;
    if (t & 0x1000u) py = 7 - py;
    unsigned b = v->vram[((t & 0x7FFu) * 32u + (unsigned)py * 4u + (unsigned)(px >> 1)) & 0xFFFFu], c = px & 1 ? b & 15u : b >> 4;
    return c ? 64u | ((t >> 13) & 3u) << 4 | c : 0u;
}
void lunar_wide_check(const SegaCDMachine *m, const GVDP *v, int W, int H, int field_ok, const uint8_t *a, const uint8_t *b, int stride)
{
    if (!lunar_wide_check_on()) return;
    LunarWideFrame f; unsigned long long px = 0, bad = 0;
    int dark = 1;
    if (v->reg[1] & 0x40u) for (int i = 0; i < 64 && dark; ++i) dark = (v->cram[i] & 0x1FFu) == 0;
    static int lw, lh;
    lunar_wide_find(v, m->devices.word, m->devices.prg, W, H, &f);
    if (f.relearned || f.map_w != lw || f.map_h != lh) { memset(s_plane, 0, sizeof s_plane); lw = f.map_w; lh = f.map_h; }
    if (f.state == LUNAR_WIDE_EXACT && field_ok && f.map_w <= 4096 && f.map_h <= 4096) {
        for (int y = 0; y < H; ++y) for (int x = -LUNAR_WIDE_SIDE; x < W + LUNAR_WIDE_SIDE; ++x) {
            int X = f.x + x, Y = f.y + y, in;
            if (X < 0 || X >= f.map_w) continue;
            if (x >= 0 && x < W) {                                /* on screen now: was it drawn at a side before? */
                for (int p = 0; p < 2; ++p) {
                    unsigned char *was = &s_plane[p][Y][X];
                    if (!(*was & 128u)) continue;
                    unsigned real = (p ? a : b)[y * stride + x]; real = real & 64u ? real & 127u : 0u;
                    ++px; ++s_side_px[p];
                    if (real != (*was & 127u)) { ++bad; ++s_side_bad[p]; if (!s_side_first) s_side_first = m->frames; }
                    *was = 0;
                }
            } else for (int p = 0; p < 2; ++p)
                s_plane[p][Y][X] = (unsigned char)(128u | pixel(v, lunar_wide_tile(m->devices.word, p, X >> 3, Y >> 3, &in), X & 7, Y & 7));
        }
    }
    ++s_frames; ++s_n[f.state];
    fprintf(s_log, "%llu,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%llu,%llu,%d\n", (unsigned long long)m->frames, field_ok, (int)f.state,
            f.map_w, f.map_h, f.x, f.y, f.cam_x, f.cam_y, f.cells, f.bad_b, f.bad_a, f.bad_x0, f.bad_y0, f.bad_x1, f.bad_y1, f.relearned, px, bad, dark);
}
void lunar_wide_close(void)
{
    if (!s_log) return;
    fclose(s_log); s_log = NULL;
    fprintf(stderr, "[LUNAR-WIDE] map check: %llu pictures: map exact %llu, partly covered %llu, something else %llu, no map %llu; "
            "sides that scrolled in: %llu px, WRONG B %llu A %llu (first at frame %llu)\n", s_frames, s_n[3], s_n[2], s_n[1], s_n[0],
            s_side_px[0] + s_side_px[1], s_side_bad[0], s_side_bad[1], s_side_first);
}
