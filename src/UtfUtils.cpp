#include "UtfUtils.h"

#include <algorithm>
#include <cstring>

namespace utf {

namespace {

uint32_t decodeUtf8(std::string_view s, size_t& i) {
    const unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80) {
        ++i;
        return c0;
    }
    if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        if ((c1 & 0xC0) == 0x80) {
            i += 2;
            return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
        }
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
            i += 3;
            return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
        }
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
            i += 4;
            return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
        }
    }
    ++i;
    return 0xFFFDu;
}

void encodeUtf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        encodeUtf8(0xFFFDu, out);
    }
}

} // namespace

std::string utf16ToUtf8(const WCHAR* s, size_t len) {
    if (!s || len == 0) return {};
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ) {
        uint32_t w1 = s[i++];
        if (w1 >= 0xD800u && w1 <= 0xDBFFu && i < len) {
            uint32_t w2 = s[i];
            if (w2 >= 0xDC00u && w2 <= 0xDFFFu) {
                ++i;
                uint32_t cp = 0x10000u + (((w1 - 0xD800u) << 10) | (w2 - 0xDC00u));
                encodeUtf8(cp, out);
                continue;
            }
        }
        encodeUtf8(w1, out);
    }
    return out;
}

std::string utf16ToUtf8(const WCHAR* s) {
    if (!s) return {};
    size_t len = 0;
    while (s[len] != 0) ++len;
    return utf16ToUtf8(s, len);
}

std::u16string utf8ToUtf16(std::string_view s) {
    std::u16string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ) {
        uint32_t cp = decodeUtf8(s, i);
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            cp -= 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
        }
    }
    return out;
}

void copyUtf8ToUtf16Buf(std::string_view src, WCHAR* dst, size_t dstCap) {
    if (!dst || dstCap == 0) return;
    const std::u16string u16 = utf8ToUtf16(src);
    const size_t n = std::min(u16.size(), dstCap - 1);
    for (size_t i = 0; i < n; ++i)
        dst[i] = static_cast<WCHAR>(u16[i]);
    dst[n] = 0;
}

void copyUtf8ToAnsiBuf(std::string_view src, char* dst, size_t dstCap) {
    if (!dst || dstCap == 0) return;
    const size_t n = std::min(src.size(), dstCap - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

std::string wideToUtf8(const wchar_t* s, size_t len) {
    if (!s || len == 0) return {};
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        encodeUtf8(static_cast<uint32_t>(s[i]), out);
    }
    return out;
}

std::string wideToUtf8(const wchar_t* s) {
    if (!s) return {};
    return wideToUtf8(s, std::wcslen(s));
}

std::wstring utf8ToWide(std::string_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ) {
        out.push_back(static_cast<wchar_t>(decodeUtf8(s, i)));
    }
    return out;
}

std::vector<std::string> parseDoubleNullUtf8(const char* list) {
    std::vector<std::string> out;
    if (!list) return out;
    const char* p = list;
    while (*p != '\0') {
        std::string item(p);
        p += item.size() + 1;
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<std::string> parseDoubleNullUtf16(const WCHAR* list) {
    std::vector<std::string> out;
    if (!list) return out;
    const WCHAR* p = list;
    while (*p != 0) {
        size_t len = 0;
        while (p[len] != 0) ++len;
        out.push_back(utf16ToUtf8(p, len));
        p += len + 1;
    }
    return out;
}

std::string normalizeArchivePath(std::string_view path) {
    // Split on '/' or '\' and drop empty, "." and ".." segments to prevent path traversal.
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && (path[i] == '/' || path[i] == '\\')) ++i;
        size_t start = i;
        while (i < path.size() && path[i] != '/' && path[i] != '\\') ++i;
        if (i == start) break;
        std::string_view seg = path.substr(start, i - start);
        if (seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
            continue;
        }
        parts.emplace_back(seg);
    }
    std::string out;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.push_back('/');
        out += parts[k];
    }
    return out;
}

std::string joinArchivePath(std::string_view subPath, std::string_view relPath) {
    std::string a = normalizeArchivePath(subPath);
    std::string b = normalizeArchivePath(relPath);
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a + "/" + b;
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool wildcardMatch(std::string_view pattern, std::string_view text) {
    size_t pi = 0, ti = 0;
    size_t starIdx = std::string_view::npos;
    size_t matchIdx = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            starIdx = pi++;
            matchIdx = ti;
        } else if (starIdx != std::string_view::npos) {
            pi = starIdx + 1;
            ti = ++matchIdx;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

namespace {
constexpr uint64_t kWindowsTicksPerSec = 10000000ULL;
constexpr uint64_t kEpochDiffSecs      = 11644473600ULL; // 1601-01-01 to 1970-01-01
} // namespace

std::time_t fileTimeToUnixTime(const sz::FILETIME& ft) {
    uint64_t ticks = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    if (ticks < kEpochDiffSecs * kWindowsTicksPerSec) return 0;
    return static_cast<std::time_t>(ticks / kWindowsTicksPerSec - kEpochDiffSecs);
}

struct timespec fileTimeToTimespec(const sz::FILETIME& ft) {
    struct timespec ts{0, 0};
    uint64_t ticks = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    if (ticks < kEpochDiffSecs * kWindowsTicksPerSec) return ts;
    uint64_t unixTicks = ticks - kEpochDiffSecs * kWindowsTicksPerSec;
    ts.tv_sec  = static_cast<std::time_t>(unixTicks / kWindowsTicksPerSec);
    ts.tv_nsec = static_cast<long>((unixTicks % kWindowsTicksPerSec) * 100ULL);
    return ts;
}

int32_t fileTimeToDosTime(const sz::FILETIME& ft) {
    std::time_t t = fileTimeToUnixTime(ft);
    if (t <= 0) return 0;
    std::tm tm{};
    if (!localtime_r(&t, &tm)) return 0;
    int year = tm.tm_year + 1900;
    if (year < 1980) year = 1980;
    if (year > 2107) year = 2107;
    uint32_t dos =
        (static_cast<uint32_t>(year - 1980) << 25) |
        (static_cast<uint32_t>(tm.tm_mon + 1) << 21) |
        (static_cast<uint32_t>(tm.tm_mday) << 16) |
        (static_cast<uint32_t>(tm.tm_hour) << 11) |
        (static_cast<uint32_t>(tm.tm_min) << 5) |
        (static_cast<uint32_t>(tm.tm_sec / 2));
    return static_cast<int32_t>(dos);
}

sz::FILETIME unixTimeToFileTime(std::time_t t, long nsec) {
    if (t < 0) t = 0;
    uint64_t ticks = (static_cast<uint64_t>(t) + kEpochDiffSecs) * kWindowsTicksPerSec
                   + static_cast<uint64_t>(nsec / 100);
    sz::FILETIME ft{};
    ft.dwLowDateTime  = static_cast<uint32_t>(ticks & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<uint32_t>(ticks >> 32);
    return ft;
}

void secureZero(std::string& s) {
    if (!s.empty()) {
        volatile char* p = s.data();
        for (size_t i = 0; i < s.size(); ++i) p[i] = 0;
    }
    s.clear();
}

} // namespace utf
