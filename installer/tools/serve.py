#!/usr/bin/env python3
"""Serves the installer page on this computer, to try it before it is published.

    python3 installer/tools/serve.py <the folder of assemble.sh> [port]

Then http://localhost:8080/ in Chrome, Edge or Firefox.
"""
import functools
import http.server
import sys


class Handler(http.server.SimpleHTTPRequestHandler):
    # Whatever the system's own list says: a browser runs a module only with a script's type, and WebAssembly loads faster.
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map,
                      '.js': 'text/javascript', '.mjs': 'text/javascript', '.wasm': 'application/wasm'}

    def log_message(self, *args):
        pass


if len(sys.argv) < 2:
    sys.exit(__doc__)
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8080
server = http.server.ThreadingHTTPServer(('127.0.0.1', port), functools.partial(Handler, directory=sys.argv[1]))
print(f'http://localhost:{port}/  (Ctrl+C stops it)')
try:
    server.serve_forever()
except KeyboardInterrupt:
    pass
