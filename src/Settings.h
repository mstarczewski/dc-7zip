#pragma once

#include <ctime>
#include <string>

struct Dc7ZipConfig {
    std::string libraryPath;             // Empty = auto-detect (/usr/lib/7zip/7z.so, ...)
    int compressionLevel = 5;            // 0 (Store) .. 9 (Ultra)
    std::string method7z = "LZMA2";      // LZMA2, LZMA, PPMd, BZip2, Deflate, Copy
    std::string methodZip = "Deflate";   // Deflate, Deflate64, BZip2, LZMA, Copy
    std::string dictSize;                // Empty = Auto; e.g. "16m", "32m", "64m", "128m", "256m"
    int wordSize = 0;                    // 0 = Auto; else 16, 32, 64, 128, 273 (fb=)
    std::string solidBlockSize;          // Empty = Auto (solid); "off", "16m", "64m", "256m", "1g", "4g", "on"
    bool compressHeaders = true;         // hc=on/off for 7z
    bool executableFilters = true;       // f=on/off (BCJ/BCJ2) for 7z
    bool followSymlinks = false;         // false = store link; true = pack target file
    bool storeAllTimestamps = false;     // false = mtime only; true = mtime + ctime + atime
    std::string excludePatterns;         // Semicolon-separated patterns, e.g. ".git;*.tmp;node_modules"
    std::string customParams;            // Space-separated 7-Zip properties, e.g. "lc=4 lp=0"
    bool encryptHeaders = true;          // -mhe=on when encrypting 7z
    std::string zipEncryption = "AES256";// AES256 or ZipCrypto
    int threads = 0;                     // 0 = auto
    int passwordCacheTtlSec = 600;       // 10 minutes; 0 = disabled
    bool rememberPasswordDefault = true; // Default state of "Remember password" checkbox
    bool preservePosixAttrs = true;      // Preserve Unix mode bits on extract & pack
};

class Settings {
public:
    static Settings& instance();

    void setIniPath(const std::string& path);
    std::string iniPath() const;

    Dc7ZipConfig load() const;
    bool save(const Dc7ZipConfig& cfg) const;

private:
    Settings() = default;
    mutable std::string iniPath_;
    mutable bool cacheValid_ = false;
    mutable std::time_t cachedMtimeSec_ = 0;
    mutable long cachedMtimeNsec_ = 0;
    mutable off_t cachedSize_ = 0;
    mutable Dc7ZipConfig cachedCfg_;
};
