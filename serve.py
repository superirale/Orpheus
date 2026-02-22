#!/usr/bin/env python3
"""
serve.py — HTTP server with COOP/COEP headers for WebAssembly + SharedArrayBuffer.

Required for WasmWorkers / AudioWorklet builds that use -sWASM_WORKERS=1.
Chrome/Firefox require crossOriginIsolated=true (COOP+COEP) for SharedArrayBuffer.

Usage:  python3 serve.py [port]   (default port: 8080)
"""

import http.server
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080

class CoopCoepHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        super().end_headers()

    def log_message(self, fmt, *args):
        # Quieter logs — only print non-304 responses
        if args[1] != "304":
            super().log_message(fmt, *args)

if __name__ == "__main__":
    with http.server.HTTPServer(("", PORT), CoopCoepHandler) as httpd:
        print(f"Serving on http://localhost:{PORT}")
        print("COOP/COEP headers enabled — crossOriginIsolated will be true")
        httpd.serve_forever()
