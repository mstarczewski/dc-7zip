#include "ArchiveSession.h"
#include "ConfigDialog.h"
#include "PackEngine.h"
#include "PasswordCache.h"
#include "Settings.h"
#include "SevenZipLibrary.h"
#include "UtfUtils.h"
#include "wcxplugin.h"

#include <cstring>
#include <filesystem>
#include <mutex>
#include <unordered_map>

namespace {

// Thread-local callbacks for handle-less operations (PackFiles / DeleteFiles).
// Double Commander sets SetProcessDataProc(INVALID_HANDLE_VALUE, proc) on the
// operation thread immediately before calling PackFiles / DeleteFiles.
thread_local tProcessDataProc  tlsProcAnsi = nullptr;
thread_local tProcessDataProcW tlsProcWide = nullptr;
thread_local tChangeVolProc    tlsVolAnsi  = nullptr;
thread_local tChangeVolProcW   tlsVolWide  = nullptr;

// Fallback global callbacks if DC registered them from a different thread
std::mutex gGlobalCbMutex;
tProcessDataProc  gProcAnsi = nullptr;
tProcessDataProcW gProcWide = nullptr;

// Registry of live ArchiveSession handles for safety validation
std::mutex gSessionsMutex;
std::unordered_map<HANDLE, std::unique_ptr<ArchiveSession>> gSessions;

ArchiveSession* lookupSession(HANDLE h) {
    if (!h || h == reinterpret_cast<HANDLE>(-1)) return nullptr;
    std::lock_guard<std::mutex> lk(gSessionsMutex);
    auto it = gSessions.find(h);
    return it != gSessions.end() ? it->second.get() : nullptr;
}

ProgressFn makeOperationProgressFn() {
    tProcessDataProcW wideFn = tlsProcWide;
    tProcessDataProc  ansiFn = tlsProcAnsi;
    if (!wideFn && !ansiFn) {
        std::lock_guard<std::mutex> lk(gGlobalCbMutex);
        wideFn = gProcWide;
        ansiFn = gProcAnsi;
    }
    return [wideFn, ansiFn](const std::string& fileName, int bytesDelta) -> bool {
        if (wideFn) {
            std::u16string u16 = utf::utf8ToUtf16(fileName);
            return wideFn(reinterpret_cast<WCHAR*>(u16.data()), bytesDelta) != 0;
        }
        if (ansiFn) {
            std::string copy = fileName;
            return ansiFn(copy.data(), bytesDelta) != 0;
        }
        return true;
    };
}

HANDLE openArchiveImpl(const std::string& arcPath, int openMode, int32_t& openResult) {
    if (arcPath.empty()) {
        openResult = E_EOPEN;
        return nullptr;
    }
    int err = E_SUCCESS;
    auto session = ArchiveSession::open(arcPath, openMode, err);
    openResult = err;
    if (!session) return nullptr;

    HANDLE h = static_cast<HANDLE>(session.get());
    std::lock_guard<std::mutex> lk(gSessionsMutex);
    gSessions.emplace(h, std::move(session));
    return h;
}

} // namespace

// ============================================================================
// Double Commander Extension & Initialization Exports
// ============================================================================

DCPEXPORT void DCPCALL ExtensionInitialize(tExtensionStartupInfo* StartupInfo) {
    try {
        if (!StartupInfo) return;
        PasswordCache::instance().setStartupInfo(StartupInfo);

        if (StartupInfo->PluginConfDir[0] != '\0') {
            const auto ini = std::filesystem::path(StartupInfo->PluginConfDir) / "dc7zip.ini";
            Settings::instance().setIniPath(ini.string());
        }
        SevenZipLibrary::instance().ensureLoaded();
    } catch (...) {}
}

DCPEXPORT void DCPCALL PackSetDefaultParams(PackDefaultParamStruct* dps) {
    try {
        if (!dps || dps->DefaultIniName[0] == '\0') return;
        const auto p = std::filesystem::path(dps->DefaultIniName);
        Settings::instance().setIniPath((p.parent_path() / "dc7zip.ini").string());
        SevenZipLibrary::instance().ensureLoaded();
    } catch (...) {}
}

// ============================================================================
// Capabilities & Detection
// ============================================================================

DCPEXPORT int DCPCALL GetPackerCaps() {
    return PK_CAPS_NEW
         | PK_CAPS_MODIFY
         | PK_CAPS_MULTIPLE
         | PK_CAPS_DELETE
         | PK_CAPS_OPTIONS
         | PK_CAPS_BY_CONTENT
         | PK_CAPS_SEARCHTEXT
         | PK_CAPS_ENCRYPT;
}

DCPEXPORT int DCPCALL GetBackgroundFlags() {
    return BACKGROUND_UNPACK | BACKGROUND_PACK;
}

DCPEXPORT BOOL DCPCALL CanYouHandleThisFile(char* FileName) {
    try {
        if (!FileName || *FileName == '\0') return 0;
        auto& lib = SevenZipLibrary::instance();
        if (!lib.ensureLoaded()) return 0;
        return lib.canHandleFile(FileName) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

DCPEXPORT BOOL DCPCALL CanYouHandleThisFileW(WCHAR* FileName) {
    try {
        if (!FileName || *FileName == 0) return 0;
        auto& lib = SevenZipLibrary::instance();
        if (!lib.ensureLoaded()) return 0;
        return lib.canHandleFile(utf::utf16ToUtf8(FileName)) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

// ============================================================================
// Open / ReadHeader / ProcessFile / CloseArchive
// ============================================================================

DCPEXPORT HANDLE DCPCALL OpenArchive(tOpenArchiveData* ArchiveData) {
    try {
        if (!ArchiveData || !ArchiveData->ArcName) {
            if (ArchiveData) ArchiveData->OpenResult = E_EOPEN;
            return nullptr;
        }
        return openArchiveImpl(ArchiveData->ArcName, ArchiveData->OpenMode, ArchiveData->OpenResult);
    } catch (const std::bad_alloc&) {
        if (ArchiveData) ArchiveData->OpenResult = E_NO_MEMORY;
        return nullptr;
    } catch (...) {
        if (ArchiveData) ArchiveData->OpenResult = E_EOPEN;
        return nullptr;
    }
}

DCPEXPORT HANDLE DCPCALL OpenArchiveW(tOpenArchiveDataW* ArchiveData) {
    try {
        if (!ArchiveData || !ArchiveData->ArcName) {
            if (ArchiveData) ArchiveData->OpenResult = E_EOPEN;
            return nullptr;
        }
        return openArchiveImpl(utf::utf16ToUtf8(ArchiveData->ArcName), ArchiveData->OpenMode, ArchiveData->OpenResult);
    } catch (const std::bad_alloc&) {
        if (ArchiveData) ArchiveData->OpenResult = E_NO_MEMORY;
        return nullptr;
    } catch (...) {
        if (ArchiveData) ArchiveData->OpenResult = E_EOPEN;
        return nullptr;
    }
}

DCPEXPORT int DCPCALL ReadHeader(HANDLE hArcData, tHeaderData* HeaderData) {
    try {
        ArchiveSession* s = lookupSession(hArcData);
        if (!s || !HeaderData) return E_EOPEN;
        ArchiveItemInfo item;
        int rc = s->readNextHeader(item);
        if (rc == E_SUCCESS) s->fillHeaderData(item, HeaderData);
        return rc;
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_BAD_ARCHIVE;
    }
}

DCPEXPORT int DCPCALL ReadHeaderEx(HANDLE hArcData, tHeaderDataEx* HeaderDataEx) {
    try {
        ArchiveSession* s = lookupSession(hArcData);
        if (!s || !HeaderDataEx) return E_EOPEN;
        ArchiveItemInfo item;
        int rc = s->readNextHeader(item);
        if (rc == E_SUCCESS) s->fillHeaderDataEx(item, HeaderDataEx);
        return rc;
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_BAD_ARCHIVE;
    }
}

DCPEXPORT int DCPCALL ReadHeaderExW(HANDLE hArcData, tHeaderDataExW* HeaderDataEx) {
    try {
        ArchiveSession* s = lookupSession(hArcData);
        if (!s || !HeaderDataEx) return E_EOPEN;
        ArchiveItemInfo item;
        int rc = s->readNextHeader(item);
        if (rc == E_SUCCESS) s->fillHeaderDataExW(item, HeaderDataEx);
        return rc;
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_BAD_ARCHIVE;
    }
}

DCPEXPORT int DCPCALL ProcessFile(HANDLE hArcData, int Operation, char* DestPath, char* DestName) {
    try {
        ArchiveSession* s = lookupSession(hArcData);
        if (!s) return E_EOPEN;
        return s->processCurrentItem(Operation, DestPath ? DestPath : "", DestName ? DestName : "");
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_BAD_DATA;
    }
}

DCPEXPORT int DCPCALL ProcessFileW(HANDLE hArcData, int Operation, WCHAR* DestPath, WCHAR* DestName) {
    try {
        ArchiveSession* s = lookupSession(hArcData);
        if (!s) return E_EOPEN;
        return s->processCurrentItem(Operation,
                                     DestPath ? utf::utf16ToUtf8(DestPath) : "",
                                     DestName ? utf::utf16ToUtf8(DestName) : "");
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_BAD_DATA;
    }
}

DCPEXPORT int DCPCALL CloseArchive(HANDLE hArcData) {
    try {
        if (!hArcData) return E_ECLOSE;
        std::unique_ptr<ArchiveSession> owned;
        {
            std::lock_guard<std::mutex> lk(gSessionsMutex);
            auto it = gSessions.find(hArcData);
            if (it == gSessions.end()) return E_ECLOSE;
            owned = std::move(it->second);
            gSessions.erase(it);
        }
        owned.reset();
        return E_SUCCESS;
    } catch (...) {
        return E_ECLOSE;
    }
}

// ============================================================================
// Callbacks
// ============================================================================

DCPEXPORT void DCPCALL SetChangeVolProc(HANDLE hArcData, tChangeVolProc pChangeVolProc) {
    try {
        if (ArchiveSession* s = lookupSession(hArcData)) {
            s->setChangeVolProcAnsi(pChangeVolProc);
        } else {
            tlsVolAnsi = pChangeVolProc;
        }
    } catch (...) {}
}

DCPEXPORT void DCPCALL SetChangeVolProcW(HANDLE hArcData, tChangeVolProcW pChangeVolProc) {
    try {
        if (ArchiveSession* s = lookupSession(hArcData)) {
            s->setChangeVolProcWide(pChangeVolProc);
        } else {
            tlsVolWide = pChangeVolProc;
        }
    } catch (...) {}
}

DCPEXPORT void DCPCALL SetProcessDataProc(HANDLE hArcData, tProcessDataProc pProcessDataProc) {
    try {
        if (ArchiveSession* s = lookupSession(hArcData)) {
            s->setProcessDataProcAnsi(pProcessDataProc);
        } else {
            tlsProcAnsi = pProcessDataProc;
            std::lock_guard<std::mutex> lk(gGlobalCbMutex);
            gProcAnsi = pProcessDataProc;
        }
    } catch (...) {}
}

DCPEXPORT void DCPCALL SetProcessDataProcW(HANDLE hArcData, tProcessDataProcW pProcessDataProc) {
    try {
        if (ArchiveSession* s = lookupSession(hArcData)) {
            s->setProcessDataProcWide(pProcessDataProc);
        } else {
            tlsProcWide = pProcessDataProc;
            std::lock_guard<std::mutex> lk(gGlobalCbMutex);
            gProcWide = pProcessDataProc;
        }
    } catch (...) {}
}

// ============================================================================
// PackFiles & DeleteFiles (New, Update, Encrypted Update, Delete)
// ============================================================================

DCPEXPORT int DCPCALL PackFiles(char* PackedFile, char* SubPath, char* SrcPath, char* AddList, int Flags) {
    try {
        if (!PackedFile || *PackedFile == '\0' || !AddList) return E_EOPEN;
        const auto list = utf::parseDoubleNullUtf8(AddList);
        return PackEngine::packFiles(PackedFile,
                                     SubPath ? SubPath : "",
                                     SrcPath ? SrcPath : "",
                                     list,
                                     Flags,
                                     makeOperationProgressFn());
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_EWRITE;
    }
}

DCPEXPORT int DCPCALL PackFilesW(WCHAR* PackedFile, WCHAR* SubPath, WCHAR* SrcPath, WCHAR* AddList, int Flags) {
    try {
        if (!PackedFile || *PackedFile == 0 || !AddList) return E_EOPEN;
        const auto list = utf::parseDoubleNullUtf16(AddList);
        return PackEngine::packFiles(utf::utf16ToUtf8(PackedFile),
                                     SubPath ? utf::utf16ToUtf8(SubPath) : "",
                                     SrcPath ? utf::utf16ToUtf8(SrcPath) : "",
                                     list,
                                     Flags,
                                     makeOperationProgressFn());
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_EWRITE;
    }
}

DCPEXPORT int DCPCALL DeleteFiles(char* PackedFile, char* DeleteList) {
    try {
        if (!PackedFile || *PackedFile == '\0' || !DeleteList) return E_EOPEN;
        const auto list = utf::parseDoubleNullUtf8(DeleteList);
        return PackEngine::deleteFiles(PackedFile, list, makeOperationProgressFn());
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_EWRITE;
    }
}

DCPEXPORT int DCPCALL DeleteFilesW(WCHAR* PackedFile, WCHAR* DeleteList) {
    try {
        if (!PackedFile || *PackedFile == 0 || !DeleteList) return E_EOPEN;
        const auto list = utf::parseDoubleNullUtf16(DeleteList);
        return PackEngine::deleteFiles(utf::utf16ToUtf8(PackedFile), list, makeOperationProgressFn());
    } catch (const std::bad_alloc&) {
        return E_NO_MEMORY;
    } catch (...) {
        return E_EWRITE;
    }
}

// ============================================================================
// Configuration Dialog
// ============================================================================

DCPEXPORT void DCPCALL ConfigurePacker(HWND Parent, intptr_t DllInstance) {
    try {
        (void)DllInstance;
        showConfigDialog(Parent);
    } catch (...) {}
}
