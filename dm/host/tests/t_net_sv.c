// The network services by name (hle_net_sv.c): HIPC requests on host sessions, answered by the real socket code (hle_net.c, hle_net_backend.c, hle_net_resolve.c) on loopback sockets, and by a
// recorded TLS backend. Runs offline, and with --lan on the transport
#include "../hle_net.c"
#include "../hle_sf.c"
#include "../hle_net_sv.c"
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

__thread _Atomic int dm_host_work;
void dm_guest_sleep_ns(int64_t ns) { struct timespec ts = {ns / 1000000000, ns % 1000000000}; nanosleep(&ts, NULL); }
void dm_guest_cond_wait_ns(pthread_cond_t *c, pthread_mutex_t *m, int64_t ns) { struct timespec ts = {ns / 1000000000, ns % 1000000000}; pthread_cond_timedwait_relative_np(c, m, &ts); }
uint64_t guest_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec; }
int dm_detclock_enabled(void) { return 0; }
void dm_thread_native_wait(int entering) { (void)entering; }
void dm_guest_write_prepare(void *addr, size_t len) { (void)addr; (void)len; }
void *guest_sym(const char *name) { (void)name; return NULL; }
static int g_events, g_closed;
static uint32_t g_signalled;
uint32_t hle_new_event(uint32_t *write_end) { g_events++; if (write_end) *write_end = 0x2000 + (uint32_t)g_events; return 0x1000 + (uint32_t)g_events; }
int hle_signal_event_handle(uint32_t h) { g_signalled = h; return 1; }
void hle_close_event_handle(uint32_t h) { (void)h; g_closed++; }

// The TLS backend: what it was asked, and fixed answers
static struct { int contexts, connections, socket, keep, option, value, property; char host[32]; } g_tls;
static int g_tls_on;
uint32_t dm_ssl_context_create(void *o, unsigned v) { (void)o; g_tls.contexts++; g_tls.value = (int)v; return 0; }
uint32_t dm_ssl_context_destroy(void *o) { (void)o; g_tls.contexts--; return 0; }
uint32_t dm_ssl_context_id(void *o, uint64_t *out) { (void)o; *out = 1; return 0; }
uint32_t dm_ssl_import_server(void *o, uint64_t *id, const void *b, unsigned n, int f) { (void)o; (void)b; *id = n * 10 + (unsigned)f; return 0; }
uint32_t dm_ssl_import_client(void *o, uint64_t *id, const void *b, unsigned n, const char *p, unsigned pn) { (void)o; (void)b; (void)p; *id = n * 10 + pn; return 0; }
uint32_t dm_ssl_remove_pki(void *o, uint64_t id) { (void)o; return id == 41 ? 0 : DM_SSL_FAIL; }
uint32_t dm_ssl_connection_create(void *o, void *c) { (void)o; (void)c; if (!g_tls_on) return DM_SSL_FAIL; g_tls.connections++; return 0; }
uint32_t dm_ssl_connection_destroy(void *o) { (void)o; g_tls.connections--; return 0; }
uint32_t dm_ssl_connection_id(void *o, uint64_t *out, bool c) { (void)o; (void)c; *out = 1; return 0; }
uint32_t dm_ssl_set_socket(void *o, int s) { (void)o; g_tls.socket = s; return 0; }
uint32_t dm_ssl_get_socket(void *o, int *out) { (void)o; *out = g_tls.socket; return 0; }
uint32_t dm_ssl_set_hostname(void *o, const char *n, unsigned s) { (void)o; snprintf(g_tls.host, sizeof g_tls.host, "%.*s", (int)s, n); return 0; }
uint32_t dm_ssl_get_hostname(void *o, char *out, unsigned *s, unsigned cap) { (void)o; snprintf(out, cap, "%s", g_tls.host); *s = (unsigned)strlen(g_tls.host); return 0; }
uint32_t dm_ssl_set_value(void *o, int p, unsigned v) { (void)o; g_tls.property = p; g_tls.value = (int)v; return 0; }
uint32_t dm_ssl_get_value(void *o, int p, unsigned *out) { (void)o; *out = p == g_tls.property ? (unsigned)g_tls.value : 99; return 0; }
uint32_t dm_ssl_set_option(void *o, int k, unsigned v) { (void)o; if (!k) g_tls.keep = (int)v; else { g_tls.option = k; g_tls.value = (int)v; } return 0; }
uint32_t dm_ssl_get_option(void *o, void *out, int k) { (void)o; *(uint8_t *)out = k == g_tls.option; return 0; }
uint32_t dm_ssl_handshake(void *o) { (void)o; return DM_SSL_WOULD_BLOCK; }
uint32_t dm_ssl_handshake_certs(void *o, unsigned *s, unsigned *c, void *b, unsigned cap, bool reg) { (void)o; (void)b; (void)reg; *s = cap; *c = 2; return 0; }
uint32_t dm_ssl_set_cert_buffer(void *o, void *b, unsigned c) { (void)o; (void)b; (void)c; return 0; }
uint32_t dm_ssl_needed_cert_size(void *o, unsigned *out) { (void)o; *out = 77; return 0; }
uint32_t dm_ssl_cipher_info(void *o, void *out) { (void)o; memcpy(out, "cipher", 7); return 0; }
uint32_t dm_ssl_read(void *o, void *b, int *out, unsigned cap, bool peek) { (void)o; (void)cap; memcpy(b, peek ? "peek" : "read", 4); *out = 4; return 0; }
uint32_t dm_ssl_write(void *o, const void *b, int *out, unsigned s) { (void)o; (void)b; *out = (int)s; return 0; }
uint32_t dm_ssl_pending(void *o, int *out) { (void)o; *out = 3; return 0; }
uint32_t dm_ssl_poll(void *o, unsigned *out, const unsigned *e, unsigned ms) { (void)o; *out = *e & ms; return 0; }
uint32_t dm_ssl_last_error(void *o, uint32_t *out, bool v) { (void)o; *out = v ? 0x1234 : 0; return 0; }
uint32_t dm_ssl_set_alpn(void *o, const uint8_t *d, unsigned s) { (void)o; (void)d; g_tls.value = (int)s; return 0; }
uint32_t dm_ssl_get_alpn(void *o, unsigned *st, uint8_t *b, unsigned *s, unsigned cap) { (void)o; (void)cap; *st = 1; *s = 2; memcpy(b, "h2", 2); return 0; }
uint32_t dm_ssl_cert_detail(void *out, const void *b, unsigned i) { (void)out; (void)b; (void)i; return 0; }

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)

// One request: raw arguments, input buffers (mapped, A descriptors) and output buffers (B descriptors); the answer's raw data and handles
typedef struct { void *p; size_t n; } buf;
typedef struct { Result result; int32_t w[16]; uint32_t copy[2], move; } answer;
static answer ask_(uint32_t h, unsigned cmd, const void *in, size_t in_size, const buf *a, unsigned na, const buf *b, unsigned nb) {
    static __thread uint32_t m[0x40] __attribute__((aligned(16)));
    memset(m, 0, sizeof m);
    m[0] = 4 | na << 20 | nb << 24;
    uint32_t *p = m + 2;
    for (unsigned k = 0; k < na + nb; k++, p += 3) {
        const buf *d = k < na ? &a[k] : &b[k - na];
        uint64_t at = (uintptr_t)d->p;
        p[0] = (uint32_t)d->n; p[1] = (uint32_t)at; p[2] = (uint32_t)(at >> 36 & 0x3fffff) << 2 | (uint32_t)(at >> 32 & 15) << 28;
    }
    unsigned data = (unsigned)(p - m), cmif = (data + 3) & ~3u;
    m[1] = cmif - data + 4 + (unsigned)(in_size + 3) / 4;
    m[cmif] = 0x49434653; m[cmif + 2] = cmd;
    if (in_size) memcpy(m + cmif + 4, in, in_size);
    answer r = {0};
    r.result = h_sf_Send(h, m, sizeof m);
    if (r.result) return r;
    unsigned out = 4;
    if (m[1] >> 31) {
        unsigned copies = m[2] >> 1 & 15, moves = m[2] >> 5 & 15;
        for (unsigned k = 0; k < copies && k < 2; k++) r.copy[k] = m[3 + k];
        if (moves) r.move = m[3 + copies];
        out = (3 + copies + moves + 3) & ~3u;
    }
    CHECK(m[out] == 0x4f434653, "the answer's header is where its handles leave it");
    r.result = m[out + 2];
    memcpy(r.w, m + out + 4, sizeof r.w);
    return r;
}
#include "sf_table_check.h"
#define IN(...) (const int32_t[]){__VA_ARGS__}, sizeof((const int32_t[]){__VA_ARGS__})
#define BUFS(...) (const buf[]){__VA_ARGS__}, sizeof((const buf[]){__VA_ARGS__}) / sizeof(buf)
#define NONE NULL, 0
static uint32_t open_service(const char *name) { uint32_t h = 0; CHECK(!h_sf_Connect(&h, name) && h, name); return h; }

static void sockets(int lan) {
    uint32_t h = open_service("bsd:u");
    answer r = ask_(h, 0, NONE, NONE, NONE);
    CHECK(!r.result && !r.w[0], "a client registers");
    int fd[2];
    uint8_t name[2][16];
    for (int k = 0; k < 2; k++) {
        fd[k] = ask_(h, 2, IN(2, 2, 17), NONE, NONE).w[0];
        const uint8_t any[16] = {16, 2, 0, 0, 127, 0, 0, 1};
        r = ask_(h, 13, IN(fd[k]), BUFS({(void *)any, 16}), NONE);
        CHECK(fd[k] >= 0 && !r.w[0] && !r.w[1], "a datagram socket is made and bound");
        r = ask_(h, 16, IN(fd[k]), NONE, BUFS({name[k], 16}));
        CHECK(!r.w[0] && r.w[2] == 16 && name[k][1] == 2 && (name[k][2] || name[k][3]), "and tells the port it got");
    }
    CHECK(dm_net_owns(fd[0]) == lan, "a socket is the transport's in network mode, the local service's offline");
    char data[64] = {0};
    uint8_t from[16];
    r = ask_(h, 11, IN(fd[0], 0), BUFS({"ping", 4}, {name[1], 16}), NONE);
    CHECK(r.w[0] == 4 && !r.w[1], "SendTo sends a datagram");
    struct { int32_t fd; int16_t events, revents; } poll_in = {fd[1], 1, 0}, poll_out = {0};
    r = ask_(h, 6, IN(1, 1000), BUFS({&poll_in, 8}), BUFS({&poll_out, 8}));
    CHECK(r.w[0] == 1 && poll_out.fd == fd[1] && poll_out.revents & 1 && !poll_in.revents, "Poll answers in the output buffer");
    uint64_t want[16] = {0}, got[16] = {0};
    want[fd[1] >> 6] |= 1ull << (fd[1] & 63);
    r = ask_(h, 5, IN(fd[1] + 1, 0, 1, 0, 0, 0, 0), BUFS({want, 128}), BUFS({got, 128}));
    CHECK(r.w[0] == 1 && !memcmp(want, got, 128), "Select answers the ready set");
    r = ask_(h, 9, IN(fd[1], 0), NONE, BUFS({data, sizeof data}, {from, 16}));
    CHECK(r.w[0] == 4 && r.w[2] == 16 && !memcmp(data, "ping", 4) && !memcmp(from + 2, name[0] + 2, 2), "RecvFrom gets it with its sender");
    r = ask_(h, 8, IN(fd[1], 0x80), NONE, BUFS({data, sizeof data}));
    CHECK(r.w[0] == -1 && r.w[1] == 11, "an empty socket is -1 with EAGAIN beside it, not a failed command");
    CHECK(ask_(h, 20, IN(fd[1], 4, 0x800), NONE, NONE).w[0] == 0 && ask_(h, 20, IN(fd[1], 3, 0), NONE, NONE).w[0] & 0x800, "Fcntl keeps O_NONBLOCK");
    ask_(h, 20, IN(fd[1], 4, 0), NONE, NONE);
    int32_t type = 0;
    r = ask_(h, 17, IN(fd[0], 0xffff, 0x1008), NONE, BUFS({&type, 4}));
    CHECK(!r.w[0] && r.w[2] == 4 && type == 2, "GetSockOpt reads the socket's type");
    // Two datagrams in one buffer each way: {byte}, per message {name}, {pieces}, {control}, flags, length
    uint8_t batch[256], *p = batch;
    #define PUT(v, n) do { uint64_t v_ = (v); memcpy(p, &v_, n); p += (n); } while (0)
    PUT(8, 1);
    for (int k = 0; k < 2; k++) { PUT(16, 4); memcpy(p, name[1], 16); p += 16; PUT(2, 4); PUT(2, 8); memcpy(p, k ? "cd" : "ab", 2); p += 2; PUT(1, 8); PUT('!' , 1); PUT(0, 4); PUT(0, 4); PUT(0, 4); }
    r = ask_(h, 30, IN(fd[0], 2, 0), NONE, BUFS({batch, (size_t)(p - batch)}));
    uint32_t sent; memcpy(&sent, p - 4, 4);
    CHECK(r.w[0] == 2 && sent == 3, "SendMMsg sends every message and writes its length");
    p = batch; memset(batch, 0, sizeof batch);
    PUT(8, 1);
    uint8_t *piece[2];
    for (int k = 0; k < 2; k++) { PUT(0, 4); PUT(2, 4); PUT(1, 8); piece[k] = p; p += 1; PUT(8, 8); p += 8; PUT(0, 4); PUT(0, 4); PUT(0, 4); }
    r = ask_(h, 29, IN(fd[1], 2, 0, 0, 0, 0, 0, 0), NONE, BUFS({batch, (size_t)(p - batch)}));
    CHECK(r.w[0] == 2 && piece[0][0] == 'a' && !memcmp(piece[0] + 9, "b!", 2) && piece[1][0] == 'c' && !memcmp(piece[1] + 9, "d!", 2), "RecvMMsg scatters each message over its pieces");
    r = ask_(h, 30, IN(fd[0], 2, 0), NONE, BUFS({batch, 20}));
    CHECK(r.w[0] == -1 && r.w[1] == BSD_EFAULT, "a batch cut short is EFAULT and reads nothing past its end");
    int event = ask_(h, 31, IN(0, 0, 7, 0), NONE, NONE).w[0];
    uint64_t count = 0;
    r = ask_(h, 25, IN(event), NONE, BUFS({&count, 8}));
    CHECK(event >= 0 && r.w[0] == 8 && count == 7, "an EventFd counts from its initial value");
    CHECK(ask_(h, 27, IN(fd[0], 0, 0, 0), NONE, NONE).w[1] == BSD_EPERM && ask_(h, 4, IN(0), BUFS({"/dev/bpf", 9}), NONE).w[1] == BSD_ENOENT, "what the system's client alone may do is refused");
    for (int k = 0; k < 2; k++) CHECK(!ask_(h, 26, IN(fd[k]), NONE, NONE).w[0], "Close");
    CHECK(ask_(h, 26, IN(fd[0]), NONE, NONE).w[1] == (lan ? 9 : 100), "closed twice fails, with the network's own number offline");
    h_sf_Close(h);
    uint32_t config = open_service("bsdcfg");
    r = ask_(config, 1, NONE, NONE, NONE);
    CHECK(!r.result && r.copy[0] && g_signalled == 0x2000 + (r.copy[0] - 0x1000), "SetIfUpWithEvent is over when it returns");
    h_sf_Close(config);
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void names(int lan) {
    uint32_t h = open_service("sfdnsres");
    uint8_t out[512];
    answer r = ask_(h, 2, IN(1, 0, 0, 0), BUFS({"10.1.2.3", 9}), BUFS({out, sizeof out}));
    CHECK(!r.w[0] && !r.w[1] && r.w[2] == 9 + 4 + 4 + 4 + 4, "an address literal resolves: {h_errno, errno, size}");
    CHECK(!strcmp((char *)out, "10.1.2.3") && !be32(out + 9) && out[14] == 2 && out[16] == 4 && be32(out + 17) == 1 && out[21] == 3 && out[24] == 10, "the hostent has its name, no alias, and one address with its bytes turned");
    r = ask_(h, 10, IN(1, 0, 0, 0), BUFS({"10.1.2.3", 9}), BUFS({out, sizeof out}));
    CHECK(r.w[0] == 25 && !r.w[1] && !r.w[2], "with options the size comes first");
    r = ask_(h, 2, IN(1, 0, 0, 0), BUFS({"10.1.2.3", 9}), BUFS({out, 20}));
    CHECK(r.w[0] == HOST_INTERNAL && !r.w[2], "a buffer too small is an internal error, not a cut answer");
    r = ask_(h, 2, IN(1, 0, 0, 0), BUFS({"no.invalid", 11}), BUFS({out, sizeof out}));
    CHECK(r.w[0] == HOST_TRY_AGAIN && r.w[1] && !r.w[2], "without a network a name does not resolve");
    r = ask_(h, 5, IN(8), NONE, BUFS({out, sizeof out}));
    CHECK(!r.result && !strcmp((char *)out, dm_net_gai_strerror(8)), "an EAI code has its text");
    uint8_t hints[28] = {0xbe, 0xef, 0xca, 0xfe, 0, 0, 0, 4, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 6};
    r = ask_(h, 6, IN(1, 0, 0, 0), BUFS({"127.0.0.1", 10}, {"8080", 5}, {hints, sizeof hints}), BUFS({out, sizeof out}));
    if (lan) {
        CHECK(!r.w[1] && r.w[2] == 24 + 16 + 1 + 4 && be32(out) == 0xbeefcafe && be32(out + 12) == 1 && be32(out + 20) == 16, "GetAddrInfo answers one stream address for the hints");
        CHECK(out[24] == 16 && out[25] == 2 && (out[26] | out[27] << 8) == 8080 && out[28] == 1 && out[31] == 127 && !be32(out + 41), "its port and address have their bytes turned, and the chain ends");
    } else CHECK(r.w[1] == 4 && !r.w[2], "offline GetAddrInfo is EAI_FAIL, as the function answers");
    const uint8_t address[16] = {16, 2, 0x1f, 0x90, 192, 168, 0, 9};
    char host[32], port[8];
    r = ask_(h, 7, IN(0, 0, 0, 0), BUFS({(void *)address, 16}), BUFS({host, sizeof host}, {port, sizeof port}));
    CHECK(!r.w[1] && !strcmp(host, "192.168.0.9") && !strcmp(port, "8080"), "GetNameInfo gives the numbers");
    CHECK(!ask_(h, 8, IN(0, 0), NONE, NONE).result && !ask_(h, 9, IN(0, 0, 0, 0), NONE, NONE).result, "cancelling nothing succeeds");
    h_sf_Close(h);
}

static void connection(int lan) {
    uint32_t h = open_service("nifm:u"), service = ask_(h, 5, IN(0, 0), NONE, NONE).move;
    CHECK(service != 0, "the general service opens");
    int online = lan && !dm_net_ipconfig(NULL, NULL);   // a runner may have no interface
    uint32_t request = ask_(service, 4, IN(2), NONE, NONE).move;
    answer r = ask_(request, 2, NONE, NONE, NONE);
    CHECK(r.copy[0] && r.copy[1] && r.copy[0] != r.copy[1], "a request gives two events in one answer");
    CHECK(ask_(request, 0, NONE, NONE, NONE).w[0] == NIFM_FREE, "it is free before it is submitted");
    g_signalled = 0;
    CHECK(!ask_(request, 4, NONE, NONE, NONE).result && g_signalled, "submitting it signals its state");
    g_signalled = 0;
    CHECK(ask_(request, 0, NONE, NONE, NONE).w[0] == NIFM_ON_HOLD && g_signalled, "the first look finds it on hold and is told to look again");
    CHECK(ask_(request, 0, NONE, NONE, NONE).w[0] == (online ? NIFM_ACCEPTED : NIFM_FREE), "then it is settled");
    CHECK(ask_(request, 1, NONE, NONE, NONE).result == (online ? 0 : (Result)NIFM_NO_CONNECTION), "and says why it was refused");
    CHECK(ask_(service, 21, NONE, NONE, NONE).w[0] == online, "an accepted request counts for the console");
    uint32_t ip = 0;
    if (online) dm_nifm_primary(&ip);
    r = ask_(service, 12, NONE, NONE, NONE);
    CHECK(online ? !r.result && (uint32_t)r.w[0] == ip : r.result == NIFM_NO_CONNECTION, "the address is the host's");
    r = ask_(service, 15, NONE, NONE, NONE);
    CHECK(online ? !r.result && !memcmp((uint8_t *)r.w + 1, &ip, 4) : r.result == NIFM_NO_CONNECTION, "and so is the configuration");
    int closed = g_closed;
    h_sf_Close(request);
    CHECK(g_closed == closed + 1 && !ask_(service, 21, NONE, NONE, NONE).w[0], "a closed request gives up its event and its place");
    h_sf_Close(service); h_sf_Close(h);
}

static void tls(void) {
    uint32_t h = open_service("ssl"), context = ask_(h, 0, IN(4, 0, 0, 0), NONE, NONE).move;
    CHECK(context && g_tls.contexts == 1 && g_tls.value == 4, "a context is made for the version asked");
    CHECK(ask_(context, 4, IN(1), BUFS({"cert", 4}), NONE).w[0] == 41 && !ask_(context, 6, IN(41, 0), NONE, NONE).result, "a certificate is imported and removed by its ID");
    CHECK(ask_(context, 2, NONE, NONE, NONE).result == DM_SSL_FAIL && !g_tls.connections, "offline no connection is made");
    g_tls_on = 1;
    uint32_t c = ask_(context, 2, NONE, NONE, NONE).move;
    CHECK(c && g_tls.connections == 1, "online one is");
    CHECK(ask_(c, 0, IN(70), NONE, NONE).w[0] == 70 && g_tls.socket == 70 && g_tls.keep == 1, "the client gets its descriptor back to close, and the backend leaves it open");
    CHECK(!ask_(c, 1, NONE, BUFS({"a.example", 9}), NONE).result && !strcmp(g_tls.host, "a.example"), "the host name");
    char text[0x48] = {0};
    CHECK(ask_(c, 5, NONE, NONE, BUFS({text, sizeof text})).w[0] == 9 && !strcmp(text, "a.example"), "is read back");
    CHECK(!ask_(c, 2, IN(3), NONE, NONE).result && ask_(c, 6, NONE, NONE, NONE).w[0] == 3 && ask_(c, 7, NONE, NONE, NONE).w[0] == 99, "a setting is read back by its own command");
    CHECK(ask_(c, 8, NONE, NONE, NONE).result == DM_SSL_WOULD_BLOCK, "a handshake's result is the command's");
    CHECK(ask_(c, 9, NONE, NONE, BUFS({text, sizeof text})).w[1] == 2, "the server's certificates");
    CHECK(ask_(c, 11, NONE, BUFS({"hello", 5}), NONE).w[0] == 5 && ask_(c, 10, NONE, NONE, BUFS({text, 8})).w[0] == 4 && !memcmp(text, "read", 4), "Write and Read count bytes");
    CHECK(ask_(c, 13, NONE, NONE, BUFS({text, 8})).w[0] == 4 && !memcmp(text, "peek", 4) && ask_(c, 12, NONE, NONE, NONE).w[0] == 3, "Peek and Pending");
    CHECK(ask_(c, 14, IN(3, 1), NONE, NONE).w[0] == 1 && ask_(c, 15, NONE, NONE, NONE).result == 0x1234, "Poll, and the certificate's error");
    CHECK(!ask_(c, 22, IN(1, 0), NONE, NONE).result && ask_(c, 23, IN(0), NONE, NONE).w[0] == 1 && ask_(c, 0, IN(71), NONE, NONE).w[0] == -1, "a client that keeps its descriptor gets -1");
    CHECK(!ask_(c, 22, IN(1, 3), NONE, NONE).result && g_tls.option == 3 && g_tls.value == 1, "an option is {value, option}");
    answer r = ask_(c, 27, NONE, NONE, BUFS({text, sizeof text}));
    CHECK(r.w[0] == 1 && r.w[1] == 2 && !memcmp(text, "h2", 2), "the protocol agreed on");
    h_sf_Close(c); h_sf_Close(context); h_sf_Close(h);
    CHECK(!g_tls.connections && !g_tls.contexts, "closing the sessions ends what they stood for");
}

int main(int argc, char **argv) {
    alarm(20);
    int lan = argc > 1 && !strcmp(argv[1], "--lan");
    if (lan) setenv("DM_NETWORK", "lan", 1); else unsetenv("DM_NETWORK");
    unsigned long n;
    const sf_service_ent *services = sf_registered(&n);
    unsigned tables = 0;
    for (unsigned long k = 0; k < n; k++) if (services[k].iface) { tables++; check_table(services[k].iface, 0); }
    CHECK(tables == 5, "the network services have tables");
    sockets(lan);
    names(lan);
    connection(lan);
    tls();
    printf("t_net_sv%s: %d checks, %d failed\n", lan ? " (--lan)" : "", checks, failed);
    return failed != 0;
}
