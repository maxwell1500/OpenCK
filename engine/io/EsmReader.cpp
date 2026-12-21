#include "io/EsmReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace openck {
namespace {

constexpr size_t kRecordHeaderSize = 24;
constexpr uint32_t kRecordFlagCompressed = 0x00040000u;
constexpr int kMaxGroupDepth = 16;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint16_t LeU16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }

float LeF32(const uint8_t *p)
{
    const uint32_t raw = LeU32(p);
    float v = 0.0f;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

bool IsSupportedObjectType(const std::string &type)
{
    return type == "STAT" || type == "NPC_" || type == "DOOR" || type == "CONT" || type == "WEAP" || type == "ARMO" ||
           type == "ALCH" || type == "AMMO";
}

std::string ZString(const uint8_t *data, size_t size)
{
    size_t len = 0;
    while (len < size && data[len] != 0)
        ++len;
    return std::string(reinterpret_cast<const char *>(data), len);
}

struct ParsedSubrecords {
    std::string editorId;
    std::string fullName;
    std::string modelPath;
    uint32_t name = 0;
    bool hasName = false;
    const uint8_t *data = nullptr;
    size_t dataSize = 0;
    const uint8_t *xtel = nullptr;
    size_t xtelSize = 0;
};

bool ParseSubrecords(const uint8_t *payload, size_t payloadSize, ParsedSubrecords &out, std::string &error)
{
    size_t pos = 0;
    while (pos + 6 <= payloadSize) {
        const char *type = reinterpret_cast<const char *>(payload + pos);
        const uint16_t size = LeU16(payload + pos + 4);
        pos += 6;
        if (pos + size > payloadSize)
            return Fail(error, "subrecord extends past record payload");
        const uint8_t *body = payload + pos;
        if (std::memcmp(type, "EDID", 4) == 0) {
            out.editorId = ZString(body, size);
        } else if (std::memcmp(type, "FULL", 4) == 0) {
            out.fullName = ZString(body, size);
        } else if (std::memcmp(type, "MODL", 4) == 0) {
            out.modelPath = ZString(body, size);
        } else if (std::memcmp(type, "NAME", 4) == 0 && size >= 4) {
            out.name = LeU32(body);
            out.hasName = true;
        } else if (std::memcmp(type, "DATA", 4) == 0) {
            out.data = body;
            out.dataSize = size;
        } else if (std::memcmp(type, "XTEL", 4) == 0) {
            out.xtel = body;
            out.xtelSize = size;
        }
        pos += size;
    }
    if (pos != payloadSize)
        return Fail(error, "trailing bytes in record subrecords");
    return true;
}

struct Parser {
    const uint8_t *data = nullptr;
    size_t size = 0;
    EsmPlugin &out;

    bool ParseRecord(const uint8_t *payload, size_t payloadSize, const std::string &type, uint32_t flags,
                     uint32_t formId, uint32_t cellFormId, std::string &error)
    {
        if (flags & kRecordFlagCompressed)
            return Fail(error, "compressed ESM records are unsupported (record " + type + ")");
        const bool isCell = type == "CELL";
        const bool isRefr = type == "REFR";
        const bool isObject = IsSupportedObjectType(type);
        if (!isCell && !isRefr && !isObject)
            return true;

        ParsedSubrecords sub;
        if (!ParseSubrecords(payload, payloadSize, sub, error)) {
            error = type + ": " + error;
            return false;
        }
        if (isCell) {
            EsmCell cell;
            cell.formId = formId;
            cell.editorId = sub.editorId;
            cell.fullName = sub.fullName;
            if (sub.data != nullptr && sub.dataSize >= 1)
                cell.flags = sub.data[0];
            out.cells.push_back(std::move(cell));
            return true;
        }
        if (isRefr) {
            if (cellFormId == 0) {
                // REFR outside any parsed cell: not part of the minimal scene.
                return true;
            }
            EsmCell *cell = nullptr;
            for (EsmCell &c : out.cells) {
                if (c.formId == cellFormId) {
                    cell = &c;
                    break;
                }
            }
            if (cell == nullptr)
                return Fail(error, "REFR references unknown parent cell");
            EsmRef ref;
            ref.formId = formId;
            ref.editorId = sub.editorId;
            if (!sub.hasName)
                return Fail(error, "REFR missing NAME base reference");
            ref.baseFormId = sub.name;
            if (sub.data == nullptr || sub.dataSize < 24)
                return Fail(error, "REFR DATA must contain position and rotation (24 bytes)");
            ref.position = {LeF32(sub.data), LeF32(sub.data + 4), LeF32(sub.data + 8)};
            ref.rotation = {LeF32(sub.data + 12), LeF32(sub.data + 16), LeF32(sub.data + 20)};
            if (!std::isfinite(ref.position.x) || !std::isfinite(ref.position.y) || !std::isfinite(ref.position.z) ||
                !std::isfinite(ref.rotation.x) || !std::isfinite(ref.rotation.y) || !std::isfinite(ref.rotation.z))
                return Fail(error, "REFR DATA has non-finite transform");
            if (sub.xtel != nullptr && sub.xtelSize >= 28) {
                ref.hasXtel = true;
                ref.xtelDoorRef = LeU32(sub.xtel);
                ref.xtelPosition = {LeF32(sub.xtel + 4), LeF32(sub.xtel + 8), LeF32(sub.xtel + 12)};
                ref.xtelRotation = {LeF32(sub.xtel + 16), LeF32(sub.xtel + 20), LeF32(sub.xtel + 24)};
            }
            cell->refs.push_back(std::move(ref));
            return true;
        }
        EsmObject obj;
        obj.formId = formId;
        obj.type = type;
        obj.editorId = sub.editorId;
        obj.fullName = sub.fullName;
        obj.modelPath = sub.modelPath;
        out.objectIndex[formId] = out.objects.size();
        out.objects.push_back(std::move(obj));
        return true;
    }

    bool WalkRange(size_t start, size_t end, uint32_t cellContext, bool insideCellGroup, int depth, std::string &error)
    {
        if (depth > kMaxGroupDepth)
            return Fail(error, "ESM group nesting exceeds depth limit");
        size_t pos = start;
        uint32_t activeCell = cellContext;
        while (pos + kRecordHeaderSize <= end) {
            const char *typePtr = reinterpret_cast<const char *>(data + pos);
            const uint32_t dataSize = LeU32(data + pos + 4);
            const uint32_t flags = LeU32(data + pos + 8);
            const uint32_t formId = LeU32(data + pos + 12);
            if (std::memcmp(typePtr, "GRUP", 4) == 0) {
                if (dataSize < kRecordHeaderSize || pos + dataSize > end)
                    return Fail(error, "GRUP extends past its container");
                const uint8_t *labelBytes = data + pos + 8;
                const int32_t groupType = static_cast<int32_t>(LeU32(data + pos + 12));
                uint32_t childCell = activeCell;
                if (groupType == 6) {
                    const uint32_t labelId = LeU32(labelBytes);
                    for (const EsmCell &c : out.cells) {
                        if (c.formId == labelId) {
                            childCell = labelId;
                            break;
                        }
                    }
                } else if (insideCellGroup) {
                    const uint32_t labelId = LeU32(labelBytes);
                    for (const EsmCell &c : out.cells) {
                        if (c.formId == labelId) {
                            childCell = labelId;
                            break;
                        }
                    }
                }
                const bool childIsCellGroup =
                    std::memcmp(labelBytes, "CELL", 4) == 0 && groupType == 0;
                if (!WalkRange(pos + kRecordHeaderSize, pos + dataSize, childCell, childIsCellGroup, depth + 1, error))
                    return false;
                pos += dataSize;
                continue;
            }
            if (pos + kRecordHeaderSize + dataSize > end)
                return Fail(error, "record extends past its container");

            const std::string type(typePtr, 4);
            if (type == "CELL") {
                if (!ParseRecord(data + pos + kRecordHeaderSize, dataSize, type, flags, formId, 0, error))
                    return false;
                activeCell = formId;
            } else if (type == "REFR") {
                if (!ParseRecord(data + pos + kRecordHeaderSize, dataSize, type, flags, formId, activeCell, error))
                    return false;
            } else if (IsSupportedObjectType(type)) {
                if (!ParseRecord(data + pos + kRecordHeaderSize, dataSize, type, flags, formId, activeCell, error))
                    return false;
            }
            pos += kRecordHeaderSize + dataSize;
        }
        if (pos != end)
            return Fail(error, "trailing bytes in ESM container");
        return true;
    }
};

} // namespace

const EsmObject *EsmPlugin::FindObject(uint32_t formId) const
{
    auto it = objectIndex.find(formId);
    if (it == objectIndex.end())
        return nullptr;
    return &objects[it->second];
}

const EsmCell *EsmPlugin::FindCell(const std::string &editorId) const
{
    for (const EsmCell &c : cells) {
        if (c.editorId == editorId)
            return &c;
    }
    for (const EsmCell &c : cells) {
        if (c.editorId.size() == editorId.size() &&
            std::equal(c.editorId.begin(), c.editorId.end(), editorId.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            }))
            return &c;
    }
    return nullptr;
}

bool EsmReader::Parse(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error)
{
    out = EsmPlugin{};
    error.clear();
    if (data == nullptr || size < kRecordHeaderSize)
        return Fail(error, "empty or truncated ESM file");
    if (std::memcmp(data, "TES4", 4) != 0)
        return Fail(error, "not a TES4 plugin (missing TES4 header)");
    const uint32_t headerSize = LeU32(data + 4);
    if (size_t(kRecordHeaderSize) + headerSize > size)
        return Fail(error, "truncated TES4 header");
    // The header record payload itself (HEDR, CNAM, ...) is not needed for cells.

    Parser parser{data, size, out};
    if (!parser.WalkRange(kRecordHeaderSize + headerSize, size, 0, false, 0, error))
        return false;
    if (out.cells.empty())
        return Fail(error, "ESM contains no CELL records");
    return true;
}

bool EsmReader::LoadFile(const std::string &path, EsmPlugin &out, std::string &error)
{
    out = EsmPlugin{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open ESM '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 512ll * 1024ll * 1024ll)
        return Fail(error, "ESM '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return Fail(error, "failed to read ESM '" + path + "'");
    if (!Parse(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

} // namespace openck
