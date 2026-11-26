/* nk_tcp.h on libogc's IOS sockets (after melee-wii's so_tcp_ogc.c) */

#include "nk_tcp.h"

#include <gccore.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <string.h>
#include <time.h>

#include "nk_entropy.h"
#include "nk_socket.h"

#define POLL_SLEEP_MS 5
/* IOS's poll flags (Dolphin's WII_Socket.h: RDNORM, ERR, HUP) */
#define IOS_POLLIN 0x0001
#define IOS_POLLERR 0x0020
#define IOS_POLLHUP 0x0040
/* The length of an IPv4 address as IOS takes it (nk_socket.c) */
#define IOS_SOCKADDR_LEN 8

int32_t nk_tcp_connect(uint32_t addr, uint16_t port)
{
    struct sockaddr_in to;
    int32_t s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP), res;
    uint64_t start = gettime();
    int one = 1;
    if (s < 0) {
        return s;
    }
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_len = IOS_SOCKADDR_LEN;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(addr);
    res = net_connect(s, (struct sockaddr*) &to, IOS_SOCKADDR_LEN);
    nk_entropy_add_u32((uint32_t) (gettime() - start));
    if (res < 0) {
        net_close(s);
        return res;
    }
    net_setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return s;
}

int32_t nk_tcp_send(int32_t sock, const void* data, uint32_t len)
{
    const uint8_t* p = (const uint8_t*) data;
    uint32_t sent = 0;
    while (sent < len) {
        uint64_t start = gettime();
        int32_t res = net_send(sock, p + sent, len - sent, 0);
        nk_entropy_add_u32((uint32_t) (gettime() - start));
        if (res <= 0) {
            return res < 0 ? res : -1;
        }
        sent += (uint32_t) res;
    }
    return (int32_t) len;
}

int32_t nk_tcp_recv(int32_t sock, void* buf, uint32_t size, uint32_t timeout_ms)
{
    uint32_t start = nk_time_ms();
    for (;;) {
        struct pollsd pd;
        int32_t res;
        pd.socket = sock;
        pd.events = IOS_POLLIN;
        pd.revents = 0;
        res = net_poll(&pd, 1, 0);
        if (res < 0) {
            return res;
        }
        if (res > 0 && (pd.revents & (IOS_POLLIN | IOS_POLLHUP | IOS_POLLERR))) {
            res = net_recv(sock, buf, size, 0);
            nk_entropy_add_u32((uint32_t) gettime());
            return res > 0 ? res : -1; /* 0: the other side closed */
        }
        if (nk_time_ms() - start >= timeout_ms) {
            return 0;
        }
        struct timespec ts = {0, POLL_SLEEP_MS * 1000000L};
        nanosleep(&ts, NULL);
    }
}

void nk_tcp_close(int32_t sock)
{
    if (sock >= 0) {
        net_close(sock);
    }
}
