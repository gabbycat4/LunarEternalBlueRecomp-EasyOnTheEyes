/* Vay motion log (measurement only, Phase 4): one fixed-size record per emulated frame. */
#ifndef LUNAR_MOTION_H
#define LUNAR_MOTION_H
#include "machine.h"
int lunar_motion_open(const char *path, int with_ram);   /* 1 = ok */
void lunar_motion_frame(const SegaCDMachine *m);          /* call after each completed frame */
int lunar_motion_close(void);
void lunar_ramlog_frame(const SegaCDMachine *m);   /* LUNAR_RAMLOG=file (variables only) */
void lunar_ramlog_close(void);                             /* 1 = ok */
#endif
