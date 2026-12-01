/* lunar_ff.c: battle fast-forward sound (wishlist 2, user choice Nov 30: "sped-up sound").
 *
 * Each emulated frame, the genesis runner's audio_flush() mixes FM + PSG + the
 * Sega CD mixer (CD audio and PCM, through its extra-source callback, which also
 * consumes that frame's CD sample window) and hands the finished frame to the
 * DRC bridge: rab_try_push_prepared() (float) or rab_push() (int16), inside the
 * audio-device lock. audio_flush must run untouched every frame (holding it back
 * left the CD mixer's window unconsumed -> mix fault, Nov 30 first test).
 *
 * The game links with -Wl,--wrap=rab_push,--wrap=rab_try_push_prepared
 * (CMakeLists.txt; the bridge lives in recomp_audio.c, a separate object). Normally
 * both pass straight through. During a fast-forwarded battle the finished frames
 * are collected instead; lunar_ff_audio_commit() averages each group of k samples
 * (k = frames collected) into ONE frame of sound -> k x tempo and pitch, and the
 * device receives one frame per shown frame. That block is pushed at the next
 * push call, i.e. still inside the device lock (about one frame later). */
#include "lunar_ff.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct rab_bridge rab_bridge;
void __real_rab_push(rab_bridge *b, const int16_t *in, int frames);
int  __real_rab_try_push_prepared(rab_bridge *b, const float *in, int frames);

static int accum;
static float *col, *ready;                    /* stereo interleaved */
static size_t col_cap, col_n, ready_cap, ready_n;   /* in stereo frames */
static unsigned groups;
static int16_t *ready16; static size_t ready16_cap;
static unsigned long long commits, frames_in, fail;

static int grow(void **buf, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return 1;
    size_t c = *cap ? *cap : 8192;
    while (c < need) c *= 2;
    void *b = realloc(*buf, c * elem);
    if (!b) return 0;
    *buf = b; *cap = c;
    return 1;
}

/* Inside the device lock (called from a push): deliver a committed block first. */
static void deliver_ready(rab_bridge *b)
{
    if (!ready_n) return;
    if (!__real_rab_try_push_prepared(b, ready, (int)ready_n)) {
        if (grow((void **)&ready16, &ready16_cap, ready_n * 2, sizeof *ready16)) {
            for (size_t i = 0; i < ready_n * 2; ++i) {
                float v = ready[i] * 32768.0f;
                ready16[i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
            }
            __real_rab_push(b, ready16, (int)ready_n);
        } else ++fail;
    }
    ready_n = 0;
}

static void collect(const float *f, const int16_t *s, int frames)
{
    if (frames <= 0) return;
    if (!grow((void **)&col, &col_cap, (col_n + (size_t)frames) * 2, sizeof *col)) { ++fail; return; }
    float *d = col + col_n * 2;
    for (int i = 0; i < frames * 2; ++i) d[i] = f ? f[i] : (float)s[i] * (1.0f / 32768.0f);
    col_n += (size_t)frames; ++groups; ++frames_in;
}

int __wrap_rab_try_push_prepared(rab_bridge *b, const float *in, int frames)
{
    deliver_ready(b);
    if (!accum) return __real_rab_try_push_prepared(b, in, frames);
    collect(in, NULL, frames);
    return 1;                                  /* taken: audio.c must not push it again */
}

void __wrap_rab_push(rab_bridge *b, const int16_t *in, int frames)
{
    deliver_ready(b);
    if (!accum) { __real_rab_push(b, in, frames); return; }
    collect(NULL, in, frames);
}

void lunar_ff_audio_commit(void)
{
    if (!groups) return;
    size_t k = groups, n = col_n / k;
    if (ready_n || !grow((void **)&ready, &ready_cap, n * 2 + 2, sizeof *ready)) {
        ++fail;                                /* previous block not delivered yet: drop this one */
        groups = 0; col_n = 0; return;
    }
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < 2; ++c) {
            float s = 0.0f;
            for (size_t j = 0; j < k; ++j) s += col[(i * k + j) * 2 + c];
            ready[i * 2 + c] = s / (float)k;
        }
    ready_n = n;
    groups = 0; col_n = 0; ++commits;
}

void lunar_ff_audio_accumulate(int on)
{
    if (!on && accum) { lunar_ff_audio_commit(); accum = 0; return; }
    accum = on != 0;
}

void lunar_ff_report(void)
{
    if (commits || fail)
        fprintf(stderr, "[LUNAR-FF] fast-forward sound: %llu emulated frames played as %llu frames (%.2fx), failures %llu\n",
                frames_in, commits, commits ? (double)frames_in / (double)commits : 0.0, fail);
}
