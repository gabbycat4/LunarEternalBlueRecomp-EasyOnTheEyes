/* Lunar Dec 6: controllers (from WotES gamepad.c). Every controller is opened; the one you
 * last pressed a button on (or pushed the stick of) plays. PlayStation 3 pads without an SDL
 * mapping get one built from their layout; gamecontrollerdb.txt next to the game is loaded.
 * Every joystick is logged ("[gamepad] ...") at start and when plugged in. */
#ifndef LUNAR_PAD_H
#define LUNAR_PAD_H
#include <SDL2/SDL.h>
void lunar_pad_pre_init(void);                 /* before SDL_Init (LUNAR_PS3_HIDAPI=1) */
void lunar_pad_init(void);                     /* after SDL_Init: mappings, log, open all */
void lunar_pad_event(const SDL_Event *event);  /* every event (plug in/out, last pressed) */
SDL_GameController *lunar_pad_active(void);    /* the pad that plays, or NULL */
void lunar_pad_close_all(void);
#endif
