#pragma once

#include "SevenZipAbi.h"
#include "SevenZipLibrary.h"

#include <atomic>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Progress callback: returns true to continue, false if user cancelled.
using ProgressFn = std::function<bool(const std::string& fileName, int bytesDelta)>;

// POSIX file-backed IInStream + IStreamGetSize (64-bit offsets).
class FileInStream final : public sz::IInStream, public sz::IStreamGetSize {
public:
    static sz::ComPtr<FileInStream> open(const std::string& path);

    // IUnknown
    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    // ISequentialInStream / IInStream
    sz::HRESULT Read(void* data, uint32_t size, uint32_t* processedSize) override;
    sz::HRESULT Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) override;

    // IStreamGetSize
    sz::HRESULT GetSize(uint64_t* size) override;

    uint64_t fileSize() const { return size_; }

private:
    FileInStream(int fd, uint64_t size);
    ~FileInStream();

    std::atomic<uint32_t> refCount_{1};
    int fd_ = -1;
    uint64_t size_ = 0;
};

// POSIX file-backed IOutStream (64-bit offsets) with optional progress/cancel callback.
class FileOutStream final : public sz::IOutStream {
public:
    static sz::ComPtr<FileOutStream> create(const std::string& path,
                                            ProgressFn progress = {},
                                            std::string displayName = {});

    // Atomically create a new private (0600) temporary file using O_CREAT | O_EXCL.
    // Populates outTempPath on success.
    static sz::ComPtr<FileOutStream> createExclusiveTemp(const std::string& targetArchivePath,
                                                         std::string& outTempPath);

    // IUnknown
    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    // ISequentialOutStream / IOutStream
    sz::HRESULT Write(const void* data, uint32_t size, uint32_t* processedSize) override;
    sz::HRESULT Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) override;
    sz::HRESULT SetSize(uint64_t newSize) override;

    bool closeFile();
    bool wasAborted() const { return aborted_; }
    uint64_t bytesWritten() const { return totalWritten_; }

private:
    FileOutStream(int fd, ProgressFn progress, std::string displayName);
    ~FileOutStream();

    std::atomic<uint32_t> refCount_{1};
    int fd_ = -1;
    ProgressFn progress_;
    std::string displayName_;
    uint64_t totalWritten_ = 0;
    bool aborted_ = false;
};

// Null output stream for PK_TEST mode (verifies decompression/CRC without writing to disk).
class NullOutStream final : public sz::ISequentialOutStream {
public:
    NullOutStream(ProgressFn progress, std::string displayName);

    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    sz::HRESULT Write(const void* data, uint32_t size, uint32_t* processedSize) override;

    bool wasAborted() const { return aborted_; }

private:
    ~NullOutStream() = default;

    std::atomic<uint32_t> refCount_{1};
    ProgressFn progress_;
    std::string displayName_;
    bool aborted_ = false;
};

// Callback for IInArchive::Open (multi-volume support + header password handling).
class OpenCallback final : public sz::IArchiveOpenCallback,
                           public sz::IArchiveOpenVolumeCallback,
                           public sz::ICryptoGetTextPassword {
public:
    explicit OpenCallback(std::string archivePath, bool allowPrompt = true,
                          std::optional<std::string> forcedPassword = std::nullopt);

    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    // IArchiveOpenCallback
    sz::HRESULT SetTotal(const uint64_t* files, const uint64_t* bytes) override;
    sz::HRESULT SetCompleted(const uint64_t* files, const uint64_t* bytes) override;

    // IArchiveOpenVolumeCallback
    sz::HRESULT GetProperty(sz::PROPID propID, sz::PROPVARIANT* value) override;
    sz::HRESULT GetStream(const sz::OLECHAR* name, sz::IInStream** inStream) override;

    // ICryptoGetTextPassword
    sz::HRESULT CryptoGetTextPassword(sz::BSTR* password) override;

    bool passwordRequested() const { return passwordRequested_; }
    bool usedCachedPassword() const { return usedCachedPassword_; }
    bool wasAborted() const { return aborted_; }
    const std::string& passwordUsed() const { return passwordUsed_; }

private:
    ~OpenCallback();

    std::atomic<uint32_t> refCount_{1};
    std::string archivePath_;
    std::string archiveDir_;
    std::string currentVolPath_;
    bool allowPrompt_ = true;
    std::optional<std::string> forcedPassword_;
    bool passwordRequested_ = false;
    bool usedCachedPassword_ = false;
    bool aborted_ = false;
    std::string passwordUsed_;
};

// Callback for IInArchive::Extract (extracting or testing a single item).
class ExtractCallback final : public sz::IArchiveExtractCallback,
                              public sz::ICryptoGetTextPassword {
public:
    ExtractCallback(std::string archivePath,
                    uint32_t targetIndex,
                    std::string destPath,
                    std::string itemDisplayName,
                    bool testMode,
                    bool isDir,
                    std::string symlinkTarget,
                    uint32_t posixMode,
                    struct timespec mtime,
                    ProgressFn progress,
                    bool skipCache = false,
                    std::string sessionPassword = {});

    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    // IProgress
    sz::HRESULT SetTotal(uint64_t total) override;
    sz::HRESULT SetCompleted(const uint64_t* completeValue) override;

    // IArchiveExtractCallback
    sz::HRESULT GetStream(uint32_t index, sz::ISequentialOutStream** outStream, int32_t askExtractMode) override;
    sz::HRESULT PrepareOperation(int32_t askExtractMode) override;
    sz::HRESULT SetOperationResult(int32_t opRes) override;

    // ICryptoGetTextPassword
    sz::HRESULT CryptoGetTextPassword(sz::BSTR* password) override;

    int32_t opResult() const { return opResult_; }
    bool passwordRequested() const { return passwordRequested_; }
    bool usedCachedPassword() const { return usedCachedPassword_; }
    bool wasAborted() const { return aborted_; }
    bool ioError() const { return ioError_; }
    const std::string& passwordUsed() const { return passwordUsed_; }

private:
    ~ExtractCallback();

    std::atomic<uint32_t> refCount_{1};
    std::string archivePath_;
    uint32_t targetIndex_ = 0;
    std::string destPath_;
    std::string itemDisplayName_;
    bool testMode_ = false;
    bool isDir_ = false;
    std::string symlinkTarget_;
    uint32_t posixMode_ = 0;
    struct timespec mtime_{0, 0};
    ProgressFn progress_;
    bool skipCache_ = false;
    std::string sessionPassword_;

    sz::ComPtr<FileOutStream> currentFileStream_;
    sz::ComPtr<NullOutStream> currentNullStream_;
    int32_t opResult_ = sz::ExtractOpResult::kOK;
    bool passwordRequested_ = false;
    bool usedCachedPassword_ = false;
    bool aborted_ = false;
    bool ioError_ = false;
    std::string passwordUsed_;
};

// Batch callback for O(N) extraction/testing of an entire solid block in one Extract() pass.
class BatchExtractCallback final : public sz::IArchiveExtractCallback,
                                   public sz::ICryptoGetTextPassword {
public:
    BatchExtractCallback(std::string archivePath,
                         std::string stagingDir,
                         std::unordered_map<uint32_t, std::string> displayNames,
                         bool testMode,
                         ProgressFn progress,
                         bool skipCache = false,
                         std::string sessionPassword = {});

    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    sz::HRESULT SetTotal(uint64_t total) override;
    sz::HRESULT SetCompleted(const uint64_t* completeValue) override;

    sz::HRESULT GetStream(uint32_t index, sz::ISequentialOutStream** outStream, int32_t askExtractMode) override;
    sz::HRESULT PrepareOperation(int32_t askExtractMode) override;
    sz::HRESULT SetOperationResult(int32_t opRes) override;

    sz::HRESULT CryptoGetTextPassword(sz::BSTR* password) override;

    const std::unordered_map<uint32_t, std::string>& stagedFiles() const { return stagedFiles_; }
    const std::unordered_map<uint32_t, int32_t>& itemResults() const { return itemResults_; }
    bool passwordRequested() const { return passwordRequested_; }
    bool usedCachedPassword() const { return usedCachedPassword_; }
    bool wasAborted() const { return aborted_; }
    bool ioError() const { return ioError_; }
    const std::string& passwordUsed() const { return passwordUsed_; }

private:
    ~BatchExtractCallback();

    std::atomic<uint32_t> refCount_{1};
    std::string archivePath_;
    std::string stagingDir_;
    std::unordered_map<uint32_t, std::string> displayNames_;
    bool testMode_ = false;
    ProgressFn progress_;
    bool skipCache_ = false;
    std::string sessionPassword_;

    uint32_t activeIndex_ = static_cast<uint32_t>(-1);
    std::string activeStagePath_;
    sz::ComPtr<FileOutStream> currentFileStream_;
    sz::ComPtr<NullOutStream> currentNullStream_;

    std::unordered_map<uint32_t, std::string> stagedFiles_;
    std::unordered_map<uint32_t, int32_t> itemResults_;
    bool passwordRequested_ = false;
    bool usedCachedPassword_ = false;
    bool aborted_ = false;
    bool ioError_ = false;
    std::string passwordUsed_;
};

// Descriptor for a single item in IOutArchive::UpdateItems.
struct UpdateItem {
    bool isExisting = false;
    uint32_t existingIndex = static_cast<uint32_t>(-1);

    // For new/replaced items:
    std::string archivePath;     // Internal normalized path inside archive
    std::string diskPath;        // Source path on disk
    bool isDir = false;
    bool isSymlink = false;
    std::string symlinkTarget;
    uint64_t size = 0;
    uint32_t posixMode = 0;
    struct timespec mtime{0, 0};
    struct timespec ctime{0, 0};
    struct timespec atime{0, 0};
};

// Callback for IOutArchive::UpdateItems (creating, updating, encrypting, deleting).
// Implements BOTH ICryptoGetTextPassword (read/decrypt existing solid blocks/headers)
// AND ICryptoGetTextPassword2 (encrypt newly added items & headers).
class UpdateCallback final : public sz::IArchiveUpdateCallback2,
                             public sz::ICryptoGetTextPassword,
                             public sz::ICryptoGetTextPassword2 {
public:
    UpdateCallback(std::string archivePath,
                   std::vector<UpdateItem> items,
                   std::string password,
                   ProgressFn progress);

    sz::HRESULT QueryInterface(const sz::GUID& iid, void** outObject) override;
    uint32_t AddRef() override;
    uint32_t Release() override;

    // IProgress
    sz::HRESULT SetTotal(uint64_t total) override;
    sz::HRESULT SetCompleted(const uint64_t* completeValue) override;

    // IArchiveUpdateCallback
    sz::HRESULT GetUpdateItemInfo(uint32_t index, int32_t* newData, int32_t* newProps, uint32_t* indexInArchive) override;
    sz::HRESULT GetProperty(uint32_t index, sz::PROPID propID, sz::PROPVARIANT* value) override;
    sz::HRESULT GetStream(uint32_t index, sz::ISequentialInStream** inStream) override;
    sz::HRESULT SetOperationResult(int32_t operationResult) override;

    // IArchiveUpdateCallback2
    sz::HRESULT GetVolumeSize(uint32_t index, uint64_t* size) override;
    sz::HRESULT GetVolumeStream(uint32_t index, sz::ISequentialOutStream** volumeStream) override;

    // ICryptoGetTextPassword (for reading/repacking existing encrypted blocks)
    sz::HRESULT CryptoGetTextPassword(sz::BSTR* password) override;

    // ICryptoGetTextPassword2 (for encrypting new/updated items)
    sz::HRESULT CryptoGetTextPassword2(int32_t* passwordIsDefined, sz::BSTR* password) override;

    bool wasAborted() const { return aborted_; }
    bool hadReadError() const { return readError_; }
    int32_t lastOpResult() const { return lastOpResult_; }

private:
    ~UpdateCallback();

    std::atomic<uint32_t> refCount_{1};
    std::string archivePath_;
    std::vector<UpdateItem> items_;
    std::string password_;
    ProgressFn progress_;
    uint64_t lastReportedCompleted_ = 0;
    std::string currentItemName_;
    bool aborted_ = false;
    bool readError_ = false;
    int32_t lastOpResult_ = 0;
};
