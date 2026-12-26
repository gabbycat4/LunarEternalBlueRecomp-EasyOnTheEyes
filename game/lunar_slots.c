/* lunar_slots.c: save-state slot files (Step 3). See lunar_slots.h. */
#include "lunar_slots.h"
#include "lunar_state.h"
#include "backup.h"              /* segacd_atomic_file_store: temp file, flush, rename */
#include <SDL2/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "lunar_compat.h"
#include <sys/types.h>

enum { MAX_STATE_BYTES = 64 * 1024 * 1024 };
static char s_dir[4096];
static int s_ready;

/* One background write at a time. The worker owns only its captured blob. */
static struct {
    SDL_Thread *thread;
    SDL_atomic_t done;
    int ok, slot;
    uint8_t *blob; size_t bytes;
    char path[4200];
} w;
static char s_note[160]; static int s_note_code;   /* finished write not yet reported */

static int slot_path(int slot, char *out, size_t n)
{
    if (!s_ready || slot < 1 || slot > LUNAR_SLOT_UNDO) return 0;
    int k = slot == LUNAR_SLOT_UNDO ? snprintf(out, n, "%s/lunar_state_undo.bin", s_dir)
                                    : snprintf(out, n, "%s/lunar_state_%d.bin", s_dir, slot);
    return k > 0 && (size_t)k < n;
}

int lunar_slots_init(const char *backup_path)
{
    s_ready = 0;
    if (!backup_path) return 0;
    const char *slash = strrchr(backup_path, '/');
#ifdef _WIN32
    const char *bs = strrchr(backup_path, '\\');   /* Windows paths use backslashes */
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    int k = slash ? snprintf(s_dir, sizeof s_dir, "%.*s/states", (int)(slash - backup_path), backup_path)
                  : snprintf(s_dir, sizeof s_dir, "states");
    if (k <= 0 || (size_t)k >= sizeof s_dir - 32) return 0;
    s_ready = 1;
    return 1;
}
const char *lunar_slots_dir(void) { return s_ready ? s_dir : ""; }

int lunar_slots_exists(int slot)
{
    char p[4200]; struct stat sb;
    return slot_path(slot, p, sizeof p) && stat(p, &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size > 0;
}

void lunar_slots_label(int slot, char *out, size_t n)
{
    char p[4200], name[16], when[32] = "empty"; struct stat sb;
    if (slot == LUNAR_SLOT_UNDO) snprintf(name, sizeof name, "undo");
    else snprintf(name, sizeof name, "%d", slot);
    if (slot_path(slot, p, sizeof p) && stat(p, &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size > 0) {
        uint8_t head[LUNAR_STATE_HEAD]; size_t got = 0;      /* the time in the state; else the file's own */
        FILE *f = fopen(p, "rb");
        if (f) { got = fread(head, 1, sizeof head, f); fclose(f); }
        int64_t at = lunar_state_saved_at(head, got);
        time_t t = at > 0 ? (time_t)at : sb.st_mtime;
        const struct tm *tm = localtime(&t);
        if (!tm || !strftime(when, sizeof when, "%b %d %H:%M", tm)) snprintf(when, sizeof when, "saved");
    }
    snprintf(out, n, "%s  %s", name, when);
}
static unsigned s_revision;
unsigned lunar_slots_revision(void) { return s_revision; }

void lunar_slots_message(LunarSlotResult r, int slot, int saving, char *out, size_t n)
{
    if (slot == LUNAR_SLOT_UNDO) {
        snprintf(out, n, "%s", r == LUNAR_SLOT_OK ? "Undone: back to before the load" :
                 r == LUNAR_SLOT_EMPTY ? "Nothing to undo yet" :
                 r == LUNAR_SLOT_FOREIGN ? "Undo was made by another version" :
                 r == LUNAR_SLOT_DAMAGED ? "The undo state is damaged" :
                 r == LUNAR_SLOT_BUSY ? "Not now, try again" :
                 saving ? "Could not keep the undo state" : "Could not load the undo state");
        return;
    }
    switch (r) {
    case LUNAR_SLOT_OK:      snprintf(out, n, saving ? "State %d saved" : "State %d loaded", slot); break;
    case LUNAR_SLOT_SAVING:  snprintf(out, n, "Saving state %d...", slot); break;
    case LUNAR_SLOT_EMPTY:   snprintf(out, n, "Slot %d is empty", slot); break;
    case LUNAR_SLOT_FOREIGN: snprintf(out, n, "State %d was made by another version", slot); break;
    case LUNAR_SLOT_DAMAGED: snprintf(out, n, "State %d is damaged", slot); break;
    case LUNAR_SLOT_BUSY:    snprintf(out, n, "Not now, try again"); break;
    default:               snprintf(out, n, saving ? "Could not save state %d" : "Could not load state %d", slot); break;
    }
}

static int writer(void *unused)
{
    (void)unused;
    w.ok = segacd_atomic_file_store(w.path, w.blob, w.bytes) != 0;
    SDL_AtomicSet(&w.done, 1);
    return 0;
}

/* Join the finished (or still running, wait = 1) write and keep its message. */
static void collect(int wait)
{
    if (!w.thread) return;
    if (!wait && !SDL_AtomicGet(&w.done)) return;
    SDL_WaitThread(w.thread, NULL);
    w.thread = NULL;
    free(w.blob); w.blob = NULL;
    ++s_revision;
    if (!(w.ok && w.slot == LUNAR_SLOT_UNDO)) {      /* the undo file is written silently */
        lunar_slots_message(w.ok ? LUNAR_SLOT_OK : LUNAR_SLOT_FAILED, w.slot, 1, s_note, sizeof s_note);
        s_note_code = w.ok ? 1 : -1;
    }
    if (!w.ok) fprintf(stderr, "[LUNAR-SLOTS] write failed: %s\n", w.path);
}

int lunar_slots_poll(char *out, size_t n)
{
    collect(0);
    if (!s_note_code) return 0;
    snprintf(out, n, "%s", s_note);
    int code = s_note_code; s_note_code = 0;
    return code;
}

void lunar_slots_shutdown(void) { collect(1); }

/* Hand a captured state (malloc'd, taken over here) to the background writer. */
static LunarSlotResult store_blob(int slot, uint8_t *blob, size_t bytes)
{
    collect(1);                                    /* one write at a time */
    if (!slot_path(slot, w.path, sizeof w.path)) { free(blob); return LUNAR_SLOT_FAILED; }
    w.blob = blob; w.bytes = bytes; w.slot = slot; w.ok = 0;
    SDL_AtomicSet(&w.done, 0);
    w.thread = SDL_CreateThread(writer, "lunar-state-write", NULL);
    if (!w.thread) { writer(NULL); free(w.blob); w.blob = NULL; ++s_revision;   /* no thread: write now */
        return w.ok ? LUNAR_SLOT_OK : LUNAR_SLOT_FAILED; }
    return LUNAR_SLOT_SAVING;
}

LunarSlotResult lunar_slots_save(const SegaCDMachine *m, int slot)
{
    if (!s_ready || slot < 1 || slot > LUNAR_SLOTS) return LUNAR_SLOT_FAILED;   /* "undo" is made by itself */
    if (lunar_mkdir(s_dir, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "[LUNAR-SLOTS] cannot create %s: %s\n", s_dir, strerror(errno));
        return LUNAR_SLOT_FAILED;
    }
    uint8_t *blob = NULL; size_t bytes = 0;
    LunarStateResult r = lunar_state_capture(m, &blob, &bytes);
    if (r == LUNAR_STATE_BUSY) return LUNAR_SLOT_BUSY;
    if (r != LUNAR_STATE_OK) return LUNAR_SLOT_FAILED;
    return store_blob(slot, blob, bytes);
}

/* Whole file into memory. EMPTY when missing. */
static LunarSlotResult read_slot(int slot, uint8_t **out, size_t *bytes)
{
    char path[4200];
    *out = NULL; *bytes = 0;
    if (!slot_path(slot, path, sizeof path)) return LUNAR_SLOT_FAILED;
    FILE *f = fopen(path, "rb");
    if (!f) return errno == ENOENT ? LUNAR_SLOT_EMPTY : LUNAR_SLOT_FAILED;
    LunarSlotResult res = LUNAR_SLOT_FAILED;
    long size = -1;
    if (!fseek(f, 0, SEEK_END)) size = ftell(f);
    if (size == 0) res = LUNAR_SLOT_EMPTY;
    else if (size < 0 || size > MAX_STATE_BYTES || fseek(f, 0, SEEK_SET)) res = size > 0 ? LUNAR_SLOT_DAMAGED : LUNAR_SLOT_FAILED;
    else {
        uint8_t *b = (uint8_t *)malloc((size_t)size);
        if (b && fread(b, 1, (size_t)size, f) == (size_t)size) { *out = b; *bytes = (size_t)size; res = LUNAR_SLOT_OK; }
        else free(b);
    }
    fclose(f);
    return res;
}

LunarSlotResult lunar_slots_load(SegaCDMachine *m, int slot)
{
    if (w.thread && w.slot == slot) collect(1);   /* never read a slot while it is being written */
    uint8_t *blob = NULL; size_t bytes = 0;
    LunarSlotResult res = read_slot(slot, &blob, &bytes);
    if (res != LUNAR_SLOT_OK) return res;
    /* Undo: the chosen state is already in memory, so "undo" can be loaded and replaced at once.
     * The game as it is now goes to the undo file only after the load has worked. */
    uint8_t *now = NULL; size_t now_bytes = 0;
    LunarStateResult r = lunar_state_capture(m, &now, &now_bytes);
    if (r == LUNAR_STATE_OK) {
        r = lunar_state_restore(m, blob, bytes);
        if (r == LUNAR_STATE_ERROR) (void)lunar_state_restore(m, now, now_bytes);   /* never stay half loaded */
    }
    free(blob);
    if (r != LUNAR_STATE_OK) free(now);
    switch (r) {
    case LUNAR_STATE_OK:
        if (store_blob(LUNAR_SLOT_UNDO, now, now_bytes) == LUNAR_SLOT_FAILED)
            fprintf(stderr, "[LUNAR-SLOTS] the undo state could not be written\n");
        return LUNAR_SLOT_OK;
    case LUNAR_STATE_FOREIGN: return LUNAR_SLOT_FOREIGN;
    case LUNAR_STATE_DAMAGED: return LUNAR_SLOT_DAMAGED;
    case LUNAR_STATE_BUSY:    return LUNAR_SLOT_BUSY;
    default:                return LUNAR_SLOT_FAILED;
    }
}

/* Same machine? The headers may differ: they hold the time of saving. */
static int same_contents(const uint8_t *a, size_t an, const uint8_t *b, size_t bn, size_t *at)
{
    size_t x = 0, y = 0, i = 0;
    a = a ? lunar_state_contents(a, an, &x) : NULL; b = b ? lunar_state_contents(b, bn, &y) : NULL;
    if (a && b) while (i < x && i < y && a[i] == b[i]) ++i;
    if (at) *at = i;
    return a && b && x == y && i == x;
}

/* ---- restart test ---------------------------------------------------------- */
typedef struct { char magic[8]; uint64_t at, span; uint32_t sections, reserved; } RecHeader;
static const char k_rec_magic[8] = "LUNRT01";
typedef uint64_t RecRow[LUNAR_STATE_TEST_SECTIONS];
static struct {
    int mode, slot, phase, failed, printed;        /* mode 1 save, 2 load; phase 0 before, 1 running */
    uint64_t at, span, diff_frames, first_diff, sect_diff[LUNAR_STATE_TEST_SECTIONS];
    char rec[4096];
    RecRow *rows;
} t;

/* ---- undo test: 1 = running through its steps (see lunar_slots.h) */
static uint8_t *undo_file(int slot, size_t *n)      /* a slot's bytes once its write is finished */
{
    uint8_t *b = NULL;
    collect(1);
    return read_slot(slot, &b, n) == LUNAR_SLOT_OK ? b : NULL;
}
static int undo_check(const char *what, const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    int ok = same_contents(a, an, b, bn, NULL);
    fprintf(stderr, "[LUNAR-SLOTS]   %s: %s\n", what, ok ? "ok" : "DIFFERS");
    return ok;
}
static int test_undo_frame(SegaCDMachine *m)
{
    if (m->frames == t.at) return lunar_slots_save(m, t.slot) == LUNAR_SLOT_SAVING ? 0 : -1;
    if (m->frames != t.at + t.span) return 0;
    static uint8_t bram[SEGACD_BACKUP_BYTES];
    size_t an = 0, bn = 0, n = 0; uint8_t *a = undo_file(t.slot, &an), *b = NULL, *x; int ok = 1;
    int spare = t.slot == LUNAR_SLOTS ? 1 : t.slot + 1; char path[4200];
    m->devices.backup[SEGACD_BACKUP_BYTES - 1] ^= 0x5A;     /* an in-game save made after the state */
    memcpy(bram, m->devices.backup, sizeof bram);
    if (!a || lunar_state_capture(m, &b, &bn) != LUNAR_STATE_OK) return -1;
    #define NOW(what, p, pn) do { x = NULL; ok &= lunar_state_capture(m, &x, &n) == LUNAR_STATE_OK && undo_check(what, x, n, p, pn); free(x); } while (0)
    #define UNDOFILE(what, p, pn) do { x = undo_file(LUNAR_SLOT_UNDO, &n); ok &= undo_check(what, x, n, p, pn); free(x); } while (0)
    ok &= lunar_slots_load(m, LUNAR_SLOT_UNDO) == LUNAR_SLOT_EMPTY; NOW("empty undo changes nothing", b, bn);
    ok &= slot_path(spare, path, sizeof path);
    a[an - 1] ^= 1; ok &= segacd_atomic_file_store(path, a, an) != 0; a[an - 1] ^= 1;
    ok &= lunar_slots_load(m, spare) == LUNAR_SLOT_DAMAGED; NOW("damaged state changes nothing", b, bn);
    ok &= !lunar_slots_exists(LUNAR_SLOT_UNDO);
    ok &= lunar_slots_load(m, t.slot) == LUNAR_SLOT_OK; NOW("load", a, an); UNDOFILE("undo file = before the load", b, bn);
    ok &= lunar_slots_load(m, LUNAR_SLOT_UNDO) == LUNAR_SLOT_OK; NOW("undo", b, bn); UNDOFILE("undo file = the undone load", a, an);
    ok &= lunar_slots_load(m, LUNAR_SLOT_UNDO) == LUNAR_SLOT_OK; NOW("undo again", a, an); UNDOFILE("undo file swapped back", b, bn);
    ok &= lunar_slots_save(m, LUNAR_SLOT_UNDO) == LUNAR_SLOT_FAILED;
    ok &= !memcmp(bram, m->devices.backup, sizeof bram);
    fprintf(stderr, "[LUNAR-SLOTS]   in-game saves untouched: %s\n", memcmp(bram, m->devices.backup, sizeof bram) ? "DIFFERS" : "ok");
    x = undo_file(t.slot, &n); ok &= undo_check("the slot itself untouched", x, n, a, an); free(x);
    #undef NOW
    #undef UNDOFILE
    for (int s = 1; s <= LUNAR_SLOT_UNDO; ++s) { char l[64]; lunar_slots_label(s, l, sizeof l); fprintf(stderr, "[LUNAR-SLOTS]   label: %s\n", l); }
    free(a); free(b);
    fprintf(stderr, "[LUNAR-SLOTS] undo test (frames %llu and %llu): %s\n", (unsigned long long)t.at,
            (unsigned long long)(t.at + t.span), ok ? "PASS" : "FAIL");
    return ok ? 1 : -1;
}

int lunar_slots_test_init(int headless)
{
    const char *u = getenv("LUNAR_STATE_UNDO_TEST");
    if (u && *u) {
        unsigned long long x = 0, d = 0; int s = 0;
        if (!headless || !s_ready || sscanf(u, "%llu:%llu:%d", &x, &d, &s) != 3 || !x || !d || s < 1 || s > LUNAR_SLOTS) {
            fprintf(stderr, "[LUNAR-SLOTS] LUNAR_STATE_UNDO_TEST must be X:span:slot, with --headless\n"); return -1;
        }
        t.mode = 3; t.at = x; t.span = d; t.slot = s;
        return 1;
    }
    const char *e = getenv("LUNAR_STATE_RESTART_TEST");
    if (!e || !*e) return 0;
    unsigned long long at = 0, span = 0; int slot = 0, used = 0;
    if (sscanf(e, "save:%llu:%llu:%d:%n", &at, &span, &slot, &used) == 3 && used && e[used]) {
        t.mode = 1; t.at = at; t.span = span;
    } else if (sscanf(e, "load:%d:%n", &slot, &used) == 1 && used && e[used]) {
        t.mode = 2;
    } else goto bad;
    if (slot < 1 || slot > LUNAR_SLOTS || (t.mode == 1 && (!at || !span))) goto bad;
    snprintf(t.rec, sizeof t.rec, "%s", e + used);
    t.slot = slot;
    if (!headless) { fprintf(stderr, "[LUNAR-SLOTS] LUNAR_STATE_RESTART_TEST needs --headless\n"); return -1; }
    if (!s_ready) { fprintf(stderr, "[LUNAR-SLOTS] no states folder\n"); return -1; }
    if (t.mode == 1) {
        t.rows = (RecRow *)calloc((size_t)t.span, sizeof *t.rows);
        if (!t.rows) return -1;
    }
    lunar_state_test_tap_install();
    fprintf(stderr, "[LUNAR-SLOTS] restart test: %s slot %d (%s)\n", t.mode == 1 ? "save" : "load", slot, s_dir);
    return 1;
bad:
    fprintf(stderr, "[LUNAR-SLOTS] LUNAR_STATE_RESTART_TEST must be save:X:span:slot:file or load:slot:file\n");
    return -1;
}

static int test_save_frame(SegaCDMachine *m)
{
    if (!t.phase) {
        if (m->frames != t.at) { lunar_state_test_tap_reset(); return 0; }
        LunarSlotResult r = lunar_slots_save(m, t.slot);
        if (r != LUNAR_SLOT_SAVING && r != LUNAR_SLOT_OK) {
            char msg[160]; lunar_slots_message(r, t.slot, 1, msg, sizeof msg);
            fprintf(stderr, "[LUNAR-SLOTS] save at frame %llu: %s\n", (unsigned long long)t.at, msg); return -1;
        }
        lunar_state_test_tap_reset();
        t.phase = 1;
        return 0;
    }
    uint64_t k = m->frames - t.at;
    if (k < 1 || k > t.span) return -1;
    lunar_state_test_record(m, t.rows[k - 1]);
    if (k < t.span) return 0;
    lunar_slots_shutdown();
    char msg[160];
    if (lunar_slots_poll(msg, sizeof msg)) fprintf(stderr, "[LUNAR-SLOTS] %s\n", msg);
    if (!lunar_slots_exists(t.slot)) { fprintf(stderr, "[LUNAR-SLOTS] slot file missing after the save\n"); return -1; }
    FILE *f = fopen(t.rec, "wb");
    RecHeader h; memset(&h, 0, sizeof h);
    memcpy(h.magic, k_rec_magic, 8); h.at = t.at; h.span = t.span; h.sections = LUNAR_STATE_TEST_SECTIONS;
    int ok = f && fwrite(&h, sizeof h, 1, f) == 1 && fwrite(t.rows, sizeof *t.rows, (size_t)t.span, f) == (size_t)t.span;
    if (f && fclose(f)) ok = 0;
    if (!ok) { fprintf(stderr, "[LUNAR-SLOTS] cannot write %s\n", t.rec); return -1; }
    fprintf(stderr, "[LUNAR-SLOTS] saved slot %d at frame %llu, recorded %llu frames\n",
            t.slot, (unsigned long long)t.at, (unsigned long long)t.span);
    return 1;
}

static int test_load_start(SegaCDMachine *m)
{
    FILE *f = fopen(t.rec, "rb");
    RecHeader h;
    if (!f || fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, k_rec_magic, 8) ||
        h.sections != LUNAR_STATE_TEST_SECTIONS || !h.span || h.span > 1000000) {
        if (f) fclose(f);
        fprintf(stderr, "[LUNAR-SLOTS] cannot read %s (run the save half first)\n", t.rec); return -1;
    }
    t.at = h.at; t.span = h.span;
    t.rows = (RecRow *)calloc((size_t)t.span, sizeof *t.rows);
    int ok = t.rows && fread(t.rows, sizeof *t.rows, (size_t)t.span, f) == (size_t)t.span;
    fclose(f);
    if (!ok) { fprintf(stderr, "[LUNAR-SLOTS] %s is short\n", t.rec); return -1; }
    uint64_t before = m->frames;
    LunarSlotResult r = lunar_slots_load(m, t.slot);
    char msg[160]; lunar_slots_message(r, t.slot, 0, msg, sizeof msg);
    fprintf(stderr, "[LUNAR-SLOTS] frame %llu: %s\n", (unsigned long long)before, msg);
    if (r != LUNAR_SLOT_OK) return -1;
    if (m->frames != t.at) { fprintf(stderr, "[LUNAR-SLOTS] loaded frame %llu, expected %llu\n",
                                     (unsigned long long)m->frames, (unsigned long long)t.at); return -1; }
    /* after a restart every host pointer differs: a capture right after the load
     * must still give exactly the bytes of the file */
    uint8_t *file = NULL, *again = NULL; size_t file_n = 0, again_n = 0;
    if (read_slot(t.slot, &file, &file_n) != LUNAR_SLOT_OK || lunar_state_capture(m, &again, &again_n) != LUNAR_STATE_OK) {
        free(file); free(again); fprintf(stderr, "[LUNAR-SLOTS] re-capture failed\n"); return -1;
    }
    size_t i = 0;
    if (!same_contents(file, file_n, again, again_n, &i)) {
        fprintf(stderr, "[LUNAR-SLOTS]   capture after the load DIFFERS from the file at byte %zu\n", i);
        t.failed = 1;
    } else fprintf(stderr, "[LUNAR-SLOTS]   capture after the load identical to the file (%zu bytes)\n", file_n);
    free(file); free(again);
    lunar_state_test_tap_reset();
    t.phase = 1;
    return 0;
}

static int test_load_frame(SegaCDMachine *m)
{
    if (!t.phase) return test_load_start(m);
    uint64_t k = m->frames - t.at;
    if (k < 1 || k > t.span) return -1;
    RecRow now; lunar_state_test_record(m, now);
    if (memcmp(now, t.rows[k - 1], sizeof now)) {
        ++t.diff_frames; if (!t.first_diff) t.first_diff = m->frames;
        char list[512]; size_t n = 0; list[0] = 0;
        for (unsigned s = 0; s < LUNAR_STATE_TEST_SECTIONS; ++s) if (now[s] != t.rows[k - 1][s]) {
            ++t.sect_diff[s];
            int q = snprintf(list + n, sizeof list - n, " %s", lunar_state_test_section(s));
            if (q > 0 && (size_t)q < sizeof list - n) n += (size_t)q;
        }
        if (t.printed < 8) { fprintf(stderr, "[LUNAR-SLOTS]   frame %llu differs:%s\n", (unsigned long long)m->frames, list); ++t.printed; }
    }
    if (k < t.span) return 0;
    if (t.diff_frames) {
        t.failed = 1;
        char list[512]; size_t n = 0; list[0] = 0;
        for (unsigned s = 0; s < LUNAR_STATE_TEST_SECTIONS; ++s) if (t.sect_diff[s]) {
            int q = snprintf(list + n, sizeof list - n, " %s=%llu", lunar_state_test_section(s), (unsigned long long)t.sect_diff[s]);
            if (q > 0 && (size_t)q < sizeof list - n) n += (size_t)q;
        }
        fprintf(stderr, "[LUNAR-SLOTS] restart replay (frame %llu, %llu frames): FAIL, %llu frames differ, first %llu;%s\n",
                (unsigned long long)t.at, (unsigned long long)t.span, (unsigned long long)t.diff_frames,
                (unsigned long long)t.first_diff, list);
    } else
        fprintf(stderr, "[LUNAR-SLOTS] restart replay (frame %llu, %llu frames): %s\n",
                (unsigned long long)t.at, (unsigned long long)t.span, t.failed ? "frames PASS, capture FAIL" : "PASS");
    return t.failed ? -1 : 1;
}

int lunar_slots_test_frame(SegaCDMachine *m)
{
    if (t.mode == 1) return test_save_frame(m);
    if (t.mode == 2) return test_load_frame(m);
    if (t.mode == 3) return test_undo_frame(m);
    return 0;
}
