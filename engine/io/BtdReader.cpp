#include "io/BtdReader.hpp"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr uint32_t kBtdbMagic = 0x42445442u; // "BTDB"
constexpr size_t kBtdbHeaderSize = 44u;
constexpr uint32_t kMaxLtexCount = 65536u;
constexpr uint32_t kMaxGcvrCount = 65536u;
constexpr int64_t kMaxCellsPerAxis = 4096;
constexpr size_t kLod0RawBytes = 65536u; // 128*128 u16 heights + 128*128 u16 textures

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

uint16_t LeU16(const uint8_t *p)
{
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

int32_t LeI32(const uint8_t *p) { return static_cast<int32_t>(LeU32(p)); }

float LeF32(const uint8_t *p)
{
    const uint32_t raw = LeU32(p);
    float v = 0.0f;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

uint64_t CeilDiv(uint64_t a, uint64_t b) { return (a + b - 1u) / b; }

bool CheckedAdd(uint64_t a, uint64_t b, uint64_t &out)
{
    if (b > (std::numeric_limits<uint64_t>::max)() - a)
        return false;
    out = a + b;
    return true;
}

bool CheckedMul(uint64_t a, uint64_t b, uint64_t &out)
{
    if (a != 0 && b > (std::numeric_limits<uint64_t>::max)() / a)
        return false;
    out = a * b;
    return true;
}

} // namespace

bool BtdReader::ParseHeader(const uint8_t *data, size_t size, BtdHeader &out, std::string *error)
{
    out = BtdHeader{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size < kBtdbHeaderSize)
        return Fail(error, "BTDB input is empty or truncated");
    if (LeU32(data) != kBtdbMagic)
        return Fail(error, "invalid BTDB magic");

    const uint32_t version = LeU32(data + 4);
    if (version != 5u && version != 6u)
        return Fail(error, "unsupported BTDB version " + std::to_string(version));

    const float minHeight = LeF32(data + 8);
    const float maxHeight = LeF32(data + 12);
    if (!std::isfinite(minHeight) || !std::isfinite(maxHeight))
        return Fail(error, "BTDB height bounds are not finite");

    const uint32_t resX = LeU32(data + 16);
    const uint32_t resY = LeU32(data + 20);
    int32_t minCellX = LeI32(data + 24);
    int32_t minCellY = LeI32(data + 28);
    int32_t maxCellX = LeI32(data + 32);
    int32_t maxCellY = LeI32(data + 36);
    const uint32_t ltexCount = LeU32(data + 40);

    if (ltexCount > kMaxLtexCount)
        return Fail(error, "BTDB ltexCount is out of range");
    if (size_t(ltexCount) > (size - kBtdbHeaderSize) / 4u)
        return Fail(error, "truncated BTDB LTEX form ID table");

    out.version = version;
    out.minHeight = minHeight;
    out.maxHeight = maxHeight;
    out.resX = resX;
    out.resY = resY;
    out.ltexCount = ltexCount;
    out.cellSize = kStarfieldCellSizeMeters;
    out.ltexFormIds.reserve(ltexCount);
    for (uint32_t i = 0; i < ltexCount; ++i)
        out.ltexFormIds.push_back(LeU32(data + kBtdbHeaderSize + size_t(i) * 4u));

    const bool isStarfield = (minCellX | minCellY | maxCellX | maxCellY) == 0;
    out.isStarfield = isStarfield;
    if (isStarfield) {
        if ((resX >> 7) == 0u || (resY >> 7) == 0u)
            return Fail(error, "BTDB Starfield resolution is too small for any cell");
        minCellX = -static_cast<int32_t>(resX >> 8);
        minCellY = -static_cast<int32_t>(resY >> 8);
        maxCellX = minCellX + static_cast<int32_t>(resX >> 7) - 1;
        maxCellY = minCellY + static_cast<int32_t>(resY >> 7) - 1;
    }

    const int64_t nCellsX = int64_t(maxCellX) + 1 - int64_t(minCellX);
    const int64_t nCellsY = int64_t(maxCellY) + 1 - int64_t(minCellY);
    if (nCellsX <= 0 || nCellsY <= 0 || nCellsX > kMaxCellsPerAxis || nCellsY > kMaxCellsPerAxis)
        return Fail(error, "BTDB cell grid dimensions are invalid");

    out.minCellX = minCellX;
    out.minCellY = minCellY;
    out.maxCellX = maxCellX;
    out.maxCellY = maxCellY;
    out.cellCountX = static_cast<uint32_t>(nCellsX);
    out.cellCountY = static_cast<uint32_t>(nCellsY);
    return true;
}

void BtdReader::Clear()
{
    mHeader = BtdHeader{};
    mPath.clear();
    mData.clear();
    mFileHandle.reset();
    mTotalSize = 0;
    mLod4HeightOffset = 0;
    mLod4TexOffset = 0;
    mLodBlockTableOffset[0] = mLodBlockTableOffset[1] = mLodBlockTableOffset[2] = 0;
    mLod0TableOffset = 0;
    mBlockDataOffset = 0;
    mLoaded = false;
    mFileBacked = false;
    {
        std::lock_guard<std::mutex> lock(mLodCacheMutex);
        mLodBlockCache.clear();
        mLodBlockCacheBytes = 0;
    }
}

bool BtdReader::ReadRange(uint64_t offset, size_t count, std::vector<uint8_t> &out,
                          std::string *error) const
{
    out.clear();
    uint64_t end = 0;
    if (!CheckedAdd(offset, count, end) || end > mTotalSize)
        return Fail(error, "BTDB read extends past end of file");
    if (count == 0)
        return true;

    if (!mFileBacked) {
        out.assign(mData.begin() + static_cast<ptrdiff_t>(offset),
                   mData.begin() + static_cast<ptrdiff_t>(end));
        return true;
    }

    if (mFileHandle) {
        std::lock_guard<std::mutex> lock(mFileHandle->mutex);
        mFileHandle->stream.clear();
        mFileHandle->stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!mFileHandle->stream)
            return Fail(error, "BTDB seek failed");
        out.resize(count);
        if (!mFileHandle->stream.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(count)))
            return Fail(error, "BTDB read failed");
        return true;
    }
    std::ifstream file(std::filesystem::u8path(mPath), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open BTDB file '" + mPath + "'");
    file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!file)
        return Fail(error, "BTDB seek failed");
    out.resize(count);
    if (!file.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(count)))
        return Fail(error, "BTDB read failed");
    return true;
}

bool BtdReader::ValidateLayout(uint64_t totalSize, uint64_t afterLtexOffset, std::string *error)
{
    mTotalSize = totalSize;
    uint64_t cellCount = 0;
    if (!CheckedMul(mHeader.cellCountX, mHeader.cellCountY, cellCount))
        return Fail(error, "BTDB cell count overflow");

    uint64_t pos = afterLtexOffset;
    uint64_t bytes = 0;

    // Per-cell min/max height map (8 bytes/cell).
    if (!CheckedMul(cellCount, 8u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize)
        return Fail(error, "truncated BTDB per-cell min/max height map");

    // Per-quadrant land-texture indices (32 bytes/cell).
    mQuadLtexOffset = pos;
    if (!CheckedMul(cellCount, 32u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize)
        return Fail(error, "truncated BTDB per-quadrant land texture map");

    if (!mHeader.isStarfield) {
        // FO76: ground-cover records + map.
        std::vector<uint8_t> gcvrBuf;
        if (!ReadRange(pos, 4u, gcvrBuf, error))
            return false;
        const uint32_t gcvrCount = LeU32(gcvrBuf.data());
        if (gcvrCount > kMaxGcvrCount)
            return Fail(error, "BTDB gcvrCount is out of range");
        if (!CheckedAdd(pos, 4u, pos))
            return Fail(error, "BTDB offset overflow");
        if (!CheckedMul(gcvrCount, 4u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize)
            return Fail(error, "truncated BTDB ground-cover table");
        if (!CheckedMul(cellCount, 32u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize)
            return Fail(error, "truncated BTDB ground-cover map");
    }

    // LOD4 height map + land textures (128 bytes/cell each).
    uint64_t lod4Bytes = 0;
    if (!CheckedMul(cellCount, 128u, lod4Bytes))
        return Fail(error, "BTDB LOD4 size overflow");
    mLod4HeightOffset = pos;
    if (!CheckedAdd(pos, lod4Bytes, pos) || pos > totalSize)
        return Fail(error, "truncated BTDB LOD4 height map");
    mLod4TexOffset = pos;
    if (!CheckedAdd(pos, lod4Bytes, pos) || pos > totalSize)
        return Fail(error, "truncated BTDB LOD4 land texture map");

    if (!mHeader.isStarfield) {
        // FO76 vertex color LOD4 (128 bytes/cell).
        if (!CheckedAdd(pos, lod4Bytes, pos) || pos > totalSize)
            return Fail(error, "truncated BTDB LOD4 vertex color map");
    }

    // zlib block tables: LOD3, LOD2, LOD1, LOD0 (each entry = 8 bytes: relOffs u32, compSize u32).
    const uint64_t nX = mHeader.cellCountX;
    const uint64_t nY = mHeader.cellCountY;
    const uint64_t divs[3] = {8ull, 4ull, 2ull};
    const uint32_t lodIdx[3] = {2u, 1u, 0u}; // store LOD3->[2], LOD2->[1], LOD1->[0]
    for (int i = 0; i < 3; ++i) {
        mLodBlockTableOffset[lodIdx[i]] = pos;
        uint64_t entries = 0;
        if (!CheckedMul(CeilDiv(nX, divs[i]), CeilDiv(nY, divs[i]), entries) ||
            !CheckedMul(entries, 8u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize) {
            return Fail(error, "truncated BTDB LOD block table");
        }
    }

    mLod0TableOffset = pos;
    if (!CheckedMul(cellCount, 8u, bytes) || !CheckedAdd(pos, bytes, pos) || pos > totalSize)
        return Fail(error, "truncated BTDB LOD0 block table");
    mBlockDataOffset = pos;
    return true;
}

bool BtdReader::LoadMemory(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    BtdHeader header;
    if (!ParseHeader(data, size, header, error))
        return false;
    mHeader = std::move(header);
    mData.assign(data, data + size);
    mFileBacked = false;
    const uint64_t afterLtex = kBtdbHeaderSize + uint64_t(mHeader.ltexCount) * 4u;
    if (!ValidateLayout(static_cast<uint64_t>(size), afterLtex, error)) {
        Clear();
        return false;
    }
    mLoaded = true;
    return true;
}

bool BtdReader::LoadFile(const std::string &path, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open BTDB file '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff len = file.tellg();
    if (len < static_cast<std::streamoff>(kBtdbHeaderSize))
        return Fail(error, "BTDB file is empty or truncated");
    const uint64_t totalSize = static_cast<uint64_t>(len);

    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> head(kBtdbHeaderSize);
    if (!file.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size())))
        return Fail(error, "failed to read BTDB header");

    const uint32_t ltexCount = LeU32(head.data() + 40);
    if (ltexCount > kMaxLtexCount)
        return Fail(error, "BTDB ltexCount is out of range");
    const uint64_t fullHeaderBytes = kBtdbHeaderSize + uint64_t(ltexCount) * 4u;
    if (fullHeaderBytes > totalSize)
        return Fail(error, "truncated BTDB LTEX form ID table");
    head.resize(static_cast<size_t>(fullHeaderBytes));
    if (ltexCount > 0 && !file.read(reinterpret_cast<char *>(head.data() + kBtdbHeaderSize),
                                    static_cast<std::streamsize>(uint64_t(ltexCount) * 4u))) {
        return Fail(error, "failed to read BTDB LTEX form ID table");
    }

    BtdHeader header;
    if (!ParseHeader(head.data(), head.size(), header, error))
        return false;

    mHeader = std::move(header);
    mPath = path;
    mFileBacked = true;
    if (!ValidateLayout(totalSize, fullHeaderBytes, error)) {
        Clear();
        return false;
    }
    auto handle = std::make_shared<FileHandle>();
    handle->stream = std::move(file);
    mFileHandle = std::move(handle);
    mLoaded = true;
    return true;
}

bool BtdReader::LoadCellRaw(int32_t cellX, int32_t cellY, std::vector<uint16_t> &outHeights,
                            std::vector<uint16_t> &outTextures, std::string *error) const
{
    outHeights.clear();
    outTextures.clear();
    if (error != nullptr)
        error->clear();
    if (!mLoaded)
        return Fail(error, "BTDB archive is not loaded");
    if (cellX < mHeader.minCellX || cellX > mHeader.maxCellX || cellY < mHeader.minCellY ||
        cellY > mHeader.maxCellY) {
        return Fail(error, "BTDB cell coordinate out of bounds");
    }

    const uint64_t localX = static_cast<uint64_t>(int64_t(cellX) - int64_t(mHeader.minCellX));
    const uint64_t localY = static_cast<uint64_t>(int64_t(cellY) - int64_t(mHeader.minCellY));
    const uint64_t cellIndex = localY * mHeader.cellCountX + localX;

    std::vector<uint8_t> entry;
    if (!ReadRange(mLod0TableOffset + cellIndex * 8u, 8u, entry, error))
        return false;

    const uint32_t relOffs = LeU32(entry.data());
    const uint32_t compSize = LeU32(entry.data() + 4);
    if (compSize == 0u)
        return Fail(error, "BTDB LOD0 block is empty");

    uint64_t blockStart = 0;
    if (!CheckedAdd(mBlockDataOffset, relOffs, blockStart))
        return Fail(error, "BTDB LOD0 block offset overflow");
    std::vector<uint8_t> compressed;
    if (!ReadRange(blockStart, compSize, compressed, error))
        return false;

    std::vector<uint8_t> raw(kLod0RawBytes, 0);
    uLongf destLen = static_cast<uLongf>(raw.size());
    const int rc = uncompress(reinterpret_cast<Bytef *>(raw.data()), &destLen,
                              reinterpret_cast<const Bytef *>(compressed.data()),
                              static_cast<uLong>(compressed.size()));
    if (rc != Z_OK || destLen < kLod0RawBytes)
        return Fail(error, "BTDB LOD0 zlib decompression failed (" + std::to_string(rc) + ")");

    outHeights.resize(kCellSampleCount);
    outTextures.resize(kCellSampleCount);
    for (size_t i = 0; i < kCellSampleCount; ++i) {
        outHeights[i] = LeU16(raw.data() + i * 2u);
        outTextures[i] = LeU16(raw.data() + 32768u + i * 2u);
    }
    return true;
}

bool BtdReader::LoadCellQuadrantLtex(int32_t cellX, int32_t cellY, uint8_t outLtex[32],
                                     std::string *error) const
{
    std::memset(outLtex, 0xFF, 32u);
    if (error != nullptr)
        error->clear();
    if (!mLoaded)
        return Fail(error, "BTDB archive is not loaded");
    if (cellX < mHeader.minCellX || cellX > mHeader.maxCellX || cellY < mHeader.minCellY ||
        cellY > mHeader.maxCellY) {
        return Fail(error, "BTDB cell coordinate out of bounds");
    }
    const uint64_t localX = static_cast<uint64_t>(int64_t(cellX) - int64_t(mHeader.minCellX));
    const uint64_t localY = static_cast<uint64_t>(int64_t(cellY) - int64_t(mHeader.minCellY));
    const uint64_t cellIndex = localY * mHeader.cellCountX + localX;
    std::vector<uint8_t> buf;
    if (!ReadRange(mQuadLtexOffset + cellIndex * 32u, 32u, buf, error) || buf.size() < 32u)
        return false;
    std::memcpy(outLtex, buf.data(), 32u);
    return true;
}

bool BtdReader::LoadLodBlockRaw(uint32_t lodLevel, uint32_t blockX, uint32_t blockY,
                                std::vector<uint8_t> &outRaw, std::string *error) const
{
    outRaw.clear();
    if (error != nullptr)
        error->clear();
    if (!mLoaded)
        return Fail(error, "BTDB archive is not loaded");
    if (lodLevel < 1u || lodLevel > 3u)
        return Fail(error, "BTDB LOD level out of range (expected 1..3)");
    const uint64_t div = 1ull << lodLevel;
    const uint64_t gridX = CeilDiv(mHeader.cellCountX, div);
    const uint64_t gridY = CeilDiv(mHeader.cellCountY, div);
    if (blockX >= gridX || blockY >= gridY)
        return Fail(error, "BTDB LOD block coordinate out of bounds");
    const uint64_t cacheKey = (uint64_t(lodLevel) << 56) | (uint64_t(blockX) << 28) | uint64_t(blockY);
    {
        std::lock_guard<std::mutex> lock(mLodCacheMutex);
        const auto cached = mLodBlockCache.find(cacheKey);
        if (cached != mLodBlockCache.end()) {
            outRaw = cached->second;
            return true;
        }
    }
    const uint64_t idx = uint64_t(blockY) * gridX + uint64_t(blockX);
    const uint64_t tableOff = mLodBlockTableOffset[lodLevel - 1u];
    std::vector<uint8_t> entry;
    if (!ReadRange(tableOff + idx * 8u, 8u, entry, error))
        return false;
    const uint32_t relOffs = LeU32(entry.data());
    const uint32_t compSize = LeU32(entry.data() + 4);
    if (compSize == 0u)
        return Fail(error, "BTDB LOD block is empty");
    uint64_t blockStart = 0;
    if (!CheckedAdd(mBlockDataOffset, relOffs, blockStart))
        return Fail(error, "BTDB LOD block offset overflow");
    std::vector<uint8_t> compressed;
    if (!ReadRange(blockStart, compSize, compressed, error))
        return false;
    // LOD1..3 blocks may differ in raw size from LOD0; grow until zlib fits (bounded).
    // resize() (not zero-filled assign) leaves only decompressed bytes valid.
    size_t cap = std::max<size_t>(kLod0RawBytes, compressed.size() * 4u);
    for (int attempt = 0; attempt < 5; ++attempt) {
        uLongf destLen = static_cast<uLongf>(cap);
        outRaw.resize(cap);
        const int rc = uncompress(reinterpret_cast<Bytef *>(outRaw.data()), &destLen,
                                  reinterpret_cast<const Bytef *>(compressed.data()),
                                  static_cast<uLong>(compressed.size()));
        if (rc == Z_OK) {
            if (destLen < 4u) {
                outRaw.clear();
                return Fail(error, "BTDB LOD block decompressed to an invalid size");
            }
            outRaw.resize(static_cast<size_t>(destLen));
            constexpr size_t kMaxLodCacheBytes = 64ull * 1024ull * 1024ull;
            std::lock_guard<std::mutex> lock(mLodCacheMutex);
            if (mLodBlockCache.find(cacheKey) == mLodBlockCache.end() &&
                mLodBlockCacheBytes + outRaw.size() <= kMaxLodCacheBytes) {
                mLodBlockCacheBytes += outRaw.size();
                mLodBlockCache.emplace(cacheKey, outRaw);
            }
            return true;
        }
        if (rc != Z_BUF_ERROR) {
            outRaw.clear();
            return Fail(error, "BTDB LOD zlib decompression failed (" + std::to_string(rc) + ")");
        }
        cap *= 2u;
    }
    outRaw.clear();
    return Fail(error, "BTDB LOD zlib decompression exceeded buffer cap");
}

size_t BtdReader::LodBlockCacheCount() const
{
    std::lock_guard<std::mutex> lock(mLodCacheMutex);
    return mLodBlockCache.size();
}

bool BtdReader::LoadLod4Maps(std::vector<uint16_t> &outHeights, std::vector<uint16_t> &outTextures,
                             std::string *error) const
{
    outHeights.clear();
    outTextures.clear();
    if (error != nullptr)
        error->clear();
    if (!mLoaded)
        return Fail(error, "BTDB archive is not loaded");
    uint64_t cellCount = 0;
    uint64_t lod4Bytes = 0;
    if (!CheckedMul(mHeader.cellCountX, mHeader.cellCountY, cellCount) ||
        !CheckedMul(cellCount, 128u, lod4Bytes)) {
        return Fail(error, "BTDB LOD4 size overflow");
    }
    std::vector<uint8_t> hBuf, tBuf;
    if (!ReadRange(mLod4HeightOffset, static_cast<size_t>(lod4Bytes), hBuf, error) ||
        !ReadRange(mLod4TexOffset, static_cast<size_t>(lod4Bytes), tBuf, error)) {
        return false;
    }
    const size_t samples = static_cast<size_t>(lod4Bytes / 2u);
    outHeights.resize(samples);
    outTextures.resize(samples);
    for (size_t i = 0; i < samples; ++i) {
        outHeights[i] = LeU16(hBuf.data() + i * 2u);
        outTextures[i] = LeU16(tBuf.data() + i * 2u);
    }
    return true;
}

bool BtdReader::LoadCellHeights(int32_t cellX, int32_t cellY, std::vector<float> &outHeights,
                                std::string *error) const
{
    outHeights.clear();
    std::vector<uint16_t> rawHeights;
    std::vector<uint16_t> rawTextures;
    if (!LoadCellRaw(cellX, cellY, rawHeights, rawTextures, error))
        return false;

    const float span = mHeader.maxHeight - mHeader.minHeight;
    outHeights.resize(rawHeights.size());
    for (size_t i = 0; i < rawHeights.size(); ++i)
        outHeights[i] = mHeader.minHeight + (static_cast<float>(rawHeights[i]) / 65535.0f) * span;
    return true;
}

} // namespace openck
