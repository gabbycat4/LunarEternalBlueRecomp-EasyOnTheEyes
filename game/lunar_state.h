/* Lunar save states (they load in later builds too; the rule is at LUNAR_STATE_FORMAT). Snapshot of the whole native machine at a
 * frame boundary: both 68000s, Z80, VDP, Genesis bus, Sega CD devices (PRG/Word
 * RAM, gate array, CDC/CDD/disc position, PCM, timers), Main work RAM, FM + PSG.
 * Not included: backup RAM (decision 1: a load never rolls back in-game saves),
 * the BIOS (constant; never stored in a state), host pointers and caches.
 * Also the CD audio pipeline (deferred chip writes, the held lookahead frame,
 * the CD mixer; engine patch patches/segacdrecomp-savestate.patch).
 * Call capture/restore only between frames (game worker joined, no CPU busy),
 * after segacd_native_audio_finish_frame for that frame. */
#ifndef LUNAR_STATE_H
#define LUNAR_STATE_H
#include <stddef.h>
#include <stdint.h>
#include "machine.h"
#include "audio_native.h"

typedef enum {
    LUNAR_STATE_OK = 0,
    LUNAR_STATE_BUSY,        /* not at a frame boundary */
    LUNAR_STATE_NO_MEMORY,
    LUNAR_STATE_FOREIGN,     /* another format or layout */
    LUNAR_STATE_DAMAGED,     /* wrong size / checksum */
    LUNAR_STATE_ERROR        /* chip save/load failed */
} LunarStateResult;

/* The pipeline whose state goes with the machine (NULL = none). */
void lunar_state_set_audio(SegaCDNativeAudio *audio);
/* *blob = malloc'd state (free() it), *bytes = its size. */
LunarStateResult lunar_state_capture(const SegaCDMachine *m, uint8_t **blob, size_t *bytes);
/* Checks header, format, layout and CRC first: on any error nothing changes.
 * Keeps the live backup RAM. Tells lunar_video about the cut. */
LunarStateResult lunar_state_restore(SegaCDMachine *m, const uint8_t *blob, size_t bytes);
/* When it was saved (Unix time), 0 if unknown (states from before Dec 26 2026). The first
 * LUNAR_STATE_HEAD bytes of the file are enough. */
enum { LUNAR_STATE_HEAD = 512 };
int64_t lunar_state_saved_at(const uint8_t *head, size_t bytes);
/* The stored machine without the header (two captures of the same moment are equal here). */
const uint8_t *lunar_state_contents(const uint8_t *blob, size_t bytes, size_t *n);
const char *lunar_state_message(LunarStateResult r);

/* Test helpers (lunar_slots.c restart test): per-frame section hashes, and the
 * audio output tap (hash of each frame's finished sound). */
enum { LUNAR_STATE_TEST_SECTIONS = 17 };
void lunar_state_test_record(const SegaCDMachine *m, uint64_t h[LUNAR_STATE_TEST_SECTIONS]);
const char *lunar_state_test_section(unsigned i);
void lunar_state_test_tap_install(void);
void lunar_state_test_tap_reset(void);

/* Self-test (headless): LUNAR_STATE_SELFTEST="X:span[,X2:span2...]".
 * At frame X: capture; record span frames; restore; replay the same scripted
 * pads; compare every frame section by section; print PASS or the differences.
 * init: 0 = off, 1 = on, -1 = bad setting (message printed).
 * frame: call after each completed frame at the safe point; returns 0 = keep
 * running, 1 = all points done and passed, -1 = done with a failure. */
int lunar_state_selftest_init(int headless, uint64_t frame_limit);
int lunar_state_selftest_frame(SegaCDMachine *m);
#endif
