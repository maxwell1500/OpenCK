#include "io/Ba2Reader.hpp"

#include "io/BsaReader.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <lz4.h>
#include <zlib.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openck {
namespace {

constexpr uint32_t kBa2Magic = 0x58445442u; // "BTDX"
constexpr uint32_t kTypeGnrl = 0x4C524E47u; // "GNRL"
constexpr uint32_t kTypeDx10 = 0x30315844u; // "DX10"
constexpr uint32_t kMaxEntries = 1000000u;
constexpr uint64_t kMaxMetadataBytes = 256ull * 1024ull * 1024ull;
constexpr uint32_t kMaxUncompressedBytes = 512u * 1024u * 1024u;
constexpr size_t kDdsHeaderBytes = 148u;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint64_t LeU64(const uint8_t *p)
{
    return uint64_t(LeU32(p)) | (uint64_t(LeU32(p + 4)) << 32);
}

void PutU32(std::vector<uint8_t> &out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xffu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

std::string Lower(std::string value)
{
    for (char &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

std::string LookupKey(const std::string &path)
{
    return Lower(BsaReader::NormalizePath(path));
}

bool SafeRelativePath(const std::string &normalized, std::string &error)
{
    if (normalized.empty())
        return Fail(error, "BA2 contains an empty entry name");
    if (normalized.front() == '/')
        return Fail(error, "BA2 entry path is absolute: '" + normalized + "'");
    if (normalized.find(':') != std::string::npos)
        return Fail(error, "BA2 entry path contains a drive or stream separator: '" + normalized + "'");
    size_t start = 0;
    while (start <= normalized.size()) {
        const size_t slash = normalized.find('/', start);
        const std::string part = normalized.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part == "..")
            return Fail(error, "BA2 entry path traverses a parent directory: '" + normalized + "'");
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return true;
}

struct Source {
    std::ifstream file;
    const uint8_t *memory = nullptr;
    uint64_t size = 0;
    bool isMemory = true;

    bool ReadAt(uint64_t offset, void *out, size_t count, std::string &error)
    {
        if (offset > size || uint64_t(count) > size - offset)
            return Fail(error, "BA2 data extends past input");
        if (count == 0)
            return true;
        if (isMemory) {
            std::memcpy(out, memory + offset, count);
            return true;
        }
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file)
            return Fail(error, "BA2 seek failed");
        if (!file.read(reinterpret_cast<char *>(out), static_cast<std::streamsize>(count)))
            return Fail(error, "BA2 read failed");
        return true;
    }

    bool ReadVector(uint64_t offset, size_t count, std::vector<uint8_t> &out, std::string &error)
    {
        if (offset > size || uint64_t(count) > size - offset)
            return Fail(error, "BA2 data extends past input");
        out.resize(count);
        return ReadAt(offset, out.data(), count, error);
    }
};

uint32_t BlockBytes(uint32_t dxgi)
{
    if ((dxgi >= 70 && dxgi <= 72) || (dxgi >= 79 && dxgi <= 81))
        return 8;
    if ((dxgi >= 73 && dxgi <= 78) || (dxgi >= 82 && dxgi <= 84) || (dxgi >= 94 && dxgi <= 99))
        return 16;
    return 0;
}

uint32_t BitsPerPixel(uint32_t dxgi)
{
    if ((dxgi >= 23 && dxgi <= 38) || (dxgi >= 87 && dxgi <= 93))
        return 32;
    if ((dxgi >= 48 && dxgi <= 59) || dxgi == 85 || dxgi == 86)
        return 16;
    if (dxgi >= 60 && dxgi <= 65)
        return 8;
    return 0;
}

std::vector<uint8_t> BuildDdsHeader(uint32_t width, uint32_t height, uint32_t mips, uint32_t dxgi, bool cubemap)
{
    const uint32_t mipCount = std::max(mips, 1u);
    uint32_t pitchOrLinear = 0;
    uint32_t sizeFlag = 0;
    if (const uint32_t block = BlockBytes(dxgi); block != 0) {
        const uint64_t bw = (uint64_t(width) + 3u) / 4u;
        const uint64_t bh = (uint64_t(height) + 3u) / 4u;
        pitchOrLinear = static_cast<uint32_t>(bw * bh * block);
        sizeFlag = 0x80000u; // DDSD_LINEARSIZE
    } else if (const uint32_t bits = BitsPerPixel(dxgi); bits != 0) {
        pitchOrLinear = (width * bits + 7u) / 8u;
        sizeFlag = 0x8u; // DDSD_PITCH
    }
    uint32_t flags = 0x1u | 0x2u | 0x4u | 0x1000u | sizeFlag;
    if (mipCount > 1)
        flags |= 0x20000u;
    uint32_t caps = 0x1000u;
    if (mipCount > 1)
        caps |= 0x8u | 0x400000u;
    if (cubemap)
        caps |= 0x8u;
    const uint32_t caps2 = cubemap ? 0xFE00u : 0u;
    const uint32_t miscFlag = cubemap ? 0x4u : 0u;

    std::vector<uint8_t> h;
    h.reserve(kDdsHeaderBytes);
    PutU32(h, 0x20534444u); // "DDS "
    PutU32(h, 124u);
    PutU32(h, flags);
    PutU32(h, height);
    PutU32(h, width);
    PutU32(h, pitchOrLinear);
    PutU32(h, 0u);
    PutU32(h, mipCount);
    for (int i = 0; i < 11; ++i)
        PutU32(h, 0u);
    PutU32(h, 32u);
    PutU32(h, 0x4u); // DDPF_FOURCC
    PutU32(h, 0x30315844u); // "DX10"
    for (int i = 0; i < 5; ++i)
        PutU32(h, 0u);
    PutU32(h, caps);
    PutU32(h, caps2);
    for (int i = 0; i < 3; ++i)
        PutU32(h, 0u);
    PutU32(h, dxgi);
    PutU32(h, 3u); // TEXTURE2D
    PutU32(h, miscFlag);
    PutU32(h, 1u);
    PutU32(h, 0u);
    return h;
}

bool Inflate(const uint8_t *body, size_t bodySize, uint32_t expected, std::vector<uint8_t> &out, std::string &error)
{
    if (expected > kMaxUncompressedBytes)
        return Fail(error, "BA2 uncompressed size is implausible");
    out.assign(expected > 0 ? expected : 1u, 0);
    uLongf destination = expected;
    const int rc = uncompress(reinterpret_cast<Bytef *>(out.data()), &destination,
                              reinterpret_cast<const Bytef *>(body), static_cast<uLong>(bodySize));
    if (rc != Z_OK || destination != expected)
        return Fail(error, "invalid zlib BA2 stream");
    out.resize(expected);
    return true;
}

bool InflateLz4(const uint8_t *body, size_t bodySize, uint32_t expected, std::vector<uint8_t> &out, std::string &error)
{
    if (expected > kMaxUncompressedBytes)
        return Fail(error, "BA2 uncompressed size is implausible");
    if (expected == 0) {
        out.clear();
        return true;
    }
    if (bodySize > static_cast<size_t>(std::numeric_limits<int>::max()) ||
        expected > static_cast<uint32_t>(std::numeric_limits<int>::max()))
        return Fail(error, "BA2 LZ4 block exceeds codec size limit");
    out.assign(expected, 0);
    const int decoded = LZ4_decompress_safe(reinterpret_cast<const char *>(body),
                                            reinterpret_cast<char *>(out.data()),
                                            static_cast<int>(bodySize),
                                            static_cast<int>(expected));
    if (decoded < 0 || static_cast<uint32_t>(decoded) != expected)
        return Fail(error, "invalid LZ4 BA2 block");
    return true;
}

bool DecompressBa2PayloadInto(const uint8_t *body, size_t bodySize, uint8_t *dst, uint32_t expected,
                              bool useLz4, std::string &error)
{
    if (expected > kMaxUncompressedBytes)
        return Fail(error, "BA2 uncompressed size is implausible");
    if (expected == 0)
        return true;
    if (useLz4) {
        if (bodySize > static_cast<size_t>(std::numeric_limits<int>::max()) ||
            expected > static_cast<uint32_t>(std::numeric_limits<int>::max()))
            return Fail(error, "BA2 LZ4 block exceeds codec size limit");
        const int decoded = LZ4_decompress_safe(reinterpret_cast<const char *>(body),
                                                reinterpret_cast<char *>(dst),
                                                static_cast<int>(bodySize),
                                                static_cast<int>(expected));
        if (decoded < 0 || static_cast<uint32_t>(decoded) != expected)
            return Fail(error, "invalid LZ4 BA2 block");
        return true;
    }
    uLongf destination = expected;
    const int rc = uncompress(reinterpret_cast<Bytef *>(dst), &destination,
                              reinterpret_cast<const Bytef *>(body), static_cast<uLong>(bodySize));
    if (rc != Z_OK || destination != expected)
        return Fail(error, "invalid zlib BA2 stream");
    return true;
}

bool DecompressBa2Payload(const uint8_t *body, size_t bodySize, uint32_t expected, bool useLz4,
                          std::vector<uint8_t> &out, std::string &error)
{
    return useLz4 ? InflateLz4(body, bodySize, expected, out, error)
                  : Inflate(body, bodySize, expected, out, error);
}

bool ParseArchive(Source &source, uint32_t &version, uint32_t &format, bool &useLz4,
                  std::vector<Ba2Reader::Entry> &entries, std::string &error)
{
    uint8_t header[36]{};
    if (!source.ReadAt(0, header, 24u, error))
        return Fail(error, "BA2 input is truncated");
    if (LeU32(header) != kBa2Magic)
        return Fail(error, "not a BA2 (BTDX) archive");
    version = LeU32(header + 4);
    format = LeU32(header + 8);
    // Versions 7 and 8 are Fallout 4 Next-Gen archives with the exact same
    // 24-byte header and GNRL/DX10 entry table layout as version 1.
    if (version != 1u && version != 2u && version != 3u && version != 7u && version != 8u)
        return Fail(error, "unsupported BA2 version " + std::to_string(version) + " (expected 1, 2, 3, 7, or 8)");
    if (format != kTypeGnrl && format != kTypeDx10)
        return Fail(error, "unsupported BA2 archive type (expected GNRL or DX10)");
    uint64_t hdrSize = 24u;
    useLz4 = false;
    if (version == 2u) {
        hdrSize = 32u;
        if (!source.ReadAt(24u, header + 24u, 8u, error))
            return Fail(error, "BA2 v2 header is truncated");
    } else if (version == 3u) {
        hdrSize = 36u;
        if (!source.ReadAt(24u, header + 24u, 12u, error))
            return Fail(error, "BA2 v3 header is truncated");
        const uint32_t method = LeU32(header + 32u);
        if (method == 3u)
            useLz4 = true;
        else if (method != 0u)
            return Fail(error, "unsupported BA2 v3 compression method " + std::to_string(method));
    }
    const uint32_t fileCount = LeU32(header + 12);
    const uint64_t nameTableOffset = LeU64(header + 16);
    if (fileCount == 0 || fileCount > kMaxEntries)
        return Fail(error, "invalid BA2 file count");
    if (nameTableOffset < hdrSize || nameTableOffset > source.size)
        return Fail(error, "BA2 name table offset is out of range");

    // Name table: u16 length (including trailing NUL) followed by UTF-8 bytes.
    // Bulk-read the entire contiguous name table in one I/O call instead of 2 seekg/read calls per entry.
    const uint64_t nameTableBytes = source.size - nameTableOffset;
    if (nameTableBytes > kMaxMetadataBytes)
        return Fail(error, "BA2 name table is too large");
    std::vector<uint8_t> nameBuf;
    if (!source.ReadVector(nameTableOffset, static_cast<size_t>(nameTableBytes), nameBuf, error))
        return false;
    std::vector<std::string> names;
    names.reserve(fileCount);
    size_t npos = 0;
    for (uint32_t i = 0; i < fileCount; ++i) {
        if (npos + 2u > nameBuf.size())
            return Fail(error, "BA2 name table is truncated");
        const uint16_t len = static_cast<uint16_t>(nameBuf[npos] | (uint16_t(nameBuf[npos + 1u]) << 8));
        npos += 2u;
        if (len == 0 || len > 1024u || npos + len > nameBuf.size())
            return Fail(error, "BA2 entry name is truncated");
        size_t textLen = len;
        while (textLen > 0 && nameBuf[npos + textLen - 1u] == 0)
            --textLen;
        std::string raw(reinterpret_cast<const char *>(nameBuf.data() + npos), textLen);
        npos += len;
        const std::string normalized = BsaReader::NormalizePath(raw);
        if (!SafeRelativePath(normalized, error))
            return false;
        names.push_back(normalized);
    }

    entries.clear();
    entries.reserve(fileCount);
    if (format == kTypeGnrl) {
        const uint64_t tableBytes = uint64_t(fileCount) * 36u;
        if (tableBytes > kMaxMetadataBytes || hdrSize + tableBytes > source.size)
            return Fail(error, "BA2 GNRL file table extends past input");
        std::vector<uint8_t> table;
        if (!source.ReadVector(hdrSize, static_cast<size_t>(tableBytes), table, error))
            return false;
        for (uint32_t i = 0; i < fileCount; ++i) {
            const uint8_t *p = table.data() + size_t(i) * 36u;
            Ba2Reader::Entry entry;
            entry.name = names[i];
            entry.normalized = names[i];
            entry.hash = LeU32(p);
            entry.offset = LeU64(p + 16);
            entry.packedSize = LeU32(p + 24);
            entry.realSize = LeU32(p + 28);
            entry.compressed = entry.packedSize != 0;
            const uint64_t stored = entry.compressed ? entry.packedSize : entry.realSize;
            if (entry.offset > source.size || stored > source.size - entry.offset)
                return Fail(error, "BA2 GNRL entry payload extends past input");
            if (entry.realSize > kMaxUncompressedBytes)
                return Fail(error, "BA2 GNRL entry is too large");
            entries.push_back(std::move(entry));
        }
    } else {
        // Sequential 256 KB buffered reader avoids per-record/per-chunk seekg syscalls on DX10 archives.
        struct SeqReader {
            Source &src;
            uint64_t filePos = 0;
            std::vector<uint8_t> buf;
            size_t cur = 0;
            size_t avail = 0;

            bool Read(uint8_t *dst, size_t need, std::string &err)
            {
                if (cur + need > avail) {
                    const size_t remaining = avail - cur;
                    if (remaining > 0)
                        std::memmove(buf.data(), buf.data() + cur, remaining);
                    cur = 0;
                    avail = remaining;
                    const uint64_t loadAt = filePos + avail;
                    const uint64_t maxCan = loadAt <= src.size ? src.size - loadAt : 0;
                    const size_t want = static_cast<size_t>(
                        std::min<uint64_t>(std::max<size_t>(buf.size() - avail, need - avail), maxCan));
                    if (avail + want < need)
                        return false;
                    if (buf.size() < avail + want)
                        buf.resize(avail + want);
                    if (want > 0 && !src.ReadAt(loadAt, buf.data() + avail, want, err))
                        return false;
                    avail += want;
                }
                if (need > 0)
                    std::memcpy(dst, buf.data() + cur, need);
                cur += need;
                filePos += need;
                return true;
            }
        };
        SeqReader sr{source, hdrSize, std::vector<uint8_t>(256u * 1024u), 0, 0};
        for (uint32_t i = 0; i < fileCount; ++i) {
            if (sr.filePos + 24u > source.size)
                return Fail(error, "BA2 DX10 file table extends past input");
            uint8_t r[24];
            if (!sr.Read(r, sizeof(r), error))
                return false;
            const uint8_t numChunks = r[13];
            const uint16_t chunkHdrLen = static_cast<uint16_t>(r[14] | (uint16_t(r[15]) << 8));
            if (numChunks == 0 || chunkHdrLen < 20u || chunkHdrLen > 256u)
                return Fail(error, "BA2 DX10 texture record has an invalid chunk table");
            Ba2Reader::Entry entry;
            entry.name = names[i];
            entry.normalized = names[i];
            entry.texture = true;
            entry.height = static_cast<uint16_t>(r[16] | (uint16_t(r[17]) << 8));
            entry.width = static_cast<uint16_t>(r[18] | (uint16_t(r[19]) << 8));
            entry.numMips = r[20];
            entry.dxgiFormat = r[21];
            entry.flags = r[22];
            entry.tileMode = r[23];
            if (entry.width == 0 || entry.height == 0 || entry.numMips == 0)
                return Fail(error, "BA2 DX10 texture has invalid dimensions or mip count");
            if (uint64_t(numChunks) * chunkHdrLen > kMaxMetadataBytes)
                return Fail(error, "BA2 DX10 chunk table is too large");
            entry.chunks.reserve(numChunks);
            uint8_t chBuf[256]{};
            for (uint32_t c = 0; c < numChunks; ++c) {
                if (sr.filePos + chunkHdrLen > source.size)
                    return Fail(error, "BA2 DX10 chunk table extends past input");
                if (!sr.Read(chBuf, chunkHdrLen, error))
                    return false;
                const uint8_t *ch = chBuf;
                // Optional trailing 0xBAADF00D alignment/sentinel marker in FO4/Starfield DX10 chunks.
                if (chunkHdrLen >= 24u && LeU32(ch + 20u) != 0xBAADF00Du && LeU32(ch + 20u) != 0u)
                    return Fail(error, "BA2 DX10 chunk sentinel mismatch");
                Ba2Reader::Chunk chunk;
                chunk.offset = LeU64(ch);
                chunk.packedSize = LeU32(ch + 8);
                chunk.unpackedSize = LeU32(ch + 12);
                chunk.startMip = static_cast<uint16_t>(ch[16] | (uint16_t(ch[17]) << 8));
                chunk.endMip = static_cast<uint16_t>(ch[18] | (uint16_t(ch[19]) << 8));
                if (chunk.unpackedSize > kMaxUncompressedBytes)
                    return Fail(error, "BA2 DX10 chunk is too large");
                const uint64_t stored = chunk.packedSize != 0 ? chunk.packedSize : chunk.unpackedSize;
                if (chunk.offset > source.size || stored > source.size - chunk.offset)
                    return Fail(error, "BA2 DX10 chunk payload extends past input");
                entry.chunks.push_back(chunk);
            }
            entries.push_back(std::move(entry));
        }
    }
    return true;
}

} // namespace

void Ba2Reader::SetEntries(std::vector<Entry> entries)
{
    mEntries = std::move(entries);
    mNames.clear();
    mLookup.clear();
    mNames.reserve(mEntries.size());
    mLookup.reserve(mEntries.size() + mEntries.size() / 4u + 8u);
    for (size_t i = 0; i < mEntries.size(); ++i) {
        mNames.push_back(mEntries[i].name);
        std::string &norm = mEntries[i].normalized;
        for (char &ch : norm) {
            if (ch == '\\')
                ch = '/';
            else
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (mLookup.find(norm) == mLookup.end())
            mLookup.emplace(norm, i);
    }
}

Ba2Reader::OsHandle::~OsHandle()
{
#ifdef _WIN32
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
        CloseHandle(static_cast<HANDLE>(handle));
#endif
    handle = nullptr;
}

void Ba2Reader::Clear()
{
    mData.clear();
    mPath.clear();
    if (mFile.is_open())
        mFile.close();
    mFileMutex.reset();
    mOsHandle.reset();
    mFileSize = 0;
    mFileBacked = false;
    mEntries.clear();
    mNames.clear();
    mLookup.clear();
    mLoaded = false;
    mVersion = 0;
    mFormat = 0;
    mUseLz4 = false;
}

bool Ba2Reader::LoadFile(const std::string &path, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(err, "cannot open BA2 '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0)
        return Fail(err, "BA2 is empty");
    file.seekg(0, std::ios::beg);
    Source source;
    source.file = std::move(file);
    source.isMemory = false;
    source.size = static_cast<uint64_t>(length);
    std::vector<Entry> entries;
    uint32_t version = 0, format = 0;
    bool useLz4 = false;
    if (!ParseArchive(source, version, format, useLz4, entries, err))
        return false;
    mPath = path;
    mFile = std::move(source.file);
    mFileMutex = std::make_unique<std::mutex>();
#ifdef _WIN32
    {
        const std::wstring wpath = std::filesystem::u8path(path).wstring();
        HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            mOsHandle = std::make_unique<OsHandle>();
            mOsHandle->handle = h;
            mFile.close(); // lock-free positional ReadFile replaces shared ifstream
        }
    }
#endif
    mFileSize = source.size;
    mFileBacked = true;
    mVersion = version;
    mFormat = format;
    mUseLz4 = useLz4;
    SetEntries(std::move(entries));
    mLoaded = true;
    return true;
}

bool Ba2Reader::LoadMemory(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    if (data == nullptr || size < 24)
        return Fail(err, "BA2 input is empty or truncated");
    Source source;
    source.isMemory = true;
    source.memory = data;
    source.size = size;
    std::vector<Entry> entries;
    uint32_t version = 0, format = 0;
    bool useLz4 = false;
    if (!ParseArchive(source, version, format, useLz4, entries, err))
        return false;
    mData.assign(data, data + size);
    mFileSize = size;
    mVersion = version;
    mFormat = format;
    mUseLz4 = useLz4;
    SetEntries(std::move(entries));
    mLoaded = true;
    return true;
}

bool Ba2Reader::Contains(const std::string &relativePath) const
{
    if (!mLoaded)
        return false;
    return mLookup.find(LookupKey(relativePath)) != mLookup.end();
}

bool Ba2Reader::Extract(const std::string &relativePath, std::vector<uint8_t> &out, std::string *error,
                        uint32_t maxTextureDim) const
{
    out.clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    if (!mLoaded)
        return Fail(err, "BA2 is not loaded");
    const auto it = mLookup.find(LookupKey(relativePath));
    if (it == mLookup.end())
        return Fail(err, "BA2 entry not found: '" + relativePath + "'");
    return ExtractByIndex(it->second, out, error, maxTextureDim);
}

bool Ba2Reader::ExtractByIndex(size_t entryIndex, std::vector<uint8_t> &out, std::string *error,
                               uint32_t maxTextureDim) const
{
    out.clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    if (!mLoaded || entryIndex >= mEntries.size())
        return Fail(err, "BA2 entry index out of range");
    const Entry &entry = mEntries[entryIndex];

    auto readStoredInto = [&](uint64_t offset, uint64_t size, uint8_t *dst) -> bool {
        if (offset > mFileSize || size > mFileSize - offset)
            return Fail(err, "BA2 entry payload is out of range");
        if (size == 0)
            return true;
        if (mFileBacked) {
#ifdef _WIN32
            if (mOsHandle && mOsHandle->handle != nullptr && mOsHandle->handle != INVALID_HANDLE_VALUE) {
                HANDLE h = static_cast<HANDLE>(mOsHandle->handle);
                uint64_t curOff = offset;
                uint64_t remaining = size;
                uint8_t *curDst = dst;
                while (remaining > 0) {
                    const DWORD want = static_cast<DWORD>(std::min<uint64_t>(remaining, 0x40000000ull));
                    OVERLAPPED ov{};
                    ov.Offset = static_cast<DWORD>(curOff & 0xffffffffull);
                    ov.OffsetHigh = static_cast<DWORD>((curOff >> 32) & 0xffffffffull);
                    DWORD got = 0;
                    if (!ReadFile(h, curDst, want, &got, &ov) || got == 0)
                        return Fail(err, "failed to read BA2 entry data");
                    curOff += got;
                    curDst += got;
                    remaining -= got;
                }
                return true;
            }
#endif
            std::unique_lock<std::mutex> lock;
            if (mFileMutex)
                lock = std::unique_lock<std::mutex>(*mFileMutex);
            if (!mFile.is_open()) {
                mFile.open(std::filesystem::u8path(mPath), std::ios::binary);
                if (!mFile)
                    return Fail(err, "cannot reopen BA2 '" + mPath + "'");
            }
            mFile.clear();
            mFile.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
            if (!mFile || !mFile.read(reinterpret_cast<char *>(dst), static_cast<std::streamsize>(size)))
                return Fail(err, "failed to read BA2 entry data");
            return true;
        }
        if (offset + size > mData.size())
            return Fail(err, "BA2 entry payload is out of range");
        std::memcpy(dst, mData.data() + offset, static_cast<size_t>(size));
        return true;
    };

    auto readStored = [&](uint64_t offset, uint64_t size, std::vector<uint8_t> &dst) -> bool {
        if (offset > mFileSize || size > mFileSize - offset)
            return Fail(err, "BA2 entry payload is out of range");
        dst.resize(static_cast<size_t>(size));
        return readStoredInto(offset, size, dst.data());
    };

    if (!entry.texture) {
        const uint64_t stored = entry.compressed ? entry.packedSize : entry.realSize;
        std::vector<uint8_t> raw;
        if (!readStored(entry.offset, stored, raw))
            return false;
        if (!entry.compressed) {
            out = std::move(raw);
            return true;
        }
        return DecompressBa2Payload(raw.data(), raw.size(), entry.realSize, mUseLz4, out, err);
    }

    if (entry.tileMode != 8u)
        return Fail(err, "BA2 DX10 texture uses unsupported tile mode " + std::to_string(entry.tileMode));
    if (entry.chunks.empty())
        return Fail(err, "BA2 DX10 texture has no chunks");
    const bool cubemap = (entry.flags & 0x1u) != 0;
    size_t firstChunk = 0;
    uint32_t outW = entry.width;
    uint32_t outH = entry.height;
    uint8_t outMips = entry.numMips;
    if (maxTextureDim > 0 && !cubemap && entry.chunks.size() > 1) {
        bool ordered = true;
        for (size_t c = 0; c < entry.chunks.size(); ++c) {
            const Chunk &ch = entry.chunks[c];
            if (ch.startMip > ch.endMip || ch.endMip >= entry.numMips ||
                (c > 0 && ch.startMip <= entry.chunks[c - 1].endMip)) {
                ordered = false;
                break;
            }
        }
        if (ordered) {
            while (firstChunk + 1 < entry.chunks.size()) {
                const uint16_t nextMip = entry.chunks[firstChunk + 1].startMip;
                const uint32_t nw = std::max<uint32_t>(1u, uint32_t(entry.width) >> nextMip);
                const uint32_t nh = std::max<uint32_t>(1u, uint32_t(entry.height) >> nextMip);
                const bool validDim = (nw >= 4u ? (nw % 4u) == 0u : (nw == 1u || nw == 2u)) &&
                                      (nh >= 4u ? (nh % 4u) == 0u : (nh == 1u || nh == 2u));
                if (std::max(nw, nh) >= maxTextureDim && validDim)
                    ++firstChunk;
                else
                    break;
            }
            if (firstChunk > 0) {
                const uint16_t skipMips = entry.chunks[firstChunk].startMip;
                outW = std::max<uint32_t>(1u, uint32_t(entry.width) >> skipMips);
                outH = std::max<uint32_t>(1u, uint32_t(entry.height) >> skipMips);
                outMips = static_cast<uint8_t>(entry.numMips - skipMips);
            }
        }
    }
    uint64_t totalPayload = 0;
    for (size_t c = firstChunk; c < entry.chunks.size(); ++c) {
        const Chunk &chunk = entry.chunks[c];
        if (chunk.unpackedSize > kMaxUncompressedBytes ||
            totalPayload + chunk.unpackedSize > kMaxUncompressedBytes)
            return Fail(err, "BA2 DX10 texture is too large");
        totalPayload += chunk.unpackedSize;
    }
    out = BuildDdsHeader(outW, outH, outMips, entry.dxgiFormat, cubemap);
    out.resize(kDdsHeaderBytes + static_cast<size_t>(totalPayload));
    size_t writeOff = kDdsHeaderBytes;
    std::vector<uint8_t> raw;
    for (size_t c = firstChunk; c < entry.chunks.size(); ++c) {
        const Chunk &chunk = entry.chunks[c];
        const uint64_t stored = chunk.packedSize != 0 ? chunk.packedSize : chunk.unpackedSize;
        if (chunk.packedSize == 0) {
            if (!readStoredInto(chunk.offset, stored, out.data() + writeOff))
                return false;
        } else {
            if (!readStored(chunk.offset, stored, raw))
                return false;
            if (!DecompressBa2PayloadInto(raw.data(), raw.size(), out.data() + writeOff,
                                          chunk.unpackedSize, mUseLz4, err))
                return false;
        }
        writeOff += chunk.unpackedSize;
    }
    return true;
}

} // namespace openck
