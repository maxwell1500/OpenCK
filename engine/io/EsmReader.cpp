#include "io/EsmReader.hpp"
#include "io/BethReflection.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

#include <zlib.h>

namespace openck {
namespace {

constexpr uint16_t kTes4RecordHeaderSize = 24;
constexpr uint16_t kTes4OblivionRecordHeaderSize = 20;
constexpr uint32_t kRecordFlagCompressed = 0x00040000u;
constexpr int kMaxGroupDepth = 16;
constexpr uint32_t kMaxKnownRecordBytes = 256u * 1024u * 1024u;

// TES3 MGEF MEDT stores only modifiable flags (spellmaking/enchanting/negative light); the
// remaining effect flags are fixed per effect index (same table as the original engine).
constexpr int kHardcodedMgefFlagCount = 143;
constexpr int32_t kHardcodedMgefFlags[kHardcodedMgefFlagCount] = {
    0x11c8, 0x11c0, 0x11c8, 0x11e0, 0x11e0, 0x11e0, 0x11e0, 0x11d0, 0x11c0, 0x11c0, 0x11e0, 0x11c0, 0x11184, 0x11184,
    0x1f0,  0x1f0,  0x1f0,  0x11d2, 0x11f0, 0x11d0, 0x11d0, 0x11d1, 0x1d2,  0x1f0,  0x1d0,   0x1d0,   0x1d1,   0x1f0,
    0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x11d0, 0x1d0,  0x1d0,   0x11c8,  0x31c0,  0x11c0,
    0x11c0, 0x11c0, 0x1180, 0x11d8, 0x11d8, 0x11d0, 0x11d0, 0x11180, 0x11180, 0x11180, 0x11180, 0x11180, 0x11180,
    0x11180, 0x11180, 0x11c4, 0x111b8, 0x1040, 0x104c, 0x104c, 0x104c, 0x104c, 0x1040, 0x1040, 0x1040, 0x11c0, 0x11c0,
    0x1cc,  0x1cc,  0x1cc,  0x1cc,  0x1cc,  0x1c2,  0x1c0,  0x1c0,  0x1c0,  0x1c1,  0x11c2,  0x11c0,  0x11c0,  0x11c0,
    0x11c1, 0x11c0, 0x21192, 0x20190, 0x20190, 0x20190, 0x21191, 0x11c0, 0x11c0, 0x11c0, 0x11c0, 0x11c0, 0x11c0,
    0x11c0, 0x11c0, 0x11c0, 0x11c0, 0x1c0,  0x11190, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048,
    0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x9048, 0x11c0, 0x1180, 0x1180, 0x5048, 0x5048, 0x5048, 0x5048,
    0x5048, 0x5048, 0x1188, 0x5048, 0x5048, 0x5048, 0x5048, 0x5048, 0x1048, 0x104c, 0x1048, 0x40,   0x11c8, 0x1048,
    0x1048, 0x1048, 0x1048, 0x1048, 0x1048,
};

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

uint32_t LeU32(const uint8_t *p);

bool InflatePayload(const uint8_t *payload, size_t payloadSize, std::vector<uint8_t> &out, std::string &error)
{
    constexpr uint32_t kMaxInflatedBytes = 256u * 1024u * 1024u;
    if (payloadSize < 4)
        return Fail(error, "truncated compressed ESM payload");
    const uint32_t expected = LeU32(payload);
    if (expected > kMaxInflatedBytes)
        return Fail(error, "compressed ESM payload size is implausible");
    z_stream stream{};
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<uint8_t *>(payload + 4));
    stream.avail_in = static_cast<uInt>(payloadSize - 4);
    if (inflateInit(&stream) != Z_OK)
        return Fail(error, "cannot initialize zlib decoder");
    std::vector<uint8_t> decoded;
    decoded.reserve(std::min<size_t>(expected, payloadSize * 4u + 1024u));
    uint8_t buffer[65536];
    int result = Z_OK;
    for (;;) {
        stream.next_out = buffer;
        stream.avail_out = sizeof(buffer);
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END) {
            inflateEnd(&stream);
            return Fail(error, "invalid or truncated zlib ESM stream");
        }
        const size_t produced = sizeof(buffer) - stream.avail_out;
        if (produced > uint64_t(expected) - decoded.size()) {
            inflateEnd(&stream);
            return Fail(error, "zlib ESM uncompressed size mismatch");
        }
        decoded.insert(decoded.end(), buffer, buffer + produced);
        if (result == Z_STREAM_END)
            break;
        if (produced == 0 && stream.avail_in == 0) {
            inflateEnd(&stream);
            return Fail(error, "truncated zlib ESM stream");
        }
    }
    const bool trailing = stream.avail_in != 0;
    inflateEnd(&stream);
    if (trailing)
        return Fail(error, "trailing bytes in compressed ESM payload");
    if (decoded.size() != expected)
        return Fail(error, "zlib ESM uncompressed size mismatch");
    out = std::move(decoded);
    return true;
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

int32_t LeI32(const uint8_t *p) { return static_cast<int32_t>(LeU32(p)); }

bool LooksLikeCompressedPayload(const uint8_t *payload, size_t size)
{
    if (payload == nullptr || size < 6)
        return false;
    const uint32_t expected = LeU32(payload);
    if (expected == 0 || expected > 256u * 1024u * 1024u)
        return false;
    const uint8_t cmf = payload[4];
    const uint8_t flg = payload[5];
    if (cmf != 0x78)
        return false;
    if ((uint32_t(cmf) * 256u + flg) % 31u != 0)
        return false;
    return (flg & 0x20u) == 0;
}

// Single TES4 header-flag reader shared by overlay slot assignment, plugin-kind probes
// and load-order discovery. Returns 0 for unreadable/non-TES4 files.
uint32_t ReadTes4HeaderFlags(const std::string &path)
{
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) return 0u;
    char magic[4] = {0, 0, 0, 0};
    if (!f.read(magic, 4) || std::memcmp(magic, "TES4", 4) != 0) return 0u;
    uint32_t size = 0, flags = 0;
    if (!f.read(reinterpret_cast<char *>(&size), 4)) return 0u;
    if (!f.read(reinterpret_cast<char *>(&flags), 4)) return 0u;
    return flags;
}

// Oblivion (TES4 v1.0) sets the 0x40000 record flag for unrelated reasons on
// many records, so only treat it as zlib compression when a valid zlib header
// follows the size prefix.
uint32_t EffectiveTes4Flags(uint32_t flags, bool header20, const uint8_t *payload, size_t payloadSize)
{
    if (!header20 || (flags & kRecordFlagCompressed) == 0)
        return flags;
    if (LooksLikeCompressedPayload(payload, payloadSize))
        return flags;
    return flags & ~kRecordFlagCompressed;
}

bool LooksLikeTes4BlockStart(const uint8_t *data, size_t availSize, uint64_t offset)
{
    if (offset > availSize || availSize - offset < 8)
        return false;
    for (int i = 0; i < 4; ++i) {
        const unsigned char ch = data[offset + static_cast<size_t>(i)];
        const bool tagChar = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
        if (!tagChar)
            return false;
    }
    const uint32_t blockSize = LeU32(data + offset + 4);
    return blockSize <= 0x0fffffffu && uint64_t(blockSize) <= availSize - offset;
}

// Detects the TES4 record header size (20 bytes for Oblivion, 24 bytes for
// FO3/FNV/Skyrim+) and extracts the header record's formVersion and HEDR
// version from the first record. availSize only needs to cover the header
// record plus a few bytes of the following block.
bool DetectTes4HeaderLayout(const uint8_t *data, size_t availSize, size_t &headerSize, uint16_t &formVersion,
                            float &hedrVersion)
{
    if (data == nullptr || availSize < 20)
        return false;
    const uint32_t recSize = LeU32(data + 4);
    const uint64_t shortNext = 20ull + recSize;
    const uint64_t longNext = 24ull + recSize;
    const bool shortOk = LooksLikeTes4BlockStart(data, availSize, shortNext);
    const bool longOk = LooksLikeTes4BlockStart(data, availSize, longNext);
    const bool shortHedr = availSize >= 24 && std::memcmp(data + 20, "HEDR", 4) == 0;
    if (shortOk && !longOk)
        headerSize = kTes4OblivionRecordHeaderSize;
    else if (longOk && !shortOk)
        headerSize = kTes4RecordHeaderSize;
    else
        headerSize = shortHedr ? kTes4OblivionRecordHeaderSize : kTes4RecordHeaderSize;
    formVersion = (headerSize == kTes4RecordHeaderSize && availSize >= 22) ? LeU16(data + 20) : 0;
    hedrVersion = 0.0f;
    uint64_t pos = headerSize;
    const uint64_t payloadEnd = std::min<uint64_t>(availSize, pos + recSize);
    while (pos + 6 <= payloadEnd) {
        const uint8_t *sh = data + pos;
        uint32_t subSize = LeU16(sh + 4);
        pos += 6;
        if (std::memcmp(sh, "XXXX", 4) == 0) {
            if (subSize != 4 || pos + 4 > payloadEnd)
                break;
            subSize = LeU32(data + pos);
            pos += 4;
            if (pos + 6 > payloadEnd)
                break;
            sh = data + pos;
            if (LeU16(sh + 4) != 0)
                break;
            pos += 6;
        }
        if (uint64_t(subSize) > payloadEnd - pos)
            break;
        if (std::memcmp(sh, "HEDR", 4) == 0 && subSize >= 4)
            hedrVersion = LeF32(data + pos);
        pos += subSize;
    }
    return true;
}

EsmPlugin::Format ClassifyTes4Format(size_t headerSize, uint16_t formVersion, float hedrVersion)
{
    if (headerSize == kTes4OblivionRecordHeaderSize)
        return EsmPlugin::Oblivion;
    // Starfield uses formVersion >= 500 (e.g. 556+, HEDR 0.96).
    if (formVersion >= 500)
        return EsmPlugin::Starfield;
    // Fallout 76 uses formVersion 190..499 (e.g. 193..208).
    if (formVersion >= 190 && formVersion < 500)
        return EsmPlugin::Fallout76;
    // Fallout 4 uses formVersion 120..189 (typically 131, HEDR 0.95).
    if (formVersion >= 120 && formVersion < 190)
        return EsmPlugin::Fallout4;
    if (formVersion >= 44)
        return EsmPlugin::SkyrimSE;
    // Retail Skyrim LE uses formVersion 40..43 (HEDR 0.94).
    if (formVersion >= 40 && formVersion <= 43)
        return EsmPlugin::SkyrimLE;
    if (hedrVersion >= 1.6f)
        return EsmPlugin::SkyrimLE;
    if (hedrVersion >= 1.2f)
        return EsmPlugin::FalloutNewVegas;
    if (hedrVersion >= 0.955f && hedrVersion < 0.965f)
        return EsmPlugin::Starfield;
    if (hedrVersion >= 0.945f && hedrVersion < 0.955f)
        return EsmPlugin::Fallout4;
    if (hedrVersion >= 0.9f)
        return EsmPlugin::Fallout3;
    if (hedrVersion >= 0.7f)
        return EsmPlugin::Oblivion;
    return EsmPlugin::SkyrimSE;
}

bool IsSupportedObjectType(const std::string &type)
{
    return type == "STAT" || type == "NPC_" || type == "DOOR" || type == "CONT" || type == "WEAP" || type == "ARMO" ||
           type == "ALCH" || type == "AMMO" || type == "MISC" || type == "BOOK" || type == "INGR" || type == "LIGH" ||
           type == "ACTI" || type == "CLOT" || type == "APPA" || type == "LOCK" || type == "PROB" || type == "REPA" ||
           type == "CREA" || type == "RACE" || type == "CLAS" || type == "SKIL" || type == "FACT" || type == "SPEL" ||
           type == "ENCH" || type == "MGEF" || type == "REGN" || type == "BSGN" || type == "GLOB" || type == "GMST" ||
           type == "LEVI" || type == "LEVC" || type == "PGRD" || type == "SNDG" || type == "SOUN" ||
           type == "CSTY";
}

bool IsTes3ObjectType(const std::string &type) { return IsSupportedObjectType(type); }

bool IsTes4ObjectType(const std::string &type)
{
    if (IsSupportedObjectType(type))
        return true;
    static const char *const extra[] = {
        "ACHI", "ACHR", "ACBS", "ARTO", "ASPC", "ASTP", "AWPM", "CUIS", "ESHP", "EXPB",
        "FLTS", "HAZD", "IDLM", "KEYM", "LVLN", "LVLQ", "LVLI", "MACT", "MSWP", "PAPF", "RFCT",
        "SCEN", "TACT", "WRLD", "NAVI", "CLMT", "RGDL", "DOBJ", "EQUP", "MSTT", "FURN",
        "FLOR", "TREE", "SLGM", "SCRL", "PROJ", "ARMA", "HDPT", "OTFT", "PACK",
        "QUST", "SCPT", "CLFM", "WTHR", "WTHS", "IMGS", "IMAD", "WATR", "LGTM", "GRAS", "SNDR",
        "SNCT", "MUSC", "MUST", "FLST", "KYWD", "SHOU", "PERK", "DLBR", "DLVW",
        "MESG", "VOLI", "LENS", "GDRY", "FOGV", "ATMO", "BIOM", "PNDT", "STDT",
        "SUNP", "PDCL", "MATO", "GBFM", "PKIN", "AVIF",
    };
    for (const char *tag : extra) {
        if (type == tag)
            return true;
    }
    return false;
}

std::string LowerAscii(std::string s)
{
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string ZString(const uint8_t *data, size_t size)
{
    size_t len = 0;
    while (len < size && data[len] != 0)
        ++len;
    return std::string(reinterpret_cast<const char *>(data), len);
}

uint64_t LandKey(int32_t gridX, int32_t gridY)
{
    return (uint64_t(static_cast<uint32_t>(gridX)) << 32) | uint64_t(static_cast<uint32_t>(gridY));
}

uint64_t Tes4LandKey(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY)
{
    return (uint64_t(worldspaceFormId) << 32) | (uint64_t(uint16_t(gridX)) << 16) | uint64_t(uint16_t(gridY));
}

void FinalizeTes4LandTexturePaths(EsmPlugin &plugin)
{
    for (EsmLandTexture &ltex : plugin.landTextures) {
        if (!ltex.texturePath.empty() || ltex.textureSetFormId == 0)
            continue;
        const auto it = plugin.textureSetPaths.find(ltex.textureSetFormId);
        if (it != plugin.textureSetPaths.end())
            ltex.texturePath = it->second;
    }
}

void FinalizeTes4ReferenceIndex(EsmPlugin &plugin)
{
    plugin.refIndex.clear();
    for (size_t ci = 0; ci < plugin.cells.size(); ++ci) {
        const std::vector<EsmRef> &refs = plugin.cells[ci].refs;
        for (size_t ri = 0; ri < refs.size(); ++ri) {
            if (refs[ri].formId != 0)
                plugin.refIndex.emplace(refs[ri].formId, std::make_pair(ci, ri));
        }
    }
}

bool IndexTes3Land(const uint8_t *payload, size_t size, int32_t &gridX, int32_t &gridY, std::string &error)
{
    bool sawIntv = false;
    size_t sp = 0;
    while (sp + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(payload + sp);
        const uint32_t subSize = LeU32(payload + sp + 4);
        sp += 8;
        if (size_t(subSize) > size - sp)
            return Fail(error, "TES3 LAND subrecord extends past record");
        const uint8_t *body = payload + sp;
        sp += subSize;
        if (std::memcmp(tag, "INTV", 4) == 0) {
            if (subSize < 8)
                return Fail(error, "truncated TES3 LAND INTV subrecord");
            gridX = static_cast<int32_t>(LeU32(body));
            gridY = static_cast<int32_t>(LeU32(body + 4));
            sawIntv = true;
        }
    }
    if (sp != size)
        return Fail(error, "trailing bytes in TES3 LAND record");
    if (!sawIntv)
        return Fail(error, "TES3 LAND record is missing INTV");
    return true;
}

bool ParseDialogueConditionRule(const std::string &rule, EsmDialogueCondition &cond)
{
    cond = EsmDialogueCondition{};
    cond.rule = rule;
    cond.valid = false;
    if (rule.size() < 5)
        return false;
    const char fn = rule[1];
    cond.function = fn;
    cond.comparison = rule[4];
    cond.variable = rule.substr(5);
    bool ok = true;
    if (rule[0] >= '0' && rule[0] <= '9')
        cond.index = static_cast<uint8_t>(rule[0] - '0');
    else
        ok = false;
    if (fn == '1') {
        if (rule[2] >= '0' && rule[2] <= '9' && rule[3] >= '0' && rule[3] <= '9')
            cond.functionNumber = (rule[2] - '0') * 10 + (rule[3] - '0');
        else
            ok = false;
    } else if ((fn >= '2' && fn <= '9') || (fn >= 'A' && fn <= 'C')) {
        cond.valueType = rule[2];
        if (rule[3] != 'X')
            ok = false;
        if (fn == '2' || fn == '3' || fn == 'C') {
            if (rule[2] != 's' && rule[2] != 'l' && rule[2] != 'f')
                ok = false;
        } else if ((fn == '4' && rule[2] != 'J') || (fn == '5' && rule[2] != 'I') ||
                   (fn == '6' && rule[2] != 'D') || (fn == '7' && rule[2] != 'X') ||
                   (fn == '8' && rule[2] != 'F') || (fn == '9' && rule[2] != 'C') ||
                   (fn == 'A' && rule[2] != 'R') || (fn == 'B' && rule[2] != 'L')) {
            ok = false;
        }
    } else {
        ok = false;
    }
    if (cond.comparison < '0' || cond.comparison > '5')
        ok = false;
    cond.valid = ok;
    return cond.valid;
}

bool ParseDialogueRecord(const uint8_t *payload, size_t size, EsmDialogue &out, std::string &error)
{
    out = EsmDialogue{};
    bool sawName = false;
    bool sawData = false;
    size_t pos = 0;
    while (pos + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(payload + pos);
        const uint32_t subSize = LeU32(payload + pos + 4);
        pos += 8;
        if (size_t(subSize) > size - pos)
            return Fail(error, "TES3 DIAL subrecord extends past record");
        const uint8_t *body = payload + pos;
        pos += subSize;
        if (!sawName && std::memcmp(tag, "NAME", 4) == 0) {
            out.editorId = ZString(body, subSize);
            sawName = true;
        } else if (std::memcmp(tag, "DATA", 4) == 0) {
            if (subSize < 1)
                return Fail(error, "truncated TES3 DIAL DATA subrecord");
            out.type = body[0];
            sawData = true;
        }
    }
    if (pos != size)
        return Fail(error, "trailing bytes in TES3 DIAL record");
    if (!sawName || out.editorId.empty())
        return Fail(error, "TES3 DIAL record is missing NAME");
    if (!sawData)
        return Fail(error, "TES3 DIAL record is missing DATA");
    return true;
}

bool ParseTes3Cell(const uint8_t *payload, size_t size, EsmPlugin &out, uint32_t &nextCellFormId,
                   uint32_t &nextRefFormId, std::string &error)
{
    EsmCell cell;
    cell.formId = nextCellFormId++;
    bool sawName = false;
    bool refActive = false;
    bool refHasData = false;
    bool refDeleted = false;
    uint32_t refNum = 0;
    size_t refOrdinal = 0;
    EsmRef cur;

    auto finishRef = [&]() {
        if (!refActive)
            return;
        if (!refDeleted && !cur.baseEditorId.empty()) {
            const uint32_t suffix = refNum != 0 ? refNum : static_cast<uint32_t>(++refOrdinal);
            cur.editorId = cur.baseEditorId + "#" + std::to_string(suffix);
            cell.refs.push_back(cur);
        }
        cur = EsmRef{};
        refActive = false;
        refHasData = false;
        refDeleted = false;
        refNum = 0;
    };

    size_t pos = 0;
    while (pos + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(payload + pos);
        const uint32_t subSize = LeU32(payload + pos + 4);
        pos += 8;
        if (size_t(subSize) > size - pos)
            return Fail(error, "TES3 CELL subrecord extends past record");
        const uint8_t *body = payload + pos;
        pos += subSize;

        if (std::memcmp(tag, "FRMR", 4) == 0) {
            finishRef();
            refActive = true;
            refNum = subSize >= 4 ? LeU32(body) : 0;
            cur.formId = nextRefFormId++;
            continue;
        }
        if (!refActive) {
            if (!sawName && std::memcmp(tag, "NAME", 4) == 0) {
                cell.editorId = ZString(body, subSize);
                sawName = true;
            } else if (std::memcmp(tag, "FNAM", 4) == 0) {
                cell.fullName = ZString(body, subSize);
            } else if (std::memcmp(tag, "RGNN", 4) == 0) {
                cell.regionEditorId = ZString(body, subSize);
            } else if (std::memcmp(tag, "DATA", 4) == 0 && subSize >= 12) {
                const uint32_t flags = LeU32(body);
                cell.flags = static_cast<uint8_t>(flags & 0xffu);
                cell.gridX = static_cast<int32_t>(LeU32(body + 4));
                cell.gridY = static_cast<int32_t>(LeU32(body + 8));
            } else if (std::memcmp(tag, "WHGT", 4) == 0 && subSize >= 4) {
                const float wh = LeF32(body);
                if (std::isfinite(wh)) {
                    cell.hasWaterHeight = true;
                    cell.waterHeight = wh;
                }
            } else if (std::memcmp(tag, "AMBI", 4) == 0 && subSize >= 16) {
                cell.lighting.present = true;
                cell.lighting.ambientColor = LeU32(body);
                cell.lighting.directionalColor = LeU32(body + 4);
                cell.lighting.fogColor = LeU32(body + 8);
                const float fd = LeF32(body + 12);
                cell.tes3FogDensity = std::isfinite(fd) ? fd : 0.0f;
            }
        } else {
            if (std::memcmp(tag, "NAME", 4) == 0 && cur.baseEditorId.empty()) {
                cur.baseEditorId = ZString(body, subSize);
            } else if (std::memcmp(tag, "XSCL", 4) == 0 && subSize >= 4) {
                cur.scale = LeF32(body);
                if (!std::isfinite(cur.scale) || cur.scale == 0.0f)
                    return Fail(error, "TES3 CELL XSCL has invalid scale");
            } else if (std::memcmp(tag, "DATA", 4) == 0 && subSize >= 24 && !refHasData) {
                cur.position = {LeF32(body), LeF32(body + 4), LeF32(body + 8)};
                cur.rotation = {LeF32(body + 12), LeF32(body + 16), LeF32(body + 20)};
                if (!std::isfinite(cur.position.x) || !std::isfinite(cur.position.y) ||
                    !std::isfinite(cur.position.z) || !std::isfinite(cur.rotation.x) ||
                    !std::isfinite(cur.rotation.y) || !std::isfinite(cur.rotation.z))
                    return Fail(error, "TES3 FRMR DATA has non-finite transform");
                refHasData = true;
            } else if (std::memcmp(tag, "DODT", 4) == 0 && subSize >= 24) {
                cur.xtelPosition = {LeF32(body), LeF32(body + 4), LeF32(body + 8)};
                cur.xtelRotation = {LeF32(body + 12), LeF32(body + 16), LeF32(body + 20)};
                if (!std::isfinite(cur.xtelPosition.x) || !std::isfinite(cur.xtelPosition.y) ||
                    !std::isfinite(cur.xtelPosition.z) || !std::isfinite(cur.xtelRotation.x) ||
                    !std::isfinite(cur.xtelRotation.y) || !std::isfinite(cur.xtelRotation.z))
                    return Fail(error, "TES3 DODT has non-finite transform");
                cur.hasXtel = true;
            } else if (std::memcmp(tag, "DNAM", 4) == 0) {
                cur.xtelCellEditorId = ZString(body, subSize);
                if (!cur.xtelCellEditorId.empty())
                    cur.hasXtel = true;
            } else if (std::memcmp(tag, "ANAM", 4) == 0) {
                cur.ownerEditorId = ZString(body, subSize);
            } else if (std::memcmp(tag, "FLTV", 4) == 0 && subSize >= 4) {
                const int32_t level = LeI32(body);
                cur.lockLevel = level == std::numeric_limits<int32_t>::max() ? 0 : std::max(0, level);
            } else if (std::memcmp(tag, "KNAM", 4) == 0) {
                cur.keyEditorId = ZString(body, subSize);
            } else if (std::memcmp(tag, "TNAM", 4) == 0) {
                cur.trapEditorId = ZString(body, subSize);
            } else if (std::memcmp(tag, "DELE", 4) == 0) {
                refDeleted = true;
            }
        }
    }
    finishRef();
    if (pos != size)
        return Fail(error, "trailing bytes in TES3 CELL record");
    if (cell.editorId.empty() && cell.fullName.empty())
        cell.editorId = "Cell_" + std::to_string(out.cells.size());
    if (cell.fullName.empty())
        cell.fullName = cell.editorId;
    out.cells.push_back(std::move(cell));
    return true;
}

void OrderDialogueInfos(std::vector<EsmDialogueInfo> &infos)
{
    if (infos.size() <= 1)
        return;
    std::unordered_map<std::string, size_t> byId;
    for (size_t i = 0; i < infos.size(); ++i) {
        if (!infos[i].id.empty())
            byId.emplace(infos[i].id, i);
    }
    std::vector<uint8_t> used(infos.size(), 0);
    std::vector<EsmDialogueInfo> ordered;
    ordered.reserve(infos.size());
    for (size_t i = 0; i < infos.size(); ++i) {
        if (!infos[i].prev.empty() && byId.find(infos[i].prev) != byId.end())
            continue;
        size_t cur = i;
        size_t guard = 0;
        while (cur < infos.size() && !used[cur] && guard++ <= infos.size()) {
            used[cur] = 1;
            ordered.push_back(infos[cur]);
            if (infos[cur].next.empty())
                break;
            const auto nextIt = byId.find(infos[cur].next);
            if (nextIt == byId.end())
                break;
            cur = nextIt->second;
        }
    }
    for (size_t i = 0; i < infos.size(); ++i) {
        if (!used[i])
            ordered.push_back(infos[i]);
    }
    infos = std::move(ordered);
}

bool ParseTes3(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error, bool indexLandByOffset,
               bool requireCells = true)
{
    if (size < 16 || std::memcmp(data, "TES3", 4) != 0)
        return Fail(error, "not a TES3 plugin (missing TES3 header)");
    out.format = EsmPlugin::Tes3;
    const uint32_t headerSize = LeU32(data + 4);
    if (size_t(16) + headerSize > size)
        return Fail(error, "truncated TES3 header");
    size_t pos = 16 + headerSize;
    uint32_t nextObjectFormId = 0x80000000u;
    uint32_t nextCellFormId = 0x40000000u;
    uint32_t nextRefFormId = 0x20000000u;
    size_t currentDialogue = std::numeric_limits<size_t>::max();

    while (pos < size) {
        if (size - pos < 16)
            return Fail(error, "truncated TES3 record header");
        const uint8_t *hdr = data + pos;
        const std::string type(reinterpret_cast<const char *>(hdr), 4);
        const uint32_t recSize = LeU32(hdr + 4);
        pos += 16;
        if (size_t(recSize) > size - pos)
            return Fail(error, "TES3 record '" + type + "' extends past file");
        const uint8_t *payload = data + pos;
        const uint64_t payloadOffset = pos;

        if (type == "CELL") {
            if (!ParseTes3Cell(payload, recSize, out, nextCellFormId, nextRefFormId, error))
                return false;
        } else if (type == "LAND") {
            if (indexLandByOffset) {
                int32_t gx = 0, gy = 0;
                if (!IndexTes3Land(payload, recSize, gx, gy, error))
                    return false;
                const uint64_t key = LandKey(gx, gy);
                const auto existing = out.landIndex.find(key);
                if (existing == out.landIndex.end()) {
                    out.landIndex.emplace(key, out.lands.size());
                    out.lands.push_back(EsmLandRef{gx, gy, payloadOffset, recSize});
                } else {
                    out.lands[existing->second] = EsmLandRef{gx, gy, payloadOffset, recSize};
                }
            } else {
                EsmLandData land;
                if (!EsmReader::ParseLand(payload, recSize, land, error))
                    return false;
                out.inlineLands.push_back(std::move(land));
            }
        } else if (type == "DIAL") {
            EsmDialogue dialogue;
            if (!ParseDialogueRecord(payload, recSize, dialogue, error))
                return false;
            const std::string key = LowerAscii(dialogue.editorId);
            if (out.dialogueIndex.find(key) == out.dialogueIndex.end())
                out.dialogueIndex.emplace(key, out.dialogues.size());
            currentDialogue = out.dialogues.size();
            out.dialogues.push_back(std::move(dialogue));
        } else if (type == "INFO") {
            if (currentDialogue < out.dialogues.size()) {
                if (indexLandByOffset) {
                    out.dialogues[currentDialogue].infoRefs.push_back(
                        EsmDialogueInfoRef{payloadOffset, recSize});
                } else {
                    EsmDialogueInfo info;
                    if (!EsmReader::ParseDialogueInfo(payload, recSize, info, error))
                        return false;
                    out.dialogues[currentDialogue].infos.push_back(std::move(info));
                }
            }
        } else if (type == "BODY") {
            EsmBodyPart body;
            bool sawName = false;
            bool sawData = false;
            size_t sp = 0;
            while (sp + 8 <= recSize) {
                const char *tag = reinterpret_cast<const char *>(payload + sp);
                const uint32_t subSize = LeU32(payload + sp + 4);
                sp += 8;
                if (size_t(subSize) > recSize - sp)
                    return Fail(error, "TES3 BODY subrecord extends past record");
                const uint8_t *bodyData = payload + sp;
                sp += subSize;
                if (!sawName && std::memcmp(tag, "NAME", 4) == 0) {
                    body.editorId = ZString(bodyData, subSize);
                    sawName = true;
                } else if (std::memcmp(tag, "MODL", 4) == 0) {
                    body.modelPath = ZString(bodyData, subSize);
                } else if (std::memcmp(tag, "FNAM", 4) == 0) {
                    body.raceEditorId = ZString(bodyData, subSize);
                } else if (std::memcmp(tag, "BYDT", 4) == 0) {
                    if (subSize < 4)
                        return Fail(error, "truncated TES3 BODY BYDT subrecord");
                    body.part = bodyData[0];
                    body.vampire = bodyData[1];
                    body.flags = bodyData[2];
                    body.type = bodyData[3];
                    sawData = true;
                }
            }
            if (sp != recSize)
                return Fail(error, "trailing bytes in TES3 BODY record");
            if (!sawName)
                return Fail(error, "TES3 BODY record is missing NAME");
            if (!sawData)
                return Fail(error, "TES3 BODY record is missing BYDT");
            const std::string key = LowerAscii(body.editorId);
            if (out.bodyPartIndex.find(key) == out.bodyPartIndex.end()) {
                out.bodyPartIndex.emplace(key, out.bodyParts.size());
                out.bodyParts.push_back(std::move(body));
            }
        } else if (type == "LTEX") {
            EsmLandTexture ltex;
            bool sawIndex = false;
            bool sawName = false;
            size_t sp = 0;
            while (sp + 8 <= recSize) {
                const char *tag = reinterpret_cast<const char *>(payload + sp);
                const uint32_t subSize = LeU32(payload + sp + 4);
                sp += 8;
                if (size_t(subSize) > recSize - sp)
                    return Fail(error, "TES3 LTEX subrecord extends past record");
                const uint8_t *body = payload + sp;
                sp += subSize;
                if (!sawName && std::memcmp(tag, "NAME", 4) == 0) {
                    ltex.editorId = ZString(body, subSize);
                    sawName = true;
                } else if (std::memcmp(tag, "INTV", 4) == 0) {
                    if (subSize < 4)
                        return Fail(error, "truncated TES3 LTEX INTV subrecord");
                    ltex.index = static_cast<int32_t>(LeU32(body));
                    sawIndex = true;
                } else if (std::memcmp(tag, "DATA", 4) == 0) {
                    ltex.texturePath = ZString(body, subSize);
                }
            }
            if (sp != recSize)
                return Fail(error, "trailing bytes in TES3 LTEX record");
            if (!sawIndex)
                return Fail(error, "TES3 LTEX record is missing INTV");
            out.landTextureIndex[ltex.index] = out.landTextures.size();
            out.landTextures.push_back(std::move(ltex));
        } else if (type == "SCPT") {
            EsmObject obj;
            obj.formId = nextObjectFormId++;
            obj.type = type;
            if (!ParseMwScriptRecord(payload, recSize, obj.mwScript, error))
                return false;
            obj.editorId = obj.mwScript.id;
            if (!obj.editorId.empty())
                out.objectEditorIndex.emplace(LowerAscii(obj.editorId), out.objects.size());
            out.objectIndex[obj.formId] = out.objects.size();
            out.objects.push_back(std::move(obj));
        } else if (IsTes3ObjectType(type)) {
            EsmObject obj;
            obj.formId = nextObjectFormId++;
            obj.type = type;
            size_t sp = 0;
            bool sawName = false;
            while (sp + 8 <= recSize) {
                const char *tag = reinterpret_cast<const char *>(payload + sp);
                const uint32_t subSize = LeU32(payload + sp + 4);
                sp += 8;
                if (size_t(subSize) > recSize - sp)
                    return Fail(error, "TES3 record '" + type + "' subrecord extends past record");
                const uint8_t *body = payload + sp;
                sp += subSize;
                if (!sawName && std::memcmp(tag, "NAME", 4) == 0) {
                    obj.editorId = ZString(body, subSize);
                    sawName = true;
                } else if (std::memcmp(tag, "FNAM", 4) == 0) {
                    if (type == "GLOB") {
                        obj.global.type = subSize > 0 ? static_cast<char>(body[0]) : 'f';
                        obj.global.present = true;
                    } else if (type == "SOUN") {
                        obj.sound.file = ZString(body, subSize);
                        obj.sound.present = true;
                    } else {
                        obj.fullName = ZString(body, subSize);
                    }
                } else if (std::memcmp(tag, "NPCS", 4) == 0) {
                    if (type == "NPC_" || type == "CREA" || type == "RACE" || type == "BSGN")
                        obj.spells.push_back(ZString(body, subSize));
                } else if (std::memcmp(tag, "MODL", 4) == 0) {
                    obj.modelPath = ZString(body, subSize);
                } else if (std::memcmp(tag, "RNAM", 4) == 0) {
                    if (type == "FACT") {
                        if (obj.faction.rankNames.size() < 10)
                            obj.faction.rankNames.push_back(ZString(body, subSize));
                    } else {
                        obj.raceEditorId = ZString(body, subSize);
                    }
                } else if (std::memcmp(tag, "BNAM", 4) == 0) {
                    if (type == "NPC_") {
                        obj.headEditorId = ZString(body, subSize);
                    } else if (type == "ARMO" || type == "CLOT") {
                        if (obj.partRefs.empty())
                            obj.partRefs.push_back(EsmPartRef{});
                        obj.partRefs.back().maleEditorId = ZString(body, subSize);
                    }
                } else if (std::memcmp(tag, "CNAM", 4) == 0) {
                    if (type == "NPC_")
                        obj.classEditorId = ZString(body, subSize);
                    else if (type == "ARMO" || type == "CLOT") {
                        if (obj.partRefs.empty())
                            obj.partRefs.push_back(EsmPartRef{});
                        obj.partRefs.back().femaleEditorId = ZString(body, subSize);
                    } else if (type == "REGN") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 REGN CNAM subrecord");
                        obj.region.mapColor = LeI32(body);
                        obj.region.present = true;
                    } else if (type == "LEVC") {
                        EsmLevelItem item;
                        item.editorId = ZString(body, subSize);
                        obj.leveledList.items.push_back(std::move(item));
                        obj.leveledList.present = true;
                    } else if (type == "SNDG") {
                        obj.soundGen.creatureEditorId = ZString(body, subSize);
                    }
                } else if (std::memcmp(tag, "WEAT", 4) == 0) {
                    if (type == "REGN") {
                        if (subSize != 8 && subSize != 10)
                            return Fail(error, "invalid TES3 REGN WEAT subrecord size");
                        std::memset(obj.region.weatherProbabilities, 0, sizeof(obj.region.weatherProbabilities));
                        std::memcpy(obj.region.weatherProbabilities, body, subSize);
                        obj.region.present = true;
                    }
                } else if (std::memcmp(tag, "KNAM", 4) == 0) {
                    if (type == "NPC_")
                        obj.hairEditorId = ZString(body, subSize);
                } else if (std::memcmp(tag, "ANAM", 4) == 0) {
                    if (type == "NPC_")
                        obj.factionEditorId = ZString(body, subSize);
                } else if (std::memcmp(tag, "SCRI", 4) == 0) {
                    obj.scriptEditorId = ZString(body, subSize);
                } else if (std::memcmp(tag, "TEXT", 4) == 0) {
                    if (type == "BOOK")
                        obj.bookText = ZString(body, subSize);
                } else if (std::memcmp(tag, "SNAM", 4) == 0) {
                    if (type == "SNDG") {
                        obj.soundGen.soundEditorId = ZString(body, subSize);
                        obj.soundGen.present = true;
                    }
                } else if (std::memcmp(tag, "NPDT", 4) == 0) {
                    if (type == "NPC_") {
                        if (subSize == 52) {
                            obj.npcLevel = static_cast<int>(LeU16(body));
                            std::memcpy(obj.npcAttributes, body + 2, 8);
                            obj.npcHealth = LeU16(body + 37);
                            obj.npcMana = LeU16(body + 39);
                            obj.npcFatigue = LeU16(body + 41);
                            obj.npcDisposition = static_cast<int>(body[44]);
                            obj.npcReputation = static_cast<int8_t>(body[45]);
                            obj.npcRank = static_cast<int>(body[46]);
                            obj.npcGold = LeI32(body + 48);
                        } else if (subSize == 12) {
                            obj.npcLevel = static_cast<int>(LeU16(body));
                            obj.npcDisposition = static_cast<int>(body[2]);
                            obj.npcReputation = static_cast<int8_t>(body[3]);
                            obj.npcRank = static_cast<int>(body[4]);
                            obj.npcGold = LeI32(body + 8);
                        } else {
                            return Fail(error, "invalid TES3 NPC_ NPDT subrecord size");
                        }
                    } else if (type == "CREA") {
                        if (subSize < 96)
                            return Fail(error, "truncated TES3 CREA NPDT subrecord");
                        obj.creature.present = true;
                        obj.creature.type = LeI32(body);
                        obj.creature.level = LeI32(body + 4);
                        for (int i = 0; i < 8; ++i)
                            obj.creature.attributes[i] = LeI32(body + 8 + i * 4);
                        obj.creature.health = LeI32(body + 40);
                        obj.creature.mana = LeI32(body + 44);
                        obj.creature.fatigue = LeI32(body + 48);
                        obj.creature.soul = LeI32(body + 52);
                        obj.creature.combat = LeI32(body + 56);
                        obj.creature.magic = LeI32(body + 60);
                        obj.creature.stealth = LeI32(body + 64);
                        for (int i = 0; i < 6; ++i)
                            obj.creature.attack[i] = LeI32(body + 68 + i * 4);
                        obj.creature.gold = LeI32(body + 92);
                    }
                } else if (std::memcmp(tag, "AIDT", 4) == 0) {
                    if (type == "NPC_" || type == "CREA") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 " + type + " AIDT subrecord");
                        obj.aiData.present = true;
                        obj.aiData.hello = LeU16(body);
                        obj.aiData.fight = body[2];
                        obj.aiData.flee = body[3];
                        obj.aiData.alarm = body[4];
                        obj.aiData.services = LeI32(body + 8);
                    }
                } else if (std::memcmp(tag, "DODT", 4) == 0) {
                    if (type == "NPC_" || type == "CREA") {
                        if (subSize < 24)
                            return Fail(error, "truncated TES3 NPC_ DODT subrecord");
                        EsmTransportDest dest;
                        dest.position = {LeF32(body), LeF32(body + 4), LeF32(body + 8)};
                        dest.rotation = {LeF32(body + 12), LeF32(body + 16), LeF32(body + 20)};
                        obj.transport.push_back(std::move(dest));
                    }
                } else if (std::memcmp(tag, "DNAM", 4) == 0) {
                    if ((type == "NPC_" || type == "CREA") && !obj.transport.empty())
                        obj.transport.back().cellName = ZString(body, subSize);
                } else if (std::memcmp(tag, "AI_W", 4) == 0) {
                    if (subSize < 14)
                        return Fail(error, "truncated TES3 AI_W subrecord");
                    EsmAiPackage pkg;
                    pkg.type = EsmAiPackage::Type::Wander;
                    pkg.distance = static_cast<int16_t>(LeU16(body));
                    pkg.duration = static_cast<int16_t>(LeU16(body + 2));
                    pkg.timeOfDay = body[4];
                    std::memcpy(pkg.idle, body + 5, 8);
                    pkg.shouldRepeat = body[13];
                    obj.aiPackages.push_back(std::move(pkg));
                } else if (std::memcmp(tag, "AI_T", 4) == 0) {
                    if (subSize < 16)
                        return Fail(error, "truncated TES3 AI_T subrecord");
                    EsmAiPackage pkg;
                    pkg.type = EsmAiPackage::Type::Travel;
                    pkg.position = {LeF32(body), LeF32(body + 4), LeF32(body + 8)};
                    pkg.shouldRepeat = body[12];
                    obj.aiPackages.push_back(std::move(pkg));
                } else if (std::memcmp(tag, "AI_F", 4) == 0 || std::memcmp(tag, "AI_E", 4) == 0) {
                    if (subSize < 48)
                        return Fail(error, "truncated TES3 AI_F/AI_E subrecord");
                    EsmAiPackage pkg;
                    pkg.type = tag[3] == 'F' ? EsmAiPackage::Type::Follow : EsmAiPackage::Type::Escort;
                    pkg.position = {LeF32(body), LeF32(body + 4), LeF32(body + 8)};
                    pkg.duration = static_cast<int16_t>(LeU16(body + 12));
                    pkg.targetEditorId = ZString(body + 14, 32);
                    pkg.shouldRepeat = body[46];
                    obj.aiPackages.push_back(std::move(pkg));
                } else if (std::memcmp(tag, "AI_A", 4) == 0) {
                    if (subSize < 32)
                        return Fail(error, "truncated TES3 AI_A subrecord");
                    EsmAiPackage pkg;
                    pkg.type = EsmAiPackage::Type::Activate;
                    pkg.targetEditorId = ZString(body, 32);
                    if (subSize >= 33)
                        pkg.shouldRepeat = body[32];
                    obj.aiPackages.push_back(std::move(pkg));
                } else if (std::memcmp(tag, "CNDT", 4) == 0) {
                    if (type == "CONT") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 CONT CNDT subrecord");
                        obj.container.maxWeight = LeF32(body);
                        obj.container.present = true;
                    } else if (!obj.aiPackages.empty()) {
                        obj.aiPackages.back().cellName = ZString(body, subSize);
                    }
                } else if (std::memcmp(tag, "FLAG", 4) == 0) {
                    if (subSize < 4)
                        return Fail(error, "truncated TES3 FLAG subrecord");
                    if (type == "NPC_")
                        obj.female = (LeU32(body) & 0x01u) != 0;
                    else if (type == "CREA") {
                        obj.creature.flags = LeI32(body);
                        obj.creature.present = true;
                    } else if (type == "CONT") {
                        obj.container.flags = LeI32(body);
                        obj.container.present = true;
                    }
                } else if (std::memcmp(tag, "NPCO", 4) == 0) {
                    if (subSize < 4)
                        return Fail(error, "truncated TES3 NPCO subrecord");
                    EsmNpcItem item;
                    item.count = static_cast<int32_t>(LeU32(body));
                    item.itemEditorId = ZString(body + 4, subSize - 4);
                    obj.inventory.push_back(std::move(item));
                } else if (std::memcmp(tag, "INDX", 4) == 0) {
                    if (type == "ARMO" || type == "CLOT") {
                        if (subSize < 1)
                            return Fail(error, "truncated TES3 INDX subrecord");
                        EsmPartRef ref;
                        ref.part = body[0];
                        obj.partRefs.push_back(std::move(ref));
                    } else if (type == "SKIL" || type == "MGEF") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 " + type + " INDX subrecord");
                        if (type == "SKIL")
                            obj.skill.index = LeI32(body);
                        else
                            obj.magicEffect.index = LeI32(body);
                    } else if (type == "LEVI" || type == "LEVC") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 " + type + " INDX subrecord");
                        obj.leveledList.items.clear();
                        obj.leveledList.items.reserve(LeU32(body));
                        obj.leveledList.present = true;
                    }
                } else if (std::memcmp(tag, "INAM", 4) == 0) {
                    if (type == "LEVI" || type == "LEVC") {
                        EsmLevelItem item;
                        item.editorId = ZString(body, subSize);
                        obj.leveledList.items.push_back(std::move(item));
                        obj.leveledList.present = true;
                    }
                } else if (std::memcmp(tag, "INTV", 4) == 0) {
                    if (type == "LEVI" || type == "LEVC") {
                        if (subSize < 2)
                            return Fail(error, "truncated TES3 " + type + " INTV subrecord");
                        if (!obj.leveledList.items.empty())
                            obj.leveledList.items.back().level = static_cast<int32_t>(LeU16(body));
                    } else if (type == "GLOB") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 GLOB INTV subrecord");
                        obj.global.intValue = LeI32(body);
                        obj.global.present = true;
                    } else if (type == "GMST") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 GMST INTV subrecord");
                        obj.gameSetting.intValue = LeI32(body);
                        obj.gameSetting.type = 'i';
                        obj.gameSetting.present = true;
                    }
                } else if (std::memcmp(tag, "FLTV", 4) == 0) {
                    if (type == "GLOB") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 GLOB FLTV subrecord");
                        obj.global.floatValue = LeF32(body);
                        obj.global.present = true;
                    } else if (type == "GMST") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 GMST FLTV subrecord");
                        obj.gameSetting.floatValue = LeF32(body);
                        obj.gameSetting.type = 'f';
                        obj.gameSetting.present = true;
                    }
                } else if (std::memcmp(tag, "STRV", 4) == 0) {
                    if (type == "GMST") {
                        obj.gameSetting.stringValue = ZString(body, subSize);
                        obj.gameSetting.type = 's';
                        obj.gameSetting.present = true;
                    }
                } else if (std::memcmp(tag, "NNAM", 4) == 0) {
                    if (type == "LEVI" || type == "LEVC") {
                        if (subSize < 1)
                            return Fail(error, "truncated TES3 " + type + " NNAM subrecord");
                        obj.leveledList.chanceNone = body[0];
                        obj.leveledList.present = true;
                    }
                } else if (std::memcmp(tag, "LHDT", 4) == 0) {
                    if (type == "LIGH") {
                        if (subSize < 24)
                            return Fail(error, "truncated TES3 LIGH LHDT subrecord");
                        obj.light.present = true;
                        obj.light.weight = LeF32(body);
                        obj.light.value = LeI32(body + 4);
                        obj.light.time = LeI32(body + 8);
                        obj.light.radius = LeI32(body + 12);
                        obj.light.color = LeU32(body + 16);
                        obj.light.flags = LeU32(body + 20);
                    }
                } else if (std::memcmp(tag, "DATA", 4) == 0) {
                    if (type == "SNDG") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 SNDG DATA subrecord");
                        obj.soundGen.type = LeI32(body);
                        obj.soundGen.present = true;
                    } else if (type == "SOUN") {
                        if (subSize < 3)
                            return Fail(error, "truncated TES3 SOUN DATA subrecord");
                        obj.sound.present = true;
                        obj.sound.volume = body[0];
                        obj.sound.minRange = body[1];
                        obj.sound.maxRange = body[2];
                    } else if (type == "LEVI" || type == "LEVC") {
                        if (subSize < 4)
                            return Fail(error, "truncated TES3 " + type + " DATA subrecord");
                        obj.leveledList.flags = LeI32(body);
                        obj.leveledList.present = true;
                    } else if (type == "PGRD") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 PGRD DATA subrecord");
                        obj.pathgrid.gridX = LeI32(body);
                        obj.pathgrid.gridY = LeI32(body + 4);
                        obj.pathgrid.granularity = static_cast<int16_t>(LeU16(body + 8));
                        obj.pathgrid.pointCount = LeU16(body + 10);
                        obj.pathgrid.present = true;
                    }
                } else if (std::memcmp(tag, "PGRP", 4) == 0) {
                    if (type == "PGRD") {
                        if (subSize % 16 != 0)
                            return Fail(error, "invalid TES3 PGRD PGRP subrecord size");
                        for (size_t off = 0; off + 16 <= subSize; off += 16) {
                            EsmPathgridPoint point;
                            point.x = LeI32(body + off);
                            point.y = LeI32(body + off + 4);
                            point.z = LeI32(body + off + 8);
                            point.autogenerated = body[off + 12];
                            point.connectionCount = body[off + 13];
                            obj.pathgrid.points.push_back(point);
                        }
                    }
                } else if (std::memcmp(tag, "PGRC", 4) == 0) {
                    if (type == "PGRD") {
                        if (subSize % 4 != 0)
                            return Fail(error, "invalid TES3 PGRD PGRC subrecord size");
                        size_t cursor = 0;
                        for (size_t pointIndex = 0; pointIndex < obj.pathgrid.points.size(); ++pointIndex) {
                            const EsmPathgridPoint &point = obj.pathgrid.points[pointIndex];
                            for (uint32_t c = 0; c < point.connectionCount; ++c) {
                                if (cursor + 4 > subSize)
                                    return Fail(error, "TES3 PGRD PGRC has too few connections");
                                const uint32_t target = LeU32(body + cursor);
                                cursor += 4;
                                if (target < obj.pathgrid.points.size())
                                    obj.pathgrid.edges.emplace_back(static_cast<uint32_t>(pointIndex), target);
                            }
                        }
                        if (cursor != subSize)
                            return Fail(error, "TES3 PGRD PGRC has trailing connections");
                    }
                } else if (std::memcmp(tag, "MCDT", 4) == 0) {
                    if (type == "MISC") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 MISC MCDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.flags = LeI32(body + 8);
                    }
                } else if (std::memcmp(tag, "BKDT", 4) == 0) {
                    if (type == "BOOK") {
                        if (subSize < 20)
                            return Fail(error, "truncated TES3 BOOK BKDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.type = LeI32(body + 8);
                        obj.item.uses = LeI32(body + 12);
                        obj.item.flags = LeI32(body + 16);
                    }
                } else if (std::memcmp(tag, "IRDT", 4) == 0) {
                    if (type == "INGR") {
                        if (subSize < 8)
                            return Fail(error, "truncated TES3 INGR IRDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        if (subSize >= 24) {
                            for (int i = 0; i < 4; ++i) {
                                const uint8_t *fx = body + 8 + i * 4;
                                obj.ingredientEffects[static_cast<size_t>(i)] =
                                    static_cast<int16_t>(LeU16(fx));
                                obj.ingredientEffectSkill[static_cast<size_t>(i)] =
                                    static_cast<int8_t>(fx[2]);
                                obj.ingredientEffectAttribute[static_cast<size_t>(i)] =
                                    static_cast<int8_t>(fx[3]);
                            }
                        }
                    }
                } else if (std::memcmp(tag, "AADT", 4) == 0) {
                    if (type == "APPA") {
                        if (subSize < 16)
                            return Fail(error, "truncated TES3 APPA AADT subrecord");
                        obj.item.present = true;
                        obj.item.type = LeI32(body);
                        obj.item.quality = LeF32(body + 4);
                        obj.item.weight = LeF32(body + 8);
                        obj.item.value = LeI32(body + 12);
                    }
                } else if (std::memcmp(tag, "ALDT", 4) == 0) {
                    if (type == "ALCH") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 ALCH ALDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.flags = LeI32(body + 8);
                    }
                } else if (std::memcmp(tag, "CTDT", 4) == 0) {
                    if (type == "CLOT") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 CLOT CTDT subrecord");
                        obj.item.present = true;
                        obj.item.type = LeI32(body);
                        obj.item.weight = LeF32(body + 4);
                        obj.item.value = static_cast<int32_t>(LeU16(body + 8));
                        obj.item.flags = static_cast<int32_t>(LeU16(body + 10));
                    }
                } else if (std::memcmp(tag, "LKDT", 4) == 0) {
                    if (type == "LOCK") {
                        if (subSize < 16)
                            return Fail(error, "truncated TES3 LOCK LKDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.quality = LeF32(body + 8);
                        obj.item.uses = LeI32(body + 12);
                    }
                } else if (std::memcmp(tag, "PBDT", 4) == 0) {
                    if (type == "PROB") {
                        if (subSize < 16)
                            return Fail(error, "truncated TES3 PROB PBDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.quality = LeF32(body + 8);
                        obj.item.uses = LeI32(body + 12);
                    }
                } else if (std::memcmp(tag, "RIDT", 4) == 0) {
                    if (type == "REPA") {
                        if (subSize < 16)
                            return Fail(error, "truncated TES3 REPA RIDT subrecord");
                        obj.item.present = true;
                        obj.item.weight = LeF32(body);
                        obj.item.value = LeI32(body + 4);
                        obj.item.uses = LeI32(body + 8);
                        obj.item.quality = LeF32(body + 12);
                    }
                } else if (std::memcmp(tag, "WPDT", 4) == 0) {
                    if (type == "WEAP") {
                        if (subSize < 32)
                            return Fail(error, "truncated TES3 WEAP WPDT subrecord");
                        obj.weapon.present = true;
                        obj.item.present = true;
                        obj.weapon.weight = LeF32(body);
                        obj.weapon.value = LeI32(body + 4);
                        obj.item.weight = obj.weapon.weight;
                        obj.item.value = obj.weapon.value;
                        obj.weapon.type = static_cast<int16_t>(LeU16(body + 8));
                        obj.item.type = obj.weapon.type;
                        obj.weapon.health = LeU16(body + 10);
                        obj.weapon.speed = LeF32(body + 12);
                        obj.weapon.reach = LeF32(body + 16);
                        obj.weapon.enchant = LeU16(body + 20);
                        obj.weapon.chopMin = body[22];
                        obj.weapon.chopMax = body[23];
                        obj.weapon.slashMin = body[24];
                        obj.weapon.slashMax = body[25];
                        obj.weapon.thrustMin = body[26];
                        obj.weapon.thrustMax = body[27];
                        obj.weapon.flags = LeI32(body + 28);
                    }
                } else if (std::memcmp(tag, "AODT", 4) == 0) {
                    if (type == "ARMO") {
                        if (subSize < 24)
                            return Fail(error, "truncated TES3 ARMO AODT subrecord");
                        obj.armor.present = true;
                        obj.item.present = true;
                        obj.armor.type = LeI32(body);
                        obj.armor.weight = LeF32(body + 4);
                        obj.armor.value = LeI32(body + 8);
                        obj.armor.health = LeI32(body + 12);
                        obj.armor.enchant = LeI32(body + 16);
                        obj.armor.armorRating = LeI32(body + 20);
                        obj.item.weight = obj.armor.weight;
                        obj.item.value = obj.armor.value;
                        obj.item.type = obj.armor.type;
                    }
                } else if (std::memcmp(tag, "RADT", 4) == 0) {
                    if (type == "RACE") {
                        if (subSize < 140)
                            return Fail(error, "truncated TES3 RACE RADT subrecord");
                        for (int i = 0; i < 7; ++i) {
                            obj.race.skillBonusSkill[i] = LeI32(body + i * 8);
                            obj.race.skillBonusValue[i] = LeI32(body + i * 8 + 4);
                        }
                        for (int i = 0; i < 16; ++i)
                            obj.race.attributes[i] = LeI32(body + 56 + i * 4);
                        obj.race.maleHeight = LeF32(body + 120);
                        obj.race.femaleHeight = LeF32(body + 124);
                        obj.race.maleWeight = LeF32(body + 128);
                        obj.race.femaleWeight = LeF32(body + 132);
                        obj.race.flags = LeI32(body + 136);
                        obj.race.present = true;
                    }
                } else if (std::memcmp(tag, "CLDT", 4) == 0) {
                    if (type == "CLAS") {
                        if (subSize < 60)
                            return Fail(error, "truncated TES3 CLAS CLDT subrecord");
                        obj.cls.attributes[0] = LeI32(body);
                        obj.cls.attributes[1] = LeI32(body + 4);
                        obj.cls.specialization = LeI32(body + 8);
                        for (int i = 0; i < 5; ++i) {
                            obj.cls.skills[i][0] = LeI32(body + 12 + i * 8);
                            obj.cls.skills[i][1] = LeI32(body + 12 + i * 8 + 4);
                        }
                        obj.cls.isPlayable = LeI32(body + 52);
                        obj.cls.services = LeI32(body + 56);
                        obj.cls.present = true;
                    }
                } else if (std::memcmp(tag, "SKDT", 4) == 0) {
                    if (type == "SKIL") {
                        if (subSize < 24)
                            return Fail(error, "truncated TES3 SKIL SKDT subrecord");
                        obj.skill.attribute = LeI32(body);
                        obj.skill.specialization = LeI32(body + 4);
                        for (int i = 0; i < 4; ++i)
                            obj.skill.useValue[i] = LeF32(body + 8 + i * 4);
                        obj.skill.present = true;
                    }
                } else if (std::memcmp(tag, "FADT", 4) == 0) {
                    if (type == "FACT") {
                        if (subSize < 240)
                            return Fail(error, "truncated TES3 FACT FADT subrecord");
                        obj.faction.attributes[0] = LeI32(body);
                        obj.faction.attributes[1] = LeI32(body + 4);
                        for (int r = 0; r < 10; ++r) {
                            const uint8_t *rank = body + 8 + r * 20;
                            obj.faction.ranks[r].attribute1 = LeI32(rank);
                            obj.faction.ranks[r].attribute2 = LeI32(rank + 4);
                            obj.faction.ranks[r].primarySkill = LeI32(rank + 8);
                            obj.faction.ranks[r].favouredSkill = LeI32(rank + 12);
                            obj.faction.ranks[r].factReputation = LeI32(rank + 16);
                        }
                        for (int i = 0; i < 7; ++i)
                            obj.faction.skills[i] = LeI32(body + 208 + i * 4);
                        obj.faction.isHidden = LeI32(body + 236);
                        obj.faction.present = true;
                    }
                } else if (std::memcmp(tag, "SPDT", 4) == 0) {
                    if (type == "SPEL") {
                        if (subSize < 12)
                            return Fail(error, "truncated TES3 SPEL SPDT subrecord");
                        obj.spell.type = LeI32(body);
                        obj.spell.cost = LeI32(body + 4);
                        obj.spell.flags = LeI32(body + 8);
                        obj.spell.present = true;
                    }
                } else if (std::memcmp(tag, "ENDT", 4) == 0) {
                    if (type == "ENCH") {
                        if (subSize < 16)
                            return Fail(error, "truncated TES3 ENCH ENDT subrecord");
                        obj.enchant.type = LeI32(body);
                        obj.enchant.cost = LeI32(body + 4);
                        obj.enchant.charge = LeI32(body + 8);
                        obj.enchant.flags = LeI32(body + 12);
                        obj.enchant.present = true;
                    }
                } else if (std::memcmp(tag, "MEDT", 4) == 0) {
                    if (type == "MGEF") {
                        if (subSize < 36)
                            return Fail(error, "truncated TES3 MGEF MEDT subrecord");
                        obj.magicEffect.school = LeI32(body);
                        obj.magicEffect.baseCost = LeF32(body + 4);
                        obj.magicEffect.flags = LeI32(body + 8);
                        obj.magicEffect.red = LeI32(body + 12);
                        obj.magicEffect.green = LeI32(body + 16);
                        obj.magicEffect.blue = LeI32(body + 20);
                        obj.magicEffect.speed = LeF32(body + 28);
                        obj.magicEffect.present = true;
                    }
                } else if (std::memcmp(tag, "ENAM", 4) == 0) {
                    if (type == "WEAP" || type == "ARMO" || type == "CLOT" || type == "BOOK") {
                        obj.enchantEditorId = ZString(body, subSize);
                    } else if (type == "SPEL" || type == "ENCH" || type == "ALCH") {
                        if (subSize < 24)
                            return Fail(error, "truncated TES3 " + type + " ENAM subrecord");
                        EsmSpellEffect effect;
                        effect.effectIndex = static_cast<int16_t>(LeU16(body));
                        effect.skill = static_cast<int8_t>(body[2]);
                        effect.attribute = static_cast<int8_t>(body[3]);
                        effect.range = LeI32(body + 4);
                        effect.area = LeI32(body + 8);
                        effect.duration = LeI32(body + 12);
                        effect.magnitudeMin = LeI32(body + 16);
                        effect.magnitudeMax = LeI32(body + 20);
                        if (type == "SPEL")
                            obj.spell.effects.push_back(effect);
                        else if (type == "ENCH")
                            obj.enchant.effects.push_back(effect);
                        else
                            obj.potion.effects.push_back(effect);
                    }
                }
            }
            if (sp != recSize)
                return Fail(error, "trailing bytes in TES3 record '" + type + "'");
            if (type == "RACE" && !obj.race.present)
                return Fail(error, "TES3 RACE record is missing RADT");
            if (type == "CLAS" && !obj.cls.present)
                return Fail(error, "TES3 CLAS record is missing CLDT");
            if (type == "SKIL") {
                if (!obj.skill.present)
                    return Fail(error, "TES3 SKIL record is missing SKDT");
                if (obj.skill.index < 0)
                    return Fail(error, "TES3 SKIL record is missing INDX");
                if (obj.editorId.empty())
                    obj.editorId = "SKIL_" + std::to_string(obj.skill.index);
            }
            if (type == "FACT" && !obj.faction.present)
                return Fail(error, "TES3 FACT record is missing FADT");
            if (type == "SPEL" && !obj.spell.present)
                return Fail(error, "TES3 SPEL record is missing SPDT");
            if (type == "ENCH" && !obj.enchant.present)
                return Fail(error, "TES3 ENCH record is missing ENDT");
            if (type == "MGEF") {
                if (!obj.magicEffect.present)
                    return Fail(error, "TES3 MGEF record is missing MEDT");
                if (obj.magicEffect.index < 0)
                    return Fail(error, "TES3 MGEF record is missing INDX");
                if (obj.magicEffect.index < kHardcodedMgefFlagCount) {
                    obj.magicEffect.flags =
                        (obj.magicEffect.flags & 0xE00) | kHardcodedMgefFlags[obj.magicEffect.index];
                }
                if (obj.editorId.empty())
                    obj.editorId = "MGEF_" + std::to_string(obj.magicEffect.index);
            }
            if (type == "CONT")
                obj.container.present = true;
            if (type == "REGN")
                obj.region.present = true;
            if (type == "CREA" && !obj.creature.present) {
                // Legacy synthetic fixtures may omit CREA NPDT; keep as a plain static prop.
                obj.creature = EsmCreatureData{};
            }
            if (type == "PGRD") {
                obj.pathgrid.cellName = obj.editorId;
                obj.pathgrid.present = true;
                if (!obj.pathgrid.cellName.empty())
                    out.pathgridIndex[LowerAscii(obj.pathgrid.cellName)].push_back(out.objects.size());
            }
            if (!obj.editorId.empty() && type != "PGRD")
                out.objectEditorIndex.emplace(LowerAscii(obj.editorId), out.objects.size());
            out.objectIndex[obj.formId] = out.objects.size();
            out.objects.push_back(std::move(obj));
        }
        pos += recSize;
    }
    if (pos != size)
        return Fail(error, "trailing bytes in TES3 plugin");

    std::unordered_map<std::string, uint32_t> byId;
    std::unordered_map<std::string, uint32_t> byLowerId;
    for (const EsmObject &obj : out.objects) {
        if (obj.editorId.empty())
            continue;
        byId.emplace(obj.editorId, obj.formId);
        byLowerId.emplace(LowerAscii(obj.editorId), obj.formId);
    }
    for (EsmCell &cell : out.cells) {
        for (EsmRef &ref : cell.refs) {
            if (ref.baseFormId != 0 || ref.baseEditorId.empty())
                continue;
            const auto exact = byId.find(ref.baseEditorId);
            if (exact != byId.end()) {
                ref.baseFormId = exact->second;
            } else {
                const auto lower = byLowerId.find(LowerAscii(ref.baseEditorId));
                if (lower != byLowerId.end())
                    ref.baseFormId = lower->second;
            }
        }
    }
    if (!indexLandByOffset) {
        for (EsmDialogue &dialogue : out.dialogues) {
            if (!dialogue.infos.empty())
                OrderDialogueInfos(dialogue.infos);
        }
    }
    if (out.cells.empty() && requireCells)
        return Fail(error, "ESM contains no CELL records");
    return true;
}

struct Tes4Context {
    uint32_t activeCell = 0;
    uint32_t parentCell = 0;
    uint32_t worldspace = 0;
    int32_t gridX = 0;
    int32_t gridY = 0;
    bool exterior = false;
    size_t activeDialogue = static_cast<size_t>(-1);
};

void EnterTes4Group(int32_t groupType, const uint8_t *header, Tes4Context &context)
{
    const uint32_t labelId = LeU32(header + 8);
    if (groupType == 0) {
        context = Tes4Context{};
    } else if (groupType == 1) {
        context.worldspace = labelId;
        context.activeCell = 0;
        context.parentCell = 0;
        context.gridX = 0;
        context.gridY = 0;
        context.exterior = false;
        context.activeDialogue = static_cast<size_t>(-1);
    } else if (groupType == 2 || groupType == 3) {
        context.activeCell = 0;
        context.parentCell = 0;
        context.gridX = 0;
        context.gridY = 0;
        context.exterior = false;
        context.activeDialogue = static_cast<size_t>(-1);
    } else if (groupType == 4 || groupType == 5) {
        context.gridX = static_cast<int16_t>(LeU16(header + 8));
        context.gridY = static_cast<int16_t>(LeU16(header + 10));
        context.activeCell = 0;
        context.parentCell = 0;
        context.exterior = true;
        context.activeDialogue = static_cast<size_t>(-1);
    } else if (groupType == 6 || groupType == 8 || groupType == 9 || groupType == 10) {
        context.activeCell = labelId;
        context.parentCell = labelId;
        context.activeDialogue = static_cast<size_t>(-1);
    } else if (groupType == 7) {
        // Topic Children: preserve context.activeDialogue for child INFO records.
    }
}

bool IsPrintablePathString(const uint8_t *body, size_t size)
{
    if (body == nullptr || size == 0)
        return false;
    size_t len = 0;
    bool sawDot = false;
    while (len < size && body[len] != 0) {
        if (body[len] < 0x20 || body[len] > 0x7e)
            return false;
        if (body[len] == '.')
            sawDot = true;
        ++len;
    }
    if (len == 0 || !sawDot)
        return false;
    for (size_t i = len; i < size; ++i) {
        if (body[i] != 0)
            return false;
    }
    return true;
}

bool IsTes4RefType(const std::string &type)
{
    return type == "REFR" || type == "ACHR" || type == "ACRE";
}

uint32_t FourCc(const char *s)
{
    return uint32_t(uint8_t(s[0])) | (uint32_t(uint8_t(s[1])) << 8) |
           (uint32_t(uint8_t(s[2])) << 16) | (uint32_t(uint8_t(s[3])) << 24);
}

bool IsKnownTes4Sig(uint32_t sig)
{
    static const std::unordered_set<uint32_t> kKnown = []() {
        static const char *const tags[] = {
            // Core / non-object
            "CELL", "WRLD", "LTEX", "TXST", "DIAL", "INFO", "SCEN", "PGRD", "NAVM",
            "REFR", "ACHR", "ACRE",
            // Supported object types
            "STAT", "NPC_", "DOOR", "CONT", "WEAP", "ARMO", "ALCH", "AMMO", "MISC", "BOOK",
            "INGR", "LIGH", "ACTI", "CLOT", "APPA", "LOCK", "PROB", "REPA", "CREA", "RACE",
            "CLAS", "SKIL", "FACT", "SPEL", "ENCH", "MGEF", "REGN", "BSGN", "GLOB", "GMST",
            "LEVI", "LEVC", "SNDG", "SOUN",
            // Extra TES4/TES5/FO4/SF object types
            "ACHI", "ACBS", "ARTO", "ASPC", "ASTP", "AWPM", "CUIS", "ESHP", "EXPB", "FLTS",
            "HAZD", "IDLM", "KEYM", "LVLN", "LVLQ", "LVLI", "MACT", "MSWP", "PAPF", "RFCT",
            "TACT", "NAVI", "CLMT", "RGDL", "DOBJ", "EQUP", "MSTT", "FURN", "FLOR", "TREE",
            "SLGM", "SCRL", "PROJ", "ARMA", "HDPT", "OTFT", "PACK", "QUST", "SCPT", "CLFM", "WTHR",
            "WTHS", "IMGS", "IMAD", "WATR", "LGTM", "GRAS", "SNDR", "SNCT", "MUSC", "MUST",
            "FLST", "KYWD", "SHOU", "PERK", "DLBR", "DLVW", "MESG", "VOLI", "LENS", "GDRY",
            "FOGV", "ATMO", "BIOM", "PNDT", "STDT", "SUNP", "PDCL", "MATO", "GBFM", "PKIN", "AVIF",
        };
        std::unordered_set<uint32_t> s;
        s.reserve(sizeof(tags) / sizeof(tags[0]) * 2u);
        for (const char *t : tags)
            s.insert(FourCc(t));
        return s;
    }();
    return kKnown.find(sig) != kKnown.end();
}

bool IsKnownTes4Record(const std::string &type)
{
    if (type.size() != 4)
        return false;
    return IsKnownTes4Sig(FourCc(type.data()));
}

void ParseTes5AlternateTextures(const uint8_t *body, size_t size, std::vector<EsmSkyrimAltTexture> &out)
{
    if (size < 4)
        return;
    const uint32_t count = LeU32(body);
    if (count > 256u)
        return;
    size_t pos = 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 4 > size)
            return;
        const uint32_t nameLength = LeU32(body + pos);
        pos += 4;
        if (nameLength > 1024u || pos + nameLength + 8 > size)
            return;
        EsmSkyrimAltTexture entry;
        entry.shapeName.assign(reinterpret_cast<const char *>(body + pos), nameLength);
        while (!entry.shapeName.empty() && entry.shapeName.back() == '\0')
            entry.shapeName.pop_back();
        pos += nameLength;
        entry.textureSetFormId = LeU32(body + pos);
        entry.index = LeU32(body + pos + 4);
        pos += 8;
        if (!entry.shapeName.empty() && entry.textureSetFormId != 0)
            out.push_back(std::move(entry));
    }
}

// Deliberately bounds-checked so malformed VMAD tails never abort a plugin load.
struct VmadReader {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t pos = 0;

    bool U8(uint8_t &v)
    {
        if (pos + 1 > size)
            return false;
        v = data[pos++];
        return true;
    }
    bool U16(uint16_t &v)
    {
        if (pos + 2 > size)
            return false;
        v = LeU16(data + pos);
        pos += 2;
        return true;
    }
    bool U32(uint32_t &v)
    {
        if (pos + 4 > size)
            return false;
        v = LeU32(data + pos);
        pos += 4;
        return true;
    }
    bool I16(int16_t &v)
    {
        uint16_t raw = 0;
        if (!U16(raw))
            return false;
        v = static_cast<int16_t>(raw);
        return true;
    }
    bool I32(int32_t &v)
    {
        uint32_t raw = 0;
        if (!U32(raw))
            return false;
        v = static_cast<int32_t>(raw);
        return true;
    }
    bool F32(float &v)
    {
        if (pos + 4 > size)
            return false;
        v = LeF32(data + pos);
        pos += 4;
        return true;
    }
    bool Skip(size_t count)
    {
        if (count > size - pos)
            return false;
        pos += count;
        return true;
    }
    bool WString(std::string &out)
    {
        out.clear();
        uint16_t length = 0;
        if (!U16(length))
            return false;
        if (length == 0)
            return true;
        if (size_t(length) > size - pos)
            return false;
        out.assign(reinterpret_cast<const char *>(data + pos), length);
        pos += length;
        while (!out.empty() && out.back() == '\0')
            out.pop_back();
        return true;
    }
};

bool ParseVmadScripts(VmadReader &reader, uint16_t version, uint16_t objectFormat,
                      std::vector<EsmVmAdScript> &out)
{
    uint16_t scriptCount = 0;
    if (!reader.U16(scriptCount) || scriptCount > 4096u)
        return false;
    out.reserve(scriptCount);
    for (uint16_t si = 0; si < scriptCount; ++si) {
        EsmVmAdScript script;
        if (!reader.WString(script.name))
            return false;
        script.status = 0;
        if (version >= 4 && !reader.U8(script.status))
            return false;
        uint16_t propCount = 0;
        if (!reader.U16(propCount) || propCount > 4096u)
            return false;
        script.properties.reserve(propCount);
        for (uint16_t pi = 0; pi < propCount; ++pi) {
            EsmVmAdProperty prop;
            if (!reader.WString(prop.name))
                return false;
            uint8_t propType = 0;
            if (!reader.U8(propType))
                return false;
            prop.status = 1;
            if (version >= 4 && !reader.U8(prop.status))
                return false;
            switch (propType) {
            case 1: { // Object: 8 bytes, layout depends on objectFormat
                if (reader.pos + 8 > reader.size)
                    return false;
                const uint8_t *raw = reader.data + reader.pos;
                if (objectFormat == 2) {
                    prop.alias = static_cast<int16_t>(LeU16(raw + 2));
                    prop.objectFormId = LeU32(raw + 4);
                } else {
                    prop.objectFormId = LeU32(raw);
                    prop.alias = static_cast<int16_t>(LeU16(raw + 4));
                }
                reader.pos += 8;
                prop.typeName = "Object";
                break;
            }
            case 2:
                if (!reader.WString(prop.stringValue))
                    return false;
                prop.typeName = "String";
                break;
            case 3:
                if (!reader.I32(prop.intValue))
                    return false;
                prop.typeName = "Int";
                break;
            case 4:
                if (!reader.F32(prop.floatValue))
                    return false;
                prop.typeName = "Float";
                break;
            case 5: {
                uint8_t flag = 0;
                if (!reader.U8(flag))
                    return false;
                prop.boolValue = flag != 0;
                prop.typeName = "Bool";
                break;
            }
            case 11:
            case 12:
            case 13:
            case 14:
            case 15: { // arrays: count followed by fixed-size or wstring items
                uint32_t count = 0;
                if (!reader.U32(count) || count > 1000000u)
                    return false;
                for (uint32_t ai = 0; ai < count; ++ai) {
                    if (propType == 12) {
                        std::string ignored;
                        if (!reader.WString(ignored))
                            return false;
                    } else {
                        const size_t itemBytes = propType == 11 ? 8u : (propType == 15 ? 1u : 4u);
                        if (!reader.Skip(itemBytes))
                            return false;
                    }
                }
                prop.typeName = "Array";
                break;
            }
            case 6: { // Variable (FO4/SF: WString)
                if (!reader.WString(prop.stringValue))
                    return false;
                prop.typeName = "Variable";
                break;
            }
            case 7: { // Struct (nested property list)
                uint32_t fieldCount = 0;
                if (!reader.U32(fieldCount) || fieldCount > 4096u)
                    return false;
                for (uint32_t fi = 0; fi < fieldCount; ++fi) {
                    std::string fName;
                    uint8_t fType = 0, fStatus = 0;
                    if (!reader.WString(fName) || !reader.U8(fType) ||
                        (version >= 5 && !reader.U8(fStatus)))
                        return false;
                    // Conservative skip for nested struct members of known primitive types.
                    if (fType == 1) {
                        if (!reader.Skip(objectFormat == 2 ? 8u : 8u)) return false;
                    } else if (fType == 2 || fType == 6) {
                        std::string s;
                        if (!reader.WString(s)) return false;
                    } else if (fType == 3 || fType == 4) {
                        if (!reader.Skip(4u)) return false;
                    } else if (fType == 5) {
                        if (!reader.Skip(1u)) return false;
                    } else {
                        return false;
                    }
                }
                prop.typeName = "Struct";
                break;
            }
            case 17: { // StructArray
                uint32_t count = 0;
                if (!reader.U32(count) || count > 100000u)
                    return false;
                for (uint32_t si = 0; si < count; ++si) {
                    uint32_t fieldCount = 0;
                    if (!reader.U32(fieldCount) || fieldCount > 4096u)
                        return false;
                    for (uint32_t fi = 0; fi < fieldCount; ++fi) {
                        std::string fName;
                        uint8_t fType = 0, fStatus = 0;
                        if (!reader.WString(fName) || !reader.U8(fType) ||
                            (version >= 5 && !reader.U8(fStatus)))
                            return false;
                        if (fType == 1) {
                            if (!reader.Skip(8u)) return false;
                        } else if (fType == 2 || fType == 6) {
                            std::string s;
                            if (!reader.WString(s)) return false;
                        } else if (fType == 3 || fType == 4) {
                            if (!reader.Skip(4u)) return false;
                        } else if (fType == 5) {
                            if (!reader.Skip(1u)) return false;
                        } else {
                            return false;
                        }
                    }
                }
                prop.typeName = "StructArray";
                break;
            }
            default:
                return false;
            }
            script.properties.push_back(std::move(prop));
        }
        out.push_back(std::move(script));
    }
    return true;
}

bool ParseVmad(const uint8_t *body, size_t size, const std::string &recordType, EsmVmAd &out)
{
    out = EsmVmAd{};
    if (body == nullptr || size < 6)
        return false;
    VmadReader reader{body, size, 0};
    uint16_t objectFormat = 0;
    if (!reader.U16(out.version) || !reader.U16(objectFormat))
        return false;
    out.objectFormat = static_cast<uint8_t>(objectFormat);
    if (!ParseVmadScripts(reader, out.version, objectFormat, out.scripts))
        return false;
    out.present = true;
    if (reader.pos >= reader.size)
        return true;
    if (recordType == "INFO" || recordType == "PACK") {
        uint8_t unknown = 0;
        if (!reader.U8(unknown) || !reader.U8(out.fragmentFlags))
            return false;
        if (!reader.WString(out.fragmentFile))
            return false;
        const uint8_t flags = out.fragmentFlags;
        for (int bit = 0; bit < 8; ++bit) {
            if ((flags & (1u << bit)) == 0)
                continue;
            EsmVmAdFragment fragment;
            uint8_t fragUnknown = 0;
            if (!reader.U8(fragUnknown) || !reader.WString(fragment.scriptName) ||
                !reader.WString(fragment.functionName))
                return false;
            out.fragments.push_back(std::move(fragment));
        }
        return true;
    }
    if (recordType == "QUST") {
        uint8_t unknown = 0;
        uint16_t fragmentCount = 0;
        if (!reader.U8(unknown) || !reader.U16(fragmentCount) || fragmentCount > 4096u)
            return false;
        if (!reader.WString(out.fragmentFile))
            return false;
        out.fragments.reserve(fragmentCount);
        for (uint16_t i = 0; i < fragmentCount; ++i) {
            EsmVmAdFragment fragment;
            uint8_t fragUnknown = 0;
            if (!reader.U16(fragment.stageIndex) || !reader.I16(fragment.unknown) ||
                !reader.I32(fragment.logEntry) || !reader.U8(fragUnknown) ||
                !reader.WString(fragment.scriptName) || !reader.WString(fragment.functionName))
                return false;
            out.fragments.push_back(std::move(fragment));
        }
        if (reader.pos < reader.size) {
            uint16_t aliasCount = 0;
            if (!reader.U16(aliasCount) || aliasCount > 4096u)
                return false;
            for (uint16_t a = 0; a < aliasCount; ++a) {
                uint8_t object[8] = {};
                uint16_t aliasVersion = 0, aliasObjFormat = 0;
                for (int k = 0; k < 8; ++k)
                    if (!reader.U8(object[k]))
                        return false;
                if (!reader.U16(aliasVersion) || !reader.U16(aliasObjFormat))
                    return false;
                std::vector<EsmVmAdScript> aliasScripts;
                if (!ParseVmadScripts(reader, aliasVersion, aliasObjFormat, aliasScripts))
                    return false;
                for (EsmVmAdScript &s : aliasScripts)
                    out.scripts.push_back(std::move(s));
            }
        }
        return true;
    }
    return true; // unknown trailing sections are ignored for other record types
}

bool ParseSkyrimCtda(const uint8_t *body, size_t size, EsmSkyrimCondition &out)
{
    out = EsmSkyrimCondition{};
    if (body == nullptr || size < 20)
        return false;
    out.operatorFlags = body[0];
    if (size == 28) {
        // Sunforge compact layout: function index u32 at +4, param1 at +8, value f32 at +24.
        out.function = static_cast<uint16_t>(LeU32(body + 4) & 0xffffu);
        out.param1 = LeU32(body + 8);
        out.param2 = LeU32(body + 12);
        out.comparisonValue = LeF32(body + 24);
    } else {
        out.comparisonValue = LeF32(body + 4);
        out.function = LeU16(body + 8);
        out.param1 = LeU32(body + 12);
        out.param2 = LeU32(body + 16);
    }
    return true;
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
    const uint8_t *xclc = nullptr;
    size_t xclcSize = 0;
    const uint8_t *xclw = nullptr;
    size_t xclwSize = 0;
    const uint8_t *dnam = nullptr;
    size_t dnamSize = 0;
    const uint8_t *nam4 = nullptr;
    size_t nam4Size = 0;
    const uint8_t *xscl = nullptr;
    size_t xsclSize = 0;
    std::string tx00;
    bool hasTx00 = false;
    std::array<std::string, 8> txSlots{};
    bool hasAnyTxSlot = false;
    uint32_t tnam = 0;
    bool hasTnam = false;
    std::string bnam;
    bool hasBnam = false;
    std::string icon;
    bool hasIcon = false;
    uint8_t ltexFriction = 0;
    uint8_t ltexRestitution = 0;
    uint8_t ltexSpecExp = 0;
    std::vector<uint32_t> ltexGrass;
    bool hasTrdt = false;
    uint32_t trdtEmotionType = 0;
    uint32_t trdtEmotionValue = 0;
    uint8_t trdtResponseNumber = 0;
    // TES4/TES5 actor/appearance subrecords.
    const uint8_t *acbs = nullptr;
    size_t acbsSize = 0;
    const uint8_t *bod2 = nullptr;
    size_t bod2Size = 0;
    const uint8_t *bodt = nullptr;
    size_t bodtSize = 0;
    const uint8_t *bo64 = nullptr;
    size_t bo64Size = 0;
    uint32_t rnam = 0;
    bool hasRnam = false;
    uint32_t tplt = 0;
    bool hasTplt = false;
    uint32_t doft = 0;
    bool hasDoft = false;
    uint32_t soft = 0;
    bool hasSoft = false;
    uint32_t ftst = 0;
    bool hasFtst = false;
    uint32_t hclf = 0;
    bool hasHclf = false;
    uint32_t wnam = 0;
    bool hasWnam = false;
    uint32_t hpPnam = 0;
    bool hasHpPnam = false;
    uint32_t hpTnam = 0;
    bool hasHpTnam = false;
    std::vector<uint32_t> hpHnamRefs;
    uint8_t dataByte = 0;
    bool hasDataByte = false;
    std::vector<uint32_t> pnamValues;
    std::vector<std::pair<uint32_t, int32_t>> cnto;
    std::vector<uint32_t> modlRefs;
    std::vector<uint32_t> inamRefs;
    std::vector<std::string> anamStrings;
    std::vector<std::pair<uint32_t, uint32_t>> headPairs;
    uint32_t pendingIndx = 0;
    bool hasPendingIndx = false;
    std::string mod2Str;
    std::string mod3Str;
    uint32_t nam0 = 0;
    uint32_t nam1 = 0;
    const uint8_t *nam1Data = nullptr;
    size_t nam1Size = 0;
    bool hasNam0 = false;
    bool hasNam1 = false;
    std::vector<EsmSkyrimAltTexture> maleAltTextures;
    std::vector<EsmSkyrimAltTexture> femaleAltTextures;
    uint32_t lvld = 0;
    uint32_t lvlf = 0;
    bool hasLvld = false;
    bool hasLvlf = false;
    std::vector<EsmLevelItem> lvItems;
    // TES4/TES5 PACK / XESP fields.
    const uint8_t *pkdt = nullptr;
    size_t pkdtSize = 0;
    const uint8_t *psdt = nullptr;
    size_t psdtSize = 0;
    bool hasPkcu = false;
    uint32_t pkcTemplate = 0;
    int32_t pkcVersion = 0;
    std::vector<EsmSkyrimPackageLocation> pldtLocations;
    uint32_t ptdaRef = 0;
    std::vector<uint32_t> pkidRefs;
    bool hasCtda = false;
    std::vector<EsmSkyrimCondition> packConditions;
    bool hasXesp = false;
    uint32_t xespParent = 0;
    uint32_t xespFlags = 0;
    // Starfield BETH reflection payloads (WTHS / IMGS / VOLI)
    const uint8_t *refl = nullptr;
    size_t reflSize = 0;
    const uint8_t *rdif = nullptr;
    size_t rdifSize = 0;
    uint32_t rfdp = 0;
    // TES5 dialog / VMAD / cell location / CLFM / GLOB captures.
    const uint8_t *cnam = nullptr;
    size_t cnamSize = 0;
    const uint8_t *vmad = nullptr;
    size_t vmadSize = 0;
    uint32_t xlcn = 0;
    bool hasXlcn = false;
    uint32_t ltmp = 0;
    bool hasLtmp = false;
    const uint8_t *xcll = nullptr;
    size_t xcllSize = 0;
    const uint8_t *dalc = nullptr;
    size_t dalcSize = 0;
    const uint8_t *dat2 = nullptr;
    size_t dat2Size = 0;
    const uint8_t *fnamRaw = nullptr;
    size_t fnamRawSize = 0;
    const uint8_t *rdwt = nullptr;
    size_t rdwtSize = 0;
    const uint8_t *wlst = nullptr;
    size_t wlstSize = 0;
    const uint8_t *wslt = nullptr;
    size_t wsltSize = 0;
    const uint8_t *pgrp = nullptr;
    size_t pgrpSize = 0;
    const uint8_t *pgrr = nullptr;
    size_t pgrrSize = 0;
    std::vector<uint32_t> xclrRegions;
    uint32_t wrldWnam = 0;
    bool hasWrldWnam = false;
    const uint8_t *hnam = nullptr;
    size_t hnamSize = 0;
    const uint8_t *pnam = nullptr;
    size_t pnamSize = 0;
    const uint8_t *nam0Raw = nullptr;
    size_t nam0RawSize = 0;
    const uint8_t *anamRaw = nullptr;
    size_t anamRawSize = 0;
    const uint8_t *tnamRaw = nullptr;
    size_t tnamRawSize = 0;
    uint32_t dialFirstInfo = 0;
    bool hasDialFirstInfo = false;
    uint32_t infoSpeaker = 0;
    bool hasInfoSpeaker = false;
    std::vector<EsmSkyrimCondition> ctdaConditions;
    char globType = 0;
    bool hasGlobType = false;
    float globValue = 0.0f;
    bool hasGlobValue = false;
    // Starfield spaceship (GBFM) / pack-in (PKIN) capture.
    std::vector<uint8_t> shipBuo4;
    std::vector<uint32_t> shipBodc;
    uint32_t shipBodm = 0;
    uint32_t shipBoid = 0;
    uint32_t shipShwb[3] = {0, 0, 0};
    bool hasShipShwb = false;
    uint32_t shipHull = 0;
    bool hasShipHull = false;
    std::vector<EsmShipPrps> shipPrps;
    std::vector<uint32_t> shipFlkw;
    std::vector<uint32_t> shipFlfm;
    std::vector<std::pair<uint32_t, uint32_t>> shipFlSequence;
    std::vector<uint8_t> shipStrd;
    std::vector<uint8_t> shipNvnm;
    uint32_t pkinCnam = 0;
    bool hasPkinCnam = false;
    std::string pkinFltr;
    std::vector<uint32_t> pkinKwda;
    uint32_t shipAiActor = 0;
    bool hasShipAiActor = false;
    // Starfield STDT / PNDT capture.
    const uint8_t *stdtStarData = nullptr;
    size_t stdtStarDataSize = 0;
    std::string stdtAnam;
    bool hasStdtBnam = false;
    std::array<float, 3> stdtBnam{};
    uint32_t stdtDnam = 0;
    bool hasStdtDnam = false;
    uint32_t stdtEnam = 0;
    bool hasStdtEnam = false;
    uint32_t stdtPnam = 0;
    bool hasStdtPnam = false;
    bool hasPndtFnam = false;
    uint32_t pndtFlags = 0;
    std::string pndtAnam;
    bool hasPndtGnam = false;
    std::array<uint32_t, 3> pndtGnam{};
    std::string pndtPlanetType;
    float pndtTemp = 0.0f;
    float pndtDens = 1.0f;
    float pndtPhla = 1.0f;
    uint32_t pndtRscs = 0;
    std::vector<std::vector<uint8_t>> pndtRepeatedFnam;
    std::vector<EsmPlanetLandingSite> pndtLandingSites;
    // Starfield WEAP subrecords (WDMG / DAMA / WFIR).
    bool hasWeapWdmg = false;
    float weapDamage = 0.0f;
    float weapMinRange = 0.0f;
    float weapMaxRange = 0.0f;
    bool hasWeapWfir = false;
    float weapFireDelay = 0.0f;
    float weapFireRate = 0.0f;
    float weapShieldDamage = 0.0f;
    // Starfield NPC_ ZNAM/AIDT & CSTY CSTN/CSSD.
    uint32_t npcZnam = 0;
    bool hasNpcZnam = false;
    uint8_t npcAidt[7] = {};
    bool hasNpcAidt = false;
    float cstyCstn[8] = {};
    bool hasCstyCstn = false;
    float cstyCssd[3] = {};
    bool hasCstyCssd = false;
    // TES4/FO3 ObScript + QUST capture.
    uint32_t scriFormId = 0;
    std::vector<EsmObScriptData> obScripts;
    uint32_t pendingSlsdIndex = 0;
    bool pendingSlsdIsInt = true;
    bool hasPendingSlsd = false;
    bool inQuestAlias = false;
    EsmQuestData quest;
};

bool ParseSubrecords(const uint8_t *payload, size_t payloadSize, const std::string &recordType, bool localized,
                     const EsmStringsTable *strings, ParsedSubrecords &out, std::string &error)
{
    size_t pos = 0;
    std::string componentName;
    while (pos + 6 <= payloadSize) {
        const char *type = reinterpret_cast<const char *>(payload + pos);
        uint32_t size = LeU16(payload + pos + 4);
        pos += 6;
        if (std::memcmp(type, "XXXX", 4) == 0 && size == 4) {
            if (pos + 4 > payloadSize)
                return Fail(error, "truncated XXXX subrecord");
            const uint32_t extendedSize = LeU32(payload + pos);
            pos += 4;
            if (pos + 6 > payloadSize)
                return Fail(error, "missing subrecord after XXXX");
            type = reinterpret_cast<const char *>(payload + pos);
            const uint16_t zeroSize = LeU16(payload + pos + 4);
            pos += 6;
            if (zeroSize != 0)
                return Fail(error, "XXXX subrecord must be followed by a zero-size field");
            size = extendedSize;
        }
        if (pos + size > payloadSize)
            return Fail(error, "subrecord extends past record payload");
        const uint8_t *body = payload + pos;
        if (std::memcmp(type, "BFCB", 4) == 0)
            componentName = ZString(body, size);
        else if (std::memcmp(type, "BFCE", 4) == 0)
            componentName.clear();
        if (std::memcmp(type, "EDID", 4) == 0) {
            out.editorId = ZString(body, size);
        } else if (std::memcmp(type, "FULL", 4) == 0) {
            if (localized && size == 4) {
                if (strings != nullptr) {
                    if (const std::string *resolved = strings->Find(LeU32(body), EsmStringsTable::Type::LString))
                        out.fullName = *resolved;
                }
            } else {
                out.fullName = ZString(body, size);
            }
        } else if (std::memcmp(type, "MODL", 4) == 0) {
            // ARMO MODL is a list of ARMA form IDs, not a model path.
            if (recordType != "ARMO" && IsPrintablePathString(body, size))
                out.modelPath = ZString(body, size);
        } else if (std::memcmp(type, "MOD2", 4) == 0) {
            if (IsPrintablePathString(body, size))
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
        } else if (std::memcmp(type, "XCLC", 4) == 0) {
            out.xclc = body;
            out.xclcSize = size;
        } else if (std::memcmp(type, "XCLW", 4) == 0) {
            out.xclw = body;
            out.xclwSize = size;
        } else if (std::memcmp(type, "DNAM", 4) == 0) {
            out.dnam = body;
            out.dnamSize = size;
        } else if (std::memcmp(type, "NAM4", 4) == 0) {
            out.nam4 = body;
            out.nam4Size = size;
        } else if (std::memcmp(type, "TX0", 3) == 0 && type[3] >= '0' && type[3] <= '7') {
            const size_t slot = static_cast<size_t>(type[3] - '0');
            out.txSlots[slot] = ZString(body, size);
            out.hasAnyTxSlot = true;
            if (slot == 0) {
                out.tx00 = out.txSlots[0];
                out.hasTx00 = true;
            }
        } else if ((recordType == "CLMT" || recordType == "IMGS") && std::memcmp(type, "TNAM", 4) == 0) {
            out.tnamRaw = body;
            out.tnamRawSize = size;
        } else if (std::memcmp(type, "TNAM", 4) == 0 && size >= 4) {
            out.tnam = LeU32(body);
            out.hasTnam = true;
        } else if (recordType == "LTEX" && std::memcmp(type, "BNAM", 4) == 0 && size > 0) {
            out.bnam = ZString(body, size);
            out.hasBnam = !out.bnam.empty();
        } else if (recordType == "LTEX" && std::memcmp(type, "ICON", 4) == 0 && size > 0) {
            out.icon = ZString(body, size);
            out.hasIcon = !out.icon.empty();
        } else if (recordType == "LTEX" && std::memcmp(type, "HNAM", 4) == 0 && size >= 2) {
            out.ltexFriction = body[0];
            out.ltexRestitution = body[1];
        } else if (recordType == "LTEX" && std::memcmp(type, "SNAM", 4) == 0 && size >= 1) {
            out.ltexSpecExp = body[0];
        } else if (recordType == "LTEX" && std::memcmp(type, "GNAM", 4) == 0 && size >= 4) {
            out.ltexGrass.push_back(LeU32(body));
        } else if (std::memcmp(type, "XSCL", 4) == 0) {
            out.xscl = body;
            out.xsclSize = size;
        } else if (std::memcmp(type, "CNAM", 4) == 0) {
            out.cnam = body;
            out.cnamSize = size;
        } else if (std::memcmp(type, "VMAD", 4) == 0) {
            out.vmad = body;
            out.vmadSize = size;
        } else if (std::memcmp(type, "XLCN", 4) == 0 && size >= 4) {
            out.xlcn = LeU32(body);
            out.hasXlcn = true;
        } else if (recordType == "CELL" && std::memcmp(type, "LTMP", 4) == 0 && size >= 4) {
            out.ltmp = LeU32(body);
            out.hasLtmp = true;
        } else if (recordType == "CELL" && std::memcmp(type, "XCLL", 4) == 0) {
            out.xcll = body;
            out.xcllSize = size;
        } else if (recordType == "CELL" && std::memcmp(type, "XCLR", 4) == 0) {
            for (size_t off = 0; off + 4 <= size; off += 4)
                out.xclrRegions.push_back(LeU32(body + off));
        } else if (recordType == "WRLD" && std::memcmp(type, "WNAM", 4) == 0 && size >= 4) {
            out.wrldWnam = LeU32(body);
            out.hasWrldWnam = true;
        } else if (recordType == "LGTM" && std::memcmp(type, "DALC", 4) == 0) {
            out.dalc = body;
            out.dalcSize = size;
        } else if (recordType == "LIGH" && std::memcmp(type, "DAT2", 4) == 0) {
            out.dat2 = body;
            out.dat2Size = size;
        } else if (recordType == "LIGH" && std::memcmp(type, "FNAM", 4) == 0) {
            out.fnamRaw = body;
            out.fnamRawSize = size;
        } else if (recordType == "REGN" && std::memcmp(type, "RDWT", 4) == 0) {
            out.rdwt = body;
            out.rdwtSize = size;
        } else if (recordType == "CLMT" && std::memcmp(type, "WLST", 4) == 0) {
            out.wlst = body;
            out.wlstSize = size;
        } else if (recordType == "CLMT" && std::memcmp(type, "WSLT", 4) == 0) {
            out.wslt = body;
            out.wsltSize = size;
        } else if (recordType == "PGRD" && std::memcmp(type, "PGRP", 4) == 0) {
            out.pgrp = body;
            out.pgrpSize = size;
        } else if (recordType == "PGRD" && std::memcmp(type, "PGRR", 4) == 0) {
            out.pgrr = body;
            out.pgrrSize = size;
        } else if (recordType == "IMGS" && std::memcmp(type, "HNAM", 4) == 0) {
            out.hnam = body;
            out.hnamSize = size;
        } else if (recordType == "WTHR" && std::memcmp(type, "PNAM", 4) == 0) {
            out.pnam = body;
            out.pnamSize = size;
        } else if (recordType == "WTHR" && std::memcmp(type, "NAM0", 4) == 0) {
            out.nam0Raw = body;
            out.nam0RawSize = size;
        } else if (recordType == "WATR" && std::memcmp(type, "ANAM", 4) == 0) {
            out.anamRaw = body;
            out.anamRawSize = size;
        } else if ((recordType == "WTHS" || recordType == "IMGS" || recordType == "VOLI" || recordType == "SUNP") &&
                   std::memcmp(type, "REFL", 4) == 0) {
            out.refl = body;
            out.reflSize = size;
        } else if ((recordType == "WTHS" || recordType == "IMGS" || recordType == "VOLI" || recordType == "SUNP") &&
                   std::memcmp(type, "RDIF", 4) == 0) {
            out.rdif = body;
            out.rdifSize = size;
        } else if ((recordType == "WTHS" || recordType == "IMGS" || recordType == "VOLI" || recordType == "SUNP") &&
                   std::memcmp(type, "RFDP", 4) == 0 && size >= 4) {
            out.rfdp = LeU32(body);
        }
        if (recordType == "WEAP") {
            if (std::memcmp(type, "WDMG", 4) == 0 && size >= 12) {
                out.hasWeapWdmg = true;
                std::memcpy(&out.weapDamage, body, 4);
                std::memcpy(&out.weapMinRange, body + 4, 4);
                std::memcpy(&out.weapMaxRange, body + 8, 4);
            } else if (std::memcmp(type, "WFIR", 4) == 0 && size >= 25) {
                out.hasWeapWfir = true;
                std::memcpy(&out.weapFireDelay, body + 11, 4);
                std::memcpy(&out.weapFireRate, body + 21, 4);
            } else if (std::memcmp(type, "DAMA", 4) == 0 && size >= 8) {
                const size_t stride = (size % 12u == 0u) ? 12u : 8u;
                for (size_t d = 0; d + 8 <= size; d += stride) {
                    const uint32_t dmgt = LeU32(body + d);
                    const uint32_t amount = LeU32(body + d + 4);
                    if (dmgt == 0x0001ede8u) // dtShield
                        out.weapShieldDamage += static_cast<float>(amount);
                }
            }
        }
        if (recordType == "GBFM") {
            if (std::memcmp(type, "BUO4", 4) == 0) {
                out.shipBuo4.assign(body, body + size);
            } else if (std::memcmp(type, "BODC", 4) == 0 && size >= 4) {
                out.shipBodc.push_back(LeU32(body));
            } else if (std::memcmp(type, "BODM", 4) == 0 && size >= 4) {
                out.shipBodm = LeU32(body);
            } else if (std::memcmp(type, "BOID", 4) == 0 && size >= 4) {
                out.shipBoid = LeU32(body);
            } else if (std::memcmp(type, "SHWB", 4) == 0 && size >= 12) {
                out.shipShwb[0] = LeU32(body);
                out.shipShwb[1] = LeU32(body + 4);
                out.shipShwb[2] = LeU32(body + 8);
                out.hasShipShwb = true;
            } else if (std::memcmp(type, "HULL", 4) == 0 && size >= 4) {
                out.shipHull = LeU32(body);
                out.hasShipHull = true;
            } else if (std::memcmp(type, "PRPS", 4) == 0) {
                for (size_t p = 0; p + 12 <= size; p += 12) {
                    EsmShipPrps e;
                    e.avif = LeU32(body + p);
                    std::memcpy(&e.value, body + p + 4, 4);
                    out.shipPrps.push_back(e);
                }
            } else if (std::memcmp(type, "FLKW", 4) == 0 && size >= 4) {
                const uint32_t kw = LeU32(body);
                out.shipFlkw.push_back(kw);
                out.shipFlSequence.push_back({0u, kw});
            } else if (std::memcmp(type, "FLFM", 4) == 0 && size >= 4) {
                const uint32_t form = LeU32(body);
                out.shipFlfm.push_back(form);
                out.shipFlSequence.push_back({1u, form});
            } else if (std::memcmp(type, "STRD", 4) == 0) {
                out.shipStrd.assign(body, body + size);
            } else if (std::memcmp(type, "NVNM", 4) == 0) {
                out.shipNvnm.assign(body, body + size);
            } else if (std::memcmp(type, "SAIA", 4) == 0 && size >= 4 &&
                       componentName == "BGSSpaceshipAIActor_Component") {
                out.shipAiActor = LeU32(body);
                out.hasShipAiActor = true;
            }
        }
        if (recordType == "PKIN") {
            if (std::memcmp(type, "CNAM", 4) == 0 && size >= 4) {
                out.pkinCnam = LeU32(body);
                out.hasPkinCnam = true;
            } else if (std::memcmp(type, "FLTR", 4) == 0) {
                out.pkinFltr = ZString(body, size);
            } else if (std::memcmp(type, "KWDA", 4) == 0) {
                for (size_t p = 0; p + 4 <= size; p += 4)
                    out.pkinKwda.push_back(LeU32(body + p));
            }
        }
        if (recordType == "STDT") {
            if (std::memcmp(type, "DATA", 4) == 0 && componentName == "BGSStarDataComponent_Component") {
                out.stdtStarData = body;
                out.stdtStarDataSize = size;
            } else if (componentName.empty() && std::memcmp(type, "ANAM", 4) == 0) {
                out.stdtAnam = ZString(body, size);
            } else if (componentName.empty() && std::memcmp(type, "BNAM", 4) == 0 && size >= 12) {
                out.hasStdtBnam = true;
                for (int k = 0; k < 3; ++k)
                    std::memcpy(&out.stdtBnam[k], body + k * 4, 4);
            } else if (componentName.empty() && std::memcmp(type, "DNAM", 4) == 0 && size >= 4) {
                out.stdtDnam = LeU32(body);
                out.hasStdtDnam = true;
            } else if (componentName.empty() && std::memcmp(type, "ENAM", 4) == 0 && size >= 4) {
                out.stdtEnam = LeU32(body);
                out.hasStdtEnam = true;
            } else if (componentName.empty() && std::memcmp(type, "PNAM", 4) == 0 && size >= 4) {
                out.stdtPnam = LeU32(body);
                out.hasStdtPnam = true;
            }
        }
        if (recordType == "PNDT") {
            if (std::memcmp(type, "GNAM", 4) == 0 && size >= 12) {
                out.hasPndtGnam = true;
                for (int k = 0; k < 3; ++k)
                    out.pndtGnam[k] = LeU32(body + k * 4);
            } else if (std::memcmp(type, "HNAM", 4) == 0 && size >= 4) {
                // Four ignored bytes, then seven u32-length-prefixed strings;
                // string 5 is the planet type (Rock, Gas G., Ice G., ...).
                size_t cursor = 4;
                for (int k = 0; k < 7 && cursor + 4 <= size; ++k) {
                    const uint32_t len = LeU32(body + cursor);
                    cursor += 4;
                    if (len > size - cursor)
                        break;
                    if (k == 5)
                        out.pndtPlanetType = ZString(body + cursor, len);
                    cursor += len;
                }
            } else if (std::memcmp(type, "FNAM", 4) == 0 && size >= 4 && !out.hasPndtFnam && size < 20u) {
                out.pndtFlags = LeU32(body);
                out.hasPndtFnam = true;
            } else if (std::memcmp(type, "FNAM", 4) == 0) {
                if (!out.hasPndtFnam && size >= 4) {
                    out.pndtFlags = LeU32(body);
                    out.hasPndtFnam = true;
                }
                out.pndtRepeatedFnam.emplace_back(body, body + size);
            } else if (std::memcmp(type, "CNAM", 4) == 0 && size >= 20) {
                for (size_t off = 0; off + 20 <= size; off += 20) {
                    EsmPlanetLandingSite site;
                    std::memcpy(&site.lat, body + off, 8);
                    std::memcpy(&site.lon, body + off + 8, 8);
                    site.worldspaceFormId = LeU32(body + off + 16);
                    if (site.worldspaceFormId != 0u)
                        out.pndtLandingSites.push_back(site);
                }
            } else if (std::memcmp(type, "ANAM", 4) == 0) {
                out.pndtAnam = ZString(body, size);
            } else if (std::memcmp(type, "TEMP", 4) == 0 && size >= 4) {
                std::memcpy(&out.pndtTemp, body, 4);
            } else if (std::memcmp(type, "DENS", 4) == 0 && size >= 4) {
                std::memcpy(&out.pndtDens, body, 4);
            } else if (std::memcmp(type, "PHLA", 4) == 0 && size >= 4) {
                std::memcpy(&out.pndtPhla, body, 4);
            } else if (std::memcmp(type, "RSCS", 4) == 0 && size >= 4) {
                out.pndtRscs = LeU32(body);
            }
        }
        if (recordType == "NPC_") {
            if (std::memcmp(type, "ACBS", 4) == 0) {
                out.acbs = body;
                out.acbsSize = size;
            } else if (std::memcmp(type, "RNAM", 4) == 0 && size >= 4) {
                out.rnam = LeU32(body);
                out.hasRnam = true;
            } else if (std::memcmp(type, "TPLT", 4) == 0 && size >= 4) {
                out.tplt = LeU32(body);
                out.hasTplt = true;
            } else if (std::memcmp(type, "DOFT", 4) == 0 && size >= 4) {
                out.doft = LeU32(body);
                out.hasDoft = true;
            } else if (std::memcmp(type, "SOFT", 4) == 0 && size >= 4) {
                out.soft = LeU32(body);
                out.hasSoft = true;
            } else if (std::memcmp(type, "FTST", 4) == 0 && size >= 4) {
                out.ftst = LeU32(body);
                out.hasFtst = true;
            } else if (std::memcmp(type, "HCLF", 4) == 0 && size >= 4) {
                out.hclf = LeU32(body);
                out.hasHclf = true;
            } else if (std::memcmp(type, "PNAM", 4) == 0) {
                for (size_t off = 0; off + 4 <= size; off += 4)
                    out.pnamValues.push_back(LeU32(body + off));
            } else if (std::memcmp(type, "CNTO", 4) == 0) {
                for (size_t off = 0; off + 8 <= size; off += 8)
                    out.cnto.push_back({LeU32(body + off), LeI32(body + off + 4)});
            } else if (std::memcmp(type, "PKID", 4) == 0 && size >= 4) {
                out.pkidRefs.push_back(LeU32(body));
            } else if (std::memcmp(type, "ZNAM", 4) == 0 && size >= 4) {
                out.npcZnam = LeU32(body);
                out.hasNpcZnam = true;
            } else if (std::memcmp(type, "AIDT", 4) == 0 && size >= 7) {
                std::memcpy(out.npcAidt, body, 7);
                out.hasNpcAidt = true;
            }
        } else if (recordType == "CSTY") {
            if (std::memcmp(type, "CSTN", 4) == 0 && size >= 32) {
                out.hasCstyCstn = true;
                for (int k = 0; k < 8; ++k)
                    std::memcpy(&out.cstyCstn[k], body + k * 4, 4);
            } else if (std::memcmp(type, "CSSD", 4) == 0 && size >= 12) {
                out.hasCstyCssd = true;
                for (int k = 0; k < 3; ++k)
                    std::memcpy(&out.cstyCssd[k], body + k * 4, 4);
            }
        } else if (recordType == "RACE") {
            if (std::memcmp(type, "ANAM", 4) == 0) {
                out.anamStrings.push_back(ZString(body, size));
            } else if (std::memcmp(type, "WNAM", 4) == 0 && size >= 4) {
                out.wnam = LeU32(body);
                out.hasWnam = true;
            } else if (std::memcmp(type, "INDX", 4) == 0 && size >= 4) {
                out.pendingIndx = LeU32(body);
                out.hasPendingIndx = true;
            } else if (std::memcmp(type, "HEAD", 4) == 0 && size >= 4) {
                if (out.hasPendingIndx)
                    out.headPairs.push_back({out.pendingIndx, LeU32(body)});
            }
        } else if (recordType == "ARMO") {
            if (std::memcmp(type, "BOD2", 4) == 0) {
                out.bod2 = body;
                out.bod2Size = size;
            } else if (std::memcmp(type, "BO64", 4) == 0) {
                out.bo64 = body;
                out.bo64Size = size;
            } else if (std::memcmp(type, "MODL", 4) == 0) {
                for (size_t off = 0; off + 4 <= size; off += 4)
                    out.modlRefs.push_back(LeU32(body + off));
            }
        } else if (recordType == "ARMA") {
            if (std::memcmp(type, "BODT", 4) == 0) {
                out.bodt = body;
                out.bodtSize = size;
            } else if (std::memcmp(type, "BO64", 4) == 0) {
                out.bo64 = body;
                out.bo64Size = size;
            } else if (std::memcmp(type, "RNAM", 4) == 0 && size >= 4) {
                out.rnam = LeU32(body);
                out.hasRnam = true;
            } else if (std::memcmp(type, "MODL", 4) == 0) {
                for (size_t off = 0; off + 4 <= size; off += 4)
                    out.modlRefs.push_back(LeU32(body + off));
            } else if (std::memcmp(type, "MOD2", 4) == 0) {
                out.mod2Str = ZString(body, size);
            } else if (std::memcmp(type, "MOD3", 4) == 0) {
                out.mod3Str = ZString(body, size);
            } else if (std::memcmp(type, "NAM0", 4) == 0 && size >= 4) {
                out.nam0 = LeU32(body);
                out.hasNam0 = true;
            } else if (std::memcmp(type, "NAM1", 4) == 0) {
                out.nam1Data = body;
                out.nam1Size = size;
                if (size >= 4) {
                    out.nam1 = LeU32(body);
                    out.hasNam1 = true;
                }
            } else if (std::memcmp(type, "MO2S", 4) == 0) {
                ParseTes5AlternateTextures(body, size, out.maleAltTextures);
            } else if (std::memcmp(type, "MO3S", 4) == 0) {
                ParseTes5AlternateTextures(body, size, out.femaleAltTextures);
            }
        } else if (recordType == "HDPT") {
            if (std::memcmp(type, "PNAM", 4) == 0 && size >= 4) {
                out.hpPnam = LeU32(body);
                out.hasHpPnam = true;
            } else if (std::memcmp(type, "DATA", 4) == 0 && size >= 1) {
                out.dataByte = body[0];
                out.hasDataByte = true;
            } else if (std::memcmp(type, "TNAM", 4) == 0 && size >= 4) {
                out.hpTnam = LeU32(body);
                out.hasHpTnam = true;
            } else if (std::memcmp(type, "HNAM", 4) == 0 && size >= 4) {
                for (size_t off = 0; off + 4 <= size; off += 4)
                    out.hpHnamRefs.push_back(LeU32(body + off));
            }
        } else if (recordType == "OTFT") {
            if (std::memcmp(type, "INAM", 4) == 0 || std::memcmp(type, "DATA", 4) == 0) {
                for (size_t off = 0; off + 4 <= size; off += 4)
                    out.inamRefs.push_back(LeU32(body + off));
            }
        } else if (recordType == "LVLI" || recordType == "LVLN") {
            if (std::memcmp(type, "LVLD", 4) == 0 && size >= 1) {
                out.lvld = body[0];
                out.hasLvld = true;
            } else if (std::memcmp(type, "LVLF", 4) == 0 && size >= 1) {
                out.lvlf = body[0];
                out.hasLvlf = true;
            } else if (std::memcmp(type, "LVLO", 4) == 0 && size == 12) {
                EsmLevelItem item;
                item.level = static_cast<int32_t>(LeU16(body));
                item.formId = LeU32(body + 4);
                item.count = static_cast<int32_t>(LeU16(body + 8));
                if (item.count == 0)
                    item.count = 1;
                out.lvItems.push_back(std::move(item));
            } else if (std::memcmp(type, "LVLO", 4) == 0 && size == 8) {
                // Oblivion 8-byte LVLO: u16 level, u16 pad, u32 formId.
                EsmLevelItem item;
                item.level = static_cast<int32_t>(LeU16(body));
                item.formId = LeU32(body + 4);
                item.count = 1;
                out.lvItems.push_back(std::move(item));
            }
        } else if (recordType == "PACK") {
            if (std::memcmp(type, "PKDT", 4) == 0 && size >= 12) {
                out.pkdt = body;
                out.pkdtSize = size;
            } else if (std::memcmp(type, "PSDT", 4) == 0 && size >= 12) {
                if (out.psdt == nullptr) {
                    out.psdt = body;
                    out.psdtSize = size;
                }
            } else if (std::memcmp(type, "PKCU", 4) == 0 && size >= 8) {
                out.hasPkcu = true;
                out.pkcTemplate = LeU32(body + 4);
                out.pkcVersion = size >= 12 ? static_cast<int32_t>(LeU32(body + 8)) : 0;
            } else if (std::memcmp(type, "PLDT", 4) == 0 && size >= 12) {
                EsmSkyrimPackageLocation loc;
                loc.type = static_cast<int32_t>(LeU32(body));
                loc.formId = LeU32(body + 4);
                loc.radius = static_cast<int32_t>(LeU32(body + 8));
                out.pldtLocations.push_back(loc);
            } else if (std::memcmp(type, "PTDA", 4) == 0 && size >= 12 && out.ptdaRef == 0) {
                const int32_t targetType = static_cast<int32_t>(LeU32(body));
                const uint32_t target = LeU32(body + 4);
                if (targetType == 0 && target != 0)
                    out.ptdaRef = target;
            } else if (std::memcmp(type, "CTDA", 4) == 0) {
                out.hasCtda = true;
            }
        }
        if (recordType == "DIAL" && std::memcmp(type, "INAM", 4) == 0 && size >= 4) {
            out.dialFirstInfo = LeU32(body);
            out.hasDialFirstInfo = true;
        }
        if (recordType == "INFO" && std::memcmp(type, "ANAM", 4) == 0 && size >= 4) {
            out.infoSpeaker = LeU32(body);
            out.hasInfoSpeaker = true;
        } else if (recordType == "INFO" && std::memcmp(type, "TRDT", 4) == 0 && size >= 13) {
            out.hasTrdt = true;
            out.trdtEmotionType = LeU32(body);
            out.trdtEmotionValue = LeU32(body + 4);
            out.trdtResponseNumber = body[12];
        } else if (recordType == "INFO" && std::memcmp(type, "NAM1", 4) == 0) {
            out.nam1Data = body;
            out.nam1Size = size;
            if (size >= 4) {
                out.nam1 = LeU32(body);
                out.hasNam1 = true;
            }
        }
        if (std::memcmp(type, "CTDA", 4) == 0) {
            out.hasCtda = true;
            EsmSkyrimCondition cond;
            if (ParseSkyrimCtda(body, size, cond))
                out.ctdaConditions.push_back(cond);
        }
        if (recordType == "GLOB") {
            if (std::memcmp(type, "FNAM", 4) == 0 && size >= 1) {
                out.globType = static_cast<char>(body[0]);
                out.hasGlobType = true;
            } else if (std::memcmp(type, "FLTV", 4) == 0 && size >= 4) {
                out.globValue = LeF32(body);
                out.hasGlobValue = true;
            }
        }
        if (std::memcmp(type, "XESP", 4) == 0 && size >= 8) {
            out.hasXesp = true;
            out.xespParent = LeU32(body);
            out.xespFlags = LeU32(body + 4);
        }
        if (std::memcmp(type, "SCRI", 4) == 0 && size >= 4)
            out.scriFormId = LeU32(body);
        if (recordType == "QUST") {
            if (std::memcmp(type, "DNAM", 4) == 0 && size >= 2 && out.quest.stages.empty()) {
                out.quest.present = true;
                out.quest.flags = body[0];
                out.quest.priority = body[1];
                if (size >= 8)
                    out.quest.questDelay = LeF32(body + 4);
            } else if (std::memcmp(type, "INDX", 4) == 0 && size >= 2) {
                out.quest.present = true;
                out.inQuestAlias = false;
                EsmQuestStage st;
                st.index = static_cast<int16_t>(LeU16(body));
                out.quest.stages.push_back(std::move(st));
                out.hasPendingSlsd = false;
            } else if ((std::memcmp(type, "ALST", 4) == 0 || std::memcmp(type, "ALLS", 4) == 0) && size >= 4) {
                out.quest.present = true;
                out.inQuestAlias = true;
                EsmQuestAlias alias;
                alias.aliasId = LeU32(body);
                out.quest.aliases.push_back(std::move(alias));
            } else if (out.inQuestAlias && !out.quest.aliases.empty() && std::memcmp(type, "ALID", 4) == 0) {
                out.quest.aliases.back().name = ZString(body, size);
            } else if (out.inQuestAlias && !out.quest.aliases.empty() && std::memcmp(type, "ALFR", 4) == 0 && size >= 4) {
                out.quest.aliases.back().forcedRefFormId = LeU32(body);
            } else if (out.inQuestAlias && !out.quest.aliases.empty() && std::memcmp(type, "ALUA", 4) == 0 && size >= 4) {
                out.quest.aliases.back().uniqueActorFormId = LeU32(body);
            } else if (std::memcmp(type, "QSDT", 4) == 0 && size >= 1 && !out.quest.stages.empty()) {
                out.quest.stages.back().flags = body[0];
            } else if (std::memcmp(type, "CNAM", 4) == 0 && !out.quest.stages.empty()) {
                out.quest.stages.back().logEntry = ZString(body, size);
            }
        }
        if (recordType == "SCPT" || recordType == "INFO" || recordType == "QUST") {
            auto targetScript = [&](bool create) -> EsmObScriptData * {
                if (recordType == "QUST") {
                    if (out.quest.stages.empty())
                        return nullptr;
                    return &out.quest.stages.back().resultScript;
                }
                if (create && out.obScripts.empty())
                    out.obScripts.emplace_back();
                return out.obScripts.empty() ? nullptr : &out.obScripts.back();
            };
            if (std::memcmp(type, "SCHR", 4) == 0 && size >= 20) {
                EsmObScriptData *dst = nullptr;
                if (recordType == "QUST") {
                    dst = targetScript(true);
                } else {
                    out.obScripts.emplace_back();
                    dst = &out.obScripts.back();
                }
                if (dst != nullptr) {
                    dst->present = true;
                    dst->refCount = LeU32(body + 4);
                    dst->compiledSize = LeU32(body + 8);
                    dst->variableCount = LeU32(body + 12);
                    dst->scriptType = LeU16(body + 16);
                    dst->flags = LeU16(body + 18);
                }
                out.hasPendingSlsd = false;
            } else if (std::memcmp(type, "SCDA", 4) == 0) {
                if (EsmObScriptData *dst = targetScript(true)) {
                    dst->present = true;
                    dst->compiled.assign(body, body + size);
                }
            } else if (std::memcmp(type, "SCTX", 4) == 0) {
                if (EsmObScriptData *dst = targetScript(true)) {
                    dst->present = true;
                    dst->source.assign(reinterpret_cast<const char *>(body), size);
                    while (!dst->source.empty() && dst->source.back() == '\0')
                        dst->source.pop_back();
                }
            } else if (std::memcmp(type, "SLSD", 4) == 0 && size >= 24) {
                out.pendingSlsdIndex = LeU32(body);
                out.pendingSlsdIsInt = (body[16] != 0);
                out.hasPendingSlsd = true;
            } else if (std::memcmp(type, "SCVR", 4) == 0 && out.hasPendingSlsd) {
                if (EsmObScriptData *dst = targetScript(true)) {
                    dst->present = true;
                    EsmObScriptVar var;
                    var.index = out.pendingSlsdIndex;
                    var.isInt = out.pendingSlsdIsInt;
                    var.name = ZString(body, size);
                    dst->vars.push_back(std::move(var));
                }
                out.hasPendingSlsd = false;
            } else if (std::memcmp(type, "SCRO", 4) == 0 && size >= 4) {
                if (EsmObScriptData *dst = targetScript(true)) {
                    dst->present = true;
                    dst->refs.push_back(EsmObScriptRef{false, LeU32(body)});
                }
            } else if (std::memcmp(type, "SCRV", 4) == 0 && size >= 4) {
                if (EsmObScriptData *dst = targetScript(true)) {
                    dst->present = true;
                    dst->refs.push_back(EsmObScriptRef{true, LeU32(body)});
                }
            }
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
    bool localized = false;
    size_t recordHeaderSize = kTes4RecordHeaderSize;
    bool header20 = false;

    bool ParseRecord(const uint8_t *payload, size_t payloadSize, const std::string &type, uint32_t flags,
                     uint32_t formId, const Tes4Context &context, std::string &error)
    {
        if (header20)
            flags = EffectiveTes4Flags(flags, true, payload, payloadSize);
        const bool isCell = type == "CELL";
        const bool isRefr = IsTes4RefType(type);
        const bool isWorldspace = type == "WRLD";
        const bool isDial = type == "DIAL";
        const bool isInfo = type == "INFO";
        const bool isScene = type == "SCEN";
        const bool isObject =
            !isCell && !isRefr && !isWorldspace && !isDial && !isInfo && !isScene && IsTes4ObjectType(type);
        const bool isLtex = type == "LTEX";
        const bool isTxst = type == "TXST";
        if (!isCell && !isRefr && !isWorldspace && !isObject && !isLtex && !isTxst && !isDial && !isInfo && !isScene) {
            ++out.unknownRecordCount;
            out.unknownRecordTypes.insert(type);
            return true;
        }

        std::vector<uint8_t> inflated;
        const uint8_t *recordPayload = payload;
        size_t recordPayloadSize = payloadSize;
        if (flags & kRecordFlagCompressed) {
            if (!InflatePayload(payload, payloadSize, inflated, error))
                return false;
            recordPayload = inflated.data();
            recordPayloadSize = inflated.size();
        }

        if (isScene) {
            struct RawSub {
                char tag[4];
                const uint8_t *data;
                uint32_t size;
            };
            std::vector<RawSub> subs;
            size_t sp = 0;
            uint32_t nextLongSize = 0;
            bool hasLongSize = false;
            while (sp + 6 <= recordPayloadSize) {
                char tag[4];
                std::memcpy(tag, recordPayload + sp, 4);
                uint32_t sz = LeU16(recordPayload + sp + 4);
                sp += 6;
                if (std::memcmp(tag, "XXXX", 4) == 0 && sz == 4 && sp + 4 <= recordPayloadSize) {
                    nextLongSize = LeU32(recordPayload + sp);
                    hasLongSize = true;
                    sp += 4;
                    continue;
                }
                if (hasLongSize) {
                    sz = nextLongSize;
                    hasLongSize = false;
                }
                if (sp + sz > recordPayloadSize)
                    return Fail(error, "SCEN subrecord extends past record payload");
                subs.push_back({{tag[0], tag[1], tag[2], tag[3]}, recordPayload + sp, sz});
                sp += sz;
            }
            EsmScene scene;
            scene.formId = formId;
            auto isTag = [](const RawSub &s, const char *t) { return std::memcmp(s.tag, t, 4) == 0; };
            size_t i = 0;
            const size_t n = subs.size();
            while (i < n && !isTag(subs[i], "HNAM") && !isTag(subs[i], "ALID") && !isTag(subs[i], "ANAM")) {
                if (isTag(subs[i], "EDID"))
                    scene.editorId = ZString(subs[i].data, subs[i].size);
                else if (isTag(subs[i], "FNAM") && subs[i].size == 4)
                    scene.flags = LeU32(subs[i].data);
                else if (isTag(subs[i], "CTDA")) {
                    EsmSkyrimCondition cond;
                    if (ParseSkyrimCtda(subs[i].data, subs[i].size, cond))
                        scene.conditions.push_back(cond);
                } else if (isTag(subs[i], "VMAD")) {
                    (void)ParseVmad(subs[i].data, subs[i].size, "SCEN", scene.vmad);
                }
                ++i;
            }
            while (i < n && isTag(subs[i], "HNAM") && subs[i].size == 0) {
                ++i;
                EsmScenePhase phase;
                while (i < n && !(isTag(subs[i], "HNAM") && subs[i].size == 0)) {
                    if (isTag(subs[i], "NAM0"))
                        phase.name = ZString(subs[i].data, subs[i].size);
                    else if (isTag(subs[i], "WNAM") && subs[i].size == 4)
                        phase.width = LeU32(subs[i].data);
                    else if (isTag(subs[i], "CTDA")) {
                        EsmSkyrimCondition cond;
                        if (ParseSkyrimCtda(subs[i].data, subs[i].size, cond))
                            phase.conditions.push_back(cond);
                    }
                    ++i;
                }
                if (i < n && isTag(subs[i], "HNAM"))
                    ++i;
                scene.phases.push_back(std::move(phase));
            }
            while (i < n && isTag(subs[i], "ALID") && subs[i].size == 4) {
                EsmSceneActor actor;
                actor.aliasId = LeU32(subs[i++].data);
                if (i < n && isTag(subs[i], "LNAM") && subs[i].size == 4)
                    actor.flags = LeU32(subs[i++].data);
                if (i < n && isTag(subs[i], "DNAM") && subs[i].size == 4)
                    actor.behaviorFlags = LeU32(subs[i++].data);
                scene.actors.push_back(actor);
            }
            while (i < n && isTag(subs[i], "ANAM") && subs[i].size >= 2) {
                EsmSceneAction action;
                action.type = LeU16(subs[i++].data);
                bool sawEndPhase = false;
                while (i < n && !(isTag(subs[i], "ANAM") && subs[i].size == 0)) {
                    const RawSub &sr = subs[i++];
                    if (isTag(sr, "NAM0"))
                        action.name = ZString(sr.data, sr.size);
                    else if (isTag(sr, "ALID") && sr.size == 4)
                        action.actorAliasId = LeU32(sr.data);
                    else if (isTag(sr, "INAM") && sr.size == 4)
                        action.index = LeU32(sr.data);
                    else if (isTag(sr, "SNAM") && sr.size == 4) {
                        if (!sawEndPhase)
                            action.startPhase = LeU32(sr.data);
                        else if (action.type == EsmSceneAction::Timer)
                            std::memcpy(&action.timerSeconds, sr.data, sizeof(float));
                    } else if (isTag(sr, "ENAM") && sr.size == 4) {
                        action.endPhase = LeU32(sr.data);
                        sawEndPhase = true;
                    } else if (isTag(sr, "DATA") && sr.size == 4 && action.type == EsmSceneAction::Dialogue)
                        action.topicFormId = LeU32(sr.data);
                    else if (isTag(sr, "PNAM") && sr.size == 4 && action.type == EsmSceneAction::Package)
                        action.packageFormId = LeU32(sr.data);
                    else if (isTag(sr, "HTID") && sr.size == 4)
                        action.headtrackAliasId = LeU32(sr.data);
                    else if (isTag(sr, "DMAX") && sr.size == 4)
                        std::memcpy(&action.dmax, sr.data, sizeof(float));
                    else if (isTag(sr, "DMIN") && sr.size == 4)
                        std::memcpy(&action.dmin, sr.data, sizeof(float));
                    else if (isTag(sr, "DEMO") && sr.size == 4)
                        action.emotion = LeU32(sr.data);
                    else if (isTag(sr, "DEVA") && sr.size == 4)
                        action.emotionValue = LeU32(sr.data);
                    else if (isTag(sr, "CTDA")) {
                        EsmSkyrimCondition cond;
                        if (ParseSkyrimCtda(sr.data, sr.size, cond))
                            action.conditions.push_back(cond);
                    }
                }
                if (i < n && isTag(subs[i], "ANAM"))
                    ++i;
                scene.actions.push_back(std::move(action));
            }
            while (i < n) {
                if (isTag(subs[i], "PNAM") && subs[i].size == 4)
                    scene.questFormId = LeU32(subs[i].data);
                else if (isTag(subs[i], "INAM") && subs[i].size == 4)
                    scene.lastActionIndex = LeU32(subs[i].data);
                else if (isTag(subs[i], "CTDA")) {
                    EsmSkyrimCondition cond;
                    if (ParseSkyrimCtda(subs[i].data, subs[i].size, cond))
                        scene.conditions.push_back(cond);
                }
                ++i;
            }
            const size_t sidx = out.scenes.size();
            if (scene.formId != 0)
                out.sceneFormIndex[scene.formId] = sidx;
            if (!scene.editorId.empty())
                out.sceneIndex[LowerAscii(scene.editorId)] = sidx;
            out.scenes.push_back(std::move(scene));
            return true;
        }

        ParsedSubrecords sub;
        if (!ParseSubrecords(recordPayload, recordPayloadSize, type, localized, &out.stringsTable, sub, error)) {
            error = type + ": " + error;
            return false;
        }
        if (isTxst) {
            if (sub.hasTx00)
                out.textureSetPaths[formId] = sub.tx00;
            if (sub.hasAnyTxSlot)
                out.textureSets[formId] = std::move(sub.txSlots);
            return true;
        }
        if (isLtex) {
            EsmLandTexture ltex;
            ltex.editorId = sub.editorId;
            ltex.formId = formId;
            ltex.textureSetFormId = sub.hasTnam ? sub.tnam : 0;
            if (sub.hasBnam) {
                ltex.texturePath = sub.bnam;
            } else if (sub.hasIcon) {
                std::string norm = sub.icon;
                for (char &ch : norm) {
                    if (ch == '\\')
                        ch = '/';
                }
                while (!norm.empty() && norm.front() == '/')
                    norm.erase(norm.begin());
                std::string lower = norm;
                for (char &ch : lower)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lower.rfind("textures/", 0) != 0)
                    norm = "textures/landscape/" + norm;
                ltex.texturePath = std::move(norm);
            }
            ltex.friction = sub.ltexFriction;
            ltex.restitution = sub.ltexRestitution;
            ltex.specularExponent = sub.ltexSpecExp;
            ltex.grassFormIds = std::move(sub.ltexGrass);
            out.landTextureFormIndex[formId] = out.landTextures.size();
            out.landTextures.push_back(std::move(ltex));
            return true;
        }
        if (isCell) {
            ++out.cellRecordCount;
            EsmCell cell;
            cell.formId = formId;
            cell.editorId = sub.editorId;
            cell.fullName = sub.fullName;
            cell.worldspaceFormId = context.worldspace;
            if (context.exterior) {
                cell.gridX = context.gridX;
                cell.gridY = context.gridY;
            }
            if (sub.xclc != nullptr && sub.xclcSize >= 8) {
                cell.gridX = LeI32(sub.xclc);
                cell.gridY = LeI32(sub.xclc + 4);
            }
            if (sub.data != nullptr && sub.dataSize >= 1)
                cell.flags = sub.data[0];
            cell.isWorldspacePersistent = (context.worldspace != 0 && !context.exterior && !cell.IsInterior());
            if (sub.xclw != nullptr && sub.xclwSize >= 4) {
                const float water = LeF32(sub.xclw);
                // FLT_MAX is the TES4/TES5 sentinel for "use the WRLD default water height".
                if (std::isfinite(water) && water != std::numeric_limits<float>::max()) {
                    cell.hasWaterHeight = true;
                    cell.waterHeight = water;
                }
            }
            if (sub.hasXlcn)
                cell.locationFormId = sub.xlcn;
            if (sub.hasLtmp)
                cell.lightingTemplateFormId = sub.ltmp;
            if (!sub.xclrRegions.empty())
                cell.regionFormIds = std::move(sub.xclrRegions);
            if (sub.xcll != nullptr && sub.xcllSize >= 36) {
                cell.lighting.present = true;
                cell.lighting.ambientColor = LeU32(sub.xcll);
                cell.lighting.directionalColor = LeU32(sub.xcll + 4);
                cell.lighting.fogColor = LeU32(sub.xcll + 8);
                cell.lighting.fogNear = LeF32(sub.xcll + 12);
                cell.lighting.fogFar = LeF32(sub.xcll + 16);
                cell.lighting.directionalRotXY = LeI32(sub.xcll + 20);
                cell.lighting.directionalRotZ = LeI32(sub.xcll + 24);
                cell.lighting.directionalFade = LeF32(sub.xcll + 28);
                cell.lighting.fogClipDist = LeF32(sub.xcll + 32);
                if (sub.xcllSize >= 40)
                    cell.lighting.fogPower = LeF32(sub.xcll + 36);
                if (sub.xcllSize >= 64) {
                    cell.lighting.hasDalc = true;
                    for (int k = 0; k < 6; ++k)
                        cell.lighting.dalcColors[k] = LeU32(sub.xcll + 40 + k * 4);
                }
                if (sub.xcllSize >= 72) {
                    cell.lighting.dalcSpecular = LeU32(sub.xcll + 64);
                    cell.lighting.dalcFresnelPower = LeF32(sub.xcll + 68);
                }
                if (sub.xcllSize >= 88) {
                    cell.lighting.fogColorFar = LeU32(sub.xcll + 72);
                    cell.lighting.fogMax = LeF32(sub.xcll + 76);
                    cell.lighting.lightFadeStart = LeF32(sub.xcll + 80);
                    cell.lighting.lightFadeEnd = LeF32(sub.xcll + 84);
                }
                if (sub.xcllSize >= 92) {
                    cell.lighting.inheritFlags = LeU32(sub.xcll + 88);
                    cell.lighting.hasInheritFlags = true;
                }
            }
            out.cellIndex[formId] = out.cells.size();
            out.cells.push_back(std::move(cell));
            return true;
        }
        if (isWorldspace) {
            ++out.worldspaceRecordCount;
            EsmWorldspace worldspace;
            worldspace.formId = formId;
            worldspace.editorId = sub.editorId;
            worldspace.fullName = sub.fullName;
            if (sub.dnam != nullptr && sub.dnamSize >= 8) {
                const float land = LeF32(sub.dnam);
                const float water = LeF32(sub.dnam + 4);
                if (std::isfinite(land)) {
                    worldspace.hasDefaultLandHeight = true;
                    worldspace.defaultLandHeight = land;
                }
                if (std::isfinite(water)) {
                    worldspace.hasWaterHeight = true;
                    worldspace.defaultWaterHeight = water;
                }
            }
            if (sub.nam4 != nullptr && sub.nam4Size >= 4) {
                const float lodWater = LeF32(sub.nam4);
                if (std::isfinite(lodWater)) {
                    worldspace.hasLodWaterHeight = true;
                    worldspace.lodWaterHeight = lodWater;
                }
            }
            if (sub.cnam != nullptr && sub.cnamSize >= 4)
                worldspace.climateFormId = LeU32(sub.cnam);
            if (sub.hasWrldWnam)
                worldspace.parentWorldspaceFormId = sub.wrldWnam;
            out.worldspaces.push_back(std::move(worldspace));
            return true;
        }
        if (isRefr) {
            if ((flags & 0x00000020u) != 0u || (flags & 0x00001000u) != 0u)
                return true; // Deleted (0x20) or Ignored (0x1000) reference.
            ++out.refRecordCount;
            const uint32_t cellFormId = context.activeCell ? context.activeCell : context.parentCell;
            if (cellFormId == 0) {
                // REFR outside any parsed cell: not part of the minimal scene.
                return true;
            }
            const auto cellIt = out.cellIndex.find(cellFormId);
            if (cellIt == out.cellIndex.end() || cellIt->second >= out.cells.size())
                return Fail(error, type + " references unknown parent cell");
            EsmCell &cell = out.cells[cellIt->second];
            EsmRef ref;
            ref.formId = formId;
            ref.cellFormId = cell.formId;
            ref.editorId = sub.editorId;
            ref.initiallyDisabled = (flags & 0x800u) != 0;
            if (sub.hasXesp) {
                ref.enableParentFormId = sub.xespParent;
                ref.enableParentFlags = sub.xespFlags;
            }
            if (!sub.hasName)
                return Fail(error, type + " missing NAME base reference");
            ref.baseFormId = sub.name;
            if (sub.data != nullptr && sub.dataSize >= 24) {
                ref.position = {LeF32(sub.data), LeF32(sub.data + 4), LeF32(sub.data + 8)};
                ref.rotation = {LeF32(sub.data + 12), LeF32(sub.data + 16), LeF32(sub.data + 20)};
            } else if (out.format == EsmPlugin::Starfield) {
                // Starfield CE2 contains placed/marker REFRs without a 24-byte DATA subrecord.
                ref.position = {0.0f, 0.0f, 0.0f};
                ref.rotation = {0.0f, 0.0f, 0.0f};
            } else {
                return Fail(error, type + " DATA must contain position and rotation (24 bytes)");
            }
            if (!std::isfinite(ref.position.x) || !std::isfinite(ref.position.y) || !std::isfinite(ref.position.z) ||
                !std::isfinite(ref.rotation.x) || !std::isfinite(ref.rotation.y) || !std::isfinite(ref.rotation.z))
                return Fail(error, type + " DATA has non-finite transform");
            if (sub.xscl != nullptr && sub.xsclSize >= 4) {
                const float scale = LeF32(sub.xscl);
                if (std::isfinite(scale) && scale > 0.0f)
                    ref.scale = scale;
            }
            if (sub.xtel != nullptr && sub.xtelSize >= 28) {
                ref.hasXtel = true;
                ref.xtelDoorRef = LeU32(sub.xtel);
                ref.xtelPosition = {LeF32(sub.xtel + 4), LeF32(sub.xtel + 8), LeF32(sub.xtel + 12)};
                ref.xtelRotation = {LeF32(sub.xtel + 16), LeF32(sub.xtel + 20), LeF32(sub.xtel + 24)};
            }
            if (sub.vmad != nullptr && !ParseVmad(sub.vmad, sub.vmadSize, type, ref.vmad)) {
                if (sub.vmadSize >= 2 && LeU16(sub.vmad) >= 6)
                    ref.vmad = EsmVmAd{};
                else
                    return Fail(error, type + " has malformed VMAD");
            }
            cell.refs.push_back(std::move(ref));
            return true;
        }
        if (isDial) {
            EsmDialogue dialogue;
            dialogue.tes5 = true;
            dialogue.formId = formId;
            dialogue.editorId = sub.editorId;
            dialogue.fullName = sub.fullName;
            dialogue.firstInfoFormId = sub.hasDialFirstInfo ? sub.dialFirstInfo : 0;
            const std::string key = LowerAscii(dialogue.editorId);
            const size_t index = out.dialogues.size();
            if (!key.empty())
                out.dialogueIndex.emplace(key, index);
            out.dialogueFormIndex[formId] = index;
            out.dialogues.push_back(std::move(dialogue));
            return true;
        }
        if (isInfo) {
            EsmDialogueInfo info;
            info.tes5 = true;
            info.formId = formId;
            if (sub.nam1Data != nullptr) {
                if (localized && sub.nam1Size == 4) {
                    if (const std::string *resolved =
                            out.stringsTable.Find(LeU32(sub.nam1Data), EsmStringsTable::Type::ILString))
                        info.responseText = *resolved;
                } else {
                    info.responseText = ZString(sub.nam1Data, sub.nam1Size);
                }
            } else if (sub.cnam != nullptr && !(localized && sub.cnamSize == 4)) {
                info.responseText = ZString(sub.cnam, sub.cnamSize);
            }
            if (sub.hasTrdt) {
                info.hasTrdt = true;
                info.emotionType = sub.trdtEmotionType;
                info.emotionValue = sub.trdtEmotionValue;
                info.responseNumber = sub.trdtResponseNumber;
            }
            if (sub.hasInfoSpeaker)
                info.speakerFormId = sub.infoSpeaker;
            info.skyrimConditions = std::move(sub.ctdaConditions);
            info.obResultScripts = std::move(sub.obScripts);
            if (sub.vmad != nullptr && !ParseVmad(sub.vmad, sub.vmadSize, "INFO", info.vmad)) {
                if (sub.vmadSize >= 2 && LeU16(sub.vmad) >= 6)
                    info.vmad = EsmVmAd{};
                else
                    return Fail(error, "INFO has malformed VMAD");
            }
            size_t dialogueIndex = static_cast<size_t>(-1);
            if (context.activeDialogue < out.dialogues.size()) {
                dialogueIndex = context.activeDialogue;
            } else {
                for (size_t i = 0; i < out.dialogues.size(); ++i) {
                    if (out.dialogues[i].tes5 && out.dialogues[i].firstInfoFormId == formId) {
                        dialogueIndex = i;
                        break;
                    }
                }
            }
            if (dialogueIndex < out.dialogues.size())
                out.dialogues[dialogueIndex].infos.push_back(std::move(info));
            return true;
        }
        EsmObject obj;
        obj.formId = formId;
        obj.type = type;
        obj.editorId = sub.editorId;
        obj.fullName = sub.fullName;
        obj.modelPath = sub.modelPath;
        if (type == "NPC_") {
            EsmSkyrimNpc &npc = obj.skyrimNpc;
            npc.raceFormId = sub.hasRnam ? sub.rnam : 0;
            npc.templateFormId = sub.hasTplt ? sub.tplt : 0;
            // Starfield NPCs such as spaceport techs store their spacesuit outfit in SOFT
            // with no DOFT subrecord (or DOFT == 0); fall back to SOFT cleanly.
            npc.outfitFormId = (sub.hasDoft && sub.doft != 0u) ? sub.doft : (sub.hasSoft ? sub.soft : 0u);
            npc.faceTextureFormId = sub.hasFtst ? sub.ftst : 0;
            npc.hairColorFormId = sub.hasHclf ? sub.hclf : 0;
            npc.headParts = std::move(sub.pnamValues);
            npc.items = std::move(sub.cnto);
            npc.packageFormIds = std::move(sub.pkidRefs);
            if (sub.hasNpcZnam)
                npc.combatStyleFormId = sub.npcZnam;
            if (sub.hasNpcAidt) {
                npc.starfieldAiData.present = true;
                npc.starfieldAiData.fight = sub.npcAidt[0];
                npc.starfieldAiData.hello = sub.npcAidt[1]; // confidence byte on Starfield AIDT
                npc.starfieldAiData.flee = sub.npcAidt[2];  // energy byte
                npc.starfieldAiData.alarm = sub.npcAidt[3];
                obj.aiData = npc.starfieldAiData;
            }
            if (sub.acbs != nullptr && sub.acbsSize >= 20) {
                npc.acbsFlags = LeU16(sub.acbs);
                npc.templateFlags = LeU16(sub.acbs + 18);
                npc.female = (npc.acbsFlags & 1u) != 0;
                obj.female = npc.female;
            }
            npc.present = sub.acbs != nullptr || sub.hasRnam || sub.hasNpcZnam || sub.hasNpcAidt ||
                          !npc.packageFormIds.empty();
        } else if (type == "CSTY") {
            obj.combatStyle.present = sub.hasCstyCstn || sub.hasCstyCssd;
            if (sub.hasCstyCstn) {
                obj.combatStyle.hasCstn = true;
                for (int k = 0; k < 8; ++k)
                    obj.combatStyle.cstn[k] = sub.cstyCstn[k];
            }
            if (sub.hasCstyCssd) {
                obj.combatStyle.hasCssd = true;
                obj.combatStyle.minRange = sub.cstyCssd[0];
                obj.combatStyle.engageRange = sub.cstyCssd[1];
                obj.combatStyle.maxRange = sub.cstyCssd[2];
            }
        } else if (type == "RACE") {
            EsmSkyrimRace &race = obj.skyrimRace;
            if (!sub.anamStrings.empty()) {
                race.maleSkeleton = sub.anamStrings[0];
                race.femaleSkeleton = sub.anamStrings.size() > 1 ? sub.anamStrings[1] : sub.anamStrings[0];
            }
            race.skinArmorFormId = sub.hasWnam ? sub.wnam : 0;
            uint32_t previousIndex = 0;
            bool female = false;
            for (const auto &part : sub.headPairs) {
                if (!female && !race.maleHeadParts.empty() && part.first <= previousIndex)
                    female = true;
                previousIndex = part.first;
                (female ? race.femaleHeadParts : race.maleHeadParts).push_back(part.second);
            }
            race.present = !sub.anamStrings.empty() || !sub.headPairs.empty() || sub.hasWnam;
        } else if (type == "ARMO") {
            EsmSkyrimArmor &armor = obj.skyrimArmor;
            if (sub.bo64 != nullptr && sub.bo64Size >= 8) {
                armor.slotMask = uint64_t(LeU32(sub.bo64)) | (uint64_t(LeU32(sub.bo64 + 4)) << 32);
            } else if (sub.bod2 != nullptr && sub.bod2Size >= 8) {
                armor.slotMask = LeU32(sub.bod2);
                armor.armorType = LeU32(sub.bod2 + 4);
            }
            armor.armatures = std::move(sub.modlRefs);
            armor.present = sub.bo64 != nullptr || sub.bod2 != nullptr || !armor.armatures.empty();
        } else if (type == "ARMA") {
            EsmSkyrimArmature &arma = obj.skyrimArmature;
            arma.raceFormId = sub.hasRnam ? sub.rnam : 0;
            arma.slotMask = (sub.bo64 != nullptr && sub.bo64Size >= 8)
                                ? (uint64_t(LeU32(sub.bo64)) | (uint64_t(LeU32(sub.bo64 + 4)) << 32))
                                : ((sub.bodt != nullptr && sub.bodtSize >= 4)
                                       ? LeU32(sub.bodt)
                                       : ((sub.bod2 != nullptr && sub.bod2Size >= 4) ? LeU32(sub.bod2) : 0));
            arma.raceFormIds = std::move(sub.modlRefs);
            arma.maleModel = std::move(sub.mod2Str);
            arma.femaleModel = std::move(sub.mod3Str);
            arma.maleBaseTexture = sub.hasNam0 ? sub.nam0 : 0;
            arma.femaleBaseTexture = sub.hasNam1 ? sub.nam1 : 0;
            arma.maleAltTextures = std::move(sub.maleAltTextures);
            arma.femaleAltTextures = std::move(sub.femaleAltTextures);
            arma.present = !arma.raceFormIds.empty() || !arma.maleModel.empty() || !arma.femaleModel.empty();
        } else if (type == "HDPT") {
            obj.skyrimHeadPart.partType = sub.hasHpPnam ? sub.hpPnam : 0;
            obj.skyrimHeadPart.extraFormId = sub.hasHpTnam ? sub.hpTnam : (sub.hasTnam ? sub.tnam : 0);
            obj.skyrimHeadPart.dataType = sub.dataByte;
            obj.skyrimHeadPart.extraParts = std::move(sub.hpHnamRefs);
            obj.skyrimHeadPart.present = sub.hasHpPnam || sub.hasDataByte;
        } else if (type == "OTFT") {
            obj.skyrimItems = std::move(sub.inamRefs);
        } else if (type == "LVLI" || type == "LVLN") {
            obj.leveledList.present = true;
            obj.leveledList.flags = sub.hasLvlf ? static_cast<int32_t>(sub.lvlf) : 0;
            obj.leveledList.chanceNone = sub.hasLvld ? static_cast<int32_t>(sub.lvld) : 0;
            obj.leveledList.items = std::move(sub.lvItems);
        } else if (type == "PACK") {
            EsmSkyrimPackage &pkg = obj.skyrimPackage;
            pkg.present = true;
            if (sub.pkdt != nullptr && sub.pkdtSize >= 12) {
                pkg.flags = LeU32(sub.pkdt);
                pkg.kind = sub.pkdt[4];
                pkg.preferredSpeed = sub.pkdt[6];
                pkg.interruptFlags = LeU16(sub.pkdt + 8);
            }
            if (sub.hasPkcu) {
                pkg.templateFormId = sub.pkcTemplate;
                pkg.templateVersion = sub.pkcVersion;
            }
            if (sub.psdt != nullptr && sub.psdtSize >= 12) {
                pkg.hasSchedule = true;
                pkg.scheduleMonth = static_cast<int8_t>(sub.psdt[0]);
                pkg.scheduleDayOfWeek = static_cast<int8_t>(sub.psdt[1]);
                pkg.scheduleDate = sub.psdt[2];
                pkg.scheduleHour = static_cast<int8_t>(sub.psdt[3]);
                pkg.scheduleMinute = static_cast<int8_t>(sub.psdt[4]);
                pkg.scheduleDurationMinutes = static_cast<int32_t>(LeU32(sub.psdt + 8));
            }
            pkg.locations = std::move(sub.pldtLocations);
            pkg.targetRefFormId = sub.ptdaRef;
            pkg.hasConditions = sub.hasCtda;
            pkg.conditions = std::move(sub.ctdaConditions);
        } else if (type == "CLFM") {
            if (sub.cnam != nullptr && sub.cnamSize >= 3) {
                obj.skyrimColor.present = true;
                obj.skyrimColor.red = sub.cnam[0];
                obj.skyrimColor.green = sub.cnam[1];
                obj.skyrimColor.blue = sub.cnam[2];
                obj.skyrimColor.raw = sub.cnamSize >= 4 ? LeU32(sub.cnam) : 0;
            }
        } else if (type == "GLOB") {
            obj.global.present = true;
            obj.global.type = sub.hasGlobType ? sub.globType : 'f';
            if (sub.hasGlobValue) {
                obj.global.floatValue = sub.globValue;
                obj.global.intValue = static_cast<int32_t>(sub.globValue);
            }
        } else if (type == "LIGH" && sub.dat2 != nullptr && sub.dat2Size >= 57) {
            // Starfield LIGH DAT2 (76B): time(i32+0), radiusMeters(f32+4), color(u32+8), flags(u32+12),
            // falloff(f32+16), fov(f32+20), nearClip(f32+24), fade(f32+28), lumens(u32+52), lightType(u8+56).
            obj.light.present = true;
            obj.light.isDat2 = true;
            obj.light.time = LeI32(sub.dat2);
            obj.light.radiusMeters = LeF32(sub.dat2 + 4);
            obj.light.radius = static_cast<int32_t>(std::round(obj.light.radiusMeters * 70.0f));
            obj.light.color = LeU32(sub.dat2 + 8);
            obj.light.flags = LeU32(sub.dat2 + 12);
            obj.light.falloffExponent = LeF32(sub.dat2 + 16);
            obj.light.fov = LeF32(sub.dat2 + 20);
            obj.light.nearClip = LeF32(sub.dat2 + 24);
            obj.light.fadeValue = LeF32(sub.dat2 + 28);
            obj.light.intensityLumens = static_cast<float>(LeU32(sub.dat2 + 52));
            obj.light.lightType = sub.dat2[56];
        } else if (type == "LIGH" && sub.data != nullptr && sub.dataSize >= 16) {
            obj.light.present = true;
            obj.light.time = LeI32(sub.data);
            obj.light.radius = LeI32(sub.data + 4);
            obj.light.color = LeU32(sub.data + 8);
            obj.light.flags = LeU32(sub.data + 12);
            if (sub.dataSize >= 20)
                obj.light.falloffExponent = LeF32(sub.data + 16);
            if (sub.dataSize >= 24)
                obj.light.fov = LeF32(sub.data + 20);
            if (sub.dataSize >= 28)
                obj.light.nearClip = LeF32(sub.data + 24);
            // TES4/TES5 FNAM holds the real Fade float (DATA+28 is flicker period).
            if (sub.fnamRaw != nullptr && sub.fnamRawSize >= 4)
                obj.light.fadeValue = LeF32(sub.fnamRaw);
            else if (sub.dataSize >= 32)
                obj.light.fadeValue = LeF32(sub.data + 28);
        } else if (type == "REGN") {
            obj.region.present = true;
            if (sub.rdwt != nullptr && sub.rdwtSize >= 8) {
                const size_t stride = (sub.rdwtSize % 12u == 0u) ? 12u : ((sub.rdwtSize % 8u == 0u) ? 8u : 12u);
                for (size_t off = 0; off + stride <= sub.rdwtSize; off += stride) {
                    EsmWeatherEntry e;
                    e.formId = LeU32(sub.rdwt + off);
                    e.chance = LeU32(sub.rdwt + off + 4);
                    if (stride == 12u)
                        e.globalFormId = LeU32(sub.rdwt + off + 8);
                    obj.region.weatherList.push_back(e);
                }
            }
        } else if (type == "LGTM") {
            EsmCellLighting lt;
            if (sub.data != nullptr && sub.dataSize >= 36) {
                lt.present = true;
                lt.ambientColor = LeU32(sub.data);
                lt.directionalColor = LeU32(sub.data + 4);
                lt.fogColor = LeU32(sub.data + 8);
                lt.fogNear = LeF32(sub.data + 12);
                lt.fogFar = LeF32(sub.data + 16);
                lt.directionalRotXY = LeI32(sub.data + 20);
                lt.directionalRotZ = LeI32(sub.data + 24);
                lt.directionalFade = LeF32(sub.data + 28);
                lt.fogClipDist = LeF32(sub.data + 32);
                if (sub.dataSize >= 40)
                    lt.fogPower = LeF32(sub.data + 36);
                if (sub.dataSize >= 64) {
                    lt.hasDalc = true;
                    for (int k = 0; k < 6; ++k)
                        lt.dalcColors[k] = LeU32(sub.data + 40 + k * 4);
                }
                if (sub.dataSize >= 72) {
                    lt.dalcSpecular = LeU32(sub.data + 64);
                    lt.dalcFresnelPower = LeF32(sub.data + 68);
                }
                if (sub.dataSize >= 88) {
                    lt.fogColorFar = LeU32(sub.data + 72);
                    lt.fogMax = LeF32(sub.data + 76);
                    lt.lightFadeStart = LeF32(sub.data + 80);
                    lt.lightFadeEnd = LeF32(sub.data + 84);
                }
                if (sub.dataSize >= 92) {
                    lt.inheritFlags = LeU32(sub.data + 88);
                    lt.hasInheritFlags = true;
                }
            }
            if (sub.dalc != nullptr && sub.dalcSize >= 24) {
                lt.present = true;
                lt.hasDalc = true;
                for (int k = 0; k < 6; ++k)
                    lt.dalcColors[k] = LeU32(sub.dalc + k * 4);
                if (sub.dalcSize >= 32) {
                    lt.dalcSpecular = LeU32(sub.dalc + 24);
                    lt.dalcFresnelPower = LeF32(sub.dalc + 28);
                }
            }
            if (lt.present)
                out.lightingTemplates[formId] = lt;
        } else if (type == "PGRD" && sub.pgrp != nullptr && sub.pgrpSize >= 16) {
            const uint32_t cellFormId = context.activeCell ? context.activeCell : context.parentCell;
            const auto cellIt = out.cellIndex.find(cellFormId);
            if (cellIt != out.cellIndex.end() && cellIt->second < out.cells.size()) {
                const EsmCell &cell = out.cells[cellIt->second];
                obj.pathgrid.present = true;
                obj.pathgrid.worldSpace = true;
                obj.pathgrid.worldspaceFormId = cell.worldspaceFormId;
                obj.pathgrid.cellName = cell.editorId;
                obj.pathgrid.gridX = cell.gridX;
                obj.pathgrid.gridY = cell.gridY;
                const size_t nPts = sub.pgrpSize / 16u;
                obj.pathgrid.pointCount = static_cast<uint16_t>(std::min<size_t>(nPts, 65535u));
                obj.pathgrid.points.reserve(nPts);
                for (size_t i = 0; i < nPts; ++i) {
                    const uint8_t *p = sub.pgrp + i * 16u;
                    EsmPathgridPoint pt;
                    pt.fx = LeF32(p);
                    pt.fy = LeF32(p + 4);
                    pt.fz = LeF32(p + 8);
                    pt.x = static_cast<int32_t>(std::round(pt.fx));
                    pt.y = static_cast<int32_t>(std::round(pt.fy));
                    pt.z = static_cast<int32_t>(std::round(pt.fz));
                    pt.connectionCount = p[12];
                    obj.pathgrid.points.push_back(pt);
                }
                if (sub.pgrr != nullptr && sub.pgrrSize >= 2) {
                    size_t edgeCursor = 0;
                    const size_t nEdgeIds = sub.pgrrSize / 2u;
                    for (uint32_t pi = 0; pi < obj.pathgrid.points.size(); ++pi) {
                        const uint8_t cc = obj.pathgrid.points[pi].connectionCount;
                        for (uint8_t c = 0; c < cc && edgeCursor < nEdgeIds; ++c, ++edgeCursor) {
                            const uint32_t target = LeU16(sub.pgrr + edgeCursor * 2u);
                            if (target < obj.pathgrid.points.size())
                                obj.pathgrid.edges.push_back({pi, target});
                        }
                    }
                }
            }
        } else if (type == "WTHR") {
            obj.weather.present = true;
            if (sub.data != nullptr && sub.dataSize >= 16) {
                obj.weather.windSpeed = sub.data[0];
                std::memcpy(obj.weather.cloudSpeed, sub.data + 1, 4);
                obj.weather.translucency = sub.data[5];
                obj.weather.sunGlare = sub.data[6];
                obj.weather.sunDamage = sub.data[7];
                obj.weather.precipBeginFadeIn = sub.data[8];
                obj.weather.precipEndFadeOut = sub.data[9];
                obj.weather.thunderBeginFadeIn = sub.data[10];
                obj.weather.thunderEndFadeOut = sub.data[11];
                obj.weather.thunderFrequency = sub.data[12];
                obj.weather.flags = sub.data[13];
                if (sub.dataSize >= 19)
                    obj.weather.lightningColor = uint32_t(sub.data[16]) | (uint32_t(sub.data[17]) << 8) |
                                                 (uint32_t(sub.data[18]) << 16);
            }
            if (sub.nam0Raw != nullptr) {
                for (size_t off = 0; off + 4 <= sub.nam0RawSize; off += 4)
                    obj.weather.skyColors.push_back(LeU32(sub.nam0Raw + off));
            }
            if (sub.pnam != nullptr) {
                for (size_t off = 0; off + 4 <= sub.pnamSize; off += 4)
                    obj.weather.cloudColors.push_back(LeU32(sub.pnam + off));
            }
        } else if (type == "CLMT" && ((sub.tnamRaw != nullptr && sub.tnamRawSize >= 5) ||
                                      (sub.wlst != nullptr && sub.wlstSize >= 8) ||
                                      (sub.wslt != nullptr && sub.wsltSize >= 12))) {
            obj.climate.present = true;
            if (sub.tnamRaw != nullptr && sub.tnamRawSize >= 5) {
                obj.climate.sunriseBegin = sub.tnamRaw[0];
                obj.climate.sunriseEnd = sub.tnamRaw[1];
                obj.climate.sunsetBegin = sub.tnamRaw[2];
                obj.climate.sunsetEnd = sub.tnamRaw[3];
                obj.climate.volatility = sub.tnamRaw[4];
                if (sub.tnamRawSize >= 6)
                    obj.climate.moonPhaseLength = sub.tnamRaw[5];
            }
            if (sub.wlst != nullptr && sub.wlstSize >= 8) {
                const size_t stride = (sub.wlstSize % 12u == 0u) ? 12u : 8u;
                for (size_t off = 0; off + stride <= sub.wlstSize; off += stride) {
                    EsmWeatherEntry e;
                    e.formId = LeU32(sub.wlst + off);
                    e.chance = LeU32(sub.wlst + off + 4);
                    if (stride == 12u)
                        e.globalFormId = LeU32(sub.wlst + off + 8);
                    obj.climate.weatherList.push_back(e);
                }
            }
            if (sub.wslt != nullptr && sub.wsltSize >= 12) {
                for (size_t off = 0; off + 12u <= sub.wsltSize; off += 12u) {
                    EsmWeatherEntry e;
                    e.formId = LeU32(sub.wslt + off);
                    e.chance = LeU32(sub.wslt + off + 4);
                    e.globalFormId = LeU32(sub.wslt + off + 8);
                    obj.climate.weatherSettingsList.push_back(e);
                }
            }
        } else if (type == "IMGS") {
            obj.imageSpace.present = true;
            if (sub.hnam != nullptr) {
                for (size_t off = 0; off + 4 <= sub.hnamSize; off += 4)
                    obj.imageSpace.hdr.push_back(LeF32(sub.hnam + off));
            }
            if (sub.cnam != nullptr) {
                for (size_t off = 0; off + 4 <= sub.cnamSize; off += 4)
                    obj.imageSpace.cinematic.push_back(LeF32(sub.cnam + off));
            }
            if (sub.tnamRaw != nullptr && sub.tnamRawSize >= 16) {
                obj.imageSpace.tintAmount = LeF32(sub.tnamRaw);
                obj.imageSpace.tintColor = LeU32(sub.tnamRaw + 4);
            }
            const uint8_t *bPtr = sub.refl != nullptr ? sub.refl : sub.rdif;
            const size_t bSz = sub.refl != nullptr ? sub.reflSize : sub.rdifSize;
            if (bPtr != nullptr && bSz >= 24) {
                BethValue root;
                if (ParseBethReflection(bPtr, bSz, root)) {
                    obj.imageSpace.hasStarfieldSettings = true;
                    obj.imageSpace.parentFormId = sub.rfdp;
                    if (const BethValue *settings = root.Find("Settings")) {
                        if (const BethValue *bloom = settings->Find("Bloom")) {
                            if (const BethValue *bs = bloom->Find("BloomScale"))
                                bs->GetFloat(obj.imageSpace.bloomScale);
                        }
                        if (const BethValue *cin = settings->Find("Cinematic")) {
                            if (const BethValue *v = cin->Find("Saturation"))
                                v->GetFloat(obj.imageSpace.saturation);
                            if (const BethValue *v = cin->Find("Brightness"))
                                v->GetFloat(obj.imageSpace.brightness);
                            if (const BethValue *v = cin->Find("Contrast"))
                                v->GetFloat(obj.imageSpace.contrast);
                            if (const BethValue *tv = cin->Find("TintColorValue")) {
                                float amt = 0.0f;
                                if (const BethValue *ba = tv->Find("BlendAmount"))
                                    ba->GetFloat(amt);
                                if (const BethValue *col = tv->Find("Value")) {
                                    float r = 1.0f, g = 1.0f, b = 1.0f;
                                    const bool ok = col->Find("r") && col->Find("r")->GetFloat(r) &&
                                                    col->Find("g") && col->Find("g")->GetFloat(g) &&
                                                    col->Find("b") && col->Find("b")->GetFloat(b);
                                    if (ok) {
                                        obj.imageSpace.hasTintColor = true;
                                        obj.imageSpace.tintColorRgb[0] = r;
                                        obj.imageSpace.tintColorRgb[1] = g;
                                        obj.imageSpace.tintColorRgb[2] = b;
                                        obj.imageSpace.tintBlendAmount = amt;
                                    }
                                }
                            }
                        }
                        if (const BethValue *fog = settings->Find("Fog")) {
                            if (const BethValue *v = fog->Find("FogScaleValue"))
                                v->GetFloat(obj.imageSpace.fogScale);
                        }
                        if (const BethValue *ao = settings->Find("AmbientOcclusion")) {
                            if (const BethValue *v = ao->Find("IntensityValue"))
                                v->GetFloat(obj.imageSpace.aoIntensity);
                        }
                    }
                }
            }
        } else if (type == "WTHS") {
            const uint8_t *bPtr = sub.refl != nullptr ? sub.refl : sub.rdif;
            const size_t bSz = sub.refl != nullptr ? sub.reflSize : sub.rdifSize;
            if (bPtr != nullptr && bSz >= 24) {
                BethValue root;
                if (ParseBethReflection(bPtr, bSz, root)) {
                    auto &ws = obj.weatherSettings;
                    ws.present = true;
                    ws.isDiff = (sub.refl == nullptr);
                    ws.parentFormId = sub.rfdp;
                    if (const BethValue *v = root.Find("pImageSpace"))
                        v->GetUint32(ws.imageSpaceFormId);
                    if (const BethValue *v = root.Find("pImageSpaceNight"))
                        v->GetUint32(ws.imageSpaceNightFormId);
                    if (const BethValue *v = root.Find("pVolumeticLighting"))
                        v->GetUint32(ws.volumetricLightingFormId);
                    if (const BethValue *cols = root.Find("Colors")) {
                        auto readColor = [&](const char *name, bool &has, float dst[3]) {
                            const BethValue *cv = cols->Find(name);
                            if (cv == nullptr) return;
                            const BethValue *val = cv->Find("Value");
                            if (val == nullptr) val = cv;
                            float r = 0.0f, g = 0.0f, b = 0.0f;
                            auto rf = val->Find("r");
                            auto gf = val->Find("g");
                            auto bf = val->Find("b");
                            if (rf && gf && bf && rf->GetFloat(r) && gf->GetFloat(g) && bf->GetFloat(b)) {
                                has = true;
                                dst[0] = r; dst[1] = g; dst[2] = b;
                            }
                        };
                        readColor("FogNear", ws.hasFogNear, ws.fogNearColor);
                        readColor("FogFar", ws.hasFogFar, ws.fogFarColor);
                        readColor("Sun", ws.hasSunColor, ws.sunColor);
                        readColor("Sunlight", ws.hasSunlightColor, ws.sunlightColor);
                        readColor("Moonlight", ws.hasMoonlightColor, ws.moonlightColor);
                        readColor("EffectLighting", ws.hasEffectColor, ws.effectColor);
                    }
                }
            }
        } else if (type == "VOLI") {
            const uint8_t *bPtr = sub.refl != nullptr ? sub.refl : sub.rdif;
            const size_t bSz = sub.refl != nullptr ? sub.reflSize : sub.rdifSize;
            if (bPtr != nullptr && bSz >= 24) {
                BethValue root;
                if (ParseBethReflection(bPtr, bSz, root)) {
                    auto &vl = obj.volumetricLighting;
                    vl.present = true;
                    if (const BethValue *settings = root.Find("Settings")) {
                        if (const BethValue *ext = settings->Find("Exterior")) {
                            if (const BethValue *fd = ext->Find("FogDensity")) {
                                if (const BethValue *v = fd->Find("MinFogDensity")) v->GetFloat(vl.minFogDensity);
                                if (const BethValue *v = fd->Find("MaxFogDensity")) v->GetFloat(vl.maxFogDensity);
                                if (const BethValue *v = fd->Find("DensityStartDistance")) v->GetFloat(vl.densityStartDist);
                                if (const BethValue *v = fd->Find("DensityFullDistance")) v->GetFloat(vl.densityFullDist);
                            }
                            if (const BethValue *fm = ext->Find("FogMap")) {
                                if (const BethValue *v = fm->Find("HeightAboveTerrain")) v->GetFloat(vl.heightAboveTerrain);
                                if (const BethValue *v = fm->Find("HeightFalloffExponent")) v->GetFloat(vl.heightFalloff);
                                if (const BethValue *v = fm->Find("Anisotropy")) v->GetFloat(vl.anisotropy);
                                if (const BethValue *al = fm->Find("Albedo")) {
                                    float r = 1.0f, g = 1.0f, b = 1.0f;
                                    if (al->Find("r") && al->Find("r")->GetFloat(r) &&
                                        al->Find("g") && al->Find("g")->GetFloat(g) &&
                                        al->Find("b") && al->Find("b")->GetFloat(b)) {
                                        vl.albedo[0] = r; vl.albedo[1] = g; vl.albedo[2] = b;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } else if (type == "GBFM") {
            obj.spaceship.present = true;
            obj.spaceship.buo4 = sub.shipBuo4;
            obj.spaceship.bodc = sub.shipBodc;
            obj.spaceship.bodm = sub.shipBodm;
            obj.spaceship.boid = sub.shipBoid;
            obj.spaceship.shwb[0] = sub.shipShwb[0];
            obj.spaceship.shwb[1] = sub.shipShwb[1];
            obj.spaceship.shwb[2] = sub.shipShwb[2];
            obj.spaceship.hasShwb = sub.hasShipShwb;
            obj.spaceship.hull = sub.shipHull;
            obj.spaceship.hasHull = sub.hasShipHull;
            obj.spaceship.prps = sub.shipPrps;
            obj.spaceship.flkw = sub.shipFlkw;
            obj.spaceship.flfm = sub.shipFlfm;
            obj.spaceship.flSequence = sub.shipFlSequence;
            obj.spaceship.strd = sub.shipStrd;
            obj.spaceship.nvnm = sub.shipNvnm;
            obj.spaceship.aiActor = sub.shipAiActor;
            obj.spaceship.hasAiActor = sub.hasShipAiActor;
        } else if (type == "PKIN") {
            obj.packIn.present = true;
            obj.packIn.cellFormId = sub.pkinCnam;
            obj.packIn.filter = sub.pkinFltr;
            obj.packIn.keywords = sub.pkinKwda;
        } else if (type == "STDT") {
            EsmStarData &star = obj.star;
            star.present = true;
            star.displayName = (localized && !obj.fullName.empty()) ? obj.fullName : sub.stdtAnam;
            if (sub.hasStdtBnam) {
                star.hasParsecLocation = true;
                star.parsecPosition = sub.stdtBnam;
            }
            if (sub.hasStdtDnam)
                star.systemId = sub.stdtDnam;
            if (sub.hasStdtEnam)
                star.color = sub.stdtEnam;
            if (sub.hasStdtPnam)
                star.sunPreset = sub.stdtPnam;
            if (sub.stdtStarData != nullptr) {
                const uint8_t *d = sub.stdtStarData;
                const size_t n = sub.stdtStarDataSize;
                size_t off = 0;
                auto readLenString = [&](std::string &dst) -> bool {
                    if (off + 4 > n)
                        return false;
                    const uint32_t len = LeU32(d + off);
                    off += 4;
                    if (len > n - off)
                        return false;
                    dst.assign(reinterpret_cast<const char *>(d + off), len);
                    off += len;
                    return true;
                };
                const bool stringsOk = readLenString(star.catalogueId) && readLenString(star.spectralClass);
                if (stringsOk && off + 28 <= n) {
                    std::memcpy(&star.magnitude, d + off, 4);
                    std::memcpy(&star.massSolarMasses, d + off + 4, 4);
                    std::memcpy(&star.innerHabitableZone, d + off + 8, 4);
                    std::memcpy(&star.outerHabitableZone, d + off + 12, 4);
                    star.hip = LeU32(d + off + 16);
                    star.radius = LeU32(d + off + 20);
                    star.temperatureK = LeU32(d + off + 24);
                    star.starDataValid = true;
                }
            }
        } else if (type == "PNDT") {
            EsmPlanetData &planet = obj.planet;
            planet.present = true;
            planet.flags = sub.hasPndtFnam ? sub.pndtFlags : 0;
            planet.starSystem = sub.pndtAnam;
            if (sub.hasPndtGnam) {
                planet.hasSystemLink = true;
                planet.systemId = sub.pndtGnam[0];
                planet.parentOrder = sub.pndtGnam[1];
                planet.orderIndex = sub.pndtGnam[2];
            }
            planet.planetType = sub.pndtPlanetType;
            planet.temperature = sub.pndtTemp;
            planet.density = sub.pndtDens;
            planet.phase = sub.pndtPhla;
            planet.resources = sub.pndtRscs;
            planet.landingSites = std::move(sub.pndtLandingSites);
            planet.repeatedFlagPayloads = std::move(sub.pndtRepeatedFnam);
            for (const auto &fp : planet.repeatedFlagPayloads) {
                if (fp.size() >= 20u) {
                    float grav = 0.0f;
                    std::memcpy(&grav, fp.data() + 16, 4);
                    if (std::isfinite(grav) && grav > 0.005f && grav < 25.0f) {
                        planet.surfaceGravityG = grav;
                        planet.hasSurfaceGravity = true;
                        break;
                    }
                }
            }
        } else if (type == "SUNP") {
            EsmSunPresetData &sp = obj.sunPreset;
            sp.present = true;
            sp.isDiff = (sub.refl == nullptr);
            sp.parentFormId = sub.rfdp;
            const uint8_t *bPtr = sub.refl != nullptr ? sub.refl : sub.rdif;
            const size_t bSz = sub.refl != nullptr ? sub.reflSize : sub.rdifSize;
            if (bPtr != nullptr && bSz >= 24) {
                BethValue root;
                if (ParseBethReflection(bPtr, bSz, root)) {
                    auto readVec4 = [](const BethValue *owner, const char *name,
                                       std::array<float, 4> &dst) -> bool {
                        if (owner == nullptr)
                            return false;
                        const BethValue *v = owner->Find(name);
                        if (v == nullptr)
                            return false;
                        const BethValue *vx = v->Find("x");
                        const BethValue *vy = v->Find("y");
                        const BethValue *vz = v->Find("z");
                        const BethValue *vw = v->Find("w");
                        float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
                        if (vx && vy && vz && vw && vx->GetFloat(x) && vy->GetFloat(y) && vz->GetFloat(z) &&
                            vw->GetFloat(w)) {
                            dst = {x, y, z, w};
                            return true;
                        }
                        return false;
                    };
                    sp.hasSunColor = readVec4(&root, "SunColor", sp.sunColor);
                    if (const BethValue *v = root.Find("SunIlluminance"))
                        v->GetFloat(sp.sunIlluminance);
                    readVec4(&root, "SunGlareColor", sp.sunGlareColor);
                    if (const BethValue *v = root.Find("SunDiskTexture"))
                        v->GetString(sp.sunDiskTexture);
                    if (const BethValue *v = root.Find("SunDiskScreenSizeMin"))
                        v->GetFloat(sp.sunDiskScreenSizeMin);
                    if (const BethValue *v = root.Find("SunDiskScreenSizeMax"))
                        v->GetFloat(sp.sunDiskScreenSizeMax);
                    if (const BethValue *dd = root.Find("DuskDawnPreset")) {
                        readVec4(dd, "DirectionalColor", sp.duskDawnColor);
                        if (const BethValue *v = dd->Find("TransitionStartAngle"))
                            v->GetFloat(sp.transitionStartAngle);
                        if (const BethValue *v = dd->Find("TransitionEndAngle"))
                            v->GetFloat(sp.transitionEndAngle);
                    }
                    if (const BethValue *night = root.Find("NightPreset")) {
                        readVec4(night, "DirectionalColor", sp.nightColor);
                        if (const BethValue *v = night->Find("DirectionalIlluminance"))
                            v->GetFloat(sp.nightIlluminance);
                        readVec4(night, "GlareColor", sp.nightGlareColor);
                    }
                }
            }
        } else if (type == "WEAP") {
            if (sub.hasWeapWdmg || sub.hasWeapWfir || sub.weapShieldDamage > 0.0f) {
                obj.weapon.present = true;
                obj.weapon.hasStarfieldWeaponStats = true;
                obj.weapon.starfieldDamage = sub.weapDamage;
                obj.weapon.starfieldShieldDamage = sub.weapShieldDamage;
                obj.weapon.starfieldMinRange = sub.weapMinRange;
                obj.weapon.starfieldMaxRange = sub.weapMaxRange;
                obj.weapon.starfieldFireDelay = sub.weapFireDelay;
                obj.weapon.starfieldFireRate = sub.weapFireRate;
            }
        } else if (type == "WATR") {
            obj.water.present = true;
            if (sub.anamRaw != nullptr && sub.anamRawSize >= 1)
                obj.water.opacity = sub.anamRaw[0];
            if (sub.dnam != nullptr && sub.dnamSize >= 12) {
                obj.water.shallowColor = LeU32(sub.dnam);
                obj.water.deepColor = LeU32(sub.dnam + 4);
                obj.water.reflectionColor = LeU32(sub.dnam + 8);
            }
        }
        obj.scriptFormId = sub.scriFormId;
        if (type == "SCPT" && !sub.obScripts.empty())
            obj.obScript = std::move(sub.obScripts.front());
        if (type == "QUST") {
            obj.quest = std::move(sub.quest);
            obj.quest.scriptFormId = sub.scriFormId;
            if (obj.quest.scriptFormId != 0 || !obj.quest.stages.empty() || !obj.quest.aliases.empty())
                obj.quest.present = true;
        }
        if (sub.vmad != nullptr && !ParseVmad(sub.vmad, sub.vmadSize, type, obj.vmad)) {
            if (sub.vmadSize >= 2 && LeU16(sub.vmad) >= 6)
                obj.vmad = EsmVmAd{};
            else
                return Fail(error, type + " has malformed VMAD");
        }
        const size_t index = out.objects.size();
        out.objectIndex[formId] = index;
        if (!obj.editorId.empty())
            out.objectEditorIndex.emplace(LowerAscii(obj.editorId), index);
        if (type == "PGRD" && obj.pathgrid.present && !obj.pathgrid.cellName.empty())
            out.pathgridIndex[LowerAscii(obj.pathgrid.cellName)].push_back(index);
        out.objects.push_back(std::move(obj));
        return true;
    }

    bool WalkRange(size_t start, size_t end, const Tes4Context &context, int depth, std::string &error)
    {
        if (depth > kMaxGroupDepth)
            return Fail(error, "ESM group nesting exceeds depth limit");
        if (start > end || end > size)
            return Fail(error, "ESM container is out of range");
        size_t pos = start;
        Tes4Context current = context;
        while (pos <= end && end - pos >= recordHeaderSize) {
            const char *typePtr = reinterpret_cast<const char *>(data + pos);
            const uint32_t dataSize = LeU32(data + pos + 4);
            if (std::memcmp(typePtr, "GRUP", 4) == 0) {
                if (dataSize < recordHeaderSize || uint64_t(dataSize) > end - pos)
                    return Fail(error, "GRUP extends past its container");
                const int32_t groupType = static_cast<int32_t>(LeU32(data + pos + 12));
                Tes4Context next = current;
                EnterTes4Group(groupType, data + pos, next);
                if (!WalkRange(pos + recordHeaderSize, pos + dataSize, next, depth + 1, error))
                    return false;
                pos += dataSize;
                continue;
            }
            if (uint64_t(dataSize) > end - pos - recordHeaderSize)
                return Fail(error, "record extends past its container");
            const std::string type(typePtr, 4);
            const uint32_t flags = LeU32(data + pos + 8);
            const uint32_t formId = LeU32(data + pos + 12);
            if (type == "LAND") {
                if ((flags & 0x00000020u) != 0u || (flags & 0x00001000u) != 0u) {
                    pos += recordHeaderSize + dataSize;
                    continue;
                }
                const uint32_t cellFormId = current.activeCell ? current.activeCell : current.parentCell;
                const auto cellIt = out.cellIndex.find(cellFormId);
                if (cellIt != out.cellIndex.end() && cellIt->second < out.cells.size() &&
                    !out.cells[cellIt->second].IsInterior()) {
                    const EsmCell &cell = out.cells[cellIt->second];
                    const uint8_t *payload = data + pos + recordHeaderSize;
                    size_t payloadSize = dataSize;
                    const uint32_t effectiveFlags = EffectiveTes4Flags(flags, header20, payload, payloadSize);
                    std::vector<uint8_t> inflated;
                    if (effectiveFlags & kRecordFlagCompressed) {
                        if (!InflatePayload(payload, payloadSize, inflated, error))
                            return false;
                        payload = inflated.data();
                        payloadSize = inflated.size();
                    }
                    EsmLandData land;
                    if (!EsmReader::ParseTes4Land(payload, payloadSize, land, error))
                        return false;
                    land.gridX = cell.gridX;
                    land.gridY = cell.gridY;
                    land.worldspaceFormId = cell.worldspaceFormId;
                    out.inlineLands.push_back(std::move(land));
                }
                pos += recordHeaderSize + dataSize;
                continue;
            }
            if (type == "NAVM") {
                const uint32_t cellFormId = current.activeCell ? current.activeCell : current.parentCell;
                if (cellFormId != 0) {
                    EsmNavMeshRef ref;
                    ref.formId = formId;
                    ref.cellFormId = cellFormId;
                    ref.fileOffset = pos + recordHeaderSize;
                    ref.payloadSize = dataSize;
                    ref.flags = flags;
                    out.navMeshCellIndex[cellFormId].push_back(out.navMeshes.size());
                    out.navMeshes.push_back(std::move(ref));
                }
                pos += recordHeaderSize + dataSize;
                continue;
            }
            if (!ParseRecord(data + pos + recordHeaderSize, dataSize, type, flags, formId, current, error))
                return false;
            if (type == "DIAL") {
                const auto dialogueIt = out.dialogueFormIndex.find(formId);
                if (dialogueIt != out.dialogueFormIndex.end())
                    current.activeDialogue = dialogueIt->second;
            } else if (type == "CELL") {
                current.activeCell = formId;
                const auto cellIt = out.cellIndex.find(formId);
                if (cellIt != out.cellIndex.end() && cellIt->second < out.cells.size()) {
                    const EsmCell &cell = out.cells[cellIt->second];
                    current.gridX = cell.gridX;
                    current.gridY = cell.gridY;
                    current.exterior = !cell.IsInterior();
                }
            }
            pos += recordHeaderSize + dataSize;
        }
        if (pos != end)
            return Fail(error, "trailing bytes in ESM container");
        return true;
    }
};

class DiskParser {
    static constexpr size_t kBufSize = 16u * 1024u * 1024u;
    std::ifstream file;
    uint64_t fileSize = 0;
    std::vector<uint8_t> buf;
    uint64_t bufStart = 0;
    size_t bufLen = 0;
    std::vector<uint8_t> payloadScratch;
    std::unordered_set<uint32_t> seenUnknownSigs;
    std::string reusableType = "    ";
    double refParseMs = 0.0;
    double otherParseMs = 0.0;
    double readMs = 0.0;
    size_t refCount = 0;
    size_t otherCount = 0;
    EsmPlugin &out;
    std::string pluginSourcePath;
    bool localized = false;
    size_t recordHeaderSize = kTes4RecordHeaderSize;
    bool header20 = false;

    bool RefillAt(uint64_t offset, size_t minBytes, std::string &error)
    {
        if (offset >= fileSize)
            return Fail(error, "ESM read past EOF");
        const uint64_t avail = fileSize - offset;
        const size_t want = static_cast<size_t>(std::min<uint64_t>(std::max<size_t>(kBufSize, minBytes), avail));
        if (buf.size() < want)
            buf.resize(want);
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file)
            return Fail(error, "ESM seek failed");
        const auto tR0 = std::chrono::steady_clock::now();
        if (!file.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(want))) {
            const std::streamsize got = file.gcount();
            readMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tR0).count();
            if (got < static_cast<std::streamsize>(minBytes))
                return Fail(error, "ESM read failed");
            bufStart = offset;
            bufLen = static_cast<size_t>(got);
            return true;
        }
        readMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tR0).count();
        bufStart = offset;
        bufLen = want;
        return true;
    }

    // Returns a pointer valid until the next ReadSpan/ReadExact call. Zero-copy when inside buf.
    bool ReadSpan(uint64_t offset, size_t size, const uint8_t *&ptr, std::string &error)
    {
        if (size == 0) {
            ptr = nullptr;
            return true;
        }
        if (offset >= bufStart && offset + size <= bufStart + bufLen) {
            ptr = buf.data() + (offset - bufStart);
            return true;
        }
        if (size <= kBufSize) {
            if (!RefillAt(offset, size, error))
                return false;
            ptr = buf.data();
            return true;
        }
        payloadScratch.resize(size);
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file || !file.read(reinterpret_cast<char *>(payloadScratch.data()), static_cast<std::streamsize>(size)))
            return Fail(error, "ESM read failed");
        ptr = payloadScratch.data();
        return true;
    }

    bool ReadHeader(uint64_t offset, uint8_t outHdr[24], std::string &error)
    {
        const uint8_t *p = nullptr;
        if (!ReadSpan(offset, recordHeaderSize, p, error))
            return false;
        std::memcpy(outHdr, p, recordHeaderSize);
        return true;
    }

    static constexpr uint32_t Tag(char a, char b, char c, char d)
    {
        return uint32_t(uint8_t(a)) | (uint32_t(uint8_t(b)) << 8) |
               (uint32_t(uint8_t(c)) << 16) | (uint32_t(uint8_t(d)) << 24);
    }

    bool WalkRange(uint64_t start, uint64_t end, const Tes4Context &context, int depth, std::string &error)
    {
        if (depth > kMaxGroupDepth)
            return Fail(error, "ESM group nesting exceeds depth limit");
        if (start > end)
            return Fail(error, "ESM container is out of range");
        uint64_t pos = start;
        Tes4Context current = context;
        uint8_t header[24]{};
        while (pos <= end && end - pos >= recordHeaderSize) {
            if (!ReadHeader(pos, header, error))
                return false;
            const uint32_t sig = LeU32(header);
            const uint32_t dataSize = LeU32(header + 4);
            if (sig == Tag('G', 'R', 'U', 'P')) {
                if (dataSize < recordHeaderSize || uint64_t(dataSize) > end - pos)
                    return Fail(error, "GRUP extends past its container");
                const int32_t groupType = static_cast<int32_t>(LeU32(header + 12));
                Tes4Context next = current;
                EnterTes4Group(groupType, header, next);
                if (!WalkRange(pos + recordHeaderSize, pos + dataSize, next, depth + 1, error))
                    return false;
                pos += dataSize;
                continue;
            }
            const uint64_t payloadOffset = pos + recordHeaderSize;
            if (uint64_t(dataSize) > end - payloadOffset)
                return Fail(error, "record extends past its container");
            const uint32_t flags = LeU32(header + 8);
            if (sig == Tag('L', 'A', 'N', 'D')) {
                if ((flags & 0x00000020u) != 0u || (flags & 0x00001000u) != 0u) {
                    pos += recordHeaderSize + dataSize;
                    continue;
                }
                const uint32_t cellFormId = current.activeCell ? current.activeCell : current.parentCell;
                const auto cellIt = out.cellIndex.find(cellFormId);
                if (cellIt != out.cellIndex.end() && cellIt->second < out.cells.size() &&
                    !out.cells[cellIt->second].IsInterior()) {
                    const EsmCell &cell = out.cells[cellIt->second];
                    const uint64_t key = Tes4LandKey(cell.worldspaceFormId, cell.gridX, cell.gridY);
                    if (out.tes4LandIndex.find(key) == out.tes4LandIndex.end()) {
                        uint32_t effectiveFlags = flags;
                        if (header20 && (effectiveFlags & kRecordFlagCompressed) != 0) {
                            if (dataSize >= 6) {
                                const uint8_t *peek = nullptr;
                                if (!ReadSpan(payloadOffset, 6, peek, error))
                                    return false;
                                if (!LooksLikeCompressedPayload(peek, 6))
                                    effectiveFlags &= ~kRecordFlagCompressed;
                            } else {
                                effectiveFlags &= ~kRecordFlagCompressed;
                            }
                        }
                        EsmLandRef ref;
                        ref.gridX = cell.gridX;
                        ref.gridY = cell.gridY;
                        ref.fileOffset = payloadOffset;
                        ref.payloadSize = dataSize;
                        ref.worldspaceFormId = cell.worldspaceFormId;
                        ref.flags = effectiveFlags;
                        out.tes4LandIndex.emplace(key, out.lands.size());
                        out.lands.push_back(ref);
                    }
                }
                pos = payloadOffset + dataSize;
                continue;
            }
            if (sig == Tag('N', 'A', 'V', 'M') && EsmPlugin::IsTes4Family(out.format)) {
                const uint32_t formId = LeU32(header + 12);
                const uint32_t cellFormId = current.activeCell ? current.activeCell : current.parentCell;
                if (cellFormId != 0) {
                    EsmNavMeshRef ref;
                    ref.formId = formId;
                    ref.cellFormId = cellFormId;
                    ref.fileOffset = payloadOffset;
                    ref.payloadSize = dataSize;
                    ref.flags = flags;
                    ref.sourcePath = pluginSourcePath;
                    out.navMeshCellIndex[cellFormId].push_back(out.navMeshes.size());
                    out.navMeshes.push_back(std::move(ref));
                }
                pos = payloadOffset + dataSize;
                continue;
            }
            if (sig == Tag('S', 'C', 'E', 'N') && EsmPlugin::IsTes4Family(out.format)) {
                const uint32_t formId = LeU32(header + 12);
                if (formId != 0) {
                    EsmSceneRef ref;
                    ref.formId = formId;
                    ref.fileOffset = payloadOffset;
                    ref.payloadSize = dataSize;
                    ref.flags = flags;
                    out.sceneRefFormIndex[formId] = out.sceneRefs.size();
                    out.sceneRefs.push_back(ref);
                }
                // Fall through so eager scene lists/indexes stay populated across Parse() and LoadFile().
            }
            if (!IsKnownTes4Sig(sig)) {
                ++out.unknownRecordCount;
                if (seenUnknownSigs.insert(sig).second)
                    out.unknownRecordTypes.insert(std::string(reinterpret_cast<const char *>(header), 4));
                pos = payloadOffset + dataSize;
                continue;
            }
            std::memcpy(reusableType.data(), header, 4);
            if (dataSize > kMaxKnownRecordBytes)
                return Fail(error, reusableType + ": record payload is too large");
            const uint8_t *payloadPtr = nullptr;
            if (!ReadSpan(payloadOffset, dataSize, payloadPtr, error))
                return false;
            const uint32_t formId = LeU32(header + 12);
            Parser parser{nullptr, 0, out, localized};
            parser.recordHeaderSize = recordHeaderSize;
            parser.header20 = header20;
            const auto tP0 = std::chrono::steady_clock::now();
            if (!parser.ParseRecord(payloadPtr, dataSize, reusableType, flags, formId, current, error))
                return false;
            const double pMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tP0).count();
            if (sig == Tag('R', 'E', 'F', 'R') || sig == Tag('A', 'C', 'H', 'R') || sig == Tag('A', 'C', 'R', 'E')) {
                refParseMs += pMs;
                ++refCount;
            } else {
                otherParseMs += pMs;
                ++otherCount;
            }
            if (sig == Tag('D', 'I', 'A', 'L')) {
                const auto dialogueIt = out.dialogueFormIndex.find(formId);
                if (dialogueIt != out.dialogueFormIndex.end())
                    current.activeDialogue = dialogueIt->second;
            } else if (sig == Tag('C', 'E', 'L', 'L')) {
                current.activeCell = formId;
                const auto cellIt = out.cellIndex.find(formId);
                if (cellIt != out.cellIndex.end() && cellIt->second < out.cells.size()) {
                    const EsmCell &cell = out.cells[cellIt->second];
                    current.gridX = cell.gridX;
                    current.gridY = cell.gridY;
                    current.exterior = !cell.IsInterior();
                }
            }
            pos = payloadOffset + dataSize;
        }
        if (pos != end)
            return Fail(error, "trailing bytes in ESM container");
        return true;
    }

public:
    DiskParser(const std::string &path, EsmPlugin &plugin, bool pluginLocalized, size_t recordHeader = kTes4RecordHeaderSize)
        : out(plugin), pluginSourcePath(path), localized(pluginLocalized), recordHeaderSize(recordHeader),
          header20(recordHeader == kTes4OblivionRecordHeaderSize)
    {
        file = std::ifstream(std::filesystem::u8path(path), std::ios::binary);
        if (file) {
            file.seekg(0, std::ios::end);
            const std::streamoff len = file.tellg();
            if (len > 0)
                fileSize = static_cast<uint64_t>(len);
            file.seekg(0, std::ios::beg);
            buf.reserve(std::min<size_t>(kBufSize, static_cast<size_t>(fileSize > 0 ? fileSize : 1)));
        }
    }

    bool Run(uint64_t start, uint64_t end, std::string &error)
    {
        if (!file)
            return Fail(error, "cannot open ESM for streaming");
        if (end > fileSize)
            fileSize = end;
        const bool ok = WalkRange(start, end, Tes4Context{}, 0, error);
        if (ok && out.format == EsmPlugin::Starfield) {
            std::fprintf(stderr, "openck_engine: esm_walk_detail: read=%.0fms refr=%.0fms(%zu) other=%.0fms(%zu)\n",
                         readMs, refParseMs, refCount, otherParseMs, otherCount);
        }
        return ok;
    }
};

bool LoadPluginFile(const std::string &path, EsmPlugin &out, std::string &error, bool requireCells,
                    const std::string &stringsLanguage = "en")
{
    out = EsmPlugin{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open ESM '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0)
        return Fail(error, "ESM '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::array<uint8_t, 24> header{};
    file.read(reinterpret_cast<char *>(header.data()), header.size());
    const size_t headerRead = static_cast<size_t>(file.gcount());
    if (headerRead < 20)
        return Fail(error, "failed to read ESM header '" + path + "'");
    const bool tes3 = std::memcmp(header.data(), "TES3", 4) == 0;
    if (tes3) {
        std::vector<uint8_t> bytes(static_cast<size_t>(length));
        file.clear();
        file.seekg(0, std::ios::beg);
        if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
            return Fail(error, "failed to read ESM '" + path + "'");
        if (!ParseTes3(bytes.data(), bytes.size(), out, error, true, requireCells)) {
            error = path + ": " + error;
            return false;
        }
        out.sourcePath = path;
        return true;
    }
    if (std::memcmp(header.data(), "TES4", 4) != 0)
        return Fail(error, "not a TES3 or TES4 plugin '" + path + "'");
    const uint32_t dataSize = LeU32(header.data() + 4);
    constexpr uint64_t kMaxHeaderBytes = 64ull * 1024ull * 1024ull;
    if (dataSize > kMaxHeaderBytes)
        return Fail(error, "truncated TES4 header in '" + path + "'");
    const uint64_t firstGroupProbe = 24ull + dataSize + 16ull;
    const uint64_t probeSize = std::min<uint64_t>(static_cast<uint64_t>(length), firstGroupProbe);
    std::vector<uint8_t> probe(static_cast<size_t>(probeSize));
    file.clear();
    file.seekg(0, std::ios::beg);
    if (probeSize > 0 && !file.read(reinterpret_cast<char *>(probe.data()), static_cast<std::streamsize>(probeSize)))
        return Fail(error, "failed to read ESM header '" + path + "'");
    size_t headerSize = kTes4RecordHeaderSize;
    uint16_t formVersion = 0;
    float hedrVersion = 0.0f;
    if (!DetectTes4HeaderLayout(probe.data(), probe.size(), headerSize, formVersion, hedrVersion))
        return Fail(error, "truncated TES4 header in '" + path + "'");
    const uint64_t firstGroup = uint64_t(headerSize) + dataSize;
    if (firstGroup > static_cast<uint64_t>(length))
        return Fail(error, "truncated TES4 header in '" + path + "'");
    out.format = ClassifyTes4Format(headerSize, formVersion, hedrVersion);
    out.hedrVersion = hedrVersion;
    out.formVersion = formVersion;
    out.hasFormVersionField = headerSize == kTes4RecordHeaderSize;
    out.recordHeaderSize = static_cast<uint8_t>(headerSize);
    out.localized = (LeU32(header.data() + 8) & 0x80u) != 0;
    if (out.localized)
        EsmReader::LoadStringsForPlugin(path, stringsLanguage, out.stringsTable);
    const auto tWalkStart = std::chrono::steady_clock::now();
    {
        DiskParser parser(path, out, out.localized, headerSize);
        if (!parser.Run(firstGroup, static_cast<uint64_t>(length), error)) {
            error = path + ": " + error;
            return false;
        }
    }
    const auto tWalkDone = std::chrono::steady_clock::now();
    if (requireCells && out.cells.empty()) {
        error = path + ": ESM contains no CELL records";
        return false;
    }
    FinalizeTes4LandTexturePaths(out);
    const auto tLandDone = std::chrono::steady_clock::now();
    FinalizeTes4ReferenceIndex(out);
    const auto tRefsDone = std::chrono::steady_clock::now();
    if (out.format == EsmPlugin::Starfield) {
        const auto ms = [](auto a, auto b) {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        std::fprintf(stderr, "openck_engine: esm_timing: walk=%.0fms land=%.0fms refs=%.0fms objs=%zu cells=%zu\n",
                     ms(tWalkStart, tWalkDone), ms(tWalkDone, tLandDone), ms(tLandDone, tRefsDone),
                     out.objects.size(), out.cells.size());
    }
    out.sourcePath = path;
    return true;
}

std::string MasterBaseName(const std::string &raw)
{
    size_t end = raw.size();
    while (end > 0 && (raw[end - 1] == '\0' || raw[end - 1] == '\r' || raw[end - 1] == '\n' ||
                       raw[end - 1] == ' ' || raw[end - 1] == '\t'))
        --end;
    std::string name = raw.substr(0, end);
    std::replace(name.begin(), name.end(), '\\', '/');
    const size_t slash = name.find_last_of('/');
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    return name;
}

bool ReadMasterNamesFromFile(const std::string &path, std::vector<std::string> &out, std::string &error)
{
    out.clear();
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open plugin '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length < 16)
        return Fail(error, "plugin '" + path + "' is too small to contain a header");
    constexpr uint64_t kMaxHeaderBytes = 64ull * 1024ull * 1024ull;
    file.seekg(0, std::ios::beg);
    std::array<uint8_t, 24> header{};
    file.read(reinterpret_cast<char *>(header.data()), header.size());
    const size_t headerRead = static_cast<size_t>(file.gcount());
    const bool tes3 = headerRead >= 16 && std::memcmp(header.data(), "TES3", 4) == 0;
    const bool tes4 = headerRead >= 20 && std::memcmp(header.data(), "TES4", 4) == 0;
    if (!tes3 && !tes4)
        return Fail(error, "plugin '" + path + "' does not start with a TES3 or TES4 header");
    uint64_t payloadOffset = 0;
    uint64_t payloadSize = 0;
    if (tes3) {
        payloadOffset = 16;
        payloadSize = LeU32(header.data() + 4);
    } else {
        payloadSize = LeU32(header.data() + 4);
        if (payloadSize > kMaxHeaderBytes)
            return Fail(error, "plugin '" + path + "' has an invalid header size");
        const uint64_t probeSize =
            std::min<uint64_t>(static_cast<uint64_t>(length), 24ull + payloadSize + 16ull);
        std::vector<uint8_t> probe(static_cast<size_t>(probeSize));
        file.clear();
        file.seekg(0, std::ios::beg);
        if (probeSize > 0 && !file.read(reinterpret_cast<char *>(probe.data()),
                                        static_cast<std::streamsize>(probeSize)))
            return Fail(error, "plugin '" + path + "' has an invalid header size");
        size_t headerSize = kTes4RecordHeaderSize;
        uint16_t formVersion = 0;
        float hedrVersion = 0.0f;
        if (!DetectTes4HeaderLayout(probe.data(), probe.size(), headerSize, formVersion, hedrVersion))
            return Fail(error, "plugin '" + path + "' has an invalid header size");
        payloadOffset = headerSize;
    }
    if (payloadOffset + payloadSize > static_cast<uint64_t>(length))
        return Fail(error, "plugin '" + path + "' has an invalid header size");
    std::vector<uint8_t> payload(static_cast<size_t>(payloadSize));
    file.seekg(static_cast<std::streamoff>(payloadOffset), std::ios::beg);
    if (payloadSize > 0 && !file.read(reinterpret_cast<char *>(payload.data()),
                                       static_cast<std::streamsize>(payloadSize)))
        return Fail(error, "failed to read plugin header '" + path + "'");
    size_t pos = 0;
    auto readSubHeader = [&](std::string &tag, uint32_t &size) -> bool {
        if (tes3) {
            if (pos + 8 > payload.size())
                return false;
            tag.assign(reinterpret_cast<const char *>(payload.data() + pos), 4);
            size = LeU32(payload.data() + pos + 4);
            pos += 8;
        } else {
            if (pos + 6 > payload.size())
                return false;
            tag.assign(reinterpret_cast<const char *>(payload.data() + pos), 4);
            size = LeU16(payload.data() + pos + 4);
            pos += 6;
            if (tag == "XXXX") {
                if (size != 4 || pos + 4 > payload.size())
                    return false;
                size = LeU32(payload.data() + pos);
                pos += 4;
                if (pos + 6 > payload.size())
                    return false;
                tag.assign(reinterpret_cast<const char *>(payload.data() + pos), 4);
                const uint16_t zeroSize = LeU16(payload.data() + pos + 4);
                if (zeroSize != 0)
                    return false;
                pos += 6;
            }
        }
        if (size_t(size) > payload.size() - pos)
            return false;
        return true;
    };
    std::string tag;
    uint32_t subSize = 0;
    while (payload.size() - pos >= (tes3 ? 8u : 6u)) {
        if (!readSubHeader(tag, subSize))
            return Fail(error, "malformed header subrecords in '" + path + "'");
        if (tag == "MAST") {
            const std::string name = MasterBaseName(ZString(payload.data() + pos, subSize));
            if (!name.empty())
                out.push_back(name);
        }
        pos += subSize;
    }
    if (pos != payload.size())
        return Fail(error, "trailing bytes in plugin header '" + path + "'");
    return true;
}

void RebuildOverlayIndices(EsmPlugin &plugin)
{
    plugin.objectIndex.clear();
    plugin.objectEditorIndex.clear();
    plugin.pathgridIndex.clear();
    for (size_t i = 0; i < plugin.objects.size(); ++i) {
        const EsmObject &obj = plugin.objects[i];
        if (obj.formId != 0)
            plugin.objectIndex[obj.formId] = i;
        if (!obj.editorId.empty() && obj.type != "PGRD")
            plugin.objectEditorIndex.emplace(LowerAscii(obj.editorId), i);
        if (obj.type == "PGRD" && obj.pathgrid.present && !obj.pathgrid.cellName.empty())
            plugin.pathgridIndex[LowerAscii(obj.pathgrid.cellName)].push_back(i);
    }
    plugin.cellIndex.clear();
    for (size_t i = 0; i < plugin.cells.size(); ++i) {
        if (plugin.cells[i].formId != 0)
            plugin.cellIndex[plugin.cells[i].formId] = i;
    }
    plugin.refIndex.clear();
    for (size_t ci = 0; ci < plugin.cells.size(); ++ci) {
        const std::vector<EsmRef> &refs = plugin.cells[ci].refs;
        for (size_t ri = 0; ri < refs.size(); ++ri) {
            if (refs[ri].formId != 0)
                plugin.refIndex[refs[ri].formId] = std::make_pair(ci, ri);
        }
    }
    plugin.landTextureIndex.clear();
    plugin.landTextureFormIndex.clear();
    for (size_t i = 0; i < plugin.landTextures.size(); ++i) {
        const EsmLandTexture &lt = plugin.landTextures[i];
        if (lt.formId != 0)
            plugin.landTextureFormIndex[lt.formId] = i;
        else
            plugin.landTextureIndex[lt.index] = i;
    }
    plugin.dialogueIndex.clear();
    plugin.dialogueFormIndex.clear();
    for (size_t i = 0; i < plugin.dialogues.size(); ++i) {
        const EsmDialogue &d = plugin.dialogues[i];
        if (!d.editorId.empty())
            plugin.dialogueIndex[LowerAscii(d.editorId)] = i;
        if (d.formId != 0)
            plugin.dialogueFormIndex[d.formId] = i;
    }
    plugin.sceneIndex.clear();
    plugin.sceneFormIndex.clear();
    for (size_t i = 0; i < plugin.scenes.size(); ++i) {
        const EsmScene &s = plugin.scenes[i];
        if (!s.editorId.empty())
            plugin.sceneIndex[LowerAscii(s.editorId)] = i;
        if (s.formId != 0)
            plugin.sceneFormIndex[s.formId] = i;
    }
    plugin.navMeshCellIndex.clear();
    for (size_t i = 0; i < plugin.navMeshes.size(); ++i) {
        if (plugin.navMeshes[i].cellFormId != 0)
            plugin.navMeshCellIndex[plugin.navMeshes[i].cellFormId].push_back(i);
    }
}

bool ApplyOverlayImpl(EsmPlugin &base, const EsmPlugin &patch, std::string &error)
{
    if (patch.format == EsmPlugin::Unknown)
        return Fail(error, "overlay plugin has no TES3/TES4 format");
    if (base.format == EsmPlugin::Unknown)
        return Fail(error, "overlay master has no TES3/TES4 format");
    if ((base.format == EsmPlugin::Tes3) != (patch.format == EsmPlugin::Tes3))
        return Fail(error, "overlay plugin format does not match its master");

    if (base.format == EsmPlugin::Tes3) {
        uint32_t nextObjectFormId = 0x80000000u;
        for (const EsmObject &obj : base.objects) {
            if (obj.formId >= nextObjectFormId)
                nextObjectFormId = obj.formId + 1u;
        }
        uint32_t nextCellFormId = 0x40000000u;
        for (const EsmCell &cell : base.cells) {
            if (cell.formId >= nextCellFormId)
                nextCellFormId = cell.formId + 1u;
        }
        uint32_t nextRefFormId = 0x20000000u;
        for (const EsmCell &cell : base.cells) {
            for (const EsmRef &ref : cell.refs) {
                if (ref.formId >= nextRefFormId)
                    nextRefFormId = ref.formId + 1u;
            }
        }

        for (const EsmObject &src : patch.objects) {
            size_t found = base.objects.size();
            if (!src.editorId.empty()) {
                const std::string key = LowerAscii(src.editorId);
                for (size_t i = 0; i < base.objects.size(); ++i) {
                    if (LowerAscii(base.objects[i].editorId) == key) {
                        found = i;
                        break;
                    }
                }
            }
            if (found < base.objects.size()) {
                const uint32_t keepFormId = base.objects[found].formId;
                base.objects[found] = src;
                base.objects[found].formId = keepFormId;
                ++base.overlayObjectsOverridden;
            } else {
                EsmObject copy = src;
                copy.formId = nextObjectFormId++;
                base.objects.push_back(std::move(copy));
            }
        }

        for (const EsmCell &src : patch.cells) {
            size_t found = base.cells.size();
            if (!src.editorId.empty()) {
                const std::string key = LowerAscii(src.editorId);
                for (size_t i = 0; i < base.cells.size(); ++i) {
                    if (LowerAscii(base.cells[i].editorId) == key) {
                        found = i;
                        break;
                    }
                }
            }
            if (found >= base.cells.size()) {
                EsmCell copy = src;
                copy.formId = nextCellFormId++;
                for (EsmRef &ref : copy.refs)
                    ref.formId = nextRefFormId++;
                base.cells.push_back(std::move(copy));
                ++base.overlayCellsAdded;
                continue;
            }
            EsmCell &dst = base.cells[found];
            const uint32_t keepCellFormId = dst.formId;
            std::vector<EsmRef> existing = std::move(dst.refs);
            dst = src;
            dst.formId = keepCellFormId;
            dst.refs = std::move(existing);
            for (const EsmRef &patchRef : src.refs) {
                size_t refFound = dst.refs.size();
                if (!patchRef.editorId.empty()) {
                    const std::string refKey = LowerAscii(patchRef.editorId);
                    for (size_t i = 0; i < dst.refs.size(); ++i) {
                        if (LowerAscii(dst.refs[i].editorId) == refKey) {
                            refFound = i;
                            break;
                        }
                    }
                }
                if (refFound < dst.refs.size()) {
                    const uint32_t keepRefFormId = dst.refs[refFound].formId;
                    dst.refs[refFound] = patchRef;
                    dst.refs[refFound].formId = keepRefFormId;
                    ++base.overlayRefsOverridden;
                } else {
                    EsmRef copy = patchRef;
                    copy.formId = nextRefFormId++;
                    dst.refs.push_back(std::move(copy));
                    ++base.overlayRefsAdded;
                }
            }
        }

        RebuildOverlayIndices(base);
        std::unordered_map<std::string, uint32_t> objectByEditor;
        for (const EsmObject &obj : base.objects) {
            if (!obj.editorId.empty())
                objectByEditor.emplace(LowerAscii(obj.editorId), obj.formId);
        }
        for (EsmCell &cell : base.cells) {
            for (EsmRef &ref : cell.refs) {
                if (ref.baseEditorId.empty())
                    continue;
                const auto it = objectByEditor.find(LowerAscii(ref.baseEditorId));
                if (it != objectByEditor.end())
                    ref.baseFormId = it->second;
            }
        }
    } else {
        for (const EsmObject &src : patch.objects) {
            size_t found = base.objects.size();
            for (size_t i = 0; i < base.objects.size(); ++i) {
                if (base.objects[i].formId == src.formId) {
                    found = i;
                    break;
                }
            }
            if (found < base.objects.size()) {
                base.objects[found] = src;
                ++base.overlayObjectsOverridden;
            } else {
                base.objects.push_back(src);
            }
        }

        for (const EsmWorldspace &src : patch.worldspaces) {
            bool replaced = false;
            for (EsmWorldspace &dst : base.worldspaces) {
                if (dst.formId == src.formId) {
                    dst = src;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                base.worldspaces.push_back(src);
        }

        std::unordered_map<uint32_t, std::pair<size_t, size_t>> refPositions;
        for (size_t ci = 0; ci < base.cells.size(); ++ci) {
            for (size_t ri = 0; ri < base.cells[ci].refs.size(); ++ri) {
                const uint32_t formId = base.cells[ci].refs[ri].formId;
                if (formId != 0)
                    refPositions[formId] = std::make_pair(ci, ri);
            }
        }

        for (const EsmCell &srcCell : patch.cells) {
            size_t destCellIndex = base.cells.size();
            for (size_t ci = 0; ci < base.cells.size(); ++ci) {
                if (base.cells[ci].formId == srcCell.formId) {
                    destCellIndex = ci;
                    break;
                }
            }
            if (destCellIndex < base.cells.size()) {
                EsmCell &dst = base.cells[destCellIndex];
                std::vector<EsmRef> keepRefs = std::move(dst.refs);
                const uint32_t keepFormId = dst.formId;
                dst = srcCell;
                dst.formId = keepFormId;
                dst.refs = std::move(keepRefs);
            } else {
                EsmCell newCell = srcCell;
                newCell.refs.clear();
                base.cells.push_back(std::move(newCell));
                destCellIndex = base.cells.size() - 1;
                ++base.overlayCellsAdded;
            }
            for (const EsmRef &srcRef : srcCell.refs) {
                const auto existing = refPositions.find(srcRef.formId);
                if (existing != refPositions.end()) {
                    const size_t ci = existing->second.first;
                    const size_t ri = existing->second.second;
                    if (ci < base.cells.size() && ri < base.cells[ci].refs.size()) {
                        EsmRef replacement = srcRef;
                        replacement.cellFormId = base.cells[ci].formId;
                        base.cells[ci].refs[ri] = std::move(replacement);
                        ++base.overlayRefsOverridden;
                        continue;
                    }
                }
                EsmRef copy = srcRef;
                copy.cellFormId = base.cells[destCellIndex].formId;
                const size_t newIndex = base.cells[destCellIndex].refs.size();
                base.cells[destCellIndex].refs.push_back(std::move(copy));
                if (srcRef.formId != 0)
                    refPositions[srcRef.formId] = std::make_pair(destCellIndex, newIndex);
                ++base.overlayRefsAdded;
            }
        }
        for (const auto &tx : patch.textureSetPaths)
            base.textureSetPaths[tx.first] = tx.second;
        for (const auto &tx : patch.textureSets)
            base.textureSets[tx.first] = tx.second;
        for (const EsmLandTexture &lt : patch.landTextures) {
            bool replaced = false;
            if (lt.formId != 0) {
                const auto it = base.landTextureFormIndex.find(lt.formId);
                if (it != base.landTextureFormIndex.end() && it->second < base.landTextures.size()) {
                    base.landTextures[it->second] = lt;
                    replaced = true;
                }
            }
            if (!replaced) {
                if (lt.formId != 0)
                    base.landTextureFormIndex[lt.formId] = base.landTextures.size();
                base.landTextures.push_back(lt);
            }
        }
        for (const EsmDialogue &dlg : patch.dialogues) {
            bool replaced = false;
            if (dlg.formId != 0) {
                const auto it = base.dialogueFormIndex.find(dlg.formId);
                if (it != base.dialogueFormIndex.end() && it->second < base.dialogues.size()) {
                    base.dialogues[it->second] = dlg;
                    replaced = true;
                }
            }
            if (!replaced) {
                const size_t idx = base.dialogues.size();
                if (dlg.formId != 0)
                    base.dialogueFormIndex[dlg.formId] = idx;
                if (!dlg.editorId.empty())
                    base.dialogueIndex[LowerAscii(dlg.editorId)] = idx;
                base.dialogues.push_back(dlg);
            }
        }
        for (const EsmScene &scn : patch.scenes) {
            bool replaced = false;
            if (scn.formId != 0) {
                const auto it = base.sceneFormIndex.find(scn.formId);
                if (it != base.sceneFormIndex.end() && it->second < base.scenes.size()) {
                    base.scenes[it->second] = scn;
                    replaced = true;
                }
            }
            if (!replaced) {
                const size_t idx = base.scenes.size();
                if (scn.formId != 0)
                    base.sceneFormIndex[scn.formId] = idx;
                if (!scn.editorId.empty())
                    base.sceneIndex[LowerAscii(scn.editorId)] = idx;
                base.scenes.push_back(scn);
            }
        }
        for (const EsmNavMeshRef &nav : patch.navMeshes) {
            EsmNavMeshRef copy = nav;
            if (copy.sourcePath.empty())
                copy.sourcePath = patch.sourcePath;
            bool replaced = false;
            if (copy.formId != 0) {
                for (EsmNavMeshRef &existing : base.navMeshes) {
                    if (existing.formId == copy.formId) {
                        existing = copy;
                        replaced = true;
                        break;
                    }
                }
            }
            if (!replaced)
                base.navMeshes.push_back(std::move(copy));
        }
        RebuildOverlayIndices(base);
    }
    return true;
}

std::string FindFileInDirectory(const std::string &dir, const std::string &name)
{
    if (dir.empty() || name.empty())
        return {};
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::u8path(dir);
    const std::filesystem::path direct = base / std::filesystem::u8path(name);
    if (std::filesystem::is_regular_file(direct, ec))
        return direct.lexically_normal().generic_u8string();
    const std::string target = LowerAscii(name);
    std::filesystem::directory_iterator it(base, ec);
    for (const std::filesystem::directory_iterator end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        if (LowerAscii(it->path().filename().u8string()) == target)
            return it->path().lexically_normal().generic_u8string();
    }
    return {};
}

} // namespace

const EsmObject *EsmPlugin::FindObject(uint32_t formId) const
{
    auto it = objectIndex.find(formId);
    if (it == objectIndex.end())
        return nullptr;
    return &objects[it->second];
}

const EsmObject *EsmPlugin::FindObjectByEditorId(const std::string &editorId) const
{
    const auto it = objectEditorIndex.find(LowerAscii(editorId));
    if (it == objectEditorIndex.end() || it->second >= objects.size())
        return nullptr;
    return &objects[it->second];
}

const EsmCell *EsmPlugin::FindCellByFormId(uint32_t formId) const
{
    const auto it = cellIndex.find(formId);
    if (it == cellIndex.end() || it->second >= cells.size())
        return nullptr;
    return &cells[it->second];
}

const EsmRef *EsmPlugin::FindRef(uint32_t formId, const EsmCell **outCell) const
{
    const auto it = refIndex.find(formId);
    if (it == refIndex.end() || it->second.first >= cells.size())
        return nullptr;
    const EsmCell &cell = cells[it->second.first];
    if (it->second.second >= cell.refs.size())
        return nullptr;
    if (outCell != nullptr)
        *outCell = &cell;
    return &cell.refs[it->second.second];
}

bool EsmPlugin::IsRefInitiallyEnabled(const EsmRef &ref) const
{
    auto resolve = [&](auto &self, const EsmRef &current, int depth) -> bool {
        if (current.enableParentFormId == 0 || depth >= 16)
            return !current.initiallyDisabled;
        const EsmRef *parent = FindRef(current.enableParentFormId);
        if (parent == nullptr)
            return !current.initiallyDisabled;
        bool enabled = self(self, *parent, depth + 1);
        if ((current.enableParentFlags & 1u) != 0)
            enabled = !enabled;
        return enabled;
    };
    return resolve(resolve, ref, 0);
}

const EsmBodyPart *EsmPlugin::FindBodyPart(const std::string &editorId) const
{
    const auto it = bodyPartIndex.find(LowerAscii(editorId));
    if (it == bodyPartIndex.end() || it->second >= bodyParts.size())
        return nullptr;
    return &bodyParts[it->second];
}

const EsmDialogue *EsmPlugin::FindDialogue(const std::string &editorId) const
{
    const std::string key = LowerAscii(editorId);
    const auto it = dialogueIndex.find(key);
    if (it != dialogueIndex.end() && it->second < dialogues.size())
        return &dialogues[it->second];
    for (const EsmDialogue &dialogue : dialogues) {
        if (LowerAscii(dialogue.editorId) == key)
            return &dialogue;
    }
    return nullptr;
}

const EsmScene *EsmPlugin::FindScene(const std::string &editorId) const
{
    const std::string key = LowerAscii(editorId);
    const auto it = sceneIndex.find(key);
    if (it != sceneIndex.end() && it->second < scenes.size())
        return &scenes[it->second];
    for (const EsmScene &scene : scenes) {
        if (LowerAscii(scene.editorId) == key)
            return &scene;
    }
    return nullptr;
}

const EsmScene *EsmPlugin::FindSceneByFormId(uint32_t formId) const
{
    if (formId == 0)
        return nullptr;
    const auto it = sceneFormIndex.find(formId);
    if (it != sceneFormIndex.end() && it->second < scenes.size())
        return &scenes[it->second];
    return nullptr;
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

const EsmCell *EsmPlugin::FindExteriorCell(int32_t gridX, int32_t gridY) const
{
    for (const EsmCell &c : cells) {
        if (!c.IsInterior() && !c.isWorldspacePersistent && c.gridX == gridX && c.gridY == gridY)
            return &c;
    }
    return nullptr;
}

const EsmCell *EsmPlugin::FindExteriorCell(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const
{
    for (const EsmCell &c : cells) {
        if (!c.IsInterior() && !c.isWorldspacePersistent && c.gridX == gridX && c.gridY == gridY &&
            (worldspaceFormId == 0 || c.worldspaceFormId == worldspaceFormId))
            return &c;
    }
    return nullptr;
}

const EsmCell *EsmPlugin::FindWorldspacePersistentCell(uint32_t worldspaceFormId) const
{
    if (worldspaceFormId == 0)
        return nullptr;
    for (const EsmCell &c : cells) {
        if (c.isWorldspacePersistent && c.worldspaceFormId == worldspaceFormId)
            return &c;
    }
    return nullptr;
}

const EsmLandRef *EsmPlugin::FindLandRef(int32_t gridX, int32_t gridY) const
{
    const auto it = landIndex.find(LandKey(gridX, gridY));
    if (it == landIndex.end() || it->second >= lands.size())
        return nullptr;
    return &lands[it->second];
}

const EsmLandRef *EsmPlugin::FindLandRef(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const
{
    if (!EsmPlugin::IsTes4Family(format) && worldspaceFormId == 0)
        return FindLandRef(gridX, gridY);
    if (worldspaceFormId != 0) {
        const auto it = tes4LandIndex.find(Tes4LandKey(worldspaceFormId, gridX, gridY));
        if (it == tes4LandIndex.end() || it->second >= lands.size())
            return nullptr;
        return &lands[it->second];
    }
    for (const EsmLandRef &land : lands) {
        if (land.gridX == gridX && land.gridY == gridY)
            return &land;
    }
    return nullptr;
}

const EsmLandData *EsmPlugin::FindInlineLand(int32_t gridX, int32_t gridY) const
{
    for (const EsmLandData &land : inlineLands) {
        if (land.gridX == gridX && land.gridY == gridY)
            return &land;
    }
    return nullptr;
}

const EsmLandData *EsmPlugin::FindInlineLand(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const
{
    for (const EsmLandData &land : inlineLands) {
        if (land.gridX == gridX && land.gridY == gridY &&
            (worldspaceFormId == 0 || land.worldspaceFormId == worldspaceFormId))
            return &land;
    }
    return nullptr;
}

const EsmLandTexture *EsmPlugin::FindLandTexture(int32_t index) const
{
    const auto it = landTextureIndex.find(index);
    if (it == landTextureIndex.end() || it->second >= landTextures.size())
        return nullptr;
    return &landTextures[it->second];
}

const EsmLandTexture *EsmPlugin::FindLandTextureByFormId(uint32_t formId) const
{
    const auto it = landTextureFormIndex.find(formId);
    if (it == landTextureFormIndex.end() || it->second >= landTextures.size())
        return nullptr;
    return &landTextures[it->second];
}

const EsmPathgridData *EsmPlugin::FindPathgrid(const std::string &cellName) const
{
    const auto it = pathgridIndex.find(LowerAscii(cellName));
    if (it == pathgridIndex.end())
        return nullptr;
    for (size_t index : it->second) {
        const EsmObject &obj = objects[index];
        if (obj.type == "PGRD" && obj.pathgrid.gridX == 0 && obj.pathgrid.gridY == 0)
            return &obj.pathgrid;
    }
    for (size_t index : it->second) {
        const EsmObject &obj = objects[index];
        if (obj.type == "PGRD")
            return &obj.pathgrid;
    }
    return nullptr;
}

const EsmPathgridData *EsmPlugin::FindPathgrid(const std::string &cellName, int32_t gridX, int32_t gridY) const
{
    const auto it = pathgridIndex.find(LowerAscii(cellName));
    if (it == pathgridIndex.end())
        return nullptr;
    for (size_t index : it->second) {
        const EsmObject &obj = objects[index];
        if (obj.type == "PGRD" && obj.pathgrid.gridX == gridX && obj.pathgrid.gridY == gridY)
            return &obj.pathgrid;
    }
    return nullptr;
}

bool EsmPlugin::GetGameSettingFloat(const std::string &name, float &out) const
{
    const EsmObject *obj = FindObjectByEditorId(name);
    if (obj == nullptr || obj->type != "GMST" || !obj->gameSetting.present)
        return false;
    if (obj->gameSetting.type == 'f') {
        out = obj->gameSetting.floatValue;
        return true;
    }
    if (obj->gameSetting.type == 'i') {
        out = static_cast<float>(obj->gameSetting.intValue);
        return true;
    }
    return false;
}

bool EsmPlugin::GetGameSettingInt(const std::string &name, int &out) const
{
    const EsmObject *obj = FindObjectByEditorId(name);
    if (obj == nullptr || obj->type != "GMST" || !obj->gameSetting.present)
        return false;
    if (obj->gameSetting.type == 'i') {
        out = obj->gameSetting.intValue;
        return true;
    }
    if (obj->gameSetting.type == 'f') {
        out = static_cast<int>(obj->gameSetting.floatValue);
        return true;
    }
    return false;
}

bool EsmPlugin::GetGameSettingString(const std::string &name, std::string &out) const
{
    const EsmObject *obj = FindObjectByEditorId(name);
    if (obj == nullptr || obj->type != "GMST" || !obj->gameSetting.present || obj->gameSetting.type != 's')
        return false;
    out = obj->gameSetting.stringValue;
    return true;
}

bool EsmPlugin::GetGlobalFloat(const std::string &name, float &out) const
{
    const EsmObject *obj = FindObjectByEditorId(name);
    if (obj == nullptr || obj->type != "GLOB" || !obj->global.present)
        return false;
    out = obj->global.type == 'l' ? static_cast<float>(obj->global.intValue) : obj->global.floatValue;
    return true;
}

bool EsmReader::ParseLand(const uint8_t *data, size_t size, EsmLandData &out, std::string &error)
{
    out = EsmLandData{};
    error.clear();
    if (data == nullptr || size < 8)
        return Fail(error, "empty or truncated TES3 LAND record");
    bool sawIntv = false;
    size_t pos = 0;
    while (pos + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(data + pos);
        const uint32_t subSize = LeU32(data + pos + 4);
        pos += 8;
        if (size_t(subSize) > size - pos)
            return Fail(error, "TES3 LAND subrecord extends past record");
        const uint8_t *body = data + pos;
        pos += subSize;
        if (std::memcmp(tag, "INTV", 4) == 0) {
            if (subSize < 8)
                return Fail(error, "truncated TES3 LAND INTV subrecord");
            out.gridX = static_cast<int32_t>(LeU32(body));
            out.gridY = static_cast<int32_t>(LeU32(body + 4));
            sawIntv = true;
        } else if (std::memcmp(tag, "DATA", 4) == 0) {
            if (subSize < 4)
                return Fail(error, "truncated TES3 LAND DATA subrecord");
            out.flags = LeU32(body);
        } else if (std::memcmp(tag, "VNML", 4) == 0) {
            if (subSize < EsmLandData::kNumVerts * 3u)
                return Fail(error, "truncated TES3 LAND VNML subrecord");
            out.normals.resize(EsmLandData::kNumVerts * 3u);
            std::memcpy(out.normals.data(), body, out.normals.size());
            out.hasNormals = true;
        } else if (std::memcmp(tag, "VHGT", 4) == 0) {
            if (subSize < 4u + EsmLandData::kNumVerts)
                return Fail(error, "truncated TES3 LAND VHGT subrecord");
            const float offset = LeF32(body);
            if (!std::isfinite(offset))
                return Fail(error, "TES3 LAND VHGT height offset is not finite");
            out.heightOffset = offset;
            out.heights.resize(EsmLandData::kNumVerts);
            float minHeight = std::numeric_limits<float>::max();
            float maxHeight = -std::numeric_limits<float>::max();
            float rowOffset = offset;
            for (int y = 0; y < EsmLandData::kSize; ++y) {
                rowOffset += static_cast<float>(static_cast<int8_t>(body[4 + y * EsmLandData::kSize]));
                float colOffset = rowOffset;
                out.heights[size_t(y) * EsmLandData::kSize] = colOffset * 8.0f;
                minHeight = std::min(minHeight, colOffset * 8.0f);
                maxHeight = std::max(maxHeight, colOffset * 8.0f);
                for (int x = 1; x < EsmLandData::kSize; ++x) {
                    colOffset += static_cast<float>(static_cast<int8_t>(body[4 + y * EsmLandData::kSize + x]));
                    const float height = colOffset * 8.0f;
                    out.heights[size_t(y) * EsmLandData::kSize + x] = height;
                    minHeight = std::min(minHeight, height);
                    maxHeight = std::max(maxHeight, height);
                }
            }
            out.hasHeights = true;
            out.minHeight = minHeight;
            out.maxHeight = maxHeight;
        } else if (std::memcmp(tag, "VCLR", 4) == 0) {
            if (subSize < EsmLandData::kNumVerts * 3u)
                return Fail(error, "truncated TES3 LAND VCLR subrecord");
            out.colors.resize(EsmLandData::kNumVerts * 3u);
            std::memcpy(out.colors.data(), body, out.colors.size());
            out.hasColors = true;
        } else if (std::memcmp(tag, "VTEX", 4) == 0) {
            if (subSize < EsmLandData::kNumTextures * 2u)
                return Fail(error, "truncated TES3 LAND VTEX subrecord");
            out.textures.resize(EsmLandData::kNumTextures);
            for (size_t i = 0; i < EsmLandData::kNumTextures; ++i)
                out.textures[i] = LeU16(body + i * 2u);
            out.hasTextures = true;
        } else if (std::memcmp(tag, "WNAM", 4) == 0) {
            if (subSize < 81u)
                return Fail(error, "truncated TES3 LAND WNAM subrecord");
        } else if (std::memcmp(tag, "DELE", 4) == 0) {
            if (subSize < 4u)
                return Fail(error, "truncated TES3 LAND DELE subrecord");
        }
    }
    if (pos != size)
        return Fail(error, "trailing bytes in TES3 LAND record");
    if (!sawIntv)
        return Fail(error, "TES3 LAND record is missing INTV");
    return true;
}

bool EsmReader::LoadLand(const EsmPlugin &plugin, int32_t gridX, int32_t gridY, EsmLandData &out,
                         std::string *error)
{
    out = EsmLandData{};
    if (error != nullptr)
        error->clear();
    if (const EsmLandData *inlineLand = plugin.FindInlineLand(gridX, gridY)) {
        out = *inlineLand;
        return true;
    }
    const EsmLandRef *ref = plugin.FindLandRef(gridX, gridY);
    if (ref == nullptr) {
        if (error != nullptr)
            *error = "no TES3 LAND record for cell (" + std::to_string(gridX) + "," + std::to_string(gridY) + ")";
        return false;
    }
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM has no source path for lazy LAND read";
        return false;
    }
    if (ref->payloadSize == 0 || ref->payloadSize > 4u * 1024u * 1024u) {
        if (error != nullptr)
            *error = "TES3 LAND payload size is out of range";
        return false;
    }
    std::ifstream file(std::filesystem::u8path(plugin.sourcePath), std::ios::binary);
    if (!file) {
        if (error != nullptr)
            *error = "cannot open ESM '" + plugin.sourcePath + "' for LAND read";
        return false;
    }
    file.seekg(static_cast<std::streamoff>(ref->fileOffset), std::ios::beg);
    if (!file) {
        if (error != nullptr)
            *error = "failed to seek to TES3 LAND payload";
        return false;
    }
    std::vector<uint8_t> payload(ref->payloadSize);
    if (!file.read(reinterpret_cast<char *>(payload.data()), static_cast<std::streamsize>(payload.size()))) {
        if (error != nullptr)
            *error = "failed to read TES3 LAND payload";
        return false;
    }
    std::string parseError;
    if (!ParseLand(payload.data(), payload.size(), out, parseError)) {
        if (error != nullptr)
            *error = parseError;
        return false;
    }
    if (out.gridX != gridX || out.gridY != gridY) {
        if (error != nullptr)
            *error = "TES3 LAND INTV grid does not match its index";
        return false;
    }
    return true;
}

bool EsmReader::ParseTes4Land(const uint8_t *data, size_t size, EsmLandData &out, std::string &error)
{
    constexpr int kGrid = 33;
    constexpr size_t kNumVerts = size_t(kGrid) * size_t(kGrid);
    out = EsmLandData{};
    out.tes4 = true;
    out.gridSize = kGrid;
    error.clear();
    if (data == nullptr || size < 6)
        return Fail(error, "empty or truncated TES4 LAND record");
    size_t pos = 0;
    size_t currentLayer = std::numeric_limits<size_t>::max();
    while (pos + 6 <= size) {
        const uint8_t *header = data + pos;
        uint32_t subSize = LeU16(header + 4);
        pos += 6;
        if (std::memcmp(header, "XXXX", 4) == 0 && subSize == 4) {
            if (pos + 4 > size)
                return Fail(error, "truncated TES4 LAND XXXX subrecord");
            subSize = LeU32(data + pos);
            pos += 4;
            if (pos + 6 > size)
                return Fail(error, "missing subrecord after TES4 LAND XXXX");
            header = data + pos;
            const uint16_t zeroSize = LeU16(header + 4);
            pos += 6;
            if (zeroSize != 0)
                return Fail(error, "TES4 LAND XXXX subrecord must be followed by a zero-size field");
        }
        if (size_t(subSize) > size - pos)
            return Fail(error, "TES4 LAND subrecord extends past record");
        const uint8_t *body = data + pos;
        pos += subSize;
        if (std::memcmp(header, "DATA", 4) == 0) {
            if (subSize < 4)
                return Fail(error, "truncated TES4 LAND DATA subrecord");
            out.flags = LeU32(body);
        } else if (std::memcmp(header, "VNML", 4) == 0) {
            if (subSize < kNumVerts * 3u)
                return Fail(error, "truncated TES4 LAND VNML subrecord");
            out.normals.resize(kNumVerts * 3u);
            std::memcpy(out.normals.data(), body, out.normals.size());
            out.hasNormals = true;
        } else if (std::memcmp(header, "VHGT", 4) == 0) {
            if (subSize < 4u + kNumVerts + 3u)
                return Fail(error, "truncated TES4 LAND VHGT subrecord");
            const float offset = LeF32(body);
            if (!std::isfinite(offset))
                return Fail(error, "TES4 LAND VHGT height offset is not finite");
            out.heightOffset = offset;
            out.heights.resize(kNumVerts);
            float minHeight = std::numeric_limits<float>::max();
            float maxHeight = -std::numeric_limits<float>::max();
            float rowOffset = offset;
            for (int y = 0; y < kGrid; ++y) {
                rowOffset += static_cast<float>(static_cast<int8_t>(body[4 + y * kGrid]));
                float colOffset = rowOffset;
                const float first = colOffset * 8.0f;
                out.heights[size_t(y) * kGrid] = first;
                minHeight = std::min(minHeight, first);
                maxHeight = std::max(maxHeight, first);
                for (int x = 1; x < kGrid; ++x) {
                    colOffset += static_cast<float>(static_cast<int8_t>(body[4 + y * kGrid + x]));
                    const float height = colOffset * 8.0f;
                    out.heights[size_t(y) * kGrid + x] = height;
                    minHeight = std::min(minHeight, height);
                    maxHeight = std::max(maxHeight, height);
                }
            }
            out.hasHeights = true;
            out.minHeight = minHeight;
            out.maxHeight = maxHeight;
        } else if (std::memcmp(header, "VNML", 4) == 0) {
            if (subSize < kNumVerts * 3u)
                return Fail(error, "truncated TES4 LAND VNML subrecord");
            out.normals.resize(kNumVerts * 3u);
            std::memcpy(out.normals.data(), body, out.normals.size());
            out.hasNormals = true;
        } else if (std::memcmp(header, "VCLR", 4) == 0) {
            if (subSize < kNumVerts * 3u)
                return Fail(error, "truncated TES4 LAND VCLR subrecord");
            out.colors.resize(kNumVerts * 3u);
            std::memcpy(out.colors.data(), body, out.colors.size());
            out.hasColors = true;
        } else if (std::memcmp(header, "BTXT", 4) == 0 || std::memcmp(header, "ATXT", 4) == 0) {
            if (subSize < 8)
                return Fail(error, "truncated TES4 LAND texture layer subrecord");
            EsmLandLayer layer;
            layer.textureFormId = LeU32(body);
            layer.quadrant = body[4];
            layer.base = std::memcmp(header, "BTXT", 4) == 0;
            layer.layer = layer.base ? 0 : LeU16(body + 6);
            out.layers.push_back(std::move(layer));
            currentLayer = out.layers.size() - 1;
            out.hasLayers = true;
        } else if (std::memcmp(header, "VTXT", 4) == 0) {
            if (subSize % 8u != 0)
                return Fail(error, "invalid TES4 LAND VTXT subrecord size");
            if (currentLayer != std::numeric_limits<size_t>::max()) {
                EsmLandLayer &layer = out.layers[currentLayer];
                const size_t count = subSize / 8u;
                layer.positions.reserve(layer.positions.size() + count);
                layer.opacities.reserve(layer.opacities.size() + count);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t *entry = body + i * 8u;
                    const uint16_t position = LeU16(entry);
                    const float opacity = LeF32(entry + 4);
                    if (position > 288u)
                        return Fail(error, "TES4 LAND VTXT vertex position out of range");
                    if (!std::isfinite(opacity))
                        return Fail(error, "TES4 LAND VTXT opacity is not finite");
                    layer.positions.push_back(position);
                    layer.opacities.push_back(opacity);
                }
            }
        }
        // Unknown subrecords are skipped.
    }
    if (pos != size)
        return Fail(error, "trailing bytes in TES4 LAND record");
    if (!out.hasHeights)
        return Fail(error, "TES4 LAND record is missing VHGT");
    return true;
}

bool EsmReader::LoadLand(const EsmPlugin &plugin, uint32_t worldspaceFormId, int32_t gridX, int32_t gridY,
                         EsmLandData &out, std::string *error)
{
    if (!EsmPlugin::IsTes4Family(plugin.format))
        return LoadLand(plugin, gridX, gridY, out, error);
    out = EsmLandData{};
    if (error != nullptr)
        error->clear();
    if (const EsmLandData *inlineLand = plugin.FindInlineLand(worldspaceFormId, gridX, gridY)) {
        out = *inlineLand;
        return true;
    }
    const EsmLandRef *ref = plugin.FindLandRef(worldspaceFormId, gridX, gridY);
    if (ref == nullptr) {
        if (error != nullptr)
            *error = "no TES4/TES5 LAND record for cell (" + std::to_string(worldspaceFormId) + "," +
                     std::to_string(gridX) + "," + std::to_string(gridY) + ")";
        return false;
    }
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM has no source path for lazy LAND read";
        return false;
    }
    if (ref->payloadSize == 0 || ref->payloadSize > 4u * 1024u * 1024u) {
        if (error != nullptr)
            *error = "TES4/TES5 LAND payload size is out of range";
        return false;
    }
    std::ifstream file(std::filesystem::u8path(plugin.sourcePath), std::ios::binary);
    if (!file) {
        if (error != nullptr)
            *error = "cannot open ESM '" + plugin.sourcePath + "' for LAND read";
        return false;
    }
    file.seekg(static_cast<std::streamoff>(ref->fileOffset), std::ios::beg);
    if (!file) {
        if (error != nullptr)
            *error = "failed to seek to TES4/TES5 LAND payload";
        return false;
    }
    std::vector<uint8_t> payload(ref->payloadSize);
    if (!file.read(reinterpret_cast<char *>(payload.data()), static_cast<std::streamsize>(payload.size()))) {
        if (error != nullptr)
            *error = "failed to read TES4/TES5 LAND payload";
        return false;
    }
    std::vector<uint8_t> inflated;
    const uint8_t *recordData = payload.data();
    size_t recordSize = payload.size();
    if ((ref->flags & kRecordFlagCompressed) != 0) {
        std::string inflateError;
        if (!InflatePayload(payload.data(), payload.size(), inflated, inflateError)) {
            if (error != nullptr)
                *error = "TES4/TES5 LAND: " + inflateError;
            return false;
        }
        recordData = inflated.data();
        recordSize = inflated.size();
    }
    std::string parseError;
    if (!ParseTes4Land(recordData, recordSize, out, parseError)) {
        if (error != nullptr)
            *error = parseError;
        return false;
    }
    out.gridX = ref->gridX;
    out.gridY = ref->gridY;
    out.worldspaceFormId = ref->worldspaceFormId;
    return true;
}

bool EsmReader::ParseVmadSubrecord(const uint8_t *data, size_t size, const std::string &recordType, EsmVmAd &out)
{
    return ParseVmad(data, size, recordType, out);
}

bool EsmReader::ParseNvnm(const uint8_t *data, size_t size, EsmPlugin::Format format, EsmNavMeshData &out,
                          std::string &error)
{
    out = EsmNavMeshData{};
    if (data == nullptr || size < 24)
        return Fail(error, "NVNM payload is too small");
    const uint32_t version = LeU32(data);
    const uint32_t magic = LeU32(data + 4);
    if (magic != 0xA5E9A03Cu)
        return Fail(error, "unsupported NVNM magic");
    size_t vertStride = 0;
    size_t triStride = 0;
    float unitScale = 0.01f;
    if (version == 17u) {
        vertStride = 16u;
        triStride = 21u;
        unitScale = 1.0f;
    } else if (version == 12u || version == 15u) {
        // Verified against retail Skyrim.esm (ver=12) and Fallout4.esm (ver=15).
        vertStride = 12u;
        triStride = 16u;
        unitScale = (format == EsmPlugin::Starfield) ? 1.0f : 0.01f;
    } else {
        return Fail(error, "unsupported NVNM version " + std::to_string(version));
    }
    out.worldspaceFormId = LeU32(data + 8);
    out.cellFormId = LeU32(data + 12);
    const uint32_t numVerts = LeU32(data + 16);
    if (numVerts > 500000u)
        return Fail(error, "NVNM vertex count out of range");
    const size_t vertsEnd = 20u + static_cast<size_t>(numVerts) * vertStride;
    if (vertsEnd + 4u > size)
        return Fail(error, "NVNM vertex array extends past payload");
    out.vertices.reserve(numVerts);
    for (uint32_t i = 0; i < numVerts; ++i) {
        const uint8_t *vp = data + 20u + static_cast<size_t>(i) * vertStride;
        const float gx = LeF32(vp);
        const float gy = LeF32(vp + 4);
        const float gz = LeF32(vp + 8);
        if (!std::isfinite(gx) || !std::isfinite(gy) || !std::isfinite(gz))
            return Fail(error, "NVNM contains non-finite vertex");
        // Z-up game units -> engine Y-up metres: (x, z, -y) * unitScale.
        out.vertices.push_back({gx * unitScale, gz * unitScale, -gy * unitScale});
    }
    const uint32_t numTris = LeU32(data + vertsEnd);
    if (numTris > 1000000u)
        return Fail(error, "NVNM triangle count out of range");
    const size_t trisStart = vertsEnd + 4u;
    const size_t trisEnd = trisStart + static_cast<size_t>(numTris) * triStride;
    if (trisEnd > size)
        return Fail(error, "NVNM triangle array extends past payload");
    out.indices.reserve(static_cast<size_t>(numTris) * 3u);
    for (uint32_t t = 0; t < numTris; ++t) {
        const uint8_t *tp = data + trisStart + static_cast<size_t>(t) * triStride;
        const uint16_t v0 = LeU16(tp);
        const uint16_t v1 = LeU16(tp + 2);
        const uint16_t v2 = LeU16(tp + 4);
        if (v0 >= numVerts || v1 >= numVerts || v2 >= numVerts)
            return Fail(error, "NVNM triangle vertex index out of range");
        out.indices.push_back(v0);
        out.indices.push_back(v1);
        out.indices.push_back(v2);
    }
    return true;
}

bool EsmReader::ParseStarfieldNvnm(const uint8_t *data, size_t size, EsmNavMeshData &out, std::string &error)
{
    if (data != nullptr && size >= 4 && LeU32(data) != 17u)
        return Fail(error, "unsupported NVNM version/magic");
    return ParseNvnm(data, size, EsmPlugin::Starfield, out, error);
}

bool EsmReader::ParseFo3Navm(const uint8_t *data, size_t size, EsmNavMeshData &out, std::string &error)
{
    // Verified against retail Fallout3.esm (NVER=11): NVVX = 12B/vert, NVTR = 16B/tri.
    out = EsmNavMeshData{};
    if (data == nullptr || size < 6)
        return Fail(error, "FO3 NAVM payload is too small");
    const uint8_t *nvvx = nullptr;
    size_t nvvxSize = 0;
    const uint8_t *nvtr = nullptr;
    size_t nvtrSize = 0;
    size_t sp = 0;
    uint32_t nextLong = 0;
    bool hasLong = false;
    while (sp + 6 <= size) {
        const char *tag = reinterpret_cast<const char *>(data + sp);
        uint32_t sz = LeU16(data + sp + 4);
        sp += 6;
        if (std::memcmp(tag, "XXXX", 4) == 0 && sz == 4 && sp + 4 <= size) {
            nextLong = LeU32(data + sp);
            hasLong = true;
            sp += 4;
            continue;
        }
        if (hasLong) {
            sz = nextLong;
            hasLong = false;
        }
        if (sp + sz > size)
            return Fail(error, "FO3 NAVM subrecord extends past record");
        if (std::memcmp(tag, "DATA", 4) == 0 && sz >= 4) {
            out.cellFormId = LeU32(data + sp);
        } else if (std::memcmp(tag, "NVVX", 4) == 0) {
            nvvx = data + sp;
            nvvxSize = sz;
        } else if (std::memcmp(tag, "NVTR", 4) == 0) {
            nvtr = data + sp;
            nvtrSize = sz;
        }
        sp += sz;
    }
    if (nvvx == nullptr || nvtr == nullptr || (nvvxSize % 12u) != 0 || (nvtrSize % 16u) != 0)
        return Fail(error, "FO3 NAVM missing or misaligned NVVX/NVTR subrecords");
    const size_t numVerts = nvvxSize / 12u;
    const size_t numTris = nvtrSize / 16u;
    out.vertices.reserve(numVerts);
    for (size_t i = 0; i < numVerts; ++i) {
        const uint8_t *vp = nvvx + i * 12u;
        const float gx = LeF32(vp);
        const float gy = LeF32(vp + 4);
        const float gz = LeF32(vp + 8);
        if (!std::isfinite(gx) || !std::isfinite(gy) || !std::isfinite(gz))
            return Fail(error, "FO3 NAVM contains non-finite vertex");
        out.vertices.push_back({gx * 0.01f, gz * 0.01f, -gy * 0.01f});
    }
    out.indices.reserve(numTris * 3u);
    for (size_t t = 0; t < numTris; ++t) {
        const uint8_t *tp = nvtr + t * 16u;
        const uint16_t v0 = LeU16(tp);
        const uint16_t v1 = LeU16(tp + 2);
        const uint16_t v2 = LeU16(tp + 4);
        if (v0 >= numVerts || v1 >= numVerts || v2 >= numVerts)
            return Fail(error, "FO3 NAVM triangle vertex index out of range");
        out.indices.push_back(v0);
        out.indices.push_back(v1);
        out.indices.push_back(v2);
    }
    return true;
}

bool EsmReader::LoadScene(const EsmPlugin &plugin, uint32_t formId, EsmScene &out, std::string *error)
{
    out = EsmScene{};
    if (error != nullptr)
        error->clear();
    if (const EsmScene *eager = plugin.FindSceneByFormId(formId); eager != nullptr) {
        out = *eager;
        return true;
    }
    const auto it = plugin.sceneRefFormIndex.find(formId);
    if (it == plugin.sceneRefFormIndex.end() || it->second >= plugin.sceneRefs.size()) {
        if (error != nullptr)
            *error = "SCEN formId not found";
        return false;
    }
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM plugin has no sourcePath for lazy SCEN read";
        return false;
    }
    const EsmSceneRef &ref = plugin.sceneRefs[it->second];
    if (ref.payloadSize == 0 || ref.payloadSize > 16u * 1024u * 1024u) {
        if (error != nullptr)
            *error = "SCEN payload size out of range";
        return false;
    }
    std::ifstream file(plugin.sourcePath, std::ios::binary);
    if (!file) {
        if (error != nullptr)
            *error = "failed to open plugin for lazy SCEN read";
        return false;
    }
    file.seekg(static_cast<std::streamoff>(ref.fileOffset));
    std::vector<uint8_t> payload(ref.payloadSize);
    if (!file.read(reinterpret_cast<char *>(payload.data()), static_cast<std::streamsize>(payload.size()))) {
        if (error != nullptr)
            *error = "failed to read lazy SCEN payload";
        return false;
    }
    EsmPlugin scratch;
    scratch.format = plugin.format;
    Parser parser{nullptr, 0, scratch, false};
    std::string parseError;
    if (!parser.ParseRecord(payload.data(), payload.size(), "SCEN", ref.flags, ref.formId, Tes4Context{},
                            parseError)) {
        if (error != nullptr)
            *error = parseError;
        return false;
    }
    if (scratch.scenes.empty()) {
        if (error != nullptr)
            *error = "lazy SCEN parse produced no scene";
        return false;
    }
    out = std::move(scratch.scenes.front());
    return true;
}

bool EsmReader::LoadCellNavMeshes(const EsmPlugin &plugin, uint32_t cellFormId, std::vector<EsmNavMeshData> &out,
                                  std::string *error)
{
    out.clear();
    if (error != nullptr)
        error->clear();
    if (cellFormId == 0)
        return true;
    const auto it = plugin.navMeshCellIndex.find(cellFormId);
    if (it == plugin.navMeshCellIndex.end() || it->second.empty())
        return true;
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM plugin has no sourcePath for lazy NAVM read";
        return false;
    }
    out.reserve(it->second.size());
    std::string openedPath;
    std::ifstream file;
    for (size_t idx : it->second) {
        if (idx >= plugin.navMeshes.size())
            continue;
        const EsmNavMeshRef &ref = plugin.navMeshes[idx];
        const std::string &srcPath = !ref.sourcePath.empty() ? ref.sourcePath : plugin.sourcePath;
        if (srcPath.empty())
            continue;
        if (srcPath != openedPath) {
            file.close();
            file.open(std::filesystem::u8path(srcPath), std::ios::binary);
            openedPath = srcPath;
        }
        if (!file)
            continue;
        if (ref.payloadSize == 0 || ref.payloadSize > 64u * 1024u * 1024u)
            continue;
        file.clear();
        file.seekg(static_cast<std::streamoff>(ref.fileOffset));
        if (!file)
            continue;
        std::vector<uint8_t> payload(ref.payloadSize);
        if (!file.read(reinterpret_cast<char *>(payload.data()), static_cast<std::streamsize>(payload.size())))
            continue;
        std::vector<uint8_t> inflated;
        const uint8_t *recordData = payload.data();
        size_t recordSize = payload.size();
        if ((ref.flags & kRecordFlagCompressed) != 0) {
            std::string inflateError;
            if (!InflatePayload(payload.data(), payload.size(), inflated, inflateError))
                continue;
            recordData = inflated.data();
            recordSize = inflated.size();
        }
        if (plugin.format == EsmPlugin::Fallout3) {
            EsmNavMeshData nm;
            std::string parseError;
            if (ParseFo3Navm(recordData, recordSize, nm, parseError) && !nm.indices.empty()) {
                nm.formId = ref.formId;
                out.push_back(std::move(nm));
            }
            continue;
        }
        size_t sp = 0;
        uint32_t nextLongSize = 0;
        bool hasLongSize = false;
        while (sp + 6 <= recordSize) {
            const char *tag = reinterpret_cast<const char *>(recordData + sp);
            uint32_t sz = LeU16(recordData + sp + 4);
            sp += 6;
            if (std::memcmp(tag, "XXXX", 4) == 0 && sz == 4 && sp + 4 <= recordSize) {
                nextLongSize = LeU32(recordData + sp);
                hasLongSize = true;
                sp += 4;
                continue;
            }
            if (hasLongSize) {
                sz = nextLongSize;
                hasLongSize = false;
            }
            if (sp + sz > recordSize)
                break;
            if (std::memcmp(tag, "NVNM", 4) == 0) {
                EsmNavMeshData nm;
                std::string parseError;
                if (ParseNvnm(recordData + sp, sz, plugin.format, nm, parseError) && !nm.indices.empty()) {
                    nm.formId = ref.formId;
                    out.push_back(std::move(nm));
                }
                break;
            }
            sp += sz;
        }
    }
    return true;
}

bool EsmReader::ParseDialogueInfo(const uint8_t *data, size_t size, EsmDialogueInfo &out, std::string &error)
{
    out = EsmDialogueInfo{};
    if (data == nullptr || size < 8)
        return Fail(error, "empty or truncated TES3 INFO record");
    size_t pos = 0;
    bool sawData = false;
    bool pendingCondition = false;
    while (pos + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(data + pos);
        const uint32_t subSize = LeU32(data + pos + 4);
        pos += 8;
        if (size_t(subSize) > size - pos)
            return Fail(error, "TES3 INFO subrecord extends past record");
        const uint8_t *body = data + pos;
        pos += subSize;
        if (std::memcmp(tag, "INAM", 4) == 0) {
            out.id = ZString(body, subSize);
        } else if (std::memcmp(tag, "PNAM", 4) == 0) {
            out.prev = ZString(body, subSize);
        } else if (std::memcmp(tag, "NNAM", 4) == 0) {
            out.next = ZString(body, subSize);
        } else if (std::memcmp(tag, "ONAM", 4) == 0) {
            out.actorEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "RNAM", 4) == 0) {
            out.raceEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "CNAM", 4) == 0) {
            out.classEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "FNAM", 4) == 0) {
            out.factionEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "ANAM", 4) == 0) {
            out.cellEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "DNAM", 4) == 0) {
            out.pcFactionEditorId = ZString(body, subSize);
        } else if (std::memcmp(tag, "SNAM", 4) == 0) {
            out.sound = ZString(body, subSize);
        } else if (std::memcmp(tag, "NAME", 4) == 0) {
            out.responseText = ZString(body, subSize);
        } else if (std::memcmp(tag, "BNAM", 4) == 0) {
            out.resultScript = ZString(body, subSize);
        } else if (std::memcmp(tag, "DATA", 4) == 0) {
            if (subSize < 12)
                return Fail(error, "truncated TES3 INFO DATA subrecord");
            out.type = static_cast<int32_t>(LeU32(body));
            out.disposition = static_cast<int32_t>(LeU32(body + 4));
            out.rank = static_cast<int8_t>(body[8]);
            out.gender = static_cast<int8_t>(body[9]);
            out.pcRank = static_cast<int8_t>(body[10]);
            sawData = true;
        } else if (std::memcmp(tag, "SCVR", 4) == 0) {
            if (subSize < 1)
                return Fail(error, "empty TES3 INFO SCVR subrecord");
            if (pendingCondition)
                return Fail(error, "TES3 INFO SCVR condition has no INTV/FLTV value");
            EsmDialogueCondition cond;
            // Short/malformed rules are dropped as invalid (ignored) by the original engine.
            ParseDialogueConditionRule(ZString(body, subSize), cond);
            out.conditions.push_back(std::move(cond));
            pendingCondition = true;
        } else if (std::memcmp(tag, "INTV", 4) == 0 || std::memcmp(tag, "FLTV", 4) == 0) {
            if (subSize < 4)
                return Fail(error, "truncated TES3 INFO INTV/FLTV subrecord");
            if (!pendingCondition)
                return Fail(error, "TES3 INFO INTV/FLTV subrecord without SCVR");
            EsmDialogueCondition &cond = out.conditions.back();
            if (tag[0] == 'I') {
                cond.isFloat = false;
                cond.intValue = static_cast<int32_t>(LeU32(body));
            } else {
                cond.isFloat = true;
                cond.floatValue = LeF32(body);
                cond.intValue = static_cast<int32_t>(cond.floatValue);
            }
            pendingCondition = false;
        } else if (std::memcmp(tag, "QSTN", 4) == 0) {
            out.questStatus = 1;
        } else if (std::memcmp(tag, "QSTF", 4) == 0) {
            out.questStatus = 2;
        } else if (std::memcmp(tag, "QSTR", 4) == 0) {
            out.questStatus = 3;
        } else if (std::memcmp(tag, "DELE", 4) == 0) {
            out.deleted = true;
        }
    }
    if (pos != size)
        return Fail(error, "trailing bytes in TES3 INFO record");
    if (pendingCondition)
        return Fail(error, "TES3 INFO SCVR condition is missing its INTV/FLTV value");
    if (!sawData)
        return Fail(error, "TES3 INFO record is missing DATA");
    return true;
}

bool EsmReader::LoadDialogueInfos(const EsmPlugin &plugin, const EsmDialogue &dialogue,
                                  std::vector<EsmDialogueInfo> &out, std::string *error)
{
    out.clear();
    if (error != nullptr)
        error->clear();
    if (dialogue.infoRefs.empty()) {
        out = dialogue.infos;
        OrderDialogueInfos(out);
        return true;
    }
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM has no source path for lazy INFO read";
        return false;
    }
    std::ifstream file(std::filesystem::u8path(plugin.sourcePath), std::ios::binary);
    if (!file) {
        if (error != nullptr)
            *error = "cannot open ESM '" + plugin.sourcePath + "' for INFO read";
        return false;
    }
    out.reserve(dialogue.infoRefs.size());
    for (const EsmDialogueInfoRef &ref : dialogue.infoRefs) {
        if (ref.payloadSize < 8 || ref.payloadSize > 4u * 1024u * 1024u) {
            if (error != nullptr)
                *error = "TES3 INFO payload size is out of range";
            return false;
        }
        std::vector<uint8_t> payload(ref.payloadSize);
        file.seekg(static_cast<std::streamoff>(ref.fileOffset), std::ios::beg);
        if (!file || !file.read(reinterpret_cast<char *>(payload.data()),
                                static_cast<std::streamsize>(payload.size()))) {
            if (error != nullptr)
                *error = "failed to read TES3 INFO payload";
            return false;
        }
        EsmDialogueInfo info;
        std::string parseError;
        if (!ParseDialogueInfo(payload.data(), payload.size(), info, parseError)) {
            if (error != nullptr)
                *error = parseError;
            return false;
        }
        out.push_back(std::move(info));
    }
    OrderDialogueInfos(out);
    return true;
}

bool EsmReader::LoadAllDialogueInfos(const EsmPlugin &plugin, std::vector<std::vector<EsmDialogueInfo>> &out,
                                     std::string *error)
{
    out.clear();
    if (error != nullptr)
        error->clear();
    out.resize(plugin.dialogues.size());
    bool anyLazy = false;
    for (const EsmDialogue &dialogue : plugin.dialogues) {
        if (!dialogue.infoRefs.empty()) {
            anyLazy = true;
            break;
        }
    }
    if (!anyLazy) {
        for (size_t i = 0; i < plugin.dialogues.size(); ++i) {
            out[i] = plugin.dialogues[i].infos;
            OrderDialogueInfos(out[i]);
        }
        return true;
    }
    if (plugin.sourcePath.empty()) {
        if (error != nullptr)
            *error = "ESM has no source path for lazy INFO read";
        return false;
    }
    std::ifstream file(std::filesystem::u8path(plugin.sourcePath), std::ios::binary);
    if (!file) {
        if (error != nullptr)
            *error = "cannot open ESM '" + plugin.sourcePath + "' for INFO read";
        return false;
    }
    for (size_t i = 0; i < plugin.dialogues.size(); ++i) {
        const EsmDialogue &dialogue = plugin.dialogues[i];
        if (dialogue.infoRefs.empty()) {
            out[i] = dialogue.infos;
            OrderDialogueInfos(out[i]);
            continue;
        }
        std::vector<EsmDialogueInfo> &infos = out[i];
        infos.reserve(dialogue.infoRefs.size());
        for (const EsmDialogueInfoRef &ref : dialogue.infoRefs) {
            if (ref.payloadSize < 8 || ref.payloadSize > 4u * 1024u * 1024u) {
                if (error != nullptr)
                    *error = "TES3 INFO payload size is out of range";
                return false;
            }
            std::vector<uint8_t> payload(ref.payloadSize);
            file.seekg(static_cast<std::streamoff>(ref.fileOffset), std::ios::beg);
            if (!file || !file.read(reinterpret_cast<char *>(payload.data()),
                                    static_cast<std::streamsize>(payload.size()))) {
                if (error != nullptr)
                    *error = "failed to read TES3 INFO payload";
                return false;
            }
            EsmDialogueInfo info;
            std::string parseError;
            if (!ParseDialogueInfo(payload.data(), payload.size(), info, parseError)) {
                if (error != nullptr)
                    *error = parseError;
                return false;
            }
            infos.push_back(std::move(info));
        }
        OrderDialogueInfos(infos);
    }
    return true;
}

bool EsmReader::Parse(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error)
{
    out = EsmPlugin{};
    error.clear();
    if (data == nullptr || size < 16)
        return Fail(error, "empty or truncated ESM file");
    if (std::memcmp(data, "TES3", 4) == 0)
        return ParseTes3(data, size, out, error, false);
    if (size < kTes4OblivionRecordHeaderSize)
        return Fail(error, "empty or truncated ESM file");
    if (std::memcmp(data, "TES4", 4) != 0)
        return Fail(error, "not a TES4 plugin (missing TES4 header)");
    const uint32_t payloadSize = LeU32(data + 4);
    size_t recordHeaderSize = kTes4RecordHeaderSize;
    uint16_t formVersion = 0;
    float hedrVersion = 0.0f;
    if (!DetectTes4HeaderLayout(data, size, recordHeaderSize, formVersion, hedrVersion))
        return Fail(error, "truncated TES4 header");
    if (recordHeaderSize + size_t(payloadSize) > size)
        return Fail(error, "truncated TES4 header");
    out.format = ClassifyTes4Format(recordHeaderSize, formVersion, hedrVersion);
    out.hedrVersion = hedrVersion;
    out.formVersion = formVersion;
    out.hasFormVersionField = recordHeaderSize == kTes4RecordHeaderSize;
    out.recordHeaderSize = static_cast<uint8_t>(recordHeaderSize);

    Parser parser{data, size, out, (LeU32(data + 8) & 0x80u) != 0};
    parser.recordHeaderSize = recordHeaderSize;
    parser.header20 = recordHeaderSize == kTes4OblivionRecordHeaderSize;
    if (!parser.WalkRange(recordHeaderSize + payloadSize, size, Tes4Context{}, 0, error))
        return false;
    if (out.cells.empty())
        return Fail(error, "ESM contains no CELL records");
    FinalizeTes4LandTexturePaths(out);
    FinalizeTes4ReferenceIndex(out);
    return true;
}

bool EsmReader::ReadMasterNames(const std::string &path, std::vector<std::string> &out, std::string &error)
{
    return ReadMasterNamesFromFile(path, out, error);
}

bool EsmReader::ParseStringsBuffer(const uint8_t *data, size_t size, bool lengthPrefixed,
                                   std::unordered_map<uint32_t, std::string> &out, std::string &error)
{
    out.clear();
    if (data == nullptr || size < 8)
        return Fail(error, "truncated strings table header");
    const uint32_t count = LeU32(data);
    const uint32_t dataSize = LeU32(data + 4);
    (void)dataSize;
    if (count > 5'000'000u)
        return Fail(error, "strings table entry count out of range");
    const size_t dirBytes = static_cast<size_t>(count) * 8u;
    if (8u + dirBytes > size)
        return Fail(error, "truncated strings table directory");
    const uint8_t *dataBlock = data + 8u + dirBytes;
    const size_t dataLen = size - (8u + dirBytes);
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t id = LeU32(data + 8u + static_cast<size_t>(i) * 8u);
        const uint32_t offset = LeU32(data + 8u + static_cast<size_t>(i) * 8u + 4u);
        if (offset >= dataLen)
            continue;
        std::string text;
        if (!lengthPrefixed) {
            size_t end = offset;
            while (end < dataLen && dataBlock[end] != 0)
                ++end;
            text.assign(reinterpret_cast<const char *>(dataBlock + offset), end - offset);
        } else {
            if (static_cast<size_t>(offset) + 4u > dataLen)
                continue;
            const uint32_t len = LeU32(dataBlock + offset);
            const size_t avail = dataLen - (static_cast<size_t>(offset) + 4u);
            size_t strLen = std::min<size_t>(len, avail);
            if (strLen > 0 && dataBlock[offset + 4u + strLen - 1u] == 0)
                --strLen;
            text.assign(reinterpret_cast<const char *>(dataBlock + offset + 4u), strLen);
        }
        out[id] = std::move(text);
    }
    return true;
}

bool EsmReader::LoadStringsForPlugin(const std::string &pluginPath, const std::string &language,
                                     EsmStringsTable &out)
{
    out = EsmStringsTable{};
    const std::filesystem::path esmPath = std::filesystem::u8path(pluginPath);
    const std::filesystem::path stringsDir = esmPath.parent_path() / "Strings";
    const std::string stem = esmPath.stem().u8string();
    std::error_code ec;
    if (!std::filesystem::is_directory(stringsDir, ec))
        return false;

    const std::vector<std::string> langs = {language.empty() ? std::string("en") : language, "en", "english"};
    struct TableDesc {
        const char *ext;
        bool lengthPrefixed;
        std::unordered_map<uint32_t, std::string> *dest;
    };
    const TableDesc tables[3] = {
        {".strings", false, &out.strings},
        {".dlstrings", true, &out.dlStrings},
        {".ilstrings", true, &out.ilStrings},
    };
    bool loadedAny = false;
    for (const TableDesc &desc : tables) {
        for (const std::string &lang : langs) {
            const std::string filename = stem + "_" + lang + desc.ext;
            const std::string found = FindFileInDirectory(stringsDir.generic_u8string(), filename);
            if (found.empty())
                continue;
            std::ifstream f(std::filesystem::u8path(found), std::ios::binary);
            if (!f)
                continue;
            f.seekg(0, std::ios::end);
            const std::streamoff sz = f.tellg();
            if (sz < 8)
                continue;
            std::vector<uint8_t> buf(static_cast<size_t>(sz));
            f.seekg(0, std::ios::beg);
            if (!f.read(reinterpret_cast<char *>(buf.data()), sz))
                continue;
            std::string err;
            if (ParseStringsBuffer(buf.data(), buf.size(), desc.lengthPrefixed, *desc.dest, err)) {
                loadedAny = true;
                break;
            }
        }
    }
    return loadedAny;
}

bool EsmReader::ApplyOverlay(EsmPlugin &base, const EsmPlugin &patch, std::string &error)
{
    error.clear();
    return ApplyOverlayImpl(base, patch, error);
}

bool EsmReader::LoadWithOverlay(const std::string &path, const std::vector<std::string> &explicitMasterPaths,
                                const std::string &searchDir, EsmPlugin &out, std::string &error,
                                const std::string &stringsLanguage)
{
    out = EsmPlugin{};
    error.clear();
    std::vector<std::string> masterNames;
    if (!ReadMasterNamesFromFile(path, masterNames, error))
        return false;
    std::string pluginDir = std::filesystem::u8path(path).parent_path().lexically_normal().generic_u8string();
    std::vector<std::string> resolvedMasters;
    std::vector<bool> explicitUsed(explicitMasterPaths.size(), false);
    auto baseNameLower = [](const std::string &p) { return LowerAscii(MasterBaseName(p)); };
    for (const std::string &rawMaster : masterNames) {
        const std::string name = MasterBaseName(rawMaster);
        if (name.empty())
            continue;
        const std::string lowerName = LowerAscii(name);
        std::string found;
        for (size_t i = 0; i < explicitMasterPaths.size(); ++i) {
            if (!explicitMasterPaths[i].empty() && baseNameLower(explicitMasterPaths[i]) == lowerName) {
                found = explicitMasterPaths[i];
                explicitUsed[i] = true;
                break;
            }
        }
        if (found.empty())
            found = FindFileInDirectory(searchDir, name);
        if (found.empty())
            found = FindFileInDirectory(pluginDir, name);
        if (found.empty()) {
            for (size_t i = 0; i < explicitMasterPaths.size(); ++i) {
                if (!explicitUsed[i] && !explicitMasterPaths[i].empty()) {
                    found = explicitMasterPaths[i];
                    explicitUsed[i] = true;
                    break;
                }
            }
        }
        if (found.empty()) {
            error = "master '" + name + "' required by '" + path + "' was not found";
            return false;
        }
        resolvedMasters.push_back(found);
    }
    if (masterNames.empty()) {
        for (const std::string &masterPath : explicitMasterPaths) {
            if (!masterPath.empty())
                resolvedMasters.push_back(masterPath);
        }
    }
    if (resolvedMasters.empty())
        return LoadPluginFile(path, out, error, true, stringsLanguage);

    std::vector<std::string> overlayChain;
    overlayChain.reserve(resolvedMasters.size());
    for (size_t i = 1; i < resolvedMasters.size(); ++i)
        overlayChain.push_back(resolvedMasters[i]);
    overlayChain.push_back(path);

    if (!LoadWithOverlays(resolvedMasters.front(), overlayChain, out, &error))
        return false;
    out.masterNames = masterNames;
    return true;
}

struct OverlayLoadSlot {
    bool isLight = false;
    uint32_t index = 0;
    bool valid = false;
    bool isMedium = false;
};

bool IsLightPluginPath(const std::string &path)
{
    // Header light flag (0x200) with .esl extension fallback when no flag is present.
    if ((ReadTes4HeaderFlags(path) & 0x200u) != 0u)
        return true;
    const std::string ext = std::filesystem::u8path(path).extension().u8string();
    return LowerAscii(ext) == ".esl";
}

uint32_t RemapFormId(uint32_t id, const std::vector<OverlayLoadSlot> &masterSlots,
                     OverlayLoadSlot selfSlot, bool hasMasters)
{
    if (id == 0u || !hasMasters)
        return id;
    const uint32_t high = (id >> 24) & 0xFFu;
    OverlayLoadSlot target{};
    if (high < masterSlots.size()) {
        target = masterSlots[high];
        if (!target.valid)
            return id;
    } else {
        target = selfSlot;
    }
    if (target.isLight)
        return 0xFE000000u | ((target.index & 0x0FFFu) << 12) | (id & 0x00000FFFu);
    if (target.isMedium)
        return 0xFD000000u | ((target.index & 0x00FFu) << 16) | (id & 0x0000FFFFu);
    return ((target.index & 0xFFu) << 24) | (id & 0x00FFFFFFu);
}

void RemapVmadFormIds(EsmVmAd &vmad, const std::vector<OverlayLoadSlot> &masterSlots,
                      OverlayLoadSlot selfSlot, bool hasMasters)
{
    if (!vmad.present)
        return;
    for (EsmVmAdScript &script : vmad.scripts) {
        for (EsmVmAdProperty &prop : script.properties) {
            if (prop.objectFormId != 0u)
                prop.objectFormId = RemapFormId(prop.objectFormId, masterSlots, selfSlot, hasMasters);
        }
    }
}

void RemapTes4PluginFormIds(EsmPlugin &plugin, const std::vector<OverlayLoadSlot> &masterSlots,
                            OverlayLoadSlot selfSlot, bool hasMasters)
{
    if (!hasMasters)
        return;
    auto map = [&](uint32_t &id) { id = RemapFormId(id, masterSlots, selfSlot, hasMasters); };
    for (EsmObject &obj : plugin.objects) {
        map(obj.formId);
        map(obj.skyrimRace.skinArmorFormId);
        for (uint32_t &id : obj.skyrimRace.maleHeadParts)
            map(id);
        for (uint32_t &id : obj.skyrimRace.femaleHeadParts)
            map(id);
        map(obj.skyrimNpc.raceFormId);
        map(obj.skyrimNpc.templateFormId);
        map(obj.skyrimNpc.outfitFormId);
        map(obj.skyrimNpc.faceTextureFormId);
        map(obj.skyrimNpc.hairColorFormId);
        for (uint32_t &id : obj.skyrimNpc.headParts)
            map(id);
        for (auto &item : obj.skyrimNpc.items)
            map(item.first);
        for (uint32_t &id : obj.skyrimNpc.packageFormIds)
            map(id);
        for (uint32_t &id : obj.skyrimArmor.armatures)
            map(id);
        map(obj.skyrimArmature.raceFormId);
        for (uint32_t &id : obj.skyrimArmature.raceFormIds)
            map(id);
        map(obj.skyrimArmature.maleBaseTexture);
        map(obj.skyrimArmature.femaleBaseTexture);
        for (EsmSkyrimAltTexture &alt : obj.skyrimArmature.maleAltTextures)
            map(alt.textureSetFormId);
        for (EsmSkyrimAltTexture &alt : obj.skyrimArmature.femaleAltTextures)
            map(alt.textureSetFormId);
        map(obj.skyrimHeadPart.extraFormId);
        map(obj.skyrimPackage.templateFormId);
        for (EsmSkyrimPackageLocation &loc : obj.skyrimPackage.locations)
            map(loc.formId);
        map(obj.skyrimPackage.targetRefFormId);
        for (uint32_t &id : obj.skyrimItems)
            map(id);
        for (EsmLevelItem &item : obj.leveledList.items)
            map(item.formId);
        RemapVmadFormIds(obj.vmad, masterSlots, selfSlot, hasMasters);
    }
    for (EsmWorldspace &ws : plugin.worldspaces)
        map(ws.formId);
    for (EsmCell &cell : plugin.cells) {
        map(cell.formId);
        map(cell.worldspaceFormId);
        map(cell.locationFormId);
        for (EsmRef &ref : cell.refs) {
            map(ref.formId);
            map(ref.baseFormId);
            map(ref.cellFormId);
            map(ref.xtelDoorRef);
            map(ref.enableParentFormId);
            RemapVmadFormIds(ref.vmad, masterSlots, selfSlot, hasMasters);
        }
    }
    plugin.landTextureFormIndex.clear();
    for (size_t i = 0; i < plugin.landTextures.size(); ++i) {
        map(plugin.landTextures[i].formId);
        map(plugin.landTextures[i].textureSetFormId);
        if (plugin.landTextures[i].formId != 0u)
            plugin.landTextureFormIndex[plugin.landTextures[i].formId] = i;
    }
    std::unordered_map<uint32_t, std::string> remappedTxst;
    for (const auto &entry : plugin.textureSetPaths) {
        uint32_t key = entry.first;
        map(key);
        remappedTxst[key] = entry.second;
    }
    plugin.textureSetPaths = std::move(remappedTxst);
    plugin.tes4LandIndex.clear();
    for (size_t i = 0; i < plugin.lands.size(); ++i) {
        map(plugin.lands[i].worldspaceFormId);
        const uint64_t key = Tes4LandKey(plugin.lands[i].worldspaceFormId, plugin.lands[i].gridX,
                                         plugin.lands[i].gridY);
        plugin.tes4LandIndex.emplace(key, i);
    }
    plugin.dialogueFormIndex.clear();
    for (size_t i = 0; i < plugin.dialogues.size(); ++i) {
        EsmDialogue &dial = plugin.dialogues[i];
        map(dial.formId);
        map(dial.firstInfoFormId);
        for (EsmDialogueInfo &info : dial.infos) {
            map(info.formId);
            map(info.speakerFormId);
            RemapVmadFormIds(info.vmad, masterSlots, selfSlot, hasMasters);
        }
        if (dial.formId != 0u)
            plugin.dialogueFormIndex[dial.formId] = i;
    }
    RebuildOverlayIndices(plugin);
}

bool EsmReader::LoadWithOverlays(const std::string &masterPath, const std::vector<std::string> &overlayPaths,
                                 EsmPlugin &out, std::string *error, const std::string &stringsLanguage)
{
    out = EsmPlugin{};
    if (error != nullptr)
        error->clear();
    std::string localError;
    EsmPlugin merged;
    if (!LoadPluginFile(masterPath, merged, localError, true, stringsLanguage)) {
        if (error != nullptr)
            *error = "master '" + masterPath + "': " + localError;
        return false;
    }

    std::unordered_map<std::string, OverlayLoadSlot> loadedSlots;
    EsmOverlaySlotState slotState;
    auto registerSlot = [&](const std::string &pluginPath, OverlayLoadSlot &outSlot) -> bool {
        const uint32_t flags = ReadTes4HeaderFlags(pluginPath);
        const std::string ext = LowerAscii(std::filesystem::u8path(pluginPath).extension().u8string());
        EsmOverlaySlotAssignment assigned;
        if (!AllocateOverlayPluginSlot(slotState, flags, ext == ".esl", assigned, localError))
            return false;
        outSlot = OverlayLoadSlot{assigned.isLight, assigned.index, true, assigned.isMedium};
        loadedSlots[LowerAscii(MasterBaseName(pluginPath))] = outSlot;
        return true;
    };

    OverlayLoadSlot masterSlot{};
    if (!registerSlot(masterPath, masterSlot)) {
        if (error != nullptr)
            *error = localError;
        return false;
    }

    merged.masterNames.clear();
    merged.masterNames.push_back(MasterBaseName(masterPath));

    for (const std::string &overlayPath : overlayPaths) {
        if (overlayPath.empty())
            continue;
        std::vector<std::string> overlayMasters;
        if (!ReadMasterNamesFromFile(overlayPath, overlayMasters, localError)) {
            if (error != nullptr)
                *error = "overlay '" + overlayPath + "': " + localError;
            return false;
        }
        EsmPlugin patch;
        if (!LoadPluginFile(overlayPath, patch, localError, false, stringsLanguage)) {
            if (error != nullptr)
                *error = "overlay '" + overlayPath + "': " + localError;
            return false;
        }
        OverlayLoadSlot selfSlot{};
        if (!registerSlot(overlayPath, selfSlot)) {
            if (error != nullptr)
                *error = localError;
            return false;
        }
        if (EsmPlugin::IsTes4Family(patch.format) && !overlayMasters.empty()) {
            std::vector<OverlayLoadSlot> masterSlots;
            masterSlots.reserve(overlayMasters.size());
            for (const std::string &rawMaster : overlayMasters) {
                const auto it = loadedSlots.find(LowerAscii(MasterBaseName(rawMaster)));
                if (it == loadedSlots.end()) {
                    localError = "missing required master '" + MasterBaseName(rawMaster) + "'";
                    if (error != nullptr) *error = localError;
                    return false;
                }
                masterSlots.push_back(it->second);
            }
            RemapTes4PluginFormIds(patch, masterSlots, selfSlot, true);
        }
        if (!ApplyOverlayImpl(merged, patch, localError)) {
            if (error != nullptr)
                *error = "overlay '" + overlayPath + "': " + localError;
            return false;
        }
        merged.masterNames.push_back(MasterBaseName(overlayPath));
    }

    out = std::move(merged);
    return true;
}

bool EsmReader::IsLightPlugin(const std::string &path)
{
    const uint32_t flags = ReadTes4HeaderFlags(path);
    if ((flags & 0x200u) != 0u) return true;
    std::string ext = std::filesystem::u8path(path).extension().u8string();
    return LowerAscii(ext) == ".esl";
}

bool EsmReader::IsMediumMasterPlugin(const std::string &path)
{
    return (ReadTes4HeaderFlags(path) & 0x400u) != 0u;
}

bool EsmReader::DiscoverLoadOrder(const std::string &dataDir, std::vector<std::string> &outPluginPaths,
                                  std::string *error)
{
    outPluginPaths.clear();
    if (error != nullptr) error->clear();
    auto trim = [](std::string s) {
        size_t a = 0, b = s.size();
        while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
        return s.substr(a, b - a);
    };
    auto readLines = [&](const std::string &file, std::vector<std::string> &out) -> bool {
        std::ifstream f(std::filesystem::u8path(file));
        if (!f) return false;
        std::string line;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            out.push_back(line);
        }
        return true;
    };
    const std::filesystem::path dirPath = std::filesystem::u8path(dataDir);
    std::error_code ec;
    if (!std::filesystem::exists(dirPath, ec) || ec || !std::filesystem::is_directory(dirPath, ec) || ec) {
        if (error != nullptr) *error = "data directory does not exist: " + dataDir;
        return false;
    }
    std::vector<std::filesystem::directory_entry> dirEntries;
    for (std::filesystem::directory_iterator it(dirPath, ec), end; !ec && it != end; it.increment(ec))
        dirEntries.push_back(*it);
    if (ec) {
        if (error != nullptr) *error = "cannot enumerate data directory: " + dataDir;
        return false;
    }

    std::string pluginTxt = FindFileInDirectory(dataDir, "plugins.txt");
    if (pluginTxt.empty()) pluginTxt = FindFileInDirectory(dataDir, "Plugins.txt");
    std::string loadOrderTxt = FindFileInDirectory(dataDir, "loadorder.txt");
    if (loadOrderTxt.empty()) loadOrderTxt = FindFileInDirectory(dataDir, "LoadOrder.txt");

    std::vector<std::string> pluginsLines;
    const bool hasPluginsTxt = !pluginTxt.empty() && readLines(pluginTxt, pluginsLines);
    // Skyrim SE/FO4 plugins.txt prefix enabled entries with '*'; pre-SE plugins.txt lists
    // enabled plugins without '*' (all non-comment lines enabled).
    bool anyStar = false;
    for (const std::string &raw : pluginsLines) {
        if (!raw.empty() && raw[0] == '*') {
            anyStar = true;
            break;
        }
    }
    std::vector<std::string> enabled;
    for (const std::string &raw : pluginsLines) {
        if (raw.empty()) continue;
        if (anyStar) {
            if (raw[0] == '*') {
                const std::string name = trim(raw.substr(1));
                if (!name.empty()) enabled.push_back(name);
            }
        } else {
            const std::string name = trim(raw);
            if (!name.empty()) enabled.push_back(name);
        }
    }
    std::vector<std::string> orderLines;
    const bool hasLoadOrder = !loadOrderTxt.empty() && readLines(loadOrderTxt, orderLines);

    // Implicit masters: .esm files and header-master (0x01) plugins stay enabled even when
    // a plugins.txt omits them (base game masters are not listed there on SE+).
    std::vector<std::string> implicitMasters;
    std::unordered_set<std::string> implicitLower;
    for (const auto &entry : dirEntries) {
        if (!entry.is_regular_file()) continue;
        const std::string ext = LowerAscii(entry.path().extension().u8string());
        if (ext != ".esm" && ext != ".esp" && ext != ".esl") continue;
        const bool isMaster = ext == ".esm" || (ReadTes4HeaderFlags(entry.path().u8string()) & 0x1u) != 0u;
        if (!isMaster) continue;
        const std::string name = entry.path().filename().u8string();
        if (implicitLower.insert(LowerAscii(name)).second)
            implicitMasters.push_back(name);
    }
    std::sort(implicitMasters.begin(), implicitMasters.end(),
              [](const std::string &a, const std::string &b) { return LowerAscii(a) < LowerAscii(b); });
    auto enabledContains = [&](const std::string &name) {
        const std::string lower = LowerAscii(name);
        for (const std::string &e : enabled)
            if (LowerAscii(e) == lower) return true;
        return false;
    };

    // Build the ordered candidate list.
    std::vector<std::string> ordered;
    auto addUnique = [&](const std::string &name) {
        if (name.empty()) return;
        const std::string lower = LowerAscii(name);
        for (const std::string &e : ordered)
            if (LowerAscii(e) == lower) return;
        ordered.push_back(name);
    };
    if (hasLoadOrder) {
        for (const std::string &name : orderLines) {
            if (hasPluginsTxt && !enabledContains(name) &&
                implicitLower.find(LowerAscii(name)) == implicitLower.end())
                continue;
            addUnique(name);
        }
    }
    for (const std::string &name : implicitMasters) addUnique(name);
    for (const std::string &name : enabled) addUnique(name);
    // Creation Club .ccc lists: one plugin filename per line (sorted by filename for deterministic order).
    std::vector<std::filesystem::path> cccFiles;
    for (const auto &entry : dirEntries) {
        if (!entry.is_regular_file()) continue;
        if (LowerAscii(entry.path().extension().u8string()) == ".ccc")
            cccFiles.push_back(entry.path());
    }
    std::sort(cccFiles.begin(), cccFiles.end(), [](const std::filesystem::path &a, const std::filesystem::path &b) {
        return LowerAscii(a.filename().u8string()) < LowerAscii(b.filename().u8string());
    });
    for (const std::filesystem::path &cccPath : cccFiles) {
        std::vector<std::string> ccc;
        if (readLines(cccPath.u8string(), ccc)) {
            for (const std::string &name : ccc) addUnique(name);
        }
    }
    // Fallback: scan data dir for plugins only when no lists were found at all.
    if (ordered.empty() && !hasPluginsTxt && !hasLoadOrder) {
        for (const auto &entry : dirEntries) {
            if (!entry.is_regular_file()) continue;
            const std::string ext = LowerAscii(entry.path().extension().u8string());
            if (ext == ".esm" || ext == ".esp" || ext == ".esl")
                addUnique(entry.path().filename().u8string());
        }
        std::sort(ordered.begin(), ordered.end(), [](const std::string &a, const std::string &b) {
            return LowerAscii(a) < LowerAscii(b);
        });
    }
    // Resolve to paths; skip entries not present in dataDir.
    std::vector<std::string> resolved;
    std::vector<std::string> names;
    for (const std::string &name : ordered) {
        const std::string found = FindFileInDirectory(dataDir, name);
        if (found.empty()) continue;
        resolved.push_back(found);
        names.push_back(name);
    }
    // Explicit masters before dependents (stable insertion), with master-cycle detection.
    std::vector<std::string> sorted;
    std::vector<int> state(resolved.size(), 0); // 0 = new, 1 = visiting, 2 = placed
    std::function<bool(size_t)> place = [&](size_t idx) -> bool {
        if (state[idx] == 2) return true;
        if (state[idx] == 1) {
            if (error != nullptr)
                *error = "master cycle detected involving '" +
                         std::filesystem::u8path(resolved[idx]).filename().u8string() + "'";
            return false;
        }
        state[idx] = 1;
        std::vector<std::string> masters;
        std::string localErr;
        ReadMasterNames(resolved[idx], masters, localErr);
        for (const std::string &m : masters) {
            const std::string ml = LowerAscii(m);
            for (size_t j = 0; j < resolved.size(); ++j) {
                if (LowerAscii(std::filesystem::u8path(resolved[j]).filename().u8string()) == ml) {
                    if (!place(j)) return false;
                    break;
                }
            }
        }
        state[idx] = 2;
        sorted.push_back(resolved[idx]);
        return true;
    };
    for (size_t i = 0; i < resolved.size(); ++i) {
        if (!place(i)) return false;
    }
    outPluginPaths = std::move(sorted);
    return true;
}

bool EsmReader::LoadFile(const std::string &path, EsmPlugin &out, std::string &error, const std::string &stringsLanguage)
{
    return LoadPluginFile(path, out, error, true, stringsLanguage);
}

} // namespace openck
