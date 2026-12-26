#!/usr/bin/env python3
"""A misbehaving film server for film_it.cpp (http, 127.0.0.1). The film is SIZE bytes; the byte at i is (i * 31 + (i >> 8) * 7) & 255.
Usage: film_server.py <port file>
  /open              ignores where a range ends: always to the end of the film
  /ok /slow          byte ranges, keep-alive (slow: 4 MB/s a connection)
  /link              302 to /ok
  /noranges /hls /404 /403   as they say
  /drop              every answer breaks off after 300 KB
  /stall             every third answer stops after 100 KB and says nothing more
  /expire            302 to /expiring/<n>, which answers 403 after 4 requests (the link gives a new one)
  /strict            a second request at the same time, or a second connection, is answered 403
  /closing           "Connection: close", and it is, after every answer (/slowclosing: 4 MB/s a connection too)
  /hushed            the same without saying so
  /limited           /closing with 1 MB/s a connection: more of them bring more
  /busy              the first two requests are answered 503
  /gone              404 for everything beyond 4 MB
  /dead              takes the request and never answers
  /thin              /closing on a line of 300 KB/s for all connections together, each answer 2.2 s away
  /starts/<name>     where the requests so far began
  /count/<name>      the requests so far"""
import http.server
import re
import socketserver
import sys
import threading
import time

SIZE = 64 * 1024 * 1024 + 777
WHOLE = 65536 * 256
TILE = bytes(((i * 31 + (i >> 8) * 7) & 255) for i in range(65536))
COUNT, LOCK, OPEN = {}, threading.Lock(), {}
STARTS, LINE = {}, threading.Lock()


def film(a, b):
    out = bytearray()
    while a <= b:
        k = a % 65536
        part = TILE[k:min(65536, k + b - a + 1)]
        out += part
        a += len(part)
    return bytes(out)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def small(self, code, body=b"", **headers):
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k.replace("_", "-"), v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def finish(self):
        with LOCK:
            OPEN.pop(self.client_address, None)
        super().finish()

    def do_GET(self):
        name = self.path.split("/")[1].split("?")[0]
        if name == "count":
            return self.small(200, str(COUNT.get(self.path.split("/")[2], 0)).encode())
        if name == "starts":
            return self.small(200, ",".join(map(str, STARTS.get(self.path.split("/")[2], []))).encode())
        with LOCK:
            n = COUNT[name] = COUNT.get(name, 0) + 1
            OPEN[self.client_address] = name
            others = sum(1 for k, v in OPEN.items() if v == name and k != self.client_address)
        if name == "link":
            return self.small(302, Location="/ok", Set_Cookie="a=b")
        if name == "expire":
            return self.small(302, Location="/expiring" + str(n))
        if re.match(r"expiring\d+$", name) and n > 4:
            return self.small(403, b"expired")
        if name in ("404", "403"):
            return self.small(int(name), b"no" * 50)
        if name == "strict" and others:
            return self.small(403, b"one at a time")
        if name == "busy" and n <= 2:
            return self.small(503, b"busy")
        if name == "hls":
            return self.small(200, b"#EXTM3U\n", Content_Type="application/vnd.apple.mpegurl")
        if name == "dead":
            time.sleep(30)
            self.close_connection = True
            return None
        m = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        a, b = (int(m.group(1)), min(SIZE - 1, int(m.group(2) or SIZE))) if m else (0, SIZE - 1)
        with LOCK:
            STARTS.setdefault(name, []).append(a)
        if name == "thin":
            time.sleep(2.2)
        if name == "open":
            b = SIZE - 1
        if name == "gone" and b >= 4 << 20:
            return self.small(404, b"gone")
        if name == "noranges":
            a, b = 0, SIZE - 1
            self.send_response(200)
        else:
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, SIZE))
        if name in ("closing", "slowclosing", "limited", "thin"):
            self.send_header("Connection", "close")
        if name == "hushed":
            self.close_connection = True
        self.send_header("Content-Type", "video/mp4")
        self.send_header("Content-Length", str(b - a + 1))
        self.end_headers()
        sent = 0
        try:
            while a <= b:
                part = film(a, min(b, a + (16383 if name == "thin" else 65535)))
                if name == "thin":
                    with LINE:
                        time.sleep(len(part) / 3e5)
                if name == "drop" and sent + len(part) > 300000 and b - a + 1 + sent > 300000:
                    self.close_connection = True
                    return None
                if name == "stall" and n % 3 == 0 and sent > 100000:
                    time.sleep(20)
                    self.close_connection = True
                    return None
                self.wfile.write(part)
                a += len(part)
                sent += len(part)
                if name in ("slow", "slowclosing", "limited"):
                    time.sleep(len(part) / (1e6 if name == "limited" else 4e6))
        except OSError:
            self.close_connection = True


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    request_queue_size = 64


s = Server(("127.0.0.1", 0), Handler)
open(sys.argv[1], "w").write(str(s.server_address[1]))
s.serve_forever()
