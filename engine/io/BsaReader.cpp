#include "io/BsaReader.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr uint32_t kTes3BsaMagic = 0x00000100u;
constexpr uint32_t kMaxBsaEntries = 1000000u;
constexpr uint64_t kMaxBsaSize = 1024ull * 1024ull * 1024ull;

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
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

std::string LookupKey(const std::string &path)
{
    std::string key = BsaReader::NormalizePath(path);
    for (char &ch : key)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return key;
}

} // namespace

std::string BsaReader::NormalizePath(const std::string &path)
{
    std::string out;
    out.reserve(path.size());
    bool lastSlash = true;
    for (const char ch : path) {
        char c = ch == '\\' ? '/' : ch;
        if (c == '/') {
            if (lastSlash)
                continue;
            lastSlash = true;
            out.push_back('/');
            continue;
        }
        lastSlash = false;
        out.push_back(c);
    }
    while (!out.empty() && out.front() == '/')
        out.erase(out.begin());
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/')
        out.erase(0, 2);
    while (!out.empty() && out.front() == '/')
        out.erase(out.begin());
    return out;
}

uint64_t BsaReader::HashPath(const std::string &path)
{
    std::string name = NormalizePath(path);
    for (char &ch : name)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    uint32_t low = 0;
    uint32_t off = 0;
    size_t i = 0;
    const size_t half = name.size() >> 1;
    for (; i < half; ++i) {
        low ^= static_cast<uint32_t>(static_cast<unsigned char>(name[i])) << (off & 0x1fu);
        off += 8;
    }
    uint32_t high = 0;
    off = 0;
    for (; i < name.size(); ++i) {
        const uint32_t temp = static_cast<uint32_t>(static_cast<unsigned char>(name[i])) << (off & 0x1fu);
        high ^= temp;
        const uint32_t n = temp & 0x1fu;
        if (n != 0)
            high = (high << (32u - n)) | (high >> n);
        off += 8;
    }
    return uint64_t(low) | (uint64_t(high) << 32);
}

void BsaReader::Clear()
{
    mData.clear();
    mPath.clear();
    mEntries.clear();
    mNames.clear();
    mLookup.clear();
    mLoaded = false;
}

bool BsaReader::LoadFile(const std::string &path, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open BSA '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || static_cast<uint64_t>(length) > kMaxBsaSize)
        return Fail(error, "BSA '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return Fail(error, "failed to read BSA '" + path + "'");
    std::string loadError;
    if (!LoadMemory(bytes.data(), bytes.size(), &loadError)) {
        if (error != nullptr)
            *error = path + ": " + loadError;
        return false;
    }
    mPath = path;
    return true;
}

bool BsaReader::LoadMemory(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size < 12)
        return Fail(error, "BSA is empty or truncated");
    const uint32_t magic = LeU32(data);
    if (magic != kTes3BsaMagic)
        return Fail(error, "not a TES3 BSA archive (bad magic)");
    const uint32_t dirSize = LeU32(data + 4);
    const uint32_t fileCount = LeU32(data + 8);
    if (fileCount > kMaxBsaEntries)
        return Fail(error, "BSA file count is out of range");
    const uint64_t offsetTableBytes = uint64_t(fileCount) * 12u;
    if (dirSize < offsetTableBytes)
        return Fail(error, "BSA directory size is smaller than its offset table");
    const uint64_t dirEnd = 12ull + dirSize;
    const uint64_t hashEnd = dirEnd + uint64_t(fileCount) * 8u;
    if (dirEnd > size || hashEnd > size)
        return Fail(error, "BSA directory or hash table extends past file");
    const size_t stringSize = static_cast<size_t>(dirSize - offsetTableBytes);
    const uint8_t *stringBuf = data + 12 + offsetTableBytes;
    const uint64_t dataOffset = hashEnd;

    std::vector<Entry> entries;
    entries.reserve(fileCount);
    std::vector<std::string> names;
    names.reserve(fileCount);
    std::unordered_map<std::string, size_t> lookup;
    lookup.reserve(fileCount);
    for (uint32_t i = 0; i < fileCount; ++i) {
        const uint8_t *entry = data + 12 + size_t(i) * 8u;
        const uint32_t fileSize = LeU32(entry);
        const uint32_t relOffset = LeU32(entry + 4);
        const uint32_t nameOffset = LeU32(data + 12 + size_t(fileCount) * 8u + size_t(i) * 4u);
        if (nameOffset >= stringSize)
            return Fail(error, "BSA name offset is out of range");
        const char *nameBegin = reinterpret_cast<const char *>(stringBuf + nameOffset);
        const void *nul = std::memchr(nameBegin, '\0', stringSize - nameOffset);
        if (nul == nullptr)
            return Fail(error, "BSA entry name is not NUL-terminated");
        const size_t nameLen = static_cast<const char *>(nul) - nameBegin;
        Entry e;
        e.name.assign(nameBegin, nameLen);
        e.normalized = NormalizePath(e.name);
        if (e.normalized.empty())
            return Fail(error, "BSA contains an empty entry name");
        const uint64_t absOffset = dataOffset + relOffset;
        if (absOffset > size || uint64_t(fileSize) > size - absOffset)
            return Fail(error, "BSA entry payload extends past file");
        e.offset = static_cast<uint32_t>(absOffset);
        e.size = fileSize;
        e.hash = LeU64(data + dirEnd + size_t(i) * 8u);
        const std::string key = LookupKey(e.normalized);
        if (lookup.find(key) == lookup.end())
            lookup.emplace(key, entries.size());
        names.push_back(e.name);
        entries.push_back(std::move(e));
    }

    mData.assign(data, data + size);
    mEntries = std::move(entries);
    mNames = std::move(names);
    mLookup = std::move(lookup);
    mLoaded = true;
    return true;
}

bool BsaReader::Contains(const std::string &relativePath) const
{
    if (!mLoaded)
        return false;
    return mLookup.find(LookupKey(relativePath)) != mLookup.end();
}

bool BsaReader::Extract(const std::string &relativePath, std::vector<uint8_t> &out, std::string *error) const
{
    out.clear();
    if (error != nullptr)
        error->clear();
    if (!mLoaded)
        return Fail(error, "BSA is not loaded");
    const auto it = mLookup.find(LookupKey(relativePath));
    if (it == mLookup.end())
        return Fail(error, "BSA entry not found: '" + relativePath + "'");
    const Entry &entry = mEntries[it->second];
    if (uint64_t(entry.offset) + entry.size > mData.size())
        return Fail(error, "BSA entry payload is out of range");
    out.assign(mData.begin() + entry.offset, mData.begin() + entry.offset + entry.size);
    return true;
}

} // namespace openck
