#pragma once

#include "bitcoin.h"
#include "config.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace watcher {

enum class LogLevel { Info, Success, Warning, Error };

enum class RunStatus {
    Idle,
    Watching,
    Sweeping,
    Swept,
    BelowFee,
    WatchOnly,
    WatchOnlyFunded,
    Error,
};

struct WalletUpdate {
    std::string address;
    RunStatus status = RunStatus::Idle;
    bool hasBalance = true;  // false => keep previous balance in the UI
    int64_t balanceSats = 0;
    int64_t lastChecked = 0;
    std::string error;
};

struct SweepInfo {
    std::string address;
    std::string destination;
    std::string txid;
    int64_t inputSats = 0;
    int64_t outputSats = 0;
    int64_t feeSats = 0;
    double feeRateSatVb = 0.0;
    size_t vsize = 0;
    size_t inputCount = 0;
    int64_t timestamp = 0;
};

struct CycleInfo {
    int walletsChecked = 0;
    int walletsOk = 0;
    int walletsErrored = 0;
    int aboveThreshold = 0;
    int swept = 0;
    int watchOnlyFunded = 0;
    double durationSec = 0.0;
    int64_t nextCheckEpoch = 0;
    int64_t timestamp = 0;
};

struct EngineEvent {
    enum class Type { WalletUpdated, SweepSucceeded, Log, CycleCompleted, Stopped };
    Type type = Type::Log;
    int64_t timestamp = 0;
    LogLevel level = LogLevel::Info;
    std::string message;
    WalletUpdate wallet;
    SweepInfo sweep;
    CycleInfo cycle;
};

using EventCallback = std::function<void(std::unique_ptr<EngineEvent>)>;

std::string BuildTelegramSweepMessage(const SweepInfo& info, bitcoin::Network network);

class Engine {
public:
    Engine() = default;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    bool Start(const AppConfig& cfg, const std::vector<Wallet>& wallets, EventCallback callback, std::string& err);
    void RequestStop();
    void Join();
    bool Running() const;

private:
    void ThreadMain(AppConfig cfg, std::vector<Wallet> wallets, EventCallback callback);

    std::thread thread_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool stopRequested_ = false;
};

}  // namespace watcher
