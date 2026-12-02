#pragma once

#include "wcxplugin.h"

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

// Thread-safe, TTL-bounded in-memory password cache with secure memory wiping.
// Uses Double Commander's Extension API InputBox (which marshals safely to the
// UI thread) to prompt when needed.
class PasswordCache {
public:
    using PromptFn = std::function<std::optional<std::string>(const std::string& caption,
                                                              const std::string& prompt)>;

    static PasswordCache& instance();

    void setStartupInfo(const tExtensionStartupInfo* info);
    bool hasStartupInfo() const;
    const tExtensionStartupInfo* startupInfo() const;

    // Optional override for automated tests
    void setCustomPrompt(PromptFn fn);

    // Retrieve cached password if still valid
    std::optional<std::string> get(const std::string& archivePath);

    // Store password for archivePath
    void put(const std::string& archivePath, const std::string& password);

    // Invalidate password for archivePath (e.g. after wrong-password error)
    void invalidate(const std::string& archivePath);

    // Securely wipe all cached passwords; returns number of wiped entries
    size_t clearAll();

    // Prompt the user via DC InputBox (or custom prompt); optionally caches result
    std::optional<std::string> promptPassword(const std::string& archivePath,
                                              const std::string& reason,
                                              bool cacheResult = true);

    // Helper: show a message box via DC Extension API if available
    int showMessage(const std::string& text, const std::string& caption, long flags) const;

private:
    PasswordCache() = default;
    ~PasswordCache();

    struct Entry {
        std::string password;
        std::chrono::steady_clock::time_point storedAt;
    };

    static std::string canonicalKey(const std::string& archivePath);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
    bool hasStartupInfo_ = false;
    tExtensionStartupInfo startupInfo_{};
    PromptFn customPrompt_;
};
