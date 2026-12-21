# Test server for NetSurf's XMLHttpRequest and fetch: serves the test page
# and answers its requests (echo, redirects, statuses, text, bytes, slow)
import json, sys, time, os
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler

HERE = os.path.dirname(os.path.abspath(__file__))

class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, content_type='text/plain; charset=utf-8', extra=()):
        self.send_response(code)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(body)))
        for name, value in extra:
            self.send_header(name, value)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def handle_any(self):
        path = self.path.split('?')[0]
        length = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(length).decode('utf-8', 'replace') if length else ''
        if path.endswith('.html') or path.endswith('.js'):
            name = os.path.join(HERE, os.path.basename(path))
            data = open(name, 'rb').read()
            self.reply(200, data, 'text/html; charset=utf-8' if path.endswith('.html') else 'text/javascript')
        elif path == '/echo':
            info = {'method': self.command, 'path': self.path, 'body': body,
                    'headers': {k.lower(): v for k, v in self.headers.items()}}
            self.reply(200, json.dumps(info).encode(), 'application/json', [('X-Echo', 'yes'), ('X-Multi', 'a'), ('X-Multi', 'b')])
        elif path == '/r302':
            self.reply(302, b'moved', extra=[('Location', '/echo?from=302')])
        elif path == '/r307':
            self.reply(307, b'moved', extra=[('Location', 'echo?from=307')])
        elif path == '/status404':
            self.reply(404, b'nope')
        elif path == '/utf8':
            self.reply(200, 'h\u00e9llo \u2713'.encode())
        elif path == '/bytes':
            self.reply(200, bytes(range(1, 256)), 'application/octet-stream')
        elif path == '/slow':
            time.sleep(3)
            self.reply(200, b'late')
        else:
            self.reply(400, b'unknown')

    do_GET = do_POST = do_PUT = do_DELETE = do_HEAD = do_PATCH = do_OPTIONS = handle_any

ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1])), Handler).serve_forever()
