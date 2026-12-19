#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace crypto {

class Sha256 {
public:
    Sha256();
    void Update(const uint8_t* data, size_t len);
    void Update(const std::vector<uint8_t>& data) { Update(data.data(), data.size()); }
    void Update(const std::array<uint8_t, 32>& data) { Update(data.data(), data.size()); }
    void Update(const std::string& data) { Update((const uint8_t*)data.data(), data.size()); }
    std::array<uint8_t, 32> Final();
    static std::array<uint8_t, 32> Hash(const uint8_t* data, size_t len);
    static std::array<uint8_t, 32> Hash(const std::vector<uint8_t>& data) { return Hash(data.data(), data.size()); }
    static std::array<uint8_t, 32> Hash(const std::string& data) { return Hash((const uint8_t*)data.data(), data.size()); }
    static std::array<uint8_t, 32> DoubleHash(const uint8_t* data, size_t len);
    static std::array<uint8_t, 32> DoubleHash(const std::vector<uint8_t>& data) { return DoubleHash(data.data(), data.size()); }

private:
    void Transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bitCount_;
    uint8_t buffer_[64];
    size_t bufferLen_;
};

// BIP340-style tagged hash: SHA256(SHA256(tag) || SHA256(tag) || msg).
std::array<uint8_t, 32> TaggedHash(const std::string& tag, const uint8_t* msg, size_t len);
std::array<uint8_t, 32> TaggedHash(const std::string& tag, const std::vector<uint8_t>& msg);
std::array<uint8_t, 32> TaggedHash(const std::string& tag, const std::array<uint8_t, 32>& msg);

bool RandomBytes(uint8_t* out, size_t len);

// Private key helpers. Accepts 64 hex chars with an optional 0x prefix.
bool NormalizePrivateKeyHex(const std::string& input, std::string& outHex, std::string& err);
bool ParsePrivateKey(const std::string& input, std::array<uint8_t, 32>& outKey, std::string& err);

struct TaprootInfo {
    std::array<uint8_t, 32> internalX{};
    std::array<uint8_t, 32> tweak{};
    std::array<uint8_t, 32> outputX{};
};

// Derives the x-only public key P and the BIP86 tweaked output key Q = P + H_TapTweak(P)G.
bool DeriveTaprootInfo(const std::array<uint8_t, 32>& seckey, TaprootInfo& out, std::string& err);

// Applies the BIP341 taproot tweak to an x-only internal key.
bool TweakXOnlyPubkey(const std::array<uint8_t, 32>& internalX, std::array<uint8_t, 32>& outputX, std::string& err);

// True when x is a valid x coordinate of a point on secp256k1.
bool IsValidXOnlyPubkey(const std::array<uint8_t, 32>& x);

// BIP340 Schnorr signature over a taproot key-path sighash.
// bip86Tweak = true  -> sign with the BIP86-tweaked key (tr-style output key Q).
// bip86Tweak = false -> sign with the raw x-only key (direct/untweaked rawtr-style output key P).
bool SignTaprootSighash(const std::array<uint8_t, 32>& seckey, const std::array<uint8_t, 32>& sighash,
                        bool bip86Tweak, std::array<uint8_t, 64>& outSig, std::string& err);

// BIP340 verification against an x-only public key (used by tests).
bool VerifySchnorr(const std::array<uint8_t, 32>& msg, const std::array<uint8_t, 32>& pubX,
                   const std::array<uint8_t, 64>& sig);

// BIP340 signing against a raw secret key (used to check official BIP340 vectors in tests).
bool SignBip340Raw(const std::array<uint8_t, 32>& seckey, const std::array<uint8_t, 32>& msg,
                   const std::array<uint8_t, 32>& aux, std::array<uint8_t, 64>& outSig,
                   std::array<uint8_t, 32>& outPubX, bool& ok);

namespace bech32 {
std::string EncodeSegwit(const std::string& hrp, int witver, const std::vector<uint8_t>& program);
bool DecodeSegwit(const std::string& address, std::string& hrp, int& witver, std::vector<uint8_t>& program,
                  bool& isBech32m, std::string& err);
}  // namespace bech32

bool Base58CheckDecode(const std::string& text, std::vector<uint8_t>& payload, std::string& err);
std::string Base58CheckEncode(const std::vector<uint8_t>& payload);

}  // namespace crypto
