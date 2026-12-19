/* History storage: CSV file + singly linked list (push-front = newest first). */
#include "netpulse.h"
#include <stdlib.h>
#include <string.h>

#define CSV_HEADER "timestamp,server,download_mbps,upload_mbps,tcp_latency_ms," \
                   "udp_min_ms,udp_avg_ms,udp_max_ms,jitter_ms,loss_pct,stability_pct,score"

typedef struct HNode { Record r; struct HNode *next; } HNode;

const char *hist_path(void)
{
    const char *p = getenv("NETPULSE_HISTORY");
    return (p && *p) ? p : "history.csv";
}

int hist_append(const Record *r)
{
    FILE *f = fopen(hist_path(), "a");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fprintf(f, CSV_HEADER "\n");
    fprintf(f, "%lld,%s,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%d\n",
            (long long)r->ts, r->server, r->dl, r->ul, r->tcp_avg, r->udp_min,
            r->udp_avg, r->udp_max, r->jitter, r->loss, r->stability, r->score);
    return fclose(f);
}

static HNode *hist_load(size_t *count)
{
    HNode *head = NULL;
    char line[512];
    *count = 0;
    FILE *f = fopen(hist_path(), "r");
    if (!f) return NULL;
    while (fgets(line, sizeof line, f)) {
        HNode *n = (HNode *)malloc(sizeof *n);
        if (!n) break;
        long long ts;
        Record *r = &n->r;
        record_init(r);
        int k = sscanf(line, "%lld,%63[^,],%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%d", &ts, r->server,
                       &r->dl, &r->ul, &r->tcp_avg, &r->udp_min, &r->udp_avg, &r->udp_max,
                       &r->jitter, &r->loss, &r->stability, &r->score);
        if (k != 12) { free(n); continue; }          /* header or corrupt line */
        r->ts = (time_t)ts;
        n->next = head;                              /* O(1) push-front */
        head = n;
        (*count)++;
    }
    fclose(f);
    return head;
}

static void hist_free(HNode *h)
{
    while (h) { HNode *t = h->next; free(h); h = t; }
}

static void cell(char *o, size_t n, double v, const char *fmt)
{
    if (v < 0) snprintf(o, n, "-");
    else snprintf(o, n, fmt, v);
}

void hist_show(int last_n)
{
    size_t total;
    HNode *head = hist_load(&total);
    if (!head) { printf("\n  No history yet (%s). Run a test first.\n\n", hist_path()); return; }

    printf("\n  Test history (newest first) - %s, %zu run(s)\n", hist_path(), total);
    printf("  %-16s %-18s %8s %8s %7s %7s %6s %6s %5s %6s\n", "Date/Time", "Server", "Down",
           "Up", "TCP ms", "UDP ms", "Jit", "Loss%", "Score", "Trend");
    printf("  ----------------------------------------------------------------------------------------------\n");

    int shown = 0;
    long sum = 0;
    int best = -1, worst = 101;
    for (HNode *n = head; n; n = n->next) {
        const Record *r = &n->r;
        sum += r->score;
        if (r->score > best) best = r->score;
        if (r->score < worst) worst = r->score;
        if (shown >= last_n) continue;
        shown++;
        char tb[20], dl[16], ul[16], tc[16], uc[16], jt[16], ls[16], tr[12];
        struct tm *t = localtime(&r->ts);
        strftime(tb, sizeof tb, "%Y-%m-%d %H:%M", t);
        cell(dl, sizeof dl, r->dl, "%.1f");
        cell(ul, sizeof ul, r->ul, "%.1f");
        cell(tc, sizeof tc, r->tcp_avg, "%.1f");
        cell(uc, sizeof uc, r->udp_avg, "%.1f");
        cell(jt, sizeof jt, r->jitter, "%.1f");
        cell(ls, sizeof ls, r->loss, "%.1f");
        if (n->next) snprintf(tr, sizeof tr, "%+d", r->score - n->next->r.score);
        else snprintf(tr, sizeof tr, "-");
        printf("  %-16s %-18.18s %8s %8s %7s %7s %6s %6s %5d %6s\n", tb, r->server, dl, ul, tc, uc,
               jt, ls, r->score, tr);
    }
    printf("  ----------------------------------------------------------------------------------------------\n");
    printf("  Average score %.1f | best %d | worst %d | Trend = score change vs previous run\n\n",
           (double)sum / (double)total, best, worst);
    hist_free(head);
}

int hist_export(const char *dest)
{
    FILE *in = fopen(hist_path(), "rb");
    if (!in) { printf("  No history to export (%s not found).\n", hist_path()); return 1; }
    FILE *out = fopen(dest, "wb");
    if (!out) { fclose(in); printf("  Cannot write %s\n", dest); return 1; }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    printf("  Exported history to %s\n", dest);
    return 0;
}
