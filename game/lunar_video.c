/* lunar_video.c: Vay presentation adapter (Phase 5, 240 Hz).
 *
 * Step 5.1 (this version): capture + self-check, measurement only.
 * The 240 Hz plan (WotES method) rebuilds each real frame as layers from a COPY
 * of the VDP state the frame was drawn from. That only works if the picture can
 * be re-rendered exactly from the state at the last active line, i.e. the game
 * does not change scroll, palette or registers part-way down the screen
 * (raster effects). This step measures that, per frame:
 *   - per line: hashes of the VDP registers (minus DMA/auto-increment/H-int
 *     counter), VSRAM, CRAM and the line's h-scroll entry, compared with the
 *     final state -> which parts changed mid-frame, and from which line;
 *   - the real picture vs. a re-render of the final-state copy with the
 *     engine's own renderer (gvdp_render_scanline) -> differing rows/pixels.
 * LUNAR_VIDEO_CHECK=file.csv turns it on. Never mutates the machine: the
 * observer only copies, and the re-render runs on a private copy between frames.
 *
 * LUNAR (Dec 5): field frames are 256 px (also 320), full-screen scroll; planes A
 * and B scroll TOGETHER (one camera; measured look4, no window plane used). Plane
 * A now gets its own camera delta (DA, DAy) and margins like plane B, so both
 * planes glide; window pixels (if any) stay still in layers W0/W2. With A still
 * (DA = DAy = 0) this is exactly the Vay layout below.
 *
 * Step 5.2: layers, built once per field frame (320 px, full-screen scroll,
 * no shadow/highlight, no mid-frame change). Vay's field: plane B = the map,
 * scrolled by the camera; plane A scroll stays 0 and the window (reg 17 $8E)
 * is the side panel at x 224-319; the party is 3 sprites at the screen centre.
 * Back to front, the VDP's own priority order:
 *   B0  backdrop + plane B (every opaque B pixel)  moves with the camera, margin VM px
 *   A0  plane A/window low                        still
 *   S0  sprites low                               still (5.3: NPCs move)
 *   B2  plane B high                              moves with the camera
 *   A2  plane A/window high                       still
 *   S2  sprites high                              still
 * Margins (what a moving camera reveals) come from one extra capture with the
 * scroll set back to the previous frame's camera (WotES method).
 * Checks per frame: (a) the layers composed at offset 0 == the real picture;
 * (b) "previous" check: plane B shifted back to the previous camera == the
 * previous real picture wherever that showed plane B/backdrop. (b) is what an
 * in-between picture's map will look like at phase 0.
 */
#include "lunar_video.h"
#include "lunar_wide.h"
#include "video/genesis_dac.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>
#include "lunar_compat.h"

#define VV_W 320
#define VV_H 240

typedef struct {
    GVDP     vdp;                         /* state at the last active line */
    uint32_t real[VV_H][VV_W];            /* the real picture, row by row */
    uint64_t h_reg[VV_H], h_vsram[VV_H], h_cram[VV_H], h_hs[VV_H];
    uint64_t h_sat[VV_H], h_vram[VV_H];       /* check mode only (Dec 5 battle diagnosis) */
    uint64_t vram0;                           /* VRAM hash when line 0 was drawn (all modes) */
    int16_t  bx[VV_H], by[VV_H];              /* plane B scroll of each line (battle sides) */
    int      width, height, rows, bad;    /* bad: width changed / too wide */
    int      complete;
} VVFrame;

static FILE    *s_csv;
static VVFrame *s_f;
static GVDP     s_work;
static unsigned long long s_frames, s_exact, s_changed[16], s_raster_frames;
static unsigned long long s_w320, s_w320_exact, s_w320_raster, s_w256, s_w256_exact, s_skipped;

/* ------------------------------------------------------------ layers (5.2) */
#define VM 16                                 /* margin: 2 px a frame + steady-camera lag up to 12 px */
#define LW (VV_W + 2 * VM)
#define LH (VV_H + 2 * VM)
#define SO 16                                 /* widescreen strips reach 16 px into the picture (same neighbours for the pattern test) */
#define SW (2 * LUNAR_WIDE_SIDE + VM + SO)     /* at a map's edge the other side shows up to twice as much */
typedef struct {
    uint8_t  a[VV_H][VV_W], b[VV_H][VV_W], s[VV_H][VV_W], so[VV_H][VV_W], sh[VV_H][VV_W];
    uint8_t  bd[VV_H];
    uint8_t  src[VV_H][VV_W];                 /* 0 = backdrop/plane B shown, 1 = plane A, 2 = sprite */
} VVRows;
static VVRows   s_rows, s_prow;               /* latest frame's rows; previous-camera capture */
static uint8_t  s_psrc[VV_H][VV_W];           /* previous frame: what each pixel showed */
static uint8_t  s_pb[VV_H][VV_W];             /* previous frame: plane B bytes */
static uint8_t  s_pa[VV_H][VV_W];             /* previous frame: plane A bytes (Lunar: A moves too) */
static int      s_prev_AH, s_prev_AV;         /* plane A camera of the previous frame */
static uint32_t s_preal[VV_H][VV_W];          /* previous frame's real picture */
static int      s_prev_ok, s_prev_H, s_prev_V, s_prev_w, s_prev_h;
#define VG 8                                   /* sprite groups */
#define VSPR 80
/* Sprite layers reach SPX px beyond the picture on both sides (widescreen); x0..x1 are picture px. */
#define SPX (2 * LUNAR_WIDE_SIDE)
#define SPW (VV_W + 2 * SPX)
typedef struct { uint32_t px[VV_H * SPW]; int x0, y0, x1, y1; } VVSLayer;
/* TWO BANKS (Dec 5): everything the presenter reads. The game's worker thread builds
 * frame N+1 into the build bank (lunar_video_frame right after the game frame) while
 * the main thread shows frame N from the other; lunar_video_publish() swaps them after
 * the worker is joined. Builder code below uses s_X = build bank; the presenter API at
 * the end of the file redefines BO to the shown bank. */
typedef struct {
    uint32_t B0[LH * LW], B2[LH * LW];
    uint32_t A0[LH * LW], A2[LH * LW];         /* plane A, moving, with margins */
    uint32_t W0[VV_H * VV_W], W2[VV_H * VV_W]; /* window plane pixels, still */
    uint32_t S0[VV_H * VV_W], S2[VV_H * VV_W];
    VVSLayer sg[VG][2];
    int      gn, gdx[VG], gdy[VG], grank[VG], gorder[VG], glide_ok, ganch[VG];   /* ganch: 1 party, 2 curtains */
    int      curtains;                         /* this frame has curtains (see find_curtains) */
    int      lay_ok, lay_D, lay_Dy, lay_DA, lay_DAy, lay_w, lay_h, clip[4], aclip[4], nonempty[8];
    uint64_t serial;                           /* version of these layers */
    /* Widescreen: two strips of the map, left and right of the picture, SO px into it; the four
     * plane layers B0 A0 B2 A2 of each, treated like the middle (fine patterns, floors). */
    uint32_t side[2][4][LH * SW]; int side_ok, side_full[2][4], side_w[2];   /* side_w: map px beyond the picture */
    int map_x, map_w;                          /* the picture's place in the map, the map's width */
    int bat;                                   /* the sides are a battle's: no map, no end */
    uint32_t plain[2][VV_H * LUNAR_WIDE_SIDE]; int plain_ok;   /* battle sides for pictures without layers */
    double   g[4];                             /* steady camera: x0, x slope, y0, y slope */
    double   pg[4];                            /* the party's share of it (Dec 6 party follow) */
    uint32_t soft[GVDP_MAX_HEIGHT][GVDP_MAX_WIDTH];
    unsigned soft_w, soft_h; int soft_ok;
} VVOut;
static VVOut s_out[2];
static int   s_bi;                             /* build bank index; shown = s_bi ^ 1 */
static int   s_built;                          /* lunar_video_frame ran since the last publish */
#define BO (&s_out[s_bi])
#define s_B0 (BO->B0)
#define s_B2 (BO->B2)
#define s_A0 (BO->A0)
#define s_A2 (BO->A2)
#define s_W0 (BO->W0)
#define s_W2 (BO->W2)
#define s_S0 (BO->S0)
#define s_S2 (BO->S2)
#define s_sg (BO->sg)
#define s_gn (BO->gn)
#define s_gdx (BO->gdx)
#define s_gdy (BO->gdy)
#define s_grank (BO->grank)
#define s_gorder (BO->gorder)
#define s_ganch (BO->ganch)
#define s_glide_ok (BO->glide_ok)
#define s_lay_ok (BO->lay_ok)
#define s_lay_D (BO->lay_D)
#define s_lay_Dy (BO->lay_Dy)
#define s_lay_DA (BO->lay_DA)
#define s_lay_DAy (BO->lay_DAy)
#define s_lay_w (BO->lay_w)
#define s_lay_h (BO->lay_h)
#define s_clip (BO->clip)
#define s_aclip (BO->aclip)
#define s_nonempty (BO->nonempty)
#define s_soft (BO->soft)
#define s_soft_w (BO->soft_w)
#define s_soft_h (BO->soft_h)
#define s_soft_ok (BO->soft_ok)
static int      s_layers_on;                  /* build layers (high refresh) */
static int      s_layers_want = 1;            /* menu switch: high refresh on */
static uint64_t s_lay_serial;                 /* global counter: versions never repeat across banks */
static GVDPRasterRow s_row;
static unsigned long long s_l_frames, s_l_ok, s_l_check_fail, s_l_cuts, s_l_moving, s_l_prev_exact,
                          s_l_prev_px, s_l_prev_bad, s_l_edge_missing, s_l_from_prev;
static double s_l_ms_sum, s_l_ms_max;

static double now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}
static int wrap10(int d) { d &= 0x3FF; return d >= 0x200 ? d - 0x400 : d; }
static uint16_t rd16(const GVDP *v, uint32_t a) { a &= 0xFFFE; return (uint16_t)(v->vram[a] << 8 | v->vram[a + 1]); }
static void wr16(GVDP *v, uint32_t a, uint16_t d) { a &= 0xFFFE; v->vram[a] = (uint8_t)(d >> 8); v->vram[a + 1] = (uint8_t)d; }
static uint32_t hs_base(const GVDP *v) { return ((uint32_t)v->reg[13] & 0x3Fu) << 10; }
static int cam_H(const GVDP *v) { return rd16(v, hs_base(v) + 2) & 0x3FF; }   /* plane B h-scroll */
static int cam_V(const GVDP *v) { return v->vsram[1] & 0x3FF; }               /* plane B v-scroll */
static int cam_AH(const GVDP *v) { return rd16(v, hs_base(v)) & 0x3FF; }      /* plane A h-scroll */
static int cam_AV(const GVDP *v) { return v->vsram[0] & 0x3FF; }              /* plane A v-scroll */
/* Window plane area (reg 17 / 18): x from/to pos*16, y from/to pos*8; pos 0 + left/up = none. */
static int in_window(const GVDP *v, int x, int y)
{
    int hp = (v->reg[17] & 0x1F) * 16, vp = (v->reg[18] & 0x1F) * 8;
    int hw = (v->reg[17] & 0x80) ? x >= hp : x < hp;
    int vw = (v->reg[18] & 0x80) ? y >= vp : y < vp;
    return hw || vw;
}

/* Field picture this method supports (full-screen scroll, no shadow/hilite, no interlace). */
static int field_eligible(const GVDP *v, int w, int h)
{
    return (w == 320 || w == 256) && h == 224 && (v->reg[11] & 7u) == 0 && !(v->reg[12] & 8u) && !(v->reg[12] & 6u);
}

/* Capture every row of a VDP copy (planes, sprites, backdrop) into r. */
static int capture_rows(const GVDP *v, int W, int H, VVRows *r)
{
    s_work = *v;
    for (int y = 0; y < H; ++y) {
        if (!gvdp_capture_scanline(&s_work, y, &s_row)) return 0;
        if ((int)s_row.width != W || s_row.start || (int)s_row.count != W || !s_row.display ||
            s_row.private_planes || s_row.diagnostic || s_row.shadow_mode) return 0;
        memcpy(r->a[y], s_row.plane_a, (size_t)W);
        memcpy(r->b[y], s_row.plane_b, (size_t)W);
        memcpy(r->s[y], s_row.sprite, (size_t)W);
        memcpy(r->so[y], s_row.opaque, (size_t)W);
        memcpy(r->sh[y], s_row.high, (size_t)W);
        r->bd[y] = s_row.backdrop;
        for (int x = 0; x < W; ++x) {   /* same decision as gvdp_compose_span (no shadow mode) */
            unsigned a = r->a[y][x], b = r->b[y][x], so = r->so[y][x], hi = so && r->sh[y][x];
            unsigned ah = (a & 0xC0u) == 0xC0u, bh = (b & 0xC0u) == 0xC0u;
            r->src[y][x] = hi ? 2 : ah ? 1 : bh ? 0 : so ? 2 : (a & 64u) ? 1 : 0;
        }
    }
    return 1;
}

static uint32_t argb(const uint32_t *pal, unsigned i) { return pal[i & 63u] | 0xFF000000u; }

/* PLANE HISTORY (Dec 5, steady camera v2): the shown camera may trail the real one by up
 * to 8 px, so pictures show up to ~10 px beyond the edge the game drew this frame, on the
 * side the party came from. Those pixels were on screen a few frames ago: the last VHIST
 * frames' plane bytes are kept with their plane positions (P = sum of D, so a world point
 * at screen x now was at x + (P_now - P_k) in frame k) and margins take the newest frame
 * that had the point on screen. Cleared on every cut. */
#define VHIST 10
typedef struct { int valid, pbx, pby, pax, pay; uint8_t a[VV_H][VV_W], b[VV_H][VV_W]; } VVHist;
static VVHist s_hist[VHIST];
static int s_hist_new = -1;                   /* index of the newest entry */
static int s_pbx, s_pby, s_pax, s_pay;        /* plane positions of the frame being built */
static void hist_clear(void) { for (int k = 0; k < VHIST; ++k) s_hist[k].valid = 0; s_hist_new = -1; s_pbx = s_pby = s_pax = s_pay = 0; }
static void hist_push(int W, int H)
{
    s_hist_new = (s_hist_new + 1) % VHIST;
    VVHist *h = &s_hist[s_hist_new];
    h->valid = 1; h->pbx = s_pbx; h->pby = s_pby; h->pax = s_pax; h->pay = s_pay;
    for (int y = 0; y < H; ++y) { memcpy(h->a[y], s_rows.a[y], (size_t)W); memcpy(h->b[y], s_rows.b[y], (size_t)W); }
}
/* plane 0 = B, 1 = A; 1 = found. */
static int hist_get(int plane, int x, int y, int W, int H, unsigned *out)
{
    for (int i = 0; i < VHIST && s_hist_new >= 0; ++i) {
        const VVHist *h = &s_hist[(s_hist_new - i + VHIST) % VHIST];
        if (!h->valid) return 0;
        int xs = x + (plane ? s_pax - h->pax : s_pbx - h->pbx), ys = y + (plane ? s_pay - h->pay : s_pby - h->pby);
        if (xs >= 0 && xs < W && ys >= 0 && ys < H) { *out = plane ? h->a[ys][xs] : h->b[ys][xs]; return 1; }
    }
    return 0;
}

/* Build the six layers from the latest frame f (rows already in s_rows). */
static void build_layers(const VVFrame *f, const uint32_t *pal, int have_prev_capture, int use_prev, int D, int Dy,
                         int DA, int DAy)
{
    int W = f->width, H = f->height;
    for (int ly = 0; ly < LH; ++ly) {
        int y = ly - VM, yc = y < 0 ? 0 : y >= H ? H - 1 : y;
        for (int lx = 0; lx < LW; ++lx) {
            int x = lx - VM;
            uint32_t c0, c2 = 0;
            unsigned b; int have = 0, bdrow = yc;
            int xs = x + D, ys = y + Dy;                     /* same world point at the previous camera */
            int in = x >= 0 && x < W && y >= 0 && y < H, pin = xs >= 0 && xs < W && ys >= 0 && ys < H;
            if (in && s_rows.src[y][x] == 0) { b = s_rows.b[y][x]; have = 1; }      /* shown now: exact */
            else if (use_prev && pin && s_psrc[ys][xs] == 0) {
                /* Not shown now (border, side panel, sprite) but shown a frame ago: the game
                 * reloads hidden plane strips with new map, so take what was really shown. */
                b = s_pb[ys][xs]; have = 1; bdrow = ys; ++s_l_from_prev;
            }
            else if (in) { b = s_rows.b[y][x]; have = 1; }
            else if (hist_get(0, x, y, W, H, &b)) have = 1;      /* seen a few frames ago */
            else {
                if (have_prev_capture && xs >= 0 && xs < W && ys >= 0 && ys < H) { b = s_prow.b[ys][xs]; have = 1; bdrow = ys; }
                else b = 0;
            }
            if (have && (b & 64u)) { c0 = argb(pal, b); if (b & 128u) c2 = c0; }
            else c0 = argb(pal, s_rows.bd[bdrow]);
            if (!have && x + D >= 0 && x + D < W && y + Dy >= 0 && y + Dy < H) ++s_l_edge_missing;   /* would be shown */
            s_B0[ly * LW + lx] = c0; s_B2[ly * LW + lx] = c2;
        }
    }
    /* Plane A with margins, at its own camera (Lunar: the same as plane B's). On screen:
     * this frame's bytes. Margin: what was shown there a frame ago (the game may already
     * have streamed a new strip into the plane there), else the previous-camera capture. */
    const GVDP *v = &f->vdp;
    for (int ly = 0; ly < LH; ++ly) {
        int y = ly - VM;
        for (int lx = 0; lx < LW; ++lx) {
            int x = lx - VM, xs = x + DA, ys = y + DAy;
            int in = x >= 0 && x < W && y >= 0 && y < H, pin = xs >= 0 && xs < W && ys >= 0 && ys < H;
            unsigned a = 0;
            if (in) a = in_window(v, x, y) ? 0u : s_rows.a[y][x];
            else if (use_prev && pin && !in_window(v, xs, ys)) a = s_pa[ys][xs];
            else if (!in_window(v, x < 0 ? 0 : x >= W ? W - 1 : x, y < 0 ? 0 : y >= H ? H - 1 : y) && hist_get(1, x, y, W, H, &a)) { }
            else if (have_prev_capture && pin && !in_window(v, xs, ys)) a = s_prow.a[ys][xs];
            uint32_t c = (a & 64u) ? argb(pal, a) : 0;
            s_A0[ly * LW + lx] = (a & 128u) ? 0 : c;
            s_A2[ly * LW + lx] = (a & 128u) ? c : 0;
        }
    }
    for (int y = 0; y < VV_H; ++y) for (int x = 0; x < VV_W; ++x) {
        int i = y * VV_W + x;
        s_W0[i] = s_W2[i] = s_S0[i] = s_S2[i] = 0;
        if (y >= H || x >= W) continue;
        unsigned a = s_rows.a[y][x];
        if (in_window(v, x, y)) {
            if ((a & 0xC0u) == 0x40u) s_W0[i] = argb(pal, a);
            if ((a & 0xC0u) == 0xC0u) s_W2[i] = argb(pal, a);
        }
        if (s_rows.so[y][x]) { if (s_rows.sh[y][x]) s_S2[i] = argb(pal, s_rows.s[y][x]); else s_S0[i] = argb(pal, s_rows.s[y][x]); }
    }
    /* Map view = bounding box of the pixels that show plane B/backdrop (Vay: x 16-223, y 8-215). */
    int x0 = W, y0 = H, x1 = -1, y1 = -1, wx0 = W, wy0 = H, wx1 = -1, wy1 = -1;
    s_nonempty[0] = s_nonempty[3] = 1;
    s_nonempty[1] = s_nonempty[2] = s_nonempty[4] = s_nonempty[5] = s_nonempty[6] = s_nonempty[7] = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        int i = y * VV_W + x, l = (y + VM) * LW + x + VM;
        if (s_rows.src[y][x] == 0) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
        if (!in_window(v, x, y)) { if (x < wx0) wx0 = x; if (x > wx1) wx1 = x; if (y < wy0) wy0 = y; if (y > wy1) wy1 = y; }
        s_nonempty[1] |= s_A0[l] != 0; s_nonempty[2] |= s_S0[i] != 0;
        s_nonempty[4] |= s_A2[l] != 0; s_nonempty[5] |= s_S2[i] != 0;
        s_nonempty[6] |= s_W0[i] != 0; s_nonempty[7] |= s_W2[i] != 0;
    }
    if (wx1 >= wx0) { s_aclip[0] = wx0; s_aclip[1] = wy0; s_aclip[2] = wx1 + 1 - wx0; s_aclip[3] = wy1 + 1 - wy0; }
    else s_aclip[0] = s_aclip[1] = s_aclip[2] = s_aclip[3] = 0;
    if (DA == D && DAy == Dy) memcpy(s_clip, s_aclip, sizeof s_clip);   /* Lunar: one camera, the whole view */
    else if (x1 >= x0) { s_clip[0] = x0; s_clip[1] = y0; s_clip[2] = x1 + 1 - x0; s_clip[3] = y1 + 1 - y0; }
    else s_clip[0] = s_clip[1] = s_clip[2] = s_clip[3] = 0;
}

/* (a) layers at offset 0 vs the real picture: differing pixels. */
static int s_zbb[4];                          /* bounding box of check_zero's differing pixels */
static uint32_t s_zours[VV_H][VV_W];           /* our composite at offset 0 (check mode dumps) */
static unsigned long long check_zero(const VVFrame *f)
{
    unsigned long long d = 0;
    s_zbb[0] = s_zbb[1] = 9999; s_zbb[2] = s_zbb[3] = -1;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        int i = y * VV_W + x, l = (y + VM) * LW + x + VM;
        uint32_t c = s_B0[l];
        if (s_A0[l]) c = s_A0[l];
        if (s_W0[i]) c = s_W0[i];
        if (s_S0[i]) c = s_S0[i];
        if (s_B2[l]) c = s_B2[l];
        if (s_A2[l]) c = s_A2[l];
        if (s_W2[i]) c = s_W2[i];
        if (s_S2[i]) c = s_S2[i];
        s_zours[y][x] = c;
        if ((c ^ f->real[y][x]) & 0xFFFFFFu) {
            ++d;
            if (x < s_zbb[0]) s_zbb[0] = x;
            if (y < s_zbb[1]) s_zbb[1] = y;
            if (x > s_zbb[2]) s_zbb[2] = x;
            if (y > s_zbb[3]) s_zbb[3] = y;
        }
    }
    return d;
}

/* (b) plane B shifted to the previous camera vs the previous picture, where it showed plane B. */
static int s_bb[4];                          /* bounding box of the last check's bad pixels */
static unsigned s_dumps;
static uint32_t s_dump_ours[VV_H][VV_W];
static void write_ppm(const char *path, uint32_t (*img)[VV_W], int w, int h)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        uint8_t rgb[3] = {(uint8_t)(img[y][x] >> 16), (uint8_t)(img[y][x] >> 8), (uint8_t)img[y][x]};
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}
static void check_prev(const VVFrame *f, unsigned long long *cmp, unsigned long long *bad, unsigned long long frame)
{
    *cmp = *bad = 0;
    s_bb[0] = s_bb[1] = 9999; s_bb[2] = s_bb[3] = -1;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        s_dump_ours[y][x] = 0xFF404040u;
        if (s_psrc[y][x] != 0) continue;
        int lx = x - s_lay_D + VM, ly = y - s_lay_Dy + VM;
        if (lx < 0 || lx >= LW || ly < 0 || ly >= LH) continue;
        uint32_t c = s_B2[ly * LW + lx] ? s_B2[ly * LW + lx] : s_B0[ly * LW + lx];
        s_dump_ours[y][x] = c;
        ++*cmp;
        if ((c ^ s_preal[y][x]) & 0xFFFFFFu) {
            ++*bad;
            if (x < s_bb[0]) s_bb[0] = x;
            if (y < s_bb[1]) s_bb[1] = y;
            if (x > s_bb[2]) s_bb[2] = x;
            if (y > s_bb[3]) s_bb[3] = y;
        }
    }
    const char *dir = getenv("LUNAR_VIDEO_DUMP");          /* pictures of the first failing frames */
    if (*bad && (s_lay_D || s_lay_Dy) && dir && *dir && s_dumps < 8) {   /* moving camera only */
        static uint32_t diff[VV_H][VV_W];
        char path[1200];
        for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x)
            diff[y][x] = ((s_dump_ours[y][x] ^ s_preal[y][x]) & 0xFFFFFFu) && s_psrc[y][x] == 0
                ? 0xFFFF00FFu : 0xFF000000u | ((s_preal[y][x] >> 2) & 0x3F3F3Fu);
        snprintf(path, sizeof path, "%s/prev-%llu-a-previous-real.ppm", dir, frame); write_ppm(path, s_preal, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-b-ours.ppm", dir, frame);          write_ppm(path, s_dump_ours, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-c-diff.ppm", dir, frame);          write_ppm(path, diff, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-d-latest-real.ppm", dir, frame);   write_ppm(path, (uint32_t (*)[VV_W])f->real, f->width, f->height);
        ++s_dumps;
    }
}



/* ------------------------------------------------- sprite glide (5.4)
 * Each sprite of the latest frame is matched with the same sprite one frame
 * ago (SAT entry + size first, else same tiles/palette nearest to where the
 * map would have carried it). Its picture offset is (old screen position -
 * new) * (1 - p): the party (screen-fixed) stays, standing NPCs glide with the
 * map, walking NPCs glide by their own step too. Sprites with the same offset
 * share a layer; layers go back to front by their frontmost SAT entry, and a
 * front sprite's pixel is removed from every sprite layer drawn above its own
 * (WotES rule: exact at offset 0, no holes when sprites separate). Only pixels
 * the real frame shows as sprite are drawn. If the composed layers don't equal
 * the real picture, the frame uses the still S0/S2 layers. LUNAR_SPRITE_GLIDE=0 = off. */
typedef struct { int x, y, w, h, entry, order; uint16_t attr; int anch; } VVSpr;   /* anch: screen-anchored (party) */
static VVSpr    s_pspr[VSPR]; static int s_pspr_n, s_pspr_ok;
static int      s_glide = -1;
static unsigned long long s_g_frames, s_g_fail, s_g_moving_spr, s_g_unmatched;

static int sat_list(const GVDP *v, VVSpr *out)
{
    int h40 = (v->reg[12] & 0x81) != 0;
    uint32_t base = ((uint32_t)v->reg[5] & (h40 ? 0x7Eu : 0x7Fu)) << 9;
    int n = 0, link = 0, lim = h40 ? 80 : 64;
    for (int k = 0; k < lim; ++k) {
        uint32_t e = base + (uint32_t)link * 8u;
        uint16_t w0 = rd16(v, e), w1 = rd16(v, e + 2), w2 = rd16(v, e + 4), w3 = rd16(v, e + 6);
        VVSpr *sp = &out[n++]; sp->anch = 0;
        sp->y = (int)(w0 & 0x1FF) - 128; sp->x = (int)(w3 & 0x1FF) - 128;
        sp->w = (((w1 >> 10) & 3) + 1) * 8; sp->h = (((w1 >> 8) & 3) + 1) * 8;
        sp->attr = w2; sp->entry = link; sp->order = k;
        link = w1 & 0x7F;
        if (!link || link >= lim) break;
    }
    return n;
}

/* Offset (old - new screen position) of sprite c; *matched = 0 when not found. */
static void sprite_delta(const VVSpr *c, int D, int Dy, int *dx, int *dy, int *matched, int *pidx)
{
    *dx = D; *dy = Dy; *matched = 0; *pidx = -1;
    if (!s_pspr_ok) return;
    for (int i = 0; i < s_pspr_n; ++i) {                 /* same SAT entry, same size */
        const VVSpr *p = &s_pspr[i];
        if (p->entry != c->entry || p->w != c->w || p->h != c->h || p->x == -128) continue;
        int ex = p->x - c->x, ey = p->y - c->y;
        if (abs(ex - D) <= 8 && abs(ey - Dy) <= 8) { *dx = ex; *dy = ey; *matched = 1; *pidx = i; return; }
    }
    int best = 1 << 30;                                  /* same tiles + palette, nearest */
    for (int i = 0; i < s_pspr_n; ++i) {
        const VVSpr *p = &s_pspr[i];
        if (p->w != c->w || p->h != c->h || (p->attr & 0x67FF) != (c->attr & 0x67FF) || p->x == -128) continue;
        int ex = p->x - c->x, ey = p->y - c->y, d = abs(ex - D) + abs(ey - Dy);
        if (abs(ex - D) <= 8 && abs(ey - Dy) <= 8 && d < best) { best = d; *dx = ex; *dy = ey; *matched = 1; *pidx = i; }
    }
}

/* LUNAR_SPRITE_LOG=file (Dec 5, character-stutter study): per layered frame one line
 * "F frame D Dy g0 gslopeX g0y gslopeY glide_ok" then one "S entry x y w h tile dx dy" per
 * visible sprite (dx/dy = the glide offset at phase 0, i.e. old - new screen position). */
static FILE *s_slog;
static int s_slog_tried;
static VVSpr s_lspr[VSPR]; static int s_lsdx[VSPR], s_lsdy[VSPR], s_lsn;
static VVSpr s_cspr[VSPR]; static int s_cn, s_csg[VSPR], s_clpos[VG][2];   /* this frame's list, for the sides */
static void clear_groups(void)
{
    for (int g = 0; g < VG; ++g) for (int k = 0; k < 2; ++k) {
        VVSLayer *L = &s_sg[g][k];
        for (int y = L->y0; y < L->y1; ++y) memset(&L->px[y * SPW + SPX + L->x0], 0, (size_t)(L->x1 - L->x0) * 4u);
        L->x0 = VV_W + SPX; L->y0 = VV_H; L->x1 = -SPX; L->y1 = 0;
    }
}
/* The sprites' pixels into their groups' layers, back sprites first. sides = 0: the picture, only
 * what the real frame shows. sides = 1 (widescreen): only what lies left and right of it. */
static void draw_groups(const VVFrame *f, const uint32_t *pal, int sides)
{
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height;
    for (int i = s_cn - 1; i >= 0; --i) {
        const VVSpr *sp = &s_cspr[i];
        if (sp->x == -128) continue;
        if (sides && sp->x >= 0 && sp->x + sp->w <= W) continue;
        int g = s_csg[i], hp = (sp->attr >> 15) & 1, pb16 = ((sp->attr >> 13) & 3) * 16, ch = sp->h / 8;
        VVSLayer *L = &s_sg[g][hp];
        int mypos = s_clpos[g][hp];
        for (int py = 0; py < sp->h; ++py) {
            int y = sp->y + py;
            if (y < 0 || y >= H) continue;
            int ty = (sp->attr & 0x1000) ? sp->h - 1 - py : py;
            for (int px = 0; px < sp->w; ++px) {
                int x = sp->x + px;
                if (x >= 0 && x < W ? sides || !s_rows.so[y][x] : !sides || x < -SPX || x >= W + SPX) continue;   /* not shown in the real frame */
                int tx = (sp->attr & 0x800) ? sp->w - 1 - px : px;
                uint32_t tile = ((uint32_t)(sp->attr & 0x7FF) + (uint32_t)((tx >> 3) * ch + (ty >> 3))) & 0x7FFu;
                uint8_t byte = v->vram[(tile * 32u + (uint32_t)(ty & 7) * 4u + (uint32_t)((tx & 7) >> 1)) & 0xFFFFu];
                int c = (tx & 1) ? byte & 15 : byte >> 4;
                if (!c) continue;
                int at = y * SPW + SPX + x;
                L->px[at] = argb(pal, (unsigned)(pb16 + c));
                for (int g2 = 0; g2 < s_gn; ++g2) for (int h2 = 0; h2 < 2; ++h2)
                    if (s_clpos[g2][h2] > mypos) s_sg[g2][h2].px[at] = 0;     /* front sprite wins */
                if (x < L->x0) L->x0 = x;
                if (x + 1 > L->x1) L->x1 = x + 1;
                if (y < L->y0) L->y0 = y;
                if (y + 1 > L->y1) L->y1 = y + 1;
            }
        }
    }
}
/* CURTAINS (Dec 27, Lucia's costume scene, bugs-1227-2159): the picture there pans inside a box, and
 * the game hides the map above and below the box with two rows of solid black sprites (32 x 16, one
 * tile, high priority). They belong to the SCREEN. The steady camera moved them with the pan by up
 * to 2 px: a strip of the hidden map showed at the bottom, and the box's edges crept. Now they get
 * no shift at all. Curtains = the same solid high-priority tile at least 4 times at the top edge
 * AND at least 4 times at the bottom edge of the picture. Returns that sprite attribute, or -1. */
static int find_curtains(const GVDP *v, const VVSpr *spr, int n, int H)
{
    for (int i = 0; i < n; ++i) {
        const VVSpr *a = &spr[i];
        if (!(a->attr & 0x8000) || a->y > 0 || a->y + a->h <= 0 || a->x <= -a->w) continue;
        int top = 0, bottom = 0;
        for (int k = 0; k < n; ++k) {
            const VVSpr *b = &spr[k];
            if (b->attr != a->attr || b->w != a->w || b->h != a->h || b->x <= -b->w) continue;
            top += b->y <= 0 && b->y + b->h > 0;
            bottom += b->y < H && b->y + b->h >= H;
        }
        if (top < 4 || bottom < 4) continue;
        uint32_t t = (uint32_t)(a->attr & 0x7FF) * 32u, bytes = (uint32_t)(a->w / 8 * (a->h / 8)) * 32u;
        uint8_t c = v->vram[t & 0xFFFFu];
        int solid = (c & 15) && (c >> 4) == (c & 15);
        for (uint32_t k = 1; solid && k < bytes; ++k) solid = v->vram[(t + k) & 0xFFFFu] == c;
        if (solid) return a->attr;
    }
    return -1;
}
static void build_sprite_groups(const VVFrame *f, const uint32_t *pal, int D, int Dy)
{
    const GVDP *v = &f->vdp;
    clear_groups();
    VVSpr spr[VSPR];
    int n = sat_list(v, spr), sg[VSPR];
    int curtain = find_curtains(v, spr, n, f->height);
    BO->curtains = curtain >= 0;
    s_gn = 0;
    for (int i = 0; i < n; ++i) {
        int dx = 0, dy = 0, m = 0, pi = -1;
        if (spr[i].x != -128) sprite_delta(&spr[i], D, Dy, &dx, &dy, &m, &pi);
        /* SCREEN-ANCHORED (Dec 6, spr1 log: the party hopped 1 screen px at irregular moments
         * while scrolling, because the steady-camera shift - which changes slowly as its buffer
         * refills - moved the party too). A sprite that stays put on screen while the camera
         * moves is the party: it gets no steady shift. While the camera is still, the flag is
         * carried over from the matched sprite of the previous frame (so at a stop the map eases
         * in under the party, and standing NPCs keep moving with the map). */
        spr[i].anch = (D || Dy) ? (m && dx == 0 && dy == 0) : (m && pi >= 0 ? s_pspr[pi].anch : 0);
        if (spr[i].anch == 2) spr[i].anch = 1;               /* carried over from a curtain that is gone */
        if (curtain >= 0 && spr[i].attr == curtain) { spr[i].anch = 2; dx = dy = 0; }
        int an = spr[i].anch;
        if (spr[i].x != -128 && !m) ++s_g_unmatched;
        if (dx != D || dy != Dy) ++s_g_moving_spr;
        int g = 0;
        for (; g < s_gn; ++g) if (s_gdx[g] == dx && s_gdy[g] == dy && s_ganch[g] == an) break;
        if (g == s_gn) {
            if (s_gn < VG) { s_gdx[g] = dx; s_gdy[g] = dy; s_ganch[g] = an; s_grank[g] = INT_MAX; ++s_gn; }
            else {                                           /* too many: closest group */
                int bd = 1 << 30; g = 0;
                for (int k = 0; k < s_gn; ++k) { int d = abs(s_gdx[k] - dx) + abs(s_gdy[k] - dy); if (d < bd) { bd = d; g = k; } }
            }
        }
        sg[i] = g;
        if (spr[i].order < s_grank[g]) s_grank[g] = spr[i].order;
        if (i < VSPR) { s_lspr[i] = spr[i]; s_lsdx[i] = s_gdx[g]; s_lsdy[i] = s_gdy[g]; s_lsn = i + 1; }
    }
    for (int g = 0; g < s_gn; ++g) s_gorder[g] = g;          /* back to front: highest rank first */
    for (int a = 1; a < s_gn; ++a)
        for (int b = a; b > 0 && s_grank[s_gorder[b - 1]] < s_grank[s_gorder[b]]; --b) {
            int t = s_gorder[b]; s_gorder[b] = s_gorder[b - 1]; s_gorder[b - 1] = t;
        }
    int lpos[VG][2];
    for (int k = 0; k < s_gn; ++k) { lpos[s_gorder[k]][0] = k; lpos[s_gorder[k]][1] = VG + k; }
    memcpy(s_cspr, spr, sizeof(VVSpr) * (size_t)n); memcpy(s_csg, sg, sizeof(int) * (size_t)n);
    memcpy(s_clpos, lpos, sizeof lpos); s_cn = n;
    draw_groups(f, pal, 0);
    /* remember this frame's sprites for the next one */
    memcpy(s_pspr, spr, sizeof(VVSpr) * (size_t)n); s_pspr_n = n; s_pspr_ok = 1;
}

/* Layers with sprite groups at offset 0 vs the real picture: differing pixels. */
static unsigned long long check_groups(const VVFrame *f)
{
    unsigned long long d = 0;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        int i = y * VV_W + x, l = (y + VM) * LW + x + VM;
        uint32_t c = s_B0[l];
        if (s_A0[l]) c = s_A0[l];
        if (s_W0[i]) c = s_W0[i];
        for (int k = 0; k < s_gn; ++k) { uint32_t p = s_sg[s_gorder[k]][0].px[y * SPW + SPX + x]; if (p) c = p; }
        if (s_B2[l]) c = s_B2[l];
        if (s_A2[l]) c = s_A2[l];
        if (s_W2[i]) c = s_W2[i];
        for (int k = 0; k < s_gn; ++k) { uint32_t p = s_sg[s_gorder[k]][1].px[y * SPW + SPX + x]; if (p) c = p; }
        d += ((c ^ f->real[y][x]) & 0xFFFFFFu) != 0;
    }
    return d;
}

/* ------------------------------------------------ dither blending (5.3c)
 * Fine 1-px checker / stripe patterns (town fences, shading) flip every pixel
 * between light and dark when they move, which reads as flashing (user, Nov 30:
 * "like the fence in Ninja Gaiden 1-1"). As in WotES, each ABAB colour run that
 * continues on a neighbouring row is shown as the A/B average, the way a TV's
 * blur showed it; still and moving pictures get the same flat shade. Applied to
 * the moving layers (map, sprites) after the exactness check. LUNAR_DITHER_BLEND=0 = off. */
static int s_dither = -1;
/* SEE-THROUGH CHECKERS (Dec 6, Takkar: user "like the Sonic waterfall - fine on a CRT, not on an
 * LED"). The house shadows are plane A checkers of shadow pixels and TRANSPARENT holes (plane B
 * shows through). The ABAB blend above skipped any run with a transparent pixel, so they stayed
 * a raw checker and crawled/flashed when the map moved. Now such a run becomes the shadow colour
 * at 50% alpha over the whole run (holes included): the layer below shows through half, which is
 * the average a CRT gave. Planes A/B high + sprites. LUNAR_SHADOW_BLEND=0 = old behaviour. */
static int s_holes = -1;
static unsigned long long s_dither_px, s_dither_frames, s_hole_px;
static uint8_t s_dm[LH][SPW];
static uint8_t s_op[LH][SPW];                 /* opacity before blending (see-through checker test) */

static void alt_runs(const uint32_t *r, int W, uint8_t *m, int skip_clear)
{
    memset(m, 0, (size_t)W);
    for (int x = 0; x + 3 < W;) {
        if (r[x] != r[x + 1] && r[x] == r[x + 2] && r[x + 1] == r[x + 3] && (!skip_clear || (r[x] && r[x + 1]) || s_holes)) {
            int e = x + 3;
            while (e + 1 < W && r[e + 1] == r[e - 1]) e++;
            memset(m + x, 1, (size_t)(e - x + 1));
            x = e + 1;
        } else x++;
    }
}
static void blend_layer(uint32_t *px, int W, int H, int stride, int skip_clear)
{
    for (int y = 0; y < H; ++y) {
        alt_runs(px + (size_t)y * stride, W, s_dm[y], skip_clear);
        const uint32_t *r = px + (size_t)y * stride;
        for (int x = 0; x < W; ++x) s_op[y][x] = r[x] != 0;
    }
    for (int y = 0; y < H; ++y) {
        uint32_t *r = px + (size_t)y * stride;
        for (int x = 0; x + 3 < W;) {
            int m0 = s_dm[y][x] && ((y > 0 && s_dm[y - 1][x]) || (y + 1 < H && s_dm[y + 1][x]));
            if (m0 && r[x] != r[x + 1] && r[x] == r[x + 2] && r[x + 1] == r[x + 3]) {
                int e = x + 3;
                while (e + 1 < W && r[e + 1] == r[e - 1]) e++;
                uint32_t A = r[x], B = r[x + 1];
                int hole = !A || !B;                          /* see-through checker: half-transparent */
                uint32_t avg = hole ? (((A ? A : B) & 0x00FFFFFFu) | 0x80000000u)
                                    : (((A & 0xFEFEFEFEu) >> 1) + ((B & 0xFEFEFEFEu) >> 1) + (A & B & 0x01010101u)) | 0xFF000000u;
                for (int i = x; i <= e; ++i) {
                    if (!(s_dm[y][i] && ((y > 0 && s_dm[y - 1][i]) || (y + 1 < H && s_dm[y + 1][i])))) continue;
                    /* Dec 6 (user: W, M, (c) in text got grey blocks): a see-through run must be a real
                     * CHECKER - the pixel above or below has the opposite opacity. Letter strokes with
                     * 1-px gaps run straight down (same opacity above/below) and stay as they are. */
                    if (hole && !((y > 0 && s_dm[y - 1][i] && s_op[y - 1][i] != s_op[y][i]) ||
                                  (y + 1 < H && s_dm[y + 1][i] && s_op[y + 1][i] != s_op[y][i]))) continue;
                    r[i] = avg; ++s_dither_px; s_hole_px += hole;
                }
                x = e + 1;
            } else ++x;
        }
    }
}
static void blend_layers(int W, int H)
{
    if (s_dither < 0) {
        const char *e = getenv("LUNAR_DITHER_BLEND");
        s_dither = !(e && *e == '0');
        fprintf(stderr, "[LUNAR-VIDEO] dither blending %s\n", s_dither ? "on" : "off (LUNAR_DITHER_BLEND=0)");
    }
    if (s_holes < 0) {
        const char *e = getenv("LUNAR_SHADOW_BLEND");
        s_holes = !(e && *e == '0');
        fprintf(stderr, "[LUNAR-VIDEO] see-through checkers (shadows) %s\n", s_holes ? "half-transparent" : "left as they are (LUNAR_SHADOW_BLEND=0)");
    }
    if (!s_dither) return;
    blend_layer(s_B0, W + 2 * VM, H + 2 * VM, LW, 0);
    blend_layer(s_B2, W + 2 * VM, H + 2 * VM, LW, 1);
    blend_layer(s_A0, W + 2 * VM, H + 2 * VM, LW, 1);   /* Lunar: plane A moves with the camera */
    blend_layer(s_A2, W + 2 * VM, H + 2 * VM, LW, 1);
    blend_layer(s_S0, W, H, VV_W, 1);
    blend_layer(s_S2, W, H, VV_W, 1);
    if (s_glide_ok)
        for (int g = 0; g < s_gn; ++g) for (int k = 0; k < 2; ++k) {
            VVSLayer *L = &s_sg[g][k];
            if (L->x1 > L->x0) blend_layer(&L->px[L->y0 * SPW + SPX + L->x0], L->x1 - L->x0, L->y1 - L->y0, SPW, 1);
        }
    ++s_dither_frames;
}

/* SOFTEN BUSY FLOORS (Dec 1, measured on the Magmal cave floor: 58% black with
 * single brown/olive dots). Moving 1-px high-contrast detail twinkles (eye not yet
 * following at the start of a walk) and crawls at non-whole scales. Each map pixel
 * is pulled toward the mean of its 4 neighbours: light 35%, strong 60% (simulated
 * shimmer 63% / 39% of the original). Always applied, also while standing, so
 * nothing switches when a walk starts. Plane B layers only: sprites, the side
 * panel (plane A/window) and battles/menus are untouched. LUNAR_SOFTEN=0/1/2. */
static int s_soften = -1;
/* Dec 5: Medium added (Lunar town cobblestones, simulated start-of-walk flicker vs Off:
 * Light 54%, Medium 37%, Strong 34%). 0 Off, 1 Light 35%, 2 Medium 50%, 3 Strong 60%. */
static unsigned soften_amount(int level) { return level >= 3 ? 154u : level == 2 ? 128u : 90u; }
static uint32_t s_soft_src[LH * LW];
static void soften_layer(uint32_t *px, int W, int H, int stride, int alpha_layer, unsigned a)
{
    for (int y = 0; y < H; ++y) memcpy(&s_soft_src[(size_t)y * LW], px + (size_t)y * stride, (size_t)W * sizeof *px);
    for (int y = 0; y < H; ++y) {
        const uint32_t *r = &s_soft_src[(size_t)y * LW];
        uint32_t *o = px + (size_t)y * stride;
        for (int x = 0; x < W; ++x) {
            uint32_t c = r[x];
            if (alpha_layer && !c) continue;            /* transparent stays transparent */
            uint32_t n4[4] = { x > 0 ? r[x - 1] : c, x + 1 < W ? r[x + 1] : c,
                               y > 0 ? r[x - LW] : c, y + 1 < H ? r[x + LW] : c };
            unsigned sr = 0, sg = 0, sb = 0;
            for (int k = 0; k < 4; ++k) {
                uint32_t n = (alpha_layer && !n4[k]) ? c : n4[k];   /* no bleed from empty pixels */
                sr += (n >> 16) & 255u; sg += (n >> 8) & 255u; sb += n & 255u;
            }
            unsigned cr = (c >> 16) & 255u, cg = (c >> 8) & 255u, cb = c & 255u;
            cr = (cr * (256u - a) + (sr / 4u) * a + 128u) >> 8;
            cg = (cg * (256u - a) + (sg / 4u) * a + 128u) >> 8;
            cb = (cb * (256u - a) + (sb / 4u) * a + 128u) >> 8;
            o[x] = (c & 0xFF000000u) | cr << 16 | cg << 8 | cb;   /* keep alpha (half-transparent shadows) */
        }
    }
}
/* WIDESCREEN SIDES. Believed only when every tile of the picture is the map's, or a menu lies
 * inside it with the picture's edge still the map's (lunar_wide.c). Measured over 48,000 frames
 * in 8 places: true for every map picture that is not black; the memory changes to the next map
 * only on black. If it ever is not, the last sides are kept for that frame and counted. */
#define SIDE_FEW 600                              /* px of 57,344 */
static int s_wide, s_side_seen, s_side_y; static unsigned long long s_side_few, s_side_few_max; static int s_side_run;
static const SegaCDMachine *s_mach;
static unsigned long long s_side_frames, s_side_held, s_side_gone, s_seam_px, s_seam_bad, s_seam_first;
static unsigned long long s_side_none;
static double s_side_ms, s_side_ms_max, s_side_t;
static unsigned long long s_seam_l[4]; static int s_side_exact;
void lunar_video_set_wide(int on) { s_wide = on != 0; }
static void soften_layer(uint32_t *px, int W, int H, int stride, int alpha_layer, unsigned a);
static unsigned soften_amount(int level);
/* THE END OF THE MAP (Dec 26, the user chose "the view stops, the picture stays full"). The frame
 * shows view = width + 2 * side px of the map. Where it would look beyond the map, the whole
 * picture moves sideways instead, so the map stands still on the screen and the party walks out of
 * the middle. The map slows down over 2 * EDGE px before it stops: a hard stop would be the
 * start / stop flash again. Returns the px everything moves to the right (at the map's left end
 * negative). x = place of the shown picture in the map, with the steady camera's trailing. */
#define EDGE 24.0
static double view_shift(double x, int map_w, int width, int side)
{
    double left = x - side, range = map_w - (width + 2.0 * side), to, k = EDGE;
    if (range <= 0.0) return left - range / 2.0;     /* smaller than the screen: in the middle */
    if (k > range / 2.0) k = range / 2.0;
    if (k > side) k = side;
    if (left <= -k) to = 0.0;
    else if (left < k) to = (left + k) * (left + k) / (4.0 * k);
    else if (left <= range - k) to = left;
    else if (left < range + k) { double d = range + k - left; to = range - d * d / (4.0 * k); }
    else to = range;
    /* Past an end of the map (the ice cave, lunar_wide.c): the frame ends where the game's picture ends. */
    return left - to > side ? side : left - to < -side ? -side : left - to;
}
static int s_view_side = LUNAR_WIDE_SIDE;         /* what the window has room for */
void lunar_video_set_view_side(int side) { s_view_side = side < 0 ? 0 : side > LUNAR_WIDE_SIDE ? LUNAR_WIDE_SIDE : side; }
/* BATTLES (Dec 27, the user chose "mirrored"). Nothing wider than 272 px is stored, so beyond the
 * background's own ends it is shown mirrored. Its clean copy in Word RAM gives also what lies behind the
 * boxes; colours are the frame's own, so fades and magic flashes cover the whole width. */
static uint8_t s_bat_px[LUNAR_BATTLE_H][LUNAR_BATTLE_W];
static uint32_t s_bat_pal[2][64], s_bat_back;
static int s_bat_state, s_bat_seen;
static unsigned long long s_bat_frames, s_bat_held, s_bat_gone;
static int battle_find(const VVFrame *f)              /* once per game frame */
{
    const GVDP *v = &f->vdp;
    s_bat_state = s_wide && s_mach ? lunar_wide_battle(v, s_mach->devices.word, f->width, f->height) : 0;
    if (!s_bat_state) {
        int dark = 1;
        for (int i = 0; i < 64 && dark; ++i) dark = (v->cram[i] & 0x1FFu) == 0;
        /* only a visible battle scene that lost its background counts */
        if (s_bat_seen && !dark && s_wide && s_mach && s_mach->devices.word[0x1F101] == 0x11) ++s_bat_gone;
        s_bat_seen = 0;
        return 0;
    }
    s_bat_seen = 1; ++s_bat_frames; s_bat_held += s_bat_state == 2;
    lunar_wide_pixels(v, s_mach->devices.word, 0, 0, 0, LUNAR_BATTLE_W, LUNAR_BATTLE_H, &s_bat_px[0][0], LUNAR_BATTLE_W);
    for (int i = 0; i < 64; ++i) {
        s_bat_pal[1][i] = genesis_dac_cram_to_argb(v->cram[i], 0) | 0xFF000000u;
        s_bat_pal[0][i] = (v->reg[12] & 8u) ? genesis_dac_cram_to_argb(v->cram[i], GENESIS_DAC_SHADOW) | 0xFF000000u : s_bat_pal[1][i];
    }
    s_bat_back = s_bat_pal[0][v->reg[7] & 63u];
    return s_bat_state;
}
/* Background px (x, y) of the picture scrolled by (bx, by), mirrored at its ends. *high = in front of sprites. */
static uint32_t battle_px(int x, int y, int bx, int by, int *high)
{
    x += bx; y = (y + by) & (LUNAR_BATTLE_H - 1);
    while (x < 0 || x >= LUNAR_BATTLE_W) x = x < 0 ? -1 - x : 2 * LUNAR_BATTLE_W - 1 - x;
    unsigned b = s_bat_px[y][x];
    *high = (b & 0xC0u) == 0xC0u;
    return (b & 64u) ? s_bat_pal[b >> 7][b & 63u] : s_bat_back;
}
static int battle_bx(const GVDP *v, uint32_t entry) { return ((-(int)rd16(v, hs_base(v) + entry * 4u + 2u) + 256) & 511) - 256; }
static void battle_sides(const VVFrame *f)            /* the strips for the layered picture, as on a map */
{
    const GVDP *v = &f->vdp;
    int W = f->width, h = f->height + 2 * VM, bx = battle_bx(v, 0), by = v->vsram[1] & 0xFF, hi;
    BO->bat = 1; BO->map_x = BO->map_w = 0;
    for (int s = 0; s < 2; ++s) {
        int n = LUNAR_WIDE_SIDE + VM + SO, x = s ? W - SO : -LUNAR_WIDE_SIDE - VM;
        uint32_t *B0 = BO->side[s][0], *B2 = BO->side[s][2];
        BO->side_w[s] = LUNAR_WIDE_SIDE;
        BO->side_full[s][0] = 1; BO->side_full[s][1] = BO->side_full[s][2] = BO->side_full[s][3] = 0;
        for (int j = 0; j < h; ++j) for (int i = 0; i < n; ++i) {
            uint32_t c = battle_px(x + i, j - VM, bx, by, &hi);
            B0[j * SW + i] = c; B2[j * SW + i] = hi ? c : 0;
            BO->side[s][1][j * SW + i] = BO->side[s][3][j * SW + i] = 0;
            BO->side_full[s][2] |= hi;
        }
        for (int j = 0; j < h; ++j) for (int i = 0; i < VM; ++i) {      /* the middle's own margins */
            int l = j * LW + (s ? W + VM : 0) + i, k = j * SW + (s ? SO : LUNAR_WIDE_SIDE) + i;
            s_B0[l] = B0[k]; s_B2[l] = B2[k];
        }
    }
    for (int e = 0; e < 2; ++e) for (int j = 0; j < VM; ++j) for (int x = 0; x < W; ++x) {
        int y = (e ? f->height : -VM) + j, l = (y + VM) * LW + x + VM;
        s_B0[l] = battle_px(x, y, bx, by, &hi); s_B2[l] = hi ? s_B0[l] : 0;
    }
    BO->side_ok = 2; s_side_seen = 0; s_side_exact = 0; s_side_t = 0;
}
/* The last proven sides as colour numbers, so that kept sides still fade with the picture. */
static struct { LunarWideFrame w; uint64_t edge; int now; uint8_t side[2][2][LH * SW], row[2][2][VM * VV_W]; } s_keep;
static void build_sides(const VVFrame *f, const uint32_t *pal)
{
    LunarWideFrame w;
    const GVDP *v = &f->vdp;
    int H = f->height, dark = 1;
    BO->side_ok = 0; BO->bat = 0;
    if (!s_wide || !s_mach) { s_side_seen = 0; return; }
    if (s_bat_state) { battle_sides(f); return; }
    double t0 = now_ms();
    uint64_t edge = lunar_wide_edge(v, f->width, H);
    s_keep.now = 0;
    if (lunar_wide_find(v, s_mach->devices.word, s_mach->devices.prg, f->width, H, &w) < LUNAR_WIDE_COVERED) {
        if (v->reg[1] & 0x40u) for (int i = 0; i < 64 && dark; ++i) dark = (v->cram[i] & 0x1FFu) == 0;
        /* The game's own Load erases the map while its picture stays for 3 s: same edge = same place.
         * Until the first black picture; what comes after it is something new. */
        if (!s_side_seen || dark || (edge != s_keep.edge && w.state != LUNAR_WIDE_DIFFERENT)) {
            s_side_gone += s_side_seen && !dark; s_side_seen = 0; s_side_none += !dark && w.state == LUNAR_WIDE_DIFFERENT;
            return;
        }
        w = s_keep.w; s_keep.now = 1; ++s_side_held;
    } else { s_keep.w = w; s_keep.edge = edge; }
    int h = H + 2 * VM;
    BO->map_x = w.x; BO->map_w = w.map_w; s_side_y = w.y;
    for (int s = 0; s < 2; ++s) {
        /* how much of this side the view can show (the shown camera trails by up to VM), + 2 px */
        double a = view_shift(w.x - VM, w.map_w, f->width, LUNAR_WIDE_SIDE), b = view_shift(w.x + VM, w.map_w, f->width, LUNAR_WIDE_SIDE);
        double need = s ? -(a < b ? a : b) : (a > b ? a : b);
        int sw = LUNAR_WIDE_SIDE + (need > 0 ? (int)need + 2 : 0);
        if (sw > 2 * LUNAR_WIDE_SIDE) sw = 2 * LUNAR_WIDE_SIDE;
        BO->side_w[s] = sw;
        int n = sw + VM + SO, x = w.x + (s ? f->width - SO : -sw - VM), y = w.y - VM;
        uint8_t (*px)[LH * SW] = s_keep.side[s];
        if (!s_keep.now) for (int p = 0; p < 2; ++p) lunar_wide_pixels(v, s_mach->devices.word, p, x, y, n, h, px[p], SW);
        uint32_t *B0 = BO->side[s][0], *A0 = BO->side[s][1], *B2 = BO->side[s][2], *A2 = BO->side[s][3];
        uint32_t back = argb(pal, v->reg[7] & 63u);
        int full[4] = {1, 0, 0, 0};
        for (int j = 0; j < h; ++j) for (int i = 0; i < n; ++i) {
            int k = j * SW + i, X = x + i, in = X >= w.lo && X < w.hi && y + j >= 0 && y + j < w.map_h;
            unsigned a = px[1][k], b = px[0][k];
            uint32_t cb = (b & 64u) ? argb(pal, b) : in ? back : 0xFF000000u, ca = (a & 64u) ? argb(pal, a) : 0;   /* beyond the map: black */
            B0[k] = cb; B2[k] = (b & 0xC0u) == 0xC0u ? cb : 0;
            A0[k] = (a & 128u) ? 0 : ca; A2[k] = (a & 128u) ? ca : 0;
            full[1] |= A0[k] != 0; full[2] |= B2[k] != 0; full[3] |= A2[k] != 0;
        }
        memcpy(BO->side_full[s], full, sizeof full);
        /* The middle's own margins (seen when the steady camera trails) get the true map too. */
        uint32_t *mid[4] = {s_B0, s_A0, s_B2, s_A2};
        for (int l = 0; l < 4; ++l) for (int j = 0; j < h; ++j)
            memcpy(&mid[l][j * LW + (s ? f->width + VM : 0)], &BO->side[s][l][j * SW + (s ? SO : sw)], VM * sizeof(uint32_t));
    }
    for (int e = 0; e < 2; ++e) {                    /* and above / below the picture */
        uint8_t (*row)[VM * VV_W] = s_keep.row[e];
        int y0 = e ? H : -VM;
        if (!s_keep.now) for (int p = 0; p < 2; ++p) lunar_wide_pixels(v, s_mach->devices.word, p, w.x, w.y + y0, f->width, VM, row[p], VV_W);
        for (int j = 0; j < VM; ++j) for (int x = 0; x < f->width; ++x) {
            int l = (y0 + j + VM) * LW + x + VM, in = w.y + y0 + j >= 0 && w.y + y0 + j < w.map_h;
            unsigned a = row[1][j * VV_W + x], b = row[0][j * VV_W + x];
            uint32_t cb = (b & 64u) ? argb(pal, b) : in ? argb(pal, v->reg[7] & 63u) : 0xFF000000u, ca = (a & 64u) ? argb(pal, a) : 0;
            s_B0[l] = cb; s_B2[l] = (b & 0xC0u) == 0xC0u ? cb : 0;
            s_A0[l] = (a & 128u) ? 0 : ca; s_A2[l] = (a & 128u) ? ca : 0;
        }
    }
    s_nonempty[1] |= BO->side_full[0][1] | BO->side_full[1][1]; s_nonempty[4] |= BO->side_full[0][3] | BO->side_full[1][3];
    s_side_ms += s_side_t = now_ms() - t0;
    BO->side_ok = 2; s_side_seen = 1; s_side_exact = !s_keep.now && w.state == LUNAR_WIDE_EXACT; ++s_side_frames;
}
/* PEOPLE AT THE SIDES (Dec 26). Measured in the sprite table: the game keeps sending people until
 * they are about 80 px left and 128 px right of the picture, with their graphics loaded; only the
 * screen cuts them off. So they are drawn from the same table, into the same groups as everybody
 * else: one glide, no seam at the old edge. Nothing is added unless the sides show the map. */
static int s_people = 1;                             /* LUNAR_WIDE_PEOPLE=0: sides without people */
/* A person's place in the map is in its record (Word RAM $2E350 + $F8 * k: +4 = 1 in use, +$E x,
 * +$12 y of the feet, +$90 who). Measured: sent while -80 < x < 350..390, seen from the picture.
 * That is enough for 71 px, but at the right end of a map the view stops and shows up to 142 px
 * on the left, and the steady camera trails by a few px. So the last look of everybody at the
 * sides is kept and drawn at the record's own place while the game sends nothing for it. */
#define PEOPLE 28
#define LOOKS 6
typedef struct { int dx, dy, w, h, prio; uint8_t px[32 * 32]; } VVLook;   /* px: colour 0..63, 255 = empty */
static struct { int n, who, sent; VVLook part[LOOKS]; } s_look[PEOPLE];
static uint64_t s_look_map; static unsigned long long s_kept_people;
static int sprite_index(const GVDP *v, const VVSpr *sp, int px, int py)   /* colour 0..63 or 255 */
{
    int tx = (sp->attr & 0x800) ? sp->w - 1 - px : px, ty = (sp->attr & 0x1000) ? sp->h - 1 - py : py;
    uint32_t tile = ((uint32_t)(sp->attr & 0x7FF) + (uint32_t)((tx >> 3) * (sp->h / 8) + (ty >> 3))) & 0x7FFu;
    uint8_t byte = v->vram[(tile * 32u + (uint32_t)(ty & 7) * 4u + (uint32_t)((tx & 7) >> 1)) & 0xFFFFu];
    int c = (tx & 1) ? byte & 15 : byte >> 4;
    return c ? ((sp->attr >> 13) & 3) * 16 + c : 255;
}
static void kept_people(const VVFrame *f, const uint32_t *pal)
{
    if (BO->side_ok != 2 || BO->bat) return;          /* the map's place is known for this frame */
    const GVDP *v = &f->vdp;
    const uint8_t *word = s_mach->devices.word;
    static int rx[PEOPLE], ry[PEOPLE], in[PEOPLE];   /* kept: while the map is gone from memory, the last places */
    int W = f->width, H = f->height, seen = 0;
    uint64_t map = (uint64_t)BO->map_w * 1000003u;
    if (s_keep.now) map = s_look_map;
    else for (int i = 0; i < 256; ++i) map = (map ^ word[0x18000 + i] ^ (uint64_t)word[0x1F100 + i] << 8) * 1099511628211ull;
    if (map != s_look_map) { memset(s_look, 0, sizeof s_look); s_look_map = map; }
    for (int k = 0; k < PEOPLE; ++k) {
        const uint8_t *r = word + 0x2E350 + k * 0xF8;
        if (s_keep.now) { s_look[k].sent = 0; seen |= in[k] && (rx[k] < -16 || rx[k] > W + 16); continue; }
        #define RW(o) (r[o] << 8 | r[(o) + 1])
        rx[k] = RW(0x0E) - BO->map_x; ry[k] = RW(0x12) - s_side_y;
        in[k] = RW(4) == 1 && RW(0x0E) > 0 && RW(0x0E) < BO->map_w;
        if (!in[k] || RW(0x90) != s_look[k].who) { s_look[k].n = 0; s_look[k].who = RW(0x90); }
        #undef RW
        s_look[k].sent = 0;
        seen |= in[k] && (rx[k] < -16 || rx[k] > W + 16);
    }
    /* GONE (Dec 28, Ronfar in the ice cave): healed, he joins the party, but his record stays in use at the old
     * place, and his last look was drawn there: two Ronfars. So whoever stands inside the picture without any
     * sprite near is not there: his look is forgotten. A person who is there gets a new one on the way out. */
    for (int k = 0; k < PEOPLE && !s_keep.now; ++k) {
        if (!in[k] || !s_look[k].n || rx[k] < 8 || rx[k] > W - 8 || ry[k] < 24 || ry[k] > H - 8) continue;
        int near = 0;
        for (int i = 0; i < s_cn && !near; ++i) {
            const VVSpr *sp = &s_cspr[i];
            int d = abs(sp->x + sp->w / 2 - rx[k]), e = ry[k] - (sp->y + sp->h);
            near = sp->x != -128 && d <= 28 && e >= -8 && e <= 40;
        }
        if (!near) s_look[k].n = 0;
    }
    if (!seen) return;
    for (int i = 0; i < s_cn; ++i) {                  /* who does each sprite outside the picture belong to? */
        const VVSpr *sp = &s_cspr[i];
        if (sp->x == -128 || (sp->x + sp->w > -8 && sp->x < W + 8)) continue;
        int best = 1 << 30, who = -1;
        for (int k = 0; k < PEOPLE; ++k) {
            int d = abs(sp->x + sp->w / 2 - rx[k]), e = ry[k] - (sp->y + sp->h);
            if (in[k] && d <= 28 && e >= -8 && e <= 40 && d + abs(e) < best) { best = d + abs(e); who = k; }
        }
        if (who < 0) continue;
        if (!s_look[who].sent) { s_look[who].sent = 1; s_look[who].n = 0; }
        if (s_look[who].n >= LOOKS) continue;
        VVLook *l = &s_look[who].part[s_look[who].n++];
        l->dx = sp->x - rx[who]; l->dy = sp->y - ry[who]; l->w = sp->w; l->h = sp->h; l->prio = sp->attr >> 15 & 1;
        for (int y = 0; y < sp->h; ++y) for (int x = 0; x < sp->w; ++x) l->px[y * 32 + x] = (uint8_t)sprite_index(v, sp, x, y);
    }
    int g = -1;
    for (int k = 0; k < PEOPLE; ++k) {
        if (!in[k] || s_look[k].sent || !s_look[k].n || (rx[k] >= -62 && rx[k] <= W + 44)) continue;
        if (rx[k] < -SPX - 32 || rx[k] > W + SPX + 32) continue;
        if (g < 0) {                                  /* they move with the map */
            for (g = 0; g < s_gn; ++g) if (s_glide_ok == 2 || (s_gdx[g] == s_lay_D && s_gdy[g] == s_lay_Dy && !s_ganch[g])) break;
            if (g == s_gn) {
                if (s_gn < VG) { s_gdx[g] = s_lay_D; s_gdy[g] = s_lay_Dy; s_ganch[g] = 0; s_grank[g] = INT_MAX; s_gorder[s_gn++] = g; }
                else {                                /* all in use: the nearest one, as for everybody else */
                    int bd = 1 << 30; g = 0;
                    for (int i = 0; i < s_gn; ++i) {
                        int d = abs(s_gdx[i] - s_lay_D) + abs(s_gdy[i] - s_lay_Dy) + s_ganch[i];
                        if (d < bd) { bd = d; g = i; }
                    }
                }
            }
        }
        for (int i = s_look[k].n - 1; i >= 0; --i) {
            const VVLook *l = &s_look[k].part[i];
            VVSLayer *L = &s_sg[g][l->prio];
            for (int y = 0; y < l->h; ++y) for (int x = 0; x < l->w; ++x) {
                int X = rx[k] + l->dx + x, Y = ry[k] + l->dy + y, c = l->px[y * 32 + x];
                if (c == 255 || Y < 0 || Y >= H || X < -SPX || X >= W + SPX || (X >= 0 && X < W)) continue;
                L->px[Y * SPW + SPX + X] = argb(pal, (unsigned)c);
                if (X < L->x0) L->x0 = X;
                if (X + 1 > L->x1) L->x1 = X + 1;
                if (Y < L->y0) L->y0 = Y;
                if (Y + 1 > L->y1) L->y1 = Y + 1;
            }
        }
        ++s_kept_people;
    }
}
static void side_people(const VVFrame *f, const uint32_t *pal)
{
    if (!BO->side_ok || !s_people) return;
    if (!s_glide_ok) {                               /* a frame with still sprites: one still group holds them all */
        clear_groups();
        s_gn = 1; s_gdx[0] = s_gdy[0] = s_ganch[0] = s_grank[0] = s_gorder[0] = 0;
        s_cn = sat_list(&f->vdp, s_cspr);
        memset(s_csg, 0, sizeof s_csg); s_clpos[0][0] = 0; s_clpos[0][1] = VG;
        for (int k = 0; k < 2; ++k) {
            VVSLayer *L = &s_sg[0][k];
            if (!s_nonempty[k ? 5 : 2]) continue;
            for (int y = 0; y < f->height; ++y) memcpy(&L->px[y * SPW + SPX], &(k ? s_S2 : s_S0)[y * VV_W], (size_t)f->width * 4u);
            L->x0 = 0; L->y0 = 0; L->x1 = f->width; L->y1 = f->height;
        }
        s_glide_ok = 2;
    }
    draw_groups(f, pal, 1);
    kept_people(f, pal);
}
static int map_there(const VVFrame *f)
{
    LunarWideFrame w;
    return s_mach && lunar_wide_find(&f->vdp, s_mach->devices.word, s_mach->devices.prg, f->width, f->height, &w) >= LUNAR_WIDE_COVERED;
}
/* Second half, after the middle's fine patterns and floors: the same for the strips. */
static void finish_sides(const VVFrame *f)
{
    if (BO->side_ok != 2) return;                    /* none, or the last ones kept */
    int H = f->height, h = H + 2 * VM;
    double t0 = now_ms();
    BO->side_ok = 1;
    for (int s = 0; s < 2; ++s) {
        uint32_t *B0 = BO->side[s][0], *A0 = BO->side[s][1], *B2 = BO->side[s][2], *A2 = BO->side[s][3];
        int n = BO->side_w[s] + VM + SO;
        if (s_dither > 0) { blend_layer(B0, n, h, SW, 0); blend_layer(A0, n, h, SW, 1); blend_layer(B2, n, h, SW, 1); blend_layer(A2, n, h, SW, 1); }
        if (s_soften > 0) { soften_layer(B0, n, h, SW, 0, soften_amount(s_soften)); soften_layer(B2, n, h, SW, 1, soften_amount(s_soften)); }
    }
    if (s_csv && s_side_exact) {     /* check mode: the strips' overlap must be the middle's own pixels */
        const uint32_t *mid[4] = {s_B0, s_A0, s_B2, s_A2};
        for (int s = 0; s < 2; ++s) for (int p = 0; p < 4; ++p) for (int y = 0; y < H; ++y) for (int i = 0; i < SO - 6; ++i) {
            int x = s ? f->width - 1 - i : i, si = s ? x - f->width + SO : x + BO->side_w[0] + VM;
            ++s_seam_px;
            if (BO->side[s][p][(y + VM) * SW + si] != mid[p][(y + VM) * LW + x + VM]) { ++s_seam_bad; ++s_seam_l[p]; if (!s_seam_first) s_seam_first = s_mach->frames; }
        }
    }
    double ms = now_ms() - t0; s_side_ms += ms; if (ms + s_side_t > s_side_ms_max) s_side_ms_max = ms + s_side_t;
}

static void soften_layers(int W, int H)
{
    if (s_soften < 0) {
        const char *e = getenv("LUNAR_SOFTEN");
        s_soften = e && *e ? (*e - '0' < 0 ? 0 : *e - '0' > 3 ? 3 : *e - '0') : 1;
    }
    if (!s_soften) return;
    unsigned a = soften_amount(s_soften);            /* 0.60 / 0.35 of 256 */
    soften_layer(s_B0, W + 2 * VM, H + 2 * VM, LW, 0, a);
    soften_layer(s_B2, W + 2 * VM, H + 2 * VM, LW, 1, a);
}
void lunar_video_set_soften(int level) { s_soften = level < 0 ? 0 : level > 3 ? 3 : level; }

/* Same softening for pictures shown WITHOUT layers (Dec 1: user saw soft -> sharp ->
 * soft at battle start/end: those effect frames and battles used the raw picture).
 * Background pixels only, judged from the final VDP state's composition; a
 * neighbour that is not background counts as the pixel itself (no bleeding of
 * sprites or text into the background). Field frames (320 px) and battles
 * (256 px + cell h-scroll); movies, title and menus stay as they are. */
/* Battle sides for a picture shown without layers (Battle speed 2x and up shows only such): the same
 * mirrored background, softened like soft_picture does it, line by line at the scroll that line had,
 * and the parts of the sprites that reach over the old edge. */
static double s_bat_ms, s_bat_ms_max; static unsigned long long s_bat_plain;
static void plain_sides(const VVFrame *f)
{
    double t0 = now_ms();
    static uint32_t t[2][GVDP_MAX_HEIGHT * (LUNAR_WIDE_SIDE + SO)];
    const int n = LUNAR_WIDE_SIDE + SO;
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height, hi;
    BO->plain_ok = 0;
    if (!s_bat_state) return;
    for (int s = 0; s < 2; ++s) {
        for (int y = 0; y < H; ++y) for (int i = 0; i < n; ++i)
            t[s][y * n + i] = battle_px((s ? W - SO : -LUNAR_WIDE_SIDE) + i, y, f->bx[y], f->by[y], &hi);
        if (s_soften > 0) soften_layer(t[s], n, H, n, 0, soften_amount(s_soften));
        for (int y = 0; y < H; ++y) memcpy(&BO->plain[s][y * LUNAR_WIDE_SIDE], &t[s][y * n + (s ? SO : 0)], LUNAR_WIDE_SIDE * sizeof(uint32_t));
    }
    VVSpr spr[VSPR];
    for (int k = sat_list(v, spr) - 1; s_people && k >= 0; --k) {      /* back sprites first */
        const VVSpr *sp = &spr[k];
        if (sp->x == -128 || (sp->x >= 0 && sp->x + sp->w <= W)) continue;
        for (int py = 0; py < sp->h; ++py) for (int px = 0; px < sp->w; ++px) {
            int x = sp->x + px, y = sp->y + py, s = x >= W, i = s ? x - W : x + LUNAR_WIDE_SIDE, c;
            if (y < 0 || y >= H || (x >= 0 && x < W) || i < 0 || i >= LUNAR_WIDE_SIDE || (c = sprite_index(v, sp, px, py)) == 255) continue;
            BO->plain[s][y * LUNAR_WIDE_SIDE + i] = s_bat_pal[1][c];
        }
    }
    BO->plain_ok = 1;
    t0 = now_ms() - t0; s_bat_ms += t0; ++s_bat_plain; if (t0 > s_bat_ms_max) s_bat_ms_max = t0;
}
const uint32_t *lunar_video_plain_side(int side)
{
    const VVOut *F = &s_out[s_bi ^ 1];                 /* the shown bank */
    return s_layers_on && F->plain_ok ? F->plain[side != 0] : NULL;
}
static VVRows s_srows;
static void soft_picture(const VVFrame *f)
{
    s_soft_ok = 0;
    if (s_soften < 0) { const char *e = getenv("LUNAR_SOFTEN"); s_soften = e && *e ? (*e >= '0' && *e <= '3' ? *e - '0' : 1) : 1; }
    if (!s_soften || f->bad || f->height > VV_H || f->height > GVDP_MAX_HEIGHT || f->width > VV_W) return;
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height;
    if (!(W == 320 || W == 256)) return;   /* Lunar: 256 px fields + battles, full or cell scroll */
    if (!capture_rows(v, W, H, &s_srows)) return;
    unsigned a = soften_amount(s_soften);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            uint32_t c = f->real[y][x];
            if (s_srows.src[y][x] != 0) { s_soft[y][x] = c; continue; }
            int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
            unsigned sr = 0, sg = 0, sb = 0;
            for (int k = 0; k < 4; ++k) {
                uint32_t n = c;
                if (nx[k] >= 0 && nx[k] < W && ny[k] >= 0 && ny[k] < H && s_srows.src[ny[k]][nx[k]] == 0)
                    n = f->real[ny[k]][nx[k]];
                sr += (n >> 16) & 255u; sg += (n >> 8) & 255u; sb += n & 255u;
            }
            unsigned cr = (c >> 16) & 255u, cg = (c >> 8) & 255u, cb = c & 255u;
            cr = (cr * (256u - a) + (sr / 4u) * a + 128u) >> 8;
            cg = (cg * (256u - a) + (sg / 4u) * a + 128u) >> 8;
            cb = (cb * (256u - a) + (sb / 4u) * a + 128u) >> 8;
            s_soft[y][x] = 0xFF000000u | cr << 16 | cg << 8 | cb;
        }
    s_soft_ok = 1; s_soft_w = (unsigned)W; s_soft_h = (unsigned)H;
}
const uint32_t *lunar_video_soft_picture(unsigned width, unsigned height)
{
    const VVOut *F = &s_out[s_bi ^ 1];                 /* the shown bank */
    return F->soft_ok && width == F->soft_w && height == F->soft_h ? &F->soft[0][0] : NULL;
}

/* STEADY CAMERA (Dec 5, measured hr4): walking in towns/dungeons the game's camera moves
 * 2 px a frame but STOPS for one frame about every 9 (likely a lag frame while a new map
 * row is loaded): "^^^^^^^^.^^^^^^^^.". Smoothed at 240 Hz that stop reads as a stutter.
 * The shown camera V follows the real one W at the recent average speed m (last 9
 * frames of this walk) and keeps about one frame of motion in hand, so it glides
 * through the stop: v = m + a*(lag - m), a = 0.1. It never passes the real camera and
 * never moves backwards; when the walk ends it eases in from behind. Simulated on the
 * measured pattern: 1.64..1.85 px per frame instead of 2,2,..,0; lag <= ~2.5 px.
 * Everything in the world (planes + sprites) shifts by the same lag g(p), so nothing
 * separates. A cut or a frame without layers resets it. LUNAR_STEADY_CAMERA=0 = off. */
typedef struct { double lag; int hist[32], nh, zeros, still, ramp; double ge0, gslope, pg, pe0, pslope; } VVSteady;
static VVSteady s_st[2];
static int s_steady = -1;
/* GENTLE START (Dec 5, user idea session; ON by default since the user tested it): the start-of-walk flash on busy floors comes
 * from the eye needing ~0.1-0.2 s to start following; until then the floor slides across
 * the retina at full speed. When a walk starts from standing (camera still >= 8 frames),
 * the shown camera speeds up evenly over GS_RAMP frames (0.22 .. 2.0 px at 2 px walks) so
 * the eye locks on while the floor is still slow. Everything moves together; the picture
 * trails the press by up to ~8 px for 0.15 s. Simulated: then a steady 2.0, the game's
 * first pause absorbed. Part of the steady camera; on by default (F1 switch). */
#define GS_RAMP 9
static int s_gentle;
void lunar_video_set_gentle(int on) { s_gentle = on != 0; }
static int s_fast;                             /* battle fast-forward running (main thread sets, builder reads) */
void lunar_video_set_fast(int on) { s_fast = on != 0; }
static int s_shown_hint = 1;
void lunar_video_set_shown_hint(int shown) { s_shown_hint = shown != 0; }
static void steady_reset(void) { memset(s_st, 0, sizeof s_st); memset(BO->g, 0, sizeof BO->g); memset(BO->pg, 0, sizeof BO->pg); }
static int s_party_follow = -1;               /* LUNAR_PARTY_FOLLOW=0: the old screen-anchored party */
void lunar_video_set_steady(int on) { s_steady = on != 0; }   /* read by the builder next frame */
/* v2 (Dec 5, tuned on hr7.csv = the user's town walk): the pauses come every 8..50 frames,
 * irregularly. v1 (average speed, 1 frame in hand) dipped 2.00 -> 1.62 at each pause and
 * stepped back up later. v2 keeps a BUFFER: the shown camera trails the real one by about
 * L = 3 frames of walking (6 px in towns, 3 px on the 1-px world map), moves at the walk's
 * own speed s (median of the last 16 steps), and refills the buffer gently:
 * v = s + 0.05*(lag_after_real_move - s - L). A pause just uses up buffer. On hr7 this gives
 * 1.70..2.00 px per frame inside walks, never more than 0.10 px change from one frame to
 * the next (v1: up to 0.38 vertical / 0.77 horizontal). Never ahead of the real camera,
 * never backwards; 3 frames without a move = the walk ended -> ease in from behind. */
static int sgn_i(int x) { return (x > 0) - (x < 0); }
/* v3 (Dec 6, town1.csv: entering a town the game moves 14 frames, stops 3, repeatedly, for
 * ~3 s while it streams from the disc). v2 called 3 still frames "walk ended" and its speed
 * (median of moving steps = 2.0) was above the real average (1.65), so the 6 px buffer
 * drained and the picture stopped at every pause. v3: speed = TRIANGLE-weighted mean of
 * the last 32 frames of this walk INCLUDING pauses (pauses fade in and out, no steps),
 * buffer L = 5 frames of that speed, a walk ends after 8 still frames, and from the 2nd still
 * frame the speed is capped at half the remaining lag (eases out at a real stop).
 * Offline on the real sequences (~/scratch/steady2.py): town entrance 1.5..1.8 px/frame
 * (v2 dropped to 0, max jump 1.70 -> 0.25); normal walks unchanged. */
static void steady_axis(VVSteady *a, int d)
{
    double e_prev = a->lag, e = e_prev + d;               /* real - shown, after this frame's move */
    int any = 0;
    for (int i = 0; i < a->nh; ++i) any |= a->hist[i] != 0;
    int starting = d && !any && a->still >= 8 && s_gentle;  /* a walk from standing */
    a->still = d ? 0 : a->still + 1;
    a->zeros = d ? 0 : a->zeros + 1;
    if (d) for (int i = 0; i < a->nh; ++i) if (a->hist[i] && sgn_i(a->hist[i]) != sgn_i(d)) { a->nh = 0; break; }   /* turned round */
    if (a->zeros >= 8) { a->nh = 0; a->ramp = 0; }                                 /* the walk ended */
    if (d || a->nh) {
        if (a->nh == 32) { memmove(a->hist, a->hist + 1, 31 * sizeof(int)); a->nh = 31; }
        a->hist[a->nh++] = d;
    }
    if (starting) a->ramp = 1;
    any = 0;
    for (int i = 0; i < a->nh; ++i) any |= a->hist[i] != 0;
    double v;
    if (any) {
        double sw = 0.0, sum = 0.0;
        for (int i = 0; i < a->nh; ++i) { int w = i + 1 < a->nh - i ? i + 1 : a->nh - i; sw += w; sum += (double)w * a->hist[i]; }
        double sp = sum / sw, sg = sp > 0 ? 1.0 : -1.0, L = 5.0 * sp;   /* L has the walk's sign */
        v = sp + 0.05 * (e - sp - L);
        if (a->ramp) {                                     /* gentle start: speed cap ramps up */
            double cap = sp * a->ramp / GS_RAMP;
            if (sg * v > sg * cap) v = cap;
            a->ramp = a->ramp < GS_RAMP ? a->ramp + 1 : 0;
        }
        double sv = sg * v, hi = sg * e;
        if (sv > hi) sv = hi;
        if (sv < 0.0) sv = 0.0;
        v = sg * sv;
        if (a->zeros >= 2 && (v > 0 ? v : -v) > (e > 0 ? e : -e) * 0.5) v = e * 0.5;   /* ease out */
    } else v = (e < 0.6 && e > -0.6) ? e : e * 0.5;        /* standing: ease in */
    double lag = e - v;
    if (lag > 12.0) { v += lag - 12.0; lag = 12.0; }
    if (lag < -12.0) { v += lag + 12.0; lag = -12.0; }
    a->lag = lag;
    a->ge0 = e_prev; a->gslope = (double)d - v;            /* extra shift at phase p: ge0 + gslope*p */
    /* PARTY FOLLOW (Dec 6, user video "jumpy party when you bang into things"): the party
     * was screen-anchored (no steady shift) because during the game's one-frame pauses the
     * whole game stops, party included - following the gliding map then made 1-2 px hops.
     * But the map trails the real camera by up to ~10 px (the buffer), so when a walk
     * started, stopped (walking into a wall) or turned round, the map slid up to 10-20 px
     * under a party that stood still on screen: the bounce. Now the party takes the map's
     * shift on every frame EXCEPT the first still frame inside a walk (= a game pause: the
     * party stays put as before), and any difference left over is closed gently (15% a
     * frame, ~0.3 px per frame after a 2 px pause). At rest party and map agree exactly. */
    {
        int pause = d == 0 && a->zeros == 1 && any;
        double pend = a->pg + (pause ? 0.0 : (double)d - v);
        pend += 0.15 * (a->lag - pend);
        if (!any && a->zeros >= 2) pend = a->lag;          /* standing: exactly with the map */
        a->pe0 = a->pg; a->pslope = pend - a->pg; a->pg = pend;
    }
}

/* TRUE PLANE MOTION (Dec 6, story1.mot: the opening story crawl). The text plane scrolls up
 * 1 px every 5 frames; every 8 px the game moves the text one tile row up in the name table
 * and sets the scroll back by 7 ("1000010000...7"). On screen the text just moves 1 px, but the
 * scroll says -7, so the in-between pictures slid the text 7 px the wrong way and snapped back
 * = the shake (fine at 60 Hz: no in-betweens). When a plane's scroll jumps by >= 4 px, the
 * offset whose previous-frame plane bytes match this frame best is taken instead (searched
 * within the margin), if it is clearly better. LUNAR_TRUE_MOTION=0 = off. */
static int s_true_motion = -1;
static unsigned long long s_motion_fixed;
static long plane_mismatch(const uint8_t (*now)[VV_W], const uint8_t (*prev)[VV_W], int W, int H, int dx, int dy, long stop)
{
    long bad = 0;
    for (int y = 0; y < H; y += 2) {
        int ys = y + dy; if (ys < 0 || ys >= H) continue;
        for (int x = 0; x < W; x += 2) {
            int xs = x + dx; if (xs < 0 || xs >= W) continue;
            uint8_t a = now[y][x], b = prev[ys][xs];
            if (((a & 64u) || (b & 64u)) && a != b) { if (++bad > stop) return bad; }
        }
    }
    return bad;
}
static void true_plane_motion(const uint8_t (*now)[VV_W], const uint8_t (*prev)[VV_W], int W, int H, int *dx, int *dy)
{
    if (s_true_motion < 0) { const char *e = getenv("LUNAR_TRUE_MOTION"); s_true_motion = !(e && *e == '0'); }
    if (!s_true_motion || (abs(*dx) < 4 && abs(*dy) < 4)) return;
    long cur = plane_mismatch(now, prev, W, H, *dx, *dy, 1L << 30), best = cur;
    int bx = *dx, by = *dy;
    int xr = abs(*dx) >= 4 ? VM / 2 : 0;
    for (int cy = -VM / 2; cy <= VM / 2; ++cy)
        for (int cx = -xr; cx <= xr; ++cx) {
            int tx = xr ? cx : *dx;
            if (tx == *dx && cy == *dy) continue;
            long m = plane_mismatch(now, prev, W, H, tx, cy, best);
            if (m < best || (m == best && abs(tx) + abs(cy) < abs(bx) + abs(by))) { best = m; bx = tx; by = cy; }
        }
    if ((bx != *dx || by != *dy) && best * 4 < cur) {
        if (s_motion_fixed < 5)
            fprintf(stderr, "[LUNAR-VIDEO] plane scroll jump %d,%d shown as %d,%d (picture match %ld vs %ld)\n", *dx, *dy, bx, by, best, cur);
        ++s_motion_fixed; *dx = bx; *dy = by;
    }
}

/* Per frame: returns the extra CSV columns. */
static int s_vram_mid;                         /* this frame: VRAM written while it was drawn */
static unsigned long long s_l_vram_accept;
static void layers_frame(const VVFrame *f, unsigned mask, char *cols, size_t n, unsigned long long frame)
{
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height, ok = 0, D = 0, Dy = 0, cut = 0;
    unsigned long long d0 = 0, cmp = 0, bad = 0;
    double t0 = now_ms(), ms = 0;
    s_lay_ok = 0; BO->side_ok = 0; BO->curtains = 0;
    (void)mask;   /* Dec 5: no longer a gate - the pixel check below is the real test (battle1: 236 of
                   * 387 register-change frames were pixel-identical and were held for nothing) */
    if (field_eligible(v, W, H)) {
        int Hn = cam_H(v), Vn = cam_V(v), AHn = cam_AH(v), AVn = cam_AV(v), DA = 0, DAy = 0;
        if (s_prev_ok && s_prev_w == W && s_prev_h == H) {
            D = -wrap10(Hn - s_prev_H); Dy = wrap10(Vn - s_prev_V);   /* world moved by (D,Dy) screen px */
            DA = -wrap10(AHn - s_prev_AH); DAy = wrap10(AVn - s_prev_AV);
            if (D > VM || D < -VM || Dy > VM || Dy < -VM || DA > VM || DA < -VM || DAy > VM || DAy < -VM)
                { cut = 1; D = Dy = DA = DAy = 0; }
        } else cut = 1;
        if (cut) hist_clear();
        else { s_pbx += D; s_pby += Dy; s_pax += DA; s_pay += DAy; }
        if (capture_rows(v, W, H, &s_rows)) {
            int have_prev = 0;
            if (!cut && s_prev_ok) {                        /* a scroll jump that is not real motion */
                int oA = DA, oAy = DAy, oB = D, oBy = Dy;
                true_plane_motion((const uint8_t (*)[VV_W])s_rows.a, (const uint8_t (*)[VV_W])s_pa, W, H, &DA, &DAy);
                true_plane_motion((const uint8_t (*)[VV_W])s_rows.b, (const uint8_t (*)[VV_W])s_pb, W, H, &D, &Dy);
                s_pax += DA - oA; s_pay += DAy - oAy; s_pbx += D - oB; s_pby += Dy - oBy;
            }
            if (D || Dy || DA || DAy) {                     /* scroll back to the previous camera */
                static GVDP p;
                p = *v;
                uint32_t a = hs_base(&p) + 2;
                wr16(&p, a, (uint16_t)((rd16(&p, a) & 0xFC00) | (s_prev_H & 0x3FF)));
                p.vsram[1] = (uint16_t)((p.vsram[1] & 0xFC00) | (s_prev_V & 0x3FF));
                a = hs_base(&p);
                wr16(&p, a, (uint16_t)((rd16(&p, a) & 0xFC00) | (s_prev_AH & 0x3FF)));
                p.vsram[0] = (uint16_t)((p.vsram[0] & 0xFC00) | (s_prev_AV & 0x3FF));
                have_prev = capture_rows(&p, W, H, &s_prow);
            }
            uint32_t pal[GVDP_OUTPUT_PALETTE_SIZE];
            for (unsigned i = 0; i < GVDP_OUTPUT_PALETTE_SIZE; ++i)
                pal[i] = i < 192 ? genesis_dac_cram_to_argb(v->cram[i % 64], (int)(i / 64)) : 0xff000000u;
            build_layers(f, pal, have_prev, !cut && s_prev_ok && (D || Dy || DA || DAy), D, Dy, DA, DAy);
            s_lay_D = D; s_lay_Dy = Dy; s_lay_DA = DA; s_lay_DAy = DAy;
            if (s_steady < 0) {
                const char *e = getenv("LUNAR_STEADY_CAMERA");
                s_steady = !(e && *e == '0');
                fprintf(stderr, "[LUNAR-VIDEO] steady camera %s\n", s_steady ? "on" : "off (LUNAR_STEADY_CAMERA=0)");
            }
            if (s_party_follow < 0) {
                const char *e = getenv("LUNAR_PARTY_FOLLOW");
                s_party_follow = !(e && *e == '0');
                fprintf(stderr, "[LUNAR-VIDEO] party follow %s\n", s_party_follow ? "on" : "off (LUNAR_PARTY_FOLLOW=0: screen-anchored party)");
            }
            if (cut || !s_steady || DA != D || DAy != Dy) steady_reset();   /* one camera only */
            else {
                steady_axis(&s_st[0], D); steady_axis(&s_st[1], Dy);
                BO->g[0] = s_st[0].ge0; BO->g[1] = s_st[0].gslope; BO->g[2] = s_st[1].ge0; BO->g[3] = s_st[1].gslope;
                if (s_party_follow) { BO->pg[0] = s_st[0].pe0; BO->pg[1] = s_st[0].pslope; BO->pg[2] = s_st[1].pe0; BO->pg[3] = s_st[1].pslope; }
                else memset(BO->pg, 0, sizeof BO->pg);
            }
            ms = now_ms() - t0;
            d0 = check_zero(f);
            ok = d0 == 0;
            /* Dec 5 (battle1.csv): every remaining mismatch had VRAM written while the frame was
             * drawn (new tiles reach only the lower lines). The layers show the finished state,
             * which the next frame shows anyway: accept them (new graphics 1/60 s early in a band)
             * instead of holding all motion for a frame. */
            if (!ok && s_vram_mid) { ok = 1; ++s_l_vram_accept; }
            /* Dec 27, widescreen: a frame shown without layers has black sides, a blink of the whole width. A map
             * or battle that is proven to be on the screen keeps them when only a few px differ (an icon redrawn
             * while the picture was drawn: 4 px), or for up to two frames in a row (a menu closing: a band). The
             * layers show the finished picture, which the next frame shows anyway. */
            int few = !ok && s_wide && (d0 <= SIDE_FEW || s_side_run < 2) && (s_bat_state || (s_side_seen && map_there(f)));
            if (few) { ok = 1; ++s_side_few; ++s_side_run; if (d0 > s_side_few_max) s_side_few_max = d0; } else s_side_run = 0;
            if (!ok && s_csv) {                             /* check mode: pictures of the first failures */
                static unsigned zdumps;
                const char *dir = getenv("LUNAR_VIDEO_DUMP");
                if (dir && *dir && zdumps < 8) {
                    static uint32_t diff[VV_H][VV_W];
                    char path[1200];
                    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x)
                        diff[y][x] = ((s_zours[y][x] ^ f->real[y][x]) & 0xFFFFFFu) ? 0xFFFF00FFu
                                   : 0xFF000000u | ((f->real[y][x] >> 2) & 0x3F3F3Fu);
                    snprintf(path, sizeof path, "%s/zero-%llu-a-real.ppm", dir, frame); write_ppm(path, (uint32_t (*)[VV_W])f->real, W, H);
                    snprintf(path, sizeof path, "%s/zero-%llu-b-ours.ppm", dir, frame); write_ppm(path, s_zours, W, H);
                    snprintf(path, sizeof path, "%s/zero-%llu-c-diff.ppm", dir, frame); write_ppm(path, diff, W, H);
                    ++zdumps;
                }
            }
            s_lay_ok = ok; ++s_lay_serial; BO->serial = s_lay_serial; s_lay_w = W; s_lay_h = H;
            s_bb[0] = s_bb[1] = s_bb[2] = s_bb[3] = -1;
            if (ok && !cut && s_prev_ok && s_csv) check_prev(f, &cmp, &bad, frame);   /* check mode only */
            s_glide_ok = 0;
            if (s_glide < 0) {
                const char *e = getenv("LUNAR_SPRITE_GLIDE");
                s_glide = !(e && *e == '0');
                fprintf(stderr, "[LUNAR-VIDEO] sprite glide %s\n", s_glide ? "on" : "off (LUNAR_SPRITE_GLIDE=0)");
            }
            if (ok && s_glide) {
                if (cut) s_pspr_ok = 0;                     /* no motion across a cut */
                s_lsn = 0;
                build_sprite_groups(f, pal, D, Dy);
                unsigned long long dg = check_groups(f);
                /* Dec 26: new graphics written while the frame was drawn make BOTH versions differ from the
                 * real picture (d0, accepted above). The sprite groups then only have to be as good as the
                 * plain layers; before, all sprites stood still for that frame and jumped (39 of 39, still1.txt). */
                s_glide_ok = dg == 0 || ((s_vram_mid || few) && dg <= d0);
                ++s_g_frames; s_g_fail += !s_glide_ok;
                if (!s_glide_ok && s_g_fail <= 20)
                    fprintf(stderr, "[LUNAR-VIDEO] game frame %llu: sprites not smoothed (%llu px differ)\n", frame, dg);
            } else s_pspr_ok = 0;
            if (ok) hist_push(W, H); else hist_clear();
            if (ok) build_sides(f, pal);
            if (ok) side_people(f, pal);
            if (ok) blend_layers(W, H);                     /* after the checks: exact layers first */
            if (ok) soften_layers(W, H);                    /* after the fine-pattern blending */
            if (ok) finish_sides(f);
        }
        if (!ok) steady_reset();
        ++s_l_frames; s_l_ok += ok; s_l_check_fail += !ok; s_l_cuts += cut;
        if (ok && !cut && (D || Dy || DA || DAy)) { ++s_l_moving; s_l_prev_px += cmp; s_l_prev_bad += bad; s_l_prev_exact += bad == 0; }
        s_l_ms_sum += ms; if (ms > s_l_ms_max) s_l_ms_max = ms;
        /* remember this frame for the next one's previous check */
        s_prev_ok = ok; s_prev_H = Hn; s_prev_V = Vn; s_prev_AH = AHn; s_prev_AV = AVn; s_prev_w = W; s_prev_h = H;
        if (ok) { memcpy(s_psrc, s_rows.src, sizeof s_psrc); memcpy(s_pb, s_rows.b, sizeof s_pb); memcpy(s_pa, s_rows.a, sizeof s_pa);
                  memcpy(s_preal, f->real, sizeof s_preal); }
        if (!s_slog_tried) {
            s_slog_tried = 1;
            const char *e = getenv("LUNAR_SPRITE_LOG");
            if (e && *e && (s_slog = fopen(e, "w"))) fprintf(stderr, "[LUNAR-VIDEO] sprite log -> %s\n", e);
        }
        if (s_slog && ok) {
            fprintf(s_slog, "F %llu %d %d %.3f %.3f %.3f %.3f %d %d\n", frame, D, Dy, BO->g[0], BO->g[1], BO->g[2], BO->g[3], s_glide_ok == 1, cut);
            for (int i = 0; i < s_lsn; ++i) {
                const VVSpr *sp = &s_lspr[i];
                if (sp->x <= -32 || sp->x >= W || sp->y <= -32 || sp->y >= H) continue;
                fprintf(s_slog, "S %d %d %d %d %d %u %d %d %d\n", sp->entry, sp->x, sp->y, sp->w, sp->h,
                        (unsigned)(sp->attr & 0x7FF), s_lsdx[i], s_lsdy[i], sp->anch);
            }
        }
        int gm = 0;
        for (int g = 0; g < s_gn; ++g) gm += s_gdx[g] != D || s_gdy[g] != Dy;
        snprintf(cols, n, ",1,%d,%d,%d,%d,%llu,%llu,%llu,%.3f,%d,%d,%d,%d,%.2f,%.2f,%.2f,%.2f,%d,%d", ok, cut, D, Dy, d0, cmp, bad, ms,
                 bad ? s_bb[0] : !ok ? s_zbb[0] : -1, bad ? s_bb[1] : !ok ? s_zbb[1] : -1,
                 bad ? s_bb[2] : !ok ? s_zbb[2] : -1, bad ? s_bb[3] : !ok ? s_zbb[3] : -1,
                 D - BO->g[1], Dy - BO->g[3], s_st[0].lag, s_st[1].lag, s_glide_ok == 1, gm);
        return;
    }
    s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; steady_reset(); hist_clear();
    snprintf(cols, n, ",0,0,0,0,0,0,0,0,0,-1,-1,-1,-1,0,0,0,0,0,0");
}

static uint64_t fnv(const void *data, size_t n, uint64_t h)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
static uint64_t reg_hash(const GVDP *v)
{
    uint8_t r[GVDP_NUM_REGISTERS];
    memcpy(r, v->reg, sizeof r);
    /* Picture-neutral: 10 H-int counter, 15 auto-increment, 19-23 DMA. */
    if (GVDP_NUM_REGISTERS > 10) r[10] = 0;
    if (GVDP_NUM_REGISTERS > 15) r[15] = 0;
    for (int i = 19; i <= 23 && i < GVDP_NUM_REGISTERS; ++i) r[i] = 0;
    return fnv(r, sizeof r, 14695981039346656037ull);
}
static uint64_t hs_hash(const GVDP *v, int line)
{
    unsigned base = ((unsigned)v->reg[13] & 0x3Fu) << 10, idx;
    switch (v->reg[11] & 3u) {
    case 0: idx = 0; break;
    case 1: idx = (unsigned)line & 7u; break;
    case 2: idx = (unsigned)line & ~7u; break;
    default: idx = (unsigned)line; break;
    }
    uint8_t e[4];
    for (unsigned i = 0; i < 4; ++i) e[i] = v->vram[(base + idx * 4u + i) & 0xFFFFu];
    return fnv(e, 4, 14695981039346656037ull);
}

static void observer(void *user, const SegaCDMachine *m, unsigned line)
{
    (void)user;
    VVFrame *f = s_f;
    if (!f || line >= VV_H) return;
    const GVDP *v = &m->vdp;
    if (line == 0) { f->complete = 0; f->rows = 0; f->bad = 0; f->width = (int)m->width;
                     f->vram0 = fnv(v->vram, sizeof v->vram, 14695981039346656037ull); }
    if ((int)m->width != f->width || f->width > VV_W || f->width <= 0) f->bad = 1;
    if (!f->bad) memcpy(f->real[line], m->pixels[line], (size_t)f->width * sizeof(uint32_t));
    f->h_reg[line]   = reg_hash(v);
    f->h_vsram[line] = fnv(v->vsram, sizeof v->vsram, 14695981039346656037ull);
    f->h_cram[line]  = fnv(v->cram, sizeof v->cram, 14695981039346656037ull);
    f->h_hs[line]    = hs_hash(v, (int)line);
    if (s_wide) {
        uint32_t m3 = v->reg[11] & 3u, e = m3 == 0 ? 0 : m3 == 1 ? line & 7u : m3 == 2 ? line & ~7u : line;
        f->bx[line] = (int16_t)battle_bx(v, e); f->by[line] = (int16_t)(v->vsram[1] & 0xFF);
    }
    if (s_csv) {                                   /* sprite table every line, all VRAM every 16th line */
        int h40 = (v->reg[12] & 0x81) != 0;
        uint32_t sb = ((uint32_t)v->reg[5] & (h40 ? 0x7Eu : 0x7Fu)) << 9;
        size_t sn = (size_t)(h40 ? 640 : 512); if (sn > 0x10000u - sb) sn = 0x10000u - sb;
        f->h_sat[line] = fnv(&v->vram[sb], sn, 14695981039346656037ull);
        f->h_vram[line] = (line % 16u == 0) ? fnv(v->vram, sizeof v->vram, 14695981039346656037ull) : 0;
    }
    f->rows = (int)line + 1;
    int h = gvdp_screen_height(v);
    if ((int)line == h - 1) { f->vdp = *v; f->height = h; f->complete = 1; }
}

int lunar_video_install(SegaCDMachine *m, int layers)
{
    const char *path = getenv("LUNAR_VIDEO_CHECK");
    int check = path && *path;
    s_layers_on = layers || check;
    { const char *e = getenv("LUNAR_WIDE_PEOPLE"); if (e && *e == '0') s_people = 0; }
    if (check && lunar_wide_check_on()) s_wide = 1;
    if (!s_layers_on) return 1;
    s_f = (VVFrame *)calloc(1, sizeof *s_f);
    if (!s_f) return 0;
    if (!check) {
        fprintf(stderr, "[LUNAR-VIDEO] high refresh: field layers on\n");
        return segacd_machine_video_observer(m, observer, NULL);
    }
    s_csv = fopen(path, "w");
    if (!s_csv) return 0;
    fprintf(s_csv, "frame,width,height,hmode,changed_mask,first_changed_line,diff_rows,diff_px,"
                   "field,layers_ok,cut,cam_dx,cam_dy,zero_diff_px,prev_cmp_px,prev_bad_px,build_ms,bad_x0,bad_y0,bad_x1,bad_y1,"
                   "shown_dx,shown_dy,lag_x,lag_y,glide_ok,sprites_moving\n");
    fprintf(stderr, "[LUNAR-VIDEO] self-check on -> %s (mask: 1 regs, 2 vsram, 4 cram, 8 hscroll)\n", path);
    return segacd_machine_video_observer(m, observer, NULL);
}

void lunar_video_frame(const SegaCDMachine *m)
{
    VVFrame *f = s_f;
    if (!f) return;
    s_built = 1; s_mach = m; BO->side_ok = 0; BO->plain_ok = 0;
    if (!f->complete || f->bad || f->rows != f->height || f->height > VV_H) { ++s_skipped; f->complete = 0; s_lay_ok = 0; s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; s_soft_ok = 0; return; }
    f->complete = 0;
    const GVDP *v = &f->vdp;
    /* 1. which parts of the state changed mid-frame (vs. the final state) */
    uint64_t fr = reg_hash(v), fv = fnv(v->vsram, sizeof v->vsram, 14695981039346656037ull),
             fc = fnv(v->cram, sizeof v->cram, 14695981039346656037ull);
    unsigned mask = 0; int first = -1;
    for (int y = 0; y < f->height; ++y) {
        unsigned b = (f->h_reg[y] != fr ? 1u : 0u) | (f->h_vsram[y] != fv ? 2u : 0u) |
                     (f->h_cram[y] != fc ? 4u : 0u) | (f->h_hs[y] != hs_hash(v, y) ? 8u : 0u);
        if (b && first < 0) first = y;
        mask |= b;
    }
    unsigned logmask = mask;                        /* + 16 sprite table / 32 VRAM changed mid-frame (log only) */
    s_vram_mid = f->vram0 != fnv(v->vram, sizeof v->vram, 14695981039346656037ull);
    if (s_csv) {
        int h40 = (v->reg[12] & 0x81) != 0;
        uint32_t sb = ((uint32_t)v->reg[5] & (h40 ? 0x7Eu : 0x7Fu)) << 9;
        size_t sn = (size_t)(h40 ? 640 : 512); if (sn > 0x10000u - sb) sn = 0x10000u - sb;
        uint64_t fs = fnv(&v->vram[sb], sn, 14695981039346656037ull), fvr = fnv(v->vram, sizeof v->vram, 14695981039346656037ull);
        for (int y = 0; y < f->height; ++y) {
            if (f->h_sat[y] != fs) logmask |= 16u;
            if (y % 16 == 0 && f->h_vram[y] != fvr) logmask |= 32u;
        }
    }
    if (!s_csv && s_fast) {                         /* battle fast-forward (Dec 6, ff1: 11 ms/frame with layers) */
        s_lay_ok = 0; s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; steady_reset(); hist_clear();
        if (s_shown_hint) soft_picture(f); else s_soft_ok = 0;   /* only the shown frame's picture */
        battle_find(f); plain_sides(f);              /* always: a slow moment shows a frame that was not meant to be, and black sides would flash */
        return;
    }
    if (!s_csv && !s_layers_want) {                 /* high refresh switched off in the menu */
        s_lay_ok = 0; s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; s_soft_ok = 0;
        return;
    }
    if (!s_csv) {                                   /* production: layers only */
        char cols[256];
        battle_find(f);
        layers_frame(f, mask, cols, sizeof cols, (unsigned long long)m->frames);
        if (!s_lay_ok || !s_layers_want || s_fast) { soft_picture(f); plain_sides(f); }   /* pictures shown without layers need it */
        else s_soft_ok = 0;
        return;
    }
    /* 2. re-render the final-state copy and compare with the real picture */
    uint32_t pal[GVDP_OUTPUT_PALETTE_SIZE];
    for (unsigned i = 0; i < GVDP_OUTPUT_PALETTE_SIZE; ++i)
        pal[i] = i < 192 ? genesis_dac_cram_to_argb(v->cram[i % 64], (int)(i / 64)) : 0xff000000u;
    s_work = *v;
    uint8_t idx[GVDP_MAX_WIDTH];
    unsigned diff_rows = 0; unsigned long long diff_px = 0;
    for (int y = 0; y < f->height; ++y) {
        int n = gvdp_render_scanline(&s_work, y, idx);
        unsigned d = 0;
        if (n != f->width) d = (unsigned)f->width;
        else for (int x = 0; x < n; ++x) d += pal[idx[x]] != f->real[y][x];
        diff_px += d; diff_rows += d != 0;
    }
    char cols[256];
    battle_find(f);
    layers_frame(f, mask, cols, sizeof cols, (unsigned long long)m->frames);
    lunar_wide_check(m, v, f->width, f->height, s_lay_ok, &s_rows.a[0][0], &s_rows.b[0][0], VV_W);
    soft_picture(f);
    plain_sides(f);
    fprintf(s_csv, "%llu,%d,%d,%u,%u,%d,%u,%llu%s\n", (unsigned long long)m->frames, f->width, f->height,
            (unsigned)(v->reg[11] & 3u), logmask, first, diff_rows, diff_px, cols);
    ++s_frames; s_exact += diff_px == 0; ++s_changed[mask & 15u]; s_raster_frames += mask != 0;
    if (f->width == 320) { ++s_w320; s_w320_exact += diff_px == 0; s_w320_raster += mask != 0; }
    else if (f->width == 256) { ++s_w256; s_w256_exact += diff_px == 0; }
}

void lunar_video_close(void)
{
    lunar_wide_close();
    if (s_slog) { fclose(s_slog); s_slog = NULL; }
    if (s_l_frames)
        fprintf(stderr, "[LUNAR-VIDEO] layered frames %llu of %llu field frames; accepted with VRAM written mid-frame %llu\n",
                s_l_ok, s_l_frames, s_l_vram_accept);
    if (s_kept_people) fprintf(stderr, "[LUNAR-VIDEO] widescreen people: last look drawn %llu times where the game sent nothing\n", s_kept_people);
    if (s_wide) fprintf(stderr, "[LUNAR-VIDEO] widescreen: sides from the map in %llu frames, last sides kept in %llu, SIDES GONE %llu, map in memory but not in the picture %llu; %.2f ms a frame (max %.2f)\n", s_side_frames, s_side_held, s_side_gone, s_side_none, s_side_frames ? s_side_ms / (double)s_side_frames : 0.0, s_side_ms_max);
    if (s_side_few) fprintf(stderr, "[LUNAR-VIDEO] widescreen: %llu frames redrawn in the middle of the picture kept their sides (at most %llu px)\n", s_side_few, s_side_few_max);
    if (s_bat_frames) fprintf(stderr, "[LUNAR-VIDEO] widescreen battles: %llu frames, %llu on the word of an earlier frame, SIDES GONE %llu; %llu without layers, %.2f ms each (max %.2f)\n", s_bat_frames, s_bat_held, s_bat_gone, s_bat_plain, s_bat_plain ? s_bat_ms / (double)s_bat_plain : 0.0, s_bat_ms_max);
    if (s_seam_px) fprintf(stderr, "[LUNAR-VIDEO] widescreen seam: %llu of %llu px differ (B0 %llu A0 %llu B2 %llu A2 %llu, first at frame %llu)\n", s_seam_bad, s_seam_px, s_seam_l[0], s_seam_l[1], s_seam_l[2], s_seam_l[3], s_seam_first);
    if (!s_csv) {
        if (s_dither_frames)
            fprintf(stderr, "[LUNAR-VIDEO] dither blending: %llu px per layered frame, of them see-through %llu (avg over %llu frames)\n",
                    s_dither_px / s_dither_frames, s_hole_px / s_dither_frames, s_dither_frames);
        if (s_motion_fixed)
            fprintf(stderr, "[LUNAR-VIDEO] plane scroll jumps shown as the picture's real motion: %llu\n", s_motion_fixed);
        if (s_g_frames)
            fprintf(stderr, "[LUNAR-VIDEO] sprite glide: %llu frames, %llu fell back to still sprites, "
                    "%llu sprites moved on their own, %llu unmatched\n", s_g_frames, s_g_fail, s_g_moving_spr, s_g_unmatched);
        free(s_f); s_f = NULL; return;
    }
    fclose(s_csv); s_csv = NULL;
    fprintf(stderr, "[LUNAR-VIDEO] frames checked=%llu exact=%llu skipped=%llu mid-frame-change frames=%llu\n",
            s_frames, s_exact, s_skipped, s_raster_frames);
    fprintf(stderr, "[LUNAR-VIDEO] 320 px: %llu frames, %llu exact, %llu with mid-frame changes; 256 px: %llu frames, %llu exact\n",
            s_w320, s_w320_exact, s_w320_raster, s_w256, s_w256_exact);
    for (unsigned k = 1; k < 16; ++k)
        if (s_changed[k]) fprintf(stderr, "[LUNAR-VIDEO]   change mask %2u: %llu frames\n", k, s_changed[k]);
    fprintf(stderr, "[LUNAR-VIDEO] layers: field frames %llu, built+exact %llu, check failed %llu, cuts %llu, "
            "build avg %.2f ms max %.2f ms\n", s_l_frames, s_l_ok, s_l_check_fail, s_l_cuts,
            s_l_frames ? s_l_ms_sum / (double)s_l_frames : 0.0, s_l_ms_max);
    fprintf(stderr, "[LUNAR-VIDEO] camera-moving frames %llu: previous-camera check exact in %llu, "
            "%llu of %llu compared px differ; edge px without a source %llu, hidden px from the previous frame %llu\n",
            s_l_moving, s_l_prev_exact, s_l_prev_bad, s_l_prev_px, s_l_edge_missing, s_l_from_prev);
    free(s_f); s_f = NULL;
}

/* Main thread, after the worker is joined: the bank just built becomes the shown one. */
void lunar_video_publish(void)
{
    if (!s_built) { s_out[s_bi].lay_ok = 0; s_out[s_bi].soft_ok = 0; s_out[s_bi].plain_ok = 0; }   /* nothing new: show nothing stale */
    s_bi ^= 1; s_built = 0;
}

/* ---------------------------------------------------- presenter API (5.3) */
#undef BO
#define BO (&s_out[s_bi ^ 1])                         /* from here on: the SHOWN bank */
static void put_layer(LunarLayer *L, unsigned slot, const uint32_t *px, int w, int h, int stride,
                      double x, double y, const int *clip)
{
    L->pixels = px; L->width = w; L->height = h; L->stride = stride;
    L->slot = slot; L->version = BO->serial * 32u + slot;
    L->x = (float)x; L->y = (float)y;
    if (clip) { L->clip_x = clip[0]; L->clip_y = clip[1]; L->clip_w = clip[2]; L->clip_h = clip[3]; }
    else L->clip_x = L->clip_y = L->clip_w = L->clip_h = 0;
}

static int put_sprites(LunarLayer *out, int k, int pass, double q, double gx, double gy, double px, double py)
{
    if (!s_glide_ok) {                                   /* still layers */
        if (s_nonempty[pass ? 5 : 2])
            put_layer(&out[k++], 4u + (unsigned)pass, pass ? s_S2 : s_S0, s_lay_w, s_lay_h, VV_W,
                      BO->curtains ? 0.0 : gx, BO->curtains ? 0.0 : gy, NULL);
        return k;
    }
    const int wide[4] = {-LUNAR_WIDE_SIDE, 0, s_lay_w + 2 * LUNAR_WIDE_SIDE, s_lay_h};   /* the whole frame */
    for (int i = 0; i < s_gn; ++i) {
        int g = s_gorder[i];
        const VVSLayer *L = &s_sg[g][pass];
        if (L->x1 <= L->x0) continue;
        double sx = s_ganch[g] == 2 ? 0.0 : s_ganch[g] ? px : gx, sy = s_ganch[g] == 2 ? 0.0 : s_ganch[g] ? py : gy;
        put_layer(&out[k++], 4u + 2u * (unsigned)g + (unsigned)pass, &L->px[L->y0 * SPW + SPX + L->x0],
                  L->x1 - L->x0, L->y1 - L->y0, SPW, L->x0 + s_gdx[g] * q + sx,
                  L->y0 + s_gdy[g] * q + sy, BO->side_ok ? wide : NULL);   /* party: its own share (party follow) */
    }
    return k;
}

/* Where the picture sits at this phase: shift in px (see view_shift), 0 without sides. */
static double shift_at(double phase)
{
    if (!BO->side_ok || !s_view_side || BO->bat) return 0.0;
    return view_shift(BO->map_x - s_lay_D * (1.0 - phase) - (BO->g[0] + BO->g[1] * phase), BO->map_w, s_lay_w, s_view_side);
}
double lunar_video_view_shift(double phase) { return s_layers_on && s_lay_ok ? shift_at(phase) : 0.0; }
/* One plane layer (0 B0, 1 A0, 2 B2, 3 A2) of both strips; each shows only beside the picture,
 * which begins at px cx of the frame. */
static int put_sides(LunarLayer *out, int k, int plane, double dx, double dy, int cx)
{
    if (!BO->side_ok) return k;
    for (int s = 0; s < 2; ++s) {
        int x0 = s ? cx + s_lay_w : -LUNAR_WIDE_SIDE, x1 = s ? s_lay_w + LUNAR_WIDE_SIDE : cx, clip[4] = {x0, 0, x1 - x0, s_lay_h};
        if (!BO->side_full[s][plane] || x1 <= x0) continue;
        put_layer(&out[k++], 22u + (unsigned)(s * 4 + plane), BO->side[s][plane], BO->side_w[s] + VM + SO, s_lay_h + 2 * VM, SW,
                  (s ? s_lay_w - SO : -BO->side_w[0] - VM) + dx, -VM + dy, clip);
    }
    return k;
}
static int shift_px(double shift) { return (int)(shift < 0 ? shift - 0.5 : shift + 0.5); }
int lunar_video_sides(LunarLayer *out, int max)
{
    int k = 0;
    if (!s_layers_on || !s_lay_ok || max < LUNAR_LAYER_SLOTS) return 0;
    double sh = shift_at(1.0);
    for (int p = 0; p < 4; ++p) k = put_sides(out, k, p, BO->g[0] + BO->g[1] + sh, BO->g[2] + BO->g[3], shift_px(sh));
    return k;
}

int lunar_video_layers(double phase, LunarLayer *out, int max, int width, int height)
{
    if (!s_layers_on || !s_lay_ok || max < LUNAR_LAYER_SLOTS || width != s_lay_w || height != s_lay_h) return 0;
    if (phase < 0.0) phase = 0.0;
    if (phase > 1.0) phase = 1.0;
    double q = 1.0 - phase, sh = shift_at(phase);
    int cx = shift_px(sh);
    /* Map: frame N's map drawn D*(1-p) px off = the camera gliding from N-1 (p=0) to N (p=1). */
    double gx = BO->g[0] + BO->g[1] * phase, gy = BO->g[2] + BO->g[3] * phase;  /* steady camera */
    double px = BO->pg[0] + BO->pg[1] * phase, py = BO->pg[2] + BO->pg[3] * phase;  /* the party's share */
    double mx = -VM + s_lay_D * q + gx, my = -VM + s_lay_Dy * q + gy;
    double ax = -VM + s_lay_DA * q + gx, ay = -VM + s_lay_DAy * q + gy;   /* plane A (Lunar: = map) */
    int W = s_lay_w + 2 * VM, H = s_lay_h + 2 * VM, k = 0;
    k = put_sides(out, k, 0, mx + VM + sh, my + VM, cx); k = put_sides(out, k, 1, mx + VM + sh, my + VM, cx);
    int mid = k;
    put_layer(&out[k++], 0, s_B0, W, H, LW, mx, my, s_clip);
    if (s_nonempty[1]) put_layer(&out[k++], 1, s_A0, W, H, LW, ax, ay, s_aclip);
    if (s_nonempty[6]) put_layer(&out[k++], 20, s_W0, s_lay_w, s_lay_h, VV_W, 0, 0, NULL);
    k = put_sprites(out, k, 0, q, gx, gy, px, py);
    int mid_end = k;
    k = put_sides(out, k, 2, mx + VM + sh, my + VM, cx); k = put_sides(out, k, 3, mx + VM + sh, my + VM, cx);
    int mid2 = k;
    put_layer(&out[k++], 2, s_B2, W, H, LW, mx, my, s_clip);
    if (s_nonempty[4]) put_layer(&out[k++], 3, s_A2, W, H, LW, ax, ay, s_aclip);
    if (s_nonempty[7]) put_layer(&out[k++], 21, s_W2, s_lay_w, s_lay_h, VV_W, 0, 0, NULL);
    k = put_sprites(out, k, 1, q, gx, gy, px, py);
    if (sh != 0.0) for (int i = mid; i < k; ++i) {       /* the picture itself, with everything in it */
        if (i >= mid_end && i < mid2) continue;
        out[i].x += (float)sh;
        if (out[i].slot >= 4 && out[i].slot < 20 && s_glide_ok) continue;   /* people: the whole frame */
        if (out[i].clip_w > 0) out[i].clip_x += cx;
        else { out[i].clip_x = cx; out[i].clip_y = 0; out[i].clip_w = s_lay_w; out[i].clip_h = s_lay_h; }
    }
    return k;
}

/* For Still softening. One camera with Steady camera: its own smooth speed. Otherwise (Steady
 * camera off, two planes moving apart) the map's steps averaged over 16 frames, so that a
 * scene creeping 1 px every few frames is a slow even speed and not a pulse. The map is plane
 * B: the opening story (still stars, creeping text) counts as standing. */
double lunar_video_shown_speed(void)
{
    static uint64_t last; static int hx[16], hy[16];
    if (!s_layers_on || !s_lay_ok) return -1.0;
    if (BO->serial != last) {
        memmove(hx, hx + 1, 15 * sizeof hx[0]); memmove(hy, hy + 1, 15 * sizeof hy[0]);
        hx[15] = s_lay_D; hy[15] = s_lay_Dy; last = BO->serial;
    }
    double x, y;
    if (s_steady > 0 && s_lay_D == s_lay_DA && s_lay_Dy == s_lay_DAy) { x = s_lay_D - BO->g[1]; y = s_lay_Dy - BO->g[3]; }
    else {
        double sx = 0.0, sy = 0.0;
        for (int i = 0; i < 16; ++i) { int w = i < 8 ? i + 1 : 16 - i; sx += w * hx[i]; sy += w * hy[i]; }
        x = sx / 72.0; y = sy / 72.0;
    }
    x -= shift_at(1.0) - shift_at(0.0);              /* at a map's end the map stands still while the party walks */
    if (x < 0) x = -x;
    if (y < 0) y = -y;
    return x > y ? x : y;
}

void lunar_video_set_options(int layers, int dither, int glide)
{
    s_layers_want = layers != 0;
    s_dither = dither != 0;
    s_glide = glide != 0;
}

/* A save-state load (lunar_state.c): no in-betweens, glide or previous-frame memory across it. */
void lunar_video_cut(void)
{
    s_prev_ok = 0; s_pspr_ok = 0; memset(s_st, 0, sizeof s_st); hist_clear(); lunar_wide_forget(); s_look_map = 0; s_side_seen = 0;
    for (int b = 0; b < 2; ++b) { s_out[b].lay_ok = 0; s_out[b].glide_ok = 0; s_out[b].soft_ok = 0; s_out[b].plain_ok = 0; memset(s_out[b].g, 0, sizeof s_out[b].g); }
    if (s_f) { s_f->complete = 0; s_f->rows = 0; }
}
