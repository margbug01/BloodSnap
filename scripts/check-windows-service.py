"""Check the Windows translation client against a loopback-only fixture."""
import json
from http.server import BaseHTTPRequestHandler, HTTPServer
import subprocess
import sys
import threading


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        assert self.path == '/v1/chat/completions'
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        assert body['model'] == 'local-test'
        source = body['messages'][1]['content']
        if source == 'redirect':
            self.send_response(302)
            self.send_header('Location', '/unexpected')
            self.end_headers()
            return
        self.send_response(200)
        self.end_headers()
        if source == 'invalid':
            self.wfile.write(b'{')
        else:
            assert source == 'Hello "world"\n中文'
            reply = {'choices': [{'message': {'content': 'Testing 测试'}}]}
            self.wfile.write(json.dumps(reply).encode())


with HTTPServer(('127.0.0.1', 0), Handler) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    subprocess.run([sys.argv[1], str(server.server_port)], check=True, timeout=20)
    server.shutdown()
