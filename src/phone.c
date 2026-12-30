// phone.h: a small web server for one page, and a WebSocket each for up to three phones. On the home network only: what listens is this game, while it's asked to, and a phone has to know the code that's
// in the address on the screen
#include "phone.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#if defined(__vita__) || defined(__ANDROID__) || defined(__EMSCRIPTEN__) || defined(GHV_GLES)
bool phone_can(void) { return false; }
bool phone_open(void) { return false; }
const char * phone_url(void) { return ""; }
bool phone_here(int i) { (void)i; return false; }
uint32_t phone_bits(int i) { (void)i; return 0; }
int phone_count(void) { return 0; }
void phone_mode(bool song) { (void)song; }
void phone_lanes(int i, int lanes) { (void)i, (void)lanes; }
int phone_qr(uint8_t out[29 * 29]) { (void)out; return 0; }
#else
#include <errno.h>
#include "p2p.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD INVALID_SOCKET
#define shut closesocket
static bool later(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD (-1)
#define shut close
static bool later(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#include "phone_page.inc"

enum { PORT = 8270, LINKS = 12 };
typedef struct { sock_t s; bool ws; int seat, n, told; double seen; unsigned char in[2048]; } Link;
static Link links[LINKS];
static sock_t ear = BAD;
static char url[64], code[5];
static uint32_t held[PHONES], since[PHONES];        // (__atomic: the game's thread reads them)
static int here[PHONES], face, lanes_of[PHONES] = {5, 5, 5};

bool phone_can(void) { return true; }
const char * phone_url(void) { return url; }
bool phone_here(int i) { return i >= 0 && i < PHONES && __atomic_load_n(&here[i], __ATOMIC_ACQUIRE); }
uint32_t phone_bits(int i)
{
    // (let go and pressed again since the last time, both in one breath of the network: let go now, pressed the next time. Said as held all along, the second of two quick notes was never played)
    static uint32_t said[PHONES], owed[PHONES];
    if (!phone_here(i)) {
        if (i >= 0 && i < PHONES)
            said[i] = owed[i] = 0;
        return 0;
    }
    // (what's held is read first: the other way round, a press that came between the two was counted now and again the next time)
    const uint32_t now = __atomic_load_n(&held[i], __ATOMIC_ACQUIRE);
    const uint32_t fresh = __atomic_exchange_n(&since[i], 0, __ATOMIC_ACQ_REL) | owed[i];
    owed[i] = fresh & said[i];
    return said[i] = (now | fresh) & ~owed[i];
}
void phone_mode(bool song) { __atomic_store_n(&face, song, __ATOMIC_RELEASE); }
void phone_lanes(int i, int lanes) { __atomic_store_n(&lanes_of[i], lanes, __ATOMIC_RELEASE); }
int phone_count(void)
{
    int n = 0;
    for (int i = 0; i < PHONES; i++)
        n += phone_here(i);
    return n;
}

static void quick(sock_t s)
{
    int one = 1;
#ifdef _WIN32
    u_long y = 1;
    ioctlsocket(s, FIONBIO, &y);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
}

static void drop(Link * l)
{
    if (l->ws && l->seat >= 0) {
        __atomic_store_n(&held[l->seat], 0, __ATOMIC_RELEASE), __atomic_store_n(&here[l->seat], 0, __ATOMIC_RELEASE);
        plat_log("phone %d: gone", l->seat + 1);
    }
    shut(l->s);
    l->s = BAD, l->ws = false, l->n = 0;
}

static void all_out(sock_t s, const char * p, size_t n)
{
    for (int tries = 0; n && tries < 200;) {
        const int k = (int)send(s, p, (int)(n > 8192 ? 8192 : n), MSG_NOSIGNAL);
        if (k > 0)
            p += k, n -= (size_t)k;
        else if (k < 0 && later())
            plat_sleep_us(2000), tries++;
        else
            return;
    }
}

// ---- SHA-1 and base 64: what a WebSocket's answer is made with
static void sha1(const unsigned char * m, size_t n, unsigned char out[20])
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    unsigned char b[192] = {0};
    if (n > 119)
        n = 119;
    memcpy(b, m, n), b[n] = 0x80;
    const size_t all = n < 56 ? 64 : 128;
    b[all - 2] = (unsigned char)(n * 8 >> 8), b[all - 1] = (unsigned char)(n * 8);
    for (size_t at = 0; at < all; at += 64) {
        uint32_t w[80], a = h[0], c1 = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)b[at + i * 4] << 24 | (uint32_t)b[at + i * 4 + 1] << 16 | (uint32_t)b[at + i * 4 + 2] << 8 | b[at + i * 4 + 3];
        for (int i = 16; i < 80; i++) {
            const uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = x << 1 | x >> 31;
        }
        for (int i = 0; i < 80; i++) {
            const uint32_t f = i < 20 ? (c1 & c) | (~c1 & d) : i < 40 ? c1 ^ c ^ d : i < 60 ? (c1 & c) | (c1 & d) | (c & d) : c1 ^ c ^ d;
            const uint32_t k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6, t = (a << 5 | a >> 27) + f + e + k + w[i];
            e = d, d = c, c = c1 << 30 | c1 >> 2, c1 = a, a = t;
        }
        h[0] += a, h[1] += c1, h[2] += c, h[3] += d, h[4] += e;
    }
    for (int i = 0; i < 20; i++)
        out[i] = (unsigned char)(h[i / 4] >> (24 - i % 4 * 8));
}

static void answer_key(const char * key, char out[32])
{
    static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned char h[21] = {0};
    char m[128];
    sha1((unsigned char *)m, (size_t)snprintf(m, sizeof(m), "%.40s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key), h);
    int o = 0;
    for (int i = 0; i < 21; i += 3) {
        const uint32_t v = (uint32_t)h[i] << 16 | (uint32_t)h[i + 1] << 8 | h[i + 2];
        out[o++] = abc[v >> 18], out[o++] = abc[v >> 12 & 63], out[o++] = abc[v >> 6 & 63], out[o++] = abc[v & 63];
    }
    out[27] = '=', out[28] = 0;
}

static void say(Link * l, const char * t)
{
    char f[64];
    const size_t n = strlen(t);
    f[0] = (char)0x81, f[1] = (char)n;
    memcpy(f + 2, t, n);
    all_out(l->s, f, n + 2);
}

// a browser's request, whole
static bool asked(Link * l)
{
    char * r = (char *)l->in, path[64] = "", * key = NULL;
    sscanf(r, "GET %63s", path);
    for (char * p = r; (p = strchr(p, '\n')); )
#ifdef _WIN32
        if (!_strnicmp(++p, "Sec-WebSocket-Key:", 18))
#else
        if (!strncasecmp(++p, "Sec-WebSocket-Key:", 18))
#endif
            key = p + 18;
    const bool ours = !strncmp(path + 1, code, 4);
    if (key && ours) {
        char k[48] = "", a[32], h[200];
        sscanf(key, " %47[^\r\n ]", k);
        int seat = -1;
        for (int i = PHONES - 1; i >= 0; i--)
            if (!here[i])
                seat = i;
        if (seat < 0)
            return false;
        answer_key(k, a);
        all_out(l->s, h, (size_t)snprintf(h, sizeof(h), "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", a));
        l->ws = true, l->seat = seat, l->n = 0, l->told = -1, l->seen = plat_now_us() / 1e6;
        __atomic_store_n(&held[seat], 0, __ATOMIC_RELEASE), __atomic_store_n(&since[seat], 0, __ATOMIC_RELEASE), __atomic_store_n(&here[seat], 1, __ATOMIC_RELEASE);
        plat_log("phone %d: here", seat + 1);
        return true;
    }
    char h[220];
    const char * body = ours ? phone_page : "Look at the game's screen for the address: it has a code in it.";
    all_out(l->s, h, (size_t)snprintf(h, sizeof(h), "HTTP/1.1 %s\r\nContent-Type: text/%s; charset=utf-8\r\nContent-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                                      ours ? "200 OK" : "404 Not Found", ours ? "html" : "plain", (int)strlen(body)));
    all_out(l->s, body, strlen(body));
    return false;
}

// what a phone says: four hexadecimal digits, all that's held on it
static bool told(Link * l)
{
    while (l->n >= 6) {
        const int op = l->in[0] & 15, n = l->in[1] & 127;
        if (!(l->in[1] & 128) || n > 125)
            return false;
        if (l->n < 6 + n)
            return true;
        char t[126];
        for (int i = 0; i < n; i++)
            t[i] = (char)(l->in[6 + i] ^ l->in[2 + (i & 3)]);
        t[n] = 0;
        memmove(l->in, l->in + 6 + n, (size_t)(l->n -= 6 + n));
        l->seen = plat_now_us() / 1e6;
        if (op == 8)
            return false;
        if (op == 1 && n == 4) {
            const uint32_t now = (uint32_t)strtoul(t, NULL, 16), was = __atomic_load_n(&held[l->seat], __ATOMIC_ACQUIRE);
            __atomic_fetch_or(&since[l->seat], now & ~was, __ATOMIC_ACQ_REL);
            __atomic_store_n(&held[l->seat], now, __ATOMIC_RELEASE);
        }
    }
    return true;
}

static int serve(void * arg)
{
    (void)arg;
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(ear, &r);
        sock_t top = ear;
        for (int i = 0; i < LINKS; i++)
            if (links[i].s != BAD) {
                FD_SET(links[i].s, &r);
                top = links[i].s > top ? links[i].s : top;
            }
        struct timeval t = {0, 50000};
        if (select((int)top + 1, &r, NULL, NULL, &t) < 0) {
            plat_sleep_us(20000);
            FD_ZERO(&r);
        }
        if (FD_ISSET(ear, &r)) {
            const sock_t s = accept(ear, NULL, NULL);
            int i = 0;
            while (i < LINKS && links[i].s != BAD)
                i++;
            if (s != BAD && i == LINKS)
                shut(s);
            else if (s != BAD) {
                quick(s);
                links[i].s = s, links[i].ws = false, links[i].seat = -1, links[i].n = 0, links[i].seen = plat_now_us() / 1e6;
            }
        }
        const bool song = __atomic_load_n(&face, __ATOMIC_ACQUIRE);
        const double now = plat_now_us() / 1e6;
        static double before;
        if (now - before > 2 || now < before)           // (the device slept, or its clock was set: nobody's gone for that)
            for (int i = 0; i < LINKS; i++)
                links[i].seen = now;
        before = now;
        for (int i = 0; i < LINKS; i++) {
            Link * l = &links[i];
            if (l->s == BAD)
                continue;
            bool ok = true;
            if (FD_ISSET(l->s, &r)) {
                const int k = (int)recv(l->s, (char *)l->in + l->n, (int)sizeof(l->in) - 1 - l->n, 0);
                if (k > 0) {
                    l->n += k, l->in[l->n] = 0;
                    if (l->ws)
                        ok = told(l);
                    else if (strstr((char *)l->in, "\r\n\r\n"))
                        ok = asked(l);
                    else
                        ok = l->n < (int)sizeof(l->in) - 1;
                } else if (k == 0 || !later())
                    ok = false;
            }
            const int f = song && l->ws ? __atomic_load_n(&lanes_of[l->seat], __ATOMIC_ACQUIRE) : 0;
            if (ok && l->ws && l->told != f) {
                char m[24];
                snprintf(m, sizeof(m), "%d %d", l->seat + 1, f);
                say(l, m), l->told = f;
            }
            if (!ok || now - l->seen > (l->ws ? 6 : 10))        // (a phone says something every second: one that's gone out of the door lets its notes go)
                drop(l);
        }
    }
    return 0;
}

bool phone_open(void)
{
    if (ear != BAD)
        return true;
#ifdef _WIN32
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
#endif
    for (int i = 0; i < LINKS; i++)
        links[i].s = BAD;
    char ip[40];
    p2p_my_address(ip, sizeof(ip));
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD || ip[0] == '?') {
        plat_log("phones: no network (%d)", errno);
        if (s != BAD)
            shut(s);
        return false;
    }
    int one = 1, port = PORT;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
#ifdef __PROSPERO__
    a.sin_len = sizeof(a);
#endif
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_ANY);
    bool ok = false;
    for (; port < PORT + 8 && !ok; port++)
        a.sin_port = htons((uint16_t)port), ok = bind(s, (struct sockaddr *)&a, sizeof(a)) == 0;
    port--;
    if (!ok || listen(s, 8) != 0) {
        plat_log("phones: can't listen (%d)", errno);
        shut(s);
        return false;
    }
    quick(s);
    static const char abc[] = "abcdefghjkmnpqrstuvwxyz23456789";
    uint64_t r = (uint64_t)plat_now_us() * 6364136223846793005ull ^ (uint64_t)(uintptr_t)&r;
    for (int i = 0; i < 4; i++)
        code[i] = abc[(r >> (i * 11 + 9)) % (sizeof(abc) - 1)];
    snprintf(url, sizeof(url), "http://%s:%d/%s", ip, port, code);
    ear = s;
    if (!plat_thread("phones", serve, NULL, PLAT_BACKGROUND)) {
        shut(s), ear = BAD, url[0] = 0;
        return false;
    }
    plat_log("phones: listening on port %d", port);
    return true;
}

// ------------------------------------------------------------------------------------------------ the QR code
// version 3 (29 x 29), the least correction (L), one mask: 53 letters fit, an address here is 32 at most
static uint8_t gf(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    for (; b; b >>= 1, a = (uint8_t)(a << 1 ^ (a >> 7) * 0x1d))
        if (b & 1)
            r ^= a;
    return r;
}

int phone_qr(uint8_t out[29 * 29])
{
    enum { N = 29, DATA = 55, EC = 15 };
    const int n = (int)strlen(url);
    if (!n || n > 53)
        return 0;
    uint8_t w[DATA + EC] = {0}, gen[EC] = {0}, set[N * N] = {0};
    int bits = 0;
#define PUT(v, k) for (int b_ = (k) - 1; b_ >= 0; b_--, bits++) w[bits >> 3] |= (uint8_t)(((v) >> b_ & 1) << (7 - (bits & 7)))
    PUT(4, 4);
    PUT(n, 8);
    for (int i = 0; i < n; i++)
        PUT((unsigned char)url[i], 8);
    bits += 4;
    for (int i = (bits + 7) / 8, k = 0; i < DATA; i++, k++)
        w[i] = k & 1 ? 0x11 : 0xec;
#undef PUT
    gen[EC - 1] = 1;
    for (int i = 0, root = 1; i < EC; i++, root = gf((uint8_t)root, 2))
        for (int j = 0; j < EC; j++)
            gen[j] = gf(gen[j], (uint8_t)root) ^ (j + 1 < EC ? gen[j + 1] : 0);
    for (int i = 0; i < DATA; i++) {
        const uint8_t f = w[i] ^ w[DATA];
        memmove(w + DATA, w + DATA + 1, EC - 1), w[DATA + EC - 1] = 0;
        for (int j = 0; j < EC; j++)
            w[DATA + j] ^= gf(gen[j], f);
    }
    memset(out, 0, N * N);
#define AT(x, y, v) (out[(y) * N + (x)] = (uint8_t)(v), set[(y) * N + (x)] = 1)
    for (int i = 8; i < N - 8; i++)
        AT(i, 6, !(i & 1)), AT(6, i, !(i & 1));
    static const int eye[3][2] = {{3, 3}, {N - 4, 3}, {3, N - 4}};
    for (int e = 0; e < 3; e++)
        for (int y = -4; y <= 4; y++)
            for (int x = -4; x <= 4; x++) {
                const int px = eye[e][0] + x, py = eye[e][1] + y, d = abs(x) > abs(y) ? abs(x) : abs(y);
                if (px >= 0 && py >= 0 && px < N && py < N)
                    AT(px, py, d != 2 && d != 4);
            }
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++)
            AT(22 + x, 22 + y, (abs(x) > abs(y) ? abs(x) : abs(y)) != 1);
    const int fmt = 0x77c4;             // (L, mask 0)
    for (int i = 0; i < 15; i++) {
        const int v = fmt >> i & 1;
        if (i < 6) AT(8, i, v); else if (i < 8) AT(8, i + 1, v); else if (i == 8) AT(7, 8, v); else AT(14 - i, 8, v);
        if (i < 8) AT(N - 1 - i, 8, v); else AT(8, N - 15 + i, v);
    }
    AT(8, N - 8, 1);
    int at = 0;
    for (int right = N - 1; right >= 1; right -= 2) {
        if (right == 6)
            right = 5;
        for (int v = 0; v < N; v++)
            for (int j = 0; j < 2; j++) {
                const int x = right - j, y = (right + 1) & 2 ? v : N - 1 - v;
                if (set[y * N + x])
                    continue;
                const int bit = at < (DATA + EC) * 8 ? w[at >> 3] >> (7 - (at & 7)) & 1 : 0;
                at++;
                out[y * N + x] = (uint8_t)(bit ^ !((x + y) & 1));
            }
    }
#undef AT
    return N;
}
#endif
