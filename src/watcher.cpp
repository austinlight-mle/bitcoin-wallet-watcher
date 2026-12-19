#include "watcher.h"

#include "api.h"
#include "util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_map>

namespace watcher {

using Clock = std::chrono::steady_clock;

std::string BuildTelegramSweepMessage(const SweepInfo& info, bitcoin::Network network) {
    const auto& net = bitcoin::GetNetworkInfo(network);
    std::string msg = "Bitcoin deposit swept to cold wallet\n";
    msg += "Network: " + std::string(net.displayName) + "\n";
    msg += "From: " + info.address + "\n";
    msg += "To: " + info.destination + "\n";
    msg += "Amount: " + util::FormatBtc(info.outputSats) + " BTC\n";
    msg += "Network fee: " + util::FormatBtc(info.feeSats) + " BTC\n";
    msg += "TxID: " + info.txid + "\n";
    msg += "Time: " + util::FormatUtcTime(info.timestamp, "%Y-%m-%d %H:%M:%S UTC");
    return msg;
}

namespace {

EngineEvent* MakeEvent(EngineEvent::Type type) {
    auto* ev = new EngineEvent();
    ev->type = type;
    ev->timestamp = util::NowUnixSeconds();
    return ev;
}

struct AddressState {
    std::string lastError;
    bool belowFeeLogged = false;
    bool watchFundedLogged = false;
    bool networkLogged = false;
};

void EmitLog(const EventCallback& cb, LogLevel level, const std::string& message) {
    auto* ev = MakeEvent(EngineEvent::Type::Log);
    ev->level = level;
    ev->message = message;
    cb(std::unique_ptr<EngineEvent>(ev));
}

void EmitWallet(const EventCallback& cb, const std::string& address, RunStatus status, bool hasBalance,
                int64_t balanceSats, int64_t lastChecked, const std::string& error = "") {
    auto* ev = MakeEvent(EngineEvent::Type::WalletUpdated);
    ev->wallet.address = address;
    ev->wallet.status = status;
    ev->wallet.hasBalance = hasBalance;
    ev->wallet.balanceSats = balanceSats;
    ev->wallet.lastChecked = lastChecked;
    ev->wallet.error = error;
    cb(std::unique_ptr<EngineEvent>(ev));
}

}  // namespace

Engine::~Engine() {
    RequestStop();
    Join();
}

bool Engine::Start(const AppConfig& cfg, const std::vector<Wallet>& wallets, EventCallback callback, std::string& err) {
    if (thread_.joinable()) {
        if (Running()) {
            err = "Monitoring is already active.";
            return false;
        }
        thread_.join();
    }
    if (!callback) {
        err = "Internal error: missing event callback.";
        return false;
    }
    AppConfig checked = cfg;
    if (!ValidateConfig(checked, err, true)) return false;
    std::string url;
    if (!NormalizeApiUrl(checked.apiUrl, checked.network, url, err)) return false;
    checked.apiUrl = url;
    bitcoin::DecodedAddress dest = bitcoin::DecodeAddress(checked.destinationAddress, checked.network);
    if (!dest.ok) {
        err = "Destination address is invalid: " + dest.error;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopRequested_ = false;
    }
    thread_ = std::thread(&Engine::ThreadMain, this, checked, wallets, std::move(callback));
    return true;
}

void Engine::RequestStop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopRequested_ = true;
    }
    cv_.notify_all();
}

void Engine::Join() {
    if (thread_.joinable()) thread_.join();
}

bool Engine::Running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !stopRequested_ && thread_.joinable();
}

void Engine::ThreadMain(AppConfig cfg, std::vector<Wallet> wallets, EventCallback cb) {
    auto isStopping = [&]() {
        std::lock_guard<std::mutex> lock(mutex_);
        return stopRequested_;
    };

    bitcoin::DecodedAddress dest = bitcoin::DecodeAddress(cfg.destinationAddress, cfg.network);
    EsploraClient api(cfg);
    std::set<std::pair<std::string, uint32_t>> pendingSpent;
    std::unordered_map<std::string, AddressState> states;
    bool telegramConfigured = !util::Trim(cfg.telegramToken).empty() && !util::Trim(cfg.telegramChatId).empty();
    bool telegramSkipLogged = false;

    const std::string netName = bitcoin::GetNetworkInfo(cfg.network).displayName;
    const std::string shortDest = util::Shorten(util::Trim(cfg.destinationAddress), 10, 8);
    EmitLog(cb, LogLevel::Info,
            "Monitoring started - " + std::to_string(wallets.size()) + " wallet" + (wallets.size() == 1 ? "" : "s") +
                ", every " + std::to_string(cfg.intervalSeconds) + "s, threshold " + util::FormatBtc(cfg.thresholdSats) +
                " BTC, network " + netName + ", auto-sweep to " + shortDest);
    if (telegramConfigured)
        EmitLog(cb, LogLevel::Info, "Telegram notifications enabled.");
    else
        EmitLog(cb, LogLevel::Info, "Telegram notifications are off (set bot token and chat ID in Settings).");
    if (cfg.feeRateSatVb > 0)
        EmitLog(cb, LogLevel::Info, "Using fixed fee rate: " + std::to_string(cfg.feeRateSatVb) + " sat/vB.");
    else
        EmitLog(cb, LogLevel::Info, "Fee rate: automatic (Esplora estimate, target 2 blocks, max " +
                                        std::to_string((int)bitcoin::kMaxAutoFeeRateSatVb) + " sat/vB).");

    auto noteAddressError = [&](const Wallet& w, const std::string& message) {
        AddressState& st = states[w.address];
        if (st.lastError != message) {
            st.lastError = message;
            EmitLog(cb, LogLevel::Error, message);
        }
    };
    auto clearAddressError = [&](const std::string& address) {
        auto it = states.find(address);
        if (it != states.end()) it->second.lastError.clear();
    };

    while (!isStopping()) {
        auto cycleStart = Clock::now();
        CycleInfo cycle;
        cycle.timestamp = util::NowUnixSeconds();

        bool feeFetched = false, feeOk = false;
        double feeRate = 0.0;
        std::string feeError;

        for (const Wallet& w : wallets) {
            if (isStopping()) break;
            const std::string shortAddr = util::Shorten(w.address, 12, 6);
            AddressState& st = states[w.address];
            int64_t now = util::NowUnixSeconds();

            if (w.network != cfg.network) {
                std::string msg = "Wallet " + shortAddr + " was imported for " +
                                  bitcoin::GetNetworkInfo(w.network).displayName + " but monitoring uses " + netName +
                                  "; it is skipped.";
                if (!st.networkLogged) {
                    EmitLog(cb, LogLevel::Warning, msg);
                    st.networkLogged = true;
                }
                EmitWallet(cb, w.address, RunStatus::Error, false, 0, 0, msg);
                cycle.walletsErrored++;
                continue;
            }

            std::vector<bitcoin::Utxo> fetched;
            std::string err;
            if (!api.GetUtxos(w.address, fetched, err)) {
                noteAddressError(w, "Balance check failed for " + shortAddr + ": " + err);
                EmitWallet(cb, w.address, RunStatus::Error, false, 0, 0, err);
                cycle.walletsErrored++;
                continue;
            }
            st.networkLogged = false;

            std::vector<bitcoin::Utxo> utxos;
            int64_t balance = 0;
            for (const auto& u : fetched) {
                if (pendingSpent.count({u.txid, u.vout})) continue;
                if (balance > 2100000000000000LL - u.value) continue;
                balance += u.value;
                utxos.push_back(u);
            }
            cycle.walletsChecked++;
            bool above = balance > cfg.thresholdSats;
            if (above) cycle.aboveThreshold++;

            if (!w.verified) {
                clearAddressError(w.address);
                if (above) {
                    cycle.watchOnlyFunded++;
                    if (!st.watchFundedLogged) {
                        st.watchFundedLogged = true;
                        EmitLog(cb, LogLevel::Warning,
                                "Watch-only wallet " + shortAddr + " holds " + util::FormatBtc(balance) +
                                    " BTC (above threshold), but its private key does not control the address; no sweep attempted.");
                    }
                } else {
                    st.watchFundedLogged = false;
                }
                EmitWallet(cb, w.address, above ? RunStatus::WatchOnlyFunded : RunStatus::WatchOnly, true, balance, now);
                continue;
            }

            if (!above) {
                st.belowFeeLogged = false;
                clearAddressError(w.address);
                EmitWallet(cb, w.address, RunStatus::Watching, true, balance, now);
                continue;
            }

            // Determine fee rate.
            if (cfg.feeRateSatVb > 0) {
                feeRate = (double)cfg.feeRateSatVb;
            } else {
                if (!feeFetched) {
                    feeFetched = true;
                    double rawRate = 0.0;
                    feeOk = api.GetFeeRate(rawRate, feeError);
                    if (feeOk) {
                        if (rawRate > bitcoin::kMaxAutoFeeRateSatVb) {
                            EmitLog(cb, LogLevel::Warning,
                                    "Estimated fee rate " + std::to_string(rawRate) + " sat/vB exceeds the safety cap; using " +
                                        std::to_string((int)bitcoin::kMaxAutoFeeRateSatVb) + " sat/vB.");
                        }
                        feeRate = std::clamp(rawRate, 1.0, bitcoin::kMaxAutoFeeRateSatVb);
                    }
                }
                if (!feeOk) {
                    noteAddressError(w, "Fee estimate failed for " + shortAddr + ": " + feeError);
                    EmitWallet(cb, w.address, RunStatus::Error, true, balance, now, feeError);
                    cycle.walletsErrored++;
                    continue;
                }
                clearAddressError(w.address);
            }

            int64_t fee = bitcoin::ComputeSweepFee(feeRate, utxos.size(), dest.scriptPubKey.size());
            if (balance - fee < bitcoin::kMinSweepOutputSats) {
                if (!st.belowFeeLogged) {
                    st.belowFeeLogged = true;
                    EmitLog(cb, LogLevel::Warning,
                            "Wallet " + shortAddr + " holds " + util::FormatBtc(balance) +
                                " BTC (above threshold) but cannot cover the " + util::FormatBtc(fee) +
                                " BTC network fee plus the minimum output; skipping sweep.");
                }
                EmitWallet(cb, w.address, RunStatus::BelowFee, true, balance, now);
                continue;
            }
            st.belowFeeLogged = false;
            clearAddressError(w.address);

            EmitWallet(cb, w.address, RunStatus::Sweeping, true, balance, now);
            bitcoin::SweepTx tx;
            if (!bitcoin::BuildAndSignSweepTx(w.privateKeyHex, w.address, w.taprootMode, utxos, dest, feeRate, tx, err)) {
                noteAddressError(w, "Could not build sweep transaction for " + shortAddr + ": " + err);
                EmitWallet(cb, w.address, RunStatus::Error, true, balance, now, err);
                cycle.walletsErrored++;
                continue;
            }
            std::string txid;
            if (!api.Broadcast(tx.rawHex, txid, err)) {
                noteAddressError(w, "Broadcast failed for " + shortAddr + ": " + err);
                EmitWallet(cb, w.address, RunStatus::Error, true, balance, now, err);
                cycle.walletsErrored++;
                continue;
            }
            clearAddressError(w.address);
            for (const auto& u : utxos) pendingSpent.insert({u.txid, u.vout});

            EmitWallet(cb, w.address, RunStatus::Swept, true, 0, now);
            SweepInfo info;
            info.address = w.address;
            info.destination = util::Trim(cfg.destinationAddress);
            info.txid = txid;
            info.inputSats = tx.inputTotal;
            info.outputSats = tx.outputValue;
            info.feeSats = tx.fee;
            info.feeRateSatVb = feeRate;
            info.vsize = tx.vsize;
            info.inputCount = tx.inputCount;
            info.timestamp = now;
            {
                auto* ev = MakeEvent(EngineEvent::Type::SweepSucceeded);
                ev->sweep = info;
                cb(std::unique_ptr<EngineEvent>(ev));
            }
            cycle.swept++;
            EmitLog(cb, LogLevel::Success,
                    "Swept " + util::FormatBtc(tx.outputValue) + " BTC from " + shortAddr + " (" +
                        std::to_string(tx.inputCount) + " input" + (tx.inputCount == 1 ? "" : "s") + ", fee " +
                        util::FormatBtc(tx.fee) + " BTC @ " + util::FormatDecimal(feeRate, 3) +
                        " sat/vB) - txid " + util::Shorten(txid, 10, 8));

            if (telegramConfigured) {
                std::string terr;
                if (TelegramClient::SendText(cfg, BuildTelegramSweepMessage(info, cfg.network), terr)) {
                    EmitLog(cb, LogLevel::Success, "Telegram notification sent for sweep " + util::Shorten(txid, 10, 8) + ".");
                } else {
                    EmitLog(cb, LogLevel::Warning, "Telegram notification failed: " + terr);
                }
            } else if (!telegramSkipLogged) {
                telegramSkipLogged = true;
                EmitLog(cb, LogLevel::Info, "Sweep complete, but Telegram notification was skipped (not configured).");
            }
        }

        if (isStopping()) break;

        auto elapsed = std::chrono::duration<double>(Clock::now() - cycleStart).count();
        cycle.durationSec = elapsed;
        cycle.walletsOk = cycle.walletsChecked;
        double waitSec = (double)cfg.intervalSeconds - elapsed;
        if (waitSec < 0) waitSec = 0;
        cycle.nextCheckEpoch = util::NowUnixSeconds() + (int64_t)std::ceil(waitSec);

        {
            std::string summary = "Cycle complete - " + std::to_string(cycle.walletsChecked) + " checked, " +
                                  std::to_string(cycle.aboveThreshold) + " above threshold, " +
                                  std::to_string(cycle.swept) + " swept, " + std::to_string(cycle.walletsErrored) +
                                  " error" + (cycle.walletsErrored == 1 ? "" : "s") + " (" +
                                  util::FormatDecimal(cycle.durationSec, 2) + "s)";
            EmitLog(cb, cycle.walletsErrored > 0 ? LogLevel::Warning : LogLevel::Info, summary);
        }
        {
            auto* ev = MakeEvent(EngineEvent::Type::CycleCompleted);
            ev->cycle = cycle;
            cb(std::unique_ptr<EngineEvent>(ev));
        }

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_for(lock, std::chrono::duration<double>(waitSec), [&]() { return stopRequested_; });
    }

    EmitLog(cb, LogLevel::Info, "Monitoring stopped.");
    cb(std::unique_ptr<EngineEvent>(MakeEvent(EngineEvent::Type::Stopped)));
}

}  // namespace watcher
