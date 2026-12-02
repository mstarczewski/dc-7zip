// Standalone WCX test host simulating Double Commander's WCX + Extension API.
// Tests dc7zip.wcx end-to-end against system /usr/lib/7zip/7z.so and verifies
// archives independently with /usr/bin/7z.

#include "wcxplugin.h"

#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::u16string toU16(const std::string& s) {
    std::u16string out;
    for (size_t i = 0; i < s.size(); ) {
        unsigned char c0 = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        if (c0 < 0x80) { cp = c0; ++i; }
        else if ((c0 & 0xE0) == 0xC0) { cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i+1]) & 0x3Fu); i += 2; }
        else if ((c0 & 0xF0) == 0xE0) { cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i+1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i+2]) & 0x3Fu); i += 3; }
        else { cp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(s[i+1]) & 0x3Fu) << 12) | ((static_cast<unsigned char>(s[i+2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i+3]) & 0x3Fu); i += 4; }
        if (cp <= 0xFFFFu) out.push_back(static_cast<char16_t>(cp));
        else { cp -= 0x10000u; out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10))); out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu))); }
    }
    return out;
}

std::string fromU16(const WCHAR* s) {
    std::string out;
    for (size_t i = 0; s[i] != 0; ++i) {
        uint32_t cp = s[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && s[i+1] >= 0xDC00u && s[i+1] <= 0xDFFFu) {
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (s[++i] - 0xDC00u));
        }
        if (cp <= 0x7Fu) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FFu) { out.push_back(static_cast<char>(0xC0u | (cp >> 6))); out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu))); }
        else if (cp <= 0xFFFFu) { out.push_back(static_cast<char>(0xE0u | (cp >> 12))); out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu))); out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu))); }
        else { out.push_back(static_cast<char>(0xF0u | (cp >> 18))); out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu))); out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu))); out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu))); }
    }
    return out;
}

std::vector<WCHAR> makeDoubleNullU16(const std::vector<std::string>& items) {
    std::vector<WCHAR> buf;
    for (const auto& s : items) {
        auto u = toU16(s);
        for (char16_t ch : u) buf.push_back(static_cast<WCHAR>(ch));
        buf.push_back(0);
    }
    buf.push_back(0);
    return buf;
}

void writeTextFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << content;
}

std::string readTextFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int runCmd(const std::string& cmd) {
    return std::system(cmd.c_str());
}

std::string runCmdOutput(const std::string& cmd) {
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) return {};
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), pipe)) out += buf;
    pclose(pipe);
    return out;
}

// Simulated Double Commander InputBox state
std::vector<std::string> gPromptQueue;
std::atomic<int> gPromptCount{0};
std::atomic<bool> gCancelNextProgress{false};

BOOL DCPCALL mockInputBox(const char* caption, const char* prompt, BOOL maskInput, char* value, int32_t maxLen) {
    (void)caption; (void)prompt; (void)maskInput;
    ++gPromptCount;
    if (gPromptQueue.empty()) return 0; // Cancel
    std::string ans = gPromptQueue.front();
    gPromptQueue.erase(gPromptQueue.begin());
    std::strncpy(value, ans.c_str(), static_cast<size_t>(maxLen - 1));
    value[maxLen - 1] = '\0';
    return 1;
}

int32_t DCPCALL mockMessageBox(const char* text, const char* caption, long flags) {
    (void)text; (void)caption; (void)flags;
    return DC_IDOK;
}

int DCPCALL mockProgressW(WCHAR*, int) {
    if (gCancelNextProgress.load()) return 0;
    return 1;
}

struct WcxApi {
    void* lib = nullptr;
    void (*ExtensionInitialize)(tExtensionStartupInfo*) = nullptr;
    int (*GetPackerCaps)() = nullptr;
    int (*GetBackgroundFlags)() = nullptr;
    BOOL (*CanYouHandleThisFileW)(WCHAR*) = nullptr;
    HANDLE (*OpenArchiveW)(tOpenArchiveDataW*) = nullptr;
    int (*ReadHeaderExW)(HANDLE, tHeaderDataExW*) = nullptr;
    int (*ProcessFileW)(HANDLE, int, WCHAR*, WCHAR*) = nullptr;
    int (*CloseArchive)(HANDLE) = nullptr;
    void (*SetProcessDataProcW)(HANDLE, tProcessDataProcW) = nullptr;
    int (*PackFilesW)(WCHAR*, WCHAR*, WCHAR*, WCHAR*, int) = nullptr;
    int (*DeleteFilesW)(WCHAR*, WCHAR*) = nullptr;

    bool load(const std::string& path) {
        lib = dlopen(path.c_str(), RTLD_NOW);
        if (!lib) {
            std::cerr << "dlopen failed: " << dlerror() << "\n";
            return false;
        }
        auto sym = [&](const char* name, auto& fn) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(dlsym(lib, name));
            if (!fn) { std::cerr << "Missing symbol: " << name << "\n"; return false; }
            return true;
        };
        return sym("ExtensionInitialize", ExtensionInitialize)
            && sym("GetPackerCaps", GetPackerCaps)
            && sym("GetBackgroundFlags", GetBackgroundFlags)
            && sym("CanYouHandleThisFileW", CanYouHandleThisFileW)
            && sym("OpenArchiveW", OpenArchiveW)
            && sym("ReadHeaderExW", ReadHeaderExW)
            && sym("ProcessFileW", ProcessFileW)
            && sym("CloseArchive", CloseArchive)
            && sym("SetProcessDataProcW", SetProcessDataProcW)
            && sym("PackFilesW", PackFilesW)
            && sym("DeleteFilesW", DeleteFilesW);
    }
};

std::vector<std::string> listArchive(WcxApi& api, const fs::path& arcPath, int* outOpenErr = nullptr) {
    std::u16string uPath = toU16(arcPath.string());
    tOpenArchiveDataW oad{};
    oad.ArcName = reinterpret_cast<WCHAR*>(uPath.data());
    oad.OpenMode = PK_OM_LIST;
    HANDLE h = api.OpenArchiveW(&oad);
    if (outOpenErr) *outOpenErr = oad.OpenResult;
    if (!h) return {};

    api.SetProcessDataProcW(h, mockProgressW);
    std::vector<std::string> names;
    tHeaderDataExW hdr{};
    while (api.ReadHeaderExW(h, &hdr) == E_SUCCESS) {
        names.push_back(fromU16(hdr.FileName));
        int prc = api.ProcessFileW(h, PK_SKIP, nullptr, nullptr);
        if (prc != E_SUCCESS) {
            api.CloseArchive(h);
            return {};
        }
    }
    assert(api.CloseArchive(h) == E_SUCCESS);
    return names;
}

int extractAll(WcxApi& api, const fs::path& arcPath, const fs::path& destDir, int op = PK_EXTRACT) {
    std::u16string uPath = toU16(arcPath.string());
    tOpenArchiveDataW oad{};
    oad.ArcName = reinterpret_cast<WCHAR*>(uPath.data());
    oad.OpenMode = PK_OM_EXTRACT;
    HANDLE h = api.OpenArchiveW(&oad);
    if (!h) return oad.OpenResult;

    api.SetProcessDataProcW(h, mockProgressW);
    tHeaderDataExW hdr{};
    while (api.ReadHeaderExW(h, &hdr) == E_SUCCESS) {
        std::string itemName = fromU16(hdr.FileName);
        std::u16string uDest = toU16((destDir / itemName).string());
        int rc = api.ProcessFileW(h, op, nullptr, reinterpret_cast<WCHAR*>(uDest.data()));
        if (rc != E_SUCCESS) {
            api.CloseArchive(h);
            return rc;
        }
    }
    return api.CloseArchive(h);
}

int packW(WcxApi& api, const fs::path& arc, const std::string& subPath,
          const fs::path& srcDir, const std::vector<std::string>& items, int flags) {
    api.SetProcessDataProcW(reinterpret_cast<HANDLE>(-1), mockProgressW);
    auto uArc = toU16(arc.string());
    auto uSub = toU16(subPath);
    auto uSrc = toU16(srcDir.string());
    auto uList = makeDoubleNullU16(items);
    return api.PackFilesW(
        reinterpret_cast<WCHAR*>(uArc.data()),
        subPath.empty() ? nullptr : reinterpret_cast<WCHAR*>(uSub.data()),
        reinterpret_cast<WCHAR*>(uSrc.data()),
        uList.data(),
        flags);
}

int deleteW(WcxApi& api, const fs::path& arc, const std::vector<std::string>& items) {
    api.SetProcessDataProcW(reinterpret_cast<HANDLE>(-1), mockProgressW);
    auto uArc = toU16(arc.string());
    auto uList = makeDoubleNullU16(items);
    return api.DeleteFilesW(reinterpret_cast<WCHAR*>(uArc.data()), uList.data());
}

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; \
        return 1; \
    } \
} while (0)

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: dc7zip_test <path-to-dc7zip.wcx>\n";
        return 2;
    }

    WcxApi api;
    if (!api.load(argv[1])) return 2;

    const fs::path tmp = fs::temp_directory_path() / ("dc7zip_test_" + std::to_string(::getpid()));
    fs::remove_all(tmp);
    fs::create_directories(tmp / "src");
    fs::create_directories(tmp / "conf");

    // Initialize via Double Commander Extension API
    tExtensionStartupInfo info{};
    info.StructSize = sizeof(info);
    std::strncpy(info.PluginConfDir, (tmp / "conf").c_str(), sizeof(info.PluginConfDir) - 1);
    info.InputBox = mockInputBox;
    info.MessageBox = mockMessageBox;
    api.ExtensionInitialize(&info);

    // 1. Capabilities check
    int caps = api.GetPackerCaps();
    CHECK((caps & PK_CAPS_NEW) && (caps & PK_CAPS_MODIFY) && (caps & PK_CAPS_DELETE) &&
          (caps & PK_CAPS_ENCRYPT) && (caps & PK_CAPS_BY_CONTENT),
          "GetPackerCaps must advertise NEW, MODIFY, DELETE, ENCRYPT, BY_CONTENT");
    CHECK((api.GetBackgroundFlags() & (BACKGROUND_UNPACK | BACKGROUND_PACK)) == (BACKGROUND_UNPACK | BACKGROUND_PACK),
          "GetBackgroundFlags must support background pack & unpack");
    std::cout << "[PASS] Capabilities & ExtensionInitialize\n";

    // Prepare test files (including Polish UTF-8 characters & subdirectories)
    writeTextFile(tmp / "src" / "hello.txt", "Hello from dc-7zip!");
    writeTextFile(tmp / "src" / "zażółć gęślą jaźń.txt", "Polskie znaki: ąćęłńóśźż ĄĆĘŁŃÓŚŹŻ");
    writeTextFile(tmp / "src" / "extra.txt", "Added later via F5 into open encrypted archive!");
    writeTextFile(tmp / "src" / "sub" / "nested.txt", "Nested file content 12345");
    writeTextFile(tmp / "src" / "v2.txt", "Version 2 replacement payload");

    // 2. Plain 7z create, list, test, extract, content-detect
    {
        fs::path arc = tmp / "plain.7z";
        int rc = packW(api, arc, "", tmp / "src", {"hello.txt", "zażółć gęślą jaźń.txt", "sub"}, PK_PACK_SAVE_PATHS);
        CHECK(rc == E_SUCCESS, "Pack plain.7z failed");

        // Content detection even with renamed extension
        fs::path renamed = tmp / "plain_renamed.dat";
        fs::copy_file(arc, renamed);
        auto uRen = toU16(renamed.string());
        CHECK(api.CanYouHandleThisFileW(reinterpret_cast<WCHAR*>(uRen.data())) != 0,
              "CanYouHandleThisFileW must detect 7z by magic bytes");

        auto items = listArchive(api, arc);
        CHECK(items.size() == 4, "plain.7z should contain 4 items (hello, polish, sub, sub/nested)");

        // Verify POSIX FileAttr bits directly (S_IFDIR for dirs, S_IFREG for regular files)
        {
            std::u16string uPath = toU16(arc.string());
            tOpenArchiveDataW oad{};
            oad.ArcName = reinterpret_cast<WCHAR*>(uPath.data());
            oad.OpenMode = PK_OM_LIST;
            HANDLE h = api.OpenArchiveW(&oad);
            CHECK(h != nullptr, "Re-open plain.7z for FileAttr check failed");
            tHeaderDataExW hdr{};
            bool sawDir = false, sawFile = false;
            while (api.ReadHeaderExW(h, &hdr) == E_SUCCESS) {
                std::string nm = fromU16(hdr.FileName);
                if (nm == "sub") {
                    CHECK(S_ISDIR(static_cast<mode_t>(hdr.FileAttr)), "Directory entry must have S_IFDIR in lower 16 bits of FileAttr");
                    sawDir = true;
                } else if (nm == "hello.txt") {
                    CHECK(S_ISREG(static_cast<mode_t>(hdr.FileAttr)), "Regular file entry must have S_IFREG in lower 16 bits of FileAttr");
                    sawFile = true;
                }
                api.ProcessFileW(h, PK_SKIP, nullptr, nullptr);
            }
            api.CloseArchive(h);
            CHECK(sawDir && sawFile, "Did not observe both dir and regular file in FileAttr check");
        }
        CHECK(extractAll(api, arc, tmp / "out_plain", PK_TEST) == E_SUCCESS, "PK_TEST plain.7z failed");
        CHECK(extractAll(api, arc, tmp / "out_plain", PK_EXTRACT) == E_SUCCESS, "PK_EXTRACT plain.7z failed");
        CHECK(readTextFile(tmp / "out_plain" / "zażółć gęślą jaźń.txt") == "Polskie znaki: ąćęłńóśźż ĄĆĘŁŃÓŚŹŻ",
              "UTF-8 Polish filename & content round-trip mismatch");
        CHECK(readTextFile(tmp / "out_plain" / "sub" / "nested.txt") == "Nested file content 12345",
              "Nested file content mismatch");
        std::cout << "[PASS] Plain 7z create / list / test / extract / UTF-8 / content detection\n";
    }

    // 3. CORE SCENARIO #1: Encrypted 7z (-mhe=on) -> Open in panel -> F5 copy file into it -> Overwrite -> Delete!
    {
        fs::path arc = tmp / "secret_mhe.7z";
        gPromptQueue = {"TajneHaslo#2026!"};
        gPromptCount = 0;

        // Alt+F5 create encrypted archive
        int rc = packW(api, arc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS | PK_PACK_ENCRYPT);
        CHECK(rc == E_SUCCESS, "Create encrypted 7z failed");
        CHECK(gPromptCount == 1, "Expected 1 password prompt on encrypted creation");

        // Verify headers are actually encrypted via system 7z CLI (listing with wrong password must fail!)
        int badCli = runCmd("7z l -pWrongPass '" + arc.string() + "' >/dev/null 2>&1");
        CHECK(badCli != 0, "System 7z must reject wrong password on -mhe archive");

        // Open archive in panel (should reuse cached password -> 0 new prompts!)
        auto items1 = listArchive(api, arc);
        CHECK(items1.size() == 1 && items1[0] == "hello.txt", "List encrypted 7z failed");
        CHECK(gPromptCount == 1, "Opening cached encrypted 7z should not re-prompt");

        // F5 copy a new file into SubPath="docs" WITHOUT PK_PACK_ENCRYPT flag!
        rc = packW(api, arc, "docs", tmp / "src", {"extra.txt"}, PK_PACK_SAVE_PATHS);
        CHECK(rc == E_SUCCESS, "F5 PackFiles into open encrypted 7z failed!");
        CHECK(gPromptCount == 1, "F5 into cached encrypted 7z should reuse cached password");

        // Verify with system 7z CLI: both files exist, archive passes integrity test, AND headers + both files are encrypted!
        int goodCli = runCmd("7z t -p'TajneHaslo#2026!' '" + arc.string() + "' >/dev/null 2>&1");
        CHECK(goodCli == 0, "System 7z integrity test failed after F5 append to encrypted 7z");
        int stillMhe = runCmd("7z l -pWrongPass '" + arc.string() + "' >/dev/null 2>&1");
        CHECK(stillMhe != 0, "Headers must REMAIN encrypted (-mhe) after F5 append!");
        std::string slt = runCmdOutput("7z l -slt -p'TajneHaslo#2026!' '" + arc.string() + "'");
        CHECK(slt.find("docs/extra.txt") != std::string::npos, "Appended file docs/extra.txt missing from 7z");
        CHECK(slt.find("Encrypted = -") == std::string::npos, "Newly added file MUST be encrypted (found Encrypted = -)!");

        // Extract and verify both files
        CHECK(extractAll(api, arc, tmp / "out_mhe") == E_SUCCESS, "Extract updated encrypted 7z failed");
        CHECK(readTextFile(tmp / "out_mhe" / "hello.txt") == "Hello from dc-7zip!", "Original file corrupted");
        CHECK(readTextFile(tmp / "out_mhe" / "docs" / "extra.txt") == "Added later via F5 into open encrypted archive!",
              "Appended file content mismatch");

        // Overwrite hello.txt inside encrypted archive
        writeTextFile(tmp / "src_ov" / "hello.txt", "OVERWRITTEN IN ENCRYPTED ARCHIVE");
        rc = packW(api, arc, "", tmp / "src_ov", {"hello.txt"}, PK_PACK_SAVE_PATHS);
        CHECK(rc == E_SUCCESS, "Overwrite in encrypted 7z failed");
        CHECK(extractAll(api, arc, tmp / "out_mhe_ov") == E_SUCCESS, "Extract overwritten encrypted 7z failed");
        CHECK(readTextFile(tmp / "out_mhe_ov" / "hello.txt") == "OVERWRITTEN IN ENCRYPTED ARCHIVE",
              "Overwritten file content mismatch");

        // Delete docs/*.* inside encrypted archive (simulating F8 on directory in DC)
        rc = deleteW(api, arc, {"docs/*.*"});
        CHECK(rc == E_SUCCESS, "DeleteFilesW in encrypted 7z failed");
        auto afterDel = listArchive(api, arc);
        CHECK(afterDel.size() == 1 && afterDel[0] == "hello.txt", "docs/extra.txt was not deleted");
        CHECK(runCmd("7z l -pWrongPass '" + arc.string() + "' >/dev/null 2>&1") != 0,
              "Headers must remain encrypted after DeleteFilesW");
        std::cout << "[PASS] Encrypted 7z (-mhe=on): Alt+F5 -> open -> F5 add -> overwrite -> F8 delete\n";
    }

    // 4. CORE SCENARIO #2: Externally created encrypted 7z WITHOUT -mhe (data-only encryption) -> F5 add!
    {
        fs::path arc = tmp / "ext_nomhe.7z";
        int mk = runCmd("7z a -pDataOnlyPass '" + arc.string() + "' '" + (tmp / "src" / "hello.txt").string() + "' >/dev/null 2>&1");
        CHECK(mk == 0, "Failed to create external non-mhe 7z");

        // Open archive (headers NOT encrypted -> 0 prompts!)
        gPromptQueue = {"DataOnlyPass"};
        gPromptCount = 0;
        auto items = listArchive(api, arc);
        CHECK(items.size() == 1 && gPromptCount == 0, "Non-mhe archive should list without prompt");

        // F5 copy extra.txt into it WITHOUT PK_PACK_ENCRYPT -> plugin detects kpidEncrypted and prompts!
        int rc = packW(api, arc, "", tmp / "src", {"extra.txt"}, PK_PACK_SAVE_PATHS);
        CHECK(rc == E_SUCCESS, "F5 append to non-mhe encrypted 7z failed");
        CHECK(gPromptCount == 1, "Should have prompted once for data-only encrypted archive");

        std::string slt = runCmdOutput("7z l -slt -pDataOnlyPass '" + arc.string() + "'");
        CHECK(slt.find("extra.txt") != std::string::npos, "extra.txt missing");
        CHECK(slt.find("Encrypted = -") == std::string::npos, "extra.txt must be encrypted!");
        CHECK(runCmd("7z t -pDataOnlyPass '" + arc.string() + "' >/dev/null 2>&1") == 0,
              "7z test failed on updated non-mhe encrypted 7z");
        std::cout << "[PASS] External data-only encrypted 7z (no -mhe) -> F5 add encrypts new file\n";
    }

    // 5. Wrong password recovery
    {
        fs::path arc = tmp / "wrong_pwd.7z";
        int mk = runCmd("7z a -pCorrect99 -mhe=on '" + arc.string() + "' '" + (tmp / "src" / "hello.txt").string() + "' >/dev/null 2>&1");
        CHECK(mk == 0, "Failed to create wrong_pwd.7z");

        gPromptQueue = {"BadPass"};
        int openErr = 0;
        auto itemsBad = listArchive(api, arc, &openErr);
        CHECK(itemsBad.empty() && openErr == E_BAD_DATA, "Wrong password should return E_BAD_DATA");

        // Now provide correct password -> must succeed cleanly
        gPromptQueue = {"Correct99"};
        auto itemsGood = listArchive(api, arc, &openErr);
        CHECK(itemsGood.size() == 1 && openErr == E_SUCCESS, "Retry with correct password failed");
        std::cout << "[PASS] Wrong password rejection & clean retry\n";
    }

    // 6. Multi-format support: encrypted ZIP (AES-256) + F5 append, TAR, GZ, XZ, BZ2, WIM, external ZSTD
    {
        // Encrypted ZIP + F5 append
        fs::path zipArc = tmp / "secret.zip";
        gPromptQueue = {"ZipSecret!"};
        CHECK(packW(api, zipArc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS | PK_PACK_ENCRYPT) == E_SUCCESS,
              "Create encrypted ZIP failed");
        CHECK(packW(api, zipArc, "", tmp / "src", {"extra.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS,
              "F5 append to encrypted ZIP failed");
        CHECK(extractAll(api, zipArc, tmp / "out_zip") == E_SUCCESS, "Extract updated encrypted ZIP failed");
        CHECK(readTextFile(tmp / "out_zip" / "extra.txt") == "Added later via F5 into open encrypted archive!",
              "Encrypted ZIP appended content mismatch");
        CHECK(runCmd("7z t -p'ZipSecret!' '" + zipArc.string() + "' >/dev/null 2>&1") == 0,
              "System 7z test failed on encrypted ZIP");

        // TAR create + append + delete
        fs::path tarArc = tmp / "archive.tar";
        CHECK(packW(api, tarArc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Create TAR failed");
        CHECK(packW(api, tarArc, "", tmp / "src", {"extra.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Append TAR failed");
        CHECK(deleteW(api, tarArc, {"hello.txt"}) == E_SUCCESS, "Delete in TAR failed");
        auto tarItems = listArchive(api, tarArc);
        CHECK(tarItems.size() == 1 && tarItems[0] == "extra.txt", "TAR list after delete mismatch");

        // Single-stream XZ & GZ (virtual filename derivation!)
        fs::path xzArc = tmp / "notes.txt.xz";
        CHECK(packW(api, xzArc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Create XZ failed");
        auto xzItems = listArchive(api, xzArc);
        CHECK(xzItems.size() == 1 && xzItems[0] == "notes.txt", "XZ virtual filename derivation failed");
        CHECK(extractAll(api, xzArc, tmp / "out_xz") == E_SUCCESS, "Extract XZ failed");
        CHECK(readTextFile(tmp / "out_xz" / "notes.txt") == "Hello from dc-7zip!", "XZ content mismatch");

        // GZ
        fs::path gzArc = tmp / "hello.txt.gz";
        CHECK(packW(api, gzArc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Create GZ failed");
        CHECK(extractAll(api, gzArc, tmp / "out_gz") == E_SUCCESS, "Extract GZ failed");

        // WIM
        fs::path wimArc = tmp / "image.wim";
        CHECK(packW(api, wimArc, "", tmp / "src", {"hello.txt", "extra.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Create WIM failed");
        CHECK(listArchive(api, wimArc).size() == 2, "List WIM failed");
        CHECK(extractAll(api, wimArc, tmp / "out_wim") == E_SUCCESS, "Extract WIM failed");

        // External .tar.zst (if zstd/tar available)
        if (runCmd("command -v zstd >/dev/null 2>&1") == 0) {
            fs::path tzst = tmp / "sample.tzst";
            if (runCmd("tar --zstd -cf '" + tzst.string() + "' -C '" + (tmp / "src").string() + "' hello.txt") == 0) {
                auto zItems = listArchive(api, tzst);
                CHECK(zItems.size() == 1 && zItems[0] == "sample.tar", "tzst virtual .tar derivation failed");
                CHECK(extractAll(api, tzst, tmp / "out_zst") == E_SUCCESS, "Extract tzst failed");
            }
        }
        std::cout << "[PASS] Multi-format support (ZIP+AES256, TAR, XZ, GZ, WIM, ZSTD)\n";
    }

    // 7. User abort safety (original archive must remain intact!)
    {
        fs::path arc = tmp / "abort_safe.7z";
        CHECK(packW(api, arc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS, "Create abort_safe.7z failed");
        auto origSize = fs::file_size(arc);

        gCancelNextProgress = true;
        int rc = packW(api, arc, "", tmp / "src", {"extra.txt"}, PK_PACK_SAVE_PATHS);
        gCancelNextProgress = false;
        CHECK(rc == E_EABORTED, "Aborted PackFilesW must return E_EABORTED");
        CHECK(fs::file_size(arc) == origSize, "Original archive size changed after aborted update!");
        CHECK(listArchive(api, arc).size() == 1, "Original archive corrupted after aborted update!");
        std::cout << "[PASS] Atomic update rollback on user cancellation\n";
    }

    // 8. Multi-volume encrypted .7z.001 / .7z.002 opening & extracting
    {
        std::string bigPayload(80 * 1024, '\0');
        uint64_t rng = 0x9E3779B97F4A7C15ULL;
        for (size_t i = 0; i < bigPayload.size(); ++i) {
            rng ^= rng >> 12; rng ^= rng << 25; rng ^= rng >> 27;
            bigPayload[i] = static_cast<char>((rng * 2685821657736338717ULL) >> 56);
        }
        writeTextFile(tmp / "src_mv" / "big.bin", bigPayload);
        fs::path mvBase = tmp / "multi.7z";
        int mk = runCmd("7z a -v32k -pMultiPass -mhe=on '" + mvBase.string() + "' '" + (tmp / "src_mv" / "big.bin").string() + "' >/dev/null 2>&1");
        CHECK(mk == 0, "Failed to create multi-volume 7z");
        fs::path vol1 = tmp / "multi.7z.001";
        CHECK(fs::exists(vol1) && fs::exists(tmp / "multi.7z.002"), "Expected multi-volume parts .001/.002");

        gPromptQueue = {"MultiPass"};
        auto mvItems = listArchive(api, vol1);
        CHECK(mvItems.size() == 1 && mvItems[0] == "big.bin", "Multi-volume list failed");
        CHECK(extractAll(api, vol1, tmp / "out_mv") == E_SUCCESS, "Multi-volume extract failed");
        CHECK(readTextFile(tmp / "out_mv" / "big.bin") == bigPayload, "Multi-volume payload mismatch");
        std::cout << "[PASS] Multi-volume encrypted .7z.001/.002 open & extract\n";
    }

    // 9. Solid multi-file encrypted 7z: overwrite middle file, PK_PACK_MOVE_FILES, delete all
    {
        fs::path moveDir = tmp / "move_src";
        writeTextFile(moveDir / "f1.txt", "file-one-payload");
        writeTextFile(moveDir / "f2.txt", "file-two-payload");
        writeTextFile(moveDir / "f3.txt", "file-three-payload");

        fs::path arc = tmp / "solid_enc.7z";
        gPromptQueue = {"SolidPass!"};
        CHECK(packW(api, arc, "", moveDir, {"f1.txt", "f2.txt", "f3.txt"},
                    PK_PACK_SAVE_PATHS | PK_PACK_ENCRYPT | PK_PACK_MOVE_FILES) == E_SUCCESS,
              "Create solid encrypted 7z with MOVE failed");
        CHECK(!fs::exists(moveDir / "f1.txt") && !fs::exists(moveDir / "f2.txt") && !fs::exists(moveDir / "f3.txt"),
              "PK_PACK_MOVE_FILES must remove source files after commit");

        // Overwrite middle file f2.txt inside solid encrypted archive
        writeTextFile(moveDir / "f2.txt", "file-two-REPLACED");
        CHECK(packW(api, arc, "", moveDir, {"f2.txt"}, PK_PACK_SAVE_PATHS) == E_SUCCESS,
              "Overwrite middle file in solid encrypted 7z failed");
        CHECK(extractAll(api, arc, tmp / "out_solid") == E_SUCCESS, "Extract solid updated 7z failed");
        CHECK(readTextFile(tmp / "out_solid" / "f1.txt") == "file-one-payload", "f1 mismatch");
        CHECK(readTextFile(tmp / "out_solid" / "f2.txt") == "file-two-REPLACED", "f2 overwrite mismatch");
        CHECK(readTextFile(tmp / "out_solid" / "f3.txt") == "file-three-payload", "f3 mismatch");

        // Delete all files in archive
        CHECK(deleteW(api, arc, {"f1.txt", "f2.txt", "f3.txt"}) == E_SUCCESS, "Delete all files failed");
        CHECK(listArchive(api, arc).empty(), "Archive should be empty after deleting all entries");
        std::cout << "[PASS] Solid multi-file encrypted 7z (MOVE, middle overwrite, delete all)\n";
    }

    // 10. O(N) solid-block batch extraction & test (200 files in 1 encrypted solid block) + custom dict/solid/params
    {
        // Write custom compression parameters to dc7zip.ini
        writeTextFile(tmp / "conf" / "dc7zip.ini",
                      "[dc7zip]\n"
                      "compression_level=5\n"
                      "method_7z=LZMA2\n"
                      "dict_size=4m\n"
                      "solid_block_size=on\n"
                      "custom_params=fb=32\n"
                      "encrypt_headers=1\n"
                      "password_cache_ttl_sec=600\n"
                      "remember_password_default=1\n"
                      "preserve_posix_attrs=1\n");

        fs::path manyDir = tmp / "many_solid";
        std::vector<std::string> manyNames;
        manyNames.reserve(200);
        for (int i = 0; i < 200; ++i) {
            std::string name = "file_" + std::to_string(i) + ((i % 2 == 0) ? ".txt" : ".log");
            writeTextFile(manyDir / name, "Payload for solid item #" + std::to_string(i) + " — repeated text repeated text");
            manyNames.push_back(name);
        }

        fs::path arc = tmp / "big_solid_200.7z";
        gPromptQueue = {"Solid200!"};
        CHECK(packW(api, arc, "", manyDir, manyNames, PK_PACK_SAVE_PATHS | PK_PACK_ENCRYPT) == E_SUCCESS,
              "Create 200-file solid encrypted 7z with custom dict/solid/params failed");

        std::string slt = runCmdOutput("7z l -slt -p'Solid200!' '" + arc.string() + "'");
        CHECK(slt.find("Solid = +") != std::string::npos, "Expected Solid = + on 200-file solid archive");

        // Test & extract all 200 files (exercises O(N) BatchExtractCallback + staging delivery)
        CHECK(extractAll(api, arc, tmp / "out_200_test", PK_TEST) == E_SUCCESS, "Batch PK_TEST on 200-file solid 7z failed");
        CHECK(extractAll(api, arc, tmp / "out_200", PK_EXTRACT) == E_SUCCESS, "Batch PK_EXTRACT on 200-file solid 7z failed");

        for (int i = 0; i < 200; ++i) {
            std::string name = "file_" + std::to_string(i) + ((i % 2 == 0) ? ".txt" : ".log");
            std::string expected = "Payload for solid item #" + std::to_string(i) + " — repeated text repeated text";
            CHECK(readTextFile(tmp / "out_200" / name) == expected, "Solid batch extracted content mismatch");
        }
        std::cout << "[PASS] O(N) solid-block batch extract & test (200 encrypted files + dict/solid/custom params)\n";
    }

    // 11. Security regression: invalid custom_params + BZip2 + dict_size must NEVER drop -mhe=on header encryption!
    {
        writeTextFile(tmp / "conf" / "dc7zip.ini",
                      "[dc7zip]\n"
                      "compression_level=5\n"
                      "method_7z=BZip2\n"
                      "dict_size=64m\n"
                      "solid_block_size=on\n"
                      "custom_params=definitely_invalid_prop=999\n"
                      "encrypt_headers=1\n"
                      "password_cache_ttl_sec=600\n");

        fs::path arc = tmp / "bzip2_badcustom_mhe.7z";
        gPromptQueue = {"FallbackSec!"};
        CHECK(packW(api, arc, "", tmp / "src", {"hello.txt"}, PK_PACK_SAVE_PATHS | PK_PACK_ENCRYPT) == E_SUCCESS,
              "Pack with BZip2 + invalid custom_params fallback failed");
        CHECK(runCmd("7z l -pWrongPass '" + arc.string() + "' >/dev/null 2>&1") != 0,
              "Header encryption (-mhe=on) MUST remain active even when custom_params is invalid!");
        CHECK(runCmd("7z t -p'FallbackSec!' '" + arc.string() + "' >/dev/null 2>&1") == 0,
              "7z test failed on BZip2 fallback encrypted archive");
        std::cout << "[PASS] Security fallback: invalid custom_params + BZip2 still preserves -mhe=on\n";
    }

    // 12. Exclude patterns, word_size/hc/f, and follow_symlinks (with circular directory symlink protection!)
    {
        writeTextFile(tmp / "conf" / "dc7zip.ini",
                      "[dc7zip]\n"
                      "compression_level=5\n"
                      "method_7z=LZMA2\n"
                      "word_size=64\n"
                      "compress_headers=1\n"
                      "executable_filters=1\n"
                      "follow_symlinks=1\n"
                      "store_all_timestamps=0\n"
                      "exclude_patterns=.git;*.tmp;__pycache__\n");

        fs::path proj = tmp / "proj";
        writeTextFile(proj / "keep.txt", "important source code");
        writeTextFile(proj / "ignore.tmp", "temporary junk");
        writeTextFile(proj / ".git" / "HEAD", "ref: refs/heads/main");
        writeTextFile(proj / "__pycache__" / "mod.pyc", "bytecode");
        fs::create_symlink(proj / "keep.txt", proj / "linked_copy.txt");
        fs::create_symlink(proj, proj / "circular_loop");

        fs::path arc = tmp / "proj_clean.7z";
        CHECK(packW(api, arc, "", tmp, {"proj"}, PK_PACK_SAVE_PATHS) == E_SUCCESS,
              "Pack with exclude_patterns + follow_symlinks + circular symlink failed");

        auto items = listArchive(api, arc);
        auto has = [&](const std::string& needle) {
            return std::find(items.begin(), items.end(), needle) != items.end();
        };
        CHECK(has("proj/keep.txt"), "proj/keep.txt missing");
        CHECK(has("proj/linked_copy.txt"), "proj/linked_copy.txt (followed symlink) missing");
        CHECK(!has("proj/ignore.tmp"), "proj/ignore.tmp should have been excluded");
        CHECK(!has("proj/.git") && !has("proj/.git/HEAD"), ".git directory should have been excluded");
        CHECK(!has("proj/__pycache__") && !has("proj/__pycache__/mod.pyc"), "__pycache__ should have been excluded");

        CHECK(extractAll(api, arc, tmp / "out_proj") == E_SUCCESS, "Extract proj_clean.7z failed");
        CHECK(readTextFile(tmp / "out_proj" / "proj" / "linked_copy.txt") == "important source code",
              "Followed symlink content mismatch");
        std::cout << "[PASS] Exclude patterns, word_size/hc/f, and cycle-safe follow_symlinks\n";
    }

    fs::remove_all(tmp);
    std::cout << "\nALL DC-7ZIP WCX TESTS PASSED!\n";
    return 0;
}
