#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

#include "api.h"

#include "util.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>

using nlohmann::json;

namespace {

std::string WinHttpErrorText(DWORD code) {
    wchar_t* msg = nullptr;
    HMODULE mod = GetModuleHandleW(L"winhttp.dll");
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             mod, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&msg, 0, nullptr);
    std::string text;
    if (n && msg) {
        text = util::Narrow(std::wstring(msg, n));
        while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) text.pop_back();
        LocalFree(msg);
    }
    if (text.empty()) text = "WinHTTP error";
    return text + " (code " + std::to_string(code) + ")";
}

bool CrackUrl(const std::string& url, std::wstring& host, std::wstring& requestPath, INTERNET_PORT& port, bool& secure,
              std::string& err) {
    std::wstring wurl = util::Widen(url);
    URL_COMPONENTS uc;
    std::memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[260] = {0};
    wchar_t pathBuf[16384] = {0};
    wchar_t extraBuf[4096] = {0};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = _countof(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = _countof(pathBuf);
    uc.lpszExtraInfo = extraBuf;
    uc.dwExtraInfoLength = _countof(extraBuf);
    if (!WinHttpCrackUrl(wurl.c_str(), (DWORD)wurl.size(), 0, &uc)) {
        err = "Invalid URL.";
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) {
        err = "Only http:// and https:// URLs are supported.";
        return false;
    }
    secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    port = uc.nPort;
    requestPath.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength) requestPath.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (requestPath.empty()) requestPath = L"/";
    return true;
}

bool IsOkStatus(int status) { return status >= 200 && status < 300; }

bool QueryResponseHeader(HINTERNET req, const wchar_t* name, std::wstring& out) {
    wchar_t buf[256];
    DWORD len = (DWORD)sizeof(buf);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, buf, &len, WINHTTP_NO_HEADER_INDEX)) return false;
    out.assign(buf);
    return true;
}

bool AllDigits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (!std::isdigit(c)) return false;
    return true;
}

// Parses Retry-After: either delta-seconds or an HTTP-date. Returns -1 when unparseable.
long ParseRetryAfter(const std::wstring& raw) {
    std::string v = util::Trim(util::Narrow(raw));
    if (v.empty()) return -1;
    if (AllDigits(v)) {
        long sec = std::strtol(v.c_str(), nullptr, 10);
        if (sec < 0) return 0;
        return std::min<long>(sec, 3600);
    }
    SYSTEMTIME st{};
    if (WinHttpTimeToSystemTime(raw.c_str(), &st)) {
        FILETIME ft{};
        if (SystemTimeToFileTime(&st, &ft)) {
            ULARGE_INTEGER target{}, now{};
            target.LowPart = ft.dwLowDateTime;
            target.HighPart = ft.dwHighDateTime;
            FILETIME nowFt{};
            GetSystemTimeAsFileTime(&nowFt);
            now.LowPart = nowFt.dwLowDateTime;
            now.HighPart = nowFt.dwHighDateTime;
            if (target.QuadPart <= now.QuadPart) return 0;
            unsigned long long diffSec = (target.QuadPart - now.QuadPart) / 10000000ULL;
            return (long)std::min<unsigned long long>(diffSec, 3600ULL);
        }
    }
    return -1;
}

// Parses X-RateLimit-Reset / RateLimit-Reset (Unix epoch seconds, or delta seconds for RateLimit-Reset).
long ParseRateLimitReset(const std::wstring& raw, bool epochPreferred) {
    std::string v = util::Trim(util::Narrow(raw));
    if (!AllDigits(v)) return -1;
    long long n = std::strtoll(v.c_str(), nullptr, 10);
    if (epochPreferred && n > 1000000000LL) {
        long long now = (long long)std::time(nullptr);
        if (n <= now) return 0;
        return (long)std::min<long long>(n - now, 3600);
    }
    return (long)std::min<long long>(std::max<long long>(n, 0), 3600);
}

std::string ApiStatusError(const char* what, const HttpResponse& resp) {
    std::string base = std::string(what) + " failed (HTTP " + std::to_string(resp.status) + ")";
    if (resp.status == 429) base += ": rate limited by the API; try a longer interval or another Esplora endpoint";
    std::string body = SanitizeForLog(resp.body, 140);
    if (!body.empty()) base += ": " + body;
    return base;
}

}  // namespace

std::string SanitizeForLog(const std::string& text, size_t maxLen) {
    std::string out;
    out.reserve(std::min(text.size(), maxLen));
    bool lastSpace = false;
    for (unsigned char c : text) {
        if (c < 0x20 || c == 0x7f) c = ' ';
        if (c == ' ') {
            if (lastSpace) continue;
            lastSpace = true;
        } else {
            lastSpace = false;
        }
        out.push_back((char)c);
        if (out.size() >= maxLen) break;
    }
    out = util::Trim(out);
    if (out.size() >= maxLen) out += "...";
    return out;
}

HttpClient::HttpClient() {
    session_ = WinHttpOpen(L"BtcWalletWatcher/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_) {
        session_ = WinHttpOpen(L"BtcWalletWatcher/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (session_) {
        WinHttpSetTimeouts((HINTERNET)session_, 6000, 8000, 10000, 15000);
    }
}

HttpClient::~HttpClient() {
    if (session_) WinHttpCloseHandle((HINTERNET)session_);
}

bool HttpClient::Request(const std::string& method, const std::string& url, const std::string& body,
                         const std::wstring& contentType, HttpResponse& resp, std::string& err) {
    resp = HttpResponse();
    if (!session_) {
        err = "Could not initialize WinHTTP.";
        return false;
    }
    if (url.size() > 16000) {
        err = "URL is too long.";
        return false;
    }
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure, err)) return false;

    HINTERNET conn = WinHttpConnect((HINTERNET)session_, host.c_str(), port, 0);
    if (!conn) {
        err = "Network error: " + WinHttpErrorText(GetLastError());
        return false;
    }
    std::wstring wmethod(method.begin(), method.end());
    HINTERNET req = WinHttpOpenRequest(conn, wmethod.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req) {
        err = "Network error: " + WinHttpErrorText(GetLastError());
        WinHttpCloseHandle(conn);
        return false;
    }
    bool ok = false;
    do {
        std::wstring headers = L"Accept: application/json\r\nUser-Agent: BtcWalletWatcher/1.0\r\n";
        if (!contentType.empty()) headers += L"Content-Type: " + contentType + L"\r\n";
        if (!WinHttpAddRequestHeaders(req, headers.c_str(), (DWORD)-1L,
                                      WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
            err = "Network error: " + WinHttpErrorText(GetLastError());
            break;
        }
        BOOL sent;
        if (method == "POST") {
            sent = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)(body.empty() ? "" : body.data()),
                                      (DWORD)body.size(), (DWORD)body.size(), 0);
        } else {
            sent = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        }
        if (!sent) {
            err = "Network error: " + WinHttpErrorText(GetLastError());
            break;
        }
        if (!WinHttpReceiveResponse(req, nullptr)) {
            err = "Network error: " + WinHttpErrorText(GetLastError());
            break;
        }
        DWORD status = 0, statusLen = sizeof(status);
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status, &statusLen, WINHTTP_NO_HEADER_INDEX)) {
            err = "Network error: " + WinHttpErrorText(GetLastError());
            break;
        }
        resp.status = (int)status;
        if (status == 429 || status == 503) {
            std::wstring h;
            if (QueryResponseHeader(req, L"Retry-After", h)) resp.retryAfterSeconds = ParseRetryAfter(h);
            if (resp.retryAfterSeconds < 0 && QueryResponseHeader(req, L"X-RateLimit-Reset", h))
                resp.retryAfterSeconds = ParseRateLimitReset(h, true);
            if (resp.retryAfterSeconds < 0 && QueryResponseHeader(req, L"RateLimit-Reset", h))
                resp.retryAfterSeconds = ParseRateLimitReset(h, false);
        }
        std::string data;
        const size_t kMaxResponse = 32u * 1024u * 1024u;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail)) {
                err = "Network error: " + WinHttpErrorText(GetLastError());
                break;
            }
            if (avail == 0) {
                ok = true;
                break;
            }
            char buf[16384];
            DWORD want = std::min<DWORD>(avail, sizeof(buf));
            DWORD got = 0;
            if (!WinHttpReadData(req, buf, want, &got)) {
                err = "Network error: " + WinHttpErrorText(GetLastError());
                break;
            }
            if (got == 0) {
                ok = true;
                break;
            }
            if (data.size() + got > kMaxResponse) {
                err = "Response from server is too large.";
                break;
            }
            data.append(buf, got);
        }
        resp.body = std::move(data);
    } while (false);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    return ok;
}

// ---------------------------------------------------------------------------
// Esplora
// ---------------------------------------------------------------------------
EsploraClient::EsploraClient(const AppConfig& cfg) {
    std::string err;
    std::string primary;
    if (!NormalizeApiUrl(cfg.apiUrl, cfg.network, primary, err)) {
        baseUrl_ = bitcoin::DefaultApiUrl(cfg.network);
        initError_ = err;
        return;
    }
    // Default mainnet uses a short list of Esplora-compatible providers. Custom URLs
    // are used exclusively as configured.
    if (util::Trim(cfg.apiUrl).empty() && cfg.network == bitcoin::Network::Mainnet) {
        bases_ = {"https://mempool.space/api", "https://blockstream.info/api", "https://mempool.emzy.de/api"};
    } else {
        bases_.push_back(primary);
    }
    activeIndex_ = 0;
    baseUrl_ = bases_[0];
}

bool EsploraClient::GetWithFallback(const std::string& path, const char* what, HttpResponse& resp, std::string& err,
                                    EsploraResultInfo* info) {
    err.clear();
    if (info) *info = EsploraResultInfo();
    if (bases_.empty()) {
        err = initError_.empty() ? "Bitcoin API is not configured." : initError_;
        return false;
    }
    std::string lastErr;
    bool sawRateLimit = false;
    int retryAfter = -1;
    for (size_t n = 0; n < bases_.size(); ++n) {
        size_t idx = (activeIndex_ + n) % bases_.size();
        HttpResponse attempt;
        std::string terr;
        if (http_.Request("GET", bases_[idx] + path, "", L"", attempt, terr)) {
            if (IsOkStatus(attempt.status)) {
                activeIndex_ = idx;
                baseUrl_ = bases_[idx];
                resp = std::move(attempt);
                return true;
            }
            if (attempt.status == 429) {
                sawRateLimit = true;
                if (attempt.retryAfterSeconds > retryAfter) retryAfter = (int)attempt.retryAfterSeconds;
            }
            lastErr = ApiStatusError(what, attempt);
            // Rate limits and server errors may fail over to the next configured provider;
            // other client errors (e.g. 400) are final.
            if (attempt.status != 429 && attempt.status < 500) {
                if (info && sawRateLimit) {
                    info->rateLimited = true;
                    info->retryAfterSeconds = retryAfter;
                }
                err = lastErr;
                return false;
            }
        } else {
            lastErr = "Could not reach Bitcoin API: " + terr;
        }
    }
    if (info && sawRateLimit) {
        info->rateLimited = true;
        info->retryAfterSeconds = retryAfter;
    }
    err = lastErr.empty() ? std::string("Bitcoin API request failed.") : lastErr;
    return false;
}

bool EsploraClient::GetUtxos(const std::string& address, std::vector<bitcoin::Utxo>& out, std::string& err,
                             EsploraResultInfo* info) {
    out.clear();
    (void)address;
    // Address is passed through unchanged; validated bech32 addresses contain only URL-safe characters.
    HttpResponse resp;
    if (!GetWithFallback("/address/" + address + "/utxo", "Balance check", resp, err, info)) return false;
    json arr = json::parse(resp.body, nullptr, false);
    if (arr.is_discarded() || !arr.is_array()) {
        err = "Bitcoin API returned an unexpected UTXO response.";
        return false;
    }
    std::vector<bitcoin::Utxo> utxos;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        if (!item.contains("txid") || !item["txid"].is_string() || !item.contains("vout") ||
            !item["vout"].is_number_integer() || !item.contains("value") || !item["value"].is_number_integer())
            continue;
        bitcoin::Utxo u;
        u.txid = item["txid"].get<std::string>();
        int64_t vout = item["vout"].get<int64_t>();
        int64_t value = item["value"].get<int64_t>();
        if (u.txid.size() != 64 || !util::IsHex(u.txid) || vout < 0 || vout > 0xffffffffLL || value <= 0 ||
            value > 2100000000000000LL)
            continue;
        u.vout = (uint32_t)vout;
        u.value = value;
        utxos.push_back(std::move(u));
    }
    std::sort(utxos.begin(), utxos.end(), [](const bitcoin::Utxo& a, const bitcoin::Utxo& b) {
        if (a.txid != b.txid) return a.txid < b.txid;
        return a.vout < b.vout;
    });
    out = std::move(utxos);
    return true;
}

bool EsploraClient::GetFeeRate(double& outSatVb, std::string& err, EsploraResultInfo* info) {
    outSatVb = 0;
    HttpResponse resp;
    if (!GetWithFallback("/fee-estimates", "Fee estimate", resp, err, info)) return false;
    json j = json::parse(resp.body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        err = "Bitcoin API returned an unexpected fee-estimate response.";
        return false;
    }
    const char* preferred[] = {"2", "3", "1", "4", "6", "10", "20"};
    bool found = false;
    double rate = 0.0;
    for (const char* key : preferred) {
        if (j.contains(key) && j[key].is_number()) {
            double v = j[key].get<double>();
            if (std::isfinite(v) && v > 0) {
                rate = v;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        double best = 0;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_number()) continue;
            double v = it.value().get<double>();
            if (!std::isfinite(v) || v <= 0) continue;
            if (!found || v < best) {
                best = v;
                found = true;
            }
        }
        rate = best;
    }
    if (!found) {
        err = "Bitcoin API did not return a usable fee estimate.";
        return false;
    }
    outSatVb = rate;
    return true;
}

bool EsploraClient::Broadcast(const std::string& rawTxHex, std::string& outTxid, std::string& err) {
    outTxid.clear();
    if (bases_.empty()) {
        err = initError_.empty() ? "Bitcoin API is not configured." : initError_;
        return false;
    }
    // Compute the expected txid locally so an "already in mempool/chain" answer from a
    // fallback provider can be treated as success (broadcasting the same raw tx twice is idempotent).
    std::string localTxid;
    {
        std::vector<uint8_t> raw;
        bitcoin::Transaction parsed;
        std::string perr;
        if (util::HexDecode(rawTxHex, raw) && bitcoin::ParseTransaction(raw, parsed, perr))
            localTxid = bitcoin::ComputeTxidHex(parsed);
    }
    std::string lastErr;
    for (size_t n = 0; n < bases_.size(); ++n) {
        size_t idx = (activeIndex_ + n) % bases_.size();
        HttpResponse resp;
        std::string terr;
        if (!http_.Request("POST", bases_[idx] + "/tx", rawTxHex, L"text/plain", resp, terr)) {
            lastErr = "Could not reach Bitcoin API to broadcast: " + terr;
            continue;
        }
        if (resp.status == 200 || resp.status == 201) {
            std::string txid = util::Trim(resp.body);
            if (txid.size() == 64 && util::IsHex(txid)) {
                activeIndex_ = idx;
                baseUrl_ = bases_[idx];
                outTxid = util::ToLower(txid);
                return true;
            }
            lastErr = "Bitcoin API returned an unexpected broadcast response.";
            continue;
        }
        std::string bodyLower = util::ToLower(resp.body);
        if ((resp.status == 400 || resp.status == 409 || resp.status == 500) && !localTxid.empty() &&
            bodyLower.find("already") != std::string::npos) {
            activeIndex_ = idx;
            baseUrl_ = bases_[idx];
            outTxid = localTxid;
            return true;
        }
        lastErr = ApiStatusError("Broadcast", resp);
        // A 4xx other than 429 means the transaction itself was rejected; do not retry elsewhere.
        if (resp.status != 429 && resp.status < 500) {
            err = lastErr;
            return false;
        }
    }
    err = lastErr.empty() ? std::string("Broadcast failed.") : lastErr;
    return false;
}

// ---------------------------------------------------------------------------
// Batch balances (blockchain.info)
// ---------------------------------------------------------------------------
namespace {
const char* kBatchBaseDefault = "https://blockchain.info";
}

bool BlockchainInfoClient::HasOverride() {
    std::string base = ApiBase();
    return base != kBatchBaseDefault;
}

std::string BlockchainInfoClient::ApiBase() {
    std::wstring env = util::GetEnvWide(L"BTCWW_BATCH_API_BASE");
    if (!env.empty()) {
        std::string base = util::Trim(util::Narrow(env));
        while (!base.empty() && base.back() == '/') base.pop_back();
        if (util::StartsWith(base, "https://") || util::StartsWith(base, "http://")) return base;
    }
    return kBatchBaseDefault;
}

bool BlockchainInfoClient::ParseBalances(const std::string& jsonBody, std::unordered_map<std::string, int64_t>& out) {
    out.clear();
    json j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (!it.value().is_object()) continue;
        const auto& v = it.value();
        if (!v.contains("final_balance") || !v["final_balance"].is_number_integer()) continue;
        int64_t bal = v["final_balance"].get<int64_t>();
        if (bal < 0 || bal > 2100000000000000LL) continue;
        out[it.key()] = bal;
    }
    return true;
}

bool BlockchainInfoClient::GetBalances(const std::vector<std::string>& addresses,
                                       std::unordered_map<std::string, int64_t>& out, std::string& err,
                                       EsploraResultInfo* info) {
    out.clear();
    err.clear();
    if (info) *info = EsploraResultInfo();
    if (addresses.empty()) return true;
    const std::string base = ApiBase() + "/balance?active=";
    // WinHTTP rejects very long request targets, so keep each batch URL under 4 KB
    // (about 60 bech32 addresses per request; 136 wallets become 3 paced requests).
    const size_t kMaxUrlBytes = 4000;
    HttpClient http;
    size_t i = 0;
    while (i < addresses.size()) {
        std::string url = base;
        size_t chunkStart = i;
        while (i < addresses.size()) {
            std::string add = (i > chunkStart ? "%7C" : "") + addresses[i];
            if (i > chunkStart && url.size() + add.size() > kMaxUrlBytes) break;
            url += add;
            ++i;
        }
        if (i == chunkStart) {
            err = "Wallet address is too long for a batch balance request.";
            return false;
        }
        HttpResponse resp;
        std::string terr;
        if (!http.Request("GET", url, "", L"", resp, terr)) {
            err = "Could not reach batch balance API: " + terr;
            return false;
        }
        if (resp.status == 429) {
            if (info) {
                info->rateLimited = true;
                info->retryAfterSeconds = (int)resp.retryAfterSeconds;
            }
            err = ApiStatusError("Batch balance", resp);
            return false;
        }
        if (!IsOkStatus(resp.status)) {
            err = ApiStatusError("Batch balance", resp);
            return false;
        }
        std::unordered_map<std::string, int64_t> part;
        if (!ParseBalances(resp.body, part)) {
            err = "Batch balance API returned an unexpected response.";
            return false;
        }
        for (const auto& kv : part) out[kv.first] = kv.second;
        if (i < addresses.size()) std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Telegram
// ---------------------------------------------------------------------------
std::string TelegramClient::ApiBase() {
    std::wstring env = util::GetEnvWide(L"BTCWW_TELEGRAM_API_BASE");
    if (!env.empty()) {
        std::string base = util::Trim(util::Narrow(env));
        while (!base.empty() && base.back() == '/') base.pop_back();
        if (util::StartsWith(base, "https://") || util::StartsWith(base, "http://")) return base;
    }
    return "https://api.telegram.org";
}

bool TelegramClient::GetMe(const std::string& token, std::string& outUsername, std::string& err) {
    outUsername.clear();
    if (!IsValidTelegramToken(token)) {
        err = "Telegram bot token format is invalid.";
        return false;
    }
    HttpClient http;
    HttpResponse resp;
    std::string url = ApiBase() + "/bot" + util::Trim(token) + "/getMe";
    if (!http.Request("GET", url, "", L"", resp, err)) {
        err = "Could not reach Telegram: " + err;
        return false;
    }
    json j = json::parse(resp.body, nullptr, false);
    if (!j.is_discarded() && j.is_object() && j.value("ok", false) && j.contains("result") && j["result"].is_object()) {
        outUsername = j["result"].value("username", std::string());
        return true;
    }
    std::string desc = (!j.is_discarded() && j.is_object()) ? j.value("description", std::string()) : "";
    err = "Telegram rejected the bot token (HTTP " + std::to_string(resp.status) + ")";
    if (!desc.empty()) err += ": " + SanitizeForLog(desc, 120);
    return false;
}

bool TelegramClient::SendText(const AppConfig& cfg, const std::string& text, std::string& err) {
    std::string token = util::Trim(cfg.telegramToken);
    std::string chat = util::Trim(cfg.telegramChatId);
    if (token.empty() || chat.empty()) {
        err = "Telegram is not configured (bot token and chat ID are required).";
        return false;
    }
    if (!IsValidTelegramToken(token)) {
        err = "Telegram bot token format is invalid.";
        return false;
    }
    if (!IsValidTelegramChatId(chat)) {
        err = "Telegram chat ID format is invalid.";
        return false;
    }
    json body;
    body["chat_id"] = chat;
    body["text"] = text.size() > 4000 ? text.substr(0, 4000) : text;
    body["disable_web_page_preview"] = true;
    HttpClient http;
    HttpResponse resp;
    std::string url = ApiBase() + "/bot" + token + "/sendMessage";
    if (!http.Request("POST", url, body.dump(), L"application/json", resp, err)) {
        err = "Could not reach Telegram: " + err;
        return false;
    }
    json j = json::parse(resp.body, nullptr, false);
    if (!j.is_discarded() && j.is_object() && j.value("ok", false)) return true;
    std::string desc = (!j.is_discarded() && j.is_object()) ? j.value("description", std::string()) : "";
    err = "Telegram API error (HTTP " + std::to_string(resp.status) + ")";
    if (!desc.empty()) err += ": " + SanitizeForLog(desc, 160);
    return false;
}

bool TelegramClient::SendTestMessage(const AppConfig& cfg, std::string& err) {
    std::string text = "Bitcoin Wallet Watcher: test notification successful.\nTime: " +
                       util::FormatUtcTime(util::NowUnixSeconds(), "%Y-%m-%d %H:%M:%S UTC") +
                       "\nSweep alerts will appear in this chat.";
    return SendText(cfg, text, err);
}
