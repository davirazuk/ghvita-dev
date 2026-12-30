// What a PS5 title hasn't got and this game's libraries ask for (tools/ps5/build.py links it in, and refuses a program that still wants something nobody gives).
// A title is given the console's own C library, kernel and network ones and no more. Three kinds of thing go wrong, all of them quiet:
//   - a function the SDK's lists have and no library a title loads does: it links, it's nothing at run time, and the first call of it jumps to address 0 (names looked up on the network, isatty, dl*);
//   - one that's there and refuses: fcntl of a socket (curl then gives up on every connection);
//   - printing: it goes nowhere (ps5_start has it go to the log).
// Learned from two others' ports, and written afresh: ps5-native-app-boilerplate's console_curl.c (github.com/BlackBearRevived) and PS5_Sunshine's shims.c (github.com/griches, MIT)
// SPDX-License-Identifier: GPL-3.0-or-later
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// (the game's own memory: the GL SDK's app_heap.c keeps it, out of the console's 16 GB and not the few hundred MB a title's malloc has. The pictures of a band and a venue are unpacked in it)
const size_t ps5_opengl_heap_size = (size_t)3 << 30;

// ------------------------------------------------------------------------------------ the end

int sceSystemServiceLoadExec(const char * path, const char * const * argv);
int sceKernelUsleep(uint32_t us);

// main's come back (Quit, or an update to start): the system's asked to close the title. One that ends by itself is shown as a crash
void catchReturnFromMain(int status)
{
    (void)status;
    fflush(NULL);
    sceSystemServiceLoadExec("exit", NULL);
    for (;;)
        sceKernelUsleep(100000);
}

// ------------------------------------------------------------------------------------ the start

// Before main, and before anything asks for a GHV_ name (plat.h keeps each answer). The game's folder is /data/homebrew/<its title>, which it sees as /app0, its songs and settings in data/ there: in reach of
// FTP, and an update can put the program itself in place. Where that can't be written (a package, another way of mounting it) they're in the title's own storage, and it can't update itself: GHV_PS5_SEALED
static int can_write(const char * dir)
{
    char p[200];
    mkdir(dir, 0777);
    snprintf(p, sizeof(p), "%s/.w", dir);
    const int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return 0;
    const int ok = write(fd, "w", 1) == 1;
    close(fd);
    unlink(p);
    return ok;
}

// ------------------------------------------------------------------------------------ what's in a folder

// The C library's opendir is refused inside a title (the first console this ran on: 606 songs in the folder, "songs: 0"). The kernel's own call instead; and where a title may not list its own folder
// that way either, the list that came with it: .tree in the title (build.py: its assets) and in data/ (send.py: what's been sent), a line a file, sorted. Which it was is in the log
int sceKernelOpen(const char * path, int flags, int mode);
int sceKernelClose(int fd);
int sceKernelGetdents(int fd, char * buf, int size);

typedef struct {
    struct dirent * e;
    int n, at, cap;
} Folder;

static void folder_add(Folder * f, const char * name, size_t len, int type)
{
    if (!len || len > 255 || (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.'))))
        return;
    if (f->n == f->cap) {
        const int cap = f->cap ? f->cap * 2 : 64;
        struct dirent * e = realloc(f->e, (size_t)cap * sizeof(*e));
        if (!e)
            return;
        f->e = e, f->cap = cap;
    }
    struct dirent * e = &f->e[f->n++];
    memset(e, 0, sizeof(*e));
    memcpy(e->d_name, name, len);
    e->d_type = (uint8_t)type, e->d_namlen = (uint8_t)len, e->d_reclen = sizeof(*e), e->d_fileno = (uint32_t)f->n;
}

static int by_kernel(Folder * f, const char * path)        // how many; below 0: refused, and how
{
    const int fd = sceKernelOpen(path, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0)
        return fd;
    // (no smaller than the disk's own block, or it says EINVAL: 64 KB on a PS5's, and with 32 it did, 80020016)
    enum { SIZE = 1 << 17 };
    char * buf = malloc(SIZE);
    int got = 0;
    while (buf && (got = sceKernelGetdents(fd, buf, SIZE)) > 0)
        for (int at = 0; at + 8 <= got;) {
            uint16_t rec;
            memcpy(&rec, buf + at + 4, 2);
            if (rec < 8 || at + rec > got)
                break;
            folder_add(f, buf + at + 8, (uint8_t)buf[at + 7], (uint8_t)buf[at + 6]);
            at += rec;
        }
    free(buf);
    sceKernelClose(fd);
    return got < 0 && !f->n ? got : f->n;
}

static int by_list(Folder * f, const char * path)
{
    static struct { const char * at; char * text; bool looked; } list[2] = {{"/app0/data/"}, {"/app0/"}};
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    char dir[600];
    size_t n = 0;
    for (const char * c = path; *c && n + 2 < sizeof(dir); c++)     // (one / where there are two, and one at the end)
        if (*c != '/' || !n || dir[n - 1] != '/')
            dir[n++] = *c;
    if (!n || dir[n - 1] != '/')
        dir[n++] = '/';
    dir[n] = 0;
    for (int i = 0; i < 2; i++) {
        const size_t base = strlen(list[i].at);
        if (strncmp(dir, list[i].at, base))
            continue;
        pthread_mutex_lock(&lock);
        if (!list[i].looked) {
            char p[64];
            list[i].looked = true;
            snprintf(p, sizeof(p), "%s.tree", list[i].at);
            FILE * t = fopen(p, "rb");
            if (t && fseek(t, 0, SEEK_END) == 0) {
                const long size = ftell(t);
                char * all = size > 0 ? malloc((size_t)size + 1) : NULL;
                rewind(t);
                if (all && fread(all, 1, (size_t)size, t) == (size_t)size)
                    all[size] = 0, list[i].text = all;
                else
                    free(all);
            }
            if (t)
                fclose(t);
        }
        pthread_mutex_unlock(&lock);
        const char * in = dir + base;
        const size_t il = n - base;
        const char * last = NULL;
        size_t last_n = 0;
        for (const char * l = list[i].text; l && *l;) {
            const char * end = strchr(l, '\n');
            if (!end)
                end = l + strlen(l);
            if ((size_t)(end - l) > il && !strncmp(l, in, il)) {
                const char * name = l + il, * cut = memchr(name, '/', (size_t)(end - name));
                const size_t len = (size_t)((cut ? cut : end) - name);
                if (!last || last_n != len || memcmp(last, name, len))
                    folder_add(f, name, len, cut ? DT_DIR : DT_REG);
                last = name, last_n = len;
            }
            l = *end ? end + 1 : end;
        }
        return f->n;
    }
    return 0;
}

DIR * __wrap_opendir(const char * path)
{
    static int said;
    struct stat st;
    if (stat(path, &st) != 0)
        return NULL;                    // (errno as it left it)
    if (!S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return NULL;
    }
    Folder * f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    const int k = by_kernel(f, path), l = k < 0 ? by_list(f, path) : 0;
    if (said < 6 && ++said)
        printf(k < 0 ? "folder %s: refused (%08x), %d from the list\n" : "folder %s: %d\n", path, k, l);
    return (DIR *)f;
}

struct dirent * __wrap_readdir(DIR * d)
{
    Folder * f = (Folder *)d;
    return f->at < f->n ? &f->e[f->at++] : NULL;
}

int __wrap_closedir(DIR * d)
{
    Folder * f = (Folder *)d;
    free(f->e);
    free(f);
    return 0;
}

// a file or a folder with all that's in it, where there isn't one yet
static void bring(const char * from, const char * to)
{
    struct stat st;
    if (stat(from, &st) != 0)
        return;
    if (S_ISDIR(st.st_mode)) {
        DIR * d = opendir(from);
        mkdir(to, 0777);
        for (struct dirent * e; d && (e = readdir(d));) {
            char a[600], b[600];
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            if (snprintf(a, sizeof(a), "%s/%s", from, e->d_name) < (int)sizeof(a) && snprintf(b, sizeof(b), "%s/%s", to, e->d_name) < (int)sizeof(b))
                bring(a, b);
        }
        if (d)
            closedir(d);
        return;
    }
    if (stat(to, &st) == 0)
        return;
    FILE * i = fopen(from, "rb"), * o = i ? fopen(to, "wb") : NULL;
    static char buf[1 << 16];
    size_t n;
    bool ok = o != NULL;
    while (ok && (n = fread(buf, 1, sizeof(buf), i)) > 0)
        ok = fwrite(buf, 1, n, o) == n;
    if (o && (fclose(o) != 0 || !ok))
        unlink(to);                     // (half a file's worse than none: the storage is full)
    if (i)
        fclose(i);
}

// what a player had elsewhere (send.py's `mine`), from the folder that can't be written to the one that can. Their replays are too much for a title's own storage
static void bring_mine(const char * from, const char * to)
{
    static const char * const what[] = {"players.txt", "scores.txt", "settings.txt", "career.txt", "tour.txt", "achievements.txt", "arcade.txt", "daily.txt", "run.txt", "runs.txt", "avatar.jpg", "avatars", "ghosts", "players"};
    for (unsigned i = 0; i < sizeof(what) / sizeof(what[0]); i++) {
        char a[300], b[300];
        snprintf(a, sizeof(a), "%s/%s", from, what[i]), snprintf(b, sizeof(b), "%s/%s", to, what[i]);
        bring(a, b);
    }
}

// The player's external drive, for the songs they download. ShadowMountPlus shows a title the drives that are plugged in, by the names they have outside. The top of one is the system's, so the folder on it that's
// the game's is made from outside (`send.py HOST drive`); where the game may, it makes it itself. No drive, or none it can write on: the songs go where they always did
static void find_drive(void)
{
    static const char * const at[] = {"/mnt/ext0", "/mnt/ext1", "/mnt/usb0", "/mnt/usb1", "/mnt/usb2", "/mnt/usb3", "/mnt/usb4", "/mnt/usb5", "/mnt/usb6", "/mnt/usb7"};
    for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
        struct stat st;
        char ours[80], songs[96];
        if (stat(at[i], &st) != 0)
            continue;
        snprintf(ours, sizeof(ours), "%s/StageDive", at[i]), snprintf(songs, sizeof(songs), "%s/songs", ours);
        if (stat(ours, &st) != 0 && mkdir(ours, 0777) != 0) {
            printf("drive %s: there, without a folder of ours, and none can be made (%s)\n", at[i], strerror(errno));
            continue;
        }
        errno = 0;
        if (!can_write(songs)) {
            printf("drive %s: can't be written on (%s)\n", at[i], strerror(errno));
            continue;
        }
        setenv("GHV_DRIVE", ours, 1);
        printf("drive %s: new songs go in %s\n", at[i], songs);
        return;
    }
    printf("drive: none\n");
}

__attribute__((constructor)) static void ps5_start(void)
{
    const char * d = "/app0/data";
    char p[200], q[200], line[600];
    if (!can_write(d)) {
        d = "/download0/ghvita";
        can_write(d);
        setenv("GHV_PS5_SEALED", "1", 1);
        setenv("GHV_MORE_SONGS", "/app0/data/songs", 1);
        bring_mine("/app0/data", d);
    }
    setenv("GHV_DATA", d, 1);
    setenv("GHV_ASSETS", "/app0/assets", 1);
    // what's printed goes to the log, the last run's kept beside it
    snprintf(p, sizeof(p), "%s/log.txt", d), snprintf(q, sizeof(q), "%s/log_prev.txt", d);
    unlink(q);
    rename(p, q);
    if (freopen(p, "w", stdout))
        setvbuf(stdout, NULL, _IOLBF, 4096);
    if (freopen(p, "a", stderr))
        setvbuf(stderr, NULL, _IOLBF, 4096);
    printf("data in %s\n", d);
    // the picture's size and rate, as chosen in Options (plat_sdl.c, plat_screen_mode): there before the screen's opened. A start that never got as far as its first few seconds left starting.txt behind
    // (plat_sdl.c takes it away): this one has the plainest picture there is, or a choice this television hasn't got would be for good
    setenv("GHV_PS5_MODE", "2560x1440@60", 1);
    snprintf(p, sizeof(p), "%s/starting.txt", d);
    FILE * f = fopen(p, "r");
    const int again = f != NULL;
    if (f)
        fclose(f);
    if ((f = fopen(p, "w")))
        fputs("1\n", f), fflush(f), fsync(fileno(f)), fclose(f);       // (on the disk before anything's tried: a console that goes off here has to be known of the next time)
    // the external drive only where it's been asked for (data/use_drive.txt), and never again by itself after a start that didn't get anywhere: it's the one thing outside its own folder this touches as it starts
    snprintf(q, sizeof(q), "%s/use_drive.txt", d);
    if (again && access(q, F_OK) == 0)
        unlink(q), printf("drive: left alone from now on, the last start with it didn't get anywhere\n");
    else if (access(q, F_OK) == 0)
        find_drive();
    else
        printf("drive: not asked for\n");
    fsync(fileno(stdout));
    snprintf(p, sizeof(p), "%s/screen.txt", d);
    if (again) {
        printf("the last start didn't get anywhere: 1080p, nothing smoothed\n");
        setenv("GHV_PS5_MODE", "1920x1080@60", 1);
        setenv("GHV_NOMSAA", "1", 1);
    } else if ((f = fopen(p, "r"))) {
        if (fgets(line, sizeof(line), f))
            line[strcspn(line, "\r\n")] = 0, setenv("GHV_PS5_MODE", line, 1);
        fclose(f);
    }
    // the graphics programs its driver compiles as they're first needed, seventy of them, kept from one start to the next: a stutter each otherwise, in the first song of every evening
    snprintf(p, sizeof(p), "%s/tmp", d), mkdir(p, 0777);
    // (each build its own, and none after a start that didn't get anywhere: a console that went off may have left one half written)
    snprintf(p, sizeof(p), "%s/tmp/shaders-%d", d, GHV_BUILD), mkdir(p, 0777);
    if (!again)
        setenv("PS5_SHADER_CACHE_DIR", p, 1);
    // tests: NAME=value lines
    snprintf(p, sizeof(p), "%s/test.txt", d);
    f = fopen(p, "r");
    while (f && fgets(line, sizeof(line), f)) {
        char * eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if ((line[0] == 'G' || !strncmp(line, "PS5_", 4)) && eq)        // (the driver's own: PS5_DRAW_PROFILE_LOG=1 has it say where its time goes)
            *eq = 0, setenv(line, eq + 1, 1), printf("test: %s = %s\n", line, eq + 1);
    }
    if (f)
        fclose(f);
}

// the game's main (build.py calls it so) on a thread with a PC's stack: the first one's is a fraction of that, and the driver's compiler of shaders goes deep
int ghv_main(int argc, char ** argv);
static struct { int argc; char ** argv; } given;
static void * run_game(void * arg)
{
    (void)arg;
    return (void *)(intptr_t)ghv_main(given.argc, given.argv);
}

int __real_pthread_create(pthread_t * t, const pthread_attr_t * a, void * (*fn)(void *), void * arg);
int main(int argc, char ** argv)
{
    pthread_t t;
    pthread_attr_t a;
    void * r = NULL;
    given.argc = argc, given.argv = argv;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 16u << 20);
    if (__real_pthread_create(&t, &a, run_game, NULL))
        return ghv_main(argc, argv);
    pthread_join(t, &r);
    return (int)(intptr_t)r;
}

// (a thread nobody's said a stack for has too little here for what this game's do)
int __wrap_pthread_create(pthread_t * t, const pthread_attr_t * a, void * (*fn)(void *), void * arg)
{
    pthread_attr_t own;
    if (a)
        return __real_pthread_create(t, a, fn, arg);
    pthread_attr_init(&own);
    pthread_attr_setstacksize(&own, 4u << 20);
    const int r = __real_pthread_create(t, &own, fn, arg);
    pthread_attr_destroy(&own);
    return r;
}

// ------------------------------------------------------------------------------------ which way a pad's held

int scePadGetHandle(int user, int type, int index);
int scePadReadState(int handle, void * data);
int scePadSetMotionSensorState(int handle, bool on);
int sceUserServiceGetLoginUserIdList(int users[4]);
int sceUserServiceGetUserName(int user, char * name, size_t size);

// The pads come through SDL, whose driver for here has their buttons and sticks and nothing of how they're held: that's in the same reading, asked for again. Whose: the name SDL has for
// the pad is its user's. g: the accelerometer, in g (tilted or shaken it's Star Power, as on the Vita)
bool ps5_pad_motion(const char * user, float g[3])
{
    static struct { int user, pad; char name[64]; } known[4];
    static unsigned turn;
    int ids[4] = {-1, -1, -1, -1};
    if (turn++ % 240 == 0 && sceUserServiceGetLoginUserIdList(ids) == 0)        // (who's there, every few seconds: somebody may have come)
        for (int i = 0; i < 4; i++) {
            if (ids[i] == known[i].user && known[i].pad > 0)
                continue;
            known[i].user = ids[i], known[i].pad = 0, known[i].name[0] = 0;
            if (ids[i] == -1)
                continue;
            if (sceUserServiceGetUserName(ids[i], known[i].name, sizeof(known[i].name)))
                snprintf(known[i].name, sizeof(known[i].name), "%08x", ids[i]);
            const int pad = scePadGetHandle(ids[i], 0, 0);
            const int on = pad > 0 ? scePadSetMotionSensorState(pad, true) : 0;
            known[i].pad = pad > 0 ? pad : 0;
            printf("motion: pad %d of 4: handle %x, on: %x\n", i + 1, (unsigned)pad, (unsigned)on);
        }
    for (int i = 0; i < 4; i++)
        if (known[i].pad > 0 && user && !strcmp(known[i].name, user)) {
            union { char b[512]; float f[128]; } d;
            memset(&d, 0, sizeof(d));
            if (scePadReadState(known[i].pad, &d))
                return false;
            memcpy(g, d.b + 40, 3 * sizeof(float));       // (buttons 4, sticks 4, triggers 2, 2 to fill; how it's turned 16, how fast it's turning 12, and this)
            return g[0] != 0 || g[1] != 0 || g[2] != 0;
        }
    return false;
}

// ------------------------------------------------------------------------------------ names on the network

int sceNetInit(void);
int sceNetPoolCreate(const char * name, int size, int flags);
int sceNetPoolDestroy(int pool);
int sceNetResolverCreate(const char * name, int pool, int flags);
int sceNetResolverStartNtoa(int resolver, const char * host, struct in_addr * to, int timeout_us, int tries, int flags);
int sceNetResolverDestroy(int resolver);

int sceNetCtlInit(void);

static void net_begin(void)
{
    int net = sceNetInit();
    int ctl = sceNetCtlInit();
    printf("network init %d, netctl %d\n", net, ctl);
}

void ps5_net_begin(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, net_begin);
}

static int look_up(const char * name, struct in_addr * to)
{
    ps5_net_begin();
    if (inet_pton(AF_INET, name, to) == 1)
        return 0;
    const int pool = sceNetPoolCreate("names", 16 * 1024, 0);
    if (pool < 0)
        return EAI_MEMORY;
    int r = EAI_FAIL;
    const int id = sceNetResolverCreate("names", pool, 0);
    if (id >= 0) {
        r = sceNetResolverStartNtoa(id, name, to, 5000000, 2, 0) < 0 ? EAI_NONAME : 0;
        sceNetResolverDestroy(id);
    }
    sceNetPoolDestroy(pool);
    return r;
}

// (one address, the old kind: what the console looks up)
int getaddrinfo(const char * node, const char * service, const struct addrinfo * hints, struct addrinfo ** out)
{
    *out = NULL;
    const int family = hints ? hints->ai_family : AF_UNSPEC, flags = hints ? hints->ai_flags : 0;
    if (family != AF_UNSPEC && family != AF_INET)
        return EAI_FAMILY;
    struct in_addr to;
    to.s_addr = htonl(flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK);
    if (node) {
        const int r = flags & AI_NUMERICHOST ? inet_pton(AF_INET, node, &to) == 1 ? 0 : EAI_NONAME : look_up(node, &to);
        if (r)
            return r;
    }
    struct { struct addrinfo a; struct sockaddr_in in; } * e = calloc(1, sizeof(*e));
    if (!e)
        return EAI_MEMORY;
    e->in.sin_len = sizeof(e->in), e->in.sin_family = AF_INET, e->in.sin_port = htons((uint16_t)(service ? atoi(service) : 0)), e->in.sin_addr = to;
    e->a.ai_family = AF_INET, e->a.ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM, e->a.ai_protocol = hints ? hints->ai_protocol : 0;
    e->a.ai_addrlen = sizeof(e->in), e->a.ai_addr = (struct sockaddr *)&e->in;
    *out = &e->a;
    return 0;
}

void freeaddrinfo(struct addrinfo * a)
{
    while (a) {
        struct addrinfo * next = a->ai_next;
        free(a);
        a = next;
    }
}

const char * gai_strerror(int code)
{
    return !code ? "no error" : code == EAI_NONAME ? "no such name" : code == EAI_MEMORY ? "out of memory" : "the name couldn't be looked up";
}

int getnameinfo(const struct sockaddr * a, socklen_t len, char * host, size_t host_size, char * service, size_t service_size, int flags)
{
    (void)flags;
    if (!a || a->sa_family != AF_INET || len < sizeof(struct sockaddr_in))
        return EAI_FAMILY;
    const struct sockaddr_in * in = (const struct sockaddr_in *)a;
    if (host && host_size && !inet_ntop(AF_INET, &in->sin_addr, host, (socklen_t)host_size))
        return EAI_FAIL;
    if (service && service_size)
        snprintf(service, service_size, "%u", (unsigned)ntohs(in->sin_port));
    return 0;
}

struct hostent * gethostbyname(const char * name)
{
    (void)name;
    return NULL;                        // (curl asks getaddrinfo)
}

unsigned if_nametoindex(const char * name)
{
    (void)name;
    return 0;
}

// ------------------------------------------------------------------------------------ sockets that don't wait

// The console's own switch for it: fcntl's either refused on a socket (EINVAL) or taken and not done, and a socket that waits holds a finished download till the other side hangs up
enum { NBIO = 0x1200 };
int __real_fcntl(int fd, int what, ...);

static int is_socket(int fd)
{
    int kind = 0;
    socklen_t n = sizeof(kind);
    return getsockopt(fd, SOL_SOCKET, SO_TYPE, &kind, &n) == 0;
}

int __wrap_fcntl(int fd, int what, ...)
{
    va_list ap;
    va_start(ap, what);
    const intptr_t arg = va_arg(ap, intptr_t);
    va_end(ap);
    const int before = errno;
    if ((what == F_SETFL || what == F_GETFL || what == F_GETFD || what == F_SETFD) && is_socket(fd)) {
        int on = 0;
        socklen_t n = sizeof(on);
        if (what == F_GETFD || what == F_SETFD)
            return 0;                   // (it never starts another program)
        if (what == F_GETFL)
            return getsockopt(fd, SOL_SOCKET, NBIO, &on, &n) < 0 ? -1 : O_RDWR | (on ? O_NONBLOCK : 0);
        on = (arg & O_NONBLOCK) != 0;
        return setsockopt(fd, SOL_SOCKET, NBIO, &on, sizeof(on));
    }
    errno = before;
    return __real_fcntl(fd, what, arg);
}

int pipe2(int fd[2], int flags)
{
    if (pipe(fd))
        return -1;
    for (int i = 0; i < 2; i++)
        if (flags & O_NONBLOCK)
            __real_fcntl(fd[i], F_SETFL, O_NONBLOCK);
    return 0;
}

// ------------------------------------------------------------------------------------ paths

// (refused to a title, all three: there's no folder it's in, and lstat says every place is taken. Its folders have no links in them: the path is what it says)
int lstat(const char * path, struct stat * st)
{
    return stat(path, st);
}

char * getcwd(char * to, size_t size)
{
    static const char home[] = "/app0";
    if (!to && !(to = malloc(size = size ? size : sizeof(home))))
        return NULL;
    if (size < sizeof(home)) {
        errno = ERANGE;
        return NULL;
    }
    return memcpy(to, home, sizeof(home));
}

char * realpath(const char * path, char * to)
{
    struct stat st;
    if (!path || stat(path, &st))
        return NULL;
    if (!to && !(to = malloc(1024)))
        return NULL;
    snprintf(to, 1024, "%s%s", path[0] == '/' ? "" : "/app0/", path);
    return to;
}

// ------------------------------------------------------------------------------------ what there's none of

int isatty(int fd)
{
    (void)fd;
    errno = ENOTTY;
    return 0;
}

FILE * popen(const char * command, const char * mode)
{
    (void)command, (void)mode;
    errno = ENOSYS;
    return NULL;
}

int pclose(FILE * f)
{
    (void)f;
    errno = ENOSYS;
    return -1;
}

struct passwd;
int getpwuid_r(unsigned who, struct passwd * e, char * room, size_t size, struct passwd ** out)
{
    (void)who, (void)e, (void)room, (void)size;
    *out = NULL;
    return ENOENT;
}

void openlog(const char * name, int option, int facility) { (void)name, (void)option, (void)facility; }
void syslog(int level, const char * fmt, ...) { (void)level, (void)fmt; }
void closelog(void) { }

int dladdr(const void * at, void * info)
{
    (void)at, (void)info;
    return 0;
}
void * dlopen(const char * path, int how)
{
    (void)path, (void)how;
    return NULL;
}
void * dlsym(void * from, const char * name)
{
    (void)from, (void)name;
    return NULL;
}
int dlclose(void * h)
{
    (void)h;
    return -1;
}
char * dlerror(void)
{
    static char no[] = "there's nothing to load here";
    return no;
}

struct termios;
int tcgetattr(int fd, struct termios * t)
{
    (void)fd, (void)t;
    errno = ENOTTY;
    return -1;
}
int tcsetattr(int fd, int when, const struct termios * t)
{
    (void)fd, (void)when, (void)t;
    errno = ENOTTY;
    return -1;
}

// (a kernel call by its number: a title that makes one itself is stopped on the spot. Whoever asks has another way)
int syscall(int number, ...)
{
    (void)number;
    errno = ENOSYS;
    return -1;
}

// (zstd tells whoever's watching it: nobody)
unsigned long long ZSTD_trace_decompress_begin(const void * d)
{
    (void)d;
    return 0;
}
void ZSTD_trace_decompress_end(unsigned long long id, const void * t) { (void)id, (void)t; }

// (the libraries' own names for these two; a jump, not a call: setjmp keeps the frame of whoever called it)
__asm__(".text\n.globl _setjmp\n_setjmp:\n    jmp *setjmp@GOTPCREL(%rip)\n.globl _longjmp\n_longjmp:\n    jmp *longjmp@GOTPCREL(%rip)\n");

// ------------------------------------------------------------------------------------ the time

// (what a certificate's dates are checked by: worked out here, right for every date there is. Days since 1970 into a year, a month and a day, counting years from March so that a leap day is a year's last)
struct tm * gmtime_r(const time_t * when, struct tm * t)
{
    long long days = *when / 86400, left = *when % 86400;
    if (left < 0)
        left += 86400, days--;
    memset(t, 0, sizeof(*t));
    t->tm_hour = (int)(left / 3600), t->tm_min = (int)(left / 60 % 60), t->tm_sec = (int)(left % 60);
    t->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    const long long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    const long long y = (long long)yoe + era * 400 + (m <= 2);
    static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    t->tm_mday = (int)d, t->tm_mon = (int)m - 1, t->tm_year = (int)(y - 1900);
    t->tm_yday = before[t->tm_mon] + t->tm_mday - 1 + (m > 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0));
    return t;
}

struct tm * localtime_r(const time_t * when, struct tm * t)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    const struct tm * l = localtime(when);
    if (l)
        *t = *l;
    pthread_mutex_unlock(&lock);
    return l ? t : gmtime_r(when, t);
}
