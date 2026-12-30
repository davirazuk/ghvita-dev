// cc -O1 -Isrc -ffunction-sections -fdata-sections -Wl,--gc-sections -fsanitize=undefined test/download_progress.c -pthread -lm -o /tmp/download_progress
// Simulate a transfer switching files while all three views read progress.
#include <assert.h>
#include "net.c"
#include "dl.c"
static void *writer(void *unused)
{
    HttpReq r = {.done = &jobs[0].done, .total = &jobs[0].total};
    for (int i = 0; i < 200000; i++) {
        progress_write(&r, 1, 4);
        progress_write(&r, 0, 0);
        progress_write(&r, 3, 4);
    }
    return NULL;
}
int main(void)
{
    jobs[0].state = JOB_DOWNLOADING;
    job_count = 1;
    pthread_t th;
    assert(!pthread_create(&th, NULL, writer, NULL));
    for (int i = 0; i < 100000; i++) {
        DlJob j;
        char buf[256];
        int pct;
        assert(dl_jobs_list(&j, 1) == 1);
        assert((!j.total && j.done == 0 && j.percent == -1) ||
               (j.total == 4 && (j.done == 1 || j.done == 3) && j.percent == j.done * 25));
        dl_job_state("", &pct, NULL, 0);
        assert(pct == -1 || pct == 25 || pct == 75);
        dl_now(buf, sizeof buf);
    }
    pthread_join(th, NULL);
    puts("100000 reads per view passed");
}
