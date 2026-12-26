// The network services as a client that speaks to them directly sees them: bsd:u (sockets), bsdcfg, sfdnsres (names), nifm:u (the connection) and ssl. Middleware that carries its own socket
// or TLS layer connects to them by name; a game that goes through nn::socket, nn::nifm and nn::ssl is answered at those functions (hle_net.c, hle_offline.c, hle_ssl.c). Both end in the same
// host code (hle_net.h, net_socket.h, ssl_backend.h), so a descriptor made on one side is good on the other. Commands and layouts: https://switchbrew.org/wiki/Sockets_services,
// Network_Interface_services and SSL_services; argument order as in Ryujinx (Ryubing, src/Ryujinx.Horizon, MIT, Copyright (c) Ryujinx Team and Contributors).
#include "hle.h"
#include "hle_net.h"
#include "net_socket.h"
#include "online.h"
#include "sf_table.h"
#include "ssl_backend.h"
#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdlib.h>
// What those answers are made of, as nn::socket lays it out; numbers in network order where BSD has them so
typedef struct { uint8_t len, family; uint16_t port; uint32_t address; uint8_t zero[8]; } nx_addr;
typedef struct { int32_t flags, family, type, protocol; uint32_t addrlen, pad; void *addr; char *canonname; void *next; } nx_addrinfo;          // nn::socket::AddrInfo
typedef struct { char *name; char **aliases; int32_t family, length; char **addresses; } nx_hostent;
_Static_assert(sizeof(nx_addr) == 16, "Horizon sockaddr_in");
_Static_assert(sizeof(nx_addrinfo) == 48 && offsetof(nx_addrinfo, addr) == 24 && offsetof(nx_addrinfo, next) == 40, "Horizon AddrInfo");
_Static_assert(sizeof(nx_hostent) == 32 && offsetof(nx_hostent, addresses) == 24, "Horizon hostent");

enum { BSD_EPERM = 1, BSD_ENOENT = 2, BSD_ENOMEM = 12, BSD_EFAULT = 14, BSD_EINVAL = 22, BSD_ENOSYS = 38, BSD_EOPNOTSUPP = 95 };

// ---------- bsd:u ----------
// The service numbers its errors as Linux does. The offline socket code numbers a few as BSD does, which its function hooks have always given; they are turned here
static int bsd_errno(void) {
    static const uint8_t numbers[][2] = {{35, 11}, {40, 90}, {45, 95}, {48, 98}, {50, 100}, {57, 107}};
    int error = dm_sk_errno();
    if (!dm_net_enabled()) for (size_t k = 0; k < sizeof numbers / sizeof *numbers; k++) if (error == numbers[k][0]) return numbers[k][1];
    return error;
}
// Every command but the registrations answers {s32 return value, u32 errno}, then what else it returns; the errno is 0 unless the call failed
static Result bsd_done(sf_req *r, long result) {
    int32_t out[2] = {(int32_t)result, result < 0 ? bsd_errno() : 0};
    return put(r, out, sizeof out);
}
static Result bsd_done_size(sf_req *r, long result, uint32_t size) {
    (void)bsd_done(r, result);
    if (result >= 0) memcpy(r->out + 8, &size, sizeof size);
    r->out_len = 12;
    return RES_OK;
}
static Result bsd_error(sf_req *r, int error) { dm_sk_set_errno(error); return bsd_done(r, -1); }
#define BSD_ARGS(n) int32_t arg[n]; args(r, arg, sizeof arg)

static Result bsd_socket(sf_req *r) { BSD_ARGS(3); return bsd_done(r, dm_sk_socket(arg[0], arg[1], arg[2])); }
static Result bsd_socket_exempt(sf_req *r) {   // a socket already shut down
    BSD_ARGS(3);
    int fd = dm_sk_socket(arg[0], arg[1], arg[2]);
    if (fd >= 0) (void)dm_sk_shutdown(fd, 2);
    return bsd_done(r, fd);
}
static Result bsd_open(sf_req *r) { return bsd_error(r, BSD_ENOENT); }   // /dev/bpf, the one path the service opens
static Result bsd_unprivileged(sf_req *r) { return bsd_error(r, BSD_EPERM); }
static Result bsd_unsupported(sf_req *r) { return bsd_error(r, BSD_EOPNOTSUPP); }
static Result bsd_select(sf_req *r) {
    struct { int32_t nfds, pad; int64_t time[2]; uint8_t forever; } in;
    args(r, &in, sizeof in);
    uint64_t set[3][16];
    int given[3];
    for (unsigned k = 0; k < 3; k++) {
        const sf_span from = sf_in(r, k);
        memset(set[k], 0, sizeof set[k]);
        given[k] = from.size != 0;
        memcpy(set[k], from.p, from.size < sizeof set[k] ? from.size : sizeof set[k]);
    }
    int n = dm_sk_select(in.nfds, given[0] ? set[0] : NULL, given[1] ? set[1] : NULL, given[2] ? set[2] : NULL, in.forever ? NULL : in.time);
    for (unsigned k = 0; k < 3; k++) if (given[k]) (void)sf_fill(sf_out(r, k), set[k], sizeof set[k]);
    return bsd_done(r, n);
}
static Result bsd_poll(sf_req *r) {
    BSD_ARGS(2);
    sf_span from = sf_in(r, 0), to = sf_out(r, 0);
    if (arg[0] < 0) return bsd_error(r, BSD_EINVAL);
    size_t size = (size_t)arg[0] * 8;   // nn::socket::PollFd {s32 fd, s16 events, s16 revents}
    if (from.size < size || to.size < size) return bsd_error(r, BSD_EFAULT);
    if (size) { dm_guest_write_prepare(to.p, size); memmove(to.p, from.p, size); }
    return bsd_done(r, dm_sk_poll(to.p, (uint64_t)arg[0], arg[1]));
}
static Result bsd_recv(sf_req *r) { BSD_ARGS(2); sf_span to = sf_out(r, 0); return bsd_done(r, dm_sk_recvfrom(arg[0], to.p, to.size, arg[1], NULL, NULL)); }
static Result bsd_recvfrom(sf_req *r) {
    BSD_ARGS(2);
    sf_span to = sf_out(r, 0), addr = sf_out(r, 1);
    unsigned size = (unsigned)addr.size;
    long n = dm_sk_recvfrom(arg[0], to.p, to.size, arg[1], size ? addr.p : NULL, size ? &size : NULL);
    return bsd_done_size(r, n, size);
}
static Result bsd_send(sf_req *r) { BSD_ARGS(2); sf_span from = sf_in(r, 0); return bsd_done(r, dm_sk_sendto(arg[0], from.p, from.size, arg[1], NULL, 0)); }
static Result bsd_sendto(sf_req *r) {
    BSD_ARGS(2);
    sf_span from = sf_in(r, 0), addr = sf_in(r, 1);
    return bsd_done(r, dm_sk_sendto(arg[0], from.p, from.size, arg[1], addr.size ? addr.p : NULL, (unsigned)addr.size));
}
static Result bsd_accept(sf_req *r) {
    BSD_ARGS(1);
    sf_span addr = sf_out(r, 0);
    unsigned size = (unsigned)addr.size;
    int fd = dm_sk_accept(arg[0], size ? addr.p : NULL, size ? &size : NULL);
    return bsd_done_size(r, fd, size);
}
static Result bsd_bind(sf_req *r) { BSD_ARGS(1); sf_span addr = sf_in(r, 0); return bsd_done(r, dm_sk_bind(arg[0], addr.p, (unsigned)addr.size)); }
static Result bsd_connect(sf_req *r) { BSD_ARGS(1); sf_span addr = sf_in(r, 0); return bsd_done(r, dm_sk_connect(arg[0], addr.p, (unsigned)addr.size)); }
static Result bsd_name(sf_req *r) {   // 15 the peer's, 16 the socket's own
    BSD_ARGS(1);
    sf_span addr = sf_out(r, 0);
    unsigned size = (unsigned)addr.size;
    if (!size) return bsd_error(r, BSD_EFAULT);
    int result = dm_sk_name(arg[0], addr.p, &size, r->cmd == 15);
    return bsd_done_size(r, result, size);
}
static Result bsd_getsockopt(sf_req *r) {
    BSD_ARGS(3);
    sf_span value = sf_out(r, 0);
    unsigned size = (unsigned)value.size;
    int result = dm_sk_getopt(arg[0], arg[1], arg[2], value.p, &size);
    return bsd_done_size(r, result, size);
}
static Result bsd_setsockopt(sf_req *r) { BSD_ARGS(3); sf_span value = sf_in(r, 0); return bsd_done(r, dm_sk_setopt(arg[0], arg[1], arg[2], value.p, (unsigned)value.size)); }
static Result bsd_listen(sf_req *r) { BSD_ARGS(2); return bsd_done(r, dm_sk_listen(arg[0], arg[1])); }
static Result bsd_fcntl(sf_req *r) { BSD_ARGS(3); return bsd_done(r, dm_sk_fcntl(arg[0], arg[1], arg[2])); }
static Result bsd_shutdown(sf_req *r) { BSD_ARGS(2); return bsd_done(r, dm_sk_shutdown(arg[0], arg[1])); }
static Result bsd_shutdown_all(sf_req *r) {
    BSD_ARGS(1);
    int how = r->cmd == 40 ? 2 : arg[0];
    if (how < 0 || how > 2) return bsd_error(r, BSD_EINVAL);
    for (int fd = 0; fd < DM_NET_FD_END; fd++) (void)dm_sk_shutdown(fd, how);   // a descriptor that is no open socket refuses
    return bsd_done(r, 0);
}
static Result bsd_write(sf_req *r) { BSD_ARGS(1); sf_span from = sf_in(r, 0); return bsd_done(r, dm_sk_write(arg[0], from.p, from.size)); }
static Result bsd_read(sf_req *r) { BSD_ARGS(1); sf_span to = sf_out(r, 0); return bsd_done(r, dm_sk_read(arg[0], to.p, to.size)); }
static Result bsd_close(sf_req *r) { BSD_ARGS(1); return bsd_done(r, dm_sk_close(arg[0])); }
static Result bsd_eventfd(sf_req *r) {
    struct { int32_t flags, pad; uint64_t initial; } in;
    args(r, &in, sizeof in);
    return bsd_done(r, dm_sk_eventfd(in.initial, in.flags));
}

// RecvMMsg and SendMMsg (7.0.0+) carry their messages in one buffer: a byte the service ignores, then per message {u32 size, address}, {u32 count, count × {u64 size, data}}, {u32 size,
// control data}, u32 flags, u32 the length sent or received. The host's sockets take no control data
typedef struct { uint8_t *p, *end; } mmsg_cursor;
static uint8_t *mmsg_take(mmsg_cursor *c, uint64_t size) {
    if (!c->p || (uint64_t)(c->end - c->p) < size) return c->p = NULL;
    uint8_t *at = c->p;
    c->p += size;
    return at;
}
static uint64_t mmsg_number(mmsg_cursor *c, size_t size) { uint64_t v = 0; uint8_t *at = mmsg_take(c, size); if (at) memcpy(&v, at, size); return v; }
static Result bsd_mmsg(sf_req *r) {
    BSD_ARGS(3);
    int receive = r->cmd == 29, flags = arg[2];
    sf_span raw = sf_out(r, 0);
    if (arg[1] < 0) return bsd_error(r, BSD_EINVAL);
    mmsg_cursor c = {raw.p, raw.p + raw.size};
    if (raw.size) dm_guest_write_prepare(raw.p, raw.size);
    (void)mmsg_take(&c, 1);
    int done = 0;
    for (; done < arg[1]; done++) {
        unsigned address_size = (unsigned)mmsg_number(&c, 4);
        uint8_t *address = mmsg_take(&c, address_size);
        uint32_t pieces = (uint32_t)mmsg_number(&c, 4);
        mmsg_cursor data = c;
        uint64_t total = 0;
        for (uint32_t k = 0; k < pieces && c.p; k++) { uint64_t n = mmsg_number(&c, 8); if (mmsg_take(&c, n)) total += n; }
        (void)mmsg_take(&c, mmsg_number(&c, 4));
        uint8_t *message_flags = mmsg_take(&c, 4), *length = mmsg_take(&c, 4);
        if (!length) { dm_sk_set_errno(BSD_EFAULT); break; }
        uint8_t *whole = malloc(total ? total : 1);
        if (!whole) { dm_sk_set_errno(BSD_ENOMEM); break; }
        uint8_t *to = whole;
        if (!receive) for (uint32_t k = 0; k < pieces; k++) { uint64_t n = mmsg_number(&data, 8); memcpy(to, mmsg_take(&data, n), n); to += n; }
        long n = receive ? dm_sk_recvfrom(arg[0], whole, total, flags, address_size ? address : NULL, address_size ? &address_size : NULL)
                         : dm_sk_sendto(arg[0], whole, total, flags, address_size ? address : NULL, address_size);
        if (receive && n > 0) {
            uint64_t left = (uint64_t)n < total ? (uint64_t)n : total;
            for (uint32_t k = 0; k < pieces && left; k++) {
                uint64_t size = mmsg_number(&data, 8), part = size < left ? size : left;
                memcpy(mmsg_take(&data, size), whole + (to - whole), part);
                to += part; left -= part;
            }
        }
        free(whole);
        if (n < 0) break;
        uint32_t size = (uint32_t)n, none = 0;
        memcpy(length, &size, 4);
        if (receive) { memcpy(message_flags, &none, 4); if (flags & 0x80000) flags |= 0x80; }   // WaitForOne: only the first message is waited for
    }
    return bsd_done(r, done || !arg[1] ? done : -1);
}
// RegisterClient answers an errno; 36 is its Switch 2 form. SetSocketBufferAttribute and the thread and statistics names change nothing the host has. The newest commands (38 to 44) have no
// published layout: they fail as the calls they are, for the client to report
SF_IFACE(bsd_client, "bsd:u",
    OKS(0, 1), CALL(2, bsd_socket), CALL(3, bsd_socket_exempt), CALL(4, bsd_open), CALL(5, bsd_select), CALL(6, bsd_poll), CALL(7, bsd_unprivileged), CALL(8, bsd_recv), CALL(9, bsd_recvfrom),
    CALL(10, bsd_send), CALL(11, bsd_sendto), CALL(12, bsd_accept), CALL(13, bsd_bind), CALL(14, bsd_connect), CALL(15, bsd_name), CALL(16, bsd_name), CALL(17, bsd_getsockopt),
    CALL(18, bsd_listen), CALL(19, bsd_unsupported), CALL(20, bsd_fcntl), CALL(21, bsd_setsockopt), CALL(22, bsd_shutdown), CALL(23, bsd_shutdown_all), CALL(24, bsd_write), CALL(25, bsd_read),
    CALL(26, bsd_close), CALL(27, bsd_unprivileged), OK(28), CALL(29, bsd_mmsg), CALL(30, bsd_mmsg), CALL(31, bsd_eventfd), OKS(32, 34), CALL(35, bsd_unsupported), OKS(36, 37),
    CALL(38, bsd_unsupported), CALL(39, bsd_unsupported), CALL(40, bsd_shutdown_all), CALL(41, bsd_unsupported), CALL(42, bsd_unsupported), CALL(43, bsd_unsupported), CALL(44, bsd_unsupported),
    OKS(200, 201));
SF_TABLE_SERVICE("bsd:u", bsd_client);

// bsdcfg brings interfaces up and down for local play; the host's stay as the system has them
SF_IFACE(interface_config, "bsdcfg", OK(0), CALL(1, finished), OKS(2, 24), OKS(50, 58), OK(100));
SF_TABLE_SERVICE("bsdcfg", interface_config);

// ---------- sfdnsres ----------
// An answer is {s32 h_errno or errno, s32 errno or EAI code, u32 size} for the first commands, and the same words the other way round for those with options (5.0.0+); its data is a hostent
// or addrinfo chain with every number swapped, the ones already in network order included
enum { HOST_NOT_FOUND_NX = 1, HOST_TRY_AGAIN = 2, HOST_INTERNAL = -1, AI_NONAME = 8, AI_SYSTEM = 11, AI_OVERFLOW = 14 };
typedef struct { uint8_t *p; size_t room, used; } name_out;   // used counts what did not fit too
static void name_put(name_out *o, const void *data, size_t size) {
    if (o->used + size <= o->room) memcpy(o->p + o->used, data, size);
    o->used += size;
}
static void name_u32(name_out *o, uint32_t value) { value = htonl(value); name_put(o, &value, 4); }
static void name_u16(name_out *o, uint16_t value) { value = htons(value); name_put(o, &value, 2); }
static Result name_done(sf_req *r, int32_t first, int32_t second, uint32_t size) {
    int32_t out[3] = {first, second, (int32_t)size};
    if (r->cmd >= 10) { out[0] = (int32_t)size; out[2] = first; }
    return put(r, out, sizeof out);
}
static name_out name_answer(sf_req *r) {
    sf_span to = sf_out(r, 0);
    if (to.size) { dm_guest_write_prepare(to.p, to.size); memset(to.p, 0, to.size); }
    return (name_out){to.p, to.size, 0};
}
static const char *name_text(sf_span text) { return text.size && memchr(text.p, 0, text.size) ? (const char *)text.p : NULL; }

static Result host_by_name(sf_req *r) {
    uint32_t in[2];   // whether nn::nsd maps the name, and the cancel handle
    args(r, in, sizeof in);
    name_out o = name_answer(r);
    const char *name = name_text(sf_in(r, 0));
    const nx_hostent *host = name ? dm_net_gethostbyname(name, in[1]) : (dm_sk_set_errno(BSD_EINVAL), NULL);
    if (!host) return name_done(r, dm_net_online_enabled() ? HOST_NOT_FOUND_NX : HOST_TRY_AGAIN, bsd_errno(), 0);
    uint32_t count = 0;
    while (host->addresses[count]) count++;
    name_put(&o, host->name, strlen(host->name) + 1);
    name_u32(&o, 0);
    name_u16(&o, (uint16_t)host->family);
    name_u16(&o, (uint16_t)host->length);
    name_u32(&o, count);
    for (uint32_t k = 0; k < count; k++) { uint32_t address; memcpy(&address, host->addresses[k], 4); name_u32(&o, address); }
    if (o.used > o.room) return name_done(r, HOST_INTERNAL, BSD_ENOMEM, 0);
    return name_done(r, 0, 0, (uint32_t)o.used);
}
static Result host_by_address(sf_req *r) { (void)name_answer(r); return name_done(r, HOST_NOT_FOUND_NX, 0, 0); }   // the host asks for no reverse records
static Result name_error_text(sf_req *r) {
    int32_t code = 0;
    args(r, &code, sizeof code);
    static const char *const host[] = {"Resolver Error 0 (no error)", "Unknown host", "Host name lookup failure", "Unknown server error", "No address associated with name"};
    const char *text = r->cmd == 5 ? dm_net_gai_strerror(code) : code < 0 ? "Resolver internal error" : code < 5 ? host[code] : "Unknown resolver error";
    return sf_fill(sf_out(r, 0), text, strlen(text) + 1);
}
static Result address_info(sf_req *r) {
    name_out o = name_answer(r);
    sf_span raw = sf_in(r, 2);
    nx_addrinfo hints = {0}, *list = NULL;
    uint32_t head[6] = {0};
    if (raw.size >= sizeof head) memcpy(head, raw.p, sizeof head);
    int hinted = ntohl(head[0]) == 0xbeefcafeu;
    if (hinted) { hints.flags = (int32_t)ntohl(head[1]); hints.family = (int32_t)ntohl(head[2]); hints.type = (int32_t)ntohl(head[3]); hints.protocol = (int32_t)ntohl(head[4]); }
    int code = dm_net_getaddrinfo(name_text(sf_in(r, 0)), name_text(sf_in(r, 1)), hinted ? &hints : NULL, (void **)&list, DM_NET_AI_MODERN);
    if (code) return name_done(r, code == AI_SYSTEM ? bsd_errno() : 0, code, 0);
    for (const nx_addrinfo *node = list; node; node = node->next) {
        nx_addr address;
        memcpy(&address, node->addr, sizeof address);
        address.port = htons(address.port);
        address.address = htonl(address.address);
        name_u32(&o, 0xbeefcafeu);
        name_u32(&o, (uint32_t)node->flags); name_u32(&o, (uint32_t)node->family); name_u32(&o, (uint32_t)node->type); name_u32(&o, (uint32_t)node->protocol); name_u32(&o, node->addrlen);
        name_put(&o, &address, sizeof address);
        const char *canonical = node->canonname ? node->canonname : "";
        name_put(&o, canonical, strlen(canonical) + 1);
    }
    dm_net_freeaddrinfo(list);
    name_u32(&o, 0);
    if (o.used > o.room) return name_done(r, 0, AI_OVERFLOW, 0);
    return name_done(r, 0, 0, (uint32_t)o.used);
}
static Result name_info(sf_req *r) {   // an address as text: numbers, which a name that must exist (NI_NAMEREQD) is not
    int32_t flags = 0;
    args(r, &flags, sizeof flags);
    sf_span from = sf_in(r, 0), host = sf_out(r, 0), port = sf_out(r, 1);
    if (host.size) dm_guest_write_prepare(host.p, host.size);
    if (port.size) dm_guest_write_prepare(port.p, port.size);
    int32_t out[2] = {0, dm_net_nameinfo(from.p, from.size, (char *)host.p, host.size, (char *)port.p, port.size, flags)};
    if (r->cmd >= 10) { out[0] = out[1]; out[1] = 0; }
    return put(r, out, sizeof out);
}
static Result name_cancel_handle(sf_req *r) { return put_u32(r, dm_net_request_cancel_handle()); }
static Result name_cancel(sf_req *r) { uint32_t id = 0; args(r, &id, sizeof id); (void)dm_net_cancel(id); return RES_OK; }
SF_IFACE(resolver, "sfdnsres",
    FAILS(0, 1, SF_R(27, 1)), CALL(2, host_by_name), CALL(3, host_by_address), CALL(4, name_error_text), CALL(5, name_error_text), CALL(6, address_info), CALL(7, name_info),
    CALL(8, name_cancel_handle), CALL(9, name_cancel), CALL(10, host_by_name), CALL(11, host_by_address), CALL(12, address_info), CALL(13, name_info), OKS(14, 16));
SF_TABLE_SERVICE("sfdnsres", resolver);

// ---------- nifm:u ----------
// A request settles as soon as it is submitted: accepted when the network is on and the host has an address, refused otherwise. As for nn::nifm (hle_net.c), the first look after the submission
// still finds it on hold, and the state event is signalled again with it, so a client that only looks when the event fires looks again
enum { NIFM_NO_CONNECTION = SF_R(110, 300), NIFM_NO_APPLET = SF_R(110, 180) };
enum { NIFM_FREE = 1, NIFM_ON_HOLD = 2, NIFM_ACCEPTED = 3 };
typedef struct { const sf_iface *iface; uint32_t changed; _Atomic int submitted, hold; } nifm_request;
static _Atomic int g_nifm_accepted;   // requests that are accepted now, for IsAnyInternetRequestAccepted
static int nifm_connected(void) { return dm_net_enabled() && !dm_nifm_config(NULL, NULL, NULL, NULL, NULL); }
static void nifm_signal(nifm_request *q) { if (q->changed) hle_signal_event_handle(q->changed); }
static void nifm_settle(nifm_request *q, int submitted) {
    int accepted = submitted && nifm_connected() ? 1 : 0, before = atomic_exchange(&q->submitted, accepted);
    atomic_fetch_add(&g_nifm_accepted, accepted - before);
    atomic_store(&q->hold, submitted);
    nifm_signal(q);
}
static Result nifm_state(sf_req *r) {
    nifm_request *q = r->state;
    int hold = 1;
    if (atomic_compare_exchange_strong(&q->hold, &hold, 0)) { nifm_signal(q); return put_u32(r, NIFM_ON_HOLD); }
    return put_u32(r, atomic_load(&q->submitted) ? NIFM_ACCEPTED : NIFM_FREE);
}
static Result nifm_result(sf_req *r) { nifm_request *q = r->state; return atomic_load(&q->submitted) ? RES_OK : NIFM_NO_CONNECTION; }
static Result nifm_events(sf_req *r) {   // the state changed, and one the host never fires
    nifm_request *q = r->state;
    if (q->changed) hle_close_event_handle(q->changed);
    r->out_copy = hle_new_event(&q->changed);
    r->out_copy2 = hle_new_event(NULL);
    return RES_OK;
}
static Result nifm_cancel(sf_req *r) { nifm_settle(r->state, 0); return RES_OK; }
static Result nifm_submit(sf_req *r) {
    nifm_request *q = r->state;
    if (!atomic_load(&q->submitted) || !nifm_connected()) nifm_settle(q, 1);
    return RES_OK;
}
SF_IFACE(nifm_request_commands, "nifm:req",
    CALL(0, nifm_state), CALL(1, nifm_result), CALL(2, nifm_events), CALL(3, nifm_cancel), CALL(4, nifm_submit), OKS(5, 20), FAILS(21, 21, NIFM_NO_APPLET), OKS(22, 26));
static void nifm_request_close(void *state) {
    nifm_request *q = state;
    atomic_fetch_sub(&g_nifm_accepted, atomic_load(&q->submitted));
    if (q->changed) hle_close_event_handle(q->changed);
    free(q);
}
static Result nifm_create_request(sf_req *r) {
    nifm_request *q = calloc(1, sizeof *q);
    if (!q) die("nifm: out of memory for a request");
    q->iface = &nifm_request_commands;
    r->out_move = sf_state_session(q, nifm_request_close);
    return RES_OK;
}
static Result nifm_client_id(sf_req *r) { static const uint32_t id = 1; return sf_fill(sf_out(r, 0), &id, sizeof id); }
static Result nifm_address(sf_req *r) {
    uint32_t ip = 0;
    if (!dm_net_enabled() || dm_nifm_primary(&ip)) return NIFM_NO_CONNECTION;
    return put_u32(r, ip);
}
static size_t nifm_ip_setting(uint8_t out[22]) {   // {u8 automatic, address, mask, gateway}, {u8 automatic, two name servers}; 0 when there is no connection
    uint32_t ip[5];
    if (!dm_net_enabled() || dm_nifm_config(&ip[0], &ip[1], &ip[2], &ip[3], &ip[4])) return 0;
    out[0] = out[13] = 1;
    memcpy(out + 1, ip, 12);
    memcpy(out + 14, ip + 3, 8);
    return 22;
}
static Result nifm_ip_config(sf_req *r) { uint8_t out[22]; return nifm_ip_setting(out) ? put(r, out, sizeof out) : (Result)NIFM_NO_CONNECTION; }
static Result nifm_profile(sf_req *r) {
    uint8_t out[0x17c] = {0};
    static const uint16_t mtu = 1400;
    if (!nifm_ip_setting(out)) return NIFM_NO_CONNECTION;
    memcpy(out + 0xc0, &mtu, 2);
    out[0xc2] = 1;                                 // the profile's ID
    memcpy(out + 0xd2, "Network", 8);
    out[0x113] = 1;                                // Wi-Fi
    out[0x114] = 1;                                // connects by itself
    return sf_fill(sf_out(r, 0), out, sizeof out);
}
static Result nifm_status(sf_req *r) {   // Wi-Fi, three bars, connected
    static const uint8_t status[3] = {1, 3, 4};
    return nifm_connected() ? put(r, status, sizeof status) : (Result)NIFM_NO_CONNECTION;
}
static Result nifm_wireless(sf_req *r) { return put_u32(r, dm_net_local_play() != 0); }
static Result nifm_any_accepted(sf_req *r) { return put_u32(r, atomic_load(&g_nifm_accepted) > 0); }
SF_IFACE(nifm_scan, "nifm:scan", OKS(0, 2), CALL(3, finished), OKS(4, 5));
SF_IFACE(nifm_temporary_profile, "nifm:prof", OKS(0, 2));
SF_IFACE(nifm_general, "nifm",
    CALL(1, nifm_client_id), OBJECT(2, nifm_scan), CALL(4, nifm_create_request), CALL(5, nifm_profile), OKS(6, 7), FAILS(8, 8, NIFM_NO_CONNECTION), OKS(9, 11), CALL(12, nifm_address), OK(13),
    OBJECT(14, nifm_temporary_profile), CALL(15, nifm_ip_config), OK(16), CALL(17, nifm_wireless), CALL(18, nifm_status), OKS(19, 20), CALL(21, nifm_any_accepted), CALL(22, nifm_any_accepted),
    OKS(23, 30), NEVER(31), OKS(32, 57));
SF_IFACE(nifm_service, "nifm:u", OBJECT_RANGE(4, 5, nifm_general));
SF_TABLE_SERVICE("nifm:u", nifm_service);

// ---------- ssl ----------
// A context or connection is its session's state, whose address is the key the TLS backend knows it by. Offline no connection is made, as for nn::ssl
typedef struct { const sf_iface *iface; uint32_t handed_over; } tls_object;
static uint32_t tls_u32(const sf_req *r, unsigned word) { uint32_t in[2] = {0}; args(r, in, sizeof in); return in[word]; }
static Result tls_put(sf_req *r, uint32_t result, uint32_t value) { return result ? result : put_u32(r, value); }
static Result tls_socket(sf_req *r) {
    // The client closes the descriptor it gets back once the connection is gone, so the backend must not: its own "do not close" is always on, and the client's (option 0) gives it -1
    tls_object *t = r->state;
    int32_t fd = (int32_t)tls_u32(r, 0);
    (void)dm_ssl_set_option(t, 0, 1);
    uint32_t result = dm_ssl_set_socket(t, fd);
    return tls_put(r, result, (uint32_t)(t->handed_over ? -1 : fd));
}
static Result tls_host(sf_req *r) { sf_span name = sf_in(r, 0); return dm_ssl_set_hostname(r->state, (const char *)name.p, (unsigned)name.size); }
static Result tls_set(sf_req *r) {
    int property = r->cmd == 2 ? DM_SSL_VERIFY_OPTIONS : r->cmd == 3 ? DM_SSL_IO_MODE : r->cmd == 17 ? DM_SSL_SESSION_CACHE : DM_SSL_IO_TIMEOUT;
    return dm_ssl_set_value(r->state, property, tls_u32(r, 0));
}
static Result tls_get(sf_req *r) {
    unsigned value = 0;
    int property = r->cmd == 6 ? DM_SSL_VERIFY_OPTIONS : r->cmd == 7 ? DM_SSL_IO_MODE : r->cmd == 18 ? DM_SSL_SESSION_CACHE : DM_SSL_IO_TIMEOUT;
    return tls_put(r, dm_ssl_get_value(r->state, property, &value), value);
}
static Result tls_get_socket(sf_req *r) { int fd = -1; uint32_t result = dm_ssl_get_socket(r->state, &fd); return tls_put(r, result, (uint32_t)fd); }
static Result tls_get_host(sf_req *r) {
    sf_span to = sf_out(r, 0);
    unsigned size = 0;
    uint32_t result = dm_ssl_get_hostname(r->state, (char *)to.p, &size, (unsigned)to.size);
    return tls_put(r, result, size);
}
static Result tls_handshake(sf_req *r) { return dm_ssl_handshake(r->state); }
static Result tls_handshake_certs(sf_req *r) {
    sf_span to = sf_out(r, 0);
    unsigned out[2] = {0, 0};
    uint32_t result = dm_ssl_handshake_certs(r->state, &out[0], &out[1], to.p, (unsigned)to.size, false);
    return result ? result : put(r, out, sizeof out);
}
static Result tls_read(sf_req *r) {
    sf_span to = sf_out(r, 0);
    int n = 0;
    uint32_t result = dm_ssl_read(r->state, to.p, &n, (unsigned)to.size, r->cmd == 13);
    return tls_put(r, result, (uint32_t)n);
}
static Result tls_write(sf_req *r) {
    sf_span from = sf_in(r, 0);
    int n = 0;
    uint32_t result = dm_ssl_write(r->state, from.p, &n, (unsigned)from.size);
    return tls_put(r, result, (uint32_t)n);
}
static Result tls_pending(sf_req *r) { int n = 0; uint32_t result = dm_ssl_pending(r->state, &n); return tls_put(r, result, (uint32_t)n); }
static Result tls_poll(sf_req *r) {
    unsigned events = tls_u32(r, 0), ready = 0;
    uint32_t result = dm_ssl_poll(r->state, &ready, &events, tls_u32(r, 1));
    return tls_put(r, result, ready);
}
static Result tls_verify_error(sf_req *r) { uint32_t error = 0, result = dm_ssl_last_error(r->state, &error, true); return result ? result : error; }
static Result tls_cert_size(sf_req *r) { unsigned size = 0; uint32_t result = dm_ssl_needed_cert_size(r->state, &size); return tls_put(r, result, size); }
static Result tls_set_option(sf_req *r) {   // {u8 value, u32 option}
    uint32_t value = tls_u32(r, 0) & 1, option = tls_u32(r, 1);
    if (option) return dm_ssl_set_option(r->state, (int)option, value);
    ((tls_object *)r->state)->handed_over = value;
    return RES_OK;
}
static Result tls_get_option(sf_req *r) {
    uint32_t option = tls_u32(r, 0);
    uint8_t value = (uint8_t)((tls_object *)r->state)->handed_over;
    uint32_t result = option ? dm_ssl_get_option(r->state, &value, (int)option) : 0;
    return tls_put(r, result, value);
}
static Result tls_cipher(sf_req *r) {
    sf_span to = sf_out(r, 0);
    return to.size < 0x48 ? (Result)DM_SSL_FAIL : dm_ssl_cipher_info(r->state, to.p);
}
static Result tls_set_alpn(sf_req *r) { sf_span from = sf_in(r, 0); return dm_ssl_set_alpn(r->state, from.p, (unsigned)from.size); }
static Result tls_get_alpn(sf_req *r) {
    sf_span to = sf_out(r, 0);
    unsigned out[2] = {0, 0};
    uint32_t result = dm_ssl_get_alpn(r->state, &out[0], to.p, &out[1], (unsigned)to.size);
    return result ? result : put(r, out, sizeof out);
}
// DTLS and SRTP (28, 29, 31 to 33) and session tickets have no backend on the host
SF_IFACE(tls_connection, "ssl:conn",
    CALL(0, tls_socket), CALL(1, tls_host), CALL(2, tls_set), CALL(3, tls_set), CALL(4, tls_get_socket), CALL(5, tls_get_host), CALL(6, tls_get), CALL(7, tls_get), CALL(8, tls_handshake),
    CALL(9, tls_handshake_certs), CALL(10, tls_read), CALL(11, tls_write), CALL(12, tls_pending), CALL(13, tls_read), CALL(14, tls_poll), CALL(15, tls_verify_error), CALL(16, tls_cert_size),
    CALL(17, tls_set), CALL(18, tls_get), OKS(19, 21), CALL(22, tls_set_option), CALL(23, tls_get_option), OK(24), CALL(25, tls_cipher), CALL(26, tls_set_alpn), CALL(27, tls_get_alpn),
    FAILS(28, 29, DM_SSL_FAIL), OK(30), FAILS(31, 33, DM_SSL_FAIL), CALL(34, tls_set), CALL(35, tls_get), FAILS(36, 37, DM_SSL_FAIL));
static void tls_connection_close(void *t) { (void)dm_ssl_connection_destroy(t); free(t); }
static void tls_context_close(void *t) { (void)dm_ssl_context_destroy(t); free(t); }
static tls_object *tls_new(const sf_iface *iface) {
    tls_object *t = calloc(1, sizeof *t);
    if (!t) die("ssl: out of memory for %s", iface->name);
    t->iface = iface;
    return t;
}
static Result tls_create_connection(sf_req *r) {
    tls_object *t = tls_new(&tls_connection);
    uint32_t result = dm_ssl_connection_create(t, r->state);
    if (result) { free(t); return result; }
    r->out_move = sf_state_session(t, tls_connection_close);
    return RES_OK;
}
static Result tls_import_server(sf_req *r) {
    sf_span from = sf_in(r, 0);
    uint64_t id = 0;
    uint32_t result = dm_ssl_import_server(r->state, &id, from.p, (unsigned)from.size, (int)tls_u32(r, 0));
    return result ? result : put_u64(r, id);
}
static Result tls_import_client(sf_req *r) {
    sf_span from = sf_in(r, 0), password = sf_in(r, 1);
    uint64_t id = 0;
    uint32_t result = dm_ssl_import_client(r->state, &id, from.p, (unsigned)from.size, (const char *)password.p, (unsigned)password.size);
    return result ? result : put_u64(r, id);
}
static Result tls_remove(sf_req *r) { uint64_t id = 0; args(r, &id, sizeof id); return dm_ssl_remove_pki(r->state, id); }
SF_IFACE(tls_context, "ssl:ctx",
    OKS(0, 1), CALL(2, tls_create_connection), OK(3), CALL(4, tls_import_server), CALL(5, tls_import_client), CALL(6, tls_remove), CALL(7, tls_remove), OKS(8, 9), FAILS(10, 13, DM_SSL_FAIL));
static Result tls_create_context(sf_req *r) {
    tls_object *t = tls_new(&tls_context);
    uint32_t result = dm_ssl_context_create(t, tls_u32(r, 0));
    if (result) { free(t); return result; }
    r->out_move = sf_state_session(t, tls_context_close);
    return RES_OK;
}
// The certificates of the console's store: the room server's authority when one is used, else none (nn::ssl::BuiltInManager, hle_net.c). An entry is {u32 ID, u32 status, u64 size, u64 offset}
static Result tls_builtin(sf_req *r) {
    sf_span ids = sf_in(r, 0), to = sf_out(r, 0);
    unsigned count = (unsigned)(ids.size / 4);
    void *list = NULL;
    if (!to.size) return DM_SSL_FAIL;
    dm_guest_write_prepare(to.p, to.size);
    if (!dm_online_enabled() || dm_online_builtin_certs(&list, to.p, (unsigned)to.size, count ? ids.p : NULL, count)) return DM_SSL_FAIL;
    uint32_t entries = count ? count : 1;
    for (uint32_t k = 0; k <= entries; k++) {
        uint64_t *at = (uint64_t *)((uint8_t *)list + k * 24 + 16);
        if (*at) *at -= (uint64_t)(uintptr_t)to.p;
    }
    return put_u32(r, entries);
}
static Result tls_builtin_size(sf_req *r) {
    uint32_t size = 0;
    return !dm_online_enabled() || dm_online_builtin_size(&size, (unsigned)(sf_in(r, 0).size / 4)) ? (Result)DM_SSL_FAIL : put_u32(r, size);
}
SF_IFACE(tls_service, "ssl",
    CALL(0, tls_create_context), OK(1), CALL(2, tls_builtin), CALL(3, tls_builtin_size), OKS(4, 9), FAILS(10, 10, DM_SSL_FAIL), OK(11));
SF_TABLE_SERVICE("ssl", tls_service);
