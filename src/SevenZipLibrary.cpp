#include "SevenZipLibrary.h"
#include "Settings.h"
#include "UtfUtils.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <unordered_set>

bool FormatInfo::hasExtension(const std::string& extLower) const {
    return std::find(extensions.begin(), extensions.end(), extLower) != extensions.end();
}

std::string FormatInfo::addExtensionFor(const std::string& extLower) const {
    for (size_t i = 0; i < extensions.size(); ++i) {
        if (extensions[i] == extLower) {
            if (i < addExtensions.size()) return addExtensions[i];
            break;
        }
    }
    return {};
}

// --- PropVariant ---

PropVariant::~PropVariant() {
    clear();
}

void PropVariant::clear() {
    if (pv_.vt != sz::kVT_EMPTY) {
        SevenZipLibrary::instance().variantClear(&pv_);
        std::memset(&pv_, 0, sizeof(pv_));
    }
}

void PropVariant::setString(const std::string& utf8) {
    clear();
    pv_.vt = sz::kVT_BSTR;
    pv_.bstrVal = SevenZipLibrary::instance().allocBstr(utf8);
}

void PropVariant::setWideString(const std::wstring& ws) {
    clear();
    pv_.vt = sz::kVT_BSTR;
    pv_.bstrVal = SevenZipLibrary::instance().allocBstrWide(ws);
}

void PropVariant::setBool(bool v) {
    clear();
    pv_.vt = sz::kVT_BOOL;
    pv_.boolVal = v ? sz::kVARIANT_TRUE : sz::kVARIANT_FALSE;
}

void PropVariant::setUInt32(uint32_t v) {
    clear();
    pv_.vt = sz::kVT_UI4;
    pv_.ulVal = v;
}

void PropVariant::setUInt64(uint64_t v) {
    clear();
    pv_.vt = sz::kVT_UI8;
    pv_.uhVal = v;
}

void PropVariant::setFileTime(const sz::FILETIME& ft) {
    clear();
    pv_.vt = sz::kVT_FILETIME;
    pv_.filetime = ft;
}

std::string PropVariant::asUtf8() const {
    if (pv_.vt != sz::kVT_BSTR || !pv_.bstrVal) return {};
    const uint32_t len = SevenZipLibrary::instance().bstrLen(pv_.bstrVal);
    return utf::wideToUtf8(pv_.bstrVal, len);
}

bool PropVariant::asBool(bool fallback) const {
    if (pv_.vt == sz::kVT_BOOL) return pv_.boolVal != 0;
    return fallback;
}

uint64_t PropVariant::asUInt64(uint64_t fallback) const {
    switch (pv_.vt) {
        case sz::kVT_UI1: return pv_.bVal;
        case sz::kVT_UI2: return pv_.uiVal;
        case sz::kVT_UI4: return pv_.ulVal;
        case sz::kVT_UI8: return pv_.uhVal;
        case sz::kVT_I1:  return pv_.cVal >= 0 ? static_cast<uint64_t>(pv_.cVal) : fallback;
        case sz::kVT_I2:  return pv_.iVal >= 0 ? static_cast<uint64_t>(pv_.iVal) : fallback;
        case sz::kVT_I4:  return pv_.lVal >= 0 ? static_cast<uint64_t>(pv_.lVal) : fallback;
        case sz::kVT_I8:  return pv_.hVal >= 0 ? static_cast<uint64_t>(pv_.hVal) : fallback;
        default: return fallback;
    }
}

uint32_t PropVariant::asUInt32(uint32_t fallback) const {
    switch (pv_.vt) {
        case sz::kVT_UI1: return pv_.bVal;
        case sz::kVT_UI2: return pv_.uiVal;
        case sz::kVT_UI4: return pv_.ulVal;
        case sz::kVT_UI8: return static_cast<uint32_t>(pv_.uhVal);
        case sz::kVT_I4:  return static_cast<uint32_t>(pv_.lVal);
        default: return fallback;
    }
}

bool PropVariant::asFileTime(sz::FILETIME& out) const {
    if (pv_.vt != sz::kVT_FILETIME) return false;
    out = pv_.filetime;
    return (out.dwLowDateTime != 0 || out.dwHighDateTime != 0);
}

// --- SevenZipLibrary ---

namespace {

std::vector<std::string> splitSpaces(const std::string& s) {
    std::vector<std::string> res;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) {
        res.push_back(utf::toLowerAscii(tok));
    }
    return res;
}

std::string extractLowerExt(const std::string& filePath) {
    const std::string fname = std::filesystem::path(filePath).filename().string();
    const size_t dot = fname.rfind('.');
    if (dot == std::string::npos || dot + 1 >= fname.size()) return {};
    return utf::toLowerAscii(fname.substr(dot + 1));
}

bool matchesSignature(const FormatInfo& fmt, const std::vector<uint8_t>& header) {
    if (fmt.signatures.empty()) return false;
    const size_t off = fmt.signatureOffset;
    for (const auto& sig : fmt.signatures) {
        if (sig.empty()) continue;
        if (off + sig.size() <= header.size() &&
            std::memcmp(header.data() + off, sig.data(), sig.size()) == 0) {
            return true;
        }
    }
    return false;
}

// Formats that should NOT hijack random binary/text files on pure content probing
// unless explicitly matching their extension (e.g., Base64/IHex/Split/Hash/PE/ELF).
bool isWeakContentFormat(const std::string& nameLower) {
    static const std::unordered_set<std::string> kWeak = {
        "base64", "ihex", "split", "hash", "coff", "pe", "elf", "macho", "te", "mub"
    };
    return kWeak.count(nameLower) > 0;
}

} // namespace

SevenZipLibrary& SevenZipLibrary::instance() {
    static SevenZipLibrary lib;
    return lib;
}

SevenZipLibrary::~SevenZipLibrary() {
    // Do not dlclose(handle_) during process teardown; 7z.so runs its own
    // __cxa_finalize handlers and unloading out of order can crash on exit.
}

bool SevenZipLibrary::ensureLoaded() {
    std::lock_guard<std::mutex> lk(mutex_);
    if (handle_) return true;
    const std::string configured = Settings::instance().load().libraryPath;
    return loadLocked(configured);
}

bool SevenZipLibrary::reload(const std::string& explicitPath) {
    std::lock_guard<std::mutex> lk(mutex_);
    // Retire old handle without dlclose() so any in-flight background worker COM objects remain valid.
    if (handle_) {
        retiredHandles_.push_back(handle_);
        handle_ = nullptr;
    }
    return loadLocked(explicitPath);
}

bool SevenZipLibrary::isLoaded() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return handle_ != nullptr;
}

std::string SevenZipLibrary::loadedPath() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return loadedPath_;
}

std::string SevenZipLibrary::lastError() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return lastError_;
}

std::shared_ptr<const std::vector<FormatInfo>> SevenZipLibrary::formatsSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return formats_;
}

size_t SevenZipLibrary::formatCount() const {
    auto snap = formatsSnapshot();
    return snap ? snap->size() : 0;
}

bool SevenZipLibrary::loadLocked(const std::string& explicitPath) {
    std::vector<std::string> candidates;
    if (!explicitPath.empty()) candidates.push_back(explicitPath);
    if (const char* envPath = std::getenv("DC7ZIP_LIB_PATH"); envPath && *envPath) {
        candidates.emplace_back(envPath);
    }
    candidates.emplace_back("/usr/lib/7zip/7z.so");
    candidates.emplace_back("/usr/lib/p7zip/7z.so");
    candidates.emplace_back("/usr/local/lib/7zip/7z.so");
    candidates.emplace_back("7z.so");

    std::string errors;
    for (const auto& path : candidates) {
        void* h = dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
        if (!h) {
            if (!errors.empty()) errors += "; ";
            errors += path + ": " + (dlerror() ? dlerror() : "unknown error");
            continue;
        }

        auto fnCreate   = reinterpret_cast<sz::Func_CreateObject>(dlsym(h, "CreateObject"));
        auto fnGetNum   = reinterpret_cast<sz::Func_GetNumberOfFormats>(dlsym(h, "GetNumberOfFormats"));
        auto fnGetProp2 = reinterpret_cast<sz::Func_GetHandlerProperty2>(dlsym(h, "GetHandlerProperty2"));
        auto fnAlloc    = reinterpret_cast<sz::Func_SysAllocString>(dlsym(h, "SysAllocString"));
        auto fnAllocLen = reinterpret_cast<sz::Func_SysAllocStringLen>(dlsym(h, "SysAllocStringLen"));
        auto fnFree     = reinterpret_cast<sz::Func_SysFreeString>(dlsym(h, "SysFreeString"));
        auto fnStrLen   = reinterpret_cast<sz::Func_SysStringLen>(dlsym(h, "SysStringLen"));
        auto fnByteLen  = reinterpret_cast<sz::Func_SysStringByteLen>(dlsym(h, "SysStringByteLen"));
        auto fnVarClr   = reinterpret_cast<sz::Func_VariantClear>(dlsym(h, "VariantClear"));

        if (!fnCreate || !fnGetNum || !fnGetProp2 || !fnAlloc || !fnFree || !fnStrLen || !fnByteLen || !fnVarClr) {
            dlclose(h);
            if (!errors.empty()) errors += "; ";
            errors += path + ": missing required 7z.so exports";
            continue;
        }

        handle_              = h;
        loadedPath_          = path;
        lastError_.clear();
        createObject_        = fnCreate;
        getNumberOfFormats_  = fnGetNum;
        getHandlerProperty2_ = fnGetProp2;
        getIsArc_            = reinterpret_cast<sz::Func_GetIsArc>(dlsym(h, "GetIsArc"));
        sysAllocString_      = fnAlloc;
        sysAllocStringLen_   = fnAllocLen;
        sysFreeString_       = fnFree;
        sysStringLen_        = fnStrLen;
        sysStringByteLen_    = fnByteLen;
        variantClear_        = fnVarClr;

        if (auto* p = reinterpret_cast<const sz::GUID*>(dlsym(h, "IID_IInArchive"))) iidInArchive_ = *p;
        if (auto* p = reinterpret_cast<const sz::GUID*>(dlsym(h, "IID_IOutArchive"))) iidOutArchive_ = *p;
        if (auto* p = reinterpret_cast<const sz::GUID*>(dlsym(h, "IID_ISetProperties"))) iidSetProperties_ = *p;
        if (auto* p = reinterpret_cast<const sz::GUID*>(dlsym(h, "IID_IInArchiveGetStream"))) iidInArchiveGetStream_ = *p;

        formats_ = enumerateFormatsLocked();
        return true;
    }

    lastError_ = "Failed to load 7z.so (" + errors + ")";
    return false;
}

std::shared_ptr<const std::vector<FormatInfo>> SevenZipLibrary::enumerateFormatsLocked() {
    auto list = std::make_shared<std::vector<FormatInfo>>();
    uint32_t numFormats = 0;
    if (!sz::succeeded(getNumberOfFormats_(&numFormats))) return list;

    list->reserve(numFormats);
    for (uint32_t i = 0; i < numFormats; ++i) {
        FormatInfo info;
        info.index = i;

        auto readProp = [&](sz::PROPID pid, sz::PROPVARIANT& pv) -> bool {
            std::memset(&pv, 0, sizeof(pv));
            return sz::succeeded(getHandlerProperty2_(i, pid, &pv));
        };

        sz::PROPVARIANT pv{};
        if (readProp(sz::HandlerPropID::kName, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal) {
                info.name = utf::wideToUtf8(pv.bstrVal, sysStringLen_(pv.bstrVal));
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kClassID, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal && sysStringByteLen_(pv.bstrVal) == sizeof(sz::GUID)) {
                std::memcpy(&info.clsid, pv.bstrVal, sizeof(sz::GUID));
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kExtension, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal) {
                info.extensions = splitSpaces(utf::wideToUtf8(pv.bstrVal, sysStringLen_(pv.bstrVal)));
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kAddExtension, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal) {
                auto parts = splitSpaces(utf::wideToUtf8(pv.bstrVal, sysStringLen_(pv.bstrVal)));
                for (auto& p : parts) {
                    if (p == "*") p.clear();
                }
                info.addExtensions = std::move(parts);
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kUpdate, pv)) {
            info.updatable = (pv.vt == sz::kVT_BOOL && pv.boolVal != 0);
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kKeepName, pv)) {
            info.keepName = (pv.vt == sz::kVT_BOOL && pv.boolVal != 0);
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kSignature, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal) {
                const uint32_t blen = sysStringByteLen_(pv.bstrVal);
                if (blen > 0) {
                    const auto* raw = reinterpret_cast<const uint8_t*>(pv.bstrVal);
                    info.signatures.emplace_back(raw, raw + blen);
                }
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kMultiSignature, pv)) {
            if (pv.vt == sz::kVT_BSTR && pv.bstrVal) {
                const uint32_t blen = sysStringByteLen_(pv.bstrVal);
                const auto* raw = reinterpret_cast<const uint8_t*>(pv.bstrVal);
                uint32_t pos = 0;
                while (pos < blen) {
                    const uint8_t sigLen = raw[pos++];
                    if (sigLen == 0 || pos + sigLen > blen) break;
                    info.signatures.emplace_back(raw + pos, raw + pos + sigLen);
                    pos += sigLen;
                }
            }
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kSignatureOffset, pv)) {
            if (pv.vt == sz::kVT_UI4) info.signatureOffset = pv.ulVal;
            variantClear_(&pv);
        }

        if (readProp(sz::HandlerPropID::kFlags, pv)) {
            if (pv.vt == sz::kVT_UI4) info.flags = pv.ulVal;
            variantClear_(&pv);
        }

        if (getIsArc_) {
            sz::Func_IsArc fn = nullptr;
            if (sz::succeeded(getIsArc_(i, &fn))) {
                info.isArc = fn;
            }
        }

        if (!info.name.empty()) {
            list->push_back(std::move(info));
        }
    }
    return list;
}

sz::ComPtr<sz::IInArchive> SevenZipLibrary::createInArchive(const sz::GUID& clsid) const {
    sz::Func_CreateObject fn = nullptr;
    sz::GUID iid{};
    {
        std::lock_guard<std::mutex> lk(mutex_);
        fn = createObject_;
        iid = iidInArchive_;
    }
    if (!fn) return {};
    sz::IInArchive* raw = nullptr;
    if (sz::succeeded(fn(&clsid, &iid, reinterpret_cast<void**>(&raw))) && raw) {
        return sz::ComPtr<sz::IInArchive>(raw, false);
    }
    return {};
}

sz::ComPtr<sz::IOutArchive> SevenZipLibrary::createOutArchive(const sz::GUID& clsid) const {
    sz::Func_CreateObject fn = nullptr;
    sz::GUID iid{};
    {
        std::lock_guard<std::mutex> lk(mutex_);
        fn = createObject_;
        iid = iidOutArchive_;
    }
    if (!fn) return {};
    sz::IOutArchive* raw = nullptr;
    if (sz::succeeded(fn(&clsid, &iid, reinterpret_cast<void**>(&raw))) && raw) {
        return sz::ComPtr<sz::IOutArchive>(raw, false);
    }
    return {};
}

std::vector<FormatInfo> SevenZipLibrary::candidateFormatsForOpen(const std::string& filePath) const {
    std::vector<FormatInfo> out;
    auto fmts = formatsSnapshot();
    if (!fmts || fmts->empty()) return out;

    // Read up to 64 KiB header (covers ISO at 32769, UDF at 32768, Ext at 1080, Tar at 257, etc.)
    std::vector<uint8_t> header;
    int fd = ::open(filePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st{};
        size_t toRead = 65536;
        if (::fstat(fd, &st) == 0 && st.st_size >= 0) {
            toRead = std::min<size_t>(toRead, static_cast<size_t>(st.st_size));
        }
        if (toRead > 0) {
            header.resize(toRead);
            ssize_t n = ::pread(fd, header.data(), header.size(), 0);
            if (n > 0) header.resize(static_cast<size_t>(n));
            else header.clear();
        }
        ::close(fd);
    }

    const std::string ext = extractLowerExt(filePath);
    std::unordered_set<uint32_t> added;
    auto pushUnique = [&](const FormatInfo& f) {
        if (added.insert(f.index).second) out.push_back(f);
    };

    // Multi-volume split archives (.7z.001, .zip.001, .tar.001) must open via Split first
    if (ext == "001") {
        for (const auto& f : *fmts) {
            if (utf::toLowerAscii(f.name) == "split") {
                pushUnique(f);
                break;
            }
        }
    }

    // Tier 1: Both extension AND signature/IsArc match
    if (!ext.empty() && !header.empty()) {
        for (const auto& f : *fmts) {
            if (!f.hasExtension(ext)) continue;
            bool sigOk = matchesSignature(f, header);
            if (!sigOk && f.isArc && f.isArc(header.data(), header.size()) > 0) sigOk = true;
            if (sigOk) pushUnique(f);
        }
    }

    // Tier 2: Signature / IsArc match (works even for renamed files, SFX, .docx, .apk, etc.)
    if (!header.empty()) {
        for (const auto& f : *fmts) {
            if (isWeakContentFormat(utf::toLowerAscii(f.name))) continue;
            bool sigOk = matchesSignature(f, header);
            if (!sigOk && f.isArc && f.isArc(header.data(), header.size()) > 0) sigOk = true;
            if (sigOk) pushUnique(f);
        }
    }

    // Tier 3: Extension match (covers formats without fixed signatures like lzma, split, rar volumes)
    if (!ext.empty()) {
        for (const auto& f : *fmts) {
            if (f.hasExtension(ext)) pushUnique(f);
        }
    }

    // Tier 4: Fallback to formats with kFindSignature (e.g., SFX archives with EXE/ELF stub)
    if (!header.empty()) {
        for (const auto& f : *fmts) {
            if ((f.flags & sz::ArcInfoFlags::kFindSignature) && !isWeakContentFormat(utf::toLowerAscii(f.name))) {
                pushUnique(f);
            }
        }
    }

    return out;
}

bool SevenZipLibrary::canHandleFile(const std::string& filePath) const {
    auto fmts = formatsSnapshot();
    if (!fmts || fmts->empty()) return false;
    struct stat st{};
    if (::stat(filePath.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        return false;
    }

    const size_t toRead = std::min<size_t>(65536, static_cast<size_t>(st.st_size));
    std::vector<uint8_t> header(toRead);
    int fd = ::open(filePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = ::pread(fd, header.data(), header.size(), 0);
    ::close(fd);
    if (n <= 0) return false;
    header.resize(static_cast<size_t>(n));

    const std::string ext = extractLowerExt(filePath);
    for (const auto& f : *fmts) {
        const std::string lname = utf::toLowerAscii(f.name);
        if (matchesSignature(f, header)) {
            if (!isWeakContentFormat(lname) || f.hasExtension(ext)) return true;
        }
        if (f.isArc && f.isArc(header.data(), header.size()) > 0) {
            if (!isWeakContentFormat(lname) || f.hasExtension(ext)) return true;
        }
    }

    if (!ext.empty()) {
        for (const auto& f : *fmts) {
            if (f.hasExtension(ext) && !isWeakContentFormat(utf::toLowerAscii(f.name))) {
                return true;
            }
        }
    }
    return false;
}

bool SevenZipLibrary::formatForCreate(const std::string& filePath, FormatInfo& out) const {
    auto fmts = formatsSnapshot();
    if (!fmts || fmts->empty()) return false;
    const std::string ext = extractLowerExt(filePath);
    if (!ext.empty()) {
        for (const auto& f : *fmts) {
            if (f.updatable && !f.extensions.empty() && f.extensions[0] == ext) {
                out = f;
                return true;
            }
        }
        for (const auto& f : *fmts) {
            if (f.updatable && f.hasExtension(ext)) {
                out = f;
                return true;
            }
        }
    }
    return findFormatByName("7z", out);
}

bool SevenZipLibrary::findFormatByName(const std::string& nameLower, FormatInfo& out) const {
    auto fmts = formatsSnapshot();
    if (!fmts) return false;
    for (const auto& f : *fmts) {
        if (utf::toLowerAscii(f.name) == nameLower) {
            out = f;
            return true;
        }
    }
    return false;
}

sz::BSTR SevenZipLibrary::allocBstr(const std::string& utf8) const {
    const std::wstring ws = utf::utf8ToWide(utf8);
    return allocBstrWide(ws);
}

sz::BSTR SevenZipLibrary::allocBstrWide(const std::wstring& ws) const {
    if (sysAllocStringLen_) {
        return sysAllocStringLen_(ws.c_str(), static_cast<uint32_t>(ws.size()));
    }
    return sysAllocString_ ? sysAllocString_(ws.c_str()) : nullptr;
}

void SevenZipLibrary::freeBstr(sz::BSTR bstr) const {
    if (bstr && sysFreeString_) sysFreeString_(bstr);
}

uint32_t SevenZipLibrary::bstrLen(sz::BSTR bstr) const {
    return (bstr && sysStringLen_) ? sysStringLen_(bstr) : 0;
}

uint32_t SevenZipLibrary::bstrByteLen(sz::BSTR bstr) const {
    return (bstr && sysStringByteLen_) ? sysStringByteLen_(bstr) : 0;
}

void SevenZipLibrary::variantClear(sz::PROPVARIANT* pv) const {
    if (pv && variantClear_) variantClear_(pv);
}
