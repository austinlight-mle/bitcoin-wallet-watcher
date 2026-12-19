// Core unit/integration tests for Bitcoin Wallet Watcher.
// Build: see build.ps1 (target "tests"). Run: build\test_core.exe [--live]

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "api.h"
#include "bitcoin.h"
#include "config.h"
#include "crypto.h"
#include "import.h"
#include "spreadsheet.h"
#include "util.h"
#include "watcher.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

using nlohmann::json;

static int g_checks = 0;
static int g_failures = 0;
static std::string g_section;

static void Section(const std::string& name) {
    g_section = name;
    std::cout << "\n[" << name << "]\n";
}

static void Check(bool cond, const std::string& what, const char* file, int line) {
    ++g_checks;
    if (cond) {
        // Keep output concise: only print failures.
    } else {
        ++g_failures;
        std::cout << "  FAIL: " << what << " (" << file << ":" << line << ")\n";
    }
}

#define CHECK(cond) Check((cond), #cond, __FILE__, __LINE__)
#define CHECK_MSG(cond, msg) Check((cond), (msg), __FILE__, __LINE__)

template <typename A, typename B>
static void CheckEqImpl(const A& a, const B& b, const std::string& what, const char* file, int line) {
    ++g_checks;
    if (!(a == b)) {
        ++g_failures;
        std::cout << "  FAIL: " << what << " (" << file << ":" << line << ")\n";
    }
}
#define CHECK_EQ(a, b) CheckEqImpl((a), (b), std::string(#a) + " == " + #b, __FILE__, __LINE__)

static std::wstring RootDir() {
    static std::wstring root;
    if (root.empty()) {
        std::wstring exe = util::ExecutableDirectory();  // ...\build
        root = util::ParentPath(exe);
        if (!std::filesystem::exists(std::filesystem::path(root) / L"tests" / L"fixtures")) {
            root = util::CurrentDirectory();
        }
    }
    return root;
}

static std::wstring Fixture(const wchar_t* rel) { return util::JoinPath(RootDir(), std::wstring(L"tests\\") + rel); }

static std::string ReadTextFile(const std::wstring& path) {
    std::string s, err;
    util::ReadFileText(path, s, err);
    return s;
}

static std::array<uint8_t, 32> Arr32FromHex(const std::string& hex) {
    std::vector<uint8_t> v;
    util::HexDecode(hex, v);
    std::array<uint8_t, 32> out{};
    if (v.size() == 32) std::memcpy(out.data(), v.data(), 32);
    return out;
}

// ---------------------------------------------------------------------------
static void TestUtil() {
    Section("util");
    CHECK_EQ(util::FormatBtc(0), "0");
    CHECK_EQ(util::FormatBtc(1), "0.00000001");
    CHECK_EQ(util::FormatBtc(100000000), "1");
    CHECK_EQ(util::FormatBtc(123456789), "1.23456789");
    CHECK_EQ(util::FormatBtc(2100000000000000LL), "21000000");
    CHECK_EQ(util::FormatBtc(-150000000), "-1.5");
    CHECK_EQ(util::FormatBtc(100000), "0.001");
    CHECK_EQ(util::FormatBtc(110000), "0.0011");
    CHECK_EQ(util::FormatBtc(10000), "0.0001");
    CHECK_EQ(util::FormatBtc(5000), "0.00005");
    CHECK_EQ(util::FormatBtc(500000000), "5");
    CHECK_EQ(util::FormatBtcGrouped(123456789012LL), "1,234.56789012");
    CHECK_EQ(util::FormatBtcGrouped(100000000000LL), "1,000");
    CHECK_EQ(util::FormatBtcGrouped(100000), "0.001");
    CHECK_EQ(util::FormatBtcGrouped(0), "0");
    CHECK_EQ(util::FormatDecimal(1.5, 3), "1.5");
    CHECK_EQ(util::FormatDecimal(2.0, 3), "2");
    CHECK_EQ(util::FormatDecimal(0.539, 3), "0.539");
    CHECK_EQ(util::FormatDecimal(1.003, 3), "1.003");
    CHECK_EQ(util::FormatDecimal(0.20, 2), "0.2");
    CHECK_EQ(util::FormatDecimal(0.25, 2), "0.25");
    CHECK_EQ(util::FormatDecimal(-0.0, 2), "0");
    int64_t sats = 0;
    std::string err;
    CHECK(util::ParseBtcToSats("0.0001", sats, err) && sats == 10000);
    CHECK(util::ParseBtcToSats(" 1.23456789 ", sats, err) && sats == 123456789);
    CHECK(util::ParseBtcToSats("21000000", sats, err) && sats == 2100000000000000LL);
    CHECK(util::ParseBtcToSats(".5", sats, err) && sats == 50000000);
    CHECK(util::ParseBtcToSats("1,000.5", sats, err) && sats == 100050000000LL);
    CHECK(!util::ParseBtcToSats("0.000000001", sats, err));  // 9 decimals
    CHECK(!util::ParseBtcToSats("-1", sats, err));
    CHECK(!util::ParseBtcToSats("abc", sats, err));
    CHECK(!util::ParseBtcToSats("", sats, err));
    CHECK(!util::ParseBtcToSats("21000001", sats, err));
    CHECK(!util::ParseBtcToSats("1.2.3", sats, err));

    std::vector<uint8_t> data = {0, 1, 2, 253, 254, 255, 'a', 'b'};
    std::string b64 = util::Base64Encode(data);
    std::vector<uint8_t> back;
    CHECK(util::Base64Decode(b64, back) && back == data);
    for (size_t n = 0; n < 8; ++n) {
        std::vector<uint8_t> d(data.begin(), data.begin() + n);
        CHECK(util::Base64Decode(util::Base64Encode(d), back) && back == d);
    }
    CHECK_EQ(util::Shorten("abcdefghijklmnopqrstuvwxyz", 4, 4), std::string("abcd\xE2\x80\xA6") + "wxyz");
    CHECK_EQ(util::ToLower("AbCd"), "abcd");
    CHECK(util::IsHex("00ffAB"));
    CHECK(!util::IsHex("0g"));
}

static void TestSha256() {
    Section("sha256");
    auto h1 = crypto::Sha256::Hash(std::string(""));
    CHECK_EQ(util::HexEncode(h1.data(), h1.size()),
             "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    auto h2 = crypto::Sha256::Hash(std::string("abc"));
    CHECK_EQ(util::HexEncode(h2.data(), h2.size()),
             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    auto h3 = crypto::Sha256::Hash(std::string("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"));
    CHECK_EQ(util::HexEncode(h3.data(), h3.size()),
             "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // Streaming across odd chunk boundaries must match one-shot hashing.
    std::string longMsg(1000, 'x');
    crypto::Sha256 st;
    for (size_t i = 0; i < longMsg.size(); i += 7) st.Update((const uint8_t*)longMsg.data() + i, std::min<size_t>(7, longMsg.size() - i));
    auto hs = st.Final();
    auto ho = crypto::Sha256::Hash(longMsg);
    CHECK(hs == ho);
}

static void TestBip340() {
    Section("BIP340 official vectors");
    spreadsheet::Table table;
    std::string err;
    CHECK(spreadsheet::ParseCsv(ReadTextFile(Fixture(L"vectors\\bip340_vectors.csv")), table, err));
    CHECK_EQ(table.rows.size(), (size_t)19);
    int verifyCount = 0, signCount = 0;
    for (const auto& row : table.rows) {
        if (row.size() < 7) continue;
        std::string sk = util::Trim(row[1]), pk = util::Trim(row[2]), aux = util::Trim(row[3]), msg = util::Trim(row[4]),
                    sig = util::Trim(row[5]), expected = util::Trim(row[6]);
        bool want = expected == "TRUE";
        if (pk.size() == 64 && util::IsHex(pk) && msg.size() == 64 && util::IsHex(msg) && sig.size() == 128 &&
            util::IsHex(sig)) {
            std::array<uint8_t, 64> s{};
            std::vector<uint8_t> sigBytes;
            util::HexDecode(sig, sigBytes);
            std::memcpy(s.data(), sigBytes.data(), 64);
            bool got = crypto::VerifySchnorr(Arr32FromHex(msg), Arr32FromHex(pk), s);
            CHECK_MSG(got == want, "verify vector " + row[0]);
            ++verifyCount;
        }
        if (sk.size() == 64 && util::IsHex(sk) && aux.size() == 64 && util::IsHex(aux) && msg.size() == 64 &&
            util::IsHex(msg) && pk.size() == 64 && sig.size() == 128) {
            std::array<uint8_t, 64> outSig{};
            std::array<uint8_t, 32> outPub{};
            bool ok = false;
            crypto::SignBip340Raw(Arr32FromHex(sk), Arr32FromHex(msg), Arr32FromHex(aux), outSig, outPub, ok);
            if (ok && util::HexEncode(outPub.data(), 32) == util::ToLower(pk)) {
                CHECK_MSG(util::HexEncode(outSig.data(), 64) == util::ToLower(sig), "sign vector " + row[0]);
                ++signCount;
            }
        }
    }
    std::cout << "  verified " << verifyCount << " signatures, matched " << signCount << " signing vectors\n";
    CHECK(verifyCount >= 15);
    CHECK(signCount >= 4);
}

static void TestBip86AndAddresses() {
    Section("BIP86 & address encoding");
    std::string err;
    json vec = json::parse(ReadTextFile(Fixture(L"fixtures\\bip86_vector.json")));
    auto internal = Arr32FromHex(vec["internal_key"].get<std::string>());
    std::array<uint8_t, 32> output{};
    CHECK(crypto::TweakXOnlyPubkey(internal, output, err));
    CHECK_EQ(util::HexEncode(output.data(), 32), vec["output_key"].get<std::string>());
    std::vector<uint8_t> prog(output.begin(), output.end());
    CHECK_EQ(crypto::bech32::EncodeSegwit("bc", 1, prog), vec["address"].get<std::string>());

    std::string hrp;
    int witver = -1;
    std::vector<uint8_t> decoded;
    bool isM = false;
    CHECK(crypto::bech32::DecodeSegwit(vec["address"].get<std::string>(), hrp, witver, decoded, isM, err));
    CHECK_EQ(hrp, "bc");
    CHECK_EQ(witver, 1);
    CHECK(isM);
    CHECK(decoded == prog);

    // Mixed case is invalid.
    std::string mixed = vec["address"].get<std::string>();
    mixed[5] = (char)toupper((unsigned char)mixed[5]);
    CHECK(!crypto::bech32::DecodeSegwit(mixed, hrp, witver, decoded, isM, err));

    // Known BIP173 P2WPKH address.
    bitcoin::DecodedAddress a = bitcoin::DecodeAddress("BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4", bitcoin::Network::Mainnet);
    CHECK(a.ok);
    CHECK(a.type == bitcoin::AddressType::P2WPKH);
    CHECK_EQ(util::HexEncode(a.scriptPubKey), "0014751e76e8199196d454941c45d1b3a323f1433bd6");
    // Legacy P2PKH and P2SH.
    a = bitcoin::DecodeAddress("1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2", bitcoin::Network::Mainnet);
    CHECK(a.ok && a.type == bitcoin::AddressType::P2PKH);
    CHECK_EQ(util::HexEncode(a.scriptPubKey), "76a91477bff20c60e522dfaa3350c39b030a5d004e839a88ac");
    a = bitcoin::DecodeAddress("3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy", bitcoin::Network::Mainnet);
    CHECK(a.ok && a.type == bitcoin::AddressType::P2SH);
    // Testnet P2PKH.
    a = bitcoin::DecodeAddress("mipcBbFg9gMiCh81Kj8tqqdgoZub1ZJRfn", bitcoin::Network::Testnet4);
    CHECK(a.ok && a.type == bitcoin::AddressType::P2PKH);
    // Wrong network for a valid mainnet address.
    a = bitcoin::DecodeAddress(vec["address"].get<std::string>(), bitcoin::Network::Testnet4);
    CHECK(!a.ok);
    // Bad checksum.
    std::string bad = vec["address"].get<std::string>();
    bad[bad.size() - 1] = bad[bad.size() - 1] == 'r' ? 'q' : 'r';
    CHECK(!bitcoin::DecodeAddress(bad, bitcoin::Network::Mainnet).ok);
    // Non-curve x coordinate must be rejected for P2TR destinations.
    // 'bc1p' + 32 zero bytes is a valid bech32m encoding only if checksum computed; create via encoder.
    std::vector<uint8_t> zeros(32, 0);
    std::string zeroAddr = crypto::bech32::EncodeSegwit("bc", 1, zeros);
    CHECK(!bitcoin::DecodeAddress(zeroAddr, bitcoin::Network::Mainnet).ok);
}

static void TestBip341() {
    Section("BIP341 official key-path vectors");
    json v = json::parse(ReadTextFile(Fixture(L"vectors\\bip341_vectors.json")));
    int tested = 0;
    for (const auto& kp : v["keyPathSpending"]) {
        std::vector<uint8_t> raw;
        util::HexDecode(kp["given"]["rawUnsignedTx"].get<std::string>(), raw);
        bitcoin::Transaction tx;
        std::string err;
        CHECK_MSG(bitcoin::ParseTransaction(raw, tx, err), "parse vector tx: " + err);
        std::vector<bitcoin::PrevOut> prevouts;
        for (const auto& u : kp["given"]["utxosSpent"]) {
            bitcoin::PrevOut p;
            p.amount = u["amountSats"].get<int64_t>();
            util::HexDecode(u["scriptPubKey"].get<std::string>(), p.scriptPubKey);
            prevouts.push_back(p);
        }
        CHECK_EQ(prevouts.size(), tx.vin.size());
        for (const auto& sp : kp["inputSpending"]) {
            size_t idx = sp["given"]["txinIndex"].get<size_t>();
            uint8_t hashType = (uint8_t)sp["given"]["hashType"].get<int>();
            std::array<uint8_t, 32> sighash{};
            CHECK_MSG(bitcoin::ComputeTaprootKeyPathSighash(tx, prevouts, idx, hashType, sighash, err),
                      "sighash input " + std::to_string(idx) + ": " + err);
            CHECK_EQ(util::HexEncode(sighash.data(), 32), sp["intermediary"]["sigHash"].get<std::string>());
            ++tested;
        }
        // Round-trip the fully signed vector transaction.
        std::vector<uint8_t> fully;
        util::HexDecode(kp["auxiliary"]["fullySignedTx"].get<std::string>(), fully);
        bitcoin::Transaction signedTx;
        CHECK_MSG(bitcoin::ParseTransaction(fully, signedTx, err), "parse fully signed vector: " + err);
        CHECK_EQ(bitcoin::SerializeTransaction(signedTx, true), fully);
    }
    std::cout << "  checked " << tested << " key-path sighashes\n";
    CHECK_EQ(tested, 7);
}

static void TestSweepSigning() {
    Section("sweep transaction building & Schnorr signing");
    json fx = json::parse(ReadTextFile(Fixture(L"fixtures\\expected_wallets.json")));
    std::string keyA = fx["keys"]["A"]["privkey"].get<std::string>();
    std::string keyB = fx["keys"]["B"]["privkey"].get<std::string>();
    std::string addrA = fx["keys"]["A"]["address"].get<std::string>();
    std::string directA = fx["keys"]["A"]["direct_address"].get<std::string>();
    std::string addrB = fx["keys"]["B"]["address"].get<std::string>();
    bitcoin::DecodedAddress dest = bitcoin::DecodeAddress(addrB, bitcoin::Network::Mainnet);
    CHECK(dest.ok);

    // Independent Python checks for this key (tests/gen_fixtures.py).
    CHECK_EQ(addrA, "bc1p9fjtrm3nwhemkjek0wxtswz2glmneu33w9lcylrvd7alttk0psmq6cnwza");
    CHECK_EQ(directA, "bc1pfu64hh9hes90w2808n8tjc2ajp5yhddjef0ctx4s7zmsgp6cwx4qtyfjq8");
    std::string err;
    std::string derivedAddr;
    CHECK(bitcoin::P2trAddressFromKeyHex(keyA, bitcoin::Network::Mainnet, bitcoin::TaprootMode::Bip86, derivedAddr, err));
    CHECK_EQ(derivedAddr, addrA);
    CHECK(bitcoin::P2trAddressFromKeyHex(keyA, bitcoin::Network::Mainnet, bitcoin::TaprootMode::Direct, derivedAddr, err));
    CHECK_EQ(derivedAddr, directA);

    bitcoin::P2trCheck good = bitcoin::ValidateP2trKeyAndAddress(addrA, "0x" + keyA, bitcoin::Network::Mainnet);
    CHECK(good.status == bitcoin::KeyAddressStatus::Verified);
    CHECK(good.mode == bitcoin::TaprootMode::Bip86);
    CHECK_EQ(good.normalizedKeyHex, keyA);
    bitcoin::P2trCheck directGood = bitcoin::ValidateP2trKeyAndAddress(directA, keyA, bitcoin::Network::Mainnet);
    CHECK(directGood.status == bitcoin::KeyAddressStatus::Verified);
    CHECK(directGood.mode == bitcoin::TaprootMode::Direct);
    CHECK_EQ(directGood.normalizedKeyHex, keyA);
    CHECK_EQ(directGood.address, directA);
    bitcoin::P2trCheck mismatch = bitcoin::ValidateP2trKeyAndAddress(addrB, keyA, bitcoin::Network::Mainnet);
    CHECK(mismatch.status == bitcoin::KeyAddressStatus::Mismatch);
    CHECK(mismatch.normalizedKeyHex.empty());
    bitcoin::P2trCheck badKey = bitcoin::ValidateP2trKeyAndAddress(addrA, "00", bitcoin::Network::Mainnet);
    CHECK(badKey.status == bitcoin::KeyAddressStatus::InvalidKey);
    bitcoin::P2trCheck badAddr = bitcoin::ValidateP2trKeyAndAddress("bc1pnotanaddress", keyA, bitcoin::Network::Mainnet);
    CHECK(badAddr.status == bitcoin::KeyAddressStatus::InvalidAddress);

    CHECK_EQ(bitcoin::EstimateSweepVsize(1, 34), (size_t)111);
    CHECK_EQ(bitcoin::EstimateSweepVsize(2, 34), (size_t)169);
    CHECK_EQ(bitcoin::ComputeSweepFee(2.0, 1, 34), (int64_t)222);
    CHECK_EQ(bitcoin::ComputeSweepFee(1.5, 2, 34), (int64_t)254);  // ceil(169*1.5)=ceil(253.5)

    std::vector<bitcoin::Utxo> utxos = {
        {"1111111111111111111111111111111111111111111111111111111111111111", 0, 60000},
        {"2222222222222222222222222222222222222222222222222222222222222222", 3, 50000},
    };
    bitcoin::SweepTx sweep;
    CHECK_MSG(bitcoin::BuildAndSignSweepTx(keyA, addrA, bitcoin::TaprootMode::Bip86, utxos, dest, 2.0, sweep, err), err);
    CHECK_EQ(sweep.inputTotal, (int64_t)110000);
    CHECK_EQ(sweep.fee, (int64_t)338);  // 169 vB * 2
    CHECK_EQ(sweep.outputValue, (int64_t)109662);
    CHECK_EQ(sweep.vsize, (size_t)169);
    CHECK_EQ(sweep.inputCount, (size_t)2);

    std::vector<uint8_t> raw;
    util::HexDecode(sweep.rawHex, raw);
    bitcoin::Transaction tx;
    CHECK(bitcoin::ParseTransaction(raw, tx, err));
    CHECK_EQ(tx.vin.size(), (size_t)2);
    CHECK_EQ(tx.vout.size(), (size_t)1);
    CHECK_EQ(tx.vout[0].value, sweep.outputValue);
    CHECK(tx.vout[0].scriptPubKey == dest.scriptPubKey);
    CHECK_EQ(bitcoin::ComputeTxidHex(tx), sweep.txid);
    CHECK_EQ(bitcoin::SerializeTransaction(tx, true), raw);
    CHECK_EQ(tx.vin[0].sequence, (uint32_t)0xfffffffd);

    // Compute output key & scriptPubKey for verification.
    std::array<uint8_t, 32> seckey{};
    CHECK(crypto::ParsePrivateKey(keyA, seckey, err));
    crypto::TaprootInfo info;
    CHECK(crypto::DeriveTaprootInfo(seckey, info, err));
    std::vector<bitcoin::PrevOut> prevouts;
    for (const auto& u : utxos) {
        bitcoin::PrevOut p;
        p.amount = u.value;
        p.scriptPubKey = {0x51, 0x20};
        p.scriptPubKey.insert(p.scriptPubKey.end(), info.outputX.begin(), info.outputX.end());
        prevouts.push_back(p);
    }
    for (size_t i = 0; i < tx.vin.size(); ++i) {
        CHECK_EQ(tx.vin[i].witness.size(), (size_t)1);
        CHECK_EQ(tx.vin[i].witness[0].size(), (size_t)64);
        std::array<uint8_t, 64> sig{};
        std::memcpy(sig.data(), tx.vin[i].witness[0].data(), 64);
        std::array<uint8_t, 32> sighash{};
        CHECK_MSG(bitcoin::ComputeTaprootKeyPathSighash(tx, prevouts, i, 0x00, sighash, err), err);
        CHECK_MSG(crypto::VerifySchnorr(sighash, info.outputX, sig), "signature verifies for input " + std::to_string(i));
        // Corrupt signature must fail.
        sig[0] ^= 1;
        CHECK(!crypto::VerifySchnorr(sighash, info.outputX, sig));
    }

    // Direct (untweaked rawtr-style) P2TR output: the output key is P itself and the
    // signature must verify under the x-only public key without the BIP86 tweak.
    bitcoin::SweepTx directSweep;
    CHECK_MSG(bitcoin::BuildAndSignSweepTx(keyA, directA, bitcoin::TaprootMode::Direct, utxos, dest, 2.0, directSweep, err), err);
    CHECK_EQ(directSweep.fee, (int64_t)338);
    CHECK_EQ(directSweep.outputValue, (int64_t)109662);
    std::vector<uint8_t> draw;
    util::HexDecode(directSweep.rawHex, draw);
    bitcoin::Transaction dtx;
    CHECK(bitcoin::ParseTransaction(draw, dtx, err));
    CHECK_EQ(dtx.vin.size(), (size_t)2);
    CHECK_EQ(bitcoin::ComputeTxidHex(dtx), directSweep.txid);
    std::vector<bitcoin::PrevOut> directPrevouts;
    for (const auto& u : utxos) {
        bitcoin::PrevOut p;
        p.amount = u.value;
        p.scriptPubKey = {0x51, 0x20};
        p.scriptPubKey.insert(p.scriptPubKey.end(), info.internalX.begin(), info.internalX.end());
        directPrevouts.push_back(p);
    }
    for (size_t i = 0; i < dtx.vin.size(); ++i) {
        CHECK_EQ(dtx.vin[i].witness.size(), (size_t)1);
        CHECK_EQ(dtx.vin[i].witness[0].size(), (size_t)64);
        std::array<uint8_t, 64> sig{};
        std::memcpy(sig.data(), dtx.vin[i].witness[0].data(), 64);
        std::array<uint8_t, 32> sighash{};
        CHECK_MSG(bitcoin::ComputeTaprootKeyPathSighash(dtx, directPrevouts, i, 0x00, sighash, err), err);
        CHECK_MSG(crypto::VerifySchnorr(sighash, info.internalX, sig), "direct signature verifies under P for input " + std::to_string(i));
        CHECK(!crypto::VerifySchnorr(sighash, info.outputX, sig));  // must not verify under the BIP86 key
    }
    // Using the wrong derivation mode for an address must be rejected.
    bitcoin::SweepTx bad;
    CHECK(!bitcoin::BuildAndSignSweepTx(keyA, directA, bitcoin::TaprootMode::Bip86, utxos, dest, 2.0, bad, err));
    CHECK(!bitcoin::BuildAndSignSweepTx(keyA, addrA, bitcoin::TaprootMode::Direct, utxos, dest, 2.0, bad, err));

    // Key/address mismatch and dust conditions.
    CHECK(!bitcoin::BuildAndSignSweepTx(keyB, addrA, bitcoin::TaprootMode::Bip86, utxos, dest, 2.0, bad, err));
    std::vector<bitcoin::Utxo> dust = {{utxos[0].txid, 0, 700}};
    CHECK(!bitcoin::BuildAndSignSweepTx(keyA, addrA, bitcoin::TaprootMode::Bip86, dust, dest, 2.0, bad, err));
    // Source equals destination is allowed cryptographically but blocked by policy in UI/engine config? test not applicable here.
}

static void TestConfigAndDpapi() {
    Section("config, .env and DPAPI");
    std::wstring tmp = util::JoinPath(std::filesystem::temp_directory_path().wstring(),
                                      L"btcww_unit_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::string dirErr;
    CHECK(util::EnsureDirectory(tmp, dirErr));
    std::wstring envPath = util::JoinPath(tmp, L"test.env");
    std::string envText =
        "# test env\n"
        "DESTINATION_ADDDRESS=bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr\n"
        "TELEGRAM_BOT_TOKEN=\"123456789:AAFakeToken_For-Tests\"\n"
        "TELEGRAM_CHAT_ID=987654321\n"
        "MONITOR_INTERVAL_SECONDS=15\n"
        "THRESHOLD_BTC=0.0025\n";
    std::vector<uint8_t> envBytes(envText.begin(), envText.end());
    std::string err;
    CHECK(util::WriteFileBytesAtomic(envPath, envBytes, err));

    ConfigStore store(tmp, envPath);
    AppData data;
    std::vector<std::string> warnings;
    bool loadedExisting = true;
    CHECK(store.Load(data, warnings, loadedExisting));
    CHECK(!loadedExisting);
    CHECK_EQ(data.config.destinationAddress,
             "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr");
    CHECK_EQ(data.config.telegramToken, "123456789:AAFakeToken_For-Tests");
    CHECK_EQ(data.config.telegramChatId, "987654321");
    CHECK_EQ(data.config.intervalSeconds, 15);
    CHECK_EQ(data.config.thresholdSats, (int64_t)250000);
    CHECK(warnings.empty());
    CHECK(ValidateConfig(data.config, err));

    // Add a verified wallet and a watch-only wallet, then persist.
    json fx = json::parse(ReadTextFile(Fixture(L"fixtures\\expected_wallets.json")));
    Wallet w;
    w.address = fx["keys"]["A"]["direct_address"].get<std::string>();
    w.privateKeyHex = fx["keys"]["A"]["privkey"].get<std::string>();
    w.verified = true;
    w.network = bitcoin::Network::Mainnet;
    w.taprootMode = bitcoin::TaprootMode::Direct;
    data.wallets.push_back(w);
    Wallet wo;
    wo.address = fx["keys"]["B"]["address"].get<std::string>();
    wo.verified = false;
    wo.network = bitcoin::Network::Mainnet;
    data.wallets.push_back(wo);
    std::string saveErr;
    CHECK_MSG(store.Save(data, saveErr), saveErr);

    std::string cfgText = ReadTextFile(store.ConfigPath());
    CHECK(cfgText.find("AAFakeToken_For-Tests") == std::string::npos);
    CHECK(cfgText.find(w.privateKeyHex) == std::string::npos);
    CHECK(cfgText.find("secrets_enc") != std::string::npos);

    AppData loaded;
    warnings.clear();
    loadedExisting = false;
    CHECK(store.Load(loaded, warnings, loadedExisting));
    CHECK(loadedExisting);
    CHECK_EQ(loaded.config.telegramToken, "123456789:AAFakeToken_For-Tests");
    CHECK_EQ(loaded.config.destinationAddress, data.config.destinationAddress);
    CHECK_EQ(loaded.wallets.size(), (size_t)1);
    CHECK(loaded.wallets[0].verified && loaded.wallets[0].privateKeyHex == w.privateKeyHex);
    CHECK(loaded.wallets[0].taprootMode == bitcoin::TaprootMode::Direct);
    CHECK_EQ(loaded.wallets[0].address, w.address);
    CHECK(warnings.empty());

    // Invalid URL / Telegram / interval validation.
    AppConfig c;
    std::string u;
    CHECK(NormalizeApiUrl("", bitcoin::Network::Mainnet, u, err) && u == "https://mempool.space/api");
    CHECK(NormalizeApiUrl("https://mempool.space/api/", bitcoin::Network::Mainnet, u, err) && u == "https://mempool.space/api");
    CHECK(NormalizeApiUrl("https://blockstream.info/api/", bitcoin::Network::Mainnet, u, err) && u == "https://blockstream.info/api");
    CHECK(!NormalizeApiUrl("http://mempool.space/api", bitcoin::Network::Mainnet, u, err));
    CHECK(NormalizeApiUrl("http://127.0.0.1:18332", bitcoin::Network::Regtest, u, err) && u == "http://127.0.0.1:18332");
    CHECK(NormalizeApiUrl("http://localhost:3000/", bitcoin::Network::Regtest, u, err) && u == "http://localhost:3000");
    CHECK(!NormalizeApiUrl("ftp://example.com/api", bitcoin::Network::Mainnet, u, err));
    CHECK(!NormalizeApiUrl("not a url", bitcoin::Network::Mainnet, u, err));
    CHECK(IsValidTelegramToken("123456789:AAFakeToken_For-Tests"));
    CHECK(!IsValidTelegramToken("bad token/with/slash"));
    CHECK(IsValidTelegramChatId("987654321"));
    CHECK(IsValidTelegramChatId("-1001234567890"));
    CHECK(IsValidTelegramChatId("@my_channel"));
    CHECK(!IsValidTelegramChatId("abc"));
    CHECK(ValidateConfig(data.config, err));
    AppConfig bad = data.config;
    bad.intervalSeconds = 2;
    CHECK(!ValidateConfig(bad, err));
    bad = data.config;
    bad.destinationAddress = "bc1qinvalid";
    CHECK(!ValidateConfig(bad, err));
    bad = data.config;
    bad.telegramChatId = "";
    CHECK(!ValidateConfig(bad, err));
    bad = data.config;
    bad.telegramChatId = "";
    bad.telegramToken = "";
    CHECK(ValidateConfig(bad, err));
    // Destination from another network must fail.
    bad = data.config;
    bad.network = bitcoin::Network::Regtest;
    bad.apiUrl = "";
    CHECK(!ValidateConfig(bad, err));

    // DPAPI direct round-trip.
    std::vector<uint8_t> plain = {'s', 'e', 'c', 'r', 'e', 't'}, cipher, back;
    CHECK(DpapiProtect(plain, cipher, err));
    CHECK(cipher != plain);
    CHECK(DpapiUnprotect(cipher, back, err) && back == plain);
    cipher[0] ^= 0xFF;
    CHECK(!DpapiUnprotect(cipher, back, err));

    std::filesystem::remove_all(tmp, ec);
}

static void TestSpreadsheetAndImport() {
    Section("spreadsheet parsing & import validation");
    const wchar_t* files[] = {L"fixtures\\import_fixture.csv", L"fixtures\\import_fixture.xlsx",
                              L"fixtures\\import_fixture.xls"};
    spreadsheet::Table tables[3];
    std::string err;
    for (int i = 0; i < 3; ++i) {
        bool ok = spreadsheet::LoadTable(Fixture(files[i]), tables[i], err);
        CHECK_MSG(ok, std::string("load ") + util::Narrow(files[i]) + ": " + err);
        CHECK_EQ(tables[i].headers.size(), (size_t)8);
        CHECK_EQ(tables[i].rows.size(), (size_t)7);
        if (tables[i].rows.size() == 7) {
            CHECK_EQ(tables[i].rows[0][2], "bc1p9fjtrm3nwhemkjek0wxtswz2glmneu33w9lcylrvd7alttk0psmq6cnwza");
            CHECK_EQ(tables[i].rows[1][2], "bc1pgekhljh9v0jukzdq6xrshdvqx3yqgctc0xs5jjw0yg597xaw8unsk7sx5v");
            CHECK_EQ(tables[i].rows[2][2], "bc1plr5908qjdayaa5ehcxwy7hcur9glqafpvtt2v8c2nc24s4v5899sw7j6yv");
        }
    }
    std::cout << "  formats: " << tables[0].format << ", " << tables[1].format << ", " << tables[2].format << "\n";
    CHECK_EQ(tables[0].format, "CSV");
    CHECK_EQ(tables[1].format, "XLSX");
    CHECK_EQ(tables[2].format, "XLS");
    CHECK(tables[0].rows == tables[1].rows);
    CHECK(tables[0].rows == tables[2].rows);
    CHECK_EQ(tables[1].headers[1], "private_key_hex");
    CHECK_EQ(tables[2].headers[2], "p2tr_address");

    for (int i = 0; i < 3; ++i) {
        int ac = importer::AutoDetectAddressColumn(tables[i].headers);
        int kc = importer::AutoDetectKeyColumn(tables[i].headers);
        CHECK_EQ(ac, 2);
        CHECK_EQ(kc, 1);
        importer::Report rep = importer::ValidateColumns(tables[i], ac, kc, bitcoin::Network::Mainnet);
        CHECK(rep.validMapping);
        CHECK_EQ(rep.totalRows, 7);
        CHECK_EQ(rep.verified, 2);
        CHECK_EQ(rep.verifiedBip86, 1);
        CHECK_EQ(rep.verifiedDirect, 1);
        CHECK_EQ(rep.mismatch, 1);
        CHECK_EQ(rep.invalidKey, 1);
        CHECK_EQ(rep.invalidAddress, 1);
        CHECK_EQ(rep.duplicates, 2);
        CHECK_EQ(rep.ImportableCount(true), 3);
        CHECK_EQ(rep.ImportableCount(false), 2);
        // Mismatch rows must never carry a key forward.
        for (const auto& c : rep.rows) {
            if (c.status != bitcoin::KeyAddressStatus::Verified) CHECK(c.keyHex.empty());
        }
        auto wTrue = importer::BuildWallets(rep, true, bitcoin::Network::Mainnet);
        CHECK_EQ(wTrue.size(), (size_t)3);
        if (wTrue.size() == 3) {
            CHECK(wTrue[0].verified && !wTrue[0].privateKeyHex.empty());
            CHECK(wTrue[0].taprootMode == bitcoin::TaprootMode::Bip86);
            CHECK(wTrue[1].verified && !wTrue[1].privateKeyHex.empty());
            CHECK(wTrue[1].taprootMode == bitcoin::TaprootMode::Direct);
            CHECK(!wTrue[2].verified && wTrue[2].privateKeyHex.empty());
            CHECK(wTrue[2].address == "bc1plr5908qjdayaa5ehcxwy7hcur9glqafpvtt2v8c2nc24s4v5899sw7j6yv");
        }
        auto wFalse = importer::BuildWallets(rep, false, bitcoin::Network::Mainnet);
        CHECK_EQ(wFalse.size(), (size_t)2);
        // Mapping the wrong columns should fail validation gracefully.
        auto wBad = importer::BuildWallets(rep, false, bitcoin::Network::Regtest);
        (void)wBad;
        importer::Report bad = importer::ValidateColumns(tables[i], 1, 1, bitcoin::Network::Mainnet);
        CHECK(!bad.validMapping);
    }

    // CSV edge cases: embedded delimiters, quotes and newlines; semicolon detection.
    spreadsheet::Table t;
    CHECK(spreadsheet::ParseCsv("a,b,c\r\n\"x,y\",\"he said \"\"hi\"\"\",\"line1\nline2\"\r\n1,2,3\r\n", t, err));
    CHECK_EQ(t.headers.size(), (size_t)3);
    CHECK_EQ(t.rows.size(), (size_t)2);
    if (t.rows.size() == 2 && t.headers.size() == 3) {
        CHECK_EQ(t.rows[0][0], "x,y");
        CHECK_EQ(t.rows[0][1], "he said \"hi\"");
        CHECK_EQ(t.rows[0][2], "line1\nline2");
        CHECK_EQ(t.headers[2], "c");
    }
    CHECK(spreadsheet::ParseCsv("h1;h2\nv1;v2\n", t, err));
    CHECK_EQ(t.headers.size(), (size_t)2);
    CHECK_EQ(t.rows[0][1], "v2");
    CHECK(spreadsheet::ParseCsv("h1\th2\nv1\tv2\n", t, err));
    CHECK_EQ(t.headers.size(), (size_t)2);
    CHECK(!spreadsheet::ParseCsv("", t, err));
    CHECK(!spreadsheet::ParseCsv("a,b\n\"unterminated,1\n", t, err));

    // The provided keys.xlsx sample should parse as XLSX with the expected headers.
    std::wstring sample = util::JoinPath(RootDir(), L"keys.xlsx");
    if (!util::FileExists(sample)) sample = util::JoinPath(RootDir(), L"recovered_keys.xlsx");
    if (util::FileExists(sample)) {
        spreadsheet::Table keys;
        bool ok = spreadsheet::LoadTable(sample, keys, err);
        CHECK_MSG(ok, "load keys.xlsx: " + err);
        CHECK_EQ(keys.headers.size(), (size_t)8);
        CHECK_EQ(keys.headers[0], "pubkey_x");
        CHECK_EQ(keys.headers[1], "private_key_hex");
        CHECK(keys.rows.size() >= 1);
        const int rowCount = (int)keys.rows.size();
        int ac = importer::AutoDetectAddressColumn(keys.headers);
        int kc = importer::AutoDetectKeyColumn(keys.headers);
        CHECK_EQ(ac, 2);
        CHECK_EQ(kc, 1);
        importer::Report rep = importer::ValidateColumns(keys, ac, kc, bitcoin::Network::Mainnet);
        std::cout << "  keys.xlsx: " << rep.verified << " verified (" << rep.verifiedBip86 << " BIP86, "
                  << rep.verifiedDirect << " direct P2TR), " << rep.mismatch << " mismatches, " << rep.invalidAddress
                  << " invalid addresses, " << rep.invalidKey << " invalid keys\n";
        CHECK_EQ(rep.verified, rowCount);
        CHECK_EQ(rep.verifiedDirect, rowCount);
        CHECK_EQ(rep.verifiedBip86, 0);
        CHECK_EQ(rep.mismatch, 0);
        CHECK_EQ(rep.invalidAddress, 0);
        CHECK_EQ(rep.invalidKey, 0);
        CHECK_EQ(rep.duplicates, 0);
    }
}

static void TestEngineHelpers() {
    Section("engine helpers");
    watcher::SweepInfo info;
    info.address = "bc1p9fjtrm3nwhemkjek0wxtswz2glmneu33w9lcylrvd7alttk0psmq6cnwza";
    info.destination = "bc1pvf8l7evgsrnvjsh0e3f8622e0utw2asn0wyt8un8432xshzltqksea2dzr";
    info.txid = std::string(64, 'a');
    info.outputSats = 123456;
    info.feeSats = 222;
    info.timestamp = 1766100000;
    std::string msg = watcher::BuildTelegramSweepMessage(info, bitcoin::Network::Mainnet);
    CHECK(msg.find("Amount: 0.00123456 BTC") != std::string::npos);
    CHECK(msg.find("To: bc1pvf8l7ev") != std::string::npos);
    CHECK(msg.find("TxID: " + info.txid) != std::string::npos);
    CHECK(msg.find("From: bc1p9fj") != std::string::npos);
    CHECK(msg.find("Mainnet") != std::string::npos);
    // Trailing fractional zeros are omitted (0.001 BTC, not 0.00100000 BTC).
    info.outputSats = 100000;
    info.feeSats = 200;
    std::string trimmed = watcher::BuildTelegramSweepMessage(info, bitcoin::Network::Mainnet);
    CHECK(trimmed.find("Amount: 0.001 BTC\n") != std::string::npos);
    CHECK(trimmed.find("Network fee: 0.000002 BTC\n") != std::string::npos);
    CHECK(trimmed.find("0.001000") == std::string::npos);

    // Batch balance response parsing (blockchain.info style).
    std::unordered_map<std::string, int64_t> batch;
    CHECK(BlockchainInfoClient::ParseBalances(
        R"({"bc1pabc":{"final_balance":12345,"n_tx":2,"total_received":20000},"bc1pdef":{"final_balance":0}})", batch));
    CHECK_EQ(batch.size(), (size_t)2);
    CHECK_EQ(batch["bc1pabc"], (int64_t)12345);
    CHECK_EQ(batch["bc1pdef"], (int64_t)0);
    CHECK(!BlockchainInfoClient::ParseBalances("not json", batch));
    CHECK(!BlockchainInfoClient::ParseBalances("[]", batch));
    CHECK(BlockchainInfoClient::ParseBalances("{}", batch) && batch.empty());
}

static void TestLiveApi() {
    Section("live Esplora API (read-only)");
    AppConfig cfg;
    EsploraClient api(cfg);
    double rate = 0;
    std::string err;
    bool ok = api.GetFeeRate(rate, err);
    CHECK_MSG(ok, err);
    std::cout << "  default mainnet API fee estimate (2-block target): " << rate << " sat/vB\n";
    CHECK(rate > 0.0 && rate < 100000.0);  // the engine clamps low estimates to 1 sat/vB
    std::vector<bitcoin::Utxo> utxos;
    ok = api.GetUtxos("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4", utxos, err);
    CHECK_MSG(ok, err);
    std::cout << "  BIP173 example address UTXOs: " << utxos.size() << "\n";
    // Mainnet batch balance polling (one request for several addresses).
    std::vector<std::string> batchAddrs = {
        "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4",
        "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr",
        "bc1p9fjtrm3nwhemkjek0wxtswz2glmneu33w9lcylrvd7alttk0psmq6cnwza",
    };
    std::unordered_map<std::string, int64_t> batchBalances;
    EsploraResultInfo batchInfo;
    std::string batchErr;
    bool batchOk = BlockchainInfoClient::GetBalances(batchAddrs, batchBalances, batchErr, &batchInfo);
    CHECK_MSG(batchOk, "batch balances: " + batchErr);
    CHECK(batchBalances.count(batchAddrs[0]) == 1);
    std::cout << "  batch balance API returned " << batchBalances.size() << " of " << batchAddrs.size() << " addresses\n";
    // Full-size batch request using every address in the provided workbook (long URL / chunking).
    std::wstring wbPath = util::JoinPath(RootDir(), L"recovered_keys.xlsx");
    if (!util::FileExists(wbPath)) wbPath = util::JoinPath(RootDir(), L"keys.xlsx");
    if (util::FileExists(wbPath)) {
        spreadsheet::Table wbTable;
        std::string werr;
        if (spreadsheet::LoadTable(wbPath, wbTable, werr)) {
            int ac = importer::AutoDetectAddressColumn(wbTable.headers);
            std::vector<std::string> all;
            if (ac >= 0) {
                for (const auto& row : wbTable.rows) {
                    if (ac < (int)row.size() && !row[ac].empty()) all.push_back(row[ac]);
                }
            }
            if (!all.empty()) {
                std::unordered_map<std::string, int64_t> wbBalances;
                EsploraResultInfo wbInfo;
                std::string wbErr;
                bool wbOk = BlockchainInfoClient::GetBalances(all, wbBalances, wbErr, &wbInfo);
                CHECK_MSG(wbOk, "workbook batch balances: " + wbErr);
                CHECK_EQ(wbBalances.size(), all.size());
                std::cout << "  workbook batch: " << wbBalances.size() << " of " << all.size()
                          << " balances fetched via batch API\n";
            }
        }
    }
    // Invalid address should still yield an API error rather than crashing.
    EsploraClient api2(cfg);
    std::string badErr;
    std::vector<bitcoin::Utxo> none;
    api2.GetUtxos("not-an-address", none, badErr);
    CHECK(!badErr.empty());
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    bool live = false;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--live") live = true;
    std::cout << "Bitcoin Wallet Watcher core tests\n";
    TestUtil();
    TestSha256();
    TestBip340();
    TestBip86AndAddresses();
    TestBip341();
    TestSweepSigning();
    TestConfigAndDpapi();
    TestSpreadsheetAndImport();
    TestEngineHelpers();
    if (live) TestLiveApi();
    std::cout << "\n========================================\n";
    std::cout << (g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED") << " - " << g_checks << " checks, "
              << g_failures << " failure(s)\n";
    return g_failures == 0 ? 0 : 1;
}
