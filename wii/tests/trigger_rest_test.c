/* The trigger rest (wii/src/trigger_rest.h), on the host:
 *   cc -std=c99 -Wall -I wii/src -o /tmp/trigger_rest_test wii/tests/trigger_rest_test.c && /tmp/trigger_rest_test
 * The game reads a trigger as held when it is above 30 after this (PADClamp), so each case checks that side of 30. */
#include <stdio.h>

#include "trigger_rest.h"

#define HELD 30 /* PADClamp's: above this, L or R held */

static int s_failed;

static void check(const char* what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    s_failed |= !ok;
}

/* `frames` reads of `raw`; the last value the game would see */
static int feed(TriggerRest* t, int raw, int frames)
{
    int v = 0;
    for (int i = 0; i < frames; i++) {
        v = trigger_rest_read(t, (uint8_t) raw);
    }
    return v;
}

int main(void)
{
    TriggerRest t;

    /* a GameCube controller resting at 40: from the first read on, not held */
    trigger_rest_reset(&t);
    check("a trigger resting above 0 is not held", feed(&t, 40, 10) <= HELD);
    check("pressed all the way, it is held", feed(&t, 220, 1) > HELD);
    check("let go, it is not held", feed(&t, 41, 1) <= HELD);

    /* the reported case: a Classic Controller plugged in during play reads 0 at first, then rests at raw 5 (41 of
     * 255) */
    trigger_rest_reset(&t);
    feed(&t, 0, 3);
    int first = feed(&t, 41, 1);
    check("(before: just after the first 0s, a rest of 41 reads as held)", first > HELD);
    check("held still at its rest for 2 s, it is no longer held", feed(&t, 41, TRIGGER_REST_FRAMES + 1) <= HELD);
    check("with the noise of a resting trigger, still not held", feed(&t, 43, 5) <= HELD && feed(&t, 39, 5) <= HELD);
    check("pressed after that, it is held", feed(&t, 200, 1) > HELD);

    /* holding a trigger down to run, for a long time: still held */
    trigger_rest_reset(&t);
    feed(&t, 10, 5);
    check("held halfway down for 10 s, still held", feed(&t, 140, 600) > HELD);
    check("held a little past a quarter for 10 s, still held", feed(&t, 70, 600) > HELD);

    /* a Classic Controller's full click is 255 whatever the rest */
    trigger_rest_reset(&t);
    feed(&t, 50, 200);
    check("a full click reads 255", feed(&t, 255, 1) == 255);

    /* unplugged and plugged in again: learned afresh */
    trigger_rest_reset(&t);
    check("after a reset, the first read is the rest", feed(&t, 60, 1) == 0);

    puts(s_failed ? "trigger_rest_test: FAILED" : "trigger_rest_test: all passed");
    return s_failed;
}
