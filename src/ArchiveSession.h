#pragma once

#include "SevenZipAbi.h"
#include "SevenZipLibrary.h"
#include "SevenZipStreams.h"
#include "wcxplugin.h"

#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct ArchiveItemInfo {
    uint32_t index = 0;
    std::string path;         // Normalized internal path (forward slashes)
    bool isDir = false;
    bool isEncrypted = false;
    bool isAnti = false;
    uint64_t size = 0;
    uint64_t packSize = 0;
    uint32_t crc = 0;
    uint32_t winAttr = 0;
    uint32_t posixMode = 0;
    uint32_t blockIndex = 0;
    bool hasBlock = false;
    std::string symlinkTarget;
    sz::FILETIME mtime{};
    bool hasMtime = false;
};

struct OpenedArchive {
    FormatInfo format;
    bool hasFormat = false;
    sz::ComPtr<sz::IInStream> stream;
    sz::ComPtr<sz::IInArchive> archive;
    // If opened through a split (.001) outer container, keep outer objects alive
    sz::ComPtr<sz::IInStream> outerStream;
    sz::ComPtr<sz::IInArchive> outerArchive;
    bool headersEncrypted = false;
    std::string usedPassword;
    int wcxError = E_SUCCESS;

    OpenedArchive() = default;
    OpenedArchive(OpenedArchive&&) noexcept = default;
    OpenedArchive& operator=(OpenedArchive&&) noexcept = default;
    OpenedArchive(const OpenedArchive&) = delete;
    OpenedArchive& operator=(const OpenedArchive&) = delete;
    ~OpenedArchive();
};

// Shared helper to open any 7z.so-supported archive with format auto-detection
// and cached-password / interactive-prompt retry logic.
OpenedArchive openArchiveWithAutoDetect(const std::string& archivePath, bool allowPrompt = true);

// Read metadata for item `index` of an opened archive.
ArchiveItemInfo readArchiveItemInfo(sz::IInArchive* archive,
                                    const FormatInfo* format,
                                    const std::string& archivePath,
                                    uint32_t index);

// Live WCX archive session (returned as HANDLE from OpenArchive / OpenArchiveW).
class ArchiveSession {
public:
    static std::unique_ptr<ArchiveSession> open(const std::string& archivePath,
                                                int openMode,
                                                int& outError);
    ~ArchiveSession();

    void setProcessDataProcAnsi(tProcessDataProc fn) { procAnsi_ = fn; }
    void setProcessDataProcWide(tProcessDataProcW fn) { procWide_ = fn; }
    void setChangeVolProcAnsi(tChangeVolProc fn) { volAnsi_ = fn; }
    void setChangeVolProcWide(tChangeVolProcW fn) { volWide_ = fn; }

    // Advance to next item and populate WCX header struct.
    // Returns E_SUCCESS or E_END_ARCHIVE.
    int readNextHeader(ArchiveItemInfo& outItem);

    // Fill specific WCX structs from an ArchiveItemInfo.
    void fillHeaderData(const ArchiveItemInfo& item, tHeaderData* hdr) const;
    void fillHeaderDataEx(const ArchiveItemInfo& item, tHeaderDataEx* hdr) const;
    void fillHeaderDataExW(const ArchiveItemInfo& item, tHeaderDataExW* hdr) const;

    // Extract / Test / Skip the current item returned by readNextHeader().
    int processCurrentItem(int operation, const std::string& destPath, const std::string& destName);

    const std::string& archivePath() const { return archivePath_; }

private:
    ArchiveSession() = default;

    bool reportProgress(const std::string& fileName, int bytesDelta) const;
    int32_t computeWcxFileAttr(const ArchiveItemInfo& item) const;
    int ensureSolidBlockBatched(uint32_t blockIndex, bool testMode);
    bool ensureStagingDir();
    int deliverStagedFile(uint32_t idx, const std::string& fullDest, const struct timespec& mtime);

    std::string archivePath_;
    int openMode_ = PK_OM_LIST;
    FormatInfo format_;
    sz::ComPtr<sz::IInStream> stream_;
    sz::ComPtr<sz::IInArchive> archive_;
    sz::ComPtr<sz::IInStream> outerStream_;
    sz::ComPtr<sz::IInArchive> outerArchive_;
    // Session-scoped password (for single F3/F5 operation even if "Remember password" is unchecked)
    std::string sessionPassword_;

    bool isSolidArchive_ = false;
    uint32_t numItems_ = 0;
    uint32_t nextIndex_ = 0;
    uint32_t extractedOrTestedCount_ = 0;
    bool hasCurrent_ = false;
    ArchiveItemInfo currentItem_;

    // O(N) solid-block batch staging state (created lazily on 2nd extracted item)
    void buildSolidBlockIndex();
    bool solidBlockIndexBuilt_ = false;
    std::unordered_map<uint32_t, std::vector<uint32_t>> solidBlockItems_;
    std::string stagingDir_;
    std::unordered_map<uint32_t, std::string> stagedFiles_;
    std::unordered_map<uint32_t, int32_t> batchTestResults_;

    tProcessDataProc  procAnsi_ = nullptr;
    tProcessDataProcW procWide_ = nullptr;
    tChangeVolProc    volAnsi_  = nullptr;
    tChangeVolProcW   volWide_  = nullptr;
};
