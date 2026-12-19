#include "bitcoin.h"

#include "crypto.h"
#include "util.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bitcoin {

namespace {
const NetworkInfo kNetworks[] = {
    {Network::Mainnet, "mainnet", "Mainnet", "bc", "https://blockstream.info/api"},
    {Network::Testnet4, "testnet4", "Testnet4", "tb", "https://mempool.space/testnet4/api"},
    {Network::Signet, "signet", "Signet", "tb", "https://mempool.space/signet/api"},
    {Network::Regtest, "regtest", "Regtest", "bcrt", "http://127.0.0.1:3000"},
};

void PutLE16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)(x & 0xff));
    v.push_back((uint8_t)((x >> 8) & 0xff));
}
void PutLE32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back((uint8_t)((x >> (8 * i)) & 0xff));
}
void PutLE64(std::vector<uint8_t>& v, uint64_t x) {
    for (int i = 0; i < 8; ++i) v.push_back((uint8_t)((x >> (8 * i)) & 0xff));
}
void PutCompactSize(std::vector<uint8_t>& v, uint64_t x) {
    if (x < 253) {
        v.push_back((uint8_t)x);
    } else if (x <= 0xffff) {
        v.push_back(253);
        PutLE16(v, (uint16_t)x);
    } else if (x <= 0xffffffffULL) {
        v.push_back(254);
        PutLE32(v, (uint32_t)x);
    } else {
        v.push_back(255);
        PutLE64(v, x);
    }
}

struct Reader {
    const std::vector<uint8_t>& d;
    size_t pos = 0;
    explicit Reader(const std::vector<uint8_t>& data) : d(data) {}
    bool Need(size_t n) const { return pos + n <= d.size(); }
    bool U8(uint8_t& x) {
        if (!Need(1)) return false;
        x = d[pos++];
        return true;
    }
    bool U32(uint32_t& x) {
        if (!Need(4)) return false;
        x = 0;
        for (int i = 0; i < 4; ++i) x |= (uint32_t)d[pos + i] << (8 * i);
        pos += 4;
        return true;
    }
    bool U64(uint64_t& x) {
        if (!Need(8)) return false;
        x = 0;
        for (int i = 0; i < 8; ++i) x |= (uint64_t)d[pos + i] << (8 * i);
        pos += 8;
        return true;
    }
    bool CompactSize(uint64_t& x) {
        uint8_t first;
        if (!U8(first)) return false;
        if (first < 253) {
            x = first;
            return true;
        }
        if (first == 253) {
            if (!Need(2)) return false;
            x = (uint64_t)d[pos] | ((uint64_t)d[pos + 1] << 8);
            pos += 2;
            return true;
        }
        if (first == 254) {
            uint32_t v;
            if (!U32(v)) return false;
            x = v;
            return true;
        }
        return U64(x);
    }
    bool Bytes(size_t n, std::vector<uint8_t>& out) {
        if (!Need(n)) return false;
        out.assign(d.begin() + pos, d.begin() + pos + n);
        pos += n;
        return true;
    }
};

// BIP341 sub-hashes and sha_single_output use a single SHA256 (not SHA256d).
std::vector<uint8_t> Sha256dVec(const std::vector<uint8_t>& data) {
    auto h = crypto::Sha256::Hash(data.data(), data.size());
    return std::vector<uint8_t>(h.begin(), h.end());
}

std::vector<uint8_t> SerializeOutput(const TxOut& o) {
    std::vector<uint8_t> buf;
    PutLE64(buf, (uint64_t)o.value);
    PutCompactSize(buf, o.scriptPubKey.size());
    buf.insert(buf.end(), o.scriptPubKey.begin(), o.scriptPubKey.end());
    return buf;
}
}  // namespace

const NetworkInfo& GetNetworkInfo(Network network) {
    for (const auto& n : kNetworks)
        if (n.network == network) return n;
    return kNetworks[0];
}

bool ParseNetworkId(const std::string& id, Network& out) {
    std::string s = util::ToLower(util::Trim(id));
    for (const auto& n : kNetworks) {
        if (s == n.id) {
            out = n.network;
            return true;
        }
    }
    if (s == "testnet" || s == "test") {
        out = Network::Testnet4;
        return true;
    }
    if (s == "main" || s == "bitcoin") {
        out = Network::Mainnet;
        return true;
    }
    return false;
}

std::vector<Network> AllNetworks() { return {Network::Mainnet, Network::Testnet4, Network::Signet, Network::Regtest}; }

std::string DefaultApiUrl(Network network) { return GetNetworkInfo(network).defaultApiUrl; }

DecodedAddress DecodeAddress(const std::string& addressRaw, Network network) {
    DecodedAddress out;
    out.network = network;
    out.address = util::Trim(addressRaw);
    if (out.address.empty()) {
        out.error = "Address is empty.";
        return out;
    }
    const NetworkInfo& net = GetNetworkInfo(network);
    std::string hrp;
    int witver = -1;
    std::vector<uint8_t> program;
    bool isBech32m = false;
    std::string err;
    if (crypto::bech32::DecodeSegwit(out.address, hrp, witver, program, isBech32m, err)) {
        out.hrp = hrp;
        out.program = program;
        out.address = util::ToLower(out.address);
        if (hrp != net.hrp) {
            out.error = std::string("Address belongs to a different network (prefix '") + hrp + "', expected '" +
                        net.hrp + "' for " + net.displayName + ").";
            return out;
        }
        if (witver == 0) {
            if (isBech32m) {
                out.error = "Witness version 0 addresses must use bech32, not bech32m.";
                return out;
            }
            if (program.size() == 20) {
                out.type = AddressType::P2WPKH;
            } else if (program.size() == 32) {
                out.type = AddressType::P2WSH;
            } else {
                out.error = "Witness v0 program must be 20 or 32 bytes.";
                return out;
            }
            out.scriptPubKey.push_back(0x00);
            out.scriptPubKey.push_back((uint8_t)program.size());
            out.scriptPubKey.insert(out.scriptPubKey.end(), program.begin(), program.end());
            out.ok = true;
            return out;
        }
        if (witver == 1) {
            if (!isBech32m) {
                out.error = "Witness version 1 addresses must use bech32m.";
                return out;
            }
            if (program.size() != 32) {
                out.error = "Taproot (P2TR) program must be 32 bytes.";
                return out;
            }
            std::array<uint8_t, 32> x{};
            std::memcpy(x.data(), program.data(), 32);
            if (!crypto::IsValidXOnlyPubkey(x)) {
                out.error = "Address is not a valid P2TR output key (x coordinate is not on secp256k1).";
                return out;
            }
            out.type = AddressType::P2TR;
            out.scriptPubKey.push_back(0x51);
            out.scriptPubKey.push_back(0x20);
            out.scriptPubKey.insert(out.scriptPubKey.end(), program.begin(), program.end());
            out.ok = true;
            return out;
        }
        out.error = "Only witness version 0 and 1 (P2TR) addresses are supported.";
        return out;
    }

    // Not a segwit address: try Base58Check for legacy destinations.
    std::vector<uint8_t> payload;
    std::string b58err;
    if (!crypto::Base58CheckDecode(out.address, payload, b58err)) {
        out.error = b58err;
        return out;
    }
    if (payload.size() != 21) {
        out.error = "Legacy address payload length is invalid.";
        return out;
    }
    uint8_t version = payload[0];
    out.program.assign(payload.begin() + 1, payload.end());
    bool mainnet = network == Network::Mainnet;
    if (version == (mainnet ? 0x00 : 0x6f)) {
        out.type = AddressType::P2PKH;
        out.scriptPubKey = {0x76, 0xa9, 0x14};
        out.scriptPubKey.insert(out.scriptPubKey.end(), out.program.begin(), out.program.end());
        out.scriptPubKey.push_back(0x88);
        out.scriptPubKey.push_back(0xac);
        out.ok = true;
        return out;
    }
    if (version == (mainnet ? 0x05 : 0xc4)) {
        out.type = AddressType::P2SH;
        out.scriptPubKey = {0xa9, 0x14};
        out.scriptPubKey.insert(out.scriptPubKey.end(), out.program.begin(), out.program.end());
        out.scriptPubKey.push_back(0x87);
        out.ok = true;
        return out;
    }
    out.error = std::string("Address version byte is for a different network (expected ") +
                net.displayName + ").";
    return out;
}

const char* TaprootModeId(TaprootMode mode) { return mode == TaprootMode::Direct ? "direct" : "bip86"; }

const char* TaprootModeDisplay(TaprootMode mode) { return mode == TaprootMode::Direct ? "Direct P2TR" : "BIP86"; }

bool P2trAddressFromKeyHex(const std::string& keyRaw, Network network, TaprootMode mode, std::string& outAddress,
                           std::string& err) {
    std::array<uint8_t, 32> seckey{};
    if (!crypto::ParsePrivateKey(keyRaw, seckey, err)) return false;
    crypto::TaprootInfo info;
    bool ok = crypto::DeriveTaprootInfo(seckey, info, err);
    util::SecureZero(seckey.data(), seckey.size());
    if (!ok) return false;
    const std::array<uint8_t, 32>& x = (mode == TaprootMode::Direct) ? info.internalX : info.outputX;
    std::vector<uint8_t> prog(x.begin(), x.end());
    outAddress = crypto::bech32::EncodeSegwit(GetNetworkInfo(network).hrp, 1, prog);
    return true;
}

P2trCheck ValidateP2trKeyAndAddress(const std::string& addressRaw, const std::string& keyRaw, Network network) {
    P2trCheck out;
    out.address = util::Trim(addressRaw);
    std::string keyTrim = util::Trim(keyRaw);
    if (out.address.empty()) {
        out.status = KeyAddressStatus::InvalidAddress;
        out.detail = "Address cell is empty.";
        return out;
    }
    DecodedAddress decoded = DecodeAddress(out.address, network);
    if (!decoded.ok) {
        out.status = KeyAddressStatus::InvalidAddress;
        out.detail = decoded.error;
        return out;
    }
    out.address = decoded.address;
    if (decoded.type != AddressType::P2TR) {
        out.status = KeyAddressStatus::InvalidAddress;
        out.detail = "Not a P2TR (bech32m witness v1) address.";
        return out;
    }
    std::string normKey;
    std::string err;
    if (!crypto::NormalizePrivateKeyHex(keyTrim, normKey, err)) {
        out.status = KeyAddressStatus::InvalidKey;
        out.detail = err;
        return out;
    }
    std::array<uint8_t, 32> seckey{};
    crypto::TaprootInfo info;
    if (!crypto::ParsePrivateKey(normKey, seckey, err) || !crypto::DeriveTaprootInfo(seckey, info, err)) {
        util::SecureZero(seckey.data(), seckey.size());
        out.status = KeyAddressStatus::InvalidKey;
        out.detail = err.empty() ? "Invalid private key." : err;
        return out;
    }
    util::SecureZero(seckey.data(), seckey.size());
    const NetworkInfo& net = GetNetworkInfo(network);
    std::vector<uint8_t> directProg(info.internalX.begin(), info.internalX.end());
    std::vector<uint8_t> bip86Prog(info.outputX.begin(), info.outputX.end());
    std::string directAddr = crypto::bech32::EncodeSegwit(net.hrp, 1, directProg);
    std::string bip86Addr = crypto::bech32::EncodeSegwit(net.hrp, 1, bip86Prog);
    if (decoded.address == bip86Addr) {
        out.status = KeyAddressStatus::Verified;
        out.mode = TaprootMode::Bip86;
        out.derivedAddress = bip86Addr;
        out.normalizedKeyHex = normKey;
        out.detail = "Key controls this address (BIP86 tweaked P2TR).";
    } else if (decoded.address == directAddr) {
        out.status = KeyAddressStatus::Verified;
        out.mode = TaprootMode::Direct;
        out.derivedAddress = directAddr;
        out.normalizedKeyHex = normKey;
        out.detail = "Key controls this address (direct untweaked P2TR).";
    } else {
        out.status = KeyAddressStatus::Mismatch;
        out.derivedAddress = bip86Addr;
        out.detail = "Private key does not control this address (neither BIP86 nor direct P2TR output key matches).";
    }
    util::SecureZero(normKey);
    return out;
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------
size_t CompactSizeLen(uint64_t value) {
    if (value < 253) return 1;
    if (value <= 0xffff) return 3;
    if (value <= 0xffffffffULL) return 5;
    return 9;
}

std::vector<uint8_t> SerializeTransaction(const Transaction& tx, bool includeWitness) {
    bool segwit = includeWitness && std::any_of(tx.vin.begin(), tx.vin.end(),
                                                [](const TxIn& in) { return !in.witness.empty(); });
    std::vector<uint8_t> out;
    PutLE32(out, (uint32_t)tx.version);
    if (segwit) {
        out.push_back(0x00);
        out.push_back(0x01);
    }
    PutCompactSize(out, tx.vin.size());
    for (const auto& in : tx.vin) {
        out.insert(out.end(), in.prevTxid.begin(), in.prevTxid.end());
        PutLE32(out, in.vout);
        PutCompactSize(out, in.scriptSig.size());
        out.insert(out.end(), in.scriptSig.begin(), in.scriptSig.end());
        PutLE32(out, in.sequence);
    }
    PutCompactSize(out, tx.vout.size());
    for (const auto& o : tx.vout) {
        PutLE64(out, (uint64_t)o.value);
        PutCompactSize(out, o.scriptPubKey.size());
        out.insert(out.end(), o.scriptPubKey.begin(), o.scriptPubKey.end());
    }
    if (segwit) {
        for (const auto& in : tx.vin) {
            PutCompactSize(out, in.witness.size());
            for (const auto& item : in.witness) {
                PutCompactSize(out, item.size());
                out.insert(out.end(), item.begin(), item.end());
            }
        }
    }
    PutLE32(out, tx.locktime);
    return out;
}

bool ParseTransaction(const std::vector<uint8_t>& raw, Transaction& tx, std::string& err) {
    Reader r(raw);
    uint32_t ver = 0;
    if (!r.U32(ver)) {
        err = "Transaction is truncated (version).";
        return false;
    }
    tx = Transaction();
    tx.version = (int32_t)ver;
    uint64_t vinCount = 0;
    if (!r.CompactSize(vinCount) || vinCount > 100000) {
        err = "Transaction input count is invalid.";
        return false;
    }
    bool segwit = false;
    if (vinCount == 0) {
        uint8_t flag = 0;
        if (!r.U8(flag) || flag != 1) {
            err = "Unsupported transaction marker/flag.";
            return false;
        }
        segwit = true;
        if (!r.CompactSize(vinCount) || vinCount == 0 || vinCount > 100000) {
            err = "Transaction input count is invalid.";
            return false;
        }
    }
    tx.vin.resize((size_t)vinCount);
    for (auto& in : tx.vin) {
        if (!r.Need(32)) {
            err = "Transaction is truncated (prevout).";
            return false;
        }
        std::memcpy(in.prevTxid.data(), raw.data() + r.pos, 32);
        r.pos += 32;
        if (!r.U32(in.vout)) {
            err = "Transaction is truncated (vout).";
            return false;
        }
        uint64_t sl = 0;
        if (!r.CompactSize(sl) || sl > raw.size() - r.pos) {
            err = "Transaction scriptSig is invalid.";
            return false;
        }
        if (!r.Bytes((size_t)sl, in.scriptSig)) {
            err = "Transaction is truncated (scriptSig).";
            return false;
        }
        if (!r.U32(in.sequence)) {
            err = "Transaction is truncated (sequence).";
            return false;
        }
    }
    uint64_t voutCount = 0;
    if (!r.CompactSize(voutCount) || voutCount > 100000) {
        err = "Transaction output count is invalid.";
        return false;
    }
    tx.vout.resize((size_t)voutCount);
    for (auto& o : tx.vout) {
        uint64_t val = 0;
        if (!r.U64(val)) {
            err = "Transaction is truncated (output value).";
            return false;
        }
        o.value = (int64_t)val;
        uint64_t sl = 0;
        if (!r.CompactSize(sl) || sl > raw.size() - r.pos) {
            err = "Transaction output script is invalid.";
            return false;
        }
        if (!r.Bytes((size_t)sl, o.scriptPubKey)) {
            err = "Transaction is truncated (output script).";
            return false;
        }
    }
    if (segwit) {
        for (auto& in : tx.vin) {
            uint64_t items = 0;
            if (!r.CompactSize(items) || items > 10000) {
                err = "Transaction witness is invalid.";
                return false;
            }
            in.witness.resize((size_t)items);
            for (auto& item : in.witness) {
                uint64_t len = 0;
                if (!r.CompactSize(len) || len > raw.size() - r.pos) {
                    err = "Transaction witness item is invalid.";
                    return false;
                }
                if (!r.Bytes((size_t)len, item)) {
                    err = "Transaction is truncated (witness).";
                    return false;
                }
            }
        }
    }
    if (!r.U32(tx.locktime)) {
        err = "Transaction is truncated (locktime).";
        return false;
    }
    if (r.pos != raw.size()) {
        err = "Transaction has trailing bytes.";
        return false;
    }
    return true;
}

std::string ComputeTxidHex(const Transaction& tx) {
    auto raw = SerializeTransaction(tx, false);
    auto hash = crypto::Sha256::DoubleHash(raw);
    std::reverse(hash.begin(), hash.end());
    return util::HexEncode(hash.data(), hash.size());
}

std::string ReverseHex(std::string hex) {
    if (hex.size() % 2) return hex;
    std::string out;
    out.reserve(hex.size());
    for (size_t i = hex.size(); i >= 2; i -= 2) out += hex.substr(i - 2, 2);
    return out;
}

bool ComputeTaprootKeyPathSighash(const Transaction& tx, const std::vector<PrevOut>& prevouts, size_t inputIndex,
                                  uint8_t hashType, std::array<uint8_t, 32>& outSighash, std::string& err) {
    if (prevouts.size() != tx.vin.size()) {
        err = "Prevout count does not match input count.";
        return false;
    }
    if (inputIndex >= tx.vin.size()) {
        err = "Input index out of range.";
        return false;
    }
    uint8_t base = hashType & 0x03;
    bool anyoneCanPay = (hashType & 0x80) != 0;
    bool hasAnnexEtc = (hashType & 0x7c) != 0;  // only 0x00-0x03 and 0x81-0x83 are defined
    if (hasAnnexEtc || (base == 0 && anyoneCanPay)) {
        err = "Unsupported taproot signature hash type.";
        return false;
    }
    bool isNone = base == 0x02;
    bool isSingle = base == 0x03;

    auto hashPrevouts = [&]() {
        std::vector<uint8_t> buf;
        buf.reserve(tx.vin.size() * 36);
        for (const auto& in : tx.vin) {
            buf.insert(buf.end(), in.prevTxid.begin(), in.prevTxid.end());
            PutLE32(buf, in.vout);
        }
        return Sha256dVec(buf);
    };
    auto hashAmounts = [&]() {
        std::vector<uint8_t> buf;
        buf.reserve(prevouts.size() * 8);
        for (const auto& p : prevouts) PutLE64(buf, (uint64_t)p.amount);
        return Sha256dVec(buf);
    };
    auto hashScriptPubKeys = [&]() {
        std::vector<uint8_t> buf;
        for (const auto& p : prevouts) {
            PutCompactSize(buf, p.scriptPubKey.size());
            buf.insert(buf.end(), p.scriptPubKey.begin(), p.scriptPubKey.end());
        }
        return Sha256dVec(buf);
    };
    auto hashSequences = [&]() {
        std::vector<uint8_t> buf;
        buf.reserve(tx.vin.size() * 4);
        for (const auto& in : tx.vin) PutLE32(buf, in.sequence);
        return Sha256dVec(buf);
    };
    auto hashOutputs = [&]() {
        std::vector<uint8_t> buf;
        for (const auto& o : tx.vout) {
            auto ser = SerializeOutput(o);
            buf.insert(buf.end(), ser.begin(), ser.end());
        }
        return Sha256dVec(buf);
    };

    std::vector<uint8_t> msg;
    msg.reserve(512);
    msg.push_back(0x00);  // epoch / ext_flag=0 (BIP341)
    msg.push_back(hashType);
    PutLE32(msg, (uint32_t)tx.version);
    PutLE32(msg, tx.locktime);
    if (!anyoneCanPay) {
        auto hp = hashPrevouts();
        auto ha = hashAmounts();
        auto hs = hashScriptPubKeys();
        auto hq = hashSequences();
        msg.insert(msg.end(), hp.begin(), hp.end());
        msg.insert(msg.end(), ha.begin(), ha.end());
        msg.insert(msg.end(), hs.begin(), hs.end());
        msg.insert(msg.end(), hq.begin(), hq.end());
    }
    if (!isNone && !isSingle) {
        auto ho = hashOutputs();
        msg.insert(msg.end(), ho.begin(), ho.end());
    }
    msg.push_back(0x00);  // spend_type: ext_flag=0, annex_present=0
    if (anyoneCanPay) {
        const auto& in = tx.vin[inputIndex];
        const auto& p = prevouts[inputIndex];
        msg.insert(msg.end(), in.prevTxid.begin(), in.prevTxid.end());
        PutLE32(msg, in.vout);
        PutLE64(msg, (uint64_t)p.amount);
        PutCompactSize(msg, p.scriptPubKey.size());
        msg.insert(msg.end(), p.scriptPubKey.begin(), p.scriptPubKey.end());
        PutLE32(msg, in.sequence);
    } else {
        PutLE32(msg, (uint32_t)inputIndex);
    }
    if (isSingle) {
        if (inputIndex >= tx.vout.size()) {
            err = "SIGHASH_SINGLE requires an output at the input index.";
            return false;
        }
        std::vector<uint8_t> buf = SerializeOutput(tx.vout[inputIndex]);
        auto h = Sha256dVec(buf);
        msg.insert(msg.end(), h.begin(), h.end());
    }
    // Hash_tag("TapSighash", msg) where msg starts with the epoch byte 0x00.
    outSighash = crypto::TaggedHash("TapSighash", msg);
    return true;
}

// ---------------------------------------------------------------------------
// Sweep fee estimation and signing
// ---------------------------------------------------------------------------
size_t EstimateSweepVsize(size_t inputCount, size_t destinationScriptLen) {
    // One P2TR key-path input: 36 outpoint + 1 scriptSig len + 4 sequence = 41 base bytes;
    // witness: 1 stack count + 1 sig len + 64 sig = 66 bytes (+2 marker/flag once).
    size_t base = 4 + CompactSizeLen(inputCount) + 41 * inputCount + 1 + (8 + 1 + destinationScriptLen) + 4;
    size_t witness = 2 + 66 * inputCount;
    size_t weight = base * 4 + witness;
    return (weight + 3) / 4;
}

int64_t ComputeSweepFee(double feeRateSatVb, size_t inputCount, size_t destinationScriptLen) {
    if (!(feeRateSatVb > 0.0)) return 0;
    double raw = (double)EstimateSweepVsize(inputCount, destinationScriptLen) * feeRateSatVb;
    return (int64_t)std::ceil(raw - 1e-9);
}

bool BuildAndSignSweepTx(const std::string& privateKeyHex, const std::string& sourceAddress, TaprootMode mode,
                         const std::vector<Utxo>& utxos, const DecodedAddress& destination, double feeRateSatVb,
                         SweepTx& out, std::string& err) {
    if (!destination.ok) {
        err = "Destination address is not valid.";
        return false;
    }
    if (utxos.empty()) {
        err = "No UTXOs available to sweep.";
        return false;
    }
    if (!(feeRateSatVb > 0.0) || feeRateSatVb > 100000.0) {
        err = "Invalid fee rate.";
        return false;
    }
    std::array<uint8_t, 32> seckey{};
    if (!crypto::ParsePrivateKey(privateKeyHex, seckey, err)) return false;
    crypto::TaprootInfo info;
    if (!crypto::DeriveTaprootInfo(seckey, info, err)) {
        util::SecureZero(seckey.data(), seckey.size());
        return false;
    }
    Network network = destination.network;
    const bool bip86Tweak = mode == TaprootMode::Bip86;
    // Spent output key: P for direct outputs, Q = P + H_TapTweak(P)G for BIP86 outputs.
    const std::array<uint8_t, 32>& outputX = bip86Tweak ? info.outputX : info.internalX;
    std::vector<uint8_t> prog(outputX.begin(), outputX.end());
    std::string derived = crypto::bech32::EncodeSegwit(GetNetworkInfo(network).hrp, 1, prog);
    if (!util::IEquals(derived, util::Trim(sourceAddress))) {
        util::SecureZero(seckey.data(), seckey.size());
        err = std::string("The private key does not control the source address for the ") +
              (bip86Tweak ? "BIP86" : "direct P2TR") + " derivation rule.";
        return false;
    }

    Transaction tx;
    tx.version = 2;
    tx.locktime = 0;
    std::vector<PrevOut> prevouts;
    int64_t total = 0;
    for (const auto& u : utxos) {
        if (u.txid.size() != 64 || !util::IsHex(u.txid) || u.value <= 0) {
            util::SecureZero(seckey.data(), seckey.size());
            err = "Invalid UTXO in sweep list.";
            return false;
        }
        if (total > 2100000000000000LL - u.value) {
            util::SecureZero(seckey.data(), seckey.size());
            err = "UTXO total overflows the money range.";
            return false;
        }
        total += u.value;
        TxIn in;
        std::vector<uint8_t> display;
        util::HexDecode(u.txid, display);
        std::reverse(display.begin(), display.end());
        std::memcpy(in.prevTxid.data(), display.data(), 32);
        in.vout = u.vout;
        in.sequence = 0xfffffffd;  // opt-in RBF
        tx.vin.push_back(in);
        PrevOut p;
        p.amount = u.value;
        p.scriptPubKey = {0x51, 0x20};
        p.scriptPubKey.insert(p.scriptPubKey.end(), prog.begin(), prog.end());
        prevouts.push_back(p);
    }
    int64_t fee = ComputeSweepFee(feeRateSatVb, tx.vin.size(), destination.scriptPubKey.size());
    if (fee <= 0) {
        util::SecureZero(seckey.data(), seckey.size());
        err = "Calculated fee is invalid.";
        return false;
    }
    int64_t outputValue = total - fee;
    if (outputValue < kMinSweepOutputSats) {
        util::SecureZero(seckey.data(), seckey.size());
        err = "Balance cannot cover the network fee plus the minimum output.";
        return false;
    }
    TxOut outTx;
    outTx.value = outputValue;
    outTx.scriptPubKey = destination.scriptPubKey;
    tx.vout.push_back(outTx);

    for (size_t i = 0; i < tx.vin.size(); ++i) {
        std::array<uint8_t, 32> sighash{};
        if (!ComputeTaprootKeyPathSighash(tx, prevouts, i, 0x00, sighash, err)) {
            util::SecureZero(seckey.data(), seckey.size());
            return false;
        }
        std::array<uint8_t, 64> sig{};
        if (!crypto::SignTaprootSighash(seckey, sighash, bip86Tweak, sig, err)) {
            util::SecureZero(seckey.data(), seckey.size());
            return false;
        }
        tx.vin[i].witness = {std::vector<uint8_t>(sig.begin(), sig.end())};
        util::SecureZero(sig.data(), sig.size());
        util::SecureZero(sighash.data(), sighash.size());
    }
    util::SecureZero(seckey.data(), seckey.size());

    auto rawWithWitness = SerializeTransaction(tx, true);
    auto rawBase = SerializeTransaction(tx, false);
    size_t weight = rawBase.size() * 3 + rawWithWitness.size();
    size_t vsize = (weight + 3) / 4;
    size_t expectedVsize = EstimateSweepVsize(tx.vin.size(), destination.scriptPubKey.size());
    if (vsize != expectedVsize) {
        err = "Internal fee estimation mismatch.";
        return false;
    }
    out.rawHex = util::HexEncode(rawWithWitness);
    out.txid = ComputeTxidHex(tx);
    out.inputTotal = total;
    out.fee = fee;
    out.outputValue = outputValue;
    out.vsize = vsize;
    out.inputCount = tx.vin.size();
    out.feeRateSatVb = feeRateSatVb;
    return true;
}

}  // namespace bitcoin
