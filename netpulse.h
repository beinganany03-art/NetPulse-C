/*
 * NetPulse-C : Network Speed & Connection Quality Analyzer
 * Shared header: platform layer, protocol, data types, module APIs.
 */
#ifndef NETPULSE_H
#define NETPULSE_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET np_sock;
  #define NP_BAD_SOCK INVALID_SOCKET
  #define np_close(s) closesocket(s)
  #define NP_SHUT_WR  SD_SEND
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <unistd.h>
  typedef int np_sock;
  #define NP_BAD_SOCK (-1)
  #define np_close(s) close(s)
  #define NP_SHUT_WR  SHUT_WR
#endif

/* ------------------------------ protocol ------------------------------ */
#define NP_MAGIC         0x4E504331u      /* "NPC1" */
#define NP_DEFAULT_PORT  5201
#define NP_HDR_LEN       16               /* magic, cmd, a, b (all u32 BE) */
#define NP_BUF_SIZE      (256 * 1024)     /* download / server buffers      */
#define NP_UP_CHUNK      (64 * 1024)      /* upload write size              */
#define NP_BUCKET_US     250000u          /* throughput sampling window     */
#define NP_UDP_MIN       16
#define NP_UDP_MAX       1472             /* 1500 - IP(20) - UDP(8)         */
#define NP_NSIZES        3
#define NP_MAX_SECS      30

enum { CMD_TCP_PING = 1, CMD_DOWNLOAD = 2, CMD_UPLOAD = 3 };
enum { M_DOWN = 1, M_UP = 2, M_TCP = 4, M_UDP = 8, M_ALL = 15 };

/* ------------------------------ data types ---------------------------- */
typedef struct { double *v; size_t n, cap; } Samples;          /* dynamic array */
typedef struct { double min, max, avg, median, p95, stddev; size_t n; } Stats;

typedef struct { double mbps, peak, stability, secs; uint64_t bytes; } ThroughputResult;

typedef struct {
    int size, sent, recv;
    double loss_pct, jitter;
    Stats rtt;
    double *series;                    /* per-packet RTT (ms), -1 = lost */
} ProbeResult;

typedef struct {                       /* detailed results for the report */
    Stats tcp, udp;
    int have_tcp, have_udp, have_down, have_up;
    ThroughputResult down, up;
    ProbeResult probe[NP_NSIZES];
    int nprobe;
} Detail;

typedef struct {                       /* one test run = one history row  */
    time_t ts;
    char   server[64];
    double dl, ul, stability;
    double tcp_min, tcp_avg, tcp_max;
    double udp_min, udp_avg, udp_max;
    double jitter, loss;
    int    score;
} Record;

typedef struct {
    char host[128];
    int  port, secs, count;
    unsigned mask;
    int  save;
} Opts;

/* ------------------------------ net.c --------------------------------- */
typedef void (*np_thread_fn)(void *);
int      np_init(void);
void     np_cleanup(void);
uint64_t np_now_us(void);
void     np_sleep_ms(unsigned ms);
np_sock  np_connect(const char *host, int port, int socktype);
void     np_set_timeout(np_sock s, int ms);
void     np_nodelay(np_sock s);
int      np_wait_readable(np_sock s, int ms);
int      np_send_all(np_sock s, const void *b, size_t n);   /* 0 = ok */
int      np_recv_all(np_sock s, void *b, size_t n);         /* 0 = ok */
void     np_put32(uint8_t *b, uint32_t v);
uint32_t np_get32(const uint8_t *b);
void     np_make_hdr(uint8_t *h, uint32_t cmd, uint32_t a, uint32_t b);
void     np_fill_pattern(uint8_t *b, size_t n);
int      np_thread_start(np_thread_fn fn, void *arg);

/* ------------------------------ ds.c ---------------------------------- */
void  samples_init(Samples *s);
int   samples_push(Samples *s, double x);
void  samples_free(Samples *s);
void  sort_doubles(double *a, size_t n);                    /* quick+insertion */
Stats samples_stats(const Samples *s);

/* ------------------------------ server.c ------------------------------ */
int server_run(int port);

/* ------------------------------ tests.c ------------------------------- */
int  test_tcp_latency(const char *host, int port, int count, Stats *out);
int  test_throughput(const char *host, int port, int upload, int secs,
                     ThroughputResult *r, int progress);
int  test_udp_probe(const char *host, int port, int size, int count,
                    int interval_ms, int timeout_ms, ProbeResult *r);
void probe_free(ProbeResult *p);
int  run_suite(const Opts *o);

/* ------------------------------ analysis.c ---------------------------- */
void        record_init(Record *r);
int         compute_score(Record *r);
const char *grade_of(int score);
void        print_report(const Record *r, const Detail *d);

/* ------------------------------ storage.c ----------------------------- */
const char *hist_path(void);
int  hist_append(const Record *r);
void hist_show(int last_n);
int  hist_export(const char *dest);

#endif
