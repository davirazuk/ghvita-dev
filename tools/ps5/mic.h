// The PS5 SDL driver only implements output. Capture is imported at link time from
// libSceAudioIn (tools/ps5/audioin.s, linked by tools/ps5/build.py): loading the module
// at run time with sceKernelLoadStartModule fails on a title (0x80020002 from
// /system/common/lib). AudioIn takes 128 or 256 frame grains at 16000 or 48000 Hz;
// 512 fails (0x80260102). Stage Dive asks for 512 at 16 kHz, so each read fills two
// 256-frame grains. The port is opened early and kept for the whole run: a late
// sceAudioInInit/Open can be refused on the console.
int sceAudioInInit(void);
int sceAudioInOpen(int user, unsigned type, unsigned index, unsigned len, unsigned freq, unsigned param);
int sceAudioInInput(int handle, void *dest);
int sceAudioInGetSilentState(int handle);
int sceAudioInClose(int handle);
int sceUserServiceGetInitialUser(int *user);

static int mic_port = -1;
static int mic_port_rate;
static int mic_chunk;
static int mic_state = -1;
static bool mic_service;
static bool mic_bad_read;
static bool mic_bad_state;

static int ps5_mic_init(void)
{
    if (mic_service)
        return 0;
    int r = sceAudioInInit();
    if ((unsigned)r == 0x8026000cu || (unsigned)r == 0x8026000eu)       // already started
        r = 0;
    if (r < 0) {
        plat_log("mic: AudioIn init %d (0x%08x)", r, (unsigned)r);
        return -1;
    }
    mic_service = true;
    plat_log("mic: AudioIn init 0");
    return 0;
}

static int ps5_mic_open(int grain, int rate)
{
    if (rate != 16000 && rate != 48000) {
        plat_log("mic: AudioIn rate %d unsupported", rate);
        return -1;
    }
    if (mic_port >= 0) {
        if (mic_port_rate != rate) {
            plat_log("mic: AudioIn open at %d Hz, asked %d", mic_port_rate, rate);
            return -1;
        }
        return mic_port;
    }
    if (ps5_mic_init() < 0)
        return -1;
    int user = -1;
    int ur = sceUserServiceGetInitialUser(&user);
    // (a console's users are numbered in the hundreds of millions, 454179703 for one: anything over 15 was thrown away here as nonsense, and no PS5 ever opened its microphone)
    if (ur < 0 || user < 0) {
        plat_log("mic: AudioIn user %d (error %d)", user, ur);
        return -1;
    }
    unsigned chunk = grain > 128 ? 256u : 128u;
    // General input (1) first: a voice-chat path (0) may filter the singing; keep it as fallback.
    int r1 = sceAudioInOpen(user, 1, 0, chunk, (unsigned)rate, 0);
    int r0 = r1 < 0 ? sceAudioInOpen(user, 0, 0, chunk, (unsigned)rate, 0) : -1;
    int port = r1 >= 0 ? r1 : r0;
    if (port < 0) {
        plat_log("mic: AudioIn open failed (user %d, %u grain, %d Hz): general %d (0x%08x), chat %d (0x%08x)",
                 user, chunk, rate, r1, (unsigned)r1, r0, (unsigned)r0);
        return -1;
    }
    mic_port = port;
    mic_port_rate = rate;
    mic_chunk = (int)chunk;
    mic_state = sceAudioInGetSilentState(port);
    plat_log("mic: AudioIn open %d (0x%08x), user %d, type %d, %u grain, %d Hz, state %d",
             port, (unsigned)port, user, r1 >= 0 ? 1 : 0, chunk, rate, mic_state);
    return port;
}

static int ps5_mic_close(int port)
{
    if (port < 0)
        return 0;
    int r = sceAudioInClose(port);
    if (r < 0)
        plat_log("mic: AudioIn close %d (0x%08x)", r, (unsigned)r);
    if (port == mic_port)
        mic_port = -1, mic_chunk = 0, mic_state = -1;
    return r;
}

static void ps5_mic_read(int port, short *out, int grain, int rate)
{
    memset(out, 0, (size_t)grain * sizeof(*out));
    if (port < 0 || grain <= 0 || rate <= 0)
        return;
    const int chunk = mic_chunk ? mic_chunk : (grain > 128 ? 256 : 128);
    for (int done = 0; done < grain; done += chunk) {
        int n = grain - done;
        if (n > chunk)
            n = chunk;
        short tmp[256];
        short *dst = n == chunk ? out + done : tmp;
        int r = sceAudioInInput(port, dst);
        int state = r >= 0 ? sceAudioInGetSilentState(port) : -1;
        if (r >= 0 && n != chunk)
            memcpy(out + done, tmp, (size_t)n * sizeof(*out));
        if (state >= 0 && state != mic_state) {
            plat_log("mic: AudioIn state %d (0x%08x)", state, (unsigned)state);
            mic_state = state;
        }
        if (r < 0) {
            if (!mic_bad_read)
                plat_log("mic: AudioIn read %d (0x%08x)", r, (unsigned)r);
            mic_bad_read = true;
            memset(out + done, 0, (size_t)n * sizeof(*out));
            plat_sleep_us((int)((long long)chunk * 1000000 / rate));
        } else {
            mic_bad_read = false;
            // 1 no microphone, 2 in use, 4 muted, 8 unsupported format: all silence
            if (state != 0) {
                if (!mic_bad_state)
                    plat_log("mic: AudioIn silent state %d (0x%08x)", state, (unsigned)state);
                mic_bad_state = true;
                memset(out + done, 0, (size_t)n * sizeof(*out));
            } else
                mic_bad_state = false;
        }
    }
}
