#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
static const uint8_t * D; static size_t L; static int64_t us = 1000000; static uint32_t conn_[4];
static int fz_send(const void*b,int n){ if(n<0||n>1500) __builtin_trap(); static uint8_t k[1500]; memcpy(k,b,n); return n; }
static int fz_recv(void*buf,int max,struct sockaddr_in*f);
#define sendto(a,b,c,d,e,f) fz_send(b,(int)(c))
#define recvfrom(a,b,c,d,e,f) fz_recv(b,(int)(c),(struct sockaddr_in*)(e))
#define connect(...) (-1)
#define getaddrinfo(...) (-1)
#define freeaddrinfo(...) ((void)0)
#define getifaddrs(...) (-1)
#define socket(...) 5
#define bind(...) 0
#define setsockopt(...) 0
#define getsockname(...) (-1)
#define fcntl(...) 0
#define close(...) 0
#include "p2p.c"
static int fz_recv(void*buf,int max,struct sockaddr_in*f)
{
    if (L < 4) { errno = EAGAIN; return -1; }
    uint8_t c = D[0]; int n = D[1] | (D[2] & 7) << 8; uint8_t who = D[3] & 3; D += 4, L -= 4;
    if (c == 255) return -1;
    if (n > max) n = max; if ((size_t)n > L) n = (int)L;
    memcpy(buf, D, n); D += n, L -= n;
    uint8_t * b = buf;
    if (n >= 20 && c < 230) { b[0]='G',b[1]='V',b[2]=1; b[3] = c % 16; for (int i=0;i<P2P_LINKS;i++) if (who==i && P.L[i].state) memcpy(b+4,&P.L[i].conn,4); if (c & 64) memset(b+8,0,8), b[8]=D? (uint8_t)(n&7):0; }
    f->sin_family=AF_INET; f->sin_addr.s_addr=htonl(0xC0A80002u+who); f->sin_port=htons(9000+who); return n;
}
int64_t plat_now_us(void){return us;} void plat_log(const char*f,...){(void)f;} bool plat_net_up(char*e,int n){(void)e;(void)n;return true;}
bool plat_thread(const char*n,int(*fn)(void*),void*a,int c){(void)n;(void)fn;(void)a;(void)c;return false;}
bool relay_start(const char*r,bool h){(void)r;(void)h;return true;} void relay_stop(void){} bool relay_on(void){return true;} void relay_poll(void){} int relay_ready(void){return 1;}
bool relay_send(const uint8_t*d,int n){fz_send(d,n);return true;} int relay_recv(uint8_t*b,int m){(void)b;(void)m;return -1;} bool relay_failed(void){return false;} void relay_new_room(char*c,int n){snprintf(c,n,"K7Q2MX");} bool relay_room_ok(const char*t,char*c,int n){(void)t;snprintf(c,n,"K7Q2MX");return true;} void relay_everywhere(bool o){(void)o;}
int LLVMFuzzerTestOneInput(const uint8_t * d, size_t n)
{
    if (n < 2) return 0;
    p2p_close(); p2p_open("me"); char code[32]; if (d[0]&1) p2p_room_host(code,32); else if (d[0]&2) p2p_connect(htonl(0xC0A80002u),9000);
    p2p_set_max(3);
    if (!(d[0]&2)) for (uint32_t g=0; g<1u+((d[0]>>2)&3) && g<3; g++) { uint8_t c[HEAD+59]={0}; c[0]='G',c[1]='V',c[2]=1,c[3]=K_CONNECT; put32(c+4,77+g); strcpy((char*)c+HEAD,"guest"); strcpy((char*)c+HEAD+32,"PC"); c[HEAD+58]=7; take_packet(c,sizeof c,htonl(0xC0A80002u+g),9000+g,us/1e6); }
    D = d+1, L = n-1;
    for (int k=0;k<40 && L>3;k++){ us+=100000; p2p_poll(); static uint8_t b[P2P_MAX_MSG]; int t; for(int q=0;q<50&&p2p_recv(&t,b,sizeof b)>=0;q++); for(int i=1;i<P2P_LINKS;i++) for(int q=0;q<50&&p2p_link_recv(i,&t,b,sizeof b)>=0;q++);
        P2PPeer pe[8]; p2p_peers(pe,8); p2p_send(5,b,100); p2p_other(); p2p_other_device(); p2p_ping_ms(); }
    return 0;
}
