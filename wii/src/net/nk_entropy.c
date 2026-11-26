/* The entropy pool and its generator (see nk_entropy.h; after melee-wii's
 * so_entropy.c and so_platform_ogc.c's seed) */

#include "nk_entropy.h"

#include <gccore.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <string.h>
#include <time.h>

#include "bearssl.h"

#define RING 256          /* samples waiting for the pool */
#define RESEED_BYTES 4096 /* bytes drawn between reseeds */

static volatile uint32_t s_ring[RING];
static volatile uint32_t s_ring_head;
static uint32_t s_ring_tail;

static br_hmac_drbg_context s_drbg;
static mutex_t s_lock = LWP_MUTEX_NULL;
static volatile int s_ready;
static uint32_t s_drawn;

void nk_entropy_add_u32(uint32_t sample)
{
    uint32_t h = s_ring_head;
    /* the timebase's low bits move fastest: keep them with the sample */
    s_ring[h % RING] = sample ^ ((uint32_t) gettime() << 7);
    s_ring_head = h + 1;
}

/* Folds the waiting samples into the generator (the lock is held) */
static void reseed(void)
{
    uint32_t buf[RING + 2];
    uint32_t n = 0, head = s_ring_head;
    uint64_t tb;
    while (s_ring_tail != head && n < RING) {
        buf[n++] = s_ring[s_ring_tail % RING];
        s_ring_tail++;
    }
    tb = gettime();
    buf[n++] = (uint32_t) (tb >> 32);
    buf[n++] = (uint32_t) tb;
    br_hmac_drbg_update(&s_drbg, buf, n * 4);
    s_drawn = 0;
}

/* What this console starts from: its identity, its network address, the
 * clock and the timebase */
static void platform_seed(uint8_t* out, uint32_t len)
{
    uint32_t words[16];
    uint32_t id = 0;
    uint8_t mac[6] = {0};
    uint64_t tb = gettime();
    memset(words, 0, sizeof(words));
    ES_GetDeviceID(&id);
    net_get_mac_address(mac);
    words[0] = id;
    words[1] = ((uint32_t) mac[0] << 24) | ((uint32_t) mac[1] << 16) | ((uint32_t) mac[2] << 8) | mac[3];
    words[2] = ((uint32_t) mac[4] << 8) | mac[5];
    words[3] = (uint32_t) time(NULL);
    words[4] = (uint32_t) (tb >> 32);
    words[5] = (uint32_t) tb;
    words[6] = (uint32_t) (uintptr_t) &tb; /* (the stack the thread got) */
    for (uint32_t i = 0; i < len; i++) {
        out[i] = ((const uint8_t*) words)[i % sizeof(words)] ^ (uint8_t) (gettime() >> (i & 7));
    }
}

void nk_entropy_init(void)
{
    uint8_t seed[64];
    uint32_t level;
    if (s_ready) {
        return;
    }
    level = IRQ_Disable();
    if (s_lock == LWP_MUTEX_NULL) {
        LWP_MutexInit(&s_lock, false);
    }
    IRQ_Restore(level);
    LWP_MutexLock(s_lock);
    if (!s_ready) {
        /* the console's identity and the time, then the timing of a few
         * timebase reads (cache and bus jitter) */
        platform_seed(seed, sizeof(seed));
        br_hmac_drbg_init(&s_drbg, &br_sha256_vtable, seed, sizeof(seed));
        for (uint32_t i = 0; i < 64; i++) {
            uint64_t a = gettime(), b;
            volatile uint32_t spin = 0;
            while (spin < 50 + (i & 7)) {
                spin++;
            }
            b = gettime();
            nk_entropy_add_u32((uint32_t) (b - a) ^ (uint32_t) a);
        }
        reseed();
        memset(seed, 0, sizeof(seed));
        s_ready = 1;
    }
    LWP_MutexUnlock(s_lock);
}

void nk_entropy_bytes(void* out, uint32_t len)
{
    uint64_t tb;
    nk_entropy_init();
    LWP_MutexLock(s_lock);
    if (s_drawn >= RESEED_BYTES || s_ring_head - s_ring_tail >= RING / 4) {
        reseed();
    }
    /* each draw also takes the time it is made */
    tb = gettime();
    br_hmac_drbg_update(&s_drbg, &tb, sizeof(tb));
    br_hmac_drbg_generate(&s_drbg, out, len);
    s_drawn += len;
    LWP_MutexUnlock(s_lock);
}
