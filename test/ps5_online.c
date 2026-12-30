// cc -O1 -Isrc -DGHV_PS5_TEST -DGHV_PS5_NET_TEST -ffunction-sections -fdata-sections -Wl,--gc-sections test/ps5_online.c src/relay.c -lm -o /tmp/ps5_online
// Simulate the PS5 address service, no UDP, an unavailable worker and DNS recovery without network traffic.
#include <assert.h>
#include "p2p.c"
static int64_t tick = 1;
static int calls, sockets, dns, started;
static bool worker, resolved;
static const char *address = "192.0.2.8";
void ps5_net_begin(void) { started = 1; }
int sceNetCtlGetInfo(int field, void *info)
{
    assert(started && (field == 14 || field == 15));
    calls++;
    strcpy(info, field == 14 ? address : "255.255.255.0");
    return 0;
}
int64_t plat_now_us(void) { return tick; }
void plat_log(const char *fmt, ...) {}
bool plat_net_up(char *err, int size) { ps5_net_begin(); return true; }
bool plat_thread(const char *name, int (*fn)(void *), void *arg, int core)
{
    return worker && fn(arg) == 0;
}
int socket(int family, int type, int protocol)
{
    assert(started);
    sockets++;
    errno = ENETDOWN;
    return -1;
}
int getaddrinfo(const char *name, const char *port, const struct addrinfo *hint, struct addrinfo **res)
{
    dns++;
    if (!resolved)
        return EAI_AGAIN;
    struct addrinfo *answer = calloc(1, sizeof(*answer));
    struct sockaddr_in *ip = calloc(1, sizeof(*ip));
    assert(answer && ip);
    ip->sin_family = AF_INET;
    ip->sin_addr.s_addr = inet_addr("192.0.2.1");
    answer->ai_addr = (struct sockaddr *)ip;
    answer->ai_addrlen = sizeof(*ip);
    *res = answer;
    return 0;
}
void freeaddrinfo(struct addrinfo *answer)
{
    free(answer->ai_addr);
    free(answer);
}
int main(void)
{
    char ip[32], code[16];
    for (int i = 0; i < 120; i++)
        assert(!strcmp(p2p_my_address(ip, sizeof(ip)), address));
    assert(calls == 2 && !sockets);
    uint32_t local, bc;
    bool hot;
    assert(my_networks(&local, &bc, 1, &hot) == 1 && bc == inet_addr("192.0.2.255"));
    tick += 2100000;
    address = "0.0.0.0";
    for (int i = 0; i < 120; i++)
        assert(!strcmp(p2p_my_address(ip, sizeof(ip)), "?"));
    assert(sockets == 1);
    tick += 2100000;
    address = "192.0.2.9";
    assert(!strcmp(p2p_my_address(ip, sizeof(ip)), address));
    assert(p2p_open("Player") && p2p_rooms_only());
    assert(p2p_room_host(code, sizeof(code)) && *code && !dns);
    worker = true;
    assert(p2p_room_join(code) && dns > 0);
    int before = dns;
    resolved = true;
    assert(p2p_room_host(code, sizeof(code)) && dns > before);
    before = dns;  // a successful lookup is reused by the next room
    assert(p2p_room_host(code, sizeof(code)) && dns == before);
    assert(p2p_room(NULL, 0) == 1);
    p2p_close();
    assert(!p2p_is_open());
    puts("PS5 address cache, disconnect/reconnect, rooms fallback and DNS retry passed");
}
