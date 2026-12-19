#pragma once

#include "bitcoin.h"

#include <cstdint>
#include <string>
#include <vector>

struct AppConfig {
    bitcoin::Network network = bitcoin::Network::Mainnet;
    std::string apiUrl;  // empty = network default
    std::string destinationAddress;
    int intervalSeconds = 30;
    int64_t thresholdSats = 10000;  // 0.0001 BTC
    int feeRateSatVb = 0;           // 0 = automatic fee estimate
    std::string telegramToken;
    std::string telegramChatId;

    std::string EffectiveApiUrl() const;
};

struct Wallet {
    std::string address;
    std::string privateKeyHex;  // only kept for verified (sweepable) wallets
    bool verified = false;      // true = key controls address and can sweep
    bitcoin::Network network = bitcoin::Network::Mainnet;
    bitcoin::TaprootMode taprootMode = bitcoin::TaprootMode::Bip86;  // how the output key derives from the key
};

struct AppData {
    AppConfig config;
    std::vector<Wallet> wallets;
};

constexpr int kMinIntervalSeconds = 5;
constexpr int kMaxIntervalSeconds = 86400;
constexpr int kMaxFeeRateSatVb = 5000;

// Validates and normalizes an Esplora-compatible API base URL. An empty value
// selects the default for the network. HTTPS is required except for local hosts.
bool NormalizeApiUrl(const std::string& raw, bitcoin::Network network, std::string& outUrl, std::string& err);
bool IsValidTelegramToken(const std::string& token);
bool IsValidTelegramChatId(const std::string& chatId);
bool ValidateConfig(const AppConfig& cfg, std::string& err, bool requireDestination = true);

// Parses a .env file (KEY=VALUE, optional quotes/comments).
bool ParseEnvFile(const std::wstring& path, std::vector<std::pair<std::string, std::string>>& out, std::string& err);

class ConfigStore {
public:
    ConfigStore(std::wstring dataDir, std::wstring envFileOverride = L"");

    const std::wstring& DataDir() const { return dataDir_; }
    std::wstring ConfigPath() const;
    std::wstring LogsDir() const;
    std::wstring FindEnvFile() const;

    // Loads config.json when present; on first run (no config) seeds settings from .env.
    bool Load(AppData& data, std::vector<std::string>& warnings, bool& loadedExisting);
    bool Save(const AppData& data, std::string& err);

private:
    bool LoadEnvDefaults(AppConfig& cfg, std::vector<std::string>& warnings);
    std::wstring dataDir_;
    std::wstring envFileOverride_;
};

// Windows DPAPI helpers (CurrentUser scope) used for secrets at rest.
bool DpapiProtect(const std::vector<uint8_t>& plain, std::vector<uint8_t>& cipher, std::string& err);
bool DpapiUnprotect(const std::vector<uint8_t>& cipher, std::vector<uint8_t>& plain, std::string& err);
