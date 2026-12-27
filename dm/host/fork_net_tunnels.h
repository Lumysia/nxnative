// VPN tunnels that count as LAN under DM_NETWORK=lan (hle_net_backend.c includes it once).
// lan mode leaves tunnels out, because they can lead anywhere, and a tunnel's own address is usually a /32, so no peer is ever in its subnet. DM_LAN_TUNNELS names the ranges
// a player's own VPN uses ("100.64.0.0/10" for Tailscale, comma separated): a peer in a listed range is on-link through the tunnel that has an address in the same range. Only
// ranges inside the private blocks (RFC 1918) and the shared one (RFC 6598) are taken, so a game still cannot reach the internet. Broadcast and nifm leave tunnels out as before.
#pragma once
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NET_TUNNELS = 8 };
typedef struct { uint32_t base, mask; } net_range;                    // host byte order
typedef struct { net_range range; uint32_t own; unsigned index; } net_tunnel;

static int net_range_private(net_range r) {
    static const net_range blocks[] = {{0x0a000000u, 0xff000000u}, {0xac100000u, 0xfff00000u}, {0xc0a80000u, 0xffff0000u}, {0x64400000u, 0xffc00000u}};
    for (size_t i = 0; i < sizeof blocks / sizeof *blocks; i++)
        if ((r.base & blocks[i].mask) == blocks[i].base && (r.mask & blocks[i].mask) == blocks[i].mask) return 1;
    return 0;
}
// Reads "a.b.c.d/n[,...]" into out; an entry that is no private range is reported and left out
static int net_tunnel_ranges(const char *text, net_range out[NET_TUNNELS]) {
    int n = 0;
    while (text && *text) {
        size_t len = strcspn(text, ", ;");
        char item[32], dots[32], extra; unsigned bits; struct in_addr a;
        if (len) {
            snprintf(item, sizeof item, "%.*s", (int)len, text);
            net_range r = {0, 0};
            if (len < sizeof item && sscanf(item, "%31[0-9.]/%2u%c", dots, &bits, &extra) == 2 && bits >= 1 && bits <= 32 && inet_pton(AF_INET, dots, &a) == 1) {
                r.mask = 0xffffffffu << (32 - bits);
                r.base = ntohl(a.s_addr) & r.mask;
            }
            if (r.mask && net_range_private(r) && n < NET_TUNNELS) out[n++] = r;
            else fprintf(stderr, "[RED] DM_LAN_TUNNELS: %s left out (a private range such as 100.64.0.0/10, at most %d)\n", item, NET_TUNNELS);
        }
        text += len;
        if (*text) text++;
    }
    return n;
}
// The tunnels that are up and have an address in a listed range. Cellular interfaces are point-to-point too, and carriers use 100.64.0.0/10: only utun counts.
static int net_tunnels_up(const struct ifaddrs *list, const net_range *ranges, int n, net_tunnel out[NET_TUNNELS]) {
    int found = 0;
    for (const struct ifaddrs *p = list; p; p = p->ifa_next) {
        unsigned need = IFF_UP | IFF_RUNNING | IFF_POINTOPOINT;
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || (p->ifa_flags & need) != need || !p->ifa_name || strncmp(p->ifa_name, "utun", 4)) continue;
        uint32_t own = ntohl(((const struct sockaddr_in *)(const void *)p->ifa_addr)->sin_addr.s_addr);
        for (int i = 0; i < n && found < NET_TUNNELS; i++) {
            if ((own & ranges[i].mask) != ranges[i].base) continue;
            unsigned index = if_nametoindex(p->ifa_name);
            if (index) out[found++] = (net_tunnel){ranges[i], own, index};
        }
    }
    return found;
}
// The interface of the tunnel that leads to addr (host byte order), the narrowest range first; 0 for none and for this device's own address
static unsigned net_tunnel_for(const net_tunnel *t, int n, uint32_t addr) {
    const net_tunnel *best = NULL;
    for (int i = 0; i < n; i++) {
        if (t[i].own == addr) return 0;
        if ((addr & t[i].range.mask) == t[i].range.base && (!best || t[i].range.mask > best->range.mask)) best = &t[i];
    }
    return best ? best->index : 0;
}
// For any packet on any thread: the interfaces are walked at most once a second
static unsigned net_tunnel_interface(uint32_t network_order_addr) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static net_range ranges[NET_TUNNELS]; static net_tunnel up[NET_TUNNELS];
    static int read, nranges, nup; static time_t at;
    pthread_mutex_lock(&lock);
    if (!read) { read = 1; nranges = net_tunnel_ranges(getenv("DM_LAN_TUNNELS"), ranges); }
    if (nranges) {
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        if (!at || now.tv_sec != at) {
            struct ifaddrs *list = NULL;
            nup = 0;
            if (!getifaddrs(&list)) { nup = net_tunnels_up(list, ranges, nranges, up); freeifaddrs(list); }
            at = now.tv_sec;
        }
    }
    unsigned index = net_tunnel_for(up, nup, ntohl(network_order_addr));
    pthread_mutex_unlock(&lock);
    return index;
}
