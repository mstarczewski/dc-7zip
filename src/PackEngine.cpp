#include "PackEngine.h"
#include "ArchiveSession.h"
#include "PasswordCache.h"
#include "Settings.h"
#include "SevenZipLibrary.h"
#include "UtfUtils.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace {

// Apply compression & encryption properties to an IOutArchive via ISetProperties.
void applyOutArchiveProperties(sz::IOutArchive* outArc,
                               const FormatInfo* format,
                               const Dc7ZipConfig& cfg,
                               bool hasPassword,
                               bool encryptHeaders) {
    if (!outArc || !format) return;

    sz::ISetProperties* rawSetProps = nullptr;
    const sz::GUID iid = SevenZipLibrary::instance().iidSetProperties();
    if (!sz::succeeded(outArc->QueryInterface(iid, reinterpret_cast<void**>(&rawSetProps))) || !rawSetProps) {
        return;
    }
    sz::ComPtr<sz::ISetProperties> setProps(rawSetProps, false);

    const std::string fmtName = utf::toLowerAscii(format->name);
    std::vector<std::wstring> names;
    std::vector<PropVariant> vals;
    names.reserve(8);
    vals.reserve(8);

    auto addUInt = [&](const wchar_t* k, uint32_t v) {
        names.emplace_back(k);
        vals.emplace_back();
        vals.back().setUInt32(v);
    };
    auto addBool = [&](const wchar_t* k, bool v) {
        names.emplace_back(k);
        vals.emplace_back();
        vals.back().setBool(v);
    };
    auto addStr = [&](const wchar_t* k, const std::string& v) {
        names.emplace_back(k);
        vals.emplace_back();
        vals.back().setString(v);
    };

    auto applyList = [&](const std::vector<std::wstring>& propNames,
                         const std::vector<PropVariant>& propVals) -> sz::HRESULT {
        if (propNames.empty()) return sz::kS_OK;
        std::vector<const sz::OLECHAR*> namePtrs;
        std::vector<sz::PROPVARIANT> rawVals;
        namePtrs.reserve(propNames.size());
        rawVals.reserve(propVals.size());
        for (size_t i = 0; i < propNames.size(); ++i) {
            namePtrs.push_back(propNames[i].c_str());
            rawVals.push_back(*propVals[i].raw());
        }
        return setProps->SetProperties(namePtrs.data(), rawVals.data(), static_cast<uint32_t>(propNames.size()));
    };

    size_t corePropCount = 0;

    if (fmtName == "7z") {
        // Security-critical property FIRST so an invalid tuning param can never drop header encryption.
        if (hasPassword) {
            addBool(L"he", encryptHeaders);
        }
        addUInt(L"x", static_cast<uint32_t>(std::clamp(cfg.compressionLevel, 0, 9)));
        const std::string m7zLow = utf::toLowerAscii(cfg.method7z);
        if (!cfg.method7z.empty() && cfg.compressionLevel > 0) {
            addStr(L"0", cfg.method7z);
        }
        const std::string solidLow = utf::toLowerAscii(cfg.solidBlockSize);
        if (solidLow == "off" || solidLow == "0" || solidLow == "false") {
            addBool(L"s", false);
        } else if (solidLow.empty() || solidLow == "on" || solidLow == "1" || solidLow == "true") {
            addBool(L"s", true);
        } else {
            // Explicit solid block size such as "64m", "256m", "1g", "4g"
            addStr(L"s", cfg.solidBlockSize);
        }
        addBool(L"hc", cfg.compressHeaders);
        addBool(L"f", cfg.executableFilters);
        if (!cfg.storeAllTimestamps) {
            addBool(L"tc", false);
            addBool(L"ta", false);
        }
        if (cfg.threads > 0) {
            addUInt(L"mt", static_cast<uint32_t>(cfg.threads));
        }

        corePropCount = names.size();

        // Dictionary size ("d=") only applies to LZMA / LZMA2 (not BZip2 / Deflate / Copy / PPMd)
        if (!cfg.dictSize.empty() && cfg.compressionLevel > 0 &&
            (m7zLow.empty() || m7zLow == "lzma2" || m7zLow == "lzma")) {
            addStr(L"d", cfg.dictSize);
        }

        // Word size ("fb=") applies to LZMA / LZMA2 / Deflate / Deflate64
        if (cfg.wordSize > 0 && cfg.compressionLevel > 0 &&
            (m7zLow.empty() || m7zLow == "lzma2" || m7zLow == "lzma" || m7zLow == "deflate")) {
            addUInt(L"fb", static_cast<uint32_t>(cfg.wordSize));
        }

        // Parse optional space-separated custom 7-Zip properties (e.g. "fb=64 lc=4 mtc=on")
        if (!cfg.customParams.empty()) {
            std::istringstream iss(cfg.customParams);
            std::string tok;
            while (iss >> tok) {
                const size_t eq = tok.find('=');
                if (eq == std::string::npos) {
                    names.push_back(utf::utf8ToWide(tok));
                    vals.emplace_back(); // VT_EMPTY
                } else {
                    const std::string k = tok.substr(0, eq);
                    const std::string v = tok.substr(eq + 1);
                    if (k.empty()) continue;
                    const std::string vl = utf::toLowerAscii(v);
                    if (vl == "on" || vl == "true") {
                        names.push_back(utf::utf8ToWide(k));
                        vals.emplace_back();
                        vals.back().setBool(true);
                    } else if (vl == "off" || vl == "false") {
                        names.push_back(utf::utf8ToWide(k));
                        vals.emplace_back();
                        vals.back().setBool(false);
                    } else if (!v.empty() && std::all_of(v.begin(), v.end(), [](unsigned char c) { return c >= '0' && c <= '9'; })) {
                        try {
                            uint32_t num = static_cast<uint32_t>(std::stoul(v));
                            names.push_back(utf::utf8ToWide(k));
                            vals.emplace_back();
                            vals.back().setUInt32(num);
                        } catch (...) {
                            names.push_back(utf::utf8ToWide(k));
                            vals.emplace_back();
                            vals.back().setString(v);
                        }
                    } else {
                        names.push_back(utf::utf8ToWide(k));
                        vals.emplace_back();
                        vals.back().setString(v);
                    }
                }
            }
        }
    } else if (fmtName == "zip") {
        if (hasPassword && !cfg.zipEncryption.empty()) {
            addStr(L"em", cfg.zipEncryption);
        }
        addUInt(L"x", static_cast<uint32_t>(std::clamp(cfg.compressionLevel, 0, 9)));
        const std::string mzipLow = utf::toLowerAscii(cfg.methodZip);
        if (!cfg.methodZip.empty() && cfg.compressionLevel > 0) {
            addStr(L"m", cfg.methodZip);
        }
        if (cfg.threads > 0) {
            addUInt(L"mt", static_cast<uint32_t>(cfg.threads));
        }
        corePropCount = names.size();
        if (cfg.wordSize > 0 && cfg.compressionLevel > 0 &&
            (mzipLow.empty() || mzipLow == "deflate" || mzipLow == "deflate64" || mzipLow == "lzma")) {
            addUInt(L"fb", static_cast<uint32_t>(std::min(cfg.wordSize, 258)));
        }
    } else if (fmtName == "gzip" || fmtName == "bzip2" || fmtName == "xz") {
        addUInt(L"x", static_cast<uint32_t>(std::clamp(cfg.compressionLevel, 0, 9)));
        if (cfg.threads > 0 && fmtName == "xz") {
            addUInt(L"mt", static_cast<uint32_t>(cfg.threads));
        }
        corePropCount = names.size();
    }

    if (names.empty()) return;

    sz::HRESULT hr = applyList(names, vals);
    if (!sz::succeeded(hr) && corePropCount > 0 && corePropCount < names.size()) {
        // Fallback to core properties if optional dict/custom params were rejected by 7z.so
        names.resize(corePropCount);
        vals.resize(corePropCount);
        applyList(names, vals);
    }
}

// Parse semicolon-separated exclude patterns (e.g. ".git;*.tmp;node_modules")
std::vector<std::string> parseExcludePatterns(const std::string& raw) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < raw.size()) {
        size_t sep = raw.find(';', i);
        if (sep == std::string::npos) sep = raw.size();
        std::string pat = raw.substr(i, sep - i);
        // Trim whitespace
        while (!pat.empty() && (pat.front() == ' ' || pat.front() == '\t')) pat.erase(pat.begin());
        while (!pat.empty() && (pat.back() == ' ' || pat.back() == '\t')) pat.pop_back();
        if (!pat.empty()) out.push_back(utf::normalizeArchivePath(pat));
        i = sep + 1;
    }
    return out;
}

bool isExcludedPath(const std::string& relArchivePath,
                    const std::string& fileName,
                    const std::vector<std::string>& patterns) {
    if (patterns.empty()) return false;
    for (const auto& pat : patterns) {
        if (pat.find('/') != std::string::npos) {
            if (utf::wildcardMatch(pat, relArchivePath)) return true;
        } else {
            if (utf::wildcardMatch(pat, fileName)) return true;
        }
    }
    return false;
}

// Build an UpdateItem from a disk path + target internal archive path.
bool statDiskItem(const std::string& diskPath,
                  const std::string& archivePath,
                  const Dc7ZipConfig& cfg,
                  UpdateItem& out) {
    struct stat st{};
    bool followed = false;
    if (cfg.followSymlinks) {
        if (::stat(diskPath.c_str(), &st) == 0) {
            followed = true;
        } else if (::lstat(diskPath.c_str(), &st) != 0) {
            return false;
        }
    } else {
        if (::lstat(diskPath.c_str(), &st) != 0) return false;
    }

    out.isExisting = false;
    out.existingIndex = static_cast<uint32_t>(-1);
    out.archivePath = archivePath;
    out.diskPath = diskPath;
    out.isDir = S_ISDIR(st.st_mode);
    out.isSymlink = !followed && S_ISLNK(st.st_mode);
    out.size = (out.isDir || out.isSymlink) ? 0 : static_cast<uint64_t>(std::max<off_t>(0, st.st_size));
    out.posixMode = cfg.preservePosixAttrs ? static_cast<uint32_t>(st.st_mode) : 0;
    out.mtime = st.st_mtim;
    if (cfg.storeAllTimestamps) {
        out.ctime = st.st_ctim;
        out.atime = st.st_atim;
    } else {
        out.ctime = {0, 0};
        out.atime = {0, 0};
    }

    if (out.isSymlink) {
        std::error_code ec;
        auto target = std::filesystem::read_symlink(diskPath, ec);
        if (!ec) out.symlinkTarget = target.string();
    }
    return true;
}

// Collect all items to add from DC's SrcPath + AddList + SubPath.
void collectSourceItems(const std::string& srcPath,
                        const std::string& subPath,
                        const std::vector<std::string>& addList,
                        int flags,
                        const Dc7ZipConfig& cfg,
                        std::vector<UpdateItem>& outItems,
                        std::vector<std::string>& outDiskPathsToMove) {
    const bool savePaths = (flags & PK_PACK_SAVE_PATHS) != 0;
    const auto excludes = parseExcludePatterns(cfg.excludePatterns);
    std::unordered_set<std::string> seenArcPaths;

    auto addOne = [&](const std::string& diskPath, const std::string& relPath) -> bool {
        const std::string arcRel = utf::normalizeArchivePath(relPath);
        const std::string fullArcPath = utf::joinArchivePath(subPath, arcRel);
        if (fullArcPath.empty()) return false;
        const std::string baseName = std::filesystem::path(arcRel).filename().string();
        if (isExcludedPath(arcRel, baseName, excludes)) return false;
        if (!seenArcPaths.insert(fullArcPath).second) return false;

        UpdateItem item;
        if (statDiskItem(diskPath, fullArcPath, cfg, item)) {
            outItems.push_back(std::move(item));
            outDiskPathsToMove.push_back(diskPath);
            return true;
        }
        return false;
    };

    // Recursive walker with exclude pruning + symlink-cycle protection
    struct DevIno {
        dev_t dev;
        ino_t ino;
        bool operator==(const DevIno& o) const { return dev == o.dev && ino == o.ino; }
    };
    struct DevInoHash {
        size_t operator()(const DevIno& k) const {
            return std::hash<uint64_t>{}(static_cast<uint64_t>(k.dev)) ^
                   (std::hash<uint64_t>{}(static_cast<uint64_t>(k.ino)) << 1);
        }
    };
    std::unordered_set<DevIno, DevInoHash> activeAncestors;

    auto walkDir = [&](auto&& self, const std::filesystem::path& dirDisk, const std::string& dirArcBase) -> void {
        struct stat dst{};
        if ((cfg.followSymlinks ? ::stat(dirDisk.c_str(), &dst) : ::lstat(dirDisk.c_str(), &dst)) != 0) return;
        const DevIno curId{dst.st_dev, dst.st_ino};
        if (!activeAncestors.insert(curId).second) return; // Prevent ancestor->descendant symlink cycles

        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(
                 dirDisk, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            const auto childDisk = entry.path();
            const std::string childName = childDisk.filename().string();
            const std::string childArc = utf::joinArchivePath(dirArcBase, childName);
            if (isExcludedPath(childArc, childName, excludes)) continue;

            struct stat cst{};
            bool isSubDir = false;
            if (cfg.followSymlinks) {
                if (::stat(childDisk.c_str(), &cst) == 0) isSubDir = S_ISDIR(cst.st_mode);
            } else {
                if (::lstat(childDisk.c_str(), &cst) == 0) isSubDir = S_ISDIR(cst.st_mode);
            }

            if (isSubDir && activeAncestors.count(DevIno{cst.st_dev, cst.st_ino})) {
                continue; // Skip circular directory symlink cleanly
            }

            addOne(childDisk.string(), childArc);
            if (isSubDir) {
                self(self, childDisk, childArc);
            }
        }
        activeAncestors.erase(curId);
    };

    const std::filesystem::path baseDir(srcPath);
    for (const std::string& rawEntry : addList) {
        std::string entry = utf::normalizeArchivePath(rawEntry);
        if (entry.empty()) continue;

        std::filesystem::path fullDisk = baseDir.empty()
            ? std::filesystem::path(entry)
            : (baseDir / entry);

        struct stat st{};
        const bool ok = cfg.followSymlinks
            ? (::stat(fullDisk.c_str(), &st) == 0 || ::lstat(fullDisk.c_str(), &st) == 0)
            : (::lstat(fullDisk.c_str(), &st) == 0);
        if (!ok) continue;

        const std::string entryArcBase = savePaths
            ? entry
            : std::filesystem::path(entry).filename().string();

        const std::string baseName = std::filesystem::path(entryArcBase).filename().string();
        if (isExcludedPath(entryArcBase, baseName, excludes)) continue;

        if (S_ISDIR(st.st_mode)) {
            addOne(fullDisk.string(), entryArcBase);
            walkDir(walkDir, fullDisk, entryArcBase);
        } else {
            addOne(fullDisk.string(), entryArcBase);
        }
    }
}

bool matchesDeleteSpec(const std::string& itemPath, const std::vector<std::string>& specs) {
    for (const std::string& rawSpec : specs) {
        std::string spec = utf::normalizeArchivePath(rawSpec);
        if (spec.empty()) continue;

        // Exact match
        if (itemPath == spec) return true;

        // Double Commander sends "dir/*.*" when deleting a directory
        if (spec.size() >= 4 && spec.compare(spec.size() - 4, 4, "/*.*") == 0) {
            std::string dirPrefix = spec.substr(0, spec.size() - 4);
            if (itemPath == dirPrefix ||
                (itemPath.size() > dirPrefix.size() &&
                 itemPath.compare(0, dirPrefix.size(), dirPrefix) == 0 &&
                 itemPath[dirPrefix.size()] == '/')) {
                return true;
            }
        }

        // Prefix match if spec is a directory
        if (itemPath.size() > spec.size() &&
            itemPath.compare(0, spec.size(), spec) == 0 &&
            itemPath[spec.size()] == '/') {
            return true;
        }

        // Wildcard match (* or ?)
        if (spec.find('*') != std::string::npos || spec.find('?') != std::string::npos) {
            if (utf::wildcardMatch(spec, itemPath)) return true;
        }
    }
    return false;
}

bool formatSupportsEncryption(const FormatInfo* fmt) {
    if (!fmt) return false;
    const std::string n = utf::toLowerAscii(fmt->name);
    return (n == "7z" || n == "zip");
}

} // namespace

int PackEngine::packFiles(const std::string& packedFile,
                          const std::string& subPath,
                          const std::string& srcPath,
                          const std::vector<std::string>& addList,
                          int flags,
                          ProgressFn progress) {
    auto& lib = SevenZipLibrary::instance();
    if (!lib.ensureLoaded()) return E_EOPEN;

    const Dc7ZipConfig cfg = Settings::instance().load();

    std::vector<UpdateItem> newItems;
    std::vector<std::string> movedSources;
    collectSourceItems(srcPath, subPath, addList, flags, cfg, newItems, movedSources);
    if (newItems.empty()) return E_NO_FILES;

    std::error_code ec;
    const bool archiveExists = std::filesystem::exists(packedFile, ec) &&
                               std::filesystem::file_size(packedFile, ec) > 0;

    // Optional existing archive handle (must stay open during UpdateItems!)
    OpenedArchive existing;
    FormatInfo targetFormat;
    bool existingEncrypted = false;
    bool existingHeadersEncrypted = false;
    std::string password;

    std::vector<UpdateItem> finalItems;

    if (archiveExists) {
        existing = openArchiveWithAutoDetect(packedFile, /*allowPrompt=*/true);
        if (existing.wcxError != E_SUCCESS || !existing.archive) {
            return existing.wcxError;
        }
        targetFormat = existing.format;
        if (!existing.hasFormat || !targetFormat.updatable || existing.outerArchive) {
            existing.archive->Close();
            if (existing.outerArchive) existing.outerArchive->Close();
            return E_NOT_SUPPORTED;
        }

        existingHeadersEncrypted = existing.headersEncrypted;
        if (existingHeadersEncrypted) {
            existingEncrypted = true;
            password = existing.usedPassword;
        }

        // Map new items by normalized internal path for clean overwrite detection
        std::unordered_map<std::string, size_t> newByPath;
        for (size_t i = 0; i < newItems.size(); ++i) {
            newByPath[newItems[i].archivePath] = i;
        }

        uint32_t oldCount = 0;
        if (!sz::succeeded(existing.archive->GetNumberOfItems(&oldCount))) {
            existing.archive->Close();
            return E_BAD_ARCHIVE;
        }

        finalItems.reserve(oldCount + newItems.size());
        for (uint32_t i = 0; i < oldCount; ++i) {
            ArchiveItemInfo info = readArchiveItemInfo(existing.archive.get(), &targetFormat, packedFile, i);
            if (info.isEncrypted) existingEncrypted = true;

            auto it = newByPath.find(info.path);
            if (it != newByPath.end()) {
                // Replace existing item in-place (new data & props, linked to old index)
                newItems[it->second].existingIndex = i;
                continue;
            }

            UpdateItem keep;
            keep.isExisting = true;
            keep.existingIndex = i;
            keep.archivePath = std::move(info.path);
            finalItems.push_back(std::move(keep));
        }

        for (auto& ni : newItems) {
            finalItems.push_back(std::move(ni));
        }
    } else {
        if (!lib.formatForCreate(packedFile, targetFormat) || !targetFormat.updatable) {
            return E_NOT_SUPPORTED;
        }
        finalItems = std::move(newItems);
    }

    // Decide password:
    // 1. Existing encrypted archive (headers OR data): reuse password from open/cache, else prompt!
    // 2. Explicit PK_PACK_ENCRYPT flag (Alt+F5 with Encrypt checked): prompt (or reuse if updating).
    // Note: PasswordCache::promptPassword respects the user's "Remember password" checkbox choice.
    const bool wantEncrypt = existingEncrypted || ((flags & PK_PACK_ENCRYPT) != 0);
    if (wantEncrypt && formatSupportsEncryption(&targetFormat)) {
        if (password.empty() && existingEncrypted) {
            if (auto cached = PasswordCache::instance().get(packedFile)) {
                password = *cached;
            }
        }
        if (password.empty()) {
            const std::string reason = existingEncrypted
                ? "Archive is encrypted. Enter password to add/update files:"
                : "Enter password to encrypt archive:";
            auto prompted = PasswordCache::instance().promptPassword(packedFile, reason, /*cacheResult=*/true);
            if (!prompted) {
                if (existing.archive) existing.archive->Close();
                return E_EABORTED;
            }
            password = *prompted;
        }
    }

    // Acquire IOutArchive:
    // CRITICAL: When updating an existing archive, MUST QueryInterface IOutArchive
    // on the SAME open IInArchive instance!
    sz::ComPtr<sz::IOutArchive> outArc;
    if (archiveExists) {
        sz::IOutArchive* rawOut = nullptr;
        if (!sz::succeeded(existing.archive->QueryInterface(lib.iidOutArchive(), reinterpret_cast<void**>(&rawOut))) || !rawOut) {
            existing.archive->Close();
            utf::secureZero(password);
            return E_NOT_SUPPORTED;
        }
        outArc.reset(rawOut);
    } else {
        outArc = lib.createOutArchive(targetFormat.clsid);
        if (!outArc) {
            utf::secureZero(password);
            return E_NOT_SUPPORTED;
        }
    }

    const bool encryptHeaders = existingHeadersEncrypted || (!password.empty() && cfg.encryptHeaders);
    applyOutArchiveProperties(outArc.get(), &targetFormat, cfg, !password.empty(), encryptHeaders);

    // Write to a sibling temporary file created atomically with O_EXCL (mode 0600)
    std::string tempPath;
    auto outStream = FileOutStream::createExclusiveTemp(packedFile, tempPath);
    if (!outStream) {
        if (existing.archive) existing.archive->Close();
        utf::secureZero(password);
        return E_ECREATE;
    }

    const uint32_t totalItems = static_cast<uint32_t>(finalItems.size());
    sz::ComPtr<UpdateCallback> cb(new UpdateCallback(packedFile, std::move(finalItems), password, std::move(progress)), false);
    utf::secureZero(password);

    sz::HRESULT hr = outArc->UpdateItems(outStream.get(), totalItems, cb.get());
    bool closedOk = outStream->closeFile();
    outStream.reset();
    outArc.reset();

    if (existing.archive) {
        existing.archive->Close();
        existing.archive.reset();
    }
    existing.stream.reset();

    if (cb->wasAborted() || hr == sz::kE_ABORT) {
        std::filesystem::remove(tempPath, ec);
        return E_EABORTED;
    }
    if (cb->hadReadError()) {
        std::filesystem::remove(tempPath, ec);
        return E_EREAD;
    }
    if (!sz::succeeded(hr) || !closedOk) {
        std::filesystem::remove(tempPath, ec);
        // If updating an encrypted archive failed, cached password might have been wrong
        if (existingEncrypted) {
            PasswordCache::instance().invalidate(packedFile);
            return E_BAD_DATA;
        }
        return E_EWRITE;
    }

    // Preserve original file mode when updating, or apply standard 0644 (umask-respecting) for new archives
    if (archiveExists) {
        struct stat origSt{};
        if (::stat(packedFile.c_str(), &origSt) == 0) {
            ::chmod(tempPath.c_str(), origSt.st_mode & 07777u);
        }
    } else {
        mode_t mask = ::umask(0);
        ::umask(mask);
        ::chmod(tempPath.c_str(), 0666u & ~mask);
    }

    // Atomic replacement of target archive
    std::filesystem::rename(tempPath, packedFile, ec);
    if (ec) {
        std::filesystem::remove(tempPath, ec);
        return E_EWRITE;
    }

    // Move files (delete source files only after atomic archive commit succeeded)
    if ((flags & PK_PACK_MOVE_FILES) != 0) {
        // Delete files/symlinks first, then directories deepest-first
        std::vector<std::string> dirs;
        for (const auto& p : movedSources) {
            struct stat st{};
            if (::lstat(p.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) {
                dirs.push_back(p);
            } else {
                std::filesystem::remove(p, ec);
            }
        }
        std::sort(dirs.begin(), dirs.end(), [](const std::string& a, const std::string& b) {
            return a.size() > b.size();
        });
        for (const auto& d : dirs) {
            std::filesystem::remove(d, ec); // Only removes if empty
        }
    }

    return E_SUCCESS;
}

int PackEngine::deleteFiles(const std::string& packedFile,
                            const std::vector<std::string>& deleteList,
                            ProgressFn progress) {
    auto& lib = SevenZipLibrary::instance();
    if (!lib.ensureLoaded()) return E_EOPEN;
    if (deleteList.empty()) return E_SUCCESS;

    OpenedArchive existing = openArchiveWithAutoDetect(packedFile, /*allowPrompt=*/true);
    if (existing.wcxError != E_SUCCESS || !existing.archive) {
        return existing.wcxError;
    }

    const FormatInfo targetFormat = existing.format;
    if (!existing.hasFormat || !targetFormat.updatable || existing.outerArchive) {
        existing.archive->Close();
        if (existing.outerArchive) existing.outerArchive->Close();
        return E_NOT_SUPPORTED;
    }

    uint32_t oldCount = 0;
    if (!sz::succeeded(existing.archive->GetNumberOfItems(&oldCount))) {
        existing.archive->Close();
        return E_BAD_ARCHIVE;
    }

    bool existingEncrypted = existing.headersEncrypted;
    std::string password = existing.usedPassword;

    std::vector<UpdateItem> keptItems;
    keptItems.reserve(oldCount);
    uint32_t removedCount = 0;

    for (uint32_t i = 0; i < oldCount; ++i) {
        ArchiveItemInfo info = readArchiveItemInfo(existing.archive.get(), &targetFormat, packedFile, i);
        if (info.isEncrypted) existingEncrypted = true;

        if (matchesDeleteSpec(info.path, deleteList)) {
            ++removedCount;
            continue;
        }

        UpdateItem keep;
        keep.isExisting = true;
        keep.existingIndex = i;
        keep.archivePath = std::move(info.path);
        keptItems.push_back(std::move(keep));
    }

    if (removedCount == 0) {
        existing.archive->Close();
        return E_NO_FILES;
    }

    if (existingEncrypted && formatSupportsEncryption(&targetFormat) && password.empty()) {
        if (auto cached = PasswordCache::instance().get(packedFile)) {
            password = *cached;
        } else {
            auto prompted = PasswordCache::instance().promptPassword(
                packedFile, "Archive is encrypted. Enter password to delete files:", /*cacheResult=*/true);
            if (!prompted) {
                existing.archive->Close();
                return E_EABORTED;
            }
            password = *prompted;
        }
    }

    sz::IOutArchive* rawOut = nullptr;
    if (!sz::succeeded(existing.archive->QueryInterface(lib.iidOutArchive(), reinterpret_cast<void**>(&rawOut))) || !rawOut) {
        existing.archive->Close();
        utf::secureZero(password);
        return E_NOT_SUPPORTED;
    }
    sz::ComPtr<sz::IOutArchive> outArc(rawOut, false);

    const Dc7ZipConfig cfg = Settings::instance().load();
    applyOutArchiveProperties(outArc.get(), &targetFormat, cfg, !password.empty(), existing.headersEncrypted);

    std::string tempPath;
    auto outStream = FileOutStream::createExclusiveTemp(packedFile, tempPath);
    if (!outStream) {
        outArc.reset();
        existing.archive->Close();
        utf::secureZero(password);
        return E_ECREATE;
    }

    const uint32_t totalItems = static_cast<uint32_t>(keptItems.size());
    sz::ComPtr<UpdateCallback> cb(new UpdateCallback(packedFile, std::move(keptItems), password, std::move(progress)), false);
    utf::secureZero(password);

    sz::HRESULT hr = outArc->UpdateItems(outStream.get(), totalItems, cb.get());
    bool closedOk = outStream->closeFile();
    outStream.reset();
    outArc.reset();
    existing.archive->Close();
    existing.archive.reset();
    existing.stream.reset();

    std::error_code ec;
    if (cb->wasAborted() || hr == sz::kE_ABORT) {
        std::filesystem::remove(tempPath, ec);
        return E_EABORTED;
    }
    if (!sz::succeeded(hr) || !closedOk) {
        std::filesystem::remove(tempPath, ec);
        if (existingEncrypted) {
            PasswordCache::instance().invalidate(packedFile);
            return E_BAD_DATA;
        }
        return E_EWRITE;
    }

    struct stat origSt{};
    if (::stat(packedFile.c_str(), &origSt) == 0) {
        ::chmod(tempPath.c_str(), origSt.st_mode & 07777u);
    }

    std::filesystem::rename(tempPath, packedFile, ec);
    if (ec) {
        std::filesystem::remove(tempPath, ec);
        return E_EWRITE;
    }

    return E_SUCCESS;
}
