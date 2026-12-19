#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "spreadsheet.h"

#include "util.h"

#include "miniz.h"
#include "xls.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <set>

namespace spreadsheet {
namespace {

const size_t kMaxRows = 200000;
const size_t kMaxColumns = 4096;
const size_t kMaxCellLength = 65536;
const size_t kMaxZipEntryBytes = 128u * 1024u * 1024u;

std::string NormalizeText(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return "";
    // UTF-8 BOM
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        return std::string((const char*)bytes.data() + 3, bytes.size() - 3);
    }
    // UTF-16 LE/BE BOM
    if (bytes.size() >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF))) {
        bool le = bytes[0] == 0xFF;
        size_t units = (bytes.size() - 2) / 2;
        std::wstring w(units, L'\0');
        for (size_t i = 0; i < units; ++i) {
            uint8_t a = bytes[2 + i * 2], b = bytes[2 + i * 2 + 1];
            w[i] = (wchar_t)(le ? (a | (b << 8)) : ((a << 8) | b));
        }
        return util::Narrow(w);
    }
    // Validate UTF-8; fall back to the system ANSI code page for legacy CSV files.
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)bytes.data(), (int)bytes.size(), nullptr, 0);
    if (n > 0) return std::string((const char*)bytes.data(), bytes.size());
    std::string out;
    int wn = MultiByteToWideChar(CP_ACP, 0, (const char*)bytes.data(), (int)bytes.size(), nullptr, 0);
    if (wn > 0) {
        std::wstring w((size_t)wn, L'\0');
        MultiByteToWideChar(CP_ACP, 0, (const char*)bytes.data(), (int)bytes.size(), w.data(), wn);
        out = util::Narrow(w);
    }
    return out;
}

void TrimRow(std::vector<std::string>& row) {
    for (auto& c : row) {
        c = util::Trim(c);
        if (c.size() > kMaxCellLength) c.resize(kMaxCellLength);
    }
    while (!row.empty() && row.back().empty()) row.pop_back();
}

bool RowEmpty(const std::vector<std::string>& row) {
    for (const auto& c : row)
        if (!c.empty()) return false;
    return true;
}

bool FinishTable(std::vector<std::vector<std::string>>& raw, Table& out, std::string& err) {
    for (auto& r : raw) TrimRow(r);
    size_t first = 0;
    while (first < raw.size() && RowEmpty(raw[first])) ++first;
    if (first >= raw.size()) {
        err = "The file contains no data.";
        return false;
    }
    size_t cols = 0;
    for (size_t i = first; i < raw.size(); ++i) cols = std::max(cols, raw[i].size());
    if (cols == 0) {
        err = "The file contains no columns.";
        return false;
    }
    if (cols > kMaxColumns) {
        err = "The file has too many columns.";
        return false;
    }
    out.headers.assign(cols, "");
    const auto& headerRow = raw[first];
    for (size_t c = 0; c < cols; ++c) {
        if (c < headerRow.size() && !headerRow[c].empty())
            out.headers[c] = headerRow[c];
        else
            out.headers[c] = "Column " + std::to_string(c + 1);
    }
    out.rows.clear();
    for (size_t i = first + 1; i < raw.size(); ++i) {
        if (RowEmpty(raw[i])) continue;
        std::vector<std::string> row(cols);
        for (size_t c = 0; c < cols && c < raw[i].size(); ++c) row[c] = raw[i][c];
        out.rows.push_back(std::move(row));
        if (out.rows.size() > kMaxRows) {
            err = "The file has too many rows (maximum 200,000).";
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// CSV
// ---------------------------------------------------------------------------
bool ParseCsvWithDelimiter(const std::string& text, char delim, std::vector<std::vector<std::string>>& rows) {
    rows.clear();
    std::vector<std::string> row;
    std::string cell;
    bool inQuotes = false;
    bool any = false;
    size_t i = 0;
    while (i < text.size()) {
        char c = text[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    cell.push_back('"');
                    i += 2;
                    continue;
                }
                inQuotes = false;
                ++i;
                continue;
            }
            cell.push_back(c);
            ++i;
            continue;
        }
        if (c == '"' && cell.empty()) {
            inQuotes = true;
            any = true;
            ++i;
            continue;
        }
        if (c == delim) {
            row.push_back(cell);
            cell.clear();
            any = true;
            ++i;
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            row.push_back(cell);
            cell.clear();
            rows.push_back(std::move(row));
            row.clear();
            any = false;
            ++i;
            continue;
        }
        cell.push_back(c);
        any = true;
        ++i;
    }
    if (inQuotes) return false;
    if (any || !cell.empty() || !row.empty()) {
        row.push_back(cell);
        rows.push_back(std::move(row));
    }
    return true;
}

char DetectDelimiter(const std::string& text) {
    size_t counts[3] = {0, 0, 0};  // comma, semicolon, tab
    bool inQuotes = false;
    size_t lines = 0;
    for (size_t i = 0; i < text.size() && lines < 5; ++i) {
        char c = text[i];
        if (c == '"') {
            if (inQuotes && i + 1 < text.size() && text[i + 1] == '"') {
                ++i;
                continue;
            }
            inQuotes = !inQuotes;
            continue;
        }
        if (inQuotes) continue;
        if (c == ',') counts[0]++;
        else if (c == ';') counts[1]++;
        else if (c == '\t') counts[2]++;
        else if (c == '\n') lines++;
    }
    if (counts[1] > counts[0] && counts[1] >= counts[2]) return ';';
    if (counts[2] > counts[0] && counts[2] > counts[1]) return '\t';
    return ',';
}

// ---------------------------------------------------------------------------
// XML helpers for XLSX
// ---------------------------------------------------------------------------
bool IsNameChar(char c) {
    return std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == ':' || c == '.';
}

bool IsTagBoundary(char c) { return c == '>' || c == '/' || std::isspace((unsigned char)c); }

size_t FindTagEnd(const std::string& s, size_t start) {
    // start points at '<'; skips quoted attribute values.
    char quote = 0;
    for (size_t i = start + 1; i < s.size(); ++i) {
        char c = s[i];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i;
        }
    }
    return std::string::npos;
}

std::string XmlAttr(const std::string& attrs, const std::string& name) {
    size_t pos = 0;
    while (pos < attrs.size()) {
        // Find name followed by optional spaces and '='.
        size_t found = attrs.find(name, pos);
        if (found == std::string::npos) return "";
        bool leftOk = found == 0 || std::isspace((unsigned char)attrs[found - 1]);
        size_t after = found + name.size();
        bool rightOk = after >= attrs.size() || std::isspace((unsigned char)attrs[after]) || attrs[after] == '=';
        if (!leftOk || !rightOk) {
            pos = after;
            continue;
        }
        size_t eq = after;
        while (eq < attrs.size() && std::isspace((unsigned char)attrs[eq])) ++eq;
        if (eq >= attrs.size() || attrs[eq] != '=') {
            pos = after;
            continue;
        }
        ++eq;
        while (eq < attrs.size() && std::isspace((unsigned char)attrs[eq])) ++eq;
        if (eq >= attrs.size() || (attrs[eq] != '"' && attrs[eq] != '\'')) return "";
        char quote = attrs[eq++];
        size_t end = attrs.find(quote, eq);
        if (end == std::string::npos) return "";
        return attrs.substr(eq, end - eq);
    }
    return "";
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

std::string XmlUnescape(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out.push_back(s[i++]);
            continue;
        }
        size_t semi = s.find(';', i + 1);
        if (semi == std::string::npos || semi - i > 12) {
            out.push_back(s[i++]);
            continue;
        }
        std::string ent = s.substr(i + 1, semi - i - 1);
        bool handled = true;
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (!ent.empty() && ent[0] == '#') {
            uint32_t cp = 0;
            bool ok = false;
            if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
                if (ent.size() > 2 && ent.size() <= 9) {
                    ok = true;
                    for (size_t k = 2; k < ent.size(); ++k) {
                        char c = ent[k];
                        int d = (c >= '0' && c <= '9') ? c - '0'
                              : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                              : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                        if (d < 0) { ok = false; break; }
                        cp = cp * 16 + (uint32_t)d;
                    }
                }
            } else if (ent.size() > 1 && ent.size() <= 8) {
                ok = true;
                for (size_t k = 1; k < ent.size(); ++k) {
                    if (ent[k] < '0' || ent[k] > '9') { ok = false; break; }
                    cp = cp * 10 + (uint32_t)(ent[k] - '0');
                }
            }
            if (ok && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF))
                AppendUtf8(out, cp);
            else {
                out.append(s, i, semi - i + 1);
            }
        } else {
            handled = false;
        }
        (void)handled;
        i = semi + 1;
    }
    return out;
}

// Finds the next occurrence of "<name" that is a real tag boundary.
size_t FindOpenTag(const std::string& xml, const std::string& name, size_t from) {
    std::string needle = "<" + name;
    size_t pos = from;
    while ((pos = xml.find(needle, pos)) != std::string::npos) {
        size_t after = pos + needle.size();
        if (after >= xml.size() || IsTagBoundary(xml[after])) return pos;
        pos = after;
    }
    return std::string::npos;
}

size_t FindCloseTag(const std::string& xml, const std::string& name, size_t from) {
    std::string needle = "</" + name;
    size_t pos = xml.find(needle, from);
    if (pos == std::string::npos) return pos;
    size_t end = FindTagEnd(xml, pos);
    return end == std::string::npos ? std::string::npos : end + 1;
}

// Concatenated text of all <t ...>...</t> elements in [begin, end).
std::string CollectTextRuns(const std::string& xml, size_t begin, size_t end) {
    std::string out;
    size_t pos = begin;
    while (pos < end) {
        size_t t = FindOpenTag(xml, "t", pos);
        if (t == std::string::npos || t >= end) break;
        size_t gt = FindTagEnd(xml, t);
        if (gt == std::string::npos || gt >= end) break;
        if (gt > t && xml[gt - 1] == '/') {
            pos = gt + 1;
            continue;
        }
        size_t close = xml.find("</t", gt + 1);
        if (close == std::string::npos || close >= end) break;
        out += XmlUnescape(xml.substr(gt + 1, close - gt - 1));
        size_t ce = xml.find('>', close);
        pos = ce == std::string::npos ? end : ce + 1;
    }
    return out;
}

struct ZipReader {
    mz_zip_archive zip{};
    bool open = false;
    ~ZipReader() {
        if (open) mz_zip_reader_end(&zip);
    }
    bool Init(const std::vector<uint8_t>& data) {
        mz_zip_zero_struct(&zip);
        if (!mz_zip_reader_init_mem(&zip, data.data(), data.size(), 0)) return false;
        open = true;
        return true;
    }
    bool Read(const std::string& name, std::string& out) {
        if (!open || name.empty()) return false;
        mz_uint count = mz_zip_reader_get_num_files(&zip);
        int index = -1;
        std::string want = util::ToLower(name);
        for (mz_uint i = 0; i < count; ++i) {
            char buf[1024];
            mz_uint n = mz_zip_reader_get_filename(&zip, i, buf, sizeof(buf));
            if (n == 0) continue;
            std::string fname(buf, n > 0 ? n - 1 : 0);
            std::string lower = util::ToLower(fname);
            while (!lower.empty() && lower[0] == '/') lower.erase(lower.begin());
            if (lower == want) {
                index = (int)i;
                break;
            }
        }
        if (index < 0) return false;
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, (mz_uint)index, &st)) return false;
        if (st.m_is_directory || st.m_uncomp_size > kMaxZipEntryBytes) return false;
        size_t size = 0;
        void* mem = mz_zip_reader_extract_to_heap(&zip, (mz_uint)index, &size, 0);
        if (!mem) return false;
        out.assign((const char*)mem, size);
        mz_free(mem);
        return true;
    }
};

bool ParseSharedStrings(const std::string& xml, std::vector<std::string>& out, std::string& err) {
    out.clear();
    size_t pos = 0;
    while (true) {
        size_t si = FindOpenTag(xml, "si", pos);
        if (si == std::string::npos) break;
        size_t gt = FindTagEnd(xml, si);
        if (gt == std::string::npos) break;
        if (xml[gt - 1] == '/') {
            out.push_back("");
            pos = gt + 1;
            continue;
        }
        size_t close = FindCloseTag(xml, "si", gt + 1);
        if (close == std::string::npos) break;
        // Drop phonetic runs so their <t> text is not appended.
        std::string body = xml.substr(gt + 1, close - (gt + 1));
        size_t rp = 0;
        while ((rp = body.find("<rPh", rp)) != std::string::npos) {
            size_t rpe = body.find("</rPh>", rp);
            if (rpe == std::string::npos) break;
            body.erase(rp, rpe + 6 - rp);
        }
        out.push_back(CollectTextRuns(body, 0, body.size()));
        if (out.size() > 2000000) {
            err = "Workbook has too many shared strings.";
            return false;
        }
        pos = close;
    }
    return true;
}

int ColumnFromCellRef(const std::string& ref) {
    int col = 0;
    bool any = false;
    for (char c : ref) {
        if (c >= 'A' && c <= 'Z') {
            col = col * 26 + (c - 'A' + 1);
            any = true;
        } else if (c >= 'a' && c <= 'z') {
            col = col * 26 + (c - 'a' + 1);
            any = true;
        } else {
            break;
        }
        if (col > (int)kMaxColumns + 1) return -1;
    }
    return any ? col - 1 : -1;
}

bool ReadXlsx(const std::vector<uint8_t>& bytes, Table& out, std::string& err) {
    ZipReader zip;
    if (!zip.Init(bytes)) {
        err = "The file is not a valid XLSX (ZIP) workbook.";
        return false;
    }
    std::string workbookXml, relsXml, sharedXml, sheetXml;
    if (!zip.Read("xl/workbook.xml", workbookXml)) {
        err = "XLSX workbook is missing xl/workbook.xml.";
        return false;
    }
    zip.Read("xl/_rels/workbook.xml.rels", relsXml);
    zip.Read("xl/sharedStrings.xml", sharedXml);

    std::string sheetPath;
    size_t sheetPos = FindOpenTag(workbookXml, "sheet", 0);
    if (sheetPos != std::string::npos) {
        size_t gt = FindTagEnd(workbookXml, sheetPos);
        if (gt != std::string::npos) {
            std::string attrs = workbookXml.substr(sheetPos + 6, gt - sheetPos - 6);
            std::string rid = XmlAttr(attrs, "r:id");
            if (rid.empty()) rid = XmlAttr(attrs, "id");
            if (!rid.empty()) {
                size_t rpos = 0;
                while (true) {
                    size_t rel = FindOpenTag(relsXml, "Relationship", rpos);
                    if (rel == std::string::npos) break;
                    size_t rgt = FindTagEnd(relsXml, rel);
                    if (rgt == std::string::npos) break;
                    std::string rattrs = relsXml.substr(rel + 13, rgt - rel - 13);
                    if (XmlAttr(rattrs, "Id") == rid) {
                        std::string target = XmlAttr(rattrs, "Target");
                        if (!target.empty()) {
                            std::string t = target;
                            std::replace(t.begin(), t.end(), '\\', '/');
                            if (!t.empty() && t[0] == '/') {
                                sheetPath = t.substr(1);
                            } else {
                                sheetPath = (std::filesystem::path("xl") / t).lexically_normal().generic_string();
                                if (util::StartsWith(sheetPath, "../")) sheetPath = t;
                            }
                        }
                        break;
                    }
                    rpos = rgt + 1;
                }
            }
        }
    }
    if (sheetPath.empty() || !zip.Read(sheetPath, sheetXml)) {
        sheetPath = "xl/worksheets/sheet1.xml";
        if (!zip.Read(sheetPath, sheetXml)) {
            err = "XLSX workbook does not contain a readable first worksheet.";
            return false;
        }
    }

    std::vector<std::string> shared;
    if (!sharedXml.empty()) {
        if (!ParseSharedStrings(sharedXml, shared, err)) return false;
    }

    std::vector<std::vector<std::string>> raw;
    size_t pos = 0;
    while (true) {
        size_t rowTag = FindOpenTag(sheetXml, "row", pos);
        if (rowTag == std::string::npos) break;
        size_t rowGt = FindTagEnd(sheetXml, rowTag);
        if (rowGt == std::string::npos) break;
        if (sheetXml[rowGt - 1] == '/') {
            pos = rowGt + 1;
            continue;
        }
        size_t rowEnd = FindCloseTag(sheetXml, "row", rowGt + 1);
        if (rowEnd == std::string::npos) break;
        std::vector<std::string> row;
        size_t cp = rowGt + 1;
        int nextCol = 0;
        while (cp < rowEnd) {
            size_t cellTag = FindOpenTag(sheetXml, "c", cp);
            if (cellTag == std::string::npos || cellTag >= rowEnd) break;
            size_t cellGt = FindTagEnd(sheetXml, cellTag);
            if (cellGt == std::string::npos || cellGt >= rowEnd) break;
            std::string attrs = sheetXml.substr(cellTag + 2, cellGt - cellTag - 2);
            bool selfClosing = cellGt > cellTag && sheetXml[cellGt - 1] == '/';
            std::string ref = XmlAttr(attrs, "r");
            std::string type = XmlAttr(attrs, "t");
            int col = ColumnFromCellRef(ref);
            if (col < 0) col = nextCol;
            if (col >= 0 && col < (int)kMaxColumns) {
                if ((int)row.size() <= col) row.resize((size_t)col + 1);
                if (!selfClosing) {
                    size_t cellClose = FindCloseTag(sheetXml, "c", cellGt + 1);
                    if (cellClose == std::string::npos || cellClose > rowEnd) {
                        cp = cellGt + 1;
                        continue;
                    }
                    std::string body = sheetXml.substr(cellGt + 1, cellClose - (cellGt + 1));
                    std::string value;
                    if (type == "inlineStr") {
                        size_t is = FindOpenTag(body, "is", 0);
                        value = is == std::string::npos ? "" : CollectTextRuns(body, is, body.size());
                    } else {
                        size_t vOpen = FindOpenTag(body, "v", 0);
                        if (vOpen != std::string::npos) {
                            size_t vGt = FindTagEnd(body, vOpen);
                            if (vGt != std::string::npos && body[vGt - 1] != '/') {
                                size_t vClose = body.find("</v", vGt + 1);
                                if (vClose != std::string::npos)
                                    value = XmlUnescape(body.substr(vGt + 1, vClose - vGt - 1));
                            }
                        }
                    }
                    if (type == "s") {
                        int64_t idx = -1;
                        if (util::ParseInt64(util::Trim(value), idx) && idx >= 0 && (size_t)idx < shared.size())
                            value = shared[(size_t)idx];
                        else
                            value = "";
                    } else if (type == "b") {
                        value = util::Trim(value) == "1" ? "TRUE" : "FALSE";
                    }
                    if (value.size() > kMaxCellLength) value.resize(kMaxCellLength);
                    row[(size_t)col] = value;
                    cp = cellClose;
                } else {
                    cp = cellGt + 1;
                }
            } else {
                if (selfClosing) {
                    cp = cellGt + 1;
                } else {
                    size_t cellClose = FindCloseTag(sheetXml, "c", cellGt + 1);
                    cp = cellClose == std::string::npos ? cellGt + 1 : cellClose;
                }
            }
            nextCol = col + 1;
        }
        raw.push_back(std::move(row));
        if (raw.size() > kMaxRows + 1000) {
            err = "The worksheet has too many rows.";
            return false;
        }
        pos = rowEnd;
    }
    if (!FinishTable(raw, out, err)) return false;
    out.format = "XLSX";
    return true;
}

// ---------------------------------------------------------------------------
// XLS (BIFF8 via libxls)
// ---------------------------------------------------------------------------
bool ReadXls(const std::vector<uint8_t>& bytes, Table& out, std::string& err) {
    xls::xls_error_t xerr = xls::LIBXLS_OK;
    xls::xlsWorkBook* wb = xls::xls_open_buffer(bytes.data(), bytes.size(), "UTF-8", &xerr);
    if (!wb || xerr != xls::LIBXLS_OK) {
        if (wb) xls::xls_close_WB(wb);
        const char* msg = xls::xls_getError(xerr);
        err = std::string("Cannot open XLS workbook: ") + (msg ? msg : "unknown error");
        return false;
    }
    xls::xlsWorkSheet* ws = xls::xls_getWorkSheet(wb, 0);
    if (!ws) {
        xls::xls_close_WB(wb);
        err = "XLS workbook contains no worksheet.";
        return false;
    }
    xerr = xls::xls_parseWorkSheet(ws);
    if (xerr != xls::LIBXLS_OK) {
        xls::xls_close_WS(ws);
        xls::xls_close_WB(wb);
        err = std::string("Cannot parse XLS worksheet: ") + (xls::xls_getError(xerr) ? xls::xls_getError(xerr) : "error");
        return false;
    }
    std::vector<std::vector<std::string>> raw;
    WORD lastRow = ws->rows.lastrow;
    WORD lastCol = ws->rows.lastcol;
    if (lastCol >= kMaxColumns) lastCol = (WORD)(kMaxColumns - 1);
    bool ok = true;
    for (DWORD r = 0; r <= lastRow; ++r) {
        if (raw.size() > kMaxRows + 1000) {
            err = "The worksheet has too many rows.";
            ok = false;
            break;
        }
        std::vector<std::string> row;
        for (DWORD c = 0; c <= lastCol; ++c) {
            xls::xlsCell* cell = xls::xls_cell(ws, (WORD)r, (WORD)c);
            std::string value;
            if (cell && cell->str) {
                value = cell->str;
                if (value.size() > kMaxCellLength) value.resize(kMaxCellLength);
            }
            row.push_back(std::move(value));
        }
        raw.push_back(std::move(row));
    }
    xls::xls_close_WS(ws);
    xls::xls_close_WB(wb);
    if (!ok) return false;
    if (!FinishTable(raw, out, err)) return false;
    out.format = "XLS";
    return true;
}

bool HasMagic(const std::vector<uint8_t>& b, std::initializer_list<uint8_t> magic) {
    if (b.size() < magic.size()) return false;
    size_t i = 0;
    for (uint8_t m : magic) {
        if (b[i++] != m) return false;
    }
    return true;
}

}  // namespace

bool ParseCsv(const std::string& text, Table& out, std::string& err) {
    std::string norm = text;
    if (norm.size() >= 3 && (uint8_t)norm[0] == 0xEF && (uint8_t)norm[1] == 0xBB && (uint8_t)norm[2] == 0xBF)
        norm.erase(0, 3);
    char delim = DetectDelimiter(norm);
    std::vector<std::vector<std::string>> raw;
    if (!ParseCsvWithDelimiter(norm, delim, raw)) {
        err = "CSV has an unterminated quoted field.";
        return false;
    }
    if (!FinishTable(raw, out, err)) return false;
    out.format = "CSV";
    return true;
}

bool LoadTableFromBytes(const std::vector<uint8_t>& bytes, const std::wstring& extensionLower, Table& out, std::string& err) {
    if (bytes.empty()) {
        err = "The file is empty.";
        return false;
    }
    if (HasMagic(bytes, {'P', 'K', 0x03, 0x04}) || HasMagic(bytes, {'P', 'K', 0x05, 0x06}) ||
        HasMagic(bytes, {'P', 'K', 0x07, 0x08})) {
        return ReadXlsx(bytes, out, err);
    }
    if (HasMagic(bytes, {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1})) {
        return ReadXls(bytes, out, err);
    }
    if (extensionLower == L".xlsx" || extensionLower == L".xlsm") {
        err = "The file has an Excel extension but is not a valid XLSX/ZIP workbook.";
        return false;
    }
    // Text formats: CSV/TSV, or text-based files that use .xls as an extension.
    std::string text = NormalizeText(bytes);
    // Reject binary content outright.
    size_t sample = std::min<size_t>(text.size(), 4096);
    size_t nul = 0;
    for (size_t i = 0; i < sample; ++i)
        if (text[i] == '\0') ++nul;
    if (nul > 0) {
        err = extensionLower == L".xls" ? "The file is not a valid XLS (OLE/BIFF) workbook." : "The file is not a readable text/CSV file.";
        return false;
    }
    return ParseCsv(text, out, err);
}

bool LoadTable(const std::wstring& path, Table& out, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!util::ReadFileBytes(path, bytes, err)) return false;
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    return LoadTableFromBytes(bytes, ext, out, err);
}

}  // namespace spreadsheet
