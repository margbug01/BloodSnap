import http.server
import json
import os
import subprocess
import threading


class Model(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        assert request['model'] == 'synthetic'
        assert 'Authorization' not in self.headers
        result = {'choices': [{'message': {'content': json.dumps(['测试'])}}]}
        data = {'/large': b'x' * 2097153, '/bad': b'{'}.get(self.path, json.dumps(result).encode())
        self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)


with http.server.HTTPServer(('127.0.0.1', 0), Model) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ, BLOODSNAP_TEST_MODEL_PORT=str(server.server_port))
    subprocess.run(['bash', 'scripts/check-overlay.sh', '--lifetime'], env=env, check=True)
