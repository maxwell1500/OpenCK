// OpenCK v3.0: pure C++17 reader for Morrowind TES3 .bsa archives (uncompressed payloads).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

class BsaReader {
public:
    BsaReader() = default;
    ~BsaReader() = default;
    BsaReader(const BsaReader &) = delete;
    BsaReader &operator=(const BsaReader &) = delete;
    BsaReader(BsaReader &&) noexcept = default;
    BsaReader &operator=(BsaReader &&) noexcept = default;

    bool LoadFile(const std::string &path, std::string *error = nullptr);
    bool LoadMemory(const uint8_t *data, size_t size, std::string *error = nullptr);
    void Clear();
    bool IsLoaded() const { return mLoaded; }

    const std::string &Path() const { return mPath; }
    size_t EntryCount() const { return mEntries.size(); }
    const std::vector<std::string> &EntryNames() const { return mNames; }
    bool Contains(const std::string &relativePath) const;
    bool Extract(const std::string &relativePath, std::vector<uint8_t> &out, std::string *error = nullptr) const;

    // Normalizes separators/leading slashes; lookup itself is case-insensitive.
    static std::string NormalizePath(const std::string &path);
    // Morrowind BSA hash (low 32 bits in low word, high 32 bits in high word).
    static uint64_t HashPath(const std::string &path);

    struct Entry {
        std::string name;
        std::string normalized;
        uint32_t offset = 0; // absolute offset in archive
        uint32_t size = 0;
        uint64_t hash = 0;
    };

private:
    std::vector<uint8_t> mData;
    std::string mPath;
    uint64_t mFileSize = 0;
    bool mFileBacked = false;
    std::vector<Entry> mEntries;
    std::vector<std::string> mNames;
    std::unordered_map<std::string, size_t> mLookup;
    bool mLoaded = false;
};

} // namespace openck
