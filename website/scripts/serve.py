#!/usr/bin/env python3
"""Shows website/out like GitHub Pages does, with byte ranges, so that videos can be rewound: scripts/serve.py [port]"""
import http.server, os, re, sys
class Pages(http.server.SimpleHTTPRequestHandler):
    def send_head(self):
        path, want = self.translate_path(self.path), re.fullmatch(r'bytes=(\d+)-(\d*)', self.headers.get('Range', ''))
        self.left = None
        if not want or not os.path.isfile(path): return super().send_head()
        size, start = os.path.getsize(path), int(want[1]); end = min(int(want[2] or size), size - 1)
        if start > end: self.send_error(416); return None
        f = open(path, 'rb'); f.seek(start); self.left = end - start + 1
        self.send_response(206)
        for k, v in (('Content-Type', self.guess_type(path)), ('Content-Range', f'bytes {start}-{end}/{size}'), ('Content-Length', str(self.left))): self.send_header(k, v)
        self.end_headers(); return f
    def copyfile(self, source, out):
        if self.left is None: return super().copyfile(source, out)
        while self.left > 0 and (data := source.read(min(65536, self.left))): out.write(data); self.left -= len(data)
    def end_headers(self):
        self.send_header('Accept-Ranges', 'bytes'); self.send_header('Cache-Control', 'no-cache'); super().end_headers()
    def log_message(self, *a): pass
out = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'out')
http.server.ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1]) if len(sys.argv) > 1 else 8800), lambda *a: Pages(*a, directory=out)).serve_forever()
