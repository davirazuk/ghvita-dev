// ZIP for the browser edition: the usual Clone Hero package is a zip of stored or deflated files, and Emscripten
// already links zlib. Only what the game needs: the central directory, one file at a time, no ZIP64 and no
// encryption. RAR and 7-Zip still say what they are instead of failing in libarchive's stub.
#include "web_zip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "dl.h"                 // dl_mkdirs

static uint16_t u16(const unsigned char * p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const unsigned char * p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool read_at(FILE * f, long at, void * out, size_t n)
{
    return fseek(f, at, SEEK_SET) == 0 && fread(out, 1, n, f) == n;
}

// no absolute paths, no drive letters, no climbing out of the song's corner
static bool safe_name(const char * name)
{
    if (!name[0] || name[0] == '/' || name[0] == '\\' || (name[0] && name[1] == ':'))
        return false;
    for (const char * p = name; *p; p++) {
        if (p[0] == '.' && p[1] == '.' && (p == name || p[-1] == '/' || p[-1] == '\\') &&
            (p[2] == 0 || p[2] == '/' || p[2] == '\\'))
            return false;
    }
    return true;
}

static bool write_file(const char * dir, const char * name, const unsigned char * data, size_t n,
                       char * err, size_t err_size)
{
    char path[900];
    if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path))
        return true;                    // a name too long to be a song's: skipped, as libarchive's reader did
    char * slash = strrchr(path, '/');
    *slash = 0;
    dl_mkdirs(path);
    *slash = '/';
    FILE * f = fopen(path, "wb");
    if (!f) {
        snprintf(err, err_size, "can't write the song into the browser's storage");
        return false;
    }
    bool ok = n == 0 || fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0)
        ok = false;
    if (!ok)
        snprintf(err, err_size, "the browser's storage is full");
    return ok;
}

bool web_zip_extract(const char * file, const char * dir, char * err, size_t err_size)
{
    FILE * f = fopen(file, "rb");
    if (!f) {
        snprintf(err, err_size, "the download isn't there");
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    // the end record is in the last 64 KB plus its own 22 bytes
    long tail_n = size < 66000 ? size : 66000;
    unsigned char * tail = malloc((size_t)tail_n);
    bool ok = tail && read_at(f, size - tail_n, tail, (size_t)tail_n);
    long eocd = -1;
    if (ok) {
        for (long i = tail_n - 22; i >= 0; i--)
            if (!memcmp(tail + i, "PK\05\06", 4)) {
                eocd = i;
                break;
            }
        ok = eocd >= 0;
    }
    uint32_t cd_size = 0, cd_at = 0;
    int entries = 0;
    if (ok) {
        const unsigned char * e = tail + eocd;
        entries = u16(e + 10);
        cd_size = u32(e + 12);
        cd_at = u32(e + 16);
        ok = entries > 0 && cd_size > 0 && (long)cd_at + cd_size <= size;
    }
    free(tail);
    if (!ok) {
        fclose(f);
        snprintf(err, err_size, "the ZIP file is damaged (ZIP64 and encrypted packages aren't supported here)");
        return false;
    }
    unsigned char * cd = malloc(cd_size);
    ok = cd && read_at(f, (long)cd_at, cd, cd_size);
    if (!ok) {
        free(cd);
        fclose(f);
        snprintf(err, err_size, "couldn't read the ZIP's list of files");
        return false;
    }
    int made = 0;
    size_t at = 0;
    for (int i = 0; i < entries && ok; i++) {
        if (at + 46 > cd_size || memcmp(cd + at, "PK\01\02", 4))
            break;
        const unsigned char * h = cd + at;
        int method = u16(h + 10);
        uint32_t csize = u32(h + 20), usize = u32(h + 24), local = u32(h + 42);
        int nl = u16(h + 28), xl = u16(h + 30), cl = u16(h + 32);
        if (at + 46 + nl + xl + cl > cd_size)
            break;
        char name[600];
        int nn = nl < (int)sizeof(name) - 1 ? nl : (int)sizeof(name) - 1;
        memcpy(name, h + 46, (size_t)nn);
        name[nn] = 0;
        at += 46 + nl + xl + cl;
        if (nl == 0 || name[strlen(name) - 1] == '/' || !safe_name(name))
            continue;
        if (method != 0 && method != 8) {
            snprintf(err, err_size, "%s uses a ZIP method the browser can't unpack", name);
            ok = false;
            break;
        }
        unsigned char lh[30];
        if (!read_at(f, (long)local, lh, sizeof(lh)) || memcmp(lh, "PK\03\04", 4)) {
            snprintf(err, err_size, "the ZIP file is damaged");
            ok = false;
            break;
        }
        long data_at = (long)local + 30 + u16(lh + 26) + u16(lh + 28);
        unsigned char * packed = malloc(csize ? csize : 1), * plain = malloc(usize ? usize : 1);
        if (!packed || !plain || !read_at(f, data_at, packed, csize)) {
            snprintf(err, err_size, "out of memory unpacking the song");
            ok = false;
        } else if (method == 0) {
            if (usize != csize) {
                snprintf(err, err_size, "the ZIP file is damaged");
                ok = false;
            } else
                ok = write_file(dir, name, packed, usize, err, err_size);
        } else {
            z_stream z;
            memset(&z, 0, sizeof(z));
            z.next_in = packed;
            z.avail_in = csize;
            z.next_out = plain;
            z.avail_out = usize;
            if (inflateInit2(&z, -MAX_WBITS) != Z_OK) {
                snprintf(err, err_size, "couldn't start the ZIP decoder");
                ok = false;
            } else {
                int r = inflate(&z, Z_FINISH);
                if (r != Z_STREAM_END || z.total_out != usize) {
                    snprintf(err, err_size, "%s didn't unpack whole", name);
                    ok = false;
                } else
                    ok = write_file(dir, name, plain, usize, err, err_size);
                inflateEnd(&z);
            }
        }
        free(packed);
        free(plain);
        if (ok)
            made++;
    }
    free(cd);
    fclose(f);
    if (ok && !made) {
        snprintf(err, err_size, "no files in the ZIP");
        return false;
    }
    return ok;
}
