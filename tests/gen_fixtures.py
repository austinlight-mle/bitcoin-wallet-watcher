#!/usr/bin/env python3
"""Generates deterministic, synthetic wallet fixtures for tests.

Uses an independent pure-Python implementation of BIP86/BIP350 so the fixtures
do not depend on the application's own C++ crypto code. The private keys here
are publicly known test values and must never be used on mainnet.
"""
import csv
import json
import os
import random

import openpyxl
import xlwt

P = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEFFFFFC2F
N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
G = (0x79BE667EF9DCBBAC55A06295CE870B07029BFCDB2DCE28D959F2815B16F81798,
     0x483ADA7726A3C4655DA4FBFC0E1108A8FD17B448A68554199C47D08FFB10D4B8)
CHARSET = 'qpzry9x8gf2tvdw0s3jn54khce6mua7l'
HEADERS = ['pubkey_x', 'private_key_hex', 'p2tr_address', 'balance_btc', 'last_txid',
           'last_tx_height', 'last_tx_time_utc', 'last_tx_amount_btc']


def inv(a):
    return pow(a, P - 2, P)


def add(p, q):
    if p is None:
        return q
    if q is None:
        return p
    if p[0] == q[0] and (p[1] + q[1]) % P == 0:
        return None
    if p == q:
        m = (3 * p[0] * p[0]) * inv(2 * p[1]) % P
    else:
        m = (q[1] - p[1]) * inv(q[0] - p[0]) % P
    x = (m * m - p[0] - q[0]) % P
    return (x, (m * (p[0] - x) - p[1]) % P)


def mul(k, p=G):
    r = None
    while k:
        if k & 1:
            r = add(r, p)
        p = add(p, p)
        k >>= 1
    return r


def sha256(b):
    import hashlib
    return hashlib.sha256(b).digest()


def tagged(tag, msg):
    h = sha256(tag.encode())
    return sha256(h + h + msg)


def bech32_polymod(values):
    gen = [0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3]
    chk = 1
    for v in values:
        b = chk >> 25
        chk = ((chk & 0x1ffffff) << 5) ^ v
        for i in range(5):
            if (b >> i) & 1:
                chk ^= gen[i]
    return chk


def hrp_expand(hrp):
    return [ord(x) >> 5 for x in hrp] + [0] + [ord(x) & 31 for x in hrp]


def convertbits(data, frombits, tobits, pad=True):
    acc = 0
    bits = 0
    ret = []
    maxv = (1 << tobits) - 1
    for v in data:
        acc = (acc << frombits) | v
        bits += frombits
        while bits >= tobits:
            bits -= tobits
            ret.append((acc >> bits) & maxv)
    if pad and bits:
        ret.append((acc << (tobits - bits)) & maxv)
    return ret


def segwit_addr(hrp, witver, prog):
    data = [witver] + convertbits(prog, 8, 5, True)
    const = 1 if witver == 0 else 0x2bc830a3
    pm = bech32_polymod(hrp_expand(hrp) + data + [0] * 6) ^ const
    chk = [(pm >> 5 * (5 - i)) & 31 for i in range(6)]
    return hrp + '1' + ''.join(CHARSET[x] for x in data + chk)


def bip86(priv_int, hrp):
    p = mul(priv_int)
    if p[1] % 2:
        p = (p[0], P - p[1])  # BIP340/341 lift_x uses the even-Y point
    px = p[0].to_bytes(32, 'big')
    tweak = int.from_bytes(tagged('TapTweak', px), 'big')
    q = add(p, mul(tweak))
    return {
        'pubkey_x': px.hex(),
        'privkey': priv_int.to_bytes(32, 'big').hex(),
        'program': q[0].to_bytes(32, 'big').hex(),
        'address': segwit_addr(hrp, 1, q[0].to_bytes(32, 'big')),          # BIP86 tweaked output key Q
        'direct_address': segwit_addr(hrp, 1, px),                          # untweaked x-only key P (rawtr-style)
    }


def key(n):
    # n is a single hex nibble 1..9 -> 64-character test key like 0x1111...11
    return bip86(int(str(n) * 64, 16), 'bc')


def row_for(w, key_text=None, addr_override=None):
    return [w['pubkey_x'], key_text if key_text is not None else '0x' + w['privkey'],
            addr_override if addr_override is not None else w['address'], '0', '', '', '', '']


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    fixtures = os.path.join(here, 'fixtures')
    vectors = os.path.join(here, 'vectors')
    os.makedirs(fixtures, exist_ok=True)
    os.makedirs(vectors, exist_ok=True)

    A, B, C, D, E = key(1), key(2), key(3), key(4), key(5)
    regtest_dest = bip86(int('9' * 64, 16), 'bcrt')

    rows = [
        row_for(A, '0x' + A['privkey']),                                  # verified (BIP86 tweaked)
        row_for(B, B['privkey'].upper(), B['direct_address']),            # verified (direct untweaked, uppercase, no prefix)
        row_for(C, D['privkey']),                                         # mismatch (D key + C address)
        row_for(E, 'not-a-valid-key'),                                    # invalid key
        row_for(E, E['privkey'], 'bc1p' + 'q' * 58),                      # invalid address/checksum
        row_for(A, A['privkey']),                                         # duplicate verified
        row_for(C, C['privkey']),                                         # duplicate of mismatch address
    ]
    # Sanity: the mutated row 2 really is a key/address mismatch.
    assert C['address'] != D['address']

    # CSV with BOM, quoted values and CRLF line endings.
    with open(os.path.join(fixtures, 'import_fixture.csv'), 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f, quoting=csv.QUOTE_ALL, lineterminator='\r\n')
        w.writerow(HEADERS)
        for r in rows:
            w.writerow(r)

    # XLSX via openpyxl.
    wb = openpyxl.Workbook()
    ws = wb.active
    ws.title = 'wallets'
    ws.append(HEADERS)
    for r in rows:
        ws.append(r)
    wb.save(os.path.join(fixtures, 'import_fixture.xlsx'))

    # XLS via xlwt (BIFF8 OLE workbook).
    book = xlwt.Workbook(encoding='utf-8')
    sheet = book.add_sheet('wallets')
    for c, h in enumerate(HEADERS):
        sheet.write(0, c, h)
    for ri, r in enumerate(rows, start=1):
        for ci, val in enumerate(r):
            sheet.write(ri, ci, val)
    book.save(os.path.join(fixtures, 'import_fixture.xls'))

    # Synthetic regtest E2E wallets. Mix both supported derivation rules:
    # w1 direct, w2 BIP86-tweaked, w3 direct, w4 direct.
    def reg(prog_hex):
        return segwit_addr('bcrt', 1, bytes.fromhex(prog_hex))

    w1_reg = reg(A['pubkey_x'])
    w2_reg = reg(B['program'])
    w3_reg = reg(C['pubkey_x'])
    F = key(6)
    w4_reg = reg(F['pubkey_x'])
    e2e = {
        'wallets': [
            {'name': 'w1', 'privkey': A['privkey'], 'address': w1_reg, 'mode': 'direct',
             'pubkey_x': A['pubkey_x'], 'mainnet_address': A['direct_address']},
            {'name': 'w2', 'privkey': B['privkey'], 'address': w2_reg, 'mode': 'bip86',
             'pubkey_x': B['pubkey_x'], 'mainnet_address': B['address']},
            {'name': 'w3', 'privkey': C['privkey'], 'address': w3_reg, 'mode': 'direct',
             'pubkey_x': C['pubkey_x'], 'mainnet_address': C['direct_address']},
            {'name': 'w4', 'privkey': F['privkey'], 'address': w4_reg, 'mode': 'direct',
             'pubkey_x': F['pubkey_x'], 'mainnet_address': F['direct_address']},
        ],
        'destination_regtest': regtest_dest['address'],
        'destination_regtest_privkey': regtest_dest['privkey'],
        'destination_testnet': segwit_addr('tb', 1, bytes.fromhex(regtest_dest['program'])),
        'mismatch_example': {'privkey': D['privkey'], 'address': C['address']},
        'keys': {'A': A, 'B': B, 'C': C, 'D': D, 'E': E, 'F': F},
    }
    with open(os.path.join(fixtures, 'expected_wallets.json'), 'w', encoding='utf-8') as f:
        json.dump(e2e, f, indent=2)

    # E2E CSV import file for regtest (w1, w2, w3 and below-threshold wallet w4).
    e2e_rows = [
        [A['pubkey_x'], '0x' + A['privkey'], w1_reg, '0', '', '', '', ''],
        [B['pubkey_x'], '0x' + B['privkey'], w2_reg, '0', '', '', '', ''],
        [C['pubkey_x'], '0x' + C['privkey'], w3_reg, '0', '', '', '', ''],
        [F['pubkey_x'], '0x' + F['privkey'], w4_reg, '0', '', '', '', ''],
    ]
    with open(os.path.join(fixtures, 'e2e_wallets.csv'), 'w', encoding='utf-8', newline='') as f:
        w = csv.writer(f)
        w.writerow(HEADERS)
        w.writerows(e2e_rows)

    # BIP86 known vector for a public test mnemonic (internal key -> output key/address).
    bip86_vector = {
        'internal_key': 'cc8a4bc64d897bddc5fbc2f670f7a8ba0b386779106cf1223c6fc5d7cd6fc115',
        'output_key': 'a60869f0dbcf1dc659c9cecbaf8050135ea9e8cdc487053f1dc6880949dc684c',
        'address': 'bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr',
    }
    with open(os.path.join(fixtures, 'bip86_vector.json'), 'w', encoding='utf-8') as f:
        json.dump(bip86_vector, f, indent=2)

    print('fixtures written to', fixtures)
    for k in 'ABCDE':
        obj = e2e['keys'][k]
        print(k, 'bip86=', obj['address'], 'direct=', obj['direct_address'])
    for x in e2e['wallets']:
        print(x['name'], x['mode'], x['address'])
    print('regtest dest', e2e['destination_regtest'])


if __name__ == '__main__':
    main()
