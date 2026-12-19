/* NetPulse-C entry point: CLI + interactive console menu. */
#include "netpulse.h"
#include <stdlib.h>
#include <string.h>

static void usage(void)
{
    puts("\nNetPulse-C - Network Speed & Connection Quality Analyzer\n\n"
         "Usage:\n"
         "  netpulse                          interactive menu\n"
         "  netpulse server [-p PORT]         run the test server\n"
         "  netpulse test HOST [options]      run tests against a server\n"
         "  netpulse history [-n N]           show saved results (default 10)\n"
         "  netpulse export FILE              export history as CSV\n\n"
         "Test options:\n"
         "  -p PORT     server port (default 5201)\n"
         "  -d SECS     download/upload duration, 1-30 (default 5)\n"
         "  -n COUNT    pings / probes per size, 5-500 (default 30)\n"
         "  -t WHAT     all | down | up | latency | loss | jitter (default all)\n"
         "  --no-save   do not append result to history\n");
}

static void opts_default(Opts *o)
{
    memset(o, 0, sizeof *o);
    strcpy(o->host, "127.0.0.1");
    o->port = NP_DEFAULT_PORT;
    o->secs = 5;
    o->count = 30;
    o->mask = M_ALL;
    o->save = 1;
}

static int parse_int(const char *s, int lo, int hi, int *out)
{
    char *e;
    long v = strtol(s, &e, 10);
    if (*s == 0 || *e != 0 || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

static int parse_what(const char *s, unsigned *m)
{
    if (!strcmp(s, "all"))                            *m = M_ALL;
    else if (!strcmp(s, "down") || !strcmp(s, "download")) *m = M_DOWN;
    else if (!strcmp(s, "up") || !strcmp(s, "upload"))     *m = M_UP;
    else if (!strcmp(s, "latency"))                   *m = M_TCP | M_UDP;
    else if (!strcmp(s, "loss") || !strcmp(s, "jitter")) *m = M_UDP;
    else return -1;
    return 0;
}

static int cmd_test(int argc, char **argv)
{
    Opts o;
    opts_default(&o);
    if (argc < 3 || argv[2][0] == '-') { usage(); return 2; }
    snprintf(o.host, sizeof o.host, "%s", argv[2]);
    for (int i = 3; i < argc; i++) {
        const char *a = argv[i];
        int need = i + 1 < argc;
        if (!strcmp(a, "--no-save")) o.save = 0;
        else if (!strcmp(a, "-p") && need && !parse_int(argv[++i], 1, 65535, &o.port)) ;
        else if (!strcmp(a, "-d") && need && !parse_int(argv[++i], 1, NP_MAX_SECS, &o.secs)) ;
        else if (!strcmp(a, "-n") && need && !parse_int(argv[++i], 5, 500, &o.count)) ;
        else if (!strcmp(a, "-t") && need && !parse_what(argv[++i], &o.mask)) ;
        else { fprintf(stderr, "Bad or missing value for option: %s\n", a); usage(); return 2; }
    }
    return run_suite(&o);
}

/* ---------------------------- interactive menu ------------------------ */
static void ask(const char *q, char *buf, size_t n)
{
    printf("%s", q);
    fflush(stdout);
    if (!fgets(buf, (int)n, stdin)) { buf[0] = 0; return; }
    buf[strcspn(buf, "\r\n")] = 0;
}

static void menu(void)
{
    Opts o;
    char line[160];
    opts_default(&o);
    for (;;) {
        puts("\n==============================================\n"
             "   NetPulse-C  Network Speed & Quality Analyzer\n"
             "==============================================\n"
             "  1) Full network test\n"
             "  2) Download test\n"
             "  3) Upload test\n"
             "  4) Latency test (TCP + UDP)\n"
             "  5) Packet loss & jitter test\n"
             "  6) View test history\n"
             "  7) Export history to CSV\n"
             "  8) Start test server\n"
             "  9) Exit");
        ask("Choose [1-9]: ", line, sizeof line);
        int c = atoi(line);
        if (c == 9 || (line[0] == 0 && feof(stdin))) return;
        if (c >= 1 && c <= 5) {
            static const unsigned masks[] = { M_ALL, M_DOWN, M_UP, M_TCP | M_UDP, M_UDP };
            o.mask = masks[c - 1];
            snprintf(line, sizeof line, "Server host [%s]: ", o.host);
            char in[128];
            ask(line, in, sizeof in);
            if (in[0]) snprintf(o.host, sizeof o.host, "%s", in);
            snprintf(line, sizeof line, "Port [%d]: ", o.port);
            ask(line, in, sizeof in);
            if (in[0] && parse_int(in, 1, 65535, &o.port)) { puts("Invalid port."); continue; }
            run_suite(&o);
        } else if (c == 6) {
            hist_show(10);
        } else if (c == 7) {
            ask("Export file name [netpulse_export.csv]: ", line, sizeof line);
            hist_export(line[0] ? line : "netpulse_export.csv");
        } else if (c == 8) {
            ask("Port [5201]: ", line, sizeof line);
            int p = NP_DEFAULT_PORT;
            if (line[0] && parse_int(line, 1, 65535, &p)) { puts("Invalid port."); continue; }
            server_run(p);
            return;
        } else puts("Invalid choice.");
    }
}

int main(int argc, char **argv)
{
    if (np_init()) { fprintf(stderr, "Network init failed\n"); return 1; }
    int rc = 0;

    if (argc < 2) menu();
    else if (!strcmp(argv[1], "server")) {
        int port = NP_DEFAULT_PORT;
        if (argc == 4 && !strcmp(argv[2], "-p") && !parse_int(argv[3], 1, 65535, &port)) ;
        else if (argc != 2) { usage(); np_cleanup(); return 2; }
        rc = server_run(port);
    }
    else if (!strcmp(argv[1], "test")) rc = cmd_test(argc, argv);
    else if (!strcmp(argv[1], "history")) {
        int n = 10;
        if (argc == 4 && !strcmp(argv[2], "-n") && !parse_int(argv[3], 1, 1000, &n)) ;
        else if (argc != 2) { usage(); np_cleanup(); return 2; }
        hist_show(n);
    }
    else if (!strcmp(argv[1], "export") && argc == 3) rc = hist_export(argv[2]);
    else { usage(); rc = 2; }

    np_cleanup();
    return rc;
}
