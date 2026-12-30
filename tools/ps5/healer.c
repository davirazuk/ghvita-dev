// image-healer: ShadowMount's exFAT image installs break at every console reboot (the loop-mount
// dies, the tile points nowhere, nothing re-mounts). This payload sits in pldmgr's autoload and
// converts every image title into a FOLDER install, hands-free, the way it was done by hand:
//
//   1. find every finished download  (<TID>.exfat.complete in the homebrew roots)
//   2. skip titles already converted (their folder is registered: no mount_img.lnk) or running
//   3. unpack the image through ShadowMount's own API (POST /api/v1/games/unpack), wait it out
//   4. drop the image's line from /data/shadowmount/manual.lst (rename-over, the watcher sees it)
//   5. rename the image to .moved; the scanner's 300 s auto-remove then flips the registration
//      to the unpacked folder — which nullfs-mounts at every launch, reboots included
//
// one title per pass, two minutes between passes, log at /data/shadowmount/healer.log

#include <dirent.h>
#include <errno.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

int sceNetInit(void);
int sceNetPoolCreate(const char *, int, int);

#define API_PORT 10101
#define LOGPath "/data/shadowmount/healer.log"
#define STATE_WAIT 300                 // the scanner's remove_delay_seconds
// ShadowMount's API answers on the console's LAN address; 127.0.0.1 as the first try
static const char * const api_hosts[] = {"127.0.0.1", "192.168.15.48", NULL};

static FILE * logf;

static void logf_line(const char * fmt, ...)
{
    va_list ap;
    time_t t = time(NULL);
    struct tm tm;
    char stamp[32];
    localtime_r(&t, &tm);
    strftime(stamp, sizeof(stamp), "%m-%d %H:%M:%S", &tm);
    if (!logf) {
        logf = fopen(LOGPath, "a");
        if (!logf) logf = fopen("/data/healer.log", "a");
        if (!logf) logf = fopen("/data/shadowmount/healer.log.txt", "a");
    }
    if (!logf) return;
    fprintf(logf, "[%s] ", stamp);
    va_start(ap, fmt);
    vfprintf(logf, fmt, ap);
    va_end(ap);
    fputc('\n', logf);
    fflush(logf);
}

// one HTTP/1.1 POST to the local ShadowMount API; body_out (malloc'd, NUL-terminated) optional
static int http_post(const char * path, const char * body, char ** body_out)
{
    int s = -1;
    const char * host = NULL;
    for (int h = 0; api_hosts[h] && s < 0; h++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) {
            logf_line("socket() failed: errno=%d", errno);
            return 0;
        }
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons(API_PORT);
        a.sin_addr.s_addr = inet_addr(api_hosts[h]);
        if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
            close(s);
            s = -1;                      // try the next host
        } else
            host = api_hosts[h];
    }
    if (s < 0) {
        logf_line("api unreachable on every host (ShadowMount not running?)");
        return 0;
    }
    char req[1024];
    int n = snprintf(req, sizeof(req),
                     "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     path, host, strlen(body ? body : ""), body ? body : "");
    size_t sent = 0;
    while (sent < (size_t)n) {
        ssize_t k = write(s, req + sent, n - sent);
        if (k <= 0) break;
        sent += k;
    }
    // read the whole answer
    size_t cap = 8192, len = 0;
    char * buf = malloc(cap);
    for (;;) {
        if (len + 4096 > cap) { cap *= 2; buf = realloc(buf, cap); if (!buf) break; }
        ssize_t k = read(s, buf + len, cap - len - 1);
        if (k <= 0) break;
        len += k;
    }
    close(s);
    if (!buf) return 0;
    buf[len] = 0;
    int status = 0;
    if (len > 12 && !strncmp(buf, "HTTP/1.", 7))
        status = atoi(buf + 9);
    if (body_out) {
        char * b = strstr(buf, "\r\n\r\n");
        if (b) b += 4; else b = buf;
        size_t bl = strlen(b);
        memmove(buf, b, bl + 1);
        *body_out = buf;                    // the caller frees it
    } else
        free(buf);
    (void)sent;
    return status;
}

// the storage/status JSON's "state":"idle" says ShadowMount has no job going
static int api_idle(void)
{
    char * b = NULL;
    int st = http_post("/api/v1/games/storage/status", "{}", &b);
    if (st != 200) {
        logf_line("status HTTP %d %s", st, b ? b : "(no body)");
        free(b);
        return 0;                           // can't see it: assume busy, wait a pass
    }
    int idle = b && strstr(b, "\"active\":false");   // the status keeps the last job's state; active is the truth
    if (!idle && b) logf_line("status body: %.160s", b);
    free(b);
    return idle;
}

static void api_unpack(const char * tid, const char * root)
{
    char body[512], path[128];
    snprintf(body, sizeof(body),
             "{\"title_id\":\"%s\",\"destination_dir\":\"%s\"}", tid, root);
    snprintf(path, sizeof(path), "/api/v1/games/unpack");
    char * b = NULL;
    int st = http_post(path, body, &b);
    logf_line("unpack %s: HTTP %d %s", tid, st, b ? b : "");
    free(b);
}

// 1 while the unpack job runs (anything but idle/completed)
static int unpack_running(void)
{
    char * b = NULL;
    if (http_post("/api/v1/games/storage/status", "{}", &b) != 200) {
        free(b);
        return 1;
    }
    int running = b && !(strstr(b, "\"state\":\"idle\"") || strstr(b, "\"state\":\"completed\""));
    free(b);
    return running;
}

// does a title's launch point look like a FOLDER install (what we want)?
static int is_folder_install(const char * tid)
{
    char p[256];
    struct stat st;
    snprintf(p, sizeof(p), "/user/app/%s/mount_img.lnk", tid);
    if (stat(p, &st) == 0) return 0;        // still the image registration
    snprintf(p, sizeof(p), "/mnt/sandbox/%s_000", tid);
    if (stat(p, &st) == 0) return 1;        // running right now: leave it be
    snprintf(p, sizeof(p), "/user/app/%s/eboot.bin", tid);
    return stat(p, &st) == 0;               // the folder's files are linked in
}


static int is_running(const char * tid)
{
    char p[256];
    struct stat st;
    snprintf(p, sizeof(p), "/mnt/sandbox/%s_000", tid);
    return stat(p, &st) == 0;
}

static int ends_with(const char * s, const char * suf)
{
    size_t l = strlen(s), k = strlen(suf);
    return l >= k && !strcmp(s + l - k, suf);
}

// drop one path's line from manual.lst (rename-over: the watcher sees the change)
static void manual_remove(const char * path)
{
    FILE * in = fopen("/data/shadowmount/manual.lst", "r");
    if (!in) return;
    char tmp[] = "/data/shadowmount/manual.lst.new";
    FILE * out = fopen(tmp, "w");
    char line[512];
    while (in && out && fgets(line, sizeof(line), in))
        if (!(strstr(line, path) == line || (strlen(line) && line[strlen(line)-1] == '\n' &&
                                             !strncmp(line, path, strlen(path)))))
            fputs(line, out);
    if (in) fclose(in);
    if (out) fclose(out);
    rename(tmp, "/data/shadowmount/manual.lst");
    logf_line("manual.lst: dropped %s", path);
}

int main(void)
{
    FILE * beacon = fopen("/data/healer-alive.txt", "w");
    if (beacon) {
        fprintf(beacon, "image-healer alive\n");
        fclose(beacon);
    }
    logf_line("image-healer up");
    if (sceNetInit() != 0)
        logf_line("sceNetInit failed");
    else if (sceNetPoolCreate("healer", 128 * 1024, 0) < 0)
        logf_line("sceNetPoolCreate failed");
    else
        logf_line("network up");
    static const char * roots[] = {"/mnt/ext0/homebrew", "/data/homebrew", NULL};

    for (;;) {
        if (api_idle()) {
            for (int r = 0; roots[r]; r++) {
                DIR * d = opendir(roots[r]);
                if (!d) continue;
                struct dirent * e;
                while ((e = readdir(d))) {
                    if (!ends_with(e->d_name, ".exfat.complete")) continue;
                    char tid[32] = "";
                    char stem[64];
                    snprintf(stem, sizeof(stem), "%s", e->d_name);
                    stem[strlen(stem) - strlen(".exfat.complete")] = 0;   // <TID>.exfat
                    if (!strncmp(stem + strlen(stem) - 6, ".exfat", 6))
                        stem[strlen(stem) - 6] = 0;                       // <TID>
                    snprintf(tid, sizeof(tid), "%s", stem);
                    if (tid[0] < 'A' || tid[0] > 'Z') continue;

                    char img[512], moved[512], folder[512];
                    snprintf(img, sizeof(img), "%s/%s.exfat", roots[r], tid);
                    snprintf(moved, sizeof(moved), "%s.exfat.moved", img);
                    snprintf(folder, sizeof(folder), "%s/%s", roots[r], tid);

                    struct stat st;
                    if (is_folder_install(tid)) continue;                  // done already
                    if (is_running(tid)) { logf_line("%s is open: waiting", tid); continue; }
                    if (stat(moved, &st) == 0) continue;                   // renamed: in the wait window
                    if (stat(folder, &st) == 0) continue;                  // unpacked: in the wait window
                    if (stat(img, &st) != 0) continue;                     // no image after all

                    logf_line("healing %s (%.1f GB)", tid, st.st_size / 1e9);
                    api_unpack(tid, roots[r]);
                    while (unpack_running()) sleep(30);                    // the unpack job
                    manual_remove(img);
                    if (rename(img, moved) != 0)
                        logf_line("rename %s failed: %s", img, strerror(errno));
                    else
                        logf_line("%s unpacked and renamed: the scanner takes it from here", tid);
                    break;                 // one title per pass
                }
                closedir(d);
                if (e && !ends_with(e->d_name, ".exfat.complete")) continue;
            }
        } else
            logf_line("ShadowMount busy: waiting");
        sleep(120);
    }
    return 0;
}
