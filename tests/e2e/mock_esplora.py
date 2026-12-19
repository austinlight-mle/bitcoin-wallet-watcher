#!/usr/bin/env python3
"""Minimal Esplora-compatible REST server backed by a regtest bitcoind.

Test-only helper: exposes /address/<addr>/utxo, /fee-estimates and POST /tx so the
real application HTTP client can be exercised against a real Bitcoin node.
"""
import argparse
import json
import os
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import requests


class Rpc:
    def __init__(self, url, user, password):
        self.url = url
        self.auth = (user, password)
        self.id = 0

    def call(self, method, params=None):
        self.id += 1
        r = requests.post(self.url, auth=self.auth, timeout=60,
                          json={'jsonrpc': '1.0', 'id': self.id, 'method': method, 'params': params or []})
        data = r.json()
        if data.get('error'):
            raise RuntimeError(f"{method}: {data['error']}")
        return data['result']


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=18332)
    ap.add_argument('--rpc-url', default='http://127.0.0.1:18443/')
    ap.add_argument('--rpc-user', default='btcww')
    ap.add_argument('--rpc-password', default='btcwwpass')
    ap.add_argument('--log-dir', required=True)
    args = ap.parse_args()
    os.makedirs(args.log_dir, exist_ok=True)
    log_path = os.path.join(args.log_dir, 'esplora.jsonl')
    fee_path = os.path.join(args.log_dir, 'fee_estimates.json')
    rate_limit_path = os.path.join(args.log_dir, 'rate_limit.json')
    lock = threading.Lock()
    rl_lock = threading.Lock()
    rl_state = {'until': 0.0, 'retry_after': 0, 'remaining': 0, 'cooldown': 1.0}
    rpc = Rpc(args.rpc_url, args.rpc_user, args.rpc_password)

    def rate_limit_hit():
        """Test hook: a rate_limit.json file makes the next GET(s) return HTTP 429.

        File format: {"requests": 1, "retry_after": 4, "cooldown": 1.0}
        All GETs during the cooldown window also receive 429 so a retrying client
        must wait before trying again.
        """
        now = time.time()
        with rl_lock:
            if now < rl_state['until']:
                return True, int(rl_state['retry_after'])
            if rl_state['remaining'] <= 0 and os.path.exists(rate_limit_path):
                try:
                    with open(rate_limit_path, encoding='utf-8') as f:
                        cfg = json.load(f)
                    os.remove(rate_limit_path)
                    rl_state['remaining'] = int(cfg.get('requests', 1))
                    rl_state['retry_after'] = int(cfg.get('retry_after', 1))
                    rl_state['cooldown'] = float(cfg.get('cooldown', 1.0))
                except Exception:
                    pass
            if rl_state['remaining'] > 0:
                rl_state['remaining'] -= 1
                rl_state['until'] = now + float(rl_state['cooldown'])
                return True, int(rl_state['retry_after'])
            return False, 0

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

        def send_text(self, status, text):
            body = text.encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', 'text/plain')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split('?')[0]
            limited, retry_after = (False, 0) if path.startswith('/batch') else rate_limit_hit()
            if limited:
                log({'method': 'GET', 'path': path, 'event': 'rate_limited', 'retry_after': retry_after})
                body = b'rate limited (mock)'
                self.send_response(429)
                self.send_header('Content-Type', 'text/plain')
                self.send_header('Retry-After', str(retry_after))
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            log({'method': 'GET', 'path': self.path})
            try:
                if path == '/batch/balance':
                    # Batch balance endpoint used by BlockchainInfoClient when BTCWW_BATCH_API_BASE is set.
                    qs = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
                    active = qs.get('active', [''])[0]
                    addrs = [a for a in active.split('|') if a]
                    result = {}
                    for a in addrs:
                        res = rpc.call('scantxoutset', ['start', [f'addr({a})']])
                        sats = int(round(float(res.get('total_amount', 0)) * 1e8))
                        result[a] = {'final_balance': sats, 'n_tx': 0, 'total_received': sats}
                    log({'event': 'batch', 'count': len(addrs)})
                    self.send_json(200, result)
                    return
                if path.startswith('/address/') and path.endswith('/utxo'):
                    addr = path[len('/address/'):-len('/utxo')]
                    res = rpc.call('scantxoutset', ['start', [f'addr({addr})']])
                    utxos = []
                    for u in res.get('unspents', []):
                        utxos.append({
                            'txid': u['txid'],
                            'vout': u['vout'],
                            'value': int(round(float(u['amount']) * 1e8)),
                            'status': {'confirmed': True, 'block_height': u.get('height', 0)},
                        })
                    # Deterministic ordering similar to Esplora.
                    utxos.sort(key=lambda x: (x['txid'], x['vout']))
                    self.send_json(200, utxos)
                    return
                if path == '/fee-estimates':
                    fees = {'1': 3.0, '2': 1.5, '3': 1.2, '6': 1.0}
                    if os.path.exists(fee_path):
                        with open(fee_path, encoding='utf-8') as f:
                            fees = json.load(f)
                    self.send_json(200, fees)
                    return
                if path == '/blocks/tip/height':
                    self.send_text(200, str(rpc.call('getblockcount')))
                    return
                self.send_text(404, 'not found')
            except Exception as e:
                log({'method': 'GET', 'path': path, 'error': str(e)})
                self.send_text(500, str(e))

        def do_POST(self):
            length = int(self.headers.get('Content-Length', '0'))
            body = self.rfile.read(length).decode('utf-8', 'replace').strip()
            log({'method': 'POST', 'path': self.path, 'body': body, 'content_type': self.headers.get('Content-Type')})
            if self.path == '/tx':
                try:
                    txid = rpc.call('sendrawtransaction', [body])
                    log({'event': 'broadcast_ok', 'txid': txid})
                    self.send_text(200, txid)
                except Exception as e:
                    log({'event': 'broadcast_error', 'error': str(e)})
                    self.send_text(400, str(e))
                return
            self.send_text(404, 'not found')

    server = ThreadingHTTPServer(('127.0.0.1', args.port), Handler)
    print(f'mock esplora listening on 127.0.0.1:{args.port}', flush=True)
    server.serve_forever()


if __name__ == '__main__':
    main()
