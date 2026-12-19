#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bitcoin {

enum class Network { Mainnet = 0, Testnet4 = 1, Signet = 2, Regtest = 3 };

struct NetworkInfo {
    Network network;
    const char* id;
    const char* displayName;
    const char* hrp;
    const char* defaultApiUrl;
};

const NetworkInfo& GetNetworkInfo(Network network);
bool ParseNetworkId(const std::string& id, Network& out);
std::vector<Network> AllNetworks();
std::string DefaultApiUrl(Network network);

enum class AddressType { Unknown, P2TR, P2WPKH, P2WSH, P2PKH, P2SH };

struct DecodedAddress {
    bool ok = false;
    AddressType type = AddressType::Unknown;
    Network network = Network::Mainnet;
    std::string address;                  // canonical (lowercase for bech32)
    std::string hrp;                      // for segwit addresses
    std::vector<uint8_t> program;         // witness program or hash160
    std::vector<uint8_t> scriptPubKey;
    std::string error;
};

// Decodes and validates an address for the given network. For P2TR destinations
// the 32-byte output key must be a valid point on secp256k1.
DecodedAddress DecodeAddress(const std::string& address, Network network);

enum class KeyAddressStatus { Verified, Mismatch, InvalidKey, InvalidAddress };

// Two supported ways a P2TR output key can be derived from a private key:
//  - Bip86:  Q = P + H_TapTweak(P)G with empty script tree (standard tr()/BIP86 wallets).
//  - Direct: Q = P, the x-only public key itself (untweaked rawtr-style output).
// Both are consensus-valid key-path outputs; they need different signing keys.
enum class TaprootMode { Bip86, Direct };

const char* TaprootModeId(TaprootMode mode);       // "bip86" or "direct"
const char* TaprootModeDisplay(TaprootMode mode);  // "BIP86" or "Direct P2TR"

struct P2trCheck {
    KeyAddressStatus status = KeyAddressStatus::InvalidAddress;
    TaprootMode mode = TaprootMode::Bip86;  // valid when status == Verified
    std::string address;                    // trimmed input address
    std::string normalizedKeyHex;           // only set for Verified
    std::string derivedAddress;             // matching (or BIP86-derived) address, if possible
    std::string detail;
    bool Sweepable() const { return status == KeyAddressStatus::Verified; }
};

// Validates a p2tr_address/private_key pair against both derivation rules (BIP86 tweaked or direct).
P2trCheck ValidateP2trKeyAndAddress(const std::string& addressRaw, const std::string& keyRaw, Network network);
bool P2trAddressFromKeyHex(const std::string& keyRaw, Network network, TaprootMode mode, std::string& outAddress,
                           std::string& err);

// ---------------------------------------------------------------------------
// Transactions and BIP341 key-path signing
// ---------------------------------------------------------------------------
struct TxIn {
    std::array<uint8_t, 32> prevTxid{};  // internal byte order (as serialized)
    uint32_t vout = 0;
    std::vector<uint8_t> scriptSig;
    uint32_t sequence = 0xfffffffd;
    std::vector<std::vector<uint8_t>> witness;
};

struct TxOut {
    int64_t value = 0;
    std::vector<uint8_t> scriptPubKey;
};

struct Transaction {
    int32_t version = 2;
    std::vector<TxIn> vin;
    std::vector<TxOut> vout;
    uint32_t locktime = 0;
};

struct PrevOut {
    int64_t amount = 0;
    std::vector<uint8_t> scriptPubKey;
};

struct Utxo {
    std::string txid;  // display (big-endian) hex
    uint32_t vout = 0;
    int64_t value = 0;
};

std::vector<uint8_t> SerializeTransaction(const Transaction& tx, bool includeWitness);
bool ParseTransaction(const std::vector<uint8_t>& raw, Transaction& tx, std::string& err);
std::string ComputeTxidHex(const Transaction& tx);
std::string ReverseHex(std::string hex);

// Computes the BIP341 key-path signature hash (no annex, no script-path extension).
bool ComputeTaprootKeyPathSighash(const Transaction& tx, const std::vector<PrevOut>& prevouts, size_t inputIndex,
                                  uint8_t hashType, std::array<uint8_t, 32>& outSighash, std::string& err);

size_t CompactSizeLen(uint64_t value);
size_t EstimateSweepVsize(size_t inputCount, size_t destinationScriptLen);
// Returns the fee in satoshis, rounded up to whole satoshis.
int64_t ComputeSweepFee(double feeRateSatVb, size_t inputCount, size_t destinationScriptLen);

constexpr int64_t kMinSweepOutputSats = 546;
constexpr double kMaxAutoFeeRateSatVb = 500.0;

struct SweepTx {
    std::string rawHex;
    std::string txid;
    int64_t inputTotal = 0;
    int64_t fee = 0;
    int64_t outputValue = 0;
    size_t vsize = 0;
    size_t inputCount = 0;
    double feeRateSatVb = 0.0;
};

// Builds and signs a transaction that spends all UTXOs of a P2TR address to the
// destination with a single output (no change) and SIGHASH_DEFAULT key-path signatures.
// mode selects whether the source output key is BIP86-tweaked or the direct x-only pubkey.
bool BuildAndSignSweepTx(const std::string& privateKeyHex, const std::string& sourceAddress, TaprootMode mode,
                         const std::vector<Utxo>& utxos, const DecodedAddress& destination, double feeRateSatVb,
                         SweepTx& out, std::string& err);

}  // namespace bitcoin
