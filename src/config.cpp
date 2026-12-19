#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>

#include "config.h"

#include "util.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <stdexcept>

using nlohmann::json;

std::string AppConfig::EffectiveApiUrl() const {
    if (!apiUrl.empty()) return apiUrl;
    return bitcoin::DefaultApiUrl(network);
}

bool NormalizeApiUrl(const std::string& raw, bitcoin::Network network, std::string& outUrl, std::string& err) {
    std::string s = util::Trim(raw);
    if (s.empty()) {
        outUrl = bitcoin::DefaultApiUrl(network);
        return true;
    }
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.size() > 2048) {
        err = "API URL is too long.";
        return false;
    }
    if (s.find('?') != std::string::npos || s.find('#') != std::string::npos) {
        err = "API URL must not contain a query string or fragment.";
        return false;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) {
        err = "API URL is not valid UTF-8.";
        return false;
    }
    std::wstring w((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), wlen);
    URL_COMPONENTS uc;
    std::memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[260] = {0};
    wchar_t path[2048] = {0};
    wchar_t extra[2048] = {0};
    uc.lpszHostName = host;
    uc.dwHostNameLength = _countof(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = _countof(path);
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = _countof(extra);
    if (!WinHttpCrackUrl(w.c_str(), (DWORD)w.size(), 0, &uc)) {
        err = "API URL is not valid. Example: https://mempool.space/api";
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) {
        err = "API URL must start with https:// (or http:// for a local node).";
        return false;
    }
    std::wstring whost(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring hostLower = whost;
    std::transform(hostLower.begin(), hostLower.end(), hostLower.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    bool local = hostLower == L"localhost" || hostLower == L"127.0.0.1" || hostLower == L"::1" || hostLower == L"[::1]";
    if (uc.nScheme == INTERNET_SCHEME_HTTP && !local) {
        err = "API URL must use HTTPS. Plain HTTP is only allowed for localhost (e.g. regtest).";
        return false;
    }
    if (uc.dwUserNameLength || uc.dwPasswordLength) {
        err = "API URL must not contain embedded credentials.";
        return false;
    }
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength) {
        err = "API URL must not contain a query string or fragment.";
        return false;
    }
    std::string wh = util::Narrow(std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength));
    if (wh.empty()) wh = "/";
    while (!wh.empty() && wh.back() == '/') wh.pop_back();
    outUrl = (uc.nScheme == INTERNET_SCHEME_HTTPS ? "https://" : "http://") + util::Narrow(whost);
    if (uc.nPort != (uc.nScheme == INTERNET_SCHEME_HTTPS ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT))
        outUrl += ":" + std::to_string(uc.nPort);
    outUrl += wh;
    return true;
}

bool IsValidTelegramToken(const std::string& tokenRaw) {
    std::string token = util::Trim(tokenRaw);
    if (token.empty() || token.size() > 200) return false;
    size_t colon = token.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= token.size()) return false;
    for (size_t i = 0; i < colon; ++i)
        if (!std::isdigit((unsigned char)token[i])) return false;
    for (size_t i = colon + 1; i < token.size(); ++i) {
        unsigned char c = (unsigned char)token[i];
        if (!(std::isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

bool IsValidTelegramChatId(const std::string& chatRaw) {
    std::string s = util::Trim(chatRaw);
    if (s.empty() || s.size() > 80) return false;
    if (s[0] == '@') {
        if (s.size() < 4) return false;
        for (size_t i = 1; i < s.size(); ++i) {
            unsigned char c = (unsigned char)s[i];
            if (!(std::isalnum(c) || c == '_')) return false;
        }
        return true;
    }
    size_t i = 0;
    if (s[0] == '-') {
        i = 1;
        if (i >= s.size()) return false;
    }
    for (; i < s.size(); ++i)
        if (!std::isdigit((unsigned char)s[i])) return false;
    return true;
}

bool ValidateConfig(const AppConfig& cfg, std::string& err, bool requireDestination) {
    if (cfg.intervalSeconds < kMinIntervalSeconds || cfg.intervalSeconds > kMaxIntervalSeconds) {
        err = "Interval must be between " + std::to_string(kMinIntervalSeconds) + " and " +
              std::to_string(kMaxIntervalSeconds) + " seconds.";
        return false;
    }
    if (cfg.thresholdSats < 0 || cfg.thresholdSats > 21000000LL * 100000000LL) {
        err = "Threshold is outside the valid Bitcoin range.";
        return false;
    }
    if (cfg.feeRateSatVb < 0 || cfg.feeRateSatVb > kMaxFeeRateSatVb) {
        err = "Fee rate must be between 0 (auto) and " + std::to_string(kMaxFeeRateSatVb) + " sat/vB.";
        return false;
    }
    std::string url, nerr;
    if (!NormalizeApiUrl(cfg.apiUrl, cfg.network, url, nerr)) {
        err = nerr;
        return false;
    }
    std::string dest = util::Trim(cfg.destinationAddress);
    if (dest.empty()) {
        if (requireDestination) {
            err = "A destination (cold wallet) address is required.";
            return false;
        }
    } else {
        bitcoin::DecodedAddress decoded = bitcoin::DecodeAddress(dest, cfg.network);
        if (!decoded.ok) {
            std::string detail = decoded.error;
            if (decoded.error.find("different network") != std::string::npos) {
                err = "Destination address is not valid for " + std::string(bitcoin::GetNetworkInfo(cfg.network).displayName) +
                      ": " + detail;
            } else {
                err = "Destination address is invalid: " + detail;
            }
            return false;
        }
    }
    bool hasToken = !util::Trim(cfg.telegramToken).empty();
    bool hasChat = !util::Trim(cfg.telegramChatId).empty();
    if (hasToken != hasChat) {
        err = "Telegram notifications need both a bot token and a chat ID (or leave both blank to disable them).";
        return false;
    }
    if (hasToken) {
        if (!IsValidTelegramToken(cfg.telegramToken)) {
            err = "Telegram bot token format looks invalid (expected digits:letters, e.g. 123456:ABC...).";
            return false;
        }
        if (!IsValidTelegramChatId(cfg.telegramChatId)) {
            err = "Telegram chat ID must be a numeric ID (optional leading '-') or an @channel username.";
            return false;
        }
    }
    return true;
}

bool ParseEnvFile(const std::wstring& path, std::vector<std::pair<std::string, std::string>>& out, std::string& err) {
    std::string text;
    if (!util::ReadFileText(path, text, err)) return false;
    if (text.size() >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF)
        text.erase(0, 3);
    out.clear();
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = util::Trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (util::StartsWith(t, "export ")) t = util::Trim(t.substr(7));
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = util::Trim(t.substr(0, eq));
        std::string val = util::Trim(t.substr(eq + 1));
        if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\''))) {
            char q = val.front();
            val = val.substr(1, val.size() - 2);
            if (q == '"') {
                val = util::ReplaceAll(val, "\\n", "\n");
                val = util::ReplaceAll(val, "\\\"", "\"");
                val = util::ReplaceAll(val, "\\\\", "\\");
            }
        } else {
            // Strip an unquoted trailing comment preceded by whitespace.
            for (size_t i = 0; i < val.size(); ++i) {
                if (val[i] == '#' && i > 0 && std::isspace((unsigned char)val[i - 1])) {
                    val = util::Trim(val.substr(0, i));
                    break;
                }
            }
        }
        if (!key.empty()) out.emplace_back(key, val);
    }
    return true;
}

// ---------------------------------------------------------------------------
// DPAPI
// ---------------------------------------------------------------------------
namespace {
const uint8_t kDpapiEntropy[] = {'B', 't', 'c', 'W', 'a', 'l', 'l', 'e', 't',
                                 'W', 'a', 't', 'c', 'h', 'e', 'r', '/', 'D', 'P', 'A', 'P', 'I', '/', 'v', '1'};
}

bool DpapiProtect(const std::vector<uint8_t>& plain, std::vector<uint8_t>& cipher, std::string& err) {
    DATA_BLOB in{};
    in.pbData = const_cast<BYTE*>(plain.data());
    in.cbData = (DWORD)plain.size();
    DATA_BLOB entropy{};
    entropy.pbData = const_cast<BYTE*>(kDpapiEntropy);
    entropy.cbData = (DWORD)sizeof(kDpapiEntropy);
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"BtcWalletWatcher secrets", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                          &out)) {
        err = "Windows DPAPI encryption failed (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    cipher.assign(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool DpapiUnprotect(const std::vector<uint8_t>& cipher, std::vector<uint8_t>& plain, std::string& err) {
    DATA_BLOB in{};
    in.pbData = const_cast<BYTE*>(cipher.data());
    in.cbData = (DWORD)cipher.size();
    DATA_BLOB entropy{};
    entropy.pbData = const_cast<BYTE*>(kDpapiEntropy);
    entropy.cbData = (DWORD)sizeof(kDpapiEntropy);
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        err = "Windows DPAPI decryption failed (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    plain.assign(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return true;
}

// ---------------------------------------------------------------------------
// ConfigStore
// ---------------------------------------------------------------------------
ConfigStore::ConfigStore(std::wstring dataDir, std::wstring envFileOverride)
    : dataDir_(std::move(dataDir)), envFileOverride_(std::move(envFileOverride)) {}

std::wstring ConfigStore::ConfigPath() const { return util::JoinPath(dataDir_, L"config.json"); }
std::wstring ConfigStore::LogsDir() const { return util::JoinPath(dataDir_, L"logs"); }

std::wstring ConfigStore::FindEnvFile() const {
    if (!envFileOverride_.empty()) return envFileOverride_;
    std::wstring envOverride = util::GetEnvWide(L"BTCWW_ENV_FILE");
    if (!envOverride.empty()) return envOverride;
    std::vector<std::wstring> candidates;
    std::wstring exeDir = util::ExecutableDirectory();
    candidates.push_back(util::JoinPath(exeDir, L".env"));
    candidates.push_back(util::JoinPath(util::ParentPath(exeDir), L".env"));
    candidates.push_back(util::JoinPath(util::CurrentDirectory(), L".env"));
    for (const auto& c : candidates)
        if (util::FileExists(c)) return c;
    return L"";
}

bool ConfigStore::LoadEnvDefaults(AppConfig& cfg, std::vector<std::string>& warnings) {
    std::wstring envPath = FindEnvFile();
    if (envPath.empty()) return false;
    std::vector<std::pair<std::string, std::string>> vars;
    std::string err;
    if (!ParseEnvFile(envPath, vars, err)) {
        warnings.push_back("Could not read .env file: " + err);
        return false;
    }
    std::string dest, destLegacy, token, chat, apiUrl, network, interval, threshold, fee;
    for (const auto& kv : vars) {
        std::string k = util::ToUpper(util::Trim(kv.first));
        if (k == "DESTINATION_ADDRESS") dest = kv.second;
        else if (k == "DESTINATION_ADDDRESS") destLegacy = kv.second;  // original .env spelling variant
        else if (k == "TELEGRAM_BOT_TOKEN") token = kv.second;
        else if (k == "TELEGRAM_CHAT_ID") chat = kv.second;
        else if (k == "BITCOIN_API_URL" || k == "ESPLORA_API_URL") apiUrl = kv.second;
        else if (k == "NETWORK") network = kv.second;
        else if (k == "MONITOR_INTERVAL_SECONDS") interval = kv.second;
        else if (k == "THRESHOLD_BTC") threshold = kv.second;
        else if (k == "FEE_RATE_SAT_VB") fee = kv.second;
    }
    std::string useDest = !dest.empty() ? dest : destLegacy;
    if (!useDest.empty()) cfg.destinationAddress = util::Trim(useDest);
    if (!token.empty()) cfg.telegramToken = util::Trim(token);
    if (!chat.empty()) cfg.telegramChatId = util::Trim(chat);
    if (!apiUrl.empty()) cfg.apiUrl = util::Trim(apiUrl);
    if (!network.empty()) {
        bitcoin::Network n;
        if (bitcoin::ParseNetworkId(network, n))
            cfg.network = n;
        else
            warnings.push_back(".env: unknown NETWORK value (using Mainnet).");
    }
    if (!interval.empty()) {
        int64_t v;
        if (util::ParseInt64(interval, v) && v >= kMinIntervalSeconds && v <= kMaxIntervalSeconds)
            cfg.intervalSeconds = (int)v;
        else
            warnings.push_back(".env: MONITOR_INTERVAL_SECONDS is invalid (using 30s).");
    }
    if (!threshold.empty()) {
        int64_t sats;
        std::string perr;
        if (util::ParseBtcToSats(threshold, sats, perr))
            cfg.thresholdSats = sats;
        else
            warnings.push_back(".env: THRESHOLD_BTC is invalid (" + perr + "); using default 0.0001 BTC.");
    }
    if (!fee.empty()) {
        int64_t v;
        if (util::ParseInt64(fee, v) && v >= 0 && v <= kMaxFeeRateSatVb)
            cfg.feeRateSatVb = (int)v;
        else
            warnings.push_back(".env: FEE_RATE_SAT_VB is invalid; using automatic fees.");
    }
    return true;
}

bool ConfigStore::Load(AppData& data, std::vector<std::string>& warnings, bool& loadedExisting) {
    data = AppData();
    loadedExisting = false;
    std::string text, err;
    if (util::FileExists(ConfigPath()) && util::ReadFileText(ConfigPath(), text, err)) {
        loadedExisting = true;
        try {
            json j = json::parse(text);
            if (!j.is_object()) throw std::runtime_error("root is not an object");
            if (j.contains("network") && j["network"].is_string()) {
                bitcoin::Network n;
                if (bitcoin::ParseNetworkId(j["network"].get<std::string>(), n)) data.config.network = n;
            }
            if (j.contains("api_url") && j["api_url"].is_string()) data.config.apiUrl = j["api_url"].get<std::string>();
            if (j.contains("destination_address") && j["destination_address"].is_string())
                data.config.destinationAddress = j["destination_address"].get<std::string>();
            if (j.contains("interval_seconds") && j["interval_seconds"].is_number_integer())
                data.config.intervalSeconds = j["interval_seconds"].get<int>();
            if (j.contains("threshold_sats") && j["threshold_sats"].is_number_integer())
                data.config.thresholdSats = j["threshold_sats"].get<int64_t>();
            if (j.contains("fee_rate_sat_vb") && j["fee_rate_sat_vb"].is_number_integer())
                data.config.feeRateSatVb = j["fee_rate_sat_vb"].get<int>();
            if (j.contains("telegram_chat_id") && j["telegram_chat_id"].is_string())
                data.config.telegramChatId = j["telegram_chat_id"].get<std::string>();
            if (j.contains("secrets_enc") && j["secrets_enc"].is_string() && !j["secrets_enc"].get<std::string>().empty()) {
                std::vector<uint8_t> cipher, plain;
                if (!util::Base64Decode(j["secrets_enc"].get<std::string>(), cipher) ||
                    !DpapiUnprotect(cipher, plain, err)) {
                    warnings.push_back("Saved secrets could not be decrypted for this Windows user (" + err + ").");
                } else {
                    std::string secJson(plain.begin(), plain.end());
                    util::SecureZero(plain);
                    try {
                        json s = json::parse(secJson);
                        if (s.contains("telegram_token") && s["telegram_token"].is_string())
                            data.config.telegramToken = s["telegram_token"].get<std::string>();
                        if (s.contains("wallets") && s["wallets"].is_array()) {
                            for (const auto& w : s["wallets"]) {
                                if (!w.is_object()) continue;
                                Wallet wl;
                                wl.address = w.value("address", std::string());
                                wl.privateKeyHex = w.value("private_key_hex", std::string());
                                wl.verified = true;
                                bitcoin::Network wn = data.config.network;
                                bitcoin::ParseNetworkId(w.value("network", std::string()), wn);
                                wl.network = wn;
                                wl.taprootMode = (w.value("taproot_mode", std::string("bip86")) == "direct")
                                                     ? bitcoin::TaprootMode::Direct
                                                     : bitcoin::TaprootMode::Bip86;
                                // Re-validate stored key/address pairs; never load an unverified sweep key.
                                // The address itself determines the derivation mode (BIP86 or direct P2TR).
                                bitcoin::P2trCheck check =
                                    bitcoin::ValidateP2trKeyAndAddress(wl.address, wl.privateKeyHex, wl.network);
                                if (check.status == bitcoin::KeyAddressStatus::Verified) {
                                    wl.address = check.address;
                                    wl.privateKeyHex = check.normalizedKeyHex;
                                    wl.taprootMode = check.mode;
                                    data.wallets.push_back(std::move(wl));
                                } else {
                                    warnings.push_back("A saved wallet failed key/address validation and was skipped.");
                                }
                            }
                        }
                    } catch (const std::exception&) {
                        warnings.push_back("Saved secrets are malformed and were ignored.");
                    }
                    util::SecureZero(secJson);
                }
            }
        } catch (const std::exception&) {
            warnings.push_back("config.json is corrupt; falling back to .env defaults.");
            data = AppData();
            loadedExisting = false;
        }
    }
    if (!loadedExisting) {
        LoadEnvDefaults(data.config, warnings);
    }
    // Defensive bounds.
    data.config.intervalSeconds = std::clamp(data.config.intervalSeconds, kMinIntervalSeconds, kMaxIntervalSeconds);
    data.config.feeRateSatVb = std::clamp(data.config.feeRateSatVb, 0, kMaxFeeRateSatVb);
    return true;
}

bool ConfigStore::Save(const AppData& data, std::string& err) {
    if (!util::EnsureDirectory(dataDir_, err)) return false;
    try {
        json j;
        j["version"] = 1;
        j["network"] = bitcoin::GetNetworkInfo(data.config.network).id;
        j["api_url"] = data.config.apiUrl;
        j["destination_address"] = data.config.destinationAddress;
        j["interval_seconds"] = data.config.intervalSeconds;
        j["threshold_sats"] = data.config.thresholdSats;
        j["fee_rate_sat_vb"] = data.config.feeRateSatVb;
        j["telegram_chat_id"] = data.config.telegramChatId;

        json secrets;
        secrets["telegram_token"] = data.config.telegramToken;
        json walletsJson = json::array();
        for (const auto& w : data.wallets) {
            if (!w.verified || w.privateKeyHex.empty()) continue;
            json wj;
            wj["address"] = w.address;
            wj["private_key_hex"] = w.privateKeyHex;
            wj["network"] = bitcoin::GetNetworkInfo(w.network).id;
            wj["taproot_mode"] = bitcoin::TaprootModeId(w.taprootMode);
            walletsJson.push_back(std::move(wj));
        }
        secrets["wallets"] = std::move(walletsJson);
        std::string secJson = secrets.dump();
        std::vector<uint8_t> plain(secJson.begin(), secJson.end());
        std::vector<uint8_t> cipher;
        bool encOk = DpapiProtect(plain, cipher, err);
        util::SecureZero(plain);
        util::SecureZero(secJson);
        if (!encOk) return false;
        j["secrets_enc"] = util::Base64Encode(cipher);
        util::SecureZero(cipher);
        std::string out = j.dump(2);
        std::vector<uint8_t> bytes(out.begin(), out.end());
        return util::WriteFileBytesAtomic(ConfigPath(), bytes, err);
    } catch (const std::exception& e) {
        err = std::string("Failed to serialize config: ") + e.what();
        return false;
    }
}
