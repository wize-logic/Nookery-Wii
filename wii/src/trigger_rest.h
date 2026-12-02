/* An analog trigger read from where it rests (pad.c's triggers_from_rest).
 *
 * The game takes any trigger above 0 (after PADClamp's 30) for L or R held,
 * and L or R held runs (contreaddata.c, m_player_lib.c): a trigger resting a
 * little above 0 runs the player all the time. A GameCube measures each
 * controller's rest when it is connected (its origin) and reads from there;
 * here the rest is learned:
 *  - the lowest value the trigger has shown (a trigger rests at its lowest);
 *  - and, since a first reading can be lower than the real rest (a Classic
 *    Controller plugged in during play reads 0 for its first frames, which
 *    left the rest at 0 and the player always running), a value the trigger
 *    has held still near for TRIGGER_REST_FRAMES reads, as long as it is low
 *    (under TRIGGER_REST_MAX: a trigger held partway down to run is further
 *    than that, or moves).
 * Header-only, without libogc, so the host can test it
 * (wii/tests/trigger_rest_test.c). */
#ifndef NK_TRIGGER_REST_H
#define NK_TRIGGER_REST_H

#include <stdint.h>

#define TRIGGER_REST_FRAMES 120 /* about 2 s of reads */
#define TRIGGER_REST_MAX 64     /* a quarter of the way down, of 255 */
#define TRIGGER_REST_JITTER 3   /* a still trigger's noise */

typedef struct TriggerRest {
    uint8_t seen;   /* a value since the controller came */
    uint8_t rest;
    uint8_t steady; /* the value it has stayed near... */
    uint16_t still; /* ...for this many reads */
} TriggerRest;

/* A controller's going: its next reading starts again */
static inline void trigger_rest_reset(TriggerRest* t)
{
    t->seen = 0;
}

/* The value as the game should see it, from this read's raw one */
static inline uint8_t trigger_rest_read(TriggerRest* t, uint8_t raw)
{
    if (!t->seen) {
        t->seen = 1;
        t->rest = raw;
        t->steady = raw;
        t->still = 0;
    } else {
        int d = (int) raw - (int) t->steady;
        if (d >= -TRIGGER_REST_JITTER && d <= TRIGGER_REST_JITTER) {
            if (t->still < 0xFFFF) {
                t->still++;
            }
        } else {
            t->steady = raw;
            t->still = 0;
        }
        if (raw < t->rest) {
            t->rest = raw;
        } else if (raw > t->rest && raw < TRIGGER_REST_MAX && t->still >= TRIGGER_REST_FRAMES) {
            t->rest = raw; /* held still, low: that is where it rests */
        }
    }
    /* (a trigger clicked all the way is 255 from the Classic Controller: kept, whatever the rest) */
    if (raw == 255) {
        return raw;
    }
    return raw > t->rest ? (uint8_t) (raw - t->rest) : 0;
}

#endif
