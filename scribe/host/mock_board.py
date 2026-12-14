#!/usr/bin/env python3
"""A stand-in for the Scribe board's HTTP API (scribe/firmware/main/web.c), for working on the
Android app or scripts without hardware. Serves the day files in a directory (e.g. what
scribe_host wrote) and, with --talk, appends a made-up line every few seconds (or, with
--say FILE, the lines of FILE in turn: e.g. a transcript scribe_host wrote). At / it serves
the firmware's own page, taken from web.c.

    python3 mock_board.py --dir demo_out --token 0123456789abcdef [--port 8080] [--talk] [--say FILE]
"""
import argparse
import json
import os
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

ARGS = None
LIVE = []  # (seq, line)
LOCK = threading.Lock()
CLOCK_OFFSET = [0.0]
SAFE = re.compile(r"^[A-Za-z0-9._-]+(/[A-Za-z0-9._-]+)?$")


def now():
    return time.time() + CLOCK_OFFSET[0]


def append_line(text):
    t = time.localtime(now())
    day = time.strftime("%Y-%m-%d", t)
    path = os.path.join(ARGS.dir, day + ".txt")
    new = not os.path.exists(path)
    line = "[%s] %s" % (time.strftime("%H:%M:%S", t), text)
    with open(path, "a") as f:
        if new:
            f.write('# BabyTalk Scribe transcript, %s, device "mock", local time UTC%s\n' % (day, time.strftime("%z", t)))
        f.write(line + "\n")
    with LOCK:
        LIVE.append((len(LIVE) + 1, line))


def talker():
    if ARGS.say:
        said = [l.split("] ", 1)[-1].strip() for l in open(ARGS.say) if l.strip() and not l.startswith("#")]
    else:
        words = "the kettle is on did you see the post we should leave at five".split()
        said = [" ".join(words[i: i + 6]) for i in range(5)]
    i = 0
    while True:
        time.sleep(4)
        append_line(said[i % len(said)])
        i += 1


def firmware_page():
    """The page web.c serves at /, from its C string literal."""
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "firmware", "main", "web.c")
    try:
        text = open(src).read()
        body = text.split("static const char PAGE[] =", 1)[1].split(";\n", 1)[0]
        parts = re.findall(r'"((?:[^"\\]|\\.)*)"', body)
        return "".join(parts).encode().decode("unicode_escape")
    except (OSError, IndexError):
        return "<p>mock BabyTalk Scribe board</p>"


class H(BaseHTTPRequestHandler):
    def ok(self, body, ctype="application/json", extra=None):
        b = body if isinstance(body, bytes) else body.encode()
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(b)

    def err(self, code, msg):
        b = json.dumps({"error": msg}).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def authed(self, q):
        h = self.headers.get("Authorization", "")
        tok = h[7:] if h.startswith("Bearer ") else q.get("token", [""])[0]
        return tok == ARGS.token

    def do_GET(self):
        u = urlparse(self.path)
        q = parse_qs(u.query)
        if u.path == "/":
            return self.ok(firmware_page(), "text/html")
        if not self.authed(q):
            return self.err(401, "api_token required")
        if u.path == "/api/status":
            return self.ok(json.dumps({
                "app": "babytalk-scribe", "version": "0.1.0", "device": "mock", "time_ms": int(now() * 1000),
                "clock_ok": True, "tz": os.environ.get("TZ", "UTC0"), "uptime_s": 1, "ip": "127.0.0.1",
                "network": "station", "model": "citrinet256_noisy_int8.mmrt, int8, 9.3 MB, dictionary of 50000 words", "listening": True,
                "sd": {"ok": True, "total_mb": 30000, "free_mb": 29000}, "keep_audio": 0, "stretches": len(LIVE),
                "lines": len(LIVE), "empty": 0, "skipped": 0, "write_errors": 0, "queued": 0, "level_db": -60,
                "floor_db": -62, "in_speech": False, "last_ms": 400, "last_audio_ms": 2000,
                "last_line": LIVE[-1][1] if LIVE else "", "internal_free": 50000, "psram_free": 4000000}))
        if u.path == "/api/files":
            sub = q.get("dir", [""])[0]
            if sub and not SAFE.match(sub):
                return self.err(400, "bad dir")
            d = os.path.join(ARGS.dir, sub)
            out = []
            for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
                p = os.path.join(d, n)
                if sub and n.lower().endswith(".wav") or not sub and n.endswith(".txt"):
                    out.append({"name": n, "size": os.path.getsize(p)})
                elif not sub and os.path.isdir(p):
                    out.append({"name": n, "size": 0, "dir": True})
            return self.ok(json.dumps(out))
        if u.path == "/api/file":
            name = q.get("name", [""])[0]
            if not SAFE.match(name) or ".." in name:
                return self.err(400, "bad name")
            p = os.path.join(ARGS.dir, name)
            if not os.path.isfile(p):
                return self.err(404, "no such file")
            off = int(q.get("offset", ["0"])[0])
            data = open(p, "rb").read()
            return self.ok(data[min(off, len(data)):], "text/plain", {"X-File-Size": str(len(data))})
        if u.path == "/api/live":
            after = int(q.get("after", ["0"])[0])
            with LOCK:
                lines = [{"seq": s, "line": l} for s, l in LIVE[-32:] if s > after]
                seq = LIVE[-1][0] if LIVE else 0
            return self.ok(json.dumps({"seq": seq, "lines": lines}))
        self.err(404, "no such endpoint")

    def do_POST(self):
        u = urlparse(self.path)
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n).decode()
        if not self.authed(parse_qs(u.query)):
            return self.err(401, "api_token required")
        if u.path == "/api/time":
            f = parse_qs(body)
            if "epoch_ms" in f:
                CLOCK_OFFSET[0] = int(f["epoch_ms"][0]) / 1000 - time.time()
            print("set time:", f)
            return self.ok('{"ok":true}')
        if u.path == "/api/config":
            print("config:", body)
            return self.ok('{"keys":1,"saved":true}')
        if u.path == "/api/restart":
            return self.ok('{"ok":true}')
        self.err(404, "no such endpoint")


def main():
    global ARGS
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default="demo_out")
    ap.add_argument("--token", default="0123456789abcdef")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--talk", action="store_true")
    ap.add_argument("--say", help="with --talk: lines to 'hear', from this transcript or text file")
    ARGS = ap.parse_args()
    os.makedirs(ARGS.dir, exist_ok=True)
    if ARGS.talk:
        threading.Thread(target=talker, daemon=True).start()
    print("mock board on :%d, token %s, files in %s" % (ARGS.port, ARGS.token, ARGS.dir))
    try:
        ThreadingHTTPServer(("0.0.0.0", ARGS.port), H).serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
