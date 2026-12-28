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
            const bool isColorObj = (keyLower == "color" || keyLower == "basetint");
            if (isColorObj) {
                mColorDepth = depth;
                mColorR = mColorG = mColorB = mColorW = 0.0;
                mHasR = mHasG = mHasB = mHasW = false;
            }
            if (mPos < mSize && mData[mPos] == '}') {
                ++mPos;
                if (isColorObj && mColorDepth == depth)
                    mColorDepth = -1;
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
                    if (isColorObj && mColorDepth == depth) {
                        const bool unsetBlack =
                            mColorW == 0.0 && mColorR == 0.0 && mColorG == 0.0 && mColorB == 0.0;
                        if (!mOut.hasBaseTint && mHasR && mHasG && mHasB && !unsetBlack) {
                            const double s = mColorW > 0.0 ? mColorW : 1.0;
                            auto mixC = [&](double c) {
                                return static_cast<float>(
                                    (std::max)(0.0, (std::min)(1.0, 1.0 + (c - 1.0) * s)));
                            };
                            mOut.hasBaseTint = true;
                            mOut.baseTint[0] = mixC(mColorR);
                            mOut.baseTint[1] = mixC(mColorG);
                            mOut.baseTint[2] = mixC(mColorB);
                        }
                        mColorDepth = -1;
                    }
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
            else if (mColorDepth >= 0 && depth == mColorDepth + 1) {
                if (keyLower == "r") { mColorR = num; mHasR = true; }
                else if (keyLower == "g") { mColorG = num; mHasG = true; }
                else if (keyLower == "b") { mColorB = num; mHasB = true; }
                else if (keyLower == "w") { mColorW = num; mHasW = true; }
            }
            return true;
        }
        return Fail(error, "unexpected character in Starfield .mat JSON");
    }

    const char *mData = nullptr;
    size_t mSize = 0;
    size_t mPos = 0;
    MaterialInfo &mOut;
    int mColorDepth = -1;
    double mColorR = 0.0, mColorG = 0.0, mColorB = 0.0, mColorW = 0.0;
    bool mHasR = false, mHasG = false, mHasB = false, mHasW = false;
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

namespace {

uint32_t BethesdaCrc32(const std::string &s)
{
    uint32_t crc = 0u;
    for (unsigned char ch : s) {
        crc ^= static_cast<uint32_t>(std::tolower(ch));
        for (int b = 0; b < 8; ++b)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return crc;
}

uint32_t CdbU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint16_t CdbU16(const uint8_t *p)
{
    return static_cast<uint16_t>(uint32_t(p[0]) | (uint32_t(p[1]) << 8));
}

std::string NormalizeCdbDdsPath(const std::string &raw)
{
    std::string s = raw;
    for (char &ch : s) {
        if (ch == '\\')
            ch = '/';
    }
    std::string lower = LowerAscii(s);
    if (lower.rfind("data/", 0) == 0)
        s = s.substr(5);
    return s;
}

std::string FindDdsInChunk(const uint8_t *ptr, size_t sz)
{
    if (ptr == nullptr || sz < 14)
        return {};
    const size_t limit = sz - 9;
    for (size_t i = 0; i <= limit; ++i) {
        if ((ptr[i] | 0x20u) != 't')
            continue;
        if ((ptr[i + 1] | 0x20u) == 'e' && (ptr[i + 2] | 0x20u) == 'x' &&
            (ptr[i + 3] | 0x20u) == 't' && (ptr[i + 4] | 0x20u) == 'u' &&
            (ptr[i + 5] | 0x20u) == 'r' && (ptr[i + 6] | 0x20u) == 'e' &&
            (ptr[i + 7] | 0x20u) == 's' && (ptr[i + 8] == '\\' || ptr[i + 8] == '/')) {
            size_t end = i + 9;
            while (end < sz && ptr[end] != 0 && end - i < 512)
                ++end;
            if (end < sz && end - i >= 14) {
                std::string candidate(reinterpret_cast<const char *>(ptr + i), end - i);
                if (ExtensionLower(candidate) == ".dds")
                    return NormalizeCdbDdsPath(candidate);
            }
        }
    }
    return {};
}

} // namespace

void StarfieldCdb::Clear()
{
    mLoaded = false;
    mObjects.clear();
    mParents.clear();
    mChildren.clear();
    mOidTextures.clear();
}

bool StarfieldCdb::Load(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (data == nullptr || size < 24 || std::memcmp(data, "BETH", 4) != 0)
        return Fail(error, "not a Starfield BETH compiled material database");

    size_t objOff = 0, objCnt = 0;
    size_t compOff = 0, compCnt = 0;
    size_t edgeOff = 0, edgeCnt = 0;
    size_t firstDiffOff = 0;

    size_t pos = 16;
    while (pos + 8 <= size) {
        const uint8_t *hdr = data + pos;
        const uint32_t sz = CdbU32(hdr + 4);
        if (pos + 8 + sz > size)
            break;
        if (std::memcmp(hdr, "LIST", 4) == 0 && sz > 100000u) {
            const uint32_t cnt = CdbU32(hdr + 8 + 4);
            const size_t payload = sz - 8;
            if (cnt > 0 && payload == size_t(cnt) * 33u && objOff == 0) {
                objOff = pos + 16;
                objCnt = cnt;
            } else if (cnt > 0 && payload == size_t(cnt) * 8u && compOff == 0) {
                compOff = pos + 16;
                compCnt = cnt;
            } else if (cnt > 0 && payload == size_t(cnt) * 12u && edgeOff == 0) {
                edgeOff = pos + 16;
                edgeCnt = cnt;
            }
        } else if (firstDiffOff == 0 && std::memcmp(hdr, "DIFF", 4) == 0 && pos > 1000000u) {
            firstDiffOff = pos;
        }
        pos += 8 + sz;
    }

    if (objOff == 0 || compOff == 0 || edgeOff == 0 || firstDiffOff == 0)
        return Fail(error, "Starfield CDB missing Objects/Components/Edges/DIFF sections");

    mObjects.reserve(objCnt);
    mParents.reserve(objCnt);
    mOidTextures.reserve(objCnt / 2u + 1u);
    for (size_t i = 0; i < objCnt; ++i) {
        const uint8_t *e = data + objOff + i * 33u;
        const uint32_t fileHash = CdbU32(e);
        const uint32_t dirHash = CdbU32(e + 8);
        const uint32_t ownId = CdbU32(e + 12);
        const uint32_t parentId = CdbU32(e + 16);
        const uint64_t key = (uint64_t(dirHash) << 32) | uint64_t(fileHash);
        mObjects.emplace(key, ObjEntry{ownId, parentId});
        if (ownId != 0 && parentId != 0 && ownId != parentId)
            mParents.emplace(ownId, parentId);
    }

    mChildren.reserve(edgeCnt / 2 + 1);
    for (size_t i = 0; i < edgeCnt; ++i) {
        const uint8_t *e = data + edgeOff + i * 12u;
        const uint32_t child = CdbU32(e);
        const uint32_t parent = CdbU32(e + 4);
        mChildren[parent].push_back(child);
    }

    size_t compIdx = 0;
    pos = firstDiffOff;
    while (pos + 8 <= size && compIdx < compCnt) {
        const uint8_t *hdr = data + pos;
        const uint32_t sz = CdbU32(hdr + 4);
        if (pos + 8 + sz > size)
            break;
        const bool isDiff = std::memcmp(hdr, "DIFF", 4) == 0;
        const bool isObjt = std::memcmp(hdr, "OBJT", 4) == 0;
        if (isDiff || isObjt) {
            if (isDiff && sz == 34u && std::memcmp(hdr + 8, "\x5a\x02\x00\x00", 4) == 0) {
                const uint8_t *ch = hdr + 8;
                const uint16_t t0 = static_cast<uint16_t>(ch[6] | (uint16_t(ch[7]) << 8));
                const uint16_t t1 = static_cast<uint16_t>(ch[12] | (uint16_t(ch[13]) << 8));
                const uint16_t t2 = static_cast<uint16_t>(ch[18] | (uint16_t(ch[19]) << 8));
                const uint16_t t3 = static_cast<uint16_t>(ch[24] | (uint16_t(ch[25]) << 8));
                if (t0 == 0u && t1 == 1u && t2 == 2u && t3 == 3u && ch[32] == 0xFFu && ch[33] == 0xFFu) {
                    auto rdF32 = [](const uint8_t *p) {
                        const uint32_t raw = CdbU32(p);
                        float v = 0.0f;
                        std::memcpy(&v, &raw, sizeof(v));
                        return v;
                    };
                    const float cr = rdF32(ch + 8);
                    const float cg = rdF32(ch + 14);
                    const float cb = rdF32(ch + 20);
                    const float cw = rdF32(ch + 26);
                    const bool finite = std::isfinite(cr) && std::isfinite(cg) &&
                                        std::isfinite(cb) && std::isfinite(cw);
                    const bool unsetBlack = (cw == 0.0f && cr == 0.0f && cg == 0.0f && cb == 0.0f);
                    if (finite && !unsetBlack) {
                        const uint32_t oid = CdbU32(data + compOff + compIdx * 8u);
                        OidTextures &slot = mOidTextures[oid];
                        if (!slot.hasColor) {
                            const float s = (cw > 0.0f && cw <= 1.0f) ? cw : 1.0f;
                            auto mixC = [&](float c) {
                                return std::max(0.0f, std::min(1.0f, 1.0f + (c - 1.0f) * s));
                            };
                            slot.hasColor = true;
                            slot.colorR = mixC(cr);
                            slot.colorG = mixC(cg);
                            slot.colorB = mixC(cb);
                        }
                    }
                }
            } else if (isDiff && sz == 22u && std::memcmp(hdr + 8, "\x7d\x02\x00\x00", 4) == 0) {
                const uint8_t *ch = hdr + 8;
                const uint16_t t0 = static_cast<uint16_t>(ch[6] | (uint16_t(ch[7]) << 8));
                const uint16_t t1 = static_cast<uint16_t>(ch[12] | (uint16_t(ch[13]) << 8));
                if (t0 == 0u && t1 == 1u && ch[18] == 0xFFu && ch[19] == 0xFFu &&
                    ch[20] == 0xFFu && ch[21] == 0xFFu) {
                    auto rdF32 = [](const uint8_t *p) {
                        const uint32_t raw = CdbU32(p);
                        float v = 0.0f;
                        std::memcpy(&v, &raw, sizeof(v));
                        return v;
                    };
                    const float su = rdF32(ch + 8);
                    const float sv = rdF32(ch + 14);
                    if (std::isfinite(su) && std::isfinite(sv) &&
                        std::fabs(su) >= 0.01f && std::fabs(su) <= 256.0f &&
                        std::fabs(sv) >= 0.01f && std::fabs(sv) <= 256.0f) {
                        const uint32_t oid = CdbU32(data + compOff + compIdx * 8u);
                        OidTextures &slot = mOidTextures[oid];
                        if (!slot.hasUvScale) {
                            slot.hasUvScale = true;
                            slot.uvScaleU = su;
                            slot.uvScaleV = sv;
                        }
                    }
                }
            } else if (isDiff && sz >= 18) {
                const uint32_t oid = CdbU32(data + compOff + compIdx * 8u);
                std::string dds = FindDdsInChunk(hdr + 8, sz);
                if (!dds.empty()) {
                    const std::string lowerDds = LowerAscii(dds);
                    if (lowerDds.find("_color.dds") != std::string::npos ||
                        lowerDds.find("_albedo.dds") != std::string::npos ||
                        lowerDds.find("_diffuse.dds") != std::string::npos ||
                        (lowerDds.size() >= 6 && lowerDds.compare(lowerDds.size() - 6, 6, "_d.dds") == 0)) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.colorDds.empty())
                            slot.colorDds = std::move(dds);
                    } else if (lowerDds.find("_normal.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.normalDds.empty())
                            slot.normalDds = std::move(dds);
                    } else if (lowerDds.find("_rough.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.roughDds.empty())
                            slot.roughDds = std::move(dds);
                    } else if (lowerDds.find("_metal.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.metalDds.empty())
                            slot.metalDds = std::move(dds);
                    } else if (lowerDds.find("_emissive.dds") != std::string::npos ||
                               lowerDds.find("_glow.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.emissiveDds.empty())
                            slot.emissiveDds = std::move(dds);
                    } else if (lowerDds.find("_opacity.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.opacityDds.empty())
                            slot.opacityDds = std::move(dds);
                    } else if (lowerDds.find("_ao.dds") != std::string::npos) {
                        OidTextures &slot = mOidTextures[oid];
                        if (slot.aoDds.empty())
                            slot.aoDds = std::move(dds);
                    }
                }
            }
            ++compIdx;
        }
        pos += 8 + sz;
    }

    mLoaded = true;
    return true;
}

bool StarfieldCdb::Resolve(const std::string &matPath, MaterialInfo &out) const
{
    out = MaterialInfo{};
    if (!mLoaded || matPath.empty())
        return false;

    std::string norm = matPath;
    for (char &ch : norm) {
        if (ch == '/')
            ch = '\\';
        else
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (norm.rfind("data\\", 0) == 0)
        norm = norm.substr(5);
    const size_t slash = norm.rfind('\\');
    if (slash == std::string::npos)
        return false;
    const std::string dir = norm.substr(0, slash);
    std::string stem = norm.substr(slash + 1);
    if (stem.size() > 4 && stem.substr(stem.size() - 4) == ".mat")
        stem.resize(stem.size() - 4);

    const uint64_t key = (uint64_t(BethesdaCrc32(dir)) << 32) | uint64_t(BethesdaCrc32(stem));
    const auto it = mObjects.find(key);
    if (it == mObjects.end())
        return false;

    auto isGenericCommonTex = [](const std::string &path) -> bool {
        const std::string low = LowerAscii(path);
        return low.find("textures/common/") != std::string::npos ||
               low.find("textures\\common\\") != std::string::npos;
    };
    auto preferTex = [&](std::string &dst, const std::string &candidate) -> bool {
        if (candidate.empty())
            return false;
        if (dst.empty()) {
            dst = candidate;
            return true;
        }
        // Upgrade from a generic Textures/Common/* detail/overlay layer to a real
        // asset-specific texture found later in the same material graph.
        if (isGenericCommonTex(dst) && !isGenericCommonTex(candidate)) {
            dst = candidate;
            return true;
        }
        return false;
    };

    auto bfs = [&](uint32_t startId) {
        if (startId == 0)
            return;
        std::vector<uint32_t> queue;
        std::unordered_map<uint32_t, bool> seen;
        queue.push_back(startId);
        seen[startId] = true;
        for (size_t qi = 0; qi < queue.size() && qi < 1024u; ++qi) {
            const uint32_t cur = queue[qi];
            const auto texIt = mOidTextures.find(cur);
            if (texIt != mOidTextures.end()) {
                if (preferTex(out.diffuseTexture, texIt->second.colorDds)) {
                    if (texIt->second.hasColor) {
                        out.hasBaseTint = true;
                        out.baseTint[0] = texIt->second.colorR;
                        out.baseTint[1] = texIt->second.colorG;
                        out.baseTint[2] = texIt->second.colorB;
                    }
                    if (texIt->second.hasUvScale) {
                        out.hasUvScale = true;
                        out.uvScale[0] = texIt->second.uvScaleU;
                        out.uvScale[1] = texIt->second.uvScaleV;
                    } else {
                        out.hasUvScale = false;
                        out.uvScale[0] = 1.0f;
                        out.uvScale[1] = 1.0f;
                    }
                }
                preferTex(out.normalTexture, texIt->second.normalDds);
                preferTex(out.roughnessTexture, texIt->second.roughDds);
                preferTex(out.metalnessTexture, texIt->second.metalDds);
                preferTex(out.emissiveTexture, texIt->second.emissiveDds);
                preferTex(out.opacityTexture, texIt->second.opacityDds);
                preferTex(out.aoTexture, texIt->second.aoDds);
                if (!out.hasBaseTint && texIt->second.hasColor) {
                    out.hasBaseTint = true;
                    out.baseTint[0] = texIt->second.colorR;
                    out.baseTint[1] = texIt->second.colorG;
                    out.baseTint[2] = texIt->second.colorB;
                }
                // Stop early only once all three core PBR maps are asset-specific (non-Common).
                if (!out.diffuseTexture.empty() && !isGenericCommonTex(out.diffuseTexture) &&
                    !out.normalTexture.empty() && !isGenericCommonTex(out.normalTexture) &&
                    !out.roughnessTexture.empty() && !isGenericCommonTex(out.roughnessTexture))
                    return;
            }
            const auto chIt = mChildren.find(cur);
            if (chIt != mChildren.end()) {
                for (uint32_t ch : chIt->second) {
                    if (seen.find(ch) == seen.end()) {
                        seen[ch] = true;
                        queue.push_back(ch);
                    }
                }
            }
            // Follow inheritance parent links from child MATERIAL_LAYER / MATERIAL_OBJECT nodes
            // (e.g. own->ch->ch->ch->par) so layered Starfield materials resolve their base
            // diffuse/normal/roughness maps instead of rendering flat white.
            const auto pIt = mParents.find(cur);
            if (pIt != mParents.end() && pIt->second != cur && seen.find(pIt->second) == seen.end()) {
                seen[pIt->second] = true;
                queue.push_back(pIt->second);
            }
        }
    };

    // Walk own DBID -> parent -> grandparent (up to 8 inheritance hops) to collect
    // full PBR slots across Starfield layered/inherited materials (MATERIAL_LAYER_0/1).
    uint32_t curRoot = it->second.ownId != 0 ? it->second.ownId : it->second.parentId;
    for (int hop = 0; hop < 8 && curRoot != 0; ++hop) {
        bfs(curRoot);
        if (!out.diffuseTexture.empty() && !isGenericCommonTex(out.diffuseTexture) &&
            !out.normalTexture.empty() && !isGenericCommonTex(out.normalTexture) &&
            !out.roughnessTexture.empty() && !isGenericCommonTex(out.roughnessTexture))
            break;
        if (hop == 0 && curRoot == it->second.ownId && it->second.parentId != 0 &&
            it->second.parentId != curRoot) {
            curRoot = it->second.parentId;
            continue;
        }
        const auto pIt = mParents.find(curRoot);
        if (pIt == mParents.end() || pIt->second == curRoot)
            break;
        curRoot = pIt->second;
    }
    return !out.diffuseTexture.empty() || !out.normalTexture.empty() ||
           !out.roughnessTexture.empty() || !out.emissiveTexture.empty() ||
           !out.opacityTexture.empty() || out.hasBaseTint;
}

} // namespace openck
