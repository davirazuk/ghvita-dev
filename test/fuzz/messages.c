#include "mp.c"
void lang_names(int which, const void * p, size_t size) { (void)which, (void)p, (void)size; }
static const uint8_t * D; static size_t L; static int host_; static int64_t now_us_ = 1000000;
static int next_(int * type, void * buf, int max)
{
    if (L < 3) return -1;
    *type = D[0] % 48; int n = D[1] | (D[2] & 7) << 8; D += 3, L -= 3;
    if (n > max) n = max;
    if ((size_t)n > L) n = (int)L;
    memcpy(buf, D, n); D += n, L -= n; return n;
}
static int st_ = P2P_CONNECTED;
bool p2p_hosting(void){return host_;} bool p2p_is_open(void){return true;} void p2p_poll(void){now_us_+=16000;} int p2p_state(void){return st_;}
const char * p2p_other(void){return "them";} const char * p2p_my_name(void){return "me";} const char * p2p_other_device(void){return "PC";}
bool p2p_send(int t,const void*d,int n){(void)t; static uint8_t k[P2P_MAX_MSG]; if(n>P2P_MAX_MSG||n<0) __builtin_trap(); if(n)memcpy(k,d,n); return true;}
void p2p_send_fast(int t,const void*d,int n){p2p_send(t,d,n);} bool p2p_link_send(int i,int t,const void*d,int n){(void)i;return p2p_send(t,d,n);} void p2p_link_send_fast(int i,int t,const void*d,int n){(void)i;p2p_send(t,d,n);}
int p2p_recv(int*t,void*b,int m){ if(L && (D[0]&0x80) && host_) return -1; return next_(t,b,m);}
int p2p_link_recv(int i,int*t,void*b,int m){(void)i; return next_(t,b,m);}
double p2p_clock(void){return now_us_/1e6+5;} void p2p_set_max(int g){(void)g;} void p2p_set_busy(bool o){(void)o;} void p2p_set_songs(int n){(void)n;}
bool p2p_link_on(int i){return i>=0&&i<P2P_LINKS;} uint32_t p2p_link_id(int i){return 7u+(uint32_t)i;} int p2p_link_caps(int i){(void)i;return 7;} const char*p2p_link_name(int i){(void)i;return "x";} const char*p2p_link_device(int i){(void)i;return "y";} int p2p_link_backlog(int i){(void)i;return 0;}
static Song sg[2];
int songs_count(void){return 2;} Song*songs_get(int i){ if(i<0||i>1) __builtin_trap(); return &sg[i];} int songs_add(const char*f){(void)f;return -1;} int songs_find(const char*f){(void)f;return -1;}
void dl_mkdirs(const char*p){ if(strstr(p,"..")) __builtin_trap(); } void dl_remove_tree(const char*p){ if(strncmp(p,"/nonexistent/fz/songs/.in_",26)||strchr(p+22,'/')) __builtin_trap(); }
const char*plat_data_dir(void){return "/nonexistent/fz/";} int64_t plat_now_us(void){return now_us_;} void plat_log(const char*f,...){(void)f;}
int LLVMFuzzerTestOneInput(const uint8_t * d, size_t n)
{
    if (n < 2) return 0;
    for (int i=0;i<2;i++){ memset(&sg[i],0,sizeof sg[i]); snprintf(sg[i].folder,256,"/nonexistent/fz/songs/k%d",i); memset(sg[i].name,'n',95); memset(sg[i].artist,'a',95); memset(sg[i].charter,'c',63); sg[i].parts=127; }
    host_ = d[0] & 1; D = d + 1, L = n - 1; st_ = 0; mp_poll(); st_ = P2P_CONNECTED;
    mp_get("k0"); mp_choose(&sg[0]);
    for (int k = 0; k < 12 && L > 2; k++) {
        mp_poll(); int a,b,c,e; char o[96],q[96]; mp_transfer(o,96,&a,q,96,&b,&c);
        for (int p=-1;p<=MP_PLAYERS;p++){ mp_player_pick(p,&a,&b); if(a<-1||a>=PART_COUNT||b<-1||b>=DIFF_COUNT) __builtin_trap(); mp_player_name(p); mp_player_state(p); mp_player_ready(p); mp_player_pedal(p);}
        while(mp_attack_in()>=0); if(mp_mode()<0||mp_mode()>=PM_COUNT) __builtin_trap(); (void)e;
    }
    return 0;
}
