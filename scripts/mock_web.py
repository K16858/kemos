#!/usr/bin/env python3
"""Local HTTP(S) server for the socket syscall tests (served at 10.0.2.2)."""
import ssl
import subprocess
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HELLO = b"socket hello\n"
BIG = b"".join(b"line %04d\n" % i for i in range(150))


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        routes = {"/hello": HELLO, "/big": BIG}
        body = routes.get(self.path)
        self.send_response(200 if body is not None else 404)
        body = body if body is not None else b"missing\n"
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def make_server(port=0, bind="0.0.0.0", tls_dir=None):
    server = ThreadingHTTPServer((bind, port), Handler)
    if tls_dir is not None:
        cert, key = tls_dir + "/cert.pem", tls_dir + "/key.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec",
                        "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                        "-keyout", key, "-out", cert, "-days", "1",
                        "-subj", "/CN=10.0.2.2"],
                       check=True, capture_output=True)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        server.socket = context.wrap_socket(server.socket, server_side=True)
    return server
