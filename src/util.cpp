#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "util.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace util {

std::wstring Widen(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (n <= 0) {
        // Fall back to the active code page so legacy CSV files still display.
        n = MultiByteToWideChar(CP_ACP, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
        if (n <= 0) return L"";
        std::wstring out((size_t)n, L'\0');
        MultiByteToWideChar(CP_ACP, 0, utf8.data(), (int)utf8.size(), out.data(), n);
        return out;
    }
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), out.data(), n);
    return out;
}

std::string Narrow(const std::wstring& wide) {
    if (wide.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), out.data(), n, nullptr, nullptr);
    return out;
}

static bool IsSpace(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace((unsigned char)s[a])) ++a;
    while (b > a && IsSpace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string ToLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string ToUpper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool IEquals(const std::string& a, const std::string& b) {
    return ToLower(a) == ToLower(b);
}

std::vector<std::string> Split(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == delim) {
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

std::string Join(const std::vector<std::string>& parts, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

static int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool IsHex(const std::string& s) {
    if (s.size() % 2 != 0) return false;
    for (char c : s)
        if (HexVal(c) < 0) return false;
    return true;
}

std::string HexEncode(const uint8_t* data, size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[2 * i] = digits[data[i] >> 4];
        out[2 * i + 1] = digits[data[i] & 15];
    }
    return out;
}

std::string HexEncode(const std::vector<uint8_t>& data) { return HexEncode(data.data(), data.size()); }

bool HexDecode(const std::string& hex, std::vector<uint8_t>& out) {
    if (hex.size() % 2 != 0) return false;
    out.clear();
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = HexVal(hex[i]), lo = HexVal(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back((uint8_t)((hi << 4) | lo));
    }
    return true;
}

std::string Base64Encode(const std::vector<uint8_t>& data) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= data.size()) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
        i += 3;
    }
    size_t rem = data.size() - i;
    if (rem == 1) {
        uint32_t v = (uint32_t)data[i] << 16;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out += "==";
    } else if (rem == 2) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

bool Base64Decode(const std::string& text, std::vector<uint8_t>& out) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    int buf = 0, bits = 0;
    for (unsigned char c : text) {
        if (c == '=' || IsSpace(c)) continue;
        int v = val(c);
        if (v < 0) return false;
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)((buf >> bits) & 0xFF));
        }
    }
    return true;
}

static std::string StripTrailingFractionZeros(std::string s) {
    size_t dot = s.find('.');
    if (dot == std::string::npos) return s;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    return s;
}

std::string FormatBtc(int64_t sats) {
    bool neg = sats < 0;
    uint64_t v = neg ? (uint64_t)(-(sats + 1)) + 1 : (uint64_t)sats;
    uint64_t whole = v / 100000000ULL;
    uint64_t frac = v % 100000000ULL;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s%llu.%08llu", neg ? "-" : "", (unsigned long long)whole,
                  (unsigned long long)frac);
    return StripTrailingFractionZeros(buf);
}

std::string FormatDecimal(double value, int maxDecimals) {
    if (maxDecimals < 0) maxDecimals = 0;
    if (maxDecimals > 9) maxDecimals = 9;
    if (!std::isfinite(value)) return "0";
    char fmt[16];
    std::snprintf(fmt, sizeof(fmt), "%%.%df", maxDecimals);
    char buf[96];
    std::snprintf(buf, sizeof(buf), fmt, value);
    return StripTrailingFractionZeros(buf);
}

std::string FormatBtcGrouped(int64_t sats) {
    std::string plain = FormatBtc(sats);
    bool neg = !plain.empty() && plain[0] == '-';
    std::string body = neg ? plain.substr(1) : plain;
    size_t dot = body.find('.');
    std::string whole = body.substr(0, dot);
    std::string frac = dot == std::string::npos ? "" : body.substr(dot);
    std::string grouped;
    for (size_t i = 0; i < whole.size(); ++i) {
        if (i && (whole.size() - i) % 3 == 0) grouped.push_back(',');
        grouped.push_back(whole[i]);
    }
    return (neg ? "-" : "") + grouped + frac;
}

bool ParseBtcToSats(const std::string& text, int64_t& outSats, std::string& err) {
    const int64_t kMaxSats = 21000000LL * 100000000LL;
    std::string s = Trim(text);
    if (s.empty()) {
        err = "Amount is required.";
        return false;
    }
    if (s[0] == '+' ) s.erase(s.begin());
    if (s.empty() || s[0] == '-') {
        err = "Amount cannot be negative.";
        return false;
    }
    // Allow thousands separators (e.g. 0.001, or 1,000.5) but not spaces inside.
    std::string clean;
    for (char c : s) {
        if (c == ',') continue;
        if (IsSpace((unsigned char)c)) {
            err = "Amount contains spaces.";
            return false;
        }
        clean.push_back(c);
    }
    size_t dot = clean.find('.');
    if (dot != std::string::npos && clean.find('.', dot + 1) != std::string::npos) {
        err = "Amount has more than one decimal point.";
        return false;
    }
    std::string whole = dot == std::string::npos ? clean : clean.substr(0, dot);
    std::string frac = dot == std::string::npos ? "" : clean.substr(dot + 1);
    if (whole.empty() && frac.empty()) {
        err = "Amount is not a valid number.";
        return false;
    }
    if (frac.size() > 8) {
        err = "Bitcoin amounts support at most 8 decimal places.";
        return false;
    }
    for (char c : whole)
        if (c < '0' || c > '9') {
            err = "Amount is not a valid number.";
            return false;
        }
    for (char c : frac)
        if (c < '0' || c > '9') {
            err = "Amount is not a valid number.";
            return false;
        }
    int64_t wholeVal = 0;
    for (char c : whole) {
        int d = c - '0';
        if (wholeVal > (kMaxSats / 100000000LL - d) / 10) {
            err = "Amount is too large.";
            return false;
        }
        wholeVal = wholeVal * 10 + d;
    }
    int64_t fracVal = 0;
    for (size_t i = 0; i < 8; ++i) {
        int d = i < frac.size() ? frac[i] - '0' : 0;
        fracVal = fracVal * 10 + d;
    }
    int64_t total = wholeVal * 100000000LL + fracVal;
    if (total > kMaxSats) {
        err = "Amount exceeds the 21 million BTC supply.";
        return false;
    }
    outSats = total;
    return true;
}

bool ParseInt64(const std::string& text, int64_t& out) {
    std::string s = Trim(text);
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-' || s[0] == '+') {
        neg = s[0] == '-';
        i = 1;
        if (i == s.size()) return false;
    }
    int64_t v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        int d = s[i] - '0';
        if (v > (INT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    out = neg ? -v : v;
    return true;
}

int64_t NowUnixSeconds() { return (int64_t)std::time(nullptr); }

std::string FormatLocalTime(int64_t unixSeconds, const char* fmt) {
    std::time_t t = (std::time_t)unixSeconds;
    struct tm tmv;
    localtime_s(&tmv, &t);
    char buf[128];
    std::strftime(buf, sizeof(buf), fmt, &tmv);
    return buf;
}

std::string FormatUtcTime(int64_t unixSeconds, const char* fmt) {
    std::time_t t = (std::time_t)unixSeconds;
    struct tm tmv;
    gmtime_s(&tmv, &t);
    char buf[128];
    std::strftime(buf, sizeof(buf), fmt, &tmv);
    return buf;
}

std::string Shorten(const std::string& s, size_t head, size_t tail) {
    if (s.size() <= head + tail + 1) return s;
    return s.substr(0, head) + "\xE2\x80\xA6" + s.substr(s.size() - tail);
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, std::string& err) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "Cannot open file (Windows error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size)) {
        err = "Cannot determine file size.";
        CloseHandle(h);
        return false;
    }
    if (size.QuadPart < 0 || size.QuadPart > (LONGLONG)256 * 1024 * 1024) {
        err = "File is too large (maximum 256 MB).";
        CloseHandle(h);
        return false;
    }
    out.resize((size_t)size.QuadPart);
    size_t done = 0;
    while (done < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - done, 1u << 20);
        DWORD read = 0;
        if (!ReadFile(h, out.data() + done, chunk, &read, nullptr)) {
            err = "Failed to read file (Windows error " + std::to_string(GetLastError()) + ").";
            CloseHandle(h);
            return false;
        }
        if (read == 0) break;
        done += read;
    }
    out.resize(done);
    CloseHandle(h);
    return true;
}

bool ReadFileText(const std::wstring& path, std::string& out, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, err)) return false;
    out.assign(bytes.begin(), bytes.end());
    return true;
}

bool WriteFileBytesAtomic(const std::wstring& path, const std::vector<uint8_t>& data, std::string& err) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "Cannot create file (Windows error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    size_t done = 0;
    bool ok = true;
    while (done < data.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(data.size() - done, 1u << 20);
        DWORD written = 0;
        if (!WriteFile(h, data.data() + done, chunk, &written, nullptr) || written == 0) {
            err = "Failed to write file (Windows error " + std::to_string(GetLastError()) + ").";
            ok = false;
            break;
        }
        done += written;
    }
    if (ok) FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        err = "Failed to replace file (Windows error " + std::to_string(GetLastError()) + ").";
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool EnsureDirectory(const std::wstring& path, std::string& err) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path), ec);
    if (ec) {
        err = "Cannot create directory: " + ec.message();
        return false;
    }
    return true;
}

bool FileExists(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring GetEnvWide(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return L"";
    std::wstring out(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, out.data(), n);
    out.resize(got);
    return out;
}

std::wstring ExecutableDirectory() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n == 0) return L"";
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    return ParentPath(buf);
}

std::wstring CurrentDirectory() {
    DWORD n = GetCurrentDirectoryW(0, nullptr);
    if (n == 0) return L"";
    std::wstring out(n, L'\0');
    DWORD got = GetCurrentDirectoryW(n, out.data());
    out.resize(got);
    return out;
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (b.size() >= 2 && b[1] == L':') return b;
    if (std::filesystem::path(b).is_absolute()) return b;
    std::filesystem::path p(a);
    p /= b;
    return p.lexically_normal().wstring();
}

std::wstring ParentPath(const std::wstring& path) {
    std::filesystem::path p(path);
    return p.parent_path().wstring();
}

std::string FileNameUtf8(const std::wstring& path) {
    return Narrow(std::filesystem::path(path).filename().wstring());
}

void SecureZero(std::string& s) {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

void SecureZero(void* data, size_t len) {
    if (data && len) SecureZeroMemory(data, len);
}

std::string EscapeJsonPointerless(const std::string& s) { return s; }

}  // namespace util
