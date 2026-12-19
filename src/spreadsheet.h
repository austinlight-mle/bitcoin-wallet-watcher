#pragma once

#include <string>
#include <vector>

namespace spreadsheet {

struct Table {
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> rows;
    std::string format;  // "XLSX", "XLS" or "CSV"
};

// Loads an .xlsx, .xls or CSV/TSV file. Format is detected by file signature.
bool LoadTable(const std::wstring& path, Table& out, std::string& err);

// Exposed for unit tests.
bool LoadTableFromBytes(const std::vector<uint8_t>& bytes, const std::wstring& extensionLower, Table& out,
                        std::string& err);
bool ParseCsv(const std::string& text, Table& out, std::string& err);

}  // namespace spreadsheet
