// What the graphics card's driver itself complains of while the game runs (its performance messages, KHR_debug), with who made the call: "Buffer object 441 .. is being copied/moved from VIDEO memory to HOST
// memory" was the stutter at the camera's cuts, 2026-12-26, after two wrong guesses. NVIDIA's says the most. Nothing it says of a song = nothing it had to mend.
//   gcc -shared -fPIC -O1 -o /tmp/gldbg.so tools/dev/gldbg.c -ldl
//   DATA=.. ASSETS=.. GAME=build/fp/ghvita tools/dev/run.sh OUT SCRIPT LD_PRELOAD=/tmp/gldbg.so GHV_SONG=..     then: grep GLDBG OUT/log       (addr2line -f -e GAME for the (+0x..) lines)
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <execinfo.h>
typedef void (*CB)(unsigned, unsigned, unsigned, unsigned, int, const char *, const void *);
static void cb(unsigned s, unsigned t, unsigned id, unsigned sev, int n, const char * m, const void * u) { (void)s, (void)id, (void)n, (void)u; struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); if (sev != 0x826B || strstr(m, "moved") || strstr(m, "copied")) fprintf(stderr, "GLDBG %.4f type %x sev %x: %.230s\n", ts.tv_sec + ts.tv_nsec / 1e9, t, sev, m); if (strstr(m, "consuming") || strstr(m, "moved")) { void * a[40]; int k = backtrace(a, 40); char ** z = backtrace_symbols(a, k); for (int i = 0, o = 0; i < k && o < 7; i++) if (strstr(z[i], "ghvita")) { const char * p = strrchr(z[i], '('); fprintf(stderr, "GLDBG    in %s\n", p ? p : z[i]); o++; } } }
void glClear(unsigned m)
{
    static void (*real)(unsigned); static int on;
    void * (*gpa)(const char *) = dlsym(RTLD_DEFAULT, "glXGetProcAddressARB");
    if (!real) real = dlsym(RTLD_NEXT, "glClear");
    if (!on++ && gpa) { void (*en)(unsigned) = gpa("glEnable"); void (*set)(CB, const void *) = gpa("glDebugMessageCallback"); void (*ctl)(unsigned, unsigned, unsigned, int, const unsigned *, unsigned char) = gpa("glDebugMessageControl"); if (set && en) { en(0x92E0), en(0x8242), set(cb, 0); if (ctl) ctl(0x1100, 0x1100, 0x1100, 0, 0, 1); fprintf(stderr, "GLDBG on\n"); } }
    real(m);
}
