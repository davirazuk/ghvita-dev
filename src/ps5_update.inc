// The PC offers a local build. Only the PC can install it after this title exits.
// An offer alone never starts an FTP transfer.
static char pc_host[32], ticket[33];

static int pc_update(bool accept)
{
    char path[512], url[128], err[160] = "", *body = NULL;
    size_t len = 0;
    if (!accept) {
        state = UP_CHECKING;
        snprintf(path, sizeof(path), "%spc-update.txt", plat_data_dir());
        FILE *f = fopen(path, "r");
        unsigned a, b, c, d;
        int n = f ? fscanf(f, "%3u.%3u.%3u.%3u", &a, &b, &c, &d) : 0;
        if (f) fclose(f);
        if (n != 4 || b > 255 || c > 255 || d > 255 ||
            !(a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31))) {
            state = UP_NONE;
            return 0;
        }
        snprintf(pc_host, sizeof(pc_host), "%u.%u.%u.%u", a, b, c, d);
    } else {
        snprintf(path, sizeof(path), "%spc-request.txt", plat_data_dir());
        FILE *f = fopen(path, "w");
        int n = f ? fprintf(f, "%s", ticket) : -1;
        if (!f || fclose(f) || n != 32) {
            fail("Could not save the update request");
            return 0;
        }
    }
    snprintf(url, sizeof(url), "http://%s:18271/%s/%d", pc_host, accept ? "install" : "version", GHV_BUILD);
    HttpReq req = {.url = url, .post = accept ? ticket : NULL, .stall_s = 6};
    int status = http_fetch(&req, &body, &len, err, sizeof(err));
    if (accept) {
        if (status == 200 && body && !strcmp(body, "queued"))
            state = UP_DONE;
        else
            fail("PC unavailable. Return to the menu and try later");
    } else {
        int version = 0;
        if (status == 200 && body && sscanf(body, "%9d %32[0-9a-f]", &version, ticket) == 2 &&
            strlen(ticket) == 32 && version > GHV_BUILD) {
            offered = version;
            offered_size = 0;
            state = UP_AVAILABLE;
        } else state = UP_NONE;
    }
    free(body);
    return 0;
}
