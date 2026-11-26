/* A TLS 1.2 client stream (BearSSL, wii/lib/bearssl) over nk_tcp, for the
 * launcher's Check for updates (after melee-wii's so_tls). For one thread at
 * a time, which it may block.
 *
 * Certificates are checked against nk_tls_ta.c's roots and the host name;
 * their dates against the Wii's clock, or, when that is unset or older,
 * against NK_TLS_BUILD_TIME: a Wii whose clock was never set still connects,
 * and a certificate that expired before then is refused.
 *
 * Suites: ECDHE with ECDSA or RSA certificates, AES-GCM or ChaCha20-Poly1305
 * (what GitHub and Let's Encrypt's hosts offer). */
#ifndef NK_TLS_H
#define NK_TLS_H

#include <stdint.h>

#include "bearssl.h"

#define NK_TLS_OBUF 1024 /* the most sent in one record */

typedef struct {
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    int32_t sock;
    int failed;
    int last_error; /* BearSSL's error code, or the socket's (< 0) */
    uint8_t ibuf[BR_SSL_BUFSIZE_INPUT];
    uint8_t obuf[NK_TLS_OBUF + 85];
} NkTls;

extern const br_x509_trust_anchor nk_tls_anchors[];
extern const unsigned nk_tls_anchor_count;

/* Connects to addr:port (host order) and completes the handshake for `host`.
 * Returns 0, or < 0 (t->last_error says why). */
int nk_tls_open(NkTls* t, const char* host, uint32_t addr, uint16_t port, uint32_t timeout_ms);
/* Sends everything; returns 0 or < 0 */
int nk_tls_write(NkTls* t, const void* data, uint32_t len);
/* Returns the bytes read (> 0), 0 when none came within `timeout_ms`, or < 0
 * when the stream closed or failed */
int nk_tls_read(NkTls* t, void* buf, uint32_t size, uint32_t timeout_ms);
/* Sends TLS's close and closes the socket */
void nk_tls_close(NkTls* t);

/* A short text for t->last_error */
const char* nk_tls_error_text(const NkTls* t);

#endif
