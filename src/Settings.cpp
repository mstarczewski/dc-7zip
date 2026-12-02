#include "Settings.h"

#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace {

std::mutex gSettingsMutex;

std::string trim(std::string s) {
    auto notSpace = [](unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

bool parseBool(const std::string& v, bool fallback) {
    if (v == "1" || v == "true" || v == "TRUE" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "FALSE" || v == "no" || v == "off") return false;
    return fallback;
}

int parseInt(const std::string& v, int fallback, int minV, int maxV) {
    try {
        int x = std::stoi(v);
        return std::clamp(x, minV, maxV);
    } catch (...) {
        return fallback;
    }
}

std::string defaultConfigPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return (std::filesystem::path(xdg) / "doublecmd" / "dc7zip.ini").string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (std::filesystem::path(home) / ".config" / "doublecmd" / "dc7zip.ini").string();
    }
    return "/tmp/dc7zip.ini";
}

} // namespace

Settings& Settings::instance() {
    static Settings s;
    return s;
}

void Settings::setIniPath(const std::string& path) {
    std::lock_guard<std::mutex> lk(gSettingsMutex);
    if (iniPath_ != path) {
        iniPath_ = path;
        cacheValid_ = false;
    }
}

std::string Settings::iniPath() const {
    std::lock_guard<std::mutex> lk(gSettingsMutex);
    if (!iniPath_.empty()) return iniPath_;
    return defaultConfigPath();
}

Dc7ZipConfig Settings::load() const {
    std::lock_guard<std::mutex> lk(gSettingsMutex);
    const std::string path = iniPath_.empty() ? defaultConfigPath() : iniPath_;

    struct stat st{};
    const bool exists = (::stat(path.c_str(), &st) == 0);
    if (cacheValid_) {
        if (!exists && cachedMtimeSec_ == 0 && cachedSize_ == 0) return cachedCfg_;
        if (exists && st.st_mtim.tv_sec == cachedMtimeSec_ &&
            st.st_mtim.tv_nsec == cachedMtimeNsec_ && st.st_size == cachedSize_) {
            return cachedCfg_;
        }
    }

    Dc7ZipConfig cfg;
    if (exists) {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            line = trim(std::move(line));
            if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = trim(line.substr(0, eq));
            const std::string val = trim(line.substr(eq + 1));

            if (key == "library_path") cfg.libraryPath = val;
            else if (key == "compression_level") cfg.compressionLevel = parseInt(val, 5, 0, 9);
            else if (key == "method_7z" && !val.empty()) cfg.method7z = val;
            else if (key == "method_zip" && !val.empty()) cfg.methodZip = val;
            else if (key == "dict_size") cfg.dictSize = val;
            else if (key == "word_size") cfg.wordSize = parseInt(val, 0, 0, 273);
            else if (key == "solid_block_size") cfg.solidBlockSize = val;
            else if (key == "solid") {
                // Backward compatibility with legacy boolean solid=0/1 key
                if (cfg.solidBlockSize.empty()) {
                    cfg.solidBlockSize = parseBool(val, true) ? "" : "off";
                }
            }
            else if (key == "compress_headers") cfg.compressHeaders = parseBool(val, true);
            else if (key == "executable_filters") cfg.executableFilters = parseBool(val, true);
            else if (key == "follow_symlinks") cfg.followSymlinks = parseBool(val, false);
            else if (key == "store_all_timestamps") cfg.storeAllTimestamps = parseBool(val, false);
            else if (key == "exclude_patterns") cfg.excludePatterns = val;
            else if (key == "custom_params") cfg.customParams = val;
            else if (key == "encrypt_headers") cfg.encryptHeaders = parseBool(val, true);
            else if (key == "zip_encryption" && !val.empty()) cfg.zipEncryption = val;
            else if (key == "threads") cfg.threads = parseInt(val, 0, 0, 256);
            else if (key == "password_cache_ttl_sec") cfg.passwordCacheTtlSec = parseInt(val, 600, 0, 86400);
            else if (key == "remember_password_default") cfg.rememberPasswordDefault = parseBool(val, true);
            else if (key == "preserve_posix_attrs") cfg.preservePosixAttrs = parseBool(val, true);
        }
    }

    cachedCfg_ = cfg;
    cachedMtimeSec_ = exists ? st.st_mtim.tv_sec : 0;
    cachedMtimeNsec_ = exists ? st.st_mtim.tv_nsec : 0;
    cachedSize_ = exists ? st.st_size : 0;
    cacheValid_ = true;
    return cfg;
}

bool Settings::save(const Dc7ZipConfig& cfg) const {
    std::lock_guard<std::mutex> lk(gSettingsMutex);
    const std::string path = iniPath_.empty() ? defaultConfigPath() : iniPath_;
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "[dc7zip]\n"
        << "library_path=" << cfg.libraryPath << "\n"
        << "compression_level=" << cfg.compressionLevel << "\n"
        << "method_7z=" << cfg.method7z << "\n"
        << "method_zip=" << cfg.methodZip << "\n"
        << "dict_size=" << cfg.dictSize << "\n"
        << "word_size=" << cfg.wordSize << "\n"
        << "solid_block_size=" << cfg.solidBlockSize << "\n"
        << "compress_headers=" << (cfg.compressHeaders ? "1" : "0") << "\n"
        << "executable_filters=" << (cfg.executableFilters ? "1" : "0") << "\n"
        << "follow_symlinks=" << (cfg.followSymlinks ? "1" : "0") << "\n"
        << "store_all_timestamps=" << (cfg.storeAllTimestamps ? "1" : "0") << "\n"
        << "exclude_patterns=" << cfg.excludePatterns << "\n"
        << "custom_params=" << cfg.customParams << "\n"
        << "encrypt_headers=" << (cfg.encryptHeaders ? "1" : "0") << "\n"
        << "zip_encryption=" << cfg.zipEncryption << "\n"
        << "threads=" << cfg.threads << "\n"
        << "password_cache_ttl_sec=" << cfg.passwordCacheTtlSec << "\n"
        << "remember_password_default=" << (cfg.rememberPasswordDefault ? "1" : "0") << "\n"
        << "preserve_posix_attrs=" << (cfg.preservePosixAttrs ? "1" : "0") << "\n";
    out.flush();
    bool ok = out.good();
    out.close();

    struct stat st{};
    const bool statOk = (::stat(path.c_str(), &st) == 0);
    cachedCfg_ = cfg;
    cachedMtimeSec_ = statOk ? st.st_mtim.tv_sec : 0;
    cachedMtimeNsec_ = statOk ? st.st_mtim.tv_nsec : 0;
    cachedSize_ = statOk ? st.st_size : 0;
    cacheValid_ = ok;
    return ok;
}
