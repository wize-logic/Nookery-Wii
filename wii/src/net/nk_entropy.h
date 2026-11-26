/* Unpredictable bytes, for the TLS client's seed (nk_tls.c; after melee-wii's
 * so_entropy).
 *
 * The Wii has no random source the PowerPC can read, so the pool is fed
 * timings the CPU cannot repeat: the timebase (40.5 MHz) at network calls and
 * arrivals, and the console's identity and the clock at the start. They go
 * into BearSSL's HMAC-DRBG (SHA-256), reseeded from the samples as they come.
 * nk_random() (nk_socket.h) is a plain xorshift: never for these. */
#ifndef NK_ENTROPY_H
#define NK_ENTROPY_H

#include <stdint.h>

/* Seeds the pool (idempotent; any thread) */
void nk_entropy_init(void);

/* Mixes in a sample (any thread: it only writes to a ring, losing a sample at
 * worst) */
void nk_entropy_add_u32(uint32_t sample);

/* Fills `out` (any thread but an interrupt handler) */
void nk_entropy_bytes(void* out, uint32_t len);

#endif
