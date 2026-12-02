#include "SevenZipStreams.h"
#include "PasswordCache.h"
#include "Settings.h"
#include "UtfUtils.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <filesystem>

// ============================================================================
// FileInStream
// ============================================================================

sz::ComPtr<FileInStream> FileInStream::open(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        ::close(fd);
        return {};
    }
    return sz::ComPtr<FileInStream>(new FileInStream(fd, static_cast<uint64_t>(std::max<off_t>(0, st.st_size))), false);
}

FileInStream::FileInStream(int fd, uint64_t size) : fd_(fd), size_(size) {}

FileInStream::~FileInStream() {
    if (fd_ >= 0) ::close(fd_);
}

sz::HRESULT FileInStream::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_ISequentialInStream || iid == sz::kIID_IInStream) {
        *outObject = static_cast<sz::IInStream*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_IStreamGetSize) {
        *outObject = static_cast<sz::IStreamGetSize*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t FileInStream::AddRef() { return ++refCount_; }
uint32_t FileInStream::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT FileInStream::Read(void* data, uint32_t size, uint32_t* processedSize) {
    if (processedSize) *processedSize = 0;
    if (size == 0) return sz::kS_OK;
    if (fd_ < 0) return sz::kE_FAIL;

    ssize_t n;
    do {
        n = ::read(fd_, data, size);
    } while (n < 0 && errno == EINTR);

    if (n < 0) return sz::kE_FAIL;
    if (processedSize) *processedSize = static_cast<uint32_t>(n);
    return sz::kS_OK;
}

sz::HRESULT FileInStream::Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) {
    if (fd_ < 0) return sz::kE_FAIL;
    int whence = SEEK_SET;
    if (seekOrigin == sz::kSTREAM_SEEK_SET) whence = SEEK_SET;
    else if (seekOrigin == sz::kSTREAM_SEEK_CUR) whence = SEEK_CUR;
    else if (seekOrigin == sz::kSTREAM_SEEK_END) whence = SEEK_END;
    else return sz::kE_INVALIDARG;

    off_t pos = ::lseek(fd_, static_cast<off_t>(offset), whence);
    if (pos == static_cast<off_t>(-1)) return sz::kE_FAIL;
    if (newPosition) *newPosition = static_cast<uint64_t>(pos);
    return sz::kS_OK;
}

sz::HRESULT FileInStream::GetSize(uint64_t* size) {
    if (!size) return sz::kE_INVALIDARG;
    *size = size_;
    return sz::kS_OK;
}

// ============================================================================
// FileOutStream
// ============================================================================

sz::ComPtr<FileOutStream> FileOutStream::create(const std::string& path,
                                                ProgressFn progress,
                                                std::string displayName) {
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0 && errno == EACCES) {
        // Overwriting a read-only destination file: unlink first if directory is writable
        if (::unlink(path.c_str()) == 0) {
            fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        }
    }
    if (fd < 0) return {};
    return sz::ComPtr<FileOutStream>(new FileOutStream(fd, std::move(progress), std::move(displayName)), false);
}

sz::ComPtr<FileOutStream> FileOutStream::createExclusiveTemp(const std::string& targetArchivePath,
                                                             std::string& outTempPath) {
    const std::filesystem::path p(targetArchivePath);
    const auto dir = p.has_parent_path() ? p.parent_path() : std::filesystem::path(".");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    const std::string base = p.filename().string();
    static std::atomic<uint64_t> counter{0};
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const uint64_t seq = ++counter;
        std::string cand = (dir / ("." + base + ".dc7zip." + std::to_string(::getpid()) + "." + std::to_string(seq) + ".tmp")).string();
        int fd = ::open(cand.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            outTempPath = std::move(cand);
            return sz::ComPtr<FileOutStream>(new FileOutStream(fd, {}, {}), false);
        }
        if (errno != EEXIST) {
            return {};
        }
    }
    return {};
}

FileOutStream::FileOutStream(int fd, ProgressFn progress, std::string displayName)
    : fd_(fd), progress_(std::move(progress)), displayName_(std::move(displayName)) {}

FileOutStream::~FileOutStream() {
    closeFile();
}

bool FileOutStream::closeFile() {
    if (fd_ >= 0) {
        int rc = ::close(fd_);
        fd_ = -1;
        return rc == 0;
    }
    return true;
}

sz::HRESULT FileOutStream::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_ISequentialOutStream || iid == sz::kIID_IOutStream) {
        *outObject = static_cast<sz::IOutStream*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t FileOutStream::AddRef() { return ++refCount_; }
uint32_t FileOutStream::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT FileOutStream::Write(const void* data, uint32_t size, uint32_t* processedSize) {
    if (processedSize) *processedSize = 0;
    if (fd_ < 0) return sz::kE_FAIL;
    if (size == 0) return sz::kS_OK;

    const auto* ptr = static_cast<const uint8_t*>(data);
    uint32_t remaining = size;
    uint32_t writtenTotal = 0;

    while (remaining > 0) {
        ssize_t n;
        do {
            n = ::write(fd_, ptr + writtenTotal, remaining);
        } while (n < 0 && errno == EINTR);
        if (n < 0) {
            if (processedSize) *processedSize = writtenTotal;
            return sz::kE_FAIL;
        }
        writtenTotal += static_cast<uint32_t>(n);
        remaining -= static_cast<uint32_t>(n);
    }

    totalWritten_ += writtenTotal;
    if (processedSize) *processedSize = writtenTotal;

    if (progress_) {
        int delta = static_cast<int>(std::min<uint32_t>(writtenTotal, static_cast<uint32_t>(INT_MAX)));
        if (!progress_(displayName_, delta)) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
    }
    return sz::kS_OK;
}

sz::HRESULT FileOutStream::Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) {
    if (fd_ < 0) return sz::kE_FAIL;
    int whence = SEEK_SET;
    if (seekOrigin == sz::kSTREAM_SEEK_SET) whence = SEEK_SET;
    else if (seekOrigin == sz::kSTREAM_SEEK_CUR) whence = SEEK_CUR;
    else if (seekOrigin == sz::kSTREAM_SEEK_END) whence = SEEK_END;
    else return sz::kE_INVALIDARG;

    off_t pos = ::lseek(fd_, static_cast<off_t>(offset), whence);
    if (pos == static_cast<off_t>(-1)) return sz::kE_FAIL;
    if (newPosition) *newPosition = static_cast<uint64_t>(pos);
    return sz::kS_OK;
}

sz::HRESULT FileOutStream::SetSize(uint64_t newSize) {
    if (fd_ < 0) return sz::kE_FAIL;
    if (::ftruncate(fd_, static_cast<off_t>(newSize)) != 0) return sz::kE_FAIL;
    return sz::kS_OK;
}

// ============================================================================
// NullOutStream
// ============================================================================

NullOutStream::NullOutStream(ProgressFn progress, std::string displayName)
    : progress_(std::move(progress)), displayName_(std::move(displayName)) {}

sz::HRESULT NullOutStream::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_ISequentialOutStream) {
        *outObject = static_cast<sz::ISequentialOutStream*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t NullOutStream::AddRef() { return ++refCount_; }
uint32_t NullOutStream::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT NullOutStream::Write(const void*, uint32_t size, uint32_t* processedSize) {
    if (processedSize) *processedSize = size;
    if (progress_) {
        int delta = static_cast<int>(std::min<uint32_t>(size, static_cast<uint32_t>(INT_MAX)));
        if (!progress_(displayName_, delta)) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
    }
    return sz::kS_OK;
}

// ============================================================================
// OpenCallback
// ============================================================================

OpenCallback::OpenCallback(std::string archivePath, bool allowPrompt, std::optional<std::string> forcedPassword)
    : archivePath_(std::move(archivePath)),
      archiveDir_(std::filesystem::path(archivePath_).parent_path().string()),
      currentVolPath_(archivePath_),
      allowPrompt_(allowPrompt),
      forcedPassword_(std::move(forcedPassword)) {}

OpenCallback::~OpenCallback() {
    utf::secureZero(passwordUsed_);
    if (forcedPassword_) utf::secureZero(*forcedPassword_);
}

sz::HRESULT OpenCallback::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_IArchiveOpenCallback) {
        *outObject = static_cast<sz::IArchiveOpenCallback*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_IArchiveOpenVolumeCallback) {
        *outObject = static_cast<sz::IArchiveOpenVolumeCallback*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_ICryptoGetTextPassword) {
        *outObject = static_cast<sz::ICryptoGetTextPassword*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t OpenCallback::AddRef() { return ++refCount_; }
uint32_t OpenCallback::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT OpenCallback::SetTotal(const uint64_t*, const uint64_t*) { return sz::kS_OK; }
sz::HRESULT OpenCallback::SetCompleted(const uint64_t*, const uint64_t*) { return sz::kS_OK; }

sz::HRESULT OpenCallback::GetProperty(sz::PROPID propID, sz::PROPVARIANT* value) {
    if (!value) return sz::kE_INVALIDARG;
    std::memset(value, 0, sizeof(*value));

    struct stat st{};
    const bool haveStat = (::stat(currentVolPath_.c_str(), &st) == 0);

    switch (propID) {
        case sz::PropID::kName: {
            const std::string fname = std::filesystem::path(currentVolPath_).filename().string();
            value->vt = sz::kVT_BSTR;
            value->bstrVal = SevenZipLibrary::instance().allocBstr(fname);
            return sz::kS_OK;
        }
        case sz::PropID::kIsDir: {
            value->vt = sz::kVT_BOOL;
            value->boolVal = (haveStat && S_ISDIR(st.st_mode)) ? sz::kVARIANT_TRUE : sz::kVARIANT_FALSE;
            return sz::kS_OK;
        }
        case sz::PropID::kSize: {
            if (haveStat) {
                value->vt = sz::kVT_UI8;
                value->uhVal = static_cast<uint64_t>(st.st_size);
            }
            return sz::kS_OK;
        }
        case sz::PropID::kAttrib: {
            if (haveStat) {
                value->vt = sz::kVT_UI4;
                value->ulVal = S_ISDIR(st.st_mode) ? 0x10u : 0x20u;
            }
            return sz::kS_OK;
        }
        case sz::PropID::kMTime: {
            if (haveStat) {
                value->vt = sz::kVT_FILETIME;
                value->filetime = utf::unixTimeToFileTime(st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
            }
            return sz::kS_OK;
        }
        default:
            return sz::kS_OK;
    }
}

sz::HRESULT OpenCallback::GetStream(const sz::OLECHAR* name, sz::IInStream** inStream) {
    if (!inStream) return sz::kE_INVALIDARG;
    *inStream = nullptr;
    if (!name) return sz::kS_FALSE;

    const std::string volName = utf::wideToUtf8(name);
    std::filesystem::path fullPath = std::filesystem::path(archiveDir_) / volName;
    auto stream = FileInStream::open(fullPath.string());
    if (!stream) return sz::kS_FALSE;

    currentVolPath_ = fullPath.string();
    *inStream = stream.detach();
    return sz::kS_OK;
}

sz::HRESULT OpenCallback::CryptoGetTextPassword(sz::BSTR* password) {
    if (!password) return sz::kE_INVALIDARG;
    *password = nullptr;
    passwordRequested_ = true;

    std::string pwd;
    if (forcedPassword_) {
        pwd = *forcedPassword_;
    } else if (auto cached = PasswordCache::instance().get(archivePath_)) {
        pwd = *cached;
        usedCachedPassword_ = true;
    } else if (allowPrompt_) {
        auto prompted = PasswordCache::instance().promptPassword(archivePath_, "Archive headers are encrypted.");
        if (!prompted) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
        pwd = *prompted;
    } else {
        aborted_ = true;
        return sz::kE_ABORT;
    }

    passwordUsed_ = pwd;
    *password = SevenZipLibrary::instance().allocBstr(pwd);
    utf::secureZero(pwd);
    return *password ? sz::kS_OK : sz::kE_OUTOFMEMORY;
}

// ============================================================================
// ExtractCallback
// ============================================================================

ExtractCallback::ExtractCallback(std::string archivePath,
                                 uint32_t targetIndex,
                                 std::string destPath,
                                 std::string itemDisplayName,
                                 bool testMode,
                                 bool isDir,
                                 std::string symlinkTarget,
                                 uint32_t posixMode,
                                 struct timespec mtime,
                                 ProgressFn progress,
                                 bool skipCache,
                                 std::string sessionPassword)
    : archivePath_(std::move(archivePath)),
      targetIndex_(targetIndex),
      destPath_(std::move(destPath)),
      itemDisplayName_(std::move(itemDisplayName)),
      testMode_(testMode),
      isDir_(isDir),
      symlinkTarget_(std::move(symlinkTarget)),
      posixMode_(posixMode),
      mtime_(mtime),
      progress_(std::move(progress)),
      skipCache_(skipCache),
      sessionPassword_(std::move(sessionPassword)) {}

ExtractCallback::~ExtractCallback() {
    utf::secureZero(passwordUsed_);
    utf::secureZero(sessionPassword_);
}

sz::HRESULT ExtractCallback::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_IProgress || iid == sz::kIID_IArchiveExtractCallback) {
        *outObject = static_cast<sz::IArchiveExtractCallback*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_ICryptoGetTextPassword) {
        *outObject = static_cast<sz::ICryptoGetTextPassword*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t ExtractCallback::AddRef() { return ++refCount_; }
uint32_t ExtractCallback::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT ExtractCallback::SetTotal(uint64_t) { return sz::kS_OK; }

sz::HRESULT ExtractCallback::SetCompleted(const uint64_t*) {
    if (aborted_) return sz::kE_ABORT;
    if (progress_ && !progress_(itemDisplayName_, 0)) {
        aborted_ = true;
        return sz::kE_ABORT;
    }
    return sz::kS_OK;
}

sz::HRESULT ExtractCallback::GetStream(uint32_t index, sz::ISequentialOutStream** outStream, int32_t askExtractMode) {
    if (!outStream) return sz::kE_INVALIDARG;
    *outStream = nullptr;
    currentFileStream_.reset();
    currentNullStream_.reset();

    if (index != targetIndex_) return sz::kS_OK;

    if (testMode_ || askExtractMode == sz::ExtractAskMode::kTest) {
        currentNullStream_.reset(new NullOutStream(progress_, itemDisplayName_));
        currentNullStream_->AddRef();
        *outStream = currentNullStream_.get();
        return sz::kS_OK;
    }

    if (askExtractMode != sz::ExtractAskMode::kExtract) {
        return sz::kS_OK;
    }

    if (isDir_) {
        std::error_code ec;
        std::filesystem::create_directories(destPath_, ec);
        return sz::kS_OK;
    }

    if (!symlinkTarget_.empty()) {
        std::error_code ec;
        const auto parent = std::filesystem::path(destPath_).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
        std::filesystem::remove(destPath_, ec);
        if (::symlink(symlinkTarget_.c_str(), destPath_.c_str()) != 0) {
            ioError_ = true;
            return sz::kE_FAIL;
        }
        return sz::kS_OK;
    }

    currentFileStream_ = FileOutStream::create(destPath_, progress_, itemDisplayName_);
    if (!currentFileStream_) {
        ioError_ = true;
        return sz::kE_FAIL;
    }
    currentFileStream_->AddRef();
    *outStream = currentFileStream_.get();
    return sz::kS_OK;
}

sz::HRESULT ExtractCallback::PrepareOperation(int32_t) {
    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT ExtractCallback::SetOperationResult(int32_t opRes) {
    opResult_ = opRes;
    if (currentFileStream_) {
        if (currentFileStream_->wasAborted()) aborted_ = true;
        if (!currentFileStream_->closeFile()) ioError_ = true;
        currentFileStream_.reset();
    }
    if (currentNullStream_) {
        if (currentNullStream_->wasAborted()) aborted_ = true;
        currentNullStream_.reset();
    }

    if (opRes == sz::ExtractOpResult::kOK && !testMode_ && !aborted_ && symlinkTarget_.empty()) {
        const auto cfg = Settings::instance().load();
        if (cfg.preservePosixAttrs && posixMode_ != 0) {
            mode_t perm = static_cast<mode_t>(posixMode_ & 07777u);
            if (!isDir_ && (perm & 0600u) == 0) perm |= 0600u;
            if (isDir_ && (perm & 0700u) == 0) perm |= 0700u;
            ::chmod(destPath_.c_str(), perm);
        }
        if (mtime_.tv_sec > 0) {
            struct timespec ts[2] = {mtime_, mtime_};
            ::utimensat(AT_FDCWD, destPath_.c_str(), ts, AT_SYMLINK_NOFOLLOW);
        }
    } else if ((opRes != sz::ExtractOpResult::kOK || aborted_) && !testMode_ && !isDir_ && !destPath_.empty()) {
        // Remove partial/corrupted output file on error or abort
        std::error_code ec;
        std::filesystem::remove(destPath_, ec);
    }

    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT ExtractCallback::CryptoGetTextPassword(sz::BSTR* password) {
    if (!password) return sz::kE_INVALIDARG;
    *password = nullptr;
    passwordRequested_ = true;

    std::string pwd;
    if (!skipCache_) {
        if (!sessionPassword_.empty()) {
            pwd = sessionPassword_;
            usedCachedPassword_ = true;
        } else if (auto cached = PasswordCache::instance().get(archivePath_)) {
            pwd = *cached;
            usedCachedPassword_ = true;
        }
    }
    if (pwd.empty()) {
        auto prompted = PasswordCache::instance().promptPassword(
            archivePath_, "Enter password to extract encrypted file:");
        if (!prompted) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
        pwd = *prompted;
    }

    passwordUsed_ = pwd;
    *password = SevenZipLibrary::instance().allocBstr(pwd);
    utf::secureZero(pwd);
    return *password ? sz::kS_OK : sz::kE_OUTOFMEMORY;
}

// ============================================================================
// BatchExtractCallback (O(N) Solid-Block Staging)
// ============================================================================

BatchExtractCallback::BatchExtractCallback(std::string archivePath,
                                           std::string stagingDir,
                                           std::unordered_map<uint32_t, std::string> displayNames,
                                           bool testMode,
                                           ProgressFn progress,
                                           bool skipCache,
                                           std::string sessionPassword)
    : archivePath_(std::move(archivePath)),
      stagingDir_(std::move(stagingDir)),
      displayNames_(std::move(displayNames)),
      testMode_(testMode),
      progress_(std::move(progress)),
      skipCache_(skipCache),
      sessionPassword_(std::move(sessionPassword)) {}

BatchExtractCallback::~BatchExtractCallback() {
    utf::secureZero(passwordUsed_);
    utf::secureZero(sessionPassword_);
}

sz::HRESULT BatchExtractCallback::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_IProgress || iid == sz::kIID_IArchiveExtractCallback) {
        *outObject = static_cast<sz::IArchiveExtractCallback*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_ICryptoGetTextPassword) {
        *outObject = static_cast<sz::ICryptoGetTextPassword*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t BatchExtractCallback::AddRef() { return ++refCount_; }
uint32_t BatchExtractCallback::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT BatchExtractCallback::SetTotal(uint64_t) { return sz::kS_OK; }

sz::HRESULT BatchExtractCallback::SetCompleted(const uint64_t*) {
    if (aborted_) return sz::kE_ABORT;
    auto it = displayNames_.find(activeIndex_);
    const std::string& label = (it != displayNames_.end()) ? it->second : archivePath_;
    if (progress_ && !progress_(label, 0)) {
        aborted_ = true;
        return sz::kE_ABORT;
    }
    return sz::kS_OK;
}

sz::HRESULT BatchExtractCallback::GetStream(uint32_t index, sz::ISequentialOutStream** outStream, int32_t askExtractMode) {
    if (!outStream) return sz::kE_INVALIDARG;
    *outStream = nullptr;
    currentFileStream_.reset();
    currentNullStream_.reset();
    activeIndex_ = index;
    activeStagePath_.clear();

    auto it = displayNames_.find(index);
    if (it == displayNames_.end()) return sz::kS_OK;

    if (testMode_ || askExtractMode == sz::ExtractAskMode::kTest) {
        currentNullStream_.reset(new NullOutStream(progress_, it->second));
        currentNullStream_->AddRef();
        *outStream = currentNullStream_.get();
        return sz::kS_OK;
    }

    if (askExtractMode != sz::ExtractAskMode::kExtract) {
        return sz::kS_OK;
    }

    activeStagePath_ = (std::filesystem::path(stagingDir_) / ("item_" + std::to_string(index))).string();
    currentFileStream_ = FileOutStream::create(activeStagePath_, progress_, it->second);
    if (!currentFileStream_) {
        ioError_ = true;
        return sz::kE_FAIL;
    }
    currentFileStream_->AddRef();
    *outStream = currentFileStream_.get();
    return sz::kS_OK;
}

sz::HRESULT BatchExtractCallback::PrepareOperation(int32_t) {
    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT BatchExtractCallback::SetOperationResult(int32_t opRes) {
    if (currentFileStream_) {
        if (currentFileStream_->wasAborted()) aborted_ = true;
        if (!currentFileStream_->closeFile()) ioError_ = true;
        currentFileStream_.reset();
    }
    if (currentNullStream_) {
        if (currentNullStream_->wasAborted()) aborted_ = true;
        currentNullStream_.reset();
    }

    if (activeIndex_ != static_cast<uint32_t>(-1)) {
        itemResults_[activeIndex_] = opRes;
        if (!testMode_ && !activeStagePath_.empty()) {
            if (opRes == sz::ExtractOpResult::kOK && !aborted_) {
                stagedFiles_[activeIndex_] = activeStagePath_;
            } else {
                std::error_code ec;
                std::filesystem::remove(activeStagePath_, ec);
            }
        }
    }
    activeIndex_ = static_cast<uint32_t>(-1);
    activeStagePath_.clear();
    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT BatchExtractCallback::CryptoGetTextPassword(sz::BSTR* password) {
    if (!password) return sz::kE_INVALIDARG;
    *password = nullptr;
    passwordRequested_ = true;

    std::string pwd;
    if (!skipCache_) {
        if (!sessionPassword_.empty()) {
            pwd = sessionPassword_;
            usedCachedPassword_ = true;
        } else if (auto cached = PasswordCache::instance().get(archivePath_)) {
            pwd = *cached;
            usedCachedPassword_ = true;
        }
    }
    if (pwd.empty()) {
        auto prompted = PasswordCache::instance().promptPassword(
            archivePath_, "Enter password to extract encrypted file:");
        if (!prompted) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
        pwd = *prompted;
    }

    passwordUsed_ = pwd;
    *password = SevenZipLibrary::instance().allocBstr(pwd);
    utf::secureZero(pwd);
    return *password ? sz::kS_OK : sz::kE_OUTOFMEMORY;
}

// ============================================================================
// UpdateCallback
// ============================================================================

UpdateCallback::UpdateCallback(std::string archivePath,
                               std::vector<UpdateItem> items,
                               std::string password,
                               ProgressFn progress)
    : archivePath_(std::move(archivePath)),
      items_(std::move(items)),
      password_(std::move(password)),
      progress_(std::move(progress)) {}

UpdateCallback::~UpdateCallback() {
    utf::secureZero(password_);
}

sz::HRESULT UpdateCallback::QueryInterface(const sz::GUID& iid, void** outObject) {
    if (!outObject) return sz::kE_INVALIDARG;
    *outObject = nullptr;
    if (iid == sz::kIID_IUnknown || iid == sz::kIID_IProgress ||
        iid == sz::kIID_IArchiveUpdateCallback || iid == sz::kIID_IArchiveUpdateCallback2) {
        *outObject = static_cast<sz::IArchiveUpdateCallback2*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_ICryptoGetTextPassword) {
        *outObject = static_cast<sz::ICryptoGetTextPassword*>(this);
        AddRef();
        return sz::kS_OK;
    }
    if (iid == sz::kIID_ICryptoGetTextPassword2) {
        *outObject = static_cast<sz::ICryptoGetTextPassword2*>(this);
        AddRef();
        return sz::kS_OK;
    }
    return sz::kE_NOINTERFACE;
}

uint32_t UpdateCallback::AddRef() { return ++refCount_; }
uint32_t UpdateCallback::Release() {
    uint32_t c = --refCount_;
    if (c == 0) delete this;
    return c;
}

sz::HRESULT UpdateCallback::SetTotal(uint64_t) {
    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT UpdateCallback::SetCompleted(const uint64_t* completeValue) {
    if (aborted_) return sz::kE_ABORT;
    if (progress_ && completeValue) {
        uint64_t cur = *completeValue;
        uint64_t delta64 = (cur > lastReportedCompleted_) ? (cur - lastReportedCompleted_) : 0;
        lastReportedCompleted_ = cur;
        int delta = static_cast<int>(std::min<uint64_t>(delta64, static_cast<uint64_t>(INT_MAX)));
        if (!progress_(currentItemName_.empty() ? archivePath_ : currentItemName_, delta)) {
            aborted_ = true;
            return sz::kE_ABORT;
        }
    }
    return sz::kS_OK;
}

sz::HRESULT UpdateCallback::GetUpdateItemInfo(uint32_t index, int32_t* newData, int32_t* newProps, uint32_t* indexInArchive) {
    if (index >= items_.size()) return sz::kE_INVALIDARG;
    const auto& it = items_[index];
    if (it.isExisting) {
        if (newData) *newData = 0;
        if (newProps) *newProps = 0;
        if (indexInArchive) *indexInArchive = it.existingIndex;
    } else {
        if (newData) *newData = 1;
        if (newProps) *newProps = 1;
        if (indexInArchive) *indexInArchive = it.existingIndex; // UINT32_MAX for new, or old index for overwrite
    }
    return sz::kS_OK;
}

sz::HRESULT UpdateCallback::GetProperty(uint32_t index, sz::PROPID propID, sz::PROPVARIANT* value) {
    if (!value || index >= items_.size()) return sz::kE_INVALIDARG;
    std::memset(value, 0, sizeof(*value));
    const auto& it = items_[index];

    switch (propID) {
        case sz::PropID::kPath: {
            value->vt = sz::kVT_BSTR;
            value->bstrVal = SevenZipLibrary::instance().allocBstr(it.archivePath);
            return sz::kS_OK;
        }
        case sz::PropID::kIsDir: {
            value->vt = sz::kVT_BOOL;
            value->boolVal = it.isDir ? sz::kVARIANT_TRUE : sz::kVARIANT_FALSE;
            return sz::kS_OK;
        }
        case sz::PropID::kIsAnti: {
            value->vt = sz::kVT_BOOL;
            value->boolVal = sz::kVARIANT_FALSE;
            return sz::kS_OK;
        }
        case sz::PropID::kSize: {
            value->vt = sz::kVT_UI8;
            value->uhVal = it.isDir ? 0 : it.size;
            return sz::kS_OK;
        }
        case sz::PropID::kAttrib: {
            uint32_t winAttr = it.isDir ? 0x10u : 0x20u;
            if (it.posixMode != 0) {
                // Standard 7-Zip Unix-in-Windows-attrib convention: POSIX mode in upper 16 bits + 0x8000
                winAttr |= (it.posixMode << 16) | 0x8000u;
            }
            value->vt = sz::kVT_UI4;
            value->ulVal = winAttr;
            return sz::kS_OK;
        }
        case sz::PropID::kPosixAttrib: {
            if (it.posixMode != 0) {
                value->vt = sz::kVT_UI4;
                value->ulVal = it.posixMode;
            }
            return sz::kS_OK;
        }
        case sz::PropID::kMTime: {
            if (it.mtime.tv_sec > 0) {
                value->vt = sz::kVT_FILETIME;
                value->filetime = utf::unixTimeToFileTime(it.mtime.tv_sec, it.mtime.tv_nsec);
            }
            return sz::kS_OK;
        }
        case sz::PropID::kCTime: {
            if (it.ctime.tv_sec > 0) {
                value->vt = sz::kVT_FILETIME;
                value->filetime = utf::unixTimeToFileTime(it.ctime.tv_sec, it.ctime.tv_nsec);
            }
            return sz::kS_OK;
        }
        case sz::PropID::kATime: {
            if (it.atime.tv_sec > 0) {
                value->vt = sz::kVT_FILETIME;
                value->filetime = utf::unixTimeToFileTime(it.atime.tv_sec, it.atime.tv_nsec);
            }
            return sz::kS_OK;
        }
        case sz::PropID::kSymLink: {
            if (it.isSymlink && !it.symlinkTarget.empty()) {
                value->vt = sz::kVT_BSTR;
                value->bstrVal = SevenZipLibrary::instance().allocBstr(it.symlinkTarget);
            }
            return sz::kS_OK;
        }
        default:
            return sz::kS_OK;
    }
}

sz::HRESULT UpdateCallback::GetStream(uint32_t index, sz::ISequentialInStream** inStream) {
    if (!inStream || index >= items_.size()) return sz::kE_INVALIDARG;
    *inStream = nullptr;

    const auto& it = items_[index];
    currentItemName_ = it.archivePath;
    if (progress_ && !progress_(currentItemName_, 0)) {
        aborted_ = true;
        return sz::kE_ABORT;
    }

    if (it.isDir || it.isSymlink) {
        return sz::kS_OK;
    }

    auto stream = FileInStream::open(it.diskPath);
    if (!stream) {
        readError_ = true;
        return sz::kE_FAIL;
    }
    *inStream = stream.detach();
    return sz::kS_OK;
}

sz::HRESULT UpdateCallback::SetOperationResult(int32_t operationResult) {
    lastOpResult_ = operationResult;
    return aborted_ ? sz::kE_ABORT : sz::kS_OK;
}

sz::HRESULT UpdateCallback::GetVolumeSize(uint32_t, uint64_t*) {
    return sz::kS_FALSE;
}

sz::HRESULT UpdateCallback::GetVolumeStream(uint32_t, sz::ISequentialOutStream**) {
    return sz::kS_FALSE;
}

sz::HRESULT UpdateCallback::CryptoGetTextPassword(sz::BSTR* password) {
    if (!password) return sz::kE_INVALIDARG;
    *password = nullptr;

    if (password_.empty()) {
        if (auto cached = PasswordCache::instance().get(archivePath_)) {
            password_ = *cached;
        } else {
            auto prompted = PasswordCache::instance().promptPassword(
                archivePath_, "Enter password for existing encrypted archive:");
            if (!prompted) {
                aborted_ = true;
                return sz::kE_ABORT;
            }
            password_ = *prompted;
        }
    }

    *password = SevenZipLibrary::instance().allocBstr(password_);
    return *password ? sz::kS_OK : sz::kE_OUTOFMEMORY;
}

sz::HRESULT UpdateCallback::CryptoGetTextPassword2(int32_t* passwordIsDefined, sz::BSTR* password) {
    if (!passwordIsDefined || !password) return sz::kE_INVALIDARG;
    *password = nullptr;
    if (password_.empty()) {
        *passwordIsDefined = 0;
        return sz::kS_OK;
    }
    *passwordIsDefined = 1;
    *password = SevenZipLibrary::instance().allocBstr(password_);
    return *password ? sz::kS_OK : sz::kE_OUTOFMEMORY;
}
