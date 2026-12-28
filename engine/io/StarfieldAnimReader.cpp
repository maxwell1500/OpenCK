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
    out.version = LeU16(data + 40);
    out.numBones = LeU16(data + 42);
    out.numFrames = LeU16(data + 44);
    if (out.numFrames == 0u || out.numFrames > 65000u)
        return Fail(error, "Starfield .af frame count out of range");
    out.duration = static_cast<float>(out.numFrames) / 30.0f;
    out.validHeader = true;
    return true;
}

} // namespace openck
