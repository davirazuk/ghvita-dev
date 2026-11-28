// PC test tool: the on-device World Tour disc import, alone (src/disc.c). usage: ghvdisc DATA_DIR IMAGE.iso
// GHV_DISC_ZONES="castle hob" imports only those zones; GHV_DISC_NOBAND=1 skips the band
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "disc.h"
#include "plat.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "ext/stb_image_write.h"

static char data_dir[512];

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
    return disc_import(argv[2], progress) ? 0 : 1;
}
