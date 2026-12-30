// Browser edition's HTTPS: the same HttpReq calls as src/net.c, through emscripten_fetch.
//
// The browser has no curl, and the game's main loop has no pthreads for the downloader's workers.  The fetch
// calls are asynchronous under the hood but Asyncify makes emscripten_sleep() yield to the browser while the
// transfer runs, so callers keep their ordinary blocking shape and the page stays alive.  Chorus (enchor.us) and
// its files send Access-Control-Allow-Origin: *, which the browser needs for this to work.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <emscripten.h>
#include <emscripten/fetch.h>
#include "net.h"

// requestHeaders is an array of alternating names and values.  A fetch is waited on before the next one starts,
// so one set of buffers is enough.
static char hdr_name[8][128];
static char hdr_value[8][512];
static const char * hdr_ptrs[17];

// one transfer at a time (the downloader's pump is on the main loop): the callbacks mark it finished
static struct {
    const HttpReq * r;
    volatile bool done;
} job;

static void web_finished(emscripten_fetch_t * f)
{
    (void)f;
    job.done = true;
}

static void web_progress(emscripten_fetch_t * f)
{
    (void)f;
    const HttpReq * r = job.r;
    if (!r)
        return;
    if (r->done)
        *r->done = (int64_t)(f->dataOffset + f->numBytes);
    if (r->total)
        *r->total = (int64_t)f->totalBytes;
}

static emscripten_fetch_t * web_start(const HttpReq * r, bool head, char * err, size_t err_size)
{
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    snprintf(attr.requestMethod, sizeof(attr.requestMethod), "%s", head ? "HEAD" : r->post ? "POST" : "GET");
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
    attr.timeoutMSecs = (uint32_t)((r->stall_s > 0 ? r->stall_s : 30) * 1000);
    attr.withCredentials = false;
    job.r = r;
    job.done = false;
    attr.userData = &job;
    attr.onsuccess = web_finished;
    attr.onerror = web_finished;
    attr.onprogress = web_progress;
    if (r->post) {
        attr.requestData = r->post;
        attr.requestDataSize = strlen(r->post);
    }
    int hn = 0;
    for (const char * const * p = r->headers; p && *p && hn < 8; p++) {
        const char * line = *p;
        const char * colon = strchr(line, ':');
        if (!colon)
            continue;
        size_t nn = (size_t)(colon - line);
        if (nn >= sizeof(hdr_name[hn]))
            nn = sizeof(hdr_name[hn]) - 1;
        memcpy(hdr_name[hn], line, nn);
        hdr_name[hn][nn] = 0;
        const char * v = colon + 1;
        while (*v == ' ' || *v == '\t')
            v++;
        snprintf(hdr_value[hn], sizeof(hdr_value[hn]), "%s", v);
        hdr_ptrs[hn * 2] = hdr_name[hn];
        hdr_ptrs[hn * 2 + 1] = hdr_value[hn];
        hn++;
    }
    if (hn) {
        hdr_ptrs[hn * 2] = NULL;
        attr.requestHeaders = hdr_ptrs;
    }
    emscripten_fetch_t * f = emscripten_fetch(&attr, r->url);
    if (!f)
        snprintf(err, err_size, "the browser could not start the download");
    return f;
}

static bool web_wait(emscripten_fetch_t * f, const HttpReq * r, char * err, size_t err_size)
{
    for (int i = 0; !job.done; i++) {
        if (i > 60000) {              // ten minutes, like a stalled curl
            snprintf(err, err_size, "the download timed out");
            return false;
        }
        if (r && r->cancel && *r->cancel) {
            snprintf(err, err_size, "cancelled");
            return false;
        }
        emscripten_sleep(10);
    }
    return true;
}

static int web_once(const HttpReq * r, char ** body, size_t * len, char * err, size_t err_size)
{
    if (body)
        *body = NULL;
    if (len)
        *len = 0;
    if (r->done)
        *r->done = 0;
    if (r->total)
        *r->total = 0;
    char local[160];
    if (!err) {
        err = local;
        err_size = sizeof(local);
    }
    err[0] = 0;
    emscripten_fetch_t * f = web_start(r, false, err, err_size);
    if (!f)
        return 0;
    if (!web_wait(f, r, err, err_size)) {
        emscripten_fetch_close(f);
        if (r->to_file)
            remove(r->to_file);
        return 0;
    }
    int status = f->status;
    size_t n = (size_t)f->numBytes;
    if (status == 0) {
        snprintf(err, err_size, "the browser could not reach the download");
        emscripten_fetch_close(f);
        if (r->to_file)
            remove(r->to_file);
        return 0;
    }
    if (r->to_file) {
        FILE * out = fopen(r->to_file, "wb");
        if (!out) {
            snprintf(err, err_size, "can't write to the browser's storage");
            emscripten_fetch_close(f);
            return 0;
        }
        if (r->filter && n)
            r->filter(r->filter_user, 0, (unsigned char *)f->data, n);
        bool ok = n == 0 || fwrite(f->data, 1, n, out) == n;
        if (fclose(out) != 0 || !ok) {
            snprintf(err, err_size, "can't write to the browser's storage");
            remove(r->to_file);
            status = 0;
        }
    } else if (body) {
        char * b = malloc(n + 1);
        if (!b) {
            snprintf(err, err_size, "out of memory");
            status = 0;
        } else {
            if (n)
                memcpy(b, f->data, n);
            b[n] = 0;
            *body = b;
            if (len)
                *len = n;
        }
    }
    if (r->done)
        *r->done = (int64_t)n;
    if (r->total)
        *r->total = (int64_t)(f->totalBytes ? f->totalBytes : n);
    emscripten_fetch_close(f);
    return status;
}

int http_fetch(const HttpReq * r, char ** body, size_t * len, char * err, size_t err_size)
{
    for (int attempt = 1;; attempt++) {
        int status = web_once(r, body, len, err, err_size);
        if (status)
            return status;
        if (attempt == 3)
            return 0;
        if (body && *body) {
            free(*body);
            *body = NULL;
        }
        emscripten_sleep(attempt * 1000);
    }
}

bool http_location(const char * url, char * out, size_t size, volatile bool * cancel)
{
    HttpReq r = {.url = url, .stall_s = 30};
    r.cancel = cancel;
    char err[160];
    emscripten_fetch_t * f = web_start(&r, true, err, sizeof(err));
    if (!f)
        return false;
    bool ok = web_wait(f, &r, err, sizeof(err)) && f->status >= 200 && f->status < 400 && f->responseUrl;
    if (ok)
        snprintf(out, size, "%s", f->responseUrl);
    emscripten_fetch_close(f);
    return ok;
}

int64_t http_head_size(const char * url, volatile bool * cancel)
{
    HttpReq r = {.url = url, .stall_s = 30};
    r.cancel = cancel;
    char err[160];
    emscripten_fetch_t * f = web_start(&r, true, err, sizeof(err));
    if (!f)
        return -1;
    if (!web_wait(f, &r, err, sizeof(err)) || f->status != 200) {
        emscripten_fetch_close(f);
        return -1;
    }
    int64_t out = -1;
    size_t n = emscripten_fetch_get_response_headers_length(f);
    if (n) {
        char * headers = malloc(n + 1);
        if (headers) {
            emscripten_fetch_get_response_headers(f, headers, n + 1);
            for (char * line = headers; line && *line;) {
                char * end = strstr(line, "\r\n");
                char * next = end ? end + 2 : NULL;
                if (end)
                    *end = 0;
                if (!strncasecmp(line, "content-length:", 15)) {
                    long long v = atoll(line + 15);
                    if (v >= 0)
                        out = (int64_t)v;
                    break;
                }
                line = next;
            }
            free(headers);
        }
    }
    if (out < 0 && f->totalBytes)
        out = (int64_t)f->totalBytes;
    emscripten_fetch_close(f);
    return out;
}

void url_escape(char * out, size_t size, const char * in)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t k = 0;
    for (const unsigned char * p = (const unsigned char *)in; *p && k + 4 < size; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
            strchr("-_.~", *p))
            out[k++] = (char)*p;
        else {
            out[k++] = '%';
            out[k++] = hex[*p >> 4];
            out[k++] = hex[*p & 15];
        }
    }
    out[k] = 0;
}

// Browser downloads and drawing run on the same thread.
void http_progress_read(const volatile int64_t *bytes, const volatile int64_t *size, int64_t *done, int64_t *total)
{
    *done = *bytes;
    *total = *size;
}
