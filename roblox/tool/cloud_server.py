#!/usr/bin/env python3
"""cloud_server.py — origin HTTP minimo para o Wave Cloud do hv-1 (bancada, nao e' o produto).

Implementa o contrato que rbx_cloud.cpp usa:
  GET  /manifest.json      -> o manifesto ({} quando ainda nao existe)
  PUT  /manifest.json      -> grava o manifesto publicado
  GET  /waves/<nome>.luau  -> blob da wave (404 se nao existe)
  PUT  /waves/<nome>.luau  -> grava o blob

E' servidor de TESTE: sem auth, sem TLS, sem concorrencia. O gate sobe este processo, roda o
--cloud-sync das duas "maquinas" (dois diretorios locais) e derruba.
"""
import http.server
import os
import sys

ROOT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.getcwd(), "cloud-origin")
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8796


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def _path(self):
        p = self.path.split("?")[0].lstrip("/")
        return p.replace("..", "_")

    def _send(self, code, body=b"", ctype="application/octet-stream"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        rel = self._path()
        full = os.path.join(ROOT, rel)
        if os.path.isfile(full):
            with open(full, "rb") as f:
                self._send(200, f.read())
        elif rel == "manifest.json":
            self._send(200, b'{"waves":{}}', "application/json")
        else:
            self._send(404, b"not found")

    def do_PUT(self):
        rel = self._path()
        full = os.path.join(ROOT, rel)
        os.makedirs(os.path.dirname(full), exist_ok=True) if os.path.dirname(full) else None
        n = int(self.headers.get("Content-Length", "0"))
        data = self.rfile.read(n) if n else b""
        with open(full, "wb") as f:
            f.write(data)
        self._send(200, b"ok")

    def log_message(self, format, *args):   # assinatura da classe base (Pyright cobra o nome)
        sys.stderr.write("%s %s\n" % (self.command if hasattr(self, "command") else "-", format % args))


if __name__ == "__main__":
    os.makedirs(ROOT, exist_ok=True)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("cloud origin em http://127.0.0.1:%d/ root=%s" % (PORT, ROOT), flush=True)
    srv.serve_forever()