/* A TCP client connection, for one thread of its own (nk_tls.c, for the
 * launcher's Check for updates; after melee-wii's so_tcp). These are IOS
 * socket calls: the connect blocks that thread (up to IOS's own timeout),
 * sends block until IOS takes the bytes, and receiving polls IOS with no
 * timeout and sleeps in between, so no other thread is held up behind an
 * IOS call of this one.
 *
 * nk_socket.c makes every other IOS socket call on its I/O thread, because
 * several threads calling at once stall on Wi-Fi: the launcher only checks
 * for updates while that thread has no socket open (ui_update.c). */
#ifndef NK_TCP_H
#define NK_TCP_H

#include <stdint.h>

/* Returns the socket, or < 0. `addr` in host order (nk_resolve's). */
int32_t nk_tcp_connect(uint32_t addr, uint16_t port);
/* Sends everything; returns len, or < 0. */
int32_t nk_tcp_send(int32_t sock, const void* data, uint32_t len);
/* Waits up to `timeout_ms` for data; returns the bytes read (> 0), 0 when
 * none came in time, or < 0 when the connection is closed or failed. */
int32_t nk_tcp_recv(int32_t sock, void* buf, uint32_t size, uint32_t timeout_ms);
void nk_tcp_close(int32_t sock);

#endif
