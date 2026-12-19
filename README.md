# Adaptive Multi-Threaded HTTP/HTTPS Proxy Server (C++17)

A forward proxy server for Linux. Browsers send their web traffic through it. It caches HTTP responses in memory and on disk, **switches automatically between LRU and LFU eviction** depending on which works better for the current traffic, prefetches page assets when traffic is busy, and tunnels HTTPS.

**Author:** Midhun Lokesh

## Features

- **Event loop plus a thread pool.** One `epoll` thread watches every open connection, and 16 worker threads do the slow work. Tested with **1,200 connections held open at once**.
- **Adaptive caching.** The real cache uses one policy (LRU or LFU). A "ghost" cache tracks how the other policy would have done. Every 200 requests the proxy compares the two and switches if the other policy is more than 10% better. The cached data is kept when it switches.
- **Two cache layers.** A fast memory cache (250 MB), backed by a disk cache that survives restarts.
- **Prefetching triggered by telemetry.** When an HTML page comes back *and* traffic is above a requests-per-second threshold, the proxy fetches the page's CSS, JS and images in the background, before the browser asks for them.
- **Live telemetry.** Throughput, hit ratio, latency and connection counts are written to `proxy.log` and served as JSON at `http://proxy.stats/`.
- **HTTPS tunnels.** `CONNECT` requests are relayed byte-for-byte. The proxy never decrypts them.
- **Caches only what is safe to cache.** Only `GET` requests with status `200` and no `no-store`, `private` or `no-cache` are stored, and copies expire after a TTL.
- **Blacklist.** Blocked domains, including their subdomains, get a `403`.

## Architecture

```
                      ┌──────────────────────────── proxy ────────────────────────────┐
 Browser ──TCP──►     │  Server (1 thread, epoll)                                     │
                      │   • accepts connections                                       │
                      │   • reads each request until complete ──► ThreadPool (16)      │
                      │   • relays HTTPS tunnels                     │                │
                      │                                              ▼                │
                      │                                       RequestHandler          │
                      │                       ┌──────────────────────┼─────────────┐  │
                      │                       ▼                      ▼             ▼  │
                      │               AdaptiveCache (RAM)       DiskCache      Website ──► Internet
                      │               real: LRU │ ghost: LFU                          │
                      │                                                               │
                      │   Telemetry (req/s, hit ratio) ──► decides when to prefetch   │
                      └───────────────────────────────────────────────────────────────┘
```

### What happens to a request

1. The **event loop** accepts the connection and reads bytes until the request is complete. Thousands of mostly idle connections cost almost nothing here.
2. The complete request goes to a **worker thread**:
   - **Blacklisted host:** the client gets `403 Forbidden`.
   - **`CONNECT host:443` (HTTPS):** the worker connects to the site, replies `200 Connection established`, and hands both sockets back to the event loop, which copies the encrypted bytes in both directions. No worker is tied up while the tunnel stays open.
   - **`GET`:** the worker checks the memory cache, then the disk cache, and only on a miss fetches from the website. While the reply streams to the client, a copy is kept for the cache.
   - **`POST`, `PUT` and other methods:** forwarded unchanged, with all their headers and body, and never cached.
3. If the reply is an HTML page and traffic is busy, its assets are queued for **prefetching**. Prefetch jobs go in a separate, size-limited queue that workers only take from when no client is waiting, so prefetching can never slow down or block real requests.

### How the adaptive cache works

| | LRU (Least Recently Used) | LFU (Least Frequently Used) |
|---|---|---|
| Evicts | the key unused for the longest time | the key used the fewest times |
| Good for | traffic where recent pages are hot | stable popular files (logos, CSS) |
| Data structure | `std::list` in order of use + `unordered_map` key → list position | `std::map` of count → list of keys + `unordered_map` key → entry |

- **Policies track keys only.** A policy class tracks only keys and sizes and decides what to evict. The page data lives in one map inside `AdaptiveCache`. That's why the same classes can run both the real cache and the ghost cache.
- **The comparison is fair.** The ghost cache has the **same byte limit** as the real cache and sees the same requests.
- **A switch keeps the data.** The new policy is rebuilt from the existing keys, coldest first, and the old real policy becomes the new ghost.

## Project structure

```
src/
  main.cpp               starts and connects all the parts
  server.h/.cpp          epoll event loop: accept, read requests, relay HTTPS tunnels
  thread_pool.h/.cpp     16 workers, client queue + background (prefetch) queue
  request_handler.h/.cpp what a worker does: blacklist, cache lookups, fetch, prefetch
  http.h/.cpp            HTTP request parser, response header parser
  adaptive_cache.h/.cpp  real + ghost cache and the switching logic
  eviction_policy.h      common interface for the policies
  lru_policy.h           LRU
  lfu_policy.h           LFU
  disk_cache.h/.cpp      second cache layer on disk
  telemetry.h/.cpp       counters, requests per second, /stats JSON
  prefetch.h/.cpp        finds asset links in HTML
  net.h/.cpp             socket helpers (getaddrinfo, connect with timeout, send_all)
  config.h/.cpp          reads proxy.conf and blacklist.txt
  logger.h/.cpp          thread-safe log file
bench/
  origin_server.py       local test website with a configurable delay
  load_test.py           browser-like workload and concurrent-connection test
  run_benchmark.py       runs all scenarios and writes results.md
proxy.conf               settings
blacklist.txt            blocked domains
```

## Build and run

Requires Linux, g++ with C++17 support, and Python 3 for the benchmark. There are no other dependencies.

```bash
make                     # builds ./proxy_server
./proxy_server           # uses proxy.conf in the current folder
./proxy_server my.conf   # or another config file
```

Try it from another terminal:

```bash
curl -x 127.0.0.1:8888 http://example.com/          # HTTP through the proxy (cached)
curl -x 127.0.0.1:8888 https://example.com/         # HTTPS through a CONNECT tunnel
curl -x 127.0.0.1:8888 http://facebook.com/         # 403: blacklisted
curl -x 127.0.0.1:8888 http://proxy.stats/          # live statistics as JSON
tail -f proxy.log                                   # cache switches, prefetches, monitor lines
```

To use it from a browser, set the HTTP and HTTPS proxy to `127.0.0.1`, port `8888`.

### Checking for bugs

```bash
make tsan    # ThreadSanitizer build: reports data races
make asan    # AddressSanitizer build: reports memory errors and leaks
```

Both builds ran clean under the benchmark load, including policy switches, prefetching and HTTPS tunnels.

## Benchmark

```bash
make
python3 bench/run_benchmark.py
```

This starts a local test website that adds 50 ms to every reply. Then, for each scenario, it starts a fresh proxy and runs the same workload: **2,000 page visits by 32 concurrent users over 300 pages**. Page popularity follows a Zipf distribution, like real sites. Each visit fetches the HTML, waits 100 ms, then fetches the page's 6 assets, for 14,000 requests per scenario.

Results from one run on Ubuntu (WSL 2), full report in [`bench/results.md`](bench/results.md):

| Scenario | Hit ratio | Avg latency | p95 latency | Throughput |
|---|---|---|---|---|
| No cache | 0% | 93.9 ms | 106.0 ms | 294 req/s |
| Adaptive cache | 85.7% | 12.6 ms | 59.4 ms | 1,155 req/s |
| Adaptive cache + prefetching | 91.9% | 15.6 ms | 63.2 ms | 1,059 req/s |

- **Latency and throughput:** average latency was 87% lower with the cache (93.9 ms to 12.6 ms), and throughput was 3.9× higher.
- **Prefetching:** raised the hit ratio by 6.2 percentage points. 886 of the 977 prefetched assets (90.7%) were later requested by a client.
- **Connections:** 1,200 connections were held open at the same time, and all 1,200 then got a correct `200` reply.
- **Errors:** none across all 42,000 benchmark requests.

The hit ratio depends on the workload: more repeated requests mean more hits. Numbers vary a little between runs and machines.

## Design decisions

- **Event loop for connections, threads for work.** A blocking thread can only wait on one socket at a time, so 16 threads alone could hold only 16 connections. With `epoll`, one thread can watch thousands of sockets, while the 16 workers keep the request-handling code simple and sequential.
- **The event loop never blocks.** DNS lookups, cache lookups and website connections all happen on workers. The loop only does non-blocking reads and writes.
- **Back-pressure in tunnels.** If one side of a tunnel is slow, the proxy stops reading from the other side until the waiting data is sent. Memory use per tunnel stays small.
- **Thread safety.** `AdaptiveCache` has one mutex. Cached data is stored as `shared_ptr<const string>`, so a worker can send it after releasing the lock without copying it. Telemetry counters are `std::atomic`. DNS uses `getaddrinfo`, which is thread-safe.
- **The cache key includes the port** (`host:port/path`), so two sites on different ports never share a cached page.
- **Large responses are streamed, not cut off.** Anything bigger than `element_size_mb` reaches the client in full but isn't cached.
- **Timeouts everywhere.** Idle clients, idle tunnels and slow websites are all timed out, so they can't hold the proxy forever.

## Limitations

- **HTTPS isn't cached.** The traffic is encrypted end to end, and the proxy doesn't do TLS interception.
- **One request per client connection.** The proxy replies with `Connection: close`, so there is no keep-alive to the client.
- **No chunked request bodies.** Requests with `Transfer-Encoding: chunked` get a `400`. Responses of any kind are fine.
- **The disk cache has a TTL but no size limit.**
- **IPv4 only for listening.** Websites can be reached over IPv4 or IPv6.

## License

MIT, see [LICENSE](LICENSE).
