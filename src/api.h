#pragma once

#include "bitcoin.h"
#include "config.h"

#include <cstdint>
#include <string>
#include <vector>

struct HttpResponse {
    int status = 0;
    std::string body;
    long retryAfterSeconds = -1;  // parsed from Retry-After / rate-limit headers (-1 = absent)
};

// Extra detail for callers that pace requests and back off on HTTP 429.
struct EsploraResultInfo {
    bool rateLimited = false;
    int retryAfterSeconds = -1;
};

class HttpClient {
public:
    HttpClient();
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    // Returns false only on transport errors. HTTP error statuses are returned in resp.status.
    bool Request(const std::string& method, const std::string& url, const std::string& body,
                 const std::wstring& contentType, HttpResponse& resp, std::string& err);

private:
    void* session_ = nullptr;
};

class EsploraClient {
public:
    explicit EsploraClient(const AppConfig& cfg);

    const std::string& BaseUrl() const { return baseUrl_; }
    bool GetUtxos(const std::string& address, std::vector<bitcoin::Utxo>& out, std::string& err,
                  EsploraResultInfo* info = nullptr);
    bool GetFeeRate(double& outSatVb, std::string& err, EsploraResultInfo* info = nullptr);
    bool Broadcast(const std::string& rawTxHex, std::string& outTxid, std::string& err);

private:
    bool GetWithFallback(const std::string& path, const char* what, HttpResponse& resp, std::string& err,
                         EsploraResultInfo* info);

    std::vector<std::string> bases_;
    size_t activeIndex_ = 0;
    std::string baseUrl_;
    std::string initError_;
    HttpClient http_;
};

class TelegramClient {
public:
    static bool SendText(const AppConfig& cfg, const std::string& text, std::string& err);
    static bool SendTestMessage(const AppConfig& cfg, std::string& err);
    static bool GetMe(const std::string& token, std::string& outUsername, std::string& err);
    static std::string ApiBase();
};

// Collapses whitespace and truncates external response bodies for safe logging.
std::string SanitizeForLog(const std::string& text, size_t maxLen = 180);
