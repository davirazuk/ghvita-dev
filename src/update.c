// Asks GitHub for the latest release, and if it's newer than this build fetches update-from-<this build>.zip, or update-full.zip
// from further back. Every file is checked against the zip's manifest before anything's touched; the GH Vita Updater app
// (GHVUPD001) then moves them in with this game closed, because a running game can't write its own app directory
// (update_apply.c). The repository is private, so a read-only token lives in update.txt on the card. It only ever goes to
// GitHub's API, and it's never logged.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>
#include "dl.h"
#include "json.h"
#include "net.h"
#include "plat.h"
#include "update.h"
#include "update_apply.h"

#ifndef GHV_BUILD
#define GHV_BUILD 0
#endif
#define API "https://api.github.com/repos/davirazuk/ghvita"

static volatile UpState state = UP_OFF;
static volatile bool cancelling;
static volatile int64_t got, total;
static int offered;
static int64_t offered_size;
static char asset_url[300], error[160], token[200], news[160];
static double checked_at = -1e9;        // when the last check started, in seconds
static volatile bool told_token;        // the token's trouble is said once a run, not every check
#define RECHECK_S (10 * 60)             // a Vita mostly sleeps instead of quitting, so a run can last days
static char auth[260];
static const char * const json_headers[] = {auth, "Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28", NULL};
static const char * const file_headers[] = {auth, "Accept: application/octet-stream", NULL};
// GitHub's plain web addresses (github.com's releases, raw.githubusercontent.com): no token and none of the API's 60
// requests an hour a network. Every device in one house shared those 60, and a dead token cost each check three of
// them: "the update token can't read the repository [403]" all day
// the builds, public (no token: a dead built-in token stopped every device updating). The code lives elsewhere
// (ghvita-dev); this name was given to the public updates so devices out there find them where they always looked.
// Only the game and its own art: nothing of Guitar Hero's (a device imports World Tour from the player's own disc)
#ifndef WEB                          // (tests: tools/ps5/update_test.sh has it look on this computer)
#define WEB "https://github.com/davirazuk/ghvita"
#endif
#define RAW "https://raw.githubusercontent.com/davirazuk/ghvita/builds"
static const char * const web_headers[] = {"Accept: application/octet-stream", NULL};
static bool web_mode;           // the offer came the web's way: fetched without the token too
static bool pc_delta;           // a PC's update-from-<build>.zip: only the changed files, not the whole package

// a PC's own release and what's in it: Windows a zip of the game, Linux the AppImage (only when run as one)
#if defined(_WIN32) && !defined(_WIN64)
// (a 32-bit Windows - old PCs, the user: "pentiums and 32 bit" - its own release: a 64-bit zip over it wouldn't start)
#define PC_TAG "windows32"
#define PC_ASSET "GHVita-windows32.zip"
#elif defined(_WIN32)
#define PC_TAG "windows"
#define PC_ASSET "GHVita-windows.zip"
#elif defined(GHV_PS5)
// a PS5 (tools/ps5): the files that changed, moved into the title's own folder by the game itself, which then asks to be started again
#define PC_TAG "ps5"
#define PC_ASSET "GHVita-ps5.zip"
#include <sys/stat.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#define PC_LINUX 1
#define PC_TAG "linux"
#define PC_ASSET "GHVita-x86_64.AppImage"
#include <sys/stat.h>
#include <unistd.h>
#endif

static const char * api_base(void)
{
#ifndef __vita__
    if (getenv("GHV_UPDATE_API"))
        return getenv("GHV_UPDATE_API");
#endif
    return API;
}

static void path_of(char * out, size_t size, const char * name)
{
    snprintf(out, size, "%supdate/%s", plat_data_dir(), name);
}

static void fail(const char * why)
{
    snprintf(error, sizeof(error), "%s", why);
    plat_log("update: %s", why);
    state = UP_FAILED;
}

// The builds are public: asked as anyone, no token (the built-in one expired and every check and download began
// with a 401 - "GitHub refused the update token (expired?)" on the user's screen)
static bool skip_file_token = true;
static bool no_token = true;

static bool read_token(void)
{
    char path[300];
    snprintf(path, sizeof(path), "%supdate.txt", plat_data_dir());
    FILE * f = skip_file_token ? NULL : fopen(path, "r");
    token[0] = 0;
    if (f) {
        if (!fgets(token, sizeof(token), f))
            token[0] = 0;
        fclose(f);
    }
#ifndef __vita__
    if (getenv("GHV_UPDATE_TOKEN"))
        snprintf(token, sizeof(token), "%s", getenv("GHV_UPDATE_TOKEN"));
#endif
    token[strcspn(token, " \t\r\n")] = 0;
    if (!token[0] || no_token) {
        // no token, or none GitHub takes: asked as anyone (works once the repository is public)
        snprintf(auth, sizeof(auth), "X-GHVita: no-token");
        return true;
    }
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", token);
    return true;
}

#ifndef PC_TAG
// the newest build by the web: "latest" names its tag by where it redirects; the update for this build is its asset
// update-from-<build>.zip, or update-full.zip. True when this answered (an offer or none); false: ask the API
static bool web_release_check(void)
{
    char loc[400];
    if (!http_location(WEB "/releases/latest", loc, sizeof(loc), NULL))
        return false;
    const char * t = strstr(loc, "/releases/tag/");
    if (!t || t[14] != 'v' || t[15] < '0' || t[15] > '9')
        return false;               // (a private repository, or "latest" isn't a build: the API sorts it out)
    char tag[32];
    snprintf(tag, sizeof(tag), "%s", t + 14);
    tag[strcspn(tag, "/?#")] = 0;
    int version = atoi(tag + 1);
    plat_log("update: this is build %d, the latest release is %s (web)", GHV_BUILD, tag);
    asset_url[0] = 0;
    web_mode = true;
    if (version <= GHV_BUILD) {
        state = UP_NONE;
        return true;
    }
    char url[300];
    snprintf(url, sizeof(url), WEB "/releases/download/%s/update-from-%d.zip", tag, GHV_BUILD);
    int64_t sz = http_head_size(url, NULL);
    if (sz < 0) {
        snprintf(url, sizeof(url), WEB "/releases/download/%s/update-full.zip", tag);
        sz = http_head_size(url, NULL);
    }
    if (sz < 0) {
        state = UP_NONE;
        return true;
    }
    snprintf(asset_url, sizeof(asset_url), "%s", url);
    offered_size = sz;
    offered = version;
    state = UP_AVAILABLE;
    return true;
}
#endif

#ifdef __PROSPERO__
#include "ps5_update.inc"
#endif

static int release_check(void)
{
    char err[160] = "", url[300];
    if (!plat_net_up(err, sizeof(err))) {
        state = UP_NONE;                // no Wi-Fi is no news, not an error
        return 0;
    }
#ifdef PC_TAG
#ifdef GHV_PS5
#ifdef __PROSPERO__
    if (getenv("GHV_PS5_SEALED")) {
        state = UP_NONE;
        return 0;
    }
    // the PC's own build when one's put here (a companion running on the computer); GitHub's ps5
    // release is the proper way and comes next, whenever the PC has nothing newer
    pc_update(false);
    if (state != UP_NONE)
        return 0;
#else
    // The in-place installer is only used by the desktop test harness.
    if (getenv("GHV_PS5_SEALED") || !getenv("GHV_PS5_INPLACE")) {
        state = UP_NONE;
        return 0;
    }
#endif
#endif
#ifdef PC_LINUX
    if (!getenv("APPIMAGE")) {
        state = UP_NONE;            // a build run from its folder (development): nothing to update
        return 0;
    }
#endif
    {
        // the web's way first (no token, no API quota): the release's version.txt, and its whole game beside it
        char * vb = NULL;
        size_t vl = 0;
        HttpReq vr = {.url = WEB "/releases/download/" PC_TAG "/version.txt", .headers = web_headers, .stall_s = 15};
        int vs = http_fetch(&vr, &vb, &vl, err, sizeof(err));
        int version = vs == 200 && vb ? atoi(vb) : 0;
        free(vb);
#ifdef GHV_PS5
        if (version > 0 && version <= GHV_BUILD) {
            plat_log("update: this is build %d, the newest there is", GHV_BUILD);
            state = UP_NONE;
            return 0;
        }
#endif
        const char * asset = PC_ASSET;
        int64_t sz = -1;
        // Only what changed since this build: the whole package is hundreds of MB of art that hasn't moved. Windows
        // merges a partial GHVita/ folder over the install; Linux's AppRun runs the updated binary from the data
        // folder with the changed files over the AppImage's art. A build with no delta gets the whole package.
        char delta[64];
        snprintf(delta, sizeof(delta), "update-from-%d.zip", GHV_BUILD);
        pc_delta = false;
        if (version > GHV_BUILD) {
            snprintf(url, sizeof(url), WEB "/releases/download/" PC_TAG "/%s", delta);
            sz = http_head_size(url, NULL);
            if (sz >= 0) {
                asset = delta;
                pc_delta = true;
                plat_log("update: the %d MB delta, not the whole game", (int)(sz / 1048576));
            }
        }
        if (sz < 0 && version > 0)
            sz = http_head_size(WEB "/releases/download/" PC_TAG "/" PC_ASSET, NULL);
        if (version > 0 && sz >= 0) {
            web_mode = true;
            snprintf(asset_url, sizeof(asset_url), WEB "/releases/download/" PC_TAG "/%s", asset);
            offered_size = sz;
            plat_log("update: this is build %d, the PC's latest is %d (web)", GHV_BUILD, version);
            if (version > GHV_BUILD) {
                offered = version;
                state = UP_AVAILABLE;
            } else
                state = UP_NONE;
            return 0;
        }
        web_mode = false;
    }
    snprintf(url, sizeof(url), "%s/releases/tags/" PC_TAG, api_base());     // the PC's own release
#else
    web_mode = false;
#ifndef __vita__
    if (!getenv("GHV_UPDATE_API"))
#endif
        if (web_release_check())
            return 0;
    web_mode = false;
    snprintf(url, sizeof(url), "%s/releases/latest", api_base());
#endif
    char * body = NULL;
    size_t len = 0;
    HttpReq r = {.url = url, .headers = json_headers, .stall_s = 15};
    int status = http_fetch(&r, &body, &len, err, sizeof(err));
    Json * j = status == 200 && body ? json_parse(body, len) : NULL;
    free(body);
    if (!j && (status == 401 || status == 403 || status == 404) && !skip_file_token) {
        // an old token in update.txt (a card or a phone keeps it for ever): try again with the game's own
        char path[300];
        snprintf(path, sizeof(path), "%supdate.txt", plat_data_dir());
        FILE * uf = fopen(path, "r");
        if (uf) {
            fclose(uf);
            skip_file_token = true;
            plat_log("update: update.txt's token got %d, trying the built-in one", status);
            if (read_token()) {
                body = NULL;
                len = 0;
                HttpReq r2 = {.url = url, .headers = json_headers, .stall_s = 15};
                status = http_fetch(&r2, &body, &len, err, sizeof(err));
                j = status == 200 && body ? json_parse(body, len) : NULL;
                free(body);
            }
        }
    }
    if (!j && (status == 401 || status == 403 || status == 404) && !no_token) {
        no_token = true;
        plat_log("update: the token got %d, asking without one", status);
        read_token();
        body = NULL;
        len = 0;
        HttpReq r3 = {.url = url, .headers = json_headers, .stall_s = 15};
        status = http_fetch(&r3, &body, &len, err, sizeof(err));
        j = status == 200 && body ? json_parse(body, len) : NULL;
        free(body);
        (void)0;
    }
    if (!j) {
        plat_log("update: the check got %d", status);
        // a fine-grained token expires, and one without this repository reads it as missing (404): say so, or the game just
        // quietly stops updating
        if ((status == 401 || status == 403) && !told_token) {
            told_token = true;
            snprintf(news, sizeof(news), "Updates: GitHub didn't answer this time (it'll try again later) [%d]", status);
        }
        state = UP_NONE;
        return 0;
    }
    char tag[32], want[48], name[64], link[300];
    const Json * rel = j;       // the release offered: GitHub's "latest", or the newest build's (below)
#ifndef PC_TAG
    if (!(json_str(json_get(j, "tag_name"), "", tag, sizeof(tag))[0] == 'v' && tag[1] >= '0' && tag[1] <= '9')) {
        // "latest" is another kind of release (one made after the newest build): the newest vN of the last few instead
        snprintf(url, sizeof(url), "%s/releases?per_page=20", api_base());
        char * lb = NULL;
        size_t ll = 0;
        HttpReq lr = {.url = url, .headers = json_headers, .stall_s = 15};
        Json * list = http_fetch(&lr, &lb, &ll, err, sizeof(err)) == 200 && lb ? json_parse(lb, ll) : NULL;
        free(lb);
        const Json * best = NULL;
        int best_v = 0;
        for (const Json * e = list && list->type == J_ARR ? list->child : NULL; e; e = e->next) {
            const char * et = json_str(json_get(e, "tag_name"), "", tag, sizeof(tag));
            const Json * pre = json_get(e, "prerelease"), * draft = json_get(e, "draft");
            int ev = et[0] == 'v' ? atoi(et + 1) : 0;
            if (ev > best_v && !(pre && pre->b) && !(draft && draft->b)) {
                best_v = ev;
                best = e;
            }
        }
        if (best) {
            json_free(j);
            j = list;
            rel = best;
        } else
            json_free(list);
    }
#endif
    const char * t = json_str(json_get(rel, "tag_name"), "", tag, sizeof(tag));
    int version = t[0] == 'v' ? atoi(t + 1) : 0;
#ifdef PC_TAG
    {
        // the PC's release: its version.txt says the build. The small delta for this build when the release has one
        // (update-from-<build>.zip), the whole package otherwise: Windows merges it over the install, Linux runs
        // its binary from the data folder with its changed files over the AppImage's art.
        char vurl[300] = "", full_url[300] = "";
        int64_t full_size = 0;
        char want[64];
        snprintf(want, sizeof(want), "update-from-%d.zip", GHV_BUILD);
        pc_delta = false;
        const Json * assets = json_get(j, "assets");
        for (const Json * a = assets ? assets->child : NULL; a; a = a->next) {
            const char * n = json_str(json_get(a, "name"), "", name, sizeof(name));
            if (!strcmp(n, "version.txt"))
                snprintf(vurl, sizeof(vurl), "%s", json_str(json_get(a, "url"), "", link, sizeof(link)));
            if (!strcmp(n, PC_ASSET)) {
                snprintf(full_url, sizeof(full_url), "%s", json_str(json_get(a, "url"), "", link, sizeof(link)));
                full_size = (int64_t)json_num(json_get(a, "size"), 0);
            }
            if (want[0] && !strcmp(n, want)) {
                snprintf(asset_url, sizeof(asset_url), "%s", json_str(json_get(a, "url"), "", link, sizeof(link)));
                offered_size = (int64_t)json_num(json_get(a, "size"), 0);
                pc_delta = true;
            }
        }
        json_free(j);
        if (!asset_url[0] && full_url[0]) {
            snprintf(asset_url, sizeof(asset_url), "%s", full_url);
            offered_size = full_size;
        }
        version = 0;
        if (vurl[0] && asset_url[0]) {
            char * vb = NULL;
            size_t vl = 0;
            HttpReq vr = {.url = vurl, .headers = file_headers, .stall_s = 15};
            if (http_fetch(&vr, &vb, &vl, err, sizeof(err)) == 200 && vb)
                version = atoi(vb);
            free(vb);
        }
        plat_log("update: this is build %d, the PC's latest is %d", GHV_BUILD, version);
        if (version > GHV_BUILD) {
            offered = version;
            state = UP_AVAILABLE;
        } else
            state = UP_NONE;
        return 0;
    }
#endif
    plat_log("update: this is build %d, the latest release is %s", GHV_BUILD, t);
    asset_url[0] = 0;
    if (version > GHV_BUILD) {
        snprintf(want, sizeof(want), "update-from-%d.zip", GHV_BUILD);
        const Json * assets = json_get(rel, "assets");
        for (const Json * a = assets ? assets->child : NULL; a; a = a->next) {
            const char * n = json_str(json_get(a, "name"), "", name, sizeof(name));
            bool exact = !strcmp(n, want);
            if (exact || (!strcmp(n, "update-full.zip") && !asset_url[0])) {
                snprintf(asset_url, sizeof(asset_url), "%s", json_str(json_get(a, "url"), "", link, sizeof(link)));
                offered_size = (int64_t)json_num(json_get(a, "size"), 0);
            }
            if (exact)
                break;
        }
        if (asset_url[0]) {
            offered = version;
            state = UP_AVAILABLE;
        } else
            state = UP_NONE;
    } else
        state = UP_NONE;
    json_free(j);
    return 0;
}

// The second way builds arrive: the repository's "builds" branch, pushed straight from a build machine, with no release
// and no GitHub Actions needed. <platform>/version.txt is the build; parts.txt names the pieces (each under GitHub's
// 100 MB a file) that joined make the very file a release would carry. The newer of the two is offered.
#if defined(_WIN32) && defined(_WIN64)
#define BRANCH_PLAT "windows"       // (64-bit: the builds branch has no 32-bit Windows)
#elif defined(__vita__)
#define BRANCH_PLAT "vita"
#elif defined(PC_LINUX)
#define BRANCH_PLAT "linux"
#endif
#define MAX_PARTS 16
static char part_url[MAX_PARTS][200];
static int64_t part_size[MAX_PARTS];
static int parts;                       // 0: the offer is a release's asset; else these pieces, joined in order
static int64_t parts_done;              // the bytes of the pieces already down (progress across them all)
// through the API with the same token (the repository is private), each file as it is
static const char * const raw_headers[] = {auth, "Accept: application/vnd.github.raw", "X-GitHub-Api-Version: 2022-11-28", NULL};

#ifdef BRANCH_PLAT
static void branch_check(void)
{
    char err[160] = "", url[300];
    char * body = NULL;
    size_t len = 0;
    bool web = web_mode;
    if (web)
        snprintf(url, sizeof(url), RAW "/" BRANCH_PLAT "/version.txt");
    else
        snprintf(url, sizeof(url), "%s/contents/" BRANCH_PLAT "/version.txt?ref=builds", api_base());
    HttpReq r = {.url = url, .headers = web ? web_headers : raw_headers, .stall_s = 15};
    int status = http_fetch(&r, &body, &len, err, sizeof(err));
    int version = status == 200 && body ? atoi(body) : 0;
    free(body);
    int best = offered > GHV_BUILD ? offered : GHV_BUILD;
    plat_log("update: the builds branch has build %d (status %d)", version, status);
    if (version <= best)
        return;
    body = NULL;
    len = 0;
    if (web)
        snprintf(url, sizeof(url), RAW "/" BRANCH_PLAT "/parts.txt");
    else
        snprintf(url, sizeof(url), "%s/contents/" BRANCH_PLAT "/parts.txt?ref=builds", api_base());
    HttpReq pr = {.url = url, .headers = web ? web_headers : raw_headers, .stall_s = 15};
    if (http_fetch(&pr, &body, &len, err, sizeof(err)) != 200 || !body) {
        free(body);
        return;
    }
    int n = 0;
    int64_t all = 0;
    for (char * line = strtok(body, "\r\n"); line && n < MAX_PARTS; line = strtok(NULL, "\r\n")) {
        char name[100];
        long long size = 0;
        if (sscanf(line, "%99s %lld", name, &size) == 2 && size > 0 && !strchr(name, '/') && !strstr(name, "..")) {
            if (web)
                snprintf(part_url[n], sizeof(part_url[n]), RAW "/" BRANCH_PLAT "/%s", name);
            else
                snprintf(part_url[n], sizeof(part_url[n]), "%s/contents/" BRANCH_PLAT "/%s?ref=builds", api_base(), name);
            part_size[n++] = size;
            all += size;
        }
    }
    free(body);
    if (!n)
        return;
    parts = n;
    offered = version;
    offered_size = all;
    state = UP_AVAILABLE;
}
#endif

static int check_thread(void * arg)
{
    (void)arg;
    parts = 0;
    offered = 0;
    release_check();
#ifdef BRANCH_PLAT
#ifdef PC_LINUX
    if (!getenv("APPIMAGE"))
        return 0;                       // run from its folder (development): nothing to update
#endif
    UpState was = state;
    if (was != UP_AVAILABLE)
        offered = 0;
    state = UP_CHECKING;
    branch_check();
    if (state == UP_CHECKING)
        state = was;
#endif
    return 0;
}

void update_check(bool now)
{
#if defined(__ANDROID__)
    (void)now;
    return;                     // a phone updates through its own app (GHVitaActivity)
#endif
    // at the first menu, then again every RECHECK_S or on waking (now) while nothing's on offer: before, it asked once a
    // launch, and a Vita that only ever sleeps never asked again
    double t = plat_now_us() / 1e6;
    bool again = (state == UP_NONE || state == UP_FAILED) && (now || t - checked_at >= RECHECK_S);
    if ((state != UP_OFF && !again) || (state == UP_OFF && t - checked_at < 5))
        return;
    checked_at = t;                     // also spaces out looking for update.txt when there isn't one
    if (!read_token())
        return;
    state = UP_CHECKING;
    plat_thread("update", check_thread, NULL, PLAT_BACKGROUND);
}

// every file there, at its size, with its CRC
static bool verify(const char * dir, char * why, size_t size)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.txt", dir);
    FILE * f = fopen(path, "r");
    if (!f) {
        snprintf(why, size, "the update has no list of files");
        return false;
    }
    static unsigned char buf[64 * 1024];
    char line[400];
    int files = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof(line), f)) {
        long long want;
        unsigned crc;
        int at = 0;
        if (sscanf(line, "%lld %x %n", &want, &crc, &at) < 2 || !at)
            continue;
        line[strcspn(line, "\r\n")] = 0;
        const char * name = line + at;
        if (!update_path_ok(name)) {
            snprintf(why, size, "the update names a file it shouldn't");
            ok = false;
            break;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        FILE * in = fopen(path, "rb");
        if (!in) {
            snprintf(why, size, "the update is missing %s", name);
            ok = false;
            break;
        }
        uLong c = crc32(0, NULL, 0);
        long long have = 0;
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            c = crc32(c, buf, (uInt)n);
            have += n;
        }
        fclose(in);
        if (have != want || (unsigned)c != crc) {
            snprintf(why, size, "%s arrived damaged", name);
            ok = false;
        }
        files++;
    }
    fclose(f);
    if (ok && !files) {
        snprintf(why, size, "the update is empty");
        ok = false;
    }
    return ok;
}

static void wipe(const char * dir)
{
    dl_remove_tree(dir);
}

static int get_thread(void * arg)
{
    (void)arg;
    char zip[300], dir[300], old[300], err[160] = "";
    path_of(dir, sizeof(dir), "");
    update_mkdirs(dir);
    path_of(zip, sizeof(zip), "update.zip");
    path_of(dir, sizeof(dir), "new");
    path_of(old, sizeof(old), "old");
    wipe(dir);
    int status;
    parts_done = 0;
    if (parts) {
        // the builds branch: each piece down, then onto the end of the whole
        char piece[320];
        snprintf(piece, sizeof(piece), "%s.piece", zip);
        FILE * whole = fopen(zip, "wb");
        status = whole ? 200 : 0;
        for (int i = 0; whole && i < parts && status == 200 && !cancelling; i++) {
            HttpReq r = {.url = part_url[i], .headers = web_mode ? web_headers : raw_headers, .to_file = piece, .cancel = &cancelling, .done = &got, .total = &total, .stall_s = 30};
            status = http_fetch(&r, NULL, NULL, err, sizeof(err));
            FILE * in = status == 200 ? fopen(piece, "rb") : NULL;
            int64_t have = 0;
            if (in) {
                static unsigned char buf[64 * 1024];
                size_t k;
                while ((k = fread(buf, 1, sizeof(buf), in)) > 0) {
                    if (fwrite(buf, 1, k, whole) != k) {
                        status = 0;
                        snprintf(err, sizeof(err), "the disk is full");
                        break;
                    }
                    have += k;
                }
                fclose(in);
            }
            remove(piece);
            if (status == 200 && have != part_size[i]) {
                status = 0;
                snprintf(err, sizeof(err), "piece %d of the download came out the wrong size", i + 1);
            }
            parts_done += have;
            got = 0;
        }
        if (whole && fclose(whole) != 0 && status == 200)
            status = 0;
    } else {
        HttpReq r = {.url = asset_url, .headers = web_mode ? web_headers : file_headers, .to_file = zip, .cancel = &cancelling, .done = &got, .total = &total, .stall_s = 30};
        status = http_fetch(&r, NULL, NULL, err, sizeof(err));
    }
    if (cancelling) {
        remove(zip);
        state = UP_AVAILABLE;
        return 0;
    }
    if (status != 200) {
        remove(zip);
        if (status == 404)
            fail("the new build was still being uploaded: try again in a few minutes");
        else if (status == 401 || status == 403)
            fail("GitHub said no to the download: try again in a little while");
        else
            fail(err[0] ? err : "the download stopped");
        return 0;
    }
    state = UP_UNPACKING;
    char why[160] = "";
#ifdef PC_LINUX
    if (pc_delta) {
        // only the changed files: kept in the data folder (the AppImage can't be written to). AppRun runs this
        // binary with those files over the AppImage's art, so the next start is the new build.
        char ldir[300], exe[400];
        path_of(ldir, sizeof(ldir), "linux");
        wipe(ldir);
        snprintf(exe, sizeof(exe), "%s/GHVita/GHVita", ldir);
        bool ok = dl_extract_archive(zip, ldir, why, sizeof(why));
        FILE * ef = ok ? fopen(exe, "rb") : NULL;
        if (ef)
            fclose(ef);
        else {
            ok = false;
            if (!why[0])
                snprintf(why, sizeof(why), "the update has no game in it");
        }
        remove(zip);
        if (!ok) {
            wipe(ldir);
            fail(why[0] ? why : "the update wouldn't unpack");
            return 0;
        }
        chmod(exe, 0755);
        state = UP_READY;
        return 0;
    }
    // the AppImage is the whole game: kept as it came, made runnable
    struct stat lst;
    bool kept = stat(zip, &lst) == 0 && lst.st_size > 1000000;
    if (kept) {
        char img[320];
        path_of(img, sizeof(img), "GHVita.AppImage");
        kept = rename(zip, img) == 0;
        chmod(img, 0755);
    } else
        snprintf(why, sizeof(why), "the download came out too small");
    if (!kept) {
        remove(zip);
        fail(why[0] ? why : "couldn't keep the download");
        return 0;
    }
    state = UP_READY;
    return 0;
#endif
#ifdef _WIN32
    char exe[400];
    snprintf(exe, sizeof(exe), "%s/GHVita/GHVita.exe", dir);
    FILE * ef = NULL;
    bool ok = dl_extract_archive(zip, dir, why, sizeof(why)) && (ef = fopen(exe, "rb")) != NULL;
    if (ef)
        fclose(ef);
    else if (!why[0])
        snprintf(why, sizeof(why), "the download has no GHVita.exe");
#else
    bool ok = dl_extract_archive(zip, dir, why, sizeof(why)) && verify(dir, why, sizeof(why));
#endif
    remove(zip);
    if (!ok) {
        wipe(dir);
        fail(why[0] ? why : "the update wouldn't unpack");
        return 0;
    }
    wipe(old);
    state = UP_READY;
    return 0;
}

void update_get(void)
{
    if (state != UP_AVAILABLE && state != UP_FAILED)
        return;
    cancelling = false;
    got = total = 0;
    error[0] = 0;
#ifdef __PROSPERO__
    state = UP_DOWNLOADING;         // (it downloads and puts itself in: no PC needed any more)
#else
    state = UP_DOWNLOADING;
#endif
    plat_thread("update", get_thread, NULL, PLAT_BACKGROUND);
}

void update_cancel(void)
{
    cancelling = true;
}

static void app_dir(char * out, size_t size)
{
    snprintf(out, size, "%s", plat_app_dir());
    size_t n = strlen(out);
    if (n && out[n - 1] == '/')
        out[n - 1] = 0;
}

#ifdef _WIN32
#include <dirent.h>
#include <windows.h>
#include <sys/stat.h>
// the new files over the game's own (it's running: Windows lets a running exe or DLL be renamed, not overwritten, so
// each old file steps aside as name.old, cleared at the next start); data/ (songs, saves) is left alone
static int win_move_tree(const char * from, const char * to, char * why, size_t size)
{
    DIR * d = opendir(from);
    if (!d)
        return 0;
    int n = 0;
    struct dirent * e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char src[700], dst[700], aside[720];
        snprintf(src, sizeof(src), "%s/%s", from, e->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", to, e->d_name);
        struct stat st;
        if (stat(src, &st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (!strcmp(to, ".") && !strcmp(e->d_name, "data"))
                continue;
            _mkdir(dst);
            int k = win_move_tree(src, dst, why, size);
            if (k < 0) {
                closedir(d);
                return k;
            }
            n += k;
            continue;
        }
        snprintf(aside, sizeof(aside), "%s.old", dst);
        DeleteFileA(aside);
        MoveFileExA(dst, aside, MOVEFILE_REPLACE_EXISTING);
        if (!MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            snprintf(why, size, "couldn't put %s in place", e->d_name);
            MoveFileExA(aside, dst, MOVEFILE_REPLACE_EXISTING);
            closedir(d);
            return -1;
        }
        n++;
    }
    closedir(d);
    return n;
}

// the files a last update set aside
static void win_clear_old(const char * dir)
{
    DIR * d = opendir(dir);
    if (!d)
        return;
    struct dirent * e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (!strcmp(dir, ".") && !strcmp(e->d_name, "data")))
            continue;
        char p[700];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st))
            continue;
        size_t l = strlen(e->d_name);
        if (S_ISDIR(st.st_mode))
            win_clear_old(p);
        else if (l > 4 && !strcmp(e->d_name + l - 4, ".old"))
            DeleteFileA(p);
    }
    closedir(d);
}
#endif

void update_install(void)
{
#ifdef PC_LINUX
    {
        const char * me = getenv("APPIMAGE");
        char res[320];
        if (pc_delta) {
            // the changed files are already beside the songs: start again, and AppRun picks the new binary up
            path_of(res, sizeof(res), "result.txt");
            FILE * rf = fopen(res, "w");
            if (rf) {
                fprintf(rf, "ok 1\n");
                fclose(rf);
            }
            plat_log("update: starting build %d from the data folder", offered);
            if (me)
                execl(me, me, (char *)NULL);
            char exe[400];
            path_of(exe, sizeof(exe), "linux/GHVita/GHVita");
            execl(exe, exe, (char *)NULL);
            fail("couldn't start the updated game");
            return;
        }
        // the new AppImage in the old one's place (a running file can be replaced on Linux), then started instead
        char img[320], tmp[600];
        // a full AppImage is newer than any data-folder delta it replaces: don't let AppRun keep running that one
        char stale[300];
        path_of(stale, sizeof(stale), "linux");
        wipe(stale);
        path_of(img, sizeof(img), "GHVita.AppImage");
        path_of(res, sizeof(res), "result.txt");
        bool ok = me && me[0];
        if (ok) {
            snprintf(tmp, sizeof(tmp), "%s.new", me);
            if (rename(img, me) != 0) {
                // another drive: copied beside it, then swapped
                FILE * in = fopen(img, "rb"), * out = in ? fopen(tmp, "wb") : NULL;
                static char buf[1 << 16];
                size_t n;
                ok = in && out;
                while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0)
                    ok = fwrite(buf, 1, n, out) == n;
                if (in)
                    fclose(in);
                if (out)
                    ok = fclose(out) == 0 && ok;
                ok = ok && rename(tmp, me) == 0;
                remove(img);
            }
            chmod(me, 0755);
        }
        FILE * rf = fopen(res, "w");
        if (rf) {
            fprintf(rf, ok ? "ok 1\n" : "failed couldn't replace the AppImage\n");
            fclose(rf);
        }
        if (!ok) {
            fail("couldn't replace the AppImage");
            return;
        }
        execl(me, me, (char *)NULL);
        exit(0);
    }
#endif
#ifdef _WIN32
    {
        char from[320], why[200] = "", res[320];
        path_of(from, sizeof(from), "new/GHVita");
        int n = win_move_tree(from, ".", why, sizeof(why));
        path_of(res, sizeof(res), "result.txt");
        FILE * rf = fopen(res, "w");
        if (rf) {
            if (n > 0)
                fprintf(rf, "ok %d\n", n);
            else
                fprintf(rf, "failed %s\n", why[0] ? why : "nothing to put in");
            fclose(rf);
        }
        if (n <= 0) {
            fail(why[0] ? why : "the update had nothing in it");
            return;
        }
        // the new game, started in this one's place
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        char cmd[] = "GHVita.exe";
        if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        exit(0);
    }
#endif

    char dir[300], old[300], app[300], flag[300];
    path_of(dir, sizeof(dir), "new");
    path_of(old, sizeof(old), "old");
    path_of(flag, sizeof(flag), "pending");
    app_dir(app, sizeof(app));
#ifdef GHV_PS5
    // (all of it or none: update_apply puts back what it had moved when one won't go. The program's own file can be moved while it runs: it's in memory whole)
    char why[200] = "", res[320];
    const int n = update_apply(dir, app, old, why, sizeof(why));
    path_of(res, sizeof(res), "result.txt");
    FILE * rf = fopen(res, "w");
    if (rf) {
        if (n > 0)
            fprintf(rf, "ok %d\n", n);
        else
            fprintf(rf, "failed %s\n", why[0] ? why : "nothing to put in");
        fclose(rf);
    }
    if (n <= 0) {
        wipe(dir);
        fail(why[0] ? why : "the update had nothing in it");
        return;
    }
    // (a program that isn't marked as one won't be started)
    snprintf(res, sizeof(res), "%s/eboot.bin", app);
    chmod(res, 0777);
    plat_log("update: build %d is in place, %d files", offered, n);
    state = UP_DONE;
    return;
#endif
    FILE * f = fopen(flag, "w");
    if (f) {
        fprintf(f, "%d\n%s\n", offered, strrchr(app, '/') ? strrchr(app, '/') + 1 : app);     // (and whose it is: src/updater_main.c)
        fclose(f);
    }
    plat_log("update: handing over for build %d", offered);
    plat_run_updater(dir, app, old);
    remove(flag);
    fail("the Stage Dive Updater app isn't installed");
}

void update_boot(void)
{
#if defined(__ANDROID__)
    return;
#endif
#ifdef PC_TAG
    {
#ifdef _WIN32
        win_clear_old(".");
#endif
        char res[320], line[200] = "", nd[320];
        path_of(nd, sizeof(nd), "new");
        wipe(nd);
#ifdef GHV_PS5
        path_of(nd, sizeof(nd), "old");
        wipe(nd);                       // (what the last one replaced: it started, so it's not wanted back)
        path_of(nd, sizeof(nd), "new");
        wipe(nd);                       // (its manifest is all that's left of the moved-in update)
#endif
        path_of(res, sizeof(res), "result.txt");
        FILE * rf = fopen(res, "r");
        if (rf) {
            if (!fgets(line, sizeof(line), rf))
                line[0] = 0;
            fclose(rf);
            remove(res);
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "ok", 2))
                snprintf(news, sizeof(news), "Guitar Hero: Stage Dive updated to build %d", GHV_BUILD);
            else
                snprintf(news, sizeof(news), "Stage Dive update didn't go in: %s", line);
        }
        return;
    }
#endif
    char flag[300], path[300], line[200] = "";
    path_of(flag, sizeof(flag), "pending");
    FILE * f = fopen(flag, "r");
    if (f) {                            // power went while the updater ran
        bool tried = fgets(line, sizeof(line), f) && line[0] == 'r';
        fclose(f);
        if (tried) {
            remove(flag);
            snprintf(news, sizeof(news), "Stage Dive update didn't finish");
            plat_log("update: %s", news);
        } else if ((f = fopen(flag, "w"))) {
            char dir[300], old[300], app[300];
            path_of(dir, sizeof(dir), "new");
            path_of(old, sizeof(old), "old");
            app_dir(app, sizeof(app));
            fprintf(f, "r\n%s\n", strrchr(app, '/') ? strrchr(app, '/') + 1 : app);
            fclose(f);
            plat_run_updater(dir, app, old);
            remove(flag);
        }
    }
    path_of(path, sizeof(path), "result.txt");
    if ((f = fopen(path, "r"))) {
        if (!fgets(line, sizeof(line), f))
            line[0] = 0;
        fclose(f);
        remove(path);
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "ok", 2)) {
            snprintf(news, sizeof(news), "Guitar Hero: Stage Dive updated to build %d", GHV_BUILD);
            // in and started: the files it replaced and the staging folder go (an update of the art left a hundred
            // MB of the old ones on the card till the next update)
            char dir[300], old[300];
            path_of(dir, sizeof(dir), "new");
            path_of(old, sizeof(old), "old");
            wipe(dir);
            wipe(old);
        } else
            snprintf(news, sizeof(news), "Stage Dive update didn't go in: %s", line);
        plat_log("update: %s", news);
    }
}

const char * update_news(void)
{
    static char said[160];
    if (!news[0] || !strcmp(news, said))
        return NULL;
    snprintf(said, sizeof(said), "%s", news);
    return said;
}

UpState update_state(void) { return state; }
int update_version(void) { return offered; }
int update_this(void) { return GHV_BUILD; }
int64_t update_size(void) { return offered_size; }
const char * update_error(void) { return error; }
void update_progress(int64_t * done, int64_t * all)
{
    if (parts) {
        *done = parts_done + got;       // across every piece of a builds-branch download
        *all = offered_size;
    } else {
        *done = got;
        *all = total;
    }
}
