# NetPulse-C - Network Speed & Connection Quality Analyzer
*Data Structures using C Lab (24M15CA111) - JIIT Noida, MCA Sem 1*
Team: Harsh Kumar, Adil Niyaz, Dhruv Goyal, Anany Shukla

Terminal application written in C (C11 + sockets). One binary acts as **client** and **test server**.

## Build
Linux / macOS / WSL:
```
make
```
Windows (MinGW): `gcc -O2 -std=gnu11 -o netpulse.exe src/*.c -lws2_32`

## Run
```
# Terminal 1 - server (machine you test against)
./netpulse server                 # TCP+UDP port 5201  (-p to change)

# Terminal 2 - client
./netpulse test 127.0.0.1         # full test
./netpulse test 192.168.1.10 -d 8 -n 50
./netpulse test HOST -t down      # down | up | latency | loss | jitter
./netpulse history -n 10          # saved results + trend
./netpulse export report.csv      # export history as CSV
./netpulse                        # interactive console menu
```
For a real internet-speed test, run the server on a remote machine (open TCP+UDP 5201).
Testing against 127.0.0.1 only measures your own machine (speeds of many Gbps, ~0 ms).

## Architecture (matches the synopsis diagram)
| Layer | File | What it does |
|---|---|---|
| Application | `main.c`, `server.c` | Console UI/menu, CLI, multi-client TCP server (threads) + UDP echo |
| Measurement | `tests.c` | Download, Upload, TCP/UDP latency, packet loss, jitter |
| Analysis | `analysis.c` | Stats, packet-size analysis, TCP-vs-UDP comparison, 0-100 score, rule-based diagnosis, ASCII graphs |
| Storage/Output | `storage.c` | `history.csv`, history view with trend, CSV export |
| Support | `net.c`, `ds.c` | Portable sockets/timers/threads; dynamic array, sorting, statistics |

## Data structures used
- **Dynamic array** (`Samples`, amortised O(1) push) - RTT and throughput samples
- **Quicksort + insertion sort** (median-of-3, O(n log n)) - median / p95 percentile
- **Singly linked list used as a stack** (push-front, O(1)) - history loaded newest-first, traversed for trend/avg/best/worst
- **Queue-like bucket sampling** - 250 ms throughput windows for stability analysis

## How each metric is measured
- **Download**: server streams data for N seconds; client counts bytes / monotonic time.
- **Upload**: client streams; *server* reports bytes and time (more accurate than client buffers).
- **Latency**: TCP echo (32 B, TCP_NODELAY) and UDP echo probes (64/512/1400 B).
- **Packet loss**: UDP probes with no reply within 500 ms.
- **Jitter**: mean absolute difference of consecutive UDP RTTs (RFC 3550 idea).
- **Stability**: `100 * (1 - stddev/mean)` of per-250 ms throughput (warm-up window skipped).
- **Score** (weights): loss 25, latency 20, download 20, jitter 15, upload 10, stability 10.
  Partial tests (`-t`) score only the metrics measured.

## Optimisation notes
Monotonic clock; 256 KB I/O buffers allocated once; no per-packet allocation; xorshift payload
(no compression effects); `TCP_NODELAY` for latency; detached threads per client with a connection cap;
append-only history file; `-O2` build; verified clean under AddressSanitizer/UBSan.

History file location: `history.csv` in the current folder, or set `NETPULSE_HISTORY=/path/file.csv`.
