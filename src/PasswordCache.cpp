#include "PasswordCache.h"
#include "ConfigDialog.h"
#include "Settings.h"
#include "UtfUtils.h"

#include <array>
#include <cstring>
#include <filesystem>

PasswordCache& PasswordCache::instance() {
    static PasswordCache cache;
    return cache;
}

PasswordCache::~PasswordCache() {
    clearAll();
}

void PasswordCache::setStartupInfo(const tExtensionStartupInfo* info) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!info) {
        hasStartupInfo_ = false;
        return;
    }
    const size_t copyBytes = std::min<size_t>(info->StructSize, sizeof(startupInfo_));
    std::memset(&startupInfo_, 0, sizeof(startupInfo_));
    std::memcpy(&startupInfo_, info, copyBytes);
    hasStartupInfo_ = true;
}

bool PasswordCache::hasStartupInfo() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return hasStartupInfo_;
}

const tExtensionStartupInfo* PasswordCache::startupInfo() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return hasStartupInfo_ ? &startupInfo_ : nullptr;
}

void PasswordCache::setCustomPrompt(PromptFn fn) {
    std::lock_guard<std::mutex> lk(mutex_);
    customPrompt_ = std::move(fn);
}

std::string PasswordCache::canonicalKey(const std::string& archivePath) {
    std::error_code ec;
    auto p = std::filesystem::weakly_canonical(std::filesystem::path(archivePath), ec);
    if (!ec) return p.string();
    return archivePath;
}

std::optional<std::string> PasswordCache::get(const std::string& archivePath) {
    const int ttl = Settings::instance().load().passwordCacheTtlSec;
    if (ttl <= 0) return std::nullopt;

    const std::string key = canonicalKey(archivePath);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) return std::nullopt;

    const auto age = std::chrono::steady_clock::now() - it->second.storedAt;
    if (std::chrono::duration_cast<std::chrono::seconds>(age).count() > ttl) {
        utf::secureZero(it->second.password);
        entries_.erase(it);
        return std::nullopt;
    }
    return it->second.password;
}

void PasswordCache::put(const std::string& archivePath, const std::string& password) {
    const int ttl = Settings::instance().load().passwordCacheTtlSec;
    if (ttl <= 0 || password.empty()) return;

    const std::string key = canonicalKey(archivePath);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        utf::secureZero(it->second.password);
    }
    entries_[key] = Entry{password, std::chrono::steady_clock::now()};
}

void PasswordCache::invalidate(const std::string& archivePath) {
    const std::string key = canonicalKey(archivePath);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        utf::secureZero(it->second.password);
        entries_.erase(it);
    }
}

size_t PasswordCache::clearAll() {
    std::lock_guard<std::mutex> lk(mutex_);
    const size_t n = entries_.size();
    for (auto& [k, entry] : entries_) {
        utf::secureZero(entry.password);
    }
    entries_.clear();
    return n;
}

std::optional<std::string> PasswordCache::promptPassword(const std::string& archivePath,
                                                         const std::string& reason,
                                                         bool cacheResult) {
    PromptFn custom;
    tInputBoxProc inputBox = nullptr;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        custom = customPrompt_;
        if (hasStartupInfo_) inputBox = startupInfo_.InputBox;
    }

    const Dc7ZipConfig cfg = Settings::instance().load();
    const std::string fileName = std::filesystem::path(archivePath).filename().string();
    const std::string caption = "dc-7zip — Password";
    const std::string prompt = reason.empty()
        ? ("Enter password for " + fileName + ":")
        : (reason + "\n" + fileName);

    std::optional<std::string> result;
    bool shouldCache = cacheResult && cfg.rememberPasswordDefault && (cfg.passwordCacheTtlSec > 0);

    if (custom) {
        result = custom(caption, prompt);
    } else if (canShowQtPasswordDialog()) {
        auto qtRes = showQtPasswordDialog(fileName, reason,
                                          cacheResult ? cfg.passwordCacheTtlSec : 0,
                                          cacheResult && cfg.rememberPasswordDefault);
        if (qtRes) {
            result = std::move(qtRes->password);
            shouldCache = cacheResult && qtRes->remember;
        }
    } else if (inputBox) {
        std::array<char, 4096> buf{};
        BOOL ok = inputBox(caption.c_str(), prompt.c_str(), 1 /* MaskInput */, buf.data(),
                           static_cast<int32_t>(buf.size()));
        if (ok) {
            result = std::string(buf.data());
        }
        // Wipe stack buffer
        volatile char* p = buf.data();
        for (size_t i = 0; i < buf.size(); ++i) p[i] = 0;
    }

    if (result && shouldCache && !result->empty()) {
        put(archivePath, *result);
    }
    return result;
}

int PasswordCache::showMessage(const std::string& text, const std::string& caption, long flags) const {
    tMessageBoxProc msgBox = nullptr;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (hasStartupInfo_) msgBox = startupInfo_.MessageBox;
    }
    if (!msgBox) return 0;
    return msgBox(text.c_str(), caption.c_str(), flags);
}
