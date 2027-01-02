#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "songs.h"
#include "voicefx.h"
#include "player.h"
#include "dl.h"
#include "songconv.h"
#include "folder.h"
#include "lang.h"
#include "plat.h"

int song_speed_mine, song_speed_was;

Config cfg;
static Song * songs;
static int count, cap;

static const char * part_names[PART_COUNT] = {"Guitar", "Bass", "Rhythm", "Co-op Guitar", "Keys", "Drums", "Vocals"};
static const char * part_keys[PART_COUNT] = {"guitar", "bass", "rhythm", "coop", "keys", "drums", "vocals"};
static const char * diff_names[DIFF_COUNT] = {"Easy", "Medium", "Hard", "Expert"};

static const char * const keymap_actions[KM_COUNT] = {
    "Menu: up", "Menu: down", "Menu: left", "Menu: right",
    "Confirm (Cross)", "Back (Circle)", "Square", "Triangle", "L", "R", "Start", "Select",
    "Green", "Red", "Yellow", "Blue", "Orange",
    "Yellow (two hands)", "Blue (two hands)", "Orange (two hands)",
    "Open note", "Strum down / open", "Strum up", "Star Power", "Whammy"
};

const char * keymap_action(int i)
{
    return i >= 0 && i < KM_COUNT ? keymap_actions[i] : "";
}

const char * keymap_key_name(int i)
{
    if (i < 0 || i >= KM_COUNT)
        return "?";
    const char * n = plat_key_name(cfg.key_sc[i]);
    // the short names the game's keycaps have room for
    if (!strcmp(n, "Left Shift") || !strcmp(n, "Right Shift")) return "Shift";
    if (!strcmp(n, "Left Ctrl") || !strcmp(n, "Right Ctrl")) return "Ctrl";
    if (!strcmp(n, "Left Alt") || !strcmp(n, "Right Alt")) return "Alt";
    if (!strcmp(n, "Return") || !strcmp(n, "KP Enter")) return "Enter";
    if (!strcmp(n, "Backspace")) return "Bksp";
    if (!strcmp(n, "Escape")) return "Esc";
    return n;
}

const char * part_name(int part)
{
    return part >= 0 && part < PART_COUNT ? part_names[part] : "?";
}

const char * diff_name(int diff)
{
    return diff >= 0 && diff < DIFF_COUNT ? diff_names[diff] : "?";
}

static void trim(char * s)
{
    char * e = s + strlen(s);
    while (e > s && (unsigned char)e[-1] <= ' ')
        *--e = 0;
    char * b = s;
    while (*b && (unsigned char)*b <= ' ')
        b++;
    if (b != s)
        memmove(s, b, strlen(b) + 1);
}

// "The Strokes" sorts as "strokes"
// letters and digits: digit runs compare by value, so "Track 2" sorts before "Track 10"
static int natural_cmp(const char * a, const char * b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t la = 0, lb = 0;
            while (isdigit((unsigned char)a[la])) la++;
            while (isdigit((unsigned char)b[lb])) lb++;
            int cmp;
            if (la != lb) cmp = (int)(la - lb);
            else cmp = memcmp(a, b, la < lb ? la : lb);
            if (cmp)
                return cmp;
            a += la;
            b += lb;
        } else {
            int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
            if (ca != cb) return ca - cb;
            a++;
            b++;
        }
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static void sort_key(char * out, size_t size, const char * in)
{
    if (strncasecmp(in, "the ", 4) == 0)
        in += 4;
    size_t i = 0;
    for (; in[i] && i + 1 < size; i++)
        out[i] = tolower((unsigned char)in[i]);
    out[i] = 0;
}

// room for one more; false: no memory for it (the songs so far stay)
static bool songs_grow(void)
{
    Song * more = realloc(songs, (size_t)(cap ? cap * 2 : 256) * sizeof(Song));
    if (!more) {
        plat_log("songs: no memory past %d", count);
        return false;
    }
    songs = more;
    cap = cap ? cap * 2 : 256;
    return true;
}

static bool load_song(const char * folder)
{
    char path[400];
    snprintf(path, sizeof(path), "%s/ghvita.ini", folder);
    FILE * f = fopen(path, "r");
    if (!f) {
        snprintf(path, sizeof(path), "%s/song.ini", folder);
        f = fopen(path, "r");
    }
    if (!f)
        return false;
    if (count == cap) {
        if (!songs_grow())
            return false;
    }
    Song * s = &songs[count];
    memset(s, 0, sizeof(*s));
    s->chart_ver = 1;                   // ghvita.ini without "chart =": the first converter
    snprintf(s->folder, sizeof(s->folder), "%s", folder);
    for (int i = 0; i < PART_COUNT; i++) {
        s->diff[i] = -1;
        s->part_stem[i] = -1;
    }
    char line[512];
    char part_stem_names[PART_COUNT][24];
    memset(part_stem_names, 0, sizeof(part_stem_names));
    while (fgets(line, sizeof(line), f)) {
        char * eq = strchr(line, '=');
        if (!eq || line[0] == '[')
            continue;
        *eq = 0;
        char * k = line, * v = eq + 1;
        trim(k);
        trim(v);
#define STR(key, field) else if (strcmp(k, key) == 0) snprintf(s->field, sizeof(s->field), "%s", v);
        if (0) {
        }
        STR("name", name)
        STR("artist", artist)
        STR("album", album)
        STR("genre", genre)
        STR("year", year)
        STR("charter", charter)
        STR("source", source)
#undef STR
        else if (strcmp(k, "chart") == 0)
            s->chart_ver = (int8_t)atoi(v);
        else if (strcmp(k, "song_length") == 0)
            s->length_ms = atoi(v);
        else if (strcmp(k, "preview_start_time") == 0)
            s->preview_ms = atoi(v);
        else if (strcmp(k, "instrumental") == 0)
            s->instrumental = atoi(v) != 0;
        else if (strcmp(k, "parts") == 0) {
            for (char * t = strtok(v, ","); t; t = strtok(NULL, ","))
                for (int p = 0; p < PART_COUNT; p++)
                    if (strcmp(t, part_keys[p]) == 0)
                        s->parts |= 1 << p;
        } else if (strcmp(k, "stems") == 0) {
            for (char * t = strtok(v, ","); t && s->stem_count < MAX_STEMS; t = strtok(NULL, ","))
                snprintf(s->stems[s->stem_count++], sizeof(s->stems[0]), "%s", t);
        } else if (strncmp(k, "stem_", 5) == 0) {
            int p = atoi(k + 5);
            if (p >= 0 && p < PART_COUNT)
                snprintf(part_stem_names[p], sizeof(part_stem_names[p]), "%s", v);
        } else if (strncmp(k, "diff_", 5) == 0) {
            const char * which = k + 5;
            int p = strcmp(which, "guitar") == 0 ? PART_GUITAR : strcmp(which, "bass") == 0 ? PART_BASS
                  : strcmp(which, "rhythm") == 0 ? PART_RHYTHM : strcmp(which, "guitar_coop") == 0 ? PART_COOP
                  : strcmp(which, "keys") == 0 ? PART_KEYS : strcmp(which, "drums") == 0 ? PART_DRUMS
                  : strcmp(which, "vocals") == 0 ? PART_VOCALS : -1;
            if (p >= 0)
                s->diff[p] = atoi(v);
        }
    }
    fclose(f);
    if (!s->parts || !s->stem_count)
        return false;
    for (int p = 0; p < PART_COUNT; p++)
        for (int i = 0; i < s->stem_count; i++)
            if (part_stem_names[p][0] && strcmp(part_stem_names[p], s->stems[i]) == 0)
                s->part_stem[p] = i;
    if (!s->name[0])
        snprintf(s->name, sizeof(s->name), "%s", strrchr(folder, '/') ? strrchr(folder, '/') + 1 : folder);
    sort_key(s->sort_name, sizeof(s->sort_name), s->name);
    sort_key(s->sort_artist, sizeof(s->sort_artist), s->artist);
    count++;
    return true;
}

static void (*scan_progress)(int found, const char * converting);

static bool has_ext(const char * name, const char * ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

// ------------------------------------------------------------------------------------------------ the library file
// What every folder said last time, so a library of thousands doesn't mean opening thousands of files at each start.
// A folder whose time has changed is read afresh. New songs, gone songs and a new Song layout all just rewrite it

#define LIB_MAGIC 0x3342494cu         // bump when Song's fields change meaning (2: chart_ver, 3: instrumental)

typedef struct {
    uint32_t magic, size;
} LibHead;

static Song * lib;
static int lib_n, lib_mask;
static int * lib_slots;
static bool lib_changed;
// the folders that turned out to be no song (nothing to play in them, a download cut short), kept in the library file too: they were gone through again, and the
// whole file written again for it, at every start. Looked at again once they change, or by another build
static Song * lib_not;
static int lib_not_n;
#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif

static void lib_not_song(const char * folder, long stamp)
{
    Song * more = realloc(lib_not, (size_t)(lib_not_n + 1) * sizeof(Song));
    if (!more)
        return;
    lib_not = more;
    Song * s = &lib_not[lib_not_n++];
    memset(s, 0, sizeof(*s));
    snprintf(s->folder, sizeof(s->folder), "%s", folder);
    s->stamp = stamp;
    s->added = GHV_BUILD;
    memset(s->part_stem, -1, sizeof(s->part_stem));
}

static uint32_t folder_hash(const char * s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static void lib_path(char * path, size_t size)
{
    snprintf(path, size, "%slibrary.bin", plat_data_dir());
}

static void lib_free(void)
{
    free(lib);
    free(lib_slots);
    lib = NULL;
    lib_slots = NULL;
    lib_n = 0;
}

// one song's page of the library file, as it could have been written (a card gone bad hands back anything, and the names and numbers here are
// used as they are: it crashed at every start till the file was deleted)
static bool lib_sane(const Song * s)
{
#define ENDS(f) (memchr(s->f, 0, sizeof(s->f)) != NULL)
    bool ok = ENDS(folder) && ENDS(name) && ENDS(artist) && ENDS(album) && ENDS(genre) && ENDS(year) && ENDS(charter) && ENDS(sort_name) &&
              ENDS(sort_artist) && ENDS(source) && s->folder[0] && s->stem_count >= 0 && s->stem_count <= MAX_STEMS;
    for (int i = 0; ok && i < s->stem_count; i++)
        ok = ENDS(stems[i]);
#undef ENDS
    for (int i = 0; ok && i < PART_COUNT; i++)
        ok = s->part_stem[i] >= -1 && s->part_stem[i] < s->stem_count;
    return ok;
}

static void lib_load(void)
{
    char path[400];
    lib_path(path, sizeof(path));
    FILE * f = fopen(path, "rb");
    if (!f)
        return;
    LibHead h;
    long size = 0;
    if (fread(&h, sizeof(h), 1, f) == 1 && h.magic == LIB_MAGIC && h.size == sizeof(Song)) {
        fseek(f, 0, SEEK_END);
        size = ftell(f) - (long)sizeof(h);
        fseek(f, sizeof(h), SEEK_SET);
    }
    int n = size > 0 ? (int)(size / sizeof(Song)) : 0;
    int slots = 64;
    while (slots < n * 2)
        slots *= 2;
    lib = n ? malloc(n * sizeof(Song)) : NULL;
    lib_slots = n ? malloc(slots * sizeof(int)) : NULL;
    if (lib && lib_slots && fread(lib, sizeof(Song), n, f) == (size_t)n) {
        lib_n = n;
        lib_mask = slots - 1;
        memset(lib_slots, -1, slots * sizeof(int));
        for (int i = 0; i < n; i++) {
            if (!lib_sane(&lib[i])) {
                plat_log("songs: the library file is damaged: every song read again");
                lib_free();
                break;
            }
            uint32_t at = folder_hash(lib[i].folder) & lib_mask;
            while (lib_slots[at] >= 0)
                at = (at + 1) & lib_mask;
            lib_slots[at] = i;
        }
    } else
        lib_free();
    fclose(f);
}

static const Song * lib_find(const char * folder, long stamp)
{
    if (!lib_n)
        return NULL;
    for (uint32_t at = folder_hash(folder) & lib_mask; lib_slots[at] >= 0; at = (at + 1) & lib_mask) {
        const Song * s = &lib[lib_slots[at]];
        if (strcmp(s->folder, folder) == 0)
            return s->stamp == stamp ? s : NULL;
    }
    return NULL;
}

// scores, plays and favourites have their own files and come in after this
static void lib_save(void)
{
    char path[400], fresh[410];
    lib_path(path, sizeof(path));
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    FILE * f = fopen(fresh, "wb");
    if (!f)
        return;
    LibHead h = {LIB_MAGIC, sizeof(Song)};
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && (!count || fwrite(songs, sizeof(Song), count, f) == (size_t)count) &&
              (!lib_not_n || fwrite(lib_not, sizeof(Song), (size_t)lib_not_n, f) == (size_t)lib_not_n);
    ok &= fclose(f) == 0;
    remove(path);
    if (!ok || rename(fresh, path) != 0)
        remove(fresh);
}

static bool lib_dirty;

static int by_rate(const void * a, const void * b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

// notes a second through a part's busy stretches: 8 s windows a step of 4 s apart, the one 80% of the way up
static float busyness(const Part * p)
{
    if (!p || p->note_count < 8)
        return -1;
    int first = p->notes[0].time, last = p->notes[p->note_count - 1].time;
    int nw = (last - first) / 4000000 + 1;
    float * w = calloc(nw, sizeof(float));
    if (!w)
        return -1;
    for (int i = 0; i < p->note_count; i++) {
        int k = (p->notes[i].time - first) / 4000000;
        w[k] += 1;
        if (k > 0)
            w[k - 1] += 1;
    }
    int m = 0;
    for (int i = 0; i < nw; i++)
        if (w[i] > 0)
            w[m++] = w[i] / 8;
    qsort(w, m, sizeof(float), by_rate);
    float r = m ? w[m * 8 / 10] : -1;
    free(w);
    return r;
}

void songs_guess_tiers(Song * s)
{
    if (!s || (s->guessed & 0x80))
        return;
    s->guessed = 0x80;
    lib_dirty = true;
    bool need = false;
    for (int p = 0; p < PART_COUNT; p++)
        need |= p != PART_VOCALS && (s->parts & (1 << p)) && s->diff[p] < 0;
    if (!need)
        return;
    char path[300];
    snprintf(path, sizeof(path), "%s/notes.vhc", s->folder);
    Chart * c = chart_load(path);
    if (!c)
        return;
    // matched by hand to Clone Hero charters' own tiers on the test songs (loosely: a tier is also about technique)
    static const float steps[6] = {2.2f, 3.4f, 4.6f, 5.6f, 6.8f, 8.2f};
    for (int p = 0; p < PART_COUNT; p++) {
        if (p == PART_VOCALS || !(s->parts & (1 << p)) || s->diff[p] >= 0)
            continue;
        const Part * part = chart_part(c, p, DIFF_EXPERT);
        float r = busyness(part ? part : chart_part(c, p, DIFF_HARD));
        if (r < 0)
            continue;
        if (p == PART_DRUMS)
            r -= 0.8f;          // a kit's gems come thicker for the same strain
        int t = 0;
        while (t < 6 && r >= steps[t])
            t++;
        s->diff[p] = (int8_t)t;
        s->guessed |= 1 << p;
    }
    chart_free(c);
}

void songs_flush(void)
{
    if (lib_dirty)
        lib_save();
    lib_dirty = false;
}

void songs_forget(void)
{
    char path[400];
    lib_path(path, sizeof(path));
    remove(path);
}

static bool scan_dir(const char * dir, int depth);

// a folder listed by scan_dir: what the library file has for it, or read it
static void scan_entry(const char * dir, const char * name, bool is_dir, long stamp, int depth)
{
    char path[400];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    const Song * known = is_dir ? lib_find(path, stamp) : NULL;
    if (known && !known->parts) {
        if (known->added == GHV_BUILD) {
            lib_not_song(path, stamp);
            return;
        }
        known = NULL;
    }
    if (known) {
        if (count == cap) {
            if (!songs_grow())
                return;
        }
        songs[count++] = *known;
        if (scan_progress && count % 250 == 0)
            scan_progress(count, NULL);
        return;
    }
    lib_changed = true;
    struct stat st;
    if (stat(path, &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        // a .sng copied onto the card: unpacked into a song folder of its own, then the package goes
        if (!has_ext(name, ".sng"))
            return;
        if (scan_progress)
            scan_progress(count, name);
        char out[400], err[160];
        if (songconv_install(path, dir, NULL, out, sizeof(out), err, sizeof(err))) {
            remove(path);
            if (load_song(out)) {
                songs[count - 1].added = (long)st.st_mtime;
                return;
            }
        }
        plat_log("songs: can't add %s: %s", path, err);
        return;
    }
    if (load_song(path)) {
        songs[count - 1].added = (long)st.st_mtime;
        songs[count - 1].stamp = stamp;
        if (scan_progress && count % 25 == 0)
            scan_progress(count, NULL);
    } else if (songconv_is_raw(path)) {
        // a Clone Hero song folder copied onto the card: converted where it is, once
        if (scan_progress)
            scan_progress(count, name);
        ConvOptions opt = {.in_place = true};
        char out[400], err[160];
        if (songconv_install(path, dir, &opt, out, sizeof(out), err, sizeof(err)) && load_song(path)) {
            songs[count - 1].added = (long)st.st_mtime;
            return;
        }
        plat_log("songs: can't add %s: %s", path, err);
    } else if (depth >= 2 || !scan_dir(path, depth + 1))
        lib_not_song(path, stamp);      // (one with folders in it is gone through each time: a song put into one of those doesn't show on it)
}

// (whether there are folders in it)
static bool scan_dir(const char * dir, int depth)
{
    DIR * d = opendir(dir);
    if (!d)
        return true;
    // names first (a .sng unpacked into this folder mustn't upset readdir)
    typedef struct {
        char name[256];
        bool is_dir;
        long stamp;
    } Entry;
    Entry * names = NULL;
    int n = 0, cap_names = 0;
    struct dirent * e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        if (n == cap_names) {
            Entry * more = realloc(names, (size_t)(cap_names ? cap_names * 2 : 64) * sizeof(*names));
            if (!more)
                break;
            names = more;
            cap_names = cap_names ? cap_names * 2 : 64;
        }
        Entry * en = &names[n++];
        snprintf(en->name, sizeof(en->name), "%s", e->d_name);
#ifdef __vita__
        // the Vita's listing carries the file's details: no stat for each of thousands of folders
        const SceDateTime * t = &e->d_stat.st_mtime;
        en->is_dir = SCE_S_ISDIR(e->d_stat.st_mode);
        en->stamp = (long)(((unsigned long)(t->year - 1980) << 25) | ((unsigned long)t->month << 21) |
                           ((unsigned long)t->day << 16) | (t->hour << 11) | (t->minute << 5) | (t->second >> 1));
#else
        char path[700];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        en->is_dir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        en->stamp = en->is_dir ? (long)st.st_mtime : 0;
#endif
    }
    closedir(d);
    bool folders = false;
    for (int i = 0; i < n; i++) {
        folders |= names[i].is_dir;
        scan_entry(dir, names[i].name, names[i].is_dir, names[i].stamp, depth);
    }
    free(names);
    return folders;
}

static const char * base_name(const char * folder)
{
    const char * b = strrchr(folder, '/');
    return b ? b + 1 : folder;
}

static void load_scores(void)
{
    char path[400];
    snprintf(path, sizeof(path), "%sscores.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (!f)
        return;
    // (every line against every song's name: by a number each first. A big library and a year of scores were a second of a Vita's start)
    uint32_t * is = malloc((size_t)(count + 1) * sizeof(*is));
    for (int i = 0; is && i < count; i++)
        is[i] = folder_hash(base_name(songs[i].folder));
    char line[600];
    while (fgets(line, sizeof(line), f)) {
        char * tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = 0;
        int part, diff, score, stars, percent, fc, acc = 0;
        long when = 0;      // lines from before build 52 have no time, from before 227 no accuracy
        if (sscanf(tab + 1, "%d %d %d %d %d %d %ld %d", &part, &diff, &score, &stars, &percent, &fc, &when, &acc) < 6)
            continue;
        if (part < 0 || part >= PART_COUNT || diff < 0 || diff >= DIFF_COUNT)
            continue;
        const uint32_t want = folder_hash(line);
        for (int i = 0; i < count; i++) {
            if ((!is || is[i] == want) && strcmp(base_name(songs[i].folder), line) == 0) {
                Score * b = &songs[i].best[part][diff];
                songs[i].plays++;
                if (when > songs[i].last_played)
                    songs[i].last_played = when;
                if (score > b->score) {
                    b->score = score;
                    b->stars = stars;
                    b->percent = percent;
                }
                b->fc |= fc;
                if (acc > b->acc && acc <= 1000)
                    b->acc = (uint16_t)acc;
                break;
            }
        }
    }
    free(is);
    fclose(f);
}

static void load_favs(void);

void songs_reload_player(void)
{
    for (int i = 0; i < count; i++) {
        memset(songs[i].best, 0, sizeof(songs[i].best));
        songs[i].plays = 0;
        songs[i].last_played = 0;
        songs[i].fav = false;
    }
    load_scores();
    load_favs();
}

// favourites: a line for each song's folder
static void load_favs(void)
{
    char path[400], line[300];
    snprintf(path, sizeof(path), "%sfavourites.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        for (int i = 0; i < count; i++)
            if (strcmp(base_name(songs[i].folder), line) == 0)
                songs[i].fav = true;
    }
    fclose(f);
}

void songs_set_fav(Song * s, bool fav)
{
    s->fav = fav;
    char path[400];
    snprintf(path, sizeof(path), "%sfavourites.txt", player_dir());
    FILE * f = fopen(path, "w");
    if (!f)
        return;
    for (int i = 0; i < count; i++)
        if (songs[i].fav)
            fprintf(f, "%s\n", base_name(songs[i].folder));
    fclose(f);
}

// The made-up songs earlier builds shipped (assets/starter, listed in <data>/starter.txt as they came in): gone once
// World Tour's own songs come in from the player's disc
void songs_drop_starters(void)
{
    char have_path[400], row[320];
    snprintf(have_path, sizeof(have_path), "%sstarter.txt", plat_data_dir());
    FILE * h = fopen(have_path, "r");
    if (!h)
        return;
    int gone = 0;
    while (fgets(row, sizeof(row), h)) {
        row[strcspn(row, "\r\n")] = 0;
        char * v = strchr(row, '\t');
        if (v)
            *v = 0;
        if (!row[0] || strstr(row, "..") || strchr(row, '/'))
            continue;
        char dir[600];
        snprintf(dir, sizeof(dir), "%ssongs/%s", plat_data_dir(), row);
        int i = songs_find(dir);
        if (i >= 0)
            songs_delete(i);
        else
            dl_remove_tree(dir);
        gone++;
    }
    fclose(h);
    remove(have_path);
    if (gone)
        plat_log("starter: %d made-up songs taken out (World Tour's are in)", gone);
}

// One of the disc's songs in two folders (a card's recovered FILE0000.CHK, "MC5'S" from before the names were right, and the one made since): once in the list. The one that's been played or is a
// favourite stays, else the newer. Nothing's deleted
static void twins_out(void)
{
    for (int i = 0; i < count; i++) {
        if (strncmp(songs[i].source, "ghwt:", 5))
            continue;
        for (int j = i + 1; j < count; j++) {
            if (strcmp(songs[i].source, songs[j].source))
                continue;
            const bool a = songs[i].plays || songs[i].fav, b = songs[j].plays || songs[j].fav;
            if (a && b)
                continue;
            const int out = a ? j : b ? i : songs[i].added >= songs[j].added ? j : i;
            plat_log("songs: %s is %s again: left out", base_name(songs[out].folder), songs[out == i ? j : i].name);
            memmove(&songs[out], &songs[out + 1], (size_t)(count - out - 1) * sizeof(Song));
            count--;
            if (out == i) {
                i--;
                break;
            }
            j--;
        }
    }
}

// Where songs are, without a / at the end. On a PS5 there may be two such places: the game's own folder, and the player's external drive when it's plugged in (tools/ps5/title.c finds it and says so in
// GHV_DRIVE). New ones go on the drive unless Options say otherwise ("just make a way for it to download songs on the ssd"), and both are played from. drive: that one, NULL: there's none
static const char * songs_at(bool drive)
{
    static char own[400], out[400];     // (worked out once: the downloads' threads ask too)
    static volatile bool known;
    if (!known) {
        char a[400] = "", b[400];
        snprintf(b, sizeof(b), "%ssongs", plat_data_dir());
#ifdef GHV_PS5
        if (getenv("GHV_DRIVE"))
            snprintf(a, sizeof(a), "%s/songs", getenv("GHV_DRIVE"));
#endif
        memcpy(own, b, sizeof(own)), memcpy(out, a, sizeof(out));
        known = true;
    }
    return !drive ? own : out[0] ? out : NULL;
}

bool songs_drive(void)
{
    return songs_at(true) != NULL;
}

const char * songs_dir(void)
{
    const char * d = cfg.songs_here ? NULL : songs_at(true);
    return d ? d : songs_at(false);
}

const char * songs_dir_other(void)
{
    return songs_dir() == songs_at(false) ? songs_at(true) : songs_at(false);
}

int songs_scan(void (*progress)(int found, const char * converting))
{
    scan_progress = progress;
    count = 0;
    songs_at(false);
    lib_load();
    lib_changed = false;
    int known = lib_n;
    lib_not_n = 0;
    scan_dir(songs_at(false), 0);
    if (songs_at(true)) {
        const int before = count;
        scan_dir(songs_at(true), 0);
        plat_log("songs: %d of them on the external drive, %s", count - before, songs_at(true));
    }
#ifdef GHV_PS5
    // (the game's own folder can't be written there, its data is somewhere else: the songs sent into the folder are played from where they are - tools/ps5/title.c)
    if (getenv("GHV_MORE_SONGS"))
        scan_dir(getenv("GHV_MORE_SONGS"), 0);
#endif
    lib_free();
    for (int i = 0; i < count; i++) {
        memset(songs[i].best, 0, sizeof(songs[i].best));
        songs[i].plays = 0;
        songs[i].last_played = 0;
        songs[i].fav = false;
    }
    if (lib_changed || known != count + lib_not_n)
        lib_save();
    load_scores();
    load_favs();
    twins_out();
    songs_sort(cfg.sort);
    plat_log("songs: %d", count);
    return count;
}

int songs_find(const char * folder)
{
    for (int i = 0; i < count; i++)
        if (strcmp(songs[i].folder, folder) == 0)
            return i;
    return -1;
}

int songs_add(const char * folder)
{
    int old = songs_find(folder);
    if (old >= 0) {
        // installed again over itself: read afresh
        memmove(&songs[old], &songs[old + 1], (count - old - 1) * sizeof(Song));
        count--;
    }
    if (!load_song(folder))
        return -1;
    songs[count - 1].added = (long)time(NULL);
    songs_sort(cfg.sort);
    plat_log("songs: added %s (%d now)", folder, count);
    return songs_find(folder);
}

// "AC/DC" and "ac-dc" alike
static void match_key(char * out, size_t size, const char * in)
{
    size_t k = 0;
    if (strncasecmp(in, "the ", 4) == 0)
        in += 4;
    for (; *in && k + 1 < size; in++)
        if (isalnum((unsigned char)*in) || (unsigned char)*in >= 0x80)
            out[k++] = (char)tolower((unsigned char)*in);
    out[k] = 0;
}

// The library's name/artist match keys, hashed once (songs_have ran match_key over every song for every search result:
// the download screen's list re-marks on each page and job, and with a big library the Vita froze on it). Rebuilt when
// the list moves (its length, its memory, or a sort/add/delete: songs_gen)
static unsigned songs_gen;
static uint32_t * have_hash;            // per song: name key hash, artist key hash
static int have_n = -1, have_cap;
static const Song * have_at;
static unsigned have_gen;

static uint32_t key_hash(const char * k)
{
    uint32_t h = 2166136261u;
    for (; *k; k++)
        h = (h ^ (unsigned char)*k) * 16777619u;
    return h;
}

static bool have_cache(void)
{
    if (have_n == count && have_at == songs && have_gen == songs_gen)
        return true;
    if (count > have_cap) {
        uint32_t * h = realloc(have_hash, (size_t)count * 2 * sizeof(uint32_t));
        if (!h)
            return false;
        have_hash = h;
        have_cap = count;
    }
    char x[96];
    for (int i = 0; i < count; i++) {
        match_key(x, sizeof(x), songs[i].name);
        have_hash[i * 2] = key_hash(x);
        match_key(x, sizeof(x), songs[i].artist);
        have_hash[i * 2 + 1] = key_hash(x);
    }
    have_n = count;
    have_at = songs;
    have_gen = songs_gen;
    return true;
}

int songs_have(const char * source, const char * artist, const char * name)
{
    char a[96], n[96], x[96];
    match_key(a, sizeof(a), artist ? artist : "");
    match_key(n, sizeof(n), name ? name : "");
    bool cached = have_cache();
    uint32_t ha = key_hash(a), hn = key_hash(n);
    int have = 0;
    for (int i = 0; i < count && have < 2; i++) {
        if (source && source[0] && strcmp(songs[i].source, source) == 0)
            have = 2;
        else if (!have) {
            if (cached && (have_hash[i * 2] != hn || have_hash[i * 2 + 1] != ha))
                continue;
            match_key(x, sizeof(x), songs[i].name);
            if (strcmp(x, n) != 0)
                continue;
            match_key(x, sizeof(x), songs[i].artist);
            if (strcmp(x, a) == 0)
                have = 1;
        }
    }
    return have;
}

void songs_delete(int index)
{
    if (index < 0 || index >= count)
        return;
    plat_log("songs: deleted %s", songs[index].folder);
    dl_remove_tree(songs[index].folder);
    memmove(&songs[index], &songs[index + 1], (count - index - 1) * sizeof(Song));
    count--;
    songs_gen++;
}

int songs_count(void)
{
    return count;
}

// how much the songs on this device take. Walking the tree is slow on a memory card, so keep it until the library
// changes (an install or a delete moves count, and songs_scan rebuilds it).
static long long songs_bytes = -1;
static int songs_bytes_at = -1;

static long long walk_bytes(const char * dir, int depth)
{
    // A link loop or a truncated child path must never walk the same folder forever.
    if (depth > 48)
        return 0;
    long long total = 0;
    DIR * d = opendir(dir);
    if (!d)
        return 0;
    struct dirent * e;
    while ((e = readdir(d))) {
        FolderEntry fe;
        if (!folder_entry(dir, e, &fe))
            continue;
        if (fe.dir) {
            char path[600];
            int len = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            if (len > 0 && (size_t)len < sizeof(path))
                total += walk_bytes(path, depth + 1);
        } else
            total += fe.size;
    }
    closedir(d);
    return total;
}

static volatile bool walking;

static int walk_worker(void * arg)
{
    const int at = (int)(intptr_t)arg;
    const long long all = walk_bytes(songs_at(false), 0) + (songs_at(true) ? walk_bytes(songs_at(true), 0) : 0);
    songs_bytes = all, songs_bytes_at = at;
    walking = false;
    return 0;
}

// (-1: being gone through. Six hundred folders of a card's in the frame the downloads' screen opened: it stood still for ten seconds)
long long songs_total_bytes(void)
{
    static long long said = -1;         // (what it was till it's known afresh)
    if (walking)
        return said;
    if (songs_bytes < 0 || songs_bytes_at != count) {
        walking = true;
#ifndef __EMSCRIPTEN__
        if (plat_thread("sizes", walk_worker, (void *)(intptr_t)count, PLAT_BACKGROUND))
            return said;
#endif
        walk_worker((void *)(intptr_t)count);
    }
    return said = songs_bytes;
}

Song * songs_get(int index)
{
    lang_names(NAMES_SONGS, songs, (size_t)count * sizeof(Song));      // (a song called Easy is called that in any language)
    return index >= 0 && index < count ? &songs[index] : NULL;
}

static int by_title(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = natural_cmp(x->sort_name, y->sort_name);
    return c ? c : natural_cmp(x->sort_artist, y->sort_artist);
}

static int by_artist(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = natural_cmp(x->sort_artist, y->sort_artist);
    return c ? c : natural_cmp(x->sort_name, y->sort_name);
}

static int by_album(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = natural_cmp(x->album, y->album);
    return c ? c : by_artist(a, b);
}

static int by_year(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = atoi(x->year) - atoi(y->year);
    return c ? c : by_artist(a, b);
}

static int by_genre(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = natural_cmp(x->genre, y->genre);
    return c ? c : by_artist(a, b);
}

static int by_charter(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = natural_cmp(x->charter, y->charter);
    return c ? c : by_artist(a, b);
}

// how hard the part you last played is, easiest first
static int by_hard(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = x->diff[cfg.last_part] - y->diff[cfg.last_part];
    return c ? c : by_artist(a, b);
}

static int by_length(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = x->length_ms - y->length_ms;
    return c ? c : by_artist(a, b);
}

// the newest first
static int by_new(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    return x->added != y->added ? (x->added < y->added ? 1 : -1) : by_artist(a, b);
}

// the most played first
static int by_plays(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    int c = y->plays - x->plays;
    return c ? c : by_artist(a, b);
}

// the latest played first; never played at the end, by artist
static int by_recent(const void * a, const void * b)
{
    const Song * x = a, * y = b;
    if (x->last_played != y->last_played)
        return x->last_played < y->last_played ? 1 : -1;
    return by_artist(a, b);
}

void songs_sort(int mode)
{
    static int (* const cmp[SORT_COUNT])(const void *, const void *) = {
        by_title, by_artist, by_album, by_year, by_genre, by_charter, by_hard, by_length, by_new, by_plays, by_recent,
    };
    songs_gen++;
    if (count)
        qsort(songs, count, sizeof(Song), cmp[mode >= 0 && mode < SORT_COUNT ? mode : SORT_ARTIST]);
}

const char * sort_name(int mode)
{
    static const char * const names[SORT_COUNT] = {"Title", "Artist", "Album", "Year", "Genre", "Charter", "How hard", "Length",
                                                   "Newest", "Most played", "Recently played"};
    return names[mode >= 0 && mode < SORT_COUNT ? mode : SORT_ARTIST];
}

void songs_group(const Song * s, int mode, char * out, size_t size)
{
    const char * key = mode == SORT_TITLE ? s->sort_name : mode == SORT_ARTIST ? s->sort_artist : NULL;
    int n;
    switch (mode) {
    case SORT_ALBUM: snprintf(out, size, "%s", s->album[0] ? s->album : "No album"); return;
    case SORT_GENRE: snprintf(out, size, "%s", s->genre[0] ? s->genre : "No genre"); return;
    case SORT_CHARTER: snprintf(out, size, "%s", s->charter[0] ? s->charter : "Unknown charter"); return;
    case SORT_YEAR:
        n = atoi(s->year);
        if (n)
            snprintf(out, size, "%d0s", n / 10);
        else
            snprintf(out, size, "No year");
        return;
    case SORT_HARD:
        n = s->diff[cfg.last_part];
        if (n >= 0)
            snprintf(out, size, "Tier %d", n);
        else
            snprintf(out, size, "Untiered");
        return;
    case SORT_LENGTH: snprintf(out, size, "%d min", s->length_ms / 60000); return;
    case SORT_NEW: snprintf(out, size, "%s", ""); return;
    case SORT_PLAYS: snprintf(out, size, "%d plays", s->plays); return;
    case SORT_RECENT: {
        // headings by how long ago
        long ago = s->last_played ? (long)time(NULL) - s->last_played : -1;
        snprintf(out, size, "%s", ago < 0 ? "Not played yet" : ago < 86400 ? "Today" : ago < 7 * 86400 ? "This week"
                                  : ago < 31 * 86400 ? "This month" : "Earlier");
        return;
    }
    }
    unsigned char c = key && key[0] ? (unsigned char)key[0] : '#';
    if (c >= 'a' && c <= 'z')
        snprintf(out, size, "%c", c - 32);
    else
        snprintf(out, size, c >= 0x80 ? "Other" : "#");
}

void songs_save_score(Song * s, int part, int diff, Score score)
{
    Score * b = &s->best[part][diff];
    if (score.score > b->score) {
        b->score = score.score;
        b->stars = score.stars;
        b->percent = score.percent;
    }
    b->fc |= score.fc;
    if (score.acc > b->acc)
        b->acc = score.acc;
    char path[400];
    snprintf(path, sizeof(path), "%sscores.txt", player_dir());
    FILE * f = fopen(path, "a");
    if (!f)
        return;
    long now = (long)time(NULL);
    fprintf(f, "%s\t%d %d %d %d %d %d %ld %d\n", base_name(s->folder), part, diff, score.score, score.stars, score.percent,
            score.fc, now, score.acc);
    fclose(f);
    s->last_played = now;
}

int songs_history(const Song * s, int part, int diff, Played * out, int max)
{
    char path[400];
    snprintf(path, sizeof(path), "%sscores.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (!f || max <= 0) {
        if (f)
            fclose(f);
        return 0;
    }
    const char * name = base_name(s->folder);
    char line[600];
    int n = 0;          // a ring of the newest max, unrolled at the end
    while (fgets(line, sizeof(line), f)) {
        char * tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = 0;
        if (strcmp(line, name))
            continue;
        int p, d, score, stars, percent, fc;
        long when = 0;
        if (sscanf(tab + 1, "%d %d %d %d %d %d %ld", &p, &d, &score, &stars, &percent, &fc, &when) < 6 || p != part ||
            d != diff)
            continue;
        Played * e = &out[n % max];
        e->score.score = score;
        e->score.stars = (uint8_t)stars;
        e->score.percent = (uint8_t)percent;
        e->score.fc = (uint8_t)fc;
        e->when = when;
        n++;
    }
    fclose(f);
    if (n > max) {
        Played tmp[64];
        int k = max > 64 ? 64 : max;
        for (int i = 0; i < k; i++)
            tmp[i] = out[(n + i) % max];
        memcpy(out, tmp, sizeof(Played) * k);
        n = k;
    }
    return n;
}

// ------------------------------------------------------------------------------------------------------- settings

void config_defaults(void)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.speed = 11;             // (Guitar Hero 3's own, by difficulty: the user, 2027-01-01: "make all the new stuff the default". It was 5)
    cfg.hw_latency = true;      // (a settings file from before it was: on only where no offset was calibrated)
    cfg.haptics = 1;            // (a phone's light tick on each fret: there's nothing under the finger to feel otherwise)
    cfg.song_speed = 100;
    cfg.hit_window = 4;         // (Guitar Hero 3's own)
    cfg.frame_rate = 60;
    cfg.fps_cap = 60;
    cfg.render_scale = 100;
    cfg.vsync = true;
    cfg.hit_ratings = 1;                // PERFECT / GREAT / GOOD / MISS over the strikeline (World Tour's own HUD hides them)
    cfg.hw_length = 1;
    snprintf(cfg.highway, sizeof(cfg.highway), "own");      // World Tour: the guitarist's own highway
    snprintf(cfg.venue, sizeof(cfg.venue), "song");
    cfg.tilt = true;
    cfg.keep_singing = true;
    cfg.voice_style = VOICE_RAW;
    cfg.voice_level = 3;
    cfg.easy_sustains = true;
    cfg.highway_alpha = 10;
    cfg.venue_light = 10;
    cfg.music_vol = 10;
    cfg.sfx_vol = 8;
    cfg.crowd_vol = 5;
    cfg.flat_notes = false;
    cfg.rival = 1;     // notes facing you: they read better than lying on the neck
    cfg.note_size = 2;          // big: a phone's and a Vita's screen are small
    cfg.touch_frets = 1;        // two hands, as the keyboard's A S | J K L
    cfg.sp_refill = true;       // (only the first three games and Rocks the 80s don't fill it while it's on; World Tour and all after it do. Davi: "its changed in other games")
    cfg.ui_style = 2;           // the new menus are the default (the user, 2026-12-19: "make this menu the new default")
    cfg.band_pictures = false;  // the band in 3D, as World Tour's (the user, 2026-11-27: the flat pictures aren't it)
    cfg.last_diff = DIFF_MEDIUM;
    cfg.sing_diff = DIFF_MEDIUM;    // singing along judges the voice at Medium, not at the instrument's own
    plat_keys_default(cfg.key_sc, KM_COUNT);      // the keyboard's own defaults on this device
}

void config_load(void)
{
    config_defaults();
    int look = 0, notes_look = 0, old_flash = 0, defaults2 = 0, ratings3 = 0, menus2 = 0;
    bool flat = false;   // notes_look: settings saved since notes face you by default
    bool speed_gh3 = false, speed_set = false, hw_latency_said = false, window_gh3 = false, pics2 = false, pics3 = false, pics4 = false, hw_axel = false, hw_own = false;
    char path[400];
    snprintf(path, sizeof(path), "%ssettings.txt", player_dir());
    FILE * f = fopen(path, "r");
    if (!f)
        return;
    cfg.setup = 2;              // (a file from before the first start asked anything)
    char line[400];
    while (fgets(line, sizeof(line), f)) {
        char * eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        char * k = line, * v = eq + 1;
        trim(k);
        trim(v);
        int n = atoi(v);
        if (strncmp(k, "key_", 4) == 0) {
            // a remapped keyboard key: key_0 .. key_(KM_COUNT-1), as a scancode
            int a = -1;
            if (sscanf(k, "key_%d", &a) == 1 && a >= 0 && a < KM_COUNT)
                cfg.key_sc[a] = n >= 0 && n < 1024 ? n : 0;
        } else if (strcmp(k, "speed") == 0)
            cfg.speed = n < 1 ? 1 : n > 11 ? 11 : n;
        else if (strcmp(k, "speed_gh3") == 0)
            speed_gh3 = true;
        else if (strcmp(k, "board_look") == 0)
            look = n;
        else if (strcmp(k, "notes_look") == 0)
            notes_look = n;
        else if (strcmp(k, "highway") == 0)
            snprintf(cfg.highway, sizeof(cfg.highway), "%s", v);
        else if (strcmp(k, "venue") == 0)
            snprintf(cfg.venue, sizeof(cfg.venue), "%s", v);
        else if (strcmp(k, "camera") == 0)
            cfg.camera = n < 0 ? 0 : n > 4 ? 4 : n;
        else if (strcmp(k, "highway_alpha") == 0)
            cfg.highway_alpha = n < 0 ? 0 : n > 10 ? 10 : n;
        else if (strcmp(k, "venue_light") == 0)
            cfg.venue_light = n < 0 ? 0 : n > 10 ? 10 : n;
        else if (strcmp(k, "flashes") == 0)
            cfg.flashes = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "no_popups") == 0)
            cfg.no_popups = n != 0;
        else if (strcmp(k, "timing_bar") == 0)
            cfg.timing_bar = n != 0;
        else if (strcmp(k, "hit_windows") == 0)
            cfg.hit_windows = n != 0;
        else if (strcmp(k, "live_stats") == 0)
            cfg.live_stats = n != 0;
        else if (strcmp(k, "no_ghost") == 0)
            cfg.no_ghost = n != 0;
        else if (strcmp(k, "light_fx") == 0)
            cfg.light_fx = n != 0;
        else if (strcmp(k, "cut_style") == 0)
            cfg.cut_style = n == 1;
        else if (strcmp(k, "still_camera") == 0)
            cfg.still_camera = n != 0;
        else if (strcmp(k, "frame_rate") == 0)
            cfg.frame_rate = n == 30 ? 30 : 60;
        else if (strcmp(k, "render_scale") == 0)
            cfg.render_scale = n == 50 || n == 75 ? n : 100;
        else if (strcmp(k, "fps_cap") == 0) {
            cfg.fps_cap = n == 0 || (n > 30 && n <= 500) ? n : 60;
            if (n == 30)
                cfg.frame_rate = 30;        // (from when that was a cap of its own)
        }
        else if (strcmp(k, "vsync") == 0)
            cfg.vsync = n != 0;
        else if (strcmp(k, "gem_style") == 0)
            old_flash |= (n == 1) << 0;     // the old Flash note style: its rules carry over as the engine
        else if (strcmp(k, "flash_rules") == 0)
            old_flash |= (n != 0) << 1;
        else if (strcmp(k, "backdrop") == 0)
            cfg.backdrop = n >= 0 && n <= 2 ? n : 0;
        else if (strcmp(k, "hit_ratings") == 0)
            cfg.hit_ratings = n >= 0 && n <= 2 ? n : 1;
        else if (strcmp(k, "hw_length") == 0)
            cfg.hw_length = n >= 0 && n <= 2 ? n : 1;
        else if (strcmp(k, "sudden_death") == 0)
            cfg.sudden_death = n != 0;
        else if (strcmp(k, "hard_rock") == 0)
            cfg.hard_rock = n != 0;
        else if (strcmp(k, "taps") == 0)
            cfg.taps = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "ui_style") == 0)
            cfg.ui_style = n == 2 ? 2 : 0;
        else if (strcmp(k, "hud_style") == 0)
            cfg.hud_style = n == 1;
        else if (strcmp(k, "st_look") == 0)
            ;                   // (Stage Tour's highway: gone - the user: "lets just keep gh highway")
        else if (strcmp(k, "arcade") == 0)
            cfg.arcade = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "engine") == 0) {
            cfg.engine = n == 1;
            old_flash = -1;
        }
        else if (strcmp(k, "lang") == 0)
            snprintf(cfg.lang, sizeof(cfg.lang), "%s", strcmp(v, "auto") ? v : "");
        else if (strcmp(k, "mic") == 0)
            snprintf(cfg.mic, sizeof(cfg.mic), "%s", v);
        else if (strcmp(k, "no_updates") == 0)
            cfg.no_updates = n != 0;
        else if (strcmp(k, "setup") == 0)
            cfg.setup = n;
        else if (strcmp(k, "keep_singing") == 0)
            cfg.keep_singing = n != 0;
        else if (strcmp(k, "voice_mix") == 0)        // "voice_style" was this before As recorded: not read, so
            cfg.voice_style = n < 0 || n >= VOICE_STYLES ? VOICE_RAW : n;   // everyone starts from As recorded
        else if (strcmp(k, "voice_level") == 0)
            cfg.voice_level = n < 0 || n > 5 ? 3 : n;
        else if (strcmp(k, "metronome") == 0)
            cfg.metronome = n != 0;
        else if (strcmp(k, "song_speed") == 0)
            cfg.song_speed = n < 50 ? 50 : n > 150 ? 150 : n / 5 * 5;
        else if (strcmp(k, "speed_set") == 0)
            speed_set = true;
        else if (strcmp(k, "hit_window") == 0)
            cfg.hit_window = n < 0 ? 0 : n > 5 ? 5 : n;
        else if (strcmp(k, "rival") == 0)
            cfg.rival = n < 0 ? 0 : n > 3 ? 3 : n;
        else if (strcmp(k, "vanish") == 0)
            cfg.vanish = n != 0;
        else if (strcmp(k, "no_miss_sound") == 0)
            cfg.no_miss_sound = n != 0;
        else if (strcmp(k, "no_rear_whammy") == 0)
            cfg.no_rear_whammy = n != 0;
        else if (strcmp(k, "no_bend") == 0)
            cfg.no_bend = n != 0;
        else if (strcmp(k, "no_countdown") == 0)
            cfg.no_countdown = n != 0;
        else if (strcmp(k, "stage_screens") == 0)
            cfg.stage_screens = n != 0;
        else if (strcmp(k, "cup_skin") == 0)
            cfg.cup_skin = n ? 1 : 0;
        else if (strcmp(k, "no_lyrics") == 0)
            cfg.no_lyrics = n != 0;
        else if (strcmp(k, "sp_refill") == 0)
            cfg.sp_refill = n != 0;
        else if (strcmp(k, "spam_help") == 0)
            cfg.spam_help = n != 0;
        else if (strcmp(k, "auto_repress") == 0)
            cfg.auto_repress = n != 0;
        else if (strcmp(k, "flat_notes") == 0)
            flat = n != 0;
        else if (strcmp(k, "no_wobble") == 0)
            cfg.no_wobble = n != 0;
        else if (strcmp(k, "fire") == 0)
            cfg.fire = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "note_size") == 0)
            cfg.note_size = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "no_crowd") == 0)
            cfg.no_crowd = n != 0;
        else if (strcmp(k, "no_vignette") == 0)
            cfg.no_vignette = n != 0;
        else if (strcmp(k, "no_menu_music") == 0)
            cfg.no_menu_music = n != 0;
        else if (strcmp(k, "no_progress") == 0)
            cfg.no_progress = n != 0;
        else if (strcmp(k, "no_count_in") == 0)
            cfg.no_count_in = n != 0;
        else if (strcmp(k, "easy_sustains") == 0)
            cfg.easy_sustains = n != 0;
        else if (strcmp(k, "double_kick") == 0)
            cfg.double_kick = n != 0;
        else if (strcmp(k, "five_pads") == 0)
            cfg.five_pads = n != 0;
        else if (strcmp(k, "touch_frets") == 0)
            cfg.touch_frets = 0;                                // the old layouts: one hand to start
        else if (strcmp(k, "strum") == 0)
            cfg.strum = n != 0;
        else if (strcmp(k, "defaults2") == 0)
            defaults2 = n;
        else if (strcmp(k, "ratings3") == 0)
            ratings3 = n;
        else if (strcmp(k, "menus2") == 0)
            menus2 = n;
        else if (strcmp(k, "touch_hands") == 0)
            cfg.touch_frets = n == 0 ? 0 : 1;           // (thumbs, 2, became two hands)
        else if (strcmp(k, "no_band") == 0)
            cfg.no_band = atoi(v) != 0;
        else if (strcmp(k, "band_pictures") == 0)
            cfg.band_pictures = atoi(v) != 0;
        else if (strcmp(k, "pics2") == 0)
            pics2 = true;
        else if (strcmp(k, "pics3") == 0)
            pics3 = true;
        else if (strcmp(k, "pics4") == 0)
            pics4 = true;
        else if (strcmp(k, "hw_axel") == 0)
            hw_axel = true;
        else if (strcmp(k, "window_kept") == 0)
            cfg.window_kept = n;
        else if (strcmp(k, "own_ms") == 0)
            cfg.own_ms = n < -60 ? -60 : n > 60 ? 60 : n;
        else if (strcmp(k, "own_on") == 0)
            cfg.own_on = n != 0;
        else if (strcmp(k, "window_gh3") == 0)
            window_gh3 = true;
        else if (strcmp(k, "hw_own") == 0)
            hw_own = true;
        else if (strcmp(k, "stage_only") == 0)
            cfg.stage_only = atoi(v) != 0;
        else if (strncmp(k, "band_hue", 8) == 0 && k[8] >= '0' && k[8] <= '3' && !k[9])
            cfg.band_hue[k[8] - '0'] = atoi(v) < 0 ? 0 : atoi(v) > 8 ? 8 : atoi(v);
        else if (strncmp(k, "band_hair", 9) == 0 && k[9] >= '0' && k[9] <= '3' && !k[10])
            cfg.band_hair[k[9] - '0'] = atoi(v) < 0 ? 0 : atoi(v) > 9 ? 9 : atoi(v);
        else if (strncmp(k, "rocker", 6) == 0 && k[6] >= '0' && k[6] <= '3' && k[7] == '_') {
            // rockerN_name, rockerN_moves, rockerN_partK, rockerN_colK
            int r = k[6] - '0';
            const char * f = k + 8;
            if (!strcmp(f, "name"))
                snprintf(cfg.rocker_name[r], sizeof(cfg.rocker_name[r]), "%s", v);
            else if (!strcmp(f, "moves"))
                snprintf(cfg.rocker_moves[r], sizeof(cfg.rocker_moves[r]), "%s", v);
            else if (!strncmp(f, "part", 4) && f[4] >= '0' && f[4] <= '6' && !f[5])
                snprintf(cfg.rocker_part[r][f[4] - '0'], 16, "%s", strcmp(v, "-") ? v : "");
            else if (!strncmp(f, "col", 3) && f[3] >= '0' && f[3] <= '6' && !f[4])
                cfg.rocker_col[r][f[3] - '0'] = atoi(v) < 0 ? 0 : atoi(v) > 10 ? 10 : atoi(v);
        } else if (strncmp(k, "band_inst", 9) == 0 && k[9] >= '0' && k[9] <= '3' && !k[10])
            cfg.band_inst[k[9] - '0'] = atoi(v) < 0 ? 0 : atoi(v) > 8 ? 8 : atoi(v);
        else if (strncmp(k, "band_pick", 9) == 0 && k[9] >= '0' && k[9] <= '3' && !k[10])
            snprintf(cfg.band_pick[k[9] - '0'], sizeof(cfg.band_pick[0]), "%s", strcmp(v, "song") ? v : "");
        else if (strcmp(k, "sing_along") == 0)
            cfg.sing_along = atoi(v) != 0;
        else if (strcmp(k, "sing_diff") == 0) {
            int d = atoi(v);
            cfg.sing_diff = d < 0 ? DIFF_MEDIUM : d > DIFF_EXPERT ? DIFF_EXPERT : d;
        }
        else if (strcmp(k, "offset_ms") == 0)
            cfg.offset_ms = n;
        else if (strcmp(k, "video_ms") == 0)
            cfg.video_ms = n < -300 ? -300 : n > 300 ? 300 : n;  // (sound behind the picture: a negative offset is right)
        else if (strcmp(k, "haptics") == 0)
            cfg.haptics = n < 0 ? 0 : n > 2 ? 2 : n;
        else if (strcmp(k, "shrink_new") == 0)
            cfg.shrink_new = n != 0;
        else if (strcmp(k, "songs_here") == 0)
            cfg.songs_here = n != 0;
        else if (strcmp(k, "hw_latency") == 0) {
            cfg.hw_latency = n != 0;
            hw_latency_said = true;
        }
        else if (strcmp(k, "layout") == 0)
            cfg.layout = n;
        else if (strcmp(k, "drum_layout") == 0)
            cfg.drum_layout = n < 0 || n > 2 ? 0 : n;
        else if (strcmp(k, "drum_hits") == 0)
            cfg.drum_hits = n != 0;
        else if (strcmp(k, "tilt") == 0)
            cfg.tilt = n;
        else if (strcmp(k, "nofail") == 0)
            cfg.nofail = n;
        else if (strcmp(k, "music_vol") == 0)
            cfg.music_vol = n;
        else if (strcmp(k, "sfx_vol") == 0)
            cfg.sfx_vol = n;
        else if (strcmp(k, "crowd_vol") == 0)
            cfg.crowd_vol = n;
        else if (strcmp(k, "lefty") == 0)
            cfg.lefty = n;
        else if (strcmp(k, "show_fps") == 0)
            cfg.show_fps = n;
        else if (strcmp(k, "last_part") == 0)
            cfg.last_part = n;
        else if (strcmp(k, "last_diff") == 0)
            cfg.last_diff = n;
        else if (strcmp(k, "sort") == 0)
            cfg.sort = n;
        else if (strcmp(k, "last_song") == 0)
            snprintf(cfg.last_song, sizeof(cfg.last_song), "%s", v);
    }
    // one-time move to the 3D band (World Tour's look; Options > Band look still offers the pictures)
    (void)pics2;
    if (!pics3)
        cfg.band_pictures = false;
    // (and in a browser once more, from when it began on the pictures of the band there: it did this every time the page was opened, so Cardboard and the band's camera were forgotten)
    (void)pics4;
#ifdef __EMSCRIPTEN__
    if (!pics4)
        cfg.band_pictures = cfg.stage_only = false;
#endif
    if (old_flash == 3)
        cfg.engine = 1;
    // settings from before "Apply hardware latency": on only where no offset was calibrated (a calibrated one already
    // has the hardware's latency in it, and would count it twice)
    if (!hw_latency_said)
        cfg.hw_latency = cfg.offset_ms == 0;
    fclose(f);
    {
        // a key saved as none (every key 0 in the players' own files - written where there's no keyboard - so the
        // prompts read "Unbound" and the keys did nothing; the user: "fix UNBOUND issue"): its default back
        int def[KM_COUNT];
        plat_keys_default(def, KM_COUNT);
        for (int a = 0; a < KM_COUNT; a++)
            if (cfg.key_sc[a] <= 0)
                cfg.key_sc[a] = def[a];
    }
    // L or R on a song's screen changed the speed of every song from then on, and they're frets on a controller: a run of songs at 105% with nobody having asked for it ("timing not right yet" - the user,
    // and it wasn't). One left from then is taken off, once; what's set in the Options since stays
    if (!speed_set && cfg.song_speed != 100)
        song_speed_was = cfg.song_speed, cfg.song_speed = 100;
    if (!cfg.own_on)                    // (1342 and 1343 learned it without being asked: gone)
        cfg.own_ms = 0;
    // the note speed's default was 5: Guitar Hero 3's now, once (any other was picked by somebody, and stays)
    static const int given[4] = {4, 5, 6, 7};           // (what the first start gave out, by how good they said they were)
    if (!speed_gh3 && (cfg.speed == 5 || (cfg.setup == 1 && cfg.speed == given[cfg.last_diff & 3])))
        cfg.speed = 11;
    // the timing window's default was Normal: Guitar Hero 3's now, once (one picked after that stays, Normal too)
    if (!window_gh3 && cfg.hit_window == 0)
        cfg.hit_window = 4;
    // notes lying on the neck were the default before: a file from then gets them facing you, once; after that it's
    // whatever the player picked
    cfg.flat_notes = notes_look ? flat : false;
    // a settings file from before the board matched World Tour still names the old default: move it on, once
    if (!look && strcmp(cfg.highway, "classic") == 0)
        snprintf(cfg.highway, sizeof(cfg.highway), "judy");
    // and judy's, the default till World Tour's own screen showed axel's: moved on, once (a pick made after stays)
    if (!hw_axel && strcmp(cfg.highway, "judy") == 0)
        snprintf(cfg.highway, sizeof(cfg.highway), "axel");
    // and every old default (classic, judy, axel: the public builds had only classic) to World Tour's way, the
    // guitarist's own highway, once
    if (!hw_own && (!strcmp(cfg.highway, "classic") || !strcmp(cfg.highway, "judy") || !strcmp(cfg.highway, "axel")))
        snprintf(cfg.highway, sizeof(cfg.highway), "own");
    if (!look)
        cfg.sing_along = false;     // lyrics over the top of the picture when you aren't singing: only if asked for
    plat_log("settings: %s (strum %d)", path, cfg.strum);
    if (!defaults2) {
        // big notes and the two-handed touch layout became the defaults: a file from before gets them, once
        cfg.note_size = 2;
        cfg.touch_frets = 1;
    }
    if (!menus2)
        cfg.ui_style = 2;       // a file from before the new menus were the default: move to them once
    if (!ratings3)
        cfg.hit_ratings = 1;        // 757 hid PERFECT / GREAT / MISS: bring the ratings back, once, for old settings too
}

bool cfg_borrowed;

void (*config_before_save)(Config * c);
static void config_save_now(void);

void config_save(void)
{
    if (!config_before_save) {
        config_save_now();
        return;
    }
    Config keep = cfg;
    config_before_save(&cfg);
    config_save_now();
    cfg = keep;
}

static void config_save_now(void)
{
    if (cfg_borrowed)
        return;                 // a replay's settings stand in: yours are kept as they were
    char path[400], tmp[410];
    snprintf(path, sizeof(path), "%ssettings.txt", player_dir());
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "speed = %d\nhighway = %s\noffset_ms = %d\nlayout = %d\ntilt = %d\nnofail = %d\nmusic_vol = %d\n"
               "sfx_vol = %d\ncrowd_vol = %d\nlefty = %d\nshow_fps = %d\nlast_part = %d\nlast_diff = %d\nsort = %d\n"
               "last_song = %s\nvenue = %s\nno_band = %d\nsing_along = %d\ndrum_layout = %d\ndrum_hits = %d\n",
            cfg.speed, cfg.highway, cfg.offset_ms, cfg.layout, cfg.tilt, cfg.nofail, cfg.music_vol, cfg.sfx_vol,
            cfg.crowd_vol, cfg.lefty, cfg.show_fps, cfg.last_part, cfg.last_diff, cfg.sort, cfg.last_song, cfg.venue, cfg.no_band, cfg.sing_along, cfg.drum_layout, cfg.drum_hits);
    fprintf(f, "spam_help = %d\n", cfg.spam_help);
    fprintf(f, "sp_refill = %d\n", cfg.sp_refill);
    fprintf(f, "board_look = 1\nno_lyrics = %d\nauto_repress = %d\nflat_notes = %d\nno_wobble = %d\nfire = %d\nnote_size = %d\nno_crowd = %d\nno_vignette = %d\nno_menu_music = %d\nsing_diff = %d\n",
            cfg.no_lyrics, cfg.auto_repress, cfg.flat_notes, cfg.no_wobble, cfg.fire, cfg.note_size, cfg.no_crowd, cfg.no_vignette, cfg.no_menu_music, cfg.sing_diff);
    fprintf(f, "band_pictures = %d\npics2 = 1\npics3 = 1\npics4 = 1\nhw_axel = 1\nhw_own = 1\n", cfg.band_pictures);
    fprintf(f, "stage_only = %d\n", cfg.stage_only);
    for (int r = 0; r < 4; r++) {
        fprintf(f, "band_pick%d = %s\n", r, cfg.band_pick[r][0] ? cfg.band_pick[r] : "song");
        fprintf(f, "band_hue%d = %d\n", r, cfg.band_hue[r]);
        fprintf(f, "band_hair%d = %d\n", r, cfg.band_hair[r]);
        fprintf(f, "band_inst%d = %d\n", r, cfg.band_inst[r]);
        if (cfg.rocker_moves[r][0]) {
            fprintf(f, "rocker%d_name = %s\n", r, cfg.rocker_name[r]);
            fprintf(f, "rocker%d_moves = %s\n", r, cfg.rocker_moves[r]);
            for (int k = 0; k < 7; k++)
                fprintf(f, "rocker%d_part%d = %s\n", r, k, cfg.rocker_part[r][k][0] ? cfg.rocker_part[r][k] : "-");
            for (int k = 0; k < 7; k++)
                fprintf(f, "rocker%d_col%d = %d\n", r, k, cfg.rocker_col[r][k]);
        }
    }
    fprintf(f, "camera = %d\nhighway_alpha = %d\nvenue_light = %d\nflashes = %d\n",
            cfg.camera, cfg.highway_alpha, cfg.venue_light, cfg.flashes);
    fprintf(f, "hit_windows = %d\n", cfg.hit_windows);
    fprintf(f, "no_popups = %d\ntiming_bar = %d\nlive_stats = %d\nvanish = %d\n"
               "no_miss_sound = %d\nno_rear_whammy = %d\nno_bend = %d\nno_countdown = %d\n",
            cfg.no_popups, cfg.timing_bar, cfg.live_stats, cfg.vanish, cfg.no_miss_sound, cfg.no_rear_whammy, cfg.no_bend, cfg.no_countdown);
    fprintf(f, "touch_hands = %d\ndefaults2 = 1\nratings3 = 1\nmenus2 = 1\nstrum = %d\n", cfg.touch_frets, cfg.strum);
    fprintf(f, "double_kick = %d\nfive_pads = %d\neasy_sustains = %d\nno_count_in = %d\nstage_screens = %d\nno_progress = %d\ncup_skin = %d\n", cfg.double_kick, cfg.five_pads, cfg.easy_sustains,
            cfg.no_count_in, cfg.stage_screens, cfg.no_progress, cfg.cup_skin);
    fprintf(f, "no_ghost = %d\nnotes_look = 1\nrival = %d\nhit_window = %d\nwindow_gh3 = 1\nlight_fx = %d\nmetronome = %d\nsong_speed = %d\nspeed_set = 1\nspeed_gh3 = 1\n", cfg.no_ghost, cfg.rival, cfg.hit_window,
            cfg.light_fx, cfg.metronome, song_speed_mine ? song_speed_mine : cfg.song_speed);
    fprintf(f, "cut_style = %d\n", cfg.cut_style);
    fprintf(f, "still_camera = %d\nframe_rate = %d\nfps_cap = %d\nvsync = %d\nrender_scale = %d\n", cfg.still_camera, cfg.frame_rate, cfg.fps_cap, cfg.vsync ? 1 : 0, cfg.render_scale);
    fprintf(f, "taps = %d\n", cfg.taps);
    fprintf(f, "arcade = %d\n", cfg.arcade);
    fprintf(f, "ui_style = %d\nhud_style = %d\n", cfg.ui_style, cfg.hud_style);
    fprintf(f, "backdrop = %d\nhit_ratings = %d\nhw_length = %d\nsudden_death = %d\nhard_rock = %d\n",
            cfg.backdrop, cfg.hit_ratings, cfg.hw_length, cfg.sudden_death, cfg.hard_rock);
    fprintf(f, "engine = %d\nkeep_singing = %d\nvoice_mix = %d\nvoice_level = %d\n", cfg.engine, cfg.keep_singing, cfg.voice_style, cfg.voice_level);
    fprintf(f, "lang = %s\nmic = %s\nno_updates = %d\nsetup = %d\n", cfg.lang[0] ? cfg.lang : "auto", cfg.mic, cfg.no_updates, cfg.setup);
    fprintf(f, "songs_here = %d\nvideo_ms = %d\nhaptics = %d\nshrink_new = %d\nhw_latency = %d\nwindow_kept = %d\nown_ms = %d\nown_on = %d\n", cfg.songs_here, cfg.video_ms, cfg.haptics, cfg.shrink_new,
            cfg.hw_latency, cfg.window_kept, cfg.own_ms, cfg.own_on);
    for (int a = 0; a < KM_COUNT; a++)
        fprintf(f, "key_%d = %d\n", a, cfg.key_sc[a]);
    fclose(f);
    remove(path);
    rename(tmp, path);
}

uint32_t lane_buttons(int lane)
{
    // default: the shoulders take the outer lanes, the thumbs the three in the middle, so chords mostly use two
    // thumbs; alternate: one D-pad direction or face button each
    static const uint32_t layouts[2][6] = {
        {BTN_L, BTN_LEFT, BTN_UP | BTN_TRIANGLE, BTN_CIRCLE, BTN_R, BTN_CROSS | BTN_DOWN},
        {BTN_L, BTN_LEFT, BTN_UP, BTN_TRIANGLE, BTN_R, BTN_CROSS | BTN_DOWN | BTN_CIRCLE},
    };
    int l = cfg.layout == 1 ? 1 : 0;
    if (lane < 0 || lane > 5)
        return 0;
    return layouts[l][lane];
}

int rocker_hash(int r)
{
    // FNV-1a over everything that makes the look
    uint32_t h = 2166136261u;
    const char * strs[8] = {cfg.rocker_moves[r]};
    for (int k = 0; k < 7; k++)
        strs[k + 1] = cfg.rocker_part[r][k];
    for (int i = 0; i < 8; i++) {
        for (const char * c = strs[i]; *c; c++)
            h = (h ^ (uint8_t)*c) * 16777619u;
        h = (h ^ 0xff) * 16777619u;
    }
    for (int k = 0; k < 7; k++)
        h = (h ^ (uint32_t)cfg.rocker_col[r][k]) * 16777619u;
    return (int)(h & 0x7fffffff);
}
