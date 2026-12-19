/* NetPulse-C test server: TCP (ping / download / upload) + UDP echo. */
#include "netpulse.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#define MAX_CLIENTS 64

static volatile sig_atomic_t g_run = 1;
static atomic_int g_active;
static np_sock g_udp = NP_BAD_SOCK;

typedef struct { np_sock s; char ip[INET_ADDRSTRLEN]; } Ctx;

static void on_sig(int sig) { (void)sig; g_run = 0; }

/* Echo `count` fixed-size messages (TCP latency test). */
static void serve_ping(np_sock s, uint32_t count, uint32_t size)
{
    uint8_t buf[1024];
    if (size < 8) size = 8;
    if (size > sizeof buf) size = sizeof buf;
    if (count > 10000) count = 10000;
    np_nodelay(s);
    for (uint32_t i = 0; i < count; i++) {
        if (np_recv_all(s, buf, size) || np_send_all(s, buf, size)) break;
    }
}

/* Stream data for `ms` milliseconds, then half-close so client sees EOF. */
static void serve_download(np_sock s, uint32_t ms)
{
    uint8_t *buf = (uint8_t *)malloc(NP_BUF_SIZE);
    if (!buf) return;
    np_fill_pattern(buf, NP_BUF_SIZE);
    if (ms > NP_MAX_SECS * 1000u) ms = NP_MAX_SECS * 1000u;

    uint64_t t0 = np_now_us(), lim = (uint64_t)ms * 1000u;
    while (np_now_us() - t0 < lim)
        if (np_send_all(s, buf, NP_BUF_SIZE)) break;

    shutdown(s, NP_SHUT_WR);
    np_set_timeout(s, 2000);
    (void)recv(s, (char *)buf, 1, 0);          /* wait for client to close */
    free(buf);
}

/* Sink data until EOF, answer with {bytes_hi, bytes_lo, elapsed_us, 0}. */
static void serve_upload(np_sock s)
{
    uint8_t *buf = (uint8_t *)malloc(NP_BUF_SIZE);
    if (!buf) return;
    uint64_t total = 0, t_first = 0, t_last = 0, begin = np_now_us();

    np_set_timeout(s, 10000);
    for (;;) {
        long n = (long)recv(s, (char *)buf, NP_BUF_SIZE, 0);
        if (n <= 0) break;
        t_last = np_now_us();
        if (!t_first) t_first = t_last;          /* first chunk = clock start */
        else total += (uint64_t)n;
        if (t_last - begin > (NP_MAX_SECS + 40) * 1000000ULL) break;
    }
    uint64_t el = t_last > t_first ? t_last - t_first : 1;
    if (el > 0xFFFFFFFFULL) el = 0xFFFFFFFFULL;

    uint8_t rep[16];
    np_put32(rep,      (uint32_t)(total >> 32));
    np_put32(rep + 4,  (uint32_t)(total & 0xFFFFFFFFu));
    np_put32(rep + 8,  (uint32_t)el);
    np_put32(rep + 12, 0);
    np_send_all(s, rep, sizeof rep);
    free(buf);
}

static void client_thread(void *arg)
{
    Ctx *c = (Ctx *)arg;
    uint8_t h[NP_HDR_LEN];

    np_set_timeout(c->s, 10000);
    if (np_recv_all(c->s, h, sizeof h) == 0 && np_get32(h) == NP_MAGIC) {
        uint32_t cmd = np_get32(h + 4), a = np_get32(h + 8), b = np_get32(h + 12);
        switch (cmd) {
        case CMD_TCP_PING: printf("[%s] TCP ping x%u\n", c->ip, a);          serve_ping(c->s, a, b); break;
        case CMD_DOWNLOAD: printf("[%s] download %u ms\n", c->ip, a);        serve_download(c->s, a); break;
        case CMD_UPLOAD:   printf("[%s] upload\n", c->ip);                   serve_upload(c->s); break;
        default: break;
        }
        fflush(stdout);
    }
    np_close(c->s);
    free(c);
    atomic_fetch_sub(&g_active, 1);
}

/* UDP echo loop: reflect valid probes unchanged (same size => no amplification). */
static void udp_loop(void *arg)
{
    (void)arg;
    uint8_t pkt[2048];
    struct sockaddr_storage sa;
    while (g_run) {
        socklen_t sl = sizeof sa;
        long n = (long)recvfrom(g_udp, (char *)pkt, sizeof pkt, 0, (struct sockaddr *)&sa, &sl);
        if (n >= NP_UDP_MIN && np_get32(pkt) == NP_MAGIC)
            sendto(g_udp, (const char *)pkt, (int)n, 0, (struct sockaddr *)&sa, sl);
    }
}

int server_run(int port)
{
    np_sock ls = socket(AF_INET, SOCK_STREAM, 0);
    g_udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (ls == NP_BAD_SOCK || g_udp == NP_BAD_SOCK) { fprintf(stderr, "socket() failed\n"); return 1; }

    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);

    if (bind(ls, (struct sockaddr *)&a, sizeof a) || bind(g_udp, (struct sockaddr *)&a, sizeof a)) {
        fprintf(stderr, "Cannot bind port %d (already in use?)\n", port);
        return 1;
    }
    if (listen(ls, 64)) { fprintf(stderr, "listen() failed\n"); return 1; }
    np_set_timeout(g_udp, 500);

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    np_thread_start(udp_loop, NULL);

    printf("NetPulse-C server listening on TCP+UDP port %d  (Ctrl+C to stop)\n", port);
    fflush(stdout);

    while (g_run) {
        if (!np_wait_readable(ls, 500)) continue;
        struct sockaddr_in ca;
        socklen_t cl = sizeof ca;
        np_sock c = accept(ls, (struct sockaddr *)&ca, &cl);
        if (c == NP_BAD_SOCK) continue;
        if (atomic_load(&g_active) >= MAX_CLIENTS) { np_close(c); continue; }

        Ctx *x = (Ctx *)malloc(sizeof *x);
        if (!x) { np_close(c); continue; }
        x->s = c;
        inet_ntop(AF_INET, &ca.sin_addr, x->ip, sizeof x->ip);
        atomic_fetch_add(&g_active, 1);
        if (np_thread_start(client_thread, x)) {
            atomic_fetch_sub(&g_active, 1);
            np_close(c);
            free(x);
        }
    }
    printf("\nServer stopped.\n");
    np_close(ls);
    np_close(g_udp);
    return 0;
}
