#include "io/EsmReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr size_t kRecordHeaderSize = 24;
constexpr uint32_t kRecordFlagCompressed = 0x00040000u;
constexpr int kMaxGroupDepth = 16;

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

bool IsSupportedObjectType(const std::string &type)
{
    return type == "STAT" || type == "NPC_" || type == "DOOR" || type == "CONT" || type == "WEAP" || type == "ARMO" ||
           type == "ALCH" || type == "AMMO" || type == "MISC" || type == "BOOK" || type == "INGR" || type == "LIGH" ||
           type == "ACTI" || type == "CLOT" || type == "APPA" || type == "LOCK" || type == "PROB" || type == "REPA" ||
           type == "CREA" || type == "RACE" || type == "CLAS" || type == "SKIL" || type == "FACT" || type == "SPEL" ||
           type == "ENCH" || type == "MGEF" || type == "REGN" || type == "BSGN" || type == "GLOB" || type == "GMST" ||
           type == "LEVI" || type == "LEVC" || type == "PGRD" || type == "SNDG" || type == "SOUN";
}

bool IsTes3ObjectType(const std::string &type) { return IsSupportedObjectType(type); }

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
    uint32_t refNum = 0;
    size_t refOrdinal = 0;
    EsmRef cur;

    auto finishRef = [&]() {
        if (!refActive)
            return;
        if (!cur.baseEditorId.empty()) {
            const uint32_t suffix = refNum != 0 ? refNum : static_cast<uint32_t>(++refOrdinal);
            cur.editorId = cur.baseEditorId + "#" + std::to_string(suffix);
            cell.refs.push_back(cur);
        }
        cur = EsmRef{};
        refActive = false;
        refHasData = false;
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

bool ParseTes3(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error, bool indexLandByOffset)
{
    if (size < 16 || std::memcmp(data, "TES3", 4) != 0)
        return Fail(error, "not a TES3 plugin (missing TES3 header)");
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
                if (out.landIndex.find(key) == out.landIndex.end()) {
                    out.landIndex.emplace(key, out.lands.size());
                    out.lands.push_back(EsmLandRef{gx, gy, payloadOffset, recSize});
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
                            obj.npcDisposition = static_cast<int>(body[44]);
                            obj.npcRank = static_cast<int>(body[46]);
                            obj.npcGold = LeI32(body + 48);
                        } else if (subSize == 12) {
                            obj.npcLevel = static_cast<int>(LeU16(body));
                            obj.npcDisposition = static_cast<int>(body[2]);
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
    if (out.cells.empty())
        return Fail(error, "ESM contains no CELL records");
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

const EsmObject *EsmPlugin::FindObjectByEditorId(const std::string &editorId) const
{
    const auto it = objectEditorIndex.find(LowerAscii(editorId));
    if (it == objectEditorIndex.end() || it->second >= objects.size())
        return nullptr;
    return &objects[it->second];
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
        if (!c.IsInterior() && c.gridX == gridX && c.gridY == gridY)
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

const EsmLandData *EsmPlugin::FindInlineLand(int32_t gridX, int32_t gridY) const
{
    for (const EsmLandData &land : inlineLands) {
        if (land.gridX == gridX && land.gridY == gridY)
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
        }
        // WNAM, VTEX, DELE and unknown subrecords are skipped.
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
    if (size < kRecordHeaderSize)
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
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "TES3", 4) == 0) {
        if (!ParseTes3(bytes.data(), bytes.size(), out, error, true)) {
            error = path + ": " + error;
            return false;
        }
    } else if (!Parse(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    out.sourcePath = path;
    return true;
}

} // namespace openck
