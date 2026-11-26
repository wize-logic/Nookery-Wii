/* HTTPS GET (see nk_https.h; after melee-wii's so_https.c) */

#include "nk_https.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wl/base/base.h>

#include "nk_socket.h"
#include "nk_tls.h"

#define REDIRECTS 5
#define TIMEOUT_MS 15000
/* (GitHub's download address, a redirect with a signed query, is about 900 characters) */
#define URL_MAX 2048

typedef struct {
    NkTls* tls;
    uint8_t buf[4096]; /* received, not yet used */
    uint32_t have, used;
} Conn;

/* The next bytes of the stream; < 0 when it ended or failed */
static int fill(Conn* c)
{
    int n;
    if (c->used < c->have) {
        return 0;
    }
    n = nk_tls_read(c->tls, c->buf, sizeof(c->buf), TIMEOUT_MS);
    if (n <= 0) {
        return -1;
    }
    c->have = (uint32_t) n;
    c->used = 0;
    return 0;
}

static int read_exact(Conn* c, uint8_t* out, uint32_t len)
{
    while (len) {
        uint32_t take;
        if (fill(c) < 0) {
            return -1;
        }
        take = c->have - c->used < len ? c->have - c->used : len;
        memcpy(out, c->buf + c->used, take);
        c->used += take;
        out += take;
        len -= take;
    }
    return 0;
}

/* A line up to CRLF, without it */
static int read_line(Conn* c, char* out, int size)
{
    int n = 0;
    for (;;) {
        char ch;
        if (fill(c) < 0) {
            return -1;
        }
        ch = (char) c->buf[c->used++];
        if (ch == '\n') {
            if (n > 0 && out[n - 1] == '\r') {
                n--;
            }
            out[n] = '\0';
            return n;
        }
        if (n < size - 1) {
            out[n++] = ch;
        }
    }
}

static int lower_eq(const char* a, const char* b, int n)
{
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') {
            x += 32;
        }
        if (y >= 'A' && y <= 'Z') {
            y += 32;
        }
        if (x != y) {
            return 0;
        }
    }
    return 1;
}

static int split_url(const char* url, char* host, int host_size, char* path, int path_size)
{
    const char *p, *slash;
    int n;
    if (strncmp(url, "https://", 8) != 0) {
        return -1;
    }
    p = url + 8;
    slash = strchr(p, '/');
    n = slash ? (int) (slash - p) : (int) strlen(p);
    if (n <= 0 || n >= host_size) {
        return -1;
    }
    memcpy(host, p, n);
    host[n] = '\0';
    strlcpy(path, slash ? slash : "/", path_size);
    return (int) strlen(slash ? slash : "/") < path_size ? 0 : -1;
}

/* One request: 0 with the body, 1 with a redirect in `location`, < 0 */
static int request(NkTls* tls, const char* url, const char* accept, const char* user_agent, uint32_t max,
                   uint8_t** body, uint32_t* len, char* location, int location_size, NkHttpsProgress progress,
                   void* ctx, char* error, int error_size)
{
    static Conn conn;
    char host[128], path[URL_MAX], line[URL_MAX + 64], addr_text[16];
    char* req;
    uint32_t addr, content_length = 0, got = 0, cap, t;
    int status, chunked = 0, have_length = 0, n;
    uint8_t* out;

    if (split_url(url, host, sizeof(host), path, sizeof(path)) < 0) {
        snprintf(error, error_size, "bad address: %.60s", url);
        return -1;
    }
    t = nk_time_ms();
    if (nk_resolve(host, &addr) < 0) {
        snprintf(error, error_size, "could not find %s (DNS)", host);
        return -1;
    }
    nk_format_ipv4(addr, addr_text, sizeof(addr_text));
    WL_LOG_I("update", "%s is %s (%u ms)", host, addr_text, (unsigned) (nk_time_ms() - t));
    t = nk_time_ms();
    if (nk_tls_open(tls, host, addr, 443, TIMEOUT_MS) < 0) {
        snprintf(error, error_size, "%s: %s", host, nk_tls_error_text(tls));
        return -1;
    }
    WL_LOG_I("update", "TLS to %s open (%u ms)", host, (unsigned) (nk_time_ms() - t));
    req = (char*) malloc(URL_MAX + 1024);
    if (!req) {
        nk_tls_close(tls);
        snprintf(error, error_size, "no memory");
        return -1;
    }
    n = snprintf(req, URL_MAX + 1024,
                 "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: %s\r\nAccept-Encoding: identity\r\n"
                 "Connection: close\r\n\r\n",
                 path, host, user_agent, accept);
    if (n >= URL_MAX + 1023 || nk_tls_write(tls, req, (uint32_t) n) < 0) {
        free(req);
        nk_tls_close(tls);
        snprintf(error, error_size, "%s: could not send the request", host);
        return -1;
    }
    free(req);

    conn.tls = tls;
    conn.have = conn.used = 0;
    if (read_line(&conn, line, sizeof(line)) < 0 || strncmp(line, "HTTP/1.", 7) != 0) {
        nk_tls_close(tls);
        snprintf(error, error_size, "%s: no answer", host);
        return -1;
    }
    status = (int) strtol(line + 9, NULL, 10);
    location[0] = '\0';
    for (;;) {
        n = read_line(&conn, line, sizeof(line));
        if (n < 0) {
            nk_tls_close(tls);
            snprintf(error, error_size, "%s: the answer was cut off", host);
            return -1;
        }
        if (n == 0) {
            break;
        }
        if (lower_eq(line, "content-length:", 15)) {
            content_length = (uint32_t) strtoul(line + 15, NULL, 10);
            have_length = 1;
        } else if (lower_eq(line, "transfer-encoding:", 18) && strstr(line, "chunked")) {
            chunked = 1;
        } else if (lower_eq(line, "location:", 9)) {
            const char* v = line + 9;
            while (*v == ' ') {
                v++;
            }
            strlcpy(location, v, location_size);
        }
    }
    if (chunked) {
        have_length = 0; /* (the chunks say how long it is) */
    }
    if (status >= 300 && status < 400 && location[0]) {
        nk_tls_close(tls);
        return 1;
    }
    if (status != 200) {
        nk_tls_close(tls);
        snprintf(error, error_size, "%s answered %d", host, status);
        return -1;
    }
    if (have_length && content_length > max) {
        nk_tls_close(tls);
        snprintf(error, error_size, "%s: the file is too big (%u bytes)", host, (unsigned) content_length);
        return -1;
    }
    cap = have_length ? content_length : 64 * 1024;
    out = (uint8_t*) memalign(32, cap + 1);
    if (!out) {
        nk_tls_close(tls);
        snprintf(error, error_size, "no memory for %u bytes", (unsigned) cap);
        return -1;
    }
    for (;;) {
        uint32_t part;
        if (chunked) {
            if (read_line(&conn, line, sizeof(line)) < 0) {
                break;
            }
            part = (uint32_t) strtoul(line, NULL, 16);
            if (part == 0) {
                have_length = 1; /* the last chunk: done */
                content_length = got;
                break;
            }
        } else if (have_length) {
            if (got >= content_length) {
                break;
            }
            part = content_length - got < 16384 ? content_length - got : 16384;
        } else {
            if (fill(&conn) < 0) {
                have_length = 1; /* closed: the end of the body */
                content_length = got;
                break;
            }
            part = conn.have - conn.used;
        }
        if (got + part > max) {
            free(out);
            nk_tls_close(tls);
            snprintf(error, error_size, "%s: the file is too big", host);
            return -1;
        }
        if (got + part > cap) {
            uint32_t bigger = cap * 2 > got + part ? cap * 2 : got + part;
            uint8_t* more = (uint8_t*) memalign(32, bigger + 1);
            if (!more) {
                free(out);
                nk_tls_close(tls);
                snprintf(error, error_size, "no memory");
                return -1;
            }
            memcpy(more, out, got);
            free(out);
            out = more;
            cap = bigger;
        }
        if (read_exact(&conn, out + got, part) < 0) {
            break;
        }
        got += part;
        if (chunked) {
            read_line(&conn, line, sizeof(line)); /* the CRLF after the chunk */
        }
        if (progress) {
            progress(got, have_length && !chunked ? content_length : 0, ctx);
        }
    }
    nk_tls_close(tls);
    if (!have_length || got != content_length) {
        free(out);
        snprintf(error, error_size, "%s: the download was cut off", host);
        return -1;
    }
    out[got] = 0;
    *body = out;
    *len = got;
    return 0;
}

int nk_https_get(const char* url, const char* accept, const char* user_agent, uint32_t max, uint8_t** body,
                 uint32_t* len, NkHttpsProgress progress, void* ctx, char* error, int error_size)
{
    char* where = (char*) malloc(URL_MAX);
    char* next = (char*) malloc(URL_MAX);
    NkTls* tls = (NkTls*) memalign(32, sizeof(NkTls));
    int res = -1;
    *body = NULL;
    *len = 0;
    if (!where || !next || !tls) {
        snprintf(error, error_size, "no memory");
        goto done;
    }
    strlcpy(where, url, URL_MAX);
    for (int i = 0; i <= REDIRECTS; i++) {
        res = request(tls, where, accept, user_agent, max, body, len, next, URL_MAX, progress, ctx, error, error_size);
        if (res != 1) {
            goto done;
        }
        strlcpy(where, next, URL_MAX);
    }
    snprintf(error, error_size, "too many redirects");
    res = -1;
done:
    free(where);
    free(next);
    free(tls);
    return res < 0 ? -1 : 0;
}
