/* The launcher's Check for updates (after melee-wii's launcher/update.c): a
 * newer release of Nookery for the Wii from its GitHub releases, checked on a
 * thread of its own when the main menu's Check for updates is chosen, and
 * installed there and then when there is one (wii/src/launcher/ui_update.c). */
#ifndef NK_UPDATE_H
#define NK_UPDATE_H

enum { NK_UPDATE_IDLE, NK_UPDATE_CHECKING, NK_UPDATE_NONE, NK_UPDATE_AVAILABLE, NK_UPDATE_FAILED };

/* Brings the network up (nk_socket_init) and asks GitHub for the latest
 * release, on a thread of its own. Again after NK_UPDATE_NONE or
 * NK_UPDATE_FAILED; nothing while a check runs or once a release is found. */
void nk_update_check_start(void);
int nk_update_state(void);
/* NK_UPDATE_AVAILABLE: its version ("0.2.0"); NK_UPDATE_FAILED: why */
const char* nk_update_version(void);
const char* nk_update_error(void);
/* Waits up to `ms` for a check still running: before the game or Online
 * starts, whose socket's thread must be the only one calling IOS (nk_tcp.h) */
void nk_update_wait(int ms);

/* Downloads the release, checks it (its SHA-256 and each file's CRC-32), and
 * writes its files over sd:/apps/nookery (the player's settings, saves and
 * lobby_servers.txt are kept). Returns 0, or < 0 with `error` set. */
int nk_update_install(void (*progress)(const char* what, int done, int total), char* error, int error_size);

#endif
