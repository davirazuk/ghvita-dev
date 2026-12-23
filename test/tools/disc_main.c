#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
// PC test tool: the on-device World Tour disc import, alone (src/disc.c). usage: ghvdisc DATA_DIR IMAGE.iso
// GHV_DISC_ZONES="castle hob" imports only those zones; GHV_DISC_NOBAND=1 skips the band
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "disc.h"
#include "plat.h"
#include "ext/stb_image_write.h"

#define STB_IMAGE_IMPLEMENTATION
#include "ext/stb_image.h"
#include <ftw.h>
#include <pthread.h>
#include <unistd.h>
#include <stdbool.h>
#include "decoder.h"

static char data_dir[512];

// what the songs import needs of the game, for the test alone
bool audio_song_active(void) { return false; }
void plat_sleep_us(int us) { usleep((useconds_t)us); }
#include <time.h>
int64_t plat_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
static int rm_one(const char * p, const struct stat * st, int fl, struct FTW * f)
{
    (void)st, (void)fl, (void)f;
    return remove(p);
}
void dl_remove_tree(const char * path) { nftw(path, rm_one, 16, FTW_DEPTH | FTW_PHYS); }
typedef struct { int (*fn)(void *); void * arg; } Th;
static void * th_run(void * a)
{
    Th t = *(Th *)a;
    free(a);
    t.fn(t.arg);
    return NULL;
}
bool plat_thread(const char * name, int (*fn)(void * arg), void * arg, int core)
{
    (void)name, (void)core;
    Th * t = malloc(sizeof(Th));
    t->fn = fn, t->arg = arg;
    pthread_t id;
    pthread_create(&id, NULL, th_run, t);
    pthread_detach(id);
    return true;
}

void dl_mkdirs(const char * path)
{
    char p[700];
    snprintf(p, sizeof(p), "%s", path);
    for (char * s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0777);
            *s = '/';
        }
    mkdir(p, 0777);
}

void plat_log(const char * fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

const char * plat_data_dir(void) { return data_dir; }
const char * plat_asset_dir(void) { return getenv("GHV_ASSETS") ? getenv("GHV_ASSETS") : "assets/"; }

static void progress(float done, const char * what)
{
    fprintf(stderr, "[%3.0f%%] %s\n", done * 100, what);
}

int main(int argc, char ** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: ghvdisc DATA_DIR IMAGE.iso\n");
        return 2;
    }
    snprintf(data_dir, sizeof(data_dir), "%s/", argv[1]);
    if (argc > 3 && !strcmp(argv[3], "ui"))
        return disc_ui_import(argv[2]) ? 0 : 1;      // the menus' pictures alone
    if (argc > 3 && !strcmp(argv[3], "songs")) {
        // World Tour's songs (GHV_SONGS_ONLY="dammit" makes only those)
        disc_songs_start(argv[2]);
        char folder[400], st[200];
        for (;;) {
            while (disc_songs_take(folder, sizeof(folder)))
                fprintf(stderr, "song: %s\n", folder);
            if (!disc_songs_status(st, sizeof(st)) && !disc_songs_take(folder, sizeof(folder))) {
                plat_sleep_us(300000);
                if (!disc_songs_status(st, sizeof(st)))
                    break;
            }
            plat_sleep_us(200000);
        }
        while (disc_songs_take(folder, sizeof(folder)))
            fprintf(stderr, "song: %s\n", folder);
        return 0;
    }
    return disc_import(argv[2], progress) ? 0 : 1;
}
