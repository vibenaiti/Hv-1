#!/usr/bin/env python3
"""e1_listener.py — efeito FORA do processo para o E1: escuta 127.0.0.1:8765 e grava cada requisicao em
C:/hv/e1_events.log (uma linha por evento, com nonce/corpo/ts). Encerra sozinho apos --life segundos."""
import http.server
import socketserver
import sys
import time

LOG = r"C:/hv/e1_events.log"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
LIFE = float(sys.argv[2]) if len(sys.argv) > 2 else 600.0
T0 = time.time()


class H(http.server.BaseHTTPRequestHandler):
    def _handle(self):
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n).decode("utf-8", "replace") if n else ""
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(f"{time.strftime('%Y-%m-%dT%H:%M:%S')}\t{self.command}\t{self.path}\t{body}\n")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.end_headers()
        self.wfile.write(b"ok")

    do_POST = _handle
    do_GET = _handle

    def log_message(self, *a):
        pass


class S(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == "__main__":
    open(LOG, "a", encoding="utf-8").write(f"# listener up port={PORT} at {time.strftime('%H:%M:%S')}\n")
    srv = S(("127.0.0.1", PORT), H)
    srv.timeout = 1.0
    while time.time() - T0 < LIFE:
        srv.handle_request()
    print("listener fim")