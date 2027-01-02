// Guitar Hero 3's own cutting, counted over the camera tracks of the 74 songs on its disc that have one (3482 cuts): which kind of shot a song opens on, which follows which, and how long each stays (10th, 50th,
// 90th centiles, ms). Statistics only: no shot data of the game's. Beside World Tour's (wtcam_table.inc) a shot stays twice as long, and nine in ten are of somebody in the band: 8 hundredths of a song are seen
// from far off, over the crowd
enum { G3_CLOSE, G3_MID, G3_STAGE, G3_LONG, G3_ORBIT, G3_SOLO, G3_SINGER, G3_SINGCLOSE, G3_DRUMS, G3_BASS, G3_ZOOMIN, G3_ZOOMOUT, G3_DOLLY, G3_SPECIAL, G3_REAR, G3_KINDS };
static const uint8_t g3_first[G3_KINDS] = {3, 41, 1, 23, 0, 0, 1, 0, 3, 1, 0, 0, 0, 1, 0};
static const uint16_t g3_len[G3_KINDS][3] = {{2404, 4560, 7770}, {2563, 4352, 7537}, {2455, 4537, 7843}, {2510, 4503, 8239}, {3778, 6149, 10268}, {3740, 6077, 9514}, {2445, 3858, 6234}, {2323, 3716, 5915}, {1330, 2000, 3638}, {2272, 3315, 5601}, {3934, 6622, 9600}, {3521, 6864, 9035}, {4325, 6969, 10078}, {3828, 5967, 10224}, {2828, 7087, 10900}};
static const uint8_t g3_next[G3_KINDS][G3_KINDS] = {
    {83, 168, 158, 96, 68, 25, 89, 56, 65, 17, 20, 13, 21, 15, 4},   // CLOSE
    {169, 0, 97, 25, 28, 5, 42, 28, 30, 11, 6, 4, 16, 7, 4},   // MID
    {150, 71, 0, 58, 22, 6, 40, 32, 25, 6, 10, 7, 14, 10, 1},   // STAGE
    {78, 30, 35, 0, 22, 3, 28, 13, 17, 12, 9, 1, 13, 1, 0},   // LONG
    {67, 45, 24, 16, 34, 11, 26, 12, 9, 4, 2, 4, 2, 3, 2},   // ORBIT
    {18, 6, 5, 4, 13, 0, 5, 2, 5, 0, 1, 1, 1, 2, 0},   // SOLO
    {76, 51, 48, 13, 18, 0, 0, 57, 17, 6, 5, 4, 6, 5, 2},   // SINGER
    {65, 34, 39, 13, 16, 1, 35, 0, 4, 4, 3, 1, 5, 4, 1},   // SINGCLOSE
    {79, 31, 10, 11, 14, 4, 14, 3, 0, 8, 8, 1, 5, 4, 1},   // DRUMS
    {22, 13, 12, 7, 1, 1, 7, 3, 2, 0, 1, 1, 1, 2, 1},   // BASS
    {28, 2, 4, 2, 9, 1, 5, 7, 3, 2, 0, 0, 4, 1, 0},   // ZOOMIN
    {8, 2, 2, 16, 4, 0, 3, 1, 2, 0, 0, 0, 0, 1, 0},   // ZOOMOUT
    {37, 2, 12, 6, 5, 3, 5, 7, 7, 1, 1, 2, 1, 1, 0},   // DOLLY
    {14, 2, 8, 3, 10, 3, 6, 4, 1, 1, 2, 2, 2, 3, 0},   // SPECIAL
    {2, 4, 0, 1, 1, 0, 2, 1, 3, 1, 0, 0, 0, 1, 0},   // REAR
};
