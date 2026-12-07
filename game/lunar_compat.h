/* lunar_compat.h: the few POSIX calls the Lunar game code uses, for Windows builds too
 * (Dec 6; UNTESTED on Windows - see README "Building on Windows"). On Linux this changes nothing. */
#ifndef LUNAR_COMPAT_H
#define LUNAR_COMPAT_H
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#define lunar_mkdir(path, mode) _mkdir(path)
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif
static inline int lunar_clock_gettime(int clock, struct timespec *ts)
{
    (void)clock;
    return timespec_get(ts, TIME_UTC) ? 0 : -1;   /* C11; only used for log timings */
}
#define clock_gettime(c, ts) lunar_clock_gettime((int)(c), (ts))
#else
#define lunar_mkdir(path, mode) mkdir((path), (mode))
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#endif
