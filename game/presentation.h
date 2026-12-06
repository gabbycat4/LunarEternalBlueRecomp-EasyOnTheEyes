#ifndef SEGACD_PRESENTATION_H
#define SEGACD_PRESENTATION_H

#include <stdint.h>

#include <SDL2/SDL.h>

typedef struct SegaCDPresentation SegaCDPresentation;
unsigned segacd_presentation_startup_scale(const char *settings_path);
/* Explicit provenance: pixels still belong to the native VDP renderer. */
void segacd_presentation_native_jobs(SegaCDPresentation *presentation, int eligible);

/* Owns its streaming texture and UI; window and renderer remain host-owned.
   The settings path is explicit so the host can keep all persistent data off C:. */
SegaCDPresentation *segacd_presentation_create(SDL_Window *window,
                                               SDL_Renderer *renderer,
                                               const char *settings_path,
                                               int force_mute);
void segacd_presentation_destroy(SegaCDPresentation *presentation);
/* Paused/menu/debug-stopped frames do not advance a delivery schedule. */
void segacd_presentation_set_running(SegaCDPresentation *presentation, int running);

/* Call for every SDL event. Returns nonzero when the event belongs to the menu
   or must be withheld from the game while held inputs drain after menu close. */
int segacd_presentation_handle_event(SegaCDPresentation *presentation,
                                     const SDL_Event *event);
/* Battle fast-forward: speed setting (1 = normal .. 4), "fast" mode (one picture per
   shown frame, no blocking repeats), and the pacer's next deadline / frame length in
   performance-counter ticks (0 = not running). */
int segacd_presentation_battle_speed(const SegaCDPresentation *presentation);
void segacd_presentation_set_fast(SegaCDPresentation *presentation, int fast);
uint64_t segacd_presentation_next_deadline(const SegaCDPresentation *presentation);
uint64_t segacd_presentation_frame_ticks(const SegaCDPresentation *presentation);
/* Nonzero when the HD internal-scale path is in use (needs the live machine pixels). */
int segacd_presentation_hd_requested(const SegaCDPresentation *presentation);
int segacd_presentation_is_open(const SegaCDPresentation *presentation);
/* TV mode (F1 > Video > Screen = TV): call right before a game frame starts. Waits so the
   frame's work ends just before the TV's next refresh ("late hand-over"; a graphics card that
   idles most of the frame clocks down and misses refreshes). job_ms = the last game frame's
   work on the worker. Does nothing outside TV mode. */
void segacd_presentation_tv_handover(SegaCDPresentation *presentation, double job_ms);
/* Save states (F1 > Save states). Returns 0 = nothing, 1 = Save State, 2 = Load State
   was chosen; *slot = the slot. The host performs it at its safe point. */
int segacd_presentation_take_state_request(SegaCDPresentation *presentation, int *slot);
/* Result message: menu status line + window title for a few seconds. close_menu = 1
   closes the menu (after a successful load) without passing the key to the game. */
void segacd_presentation_state_message(SegaCDPresentation *presentation,
                                       const char *text, int close_menu);
/* Poll once per frame before sampling game controls. */
int segacd_presentation_blocks_game_input(
    SegaCDPresentation *presentation);
/* Native, fixed 16:9, or the actual drawable window aspect. Rounded to a
   symmetric even guest-pixel width; the native view is the minimum. */
unsigned segacd_presentation_view_width(const SegaCDPresentation *presentation);

/* Synchronously uploads the frame, borrowing raw pixels while the UI is closed
   and owning writable staging for overlays/packed fallback. Source pixels are
   untouched and are not retained beyond this call. */
int segacd_presentation_present(SegaCDPresentation *presentation,
                                const uint32_t *pixels, int width, int height,
                                int source_pitch_bytes);

#endif
