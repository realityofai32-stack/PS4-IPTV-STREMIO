#!/usr/bin/env python3
"""A film on a far server, for measuring how long a player takes to open it. Local only (127.0.0.1).

Two HTTPS hosts, as an add-on's link: the first answers 302 to the second, which holds the file (byte ranges,
keep-alive). In front of each stands a relay that makes the way long:
  rtt       a new connection answers one round trip later; every byte takes half of it each way
  conn      Mbit/s one connection can have at most (a window over the round trip; a busy server)
  line      Mbit/s all of them have together (the viewer's connection)
  start     TCP's slow start: 14 KB in the first round trip, twice as much in each one after
Every connection and request goes to <log> as a line of JSON (seconds since the first).

Usage: far_host.py <file> <port> <certs dir> <log> [rtt=80] [conn=0] [line=0] [think=30] [plain=0] [one=0] [ranges=1] [close=0]
  think   ms the servers take for an answer
  plain   1: http instead of https
  one     1: a second connection at the same time is answered 403 (a provider's limit)
  ranges  0: the server ignores Range
  close   1: the second host ends the connection after every answer (a debrid service's download servers)
The film: https://localhost:<port>/play -> https://localhost:<port + 1>/film.mkv"""
import asyncio
import json
import os
import ssl
import subprocess
import sys
import time

FILE, PORT, CERTS, LOG = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
OPT = {"rtt": 80.0, "conn": 0.0, "line": 0.0, "think": 30.0, "plain": 0.0, "one": 0.0, "ranges": 1.0, "close": 0.0}
for a in sys.argv[5:]:
    k, v = a.split("=")
    OPT[k] = float(v)
SIZE = os.path.getsize(FILE)
T0 = None
OPEN = 0
LINE_FREE = 0.0
BLOCK = 16384


def note(**k):
    global T0
    now = time.monotonic()
    if T0 is None:
        T0 = now
    with open(LOG, "a") as f:
        f.write(json.dumps({"t": round(now - T0, 3), **k}) + "\n")


def certificates():
    p = lambda n: os.path.join(CERTS, n)
    if os.path.exists(p("leaf.crt")):
        return
    os.makedirs(CERTS, exist_ok=True)
    run = lambda *c: subprocess.run(c, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", p("ca.key"), "-out", p("ca.crt"), "-days",
        "30", "-subj", "/CN=V7 Test Root", "-addext", "basicConstraints=critical,CA:TRUE")
    run("openssl", "req", "-newkey", "rsa:2048", "-nodes", "-keyout", p("leaf.key"), "-out", p("leaf.csr"), "-subj",
        "/CN=localhost")
    with open(p("leaf.ext"), "w") as f:
        f.write("subjectAltName=DNS:localhost,IP:127.0.0.1\n")
    run("openssl", "x509", "-req", "-in", p("leaf.csr"), "-CA", p("ca.crt"), "-CAkey", p("ca.key"), "-CAcreateserial",
        "-out", p("leaf.crt"), "-days", "30", "-extfile", p("leaf.ext"))


async def way(reader, writer, half, shaped):
    """one direction: every piece leaves half a round trip after it came, no faster than allowed"""
    global LINE_FREE
    queue = asyncio.Queue(maxsize=0)
    held = 0
    room = asyncio.Event()
    room.set()

    async def take():
        nonlocal held
        window, used, began, free = 14600, 0, None, 0.0
        global LINE_FREE
        while True:
            await room.wait()
            data = await reader.read(BLOCK)
            now = time.monotonic()
            due = now
            if shaped and data:
                rtt = OPT["rtt"] / 1000
                if began is None or now - began > 4 * rtt + 1:      # new, or idle for a while: slow start (again)
                    window, used, began = 14600, 0, now
                while used + len(data) > window:                    # this round trip's share is used up
                    began += rtt
                    used = 0
                    window = min(window * 2, 1 << 23)
                used += len(data)
                due = max(due, began)
                if OPT["conn"]:
                    free = max(free, due) + len(data) * 8 / (OPT["conn"] * 1e6)
                    due = max(due, free)
                if OPT["line"]:
                    LINE_FREE = max(LINE_FREE, due) + len(data) * 8 / (OPT["line"] * 1e6)
                    due = max(due, LINE_FREE)
            held += len(data)
            if held > 1 << 19:
                room.clear()
            await queue.put((due + half, data))
            if not data:
                return

    task = asyncio.ensure_future(take())
    try:
        while True:
            due, data = await queue.get()
            wait = due - time.monotonic()
            if wait > 0:
                await asyncio.sleep(wait)
            if not data:
                break
            writer.write(data)
            await writer.drain()
            held -= len(data)
            if held < 1 << 18:
                room.set()
    except (ConnectionError, asyncio.CancelledError):
        pass
    finally:
        task.cancel()
        writer.close()


def relay(name, target):
    async def go(reader, writer):
        note(what="connection", to=name)
        await asyncio.sleep(OPT["rtt"] / 1000)        # SYN and its answer
        r, w = await asyncio.open_connection("127.0.0.1", target)
        half = OPT["rtt"] / 2000
        await asyncio.gather(way(reader, w, half, False), way(r, writer, half, True))
    return go


async def serve(reader, writer, second):
    global OPEN
    OPEN += second
    try:
        while True:
            head = await reader.readuntil(b"\r\n\r\n")
            lines = head.decode("latin1").split("\r\n")
            rng = next((x.split("=")[1] for x in lines if x.lower().startswith("range:")), None)
            note(what="request", to="film" if second else "link", line=lines[0], range=rng, open=OPEN)
            await asyncio.sleep(OPT["think"] / 1000)
            if not second:
                scheme = "http" if OPT["plain"] else "https"
                writer.write(("HTTP/1.1 302 Found\r\nLocation: %s://localhost:%d/film.mkv?token=x\r\nContent-Length: 0\r\n"
                              "\r\n" % (scheme, PORT + 1)).encode())
                continue
            if OPT["one"] and OPEN > 1:
                writer.write(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
                continue
            a, b, code = 0, SIZE - 1, 200
            if rng and OPT["ranges"]:
                x, _, y = rng.partition("-")
                if x:
                    a, b, code = int(x), min(int(y), SIZE - 1) if y else SIZE - 1, 206
                else:
                    a, code = max(0, SIZE - int(y)), 206
            if a >= SIZE:
                writer.write(b"HTTP/1.1 416 Range\r\nContent-Range: bytes */%d\r\nContent-Length: 0\r\n\r\n" % SIZE)
                continue
            closing = "Connection: close\r\n" if OPT["close"] else ""
            extra = "Content-Range: bytes %d-%d/%d\r\nAccept-Ranges: bytes\r\n" % (a, b, SIZE) if code == 206 else ""
            writer.write(("HTTP/1.1 %d OK\r\nContent-Type: video/x-matroska\r\n%s%sContent-Length: %d\r\n\r\n"
                          % (code, extra, closing, b - a + 1)).encode())
            sent = 0
            with open(FILE, "rb") as f:
                f.seek(a)
                left = b - a + 1
                while left > 0:
                    data = f.read(min(65536, left))
                    writer.write(data)
                    await writer.drain()
                    left -= len(data)
                    sent += len(data)
            if OPT["close"]:
                return
    except (asyncio.IncompleteReadError, ConnectionError, ssl.SSLError):
        pass
    finally:
        OPEN -= second
        note(what="closed", to="film" if second else "link")
        writer.close()


async def main():
    certificates()
    tls = None
    if not OPT["plain"]:
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(os.path.join(CERTS, "leaf.crt"), os.path.join(CERTS, "leaf.key"))
    for i, name in enumerate(("link", "film")):
        await asyncio.start_server(lambda r, w, s=i: serve(r, w, s), "127.0.0.1", PORT + 10 + i, ssl=tls, limit=1 << 16)
        await asyncio.start_server(relay(name, PORT + 10 + i), "127.0.0.1", PORT + i)
    print("ready", flush=True)
    await asyncio.Event().wait()


asyncio.run(main())
