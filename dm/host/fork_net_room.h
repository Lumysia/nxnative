// A game's sockets on a room's network (hle_net_backend.c includes it where its own statics are in scope)
static void net_vlan_out(void *addr, unsigned *len, uint32_t address, uint16_t port) {
    struct sockaddr_in a = {.sin_len = sizeof a, .sin_family = AF_INET, .sin_port = port, .sin_addr.s_addr = address};
    net_addr_out(addr, len, &a);
}
// What a room socket exchanged with each player: datagrams each way and when the last one came. A peer the game still sends to but has not heard for NET_QUIET_MS is
// logged once (and again when it is heard), and Close logs the totals, so a session that ended shows whether the game had stopped hearing the other side
#ifndef NET_QUIET_MS
#define NET_QUIET_MS 3000
#endif
enum { NET_PEERS = 8 };
typedef struct { uint32_t address; int quiet; uint64_t in, out, heard_ms; } net_peer;
static net_peer g_peers[NET_SLOTS][NET_PEERS];
static net_peer *net_peer_of(int slot, uint32_t address) {   // under g_net_lock
    net_peer *p = g_peers[slot];
    for (int i = 0; i < NET_PEERS; i++) if (p[i].address == address) return &p[i];
    for (int i = 0; i < NET_PEERS; i++) if (!p[i].address) { p[i] = (net_peer){.address = address}; return &p[i]; }
    return NULL;
}
static void net_ip_text(uint32_t address, char out[16]) {
    uint32_t h = ntohl(address);
    snprintf(out, 16, "%u.%u.%u.%u", h >> 24, h >> 16 & 255, h >> 8 & 255, h & 255);
}
static void net_peer_count(const net_ref *r, uint32_t address, int heard) {
    if (dm_vlan_broadcast(address)) return;
    uint64_t now = net_ms(), silent = 0, in = 0, out = 0;
    int told = 0;
    net_slot *s = net_lock_slot(r);
    if (!s) return;
    net_peer *p = net_peer_of(r->slot, address);
    if (p && heard) {
        if (p->quiet) { told = 2; silent = now - p->heard_ms; }
        p->in++; p->heard_ms = now; p->quiet = 0;
    } else if (p) {
        p->out++;
        if (p->in && !p->quiet && now - p->heard_ms > NET_QUIET_MS) { p->quiet = 1; told = 1; silent = now - p->heard_ms; }
    }
    if (p) { in = p->in; out = p->out; }
    pthread_mutex_unlock(&g_net_lock);
    if (!told) return;
    char ip[16]; net_ip_text(address, ip);
    if (told == 1) LOG("net: socket %d has heard nothing from %s for %.1f s while sending to it (%llu in, %llu out)", DM_NET_FD_BASE + r->slot, ip,
                       silent / 1000.0, (unsigned long long)in, (unsigned long long)out);
    else LOG("net: socket %d hears %s again after %.1f s", DM_NET_FD_BASE + r->slot, ip, silent / 1000.0);
}
static void net_peers_take(int slot, net_peer out[NET_PEERS]) {   // under g_net_lock
    memcpy(out, g_peers[slot], sizeof g_peers[slot]);
    memset(g_peers[slot], 0, sizeof g_peers[slot]);
}
static void net_peers_closed(int guest, const net_peer p[NET_PEERS]) {
    char line[640] = ""; uint64_t now = net_ms();
    for (int i = 0; i < NET_PEERS; i++) if (p[i].address) {
        char ip[16], heard[32] = "never", one[96];
        net_ip_text(p[i].address, ip);
        if (p[i].in) snprintf(heard, sizeof heard, "%.1f s before", (now - p[i].heard_ms) / 1000.0);
        snprintf(one, sizeof one, "%s%s %llu in, %llu out, last heard %s", *line ? "; " : "", ip, (unsigned long long)p[i].in,
                 (unsigned long long)p[i].out, heard);
        strlcat(line, one, sizeof line);
    }
    if (*line) LOG("net: socket %d closed: %s", guest, line);
}
static int net_vlan_bind(const net_ref *r, const struct sockaddr_in *a) {
    uint32_t self;
    if (dm_vlan_config(&self, NULL)) return ENETDOWN;
    if (a->sin_addr.s_addr && a->sin_addr.s_addr != self && !net_loopback(a->sin_addr.s_addr)) return EADDRNOTAVAIL;
    return dm_vlan_bind(r->fd, a->sin_port) < 0 ? errno : 0;
}
static int net_vlan_connect(const net_ref *r, const struct sockaddr_in *a) {
    if (!dm_vlan_member(a->sin_addr.s_addr)) return ENETUNREACH;
    if (r->type == 2) {
        net_slot *s = net_lock_slot(r);
        if (!s) return EBADF;
        s->connection = NET_BROADCAST_PEER; s->conn_addr = a->sin_addr.s_addr; s->conn_port = a->sin_port;
        pthread_mutex_unlock(&g_net_lock);
        return 0;
    }
    int err = dm_vlan_connect(r->fd, a->sin_addr.s_addr, a->sin_port) < 0 ? errno : 0;
    if (err == EINPROGRESS && !r->nonblock) {
        int w = net_wait(r, POLLOUT, r->send_ms, net_ms());
        if (w) return -w;
        socklen_t n = sizeof err;
        if (getsockopt(r->fd, SOL_SOCKET, SO_ERROR, &err, &n) < 0) err = errno;
    }
    if (!err || err == EINPROGRESS) {
        net_slot *s = net_lock_slot(r);
        if (!s) return EBADF;
        s->connection = NET_NATIVE_PEER; s->conn_addr = a->sin_addr.s_addr; s->conn_port = a->sin_port;
        pthread_mutex_unlock(&g_net_lock);
    }
    return err;
}
static int net_vlan_accept(const net_ref *r, void *addr, unsigned *len) {
    uint64_t start = net_ms();
    for (;;) {
        int fd = accept(r->fd, NULL, NULL), err = errno;
        if (fd >= 0) {
            uint32_t from = 0; uint16_t port = 0;
            if (dm_vlan_accepted(fd, &from, &port) < 0) { close(fd); continue; }
            net_slot child = {.type = 1, .nonblock = r->nonblock, .peer = -1, .ttl = 64, .connection = NET_NATIVE_PEER,
                .conn_addr = from, .conn_port = port};
            int result = net_register_slot(fd, child);
            if (result >= 0) net_vlan_out(addr, len, from, port);
            return result;
        }
        if (err != EAGAIN || r->nonblock) return net_error(net_errno(err));
        int w = net_wait(r, POLLIN, r->recv_ms, start);
        if (w) return net_error(w);
    }
}
static int net_vlan_name(const net_ref *r, void *addr, unsigned *len, int peer) {
    if (peer) {
        net_slot *s = net_lock_slot(r);
        if (!s) return -1;
        net_connection c = s->connection; uint32_t a = s->conn_addr; uint16_t p = s->conn_port;
        pthread_mutex_unlock(&g_net_lock);
        if (c == NET_UNCONNECTED) return net_error(107);   // ENOTCONN
        net_vlan_out(addr, len, a, p);
        return 0;
    }
    struct sockaddr_in a = {0}; socklen_t n = sizeof a;
    if (getsockname(r->fd, (struct sockaddr *)&a, &n) < 0) return net_error(net_errno(errno));
    uint32_t self = 0;
    (void)dm_vlan_config(&self, NULL);
    net_vlan_out(addr, len, a.sin_port ? self : 0, a.sin_port);
    return 0;
}
static long net_vlan_send(const net_ref *r, const void *buf, unsigned long len, int hostflags, int dontwait, const struct sockaddr_in *to) {
    uint32_t address; uint16_t port;
    if (to) { address = to->sin_addr.s_addr; port = to->sin_port; }
    else {
        net_slot *s = net_lock_slot(r);
        if (!s) return -1;
        net_connection c = s->connection; address = s->conn_addr; port = s->conn_port;
        pthread_mutex_unlock(&g_net_lock);
        if (c == NET_UNCONNECTED) return net_error(89);   // EDESTADDRREQ
    }
    if (!dm_vlan_member(address)) return net_error(101);   // ENETUNREACH
    uint64_t start = net_ms();
    for (;;) {
        ssize_t sent = dm_vlan_sendto(r->fd, buf, len, hostflags, address, port); int err = errno;
        if (sent >= 0) { net_peer_count(r, address, 0); return (long)sent; }
        if (err != EAGAIN || r->nonblock || dontwait) return net_error(net_errno(err));
        int w = net_wait(r, POLLOUT, r->send_ms, start);
        if (w) return net_error(w);
    }
}
static long net_vlan_recv(const net_ref *r, void *buf, unsigned long len, int hostflags, int dontwait, void *addr, unsigned *addrlen) {
    uint64_t start = net_ms();
    net_slot *s = net_lock_slot(r);
    if (!s) return -1;
    net_connection c = s->connection; uint32_t want = s->conn_addr; uint16_t want_port = s->conn_port;
    pthread_mutex_unlock(&g_net_lock);
    for (;;) {
        dm_guest_write_prepare(buf, len);
        uint32_t from = 0; uint16_t port = 0;
        ssize_t got = dm_vlan_recvfrom(r->fd, buf, len, hostflags | MSG_DONTWAIT, &from, &port); int err = errno;
        if (got >= 0) {
            if (c != NET_UNCONNECTED && !dm_vlan_broadcast(want) && (from != want || port != want_port)) {
                if (hostflags & MSG_PEEK) (void)dm_vlan_recvfrom(r->fd, NULL, 0, MSG_DONTWAIT, &from, &port);
                continue;
            }
            if (addr) net_vlan_out(addr, addrlen, from, port);
            if (!(hostflags & MSG_PEEK)) net_peer_count(r, from, 1);
            return (long)got;
        }
        if (err != EAGAIN || r->nonblock || dontwait) return net_error(net_errno(err));
        int w = net_wait(r, POLLIN, r->recv_ms, start);
        if (w) return net_error(w);
    }
}
