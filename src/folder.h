// An entry of a folder being listed: what kind it is, its size and its date. The Vita's list says it all itself; asked again for each, a folder of a thousand
// files was three seconds of its memory card. Elsewhere the file is asked
#ifndef FOLDER_H
#define FOLDER_H
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __vita__
#include <psp2/io/stat.h>
#endif

typedef struct {
    bool dir;
    long long size;
    long long when;             // (the later the bigger, and no more than that)
} FolderEntry;

// dir: the folder being listed, with or without its last '/'. false: "." and "..", or it's gone meanwhile
static inline bool folder_entry(const char * dir, const struct dirent * e, FolderEntry * o)
{
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
        return false;
#ifdef __vita__
    (void)dir;
    const SceDateTime * t = &e->d_stat.st_mtime;
    o->dir = SCE_S_ISDIR(e->d_stat.st_mode);
    o->size = (long long)e->d_stat.st_size;
    o->when = ((((t->year * 13LL + t->month) * 32 + t->day) * 24 + t->hour) * 60 + t->minute) * 60 + t->second;
#else
    char path[1200];
    struct stat st;
    const size_t n = strlen(dir);
    snprintf(path, sizeof(path), "%s%s%s", dir, n && dir[n - 1] == '/' ? "" : "/", e->d_name);
    if (stat(path, &st) != 0)
        return false;
    o->dir = S_ISDIR(st.st_mode);
    o->size = (long long)st.st_size;
    o->when = (long long)st.st_mtime;
#endif
    return true;
}
#endif
