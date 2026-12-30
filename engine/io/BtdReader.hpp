// OpenCK v3.0: zero-Qt clean-room reader for Starfield / FO76 BTDB (.btd)
// planetary terrain heightmaps and LOD0 cell tiles.
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

// 2D global LOD4 sample index: the LOD4 maps form a (cellCountX*perCell) x (cellCountY*perCell)
// grid, so cell-local (x,y) samples are not contiguous across the cell boundary.
inline size_t BtdLod4SampleIndex(uint32_t dx, uint32_t dy, uint32_t x, uint32_t y, uint32_t lod4PerCell,
                                 uint32_t cellCountX)
{
    const size_t row = size_t(dy) * size_t(lod4PerCell) + size_t(y);
    const size_t col = size_t(dx) * size_t(lod4PerCell) + size_t(x);
    return row * (size_t(cellCountX) * size_t(lod4PerCell)) + col;
}

struct BtdHeader {
    uint32_t version = 0;    // 5 or 6
    float minHeight = 0.0f;  // worldHeightMin (metres)
    float maxHeight = 0.0f;  // worldHeightMax (metres)
    uint32_t resX = 0;       // total terrain resolution X
    uint32_t resY = 0;       // total terrain resolution Y
    int32_t minCellX = 0;    // resolved world min cell X
    int32_t minCellY = 0;    // resolved world min cell Y
    int32_t maxCellX = 0;    // resolved world max cell X
    int32_t maxCellY = 0;    // resolved world max cell Y
    uint32_t cellCountX = 0; // maxCellX - minCellX + 1
    uint32_t cellCountY = 0; // maxCellY - minCellY + 1
    float cellSize = 100.0f; // Starfield cell edge size in metres
    uint32_t ltexCount = 0;
    bool isStarfield = false;
    std::vector<uint32_t> ltexFormIds;
};

class BtdReader {
public:
    static constexpr uint32_t kCellGridSize = 128u;
    static constexpr size_t kCellSampleCount = size_t(kCellGridSize) * size_t(kCellGridSize);
    static constexpr uint32_t kLod4GridPerCell = 8u;
    static constexpr float kStarfieldCellSizeMeters = 100.0f;

    bool LoadFile(const std::string &path, std::string *error = nullptr);
    bool LoadMemory(const uint8_t *data, size_t size, std::string *error = nullptr);
    void Clear();

    bool IsLoaded() const { return mLoaded; }
    bool IsFileBacked() const { return mFileBacked; }
    const BtdHeader &Header() const { return mHeader; }
    const std::string &Path() const { return mPath; }

    // Decompresses the LOD0 128x128 height tile for (cellX, cellY) into world-space
    // heights linearly mapped from uint16 [0..65535] to [minHeight, maxHeight].
    bool LoadCellHeights(int32_t cellX, int32_t cellY, std::vector<float> &outHeights,
                         std::string *error = nullptr) const;

    // Decompresses raw LOD0 uint16 height and land-texture indices for (cellX, cellY).
    bool LoadCellRaw(int32_t cellX, int32_t cellY, std::vector<uint16_t> &outHeights,
                     std::vector<uint16_t> &outTextures, std::string *error = nullptr) const;

    // Reads the 32-byte per-quadrant LTEX index table (4 quadrants x 8 uint8 indices into ltexFormIds).
    bool LoadCellQuadrantLtex(int32_t cellX, int32_t cellY, uint8_t outLtex[32],
                              std::string *error = nullptr) const;

    uint64_t LodBlockTableOffset(uint32_t lodLevel) const {
        return (lodLevel >= 1u && lodLevel <= 3u) ? mLodBlockTableOffset[lodLevel - 1u] : 0u;
    }

    // Reads and decompresses a raw BTDB LOD1..LOD3 block at (blockX, blockY) in that LOD grid.
    // Decoded blocks are cached by (lod, blockX, blockY) up to a bounded budget.
    bool LoadLodBlockRaw(uint32_t lodLevel, uint32_t blockX, uint32_t blockY,
                         std::vector<uint8_t> &outRaw, std::string *error = nullptr) const;
    size_t LodBlockCacheCount() const;

    // Reads the LOD4 height and land-texture maps (cellCountY*8 * cellCountX*8 uint16 each).
    bool LoadLod4Maps(std::vector<uint16_t> &outHeights, std::vector<uint16_t> &outTextures,
                      std::string *error = nullptr) const;

    // Parses and validates a BTDB header buffer (at least 44 + ltexCount*4 bytes).
    static bool ParseHeader(const uint8_t *data, size_t size, BtdHeader &out,
                            std::string *error = nullptr);

private:
    bool ValidateLayout(uint64_t totalSize, uint64_t afterLtexOffset, std::string *error);
    bool ReadRange(uint64_t offset, size_t count, std::vector<uint8_t> &out, std::string *error) const;

    BtdHeader mHeader;
    std::string mPath;
    std::vector<uint8_t> mData;
    uint64_t mTotalSize = 0;
    uint64_t mQuadLtexOffset = 0;
    uint64_t mLod4HeightOffset = 0;
    uint64_t mLod4TexOffset = 0;
    uint64_t mLodBlockTableOffset[3] = {0, 0, 0}; // LOD1, LOD2, LOD3
    uint64_t mLod0TableOffset = 0;
    uint64_t mBlockDataOffset = 0;
    struct FileHandle {
        std::mutex mutex;
        std::ifstream stream;
    };
    mutable std::shared_ptr<FileHandle> mFileHandle;
    mutable std::mutex mLodCacheMutex;
    mutable std::unordered_map<uint64_t, std::vector<uint8_t>> mLodBlockCache;
    mutable size_t mLodBlockCacheBytes = 0;
    bool mLoaded = false;
    bool mFileBacked = false;
};

} // namespace openck
