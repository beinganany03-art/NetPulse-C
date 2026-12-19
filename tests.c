/* Measurement engine: TCP latency, download, upload, UDP latency/loss/jitter. */
#include "netpulse.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* -------------------------- TCP latency (RTT) ------------------------- */
int test_tcp_latency(const char *host, int port, int count, Stats *out)
{
    np_sock s = np_connect(host, port, SOCK_STREAM);
    if (s == NP_BAD_SOCK) return -1;
    np_nodelay(s);
    np_set_timeout(s, 3000);

    enum { MSG = 32 };
    uint8_t h[NP_HDR_LEN], tx[MSG], rx[MSG];
    np_make_hdr(h, CMD_TCP_PING, (uint32_t)count, MSG);
    memset(tx, 0xA5, sizeof tx);

    Samples sm;
    samples_init(&sm);
    int rc = np_send_all(s, h, sizeof h);
    for (int i = 0; i < count && rc == 0; i++) {
        np_put32(tx, (uint32_t)i);
        uint64_t t0 = np_now_us();
        if (np_send_all(s, tx, MSG) || np_recv_all(s, rx, MSG)) { rc = -1; break; }
        samples_push(&sm, (double)(np_now_us() - t0) / 1000.0);
    }
    np_close(s);
    if (rc == 0 && sm.n) *out = samples_stats(&sm);
    else rc = -1;
    samples_free(&sm);
    return rc;
}

/* ------------------------ download / upload speed --------------------- */
static void bucket_flush(Samples *b, uint64_t *bs, uint64_t *bb, uint64_t now)
{
    samples_push(b, (double)(*bb) * 8.0 / (double)(now - *bs));   /* bits/us = Mbps */
    *bs = now;
    *bb = 0;
}

static void progress_line(int upload, double mbps, uint64_t el_us, int secs)
{
    printf("\r      %-8s %9.2f Mbps   [%2d/%d s]", upload ? "Upload" : "Download",
           mbps, (int)(el_us / 1000000u), secs);
    fflush(stdout);
}

int test_throughput(const char *host, int port, int upload, int secs,
                    ThroughputResult *r, int progress)
{
    memset(r, 0, sizeof *r);
    np_sock s = np_connect(host, port, SOCK_STREAM);
    if (s == NP_BAD_SOCK) return -1;

    uint8_t *buf = (uint8_t *)malloc(NP_BUF_SIZE);
    if (!buf) { np_close(s); return -1; }
    if (upload) np_fill_pattern(buf, NP_UP_CHUNK);

    uint8_t h[NP_HDR_LEN];
    np_make_hdr(h, upload ? CMD_UPLOAD : CMD_DOWNLOAD, (uint32_t)secs * 1000u, 0);
    np_set_timeout(s, 15000);

    Samples b;
    samples_init(&b);
    int rc = -1;
    if (np_send_all(s, h, sizeof h)) goto done;

    uint64_t t0 = np_now_us(), now = t0, bs = t0, bb = 0, total = 0;
    uint64_t lim = (uint64_t)secs * 1000000ULL;
    double srv_mbps = -1;

    if (!upload) {
        for (;;) {
            long n = (long)recv(s, (char *)buf, NP_BUF_SIZE, 0);
            if (n <= 0) break;
            now = np_now_us();
            total += (uint64_t)n;
            bb += (uint64_t)n;
            if (now - bs >= NP_BUCKET_US) {
                bucket_flush(&b, &bs, &bb, now);
                if (progress) progress_line(0, b.v[b.n - 1], now - t0, secs);
            }
            if (now - t0 > lim + 5000000ULL) break;       /* safety net */
        }
    } else {
        while (now - t0 < lim) {
            if (np_send_all(s, buf, NP_UP_CHUNK)) break;
            now = np_now_us();
            total += NP_UP_CHUNK;
            bb += NP_UP_CHUNK;
            if (now - bs >= NP_BUCKET_US) {
                bucket_flush(&b, &bs, &bb, now);
                if (progress) progress_line(1, b.v[b.n - 1], now - t0, secs);
            }
        }
        shutdown(s, NP_SHUT_WR);
        uint8_t rep[16];
        if (np_recv_all(s, rep, sizeof rep) == 0) {      /* server-side measurement */
            uint64_t sb = ((uint64_t)np_get32(rep) << 32) | np_get32(rep + 4);
            uint32_t su = np_get32(rep + 8);
            if (su > 0 && sb > 0) srv_mbps = (double)sb * 8.0 / (double)su;
        }
    }
    if (progress) printf("\r%70s\r", "");

    uint64_t el = now - t0;
    if (bb && now - bs >= 100000u) bucket_flush(&b, &bs, &bb, now);
    if (el == 0 || total == 0) goto done;

    r->bytes = total;
    r->secs = (double)el / 1e6;
    r->mbps = (upload && srv_mbps > 0) ? srv_mbps : (double)total * 8.0 / (double)el;

    /* Stability: 1 - coefficient of variation (skip TCP warm-up bucket). */
    if (b.n) {
        Samples w = b;
        if (w.n >= 4) { w.v++; w.n--; }
        Stats st = samples_stats(&w);
        r->peak = st.max;
        double cv = st.avg > 0 ? st.stddev / st.avg : 1.0;
        r->stability = 100.0 * (1.0 - cv);
        if (r->stability < 0) r->stability = 0;
        if (r->stability > 100) r->stability = 100;
    }
    rc = 0;
done:
    samples_free(&b);
    free(buf);
    np_close(s);
    return rc;
}

/* ---------------- UDP probe: latency + jitter + packet loss ----------- */
void probe_free(ProbeResult *p) { free(p->series); p->series = NULL; }

int test_udp_probe(const char *host, int port, int size, int count,
                   int interval_ms, int timeout_ms, ProbeResult *r)
{
    memset(r, 0, sizeof *r);
    if (size < NP_UDP_MIN) size = NP_UDP_MIN;
    if (size > NP_UDP_MAX) size = NP_UDP_MAX;
    np_sock s = np_connect(host, port, SOCK_DGRAM);
    if (s == NP_BAD_SOCK) return -1;

    uint8_t *tx = (uint8_t *)malloc((size_t)size * 2);   /* tx + rx in one block */
    r->series = (double *)malloc((size_t)count * sizeof(double));
    if (!tx || !r->series) { free(tx); probe_free(r); np_close(s); return -1; }
    uint8_t *rx = tx + size;
    np_fill_pattern(tx, (size_t)size);
    np_put32(tx, NP_MAGIC);

    Samples sm;
    samples_init(&sm);
    double jsum = 0, prev = -1;
    int jn = 0;
    r->size = size;

    for (int i = 0; i < count; i++) {
        np_put32(tx + 4, (uint32_t)i);
        uint64_t t0 = np_now_us(), deadline = t0 + (uint64_t)timeout_ms * 1000u;
        double rtt = -1;
        r->sent++;
        if ((long)send(s, (const char *)tx, (int)size, 0) == size) {
            for (;;) {
                uint64_t now = np_now_us();
                if (now >= deadline) break;
                if (!np_wait_readable(s, (int)((deadline - now + 999) / 1000))) break;
                long n = (long)recv(s, (char *)rx, size, 0);
                if (n < 0) break;                                  /* ICMP unreachable */
                if (n == size && np_get32(rx) == NP_MAGIC && np_get32(rx + 4) == (uint32_t)i) {
                    rtt = (double)(np_now_us() - t0) / 1000.0;
                    break;
                }                                                  /* else: stale reply */
            }
        }
        r->series[i] = rtt;
        if (rtt >= 0) {
            r->recv++;
            samples_push(&sm, rtt);
            if (prev >= 0) { jsum += fabs(rtt - prev); jn++; }
            prev = rtt;
        }
        uint64_t spent = np_now_us() - t0;
        if (i + 1 < count && spent < (uint64_t)interval_ms * 1000u)
            np_sleep_ms((unsigned)(((uint64_t)interval_ms * 1000u - spent) / 1000u));
    }
    r->loss_pct = 100.0 * (double)(r->sent - r->recv) / (double)r->sent;
    r->jitter = jn ? jsum / jn : -1;
    if (sm.n) r->rtt = samples_stats(&sm);
    samples_free(&sm);
    free(tx);
    np_close(s);
    return 0;
}

/* ---------------------------- test orchestrator ----------------------- */
int run_suite(const Opts *o)
{
    static const int sizes[NP_NSIZES] = { 64, 512, 1400 };
    Record r;
    Detail d;
    record_init(&r);
    memset(&d, 0, sizeof d);
    r.ts = time(NULL);
    snprintf(r.server, sizeof r.server, "%.50s:%d", o->host, o->port);

    printf("\n  NetPulse-C  ->  %s\n  ---------------------------------------------\n", r.server);

    if (o->mask & M_TCP) {
        printf("  [*] TCP latency (%d pings)...", o->count);
        fflush(stdout);
        if (test_tcp_latency(o->host, o->port, o->count, &d.tcp)) {
            printf(" FAILED\n\n  Cannot reach server. Start it with:  netpulse server -p %d\n\n", o->port);
            return 1;
        }
        d.have_tcp = 1;
        r.tcp_min = d.tcp.min; r.tcp_avg = d.tcp.avg; r.tcp_max = d.tcp.max;
        printf(" %.2f ms avg\n", d.tcp.avg);
    }

    if (o->mask & M_UDP) {
        Samples pool;
        samples_init(&pool);
        double jsum = 0;
        int jn = 0, sent = 0, recv = 0;
        for (int k = 0; k < NP_NSIZES; k++) {
            printf("  [*] UDP probe %4d B x%d...", sizes[k], o->count);
            fflush(stdout);
            ProbeResult *p = &d.probe[k];
            if (test_udp_probe(o->host, o->port, sizes[k], o->count, 20, 500, p)) {
                printf(" FAILED\n");
                samples_free(&pool);
                return 1;
            }
            d.nprobe++;
            sent += p->sent;
            recv += p->recv;
            for (int i = 0; i < p->sent; i++) if (p->series[i] >= 0) samples_push(&pool, p->series[i]);
            if (p->jitter >= 0) { jsum += p->jitter; jn++; }
            printf(" loss %.1f%%\n", p->loss_pct);
            if (p->recv == 0) break;           /* UDP blocked: don't waste time */
        }
        d.have_udp = 1;
        r.loss = 100.0 * (double)(sent - recv) / (double)sent;
        if (pool.n) {
            d.udp = samples_stats(&pool);
            r.udp_min = d.udp.min; r.udp_avg = d.udp.avg; r.udp_max = d.udp.max;
        }
        if (jn) r.jitter = jsum / jn;
        samples_free(&pool);
    }

    double stab = 0;
    int ns = 0;
    if (o->mask & M_DOWN) {
        printf("  [*] Download test (%d s)\n", o->secs);
        if (test_throughput(o->host, o->port, 0, o->secs, &d.down, 1)) {
            printf("      FAILED\n\n  Cannot reach server.\n\n");
            return 1;
        }
        d.have_down = 1; r.dl = d.down.mbps;
        stab += d.down.stability; ns++;
        printf("      Download %.2f Mbps\n", r.dl);
    }
    if (o->mask & M_UP) {
        printf("  [*] Upload test (%d s)\n", o->secs);
        if (test_throughput(o->host, o->port, 1, o->secs, &d.up, 1)) {
            printf("      FAILED\n\n  Cannot reach server.\n\n");
            return 1;
        }
        d.have_up = 1; r.ul = d.up.mbps;
        stab += d.up.stability; ns++;
        printf("      Upload   %.2f Mbps\n", r.ul);
    }
    if (ns) r.stability = stab / ns;

    compute_score(&r);
    print_report(&r, &d);

    if (o->save) {
        if (hist_append(&r) == 0) printf("  Saved to %s\n\n", hist_path());
        else printf("  (could not write %s)\n\n", hist_path());
    }
    for (int k = 0; k < d.nprobe; k++) probe_free(&d.probe[k]);
    return 0;
}
