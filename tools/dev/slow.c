// What the game's main thread was doing in the frames that took long: looked at ten thousand times a second, who called whom with it. LD_PRELOADed into a build with frame pointers by tools/dev/slow.sh,
// which puts the looks beside the game's own "slow frame" lines (GHV_PROFILE)
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
enum { DEEP = 22, MOST = 700000 };
typedef struct { double t; uint64_t at[DEEP]; } Look;
static Look * all;
static volatile int n;
static uint64_t low, high;                  // (the program's own code)
static void look(int s, siginfo_t * i, void * u)
{
    (void)s, (void)i;
    if (n >= MOST)
        return;
    const greg_t * g = ((ucontext_t *)u)->uc_mcontext.gregs;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    Look * l = &all[n];
    l->t = ts.tv_sec + ts.tv_nsec / 1e9;
    int k = 0;
    l->at[k++] = (uint64_t)g[REG_RIP];
    // (the stack as it is, copied by the kernel: a driver may be on one of its own, and what's past its end is nobody's)
    static uint64_t had[8192];
    const uint64_t sp = (uint64_t)g[REG_RSP] & ~7ull;
    struct iovec to = {had, sizeof(had)}, from = {(void *)sp, sizeof(had)};
    long got = 0;
    for (size_t want = sizeof(had); want >= 1024 && got <= 0; want /= 2)
        to.iov_len = from.iov_len = want, got = syscall(SYS_process_vm_readv, getpid(), &to, 1ul, &from, 1ul, 0ul);
    const uint64_t words = got > 0 ? (uint64_t)got / 8 : 0;
    uint64_t bp = (uint64_t)g[REG_RBP];
    if (l->at[0] < low || l->at[0] >= high)         // (in a library, which keeps no frame pointers: the last of ours on the stack, and the first saved pair after it that makes sense)
        for (uint64_t i = 1; i < words; i++)
            if (had[i] >= low && had[i] < high && had[i - 1] > sp + i * 8 && had[i - 1] < sp + words * 8 && !(had[i - 1] & 7)) {
                l->at[k++] = had[i], bp = had[i - 1];
                break;
            }
    while (k < DEEP && bp > sp && !(bp & 7) && (bp - sp) / 8 + 1 < words) {
        const uint64_t ret = had[(bp - sp) / 8 + 1], up = had[(bp - sp) / 8];
        if (ret < low || ret >= high)
            break;
        l->at[k++] = ret;
        if (up <= bp)
            break;
        bp = up;
    }
    while (k < DEEP)
        l->at[k++] = 0;
    n++;
}
__attribute__((destructor)) static void out(void)
{
    if (!all || !n)
        return;
    signal(SIGPROF, SIG_IGN);
    FILE * f = fopen(getenv("SLOW_OUT"), "w");
    fprintf(f, "B %lx\n", (unsigned long)low);
    for (int i = 0; i < n; i++) {
        fprintf(f, "%.6f", all[i].t);
        for (int k = 0; k < DEEP && all[i].at[k]; k++)
            fprintf(f, " %lx", (unsigned long)all[i].at[k]);
        fputc('\n', f);
    }
    fclose(f);
    n = 0;
}
// (the game leaves by this, past everybody's goodbyes)
void _exit(int how)
{
    out();
    syscall(SYS_exit_group, how);
    __builtin_unreachable();
}
void _Exit(int how)
{
    _exit(how);
}
__attribute__((constructor)) static void go(void)
{
    if (!getenv("SLOW_OUT") || strncmp(program_invocation_short_name, "ghvita", 6))
        return;
    char l[600];
    FILE * m = fopen("/proc/self/maps", "r");
    while (m && fgets(l, sizeof(l), m)) {
        unsigned long a, b, off;
        char mode[8], path[400] = "";
        sscanf(l, "%lx-%lx %7s %lx %*s %*s %399s", &a, &b, mode, &off, path);
        if (strstr(path, "ghvita") && !strstr(path, ".so")) {
            if (!off)
                low = a;                            // (where it's loaded: addresses in the file are from here)
            if (mode[2] == 'x')
                high = b;
        }
    }
    if (m)
        fclose(m);
    all = mmap(NULL, sizeof(Look) * MOST, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    struct sigaction a = {0};
    a.sa_sigaction = look, a.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &a, NULL);
    struct sigevent e = {0};
    e.sigev_notify = SIGEV_THREAD_ID, e.sigev_signo = SIGPROF, e._sigev_un._tid = (pid_t)syscall(SYS_gettid);
    timer_t tm;
    timer_create(CLOCK_MONOTONIC, &e, &tm);
    struct itimerspec it = {{0, 100000}, {0, 100000}};
    timer_settime(tm, 0, &it, NULL);
}
