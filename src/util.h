#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace util {

std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& wide);

std::string Trim(const std::string& s);
std::string ToLower(std::string s);
std::string ToUpper(std::string s);
bool StartsWith(const std::string& s, const std::string& prefix);
bool EndsWith(const std::string& s, const std::string& suffix);
bool IEquals(const std::string& a, const std::string& b);
std::vector<std::string> Split(const std::string& s, char delim);
std::string Join(const std::vector<std::string>& parts, const std::string& sep);
std::string ReplaceAll(std::string s, const std::string& from, const std::string& to);

bool IsHex(const std::string& s);
std::string HexEncode(const uint8_t* data, size_t len);
std::string HexEncode(const std::vector<uint8_t>& data);
bool HexDecode(const std::string& hex, std::vector<uint8_t>& out);
std::string Base64Encode(const std::vector<uint8_t>& data);
bool Base64Decode(const std::string& text, std::vector<uint8_t>& out);

// Exact BTC <-> satoshi conversions (no floating point).
// Displayed amounts omit trailing fractional zeros: 100000 sats -> "0.001", 0 -> "0".
std::string FormatBtc(int64_t sats);
std::string FormatBtcGrouped(int64_t sats);
// Formats a decimal value with at most maxDecimals places and no trailing fractional zeros.
std::string FormatDecimal(double value, int maxDecimals);
bool ParseBtcToSats(const std::string& text, int64_t& outSats, std::string& err);
bool ParseInt64(const std::string& text, int64_t& out);

int64_t NowUnixSeconds();
std::string FormatLocalTime(int64_t unixSeconds, const char* fmt);
std::string FormatUtcTime(int64_t unixSeconds, const char* fmt);
std::string Shorten(const std::string& s, size_t head, size_t tail);

// Filesystem helpers.
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, std::string& err);
bool ReadFileText(const std::wstring& path, std::string& out, std::string& err);
bool WriteFileBytesAtomic(const std::wstring& path, const std::vector<uint8_t>& data, std::string& err);
bool EnsureDirectory(const std::wstring& path, std::string& err);
bool FileExists(const std::wstring& path);
std::wstring GetEnvWide(const wchar_t* name);
std::wstring ExecutableDirectory();
std::wstring CurrentDirectory();
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
std::wstring ParentPath(const std::wstring& path);
std::string FileNameUtf8(const std::wstring& path);

void SecureZero(std::string& s);
void SecureZero(void* data, size_t len);
inline void SecureZero(std::vector<uint8_t>& v) {
    if (!v.empty()) {
        SecureZero(v.data(), v.size());
        v.clear();
    }
}
std::string EscapeJsonPointerless(const std::string& s);

}  // namespace util
