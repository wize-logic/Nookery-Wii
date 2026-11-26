/* The main menu's Check for updates (after melee-wii's launcher/ui.c): asks
 * GitHub for the latest release (wii/src/net/nk_update.c), shows "Checking
 * for updates" with moving dots until it answers, B, or 30 s, and then one of
 * "Up to date", "Could not check for updates" (with the reason), or, for a
 * newer release, its install there and then, "Updated" and the exit.
 *
 * The check's thread runs below this one, so it has the CPU only while this
 * one waits for a frame: the screen is drawn again only when it changes (the
 * dots every 400 ms), with gfx_wait_frame between, since each frame drawn
 * converts the whole canvas for the TV on the CPU. B goes back to the menu at
 * once and leaves the check running: choosing it again waits on it. */

#include "ui.h"

#include <stdio.h>
#include <string.h>

void nk_wii_exit(void);

#ifdef NOOKERY_WII_NET

#include <gccore.h>
#include <ogc/lwp_watchdog.h>

#include "nk_update.h"

/* How long the screen waits for GitHub's answer (B gives up sooner) */
#define UPDATE_WAIT_MS 30000

static unsigned now_ms(void)
{
    return (unsigned) ticks_to_millisecs(gettime());
}

/* The title, in the large font when it fits the panel */
static void title_line(int cx, int y, unsigned int rgb, const char* text)
{
    const Font* f = gfx_text_width(&font_title, text) <= 520 ? &font_title : &font_body_bold;
    gfx_text_centered(f, cx, y, rgb, text);
}

static void update_screen(const char* title, unsigned int color, const char* line, const char* hint, int done,
                          int total)
{
    int x = ui_left(), cx = x + 320;
    ui_background("Check for updates");
    gfx_round_rect(x + 40, 120, 560, 300, 12, UI_PANEL, 220);
    title_line(cx, 160, color, title);
    if (line != NULL) {
        ui_wrapped(&font_body, x + 70, 230, 500, UI_WHITE, line);
    }
    if (total > 0) {
        int w = 472, bx = cx - w / 2, fill = done > 0 ? w * done / total : 0;
        gfx_round_rect(bx, 320, w, 20, 10, UI_DARK, 255);
        if (fill > 0) {
            gfx_round_rect(bx, 320, fill < 20 ? 20 : fill, 20, 10, UI_LEAF, 255);
        }
    }
    ui_footer(hint != NULL ? hint : "");
    gfx_present();
}

static void update_progress(const char* what, int done, int total)
{
    char title[48];
    snprintf(title, sizeof(title), "Updating to %s", nk_update_version());
    update_screen(title, UI_WHITE, what, "Please wait, and don't take the SD card out", done, total > 0 ? total : 1);
}

/* An outcome, until A, B or START: drawn once, then the frames only waited for
 * (a check still running keeps the CPU) */
static void update_outcome(const char* title, unsigned int color, const char* line, const char* hint)
{
    update_screen(title, color, line, hint, 0, 0);
    for (;;) {
        unsigned int in = input_poll();
        if (in & (IN_A | IN_B | IN_START)) {
            return;
        }
        gfx_wait_frame();
    }
}

void ui_check_for_updates(void)
{
    static const char* const dots[3] = {".", "..", "..."};
    unsigned start = now_ms();
    int drawn = -1;
    nk_update_check_start();
    for (;;) {
        unsigned elapsed = now_ms() - start;
        int state = nk_update_state();
        int step = (int) (elapsed / 400) % 3;
        unsigned int in = input_poll();
        if (state == NK_UPDATE_AVAILABLE) {
            break;
        }
        if (state == NK_UPDATE_NONE) {
            update_outcome("Up to date", UI_LEAF, "You have the newest version, " NK_VERSION ".", "A: OK");
            return;
        }
        if (state == NK_UPDATE_FAILED || elapsed >= UPDATE_WAIT_MS) {
            update_outcome("Could not check for updates", UI_RED,
                           state == NK_UPDATE_FAILED ? nk_update_error() : "GitHub did not answer in time.", "A: OK");
            return;
        }
        if (in & IN_B) {
            return; /* (the check goes on; choosing it again waits on it) */
        }
        if (step == drawn) {
            gfx_wait_frame();
            continue;
        }
        drawn = step;
        {
            /* placed as with "...", so the words stay put as the dots change */
            const char* title = "Checking for updates";
            int x = ui_left() + 320 - (gfx_text_width(&font_title, title) + gfx_text_width(&font_title, "...")) / 2;
            ui_background("Check for updates");
            gfx_round_rect(ui_left() + 40, 120, 560, 300, 12, UI_PANEL, 220);
            x += gfx_text(&font_title, x, 160, UI_WHITE, title);
            gfx_text(&font_title, x, 160, UI_WHITE, dots[step]);
            gfx_text_centered(&font_body, ui_left() + 320, 230, UI_GREY, "Asking GitHub for the latest release");
            ui_footer("B: Back (the check goes on)");
            gfx_present();
        }
    }
    {
        char error[128];
        if (nk_update_install(update_progress, error, sizeof(error)) < 0) {
            update_outcome("The update failed", UI_RED, error, "A: OK");
            return;
        }
        update_outcome("Updated", UI_LEAF, "Start Nookery again from the Homebrew Channel.", "A: Exit");
        gfx_shutdown();
        nk_wii_exit();
    }
}

#else

void ui_check_for_updates(void)
{
    ui_message("Check for updates", "This build has no network code (NOOKERY_WII_NET is off).", "A: OK");
}

#endif
