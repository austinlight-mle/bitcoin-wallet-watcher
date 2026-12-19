#pragma once

#include "bitcoin.h"
#include "config.h"
#include "spreadsheet.h"

#include <string>
#include <vector>

namespace importer {

struct Candidate {
    int rowNumber = 0;  // 1-based data row number in the file (excluding header)
    std::string addressRaw;
    std::string address;       // normalized address (bech32 lowercase)
    std::string keyHex;        // normalized key, only kept for Verified rows
    bitcoin::KeyAddressStatus status = bitcoin::KeyAddressStatus::InvalidAddress;
    bitcoin::TaprootMode mode = bitcoin::TaprootMode::Bip86;  // valid for Verified rows
    bool duplicate = false;
    std::string detail;
};

struct Report {
    int totalRows = 0;
    int verified = 0;
    int verifiedBip86 = 0;
    int verifiedDirect = 0;
    int mismatch = 0;
    int invalidKey = 0;
    int invalidAddress = 0;
    int duplicates = 0;
    bool validMapping = false;
    std::string mappingError;
    std::vector<Candidate> rows;

    int ImportableCount(bool includeMismatches) const { return verified + (includeMismatches ? mismatch : 0); }
};

int AutoDetectAddressColumn(const std::vector<std::string>& headers);
int AutoDetectKeyColumn(const std::vector<std::string>& headers);

Report ValidateColumns(const spreadsheet::Table& table, int addressCol, int keyCol, bitcoin::Network network);

// Builds wallets for import: duplicates and invalid rows are skipped; mismatched
// rows become watch-only wallets without a stored private key.
std::vector<Wallet> BuildWallets(const Report& report, bool includeMismatches, bitcoin::Network network);

}  // namespace importer
