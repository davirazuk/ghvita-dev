// The Vita's log (src/plat_vita.c) on a PC: its own lines of code, with the Vita's calls stood in for. Four threads log as
// the writer writes; every line must be in the file, whole and in each thread's order, and readable while the game still runs.
//   sed -n '/^\/\/ ---- the log (/,/^\/\/ ---- the log.s end/p' src/plat_vita.c > /tmp/vlog.inc
//   gcc -O2 -Wall -fsanitize=thread -DLOG_INC='"/tmp/vlog.inc"' test/vita_log_test.c -o /tmp/vlog -lpthread && /tmp/vlog
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define DATA_DIR "/tmp/vlogtest_"
typedef int SceUID;
typedef unsigned SceSize;
#define SCE_O_WRONLY O_WRONLY
#define SCE_O_CREAT O_CREAT
#define SCE_O_APPEND O_APPEND
static int sceIoOpen(const char * p, int fl, int m) { static int k; return ++k % 5 == 0 ? -1 : open(p, fl, m); }   // (a card that's busy now and then)
static int sceIoWrite(int f, const void * b, int n) { return (int)write(f, b, n > 5000 ? 5000 : n); }               // (and one that takes less)
static int sceIoClose(int f) { return close(f); }
static void sceKernelDelayThread(int us) { usleep(us / 1000); }
static int (*entry)(SceSize, void *);
static void * run(void * a) { (void)a; entry(0, NULL); return NULL; }
static SceUID sceKernelCreateThread(const char * n, int (*f)(SceSize, void *), int a, int b, int c, int d, void * e)
{ (void)n, (void)a, (void)b, (void)c, (void)d, (void)e; entry = f; return 1; }
static void sceKernelStartThread(SceUID t, int a, void * b) { (void)t, (void)a, (void)b; pthread_t p; pthread_create(&p, NULL, run, NULL); pthread_detach(p); }
#include LOG_INC
enum { N = 3000 };
static void * talk(void * a)
{
    for (int i = 0; i < N; i++) {
        plat_log("t%d %d %s", (int)(long)a, i, i % 97 ? "a line" : "a much longer line, a song's name and all that goes with it");
        usleep(150);
    }
    return NULL;
}
int main(void)
{
    remove(DATA_DIR "log.txt");
    log_start();
    pthread_t t[4];
    for (long i = 0; i < 4; i++)
        pthread_create(&t[i], NULL, talk, (void *)i);
    for (int i = 0; i < 4; i++)
        pthread_join(t[i], NULL);
    char big[3000];
    memset(big, 'x', sizeof(big) - 1), big[sizeof(big) - 1] = 0;
    plat_log("%s", big);
    usleep(100000);         // the writer's own turn, as after a crash: nobody flushes
    FILE * f = fopen(DATA_DIR "log.txt", "r");
    int next[4] = {0}, bad = 0, longs = 0;
    char l[2048];
    while (f && fgets(l, sizeof(l), f)) {
        int a, b;
        if (l[0] == 'x')
            longs += strlen(l) == 1023;
        else if (sscanf(l, "t%d %d a", &a, &b) != 2 || a < 0 || a > 3 || b != next[a]++)
            bad++;
    }
    printf("%d %d %d %d of %d lines, %d wrong, the long one %s\n", next[0], next[1], next[2], next[3], N, bad, longs == 1 ? "cut" : "MISSING");
    remove(DATA_DIR "log.txt");
    return bad || longs != 1 || next[0] != N || next[1] != N || next[2] != N || next[3] != N;
}
