// Browser edition only (tools/web/build_wasm.sh): the libraries the browser can't have.
// Network (curl), archive unpacking (libarchive) and (when libopus couldn't be built) Opus encode/decode fail cleanly, so the game carries on:
// downloads report an error, .zip/.rar/.7z songs aren't offered, Opus songs are skipped at the scan.
#include <stddef.h>
#include <stdarg.h>
#include <curl/curl.h>
#include <archive.h>
#include <archive_entry.h>
#include <opus/opus.h>
#include <opusfile.h>          /* libopusfile's own (GHV_WEB_OPUS), else the stand-in tools/web/opusfile.h */

CURLcode curl_global_init(long flags) { (void)flags; return CURLE_OK; }
CURL * curl_easy_init(void) { return NULL; }
CURLcode (curl_easy_setopt)(CURL * c, CURLoption o, ...) { (void)c; (void)o; return CURLE_UNSUPPORTED_PROTOCOL; }
CURLcode curl_easy_perform(CURL * c) { (void)c; return CURLE_UNSUPPORTED_PROTOCOL; }
CURLcode (curl_easy_getinfo)(CURL * c, CURLINFO i, ...) { (void)c; (void)i; return CURLE_UNSUPPORTED_PROTOCOL; }
void curl_easy_cleanup(CURL * c) { (void)c; }
const char * curl_easy_strerror(CURLcode e) { (void)e; return "no network downloads in the browser edition"; }
struct curl_slist * curl_slist_append(struct curl_slist * l, const char * s) { (void)s; return l; }
void curl_slist_free_all(struct curl_slist * l) { (void)l; }

struct archive * archive_read_new(void) { return NULL; }
int archive_read_support_format_zip(struct archive * a) { (void)a; return ARCHIVE_FATAL; }
int archive_read_support_format_rar(struct archive * a) { (void)a; return ARCHIVE_FATAL; }
int archive_read_support_format_rar5(struct archive * a) { (void)a; return ARCHIVE_FATAL; }
int archive_read_support_format_7zip(struct archive * a) { (void)a; return ARCHIVE_FATAL; }
int archive_read_open_filename(struct archive * a, const char * f, size_t b) { (void)a; (void)f; (void)b; return ARCHIVE_FATAL; }
int archive_read_next_header(struct archive * a, struct archive_entry ** e) { (void)a; (void)e; return ARCHIVE_FATAL; }
la_ssize_t archive_read_data(struct archive * a, void * b, size_t n) { (void)a; (void)b; (void)n; return -1; }
int archive_read_free(struct archive * a) { (void)a; return ARCHIVE_OK; }
const char * archive_error_string(struct archive * a) { (void)a; return "archives can't be opened in the browser edition"; }
const char * archive_entry_pathname(struct archive_entry * e) { (void)e; return ""; }
const char * archive_entry_pathname_utf8(struct archive_entry * e) { (void)e; return ""; }
__LA_MODE_T archive_entry_filetype(struct archive_entry * e) { (void)e; return 0; }

#ifndef GHV_WEB_OPUS            /* (built with real libopus + libopusfile: theirs are linked instead) */
OggOpusFile * op_open_file(const char * p, int * err) { (void)p; if (err) *err = OP_ENOTFORMAT; return NULL; }
void op_free(OggOpusFile * f) { (void)f; }
int op_pcm_seek(OggOpusFile * f, ogg_int64_t o) { (void)f; (void)o; return OP_EINVAL; }
ogg_int64_t op_pcm_total(const OggOpusFile * f, int l) { (void)f; (void)l; return OP_EINVAL; }
int op_read_stereo(OggOpusFile * f, opus_int16 * pcm, int n) { (void)f; (void)pcm; (void)n; return OP_EINVAL; }

OpusEncoder * opus_encoder_create(opus_int32 fs, int ch, int app, int * err) { (void)fs; (void)ch; (void)app; if (err) *err = OPUS_UNIMPLEMENTED; return NULL; }
int opus_encoder_ctl(OpusEncoder * e, int req, ...) { (void)e; (void)req; return OPUS_UNIMPLEMENTED; }
opus_int32 opus_encode(OpusEncoder * e, const opus_int16 * pcm, int n, unsigned char * d, opus_int32 m) { (void)e; (void)pcm; (void)n; (void)d; (void)m; return OPUS_UNIMPLEMENTED; }
void opus_encoder_destroy(OpusEncoder * e) { (void)e; }
#endif
