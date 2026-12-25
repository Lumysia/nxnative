// What hle_ldn.c's sockets go through: a room's network (net_vlan.h) under DM_NETWORK=vlan, the sockets themselves otherwise.
// Outside local play (or after the room is gone) every failure is the answer of a console whose wireless communication is off (airplane mode), 0x2ECB (2203-0023):
// the Result a game's local play layer tells apart and shows its own "local communication is unavailable" message for (Clubhouse Games: 51 Worldwide Classics checks
// Initialize's result for 0x2ECB and 0x30CB and sends any other failure to the error applet). yuzu and its successors answer it for no network interface.
#pragma once
#include "sf_table.h"
#include "net_socket.h"
#include "net_vlan.h"
#include <arpa/inet.h>
#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

enum { LDN_RES_GENERIC = RES_FAIL, LDN_RES_WIRELESS_OFF = (23u << 9) | 203u };

static Result ldn_own_open(void);
static void ldn_own_close(void);
static void ldn_end_with_session(void);

static inline Result ldn_failure(void) { return dm_net_local_play() ? LDN_RES_GENERIC : LDN_RES_WIRELESS_OFF; }

static inline int ldn_ipconfig(uint32_t *ip_n, uint32_t *mask_n) { return dm_net_vlan() ? dm_vlan_config(ip_n, mask_n) : dm_net_ipconfig(ip_n, mask_n); }

static inline unsigned ldn_peer_interface(uint32_t ip_n) {
    return dm_net_vlan() ? dm_vlan_member(ip_n) && !dm_vlan_broadcast(ip_n) : dm_net_lan_peer_interface(ip_n);
}

static inline size_t ldn_peer_addresses(uint32_t *out, size_t cap) { return dm_net_vlan() ? 0 : dm_net_lan_peer_addresses(out, cap); }

static inline int ldn_setsockopt(int fd, int level, int name, const void *value, socklen_t size) {
    if (dm_net_vlan() && level == IPPROTO_IP && name == IP_BOUND_IF) return 0;
    return setsockopt(fd, level, name, value, size);
}

static inline int ldn_socket_is(int fd, int option, int value) {
    int got = 0;
    socklen_t size = sizeof got;
    return !getsockopt(fd, SOL_SOCKET, option, &got, &size) && (option == SO_ACCEPTCONN ? got != 0 : got == value);
}

static inline int ldn_bind(int fd, const struct sockaddr *address, socklen_t size) {
    if (!dm_net_vlan()) return bind(fd, address, size);
    struct sockaddr_in own = dm_vlan_loopback(((const struct sockaddr_in *)address)->sin_port);
    if (bind(fd, (const struct sockaddr *)&own, sizeof own) < 0) return -1;
    if (ldn_socket_is(fd, SO_TYPE, SOCK_DGRAM)) dm_vlan_open(fd);
    return 0;
}

static inline int ldn_listen(int fd, int backlog) {
    if (listen(fd, backlog) < 0) return -1;
    if (dm_net_vlan()) dm_vlan_open(fd);
    return 0;
}

// An accepted connection has its listener's port, so only the listener's close takes the port from the relay
static inline int ldn_close(int fd) {
    if (dm_net_vlan() && (ldn_socket_is(fd, SO_TYPE, SOCK_DGRAM) || ldn_socket_is(fd, SO_ACCEPTCONN, 1))) dm_vlan_close(fd);
    return close(fd);
}

static inline int ldn_accept(int fd, struct sockaddr *from, socklen_t *size) {
    for (;;) {
        int client = accept(fd, from, size);
        if (client < 0 || !dm_net_vlan()) return client;
        struct sockaddr_in *peer = (struct sockaddr_in *)from;
        if (dm_vlan_accepted(client, &peer->sin_addr.s_addr, &peer->sin_port) >= 0) return client;
        close(client);
    }
}

static inline int ldn_connect_to(int fd, const struct sockaddr *address, socklen_t size) {
    const struct sockaddr_in *to = (const struct sockaddr_in *)address;
    return dm_net_vlan() ? dm_vlan_connect(fd, to->sin_addr.s_addr, to->sin_port) : connect(fd, address, size);
}

static inline ssize_t ldn_recvfrom(int fd, void *buf, size_t size, int flags, struct sockaddr *from, socklen_t *from_size) {
    if (!dm_net_vlan()) return recvfrom(fd, buf, size, flags, from, from_size);
    struct sockaddr_in *peer = (struct sockaddr_in *)from;
    *peer = (struct sockaddr_in){.sin_len = sizeof *peer, .sin_family = AF_INET};
    *from_size = sizeof *peer;
    return dm_vlan_recvfrom(fd, buf, size, flags, &peer->sin_addr.s_addr, &peer->sin_port);
}

static inline ssize_t ldn_sendto(int fd, const void *buf, size_t size, int flags, const struct sockaddr *address, socklen_t address_size) {
    const struct sockaddr_in *to = (const struct sockaddr_in *)address;
    return dm_net_vlan() ? dm_vlan_sendto(fd, buf, size, flags, to->sin_addr.s_addr, to->sin_port) : sendto(fd, buf, size, flags, address, address_size);
}

static inline ssize_t ldn_sendmsg(int fd, const struct msghdr *msg, int flags) {
    if (!dm_net_vlan()) return sendmsg(fd, msg, flags);
    return ldn_sendto(fd, msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len, flags, msg->msg_name, msg->msg_namelen);
}

#pragma push_macro("RES_FAIL")
#undef RES_FAIL
#define RES_FAIL ldn_failure()
#define dm_net_lan_isolated() dm_net_local_play()
#define dm_net_ipconfig(ip, mask) ldn_ipconfig(ip, mask)
#define dm_net_lan_peer_interface(ip) ldn_peer_interface(ip)
#define dm_net_lan_peer_addresses(out, cap) ldn_peer_addresses(out, cap)
#define setsockopt(...) ldn_setsockopt(__VA_ARGS__)
#define bind(...) ldn_bind(__VA_ARGS__)
#define listen(...) ldn_listen(__VA_ARGS__)
#define close(...) ldn_close(__VA_ARGS__)
#define accept(...) ldn_accept(__VA_ARGS__)
#define connect(...) ldn_connect_to(__VA_ARGS__)
#define recvfrom(...) ldn_recvfrom(__VA_ARGS__)
#define sendto(...) ldn_sendto(__VA_ARGS__)
#define sendmsg(...) ldn_sendmsg(__VA_ARGS__)
