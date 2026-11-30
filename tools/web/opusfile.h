/* Browser edition only (tools/web/build_wasm.sh): the libopusfile declarations the game uses.
   The browser has no libopusfile, so tools/web/stubs.c makes its calls fail cleanly and Opus songs are skipped
   at the scan. This header stands in for libopusfile's own, so the build needs no libopusfile-dev package. */
#ifndef GHV_WEB_OPUSFILE_H
#define GHV_WEB_OPUSFILE_H

#include <ogg/ogg.h>             /* ogg_int64_t (the browser build has the ogg port) */
#include <opus/opus.h>           /* opus_int16 (the browser build has the opus headers) */

typedef struct OggOpusFile OggOpusFile;

#define OP_FALSE (-1)
#define OP_EOF (-2)
#define OP_HOLE (-3)
#define OP_EINVAL (-131)
#define OP_ENOTFORMAT (-132)

OggOpusFile * op_open_file(const char * path, int * error);
void op_free(OggOpusFile * f);
int op_read_stereo(OggOpusFile * f, opus_int16 * pcm, int n);
int op_pcm_seek(OggOpusFile * f, ogg_int64_t frame);
ogg_int64_t op_pcm_total(const OggOpusFile * f, int link);

#endif
