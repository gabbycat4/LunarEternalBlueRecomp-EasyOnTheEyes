/* lunar_state.c: Vay save states, Step 1 (in-memory snapshot + self-test).
 *
 * The machine is copied whole (SegaCDMachine has every device, both 68000
 * contexts, the Z80, the VDP and the Genesis bus). Host pointers and derived
 * caches are listed ONCE in host_fields(): a capture zeroes them in the copy
 * (the blob holds no pointers, BIOS or backup RAM), a restore puts the live
 * values back (ASLR: pointers differ between launches). The static asserts
 * below fail when the engine structs change size: then re-check host_fields()
 * against runner/cd/machine.h, segacd_coordinator.h, z80_native.h,
 * video/genesis_vdp.h and video/genesis_bus.h.
 *
 * States load in later builds too (Dec 26 2026): the header carries a format number and the
 * layout of everything that is stored, not the program's own fingerprint. That works because
 * a state holds only the console: both 68000s and the Z80 are registers with a program
 * counter, and nothing stored points into the program.
 */
#define _GNU_SOURCE
#include "lunar_state.h"
#include "lunar_video.h"
#include "cdd.h"
#include "lunar_mods.h"
#include "audio.h"
#include "audio/ym2612.h"
#include "audio/sn76489.h"
#include "audio_mix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL2/SDL.h>
#include "lunar_compat.h"

extern uint8_t g_ram[0x10000];
extern unsigned long g_snd_frame;
extern unsigned g_snd_pcz;
extern uint32_t g_audio_cycle_counter, g_68k_stamp_rebase;

/* THE RULE: raise this number whenever a stored field MEANS something else than before
 * (engine update, patches/, globals below), even when no size or place changes. The layout
 * numbers catch moved fields by themselves; a changed meaning only you can catch. A wrong
 * "same" lets an old state load and go wrong; a wrong "new" only refuses old states. */
enum { LUNAR_STATE_FORMAT = 1 };

/* Pinned engine layout (segacdrecomp @73c9508, x86_64). See the comment above. */
_Static_assert(sizeof(SegaCDMachine) == 1650040, "SegaCDMachine changed: re-check host_fields()");
_Static_assert(sizeof(SegaCD) == 1014536, "SegaCD changed: re-check host_fields()");
_Static_assert(sizeof(SegaCDCoordinator) == 53280, "SegaCDCoordinator changed: re-check host_fields()");
_Static_assert(sizeof(SegaCDZ80) == 144, "SegaCDZ80 changed: re-check host_fields()");
_Static_assert(sizeof(GenesisBus) == 24672, "GenesisBus changed: re-check host_fields()");
_Static_assert(sizeof(GVDP) == 65824, "GVDP changed: re-check host_fields()");
_Static_assert(sizeof(M68kStepContext) == 288, "M68kStepContext changed: re-check host_fields()");

/* ---- host fields --------------------------------------------------------- */
/* src == NULL: zero them (capture). src = live machine: copy them (restore). */
#define HOSTF(f) do { if (src) memcpy(&dst->f, &src->f, sizeof dst->f); \
                      else memset(&dst->f, 0, sizeof dst->f); } while (0)
static void host_fields(SegaCDMachine *dst, const SegaCDMachine *src)
{
    /* devices: constant BIOS; backup RAM stays live (decision 1) */
    HOSTF(devices.bios); HOSTF(devices.backup);
    /* VDP / bus / Z80 host hooks */
    HOSTF(vdp.bus_read); HOSTF(vdp.bus_read_user); HOSTF(vdp.colour_updated); HOSTF(vdp.colour_updated_user);
    HOSTF(bus.vdp);
    HOSTF(z80.coordinator); HOSTF(z80.bus); HOSTF(z80.user); HOSTF(z80.step);
    /* machine-level host state */
    HOSTF(immutable_bios_qualified); HOSTF(audio_write); HOSTF(audio_user);
    /* coordinator: bindings, callbacks, module tables, derived caches, diagnostics of the caches */
    HOSTF(coordinator.devices);
    for (unsigned n = 0; n < 2; ++n) {
        HOSTF(coordinator.cpu[n].bus); HOSTF(coordinator.cpu[n].user); HOSTF(coordinator.cpu[n].fault_escape);
        HOSTF(coordinator.cpu[n].code_span); HOSTF(coordinator.cpu[n].data_region);
        HOSTF(coordinator.cpu[n].data_read); HOSTF(coordinator.cpu[n].data_write);
        HOSTF(coordinator.cpu[n].data_active); HOSTF(coordinator.cpu[n].owned_rmw_grants);
    }
    HOSTF(coordinator.binding); HOSTF(coordinator.host_main); HOSTF(coordinator.host_user); HOSTF(coordinator.io);
    HOSTF(coordinator.host_advance); HOSTF(coordinator.host_next_event); HOSTF(coordinator.device_limit);
    HOSTF(coordinator.modules); HOSTF(coordinator.module_count); HOSTF(coordinator.floor_step);
    HOSTF(coordinator.catalog_lookup); HOSTF(coordinator.catalog_index); HOSTF(coordinator.catalog_index_enabled);
    HOSTF(coordinator.code_lease_serial); HOSTF(coordinator.code_reuses_retired);
    HOSTF(coordinator.host_code_span); HOSTF(coordinator.host_data_region); HOSTF(coordinator.data_resolutions);
    HOSTF(coordinator.region_effects); HOSTF(coordinator.region_effect_count);
    HOSTF(coordinator.region_instructions); HOSTF(coordinator.region_runs); HOSTF(coordinator.region_device_advances);
    HOSTF(coordinator.region_event_deadline); HOSTF(coordinator.region_event_valid);
    HOSTF(coordinator.event_intervals_qualified);
    HOSTF(coordinator.register_spans); HOSTF(coordinator.register_span_count); HOSTF(coordinator.register_span_qualified);
    HOSTF(coordinator.span_runs); HOSTF(coordinator.span_instructions);
    HOSTF(coordinator.flow_spans); HOSTF(coordinator.flow_span_count); HOSTF(coordinator.flow_span_qualified);
    HOSTF(coordinator.flow_runs); HOSTF(coordinator.flow_instructions);
    HOSTF(coordinator.media_cancel);
}
#undef HOSTF

static int at_boundary(const SegaCDMachine *m)
{
    const SegaCDCoordinator *c = &m->coordinator;
    return !c->busy[0] && !c->busy[1] && !c->external_active && !m->z80.in_step &&
           !c->cpu[0].fault_escape && !c->cpu[1].fault_escape;
}

/* ---- envelope ------------------------------------------------------------ */
enum { S_MACHINE, S_RAM, S_GLOBALS, S_FM, S_PSG, S_AUDIO, S_COUNT };
enum { LAYOUT_COUNT = 40 };
typedef struct {
    char magic[8];            /* "LUNST02" */
    uint32_t header_bytes, format, sections, size[S_COUNT];
    uint32_t crc;             /* CRC-32 of everything after the header */
    uint64_t frame;           /* machine frame counter at capture */
    int64_t saved_at;         /* Unix time: survives copying the file, unlike its own date */
    uint32_t layout[LAYOUT_COUNT];   /* state_layout(); unused entries 0 */
} LunarStateHeader;
/* Before Dec 26 2026. The same sections with the same contents, but tied to one build by a
 * SHA-256 of the program. The engine and the stored structs never changed while it was in
 * use, so these states are format 1 and still load (sizes, CRC checked as usual). */
typedef struct {
    char magic[8];            /* "LUNST01" */
    uint8_t build[32];
    uint32_t header_bytes, sections, size[S_COUNT];
    uint32_t crc;
    uint64_t frame;
} LunarStateHeader1;
typedef struct {
    uint64_t snd_frame;
    uint32_t snd_pcz, audio_cycle_counter, stamp_rebase, reserved;
} LunarStateGlobals;
_Static_assert(sizeof(LunarStateHeader) <= LUNAR_STATE_HEAD, "LUNAR_STATE_HEAD");
static const char k_magic[8] = "LUNST02", k_magic1[8] = "LUNST01";
_Static_assert(sizeof(LunarStateHeader1) == 88, "old state header");

/* Sizes and places of what is stored: another compiler or engine that moves a field gives
 * other numbers, and the state is refused instead of misread. */
static void state_layout(uint32_t out[LAYOUT_COUNT])
{
    #define AT(f) (uint32_t)offsetof(SegaCDMachine, f)
    const uint32_t v[] = {
        sizeof(SegaCDMachine), sizeof(SegaCD), sizeof(SegaCDCoordinator), sizeof(SegaCDZ80), sizeof(GenesisBus),
        sizeof(GVDP), sizeof(M68kStepContext), sizeof(M68kStepState), sizeof(Z80State), sizeof(LunarStateGlobals),
        AT(devices.drive), AT(devices.cdda), AT(devices.cdc), AT(devices.stamp), AT(devices.dma), AT(devices.prg),
        AT(devices.word), AT(devices.main_control), AT(devices.command), AT(devices.status), AT(devices.sub_cycles),
        AT(coordinator.cpu), AT(coordinator.time), AT(coordinator.reset_generation), AT(coordinator.cdd_submissions),
        AT(z80.state), AT(z80.time), AT(z80.irq_pending), AT(bus.z80_ram), AT(bus.ym_addr), AT(bus.pad),
        AT(vdp.vram), AT(vdp.reg), AT(vdp.scanline), AT(line), AT(pixels), AT(width) };
    #undef AT
    _Static_assert(sizeof v / sizeof v[0] <= LAYOUT_COUNT, "LAYOUT_COUNT");
    memset(out, 0, LAYOUT_COUNT * sizeof out[0]);
    memcpy(out, v, sizeof v);
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    static uint32_t table[256]; static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = 1;
    }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* FM/PSG cores save to a FILE: use memory streams. */
static int chip_save(int (*fn)(FILE *), uint8_t **out, size_t *n)
{
    char *buf = NULL; size_t size = 0;
    FILE *f = open_memstream(&buf, &size);
    if (!f) return 0;
    int ok = fn(f);
    if (fclose(f)) ok = 0;
    if (!ok || !size) { free(buf); return 0; }
    *out = (uint8_t *)buf; *n = size;
    return 1;
}
static int chip_load(int (*fn)(FILE *), const uint8_t *p, size_t n)
{
    FILE *f = fmemopen((void *)p, n, "rb");
    if (!f) return 0;
    int ok = fn(f) && ftell(f) == (long)n;
    fclose(f);
    return ok;
}

static SegaCDMachine s_scratch;    /* 1.6 MB; capture/restore run on one thread */
static SegaCDNativeAudio *s_audio;
void lunar_state_set_audio(SegaCDNativeAudio *audio) { s_audio = audio; }

LunarStateResult lunar_state_capture(const SegaCDMachine *m, uint8_t **blob, size_t *bytes)
{
    *blob = NULL; *bytes = 0;
    if (!m || !at_boundary(m)) return LUNAR_STATE_BUSY;
    LunarStateHeader h; memset(&h, 0, sizeof h);
    uint8_t *fm = NULL, *psg = NULL; size_t fm_n = 0, psg_n = 0;
    if (!chip_save(ym2612_save_state, &fm, &fm_n) || !chip_save(psg_save_state, &psg, &psg_n)) {
        free(fm); free(psg); return LUNAR_STATE_ERROR;
    }
    memcpy(h.magic, k_magic, 8);
    h.header_bytes = sizeof h; h.format = LUNAR_STATE_FORMAT; h.sections = S_COUNT; h.frame = m->frames;
    h.saved_at = (int64_t)time(NULL);
    state_layout(h.layout);
    h.size[S_MACHINE] = sizeof(SegaCDMachine); h.size[S_RAM] = sizeof g_ram;
    h.size[S_GLOBALS] = sizeof(LunarStateGlobals); h.size[S_FM] = (uint32_t)fm_n; h.size[S_PSG] = (uint32_t)psg_n;
    h.size[S_AUDIO] = s_audio ? (uint32_t)segacd_native_audio_save(s_audio, NULL, 0) : 0;
    size_t total = sizeof h;
    for (unsigned s = 0; s < S_COUNT; ++s) total += h.size[s];
    uint8_t *b = (uint8_t *)malloc(total);
    if (!b) { free(fm); free(psg); return LUNAR_STATE_NO_MEMORY; }
    uint8_t *p = b + sizeof h;
    memcpy(&s_scratch, m, sizeof s_scratch);
    host_fields(&s_scratch, NULL);
    memcpy(p, &s_scratch, sizeof s_scratch); p += sizeof s_scratch;
    memcpy(p, g_ram, sizeof g_ram); p += sizeof g_ram;
    LunarStateGlobals g; memset(&g, 0, sizeof g);
    g.snd_frame = g_snd_frame; g.snd_pcz = g_snd_pcz;
    g.audio_cycle_counter = g_audio_cycle_counter; g.stamp_rebase = g_68k_stamp_rebase;
    memcpy(p, &g, sizeof g); p += sizeof g;
    memcpy(p, fm, fm_n); p += fm_n;
    memcpy(p, psg, psg_n); p += psg_n;
    free(fm); free(psg);
    if (h.size[S_AUDIO] && segacd_native_audio_save(s_audio, p, h.size[S_AUDIO]) != h.size[S_AUDIO]) {
        free(b); return LUNAR_STATE_ERROR;
    }
    p += h.size[S_AUDIO];
    h.crc = crc32_of(b + sizeof h, total - sizeof h);
    memcpy(b, &h, sizeof h);
    *blob = b; *bytes = total;
    return LUNAR_STATE_OK;
}

/* Reads either header into *h (h->header_bytes = where the contents start). 0 = not a state. */
static int read_header(const uint8_t *blob, size_t bytes, LunarStateHeader *h)
{
    memset(h, 0, sizeof *h);
    if (blob && bytes >= sizeof *h && !memcmp(blob, k_magic, 8)) { memcpy(h, blob, sizeof *h); return 1; }
    if (blob && bytes >= sizeof(LunarStateHeader1) && !memcmp(blob, k_magic1, 8)) {
        LunarStateHeader1 o; memcpy(&o, blob, sizeof o);
        if (o.header_bytes != sizeof o) return 0;
        memcpy(h->magic, o.magic, 8);
        h->header_bytes = o.header_bytes; h->format = 1; h->sections = o.sections;
        memcpy(h->size, o.size, sizeof h->size); h->crc = o.crc; h->frame = o.frame;
        state_layout(h->layout);      /* not in the old header; its section sizes are compared */
        return 1;
    }
    return 0;
}
static size_t chip_bytes(int (*fn)(FILE *))
{
    uint8_t *b = NULL; size_t n = 0;
    if (!chip_save(fn, &b, &n)) return 0;
    free(b);
    return n;
}

/* Header + format + layout + CRC. Fills *h on success. */
static LunarStateResult check_blob(const uint8_t *blob, size_t bytes, LunarStateHeader *h)
{
    if (blob && bytes >= 8 && !memcmp(blob, "LUNST", 5) && memcmp(blob, k_magic, 8) && memcmp(blob, k_magic1, 8))
        return LUNAR_STATE_FOREIGN;                       /* a later header */
    if (!read_header(blob, bytes, h)) return LUNAR_STATE_DAMAGED;
    uint32_t layout[LAYOUT_COUNT]; state_layout(layout);
    const size_t head = memcmp(h->magic, k_magic, 8) ? sizeof(LunarStateHeader1) : sizeof *h;
    if (h->header_bytes != head || h->format != LUNAR_STATE_FORMAT || h->sections != S_COUNT ||
        memcmp(h->layout, layout, sizeof layout) ||
        h->size[S_MACHINE] != sizeof(SegaCDMachine) || h->size[S_RAM] != sizeof g_ram ||
        h->size[S_GLOBALS] != sizeof(LunarStateGlobals) ||
        h->size[S_FM] != chip_bytes(ym2612_save_state) || h->size[S_PSG] != chip_bytes(psg_save_state))
        return LUNAR_STATE_FOREIGN;
    size_t total = head;
    for (unsigned s = 0; s < S_COUNT; ++s) total += h->size[s];
    if (total != bytes) return LUNAR_STATE_DAMAGED;
    if (crc32_of(blob + head, bytes - head) != h->crc) return LUNAR_STATE_DAMAGED;
    return LUNAR_STATE_OK;
}

int64_t lunar_state_saved_at(const uint8_t *head, size_t bytes)
{
    LunarStateHeader h;
    return read_header(head, bytes, &h) ? h.saved_at : 0;
}
const uint8_t *lunar_state_contents(const uint8_t *blob, size_t bytes, size_t *n)
{
    LunarStateHeader h;
    *n = 0;
    if (!read_header(blob, bytes, &h) || h.header_bytes > bytes) return NULL;
    *n = bytes - h.header_bytes;
    return blob + h.header_bytes;
}

LunarStateResult lunar_state_restore(SegaCDMachine *m, const uint8_t *blob, size_t bytes)
{
    if (!m || !at_boundary(m)) return LUNAR_STATE_BUSY;
    LunarStateHeader h;
    LunarStateResult r = check_blob(blob, bytes, &h);
    if (r != LUNAR_STATE_OK) return r;
    const uint8_t *p = blob + h.header_bytes;
    /* CD audio pipeline first: its load validates before changing anything. A state
     * without one cannot continue a live pipeline (its clock would run backwards). */
    if (s_audio) {
        size_t off = h.header_bytes;
        for (unsigned s = 0; s < S_AUDIO; ++s) off += h.size[s];
        if (!h.size[S_AUDIO] || !segacd_native_audio_load(s_audio, blob + off, h.size[S_AUDIO]))
            return LUNAR_STATE_DAMAGED;
    }
    /* machine: saved fields + live host fields + live backup RAM */
    memcpy(&s_scratch, p, sizeof s_scratch); p += sizeof s_scratch;
    host_fields(&s_scratch, m);
    memcpy(m, &s_scratch, sizeof *m);
    /* derived caches start cold; live opcode guards still run on every execution */
    SegaCDCoordinator *c = &m->coordinator;
    segacd_catalog_lookup_reset(&c->catalog_lookup[0]);
    segacd_catalog_lookup_reset(&c->catalog_lookup[1]);
    c->region_event_valid = 0;
    int index = c->catalog_index_enabled;
    (void)segacd_coordinator_catalog_index(c, 0);
    if (index) (void)segacd_coordinator_catalog_index(c, 1);
    /* Main work RAM, bus stamp globals */
    memcpy(g_ram, p, sizeof g_ram); p += sizeof g_ram;
    LunarStateGlobals g; memcpy(&g, p, sizeof g); p += sizeof g;
    g_snd_frame = (unsigned long)g.snd_frame; g_snd_pcz = g.snd_pcz;
    g_audio_cycle_counter = g.audio_cycle_counter; g_68k_stamp_rebase = g.stamp_rebase;
    /* FM + PSG chips (checked by the CRC; a failure here means a broken build) */
    int ok = chip_load(ym2612_load_state, p, h.size[S_FM]); p += h.size[S_FM];
    ok &= chip_load(psg_load_state, p, h.size[S_PSG]); p += h.size[S_PSG];
    /* host side: disc read-ahead (already correct data, but now useless), no
     * in-betweens across a load, drop the speaker queue of the old timeline */
    if (c->media_cancel) c->media_cancel(c->io.media_user);
    lunar_video_cut();
    segacd_cdd_boost_reset();      /* fast disc: no extra-sector schedule from before the load */
    lunar_mods_reset();            /* random battles: find the step counter again */
    audio_discard_playback();
    return ok ? LUNAR_STATE_OK : LUNAR_STATE_ERROR;
}

const char *lunar_state_message(LunarStateResult r)
{
    switch (r) {
    case LUNAR_STATE_OK:        return "ok";
    case LUNAR_STATE_BUSY:      return "not at a frame boundary";
    case LUNAR_STATE_NO_MEMORY: return "out of memory";
    case LUNAR_STATE_FOREIGN:   return "made by another version";
    case LUNAR_STATE_DAMAGED:   return "damaged state";
    default:                  return "state error";
    }
}

/* ---- self-test ----------------------------------------------------------- */
enum { H_PICTURE, H_MAIN_RAM, H_PRG_RAM, H_WORD_RAM, H_VDP, H_MAIN_68K, H_SUB_68K, H_Z80,
       H_CD_DRIVE, H_PCM, H_GATE, H_GENBUS, H_TIMING, H_FM, H_PSG, H_AUDIO_STATE, H_AUDIO_OUT, H_COUNT };
static const char *const k_hname[H_COUNT] = {
    "picture", "main_ram", "prg_ram", "word_ram", "vdp", "main_68k", "sub_68k", "z80",
    "cd_drive", "pcm", "gate_array", "genesis_bus", "timing", "fm", "psg", "audio_pipeline", "audio_out" };
typedef struct { uint64_t h[H_COUNT]; } LunarRec;
_Static_assert((int)H_COUNT == (int)LUNAR_STATE_TEST_SECTIONS, "test section count");

static uint64_t fnv(const void *data, size_t n, uint64_t h)
{
    const uint8_t *p = (const uint8_t *)data;
    while (n--) { h ^= *p++; h *= 1099511628211ull; }
    return h;
}
#define FNV0 14695981039346656037ull

/* Audio output tap: audio_flush mixes FM+PSG into the frame, then calls the
 * extra source (CD mixer: PCM + CD-DA). Hashing after it = the finished frame. */
static uint64_t s_tap_hash = FNV0, s_tap_frames;
static void audio_tap(int16_t *stereo, size_t frames, double rate)
{
    segacd_audio_mix_audio_extra_source(stereo, frames, rate);
    s_tap_hash = fnv(stereo, frames * 2 * sizeof *stereo, s_tap_hash);
    s_tap_frames += frames;
}

static uint64_t chip_hash(int (*fn)(FILE *))
{
    uint8_t *b = NULL; size_t n = 0;
    if (!chip_save(fn, &b, &n)) return 0;
    uint64_t h = fnv(b, n, FNV0);
    free(b);
    return h;
}

static void record(const SegaCDMachine *m, LunarRec *r)
{
    const SegaCD *d = &m->devices;
    const SegaCDCoordinator *c = &m->coordinator;
    uint64_t h = fnv(&m->width, sizeof m->width, FNV0);
    h = fnv(&m->height, sizeof m->height, h);
    for (unsigned y = 0; y < m->height && y < GVDP_MAX_HEIGHT; ++y)
        h = fnv(m->pixels[y], (size_t)(m->width < GVDP_MAX_WIDTH ? m->width : GVDP_MAX_WIDTH) * 4u, h);
    r->h[H_PICTURE] = h;
    r->h[H_MAIN_RAM] = fnv(g_ram, sizeof g_ram, FNV0);
    r->h[H_PRG_RAM] = fnv(d->prg, sizeof d->prg, FNV0);
    r->h[H_WORD_RAM] = fnv(d->word, sizeof d->word, FNV0);
    static GVDP v; v = m->vdp;
    v.bus_read = NULL; v.bus_read_user = NULL; v.colour_updated = NULL; v.colour_updated_user = NULL;
    r->h[H_VDP] = fnv(&v, sizeof v, FNV0);
    r->h[H_MAIN_68K] = fnv(&c->cpu[0].state, sizeof c->cpu[0].state, FNV0);
    r->h[H_SUB_68K] = fnv(&c->cpu[1].state, sizeof c->cpu[1].state, FNV0);
    h = fnv(&m->z80.state, sizeof m->z80.state, FNV0);
    h = fnv(&m->z80.time, sizeof m->z80.time, h); h = fnv(&m->z80.remainder, sizeof m->z80.remainder, h);
    h = fnv(&m->z80.retired, sizeof m->z80.retired, h); h = fnv(&m->z80.wait_ticks, sizeof m->z80.wait_ticks, h);
    h = fnv(&m->z80.irq_pending, sizeof m->z80.irq_pending, h);
    r->h[H_Z80] = fnv(m->bus.z80_ram, sizeof m->bus.z80_ram, h);
    h = fnv(&d->drive, sizeof d->drive, FNV0);
    h = fnv(&d->cdda, sizeof d->cdda, h);
    h = fnv(&d->cdc, sizeof d->cdc, h);
    h = fnv(&d->cdc_destination, sizeof d->cdc_destination, h);
    h = fnv(&d->cdc_dma_address, sizeof d->cdc_dma_address, h);
    h = fnv(&d->media_error_lba, sizeof d->media_error_lba, h);
    h = fnv(&d->media_sectors, sizeof d->media_sectors, h);
    r->h[H_CD_DRIVE] = fnv(&d->cdda_sectors, sizeof d->cdda_sectors, h);
    r->h[H_PCM] = fnv(&d->pcm, sizeof d->pcm, FNV0);
    h = fnv(&d->stamp, sizeof d->stamp, FNV0);
    h = fnv(&d->dma, sizeof d->dma, h);
    r->h[H_GATE] = fnv(&d->main_control, sizeof *d - offsetof(SegaCD, main_control), h);
    static GenesisBus b; b = m->bus; b.vdp = NULL;
    r->h[H_GENBUS] = fnv(&b, sizeof b, FNV0);
    struct { uint64_t t[2], dev, rem, waits, line, frames, bus_clock; uint32_t gen, wait_addr;
             unsigned wait_limit, main_irq, last_cpu, wait_cpu, irq4, irq6; int last, wait;
             uint8_t busy[2], sub_init, sub_run, ext, ext_stall; } t;
    memset(&t, 0, sizeof t);
    t.t[0] = c->time[0]; t.t[1] = c->time[1]; t.dev = c->device_time; t.rem = c->main_remainder;
    t.waits = c->waits; t.line = m->line; t.frames = m->frames; t.bus_clock = m->bus_clock;
    t.gen = c->reset_generation; t.wait_addr = c->wait_address; t.wait_limit = c->wait_limit;
    t.main_irq = c->main_irq; t.last_cpu = c->last_cpu; t.wait_cpu = c->wait_cpu;
    t.irq4 = m->irq4; t.irq6 = m->irq6; t.last = (int)c->last_result; t.wait = (int)c->wait_result;
    t.busy[0] = c->busy[0]; t.busy[1] = c->busy[1]; t.sub_init = c->sub_initialized;
    t.sub_run = c->sub_was_running; t.ext = c->external_active; t.ext_stall = c->external_stall_seen;
    r->h[H_TIMING] = fnv(&t, sizeof t, FNV0);
    r->h[H_FM] = chip_hash(ym2612_save_state);
    r->h[H_PSG] = chip_hash(psg_save_state);
    r->h[H_AUDIO_STATE] = 0;
    if (s_audio) {
        size_t n = segacd_native_audio_save(s_audio, NULL, 0);
        uint8_t *b = (uint8_t *)malloc(n);
        if (b && segacd_native_audio_save(s_audio, b, n) == n) r->h[H_AUDIO_STATE] = fnv(b, n, FNV0);
        free(b);
    }
    r->h[H_AUDIO_OUT] = s_tap_hash;      /* generated sound of this frame (before volume) */
    s_tap_hash = FNV0;
}

void lunar_state_test_record(const SegaCDMachine *m, uint64_t h[LUNAR_STATE_TEST_SECTIONS])
{
    LunarRec r; record(m, &r);
    memcpy(h, r.h, sizeof r.h);
}
const char *lunar_state_test_section(unsigned i) { return i < H_COUNT ? k_hname[i] : "?"; }
void lunar_state_test_tap_install(void) { audio_set_extra_source(audio_tap); s_tap_hash = FNV0; }
void lunar_state_test_tap_reset(void) { s_tap_hash = FNV0; }

enum { ST_POINTS = 16 };
static struct {
    int on, failed;
    unsigned count, cur, phase;            /* phase 0 wait, 1 record A, 2 replay B */
    uint64_t at[ST_POINTS], span[ST_POINTS];
    uint8_t *blob; size_t blob_n;
    uint8_t bram[SEGACD_BACKUP_BYTES];
    LunarRec *a;
    uint64_t diff_frames, first_diff, sect_diff[H_COUNT];
    int printed;
} st;

static double ms_since(const struct timespec *t0)
{
    struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
    return (double)(t1.tv_sec - t0->tv_sec) * 1e3 + (double)(t1.tv_nsec - t0->tv_nsec) / 1e6;
}

int lunar_state_selftest_init(int headless, uint64_t frame_limit)
{
    const char *e = getenv("LUNAR_STATE_SELFTEST");
    if (!e || !*e) return 0;
    const char *p = e; uint64_t prev_end = 0, max_span = 0;
    while (*p) {
        char *end;
        unsigned long long at = strtoull(p, &end, 10);
        if (end == p || *end != ':' || st.count == ST_POINTS) goto bad;
        p = end + 1;
        unsigned long long span = strtoull(p, &end, 10);
        if (end == p || !at || !span || at <= prev_end) goto bad;
        st.at[st.count] = at; st.span[st.count] = span; ++st.count;
        prev_end = at + span; if (span > max_span) max_span = span;
        p = end;
        if (*p == ',') ++p; else if (*p) goto bad;
    }
    if (!st.count) goto bad;
    if (!headless) { fprintf(stderr, "[LUNAR-STATE] LUNAR_STATE_SELFTEST needs --headless\n"); return -1; }
    if (frame_limit <= prev_end) {
        fprintf(stderr, "[LUNAR-STATE] --frames must be above %llu for this self-test\n", (unsigned long long)prev_end);
        return -1;
    }
    st.a = (LunarRec *)calloc((size_t)max_span, sizeof *st.a);
    if (!st.a) { fprintf(stderr, "[LUNAR-STATE] out of memory\n"); return -1; }
    st.on = 1;
    lunar_state_test_tap_install();         /* after segacd_native_audio_create bound the mixer */
    fprintf(stderr, "[LUNAR-STATE] self-test: %u point(s), sound checked\n", st.count);
    return 1;
bad:
    fprintf(stderr, "[LUNAR-STATE] LUNAR_STATE_SELFTEST must be X:span[,X:span...] with increasing frames\n");
    return -1;
}

static void report_diff(uint64_t frame, const LunarRec *a, const LunarRec *b)
{
    ++st.diff_frames;
    if (!st.first_diff) st.first_diff = frame;
    char list[512]; size_t n = 0; list[0] = 0;
    for (unsigned s = 0; s < H_COUNT; ++s) if (a->h[s] != b->h[s]) {
        ++st.sect_diff[s];
        int k = snprintf(list + n, sizeof list - n, " %s", k_hname[s]);
        if (k > 0 && (size_t)k < sizeof list - n) n += (size_t)k;
    }
    if (st.printed < 8) { fprintf(stderr, "[LUNAR-STATE]   frame %llu differs:%s\n", (unsigned long long)frame, list); ++st.printed; }
}

int lunar_state_selftest_frame(SegaCDMachine *m)
{
    if (!st.on || st.cur >= st.count) return 0;
    uint64_t at = st.at[st.cur], span = st.span[st.cur];
    struct timespec t0;
    if (st.phase == 0) {
        /* the sound hash covers exactly one frame: start it here, since record()
         * (which also restarts it) only runs while a point is being recorded */
        s_tap_hash = FNV0;
        if (m->frames != at) return 0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        LunarStateResult r = lunar_state_capture(m, &st.blob, &st.blob_n);
        double ms = ms_since(&t0);
        if (r != LUNAR_STATE_OK) { fprintf(stderr, "[LUNAR-STATE] capture at %llu failed: %s\n", (unsigned long long)at, lunar_state_message(r)); return -1; }
        memcpy(st.bram, m->devices.backup, sizeof st.bram);
        fprintf(stderr, "[LUNAR-STATE] point %u: captured frame %llu, %zu bytes, %.2f ms\n",
                st.cur + 1, (unsigned long long)at, st.blob_n, ms);
        st.phase = 1;
        return 0;
    }
    uint64_t k = m->frames - at;       /* 1..span */
    if (k < 1 || k > span) { fprintf(stderr, "[LUNAR-STATE] frame counter out of step (%llu)\n", (unsigned long long)m->frames); return -1; }
    LunarRec now; record(m, &now);
    if (st.phase == 1) {
        st.a[k - 1] = now;
        if (k < span) return 0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        LunarStateResult r = lunar_state_restore(m, st.blob, st.blob_n);
        double ms = ms_since(&t0);
        if (r != LUNAR_STATE_OK) { fprintf(stderr, "[LUNAR-STATE] restore failed: %s\n", lunar_state_message(r)); return -1; }
        /* test only: the user feature keeps the live backup RAM (decision 1); an exact
         * replay needs the backup RAM of frame X too (the game may save during the span) */
        memcpy(m->devices.backup, st.bram, sizeof st.bram);
        /* round trip: capturing right after the restore must give the same bytes */
        uint8_t *again = NULL; size_t again_n = 0;
        if (lunar_state_capture(m, &again, &again_n) != LUNAR_STATE_OK) { fprintf(stderr, "[LUNAR-STATE] re-capture failed\n"); return -1; }
        size_t an = 0, bn = 0;           /* without the header: it holds the time of saving */
        const uint8_t *ac = lunar_state_contents(again, again_n, &an), *bc = lunar_state_contents(st.blob, st.blob_n, &bn);
        if (!ac || !bc || an != bn || memcmp(ac, bc, an)) {
            size_t i = 0, n = an < bn ? an : bn;
            while (ac && bc && i < n && ac[i] == bc[i]) ++i;
            fprintf(stderr, "[LUNAR-STATE]   round trip DIFFERS at byte %zu (header %zu, machine %zu)\n",
                    i, sizeof(LunarStateHeader), sizeof(SegaCDMachine));
            st.failed = 1;
        } else fprintf(stderr, "[LUNAR-STATE]   restored to frame %llu in %.2f ms, round trip identical\n",
                       (unsigned long long)m->frames, ms);
        free(again);
        st.phase = 2; st.diff_frames = 0; st.first_diff = 0; st.printed = 0;
        memset(st.sect_diff, 0, sizeof st.sect_diff);
        return 0;
    }
    if (memcmp(&st.a[k - 1], &now, sizeof now)) report_diff(m->frames, &st.a[k - 1], &now);
    if (k < span) return 0;
    if (st.diff_frames) {
        st.failed = 1;
        char list[512]; size_t n = 0; list[0] = 0;
        for (unsigned s = 0; s < H_COUNT; ++s) if (st.sect_diff[s]) {
            int w = snprintf(list + n, sizeof list - n, " %s=%llu", k_hname[s], (unsigned long long)st.sect_diff[s]);
            if (w > 0 && (size_t)w < sizeof list - n) n += (size_t)w;
        }
        fprintf(stderr, "[LUNAR-STATE] point %u (frame %llu, %llu frames): FAIL, %llu frames differ, first %llu;%s\n",
                st.cur + 1, (unsigned long long)at, (unsigned long long)span, (unsigned long long)st.diff_frames,
                (unsigned long long)st.first_diff, list);
    } else
        fprintf(stderr, "[LUNAR-STATE] point %u (frame %llu, %llu frames): PASS\n",
                st.cur + 1, (unsigned long long)at, (unsigned long long)span);
    free(st.blob); st.blob = NULL; st.blob_n = 0;
    st.phase = 0; ++st.cur;
    if (st.cur < st.count) return 0;
    fprintf(stderr, "[LUNAR-STATE] self-test %s (sound frames checked: %llu samples)\n",
            st.failed ? "FAILED" : "PASSED", (unsigned long long)s_tap_frames);
    free(st.a); st.a = NULL; st.on = 0;
    return st.failed ? -1 : 1;
}
