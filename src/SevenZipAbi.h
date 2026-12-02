// Self-contained Linux x86_64 COM ABI definitions for official 7-Zip (7z.so).
// Verified directly against /usr/lib/7zip/7z.so (7-Zip 26.x / 24.x / 23.x).
#pragma once

#include <cstdint>
#include <cstring>
#include <cwchar>

namespace sz {

using HRESULT = int32_t;
using PROPID  = uint32_t;
using VARTYPE = uint16_t;
using OLECHAR = wchar_t;  // 4-byte UTF-32 on Linux x86_64 7z.so
using BSTR    = OLECHAR*;

// Standard COM HRESULT values
constexpr HRESULT kS_OK             = 0x00000000;
constexpr HRESULT kS_FALSE          = 0x00000001;
constexpr HRESULT kE_NOTIMPL        = static_cast<HRESULT>(0x80004001);
constexpr HRESULT kE_NOINTERFACE    = static_cast<HRESULT>(0x80004002);
constexpr HRESULT kE_ABORT          = static_cast<HRESULT>(0x80004004);
constexpr HRESULT kE_FAIL           = static_cast<HRESULT>(0x80004005);
constexpr HRESULT kE_OUTOFMEMORY    = static_cast<HRESULT>(0x8007000E);
constexpr HRESULT kE_INVALIDARG     = static_cast<HRESULT>(0x80070057);

inline bool succeeded(HRESULT hr) { return hr >= 0; }
inline bool failed(HRESULT hr) { return hr < 0; }

// VARTYPE constants
constexpr VARTYPE kVT_EMPTY    = 0;
constexpr VARTYPE kVT_I2       = 2;
constexpr VARTYPE kVT_I4       = 3;
constexpr VARTYPE kVT_BSTR     = 8;
constexpr VARTYPE kVT_BOOL     = 11;
constexpr VARTYPE kVT_I1       = 16;
constexpr VARTYPE kVT_UI1      = 17;
constexpr VARTYPE kVT_UI2      = 18;
constexpr VARTYPE kVT_UI4      = 19;
constexpr VARTYPE kVT_I8       = 20;
constexpr VARTYPE kVT_UI8      = 21;
constexpr VARTYPE kVT_FILETIME = 64;

constexpr int16_t kVARIANT_TRUE  = -1;
constexpr int16_t kVARIANT_FALSE = 0;

// Seek origins
constexpr uint32_t kSTREAM_SEEK_SET = 0;
constexpr uint32_t kSTREAM_SEEK_CUR = 1;
constexpr uint32_t kSTREAM_SEEK_END = 2;

struct GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];

    bool operator==(const GUID& o) const noexcept {
        return std::memcmp(this, &o, sizeof(GUID)) == 0;
    }
    bool operator!=(const GUID& o) const noexcept { return !(*this == o); }
};

struct FILETIME {
    uint32_t dwLowDateTime;
    uint32_t dwHighDateTime;
};

struct PROPVARIANT {
    VARTYPE  vt;
    uint16_t wReserved1;
    uint16_t wReserved2;
    uint16_t wReserved3;
    union {
        int8_t   cVal;
        uint8_t  bVal;
        int16_t  iVal;
        uint16_t uiVal;
        int32_t  lVal;
        uint32_t ulVal;
        int64_t  hVal;
        uint64_t uhVal;
        int16_t  boolVal;
        BSTR     bstrVal;
        FILETIME filetime;
    };
};

static_assert(sizeof(PROPVARIANT) == 16, "Linux 7z.so PROPVARIANT is 16 bytes");

// Handler property IDs for GetHandlerProperty2
namespace HandlerPropID {
constexpr PROPID kName            = 0;
constexpr PROPID kClassID         = 1;
constexpr PROPID kExtension       = 2;
constexpr PROPID kAddExtension    = 3;
constexpr PROPID kUpdate          = 4;
constexpr PROPID kKeepName        = 5;
constexpr PROPID kSignature       = 6;
constexpr PROPID kMultiSignature  = 7;
constexpr PROPID kSignatureOffset = 8;
constexpr PROPID kAltStreams      = 9;
constexpr PROPID kNtSecure        = 10;
constexpr PROPID kFlags           = 11;
constexpr PROPID kTimeFlags       = 12;
} // namespace HandlerPropID

// Handler flags (NArcInfoFlags)
namespace ArcInfoFlags {
constexpr uint32_t kKeepName       = 1u << 0;
constexpr uint32_t kFindSignature  = 1u << 1;
constexpr uint32_t kAltStreams     = 1u << 2;
constexpr uint32_t kNtSecure       = 1u << 3;
constexpr uint32_t kSymLinks       = 1u << 4;
constexpr uint32_t kHardLinks      = 1u << 5;
constexpr uint32_t kUseGlobalOffset = 1u << 6;
constexpr uint32_t kStartOpen      = 1u << 7;
constexpr uint32_t kBackwardOpen   = 1u << 8;
constexpr uint32_t kPreArc         = 1u << 9;
constexpr uint32_t kPureStartOpen  = 1u << 10;
constexpr uint32_t kByExtOnlyOpen  = 1u << 11;
} // namespace ArcInfoFlags

// Standard 7-Zip item & archive property IDs (PropID.h)
namespace PropID {
constexpr PROPID kNoProperty    = 0;
constexpr PROPID kMainSubfile   = 1;
constexpr PROPID kHandlerItemIndex = 2;
constexpr PROPID kPath          = 3;
constexpr PROPID kName          = 4;
constexpr PROPID kExtension     = 5;
constexpr PROPID kIsDir         = 6;
constexpr PROPID kSize          = 7;
constexpr PROPID kPackSize      = 8;
constexpr PROPID kAttrib        = 9;
constexpr PROPID kCTime         = 10;
constexpr PROPID kATime         = 11;
constexpr PROPID kMTime         = 12;
constexpr PROPID kSolid         = 13;
constexpr PROPID kCommented     = 14;
constexpr PROPID kEncrypted     = 15;
constexpr PROPID kSplitBefore   = 16;
constexpr PROPID kSplitAfter    = 17;
constexpr PROPID kDictionarySize = 18;
constexpr PROPID kCRC           = 19;
constexpr PROPID kType          = 20;
constexpr PROPID kIsAnti        = 21;
constexpr PROPID kMethod        = 22;
constexpr PROPID kHostOS        = 23;
constexpr PROPID kFileSystem    = 24;
constexpr PROPID kUser          = 25;
constexpr PROPID kGroup         = 26;
constexpr PROPID kBlock         = 27;
constexpr PROPID kComment       = 28;
constexpr PROPID kPosition      = 29;
constexpr PROPID kPrefix        = 30;
constexpr PROPID kNumSubDirs    = 31;
constexpr PROPID kNumSubFiles   = 32;
constexpr PROPID kUnpackVer     = 33;
constexpr PROPID kVolume        = 34;
constexpr PROPID kIsVolume      = 35;
constexpr PROPID kOffset        = 36;
constexpr PROPID kLinks         = 37;
constexpr PROPID kNumBlocks     = 38;
constexpr PROPID kNumVolumes    = 39;
constexpr PROPID kTimeType      = 40;
constexpr PROPID kBit64         = 41;
constexpr PROPID kBigEndian     = 42;
constexpr PROPID kCpu           = 43;
constexpr PROPID kPhySize       = 44;
constexpr PROPID kHeadersSize   = 45;
constexpr PROPID kChecksum      = 46;
constexpr PROPID kCharacts      = 47;
constexpr PROPID kVa            = 48;
constexpr PROPID kId            = 49;
constexpr PROPID kShortName     = 50;
constexpr PROPID kCreatorApp    = 51;
constexpr PROPID kSectorSize    = 52;
constexpr PROPID kPosixAttrib   = 53;
constexpr PROPID kSymLink       = 54;
constexpr PROPID kError         = 55;
constexpr PROPID kTotalSize     = 56;
constexpr PROPID kFreeSpace     = 57;
constexpr PROPID kClusterSize   = 58;
constexpr PROPID kVolumeName    = 59;
constexpr PROPID kLocalName     = 60;
constexpr PROPID kProvider      = 61;
constexpr PROPID kNtSecure      = 62;
constexpr PROPID kIsAltStream   = 63;
constexpr PROPID kIsAux         = 64;
constexpr PROPID kIsDeleted     = 65;
constexpr PROPID kIsTree        = 66;
constexpr PROPID kHardLink      = 90;
} // namespace PropID

namespace ExtractAskMode {
constexpr int32_t kExtract = 0;
constexpr int32_t kTest    = 1;
constexpr int32_t kSkip    = 2;
constexpr int32_t kReadExternal = 3;
} // namespace ExtractAskMode

namespace ExtractOpResult {
constexpr int32_t kOK                = 0;
constexpr int32_t kUnsupportedMethod = 1;
constexpr int32_t kDataError         = 2;
constexpr int32_t kCRCError          = 3;
constexpr int32_t kUnavailable       = 4;
constexpr int32_t kUnexpectedEnd     = 5;
constexpr int32_t kDataAfterEnd      = 6;
constexpr int32_t kIsNotArc          = 7;
constexpr int32_t kHeadersError      = 8;
constexpr int32_t kWrongPassword     = 9;
} // namespace ExtractOpResult

namespace UpdateOpResult {
constexpr int32_t kOK = 0;
} // namespace UpdateOpResult

// Standard 7-Zip IIDs (also resolved dynamically via dlsym as primary source)
constexpr GUID kIID_IUnknown                   = {0x00000000, 0x0000, 0x0000, {0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
constexpr GUID kIID_IProgress                  = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x00,0x00,0x05,0x00,0x00}};
constexpr GUID kIID_ISequentialInStream        = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x03,0x00,0x01,0x00,0x00}};
constexpr GUID kIID_ISequentialOutStream       = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x03,0x00,0x02,0x00,0x00}};
constexpr GUID kIID_IInStream                  = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x03,0x00,0x03,0x00,0x00}};
constexpr GUID kIID_IOutStream                 = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x03,0x00,0x04,0x00,0x00}};
constexpr GUID kIID_IStreamGetSize             = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x03,0x00,0x06,0x00,0x00}};
constexpr GUID kIID_ICryptoGetTextPassword     = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x05,0x00,0x10,0x00,0x00}};
constexpr GUID kIID_ICryptoGetTextPassword2    = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x05,0x00,0x11,0x00,0x00}};
constexpr GUID kIID_IArchiveOpenCallback       = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x10,0x00,0x00}};
constexpr GUID kIID_IArchiveExtractCallback    = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x20,0x00,0x00}};
constexpr GUID kIID_IArchiveOpenVolumeCallback = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x30,0x00,0x00}};
constexpr GUID kIID_IInArchiveGetStream        = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x40,0x00,0x00}};
constexpr GUID kIID_IInArchive                 = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x60,0x00,0x00}};
constexpr GUID kIID_IArchiveUpdateCallback     = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x80,0x00,0x00}};
constexpr GUID kIID_IArchiveUpdateCallback2    = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x82,0x00,0x00}};
constexpr GUID kIID_IOutArchive                = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0xA0,0x00,0x00}};
constexpr GUID kIID_ISetProperties             = {0x23170F69, 0x40C1, 0x278A, {0x00,0x00,0x00,0x06,0x00,0x03,0x00,0x00}};

// NOTE: Official Linux 7-Zip COM interfaces do NOT declare virtual destructors!
struct IUnknown {
    virtual HRESULT QueryInterface(const GUID& iid, void** outObject) = 0;
    virtual uint32_t AddRef() = 0;
    virtual uint32_t Release() = 0;
};

struct ISequentialInStream : IUnknown {
    virtual HRESULT Read(void* data, uint32_t size, uint32_t* processedSize) = 0;
};

struct IInStream : ISequentialInStream {
    virtual HRESULT Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) = 0;
};

struct ISequentialOutStream : IUnknown {
    virtual HRESULT Write(const void* data, uint32_t size, uint32_t* processedSize) = 0;
};

struct IOutStream : ISequentialOutStream {
    virtual HRESULT Seek(int64_t offset, uint32_t seekOrigin, uint64_t* newPosition) = 0;
    virtual HRESULT SetSize(uint64_t newSize) = 0;
};

struct IStreamGetSize : IUnknown {
    virtual HRESULT GetSize(uint64_t* size) = 0;
};

struct IProgress : IUnknown {
    virtual HRESULT SetTotal(uint64_t total) = 0;
    virtual HRESULT SetCompleted(const uint64_t* completeValue) = 0;
};

struct ICryptoGetTextPassword : IUnknown {
    virtual HRESULT CryptoGetTextPassword(BSTR* password) = 0;
};

struct ICryptoGetTextPassword2 : IUnknown {
    virtual HRESULT CryptoGetTextPassword2(int32_t* passwordIsDefined, BSTR* password) = 0;
};

struct ISetProperties : IUnknown {
    virtual HRESULT SetProperties(const OLECHAR* const* names, const PROPVARIANT* values, uint32_t numProps) = 0;
};

struct IArchiveOpenCallback : IUnknown {
    virtual HRESULT SetTotal(const uint64_t* files, const uint64_t* bytes) = 0;
    virtual HRESULT SetCompleted(const uint64_t* files, const uint64_t* bytes) = 0;
};

struct IArchiveOpenVolumeCallback : IUnknown {
    virtual HRESULT GetProperty(PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT GetStream(const OLECHAR* name, IInStream** inStream) = 0;
};

struct IArchiveExtractCallback : IProgress {
    virtual HRESULT GetStream(uint32_t index, ISequentialOutStream** outStream, int32_t askExtractMode) = 0;
    virtual HRESULT PrepareOperation(int32_t askExtractMode) = 0;
    virtual HRESULT SetOperationResult(int32_t opRes) = 0;
};

struct IArchiveUpdateCallback : IProgress {
    virtual HRESULT GetUpdateItemInfo(uint32_t index, int32_t* newData, int32_t* newProps, uint32_t* indexInArchive) = 0;
    virtual HRESULT GetProperty(uint32_t index, PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT GetStream(uint32_t index, ISequentialInStream** inStream) = 0;
    virtual HRESULT SetOperationResult(int32_t operationResult) = 0;
};

struct IArchiveUpdateCallback2 : IArchiveUpdateCallback {
    virtual HRESULT GetVolumeSize(uint32_t index, uint64_t* size) = 0;
    virtual HRESULT GetVolumeStream(uint32_t index, ISequentialOutStream** volumeStream) = 0;
};

struct IInArchiveGetStream : IUnknown {
    virtual HRESULT GetStream(uint32_t index, ISequentialInStream** stream) = 0;
};

struct IInArchive : IUnknown {
    virtual HRESULT Open(IInStream* stream, const uint64_t* maxCheckStartPosition, IArchiveOpenCallback* openCallback) = 0;
    virtual HRESULT Close() = 0;
    virtual HRESULT GetNumberOfItems(uint32_t* numItems) = 0;
    virtual HRESULT GetProperty(uint32_t index, PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT Extract(const uint32_t* indices, uint32_t numItems, int32_t testMode, IArchiveExtractCallback* extractCallback) = 0;
    virtual HRESULT GetArchiveProperty(PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT GetNumberOfProperties(uint32_t* numProps) = 0;
    virtual HRESULT GetPropertyInfo(uint32_t index, BSTR* name, PROPID* propID, VARTYPE* varType) = 0;
    virtual HRESULT GetNumberOfArchiveProperties(uint32_t* numProps) = 0;
    virtual HRESULT GetArchivePropertyInfo(uint32_t index, BSTR* name, PROPID* propID, VARTYPE* varType) = 0;
};

struct IOutArchive : IUnknown {
    virtual HRESULT UpdateItems(ISequentialOutStream* outStream, uint32_t numItems, IArchiveUpdateCallback* updateCallback) = 0;
    virtual HRESULT GetFileTimeType(uint32_t* type) = 0;
};

// Simple intrusive COM smart pointer
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T* p, bool addRef = false) : ptr_(p) {
        if (ptr_ && addRef) ptr_->AddRef();
    }
    ComPtr(const ComPtr& o) : ptr_(o.ptr_) {
        if (ptr_) ptr_->AddRef();
    }
    ComPtr(ComPtr&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
    ~ComPtr() { reset(); }

    ComPtr& operator=(const ComPtr& o) {
        if (this != &o) {
            if (o.ptr_) o.ptr_->AddRef();
            if (ptr_) ptr_->Release();
            ptr_ = o.ptr_;
        }
        return *this;
    }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) {
            if (ptr_) ptr_->Release();
            ptr_ = o.ptr_;
            o.ptr_ = nullptr;
        }
        return *this;
    }

    void reset(T* p = nullptr) {
        if (ptr_) ptr_->Release();
        ptr_ = p;
    }
    T* detach() {
        T* p = ptr_;
        ptr_ = nullptr;
        return p;
    }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** put() {
        reset();
        return &ptr_;
    }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

// Exported function signatures in 7z.so
using Func_CreateObject        = HRESULT (*)(const GUID* clsID, const GUID* iid, void** outObject);
using Func_GetNumberOfFormats  = HRESULT (*)(uint32_t* numFormats);
using Func_GetHandlerProperty2 = HRESULT (*)(uint32_t formatIndex, PROPID propID, PROPVARIANT* value);
using Func_IsArc               = uint32_t (*)(const uint8_t* p, size_t size);
using Func_GetIsArc            = HRESULT (*)(uint32_t formatIndex, Func_IsArc* isArc);
using Func_SysAllocString      = BSTR (*)(const OLECHAR* str);
using Func_SysAllocStringLen   = BSTR (*)(const OLECHAR* str, uint32_t len);
using Func_SysFreeString       = void (*)(BSTR bstr);
using Func_SysStringLen        = uint32_t (*)(BSTR bstr);
using Func_SysStringByteLen    = uint32_t (*)(BSTR bstr);
using Func_VariantClear        = HRESULT (*)(PROPVARIANT* pv);
using Func_VariantCopy         = HRESULT (*)(PROPVARIANT* dst, const PROPVARIANT* src);

} // namespace sz
