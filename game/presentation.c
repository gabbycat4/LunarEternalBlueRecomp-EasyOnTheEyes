#include "video/genesis_frame_pixels.h"
#include "video/genesis_hd_gpu.h"
#include "video/genesis_raster_jobs.h"
#include "presentation.h"

#include "presentation_ui.h"
#include "lunar_video.h"
#include "lunar_wide.h"
#include "cdd.h"
#include "lunar_slots.h"
#include "lunar_mods.h"
#include "lunar_limits.h"
#include "audio.h"
#include "frame_pacer.h"
#include "host_wait.h"
#include "backup.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEGACD_DEFAULT_WIDTH 320
#define SEGACD_DEFAULT_HEIGHT 224
#define SEGACD_MAX_SETTINGS_BYTES 4096
#define SEGACD_GAME_KEY_COUNT 9
#define SEGACD_PRESENT_SAMPLES 4096

typedef struct SegaCDPresentSample {
    uint64_t ready, deadline, submit, complete;
} SegaCDPresentSample;

struct SegaCDPresentation {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    GenesisHdGpu *hd_gpu;
    unsigned internal_scale;
    int hd_requested,hd_checked,native_jobs;
    SegaCDPresentationUI *ui;
    SegaCDPresentationSettings settings;
    SegaCDPresentationSettings usual;         /* the defaults: green in the menu, anything else yellow */
    char *settings_path;
    uint32_t *frame_copy;
    size_t frame_capacity;
    uint32_t controller_buttons;
    int game_keys[SEGACD_GAME_KEY_COUNT];
    int16_t controller_left_x;
    int16_t controller_left_y;
    int width;
    int height;
    int force_mute;
    int block_until_release;
    int running;
    uint64_t frequency;
    FramePacer pacer;
    SegaCDPresentSample *timing;
    unsigned timing_count;
    /* High refresh (Phase 5): in-between pictures from field layers. */
    int high_refresh;                         /* LUNAR_HIGH_REFRESH=0 turns it off */
    int fast;                                 /* battle fast-forward: one picture per shown frame */
    int hr_log;                               /* LUNAR_PRESENT_LOG=1 */
    int state_request, state_request_slot;    /* F1 Save/Load State, taken by standalone.c */
    Uint32 title_until;                       /* window title shows a message until then */
    unsigned slots_seen;                      /* lunar_slots_revision() of the slot labels */
    /* A short line over the picture ("State 3 saved"): F5 has no menu to show it, and in
     * full screen the window title can't be seen. */
    SDL_Texture *note_tex; int note_w, note_h; Uint32 note_until;
    PresentationClock clock;
    SDL_Texture *lay_tex[LUNAR_LAYER_SLOTS];
    int lay_tw[LUNAR_LAYER_SLOTS], lay_th[LUNAR_LAYER_SLOTS];
    uint64_t lay_ver[LUNAR_LAYER_SLOTS];
    SDL_Texture *side_tex;                    /* battle sides beside a picture without layers */
    SDL_Texture *sharp_tex;                   /* Smooth scaling: whole-number-size picture, stretched linearly */
    int sharp_w, sharp_h, sharp_k, sharp_said;
    /* Still softening (Dec 26, from Mystic Quest / Ninja Gaiden): see still_step(). */
    SDL_Texture *still_s, *still_a, *still_b; int still_w, still_h;   /* window size, map and plain pictures */
    unsigned long long still_pics, still_full, still_none;
    double still_prev, still_now;             /* amount 0..1 at phase 0 and 1 of this game frame */
    int still_env, still_unknown, still_failed;
    FILE *still_log;
    unsigned plain_run, moments;              /* log: when a late or an odd picture happened */
    struct { time_t at; unsigned n, map; double worst, before, in, job; } late;   /* late pictures of one second */
    double job_ms;
    uint64_t hr_return_at;                    /* when the layered path last returned to the game */
    unsigned long long hr_pictures, hr_frames, hr_dropped, hr_late, hr_fallback, hr_repeats;
    double hr_late_max_ms, hr_step_max_ms, hr_step_sum_ms, hr_rate;
    unsigned hr_steps, hr_log_pictures;
    /* Frame chart (F3 or LUNAR_FRAME_CHART=1): every picture's time and kind. */
    int chart_on;
    int hr_migrated;                          /* settings file upgraded at start: save it once */
    unsigned chart_head, chart_count;
    uint64_t chart_t[512];
    uint8_t chart_kind[512];                  /* 1 smoothed (layers), 2 repeated picture, 3 plain */
    /* Display clock (Dec 5, Lagoon method): VSync on, the monitor paces every picture and
     * n = display/60 pictures per game frame at phases 0, 1/n, ... Only when the display
     * rate is a whole multiple of the game rate (within 1%: 240, 120, 60 Hz). Guard: if
     * the pictures don't come one refresh apart on average (VSync ignored or a compositor
     * syncing twice), it turns itself off for the session. LUNAR_VSYNC_LOCK=0 = off. */
    int vl_allowed, vsync_on, vl_announced;
    uint64_t vl_last;
    double vl_sum; unsigned vl_cnt, vl_bad_windows;
    unsigned long long vl_missed, vl_frames;
    /* TV mode (Dec 6, from WotES): F1 > Video > Screen, chosen at start. One picture per
     * game frame on a 60 Hz TV, the TV is the clock, late hand-over, report at exit. */
    int tv;                                   /* 0 monitor, 1 TV, 2 TV fill (this session) */
    int tv_on, tv_said, tv_handover, cursor_hidden;
    uint64_t tv_flip, tv_start;
    double tv_render_ms, tv_work[120], tv_extra_ms, tv_budget_ms, tv_wait_sum, tv_work_sum, tv_work_max;
    unsigned tv_wi;
    unsigned long long tv_frames, tv_held, tv_waits, tv_hist[1001];
    FILE *tv_csv;
};

/* ------------------------------------------------------------------ frame chart
 * Top-left overlay drawn into every picture: "P" = pictures per second over the
 * last second, "S" = % of those pictures that were smoothed (in-between layers),
 * and one bar per picture (newest at the right): height = time since the picture
 * before, green = smoothed, orange = a repeated game picture, blue = plain 60 Hz
 * path, red = a gap longer than 1.5 display refreshes (a hitch). The thin line is
 * one refresh at the display's rate. */
static const uint8_t chart_font[][5] = {
    {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
    {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7},
    {6,5,6,4,4} /* P */, {7,4,7,1,7} /* S (as 5) */, {5,1,2,4,5} /* % */, {0,0,0,0,0} };
static void chart_glyph(SDL_Renderer *r, int g, int x, int y)
{
    for (int row = 0; row < 5; ++row) for (int col = 0; col < 3; ++col)
        if (chart_font[g][row] & (4 >> col)) { SDL_Rect d = {x + col, y + row, 1, 1}; SDL_RenderFillRect(r, &d); }
}
static int chart_text(SDL_Renderer *r, int x, int y, int letter, unsigned value, int percent)
{
    chart_glyph(r, letter, x, y); x += 5;
    char buf[16]; int n = snprintf(buf, sizeof buf, "%u", value);
    for (int i = 0; i < n; ++i) { chart_glyph(r, buf[i] - '0', x, y); x += 4; }
    if (percent) { chart_glyph(r, 12, x, y); x += 4; }
    return x;
}
static double display_rate(SegaCDPresentation *p);
static void set_vsync(SegaCDPresentation *p, int on)
{
    if (p->vsync_on == on) return;
    if (SDL_RenderSetVSync(p->renderer, on) != 0)
        fprintf(stderr, "[LUNAR-PRESENT] VSync %s failed: %s\n", on ? "on" : "off", SDL_GetError());
    p->vsync_on = on; p->vl_last = 0;
    frame_pacer_reset(&p->pacer);
    presentation_clock_reset(&p->clock);
}
/* Pictures per game frame with the display as the clock, 0 = use the timer path. */
static int vlock_n(SegaCDPresentation *p, double rate)
{
    if (!p->vl_allowed || rate < 50.0) return 0;
    const double game = 53693175.0 / 896040.0;          /* 59.92 Hz */
    int n = (int)(rate / game + 0.5);
    if (n < 1) return 0;
    double err = rate / n - game; if (err < 0) err = -err;
    if (err / game > 0.01) return 0;                     /* 144, 165 Hz ...: timer path */
    if (!p->vl_announced) {
        fprintf(stderr, "[LUNAR-PRESENT] display clock ON: VSync, %.2f Hz = %d pictures per game frame "
                "(game runs at %.3f Hz)\n", rate, n, rate / n);
        p->vl_announced = 1;
    }
    return n;
}
/* After the n pictures of one game frame: guard + log. */
static void vlock_account(SegaCDPresentation *p, int n, double rate)
{
    uint64_t now = SDL_GetPerformanceCounter();
    ++p->vl_frames;
    if (p->vl_last) {
        double ms = (double)(now - p->vl_last) * 1000.0 / (double)p->frequency, expect = n * 1000.0 / rate;
        if (ms < expect * 3.0) { p->vl_sum += ms / expect; ++p->vl_cnt; }
    }
    p->vl_last = now;
    if (p->vl_cnt >= 120) {
        double r = p->vl_sum / p->vl_cnt;
        /* Only a broken setup turns it off (VSync ignored ~25-50%, a compositor syncing
         * twice ~200%), twice in a row; a few missed refreshes (loading, a heavy frame) don't. */
        int bad = r < 0.70 || r > 1.30;
        p->vl_bad_windows = bad ? p->vl_bad_windows + 1 : 0;
        if (bad && p->vl_bad_windows >= 2) {
            fprintf(stderr, "[LUNAR-PRESENT] display clock OFF for this session: game frames took %.0f%% of "
                    "%d refreshes on average (VSync %s); back to the timer\n", r * 100.0, n,
                    r < 0.8 ? "not honoured" : "slower than the display");
            p->vl_allowed = 0; set_vsync(p, 0);
        } else if (p->hr_log)
            fprintf(stderr, "[LUNAR-PRESENT] display clock: %u game frames at %.1f%% of %d refreshes, missed refreshes %llu%s\n",
                    p->vl_cnt, r * 100.0, n, p->vl_missed, bad ? " (unusual, watching)" : "");
        p->vl_sum = 0.0; p->vl_cnt = 0;
    }
}
static void chart_draw(SegaCDPresentation *p)
{
    if (!p->chart_on) return;
    SDL_Renderer *r = p->renderer;
    uint64_t f = p->frequency, now = SDL_GetPerformanceCounter();
    double rate = display_rate(p), period_ms = 1000.0 / (rate > 1.0 ? rate : 60.0);
    unsigned pics = 0, smooth = 0;
    for (unsigned i = 0; i < p->chart_count; ++i) {
        unsigned k = (p->chart_head + 512u - 1u - i) & 511u;
        if (now - p->chart_t[k] > f) break;
        ++pics; smooth += p->chart_kind[k] == 1;
    }
    const int N = 100, X = 2, Y = 2, GH = 24;
    SDL_RenderSetClipRect(r, NULL);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 170);
    SDL_Rect bg = {X, Y, N + 4, GH + 11};
    SDL_RenderFillRect(r, &bg);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    int tx = chart_text(r, X + 2, Y + 2, 10, pics, 0);
    chart_text(r, tx + 6, Y + 2, 11, pics ? smooth * 100u / pics : 0u, 1);
    int base = Y + 9 + GH;
    double px_per_ms = (double)GH / (period_ms * 5.0 > 34.0 ? 34.0 : period_ms * 5.0);  /* 5 refreshes tall (max 34 ms) */
    for (int i = 0; i < N && (unsigned)i + 1 < p->chart_count; ++i) {
        unsigned k = (p->chart_head + 512u - 1u - (unsigned)i) & 511u, k0 = (k + 511u) & 511u;
        double ms = (double)(p->chart_t[k] - p->chart_t[k0]) * 1000.0 / (double)f;
        int h = (int)(ms * px_per_ms + 0.5); if (h < 1) h = 1; if (h > GH) h = GH;
        if (ms > period_ms * 1.5) SDL_SetRenderDrawColor(r, 255, 60, 60, 255);
        else if (p->chart_kind[k] == 1) SDL_SetRenderDrawColor(r, 80, 230, 80, 255);
        else if (p->chart_kind[k] == 2) SDL_SetRenderDrawColor(r, 255, 170, 40, 255);
        else SDL_SetRenderDrawColor(r, 90, 150, 255, 255);
        SDL_Rect b = {X + 2 + N - 1 - i, base - h, 1, h};
        SDL_RenderFillRect(r, &b);
    }
    SDL_SetRenderDrawColor(r, 255, 255, 255, 110);
    int ly = base - (int)(period_ms * px_per_ms + 0.5);
    SDL_RenderDrawLine(r, X + 2, ly, X + 1 + N, ly);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);   /* Dec 5 bug: a white draw colour left here made the
                                                  next SDL_RenderClear paint the borders white */
}
/* LUNAR_TIMING_LOG=file (Dec 6, missed-refresh hunt): standalone.c writes one "F" line per
 * game frame (phase times), chart_present one "P" line per picture: time us, interval us,
 * kind (1 layered, 2 repeat, 3 plain), 1 = missed refresh (> 1.5 refreshes). */
FILE *lunar_timing_log;
int lunar_fast_read;                           /* Fast disc loading level 2 chosen (standalone.c applies it) */
/* One log line with the clock time, so that "it stuttered just now" can be found afterwards (60 at most). */
static void log_moment(SegaCDPresentation *p, const char *what, double value, const char *unit)
{
    if (p->moments >= 200) return;
    time_t t = time(NULL);
    const struct tm *tm = localtime(&t);
    char at[16] = "";
    if (tm) strftime(at, sizeof at, "%H:%M:%S", tm);
    fprintf(stderr, "[LUNAR-MOMENT] %s  %s: %.1f %s%s\n", at, what, value, unit, ++p->moments == 200 ? " (no more of these lines)" : "");
}
/* Late pictures, one line a second with the longest one and where its time went: the game's own work
 * (with building the layers), drawing it, or waiting for the graphics driver and the display. */
static void late_flush(SegaCDPresentation *p)
{
    if (!p->late.n || p->moments >= 200) { p->late.n = 0; return; }
    const struct tm *tm = localtime(&p->late.at);
    char at[16] = "";
    if (tm) strftime(at, sizeof at, "%H:%M:%S", tm);
    ++p->moments;
    fprintf(stderr, "[LUNAR-MOMENT] %s  %u late pictures (%u on maps / in battles), longest %.1f ms: %.1f ms before drawing was done, "
            "%.1f ms in the display; the game's frame took %.1f ms\n", at, p->late.n, p->late.map, p->late.worst, p->late.before, p->late.in, p->late.job);
    p->late.n = 0;
}
static void late_picture(SegaCDPresentation *p, int kind, double ms, double before, double in)
{
    time_t now = time(NULL);
    if (p->late.n && now != p->late.at) late_flush(p);
    if (!p->late.n) { p->late.at = now; p->late.map = 0; p->late.worst = 0.0; }
    ++p->late.n; p->late.map += kind == 1;
    if (ms > p->late.worst) { p->late.worst = ms; p->late.before = before; p->late.in = in; p->late.job = p->job_ms; }
}
/* The note: bottom left, in game pixels, for 2 seconds. */
static void note_set(SegaCDPresentation *p, const char *text)
{
    enum { MAXW = 240, H = 13 };
    static uint32_t px[MAXW * H];
    int w = recomp_runtime_ui_note_argb8888(px, MAXW, H, MAXW * (int)sizeof px[0], text);
    if (p->note_tex) SDL_DestroyTexture(p->note_tex);
    p->note_until = 0;
    p->note_tex = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, H);
    if (!p->note_tex) return;
    SDL_SetTextureBlendMode(p->note_tex, SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_SetTextureScaleMode(p->note_tex, SDL_ScaleModeNearest);
#endif
    if (SDL_UpdateTexture(p->note_tex, NULL, px, MAXW * (int)sizeof px[0]) != 0) return;
    p->note_w = w; p->note_h = H;
    p->note_until = SDL_GetTicks() + 2000;
    if (!p->note_until) p->note_until = 1;
}
static void note_draw(SegaCDPresentation *p)
{
    if (!p->note_until) return;
    if ((Sint32)(SDL_GetTicks() - p->note_until) >= 0) { p->note_until = 0; return; }
    if (segacd_presentation_ui_is_open(p->ui)) return;      /* the menu has its own line for it */
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(p->renderer, &lw, &lh);
    if (lh <= 0) return;
    SDL_Rect d = {4, lh - p->note_h - 4, p->note_w, p->note_h};
    SDL_RenderSetClipRect(p->renderer, NULL);
    SDL_RenderCopy(p->renderer, p->note_tex, NULL, &d);
}
/* Every picture goes out through here: overlay, present, record. */
static void chart_present(SegaCDPresentation *p, int kind)
{
    note_draw(p);
    chart_draw(p);
    uint64_t drawn = SDL_GetPerformanceCounter();
    SDL_RenderPresent(p->renderer);
    uint64_t t = SDL_GetPerformanceCounter();
    if (p->vsync_on == 1 && p->chart_count) {
        double ms = (double)(t - p->chart_t[(p->chart_head + 511u) & 511u]) * 1000.0 / (double)p->frequency;
        if (ms > 1500.0 / display_rate(p) && ms < 100.0) {
            ++p->vl_missed;
            double in = (double)(t - drawn) * 1000.0 / (double)p->frequency;
            late_picture(p, kind, ms, ms - in, in);
        }
    }
    if (lunar_timing_log && p->chart_count) {
        double us = (double)(t - p->chart_t[(p->chart_head + 511u) & 511u]) * 1e6 / (double)p->frequency;
        fprintf(lunar_timing_log, "P %llu %.0f %d %d\n", (unsigned long long)(t * 1000000ull / p->frequency), us, kind,
                us > 1.5e6 / display_rate(p) && us < 100000.0);
    }
    p->chart_t[p->chart_head] = t;
    p->chart_kind[p->chart_head] = (uint8_t)kind;
    p->chart_head = (p->chart_head + 1u) & 511u;
    if (p->chart_count < 512u) ++p->chart_count;
}

static void still_free(SegaCDPresentation *p)
{
    if (p->still_s) SDL_DestroyTexture(p->still_s);
    if (p->still_a) SDL_DestroyTexture(p->still_a);
    if (p->still_b) SDL_DestroyTexture(p->still_b);
    p->still_s = p->still_a = p->still_b = NULL; p->still_w = p->still_h = 0;
}

static char *copy_string(const char *value) {
    size_t length;
    char *copy;
    if (!value) return NULL;
    length = strlen(value);
    if (length == SIZE_MAX) return NULL;
    copy = (char *)malloc(length + 1);
    if (copy) memcpy(copy, value, length + 1);
    return copy;
}

static int clamp_value(int value, int low, int high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

static void load_one_setting(char *line, SegaCDPresentationSettings *settings) {
    char *equals = strchr(line, '=');
    char *end;
    long value;
    if (!equals) return;
    *equals++ = '\0';
    errno = 0;
    value = strtol(equals, &end, 10);
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    if (errno || end == equals || *end || value < INT_MIN || value > INT_MAX)
        return;
    if (strcmp(line, "fullscreen") == 0)
        settings->fullscreen = clamp_value((int)value, 0, 2);
    else if (strcmp(line, "window_scale") == 0)
        settings->window_scale = clamp_value((int)value, 1, 8);
    else if (strcmp(line, "linear_filter") == 0)
        settings->linear_filter = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "audio_enabled") == 0)
        settings->audio_enabled = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "volume") == 0)
        settings->volume = clamp_value((int)value, 0, 100);
    else if (strcmp(line, "view_mode") == 0)
        settings->view_mode = clamp_value((int)value, 0, 2);
    else if (strcmp(line, "internal_scale") == 0)
        settings->internal_scale = clamp_value((int)value, 1, 64);
    else if (strcmp(line, "high_refresh") == 0)
        settings->high_refresh = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "dither_blend") == 0)
        settings->dither_blend = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "sprite_glide") == 0)
        settings->sprite_glide = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "calm_dash") == 0)
        settings->calm_dash = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "encounters") == 0)
        settings->encounters = clamp_value((int)value, 0, 3);
    else if (strcmp(line, "battle_speed") == 0)
        settings->battle_speed = clamp_value((int)value, 1, 4);
    else if (strcmp(line, "pixel_perfect") == 0)
        settings->pixel_perfect = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "widescreen") == 0)
        settings->widescreen = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "still_soften") == 0)
        settings->still_soften = clamp_value((int)value, 0, 3);
    else if (strcmp(line, "soften") == 0)
        settings->soften = clamp_value((int)value, 0, 3);
    else if (strcmp(line, "steady_camera") == 0)
        settings->steady_camera = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "fast_disc") == 0)
        settings->fast_disc = clamp_value((int)value, 0, 2);
    else if (strcmp(line, "gentle_start") == 0)
        settings->gentle_start = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "frame_chart") == 0)
        settings->frame_chart = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "sharp_scale") == 0)
        settings->sharp_scale = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "world_dash") == 0)
        settings->world_dash = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "busy_boost") == 0)
        settings->busy_boost = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "calm_statues") == 0)
        settings->calm_statues = clamp_value((int)value, 0, 1);
    else if (strcmp(line, "screen") == 0)
        settings->screen = clamp_value((int)value, 0, 2);
    else if (strcmp(line, "hr_v") == 0)
        settings->hr_v = clamp_value((int)value, 0, 1000);
    else if (strcmp(line, "state_slot") == 0)
        settings->state_slot = clamp_value((int)value, 1, LUNAR_SLOT_UNDO);
}

static void load_settings(const char *path,
                          SegaCDPresentationSettings *settings) {
    SDL_RWops *file;
    Sint64 size;
    char *data;
    size_t read_size;
    char *line;
    char *next;
    if (!path || !settings) return;
    file = SDL_RWFromFile(path, "rb");
    if (!file) return;
    size = SDL_RWsize(file);
    if (size <= 0 || size > SEGACD_MAX_SETTINGS_BYTES) {
        SDL_RWclose(file);
        return;
    }
    data = (char *)malloc((size_t)size + 1);
    if (!data) {
        SDL_RWclose(file);
        return;
    }
    read_size = SDL_RWread(file, data, 1, (size_t)size);
    if (SDL_RWclose(file) != 0 || read_size != (size_t)size) {
        free(data);
        return;
    }
    data[size] = '\0';
    line = data;
    while (line && *line) {
        next = strchr(line, '\n');
        if (next) *next++ = '\0';
        load_one_setting(line, settings);
        line = next;
    }
    free(data);
}

unsigned segacd_presentation_startup_scale(const char *path) {
    SegaCDPresentationSettings settings={0};settings.internal_scale=1;
    load_settings(path,&settings);return genesis_hd_scale((unsigned)settings.internal_scale);
}
void segacd_presentation_native_jobs(SegaCDPresentation *p,int eligible) {
    if(p)p->native_jobs=eligible!=0;
}
static int save_settings(SegaCDPresentation *presentation) {
    static const char format[] =
        "fullscreen=%d\nwindow_scale=%d\nlinear_filter=%d\n"
        "audio_enabled=%d\nvolume=%d\nview_mode=%d\ninternal_scale=%d\n"
        "high_refresh=%d\ndither_blend=%d\nsprite_glide=%d\ncalm_dash=%d\nencounters=%d\nbattle_speed=%d\n"
        "state_slot=%d\npixel_perfect=%d\nsoften=%d\nsteady_camera=%d\nframe_chart=%d\nhr_v=%d\ngentle_start=%d\nfast_disc=%d\nscreen=%d\nworld_dash=%d\nsharp_scale=%d\nstill_soften=%d\nwidescreen=%d\nbusy_boost=%d\ncalm_statues=%d\n";
    char contents[512];
    int content_length;
    if (!presentation || !presentation->settings_path) return 0;
    content_length = snprintf(contents, sizeof(contents), format,
                              presentation->settings.fullscreen,
                              presentation->settings.window_scale,
                              presentation->settings.linear_filter,
                              presentation->settings.audio_enabled,
                              presentation->settings.volume,
                              presentation->settings.view_mode,
                              presentation->settings.internal_scale,
                              presentation->settings.high_refresh,
                              presentation->settings.dither_blend,
                              presentation->settings.sprite_glide,
                              presentation->settings.calm_dash,
                              presentation->settings.encounters,
                              presentation->settings.battle_speed,
                              presentation->settings.state_slot,
                              presentation->settings.pixel_perfect,
                              presentation->settings.soften,
                              presentation->settings.steady_camera,
                              presentation->settings.frame_chart,
                              presentation->settings.hr_v,
                              presentation->settings.gentle_start,
                              presentation->settings.fast_disc,
                              presentation->settings.screen,
                              presentation->settings.world_dash,
                              presentation->settings.sharp_scale,
                              presentation->settings.still_soften,
                              presentation->settings.widescreen,
                              presentation->settings.busy_boost,
                              presentation->settings.calm_statues);
    if (content_length < 0 || (size_t)content_length >= sizeof(contents)) {
        return 0;
    }
    return segacd_atomic_file_store(presentation->settings_path, contents,
                                    (size_t)content_length);
}

static void apply_audio(SegaCDPresentation *presentation) {
    int volume;
    if (!presentation) return;
    volume = presentation->settings.audio_enabled
                 ? presentation->settings.volume : 0;
    if (presentation->force_mute) volume = 0;
    audio_set_master_volume(volume);
}

static int apply_setting(void *context, const char *key, int value) {
    SegaCDPresentation *presentation = (SegaCDPresentation *)context;
    if (!presentation || !key) return 0;
    if(!strcmp(key,"video.internal_resolution")){
        if(value<1||value>64)return 0;
        presentation->settings.internal_scale=value;return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_FULLSCREEN) == 0) {
        Uint32 flags = 0;
        if (value == 1) flags = SDL_WINDOW_FULLSCREEN_DESKTOP;
        else if (value == 2) flags = SDL_WINDOW_FULLSCREEN;
        if (SDL_SetWindowFullscreen(presentation->window, flags) != 0)
            return 0;
        presentation->settings.fullscreen = value;
        return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_WINDOW_SCALE) == 0) {
        int width = presentation->width > 0
                        ? presentation->width : SEGACD_DEFAULT_WIDTH;
        int height = presentation->height > 0
                         ? presentation->height : SEGACD_DEFAULT_HEIGHT;
        if (value < 1 || value > 8 || width > INT_MAX / value ||
            height > INT_MAX / value)
            return 0;
        SDL_SetWindowSize(presentation->window, width * value, height * value);
        presentation->settings.window_scale = value;
        return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_LINEAR_FILTER) == 0) {
        if (presentation->texture) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
            if (SDL_SetTextureScaleMode(presentation->texture,
                value ? SDL_ScaleModeLinear : SDL_ScaleModeNearest) != 0)
                return 0;
#else
            SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, value ? "1" : "0");
            SDL_DestroyTexture(presentation->texture);
            presentation->texture = NULL;
#endif
        }
        presentation->settings.linear_filter = value != 0;
        return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_AUDIO) == 0) {
        presentation->settings.audio_enabled = value != 0;
        apply_audio(presentation);
        return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_VOLUME) == 0) {
        presentation->settings.volume = clamp_value(value, 0, 100);
        apply_audio(presentation);
        return 1;
    }
    if (strcmp(key, RECOMP_RUNTIME_UI_KEY_VIEW_MODE) == 0) {
        if (value < RECOMP_RUNTIME_UI_VIEW_NATIVE ||
            value > RECOMP_RUNTIME_UI_VIEW_ADAPTIVE) return 0;
        presentation->settings.view_mode=value;
        return 1;
    }
    return 0;
}

static void persist_settings(void *context,
                             const SegaCDPresentationSettings *settings) {
    SegaCDPresentation *presentation = (SegaCDPresentation *)context;
    if (!presentation || !settings) return;
    presentation->settings = *settings;
    if (!save_settings(presentation))
        fprintf(stderr, "Cannot atomically save Lunar settings: %s\n",
                presentation->settings_path ? presentation->settings_path
                                            : "(no path)");
}

static unsigned supported_view_modes(void *context) {
    (void)context;
    return RECOMP_RUNTIME_UI_VIEW_MODE_NATIVE;   /* the Vay leftover rows never did anything; Video > Widescreen does */
}

static int is_game_key(SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_Z:
    case SDL_SCANCODE_X:
    case SDL_SCANCODE_C:
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        return 1;
    default:
        return 0;
    }
}

static int game_key_slot(SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_UP: return 0;
    case SDL_SCANCODE_DOWN: return 1;
    case SDL_SCANCODE_LEFT: return 2;
    case SDL_SCANCODE_RIGHT: return 3;
    case SDL_SCANCODE_Z: return 4;
    case SDL_SCANCODE_X: return 5;
    case SDL_SCANCODE_C: return 6;
    case SDL_SCANCODE_RETURN: return 7;
    case SDL_SCANCODE_KP_ENTER: return 8;
    default: return -1;
    }
}

static int map_key(SDL_Scancode key, RecompRuntimeUiInput *input) {
    switch (key) {
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_F1:
        *input = RECOMP_RUNTIME_UI_INPUT_TOGGLE;
        return 1;
    case SDL_SCANCODE_UP: *input = RECOMP_RUNTIME_UI_INPUT_UP; return 1;
    case SDL_SCANCODE_DOWN: *input = RECOMP_RUNTIME_UI_INPUT_DOWN; return 1;
    case SDL_SCANCODE_LEFT: *input = RECOMP_RUNTIME_UI_INPUT_LEFT; return 1;
    case SDL_SCANCODE_RIGHT: *input = RECOMP_RUNTIME_UI_INPUT_RIGHT; return 1;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        *input = RECOMP_RUNTIME_UI_INPUT_ACCEPT;
        return 1;
    case SDL_SCANCODE_BACKSPACE:
        *input = RECOMP_RUNTIME_UI_INPUT_BACK;
        return 1;
    default:
        return 0;
    }
}

static int map_controller_button(Uint8 button, int menu_open,
                                 RecompRuntimeUiInput *input) {
    switch (button) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
        *input = RECOMP_RUNTIME_UI_INPUT_UP; return 1;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        *input = RECOMP_RUNTIME_UI_INPUT_DOWN; return 1;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
        *input = RECOMP_RUNTIME_UI_INPUT_LEFT; return 1;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        *input = RECOMP_RUNTIME_UI_INPUT_RIGHT; return 1;
    case SDL_CONTROLLER_BUTTON_A:
        *input = RECOMP_RUNTIME_UI_INPUT_ACCEPT; return 1;
    case SDL_CONTROLLER_BUTTON_B:
        if (!menu_open) return 0; /* Genesis B remains the game's C button. */
        *input = RECOMP_RUNTIME_UI_INPUT_BACK;
        return 1;
    case SDL_CONTROLLER_BUTTON_BACK:
        *input = menu_open ? RECOMP_RUNTIME_UI_INPUT_BACK
                           : RECOMP_RUNTIME_UI_INPUT_TOGGLE;
        return 1;
    case SDL_CONTROLLER_BUTTON_GUIDE:        /* PS button (Dec 6): opens and closes the menu */
        *input = RECOMP_RUNTIME_UI_INPUT_TOGGLE;
        return 1;
    default:
        return 0;
    }
}

static int game_inputs_held(const SegaCDPresentation *presentation) {
    size_t i;
    if (!presentation) return 0;
    for (i = 0; i < sizeof(presentation->game_keys) /
                    sizeof(presentation->game_keys[0]); ++i) {
        if (presentation->game_keys[i]) return 1;
    }
    return presentation->controller_buttons != 0 ||
           presentation->controller_left_x < -16000 ||
           presentation->controller_left_x > 16000 ||
           presentation->controller_left_y < -16000 ||
           presentation->controller_left_y > 16000;
}

/* Lunar switches (F1 menu). Phase 1: Vay's gameplay rows (battle speed, encounters,
 * calmer dash) removed; Lunar's own are re-found in Phase 6. Environment variables still win at startup for tests. */
static const char *const lunar_encounter_names[] = {"Normal", "Half", "Quarter", "Eighth"};
static const char *const lunar_speed_names[] = {"Normal", "2x", "3x", "4x"};
static const char *const lunar_soften_names[] = {"Off", "Light", "Medium", "Strong"};
static const char *const lunar_wide_names[] = {"Off", "16:9"};
static const char *const lunar_still_names[] = {"Off", "Light 30", "Medium 40", "Strong 50"};
static const char *const lunar_fast_disc_names[] = {"Off", "Fast seek", "Fast seek + read"};
static const char *const lunar_screen_names[] = {"Monitor", "TV 60 Hz", "TV 60 Hz, fill"};
/* "3  Dec 18 05:57" / "3  empty": the menu reads these at every drawing; refilled when it opens
 * and after every finished write (lunar_refresh_slots). */
static char lunar_slot_text[LUNAR_SLOT_UNDO][32];
static const char *const lunar_slot_names[LUNAR_SLOT_UNDO] = {
    lunar_slot_text[0], lunar_slot_text[1], lunar_slot_text[2], lunar_slot_text[3], lunar_slot_text[4],
    lunar_slot_text[5], lunar_slot_text[6], lunar_slot_text[7], lunar_slot_text[8], lunar_slot_text[9]};
_Static_assert(LUNAR_SLOT_UNDO == 10, "lunar_slot_names lists 10 slots");
static const RecompRuntimeUiItem lunar_items[] = {
    {"lunar.state_slot", "Save states", "State slot",
     "F5 saves here. undo = before the last load. Slots 1 to 9 and undo, with the date and time of each. States keep working after an update (if a new version ever can't read them, it says so); your in-game saves are never changed by them.",
     RECOMP_RUNTIME_UI_CHOICE, 1, LUNAR_SLOT_UNDO, 1, lunar_slot_names, LUNAR_SLOT_UNDO, NULL},
    {RECOMP_RUNTIME_UI_KEY_SAVE_STATE, "Save states", "Save State",
     "Save the game exactly as it is now into the chosen slot (replaces what was there).",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, NULL, 0, NULL},
    {RECOMP_RUNTIME_UI_KEY_LOAD_STATE, "Save states", "Load State",
     "Continue from the state in the chosen slot. Your in-game saves stay as they are now.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, NULL, 0, NULL},
    {"lunar.fast_disc", "Loading", "Fast disc loading",
     "Shorter waits when the game loads from the disc (going into battle, doors, menus). Fast seek: the drive finds data instantly. Fast seek + read: on loading screens (picture standing still) data also arrives 4 times faster; while you play it stays at drive speed so walking stays smooth. Off = the original Sega CD drive speed.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, lunar_fast_disc_names, 3, NULL},
    {"lunar.encounters", "Gameplay", "Random battles",
     "How often random battles happen in dungeons: Normal, Half, Quarter or Eighth as often. Works by slowing the game's own step counter, so every battle is still a normal battle. Takes effect from your next steps.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, lunar_encounter_names, 4, NULL},
    {"lunar.busy_boost", "Gameplay", "Smooth busy areas",
     "Places with many people (the carnival) made the original console too slow: the whole game skipped moments while you walked. On gives the game twice the computing speed while you walk, so it keeps its normal pace. Battles, story scenes and movies are unchanged.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.world_dash", "Gameplay", "World map dash",
     "Hold B (Cross on a PlayStation pad, X on the keyboard) on the world map to walk at town speed, twice as fast. Only on the world map; towns and dungeons are unchanged.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.battle_speed", "Gameplay", "Battle speed",
     "Battles run faster: 2x, 3x or 4x game speed (as fast as your computer allows), the sound sped up too (higher pitch). Only during battles; walking, towns and cutscenes stay normal.",
     RECOMP_RUNTIME_UI_CHOICE, 1, 4, 1, lunar_speed_names, 4, NULL},
    {"lunar.widescreen", "Video", "Widescreen",
     "16:9: towns, dungeons and the world map show more of the map at both sides, people included; the picture keeps its size. In battles the background goes on mirrored. Movies and the title stay in the middle. High refresh rate only, not in TV mode.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, lunar_wide_names, 2, NULL},
    {"lunar.high_refresh", "Video", "High refresh rate",
     "Towns, dungeons, the world map and battles move smoothly at your display's refresh rate (e.g. 240 Hz), with the display as the clock. Movies and menus keep the original pictures.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.screen", "Video", "Screen",
     "Monitor: high refresh rate (e.g. 240 Hz). TV 60 Hz: for a 60 Hz TV such as a plasma - exactly one picture per refresh, the TV paces the game, sharp whole-number size. TV 60 Hz, fill: the same, filling the screen. Takes effect the next time you start the game.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, lunar_screen_names, 3, NULL},
    {"lunar.frame_chart", "Video", "Frame chart (F3)",
     "A small box in the top-left corner: P = pictures per second, S = how many of them were smoothed, and one bar per picture (green smooth, orange repeated, red a missed refresh). F3 switches it too.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.pixel_perfect", "Video", "Pixel-perfect size",
     "Every game pixel gets the same whole number of screen pixels (black borders where the screen is not a multiple). Fine patterns no longer crawl while the map moves; the picture can be smaller.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.sharp_scale", "Video", "Smooth scaling",
     "Map screens are drawn at a whole-number size and then smoothly stretched to fill the screen, so fine lines (bricks, roof tiles, floors) keep the same thickness while the map moves instead of rippling - a bit like a CRT. Edges are slightly softer. Off = sharp pixels of uneven size. Not used with Pixel-perfect size; high refresh rate only.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.still_soften", "Easy on the Eyes", "Still softening",
     "Calms the flash at start and stop. A screen looks a little soft while the map moves and razor sharp the moment it stops. This makes the whole picture a touch softer while it stands still and fades that away as you start to walk, so the sharpness stays even. High refresh rate only, not in TV mode.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, lunar_still_names, 4, NULL},
    {"lunar.calm_statues", "Easy on the Eyes", "Calm healing statues",
     "No white flash when a statue heals you. The original flashes the whole screen white twice. With On the picture stays as it is; the sound and the healing are the same. Off = the original flash.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.soften", "Easy on the Eyes", "Soften busy floors",
     "Tiny high-contrast dots on floors (cobblestones, caves, sand) are softened a little so they don't flash when you start walking, the way a CRT blended them. Light 35%, Medium 50%, Strong 60%. Floors and backgrounds only; characters stay sharp.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, lunar_soften_names, 4, NULL},
    {"lunar.dither_blend", "Easy on the Eyes", "Smooth fine patterns",
     "Fine checker patterns (fences, shading) are shown as their average colour so they don't flash while scrolling.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.steady_camera", "Easy on the Eyes", "Steady camera",
     "The original game stops the camera for a frame now and then while you walk (when it loads more map). The picture glides through those stops at an even speed instead of stuttering. High refresh rate only.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.gentle_start", "Easy on the Eyes", "Gentle start",
     "When you start walking, the screen speeds up over a sixth of a second instead of jumping to full speed, so your eyes can lock on before busy floors start to slide. Needs Steady camera.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
    {"lunar.sprite_glide", "Easy on the Eyes", "Smooth character motion",
     "People and objects glide with the map between pictures instead of hopping (high refresh rate only).",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL},
};
static int *lunar_setting(SegaCDPresentationSettings *s, const RecompRuntimeUiItem *item) {
    if (!s || !item || !item->key) return NULL;
    if (!strcmp(item->key, "lunar.high_refresh")) return &s->high_refresh;
    if (!strcmp(item->key, "lunar.dither_blend")) return &s->dither_blend;
    if (!strcmp(item->key, "lunar.sprite_glide")) return &s->sprite_glide;
    if (!strcmp(item->key, "lunar.calm_dash")) return &s->calm_dash;
    if (!strcmp(item->key, "lunar.encounters")) return &s->encounters;
    if (!strcmp(item->key, "lunar.battle_speed")) return &s->battle_speed;
    if (!strcmp(item->key, "lunar.state_slot")) return &s->state_slot;
    if (!strcmp(item->key, "lunar.pixel_perfect")) return &s->pixel_perfect;
    if (!strcmp(item->key, "lunar.widescreen")) return &s->widescreen;
    if (!strcmp(item->key, "lunar.still_soften")) return &s->still_soften;
    if (!strcmp(item->key, "lunar.soften")) return &s->soften;
    if (!strcmp(item->key, "lunar.steady_camera")) return &s->steady_camera;
    if (!strcmp(item->key, "lunar.frame_chart")) return &s->frame_chart;
    if (!strcmp(item->key, "lunar.gentle_start")) return &s->gentle_start;
    if (!strcmp(item->key, "lunar.fast_disc")) return &s->fast_disc;
    if (!strcmp(item->key, "lunar.screen")) return &s->screen;
    if (!strcmp(item->key, "lunar.world_dash")) return &s->world_dash;
    if (!strcmp(item->key, "lunar.busy_boost")) return &s->busy_boost;
    if (!strcmp(item->key, "lunar.calm_statues")) return &s->calm_statues;
    if (!strcmp(item->key, "lunar.sharp_scale")) return &s->sharp_scale;
    return NULL;
}
static int wide_on(const SegaCDPresentation *p) { return p->settings.widescreen && p->settings.high_refresh && !p->tv && !p->hd_requested; }
static void lunar_apply_switches(SegaCDPresentation *p) {
    p->high_refresh = p->settings.high_refresh;
    lunar_video_set_options(p->settings.high_refresh || p->tv, p->settings.dither_blend, p->settings.sprite_glide);   /* Dec 6: TV mode needs the layers even with High refresh off */
    lunar_video_set_wide(wide_on(p));
    lunar_mods_set_calm_dash(p->settings.calm_dash);
    lunar_mods_set_encounters(p->settings.encounters);
    lunar_mods_set_dash(p->settings.world_dash);
    lunar_mods_set_busy(p->settings.busy_boost);
    lunar_mods_set_statue(p->settings.calm_statues);
    lunar_video_set_soften(p->settings.soften);
    lunar_video_set_steady(p->settings.steady_camera);
    lunar_video_set_gentle(p->settings.gentle_start);
    segacd_cdd_fast_seek = p->settings.fast_disc >= 1;          /* engine patch: fastdisc (cdd.c) */
    lunar_fast_read = p->settings.fast_disc >= 2;   /* standalone.c boosts reads only while the picture is frozen */
    { static int shown = -1;
      if (shown != p->settings.fast_disc) {
          shown = p->settings.fast_disc;
          fprintf(stderr, "[LUNAR-CD] fast disc loading: %s\n", shown == 2 ? "fast seek + 4x reads on frozen loading screens" : shown == 1 ? "fast seek" : "off (original drive)");
      } }
    p->chart_on = p->settings.frame_chart;
    /* whole-number scale for the logical-size paths (map layers and the ordinary picture) */
    /* TV: whole-number size forced on (TV) or off (fill) for this session only (not saved) */
    int whole = p->tv == 1 ? 1 : p->tv == 2 ? 0 : p->settings.pixel_perfect;
    SDL_RenderSetIntegerScale(p->renderer, whole ? SDL_TRUE : SDL_FALSE);
}
static int lunar_get_extra(void *context, const RecompRuntimeUiItem *item, int *value_out) {
    int *v = lunar_setting(&((SegaCDPresentation *)context)->settings, item);
    if (!v || !value_out) return 0;
    *value_out = *v;
    return 1;
}
static int lunar_set_extra(void *context, const RecompRuntimeUiItem *item, int value) {
    SegaCDPresentation *p = (SegaCDPresentation *)context;
    int *v = lunar_setting(&p->settings, item);
    if (!v) return 0;
    *v = !strcmp(item->key, "lunar.state_slot") ? clamp_value(value, 1, LUNAR_SLOT_UNDO) :
         !strcmp(item->key, "lunar.soften") || !strcmp(item->key, "lunar.still_soften") ? clamp_value(value, 0, 3) :
         !strcmp(item->key, "lunar.fast_disc") ? clamp_value(value, 0, 2) :
         !strcmp(item->key, "lunar.screen") ? clamp_value(value, 0, 2) :
         !strcmp(item->key, "lunar.encounters") ? clamp_value(value, 0, 3) :
         !strcmp(item->key, "lunar.battle_speed") ? clamp_value(value, 1, 4) : (value ? 1 : 0);
    lunar_apply_switches(p);
    if (!save_settings(p))
        fprintf(stderr, "Could not save Lunar settings to %s\n", p->settings_path ? p->settings_path : "(none)");
    return 1;
}
/* Save State / Load State rows: queued here, performed by standalone.c at its safe point. */
static int lunar_run_action(void *context, const RecompRuntimeUiItem *item) {
    SegaCDPresentation *p = (SegaCDPresentation *)context;
    if (!p || !item || !item->key) return 0;
    if (!strcmp(item->key, RECOMP_RUNTIME_UI_KEY_SAVE_STATE)) p->state_request = 1;
    else if (!strcmp(item->key, RECOMP_RUNTIME_UI_KEY_LOAD_STATE)) p->state_request = 2;
    else return 0;
    p->state_request_slot = clamp_value(p->settings.state_slot, 1, LUNAR_SLOT_UNDO);
    return 1;
}
static int lunar_is_enabled(void *context, const RecompRuntimeUiItem *item) {
    SegaCDPresentation *p = (SegaCDPresentation *)context;
    if (p && item && item->key && !strcmp(item->key, RECOMP_RUNTIME_UI_KEY_LOAD_STATE))
        return lunar_slots_exists(clamp_value(p->settings.state_slot, 1, LUNAR_SLOT_UNDO));
    if (p && item && item->key && !strcmp(item->key, RECOMP_RUNTIME_UI_KEY_SAVE_STATE))
        return p->settings.state_slot != LUNAR_SLOT_UNDO;      /* undo is made by itself, at a load */
    return 1;
}
static void lunar_refresh_slots(SegaCDPresentation *p) {
    for (int s = 1; s <= LUNAR_SLOT_UNDO; ++s) lunar_slots_label(s, lunar_slot_text[s - 1], sizeof lunar_slot_text[0]);
    p->slots_seen = lunar_slots_revision();
}
static void lunar_menu_visibility(void *context, int open) {
    if (open) lunar_refresh_slots((SegaCDPresentation *)context);
}
static const int *standard_setting(const SegaCDPresentationSettings *s, const char *key) {
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_FULLSCREEN)) return &s->fullscreen;
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_WINDOW_SCALE)) return &s->window_scale;
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_LINEAR_FILTER)) return &s->linear_filter;
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_AUDIO)) return &s->audio_enabled;
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_VOLUME)) return &s->volume;
    if (!strcmp(key, RECOMP_RUNTIME_UI_KEY_VIEW_MODE)) return &s->view_mode;
    if (!strcmp(key, "video.internal_resolution")) return &s->internal_scale;
    return NULL;
}
/* Colour of a row's value: 1 usual (green), 2 changed (yellow), 3 does nothing now (grey), 0 as before. */
static int lunar_value_look(void *context, const RecompRuntimeUiItem *item) {
    SegaCDPresentation *p = (SegaCDPresentation *)context;
    if (!p || !item || !item->key) return 0;
    if (item->type == RECOMP_RUNTIME_UI_ACTION) return lunar_is_enabled(p, item) ? 0 : 3;
    if (!strcmp(item->key, "lunar.state_slot") && !lunar_slots_exists(p->settings.state_slot)) return 3;
    if (!strcmp(item->key, "lunar.widescreen") && (!p->settings.high_refresh || p->tv)) return 3;
    if (!strcmp(item->key, "lunar.still_soften") && (!p->settings.high_refresh || p->tv)) return 3;
    if (!strcmp(item->key, "lunar.gentle_start") && !p->settings.steady_camera) return 3;
    if (!strcmp(item->key, "lunar.sharp_scale") && p->settings.pixel_perfect) return 3;
    const int *now = lunar_setting(&p->settings, item), *usual = lunar_setting(&p->usual, item);
    if (!now) { now = standard_setting(&p->settings, item->key); usual = standard_setting(&p->usual, item->key); }
    return !now || !usual ? 0 : *now == *usual ? 1 : 2;
}
int segacd_presentation_take_state_request(SegaCDPresentation *p, int *slot) {
    if (!p) return 0;
    if (p->title_until && SDL_GetTicks() >= p->title_until) {   /* message time is over */
        SDL_SetWindowTitle(p->window, "Lunar: Eternal Blue");
        p->title_until = 0;
    }
    if (p->slots_seen != lunar_slots_revision()) lunar_refresh_slots(p);     /* a write has finished */
    int r = p->state_request;
    if (r && slot) *slot = p->state_request_slot;
    p->state_request = 0;
    return r;
}
void segacd_presentation_state_message(SegaCDPresentation *p, const char *text, int close_menu) {
    if (!p || !text) return;
    char title[192];
    snprintf(title, sizeof title, "Lunar: Eternal Blue - %s", text);
    SDL_SetWindowTitle(p->window, title);
    p->title_until = SDL_GetTicks() + 4000;
    if (!p->title_until) p->title_until = 1;
    if (!close_menu && segacd_presentation_ui_is_open(p->ui)) segacd_presentation_ui_set_status(p->ui, text);
    else note_set(p, text);              /* over the picture; the menu line would wait there for the next F1 */
    if (close_menu && segacd_presentation_ui_is_open(p->ui)) {
        segacd_presentation_ui_close(p->ui);
        p->block_until_release = 1;          /* the Enter/button that chose Load stays with the menu */
    }
}

static void lunar_env_override(int *setting, const char *name) {
    const char *e = getenv(name);
    if (e && *e) *setting = *e != '0';
}

/* The usual value of every setting, in one place: the start values before the settings file is
 * read, and what the menu shows in green (anything else is yellow). */
static void lunar_usual_settings(SegaCDPresentationSettings *s) {
    s->fullscreen = 0;
    s->window_scale = 3;
    s->linear_filter = 0;
    s->audio_enabled = 1;
    s->volume = 100;
    s->view_mode = RECOMP_RUNTIME_UI_VIEW_NATIVE;
    s->internal_scale=1;
    s->high_refresh = 1;   /* Dec 5: 240 Hz works (display clock, steady camera) */
    s->steady_camera = 1;
    s->frame_chart = 0;
    s->gentle_start = 1;    /* Dec 5: user: Light + Gentle start = default */
    s->fast_disc = 2;       /* Dec 5: tested (cd4: boot, battles, doors, save/reload, music OK) */
    s->hr_v = 2;
    s->dither_blend = 1;
    s->sprite_glide = 1;
    s->calm_dash = 0;
    s->battle_speed = 1;
    s->state_slot = 1;
    s->pixel_perfect = 0;
    s->soften = 1;          /* Light */
    s->widescreen = 1;      /* Dec 27: 16:9 by default (was Off until people and battles were done and seen) */
    s->still_soften = 2;    /* Dec 26: Medium 40, the user's choice after comparing */
    s->calm_statues = 1;    /* Dec 28: no white flash when a statue heals */
    s->busy_boost = 1;      /* Dec 27: the carnival skipped 1 frame in 5 */
    s->world_dash = 1;      /* Dec 6: user asked for it */
    s->sharp_scale = 1;     /* Dec 6: bricks/roofs ripple at 4.82x sharp pixels while moving */
    s->screen = 0;                /* Monitor */
    s->encounters = 0;            /* Normal */
}

SegaCDPresentation *segacd_presentation_create(SDL_Window *window,
                                               SDL_Renderer *renderer,
                                               const char *settings_path,
                                               int force_mute) {
    SegaCDPresentation *presentation;
    SegaCDPresentationUIConfig ui_config;
    if (!window || !renderer || !settings_path || !*settings_path) return NULL;
    presentation = (SegaCDPresentation *)calloc(1, sizeof(*presentation));
    if (!presentation) return NULL;
    presentation->window = window;
    presentation->renderer = renderer;
    presentation->frequency = SDL_GetPerformanceFrequency();
    if (!frame_pacer_init_ratio(&presentation->pacer, presentation->frequency,
                               896040u, 53693175u)) {
        free(presentation);
        return NULL;
    }
    presentation->running = 1;
    {
        const char *hr = getenv("LUNAR_HIGH_REFRESH"), *lg = getenv("LUNAR_PRESENT_LOG");
        (void)hr;   /* LUNAR_HIGH_REFRESH is applied with the menu switches below */
        presentation->hr_log = lg && *lg == '1';
        const char *vl = getenv("LUNAR_VSYNC_LOCK");
        presentation->vl_allowed = !(vl && *vl == '0');
        presentation->vsync_on = -1;                    /* unknown until the first set_vsync */
    }
    const char *timing = getenv("GENESIS_PRESENT_TIMING");
    if (timing && *timing && *timing != '0')
        presentation->timing = calloc(SEGACD_PRESENT_SAMPLES, sizeof *presentation->timing);
    presentation->settings_path = copy_string(settings_path);
    presentation->width = SEGACD_DEFAULT_WIDTH;
    presentation->height = SEGACD_DEFAULT_HEIGHT;
    presentation->force_mute = force_mute != 0;
    lunar_usual_settings(&presentation->settings);
    presentation->usual = presentation->settings;
    if (!presentation->settings_path) {
        free(presentation->timing);
        free(presentation);
        return NULL;
    }
    presentation->settings.hr_v = 0;            /* a file without hr_v predates working 240 Hz */
    load_settings(presentation->settings_path, &presentation->settings);
    if (presentation->settings.hr_v < 2 && presentation->settings.soften == 2)
        presentation->settings.soften = 3;     /* before Medium existed, 2 meant Strong */
    if (presentation->settings.hr_v < 2) presentation->settings.hr_v = presentation->settings.hr_v < 1 ? 0 : 2;
    if (presentation->settings.hr_v < 1) {     /* once: older files saved high_refresh=0 as a default */
        presentation->settings.high_refresh = 1;
        presentation->settings.hr_v = 2;
        presentation->hr_migrated = 1;
        if (!save_settings(presentation)) fprintf(stderr, "Could not save Lunar settings\n");   /* before env overrides */
        fprintf(stderr, "[LUNAR-PRESENT] settings: High refresh rate turned on (240 Hz now works); F1 -> Video to change it\n");
    }
    lunar_env_override(&presentation->settings.high_refresh, "LUNAR_HIGH_REFRESH");
    lunar_env_override(&presentation->settings.steady_camera, "LUNAR_STEADY_CAMERA");
    lunar_env_override(&presentation->settings.frame_chart, "LUNAR_FRAME_CHART");
    lunar_env_override(&presentation->settings.gentle_start, "LUNAR_GENTLE_START");
    { const char *e = getenv("LUNAR_FAST_DISC"); if (e && *e) presentation->settings.fast_disc = clamp_value(atoi(e), 0, 2); }
    lunar_env_override(&presentation->settings.dither_blend, "LUNAR_DITHER_BLEND");
    lunar_env_override(&presentation->settings.sprite_glide, "LUNAR_SPRITE_GLIDE");
    lunar_env_override(&presentation->settings.calm_dash, "LUNAR_CALM_DASH");
    { const char *e = getenv("LUNAR_BATTLE_SPEED"); if (e && *e) presentation->settings.battle_speed = clamp_value(atoi(e), 1, 4); }
    { const char *e = getenv("LUNAR_ENCOUNTERS"); if (e && *e) presentation->settings.encounters = clamp_value(atoi(e), 0, 3); }
    { const char *e = getenv("LUNAR_SOFTEN"); if (e && *e) presentation->settings.soften = clamp_value(atoi(e), 0, 3); }
    { const char *e = getenv("LUNAR_STILL_SOFT");      /* percent for one run, any value */
      presentation->still_env = e && *e ? clamp_value(atoi(e), 0, 100) : -1;
      const char *l = getenv("LUNAR_STILL_LOG");
      if (l && *l && (presentation->still_log = fopen(l, "w"))) fprintf(presentation->still_log, "frame,speed,amount,shift0,shift1\n"); }
    lunar_env_override(&presentation->settings.widescreen, "LUNAR_WIDESCREEN");
    lunar_env_override(&presentation->settings.pixel_perfect, "LUNAR_PIXEL_PERFECT");
    lunar_env_override(&presentation->settings.sharp_scale, "LUNAR_SHARP_SCALE");
    presentation->tv = presentation->settings.screen;
    { const char *e = getenv("LUNAR_SCREEN");      /* wins over the menu: monitor | tv | tvfill */
      if (e && *e) presentation->tv = !strcmp(e, "tv") || !strcmp(e, "1") ? 1 : !strcmp(e, "tvfill") || !strcmp(e, "2") ? 2 : 0;
      const char *h = getenv("LUNAR_TV_HANDOVER"); presentation->tv_handover = !(h && *h == '0');
      const char *c = getenv("LUNAR_TV_CSV");
      if (presentation->tv && c && *c && (presentation->tv_csv = fopen(c, "w")))
          fprintf(presentation->tv_csv, "frame,interval_ms,work_ms,render_ms,budget_ms,wait_ms,held\n"); }
    lunar_apply_switches(presentation);
    presentation->internal_scale=genesis_hd_scale((unsigned)presentation->settings.internal_scale);
    presentation->hd_requested=presentation->internal_scale>1||getenv("GENESIS_INTERNAL_SCALE")!=NULL;
    gvdp_hd_enable(presentation->hd_requested);

    /* Owner-facing launches always start in a normal window, even if an older
       settings file requested fullscreen. The UI can still change it in-session. */
    presentation->settings.fullscreen = 0;
    SDL_SetWindowTitle(window, "Lunar: Eternal Blue");
    if (SDL_SetWindowFullscreen(window, 0) != 0) {
        free(presentation->timing);
        free(presentation->settings_path);
        free(presentation);
        return NULL;
    }
    int initial_width=presentation->settings.view_mode==RECOMP_RUNTIME_UI_VIEW_NATIVE ?
        presentation->width : 398;
    SDL_SetWindowSize(window,
                      initial_width * presentation->settings.window_scale,
                      presentation->height * presentation->settings.window_scale);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY,
                presentation->settings.linear_filter && !presentation->tv ? "1" : "0");
    if (presentation->tv) {
        double r = display_rate(presentation);
        fprintf(stderr, "[tv] Screen: %s - display %.2f Hz: %s%s\n", presentation->tv == 1 ? "TV 60 Hz (whole-number size)" : "TV 60 Hz, fill",
                r, r >= 58.5 && r <= 61.5 ? "ON (one picture per refresh, the TV is the clock" : "WAITING: not a 60 Hz display, monitor behaviour until it is",
                r >= 58.5 && r <= 61.5 ? (presentation->tv_handover ? ", late hand-over)" : ", late hand-over OFF by LUNAR_TV_HANDOVER=0)") : "");
    } else fprintf(stderr, "[tv] Screen: Monitor\n");
    apply_audio(presentation);

    memset(&ui_config, 0, sizeof(ui_config));
    ui_config.settings = &presentation->settings;
    ui_config.callbacks.context = presentation;
    ui_config.callbacks.apply_setting = apply_setting;
    ui_config.callbacks.save_settings = persist_settings;
    ui_config.callbacks.supported_view_modes = supported_view_modes;
    ui_config.callbacks.get_extra_value = lunar_get_extra;
    ui_config.callbacks.set_extra_value = lunar_set_extra;
    ui_config.callbacks.run_extra_action = lunar_run_action;
    ui_config.callbacks.is_extra_enabled = lunar_is_enabled;
    ui_config.callbacks.value_look = lunar_value_look;
    ui_config.callbacks.visibility_changed = lunar_menu_visibility;
    lunar_refresh_slots(presentation);
    ui_config.extra_items = lunar_items;
    ui_config.extra_item_count = sizeof lunar_items / sizeof lunar_items[0];
    ui_config.window_scale_max = 8;
    presentation->ui = segacd_presentation_ui_create(&ui_config);
    if (!presentation->ui) {
        free(presentation->timing);
        free(presentation->settings_path);
        free(presentation);
        return NULL;
    }
    return presentation;
}

void segacd_presentation_destroy(SegaCDPresentation *presentation) {
    if (!presentation) return;
    if (presentation->timing) {
        SDL_RendererInfo info = {0};
        SDL_GetRendererInfo(presentation->renderer, &info);
        fprintf(stderr,"[CD_PRESENT] frequency=%llu backend=%s flags=%u native_wait=%d samples=%u\n",
            (unsigned long long)presentation->frequency, info.name ? info.name : "unknown",
            info.flags, genesis_host_wait_native_active(), presentation->timing_count);
        for (unsigned i = 0; i < presentation->timing_count; ++i) {
            const SegaCDPresentSample *s = &presentation->timing[i];
            fprintf(stderr,"[CD_PRESENT] sample=%u ready=%llu deadline=%llu submit=%llu complete=%llu\n",
                i,(unsigned long long)s->ready,(unsigned long long)s->deadline,
                (unsigned long long)s->submit,(unsigned long long)s->complete);
        }
        free(presentation->timing);
    }
    if (presentation->hr_frames || presentation->hr_log)
        fprintf(stderr, "[LUNAR-PRESENT] high refresh %s: display %.2f Hz, layered game frames %llu, pictures %llu, "
                "dropped %llu, late>1ms %llu (max %.2f ms), fallback frames %llu (repeated pictures %llu), game step avg %.2f ms max %.2f ms\n",
                presentation->high_refresh ? "on" : "off", presentation->hr_rate, presentation->hr_frames,
                presentation->hr_pictures, presentation->hr_dropped, presentation->hr_late, presentation->hr_late_max_ms,
                presentation->hr_fallback, presentation->hr_repeats, presentation->hr_steps ? presentation->hr_step_sum_ms / presentation->hr_steps : 0.0,
                presentation->hr_step_max_ms);
    if (presentation->vl_frames)
        fprintf(stderr, "[LUNAR-PRESENT] display clock: %llu game frames, missed refreshes %llu%s\n",
                presentation->vl_frames, presentation->vl_missed, presentation->vl_allowed ? "" : " (turned off by the guard)");
    if (presentation->tv) {
        unsigned long long n = 0; for (int i = 0; i <= 1000; ++i) n += presentation->tv_hist[i];
        double med = 0.0, p99 = 0.0; unsigned long long c = 0;
        for (int i = 0; i <= 1000 && n; ++i) {
            c += presentation->tv_hist[i];
            if (!med && c * 2 >= n) med = i / 10.0;
            if (!p99 && c * 100 >= n * 99) { p99 = i / 10.0; break; }
        }
        fprintf(stderr, "[tv] report: %s, pictures %llu, picture interval median %.1f ms, slowest 1%% %.1f ms, "
                "REPEATED PICTURES %llu of %llu, work avg %.2f ms max %.2f ms, late hand-over %s (avg wait %.2f ms, budget now %.1f ms)%s\n",
                presentation->tv == 1 ? "TV 60 Hz" : "TV 60 Hz fill", presentation->tv_frames, med, p99,
                presentation->tv_held, presentation->tv_frames,
                presentation->tv_frames ? presentation->tv_work_sum / presentation->tv_frames : 0.0, presentation->tv_work_max,
                presentation->tv_handover ? "on" : "OFF", presentation->tv_waits ? presentation->tv_wait_sum / presentation->tv_waits : 0.0,
                presentation->tv_budget_ms, presentation->vl_allowed ? "" : " - VSync lock turned OFF by the guard");
        if (presentation->tv_csv) fclose(presentation->tv_csv);
    }
    for (int i = 0; i < LUNAR_LAYER_SLOTS; ++i) if (presentation->lay_tex[i]) SDL_DestroyTexture(presentation->lay_tex[i]);
    if (presentation->sharp_tex) SDL_DestroyTexture(presentation->sharp_tex);
    if (presentation->side_tex) SDL_DestroyTexture(presentation->side_tex);
    if (presentation->note_tex) SDL_DestroyTexture(presentation->note_tex);
    late_flush(presentation);
    if (presentation->still_pics) fprintf(stderr, "[LUNAR-PRESENT] still softening: %llu pictures, full %llu, none (map moving) %llu, in between %llu\n", presentation->still_pics, presentation->still_full, presentation->still_none, presentation->still_pics - presentation->still_full - presentation->still_none);
    still_free(presentation);
    if (presentation->still_log) fclose(presentation->still_log);
    segacd_presentation_ui_destroy(presentation->ui);
    genesis_hd_gpu_destroy(presentation->hd_gpu);
    if (presentation->texture) SDL_DestroyTexture(presentation->texture);
    free(presentation->frame_copy);
    free(presentation->settings_path);
    free(presentation);
}

void segacd_presentation_set_running(SegaCDPresentation *presentation, int running) {
    if (!presentation) return;
    presentation->running = running != 0;
    if (!running) frame_pacer_reset(&presentation->pacer);
}

int segacd_presentation_handle_event(SegaCDPresentation *presentation,
                                     const SDL_Event *event) {
    RecompRuntimeUiInput input;
    int was_open;
    int was_draining;
    int consumed = 0;
    if (!presentation || !event) return 0;
    if(event->type==SDL_RENDER_TARGETS_RESET||event->type==SDL_RENDER_DEVICE_RESET){
        genesis_hd_gpu_destroy(presentation->hd_gpu);presentation->hd_gpu=NULL;presentation->hd_checked=0;
        for(int i=0;i<LUNAR_LAYER_SLOTS;++i){if(presentation->lay_tex[i])SDL_DestroyTexture(presentation->lay_tex[i]);
            presentation->lay_tex[i]=NULL;presentation->lay_ver[i]=0;}
        if(presentation->sharp_tex){SDL_DestroyTexture(presentation->sharp_tex);presentation->sharp_tex=NULL;}
        if(presentation->side_tex){SDL_DestroyTexture(presentation->side_tex);presentation->side_tex=NULL;}
        if(presentation->note_tex){SDL_DestroyTexture(presentation->note_tex);presentation->note_tex=NULL;}
        presentation->note_until=0;
        still_free(presentation);
    }
    was_open = segacd_presentation_ui_is_open(presentation->ui);
    was_draining = presentation->block_until_release;
    if (event->type == SDL_KEYDOWN && event->key.keysym.scancode == SDL_SCANCODE_F3) {
        if (!event->key.repeat) {
            presentation->chart_on = !presentation->chart_on;
            presentation->settings.frame_chart = presentation->chart_on;
            if (!save_settings(presentation)) fprintf(stderr, "Could not save Lunar settings\n");
            fprintf(stderr, "[LUNAR-PRESENT] frame chart %s (F3)\n", presentation->chart_on ? "on" : "off");
        }
        return 1;
    }
    if (event->type == SDL_KEYDOWN && event->key.keysym.scancode == SDL_SCANCODE_F5) {   /* save at once */
        if (!event->key.repeat && !presentation->state_request) {
            int slot = clamp_value(presentation->settings.state_slot, 1, LUNAR_SLOT_UNDO);
            presentation->state_request = 1;
            presentation->state_request_slot = slot == LUNAR_SLOT_UNDO ? 1 : slot;   /* undo is never saved by hand */
        }
        return 1;
    }
    if (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) {
        SDL_Scancode key = event->key.keysym.scancode;
        int pressed = event->type == SDL_KEYDOWN;
        int slot = game_key_slot(key);
        if (slot >= 0) presentation->game_keys[slot] = pressed;
        if (map_key(key, &input)) {
            consumed = segacd_presentation_ui_handle_input(
                presentation->ui, input, pressed, event->key.repeat != 0);
        }
        if (was_open && !segacd_presentation_ui_is_open(presentation->ui))
            presentation->block_until_release = 1;
        if (consumed || was_open || segacd_presentation_ui_is_open(presentation->ui))
            return 1;
        if (was_draining) {
            (void)segacd_presentation_blocks_game_input(presentation);
            return 1;
        }
        return (is_game_key(key) &&
                segacd_presentation_blocks_game_input(presentation)) ? 1 : 0;
    }
    if (event->type == SDL_CONTROLLERBUTTONDOWN ||
        event->type == SDL_CONTROLLERBUTTONUP) {
        Uint8 button = event->cbutton.button;
        int pressed = event->type == SDL_CONTROLLERBUTTONDOWN;
        if (button < 32) {
            uint32_t bit = UINT32_C(1) << button;
            if (pressed) presentation->controller_buttons |= bit;
            else presentation->controller_buttons &= ~bit;
        }
        if (map_controller_button(button, was_open, &input)) {
            consumed = segacd_presentation_ui_handle_input(
                presentation->ui, input, pressed, 0);
        }
        if (was_open && !segacd_presentation_ui_is_open(presentation->ui))
            presentation->block_until_release = 1;
        if (consumed || was_open || segacd_presentation_ui_is_open(presentation->ui))
            return 1;
        if (was_draining) {
            (void)segacd_presentation_blocks_game_input(presentation);
            return 1;
        }
        return segacd_presentation_blocks_game_input(presentation);
    }
    if (event->type == SDL_CONTROLLERDEVICEREMOVED) {
        presentation->controller_buttons = 0;
        presentation->controller_left_x = 0;
        presentation->controller_left_y = 0;
        return segacd_presentation_blocks_game_input(presentation);
    }
    if (event->type == SDL_CONTROLLERAXISMOTION) {
        if (was_open && (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)) {
            /* left stick moves in the menu: one step each time it is pushed past halfway */
            int x = event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX;
            int old = x ? presentation->controller_left_x : presentation->controller_left_y, v = event->caxis.value;
            int was = old < -20000 ? -1 : old > 20000 ? 1 : 0, now = v < -20000 ? -1 : v > 20000 ? 1 : 0;
            if (now != was) {
                if (was) segacd_presentation_ui_handle_input(presentation->ui, x ? (was < 0 ? RECOMP_RUNTIME_UI_INPUT_LEFT : RECOMP_RUNTIME_UI_INPUT_RIGHT)
                                                                               : (was < 0 ? RECOMP_RUNTIME_UI_INPUT_UP : RECOMP_RUNTIME_UI_INPUT_DOWN), 0, 0);
                if (now) segacd_presentation_ui_handle_input(presentation->ui, x ? (now < 0 ? RECOMP_RUNTIME_UI_INPUT_LEFT : RECOMP_RUNTIME_UI_INPUT_RIGHT)
                                                                               : (now < 0 ? RECOMP_RUNTIME_UI_INPUT_UP : RECOMP_RUNTIME_UI_INPUT_DOWN), 1, 0);
            }
        }
        if (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX)
            presentation->controller_left_x = event->caxis.value;
        else if (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
            presentation->controller_left_y = event->caxis.value;
        return segacd_presentation_is_open(presentation) ||
               segacd_presentation_blocks_game_input(presentation);
    }
    if (event->type == SDL_WINDOWEVENT &&
        event->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
        return segacd_presentation_is_open(presentation) ||
               segacd_presentation_blocks_game_input(presentation);
    return was_open || segacd_presentation_ui_is_open(presentation->ui);
}

void segacd_presentation_set_fast(SegaCDPresentation *presentation, int fast) {
    if (presentation) presentation->fast = fast != 0;
}

uint64_t segacd_presentation_next_deadline(const SegaCDPresentation *presentation) {
    return presentation && presentation->pacer.active ? presentation->pacer.next : 0;
}

uint64_t segacd_presentation_frame_ticks(const SegaCDPresentation *presentation) {
    return presentation ? presentation->pacer.period : 0;
}

int segacd_presentation_battle_speed(const SegaCDPresentation *presentation) {
    return presentation ? clamp_value(presentation->settings.battle_speed, 1, 4) : 1;
}

int segacd_presentation_hd_requested(const SegaCDPresentation *presentation) {
    return presentation && presentation->hd_requested;
}

int segacd_presentation_is_open(const SegaCDPresentation *presentation) {
    return presentation &&
           segacd_presentation_ui_is_open(presentation->ui);
}

unsigned segacd_presentation_view_width(const SegaCDPresentation *presentation) {
    int w=0,h=0;
    if (!presentation || presentation->settings.view_mode==RECOMP_RUNTIME_UI_VIEW_NATIVE)
        return SEGACD_DEFAULT_WIDTH;
    if (presentation->settings.view_mode==RECOMP_RUNTIME_UI_VIEW_FIXED_16_9) {
        w=16;h=9;
    } else if (SDL_GetRendererOutputSize(presentation->renderer,&w,&h)!=0 || w<=0 || h<=0)
        return SEGACD_DEFAULT_WIDTH;
    uint64_t width=((uint64_t)SEGACD_DEFAULT_HEIGHT*(unsigned)w+(unsigned)h/2u)/(unsigned)h;
    if (width<SEGACD_DEFAULT_WIDTH)width=SEGACD_DEFAULT_WIDTH;
    if (width>LUNAR_MAX_VIEW_WIDTH)width=LUNAR_MAX_VIEW_WIDTH;
    return (unsigned)width & ~1u;
}

int segacd_presentation_blocks_game_input(
    SegaCDPresentation *presentation) {
    if (!presentation) return 0;
    if (segacd_presentation_ui_is_open(presentation->ui)) return 1;
    if (!presentation->block_until_release) return 0;
    if (game_inputs_held(presentation)) return 1;
    presentation->block_until_release = 0;
    return 0;
}

static int ensure_frame_capacity(SegaCDPresentation *presentation,
                                 size_t needed) {
    uint32_t *resized;
    if (needed <= presentation->frame_capacity) return 1;
    resized = (uint32_t *)realloc(presentation->frame_copy,
                                  needed * sizeof(*resized));
    if (!resized) return 0;
    presentation->frame_copy = resized;
    presentation->frame_capacity = needed;
    return 1;
}

static int ensure_texture(SegaCDPresentation *presentation,
                          int width, int height) {
    if (presentation->texture && presentation->width == width &&
        presentation->height == height)
        return 1;
    if (presentation->texture) SDL_DestroyTexture(presentation->texture);
    presentation->texture = SDL_CreateTexture(
        presentation->renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!presentation->texture) return 0;
    SDL_SetTextureBlendMode(presentation->texture, SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_SetTextureScaleMode(presentation->texture,
        presentation->settings.linear_filter ? SDL_ScaleModeLinear
                                             : SDL_ScaleModeNearest);
#endif
    presentation->width = width;
    presentation->height = height;
    return 1;
}

/* ------------------------------------------------ high refresh (Phase 5.3)
 * Field frames come as layers (game/lunar_video.c). Each layer is a texture
 * uploaded only when its version changes (once per game frame); the graphics
 * card places it at fractional positions for every picture. A presentation
 * clock at the display's rate issues the pictures inside each game frame's
 * interval: phase 0 = previous camera .. latest camera, one game frame
 * behind (WotES / FF1 method). Nearest filtering only, no blending. */
static double display_rate(SegaCDPresentation *p)
{
    const char *e = getenv("LUNAR_DISPLAY_RATE");
    if (e && *e) { double r = atof(e); if (r > 0.0) return r; }
    SDL_DisplayMode dm;
    int display = SDL_GetWindowDisplayIndex(p->window);
    if (display >= 0 && SDL_GetCurrentDisplayMode(display, &dm) == 0 && dm.refresh_rate > 0) return dm.refresh_rate;
    return 60.0;
}

/* STILL SOFTENING (Dec 26 2026; idea and recipe: EasyOnTheEyes_StillSoften.txt, first in Mystic
 * Quest, then Ninja Gaiden). On an LED the picture is a little soft while it scrolls and razor
 * sharp the moment it stops; that switch reads as a flash at every start and stop. Here the
 * whole picture is slightly softened while it stands still, and the softening fades out as
 * the shown map picks up speed: amount = strength x (1 - speed / 1 px per frame), never more
 * than 1/16 per game frame, spread evenly over the in-between pictures.
 * No shaders: the picture S is copied half a pixel up-left with linear filtering into A, then
 * half a pixel down-right into B (= a 3x3 tent, 1-2-1); B goes over S with alpha = amount.
 * While the setting is on EVERY picture takes this path, also at amount 0, so that nothing
 * but the amount ever changes. Setting Off = the old drawing code, untouched. */
static double still_strength(const SegaCDPresentation *p)
{
    static const double k[4] = {0.0, 0.30, 0.40, 0.50};
    if (p->tv || !p->high_refresh || p->hd_requested || p->still_failed) return 0.0;
    return p->still_env >= 0 ? p->still_env / 100.0 : k[clamp_value(p->settings.still_soften, 0, 3)];
}
/* Once per game frame, before its pictures. */
static void still_step(SegaCDPresentation *p, int ui_open)
{
    double strength = still_strength(p), speed = lunar_video_shown_speed();
    p->still_prev = p->still_now;
    if (strength <= 0.0) { p->still_prev = p->still_now = 0.0; return; }
    if (!p->running || ui_open) { p->still_prev = p->still_now = strength; return; }   /* menu: see it at once */
    double target = strength;
    if (speed >= 0.0) { p->still_unknown = 0; target = strength * (speed < 1.0 ? 1.0 - speed : 0.0); }
    else if (++p->still_unknown <= 6) target = p->still_now;     /* a single plain frame in a walk: hold */
    double d = target - p->still_now, m = 1.0 / 16.0;
    p->still_now += d > m ? m : d < -m ? -m : d;
    if (p->still_log) { static unsigned long long f; fprintf(p->still_log, "%llu,%.3f,%.4f,%.3f,%.3f\n", f++, speed, p->still_now, lunar_video_view_shift(0.0), lunar_video_view_shift(1.0)); }
}
static int still_targets(SegaCDPresentation *p, int w, int h)
{
    if (p->still_s && p->still_w == w && p->still_h == h) return 1;
    SDL_Texture **t[3] = {&p->still_s, &p->still_a, &p->still_b};
    for (int i = 0; i < 3; ++i) {
        if (*t[i]) SDL_DestroyTexture(*t[i]);
        *t[i] = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!*t[i]) {
            fprintf(stderr, "[LUNAR-PRESENT] still softening off, no render target: %s\n", SDL_GetError());
            p->still_failed = 1; still_free(p);
            return 0;
        }
#if SDL_VERSION_ATLEAST(2, 0, 12)
        SDL_SetTextureScaleMode(*t[i], SDL_ScaleModeLinear);
#endif
        SDL_SetTextureBlendMode(*t[i], i == 2 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    }
    p->still_w = w; p->still_h = h;
    fprintf(stderr, "[LUNAR-PRESENT] still softening %.0f%% at %dx%d\n", still_strength(p) * 100.0, w, h);
    return 1;
}
/* The game picture's place in the window, as SDL's logical size puts it. */
static int still_fit(SegaCDPresentation *p, int width, int height, SDL_Rect *r)
{
    int ow = 0, oh = 0;
    if (SDL_GetRendererOutputSize(p->renderer, &ow, &oh) != 0 || ow < width || oh < height) return 0;
    double sx = (double)ow / width, sy = (double)oh / height, s = sx < sy ? sx : sy;
    if (SDL_RenderGetIntegerScale(p->renderer)) s = (int)s;
    r->w = (int)(width * s + 0.001); r->h = (int)(height * s + 0.001);
    r->x = (ow - r->w) / 2; r->y = (oh - r->h) / 2;
    return 1;
}
/* Start drawing into S (window size: soft by one SCREEN pixel, as in the other games) in game pixels; still_end() makes the soft copy. */
static int still_begin(SegaCDPresentation *p, const SDL_Rect *at, int width, int height)
{
    if (!still_targets(p, at->w, at->h)) return 0;
    SDL_RenderSetLogicalSize(p->renderer, 0, 0);
    if (SDL_SetRenderTarget(p->renderer, p->still_s) != 0) { p->still_failed = 1; return 0; }
    SDL_RenderSetViewport(p->renderer, NULL);
    SDL_RenderSetScale(p->renderer, (float)at->w / (float)width, (float)at->h / (float)height);
    return 1;
}
static int still_end(SegaCDPresentation *p, int blur)
{
    SDL_Renderer *r = p->renderer;
    int ok = 1;
    SDL_RenderSetClipRect(r, NULL);
    for (int i = 0; blur && i < 2; ++i) {
        SDL_Texture *from = i ? p->still_a : p->still_s, *to = i ? p->still_b : p->still_a;
        float o = i ? 0.5f : -0.5f;
        SDL_FRect d = {o, o, (float)p->still_w, (float)p->still_h};
        ok &= SDL_SetRenderTarget(r, to) == 0;
        SDL_RenderSetViewport(r, NULL); SDL_RenderSetScale(r, 1.0f, 1.0f);
        ok &= SDL_RenderCopy(r, from, NULL, NULL) == 0;        /* the row and column the shift leaves open */
        ok &= SDL_RenderCopyF(r, from, NULL, &d) == 0;
    }
    SDL_SetRenderTarget(r, NULL);
    SDL_RenderSetScale(r, 1.0f, 1.0f);
    return ok;
}
/* S and, over it, the soft copy, 1:1 into the window. */
static int still_show(SegaCDPresentation *p, double amount, const SDL_Rect *at, int width, int height)
{
    SDL_Renderer *r = p->renderer;
    SDL_RenderSetLogicalSize(r, 0, 0);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    int ok = SDL_RenderClear(r) == 0 && SDL_RenderCopy(r, p->still_s, NULL, at) == 0;
    int a = (int)(amount * 255.0 + 0.5);
    if (ok && a > 0) {
        SDL_SetTextureAlphaMod(p->still_b, (Uint8)a);
        ok = SDL_RenderCopy(r, p->still_b, NULL, at) == 0;
    }
    ++p->still_pics; p->still_full += a > 0 && amount > still_strength(p) - 0.002; p->still_none += a == 0;
    SDL_RenderSetLogicalSize(r, width, height);        /* the note and the frame chart expect it */
    return ok;
}
static double still_amount(const SegaCDPresentation *p, double phase)
{
    return p->still_prev + (p->still_now - p->still_prev) * (phase < 0.0 ? 0.0 : phase > 1.0 ? 1.0 : phase);
}

/* Width of the frame every picture is put into while Widescreen is on: 398 on a 16:9 screen, less
 * if the window is narrower (the game picture never gets smaller for it). The 256 or 320 px
 * picture sits in its middle: the same size and place as without Widescreen. */
static int view_width(SegaCDPresentation *p, int width, int height)
{
    int ow = 0, oh = 0, v;
    if (!wide_on(p) || SDL_GetRendererOutputSize(p->renderer, &ow, &oh) != 0 || oh <= 0) return width;
    v = (int)((double)height * ow / oh + 0.5);
    if (v > 256 + 2 * LUNAR_WIDE_SIDE) v = 256 + 2 * LUNAR_WIDE_SIDE;
    v &= ~1;
    return v > width ? v : width;
}

/* Layer pictures to the graphics card, only what changed. */
static int upload_layers(SegaCDPresentation *p, const LunarLayer *L, int n)
{
    for (int i = 0; i < n; ++i) {
        unsigned s = L[i].slot;
        if (s >= LUNAR_LAYER_SLOTS || L[i].width <= 0 || L[i].height <= 0 || !L[i].pixels) return 0;
        if (!p->lay_tex[s] || p->lay_tw[s] < L[i].width || p->lay_th[s] < L[i].height) {
            int tw = L[i].width > 336 ? L[i].width : 336, th = L[i].height > 256 ? L[i].height : 256;
            if (p->lay_tex[s]) SDL_DestroyTexture(p->lay_tex[s]);
            p->lay_tex[s] = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
            if (!p->lay_tex[s]) { fprintf(stderr, "[LUNAR-PRESENT] layer texture: %s\n", SDL_GetError()); return 0; }
            SDL_SetTextureBlendMode(p->lay_tex[s], SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
            SDL_SetTextureScaleMode(p->lay_tex[s], SDL_ScaleModeNearest);
#endif
            p->lay_tw[s] = tw; p->lay_th[s] = th; p->lay_ver[s] = 0;
        }
        if (p->lay_ver[s] != L[i].version) {
            SDL_Rect r = {0, 0, L[i].width, L[i].height};
            if (SDL_UpdateTexture(p->lay_tex[s], &r, L[i].pixels, L[i].stride * (int)sizeof(uint32_t)) != 0) return 0;
            p->lay_ver[s] = L[i].version;
        }
    }
    return 1;
}
/* Layers into the frame; the game picture (inner px wide) starts at vx. */
static int place_layers(SegaCDPresentation *p, const LunarLayer *L, int n, int vx, int inner, int height)
{
    int ok = 1;
    for (int i = 0; ok && i < n; ++i) {
        SDL_Rect clip = {L[i].clip_x + vx, L[i].clip_y, L[i].clip_w, L[i].clip_h};
        SDL_Rect full = {vx, 0, inner, height};
        if (clip.x < 0) { clip.w += clip.x; clip.x = 0; if (clip.w <= 0) continue; }
        SDL_RenderSetClipRect(p->renderer, L[i].clip_w > 0 && L[i].clip_h > 0 ? &clip : &full);
        SDL_Rect src = {0, 0, L[i].width, L[i].height};
        SDL_FRect dst = {L[i].x + (float)vx, L[i].y, (float)L[i].width, (float)L[i].height};
        if (SDL_RenderCopyF(p->renderer, p->lay_tex[L[i].slot], &src, &dst) != 0) ok = 0;
    }
    SDL_RenderSetClipRect(p->renderer, NULL);
    return ok;
}

static int draw_layers(SegaCDPresentation *p, const LunarLayer *L, int n, int width, int height, double phase)
{
    const int inner = width, vx = (view_width(p, width, height) - width) / 2;
    width += 2 * vx;                                            /* from here on: the frame */
    if (!upload_layers(p, L, n)) return 0;
    /* SMOOTH SCALING (Dec 6, Takkar bricks/roofs): at 4.82x with sharp pixels each game pixel is
     * 4 or 5 screen pixels depending on where it lands, so while the map glides (slowly at a walk's
     * start and end) rows of bricks swap between 4 and 5 px = ripples. Here the layers are drawn
     * into a picture of a whole-number size k (each game pixel exactly k x k, positions still in
     * 1/k px steps), which is then stretched to the window with linear filtering (only the last
     * 4.82/4 = 1.2x is smooth). LUNAR_SHARP_SCALE=0 / F1 Video "Smooth scaling" Off = the old way. */
    int ow = 0, oh = 0, k = 0, sharp = 0;
    SDL_Rect at;
    int still = still_strength(p) > 0.0 && still_fit(p, width, height, &at);
    if (p->settings.sharp_scale && !SDL_RenderGetIntegerScale(p->renderer) && SDL_RenderTargetSupported(p->renderer) &&
        SDL_GetRendererOutputSize(p->renderer, &ow, &oh) == 0 && width > 0 && height > 0) {
        double sx = (double)ow / width, sy = (double)oh / height, sc = sx < sy ? sx : sy;
        k = (int)sc;
        if (k > 8) k = 8;
        sharp = k >= 2 && sc - k > 0.02;
    }
    if (sharp && (!p->sharp_tex || p->sharp_w != width * k || p->sharp_h != height * k)) {
        if (p->sharp_tex) SDL_DestroyTexture(p->sharp_tex);
        p->sharp_tex = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width * k, height * k);
        if (p->sharp_tex) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
            SDL_SetTextureScaleMode(p->sharp_tex, SDL_ScaleModeLinear);
#endif
            SDL_SetTextureBlendMode(p->sharp_tex, SDL_BLENDMODE_NONE);
            p->sharp_w = width * k; p->sharp_h = height * k;
        } else fprintf(stderr, "[LUNAR-PRESENT] smooth scaling texture: %s\n", SDL_GetError());
    }
    if (sharp && p->sharp_tex) {
        if (p->sharp_k != k || !p->sharp_said) {
            fprintf(stderr, "[LUNAR-PRESENT] smooth scaling: map drawn at %dx (%dx%d), stretched to %dx%d\n", k, width * k, height * k, ow, oh);
            p->sharp_k = k; p->sharp_said = 1;
        }
        SDL_RenderSetLogicalSize(p->renderer, 0, 0);
        if (SDL_SetRenderTarget(p->renderer, p->sharp_tex) != 0) { sharp = 0; still = 0; SDL_RenderSetLogicalSize(p->renderer, width, height); }
        else { SDL_RenderSetViewport(p->renderer, NULL); SDL_RenderSetScale(p->renderer, (float)k, (float)k); }
    } else {
        sharp = 0;
        if (!still || !still_begin(p, &at, width, height)) { still = 0; SDL_RenderSetLogicalSize(p->renderer, width, height); }
    }
    SDL_SetRenderDrawColor(p->renderer, 0, 0, 0, 255);
    int ok = SDL_RenderClear(p->renderer) == 0;
    if (ok) ok = place_layers(p, L, n, vx, inner, height);
    SDL_RenderSetClipRect(p->renderer, NULL);
    if (still && sharp) {                            /* the whole-number picture, stretched into S instead of the window */
        SDL_RenderSetScale(p->renderer, 1.0f, 1.0f);
        if (still_begin(p, &at, width, height)) ok &= SDL_RenderCopy(p->renderer, p->sharp_tex, NULL, NULL) == 0;
        else still = 0;
    }
    if (still) {
        double amount = still_amount(p, phase);
        int done = still_end(p, amount > 0.002);
        return ok && done && still_show(p, amount, &at, width, height);
    }
    if (sharp) {                                     /* back to the window: stretch the whole-number picture */
        SDL_SetRenderTarget(p->renderer, NULL);
        SDL_RenderSetScale(p->renderer, 1.0f, 1.0f);
        SDL_RenderSetLogicalSize(p->renderer, width, height);
        SDL_SetRenderDrawColor(p->renderer, 0, 0, 0, 255);
        if (ok && (SDL_RenderClear(p->renderer) != 0 || SDL_RenderCopy(p->renderer, p->sharp_tex, NULL, NULL) != 0)) ok = 0;
    }
    return ok;
}

/* TV mode active now: chosen at start, a 58.5-61.5 Hz display, VSync lock not turned off. */
static int tv_active(SegaCDPresentation *p, double rate)
{
    int on = p->tv && p->vl_allowed && rate >= 58.5 && rate <= 61.5;
    if (on != p->tv_on || !p->tv_said) {
        if (p->tv && p->tv_said)
            fprintf(stderr, "[tv] %s (display %.2f Hz)\n", on ? "TV mode ON" : "TV mode paused: not a 60 Hz display or VSync lock off", rate);
        p->tv_said = 1; p->tv_on = on;
    }
    return on;
}
/* One TV picture: floor (never faster than 90% of a refresh, if VSync is ignored), present,
 * measure the interval since the last one; > 1.5 refreshes = a repeated (held) picture. */
static void tv_present(SegaCDPresentation *p, int kind, double rate)
{
    double period = 1000.0 / rate;
    uint64_t now = SDL_GetPerformanceCounter();
    if (p->tv_flip) {
        uint64_t floor_t = p->tv_flip + (uint64_t)(0.9 * period * (double)p->frequency / 1000.0);
        if (now < floor_t) { genesis_host_wait_until(floor_t, p->frequency); now = SDL_GetPerformanceCounter(); }
    }
    p->tv_render_ms = p->tv_start && now > p->tv_start ? (double)(now - p->tv_start) * 1000.0 / (double)p->frequency : 0.0;
    chart_present(p, kind);
    uint64_t t = SDL_GetPerformanceCounter();
    double iv = p->tv_flip ? (double)(t - p->tv_flip) * 1000.0 / (double)p->frequency : 0.0;
    int held = 0;
    if (p->tv_flip && iv < 100.0) {
        int b = (int)(iv * 10.0 + 0.5); if (b > 1000) b = 1000;
        ++p->tv_hist[b]; ++p->tv_frames;
        if (iv > 1.5 * period) { held = 1; ++p->tv_held; p->tv_extra_ms += 2.0; if (p->tv_extra_ms > 8.0) p->tv_extra_ms = 8.0; }
    }
    if (p->tv_csv)
        fprintf(p->tv_csv, "%llu,%.2f,%.2f,%.2f,%.2f,,%d\n", p->tv_frames, iv, p->tv_work[(p->tv_wi + 119u) % 120u],
                p->tv_render_ms, p->tv_budget_ms, held);
    p->tv_flip = t;
}
void segacd_presentation_tv_handover(SegaCDPresentation *p, double job_ms)
{
    if (!p) return;
    p->job_ms = job_ms;
    uint64_t now = SDL_GetPerformanceCounter();
    if (!p->tv_on || !p->running || segacd_presentation_ui_is_open(p->ui) || p->fast || !p->tv_flip) { p->tv_start = now; return; }
    double rate = display_rate(p), period = 1000.0 / rate;
    double work = job_ms > p->tv_render_ms ? job_ms : p->tv_render_ms;
    p->tv_work[p->tv_wi] = work; p->tv_wi = (p->tv_wi + 1u) % 120u;          /* the last 2 s */
    p->tv_work_sum += work; if (work > p->tv_work_max) p->tv_work_max = work;
    double worst = 0.0; for (int i = 0; i < 120; ++i) if (p->tv_work[i] > worst) worst = p->tv_work[i];
    p->tv_extra_ms -= 0.02; if (p->tv_extra_ms < 0.0) p->tv_extra_ms = 0.0;   /* after a held picture: slowly back down */
    p->tv_budget_ms = worst + 3.0 + p->tv_extra_ms;
    if (p->tv_handover && p->tv_budget_ms < period - 0.5) {
        uint64_t target = p->tv_flip + (uint64_t)((period - p->tv_budget_ms) * (double)p->frequency / 1000.0);
        if (now < target && target - now < (uint64_t)p->frequency / 20u) {
            genesis_host_wait_until(target, p->frequency);
            uint64_t after = SDL_GetPerformanceCounter();
            p->tv_wait_sum += (double)(after - now) * 1000.0 / (double)p->frequency; ++p->tv_waits;
            now = after;
        }
    }
    p->tv_start = now;
}

/* 1 = this frame was presented as layered pictures; 0 = use the ordinary path. */
static int present_layered(SegaCDPresentation *p, int width, int height)
{
    LunarLayer L[LUNAR_LAYER_SLOTS];
    double rate = display_rate(p);
    p->hr_rate = rate;
    int tvm = tv_active(p, rate);
    if (rate < 70.0 && !tvm) return 0;                           /* a 60 Hz monitor gains nothing */
    if (p->fast) return 0;      /* battle fast-forward: one plain picture per group (Vay path), no in-betweens */
    if (tvm) {                  /* TV: one picture per frame at the game's latest positions, the TV is the clock */
        int n = lunar_video_layers(1.0, L, LUNAR_LAYER_SLOTS, width, height);
        if (n <= 0) { if (p->hr_frames) ++p->hr_fallback; return 0; }
        set_vsync(p, 1);
        if (!draw_layers(p, L, n, width, height, 1.0)) return 0;
        tv_present(p, 1, rate);
        vlock_account(p, 1, rate);
        ++p->hr_pictures; ++p->hr_frames;
        return 1;
    }
    if (lunar_video_layers(1.0, L, LUNAR_LAYER_SLOTS, width, height) <= 0) { if (p->hr_frames) ++p->hr_fallback; return 0; }
    uint64_t ready = SDL_GetPerformanceCounter();
    if (p->hr_return_at && ready > p->hr_return_at) {           /* game step since the last layered return */
        double step = (double)(ready - p->hr_return_at) * 1000.0 / (double)p->frequency;
        if (step < 100.0) { p->hr_step_sum_ms += step; ++p->hr_steps; if (step > p->hr_step_max_ms) p->hr_step_max_ms = step; }
    }
    int vn = vlock_n(p, rate);
    if (vn) {                                                    /* the display is the clock */
        set_vsync(p, 1);
        int shown = 0;
        for (int k = 0; k < vn; ++k) {
            int n = lunar_video_layers((double)k / vn, L, LUNAR_LAYER_SLOTS, width, height);
            if (n <= 0 || !draw_layers(p, L, n, width, height, (double)k / vn)) break;
            chart_present(p, 1);
            ++shown; ++p->hr_pictures;
        }
        if (!shown) return 0;
        vlock_account(p, vn, rate);
        ++p->hr_frames;
        p->hr_return_at = SDL_GetPerformanceCounter();
        return 1;
    }
    set_vsync(p, 0);
    uint64_t guest = frame_pacer_deadline(&p->pacer, ready);
    double guest_period = (double)p->frequency * 896040.0 / 53693175.0;
    uint64_t display_period = (uint64_t)((double)p->frequency / rate);
    presentation_clock_begin(&p->clock, p->frequency, rate, guest);
    uint64_t at; double phase; int shown = 0;
    while (presentation_clock_next(&p->clock, guest, guest_period, &at, &phase)) {
        uint64_t now = SDL_GetPerformanceCounter();
        if (now > at && now - at > display_period) { ++p->hr_dropped; continue; }   /* never a burst */
        int n = lunar_video_layers(phase, L, LUNAR_LAYER_SLOTS, width, height);
        if (n <= 0 || !draw_layers(p, L, n, width, height, phase)) break;
        genesis_host_wait_until(at, p->frequency);      /* precise: 240 Hz slots are 4.17 ms */
        now = SDL_GetPerformanceCounter();
        if (now > at) {
            double late = (double)(now - at) * 1000.0 / (double)p->frequency;
            if (late > 1.0) ++p->hr_late;
            if (late > p->hr_late_max_ms) p->hr_late_max_ms = late;
        }
        chart_present(p, 1);
        ++shown; ++p->hr_pictures;
    }
    if (!shown) {                                                /* everything was overdue: show the frame now */
        int n = lunar_video_layers(1.0, L, LUNAR_LAYER_SLOTS, width, height);
        if (n <= 0 || !draw_layers(p, L, n, width, height, 1.0)) return 0;
        chart_present(p, 1);
        ++p->hr_pictures;
    }
    ++p->hr_frames;
    p->hr_return_at = SDL_GetPerformanceCounter();
    if (p->hr_log && p->hr_pictures - p->hr_log_pictures >= 1200) {
        p->hr_log_pictures = (unsigned)p->hr_pictures;
        fprintf(stderr, "[LUNAR-PRESENT] %.2f Hz: layered frames %llu, pictures %llu, dropped %llu, late>1ms %llu "
                "(max %.2f ms), game step avg %.2f ms max %.2f ms\n", rate, p->hr_frames, p->hr_pictures,
                p->hr_dropped, p->hr_late, p->hr_late_max_ms,
                p->hr_steps ? p->hr_step_sum_ms / p->hr_steps : 0.0, p->hr_step_max_ms);
        p->hr_late_max_ms = p->hr_step_max_ms = 0.0;
    }
    return 1;
}

/* A battle shown without layers (Battle speed 2x and up): its sides, both in one texture. */
static int draw_plain_sides(SegaCDPresentation *p, int left, int width, int height)
{
    enum { S = LUNAR_WIDE_SIDE };
    const uint32_t *px[2] = {lunar_video_plain_side(0), lunar_video_plain_side(1)};
    if (!px[0] || !px[1] || width != 256 || height != 224) return 0;
    if (!p->side_tex) {
        p->side_tex = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 2 * S, 224);
        if (!p->side_tex) return 0;
        SDL_SetTextureBlendMode(p->side_tex, SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 12)
        SDL_SetTextureScaleMode(p->side_tex, SDL_ScaleModeNearest);
#endif
    }
    for (int s = 0; s < 2; ++s) {
        SDL_Rect r = {s * S, 0, S, 224}, at = {s ? left + width : left - S, 0, S, 224};
        if (SDL_UpdateTexture(p->side_tex, &r, px[s], S * (int)sizeof(uint32_t)) != 0) return 0;
        int cut = at.x < 0 ? -at.x : 0;                          /* a narrower window: the part next to the picture */
        if (cut) { r.x += cut; r.w -= cut; at.x = 0; at.w -= cut; }
        if (s && at.w > left) { r.w = at.w = left; }
        if (r.w > 0 && SDL_RenderCopy(p->renderer, p->side_tex, &r, &at) != 0) return 0;
    }
    return 1;
}
/* The game's own picture in the middle of the frame; behind the F1 menu the sides stay, dimmed like the rest. */
static int plain_compose(SegaCDPresentation *p, SDL_Texture *t, int width, int height, int view, int menu)
{
    SDL_Rect in = {(view - width) / 2, 0, width, height};
    SDL_FRect at = {(float)in.x + (menu ? (float)lunar_video_view_shift(1.0) : 0.0f), 0.0f, (float)width, (float)height};
    int ok = SDL_SetRenderDrawColor(p->renderer, 0, 0, 0, 255) == 0 && SDL_RenderClear(p->renderer) == 0;
    if (menu && in.x > 0) {
        LunarLayer L[LUNAR_LAYER_SLOTS];
        int n = lunar_video_sides(L, LUNAR_LAYER_SLOTS);
        if (n > 0 && upload_layers(p, L, n)) place_layers(p, L, n, in.x, width, height);
        else n = draw_plain_sides(p, in.x, width, height);
        if (n > 0) {
            SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(p->renderer, 0, 0, 0, 130);      /* recomp-ui's own shade */
            SDL_Rect all = {0, 0, view, height};
            SDL_RenderFillRect(p->renderer, &all);
            SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(p->renderer, 0, 0, 0, 255);
        }
    } else if (in.x > 0) draw_plain_sides(p, in.x, width, height);
    return ok && (in.x ? SDL_RenderCopyF(p->renderer, t, NULL, &at) : SDL_RenderCopy(p->renderer, t, NULL, NULL)) == 0;
}
/* ... into the window: as it is, or (still != NULL) from the still softening targets. */
static int plain_draw(SegaCDPresentation *p, SDL_Texture *t, const SDL_Rect *still, double phase, int width, int height, int view, int menu)
{
    if (still) return still_show(p, still_amount(p, phase), still, view, height);
    SDL_RenderSetLogicalSize(p->renderer, view, height);
    return plain_compose(p, t, width, height, view, menu);
}

int segacd_presentation_present(SegaCDPresentation *presentation,
                                const uint32_t *pixels, int width, int height,
                                int source_pitch_bytes) {
    size_t row_bytes;
    size_t count;
#if !GENESIS_FINAL_PIXEL_PIPELINE
    int y;
#endif
    if (!presentation || !pixels || width <= 0 || height <= 0 ||
        width > INT_MAX / (int)sizeof(uint32_t))
        return 0;
    row_bytes = (size_t)width * sizeof(uint32_t);
    if (source_pitch_bytes < 0 || (size_t)source_pitch_bytes < row_bytes ||
        (size_t)height > SIZE_MAX / (size_t)width ||
        (source_pitch_bytes > 0 && (size_t)height >
             SIZE_MAX / (size_t)source_pitch_bytes))
        return 0;
    count = (size_t)width * (size_t)height;
    if (count > SIZE_MAX / sizeof(uint32_t))return 0;
    const void *upload_pixels=pixels;
    int upload_pitch=source_pitch_bytes;
    int ui_open=segacd_presentation_ui_is_open(presentation->ui);
    if(presentation->tv){       /* TV: no mouse pointer while playing */
        int hide=!ui_open;
        if(hide!=presentation->cursor_hidden){SDL_ShowCursor(hide?SDL_DISABLE:SDL_ENABLE);presentation->cursor_hidden=hide;}
    }
    still_step(presentation,ui_open);
    lunar_video_set_view_side((view_width(presentation,width,height)-width)/2);
    if((presentation->high_refresh||presentation->tv)&&presentation->running&&!ui_open&&!presentation->hd_requested&&
       !presentation->settings.linear_filter&&present_layered(presentation,width,height)) {
        /* a few unsmoothed pictures between smoothed ones would look like a flicker */
        if(presentation->plain_run&&presentation->plain_run<=6)
            log_moment(presentation,"unsmoothed pictures between smoothed ones",presentation->plain_run,"game frames");
        presentation->plain_run=0;
        return 1;
    }
    if(presentation->hr_frames&&presentation->running&&!ui_open&&!presentation->fast)++presentation->plain_run;
    else presentation->plain_run=100;
    /* width/height stay those of the ordinary texture */
    presentation->hr_return_at=0;
#if GENESIS_FINAL_PIXEL_PIPELINE
    int stage=ui_open || (source_pitch_bytes&3);
    if(stage && !ensure_frame_capacity(presentation,count))return 0;
    GenesisPixelView frame;
    if(!genesis_frame_pixels(&frame,pixels,source_pitch_bytes,presentation->frame_copy,
            presentation->frame_capacity*sizeof(uint32_t),width*4,width,height,width,height,
            stage,NULL,NULL))return 0;
    if(ui_open)segacd_presentation_ui_render_argb8888(presentation->ui,
        (void *)frame.pixels,width,height,frame.pitch_bytes);
    upload_pixels=frame.pixels;upload_pitch=frame.pitch_bytes;
#else
    if(!ensure_frame_capacity(presentation,count))return 0;
    for (y = 0; y < height; ++y) {
        const uint8_t *source_row = (const uint8_t *)pixels +
                                    (size_t)y * (size_t)source_pitch_bytes;
        memcpy(presentation->frame_copy + (size_t)y * (size_t)width,
               source_row, row_bytes);
    }
    segacd_presentation_ui_render_argb8888(presentation->ui,
                                           presentation->frame_copy, width,
                                           height, width * (int)sizeof(uint32_t));
    upload_pixels=presentation->frame_copy;upload_pitch=width*(int)sizeof(uint32_t);
#endif
    if (!ensure_texture(presentation, width, height)) return 0;
    SDL_Texture *frame_texture=presentation->texture;
    if(presentation->hd_requested&&presentation->native_jobs&&!ui_open){
        if(!presentation->hd_checked){presentation->hd_gpu=genesis_hd_gpu_create(presentation->renderer,presentation->texture);presentation->hd_checked=1;}
        const GVDPRasterFrame *jobs=gvdp_hd_acquire();
        if(jobs&&jobs->width==(unsigned)width&&jobs->height==(unsigned)height){
            SDL_Texture *enhanced=genesis_hd_gpu_render(presentation->hd_gpu,jobs,presentation->internal_scale,NULL);
            if(enhanced){
#if SDL_VERSION_ATLEAST(2,0,12)
                SDL_SetTextureScaleMode(enhanced,presentation->settings.linear_filter?SDL_ScaleModeLinear:SDL_ScaleModeNearest);
#endif
                frame_texture=enhanced;
            }
        }
        if(jobs)gvdp_hd_release(jobs);
    }
    if (frame_texture==presentation->texture&&SDL_UpdateTexture(presentation->texture, NULL, upload_pixels,
                          upload_pitch) != 0)
        return 0;
    /* Battles, menus and movies without layers: the same still softening, or the sharpness would jump. */
    SDL_Rect still_at;
    int view = view_width(presentation, width, height);
    int still = still_strength(presentation) > 0.0 && still_fit(presentation, view, height, &still_at) &&
                still_begin(presentation, &still_at, view, height);
    if (still) {
        if (!plain_compose(presentation, frame_texture, width, height, view, ui_open) ||
            !still_end(presentation, presentation->still_prev > 0.002 || presentation->still_now > 0.002)) return 0;
    }
    if (!plain_draw(presentation, frame_texture, still ? &still_at : NULL, 0.0, width, height, view, ui_open)) return 0;
    uint64_t ready = presentation->running ? SDL_GetPerformanceCounter() : 0;
    uint64_t deadline = 0;
    /* High refresh on, but this is a battle/movie/menu/title picture (no layers): the same
     * picture goes out on every display-clock slot of this game frame (exactly like the map
     * path, so ~4 per frame at 240 Hz), keeping a steady display-rate signal (no
     * variable-refresh swings between maps and battles). Nothing changes on screen. */
    if (presentation->tv && presentation->running && !ui_open && !presentation->fast) {
        double tr = display_rate(presentation);
        if (tv_active(presentation, tr)) {   /* TV: battles, movies, menus - one picture per frame, the TV is the clock */
            set_vsync(presentation, 1);
            tv_present(presentation, 2, tr);
            vlock_account(presentation, 1, tr);
            presentation->width = width;
            presentation->height = height;
            return 1;
        }
    }
    /* Dec 6 (tv1: High refresh off on a 240 Hz display = timer pacing, a beat stutter every ~10-16 s):
     * whenever the display is a whole multiple of the game's rate, plain pictures are locked to it
     * too (repeated n times with VSync), High refresh on or off. */
    double repeat_rate = (presentation->running && !ui_open && !presentation->fast)
                         ? display_rate(presentation) : 0.0;
    int rvn = repeat_rate >= 70.0 ? vlock_n(presentation, repeat_rate) : 0;
    if (rvn) {                       /* same picture on each of the n refreshes, display as the clock */
        set_vsync(presentation, 1);
        for (int k = 0; k < rvn; ++k) {
            if (k && !plain_draw(presentation, frame_texture, still ? &still_at : NULL, (double)k / rvn, width, height, view, ui_open)) break;
            chart_present(presentation, 2);
            ++presentation->hr_repeats;
        }
        vlock_account(presentation, rvn, repeat_rate);
        presentation->width = width;
        presentation->height = height;
        return 1;
    }
    if (repeat_rate >= 70.0) {
        set_vsync(presentation, 0);
        deadline = frame_pacer_deadline(&presentation->pacer, ready);
        double guest_period = (double)presentation->frequency * 896040.0 / 53693175.0;
        uint64_t display_period = (uint64_t)((double)presentation->frequency / repeat_rate);
        presentation_clock_begin(&presentation->clock, presentation->frequency, repeat_rate, deadline);
        uint64_t at; double phase; int shown = 0;
        while (presentation_clock_next(&presentation->clock, deadline, guest_period, &at, &phase)) {
            uint64_t now = SDL_GetPerformanceCounter();
            if (now > at && now - at > display_period) continue;
            if (shown && !plain_draw(presentation, frame_texture, still ? &still_at : NULL, phase, width, height, view, ui_open)) break;
            genesis_host_wait_until(at, presentation->frequency);
            chart_present(presentation, 2);
            ++shown; ++presentation->hr_repeats;
        }
        if (!shown) chart_present(presentation, 2);
        presentation->width = width;
        presentation->height = height;
        return 1;
    }
    if (presentation->running) {
        set_vsync(presentation, 0);
        deadline = frame_pacer_deadline(&presentation->pacer, ready);
        genesis_host_park_until(deadline, presentation->frequency);
    }
    uint64_t submit = presentation->timing ? SDL_GetPerformanceCounter() : 0;
    chart_present(presentation, 3);
    if (presentation->timing && presentation->running &&
        presentation->timing_count < SEGACD_PRESENT_SAMPLES) {
        SegaCDPresentSample *s = &presentation->timing[presentation->timing_count++];
        s->ready = ready; s->deadline = deadline; s->submit = submit;
        s->complete = SDL_GetPerformanceCounter();
    }
    presentation->width = width;
    presentation->height = height;
    return 1;
}
