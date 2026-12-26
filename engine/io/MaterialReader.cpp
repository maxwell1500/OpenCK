#include "io/MaterialReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace openck {
namespace {

constexpr uint32_t kBgsmMagic = 0x4D534742u; // "BGSM"
constexpr uint32_t kBgemMagic = 0x4D454742u; // "BGEM"
constexpr uint32_t kMaxMaterialStringBytes = 4096u;
constexpr int kMaxJsonDepth = 64;

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

std::string LowerAscii(std::string s)
{
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string ExtensionLower(const std::string &path)
{
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return {};
    return LowerAscii(path.substr(dot));
}

class BinaryReader {
public:
    BinaryReader(const uint8_t *data, size_t size) : mData(data), mSize(size) {}

    size_t Remaining() const { return mPos <= mSize ? mSize - mPos : 0; }

    bool ReadBytes(void *dst, size_t count)
    {
        if (count > Remaining())
            return false;
        if (count > 0)
            std::memcpy(dst, mData + mPos, count);
        mPos += count;
        return true;
    }

    bool ReadU8(uint8_t &out) { return ReadBytes(&out, 1); }

    bool ReadU32(uint32_t &out)
    {
        uint8_t b[4];
        if (!ReadBytes(b, 4))
            return false;
        out = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
        return true;
    }

    bool ReadF32(float &out)
    {
        uint32_t raw = 0;
        if (!ReadU32(raw))
            return false;
        std::memcpy(&out, &raw, sizeof(out));
        return std::isfinite(out);
    }

    bool ReadString(std::string &out)
    {
        out.clear();
        uint32_t len = 0;
        if (!ReadU32(len))
            return false;
        if (len > kMaxMaterialStringBytes || len > Remaining())
            return false;
        if (len == 0)
            return true;
        const char *start = reinterpret_cast<const char *>(mData + mPos);
        mPos += len;
        size_t actual = 0;
        while (actual < len && start[actual] != '\0')
            ++actual;
        out.assign(start, actual);
        return true;
    }

private:
    const uint8_t *mData = nullptr;
    size_t mSize = 0;
    size_t mPos = 0;
};

// Reads the shared Fallout 4 BaseMaterialFile header (BGSM/BGEM).
bool ReadBaseMaterialHeader(BinaryReader &r, uint32_t expectedMagic, uint32_t &outVersion, MaterialInfo &out,
                            std::string *error)
{
    uint32_t magic = 0;
    if (!r.ReadU32(magic))
        return Fail(error, "truncated material header (missing magic)");
    if (magic != expectedMagic)
        return Fail(error, "invalid material magic");

    uint32_t version = 0;
    if (!r.ReadU32(version))
        return Fail(error, "truncated material header (missing version)");
    if (version == 0u || version > 255u)
        return Fail(error, "unsupported material version " + std::to_string(version));
    outVersion = version;

    uint32_t tileFlags = 0;
    float uOffset = 0.0f, vOffset = 0.0f, uScale = 1.0f, vScale = 1.0f, alpha = 1.0f;
    uint8_t alphaBlendMode = 0;
    uint32_t alphaBlendSrc = 0, alphaBlendDst = 0;
    uint8_t alphaTestRef = 0;
    uint8_t alphaTest = 0;
    uint8_t zBufferWrite = 0, zBufferTest = 0;
    uint8_t ssr = 0, wetnessSsr = 0;
    uint8_t decal = 0, twoSided = 0, decalNoFade = 0, nonOccluder = 0;
    uint8_t refraction = 0, refractionFalloff = 0;
    float refractionPower = 0.0f;

    if (!r.ReadU32(tileFlags) || !r.ReadF32(uOffset) || !r.ReadF32(vOffset) || !r.ReadF32(uScale) ||
        !r.ReadF32(vScale) || !r.ReadF32(alpha) || !r.ReadU8(alphaBlendMode) || !r.ReadU32(alphaBlendSrc) ||
        !r.ReadU32(alphaBlendDst) || !r.ReadU8(alphaTestRef) || !r.ReadU8(alphaTest) ||
        !r.ReadU8(zBufferWrite) || !r.ReadU8(zBufferTest) || !r.ReadU8(ssr) || !r.ReadU8(wetnessSsr) ||
        !r.ReadU8(decal) || !r.ReadU8(twoSided) || !r.ReadU8(decalNoFade) || !r.ReadU8(nonOccluder) ||
        !r.ReadU8(refraction) || !r.ReadU8(refractionFalloff) || !r.ReadF32(refractionPower)) {
        return Fail(error, "truncated material base header");
    }

    if (version < 10u) {
        uint8_t envMapping = 0;
        float envMaskScale = 0.0f;
        if (!r.ReadU8(envMapping) || !r.ReadF32(envMaskScale))
            return Fail(error, "truncated material environment header");
    } else {
        uint8_t depthBias = 0;
        if (!r.ReadU8(depthBias))
            return Fail(error, "truncated material depth bias field");
    }

    uint8_t grayscaleToPaletteColor = 0;
    if (!r.ReadU8(grayscaleToPaletteColor))
        return Fail(error, "truncated material grayscale flag");

    if (version >= 6u) {
        uint8_t maskWrites = 0;
        if (!r.ReadU8(maskWrites))
            return Fail(error, "truncated material maskWrites field");
    }

    out.alphaTest = alphaTest != 0;
    out.alphaRef = static_cast<float>(alphaTestRef) / 255.0f;
    out.twoSided = twoSided != 0;
    return true;
}

// ---- Lightweight zero-dep JSON scanner for Starfield .mat files --------------

enum class SlotHint { None, Color, Normal, Rough, Metal, Glow };

SlotHint HintFromToken(const std::string &lower)
{
    if (lower.find("normal") != std::string::npos || lower.find("norm") != std::string::npos)
        return SlotHint::Normal;
    if (lower.find("rough") != std::string::npos)
        return SlotHint::Rough;
    if (lower.find("metal") != std::string::npos || lower.find("spec") != std::string::npos)
        return SlotHint::Metal;
    if (lower.find("emissive") != std::string::npos || lower.find("glow") != std::string::npos)
        return SlotHint::Glow;
    if (lower.find("color") != std::string::npos || lower.find("albedo") != std::string::npos ||
        lower.find("diffuse") != std::string::npos)
        return SlotHint::Color;
    return SlotHint::None;
}

SlotHint HintFromPath(const std::string &path)
{
    const std::string lower = LowerAscii(path);
    const size_t slash = lower.find_last_of("/\\");
    std::string stem = slash == std::string::npos ? lower : lower.substr(slash + 1);
    const size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos)
        stem.resize(dot);

    auto endsWith = [&](const char *suffix) {
        const size_t slen = std::strlen(suffix);
        return stem.size() >= slen && stem.compare(stem.size() - slen, slen, suffix) == 0;
    };

    if (endsWith("_normal") || endsWith("_norm") || endsWith("_n"))
        return SlotHint::Normal;
    if (endsWith("_rough") || endsWith("_roughness") || endsWith("_r"))
        return SlotHint::Rough;
    if (endsWith("_metal") || endsWith("_metallic") || endsWith("_metalness") || endsWith("_spec") ||
        endsWith("_specular") || endsWith("_s") || endsWith("_m"))
        return SlotHint::Metal;
    if (endsWith("_emissive") || endsWith("_glow") || endsWith("_e"))
        return SlotHint::Glow;
    if (endsWith("_color") || endsWith("_albedo") || endsWith("_diffuse") || endsWith("_d"))
        return SlotHint::Color;
    return SlotHint::None;
}

bool LooksLikeTexturePath(const std::string &value)
{
    if (value.empty())
        return false;
    const std::string ext = ExtensionLower(value);
    return ext == ".dds" || ext == ".png" || ext == ".tga" || ext == ".tif" || ext == ".tiff" || ext == ".bmp";
}

void AssignTexture(MaterialInfo &out, SlotHint hint, const std::string &value, bool allowFallback)
{
    if (value.empty())
        return;
    SlotHint effective = hint;
    if (effective == SlotHint::None)
        effective = HintFromPath(value);

    switch (effective) {
    case SlotHint::Color:
        if (out.diffuseTexture.empty())
            out.diffuseTexture = value;
        break;
    case SlotHint::Normal:
        if (out.normalTexture.empty())
            out.normalTexture = value;
        break;
    case SlotHint::Rough:
        if (out.roughnessTexture.empty())
            out.roughnessTexture = value;
        break;
    case SlotHint::Metal:
        if (out.specularTexture.empty())
            out.specularTexture = value;
        break;
    case SlotHint::Glow:
        out.isGlow = true;
        break;
    case SlotHint::None:
        if (allowFallback && out.diffuseTexture.empty() && LooksLikeTexturePath(value))
            out.diffuseTexture = value;
        break;
    }
}

class JsonScanner {
public:
    JsonScanner(const char *data, size_t size, MaterialInfo &out) : mData(data), mSize(size), mOut(out) {}

    bool ParseRoot(std::string *error)
    {
        // Skip optional UTF-8 BOM.
        if (mSize >= 3 && static_cast<uint8_t>(mData[0]) == 0xEF &&
            static_cast<uint8_t>(mData[1]) == 0xBB && static_cast<uint8_t>(mData[2]) == 0xBF) {
            mPos = 3;
        }
        SkipWs();
        if (mPos >= mSize || (mData[mPos] != '{' && mData[mPos] != '['))
            return Fail(error, "Starfield .mat is not valid JSON");
        if (!ParseValue("", SlotHint::None, 0, error))
            return false;
        SkipWs();
        if (mPos != mSize)
            return Fail(error, "trailing data in Starfield .mat JSON");
        return true;
    }

private:
    void SkipWs()
    {
        while (mPos < mSize) {
            const unsigned char c = static_cast<unsigned char>(mData[mPos]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                ++mPos;
            else
                break;
        }
    }

    bool ParseString(std::string &out, std::string *error)
    {
        out.clear();
        if (mPos >= mSize || mData[mPos] != '"')
            return Fail(error, "expected JSON string");
        ++mPos;
        while (mPos < mSize) {
            const char c = mData[mPos++];
            if (c == '"')
                return true;
            if (c == '\\') {
                if (mPos >= mSize)
                    return Fail(error, "unterminated JSON escape");
                const char esc = mData[mPos++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (mSize - mPos < 4)
                        return Fail(error, "truncated JSON unicode escape");
                    mPos += 4;
                    out.push_back('?');
                    break;
                default:
                    return Fail(error, "invalid JSON escape sequence");
                }
            } else if (static_cast<unsigned char>(c) < 0x20u) {
                return Fail(error, "unescaped control character in JSON string");
            } else {
                out.push_back(c);
            }
        }
        return Fail(error, "unterminated JSON string");
    }

    bool ParseNumber(double &out, std::string *error)
    {
        const size_t start = mPos;
        if (mPos < mSize && mData[mPos] == '-')
            ++mPos;
        if (mPos >= mSize || !std::isdigit(static_cast<unsigned char>(mData[mPos])))
            return Fail(error, "invalid JSON number");
        while (mPos < mSize && std::isdigit(static_cast<unsigned char>(mData[mPos])))
            ++mPos;
        if (mPos < mSize && mData[mPos] == '.') {
            ++mPos;
            if (mPos >= mSize || !std::isdigit(static_cast<unsigned char>(mData[mPos])))
                return Fail(error, "invalid JSON fractional number");
            while (mPos < mSize && std::isdigit(static_cast<unsigned char>(mData[mPos])))
                ++mPos;
        }
        if (mPos < mSize && (mData[mPos] == 'e' || mData[mPos] == 'E')) {
            ++mPos;
            if (mPos < mSize && (mData[mPos] == '+' || mData[mPos] == '-'))
                ++mPos;
            if (mPos >= mSize || !std::isdigit(static_cast<unsigned char>(mData[mPos])))
                return Fail(error, "invalid JSON exponent");
            while (mPos < mSize && std::isdigit(static_cast<unsigned char>(mData[mPos])))
                ++mPos;
        }
        try {
            out = std::stod(std::string(mData + start, mPos - start));
        } catch (...) {
            return Fail(error, "JSON number out of range");
        }
        return std::isfinite(out);
    }

    bool MatchLiteral(const char *lit)
    {
        const size_t len = std::strlen(lit);
        if (mSize - mPos < len)
            return false;
        if (std::memcmp(mData + mPos, lit, len) != 0)
            return false;
        mPos += len;
        return true;
    }

    bool ParseValue(const std::string &keyLower, SlotHint contextHint, int depth, std::string *error)
    {
        if (depth > kMaxJsonDepth)
            return Fail(error, "Starfield .mat JSON nesting depth exceeded");
        SkipWs();
        if (mPos >= mSize)
            return Fail(error, "unexpected end of Starfield .mat JSON");
        const char ch = mData[mPos];
        if (ch == '{') {
            ++mPos;
            SkipWs();
            SlotHint objHint = contextHint;
            const SlotHint keyHint = HintFromToken(keyLower);
            if (keyHint != SlotHint::None)
                objHint = keyHint;
            if (mPos < mSize && mData[mPos] == '}') {
                ++mPos;
                return true;
            }
            for (;;) {
                SkipWs();
                std::string key;
                if (!ParseString(key, error))
                    return false;
                SkipWs();
                if (mPos >= mSize || mData[mPos] != ':')
                    return Fail(error, "expected ':' in JSON object");
                ++mPos;
                const std::string memberKeyLower = LowerAscii(key);
                SlotHint memberHint = objHint;
                if (memberKeyLower == "type" || memberKeyLower == "name") {
                    SkipWs();
                    if (mPos < mSize && mData[mPos] == '"') {
                        std::string typeStr;
                        if (!ParseString(typeStr, error))
                            return false;
                        const SlotHint fromType = HintFromToken(LowerAscii(typeStr));
                        if (fromType != SlotHint::None)
                            objHint = fromType;
                    } else if (!ParseValue(memberKeyLower, objHint, depth + 1, error)) {
                        return false;
                    }
                } else {
                    const SlotHint fromKey = HintFromToken(memberKeyLower);
                    if (fromKey != SlotHint::None)
                        memberHint = fromKey;
                    if (!ParseValue(memberKeyLower, memberHint, depth + 1, error))
                        return false;
                }
                SkipWs();
                if (mPos >= mSize)
                    return Fail(error, "unterminated JSON object");
                if (mData[mPos] == '}') {
                    ++mPos;
                    return true;
                }
                if (mData[mPos] != ',')
                    return Fail(error, "expected ',' or '}' in JSON object");
                ++mPos;
            }
        }
        if (ch == '[') {
            ++mPos;
            SkipWs();
            if (mPos < mSize && mData[mPos] == ']') {
                ++mPos;
                return true;
            }
            for (;;) {
                if (!ParseValue(keyLower, contextHint, depth + 1, error))
                    return false;
                SkipWs();
                if (mPos >= mSize)
                    return Fail(error, "unterminated JSON array");
                if (mData[mPos] == ']') {
                    ++mPos;
                    return true;
                }
                if (mData[mPos] != ',')
                    return Fail(error, "expected ',' or ']' in JSON array");
                ++mPos;
            }
        }
        if (ch == '"') {
            std::string value;
            if (!ParseString(value, error))
                return false;
            if (keyLower == "filename" || keyLower == "path") {
                AssignTexture(mOut, contextHint, value, true);
            } else if (keyLower == "color" || keyLower == "albedo" || keyLower == "diffuse") {
                AssignTexture(mOut, SlotHint::Color, value, false);
            } else if (keyLower == "normal") {
                AssignTexture(mOut, SlotHint::Normal, value, false);
            } else if (keyLower == "rough" || keyLower == "roughness") {
                AssignTexture(mOut, SlotHint::Rough, value, false);
            } else if (keyLower == "metal" || keyLower == "metalness" || keyLower == "specular") {
                AssignTexture(mOut, SlotHint::Metal, value, false);
            } else if (keyLower == "emissive" || keyLower == "glow") {
                if (!value.empty())
                    mOut.isGlow = true;
            }
            return true;
        }
        if (ch == 't') {
            if (!MatchLiteral("true"))
                return Fail(error, "invalid JSON literal");
            if (keyLower == "twosided")
                mOut.twoSided = true;
            else if (keyLower == "alphatest")
                mOut.alphaTest = true;
            else if (keyLower == "emissive" || keyLower == "isglow")
                mOut.isGlow = true;
            return true;
        }
        if (ch == 'f') {
            if (!MatchLiteral("false"))
                return Fail(error, "invalid JSON literal");
            if (keyLower == "twosided")
                mOut.twoSided = false;
            else if (keyLower == "alphatest")
                mOut.alphaTest = false;
            else if (keyLower == "emissive" || keyLower == "isglow")
                mOut.isGlow = false;
            return true;
        }
        if (ch == 'n') {
            if (!MatchLiteral("null"))
                return Fail(error, "invalid JSON literal");
            return true;
        }
        if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
            double num = 0.0;
            if (!ParseNumber(num, error))
                return false;
            if (keyLower == "alphathreshold" || keyLower == "alpharef")
                mOut.alphaRef = static_cast<float>((std::max)(0.0, (std::min)(1.0, num)));
            return true;
        }
        return Fail(error, "unexpected character in Starfield .mat JSON");
    }

    const char *mData = nullptr;
    size_t mSize = 0;
    size_t mPos = 0;
    MaterialInfo &mOut;
};

} // namespace

bool ParseBgsm(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error)
{
    out = MaterialInfo{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size < 63u)
        return Fail(error, "BGSM input is empty or truncated");

    BinaryReader r(data, size);
    uint32_t version = 0;
    if (!ReadBaseMaterialHeader(r, kBgsmMagic, version, out, error))
        return false;

    std::string diffuse, normal, smoothSpec, greyscale;
    if (!r.ReadString(diffuse) || !r.ReadString(normal) || !r.ReadString(smoothSpec) ||
        !r.ReadString(greyscale)) {
        return Fail(error, "truncated BGSM texture path table");
    }
    out.diffuseTexture = std::move(diffuse);
    out.normalTexture = std::move(normal);
    out.specularTexture = std::move(smoothSpec);

    // Optional trailing texture slots (envmap, glow).
    if (r.Remaining() >= 4) {
        std::string envmap;
        if (r.ReadString(envmap) && r.Remaining() >= 4) {
            std::string glow;
            if (r.ReadString(glow))
                out.isGlow = !glow.empty();
        }
    }
    return true;
}

bool ParseBgem(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error)
{
    out = MaterialInfo{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size < 63u)
        return Fail(error, "BGEM input is empty or truncated");

    BinaryReader r(data, size);
    uint32_t version = 0;
    if (!ReadBaseMaterialHeader(r, kBgemMagic, version, out, error))
        return false;

    std::string baseTex, grayscaleTex, envmapTex, normalTex;
    if (!r.ReadString(baseTex) || !r.ReadString(grayscaleTex) || !r.ReadString(envmapTex) ||
        !r.ReadString(normalTex)) {
        return Fail(error, "truncated BGEM texture path table");
    }
    out.diffuseTexture = std::move(baseTex);
    out.normalTexture = std::move(normalTex);

    if (r.Remaining() >= 4) {
        std::string envmapMask;
        if (r.ReadString(envmapMask))
            out.specularTexture = std::move(envmapMask);
    }
    return true;
}

bool ParseStarfieldMat(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error)
{
    out = MaterialInfo{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size == 0)
        return Fail(error, "Starfield .mat input is empty");

    JsonScanner scanner(reinterpret_cast<const char *>(data), size, out);
    return scanner.ParseRoot(error);
}

bool ParseMaterial(const std::string &path, const uint8_t *data, size_t size, MaterialInfo &out,
                   std::string *error)
{
    out = MaterialInfo{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size == 0)
        return Fail(error, "material input is empty");

    if (size >= 4) {
        const uint32_t magic = uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) |
                               (uint32_t(data[3]) << 24);
        if (magic == kBgsmMagic)
            return ParseBgsm(data, size, out, error);
        if (magic == kBgemMagic)
            return ParseBgem(data, size, out, error);
    }

    const std::string ext = ExtensionLower(path);
    if (ext == ".bgsm")
        return ParseBgsm(data, size, out, error);
    if (ext == ".bgem")
        return ParseBgem(data, size, out, error);
    if (ext == ".mat")
        return ParseStarfieldMat(data, size, out, error);

    size_t pos = 0;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
        pos = 3;
    while (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\r' || data[pos] == '\n'))
        ++pos;
    if (pos < size && data[pos] == '{')
        return ParseStarfieldMat(data, size, out, error);

    return Fail(error, "unrecognized material format for '" + path + "'");
}

} // namespace openck
