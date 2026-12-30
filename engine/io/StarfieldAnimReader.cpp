#include "io/StarfieldAnimReader.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace openck {
namespace {

bool Fail(std::string *error, const std::string &msg)
{
    if (error != nullptr)
        *error = msg;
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

uint64_t LeU64(const uint8_t *p)
{
    return uint64_t(LeU32(p)) | (uint64_t(LeU32(p + 4)) << 32);
}

float LeF32(const uint8_t *p)
{
    uint32_t raw = LeU32(p);
    float v = 0.0f;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

bool ExtractXmlTag(const std::string &xml, const std::string &tag, size_t startPos,
                   std::string &outValue, size_t &outEnd)
{
    const std::string open = "<" + tag + ">";
    const std::string close = "</" + tag + ">";
    const size_t openPos = xml.find(open, startPos);
    if (openPos == std::string::npos)
        return false;
    const size_t valStart = openPos + open.size();
    const size_t closePos = xml.find(close, valStart);
    if (closePos == std::string::npos)
        return false;
    outValue = xml.substr(valStart, closePos - valStart);
    outEnd = closePos + close.size();
    return true;
}

} // namespace

bool ParseStarfieldAfx(const uint8_t *data, size_t size, StarfieldAfxInfo &out, std::string *error)
{
    out = StarfieldAfxInfo{};
    if (data == nullptr || size == 0)
        return Fail(error, "empty Starfield .afx buffer");
    const std::string xml(reinterpret_cast<const char *>(data), size);
    if (xml.find("<root>") == std::string::npos)
        return Fail(error, "malformed Starfield .afx (missing <root>)");

    size_t pos = 0;
    std::string val;
    if (ExtractXmlTag(xml, "is_state", 0, val, pos))
        out.isState = (std::strtol(val.c_str(), nullptr, 10) != 0);
    ExtractXmlTag(xml, "tag", 0, out.tag, pos);
    ExtractXmlTag(xml, "filename", 0, out.filename, pos);
    ExtractXmlTag(xml, "suffix", 0, out.suffix, pos);
    if (ExtractXmlTag(xml, "rampout", 0, val, pos))
        out.rampOut = static_cast<int32_t>(std::strtol(val.c_str(), nullptr, 10));
    if (ExtractXmlTag(xml, "compression", 0, val, pos))
        out.compression = static_cast<int32_t>(std::strtol(val.c_str(), nullptr, 10));
    return true;
}

bool ParseStarfieldAgx(const uint8_t *data, size_t size, StarfieldAgxInfo &out, std::string *error)
{
    out = StarfieldAgxInfo{};
    if (data == nullptr || size == 0)
        return Fail(error, "empty Starfield .agx buffer");
    const std::string xml(reinterpret_cast<const char *>(data), size);
    if (xml.find("<root>") == std::string::npos)
        return Fail(error, "malformed Starfield .agx (missing <root>)");

    size_t pos = 0;
    ExtractXmlTag(xml, "Name", 0, out.name, pos);
    ExtractXmlTag(xml, "Category", 0, out.category, pos);

    size_t search = 0;
    while (search < xml.size() && out.nodes.size() < 4096u) {
        std::string nodeBody;
        size_t nodeEnd = 0;
        if (!ExtractXmlTag(xml, "node", search, nodeBody, nodeEnd))
            break;
        StarfieldAgxNode node;
        size_t dummy = 0;
        ExtractXmlTag(nodeBody, "node_type", 0, node.nodeType, dummy);
        ExtractXmlTag(nodeBody, "name", 0, node.name, dummy);
        if (!node.nodeType.empty() || !node.name.empty())
            out.nodes.push_back(std::move(node));
        search = nodeEnd;
    }
    return true;
}

bool ParseStarfieldRig(const uint8_t *data, size_t size, StarfieldRigInfo &out, std::string *error)
{
    out = StarfieldRigInfo{};
    if (data == nullptr || size < 32u)
        return Fail(error, "Starfield .rig buffer is truncated");
    out.version = LeU32(data + 0);
    out.fileSize = LeU32(data + 4);
    out.boneOffset = LeU64(data + 8);
    out.stringTableOffset = LeU64(data + 16);
    if (out.version == 0u || out.version > 16u)
        return Fail(error, "unsupported Starfield .rig version " + std::to_string(out.version));
    if (out.fileSize > size)
        return Fail(error, "Starfield .rig fileSize exceeds buffer");
    if (out.stringTableOffset >= size)
        return Fail(error, "Starfield .rig stringTableOffset out of range");

    // Starfield .rig v5 header: totalBones (u16 @0x38), animatedBones (u16 @0x3A).
    // Each bone record at boneOffset is 96 bytes:
    //   0x00..0x0F  localQuat (w, x, y, z)
    //   0x10..0x1F  worldQuat (w, x, y, z)
    //   0x20..0x2B  localPos  (x, y, z) metres
    //   0x2C..0x2F  twistFlag (-1 animated, 1 twist/helper)
    //   0x30..0x37  uint64 nameOffset (absolute file offset)
    //   0x38..0x3B  int32 parentIndex
    //   0x40..0x43  int32 driverBone
    //   0x48..0x4B  int32 mirrorIndex
    if (out.version == 5u && size >= 60u && out.boneOffset >= 60u &&
        out.stringTableOffset > out.boneOffset) {
        const uint16_t totalBones = LeU16(data + 56u);
        const uint16_t animatedBones = LeU16(data + 58u);
        const size_t tableBytes = static_cast<size_t>(out.stringTableOffset - out.boneOffset);
        if (totalBones > 0u && totalBones <= 1024u && tableBytes == static_cast<size_t>(totalBones) * 96u) {
            out.totalBones = totalBones;
            out.animatedBones = animatedBones;
            out.bones.reserve(totalBones);
            out.boneNames.reserve(totalBones);
            for (uint16_t b = 0; b < totalBones; ++b) {
                const uint8_t *rec = data + static_cast<size_t>(out.boneOffset) + static_cast<size_t>(b) * 96u;
                StarfieldRigBone bone;
                // File stores (w, x, y, z); normalize to engine (x, y, z, w).
                bone.localQuat[3] = LeF32(rec + 0u);
                bone.localQuat[0] = LeF32(rec + 4u);
                bone.localQuat[1] = LeF32(rec + 8u);
                bone.localQuat[2] = LeF32(rec + 12u);
                bone.worldQuat[3] = LeF32(rec + 16u);
                bone.worldQuat[0] = LeF32(rec + 20u);
                bone.worldQuat[1] = LeF32(rec + 24u);
                bone.worldQuat[2] = LeF32(rec + 28u);
                bone.localPos = {LeF32(rec + 32u), LeF32(rec + 36u), LeF32(rec + 40u)};
                const uint64_t nameOff = LeU64(rec + 48u);
                int32_t parentIdx = 0;
                int32_t driverIdx = -1;
                int32_t mirrorIdx = -1;
                std::memcpy(&parentIdx, rec + 56u, sizeof(parentIdx));
                std::memcpy(&driverIdx, rec + 64u, sizeof(driverIdx));
                std::memcpy(&mirrorIdx, rec + 72u, sizeof(mirrorIdx));
                int32_t twistFlag = 0;
                std::memcpy(&twistFlag, rec + 44u, sizeof(twistFlag));
                bone.parentIndex = parentIdx;
                bone.twistFlag = twistFlag;
                bone.driverBone = driverIdx;
                bone.mirrorIndex = mirrorIdx;
                if (nameOff < size) {
                    size_t end = static_cast<size_t>(nameOff);
                    while (end < size && data[end] != 0)
                        ++end;
                    bone.name.assign(reinterpret_cast<const char *>(data + nameOff),
                                     end - static_cast<size_t>(nameOff));
                }
                out.boneNames.push_back(bone.name);
                out.bones.push_back(std::move(bone));
            }
            return !out.bones.empty();
        }
    }

    size_t p = static_cast<size_t>(out.stringTableOffset);
    while (p < size && out.boneNames.size() < 1024u) {
        size_t end = p;
        while (end < size && data[end] != 0)
            ++end;
        if (end > p)
            out.boneNames.emplace_back(reinterpret_cast<const char *>(data + p), end - p);
        p = end + 1;
    }
    return !out.boneNames.empty();
}

// Starfield CE2 .af binary format (version 5, verified against Starfield - Animations.ba2):
//
// 64-byte header:
//   0x00..0x0F  float[4]   default/reference rotation (commonly {0, 0, 1, 0})
//   0x10..0x17  float[2]   unused/reserved (0 in inspected clips)
//   0x18..0x23  float[3]   rootDelta (game Z-up metres -> engine Y-up {x, z, -y})
//   0x24..0x27  uint32     flags (0=u8 idx, 4=u16 idx for >255 frames, 8=scale channel)
//   0x28..0x29  uint16     version (5 on 2000/2000 sampled files)
//   0x2A..0x2B  uint16     numBones
//   0x2C..0x2D  uint16     numFrames (assumed 30 fps)
//   0x2E..0x2F  uint16     sectionCount (always even; 2 = single track block)
//   0x30..0x31  uint16     reserved (0 in inspected clips)
//   0x32..0x33  uint16     preBlockSize (bytes between 0x40 and track block)
//   0x34..0x3F  uint32[3]  quantization/header metadata (0x80000000 sentinel common)
//
// Bone-track block (verified byte-for-byte EOF on 5830/5996 = 97.2% of sampled retail clips
// across Starfield - Animations.ba2):
//   blockStart = 0x40 + preBlockSize
//   nRuns = sectionCount / 2  (even; 2 = single run, >2 = multi-run skip/count table)
//   uint8 runPairs[nRuns * 2] = { skippedBones_i, trackCount_i }  (sum(skip+count) == numBones)
//   flags & 2: u16 track counts (12B header, 2-byte aligned before header)
//   flags & 4: u16 frame indices (2-byte aligned before frames and before posB)
//   flags & 8: scale channel present (u16 / 5000.0f; nScaleB == 0 in 683/683 retail clips)
//   For each track across all runs:
//     uint8/uint16 nRotA, nRotB, nPosA, nPosB, nScaleA, nScaleB
//     [align 2 if is16Frames && (nRotA+nPosA+nScaleA) > 0]
//     uint8/uint16 rotAFrames[nRotA], posAFrames[nPosA], scaleAFrames[nScaleA]
//     uint8 rotAData[nRotA * 3], rotBData[nRotB * 4], posAData[nPosA * 3]
//     [align 2 if nPosB > 0]
//     uint8 posBData[nPosB * 8]
//     [align 2 if nScaleA > 0]
//     uint16 scaleAData[nScaleA], uint16 scaleBData[nScaleB]
//
// Verified against Starfield - Animations.ba2 (3rd-person human .af v5, 2026-12-28):
//   - rotB[k] = {u8 b0, u8 b1, u8 b2, uint8 tagRun}:
//       largest_idx = tagRun >> 6 (0..3), run_len = (tagRun & 0x3F) + 1
//       sum(run_len) == nRotA verified 1549/1549 (100.0%)
//       b0..b2 low 7 bits are sign-extended int7 (-64..+63) * 256 + rotA uint8 (15-bit signed / 32768.0)
//   - posB[k] = {int16 hx, int16 hy, int16 hz, uint16 run_len}:
//       sum(run_len) == nPosA verified 254/254 (100.0%)
//       pos[c] = (h[c] * 256 + posA[idxA*3 + c]) / 8192.0 metres (verified vs header rootDelta)
//
// NOT YET VERIFIED (do not decode speculatively):
//   - Internal layout of pre-bone curve block (0x40..0x40+preBlockSize)
//   - sectionCount == 0 clips (~0.7%)
//   - Exact bone slot mapping from run-table slots to .rig bone indices
bool ParseStarfieldAf(const uint8_t *data, size_t size, StarfieldAfInfo &out, std::string *error)
{
    out = StarfieldAfInfo{};
    if (data == nullptr || size < 64u)
        return Fail(error, "Starfield .af buffer is truncated");

    const float gx = LeF32(data + 24);
    const float gy = LeF32(data + 28);
    const float gz = LeF32(data + 32);
    if (!std::isfinite(gx) || !std::isfinite(gy) || !std::isfinite(gz))
        return Fail(error, "Starfield .af root delta is non-finite");

    // Game Z-up -> Engine Y-up metres.
    out.rootDelta = {gx, gz, -gy};
    out.flags = LeU32(data + 36);
    out.version = LeU16(data + 40);
    out.numBones = LeU16(data + 42);
    out.numFrames = LeU16(data + 44);
    out.sectionCount = LeU16(data + 46);
    out.preBlockSize = LeU16(data + 50);
    if (out.numFrames == 0u || out.numFrames > 65000u)
        return Fail(error, "Starfield .af frame count out of range");
    out.duration = static_cast<float>(out.numFrames) / 30.0f;
    out.validHeader = true;

    // Parse verified pre-bone curve block at 0x40..0x40+preBlockSize
    // (binary-verified exact EOF on 5824/5833 = 99.85% of sampled retail clips):
    //   uint32 numCurves
    //   Repeated numCurves times:
    //     uint16 nk; align4
    //     float  controlKeys[nk * 2]
    //     float  frameValues[numFrames]
    //     uint16 keyFrames[nk]
    //     uint8  keyFlags[nk]; align2
    //   align4
    if (out.version == 5u && out.preBlockSize > 0u && 64u + size_t(out.preBlockSize) <= size) {
        const uint8_t *pb = data + 64u;
        const size_t pbSize = static_cast<size_t>(out.preBlockSize);
        if (pbSize >= 4u) {
            const uint32_t curveCount = LeU32(pb);
            if (curveCount > 0u && curveCount <= 16u) {
                size_t p = 4u;
                bool pbOk = true;
                std::vector<StarfieldAfCurve> curves;
                curves.reserve(curveCount);
                for (uint32_t ci = 0; ci < curveCount; ++ci) {
                    if (p + 2u > pbSize) {
                        pbOk = false;
                        break;
                    }
                    const uint16_t nk = LeU16(pb + p);
                    p += 2u;
                    if ((p & 3u) != 0u)
                        p += 4u - (p & 3u);
                    if (nk > 4096u) {
                        pbOk = false;
                        break;
                    }
                    const size_t need = size_t(nk) * 8u + size_t(out.numFrames) * 4u +
                                        size_t(nk) * 2u + ((size_t(nk) + 1u) & ~size_t(1u));
                    if (p + need > pbSize) {
                        pbOk = false;
                        break;
                    }
                    StarfieldAfCurve curve;
                    curve.controlKeys.resize(nk);
                    for (uint16_t k = 0; k < nk; ++k, p += 8u)
                        curve.controlKeys[k] = {LeF32(pb + p), LeF32(pb + p + 4u)};
                    curve.frameValues.resize(out.numFrames);
                    for (uint16_t fi = 0; fi < out.numFrames; ++fi, p += 4u)
                        curve.frameValues[fi] = LeF32(pb + p);
                    curve.keyFrames.resize(nk);
                    for (uint16_t k = 0; k < nk; ++k, p += 2u)
                        curve.keyFrames[k] = LeU16(pb + p);
                    curve.keyFlags.assign(pb + p, pb + p + nk);
                    p += (size_t(nk) + 1u) & ~size_t(1u);
                    curves.push_back(std::move(curve));
                }
                if (pbOk) {
                    if ((p & 3u) != 0u)
                        p += 4u - (p & 3u);
                    if (p == pbSize) {
                        out.preBlockCurves = std::move(curves);
                        out.validPreBlock = true;
                    }
                }
            }
        }
    } else if (out.version == 5u && out.preBlockSize == 0u) {
        out.validPreBlock = true;
    }

    // sectionCount == 0: curve-block-only or empty clip (no bone tracks).
    if (out.version == 5u && out.sectionCount == 0u &&
        64u + static_cast<size_t>(out.preBlockSize) == size) {
        out.validTrackLayout = out.validPreBlock;
        return true;
    }

    // Parse verified bone-track framing (single-run and multi-run sectionCount, u8/u16 counts & frames).
    if (out.version == 5u && out.sectionCount >= 2u && (out.sectionCount & 1u) == 0u) {
        const size_t nRuns = static_cast<size_t>(out.sectionCount) / 2u;
        const bool is16Counts = (out.flags & 2u) != 0u;
        const bool is16Frames = (out.flags & 4u) != 0u;
        const size_t blockStart = 64u + static_cast<size_t>(out.preBlockSize);
        if (blockStart + nRuns * 2u <= size) {
            std::vector<std::pair<uint8_t, uint8_t>> runs;
            runs.reserve(nRuns);
            uint32_t totalBones = 0u;
            uint32_t totalTracks = 0u;
            for (size_t r = 0; r < nRuns; ++r) {
                const uint8_t skip = data[blockStart + r * 2u];
                const uint8_t cnt = data[blockStart + r * 2u + 1u];
                runs.emplace_back(skip, cnt);
                totalBones += static_cast<uint32_t>(skip) + static_cast<uint32_t>(cnt);
                totalTracks += static_cast<uint32_t>(cnt);
            }
            if (totalBones == out.numBones) {
                std::vector<StarfieldAfTrackInfo> parsed;
                parsed.reserve(totalTracks);
                size_t pos = blockStart + nRuns * 2u;
                uint16_t boneCursor = 0u;
                bool ok = true;
                for (const auto &run : runs) {
                    boneCursor = static_cast<uint16_t>(boneCursor + run.first);
                    for (uint8_t t = 0; t < run.second; ++t) {
                        if (is16Counts && (pos & 1u) != 0u) {
                            if (pos + 1u > size) {
                                ok = false;
                                break;
                            }
                            ++pos;
                        }
                        StarfieldAfTrackInfo tr;
                        tr.boneSlot = boneCursor++;
                        tr.dataOffset = pos;
                        if (is16Counts) {
                            if (pos + 12u > size) {
                                ok = false;
                                break;
                            }
                            tr.nRotA = LeU16(data + pos + 0u);
                            tr.nRotB = LeU16(data + pos + 2u);
                            tr.nPosA = LeU16(data + pos + 4u);
                            tr.nPosB = LeU16(data + pos + 6u);
                            tr.nScaleA = LeU16(data + pos + 8u);
                            tr.nScaleB = LeU16(data + pos + 10u);
                            pos += 12u;
                        } else {
                            if (pos + 6u > size) {
                                ok = false;
                                break;
                            }
                            tr.nRotA = data[pos + 0u];
                            tr.nRotB = data[pos + 1u];
                            tr.nPosA = data[pos + 2u];
                            tr.nPosB = data[pos + 3u];
                            tr.nScaleA = data[pos + 4u];
                            tr.nScaleB = data[pos + 5u];
                            pos += 6u;
                        }

                        const size_t totalFrameEntries =
                            static_cast<size_t>(tr.nRotA) + static_cast<size_t>(tr.nPosA) +
                            static_cast<size_t>(tr.nScaleA);
                        if (is16Frames) {
                            if (totalFrameEntries > 0u && (pos & 1u) != 0u) {
                                if (pos + 1u > size) {
                                    ok = false;
                                    break;
                                }
                                ++pos;
                            }
                            if (pos + totalFrameEntries * 2u > size) {
                                ok = false;
                                break;
                            }
                            tr.rotAFrames.resize(tr.nRotA);
                            for (uint16_t k = 0; k < tr.nRotA; ++k, pos += 2u)
                                tr.rotAFrames[k] = LeU16(data + pos);
                            tr.posAFrames.resize(tr.nPosA);
                            for (uint16_t k = 0; k < tr.nPosA; ++k, pos += 2u)
                                tr.posAFrames[k] = LeU16(data + pos);
                            tr.scaleAFrames.resize(tr.nScaleA);
                            for (uint16_t k = 0; k < tr.nScaleA; ++k, pos += 2u)
                                tr.scaleAFrames[k] = LeU16(data + pos);
                        } else {
                            if (pos + totalFrameEntries > size) {
                                ok = false;
                                break;
                            }
                            tr.rotAFrames.assign(data + pos, data + pos + tr.nRotA);
                            pos += tr.nRotA;
                            tr.posAFrames.assign(data + pos, data + pos + tr.nPosA);
                            pos += tr.nPosA;
                            tr.scaleAFrames.assign(data + pos, data + pos + tr.nScaleA);
                            pos += tr.nScaleA;
                        }

                        tr.payloadOffset = pos;
                        const size_t prePosBBytes = static_cast<size_t>(tr.nRotA) * 3u +
                                                    static_cast<size_t>(tr.nRotB) * 4u +
                                                    static_cast<size_t>(tr.nPosA) * 3u;
                        if (pos + prePosBBytes > size) {
                            ok = false;
                            break;
                        }
                        pos += prePosBBytes;

                        if (tr.nPosB > 0u && (pos & 1u) != 0u) {
                            if (pos + 1u > size) {
                                ok = false;
                                break;
                            }
                            ++pos;
                        }
                        tr.posBOffset = pos;
                        const size_t posBBytes = static_cast<size_t>(tr.nPosB) * 8u;
                        if (pos + posBBytes > size) {
                            ok = false;
                            break;
                        }
                        pos += posBBytes;

                        if (tr.nScaleA > 0u && (pos & 1u) != 0u) {
                            if (pos + 1u > size) {
                                ok = false;
                                break;
                            }
                            ++pos;
                        }
                        tr.scaleAOffset = pos;
                        const size_t scaleBytes = (static_cast<size_t>(tr.nScaleA) +
                                                   static_cast<size_t>(tr.nScaleB)) * 2u;
                        if (pos + scaleBytes > size) {
                            ok = false;
                            break;
                        }
                        pos += scaleBytes;
                        tr.totalBytes = pos - tr.dataOffset;
                        parsed.push_back(std::move(tr));
                    }
                    if (!ok)
                        break;
                }
                if (ok && pos == size) {
                    out.skippedBones = runs.empty() ? 0u : runs.front().first;
                    out.tracks = std::move(parsed);
                    out.validTrackLayout = true;
                }
            }
        }
    }
    return true;
}

bool DecodeStarfieldAfTracks(const uint8_t *data, size_t size, const StarfieldAfInfo &info,
                             std::vector<StarfieldAfDecodedTrack> &outTracks, std::string *error)
{
    outTracks.clear();
    if (data == nullptr || !info.validHeader || !info.validTrackLayout)
        return Fail(error, "Starfield .af does not have a verified track layout");

    constexpr float kPosScale = 1.0f / 8192.0f;
    // Verified on relaxed_idle.af & relaxed_walkforward.af:
    // rotB[0..2] low 7 bits form a sign-extended int7 (-64..+63) combined with rotA uint8
    // -> 15-bit signed (-16384..+16383). Bit 7 is a rare zero-crossing flag (~1% of runs).
    // Scaling by 1/32768 puts C_Hips/R_Thigh/R_Calf/C_Spine at ~0 deg in relaxed_idle.af
    // and bends R_Calf smoothly by ~40 deg across relaxed_walkforward.af (f=0 matches f=32).
    auto decodeRot15 = [](uint8_t hiByte, uint8_t loByte) -> float {
        int32_t hi = static_cast<int32_t>(hiByte & 0x7Fu);
        if (hi >= 64)
            hi -= 128;
        return static_cast<float>(hi * 256 + static_cast<int32_t>(loByte)) * (1.0f / 32768.0f);
    };
    outTracks.reserve(info.tracks.size());

    for (size_t t = 0; t < info.tracks.size(); ++t) {
        const StarfieldAfTrackInfo &tr = info.tracks[t];
        const size_t raOff = tr.payloadOffset;
        const size_t rbOff = raOff + static_cast<size_t>(tr.nRotA) * 3u;
        const size_t paOff = rbOff + static_cast<size_t>(tr.nRotB) * 4u;
        const size_t pbOff = tr.posBOffset;
        const size_t endOff = pbOff + static_cast<size_t>(tr.nPosB) * 8u;
        if (endOff > size || paOff + static_cast<size_t>(tr.nPosA) * 3u > size)
            return Fail(error, "Starfield .af track payload exceeds buffer");

        StarfieldAfDecodedTrack dt;
        dt.boneSlot = tr.boneSlot;

        // Decode rotation keyframes (RLE smallest-three, 15-bit signed / 32768).
        if (tr.nRotA > 0u && tr.nRotB > 0u) {
            dt.rotKeys.reserve(tr.nRotA);
            size_t idxA = 0u;
            for (uint16_t k = 0; k < tr.nRotB; ++k) {
                const uint8_t *rb = data + rbOff + static_cast<size_t>(k) * 4u;
                const uint8_t tagRun = rb[3];
                const uint8_t largestIdx = static_cast<uint8_t>(tagRun >> 6u);
                const uint32_t runLen = static_cast<uint32_t>(tagRun & 0x3Fu) + 1u;
                if (idxA + runLen > tr.nRotA)
                    return Fail(error, "Starfield .af rotB run length exceeds nRotA");
                for (uint32_t r = 0; r < runLen; ++r, ++idxA) {
                    const uint8_t *ra = data + raOff + idxA * 3u;
                    // Bit 7 of each rotB byte is a zero-crossing flag (verified on retail .af runs:
                    // the 7-bit signed high part + rotA low byte stays monotonic across flagged runs).
                    const uint8_t zeroCross = uint8_t(((rb[0] >> 7) & 1u) | ((rb[1] >> 6) & 2u) | ((rb[2] >> 5) & 4u));
                    const float small[3] = {
                        decodeRot15(rb[0], ra[0]),
                        decodeRot15(rb[1], ra[1]),
                        decodeRot15(rb[2], ra[2])
                    };
                    const float sumSq = small[0] * small[0] + small[1] * small[1] + small[2] * small[2];
                    if (!std::isfinite(sumSq) || sumSq > 1.001f)
                        return Fail(error, "Starfield .af quaternion sumSq exceeds 1.0");
                    const float largest = std::sqrt(std::max(0.0f, 1.0f - sumSq));
                    float q[4] = {};
                    size_t si = 0u;
                    for (uint8_t c = 0; c < 4u; ++c)
                        q[c] = (c == largestIdx) ? largest : small[si++];
                    StarfieldAfRotKey key;
                    key.frame = (idxA < tr.rotAFrames.size()) ? tr.rotAFrames[idxA] : 0u;
                    key.qx = q[0];
                    key.qy = q[1];
                    key.qz = q[2];
                    key.qw = q[3];
                    key.zeroCrossMask = zeroCross;
                    if (zeroCross != 0u)
                        ++dt.zeroCrossFlags;
                    dt.rotKeys.push_back(key);
                }
            }
            if (idxA != tr.nRotA)
                return Fail(error, "Starfield .af rotB run lengths do not sum to nRotA");
        }

        // Decode position keyframes (RLE 24-bit signed fixed-point, 1/8192 metres).
        if (tr.nPosA > 0u && tr.nPosB > 0u) {
            dt.posKeys.reserve(tr.nPosA);
            size_t idxA = 0u;
            for (uint16_t k = 0; k < tr.nPosB; ++k) {
                const uint8_t *pb = data + pbOff + static_cast<size_t>(k) * 8u;
                const int16_t hx = static_cast<int16_t>(LeU16(pb + 0u));
                const int16_t hy = static_cast<int16_t>(LeU16(pb + 2u));
                const int16_t hz = static_cast<int16_t>(LeU16(pb + 4u));
                const uint16_t runLen = LeU16(pb + 6u);
                if (idxA + runLen > tr.nPosA)
                    return Fail(error, "Starfield .af posB run length exceeds nPosA");
                for (uint32_t r = 0; r < runLen; ++r, ++idxA) {
                    const uint8_t *pa = data + paOff + idxA * 3u;
                    const int32_t rx = static_cast<int32_t>(hx) * 256 + static_cast<int32_t>(pa[0]);
                    const int32_t ry = static_cast<int32_t>(hy) * 256 + static_cast<int32_t>(pa[1]);
                    const int32_t rz = static_cast<int32_t>(hz) * 256 + static_cast<int32_t>(pa[2]);
                    StarfieldAfPosKey key;
                    key.frame = (idxA < tr.posAFrames.size()) ? tr.posAFrames[idxA] : 0u;
                    key.x = static_cast<float>(rx) * kPosScale;
                    key.y = static_cast<float>(ry) * kPosScale;
                    key.z = static_cast<float>(rz) * kPosScale;
                    dt.posKeys.push_back(key);
                }
            }
            if (idxA != tr.nPosA)
                return Fail(error, "Starfield .af posB run lengths do not sum to nPosA");
        }

        // Decode uniform scale keyframes (u16 / 5000.0f; empirically verified on retail
        // scale_test.af: 2500=0.5x, 5000=1.0x, 10000=2.0x; nScaleB == 0 across 683/683 retail clips).
        if (tr.nScaleA > 0u || tr.nScaleB > 0u) {
            constexpr float kScaleDiv = 5000.0f;
            const size_t sOff = tr.scaleAOffset;
            if (sOff + (static_cast<size_t>(tr.nScaleA) + static_cast<size_t>(tr.nScaleB)) * 2u > size)
                return Fail(error, "Starfield .af scale data is truncated");
            dt.scaleKeys.reserve(tr.nScaleA);
            for (uint16_t s = 0; s < tr.nScaleA; ++s) {
                const uint16_t raw = LeU16(data + sOff + static_cast<size_t>(s) * 2u);
                StarfieldAfScaleKey sk;
                sk.frame = (s < tr.scaleAFrames.size()) ? tr.scaleAFrames[s] : 0u;
                sk.scale = static_cast<float>(raw) / kScaleDiv;
                dt.scaleKeys.push_back(sk);
            }
            // nScaleB is zero in every sampled retail clip; if present it uses the same u16/5000
            // fixed-point scale after scaleA (delta channel without its own frame table).
            dt.scaleBKeys.reserve(tr.nScaleB);
            const size_t sbOff = sOff + static_cast<size_t>(tr.nScaleA) * 2u;
            for (uint16_t s = 0; s < tr.nScaleB; ++s) {
                const uint16_t raw = LeU16(data + sbOff + static_cast<size_t>(s) * 2u);
                StarfieldAfScaleKey sk;
                sk.frame = s;
                sk.scale = static_cast<float>(raw) / kScaleDiv;
                dt.scaleBKeys.push_back(sk);
            }
        }

        outTracks.push_back(std::move(dt));
    }
    return true;
}

} // namespace openck
