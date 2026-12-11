/* The Ethernet transport: the Teensy 4.1's ENET (RMII) and DP83825 PHY
 * carrying MAVLink over UDP for the composition root (transport.h,
 * ADR-0008). One socket per family, both bound to the bench port, and a
 * peer learned from whichever sender last spoke on that family — the
 * point-to-point answer-the-speaker wire the Bench Client's udp: form
 * gives. The static addresses are Kconfig values applied at open through
 * the net_if runtime API: the IPv6 has no devicetree property, the
 * NET_CONFIG strings are sample-grade, and SLAAC and DHCPv6 go unused
 * (issue #77).
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <string.h>

#include <mavlink_types.h>

#include "transport.h"

#if !IS_ENABLED(CONFIG_NET_SOCKETS)
#error "the Ethernet transport needs the Zephyr sockets API: build the variant with boards/teensy41_eth.conf (make teensy41-eth)"
#endif

LOG_MODULE_REGISTER(transport_eth, CONFIG_LOG_DEFAULT_LEVEL);

#define PGM_ETH_IPV4 0
#define PGM_ETH_IPV6 1
#define PGM_ETH_FAMILIES 2

static struct net_if *iface;

/* peer[] is the last sender on that family, with peer_len 0 until one has
 * spoken; a family whose socket did not open stays -1 and carries nothing. */
static int sock[PGM_ETH_FAMILIES] = { -1, -1 };
static struct sockaddr_storage peer[PGM_ETH_FAMILIES];
static socklen_t peer_len[PGM_ETH_FAMILIES];

/* The datagram received that the application has not read out yet — the
 * same one-pending-block shape the serial transport keeps. Sized for the
 * longest MAVLink frame, not a serial block: the datagram socket discards
 * what does not fit, and a profile request with 64-byte input is already
 * 127 B on the wire. */
static struct {
    size_t len;
    uint8_t data[MAVLINK_MAX_PACKET_LEN];
} pending;

static int open_bound(int family)
{
    struct sockaddr_storage addr = { 0 };
    socklen_t len;
    int one = 1;
    int fd;

    fd = zsock_socket(family, SOCK_DGRAM, 0);
    if (fd < 0) {
        LOG_ERR("no IPv%d socket for the bench link", family == AF_INET ? 4 : 6);
        return -1;
    }

    if (family == AF_INET6) {
        zsock_setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
    }

    if (family == AF_INET) {
        struct sockaddr_in *a = (struct sockaddr_in *)&addr;

        a->sin_family = AF_INET;
        a->sin_port = htons(CONFIG_PGM_ETH_UDP_PORT);
        len = sizeof(*a);
    } else {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&addr;

        a->sin6_family = AF_INET6;
        a->sin6_port = htons(CONFIG_PGM_ETH_UDP_PORT);
        len = sizeof(*a);
    }

    if (zsock_bind(fd, (struct sockaddr *)&addr, len) < 0) {
        LOG_ERR("cannot bind UDP port %u", CONFIG_PGM_ETH_UDP_PORT);
        zsock_close(fd);
        return -1;
    }

    return fd;
}

void transport_open(void)
{
    struct in_addr v4;
    struct in6_addr v6;

    do {
        iface = net_if_get_default();
        if (iface != NULL && device_is_ready(net_if_get_device(iface))) {
            break;
        }
        k_sleep(K_MSEC(100));
    } while (1);

    /* Static provisioning through the runtime API (issue #77). Neighbor
     * Discovery rides the solicited-node multicast group: adding an
     * address joins that group, the Ethernet L2 hands every joined group
     * to the driver, and the driver sets that group's CRC hash bit — so
     * ND survives the nxp_enet driver's default multicast hash filter
     * (CONFIG_ETH_NXP_ENET_MULTICAST_FILTER); see boards/teensy41_eth.conf
     * for the escape hatch. */
    if (net_addr_pton(AF_INET, CONFIG_PGM_ETH_IPV4_ADDR, &v4) == 0) {
        net_if_ipv4_addr_add(iface, &v4, NET_ADDR_MANUAL, 0);
    } else {
        LOG_ERR("bad CONFIG_PGM_ETH_IPV4_ADDR");
    }

    if (net_addr_pton(AF_INET6, CONFIG_PGM_ETH_IPV6_ADDR, &v6) == 0) {
        net_if_ipv6_addr_add(iface, &v6, NET_ADDR_MANUAL, 0);
    } else {
        LOG_ERR("bad CONFIG_PGM_ETH_IPV6_ADDR");
    }

    sock[PGM_ETH_IPV4] = open_bound(AF_INET);
    sock[PGM_ETH_IPV6] = open_bound(AF_INET6);
}

void transport_poll(int32_t timeout_ms)
{
    struct zsock_pollfd fds[PGM_ETH_FAMILIES];
    int fam_of[PGM_ETH_FAMILIES];
    int nfds = 0;

    if (pending.len > 0) {
        return;
    }

    for (int f = 0; f < PGM_ETH_FAMILIES; f++) {
        if (sock[f] >= 0) {
            fds[nfds] = (struct zsock_pollfd){ .fd = sock[f], .events = ZSOCK_POLLIN };
            fam_of[nfds] = f;
            nfds++;
        }
    }

    if (nfds == 0) {
        /* transport_open has not finished: the tick still has to burn its
         * timeout, or this thread spins until the sockets exist. */
        k_sleep(K_MSEC(MAX(timeout_ms, 0)));
        return;
    }

    if (zsock_poll(fds, nfds, timeout_ms) <= 0) {
        return;
    }

    for (int i = 0; i < nfds; i++) {
        int f = fam_of[i];
        ssize_t n;

        if (!(fds[i].revents & ZSOCK_POLLIN)) {
            continue;
        }

        peer_len[f] = sizeof(peer[f]);
        n = zsock_recvfrom(sock[f], pending.data, sizeof(pending.data), 0,
                           (struct sockaddr *)&peer[f], &peer_len[f]);
        if (n > 0) {
            pending.len = n;
            /* The other family and the next datagram wait for the next
             * tick, as one queued block per poll is the seam's shape. */
            return;
        }
        peer_len[f] = 0;
    }
}

size_t transport_read(uint8_t *buf, size_t len)
{
    size_t n = MIN(len, pending.len);

    if (n == 0) {
        return 0;
    }

    memcpy(buf, pending.data, n);
    pending.len = 0;
    return n;
}

/* Bytes go to whoever last spoke on each family — a family the Client
 * dialled, and nothing before the Client has spoken, the same drop rather
 * than backlog the CDC-ACM open applies (issue #38). The startup
 * announcement lands nowhere for that reason; the arriving Client pulls
 * the catalogue itself. */
void transport_write(const uint8_t *buf, size_t len)
{
    for (int f = 0; f < PGM_ETH_FAMILIES; f++) {
        if (sock[f] >= 0 && peer_len[f] > 0) {
            zsock_sendto(sock[f], buf, len, 0,
                         (const struct sockaddr *)&peer[f], peer_len[f]);
        }
    }
}

/* The PHY carrier and nothing else (ADR-0008): the DP83825's link callback
 * drives the interface's carrier state, which the stack records as the
 * LOWER_UP flag while the PHY reports link. A missing iface before
 * transport_open is honestly no carrier. */
bool transport_link_present(void)
{
    return net_if_is_carrier_ok(iface);
}
