#!/usr/bin/env python3
"""
load_test.py - Sends browser-like traffic through the proxy and measures it.

Two tests:

  browse       Many simulated users visit pages. Popular pages are visited far
               more often than others (a Zipf distribution, like real websites).
               For each visit a user fetches the HTML page, waits a moment
               (like a browser parsing the page), then fetches the page's
               CSS, JS and images.

  connections  Opens N connections to the proxy at the same time, keeps them
               all open, then sends a request on each and checks every reply.

Only the Python standard library is used. Requests go through plain sockets,
so environment proxy settings can't interfere.

Author: Midhun Lokesh
"""
import argparse
import json
import random
import re
import resource
import selectors
import socket
import statistics
import threading
import time

LINK_RE = re.compile(rb'(?:src|href)="([^"]+)"')


def http_get_via_proxy(proxy, url, timeout=30):
    """GET url through the proxy. Returns (status, body, seconds)."""
    host, port = proxy
    start = time.perf_counter()
    with socket.create_connection((host, port), timeout=timeout) as s:
        origin = url.split("/")[2]
        s.sendall(f"GET {url} HTTP/1.1\r\nHost: {origin}\r\nConnection: close\r\n\r\n".encode())
        chunks = []
        while True:
            data = s.recv(65536)
            if not data:
                break
            chunks.append(data)
    elapsed = time.perf_counter() - start
    raw = b"".join(chunks)
    head, _, body = raw.partition(b"\r\n\r\n")
    status = int(head.split(b" ")[1]) if head else 0
    return status, body, elapsed


def proxy_stats(proxy):
    _, body, _ = http_get_via_proxy(proxy, "http://proxy.stats/")
    return json.loads(body)


def zipf_weights(n, s):
    return [1 / (rank ** s) for rank in range(1, n + 1)]


def browse(proxy, origin, pages, visits, users, zipf_s, think_ms, seed):
    """Runs the browsing workload. Returns a dict of client-side measurements."""
    rng = random.Random(seed)
    weights = zipf_weights(pages, zipf_s)
    plan = rng.choices(range(1, pages + 1), weights=weights, k=visits)

    latencies, errors = [], 0
    lock = threading.Lock()
    next_visit = [0]

    def user():
        nonlocal errors
        while True:
            with lock:
                if next_visit[0] >= len(plan):
                    return
                page = plan[next_visit[0]]
                next_visit[0] += 1

            urls = [f"http://{origin}/page/{page}.html"]
            status, body, t = http_get_via_proxy(proxy, urls[0])
            results = [(status, t)]
            time.sleep(think_ms / 1000)  # the browser parses the HTML
            for link in LINK_RE.findall(body):
                status, _, t = http_get_via_proxy(proxy, f"http://{origin}{link.decode()}")
                results.append((status, t))

            with lock:
                for status, t in results:
                    latencies.append(t * 1000)
                    if status != 200:
                        errors += 1

    start = time.perf_counter()
    threads = [threading.Thread(target=user) for _ in range(users)]
    for th in threads:
        th.start()
    for th in threads:
        th.join()
    duration = time.perf_counter() - start

    latencies.sort()
    return {
        "requests": len(latencies),
        "errors": errors,
        "seconds": duration,
        "throughput_rps": len(latencies) / duration,
        "avg_ms": statistics.mean(latencies),
        "p50_ms": latencies[len(latencies) // 2],
        "p95_ms": latencies[int(len(latencies) * 0.95)],
    }


def raise_fd_limit():
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))


def many_connections(proxy, origin, count, pages):
    """Holds `count` connections open at once, then requests on all of them."""
    raise_fd_limit()
    sel = selectors.DefaultSelector()

    # 1. Open every connection first, so they are all open at the same time.
    socks = []
    for _ in range(count):
        s = socket.create_connection(proxy, timeout=10)
        socks.append(s)
    time.sleep(1.0)  # let the proxy accept them all
    peak_while_open = proxy_stats(proxy)["open_connections"] - 1  # minus the stats connection

    # 2. Send one request on each and read every response.
    start = time.perf_counter()
    replies = {}
    for i, s in enumerate(socks):
        url = f"http://{origin}/page/{i % pages + 1}.html"
        s.sendall(f"GET {url} HTTP/1.1\r\nHost: {origin}\r\n\r\n".encode())
        s.setblocking(False)
        sel.register(s, selectors.EVENT_READ, i)
        replies[i] = b""

    open_count = count
    while open_count and time.perf_counter() - start < 120:
        for key, _ in sel.select(timeout=5):
            s, i = key.fileobj, key.data
            data = s.recv(65536)
            if data:
                replies[i] += data
            else:
                sel.unregister(s)
                s.close()
                open_count -= 1
    duration = time.perf_counter() - start

    ok = sum(1 for r in replies.values() if r.startswith(b"HTTP/1.") and b" 200 " in r[:20])
    for s in socks:
        try:
            s.close()
        except OSError:
            pass
    return {"connections": count, "held_open_at_once": peak_while_open,
            "successful_replies": ok, "seconds": duration}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("test", choices=["browse", "connections"])
    parser.add_argument("--proxy", default="127.0.0.1:8888")
    parser.add_argument("--origin", default="127.0.0.1:9000")
    parser.add_argument("--pages", type=int, default=300)
    parser.add_argument("--visits", type=int, default=2000)
    parser.add_argument("--users", type=int, default=32)
    parser.add_argument("--zipf", type=float, default=1.0)
    parser.add_argument("--think-ms", type=int, default=100)
    parser.add_argument("--connections", type=int, default=1200)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    host, port = args.proxy.split(":")
    proxy = (host, int(port))
    if args.test == "browse":
        result = browse(proxy, args.origin, args.pages, args.visits, args.users,
                        args.zipf, args.think_ms, args.seed)
    else:
        result = many_connections(proxy, args.origin, args.connections, args.pages)
    result["proxy_stats"] = proxy_stats(proxy)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
