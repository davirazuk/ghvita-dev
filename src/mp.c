// Playing together and sharing songs (mp.h), on p2p.h's connection. Main thread only: mp_poll runs every frame.
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "dl.h"
#include "game.h"
#include "mp.h"
#include "p2p.h"
#include "lang.h"
#include "plat.h"

void p2p_set_songs(int n);

enum { MT_LOBBY = 10, MT_PICK, MT_READY, MT_START, MT_STATE, MT_OVER, MT_MODE, MT_ATTACK, MT_PAUSE, MT_RESUME,
       MT_SP = 30, MT_FRAMES = 31,
       MT_CAPS = 32,            // what this build can do (an older one never sends it, and ignores it)
       MT_FFRAMES = 33,         // the quick way: every frame at once, may be lost, with the last 0.2 s again in each
       // more than two players (host and guests whose builds have MT_CAPS 2): the host tells each guest who's in, and
       // passes on what each guest sends to the others with the player's number before it
       MT_ROSTER = 34, MT_PFRAMES = 35, MT_PFFRAMES = 36, MT_PSTATE = 37, MT_PSP = 38, MT_PPICK = 39,
       // caps 3: the start waits for every device to have loaded the song (a Vita takes longer and came in with the
       // first notes gone - the user: "online doesnt wait for the vita to load"): each says MT_LOADED, then the host's GO
       MT_LOADED = 40, MT_GO = 41, MT_CHAT = 42,
       MT_PEDAL = 44,           // (caps 7) a player's number, their pedal + 1
       MT_TOUR = 43,            // (caps 6) a Tour together: the show, then everyone's points

       MT_LIST_REQ = 20, MT_LIST, MT_LIST_END, MT_GET, MT_SONG_BEGIN, MT_FILE_BEGIN, MT_FILE_DATA, MT_FILE_END, MT_SONG_END,
       MT_SONG_FAIL };
#define CHUNK 1180              // a file's bytes a message
// A Vita's file reads and network sends are far slower than a PC's: making 300 chunks a frame (350 KB of disk and
// socket work) drops it to a few frames a second while songs are being shared. A smaller queue keeps the link full
// without starving the game.
#ifdef __vita__
#define OUT_AHEAD (M.start_at != 0 ? 48 : 192)     // (in the menus, sharing songs, the Vita can spare far more)
#else
#define OUT_AHEAD 300           // messages queued ahead before more are made (the rest wait for room)
#endif

// the frames of each one's playing (game.c's RFrame, 16 bytes each over the network): this one's waiting to go,
// theirs come in and not yet read
#define FR_BYTES 16
#define FR_OUT 600
#define FR_IN 4096
#define FR_RECENT 18            // frames each quick message carries (0.3 s of them: a lost one is in the next ones)
static struct {
    RFrame out[FR_OUT];
    int out_n;
    double sent_t;
    RFrame recent[FR_RECENT];   // the last ones made, for the quick way
    int recent_n;
    bool recent_new;
    RFrame in[FR_IN];
    int in_head, in_n;
} F;

static struct {
    int was;                    // p2p's state last frame
    // the lobby
    char key[96], name[96], artist[96], charter[96];
    int length_ms;              // (0: not told, an older build)
    char my_folder[256];        // this device's copy of the pick ("" none)
    int my_part, my_diff, their_part, their_diff;
    bool me_ready, they_ready, they_have, asked;
    double start_at;
    bool loaded_me, loaded_them, waiting;   // (the load handshake: see MT_LOADED)
    double go_at, wait_t;               // the host's GO on this clock (0: not yet); when this one began waiting
    MpState theirs;
    bool theirs_in;
    int mode;                   // the host's choice: 0 versus, 1 battle, 2 co-op
    int their_caps;             // MT_CAPS from them (0: an older build)
    char chat[MP_CHAT_LINES][128];      // the lobby's last lines, "Name: words", in a ring
    int chat_n;                         // how many there have been
    int atk_in[8], atk_n;       // attacks from them, to land here
    // their pause and resume (the song's time there; the resume's moment on this clock), and co-op's Star Power
    bool pause_in, resume_in;
    double pause_t, resume_t, resume_at;
    int sp_kind[16];
    float sp_amt[16];
    int sp_n;
    // the other's list
    MpSong * list;
    int list_n, list_cap;
    bool list_done;
    // songs going out
    char want[64][96];
    int want_link[64];          // whose (a host's link)
    int want_head, want_n;
    bool sending;
    char out_key[96], out_dir[300];
    char files[64][128];
    long sizes[64];
    int nfiles, file_at;
    FILE * out_f;
    long out_total, out_sent;
    int list_out;               // -1: not sending the list; else the next song's index
    // songs coming in
    bool receiving;
    char in_key[96], in_name[96], in_tmp[320];
    FILE * in_f;
    long in_total, in_got;
    int got;
} M = {.list_out = -1};

// ---- more than two players. The roster: 0 the host, then its guests in their links' order. On the host, link 0's
// guest is "them" of the two-player calls (M.their_*, F.in) and the others are in LK; on a guest, the host is "them"
// and the other guests come in through the host (MT_P*)
#define FR_PQ 1024
typedef struct {
    char name[32], device[16];
    int part, diff;
    bool ready, have;
    MpState st;
    bool st_in;
    RFrame q[FR_PQ];            // frames come in, not yet read (not "them": theirs are F.in)
    int qh, qn;
} Pl;
static Pl PL[MP_PLAYERS];
static int pl_n, pl_me = -1;    // the roster's players (0: no roster: two players); this device's place in it
static struct {
    uint32_t id;                // the link's (0: not one)
    int caps;
    double load;
    bool loaded;
} LK[P2P_LINKS];
static double roster_t;
static uint32_t roster_sum;

static void pl_frame(int p, const RFrame * f)
{
    if (p < 0 || p >= MP_PLAYERS || PL[p].qn >= FR_PQ)
        return;
    PL[p].q[(PL[p].qh + PL[p].qn++) % FR_PQ] = *f;
}

// to everyone: a guest's one link (the host), or each of a host's guests
static bool bsend(int type, const void * b, int n)
{
    bool ok = p2p_send(type, b, n);
    if (p2p_hosting())
        for (int li = 1; li < P2P_LINKS; li++)
            if (p2p_link_on(li))
                p2p_link_send(li, type, b, n);
    return ok;
}

static void bsend_fast(int type, const void * b, int n)
{
    p2p_send_fast(type, b, n);
    if (p2p_hosting())
        for (int li = 1; li < P2P_LINKS; li++)
            if (p2p_link_on(li))
                p2p_link_send_fast(li, type, b, n);
}

// songs and the list go to the guest that asked (a host's link; a guest's only one)
static int out_link, list_link;

static bool osend(int type, const void * b, int n)
{
    return p2p_link_send(out_link, type, b, n);
}

static bool lsend(int type, const void * b, int n)
{
    return p2p_link_send(list_link, type, b, n);
}

static size_t slen(const char * s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n])
        n++;
    return n;
}
#define strnlen slen

static void base_name(const char * path, char * out, size_t size)
{
    const char * s = strrchr(path, '/');
    snprintf(out, size, "%s", s ? s + 1 : path);
}

// "AC/DC" and "ac-dc" alike (as songs.c matches downloads)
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

// the same song can be charted by several people: name and artist alone are not the same song. An empty charter
// (an older peer that doesn't send one) matches any, so old and new builds can still share.
static int find_local(const char * artist, const char * name, const char * charter)
{
    char a[96], n[96], c[96], x[96];
    match_key(a, sizeof(a), artist);
    match_key(n, sizeof(n), name);
    match_key(c, sizeof(c), charter ? charter : "");
    for (int i = 0; i < songs_count(); i++) {
        Song * s = songs_get(i);
        match_key(x, sizeof(x), s->name);
        if (strcmp(x, n))
            continue;
        match_key(x, sizeof(x), s->artist);
        if (strcmp(x, a))
            continue;
        if (c[0]) {
            match_key(x, sizeof(x), s->charter);
            if (strcmp(x, c))
                continue;
        }
        return i;
    }
    return -1;
}

static int find_key(const char * key)
{
    char b[256];
    for (int i = 0; i < songs_count(); i++) {
        base_name(songs_get(i)->folder, b, sizeof(b));
        if (!strcmp(b, key))
            return i;
    }
    return -1;
}

// a name sent over that's fit to be a file's or folder's here
static char asked_for[64][96];      // the songs asked of them: no other is taken
static int asked_n;

static bool was_asked(const char * key)
{
    for (int i = 0; i < asked_n && i < 64; i++)
        if (!strcmp(asked_for[i], key))
            return true;
    return false;
}

static bool safe_name(const char * s)
{
    return s[0] && s[0] != '.' && !strchr(s, '/') && !strchr(s, '\\') && !strstr(s, "..") && strlen(s) < 120;
}

// how long a song takes to load on each (seconds): the host gives the slower that long before the song starts
static double my_load = -1, their_load = -1;

static void send_ready(void)
{
    double l = my_load >= 0 ? my_load : PLAT_LOAD_GUESS;
    uint8_t b[3] = {M.me_ready, M.my_folder[0] != 0, (uint8_t)(l * 10 > 255 ? 255 : l * 10 + 0.5)};
    bsend(MT_READY, b, 3);         // (a build before the third byte reads the first two)
}

void mp_load_took(double s)
{
    my_load = s;
}

static void send_pick(void)
{
    uint8_t b[2] = {(uint8_t)M.my_part, (uint8_t)M.my_diff};
    bsend(MT_PICK, b, 2);
}

// a line said in the lobby; whatever comes over the network: its end marked, nothing in it but letters
static void chat_add(const char * t, int n)
{
    char * o = M.chat[M.chat_n % MP_CHAT_LINES];
    int k = 0;
    for (int i = 0; i < n && t[i] && k < (int)sizeof(M.chat[0]) - 1; i++)
        o[k++] = (unsigned char)t[i] < 32 ? ' ' : t[i];
    o[k] = 0;
    if (k)
        M.chat_n++;
}

static void lobby_reset(void)
{
    M.key[0] = M.name[0] = M.artist[0] = M.charter[0] = M.my_folder[0] = 0;
    M.me_ready = M.they_ready = M.they_have = M.asked = false;
    M.start_at = 0;
    M.theirs_in = false;
    M.their_part = M.their_diff = -1;
}

static int8_t pedal_of[MP_PLAYERS];     // each one's in a Tour (+ 1: 0 none)
static void link_reset(void)
{
    memset(pedal_of, 0, sizeof(pedal_of));
    lobby_reset();
    M.chat_n = 0;
    M.list_n = 0;
    M.list_done = false;
    M.want_n = M.want_head = 0;
    if (M.out_f)
        fclose(M.out_f);
    M.out_f = NULL;
    M.sending = false;
    M.list_out = -1;
    if (M.in_f)
        fclose(M.in_f);
    M.in_f = NULL;
    if (M.receiving)
        dl_remove_tree(M.in_tmp);
    M.receiving = false;
    M.got = 0;
    memset(PL, 0, sizeof(PL));
    memset(LK, 0, sizeof(LK));
    pl_n = 0;
    pl_me = -1;
    roster_sum = 0;
    out_link = list_link = 0;
}

bool mp_active(void)
{
    return p2p_state() == P2P_CONNECTED;
}

// the pick found here: by its artist and name (the folder's name differs from device to device)
static void look_for_pick(void)
{
    M.my_folder[0] = 0;
    int i = find_local(M.artist, M.name, M.charter);
    // (a library can have it twice, a live one or one cut short with no charter to tell them by: the same folder, else the nearest in length. The first found
    // it was: Crazy Train of 5:03 on one device and of 5:00 on the other)
    if (i >= 0) {
        char a_[128], n_[128], c_[128], x[128], base[96];
        match_key(a_, sizeof(a_), M.artist), match_key(n_, sizeof(n_), M.name), match_key(c_, sizeof(c_), M.charter);
        int best = 0x7fffffff;
        for (int k = 0; k < songs_count(); k++) {
            const Song * s = songs_get(k);
            match_key(x, sizeof(x), s->artist);
            if (strcmp(x, a_))
                continue;
            match_key(x, sizeof(x), s->name);
            if (strcmp(x, n_))
                continue;
            match_key(x, sizeof(x), s->charter);
            if (c_[0] && strcmp(x, c_))
                continue;
            base_name(s->folder, base, sizeof(base));
            const int off = !strcmp(base, M.key) ? -1 : M.length_ms > 0 ? abs(s->length_ms - M.length_ms) : 0x7ffffffe;
            if (off < best)
                best = off, i = k;
        }
    }
    if (i >= 0)
        snprintf(M.my_folder, sizeof(M.my_folder), "%s", songs_get(i)->folder);
}

// ------------------------------------------------------------------------------------------------- songs going out
static void list_files(const char * dir)
{
    M.nfiles = 0;
    M.out_total = 0;
    DIR * d = opendir(dir);
    if (!d)
        return;
    struct dirent * e;
    while ((e = readdir(d)) && M.nfiles < 64) {
        if (!safe_name(e->d_name))
            continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        snprintf(M.files[M.nfiles], sizeof(M.files[0]), "%s", e->d_name);
        M.sizes[M.nfiles++] = (long)st.st_size;
        M.out_total += (long)st.st_size;
    }
    closedir(d);
}

static void feed_out(void)
{
    // the list asked for, a song a message
    while (M.list_out >= 0 && p2p_link_backlog(list_link) < OUT_AHEAD) {
        if (M.list_out >= songs_count()) {
            lsend(MT_LIST_END, NULL, 0);
            M.list_out = -1;
            break;
        }
        Song * s = songs_get(M.list_out++);
        uint8_t b[P2P_MAX_MSG];
        char key[96];
        base_name(s->folder, key, sizeof(key));
        int n = snprintf((char *)b, 300, "%s", key) + 1;
        n += snprintf((char *)b + n, 100, "%s", s->name) + 1;
        n += snprintf((char *)b + n, 100, "%s", s->artist) + 1;
        n += snprintf((char *)b + n, 96, "%s", s->charter) + 1;
        lsend(MT_LIST, b, n);
    }
    // songs asked for, a file's bytes at a time, as far as there's room in the queue
    while (!M.sending ? M.want_n > 0 : p2p_link_backlog(out_link) < OUT_AHEAD) {
        if (!M.sending) {
            if (!M.want_n)
                return;
            snprintf(M.out_key, sizeof(M.out_key), "%s", M.want[M.want_head]);
            out_link = M.want_link[M.want_head];
            M.want_head = (M.want_head + 1) % 64;
            M.want_n--;
            int i = find_key(M.out_key);
            if (i < 0) {
                osend(MT_SONG_FAIL, M.out_key, (int)strlen(M.out_key) + 1);
                continue;
            }
            Song * s = songs_get(i);
            snprintf(M.out_dir, sizeof(M.out_dir), "%s", s->folder);
            list_files(M.out_dir);
            uint8_t b[400];
            int n = snprintf((char *)b, 100, "%s", M.out_key) + 1;
            n += snprintf((char *)b + n, 100, "%s", s->name) + 1;
            n += snprintf((char *)b + n, 100, "%s", s->artist) + 1;
            uint32_t tot = (uint32_t)M.out_total;
            memcpy(b + n, &tot, 4);
            osend(MT_SONG_BEGIN, b, n + 4);
            M.sending = true;
            M.file_at = 0;
            M.out_sent = 0;
            M.out_f = NULL;
            plat_log("mp: sending %s (%ld KB)", M.out_key, M.out_total / 1024);
        }
        if (!M.out_f) {
            if (M.file_at >= M.nfiles) {
                osend(MT_SONG_END, NULL, 0);
                M.sending = false;
                continue;
            }
            char p[512];
            snprintf(p, sizeof(p), "%s/%s", M.out_dir, M.files[M.file_at]);
            M.out_f = fopen(p, "rb");
            static char out_buf[65536];         // (the card read in long runs, not 1180 bytes at a time)
            if (M.out_f)
                setvbuf(M.out_f, out_buf, _IOFBF, sizeof(out_buf));
            uint8_t b[200];
            uint32_t sz = (uint32_t)M.sizes[M.file_at];
            memcpy(b, &sz, 4);
            int n = snprintf((char *)b + 4, 130, "%s", M.files[M.file_at]) + 1;
            osend(MT_FILE_BEGIN, b, 4 + n);
            if (!M.out_f) {
                osend(MT_FILE_END, NULL, 0);
                M.file_at++;
            }
            continue;
        }
        uint8_t b[CHUNK];
        size_t n = fread(b, 1, sizeof(b), M.out_f);
        if (n > 0) {
            osend(MT_FILE_DATA, b, (int)n);
            M.out_sent += (long)n;
        }
        if (n < sizeof(b)) {
            fclose(M.out_f);
            M.out_f = NULL;
            osend(MT_FILE_END, NULL, 0);
            M.file_at++;
        }
    }
}

// ------------------------------------------------------------------------------------------------ songs coming in
static void song_in(int type, const uint8_t * b, int n)
{
    char songs_dir[300];
    snprintf(songs_dir, sizeof(songs_dir), "%ssongs", plat_data_dir());
    if (type == MT_SONG_BEGIN) {
        const char * key = (const char *)b;
        size_t kl = strnlen(key, (size_t)n);
        if (kl >= (size_t)n || !safe_name(key) || !was_asked(key))
            return;
        const char * name = key + kl + 1;
        size_t nl = strnlen(name, (size_t)n - kl - 1);
        const char * artist = name + nl + 1;
        size_t al = strnlen(artist, (size_t)(n - (int)(artist - key)));
        uint32_t tot = 0;
        if (artist + al + 1 + 4 <= (const char *)b + n)
            memcpy(&tot, artist + al + 1, 4);
        if (M.in_f)
            fclose(M.in_f);
        M.in_f = NULL;
        if (M.receiving)
            dl_remove_tree(M.in_tmp);
        snprintf(M.in_key, sizeof(M.in_key), "%s", key);
        snprintf(M.in_name, sizeof(M.in_name), "%.95s", name);
        snprintf(M.in_tmp, sizeof(M.in_tmp), "%s/.in_%s", songs_dir, key);
        dl_remove_tree(M.in_tmp);
        dl_mkdirs(M.in_tmp);
        M.in_total = (long)tot;
        M.in_got = 0;
        M.receiving = true;
    } else if (type == MT_FILE_BEGIN && M.receiving && n > 4) {
        const char * fname = (const char *)b + 4;
        if (M.in_f)
            fclose(M.in_f);
        M.in_f = NULL;
        if (strnlen(fname, (size_t)n - 4) < (size_t)n - 4 && safe_name(fname)) {
            char p[512];
            snprintf(p, sizeof(p), "%s/%s", M.in_tmp, fname);
            M.in_f = fopen(p, "wb");
            static char in_buf[65536];          // (written to the card in long runs)
            if (M.in_f)
                setvbuf(M.in_f, in_buf, _IOFBF, sizeof(in_buf));
        }
    } else if (type == MT_FILE_DATA && M.receiving) {
        if (M.in_f)
            fwrite(b, 1, (size_t)n, M.in_f);
        M.in_got += n;
    } else if (type == MT_FILE_END && M.receiving) {
        if (M.in_f)
            fclose(M.in_f);
        M.in_f = NULL;
    } else if (type == MT_SONG_END && M.receiving) {
        if (M.in_f)
            fclose(M.in_f);
        M.in_f = NULL;
        M.receiving = false;
        // its own folder name, or another beside it when that's taken
        char dst[400];
        snprintf(dst, sizeof(dst), "%s/%s", songs_dir, M.in_key);
        struct stat st;
        for (int k = 2; stat(dst, &st) == 0 && k < 50; k++)
            snprintf(dst, sizeof(dst), "%s/%s (%d)", songs_dir, M.in_key, k);
        if (rename(M.in_tmp, dst) == 0 && songs_add(dst) >= 0) {
            M.got++;
            plat_log("mp: got %s", dst);
            for (int i = 0; i < M.list_n; i++)
                if (!strcmp(M.list[i].key, M.in_key))
                    M.list[i].have = true;
        } else {
            plat_log("mp: couldn't keep %s", M.in_key);
            dl_remove_tree(M.in_tmp);
        }
        if (M.key[0] && !M.my_folder[0]) {
            look_for_pick();
            send_ready();
        }
    } else if (type == MT_SONG_FAIL) {
        plat_log("mp: they don't have %s", (const char *)b);
    }
}

// ------------------------------------------------------------------------------------------------------ the lobby
static void frames_unpack(const uint8_t * b, int n, int p)
{
#ifndef __vita__
    if (getenv("GHV_NETLOG") && n >= FR_BYTES) {        // tests: each message of frames as it comes
        double t0, t1;
        memcpy(&t0, b, 8), memcpy(&t1, b + (n / FR_BYTES - 1) * FR_BYTES, 8);
        fprintf(stderr, "netmsg %.4f frames %d from %.4f to %.4f\n", plat_now_us() / 1e6, n / FR_BYTES, t0, t1);
    }
#endif
    for (int i = 0; i + FR_BYTES <= n; i += FR_BYTES) {
        RFrame f;
        memset(&f, 0, sizeof(f));
        memcpy(&f.t, b + i, 8);
        f.held = b[i + 8];
        f.pressed = b[i + 9];
        f.flags = b[i + 10];
        f.bar = b[i + 11] / 100.0f;
        f.dw = b[i + 12] / 255.0f;
        f.level = b[i + 13] / 255.0f;
        f.seq = b[i + 14];
        f.pitch = -1;
        if (p < 0) {
            if (F.in_n < FR_IN)
                F.in[(F.in_head + F.in_n++) % FR_IN] = f;
        } else
            pl_frame(p, &f);
    }
}

// the host: what guest `from` (a player number) sent, passed on to the other guests that know more than two
static void forward(int from, int type, const uint8_t * b, int n)
{
    int pt = type == MT_FRAMES ? MT_PFRAMES : type == MT_FFRAMES ? MT_PFFRAMES : type == MT_STATE ? MT_PSTATE
             : type == MT_SP ? MT_PSP : type == MT_PICK ? MT_PPICK
             : (type == MT_ATTACK || type == MT_PAUSE || type == MT_RESUME || type == MT_CHAT || type == MT_PEDAL) ? type : 0;
    if (!pt || n > P2P_MAX_MSG - 1)
        return;
    uint8_t m[P2P_MAX_MSG];
    int mn = n;
    if (pt == type)
        memcpy(m, b, (size_t)n);        // (a pause or resume: as it is, on the host's clock already; chat has its name in it)
    else {
        m[0] = (uint8_t)from;
        memcpy(m + 1, b, (size_t)n);
        mn = n + 1;
    }
    for (int li = 0; li < P2P_LINKS; li++) {
        if (li + 1 == from || !p2p_link_on(li) || p2p_link_caps(li) < 1 || (li ? LK[li].caps : M.their_caps) < 2)
            continue;
        if (pt == MT_PFFRAMES || (pt == MT_PSTATE && !(n >= 12 && (b[11] & 2))))
            p2p_link_send_fast(li, pt, m, mn);
        else
            p2p_link_send(li, pt, m, mn);
    }
}

static void pedal_in(const uint8_t * b, int n)
{
    if (n >= 2 && b[0] < MP_PLAYERS)
        pedal_of[b[0]] = (int8_t)b[1];
}

MpTourPlan mp_plan;
static int tour_show;
static int32_t tour_tot[MP_PLAYERS];

static void tour_again(void)
{
    uint8_t b[1 + sizeof(tour_tot) + sizeof(mp_plan)];
    b[0] = (uint8_t)tour_show;
    memcpy(b + 1, tour_tot, sizeof(tour_tot));
    memcpy(b + 1 + sizeof(tour_tot), &mp_plan, sizeof(mp_plan));
    if (p2p_hosting() && mp_active())
        bsend(MT_TOUR, b, sizeof(b));
}

// the host's mode, told again as somebody's build says what it can play (till then it was one that every build can)
static void mode_again(void)
{
    if (!p2p_hosting())
        return;
    uint8_t m = (uint8_t)mp_mode();
    bsend(MT_MODE, &m, 1);
    if (m == PM_TOUR)
        tour_again();
}

// a part or difficulty from the net: one there is, or -1
static int pick_in(uint8_t v, int count)
{
    return v < count ? v : -1;
}

static int from_link;            // the link what got() is handling came in on (a host's guests; 0 otherwise)

static void got(int type, const uint8_t * b, int n)
{
    if (p2p_hosting())
        forward(1, type, b, n);         // (link 0's guest is player 1)
    switch (type) {
    case MT_ROSTER:
        // n, you, then each: name 32, device 16, part, diff, ready | have << 1
        if (n >= 2 && !p2p_hosting()) {
            int k = b[0] < MP_PLAYERS ? b[0] : MP_PLAYERS;
            for (int i = 0; i < k && 2 + i * 51 + 51 <= n; i++) {
                const uint8_t * e = b + 2 + i * 51;
                snprintf(PL[i].name, sizeof(PL[i].name), "%.31s", (const char *)e);
                snprintf(PL[i].device, sizeof(PL[i].device), "%.15s", (const char *)e + 32);
                PL[i].part = pick_in(e[48], PART_COUNT);
                PL[i].diff = pick_in(e[49], DIFF_COUNT);
                PL[i].ready = e[50] & 1;
                PL[i].have = e[50] & 2;
            }
            pl_n = k;
            pl_me = b[1] < k ? b[1] : -1;
        }
        break;
    case MT_PFRAMES:
    case MT_PFFRAMES:
        if (n > 1 && b[0] < MP_PLAYERS)
            frames_unpack(b + 1, n - 1, b[0]);
        break;
    case MT_PPICK:
        // another guest's part, passed on by the host (the player first)
        if (n >= 3 && b[0] < MP_PLAYERS)
            PL[b[0]].part = pick_in(b[1], PART_COUNT), PL[b[0]].diff = pick_in(b[2], DIFF_COUNT);
        break;
    case MT_PSTATE:
        if (n >= 13 && b[0] < MP_PLAYERS) {
            Pl * q = &PL[b[0]];
            memcpy(&q->st.score, b + 1, 4);
            memcpy(&q->st.streak, b + 5, 4);
            q->st.mult = b[9];
            q->st.pct = b[10];
            q->st.rock = b[11] / 255.0f;
            q->st.sp = b[12] & 1;
            q->st.done = b[12] & 2;
            q->st.failed = b[12] & 4;
            q->st.out = b[12] & 8;
            q->st.at = plat_now_us() / 1e6;
            q->st_in = true;
        }
        break;
    case MT_PSP:
        if (n >= 6 && M.sp_n < 16) {
            M.sp_kind[M.sp_n] = b[1];
            memcpy(&M.sp_amt[M.sp_n], b + 2, 4);
            M.sp_n += isfinite(M.sp_amt[M.sp_n]) != 0;
        }
        break;
    case MT_LOBBY: {
        if (n < 3)
            break;
        const char * key = (const char *)b;
        size_t kl = strnlen(key, (size_t)n);
        const char * name = key + kl + 1;
        size_t nl = strnlen(name, (size_t)n - kl - 1);
        const char * artist = name + nl + 1;
        if (artist >= (const char *)b + n)
            break;
        const char * charter = "";
        size_t al = strnlen(artist, (size_t)n - (size_t)(artist - (const char *)b));
        if (artist + al + 1 <= (const char *)b + n)
            charter = artist + al + 1;  // older peers send only three strings
        lobby_reset();
        snprintf(M.key, sizeof(M.key), "%.95s", key);
        snprintf(M.name, sizeof(M.name), "%.95s", name);
        snprintf(M.artist, sizeof(M.artist), "%.95s", artist);
        snprintf(M.charter, sizeof(M.charter), "%.95s", charter);
        {
            const char * end = (const char *)b + n, * ln = charter + strnlen(charter, charter < end && charter[0] ? (size_t)(end - charter) : 0) + 1;
            M.length_ms = charter >= (const char *)b && charter < end && ln < end ? atoi(ln) : 0;
        }
        look_for_pick();
        if (!M.my_folder[0] && safe_name(M.key)) {
            mp_get(M.key);              // not here: the host sends it
            M.asked = true;
        }
        send_ready();
        send_pick();
        break;
    }
    case MT_PICK:
        if (n >= 2) {
            M.their_part = pick_in(b[0], PART_COUNT);
            M.their_diff = pick_in(b[1], DIFF_COUNT);
        }
        break;
    case MT_READY:
        if (n >= 2) {
            M.they_ready = b[0] != 0;
            M.they_have = b[1] != 0;
            their_load = n >= 3 ? b[2] / 10.0 : -1;
        }
        break;
    case MT_START:
        if (n >= 8) {
            double theirs;
            memcpy(&theirs, b, 8);
            // the host's clock's time as this one's
            M.start_at = theirs - (p2p_clock() - plat_now_us() / 1e6);
            M.loaded_me = M.loaded_them = M.waiting = false;
            M.go_at = 0;
        }
        break;
    case MT_LOADED:
        M.loaded_them = true;           // (the host hears its first guest here; the others in got_more)
        break;
    case MT_GO:
        if (n >= 8) {
            double theirs;
            memcpy(&theirs, b, 8);
            M.go_at = theirs - (p2p_clock() - plat_now_us() / 1e6);
        }
        break;
    case MT_PEDAL:
        pedal_in(b, n);
        break;
    case MT_CHAT:
        chat_add((const char *)b, n);
        break;
    case MT_STATE:
        if (n >= 12) {
            int32_t sc, st;
            memcpy(&sc, b, 4);
            memcpy(&st, b + 4, 4);
            M.theirs.score = sc;
            M.theirs.streak = st;
            M.theirs.mult = b[8];
            M.theirs.pct = b[9];
            M.theirs.rock = b[10] / 255.0f;
            M.theirs.sp = b[11] & 1;
            M.theirs.done = b[11] & 2;
            M.theirs.failed = b[11] & 4;
            M.theirs.out = b[11] & 8;
            M.theirs.at = plat_now_us() / 1e6;
            M.theirs_in = true;
#ifndef __vita__
            if (getenv("GHV_MPLOG"))        // tests: each score as it comes
                plat_log("mp: got score %d at %.3f", sc, M.theirs.at);
#endif
        }
        break;
    case MT_OVER:
        M.me_ready = M.they_ready = false;
        M.start_at = 0;
        break;
    case MT_MODE:
        if (n >= 1 && !p2p_hosting())
            M.mode = b[0] < PM_COUNT ? b[0] : 0;
        break;
    case MT_TOUR:
        if (n >= (int)(1 + sizeof(tour_tot)) && !p2p_hosting()) {
            memset(&mp_plan, 0, sizeof(mp_plan));
            if (n >= (int)(1 + sizeof(tour_tot) + sizeof(mp_plan)))
                memcpy(&mp_plan, b + 1 + sizeof(tour_tot), sizeof(mp_plan));
            tour_show = b[0];
            if (!tour_show)
                M.me_ready = false;
            memcpy(tour_tot, b + 1, sizeof(tour_tot));
        }
        break;
    case MT_ATTACK:
        if (n >= 1 && M.atk_n < 8)
            M.atk_in[M.atk_n++] = b[0];
        break;
    case MT_PAUSE:
        if (n >= 8) {
            memcpy(&M.pause_t, b, 8);
            if (!isfinite(M.pause_t))
                break;
            M.pause_in = true;
            M.resume_in = false;
        }
        break;
    case MT_RESUME:
        if (n >= 16) {
            double at;
            memcpy(&M.resume_t, b, 8);
            memcpy(&at, b + 8, 8);
            // the host's clock is the one both go by: a guest turns its time into its own (p2p_clock is the other's)
            M.resume_at = p2p_hosting() ? at : at - (p2p_clock() - plat_now_us() / 1e6);
            M.resume_in = true;
            M.pause_in = false;
        }
        break;
    case MT_CAPS:
        if (n >= 1) {
            M.their_caps = b[0];
            mode_again();
        }
        break;
    case MT_FFRAMES:
    case MT_FRAMES:
        frames_unpack(b, n, -1);
        break;
    case MT_SP:
        if (n >= 5 && M.sp_n < 16) {
            M.sp_kind[M.sp_n] = b[0];
            memcpy(&M.sp_amt[M.sp_n], b + 1, 4);
            M.sp_n += isfinite(M.sp_amt[M.sp_n]) != 0;
        }
        break;
    case MT_LIST_REQ:
        M.list_out = 0;
        list_link = from_link;
        break;
    case MT_LIST: {
        if (M.list_n >= M.list_cap) {
            int cap = M.list_cap ? M.list_cap * 2 : 256;
            MpSong * l = realloc(M.list, (size_t)cap * sizeof(MpSong));
            if (!l)
                break;
            M.list = l;
            M.list_cap = cap;
        }
        const char * key = (const char *)b;
        size_t kl = strnlen(key, (size_t)n);
        if (kl >= (size_t)n)
            break;
        const char * name = key + kl + 1;
        size_t nl = strnlen(name, (size_t)n - kl - 1);
        const char * artist = name + nl + 1;
        if (artist >= (const char *)b + n)
            break;
        const char * charter = "";
        size_t al = strnlen(artist, (size_t)n - (size_t)(artist - (const char *)b));
        if (artist + al + 1 <= (const char *)b + n)
            charter = artist + al + 1;
        MpSong * e = &M.list[M.list_n++];
        snprintf(e->key, sizeof(e->key), "%.95s", key);
        snprintf(e->name, sizeof(e->name), "%.95s", name);
        snprintf(e->artist, sizeof(e->artist), "%.95s", artist);
        snprintf(e->charter, sizeof(e->charter), "%.95s", charter);
        e->size_kb = 0;
        e->have = find_local(e->artist, e->name, e->charter) >= 0;
        break;
    }
    case MT_LIST_END:
        M.list_done = true;
        break;
    case MT_GET:
        if (n > 0 && M.want_n < 64) {
            char key[96];
            snprintf(key, sizeof(key), "%.*s", n < 95 ? n : 95, (const char *)b);
            for (int i = 0; i < M.want_n; i++)
                if (!strcmp(M.want[(M.want_head + i) % 64], key) && M.want_link[(M.want_head + i) % 64] == from_link)
                    return;             // asked for already
            if (M.sending && !strcmp(M.out_key, key) && out_link == from_link)
                return;
            snprintf(M.want[(M.want_head + M.want_n) % 64], 96, "%s", key);
            M.want_link[(M.want_head + M.want_n) % 64] = from_link;
            M.want_n++;
        }
        break;
    default:
        song_in(type, b, n);
    }
}

static void frame_pack(const RFrame * f, uint8_t * o)
{
    float bar = f->bar < 0 ? 0 : f->bar > 2.55f ? 2.55f : f->bar, dw = f->dw < 0 ? 0 : f->dw > 1 ? 1 : f->dw;
    float sp = f->level < 0 ? 0 : f->level > 1 ? 1 : f->level;
    memcpy(o, &f->t, 8);
    o[8] = f->held;
    o[9] = f->pressed;
    o[10] = f->flags;
    o[11] = (uint8_t)(bar * 100 + 0.5f);
    o[12] = (uint8_t)(dw * 255 + 0.5f);
    o[13] = (uint8_t)(sp * 255 + 0.5f);
    o[14] = f->seq;             // (0 from an older build)
    o[15] = 0;
}

bool mp_fast(void)
{
    return M.their_caps >= 1;
}

// the quick way (both builds have it): the newest frames as soon as they're made, the last 0.2 s in each message, so
// one lost is in the next. The safe way still carries all of them (frames_flush): what comes twice is played once
void mp_frames_quick(void)
{
    if (!F.recent_new || !mp_fast() || p2p_state() != P2P_CONNECTED)
        return;
    F.recent_new = false;
    uint8_t b[FR_RECENT * FR_BYTES];
    for (int i = 0; i < F.recent_n; i++)
        frame_pack(&F.recent[i], b + i * FR_BYTES);
    bsend_fast(MT_FFRAMES, b, F.recent_n * FR_BYTES);
}

static void frames_flush(void)
{
    double now = plat_now_us() / 1e6;
    if (!F.out_n || (now - F.sent_t < 0.05 && F.out_n < 60) || p2p_state() != P2P_CONNECTED)
        return;
    while (F.out_n) {
        int n = F.out_n < 70 ? F.out_n : 70;
        uint8_t b[70 * FR_BYTES];
        for (int i = 0; i < n; i++)
            frame_pack(&F.out[i], b + i * FR_BYTES);
        if (!bsend(MT_FRAMES, b, n * FR_BYTES))
            break;                      // (the queue's full: the rest go next frame)
        F.out_n -= n;
        memmove(F.out, F.out + n, sizeof(RFrame) * (size_t)F.out_n);
    }
    F.sent_t = now;
}

void mp_send_frame(const RFrame * f)
{
    if (F.out_n < FR_OUT)
        F.out[F.out_n++] = *f;
    if (F.recent_n == FR_RECENT)
        memmove(F.recent, F.recent + 1, sizeof(RFrame) * (FR_RECENT - 1)), F.recent_n--;
    F.recent[F.recent_n++] = *f;
    F.recent_new = true;
}

bool mp_frame_in(RFrame * f)
{
    if (!F.in_n)
        return false;
    *f = F.in[F.in_head];
    F.in_head = (F.in_head + 1) % FR_IN;
    F.in_n--;
    return true;
}

static int lobby_msg(uint8_t * b)
{
    int n = snprintf((char *)b, 100, "%s", M.key) + 1;
    n += snprintf((char *)b + n, 100, "%s", M.name) + 1;
    n += snprintf((char *)b + n, 100, "%s", M.artist) + 1;
    n += snprintf((char *)b + n, 96, "%s", M.charter) + 1;
    n += snprintf((char *)b + n, 16, "%d", M.length_ms) + 1;       // (an older build reads four strings and stops)
    return n;
}

static void state_parse(const uint8_t * b, MpState * st)
{
    int32_t sc, sk;
    memcpy(&sc, b, 4);
    memcpy(&sk, b + 4, 4);
    st->score = sc;
    st->streak = sk;
    st->mult = b[8];
    st->pct = b[9];
    st->rock = b[10] / 255.0f;
    st->sp = b[11] & 1;
    st->done = b[11] & 2;
    st->failed = b[11] & 4;
    st->out = b[11] & 8;
    st->at = plat_now_us() / 1e6;
}

// the host: what a second or third guest (link li, player li + 1) sent
static void got_more(int li, int type, const uint8_t * b, int n)
{
    int p = li + 1;
    Pl * q = &PL[p];
    forward(p, type, b, n);
    switch (type) {
    case MT_CAPS:
        if (n >= 1) {
            LK[li].caps = b[0];
            mode_again();
        }
        break;
    case MT_PICK:
        if (n >= 2)
            q->part = pick_in(b[0], PART_COUNT), q->diff = pick_in(b[1], DIFF_COUNT);
        break;
    case MT_LOADED:
        LK[li].loaded = true;
        break;
    case MT_READY:
        if (n >= 2) {
            q->ready = b[0] != 0;
            q->have = b[1] != 0;
            LK[li].load = n >= 3 ? b[2] / 10.0 : -1;
        }
        break;
    case MT_STATE:
        if (n >= 12) {
            state_parse(b, &q->st);
            q->st_in = true;
        }
        break;
    case MT_PSTATE:
        // another guest's player, passed on by the host (the number first)
        if (n >= 13 && b[0] < MP_PLAYERS) {
            Pl * r = &PL[b[0]];
            memcpy(&r->st.score, b + 1, 4);
            memcpy(&r->st.streak, b + 5, 4);
            r->st.mult = b[9];
            r->st.pct = b[10];
            r->st.rock = b[11] / 255.0f;
            r->st.sp = b[12] & 1;
            r->st.done = b[12] & 2;
            r->st.failed = b[12] & 4;
            r->st.out = b[12] & 8;
            r->st.at = plat_now_us() / 1e6;
            r->st_in = true;
        }
        break;
    case MT_FRAMES:
    case MT_FFRAMES:
        frames_unpack(b, n, p);
        break;
    case MT_PFRAMES:
    case MT_PFFRAMES:
        // another guest's frames, passed on (the number first)
        if (n > 1 && b[0] < MP_PLAYERS)
            frames_unpack(b + 1, n - 1, b[0]);
        break;
    case MT_PPICK:
        if (n >= 3 && b[0] < MP_PLAYERS)
            PL[b[0]].part = pick_in(b[1], PART_COUNT), PL[b[0]].diff = pick_in(b[2], DIFF_COUNT);
        break;
    case MT_PSP:
        // co-op's Star Power from another guest, passed on (the number, kind, amount)
        if (n >= 6 && M.sp_n < 16) {
            M.sp_kind[M.sp_n] = b[1];
            memcpy(&M.sp_amt[M.sp_n], b + 2, 4);
            M.sp_n += isfinite(M.sp_amt[M.sp_n]) != 0;
        }
        break;
    case MT_ATTACK:
        if (n >= 1 && M.atk_n < 8)
            M.atk_in[M.atk_n++] = b[0];
        break;
    case MT_PAUSE:
        if (n >= 8) {
            memcpy(&M.pause_t, b, 8);
            if (!isfinite(M.pause_t))
                break;
            M.pause_in = true;
            M.resume_in = false;
        }
        break;
    case MT_RESUME:
        if (n >= 16) {
            memcpy(&M.resume_t, b, 8);
            memcpy(&M.resume_at, b + 8, 8);     // (on the host's clock: this one's)
            M.resume_in = true;
            M.pause_in = false;
        }
        break;
    case MT_SP:
        if (n >= 5 && M.sp_n < 16) {
            M.sp_kind[M.sp_n] = b[0];
            memcpy(&M.sp_amt[M.sp_n], b + 1, 4);
            M.sp_n += isfinite(M.sp_amt[M.sp_n]) != 0;
        }
        break;
    case MT_PEDAL:
        pedal_in(b, n);
        break;
    case MT_CHAT:
        chat_add((const char *)b, n);
        break;
    case MT_OVER:
        q->ready = false;
        break;
    case MT_GET:
    case MT_LIST_REQ:
        from_link = li;
        got(type, b, n);
        from_link = 0;
        break;
    }
}

// a guest just in on link li (a second or third): told what the first was told on connecting
static void greet(int li)
{
    uint8_t caps = 8, m = (uint8_t)mp_mode(), b[500];
    p2p_link_send(li, MT_CAPS, &caps, 1);
    p2p_link_send(li, MT_MODE, &m, 1);
    if (M.key[0])
        p2p_link_send(li, MT_LOBBY, b, lobby_msg(b));
    uint8_t pk[2] = {(uint8_t)M.my_part, (uint8_t)M.my_diff};
    p2p_link_send(li, MT_PICK, pk, 2);
    double l = my_load >= 0 ? my_load : PLAT_LOAD_GUESS;
    uint8_t rd[3] = {M.me_ready, M.my_folder[0] != 0, (uint8_t)(l * 10 > 255 ? 255 : l * 10 + 0.5)};
    p2p_link_send(li, MT_READY, rd, 3);
}

// the host's roster: who's on which link now (a guest leaving moves the next one into its place: p2p.c), told to the
// guests that know more than two
static void host_roster(double now)
{
    // (off the stack: 132 KB of them, each frame, half of all the stack a Vita's main thread has)
    static Pl was[MP_PLAYERS];
    static __typeof__(LK[0]) was_lk[P2P_LINKS];
    uint32_t was_id[P2P_LINKS];
    bool changed = false;
    for (int li = 0; li < P2P_LINKS; li++)
        changed |= p2p_link_id(li) != LK[li].id;
    if (changed) {
        memcpy(was, PL, sizeof(was));
        for (int li = 0; li < P2P_LINKS; li++)
            was_id[li] = LK[li].id;
        memcpy(was_lk, LK, sizeof(was_lk));
        for (int li = 0; li < P2P_LINKS; li++) {
            uint32_t id = p2p_link_id(li);
            if (id == was_id[li])
                continue;
            int from = -1;
            for (int k = 0; k < P2P_LINKS && id; k++)
                if (was_id[k] == id)
                    from = k;
            if (from >= 0) {
                // moved here (the one before it left): what was known of it comes along
                LK[li] = was_lk[from];
                PL[li + 1] = was[from + 1];
                if (li == 0) {
                    M.their_part = PL[1].part, M.their_diff = PL[1].diff;
                    M.they_ready = PL[1].ready, M.they_have = PL[1].have;
                    their_load = LK[0].load;
                    M.theirs_in = false;
                }
            } else {
                memset(&LK[li], 0, sizeof(LK[li]));
                memset(&PL[li + 1], 0, sizeof(PL[li + 1]));
                LK[li].id = id;
                LK[li].load = -1;
                PL[li + 1].part = PL[li + 1].diff = -1;
                if (id && li >= 1) {
                    greet(li);
                    plat_log("mp: %s joined as player %d", p2p_link_name(li), li + 2);
                }
            }
            LK[li].id = id;
        }
    }
    // me and the first guest as the two-player calls have them
    snprintf(PL[0].name, sizeof(PL[0].name), "%s", p2p_my_name());
    PL[0].part = M.my_part, PL[0].diff = M.my_diff, PL[0].ready = M.me_ready, PL[0].have = M.my_folder[0] != 0;
    PL[1].part = M.their_part, PL[1].diff = M.their_diff, PL[1].ready = M.they_ready, PL[1].have = M.they_have;
    pl_n = 1;
    for (int li = 0; li < P2P_LINKS; li++)
        if (p2p_link_on(li)) {
            snprintf(PL[li + 1].name, sizeof(PL[li + 1].name), "%s", p2p_link_name(li));
            snprintf(PL[li + 1].device, sizeof(PL[li + 1].device), "%s", p2p_link_device(li));
            pl_n = li + 2;
        }
    pl_me = 0;
    // the roster out when it changes, and every two seconds
    uint8_t r[2 + MP_PLAYERS * 51];
    memset(r, 0, sizeof(r));
    r[0] = (uint8_t)pl_n;
    for (int i = 0; i < pl_n; i++) {
        uint8_t * e = r + 2 + i * 51;
        bool on = i == 0 || p2p_link_on(i - 1);
        snprintf((char *)e, 32, "%s", on ? PL[i].name : "");
        snprintf((char *)e + 32, 16, "%s", on ? PL[i].device : "");
        e[48] = PL[i].part < 0 ? 255 : (uint8_t)PL[i].part;
        e[49] = PL[i].diff < 0 ? 255 : (uint8_t)PL[i].diff;
        e[50] = (uint8_t)(PL[i].ready | PL[i].have << 1 | on << 2);
    }
    uint32_t sum = 2166136261u;
    for (int i = 0; i < 2 + pl_n * 51; i++)
        sum = (sum ^ r[i]) * 16777619u;
    if (sum != roster_sum || now - roster_t > 2) {
        roster_sum = sum;
        roster_t = now;
        for (int li = 0; li < P2P_LINKS; li++)
            if (p2p_link_on(li) && (li ? LK[li].caps : M.their_caps) >= 2) {
                r[1] = (uint8_t)(li + 1);       // (you)
                p2p_link_send(li, MT_ROSTER, r, 2 + pl_n * 51);
            }
    }
}

void mp_poll(void)
{
    if (!p2p_is_open())
        return;
    p2p_set_songs(songs_count());
    p2p_set_busy(M.start_at != 0);      // (from the start agreed to the song's end)
    p2p_poll();
    int st = p2p_state();
    if (st != M.was) {
        if (st == P2P_CONNECTED || M.was == P2P_CONNECTED)
            link_reset();
        if (st == P2P_CONNECTED) {
            M.my_part = M.my_part < 0 ? 0 : M.my_part;
            M.their_caps = 0;
            uint8_t caps = 8;           // 1: frames the quick way; 2: more than two players (the roster); 3: the load handshake (4 was seven more modes: gone); 5: Arcade; 6: Tour; 7: its pedals; 8: campaign
#if !defined(__vita__) && !defined(__EMSCRIPTEN__)
            if (!getenv("GHV_NOCAPS"))      // tests: acting as a build from before MT_CAPS
#endif
                p2p_send(MT_CAPS, &caps, 1);
            send_pick();
            if (p2p_hosting()) {
                uint8_t m = (uint8_t)mp_mode();
                p2p_send(MT_MODE, &m, 1);
            }
        }
        M.was = st;
    }
    if (st != P2P_CONNECTED)
        return;
    uint8_t b[P2P_MAX_MSG + 8];         // (noughts after what's come: a string sent without its own end stops there)
    int type, n;
    from_link = 0;
    for (int k = 0; k < 800 && (n = p2p_recv(&type, b, P2P_MAX_MSG)) >= 0; k++)
        memset(b + n, 0, 8), got(type, b, n);
    if (p2p_hosting()) {
        for (int li = 1; li < P2P_LINKS; li++)
            for (int k = 0; k < 800 && (n = p2p_link_recv(li, &type, b, P2P_MAX_MSG)) >= 0; k++)
                memset(b + n, 0, 8), got_more(li, type, b, n);
        host_roster(plat_now_us() / 1e6);
        p2p_set_max(P2P_LINKS);
    }
    mp_frames_quick();
    frames_flush();
    feed_out();
    if (M.sending || M.in_f) {
        // sharing songs: what was just queued out now, not a frame later, and the other's acknowledgements and
        // pieces taken in again (the link turned over twice a frame: about twice as fast)
        p2p_poll();
        for (int k = 0; k < 800 && p2p_state() == P2P_CONNECTED && (n = p2p_recv(&type, b, P2P_MAX_MSG)) >= 0; k++)
            memset(b + n, 0, 8), got(type, b, n);
        feed_out();
        p2p_poll();
    }
    // the host starts the song when both are ready and both have it: three and a half seconds on, on its clock
    bool all = true;                    // (the other guests too, when there are more)
    for (int li = 1; li < P2P_LINKS; li++)
        if (p2p_link_on(li) && !(PL[li + 1].ready && PL[li + 1].have))
            all = false;
    if (p2p_hosting() && M.me_ready && M.they_ready && M.they_have && all && M.my_folder[0] && M.start_at == 0 &&
        (mp_mode() != PM_TOUR || tour_show > 0)) {
        // on this clock (the other one turns it into its own): each loads the song as it hears, and the song's
        // time 0 is MP_LEAD after this. Long enough for the slower of the two to have loaded it, and a second over
        // (a big song on a Vita took longer than that, and that one came in with the first notes gone)
        double load = my_load >= 0 ? my_load : PLAT_LOAD_GUESS;
        if (their_load > load)
            load = their_load;
        for (int li = 1; li < P2P_LINKS; li++)
            if (p2p_link_on(li) && LK[li].load > load)
                load = LK[li].load;
        double lead = load + 1.5 - MP_LEAD;
        double at = plat_now_us() / 1e6 + (lead > 3.5 ? lead : 3.5);
        if (bsend(MT_START, &at, 8)) {
            M.start_at = at;
            M.loaded_me = M.loaded_them = M.waiting = false;
            M.go_at = 0;
            for (int li = 0; li < P2P_LINKS; li++)
                LK[li].loaded = false;
        }
    }
    // the host's GO: once every one has loaded the song (or a while on, a build that never says so)
    if (p2p_hosting() && M.waiting && M.loaded_me && M.go_at == 0) {
        bool everyone = M.loaded_them || M.their_caps < 3;
        for (int li = 1; li < P2P_LINKS; li++)
            if (p2p_link_on(li) && LK[li].caps >= 3 && !LK[li].loaded)
                everyone = false;
        double now = plat_now_us() / 1e6;
        if (everyone || now - M.wait_t > 25) {
            double at = now + 0.4;
            bsend(MT_GO, &at, 8);
            M.go_at = at;
        }
    }
}

bool mp_handshake(void)
{
    if (M.their_caps < 3)
        return false;
    for (int li = 1; li < P2P_LINKS; li++)
        if (p2p_link_on(li) && LK[li].caps < 3)
            return false;
    return true;
}

void mp_loaded(void)
{
    M.loaded_me = M.waiting = true;
    M.wait_t = plat_now_us() / 1e6;
    if (!p2p_hosting())
        p2p_send(MT_LOADED, NULL, 0);
}

// how far the host's clock is ahead of this one's, as well as it's known now (0: this is the host)
double mp_clock_off(void)
{
    return p2p_hosting() ? 0 : p2p_clock() - plat_now_us() / 1e6;
}

double mp_go_at(void)
{
    return M.go_at;
}

bool mp_waiting(void)
{
    return M.waiting && M.go_at == 0;
}

void mp_send_chat(const char * text)
{
    if (!text || !text[0] || !mp_active())
        return;
    // the name goes in the words: a build from before this shows the line as it comes
    char out[96];
    snprintf(out, sizeof(out), "%.24s: %s", p2p_my_name(), text);
    int n = (int)strlen(out), k = n - 1;
    while (k > 0 && (out[k] & 0xC0) == 0x80)
        k--;
    unsigned char lead = (unsigned char)out[k];
    if (n - k < (lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1))
        n = k;                          // (cut to fit: no half of a letter at its end)
    out[n] = 0;
    bsend(MT_CHAT, out, n + 1);
    chat_add(out, n);
}

int mp_chat_count(void)
{
    return M.chat_n;
}

const char * mp_chat_line(int back)
{
    return back < 0 || back >= MP_CHAT_LINES || back >= M.chat_n ? "" : M.chat[(M.chat_n - 1 - back) % MP_CHAT_LINES];
}

void mp_choose(Song * s)
{
    if (!s)
        return;
    lobby_reset();
    base_name(s->folder, M.key, sizeof(M.key));
    snprintf(M.name, sizeof(M.name), "%s", s->name);
    snprintf(M.artist, sizeof(M.artist), "%s", s->artist);
    snprintf(M.charter, sizeof(M.charter), "%s", s->charter);
    M.length_ms = s->length_ms;
    snprintf(M.my_folder, sizeof(M.my_folder), "%s", s->folder);
    uint8_t b[500];
    bsend(MT_LOBBY, b, lobby_msg(b));
    send_ready();
    send_pick();                        // (the guest forgets the host's part with each new pick: told it again)
}

const char * mp_song_name(void)
{
    lang_names(NAMES_ONLINE, &M, sizeof(M));
    return M.name;
}

const char * mp_song_artist(void)
{
    return M.artist;
}

Song * mp_song(void)
{
    if (!M.my_folder[0])
        return NULL;
    int i = songs_find(M.my_folder);
    return i >= 0 ? songs_get(i) : NULL;
}

void mp_pick(int part, int diff)
{
    if (part == M.my_part && diff == M.my_diff)
        return;
    M.my_part = part;
    M.my_diff = diff;
    send_pick();
}

void mp_their_pick(int * part, int * diff)
{
    *part = M.their_part;
    *diff = M.their_diff;
}

void mp_ready(bool on)
{
    if (on && (!M.my_folder[0] || (mp_mode() == PM_TOUR && !tour_show)))
        on = false;
    M.me_ready = on;
    send_ready();
}

bool mp_am_ready(void)
{
    return M.me_ready;
}

bool mp_they_ready(void)
{
    return M.they_ready;
}

bool mp_they_have(void)
{
    return M.they_have;
}

double mp_start_at(void)
{
    return M.start_at;
}

void mp_started(void)
{
    M.start_at = -1;                // used: no start again till the next round
    M.theirs_in = false;
    M.atk_n = 0;
    M.pause_in = M.resume_in = false;
    M.sp_n = 0;
    F.out_n = F.in_n = F.in_head = 0;
    F.recent_n = 0;
    F.recent_new = false;
    for (int i = 0; i < MP_PLAYERS; i++)
        PL[i].qn = PL[i].qh = 0, PL[i].st_in = false;
}

void mp_send_pause(double song_t)
{
    bsend(MT_PAUSE, &song_t, 8);
}

void mp_send_resume(double song_t, double at)
{
    uint8_t b[16];
    double host = p2p_hosting() ? at : at + (p2p_clock() - plat_now_us() / 1e6);  // the moment on the host's clock
    memcpy(b, &song_t, 8);
    memcpy(b + 8, &host, 8);
    bsend(MT_RESUME, b, 16);
}

bool mp_pause_in(double * song_t)
{
    if (!M.pause_in)
        return false;
    M.pause_in = false;
    *song_t = M.pause_t;
    return true;
}

bool mp_resume_in(double * song_t, double * at)
{
    if (!M.resume_in)
        return false;
    M.resume_in = false;
    *song_t = M.resume_t;
    *at = M.resume_at;
    return true;
}

void mp_send_sp(int kind, float amount)
{
    uint8_t b[5] = {(uint8_t)kind};
    memcpy(b + 1, &amount, 4);
    bsend(MT_SP, b, 5);
}

bool mp_sp_in(int * kind, float * amount)
{
    if (!M.sp_n)
        return false;
    *kind = M.sp_kind[0];
    *amount = M.sp_amt[0];
    M.sp_n--;
    memmove(M.sp_kind, M.sp_kind + 1, sizeof(int) * (size_t)M.sp_n);
    memmove(M.sp_amt, M.sp_amt + 1, sizeof(float) * (size_t)M.sp_n);
    return true;
}

void mp_send_state(const MpState * s)
{
    uint8_t b[12];
    int32_t sc = s->score, st = s->streak;
    memcpy(b, &sc, 4);
    memcpy(b + 4, &st, 4);
    b[8] = (uint8_t)s->mult;
    b[9] = (uint8_t)(s->pct < 0 ? 0 : s->pct > 100 ? 100 : s->pct);
    b[10] = (uint8_t)(s->rock < 0 ? 0 : s->rock > 1 ? 255 : s->rock * 255);
    b[11] = (uint8_t)(s->sp | s->done << 1 | s->failed << 2 | s->out << 3);
#ifndef __vita__
    if (getenv("GHV_MPLOG"))
        plat_log("mp: sent score %d at %.3f", s->score, plat_now_us() / 1e6);
#endif
    if (s->done)
        bsend(MT_STATE, b, 12);      // the last word: it mustn't be lost
    else
        bsend_fast(MT_STATE, b, 12);
}

const MpState * mp_their_state(void)
{
    return M.theirs_in ? &M.theirs : NULL;
}

void mp_song_over(void)
{
    M.me_ready = false;
    M.start_at = 0;
    bsend(MT_OVER, NULL, 0);
    send_ready();
}

void mp_ask_list(void)
{
    M.list_n = 0;
    M.list_done = false;
    p2p_send(MT_LIST_REQ, NULL, 0);
}

int mp_list(MpSong * out, int max)
{
    int n = M.list_n < max ? M.list_n : max;
    if (out && n)
        memcpy(out, M.list, (size_t)n * sizeof(MpSong));
    return M.list_n;
}

bool mp_list_done(void)
{
    return M.list_done;
}

void mp_get(const char * key)
{
    if (!was_asked(key))
        snprintf(asked_for[asked_n++ % 64], sizeof(asked_for[0]), "%s", key);
    p2p_send(MT_GET, key, (int)strlen(key) + 1);
}

bool mp_transfer(char * in, int in_size, int * in_pct, char * out, int out_size, int * out_pct, int * queued)
{
    in[0] = out[0] = 0;
    *in_pct = *out_pct = 0;
    *queued = M.want_n;
    if (M.receiving) {
        snprintf(in, (size_t)in_size, "%s", M.in_name);
        *in_pct = M.in_total > 0 ? (int)(M.in_got * 100 / M.in_total) : 0;
    }
    if (M.sending) {
        snprintf(out, (size_t)out_size, "%s", M.out_key);
        *out_pct = M.out_total > 0 ? (int)(M.out_sent * 100 / M.out_total) : 0;
    }
    return M.receiving || M.sending;
}

int mp_got(void)
{
    return M.got;
}

void mp_set_mode(int mode)
{
    if (!p2p_hosting() && mp_active())
        return;                         // (the host chooses)
    const int step = mode < M.mode ? PM_COUNT - 1 : 1;
    mode = (mode % PM_COUNT + PM_COUNT) % PM_COUNT;             // (a battle of three or four is all against all)
    while (!mp_mode_can(mode))
        mode = (mode + step) % PM_COUNT;                        // (somebody's build hasn't it: passed over)
    M.mode = mode;
    uint8_t m = (uint8_t)M.mode;
    if (mp_active())
        bsend(MT_MODE, &m, 1);
}

bool mp_mode_can(int mode)
{
    const int need = mode == PM_ARCADE ? 5 : mode == PM_TOUR ? 8 : 0;      // (6 had it with no pedals: an odd match of the two)
    if (!need || !mp_active() || !p2p_hosting())
        return true;                    // (a guest plays what the host says)
    for (int li = 0; li < MP_PLAYERS - 1; li++)
        if (p2p_link_on(li) && (li ? LK[li].caps : M.their_caps) < need)
            return false;
    return true;
}

void mp_pedal(int pd)
{
    static double told;
    const int me = mp_me() < 0 ? 0 : mp_me();
    const double now = plat_now_us() / 1e6;
    if (!mp_active() || me >= MP_PLAYERS || (pedal_of[me] == pd + 1 && now - told < 2))
        return;                         // (again every two seconds: somebody may have come in)
    told = now, pedal_of[me] = (int8_t)(pd + 1);
    const uint8_t b[2] = {(uint8_t)me, (uint8_t)(pd + 1)};
    bsend(MT_PEDAL, b, 2);
}

int mp_player_pedal(int p)
{
    return p >= 0 && p < MP_PLAYERS ? pedal_of[p] - 1 : -1;
}

bool mp_pedals_can(void)
{
    return p2p_hosting() ? mp_mode_can(PM_TOUR) : M.their_caps >= 7;
}

void mp_tour_set(int show, const int32_t tot[MP_PLAYERS])
{
    tour_show = show;
    memcpy(tour_tot, tot, sizeof(tour_tot));
    tour_again();
}

int mp_tour(int32_t tot[MP_PLAYERS])
{
    if (tot)
        memcpy(tot, tour_tot, sizeof(tour_tot));
    return tour_show;
}

int mp_mode(void)
{
    if (!mp_mode_can(M.mode))
        return PM_VERSUS;               // (an older build has come in)
    return M.mode < PM_COUNT ? M.mode : PM_VERSUS;
}

void mp_send_attack(int a)
{
    uint8_t m = (uint8_t)a;
    bsend(MT_ATTACK, &m, 1);        // (every other player: a battle of three or four is all against all)
}

int mp_attack_in(void)
{
    if (!M.atk_n)
        return -1;
    int a = M.atk_in[0];
    memmove(M.atk_in, M.atk_in + 1, sizeof(int) * --M.atk_n);
    return a;
}

// ---- the players: 0 the host, then its guests (two players with no roster: the host and the one guest)

static int them(void)
{
    return p2p_hosting() ? 1 : 0;
}

int mp_players(void)
{
    if (!mp_active())
        return 1;
    return pl_n > 2 ? pl_n : 2;
}

int mp_me(void)
{
    if (p2p_hosting())
        return 0;
    return pl_n && pl_me >= 0 ? pl_me : 1;
}

bool mp_player_on(int p)
{
    if (p < 0 || p >= mp_players())
        return false;
    if (p == mp_me() || p == them())
        return true;
    if (p2p_hosting())
        return p2p_link_on(p - 1);
    return PL[p].name[0] != 0;
}

const char * mp_player_name(int p)
{
    if (p == mp_me())
        return p2p_my_name();
    if (p == them())
        return p2p_other();
    return p >= 0 && p < MP_PLAYERS ? PL[p].name : "";
}

void mp_player_pick(int p, int * part, int * diff)
{
    if (p == mp_me())
        *part = M.my_part, *diff = M.my_diff;
    else if (p == them())
        *part = M.their_part, *diff = M.their_diff;
    else if (p >= 0 && p < MP_PLAYERS && PL[p].part >= 0 && PL[p].diff >= 0)
        *part = PL[p].part, *diff = PL[p].diff;
    else
        *part = *diff = -1;
}

bool mp_player_ready(int p)
{
    if (p == mp_me())
        return M.me_ready;
    if (p == them())
        return M.they_ready;
    return p >= 0 && p < MP_PLAYERS && PL[p].ready;
}

const MpState * mp_player_state(int p)
{
    if (p == them())
        return mp_their_state();
    return p >= 0 && p < MP_PLAYERS && p != mp_me() && PL[p].st_in ? &PL[p].st : NULL;
}

bool mp_player_frame_in(int p, RFrame * f)
{
    if (p == them())
        return mp_frame_in(f);
    if (p < 0 || p >= MP_PLAYERS || !PL[p].qn)
        return false;
    *f = PL[p].q[PL[p].qh];
    PL[p].qh = (PL[p].qh + 1) % FR_PQ;
    PL[p].qn--;
    return true;
}

