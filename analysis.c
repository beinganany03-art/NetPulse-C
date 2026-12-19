/* Analysis engine: quality score, rule-based diagnosis, ASCII report. */
#include "netpulse.h"
#include <string.h>
#include <math.h>

#define H(x) ((x) >= 0)

void record_init(Record *r)
{
    memset(r, 0, sizeof *r);
    r->dl = r->ul = r->stability = -1;
    r->tcp_min = r->tcp_avg = r->tcp_max = -1;
    r->udp_min = r->udp_avg = r->udp_max = -1;
    r->jitter = r->loss = -1;
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* lower-is-better metric: 100 at `good`, 0 at `bad`, linear between */
static double lin_down(double v, double good, double bad)
{
    if (v <= good) return 100;
    if (v >= bad) return 0;
    return 100.0 * (bad - v) / (bad - good);
}

/* higher-is-better, log scale: 0 at `lo`, 100 at `hi` */
static double log_up(double v, double lo, double hi)
{
    if (v <= lo) return 0;
    if (v >= hi) return 100;
    return 100.0 * log(v / lo) / log(hi / lo);
}

/* Weighted score (0-100) over whichever metrics were actually measured. */
int compute_score(Record *r)
{
    double sum = 0, w = 0;
    double lat = H(r->udp_avg) ? r->udp_avg : r->tcp_avg;
    if (H(lat))        { sum += 20 * lin_down(lat, 20, 250);      w += 20; }
    if (H(r->jitter))  { sum += 15 * lin_down(r->jitter, 2, 40);  w += 15; }
    if (H(r->loss))    { sum += 25 * lin_down(r->loss, 0, 5);     w += 25; }
    if (H(r->dl))      { sum += 20 * log_up(r->dl, 1, 100);       w += 20; }
    if (H(r->ul))      { sum += 10 * log_up(r->ul, 1, 50);        w += 10; }
    if (H(r->stability)) { sum += 10 * r->stability;              w += 10; }
    r->score = w > 0 ? (int)(sum / w + 0.5) : 0;
    return r->score;
}

const char *grade_of(int s)
{
    return s >= 90 ? "Excellent" : s >= 75 ? "Good" : s >= 55 ? "Fair" : s >= 35 ? "Poor" : "Bad";
}

static void bar(char *out, int width, double frac)
{
    int n = (int)(clampd(frac, 0, 1) * width + 0.5);
    for (int i = 0; i < width; i++) out[i] = i < n ? '#' : '.';
    out[width] = 0;
}

/* One-line ASCII RTT trace; 'x' marks a lost packet. */
static void trace(const ProbeResult *p)
{
    static const char lv[] = " .:-=+*#";
    char line[64];
    int cols = p->sent < 60 ? p->sent : 60;
    double mn = 1e18, mx = 0;
    for (int i = 0; i < p->sent; i++)
        if (p->series[i] >= 0) { if (p->series[i] < mn) mn = p->series[i]; if (p->series[i] > mx) mx = p->series[i]; }
    for (int c = 0; c < cols; c++) {
        int i0 = c * p->sent / cols, i1 = (c + 1) * p->sent / cols, lost = 0;
        double v = -1;
        for (int i = i0; i < i1; i++) {
            if (p->series[i] < 0) lost = 1;
            else if (p->series[i] > v) v = p->series[i];
        }
        if (lost) line[c] = 'x';
        else if (v < 0) line[c] = '?';
        else line[c] = lv[(int)((v - mn) / (mx - mn + 1e-9) * 7.0)];
    }
    line[cols] = 0;
    printf("  %4dB |%s|\n", p->size, line);
}

static const char *verdict(int known, int ok) { return !known ? "n/a" : ok ? "Yes" : "No"; }

void print_report(const Record *r, const Detail *d)
{
    char b[64], tb[32];
    struct tm *tmv = localtime(&r->ts);
    strftime(tb, sizeof tb, "%Y-%m-%d %H:%M:%S", tmv);

    printf("\n==============================================================\n");
    printf("   NetPulse-C | Network Speed & Connection Quality Report\n");
    printf("==============================================================\n");
    printf("  Server : %s\n  Time   : %s\n", r->server, tb);

    if (d->have_down || d->have_up) {
        printf("--------------------------------------------------------------\n");
        printf("  THROUGHPUT                 (bar: log scale, full = 1 Gbps)\n");
        if (d->have_down) {
            bar(b, 24, log10(1 + r->dl) / 3.0);
            printf("  Download : %9.2f Mbps  [%s]  peak %.1f\n", r->dl, b, d->down.peak);
        }
        if (d->have_up) {
            bar(b, 24, log10(1 + r->ul) / 3.0);
            printf("  Upload   : %9.2f Mbps  [%s]  peak %.1f\n", r->ul, b, d->up.peak);
        }
        if (H(r->stability)) {
            bar(b, 24, r->stability / 100.0);
            printf("  Stability: %8.1f %%     [%s]\n", r->stability, b);
        }
    }

    if (d->have_tcp || d->have_udp) {
        printf("--------------------------------------------------------------\n");
        printf("  LATENCY (ms)      min      avg   median      p95      max\n");
        if (d->have_tcp)
            printf("  TCP         %9.2f%9.2f%9.2f%9.2f%9.2f\n", d->tcp.min, d->tcp.avg,
                   d->tcp.median, d->tcp.p95, d->tcp.max);
        if (d->have_udp && d->udp.n)
            printf("  UDP         %9.2f%9.2f%9.2f%9.2f%9.2f\n", d->udp.min, d->udp.avg,
                   d->udp.median, d->udp.p95, d->udp.max);
    }

    if (d->have_udp) {
        printf("--------------------------------------------------------------\n");
        printf("  PACKET SIZE ANALYSIS (UDP)\n");
        printf("  size   sent  recv   loss%%   avg ms   jitter ms\n");
        for (int k = 0; k < d->nprobe; k++) {
            const ProbeResult *p = &d->probe[k];
            if (p->recv) printf("  %4dB %5d %5d %7.1f %8.2f %10.2f\n", p->size, p->sent, p->recv,
                                p->loss_pct, p->rtt.avg, p->jitter >= 0 ? p->jitter : 0.0);
            else         printf("  %4dB %5d %5d %7.1f %8s %10s\n", p->size, p->sent, p->recv,
                                p->loss_pct, "-", "-");
        }
        printf("  Overall: loss %.2f %%   jitter %s\n", r->loss,
               H(r->jitter) ? (snprintf(b, sizeof b, "%.2f ms", r->jitter), b) : "n/a");
        printf("  RTT trace (x = lost packet, taller char = slower):\n");
        for (int k = 0; k < d->nprobe; k++) trace(&d->probe[k]);
    }

    printf("--------------------------------------------------------------\n");
    bar(b, 30, r->score / 100.0);
    printf("  QUALITY SCORE : %d / 100  (%s)\n  [%s]\n", r->score, grade_of(r->score), b);

    double lat = H(r->udp_avg) ? r->udp_avg : r->tcp_avg;
    printf("--------------------------------------------------------------\n");
    printf("  SUITABILITY\n");
    printf("  Web browsing   : %s\n", verdict(H(r->dl) && H(lat), r->dl >= 5 && lat <= 150));
    printf("  HD streaming   : %s\n", verdict(H(r->dl) && H(r->loss), r->dl >= 15 && r->loss <= 2));
    printf("  Video calls    : %s\n", verdict(H(r->dl) && H(r->ul) && H(lat) && H(r->jitter) && H(r->loss),
           r->dl >= 3 && r->ul >= 3 && lat <= 150 && r->jitter <= 30 && r->loss <= 2));
    printf("  Online gaming  : %s\n", verdict(H(lat) && H(r->jitter) && H(r->loss),
           lat <= 60 && r->jitter <= 20 && r->loss <= 1));

    /* ----- rule-based diagnosis ----- */
    printf("--------------------------------------------------------------\n");
    printf("  DIAGNOSIS & RECOMMENDATIONS\n");
    int n = 0;
    if (H(r->loss) && r->loss > 1)
        { printf("  - Packet loss %.1f%%: check Wi-Fi signal/interference, try a wired link.\n", r->loss); n++; }
    if (H(r->jitter) && r->jitter > 15)
        { printf("  - High jitter (%.1f ms): unstable path; hurts calls & gaming. Reduce\n    competing traffic or use QoS.\n", r->jitter); n++; }
    if (H(lat) && lat > 100)
        { printf("  - High latency (%.0f ms): distant server or congested route.\n", lat); n++; }
    if (H(r->tcp_avg) && H(r->udp_avg) && r->tcp_avg > r->udp_avg * 1.5 && r->tcp_avg - r->udp_avg > 5)
        { printf("  - TCP latency >> UDP latency: possible bufferbloat / server load.\n"); n++; }
    if (H(r->dl) && H(r->ul) && r->ul < r->dl / 10)
        { printf("  - Upload is <10%% of download: limited upstream bandwidth.\n"); n++; }
    if (H(r->stability) && r->stability < 70)
        { printf("  - Throughput fluctuates (stability %.0f%%): congestion or weak signal.\n", r->stability); n++; }
    if (d->nprobe >= 2) {
        const ProbeResult *sm = &d->probe[0], *lg = &d->probe[d->nprobe - 1];
        if (lg->loss_pct - sm->loss_pct >= 2)
            { printf("  - Loss rises with packet size (%.1f%% -> %.1f%%): possible MTU/\n    fragmentation problem on the path.\n", sm->loss_pct, lg->loss_pct); n++; }
    }
    if (!n) printf("  - No issues detected. Connection looks healthy.\n");
    printf("==============================================================\n\n");
}
