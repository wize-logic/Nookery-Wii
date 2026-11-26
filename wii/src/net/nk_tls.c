/* The TLS client (see nk_tls.h; after melee-wii's so_tls.c) */

#include "nk_tls.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "nk_entropy.h"
#include "nk_socket.h"
#include "nk_tcp.h"

/* 2026-11-25 00:00 UTC: no certificate in use may have expired before this
 * (a Wii's clock is often unset). Move it on when the roots are made again. */
#define NK_TLS_BUILD_TIME 1795564800u
#define DAYS_TO_1970 719528u /* BearSSL counts days from 0000-01-01 */

static void client_init(NkTls* t)
{
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,       BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,       BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    };
    br_ssl_client_context* cc = &t->sc;
    br_ssl_engine_context* eng = &cc->eng;
    br_x509_minimal_context* xc = &t->xc;
    time_t clock = time(NULL);
    uint32_t now = clock > 946684800 ? (uint32_t) clock : 0;

    br_ssl_client_zero(cc);
    br_ssl_engine_set_versions(eng, BR_TLS12, BR_TLS12);
    br_x509_minimal_init(xc, &br_sha256_vtable, nk_tls_anchors, nk_tls_anchor_count);
    br_ssl_engine_set_suites(eng, suites, sizeof(suites) / sizeof(suites[0]));
    br_ssl_engine_set_default_rsavrfy(eng);
    br_ssl_engine_set_default_ecdsa(eng);
    br_x509_minimal_set_rsa(xc, br_ssl_engine_get_rsavrfy(eng));
    br_x509_minimal_set_ecdsa(xc, br_ssl_engine_get_ec(eng), br_ssl_engine_get_ecdsa(eng));
    br_ssl_engine_set_hash(eng, br_sha1_ID, &br_sha1_vtable);
    br_ssl_engine_set_hash(eng, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_hash(eng, br_sha384_ID, &br_sha384_vtable);
    br_ssl_engine_set_hash(eng, br_sha512_ID, &br_sha512_vtable);
    br_x509_minimal_set_hash(xc, br_sha1_ID, &br_sha1_vtable);
    br_x509_minimal_set_hash(xc, br_sha256_ID, &br_sha256_vtable);
    br_x509_minimal_set_hash(xc, br_sha384_ID, &br_sha384_vtable);
    br_x509_minimal_set_hash(xc, br_sha512_ID, &br_sha512_vtable);
    br_ssl_engine_set_x509(eng, &xc->vtable);
    br_ssl_engine_set_prf_sha256(eng, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(eng, &br_tls12_sha384_prf);
    br_ssl_engine_set_default_aes_gcm(eng);
    br_ssl_engine_set_default_chapol(eng);
    br_ssl_engine_set_buffers_bidi(eng, t->ibuf, sizeof(t->ibuf), t->obuf, sizeof(t->obuf));

    if (now < NK_TLS_BUILD_TIME) {
        now = NK_TLS_BUILD_TIME;
    }
    br_x509_minimal_set_time(xc, DAYS_TO_1970 + now / 86400, now % 86400);
}

static int fail(NkTls* t, int error)
{
    t->failed = 1;
    t->last_error = error;
    return -1;
}

static void sleep_ms(uint32_t ms)
{
    struct timespec ts = {ms / 1000, (long) (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

/* Runs the engine until it can do `want` (BR_SSL_SENDAPP or RECVAPP): 0 when
 * it can, 1 when `deadline` passed first, < 0 when it closed */
static int pump(NkTls* t, unsigned want, uint32_t deadline)
{
    br_ssl_engine_context* eng = &t->sc.eng;
    for (;;) {
        unsigned st = br_ssl_engine_current_state(eng);
        unsigned char* buf;
        size_t len;
        if (st & BR_SSL_CLOSED) {
            int err = br_ssl_engine_last_error(eng);
            return fail(t, err ? err : -1);
        }
        if (st & BR_SSL_SENDREC) {
            buf = br_ssl_engine_sendrec_buf(eng, &len);
            if (nk_tcp_send(t->sock, buf, (uint32_t) len) < 0) {
                return fail(t, -2);
            }
            br_ssl_engine_sendrec_ack(eng, len);
            continue;
        }
        if (st & want) {
            return 0;
        }
        if (st & BR_SSL_RECVREC) {
            int32_t left = (int32_t) (deadline - nk_time_ms()), n;
            if (left < 0) {
                left = 0; /* (still one look at what has arrived) */
            }
            buf = br_ssl_engine_recvrec_buf(eng, &len);
            n = nk_tcp_recv(t->sock, buf, (uint32_t) len, (uint32_t) left);
            if (n < 0) {
                return fail(t, -3);
            }
            if (n == 0) {
                return 1;
            }
            br_ssl_engine_recvrec_ack(eng, (size_t) n);
            continue;
        }
        /* waiting for the other side with nothing to read: give it time */
        if ((int32_t) (deadline - nk_time_ms()) <= 0) {
            return 1;
        }
        sleep_ms(1);
    }
}

int nk_tls_open(NkTls* t, const char* host, uint32_t addr, uint16_t port, uint32_t timeout_ms)
{
    uint8_t seed[32];
    uint32_t deadline = nk_time_ms() + timeout_ms;
    int res;
    t->sock = -1;
    t->failed = 0;
    t->last_error = 0;
    client_init(t);
    t->sock = nk_tcp_connect(addr, port);
    if (t->sock < 0) {
        return fail(t, t->sock);
    }
    nk_entropy_bytes(seed, sizeof(seed));
    br_ssl_engine_inject_entropy(&t->sc.eng, seed, sizeof(seed));
    memset(seed, 0, sizeof(seed));
    if (!br_ssl_client_reset(&t->sc, host, 0)) {
        res = fail(t, br_ssl_engine_last_error(&t->sc.eng));
        nk_tcp_close(t->sock);
        t->sock = -1;
        return res;
    }
    res = pump(t, BR_SSL_SENDAPP, deadline);
    if (res != 0) {
        if (res > 0) {
            fail(t, -4); /* timed out */
        }
        nk_tcp_close(t->sock);
        t->sock = -1;
        return -1;
    }
    return 0;
}

int nk_tls_write(NkTls* t, const void* data, uint32_t len)
{
    br_ssl_engine_context* eng = &t->sc.eng;
    const uint8_t* p = (const uint8_t*) data;
    if (t->sock < 0 || t->failed) {
        return -1;
    }
    while (len) {
        unsigned char* buf;
        size_t room;
        if (pump(t, BR_SSL_SENDAPP, nk_time_ms() + 10000) != 0) {
            return t->failed ? -1 : fail(t, -4);
        }
        buf = br_ssl_engine_sendapp_buf(eng, &room);
        if (room > len) {
            room = len;
        }
        memcpy(buf, p, room);
        br_ssl_engine_sendapp_ack(eng, room);
        p += room;
        len -= (uint32_t) room;
    }
    br_ssl_engine_flush(eng, 0);
    /* push the records out now (pump returns once they are sent and the
     * engine could take more) */
    return pump(t, BR_SSL_SENDAPP, nk_time_ms() + 10000) < 0 ? -1 : 0;
}

int nk_tls_read(NkTls* t, void* buf, uint32_t size, uint32_t timeout_ms)
{
    br_ssl_engine_context* eng = &t->sc.eng;
    unsigned char* app;
    size_t avail;
    int res;
    if (t->sock < 0 || t->failed) {
        return -1;
    }
    res = pump(t, BR_SSL_RECVAPP, nk_time_ms() + timeout_ms);
    if (res < 0) {
        return -1;
    }
    if (res > 0) {
        return 0;
    }
    app = br_ssl_engine_recvapp_buf(eng, &avail);
    if (avail > size) {
        avail = size;
    }
    memcpy(buf, app, avail);
    br_ssl_engine_recvapp_ack(eng, avail);
    return (int) avail;
}

void nk_tls_close(NkTls* t)
{
    if (t->sock < 0) {
        return;
    }
    if (!t->failed) {
        br_ssl_engine_close(&t->sc.eng);
        /* send the close_notify; the other side's answer is not awaited */
        unsigned st = br_ssl_engine_current_state(&t->sc.eng);
        if (st & BR_SSL_SENDREC) {
            size_t len;
            unsigned char* buf = br_ssl_engine_sendrec_buf(&t->sc.eng, &len);
            nk_tcp_send(t->sock, buf, (uint32_t) len);
            br_ssl_engine_sendrec_ack(&t->sc.eng, len);
        }
    }
    nk_tcp_close(t->sock);
    t->sock = -1;
}

const char* nk_tls_error_text(const NkTls* t)
{
    static char text[32];
    switch (t->last_error) {
    case 0:
        return "no error";
    case -1:
        return "closed";
    case -2:
        return "send failed";
    case -3:
        return "connection lost";
    case -4:
        return "timed out";
    case BR_ERR_X509_EXPIRED:
        return "certificate expired (check the Wii's clock)";
    case BR_ERR_X509_NOT_TRUSTED:
        return "certificate not trusted";
    case BR_ERR_X509_BAD_SERVER_NAME:
        return "certificate for another host";
    case BR_ERR_BAD_VERSION:
        return "server refused TLS 1.2";
    case BR_ERR_BAD_CIPHER_SUITE:
        return "no cipher suite in common";
    default:
        snprintf(text, sizeof(text), t->last_error < 0 ? "socket error %d" : "TLS error %d", t->last_error);
        return text;
    }
}
