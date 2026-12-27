// DM_LAN_TUNNELS (fork_net_tunnels.h): which VPN peers lan mode takes for on-link, on a made-up interface list
#define _DEFAULT_SOURCE
#include "../fork_net_tunnels.h"
static int g_failed;
#define CHECK(c, what) do { if (!(c)) { g_failed = 1; fprintf(stderr, "[RED] %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)

static struct sockaddr_in g_address[4];
static struct ifaddrs g_list[4];
static struct ifaddrs *interface(int i, const char *name, const char *address, unsigned flags) {
    g_address[i] = (struct sockaddr_in){.sin_family = AF_INET};
    inet_pton(AF_INET, address, &g_address[i].sin_addr);
    g_list[i] = (struct ifaddrs){.ifa_next = i ? &g_list[i - 1] : NULL, .ifa_name = (char *)name, .ifa_flags = flags | IFF_UP | IFF_RUNNING, .ifa_addr = (struct sockaddr *)&g_address[i]};
    return &g_list[i];
}
static uint32_t ip(const char *text) { struct in_addr a; return inet_pton(AF_INET, text, &a) == 1 ? ntohl(a.s_addr) : 0; }
unsigned if_nametoindex(const char *name) { return !strncmp(name, "utun", 4) ? 20u + (unsigned)atoi(name + 4) : 3u; }

int main(void) {
    net_range r[NET_TUNNELS]; net_tunnel t[NET_TUNNELS];
    CHECK(net_tunnel_ranges(NULL, r) == 0 && net_tunnel_ranges("", r) == 0, "no list, no tunnels");
    CHECK(net_tunnel_ranges("0.0.0.0/0,8.0.0.0/8,100.0.0.0/8,10.0.0.0/7,172.16.0.0/11,100.64.0.0,100.64.0.0/33,100.64.0.0/10x,x,fd7a::/48", r) == 0,
          "public, too wide and broken ranges are left out");
    CHECK(net_tunnel_ranges("10.1.2.3/24, 192.168.0.0/16;172.16.0.0/12", r) == 3 && r[0].base == ip("10.1.2.0"), "private ranges are taken, with their host bits cleared");
    int n = net_tunnel_ranges("100.64.0.0/10,10.8.0.0/24", r);
    CHECK(n == 2, "two ranges");

    interface(0, "en0", "192.168.1.5", IFF_BROADCAST);
    interface(1, "pdp_ip0", "100.70.0.9", IFF_POINTOPOINT);
    int up = net_tunnels_up(&g_list[1], r, n, t);
    CHECK(up == 0, "a carrier's shared address on the cellular interface is no tunnel");
    interface(2, "utun4", "100.101.102.103", IFF_POINTOPOINT);
    up = net_tunnels_up(interface(3, "utun5", "10.8.0.2", IFF_POINTOPOINT), r, n, t);
    CHECK(up == 2, "both tunnels are found");
    CHECK(net_tunnel_for(t, up, ip("100.90.1.1")) == 24 && net_tunnel_for(t, up, ip("10.8.0.7")) == 25, "each peer goes through its own tunnel");
    CHECK(!net_tunnel_for(t, up, ip("100.101.102.103")), "this device's own address is no peer");
    CHECK(!net_tunnel_for(t, up, ip("10.8.1.7")) && !net_tunnel_for(t, up, ip("192.168.1.9")) && !net_tunnel_for(t, up, ip("8.8.8.8")), "addresses outside the ranges stay out");
    g_list[2].ifa_flags &= ~(unsigned)IFF_RUNNING;
    CHECK(net_tunnels_up(&g_list[2], r, n, t) == 0, "a tunnel that is down is not used");
    if (!g_failed) printf("t_net_tunnels: ok\n");
    return g_failed;
}
