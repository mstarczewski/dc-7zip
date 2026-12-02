#pragma once

#include "SevenZipAbi.h"
#include "wcxplugin.h"

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace utf {

// UTF-8 <-> UTF-16LE (Double Commander *W functions)
std::string utf16ToUtf8(const WCHAR* s);
std::string utf16ToUtf8(const WCHAR* s, size_t len);
std::u16string utf8ToUtf16(std::string_view s);
void copyUtf8ToUtf16Buf(std::string_view src, WCHAR* dst, size_t dstCap);
void copyUtf8ToAnsiBuf(std::string_view src, char* dst, size_t dstCap);

// UTF-8 <-> UTF-32 (Linux 7z.so wchar_t / OLECHAR)
std::string wideToUtf8(const wchar_t* s, size_t len);
std::string wideToUtf8(const wchar_t* s);
std::wstring utf8ToWide(std::string_view s);

// Parse Double Commander's double-NUL-terminated string lists (AddList / DeleteList)
std::vector<std::string> parseDoubleNullUtf8(const char* list);
std::vector<std::string> parseDoubleNullUtf16(const WCHAR* list);

// Path normalization helpers
std::string normalizeArchivePath(std::string_view path);
std::string joinArchivePath(std::string_view subPath, std::string_view relPath);
std::string toLowerAscii(std::string_view s);
bool wildcardMatch(std::string_view pattern, std::string_view text);

// Timestamps: Windows FILETIME <-> timespec / time_t / DOS time (used in tHeaderData*)
int32_t fileTimeToDosTime(const sz::FILETIME& ft);
std::time_t fileTimeToUnixTime(const sz::FILETIME& ft);
struct timespec fileTimeToTimespec(const sz::FILETIME& ft);
sz::FILETIME unixTimeToFileTime(std::time_t t, long nsec = 0);

// Securely zero a std::string's buffer before releasing
void secureZero(std::string& s);

} // namespace utf
