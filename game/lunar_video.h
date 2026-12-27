/* Vay presentation adapter (Phase 5, 240 Hz).
 * Reads each finished scanline through the engine's video observer (machine.h)
 * and the VDP state after the frame; never changes the machine. Field frames
 * (Lunar: 256 px field and battle screens) become layers the presenter places at fractional
 * positions for the in-between pictures. */
#ifndef LUNAR_VIDEO_H
#define LUNAR_VIDEO_H
#include <stdint.h>
#include "machine.h"
/* layers: 1 = build field layers for high refresh. LUNAR_VIDEO_CHECK=file.csv
 * additionally turns the self-checks on (one CSV row per frame).
 * Returns 1 = ok (also when nothing is enabled). */
int  lunar_video_install(SegaCDMachine *m, int layers);
void lunar_video_frame(const SegaCDMachine *m);   /* call after each completed frame */
void lunar_video_close(void);                     /* prints the check summary */
void lunar_video_cut(void);                       /* after a save-state load: next frame is a cut */
/* Two banks: lunar_video_frame() may run on the game's worker thread right after the
 * frame (it builds into the hidden bank); the main thread calls lunar_video_publish()
 * after joining the worker, which makes that bank the shown one. */
void lunar_video_publish(void);
/* Runtime switches (main thread, between frames): build layers, dither blending, sprite glide. */
void lunar_video_set_options(int layers, int dither, int glide);
/* Soften busy floors: 0 off, 1 light, 2 strong (map layers only, high refresh). */
void lunar_video_set_soften(int level);
/* Steady camera on/off (main thread, between frames; LUNAR_STEADY_CAMERA overrides via the settings). */
void lunar_video_set_steady(int on);
/* Gentle start: the camera eases in over 0.15 s when a walk starts from standing (needs Steady camera). */
void lunar_video_set_gentle(int on);
/* Battle fast-forward running: the presenter shows the plain (softened) picture, so build it every frame. */
void lunar_video_set_fast(int on);
/* Fast-forward: will the frame about to run be shown? 0 = skip all picture work for it
 * (it is never presented); 1 = build only what the plain path shows (soft picture). */
void lunar_video_set_shown_hint(int shown);
/* The game's own picture of the latest frame with "Soften busy floors" applied to
 * its background (plane B) pixels, for pictures shown without layers: battles and
 * the effect frames around them. Sprites and plane A stay sharp. Stride
 * GVDP_MAX_WIDTH pixels. NULL = show the machine's picture unchanged. */
const uint32_t *lunar_video_soft_picture(unsigned width, unsigned height);

/* One layer of a picture, back to front. Pixels are ARGB, alpha 0 =
 * transparent; they stay unchanged while (slot, version) is unchanged.
 * x/y = top-left in native screen pixels (fractional); clip_w <= 0 = none. */
#define LUNAR_LAYER_SLOTS 30                  /* planes 4 + sprite groups 8 x 2 + window 2 + widescreen sides 2 x 4 */
typedef struct LunarLayer {
    const uint32_t *pixels;
    int width, height, stride;          /* stride in pixels */
    unsigned slot;
    uint64_t version;
    float x, y;
    int clip_x, clip_y, clip_w, clip_h;
} LunarLayer;
/* Widescreen (Dec 26, step 4): fill the sides of map screens from the game's own map. x then runs
 * from -LUNAR_WIDE_SIDE to width + LUNAR_WIDE_SIDE (lunar_wide.h) in the layers below. */
void lunar_video_set_wide(int on);
/* Room for sides in the window, px of the game (0 .. LUNAR_WIDE_SIDE). Main thread, before the layers. */
void lunar_video_set_view_side(int side);
/* At the end of a map the picture leaves the middle of the frame by this many px (to the right). */
double lunar_video_view_shift(double phase);
/* Only the sides of the latest frame, for a picture shown without layers (F1 menu open). */
int lunar_video_sides(LunarLayer *out, int max);
/* Battle sides for a picture shown without layers (Battle speed 2x and up, single frames):
 * LUNAR_WIDE_SIDE x 224 px, side 0 = left, 1 = right. NULL = none. */
const uint32_t *lunar_video_plain_side(int side);
/* Layers of the latest frame for the picture at phase 0 (previous camera)
 * .. 1 (latest camera). Returns the count, or 0 = present the game's own
 * picture (not a field frame, a cut, a failed check, ...). */
/* How fast the shown map glides in the latest frame, px per game frame (larger axis), after
 * Steady camera and Gentle start: 0 = standing. -1 = unknown (no layers for this frame). */
double lunar_video_shown_speed(void);
int lunar_video_layers(double phase, LunarLayer *out, int max, int width, int height);
#endif
