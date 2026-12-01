/* Vay: no widescreen presentation. These stubs keep standalone.c's optional
 * widescreen paths compiling; the handle is always NULL, so none of them run. */
#ifndef LUNAR_WIDESCREEN_H
#define LUNAR_WIDESCREEN_H
#include "machine.h"
#include <stdint.h>
typedef struct SegaCDWidescreen SegaCDWidescreen;
static inline int segacd_widescreen_prepare(SegaCDWidescreen *w, unsigned width)
{ (void)w; (void)width; return 0; }
static inline const uint32_t *segacd_widescreen_frame(SegaCDWidescreen *w, unsigned *width,
    unsigned *height, unsigned *pitch) { (void)w; (void)width; (void)height; (void)pitch; return 0; }
static inline void segacd_widescreen_stats(const SegaCDWidescreen *w, uint64_t *expanded,
    uint64_t *original, uint64_t *rejected) { (void)w; *expanded = *original = *rejected = 0; }
static inline int segacd_widescreen_destroy(SegaCDWidescreen *w) { (void)w; return 1; }
#endif
