#ifndef SEGACD_PRESENTATION_UI_H
#define SEGACD_PRESENTATION_UI_H

#include <stddef.h>
#include <stdint.h>

#include "recomp_runtime_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SegaCDPresentationUI SegaCDPresentationUI;

/* Small frontend-owned setting snapshot. The bridge never persists this itself. */
typedef struct SegaCDPresentationSettings {
    int fullscreen;       /* 0 windowed, 1 borderless, 2 exclusive */
    int window_scale;     /* 1..window_scale_max */
    int linear_filter;    /* boolean */
    int audio_enabled;    /* boolean */
    int volume;           /* 0..100 */
    int view_mode;        /* RecompRuntimeUiViewMode */
    int internal_scale;   /* display-only, applies on next launch */
    /* Vay Phase 5 / Easy on the Eyes switches (booleans, default on). */
    int high_refresh;     /* 240 Hz in-between pictures on map screens */
    int dither_blend;     /* fine checker patterns shown as their average colour */
    int sprite_glide;     /* NPCs glide with the map */
    int calm_dash;        /* dash 2 px per frame instead of 4 */
    int encounters;       /* random encounters: 0 Normal, 1 Half, 2 Quarter, 3 Eighth */
    int battle_speed;     /* battle fast-forward: 1 normal .. 4 */
    int state_slot;       /* save-state slot 1..9 */
    int pixel_perfect;    /* whole-number scale only (black borders), boolean */
    int widescreen;       /* Lunar Dec 26: 0 off, 1 = 16:9 (398 x 224), map screens show more of the map */
    int still_soften;     /* Lunar Dec 26: whole picture softer while it stands still: 0 off, 1..3 = 30/40/50 % */
    int soften;           /* soften busy floors: 0 off, 1 light, 2 strong */
    int steady_camera;    /* Lunar Dec 5: glide through the game's 1-frame camera pauses */
    int frame_chart;      /* Lunar Dec 5: P/S timing box in the corner (also F3) */
    int gentle_start;     /* Lunar Dec 5: camera eases in when a walk starts (start-of-walk flash) */
    int fast_disc;        /* Lunar Dec 5: 0 original drive, 1 fast seek, 2 fast seek + 4x data reads */
    int world_dash;       /* Lunar Dec 6: hold B (Cross) on the world map = town walking speed */
    int busy_boost;       /* Lunar Dec 27: Sub CPU at 200 % while walking (busy areas skipped frames) */
    int calm_statues;     /* Lunar Dec 28: healing statues without the white flash */
    int screen;           /* Lunar Dec 6: 0 Monitor, 1 TV 60 Hz (whole-number size), 2 TV 60 Hz fill; next start */
    int sharp_scale;      /* Lunar Dec 6: map drawn at a whole-number size, then smoothly stretched */
    int hr_v;             /* settings version: < 1 = written before 240 Hz worked -> turn it on once */
} SegaCDPresentationSettings;

typedef struct SegaCDPresentationUICallbacks {
    void *context;

    /* Apply a standard or host-defined setting to the frontend. Return nonzero
       only after accepting it. The bridge commits its local snapshot afterward. */
    int (*apply_setting)(void *context, const char *key, int value);

    /* Optional extra-item accessors; extra rows are omitted without both.
       The host must pass only extras supported by the active frontend/game.
       In particular, only pass widescreen controls when those features work. */
    int (*get_extra_value)(void *context, const RecompRuntimeUiItem *item,
                           int *value_out);
    int (*set_extra_value)(void *context, const RecompRuntimeUiItem *item,
                           int value);
    int (*is_extra_enabled)(void *context, const RecompRuntimeUiItem *item);
    int (*run_extra_action)(void *context, const RecompRuntimeUiItem *item);

    /* Return genuinely supported fixed/adaptive view modes. Native is implicit. */
    unsigned (*supported_view_modes)(void *context);

    /* Called by recomp-ui after an accepted setting change. */
    void (*save_settings)(void *context,
                          const SegaCDPresentationSettings *settings);
    /* Host pauses/resumes game input/simulation as it sees the visibility change. */
    void (*visibility_changed)(void *context, int open);
    /* Optional: colour of a row's value, for every row (RecompRuntimeUiCallbacks.value_look):
       0 as before, 1 usual value (green), 2 changed (yellow), 3 does nothing now (grey). */
    int (*value_look)(void *context, const RecompRuntimeUiItem *item);
} SegaCDPresentationUICallbacks;

typedef struct SegaCDPresentationUIConfig {
    SegaCDPresentationSettings *settings; /* caller-owned, required */
    SegaCDPresentationUICallbacks callbacks;
    const RecompRuntimeUiItem *extra_items; /* caller-owned, optional */
    size_t extra_item_count;
    int window_scale_max; /* defaults to 8 */
    const char *subtitle;  /* caller-owned, optional */
} SegaCDPresentationUIConfig;

SegaCDPresentationUI *segacd_presentation_ui_create(
    const SegaCDPresentationUIConfig *config);
void segacd_presentation_ui_destroy(SegaCDPresentationUI *ui);

int segacd_presentation_ui_is_open(const SegaCDPresentationUI *ui);
int segacd_presentation_ui_wants_text_input(const SegaCDPresentationUI *ui);
void segacd_presentation_ui_open(SegaCDPresentationUI *ui);
void segacd_presentation_ui_close(SegaCDPresentationUI *ui);
/* Show a short message in the menu's status line (bottom right) for a few seconds. */
void segacd_presentation_ui_set_status(SegaCDPresentationUI *ui, const char *text);

/* Returns nonzero when the menu consumed this mapped input. While open, all
   mapped inputs are consumed, so the host must not forward game controls. */
int segacd_presentation_ui_handle_input(SegaCDPresentationUI *ui,
                                        RecompRuntimeUiInput input,
                                        int pressed, int repeat);

/* Overlay onto the host-owned little-endian SDL ARGB8888/BGRA frame. */
void segacd_presentation_ui_render_argb8888(SegaCDPresentationUI *ui,
                                           void *pixels, int width,
                                           int height, int pitch_bytes);

#ifdef __cplusplus
}
#endif

#endif
