// Double Commander / Total Commander Packer (WCX) + Extension API header.
// Struct layouts verified against Double Commander x86_64 Linux (packed records).
#pragma once

#include <cstddef>
#include <cstdint>

#define DCPCALL
#define DCPEXPORT extern "C" __attribute__((visibility("default")))

using HANDLE = void*;
using HWND   = void*;
using WCHAR  = uint16_t;   // UTF-16LE (NOT Linux 4-byte wchar_t!)
using DWORD  = uint32_t;
using BOOL   = int32_t;

// Error codes returned to calling program
constexpr int E_SUCCESS         = 0;
constexpr int E_END_ARCHIVE     = 10; // No more files in archive
constexpr int E_NO_MEMORY       = 11; // Not enough memory
constexpr int E_BAD_DATA        = 12; // CRC / data error
constexpr int E_BAD_ARCHIVE     = 13; // CRC error in archive data
constexpr int E_UNKNOWN_FORMAT  = 14; // Archive format unknown
constexpr int E_EOPEN           = 15; // Cannot open existing file
constexpr int E_ECREATE         = 16; // Cannot create file
constexpr int E_ECLOSE          = 17; // Error closing file
constexpr int E_EREAD           = 18; // Error reading from file
constexpr int E_EWRITE          = 19; // Error writing to file
constexpr int E_SMALL_BUF       = 20; // Buffer too small
constexpr int E_EABORTED        = 21; // Function aborted by user
constexpr int E_NO_FILES        = 22; // No files found
constexpr int E_TOO_MANY_FILES  = 23; // Too many files to pack
constexpr int E_NOT_SUPPORTED   = 24; // Function not supported

// OpenArchive modes
constexpr int PK_OM_LIST    = 0;
constexpr int PK_OM_EXTRACT = 1;

// ProcessFile operations
constexpr int PK_SKIP    = 0;
constexpr int PK_TEST    = 1;
constexpr int PK_EXTRACT = 2;

// PackFiles flags
constexpr int PK_PACK_MOVE_FILES     = 1;
constexpr int PK_PACK_SAVE_PATHS     = 2;
constexpr int PK_PACK_ENCRYPT        = 4;

// GetPackerCaps return flags
constexpr int PK_CAPS_NEW         = 1;
constexpr int PK_CAPS_MODIFY      = 2;
constexpr int PK_CAPS_MULTIPLE    = 4;
constexpr int PK_CAPS_DELETE      = 8;
constexpr int PK_CAPS_OPTIONS     = 16;
constexpr int PK_CAPS_MEMPACK     = 32;
constexpr int PK_CAPS_BY_CONTENT  = 64;
constexpr int PK_CAPS_SEARCHTEXT  = 128;
constexpr int PK_CAPS_HIDE        = 256;
constexpr int PK_CAPS_ENCRYPT     = 512;

// GetBackgroundFlags return flags
constexpr int BACKGROUND_UNPACK = 1;
constexpr int BACKGROUND_PACK   = 2;
constexpr int BACKGROUND_MEMPACK = 4;

// ChangeVolProc modes
constexpr int PK_VOL_ASK    = 0;
constexpr int PK_VOL_NOTIFY = 1;

// Double Commander / Windows file attribute bits in tHeaderData*::FileAttr
constexpr int32_t WCX_FA_READONLY  = 0x01;
constexpr int32_t WCX_FA_HIDDEN    = 0x02;
constexpr int32_t WCX_FA_SYSTEM    = 0x04;
constexpr int32_t WCX_FA_VOLUMEID  = 0x08;
constexpr int32_t WCX_FA_DIRECTORY = 0x10;
constexpr int32_t WCX_FA_ARCHIVE   = 0x20;
// Double Commander also recognizes POSIX mode bits shifted into upper 16 bits
// when HostOS is Unix (3) or standard POSIX S_IFMT bits in FileAttr.
constexpr int32_t WCX_HOST_OS_UNIX = 3;

// MessageBox flags (Double Commander Extension API)
constexpr long DC_MB_OK              = 0x00000000L;
constexpr long DC_MB_OKCANCEL        = 0x00000001L;
constexpr long DC_MB_YESNO           = 0x00000004L;
constexpr long DC_MB_ICONERROR       = 0x00000010L;
constexpr long DC_MB_ICONQUESTION    = 0x00000020L;
constexpr long DC_MB_ICONWARNING     = 0x00000030L;
constexpr long DC_MB_ICONINFORMATION = 0x00000040L;

constexpr int DC_IDOK     = 1;
constexpr int DC_IDCANCEL = 2;
constexpr int DC_IDYES    = 6;
constexpr int DC_IDNO     = 7;

constexpr int WCX_MAX_PATH = 260;
constexpr int DC_EXT_MAX_PATH = 16384; // Verified from Double Commander x86_64 binaries

#pragma pack(push, 1)

struct tHeaderData {
    char ArcName[260];
    char FileName[260];
    int32_t Flags;
    int32_t PackSize;
    int32_t UnpSize;
    int32_t HostOS;
    int32_t FileCRC;
    int32_t FileTime;
    int32_t UnpVer;
    int32_t Method;
    int32_t FileAttr;
    char* CmtBuf;
    int32_t CmtBufSize;
    int32_t CmtSize;
    int32_t CmtState;
};

struct tHeaderDataEx {
    char ArcName[1024];
    char FileName[1024];
    int32_t Flags;
    uint32_t PackSize;
    uint32_t PackSizeHigh;
    uint32_t UnpSize;
    uint32_t UnpSizeHigh;
    int32_t HostOS;
    int32_t FileCRC;
    int32_t FileTime;
    int32_t UnpVer;
    int32_t Method;
    int32_t FileAttr;
    char* CmtBuf;
    int32_t CmtBufSize;
    int32_t CmtSize;
    int32_t CmtState;
    char Reserved[1024];
};

struct tHeaderDataExW {
    WCHAR ArcName[1024];
    WCHAR FileName[1024];
    int32_t Flags;
    uint32_t PackSize;
    uint32_t PackSizeHigh;
    uint32_t UnpSize;
    uint32_t UnpSizeHigh;
    int32_t HostOS;
    int32_t FileCRC;
    int32_t FileTime;
    int32_t UnpVer;
    int32_t Method;
    int32_t FileAttr;
    char* CmtBuf;
    int32_t CmtBufSize;
    int32_t CmtSize;
    int32_t CmtState;
    char Reserved[1024];
};

struct tOpenArchiveData {
    char* ArcName;
    int32_t OpenMode;
    int32_t OpenResult;
    char* CmtBuf;
    int32_t CmtBufSize;
    int32_t CmtSize;
    int32_t CmtState;
};

struct tOpenArchiveDataW {
    WCHAR* ArcName;
    int32_t OpenMode;
    int32_t OpenResult;
    char* CmtBuf;
    int32_t CmtBufSize;
    int32_t CmtSize;
    int32_t CmtState;
};

struct PackDefaultParamStruct {
    int32_t size;
    DWORD PluginInterfaceVersionLow;
    DWORD PluginInterfaceVersionHi;
    char DefaultIniName[WCX_MAX_PATH];
};

using tChangeVolProc    = int (DCPCALL *)(char* ArcName, int Mode);
using tChangeVolProcW   = int (DCPCALL *)(WCHAR* ArcName, int Mode);
using tProcessDataProc  = int (DCPCALL *)(char* FileName, int Size);
using tProcessDataProcW = int (DCPCALL *)(WCHAR* FileName, int Size);

using tDlgProc = intptr_t (DCPCALL *)(uintptr_t pDlg, char* DlgItemName, intptr_t Msg, intptr_t wParam, intptr_t lParam);
using tInputBoxProc = BOOL (DCPCALL *)(const char* Caption, const char* Prompt, BOOL MaskInput, char* Value, int32_t ValueMaxLen);
using tMessageBoxProc = int32_t (DCPCALL *)(const char* Text, const char* Caption, long Flags);
using tDialogBoxLFMProc = BOOL (DCPCALL *)(intptr_t LFMData, unsigned long DataSize, tDlgProc DlgProc);
using tDialogBoxLRSProc = BOOL (DCPCALL *)(intptr_t LRSData, unsigned long DataSize, tDlgProc DlgProc);
using tDialogBoxLFMFileProc = BOOL (DCPCALL *)(const char* LFMFileName, tDlgProc DlgProc);
using tSendDlgMsgProc = intptr_t (DCPCALL *)(uintptr_t pDlg, char* DlgItemName, intptr_t Msg, intptr_t wParam, intptr_t lParam);

struct tExtensionStartupInfo {
    uint32_t StructSize;
    char PluginDir[DC_EXT_MAX_PATH];
    char PluginConfDir[DC_EXT_MAX_PATH];
    tInputBoxProc InputBox;
    tMessageBoxProc MessageBox;
    tDialogBoxLFMProc DialogBoxLFM;
    tDialogBoxLRSProc DialogBoxLRS;
    tDialogBoxLFMFileProc DialogBoxLFMFile;
    tSendDlgMsgProc SendDlgMsg;
    uint8_t Reserved[4096 * sizeof(void*)];
};

#pragma pack(pop)

static_assert(sizeof(tExtensionStartupInfo) == 65588, "tExtensionStartupInfo size must match DC ABI");
static_assert(offsetof(tExtensionStartupInfo, InputBox) == 0x8004, "InputBox offset must match DC ABI");
static_assert(offsetof(tExtensionStartupInfo, MessageBox) == 0x800c, "MessageBox offset must match DC ABI");
static_assert(offsetof(tHeaderDataExW, FileName) == 0x800, "tHeaderDataExW::FileName offset must match DC ABI");
static_assert(offsetof(tHeaderDataExW, Flags) == 0x1000, "tHeaderDataExW::Flags offset must match DC ABI");
static_assert(offsetof(tHeaderDataExW, FileAttr) == 0x1028, "tHeaderDataExW::FileAttr offset must match DC ABI");
static_assert(offsetof(tHeaderDataExW, Reserved) == 0x1040, "tHeaderDataExW::Reserved offset must match DC ABI");
