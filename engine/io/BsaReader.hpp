// OpenCK v3.0: lazy file-backed reader for TES3, Oblivion v103, TES4/Skyrim LE v104 and Skyrim SE v105 archives.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

class BsaReader {
public:
    struct Entry {
        std::string name;
        std::string normalized;
        uint64_t offset = 0;
        uint64_t size = 0;
        uint64_t originalSize = 0;
        uint64_t hash = 0;
        bool compressed = false;
        bool embedFileName = false;
    };

    BsaReader() = default;
    ~BsaReader() = default;
    BsaReader(const BsaReader &) = delete;
    BsaReader &operator=(const BsaReader &) = delete;
    BsaReader(BsaReader &&) noexcept = default;
    BsaReader &operator=(BsaReader &&) noexcept = default;

    bool LoadFile(const std::string &path, std::string *error = nullptr);
    bool LoadMemory(const uint8_t *data, size_t size, std::string *error = nullptr);
    bool Extract(const std::string &relativePath, std::vector<uint8_t> &out, std::string *error = nullptr) const;
    bool Contains(const std::string &relativePath) const;
    void Clear();

    bool IsLoaded() const { return mLoaded; }
    bool IsFileBacked() const { return mFileBacked; }
    const std::string &Path() const { return mPath; }
    size_t EntryCount() const { return mEntries.size(); }
    const std::vector<std::string> &EntryNames() const { return mNames; }
    const std::vector<Entry> &Entries() const { return mEntries; }
    static std::string NormalizePath(const std::string &path);
    static uint64_t HashPath(const std::string &path);
    static uint64_t HashSSEPath(const std::string &path, bool folder = false);

private:
    void SetEntries(std::vector<Entry> entries);
    std::vector<uint8_t> mData;
    std::string mPath;
    uint64_t mFileSize = 0;
    bool mFileBacked = false;
    std::vector<Entry> mEntries;
    std::vector<std::string> mNames;
    std::unordered_map<std::string, size_t> mLookup;
    bool mLoaded = false;
    uint32_t mFormat = 0;
};

} // namespace openck
