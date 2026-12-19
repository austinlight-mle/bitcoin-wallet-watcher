#include "import.h"

#include "util.h"

#include <cctype>
#include <set>

namespace importer {

namespace {
std::string NormHeader(const std::string& h) {
    std::string out;
    for (unsigned char c : h) {
        if (std::isalnum(c)) out.push_back((char)std::tolower(c));
    }
    return out;
}
}  // namespace

int AutoDetectAddressColumn(const std::vector<std::string>& headers) {
    int best = -1, bestScore = 0;
    for (size_t i = 0; i < headers.size(); ++i) {
        std::string h = NormHeader(headers[i]);
        int score = 0;
        if (h == "p2traddress" || h == "address" || h == "walletaddress" || h == "btcaddress" || h == "depositaddress")
            score = 100;
        else if (h.find("address") != std::string::npos)
            score = 80;
        else if (h.find("p2tr") != std::string::npos)
            score = 70;
        else if (h.find("addr") != std::string::npos)
            score = 50;
        if (score > bestScore) {
            bestScore = score;
            best = (int)i;
        }
    }
    return best;
}

int AutoDetectKeyColumn(const std::vector<std::string>& headers) {
    int best = -1, bestScore = 0;
    for (size_t i = 0; i < headers.size(); ++i) {
        std::string h = NormHeader(headers[i]);
        int score = 0;
        if (h == "privatekeyhex" || h == "privatekey" || h == "privkey" || h == "privkeyhex" || h == "secretkey" ||
            h == "seckey")
            score = 100;
        else if (h.find("private") != std::string::npos)
            score = 80;
        else if (h.find("priv") != std::string::npos)
            score = 65;
        else if (h.find("secret") != std::string::npos)
            score = 60;
        else if (h.find("key") != std::string::npos && h.find("pub") == std::string::npos &&
                 h.find("public") == std::string::npos)
            score = 30;
        if (score > bestScore) {
            bestScore = score;
            best = (int)i;
        }
    }
    return best;
}

Report ValidateColumns(const spreadsheet::Table& table, int addressCol, int keyCol, bitcoin::Network network) {
    Report report;
    report.totalRows = (int)table.rows.size();
    if (addressCol < 0 || keyCol < 0 || addressCol >= (int)table.headers.size() || keyCol >= (int)table.headers.size()) {
        report.mappingError = "Select both the address column and the private key column.";
        return report;
    }
    if (addressCol == keyCol) {
        report.mappingError = "Address and private key must map to different columns.";
        return report;
    }
    report.validMapping = true;
    std::set<std::string> seen;
    int rowNo = 0;
    for (const auto& row : table.rows) {
        ++rowNo;
        Candidate c;
        c.rowNumber = rowNo;
        c.addressRaw = addressCol < (int)row.size() ? row[addressCol] : "";
        std::string keyRaw = keyCol < (int)row.size() ? row[keyCol] : "";
        bitcoin::P2trCheck check = bitcoin::ValidateP2trKeyAndAddress(c.addressRaw, keyRaw, network);
        c.address = check.address;
        c.status = check.status;
        c.mode = check.mode;
        c.detail = check.detail;
        if (check.status == bitcoin::KeyAddressStatus::Verified) c.keyHex = check.normalizedKeyHex;
        std::string dedupeKey = util::ToLower(util::Trim(c.address));
        if (c.status == bitcoin::KeyAddressStatus::Verified || c.status == bitcoin::KeyAddressStatus::Mismatch) {
            if (!dedupeKey.empty() && seen.count(dedupeKey)) {
                c.duplicate = true;
                c.keyHex.clear();
                c.detail = "Duplicate address (an earlier row already uses it).";
            } else if (!dedupeKey.empty()) {
                seen.insert(dedupeKey);
            }
        }
        if (c.duplicate) {
            report.duplicates++;
        } else if (c.status == bitcoin::KeyAddressStatus::Verified) {
            report.verified++;
            if (c.mode == bitcoin::TaprootMode::Direct)
                report.verifiedDirect++;
            else
                report.verifiedBip86++;
        } else if (c.status == bitcoin::KeyAddressStatus::Mismatch) {
            report.mismatch++;
        } else if (c.status == bitcoin::KeyAddressStatus::InvalidKey) {
            c.keyHex.clear();
            report.invalidKey++;
        } else {
            c.keyHex.clear();
            report.invalidAddress++;
        }
        report.rows.push_back(std::move(c));
    }
    return report;
}

std::vector<Wallet> BuildWallets(const Report& report, bool includeMismatches, bitcoin::Network network) {
    std::vector<Wallet> wallets;
    if (!report.validMapping) return wallets;
    for (const auto& c : report.rows) {
        if (c.duplicate) continue;
        if (c.status == bitcoin::KeyAddressStatus::Verified) {
            Wallet w;
            w.address = c.address;
            w.privateKeyHex = c.keyHex;
            w.verified = true;
            w.network = network;
            w.taprootMode = c.mode;
            wallets.push_back(std::move(w));
        } else if (includeMismatches && c.status == bitcoin::KeyAddressStatus::Mismatch) {
            Wallet w;
            w.address = c.address;
            w.verified = false;
            w.network = network;
            wallets.push_back(std::move(w));
        }
    }
    return wallets;
}

}  // namespace importer
