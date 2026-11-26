/* HTTPS GET over nk_tls, for the launcher's Check for updates (GitHub's API
 * and its release downloads; melee-wii's so_https): redirects followed,
 * chunked or sized bodies, the body in memory. Blocks the calling thread. */
#ifndef NK_HTTPS_H
#define NK_HTTPS_H

#include <stdint.h>

/* Called as the body comes in (total 0 when the server gave no length) */
typedef void (*NkHttpsProgress)(uint32_t done, uint32_t total, void* ctx);

/* GETs `url` (https://host/path) with `accept` as its Accept header. Returns
 * 0 with *body (malloc'd, a NUL after its *len bytes; free it), or < 0 with
 * `error` set. A body over `max` bytes is refused. */
int nk_https_get(const char* url, const char* accept, const char* user_agent, uint32_t max, uint8_t** body,
                 uint32_t* len, NkHttpsProgress progress, void* ctx, char* error, int error_size);

#endif
