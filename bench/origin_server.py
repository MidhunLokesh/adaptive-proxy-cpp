#!/usr/bin/env python3
"""
origin_server.py - A small local "website" for testing and benchmarking the proxy.

Using a local site makes results repeatable: no internet, same pages every run.
Each response waits --delay-ms first, to act like a real website far away.

Pages:
  /page/<n>.html        HTML page that links to its own CSS, JS and images
  /static/<n>/<file>    the assets of page n
  /nocache              response with Cache-Control: no-store
  /big                  8 MB response (bigger than the cache's item limit)
  /status/<code>        e.g. /status/404
  /echo                 replies with the method, headers and body it received

Author: Midhun Lokesh
"""
import argparse
import random
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ASSETS_PER_PAGE = 6  # 1 css + 1 js + 4 images


def page_html(n):
    images = "\n".join(f'    <img src="/static/{n}/img{j}.png" alt="">' for j in range(ASSETS_PER_PAGE - 2))
    filler = ("<p>" + "Lorem ipsum dolor sit amet. " * 20 + "</p>\n") * 10
    return f"""<!DOCTYPE html>
<html>
<head>
    <title>Page {n}</title>
    <link rel="stylesheet" href="/static/{n}/style.css">
    <script src="/static/{n}/app.js"></script>
</head>
<body>
    <h1>Page {n}</h1>
{images}
{filler}
</body>
</html>
""".encode()


def asset_bytes(path):
    rng = random.Random(path)  # same path -> same size and content every time
    return bytes(rng.getrandbits(8) for _ in range(rng.randint(5_000, 40_000)))


class Handler(BaseHTTPRequestHandler):
    delay_ms = 50

    def log_message(self, *args):
        pass  # keep the terminal quiet

    def reply(self, status, body, content_type="application/octet-stream", cache="max-age=600"):
        time.sleep(self.delay_ms / 1000)
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", cache)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_GET(self):
        p = self.path
        if p.startswith("/page/"):
            n = p[len("/page/"):].split(".")[0]
            self.reply(200, page_html(n), "text/html; charset=utf-8")
        elif p.startswith("/static/"):
            ctype = "text/css" if p.endswith(".css") else \
                    "application/javascript" if p.endswith(".js") else "image/png"
            self.reply(200, asset_bytes(p), ctype)
        elif p == "/nocache":
            self.reply(200, f"fresh {time.time()}".encode(), "text/plain", cache="no-store")
        elif p == "/big":
            self.reply(200, b"x" * (8 * 1024 * 1024), "application/octet-stream")
        elif p.startswith("/status/"):
            code = int(p.split("/")[2])
            self.reply(code, f"status {code}".encode(), "text/plain")
        elif p == "/echo":
            self.do_echo()
        else:
            self.reply(404, b"not found", "text/plain")

    def do_echo(self):
        length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(length) if length else b""
        text = f"{self.command} {self.path}\n{self.headers}{body.decode(errors='replace')}"
        self.reply(200, text.encode(), "text/plain", cache="no-store")

    do_POST = do_echo
    do_PUT = do_echo


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=9000)
    parser.add_argument("--delay-ms", type=int, default=50)
    args = parser.parse_args()

    Handler.delay_ms = args.delay_ms
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    server.daemon_threads = True
    server.request_queue_size = 1024
    print(f"Origin server on http://127.0.0.1:{args.port} (delay {args.delay_ms} ms)")
    server.serve_forever()


if __name__ == "__main__":
    main()
