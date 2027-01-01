// Optional two-part animation. Roll once per whole second ahead of time so all
// texture and sound loading finishes before playback, independently of frame rate.
typedef struct {
    Tex *sheet;
    Sound *sound;
    int cols, rows, frames;
    float fps;
} SongClipPart;

#define CLIP_SCREAM_VOL 1.3f
#define CLIP_STATIC_VOL 2.0f
#define CLIP_GAP 0.10
#define CLIP_STATIC_DUR 2.5                // the stare's own length: the static holds as long as it does

static struct {
    SongClipPart part[2];
    double at, start;
    int phase, voice;
    bool ducked;
} clip = {.at = -1, .voice = -1};

static void clip_silence(void)
{
    if (clip.voice >= 0)
        sound_adjust_owned(clip.voice, clip.part[clip.phase].sound, -1);
    clip.voice = -1;
    if (clip.ducked) {
        audio_song_duck(1.0f);
        clip.ducked = false;
    }
    if (clip.start > 0) clip.at = -1;
    clip.start = 0;
}

static void clip_clear(void)
{
    clip_silence();
    clip.at = -1;
    for (int i = 0; i < 2; i++) {
        if (clip.part[i].sheet) tex_free(clip.part[i].sheet);
        clip.part[i].sheet = NULL;
    }
}

static double clip_roll(uint32_t seed, double from, double end, unsigned chance)
{
    seed |= 1;
    for (double t = floor(from) + 1; t < end && t < 86400; t++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        if (seed % chance == 0) return t;
    }
    return -1;
}

static void clip_prepare(double from, double end)
{
    clip_clear();
    char path[512];
    snprintf(path, sizeof(path), "%ssong-clip.txt", plat_asset_dir());
    FILE *f = fopen(path, "r");
    if (!f) return;
    unsigned chance = 50000;            // (a hit about once in this many seconds of play, some 200 songs; the first line's fifth number. 10000, the mod's own, was one in 40: too often)
    bool valid = true;
    char line[128];
    for (int i = 0; i < 2 && valid; i++) {
        SongClipPart *p = &clip.part[i];
        if (!fgets(line, sizeof(line), f)) { valid = false; break; }
        int got = sscanf(line, "%d %d %d %f %u", &p->cols, &p->rows, &p->frames, &p->fps, &chance);
        // (the chance came later: the old file's four numbers a line still work, as rare)
        if (got != 4 && !(i == 0 && got == 5)) valid = false;
        if (p->cols < 1 || p->rows < 1 || p->frames < 1 || p->frames > p->cols*p->rows ||
            !(p->fps >= 1 && p->fps <= 120) || p->frames > p->fps * 3) valid = false;
    }
    fclose(f);
    if (chance < 1 || chance > 1000000) valid = false;
    if (!valid) return;
    double at = clip_roll((uint32_t)gfx_real_us(), from, end, chance);
    if (at < 0) return;
    for (int i = 0; i < 2; i++) {
        SongClipPart *p = &clip.part[i];
        snprintf(path, sizeof(path), "%ssong-clip-%d.png", plat_asset_dir(), i);
        p->sheet = tex_load(path, TEX_COMPRESS);
        if (!p->sound) {
            snprintf(path, sizeof(path), "%ssfx/song-clip-%d.ogg", plat_asset_dir(), i);
            p->sound = sound_load(path);
        }
        if (!p->sheet || !p->sound) {
            clip_clear();
            return;
        }
    }
    clip.at = at;
}

static void clip_draw(bool live, double song, double end)
{
    if (clip.at < 0) return;
    if (!live || song >= end || song <= 0) {
        clip_silence();
        return;
    }
    if (song < clip.at) return;
    double now = gfx_real_us() / 1e6;
    if (clip.start == 0) {
        if (song - clip.at > 0.5) {
            clip.at = -1;
            return;
        }
        clip.start = now;
        clip.phase = 0;
        audio_song_duck(0.12f);
        clip.ducked = true;
        clip.voice = sound_play(clip.part[0].sound, CLIP_SCREAM_VOL, false);
    }
    double age = now - clip.start;
    double tail = age - (clip.part[0].frames / clip.part[0].fps + CLIP_GAP);
    if (tail >= CLIP_STATIC_DUR || age < 0) {
        clip_silence();
        return;
    }
    if (tail >= 0 && !clip.phase) {
        sound_adjust_owned(clip.voice, clip.part[0].sound, -1);
        clip.phase = 1;
        clip.voice = sound_play(clip.part[1].sound, CLIP_STATIC_VOL, true);
    }
    SongClipPart *p = &clip.part[clip.phase];
    float alpha = clip.phase ? (float)(1 - tail / CLIP_STATIC_DUR) : 1;
    if (clip.phase) sound_adjust_owned(clip.voice, p->sound, CLIP_STATIC_VOL * alpha);
    int k = (int)((clip.phase ? tail : age) * p->fps);
    if (clip.phase) k %= p->frames;
    else if (k >= p->frames) k = p->frames-1;
    float x = k % p->cols, y = k / p->cols;
    Sprite s = {p->sheet, x/p->cols, y/p->rows, (x+1)/p->cols, (y+1)/p->rows,
                p->sheet->w/p->cols, p->sheet->h/p->rows};
    // the whole screen, the pads' strip under the picture too (a phone held upright): nothing of the
    // game shows through. The frame's own shape kept (a 4:3 sheet, like the jumpscare it's from): it
    // covers, the sides or the top going over the edge, so it's never stretched thin or fat
    float below = plat_below();
    float sw = SCREEN_W, sh = SCREEN_H + below;
    float fw = (float)p->sheet->w / p->cols, fh = (float)p->sheet->h / p->rows;
    float dw = sw, dh = sw * fh / fw, ox = 0.0f, oy = (sh - dh) * 0.5f;
    if (dh < sh) {
        dh = sh;
        dw = sh * fw / fh;
        ox = (sw - dw) * 0.5f;
        oy = 0.0f;
    }
    if (below > 0) {
        gfx_2d_tall(below);
        gfx_sprite(&s, ox, oy, dw, dh, fade_alpha(WHITE, alpha));
        gfx_below_end();
    } else {
        gfx_2d();
        gfx_sprite(&s, ox, oy, dw, dh, fade_alpha(WHITE, alpha));
    }
}
