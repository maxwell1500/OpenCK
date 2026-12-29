// OpenCK v3.0: lazy file-backed reader for Fallout 4 (v1) and Starfield (v2/v3 zlib/LZ4)
// BA2 (BTDX) GNRL and DX10 archives.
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

class Ba2Reader {
public:
    struct Chunk {
        uint64_t offset = 0;
        uint32_t packedSize = 0;
        uint32_t unpackedSize = 0;
        uint16_t startMip = 0;
        uint16_t endMip = 0;
    };

    struct Entry {
        std::string name;
        std::string normalized;
        uint64_t offset = 0;
        uint32_t packedSize = 0;
        uint32_t realSize = 0;
        uint64_t hash = 0;
        bool compressed = false;
        bool texture = false;
        uint16_t height = 0;
        uint16_t width = 0;
        uint8_t numMips = 0;
        uint8_t dxgiFormat = 0;
        uint8_t flags = 0;
        uint8_t tileMode = 0;
        std::vector<Chunk> chunks;
    };

    Ba2Reader() = default;
    ~Ba2Reader() = default;
    Ba2Reader(const Ba2Reader &) = delete;
    Ba2Reader &operator=(const Ba2Reader &) = delete;
    Ba2Reader(Ba2Reader &&) noexcept = default;
    Ba2Reader &operator=(Ba2Reader &&) noexcept = default;

    bool LoadFile(const std::string &path, std::string *error = nullptr);
    bool LoadMemory(const uint8_t *data, size_t size, std::string *error = nullptr);
    bool Extract(const std::string &relativePath, std::vector<uint8_t> &out, std::string *error = nullptr,
                 uint32_t maxTextureDim = 0) const;
    bool ExtractByIndex(size_t entryIndex, std::vector<uint8_t> &out, std::string *error = nullptr,
                        uint32_t maxTextureDim = 0) const;
    bool Contains(const std::string &relativePath) const;
    void Clear();

    bool IsLoaded() const { return mLoaded; }
    bool IsFileBacked() const { return mFileBacked; }
    bool IsTextureArchive() const { return mVersion != 0 && mFormat == 0x30315844u; }
    uint32_t Version() const { return mVersion; }
    bool UsesLz4() const { return mUseLz4; }
    const std::string &Path() const { return mPath; }
    size_t EntryCount() const { return mEntries.size(); }
    const std::vector<std::string> &EntryNames() const { return mNames; }
    const std::vector<Entry> &Entries() const { return mEntries; }

private:
    void SetEntries(std::vector<Entry> entries);
    struct OsHandle {
        void *handle = nullptr;
        OsHandle() = default;
        ~OsHandle();
        OsHandle(const OsHandle &) = delete;
        OsHandle &operator=(const OsHandle &) = delete;
    };
    std::vector<uint8_t> mData;
    std::string mPath;
    mutable std::ifstream mFile;
    mutable std::unique_ptr<std::mutex> mFileMutex;
    std::unique_ptr<OsHandle> mOsHandle;
    uint64_t mFileSize = 0;
    bool mFileBacked = false;
    std::vector<Entry> mEntries;
    std::vector<std::string> mNames;
    std::unordered_map<std::string, size_t> mLookup;
    bool mLoaded = false;
    uint32_t mVersion = 0;
    uint32_t mFormat = 0;
    bool mUseLz4 = false;
};

} // namespace openck
