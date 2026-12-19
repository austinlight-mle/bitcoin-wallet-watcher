#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include "crypto.h"

#include "util.h"
#include "secp256k1.h"
#include "secp256k1_extrakeys.h"
#include "secp256k1_schnorrsig.h"

#include <cstring>
#include <mutex>

namespace crypto {

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4)
// ---------------------------------------------------------------------------
namespace {
const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t RotR(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
inline uint32_t ReadBE32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
inline void WriteBE32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
}  // namespace

Sha256::Sha256() : bitCount_(0), bufferLen_(0) {
    state_[0] = 0x6a09e667;
    state_[1] = 0xbb67ae85;
    state_[2] = 0x3c6ef372;
    state_[3] = 0xa54ff53a;
    state_[4] = 0x510e527f;
    state_[5] = 0x9b05688c;
    state_[6] = 0x1f83d9ab;
    state_[7] = 0x5be0cd19;
}

void Sha256::Transform(const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = ReadBE32(block + i * 4);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = RotR(w[i - 15], 7) ^ RotR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = RotR(w[i - 2], 17) ^ RotR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = RotR(e, 6) ^ RotR(e, 11) ^ RotR(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = RotR(a, 2) ^ RotR(a, 13) ^ RotR(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::Update(const uint8_t* data, size_t len) {
    if (!len) return;
    bitCount_ += (uint64_t)len * 8;
    size_t offset = 0;
    if (bufferLen_) {
        size_t need = 64 - bufferLen_;
        size_t take = len < need ? len : need;
        std::memcpy(buffer_ + bufferLen_, data, take);
        bufferLen_ += take;
        offset += take;
        if (bufferLen_ == 64) {
            Transform(buffer_);
            bufferLen_ = 0;
        }
    }
    while (offset + 64 <= len) {
        Transform(data + offset);
        offset += 64;
    }
    if (offset < len) {
        bufferLen_ = len - offset;
        std::memcpy(buffer_, data + offset, bufferLen_);
    }
}

std::array<uint8_t, 32> Sha256::Final() {
    uint64_t bits = bitCount_;
    uint8_t pad[64] = {0};
    pad[0] = 0x80;
    size_t padLen = (bufferLen_ < 56) ? (56 - bufferLen_) : (120 - bufferLen_);
    uint8_t lenBytes[8];
    for (int i = 0; i < 8; ++i) lenBytes[i] = (uint8_t)(bits >> (56 - i * 8));
    // Update() mutates bitCount_; we already captured bits, so that is harmless.
    Update(pad, padLen);
    Update(lenBytes, 8);
    std::array<uint8_t, 32> out;
    for (int i = 0; i < 8; ++i) WriteBE32(out.data() + i * 4, state_[i]);
    return out;
}

std::array<uint8_t, 32> Sha256::Hash(const uint8_t* data, size_t len) {
    Sha256 h;
    h.Update(data, len);
    return h.Final();
}

std::array<uint8_t, 32> Sha256::DoubleHash(const uint8_t* data, size_t len) {
    auto first = Hash(data, len);
    return Hash(first.data(), first.size());
}

std::array<uint8_t, 32> TaggedHash(const std::string& tag, const uint8_t* msg, size_t len) {
    auto tagHash = Sha256::Hash(tag);
    Sha256 h;
    h.Update(tagHash);
    h.Update(tagHash);
    h.Update(msg, len);
    return h.Final();
}

std::array<uint8_t, 32> TaggedHash(const std::string& tag, const std::vector<uint8_t>& msg) {
    return TaggedHash(tag, msg.data(), msg.size());
}

std::array<uint8_t, 32> TaggedHash(const std::string& tag, const std::array<uint8_t, 32>& msg) {
    return TaggedHash(tag, msg.data(), msg.size());
}

bool RandomBytes(uint8_t* out, size_t len) {
    if (!len) return true;
    NTSTATUS st = BCryptGenRandom(nullptr, out, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return st == 0;
}

// ---------------------------------------------------------------------------
// secp256k1 context
// ---------------------------------------------------------------------------
namespace {
struct SecpHolder {
    secp256k1_context* ctx = nullptr;
    SecpHolder() {
        ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
        uint8_t seed[32];
        if (ctx && RandomBytes(seed, sizeof(seed))) {
            secp256k1_context_randomize(ctx, seed);
        }
        util::SecureZero(seed, sizeof(seed));
    }
    ~SecpHolder() {
        if (ctx) secp256k1_context_destroy(ctx);
    }
};

secp256k1_context* Ctx() {
    static SecpHolder holder;
    return holder.ctx;
}

// Q = P + tweak*G; libsecp256k1 returns a full pubkey, which we convert back to x-only.
bool TweakOutputKey(const secp256k1_xonly_pubkey& internal, const uint8_t tweak[32], secp256k1_xonly_pubkey& out) {
    secp256k1_pubkey full;
    if (!secp256k1_xonly_pubkey_tweak_add(Ctx(), &full, &internal, tweak)) return false;
    int parity = 0;
    return secp256k1_xonly_pubkey_from_pubkey(Ctx(), &out, &parity, &full) == 1;
}
}  // namespace

bool NormalizePrivateKeyHex(const std::string& input, std::string& outHex, std::string& err) {
    std::string s = util::Trim(input);
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    if (s.size() != 64 || !util::IsHex(s)) {
        err = "Private key must be 32 bytes of hex (64 characters, optional 0x prefix).";
        return false;
    }
    std::vector<uint8_t> bytes;
    util::HexDecode(s, bytes);
    if (!secp256k1_ec_seckey_verify(Ctx(), bytes.data())) {
        err = "Private key is outside the valid secp256k1 range.";
        return false;
    }
    outHex = util::ToLower(s);
    util::SecureZero(bytes);
    return true;
}

bool ParsePrivateKey(const std::string& input, std::array<uint8_t, 32>& outKey, std::string& err) {
    std::string hex;
    if (!NormalizePrivateKeyHex(input, hex, err)) return false;
    std::vector<uint8_t> bytes;
    util::HexDecode(hex, bytes);
    std::memcpy(outKey.data(), bytes.data(), 32);
    util::SecureZero(bytes);
    util::SecureZero(hex);
    return true;
}

bool TweakXOnlyPubkey(const std::array<uint8_t, 32>& internalX, std::array<uint8_t, 32>& outputX, std::string& err) {
    secp256k1_xonly_pubkey internal;
    if (!secp256k1_xonly_pubkey_parse(Ctx(), &internal, internalX.data())) {
        err = "Public key is not a valid x-only secp256k1 point.";
        return false;
    }
    auto tweak = TaggedHash("TapTweak", internalX);
    secp256k1_xonly_pubkey output;
    if (!TweakOutputKey(internal, tweak.data(), output)) {
        err = "Taproot tweak produced an invalid output key.";
        return false;
    }
    if (!secp256k1_xonly_pubkey_serialize(Ctx(), outputX.data(), &output)) {
        err = "Failed to serialize taproot output key.";
        return false;
    }
    return true;
}

bool DeriveTaprootInfo(const std::array<uint8_t, 32>& seckey, TaprootInfo& out, std::string& err) {
    secp256k1_keypair keypair;
    if (!secp256k1_keypair_create(Ctx(), &keypair, seckey.data())) {
        err = "Invalid private key.";
        return false;
    }
    secp256k1_xonly_pubkey internal;
    if (!secp256k1_keypair_xonly_pub(Ctx(), &internal, nullptr, &keypair)) {
        err = "Failed to derive public key.";
        return false;
    }
    if (!secp256k1_xonly_pubkey_serialize(Ctx(), out.internalX.data(), &internal)) {
        err = "Failed to serialize public key.";
        return false;
    }
    out.tweak = TaggedHash("TapTweak", out.internalX);
    secp256k1_xonly_pubkey output;
    if (!TweakOutputKey(internal, out.tweak.data(), output)) {
        err = "Taproot tweak produced an invalid output key.";
        return false;
    }
    if (!secp256k1_xonly_pubkey_serialize(Ctx(), out.outputX.data(), &output)) {
        err = "Failed to serialize taproot output key.";
        return false;
    }
    // Also verify the secret key can actually be tweaked (key-path spending).
    secp256k1_keypair tweaked = keypair;
    if (!secp256k1_keypair_xonly_tweak_add(Ctx(), &tweaked, out.tweak.data())) {
        err = "Private key cannot be tweaked for taproot key-path spending.";
        return false;
    }
    util::SecureZero(&keypair, sizeof(keypair));
    util::SecureZero(&tweaked, sizeof(tweaked));
    return true;
}

bool IsValidXOnlyPubkey(const std::array<uint8_t, 32>& x) {
    secp256k1_xonly_pubkey pk;
    return secp256k1_xonly_pubkey_parse(Ctx(), &pk, x.data()) == 1;
}

bool SignTaprootSighash(const std::array<uint8_t, 32>& seckey, const std::array<uint8_t, 32>& sighash,
                        bool bip86Tweak, std::array<uint8_t, 64>& outSig, std::string& err) {
    secp256k1_keypair keypair;
    if (!secp256k1_keypair_create(Ctx(), &keypair, seckey.data())) {
        err = "Invalid private key.";
        return false;
    }
    if (bip86Tweak) {
        secp256k1_xonly_pubkey internal;
        if (!secp256k1_keypair_xonly_pub(Ctx(), &internal, nullptr, &keypair)) {
            util::SecureZero(&keypair, sizeof(keypair));
            err = "Failed to derive public key.";
            return false;
        }
        std::array<uint8_t, 32> internalX{}, tweak{};
        secp256k1_xonly_pubkey_serialize(Ctx(), internalX.data(), &internal);
        tweak = TaggedHash("TapTweak", internalX);
        if (!secp256k1_keypair_xonly_tweak_add(Ctx(), &keypair, tweak.data())) {
            util::SecureZero(&keypair, sizeof(keypair));
            err = "Unable to tweak private key for taproot.";
            return false;
        }
    }
    // secp256k1_keypair_create() stores the secret normalized for the even-Y x-only
    // public key, so without the BIP86 tweak this signs directly under P (rawtr-style).
    std::array<uint8_t, 32> aux{};
    if (!RandomBytes(aux.data(), aux.size())) {
        err = "Failed to obtain secure randomness for signing.";
        return false;
    }
    int ok = secp256k1_schnorrsig_sign32(Ctx(), outSig.data(), sighash.data(), &keypair, aux.data());
    util::SecureZero(&keypair, sizeof(keypair));
    util::SecureZero(aux.data(), aux.size());
    if (!ok) {
        err = "Schnorr signing failed.";
        return false;
    }
    return true;
}

bool VerifySchnorr(const std::array<uint8_t, 32>& msg, const std::array<uint8_t, 32>& pubX,
                   const std::array<uint8_t, 64>& sig) {
    secp256k1_xonly_pubkey pk;
    if (!secp256k1_xonly_pubkey_parse(Ctx(), &pk, pubX.data())) return false;
    return secp256k1_schnorrsig_verify(Ctx(), sig.data(), msg.data(), msg.size(), &pk) == 1;
}

bool SignBip340Raw(const std::array<uint8_t, 32>& seckey, const std::array<uint8_t, 32>& msg,
                   const std::array<uint8_t, 32>& aux, std::array<uint8_t, 64>& outSig,
                   std::array<uint8_t, 32>& outPubX, bool& ok) {
    secp256k1_keypair keypair;
    ok = false;
    if (!secp256k1_keypair_create(Ctx(), &keypair, seckey.data())) return false;
    secp256k1_xonly_pubkey xonly;
    if (!secp256k1_keypair_xonly_pub(Ctx(), &xonly, nullptr, &keypair)) return false;
    if (!secp256k1_xonly_pubkey_serialize(Ctx(), outPubX.data(), &xonly)) return false;
    ok = secp256k1_schnorrsig_sign32(Ctx(), outSig.data(), msg.data(), &keypair, aux.data()) == 1;
    util::SecureZero(&keypair, sizeof(keypair));
    return ok;
}

// ---------------------------------------------------------------------------
// Bech32 / Bech32m (BIP173 / BIP350)
// ---------------------------------------------------------------------------
namespace bech32 {
namespace {
const char* kCharset = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
const uint32_t kBech32Const = 1;
const uint32_t kBech32mConst = 0x2bc830a3;

uint32_t Polymod(const std::vector<uint8_t>& values) {
    static const uint32_t GEN[5] = {0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
    uint32_t chk = 1;
    for (uint8_t v : values) {
        uint32_t b = chk >> 25;
        chk = ((chk & 0x1ffffff) << 5) ^ v;
        for (int i = 0; i < 5; ++i)
            if ((b >> i) & 1) chk ^= GEN[i];
    }
    return chk;
}

std::vector<uint8_t> HrpExpand(const std::string& hrp) {
    std::vector<uint8_t> out;
    out.reserve(hrp.size() * 2 + 1);
    for (unsigned char c : hrp) out.push_back(c >> 5);
    out.push_back(0);
    for (unsigned char c : hrp) out.push_back(c & 31);
    return out;
}

bool ConvertBits(const std::vector<uint8_t>& in, int fromBits, int toBits, bool pad, std::vector<uint8_t>& out) {
    out.clear();
    int acc = 0, bits = 0;
    const int maxv = (1 << toBits) - 1;
    for (uint8_t value : in) {
        if ((value >> fromBits) != 0) return false;
        acc = (acc << fromBits) | value;
        bits += fromBits;
        while (bits >= toBits) {
            bits -= toBits;
            out.push_back((uint8_t)((acc >> bits) & maxv));
        }
    }
    if (pad) {
        if (bits) out.push_back((uint8_t)((acc << (toBits - bits)) & maxv));
    } else if (bits >= fromBits || ((acc << (toBits - bits)) & maxv) != 0) {
        return false;
    }
    return true;
}

int CharsetIndex(char c) {
    for (int i = 0; i < 32; ++i)
        if (kCharset[i] == c) return i;
    return -1;
}

std::string EncodeRaw(const std::string& hrp, const std::vector<uint8_t>& data, uint32_t constant) {
    std::vector<uint8_t> values = HrpExpand(hrp);
    values.insert(values.end(), data.begin(), data.end());
    values.insert(values.end(), 6, 0);
    uint32_t mod = Polymod(values) ^ constant;
    std::string out = hrp + "1";
    for (uint8_t d : data) out.push_back(kCharset[d]);
    for (int i = 0; i < 6; ++i) out.push_back(kCharset[(mod >> (5 * (5 - i))) & 31]);
    return out;
}
}  // namespace

std::string EncodeSegwit(const std::string& hrp, int witver, const std::vector<uint8_t>& program) {
    std::vector<uint8_t> conv;
    ConvertBits(program, 8, 5, true, conv);
    std::vector<uint8_t> data;
    data.reserve(conv.size() + 1);
    data.push_back((uint8_t)witver);
    data.insert(data.end(), conv.begin(), conv.end());
    return EncodeRaw(hrp, data, witver == 0 ? kBech32Const : kBech32mConst);
}

bool DecodeSegwit(const std::string& address, std::string& hrp, int& witver, std::vector<uint8_t>& program,
                  bool& isBech32m, std::string& err) {
    if (address.size() < 8 || address.size() > 90) {
        err = "Address length is invalid.";
        return false;
    }
    bool hasLower = false, hasUpper = false;
    for (unsigned char c : address) {
        if (c < 33 || c > 126) {
            err = "Address contains invalid characters.";
            return false;
        }
        if (c >= 'a' && c <= 'z') hasLower = true;
        if (c >= 'A' && c <= 'Z') hasUpper = true;
    }
    if (hasLower && hasUpper) {
        err = "Address mixes upper and lower case.";
        return false;
    }
    std::string lower = util::ToLower(address);
    size_t pos = lower.rfind('1');
    if (pos == std::string::npos || pos == 0 || pos + 7 > lower.size()) {
        err = "Address separator is invalid.";
        return false;
    }
    hrp = lower.substr(0, pos);
    std::vector<uint8_t> data;
    data.reserve(lower.size() - pos - 1);
    for (size_t i = pos + 1; i < lower.size(); ++i) {
        int v = CharsetIndex(lower[i]);
        if (v < 0) {
            err = "Address contains an invalid bech32 character.";
            return false;
        }
        data.push_back((uint8_t)v);
    }
    std::vector<uint8_t> check = HrpExpand(hrp);
    check.insert(check.end(), data.begin(), data.end());
    uint32_t mod = Polymod(check);
    if (mod == kBech32Const)
        isBech32m = false;
    else if (mod == kBech32mConst)
        isBech32m = true;
    else {
        err = "Address checksum is invalid.";
        return false;
    }
    data.resize(data.size() - 6);
    if (data.empty()) {
        err = "Address has no witness version.";
        return false;
    }
    witver = data[0];
    if (witver > 16) {
        err = "Address has an invalid witness version.";
        return false;
    }
    std::vector<uint8_t> prog5(data.begin() + 1, data.end());
    if (!ConvertBits(prog5, 5, 8, false, program)) {
        err = "Address program has invalid padding.";
        return false;
    }
    if (program.size() < 2 || program.size() > 40) {
        err = "Address program length is invalid.";
        return false;
    }
    return true;
}

}  // namespace bech32

// ---------------------------------------------------------------------------
// Base58Check
// ---------------------------------------------------------------------------
bool Base58CheckDecode(const std::string& text, std::vector<uint8_t>& payload, std::string& err) {
    static const char* alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    std::vector<uint8_t> bytes;  // little-endian base256 accumulator
    size_t zeros = 0;
    while (zeros < text.size() && text[zeros] == '1') ++zeros;
    for (size_t i = zeros; i < text.size(); ++i) {
        const char* p = std::strchr(alphabet, text[i]);
        if (!p || !text[i]) {
            err = "Address contains an invalid base58 character.";
            return false;
        }
        int carry = (int)(p - alphabet);
        for (uint8_t& b : bytes) {
            carry += (int)b * 58;
            b = (uint8_t)(carry & 0xFF);
            carry >>= 8;
        }
        while (carry) {
            bytes.push_back((uint8_t)(carry & 0xFF));
            carry >>= 8;
        }
    }
    std::vector<uint8_t> full(zeros, 0);
    for (auto it = bytes.rbegin(); it != bytes.rend(); ++it) full.push_back(*it);
    if (full.size() < 5) {
        err = "Address is too short.";
        return false;
    }
    auto checksum = Sha256::DoubleHash(full.data(), full.size() - 4);
    if (std::memcmp(checksum.data(), full.data() + full.size() - 4, 4) != 0) {
        err = "Address checksum is invalid.";
        return false;
    }
    payload.assign(full.begin(), full.end() - 4);
    return true;
}

std::string Base58CheckEncode(const std::vector<uint8_t>& payload) {
    static const char* alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    auto checksum = Sha256::DoubleHash(payload.data(), payload.size());
    std::vector<uint8_t> data = payload;
    data.insert(data.end(), checksum.begin(), checksum.begin() + 4);
    std::vector<uint8_t> digits;  // base58 digits, little-endian
    for (uint8_t b : data) {
        int carry = b;
        for (uint8_t& d : digits) {
            carry += d << 8;
            d = (uint8_t)(carry % 58);
            carry /= 58;
        }
        while (carry) {
            digits.push_back((uint8_t)(carry % 58));
            carry /= 58;
        }
    }
    size_t zeros = 0;
    while (zeros < data.size() && data[zeros] == 0) ++zeros;
    std::string out(zeros, '1');
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) out.push_back(alphabet[*it]);
    return out;
}

}  // namespace crypto
