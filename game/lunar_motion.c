/* Vay motion log, format LUNMOT1 (little-endian header, then records):
 *   header: "LUNMOT1\0", u32 record_bytes, u32 flags (bit0 = full Main RAM per record)
 *   record: u32 frame, u16 width, u16 height,
 *           u8  vdp_reg[24],
 *           u16 vsram[40]            (as stored by the VDP model, little-endian)
 *           u8  hscroll[224*4]       (raw VRAM at reg13 base: per line A.h, B.h)
 *           u8  sat[80*8]            (raw VRAM sprite attribute table at reg5 base)
 *           u16 cram[64]             (9-bit BGR, little-endian)
 *           u64 picture_hash         (FNV-1a of the finished width x height picture)
 *           u64 vram_hash            (FNV-1a of all 64 KB VRAM)
 *           [u8 main_ram[65536]]     (only with flag bit0)
 * Measurement tool only; it reads state after the frame and never changes the machine. */
#include "lunar_motion.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern uint8_t g_ram[0x10000];
static FILE *motion;
static int motion_ram, motion_error;
static unsigned snap_every;
static unsigned long long from_frame;   /* LUNAR_MOTION_FROM=N: no records before frame N */          /* LUNAR_MOTION_SNAP_EVERY=N: PPM picture every N frames */
static char snap_base[4096];

enum { HSCROLL_BYTES = 224 * 4, SAT_BYTES = 80 * 8 };
#define RECORD_BYTES (4 + 2 + 2 + 24 + 80 + HSCROLL_BYTES + SAT_BYTES + 128 + 8 + 8)

static uint64_t fnv(const void *data, size_t n, uint64_t h)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
static void put(const void *p, size_t n) { if (motion && fwrite(p, 1, n, motion) != n) motion_error = 1; }
static void put16(uint16_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; put(b, 2); }
static void put32(uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; put(b, 4); }
static void put64(uint64_t v) { put32((uint32_t)v); put32((uint32_t)(v >> 32)); }
static void vram_copy(uint8_t *out, const SegaCDMachine *m, unsigned base, size_t n)
{
    for (size_t i = 0; i < n; ++i) out[i] = m->vdp.vram[(base + i) & 0xFFFFu];
}

int lunar_motion_open(const char *path, int with_ram)
{
    motion = fopen(path, "wb");
    if (!motion) return 0;
    motion_ram = with_ram; motion_error = 0;
    const char *every = getenv("LUNAR_MOTION_SNAP_EVERY");
    snap_every = every ? (unsigned)strtoul(every, NULL, 10) : 0u;
    const char *from = getenv("LUNAR_MOTION_FROM");
    from_frame = from ? strtoull(from, NULL, 10) : 0u;
    snprintf(snap_base, sizeof snap_base, "%s", path);
    put("LUNMOT1", 8);
    put32((uint32_t)(RECORD_BYTES + (with_ram ? 0x10000 : 0)));
    put32(with_ram ? 1u : 0u);
    return !motion_error;
}

static void snapshot(const SegaCDMachine *m)
{
    char name[4200];
    snprintf(name, sizeof name, "%s-%06u.ppm", snap_base, (unsigned)m->frames);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    unsigned w = m->width > GVDP_MAX_WIDTH ? GVDP_MAX_WIDTH : m->width;
    unsigned h = m->height > GVDP_MAX_HEIGHT ? GVDP_MAX_HEIGHT : m->height;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            uint32_t p = m->pixels[y][x];
            uint8_t rgb[3] = {(uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p};
            if (fwrite(rgb, 1, 3, f) != 3) { fclose(f); return; }
        }
    fclose(f);
}

void lunar_motion_frame(const SegaCDMachine *m)
{
    if (!motion || m->frames < from_frame) return;
    uint8_t hscroll[HSCROLL_BYTES], sat[SAT_BYTES];
    const uint8_t *reg = m->vdp.reg;
    vram_copy(hscroll, m, (unsigned)(reg[13] & 0x3Fu) << 10, sizeof hscroll);
    vram_copy(sat, m, (unsigned)(reg[5] & ((reg[12] & 1u) ? 0x7Eu : 0x7Fu)) << 9, sizeof sat);
    uint64_t pic = 1469598103934665603ull;
    unsigned w = m->width, h = m->height;
    if (w > GVDP_MAX_WIDTH) w = GVDP_MAX_WIDTH;
    if (h > GVDP_MAX_HEIGHT) h = GVDP_MAX_HEIGHT;
    for (unsigned y = 0; y < h; ++y) pic = fnv(m->pixels[y], (size_t)w * sizeof m->pixels[0][0], pic);
    put32((uint32_t)m->frames); put16((uint16_t)m->width); put16((uint16_t)m->height);
    put(reg, 24);
    for (unsigned i = 0; i < 40; ++i) put16(m->vdp.vsram[i]);
    put(hscroll, sizeof hscroll);
    put(sat, sizeof sat);
    for (unsigned i = 0; i < 64; ++i) put16(m->vdp.cram[i]);
    put64(pic);
    put64(fnv(m->vdp.vram, sizeof m->vdp.vram, 1469598103934665603ull));
    if (motion_ram) put(g_ram, sizeof g_ram);
    if (snap_every && m->frames % snap_every == 0) snapshot(m);
}

int lunar_motion_close(void)
{
    if (!motion) return 1;
    int ok = !motion_error;
    if (fclose(motion)) ok = 0;
    motion = NULL;
    return ok;
}

/* LUNAR_RAMLOG=file: variables-only RAM log, independent of the motion log (encounter study).
 * Header "LUNRAM1\0", u32 start ($E600), u32 length; records: u32 frame, u16 width, u16 0,
 * then length bytes of Main RAM from $FF0000+start. ~6.6 KB per frame. */
#define RAMLOG_START 0xE600u
#define RAMLOG_LEN   (0x10000u - RAMLOG_START)
static FILE *ramlog;
static int ramlog_tried;
void lunar_ramlog_frame(const SegaCDMachine *m)
{
    if (!ramlog_tried) {
        ramlog_tried = 1;
        const char *path = getenv("LUNAR_RAMLOG");
        if (path && *path && (ramlog = fopen(path, "wb")) != NULL) {
            uint32_t hdr[2] = {RAMLOG_START, RAMLOG_LEN};
            fwrite("LUNRAM1", 1, 8, ramlog); fwrite(hdr, 4, 2, ramlog);
            fprintf(stderr, "[LUNAR-RAMLOG] Main RAM $FF%04X-$FFFFFF every frame -> %s\n", RAMLOG_START, path);
        }
    }
    if (!ramlog) return;
    uint32_t fr = (uint32_t)m->frames; uint16_t wh[2] = {(uint16_t)m->width, 0};
    fwrite(&fr, 4, 1, ramlog); fwrite(wh, 2, 2, ramlog);
    fwrite(&g_ram[RAMLOG_START], 1, RAMLOG_LEN, ramlog);
}
void lunar_ramlog_close(void) { if (ramlog) { fclose(ramlog); ramlog = NULL; } }
