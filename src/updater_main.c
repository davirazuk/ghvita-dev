// GH Vita Updater: a tiny app of its own, installed once. The game stages an update and starts this, because a running
// game may not write into its own ux0:app directory (the Vita mounts it read-only while the title runs). With the game
// closed, this moves the staged files in and starts the game again. It has to be a separate title, not a second
// executable in the game: only a different title gets a writable path to the game's app directory.
#include <psp2/appmgr.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr/thread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "update_apply.h"

#define DIR_UP "ux0:data/ghvita/update"

// The game's name on this Vita: GHVX00001, or GHVT00001 where it was put on before 25 November 2026 and has been updated since. The game says which it is (pending's second line, from build 1286 on), else
// it's the one that's there. (Only the first was known here: put on again on one of those, this made a second folder beside the game, which itself never changed and never started again)
static char game[16] = "GHVX00001";

static bool game_is(const char * name)
{
    char p[64];
    SceIoStat st;
    if (strlen(name) != 9 || strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != 9)
        return false;
    snprintf(p, sizeof(p), "ux0:app/%s/eboot.bin", name);
    if (sceIoGetstat(p, &st) < 0)
        return false;
    snprintf(game, sizeof(game), "%s", name);
    return true;
}

static void note(const char * fmt, ...)
{
    FILE * f = fopen("ux0:data/ghvita/log.txt", "a");
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void start_game(void)
{
    char uri[64];
    snprintf(uri, sizeof(uri), "psgm:play?titleid=%s", game);
    int r = sceAppMgrLaunchAppByUri(0xFFFFF, uri);
    if (r < 0)
        note("updater: the game wouldn't start: %08x", r);
    sceKernelExitProcess(0);
}

int main(void)
{
    // The game writes pending before it hands over. Launched by hand, with no update waiting, just start the game.
    FILE * f = fopen(DIR_UP "/pending", "r");
    char line[2][64] = {"", ""};
    for (int i = 0; i < 2 && f && fgets(line[i], sizeof(line[i]), f); i++)
        line[i][strcspn(line[i], "\r\n")] = 0;
    if (!game_is(line[1]) && !game_is("GHVX00001"))
        game_is("GHVT00001");
    if (!f)
        start_game();
    fclose(f);

    note("updater: starting");
    // The game has already exited by the time the Vita starts us, but make sure: its app directory stays locked while
    // any part of the title runs. The wait gives the system time to let go before the files are moved.
    sceAppMgrDestroyOtherApp();
    sceKernelDelayThread(2 * 1000 * 1000);

    char err[200] = "";
    char app[64];
    snprintf(app, sizeof(app), "ux0:app/%s", game);
    int n = update_apply(DIR_UP "/new", app, DIR_UP "/old", err, sizeof(err));
    f = fopen(DIR_UP "/result.txt", "w");
    if (f) {
        if (n >= 0) {
            fprintf(f, "ok %d\n", n);
            remove(DIR_UP "/pending");
        } else
            fprintf(f, "failed %s\n", err);
        fclose(f);
    }
    note("updater: %s", n >= 0 ? "done" : err);
    start_game();
    return 0;
}
