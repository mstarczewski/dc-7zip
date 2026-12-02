#pragma once

#include "SevenZipAbi.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct FormatInfo {
    uint32_t index = 0;
    std::string name;
    sz::GUID clsid{};
    std::vector<std::string> extensions;     // lowercase, without leading dot
    std::vector<std::string> addExtensions;  // parallel to extensions (e.g. ".tar" for tgz)
    bool updatable = false;
    bool keepName = false;
    std::vector<std::vector<uint8_t>> signatures;
    uint32_t signatureOffset = 0;
    uint32_t flags = 0;
    sz::Func_IsArc isArc = nullptr;

    bool hasExtension(const std::string& extLower) const;
    std::string addExtensionFor(const std::string& extLower) const;
};

// RAII wrapper around 7z.so PROPVARIANT using 7z.so's own VariantClear / SysAllocString.
class PropVariant {
public:
    PropVariant() = default;
    ~PropVariant();

    PropVariant(const PropVariant&) = delete;
    PropVariant& operator=(const PropVariant&) = delete;
    PropVariant(PropVariant&& o) noexcept : pv_(o.pv_) { std::memset(&o.pv_, 0, sizeof(o.pv_)); }
    PropVariant& operator=(PropVariant&& o) noexcept {
        if (this != &o) {
            clear();
            pv_ = o.pv_;
            std::memset(&o.pv_, 0, sizeof(o.pv_));
        }
        return *this;
    }

    sz::PROPVARIANT* raw() { return &pv_; }
    const sz::PROPVARIANT* raw() const { return &pv_; }

    void clear();
    void setString(const std::string& utf8);
    void setWideString(const std::wstring& ws);
    void setBool(bool v);
    void setUInt32(uint32_t v);
    void setUInt64(uint64_t v);
    void setFileTime(const sz::FILETIME& ft);

    bool isEmpty() const { return pv_.vt == sz::kVT_EMPTY; }
    bool isString() const { return pv_.vt == sz::kVT_BSTR && pv_.bstrVal != nullptr; }
    std::string asUtf8() const;
    bool asBool(bool fallback = false) const;
    uint64_t asUInt64(uint64_t fallback = 0) const;
    uint32_t asUInt32(uint32_t fallback = 0) const;
    bool asFileTime(sz::FILETIME& out) const;

private:
    sz::PROPVARIANT pv_{};
};

// Dynamic loader for system 7z.so (/usr/lib/7zip/7z.so on CachyOS/Arch Linux).
class SevenZipLibrary {
public:
    static SevenZipLibrary& instance();

    // Ensures 7z.so is loaded (thread-safe). Returns true on success.
    bool ensureLoaded();
    bool reload(const std::string& explicitPath = {});

    bool isLoaded() const;
    std::string loadedPath() const;
    std::string lastError() const;

    // Thread-safe snapshot of enumerated formats (lifetime independent of reload())
    std::shared_ptr<const std::vector<FormatInfo>> formatsSnapshot() const;
    size_t formatCount() const;

    // Create COM objects from 7z.so
    sz::ComPtr<sz::IInArchive> createInArchive(const sz::GUID& clsid) const;
    sz::ComPtr<sz::IOutArchive> createOutArchive(const sz::GUID& clsid) const;

    // Smart ordered list of candidate formats to open an existing file:
    // 1. Extension + signature match
    // 2. Signature / IsArc match (content-based detection for any format!)
    // 3. Extension-only match
    std::vector<FormatInfo> candidateFormatsForOpen(const std::string& filePath) const;

    // Quick content/extension check for CanYouHandleThisFile
    bool canHandleFile(const std::string& filePath) const;

    // Best updatable format for creating a new archive at filePath (based on extension)
    bool formatForCreate(const std::string& filePath, FormatInfo& out) const;
    bool findFormatByName(const std::string& nameLower, FormatInfo& out) const;

    // COM string & variant helpers bound directly to 7z.so
    sz::BSTR allocBstr(const std::string& utf8) const;
    sz::BSTR allocBstrWide(const std::wstring& ws) const;
    void freeBstr(sz::BSTR bstr) const;
    uint32_t bstrLen(sz::BSTR bstr) const;
    uint32_t bstrByteLen(sz::BSTR bstr) const;
    void variantClear(sz::PROPVARIANT* pv) const;

    // Resolved IIDs (from 7z.so symbols with compile-time fallbacks)
    sz::GUID iidInArchive() const { return iidInArchive_; }
    sz::GUID iidOutArchive() const { return iidOutArchive_; }
    sz::GUID iidSetProperties() const { return iidSetProperties_; }
    sz::GUID iidInArchiveGetStream() const { return iidInArchiveGetStream_; }

private:
    SevenZipLibrary() = default;
    ~SevenZipLibrary();

    bool loadLocked(const std::string& explicitPath);
    std::shared_ptr<const std::vector<FormatInfo>> enumerateFormatsLocked();

    mutable std::mutex mutex_;
    void* handle_ = nullptr;
    std::vector<void*> retiredHandles_; // Keep old handles mapped if reloaded while background ops run
    std::string loadedPath_;
    std::string lastError_;

    sz::Func_CreateObject createObject_ = nullptr;
    sz::Func_GetNumberOfFormats getNumberOfFormats_ = nullptr;
    sz::Func_GetHandlerProperty2 getHandlerProperty2_ = nullptr;
    sz::Func_GetIsArc getIsArc_ = nullptr;
    sz::Func_SysAllocString sysAllocString_ = nullptr;
    sz::Func_SysAllocStringLen sysAllocStringLen_ = nullptr;
    sz::Func_SysFreeString sysFreeString_ = nullptr;
    sz::Func_SysStringLen sysStringLen_ = nullptr;
    sz::Func_SysStringByteLen sysStringByteLen_ = nullptr;
    sz::Func_VariantClear variantClear_ = nullptr;

    sz::GUID iidInArchive_ = sz::kIID_IInArchive;
    sz::GUID iidOutArchive_ = sz::kIID_IOutArchive;
    sz::GUID iidSetProperties_ = sz::kIID_ISetProperties;
    sz::GUID iidInArchiveGetStream_ = sz::kIID_IInArchiveGetStream;

    std::shared_ptr<const std::vector<FormatInfo>> formats_ = std::make_shared<std::vector<FormatInfo>>();
};
