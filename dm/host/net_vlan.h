#pragma once
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

enum {
    DM_VLAN_HEADER = 12,
    DM_VLAN_DATA = 0,
    DM_VLAN_CONNECT = 1,
    DM_VLAN_HELLO = 2,     // local_port = the inbox's. With DM_VLAN_PORTS=1 the ports the game has open follow, all of them each time, DM_VLAN_PORT bytes each: 6 (TCP, listening) or 17 (UDP, bound), then the port
    DM_VLAN_LOG = 3,
    DM_VLAN_NETWORK = 4,   // the game's network from now on: address = its own on the room's network (0: none), port = the bridge's, local_port = the prefix length
    DM_VLAN_LOG_MAX = 400,
    DM_VLAN_PORT = 3,
    DM_VLAN_PORTS_MAX = 1024,
};

#ifdef DM_VLAN_IMPL
#define DM_VLAN_FN(ret, name, args, body) ret name args;
#else
#define DM_VLAN_FN(ret, name, args, body) __attribute__((weak)) ret name args body
#endif

DM_VLAN_FN(int, dm_vlan_config, (uint32_t *address, uint32_t *mask), { (void)address; (void)mask; return -1; })
DM_VLAN_FN(int, dm_vlan_member, (uint32_t address), { (void)address; return 0; })
DM_VLAN_FN(int, dm_vlan_broadcast, (uint32_t address), { (void)address; return 0; })
DM_VLAN_FN(uint16_t, dm_vlan_relay_port, (void), { return 0; })
DM_VLAN_FN(ssize_t, dm_vlan_sendto, (int fd, const void *buf, size_t len, int flags, uint32_t address, uint16_t port),
           { (void)fd; (void)buf; (void)len; (void)flags; (void)address; (void)port; return -1; })
DM_VLAN_FN(ssize_t, dm_vlan_recvfrom, (int fd, void *buf, size_t len, int flags, uint32_t *address, uint16_t *port),
           { (void)fd; (void)buf; (void)len; (void)flags; (void)address; (void)port; return -1; })
DM_VLAN_FN(int, dm_vlan_connect, (int fd, uint32_t address, uint16_t port), { (void)fd; (void)address; (void)port; return -1; })
DM_VLAN_FN(int, dm_vlan_accepted, (int fd, uint32_t *address, uint16_t *port), { (void)fd; (void)address; (void)port; return -1; })
DM_VLAN_FN(int, dm_vlan_bind, (int fd, uint16_t port), { (void)fd; (void)port; return -1; })
// A socket the game bound (UDP) or listens on (TCP), and one about to close: what the relay may bring other players' traffic to. dm_vlan_bind and dm_vlan_sendto
// open UDP themselves. An accepted connection has its listener's port, so it is never given to either
DM_VLAN_FN(void, dm_vlan_open, (int fd), { (void)fd; })
DM_VLAN_FN(void, dm_vlan_close, (int fd), { (void)fd; })

void dm_vlan_header_write(uint8_t out[DM_VLAN_HEADER], int kind, uint32_t address, uint16_t port, uint16_t local_port);
int dm_vlan_header_read(const uint8_t in[DM_VLAN_HEADER], int *kind, uint32_t *address, uint16_t *port, uint16_t *local_port);
struct sockaddr_in dm_vlan_loopback(uint16_t port_n);
