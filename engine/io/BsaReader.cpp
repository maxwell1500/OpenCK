#include "io/BsaReader.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <lz4frame.h>
#include <zlib.h>

namespace openck {
namespace {

constexpr uint32_t kTes3Magic = 0x00000100u;
constexpr uint32_t kBsaMagic = 0x00415342u; // "BSA\0"
constexpr uint32_t kMaxEntries = 1000000u;
constexpr uint64_t kMaxMetadataBytes = 256ull * 1024ull * 1024ull;
constexpr uint32_t kMaxUncompressedBytes = 512u * 1024u * 1024u;

constexpr uint32_t kFlagFolderNames = 0x0001u;
constexpr uint32_t kFlagFileNames = 0x0002u;
constexpr uint32_t kFlagCompressed = 0x0004u;
constexpr uint32_t kFlagXbox = 0x0040u;
constexpr uint32_t kFlagEmbedNames = 0x0100u;
constexpr uint32_t kFileSizeCompressed = 0x40000000u;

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

struct Source {
    std::ifstream file;
    const uint8_t *memory = nullptr;
    uint64_t size = 0;
    bool isMemory = true;

    bool ReadAt(uint64_t offset, void *out, size_t count, std::string &error)
    {
        if (offset > size || uint64_t(count) > size - offset)
            return Fail(error, "BSA metadata extends past input");
        if (count == 0)
            return true;
        if (isMemory) {
            std::memcpy(out, memory + offset, count);
            return true;
        }
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file)
            return Fail(error, "BSA seek failed");
        if (!file.read(reinterpret_cast<char *>(out), static_cast<std::streamsize>(count)))
            return Fail(error, "BSA metadata read failed");
        return true;
    }

    bool ReadVector(uint64_t offset, size_t count, std::vector<uint8_t> &out, std::string &error)
    {
        if (offset > size || uint64_t(count) > size - offset)
            return Fail(error, "BSA metadata extends past input");
        out.resize(count);
        return ReadAt(offset, out.data(), count, error);
    }
};

bool LoadTes3(Source &source, std::vector<BsaReader::Entry> &entries, std::string &error)
{
    uint8_t header[12];
    if (!source.ReadAt(0, header, sizeof(header), error))
        return false;
    if (LeU32(header) != kTes3Magic)
        return Fail(error, "not a TES3 BSA archive");
    const uint32_t dirSize = LeU32(header + 4);
    const uint32_t fileCount = LeU32(header + 8);
    const uint64_t offsetTableBytes = uint64_t(fileCount) * 12u;
    if (fileCount > kMaxEntries || dirSize < offsetTableBytes)
        return Fail(error, "invalid TES3 BSA directory");
    const uint64_t dirEnd = 12ull + dirSize;
    const uint64_t hashEnd = dirEnd + uint64_t(fileCount) * 8u;
    if (dirEnd > source.size || hashEnd > source.size)
        return Fail(error, "TES3 BSA directory or hash table extends past input");
    const uint64_t metaBytes = hashEnd - 12ull;
    if (metaBytes > kMaxMetadataBytes)
        return Fail(error, "TES3 BSA metadata is too large");
    std::vector<uint8_t> meta;
    if (!source.ReadVector(12, static_cast<size_t>(metaBytes), meta, error))
        return false;

    const size_t stringSize = static_cast<size_t>(dirSize - offsetTableBytes);
    const uint8_t *strings = meta.data() + offsetTableBytes;
    const uint8_t *hashes = meta.data() + dirSize;
    const uint64_t dataOffset = hashEnd;
    entries.clear();
    entries.reserve(fileCount);
    for (uint32_t i = 0; i < fileCount; ++i) {
        const uint8_t *entry = meta.data() + size_t(i) * 8u;
        const uint32_t storedSize = LeU32(entry);
        const uint32_t relativeOffset = LeU32(entry + 4);
        const uint32_t nameOffset = LeU32(meta.data() + size_t(fileCount) * 8u + size_t(i) * 4u);
        if (nameOffset >= stringSize)
            return Fail(error, "TES3 BSA name offset is out of range");
        const char *nameBegin = reinterpret_cast<const char *>(strings + nameOffset);
        const void *nul = std::memchr(nameBegin, '\0', stringSize - nameOffset);
        if (nul == nullptr)
            return Fail(error, "TES3 BSA entry name is not NUL-terminated");
        BsaReader::Entry item;
        item.name.assign(nameBegin, static_cast<const char *>(nul) - nameBegin);
        item.normalized = BsaReader::NormalizePath(item.name);
        if (item.normalized.empty())
            return Fail(error, "TES3 BSA contains an empty entry name");
        const uint64_t absolute = dataOffset + relativeOffset;
        if (absolute > source.size || uint64_t(storedSize) > source.size - absolute)
            return Fail(error, "TES3 BSA entry payload extends past input");
        item.offset = absolute;
        item.size = storedSize;
        item.originalSize = storedSize;
        item.hash = LeU64(hashes + size_t(i) * 8u);
        entries.push_back(std::move(item));
    }
    return true;
}

struct FolderSpec {
    uint32_t count = 0;
    uint64_t offset = 0;
};

struct ItemSpec {
    std::string folder;
    uint64_t hash = 0;
    uint64_t offset = 0;
    uint32_t storedSize = 0;
    uint32_t rawSize = 0;
    bool compressed = false;
};

bool LoadV104(Source &source, uint32_t &version, std::vector<BsaReader::Entry> &entries, std::string &error)
{
    uint8_t header[36];
    if (!source.ReadAt(0, header, sizeof(header), error))
        return false;
    if (LeU32(header) != kBsaMagic)
        return Fail(error, "not a BSA v103/v104/v105 archive");
    version = LeU32(header + 4);
    // v103 (Oblivion) shares the 16-byte folder record and inline name tables
    // with v104; only the compression codec differs (both zlib).
    if (version != 103 && version != 104 && version != 105)
        return Fail(error, "unsupported BSA version " + std::to_string(version) + " (expected 103, 104 or 105)");
    const uint32_t folderOffset = LeU32(header + 8);
    const uint32_t flags = LeU32(header + 12);
    const uint32_t folderCount = LeU32(header + 16);
    const uint32_t fileCount = LeU32(header + 20);
    const uint32_t fileNamesLength = LeU32(header + 28);
    if (folderOffset < 36 || folderCount > kMaxEntries || fileCount > kMaxEntries)
        return Fail(error, "invalid BSA directory counts");
    if ((flags & kFlagXbox) != 0)
        return Fail(error, "big-endian Xbox BSA indexes are unsupported");
    if ((flags & kFlagFolderNames) == 0 || (flags & kFlagFileNames) == 0)
        return Fail(error, "BSA index lacks folder/file names needed for extraction");

    const uint64_t folderRecordSize = version == 105 ? 24u : 16u;
    const uint64_t tableBytes = uint64_t(folderCount) * folderRecordSize;
    const uint64_t tableEnd = uint64_t(folderOffset) + tableBytes;
    if (tableBytes > kMaxMetadataBytes || tableEnd > source.size)
        return Fail(error, "BSA folder table extends past input");
    std::vector<uint8_t> table;
    if (!source.ReadVector(folderOffset, static_cast<size_t>(tableBytes), table, error))
        return false;

    std::vector<FolderSpec> folders;
    folders.reserve(folderCount);
    uint64_t countSum = 0;
    for (uint32_t i = 0; i < folderCount; ++i) {
        const uint8_t *record = table.data() + size_t(i) * static_cast<size_t>(folderRecordSize);
        FolderSpec folder;
        folder.count = LeU32(record + 8);
        folder.offset = version == 105 ? LeU64(record + 16) : LeU32(record + 12);
        countSum += folder.count;
        folders.push_back(folder);
    }
    if (countSum != fileCount)
        return Fail(error, "BSA folder file counts do not match header");

    const bool archiveCompresses = (flags & kFlagCompressed) != 0;
    std::vector<ItemSpec> items;
    items.reserve(fileCount);
    uint64_t blocksEnd = tableEnd;
    uint32_t folderRecordsTotal = 0;
    // Bulk-read the contiguous folder+file record section in one call when it fits in kMaxMetadataBytes.
    uint64_t maxBlockEnd = tableEnd;
    for (const FolderSpec &folder : folders) {
        if (folder.offset >= fileNamesLength) {
            const uint64_t bo = uint64_t(folder.offset) - fileNamesLength;
            const uint64_t est = bo + 1u + 256u + uint64_t(folder.count) * 16u;
            if (est > maxBlockEnd)
                maxBlockEnd = est;
        }
    }
    const uint64_t clampedBlockEnd = std::min(maxBlockEnd, source.size);
    std::vector<uint8_t> folderBulk;
    const bool useBulk = (clampedBlockEnd > tableEnd) && (clampedBlockEnd - tableEnd <= kMaxMetadataBytes) &&
                         source.ReadVector(tableEnd, static_cast<size_t>(clampedBlockEnd - tableEnd), folderBulk, error);
    if (!useBulk)
        error.clear();
    auto readFolderRange = [&](uint64_t off, size_t count, std::vector<uint8_t> &dst) -> bool {
        if (useBulk && off >= tableEnd && (off - tableEnd) + count <= folderBulk.size()) {
            const size_t rel = static_cast<size_t>(off - tableEnd);
            dst.assign(folderBulk.data() + rel, folderBulk.data() + rel + count);
            return true;
        }
        return source.ReadVector(off, count, dst, error);
    };
    for (const FolderSpec &folder : folders) {
        if (folder.count > kMaxEntries || uint64_t(folder.count) * 16u > kMaxMetadataBytes)
            return Fail(error, "BSA folder file count is invalid");
        folderRecordsTotal += folder.count;
        if (folderRecordsTotal > kMaxEntries)
            return Fail(error, "BSA folder file counts are invalid");
        if (folder.offset < fileNamesLength)
            return Fail(error, "BSA folder offset is invalid");
        const uint64_t blockOffset = uint64_t(folder.offset) - fileNamesLength;
        if (blockOffset < tableEnd || blockOffset >= source.size)
            return Fail(error, "BSA folder block extends past input");
        uint8_t lengthByte = 0;
        if (useBulk && blockOffset >= tableEnd && (blockOffset - tableEnd) < folderBulk.size()) {
            lengthByte = folderBulk[static_cast<size_t>(blockOffset - tableEnd)];
        } else if (!source.ReadAt(blockOffset, &lengthByte, 1, error)) {
            return false;
        }
        const size_t nameLength = lengthByte;
        if (nameLength == 0 || blockOffset + 1u + nameLength > source.size)
            return Fail(error, "BSA folder name is truncated");
        std::vector<uint8_t> nameBytes;
        if (!readFolderRange(blockOffset + 1, nameLength, nameBytes))
            return false;
        if (nameBytes.back() != 0)
            return Fail(error, "BSA folder name is not NUL-terminated");
        std::string folderName(reinterpret_cast<const char *>(nameBytes.data()), nameLength - 1);
        folderName = BsaReader::NormalizePath(folderName);

        const uint64_t recordsOffset = blockOffset + 1u + nameLength;
        const uint64_t recordsEnd = recordsOffset + uint64_t(folder.count) * 16u;
        if (recordsEnd > source.size)
            return Fail(error, "BSA file records extend past input");
        std::vector<uint8_t> records;
        if (!readFolderRange(recordsOffset, size_t(folder.count) * 16u, records))
            return false;
        for (uint32_t i = 0; i < folder.count; ++i) {
            const uint8_t *record = records.data() + size_t(i) * 16u;
            const uint32_t rawSize = LeU32(record + 8);
            const uint32_t offset = LeU32(record + 12);
            const uint32_t storedSize = rawSize & 0x3fffffffu;
            if (offset > source.size || uint64_t(storedSize) > source.size - offset)
                return Fail(error, "BSA item extends past input");
            ItemSpec item;
            item.folder = folderName;
            item.hash = LeU64(record);
            item.offset = offset;
            item.storedSize = storedSize;
            item.rawSize = rawSize;
            item.compressed = archiveCompresses != ((rawSize & kFileSizeCompressed) != 0);
            items.push_back(std::move(item));
        }
        blocksEnd = std::max(blocksEnd, recordsEnd);
    }

    const uint64_t fileNamesOffset = blocksEnd;
    if (uint64_t(fileNamesLength) > kMaxMetadataBytes || fileNamesOffset + fileNamesLength > source.size)
        return Fail(error, "BSA file-name table extends past input");
    std::vector<uint8_t> nameTable;
    if (!source.ReadVector(fileNamesOffset, fileNamesLength, nameTable, error))
        return false;
    std::vector<std::string> fileNames;
    fileNames.reserve(fileCount);
    size_t start = 0;
    while (start < nameTable.size()) {
        const void *nul = std::memchr(nameTable.data() + start, 0, nameTable.size() - start);
        if (nul == nullptr)
            return Fail(error, "BSA file-name table is not NUL-terminated");
        const size_t end = static_cast<const uint8_t *>(nul) - nameTable.data();
        if (end > start)
            fileNames.emplace_back(reinterpret_cast<const char *>(nameTable.data() + start), end - start);
        start = end + 1;
    }
    if (fileNames.size() != fileCount)
        return Fail(error, "BSA file-name table count does not match header");

    const uint64_t dataStart = fileNamesOffset + fileNamesLength;
    entries.clear();
    entries.reserve(fileCount);
    for (uint32_t i = 0; i < fileCount; ++i) {
        const ItemSpec &item = items[i];
        if (item.offset < dataStart)
            return Fail(error, "BSA item overlaps archive tables");
        BsaReader::Entry entry;
        entry.name = item.folder.empty() ? fileNames[i] : item.folder + "\\" + fileNames[i];
        entry.normalized = BsaReader::NormalizePath(entry.name);
        if (entry.normalized.empty())
            return Fail(error, "BSA contains an empty entry name");
        entry.offset = item.offset;
        entry.size = item.storedSize;
        entry.originalSize = item.storedSize;
        entry.hash = item.hash;
        entry.compressed = item.compressed;
        entry.embedFileName = (version == 104 || version == 105) && (flags & kFlagEmbedNames) != 0;
        entries.push_back(std::move(entry));
    }
    return true;
}

} // namespace

std::string BsaReader::NormalizePath(const std::string &path)
{
    std::string out;
    out.reserve(path.size());
    bool lastSlash = true;
    for (char ch : path) {
        char c = ch == '\\' ? '/' : ch;
        if (c == '/') {
            if (lastSlash)
                continue;
            lastSlash = true;
            out.push_back(c);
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
    name = Lower(name);
    uint32_t low = 0;
    uint32_t high = 0;
    uint32_t off = 0;
    size_t i = 0;
    const size_t half = name.size() >> 1;
    for (; i < half; ++i) {
        low ^= static_cast<uint32_t>(static_cast<unsigned char>(name[i])) << (off & 0x1fu);
        off += 8;
    }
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

uint64_t BsaReader::HashSSEPath(const std::string &path, bool folder)
{
    std::string name = NormalizePath(path);
    name = Lower(name);
    for (char &ch : name) {
        if (ch == '/')
            ch = '\\';
    }
    if (folder) {
        while (!name.empty() && name.back() == '\\')
            name.pop_back();
    }
    std::string stem = name;
    std::string extension;
    if (!folder) {
        const size_t slash = name.find_last_of('\\');
        const size_t dot = name.find_last_of('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            stem = name.substr(0, dot);
            extension = name.substr(dot);
        }
    }
    if (stem.empty())
        return 0;
    const auto at = [&stem](size_t index) -> uint32_t {
        return static_cast<unsigned char>(stem[index]);
    };
    uint64_t result = at(stem.size() - 1);
    if (stem.size() >= 3)
        result |= uint64_t(at(stem.size() - 2)) << 8;
    result |= uint64_t(stem.size()) << 16;
    result |= uint64_t(at(0)) << 24;
    if (stem.size() >= 4) {
        uint32_t hash = 0;
        for (size_t i = 1; i + 2 < stem.size(); ++i)
            hash = hash * 0x1003fu + at(i);
        result += uint64_t(hash) << 32;
    }
    if (!extension.empty()) {
        if (extension == ".kf")
            result |= 0x80u;
        else if (extension == ".nif")
            result |= 0x8000u;
        else if (extension == ".dds")
            result |= 0x8080u;
        else if (extension == ".wav")
            result |= 0x80000000u;
        uint32_t hash = 0;
        for (unsigned char ch : extension)
            hash = hash * 0x1003fu + ch;
        result += uint64_t(hash) << 32;
    }
    return result;
}

void BsaReader::SetEntries(std::vector<Entry> entries)
{
    mEntries = std::move(entries);
    mNames.clear();
    mLookup.clear();
    mNames.reserve(mEntries.size());
    mLookup.reserve(mEntries.size());
    for (size_t i = 0; i < mEntries.size(); ++i) {
        mNames.push_back(mEntries[i].name);
        const std::string key = LookupKey(mEntries[i].normalized);
        if (mLookup.find(key) == mLookup.end())
            mLookup.emplace(key, i);
    }
}

void BsaReader::Clear()
{
    mData.clear();
    mPath.clear();
    mFileSize = 0;
    mFileBacked = false;
    mEntries.clear();
    mNames.clear();
    mLookup.clear();
    mLoaded = false;
    mFormat = 0;
}

bool BsaReader::LoadFile(const std::string &path, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(err, "cannot open BSA '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0)
        return Fail(err, "BSA is empty");
    file.seekg(0, std::ios::beg);
    Source source;
    source.file = std::move(file);
    source.isMemory = false;
    source.size = static_cast<uint64_t>(length);
    uint8_t magicBytes[4];
    if (!source.ReadAt(0, magicBytes, sizeof(magicBytes), err))
        return false;
    const uint32_t magic = LeU32(magicBytes);
    std::vector<Entry> entries;
    uint32_t format = 0;
    if (magic == kTes3Magic) {
        if (!LoadTes3(source, entries, err))
            return false;
        format = 256;
    } else if (magic == kBsaMagic) {
        if (!LoadV104(source, format, entries, err))
            return false;
    } else {
        return Fail(err, "unknown BSA magic");
    }
    mPath = path;
    mFileSize = source.size;
    mFileBacked = true;
    mFormat = format;
    SetEntries(std::move(entries));
    mLoaded = true;
    return true;
}

bool BsaReader::LoadMemory(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    if (data == nullptr || size < 12)
        return Fail(err, "BSA input is empty or truncated");
    Source source;
    source.isMemory = true;
    source.memory = data;
    source.size = size;
    const uint32_t magic = LeU32(data);
    std::vector<Entry> entries;
    uint32_t format = 0;
    if (magic == kTes3Magic) {
        if (!LoadTes3(source, entries, err))
            return false;
        format = 256;
    } else if (magic == kBsaMagic) {
        if (!LoadV104(source, format, entries, err))
            return false;
    } else {
        return Fail(err, "unknown BSA magic");
    }
    mData.assign(data, data + size);
    mFileSize = size;
    mFormat = format;
    SetEntries(std::move(entries));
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
    std::string localError;
    std::string &err = error != nullptr ? *error : localError;
    if (!mLoaded)
        return Fail(err, "BSA is not loaded");
    const auto it = mLookup.find(LookupKey(relativePath));
    if (it == mLookup.end())
        return Fail(err, "BSA entry not found: '" + relativePath + "'");
    const Entry &entry = mEntries[it->second];
    if (entry.offset > mFileSize || entry.size > mFileSize - entry.offset)
        return Fail(err, "BSA entry is out of range");
    std::vector<uint8_t> stored(static_cast<size_t>(entry.size));
    if (mFileBacked) {
        std::ifstream file(std::filesystem::u8path(mPath), std::ios::binary);
        if (!file)
            return Fail(err, "cannot reopen BSA '" + mPath + "'");
        file.seekg(static_cast<std::streamoff>(entry.offset), std::ios::beg);
        if (!file || (entry.size > 0 && !file.read(reinterpret_cast<char *>(stored.data()),
                                                    static_cast<std::streamsize>(entry.size))))
            return Fail(err, "failed to read BSA entry '" + relativePath + "'");
    } else {
        if (entry.offset + entry.size > mData.size())
            return Fail(err, "BSA entry is out of range");
        if (entry.size > 0)
            std::memcpy(stored.data(), mData.data() + entry.offset, static_cast<size_t>(entry.size));
    }

    size_t prefix = 0;
    if (entry.embedFileName) {
        if (stored.empty())
            return Fail(err, "BSA embedded filename is truncated");
        const size_t nameLength = stored[0];
        if (nameLength > stored.size() - 1u)
            return Fail(err, "BSA embedded filename is truncated");
        prefix = 1u + nameLength;
    }
    if (!entry.compressed) {
        out.assign(stored.begin() + static_cast<std::ptrdiff_t>(prefix), stored.end());
        return true;
    }
    if (stored.size() - prefix < 4u)
        return Fail(err, "BSA compressed entry lacks a size prefix");
    const uint32_t expected = LeU32(stored.data() + prefix);
    if (expected > kMaxUncompressedBytes)
        return Fail(err, "BSA uncompressed size is implausible");
    const uint8_t *body = stored.data() + prefix + 4u;
    const size_t bodySize = stored.size() - prefix - 4u;

    if (mFormat == 105) {
        LZ4F_dctx *context = nullptr;
        if (LZ4F_isError(LZ4F_createDecompressionContext(&context, LZ4F_VERSION)))
            return Fail(err, "cannot create LZ4 decoder");
        std::vector<uint8_t> decoded;
        decoded.reserve(expected);
        size_t sourcePos = 0;
        bool frameDone = false;
        uint8_t buffer[65536];
        while (sourcePos < bodySize) {
            size_t produced = sizeof(buffer);
            size_t consumed = bodySize - sourcePos;
            const size_t result = LZ4F_decompress(context, buffer, &produced, body + sourcePos, &consumed, nullptr);
            if (LZ4F_isError(result)) {
                LZ4F_freeDecompressionContext(context);
                return Fail(err, "invalid LZ4 frame");
            }
            sourcePos += consumed;
            if (produced > uint64_t(expected) - decoded.size()) {
                LZ4F_freeDecompressionContext(context);
                return Fail(err, "LZ4 uncompressed size mismatch");
            }
            decoded.insert(decoded.end(), buffer, buffer + produced);
            if (result == 0) {
                frameDone = true;
                break;
            }
            if (consumed == 0 && produced == 0) {
                LZ4F_freeDecompressionContext(context);
                return Fail(err, "truncated LZ4 frame");
            }
        }
        LZ4F_freeDecompressionContext(context);
        if (!frameDone)
            return Fail(err, "truncated LZ4 frame");
        if (sourcePos != bodySize)
            return Fail(err, "trailing bytes after LZ4 frame");
        if (decoded.size() != expected)
            return Fail(err, "LZ4 uncompressed size mismatch");
        out = std::move(decoded);
        return true;
    }
    if (mFormat == 104 || mFormat == 103) {
        std::vector<uint8_t> decoded(expected > 0 ? expected : 1u);
        uLongf destination = expected;
        const int result = uncompress(reinterpret_cast<Bytef *>(decoded.data()), &destination,
                                      reinterpret_cast<const Bytef *>(body), static_cast<uLong>(bodySize));
        if (result != Z_OK || destination != expected)
            return Fail(err, "invalid zlib BSA stream");
        decoded.resize(expected);
        out = std::move(decoded);
        return true;
    }
    return Fail(err, "unknown BSA compression version");
}

} // namespace openck
