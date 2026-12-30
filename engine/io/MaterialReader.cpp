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
    out.alphaBlend = alphaBlendMode != 0;
    out.isDecal = decal != 0;
    out.twoSided = twoSided != 0;
    out.ssr = ssr != 0;
    out.wetnessSsr = wetnessSsr != 0;
    out.decalNoFade = decalNoFade != 0;
    out.nonOccluder = nonOccluder != 0;
    out.refraction = refraction != 0;
    out.refractionFalloff = refractionFalloff != 0;
    out.refractionPower = refractionPower;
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
        if (mHasRawColor) {
            const bool isLerp = (mOverrideColorType == 1);
            auto clamp01 = [](double v) {
                return static_cast<float>((std::max)(0.0, (std::min)(1.0, v)));
            };
            mOut.hasBaseTint = true;
            mOut.baseTintIsLerp = isLerp;
            if (isLerp) {
                mOut.baseTint[0] = clamp01(mRawColorR);
                mOut.baseTint[1] = clamp01(mRawColorG);
                mOut.baseTint[2] = clamp01(mRawColorB);
                mOut.baseTintWeight = mRawHasW ? clamp01(mRawColorW) : 1.0f;
            } else {
                const double s = (mRawColorW > 0.0 && mRawColorW <= 1.0) ? mRawColorW : 1.0;
                mOut.baseTint[0] = clamp01(1.0 + (mRawColorR - 1.0) * s);
                mOut.baseTint[1] = clamp01(1.0 + (mRawColorG - 1.0) * s);
                mOut.baseTint[2] = clamp01(1.0 + (mRawColorB - 1.0) * s);
                mOut.baseTintWeight = 1.0f;
            }
        }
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
                        if (!mHasRawColor && mHasR && mHasG && mHasB && !unsetBlack) {
                            mHasRawColor = true;
                            mRawColorR = mColorR;
                            mRawColorG = mColorG;
                            mRawColorB = mColorB;
                            mRawColorW = mColorW;
                            mRawHasW = mHasW;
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
            } else if (keyLower == "overridecolortype" ||
                       keyLower == "materialoverridecolortypecomponent") {
                const std::string lowVal = LowerAscii(value);
                if (lowVal == "lerp")
                    mOverrideColorType = 1;
                else if (lowVal == "multiply")
                    mOverrideColorType = 0;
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
    bool mHasRawColor = false, mRawHasW = false;
    double mRawColorR = 1.0, mRawColorG = 1.0, mRawColorB = 1.0, mRawColorW = 1.0;
    int mOverrideColorType = -1; // -1 unset, 0 Multiply, 1 Lerp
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
    mNodes.clear();
}

namespace {

enum class CdbClassKind : uint8_t {
    Other = 0,
    LayerID,
    BlenderID,
    MaterialID,
    TextureSetID,
    UVStreamID,
    MRTextureFile,
    TextureFile,
    Color,
    OverrideColorType,
    Scale,
    Offset,
    AlphaSettings,
    EffectSettings,
    DecalSettings,
    ShaderRoute,
    ShaderModel,
    Opacity,
};

struct CdbFieldDef {
    uint32_t typeOff = 0;
};

struct CdbClassDef {
    CdbClassKind kind = CdbClassKind::Other;
    std::vector<CdbFieldDef> fields;
};

CdbClassKind ClassifyCdbClass(const std::string &name)
{
    if (name == "BSMaterial::LayerID") return CdbClassKind::LayerID;
    if (name == "BSMaterial::BlenderID") return CdbClassKind::BlenderID;
    if (name == "BSMaterial::MaterialID") return CdbClassKind::MaterialID;
    if (name == "BSMaterial::TextureSetID") return CdbClassKind::TextureSetID;
    if (name == "BSMaterial::UVStreamID") return CdbClassKind::UVStreamID;
    if (name == "BSMaterial::MRTextureFile") return CdbClassKind::MRTextureFile;
    if (name == "BSMaterial::TextureFile") return CdbClassKind::TextureFile;
    if (name == "BSMaterial::Color") return CdbClassKind::Color;
    if (name == "BSMaterial::MaterialOverrideColorTypeComponent") return CdbClassKind::OverrideColorType;
    if (name == "BSMaterial::Scale") return CdbClassKind::Scale;
    if (name == "BSMaterial::Offset") return CdbClassKind::Offset;
    if (name == "BSMaterial::AlphaSettingsComponent") return CdbClassKind::AlphaSettings;
    if (name == "BSMaterial::EffectSettingsComponent") return CdbClassKind::EffectSettings;
    if (name == "BSMaterial::DecalSettingsComponent") return CdbClassKind::DecalSettings;
    if (name == "BSMaterial::ShaderRouteComponent") return CdbClassKind::ShaderRoute;
    if (name == "BSMaterial::ShaderModelComponent") return CdbClassKind::ShaderModel;
    if (name == "BSMaterial::OpacityComponent") return CdbClassKind::Opacity;
    return CdbClassKind::Other;
}

bool CdbReadString(const uint8_t *&cur, const uint8_t *end, std::string &out)
{
    out.clear();
    if (cur + 2 > end)
        return false;
    const uint16_t len = CdbU16(cur);
    cur += 2;
    if (cur + len > end)
        return false;
    size_t textLen = len;
    while (textLen > 0 && cur[textLen - 1] == 0)
        --textLen;
    out.assign(reinterpret_cast<const char *>(cur), textLen);
    cur += len;
    return true;
}

float CdbReadF32(const uint8_t *p)
{
    const uint32_t raw = CdbU32(p);
    float v = 0.0f;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

bool CdbSkipValue(const uint8_t *&cur, const uint8_t *end, uint32_t typeOff, bool isDiff,
                  const std::unordered_map<uint32_t, CdbClassDef> &classes, int depth)
{
    if (depth > 8 || cur > end)
        return false;
    if (typeOff >= 0xffff0000u) {
        switch (typeOff) {
        case 0xffffff02u: {
            if (cur + 2 > end) return false;
            const uint16_t len = CdbU16(cur);
            cur += 2;
            if (cur + len > end) return false;
            cur += len;
            return true;
        }
        case 0xffffff09u:
        case 0xffffff10u:
            if (cur + 1 > end) return false;
            cur += 1;
            return true;
        case 0xffffff0bu:
            if (cur + 2 > end) return false;
            cur += 2;
            return true;
        case 0xffffff0du:
        case 0xffffff11u:
            if (cur + 4 > end) return false;
            cur += 4;
            return true;
        case 0xffffff05u:
        case 0xffffff0fu:
            if (cur + 8 > end) return false;
            cur += 8;
            return true;
        default:
            return false;
        }
    }
    const auto cit = classes.find(typeOff);
    if (cit == classes.end())
        return false;
    const CdbClassDef &cdef = cit->second;
    if (isDiff) {
        while (cur + 2 <= end) {
            const uint16_t fidx = CdbU16(cur);
            cur += 2;
            if (fidx == 0xFFFFu)
                return true;
            if (fidx >= cdef.fields.size())
                return false;
            if (!CdbSkipValue(cur, end, cdef.fields[fidx].typeOff, true, classes, depth + 1))
                return false;
        }
        return false;
    }
    for (const CdbFieldDef &fd : cdef.fields) {
        if (!CdbSkipValue(cur, end, fd.typeOff, false, classes, depth + 1))
            return false;
    }
    return true;
}

bool CdbReadIdWrapper(const uint8_t *&cur, const uint8_t *end, uint32_t typeOff, bool isDiff,
                      const std::unordered_map<uint32_t, CdbClassDef> &classes, uint32_t &outId)
{
    if (typeOff == 0xffffff0du) {
        if (cur + 4 > end) return false;
        outId = CdbU32(cur);
        cur += 4;
        return true;
    }
    const auto cit = classes.find(typeOff);
    if (cit == classes.end() || cit->second.fields.empty())
        return false;
    if (isDiff) {
        bool ok = false;
        while (cur + 2 <= end) {
            const uint16_t fidx = CdbU16(cur);
            cur += 2;
            if (fidx == 0xFFFFu)
                return ok;
            if (fidx == 0u && cit->second.fields[0].typeOff == 0xffffff0du) {
                if (cur + 4 > end) return false;
                outId = CdbU32(cur);
                cur += 4;
                ok = true;
            } else if (fidx < cit->second.fields.size()) {
                if (!CdbSkipValue(cur, end, cit->second.fields[fidx].typeOff, true, classes, 1))
                    return false;
            } else {
                return false;
            }
        }
        return false;
    }
    if (cit->second.fields[0].typeOff != 0xffffff0du || cur + 4 > end)
        return false;
    outId = CdbU32(cur);
    cur += 4;
    return true;
}

bool CdbReadFloatVec(const uint8_t *&cur, const uint8_t *end, uint32_t typeOff, bool isDiff,
                     const std::unordered_map<uint32_t, CdbClassDef> &classes, float *outVals, size_t maxCount,
                     uint32_t &outMask)
{
    outMask = 0;
    const auto cit = classes.find(typeOff);
    if (cit == classes.end())
        return false;
    if (isDiff) {
        while (cur + 2 <= end) {
            const uint16_t fidx = CdbU16(cur);
            cur += 2;
            if (fidx == 0xFFFFu)
                return true;
            if (fidx >= cit->second.fields.size())
                return false;
            if (fidx < maxCount && cit->second.fields[fidx].typeOff == 0xffffff11u) {
                if (cur + 4 > end) return false;
                outVals[fidx] = CdbReadF32(cur);
                outMask |= (1u << fidx);
                cur += 4;
            } else {
                if (!CdbSkipValue(cur, end, cit->second.fields[fidx].typeOff, true, classes, 1))
                    return false;
            }
        }
        return false;
    }
    for (size_t i = 0; i < cit->second.fields.size(); ++i) {
        if (i < maxCount && cit->second.fields[i].typeOff == 0xffffff11u) {
            if (cur + 4 > end) return false;
            outVals[i] = CdbReadF32(cur);
            outMask |= (1u << i);
            cur += 4;
        } else {
            if (!CdbSkipValue(cur, end, cit->second.fields[i].typeOff, false, classes, 1))
                return false;
        }
    }
    return true;
}

} // namespace

bool StarfieldCdb::Load(const uint8_t *data, size_t size, std::string *error)
{
    Clear();
    if (data == nullptr || size < 24 || std::memcmp(data, "BETH", 4) != 0)
        return Fail(error, "not a Starfield BETH compiled material database");

    const uint8_t *strtData = nullptr;
    size_t strtSize = 0;
    auto getStr = [&](uint32_t off) -> std::string {
        if (strtData == nullptr || off >= strtSize)
            return {};
        size_t end = off;
        while (end < strtSize && strtData[end] != 0)
            ++end;
        return std::string(reinterpret_cast<const char *>(strtData + off), end - off);
    };

    std::unordered_map<uint32_t, CdbClassDef> classes;
    size_t objOff = 0, objCnt = 0;
    size_t compOff = 0, compCnt = 0;
    size_t firstDiffOff = 0;

    size_t pos = 16;
    while (pos + 8 <= size) {
        const uint8_t *hdr = data + pos;
        const uint32_t sz = CdbU32(hdr + 4);
        if (pos + 8 + sz > size)
            break;
        if (std::memcmp(hdr, "STRT", 4) == 0 && strtData == nullptr) {
            strtData = hdr + 8;
            strtSize = sz;
        } else if (std::memcmp(hdr, "CLAS", 4) == 0 && sz >= 12u) {
            const uint8_t *cb = hdr + 8;
            const uint32_t cnameOff = CdbU32(cb);
            const uint16_t nfields = CdbU16(cb + 10);
            if (size_t(12u) + size_t(nfields) * 12u <= sz) {
                CdbClassDef cdef;
                cdef.kind = ClassifyCdbClass(getStr(cnameOff));
                cdef.fields.reserve(nfields);
                for (uint16_t fi = 0; fi < nfields; ++fi) {
                    CdbFieldDef fd;
                    fd.typeOff = CdbU32(cb + 12u + size_t(fi) * 12u + 4u);
                    cdef.fields.push_back(fd);
                }
                classes.emplace(cnameOff, std::move(cdef));
            }
        } else if (std::memcmp(hdr, "LIST", 4) == 0 && sz > 100000u) {
            const uint32_t cnt = CdbU32(hdr + 8 + 4);
            const size_t payload = sz - 8;
            if (cnt > 0 && payload == size_t(cnt) * 33u && objOff == 0) {
                objOff = pos + 16;
                objCnt = cnt;
            } else if (cnt > 0 && payload == size_t(cnt) * 8u && compOff == 0) {
                compOff = pos + 16;
                compCnt = cnt;
            }
        } else if (firstDiffOff == 0 &&
                   (std::memcmp(hdr, "DIFF", 4) == 0 || std::memcmp(hdr, "OBJT", 4) == 0) &&
                   pos > 1000000u) {
            firstDiffOff = pos;
            break;
        }
        pos += 8 + sz;
    }

    if (objOff == 0 || compOff == 0 || firstDiffOff == 0)
        return Fail(error, "Starfield CDB missing Objects/Components/DIFF sections");

    mObjects.reserve(objCnt);
    mParents.reserve(objCnt);
    mNodes.reserve(objCnt / 2u + 1u);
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

    auto assignDds = [](OidNode &slot, CdbClassKind kind, uint16_t cidx, const std::string &raw) {
        if (raw.empty() || ExtensionLower(raw) != ".dds")
            return;
        std::string norm = NormalizeCdbDdsPath(raw);
        if (kind == CdbClassKind::MRTextureFile) {
            switch (cidx) {
            case 0: if (slot.colorDds.empty()) slot.colorDds = std::move(norm); break;
            case 1: if (slot.normalDds.empty()) slot.normalDds = std::move(norm); break;
            case 2: if (slot.opacityDds.empty()) slot.opacityDds = std::move(norm); break;
            case 3: if (slot.roughDds.empty()) slot.roughDds = std::move(norm); break;
            case 4: if (slot.metalDds.empty()) slot.metalDds = std::move(norm); break;
            case 5: if (slot.aoDds.empty()) slot.aoDds = std::move(norm); break;
            case 7: if (slot.emissiveDds.empty()) slot.emissiveDds = std::move(norm); break;
            case 19: if (slot.opacityDds.empty()) slot.opacityDds = std::move(norm); break;
            default: break;
            }
        } else if (kind == CdbClassKind::TextureFile) {
            switch (cidx) {
            case 0: if (slot.colorDds.empty()) slot.colorDds = std::move(norm); break;
            case 1: if (slot.normalDds.empty()) slot.normalDds = std::move(norm); break;
            case 2: if (slot.roughDds.empty()) slot.roughDds = std::move(norm); break;
            default: break;
            }
        }
    };

    auto applyColor = [](OidNode &slot, const float rgba[4], uint32_t mask) {
        if (mask == 0 || slot.hasColor)
            return;
        const float cr = (mask & 1u) ? rgba[0] : 0.0f;
        const float cg = (mask & 2u) ? rgba[1] : 0.0f;
        const float cb = (mask & 4u) ? rgba[2] : 0.0f;
        const float cw = (mask & 8u) ? rgba[3] : 0.0f;
        const bool finite = std::isfinite(cr) && std::isfinite(cg) &&
                            std::isfinite(cb) && std::isfinite(cw);
        const bool unsetBlack = (cw == 0.0f && cr == 0.0f && cg == 0.0f && cb == 0.0f);
        if (!finite || unsetBlack)
            return;
        slot.hasColor = true;
        slot.colorR = cr;
        slot.colorG = cg;
        slot.colorB = cb;
        slot.colorW = cw;
    };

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
            if (sz >= 4u) {
                const uint32_t classOff = CdbU32(hdr + 8);
                const auto cit = classes.find(classOff);
                if (cit != classes.end() && cit->second.kind != CdbClassKind::Other) {
                    const CdbClassDef &cdef = cit->second;
                    const uint32_t oid = CdbU32(data + compOff + compIdx * 8u);
                    const uint16_t cidx = CdbU16(data + compOff + compIdx * 8u + 4u);
                    const uint8_t *cur = hdr + 12;
                    const uint8_t *end = hdr + 8 + sz;
                    OidNode &slot = mNodes[oid];

                    auto handleField = [&](uint16_t fidx) -> bool {
                        if (fidx >= cdef.fields.size())
                            return false;
                        const uint32_t ft = cdef.fields[fidx].typeOff;
                        switch (cdef.kind) {
                        case CdbClassKind::LayerID:
                            if (fidx == 0u) {
                                uint32_t id = 0;
                                if (!CdbReadIdWrapper(cur, end, ft, isDiff, classes, id)) return false;
                                if (cidx < slot.layerIds.size()) slot.layerIds[cidx] = id;
                                return true;
                            }
                            break;
                        case CdbClassKind::BlenderID:
                            if (fidx == 0u) {
                                uint32_t id = 0;
                                if (!CdbReadIdWrapper(cur, end, ft, isDiff, classes, id)) return false;
                                if (cidx < slot.blenderIds.size()) slot.blenderIds[cidx] = id;
                                return true;
                            }
                            break;
                        case CdbClassKind::MaterialID:
                            if (fidx == 0u) {
                                uint32_t id = 0;
                                if (!CdbReadIdWrapper(cur, end, ft, isDiff, classes, id)) return false;
                                if (cidx == 0u) slot.materialId = id;
                                return true;
                            }
                            break;
                        case CdbClassKind::TextureSetID:
                            if (fidx == 0u) {
                                uint32_t id = 0;
                                if (!CdbReadIdWrapper(cur, end, ft, isDiff, classes, id)) return false;
                                if (cidx == 0u) slot.textureSetId = id;
                                return true;
                            }
                            break;
                        case CdbClassKind::UVStreamID:
                            if (fidx == 0u) {
                                uint32_t id = 0;
                                if (!CdbReadIdWrapper(cur, end, ft, isDiff, classes, id)) return false;
                                if (cidx == 0u) slot.uvStreamId = id;
                                return true;
                            }
                            break;
                        case CdbClassKind::MRTextureFile:
                        case CdbClassKind::TextureFile:
                            if (fidx == 0u && ft == 0xffffff02u) {
                                std::string s;
                                if (!CdbReadString(cur, end, s)) return false;
                                assignDds(slot, cdef.kind, cidx, s);
                                return true;
                            }
                            break;
                        case CdbClassKind::Color:
                            if (fidx == 0u) {
                                float rgba[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                                uint32_t mask = 0;
                                if (!CdbReadFloatVec(cur, end, ft, isDiff, classes, rgba, 4, mask)) return false;
                                applyColor(slot, rgba, mask);
                                return true;
                            }
                            break;
                        case CdbClassKind::Scale:
                            if (fidx == 0u) {
                                float uv[2] = {1.0f, 1.0f};
                                uint32_t mask = 0;
                                if (!CdbReadFloatVec(cur, end, ft, isDiff, classes, uv, 2, mask)) return false;
                                if ((mask & 3u) == 3u && std::isfinite(uv[0]) && std::isfinite(uv[1]) &&
                                    std::fabs(uv[0]) >= 0.01f && std::fabs(uv[0]) <= 256.0f &&
                                    std::fabs(uv[1]) >= 0.01f && std::fabs(uv[1]) <= 256.0f &&
                                    !slot.hasUvScale) {
                                    slot.hasUvScale = true;
                                    slot.uvScaleU = uv[0];
                                    slot.uvScaleV = uv[1];
                                }
                                return true;
                            }
                            break;
                        case CdbClassKind::Offset:
                            if (fidx == 0u) {
                                float uv[2] = {0.0f, 0.0f};
                                uint32_t mask = 0;
                                if (!CdbReadFloatVec(cur, end, ft, isDiff, classes, uv, 2, mask)) return false;
                                if ((mask & 3u) == 3u && std::isfinite(uv[0]) && std::isfinite(uv[1]) &&
                                    !slot.hasUvOffset) {
                                    slot.hasUvOffset = true;
                                    slot.uvOffsetU = uv[0];
                                    slot.uvOffsetV = uv[1];
                                }
                                return true;
                            }
                            break;
                        case CdbClassKind::OverrideColorType:
                            if (fidx == 0u && ft == 0xffffff02u) {
                                std::string mode;
                                if (!CdbReadString(cur, end, mode)) return false;
                                const std::string low = LowerAscii(mode);
                                if (low == "lerp")
                                    slot.overrideColorType = 1;
                                else if (low == "multiply")
                                    slot.overrideColorType = 0;
                                return true;
                            }
                            break;
                        case CdbClassKind::AlphaSettings:
                            if (fidx == 0u && ft == 0xffffff10u) {
                                if (cur + 1 > end) return false;
                                slot.hasOpacity = (*cur != 0) ? 1 : 0;
                                cur += 1;
                                return true;
                            }
                            if (fidx == 1u && ft == 0xffffff11u) {
                                if (cur + 4 > end) return false;
                                const float thr = CdbReadF32(cur);
                                cur += 4;
                                if (std::isfinite(thr) && thr >= 0.0f && thr <= 1.0f) {
                                    slot.hasAlphaThreshold = true;
                                    slot.alphaThreshold = thr;
                                }
                                return true;
                            }
                            break;
                        case CdbClassKind::EffectSettings:
                            if (fidx == 7u && ft == 0xffffff10u) {
                                if (cur + 1 > end) return false;
                                slot.effectAlphaTested = (*cur != 0) ? 1 : 0;
                                cur += 1;
                                return true;
                            }
                            if (fidx == 8u && ft == 0xffffff11u) {
                                if (cur + 4 > end) return false;
                                const float thr = CdbReadF32(cur);
                                cur += 4;
                                if (std::isfinite(thr) && thr >= 0.0f && thr <= 1.0f) {
                                    slot.hasAlphaThreshold = true;
                                    slot.alphaThreshold = thr;
                                }
                                return true;
                            }
                            break;
                        case CdbClassKind::DecalSettings:
                            if (fidx == 0u && ft == 0xffffff10u) {
                                if (cur + 1 > end) return false;
                                slot.isDecal = (*cur != 0) ? 1 : 0;
                                cur += 1;
                                return true;
                            }
                            break;
                        case CdbClassKind::ShaderRoute:
                            if (fidx == 0u && ft == 0xffffff02u) {
                                std::string route;
                                if (!CdbReadString(cur, end, route)) return false;
                                const std::string low = LowerAscii(route);
                                if (low == "effect")
                                    slot.isEffectRoute = 1;
                                else if (low == "deferred")
                                    slot.isEffectRoute = 0;
                                return true;
                            }
                            break;
                        case CdbClassKind::ShaderModel:
                            if (fidx == 0u && ft == 0xffffff02u) {
                                std::string sm;
                                if (!CdbReadString(cur, end, sm)) return false;
                                if (slot.shaderModel.empty())
                                    slot.shaderModel = std::move(sm);
                                return true;
                            }
                            break;
                        case CdbClassKind::Opacity:
                            slot.hasOpacityComponent = true;
                            return CdbSkipValue(cur, end, ft, isDiff, classes, 0);
                        default:
                            break;
                        }
                        return CdbSkipValue(cur, end, ft, isDiff, classes, 0);
                    };

                    if (cdef.kind == CdbClassKind::Opacity)
                        slot.hasOpacityComponent = true;

                    if (isDiff) {
                        while (cur + 2 <= end) {
                            const uint16_t fidx = CdbU16(cur);
                            cur += 2;
                            if (fidx == 0xFFFFu)
                                break;
                            if (!handleField(fidx))
                                break;
                        }
                    } else {
                        for (uint16_t fidx = 0; fidx < static_cast<uint16_t>(cdef.fields.size()); ++fidx) {
                            if (!handleField(fidx))
                                break;
                        }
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

    auto walkChain = [&](uint32_t startId, auto &&visitor) {
        uint32_t cur = startId;
        for (int hop = 0; hop < 12 && cur != 0; ++hop) {
            const auto nIt = mNodes.find(cur);
            if (nIt != mNodes.end())
                visitor(nIt->second);
            const auto pIt = mParents.find(cur);
            if (pIt == mParents.end() || pIt->second == cur)
                break;
            cur = pIt->second;
        }
    };

    const uint32_t startOid = it->second.ownId != 0 ? it->second.ownId : it->second.parentId;
    std::array<uint32_t, 6> layerIds{};
    std::array<uint32_t, 5> blenderIds{};
    int8_t hasOpacity = -1;
    bool hasAlphaThreshold = false;
    float alphaThreshold = 0.0f;
    int8_t effectAlphaTested = -1;
    int8_t isDecal = -1;
    int8_t isEffectRoute = -1;
    bool hasOpacityComponent = false;
    int8_t rootOverrideColorType = -1;
    std::string shaderModel;

    // Pass 1: root material inheritance chain (most-derived wins).
    walkChain(startOid, [&](const OidNode &n) {
        for (size_t li = 0; li < layerIds.size(); ++li) {
            if (layerIds[li] == 0 && n.layerIds[li] != 0)
                layerIds[li] = n.layerIds[li];
        }
        for (size_t bi = 0; bi < blenderIds.size(); ++bi) {
            if (blenderIds[bi] == 0 && n.blenderIds[bi] != 0)
                blenderIds[bi] = n.blenderIds[bi];
        }
        if (hasOpacity < 0 && n.hasOpacity >= 0) hasOpacity = n.hasOpacity;
        if (!hasAlphaThreshold && n.hasAlphaThreshold) {
            hasAlphaThreshold = true;
            alphaThreshold = n.alphaThreshold;
        }
        if (effectAlphaTested < 0 && n.effectAlphaTested >= 0) effectAlphaTested = n.effectAlphaTested;
        if (isDecal < 0 && n.isDecal >= 0) isDecal = n.isDecal;
        if (isEffectRoute < 0 && n.isEffectRoute >= 0) isEffectRoute = n.isEffectRoute;
        if (n.hasOpacityComponent) hasOpacityComponent = true;
        if (rootOverrideColorType < 0 && n.overrideColorType >= 0)
            rootOverrideColorType = n.overrideColorType;
        if (shaderModel.empty() && !n.shaderModel.empty()) shaderModel = n.shaderModel;
    });

    // Pass 2: follow LayerID[0] -> MaterialID -> TextureSetID (and UVStreamID).
    // Only fall back to LayerID[1..5] if LayerID[0] yields no diffuse texture.
    auto resolveLayer = [&](uint32_t layerOid) {
        if (layerOid == 0)
            return;
        uint32_t matId = 0;
        uint32_t uvId = 0;
        int8_t layerOverrideColorType = -1;
        walkChain(layerOid, [&](const OidNode &n) {
            if (matId == 0 && n.materialId != 0) matId = n.materialId;
            if (uvId == 0 && n.uvStreamId != 0) uvId = n.uvStreamId;
            if (layerOverrideColorType < 0 && n.overrideColorType >= 0)
                layerOverrideColorType = n.overrideColorType;
        });
        if (matId != 0) {
            uint32_t texSetId = 0;
            int8_t matOverrideColorType = -1;
            const bool hadTintBefore = out.hasBaseTint;
            float rawR = 1.0f, rawG = 1.0f, rawB = 1.0f, rawW = 1.0f;
            bool foundRaw = false;
            walkChain(matId, [&](const OidNode &n) {
                if (texSetId == 0 && n.textureSetId != 0) texSetId = n.textureSetId;
                if (matOverrideColorType < 0 && n.overrideColorType >= 0)
                    matOverrideColorType = n.overrideColorType;
                if (!hadTintBefore && !foundRaw && n.hasColor) {
                    foundRaw = true;
                    rawR = n.colorR;
                    rawG = n.colorG;
                    rawB = n.colorB;
                    rawW = n.colorW;
                }
            });
            if (!hadTintBefore && foundRaw) {
                const int8_t effMode = (matOverrideColorType >= 0)
                                           ? matOverrideColorType
                                           : ((layerOverrideColorType >= 0)
                                                  ? layerOverrideColorType
                                                  : rootOverrideColorType);
                auto clamp01 = [](float v) { return std::max(0.0f, std::min(1.0f, v)); };
                out.hasBaseTint = true;
                if (effMode == 1) {
                    out.baseTintIsLerp = true;
                    out.baseTint[0] = clamp01(rawR);
                    out.baseTint[1] = clamp01(rawG);
                    out.baseTint[2] = clamp01(rawB);
                    out.baseTintWeight = clamp01(rawW);
                } else {
                    const float s = (rawW > 0.0f && rawW <= 1.0f) ? rawW : 1.0f;
                    out.baseTintIsLerp = false;
                    out.baseTint[0] = clamp01(1.0f + (rawR - 1.0f) * s);
                    out.baseTint[1] = clamp01(1.0f + (rawG - 1.0f) * s);
                    out.baseTint[2] = clamp01(1.0f + (rawB - 1.0f) * s);
                    out.baseTintWeight = 1.0f;
                }
            }
            if (texSetId != 0) {
                walkChain(texSetId, [&](const OidNode &n) {
                    if (out.diffuseTexture.empty() && !n.colorDds.empty()) out.diffuseTexture = n.colorDds;
                    if (out.normalTexture.empty() && !n.normalDds.empty()) out.normalTexture = n.normalDds;
                    if (out.roughnessTexture.empty() && !n.roughDds.empty()) out.roughnessTexture = n.roughDds;
                    if (out.metalnessTexture.empty() && !n.metalDds.empty()) out.metalnessTexture = n.metalDds;
                    if (out.aoTexture.empty() && !n.aoDds.empty()) out.aoTexture = n.aoDds;
                    if (out.emissiveTexture.empty() && !n.emissiveDds.empty()) out.emissiveTexture = n.emissiveDds;
                    if (out.opacityTexture.empty() && !n.opacityDds.empty()) out.opacityTexture = n.opacityDds;
                });
            }
        }
        if (uvId != 0 && !out.hasUvScale) {
            walkChain(uvId, [&](const OidNode &n) {
                if (!out.hasUvScale && n.hasUvScale) {
                    out.hasUvScale = true;
                    out.uvScale[0] = n.uvScaleU;
                    out.uvScale[1] = n.uvScaleV;
                }
            });
        }
    };

    resolveLayer(layerIds[0]);
    if (out.diffuseTexture.empty()) {
        for (size_t li = 1; li < layerIds.size(); ++li) {
            resolveLayer(layerIds[li]);
            if (!out.diffuseTexture.empty())
                break;
        }
    } else {
        // Resolve the first available secondary overlay layer (LayerID[1..5] + BlenderID[0..4]).
        for (size_t li = 1; li < layerIds.size() && (li - 1) < blenderIds.size() && !out.hasLayer1; ++li) {
            if (layerIds[li] == 0 || blenderIds[li - 1] == 0)
                continue;
            uint32_t mat1 = 0, uv1 = 0;
            int8_t l1Oct = -1;
            walkChain(layerIds[li], [&](const OidNode &n) {
                if (mat1 == 0 && n.materialId != 0) mat1 = n.materialId;
                if (uv1 == 0 && n.uvStreamId != 0) uv1 = n.uvStreamId;
                if (l1Oct < 0 && n.overrideColorType >= 0) l1Oct = n.overrideColorType;
            });
            std::string l1Diff, l1Norm, l1Rough, l1Mask;
            if (mat1 != 0) {
                uint32_t ts1 = 0;
                int8_t m1Oct = -1;
                float r1 = 1.0f, g1 = 1.0f, b1 = 1.0f, w1 = 1.0f;
                bool hasC1 = false;
                walkChain(mat1, [&](const OidNode &n) {
                    if (ts1 == 0 && n.textureSetId != 0) ts1 = n.textureSetId;
                    if (m1Oct < 0 && n.overrideColorType >= 0) m1Oct = n.overrideColorType;
                    if (!hasC1 && n.hasColor) {
                        hasC1 = true;
                        r1 = n.colorR; g1 = n.colorG; b1 = n.colorB; w1 = n.colorW;
                    }
                });
                if (ts1 != 0) {
                    walkChain(ts1, [&](const OidNode &n) {
                        if (l1Diff.empty() && !n.colorDds.empty()) l1Diff = n.colorDds;
                        if (l1Norm.empty() && !n.normalDds.empty()) l1Norm = n.normalDds;
                        if (l1Rough.empty() && !n.roughDds.empty()) l1Rough = n.roughDds;
                    });
                }
                if (hasC1 && !l1Diff.empty()) {
                    const int8_t eff = (m1Oct >= 0) ? m1Oct : ((l1Oct >= 0) ? l1Oct : rootOverrideColorType);
                    auto c01 = [](float v) { return std::max(0.0f, std::min(1.0f, v)); };
                    out.layer1HasTint = true;
                    if (eff == 1) {
                        out.layer1TintIsLerp = true;
                        out.layer1Tint[0] = c01(r1); out.layer1Tint[1] = c01(g1); out.layer1Tint[2] = c01(b1);
                        out.layer1TintWeight = c01(w1);
                    } else {
                        const float s = (w1 > 0.0f && w1 <= 1.0f) ? w1 : 1.0f;
                        out.layer1TintIsLerp = false;
                        out.layer1Tint[0] = c01(1.0f + (r1 - 1.0f) * s);
                        out.layer1Tint[1] = c01(1.0f + (g1 - 1.0f) * s);
                        out.layer1Tint[2] = c01(1.0f + (b1 - 1.0f) * s);
                        out.layer1TintWeight = 1.0f;
                    }
                }
            }
            walkChain(blenderIds[li - 1], [&](const OidNode &n) {
                if (l1Mask.empty() && !n.colorDds.empty())
                    l1Mask = n.colorDds;
                if (l1Mask.empty() && !n.opacityDds.empty())
                    l1Mask = n.opacityDds;
            });
            if (!l1Diff.empty() && !l1Mask.empty()) {
                out.layer1Diffuse = std::move(l1Diff);
                out.layer1Normal = std::move(l1Norm);
                out.layer1Roughness = std::move(l1Rough);
                out.blendMaskTexture = std::move(l1Mask);
                if (uv1 != 0) {
                    walkChain(uv1, [&](const OidNode &n) {
                        if (n.hasUvScale) {
                            out.layer1UvScale[0] = n.uvScaleU;
                            out.layer1UvScale[1] = n.uvScaleV;
                        }
                        if (n.hasUvOffset) {
                            out.layer1UvOffset[0] = n.uvOffsetU;
                            out.layer1UvOffset[1] = n.uvOffsetV;
                        }
                    });
                }
                out.hasLayer1 = true;
                out.layer1BlendMode = 5u; // mask-driven blend only; never stomp Layer0 with default vColor.a=1.0
            }
        }
    }

    // Pass 3: typed transparency & blend classification directly from BSComponentDB2 components.
    out.isEffectRoute = (isEffectRoute == 1);
    out.isDecal = (isDecal == 1);
    if (out.isEffectRoute || out.isDecal || hasOpacityComponent) {
        if (effectAlphaTested == 1) {
            out.alphaTest = true;
            out.alphaRef = (hasAlphaThreshold && alphaThreshold > 0.0f) ? alphaThreshold : 0.33f;
            out.alphaBlend = false;
        } else {
            out.alphaBlend = true;
            out.alphaTest = false;
        }
    } else {
        if (hasOpacity == 1) {
            out.alphaTest = true;
            out.alphaRef = (hasAlphaThreshold && alphaThreshold > 0.0f) ? alphaThreshold : 0.33f;
            out.alphaBlend = false;
        } else {
            // Solid Deferred material: drop any unused inherited opacity map so it never blends.
            out.alphaTest = false;
            out.alphaBlend = false;
            out.opacityTexture.clear();
        }
    }

    return !out.diffuseTexture.empty() || !out.normalTexture.empty() ||
           !out.roughnessTexture.empty() || !out.emissiveTexture.empty() ||
           !out.opacityTexture.empty() || out.hasBaseTint ||
           out.isEffectRoute || out.isDecal || out.alphaTest || out.alphaBlend;
}

} // namespace openck
