// cc -Wall test/ps5_mic.c -o /tmp/ps5_mic && /tmp/ps5_mic
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static int delay;
static void plat_log(const char *fmt, ...) { (void)fmt; }
static void plat_sleep_us(int us) { delay += us; }
#include "../tools/ps5/mic.h"

static int init_calls, init_rc = -1;
static int user_calls, user_rc, user_value = 0xff;
static int open_calls, fail_general, fail_chat;
static int input_calls, input_fail, silent_rc;
static int close_calls;
static const int handle = 0x30000113;

int sceAudioInInit(void) { init_calls++; return init_rc; }
int sceUserServiceGetInitialUser(int *user)
{
    user_calls++;
    *user = user_value;
    return user_rc;
}
int sceAudioInOpen(int user, unsigned type, unsigned index, unsigned len, unsigned freq, unsigned param)
{
    assert(user == 7 && index == 0 && len == 256 && freq == 16000 && param == 0);
    assert(type == 0 || type == 1);
    open_calls++;
    if (type == 1 && fail_general)
        return -1;
    if (type == 0 && fail_chat)
        return -1;
    return handle;
}
int sceAudioInInput(int port, void *buf)
{
    assert(port == handle);
    input_calls++;
    short *s = buf;
    s[0] = (short)(300 + input_calls);
    s[255] = (short)(400 + input_calls);
    return input_fail ? -1 : 0;
}
int sceAudioInGetSilentState(int port)
{
    assert(port == handle);
    return silent_rc;
}
int sceAudioInClose(int port)
{
    assert(port == handle);
    close_calls++;
    return 0;
}

int main(void)
{
    short pcm[512];
    memset(pcm, 0, sizeof(pcm));

    // init refused, then "already started" (0x8026000c) counts as success
    assert(ps5_mic_open(512, 16000) == -1);
    assert(init_calls == 1 && user_calls == 0 && open_calls == 0);
    init_rc = (int)0x8026000cu;
    assert(ps5_mic_open(512, 16000) == -1);
    assert(init_calls == 2 && user_calls == 1 && open_calls == 0);
    assert(ps5_mic_open(512, 16000) == -1);         // system user 0xff refused
    assert(init_calls == 2 && user_calls == 2 && open_calls == 0);
    user_rc = -1;
    user_value = 7;
    assert(ps5_mic_open(512, 16000) == -1);         // user service error
    assert(user_calls == 3 && open_calls == 0);
    user_rc = 0;
    assert(ps5_mic_open(512, 8000) == -1);          // unsupported rate
    assert(open_calls == 0);

    // both input types refused, then voice chat (type 0) only, then general (type 1)
    fail_general = fail_chat = 1;
    assert(ps5_mic_open(512, 16000) == -1);
    assert(open_calls == 2 && user_calls == 4);
    fail_general = 1;
    fail_chat = 0;
    assert(ps5_mic_open(512, 16000) == handle);
    assert(open_calls == 4 && user_calls == 5);
    assert(ps5_mic_close(handle) == 0 && close_calls == 1);
    fail_general = 0;
    assert(ps5_mic_open(512, 16000) == handle);
    assert(open_calls == 5 && user_calls == 6 && init_calls == 2);
    // early port is kept and reused
    assert(ps5_mic_open(512, 16000) == handle);
    assert(open_calls == 5 && user_calls == 6);

    // 512 frames are read as two 256-frame grains
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(input_calls == 2 && delay == 0);
    assert(pcm[0] == 301 && pcm[255] == 401 && pcm[256] == 302 && pcm[511] == 402);

    // device absent (1) or muted (4) gives silence, not stale sound
    silent_rc = 4;
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(input_calls == 4 && delay == 0);
    for (int i = 0; i < 512; i++) assert(!pcm[i]);
    silent_rc = 1;
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(input_calls == 6 && delay == 0);
    for (int i = 0; i < 512; i++) assert(!pcm[i]);
    silent_rc = 0;
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(pcm[0] == 307 && pcm[511] == 408);

    // a failed read zeroes and waits one grain for each chunk
    input_fail = 1;
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(input_calls == 10 && delay == 32000);
    for (int i = 0; i < 512; i++) assert(!pcm[i]);
    input_fail = 0;
    ps5_mic_read(handle, pcm, 512, 16000);
    assert(input_calls == 12 && delay == 32000 && pcm[0] == 311);

    // a smaller read uses a temporary 256-frame grain, safe for the port's grain
    short small[128];
    memset(small, 1, sizeof(small));
    ps5_mic_read(handle, small, 128, 16000);
    assert(input_calls == 13 && small[0] == 313);

    assert(ps5_mic_close(handle) == 0 && close_calls == 2);
    assert(ps5_mic_close(-1) == 0 && close_calls == 2);
    assert(ps5_mic_open(512, 16000) == handle && open_calls == 6);
    puts("Pass: PS5 AudioIn init/user/open fallbacks, reuse, 2x256 grain assembly, mute and errors");
}
