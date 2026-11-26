/* The launcher's Check for updates (see nk_update.h; after melee-wii's
 * launcher/update.c).
 *
 * GitHub's API names the latest release, its zip and the zip's SHA-256
 * (https://api.github.com/repos/<repo>/releases/latest). Installing downloads
 * the zip over TLS (nk_https.c), checks the SHA-256 and each file's CRC-32,
 * and writes the files where the zip puts them, as the README's install step
 * does by hand: only apps/nookery/ (the zip's nookery-lobby-server/ is for
 * whoever runs a lobby server, not for the card). A lobby_servers.txt already
 * on the card is the player's list and is kept. boot.dol goes last, written
 * beside and then renamed. */

#include "nk_update.h"

#include <gccore.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#include <wl/base/base.h>

#include "bearssl.h"
#include "nk_entropy.h"
#include "nk_https.h"
#include "nk_json.h"
#include "nk_socket.h"

#ifndef NK_VERSION
#error "NK_VERSION (wii/cmake/Wii.cmake, from meta.xml) is not defined"
#endif
#ifndef NK_UPDATE_REPO
#define NK_UPDATE_REPO "wize-logic/Nookery-Wii"
#endif
#define API_URL "https://api.github.com/repos/" NK_UPDATE_REPO "/releases/latest"
#define USER_AGENT "nookery-wii/" NK_VERSION
#define ASSET_PREFIX "nookery-wii-v"
#define APP_DIR "apps/nookery/"
#define KEEP_FILE "apps/nookery/lobby_servers.txt" /* the player's list (Online > Lobby servers) */
#define SKIP_DIR "nookery-lobby-server/"           /* the lobby server's files: not for the card */
#define SD_ROOT "sd:/"
#define ZIP_MAX (64u << 20)
#define NET_WAIT_MS 25000
/* below the launcher's own thread (libogc's main, 64): the TLS handshake is
 * seconds of work, and above it the screen and the controllers would wait */
#define UPDATE_THREAD_PRIORITY 32

/* settings.c: update_test_version, a version to act as (a test of the install) */
extern char g_nk_update_test_version[];

static volatile int s_state = NK_UPDATE_IDLE;
static char s_version[40], s_error[96];
static char s_zip_url[1024];
static uint8_t s_sha256[32];
static int s_have_sha;
static lwp_t s_thread = LWP_THREAD_NULL;
static uint8_t s_stack[64 * 1024] __attribute__((aligned(32)));

static void sleep_ms(uint32_t ms)
{
    struct timespec ts = {ms / 1000, (long) (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void failed(const char* text)
{
    snprintf(s_error, sizeof(s_error), "%s", text);
    WL_LOG_W("update", "check failed: %s", text);
    s_state = NK_UPDATE_FAILED;
}

/* a is a newer version than b ("0.10.0" after "0.9.2") */
static int version_newer(const char* a, const char* b)
{
    while (*a || *b) {
        unsigned long x = 0, y = 0;
        while (*a >= '0' && *a <= '9') {
            x = x * 10 + (unsigned long) (*a++ - '0');
        }
        while (*b >= '0' && *b <= '9') {
            y = y * 10 + (unsigned long) (*b++ - '0');
        }
        if (x != y) {
            return x > y;
        }
        while (*a && (*a < '0' || *a > '9')) {
            a++;
        }
        while (*b && (*b < '0' || *b > '9')) {
            b++;
        }
    }
    return 0;
}

static int hex_byte(const char* p)
{
    int v = 0;
    for (int i = 0; i < 2; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v |= c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v |= c - 'A' + 10;
        } else {
            return -1;
        }
    }
    return v;
}

/* The release's version and zip, from the API's answer */
static int read_release(const char* text, uint32_t len)
{
    NkJson doc, assets, a;
    char tag[32], name[96], digest[80];
    int n;
    if (nk_json_parse(&doc, text, len) < 0 || nk_json_type(&doc) != NK_JSON_OBJECT) {
        return -1;
    }
    nk_json_get_string(&doc, "tag_name", tag, sizeof(tag), "");
    snprintf(s_version, sizeof(s_version), "%s", tag[0] == 'v' ? tag + 1 : tag);
    if (!s_version[0] || nk_json_get(&doc, "assets", &assets) < 0) {
        return -1;
    }
    n = nk_json_count(&assets);
    for (int i = 0; i < n; i++) {
        size_t nl;
        nk_json_at(&assets, i, &a);
        nk_json_get_string(&a, "name", name, sizeof(name), "");
        nl = strlen(name);
        /* nookery-wii-vX.Y.Z.zip (not the symbols beside it) */
        if (strncmp(name, ASSET_PREFIX, strlen(ASSET_PREFIX)) != 0 || nl < 4 || strcmp(name + nl - 4, ".zip") != 0) {
            continue;
        }
        nk_json_get_string(&a, "browser_download_url", s_zip_url, sizeof(s_zip_url), "");
        nk_json_get_string(&a, "digest", digest, sizeof(digest), "");
        s_have_sha = 0;
        if (strncmp(digest, "sha256:", 7) == 0 && strlen(digest) == 7 + 64) {
            s_have_sha = 1;
            for (int k = 0; k < 32; k++) {
                int v = hex_byte(digest + 7 + 2 * k);
                if (v < 0) {
                    s_have_sha = 0;
                    break;
                }
                s_sha256[k] = (uint8_t) v;
            }
        }
        return s_zip_url[0] ? 0 : -1;
    }
    return -1;
}

static void* check_thread(void* unused)
{
    uint8_t* body = NULL;
    uint32_t len = 0, start = nk_time_ms(), net_ms;
    char error[96];
    (void) unused;
    WL_LOG_I("update", "bringing the network up");
    if (nk_socket_init() < 0) {
        failed("Could not start the network");
        return NULL;
    }
    while (!nk_net_ready()) {
        if (nk_time_ms() - start >= NET_WAIT_MS) {
            failed("No internet connection");
            return NULL;
        }
        sleep_ms(100);
    }
    net_ms = nk_time_ms() - start;
    WL_LOG_I("update", "the network is up (%u ms); asking GitHub", (unsigned) net_ms);
    nk_entropy_init();
    if (nk_https_get(API_URL, "application/vnd.github+json", USER_AGENT, 1u << 20, &body, &len, NULL, NULL, error,
                     sizeof(error)) < 0)
    {
        failed(error);
        return NULL;
    }
    if (read_release((const char*) body, len) < 0) {
        free(body);
        failed("GitHub's answer has no release zip");
        return NULL;
    }
    free(body);
    const char* running = g_nk_update_test_version[0] ? g_nk_update_test_version : NK_VERSION;
    WL_LOG_I("update", "GitHub's answer %u ms after: latest %s, this is %s%s%s",
             (unsigned) (nk_time_ms() - start - net_ms), s_version, running,
             g_nk_update_test_version[0] ? " (update_test_version)" : "",
             s_have_sha ? "" : " (no SHA-256 given for its zip)");
    s_state = version_newer(s_version, running) ? NK_UPDATE_AVAILABLE : NK_UPDATE_NONE;
    return NULL;
}

void nk_update_check_start(void)
{
    /* one check at a time; a release already found is kept (an install that
     * failed is tried again) */
    if (s_state == NK_UPDATE_CHECKING || s_state == NK_UPDATE_AVAILABLE) {
        return;
    }
    if (s_thread != LWP_THREAD_NULL) {
        LWP_JoinThread(s_thread, NULL); /* (the last check's, finished) */
        s_thread = LWP_THREAD_NULL;
    }
    s_error[0] = '\0';
    s_state = NK_UPDATE_CHECKING;
    if (LWP_CreateThread(&s_thread, check_thread, NULL, s_stack, sizeof(s_stack), UPDATE_THREAD_PRIORITY) < 0) {
        s_thread = LWP_THREAD_NULL;
        failed("Could not start the check");
    }
}

int nk_update_state(void)
{
    return s_state;
}

const char* nk_update_version(void)
{
    return s_version;
}

const char* nk_update_error(void)
{
    return s_error;
}

void nk_update_wait(int ms)
{
    while (s_state == NK_UPDATE_CHECKING && ms > 0) {
        sleep_ms(50);
        ms -= 50;
    }
}

/* ---- installing ------------------------------------------------------------ */

typedef struct {
    void (*progress)(const char* what, int done, int total);
    uint32_t last;
} Ctx;

static void download_progress(uint32_t done, uint32_t total, void* ctx)
{
    Ctx* c = (Ctx*) ctx;
    char what[64];
    if ((total == 0 || done - c->last < 64 * 1024) && done != total) {
        return;
    }
    c->last = done;
    snprintf(what, sizeof(what), "Downloading  (%u of %u KB)", (unsigned) (done / 1024), (unsigned) (total / 1024));
    c->progress(what, (int) (done / 1024), (int) (total / 1024));
}

static uint32_t le16(const uint8_t* p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8);
}

static uint32_t le32(const uint8_t* p)
{
    return le16(p) | (le16(p + 2) << 16);
}

/* 1: one of apps/nookery's; 0: skipped (the lobby server's); -1: anywhere else */
static int allowed(const char* name)
{
    if (name[0] == '/' || strstr(name, "..") != NULL || strchr(name, '\\') != NULL || strchr(name, ':') != NULL) {
        return -1;
    }
    if (strncmp(name, APP_DIR, strlen(APP_DIR)) == 0) {
        return 1;
    }
    return strncmp(name, SKIP_DIR, strlen(SKIP_DIR)) == 0 ? 0 : -1;
}

/* Makes the folders of `path` (below the root) */
static void make_dirs(const char* path)
{
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char* p = dir + strlen(SD_ROOT); *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(dir, 0777);
            *p = '/';
        }
    }
}

static int write_file(const char* path, const uint8_t* data, uint32_t len)
{
    FILE* f;
    int ok;
    make_dirs(path);
    f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    ok = fwrite(data, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}

static int file_exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* One entry's bytes (malloc'd), checked against its CRC-32 */
static uint8_t* extract(const uint8_t* zip, uint32_t zip_len, const uint8_t* central, uint32_t* out_len)
{
    uint32_t method = le16(central + 10), crc = le32(central + 16), csize = le32(central + 20);
    uint32_t usize = le32(central + 24), local = le32(central + 42);
    const uint8_t* data;
    uint8_t* out;
    if (local + 30 > zip_len || le32(zip + local) != 0x04034B50) {
        return NULL;
    }
    data = zip + local + 30 + le16(zip + local + 26) + le16(zip + local + 28);
    if ((uint32_t) (data - zip) + csize > zip_len || usize > ZIP_MAX) {
        return NULL;
    }
    out = (uint8_t*) memalign(32, usize + 1);
    if (out == NULL) {
        return NULL;
    }
    if (method == 0 && csize == usize) {
        memcpy(out, data, usize);
    } else if (method == 8) {
        z_stream z;
        int res;
        memset(&z, 0, sizeof(z));
        z.next_in = (Bytef*) data;
        z.avail_in = csize;
        z.next_out = out;
        z.avail_out = usize;
        if (inflateInit2(&z, -MAX_WBITS) != Z_OK) {
            free(out);
            return NULL;
        }
        res = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        if (res != Z_STREAM_END || z.total_out != usize) {
            free(out);
            return NULL;
        }
    } else {
        free(out);
        return NULL;
    }
    if (crc32(0, out, usize) != crc) {
        free(out);
        return NULL;
    }
    *out_len = usize;
    return out;
}

int nk_update_install(void (*progress)(const char* what, int done, int total), char* error, int error_size)
{
    Ctx ctx = {progress, 0};
    uint8_t *zip = NULL, digest[32];
    uint32_t zip_len = 0, eocd = 0, count, dir, at;
    int written = 0, total = 0, have_dol = 0;
    char path[256];
    if (s_state != NK_UPDATE_AVAILABLE) {
        snprintf(error, error_size, "No update to install");
        return -1;
    }
    WL_LOG_I("update", "installing %s from %.80s", s_version, s_zip_url);
    progress("Downloading", 0, 0);
    if (nk_https_get(s_zip_url, "application/octet-stream", USER_AGENT, ZIP_MAX, &zip, &zip_len, download_progress,
                     &ctx, error, error_size) < 0)
    {
        WL_LOG_W("update", "download failed: %s", error);
        return -1;
    }
    if (s_have_sha) {
        br_sha256_context sha;
        br_sha256_init(&sha);
        br_sha256_update(&sha, zip, zip_len);
        br_sha256_out(&sha, digest);
        if (memcmp(digest, s_sha256, 32) != 0) {
            free(zip);
            snprintf(error, error_size, "The download is not the release's file (SHA-256)");
            WL_LOG_W("update", "%s", error);
            return -1;
        }
    }
    /* the end of central directory, then each entry */
    for (uint32_t i = zip_len >= 22 ? zip_len - 22 : 0; i > 0 && zip_len - i < 65558; i--) {
        if (le32(zip + i) == 0x06054B50) {
            eocd = i;
            break;
        }
    }
    if (eocd == 0) {
        free(zip);
        snprintf(error, error_size, "The download is not a zip");
        return -1;
    }
    count = le16(zip + eocd + 10);
    dir = le32(zip + eocd + 16);
    /* everything first into memory and checked, then written: a bad zip
     * changes nothing. Pass 0 checks all; 1 writes all but boot.dol; 2 writes
     * boot.dol. */
    for (int pass = 0; pass < 3; pass++) {
        at = dir;
        for (uint32_t i = 0; i < count; i++) {
            char name[200];
            uint32_t nlen, len, next;
            const uint8_t* central;
            uint8_t* data;
            int is_dol, where;
            if (at + 46 > zip_len || le32(zip + at) != 0x02014B50) {
                free(zip);
                snprintf(error, error_size, "The zip's directory is damaged");
                return -1;
            }
            nlen = le16(zip + at + 28);
            if (nlen >= sizeof(name) || at + 46 + nlen > zip_len) {
                free(zip);
                snprintf(error, error_size, "The zip's directory is damaged");
                return -1;
            }
            memcpy(name, zip + at + 46, nlen);
            name[nlen] = '\0';
            next = at + 46 + nlen + le16(zip + at + 30) + le16(zip + at + 32);
            central = zip + at;
            at = next;
            if (nlen == 0 || name[nlen - 1] == '/') {
                continue; /* a folder */
            }
            where = allowed(name);
            if (where < 0) {
                free(zip);
                snprintf(error, error_size, "The zip has a file outside apps/nookery: %.40s", name);
                return -1;
            }
            if (where == 0) {
                continue;
            }
            snprintf(path, sizeof(path), "%s%s", SD_ROOT, name);
            if (strcmp(name, KEEP_FILE) == 0 && file_exists(path)) {
                continue; /* (the player's own list) */
            }
            is_dol = strcmp(name, APP_DIR "boot.dol") == 0;
            if (pass == 0) {
                total++;
                have_dol |= is_dol;
            }
            if ((pass == 1 && is_dol) || (pass == 2 && !is_dol)) {
                continue;
            }
            data = extract(zip, zip_len, central, &len);
            if (data == NULL) {
                free(zip);
                snprintf(error, error_size, "%.60s in the zip is damaged", name);
                return -1;
            }
            if (pass == 0) {
                free(data);
                continue;
            }
            if (is_dol) {
                char tmp[256];
                snprintf(tmp, sizeof(tmp), "%s%s.new", SD_ROOT, name);
                if (write_file(tmp, data, len) < 0 || (unlink(path), rename(tmp, path)) != 0) {
                    free(data);
                    free(zip);
                    snprintf(error, error_size, "Could not write boot.dol");
                    return -1;
                }
            } else if (write_file(path, data, len) < 0) {
                free(data);
                free(zip);
                snprintf(error, error_size, "Could not write %.60s", name);
                return -1;
            }
            free(data);
            written++;
            WL_LOG_I("update", "wrote %s (%u bytes)", path, (unsigned) len);
            progress("Installing", written, total);
        }
        if (pass == 0 && !have_dol) {
            free(zip);
            snprintf(error, error_size, "The zip has no apps/nookery/boot.dol");
            return -1;
        }
    }
    free(zip);
    WL_LOG_I("update", "installed %s: %d files", s_version, written);
    return 0;
}
