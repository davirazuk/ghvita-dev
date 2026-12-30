// Exercise the PS5 request path without a console or a network connection.
// cc -Isrc test/ps5_update.c -o /tmp/check-ps5-update && /tmp/check-ps5-update
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "net.h"
#include "update.h"
#define GHV_BUILD 1318
static int offered;
static int64_t offered_size;
static UpState state;
static char dir[] = "/tmp/stage-dive-test-XXXXXX";
static const char *plat_data_dir(void) { return "./"; }
static void fail(const char *s) { (void)s; state = UP_FAILED; }
static const char *answer;
static const char *key = "0123456789abcdef0123456789abcdef";
int http_fetch(const HttpReq *r, char **out, size_t *size, char *err, size_t limit)
{
    (void)err;
    (void)limit;
    if (r->post) {
        assert(!strcmp(r->url, "http://192.168.1.2:18271/install/1318"));
        assert(!strcmp(r->post, key));
        FILE *f = fopen("pc-request.txt", "r");
        char text[33] = "";
        assert(f && fread(text, 1, 32, f) == 32 && !strcmp(text, key));
        fclose(f);
    } else assert(!strcmp(r->url, "http://192.168.1.2:18271/version/1318"));
    *out = strdup(answer);
    *size = strlen(answer);
    return 200;
}
#include "ps5_update.inc"
int main(void)
{
    assert(mkdtemp(dir) && !chdir(dir));
    pc_update(false);
    assert(state == UP_NONE);
    FILE *f = fopen("pc-update.txt", "w");
    assert(f);
    fputs("192.168.1.2\n", f);
    fclose(f);
    answer = "1318 0123456789abcdef0123456789abcdef";
    pc_update(false);
    assert(state == UP_NONE);
    answer = "1319 0123456789abcdef0123456789abcdef";
    pc_update(false);
    assert(state == UP_AVAILABLE && offered == 1319);
    answer = "unavailable";
    pc_update(true);
    assert(state == UP_FAILED);
    answer = "queued";
    pc_update(true);
    assert(state == UP_DONE);
    unlink("pc-request.txt");
    unlink("pc-update.txt");
    assert(!chdir("/") && !rmdir(dir));
}
