#!/usr/bin/env python3
"""Integration test for cljn-cosmo :net/http APE binary against a local loopback server.
Tests: GET, POST, custom headers, gzip decompression, 304 Not Modified,
302 non-follow (no Authorization leak), timeout, mid-flight cancel+release, invalid URL.
"""
import gzip
import http.server
import socketserver
import subprocess
import sys
import threading
import time

BIN = sys.argv[1]


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        if self.path == "/ok":
            body = b'{"hello":"world","n":42}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("ETag", 'W/"CaseSensitiveTag123"')
            self.send_header("X-Echo-Auth", self.headers.get("Authorization", ""))
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/gzip":
            raw = b'{"compressed":true,"items":[' + b",".join(str(i).encode() for i in range(200)) + b"]}"
            gz = gzip.compress(raw)
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Encoding", "gzip")
            self.send_header("Content-Length", str(len(gz)))
            self.end_headers()
            self.wfile.write(gz)
        elif self.path == "/etag":
            if self.headers.get("If-None-Match") == 'W/"v1"':
                self.send_response(304)
                self.send_header("ETag", 'W/"v1"')
                self.end_headers()
            else:
                body = b'{"fresh":true}'
                self.send_response(200)
                self.send_header("ETag", 'W/"v1"')
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
        elif self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "http://127.0.0.1:1/should-not-follow")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/slow":
            time.sleep(2.5)
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"ok")
        else:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        data = self.rfile.read(n)
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class ReusableTCPServer(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


def run_probe(*args):
    p = subprocess.run(["sh", BIN, *args], capture_output=True, text=True, timeout=20)
    assert p.returncode == 0, f"probe failed rc={p.returncode}: {p.stdout}\n{p.stderr}"
    return p.stdout


def main():
    srv = ReusableTCPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    base = f"http://127.0.0.1:{port}"
    try:
        # 1. GET + custom header + case-sensitive ETag
        out = run_probe("GET", f"{base}/ok", "Authorization: Bearer secret123")
        assert "POLL 1" in out and "STATUS 200" in out, out
        assert 'W/"CaseSensitiveTag123"' in out, out
        assert "Bearer secret123" in out, out
        assert '{"hello":"world","n":42}' in out, out
        print("ok   GET + headers + case-sensitive ETag")

        # 2. Gzip decompression via miniz
        out = run_probe("GET", f"{base}/gzip", "Accept-Encoding: gzip")
        assert "POLL 1" in out and "STATUS 200" in out, out
        assert '{"compressed":true,"items":[0,1,2,' in out and ",199]}" in out, out
        print("ok   gzip auto-decompression")

        # 3. 304 Not Modified (bodyless)
        out = run_probe("GET", f"{base}/etag", 'If-None-Match: W/"v1"')
        assert "POLL 1" in out and "STATUS 304" in out and "BODY_LEN 0" in out, out
        print("ok   304 Not Modified (bodyless)")

        # 4. 302 does NOT auto-follow
        out = run_probe("GET", f"{base}/redirect", "Authorization: Bearer secret123")
        assert "POLL 1" in out and "STATUS 302" in out, out
        print("ok   302 non-follow (no cross-origin token leak)")

        # 5. POST echo
        payload = '{"pairs":["XETR:DE0007164600"]}'
        out = run_probe("POST", f"{base}/echo", "Content-Type: application/json", payload)
        assert "POLL 1" in out and "STATUS 200" in out and payload in out, out
        print("ok   POST JSON body")

        # 6. Timeout
        out = run_probe("GET", f"{base}/slow", "", "", "1000")
        assert "POLL -1" in out, out
        print("ok   timeout returns POLL -1")

        # 7. Mid-flight cancel + release (non-blocking, returns -3 after release)
        out = run_probe("cancel", f"{base}/slow")
        assert "canceled-and-released -3" in out, out
        print("ok   mid-flight cancel + release")

        # 8. Invalid URL
        out = run_probe("GET", "not-a-url")
        assert "POLL -1" in out and "Invalid URL" in out, out
        print("ok   invalid URL rejected cleanly")

        print("all loopback :net/http tests passed!")
    finally:
        srv.shutdown()
        srv.server_close()


if __name__ == "__main__":
    main()
