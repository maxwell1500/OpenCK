#include "audio/FuzXwmDecoder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#else
#include <dlfcn.h>
#endif

namespace openck {
namespace {

bool SetError(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

uint16_t LeU16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

uint32_t LeU32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct XwmaInfo {
    const uint8_t *fmtData = nullptr;
    size_t fmtSize = 0;
    const uint8_t *audioData = nullptr;
    size_t audioSize = 0;
    const uint8_t *dpdsData = nullptr;
    size_t dpdsSize = 0;
    uint16_t formatTag = 0;
    uint16_t channels = 0;
    uint32_t sampleRate = 0;
    uint32_t avgBytesPerSec = 0;
    uint16_t blockAlign = 0;
    uint16_t bitsPerSample = 0;
};

bool ParseXwmaContainer(const uint8_t *data, size_t size, XwmaInfo &info, std::string &error)
{
    info = XwmaInfo{};
    if (!IsXwmData(data, size))
        return SetError(&error, "not a RIFF/XWMA stream");

    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint8_t *tag = data + pos;
        const uint32_t chunkSize = LeU32(data + pos + 4);
        const size_t chunkData = pos + 8;
        if (chunkSize > size - chunkData)
            return SetError(&error, "truncated XWMA chunk");

        if (std::memcmp(tag, "fmt ", 4) == 0) {
            info.fmtData = data + chunkData;
            info.fmtSize = chunkSize;
        } else if (std::memcmp(tag, "data", 4) == 0) {
            info.audioData = data + chunkData;
            info.audioSize = chunkSize;
        } else if (std::memcmp(tag, "dpds", 4) == 0) {
            info.dpdsData = data + chunkData;
            info.dpdsSize = chunkSize;
        }

        const size_t paddedSize = static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        if (paddedSize > size - chunkData)
            break;
        pos = chunkData + paddedSize;
    }

    if (info.fmtData == nullptr || info.fmtSize < 16)
        return SetError(&error, "XWMA is missing a valid fmt chunk");
    if (info.audioData == nullptr || info.audioSize == 0)
        return SetError(&error, "XWMA has no audio data chunk");

    info.formatTag = LeU16(info.fmtData);
    info.channels = LeU16(info.fmtData + 2);
    info.sampleRate = LeU32(info.fmtData + 4);
    info.avgBytesPerSec = LeU32(info.fmtData + 8);
    info.blockAlign = LeU16(info.fmtData + 12);
    info.bitsPerSample = LeU16(info.fmtData + 14);

    if (info.formatTag != 0x0161u && info.formatTag != 0x0162u)
        return SetError(&error, "unsupported XWMA format tag " + std::to_string(info.formatTag) +
                                    " (expected 0x0161 WMAv2 or 0x0162 WMA Pro)");
    if (info.channels < 1 || info.channels > 8)
        return SetError(&error, "unsupported XWMA channel count " + std::to_string(info.channels));
    if (info.sampleRate < 8000 || info.sampleRate > 192000)
        return SetError(&error, "XWMA sample rate out of range: " + std::to_string(info.sampleRate));
    if (info.blockAlign == 0)
        return SetError(&error, "XWMA blockAlign is zero");

    return true;
}

#if defined(_WIN32)

// Inline GUID definitions avoid any static link dependency on mfuuid.lib / uuid.lib.
bool GuidEquals(const GUID &a, const GUID &b) { return std::memcmp(&a, &b, sizeof(GUID)) == 0; }

constexpr GUID kIidIUnknown = {
    0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
constexpr GUID kIidISequentialStream = {
    0x0C733A30, 0x2A1C, 0x11CE, {0xAD, 0xE5, 0x00, 0xAA, 0x00, 0x44, 0x77, 0x3D}};
constexpr GUID kIidIStream = {
    0x0000000C, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
constexpr GUID kIidIMFTransform = {
    0xBF94C121, 0x5B05, 0x4E6F, {0x80, 0x00, 0xBA, 0x59, 0x89, 0x61, 0x41, 0x4D}};
constexpr GUID kClsidCWMADecMediaObject = {
    0x2EEB4ADF, 0x4578, 0x4D10, {0xBC, 0xA7, 0xBB, 0x95, 0x5F, 0x56, 0x32, 0x0A}};

constexpr GUID kMfMtMajorType = {
    0x48EBA18E, 0xF8C9, 0x4687, {0xBF, 0x11, 0x0A, 0x74, 0xC9, 0xF9, 0x6A, 0x8F}};
constexpr GUID kMfMtSubtype = {
    0xF7E34C9A, 0x42E8, 0x4714, {0xB7, 0x4B, 0xCB, 0x29, 0xD7, 0x2C, 0x35, 0xE5}};
constexpr GUID kMfMtAudioNumChannels = {
    0x37E48BF5, 0x645E, 0x4C5B, {0x89, 0xDE, 0xAD, 0xA9, 0xE2, 0x9B, 0x69, 0x6A}};
constexpr GUID kMfMtAudioSamplesPerSecond = {
    0x5FAEEAE7, 0x0290, 0x4C31, {0x9E, 0x8A, 0xC5, 0x34, 0xF6, 0x8D, 0x9D, 0xBA}};
constexpr GUID kMfMtAudioAvgBytesPerSecond = {
    0x1AAB75C8, 0xCFEF, 0x451C, {0xAB, 0x95, 0xAC, 0x03, 0x4B, 0x8E, 0x17, 0x31}};
constexpr GUID kMfMtAudioBlockAlignment = {
    0x322DE230, 0x9EEB, 0x43BD, {0xAB, 0x7A, 0xFF, 0x41, 0x22, 0x51, 0x54, 0x1D}};
constexpr GUID kMfMtAudioBitsPerSample = {
    0xF2DEB57F, 0x40FA, 0x4764, {0xAA, 0x33, 0xED, 0x4F, 0x2D, 0x1F, 0xF6, 0x69}};
constexpr GUID kMfMtUserData = {
    0xB6BC765F, 0x4C3B, 0x40A4, {0xBD, 0x51, 0x25, 0x35, 0xB6, 0x6F, 0xE0, 0x9D}};

constexpr GUID kMfMediaTypeAudio = {
    0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kMfAudioFormatPcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kMfAudioFormatWmaV8 = {
    0x00000161, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kMfAudioFormatWmaV9 = {
    0x00000162, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

// Minimal RAII COM pointer (avoids WRL header dependency).
template <typename T>
class ComRef {
public:
    ComRef() = default;
    explicit ComRef(T *ptr) : mPtr(ptr) {}
    ~ComRef() { Reset(); }
    ComRef(const ComRef &) = delete;
    ComRef &operator=(const ComRef &) = delete;

    T *Get() const { return mPtr; }
    T **Put()
    {
        Reset();
        return &mPtr;
    }
    T *operator->() const { return mPtr; }
    explicit operator bool() const { return mPtr != nullptr; }

    void Reset(T *next = nullptr)
    {
        if (mPtr != nullptr)
            mPtr->Release();
        mPtr = next;
    }

private:
    T *mPtr = nullptr;
};

// Minimal zero-dependency read-only IStream over an in-memory buffer.
class MemoryReadStream final : public IStream {
public:
    MemoryReadStream(const uint8_t *data, size_t size, uint64_t initialPos = 0)
        : mRefCount(1), mData(data), mSize(static_cast<uint64_t>(size)), mPos(initialPos)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;
        *ppvObject = nullptr;
        if (GuidEquals(riid, kIidIUnknown) || GuidEquals(riid, kIidISequentialStream) ||
            GuidEquals(riid, kIidIStream)) {
            *ppvObject = static_cast<IStream *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&mRefCount));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG remaining = InterlockedDecrement(&mRefCount);
        if (remaining == 0)
            delete this;
        return static_cast<ULONG>(remaining);
    }

    HRESULT STDMETHODCALLTYPE Read(void *pv, ULONG cb, ULONG *pcbRead) override
    {
        if (pv == nullptr)
            return E_POINTER;
        if (pcbRead != nullptr)
            *pcbRead = 0;
        if (cb == 0)
            return S_OK;
        if (mPos >= mSize)
            return S_FALSE;
        const uint64_t remaining = mSize - mPos;
        const ULONG toRead = static_cast<ULONG>((std::min)(static_cast<uint64_t>(cb), remaining));
        std::memcpy(pv, mData + static_cast<size_t>(mPos), static_cast<size_t>(toRead));
        mPos += toRead;
        if (pcbRead != nullptr)
            *pcbRead = toRead;
        return toRead == cb ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *pcbWritten) override
    {
        if (pcbWritten != nullptr)
            *pcbWritten = 0;
        return STG_E_ACCESSDENIED;
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER dlibMove, DWORD dwOrigin,
                                   ULARGE_INTEGER *plibNewPosition) override
    {
        int64_t base = 0;
        switch (dwOrigin) {
        case STREAM_SEEK_SET:
            base = 0;
            break;
        case STREAM_SEEK_CUR:
            base = static_cast<int64_t>(mPos);
            break;
        case STREAM_SEEK_END:
            base = static_cast<int64_t>(mSize);
            break;
        default:
            return STG_E_INVALIDFUNCTION;
        }
        const int64_t delta = static_cast<int64_t>(dlibMove.QuadPart);
        if (delta < 0 && base < -delta)
            return STG_E_INVALIDFUNCTION;
        if (delta > 0 && base > (std::numeric_limits<int64_t>::max)() - delta)
            return STG_E_INVALIDFUNCTION;
        mPos = static_cast<uint64_t>(base + delta);
        if (plibNewPosition != nullptr)
            plibNewPosition->QuadPart = mPos;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream *pstm, ULARGE_INTEGER cb, ULARGE_INTEGER *pcbRead,
                                     ULARGE_INTEGER *pcbWritten) override
    {
        if (pstm == nullptr)
            return E_POINTER;
        const uint64_t remaining = mPos < mSize ? mSize - mPos : 0;
        const uint64_t toCopy = (std::min)(static_cast<uint64_t>(cb.QuadPart), remaining);
        uint64_t totalRead = 0;
        uint64_t totalWritten = 0;
        while (totalRead < toCopy) {
            const ULONG chunk =
                static_cast<ULONG>((std::min)(toCopy - totalRead, uint64_t(65536)));
            ULONG written = 0;
            const HRESULT hr = pstm->Write(mData + static_cast<size_t>(mPos), chunk, &written);
            totalRead += chunk;
            totalWritten += written;
            mPos += chunk;
            if (FAILED(hr)) {
                if (pcbRead != nullptr)
                    pcbRead->QuadPart = totalRead;
                if (pcbWritten != nullptr)
                    pcbWritten->QuadPart = totalWritten;
                return hr;
            }
        }
        if (pcbRead != nullptr)
            pcbRead->QuadPart = totalRead;
        if (pcbWritten != nullptr)
            pcbWritten->QuadPart = totalWritten;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG *pstatstg, DWORD) override
    {
        if (pstatstg == nullptr)
            return E_POINTER;
        std::memset(pstatstg, 0, sizeof(STATSTG));
        pstatstg->type = STGTY_STREAM;
        pstatstg->cbSize.QuadPart = mSize;
        pstatstg->grfMode = STGM_READ;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IStream **ppstm) override
    {
        if (ppstm == nullptr)
            return E_POINTER;
        *ppstm = new MemoryReadStream(mData, static_cast<size_t>(mSize), mPos);
        return S_OK;
    }

private:
    LONG mRefCount;
    const uint8_t *mData;
    uint64_t mSize;
    uint64_t mPos;
};

struct MfDynamicApi {
    HMODULE ole32 = nullptr;
    HMODULE mfplat = nullptr;
    HMODULE mfreadwrite = nullptr;

    HRESULT(WINAPI *coInitializeEx)(LPVOID, DWORD) = nullptr;
    void(WINAPI *coUninitialize)(void) = nullptr;
    HRESULT(WINAPI *coCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *) = nullptr;

    HRESULT(STDAPICALLTYPE *mfStartup)(ULONG, DWORD) = nullptr;
    HRESULT(STDAPICALLTYPE *mfShutdown)(void) = nullptr;
    HRESULT(STDAPICALLTYPE *mfCreateMediaType)(IMFMediaType **) = nullptr;
    HRESULT(STDAPICALLTYPE *mfCreateSample)(IMFSample **) = nullptr;
    HRESULT(STDAPICALLTYPE *mfCreateMemoryBuffer)(DWORD, IMFMediaBuffer **) = nullptr;
    HRESULT(STDAPICALLTYPE *mfCreateMFByteStreamOnStream)(IStream *, IMFByteStream **) = nullptr;
    HRESULT(STDAPICALLTYPE *mfCreateSourceReaderFromByteStream)(IMFByteStream *, IMFAttributes *,
                                                                IMFSourceReader **) = nullptr;

    bool Load(std::string &error)
    {
        Unload();
        ole32 = LoadLibraryA("ole32.dll");
        mfplat = LoadLibraryA("mfplat.dll");
        mfreadwrite = LoadLibraryA("mfreadwrite.dll");
        if (ole32 == nullptr || mfplat == nullptr || mfreadwrite == nullptr) {
            error = "Media Foundation DLLs unavailable (ole32.dll, mfplat.dll, mfreadwrite.dll)";
            Unload();
            return false;
        }
#define LOAD_PROC(mod, field, sym)                                                                 \
    field = reinterpret_cast<decltype(field)>(GetProcAddress(mod, sym));                           \
    if (field == nullptr) {                                                                        \
        error = std::string("Media Foundation missing export ") + sym;                             \
        Unload();                                                                                  \
        return false;                                                                              \
    }
        LOAD_PROC(ole32, coInitializeEx, "CoInitializeEx");
        LOAD_PROC(ole32, coUninitialize, "CoUninitialize");
        LOAD_PROC(ole32, coCreateInstance, "CoCreateInstance");
        LOAD_PROC(mfplat, mfStartup, "MFStartup");
        LOAD_PROC(mfplat, mfShutdown, "MFShutdown");
        LOAD_PROC(mfplat, mfCreateMediaType, "MFCreateMediaType");
        LOAD_PROC(mfplat, mfCreateSample, "MFCreateSample");
        LOAD_PROC(mfplat, mfCreateMemoryBuffer, "MFCreateMemoryBuffer");
        LOAD_PROC(mfplat, mfCreateMFByteStreamOnStream, "MFCreateMFByteStreamOnStream");
        LOAD_PROC(mfreadwrite, mfCreateSourceReaderFromByteStream,
                  "MFCreateSourceReaderFromByteStream");
#undef LOAD_PROC
        return true;
    }

    void Unload()
    {
        if (mfreadwrite != nullptr) {
            FreeLibrary(mfreadwrite);
            mfreadwrite = nullptr;
        }
        if (mfplat != nullptr) {
            FreeLibrary(mfplat);
            mfplat = nullptr;
        }
        if (ole32 != nullptr) {
            FreeLibrary(ole32);
            ole32 = nullptr;
        }
        coInitializeEx = nullptr;
        coUninitialize = nullptr;
        coCreateInstance = nullptr;
        mfStartup = nullptr;
        mfShutdown = nullptr;
        mfCreateMediaType = nullptr;
        mfCreateSample = nullptr;
        mfCreateMemoryBuffer = nullptr;
        mfCreateMFByteStreamOnStream = nullptr;
        mfCreateSourceReaderFromByteStream = nullptr;
    }

    ~MfDynamicApi() { Unload(); }
};

void AppendPcm16Bytes(const uint8_t *bytes, DWORD len, std::vector<int16_t> &outSamples)
{
    const size_t sampleCount = static_cast<size_t>(len) / sizeof(int16_t);
    if (sampleCount == 0)
        return;
    const size_t oldSize = outSamples.size();
    outSamples.resize(oldSize + sampleCount);
    std::memcpy(outSamples.data() + oldSize, bytes, sampleCount * sizeof(int16_t));
}

std::string HexHr(HRESULT hr)
{
    static const char kDigits[] = "0123456789abcdef";
    const uint32_t v = static_cast<uint32_t>(hr);
    std::string out = "0x00000000";
    for (int i = 0; i < 8; ++i)
        out[static_cast<size_t>(9 - i)] = kDigits[(v >> (i * 4)) & 0xFu];
    return out;
}

bool TryDecodeViaSourceReader(const MfDynamicApi &api, const uint8_t *data, size_t size,
                              PcmClip &out, std::string &error)
{
    ComRef<IStream> memStream(new MemoryReadStream(data, size));
    ComRef<IMFByteStream> byteStream;
    HRESULT hr = api.mfCreateMFByteStreamOnStream(memStream.Get(), byteStream.Put());
    if (FAILED(hr) || !byteStream) {
        error = "MFCreateMFByteStreamOnStream failed: " + HexHr(hr);
        return false;
    }

    ComRef<IMFSourceReader> reader;
    hr = api.mfCreateSourceReaderFromByteStream(byteStream.Get(), nullptr, reader.Put());
    if (FAILED(hr) || !reader) {
        error = "MFCreateSourceReaderFromByteStream failed: " + HexHr(hr);
        return false;
    }

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    hr = reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
    if (FAILED(hr)) {
        error = "SourceReader SetStreamSelection failed: " + HexHr(hr);
        return false;
    }

    ComRef<IMFMediaType> requestedType;
    hr = api.mfCreateMediaType(requestedType.Put());
    if (SUCCEEDED(hr))
        hr = requestedType->SetGUID(kMfMtMajorType, kMfMediaTypeAudio);
    if (SUCCEEDED(hr))
        hr = requestedType->SetGUID(kMfMtSubtype, kMfAudioFormatPcm);
    if (SUCCEEDED(hr))
        hr = requestedType->SetUINT32(kMfMtAudioBitsPerSample, 16);
    if (SUCCEEDED(hr))
        hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                         nullptr, requestedType.Get());
    if (FAILED(hr)) {
        error = "SourceReader SetCurrentMediaType(PCM16) failed: " + HexHr(hr);
        return false;
    }

    ComRef<IMFMediaType> actualType;
    hr = reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                     actualType.Put());
    if (FAILED(hr) || !actualType) {
        error = "SourceReader GetCurrentMediaType failed: " + HexHr(hr);
        return false;
    }

    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    UINT32 bits = 0;
    actualType->GetUINT32(kMfMtAudioSamplesPerSecond, &sampleRate);
    actualType->GetUINT32(kMfMtAudioNumChannels, &channels);
    actualType->GetUINT32(kMfMtAudioBitsPerSample, &bits);
    if (sampleRate == 0 || channels == 0 || bits != 16) {
        error = "SourceReader returned unsupported PCM format";
        return false;
    }

    std::vector<int16_t> samples;
    for (;;) {
        DWORD flags = 0;
        ComRef<IMFSample> sample;
        hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr,
                                &flags, nullptr, sample.Put());
        if (FAILED(hr)) {
            error = "SourceReader ReadSample failed: " + HexHr(hr);
            return false;
        }
        if ((flags & MF_SOURCE_READERF_ERROR) != 0) {
            error = "SourceReader reported stream error";
            return false;
        }
        if (sample) {
            ComRef<IMFMediaBuffer> buffer;
            hr = sample->ConvertToContiguousBuffer(buffer.Put());
            if (SUCCEEDED(hr) && buffer) {
                BYTE *raw = nullptr;
                DWORD rawLen = 0;
                if (SUCCEEDED(buffer->Lock(&raw, nullptr, &rawLen)) && raw != nullptr) {
                    AppendPcm16Bytes(raw, rawLen, samples);
                    buffer->Unlock();
                }
            }
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            break;
    }

    if (samples.empty()) {
        error = "SourceReader produced no PCM samples";
        return false;
    }

    out.sampleRate = static_cast<int>(sampleRate);
    out.channels = static_cast<int>(channels);
    out.samples = std::move(samples);
    return true;
}

bool SelectPcm16OutputType(const MfDynamicApi &api, IMFTransform *decoder, const XwmaInfo &info,
                           UINT32 &outRate, UINT32 &outChannels, std::string &error)
{
    ComRef<IMFMediaType> chosen;
    for (DWORD idx = 0; idx < 64; ++idx) {
        ComRef<IMFMediaType> candidate;
        const HRESULT hr = decoder->GetOutputAvailableType(0, idx, candidate.Put());
        if (FAILED(hr))
            break;
        GUID subtype{};
        UINT32 bits = 0;
        if (SUCCEEDED(candidate->GetGUID(kMfMtSubtype, &subtype)) &&
            GuidEquals(subtype, kMfAudioFormatPcm) &&
            SUCCEEDED(candidate->GetUINT32(kMfMtAudioBitsPerSample, &bits)) && bits == 16) {
            chosen.Reset(candidate.Get());
            chosen->AddRef();
            break;
        }
    }
    if (!chosen) {
        HRESULT hr = api.mfCreateMediaType(chosen.Put());
        if (SUCCEEDED(hr))
            hr = chosen->SetGUID(kMfMtMajorType, kMfMediaTypeAudio);
        if (SUCCEEDED(hr))
            hr = chosen->SetGUID(kMfMtSubtype, kMfAudioFormatPcm);
        if (SUCCEEDED(hr))
            hr = chosen->SetUINT32(kMfMtAudioBitsPerSample, 16);
        if (SUCCEEDED(hr))
            hr = chosen->SetUINT32(kMfMtAudioNumChannels, info.channels);
        if (SUCCEEDED(hr))
            hr = chosen->SetUINT32(kMfMtAudioSamplesPerSecond, info.sampleRate);
        if (FAILED(hr)) {
            error = "MFT failed to build PCM16 output type: " + HexHr(hr);
            return false;
        }
    }

    const HRESULT hr = decoder->SetOutputType(0, chosen.Get(), 0);
    if (FAILED(hr)) {
        error = "MFT SetOutputType(PCM16) failed: " + HexHr(hr);
        return false;
    }

    outRate = info.sampleRate;
    outChannels = info.channels;
    chosen->GetUINT32(kMfMtAudioSamplesPerSecond, &outRate);
    chosen->GetUINT32(kMfMtAudioNumChannels, &outChannels);
    if (outRate == 0)
        outRate = info.sampleRate;
    if (outChannels == 0)
        outChannels = info.channels;
    return true;
}

bool TryDecodeViaWmaMft(const MfDynamicApi &api, const XwmaInfo &info, PcmClip &out,
                        std::string &error)
{
    ComRef<IMFTransform> decoder;
    HRESULT hr = api.coCreateInstance(kClsidCWMADecMediaObject, nullptr, CLSCTX_INPROC_SERVER,
                                      kIidIMFTransform, reinterpret_cast<void **>(decoder.Put()));
    if (FAILED(hr) || !decoder) {
        error = "CoCreateInstance(CWMADecMediaObject) failed: " + HexHr(hr);
        return false;
    }

    const GUID &wmaSubtype =
        (info.formatTag == 0x0162u) ? kMfAudioFormatWmaV9 : kMfAudioFormatWmaV8;

    // Build candidate MF_MT_USER_DATA blobs:
    // 1) Embedded extra bytes after WAVEFORMATEX if present in fmt chunk.
    // 2) Standard 6-byte WMAv2 private data synthesized for headerless xWMA.
    // 3) 10-byte WMAv2 private data (extra zeroed super-block align field).
    // 4) Full WAVEFORMATEX + 6-byte private data (legacy DMO fallback).
    std::vector<std::vector<uint8_t>> userDataCandidates;
    if (info.fmtSize > 18) {
        const uint16_t cbSize = LeU16(info.fmtData + 16);
        if (cbSize > 0 && static_cast<size_t>(18) + cbSize <= info.fmtSize) {
            userDataCandidates.emplace_back(info.fmtData + 18, info.fmtData + 18 + cbSize);
        }
    }
    static const uint8_t kWmaV2Blob6[6] = {0x00, 0x00, 0x00, 0x00, 0x1F, 0x00};
    static const uint8_t kWmaV2Blob10[10] = {0x00, 0x00, 0x00, 0x00, 0x1F,
                                             0x00, 0x00, 0x00, 0x00, 0x00};
    userDataCandidates.emplace_back(kWmaV2Blob6, kWmaV2Blob6 + sizeof(kWmaV2Blob6));
    userDataCandidates.emplace_back(kWmaV2Blob10, kWmaV2Blob10 + sizeof(kWmaV2Blob10));
    {
        std::vector<uint8_t> wfxBlob(info.fmtData, info.fmtData + info.fmtSize);
        if (wfxBlob.size() < 18)
            wfxBlob.resize(18, 0);
        wfxBlob[16] = static_cast<uint8_t>(sizeof(kWmaV2Blob6));
        wfxBlob[17] = 0;
        wfxBlob.insert(wfxBlob.end(), kWmaV2Blob6, kWmaV2Blob6 + sizeof(kWmaV2Blob6));
        userDataCandidates.push_back(std::move(wfxBlob));
    }

    bool inputAccepted = false;
    HRESULT lastInputHr = E_FAIL;
    for (const std::vector<uint8_t> &userData : userDataCandidates) {
        ComRef<IMFMediaType> inputType;
        hr = api.mfCreateMediaType(inputType.Put());
        if (SUCCEEDED(hr))
            hr = inputType->SetGUID(kMfMtMajorType, kMfMediaTypeAudio);
        if (SUCCEEDED(hr))
            hr = inputType->SetGUID(kMfMtSubtype, wmaSubtype);
        if (SUCCEEDED(hr))
            hr = inputType->SetUINT32(kMfMtAudioNumChannels, info.channels);
        if (SUCCEEDED(hr))
            hr = inputType->SetUINT32(kMfMtAudioSamplesPerSecond, info.sampleRate);
        if (SUCCEEDED(hr))
            hr = inputType->SetUINT32(kMfMtAudioBitsPerSample, 16);
        if (SUCCEEDED(hr))
            hr = inputType->SetUINT32(kMfMtAudioBlockAlignment, info.blockAlign);
        if (SUCCEEDED(hr) && info.avgBytesPerSec > 0)
            hr = inputType->SetUINT32(kMfMtAudioAvgBytesPerSecond, info.avgBytesPerSec);
        if (SUCCEEDED(hr) && !userData.empty())
            hr = inputType->SetBlob(kMfMtUserData, userData.data(),
                                    static_cast<UINT32>(userData.size()));
        if (SUCCEEDED(hr))
            hr = decoder->SetInputType(0, inputType.Get(), 0);
        if (SUCCEEDED(hr)) {
            inputAccepted = true;
            break;
        }
        lastInputHr = hr;
    }
    if (!inputAccepted) {
        error = "MFT SetInputType(WMA) failed: " + HexHr(lastInputHr);
        return false;
    }

    UINT32 outRate = info.sampleRate;
    UINT32 outChannels = info.channels;
    if (!SelectPcm16OutputType(api, decoder.Get(), info, outRate, outChannels, error))
        return false;

    MFT_OUTPUT_STREAM_INFO outInfo{};
    decoder->GetOutputStreamInfo(0, &outInfo);

    std::vector<int16_t> samples;
    const size_t dpdsCount = info.dpdsSize / 4u;

    auto pullOutput = [&]() -> bool {
        for (int iter = 0; iter < 200000; ++iter) {
            const bool mftProvides =
                (outInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
            ComRef<IMFSample> outSample;
            if (!mftProvides) {
                if (FAILED(api.mfCreateSample(outSample.Put())))
                    return false;
                const DWORD allocSize =
                    outInfo.cbSize > 0 ? outInfo.cbSize : static_cast<DWORD>(65536);
                ComRef<IMFMediaBuffer> outBuffer;
                if (FAILED(api.mfCreateMemoryBuffer(allocSize, outBuffer.Put())))
                    return false;
                if (FAILED(outSample->AddBuffer(outBuffer.Get())))
                    return false;
            }

            MFT_OUTPUT_DATA_BUFFER outputData{};
            outputData.dwStreamID = 0;
            outputData.pSample = mftProvides ? nullptr : outSample.Get();
            DWORD status = 0;
            const HRESULT outHr = decoder->ProcessOutput(0, 1, &outputData, &status);
            if (outputData.pEvents != nullptr)
                outputData.pEvents->Release();
            if (mftProvides && outputData.pSample != nullptr)
                outSample.Reset(outputData.pSample);

            if (outHr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                return true;
            if (outHr == MF_E_TRANSFORM_STREAM_CHANGE) {
                std::string dummyErr;
                if (!SelectPcm16OutputType(api, decoder.Get(), info, outRate, outChannels,
                                           dummyErr))
                    return false;
                decoder->GetOutputStreamInfo(0, &outInfo);
                continue;
            }
            if (FAILED(outHr)) {
                error = "MFT ProcessOutput failed: " + HexHr(outHr);
                return false;
            }

            if (outSample) {
                ComRef<IMFMediaBuffer> gotBuffer;
                if (SUCCEEDED(outSample->ConvertToContiguousBuffer(gotBuffer.Put())) && gotBuffer) {
                    BYTE *raw = nullptr;
                    DWORD rawLen = 0;
                    if (SUCCEEDED(gotBuffer->Lock(&raw, nullptr, &rawLen)) && raw != nullptr) {
                        AppendPcm16Bytes(raw, rawLen, samples);
                        gotBuffer->Unlock();
                    }
                }
            }
        }
        return true;
    };

    decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    const size_t packetSize = static_cast<size_t>(info.blockAlign);
    LONGLONG sampleTime100ns = 0;
    size_t packetIndex = 0;
    size_t offset = 0;
    uint32_t prevCumulativeBytes = 0;
    const double bytesPerSecPcm =
        static_cast<double>(info.sampleRate) * static_cast<double>(info.channels) * 2.0;

    while (offset < info.audioSize) {
        const size_t chunk = (std::min)(packetSize, info.audioSize - offset);
        ComRef<IMFSample> inSample;
        ComRef<IMFMediaBuffer> inBuffer;
        hr = api.mfCreateSample(inSample.Put());
        if (SUCCEEDED(hr))
            hr = api.mfCreateMemoryBuffer(static_cast<DWORD>(chunk), inBuffer.Put());
        if (SUCCEEDED(hr))
            hr = inSample->AddBuffer(inBuffer.Get());
        if (SUCCEEDED(hr)) {
            BYTE *dst = nullptr;
            hr = inBuffer->Lock(&dst, nullptr, nullptr);
            if (SUCCEEDED(hr) && dst != nullptr) {
                std::memcpy(dst, info.audioData + offset, chunk);
                inBuffer->Unlock();
                hr = inBuffer->SetCurrentLength(static_cast<DWORD>(chunk));
            }
        }
        if (FAILED(hr)) {
            error = "MFT failed to build input sample: " + HexHr(hr);
            return false;
        }

        LONGLONG duration100ns = 0;
        if (packetIndex < dpdsCount && bytesPerSecPcm > 0.0) {
            const uint32_t cumulative = LeU32(info.dpdsData + packetIndex * 4u);
            const uint32_t deltaBytes =
                cumulative > prevCumulativeBytes ? (cumulative - prevCumulativeBytes) : 0u;
            prevCumulativeBytes = cumulative;
            duration100ns = static_cast<LONGLONG>(
                (static_cast<double>(deltaBytes) / bytesPerSecPcm) * 10000000.0);
        } else if (info.avgBytesPerSec > 0) {
            duration100ns = static_cast<LONGLONG>(
                (static_cast<double>(chunk) / static_cast<double>(info.avgBytesPerSec)) *
                10000000.0);
        }
        inSample->SetSampleTime(sampleTime100ns);
        if (duration100ns > 0)
            inSample->SetSampleDuration(duration100ns);

        hr = decoder->ProcessInput(0, inSample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING) {
            if (!pullOutput())
                return false;
            continue;
        }
        if (FAILED(hr)) {
            error = "MFT ProcessInput failed: " + HexHr(hr);
            return false;
        }

        sampleTime100ns += duration100ns;
        offset += chunk;
        ++packetIndex;
        if (!pullOutput())
            return false;
    }

    decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    if (!pullOutput())
        return false;

    if (samples.empty()) {
        error = "MFT decoder produced no PCM samples";
        return false;
    }

    out.sampleRate = static_cast<int>(outRate);
    out.channels = static_cast<int>(outChannels);
    out.samples = std::move(samples);
    return true;
}

#else

// Runtime-loaded FFmpeg (libavcodec + libavutil) backend for non-Windows platforms.
// Zero bundled binaries and zero static LGPL/GPL linkage.
struct FfmpegDynamicApi {
    void *avcodecSo = nullptr;
    void *avutilSo = nullptr;

    // libavcodec entry points
    const void *(*findDecoderByName)(const char *name) = nullptr;
    void *(*allocContext3)(const void *codec) = nullptr;
    void (*freeContext)(void **avctx) = nullptr;
    int (*open2)(void *avctx, const void *codec, void **options) = nullptr;
    void *(*parametersAlloc)(void) = nullptr;
    void (*parametersFree)(void **par) = nullptr;
    int (*parametersToContext)(void *avctx, const void *par) = nullptr;
    void *(*packetAlloc)(void) = nullptr;
    void (*packetFree)(void **pkt) = nullptr;
    int (*newPacket)(void *pkt, int size) = nullptr;
    void (*packetUnref)(void *pkt) = nullptr;
    int (*sendPacket)(void *avctx, const void *pkt) = nullptr;
    int (*receiveFrame)(void *avctx, void *frame) = nullptr;

    // libavutil entry points
    void *(*avMallocz)(size_t size) = nullptr;
    void (*avFree)(void *ptr) = nullptr;
    void *(*frameAlloc)(void) = nullptr;
    void (*frameFree)(void **frame) = nullptr;
    void (*frameUnref)(void *frame) = nullptr;
    int (*optSetInt)(void *obj, const char *name, int64_t val, int searchFlags) = nullptr;
    int (*optSet)(void *obj, const char *name, const char *val, int searchFlags) = nullptr;
    int (*sampleFmtIsPlanar)(int fmt) = nullptr;
    int (*getBytesPerSample)(int fmt) = nullptr;

    void Unload()
    {
        if (avcodecSo != nullptr) {
            dlclose(avcodecSo);
            avcodecSo = nullptr;
        }
        if (avutilSo != nullptr) {
            dlclose(avutilSo);
            avutilSo = nullptr;
        }
    }

    ~FfmpegDynamicApi() { Unload(); }

    bool Load(std::string &error)
    {
        static const char *const kUtilNames[] = {
#if defined(__APPLE__)
            "libavutil.59.dylib", "libavutil.58.dylib", "libavutil.57.dylib",
            "libavutil.56.dylib", "libavutil.dylib",
            "/opt/homebrew/lib/libavutil.dylib", "/usr/local/lib/libavutil.dylib",
#else
            "libavutil.so.59", "libavutil.so.58", "libavutil.so.57",
            "libavutil.so.56", "libavutil.so",
#endif
        };
        static const char *const kCodecNames[] = {
#if defined(__APPLE__)
            "libavcodec.61.dylib", "libavcodec.60.dylib", "libavcodec.59.dylib",
            "libavcodec.58.dylib", "libavcodec.dylib",
            "/opt/homebrew/lib/libavcodec.dylib", "/usr/local/lib/libavcodec.dylib",
#else
            "libavcodec.so.61", "libavcodec.so.60", "libavcodec.so.59",
            "libavcodec.so.58", "libavcodec.so",
#endif
        };
        for (const char *name : kUtilNames) {
            avutilSo = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
            if (avutilSo != nullptr)
                break;
        }
        for (const char *name : kCodecNames) {
            avcodecSo = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
            if (avcodecSo != nullptr)
                break;
        }
        if (avutilSo == nullptr || avcodecSo == nullptr) {
            Unload();
            return SetError(&error, "system libavcodec/libavutil shared libraries unavailable via dlopen");
        }
        auto sym = [](void *lib, const char *name, auto &fn) -> bool {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        const bool ok =
            sym(avcodecSo, "avcodec_find_decoder_by_name", findDecoderByName) &&
            sym(avcodecSo, "avcodec_alloc_context3", allocContext3) &&
            sym(avcodecSo, "avcodec_free_context", freeContext) &&
            sym(avcodecSo, "avcodec_open2", open2) &&
            sym(avcodecSo, "avcodec_parameters_alloc", parametersAlloc) &&
            sym(avcodecSo, "avcodec_parameters_free", parametersFree) &&
            sym(avcodecSo, "avcodec_parameters_to_context", parametersToContext) &&
            sym(avcodecSo, "av_packet_alloc", packetAlloc) &&
            sym(avcodecSo, "av_packet_free", packetFree) &&
            sym(avcodecSo, "av_new_packet", newPacket) &&
            sym(avcodecSo, "av_packet_unref", packetUnref) &&
            sym(avcodecSo, "avcodec_send_packet", sendPacket) &&
            sym(avcodecSo, "avcodec_receive_frame", receiveFrame) &&
            sym(avutilSo, "av_mallocz", avMallocz) &&
            sym(avutilSo, "av_free", avFree) &&
            sym(avutilSo, "av_frame_alloc", frameAlloc) &&
            sym(avutilSo, "av_frame_free", frameFree) &&
            sym(avutilSo, "av_frame_unref", frameUnref) &&
            sym(avutilSo, "av_opt_set_int", optSetInt) &&
            sym(avutilSo, "av_opt_set", optSet) &&
            sym(avutilSo, "av_sample_fmt_is_planar", sampleFmtIsPlanar) &&
            sym(avutilSo, "av_get_bytes_per_sample", getBytesPerSample);
        if (!ok) {
            Unload();
            return SetError(&error, "system libavcodec/libavutil is missing required symbols");
        }
        return true;
    }
};

int16_t ClampPcm16Float(float v)
{
    if (v <= -1.0f) return -32768;
    if (v >= 1.0f) return 32767;
    return static_cast<int16_t>(v * 32767.0f);
}

bool AppendDecodedFfmpegFrame(const FfmpegDynamicApi &api, const void *frame, int channels,
                              std::vector<int16_t> &outSamples)
{
    // Stable LP64 AVFrame prefix across FFmpeg 4.x..7.x:
    // +0 uint8_t* data[8] (64B), +64 int linesize[8] (32B), +96 uint8_t** extended_data (8B),
    // +104 int width (4B), +108 int height (4B), +112 int nb_samples (4B), +116 int format (4B).
    const auto *base = static_cast<const uint8_t *>(frame);
    const int nbSamples = *reinterpret_cast<const int *>(base + 112);
    const int sampleFmt = *reinterpret_cast<const int *>(base + 116);
    if (nbSamples <= 0 || sampleFmt < 0)
        return true;

    uint8_t *const *extData = *reinterpret_cast<uint8_t *const *const *>(base + 96);
    uint8_t *const *dataPtrs = extData != nullptr ? extData : reinterpret_cast<uint8_t *const *>(base);
    if (dataPtrs == nullptr || dataPtrs[0] == nullptr)
        return false;

    const int planar = api.sampleFmtIsPlanar(sampleFmt);
    const size_t baseOut = outSamples.size();
    outSamples.resize(baseOut + static_cast<size_t>(nbSamples) * static_cast<size_t>(channels));

    // AVSampleFormat enum values: U8=0, S16=1, S32=2, FLT=3, DBL=4, U8P=5, S16P=6, S32P=7, FLTP=8, DBLP=9.
    auto readAsS16 = [&](const uint8_t *ptr, int idx) -> int16_t {
        switch (sampleFmt) {
        case 0: case 5: return static_cast<int16_t>((static_cast<int>(ptr[idx]) - 128) << 8);
        case 1: case 6: return reinterpret_cast<const int16_t *>(ptr)[idx];
        case 2: case 7: return static_cast<int16_t>(reinterpret_cast<const int32_t *>(ptr)[idx] >> 16);
        case 3: case 8: return ClampPcm16Float(reinterpret_cast<const float *>(ptr)[idx]);
        case 4: case 9: return ClampPcm16Float(static_cast<float>(reinterpret_cast<const double *>(ptr)[idx]));
        default: return 0;
        }
    };
    (void)api.getBytesPerSample;
    for (int s = 0; s < nbSamples; ++s) {
        for (int ch = 0; ch < channels; ++ch) {
            if (planar) {
                const uint8_t *plane = dataPtrs[ch];
                outSamples[baseOut + static_cast<size_t>(s) * static_cast<size_t>(channels) +
                           static_cast<size_t>(ch)] = plane != nullptr ? readAsS16(plane, s) : 0;
            } else {
                const int idx = s * channels + ch;
                outSamples[baseOut + static_cast<size_t>(s) * static_cast<size_t>(channels) +
                           static_cast<size_t>(ch)] = readAsS16(dataPtrs[0], idx);
            }
        }
    }
    return true;
}

bool TryDecodeViaFfmpeg(const FfmpegDynamicApi &api, const XwmaInfo &info, PcmClip &out, std::string &error)
{
    const char *codecName = (info.formatTag == 0x0162u) ? "wmapro" : "wmav2";
    const void *codec = api.findDecoderByName(codecName);
    if (codec == nullptr)
        return SetError(&error, std::string("FFmpeg decoder '") + codecName + "' not found in libavcodec");

    // Self-check LP64 AVCodec prefix: +16 AVMediaType (AUDIO==1), +20 AVCodecID.
    const auto *codecBytes = static_cast<const uint8_t *>(codec);
    if (*reinterpret_cast<const int *>(codecBytes + 16) != 1)
        return SetError(&error, "libavcodec AVCodec header ABI mismatch");
    const int codecId = *reinterpret_cast<const int *>(codecBytes + 20);

    void *ctx = api.allocContext3(codec);
    void *par = api.parametersAlloc();
    void *pkt = api.packetAlloc();
    void *frame = api.frameAlloc();
    struct Guard {
        const FfmpegDynamicApi &api;
        void *ctx;
        void *par;
        void *pkt;
        void *frame;
        ~Guard()
        {
            if (frame != nullptr) api.frameFree(&frame);
            if (pkt != nullptr) api.packetFree(&pkt);
            if (par != nullptr) api.parametersFree(&par);
            if (ctx != nullptr) api.freeContext(&ctx);
        }
    } guard{api, ctx, par, pkt, frame};

    if (ctx == nullptr || par == nullptr || pkt == nullptr || frame == nullptr)
        return SetError(&error, "FFmpeg allocation failed");

    // Extract candidate WMA extradata blob for headerless RIFF/XWMA or fmt-embedded payload.
    std::vector<uint8_t> extradata;
    if (info.fmtSize > 18) {
        const uint16_t cbSize = LeU16(info.fmtData + 16);
        if (cbSize > 0 && static_cast<size_t>(18) + cbSize <= info.fmtSize)
            extradata.assign(info.fmtData + 18, info.fmtData + 18 + cbSize);
    }
    if (extradata.empty()) {
        if (info.formatTag == 0x0162u) {
            static const uint8_t kWmaProBlob18[18] = {0x10, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00, 0x00, 0xe0, 0x00, 0x00, 0x00};
            extradata.assign(kWmaProBlob18, kWmaProBlob18 + sizeof(kWmaProBlob18));
        } else {
            static const uint8_t kWmaV2Blob6[6] = {0x00, 0x00, 0x00, 0x00, 0x1F, 0x00};
            extradata.assign(kWmaV2Blob6, kWmaV2Blob6 + sizeof(kWmaV2Blob6));
        }
    }

    // Transfer extradata cleanly via AVCodecParameters top 28 bytes (unchanged FFmpeg 4..7):
    // +0 codec_type, +4 codec_id, +8 codec_tag, +16 uint8_t* extradata, +24 int extradata_size.
    auto *parBytes = static_cast<uint8_t *>(par);
    uint8_t *extraMem = static_cast<uint8_t *>(api.avMallocz(extradata.size() + 64u));
    if (extraMem == nullptr)
        return SetError(&error, "av_mallocz(extradata) failed");
    std::memcpy(extraMem, extradata.data(), extradata.size());
    *reinterpret_cast<int *>(parBytes + 0) = 1; // AVMEDIA_TYPE_AUDIO
    *reinterpret_cast<int *>(parBytes + 4) = codecId;
    *reinterpret_cast<uint8_t **>(parBytes + 16) = extraMem;
    *reinterpret_cast<int *>(parBytes + 24) = static_cast<int>(extradata.size());
    api.parametersToContext(ctx, par);

    // Configure stream properties cleanly by option name (works across FFmpeg 4..7).
    api.optSetInt(ctx, "ar", static_cast<int64_t>(info.sampleRate), 0);
    api.optSetInt(ctx, "b", static_cast<int64_t>(info.avgBytesPerSec) * 8, 0);
    api.optSetInt(ctx, "block_align", static_cast<int64_t>(info.blockAlign), 0);
    api.optSetInt(ctx, "bits_per_coded_sample",
                  static_cast<int64_t>(info.bitsPerSample != 0 ? info.bitsPerSample : 16), 0);
    api.optSetInt(ctx, "ac", static_cast<int64_t>(info.channels), 0);
    const char *chLayout = info.channels == 1 ? "mono"
                           : info.channels == 2 ? "stereo"
                           : info.channels == 6 ? "5.1"
                                                : "stereo";
    api.optSet(ctx, "ch_layout", chLayout, 0);

    if (api.open2(ctx, codec, nullptr) < 0)
        return SetError(&error, std::string("avcodec_open2(") + codecName + ") failed");

    std::vector<int16_t> samples;
    auto drainFrames = [&]() -> bool {
        for (;;) {
            const int rc = api.receiveFrame(ctx, frame);
            if (rc == 0) {
                const bool ok = AppendDecodedFfmpegFrame(api, frame, info.channels, samples);
                api.frameUnref(frame);
                if (!ok) {
                    error = "invalid decoded AVFrame payload";
                    return false;
                }
            } else {
                break; // EAGAIN or EOF
            }
        }
        return true;
    };

    const size_t stride = info.blockAlign;
    for (size_t off = 0; off < info.audioSize;) {
        const size_t chunk = std::min(stride, info.audioSize - off);
        if (api.newPacket(pkt, static_cast<int>(chunk)) < 0)
            return SetError(&error, "av_new_packet failed");
        // Stable LP64 AVPacket prefix: +0 buf, +8 pts, +16 dts, +24 uint8_t* data, +32 int size.
        auto *pktBytes = static_cast<uint8_t *>(pkt);
        uint8_t *pktData = *reinterpret_cast<uint8_t **>(pktBytes + 24);
        std::memcpy(pktData, info.audioData + off, chunk);
        const int sendRc = api.sendPacket(ctx, pkt);
        api.packetUnref(pkt);
        if (sendRc < 0 && sendRc != -11 /* EAGAIN */)
            return SetError(&error, "avcodec_send_packet failed");
        if (!drainFrames())
            return false;
        off += chunk;
    }
    api.sendPacket(ctx, nullptr);
    if (!drainFrames())
        return false;
    if (samples.empty())
        return SetError(&error, "FFmpeg decoder produced no PCM samples");

    out.sampleRate = static_cast<int>(info.sampleRate);
    out.channels = static_cast<int>(info.channels);
    out.samples = std::move(samples);
    return true;
}

#endif // _WIN32

} // namespace

bool IsFuzData(const uint8_t *data, size_t size)
{
    return data != nullptr && size >= 4 && std::memcmp(data, "FUZE", 4) == 0;
}

bool IsXwmData(const uint8_t *data, size_t size)
{
    return data != nullptr && size >= 12 && std::memcmp(data, "RIFF", 4) == 0 &&
           std::memcmp(data + 8, "XWMA", 4) == 0;
}

bool ExtractFuzPayload(const uint8_t *data, size_t size, std::vector<uint8_t> &outXwmBytes,
                       std::vector<uint8_t> &outLipBytes, std::string &error)
{
    outXwmBytes.clear();
    outLipBytes.clear();
    error.clear();

    if (data == nullptr || size < 12)
        return SetError(&error, "FUZE data is null or truncated (expected at least 12 bytes)");
    if (std::memcmp(data, "FUZE", 4) != 0)
        return SetError(&error, "not a FUZE container (missing FUZE magic)");

    const uint32_t version = LeU32(data + 4);
    if (version != 1u)
        return SetError(&error, "unsupported FUZE version " + std::to_string(version) +
                                    " (expected 1)");

    const uint32_t lipSize = LeU32(data + 8);
    constexpr size_t kHeaderSize = 12u;
    if (static_cast<size_t>(lipSize) > size - kHeaderSize)
        return SetError(&error, "FUZE lip data exceeds container size");

    const size_t audioOffset = kHeaderSize + static_cast<size_t>(lipSize);
    if (audioOffset >= size)
        return SetError(&error, "FUZE container has no audio payload after lip data");

    if (lipSize > 0)
        outLipBytes.assign(data + kHeaderSize, data + audioOffset);
    outXwmBytes.assign(data + audioOffset, data + size);
    return true;
}

bool DecodeXwm(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();

    XwmaInfo info{};
    if (!ParseXwmaContainer(data, size, info, error))
        return false;

#if defined(_WIN32)
    MfDynamicApi api;
    if (!api.Load(error))
        return false;

    const HRESULT coHr = api.coInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needCoUninit = (coHr == S_OK || coHr == S_FALSE);
    if (!needCoUninit && coHr != RPC_E_CHANGED_MODE) {
        return SetError(&error, "CoInitializeEx failed: " + HexHr(coHr));
    }

    struct CoUninitGuard {
        void(WINAPI *fn)(void);
        bool active;
        ~CoUninitGuard()
        {
            if (active && fn != nullptr)
                fn();
        }
    } coGuard{api.coUninitialize, needCoUninit};

    const HRESULT mfHr = api.mfStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(mfHr))
        return SetError(&error, "MFStartup failed: " + HexHr(mfHr));

    struct MfShutdownGuard {
        HRESULT(STDAPICALLTYPE *fn)(void);
        ~MfShutdownGuard()
        {
            if (fn != nullptr)
                fn();
        }
    } mfGuard{api.mfShutdown};

    std::string srError;
    if (TryDecodeViaSourceReader(api, data, size, out, srError))
        return true;

    std::string mftError;
    if (TryDecodeViaWmaMft(api, info, out, mftError))
        return true;

    return SetError(&error, "XWMA decode failed (SourceReader: " + srError +
                                "; WMA MFT: " + mftError + ")");
#else
    FfmpegDynamicApi api;
    if (!api.Load(error))
        return false;
    return TryDecodeViaFfmpeg(api, info, out, error);
#endif
}

bool HasRuntimeFfmpegXwmaBackend()
{
#if defined(_WIN32)
    return false;
#else
    static const bool available = [] {
        FfmpegDynamicApi api;
        std::string err;
        if (!api.Load(err))
            return false;
        return api.findDecoderByName("wmav2") != nullptr || api.findDecoderByName("wmapro") != nullptr;
    }();
    return available;
#endif
}

} // namespace openck
