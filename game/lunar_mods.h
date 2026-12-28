/* Lunar gameplay mods (Easy on the Eyes). Applied between frames, never inside one. */
#ifndef LUNAR_MODS_H
#define LUNAR_MODS_H
#include <stdint.h>
void lunar_mods_init(void);
void lunar_mods_set_calm_dash(int on);       /* unused in Lunar */
void lunar_mods_set_encounters(int level);   /* random battles: 0 Normal, 1 Half, 2 Quarter, 3 Eighth */
/* between frames, while no CPU runs: word = Sub Word RAM bytes (machine.devices.word) */
void lunar_mods_frame(uint8_t *word, unsigned word_bytes, int in_battle);
/* world map dash: prg = Sub PRG RAM bytes, held = B button (pad Cross / keyboard X) */
void lunar_mods_dash_frame(uint8_t *prg, unsigned prg_bytes, uint8_t *word, unsigned word_bytes, int held, int in_battle);
void lunar_mods_set_dash(int on);
/* busy areas (Dec 27): before each frame; pad = the buttons of this frame */
void lunar_mods_busy_frame(const uint8_t *prg, unsigned prg_bytes, unsigned pad, int in_battle);
void lunar_mods_set_busy(int on);
/* quick taps while walking (Dec 28): the buttons the game gets for this frame */
unsigned lunar_mods_tap(unsigned pad, int in_battle);
/* calm healing statues (Dec 28): before each frame, while no CPU runs */
void lunar_mods_statue_frame(uint8_t *prg, unsigned prg_bytes, const uint8_t *word, unsigned word_bytes, int in_battle);
void lunar_mods_set_statue(int on);
void lunar_mods_statue_look(void);           /* memory was replaced (state load): look for the event at once */
void lunar_mods_reset(void);                 /* after a save-state load */
void lunar_mods_report(void);                /* one summary line at exit */
#endif
