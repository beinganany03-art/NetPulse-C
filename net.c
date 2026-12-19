/* Platform abstraction: sockets, timers, threads, byte order helpers. */
#include "netpulse.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
  #include <process.h>
#else
  #include <signal.h>
  #include <sys/select.h>
  #include <sys/time.h>
  #include <pthread.h>
#endif

#ifdef _WIN32
  #define NP_LEN(n) ((int)(n))
#else
  #define NP_LEN(n) ((size_t)(n))
#endif

int np_init(void)
{
#ifdef _WIN32
    WSADATA w;
    return WSAStartup(MAKEWORD(2, 2), &w) == 0 ? 0 : -1;
#else
    signal(SIGPIPE, SIG_IGN);
    return 0;
#endif
}

void np_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

/* Monotonic microsecond clock (immune to wall-clock changes). */
uint64_t np_now_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000ULL +
           (uint64_t)(c.QuadPart % f.QuadPart) * 1000000ULL / (uint64_t)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
#endif
}

void np_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

void np_set_timeout(np_sock s, int ms)
{
#ifdef _WIN32
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
#else
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
}

void np_nodelay(np_sock s)
{
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
}

/* Create a socket and connect() it (UDP connect = fixed peer + ICMP errors). */
np_sock np_connect(const char *host, int port, int socktype)
{
    struct addrinfo hints, *res, *p;
    char ps[16];
    np_sock s = NP_BAD_SOCK;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = socktype;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0) return NP_BAD_SOCK;

    for (p = res; p; p = p->ai_next) {
        s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == NP_BAD_SOCK) continue;
        if (socktype == SOCK_STREAM) np_set_timeout(s, 5000);   /* connect timeout */
        if (connect(s, p->ai_addr, (int)p->ai_addrlen) == 0) break;
        np_close(s);
        s = NP_BAD_SOCK;
    }
    freeaddrinfo(res);
    return s;
}

int np_wait_readable(np_sock s, int ms)
{
    fd_set fds;
    struct timeval tv;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select((int)s + 1, &fds, NULL, NULL, &tv) > 0;
}

int np_send_all(np_sock s, const void *b, size_t n)
{
    const char *p = (const char *)b;
    while (n) {
        long r = (long)send(s, p, NP_LEN(n), 0);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

int np_recv_all(np_sock s, void *b, size_t n)
{
    char *p = (char *)b;
    while (n) {
        long r = (long)recv(s, p, NP_LEN(n), 0);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

void np_put32(uint8_t *b, uint32_t v)
{
    v = htonl(v);
    memcpy(b, &v, 4);
}

uint32_t np_get32(const uint8_t *b)
{
    uint32_t v;
    memcpy(&v, b, 4);
    return ntohl(v);
}

void np_make_hdr(uint8_t *h, uint32_t cmd, uint32_t a, uint32_t b)
{
    np_put32(h, NP_MAGIC);
    np_put32(h + 4, cmd);
    np_put32(h + 8, a);
    np_put32(h + 12, b);
}

/* xorshift32: fast, incompressible payload. */
void np_fill_pattern(uint8_t *b, size_t n)
{
    uint32_t x = 2463534242u;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b[i] = (uint8_t)x;
    }
}

/* Detached thread via trampoline (pthread on POSIX, _beginthreadex on Windows). */
typedef struct { np_thread_fn fn; void *arg; } Tramp;

#ifdef _WIN32
static unsigned __stdcall tramp(void *p)
{
    Tramp t = *(Tramp *)p;
    free(p);
    t.fn(t.arg);
    return 0;
}
int np_thread_start(np_thread_fn fn, void *arg)
{
    Tramp *t = (Tramp *)malloc(sizeof *t);
    if (!t) return -1;
    t->fn = fn; t->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, tramp, t, 0, NULL);
    if (!h) { free(t); return -1; }
    CloseHandle((HANDLE)h);
    return 0;
}
#else
static void *tramp(void *p)
{
    Tramp t = *(Tramp *)p;
    free(p);
    t.fn(t.arg);
    return NULL;
}
int np_thread_start(np_thread_fn fn, void *arg)
{
    pthread_t th;
    pthread_attr_t at;
    Tramp *t = (Tramp *)malloc(sizeof *t);
    if (!t) return -1;
    t->fn = fn; t->arg = arg;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &at, tramp, t);
    pthread_attr_destroy(&at);
    if (rc) { free(t); return -1; }
    return 0;
}
#endif
