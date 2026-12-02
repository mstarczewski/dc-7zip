#include "ArchiveSession.h"
#include "PasswordCache.h"
#include "Settings.h"
#include "UtfUtils.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <filesystem>

namespace {

std::string deriveSingleStreamItemName(const FormatInfo* format, const std::string& archivePath) {
    const std::string fname = std::filesystem::path(archivePath).filename().string();
    const size_t dot = fname.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        const std::string stem = fname.substr(0, dot);
        const std::string ext = utf::toLowerAscii(fname.substr(dot + 1));
        if (format) {
            const std::string addExt = format->addExtensionFor(ext);
            if (!addExt.empty()) {
                return stem + addExt;
            }
        }
        return stem;
    }
    return fname.empty() ? "content" : (fname + ".bin");
}

} // namespace

OpenedArchive::~OpenedArchive() {
    utf::secureZero(usedPassword);
}

OpenedArchive openArchiveWithAutoDetect(const std::string& archivePath, bool allowPrompt) {
    OpenedArchive res;
    auto& lib = SevenZipLibrary::instance();
    if (!lib.ensureLoaded()) {
        res.wcxError = E_EOPEN;
        return res;
    }

    auto stream = FileInStream::open(archivePath);
    if (!stream) {
        res.wcxError = E_EOPEN;
        return res;
    }

    const auto candidates = lib.candidateFormatsForOpen(archivePath);
    if (candidates.empty()) {
        res.wcxError = E_UNKNOWN_FORMAT;
        return res;
    }

    const uint64_t maxCheckStartPos = 4ULL * 1024ULL * 1024ULL; // 4 MiB (handles SFX stubs)

    for (const FormatInfo& fmt : candidates) {
        auto inArc = lib.createInArchive(fmt.clsid);
        if (!inArc) continue;

        // Try opening; if cached password fails on encrypted headers, invalidate & retry once with prompt.
        for (int attempt = 0; attempt < 2; ++attempt) {
            uint64_t newPos = 0;
            stream->Seek(0, sz::kSTREAM_SEEK_SET, &newPos);

            const bool promptThisAttempt = allowPrompt;
            sz::ComPtr<OpenCallback> cb(new OpenCallback(archivePath, promptThisAttempt), false);
            sz::HRESULT hr = inArc->Open(stream.get(), &maxCheckStartPos, cb.get());

            if (hr == sz::kS_OK) {
                // If this is a multi-volume Split (.001) archive, transparently unwrap
                // the combined inner stream (e.g. multi.7z.001 -> multi.7z -> inner files)!
                if (utf::toLowerAscii(fmt.name) == "split") {
                    sz::IInArchiveGetStream* rawGetStream = nullptr;
                    if (sz::succeeded(inArc->QueryInterface(lib.iidInArchiveGetStream(),
                                                            reinterpret_cast<void**>(&rawGetStream))) && rawGetStream) {
                        sz::ComPtr<sz::IInArchiveGetStream> getStream(rawGetStream, false);
                        sz::ISequentialInStream* rawSeq = nullptr;
                        if (sz::succeeded(getStream->GetStream(0, &rawSeq)) && rawSeq) {
                            sz::ComPtr<sz::ISequentialInStream> seq(rawSeq, false);
                            sz::IInStream* rawInnerStream = nullptr;
                            if (sz::succeeded(seq->QueryInterface(sz::kIID_IInStream,
                                                                  reinterpret_cast<void**>(&rawInnerStream))) && rawInnerStream) {
                                sz::ComPtr<sz::IInStream> innerStream(rawInnerStream, false);
                                std::string innerHint = archivePath;
                                if (innerHint.size() > 4 && innerHint.compare(innerHint.size() - 4, 4, ".001") == 0) {
                                    innerHint.resize(innerHint.size() - 4);
                                }
                                auto fmtsSnap = lib.formatsSnapshot();
                                std::vector<FormatInfo> innerCands;
                                const std::string innerExt = [&]() {
                                    auto fn = std::filesystem::path(innerHint).filename().string();
                                    auto d = fn.rfind('.');
                                    return (d != std::string::npos && d + 1 < fn.size())
                                        ? utf::toLowerAscii(fn.substr(d + 1)) : std::string{};
                                }();
                                if (fmtsSnap) {
                                    for (const auto& f : *fmtsSnap) {
                                        if (!innerExt.empty() && f.hasExtension(innerExt)) innerCands.push_back(f);
                                    }
                                }
                                for (const FormatInfo& innerFmt : innerCands) {
                                    auto innerArc = lib.createInArchive(innerFmt.clsid);
                                    if (!innerArc) continue;
                                    for (int ia = 0; ia < 2; ++ia) {
                                        uint64_t pos0 = 0;
                                        innerStream->Seek(0, sz::kSTREAM_SEEK_SET, &pos0);
                                        sz::ComPtr<OpenCallback> icb(new OpenCallback(archivePath, allowPrompt), false);
                                        sz::HRESULT ihr = innerArc->Open(innerStream.get(), &maxCheckStartPos, icb.get());
                                        if (ihr == sz::kS_OK) {
                                            res.format = innerFmt;
                                            res.hasFormat = true;
                                            res.outerStream = sz::ComPtr<sz::IInStream>(stream.detach(), false);
                                            res.outerArchive = std::move(inArc);
                                            res.stream = std::move(innerStream);
                                            res.archive = std::move(innerArc);
                                            res.headersEncrypted = icb->passwordRequested();
                                            res.usedPassword = icb->passwordUsed();
                                            res.wcxError = E_SUCCESS;
                                            return res;
                                        }
                                        if (icb->wasAborted()) {
                                            inArc->Close();
                                            res.wcxError = E_EABORTED;
                                            return res;
                                        }
                                        if (icb->passwordRequested()) {
                                            PasswordCache::instance().invalidate(archivePath);
                                            if (ia == 0 && icb->usedCachedPassword() && allowPrompt) continue;
                                            inArc->Close();
                                            res.wcxError = E_BAD_DATA;
                                            return res;
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }

                res.format = fmt;
                res.hasFormat = true;
                res.stream = sz::ComPtr<sz::IInStream>(stream.detach(), false);
                res.archive = std::move(inArc);
                res.headersEncrypted = cb->passwordRequested();
                res.usedPassword = cb->passwordUsed();
                res.wcxError = E_SUCCESS;
                return res;
            }

            if (cb->wasAborted()) {
                res.wcxError = E_EABORTED;
                return res;
            }

            if (cb->passwordRequested()) {
                // Wrong password (cached or user-entered).
                PasswordCache::instance().invalidate(archivePath);
                if (attempt == 0 && cb->usedCachedPassword() && allowPrompt) {
                    continue; // Retry immediately with interactive prompt
                }
                res.wcxError = E_BAD_DATA;
                return res;
            }

            // Format didn't match; try next candidate format
            break;
        }
    }

    res.wcxError = E_UNKNOWN_FORMAT;
    return res;
}

ArchiveItemInfo readArchiveItemInfo(sz::IInArchive* archive,
                                    const FormatInfo* format,
                                    const std::string& archivePath,
                                    uint32_t index) {
    ArchiveItemInfo item;
    item.index = index;

    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kPath, pv.raw())) && pv.isString()) {
            item.path = utf::normalizeArchivePath(pv.asUtf8());
        }
    }
    if (item.path.empty()) {
        item.path = deriveSingleStreamItemName(format, archivePath);
    }

    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kIsDir, pv.raw()))) {
            item.isDir = pv.asBool(false);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kEncrypted, pv.raw()))) {
            item.isEncrypted = pv.asBool(false);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kIsAnti, pv.raw()))) {
            item.isAnti = pv.asBool(false);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kSize, pv.raw()))) {
            item.size = pv.asUInt64(0);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kPackSize, pv.raw()))) {
            item.packSize = pv.asUInt64(0);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kCRC, pv.raw()))) {
            item.crc = pv.asUInt32(0);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kAttrib, pv.raw()))) {
            item.winAttr = pv.asUInt32(0);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kPosixAttrib, pv.raw()))) {
            item.posixMode = pv.asUInt32(0);
        }
    }
    // Extract Unix mode stored in upper 16 bits of Windows attrib (used by 7z/zip)
    if (item.posixMode == 0 && (item.winAttr & 0xFFFF0000u) != 0) {
        uint32_t hi = (item.winAttr >> 16) & 0xFFFFu;
        if ((hi & S_IFMT) != 0 || (hi & 0777u) != 0) {
            item.posixMode = hi;
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kSymLink, pv.raw())) && pv.isString()) {
            item.symlinkTarget = pv.asUtf8();
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kMTime, pv.raw()))) {
            item.hasMtime = pv.asFileTime(item.mtime);
        }
    }
    {
        PropVariant pv;
        if (sz::succeeded(archive->GetProperty(index, sz::PropID::kBlock, pv.raw())) && !pv.isEmpty()) {
            item.blockIndex = pv.asUInt32(0);
            item.hasBlock = true;
        }
    }

    return item;
}

// ============================================================================
// ArchiveSession
// ============================================================================

std::unique_ptr<ArchiveSession> ArchiveSession::open(const std::string& archivePath,
                                                     int openMode,
                                                     int& outError) {
    OpenedArchive opened = openArchiveWithAutoDetect(archivePath, /*allowPrompt=*/true);
    if (opened.wcxError != E_SUCCESS || !opened.archive) {
        outError = opened.wcxError;
        return nullptr;
    }

    uint32_t count = 0;
    if (!sz::succeeded(opened.archive->GetNumberOfItems(&count))) {
        opened.archive->Close();
        outError = E_BAD_ARCHIVE;
        return nullptr;
    }

    std::unique_ptr<ArchiveSession> session(new ArchiveSession());
    session->archivePath_ = archivePath;
    session->openMode_ = openMode;
    session->format_ = opened.format;
    session->stream_ = std::move(opened.stream);
    session->archive_ = std::move(opened.archive);
    session->outerStream_ = std::move(opened.outerStream);
    session->outerArchive_ = std::move(opened.outerArchive);
    session->sessionPassword_ = opened.usedPassword;
    session->numItems_ = count;
    session->nextIndex_ = 0;

    // Detect solid archives (7z, tar+solid, etc.) for O(N) multi-file extraction
    {
        PropVariant pv;
        if (sz::succeeded(session->archive_->GetArchiveProperty(sz::PropID::kSolid, pv.raw()))) {
            session->isSolidArchive_ = pv.asBool(false);
        }
    }
    if (!session->isSolidArchive_ && utf::toLowerAscii(session->format_.name) == "7z" && count >= 2) {
        // Some 7z handlers don't populate archive-level kpidSolid; kpidBlock per item decides.
        session->isSolidArchive_ = true;
    }

    outError = E_SUCCESS;
    return session;
}

ArchiveSession::~ArchiveSession() {
    utf::secureZero(sessionPassword_);
    if (!stagingDir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(stagingDir_, ec);
        stagingDir_.clear();
    }
    stagedFiles_.clear();
    batchTestResults_.clear();
    if (archive_) {
        archive_->Close();
        archive_.reset();
    }
    stream_.reset();
    if (outerArchive_) {
        outerArchive_->Close();
        outerArchive_.reset();
    }
    outerStream_.reset();
}

int ArchiveSession::readNextHeader(ArchiveItemInfo& outItem) {
    while (nextIndex_ < numItems_) {
        ArchiveItemInfo item = readArchiveItemInfo(archive_.get(), &format_, archivePath_, nextIndex_);
        ++nextIndex_;
        if (item.isAnti) continue; // Skip anti-items
        currentItem_ = item;
        hasCurrent_ = true;
        outItem = std::move(item);
        return E_SUCCESS;
    }
    hasCurrent_ = false;
    return E_END_ARCHIVE;
}

int32_t ArchiveSession::computeWcxFileAttr(const ArchiveItemInfo& item) const {
    // Double Commander on Linux expects POSIX st_mode in the lower 16 bits of FileAttr
    // (S_IFDIR / S_IFREG / S_IFLNK | permission bits), NOT shifted << 16.
    uint32_t perm = item.posixMode & 07777u;
    if (item.isDir) {
        if (perm == 0) perm = 0755u;
        return static_cast<int32_t>(S_IFDIR | perm);
    }
    if (!item.symlinkTarget.empty()) {
        if (perm == 0) perm = 0777u;
        return static_cast<int32_t>(S_IFLNK | perm);
    }
    if (perm == 0) {
        perm = (item.winAttr & WCX_FA_READONLY) ? 0444u : 0644u;
    }
    return static_cast<int32_t>(S_IFREG | perm);
}

void ArchiveSession::fillHeaderData(const ArchiveItemInfo& item, tHeaderData* hdr) const {
    std::memset(hdr, 0, sizeof(*hdr));
    utf::copyUtf8ToAnsiBuf(archivePath_, hdr->ArcName, sizeof(hdr->ArcName));
    utf::copyUtf8ToAnsiBuf(item.path, hdr->FileName, sizeof(hdr->FileName));
    hdr->Flags    = item.isEncrypted ? 0x04 : 0;
    hdr->PackSize = static_cast<int32_t>(std::min<uint64_t>(item.packSize, 0x7FFFFFFFULL));
    hdr->UnpSize  = static_cast<int32_t>(std::min<uint64_t>(item.size, 0x7FFFFFFFULL));
    hdr->HostOS   = WCX_HOST_OS_UNIX;
    hdr->FileCRC  = static_cast<int32_t>(item.crc);
    hdr->FileTime = item.hasMtime ? utf::fileTimeToDosTime(item.mtime) : 0;
    hdr->FileAttr = computeWcxFileAttr(item);
}

void ArchiveSession::fillHeaderDataEx(const ArchiveItemInfo& item, tHeaderDataEx* hdr) const {
    std::memset(hdr, 0, sizeof(*hdr));
    utf::copyUtf8ToAnsiBuf(archivePath_, hdr->ArcName, sizeof(hdr->ArcName));
    utf::copyUtf8ToAnsiBuf(item.path, hdr->FileName, sizeof(hdr->FileName));
    hdr->Flags        = item.isEncrypted ? 0x04 : 0;
    hdr->PackSize     = static_cast<uint32_t>(item.packSize & 0xFFFFFFFFULL);
    hdr->PackSizeHigh = static_cast<uint32_t>(item.packSize >> 32);
    hdr->UnpSize      = static_cast<uint32_t>(item.size & 0xFFFFFFFFULL);
    hdr->UnpSizeHigh  = static_cast<uint32_t>(item.size >> 32);
    hdr->HostOS       = WCX_HOST_OS_UNIX;
    hdr->FileCRC      = static_cast<int32_t>(item.crc);
    hdr->FileTime     = item.hasMtime ? utf::fileTimeToDosTime(item.mtime) : 0;
    hdr->FileAttr     = computeWcxFileAttr(item);
}

void ArchiveSession::fillHeaderDataExW(const ArchiveItemInfo& item, tHeaderDataExW* hdr) const {
    std::memset(hdr, 0, sizeof(*hdr));
    utf::copyUtf8ToUtf16Buf(archivePath_, hdr->ArcName, sizeof(hdr->ArcName) / sizeof(WCHAR));
    utf::copyUtf8ToUtf16Buf(item.path, hdr->FileName, sizeof(hdr->FileName) / sizeof(WCHAR));
    hdr->Flags        = item.isEncrypted ? 0x04 : 0;
    hdr->PackSize     = static_cast<uint32_t>(item.packSize & 0xFFFFFFFFULL);
    hdr->PackSizeHigh = static_cast<uint32_t>(item.packSize >> 32);
    hdr->UnpSize      = static_cast<uint32_t>(item.size & 0xFFFFFFFFULL);
    hdr->UnpSizeHigh  = static_cast<uint32_t>(item.size >> 32);
    hdr->HostOS       = WCX_HOST_OS_UNIX;
    hdr->FileCRC      = static_cast<int32_t>(item.crc);
    hdr->FileTime     = item.hasMtime ? utf::fileTimeToDosTime(item.mtime) : 0;
    hdr->FileAttr     = computeWcxFileAttr(item);
}

bool ArchiveSession::reportProgress(const std::string& fileName, int bytesDelta) const {
    if (procWide_) {
        std::u16string u16 = utf::utf8ToUtf16(fileName);
        return procWide_(reinterpret_cast<WCHAR*>(u16.data()), bytesDelta) != 0;
    }
    if (procAnsi_) {
        std::string copy = fileName;
        return procAnsi_(copy.data(), bytesDelta) != 0;
    }
    return true;
}

namespace {

int mapExtractOpResToWcx(int32_t opRes) {
    switch (opRes) {
        case sz::ExtractOpResult::kOK:                return E_SUCCESS;
        case sz::ExtractOpResult::kCRCError:
        case sz::ExtractOpResult::kDataError:
        case sz::ExtractOpResult::kWrongPassword:     return E_BAD_DATA;
        case sz::ExtractOpResult::kUnsupportedMethod: return E_NOT_SUPPORTED;
        case sz::ExtractOpResult::kHeadersError:
        case sz::ExtractOpResult::kUnexpectedEnd:
        case sz::ExtractOpResult::kIsNotArc:          return E_BAD_ARCHIVE;
        default:                                      return E_BAD_DATA;
    }
}

} // namespace

bool ArchiveSession::ensureStagingDir() {
    if (!stagingDir_.empty()) return true;
    static std::atomic<uint64_t> seq{0};
    std::error_code ec;
    auto base = std::filesystem::temp_directory_path(ec);
    if (ec || base.empty()) base = "/tmp";
    for (int i = 0; i < 100; ++i) {
        auto cand = base / ("dc7zip_solid_" + std::to_string(::getpid()) + "_" + std::to_string(++seq));
        if (::mkdir(cand.c_str(), 0700) == 0) {
            stagingDir_ = cand.string();
            return true;
        }
    }
    return false;
}

void ArchiveSession::buildSolidBlockIndex() {
    if (solidBlockIndexBuilt_) return;
    solidBlockIndexBuilt_ = true;
    // Single O(N) pass querying ONLY kpidBlock (fast, avoids O(B*N) COM scans)
    for (uint32_t k = 0; k < numItems_; ++k) {
        PropVariant pv;
        if (sz::succeeded(archive_->GetProperty(k, sz::PropID::kBlock, pv.raw())) && !pv.isEmpty()) {
            solidBlockItems_[pv.asUInt32(0)].push_back(k);
        }
    }
}

int ArchiveSession::ensureSolidBlockBatched(uint32_t blockIndex, bool testMode) {
    // Cap staged solid batch to 256 MiB on disk to keep /tmp usage bounded.
    constexpr uint64_t kMaxBatchBytes = 256ULL * 1024ULL * 1024ULL;

    buildSolidBlockIndex();
    auto blkIt = solidBlockItems_.find(blockIndex);
    if (blkIt == solidBlockItems_.end() || blkIt->second.size() < 2) {
        return E_NOT_SUPPORTED;
    }

    std::vector<uint32_t> indices;
    std::unordered_map<uint32_t, std::string> displayNames;
    uint64_t totalBytes = 0;

    for (uint32_t k : blkIt->second) {
        if (k < currentItem_.index) continue;
        if (testMode && batchTestResults_.count(k)) continue;
        if (!testMode && stagedFiles_.count(k)) continue;

        ArchiveItemInfo cand = (k == currentItem_.index)
            ? currentItem_
            : readArchiveItemInfo(archive_.get(), &format_, archivePath_, k);

        if (cand.isAnti || cand.isDir || !cand.symlinkTarget.empty()) continue;

        if (!testMode && !indices.empty() && totalBytes + cand.size > kMaxBatchBytes) {
            break;
        }
        totalBytes += cand.size;
        indices.push_back(k);
        displayNames.emplace(k, std::move(cand.path));
    }

    // Need at least 2 files in the same solid block to benefit from batching.
    if (indices.size() < 2) return E_NOT_SUPPORTED;
    if (!testMode && !ensureStagingDir()) return E_NOT_SUPPORTED;

    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool skipCache = (attempt > 0);
        sz::ComPtr<BatchExtractCallback> cb(new BatchExtractCallback(
            archivePath_,
            stagingDir_,
            displayNames,
            testMode,
            [this](const std::string& name, int delta) { return reportProgress(name, delta); },
            skipCache,
            skipCache ? std::string{} : sessionPassword_
        ), false);

        sz::HRESULT hr = archive_->Extract(indices.data(), static_cast<uint32_t>(indices.size()),
                                           testMode ? 1 : 0, cb.get());

        if (cb->wasAborted() || hr == sz::kE_ABORT) {
            return E_EABORTED;
        }
        if (cb->ioError()) {
            return E_EWRITE;
        }

        // Check if password failure happened on the target item
        auto resIt = cb->itemResults().find(currentItem_.index);
        const int32_t curOpRes = (resIt != cb->itemResults().end()) ? resIt->second : sz::ExtractOpResult::kOK;
        const bool likelyBadPassword =
            cb->passwordRequested() &&
            (curOpRes == sz::ExtractOpResult::kWrongPassword ||
             curOpRes == sz::ExtractOpResult::kDataError ||
             curOpRes == sz::ExtractOpResult::kCRCError);

        if (likelyBadPassword) {
            utf::secureZero(sessionPassword_);
            PasswordCache::instance().invalidate(archivePath_);
            if (attempt == 0 && cb->usedCachedPassword()) {
                continue;
            }
            return E_BAD_DATA;
        }

        if (cb->passwordRequested() && !cb->passwordUsed().empty()) {
            sessionPassword_ = cb->passwordUsed();
        }

        if (testMode) {
            for (const auto& [idxKey, opRes] : cb->itemResults()) {
                batchTestResults_[idxKey] = opRes;
            }
        } else {
            for (const auto& [idxKey, stPath] : cb->stagedFiles()) {
                stagedFiles_[idxKey] = stPath;
            }
            // Record any failed items so they don't silently succeed
            for (const auto& [idxKey, opRes] : cb->itemResults()) {
                if (opRes != sz::ExtractOpResult::kOK) {
                    batchTestResults_[idxKey] = opRes;
                }
            }
        }
        return E_SUCCESS;
    }

    return E_BAD_DATA;
}

int ArchiveSession::deliverStagedFile(uint32_t idx, const std::string& fullDest, const struct timespec& mtime) {
    auto it = stagedFiles_.find(idx);
    if (it == stagedFiles_.end()) return E_EOPEN;
    const std::string stagedPath = std::move(it->second);
    stagedFiles_.erase(it);

    std::error_code ec;
    const auto parent = std::filesystem::path(fullDest).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    // POSIX rename atomically replaces an existing regular file on the same filesystem.
    // Only fall back to copy_file across filesystems (EXDEV) without prematurely deleting fullDest!
    ec.clear();
    std::filesystem::rename(stagedPath, fullDest, ec);
    if (ec) {
        ec.clear();
        std::filesystem::copy_file(stagedPath, fullDest, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            // Destination might be a read-only file: try unlinking and copying once
            std::error_code rmDestEc;
            if (std::filesystem::remove(fullDest, rmDestEc)) {
                ec.clear();
                std::filesystem::copy_file(stagedPath, fullDest, std::filesystem::copy_options::overwrite_existing, ec);
            }
        }
        std::error_code rmEc;
        std::filesystem::remove(stagedPath, rmEc);
        if (ec) return E_EWRITE;
    }

    const auto cfg = Settings::instance().load();
    if (cfg.preservePosixAttrs && currentItem_.posixMode != 0) {
        mode_t perm = static_cast<mode_t>(currentItem_.posixMode & 07777u);
        if ((perm & 0600u) == 0) perm |= 0600u;
        ::chmod(fullDest.c_str(), perm);
    }
    if (mtime.tv_sec > 0) {
        struct timespec ts[2] = {mtime, mtime};
        ::utimensat(AT_FDCWD, fullDest.c_str(), ts, AT_SYMLINK_NOFOLLOW);
    }
    return E_SUCCESS;
}

int ArchiveSession::processCurrentItem(int operation, const std::string& destPath, const std::string& destName) {
    if (!hasCurrent_) return E_END_ARCHIVE;
    const uint32_t idx = currentItem_.index;

    if (operation == PK_SKIP) {
        // Free staged temp file immediately if this item was skipped
        auto it = stagedFiles_.find(idx);
        if (it != stagedFiles_.end()) {
            std::error_code ec;
            std::filesystem::remove(it->second, ec);
            stagedFiles_.erase(it);
        }
        return E_SUCCESS;
    }
    if (operation != PK_EXTRACT && operation != PK_TEST) return E_NOT_SUPPORTED;

    const bool testMode = (operation == PK_TEST);
    std::string fullDest;
    if (!testMode) {
        if (!destPath.empty() && !destName.empty()) {
            fullDest = (std::filesystem::path(destPath) / destName).string();
        } else if (!destName.empty()) {
            fullDest = destName;
        } else if (!destPath.empty()) {
            fullDest = (std::filesystem::path(destPath) / currentItem_.path).string();
        } else {
            return E_ECREATE;
        }
    }

    const struct timespec mtime = currentItem_.hasMtime ? utf::fileTimeToTimespec(currentItem_.mtime) : timespec{0, 0};

    // Fast path: already extracted/tested in a solid-block batch!
    if (testMode) {
        auto tit = batchTestResults_.find(idx);
        if (tit != batchTestResults_.end()) {
            int32_t res = tit->second;
            batchTestResults_.erase(tit);
            ++extractedOrTestedCount_;
            return mapExtractOpResToWcx(res);
        }
    } else if (stagedFiles_.count(idx)) {
        ++extractedOrTestedCount_;
        return deliverStagedFile(idx, fullDest, mtime);
    } else if (auto fit = batchTestResults_.find(idx); fit != batchTestResults_.end()) {
        int32_t res = fit->second;
        batchTestResults_.erase(fit);
        return mapExtractOpResToWcx(res);
    }

    // Lazily switch to O(N) solid-block batching starting from the 2nd extracted/tested file
    // (single-file F3 preview like PDF stays zero-overhead direct extraction).
    if (extractedOrTestedCount_ >= 1 && isSolidArchive_ && currentItem_.hasBlock &&
        !currentItem_.isDir && currentItem_.symlinkTarget.empty()) {
        int batchRc = ensureSolidBlockBatched(currentItem_.blockIndex, testMode);
        if (batchRc == E_EABORTED || batchRc == E_EWRITE || batchRc == E_BAD_DATA) {
            return batchRc;
        }
        if (batchRc == E_SUCCESS) {
            if (testMode) {
                auto tit = batchTestResults_.find(idx);
                if (tit != batchTestResults_.end()) {
                    int32_t res = tit->second;
                    batchTestResults_.erase(tit);
                    ++extractedOrTestedCount_;
                    return mapExtractOpResToWcx(res);
                }
            } else if (stagedFiles_.count(idx)) {
                ++extractedOrTestedCount_;
                return deliverStagedFile(idx, fullDest, mtime);
            } else if (auto fit = batchTestResults_.find(idx); fit != batchTestResults_.end()) {
                int32_t res = fit->second;
                batchTestResults_.erase(fit);
                return mapExtractOpResToWcx(res);
            }
        }
    }

    // Direct single-item extraction/testing
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool skipCache = (attempt > 0);
        sz::ComPtr<ExtractCallback> cb(new ExtractCallback(
            archivePath_,
            idx,
            fullDest,
            currentItem_.path,
            testMode,
            currentItem_.isDir,
            currentItem_.symlinkTarget,
            currentItem_.posixMode,
            mtime,
            [this](const std::string& name, int delta) { return reportProgress(name, delta); },
            skipCache,
            skipCache ? std::string{} : sessionPassword_
        ), false);

        sz::HRESULT hr = archive_->Extract(&idx, 1, testMode ? 1 : 0, cb.get());

        if (cb->wasAborted() || hr == sz::kE_ABORT) {
            return E_EABORTED;
        }
        if (cb->ioError()) {
            return E_EWRITE;
        }

        const int32_t opRes = cb->opResult();
        if (hr == sz::kS_OK && opRes == sz::ExtractOpResult::kOK) {
            if (cb->passwordRequested() && !cb->passwordUsed().empty()) {
                sessionPassword_ = cb->passwordUsed();
            }
            ++extractedOrTestedCount_;
            return E_SUCCESS;
        }

        const bool likelyBadPassword =
            cb->passwordRequested() &&
            (opRes == sz::ExtractOpResult::kWrongPassword ||
             opRes == sz::ExtractOpResult::kDataError ||
             opRes == sz::ExtractOpResult::kCRCError);

        if (likelyBadPassword) {
            utf::secureZero(sessionPassword_);
            PasswordCache::instance().invalidate(archivePath_);
            if (attempt == 0 && cb->usedCachedPassword()) {
                continue; // Retry immediately with interactive password prompt
            }
            return E_BAD_DATA;
        }

        return mapExtractOpResToWcx(opRes);
    }

    return E_BAD_DATA;
}
