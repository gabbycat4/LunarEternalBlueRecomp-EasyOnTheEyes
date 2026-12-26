/* Lunar save-state slots 1..9 (Step 3): files states/lunar_state_N.bin in the folder
 * of the backup-RAM file (dev build: the runtime folder; AppImage: userdata/).
 * Save = capture at the safe point, then a worker thread writes a temporary
 * file and replaces the slot (segacd_atomic_file_store); "saved" is reported
 * only after the replace. Load = read, check header/version/CRC, restore at
 * the safe point; a foreign or damaged file changes nothing.
 * Main thread only; call save/load at the safe point (after finish_frame). */
#ifndef LUNAR_SLOTS_H
#define LUNAR_SLOTS_H
#include <stddef.h>
#include "machine.h"

/* Slot 10 = "undo" (Dec 26): states/lunar_state_undo.bin, the game as it was just before
 * the last successful load. Written by lunar_slots_load itself, never by Save State.
 * Loading it swaps the two, so a second undo takes the first one back. */
enum { LUNAR_SLOTS = 9, LUNAR_SLOT_UNDO = LUNAR_SLOTS + 1 };
typedef enum {
    LUNAR_SLOT_OK = 0,      /* loaded (load) */
    LUNAR_SLOT_SAVING,      /* captured; the write finishes later (lunar_slots_poll) */
    LUNAR_SLOT_EMPTY,
    LUNAR_SLOT_FOREIGN,     /* made by another version */
    LUNAR_SLOT_DAMAGED,
    LUNAR_SLOT_BUSY,        /* not at a frame boundary */
    LUNAR_SLOT_FAILED       /* no memory, cannot create the folder, read/write error */
} LunarSlotResult;

/* backup_path = the lunar.brm path the game uses. Returns 0 if the path is unusable. */
int  lunar_slots_init(const char *backup_path);
const char *lunar_slots_dir(void);
int  lunar_slots_exists(int slot);
/* Text for the menu row: "3  Dec 18 05:57", "3  empty", "undo  Dec 18 06:10" (the time saved in the
 * state; the file's own time for states from before Dec 26 2026). */
void lunar_slots_label(int slot, char *out, size_t n);
/* Goes up whenever a write has finished: the labels must be made again. */
unsigned lunar_slots_revision(void);
LunarSlotResult lunar_slots_save(const SegaCDMachine *m, int slot);
LunarSlotResult lunar_slots_load(SegaCDMachine *m, int slot);
/* Short message for a result ("State 3 saved", "Slot 3 is empty", ...). */
void lunar_slots_message(LunarSlotResult r, int slot, int saving, char *out, size_t n);
/* Each frame (main thread): when a background write has finished, writes its
 * message to out and returns 1 (ok) or -1 (failed); 0 = nothing new. */
int  lunar_slots_poll(char *out, size_t n);
/* Waits for a write in progress (call before exit). */
void lunar_slots_shutdown(void);

/* Restart test (headless), two launches with the same scripted pads:
 *   LUNAR_STATE_RESTART_TEST=save:X:span:slot:recfile  save slot at frame X, record
 *       span frames into recfile, quit
 *   LUNAR_STATE_RESTART_TEST=load:slot:recfile  load the slot at the first frame,
 *       check that a capture right after the load equals the file, then replay
 *       and compare every frame with recfile.
 * init: 0 off, 1 on, -1 bad setting. frame: 0 keep running, 1 done/PASS, -1 FAIL. */
/*   LUNAR_STATE_UNDO_TEST=X:span:slot  (one launch) save at frame X, play span frames, load,
 *       undo, undo again; every step must give exactly the expected bytes, a damaged or
 *       empty slot must change nothing, and the in-game saves must never move. */
int  lunar_slots_test_init(int headless);
int  lunar_slots_test_frame(SegaCDMachine *m);
#endif
