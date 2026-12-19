#!/usr/bin/env python3
"""Minimal Telegram Bot API mock for end-to-end tests (sendMessage/getMe)."""
import argparse
import json
import os
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=18333)
    ap.add_argument('--token', required=True)
    ap.add_argument('--log-dir', required=True)
    args = ap.parse_args()
    os.makedirs(args.log_dir, exist_ok=True)
    log_path = os.path.join(args.log_dir, 'telegram.jsonl')
    lock = threading.Lock()

    def log(entry):
        entry['ts'] = time.time()
        with lock:
            with open(log_path, 'a', encoding='utf-8') as f:
                f.write(json.dumps(entry) + '\n')

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *a):
            pass

        def send_json(self, status, obj):
            body = json.dumps(obj).encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _token_ok(self):
            # Path is /bot<token>/<method>
            parts = self.path.split('?')[0].strip('/').split('/')
            return len(parts) == 2 and parts[0] == 'bot' + args.token, (parts[1] if len(parts) == 2 else '')

        def do_GET(self):
            ok, method = self._token_ok()
            log({'method': 'GET', 'method_name': method, 'token_ok': ok})
            if not ok:
                self.send_json(401, {'ok': False, 'error_code': 401, 'description': 'Unauthorized'})
                return
            if method == 'getMe':
                self.send_json(200, {'ok': True, 'result': {'id': 123456, 'is_bot': True, 'username': 'btcww_test_bot'}})
                return
            self.send_json(404, {'ok': False, 'description': 'Not Found'})

        def do_POST(self):
            length = int(self.headers.get('Content-Length', '0'))
            raw = self.rfile.read(length).decode('utf-8', 'replace')
            ok, method = self._token_ok()
            try:
                data = json.loads(raw) if raw else {}
            except Exception:
                data = {'_raw': raw}
            log({'method': 'POST', 'method_name': method, 'token_ok': ok, 'data': data})
            if not ok:
                self.send_json(401, {'ok': False, 'error_code': 401, 'description': 'Unauthorized'})
                return
            if method == 'sendMessage':
                if not data.get('chat_id') or not data.get('text'):
                    self.send_json(400, {'ok': False, 'description': 'Bad Request: chat_id and text required'})
                    return
                self.send_json(200, {'ok': True, 'result': {'message_id': 1, 'text': data['text']}})
                return
            self.send_json(404, {'ok': False, 'description': 'Not Found'})

    server = ThreadingHTTPServer(('127.0.0.1', args.port), Handler)
    print(f'mock telegram listening on 127.0.0.1:{args.port}', flush=True)
    server.serve_forever()


if __name__ == '__main__':
    main()
