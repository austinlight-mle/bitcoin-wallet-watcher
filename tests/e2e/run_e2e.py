#!/usr/bin/env python3
"""End-to-end test: real application UI + real regtest bitcoind + mock Esplora/Telegram.

Requires:
  - Windows with an interactive desktop session (UI is driven via window messages)
  - Python packages: requests, pillow, pywinauto
  - Bitcoin Core binaries (bitcoind.exe, bitcoin-cli.exe), path via --bitcoin-bin or BITCOIN_BIN
  - A built dist/BtcWalletWatcher.exe (run build.ps1 first)

The test uses only synthetic, publicly known regtest keys from tests/fixtures.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time

import requests

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tests'))

from ui_driver import *  # noqa: E402

RPC_PORT = 18443
P2P_PORT = 18444
ESPLORA_PORT = 18332
TELEGRAM_PORT = 18333
RPC_USER = 'btcww'
RPC_PASSWORD = 'btcwwpass'
TG_TOKEN = '123456789:AAFakeToken_For_Regtest'
TG_CHAT = '555000111'
DEST_TOTAL_1 = 0.01299579   # 2 sweeps: (0.01 - 254 sats) + (0.003 - 167 sats)
DEST_TOTAL_2 = 0.01389325   # + w3 sweep: 0.0009 - 254 sats
DEST_TOTAL_3 = 0.01394158   # + w4 sweep after threshold change: 0.00005 - 167 sats
DEST_TOTAL_4 = 0.01498824   # + re-sweeps of already-swept w1/w2: (0.0008-167)+(0.00025-167) sats


class E2E:
    def __init__(self, args):
        self.args = args
        self.rt = os.path.join(ROOT, 'tests', 'e2e_runtime')
        self.bin = args.bitcoin_bin
        self.bitcoind = os.path.join(self.bin, 'bitcoind.exe')
        self.cli_exe = os.path.join(self.bin, 'bitcoin-cli.exe')
        self.exe = os.path.join(ROOT, 'dist', 'BtcWalletWatcher.exe')
        self.fx = json.load(open(os.path.join(ROOT, 'tests', 'fixtures', 'expected_wallets.json'), encoding='utf-8'))
        self.w = {x['name']: x for x in self.fx['wallets']}
        self.dest = self.fx['destination_regtest']
        self.procs = []
        self.app_proc = None
        self.checks = []

    # ------------------------------------------------------------------ utils
    def check(self, cond, msg):
        self.checks.append((bool(cond), msg))
        print(('  PASS  ' if cond else '  FAIL  ') + msg, flush=True)
        if not cond:
            raise AssertionError(msg)

    def wait_for(self, fn, timeout, what, interval=0.15):
        end = time.time() + timeout
        last = None
        while time.time() < end:
            try:
                last = fn()
                if last:
                    return last
            except Exception as e:  # noqa: BLE001
                last = e
            time.sleep(interval)
        raise AssertionError(f'timeout waiting for {what} (last={last!r})')

    def cli(self, *args):
        cmd = [self.cli_exe, '-regtest', f'-datadir={self.bitdir}', f'-rpcuser={RPC_USER}',
               f'-rpcpassword={RPC_PASSWORD}', f'-rpcport={RPC_PORT}', '-rpcwallet=testwallet'] + list(args)
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=90)
        if r.returncode != 0:
            raise RuntimeError(f'bitcoin-cli {args} failed: {r.stdout} {r.stderr}')
        return r.stdout.strip()

    def rpc(self, *args):
        out = self.cli(*args)
        try:
            return json.loads(out)
        except Exception:
            return out

    def mine(self, n=1):
        addr = self.cli('getnewaddress', '', 'bech32m')
        self.cli('generatetoaddress', str(n), addr)

    @staticmethod
    def short_addr(addr):
        return addr[:12] + '\u2026' + addr[-6:]

    def dst_balance(self):
        d = self.rpc('scantxoutset', 'start', json.dumps([f'addr({self.dest})']))
        return round(float(d['total_amount']), 8), len(d['unspents'])

    def wallet_balance(self, addr):
        d = self.rpc('scantxoutset', 'start', json.dumps([f'addr({addr})']))
        return round(float(d['total_amount']), 8), len(d['unspents'])

    def esplora_events(self):
        p = os.path.join(self.logs, 'esplora.jsonl')
        if not os.path.exists(p):
            return []
        with open(p, encoding='utf-8') as f:
            return [json.loads(l) for l in f if l.strip()]

    def telegram_messages(self):
        p = os.path.join(self.logs, 'telegram.jsonl')
        if not os.path.exists(p):
            return []
        with open(p, encoding='utf-8') as f:
            return [json.loads(l) for l in f if l.strip() and json.loads(l).get('method_name') == 'sendMessage']

    def broadcast_count(self):
        return sum(1 for e in self.esplora_events() if e.get('event') == 'broadcast_ok')

    def app_log(self):
        p = os.path.join(self.appdata, 'logs', 'app.log')
        if not os.path.exists(p):
            return []
        with open(p, encoding='utf-8') as f:
            return f.read().splitlines()

    def log_count(self, needle):
        return sum(1 for l in self.app_log() if needle in l)

    def shot(self, hwnd, name):
        if self.args.no_screenshots:
            return
        try:
            if hwnd and win32gui.IsWindow(hwnd) and win32gui.GetClassName(hwnd) == 'BtcWalletWatcherMainWnd':
                # Clear hover state so row tooltips do not cover the table in screenshots.
                win32gui.SendMessage(hwnd, 0x02A3, 0, 0)  # WM_MOUSELEAVE
                time.sleep(0.25)
            shot_window(hwnd, os.path.join(self.rt, 'shots', name))
        except Exception as e:  # noqa: BLE001
            print(f'  (screenshot skipped: {e})', flush=True)

    # ------------------------------------------------------------------ setup
    def start_node_and_servers(self):
        if os.path.exists(self.rt):
            shutil.rmtree(self.rt)
        os.makedirs(os.path.join(self.rt, 'shots'), exist_ok=True)
        os.makedirs(os.path.join(self.rt, 'logs'), exist_ok=True)
        self.bitdir = os.path.join(self.rt, 'bitcoin')
        os.makedirs(self.bitdir, exist_ok=True)
        self.logs = os.path.join(self.rt, 'logs')
        self.appdata = os.path.join(self.rt, 'appdata')
        with open(os.path.join(self.logs, 'fee_estimates.json'), 'w', encoding='utf-8') as f:
            json.dump({'1': 3.0, '2': 1.5, '3': 1.2, '6': 1.0}, f)
        log = open(os.path.join(self.logs, 'bitcoind.log'), 'w', encoding='utf-8')
        bd = subprocess.Popen([self.bitcoind, '-regtest', f'-datadir={self.bitdir}', f'-rpcuser={RPC_USER}',
                               f'-rpcpassword={RPC_PASSWORD}', f'-rpcport={RPC_PORT}', f'-port={P2P_PORT}',
                               '-fallbackfee=0.0001', '-listen=0'], stdout=log, stderr=subprocess.STDOUT)
        self.procs.append(bd)
        self.wait_for(lambda: requests.post(f'http://127.0.0.1:{RPC_PORT}/', auth=(RPC_USER, RPC_PASSWORD), timeout=3,
                                            json={'jsonrpc': '1.0', 'id': 1, 'method': 'getblockcount', 'params': []}
                                            ).status_code == 200, 30, 'bitcoind RPC')
        self.cli('createwallet', 'testwallet')
        self.mine(101)
        self.cli('sendtoaddress', self.w['w1']['address'], '0.006')
        self.cli('sendtoaddress', self.w['w1']['address'], '0.004')
        self.cli('sendtoaddress', self.w['w2']['address'], '0.003')
        self.cli('sendtoaddress', self.w['w3']['address'], '0.0002')
        self.cli('sendtoaddress', self.w['w4']['address'], '0.00005')
        self.mine(1)

        py = sys.executable
        for script, extra in [('mock_esplora.py', ['--port', str(ESPLORA_PORT)]),
                              ('mock_telegram.py', ['--port', str(TELEGRAM_PORT), '--token', TG_TOKEN])]:
            p = subprocess.Popen([py, '-I', os.path.join(ROOT, 'tests', 'e2e', script), '--log-dir', self.logs] + extra,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.procs.append(p)
        self.wait_for(lambda: requests.get(f'http://127.0.0.1:{ESPLORA_PORT}/fee-estimates', timeout=2).status_code == 200,
                      10, 'mock esplora')
        self.wait_for(lambda: requests.get(f'http://127.0.0.1:{TELEGRAM_PORT}/', timeout=2).status_code in (401, 404, 200),
                      10, 'mock telegram')
        env_path = os.path.join(self.rt, 'e2e.env')
        with open(env_path, 'w', encoding='utf-8') as f:
            f.write(f'DESTINATION_ADDRESS={self.dest}\n'
                    f'TELEGRAM_BOT_TOKEN={TG_TOKEN}\n'
                    f'TELEGRAM_CHAT_ID={TG_CHAT}\n'
                    'NETWORK=regtest\n'
                    f'BITCOIN_API_URL=http://127.0.0.1:{ESPLORA_PORT}\n'
                    'MONITOR_INTERVAL_SECONDS=5\n'
                    'THRESHOLD_BTC=0.0005\n'
                    'FEE_RATE_SAT_VB=0\n')
        self.env_path = env_path

    def launch_app(self, use_env=True):
        env = os.environ.copy()
        env['BTCWW_TELEGRAM_API_BASE'] = f'http://127.0.0.1:{TELEGRAM_PORT}'
        # Force the mainnet batch-balance fast path for the local mock (regtest otherwise disables it).
        env['BTCWW_BATCH_API_BASE'] = f'http://127.0.0.1:{ESPLORA_PORT}/batch'
        cmd = [self.exe, '--data-dir', self.appdata]
        if use_env:
            cmd += ['--env-file', self.env_path]
        self.app_proc = subprocess.Popen(cmd, env=env, close_fds=True)
        h = self.wait_for(find_main, 12, 'main window')
        time.sleep(0.8)
        return h

    def import_csv(self, h, path):
        W, H = client_size(h)
        click_client(h, W - 262, 32)
        fd = self.wait_for(lambda: win32gui.FindWindow('#32770', 'Import wallet file'), 8, 'open file dialog')
        time.sleep(1.0)
        edit = find_child(fd, 'Edit', 1148)
        win32gui.SendMessage(edit, win32con.WM_SETTEXT, 0, os.path.abspath(path))
        time.sleep(0.4)
        win32gui.PostMessage(find_child(fd, 'Button', 1), win32con.BM_CLICK, 0, 0)
        m = self.wait_for(lambda: win32gui.FindWindow('BtcwwMappingDlg', None), 10, 'mapping dialog')
        time.sleep(0.6)
        self.shot(m, '02_mapping.png')
        cw, ch = client_size(m)
        click_control(m, 0, cw - 24 - 95, ch - 16 - 18)
        self.wait_for(lambda: not win32gui.IsWindow(m), 5, 'mapping dialog to close')
        time.sleep(0.7)

    def tray_menu(self, key):
        """Invoke the tray icon's right-click menu and choose a mnemonic ('o' or 'x')."""
        h = win32gui.FindWindow('BtcWalletWatcherMainWnd', None)
        win32gui.PostMessage(h, WM_APP_TRAY, 1, WM_RBUTTONUP)
        time.sleep(0.7)
        try:
            from pywinauto.keyboard import send_keys
            send_keys(key)
        except Exception as e:  # noqa: BLE001
            print('  (keyboard send failed: %s)' % e, flush=True)
            return False
        time.sleep(1.0)
        return True

    def exit_app(self):
        h = win32gui.FindWindow('BtcWalletWatcherMainWnd', None)
        if not h:
            return
        proc = self.app_proc
        # Hide first, then use the tray menu "Exit" as a user would.
        win32gui.PostMessage(h, WM_CLOSE, 0, 0)
        time.sleep(0.5)
        self.tray_menu('x')
        try:
            proc.wait(timeout=4)
            return
        except subprocess.TimeoutExpired:
            pass
        # Fallback for a disconnected desktop where synthesized keys do not reach the popup menu.
        win32gui.PostMessage(h, WM_COMMAND, CMD_EXIT, 0)
        try:
            proc.wait(timeout=6)
        except subprocess.TimeoutExpired:
            proc.kill()
            raise AssertionError('application did not exit')

    # ------------------------------------------------------------------ test
    def run(self):
        print('== Setup: regtest bitcoind, mock Esplora, mock Telegram ==', flush=True)
        self.start_node_and_servers()
        print('== Phase 1: first run, .env defaults, UI import, start monitoring ==', flush=True)
        h = self.launch_app(use_env=True)
        self.check(bool(h) and win32gui.IsWindowVisible(h) and win32gui.GetWindowText(h) == 'Bitcoin Wallet Watcher',
                   'main window launched')
        self.shot(h, '01_empty.png')
        self.import_csv(h, os.path.join(ROOT, 'tests', 'fixtures', 'e2e_wallets.csv'))
        self.shot(h, '03_imported.png')
        W, H = client_size(h)
        # Make the mock API answer the first balance request with HTTP 429 + Retry-After: 4
        # (cooldown shorter than 4 s so the paused retry succeeds).
        with open(os.path.join(self.logs, 'rate_limit.json'), 'w', encoding='utf-8') as f:
            json.dump({'requests': 1, 'retry_after': 4, 'cooldown': 1.0}, f)
        click_client(h, W - 101, 32)
        self.wait_for(lambda: self.broadcast_count() >= 2, 25, 'first two sweep broadcasts after 429 backoff')
        self.wait_for(lambda: self.log_count('Cycle complete - 4 checked, 2 above threshold, 2 swept, 0 errors') >= 1,
                      15, 'first cycle summary after 429 backoff')
        time.sleep(0.9)
        self.shot(h, '04_first_sweeps.png')
        self.check(any(e.get('event') == 'rate_limited' for e in self.esplora_events()), 'mock API returned HTTP 429 once')
        self.check(self.log_count('API rate limit (HTTP 429)') >= 1,
                   'app detected HTTP 429 and paused/retried instead of marking a wallet error')
        self.check(self.log_count('Pausing 4s (Retry-After: 4s)') >= 1, 'app honored the Retry-After header')
        self.check(not any('Balance check failed' in l for l in self.app_log()),
                   'transient 429 did not surface as a wallet balance failure')
        self.check(self.log_count('API pacing: one request every 0.75s') >= 1,
                   'startup log reports request pacing for 4 wallets / 5 s')
        self.check(self.log_count('Balance polling: batch API for wallet balances') >= 1,
                   'startup log reports batch balance polling')
        self.check(any(e.get('event') == 'batch' and e.get('count') == 4 for e in self.esplora_events()),
                   'all 4 wallet balances fetched in one batch request')
        self.check(self.broadcast_count() == 2, 'first cycle broadcast exactly two transactions')
        self.mine(1)
        bal, n = self.dst_balance()
        self.check(abs(bal - DEST_TOTAL_1) < 1e-9 and n == 2, f'destination received {bal:.8f} BTC in 2 UTXOs')
        self.check(self.wallet_balance(self.w['w1']['address'])[0] == 0.0, 'w1 swept to zero')
        self.check(self.wallet_balance(self.w['w2']['address'])[0] == 0.0, 'w2 swept to zero')
        self.check(abs(self.wallet_balance(self.w['w3']['address'])[0] - 0.0002) < 1e-9, 'w3 below threshold left untouched')
        self.check(abs(self.wallet_balance(self.w['w4']['address'])[0] - 0.00005) < 1e-9, 'w4 below threshold left untouched')
        msgs = self.telegram_messages()
        self.check(len(msgs) == 2, 'Telegram mock received 2 sweep notifications')
        self.check(all(m['token_ok'] and m['data']['chat_id'] == TG_CHAT for m in msgs), 'Telegram requests used the configured bot/chat')
        for m in msgs:
            self.check('Bitcoin deposit swept to cold wallet' in m['data']['text'] and 'TxID:' in m['data']['text'],
                       'Telegram message contains sweep details')

        print('== Phase 2: ongoing monitoring picks up a new deposit ==', flush=True)
        self.cli('sendtoaddress', self.w['w3']['address'], '0.0007')
        self.mine(1)
        self.wait_for(lambda: self.broadcast_count() >= 3, 20, 'third sweep broadcast')
        self.wait_for(lambda: self.log_count('Cycle complete - 4 checked, 1 above threshold, 1 swept, 0 errors') >= 1,
                      10, 'third cycle summary')
        time.sleep(0.8)
        self.shot(h, '05_third_sweep.png')
        self.mine(1)
        bal, n = self.dst_balance()
        self.check(abs(bal - DEST_TOTAL_2) < 1e-9 and n == 3, f'new deposit swept: destination now {bal:.8f} BTC in 3 UTXOs')
        self.check(self.wallet_balance(self.w['w3']['address'])[0] == 0.0, 'w3 now zero after combined 2-input sweep')
        self.check(len(self.telegram_messages()) == 3, 'Telegram mock received the third notification')
        posts = [e for e in self.esplora_events() if e.get('method') == 'POST']
        last_post = posts[-1]['body']
        tx = self.rpc('decoderawtransaction', last_post)
        self.check(len(tx['vin']) == 2 and tx['vsize'] == 169, 'combined sweep tx has 2 taproot inputs and 169 vB')
        self.check(all(len(v['txinwitness']) == 1 and len(v['txinwitness'][0]) == 128 for v in tx['vin']),
                   'each input carries a 64-byte Schnorr key-path signature')
        self.check(tx['vout'][0]['scriptPubKey']['address'] == self.dest, 'sweep output pays the configured cold address')

        print('== Phase 3: changing Settings while running restarts monitoring ==', flush=True)
        command(h, CMD_SETTINGS)
        dlg = self.wait_for(lambda: win32gui.FindWindow('BtcwwSettingsDlg', None), 6, 'settings dialog')
        time.sleep(0.5)
        # Verify .env-derived values made it into the Settings UI.
        self.check(get_text(win32gui.GetDlgItem(dlg, 104)) == '5', 'Settings shows interval 5 from .env')
        self.check(get_text(win32gui.GetDlgItem(dlg, 105)) == '0.0005', 'Settings shows threshold 0.0005 from .env without trailing zeros')
        self.check(get_text(win32gui.GetDlgItem(dlg, 109)) == TG_CHAT, 'Settings shows Telegram chat ID from .env')
        set_text(win32gui.GetDlgItem(dlg, 105), '0.00003')
        time.sleep(0.25)
        cw, ch = client_size(dlg)
        click_control(dlg, 0, cw - 24 - 75, ch - 16 - 18)
        self.wait_for(lambda: not win32gui.IsWindow(dlg), 5, 'settings dialog to close')
        self.wait_for(lambda: self.broadcast_count() >= 4, 20, 'fourth sweep broadcast after restart')
        self.wait_for(lambda: self.log_count('Applying new settings - restarting monitoring...') >= 1, 5, 'restart log')
        self.check(self.log_count('Monitoring started - 4 wallets, every 5s, threshold 0.00003 BTC') >= 1,
                   'engine restarted with the new threshold')
        time.sleep(0.8)
        self.shot(h, '06_fourth_sweep.png')
        self.mine(1)
        bal, n = self.dst_balance()
        self.check(abs(bal - DEST_TOTAL_3) < 1e-9 and n == 4, f'watch-only-free wallet w4 swept: destination {bal:.8f} BTC in 4 UTXOs')
        self.check(len(self.telegram_messages()) == 4, 'Telegram mock received the fourth notification')

        print('== Phase 3b: already-swept addresses keep being monitored ==', flush=True)
        broadcasts_before = self.broadcast_count()
        self.check(broadcasts_before == 4, 'four sweeps completed before re-deposit test')
        self.cli('sendtoaddress', self.w['w1']['address'], '0.0008')     # w1 was swept in the first cycle (direct P2TR)
        self.cli('sendtoaddress', self.w['w2']['address'], '0.00025')    # w2 was swept in the first cycle (BIP86)
        self.mine(1)
        self.wait_for(lambda: self.broadcast_count() >= 6, 25, 're-sweeps of previously swept w1 and w2')
        w1_line = 'Swept 0.00079833 BTC from ' + self.short_addr(self.w['w1']['address'])
        w2_line = 'Swept 0.00024833 BTC from ' + self.short_addr(self.w['w2']['address'])
        self.wait_for(lambda: self.log_count(w1_line) >= 1 and self.log_count(w2_line) >= 1, 10,
                      're-sweep log entries for w1 and w2')
        self.wait_for(lambda: self.log_count('Cycle complete - 4 checked, 2 above threshold, 2 swept, 0 errors') >= 2, 10,
                      'second two-sweep cycle summary')
        time.sleep(0.8)
        self.shot(h, '06b_resweep.png')
        self.mine(1)
        bal, n = self.dst_balance()
        self.check(self.broadcast_count() == 6, 'two more sweeps broadcast for the previously swept addresses')
        self.check(self.log_count(w1_line) >= 1 and self.log_count(w2_line) >= 1,
                   'swept wallets stayed in the watch list and were swept again (w1 direct, w2 BIP86)')
        self.check(abs(bal - DEST_TOTAL_4) < 1e-9 and n == 6, f're-sweeps arrived: destination {bal:.8f} BTC in 6 UTXOs')
        self.check(self.wallet_balance(self.w['w1']['address'])[0] == 0.0, 'w1 zero again after its second sweep')
        self.check(self.wallet_balance(self.w['w2']['address'])[0] == 0.0, 'w2 zero again after its second sweep')
        self.check(len(self.telegram_messages()) == 6, 'Telegram mock received notifications for both re-sweeps')

        print('== Phase 4: stop, close to tray, tray Open, tray Exit ==', flush=True)
        click_client(h, W - 101, 32)
        self.wait_for(lambda: win32gui.GetWindowText(h) == 'Bitcoin Wallet Watcher', 8, 'monitoring to stop')
        self.check(self.log_count('Monitoring stopped.') >= 1, 'monitoring stopped cleanly')
        win32gui.PostMessage(h, WM_CLOSE, 0, 0)
        time.sleep(0.7)
        self.check(not win32gui.IsWindowVisible(h), 'closing the window hides it to the tray')
        self.check(self.app_proc.poll() is None, 'process stays alive in the background')
        self.tray_menu('o')
        time.sleep(0.6)
        if not win32gui.IsWindowVisible(h):
            # Disconnected RDP sessions do not deliver synthesized keys to popup menus;
            # exercise the same restore path the tray menu command uses.
            win32gui.PostMessage(h, WM_APP_RESTORE, 0, 0)
            time.sleep(0.6)
            print('  (tray keyboard not available in this session; used WM_APP_RESTORE path)', flush=True)
        self.check(win32gui.IsWindowVisible(h), 'tray Open restores the window')
        self.exit_app()
        self.check(self.app_proc.poll() is not None, 'process terminated by Exit')

        print('== Phase 5: persisted wallets/settings after relaunch (DPAPI) ==', flush=True)
        cfg_text = open(os.path.join(self.appdata, 'config.json'), encoding='utf-8').read()
        self.check(all(w['privkey'] not in cfg_text for w in self.w.values()), 'no plaintext private keys in config.json')
        self.check(TG_TOKEN not in cfg_text, 'no plaintext Telegram token in config.json')
        h = self.launch_app(use_env=False)
        self.shot(h, '07_restored.png')
        self.check(self.log_count('Loaded 4 saved wallets for Regtest.') >= 1, 'saved wallets decrypted and loaded')
        starts_before = self.log_count('Monitoring started - 4 wallets, every 5s, threshold 0.00003 BTC')
        cycles_before = self.log_count('Cycle complete - 4 checked, 0 above threshold, 0 swept, 0 errors')
        W, H = client_size(h)
        click_client(h, W - 101, 32)
        self.wait_for(lambda: self.log_count('Monitoring started - 4 wallets, every 5s, threshold 0.00003 BTC') > starts_before, 10,
                      'monitoring restart after relaunch')
        self.wait_for(lambda: self.log_count('Cycle complete - 4 checked, 0 above threshold, 0 swept, 0 errors') > cycles_before, 15,
                      'clean cycle after relaunch')
        self.check(len(self.telegram_messages()) == 6, 'no duplicate notifications after relaunch')
        command(h, CMD_STOP)
        self.wait_for(lambda: win32gui.GetWindowText(h) == 'Bitcoin Wallet Watcher', 8, 'stop after relaunch')
        self.exit_app()
        self.check(self.app_proc.poll() is not None, 'relaunched instance exited')

        print('== Phase 6: Clear wallets button (only while stopped) ==', flush=True)
        loaded_before = self.log_count('Loaded 4 saved wallets for Regtest.')
        h = self.launch_app(use_env=False)
        self.wait_for(lambda: self.log_count('Loaded 4 saved wallets for Regtest.') > loaded_before, 8,
                      'saved wallets loaded before clearing')
        W, H = client_size(h)
        self.check(W <= 1040 and H <= 680, f'compact default window size ({W}x{H})')
        self.shot(h, '09_before_clear.png')
        removed_before = self.log_count('Removed all wallets from the list.')
        click_client(h, W - 82, 182)  # "Clear wallets" button in the wallet table header
        mb = self.wait_for(lambda: win32gui.FindWindow('#32770', 'Clear Wallets'), 6, 'Clear Wallets confirmation')
        win32gui.PostMessage(mb, win32con.WM_COMMAND, 6, 0)  # IDYES
        self.wait_for(lambda: self.log_count('Removed all wallets from the list.') > removed_before, 6,
                      'wallets removed after confirming Clear wallets')
        time.sleep(0.6)
        self.shot(h, '10_after_clear.png')
        self.exit_app()
        loaded_before = self.log_count('Loaded 4 saved wallets for Regtest.')
        h = self.launch_app(use_env=False)
        time.sleep(0.8)
        self.check(self.log_count('Loaded 4 saved wallets for Regtest.') == loaded_before,
                   'cleared wallets are not restored after relaunch')
        self.shot(h, '11_empty_after_clear.png')
        command(h, CMD_EXIT)
        self.wait_for(lambda: self.app_proc.poll() is not None, 6, 'app exit after clear verification')
        print(f'\nE2E PASSED ({len(self.checks)} assertions)', flush=True)

    def cleanup(self):
        try:
            if self.app_proc and self.app_proc.poll() is None:
                self.app_proc.kill()
        except Exception:  # noqa: BLE001
            pass
        try:
            self.cli('stop')
        except Exception:  # noqa: BLE001
            pass
        time.sleep(1.0)
        for p in self.procs:
            try:
                if p.poll() is None:
                    p.terminate()
                    p.wait(timeout=3)
            except Exception:  # noqa: BLE001
                try:
                    p.kill()
                except Exception:  # noqa: BLE001
                    pass


def regtest_ready_ui(h):
    return bool(h)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bitcoin-bin', default=os.environ.get('BITCOIN_BIN', ''))
    ap.add_argument('--no-screenshots', action='store_true')
    args = ap.parse_args()
    if not args.bitcoin_bin:
        print('ERROR: pass --bitcoin-bin <folder containing bitcoind.exe/bitcoin-cli.exe> or set BITCOIN_BIN')
        return 2
    e = E2E(args)
    ok = False
    try:
        e.run()
        ok = True
    except Exception as ex:  # noqa: BLE001
        print('\nE2E FAILED:', ex, flush=True)
        print('--- app.log tail ---')
        for l in e.app_log()[-25:]:
            print(l.encode('ascii', 'backslashreplace').decode())
    finally:
        e.cleanup()
        try:
            with open(os.path.join(e.rt, 'result.json'), 'w', encoding='utf-8') as f:
                json.dump({'ok': ok, 'checks': e.checks}, f, indent=2)
        except Exception:  # noqa: BLE001
            pass
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
