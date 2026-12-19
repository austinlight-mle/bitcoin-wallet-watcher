# Bitcoin Wallet Watcher

A native C++/Win32 background application for Windows that watches multiple P2TR (Taproot) Bitcoin wallets and automatically sweeps any balance above your threshold into a cold wallet. Sweeps are signed locally (BIP340 Schnorr key-path) for both BIP86-tweaked and direct untweaked P2TR outputs, and announced through Telegram.

![Dashboard](docs/screenshots/sweeps-regtest.png)

## Quick start

1. Run `dist\BtcWalletWatcher.exe`.
2. On first launch, settings are seeded from `.env` next to the executable or in the project folder:
   - `DESTINATION_ADDRESS` (also accepts the existing `DESTINATION_ADDDRESS` spelling)
   - `TELEGRAM_BOT_TOKEN`, `TELEGRAM_CHAT_ID`
   - optional: `NETWORK`, `BITCOIN_API_URL`, `MONITOR_INTERVAL_SECONDS`, `THRESHOLD_BTC`, `FEE_RATE_SAT_VB`
3. Review everything in **Settings** (menu bar → Settings → Settings…, or `Ctrl+,`).
4. Click **Import Wallets** and pick an `.xlsx`, `.xls` or `.csv` file.
5. Map the address and private-key columns in the mapping window, review the per-row verification result, and confirm the import.
6. Click **Start Monitoring**.

Closing the window hides the app to the system tray; monitoring continues. Right-click the orange **B** tray icon for **Open** and **Exit**; **Exit** terminates the background process. Double-clicking the tray icon also opens the window.

The built executable is `dist\BtcWalletWatcher.exe` (about 2.2 MB, statically linked C runtime, no installer needed).

## Features

### Main window

- Summary cards: wallet counts, live total balance, current sweep rule, and amount swept in this session.
- **Compact layout:** default window is 1020×660 px (minimum 900×580) with tighter margins, shorter header, 76 px summary cards and 38 px table rows.
- Wallet table: numbered rows (`#` 1…N in import/list order), address, key status (`Verified` / `Watch-only`), balance, run status, last check time, and last sweep txid.
- Activity log with timestamped events; also written to `logs\app.log` in the config folder. **Clear** only clears the view.
- Footer showing monitoring state, countdown to the next cycle, network and API endpoint.
- **Display formatting for long-running use:** BTC amounts never show trailing fractional zeros (`0.001 BTC`, `0.00005 BTC`, `0.00025 BTC`, `0 BTC`), and every timestamp shown or logged — activity log, Last checked, footer last cycle, `app.log`, Telegram — includes the full local date (`YYYY-MM-DD HH:MM:SS`, UTC in Telegram). Fee rates and cycle durations are trimmed the same way (`1.5 sat/vB`, `2 sat/vB`, `0.14s`).
- Inline controls: **Import Wallets**, **Start/Stop Monitoring**, **Remove**, **Clear wallets** (red-outlined button in the wallet table header; enabled **only while not monitoring**, asks for confirmation, then removes all imported wallets from the list and saved config), context menu (copy address, copy last sweep txid, remove) and double-click to copy an address.
- Menu bar: **File** (import, start/stop, exit), **Settings**, **Help** (about).

### Settings

| Setting | Meaning |
|---|---|
| Network | Mainnet (default), Testnet4, Signet or Regtest |
| Bitcoin API URL | Any Esplora-compatible REST endpoint. Leave blank for the default. HTTPS is required except for localhost/regtest. |
| Destination address | The cold wallet. Validated for the selected network; P2TR, P2WPKH, P2WSH, P2PKH and P2SH destinations are supported. |
| Interval (seconds) | 5–86400. How often every wallet balance is checked. Default 30. |
| Threshold (BTC) | Sweep when balance is **strictly greater** than this. Default `0.0001`. |
| Fee rate (sat/vB) | `0` = automatic (Esplora estimate, 2-block target, clamped to 1–500 sat/vB). A fixed value of 1–5000 is also allowed. |
| Bot token / Chat ID | Telegram credentials. Both blank disables notifications. **Show** reveals the token; **Send Test Message** verifies the credentials live. |

Saving settings while monitoring is running stops the current worker and restarts it with the new values. Settings and verified wallets persist in `%APPDATA%\BtcWalletWatcher\config.json` (`--data-dir <folder>` overrides the location).

### Import and verification

- **CSV/TSV** (comma, semicolon or tab separated, quoted fields, UTF‑8/UTF‑16/ANSI), **XLSX** (read directly from the ZIP/XML with miniz) and legacy **XLS** (BIFF8 via libxls).
- The mapping window reads the header row, auto-detects the columns, and shows **Private key column** first (left) and **Address column** second (right). Both can be remapped, and validation results are shown before anything is imported.
- Every row is checked cryptographically against **both** supported Taproot derivation rules:
  1. Decode the address as a network-matching bech32m witness-v1 address (`bc1p…`, `tb1p…`, `bcrt1p…`) and verify the 32-byte output key is on secp256k1.
  2. Parse the private key (64 hex characters, optional `0x`, case-insensitive) and check it is in `[1, n-1]`.
  3. Derive the x-only public key `P = x(d·G)` (even-Y lift) and compare the address with:
     - **BIP86 (tweaked):** output key `Q = P + H_TapTweak(P)·G` — standard `tr()` / BIP86 wallets; spent with the BIP86-tweaked private key.
     - **Direct (untweaked):** output key `P` itself — `rawtr`-style addresses such as the ones in `keys.xlsx`; spent with a plain BIP340 signature under `P`, no tweak.
  4. If the address matches either rule the row is **Verified** and the preview shows which rule (`BIP86 tweaked P2TR key` or `Direct untweaked P2TR key`). Otherwise it is a **Mismatch**.
- **Verified** rows are sweepable; the rule is stored with the wallet and its key is kept encrypted at rest.
- **Mismatched** rows (key does not control the address under either rule) can optionally be imported as **watch-only**: they are monitored and shown, but never swept. Their private keys are discarded immediately and never saved.
- Invalid keys/addresses and duplicate addresses are skipped and counted. You can import several files; addresses already in the list are skipped.

### Monitoring and sweeping

**Every imported wallet stays in the watch list for the lifetime of the configuration.** A successful sweep never removes or pauses the address: status returns to `Watching` on the next cycle, and a new deposit to an address that was already swept is detected and swept again (verified in the E2E test). Only **Remove** / **Clear wallets** (while stopped) or importing a different data directory changes the list.

Every interval, for every compatible wallet:

1. `GET /address/{address}/utxo` → balance = sum of UTXO values (pending inputs from sweeps already broadcast by this run are ignored).
2. If the wallet is watch-only, status is `Watch-only` (or `Watch-only · funded` when above the threshold, logged once). No sweep is attempted.
3. If balance ≤ threshold → `Watching`.
4. If balance > threshold:
   - Determine the fee rate (fixed, or `GET /fee-estimates`).
   - Build a transaction spending **all** current UTXOs in one sweep, with a single output to the destination and no change output. Fee = `ceil(vsize × feeRate)` using the exact P2TR key-path vsize (`111 vB` for 1 input, `169 vB` for 2 inputs, etc.).
   - If the balance cannot cover the fee plus a 546-sat minimum output, status is `Below fee` and a warning is logged once.
   - Sign every input with a 64-byte BIP340 Schnorr signature using SIGHASH_DEFAULT and the key that matches the wallet's derivation rule (BIP86-tweaked for `Q`, raw even-Y key for direct `P` outputs; `sequence = 0xfffffffd`, opt-in RBF), then `POST /tx` with the raw hex.
   - On success: mark inputs spent for this run, record the txid, log the sweep, and send a Telegram message with source, destination, amount, fee and txid.
   - On failure: the wallet is marked `Error`, the reason is logged (deduplicated per address) and retried on the next cycle. Nothing is marked spent unless the node accepted the transaction.
5. A one-line cycle summary is logged. Errors are throttled so an API outage does not flood the log.

Telegram messages look like:

```
Bitcoin deposit swept to cold wallet
Network: Mainnet
From: bc1p...
To: bc1p...
Amount: 0.00123456 BTC
Network fee: 0.00000222 BTC
TxID: <64 hex>
Time: 2026-12-19 01:42:16 UTC
```

### Bitcoin API: decision and defaults

**Do I need to provide an RPC URL? No.** Leave **Bitcoin API URL** blank and the app uses free public endpoints with no account or API key: Esplora-compatible REST for UTXOs, fees and broadcasts, plus a mainnet batch balance endpoint. It needs only `/balance?active=…` (batch balances), `/address/{addr}/utxo`, `/fee-estimates` and `POST /tx` — and never talks to Bitcoin Core JSON-RPC directly. Only set the field if you want a different Esplora-compatible provider or your own node behind electrs/Esplora (for example `http://127.0.0.1:3000` for regtest); a raw `bitcoin.conf` RPC URL such as `http://127.0.0.1:8332` is not an Esplora API and will not work.

| Network | Default API | Fallback |
|---|---|---|
| Mainnet | `https://mempool.space/api` | `https://blockstream.info/api`, then `https://mempool.emzy.de/api`, on network errors, HTTP 429 or 5xx (broadcasts also try each provider; a duplicate broadcast is idempotent) |
| Testnet4 | `https://mempool.space/testnet4/api` | none |
| Signet | `https://mempool.space/signet/api` | none |
| Regtest | `http://127.0.0.1:3000` (override for your Esplora/electrs) | none |

On **mainnet with the default (blank) API URL**, wallet balances are additionally fetched through a **batch balance API** (`https://blockchain.info/balance?active=addr1|addr2|…`): one request covers up to ~60 bech32 addresses, so 136 wallets take 3 short HTTPS requests instead of 136. Esplora is then contacted only for wallets whose batched balance is above the threshold (to fetch their exact UTXOs), for fee estimates, and for broadcasts. This was added after blockstream.info's unauthenticated limit was found to be **700 requests/hour per IP** (and mempool.space throttles rapid bursts), which made 136 per-wallet requests fail persistently with HTTP 429. Setting a custom **Bitcoin API URL** disables the batch service and uses only your endpoint.

If the batch service is unavailable or returns 429, the engine logs one warning, pauses the batch path for 30–600 s (honoring `Retry-After` when present), and falls back to the paced per-wallet Esplora checks below.

### Rate limits, request pacing and HTTP 429 handling

- **Batch balances first (mainnet default):** balances are fetched in chunks of up to ~60 addresses from the batch API; 136 wallets → 3 requests, ~0.3 s apart (about 0.6–1 s per cycle). Only above-threshold wallets, fee estimates and broadcasts use Esplora. The startup log shows `Balance polling: batch API for wallet balances; Esplora only for above-threshold UTXOs, fee estimates and broadcasts.`
- **Pacing (per-wallet Esplora mode):** when the batch fast path is unavailable/disabled, balance requests (and fee estimates) are spaced by `clamp(0.6 × interval / wallet count, 0.4 s, 1.5 s)`. Examples: 4 wallets at a 5 s interval → one request every 0.75 s; 136 wallets at a 30 s interval → one request every 0.4 s (about 54 s per full cycle; cycles run back-to-back). The startup log shows `API pacing: one request every …`.
- **On HTTP 429:** the API client parses `Retry-After` (delta-seconds or HTTP-date; `X-RateLimit-Reset`/`RateLimit-Reset` as fallbacks). The engine logs a warning such as `API rate limit (HTTP 429) while checking balance of … Pausing 4s (Retry-After: 4s) and slowing wallet checks to one every 1.5s.`, pauses for `max(2 s, 2 × spacing, Retry-After)` (capped at 300 s), doubles the spacing (up to 10 s) and retries the **same** wallet, up to 3 retries (4 attempts). A transient 429 is therefore **not** recorded as a wallet error.
- **If the limit persists:** after the retries are exhausted the wallet is marked `Error`, the rest of that cycle is skipped so remaining wallets are not hammered, the log says the cycle stopped early, and the next cycle is delayed by at least `max(10 s, 3 × spacing)` (the footer countdown reflects this delay). That next cycle resumes at the wallet that hit the limit (then wraps through the rest), so wallets that already succeeded in the cut-short cycle are not re-checked first.
- **Recovery:** after 3 consecutive clean cycles the spacing is eased by 15% toward the initial target, so throughput recovers automatically once the API allows it.
- **Provider fallback:** for the default mainnet configuration the order is mempool.space → blockstream.info → mempool.emzy.de; a 429/5xx/network error moves to the next provider before the engine-level pause/backoff applies. Broadcasts walk the same list (a provider answering “already in mempool/chain” counts as success). Custom API URLs use only the configured endpoint with the same pause/backoff logic.
- For hundreds of wallets at short intervals on a strict free endpoint, use the default batch mode or point **Bitcoin API URL** at your own Esplora/electrs instance for full-speed monitoring.

### Security and privacy

- Private keys and the Telegram bot token are stored only in `config.json` encrypted with **Windows DPAPI** (CurrentUser scope, extra entropy). The JSON holds base64 ciphertext only.
- Watch-only/unverified rows never have keys stored; keys are zeroed from memory when wallets are removed or imports finish.
- API and Telegram calls use HTTPS with normal Windows certificate validation. Telegram errors never include the token.
- Keys are never written to logs or shown in the UI (token field is masked).
- `.env` and `keys.xlsx` are sensitive files; they are listed in `.gitignore`. The `.env` file itself is plain text and remains your responsibility.
- There is no auto-start-at-login registry entry; launch the exe yourself (or add a shortcut to your Startup folder).

## Screenshots

| | |
|---|---|
| ![](docs/screenshots/dashboard.png) Compact dashboard with numbered rows | ![](docs/screenshots/import-mapping.png) Column mapping (private key first) & both derivation rules |
| ![](docs/screenshots/settings.png) Settings + Telegram test | ![](docs/screenshots/sweeps-regtest.png) Sweeps completing on regtest |
| ![](docs/screenshots/keys-xlsx-verification.png) Provided workbook (`recovered_keys.xlsx`, 136 rows): all verified direct-P2TR | ![](docs/screenshots/re-sweep.png) Previously swept wallets swept again after new deposits (6 sweeps total) |
| ![](docs/screenshots/clear-wallets.png) **Clear wallets** button (outlined, enabled only while stopped) | ![](docs/screenshots/after-clear.png) After clearing: empty list, log entry, confirmation persisted |

## About the provided sample data (`keys.xlsx` and `.env`)

- `.env` is loaded correctly on first run. The existing key spelling `DESTINATION_ADDDRESS` is accepted; `TELEGRAM_BOT_TOKEN` and `TELEGRAM_CHAT_ID` populate Settings. The destination is a valid mainnet P2TR address.
- **The provided workbook is valid — it uses direct (untweaked) Taproot outputs, not BIP86.** It was originally `keys.xlsx` (113 rows) and now lives in the workspace as `recovered_keys.xlsx` (136 rows; all rows, including the added ones, pass verification). For every row:
  - `pubkey_x` equals the x-only public key `P = x(d·G)` (even-Y lift) of the supplied `private_key_hex`.
  - The 32-byte witness program inside `p2tr_address` equals `pubkey_x` itself, i.e. the output key is `Q = P` with no `H_TapTweak` step (Bitcoin Core calls this a `rawtr` output).
  - Consensus does not require an output key to be tweaked: the owner can spend it with a BIP340 Schnorr signature made directly with `d` (normalized to even-Y) under `P`. The app supports this rule and signs such inputs directly.
  - Result: **every row verifies (0 BIP86, all direct P2TR), 0 mismatches, 0 invalid** — see `docs/screenshots/keys-xlsx-verification.png`. Because these are non-BIP86 outputs, recovery tools that only scan BIP86 addresses will not find them by seed phrase; keep the workbook/raw keys safe. The app handles them from the imported key and address as-is.

## Versioning and releases

### Single source of truth: `VERSION`

[VERSION](VERSION) holds the application version in SemVer form `MAJOR.MINOR.PATCH` (currently `1.0.1`). `build.ps1` reads it on every build and generates `build/generated/version.h`, which is embedded in:

- the Windows executable resource (`FileVersion` / `ProductVersion`, e.g. `1.0.0.0` — inspect with `(Get-Item dist\BtcWalletWatcher.exe).VersionInfo`);
- the About dialog (**Help → About Bitcoin Wallet Watcher** → “Bitcoin Wallet Watcher v1.0.0”);
- the startup activity log line (`Bitcoin Wallet Watcher v1.0.0 started.`, also in `app.log`);
- release titles, notes, artifact names and asset filenames (`BtcWalletWatcher-<VERSION>-win64.exe`).

For local experiments only, `build.ps1 -Version 1.2.3` (or `build.bat -Version 1.2.3`) overrides the version for that build. CI never overrides it: it always builds from `VERSION`, and tag jobs fail if the tag does not equal `VERSION`.

When to bump `VERSION`:

| Change | Bump | Example |
|---|---|---|
| Bug/security fixes only | PATCH | `1.0.0` → `1.0.1` |
| New backwards-compatible features | MINOR | `1.0.0` → `1.1.0` |
| Breaking changes (config format, behavior) | MAJOR | `1.0.0` → `2.0.0` |

Between bumps, `main` builds still carry the current `VERSION`; the commit SHA in the release title/notes (and in the `v<VERSION>` table above) tells them apart. Bump `VERSION` when you want a new named version.

### What the workflow does

Workflow: [.github/workflows/build-release.yml](.github/workflows/build-release.yml), triggered on pushes to `main`, pushes of SemVer tags `v*.*.*`, or manual **Run workflow**. Every run builds and tests on `windows-latest` with `build.ps1 -Clean -Tests -RunTests` and uploads the workflow artifact `BtcWalletWatcher-<VERSION>-win64`.

| Trigger | GitHub Release | Assets | GitHub “Latest” |
|---|---|---|---|
| Push to `main` | Rolling pre-release tagged **`latest`**, title `Development build (main) - v<VERSION> (<shortsha>)`; created or updated in place. Stale versioned assets from older versions are removed. | `BtcWalletWatcher-<VERSION>-win64.exe` + `.sha256`, unversioned alias `BtcWalletWatcher.exe` + `.sha256`, `README.md` | No (marked pre-release) |
| Push tag `vX.Y.Z` | Immutable release tagged **`vX.Y.Z`**, title `Bitcoin Wallet Watcher vX.Y.Z`. Fails if `X.Y.Z != VERSION`, or if the release/tag already exists. | Same set, with `<VERSION>` = `X.Y.Z` | Yes |

Download URLs:

```
# Rolling development build from main (always the newest main build)
https://github.com/<owner>/<repo>/releases/tag/latest
https://github.com/<owner>/<repo>/releases/latest/download/BtcWalletWatcher.exe        # newest stable tagged release (unversioned alias)
https://github.com/<owner>/<repo>/releases/latest/download/BtcWalletWatcher-<VERSION>-win64.exe
https://github.com/<owner>/<repo>/releases/download/v<X.Y.Z>/BtcWalletWatcher-<X.Y.Z>-win64.exe   # pinned to a version
```

Before the first `vX.Y.Z` tag exists, the only release is the rolling `latest` pre-release; `/releases/latest` starts resolving to stable releases once you publish one.

### Cutting a versioned release

```bash
# 1. Bump VERSION (e.g. 1.0.1 for a fix, 1.1.0 for features) and update README/tests as needed.
#    VERSION file: 1.1.0

# 2. Commit the bump on main and push it.
git add VERSION
git commit -m "Release v1.1.0"
git push origin main

# 3. Tag that exact commit and push the tag. This publishes the versioned GitHub Release.
git tag -a v1.1.0 -m "Bitcoin Wallet Watcher v1.1.0"
git push origin v1.1.0
```

Pushing `main` updates the rolling pre-release immediately; pushing the tag validates `VERSION == 1.1.0`, rebuilds, checks the embedded `ProductVersion` is `1.1.0.0`, and publishes the stable `v1.1.0` release. Versioned releases are immutable: to ship another build, bump `VERSION` and create a new tag — never move or reuse a version tag. If `VERSION` and the tag disagree, or if the release already exists, the workflow fails without publishing.

### First-time GitHub setup

The workflow uses only `GITHUB_TOKEN` (`permissions: contents: write`) and the runner's built-in `gh` CLI — no third-party release action or personal token. If an organization policy blocks release creation, set **Settings → Actions → General → Workflow permissions** to *Read and write permissions*.

```bash
# with GitHub CLI installed and authenticated (private repo by default)
gh repo create btc-wallet-watcher --private --source . --remote origin --push

# or: create an empty repository on github.com, then
git remote add origin https://github.com/<owner>/btc-wallet-watcher.git
git push -u origin main

# publish the first stable release
git tag -a v1.0.0 -m "Bitcoin Wallet Watcher v1.0.0"
git push origin v1.0.0
```

`.env`, `keys.xlsx`, `build/`, `dist/`, `release/` and `tests/e2e_runtime/` are git-ignored — only source, tests, docs and synthetic fixtures are committed.

## Building

Requirements: Windows 10/11 (x64), Visual Studio 2022 Build Tools with **Desktop development with C++** (MSVC 14.4x) and a Windows 10/11 SDK. No CMake, vcpkg or network access is needed; all third-party code is vendored under `third_party/` (see `third_party/NOTICE.md`).

```powershell
# Build dist\BtcWalletWatcher.exe
powershell -ExecutionPolicy Bypass -File .\build.ps1

# Build, compile and run the core tests
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Tests -RunTests

# Also run the read-only live API test against the default mainnet endpoint
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Tests -RunTests -Live

# Or from cmd.exe (simple words or PowerShell-style switches both work)
build.bat
build.bat tests
build.bat tests run
build.bat tests run live
build.bat clean
build.bat -Tests -RunTests
```

`build.cmd` is an equivalent thin wrapper for `build.ps1`; `build.bat` additionally accepts the simple `clean`, `tests`, `run`, `live` and `release` words.

`build.ps1` compiles the vendored C sources (libsecp256k1, libxls, miniz), the C++ core and UI with `/O2 /MT` (static CRT), compiles `app.rc` (icon, manifest, version info) and links `dist\BtcWalletWatcher.exe`.

## Tests

### Core tests (`build\test_core.exe`)

370 checks (378 with `--live`), all passing:

- SHA-256 standard vectors and streaming.
- **BIP340 official test vectors**: 15 signature verifications and 4 deterministic signing vectors (invalid keys/signatures rejected).
- **BIP86 vector**: internal key → output key → `bc1p5cyxn…kedrcr`; plus direct (`rawtr`-style) address derivation; bech32/bech32m/Base58Check; network, checksum, case and off-curve rejection.
- **BIP341 official key-path vectors**: all 7 sighashes match, including SIGHASH_ALL/NONE/SINGLE/ANYONECANPAY, plus transaction round-trip.
- Sweep builder for **both** rules: fee/vsize, 2-input transaction serialization, BIP340 signature verification for every input (BIP86 signatures verify under `Q`; direct signatures verify under `P` and not under `Q`), wrong-mode rejection, key/address mismatch rejection, dust rejection.
- Spreadsheets: CSV (quotes/newlines/delimiters), XLSX (shared strings), XLS (BIFF8) parsed to identical tables; mixed BIP86/direct import validation counts; the provided workbook (`keys.xlsx` / `recovered_keys.xlsx`) validates every row as **verified direct P2TR (0 BIP86, 0 mismatches, 0 invalid)**.
- Display formatting: trailing-zero trimming for BTC amounts, grouped amounts, fee rates and durations (`0.001`, `0`, `1.5`, `2`, `1,000`), plus trimmed amounts in Telegram messages.
- Config/.env parsing (including `DESTINATION_ADDDRESS`), direct-mode persistence, validation bounds, DPAPI round-trip, atomic save, plaintext-secret absence, wrong-key DPAPI failure.
- `--live`: mempool.space fee estimate and read-only UTXO query; blockchain.info batch balances for 3 addresses and for **all 136 addresses in the provided workbook** (chunked into 3 requests).

### End-to-end test (`tests\e2e\run_e2e.py`)

Automated with **real Bitcoin Core 32.1 in regtest**, the **real application UI** driven through window messages, a local Esplora-protocol mock backed by bitcoind, and a local Telegram Bot API mock. It uses only synthetic publicly-known regtest keys from `tests/fixtures/e2e_wallets.csv`.

```powershell
python tests\e2e\run_e2e.py --bitcoin-bin "C:\path\to\bitcoin-32.1\bin" --no-screenshots
```

Required Python packages: `requests`, `pillow`, `pywinauto`. The run creates `tests\e2e_runtime\` (bitcoind data, logs, result.json) and cleans up its processes. The mock Esplora server also exposes `/batch/balance` (used via `BTCWW_BATCH_API_BASE`) and supports a `rate_limit.json` control file (429 + `Retry-After` + cooldown) for deterministic rate-limit testing.

Verified in the latest run (49 assertions, all passed):

The four fixture wallets deliberately mix the supported rules: **w1 direct, w2 BIP86, w3 direct, w4 direct**.

1. First launch seeds Settings from `.env`; the mapping dialog shows Private key column first; UI file dialog + mapping import four verified regtest wallets (1 BIP86, 3 direct P2TR). The mock batch-balance endpoint returns all four wallet balances in one request (`all 4 wallet balances fetched in one batch request`). The mock Esplora API is armed to answer the first above-threshold UTXO request with **HTTP 429 + `Retry-After: 4`**; the test verifies the app logs `API rate limit (HTTP 429)`, pauses `4s`, slows pacing to 1.5 s, retries the same wallet and completes the cycle with **0 errors**. It also checks the startup logs for batch polling and pacing (`one request every 0.75s`).
2. First cycle sweeps w1 (direct, two UTXOs, 0.01 BTC → 0.00999746 BTC after a 254-sat fee at 1.5 sat/vB) and w2 (BIP86, 0.003 BTC → 0.00299833 BTC after 167 sats); w3/w4 below threshold remain untouched. **Bitcoin Core accepts both the direct-key and BIP86-tweaked taproot spends**; destination holds `0.01299579 BTC`; two Telegram notifications contain the details.
3. A new 0.0007 BTC deposit to w3 (direct) is picked up on a later cycle; it combines with w3's existing 0.0002 UTXO into a 2-input, 169 vB sweep (`0.00089746 BTC`, 64-byte Schnorr witness per input) and a third notification. Destination: `0.01389325 BTC`.
4. Changing the threshold to `0.00003 BTC` in Settings while monitoring is running logs a restart; w4 (direct) is then swept (`0.00004833 BTC`) and a fourth notification is sent. Destination: `0.01394158 BTC` in 4 UTXOs.
5. **Already-swept addresses remain monitored:** new deposits of `0.0008 BTC` to w1 and `0.00025 BTC` to w2 — both of which were swept in the very first cycle — are detected and swept again without re-importing (`0.00079833 BTC` and `0.00024833 BTC`, 167-sat fee each, new txids, two more notifications). All four wallet rows remain in the list; destination: `0.01498824 BTC` in 6 UTXOs; 6 notifications total.
6. Stop, close-to-tray (window hidden, process alive), tray **Open**, tray **Exit** (process terminated).
7. Relaunch: config contains no plaintext keys/token; wallets — including each wallet's derivation mode — and settings are decrypted via DPAPI and loaded; monitoring restarts with a clean cycle and no duplicate notifications.
8. **Clear wallets:** with monitoring stopped, clicking the outlined **Clear wallets** button and confirming removes all wallets; the empty state returns, the log records “Removed all wallets from the list.”, and relaunching confirms the cleared wallets are not restored. Also checks the default client size is 1020×660.

The tray popup menu (Open/Exit) is exercised through real keyboard input by the script when the desktop session is active; in a disconnected RDP session it falls back to the same window-message restore/exit paths and notes that in its output.

Additional verification performed on the final executable:

- Opened the provided workbook (`recovered_keys.xlsx`, 136 rows) + `.env` in the import mapping dialog: **all rows verified** as direct untweaked P2TR (no keys were stored because the mapping dialog was cancelled without importing). See `docs/screenshots/keys-xlsx-verification.png`.
- Live mainnet read-only monitoring of the sample's addresses was used earlier to validate the public API path (113 checked in 9.8 s, 0 errors).
- **Send Test Message** through Settings: one real Telegram message was delivered via the configured bot and chat.

## Project layout

```
src/
  main.cpp            WinMain, single-instance mutex, message loop, data-dir resolution
  ui_main.*           main window (custom GDI+ dashboard), tray icon/menu, engine events
  ui_dialogs.*        Settings dialog and Import column-mapping dialog
  ui_theme.*          GDI+ fonts, colors, rounded shapes, pill/button painting
  watcher.*           monitoring engine thread, sweep state machine, events
  bitcoin.*           networks, address decoding, tx parsing/serialization, BIP341 sighash, sweep builder
  crypto.*            SHA-256, tagged hashes, libsecp256k1 wrappers, bech32/bech32m, Base58Check, DPAPI-safe helpers
  api.*               WinHTTP client, Esplora client (with mainnet fallback), Telegram client
  spreadsheet.*       CSV, XLSX (miniz + XML), XLS (libxls) readers
  import.*            column auto-detection, row verification (BIP86 + direct P2TR), wallet construction
  config.*            AppConfig, .env parser, DPAPI config store, validation
  util.*              string/hex/base64/BTC/time/file helpers
third_party/          vendored libsecp256k1, libxls, miniz, nlohmann/json (+ NOTICE.md)
tests/                core test executable source, vectors, fixtures, E2E scripts
assets/app.ico        application/tray icon
app.rc, app.manifest  icon, version info, Common Controls v6 + PerMonitorV2 DPI manifest
build.ps1 / build.cmd build automation
dist/BtcWalletWatcher.exe   final binary
```

## Design notes and current limits

- **Source wallets:** P2TR key-path outputs whose key is either BIP86-tweaked (`Q = P + H_TapTweak(P)·G`, empty script tree) or the direct x-only public key (`Q = P`, `rawtr`-style), matching `private_key_hex` + `p2tr_address`. Script-path spends, multisig, arbitrary custom taproot tweaks/script trees, WIF keys, xprv/descriptors and hardware wallets are out of scope.
- **Destination:** validated per network; one output per sweep, no change; output must be at least 546 sats after fees.
- **Fee estimation:** 2-block Esplora estimate, integer-rounded up; exact vsize for the sweep shape. No RBF bumping UI; transactions opt in to RBF.
- **Pending state:** spent-outpoint tracking lives for the current monitoring run; after a restart the app relies on the API's UTXO view (the previous tx was accepted and is normally reflected immediately).
- **Testnet4/Signet** use `tb1…` addresses (same HRP) and mempool.space endpoints; no automated sweep E2E was run on those networks.
- **Concurrency:** balances are fetched sequentially. This keeps public API usage gentle and is fast enough for the provided ~113–136-wallet workbook (~10 s/cycle); if your interval is shorter than a cycle, cycles run back-to-back.
- **Icons/tray:** closing to tray shows a one-time informational balloon; no auto-start entry is created.
