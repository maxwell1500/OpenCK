#include "game/GameSession.hpp"
#include "game/DialogueSystem.hpp"
#include "game/SkyrimConditions.hpp"
#include "render/CharacterAssembly.hpp"
#include "script/MwScript.hpp"
#include "script/PexVm.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openck {
namespace {

constexpr float kEyeHeight = 1.5f;
constexpr float kInteractRange = 3.0f;
constexpr float kNpcRadius = 0.35f;
constexpr float kNpcHeight = 1.8f;
constexpr float kNpcMeleeHeight = 1.0f;
constexpr float kRagdollDeathImpulse = 30.0f;
constexpr size_t kMaxNotifications = 8;

void PushNotification(std::vector<std::string> &notifications, const std::string &text)
{
    const auto duplicate = std::find(notifications.begin(), notifications.end(), text);
    if (duplicate != notifications.end())
        notifications.erase(duplicate);
    notifications.push_back(text);
    while (notifications.size() > kMaxNotifications)
        notifications.erase(notifications.begin());
}

float DecodeMp3Seconds(const std::vector<uint8_t> &bytes)
{
    // Exact frame-header walk (no decoding): sample count / sample rate for every frame.
    if (bytes.size() < 4)
        return 0.0f;
    size_t pos = 0;
    if (bytes.size() > 10 && bytes[0] == 'I' && bytes[1] == 'D' && bytes[2] == '3') {
        const size_t tagSize = (static_cast<size_t>(bytes[6] & 0x7f) << 21) |
                               (static_cast<size_t>(bytes[7] & 0x7f) << 14) |
                               (static_cast<size_t>(bytes[8] & 0x7f) << 7) |
                               static_cast<size_t>(bytes[9] & 0x7f);
        pos = std::min(bytes.size(), size_t(10) + tagSize);
    }
    static const int kBitrateMpeg1L3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kBitrateMpeg2L3[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const int kSampleRatesMpeg1[3] = {44100, 48000, 32000};
    static const int kSampleRatesMpeg2[3] = {22050, 24000, 16000};
    static const int kSampleRatesMpeg25[3] = {11025, 12000, 8000};
    double seconds = 0.0;
    int guard = 0;
    while (pos + 4 <= bytes.size() && ++guard < 300000) {
        if (bytes[pos] != 0xFF || (bytes[pos + 1] & 0xE0) != 0xE0) {
            ++pos;
            continue;
        }
        const uint8_t b1 = bytes[pos + 1];
        const uint8_t b2 = bytes[pos + 2];
        const int version = (b1 >> 3) & 0x3; // 3=MPEG1, 2=MPEG2, 0=MPEG2.5
        const int layer = (b1 >> 1) & 0x3;   // 1=Layer III
        const int bitrateIndex = (b2 >> 4) & 0xF;
        const int sampleIndex = (b2 >> 2) & 0x3;
        const int padding = (b2 >> 1) & 0x1;
        if (version == 1 || layer == 0 || bitrateIndex == 0 || bitrateIndex == 15 || sampleIndex == 3) {
            ++pos;
            continue;
        }
        const int bitrateKbps =
            version == 3 ? kBitrateMpeg1L3[bitrateIndex] : kBitrateMpeg2L3[bitrateIndex];
        const int sampleRate = version == 3 ? kSampleRatesMpeg1[sampleIndex]
                               : version == 2 ? kSampleRatesMpeg2[sampleIndex]
                                              : kSampleRatesMpeg25[sampleIndex];
        if (bitrateKbps <= 0 || sampleRate <= 0) {
            ++pos;
            continue;
        }
        int samplesPerFrame = 1152;
        int frameSize = 0;
        if (layer == 1) {
            frameSize = (12 * bitrateKbps * 1000 / sampleRate + padding) * 4;
            samplesPerFrame = 384;
        } else if (layer == 2) {
            const int factor = version == 3 ? 144 : 72;
            frameSize = factor * bitrateKbps * 1000 / sampleRate + padding;
            samplesPerFrame = version == 3 ? 1152 : 576;
        } else {
            const int factor = version == 3 ? 144 : 72;
            frameSize = factor * bitrateKbps * 1000 / sampleRate + padding;
            samplesPerFrame = version == 3 ? 1152 : 576;
        }
        if (frameSize <= 0) {
            ++pos;
            continue;
        }
        seconds += static_cast<double>(samplesPerFrame) / static_cast<double>(sampleRate);
        pos += static_cast<size_t>(frameSize);
    }
    return static_cast<float>(seconds);
}

float DecodeWavSeconds(const std::vector<uint8_t> &bytes)
{
    if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        return 0.0f;
    uint32_t byteRate = 0;
    uint32_t dataBytes = 0;
    for (size_t pos = 12; pos + 8 <= bytes.size();) {
        const uint32_t size = static_cast<uint32_t>(bytes[pos + 4]) |
                              (static_cast<uint32_t>(bytes[pos + 5]) << 8) |
                              (static_cast<uint32_t>(bytes[pos + 6]) << 16) |
                              (static_cast<uint32_t>(bytes[pos + 7]) << 24);
        if (std::memcmp(bytes.data() + pos, "fmt ", 4) == 0 && pos + 24 <= bytes.size()) {
            byteRate = static_cast<uint32_t>(bytes[pos + 16]) |
                       (static_cast<uint32_t>(bytes[pos + 17]) << 8) |
                       (static_cast<uint32_t>(bytes[pos + 18]) << 16) |
                       (static_cast<uint32_t>(bytes[pos + 19]) << 24);
        } else if (std::memcmp(bytes.data() + pos, "data", 4) == 0) {
            dataBytes = std::min<uint32_t>(size, static_cast<uint32_t>(bytes.size() - pos - 8));
            break;
        }
        const size_t next = pos + 8 + static_cast<size_t>(size) + (size & 1u);
        if (next <= pos)
            break;
        pos = next;
    }
    if (byteRate == 0 || dataBytes == 0)
        return 0.0f;
    return static_cast<float>(static_cast<double>(dataBytes) / static_cast<double>(byteRate));
}

float AudioFileSeconds(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return 0.0f;
    const std::streamoff size = file.tellg();
    if (size <= 0 || size > 32ll * 1024 * 1024)
        return 0.0f;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size))
        return 0.0f;
    std::string ext = path.extension().u8string();
    for (char &ch : ext)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext == ".mp3" ? DecodeMp3Seconds(bytes) : (ext == ".wav" ? DecodeWavSeconds(bytes) : 0.0f);
}

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

bool Finite(float v) { return std::isfinite(v); }
bool FiniteVec(Vec3 v) { return Finite(v.x) && Finite(v.y) && Finite(v.z); }

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string TrimAscii(const std::string &s)
{
    size_t begin = 0, end = s.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(s[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1])))
        --end;
    return s.substr(begin, end - begin);
}

Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 Scale(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }
Vec3 Mix(Vec3 a, Vec3 b, float t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; }

float NormalizeHour(float hour)
{
    if (!std::isfinite(hour))
        return 0.0f;
    float out = std::fmod(hour, 24.0f);
    if (out < 0.0f)
        out += 24.0f;
    return out;
}

bool EsmMagicEffectIsHarmful(const EsmPlugin &esm, int effectIndex)
{
    for (const EsmObject &obj : esm.objects) {
        if (obj.type != "MGEF" || !obj.magicEffect.present || obj.magicEffect.index != effectIndex)
            continue;
        return (obj.magicEffect.flags & 0x10) != 0;
    }
    return effectIndex == RpgEffect::FireDamage || effectIndex == RpgEffect::ShockDamage ||
           effectIndex == RpgEffect::FrostDamage || effectIndex == RpgEffect::DamageHealth ||
           effectIndex == RpgEffect::DrainHealth || effectIndex == RpgEffect::AbsorbHealth;
}

bool IsDirectDamageSpellEffect(int effectIndex)
{
    return effectIndex == RpgEffect::FireDamage || effectIndex == RpgEffect::ShockDamage ||
           effectIndex == RpgEffect::FrostDamage || effectIndex == RpgEffect::DamageHealth ||
           effectIndex == RpgEffect::DrainHealth || effectIndex == RpgEffect::AbsorbHealth ||
           effectIndex == RpgEffect::SunDamage;
}

bool ParseWeatherName(const std::string &name, WeatherType &out)
{
    const std::string lower = LowerAscii(name);
    if (lower == "clear") { out = WeatherType::Clear; return true; }
    if (lower == "cloudy") { out = WeatherType::Cloudy; return true; }
    if (lower == "foggy") { out = WeatherType::Foggy; return true; }
    if (lower == "overcast") { out = WeatherType::Overcast; return true; }
    if (lower == "rain") { out = WeatherType::Rain; return true; }
    if (lower == "thunder") { out = WeatherType::Thunder; return true; }
    if (lower == "ashstorm" || lower == "ash") { out = WeatherType::Ashstorm; return true; }
    if (lower == "snow") { out = WeatherType::Snow; return true; }
    if (lower == "blizzard") { out = WeatherType::Blizzard; return true; }
    return false;
}

WeatherType WeatherFromRegionIndex(int index)
{
    switch (index) {
    case 0: return WeatherType::Clear;
    case 1: return WeatherType::Cloudy;
    case 2: return WeatherType::Foggy;
    case 3: return WeatherType::Overcast;
    case 4: return WeatherType::Rain;
    case 5: return WeatherType::Thunder;
    case 6: return WeatherType::Ashstorm;
    case 7: return WeatherType::Ashstorm;
    case 8: return WeatherType::Snow;
    case 9: return WeatherType::Blizzard;
    default: return WeatherType::Clear;
    }
}

float Length(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

Vec3 Normalize(Vec3 v)
{
    const float len = Length(v);
    if (len <= 1.0e-8f)
        return {0.0f, 0.0f, -1.0f};
    return {v.x / len, v.y / len, v.z / len};
}

int ToIntValue(const std::string &text, int fallback)
{
    if (text.empty())
        return fallback;
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(value))
        return fallback;
    return static_cast<int>(value);
}

Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Rotate(Quat q, Vec3 v)
{
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f)
        return v;
    const float inv = 1.0f / len;
    const Vec3 u{q.x * inv, q.y * inv, q.z * inv};
    const float w = q.w * inv;
    const Vec3 uv = Cross(u, v);
    const Vec3 uuv = Cross(u, uv);
    return {v.x + 2.0f * (w * uv.x + uuv.x), v.y + 2.0f * (w * uv.y + uuv.y),
            v.z + 2.0f * (w * uv.z + uuv.z)};
}

Quat MulQuat(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 GameToEnginePoint(Vec3 p)
{
    return {p.x * kNifGameUnitToMeters, p.z * kNifGameUnitToMeters, -p.y * kNifGameUnitToMeters};
}

Vec3 ForwardFromYawPitch(float yaw, float pitch)
{
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp};
}

bool IsPickupType(const std::string &type)
{
    return type == "WEAP" || type == "ARMO" || type == "ALCH" || type == "AMMO" || type == "MISC" ||
           type == "BOOK" || type == "INGR" || type == "CLOT" || type == "LOCK" || type == "PROB" ||
           type == "REPA";
}

bool IsInventoryType(const std::string &type)
{
    return IsPickupType(type) || type == "MISC" || type == "BOOK" || type == "INGR" || type == "CLOT" ||
           type == "LOCK" || type == "PROB" || type == "REPA" || type == "LIGH" || type == "APPA";
}

bool IsInteractableType(const std::string &type)
{
    return type == "NPC_" || type == "DOOR" || type == "CONT" || IsPickupType(type);
}

bool RayAabbFraction(Vec3 origin, Vec3 dir, Vec3 mn, Vec3 mx, float &tOut)
{
    float tmin = 0.0f;
    float tmax = 1.0f;
    const float o[3] = {origin.x, origin.y, origin.z};
    const float d[3] = {dir.x, dir.y, dir.z};
    const float lo[3] = {mn.x, mn.y, mn.z};
    const float hi[3] = {mx.x, mx.y, mx.z};
    for (int axis = 0; axis < 3; ++axis) {
        if (std::fabs(d[axis]) <= 1.0e-8f) {
            if (o[axis] < lo[axis] || o[axis] > hi[axis])
                return false;
            continue;
        }
        const float inv = 1.0f / d[axis];
        float t1 = (lo[axis] - o[axis]) * inv;
        float t2 = (hi[axis] - o[axis]) * inv;
        if (t1 > t2)
            std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax)
            return false;
    }
    tOut = tmin;
    return true;
}

std::string JsonEscape(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                const char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[(c >> 4) & 0x0f]);
                out.push_back(hex[c & 0x0f]);
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> array;
    std::map<std::string, JsonValue> object;

    const JsonValue *Find(const std::string &key) const
    {
        if (type != Type::Object)
            return nullptr;
        const auto it = object.find(key);
        return it == object.end() ? nullptr : &it->second;
    }
};

struct JsonParser {
    const std::string &text;
    size_t pos = 0;
    std::string error;

    void SkipWs()
    {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' ||
                                     text[pos] == '\r'))
            ++pos;
    }

    static void AppendUtf8(std::string &out, uint32_t cp)
    {
        if (cp <= 0x7fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7ffu) {
            out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
        } else {
            out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
        }
    }

    bool ParseString(std::string &out)
    {
        SkipWs();
        if (pos >= text.size() || text[pos] != '"') {
            error = "JSON string expected";
            return false;
        }
        ++pos;
        out.clear();
        while (pos < text.size()) {
            const char ch = text[pos++];
            if (ch == '"')
                return true;
            if (ch == '\\') {
                if (pos >= text.size()) {
                    error = "unterminated JSON escape";
                    return false;
                }
                const char esc = text[pos++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > text.size()) {
                        error = "truncated JSON unicode escape";
                        return false;
                    }
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = text[pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9')
                            cp |= uint32_t(h - '0');
                        else if (h >= 'a' && h <= 'f')
                            cp |= uint32_t(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F')
                            cp |= uint32_t(h - 'A' + 10);
                        else {
                            error = "invalid JSON unicode escape";
                            return false;
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default:
                    error = "invalid JSON escape";
                    return false;
                }
            } else if (static_cast<unsigned char>(ch) < 0x20u) {
                error = "control character in JSON string";
                return false;
            } else {
                out.push_back(ch);
            }
        }
        error = "unterminated JSON string";
        return false;
    }

    bool ParseNumber(double &out)
    {
        SkipWs();
        if (pos >= text.size()) {
            error = "JSON number expected";
            return false;
        }
        const char *start = text.c_str() + pos;
        char *end = nullptr;
        const double value = std::strtod(start, &end);
        if (end == start) {
            error = "JSON number expected";
            return false;
        }
        pos += static_cast<size_t>(end - start);
        if (!std::isfinite(value)) {
            error = "JSON number is not finite";
            return false;
        }
        out = value;
        return true;
    }

    bool ParseValue(JsonValue &out, int depth)
    {
        if (depth > 32) {
            error = "JSON nesting too deep";
            return false;
        }
        SkipWs();
        if (pos >= text.size()) {
            error = "unexpected end of JSON";
            return false;
        }
        const char ch = text[pos];
        if (ch == '{') {
            out.type = JsonValue::Type::Object;
            ++pos;
            SkipWs();
            if (pos < text.size() && text[pos] == '}') {
                ++pos;
                return true;
            }
            for (;;) {
                std::string key;
                if (!ParseString(key))
                    return false;
                SkipWs();
                if (pos >= text.size() || text[pos] != ':') {
                    error = "JSON ':' expected";
                    return false;
                }
                ++pos;
                JsonValue value;
                if (!ParseValue(value, depth + 1))
                    return false;
                out.object[std::move(key)] = std::move(value);
                SkipWs();
                if (pos < text.size() && text[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (pos < text.size() && text[pos] == '}') {
                    ++pos;
                    return true;
                }
                error = "JSON ',' or '}' expected";
                return false;
            }
        }
        if (ch == '[') {
            out.type = JsonValue::Type::Array;
            ++pos;
            SkipWs();
            if (pos < text.size() && text[pos] == ']') {
                ++pos;
                return true;
            }
            for (;;) {
                JsonValue value;
                if (!ParseValue(value, depth + 1))
                    return false;
                out.array.push_back(std::move(value));
                SkipWs();
                if (pos < text.size() && text[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (pos < text.size() && text[pos] == ']') {
                    ++pos;
                    return true;
                }
                error = "JSON ',' or ']' expected";
                return false;
            }
        }
        if (ch == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.string);
        }
        if (text.compare(pos, 4, "true") == 0) {
            out.type = JsonValue::Type::Bool;
            out.boolean = true;
            pos += 4;
            return true;
        }
        if (text.compare(pos, 5, "false") == 0) {
            out.type = JsonValue::Type::Bool;
            out.boolean = false;
            pos += 5;
            return true;
        }
        if (text.compare(pos, 4, "null") == 0) {
            out.type = JsonValue::Type::Null;
            pos += 4;
            return true;
        }
        out.type = JsonValue::Type::Number;
        return ParseNumber(out.number);
    }

    bool Parse(JsonValue &out)
    {
        if (!ParseValue(out, 0))
            return false;
        SkipWs();
        if (pos != text.size()) {
            error = "trailing characters after JSON value";
            return false;
        }
        return true;
    }
};

bool JsonInt(const JsonValue *v, int &out)
{
    if (v == nullptr || v->type != JsonValue::Type::Number)
        return false;
    const double rounded = std::round(v->number);
    if (!std::isfinite(rounded) || std::fabs(v->number - rounded) > 1.0e-6 || rounded < -2147483648.0 ||
        rounded > 2147483647.0)
        return false;
    out = static_cast<int>(rounded);
    return true;
}

bool JsonFloat(const JsonValue *v, float &out)
{
    if (v == nullptr || v->type != JsonValue::Type::Number)
        return false;
    if (!std::isfinite(v->number) || v->number < -3.0e38 || v->number > 3.0e38)
        return false;
    out = static_cast<float>(v->number);
    return std::isfinite(out);
}

void WriteSpellEffectsJson(std::ostream &out, const std::vector<EsmSpellEffect> &effects)
{
    out << "[";
    for (size_t i = 0; i < effects.size(); ++i) {
        const EsmSpellEffect &fx = effects[i];
        if (i != 0)
            out << ", ";
        out << "{\"effect\": " << fx.effectIndex << ", \"skill\": " << static_cast<int>(fx.skill)
            << ", \"attribute\": " << static_cast<int>(fx.attribute) << ", \"range\": " << fx.range
            << ", \"area\": " << fx.area << ", \"duration\": " << fx.duration
            << ", \"magnitudeMin\": " << fx.magnitudeMin << ", \"magnitudeMax\": " << fx.magnitudeMax << "}";
    }
    out << "]";
}

bool ParseSpellEffectsJson(const JsonValue *value, std::vector<EsmSpellEffect> &out)
{
    out.clear();
    if (value == nullptr || value->type != JsonValue::Type::Array)
        return false;
    for (const JsonValue &entry : value->array) {
        if (entry.type != JsonValue::Type::Object)
            return false;
        int effect = -1, skill = -1, attribute = -1, range = 0, area = 0, duration = 0, magMin = 0, magMax = 0;
        if (!JsonInt(entry.Find("effect"), effect) || effect < 0 || effect > 32767 ||
            !JsonInt(entry.Find("skill"), skill) || skill < -128 || skill > 127 ||
            !JsonInt(entry.Find("attribute"), attribute) || attribute < -128 || attribute > 127 ||
            !JsonInt(entry.Find("range"), range) || range < 0 || !JsonInt(entry.Find("area"), area) || area < 0 ||
            !JsonInt(entry.Find("duration"), duration) || duration < 0 ||
            !JsonInt(entry.Find("magnitudeMin"), magMin) || !JsonInt(entry.Find("magnitudeMax"), magMax))
            return false;
        EsmSpellEffect fx;
        fx.effectIndex = static_cast<int16_t>(effect);
        fx.skill = static_cast<int8_t>(skill);
        fx.attribute = static_cast<int8_t>(attribute);
        fx.range = range;
        fx.area = area;
        fx.duration = duration;
        fx.magnitudeMin = magMin;
        fx.magnitudeMax = magMax;
        out.push_back(fx);
    }
    return true;
}

bool WriteFileAtomic(const std::string &path, const std::string &data, std::string *error)
{
    const std::filesystem::path target = std::filesystem::u8path(path);
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out)
            return Fail(error, "cannot open temporary save file '" + temp.u8string() + "'");
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(temp, ec);
            return Fail(error, "failed to write temporary save file '" + temp.u8string() + "'");
        }
    }
#ifdef _WIN32
    const std::wstring tempW = temp.wstring();
    const std::wstring targetW = target.wstring();
    if (!MoveFileExW(tempW.c_str(), targetW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::error_code ec;
        std::filesystem::remove(temp, ec);
        return Fail(error, "failed to atomically replace save file (Win32 error " + std::to_string(code) + ")");
    }
#else
    if (std::rename(temp.string().c_str(), target.string().c_str()) != 0) {
        std::error_code ec;
        std::filesystem::remove(temp, ec);
        return Fail(error, "failed to atomically replace save file '" + path + "'");
    }
#endif
    return true;
}

void EnsureJsonObject(std::map<std::string, JsonValue> &obj, const char *key)
{
    if (obj.find(key) == obj.end()) {
        JsonValue val;
        val.type = JsonValue::Type::Object;
        obj.emplace(key, std::move(val));
    }
}

void EnsureJsonArray(std::map<std::string, JsonValue> &obj, const char *key)
{
    if (obj.find(key) == obj.end()) {
        JsonValue val;
        val.type = JsonValue::Type::Array;
        obj.emplace(key, std::move(val));
    }
}

void EnsureJsonNumber(std::map<std::string, JsonValue> &obj, const char *key, double value)
{
    if (obj.find(key) == obj.end()) {
        JsonValue val;
        val.type = JsonValue::Type::Number;
        val.number = value;
        obj.emplace(key, std::move(val));
    }
}

void MigrateSaveJson(int sourceVersion, JsonValue &root)
{
    if (root.type != JsonValue::Type::Object)
        return;
    if (sourceVersion < 2) {
        // v1 -> v2: stamp schema version and ensure optional v2 containers/scalars
        // exist without altering any existing v1 player/cell/inventory/quest data.
        JsonValue schemaVal;
        schemaVal.type = JsonValue::Type::Number;
        schemaVal.number = static_cast<double>(GameSession::kCurrentSaveSchemaVersion);
        root.object["saveSchemaVersion"] = std::move(schemaVal);

        static const char *const kOptionalObjects[] = {
            "equipment",
            "containerContents",
            "runtimeGlobals",
            "soulGemCharges",
            "merchantGold",
            "toolUses",
            "merchantStocks",
            "dispositions",
            "enchantedItemCharges",
            "enchantedItemMaxCharge",
            "enchantedItemCastCosts",
            "regionForcedWeather",
            "regionWeatherMods",
            "scriptAngles",
            "scriptLocals",
            "refAuxLocals",
            "parity",
        };
        for (const char *key : kOptionalObjects)
            EnsureJsonObject(root.object, key);

        static const char *const kOptionalArrays[] = {
            "journal",
            "defeatedNpcs",
            "collectedPickups",
            "openedContainers",
            "disabledRefs",
            "unlockedRefs",
            "lockedRefs",
            "triggeredTraps",
            "openedDoors",
            "pickpocketedLoot",
            "knownTopics",
            "learnedSpells",
            "npcs",
            "brewedPotions",
            "customSpells",
            "enchantedItems",
            "usedPowers",
            "expelledFactions",
            "stolenItems",
            "activeScripts",
            "npcRuntime",
            "objectScripts",
            "droppedPickups",
        };
        for (const char *key : kOptionalArrays)
            EnsureJsonArray(root.object, key);

        EnsureJsonNumber(root.object, "gold", 0.0);
        EnsureJsonNumber(root.object, "bounty", 0.0);
        EnsureJsonNumber(root.object, "gameDay", 0.0);

        auto parityIt = root.object.find("parity");
        if (parityIt != root.object.end() && parityIt->second.type == JsonValue::Type::Object) {
            static const char *const kParityArrays[] = {
                "readBooks",
                "disarmedTraps",
                "visitedLocations",
            };
            for (const char *key : kParityArrays)
                EnsureJsonArray(parityIt->second.object, key);

            static const char *const kParityObjects[] = {
                "itemConditions",
                "merchantRestockDay",
                "merchantInitialGold",
                "containerOpenDay",
                "enchantedItemTypes",
                "merchantInitialStocks",
            };
            for (const char *key : kParityObjects)
                EnsureJsonObject(parityIt->second.object, key);
        }
    }
    if (sourceVersion < 3) {
        JsonValue schemaVal;
        schemaVal.type = JsonValue::Type::Number;
        schemaVal.number = static_cast<double>(GameSession::kCurrentSaveSchemaVersion);
        root.object["saveSchemaVersion"] = std::move(schemaVal);

        EnsureJsonArray(root.object, "questStates");
        EnsureJsonArray(root.object, "activeScenes");
        EnsureJsonArray(root.object, "sceneLog");
        EnsureJsonArray(root.object, "obScripts");
        EnsureJsonArray(root.object, "dynamicTransforms");
        EnsureJsonObject(root.object, "pexVm");
        EnsureJsonObject(root.object, "spaceship");
    }
}

} // namespace

const char *GenreModeName(GenreMode mode)
{
    switch (mode) {
    case GenreMode::Rpg: return "rpg";
    case GenreMode::Shooter: return "shooter";
    case GenreMode::Hybrid: return "hybrid";
    }
    return "rpg";
}

const char *CompassDirectionName(float yawRadians)
{
    if (!std::isfinite(yawRadians))
        return "N";
    constexpr double kTwoPi = 6.28318530717958647692;
    double norm = std::fmod(static_cast<double>(yawRadians), kTwoPi);
    if (norm < 0.0)
        norm += kTwoPi;
    const int sector = static_cast<int>(std::floor((norm / kTwoPi) * 8.0 + 0.5)) & 7;
    static const char *kDirs[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return kDirs[sector];
}

std::string FormatGameClock(float gameHour)
{
    if (!std::isfinite(gameHour))
        return "08:00";
    double h = std::fmod(static_cast<double>(gameHour), 24.0);
    if (h < 0.0)
        h += 24.0;
    const int totalMinutes = static_cast<int>(std::floor(h * 60.0 + 0.5)) % (24 * 60);
    const int hh = totalMinutes / 60;
    const int mm = totalMinutes % 60;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
    return std::string(buf);
}

GenreMode ParseGenreMode(const std::string &genre)
{
    std::string lower;
    lower.reserve(genre.size());
    for (const char ch : genre)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    if (lower == "shooter")
        return GenreMode::Shooter;
    if (lower == "hybrid")
        return GenreMode::Hybrid;
    return GenreMode::Rpg;
}

const char *WeatherTypeName(WeatherType weather)
{
    switch (weather) {
    case WeatherType::Clear: return "clear";
    case WeatherType::Cloudy: return "cloudy";
    case WeatherType::Foggy: return "foggy";
    case WeatherType::Overcast: return "overcast";
    case WeatherType::Rain: return "rain";
    case WeatherType::Thunder: return "thunder";
    case WeatherType::Ashstorm: return "ashstorm";
    case WeatherType::Snow: return "snow";
    case WeatherType::Blizzard: return "blizzard";
    }
    return "clear";
}

RenderEnvironment ComputeEnvironmentLighting(float gameHour, WeatherType weather)
{
    constexpr float kPi = 3.14159265358979323846f;
    const float hour = NormalizeHour(gameHour);
    const float theta = (hour - 6.0f) / 12.0f * kPi;
    const float elevation = std::sin(theta);
    const float horizon = std::cos(theta);
    const float day = std::clamp((elevation + 0.18f) / 0.42f, 0.0f, 1.0f);
    const float halfDay = std::clamp((elevation + 0.25f) / 0.50f, 0.0f, 1.0f);

    RenderEnvironment env;
    env.sunDirection = Normalize({horizon * 0.75f, elevation, 0.35f});
    env.sunColor = Mix({0.08f, 0.10f, 0.18f}, {1.10f, 1.02f, 0.88f}, day);
    const float sunset = std::clamp(1.0f - std::fabs(elevation) / 0.30f, 0.0f, 1.0f);
    if (elevation > -0.08f)
        env.sunColor = Mix(env.sunColor, {1.02f, 0.45f, 0.20f}, sunset * 0.40f * (1.0f - 0.4f * day));
    env.ambient = Mix({0.06f, 0.08f, 0.15f}, {0.30f, 0.33f, 0.40f}, halfDay);
    env.fogColor = Mix({0.04f, 0.06f, 0.12f}, {0.66f, 0.72f, 0.80f}, halfDay);
    env.skyZenith = Mix({0.01f, 0.02f, 0.06f}, {0.16f, 0.30f, 0.55f}, halfDay);
    env.groundColor = Mix({0.02f, 0.025f, 0.04f}, {0.23f, 0.23f, 0.24f}, halfDay);
    env.waterColor = Mix({0.015f, 0.03f, 0.06f}, {0.13f, 0.34f, 0.42f}, halfDay);
    const float nightScale = 0.25f + 0.75f * halfDay;
    env.cloudCover = 0.08f;

    switch (weather) {
    case WeatherType::Clear:
        break;
    case WeatherType::Cloudy:
        env.cloudCover = 0.55f;
        env.sunColor = Scale(env.sunColor, 0.80f);
        env.ambient = Scale(env.ambient, 0.94f);
        env.fogColor = Mix(env.fogColor, Scale({0.52f, 0.57f, 0.63f}, nightScale), 0.30f);
        env.skyZenith = Scale(env.skyZenith, 0.82f);
        env.fogStart = 8.0f;
        env.fogEnd = 50.0f;
        break;
    case WeatherType::Foggy:
        env.cloudCover = 0.72f;
        env.sunColor = Scale(env.sunColor, 0.58f);
        env.ambient = Scale(env.ambient, 0.86f);
        env.fogColor = Mix(env.fogColor, Scale({0.60f, 0.62f, 0.64f}, nightScale), 0.78f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.42f, 0.46f, 0.50f}, nightScale), 0.55f);
        env.fogStart = 2.0f;
        env.fogEnd = 24.0f;
        break;
    case WeatherType::Overcast:
        env.cloudCover = 0.95f;
        env.sunColor = Scale(env.sunColor, 0.48f);
        env.ambient = Scale(env.ambient, 0.78f);
        env.fogColor = Mix(env.fogColor, Scale({0.42f, 0.45f, 0.50f}, nightScale), 0.72f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.28f, 0.32f, 0.38f}, nightScale), 0.65f);
        env.fogStart = 5.0f;
        env.fogEnd = 36.0f;
        break;
    case WeatherType::Rain:
        env.cloudCover = 0.96f;
        env.sunColor = Scale(env.sunColor, 0.34f);
        env.ambient = Scale(env.ambient, 0.62f);
        env.fogColor = Mix(env.fogColor, Scale({0.26f, 0.32f, 0.40f}, nightScale), 0.78f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.15f, 0.20f, 0.28f}, nightScale), 0.75f);
        env.waterColor = Scale(env.waterColor, 0.75f);
        env.fogStart = 3.0f;
        env.fogEnd = 28.0f;
        env.weatherKind = 1;
        env.weatherIntensity = 0.85f;
        env.weatherColor = {0.58f, 0.66f, 0.78f};
        break;
    case WeatherType::Thunder:
        env.cloudCover = 1.0f;
        env.sunColor = Scale(env.sunColor, 0.22f);
        env.ambient = Scale(env.ambient, 0.48f);
        env.fogColor = Mix(env.fogColor, Scale({0.18f, 0.21f, 0.28f}, nightScale), 0.82f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.08f, 0.10f, 0.16f}, nightScale), 0.85f);
        env.waterColor = Scale(env.waterColor, 0.60f);
        env.fogStart = 2.0f;
        env.fogEnd = 24.0f;
        env.weatherKind = 1;
        env.weatherIntensity = 1.0f;
        env.weatherColor = {0.62f, 0.70f, 0.82f};
        break;
    case WeatherType::Ashstorm:
        env.cloudCover = 0.9f;
        env.sunColor = Mix({0.22f, 0.10f, 0.05f}, {0.86f, 0.42f, 0.20f}, day);
        env.ambient = Mix({0.10f, 0.065f, 0.04f}, {0.38f, 0.22f, 0.12f}, halfDay);
        env.fogColor = Mix({0.09f, 0.05f, 0.03f}, {0.58f, 0.32f, 0.18f}, halfDay);
        env.skyZenith = Mix({0.05f, 0.025f, 0.02f}, {0.24f, 0.12f, 0.07f}, halfDay);
        env.groundColor = Mix({0.05f, 0.03f, 0.02f}, {0.26f, 0.16f, 0.10f}, halfDay);
        env.waterColor = Mix({0.05f, 0.03f, 0.02f}, {0.20f, 0.13f, 0.08f}, halfDay);
        env.fogStart = 1.0f;
        env.fogEnd = 16.0f;
        env.weatherKind = 2;
        env.weatherIntensity = 1.0f;
        env.weatherColor = {0.72f, 0.56f, 0.38f};
        break;
    case WeatherType::Snow:
        env.cloudCover = 0.85f;
        env.sunColor = Scale(env.sunColor, 0.52f);
        env.ambient = Scale(env.ambient, 0.92f);
        env.fogColor = Mix(env.fogColor, Scale({0.68f, 0.74f, 0.82f}, nightScale), 0.70f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.32f, 0.38f, 0.48f}, nightScale), 0.65f);
        env.waterColor = Scale(env.waterColor, 0.70f);
        env.fogStart = 4.0f;
        env.fogEnd = 32.0f;
        env.weatherKind = 3;
        env.weatherIntensity = 0.80f;
        env.weatherColor = {0.82f, 0.88f, 0.95f};
        break;
    case WeatherType::Blizzard:
        env.cloudCover = 1.0f;
        env.sunColor = Scale(env.sunColor, 0.30f);
        env.ambient = Scale(env.ambient, 0.78f);
        env.fogColor = Mix(env.fogColor, Scale({0.62f, 0.68f, 0.76f}, nightScale), 0.88f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.28f, 0.33f, 0.42f}, nightScale), 0.85f);
        env.waterColor = Scale(env.waterColor, 0.55f);
        env.fogStart = 2.0f;
        env.fogEnd = 14.0f;
        env.weatherKind = 4;
        env.weatherIntensity = 1.0f;
        env.weatherColor = {0.86f, 0.91f, 0.97f};
        break;
    }
    env.skyHorizon = env.fogColor;
    return env;
}

struct FilledSoulGem {
    int soul = 0;
    std::string creatureId; // lower-case base CREA editor id trapped in this gem
};

struct ScriptResistProfile {
    float fire = 0.0f;
    float frost = 0.0f;
    float shock = 0.0f;
    float reflect = 0.0f;
    float absorb = 0.0f;
    float magicka = 0.0f;
    float poison = 0.0f;
    float paralysis = 0.0f;
};

struct SkyrimNpcPackage {
    std::string editorId;
    EsmSkyrimPackage data;
};

struct NpcEntry {
    std::string refEditorId;
    std::string baseEditorId;
    std::string name;
    size_t instanceIndex = 0;
    size_t characterIndex = static_cast<size_t>(-1);
    Vec3 lastCharacterPos{};
    bool hasLastCharacterPos = false;
    bool talkedToPlayer = false;
    std::string aiPackage = "None";
    bool exteriorNpc = false;
    NpcAgent agent;
    NpcAgentConfig config;
    bool hasAgent = false;
    Vec3 staticPosition{};
    float health = 100.0f;
    float maxHealth = 100.0f;
    float armorRating = 0.0f;
    float agility = 40.0f;
    float luck = 40.0f;
    float personality = 40.0f;
    float strength = 40.0f;
    float endurance = 40.0f;
    float intelligence = 40.0f;
    float willpower = 40.0f;
    float speed = 40.0f;
    float speechcraft = 5.0f;
    float mercantile = 5.0f;
    float sneak = 5.0f;
    int reputation = 0;
    int fightAi = 30;
    int fleeAi = 30;
    int hello = 30;
    std::vector<std::pair<std::string, int>> initialInventory; // NPCO with LEVI resolved at spawn
    std::array<std::string, 8> sounds; // creature SoundGen paths per event type
    float soundTimer = 2.0f;
    float stepDistance = 0.0f;
    bool stepLeft = true;
    int soulValue = 0;
    bool soulTrapped = false;
    float soulTrapTimer = 0.0f;
    bool disabled = false;
    std::string followRef;
    Vec3 followLastTarget{};
    bool hasFollowTarget = false;
    int level = 1;
    float maxFatigue = 100.0f;
    float fatigue = 100.0f;
    float attackDamage = 6.0f;
    float attackCooldown = 0.0f;
    bool alive = true;
    bool hostile = false;
    bool assaultReported = false;
    bool summoned = false;
    float summonTimer = 0.0f;
    bool aiPackageDone = false;
    std::string activateRef;
    Vec3 packageGoal{};
    bool hasPackageGoal = false;
    ScriptResistProfile resist;
    float attackMin = 0.0f;
    float attackMax = 0.0f;
    Vec3 summonGoal{};
    bool hasSummonGoal = false;
    std::vector<std::string> attackSpells;
    float spellCooldown = 0.0f;
    float magicka = 0.0f;
    float maxMagicka = 0.0f;
    int alarm = 0;
    bool forcedRun = false;
    bool movedAway = false; // PositionCell moved this NPC to another cell
    float knockoutTimer = 0.0f;
    std::vector<RpgActiveEffect> activeEffects;
    std::vector<EsmAiPackage> packages;
    int packageIndex = -1;
    std::vector<SkyrimNpcPackage> skyrimPackages;
    int skyrimPackageIndex = -1;
    int skyrimScheduleStamp = std::numeric_limits<int>::min();
    bool skyrimPackageApplied = false;
    bool projected = false; // interior ref temporarily staged into the loaded exterior window
    Vec3 editorPosition{};
};

// Runtime state that survives cell reloads and saves for a reference id.
struct PersistentNpcState {
    std::string refEditorId;
    std::string baseEditorId;
    float health = -1.0f;
    float maxHealth = -1.0f;
    float magicka = -1.0f;
    float maxMagicka = -1.0f;
    float fatigue = -1.0f;
    float maxFatigue = -1.0f;
    float attackDamage = -1.0f;
    float armorRating = -1.0f;
    bool alive = true;
    bool hostile = false;
    bool talkedToPlayer = false;
    bool disabled = false;
    bool movedAway = false;
    bool aiPackageDone = false;
    std::string aiPackage;
    std::string followRef;
    int alarm = 0;
    bool forcedRun = false;
    Vec3 position{};
    bool hasPosition = false;
    Quat rotation{};
    bool hasRotation = false;
    std::string pendingCell; // normalized cell editorId / display name
    bool hasPendingCell = false;
};

// TES3/OpenMW autocalc NPC attributes and skills from race, class and level.
void PopulateAutocalcNpc(const EsmPlugin &esm, const EsmObject &base, NpcEntry &entry)
{
    const int level = std::max(1, base.npcLevel);
    const int genderOffset = base.female ? 1 : 0;
    const EsmObject *raceObj = esm.FindObjectByEditorId(base.raceEditorId);
    const EsmObject *classObj = esm.FindObjectByEditorId(base.classEditorId);
    const EsmRaceData *race =
        raceObj != nullptr && raceObj->type == "RACE" && raceObj->race.present ? &raceObj->race : nullptr;
    const EsmClassData *cls =
        classObj != nullptr && classObj->type == "CLAS" && classObj->cls.present ? &classObj->cls : nullptr;

    bool isMinor[kRpgSkillCount] = {};
    bool isMajor[kRpgSkillCount] = {};
    if (cls != nullptr) {
        for (int i = 0; i < 5; ++i) {
            const int minor = cls->skills[i][0];
            const int major = cls->skills[i][1];
            if (minor >= 0 && minor < kRpgSkillCount)
                isMinor[minor] = true;
            if (major >= 0 && major < kRpgSkillCount)
                isMajor[major] = true;
        }
    }
    float raceBonus[kRpgSkillCount] = {};
    if (race != nullptr) {
        for (int i = 0; i < 7; ++i) {
            const int skill = race->skillBonusSkill[i];
            if (skill >= 0 && skill < kRpgSkillCount)
                raceBonus[skill] += static_cast<float>(race->skillBonusValue[i]);
        }
    }
    float skills[kRpgSkillCount] = {};
    for (int i = 0; i < kRpgSkillCount; ++i) {
        const bool sameSpec = cls != nullptr && RpgSystem::SkillSpecialization(i) == cls->specialization;
        const float baseValue = 5.0f + (isMinor[i] ? 10.0f : 0.0f) + (isMajor[i] ? 25.0f : 0.0f) + 5.0f +
                                raceBonus[i] + (sameSpec ? 5.0f : 0.0f);
        const float perLevel = (isMinor[i] || isMajor[i] ? 1.0f : 0.1f) + (sameSpec ? 0.5f : 0.0f);
        skills[i] = std::min(100.0f, std::round(baseValue + static_cast<float>(level - 1) * perLevel));
    }
    float attributes[kRpgAttributeCount] = {};
    for (int i = 0; i < kRpgAttributeCount; ++i) {
        float baseAttr = 40.0f;
        if (race != nullptr) {
            const int32_t value = race->attributes[i * 2 + genderOffset];
            if (value > 0)
                baseAttr = static_cast<float>(value);
        }
        if (cls != nullptr) {
            for (int a = 0; a < 2; ++a) {
                if (cls->attributes[a] == i)
                    baseAttr += 10.0f;
            }
        }
        float modifierSum = 0.0f;
        for (int s = 0; s < kRpgSkillCount; ++s) {
            if (RpgSystem::SkillGoverningAttribute(s) != i)
                continue;
            float add = 0.2f;
            if (isMinor[s])
                add = 0.5f;
            if (isMajor[s])
                add = 1.0f;
            modifierSum += add;
        }
        attributes[i] = std::min(100.0f, std::round(baseAttr + static_cast<float>(level - 1) * modifierSum));
    }
    entry.personality = attributes[RpgAttrPersonality];
    entry.luck = attributes[RpgAttrLuck];
    entry.agility = attributes[RpgAttrAgility];
    entry.strength = attributes[RpgAttrStrength];
    entry.endurance = attributes[RpgAttrEndurance];
    entry.intelligence = attributes[RpgAttrIntelligence];
    entry.willpower = attributes[RpgAttrWillpower];
    entry.speed = attributes[RpgAttrSpeed];
    entry.speechcraft = skills[RpgSkillSpeechcraft];
    entry.mercantile = skills[RpgSkillMercantile];
    entry.sneak = skills[RpgSkillSneak];
    // Armor rating from resolved inventory using each piece's own armor skill
    // (light/medium/heavy chosen from item weight against the GMST thresholds).
    entry.armorRating = 0.0f;
    for (const auto &invItem : entry.initialInventory) {
        if (invItem.second <= 0)
            continue;
        const EsmObject *armorObj = esm.FindObjectByEditorId(invItem.first);
        if (armorObj == nullptr || armorObj->type != "ARMO" || !armorObj->armor.present)
            continue;
        const int armorSkillIndex = RpgSystem::ArmorSkillForItem(esm, armorObj->armor);
        entry.armorRating += RpgSystem::ArmorRatingFromItem(armorObj->armor, skills[armorSkillIndex]) *
                             RpgSystem::ArmorRatingWeightForSlot(armorObj->armor.type);
    }
    if (cls != nullptr) {
        // OpenMW autoCalculateAttributes initial health: 0.5*(Strength+Endurance) + class multiplier*(level-1).
        int multiplier = 3;
        if (cls->specialization == 0)
            multiplier += 2; // Combat
        else if (cls->specialization == 2)
            multiplier += 1; // Stealth (Magic=1)
        if (cls->attributes[0] == RpgAttrEndurance || cls->attributes[1] == RpgAttrEndurance)
            multiplier += 1;
        entry.maxHealth = std::max(1.0f, std::floor(0.5f * (entry.strength + entry.endurance)) +
                                             static_cast<float>(multiplier * (level - 1)));
        // Auto-equip the strongest resolved weapon from NPCO/LEVI inventory.
        float bestWeaponDamage = 0.0f;
        for (const auto &item : entry.initialInventory) {
            if (item.second <= 0)
                continue;
            const EsmObject *obj = esm.FindObjectByEditorId(item.first);
            if (obj == nullptr || obj->type != "WEAP" || !obj->weapon.present)
                continue;
            const float damage = std::max({RpgSystem::WeaponDamage(obj->weapon, 0, 1.0f, entry.strength),
                                           RpgSystem::WeaponDamage(obj->weapon, 1, 1.0f, entry.strength),
                                           RpgSystem::WeaponDamage(obj->weapon, 2, 1.0f, entry.strength)});
            bestWeaponDamage = std::max(bestWeaponDamage, damage);
        }
        if (bestWeaponDamage > 0.0f)
            entry.attackDamage = bestWeaponDamage;
    }
    if (base.aiData.present) {
        entry.fightAi = base.aiData.fight;
        entry.fleeAi = base.aiData.flee;
        entry.hello = base.aiData.hello;
        entry.alarm = base.aiData.alarm;
    }
}

Vec3 NpcPosition(const NpcEntry &entry)
{
    return entry.hasAgent ? entry.agent.Position() : entry.staticPosition;
}

NpcAgentState NpcState(const NpcEntry &entry)
{
    return entry.hasAgent ? entry.agent.State() : NpcAgentState::Patrol;
}

float NpcBaseAttributeValue(const NpcEntry &npc, int attribute)
{
    switch (attribute) {
    case RpgAttrStrength: return npc.strength;
    case RpgAttrIntelligence: return npc.intelligence;
    case RpgAttrWillpower: return npc.willpower;
    case RpgAttrAgility: return npc.agility;
    case RpgAttrSpeed: return npc.speed;
    case RpgAttrEndurance: return npc.endurance;
    case RpgAttrPersonality: return npc.personality;
    case RpgAttrLuck: return npc.luck;
    default: return 0.0f;
    }
}

struct GameSession::Impl {
    GameSession *owner = nullptr;
    std::string gameJsonPath;
    GameWorldLoadOptions loadOptions;
    std::string cellEditorId;
    std::unique_ptr<GameWorld> world;
    GenreMode genre = GenreMode::Rpg;
    uint64_t worldRevision = 0;

    NavMesh navMesh;
    std::unordered_map<int, const EsmObject *> weatherRecordCache;
    bool weatherRecordCacheValid = false;
    const EsmPlugin *weatherRecordCacheEsm = nullptr;
    uint32_t selectedWeatherFormId = 0;
    std::vector<NpcEntry> npcs;
    std::vector<NpcSnapshot> npcSnapshots;
    std::unordered_map<uint32_t, size_t> bodyToNpc;
    std::unordered_map<std::string, size_t> npcByRef;

    std::unordered_map<std::string, std::string> itemTypes;
    std::map<std::string, std::map<std::string, int>> inventory;
    std::map<std::string, std::string> equipment;
    std::map<std::string, int> questStages;
    std::vector<JournalEntry> journalEntries;
    std::vector<std::string> knownTopics;
    int playerGold = 0;
    int bounty = 0;
    std::map<std::string, std::map<std::string, int>> containerContents;
    ContainerPanel openContainer;
    std::map<std::string, std::map<std::string, int>> merchantStocks;
    std::map<std::string, int> merchantGold;
    int dialogueServices = 0;
    std::vector<std::string> dialogueTravelNames;
    std::vector<EsmTransportDest> dialogueTravelDests;
    DialogueSystem dialogueSystem;
    std::set<std::string> defeatedNpcs;
    std::set<std::string> collectedPickups;
    std::set<std::string> openedContainers;
    std::set<std::string> disabledRefs;
    std::set<std::string> unlockedRefs;
    std::set<std::string> lockedRefs;
    std::set<std::string> triggeredTraps;
    std::set<std::string> disarmedTraps;
    std::set<std::string> openedDoors;
    std::map<std::string, int> toolUses;
    bool sneaking = false;
    std::map<std::string, int> npcDispositions;
    std::set<std::string> pickpocketedLoot;
    std::set<std::string> stolenItems; // lower-case item ids confiscated on jail
    std::set<std::string> readBooks;   // item ids of skill books already read
    std::map<std::string, int> itemConditions; // item id -> current condition
    std::map<std::string, int> merchantRestockDay;
    std::map<std::string, std::map<std::string, int>> merchantInitialStocks;
    std::map<std::string, int> merchantInitialGold;
    std::map<std::string, int> containerOpenDay;
    std::map<std::string, int> enchantedItemTypes;
    std::map<std::string, float> boundItems;
    bool drownWarned = false;
    std::string lastBookText;
    bool isVampire = false;
    int vampireStage = 0;
    float vampirismDays = 0.0f;
    int vampireLastDay = 0;
    struct MarkedLocation {
        bool valid = false;
        std::string cellId;
        bool exterior = false;
        int32_t gridX = 0, gridY = 0;
        Vec3 position{}; // engine coordinates
        float yaw = 0.0f;
    } markedLocation;
    std::map<std::pair<int32_t, int32_t>, std::string> visitedLocations; // exterior grid -> cell name
    float breathRemaining = GameSession::kBreathSeconds;
    bool wasOnGround = true;
    bool airborne = false;
    float fallPeakY = 0.0f;
    bool hasSafePlayerPos = false;
    Vec3 lastSafePlayerPos{};
    std::map<std::string, std::vector<EsmSpellEffect>> customPotionEffects;
    std::map<std::string, std::string> customItemNames;
    std::map<std::string, EsmObject> customSpells;
    std::map<std::string, std::vector<EsmSpellEffect>> enchantedItems;
    std::map<std::string, int> enchantedItemCharges;
    std::map<std::string, int> enchantedItemMaxCharge;
    std::map<std::string, int> enchantedItemCastCosts;
    int brewedPotionSerial = 0;
    int customSpellSerial = 0;
    struct DroppedPickup {
        std::string itemId;
        std::string refEditorId;
        Vec3 position{};
        bool exterior = false;
        int32_t gridX = 0;
        int32_t gridY = 0;
        std::string cellEditorId;
    };
    std::vector<DroppedPickup> droppedPickups;
    struct PendingDoor {
        bool active = false;
        std::string refEditorId;
        float timer = 0.0f;
    };
    PendingDoor pendingDoor;
    struct PendingCellTravel {
        bool active = false;
        std::string cellName;
        Vec3 position{}; // engine coordinates
        float yaw = 0.0f;
        bool exterior = false;
        int32_t gridX = 0, gridY = 0;
    };
    PendingCellTravel pendingCellTravel;
    bool inUpdate = false;
    int scriptDepth = 0;
    std::set<std::string> activeScripts;
    std::map<std::string, std::map<std::string, double>> scriptLocals;
    struct ObjectScriptInstance {
        std::string scriptId;    // lower-case script record id
        std::string refEditorId; // owning reference
        std::map<std::string, double> locals;
        std::map<std::string, double> events;
        bool active = true;
    };
    std::map<std::string, ObjectScriptInstance> objectScripts;
    std::map<std::string, PersistentNpcState> persistentNpcs; // key = lower-case ref id
    std::map<std::string, double> runtimeGlobals;
    std::map<std::string, double> refAuxLocals; // ref.local values for scripts/references without active GEE
    std::map<std::string, std::vector<FilledSoulGem>> soulGemCharges; // lower item id -> filled gems
    std::map<std::string, std::array<double, 3>> scriptAngles; // per-ref x/y/z game degrees
    std::map<std::string, std::array<int, 8>> regionWeatherMods; // lower region id/name -> ModRegion weights
    std::map<std::string, WeatherType> regionForcedWeather;     // lower region id/name -> ChangeWeather
    std::set<std::string> expelledFactions;                     // lower faction ids
    std::set<std::string> usedPowers;                           // lower spell ids used today
    int gameDay = 0;                                            // monotonic game day for daily powers
    int lastLoadedSaveSchemaVersion = 0;                        // schema version of last successfully loaded save
    std::map<std::string, float> playingSounds;                 // lower sound id -> seconds remaining
    std::set<std::string> unsupportedScriptCommands;            // commands the dispatcher rejected
    float fadeAlpha = 0.0f;
    float fadeTarget = 0.0f;
    float fadeRate = 1.0f;
    float blockTimer = 0.0f;
    float blockCooldown = 0.0f;
    bool suppressEquipEvents = false;
    Vec3 lastStaminaPos{};
    bool hasLastStaminaPos = false;
    float staminaIdleTimer = 0.0f;
    float lastAttackTime = -100.0f;
    bool lastSoundLoop = false;
    float scriptTickTimer = 0.0f;
    double scriptSecondsPassed = 0.0;
    bool dispatchingObjectEvent = false;
    std::string pendingSound;
    struct PendingSoundEvent {
        std::string path;
        Vec3 position{};
        float volume = 1.0f;
        bool relative = false;
    };
    std::vector<PendingSoundEvent> pendingSoundEvents;
    std::vector<VfxEvent> pendingVfx;
    uint32_t soundSequence = 0;
    std::map<std::pair<std::string, int>, std::string> soundGenCache;
    struct DoorMotion {
        size_t instanceIndex = 0;
        Quat baseRotation{};
        float angle = 0.0f;
        float targetAngle = 0.0f;
    };
    std::unordered_map<std::string, DoorMotion> doorMotions;
    std::vector<std::string> learnedSpells;
    float gameHour = 9.0f;
    float timeScale = 60.0f;
    WeatherType weather = WeatherType::Clear;
    WeatherType previousWeather = WeatherType::Clear;
    float weatherTransition = 1.0f;
    bool weatherManual = false;
    bool restMenuRequested = false;
    bool restEnabled = false;
    bool playerMovementEnabled = true;
    bool playerFightingEnabled = true;
    bool playerMagicEnabled = true;
    bool playerLookingEnabled = true;
    bool playerJumpingEnabled = true;
    bool teleportingEnabled = true;
    bool playerViewSwitchEnabled = true;
    bool vanityModeEnabled = true;
    bool levitationEnabled = true;
    bool isWerewolf = false;
    int werewolfKills = 0;
    std::map<std::string, int> npcFactionRanks;
    std::map<std::string, int> factionReputation;
    std::map<std::pair<std::string, std::string>, int> factionReactions;
    bool moonRed = false;
    bool playerForceRun = false;
    float playerScale = 1.0f;
    uint64_t navMeshBakeSerial = 0;
    bool haveHumanWerewolfState = false;
    std::array<float, kRpgAttributeCount> humanAttributes{};
    std::array<float, kRpgSkillCount> humanSkills{};
    std::array<float, 144> humanBaseEffectMagnitude{};
    float humanHealth = 100.0f;
    float humanMaxHealth = 100.0f;
    float humanMagicka = 0.0f;
    float humanMaxMagicka = 0.0f;
    float humanStamina = 100.0f;
    float humanMaxStamina = 100.0f;
    float lastUpdateDelta = 1.0f / 60.0f;
    ChargenMenu chargenMenu = ChargenMenu::None;
    bool inventoryMenuEnabled = true;
    bool mapMenuEnabled = true;
    bool magicMenuEnabled = true;
    bool uiMenuOpen = false;
    bool fastScriptTimers = false;
    float sayRemaining = 0.0f;
    bool modalMessageOpen = false;
    std::string modalMessage;

    PlayerStats stats;
    RpgCharacter rpg;
    bool rpgRules = false;
    std::string activeSpellId;
    std::vector<std::string> spellbook;
    mutable uint32_t rngState = 0x9E3779B9u;
    mutable uint32_t dialogueRngState = 0x9E3779B9u;
    DialogueState dialogue;
    std::vector<std::string> notifications;
    std::string lastMessage;

    float yaw = 0.0f;
    float pitch = 0.0f;

    int magazineSize = GameSession::kDefaultMagazineSize;
    int magazineAmmo = GameSession::kDefaultMagazineSize;
    bool reloading = false;
    float reloadTimer = 0.0f;
    float recoilOffset = 0.0f;
    float hitMarkerTimer = 0.0f;
    float meleeCooldown = 0.0f;

    struct ActiveSceneActionState {
        size_t actionIndex = 0;
        bool started = false;
        bool completed = false;
        float remainingSeconds = 0.0f;
        float packageElapsed = 0.0f;
        bool waitForPackageDone = false;
        std::string resolvedActorRef;
    };
    struct ActiveSceneState {
        bool active = false;
        EsmScene scene;
        uint32_t currentPhase = 0;
        size_t actionsCompleted = 0;
        std::vector<ActiveSceneActionState> actionStates;
        std::vector<std::string> log;
    };
    std::vector<ActiveSceneState> activeScenes;
    std::vector<std::string> sceneHistoryLog;
    ActiveSceneState *PrimaryScene(bool preferActive = true);
    const ActiveSceneState *PrimaryScene(bool preferActive = true) const;
    void SeedQuestAliases(const EsmObject &questObj);
    std::string ResolveSceneActorRef(const ActiveSceneState &sc, uint32_t aliasId) const;
    bool ExecuteVmadChain(const EsmVmAd &vmad, const std::string &questKey, const std::string &fallbackLabel,
                          int stageFilter = -1, const std::string &speakerRef = std::string(),
                          std::string *errorOut = nullptr);
    void DispatchSceneAction(ActiveSceneState &sc, size_t actionIndex);
    bool TickSceneAction(ActiveSceneState &sc, size_t actionIndex, float deltaSeconds);
    bool swimming = false;

    void RefreshItemTypes();
    void RefreshSpellbook();
    bool HasRealSpellSourcing() const;
    std::vector<std::string> ComputeIdentitySpells() const;
    void RefreshTimeScale();
    void RefreshWeatherFromRegion(bool force);
    void InitRpgForWorld();
    void SyncDerivedStats(bool refill);
    RpgVitals ReadVitals() const;
    void WriteVitals(const RpgVitals &vitals);
    const EsmObject *ActiveSpellObject() const;
    const EsmObject *ResolveItemEnchantment(const std::string &itemId) const;
    void EnsureEnchantedItemState(const std::string &itemId);
    void RemoveEffectsBySourcePrefix(const std::string &prefix);
    void SyncConstantEnchantments();
    void SyncIdentityAbilities();
    bool CastSpellObject(const EsmObject &spell, std::string *error);
    float SpellCastChance(const EsmObject &spell) const;
    bool HandleSelfUtilityEffects(const std::vector<EsmSpellEffect> &effects, std::string *error);
    bool PlayerCastSpellEffects(const std::string &label, const std::vector<EsmSpellEffect> &effects,
                                std::string *error);
    void OnPlayerStrikeEnchantment(size_t npcIndex);
    void ApplyArmorStrikeEnchantment();
    void DamageEquippedCondition(const std::string &slot, int amount = 1);
    void ApplyBoundItems(const std::vector<EsmSpellEffect> &effects);
    void UpdateBoundItems(float deltaSeconds);
    void AdvanceVampirismDays(float days);
    void UpdateNpcPackageSchedule(NpcEntry &npc);
    void UpdateSkyrimNpcPackageSchedule(NpcEntry &npc);
    bool LoadSkyrimNpcPackages(const EsmObject &base, std::vector<SkyrimNpcPackage> &out) const;
    bool IsEsmCellLoaded(uint32_t cellFormId) const;
    void ProjectInteriorSkyrimNpcs();
    void UpdateRestock();
    void UpdateVampireAndHazards(float deltaSeconds);
    const EsmObject *FindMagicEffect(int effectIndex) const;
    const EsmObject *FindScriptObject(const std::string &scriptId) const;
    NpcEntry *ActiveDialogueNpc();
    int DialogueDispositionFor(const NpcEntry &npc) const;
    void ApplyDisposition(const std::string &refEditorId, int disposition);
    void PickDefaultSpell();
    int AddSkillUseInternal(int skillIndex, float amount);
    const EsmRef *FindActiveRef(const std::string &refEditorId) const;
    bool HasWitness(Vec3 position, float radius, int excludeNpcIndex = -1) const;
    float PlayerArmorRating() const;
    void ApplyPlayerDamage(float damage);
    bool ConsumeEnchantedItemCharge(const std::string &itemId);
    bool SpawnDynamicActor(const EsmObject &base, const Vec3 &enginePosition, bool hostile, bool summoned,
                           float summonDuration);
    uint32_t dynamicActorSerial = 0;
    void ShowModalMessage(const std::string &text);
    void ApplyDiseaseSpell(const EsmObject &spell);
    void RemoveEffectsBySource(const std::string &sourceLower);
    void ApplyCuresFromEffects(const std::vector<EsmSpellEffect> &effects);
    bool NpcHasEffect(const NpcEntry &npc, int effectIndex) const;
    float NpcEffectMagnitude(const NpcEntry &npc, int effectIndex) const;
    float NpcEffectiveAttribute(const NpcEntry &npc, int attribute) const;
    float NpcEvasion(const NpcEntry &npc) const;
    float NpcEffectiveAttackDamage(const NpcEntry &npc) const;
    void ScaleEffectsForNpcResist(const NpcEntry &npc, const std::vector<EsmSpellEffect> &effects,
                                  std::vector<EsmSpellEffect> &out) const;
    void ApplySpellEffectsToNpc(NpcEntry &npc, const std::vector<EsmSpellEffect> &effects,
                                const std::string &sourceSpell);
    void TickNpcEffects(NpcEntry &npc, float deltaSeconds);
    void SetWerewolfInternal(bool wolf);
    void ApplyWerewolfAcrobaticsInternal();
    void RebuildScaledInstanceBody(GameInstance &inst, size_t instanceIndex);
    void HurtCollidingActorsInternal(const std::string &sourceRef, float damageRate, bool standingOnly = false);
    bool SetScriptPositionAxis(const std::string &refEditorId, const std::string &axis, double value, bool relative);
    ScriptResistProfile BuildResistProfile(const EsmObject &base) const;
    void BuildAttackSpells(const EsmObject &base, std::vector<std::string> &out) const;
    uint32_t npcSpellSerial = 0;
    bool TryInfectFromNpcBaseInternal(const std::string &baseEditorId);
    bool HasCorprusInternal() const;
    void DespawnSummonedNpcs();
    float corprusDays = 0.0f;
    int CountDiseaseSpells(int spellType) const;
    int CountItem(const std::string &itemId) const;
    float GameSettingFloat(const char *name, float fallback) const;
    int GameSettingInt(const char *name, int fallback) const;
    struct PersuasionRatings {
        float rating1 = 0.0f;
        float rating2 = 0.0f;
        float rating3 = 0.0f;
    };
    float PlayerFatigueTerm() const;
    float NpcFatigueTerm(const NpcEntry &npc) const;
    int NextRoll0To99();
    PersuasionRatings ComputePersuasionRatings(bool isPlayer, float fatigueTerm, float personality, float luck,
                                               int reputation, int level, float speechcraft,
                                               float mercantile) const;
    bool PersuasionChange(NpcEntry &npc, int type, bool &success, int &tempChange, int &permChange);
    bool HasLockpick() const;
    bool FindBestLockpick(std::string &itemId, float &quality, int &remainingUses);
    bool ConsumeLockpickUse(const std::string &itemId);
    bool CheckLocked(const EsmRef &ref, const std::string &name, std::string &message);
    void TriggerTrap(const EsmRef &ref);
    void ConfigureScriptHost(MwScriptHost &host, const std::string &selfRef = std::string(),
                             std::map<std::string, double> *events = nullptr);
    bool GetGlobalValue(const std::string &name, double &out) const;
    bool SetGlobalValue(const std::string &name, double value);
    bool ExecuteScriptCommand(const std::string &selfRef, const std::string &target,
                              const std::string &command, const std::vector<std::string> &args);
    void QueueVoiceSound(const std::string &soundPath);
    std::string ResolveSoundGenPath(const std::string &creatureEditorId, int type);
    void QueueNpcSound(const NpcEntry &npc, int type, float volume);
    bool IsSoulGemItemId(const std::string &itemId) const;
    int SoulGemCapacity(const std::string &itemId) const;
    bool TryFillSoulGem(int soulValue, const std::string &creatureEditorId);
    void SetRefEnabledInternal(const std::string &refEditorId, bool enabled);
    void ReapplyDisabledRefs();
    bool ScriptTargetPosition(const std::string &refEditorId, bool position, double &x, double &y, double &z) const;
    bool SetScriptAngle(const std::string &refEditorId, const std::string &axis, double degrees, bool relative);
    bool ScriptHasSpell(const std::string &spellId) const;
    void EnsureObjectScript(const std::string &refEditorId, const std::string &scriptId,
                            bool markCellChanged = false);
    void SyncObjectScripts();
    bool IsActiveObjectRef(const std::string &refEditorId) const;
    bool RunObjectScript(const std::string &key);
    bool StopObjectScript(const std::string &refEditorId, const std::string &scriptId);
    void TriggerObjectEvent(const std::string &refEditorId, const std::string &eventName);
    void CaptureNpcRuntimeState();
    PersistentNpcState &PersistentNpc(const std::string &refEditorId);
    bool CellNameMatches(const std::string &cellName) const;
    bool ProcessPendingCellTravel(std::string *error);
    void FlushPendingCellTravel();
    void RecordPlayedSound(const std::string &id, float seconds, bool loop);
    void AddObjectScriptEvent(const std::string &refEditorId, const std::string &eventName);
    std::string ItemScriptRef(const std::string &itemId) const;
    void TriggerItemEvent(const std::string &itemId, const std::string &eventName);
    int GetGlobalIntInternal(const std::string &name) const;
    double GetDistanceInternal(const std::string &selfRef, const std::string &targetRef) const;
    bool StartScriptInternal(const std::string &scriptId, std::string *error);
    bool StopScriptInternal(const std::string &scriptId);
    bool RunActiveScript(const std::string &scriptId);
    void TickScripts(float deltaSeconds);
    bool SetDoorOpen(const std::string &refEditorId, bool open, bool instant);
    void ApplyDoorPose(const std::string &refEditorId);
    void UpdateDoors(float deltaSeconds);
    void UpdatePendingDoor(float deltaSeconds);
    void RestoreOpenedDoors();
    bool MatchesDroppedPickupCell(const DroppedPickup &entry) const;
    void RestoreDroppedPickups();
    const EsmObject *CurrentDialogueBase() const;
    void EnsureMerchantState(const std::string &refEditorId, const EsmObject *base);
    BarterContext MakeBarterContext(const EsmObject *base) const;
    void NormalizeLoadedEquipment();
    void UpdateSwimming();
    const EsmCell *ActiveEsmCell() const;
    DialogueActor MakeDialogueActor(const NpcEntry &npc) const;
    DialogueWorldState MakeDialogueWorldState(const NpcEntry *npc) const;
    SkyrimConditionContext MakeSkyrimConditionContext(const NpcEntry *npc,
                                                      const EsmObject *baseOverride = nullptr);
    mutable const EsmPlugin *cachedGlobalsEsm = nullptr;
    mutable std::map<std::string, double> cachedEsmGlobals;
    void AddKnownTopic(const std::string &topic);
    bool ApplyJournalStage(const std::string &id, int stage);
    void RunDialogueScript(const std::string &script);
    bool ExecuteDialogueFragment(const EsmDialogueInfo &info);
    uint64_t dialogueFragmentExecutions = 0;
    uint64_t dialogueFragmentFailures = 0;
    std::string lastDialogueFragmentError;
    bool BuildNavMesh(std::string *error);
    bool InitNpcs(std::string *error);
    bool LoadCell(const std::string &cellId, std::string *error, bool exterior = false, int32_t gridX = 0,
                  int32_t gridY = 0);
    void SyncNpcSnapshots();
    bool DamageNpc(size_t index, float damage, Vec3 hitDirection = {});
    void SpawnNpcRagdoll(size_t index, Vec3 hitDirection);
    struct QuestObjectiveState {
        bool displayed = false;
        bool completed = false;
        bool failed = false;
    };
    struct QuestRuntimeState {
        bool running = false;
        bool completed = false;
        bool active = false;
        int currentStage = 0;
        std::set<int> completedStages;
        std::map<int, QuestObjectiveState> objectives;
        std::map<std::string, std::string> aliases;
    };
    struct ActorScriptState {
        std::map<std::string, float> customAvs;
        std::map<std::string, float> customBaseAvs;
        std::map<std::string, int> factions;
        std::map<std::string, int> relationships;
        bool ghost = false;
        bool alerted = false;
        bool unconscious = false;
        bool restrained = false;
        bool weaponDrawn = false;
        std::string combatTarget;
    };
    std::map<std::string, QuestRuntimeState> questStates;
    std::map<std::string, ActorScriptState> actorScriptStates;
    std::map<std::string, int> gameStats;
    bool fastTravelEnabled = true;
    bool playerControlsDisabled = false;
    bool firstPersonForced = false;
    std::unique_ptr<PexVm> persistentPexVm;
    std::map<std::string, ObScriptInstance> obScriptInstances;
    void SeedObScriptsForLoadedWorld();
    ObScriptHost MakeObScriptHost();
    void TryRunRefObScript(const std::string &refEditorId, const std::string &baseEditorId,
                           const std::string &block, const std::string &actionRef);

    bool HasClearLineToNpc(Vec3 origin, Vec3 target, size_t npcIndex) const;
    NpcEntry *FindNpcByAnyKey(const std::string &key);
    const NpcEntry *FindNpcByAnyKey(const std::string &key) const;
    const EsmObject *FindEsmObjectByKey(const std::string &key) const;
    std::string CanonicalActorKey(const std::string &actorRef) const;
    float ReadActorValue(const std::string &actorRef, const std::string &avName, bool baseOnly = false) const;
    void WriteActorValue(const std::string &actorRef, const std::string &avName, float value, bool isMod,
                         bool setBase = false);
    PexVm &EnsurePersistentPexVm();
    PexValue DispatchPapyrusNative(const std::string &scriptName, const std::string &methodName,
                                   const PexValue &selfEval, const std::vector<PexValue> &args);
    bool FindDoorTarget(const std::string &doorRefEditorId, std::string &targetCell, Vec3 &targetPos,
                        float &targetYaw, bool &targetExterior, int32_t &targetGridX, int32_t &targetGridY,
                        std::string *error) const;
};

const EsmCell *GameSession::Impl::ActiveEsmCell() const
{
    if (!world)
        return nullptr;
    if (world->cell.exterior)
        return world->esm.FindExteriorCell(world->exteriorWorldspaceFormId, world->cell.gridX, world->cell.gridY);
    return world->esm.FindCell(cellEditorId);
}

void GameSession::Impl::UpdateSwimming()
{
    if (!world || !world->player.IsValid()) {
        swimming = false;
        return;
    }
    const CharacterState st = world->physics.GetCharacterState(world->player);
    const bool water = world->cell.exterior && world->hasWater;
    const float surface = world->waterLevel;
    const bool levitating = RpgSystem::LevitateMagnitude(rpg) > 0.0f;
    if (levitating || RpgSystem::WaterWalking(rpg)) {
        // Levitation and water walking hold the character at the water surface.
        swimming = false;
        world->physics.SetCharacterSwimming(world->player, false);
        if (water && st.position.y < surface + 0.02f) {
            Vec3 elevated = st.position;
            elevated.y = surface + 0.02f;
            world->physics.SetCharacterPosition(world->player, elevated);
        }
        return;
    }
    if (!water) {
        swimming = false;
    } else if (!swimming) {
        if (st.position.y < surface - 0.05f)
            swimming = true;
    } else if (st.position.y > surface + 0.15f) {
        swimming = false;
    }
    world->physics.SetCharacterSwimming(world->player, swimming, surface);
}

DialogueActor GameSession::Impl::MakeDialogueActor(const NpcEntry &npc) const
{
    DialogueActor actor;
    actor.refEditorId = npc.refEditorId;
    actor.baseEditorId = npc.baseEditorId;
    actor.name = npc.name;
    if (world != nullptr) {
        const EsmObject *base = world->esm.FindObjectByEditorId(npc.baseEditorId);
        if (base != nullptr) {
            actor.baseEditorId = base->editorId;
            actor.baseFormId = base->formId;
            if (!base->raceEditorId.empty())
                actor.raceEditorId = base->raceEditorId;
            if (base->type == "NPC_" && base->skyrimNpc.present && base->skyrimNpc.raceFormId != 0) {
                const EsmObject *race = world->esm.FindObject(base->skyrimNpc.raceFormId);
                if (race != nullptr) {
                    actor.raceFormId = race->formId;
                    actor.raceEditorId = race->editorId;
                }
            }
            actor.classEditorId = base->classEditorId;
            actor.factionEditorId = base->factionEditorId;
            actor.scriptEditorId = base->scriptEditorId;
            actor.female = base->female;
            const auto dispIt = npcDispositions.find(npc.refEditorId);
            actor.disposition = dispIt != npcDispositions.end()
                                    ? dispIt->second
                                    : (base->npcDisposition >= 0 ? base->npcDisposition : 50);
            actor.rank = base->npcRank;
            actor.level = std::max(1, base->npcLevel);
            if (base->aiData.present) {
                actor.hello = base->aiData.hello;
                actor.fight = base->aiData.fight;
                actor.alarm = base->aiData.alarm;
                actor.flee = base->aiData.flee;
            }
        }
        actor.healthPercent =
            npc.maxHealth > 0.0f ? static_cast<int>(100.0f * npc.health / npc.maxHealth) : 0;
        actor.hostile = npc.hostile;
    }
    return actor;
}

DialogueWorldState GameSession::Impl::MakeDialogueWorldState(const NpcEntry *npc) const
{
    DialogueWorldState state;
    state.esm = world != nullptr ? &world->esm : nullptr;
    if (world != nullptr) {
        state.activeCellName = world->cell.name;
        state.activeCellEditorId = world->cell.editorId;
        state.playerRace = RpgSystem::RaceDisplayName(world->esm, rpg.raceId);
        state.playerRaceId = rpg.raceId;
        state.playerClass = RpgSystem::ClassDisplayName(world->esm, rpg.classId);
    } else {
        state.playerRace = rpg.raceId;
        state.playerRaceId = rpg.raceId;
        state.playerClass = rpg.classId;
    }
    state.playerName = "Outlander";
    state.playerFemale = rpg.female;
    state.playerFaction = rpg.factionId;
    state.playerFactionRank = rpg.factionRank;
    if (!rpg.factionId.empty() && world != nullptr) {
        const EsmObject *fact = world->esm.FindObjectByEditorId(rpg.factionId);
        if (fact != nullptr && fact->type == "FACT" && fact->faction.present) {
            auto rankName = [&](int index) -> std::string {
                return index >= 0 && index < static_cast<int>(fact->faction.rankNames.size())
                           ? fact->faction.rankNames[static_cast<size_t>(index)]
                           : std::string();
            };
            state.playerFactionRankName = rankName(rpg.factionRank);
            state.playerNextRankName = rankName(rpg.factionRank + 1);
        }
    }
    state.playerReputation = rpg.reputation;
    state.playerLevel = stats.level;
    state.playerHealth = static_cast<int>(std::lround(stats.health));
    state.playerHealthPercent =
        stats.maxHealth > 0.0f ? static_cast<int>(100.0f * stats.health / stats.maxHealth) : 0;
    state.playerMagicka = static_cast<int>(stats.magicka);
    state.playerFatigue = static_cast<int>(stats.stamina);
    state.talkedToPlayer = npc != nullptr && npc->talkedToPlayer;
    state.playerCrimeLevel = bounty;
    state.expelledFactions = expelledFactions;
    state.playerWerewolf = isWerewolf ? 1 : 0;
    state.playerCommonDisease = CountDiseaseSpells(3) > 0 ? 1 : 0;
    state.playerBlightDisease = CountDiseaseSpells(2) > 0 ? 1 : 0;
    state.playerCorprus = HasCorprusInternal() ? 1 : 0;
    for (int i = 0; i < kRpgAttributeCount; ++i)
        state.playerAttributes[static_cast<size_t>(i)] = RpgSystem::EffectiveAttribute(rpg, i);
    for (int i = 0; i < kRpgSkillCount; ++i)
        state.playerSkills[static_cast<size_t>(i)] = RpgSystem::EffectiveSkill(rpg, i);
    switch (weather) {
    case WeatherType::Clear: state.weather = 0; break;
    case WeatherType::Cloudy: state.weather = 1; break;
    case WeatherType::Foggy: state.weather = 2; break;
    case WeatherType::Overcast: state.weather = 3; break;
    case WeatherType::Rain: state.weather = 4; break;
    case WeatherType::Thunder: state.weather = 5; break;
    case WeatherType::Ashstorm: state.weather = 6; break;
    case WeatherType::Snow: state.weather = 8; break;
    case WeatherType::Blizzard: state.weather = 9; break;
    }
    state.journalStages = questStages;
    if (npc != nullptr) {
        state.actorHealth = npc->health;
        state.actorMagicka = npc->magicka;
        state.actorStamina = npc->fatigue;
        state.actorDead = !npc->alive;
        state.actorInCombat = npc->hostile;
        for (const auto &entry : npc->initialInventory) {
            if (entry.second > 0 && !entry.first.empty())
                state.actorItemCounts[LowerAscii(entry.first)] += entry.second;
        }
    }
    if (const EsmCell *cell = ActiveEsmCell()) {
        state.activeCellFormId = cell->formId;
        state.activeLocationFormId = cell->locationFormId;
    }
    if (world != nullptr) {
        for (const EsmObject &obj : world->esm.objects) {
            if (obj.type != "GLOB" || !obj.global.present || obj.editorId.empty())
                continue;
            const double value = obj.global.type == 'f' ? static_cast<double>(obj.global.floatValue)
                                                         : static_cast<double>(obj.global.intValue);
            state.globals[LowerAscii(obj.editorId)] = value;
        }
        state.globals["gamehour"] = static_cast<double>(gameHour);
        state.globals["timescale"] = static_cast<double>(timeScale);
        for (const auto &entry : runtimeGlobals)
            state.globals[entry.first] = entry.second;
        if (const auto vampire = state.globals.find("pcvampire"); vampire != state.globals.end()) {
            state.playerVampire = static_cast<int>(vampire->second) != 0 ? 1 : 0;
        }
        state.playerVampire = isVampire ? std::max(1, vampireStage) : 0;
        // Deterministic per-request roll for Random100 dialogue filters.
        dialogueRngState = dialogueRngState * 1664525u + 1013904223u;
        state.random100 = static_cast<int>((dialogueRngState >> 16) % 100u);
    }
    for (const auto &category : inventory) {
        for (const auto &item : category.second) {
            if (item.second > 0)
                state.itemCounts[LowerAscii(item.first)] += item.second;
        }
    }
    for (const std::string &deadRef : defeatedNpcs)
        state.deadCounts[LowerAscii(deadRef)] = 1;
    for (const NpcEntry &entry : npcs) {
        if (entry.alive)
            continue;
        state.deadCounts[LowerAscii(entry.refEditorId)] = 1;
        state.deadCounts[LowerAscii(entry.baseEditorId)] += 1;
    }
    return state;
}

SkyrimConditionContext GameSession::Impl::MakeSkyrimConditionContext(const NpcEntry *npc,
                                                                      const EsmObject *baseOverride)
{
    SkyrimConditionContext ctx;
    ctx.esm = world != nullptr ? &world->esm : nullptr;
    const EsmObject *base = baseOverride;
    if (base == nullptr && npc != nullptr && world != nullptr)
        base = world->esm.FindObjectByEditorId(npc->baseEditorId);
    if (base != nullptr) {
        ctx.actorBaseFormId = base->formId;
        ctx.actorBaseEditorId = base->editorId;
        ctx.actorFemale = base->female;
        if (base->type == "NPC_" && base->skyrimNpc.present) {
            ctx.actorFemale = base->skyrimNpc.female;
            if (world != nullptr) {
                const EsmObject *race = world->esm.FindObject(base->skyrimNpc.raceFormId);
                if (race != nullptr) {
                    ctx.actorRaceFormId = race->formId;
                    ctx.actorRaceEditorId = race->editorId;
                }
            }
            if (npc == nullptr) {
                for (const auto &entry : base->skyrimNpc.items) {
                    if (entry.second <= 0 || world == nullptr)
                        continue;
                    const EsmObject *item = world->esm.FindObject(entry.first);
                    if (item != nullptr && !item->editorId.empty())
                        ctx.actorItemCounts[LowerAscii(item->editorId)] += entry.second;
                }
            }
        }
        ctx.actorFactionEditorId = base->factionEditorId;
    }
    if (npc != nullptr) {
        ctx.actorHealth = npc->health;
        ctx.actorMagicka = npc->magicka;
        ctx.actorStamina = npc->fatigue;
        ctx.actorDead = !npc->alive;
        ctx.actorInCombat = npc->hostile;
        for (const auto &entry : npc->initialInventory) {
            if (entry.second > 0 && !entry.first.empty())
                ctx.actorItemCounts[LowerAscii(entry.first)] += entry.second;
        }
    }
    ctx.playerFemale = rpg.female;
    ctx.playerHealth = stats.health;
    ctx.playerMagicka = stats.magicka;
    ctx.playerStamina = stats.stamina;
    for (const auto &category : inventory) {
        for (const auto &entry : category.second) {
            if (entry.second > 0 && !entry.first.empty())
                ctx.inventory[LowerAscii(entry.first)] += entry.second;
        }
    }
    ctx.questStages = questStages;
    if (world != nullptr && cachedGlobalsEsm != &world->esm) {
        cachedEsmGlobals.clear();
        cachedGlobalsEsm = &world->esm;
        for (const EsmObject &obj : world->esm.objects) {
            if (obj.type != "GLOB" || !obj.global.present || obj.editorId.empty())
                continue;
            const double value = obj.global.type == 'f' ? static_cast<double>(obj.global.floatValue)
                                                        : static_cast<double>(obj.global.intValue);
            cachedEsmGlobals[LowerAscii(obj.editorId)] = value;
        }
    }
    ctx.globals = cachedEsmGlobals;
    for (const auto &entry : runtimeGlobals)
        ctx.globals[LowerAscii(entry.first)] = entry.second;
    ctx.globals["gamehour"] = static_cast<double>(gameHour);
    ctx.globals["timescale"] = static_cast<double>(timeScale);
    if (const EsmCell *cell = ActiveEsmCell()) {
        ctx.activeCellFormId = cell->formId;
        ctx.activeCellEditorId = cell->editorId;
        ctx.activeLocationFormId = cell->locationFormId;
    }
    for (const ActiveSceneState &sc : activeScenes) {
        if (!sc.active)
            continue;
        ctx.scenePlaying = true;
        if (ctx.sceneFormId == 0)
            ctx.sceneFormId = sc.scene.formId;
        if (sc.scene.formId != 0)
            ctx.activeSceneFormIds.insert(sc.scene.formId);
    }
    return ctx;
}

void GameSession::Impl::AddKnownTopic(const std::string &topic)
{
    if (topic.empty())
        return;
    const std::string lower = LowerAscii(topic);
    for (const std::string &known : knownTopics) {
        if (LowerAscii(known) == lower)
            return;
    }
    knownTopics.push_back(topic);
    if (dialogue.active && world != nullptr) {
        const auto npcIt = npcByRef.find(dialogue.npcRefEditorId);
        if (npcIt != npcByRef.end() && npcIt->second < npcs.size()) {
            NpcEntry &npc = npcs[npcIt->second];
            DialogueActor actor = MakeDialogueActor(npc);
            DialogueWorldState ws = MakeDialogueWorldState(&npc);
            dialogue.topics = dialogueSystem.AvailableTopics(actor, ws, dialogue.text, 64, &knownTopics);
        }
    }
}

bool GameSession::Impl::ApplyJournalStage(const std::string &id, int stage)
{
    if (id.empty())
        return false;
    const int clamped = std::max(0, stage);
    QuestRuntimeState &qs = questStates[LowerAscii(id)];
    qs.running = true;
    qs.currentStage = clamped;
    qs.completedStages.insert(clamped);
    const auto it = questStages.find(id);
    if (it != questStages.end() && it->second == clamped)
        return false;
    questStages[id] = clamped;
    JournalEntry entry;
    entry.questId = id;
    entry.stage = clamped;
    const EsmDialogue *journalDialogue = dialogueSystem.FindDialogue(id);
    if (journalDialogue != nullptr && journalDialogue->type == 4) {
        DialogueActor actor;
        const DialogueWorldState ws = MakeDialogueWorldState(nullptr);
        dialogueSystem.FindJournalText(id, clamped, actor, ws, entry.text);
    }
    if (journalEntries.size() >= 1024)
        journalEntries.erase(journalEntries.begin());
    journalEntries.push_back(std::move(entry));
    if (world != nullptr && scriptDepth < 8) {
        if (const EsmObject *qObj = world->esm.FindObjectByEditorId(id); qObj != nullptr && qObj->type == "QUST") {
            SeedQuestAliases(*qObj);
            for (const EsmQuestStage &st : qObj->quest.stages) {
                if (static_cast<int>(st.index) == clamped) {
                    if (st.flags & 0x01u)
                        qs.completed = true;
                    if (st.resultScript.present) {
                        ++scriptDepth;
                        ObScriptVm::Execute(st.resultScript, MakeObScriptHost(), id);
                        --scriptDepth;
                    }
                    break;
                }
            }
            if (qObj->vmad.present && !qObj->vmad.fragments.empty()) {
                ++scriptDepth;
                (void)ExecuteVmadChain(qObj->vmad, LowerAscii(id), qObj->editorId, clamped);
                --scriptDepth;
            }
        }
    }
    return true;
}

void GameSession::Impl::RunDialogueScript(const std::string &script)
{
    if (script.empty())
        return;
    MwScriptHost host;
    host.journal = [this](const std::string &id, int stage) {
        ApplyJournalStage(id, stage);
        return true;
    };
    host.addTopic = [this](const std::string &topic) {
        AddKnownTopic(topic);
        return true;
    };
    host.messageBox = [this](const std::string &text) { ShowModalMessage(text); };
    host.addItem = [this](const std::string &id, int count) {
        if (id.empty() || count <= 0)
            return false;
        std::string type;
        const auto it = itemTypes.find(id);
        if (it != itemTypes.end())
            type = it->second;
        else if (world != nullptr) {
            const EsmObject *obj = world->esm.FindObjectByEditorId(id);
            if (obj != nullptr)
                type = obj->type;
        }
        if (type.empty())
            type = "MISC";
        inventory[type][id] += count;
        return true;
    };
    host.removeItem = [this](const std::string &id, int count) {
        if (id.empty() || count <= 0)
            return false;
        for (auto &category : inventory) {
            const auto it = category.second.find(id);
            if (it == category.second.end())
                continue;
            if (it->second < count)
                return false;
            it->second -= count;
            if (it->second == 0)
                category.second.erase(it);
            return true;
        }
        return false;
    };
    host.getItemCount = [this](const std::string &id) {
        const std::string lower = LowerAscii(id);
        if (lower.empty())
            return 0;
        int total = 0;
        for (const auto &category : inventory) {
            for (const auto &entry : category.second) {
                if (LowerAscii(entry.first) == lower)
                    total += entry.second;
            }
        }
        return total;
    };
    host.getJournalIndex = [this](const std::string &id) {
        const auto it = questStages.find(id);
        return it == questStages.end() ? 0 : it->second;
    };
    host.menuMode = [this]() {
        return (chargenMenu != ChargenMenu::None || uiMenuOpen || dialogue.active || modalMessageOpen) ? 1 : 0;
    };
    host.setRefEnabled = [this](const std::string &ref, bool enabled) {
        if (ref.empty())
            return true;
        if (enabled)
            disabledRefs.erase(ref);
        else
            disabledRefs.insert(ref);
        return true;
    };
    host.unlockRef = [this](const std::string &ref) {
        if (!ref.empty())
            unlockedRefs.insert(ref);
        return true;
    };
    host.goodbye = [this]() { dialogue.goodbye = true; };
    ConfigureScriptHost(host);
    ++scriptDepth;
    MwScript::Execute(script, host);
    --scriptDepth;
    FlushPendingCellTravel();
}

GameSession::Impl::ActiveSceneState *GameSession::Impl::PrimaryScene(bool preferActive)
{
    if (preferActive) {
        for (ActiveSceneState &sc : activeScenes) {
            if (sc.active)
                return &sc;
        }
    }
    return activeScenes.empty() ? nullptr : &activeScenes.back();
}

const GameSession::Impl::ActiveSceneState *GameSession::Impl::PrimaryScene(bool preferActive) const
{
    if (preferActive) {
        for (const ActiveSceneState &sc : activeScenes) {
            if (sc.active)
                return &sc;
        }
    }
    return activeScenes.empty() ? nullptr : &activeScenes.back();
}

void GameSession::Impl::SeedQuestAliases(const EsmObject &questObj)
{
    if (questObj.editorId.empty() || !questObj.quest.present)
        return;
    QuestRuntimeState &qs = questStates[LowerAscii(questObj.editorId)];
    auto resolveFormTarget = [&](uint32_t formId) -> std::string {
        if (formId == 0 || world == nullptr)
            return {};
        if (formId == 0x14u)
            return "Player";
        if (const EsmRef *ref = world->esm.FindRef(formId)) {
            if (!ref->editorId.empty())
                return ref->editorId;
            if (const EsmObject *base = world->esm.FindObject(ref->baseFormId); base != nullptr && !base->editorId.empty())
                return base->editorId;
        }
        if (const EsmObject *obj = world->esm.FindObject(formId); obj != nullptr && !obj->editorId.empty())
            return obj->editorId;
        char buf[16];
        std::snprintf(buf, sizeof(buf), "0x%08x", formId);
        return buf;
    };
    for (const EsmQuestAlias &al : questObj.quest.aliases) {
        std::string resolved = resolveFormTarget(al.forcedRefFormId);
        if (resolved.empty())
            resolved = resolveFormTarget(al.uniqueActorFormId);
        if (resolved.empty())
            continue;
        const std::string idKey = std::to_string(al.aliasId);
        if (qs.aliases.find(idKey) == qs.aliases.end() || qs.aliases[idKey].empty())
            qs.aliases[idKey] = resolved;
        if (!al.name.empty()) {
            const std::string nameKey = LowerAscii(al.name);
            if (qs.aliases.find(nameKey) == qs.aliases.end() || qs.aliases[nameKey].empty())
                qs.aliases[nameKey] = resolved;
        }
    }
}

std::string GameSession::Impl::ResolveSceneActorRef(const ActiveSceneState &sc, uint32_t aliasId) const
{
    if (world != nullptr && sc.scene.questFormId != 0) {
        if (const EsmObject *qObj = world->esm.FindObject(sc.scene.questFormId);
            qObj != nullptr && qObj->type == "QUST") {
            const std::string qKey = LowerAscii(qObj->editorId);
            if (const auto qIt = questStates.find(qKey); qIt != questStates.end()) {
                if (const auto aIt = qIt->second.aliases.find(std::to_string(aliasId));
                    aIt != qIt->second.aliases.end() && !aIt->second.empty())
                    return aIt->second;
            }
            for (const EsmQuestAlias &al : qObj->quest.aliases) {
                if (al.aliasId != aliasId)
                    continue;
                if (const auto qIt = questStates.find(qKey); qIt != questStates.end() && !al.name.empty()) {
                    if (const auto nIt = qIt->second.aliases.find(LowerAscii(al.name));
                        nIt != qIt->second.aliases.end() && !nIt->second.empty())
                        return nIt->second;
                }
                const uint32_t formId = al.forcedRefFormId != 0 ? al.forcedRefFormId : al.uniqueActorFormId;
                if (formId == 0x14u)
                    return "Player";
                if (const EsmRef *ref = world->esm.FindRef(formId)) {
                    if (!ref->editorId.empty())
                        return ref->editorId;
                }
                if (const EsmObject *obj = world->esm.FindObject(formId)) {
                    if (!obj->editorId.empty())
                        return obj->editorId;
                }
            }
        }
    }
    return {};
}

bool GameSession::Impl::ExecuteVmadChain(const EsmVmAd &vmad, const std::string &questKey,
                                         const std::string &fallbackLabel, int stageFilter,
                                         const std::string &speakerRef, std::string *errorOut)
{
    if (!vmad.present || owner == nullptr) {
        if (errorOut != nullptr)
            *errorOut = "VMAD not present";
        return false;
    }
    PexVm &vm = EnsurePersistentPexVm();

    auto resolveAliasValue = [&](int16_t aliasId) -> std::string {
        if (aliasId < 0)
            return {};
        const std::string keyStr = std::to_string(aliasId);
        if (!questKey.empty()) {
            const auto qIt = questStates.find(LowerAscii(questKey));
            if (qIt != questStates.end()) {
                if (const auto aIt = qIt->second.aliases.find(keyStr);
                    aIt != qIt->second.aliases.end() && !aIt->second.empty())
                    return aIt->second;
            }
        }
        for (const auto &qEntry : questStates) {
            if (const auto aIt = qEntry.second.aliases.find(keyStr);
                aIt != qEntry.second.aliases.end() && !aIt->second.empty())
                return aIt->second;
        }
        return "alias:" + keyStr;
    };

    auto makeValue = [&](const EsmVmAdProperty &prop) {
        PexValue value;
        if (prop.typeName == "Object") {
            value.type = PexValue::Type::Object;
            if (prop.alias >= 0) {
                value.stringValue = resolveAliasValue(prop.alias);
            } else {
                const EsmObject *obj = world != nullptr ? world->esm.FindObject(prop.objectFormId) : nullptr;
                if (obj != nullptr && !obj->editorId.empty()) {
                    value.stringValue = obj->editorId;
                } else if (prop.objectFormId == 0x14u) {
                    value.stringValue = "Player";
                } else if (prop.objectFormId != 0) {
                    char buf[16];
                    std::snprintf(buf, sizeof(buf), "0x%08x", prop.objectFormId);
                    value.stringValue = buf;
                } else {
                    value.stringValue = prop.name;
                }
            }
        } else if (prop.typeName == "String") {
            value.type = PexValue::Type::String;
            value.stringValue = prop.stringValue;
        } else if (prop.typeName == "Int") {
            value.type = PexValue::Type::Int;
            value.intValue = prop.intValue;
        } else if (prop.typeName == "Float") {
            value.type = PexValue::Type::Float;
            value.floatValue = prop.floatValue;
        } else if (prop.typeName == "Bool") {
            value.type = PexValue::Type::Bool;
            value.boolValue = prop.boolValue;
        }
        return value;
    };

    auto bindPropertiesToInstance = [&](const std::string &instanceKey, const PexObject *pexObject,
                                        const EsmVmAdScript &vmadScript) {
        for (const EsmVmAdProperty &prop : vmadScript.properties) {
            const PexValue value = makeValue(prop);
            std::string autoVar;
            if (pexObject != nullptr) {
                for (const PexProperty &pexProp : pexObject->properties) {
                    if (LowerAscii(pexProp.name) == LowerAscii(prop.name) && !pexProp.autoVarName.empty()) {
                        autoVar = pexProp.autoVarName;
                        break;
                    }
                }
            }
            if (autoVar.empty())
                autoVar = "::" + prop.name + "_var";
            vm.SetInstanceVariable(instanceKey, autoVar, value);
            vm.SetInstanceVariable(instanceKey, prop.name, value);
        }
    };

    std::vector<const EsmVmAdFragment *> pendingFrags;
    for (const EsmVmAdFragment &frag : vmad.fragments) {
        if (stageFilter >= 0 && static_cast<int>(frag.stageIndex) != stageFilter)
            continue;
        pendingFrags.push_back(&frag);
    }

    if (pendingFrags.empty()) {
        if (stageFilter >= 0 || vmad.scripts.empty()) {
            if (errorOut != nullptr)
                *errorOut = fallbackLabel + " VMAD has no matching fragment entries";
            return false;
        }
        // Attached script(s) without fragment list: register and trigger OnInit/Fragment_0 if present.
        for (const EsmVmAdScript &vmadScript : vmad.scripts) {
            PexScript script;
            std::string err;
            if (!owner->LoadPexScript(vmadScript.name, script, &err))
                continue;
            const std::string className =
                script.objects.empty() ? vmadScript.name : script.objects.front().name;
            const PexObject pexObjCopy = script.objects.empty() ? PexObject{} : script.objects.front();
            const PexObject *pexObjPtr = script.objects.empty() ? nullptr : &pexObjCopy;
            const std::string instKey =
                (!questKey.empty() ? (questKey + ":") : std::string()) + LowerAscii(vmadScript.name);
            if (vm.Script().objects.empty()) {
                if (!vm.LoadScript(std::move(script), &err))
                    continue;
            } else {
                vm.RegisterScript(std::move(script));
            }
            vm.EnsureInstance(instKey, className);
            for (const EsmVmAdScript &s : vmad.scripts) {
                if (LowerAscii(s.name) == LowerAscii(vmadScript.name))
                    bindPropertiesToInstance(instKey, pexObjPtr, s);
            }
            vm.DispatchEvent("OnInit", {}, instKey);
        }
        return true;
    }

    for (const EsmVmAdFragment *frag : pendingFrags) {
        std::string scriptName = !vmad.fragmentFile.empty() ? vmad.fragmentFile : frag->scriptName;
        if (scriptName.empty())
            scriptName = frag->scriptName;
        if (scriptName.empty() || frag->functionName.empty()) {
            if (errorOut != nullptr)
                *errorOut = fallbackLabel + " VMAD fragment is missing script or function name";
            return false;
        }
        PexScript script;
        std::string err;
        if (!owner->LoadPexScript(scriptName, script, &err)) {
            if (errorOut != nullptr)
                *errorOut = err.empty() ? ("PEX script '" + scriptName + "' not loaded") : err;
            return false;
        }
        const std::string className = script.objects.empty() ? scriptName : script.objects.front().name;
        const PexObject pexObjCopy = script.objects.empty() ? PexObject{} : script.objects.front();
        const PexObject *pexObjPtr = script.objects.empty() ? nullptr : &pexObjCopy;
        const std::string instKey =
            (!questKey.empty() ? (questKey + ":") : std::string()) + LowerAscii(scriptName);
        if (vm.Script().objects.empty()) {
            if (!vm.LoadScript(script, &err)) {
                if (errorOut != nullptr)
                    *errorOut = err.empty() ? "PEX script load failed" : err;
                return false;
            }
        } else {
            vm.RegisterScript(std::move(script));
        }
        vm.EnsureInstance(instKey, className);

        bool boundMatching = false;
        for (const EsmVmAdScript &vmadScript : vmad.scripts) {
            if (LowerAscii(vmadScript.name) != LowerAscii(frag->scriptName) &&
                LowerAscii(vmadScript.name) != LowerAscii(scriptName))
                continue;
            bindPropertiesToInstance(instKey, pexObjPtr, vmadScript);
            boundMatching = true;
        }
        if (!boundMatching) {
            for (const EsmVmAdScript &vmadScript : vmad.scripts)
                bindPropertiesToInstance(instKey, pexObjPtr, vmadScript);
        }

        std::vector<PexValue> args;
        if (!speakerRef.empty()) {
            PexValue speakerArg;
            speakerArg.type = PexValue::Type::Object;
            speakerArg.stringValue = speakerRef;
            args.push_back(speakerArg);
        }
        PexExecutionResult execution = vm.ExecuteOnInstance(instKey, frag->functionName, std::string(), args);
        if (!execution.ok) {
            if (errorOut != nullptr)
                *errorOut = execution.error.empty() ? "PEX fragment execution failed" : execution.error;
            return false;
        }
    }
    return true;
}

bool GameSession::Impl::ExecuteDialogueFragment(const EsmDialogueInfo &info)
{
    if (info.vmad.fragments.empty()) {
        ++dialogueFragmentFailures;
        lastDialogueFragmentError = "INFO VMAD has no fragment entries";
        return false;
    }
    std::string err;
    if (!ExecuteVmadChain(info.vmad, std::string(), "INFO", -1, dialogue.npcRefEditorId, &err)) {
        ++dialogueFragmentFailures;
        lastDialogueFragmentError = err;
        return false;
    }
    ++dialogueFragmentExecutions;
    return true;
}

void GameSession::Impl::RefreshItemTypes()
{
    itemTypes.clear();
    if (!world)
        return;
    for (const EsmObject &obj : world->esm.objects) {
        if (IsInventoryType(obj.type))
            itemTypes[obj.editorId] = obj.type;
    }
}

static bool ParseSyntheticRefFormId(const std::string &key, uint32_t &outFormId)
{
    if (key.rfind("__ref_", 0) != 0)
        return false;
    char *end = nullptr;
    const unsigned long val = std::strtoul(key.c_str() + 6, &end, 10);
    if (end == key.c_str() + 6 || *end != '\0' || val == 0)
        return false;
    outFormId = static_cast<uint32_t>(val);
    return true;
}

const EsmRef *GameSession::Impl::FindActiveRef(const std::string &refEditorId) const
{
    uint32_t syntheticFormId = 0;
    const bool byFormId = ParseSyntheticRefFormId(refEditorId, syntheticFormId);
    auto matchIn = [&](const EsmCell *c) -> const EsmRef * {
        if (c == nullptr)
            return nullptr;
        for (const EsmRef &ref : c->refs) {
            if (byFormId ? (ref.formId == syntheticFormId) : (ref.editorId == refEditorId))
                return &ref;
        }
        return nullptr;
    };
    if (const EsmRef *hit = matchIn(ActiveEsmCell()))
        return hit;
    if (world != nullptr && world->cell.exterior && world->exteriorWorldspaceFormId != 0) {
        if (const EsmRef *hit = matchIn(world->esm.FindWorldspacePersistentCell(world->exteriorWorldspaceFormId)))
            return hit;
    }
    return nullptr;
}

bool GameSession::Impl::HasWitness(Vec3 position, float radius, int excludeNpcIndex) const
{
    const float effectiveRadius = sneaking ? std::max(1.5f, radius * 0.4f) : radius;
    for (size_t i = 0; i < npcs.size(); ++i) {
        if (static_cast<int>(i) == excludeNpcIndex || !npcs[i].alive)
            continue;
        if (Length(Sub(NpcPosition(npcs[i]), position)) <= effectiveRadius)
            return true;
    }
    return false;
}

const EsmObject *GameSession::Impl::CurrentDialogueBase() const
{
    if (!world || !dialogue.active || dialogue.npcRefEditorId.empty())
        return nullptr;
    const auto it = npcByRef.find(dialogue.npcRefEditorId);
    if (it == npcByRef.end() || it->second >= npcs.size())
        return nullptr;
    return world->esm.FindObjectByEditorId(npcs[it->second].baseEditorId);
}

void GameSession::Impl::EnsureMerchantState(const std::string &refEditorId, const EsmObject *base)
{
    if (merchantStocks.find(refEditorId) != merchantStocks.end())
        return;
    std::map<std::string, int> stock;
    const auto npcIt = npcByRef.find(refEditorId);
    if (npcIt != npcByRef.end() && npcIt->second < npcs.size()) {
        for (const auto &entry : npcs[npcIt->second].initialInventory)
            stock[entry.first] += entry.second;
    } else if (base != nullptr) {
        for (const auto &entry : ResolveInitialInventory(world->esm, *base, std::max(1, stats.level), rngState))
            stock[entry.first] += entry.second;
    }
    merchantStocks[refEditorId] = std::move(stock);
    merchantInitialStocks[refEditorId] = merchantStocks[refEditorId];
    const int gold = base != nullptr ? std::max(0, base->npcGold) : 0;
    merchantGold[refEditorId] = gold;
    merchantInitialGold[refEditorId] = gold;
    merchantRestockDay[refEditorId] = gameDay;
}

BarterContext GameSession::Impl::MakeBarterContext(const EsmObject *base) const
{
    BarterContext context;
    context.mercantile =
        static_cast<int>(std::lround(RpgSystem::EffectiveSkill(rpg, RpgSkillMercantile)));
    context.luck = static_cast<int>(std::lround(RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck)));
    context.personality =
        static_cast<int>(std::lround(RpgSystem::EffectiveAttribute(rpg, RpgAttrPersonality)));
    context.fatigueTerm = RpgSystem::FatigueTerm(stats.stamina, stats.maxStamina);
    const NpcEntry *merchantNpc = nullptr;
    if (!dialogue.npcRefEditorId.empty()) {
        const auto npcIt = npcByRef.find(dialogue.npcRefEditorId);
        if (npcIt != npcByRef.end() && npcIt->second < npcs.size())
            merchantNpc = &npcs[npcIt->second];
    }
    if (merchantNpc != nullptr) {
        context.disposition = DialogueDispositionFor(*merchantNpc);
        context.merchantMercantile = static_cast<int>(std::lround(merchantNpc->mercantile));
        context.merchantLuck = static_cast<int>(std::lround(merchantNpc->luck));
        context.merchantPersonality = static_cast<int>(std::lround(merchantNpc->personality));
        context.merchantFatigueTerm = NpcFatigueTerm(*merchantNpc);
    } else {
        context.disposition = base != nullptr && base->npcDisposition >= 0 ? base->npcDisposition : 50;
        context.merchantMercantile = 0;
        context.merchantLuck = 40;
        context.merchantPersonality = 40;
        context.merchantFatigueTerm = 1.0f;
    }
    return context;
}

void GameSession::Impl::NormalizeLoadedEquipment()
{
    if (!world)
        return;
    const auto weaponLegacy = equipment.find("WEAP");
    if (weaponLegacy != equipment.end() && !weaponLegacy->second.empty() &&
        equipment.find("weapon") == equipment.end()) {
        equipment["weapon"] = weaponLegacy->second;
    }
    const auto armorLegacy = equipment.find("ARMO");
    if (armorLegacy != equipment.end() && !armorLegacy->second.empty()) {
        const std::string slot =
            EconomySystem::SlotForItem(world->esm, armorLegacy->second, "ARMO");
        if (!slot.empty() && equipment.find(slot) == equipment.end())
            equipment[slot] = armorLegacy->second;
    }
    for (auto it = equipment.begin(); it != equipment.end();) {
        if (it->second.empty())
            it = equipment.erase(it);
        else
            ++it;
    }
}

void GameSession::Impl::RefreshWeatherFromRegion(bool force)
{
    if (!force && weatherManual)
        return;
    WeatherType selected = WeatherType::Clear;
    selectedWeatherFormId = 0;
    auto classifyWeatherName = [](const std::string &edid) -> WeatherType {
        const std::string s = LowerAscii(edid);
        if (s.find("blizzard") != std::string::npos) return WeatherType::Blizzard;
        if (s.find("snow") != std::string::npos) return WeatherType::Snow;
        if (s.find("thunder") != std::string::npos || s.find("storm") != std::string::npos) {
            if (s.find("sand") != std::string::npos || s.find("dust") != std::string::npos ||
                s.find("ash") != std::string::npos)
                return WeatherType::Ashstorm;
            return WeatherType::Thunder;
        }
        if (s.find("sand") != std::string::npos || s.find("dust") != std::string::npos ||
            s.find("ash") != std::string::npos)
            return WeatherType::Ashstorm;
        if (s.find("rain") != std::string::npos) return WeatherType::Rain;
        if (s.find("fog") != std::string::npos || s.find("mist") != std::string::npos ||
            s.find("hazy") != std::string::npos)
            return WeatherType::Foggy;
        if (s.find("overcast") != std::string::npos) return WeatherType::Overcast;
        if (s.find("cloud") != std::string::npos) return WeatherType::Cloudy;
        return WeatherType::Clear;
    };
    auto pickFromWeatherList = [&](const std::vector<EsmWeatherEntry> &list, int32_t gx, int32_t gy) -> uint32_t {
        uint64_t total = 0;
        for (const EsmWeatherEntry &e : list)
            total += e.chance;
        if (total == 0)
            return 0;
        const int hourSlot = static_cast<int>(std::floor(gameHour / 2.0f));
        int64_t seed = int64_t(hourSlot) * 37 + int64_t(gx) * 11 + int64_t(gy) * 17;
        seed %= static_cast<int64_t>(total);
        if (seed < 0)
            seed += static_cast<int64_t>(total);
        uint64_t acc = 0;
        for (const EsmWeatherEntry &e : list) {
            acc += e.chance;
            if (static_cast<uint64_t>(seed) < acc)
                return e.formId;
        }
        return list.front().formId;
    };
    if (world) {
        const EsmCell *cell = ActiveEsmCell();
        if (cell != nullptr && !cell->regionEditorId.empty()) {
            const EsmObject *region = world->esm.FindObjectByEditorId(cell->regionEditorId);
            const std::string regionKey = LowerAscii(cell->regionEditorId);
            const std::string nameKey = region != nullptr ? LowerAscii(region->fullName) : std::string();
            auto findForced = [&](const std::map<std::string, WeatherType> &table,
                                  std::map<std::string, WeatherType>::const_iterator &out) {
                out = table.find(regionKey);
                if (out == table.end() && !nameKey.empty())
                    out = table.find(nameKey);
                return out != table.end();
            };
            auto findMods = [&](std::array<int, 8> &out) {
                auto it = regionWeatherMods.find(regionKey);
                if (it == regionWeatherMods.end() && !nameKey.empty())
                    it = regionWeatherMods.find(nameKey);
                if (it == regionWeatherMods.end())
                    return false;
                out = it->second;
                return true;
            };
            std::map<std::string, WeatherType>::const_iterator forced;
            if (findForced(regionForcedWeather, forced)) {
                selected = forced->second;
            } else if (region != nullptr && region->type == "REGN" && region->region.present) {
                int probabilities[10] = {};
                for (int i = 0; i < 10; ++i)
                    probabilities[i] = region->region.weatherProbabilities[i];
                std::array<int, 8> mods{};
                if (findMods(mods)) {
                    for (int i = 0; i < 8; ++i)
                        probabilities[i] = std::clamp(mods[static_cast<size_t>(i)], 0, 100);
                    probabilities[8] = 0;
                    probabilities[9] = 0;
                }
                int total = 0;
                for (int i = 0; i < 10; ++i)
                    total += probabilities[i];
                if (total > 0) {
                    const int hourSlot = static_cast<int>(std::floor(gameHour / 2.0f));
                    int seed = hourSlot * 37 + cell->gridX * 11 + cell->gridY * 17;
                    seed %= total;
                    if (seed < 0)
                        seed += total;
                    int acc = 0;
                    for (int i = 0; i < 10; ++i) {
                        acc += probabilities[i];
                        if (seed < acc) {
                            selected = WeatherFromRegionIndex(i);
                            break;
                        }
                    }
                }
            }
        } else if (cell != nullptr && world->esm.format != EsmPlugin::Tes3) {
            uint32_t chosenFormId = 0;
            // (a) TES4/TES5+ CELL.XCLR -> REGN.RDWT -> WTHR
            for (uint32_t regFid : cell->regionFormIds) {
                const EsmObject *reg = world->esm.FindObject(regFid);
                if (reg != nullptr && reg->type == "REGN" && !reg->region.weatherList.empty()) {
                    chosenFormId = pickFromWeatherList(reg->region.weatherList, cell->gridX, cell->gridY);
                    if (chosenFormId != 0)
                        break;
                }
            }
            // (b) Fallback: WRLD.CNAM (walking WNAM parent) -> CLMT.WSLT (Starfield WTHS) or CLMT.WLST (WTHR)
            if (chosenFormId == 0 && world->exteriorWorldspaceFormId != 0) {
                uint32_t wsId = world->exteriorWorldspaceFormId;
                for (int hop = 0; hop < 4 && wsId != 0; ++hop) {
                    const EsmWorldspace *ws = nullptr;
                    for (const EsmWorldspace &w : world->esm.worldspaces) {
                        if (w.formId == wsId) {
                            ws = &w;
                            break;
                        }
                    }
                    if (ws == nullptr)
                        break;
                    if (ws->climateFormId != 0) {
                        const EsmObject *clmt = world->esm.FindObject(ws->climateFormId);
                        if (clmt != nullptr && clmt->type == "CLMT") {
                            if (!clmt->climate.weatherSettingsList.empty())
                                chosenFormId = pickFromWeatherList(clmt->climate.weatherSettingsList, cell->gridX, cell->gridY);
                            else if (!clmt->climate.weatherList.empty())
                                chosenFormId = pickFromWeatherList(clmt->climate.weatherList, cell->gridX, cell->gridY);
                        }
                        if (chosenFormId != 0)
                            break;
                    }
                    wsId = ws->parentWorldspaceFormId;
                }
            }
            if (chosenFormId != 0) {
                selectedWeatherFormId = chosenFormId;
                if (const EsmObject *wObj = world->esm.FindObject(chosenFormId))
                    selected = classifyWeatherName(wObj->editorId);
            }
        }
    }
    if (force) {
        weather = selected;
        previousWeather = selected;
        weatherTransition = 1.0f;
    } else if (selected != weather) {
        previousWeather = weather;
        weather = selected;
        weatherTransition = 0.0f;
    }
}

bool GameSession::Impl::HasRealSpellSourcing() const
{
    if (!world)
        return false;
    for (const EsmObject &obj : world->esm.objects) {
        if (obj.type == "BSGN")
            return true;
        if (obj.type == "RACE" && !obj.spells.empty())
            return true;
        if (obj.type == "SPEL" && obj.spell.present && obj.spell.type == 0 && (obj.spell.flags & 2) != 0)
            return true;
    }
    return false;
}

std::vector<std::string> GameSession::Impl::ComputeIdentitySpells() const
{
    std::vector<std::string> result;
    if (!world)
        return result;
    const EsmPlugin &esm = world->esm;
    auto appendUnique = [&](const std::string &id) {
        if (id.empty())
            return;
        const std::string lower = LowerAscii(id);
        for (const std::string &existing : result) {
            if (LowerAscii(existing) == lower)
                return;
        }
        result.push_back(id);
    };

    const EsmObject *race = esm.FindObjectByEditorId(rpg.raceId);
    if (race != nullptr && race->type == "RACE") {
        for (const std::string &power : race->spells)
            appendUnique(power);
    }
    if (!rpg.birthSignId.empty()) {
        const EsmObject *sign = esm.FindObjectByEditorId(rpg.birthSignId);
        if (sign != nullptr && sign->type == "BSGN") {
            for (const std::string &power : sign->spells)
                appendUnique(power);
        }
    }

    // F_PCStart starting spells (TES3 Spell flags: 1 Autocalc, 2 PCStart, 4 Always).
    float baseMagickaMult = 1.0f;
    esm.GetGameSettingFloat("fPCbaseMagickaMult", baseMagickaMult);
    const float baseMagicka = baseMagickaMult * RpgSystem::EffectiveAttribute(rpg, RpgAttrIntelligence);
    int maxSelected = 100;
    esm.GetGameSettingInt("iAutoPCSpellMax", maxSelected);
    float chanceThreshold = 50.0f;
    esm.GetGameSettingFloat("fAutoPCSpellChance", chanceThreshold);
    int attrSkillMin = 70;
    esm.GetGameSettingInt("iAutoSpellAttSkillMin", attrSkillMin);
    const float willpower = RpgSystem::EffectiveAttribute(rpg, RpgAttrWillpower);
    const float luck = RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck);

    std::vector<std::string> selected;
    for (const EsmObject &obj : esm.objects) {
        if (obj.type != "SPEL" || !obj.spell.present || obj.spell.type != 0 || obj.spell.effects.empty())
            continue;
        if ((obj.spell.flags & 2) == 0)
            continue;
        bool isRacePower = false;
        if (race != nullptr) {
            for (const std::string &power : race->spells) {
                if (LowerAscii(power) == LowerAscii(obj.editorId)) {
                    isRacePower = true;
                    break;
                }
            }
        }
        if (isRacePower)
            continue;
        const float cost = RpgSystem::SpellCost(obj);
        if (baseMagicka + 1.0e-4f < cost)
            continue;
        float weakestSkill = 1000.0f;
        bool hasSchool = false;
        bool attrSkillOk = true;
        for (const EsmSpellEffect &effect : obj.spell.effects) {
            const EsmObject *mgef = FindMagicEffect(effect.effectIndex);
            if (mgef == nullptr || mgef->type != "MGEF" || !mgef->magicEffect.present)
                continue;
            const int schoolSkill = RpgSystem::MagicSchoolSkill(mgef->magicEffect.school);
            if (schoolSkill >= 0) {
                hasSchool = true;
                weakestSkill = std::min(weakestSkill, RpgSystem::EffectiveSkill(rpg, schoolSkill));
            }
            if ((mgef->magicEffect.flags & 0x1) != 0 && effect.skill >= 0 && effect.skill < kRpgSkillCount &&
                RpgSystem::EffectiveSkill(rpg, effect.skill) < static_cast<float>(attrSkillMin))
                attrSkillOk = false;
            if ((mgef->magicEffect.flags & 0x2) != 0 && effect.attribute >= 0 && effect.attribute < kRpgAttributeCount &&
                RpgSystem::EffectiveAttribute(rpg, effect.attribute) < static_cast<float>(attrSkillMin))
                attrSkillOk = false;
        }
        if (!attrSkillOk)
            continue;
        float castChance = 100.0f;
        if ((obj.spell.flags & 4) == 0) {
            const float skillTerm = hasSchool ? 2.0f * weakestSkill : 0.0f;
            castChance = skillTerm - cost + 0.2f * willpower + 0.1f * luck;
        }
        if (castChance < chanceThreshold)
            continue;
        if (static_cast<int>(selected.size()) >= maxSelected) {
            size_t weakestIndex = 0;
            float weakestCost = -1.0f;
            for (size_t i = 0; i < selected.size(); ++i) {
                const EsmObject *chosen = esm.FindObjectByEditorId(selected[i]);
                const float chosenCost = chosen != nullptr ? RpgSystem::SpellCost(*chosen) : 0.0f;
                if (chosenCost > weakestCost) {
                    weakestCost = chosenCost;
                    weakestIndex = i;
                }
            }
            if (cost >= weakestCost)
                continue;
            selected[weakestIndex] = obj.editorId;
        } else {
            selected.push_back(obj.editorId);
        }
    }
    for (const std::string &id : selected)
        appendUnique(id);
    return result;
}

void GameSession::Impl::RefreshSpellbook()
{
    spellbook.clear();
    if (!world)
        return;
    auto addSpell = [&](const std::string &id) {
        const EsmObject *obj = world->esm.FindObjectByEditorId(id);
        if (obj == nullptr || obj->type != "SPEL" || !obj->spell.present || obj->editorId.empty() ||
            obj->spell.effects.empty())
            return;
        if (obj->spell.type != 0 && obj->spell.type != 5) // ST_Spell and ST_Power
            return;
        for (const std::string &existing : spellbook) {
            if (LowerAscii(existing) == LowerAscii(obj->editorId))
                return;
        }
        spellbook.push_back(obj->editorId);
    };
    if (!HasRealSpellSourcing()) {
        // Legacy / synthetic fixtures without BSGN, race powers or PCStart spells keep the full spell list.
        for (const EsmObject &obj : world->esm.objects) {
            if (obj.type == "SPEL" && obj.spell.present && !obj.editorId.empty() && !obj.spell.effects.empty() &&
                (obj.spell.type == 0 || obj.spell.type == 5))
                addSpell(obj.editorId);
        }
    } else {
        for (const std::string &id : ComputeIdentitySpells())
            addSpell(id);
        for (const std::string &id : learnedSpells)
            addSpell(id);
    }
    for (const auto &entry : customSpells) {
        if (entry.first.empty() || !entry.second.spell.present || entry.second.spell.effects.empty() ||
            (entry.second.spell.type != 0 && entry.second.spell.type != 5))
            continue;
        const bool duplicate = std::any_of(spellbook.begin(), spellbook.end(), [&](const std::string &existing) {
            return LowerAscii(existing) == LowerAscii(entry.first);
        });
        if (!duplicate)
            spellbook.push_back(entry.first);
    }
    std::sort(spellbook.begin(), spellbook.end(),
              [](const std::string &a, const std::string &b) { return LowerAscii(a) < LowerAscii(b); });
}

void GameSession::Impl::RefreshTimeScale()
{
    timeScale = 60.0f; // legacy fixture default (1 game hour per real minute)
    if (!world)
        return;
    float value = 0.0f;
    if (world->esm.GetGlobalFloat("TimeScale", value) && value > 0.0f && std::isfinite(value))
        timeScale = value;
}

const EsmObject *GameSession::Impl::FindMagicEffect(int effectIndex) const
{
    if (world == nullptr || effectIndex < 0)
        return nullptr;
    for (const EsmObject &obj : world->esm.objects) {
        if (obj.type == "MGEF" && obj.magicEffect.present && obj.magicEffect.index == effectIndex)
            return &obj;
    }
    return nullptr;
}

NpcEntry *GameSession::Impl::ActiveDialogueNpc()
{
    if (!dialogue.active)
        return nullptr;
    const auto it = npcByRef.find(dialogue.npcRefEditorId);
    if (it == npcByRef.end() || it->second >= npcs.size() || !npcs[it->second].alive)
        return nullptr;
    return &npcs[it->second];
}

int GameSession::Impl::DialogueDispositionFor(const NpcEntry &npc) const
{
    const auto it = npcDispositions.find(npc.refEditorId);
    if (it != npcDispositions.end())
        return it->second;
    const EsmObject *base = world != nullptr ? world->esm.FindObjectByEditorId(npc.baseEditorId) : nullptr;
    return base != nullptr && base->npcDisposition >= 0 ? base->npcDisposition : 50;
}

void GameSession::Impl::ApplyDisposition(const std::string &refEditorId, int disposition)
{
    if (refEditorId.empty())
        return;
    npcDispositions[refEditorId] = std::max(0, std::min(100, disposition));
}

const EsmObject *GameSession::Impl::ActiveSpellObject() const
{
    if (!world || activeSpellId.empty())
        return nullptr;
    if (const auto custom = customSpells.find(activeSpellId); custom != customSpells.end())
        return &custom->second;
    const EsmObject *obj = world->esm.FindObjectByEditorId(activeSpellId);
    if (obj == nullptr || obj->type != "SPEL" || !obj->spell.present)
        return nullptr;
    return obj;
}

void GameSession::Impl::PickDefaultSpell()
{
    if (spellbook.empty()) {
        activeSpellId.clear();
        return;
    }
    for (const std::string &id : spellbook) {
        if (LowerAscii(id) == LowerAscii(activeSpellId))
            return;
    }
    activeSpellId.clear();
    if (!world)
        return;
    for (const std::string &id : spellbook) {
        const auto custom = customSpells.find(id);
        const EsmObject *obj = custom != customSpells.end() ? &custom->second
                                                            : world->esm.FindObjectByEditorId(id);
        if (obj != nullptr && RpgSystem::SpellCost(*obj) <= stats.maxMagicka) {
            activeSpellId = id;
            return;
        }
    }
    activeSpellId = spellbook.front();
}

RpgVitals GameSession::Impl::ReadVitals() const
{
    RpgVitals vitals;
    vitals.health = stats.health;
    vitals.maxHealth = stats.maxHealth;
    vitals.magicka = stats.magicka;
    vitals.maxMagicka = stats.maxMagicka;
    vitals.fatigue = stats.stamina;
    vitals.maxFatigue = stats.maxStamina;
    return vitals;
}

void GameSession::Impl::WriteVitals(const RpgVitals &vitals)
{
    stats.health = vitals.health;
    stats.maxHealth = vitals.maxHealth;
    stats.magicka = vitals.magicka;
    stats.maxMagicka = vitals.maxMagicka;
    stats.stamina = vitals.fatigue;
    stats.maxStamina = vitals.maxFatigue;
    stats.dead = stats.health <= 0.0f;
}

void GameSession::Impl::SyncDerivedStats(bool refill)
{
    if (!rpgRules)
        return;
    const RpgDerivedStats derived = RpgSystem::Derive(rpg);
    stats.maxHealth = derived.maxHealth;
    stats.maxMagicka = derived.maxMagicka;
    stats.maxStamina = derived.maxFatigue;
    rpg.level = std::max(1, stats.level);
    if (refill) {
        stats.health = stats.maxHealth;
        stats.magicka = stats.maxMagicka;
        stats.stamina = stats.maxStamina;
        stats.dead = false;
    } else {
        stats.health = std::clamp(stats.health, 0.0f, stats.maxHealth);
        stats.magicka = std::clamp(stats.magicka, 0.0f, stats.maxMagicka);
        stats.stamina = std::clamp(stats.stamina, 0.0f, stats.maxStamina);
        stats.dead = stats.health <= 0.0f;
    }
}

void GameSession::Impl::InitRpgForWorld()
{
    rpg = RpgCharacter{};
    // TES3 RPG rules (WPDT weapons, fatigue-only unarmed KO) apply only to Morrowind TES3 plugins.
    // TES4/TES5 plugins use standard melee/combat health damage until full TES5 combat math is wired.
    rpgRules = world && world->esm.format == EsmPlugin::Tes3 && RpgSystem::WorldHasRpgData(world->esm);
    RefreshTimeScale();
    if (rpgRules) {
        RpgSystem::InitCharacter(rpg, world->esm, rpg.raceId, rpg.classId, rpg.female);
        rpg.level = stats.level;
        SyncDerivedStats(true);
    }
    SyncIdentityAbilities();
    SyncConstantEnchantments();
    RefreshSpellbook();
    activeSpellId.clear();
    PickDefaultSpell();
}

int GameSession::Impl::AddSkillUseInternal(int skillIndex, float amount)
{
    return RpgSystem::AddSkillUse(rpg, skillIndex, amount);
}

bool GameSession::Impl::BuildNavMesh(std::string *error)
{
    navMesh.Clear();
    if (!world)
        return Fail(error, "no world loaded for navmesh bake");
    std::vector<Vec3> vertices;
    std::vector<uint32_t> indices;
    bool usedDirectNavm = false;
    if (EsmPlugin::IsTes4Family(world->esm.format) && world->esm.format != EsmPlugin::Oblivion) {
        std::vector<uint32_t> cellIds;
        if (world->cell.exterior) {
            for (const StreamedCell &sc : world->streamedCells) {
                if (!sc.exterior)
                    continue;
                const EsmCell *c = world->exteriorWorldspaceFormId != 0
                                       ? world->esm.FindExteriorCell(world->exteriorWorldspaceFormId, sc.gridX, sc.gridY)
                                       : world->esm.FindExteriorCell(sc.gridX, sc.gridY);
                if (c != nullptr && c->formId != 0)
                    cellIds.push_back(c->formId);
            }
        }
        if (const EsmCell *active = world->esm.FindCell(world->cell.editorId); active != nullptr && active->formId != 0) {
            if (std::find(cellIds.begin(), cellIds.end(), active->formId) == cellIds.end())
                cellIds.push_back(active->formId);
        }
        size_t navmCount = 0;
        for (uint32_t cid : cellIds) {
            std::vector<EsmNavMeshData> navDatas;
            if (!EsmReader::LoadCellNavMeshes(world->esm, cid, navDatas, nullptr))
                continue;
            for (const EsmNavMeshData &nm : navDatas) {
                if (nm.vertices.empty() || nm.indices.empty())
                    continue;
                const uint32_t base = static_cast<uint32_t>(vertices.size());
                vertices.insert(vertices.end(), nm.vertices.begin(), nm.vertices.end());
                indices.reserve(indices.size() + nm.indices.size());
                for (uint32_t idx : nm.indices)
                    indices.push_back(base + idx);
                ++navmCount;
            }
        }
        if (navmCount > 0 && !indices.empty()) {
            usedDirectNavm = true;
            std::fprintf(stderr, "openck_engine: navmesh source: NAVM meshes=%zu verts=%zu tris=%zu\n",
                         navmCount, vertices.size(), indices.size() / 3u);
            NavMeshConfig directCfg;
            std::string directErr;
            if (navMesh.BuildDirect(vertices, indices, directCfg, &directErr)) {
                ++navMeshBakeSerial;
                return true;
            }
            std::fprintf(stderr, "openck_engine: navmesh direct fallback to Recast: %s\n", directErr.c_str());
        }
    }
    bool hasCollisionBackedSource = false;
    if (!usedDirectNavm && EsmPlugin::IsTes4Family(world->esm.format) &&
        world->esm.format != EsmPlugin::Starfield) {
        for (const GameInstance &inst : world->cell.instances) {
            if (!world->cell.exterior && !world->IsInActiveCell(inst))
                continue;
            if (inst.collected || inst.dynamic || inst.visualOnly || inst.baseType == "NPC_" ||
                inst.baseType == "CREA" || inst.modelIndex >= world->models.size())
                continue;
            const GameModel &model = world->models[inst.modelIndex];
            if (model.nif.vertices.empty() || model.nif.indices.empty())
                continue;
            if (inst.isTerrain || model.nif.hasCollision) {
                hasCollisionBackedSource = true;
                break;
            }
        }
    }
    for (const GameInstance &inst : world->cell.instances) {
        if (usedDirectNavm && !inst.isTerrain)
            continue;
        if (!world->cell.exterior && !world->IsInActiveCell(inst))
            continue;
        if (inst.collected || inst.dynamic || inst.visualOnly || inst.baseType == "NPC_" ||
            inst.baseType == "CREA")
            continue;
        if (inst.modelIndex >= world->models.size())
            continue;
        const GameModel &model = world->models[inst.modelIndex];
        if (model.nif.vertices.empty() || model.nif.indices.empty())
            continue;
        // Retail Skyrim walkable source geometry comes from terrain and collision-backed statics;
        // visual markers/effects and doors (which open for actors) must not block or distort the navmesh.
        // Synthetic/collisionless cells keep the legacy visual-geometry fallback.
        if (hasCollisionBackedSource && !inst.isTerrain && (!model.nif.hasCollision || inst.baseType == "DOOR"))
            continue;
        if (world->esm.format == EsmPlugin::Starfield && !inst.isTerrain) {
            if (inst.baseType == "DOOR" || model.nif.indices.size() > 250000u)
                continue;
            // Skip tiny clutter props (cups, books, cutlery) that don't affect actor navigation.
            Vec3 bmin = {model.nif.vertices[0].px, model.nif.vertices[0].py, model.nif.vertices[0].pz};
            Vec3 bmax = bmin;
            for (const NifVertex &v : model.nif.vertices) {
                bmin.x = std::min(bmin.x, v.px); bmin.y = std::min(bmin.y, v.py); bmin.z = std::min(bmin.z, v.pz);
                bmax.x = std::max(bmax.x, v.px); bmax.y = std::max(bmax.y, v.py); bmax.z = std::max(bmax.z, v.pz);
            }
            const float s = std::isfinite(inst.scale) && inst.scale > 0.0f ? inst.scale : 1.0f;
            const float span = std::max({bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z}) * s;
            if (span < 0.75f)
                continue;
            if (vertices.size() + model.nif.vertices.size() > 5500000u ||
                indices.size() + model.nif.indices.size() > 16000000u)
                continue;
        }
        const float scale = std::isfinite(inst.scale) && inst.scale > 0.0f ? inst.scale : 1.0f;
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.reserve(vertices.size() + model.nif.vertices.size());
        for (const NifVertex &v : model.nif.vertices) {
            const Vec3 scaled{v.px * scale, v.py * scale, v.pz * scale};
            const Vec3 rotated = Rotate(inst.rotation, scaled);
            vertices.push_back(Add(rotated, inst.position));
        }
        indices.reserve(indices.size() + model.nif.indices.size());
        for (const uint32_t index : model.nif.indices)
            indices.push_back(base + index);
    }
    NavMeshConfig config;
    std::string bakeError;
    if (!navMesh.Bake(vertices, indices, config, &bakeError))
        return Fail(error, "navmesh bake failed: " + bakeError);
    ++navMeshBakeSerial;
    return true;
}

bool GameSession::Impl::InitNpcs(std::string *error)
{
    npcs.clear();
    npcSnapshots.clear();
    bodyToNpc.clear();
    npcByRef.clear();
    if (!world)
        return Fail(error, "no world loaded for NPC init");
    std::vector<const EsmCell *> cells;
    if (world->cell.exterior) {
        for (const StreamedCell &sc : world->streamedCells) {
            if (!sc.exterior)
                continue;
            const EsmCell *c = world->esm.FindExteriorCell(sc.gridX, sc.gridY);
            if (c != nullptr && std::find(cells.begin(), cells.end(), c) == cells.end())
                cells.push_back(c);
        }
    }
    if (cells.empty()) {
        if (const EsmCell *active = ActiveEsmCell())
            cells.push_back(active);
    }
    std::unordered_map<std::string, size_t> instanceByRef;
    instanceByRef.reserve(world->cell.instances.size());
    for (size_t i = 0; i < world->cell.instances.size(); ++i) {
        const GameInstance &inst = world->cell.instances[i];
        if (inst.refEditorId.empty())
            continue;
        const auto it = instanceByRef.find(inst.refEditorId);
        if (it == instanceByRef.end() ||
            (world->IsInActiveCell(inst) && !world->IsInActiveCell(world->cell.instances[it->second])))
            instanceByRef[inst.refEditorId] = i;
    }
    for (const EsmCell *esmCell : cells) {
        for (const EsmRef &ref : esmCell->refs) {
            const EsmObject *base = world->esm.FindObject(ref.baseFormId);
            if (base == nullptr || (base->type != "NPC_" && base->type != "CREA" && base->type != "LEVC"))
                continue;
            size_t instanceIndex = world->cell.instances.size();
            if (const auto found = instanceByRef.find(ref.editorId); found != instanceByRef.end()) {
                instanceIndex = found->second;
            } else {
                for (size_t i = 0; i < world->cell.instances.size(); ++i) {
                    const GameInstance &inst = world->cell.instances[i];
                    if (inst.refEditorId == ref.editorId && (inst.baseType == base->type || base->type == "LEVC")) {
                        instanceIndex = i;
                        break;
                    }
                }
            }
            if (instanceIndex >= world->cell.instances.size())
                continue;
            if (base->type == "LEVC") {
                const EsmObject *resolved =
                    world->esm.FindObjectByEditorId(world->cell.instances[instanceIndex].baseEditorId);
                if (resolved == nullptr || resolved->type != "CREA")
                    continue;
                base = resolved;
            }
            const std::string refKey = LowerAscii(ref.editorId);
            const PersistentNpcState *savedState = nullptr;
            if (const auto savedIt = persistentNpcs.find(refKey); savedIt != persistentNpcs.end())
                savedState = &savedIt->second;
            if (savedState != nullptr && savedState->hasPendingCell &&
                (esmCell->editorId.empty() || LowerAscii(savedState->pendingCell) != LowerAscii(esmCell->editorId)) &&
                (esmCell->fullName.empty() || LowerAscii(savedState->pendingCell) != LowerAscii(esmCell->fullName)))
                continue; // relocated by PositionCell to a different cell
            const bool isCreature = base->type == "CREA";
            if (isCreature && !base->creature.present)
                continue; // legacy/synthetic CREA without NPDT stays a static visual prop

            NpcEntry entry;
            entry.refEditorId = ref.editorId;
            entry.baseEditorId = base->editorId;
            entry.name = base->fullName.empty() ? base->editorId : base->fullName;
            entry.instanceIndex = instanceIndex;
            entry.initialInventory = ResolveInitialInventory(world->esm, *base, std::max(1, stats.level), rngState);
            entry.config.startPosition = (world->esm.format == EsmPlugin::Starfield &&
                                          instanceIndex < world->cell.instances.size())
                                             ? world->cell.instances[instanceIndex].position
                                             : GameToEnginePoint(ref.position);
            entry.editorPosition = entry.config.startPosition;
            entry.config.visionRange = 15.0f;
            entry.config.loseTargetRange = 25.0f;
            entry.config.eyeHeight = isCreature ? 1.0f : 1.5f;
            entry.config.targetHeight = isCreature ? 0.8f : 1.2f;
            entry.exteriorNpc = world->cell.exterior;
            if (isCreature) {
                const EsmCreatureData &c = base->creature;
                const float level = static_cast<float>(std::clamp(c.level, 1, 50));
                entry.level = std::max(1, c.level);
                entry.maxHealth = c.health > 0 ? static_cast<float>(c.health) : 100.0f;
                entry.armorRating = 0.0f;
                const float attackLow = static_cast<float>(std::min(c.attack[0], c.attack[1]));
                const float attackHigh = static_cast<float>(std::max(c.attack[0], c.attack[1]));
                entry.attackDamage = (attackLow + attackHigh) > 0.0f ? 0.5f * (attackLow + attackHigh)
                                                                     : 4.0f + 1.5f * level;
                if (attackHigh > 0.0f) {
                    entry.attackMin = attackLow > 0.0f ? attackLow : 1.0f;
                    entry.attackMax = std::max(attackHigh, entry.attackMin);
                    entry.attackDamage = 0.5f * (entry.attackMin + entry.attackMax);
                }
                if (c.attributes[RpgAttrAgility] > 0)
                    entry.agility = static_cast<float>(c.attributes[RpgAttrAgility]);
                if (c.attributes[RpgAttrLuck] > 0)
                    entry.luck = static_cast<float>(c.attributes[RpgAttrLuck]);
                entry.hostile = true;
                entry.soulValue = std::max(0, c.soul);
                for (int soundType = 0; soundType < 8; ++soundType)
                    entry.sounds[static_cast<size_t>(soundType)] = ResolveSoundGenPath(base->editorId, soundType);
                entry.soundTimer = 2.5f + 0.45f * static_cast<float>(npcs.size() % 6);
            }
            const EsmAiPackage *wanderPackage = nullptr;
            const EsmAiPackage *travelPackage = nullptr;
            for (const EsmAiPackage &package : base->aiPackages) {
                switch (package.type) {
                case EsmAiPackage::Type::Wander:
                    if (wanderPackage == nullptr)
                        wanderPackage = &package;
                    break;
                case EsmAiPackage::Type::Travel:
                    if (travelPackage == nullptr)
                        travelPackage = &package;
                    break;
                default:
                    break;
                }
                if (entry.aiPackage == "None") {
                    switch (package.type) {
                    case EsmAiPackage::Type::Wander: entry.aiPackage = "Wander"; break;
                    case EsmAiPackage::Type::Travel: entry.aiPackage = "Travel"; break;
                    case EsmAiPackage::Type::Follow: entry.aiPackage = "Follow"; break;
                    case EsmAiPackage::Type::Escort: entry.aiPackage = "Escort"; break;
                    case EsmAiPackage::Type::Activate: entry.aiPackage = "Activate"; break;
                    }
                }
            }
            if (base->type == "NPC_" && EsmPlugin::IsTes4Family(world->esm.format) &&
                base->skyrimNpc.present) {
                LoadSkyrimNpcPackages(*base, entry.skyrimPackages);
            }
            if (world->cell.exterior && navMesh.IsBaked() && entry.skyrimPackages.empty()) {
                // Safe local patrol around the spawn point, sized by the AI_W wander package.
                std::vector<Vec3> patrol;
                const bool isStarfield = world->esm.format == EsmPlugin::Starfield;
                const float snapRadius = isStarfield ? 2.5f : 0.75f;
                const float maxSnapDy = isStarfield ? 2.5f : 1.0f;
                auto addPatrolPoint = [&](Vec3 candidate) {
                    Vec3 snapped;
                    if (!navMesh.FindNearestPoint(candidate, snapped, snapRadius) ||
                        !navMesh.IsPointWalkable(snapped, 0.5f) ||
                        std::fabs(snapped.y - entry.config.startPosition.y) > maxSnapDy)
                        return;
                    for (const Vec3 &existing : patrol) {
                        const float dx = existing.x - snapped.x;
                        const float dz = existing.z - snapped.z;
                        if (dx * dx + dz * dz < 0.04f)
                            return;
                    }
                    patrol.push_back(snapped);
                };
                addPatrolPoint(entry.config.startPosition);
                const float wanderRadius =
                    wanderPackage != nullptr
                        ? std::max(0.75f, std::min(2.5f, std::fabs(float(wanderPackage->distance)) * 0.001f))
                        : (isStarfield ? 3.5f : 1.0f);
                for (int i = 0; i < 4; ++i) {
                    const float angle = 0.7853982f + float(i) * 1.5707963f;
                    addPatrolPoint({entry.config.startPosition.x + std::cos(angle) * wanderRadius,
                                    entry.config.startPosition.y,
                                    entry.config.startPosition.z + std::sin(angle) * wanderRadius});
                }
                if (travelPackage != nullptr) {
                    const Vec3 travelTarget = GameToEnginePoint(travelPackage->position);
                    const float tx = travelTarget.x - entry.config.startPosition.x;
                    const float tz = travelTarget.z - entry.config.startPosition.z;
                    if (tx * tx + tz * tz <= 8.0f * 8.0f)
                        addPatrolPoint(travelTarget);
                }
                if (patrol.size() > 1) {
                    entry.config.patrolPoints = std::move(patrol);
                    if (entry.aiPackage.empty() || entry.aiPackage == "None")
                        entry.aiPackage = "Patrol";
                }
            }
            if (world->esm.format == EsmPlugin::Starfield && entry.config.patrolPoints.empty() &&
                LowerAscii(entry.baseEditorId).find("mannequin") == std::string::npos) {
                const Vec3 s = entry.config.startPosition;
                // First try real Starfield PACK PLDT type-0 (ref) targets in the active cell.
                if (navMesh.IsBaked() && !entry.skyrimPackages.empty()) {
                    std::vector<Vec3> packPoints;
                    Vec3 snappedStart;
                    if (navMesh.FindNearestPoint(s, snappedStart, 3.5f))
                        packPoints.push_back(snappedStart);
                    for (const SkyrimNpcPackage &sp : entry.skyrimPackages) {
                        for (const EsmSkyrimPackageLocation &loc : sp.data.locations) {
                            if (loc.type != 0 || loc.formId == 0)
                                continue;
                            const EsmCell *refCell = nullptr;
                            const EsmRef *targetRef = world->esm.FindRef(loc.formId, &refCell);
                            if (targetRef == nullptr || refCell == nullptr)
                                continue;
                            if (!world->cell.exterior &&
                                LowerAscii(refCell->editorId) != LowerAscii(world->cell.editorId))
                                continue;
                            // Starfield refs are in Z-up metres -> engine Y-up metres (x, z, -y).
                            const Vec3 goal{targetRef->position.x, targetRef->position.z, -targetRef->position.y};
                            Vec3 snappedGoal;
                            if (!navMesh.FindNearestPoint(goal, snappedGoal, 3.5f))
                                continue;
                            const float dx = snappedGoal.x - s.x;
                            const float dz = snappedGoal.z - s.z;
                            if (dx * dx + dz * dz < 0.04f || dx * dx + dz * dz > 60.0f * 60.0f)
                                continue;
                            packPoints.push_back(snappedGoal);
                            break;
                        }
                        if (packPoints.size() > 1)
                            break;
                    }
                    if (packPoints.size() > 1) {
                        entry.config.patrolPoints = std::move(packPoints);
                        entry.config.waypointPauseSeconds = 1.5f + float(npcs.size() % 4u) * 0.75f;
                        if (entry.aiPackage.empty() || entry.aiPackage == "None")
                            entry.aiPackage = "Travel";
                    }
                }
                const float r = 2.0f;
                const std::vector<Vec3> candidates = {
                    s,
                    {s.x + r, s.y, s.z},
                    {s.x + r, s.y, s.z + r},
                    {s.x, s.y, s.z + r},
                };
                if (entry.config.patrolPoints.empty() && navMesh.IsBaked()) {
                    std::vector<Vec3> snappedPatrol;
                    int failNear = 0, failDy = 0, failDup = 0;
                    for (const Vec3 &cand : candidates) {
                        Vec3 snapped;
                        if (!navMesh.FindNearestPoint(cand, snapped, 3.5f)) {
                            ++failNear;
                            continue;
                        }
                        const float maxSnapDy = world->cell.exterior ? 8.0f : 2.5f;
                        if (std::fabs(snapped.y - s.y) > maxSnapDy) {
                            ++failDy;
                            continue;
                        }
                        bool duplicate = false;
                        for (const Vec3 &existing : snappedPatrol) {
                            const float dx = existing.x - snapped.x;
                            const float dz = existing.z - snapped.z;
                            if (dx * dx + dz * dz < 0.04f) {
                                duplicate = true;
                                break;
                            }
                        }
                        if (duplicate) {
                            ++failDup;
                            continue;
                        }
                        snappedPatrol.push_back(snapped);
                    }
                    if (snappedPatrol.size() > 1) {
                        entry.config.patrolPoints = std::move(snappedPatrol);
                        entry.config.waypointPauseSeconds = 1.5f + float(npcs.size() % 4u) * 0.75f;
                    } else if (world->esm.format == EsmPlugin::Starfield) {
                        std::fprintf(stderr,
                                     "openck_engine: sandbox snap failed for %s at (%.2f,%.2f,%.2f): ok=%zu near=%d dy=%d dup=%d\n",
                                     entry.baseEditorId.c_str(), s.x, s.y, s.z, snappedPatrol.size(), failNear,
                                     failDy, failDup);
                    }
                } else if (entry.config.patrolPoints.empty()) {
                    entry.config.patrolPoints = candidates;
                }
                if (!entry.config.patrolPoints.empty() &&
                    (entry.aiPackage.empty() || entry.aiPackage == "None"))
                    entry.aiPackage = "Sandbox";
            }
            entry.resist = BuildResistProfile(*base);
            BuildAttackSpells(*base, entry.attackSpells);
            if (!isCreature) {
                entry.maxHealth = 100.0f;
                entry.armorRating = 0.0f;
                entry.level = std::max(1, base->npcLevel);
                entry.attackDamage = 4.0f + 1.5f * static_cast<float>(std::clamp(base->npcLevel, 1, 30));
                if (const EsmObject *race = world->esm.FindObjectByEditorId(base->raceEditorId);
                    race != nullptr && race->type == "RACE" && race->race.present) {
                    const int genderOffset = base->female ? 1 : 0;
                    const int32_t agility = race->race.attributes[RpgAttrAgility * 2 + genderOffset];
                    const int32_t luck = race->race.attributes[RpgAttrLuck * 2 + genderOffset];
                    if (agility > 0)
                        entry.agility = static_cast<float>(agility);
                    if (luck > 0)
                        entry.luck = static_cast<float>(luck);
                }
                // Overrides stats for auto-calc NPCs (race/class/level), including max health,
                // armor rating, and the strongest resolved weapon's damage.
                PopulateAutocalcNpc(world->esm, *base, entry);
            }
            entry.maxMagicka = isCreature ? std::max(0.0f, static_cast<float>(base->creature.mana))
                                           : std::max(0.0f, entry.intelligence);
            entry.magicka = entry.maxMagicka;
            entry.maxFatigue = 100.0f;
            entry.fatigue = 100.0f;
            const bool dead = defeatedNpcs.count(ref.editorId) != 0;
            entry.health = dead ? 0.0f : entry.maxHealth;
            entry.alive = !dead;
            Vec3 savedPosition{};
            bool hasSavedPosition = false;
            bool relocatedHere = false;
            if (savedState != nullptr) {
                if (savedState->hasPendingCell) {
                    relocatedHere = true;
                    if (savedState->hasPosition) {
                        savedPosition = savedState->position;
                        hasSavedPosition = true;
                    }
                } else if (savedState->hasPosition) {
                    savedPosition = savedState->position;
                    hasSavedPosition = true;
                }
                if (savedState->maxHealth > 0.0f)
                    entry.maxHealth = savedState->maxHealth;
                if (savedState->health >= 0.0f)
                    entry.health = std::min(savedState->health, entry.maxHealth);
                if (!savedState->alive) {
                    entry.alive = false;
                    entry.health = 0.0f;
                } else if (savedState->health >= 0.0f) {
                    entry.alive = entry.alive && entry.health > 0.0f;
                }
                if (savedState->maxMagicka >= 0.0f)
                    entry.maxMagicka = savedState->maxMagicka;
                if (savedState->magicka >= 0.0f)
                    entry.magicka = std::min(savedState->magicka, entry.maxMagicka);
                if (savedState->maxFatigue > 0.0f)
                    entry.maxFatigue = savedState->maxFatigue;
                if (savedState->fatigue >= 0.0f)
                    entry.fatigue = std::min(savedState->fatigue, entry.maxFatigue);
                if (savedState->attackDamage >= 0.0f)
                    entry.attackDamage = savedState->attackDamage;
                if (savedState->armorRating >= 0.0f)
                    entry.armorRating = savedState->armorRating;
                entry.hostile = savedState->hostile;
                entry.talkedToPlayer = savedState->talkedToPlayer;
                entry.disabled = savedState->disabled;
                entry.aiPackageDone = savedState->aiPackageDone;
                if (!savedState->aiPackage.empty())
                    entry.aiPackage = savedState->aiPackage;
                entry.followRef = savedState->followRef;
                entry.alarm = savedState->alarm;
                entry.forcedRun = savedState->forcedRun;
            }
            entry.packages = base->aiPackages;
            if (hasSavedPosition) {
                entry.config.startPosition = savedPosition;
                entry.staticPosition = savedPosition;
            }
            entry.hasAgent = false;
            if (navMesh.IsBaked()) {
                std::string agentError;
                entry.hasAgent = entry.agent.Initialize(navMesh, entry.config, &agentError);
            }
            if (!entry.packages.empty()) {
                if (entry.packageIndex < 0) {
                    UpdateNpcPackageSchedule(entry);
                    if (entry.hasAgent && entry.aiPackage == "Travel" && entry.hasPackageGoal)
                        entry.agent.SetTravelGoal(entry.packageGoal);
                } else if (entry.hasAgent && entry.aiPackage == "Travel" && entry.hasPackageGoal) {
                    entry.agent.SetTravelGoal(entry.packageGoal);
                }
            }
            if (!entry.skyrimPackages.empty() && entry.hasAgent && entry.alive &&
                !(world->esm.format == EsmPlugin::Starfield && !entry.config.patrolPoints.empty())) {
                entry.skyrimScheduleStamp = std::numeric_limits<int>::min();
                entry.skyrimPackageApplied = false;
                UpdateSkyrimNpcPackageSchedule(entry);
            }

            GameInstance &inst = world->cell.instances[instanceIndex];
            entry.staticPosition = hasSavedPosition ? savedPosition : inst.position;
            if (savedState != nullptr && savedState->hasRotation)
                inst.rotation = savedState->rotation;
            if (inst.assembledCharacter && inst.characterIndex >= 0 &&
                static_cast<size_t>(inst.characterIndex) < world->characterInstances.size()) {
                entry.characterIndex = static_cast<size_t>(inst.characterIndex);
                entry.lastCharacterPos = inst.position;
                entry.hasLastCharacterPos = true;
                world->characterInstances[entry.characterIndex].dead = !entry.alive;
            }
            if (!entry.alive) {
                if (hasSavedPosition)
                    inst.position = savedPosition;
                if (inst.body.IsValid()) {
                    world->physics.RemoveBody(inst.body);
                    inst.body = BodyId{};
                }
            } else {
                if (entry.hasAgent) {
                    inst.position = entry.agent.Position();
                    entry.staticPosition = inst.position;
                } else if (hasSavedPosition) {
                    inst.position = savedPosition;
                }
                if (relocatedHere) {
                    inst.disabled = false;
                    if (inst.body.IsValid())
                        world->physics.SetBodyEnabled(inst.body, true);
                }
                if (hasSavedPosition && inst.body.IsValid()) {
                    const float halfY = (inst.baseType == "CREA" ? 0.55f : 0.85f) * inst.scale;
                    world->physics.SetBodyPosition(
                        inst.body, {inst.position.x, inst.position.y + halfY, inst.position.z});
                }
                if (inst.body.IsValid())
                    bodyToNpc[inst.body.value] = npcs.size();
            }
            // hasPendingCell is kept as the NPC's new home cell so the origin cell
            // never spawns a duplicate after the relocated NPC is loaded here.
            npcByRef[entry.refEditorId] = npcs.size();
            npcs.push_back(std::move(entry));
        }
    }

    for (GameInstance &inst : world->cell.instances) {
        if (!world->IsInActiveCell(inst))
            continue;
        if (inst.collected || !IsPickupType(inst.baseType))
            continue;
        if (collectedPickups.count(inst.refEditorId) == 0)
            continue;
        inst.collected = true;
        if (inst.body.IsValid()) {
            world->physics.RemoveBody(inst.body);
            inst.body = BodyId{};
        }
    }

    // NPCs moved by PositionCell into a cell that has no REFR for them are spawned
    // from their persistent record so relocations and their runtime state survive.
    std::vector<std::pair<std::string, PersistentNpcState>> relocatedNpcs;
    for (const auto &entry : persistentNpcs) {
        const PersistentNpcState &state = entry.second;
        if (!state.hasPendingCell || state.pendingCell.empty() || state.baseEditorId.empty())
            continue;
        if (npcByRef.count(entry.first) != 0 || npcByRef.count(state.refEditorId) != 0)
            continue;
        bool cellMatches = false;
        for (const EsmCell *esmCell : cells) {
            if (LowerAscii(state.pendingCell) == LowerAscii(esmCell->editorId) ||
                (!esmCell->fullName.empty() && LowerAscii(state.pendingCell) == LowerAscii(esmCell->fullName))) {
                cellMatches = true;
                break;
            }
        }
        if (cellMatches)
            relocatedNpcs.emplace_back(entry.first, state);
    }
    for (const auto &relocated : relocatedNpcs) {
        const PersistentNpcState &state = relocated.second;
        const EsmObject *base = world->esm.FindObjectByEditorId(state.baseEditorId);
        if (base == nullptr || (base->type != "NPC_" && base->type != "CREA"))
            continue;
        const size_t beforeCount = npcs.size();
        if (!SpawnDynamicActor(*base, state.position, state.hostile, false, 0.0f) || npcs.size() <= beforeCount)
            continue;
        const size_t newIndex = beforeCount;
        NpcEntry &spawned = npcs[newIndex];
        const std::string spawnRef = spawned.refEditorId;
        const std::string canonicalRef = !state.refEditorId.empty() ? state.refEditorId : relocated.first;
        spawned.refEditorId = canonicalRef;
        spawned.hostile = state.hostile;
        spawned.talkedToPlayer = state.talkedToPlayer;
        spawned.alarm = state.alarm;
        spawned.forcedRun = state.forcedRun;
        if (state.maxHealth > 0.0f)
            spawned.maxHealth = state.maxHealth;
        if (state.health >= 0.0f)
            spawned.health = std::min(state.health, spawned.maxHealth);
        else
            spawned.health = spawned.maxHealth;
        if (!state.alive) {
            spawned.alive = false;
            spawned.health = 0.0f;
        } else if (state.health >= 0.0f) {
            spawned.alive = spawned.health > 0.0f;
        }
        if (state.maxMagicka >= 0.0f)
            spawned.maxMagicka = state.maxMagicka;
        if (state.magicka >= 0.0f)
            spawned.magicka = std::min(state.magicka, spawned.maxMagicka);
        if (state.maxFatigue > 0.0f)
            spawned.maxFatigue = state.maxFatigue;
        if (state.fatigue >= 0.0f)
            spawned.fatigue = std::min(state.fatigue, spawned.maxFatigue);
        if (state.attackDamage >= 0.0f)
            spawned.attackDamage = state.attackDamage;
        if (state.armorRating >= 0.0f)
            spawned.armorRating = state.armorRating;
        spawned.staticPosition = state.position;
        spawned.config.startPosition = state.position;
        spawned.packages = base->aiPackages;
        if (!spawned.packages.empty()) {
            spawned.packageIndex = -1;
            UpdateNpcPackageSchedule(spawned);
        }
        if (!state.aiPackage.empty())
            spawned.aiPackage = state.aiPackage;
        if (!state.followRef.empty())
            spawned.followRef = state.followRef;
        if (spawned.instanceIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[spawned.instanceIndex];
            inst.refEditorId = canonicalRef;
            inst.position = state.position;
            if (state.hasRotation)
                inst.rotation = state.rotation;
            if (!spawned.alive && inst.body.IsValid()) {
                world->physics.RemoveBody(inst.body);
                inst.body = BodyId{};
            }
        }
        if (spawned.characterIndex < world->characterInstances.size()) {
            CharacterInstance &ci = world->characterInstances[spawned.characterIndex];
            ci.refEditorId = canonicalRef;
            ci.dead = !spawned.alive;
        }
        npcByRef.erase(spawnRef);
        npcByRef[canonicalRef] = newIndex;
        const std::string spawnKey = LowerAscii(spawnRef);
        if (spawnKey != LowerAscii(canonicalRef)) {
            const auto stale = persistentNpcs.find(spawnKey);
            if (stale != persistentNpcs.end() && stale->second.refEditorId == spawnRef)
                persistentNpcs.erase(stale);
        }
    }
    ProjectInteriorSkyrimNpcs();
    SyncNpcSnapshots();
    return true;
}

bool GameSession::Impl::SpawnDynamicActor(const EsmObject &base, const Vec3 &enginePosition, bool hostile,
                                          bool summoned, float summonDuration)
{
    if (!world || (base.type != "NPC_" && base.type != "CREA"))
        return false;
    const bool isCreature = base.type == "CREA";
    if (isCreature && !base.creature.present)
        return false;
    std::string buildError;
    const long long modelIndexLL =
        isCreature ? EnsureCreatureModel(*world, base, &buildError) : EnsureCharacterModel(*world, base, &buildError);
    if (modelIndexLL < 0 || static_cast<size_t>(modelIndexLL) >= world->characterModels.size())
        return false;
    const size_t modelIndex = static_cast<size_t>(modelIndexLL);
    const CharacterModel &cm = world->characterModels[modelIndex];
    auto animator = CreateCharacterAnimator(*world, cm);
    if (!animator)
        return false;
    const std::string refId = base.editorId + "_spawn_" + std::to_string(++dynamicActorSerial);
    const size_t instanceIndex = world->cell.instances.size();
    const size_t charIndex = world->characterInstances.size();
    {
        CharacterInstance ci;
        ci.modelIndex = modelIndex;
        ci.refEditorId = refId;
        ci.baseEditorId = base.editorId;
        ci.cellExterior = world->cell.exterior;
        ci.cellGridX = world->cell.gridX;
        ci.cellGridY = world->cell.gridY;
        ci.dead = false;
        ci.anim = std::move(animator);
        world->characterInstances.push_back(std::move(ci));
    }
    {
        GameInstance inst;
        inst.assembledCharacter = true;
        inst.characterModelIndex = modelIndex;
        inst.characterIndex = static_cast<int32_t>(charIndex);
        inst.baseEditorId = base.editorId;
        inst.baseType = base.type;
        inst.refEditorId = refId;
        inst.position = enginePosition;
        inst.rotation = Quat{};
        inst.cellExterior = world->cell.exterior;
        inst.cellGridX = world->cell.gridX;
        inst.cellGridY = world->cell.gridY;
        world->cell.instances.push_back(std::move(inst));
    }
    NpcEntry entry;
    entry.refEditorId = refId;
    entry.baseEditorId = base.editorId;
    entry.name = base.fullName.empty() ? base.editorId : base.fullName;
    entry.instanceIndex = instanceIndex;
    entry.characterIndex = charIndex;
    entry.initialInventory = ResolveInitialInventory(world->esm, base, std::max(1, stats.level), rngState);
    entry.config.startPosition = enginePosition;
    entry.config.visionRange = 15.0f;
    entry.config.loseTargetRange = 25.0f;
    entry.config.eyeHeight = isCreature ? 1.0f : 1.5f;
    entry.config.targetHeight = isCreature ? 0.8f : 1.2f;
    entry.exteriorNpc = world->cell.exterior;
    if (isCreature) {
        const EsmCreatureData &c = base.creature;
        const float level = static_cast<float>(std::clamp(c.level, 1, 50));
        entry.level = std::max(1, c.level);
        entry.maxHealth = c.health > 0 ? static_cast<float>(c.health) : 100.0f;
        entry.armorRating = 0.0f;
        const float attackLow = static_cast<float>(std::min(c.attack[0], c.attack[1]));
        const float attackHigh = static_cast<float>(std::max(c.attack[0], c.attack[1]));
        entry.attackDamage = (attackLow + attackHigh) > 0.0f ? 0.5f * (attackLow + attackHigh) : 4.0f + 1.5f * level;
        if (attackHigh > 0.0f) {
            entry.attackMin = attackLow > 0.0f ? attackLow : 1.0f;
            entry.attackMax = std::max(attackHigh, entry.attackMin);
            entry.attackDamage = 0.5f * (entry.attackMin + entry.attackMax);
        }
        if (c.attributes[RpgAttrAgility] > 0)
            entry.agility = static_cast<float>(c.attributes[RpgAttrAgility]);
        if (c.attributes[RpgAttrLuck] > 0)
            entry.luck = static_cast<float>(c.attributes[RpgAttrLuck]);
        entry.soulValue = std::max(0, c.soul);
        for (int soundType = 0; soundType < 8; ++soundType)
            entry.sounds[static_cast<size_t>(soundType)] = ResolveSoundGenPath(base.editorId, soundType);
        entry.soundTimer = 2.5f + 0.45f * static_cast<float>(npcs.size() % 6);
    } else {
        entry.maxHealth = 100.0f;
        entry.armorRating = 0.0f;
        entry.level = std::max(1, base.npcLevel);
        entry.attackDamage = 4.0f + 1.5f * static_cast<float>(std::clamp(base.npcLevel, 1, 30));
        if (const EsmObject *race = world->esm.FindObjectByEditorId(base.raceEditorId);
            race != nullptr && race->type == "RACE" && race->race.present) {
            const int genderOffset = base.female ? 1 : 0;
            const int32_t agility = race->race.attributes[RpgAttrAgility * 2 + genderOffset];
            const int32_t luck = race->race.attributes[RpgAttrLuck * 2 + genderOffset];
            if (agility > 0)
                entry.agility = static_cast<float>(agility);
            if (luck > 0)
                entry.luck = static_cast<float>(luck);
        }
        PopulateAutocalcNpc(world->esm, base, entry);
    }
    entry.maxMagicka = isCreature ? std::max(0.0f, static_cast<float>(base.creature.mana))
                                   : std::max(0.0f, entry.intelligence);
    entry.magicka = entry.maxMagicka;
    entry.maxFatigue = 100.0f;
    entry.fatigue = 100.0f;
    entry.health = entry.maxHealth;
    entry.alive = true;
    entry.hostile = hostile;
    entry.summoned = summoned;
    entry.summonTimer = summonDuration;
    entry.resist = BuildResistProfile(base);
    BuildAttackSpells(base, entry.attackSpells);
    entry.hasAgent = false;
    if (navMesh.IsBaked()) {
        std::string agentError;
        entry.hasAgent = entry.agent.Initialize(navMesh, entry.config, &agentError);
    }
    npcByRef[entry.refEditorId] = npcs.size();
    npcs.push_back(std::move(entry));
    SyncNpcSnapshots();
    ++worldRevision;
    return true;
}

bool GameSession::Impl::LoadCell(const std::string &cellId, std::string *error, bool exterior, int32_t gridX,
                                 int32_t gridY)
{
    EsmPlugin carriedEsm;
    if (world != nullptr)
        carriedEsm = std::move(world->esm);
    auto newWorld = std::make_unique<GameWorld>();
    std::string loadError;
    newWorld->playerLevel = std::max(1, stats.level);
    newWorld->leveledRngState = rngState;
    const auto tWorldLoadStart = std::chrono::steady_clock::now();
    const bool loaded = exterior ? LoadGameWorld(gameJsonPath, *newWorld, loadError, cellId, gridX, gridY,
                                                 &carriedEsm, &loadOptions)
                                 : LoadGameWorld(gameJsonPath, *newWorld, loadError, cellId,
                                                 std::numeric_limits<int32_t>::min(),
                                                 std::numeric_limits<int32_t>::min(), &carriedEsm, &loadOptions);
    const double worldLoadMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tWorldLoadStart).count();
    if (!loaded) {
        if (world != nullptr) {
            if (!newWorld->esm.cells.empty())
                world->esm = std::move(newWorld->esm);
            else if (!carriedEsm.cells.empty())
                world->esm = std::move(carriedEsm);
        }
        return Fail(error, loadError);
    }
    world = std::move(newWorld);
    rngState = world->leveledRngState;
    cellEditorId = world->cell.editorId;
    chargenMenu = ChargenMenu::None;
    sayRemaining = 0.0f;
    modalMessageOpen = false;
    modalMessage.clear();
    dialogueSystem.SetPlugin(&world->esm);
    RefreshItemTypes();
    RefreshTimeScale();
    RefreshSpellbook();
    doorMotions.clear();
    pendingDoor.active = false;
    RestoreOpenedDoors();
    RestoreDroppedPickups();
    const auto tNavStart = std::chrono::steady_clock::now();
    std::string navErr;
    if (!BuildNavMesh(&navErr)) {
        if (!navErr.empty())
            std::fprintf(stderr, "openck_engine: navmesh bake skipped: %s\n", navErr.c_str());
        navMesh.Clear(); // NPC-free retail cells still play when navmesh baking has no walkable area
    }
    const double navMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tNavStart).count();
    if (worldLoadMs + navMs >= 500.0) {
        std::fprintf(stderr, "openck_engine: session_timing: world=%.0fms navmesh=%.0fms\n",
                     worldLoadMs, navMs);
    }
    if (!InitNpcs(error))
        return false;
    SyncObjectScripts();
    ReapplyDisabledRefs();
    dialogue = DialogueState{};
    openContainer = ContainerPanel{};
    dialogueServices = 0;
    dialogueTravelNames.clear();
    dialogueTravelDests.clear();
    hitMarkerTimer = 0.0f;
    recoilOffset = 0.0f;
    meleeCooldown = 0.0f;
    swimming = false;
    airborne = false;
    hasSafePlayerPos = false;
    fallPeakY = 0.0f;
    weatherManual = false;
    RefreshWeatherFromRegion(true);
    ++worldRevision;
    return true;
}

void GameSession::Impl::SyncNpcSnapshots()
{
    CaptureNpcRuntimeState();
    npcSnapshots.clear();
    npcSnapshots.reserve(npcs.size());
    for (const NpcEntry &entry : npcs) {
        NpcSnapshot snap;
        snap.refEditorId = entry.refEditorId;
        snap.baseEditorId = entry.baseEditorId;
        snap.name = entry.name;
        snap.aiPackage = entry.aiPackage;
        if (entry.alive) {
            snap.position = NpcPosition(entry);
        } else if (world && entry.instanceIndex < world->cell.instances.size()) {
            snap.position = world->cell.instances[entry.instanceIndex].position;
        }
        snap.health = entry.health;
        snap.maxHealth = entry.maxHealth;
        snap.fatigue = entry.fatigue;
        snap.maxFatigue = entry.maxFatigue;
        snap.magicka = entry.magicka;
        snap.maxMagicka = entry.maxMagicka;
        snap.attackDamage = entry.attackDamage;
        snap.armorRating = entry.armorRating;
        snap.alive = entry.alive;
        snap.disabled = entry.disabled;
        snap.summoned = entry.summoned;
        snap.aiPackageDone = entry.aiPackageDone;
        snap.alarm = entry.alarm;
        snap.forcedRun = entry.forcedRun;
        snap.hostile = entry.hostile;
        snap.paralyzed = NpcHasEffect(entry, RpgEffect::Paralyze);
        snap.knockoutTimer = entry.knockoutTimer;
        snap.activeEffects = static_cast<int>(entry.activeEffects.size());
        snap.state = NpcState(entry);
        npcSnapshots.push_back(std::move(snap));
    }
}

bool GameSession::Impl::DamageNpc(size_t index, float damage, Vec3 hitDirection)
{
    if (index >= npcs.size() || !npcs[index].alive)
        return false;
    NpcEntry &npc = npcs[index];
    if (damage > 0.0f)
        npc.hostile = true;
    npc.health = std::max(0.0f, npc.health - std::max(0.0f, damage));
    bool defeated = false;
    if (npc.health <= 0.0f) {
        npc.health = 0.0f;
        npc.alive = false;
        defeated = true;
        defeatedNpcs.insert(npc.refEditorId);
        if (npc.soulValue > 0 && npc.soulTrapped) {
            TryFillSoulGem(npc.soulValue, npc.baseEditorId);
            npc.soulTrapped = false;
            npc.soulTrapTimer = 0.0f;
        }
        QueueNpcSound(npc, 6, 0.8f);
        if (world && npc.instanceIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[npc.instanceIndex];
            inst.position = NpcPosition(npc);
            if (inst.body.IsValid()) {
                world->physics.RemoveBody(inst.body);
                inst.body = BodyId{};
            }
        }
        if (dialogue.active && dialogue.npcRefEditorId == npc.refEditorId)
            dialogue = DialogueState{};
        if (npc.characterIndex < world->characterInstances.size())
            world->characterInstances[npc.characterIndex].dead = true;
        SpawnNpcRagdoll(index, hitDirection);
        const std::string deadRef = npc.refEditorId;
        const EsmObject *deadBase = world != nullptr ? world->esm.FindObjectByEditorId(npc.baseEditorId) : nullptr;
        if (deadBase != nullptr && deadBase->type == "NPC_" && !npc.summoned && owner != nullptr &&
            HasWitness(NpcPosition(npc), 30.0f))
            owner->AddBounty(1000, "murder");
        SyncNpcSnapshots();
        TriggerObjectEvent(deadRef, "ondeath");
        TriggerObjectEvent(deadRef, "onmurder");
    }
    SyncNpcSnapshots();
    return defeated;
}

void GameSession::Impl::SpawnNpcRagdoll(size_t index, Vec3 hitDirection)
{
    if (world == nullptr || index >= npcs.size())
        return;
    const NpcEntry &npc = npcs[index];
    if (npc.characterIndex >= world->characterInstances.size() || npc.instanceIndex >= world->cell.instances.size())
        return;
    CharacterInstance &ci = world->characterInstances[npc.characterIndex];
    if (ci.ragdoll != nullptr || ci.anim == nullptr)
        return;
    const GameInstance &inst = world->cell.instances[npc.instanceIndex];
    std::vector<anim::Mat4> boneWorlds;
    std::vector<anim::Mat4> ignoredSkinning;
    if (!ci.anim->EvaluatePalette(boneWorlds, ignoredSkinning) ||
        boneWorlds.size() != ci.anim->GetSkeleton().bones.size())
        return;
    const float scale = std::isfinite(inst.scale) && inst.scale > 0.0f ? inst.scale : 1.0f;
    const anim::Mat4 model = anim::Mat4::FromTRS(inst.position, inst.rotation, {scale, scale, scale});
    for (anim::Mat4 &boneWorld : boneWorlds)
        boneWorld = model * boneWorld;
    auto ragdoll = std::make_unique<Ragdoll>();
    std::string ragdollError;
    if (!ragdoll->Create(world->physics, ci.anim->GetSkeleton(), boneWorlds, ragdollError))
        return; // incompatible rig (creature/non-humanoid): keep the Dead animation fallback
    if (Length(hitDirection) > 1.0e-4f)
        ragdoll->ApplyImpulse(Scale(Normalize(hitDirection), kRagdollDeathImpulse));
    ci.ragdoll = std::move(ragdoll);
}

bool GameSession::Impl::HasClearLineToNpc(Vec3 origin, Vec3 target, size_t npcIndex) const
{
    const Vec3 delta = Sub(target, origin);
    if (Length(delta) <= 1.0e-4f)
        return true;
    const RayHit hit = world->physics.CastRay(origin, delta);
    if (!hit.hit || hit.fraction >= 0.995f)
        return true;
    const auto it = bodyToNpc.find(hit.body.value);
    return it != bodyToNpc.end() && it->second == npcIndex;
}

float GameSession::Impl::PlayerArmorRating() const
{
    if (!world)
        return 0.0f;
    float rating = 0.0f;
    for (const auto &slot : equipment) {
        if (slot.first == "WEAP" || slot.first == "ARMO" || slot.first == "AMMO" || slot.second.empty())
            continue;
        const EsmObject *obj = world->esm.FindObjectByEditorId(slot.second);
        if (obj == nullptr || obj->type != "ARMO" || !obj->armor.present)
            continue;
        const float armorSkill =
            rpgRules ? RpgSystem::EffectiveSkill(rpg, RpgSystem::ArmorSkillForItem(world->esm, obj->armor)) : 30.0f;
        rating += RpgSystem::ArmorRatingFromItem(obj->armor, armorSkill) *
                  RpgSystem::ArmorRatingWeightForSlot(obj->armor.type);
    }
    return rating;
}

float GameSession::Impl::GameSettingFloat(const char *name, float fallback) const
{
    float value = fallback;
    if (world != nullptr && name != nullptr && world->esm.GetGameSettingFloat(name, value))
        return value;
    return fallback;
}

int GameSession::Impl::GameSettingInt(const char *name, int fallback) const
{
    int value = fallback;
    if (world != nullptr && name != nullptr && world->esm.GetGameSettingInt(name, value))
        return value;
    return fallback;
}

float GameSession::Impl::PlayerFatigueTerm() const
{
    const float normalized =
        stats.maxStamina > 0.0f ? std::max(0.0f, std::min(1.0f, stats.stamina / stats.maxStamina)) : 1.0f;
    return GameSettingFloat("fFatigueBase", 1.25f) -
           GameSettingFloat("fFatigueMult", 0.5f) * (1.0f - normalized);
}

float GameSession::Impl::NpcFatigueTerm(const NpcEntry &npc) const
{
    const float normalized =
        npc.maxFatigue > 0.0f ? std::max(0.0f, std::min(1.0f, npc.fatigue / npc.maxFatigue)) : 1.0f;
    return GameSettingFloat("fFatigueBase", 1.25f) -
           GameSettingFloat("fFatigueMult", 0.5f) * (1.0f - normalized);
}

int GameSession::Impl::NextRoll0To99()
{
    rngState = rngState * 1664525u + 1013904223u;
    return static_cast<int>((rngState >> 16) % 100u);
}

GameSession::Impl::PersuasionRatings GameSession::Impl::ComputePersuasionRatings(
    bool isPlayer, float fatigueTerm, float personality, float luck, int reputation, int level, float speechcraft,
    float mercantile) const
{
    const float persTerm = personality / GameSettingFloat("fPersonalityMod", 5.0f);
    const float luckTerm = luck / GameSettingFloat("fLuckMod", 10.0f);
    const float repTerm = static_cast<float>(reputation) * GameSettingFloat("fReputationMod", 1.0f);
    const float levelTerm = static_cast<float>(level) * GameSettingFloat("fLevelMod", 5.0f);
    PersuasionRatings ratings;
    ratings.rating1 = (repTerm + luckTerm + persTerm + speechcraft) * fatigueTerm;
    if (isPlayer) {
        ratings.rating2 = ratings.rating1 + levelTerm;
        ratings.rating3 = (mercantile + luckTerm + persTerm) * fatigueTerm;
    } else {
        ratings.rating2 = (levelTerm + repTerm + luckTerm + persTerm + speechcraft) * fatigueTerm;
        ratings.rating3 = (mercantile + repTerm + luckTerm + persTerm) * fatigueTerm;
    }
    return ratings;
}

// Port of OpenMW MechanicsManager::getPersuasionDispositionChange: type 0 Admire, 1 Intimidate,
// 2 Taunt, 3/4/5 Bribe(10/100/1000).
bool GameSession::Impl::PersuasionChange(NpcEntry &npc, int type, bool &success, int &tempChange, int &permChange)
{
    success = false;
    tempChange = 0;
    permChange = 0;
    const int currentDisposition = DialogueDispositionFor(npc);
    const float d = 1.0f - 0.02f * std::abs(static_cast<float>(currentDisposition - 50));
    const float speech = rpgRules ? RpgSystem::EffectiveSkill(rpg, RpgSkillSpeechcraft) : 5.0f;
    const float mercantile = rpgRules ? RpgSystem::EffectiveSkill(rpg, RpgSkillMercantile) : 5.0f;
    const float personality = rpgRules ? RpgSystem::EffectiveAttribute(rpg, RpgAttrPersonality) : 40.0f;
    const float luck = rpgRules ? RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck) : 40.0f;
    const float playerFatigue = PlayerFatigueTerm();
    const float npcFatigue = NpcFatigueTerm(npc);
    const PersuasionRatings playerRatings = ComputePersuasionRatings(
        true, playerFatigue, personality, luck, rpg.reputation, stats.level, speech, mercantile);
    const PersuasionRatings npcRatings = ComputePersuasionRatings(false, npcFatigue, npc.personality, npc.luck,
                                                                   npc.reputation, npc.level, npc.speechcraft,
                                                                   npc.mercantile);
    float target1 = d * (playerRatings.rating1 - npcRatings.rating1 + 50.0f);
    float target2 = d * (playerRatings.rating2 - npcRatings.rating2 + 50.0f);
    float bribeMod = GameSettingFloat("fBribe10Mod", 35.0f);
    if (type == 4)
        bribeMod = GameSettingFloat("fBribe100Mod", 75.0f);
    else if (type == 5)
        bribeMod = GameSettingFloat("fBribe1000Mod", 150.0f);
    float target3 = d * (playerRatings.rating3 - npcRatings.rating3 + 50.0f) + bribeMod;

    const float minChance = static_cast<float>(GameSettingInt("iPerMinChance", 5));
    const float minChange = static_cast<float>(GameSettingInt("iPerMinChange", 10));
    const float dieRollMult = GameSettingFloat("fPerDieRollMult", 0.3f);
    const float tempMult = GameSettingFloat("fPerTempMult", 1.0f);
    float x = 0.0f;
    float y = 0.0f;
    const int roll = NextRoll0To99();

    if (type == 0) {
        target1 = std::max(minChance, target1);
        success = roll <= target1;
        const float c = std::floor(dieRollMult * (target1 - static_cast<float>(roll)));
        x = success ? std::max(minChange, c) : c;
    } else if (type == 1) {
        target2 = std::max(minChance, target2);
        success = roll <= target2;
        const float r = static_cast<float>(roll) != target2
                            ? std::floor(target2 - static_cast<float>(roll))
                            : 1.0f;
        if (roll <= target2) {
            const float s = std::floor(r * dieRollMult * tempMult);
            npc.fleeAi = std::clamp(npc.fleeAi + static_cast<int>(std::max(minChange, s)), 0, 100);
            npc.fightAi = std::clamp(npc.fightAi + static_cast<int>(std::min(-minChange, -s)), 0, 100);
        }
        const float c = -std::abs(std::floor(r * dieRollMult));
        if (success) {
            if (std::abs(c) < minChange) {
                x = minChange;
                y = x;
            } else {
                x = -std::floor(c * tempMult);
                y = c;
            }
        } else {
            x = std::floor(c * tempMult);
            y = c;
        }
    } else if (type == 2) {
        target1 = std::max(minChance, target1);
        success = roll <= target1;
        const float c = std::abs(std::floor(target1 - static_cast<float>(roll)));
        if (success) {
            const float s = c * dieRollMult * tempMult;
            npc.fleeAi =
                std::clamp(npc.fleeAi + std::min(-static_cast<int>(minChange), -static_cast<int>(s)), 0, 100);
            npc.fightAi =
                std::clamp(npc.fightAi + std::max(static_cast<int>(minChange), static_cast<int>(s)), 0, 100);
        }
        x = std::floor(-c * dieRollMult);
        if (success && std::abs(x) < minChange)
            x = -minChange;
    } else {
        target3 = std::max(minChance, target3);
        success = roll <= target3;
        const float c = std::floor((target3 - static_cast<float>(roll)) * dieRollMult);
        x = success ? std::max(minChange, c) : c;
    }

    if (type == 1) {
        tempChange = static_cast<int>(x);
        if (currentDisposition + tempChange > 100)
            tempChange = 100 - currentDisposition;
        else if (currentDisposition + tempChange < 0)
            tempChange = -currentDisposition;
        permChange = success ? -static_cast<int>(static_cast<float>(tempChange) / tempMult)
                             : static_cast<int>(y);
    } else {
        tempChange = static_cast<int>(x * tempMult);
        if (currentDisposition + tempChange > 100)
            tempChange = 100 - currentDisposition;
        else if (currentDisposition + tempChange < 0)
            tempChange = -currentDisposition;
        permChange = static_cast<int>(static_cast<float>(tempChange) / tempMult);
    }
    return true;
}

bool GameSession::Impl::ConsumeEnchantedItemCharge(const std::string &itemId)
{
    const auto costIt = enchantedItemCastCosts.find(itemId);
    if (costIt == enchantedItemCastCosts.end())
        return false;
    const int cost = std::max(1, costIt->second);
    auto chargeIt = enchantedItemCharges.find(itemId);
    if (chargeIt == enchantedItemCharges.end() || chargeIt->second < cost)
        return false;
    chargeIt->second -= cost;
    return true;
}

int GameSession::Impl::CountDiseaseSpells(int spellType) const
{
    if (!world)
        return 0;
    int count = 0;
    for (const std::string &id : learnedSpells) {
        const EsmObject *spell = world->esm.FindObjectByEditorId(id);
        if (spell != nullptr && spell->type == "SPEL" && spell->spell.present && spell->spell.type == spellType)
            ++count;
    }
    return count;
}

void GameSession::Impl::RemoveEffectsBySource(const std::string &sourceLower)
{
    if (sourceLower.empty())
        return;
    rpg.activeEffects.erase(std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                                           [&](const RpgActiveEffect &fx) {
                                               return LowerAscii(fx.sourceSpell) == sourceLower;
                                           }),
                            rpg.activeEffects.end());
}

void GameSession::Impl::ShowModalMessage(const std::string &text)
{
    if (text.empty())
        return;
    modalMessage = text;
    modalMessageOpen = true;
    lastMessage = text;
    PushNotification(notifications, text);
}

void GameSession::Impl::ApplyDiseaseSpell(const EsmObject &spell)
{
    if (spell.type != "SPEL" || !spell.spell.present || spell.spell.effects.empty())
        return;
    const std::string source = LowerAscii(spell.editorId);
    for (const RpgActiveEffect &fx : rpg.activeEffects) {
        if (LowerAscii(fx.sourceSpell) == source && fx.remaining > 0.0f)
            return;
    }
    for (const EsmSpellEffect &effect : spell.spell.effects) {
        RpgActiveEffect active;
        active.effectIndex = effect.effectIndex;
        active.effectName = RpgSystem::EffectName(effect.effectIndex);
        active.sourceSpell = source;
        active.magnitude = RpgSystem::EffectMagnitude(effect);
        active.remaining = 1.0e9f;
        active.duration = active.remaining;
        if (effect.effectIndex == RpgEffect::DrainAttribute || effect.effectIndex == RpgEffect::FortifyAttribute ||
            effect.effectIndex == RpgEffect::DamageAttribute || effect.effectIndex == RpgEffect::AbsorbAttribute)
            active.attribute = effect.attribute;
        else if (effect.effectIndex == RpgEffect::DrainSkill || effect.effectIndex == RpgEffect::FortifySkill ||
                 effect.effectIndex == RpgEffect::DamageSkill || effect.effectIndex == RpgEffect::AbsorbSkill)
            active.skill = effect.skill;
        rpg.activeEffects.push_back(std::move(active));
    }
}

ScriptResistProfile GameSession::Impl::BuildResistProfile(const EsmObject &base) const
{
    ScriptResistProfile profile;
    if (world == nullptr)
        return profile;
    auto addSpells = [&](const EsmObject *owner) {
        if (owner == nullptr)
            return;
        for (const std::string &spellId : owner->spells) {
            const EsmObject *spell = world->esm.FindObjectByEditorId(spellId);
            if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present)
                continue;
            for (const EsmSpellEffect &fx : spell->spell.effects) {
                const float magnitude = RpgSystem::EffectMagnitude(fx);
                switch (fx.effectIndex) {
                case RpgEffect::ResistFire: profile.fire += magnitude; break;
                case RpgEffect::WeaknessToFire: profile.fire -= magnitude; break;
                case RpgEffect::ResistFrost: profile.frost += magnitude; break;
                case RpgEffect::WeaknessToFrost: profile.frost -= magnitude; break;
                case RpgEffect::ResistShock: profile.shock += magnitude; break;
                case RpgEffect::WeaknessToShock: profile.shock -= magnitude; break;
                case RpgEffect::ResistMagicka: profile.magicka += magnitude; break;
                case RpgEffect::WeaknessToMagicka: profile.magicka -= magnitude; break;
                case RpgEffect::ResistPoison: profile.poison += magnitude; break;
                case RpgEffect::WeaknessToPoison: profile.poison -= magnitude; break;
                case RpgEffect::ResistParalysis: profile.paralysis += magnitude; break;
                case RpgEffect::Reflect: profile.reflect += magnitude; break;
                case RpgEffect::SpellAbsorption: profile.absorb += magnitude; break;
                default: break;
                }
            }
        }
    };
    addSpells(&base);
    addSpells(world->esm.FindObjectByEditorId(base.raceEditorId));
    return profile;
}

void GameSession::Impl::BuildAttackSpells(const EsmObject &base, std::vector<std::string> &out) const
{
    out.clear();
    if (world == nullptr)
        return;
    for (const std::string &spellId : base.spells) {
        const EsmObject *spell = world->esm.FindObjectByEditorId(spellId);
        if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present || spell->spell.type != 0 ||
            spell->spell.effects.empty())
            continue;
        bool harmful = false;
        for (const EsmSpellEffect &fx : spell->spell.effects) {
            if (IsDirectDamageSpellEffect(fx.effectIndex) ||
                EsmMagicEffectIsHarmful(world->esm, fx.effectIndex)) {
                harmful = true;
                break;
            }
        }
        if (harmful)
            out.push_back(spell->editorId);
    }
}

bool GameSession::Impl::HasCorprusInternal() const
{
    if (world == nullptr)
        return false;
    for (const std::string &id : learnedSpells) {
        const EsmObject *spell = world->esm.FindObjectByEditorId(id);
        if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present)
            continue;
        for (const EsmSpellEffect &fx : spell->spell.effects) {
            if (fx.effectIndex == RpgEffect::Corprus)
                return true;
        }
    }
    return false;
}

bool GameSession::Impl::TryInfectFromNpcBaseInternal(const std::string &baseEditorId)
{
    if (world == nullptr || baseEditorId.empty())
        return false;
    const EsmObject *base = world->esm.FindObjectByEditorId(baseEditorId);
    if (base == nullptr || (base->type != "NPC_" && base->type != "CREA"))
        return false;
    const float gmst = GameSettingFloat("fDiseaseXferChance", 2.5f);
    bool infected = false;
    for (const std::string &spellId : base->spells) {
        const EsmObject *spell = world->esm.FindObjectByEditorId(spellId);
        if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present)
            continue;
        bool already = false;
        for (const std::string &known : learnedSpells) {
            if (LowerAscii(known) == LowerAscii(spell->editorId)) {
                already = true;
                break;
            }
        }
        if (already)
            continue;
        bool corprus = false;
        for (const EsmSpellEffect &fx : spell->spell.effects) {
            if (fx.effectIndex == RpgEffect::Corprus)
                corprus = true;
        }
        if (!corprus && spell->spell.type != 2 && spell->spell.type != 3)
            continue;
        const float resist = RpgSystem::DiseaseResistanceChance(rpg, spell->spell.type, corprus);
        const int x = static_cast<int>(gmst * 100.0f * resist);
        rngState = rngState * 1664525u + 1013904223u;
        const int roll = static_cast<int>((rngState >> 16) % 10000u);
        if (roll >= x)
            continue;
        learnedSpells.push_back(spell->editorId);
        ApplyDiseaseSpell(*spell);
        if (!isVampire && LowerAscii(spell->editorId).find("vampire blood") != std::string::npos && vampirismDays <= 0.0f) {
            vampirismDays = 0.001f;
            PushNotification(notifications, "You feel feverish... you may have contracted vampirism.");
        }
        RefreshSpellbook();
        PushNotification(notifications, "You have contracted " +
                                            (spell->fullName.empty() ? spell->editorId : spell->fullName) + ".");
        infected = true;
    }
    return infected;
}

void GameSession::Impl::DespawnSummonedNpcs()
{
    bool changed = false;
    for (NpcEntry &npc : npcs) {
        if (!npc.summoned || !npc.alive)
            continue;
        npc.alive = false;
        npc.health = 0.0f;
        npc.summonTimer = 0.0f;
        SetRefEnabledInternal(npc.refEditorId, false);
        changed = true;
    }
    if (changed)
        SyncNpcSnapshots();
}

void GameSession::Impl::ApplyCuresFromEffects(const std::vector<EsmSpellEffect> &effects)
{
    bool cureCommon = false, cureBlight = false, cureCorprus = false, cureCurse = false;
    bool curePoison = false, cureParalyze = false, dispel = false;
    for (const EsmSpellEffect &effect : effects) {
        switch (effect.effectIndex) {
        case RpgEffect::CureCommonDisease: cureCommon = true; break;
        case RpgEffect::CureBlightDisease: cureBlight = true; break;
        case RpgEffect::CureCorprusDisease: cureCorprus = true; break;
        case RpgEffect::RemoveCurse: cureCurse = true; break;
        case RpgEffect::CurePoison: curePoison = true; break;
        case RpgEffect::CureParalyzation: cureParalyze = true; break;
        case RpgEffect::Dispel: dispel = true; break;
        default: break;
        }
    }
    if (cureCommon || cureBlight || cureCorprus || cureCurse) {
        auto spellHasCorprus = [](const EsmObject &spell) {
            for (const EsmSpellEffect &fx : spell.spell.effects) {
                if (fx.effectIndex == RpgEffect::Corprus)
                    return true;
            }
            return false;
        };
        for (auto it = learnedSpells.begin(); it != learnedSpells.end();) {
            const EsmObject *spell = world != nullptr ? world->esm.FindObjectByEditorId(*it) : nullptr;
            bool remove = false;
            if (spell != nullptr && spell->type == "SPEL" && spell->spell.present) {
                if (spellHasCorprus(*spell)) {
                    // Corprus is incurable by ordinary disease cures; only CureCorprusDisease removes it.
                    remove = cureCorprus;
                } else if (cureCommon && spell->spell.type == 3) {
                    remove = true;
                } else if (cureBlight && spell->spell.type == 2) {
                    remove = true;
                } else if (cureCurse && spell->spell.type == 4) {
                    remove = true;
                }
            }
            if (remove) {
                RemoveEffectsBySource(LowerAscii(*it));
                it = learnedSpells.erase(it);
            } else {
                ++it;
            }
        }
        RefreshSpellbook();
        if (!isVampire && (cureCommon || cureBlight || cureCorprus)) {
            bool hasVampireBlood = false;
            for (const std::string &id : learnedSpells) {
                if (LowerAscii(id).find("vampire blood") != std::string::npos)
                    hasVampireBlood = true;
            }
            if (!hasVampireBlood)
                vampirismDays = 0.0f;
        }
    }
    if (dispel) {
        rpg.activeEffects.erase(
            std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                           [](const RpgActiveEffect &fx) { return LowerAscii(fx.sourceSpell).empty(); }),
            rpg.activeEffects.end());
        DespawnSummonedNpcs();
    }
    if (cureParalyze) {
        rpg.activeEffects.erase(std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                                               [](const RpgActiveEffect &fx) {
                                                   return fx.effectIndex == RpgEffect::Paralyze;
                                               }),
                                rpg.activeEffects.end());
    }
    if (curePoison) {
        rpg.activeEffects.erase(
            std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                           [](const RpgActiveEffect &fx) { return fx.effectIndex == RpgEffect::Poison; }),
            rpg.activeEffects.end());
    }
}

int GameSession::Impl::CountItem(const std::string &itemId) const
{
    if (itemId.empty())
        return 0;
    for (const auto &category : inventory) {
        const auto it = category.second.find(itemId);
        if (it != category.second.end() && it->second > 0)
            return it->second;
    }
    return 0;
}

bool GameSession::Impl::FindBestLockpick(std::string &itemId, float &quality, int &remainingUses)
{
    itemId.clear();
    quality = 1.0f;
    remainingUses = 0;
    bool found = false;
    for (const auto &category : inventory) {
        for (const auto &item : category.second) {
            if (item.second <= 0)
                continue;
            const auto typeIt = itemTypes.find(item.first);
            const bool isLockType = (typeIt != itemTypes.end() && typeIt->second == "LOCK") ||
                                    (world != nullptr && world->esm.FindObjectByEditorId(item.first) != nullptr &&
                                     world->esm.FindObjectByEditorId(item.first)->type == "LOCK");
            if (!isLockType)
                continue;
            const EsmObject *obj = world != nullptr ? world->esm.FindObjectByEditorId(item.first) : nullptr;
            const float q = obj != nullptr && obj->item.present ? std::max(0.1f, obj->item.quality) : 1.0f;
            if (!found || q > quality) {
                found = true;
                itemId = item.first;
                quality = q;
                const auto usesIt = toolUses.find(item.first);
                remainingUses = usesIt != toolUses.end()
                                    ? usesIt->second
                                    : (obj != nullptr && obj->item.uses > 0 ? obj->item.uses : 25);
            }
        }
    }
    return found;
}

bool GameSession::Impl::HasLockpick() const
{
    for (const auto &category : inventory) {
        for (const auto &item : category.second) {
            if (item.second <= 0)
                continue;
            const auto typeIt = itemTypes.find(item.first);
            if (typeIt != itemTypes.end() && typeIt->second == "LOCK")
                return true;
            if (world != nullptr) {
                const EsmObject *obj = world->esm.FindObjectByEditorId(item.first);
                if (obj != nullptr && obj->type == "LOCK")
                    return true;
            }
        }
    }
    return false;
}

bool GameSession::Impl::ConsumeLockpickUse(const std::string &itemId)
{
    auto it = toolUses.find(itemId);
    int uses = 0;
    if (it == toolUses.end()) {
        const EsmObject *obj = world != nullptr ? world->esm.FindObjectByEditorId(itemId) : nullptr;
        uses = obj != nullptr && obj->item.uses > 0 ? obj->item.uses : 25;
    } else {
        uses = it->second;
    }
    --uses;
    if (uses > 0) {
        toolUses[itemId] = uses;
        return true;
    }
    toolUses.erase(itemId);
    for (auto &category : inventory) {
        const auto found = category.second.find(itemId);
        if (found == category.second.end())
            continue;
        if (--found->second <= 0) {
            category.second.erase(found);
            for (auto eq = equipment.begin(); eq != equipment.end();) {
                if (eq->second == itemId)
                    eq = equipment.erase(eq);
                else
                    ++eq;
            }
        }
        return false; // tool broke / exhausted
    }
    return false;
}

bool GameSession::Impl::CheckLocked(const EsmRef &ref, const std::string &name, std::string &message)
{
    auto hasRef = [&](const std::set<std::string> &set) {
        const std::string lowerEditor = LowerAscii(ref.editorId);
        const std::string lowerBase = LowerAscii(ref.baseEditorId);
        for (const std::string &entry : set) {
            const std::string lower = LowerAscii(entry);
            if (lower == lowerEditor || lower == lowerBase)
                return true;
        }
        return false;
    };
    const bool forcedLocked = hasRef(lockedRefs);
    if ((!forcedLocked && ref.lockLevel <= 0) || hasRef(unlockedRefs))
        return true;
    const int lockLevel = forcedLocked && ref.lockLevel <= 0 ? 1 : ref.lockLevel;
    if (!ref.keyEditorId.empty() && CountItem(ref.keyEditorId) > 0) {
        unlockedRefs.insert(ref.editorId);
        lockedRefs.erase(ref.editorId);
        message = "Unlocked " + name + " with " + ref.keyEditorId;
        return true;
    }
    std::string pickId;
    float pickQuality = 1.0f;
    int pickUses = 0;
    if (!FindBestLockpick(pickId, pickQuality, pickUses)) {
        message = "Locked: " + name + " (level " + std::to_string(lockLevel) + ")";
        return false;
    }
    float security = 5.0f;
    float agility = 40.0f;
    float luck = 40.0f;
    if (rpgRules) {
        security = RpgSystem::EffectiveSkill(rpg, RpgSkillSecurity);
        agility = RpgSystem::EffectiveAttribute(rpg, RpgAttrAgility);
        luck = RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck);
    }
    // OpenMW/TES3 Security::pickLock: x = (0.2*Agility + 0.1*Luck + Security) * quality * fatigue - lockLevel
    float chance = (0.2f * agility + 0.1f * luck + security) * pickQuality * PlayerFatigueTerm();
    chance += GameSettingFloat("fPickLockMult", -1.0f) * static_cast<float>(lockLevel);
    rngState = rngState * 1664525u + 1013904223u;
    const int roll = static_cast<int>((rngState >> 16) % 100u);
    const bool broke = !ConsumeLockpickUse(pickId);
    if (chance <= 0.0f) {
        message = "Lock pick impossible on " + name + " (level " + std::to_string(lockLevel) + ")" +
                  (broke ? " - lockpick broke" : "");
        return false;
    }
    if (static_cast<float>(roll) <= chance) {
        unlockedRefs.insert(ref.editorId);
        lockedRefs.erase(ref.editorId);
        AddSkillUseInternal(RpgSkillSecurity, 1.0f);
        message = "Lockpicked " + name + " (" + std::to_string(lockLevel) + ", chance " +
                  std::to_string(static_cast<int>(chance)) + ")";
        return true;
    }
    message = "Lockpick failed on " + name + " (chance " + std::to_string(static_cast<int>(chance)) + ")" +
              (broke ? " - lockpick broke" : "");
    return false;
}

void GameSession::Impl::TriggerTrap(const EsmRef &ref)
{
    if (ref.trapEditorId.empty() || disarmedTraps.count(ref.editorId) != 0 || triggeredTraps.count(ref.editorId) != 0)
        return;
    triggeredTraps.insert(ref.editorId);
    const EsmObject *trap = world != nullptr ? world->esm.FindObjectByEditorId(ref.trapEditorId) : nullptr;
    if (trap != nullptr && trap->type == "SPEL" && trap->spell.present && !trap->spell.effects.empty()) {
        std::vector<EsmSpellEffect> effects = trap->spell.effects;
        for (EsmSpellEffect &fx : effects) {
            const float mult = RpgSystem::ElementalMultiplier(rpg, fx.effectIndex);
            if (std::fabs(mult - 1.0f) > 1.0e-4f) {
                fx.magnitudeMin = static_cast<int32_t>(std::lround(fx.magnitudeMin * mult));
                fx.magnitudeMax = static_cast<int32_t>(std::lround(fx.magnitudeMax * mult));
            }
        }
        RpgVitals vitals = ReadVitals();
        float targetDamage = 0.0f;
        (void)RpgSystem::CastEffects(rpg, vitals, effects, targetDamage, "trap:" + LowerAscii(trap->editorId));
        WriteVitals(vitals);
        if (targetDamage > 0.0f)
            ApplyPlayerDamage(targetDamage);
        if (owner != nullptr)
            owner->ShowMessage("Trap triggered: " + (trap->fullName.empty() ? trap->editorId : trap->fullName));
        return;
    }
    ApplyPlayerDamage(15.0f + static_cast<float>(std::max(0, ref.lockLevel)) * 0.5f);
    lastMessage = "Trap triggered: " + ref.trapEditorId;
    notifications.push_back(lastMessage);
    if (notifications.size() > kMaxNotifications)
        notifications.erase(notifications.begin());
}

bool GameSession::Impl::SetDoorOpen(const std::string &refEditorId, bool open, bool instant)
{
    if (refEditorId.empty())
        return false;
    if (const auto existing = doorMotions.find(refEditorId); existing != doorMotions.end()) {
        const DoorMotion &motion = existing->second;
        if (world == nullptr || motion.instanceIndex >= world->cell.instances.size() ||
            world->cell.instances[motion.instanceIndex].refEditorId != refEditorId)
            doorMotions.erase(existing);
    }
    if (doorMotions.find(refEditorId) == doorMotions.end()) {
        if (world == nullptr)
            return false;
        size_t instanceIndex = world->cell.instances.size();
        for (size_t i = 0; i < world->cell.instances.size(); ++i) {
            const GameInstance &inst = world->cell.instances[i];
            if (inst.baseType == "DOOR" && inst.refEditorId == refEditorId) {
                instanceIndex = i;
                break;
            }
        }
        if (instanceIndex >= world->cell.instances.size())
            return false;
        DoorMotion motion;
        motion.instanceIndex = instanceIndex;
        motion.baseRotation = world->cell.instances[instanceIndex].rotation;
        doorMotions.emplace(refEditorId, motion);
    }
    DoorMotion &motion = doorMotions[refEditorId];
    motion.targetAngle = open ? 1.5707963f : 0.0f;
    if (open)
        openedDoors.insert(refEditorId);
    else
        openedDoors.erase(refEditorId);
    if (instant) {
        motion.angle = motion.targetAngle;
        ApplyDoorPose(refEditorId);
    }
    return true;
}

void GameSession::Impl::ApplyDoorPose(const std::string &refEditorId)
{
    if (world == nullptr)
        return;
    const auto it = doorMotions.find(refEditorId);
    if (it == doorMotions.end() || it->second.instanceIndex >= world->cell.instances.size())
        return;
    GameInstance &inst = world->cell.instances[it->second.instanceIndex];
    if (inst.refEditorId != refEditorId)
        return;
    inst.rotation = MulQuat(it->second.baseRotation, Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, it->second.angle));
    if (inst.body.IsValid())
        world->physics.SetBodyRotation(inst.body, inst.rotation);
}

void GameSession::Impl::UpdateDoors(float deltaSeconds)
{
    if (world == nullptr || !(deltaSeconds > 0.0f) || !std::isfinite(deltaSeconds))
        return;
    for (auto &entry : doorMotions) {
        DoorMotion &motion = entry.second;
        if (motion.instanceIndex >= world->cell.instances.size() ||
            world->cell.instances[motion.instanceIndex].refEditorId != entry.first)
            continue;
        if (std::fabs(motion.angle - motion.targetAngle) <= 1.0e-4f)
            continue;
        const float step = 6.0f * deltaSeconds;
        if (motion.angle < motion.targetAngle)
            motion.angle = std::min(motion.targetAngle, motion.angle + step);
        else
            motion.angle = std::max(motion.targetAngle, motion.angle - step);
        ApplyDoorPose(entry.first);
    }
}

void GameSession::Impl::UpdatePendingDoor(float deltaSeconds)
{
    if (!pendingDoor.active)
        return;
    pendingDoor.timer -= std::max(0.0f, deltaSeconds);
    if (pendingDoor.timer > 0.0f)
        return;
    const std::string refEditorId = pendingDoor.refEditorId;
    pendingDoor.active = false;
    pendingDoor.refEditorId.clear();
    std::string error;
    if (!owner->TeleportThroughDoor(refEditorId, &error))
        owner->ShowMessage("Door: " + error);
    // Load doors close behind the player rather than persisting open in the old cell.
    openedDoors.erase(refEditorId);
}

void GameSession::Impl::RestoreOpenedDoors()
{
    for (const std::string &refEditorId : openedDoors)
        SetDoorOpen(refEditorId, true, true);
}

bool GameSession::Impl::MatchesDroppedPickupCell(const DroppedPickup &entry) const
{
    if (world == nullptr)
        return false;
    if (!entry.exterior)
        return !world->cell.exterior && cellEditorId == entry.cellEditorId;
    if (!world->cell.exterior)
        return false;
    if (world->cell.gridX == entry.gridX && world->cell.gridY == entry.gridY)
        return true;
    for (const StreamedCell &streamed : world->streamedCells) {
        if (streamed.exterior && streamed.gridX == entry.gridX && streamed.gridY == entry.gridY)
            return true;
    }
    return false;
}

void GameSession::Impl::RestoreDroppedPickups()
{
    if (world == nullptr || droppedPickups.empty())
        return;
    for (const DroppedPickup &entry : droppedPickups) {
        if (!MatchesDroppedPickupCell(entry))
            continue;
        const EsmObject *base = world->esm.FindObjectByEditorId(entry.itemId);
        if (base == nullptr || base->modelPath.empty())
            continue;
        SpawnDroppedPickup(*world, *base, entry.position, Quat{});
    }
}

const EsmObject *GameSession::Impl::FindScriptObject(const std::string &scriptId) const
{
    if (world == nullptr || scriptId.empty())
        return nullptr;
    const std::string wanted = LowerAscii(scriptId);
    for (const EsmObject &obj : world->esm.objects) {
        if (obj.type != "SCPT" || !obj.mwScript.present || obj.mwScript.source.empty())
            continue;
        if (LowerAscii(obj.editorId) == wanted || LowerAscii(obj.mwScript.id) == wanted)
            return &obj;
    }
    return nullptr;
}

int GameSession::Impl::GetGlobalIntInternal(const std::string &name) const
{
    double value = 0.0;
    if (GetGlobalValue(name, value))
        return static_cast<int>(value);
    const std::string lower = LowerAscii(name);
    if (lower == "pcvampire")
        return isVampire ? 1 : 0;
    return 0;
}

double GameSession::Impl::GetDistanceInternal(const std::string &selfRef, const std::string &targetRef) const
{
    const double kFarGameUnits = 1.0e6;
    auto findPosition = [&](const std::string &ref, Vec3 &out) -> bool {
        if (ref.empty() || LowerAscii(ref) == "player") {
            if (owner == nullptr)
                return false;
            out = owner->PlayerPosition();
            return true;
        }
        const std::string lower = LowerAscii(ref);
        for (const NpcEntry &npc : npcs) {
            if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower ||
                LowerAscii(npc.name) == lower) {
                out = NpcPosition(npc);
                return true;
            }
        }
        if (world != nullptr) {
            for (const GameInstance &inst : world->cell.instances) {
                if (LowerAscii(inst.refEditorId) == lower || LowerAscii(inst.baseEditorId) == lower) {
                    out = inst.position;
                    return true;
                }
            }
        }
        return false;
    };
    Vec3 selfPos{};
    Vec3 targetPos{};
    if (!findPosition(selfRef, selfPos) || !findPosition(targetRef, targetPos))
        return kFarGameUnits; // unresolved references must not look like distance zero
    return static_cast<double>(Length(Sub(targetPos, selfPos)) / kNifGameUnitToMeters);
}

bool GameSession::Impl::GetGlobalValue(const std::string &name, double &out) const
{
    const std::string lower = LowerAscii(name);
    if (lower.empty())
        return false;
    if (lower == "gamehour") {
        out = gameHour;
        return true;
    }
    if (lower == "timescale") {
        out = timeScale;
        return true;
    }
    if (lower == "pcvampire") {
        out = isVampire ? 1.0 : 0.0;
        return true;
    }
    if (const auto it = runtimeGlobals.find(lower); it != runtimeGlobals.end()) {
        out = it->second;
        return true;
    }
    if (lower == "pcknownwerewolf") {
        out = 0.0;
        return true;
    }
    if (world != nullptr) {
        const EsmObject *obj = world->esm.FindObjectByEditorId(name);
        if (obj != nullptr && obj->type == "GLOB" && obj->global.present) {
            out = obj->global.type == 'l' ? static_cast<double>(obj->global.intValue)
                                          : static_cast<double>(obj->global.floatValue);
            return true;
        }
    }
    return false;
}

bool GameSession::Impl::SetGlobalValue(const std::string &name, double value)
{
    const std::string lower = LowerAscii(name);
    if (lower.empty() || !std::isfinite(value))
        return false;
    if (lower == "gamehour") {
        gameHour = NormalizeHour(static_cast<float>(value));
        return true;
    }
    if (lower == "timescale") {
        if (value > 0.0)
            timeScale = static_cast<float>(value);
        return true;
    }
    if (lower == "pcvampire") {
        if (value == 0.0) {
            if (isVampire || vampirismDays > 0.0f) {
                isVampire = false;
                vampireStage = 0;
                vampirismDays = 0.0f;
                for (auto it = learnedSpells.begin(); it != learnedSpells.end();) {
                    if (LowerAscii(*it).find("vampire blood") != std::string::npos)
                        it = learnedSpells.erase(it);
                    else
                        ++it;
                }
                RefreshSpellbook();
                if (owner != nullptr)
                    owner->ShowMessage("Vampirism cured");
            }
        } else {
            isVampire = true;
            vampireStage = std::clamp(static_cast<int>(value), 1, 4);
            vampirismDays = 0.0f;
        }
        return true;
    }
    if (world != nullptr) {
        const EsmObject *obj = world->esm.FindObjectByEditorId(name);
        if (obj != nullptr && obj->type == "GLOB" && obj->global.present) {
            runtimeGlobals[lower] = value;
            return true;
        }
    }
    if (runtimeGlobals.count(lower) != 0) {
        runtimeGlobals[lower] = value;
        return true;
    }
    return false;
}

void GameSession::Impl::ConfigureScriptHost(MwScriptHost &host, const std::string &selfRef,
                                            std::map<std::string, double> *events)
{
    host.journal = [this](const std::string &id, int stage) { return ApplyJournalStage(id, stage); };
    host.addTopic = [this](const std::string &topic) {
        AddKnownTopic(topic);
        return true;
    };
    host.messageBox = [this](const std::string &text) { ShowModalMessage(text); };
    host.addItem = [this](const std::string &id, int count) {
        return owner != nullptr && owner->AddItem(id, count);
    };
    host.removeItem = [this](const std::string &id, int count) {
        return owner != nullptr && owner->RemoveItem(id, count);
    };
    host.getItemCount = [this](const std::string &id) {
        return owner != nullptr ? owner->ItemCount(id) : 0;
    };
    host.getJournalIndex = [this](const std::string &id) {
        return owner != nullptr ? owner->GetJournalStage(id) : 0;
    };
    host.menuMode = [this]() {
        return (chargenMenu != ChargenMenu::None || uiMenuOpen || dialogue.active || modalMessageOpen) ? 1 : 0;
    };
    host.setRefEnabled = [this, selfRef](const std::string &ref, bool enabled) {
        const std::string effective = !ref.empty() ? ref : selfRef;
        if (effective.empty())
            return true;
        SetRefEnabledInternal(effective, enabled);
        return true;
    };
    host.unlockRef = [this, selfRef](const std::string &ref) {
        const std::string effective = !ref.empty() ? ref : selfRef;
        if (effective.empty())
            return true;
        lockedRefs.erase(effective);
        unlockedRefs.insert(effective);
        return true;
    };
    host.goodbye = [this]() {
        if (dialogue.active)
            dialogue.goodbye = true;
    };
    host.getPlayerLevel = [this]() { return stats.level; };
    host.getPlayerHealthPercent = [this]() {
        return stats.maxHealth > 0.0f ? static_cast<int>(100.0f * stats.health / stats.maxHealth) : 0;
    };
    host.getPlayerCrimeLevel = [this]() { return bounty; };
    host.getRandom100 = [this]() {
        rngState = rngState * 1664525u + 1013904223u;
        return static_cast<int>((rngState >> 16) % 100u);
    };
    host.getGlobalInt = [this](const std::string &id) { return GetGlobalIntInternal(id); };
    host.getGlobal = [this](const std::string &name, double &out) { return GetGlobalValue(name, out); };
    host.setGlobal = [this](const std::string &name, double value) { return SetGlobalValue(name, value); };
    host.getDistance = [this, selfRef](const std::string &id) { return GetDistanceInternal(selfRef, id); };
    host.getSecondsPassed = [this]() { return scriptSecondsPassed; };
    host.startScript = [this](const std::string &id) { return StartScriptInternal(id, nullptr); };
    host.stopScript = [this, selfRef](const std::string &id) {
        if (!selfRef.empty() && StopObjectScript(selfRef, id))
            return true;
        return StopScriptInternal(id);
    };
    host.playSound = [this](const std::string &id) {
        pendingSound = id;
        RecordPlayedSound(id, 2.5f, false);
    };
    host.addSpell = [this](const std::string &id) {
        if (world == nullptr || id.empty())
            return false;
        const EsmObject *spell = world->esm.FindObjectByEditorId(id);
        if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present || spell->spell.effects.empty())
            return false;
        const bool known = std::any_of(learnedSpells.begin(), learnedSpells.end(), [&](const std::string &knownId) {
            return LowerAscii(knownId) == LowerAscii(spell->editorId);
        });
        if (!known)
            learnedSpells.push_back(spell->editorId);
        if (spell->spell.type == 2 || spell->spell.type == 3 || spell->spell.type == 4)
            ApplyDiseaseSpell(*spell);
        RefreshSpellbook();
        if (activeSpellId.empty())
            PickDefaultSpell();
        return true;
    };
    host.removeSpell = [this](const std::string &id) {
        if (id.empty())
            return false;
        bool removed = false;
        for (auto it = learnedSpells.begin(); it != learnedSpells.end();) {
            if (LowerAscii(*it) == LowerAscii(id)) {
                it = learnedSpells.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        if (LowerAscii(activeSpellId) == LowerAscii(id))
            activeSpellId.clear();
        RemoveEffectsBySource(LowerAscii(id));
        RefreshSpellbook();
        if (activeSpellId.empty())
            PickDefaultSpell();
        return removed;
    };
    auto readRefLocal = [this](const std::string &ref, const std::string &local) -> double {
        const std::string refLower = LowerAscii(ref);
        const std::string localLower = LowerAscii(local);
        for (const auto &entry : objectScripts) {
            if (!entry.second.active || LowerAscii(entry.second.refEditorId) != refLower)
                continue;
            const auto it = entry.second.locals.find(localLower);
            if (it != entry.second.locals.end())
                return it->second;
        }
        if (const auto it = refAuxLocals.find(refLower + "." + localLower); it != refAuxLocals.end())
            return it->second;
        return 0.0;
    };
    auto writeRefLocal = [this](const std::string &ref, const std::string &local, double value) -> bool {
        if (ref.empty() || local.empty() || !std::isfinite(value))
            return false;
        const std::string refLower = LowerAscii(ref);
        const std::string localLower = LowerAscii(local);
        for (auto &entry : objectScripts) {
            if (LowerAscii(entry.second.refEditorId) == refLower)
                entry.second.locals[localLower] = value;
        }
        refAuxLocals[refLower + "." + localLower] = value;
        return true;
    };
    host.getRefLocal = readRefLocal;
    host.setRefLocal = writeRefLocal;
    auto resolveIndexedLocal = [this](const std::string &ref, int index, bool isFloat) -> std::string {
        if (world == nullptr || ref.empty() || index <= 0)
            return std::string();
        const EsmObject *script = nullptr;
        const std::string refLower = LowerAscii(ref);
        for (const GameInstance &inst : world->cell.instances) {
            if (LowerAscii(inst.refEditorId) != refLower)
                continue;
            const EsmObject *base = world->esm.FindObjectByEditorId(inst.baseEditorId);
            if (base != nullptr && !base->scriptEditorId.empty())
                script = FindScriptObject(base->scriptEditorId);
            break;
        }
        if (script == nullptr)
            script = FindScriptObject(ref);
        if (script == nullptr || !script->mwScript.present)
            return std::string();
        const MwScriptRecord &rec = script->mwScript;
        int offset = -1;
        if (isFloat)
            offset = static_cast<int>(rec.numShorts + rec.numLongs) + index - 1;
        else if (static_cast<uint32_t>(index) <= rec.numShorts)
            offset = index - 1;
        else if (static_cast<uint32_t>(index) <= rec.numShorts + rec.numLongs)
            offset = static_cast<int>(rec.numShorts) + index - 1;
        if (offset < 0 || static_cast<size_t>(offset) >= rec.varNames.size())
            return std::string();
        return LowerAscii(rec.varNames[static_cast<size_t>(offset)]);
    };
    host.getRefLocalIndexed = [this, readRefLocal, resolveIndexedLocal](const std::string &ref, int index,
                                                                       bool isFloat, double &out) -> bool {
        const std::string name = resolveIndexedLocal(ref, index, isFloat);
        if (name.empty())
            return false;
        out = readRefLocal(ref, name);
        return true;
    };
    host.setRefLocalIndexed = [this, writeRefLocal, resolveIndexedLocal](const std::string &ref, int index,
                                                                         bool isFloat, double value) -> bool {
        const std::string name = resolveIndexedLocal(ref, index, isFloat);
        if (name.empty())
            return false;
        return writeRefLocal(ref, name, value);
    };
    auto evalNumeric = [this, events](const std::string &contextRef, const std::string &name,
                                      const std::vector<std::string> &args, double &out) -> bool {
        auto eventValue = [&](const char *key) -> bool {
            if (events != nullptr) {
                const auto it = events->find(key);
                if (it != events->end()) {
                    out = it->second;
                    return true;
                }
            }
            return false;
        };
        if (name == "onactivate" || name == "onpcequip" || name == "onpcadd" || name == "onpcdrop" ||
            name == "onhit" || name == "onmurder" || name == "onknockout" || name == "ondeath" ||
            name == "onpccombatstart" || name == "onpccombatend" || name == "cellchanged") {
            if (!eventValue(name.c_str()))
                out = 0.0;
            return true;
        }
        if (name == "xbox") {
            out = 0.0;
            return true;
        }
        if (name == "getdistance") {
            out = GetDistanceInternal(contextRef, args.empty() ? std::string("player") : args[0]);
            return true;
        }
        if (name == "pcexpelled") {
            const std::string faction = args.empty() ? std::string() : LowerAscii(args[0]);
            out = (!faction.empty() && expelledFactions.count(faction) != 0) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getdisabled") {
            const std::string ref = !args.empty() && !args[0].empty() ? args[0] : contextRef;
            out = (!ref.empty() && disabledRefs.count(ref) != 0) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getpos") {
            double x = 0.0, y = 0.0, z = 0.0;
            if (!ScriptTargetPosition(contextRef, true, x, y, z))
                return false;
            const std::string axis = args.empty() ? "x" : LowerAscii(args[0]);
            out = axis == "y" ? y : (axis == "z" ? z : x);
            return true;
        }
        if (name == "getangle" || name == "getstartingangle") {
            const std::string axis = args.empty() ? "x" : LowerAscii(args[0]);
            double x = 0.0, y = 0.0, z = 0.0;
            if (name == "getstartingangle") {
                if (world != nullptr) {
                    if (const EsmCell *cell = ActiveEsmCell()) {
                        for (const EsmRef &ref : cell->refs) {
                            if (LowerAscii(ref.editorId) == LowerAscii(contextRef)) {
                                x = static_cast<double>(ref.rotation.x) * 57.2957795;
                                y = static_cast<double>(ref.rotation.y) * 57.2957795;
                                z = static_cast<double>(ref.rotation.z) * 57.2957795;
                                break;
                            }
                        }
                    }
                }
            } else {
                ScriptTargetPosition(contextRef, false, x, y, z);
            }
            out = axis == "y" ? y : (axis == "z" ? z : x);
            return true;
        }
        if (name == "hassoulgem") {
            const std::string wanted = args.empty() ? std::string() : LowerAscii(args[0]);
            int count = 0;
            for (const auto &entry : soulGemCharges) {
                for (const FilledSoulGem &gem : entry.second) {
                    if (!gem.creatureId.empty() && gem.creatureId == wanted)
                        ++count;
                }
            }
            out = static_cast<double>(count);
            return true;
        }
        if (name == "getspell") {
            out = ScriptHasSpell(args.empty() ? std::string() : args[0]) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getwaterlevel") {
            out = world != nullptr ? static_cast<double>(world->waterLevel / 0.01f) : 0.0;
            return true;
        }
        if (name == "getinterior") {
            out = (world != nullptr && !world->cell.exterior) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getlevel") {
            out = static_cast<double>(stats.level);
            return true;
        }
        if (name == "getparalysis") {
            out = RpgSystem::IsParalyzed(rpg) ? 1.0 : 0.0;
            return true;
        }
        if (name == "iswerewolf") {
            out = isWerewolf ? 1.0 : 0.0;
            return true;
        }
        if (name == "getsquareroot") {
            const double value = args.empty() ? 0.0 : std::strtod(args[0].c_str(), nullptr);
            out = value > 0.0 ? std::sqrt(value) : 0.0;
            return true;
        }
        if (name == "getstandingpc" || name == "getstandingactor" || name == "getcollidingpc" ||
            name == "getcollidingactor") {
            bool result = false;
            if (world != nullptr && !contextRef.empty() && LowerAscii(contextRef) != "player") {
                Vec3 contextPos{};
                bool found = false;
                for (const GameInstance &inst : world->cell.instances) {
                    if (LowerAscii(inst.refEditorId) == LowerAscii(contextRef)) {
                        contextPos = inst.position;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    for (const NpcEntry &n : npcs) {
                        if (LowerAscii(n.refEditorId) == LowerAscii(contextRef) ||
                            LowerAscii(n.baseEditorId) == LowerAscii(contextRef)) {
                            contextPos = NpcPosition(n);
                            found = true;
                            break;
                        }
                    }
                }
                if (found) {
                    const float radius = name == "getstandingpc" || name == "getstandingactor" ? 0.9f : 1.0f;
                    auto isNear = [&](const Vec3 &pos) {
                        const Vec3 d = Sub(pos, contextPos);
                        if (name == "getstandingpc" || name == "getstandingactor")
                            return d.y > -0.2f && d.y < 2.4f && d.x * d.x + d.z * d.z < radius * radius;
                        return Length(d) < radius;
                    };
                    if (owner != nullptr && isNear(owner->PlayerPosition())) {
                        result = true;
                    } else if (name != "getstandingpc" && name != "getcollidingpc") {
                        for (const NpcEntry &n : npcs) {
                            if (n.alive && !n.disabled && isNear(NpcPosition(n))) {
                                result = true;
                                break;
                            }
                        }
                    }
                }
            }
            out = result ? 1.0 : 0.0;
            return true;
        }
        if (name == "getpccell") {
            const std::string wanted = args.empty() ? std::string() : args[0];
            out = CellNameMatches(wanted) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getcurrentweather") {
            switch (weather) {
            case WeatherType::Clear: out = 0.0; break;
            case WeatherType::Cloudy: out = 1.0; break;
            case WeatherType::Foggy: out = 2.0; break;
            case WeatherType::Overcast: out = 3.0; break;
            case WeatherType::Rain: out = 4.0; break;
            case WeatherType::Thunder: out = 5.0; break;
            case WeatherType::Ashstorm: out = 6.0; break;
            case WeatherType::Snow: out = 8.0; break;
            case WeatherType::Blizzard: out = 9.0; break;
            }
            return true;
        }
        if (name == "getpcrank") {
            out = static_cast<double>(rpg.factionRank);
            return true;
        }
        if (name == "saydone") {
            out = sayRemaining > 0.0f ? 0.0 : 1.0;
            return true;
        }
        if (name == "getaipackagedone") {
            const std::string refLower = LowerAscii(contextRef);
            for (const NpcEntry &npc : npcs) {
                if (!refLower.empty() &&
                    (LowerAscii(npc.refEditorId) == refLower || LowerAscii(npc.baseEditorId) == refLower)) {
                    out = npc.aiPackageDone ? 1.0 : 0.0;
                    return true;
                }
            }
            out = 1.0;
            return true;
        }
        if (name == "getdeadcount") {
            const std::string wanted = args.empty() ? std::string() : LowerAscii(args[0]);
            double count = 0.0;
            for (const NpcEntry &npc : npcs) {
                if (!npc.alive &&
                    (LowerAscii(npc.baseEditorId) == wanted || LowerAscii(npc.refEditorId) == wanted))
                    count += 1.0;
            }
            for (const std::string &refId : defeatedNpcs) {
                bool alreadyCounted = false;
                for (const NpcEntry &npc : npcs) {
                    if (npc.refEditorId == refId) {
                        alreadyCounted = true;
                        break;
                    }
                }
                if (alreadyCounted)
                    continue;
                const auto npcIt = npcByRef.find(refId);
                if (npcIt != npcByRef.end() && npcIt->second < npcs.size())
                    continue;
                // Defeated refs from cells no longer loaded: match the base id when we can recover it.
                if (refId == wanted)
                    count += 1.0;
            }
            out = count;
            return true;
        }
        if (name == "getweapondrawn") {
            const auto it = equipment.find("WEAP");
            const auto legacy = equipment.find("weapon");
            const bool drawn = (it != equipment.end() && !it->second.empty()) ||
                               (legacy != equipment.end() && !legacy->second.empty());
            out = drawn ? 1.0 : 0.0;
            return true;
        }
        if (name == "getcommondisease" || name == "getblightdisease") {
            out = (name == "getcommondisease" ? CountDiseaseSpells(3) : CountDiseaseSpells(2)) > 0 ? 1.0 : 0.0;
            return true;
        }
        if (name == "geteffect") {
            auto normalizeEffectKey = [](const std::string &raw) {
                std::string key;
                std::string low = LowerAscii(raw);
                if (low.rfind("seffect", 0) == 0)
                    low = low.substr(7);
                for (unsigned char ch : low) {
                    if (std::isalnum(ch))
                        key.push_back(static_cast<char>(ch));
                }
                return key;
            };
            bool active = false;
            const std::string wanted = args.empty() ? std::string() : LowerAscii(args[0]);
            const std::string normWanted = args.empty() ? std::string() : normalizeEffectKey(args[0]);
            for (const RpgActiveEffect &effect : rpg.activeEffects) {
                if (effect.remaining > 0.0f &&
                    (LowerAscii(effect.effectName) == wanted ||
                     (!normWanted.empty() && normalizeEffectKey(effect.effectName) == normWanted) ||
                     wanted == std::to_string(effect.effectIndex)))
                    active = true;
            }
            out = active ? 1.0 : 0.0;
            return true;
        }
        if (name == "getchameleon") {
            out = RpgSystem::HasEffect(rpg, RpgEffect::Chameleon) ? 1.0 : 0.0;
            return true;
        }
        if (name == "getwerewolfkills") {
            out = static_cast<double>(werewolfKills);
            return true;
        }
        if (name == "getpcinjail" || name == "getpctraveling") {
            out = 0.0;
            return true;
        }
        if (name == "getsoundplaying") {
            const std::string wanted = args.empty() ? std::string() : LowerAscii(args[0]);
            bool playing = false;
            if (!wanted.empty()) {
                for (const auto &entry : playingSounds) {
                    if (entry.second > 0.0f &&
                        (entry.first == wanted || entry.first.find(wanted) != std::string::npos ||
                         wanted.find(entry.first) != std::string::npos)) {
                        playing = true;
                        break;
                    }
                }
            }
            out = playing ? 1.0 : 0.0;
            return true;
        }
        if (name == "getdetected") {
            const std::string target = args.empty() ? std::string("player") : LowerAscii(args[0]);
            bool detected = false;
            if (target.empty() || target == "player") {
                const Vec3 playerPos = owner != nullptr ? owner->PlayerPosition() : Vec3{};
                const float range = sneaking ? 1.5f : 15.0f;
                for (const NpcEntry &n : npcs) {
                    if (!n.alive || n.disabled)
                        continue;
                    if (Length(Sub(NpcPosition(n), playerPos)) <= range) {
                        detected = true;
                        break;
                    }
                }
            }
            out = detected ? 1.0 : 0.0;
            return true;
        }
        if (name == "getattacked") {
            bool attacked = false;
            const std::string lower = LowerAscii(contextRef);
            if (!lower.empty() && lower != "player") {
                for (const NpcEntry &n : npcs) {
                    if (LowerAscii(n.refEditorId) == lower || LowerAscii(n.baseEditorId) == lower) {
                        attacked = n.hostile;
                        break;
                    }
                }
            }
            out = attacked ? 1.0 : 0.0;
            return true;
        }
        if (name == "getfatigue" || name == "getmagicka") {
            const bool isFatigue = name == "getfatigue";
            const std::string lower = LowerAscii(contextRef);
            if (!lower.empty() && lower != "player") {
                for (const NpcEntry &n : npcs) {
                    if (LowerAscii(n.refEditorId) == lower || LowerAscii(n.baseEditorId) == lower) {
                        out = isFatigue ? static_cast<double>(n.fatigue) : static_cast<double>(n.magicka);
                        return true;
                    }
                }
            }
            if (lower.empty() || lower == "player") {
                out = isFatigue ? static_cast<double>(stats.stamina) : static_cast<double>(stats.magicka);
                return true;
            }
            return false;
        }
        if (name == "random") {
            const int limit = args.empty() ? 0 : ToIntValue(args[0], 0);
            if (limit <= 0) {
                out = 0.0;
            } else {
                rngState = rngState * 1664525u + 1013904223u;
                out = static_cast<double>((rngState >> 16) % static_cast<uint32_t>(limit));
            }
            return true;
        }
        if (name == "getpcsneaking") {
            out = sneaking ? 1.0 : 0.0;
            return true;
        }
        if (name == "getpcincombat") {
            out = owner != nullptr && owner->InCombat() ? 1.0 : 0.0;
            return true;
        }
        if (name == "getpcrunning" || name == "getpcjumping") {
            out = 0.0;
            return true;
        }
        const bool playerContext = contextRef.empty() || LowerAscii(contextRef) == "player";
        auto findContextNpc = [&]() -> NpcEntry * {
            if (playerContext)
                return nullptr;
            const std::string lower = LowerAscii(contextRef);
            for (NpcEntry &npc : npcs) {
                if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower)
                    return &npc;
            }
            return nullptr;
        };
        if (name == "gethealth" || name == "gethealthpercent") {
            if (playerContext) {
                out = stats.maxHealth > 0.0f ? static_cast<double>(100.0f * stats.health / stats.maxHealth) : 0.0;
                return true;
            }
            if (NpcEntry *npc = findContextNpc()) {
                out = npc->maxHealth > 0.0f ? static_cast<double>(100.0f * npc->health / npc->maxHealth) : 0.0;
                return true;
            }
            return false;
        }
        if (name == "getdisposition") {
            if (NpcEntry *npc = findContextNpc()) {
                out = static_cast<double>(DialogueDispositionFor(*npc));
                return true;
            }
            return false;
        }
        if (name == "getitemcount") {
            const std::string item = args.empty() ? std::string() : args[0];
            if (playerContext) {
                out = owner != nullptr ? static_cast<double>(owner->ItemCount(item)) : 0.0;
                return true;
            }
            if (NpcEntry *npc = findContextNpc()) {
                for (const auto &entry : npc->initialInventory) {
                    if (LowerAscii(entry.first) == LowerAscii(item)) {
                        out = static_cast<double>(entry.second);
                        return true;
                    }
                }
                out = 0.0;
                return true;
            }
            return false;
        }
        if (name == "getjournalindex") {
            out = owner != nullptr ? static_cast<double>(owner->GetJournalStage(args.empty() ? std::string() : args[0]))
                                   : 0.0;
            return true;
        }
        if (name == "getsecurity") {
            out = rpgRules ? static_cast<double>(RpgSystem::EffectiveSkill(rpg, RpgSkillSecurity)) : 5.0;
            return true;
        }
        if (name == "getweapontype") {
            double weaponType = -1.0;
            auto lookupWeaponType = [&](const std::string &id) -> bool {
                if (id.empty() || world == nullptr)
                    return false;
                const EsmObject *obj = world->esm.FindObjectByEditorId(id);
                if (obj != nullptr && obj->type == "WEAP" && obj->weapon.present) {
                    weaponType = static_cast<double>(obj->weapon.type);
                    return true;
                }
                return false;
            };
            if (playerContext) {
                if (const auto it = equipment.find("WEAP"); it != equipment.end())
                    (void)lookupWeaponType(it->second);
                else if (const auto legacy = equipment.find("weapon"); legacy != equipment.end())
                    (void)lookupWeaponType(legacy->second);
            } else if (NpcEntry *npc = findContextNpc()) {
                for (const auto &entry : npc->initialInventory) {
                    if (entry.second > 0 && lookupWeaponType(entry.first))
                        break;
                }
            }
            out = weaponType;
            return true;
        }
        if (name == "hasitemequipped") {
            const std::string wanted = args.empty() ? std::string() : LowerAscii(args[0]);
            bool equipped = false;
            if (!wanted.empty()) {
                if (playerContext) {
                    for (const auto &slot : equipment) {
                        if (!slot.second.empty() && LowerAscii(slot.second) == wanted) {
                            equipped = true;
                            break;
                        }
                    }
                } else if (NpcEntry *npc = findContextNpc()) {
                    for (const auto &entry : npc->initialInventory) {
                        if (entry.second > 0 && LowerAscii(entry.first) == wanted) {
                            equipped = true;
                            break;
                        }
                    }
                }
            }
            out = equipped ? 1.0 : 0.0;
            return true;
        }
        if (name == "getcurrentaipackage") {
            if (NpcEntry *npc = findContextNpc()) {
                if (npc->aiPackage == "Wander")
                    out = 1.0;
                else if (npc->aiPackage == "Travel")
                    out = 2.0;
                else if (npc->aiPackage == "Follow")
                    out = 3.0;
                else if (npc->aiPackage == "Escort")
                    out = 4.0;
                else if (npc->aiPackage == "Activate")
                    out = 5.0;
                else
                    out = 0.0;
                return true;
            }
            return false;
        }
        {
            static const char *const kAttrFuncs[] = {"getstrength",     "getintelligence", "getwillpower",
                                                     "getagility",      "getspeed",        "getendurance",
                                                     "getpersonality",  "getluck"};
            for (int i = 0; i < kRpgAttributeCount; ++i) {
                if (name == kAttrFuncs[i]) {
                    out = rpgRules ? static_cast<double>(RpgSystem::EffectiveAttribute(rpg, i))
                                   : static_cast<double>(rpg.attributes[static_cast<size_t>(i)]);
                    return true;
                }
            }
        }
        return false;
    };
    host.evaluateFunction = [evalNumeric, selfRef](const std::string &name, const std::vector<std::string> &args,
                                                   double &out) -> bool {
        return evalNumeric(selfRef, name, args, out);
    };
    host.evaluateFunctionOnTarget = evalNumeric;

    auto evalString = [this](const std::string &contextRef, const std::string &name,
                             const std::vector<std::string> &, std::string &out) -> bool {
        if (name == "gettarget") {
            out.clear();
            const std::string lower = LowerAscii(contextRef);
            if (lower.empty() || lower == "player") {
                for (const NpcEntry &n : npcs) {
                    if (n.alive && !n.disabled && n.hostile) {
                        out = n.refEditorId;
                        return true;
                    }
                }
                return true;
            }
            for (const NpcEntry &n : npcs) {
                if (LowerAscii(n.refEditorId) == lower || LowerAscii(n.baseEditorId) == lower) {
                    if (n.alive && n.hostile)
                        out = "player";
                    return true;
                }
            }
            return true;
        }
        if (name == "getrace") {
            std::string raceId = rpg.raceId;
            if (!contextRef.empty() && LowerAscii(contextRef) != "player") {
                const std::string lower = LowerAscii(contextRef);
                for (const NpcEntry &npc : npcs) {
                    if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower) {
                        if (world != nullptr) {
                            const EsmObject *base = world->esm.FindObjectByEditorId(npc.baseEditorId);
                            if (base != nullptr && !base->raceEditorId.empty())
                                raceId = base->raceEditorId;
                        }
                        break;
                    }
                }
            }
            out = raceId;
            if (world != nullptr) {
                const EsmObject *race = world->esm.FindObjectByEditorId(raceId);
                if (race != nullptr && race->type == "RACE" && !race->fullName.empty())
                    out = race->fullName;
            }
            return true;
        }
        return false;
    };
    host.evaluateStringFunction = [evalString, selfRef](const std::string &name,
                                                        const std::vector<std::string> &args,
                                                        std::string &out) -> bool {
        return evalString(selfRef, name, args, out);
    };
    host.evaluateStringFunctionOnTarget = evalString;

    host.executeCommand = [this, selfRef](const std::string &target, const std::string &command,
                                          const std::vector<std::string> &args) {
        if (ExecuteScriptCommand(selfRef, target, command, args))
            return true;
        unsupportedScriptCommands.insert(command);
        return false;
    };
}

bool GameSession::Impl::ScriptTargetPosition(const std::string &refEditorId, bool position, double &x, double &y,
                                             double &z) const
{
    x = 0.0;
    y = 0.0;
    z = 0.0;
    const bool player = refEditorId.empty() || LowerAscii(refEditorId) == "player";
    if (!position) {
        if (player) {
            x = static_cast<double>(pitch) * 57.2957795;
            y = 0.0;
            z = static_cast<double>(yaw) * 57.2957795;
            return true;
        }
        if (const auto it = scriptAngles.find(refEditorId); it != scriptAngles.end()) {
            x = it->second[0];
            y = it->second[1];
            z = it->second[2];
            return true;
        }
        if (world != nullptr) {
            if (const EsmCell *cell = ActiveEsmCell()) {
                const std::string lower = LowerAscii(refEditorId);
                for (const EsmRef &ref : cell->refs) {
                    if (LowerAscii(ref.editorId) == lower) {
                        x = static_cast<double>(ref.rotation.x) * 57.2957795;
                        y = static_cast<double>(ref.rotation.y) * 57.2957795;
                        z = static_cast<double>(ref.rotation.z) * 57.2957795;
                        return true;
                    }
                }
            }
        }
        return true;
    }
    Vec3 pos{};
    bool found = false;
    if (player) {
        if (owner != nullptr) {
            pos = owner->PlayerPosition();
            found = true;
        }
    } else {
        const std::string lower = LowerAscii(refEditorId);
        for (const NpcEntry &npc : npcs) {
            if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower) {
                pos = NpcPosition(npc);
                found = true;
                break;
            }
        }
        if (!found && world != nullptr) {
            for (const GameInstance &inst : world->cell.instances) {
                if (LowerAscii(inst.refEditorId) == lower || LowerAscii(inst.baseEditorId) == lower) {
                    pos = inst.position;
                    found = true;
                    break;
                }
            }
        }
    }
    if (!found)
        return false;
    x = static_cast<double>(pos.x / kNifGameUnitToMeters);
    y = static_cast<double>(-pos.z / kNifGameUnitToMeters);
    z = static_cast<double>(pos.y / kNifGameUnitToMeters);
    return true;
}

bool GameSession::Impl::SetScriptAngle(const std::string &refEditorId, const std::string &axis, double degrees,
                                       bool relative)
{
    if (refEditorId.empty() || !std::isfinite(degrees))
        return false;
    const std::string ax = LowerAscii(axis);
    const int index = ax == "y" ? 1 : (ax == "z" ? 2 : 0);
    auto it = scriptAngles.find(refEditorId);
    if (it == scriptAngles.end()) {
        std::array<double, 3> initial{0.0, 0.0, 0.0};
        if (world != nullptr) {
            if (const EsmCell *cell = ActiveEsmCell()) {
                const std::string lower = LowerAscii(refEditorId);
                for (const EsmRef &ref : cell->refs) {
                    if (LowerAscii(ref.editorId) == lower) {
                        initial = {static_cast<double>(ref.rotation.x) * 57.2957795,
                                   static_cast<double>(ref.rotation.y) * 57.2957795,
                                   static_cast<double>(ref.rotation.z) * 57.2957795};
                        break;
                    }
                }
            }
        }
        it = scriptAngles.emplace(refEditorId, initial).first;
    }
    const double before = it->second[static_cast<size_t>(index)];
    const double after = relative ? before + degrees : degrees;
    it->second[static_cast<size_t>(index)] = after;
    const double delta = after - before;
    if (world != nullptr && std::fabs(delta) > 1.0e-9) {
        const Vec3 engineAxis = index == 0 ? Vec3{1.0f, 0.0f, 0.0f}
                                           : (index == 1 ? Vec3{0.0f, 0.0f, -1.0f} : Vec3{0.0f, 1.0f, 0.0f});
        const Quat deltaRot = Quat::FromAxisAngle(engineAxis, static_cast<float>(delta * 0.0174532925));
        const std::string lower = LowerAscii(refEditorId);
        for (GameInstance &inst : world->cell.instances) {
            if (LowerAscii(inst.refEditorId) != lower)
                continue;
            inst.rotation = MulQuat(deltaRot, inst.rotation);
            if (inst.body.IsValid())
                world->physics.SetBodyRotation(inst.body, inst.rotation);
            break;
        }
    }
    return true;
}

bool GameSession::Impl::ScriptHasSpell(const std::string &spellId) const
{
    if (spellId.empty())
        return false;
    const std::string lower = LowerAscii(spellId);
    for (const std::string &known : spellbook) {
        if (LowerAscii(known) == lower)
            return true;
    }
    return false;
}

void GameSession::Impl::EnsureObjectScript(const std::string &refEditorId, const std::string &scriptId,
                                           bool markCellChanged)
{
    if (refEditorId.empty() || scriptId.empty())
        return;
    const EsmObject *script = FindScriptObject(scriptId);
    if (script == nullptr || !script->mwScript.present)
        return;
    const std::string canonical = script->editorId.empty() ? script->mwScript.id : script->editorId;
    const std::string key = refEditorId + "|" + LowerAscii(canonical);
    if (auto existing = objectScripts.find(key); existing != objectScripts.end()) {
        if (markCellChanged)
            existing->second.events["cellchanged"] = 1.0;
        return;
    }
    ObjectScriptInstance instance;
    instance.scriptId = LowerAscii(canonical);
    instance.refEditorId = refEditorId;
    instance.events["cellchanged"] = 1.0;
    objectScripts.emplace(key, std::move(instance));
}

void GameSession::Impl::SyncObjectScripts()
{
    if (world == nullptr)
        return;
    for (const GameInstance &inst : world->cell.instances) {
        if (!world->IsInActiveCell(inst) || inst.isTerrain)
            continue;
        const EsmObject *base = world->esm.FindObjectByEditorId(inst.baseEditorId);
        if (base == nullptr || base->scriptEditorId.empty())
            continue;
        EnsureObjectScript(inst.refEditorId, base->scriptEditorId, true);
    }
}

bool GameSession::Impl::IsActiveObjectRef(const std::string &refEditorId) const
{
    if (world == nullptr || refEditorId.empty())
        return false;
    const std::string lower = LowerAscii(refEditorId);
    if (lower.rfind("__item__", 0) == 0)
        return true; // inventory-attached object scripts always tick
    for (const GameInstance &inst : world->cell.instances) {
        if (world->IsInActiveCell(inst) && LowerAscii(inst.refEditorId) == lower)
            return true;
    }
    return false;
}

bool GameSession::Impl::RunObjectScript(const std::string &key)
{
    const auto it = objectScripts.find(key);
    if (it == objectScripts.end() || !it->second.active)
        return false;
    if (!IsActiveObjectRef(it->second.refEditorId))
        return true; // preserve locals for references outside the active cell
    {
        const std::string refLower = LowerAscii(it->second.refEditorId);
        for (const std::string &disabled : disabledRefs) {
            if (LowerAscii(disabled) == refLower)
                return true; // disabled objects do not tick their local scripts
        }
    }
    const EsmObject *script = FindScriptObject(it->second.scriptId);
    if (script == nullptr || !script->mwScript.present)
        return false;
    const std::string selfRef = it->second.refEditorId;
    if (selfRef.rfind("__item__", 0) == 0 && owner != nullptr && owner->ItemCount(selfRef.substr(8)) <= 0)
        return true; // inventory-attached script stops when the item leaves the player
    std::map<std::string, double> locals = it->second.locals;
    std::map<std::string, double> events = it->second.events;
    for (const auto &event : events) {
        if (event.second != 0.0)
            locals[event.first] = event.second; // declared event locals (e.g. short OnPCAdd)
    }
    MwScriptHost host;
    ConfigureScriptHost(host, selfRef, &events);
    ++scriptDepth;
    MwScriptResult result = MwScript::ExecuteRecord(script->mwScript, host, &locals);
    --scriptDepth;
    for (const auto &event : events) {
        if (event.second != 0.0) {
            const auto declared = result.locals.find(event.first);
            if (declared != result.locals.end())
                declared->second = 0.0;
        }
    }
    const auto current = objectScripts.find(key);
    if (current != objectScripts.end()) {
        current->second.locals = std::move(result.locals);
        events["cellchanged"] = 0.0;
        current->second.events = events;
        if (!result.ok)
            current->second.active = false;
    }
    FlushPendingCellTravel();
    return result.ok;
}

bool GameSession::Impl::StopObjectScript(const std::string &refEditorId, const std::string &scriptId)
{
    if (refEditorId.empty() || scriptId.empty())
        return false;
    const std::string lowerScript = LowerAscii(scriptId);
    bool removed = false;
    for (auto it = objectScripts.begin(); it != objectScripts.end();) {
        if (LowerAscii(it->second.refEditorId) == LowerAscii(refEditorId) &&
            it->second.scriptId == lowerScript) {
            it = objectScripts.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    return removed;
}

void GameSession::Impl::TriggerObjectEvent(const std::string &refEditorId, const std::string &eventName)
{
    if (refEditorId.empty() || eventName.empty() || dispatchingObjectEvent)
        return;
    dispatchingObjectEvent = true;
    std::vector<std::string> keys;
    const std::string refLower = LowerAscii(refEditorId);
    for (const auto &entry : objectScripts) {
        if (entry.second.active && LowerAscii(entry.second.refEditorId) == refLower)
            keys.push_back(entry.first);
    }
    for (const std::string &key : keys) {
        auto it = objectScripts.find(key);
        if (it == objectScripts.end() || !it->second.active)
            continue;
        it->second.events[eventName] = 1.0;
        RunObjectScript(key);
        if (auto again = objectScripts.find(key); again != objectScripts.end())
            again->second.events[eventName] = 0.0;
    }
    dispatchingObjectEvent = false;
}

void GameSession::Impl::RecordPlayedSound(const std::string &id, float seconds, bool loop)
{
    if (id.empty())
        return;
    const std::string lower = LowerAscii(id);
    float duration = std::max(0.1f, seconds);
    if (loop)
        duration = 30.0f; // looping scripts keep GetSoundPlaying true while re-triggered
    playingSounds[lower] = std::max(playingSounds[lower], duration);
}

std::string GameSession::Impl::ItemScriptRef(const std::string &itemId) const
{
    return "__item__" + LowerAscii(itemId);
}

void GameSession::Impl::TriggerItemEvent(const std::string &itemId, const std::string &eventName)
{
    if (world == nullptr || itemId.empty() || eventName.empty())
        return;
    const EsmObject *base = world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr || base->scriptEditorId.empty())
        return;
    const std::string ref = ItemScriptRef(base->editorId);
    EnsureObjectScript(ref, base->scriptEditorId);
    TriggerObjectEvent(ref, eventName);
}

PersistentNpcState &GameSession::Impl::PersistentNpc(const std::string &refEditorId)
{
    return persistentNpcs[LowerAscii(refEditorId)];
}

void GameSession::Impl::CaptureNpcRuntimeState()
{
    for (const NpcEntry &npc : npcs) {
        if (npc.refEditorId.empty() || npc.projected)
            continue;
        PersistentNpcState &state = persistentNpcs[LowerAscii(npc.refEditorId)];
        state.refEditorId = npc.refEditorId;
        state.baseEditorId = npc.baseEditorId;
        state.health = npc.health;
        state.maxHealth = npc.maxHealth;
        state.magicka = npc.magicka;
        state.maxMagicka = npc.maxMagicka;
        state.fatigue = npc.fatigue;
        state.maxFatigue = npc.maxFatigue;
        state.attackDamage = npc.attackDamage;
        state.armorRating = npc.armorRating;
        state.alive = npc.alive;
        state.hostile = npc.hostile;
        state.talkedToPlayer = npc.talkedToPlayer;
        state.disabled = (npc.skyrimPackageIndex == -2 && !npc.projected) ? false : npc.disabled;
        state.movedAway = npc.movedAway;
        state.aiPackage = npc.aiPackage;
        state.followRef = npc.followRef;
        state.aiPackageDone = npc.aiPackageDone;
        state.alarm = npc.alarm;
        state.forcedRun = npc.forcedRun;
        if (!npc.movedAway) {
            Vec3 pos = NpcPosition(npc);
            if (!npc.alive && world != nullptr && npc.instanceIndex < world->cell.instances.size())
                pos = world->cell.instances[npc.instanceIndex].position;
            state.position = pos;
            state.hasPosition = true;
            if (world != nullptr && npc.instanceIndex < world->cell.instances.size()) {
                state.rotation = world->cell.instances[npc.instanceIndex].rotation;
                state.hasRotation = true;
            }
        }
    }
}

bool GameSession::Impl::CellNameMatches(const std::string &cellName) const
{
    if (cellName.empty() || world == nullptr)
        return false;
    const std::string wanted = LowerAscii(cellName);
    if ((!cellEditorId.empty() && LowerAscii(cellEditorId) == wanted) ||
        (!world->cell.editorId.empty() && LowerAscii(world->cell.editorId) == wanted) ||
        (!world->cell.name.empty() && LowerAscii(world->cell.name) == wanted))
        return true;
    if (world->cell.exterior) {
        for (const StreamedCell &sc : world->streamedCells) {
            const EsmCell *c = world->esm.FindExteriorCell(sc.gridX, sc.gridY);
            if (c != nullptr &&
                (LowerAscii(c->editorId) == wanted || LowerAscii(c->fullName) == wanted))
                return true;
        }
    }
    return false;
}

bool GameSession::Impl::ProcessPendingCellTravel(std::string *error)
{
    if (!pendingCellTravel.active || world == nullptr)
        return false;
    PendingCellTravel travel = pendingCellTravel;
    pendingCellTravel.active = false;
    const EsmCell *target = nullptr;
    const std::string wanted = LowerAscii(travel.cellName);
    if (travel.exterior) {
        target = world->esm.FindExteriorCell(travel.gridX, travel.gridY);
    } else {
        for (const EsmCell &cell : world->esm.cells) {
            if (LowerAscii(cell.editorId) == wanted || LowerAscii(cell.fullName) == wanted) {
                target = &cell;
                break;
            }
        }
        if (target == nullptr)
            return Fail(error, "unknown cell '" + travel.cellName + "'");
    }
    std::string loadCellId;
    bool exterior = false;
    int32_t gridX = 0, gridY = 0;
    if (travel.exterior) {
        exterior = true;
        gridX = travel.gridX;
        gridY = travel.gridY;
        loadCellId = target != nullptr && !target->editorId.empty()
                         ? target->editorId
                         : "Cell_" + std::to_string(gridX) + "_" + std::to_string(gridY);
    } else {
        exterior = !target->IsInterior();
        gridX = target->gridX;
        gridY = target->gridY;
        loadCellId = target->editorId;
    }
    if (!LoadCell(loadCellId, error, exterior, gridX, gridY))
        return false;
    RayHit hit = world->physics.CastRay({travel.position.x, travel.position.y + 1.5f, travel.position.z},
                                        {0.0f, -10.0f, 0.0f});
    if (hit.hit && hit.normal.y > 0.5f)
        travel.position.y = hit.point.y + 0.05f;
    if (owner != nullptr) {
        owner->SetPlayerPosition(travel.position);
        owner->SetPlayerAim(travel.yaw, 0.0f);
        owner->ShowMessage("Entered " + world->cell.name);
    }
    return true;
}

void GameSession::Impl::FlushPendingCellTravel()
{
    if (scriptDepth != 0 || inUpdate || !pendingCellTravel.active)
        return;
    std::string travelError;
    if (!ProcessPendingCellTravel(&travelError) && !travelError.empty() && owner != nullptr)
        owner->ShowMessage("PositionCell failed: " + travelError);
}

std::string GameSession::Impl::ResolveSoundGenPath(const std::string &creatureEditorId, int type)
{
    const std::string lowerCreature = LowerAscii(creatureEditorId);
    const auto cacheKey = std::make_pair(lowerCreature, type);
    if (const auto cached = soundGenCache.find(cacheKey); cached != soundGenCache.end())
        return cached->second;
    std::string result;
    if (world != nullptr) {
        const EsmObject *specific = nullptr;
        const EsmObject *fallback = nullptr;
        for (const EsmObject &obj : world->esm.objects) {
            if (obj.type != "SNDG" || !obj.soundGen.present || obj.soundGen.type != type)
                continue;
            const std::string creature = LowerAscii(obj.soundGen.creatureEditorId);
            if (!creature.empty() && creature == lowerCreature)
                specific = &obj;
            else if (creature.empty())
                fallback = &obj;
            if (specific != nullptr)
                break;
        }
        const EsmObject *chosen = specific != nullptr ? specific : fallback;
        if (chosen != nullptr && !chosen->soundGen.soundEditorId.empty()) {
            const EsmObject *soun = world->esm.FindObjectByEditorId(chosen->soundGen.soundEditorId);
            if (soun != nullptr && soun->type == "SOUN" && !soun->sound.file.empty()) {
                result = soun->sound.file;
                for (char &ch : result) {
                    if (ch == '\\')
                        ch = '/';
                }
            }
        }
    }
    soundGenCache.emplace(cacheKey, result);
    return result;
}

void GameSession::Impl::QueueNpcSound(const NpcEntry &npc, int type, float volume)
{
    if (type < 0 || type >= static_cast<int>(npc.sounds.size()))
        return;
    const std::string &path = npc.sounds[static_cast<size_t>(type)];
    if (path.empty())
        return;
    PendingSoundEvent event;
    event.path = path;
    event.position = NpcPosition(npc);
    event.volume = std::max(0.05f, std::min(1.5f, volume));
    event.relative = false;
    if (pendingSoundEvents.size() >= 16)
        pendingSoundEvents.erase(pendingSoundEvents.begin());
    pendingSoundEvents.push_back(std::move(event));
}

bool GameSession::Impl::IsSoulGemItemId(const std::string &itemId) const
{
    if (itemId.empty() || world == nullptr)
        return false;
    const std::string lowerId = LowerAscii(itemId);
    if (lowerId.find("soulgem") != std::string::npos || lowerId.find("soul_gem") != std::string::npos)
        return true;
    const EsmObject *gem = world->esm.FindObjectByEditorId(itemId);
    return gem != nullptr && LowerAscii(gem->fullName).find("soul gem") != std::string::npos;
}

int GameSession::Impl::SoulGemCapacity(const std::string &itemId) const
{
    if (world == nullptr)
        return 0;
    const EsmObject *gem = world->esm.FindObjectByEditorId(itemId);
    if (gem == nullptr || !gem->item.present || gem->item.value <= 0)
        return 0;
    const float mult = GameSettingFloat("fSoulGemMult", 3.0f);
    return static_cast<int>(std::floor(static_cast<float>(gem->item.value) * std::max(0.0f, mult)));
}

bool GameSession::Impl::TryFillSoulGem(int soulValue, const std::string &creatureEditorId)
{
    if (soulValue <= 0 || world == nullptr)
        return false;
    std::string bestId;
    int bestCapacity = std::numeric_limits<int>::max();
    for (const auto &category : inventory) {
        for (const auto &entry : category.second) {
            if (entry.second <= 0 || !IsSoulGemItemId(entry.first))
                continue;
            const int capacity = SoulGemCapacity(entry.first);
            if (capacity < soulValue)
                continue;
            const auto filled = soulGemCharges.find(LowerAscii(entry.first));
            const int filledCount = filled != soulGemCharges.end() ? static_cast<int>(filled->second.size()) : 0;
            if (entry.second - filledCount <= 0)
                continue; // every carried gem of this kind already holds a soul
            if (capacity < bestCapacity) {
                bestCapacity = capacity;
                bestId = entry.first;
            }
        }
    }
    if (bestId.empty())
        return false;
    FilledSoulGem charge;
    charge.soul = soulValue;
    charge.creatureId = LowerAscii(creatureEditorId);
    soulGemCharges[LowerAscii(bestId)].push_back(std::move(charge));
    const EsmObject *gem = world->esm.FindObjectByEditorId(bestId);
    const std::string gemName = gem != nullptr && !gem->fullName.empty() ? gem->fullName : bestId;
    lastMessage = "Trapped soul in " + gemName + " (" + std::to_string(soulValue) + ")";
    notifications.push_back(lastMessage);
    if (notifications.size() > kMaxNotifications)
        notifications.erase(notifications.begin());
    return true;
}

void GameSession::Impl::SetRefEnabledInternal(const std::string &refEditorId, bool enabled)
{
    if (refEditorId.empty())
        return;
    if (enabled)
        disabledRefs.erase(refEditorId);
    else
        disabledRefs.insert(refEditorId);
    const std::string lower = LowerAscii(refEditorId);
    if (world != nullptr) {
        for (GameInstance &inst : world->cell.instances) {
            if (LowerAscii(inst.refEditorId) != lower && LowerAscii(inst.baseEditorId) != lower)
                continue;
            inst.disabled = !enabled;
            if (inst.body.IsValid())
                world->physics.SetBodyEnabled(inst.body, enabled);
            if (enabled && !inst.collected && !inst.isTerrain) {
                const EsmObject *base = world->esm.FindObjectByEditorId(inst.baseEditorId);
                if (base != nullptr && !base->scriptEditorId.empty())
                    EnsureObjectScript(inst.refEditorId, base->scriptEditorId);
            }
        }
    }
    for (NpcEntry &npc : npcs) {
        if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower) {
            npc.disabled = !enabled;
            if (!enabled) {
                npc.attackCooldown = 0.0f;
                npc.stepDistance = 0.0f;
            }
        }
    }
}

void GameSession::Impl::ReapplyDisabledRefs()
{
    if (world == nullptr)
        return;
    for (GameInstance &inst : world->cell.instances) {
        if (inst.disabled) {
            inst.disabled = false;
            if (inst.body.IsValid())
                world->physics.SetBodyEnabled(inst.body, true);
        }
    }
    for (NpcEntry &npc : npcs)
        npc.disabled = false;
    const std::set<std::string> disabled = disabledRefs;
    disabledRefs.clear();
    for (const std::string &ref : disabled)
        SetRefEnabledInternal(ref, false);
    // Schedule-driven absence (exterior staging or interior actors out on a package) is not a script disable.
    for (NpcEntry &npc : npcs) {
        if (!npc.alive || npc.movedAway || npc.skyrimPackageIndex != -2)
            continue;
        npc.disabled = true;
        if (npc.instanceIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[npc.instanceIndex];
            inst.disabled = true;
            if (inst.body.IsValid())
                world->physics.SetBodyEnabled(inst.body, false);
        }
    }
}

void GameSession::Impl::QueueVoiceSound(const std::string &soundPath)
{
    if (soundPath.empty())
        return;
    std::string normalized = soundPath;
    for (char &ch : normalized) {
        if (ch == '\\')
            ch = '/';
    }
    while (!normalized.empty() && normalized.front() == '/')
        normalized.erase(normalized.begin());
    std::string lower = LowerAscii(normalized);
    if (lower.rfind("sound/", 0) != 0)
        normalized = "Sound/" + normalized;
    pendingSound = normalized;
    if (world != nullptr && !world->manifest.dataDirPath.empty()) {
        const std::filesystem::path dataDir = std::filesystem::u8path(world->manifest.dataDirPath);
        std::error_code ec;
        if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".wav") == 0 &&
            !std::filesystem::exists(dataDir / std::filesystem::u8path(pendingSound), ec)) {
            std::string mp3 = pendingSound.substr(0, pendingSound.size() - 4) + ".mp3";
            std::error_code mp3Ec;
            if (std::filesystem::exists(dataDir / std::filesystem::u8path(mp3), mp3Ec))
                pendingSound = std::move(mp3);
        }
    }
}

bool GameSession::Impl::NpcHasEffect(const NpcEntry &npc, int effectIndex) const
{
    for (const RpgActiveEffect &fx : npc.activeEffects) {
        if (fx.remaining > 0.0f && fx.effectIndex == effectIndex && fx.magnitude > 0.0f)
            return true;
    }
    return false;
}

float GameSession::Impl::NpcEffectMagnitude(const NpcEntry &npc, int effectIndex) const
{
    float total = 0.0f;
    for (const RpgActiveEffect &fx : npc.activeEffects) {
        if (fx.remaining > 0.0f && fx.effectIndex == effectIndex)
            total += fx.magnitude;
    }
    return total;
}

float GameSession::Impl::NpcEffectiveAttribute(const NpcEntry &npc, int attribute) const
{
    float value = NpcBaseAttributeValue(npc, attribute);
    for (const RpgActiveEffect &fx : npc.activeEffects) {
        if (fx.remaining <= 0.0f || fx.attribute != attribute)
            continue;
        if (fx.effectIndex == RpgEffect::FortifyAttribute)
            value += fx.magnitude;
        else if (fx.effectIndex == RpgEffect::DrainAttribute || fx.effectIndex == RpgEffect::DamageAttribute ||
                 fx.effectIndex == RpgEffect::AbsorbAttribute)
            value -= fx.magnitude;
    }
    return std::max(0.0f, value);
}

float GameSession::Impl::NpcEvasion(const NpcEntry &npc) const
{
    float evasion = RpgSystem::TargetEvasion(NpcEffectiveAttribute(npc, RpgAttrAgility),
                                             NpcEffectiveAttribute(npc, RpgAttrLuck), npc.fatigue, npc.maxFatigue, 0.0f);
    evasion -= NpcEffectMagnitude(npc, RpgEffect::Blind) * 0.5f;
    evasion += NpcEffectMagnitude(npc, RpgEffect::Chameleon) * 0.5f;
    evasion += NpcEffectMagnitude(npc, RpgEffect::Sanctuary);
    if (NpcEffectMagnitude(npc, RpgEffect::Invisibility) > 0.0f)
        evasion += 100.0f;
    return std::max(0.0f, evasion);
}

float GameSession::Impl::NpcEffectiveAttackDamage(const NpcEntry &npc) const
{
    return std::max(0.0f, npc.attackDamage + NpcEffectMagnitude(npc, RpgEffect::FortifyAttack));
}

void GameSession::Impl::ScaleEffectsForNpcResist(const NpcEntry &npc, const std::vector<EsmSpellEffect> &effects,
                                                 std::vector<EsmSpellEffect> &out) const
{
    out.clear();
    const ScriptResistProfile &resist = npc.resist;
    for (const EsmSpellEffect &fx : effects) {
        float scale = 1.0f;
        if (fx.effectIndex == RpgEffect::FireDamage)
            scale = std::clamp(1.0f - 0.01f * resist.fire, 0.0f, 2.0f);
        else if (fx.effectIndex == RpgEffect::FrostDamage)
            scale = std::clamp(1.0f - 0.01f * resist.frost, 0.0f, 2.0f);
        else if (fx.effectIndex == RpgEffect::ShockDamage)
            scale = std::clamp(1.0f - 0.01f * resist.shock, 0.0f, 2.0f);
        else if (fx.effectIndex == RpgEffect::Poison)
            scale = std::clamp(1.0f - 0.01f * resist.poison, 0.0f, 2.0f);
        else if (fx.effectIndex == RpgEffect::Paralyze)
            scale = std::clamp(1.0f - 0.01f * resist.paralysis, 0.0f, 2.0f);
        else if (world != nullptr && fx.effectIndex >= 0 && fx.effectIndex < 143 &&
                 EsmMagicEffectIsHarmful(world->esm, fx.effectIndex))
            scale = std::clamp(1.0f - 0.01f * resist.magicka, 0.0f, 2.0f);
        int weaknessIndex = -1;
        if (fx.effectIndex == RpgEffect::FireDamage)
            weaknessIndex = RpgEffect::WeaknessToFire;
        else if (fx.effectIndex == RpgEffect::FrostDamage)
            weaknessIndex = RpgEffect::WeaknessToFrost;
        else if (fx.effectIndex == RpgEffect::ShockDamage)
            weaknessIndex = RpgEffect::WeaknessToShock;
        else if (fx.effectIndex == RpgEffect::Poison)
            weaknessIndex = RpgEffect::WeaknessToPoison;
        if (weaknessIndex >= 0)
            scale += 0.01f * NpcEffectMagnitude(npc, weaknessIndex);
        if (world != nullptr && fx.effectIndex >= 0 && fx.effectIndex < 143 &&
            EsmMagicEffectIsHarmful(world->esm, fx.effectIndex))
            scale += 0.01f * NpcEffectMagnitude(npc, RpgEffect::WeaknessToMagicka);
        scale = std::clamp(scale, 0.0f, 4.0f);
        if (!(scale > 0.0f))
            continue;
        EsmSpellEffect applied = fx;
        if (std::fabs(scale - 1.0f) > 1.0e-4f) {
            applied.magnitudeMin = static_cast<int32_t>(std::lround(fx.magnitudeMin * scale));
            applied.magnitudeMax = static_cast<int32_t>(std::lround(fx.magnitudeMax * scale));
            if ((fx.magnitudeMin != 0 || fx.magnitudeMax != 0) && applied.magnitudeMin == 0 &&
                applied.magnitudeMax == 0) {
                applied.magnitudeMin = 1;
                applied.magnitudeMax = 1;
            }
        }
        out.push_back(applied);
    }
}

void GameSession::Impl::ApplySpellEffectsToNpc(NpcEntry &npc, const std::vector<EsmSpellEffect> &effects,
                                               const std::string &sourceSpell)
{
    const size_t index = static_cast<size_t>(&npc - npcs.data());
    auto queueActive = [&](int effectIndex, float magnitude, float remaining, const EsmSpellEffect &fx) {
        RpgActiveEffect active;
        active.effectIndex = effectIndex;
        active.effectName = RpgSystem::EffectName(effectIndex);
        active.magnitude = magnitude;
        active.remaining = remaining > 0.0f ? remaining : 1.0f;
        active.duration = active.remaining;
        active.sourceSpell = LowerAscii(sourceSpell);
        active.attribute = fx.attribute;
        active.skill = fx.skill;
        npc.activeEffects.push_back(std::move(active));
    };
    for (const EsmSpellEffect &fx : effects) {
        if (!npc.alive)
            break;
        const int effectIndex = fx.effectIndex;
        const float magnitude = RpgSystem::EffectMagnitude(fx);
        const float duration = static_cast<float>(std::max(0, fx.duration));
        if (effectIndex == RpgEffect::Dispel) {
            npc.activeEffects.clear();
            continue;
        }
        if (effectIndex == RpgEffect::CurePoison || effectIndex == RpgEffect::CureParalyzation) {
            const int cureTarget = effectIndex == RpgEffect::CurePoison ? RpgEffect::Poison : RpgEffect::Paralyze;
            npc.activeEffects.erase(
                std::remove_if(npc.activeEffects.begin(), npc.activeEffects.end(),
                               [&](const RpgActiveEffect &active) { return active.effectIndex == cureTarget; }),
                npc.activeEffects.end());
            continue;
        }
        if (effectIndex == RpgEffect::CureCommonDisease || effectIndex == RpgEffect::CureBlightDisease ||
            effectIndex == RpgEffect::CureCorprusDisease || effectIndex == RpgEffect::RemoveCurse)
            continue;
        if (IsDirectDamageSpellEffect(effectIndex)) {
            const float total = magnitude * static_cast<float>(std::max(1, fx.duration));
            if (total > 0.0f)
                DamageNpc(index, total);
            continue;
        }
        if (effectIndex == RpgEffect::RestoreHealth || effectIndex == RpgEffect::RestoreMagicka ||
            effectIndex == RpgEffect::RestoreFatigue) {
            if (duration > 0.0f) {
                queueActive(effectIndex, magnitude, duration, fx);
                continue;
            }
            if (effectIndex == RpgEffect::RestoreHealth) {
                npc.health = std::min(npc.maxHealth, npc.health + magnitude);
                if (npc.health > 0.0f)
                    npc.alive = true;
            } else if (effectIndex == RpgEffect::RestoreMagicka) {
                npc.magicka = std::min(npc.maxMagicka, npc.magicka + magnitude);
            } else {
                npc.fatigue = std::min(npc.maxFatigue, npc.fatigue + magnitude);
            }
            continue;
        }
        if (effectIndex == RpgEffect::DamageMagicka || effectIndex == RpgEffect::DrainMagicka) {
            npc.magicka = std::max(0.0f, npc.magicka - magnitude * static_cast<float>(std::max(1, fx.duration)));
            continue;
        }
        if (effectIndex == RpgEffect::DamageFatigue || effectIndex == RpgEffect::DrainFatigue) {
            npc.fatigue = std::max(0.0f, npc.fatigue - magnitude * static_cast<float>(std::max(1, fx.duration)));
            continue;
        }
        if (effectIndex == RpgEffect::RestoreAttribute || effectIndex == RpgEffect::RestoreSkill)
            continue;
        auto dropActive = [&](std::initializer_list<int> which) {
            npc.activeEffects.erase(
                std::remove_if(npc.activeEffects.begin(), npc.activeEffects.end(),
                               [&](const RpgActiveEffect &active) {
                                   for (int candidate : which) {
                                       if (active.effectIndex == candidate)
                                           return true;
                                   }
                                   return false;
                               }),
                npc.activeEffects.end());
        };
        const float activeDuration = duration > 0.0f ? duration : 1.0f;
        if (effectIndex == RpgEffect::CalmHumanoid || effectIndex == RpgEffect::CalmCreature) {
            npc.hostile = false;
            npc.assaultReported = false;
            dropActive({RpgEffect::FrenzyHumanoid, RpgEffect::FrenzyCreature, RpgEffect::DemoralizeHumanoid,
                        RpgEffect::DemoralizeCreature});
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::FrenzyHumanoid || effectIndex == RpgEffect::FrenzyCreature) {
            npc.hostile = true;
            dropActive({RpgEffect::CalmHumanoid, RpgEffect::CalmCreature, RpgEffect::DemoralizeHumanoid,
                        RpgEffect::DemoralizeCreature, RpgEffect::CommandHumanoid, RpgEffect::CommandCreature});
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::DemoralizeHumanoid || effectIndex == RpgEffect::DemoralizeCreature ||
            effectIndex == RpgEffect::CommandHumanoid || effectIndex == RpgEffect::CommandCreature) {
            npc.hostile = false;
            npc.assaultReported = false;
            dropActive({RpgEffect::CalmHumanoid, RpgEffect::CalmCreature, RpgEffect::FrenzyHumanoid,
                        RpgEffect::FrenzyCreature});
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::DisintegrateWeapon) {
            npc.attackDamage = std::max(0.0f, npc.attackDamage - magnitude);
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::DisintegrateArmor) {
            npc.armorRating = std::max(0.0f, npc.armorRating - magnitude);
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::FortifyAttribute || effectIndex == RpgEffect::DrainAttribute ||
            effectIndex == RpgEffect::DamageAttribute || effectIndex == RpgEffect::AbsorbAttribute ||
            effectIndex == RpgEffect::FortifySkill || effectIndex == RpgEffect::DrainSkill ||
            effectIndex == RpgEffect::DamageSkill || effectIndex == RpgEffect::AbsorbSkill ||
            effectIndex == RpgEffect::Burden || effectIndex == RpgEffect::Levitate ||
            effectIndex == RpgEffect::Blind || effectIndex == RpgEffect::Chameleon ||
            effectIndex == RpgEffect::Invisibility || effectIndex == RpgEffect::Sanctuary ||
            effectIndex == RpgEffect::FortifyAttack || effectIndex == RpgEffect::WeaknessToFire ||
            effectIndex == RpgEffect::WeaknessToFrost || effectIndex == RpgEffect::WeaknessToShock ||
            effectIndex == RpgEffect::WeaknessToMagicka || effectIndex == RpgEffect::WeaknessToPoison) {
            queueActive(effectIndex, magnitude, activeDuration, fx);
            continue;
        }
        if (effectIndex == RpgEffect::Poison || effectIndex == RpgEffect::Paralyze ||
            effectIndex == RpgEffect::Silence || duration > 0.0f) {
            queueActive(effectIndex, magnitude, activeDuration, fx);
        }
    }
    SyncNpcSnapshots();
}

void GameSession::Impl::TickNpcEffects(NpcEntry &npc, float deltaSeconds)
{
    if (npc.disabled || !npc.alive || npc.activeEffects.empty() || !(deltaSeconds > 0.0f))
        return;
    float poisonDamage = 0.0f;
    float restoreHealth = 0.0f;
    float restoreMagicka = 0.0f;
    float restoreFatigue = 0.0f;
    for (RpgActiveEffect &fx : npc.activeEffects) {
        if (fx.remaining <= 0.0f)
            continue;
        const float step = std::min(deltaSeconds, fx.remaining);
        if (fx.effectIndex == RpgEffect::Poison)
            poisonDamage += fx.magnitude * step;
        else if (fx.effectIndex == RpgEffect::RestoreHealth)
            restoreHealth += fx.magnitude * step;
        else if (fx.effectIndex == RpgEffect::RestoreMagicka)
            restoreMagicka += fx.magnitude * step;
        else if (fx.effectIndex == RpgEffect::RestoreFatigue)
            restoreFatigue += fx.magnitude * step;
        fx.remaining -= deltaSeconds;
    }
    npc.activeEffects.erase(
        std::remove_if(npc.activeEffects.begin(), npc.activeEffects.end(),
                       [](const RpgActiveEffect &fx) { return fx.remaining <= 1.0e-5f; }),
        npc.activeEffects.end());
    if (restoreHealth > 0.0f)
        npc.health = std::min(npc.maxHealth, npc.health + restoreHealth);
    if (restoreMagicka > 0.0f)
        npc.magicka = std::min(npc.maxMagicka, npc.magicka + restoreMagicka);
    if (restoreFatigue > 0.0f)
        npc.fatigue = std::min(npc.maxFatigue, npc.fatigue + restoreFatigue);
    if (poisonDamage > 0.0f) {
        const size_t index = static_cast<size_t>(&npc - npcs.data());
        DamageNpc(index, poisonDamage);
    } else {
        SyncNpcSnapshots();
    }
}

void GameSession::Impl::SetWerewolfInternal(bool wolf)
{
    if (isWerewolf == wolf || world == nullptr)
        return;
    if (wolf) {
        haveHumanWerewolfState = true;
        humanAttributes = rpg.attributes;
        humanSkills = rpg.skills;
        humanBaseEffectMagnitude = rpg.baseEffectMagnitude;
        humanHealth = stats.health;
        humanMaxHealth = stats.maxHealth;
        humanMagicka = stats.magicka;
        humanMaxMagicka = stats.maxMagicka;
        humanStamina = stats.stamina;
        humanMaxStamina = stats.maxStamina;
        isWerewolf = true;
        activeSpellId.clear();
        equipment.clear();
        if (owner != nullptr) {
            const EsmObject *robe = world->esm.FindObjectByEditorId("werewolfrobe");
            if (robe != nullptr) {
                if (owner->ItemCount("werewolfrobe") <= 0)
                    (void)owner->AddItem("werewolfrobe", 1);
                equipment["ROBE"] = "werewolfrobe";
            }
        }
        rpg.activeEffects.erase(
            std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                           [](const RpgActiveEffect &fx) { return fx.remaining < 1.0e8f; }),
            rpg.activeEffects.end());
        static const char *const kAttrSettings[kRpgAttributeCount] = {
            "fWerewolfStrength",  "fWerewolfIntellegence", "fWerewolfWillpower", "fWerewolfAgility",
            "fWerewolfSpeed",     "fWerewolfEndurance",    "fWerewolfPersonality", "fWerewolfLuck"};
        static const char *const kSkillSettings[kRpgSkillCount] = {
            "fWerewolfBlock",      "fWerewolfArmorer",      "fWerewolfMediumarmor",  "fWerewolfHeavyarmor",
            "fWerewolfBluntweapon", "fWerewolfLongblade",   "fWerewolfAxe",          "fWerewolfSpear",
            "fWerewolfAthletics",  "fWerewolfEnchant",      "fWerewolfDestruction",  "fWerewolfAlteration",
            "fWerewolfIllusion",   "fWerewolfConjuration",  "fWerewolfMysticism",    "fWerewolfRestoration",
            "fWerewolfAlchemy",    "fWerewolfUnarmored",    "fWerewolfSecurity",     "fWerewolfSneak",
            "fWerewolfAcrobatics", "fWerewolfLightarmor",   "fWerewolfShortblade",   "fWerewolfMarksman",
            "fWerewolfMerchantile", "fWerewolfSpeechcraft", "fWerewolfHandtohand"};
        for (int i = 0; i < kRpgAttributeCount; ++i)
            rpg.attributes[static_cast<size_t>(i)] =
                std::clamp(GameSettingFloat(kAttrSettings[i], rpg.attributes[static_cast<size_t>(i)]), 0.0f, 1000.0f);
        for (int i = 0; i < kRpgSkillCount; ++i) {
            if (i == RpgSkillAcrobatics)
                continue;
            rpg.skills[static_cast<size_t>(i)] =
                std::clamp(GameSettingFloat(kSkillSettings[i], rpg.skills[static_cast<size_t>(i)]), 0.0f, 100.0f);
        }
        SyncDerivedStats(false);
        const float healthFactor = std::max(0.1f, GameSettingFloat("fWereWolfHealth", 2.0f));
        stats.maxHealth = std::max(1.0f, stats.maxHealth * healthFactor);
        stats.health = stats.maxHealth;
        stats.magicka = std::clamp(stats.magicka, 0.0f, stats.maxMagicka);
        stats.stamina = std::clamp(stats.stamina, 0.0f, stats.maxStamina);
        stats.dead = false;
    } else {
        isWerewolf = false;
        if (haveHumanWerewolfState) {
            rpg.attributes = humanAttributes;
            rpg.skills = humanSkills;
            rpg.baseEffectMagnitude = humanBaseEffectMagnitude;
            SyncDerivedStats(false);
            stats.maxHealth = std::max(1.0f, humanMaxHealth > 0.0f ? humanMaxHealth : stats.maxHealth);
            stats.health = std::clamp(humanHealth, 0.0f, stats.maxHealth);
            stats.maxMagicka = std::max(0.0f, humanMaxMagicka > 0.0f ? humanMaxMagicka : stats.maxMagicka);
            stats.magicka = std::clamp(humanMagicka, 0.0f, stats.maxMagicka);
            stats.maxStamina = std::max(1.0f, humanMaxStamina > 0.0f ? humanMaxStamina : stats.maxStamina);
            stats.stamina = std::clamp(humanStamina, 0.0f, stats.maxStamina);
            stats.dead = stats.health <= 0.0f;
            haveHumanWerewolfState = false;
        }
        if (owner != nullptr) {
            equipment.erase("ROBE");
            const int count = owner->ItemCount("werewolfrobe");
            if (count > 0)
                (void)owner->RemoveItem("werewolfrobe", count);
        }
        if (activeSpellId.empty())
            PickDefaultSpell();
    }
    if (owner != nullptr && world != nullptr) {
        const Vec3 playerPos = owner->PlayerPosition();
        const float radius = std::max(1.0f, GameSettingFloat("fAlarmRadius", 2000.0f) * kNifGameUnitToMeters);
        bool detected = false;
        bool reported = false;
        for (size_t i = 0; i < npcs.size(); ++i) {
            NpcEntry &npc = npcs[i];
            if (!npc.alive || npc.disabled)
                continue;
            const EsmObject *npcBase = world->esm.FindObjectByEditorId(npc.baseEditorId);
            if (npcBase == nullptr || npcBase->type != "NPC_")
                continue;
            const Vec3 npcPos = NpcPosition(npc);
            const float dist = Length(Sub(npcPos, playerPos));
            if (dist > radius)
                continue;
            if (sneaking && dist > 3.0f)
                continue;
            const Vec3 eye = Add(npcPos, {0.0f, 1.5f, 0.0f});
            const Vec3 target = Add(playerPos, {0.0f, 1.0f, 0.0f});
            if (!HasClearLineToNpc(eye, target, i))
                continue;
            detected = true;
            if (npc.alarm > 0) {
                reported = true;
                npc.hostile = true;
            }
        }
        if (detected) {
            runtimeGlobals["pcknownwerewolf"] = 1.0;
            if (reported)
                bounty += std::max(0, GameSettingInt("iWereWolfBounty", 1000));
            std::string message = "You have been detected as a known werewolf.";
            (void)world->esm.GetGameSettingString("sWerewolfAlarmMessage", message);
            if (message.empty())
                message = "You have been detected as a known werewolf.";
            ShowModalMessage(message);
            SyncNpcSnapshots();
        }
    }
    ++worldRevision;
}

void GameSession::Impl::ApplyWerewolfAcrobaticsInternal()
{
    const float acrobatics = std::clamp(GameSettingFloat("fWerewolfAcrobatics", 100.0f), 0.0f, 100.0f);
    rpg.skills[RpgSkillAcrobatics] = acrobatics;
}

void GameSession::Impl::RebuildScaledInstanceBody(GameInstance &inst, size_t instanceIndex)
{
    if (world == nullptr || !inst.body.IsValid())
        return;
    const uint32_t oldBody = inst.body.value;
    const Vec3 linearVelocity = world->physics.GetLinearVelocity(inst.body);
    const Vec3 angularVelocity = world->physics.GetAngularVelocity(inst.body);
    world->physics.RemoveBody(inst.body);
    inst.body = BodyId{};
    BodySettings settings;
    BodyId id;
    if (inst.assembledCharacter || inst.baseType == "CREA" || inst.baseType == "NPC_") {
        const bool creature = inst.baseType == "CREA";
        const float halfX = (creature ? 0.45f : 0.28f) * inst.scale;
        const float halfY = (creature ? 0.55f : 0.85f) * inst.scale;
        settings.position = {inst.position.x, inst.position.y + halfY, inst.position.z};
        settings.rotation = inst.rotation;
        id = world->physics.AddBox({halfX, halfY, halfX}, settings);
    } else if (inst.modelIndex < world->models.size()) {
        const GameModel &model = world->models[inst.modelIndex];
        if (inst.dynamic) {
            float mn[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max()};
            float mx[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                           -std::numeric_limits<float>::max()};
            for (const NifVertex &v : model.nif.vertices) {
                mn[0] = std::min(mn[0], v.px); mx[0] = std::max(mx[0], v.px);
                mn[1] = std::min(mn[1], v.py); mx[1] = std::max(mx[1], v.py);
                mn[2] = std::min(mn[2], v.pz); mx[2] = std::max(mx[2], v.pz);
            }
            if (mn[0] <= mx[0]) {
                const Vec3 scaledMin{mn[0] * inst.scale, mn[1] * inst.scale, mn[2] * inst.scale};
                const Vec3 scaledMax{mx[0] * inst.scale, mx[1] * inst.scale, mx[2] * inst.scale};
                const Vec3 localCenter{0.5f * (scaledMin.x + scaledMax.x), 0.5f * (scaledMin.y + scaledMax.y),
                                       0.5f * (scaledMin.z + scaledMax.z)};
                const Vec3 halfExtents{std::max(0.5f * (scaledMax.x - scaledMin.x), 0.06f),
                                       std::max(0.5f * (scaledMax.y - scaledMin.y), 0.06f),
                                       std::max(0.5f * (scaledMax.z - scaledMin.z), 0.06f)};
                settings.dynamic = true;
                settings.position = Add(inst.position, Rotate(inst.rotation, localCenter));
                settings.rotation = inst.rotation;
                settings.friction = 0.6f;
                settings.restitution = 0.05f;
                settings.linearDamping = 0.05f;
                settings.angularDamping = 0.2f;
                id = world->physics.AddBox(halfExtents, settings);
                if (id.IsValid()) {
                    world->physics.SetLinearVelocity(id, linearVelocity);
                    world->physics.SetAngularVelocity(id, angularVelocity);
                    const Vec3 bodyPos = world->physics.GetPosition(id);
                    const Quat bodyRot = world->physics.GetRotation(id);
                    const Quat conjRot{-bodyRot.x, -bodyRot.y, -bodyRot.z, bodyRot.w};
                    inst.bodyToModelPos = Rotate(conjRot, Sub(inst.position, bodyPos));
                    auto mulQ = [](const Quat &a, const Quat &b) {
                        return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                                    a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                                    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                                    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
                    };
                    inst.bodyToModelRot = mulQ(conjRot, inst.rotation);
                }
            }
        } else {
            std::vector<Vec3> positions;
            positions.reserve(model.nif.vertices.size());
            for (const NifVertex &v : model.nif.vertices)
                positions.push_back({v.px * inst.scale, v.py * inst.scale, v.pz * inst.scale});
            settings.position = inst.position;
            settings.rotation = inst.rotation;
            id = world->physics.AddTriangleMesh(positions, model.nif.indices, settings);
        }
    }
    if (!id.IsValid())
        return;
    inst.body = id;
    if (inst.disabled)
        world->physics.SetBodyEnabled(id, false);
    for (size_t i = 0; i < npcs.size(); ++i) {
        if (npcs[i].instanceIndex == instanceIndex) {
            bodyToNpc.erase(oldBody);
            bodyToNpc[id.value] = i;
            break;
        }
    }
}

bool GameSession::Impl::SetScriptPositionAxis(const std::string &refEditorId, const std::string &axis,
                                              double value, bool relative)
{
    if (!std::isfinite(value))
        return false;
    const std::string ax = LowerAscii(axis);
    if (ax != "x" && ax != "y" && ax != "z")
        return false;
    const float val = static_cast<float>(value * kNifGameUnitToMeters);
    auto applyGameAxis = [&](Vec3 &enginePos) {
        // Game (X, Y, Z) maps to Engine (X, Z, -Y).
        if (ax == "x")
            enginePos.x = relative ? enginePos.x + val : val;
        else if (ax == "y")
            enginePos.z = relative ? enginePos.z - val : -val;
        else
            enginePos.y = relative ? enginePos.y + val : val;
    };
    const bool player = refEditorId.empty() || LowerAscii(refEditorId) == "player";
    if (player) {
        if (owner == nullptr)
            return false;
        Vec3 pos = owner->PlayerPosition();
        applyGameAxis(pos);
        owner->SetPlayerPosition(pos);
        return true;
    }
    const std::string lower = LowerAscii(refEditorId);
    for (NpcEntry &npc : npcs) {
        if (LowerAscii(npc.refEditorId) != lower && LowerAscii(npc.baseEditorId) != lower)
            continue;
        Vec3 pos = NpcPosition(npc);
        applyGameAxis(pos);
        if (npc.hasAgent)
            npc.agent.SetPosition(pos);
        npc.staticPosition = pos;
        if (world != nullptr && npc.instanceIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[npc.instanceIndex];
            inst.position = pos;
            if (inst.body.IsValid())
                world->physics.SetBodyPosition(inst.body, pos);
        }
        SyncNpcSnapshots();
        return true;
    }
    if (world != nullptr) {
        for (GameInstance &inst : world->cell.instances) {
            if (LowerAscii(inst.refEditorId) != lower && LowerAscii(inst.baseEditorId) != lower)
                continue;
            applyGameAxis(inst.position);
            if (inst.body.IsValid())
                world->physics.SetBodyPosition(inst.body, inst.position);
            return true;
        }
    }
    return false;
}

void GameSession::Impl::HurtCollidingActorsInternal(const std::string &sourceRef, float damageRate,
                                                    bool standingOnly)
{
    if (world == nullptr || !std::isfinite(damageRate) || damageRate == 0.0f)
        return;
    const std::string lower = LowerAscii(sourceRef);
    const bool playerSource = sourceRef.empty() || lower == "player";
    Vec3 center{};
    bool haveCenter = false;
    if (playerSource) {
        if (owner != nullptr) {
            center = owner->PlayerPosition();
            center.y += 0.9f;
            haveCenter = true;
        }
    } else {
        for (const GameInstance &inst : world->cell.instances) {
            if (LowerAscii(inst.refEditorId) == lower) {
                center = Add(inst.position, {0.0f, 0.9f, 0.0f});
                haveCenter = true;
                break;
            }
        }
        if (!haveCenter) {
            for (const NpcEntry &npc : npcs) {
                if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower) {
                    center = NpcPosition(npc);
                    center.y += 0.9f;
                    haveCenter = true;
                    break;
                }
            }
        }
    }
    if (!haveCenter)
        return;
    const float amount = damageRate * std::clamp(lastUpdateDelta, 0.0f, 0.25f);
    if (amount == 0.0f)
        return;
    auto colliding = [&](const Vec3 &pos) {
        const Vec3 d = Sub(pos, center);
        if (standingOnly)
            return d.x * d.x + d.z * d.z <= 0.81f && d.y >= -0.2f && d.y <= 2.4f;
        return d.x * d.x + d.z * d.z <= 1.21f && std::fabs(d.y) <= 1.6f;
    };
    if (owner != nullptr && !playerSource) {
        Vec3 pp = owner->PlayerPosition();
        pp.y += 0.9f;
        if (colliding(pp)) {
            if (amount > 0.0f) {
                ApplyPlayerDamage(amount);
            } else {
                stats.health = std::min(stats.maxHealth, stats.health - amount);
            }
        }
    }
    for (NpcEntry &npc : npcs) {
        if (!npc.alive || npc.disabled)
            continue;
        if (!playerSource && (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower))
            continue;
        Vec3 np = NpcPosition(npc);
        np.y += 0.9f;
        if (!colliding(np))
            continue;
        if (amount > 0.0f) {
            const size_t index = static_cast<size_t>(&npc - npcs.data());
            DamageNpc(index, amount);
        } else {
            npc.health = std::min(npc.maxHealth, npc.health - amount);
            SyncNpcSnapshots();
        }
    }
}

bool GameSession::Impl::ExecuteScriptCommand(const std::string &selfRef, const std::string &target,
                                             const std::string &command, const std::vector<std::string> &args)
{
    auto argStr = [&](size_t i) { return i < args.size() ? args[i] : std::string(); };
    auto argInt = [&](size_t i, int fallback) { return i < args.size() ? ToIntValue(args[i], fallback) : fallback; };
    auto argFloat = [&](size_t i, double fallback) {
        if (i >= args.size())
            return fallback;
        char *end = nullptr;
        const double value = std::strtod(args[i].c_str(), &end);
        return end != args[i].c_str() && std::isfinite(value) ? value : fallback;
    };
    const bool explicitPlayer = LowerAscii(target) == "player";
    std::string targetRef;
    if (!target.empty() && !explicitPlayer)
        targetRef = target;
    else if (target.empty() && !selfRef.empty())
        targetRef = selfRef;
    const bool playerTarget = targetRef.empty();
    auto findNpcIndex = [&](const std::string &ref) -> size_t {
        if (ref.empty())
            return npcs.size();
        if (const auto exact = npcByRef.find(ref); exact != npcByRef.end() && exact->second < npcs.size())
            return exact->second;
        const std::string lower = LowerAscii(ref);
        for (size_t i = 0; i < npcs.size(); ++i) {
            if (LowerAscii(npcs[i].refEditorId) == lower || LowerAscii(npcs[i].baseEditorId) == lower ||
                LowerAscii(npcs[i].name) == lower)
                return i;
        }
        return npcs.size();
    };
    auto findInstanceIndex = [&](const std::string &ref) -> size_t {
        if (world == nullptr || ref.empty())
            return static_cast<size_t>(-1);
        const std::string lower = LowerAscii(ref);
        for (size_t i = 0; i < world->cell.instances.size(); ++i) {
            const GameInstance &inst = world->cell.instances[i];
            if (inst.refEditorId == ref || LowerAscii(inst.refEditorId) == lower ||
                LowerAscii(inst.baseEditorId) == lower)
                return i;
            const EsmObject *base = world->esm.FindObjectByEditorId(inst.baseEditorId);
            if (base != nullptr && !base->fullName.empty() && LowerAscii(base->fullName) == lower)
                return i;
        }
        return static_cast<size_t>(-1);
    };
    auto setNpcHealth = [&](NpcEntry &npc, float value) {
        const size_t index = static_cast<size_t>(&npc - npcs.data());
        const float previous = npc.health;
        const float clamped = std::clamp(value, 0.0f, npc.maxHealth);
        if (clamped < previous) {
            DamageNpc(index, previous - clamped);
        } else {
            npc.health = clamped;
            if (clamped > 0.0f)
                npc.alive = true;
            SyncNpcSnapshots();
        }
    };
    auto modifyNpcHealth = [&](NpcEntry &npc, float delta) {
        const size_t index = static_cast<size_t>(&npc - npcs.data());
        if (delta < 0.0f)
            DamageNpc(index, -delta);
        else {
            npc.health = std::min(npc.maxHealth, npc.health + delta);
            SyncNpcSnapshots();
        }
    };
    const size_t npcIndex = findNpcIndex(targetRef);
    NpcEntry *npc = npcIndex < npcs.size() ? &npcs[npcIndex] : nullptr;
    const size_t instIndex = findInstanceIndex(targetRef);

    auto regionMatchesActiveCell = [&](const std::string &region) {
        if (region.empty())
            return true;
        if (world == nullptr)
            return false;
        const EsmCell *cell = ActiveEsmCell();
        if (cell == nullptr)
            return false;
        const std::string wanted = LowerAscii(region);
        if (LowerAscii(cell->regionEditorId) == wanted)
            return true;
        const EsmObject *reg = world->esm.FindObjectByEditorId(cell->regionEditorId);
        return reg != nullptr &&
               (LowerAscii(reg->editorId) == wanted || LowerAscii(reg->fullName) == wanted);
    };
    if (command == "changeweather") {
        if (args.empty())
            return false;
        const std::string region = args.size() >= 2 ? argStr(0) : std::string();
        const int weatherIndex = args.size() >= 2 ? argInt(1, 0) : argInt(0, 0);
        const WeatherType requested = WeatherFromRegionIndex(std::clamp(weatherIndex, 0, 9));
        if (!region.empty())
            regionForcedWeather[LowerAscii(region)] = requested;
        if (regionMatchesActiveCell(region)) {
            weather = requested;
            previousWeather = requested;
            weatherTransition = 1.0f;
            weatherManual = true;
        }
        return true;
    }
    if (command == "modregion") {
        if (args.empty() || args.size() < 2)
            return false;
        std::array<int, 8> mods{};
        for (size_t i = 0; i < 8; ++i)
            mods[i] = i + 1 < args.size() ? std::max(0, argInt(i + 1, 0)) : 0;
        regionWeatherMods[LowerAscii(argStr(0))] = mods;
        return true;
    }
    if (command == "fadein" || command == "fadeout") {
        const float seconds = args.empty() ? 1.0f : std::max(0.0f, static_cast<float>(argFloat(0, 1.0)));
        fadeTarget = command == "fadein" ? 0.0f : 1.0f;
        fadeRate = seconds > 1.0e-4f ? 1.0f / seconds : 1000.0f;
        return true;
    }
    if (command == "pcexpelled") {
        const std::string faction = LowerAscii(argStr(0));
        if (faction.empty())
            return false;
        expelledFactions.insert(faction);
        if (!rpg.factionId.empty() && LowerAscii(rpg.factionId) == faction) {
            rpg.factionId.clear();
            rpg.factionRank = 0;
        }
        return true;
    }
    if (command == "pcclearexpelled") {
        const std::string faction = LowerAscii(argStr(0));
        if (!faction.empty())
            expelledFactions.erase(faction);
        else
            expelledFactions.clear();
        return true;
    }
    if (command == "pcjoinfaction") {
        if (argStr(0).empty())
            return false;
        expelledFactions.erase(LowerAscii(argStr(0)));
        if (owner != nullptr)
            owner->JoinFaction(argStr(0), nullptr);
        return true;
    }
    if (command == "setpccrimelevel") {
        bounty = std::clamp(argInt(0, 0), 0, 2000000);
        return true;
    }
    if (command == "payfine") {
        bounty = 0;
        if (owner != nullptr)
            owner->ShowMessage("Fine paid");
        return true;
    }
    if (command == "gotojail") {
        if (owner != nullptr)
            (void)owner->GoToJail(nullptr);
        return true;
    }
    if (command == "playgroup" || command == "loopgroup") {
        // handled below with animation wiring
    } else if (command == "playsound" || command == "playsound3d" || command == "playsound3dvp" ||
               command == "playsoundvp" || command == "playloopsound3d" || command == "playloopsound3dvp") {
        if (args.empty())
            return false;
        const bool loop = command.rfind("playloop", 0) == 0;
        pendingSound = args[0];
        RecordPlayedSound(args[0], loop ? 30.0f : 2.5f, loop);
        return true;
    }
    if (command == "streammusic") {
        if (args.empty())
            return false;
        pendingSound = args[0];
        RecordPlayedSound(args[0], 60.0f, true);
        return true;
    }
    if (command == "setmagicka" || command == "modmagicka" || command == "modcurrentmagicka") {
        const float value = static_cast<float>(argFloat(0, 0.0));
        if (playerTarget) {
            stats.magicka = std::clamp(command == "setmagicka" ? value : stats.magicka + value, 0.0f,
                                       std::max(0.0f, stats.maxMagicka));
            return true;
        }
        if (npc == nullptr)
            return false;
        npc->magicka = std::clamp(command == "setmagicka" ? value : npc->magicka + value, 0.0f,
                                  std::max(0.0f, npc->maxMagicka));
        SyncNpcSnapshots();
        return true;
    }
    if (command == "setfatigue" || command == "modfatigue" || command == "modcurrentfatigue") {
        const float value = static_cast<float>(argFloat(0, 0.0));
        if (playerTarget) {
            stats.stamina = std::clamp(command == "setfatigue" ? value : stats.stamina + value, 0.0f,
                                       std::max(0.0f, stats.maxStamina));
            return true;
        }
        if (npc == nullptr)
            return false;
        npc->fatigue = std::clamp(command == "setfatigue" ? value : npc->fatigue + value, 0.0f,
                                  std::max(0.0f, npc->maxFatigue));
        SyncNpcSnapshots();
        return true;
    }
    if (command.rfind("mod", 0) == 0 || command.rfind("set", 0) == 0) {
        const bool isSet = command.rfind("set", 0) == 0;
        const std::string base = command.substr(3);
        static const char *const kAttrNames[] = {"strength", "intelligence", "willpower", "agility",
                                                 "speed",    "endurance",    "personality", "luck"};
        for (int i = 0; i < kRpgAttributeCount; ++i) {
            if (base == kAttrNames[i]) {
                const float parsed = static_cast<float>(argInt(0, 0));
                if (isSet && targetRef.empty()) {
                    rpg.attributes[static_cast<size_t>(i)] = std::clamp(parsed, 0.0f, 100.0f);
                } else if (isSet && LowerAscii(targetRef) == "player") {
                    rpg.attributes[static_cast<size_t>(i)] = std::clamp(parsed, 0.0f, 100.0f);
                } else if (npc != nullptr) {
                    // NPC attribute commands adjust the autocalc-derived attribute used by AI.
                    float *field = i == 0 ? &npc->strength
                                   : i == 1 ? &npc->intelligence
                                   : i == 2 ? &npc->willpower
                                   : i == 3 ? &npc->agility
                                   : i == 4 ? &npc->speed
                                   : i == 5 ? &npc->endurance
                                   : i == 6 ? &npc->personality
                                            : &npc->luck;
                    *field = std::clamp(isSet ? parsed : *field + parsed, 0.0f, 100.0f);
                    SyncNpcSnapshots();
                } else {
                    rpg.attributes[static_cast<size_t>(i)] =
                        std::clamp(isSet ? parsed : rpg.attributes[static_cast<size_t>(i)] + parsed, 0.0f, 100.0f);
                }
                if (rpgRules && playerTarget)
                    SyncDerivedStats(false);
                return true;
            }
        }
        for (int i = 0; i < kRpgSkillCount; ++i) {
            std::string skillName = LowerAscii(RpgSystem::SkillName(i));
            skillName.erase(std::remove(skillName.begin(), skillName.end(), ' '), skillName.end());
            if (base == skillName) {
                const float value = isSet ? static_cast<float>(argInt(0, 0))
                                          : static_cast<float>(argInt(0, 0)) + 0.0f;
                if (npc != nullptr) {
                    float *field = i == RpgSkillMercantile ? &npc->mercantile
                                   : i == RpgSkillSpeechcraft ? &npc->speechcraft
                                   : i == RpgSkillSneak       ? &npc->sneak
                                                              : nullptr;
                    if (field != nullptr) {
                        *field = std::clamp(isSet ? value : *field + value, 0.0f, 100.0f);
                        SyncNpcSnapshots();
                    }
                    return true;
                }
                rpg.skills[static_cast<size_t>(i)] =
                    std::clamp(isSet ? value : rpg.skills[static_cast<size_t>(i)] + value, 0.0f, 100.0f);
                return true;
            }
        }
    }

    if (command == "setfight" || command == "modfight" || command == "setflee" || command == "sethello") {
        if (npc == nullptr)
            return false;
        if (command == "modfight")
            npc->fightAi = std::clamp(npc->fightAi + argInt(0, 0), 0, 100);
        else {
            const int value = std::clamp(argInt(0, 0), 0, 100);
            if (command == "setfight")
                npc->fightAi = value;
            else if (command == "setflee")
                npc->fleeAi = value;
            else
                npc->hello = value;
        }
        SyncNpcSnapshots();
        return true;
    }
    if (command == "setdisposition" || command == "moddisposition") {
        if (npc == nullptr)
            return false;
        const int before = DialogueDispositionFor(*npc);
        const int value = command == "setdisposition" ? argInt(0, before) : before + argInt(0, 0);
        ApplyDisposition(npc->refEditorId, value);
        return true;
    }
    if (command == "modreputation") {
        rpg.reputation = std::clamp(rpg.reputation + argInt(0, 0), 0, 255);
        return true;
    }
    if (command == "aitravel") {
        if (npc == nullptr || !npc->hasAgent || args.size() < 3)
            return false;
        const Vec3 targetPos = GameToEnginePoint({static_cast<float>(argFloat(0, 0.0)),
                                                  static_cast<float>(argFloat(1, 0.0)),
                                                  static_cast<float>(argFloat(2, 0.0))});
        npc->followRef.clear();
        npc->hasFollowTarget = false;
        npc->aiPackage = "Travel";
        npc->aiPackageDone = false;
        npc->activateRef.clear();
        npc->packageGoal = targetPos;
        npc->hasPackageGoal = true;
        npc->agent.SetTravelGoal(targetPos);
        SyncNpcSnapshots();
        return true;
    }
    if (command == "aiwander") {
        if (npc == nullptr || !npc->hasAgent)
            return false;
        const float distance = args.empty() ? 0.0f : static_cast<float>(std::fabs(argFloat(0, 0.0)));
        const float radius = std::clamp(distance * 0.01f, 0.5f, 30.0f);
        const Vec3 pos = npc->agent.Position();
        std::vector<Vec3> patrol;
        patrol.push_back(pos);
        for (int i = 0; i < 4; ++i) {
            const float angle = 0.7853982f + static_cast<float>(i) * 1.5707963f;
            Vec3 candidate{pos.x + std::cos(angle) * radius, pos.y, pos.z + std::sin(angle) * radius};
            Vec3 snapped;
            if (navMesh.IsBaked() && navMesh.FindNearestPoint(candidate, snapped, 0.75f)) {
                if (std::fabs(snapped.y - pos.y) <= 1.0f)
                    candidate = snapped;
            }
            patrol.push_back(candidate);
        }
        npc->followRef.clear();
        npc->hasFollowTarget = false;
        npc->aiPackage = "Wander";
        npc->aiPackageDone = false;
        npc->activateRef.clear();
        npc->hasPackageGoal = false;
        npc->agent.SetPatrolPoints(std::move(patrol));
        SyncNpcSnapshots();
        return true;
    }
    if (command == "aifollow" || command == "aiescort") {
        if (npc == nullptr || !npc->hasAgent || args.empty() || argStr(0).empty())
            return false;
        npc->followRef = argStr(0);
        npc->hasFollowTarget = false;
        npc->aiPackage = command == "aifollow" ? "Follow" : "Escort";
        npc->aiPackageDone = false;
        npc->activateRef.clear();
        npc->hasPackageGoal = false;
        SyncNpcSnapshots();
        return true;
    }
    if (command == "aiactivate") {
        if (npc == nullptr || !npc->hasAgent || args.empty() || argStr(0).empty())
            return false;
        npc->followRef.clear();
        npc->hasFollowTarget = false;
        npc->aiPackage = "Activate";
        npc->activateRef = argStr(0);
        npc->aiPackageDone = false;
        npc->hasPackageGoal = false;
        double gx = 0.0, gy = 0.0, gz = 0.0;
        if (ScriptTargetPosition(npc->activateRef, true, gx, gy, gz)) {
            const Vec3 targetPos = GameToEnginePoint({static_cast<float>(gx), static_cast<float>(gy),
                                                      static_cast<float>(gz)});
            npc->packageGoal = targetPos;
            npc->hasPackageGoal = true;
            npc->agent.SetTravelGoal(targetPos);
        }
        SyncNpcSnapshots();
        return true;
    }
    if (command == "pcraiserank") {
        rpg.factionRank = std::clamp(rpg.factionRank + 1, 0, 9);
        return true;
    }
    if (command == "raiserank") {
        if (npc != nullptr) {
            const std::string key = LowerAscii(!npc->refEditorId.empty() ? npc->refEditorId : npc->baseEditorId);
            npcFactionRanks[key] = std::clamp(npcFactionRanks[key] + 1, 0, 9);
        } else {
            rpg.factionRank = std::clamp(rpg.factionRank + 1, 0, 9);
        }
        return true;
    }
    if (command == "modpcfacrep") {
        if (args.empty())
            return false;
        const int delta = argInt(0, 0);
        const std::string faction = !argStr(1).empty() ? LowerAscii(argStr(1)) : LowerAscii(rpg.factionId);
        if (!faction.empty())
            factionReputation[faction] += delta;
        if (argStr(1).empty() || faction == LowerAscii(rpg.factionId))
            rpg.reputation = std::clamp(rpg.reputation + delta, 0, 255);
        return true;
    }
    if (command == "modfactionreaction") {
        if (args.size() < 3)
            return false;
        factionReactions[{LowerAscii(argStr(0)), LowerAscii(argStr(1))}] += argInt(2, 0);
        return true;
    }
    if (command == "resurrect") {
        if (npc == nullptr)
            return false;
        npc->alive = true;
        npc->health = npc->maxHealth;
        npc->magicka = npc->maxMagicka;
        npc->fatigue = npc->maxFatigue;
        npc->hostile = false;
        defeatedNpcs.erase(LowerAscii(npc->refEditorId));
        SyncNpcSnapshots();
        return true;
    }
    if (command == "wakeuppc") {
        stats.dead = false;
        return true;
    }
    if (command == "modrestoration" || command.rfind("mod", 0) == 0) {
        static const char *const kAttrNames[] = {"strength", "intelligence", "willpower", "agility",
                                                 "speed",      "endurance",    "personality", "luck"};
        for (int i = 0; i < kRpgAttributeCount; ++i) {
            if (command == std::string("mod") + kAttrNames[i]) {
                rpg.attributes[static_cast<size_t>(i)] =
                    std::clamp(rpg.attributes[static_cast<size_t>(i)] + static_cast<float>(argInt(0, 0)), 0.0f,
                               100.0f);
                if (rpgRules)
                    SyncDerivedStats(false);
                return true;
            }
        }
        for (int i = 0; i < kRpgSkillCount; ++i) {
            std::string skillName = LowerAscii(RpgSystem::SkillName(i));
            skillName.erase(std::remove(skillName.begin(), skillName.end(), ' '), skillName.end());
            if (command == "mod" + skillName) {
                rpg.skills[static_cast<size_t>(i)] =
                    std::clamp(rpg.skills[static_cast<size_t>(i)] + static_cast<float>(argInt(0, 0)), 0.0f, 100.0f);
                return true;
            }
        }
    }
    if (command == "sethealth") {
        if (playerTarget) {
            stats.health = std::clamp(static_cast<float>(argFloat(0, stats.health)), 0.0f, stats.maxHealth);
            stats.dead = stats.health <= 0.0f;
            return true;
        }
        if (npc == nullptr)
            return false;
        setNpcHealth(*npc, static_cast<float>(argFloat(0, npc->health)));
        return true;
    }
    if (command == "modhealth" || command == "modcurrenthealth") {
        const float delta = static_cast<float>(argFloat(0, 0.0));
        if (playerTarget) {
            if (owner != nullptr)
                owner->ModifyHealth(delta);
            return true;
        }
        if (npc == nullptr)
            return false;
        modifyNpcHealth(*npc, delta);
        return true;
    }
    if (command == "stopcombat" || command == "startcombat") {
        if (npc == nullptr)
            return false;
        npc->hostile = command == "startcombat";
        if (!npc->hostile)
            npc->assaultReported = false;
        return true;
    }
    if (command == "forcegreeting") {
        if (npc == nullptr || dialogue.active)
            return npc != nullptr;
        NpcEntry &targetNpc = *npc;
        dialogue = DialogueState{};
        dialogue.active = true;
        dialogue.npcRefEditorId = targetNpc.refEditorId;
        dialogue.npcName = targetNpc.name;
        const EsmObject *npcBase = world->esm.FindObjectByEditorId(targetNpc.baseEditorId);
        if (npcBase != nullptr && !npcBase->scriptEditorId.empty())
            EnsureObjectScript(targetNpc.refEditorId, npcBase->scriptEditorId);
        dialogueServices = npcBase != nullptr ? npcBase->aiData.services : 0;
        dialogueTravelNames.clear();
        dialogueTravelDests.clear();
        if (npcBase != nullptr) {
            for (size_t i = 0; i < npcBase->transport.size(); ++i) {
                dialogueTravelDests.push_back(npcBase->transport[i]);
                dialogueTravelNames.push_back(
                    EconomySystem::TravelDestinationLabel(world->esm, npcBase->transport[i], i));
            }
        }
        EnsureMerchantState(targetNpc.refEditorId, npcBase);
        const DialogueActor actor = MakeDialogueActor(targetNpc);
        const DialogueWorldState ws = MakeDialogueWorldState(&targetNpc);
        std::string greetingTopic;
        std::string greetingScript;
        std::string greetingSound;
        const EsmDialogueInfo *matchedGreeting = nullptr;
        std::string greeting = dialogueSystem.FindGreeting(actor, ws, &greetingTopic, &greetingScript,
                                                           &greetingSound, &matchedGreeting);
        dialogue.text = greeting.empty() ? "Greeting" : greeting;
        dialogue.topic = greetingTopic.empty() ? "Greeting" : greetingTopic;
        dialogue.goodbye = false;
        QueueVoiceSound(greetingSound);
        targetNpc.talkedToPlayer = true;
        RunDialogueScript(greetingScript);
        if (matchedGreeting != nullptr && matchedGreeting->vmad.present && !matchedGreeting->vmad.fragments.empty())
            ExecuteDialogueFragment(*matchedGreeting);
        const DialogueWorldState after = MakeDialogueWorldState(&targetNpc);
        dialogue.topics = dialogueSystem.AvailableTopics(actor, after, dialogue.text, 64, &knownTopics);
        return true;
    }
    if (command == "say") {
        if (!args.empty()) {
            QueueVoiceSound(args[0]);
            float duration = 0.0f;
            const std::filesystem::path voicePath =
                world != nullptr && !world->manifest.dataDirPath.empty()
                    ? std::filesystem::u8path(world->manifest.dataDirPath) / std::filesystem::u8path(pendingSound)
                    : std::filesystem::path();
            if (!voicePath.empty()) {
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(voicePath, ec);
                if (!ec && bytes > 0)
                    duration = AudioFileSeconds(voicePath);
            }
            if (duration <= 0.0f && args.size() > 1) {
                const size_t words =
                    static_cast<size_t>(std::count(args[1].begin(), args[1].end(), ' ')) + 1;
                duration = std::clamp(0.32f * static_cast<float>(words) + 0.4f, 1.0f, 8.0f);
            }
            sayRemaining = duration;
        }
        if (args.size() > 1 && !args[1].empty()) {
            lastMessage = args[1];
            PushNotification(notifications, args[1]);
        }
        return true;
    }
    if (command == "activate") {
        if (targetRef.empty())
            return true;
        TriggerObjectEvent(targetRef, "onactivate");
        return true;
    }
    if (command == "playsound" || command == "playsound3d" || command == "playloopsound3d" ||
        command == "playloopsound3dvp") {
        if (args.empty())
            return false;
        pendingSound = args[0];
        return true;
    }
    if (command == "stopsound") {
        pendingSound.clear();
        return true;
    }
    if (command == "rotate" || command == "rotateworld" || command == "setangle") {
        const std::string ref = targetRef.empty() ? selfRef : targetRef;
        return SetScriptAngle(ref, argStr(0), argFloat(1, 0.0), command != "setangle");
    }
    if (command == "setpos" || command == "move" || command == "moveworld") {
        if (args.size() < 2)
            return false;
        const std::string ref = targetRef.empty() ? selfRef : targetRef;
        const double scalar = command == "setpos" ? argFloat(1, 0.0)
                                                  : argFloat(1, 0.0) * std::clamp(scriptSecondsPassed, 0.0, 0.25);
        return SetScriptPositionAxis(ref, argStr(0), scalar, command != "setpos");
    }
    if (command == "setatstart") {
        const std::string ref = targetRef.empty() ? selfRef : targetRef;
        if (ref.empty() || world == nullptr)
            return false;
        const EsmCell *cell = ActiveEsmCell();
        if (cell == nullptr)
            return false;
        const std::string lower = LowerAscii(ref);
        const EsmRef *matchedRef = nullptr;
        for (const EsmRef &esmRef : cell->refs) {
            if (LowerAscii(esmRef.editorId) == lower) {
                matchedRef = &esmRef;
                break;
            }
            if (matchedRef == nullptr && LowerAscii(esmRef.baseEditorId) == lower)
                matchedRef = &esmRef;
        }
        if (matchedRef != nullptr) {
            const Vec3 pos = GameToEnginePoint(matchedRef->position);
            scriptAngles.erase(ref);
            if (npc != nullptr) {
                if (npc->hasAgent)
                    npc->agent.SetPosition(pos);
                npc->staticPosition = pos;
                if (npc->instanceIndex < world->cell.instances.size()) {
                    GameInstance &inst = world->cell.instances[npc->instanceIndex];
                    inst.position = pos;
                    if (inst.body.IsValid())
                        world->physics.SetBodyPosition(inst.body, pos);
                }
                SyncNpcSnapshots();
                return true;
            }
            for (GameInstance &inst : world->cell.instances) {
                if (LowerAscii(inst.refEditorId) == lower || LowerAscii(inst.baseEditorId) == lower) {
                    inst.position = pos;
                    if (inst.body.IsValid())
                        world->physics.SetBodyPosition(inst.body, pos);
                    return true;
                }
            }
        }
        return false;
    }
    if (command == "lock") {
        const std::string ref = targetRef.empty() ? selfRef : targetRef;
        if (ref.empty())
            return false;
        lockedRefs.insert(ref);
        unlockedRefs.erase(ref);
        return true;
    }
    if (command == "unlock") {
        const std::string ref = targetRef.empty() ? selfRef : targetRef;
        if (ref.empty())
            return false;
        lockedRefs.erase(ref);
        unlockedRefs.insert(ref);
        return true;
    }
    if (command == "dontsaveobject")
        return true;
    if (command == "enablerest") {
        restEnabled = true;
        return true;
    }
    if (command == "showrestmenu") {
        restMenuRequested = true;
        return true;
    }
    if (command == "showmap") {
        const std::string prefix = LowerAscii(argStr(0));
        if (prefix.empty() || world == nullptr)
            return true;
        for (const EsmCell &cell : world->esm.cells) {
            if (cell.IsInterior())
                continue;
            const std::string &name = cell.fullName.empty() ? cell.editorId : cell.fullName;
            if (LowerAscii(name).rfind(prefix, 0) == 0)
                visitedLocations[{cell.gridX, cell.gridY}] = name;
        }
        return true;
    }
    if (command == "disableplayercontrols") {
        playerMovementEnabled = false;
        playerFightingEnabled = false;
        playerMagicEnabled = false;
        playerLookingEnabled = false;
        return true;
    }
    if (command == "enableplayercontrols") {
        playerMovementEnabled = true;
        playerFightingEnabled = true;
        playerMagicEnabled = true;
        playerLookingEnabled = true;
        return true;
    }
    if (command == "enableclassmenu") {
        chargenMenu = ChargenMenu::Class;
        return true;
    }
    if (command == "enablebirthmenu") {
        chargenMenu = ChargenMenu::Birthsign;
        return true;
    }
    if (command == "enableracemenu") {
        chargenMenu = ChargenMenu::Race;
        return true;
    }
    if (command == "enablestatreviewmenu") {
        chargenMenu = ChargenMenu::StatReview;
        return true;
    }
    if (command == "enablestatsmenu") {
        chargenMenu = ChargenMenu::Stats;
        return true;
    }
    if (command == "enablenamemenu") {
        chargenMenu = ChargenMenu::Name;
        return true;
    }
    if (command == "playbink") {
        if (args.empty())
            return false;
        lastMessage = args[0];
        return true;
    }
    if (command == "enableinventorymenu") {
        inventoryMenuEnabled = true;
        return true;
    }
    if (command == "enablemapmenu") {
        mapMenuEnabled = true;
        return true;
    }
    if (command == "enablemagicmenu") {
        magicMenuEnabled = true;
        return true;
    }
    if (command == "enableplayerviewswitch" || command == "disableplayerviewswitch") {
        playerViewSwitchEnabled = command == "enableplayerviewswitch";
        return true;
    }
    if (command == "enablevanitymode" || command == "disablevanitymode") {
        vanityModeEnabled = command == "enablevanitymode";
        return true;
    }
    if (command == "enableplayerjumping" || command == "disableplayerjumping") {
        playerJumpingEnabled = command == "enableplayerjumping";
        return true;
    }
    if (command == "enableteleporting" || command == "disableteleporting") {
        teleportingEnabled = command == "enableteleporting";
        return true;
    }
    if (command == "enableplayermovement" || command == "disableplayermovement") {
        playerMovementEnabled = command == "enableplayermovement";
        return true;
    }
    if (command == "enableplayerlooking" || command == "disableplayerlooking") {
        playerLookingEnabled = command == "enableplayerlooking";
        return true;
    }
    if (command == "enableplayerfighting" || command == "disableplayerfighting") {
        playerFightingEnabled = command == "enableplayerfighting";
        return true;
    }
    if (command == "enableplayermagic" || command == "disableplayermagic") {
        playerMagicEnabled = command == "enableplayermagic";
        return true;
    }
    if (command == "cast") {
        if (args.empty())
            return false;
        const std::string &spellId = args[0];
        if (playerTarget && owner != nullptr) {
            const EsmObject *spell = world != nullptr ? world->esm.FindObjectByEditorId(spellId) : nullptr;
            if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present)
                return false;
            const bool known = std::any_of(learnedSpells.begin(), learnedSpells.end(), [&](const std::string &id) {
                return LowerAscii(id) == LowerAscii(spell->editorId);
            });
            if (!known)
                learnedSpells.push_back(spell->editorId);
            RefreshSpellbook();
            return owner->SelectSpell(spell->editorId);
        }
        return false;
    }
    if (command == "addsoulgem" || command == "removesoulgem") {
        if (!playerTarget || args.empty() || args.size() < (command == "addsoulgem" ? 2u : 1u))
            return false;
        if (command == "addsoulgem") {
            std::string gemId = args[0];
            std::string creatureId = args[1];
            if (!IsSoulGemItemId(gemId) && IsSoulGemItemId(creatureId)) {
                gemId = args[1];
                creatureId = args[0];
            }
            const EsmObject *creature = world != nullptr ? world->esm.FindObjectByEditorId(creatureId) : nullptr;
            if (creature == nullptr || creature->type != "CREA" || !creature->creature.present)
                return false;
            if (!IsSoulGemItemId(gemId))
                return false;
            if (owner == nullptr || !owner->AddItem(gemId, 1, "MISC"))
                return false;
            if (!owner->FillSoulGemWithSoul(gemId, std::max(1, creature->creature.soul), nullptr,
                                            creature->editorId)) {
                owner->RemoveItem(gemId, 1);
                return false;
            }
            return true;
        }
        const std::string wanted = LowerAscii(args[0]);
        for (auto it = soulGemCharges.begin(); it != soulGemCharges.end(); ++it) {
            for (auto gem = it->second.begin(); gem != it->second.end(); ++gem) {
                if (gem->creatureId == wanted) {
                    std::string canonicalGemId;
                    for (const auto &category : inventory) {
                        for (const auto &entry : category.second) {
                            if (entry.second > 0 && LowerAscii(entry.first) == it->first) {
                                canonicalGemId = entry.first;
                                break;
                            }
                        }
                        if (!canonicalGemId.empty())
                            break;
                    }
                    if (canonicalGemId.empty())
                        return false;
                    it->second.erase(gem);
                    if (it->second.empty())
                        soulGemCharges.erase(it);
                    owner->RemoveItem(canonicalGemId, 1);
                    return true;
                }
            }
        }
        return false;
    }
    if (command == "playgroup" || command == "loopgroup") {
        if (args.empty())
            return false;
        std::string group = LowerAscii(args[0]);
        std::string mapped;
        if (group.find("walk") != std::string::npos || group.find("run") != std::string::npos)
            mapped = "walk";
        else if (group.find("attack") != std::string::npos || group.find("slash") != std::string::npos ||
                 group.find("hit") != std::string::npos || group.find("strike") != std::string::npos ||
                 group.find("cast") != std::string::npos || group.find("throw") != std::string::npos ||
                 group.find("shoot") != std::string::npos)
            mapped = "attack";
        else
            mapped = "idle";
        CharacterInstance *ci = nullptr;
        if (npc != nullptr && npc->characterIndex < world->characterInstances.size())
            ci = &world->characterInstances[npc->characterIndex];
        else if (instIndex < world->cell.instances.size()) {
            const GameInstance &inst = world->cell.instances[instIndex];
            if (inst.assembledCharacter && inst.characterIndex >= 0 &&
                static_cast<size_t>(inst.characterIndex) < world->characterInstances.size())
                ci = &world->characterInstances[static_cast<size_t>(inst.characterIndex)];
        }
        if (ci == nullptr)
            return false;
        ci->scriptedAnimation = mapped;
        ci->scriptedLoop = command == "loopgroup";
        ci->scriptedAnimationTimer = ci->scriptedLoop ? 1.0e9f : 1.2f;
        return true;
    }
    if (command == "placeatpc") {
        if (args.size() < 4 || world == nullptr)
            return false;
        const EsmObject *base = world->esm.FindObjectByEditorId(args[0]);
        if (base == nullptr)
            return false;
        const bool actorBase = base->type == "NPC_" || base->type == "CREA";
        if (!actorBase && base->modelPath.empty())
            return false;
        const int count = std::clamp(ToIntValue(args[1], 1), 1, 20);
        const float distance = std::max(0.0f, static_cast<float>(argFloat(2, 128.0) * 0.01));
        const int direction = std::clamp(ToIntValue(args[3], 0), 0, 3);
        const Vec3 playerPos = owner != nullptr ? owner->PlayerPosition() : Vec3{};
        Vec3 forward = Normalize(ForwardFromYawPitch(owner != nullptr ? owner->PlayerYaw() : 0.0f, 0.0f));
        Vec3 right{-forward.z, 0.0f, forward.x};
        Vec3 dir = forward;
        if (direction == 1)
            dir = right;
        else if (direction == 2)
            dir = Scale(forward, -1.0f);
        else if (direction == 3)
            dir = Scale(right, -1.0f);
        bool spawnedAny = false;
        for (int i = 0; i < count; ++i) {
            if (actorBase) {
                const Vec3 actorPos =
                    Add(Add(playerPos, Scale(dir, distance)),
                        {0.45f * static_cast<float>(i % 4) - 0.5f, 0.0f, 0.35f * static_cast<float>(i / 4)});
                if (SpawnDynamicActor(*base, actorPos, base->type == "CREA", false, 0.0f))
                    spawnedAny = true;
                continue;
            }
            const Vec3 pos = Add(Add(playerPos, Scale(dir, distance)), {0.22f * static_cast<float>(i % 4), 0.25f + 0.1f * static_cast<float>(i / 4), 0.0f});
            const long long spawned = SpawnDroppedPickup(*world, *base, pos, Quat{});
            if (spawned < 0)
                continue;
            spawnedAny = true;
            DroppedPickup entry;
            entry.itemId = base->editorId;
            entry.position = pos;
            entry.exterior = world->cell.exterior;
            entry.gridX = world->cell.gridX;
            entry.gridY = world->cell.gridY;
            entry.cellEditorId = cellEditorId;
            if (static_cast<size_t>(spawned) < world->cell.instances.size())
                entry.refEditorId = world->cell.instances[static_cast<size_t>(spawned)].refEditorId;
            droppedPickups.push_back(std::move(entry));
        }
        if (spawnedAny)
            ++worldRevision;
        return spawnedAny;
    }
    if (command == "placeatme" || command == "placeitem" || command == "placeitemcell") {
        if (world == nullptr)
            return false;
        auto spawnPickup = [&](const EsmObject &base, const Vec3 &pos, const Quat &rot, bool recordDrop) -> bool {
            const long long spawned = SpawnDroppedPickup(*world, base, pos, rot);
            if (spawned < 0)
                return false;
            if (recordDrop) {
                DroppedPickup entry;
                entry.itemId = base.editorId;
                entry.position = pos;
                entry.exterior = world->cell.exterior;
                entry.gridX = world->cell.gridX;
                entry.gridY = world->cell.gridY;
                entry.cellEditorId = cellEditorId;
                if (static_cast<size_t>(spawned) < world->cell.instances.size())
                    entry.refEditorId = world->cell.instances[static_cast<size_t>(spawned)].refEditorId;
                droppedPickups.push_back(std::move(entry));
            }
            return true;
        };
        if (command == "placeitem" || command == "placeitemcell") {
            if (args.size() < (command == "placeitem" ? 5u : 6u))
                return false;
            const EsmObject *base = world->esm.FindObjectByEditorId(args[0]);
            if (base == nullptr || (base->modelPath.empty() && base->type != "NPC_" && base->type != "CREA"))
                return false;
            const size_t coordBase = command == "placeitem" ? 1u : 2u;
            const float gx = static_cast<float>(argFloat(coordBase, 0.0));
            const float gy = static_cast<float>(argFloat(coordBase + 1, 0.0));
            const float gz = static_cast<float>(argFloat(coordBase + 2, 0.0));
            const float zRot = static_cast<float>(argFloat(coordBase + 3, 0.0));
            const Vec3 pos = GameToEnginePoint({gx, gy, gz});
            const Quat rot = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, zRot * 0.0174532925f);
            const EsmCell *targetCell = nullptr;
            if (command == "placeitemcell") {
                const std::string wanted = LowerAscii(args[1]);
                for (const EsmCell &cell : world->esm.cells) {
                    if (cell.IsInterior() &&
                        (LowerAscii(cell.editorId) == wanted || LowerAscii(cell.fullName) == wanted)) {
                        targetCell = &cell;
                        break;
                    }
                }
                if (targetCell == nullptr)
                    return false;
            }
            const bool currentCell =
                targetCell == nullptr ||
                (!world->cell.exterior && LowerAscii(cellEditorId) == LowerAscii(targetCell->editorId));
            if (!currentCell) {
                if (base->type == "NPC_" || base->type == "CREA")
                    return false;
                DroppedPickup entry;
                entry.itemId = base->editorId;
                entry.position = pos;
                entry.exterior = false;
                entry.gridX = targetCell->gridX;
                entry.gridY = targetCell->gridY;
                entry.cellEditorId = targetCell->editorId;
                droppedPickups.push_back(std::move(entry));
                return true;
            }
            if (base->type == "NPC_" || base->type == "CREA") {
                if (SpawnDynamicActor(*base, pos, base->type == "CREA", false, 0.0f))
                    return true;
                return false;
            }
            if (!spawnPickup(*base, pos, rot, true))
                return false;
            ++worldRevision;
            return true;
        }
        // PlaceAtMe: item_id count distance direction, relative to the calling ref (or player).
        if (args.size() < 4)
            return false;
        const EsmObject *base = world->esm.FindObjectByEditorId(args[0]);
        if (base == nullptr)
            return false;
        const bool actorBase = base->type == "NPC_" || base->type == "CREA";
        if (!actorBase && base->modelPath.empty())
            return false;
        const int count = std::clamp(ToIntValue(args[1], 1), 0, 20);
        const float distance = std::max(0.0f, static_cast<float>(argFloat(2, 128.0) * 0.01));
        const int direction = std::clamp(ToIntValue(args[3], 0), 0, 3);
        Vec3 anchorPos{};
        float anchorYaw = owner != nullptr ? owner->PlayerYaw() : 0.0f;
        if (!playerTarget) {
            if (npc != nullptr) {
                anchorPos = NpcPosition(*npc);
                if (npc->instanceIndex < world->cell.instances.size()) {
                    const Quat &q = world->cell.instances[npc->instanceIndex].rotation;
                    anchorYaw = 2.0f * std::atan2(q.y, q.w);
                }
            } else if (instIndex < world->cell.instances.size()) {
                const GameInstance &anchor = world->cell.instances[instIndex];
                anchorPos = anchor.position;
                anchorYaw = 2.0f * std::atan2(anchor.rotation.y, anchor.rotation.w);
            } else {
                return false;
            }
        } else {
            anchorPos = owner != nullptr ? owner->PlayerPosition() : Vec3{};
        }
        const Vec3 forward{std::sin(anchorYaw), 0.0f, -std::cos(anchorYaw)};
        const Vec3 right{-forward.z, 0.0f, forward.x};
        Vec3 dir = forward;
        if (direction == 1)
            dir = right;
        else if (direction == 2)
            dir = Scale(forward, -1.0f);
        else if (direction == 3)
            dir = Scale(right, -1.0f);
        bool spawnedAny = false;
        for (int i = 0; i < count; ++i) {
            const Vec3 offset{0.22f * static_cast<float>(i % 4), 0.05f * static_cast<float>(i / 4),
                              0.22f * static_cast<float>(i / 4)};
            const Vec3 pos = Add(Add(anchorPos, Scale(dir, distance)), offset);
            if (actorBase) {
                if (SpawnDynamicActor(*base, pos, base->type == "CREA", false, 0.0f))
                    spawnedAny = true;
            } else if (spawnPickup(*base, pos, Quat{}, true)) {
                spawnedAny = true;
            }
        }
        if (spawnedAny)
            ++worldRevision;
        return spawnedAny || count == 0;
    }
    if (command == "setwaterlevel" || command == "modwaterlevel") {
        if (world == nullptr || args.empty())
            return false;
        const float amount = static_cast<float>(argFloat(0, 0.0)) * kNifGameUnitToMeters;
        world->waterLevel = command == "setwaterlevel" ? std::clamp(amount, -50.0f, 200.0f)
                                                       : std::clamp(world->waterLevel + amount, -50.0f, 200.0f);
        return true;
    }
    if (command == "setscale") {
        const float scale = std::clamp(static_cast<float>(argFloat(0, 1.0)), 0.1f, 5.0f);
        const std::string ref = !targetRef.empty() ? targetRef : selfRef;
        bool changed = false;
        if (playerTarget || LowerAscii(ref) == "player") {
            const bool scaled = world == nullptr || world->physics.SetCharacterScale(world->player, scale);
            if (scaled) {
                playerScale = scale;
                changed = true;
            }
        } else if (world != nullptr && !ref.empty()) {
            const std::string lower = LowerAscii(ref);
            for (size_t index = 0; index < world->cell.instances.size(); ++index) {
                GameInstance &inst = world->cell.instances[index];
                if (LowerAscii(inst.refEditorId) != lower)
                    continue;
                inst.scale = scale;
                if (inst.assembledCharacter && inst.characterIndex >= 0 &&
                    static_cast<size_t>(inst.characterIndex) < world->characterInstances.size())
                    world->characterInstances[static_cast<size_t>(inst.characterIndex)].scale = scale;
                if (inst.body.IsValid())
                    RebuildScaledInstanceBody(inst, index);
                changed = true;
            }
        }
        if (changed && world != nullptr) {
            if (navMesh.IsBaked())
                (void)BuildNavMesh(nullptr);
            ++worldRevision;
        }
        return true;
    }
    if (command == "enablelevitation" || command == "disablelevitation") {
        levitationEnabled = command == "enablelevitation";
        if (!levitationEnabled) {
            rpg.activeEffects.erase(std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                                                   [](const RpgActiveEffect &fx) {
                                                       return fx.effectIndex == RpgEffect::Levitate;
                                                   }),
                                    rpg.activeEffects.end());
        }
        return true;
    }
    if (command == "exprstmt")
        return true;
    if (command == "setalarm") {
        if (npc != nullptr) {
            npc->alarm = std::clamp(argInt(0, 0), 0, 100);
            SyncNpcSnapshots();
            return true;
        }
        return playerTarget;
    }
    if (command == "forcerun" || command == "clearforcerun") {
        const bool forced = command == "forcerun";
        if (npc != nullptr) {
            npc->forcedRun = forced;
            if (npc->hasAgent)
                npc->agent.SetForcedRun(forced);
            SyncNpcSnapshots();
        } else if (playerTarget) {
            playerForceRun = forced;
        }
        return true;
    }
    if (command == "hurtcollidingactor" || command == "hurtstandingactor") {
        const std::string source = targetRef.empty() ? std::string("player") : targetRef;
        HurtCollidingActorsInternal(source, static_cast<float>(argFloat(0, 0.0)), command == "hurtstandingactor");
        return true;
    }
    if (command == "fall") {
        if (playerTarget && owner != nullptr) {
            Vec3 p = owner->PlayerPosition();
            p.y -= 0.05f;
            owner->SetPlayerPosition(p);
        }
        return true;
    }
    if (command == "setwerewolfacrobatics") {
        if (playerTarget || npc == nullptr)
            ApplyWerewolfAcrobaticsInternal();
        return true;
    }
    if (command == "modresistmagicka" || command == "modresistfire" || command == "modresistfrost" ||
        command == "modresistpoison" || command == "modresistparalysis") {
        const int effect = command == "modresistmagicka" ? RpgEffect::ResistMagicka
                           : command == "modresistfire" ? RpgEffect::ResistFire
                           : command == "modresistfrost" ? RpgEffect::ResistFrost
                           : command == "modresistpoison" ? RpgEffect::ResistPoison
                                                          : RpgEffect::ResistParalysis;
        const float delta = static_cast<float>(argFloat(0, 0.0));
        if (playerTarget) {
            if (effect >= 0 && effect < static_cast<int>(rpg.baseEffectMagnitude.size()))
                rpg.baseEffectMagnitude[static_cast<size_t>(effect)] += delta;
        } else if (npc != nullptr) {
            if (effect == RpgEffect::ResistMagicka)
                npc->resist.magicka += delta;
            else if (effect == RpgEffect::ResistFire)
                npc->resist.fire += delta;
            else if (effect == RpgEffect::ResistFrost)
                npc->resist.frost += delta;
            else if (effect == RpgEffect::ResistPoison)
                npc->resist.poison += delta;
            else if (effect == RpgEffect::ResistParalysis)
                npc->resist.paralysis += delta;
        }
        return true;
    }
    if (command == "becomewerewolf") {
        if (playerTarget)
            SetWerewolfInternal(true);
        return true;
    }
    if (command == "undowerewolf") {
        if (playerTarget)
            SetWerewolfInternal(false);
        return true;
    }
    if (command == "turnmoonred") {
        moonRed = true;
        return true;
    }
    if (command == "turnmoonwhite") {
        moonRed = false;
        return true;
    }
    if (command == "startscene") {
        const std::string id = argStr(0);
        if (id.empty() || world == nullptr)
            return false;
        const EsmScene *found = world->esm.FindScene(id);
        EsmScene lazyLoaded;
        if (found == nullptr) {
            char *end = nullptr;
            const unsigned long fid = std::strtoul(id.c_str(), &end, 16);
            if (end != id.c_str() && *end == '\0' && fid != 0) {
                const uint32_t formId = static_cast<uint32_t>(fid);
                found = world->esm.FindSceneByFormId(formId);
                if (found == nullptr && EsmReader::LoadScene(world->esm, formId, lazyLoaded, nullptr))
                    found = &lazyLoaded;
            }
        }
        if (found == nullptr)
            return false;
        if (found->questFormId != 0) {
            if (const EsmObject *qObj = world->esm.FindObject(found->questFormId);
                qObj != nullptr && qObj->type == "QUST") {
                SeedQuestAliases(*qObj);
            }
        }
        if (!found->conditions.empty()) {
            const SkyrimConditionContext ctx = MakeSkyrimConditionContext(nullptr);
            if (!SkyrimConditionsPass(found->conditions, ctx))
                return false;
        }
        // Replace existing slot if restarting the same scene; otherwise allow concurrent scenes.
        ActiveSceneState *slot = nullptr;
        for (ActiveSceneState &existing : activeScenes) {
            if ((found->formId != 0 && existing.scene.formId == found->formId) ||
                (!found->editorId.empty() && LowerAscii(existing.scene.editorId) == LowerAscii(found->editorId))) {
                slot = &existing;
                break;
            }
        }
        if (slot == nullptr) {
            activeScenes.emplace_back();
            slot = &activeScenes.back();
        }
        *slot = ActiveSceneState{};
        slot->active = true;
        slot->scene = *found;
        slot->actionStates.resize(found->actions.size());
        for (size_t i = 0; i < found->actions.size(); ++i)
            slot->actionStates[i].actionIndex = i;
        const std::string startMsg = "[SCEN:" + found->editorId + "] Scene started";
        slot->log.push_back(startMsg);
        sceneHistoryLog.push_back(startMsg);
        if (found->vmad.present) {
            std::string qKey;
            if (found->questFormId != 0) {
                if (const EsmObject *qObj = world->esm.FindObject(found->questFormId))
                    qKey = LowerAscii(qObj->editorId);
            }
            (void)ExecuteVmadChain(found->vmad, qKey, "SCEN:" + found->editorId);
        }
        return true;
    }
    if (command == "stopscene") {
        const std::string id = argStr(0);
        const std::string lowerId = LowerAscii(id);
        char *end = nullptr;
        const unsigned long fid = !id.empty() ? std::strtoul(id.c_str(), &end, 16) : 0ul;
        const uint32_t matchFid = (end != id.c_str() && *end == '\0') ? static_cast<uint32_t>(fid) : 0u;
        bool stoppedAny = false;
        for (ActiveSceneState &sc : activeScenes) {
            if (!sc.active)
                continue;
            if (!id.empty() && LowerAscii(sc.scene.editorId) != lowerId &&
                (matchFid == 0 || sc.scene.formId != matchFid)) {
                continue;
            }
            const std::string stopMsg = "[SCEN:" + sc.scene.editorId + "] Scene stopped";
            sc.log.push_back(stopMsg);
            sceneHistoryLog.push_back(stopMsg);
            sc.active = false;
            stoppedAny = true;
        }
        return stoppedAny;
    }
    if (command == "face") {
        if (npc != nullptr && world != nullptr && npc->instanceIndex < world->cell.instances.size()) {
            const float fx = static_cast<float>(argFloat(0, 0.0));
            const float fy = static_cast<float>(argFloat(1, 0.0));
            const float faceYaw = std::atan2(fx, fy);
            world->cell.instances[npc->instanceIndex].rotation =
                Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, faceYaw - 1.5707963f);
        }
        return true;
    }
    if (command == "setdelete") {
        const std::string ref = !targetRef.empty() ? targetRef : selfRef;
        if (ref.empty())
            return false;
        const bool del = argInt(0, 1) != 0;
        SetRefEnabledInternal(ref, !del);
        if (del && world != nullptr) {
            for (GameInstance &inst : world->cell.instances) {
                if (LowerAscii(inst.refEditorId) == LowerAscii(ref))
                    inst.collected = true;
            }
            ++worldRevision;
        }
        return true;
    }
    if (command == "explodespell") {
        if (args.empty() || world == nullptr)
            return false;
        const EsmObject *spell = world->esm.FindObjectByEditorId(args[0]);
        if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present)
            return false;
        VfxEvent burst;
        burst.kind = VfxEvent::Kind::SpellBurst;
        burst.r = 1.0f;
        burst.g = 0.55f;
        burst.b = 0.2f;
        burst.radius = 1.1f;
        burst.position = npc != nullptr && !playerTarget ? NpcPosition(*npc)
                                                          : (owner != nullptr ? owner->PlayerPosition() : Vec3{});
        pendingVfx.push_back(burst);
        if (owner != nullptr && Length(Sub(burst.position, owner->PlayerPosition())) < 6.0f) {
            float damage = 0.0f;
            for (const EsmSpellEffect &fx : spell->spell.effects) {
                if (fx.effectIndex == RpgEffect::FireDamage || fx.effectIndex == RpgEffect::FrostDamage ||
                    fx.effectIndex == RpgEffect::ShockDamage || fx.effectIndex == RpgEffect::DamageHealth)
                    damage += RpgSystem::EffectMagnitude(fx) * static_cast<float>(std::max(1, fx.duration));
            }
            if (damage > 0.0f)
                ApplyPlayerDamage(damage);
        }
        return true;
    }
    if (command == "forcesneak" || command == "clearforcesneak") {
        if (playerTarget)
            sneaking = command == "forcesneak";
        return true;
    }
    if (command == "drop") {
        if (playerTarget && owner != nullptr && !argStr(0).empty())
            return owner->DropItem(argStr(0), std::max(1, argInt(1, 1)), nullptr);
        return false;
    }
    if (command == "additem" || command == "removeitem") {
        if (playerTarget)
            return false; // handled by the interpreter's player-inventory path
        if (npc == nullptr || argStr(0).empty())
            return false;
        const int count = std::max(1, argInt(1, 1));
        if (command == "additem") {
            for (auto &entry : npc->initialInventory) {
                if (LowerAscii(entry.first) == LowerAscii(argStr(0))) {
                    entry.second += count;
                    return true;
                }
            }
            npc->initialInventory.emplace_back(argStr(0), count);
            return true;
        }
        for (auto &entry : npc->initialInventory) {
            if (LowerAscii(entry.first) == LowerAscii(argStr(0))) {
                if (entry.second < count)
                    return false;
                entry.second -= count;
                return true;
            }
        }
        return false;
    }
    if (command == "position" || command == "positioncell") {
        if (args.size() < 3)
            return false;
        const Vec3 gamePos{static_cast<float>(argFloat(0, 0.0)), static_cast<float>(argFloat(1, 0.0)),
                           static_cast<float>(argFloat(2, 0.0))};
        const Vec3 enginePos = GameToEnginePoint(gamePos);
        const bool hasRotation = args.size() >= 4;
        const float yawDegrees = hasRotation ? static_cast<float>(argFloat(3, 0.0)) : 0.0f;
        const float yawRadians = yawDegrees * 0.0174532925f;
        std::string targetCellName;
        if (command == "positioncell" && args.size() >= 5)
            targetCellName = argStr(4);
        if (!targetCellName.empty() && !CellNameMatches(targetCellName)) {
            const EsmCell *destCell = nullptr;
            const std::string wanted = LowerAscii(targetCellName);
            if (world != nullptr) {
                for (const EsmCell &cell : world->esm.cells) {
                    if (LowerAscii(cell.editorId) == wanted || LowerAscii(cell.fullName) == wanted) {
                        destCell = &cell;
                        break;
                    }
                }
            }
            if (destCell == nullptr)
                return false;
            const std::string canonicalCell = !destCell->editorId.empty() ? destCell->editorId : targetCellName;
            if (playerTarget) {
                // Deferred to ProcessPendingCellTravel at the end of Update so the running
                // interpreter never keeps pointers into a world that LoadCell replaces.
                pendingCellTravel.active = true;
                pendingCellTravel.cellName = canonicalCell;
                pendingCellTravel.position = enginePos;
                pendingCellTravel.yaw = yawRadians;
                return true;
            }
            if (npc != nullptr) {
                CaptureNpcRuntimeState();
                PersistentNpcState &state = PersistentNpc(npc->refEditorId);
                state.hasPendingCell = true;
                state.pendingCell = canonicalCell;
                state.position = enginePos;
                state.hasPosition = true;
                state.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yawRadians);
                state.hasRotation = true;
                state.movedAway = true;
                state.alive = npc->alive;
                state.health = npc->health;
                npc->movedAway = true;
                if (npc->instanceIndex < world->cell.instances.size()) {
                    GameInstance &inst = world->cell.instances[npc->instanceIndex];
                    inst.disabled = true;
                    if (inst.body.IsValid()) {
                        world->physics.RemoveBody(inst.body);
                        inst.body = BodyId{};
                    }
                }
                SyncNpcSnapshots();
                return true;
            }
            if (instIndex < world->cell.instances.size()) {
                GameInstance &inst = world->cell.instances[instIndex];
                inst.position = enginePos;
                if (hasRotation)
                    inst.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yawRadians);
                if (inst.body.IsValid())
                    world->physics.SetBodyPosition(inst.body, enginePos);
                return true;
            }
            return false;
        }
        if (playerTarget) {
            if (owner != nullptr) {
                owner->SetPlayerPosition(enginePos);
                if (hasRotation)
                    owner->SetPlayerAim(yawRadians, 0.0f);
            }
            return true;
        }
        if (npc != nullptr) {
            if (npc->hasAgent)
                npc->agent.SetPosition(enginePos);
            npc->staticPosition = enginePos;
            npc->config.startPosition = enginePos;
            npc->hasPackageGoal = false;
            if (world != nullptr && npc->instanceIndex < world->cell.instances.size()) {
                GameInstance &inst = world->cell.instances[npc->instanceIndex];
                inst.position = enginePos;
                if (hasRotation)
                    inst.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yawRadians);
                if (inst.body.IsValid())
                    world->physics.SetBodyPosition(inst.body, enginePos);
            }
            SyncNpcSnapshots();
            return true;
        }
        if (instIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[instIndex];
            inst.position = enginePos;
            if (hasRotation)
                inst.rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yawRadians);
            if (inst.body.IsValid())
                world->physics.SetBodyPosition(inst.body, enginePos);
            return true;
        }
        return false;
    }
    return false;
}

bool GameSession::Impl::StartScriptInternal(const std::string &scriptId, std::string *error)
{
    const EsmObject *script = FindScriptObject(scriptId);
    if (script == nullptr)
        return Fail(error, "unknown script '" + scriptId + "'");
    const std::string key = LowerAscii(script->editorId.empty() ? script->mwScript.id : script->editorId);
    if (activeScripts.insert(key).second) {
        scriptLocals.try_emplace(key);
        const double previousSeconds = scriptSecondsPassed;
        scriptSecondsPassed = 0.0;
        RunActiveScript(key);
        scriptSecondsPassed = previousSeconds;
    }
    return true;
}

bool GameSession::Impl::StopScriptInternal(const std::string &scriptId)
{
    return activeScripts.erase(LowerAscii(scriptId)) != 0;
}

bool GameSession::Impl::RunActiveScript(const std::string &scriptId)
{
    if (activeScripts.count(scriptId) == 0)
        return false;
    const EsmObject *script = FindScriptObject(scriptId);
    if (script == nullptr)
        return false;
    MwScriptHost host;
    ConfigureScriptHost(host);
    std::map<std::string, double> &locals = scriptLocals[scriptId];
    ++scriptDepth;
    MwScriptResult result = MwScript::ExecuteRecord(script->mwScript, host, &locals);
    --scriptDepth;
    locals = std::move(result.locals);
    if (!result.ok) {
        activeScripts.erase(scriptId);
        FlushPendingCellTravel();
        return false;
    }
    FlushPendingCellTravel();
    return true;
}

void GameSession::Impl::TickScripts(float deltaSeconds)
{
    if (!(deltaSeconds > 0.0f) || (activeScripts.empty() && objectScripts.empty()))
        return;
    scriptTickTimer += deltaSeconds;
    if (scriptTickTimer < 0.1f)
        return;
    const double elapsed = static_cast<double>(scriptTickTimer);
    scriptTickTimer = 0.0f;
    scriptSecondsPassed = elapsed;
    const std::vector<std::string> running(activeScripts.begin(), activeScripts.end());
    for (const std::string &id : running)
        RunActiveScript(id);
    std::vector<std::string> objectKeys;
    for (const auto &entry : objectScripts) {
        if (entry.second.active)
            objectKeys.push_back(entry.first);
    }
    for (const std::string &key : objectKeys)
        RunObjectScript(key);
    scriptSecondsPassed = 0.0;
}

void GameSession::Impl::ApplyPlayerDamage(float damage)
{
    if (stats.dead || !(damage > 0.0f) || !std::isfinite(damage))
        return;
    stats.health = std::max(0.0f, stats.health - damage);
    {
        VfxEvent vfx;
        vfx.kind = VfxEvent::Kind::HitSpark;
        const Vec3 p = owner != nullptr ? owner->PlayerPosition() : Vec3{};
        vfx.position = {p.x, p.y + 1.25f, p.z};
        vfx.r = 1.0f;
        vfx.g = 0.22f;
        vfx.b = 0.18f;
        vfx.radius = 0.65f;
        pendingVfx.push_back(vfx);
        if (pendingVfx.size() > 64)
            pendingVfx.erase(pendingVfx.begin());
    }
    if (stats.health <= 0.0f) {
        stats.health = 0.0f;
        stats.dead = true;
        dialogue = DialogueState{};
        lastMessage = "You have died";
        notifications.push_back(lastMessage);
        if (notifications.size() > kMaxNotifications)
            notifications.erase(notifications.begin());
    }
}

void GameSession::Impl::RemoveEffectsBySourcePrefix(const std::string &prefix)
{
    if (prefix.empty())
        return;
    const std::string lower = LowerAscii(prefix);
    rpg.activeEffects.erase(
        std::remove_if(rpg.activeEffects.begin(), rpg.activeEffects.end(),
                       [&](const RpgActiveEffect &fx) {
                           const std::string source = LowerAscii(fx.sourceSpell);
                           return source.size() >= lower.size() && source.compare(0, lower.size(), lower) == 0;
                       }),
        rpg.activeEffects.end());
}

void GameSession::Impl::EnsureEnchantedItemState(const std::string &itemId)
{
    if (!world || itemId.empty())
        return;
    if (enchantedItemTypes.find(itemId) != enchantedItemTypes.end() ||
        enchantedItemCharges.find(itemId) != enchantedItemCharges.end())
        return;
    const EsmObject *base = world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr || base->enchantEditorId.empty())
        return;
    const EsmObject *ench = world->esm.FindObjectByEditorId(base->enchantEditorId);
    if (ench == nullptr || ench->type != "ENCH" || !ench->enchant.present || ench->enchant.effects.empty())
        return;
    enchantedItems[itemId] = ench->enchant.effects;
    enchantedItemCastCosts[itemId] = std::max(1, ench->enchant.cost);
    enchantedItemCharges[itemId] = std::max(0, ench->enchant.charge);
    enchantedItemMaxCharge[itemId] = std::max(0, ench->enchant.charge);
    enchantedItemTypes[itemId] = ench->enchant.type;
}

const EsmObject *GameSession::Impl::ResolveItemEnchantment(const std::string &itemId) const
{
    if (world == nullptr || itemId.empty())
        return nullptr;
    const EsmObject *base = world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr || base->enchantEditorId.empty())
        return nullptr;
    const EsmObject *ench = world->esm.FindObjectByEditorId(base->enchantEditorId);
    if (ench == nullptr || ench->type != "ENCH" || !ench->enchant.present)
        return nullptr;
    return ench;
}

void GameSession::Impl::SyncConstantEnchantments()
{
    RemoveEffectsBySourcePrefix("enchanteq:");
    if (world == nullptr || !rpgRules)
        return;
    RpgVitals vitals = ReadVitals();
    std::set<std::string> processedItems;
    for (const auto &entry : equipment) {
        if (entry.second.empty())
            continue;
        const std::string &itemId = entry.second;
        if (!processedItems.insert(itemId).second)
            continue;
        EnsureEnchantedItemState(itemId);
        const auto typeIt = enchantedItemTypes.find(itemId);
        if (typeIt == enchantedItemTypes.end() || typeIt->second != 3)
            continue;
        const auto fxIt = enchantedItems.find(itemId);
        if (fxIt == enchantedItems.end() || fxIt->second.empty())
            continue;
        float ignored = 0.0f;
        RpgSystem::CastEffects(rpg, vitals, fxIt->second, ignored, "enchanteq:" + LowerAscii(itemId), true);
    }
    WriteVitals(vitals);
}

void GameSession::Impl::SyncIdentityAbilities()
{
    RemoveEffectsBySourcePrefix("ability:");
    if (world == nullptr || !rpgRules)
        return;
    RpgVitals vitals = ReadVitals();
    std::set<std::string> applied;
    auto addAbilitySpells = [&](const std::vector<std::string> &spellIds) {
        for (const std::string &spellId : spellIds) {
            const EsmObject *spell = world->esm.FindObjectByEditorId(spellId);
            if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present || spell->spell.type != 1 ||
                spell->spell.effects.empty())
                continue;
            const std::string key = LowerAscii(spell->editorId);
            if (!applied.insert(key).second)
                continue;
            float ignoredDamage = 0.0f;
            RpgSystem::CastEffects(rpg, vitals, spell->spell.effects, ignoredDamage, "ability:" + key, true);
        }
    };
    if (const EsmObject *race = world->esm.FindObjectByEditorId(rpg.raceId);
        race != nullptr && race->type == "RACE")
        addAbilitySpells(race->spells);
    if (!rpg.birthSignId.empty()) {
        if (const EsmObject *sign = world->esm.FindObjectByEditorId(rpg.birthSignId);
            sign != nullptr && sign->type == "BSGN")
            addAbilitySpells(sign->spells);
    }
    WriteVitals(vitals);
}

float GameSession::Impl::SpellCastChance(const EsmObject &spell) const
{
    if (!rpgRules || spell.spell.type != 0 || (spell.spell.flags & 4) != 0)
        return 100.0f;
    float y = 1.0e9f;
    for (const EsmSpellEffect &fx : spell.spell.effects) {
        const EsmObject *mgef = FindMagicEffect(fx.effectIndex);
        if (mgef == nullptr || !mgef->magicEffect.present)
            continue;
        const float baseCost = std::max(0.0f, mgef->magicEffect.baseCost);
        float x = static_cast<float>(std::max(1, fx.duration)) * 0.1f * baseCost;
        x *= 0.5f * static_cast<float>(fx.magnitudeMin + fx.magnitudeMax);
        x += static_cast<float>(fx.area) * 0.05f * baseCost;
        if (fx.range == 2)
            x *= 1.5f;
        x *= GameSettingFloat("fEffectCostMult", 0.5f);
        const int school = RpgSystem::MagicSchoolSkill(mgef->magicEffect.school);
        const float skill = school >= 0 ? RpgSystem::EffectiveSkill(rpg, school) : 5.0f;
        y = std::min(y, 2.0f * skill - x);
    }
    if (y > 1.0e8f)
        return 100.0f;
    float chance = y + 0.2f * RpgSystem::EffectiveAttribute(rpg, RpgAttrWillpower) +
                   0.1f * RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck);
    chance -= RpgSystem::ActiveEffectMagnitude(rpg, RpgEffect::Sound);
    chance *= RpgSystem::FatigueTerm(stats.stamina, stats.maxStamina);
    return std::clamp(chance, 0.0f, 100.0f);
}

bool GameSession::Impl::PlayerCastSpellEffects(const std::string &label, const std::vector<EsmSpellEffect> &effects,
                                               std::string *error)
{
    if (world == nullptr || effects.empty())
        return owner != nullptr ? owner->ShowMessage("Nothing happens"), false : false;
    EsmObject temp;
    temp.type = "SPEL";
    temp.editorId = label.empty() ? std::string("item spell") : label;
    temp.fullName = temp.editorId;
    temp.spell.present = true;
    temp.spell.type = 0;
    temp.spell.cost = 0;
    temp.spell.flags = 4; // Always: item/scroll casts bypass spell failure rolls
    temp.spell.effects = effects;
    static const std::string kKey = "__temp_item_spell__";
    customSpells[kKey] = temp;
    const std::string previous = activeSpellId;
    activeSpellId = kKey;
    std::string localError;
    const bool ok = owner != nullptr && owner->CastActiveSpell(&localError);
    activeSpellId = previous;
    customSpells.erase(kKey);
    if (!ok && error != nullptr && !localError.empty())
        *error = localError;
    return ok;
}

bool GameSession::Impl::HandleSelfUtilityEffects(const std::vector<EsmSpellEffect> &effects, std::string *error)
{
    bool hasMark = false, hasRecall = false, hasDivine = false, hasAlmsivi = false;
    for (const EsmSpellEffect &fx : effects) {
        if (fx.effectIndex == RpgEffect::Mark)
            hasMark = true;
        else if (fx.effectIndex == RpgEffect::Recall)
            hasRecall = true;
        else if (fx.effectIndex == RpgEffect::DivineIntervention)
            hasDivine = true;
        else if (fx.effectIndex == RpgEffect::AlmsiviIntervention)
            hasAlmsivi = true;
    }
    if (hasMark && world != nullptr) {
        markedLocation.valid = true;
        markedLocation.cellId = cellEditorId;
        markedLocation.exterior = world->cell.exterior;
        markedLocation.gridX = world->cell.gridX;
        markedLocation.gridY = world->cell.gridY;
        markedLocation.position = owner != nullptr ? owner->PlayerPosition() : Vec3{};
        markedLocation.yaw = owner != nullptr ? owner->PlayerYaw() : 0.0f;
        if (owner != nullptr)
            owner->ShowMessage("Location marked");
    }
    if (hasRecall && world != nullptr) {
        if (!markedLocation.valid) {
            if (owner != nullptr)
                owner->ShowMessage("You have no marked location");
        } else {
            pendingCellTravel.active = true;
            pendingCellTravel.cellName = markedLocation.cellId;
            pendingCellTravel.position = markedLocation.position;
            pendingCellTravel.yaw = markedLocation.yaw;
            pendingCellTravel.exterior = markedLocation.exterior;
            pendingCellTravel.gridX = markedLocation.gridX;
            pendingCellTravel.gridY = markedLocation.gridY;
            if (owner != nullptr)
                owner->ShowMessage("Recalled to marked location");
        }
    }
    if (hasDivine || hasAlmsivi) {
        const bool almsivi = hasAlmsivi && !hasDivine;
        if (owner != nullptr) {
            std::string teleportError;
            if (!owner->Intervention(almsivi, &teleportError) && !teleportError.empty())
                owner->ShowMessage(teleportError);
            else if (teleportError.empty())
                owner->ShowMessage(almsivi ? "Almsivi Intervention" : "Divine Intervention");
        }
    }
    (void)error;
    return true;
}

void GameSession::Impl::OnPlayerStrikeEnchantment(size_t npcIndex)
{
    if (world == nullptr || npcIndex >= npcs.size() || !npcs[npcIndex].alive)
        return;
    auto it = equipment.find("weapon");
    if (it == equipment.end() || it->second.empty())
        it = equipment.find("WEAP");
    if (it == equipment.end() || it->second.empty())
        return;
    const std::string itemId = it->second;
    EnsureEnchantedItemState(itemId);
    const auto typeIt = enchantedItemTypes.find(itemId);
    if (typeIt == enchantedItemTypes.end() || typeIt->second != 1)
        return;
    const auto fxIt = enchantedItems.find(itemId);
    if (fxIt == enchantedItems.end() || fxIt->second.empty())
        return;
    if (!ConsumeEnchantedItemCharge(itemId))
        return;
    std::vector<EsmSpellEffect> scaled;
    ScaleEffectsForNpcResist(npcs[npcIndex], fxIt->second, scaled);
    if (scaled.empty())
        return;
    const std::string targetName = npcs[npcIndex].name;
    ApplySpellEffectsToNpc(npcs[npcIndex], scaled, itemId);
    if (owner != nullptr)
        owner->ShowMessage("Strike enchantment hits " + targetName);
}

void GameSession::Impl::ApplyArmorStrikeEnchantment()
{
    if (world == nullptr || !rpgRules)
        return;
    bool triggered = false;
    RpgVitals vitals = ReadVitals();
    std::set<std::string> processedItems;
    for (const auto &entry : equipment) {
        if (entry.first == "weapon" || entry.first == "WEAP" || entry.first == "ARMO" || entry.first == "AMMO" ||
            entry.second.empty())
            continue;
        const std::string &itemId = entry.second;
        if (!processedItems.insert(itemId).second)
            continue;
        EnsureEnchantedItemState(itemId);
        const auto typeIt = enchantedItemTypes.find(itemId);
        if (typeIt == enchantedItemTypes.end() || typeIt->second != 1)
            continue;
        const auto fxIt = enchantedItems.find(itemId);
        if (fxIt == enchantedItems.end() || fxIt->second.empty())
            continue;
        if (!ConsumeEnchantedItemCharge(itemId))
            continue;
        float ignoredDamage = 0.0f;
        RpgSystem::CastEffects(rpg, vitals, fxIt->second, ignoredDamage);
        triggered = true;
    }
    if (triggered) {
        WriteVitals(vitals);
        if (owner != nullptr)
            owner->ShowMessage("Armor enchantment triggers");
    }
}

void GameSession::Impl::DamageEquippedCondition(const std::string &slot, int amount)
{
    if (world == nullptr)
        return;
    const auto it = equipment.find(slot);
    if (it == equipment.end() || it->second.empty())
        return;
    const std::string itemId = it->second;
    const EsmObject *base = world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr)
        return;
    int maxCond = 0;
    if (base->type == "WEAP" && base->weapon.present)
        maxCond = base->weapon.health;
    else if (base->type == "ARMO" && base->armor.present)
        maxCond = base->armor.health;
    if (maxCond <= 0)
        return;
    auto condIt = itemConditions.find(itemId);
    if (condIt == itemConditions.end())
        condIt = itemConditions.emplace(itemId, maxCond).first;
    if (condIt->second <= 0)
        return;
    condIt->second = std::max(0, condIt->second - std::max(1, amount));
    if (condIt->second <= 0) {
        const std::string label = base->fullName.empty() ? base->editorId : base->fullName;
        std::vector<std::string> slotsToErase;
        for (const auto &entry : equipment) {
            if (entry.second == itemId)
                slotsToErase.push_back(entry.first);
        }
        for (const std::string &slotName : slotsToErase)
            equipment.erase(slotName);
        SyncConstantEnchantments();
        if (rpgRules)
            SyncDerivedStats(false);
        if (owner != nullptr)
            owner->ShowMessage(label + " has broken!");
    }
}

void GameSession::Impl::ApplyBoundItems(const std::vector<EsmSpellEffect> &effects)
{
    if (world == nullptr || owner == nullptr)
        return;
    for (const EsmSpellEffect &fx : effects) {
        const char *itemId = nullptr;
        switch (fx.effectIndex) {
        case 120: itemId = "bound_dagger"; break;
        case 121: itemId = "bound_longsword"; break;
        case 122: itemId = "bound_mace"; break;
        case 123: itemId = "bound_battle_axe"; break;
        case 124: itemId = "bound_spear"; break;
        case 125: itemId = "bound_longbow"; break;
        case 127: itemId = "bound_cuirass"; break;
        case 128: itemId = "bound_helm"; break;
        case 129: itemId = "bound_boots"; break;
        case 130: itemId = "bound_shield"; break;
        case 131: itemId = "bound_gauntlet_left"; break;
        default: break;
        }
        if (itemId == nullptr)
            continue;
        const EsmObject *base = world->esm.FindObjectByEditorId(itemId);
        if (base == nullptr)
            continue;
        if (boundItems.find(itemId) == boundItems.end()) {
            owner->AddItem(itemId, 1, base->type);
            owner->Equip(itemId);
        }
        boundItems[itemId] = static_cast<float>(std::max(1, fx.duration > 0 ? fx.duration : 60));
        owner->ShowMessage("Bound " + (base->fullName.empty() ? base->editorId : base->fullName));
    }
}

void GameSession::Impl::UpdateBoundItems(float deltaSeconds)
{
    if (boundItems.empty() || owner == nullptr || !(deltaSeconds > 0.0f))
        return;
    for (auto it = boundItems.begin(); it != boundItems.end();) {
        it->second -= deltaSeconds;
        if (it->second <= 0.0f) {
            const std::string itemId = it->first;
            std::vector<std::string> slots;
            for (const auto &entry : equipment) {
                if (entry.second == itemId)
                    slots.push_back(entry.first);
            }
            for (const std::string &slot : slots)
                owner->Unequip(slot);
            const int count = owner->ItemCount(itemId);
            if (count > 0)
                owner->RemoveItem(itemId, count);
            it = boundItems.erase(it);
        } else {
            ++it;
        }
    }
}

enum class SkyrimPackageActivity { Sandbox, Patrol, Travel, Stay };

static SkyrimPackageActivity ClassifySkyrimPackage(const std::string &templateNameLower)
{
    if (templateNameLower.find("patrol") != std::string::npos ||
        templateNameLower.find("guard") != std::string::npos)
        return SkyrimPackageActivity::Patrol;
    if (templateNameLower.find("sandbox") != std::string::npos)
        return SkyrimPackageActivity::Sandbox;
    if (templateNameLower.find("travel") != std::string::npos ||
        templateNameLower.find("follow") != std::string::npos ||
        templateNameLower.find("escort") != std::string::npos ||
        templateNameLower.find("carryanddrop") != std::string::npos ||
        templateNameLower.find("useweapon") != std::string::npos ||
        templateNameLower.find("activate") != std::string::npos)
        return SkyrimPackageActivity::Travel;
    return SkyrimPackageActivity::Stay;
}

static bool SkyrimPackageScheduleActive(const EsmSkyrimPackage &outer, const EsmSkyrimPackage *tmpl, float gameHour,
                                        int gameDay)
{
    const EsmSkyrimPackage &s = outer.hasSchedule ? outer : (tmpl != nullptr && tmpl->hasSchedule ? *tmpl : outer);
    if (!s.hasSchedule)
        return true;
    if (s.scheduleMonth >= 1) {
        const int month = ((gameDay / 30) % 12) + 1;
        if (month != s.scheduleMonth)
            return false;
    }
    if (s.scheduleDayOfWeek >= 0) {
        const int dow = ((gameDay % 7) + 7) % 7;
        const int group = s.scheduleDayOfWeek;
        bool match = false;
        if (group <= 6)
            match = dow == group;
        else if (group == 7)
            match = dow >= 1 && dow <= 5; // weekdays (Mon-Fri)
        else if (group == 8)
            match = dow == 0 || dow == 6; // weekends
        else if (group == 9)
            match = dow == 1 || dow == 3 || dow == 5; // Mon/Wed/Fri
        else if (group == 10)
            match = dow == 2 || dow == 4; // Tue/Thu
        else
            match = true;
        if (!match)
            return false;
    }
    if (s.scheduleDate >= 1) {
        const int date = (gameDay % 30) + 1;
        if (date != s.scheduleDate)
            return false;
    }
    if (s.scheduleHour < 0)
        return true;
    const int start = int(s.scheduleHour) * 60 + (s.scheduleMinute >= 0 ? int(s.scheduleMinute) : 0);
    int duration = s.scheduleDurationMinutes;
    if (duration <= 0)
        duration = 60;
    if (duration >= 1440)
        return true;
    int current = int(std::floor(std::fmod(gameHour * 60.0f, 1440.0f)));
    if (current < 0)
        current += 1440;
    int delta = current - start;
    if (delta < 0)
        delta += 1440;
    return delta < duration;
}

bool GameSession::Impl::IsEsmCellLoaded(uint32_t cellFormId) const
{
    if (world == nullptr || cellFormId == 0)
        return false;
    for (const StreamedCell &cell : world->streamedCells) {
        if (cell.formId == cellFormId)
            return true;
    }
    return false;
}

bool GameSession::Impl::LoadSkyrimNpcPackages(const EsmObject &base, std::vector<SkyrimNpcPackage> &out) const
{
    out.clear();
    if (world == nullptr)
        return false;
    const EsmPlugin &esm = world->esm;
    const EsmObject *source = &base;
    for (int depth = 0; depth < 8 && source != nullptr; ++depth) {
        if (!source->skyrimNpc.present || (source->skyrimNpc.templateFlags & 0x20u) == 0 ||
            source->skyrimNpc.templateFormId == 0)
            break;
        const EsmObject *candidate = esm.FindObject(source->skyrimNpc.templateFormId);
        const EsmObject *next = nullptr;
        for (int pickDepth = 0; pickDepth < 8 && candidate != nullptr; ++pickDepth) {
            if (candidate->type == "NPC_") {
                next = candidate;
                break;
            }
            if ((candidate->type == "LVLN" || candidate->type == "LVLI") && candidate->leveledList.present) {
                const EsmObject *picked = nullptr;
                for (const EsmLevelItem &item : candidate->leveledList.items) {
                    const EsmObject *entry = esm.FindObject(item.formId);
                    if (entry != nullptr && entry->type == "NPC_") {
                        picked = entry;
                        break;
                    }
                }
                if (picked == nullptr) {
                    for (const EsmLevelItem &item : candidate->leveledList.items) {
                        const EsmObject *entry = esm.FindObject(item.formId);
                        if (entry != nullptr) {
                            picked = entry;
                            break;
                        }
                    }
                }
                candidate = picked;
                continue;
            }
            break;
        }
        if (next == nullptr || next == source)
            break;
        source = next;
    }
    if (source == nullptr || !source->skyrimNpc.present)
        return false;
    for (uint32_t formId : source->skyrimNpc.packageFormIds) {
        const EsmObject *obj = esm.FindObject(formId);
        if (obj == nullptr || obj->type != "PACK" || !obj->skyrimPackage.present)
            continue;
        out.push_back(SkyrimNpcPackage{obj->editorId, obj->skyrimPackage});
    }
    return !out.empty();
}

void GameSession::Impl::UpdateSkyrimNpcPackageSchedule(NpcEntry &npc)
{
    if (npc.skyrimPackages.empty() || world == nullptr || !npc.hasAgent)
        return;
    const int stamp = gameDay * 1440 + int(std::floor(std::fmod(gameHour * 60.0f, 1440.0f)));
    if (npc.skyrimPackageApplied && npc.skyrimScheduleStamp == stamp)
        return;
    npc.skyrimScheduleStamp = stamp;

    struct ResolvedLocation {
        Vec3 anchor{};
        float radius = 0.0f;
        bool valid = false;
    };
    auto anchorOnNavMesh = [&](Vec3 candidate, Vec3 &snapped) {
        if (!navMesh.IsBaked())
            return false;
        if (!navMesh.FindNearestPoint(candidate, snapped, 2.0f))
            return false;
        return std::fabs(snapped.y - candidate.y) <= 1.75f;
    };
    auto refInLoadedCell = [&](const EsmCell &cell, const EsmRef &ref) {
        if (!world->cell.exterior)
            return IsEsmCellLoaded(cell.formId);
        if (cell.IsInterior() || cell.worldspaceFormId != world->exteriorWorldspaceFormId)
            return false;
        const float units = CellUnitsForEsm(world->esm);
        if (!(units > 0.0f))
            return false;
        const int gx = static_cast<int>(std::floor(ref.position.x / units));
        const int gy = static_cast<int>(std::floor(ref.position.y / units));
        for (const StreamedCell &loaded : world->streamedCells) {
            if (loaded.exterior && loaded.gridX == gx && loaded.gridY == gy)
                return true;
        }
        return false;
    };
    auto resolveLocation = [&](const SkyrimNpcPackage &runtimePackage, const EsmSkyrimPackage *tmpl,
                               ResolvedLocation &out) {
        out = ResolvedLocation{};
        const EsmSkyrimPackage &pkg = runtimePackage.data;
        const EsmSkyrimPackage &locSource =
            !pkg.locations.empty() ? pkg : (tmpl != nullptr && !tmpl->locations.empty() ? *tmpl : pkg);
        bool hasExplicitLocations = false;
        for (const EsmSkyrimPackageLocation &loc : locSource.locations) {
            if (loc.type == 0 || loc.type == 1)
                hasExplicitLocations = true;
        }
        bool sawExplicit = false;
        bool targetRefUnavailable = false;
        bool haveFallback = false;
        ResolvedLocation fallback;
        auto setFallback = [&](Vec3 anchor, int32_t radius) {
            if (haveFallback)
                return;
            Vec3 snapped;
            if (!anchorOnNavMesh(anchor, snapped))
                return;
            fallback.anchor = snapped;
            fallback.radius = static_cast<float>(std::max(0, radius)) * 0.01f;
            fallback.valid = true;
            haveFallback = true;
        };
        for (const EsmSkyrimPackageLocation &loc : locSource.locations) {
            if (npc.projected && loc.type != 0) {
                // Interior actors staged outside only follow concrete exterior reference markers.
                sawExplicit = true;
                continue;
            }
            if (loc.type == 0) {
                sawExplicit = true;
                const EsmCell *refCell = nullptr;
                const EsmRef *ref = world->esm.FindRef(loc.formId, &refCell);
                if (ref == nullptr || refCell == nullptr)
                    continue;
                bool haveCandidate = false;
                Vec3 candidate{};
                const EsmObject *targetBase = world->esm.FindObject(ref->baseFormId);
                if (targetBase != nullptr && targetBase->type == "NPC_") {
                    const auto targetIt = npcByRef.find(ref->editorId);
                    if (targetIt != npcByRef.end() && targetIt->second < npcs.size()) {
                        const NpcEntry &targetNpc = npcs[targetIt->second];
                        if (targetNpc.alive && !targetNpc.disabled && targetNpc.hasAgent) {
                            candidate = targetNpc.agent.Position();
                            haveCandidate = true;
                        }
                    }
                }
                if (!haveCandidate) {
                    if (!refInLoadedCell(*refCell, *ref))
                        continue;
                    candidate = GameToEnginePoint(ref->position);
                    haveCandidate = true;
                }
                Vec3 snapped;
                if (!anchorOnNavMesh(candidate, snapped))
                    continue;
                out.anchor = snapped;
                out.radius = static_cast<float>(std::max(0, loc.radius)) * 0.01f;
                out.valid = true;
                return true;
            }
            if (loc.type == 1) {
                sawExplicit = true;
                if (loc.formId != 0 && !IsEsmCellLoaded(loc.formId))
                    continue;
                Vec3 snapped;
                if (!anchorOnNavMesh(npc.editorPosition, snapped))
                    continue;
                out.anchor = snapped;
                out.radius = static_cast<float>(std::max(0, loc.radius)) * 0.01f;
                out.valid = true;
                return true;
            }
            if (loc.type == 6) {
                if (!haveFallback && pkg.targetRefFormId != 0) {
                    const EsmCell *refCell = nullptr;
                    const EsmRef *ref = world->esm.FindRef(pkg.targetRefFormId, &refCell);
                    if (ref != nullptr && refCell != nullptr && refInLoadedCell(*refCell, *ref)) {
                        const Vec3 candidate = GameToEnginePoint(ref->position);
                        Vec3 snapped;
                        if (anchorOnNavMesh(candidate, snapped)) {
                            out.anchor = snapped;
                            out.radius = static_cast<float>(std::max(0, loc.radius)) * 0.01f;
                            out.valid = true;
                            return true;
                        }
                    }
                }
                if (!hasExplicitLocations)
                    setFallback(npc.editorPosition, loc.radius);
                continue;
            }
            if (loc.type == 2 || loc.type == 3 || loc.type == 12 || loc.type < 0) {
                if (hasExplicitLocations)
                    continue;
                Vec3 candidate = npc.editorPosition;
                if (loc.type == 2 || loc.type == 12)
                    candidate = npc.hasAgent ? npc.agent.Position() : npc.editorPosition;
                setFallback(candidate, loc.radius);
            }
        }
        if (!sawExplicit && pkg.targetRefFormId != 0) {
            const EsmCell *refCell = nullptr;
            const EsmRef *ref = world->esm.FindRef(pkg.targetRefFormId, &refCell);
            if (ref != nullptr && refCell != nullptr && refInLoadedCell(*refCell, *ref)) {
                const Vec3 candidate = GameToEnginePoint(ref->position);
                Vec3 snapped;
                if (anchorOnNavMesh(candidate, snapped)) {
                    out.anchor = snapped;
                    out.radius = haveFallback ? fallback.radius : 0.0f;
                    out.valid = true;
                    return true;
                }
            }
            targetRefUnavailable = true;
        }
        if (haveFallback) {
            out = fallback;
            return true;
        }
        if (sawExplicit || targetRefUnavailable)
            return false;
        if (npc.projected)
            return false;
        Vec3 snapped;
        if (!anchorOnNavMesh(npc.editorPosition, snapped))
            return false;
        out.anchor = snapped;
        out.radius = 0.0f;
        out.valid = true;
        return true;
    };

    auto buildPatrolPoints = [&](SkyrimPackageActivity activity, Vec3 anchor, float radius) {
        std::vector<Vec3> points;
        if (activity == SkyrimPackageActivity::Travel || activity == SkyrimPackageActivity::Stay) {
            points.push_back(anchor);
            return points;
        }
        float routeRadius = radius;
        if (routeRadius <= 0.05f)
            routeRadius = activity == SkyrimPackageActivity::Patrol ? 3.5f : 2.5f;
        routeRadius = std::clamp(routeRadius, 1.25f, 10.0f);
        uint32_t rng = 2166136261u;
        for (unsigned char c : npc.refEditorId) {
            rng ^= c;
            rng *= 16777619u;
        }
        rng |= 1u;
        auto nextRandom = [&]() {
            rng = rng * 1664525u + 1013904223u;
            return rng;
        };
        points.push_back(anchor);
        for (int attempt = 0; attempt < 24 && points.size() < 4; ++attempt) {
            const float angle = 6.2831853f * static_cast<float>((nextRandom() >> 8) % 360u) / 360.0f;
            const float dist = routeRadius * (0.45f + 0.55f * static_cast<float>((nextRandom() >> 8) % 1000u) / 999.0f);
            const Vec3 candidate{anchor.x + std::cos(angle) * dist, anchor.y, anchor.z + std::sin(angle) * dist};
            Vec3 snapped;
            if (!navMesh.FindNearestPoint(candidate, snapped, 0.8f) || !navMesh.IsPointWalkable(snapped, 0.5f))
                continue;
            if (std::fabs(snapped.y - anchor.y) > 1.2f)
                continue;
            bool duplicate = false;
            for (const Vec3 &existing : points) {
                const float dx = existing.x - snapped.x;
                const float dz = existing.z - snapped.z;
                if (dx * dx + dz * dz < 0.64f) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate)
                continue;
            std::vector<Vec3> testPath;
            std::string pathError;
            if (!navMesh.FindPath(anchor, snapped, testPath, &pathError) || testPath.empty())
                continue;
            points.push_back(snapped);
        }
        return points;
    };
    auto applyPackage = [&](int index, const std::string &displayName, SkyrimPackageActivity activity, Vec3 anchor,
                            float radius) {
        const bool wasHiddenBySchedule = npc.disabled && npc.skyrimPackageIndex == -2;
        npc.skyrimPackageIndex = index;
        npc.aiPackage = displayName;
        npc.aiPackageDone = false;
        npc.followRef.clear();
        npc.activateRef.clear();
        npc.hasFollowTarget = false;
        npc.packageGoal = anchor;
        npc.hasPackageGoal = true;
        std::vector<Vec3> points = buildPatrolPoints(activity, anchor, radius);
        GameInstance *inst = npc.instanceIndex < world->cell.instances.size()
                                 ? &world->cell.instances[npc.instanceIndex]
                                 : nullptr;
        if (wasHiddenBySchedule) {
            npc.agent.SetPosition(anchor);
            if (inst != nullptr) {
                inst->position = anchor;
                inst->rotation = Quat{};
                if (inst->body.IsValid()) {
                    world->physics.SetBodyPosition(inst->body, anchor);
                    world->physics.SetBodyRotation(inst->body, Quat{});
                }
            }
        }
        if (!points.empty())
            npc.agent.SetPatrolPoints(std::move(points));
        if (wasHiddenBySchedule && inst != nullptr) {
            npc.disabled = false;
            inst->disabled = false;
            if (inst->body.IsValid())
                world->physics.SetBodyEnabled(inst->body, true);
        }
        npc.skyrimPackageApplied = true;
    };
    auto hideForSchedule = [&]() {
        if (npc.skyrimPackageApplied && npc.skyrimPackageIndex == -2)
            return;
        npc.skyrimPackageIndex = -2;
        npc.aiPackage = "None";
        npc.aiPackageDone = false;
        npc.followRef.clear();
        npc.activateRef.clear();
        npc.hasFollowTarget = false;
        npc.hasPackageGoal = false;
        npc.disabled = true;
        if (npc.instanceIndex < world->cell.instances.size()) {
            GameInstance &inst = world->cell.instances[npc.instanceIndex];
            inst.disabled = true;
            if (inst.body.IsValid())
                world->physics.SetBodyEnabled(inst.body, false);
        }
        npc.skyrimPackageApplied = true;
    };

    const SkyrimConditionContext conditionContext = MakeSkyrimConditionContext(&npc);
    for (size_t i = 0; i < npc.skyrimPackages.size(); ++i) {
        const SkyrimNpcPackage &runtimePackage = npc.skyrimPackages[i];
        const EsmObject *templateObj = nullptr;
        if (runtimePackage.data.templateFormId != 0) {
            templateObj = world->esm.FindObject(runtimePackage.data.templateFormId);
            if (templateObj != nullptr && (templateObj->type != "PACK" || !templateObj->skyrimPackage.present))
                templateObj = nullptr;
        }
        const EsmSkyrimPackage *tmpl = templateObj != nullptr ? &templateObj->skyrimPackage : nullptr;
        // Template conditions are part of the reusable procedure template; only the runtime package gates it.
        if (!SkyrimPackageConditionsPass(runtimePackage.data, conditionContext))
            continue;
        if (!SkyrimPackageScheduleActive(runtimePackage.data, tmpl, gameHour, gameDay))
            continue;
        ResolvedLocation location;
        const bool resolved = resolveLocation(runtimePackage, tmpl, location);
        if (npc.projected || !npc.exteriorNpc) {
            // The top active package decides where this actor is; if its target is another
            // cell, the actor is simply not present in the currently loaded cell.
            if (!resolved) {
                if (npc.skyrimPackageApplied && npc.skyrimPackageIndex == -2)
                    return;
                hideForSchedule();
                return;
            }
        }
        if (npc.projected) {
            if (npc.skyrimPackageApplied && npc.skyrimPackageIndex == static_cast<int>(i))
                return;
            const std::string displayName = templateObj != nullptr ? templateObj->editorId : runtimePackage.editorId;
            const SkyrimPackageActivity activity = ClassifySkyrimPackage(LowerAscii(displayName));
            applyPackage(static_cast<int>(i), displayName, activity, location.anchor, location.radius);
            if (const EsmObject *packObj = world->esm.FindObjectByEditorId(runtimePackage.editorId);
                packObj != nullptr && packObj->vmad.present) {
                (void)ExecuteVmadChain(packObj->vmad, std::string(), "PACK:" + packObj->editorId, -1,
                                       npc.refEditorId);
            }
            return;
        }
        if (!resolved)
            continue;
        const std::string displayName = templateObj != nullptr ? templateObj->editorId : runtimePackage.editorId;
        const std::string behaviorName = LowerAscii(displayName);
        const SkyrimPackageActivity activity = ClassifySkyrimPackage(behaviorName);
        if (npc.skyrimPackageApplied && npc.skyrimPackageIndex == static_cast<int>(i))
            return;
        applyPackage(static_cast<int>(i), displayName, activity, location.anchor, location.radius);
        if (const EsmObject *packObj = world->esm.FindObjectByEditorId(runtimePackage.editorId);
            packObj != nullptr && packObj->vmad.present) {
            (void)ExecuteVmadChain(packObj->vmad, std::string(), "PACK:" + packObj->editorId, -1,
                                   npc.refEditorId);
        }
        return;
    }

    if (npc.projected) {
        hideForSchedule();
        return;
    }

    // No scheduled package is active right now; hold at the editor location.
    if (!npc.skyrimPackageApplied || npc.skyrimPackageIndex >= 0 || npc.skyrimPackageIndex == -2) {
        Vec3 snapped;
        Vec3 stay = npc.editorPosition;
        if (!anchorOnNavMesh(stay, snapped))
            snapped = npc.agent.Position();
        applyPackage(-1, "None", SkyrimPackageActivity::Stay, snapped, 0.0f);
    }
}

void GameSession::Impl::ProjectInteriorSkyrimNpcs()
{
    if (world == nullptr || !world->cell.exterior || !EsmPlugin::IsTes4Family(world->esm.format) || !navMesh.IsBaked())
        return;
    const EsmPlugin &esm = world->esm;
    const float cellUnits = CellUnitsForEsm(esm);
    if (!(cellUnits > 0.0f))
        return;
    auto refInWindow = [&](const EsmCell &cell, const EsmRef &ref) {
        if (cell.IsInterior() || cell.worldspaceFormId != world->exteriorWorldspaceFormId)
            return false;
        const int gx = static_cast<int>(std::floor(ref.position.x / cellUnits));
        const int gy = static_cast<int>(std::floor(ref.position.y / cellUnits));
        for (const StreamedCell &loaded : world->streamedCells) {
            if (loaded.exterior && loaded.gridX == gx && loaded.gridY == gy)
                return true;
        }
        return false;
    };
    auto anchorOnNavMesh = [&](Vec3 candidate, Vec3 &snapped) {
        if (!navMesh.FindNearestPoint(candidate, snapped, 2.0f))
            return false;
        return std::fabs(snapped.y - candidate.y) <= 1.75f;
    };

    size_t added = 0;
    for (const EsmCell &cell : esm.cells) {
        if (!cell.IsInterior())
            continue;
        for (const EsmRef &ref : cell.refs) {
            if (ref.formId == 0 || ref.editorId.empty())
                continue;
            if (npcByRef.count(ref.editorId) != 0)
                continue;
            if (const auto saved = persistentNpcs.find(LowerAscii(ref.editorId)); saved != persistentNpcs.end()) {
                if (!saved->second.alive || saved->second.disabled || saved->second.movedAway)
                    continue;
            }
            if (!esm.IsRefInitiallyEnabled(ref))
                continue;
            const EsmObject *base = esm.FindObject(ref.baseFormId);
            if (base == nullptr || base->type != "NPC_" || !base->skyrimNpc.present)
                continue;
            std::vector<SkyrimNpcPackage> packages;
            if (!LoadSkyrimNpcPackages(*base, packages))
                continue;

            bool exteriorCandidate = false;
            Vec3 candidateAnchor{};
            for (const SkyrimNpcPackage &runtimePackage : packages) {
                const EsmObject *templateObj = nullptr;
                if (runtimePackage.data.templateFormId != 0) {
                    templateObj = esm.FindObject(runtimePackage.data.templateFormId);
                    if (templateObj != nullptr &&
                        (templateObj->type != "PACK" || !templateObj->skyrimPackage.present))
                        templateObj = nullptr;
                }
                const EsmSkyrimPackage *tmpl = templateObj != nullptr ? &templateObj->skyrimPackage : nullptr;
                const EsmSkyrimPackage &pkg = runtimePackage.data;
                const EsmSkyrimPackage &locSource =
                    !pkg.locations.empty() ? pkg : (tmpl != nullptr && !tmpl->locations.empty() ? *tmpl : pkg);
                for (const EsmSkyrimPackageLocation &loc : locSource.locations) {
                    if (loc.type != 0)
                        continue;
                    const EsmCell *refCell = nullptr;
                    const EsmRef *targetRef = esm.FindRef(loc.formId, &refCell);
                    if (targetRef == nullptr || refCell == nullptr || !refInWindow(*refCell, *targetRef))
                        continue;
                    Vec3 snapped;
                    if (!anchorOnNavMesh(GameToEnginePoint(targetRef->position), snapped))
                        continue;
                    exteriorCandidate = true;
                    candidateAnchor = snapped;
                    break;
                }
                if (exteriorCandidate)
                    break;
            }

            bool decided = false;
            bool targetOk = false;
            Vec3 anchor{};
            float radius = 0.0f;
            const SkyrimConditionContext conditionContext = MakeSkyrimConditionContext(nullptr, base);
            for (const SkyrimNpcPackage &runtimePackage : packages) {
                const EsmObject *templateObj = nullptr;
                if (runtimePackage.data.templateFormId != 0) {
                    templateObj = esm.FindObject(runtimePackage.data.templateFormId);
                    if (templateObj != nullptr &&
                        (templateObj->type != "PACK" || !templateObj->skyrimPackage.present))
                        templateObj = nullptr;
                }
                const EsmSkyrimPackage *tmpl = templateObj != nullptr ? &templateObj->skyrimPackage : nullptr;
                if (!SkyrimPackageConditionsPass(runtimePackage.data, conditionContext))
                    continue;
                if (!SkyrimPackageScheduleActive(runtimePackage.data, tmpl, gameHour, gameDay))
                    continue;
                decided = true;
                const EsmSkyrimPackage &pkg = runtimePackage.data;
                const EsmSkyrimPackage &locSource =
                    !pkg.locations.empty() ? pkg : (tmpl != nullptr && !tmpl->locations.empty() ? *tmpl : pkg);
                for (const EsmSkyrimPackageLocation &loc : locSource.locations) {
                    if (loc.type != 0)
                        break;
                    const EsmCell *refCell = nullptr;
                    const EsmRef *targetRef = esm.FindRef(loc.formId, &refCell);
                    if (targetRef == nullptr || refCell == nullptr)
                        continue;
                    bool haveCandidate = false;
                    Vec3 candidate{};
                    const EsmObject *targetBase = esm.FindObject(targetRef->baseFormId);
                    if (targetBase != nullptr && targetBase->type == "NPC_") {
                        const auto targetIt = npcByRef.find(targetRef->editorId);
                        if (targetIt != npcByRef.end() && targetIt->second < npcs.size()) {
                            const NpcEntry &targetNpc = npcs[targetIt->second];
                            if (targetNpc.alive && !targetNpc.disabled && targetNpc.hasAgent) {
                                candidate = targetNpc.agent.Position();
                                haveCandidate = true;
                            }
                        }
                    }
                    if (!haveCandidate) {
                        if (!refInWindow(*refCell, *targetRef))
                            continue;
                        candidate = GameToEnginePoint(targetRef->position);
                        haveCandidate = true;
                    }
                    Vec3 snapped;
                    if (!anchorOnNavMesh(candidate, snapped))
                        continue;
                    anchor = snapped;
                    radius = static_cast<float>(std::max(0, loc.radius)) * 0.01f;
                    targetOk = true;
                    break;
                }
                if (!targetOk && locSource.locations.empty() && pkg.targetRefFormId != 0) {
                    const EsmCell *refCell = nullptr;
                    const EsmRef *targetRef = esm.FindRef(pkg.targetRefFormId, &refCell);
                    if (targetRef != nullptr && refCell != nullptr && refInWindow(*refCell, *targetRef)) {
                        Vec3 snapped;
                        if (anchorOnNavMesh(GameToEnginePoint(targetRef->position), snapped)) {
                            anchor = snapped;
                            targetOk = true;
                        }
                    }
                }
                break;
            }
            if (!exteriorCandidate && !(decided && targetOk))
                continue;
            if (!(decided && targetOk)) {
                // Staged hidden until a later schedule slot sends this actor to a loaded exterior marker.
                anchor = candidateAnchor;
                radius = 0.0f;
            }

            NpcEntry entry;
            entry.refEditorId = ref.editorId;
            entry.baseEditorId = base->editorId;
            entry.name = base->fullName.empty() ? base->editorId : base->fullName;
            entry.initialInventory = ResolveInitialInventory(esm, *base, std::max(1, stats.level), rngState);
            entry.config.startPosition = anchor;
            entry.editorPosition = anchor;
            entry.config.visionRange = 15.0f;
            entry.config.loseTargetRange = 25.0f;
            entry.config.eyeHeight = 1.5f;
            entry.config.targetHeight = 1.2f;
            entry.exteriorNpc = true;
            entry.level = std::max(1, base->npcLevel);
            entry.maxHealth = 100.0f;
            entry.health = 100.0f;
            entry.maxMagicka = 0.0f;
            entry.maxFatigue = 100.0f;
            entry.fatigue = 100.0f;
            entry.attackDamage = 4.0f + 1.5f * static_cast<float>(std::clamp(base->npcLevel, 1, 30));
            entry.alive = true;
            entry.hostile = false;
            entry.resist = BuildResistProfile(*base);
            entry.skyrimPackages = std::move(packages);
            entry.projected = true;
            entry.skyrimPackageIndex = -1;
            entry.skyrimPackageApplied = false;
            entry.skyrimScheduleStamp = std::numeric_limits<int>::min();
            std::string agentError;
            entry.hasAgent = entry.agent.Initialize(navMesh, entry.config, &agentError);
            if (!entry.hasAgent)
                continue;
            anchor = entry.agent.Position();

            const size_t kNoIndex = std::numeric_limits<size_t>::max();
            size_t instanceIndex = kNoIndex;
            size_t charIndex = kNoIndex;
            size_t modelIndex = kNoIndex;
            for (size_t i = 0; i < world->cell.instances.size(); ++i) {
                GameInstance &inst = world->cell.instances[i];
                if (!inst.assembledCharacter || !inst.cellExterior ||
                    inst.cellGridX != world->cell.gridX || inst.cellGridY != world->cell.gridY ||
                    inst.refEditorId != ref.editorId || inst.baseEditorId != base->editorId)
                    continue;
                instanceIndex = i;
                modelIndex = inst.characterModelIndex;
                if (inst.characterIndex >= 0 &&
                    static_cast<size_t>(inst.characterIndex) < world->characterInstances.size())
                    charIndex = static_cast<size_t>(inst.characterIndex);
                break;
            }
            if (instanceIndex == kNoIndex) {
                std::string buildError;
                const long long modelIndexLL = EnsureCharacterModel(*world, *base, &buildError);
                if (modelIndexLL < 0 || static_cast<size_t>(modelIndexLL) >= world->characterModels.size())
                    continue;
                modelIndex = static_cast<size_t>(modelIndexLL);
                auto animator = CreateCharacterAnimator(*world, world->characterModels[modelIndex]);
                if (!animator)
                    continue;
                CharacterInstance ci;
                ci.modelIndex = modelIndex;
                ci.refEditorId = ref.editorId;
                ci.baseEditorId = base->editorId;
                ci.cellExterior = true;
                ci.cellGridX = world->cell.gridX;
                ci.cellGridY = world->cell.gridY;
                ci.dead = false;
                ci.anim = std::move(animator);
                charIndex = world->characterInstances.size();
                world->characterInstances.push_back(std::move(ci));

                const float scale = std::isfinite(ref.scale) && ref.scale > 0.0f ? ref.scale : 1.0f;
                GameInstance inst;
                inst.assembledCharacter = true;
                inst.characterModelIndex = modelIndex;
                inst.characterIndex = static_cast<int32_t>(charIndex);
                inst.baseEditorId = base->editorId;
                inst.baseType = base->type;
                inst.refEditorId = ref.editorId;
                inst.position = anchor;
                inst.rotation = Quat{};
                inst.cellExterior = true;
                inst.cellGridX = world->cell.gridX;
                inst.cellGridY = world->cell.gridY;
                inst.scale = scale;
                BodySettings settings;
                settings.position = {anchor.x, anchor.y + 0.85f * scale, anchor.z};
                settings.rotation = Quat{};
                inst.body = world->physics.AddBox({0.28f * scale, 0.85f * scale, 0.28f * scale}, settings);
                instanceIndex = world->cell.instances.size();
                world->cell.instances.push_back(std::move(inst));
            } else if (charIndex == kNoIndex) {
                continue;
            } else {
                GameInstance &inst = world->cell.instances[instanceIndex];
                inst.position = anchor;
                inst.rotation = Quat{};
                inst.disabled = false;
                if (inst.body.IsValid()) {
                    world->physics.SetBodyPosition(inst.body, anchor);
                    world->physics.SetBodyRotation(inst.body, Quat{});
                    world->physics.SetBodyEnabled(inst.body, true);
                }
                CharacterInstance &ci = world->characterInstances[charIndex];
                ci.dead = false;
                ci.cellExterior = true;
                ci.cellGridX = world->cell.gridX;
                ci.cellGridY = world->cell.gridY;
            }
            GameInstance &inst = world->cell.instances[instanceIndex];
            CharacterInstance &ci = world->characterInstances[charIndex];
            ci.dead = false;
            ci.ragdoll.reset();
            entry.instanceIndex = instanceIndex;
            entry.characterIndex = charIndex;
            entry.lastCharacterPos = inst.position;
            entry.hasLastCharacterPos = true;
            const size_t newIndex = npcs.size();
            const BodyId body = inst.body;
            npcByRef[entry.refEditorId] = newIndex;
            npcs.push_back(std::move(entry));
            if (body.IsValid())
                bodyToNpc[body.value] = newIndex;
            UpdateSkyrimNpcPackageSchedule(npcs.back());
            ++added;
        }
    }
    // Newly staged actors can satisfy another interior actor's NPC-target package.
    if (added > 0)
        ProjectInteriorSkyrimNpcs();
}

void GameSession::Impl::UpdateNpcPackageSchedule(NpcEntry &npc)
{
    if (npc.packages.empty())
        return;
    auto activeNow = [&](const EsmAiPackage &package) {
        if (package.timeOfDay == 0)
            return false;
        const float start = static_cast<float>(package.timeOfDay % 24);
        const float span = static_cast<float>(std::clamp<int>(package.duration > 0 ? package.duration : 1, 1, 24));
        float delta = gameHour - start;
        while (delta < 0.0f)
            delta += 24.0f;
        while (delta >= 24.0f)
            delta -= 24.0f;
        return delta < span;
    };
    int chosen = -1;
    for (int i = 0; i < static_cast<int>(npc.packages.size()); ++i) {
        if (activeNow(npc.packages[static_cast<size_t>(i)])) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0) {
        for (int i = 0; i < static_cast<int>(npc.packages.size()); ++i) {
            if (npc.packages[static_cast<size_t>(i)].timeOfDay == 0) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen < 0)
        chosen = 0;
    if (npc.packageIndex == chosen && !npc.aiPackage.empty() && npc.aiPackage != "None")
        return;
    npc.packageIndex = chosen;
    const EsmAiPackage &package = npc.packages[static_cast<size_t>(chosen)];
    switch (package.type) {
    case EsmAiPackage::Type::Wander: npc.aiPackage = "Wander"; break;
    case EsmAiPackage::Type::Travel: npc.aiPackage = "Travel"; break;
    case EsmAiPackage::Type::Follow: npc.aiPackage = "Follow"; break;
    case EsmAiPackage::Type::Escort: npc.aiPackage = "Escort"; break;
    case EsmAiPackage::Type::Activate: npc.aiPackage = "Activate"; break;
    }
    npc.aiPackageDone = false;
    npc.hasFollowTarget = false;
    npc.hasPackageGoal = false;
    npc.activateRef.clear();
    npc.followRef.clear();
    if (package.type == EsmAiPackage::Type::Follow || package.type == EsmAiPackage::Type::Escort) {
        if (!package.targetEditorId.empty())
            npc.followRef = package.targetEditorId;
    } else if (package.type == EsmAiPackage::Type::Activate) {
        if (!package.targetEditorId.empty())
            npc.activateRef = package.targetEditorId;
    } else if (package.type == EsmAiPackage::Type::Travel) {
        if (package.position.x != 0.0f || package.position.y != 0.0f || package.position.z != 0.0f) {
            npc.packageGoal = GameToEnginePoint(package.position);
            npc.hasPackageGoal = true;
            if (npc.hasAgent)
                npc.agent.SetTravelGoal(npc.packageGoal);
        }
    }
}

void GameSession::Impl::UpdateRestock()
{
    for (auto &entry : merchantStocks) {
        auto dayIt = merchantRestockDay.find(entry.first);
        if (dayIt == merchantRestockDay.end()) {
            merchantRestockDay[entry.first] = gameDay;
            continue;
        }
        if (gameDay - dayIt->second < GameSession::kRestockDays)
            continue;
        const auto initial = merchantInitialStocks.find(entry.first);
        if (initial != merchantInitialStocks.end())
            entry.second = initial->second;
        const auto initialGold = merchantInitialGold.find(entry.first);
        if (initialGold != merchantInitialGold.end())
            merchantGold[entry.first] = initialGold->second;
        dayIt->second = gameDay;
    }
    for (auto it = containerOpenDay.begin(); it != containerOpenDay.end();) {
        if (gameDay - it->second >= GameSession::kRestockDays) {
            containerContents.erase(it->first);
            openedContainers.erase(it->first);
            it = containerOpenDay.erase(it);
        } else {
            ++it;
        }
    }
}

void GameSession::Impl::AdvanceVampirismDays(float days)
{
    if (!(days > 0.0f) || isVampire || vampirismDays <= 0.0f)
        return;
    vampirismDays += days;
    if (vampirismDays >= 3.0f) {
        isVampire = true;
        vampirismDays = 0.0f;
        vampireStage = 1;
        vampireLastDay = gameDay;
        if (owner != nullptr)
            owner->ShowMessage("You have become a vampire. Feed to keep your bloodlust in check.");
    }
}

void GameSession::Impl::UpdateVampireAndHazards(float deltaSeconds)
{
    if (world == nullptr || !world->player.IsValid() || stats.dead) {
        airborne = false;
        breathRemaining = GameSession::kBreathSeconds;
        return;
    }
    const CharacterState st = world->physics.GetCharacterState(world->player);
    // Incubation and daily vampire stage progression.
    AdvanceVampirismDays(deltaSeconds * timeScale / 86400.0f);
    if (isVampire) {
        if (gameDay > vampireLastDay) {
            vampireLastDay = gameDay;
            vampireStage = std::min(4, std::max(1, vampireStage + 1));
        }
        if (world->cell.exterior && !fastScriptTimers && gameHour >= 6.0f && gameHour < 19.0f && deltaSeconds > 0.0f) {
            const float sunDamage = 0.5f * static_cast<float>(std::max(1, vampireStage)) * deltaSeconds;
            stats.health = std::max(0.0f, stats.health - sunDamage);
            if (stats.health <= 0.0f && !stats.dead) {
                stats.dead = true;
                dialogue = DialogueState{};
                if (owner != nullptr)
                    owner->ShowMessage("You have died");
            }
        }
    }
    // Drowning: breath depletes while the head is under water unless WaterBreathing is active.
    const bool underWater = world->cell.exterior && world->hasWater &&
                            (st.position.y + 1.5f * playerScale < world->waterLevel);
    if (underWater) {
        if (RpgSystem::HasEffect(rpg, RpgEffect::WaterBreathing) ||
            RpgSystem::HasEffect(rpg, RpgEffect::WaterWalking) || RpgSystem::HasEffect(rpg, RpgEffect::Levitate)) {
            breathRemaining = GameSession::kBreathSeconds;
            drownWarned = false;
        } else {
            breathRemaining -= deltaSeconds;
            if (breathRemaining <= 0.0f) {
                breathRemaining = 0.0f;
                if (!drownWarned) {
                    drownWarned = true;
                    if (owner != nullptr)
                        owner->ShowMessage("You are drowning!");
                }
                stats.health = std::max(0.0f, stats.health - 5.0f * deltaSeconds);
                if (stats.health <= 0.0f && !stats.dead) {
                    stats.dead = true;
                    dialogue = DialogueState{};
                }
            }
        }
    } else {
        breathRemaining = GameSession::kBreathSeconds;
        drownWarned = false;
    }
    // Fall damage on landing, reduced by Acrobatics and SlowFall.
    // Also recover the player if they fall through a floor/terrain seam into the void.
    if (!st.onGround) {
        if (!airborne) {
            airborne = true;
            fallPeakY = st.position.y;
        } else {
            fallPeakY = std::max(fallPeakY, st.position.y);
        }
        if (hasSafePlayerPos && (lastSafePlayerPos.y - st.position.y) > 45.0f &&
            (!world->hasWater || st.position.y < world->waterLevel - 20.0f)) {
            const Vec3 recover{lastSafePlayerPos.x, lastSafePlayerPos.y + 0.5f, lastSafePlayerPos.z};
            world->physics.SetCharacterPosition(world->player, recover);
            airborne = false;
            fallPeakY = recover.y;
            if (owner != nullptr)
                owner->ShowMessage("Recovered from terrain seam");
        }
    } else if (airborne) {
        airborne = false;
        lastSafePlayerPos = st.position;
        hasSafePlayerPos = true;
        const float fallen = fallPeakY - st.position.y;
        if (fallen > 3.0f) {
            float damage = (fallen - 3.0f) * 6.0f;
            const float acrobatics = rpgRules ? RpgSystem::EffectiveSkill(rpg, RpgSkillAcrobatics) : 5.0f;
            damage *= 1.0f - std::clamp(acrobatics / 200.0f, 0.0f, 0.75f);
            damage *= 1.0f - std::clamp(RpgSystem::ActiveEffectMagnitude(rpg, RpgEffect::SlowFall) / 100.0f, 0.0f, 1.0f);
            if (damage >= 0.5f) {
                ApplyPlayerDamage(damage);
                if (owner != nullptr)
                    owner->ShowMessage("You took " + std::to_string(static_cast<int>(damage)) + " falling damage");
            }
        }
        fallPeakY = st.position.y;
    } else {
        lastSafePlayerPos = st.position;
        hasSafePlayerPos = true;
        fallPeakY = st.position.y;
    }
    if (rpgRules && deltaSeconds > 0.0f && !stats.dead) {
        if (!RpgSystem::HasEffect(rpg, RpgEffect::StuntedMagicka)) {
            const float willpower = RpgSystem::EffectiveAttribute(rpg, RpgAttrWillpower);
            const float regen = (0.5f + willpower * 0.02f) * deltaSeconds;
            stats.magicka = std::min(stats.maxMagicka, stats.magicka + regen);
        }
    }
}

bool GameSession::Impl::FindDoorTarget(const std::string &doorRefEditorId, std::string &targetCell, Vec3 &targetPos,
                                       float &targetYaw, bool &targetExterior, int32_t &targetGridX,
                                       int32_t &targetGridY, std::string *error) const
{
    targetExterior = false;
    targetGridX = 0;
    targetGridY = 0;
    if (!world)
        return Fail(error, "no world loaded");
    const EsmCell *cell = ActiveEsmCell();
    if (cell == nullptr)
        return Fail(error, "current cell '" + cellEditorId + "' not found");
    const EsmRef *door = FindActiveRef(doorRefEditorId);
    if (door == nullptr && world->cell.exterior) {
        uint32_t syntheticFormId = 0;
        const bool byFormId = ParseSyntheticRefFormId(doorRefEditorId, syntheticFormId);
        for (const StreamedCell &sc : world->streamedCells) {
            const EsmCell *nc = world->esm.FindExteriorCell(world->exteriorWorldspaceFormId, sc.gridX, sc.gridY);
            if (nc == nullptr)
                continue;
            for (const EsmRef &ref : nc->refs) {
                if (byFormId ? (ref.formId == syntheticFormId) : (ref.editorId == doorRefEditorId)) {
                    door = &ref;
                    break;
                }
            }
            if (door != nullptr)
                break;
        }
    }
    if (door == nullptr)
        return Fail(error, "door REFR '" + doorRefEditorId + "' not found in cell '" + cellEditorId + "'");
    if (!door->hasXtel)
        return Fail(error, "door REFR '" + doorRefEditorId + "' has no XTEL teleport data");
    const uint32_t targetDoorForm = door->xtelDoorRef;
    const Vec3 targetGamePos = door->xtelPosition;
    const Vec3 targetGameRot = door->xtelRotation;
    if (!door->xtelCellEditorId.empty()) {
        // TES3 DNAM names the destination cell directly.
        targetCell = door->xtelCellEditorId;
        targetPos = GameToEnginePoint(targetGamePos);
        targetYaw = targetGameRot.z;
        return true;
    }
    if (door->xtelDoorRef == 0) {
        // TES3 exterior destination: DODT carries world coordinates.
        const float cellUnits = CellUnitsForEsm(world->esm);
        const int32_t gx = static_cast<int32_t>(std::floor(door->xtelPosition.x / cellUnits));
        const int32_t gy = static_cast<int32_t>(std::floor(door->xtelPosition.y / cellUnits));
        const EsmCell *candidate = world->esm.FindExteriorCell(gx, gy);
        if (candidate == nullptr && world->esm.FindLandRef(gx, gy) == nullptr)
            return Fail(error, "TES3 door REFR '" + doorRefEditorId + "' targets exterior cell (" +
                                   std::to_string(gx) + "," + std::to_string(gy) + ") not found in plugin");
        targetCell = candidate != nullptr ? candidate->editorId
                                          : "Cell_" + std::to_string(gx) + "_" + std::to_string(gy);
        targetPos = GameToEnginePoint(targetGamePos);
        targetYaw = targetGameRot.z;
        targetExterior = true;
        targetGridX = gx;
        targetGridY = gy;
        return true;
    }
    for (const EsmCell &candidate : world->esm.cells) {
        for (const EsmRef &ref : candidate.refs) {
            if (ref.formId == targetDoorForm) {
                targetCell = candidate.editorId;
                targetPos = GameToEnginePoint(targetGamePos);
                targetYaw = targetGameRot.z;
                if (!candidate.IsInterior()) {
                    targetExterior = true;
                    targetGridX = candidate.gridX;
                    targetGridY = candidate.gridY;
                }
                return true;
            }
        }
    }
    return Fail(error, "XTEL target door form " + std::to_string(targetDoorForm) + " not found in plugin");
}

GameSession::GameSession() : mImpl(std::make_unique<Impl>()) { mImpl->owner = this; }
GameSession::~GameSession() = default;

bool GameSession::Initialize(const std::string &gameJsonPath, std::string *error, const std::string &cellOverride,
                             const GameWorldLoadOptions *loadOptions)
{
    if (error != nullptr)
        error->clear();
    mImpl = std::make_unique<Impl>();
    mImpl->owner = this;
    mImpl->gameJsonPath = gameJsonPath;
    if (loadOptions != nullptr)
        mImpl->loadOptions = *loadOptions;
    if (!mImpl->LoadCell(cellOverride, error)) {
        mImpl = std::make_unique<Impl>();
        mImpl->owner = this;
        return false;
    }
    mImpl->loadOptions.hasSpawn = false; // PIE spawn applies to the initial loaded cell only
    mImpl->genre = ParseGenreMode(mImpl->world->manifest.genre);
    mImpl->stats = PlayerStats{};
    mImpl->magazineSize = kDefaultMagazineSize;
    mImpl->magazineAmmo = kDefaultMagazineSize;
    mImpl->InitRpgForWorld();
    mImpl->SeedObScriptsForLoadedWorld();
    return true;
}

bool GameSession::IsInitialized() const { return mImpl && mImpl->world != nullptr; }

GameWorld &GameSession::World() { return *mImpl->world; }
const GameWorld &GameSession::World() const { return *mImpl->world; }

GenreMode GameSession::Genre() const { return mImpl->genre; }
const std::string &GameSession::CellEditorId() const { return mImpl->cellEditorId; }
uint64_t GameSession::WorldRevision() const { return mImpl->worldRevision; }

Vec3 GameSession::PlayerPosition() const
{
    if (!mImpl->world || !mImpl->world->player.IsValid())
        return {};
    return mImpl->world->physics.GetCharacterState(mImpl->world->player).position;
}

void GameSession::SetPlayerPosition(Vec3 position)
{
    if (!mImpl->world || !mImpl->world->player.IsValid() || !FiniteVec(position))
        return;
    mImpl->world->physics.SetCharacterPosition(mImpl->world->player, position);
}

void GameSession::SetPlayerAim(float yaw, float pitch)
{
    if (!Finite(yaw) || !Finite(pitch))
        return;
    mImpl->yaw = yaw;
    mImpl->pitch = std::max(-1.5f, std::min(1.5f, pitch));
}

float GameSession::PlayerYaw() const { return mImpl->yaw; }
float GameSession::PlayerPitch() const { return mImpl->pitch; }
bool GameSession::IsSwimming() const { return mImpl && mImpl->swimming; }

bool GameSession::InCombat() const
{
    if (!mImpl || mImpl->stats.dead)
        return false;
    const Vec3 pos = PlayerPosition();
    for (const NpcEntry &npc : mImpl->npcs) {
        if (!npc.alive || !npc.hostile)
            continue;
        const Vec3 npcPos = NpcPosition(npc);
        const float dx = npcPos.x - pos.x;
        const float dz = npcPos.z - pos.z;
        const float dy = npcPos.y - pos.y;
        if (dx * dx + dz * dz + dy * dy <= 30.0f * 30.0f)
            return true;
    }
    return false;
}

bool GameSession::IsNavMeshBaked() const { return mImpl && mImpl->navMesh.IsBaked(); }

Vec3 GameSession::AimDirection() const { return ForwardFromYawPitch(mImpl->yaw, mImpl->pitch); }

PlayerStats &GameSession::Stats() { return mImpl->stats; }
const PlayerStats &GameSession::Stats() const { return mImpl->stats; }

bool GameSession::ModifyHealth(float delta)
{
    if (!Finite(delta))
        return false;
    mImpl->stats.health = std::max(0.0f, std::min(mImpl->stats.maxHealth, mImpl->stats.health + delta));
    mImpl->stats.dead = mImpl->stats.health <= 0.0f;
    return !mImpl->stats.dead;
}

int GameSession::XpForNextLevel() const { return 100 * std::max(1, mImpl->stats.level); }

void GameSession::AddXp(int amount)
{
    if (amount <= 0)
        return;
    mImpl->stats.xp += amount;
    if (mImpl->rpgRules) {
        // Unified Morrowind progression: kills grant XP bookkeeping, but levels come from
        // skill-use levelProgress + Rest (ApplyLevelUp) rather than flat XP thresholds.
        mImpl->rpg.level = mImpl->stats.level;
        return;
    }
    while (mImpl->stats.xp >= XpForNextLevel()) {
        mImpl->stats.xp -= XpForNextLevel();
        ++mImpl->stats.level;
        mImpl->stats.maxHealth += 10.0f;
        mImpl->stats.maxMagicka += 5.0f;
        mImpl->stats.maxStamina += 10.0f;
        mImpl->stats.health = mImpl->stats.maxHealth;
        mImpl->stats.magicka = mImpl->stats.maxMagicka;
        mImpl->stats.stamina = mImpl->stats.maxStamina;
        mImpl->stats.dead = false;
        ShowMessage("Level up! Level " + std::to_string(mImpl->stats.level));
    }
    mImpl->rpg.level = mImpl->stats.level;
}

bool GameSession::IsRpgRulesEnabled() const { return mImpl && mImpl->rpgRules; }

RpgCharacter &GameSession::Character() { return mImpl->rpg; }
const RpgCharacter &GameSession::Character() const { return mImpl->rpg; }

RpgDerivedStats GameSession::DerivedStats() const { return RpgSystem::Derive(mImpl->rpg); }

void GameSession::SetPlayerIdentity(const std::string &raceId, const std::string &classId, bool female,
                                    const std::string &factionId, int factionRank, const std::string &birthSignId)
{
    if (!IsInitialized())
        return;
    if (mImpl->rpgRules && mImpl->world != nullptr)
        RpgSystem::InitCharacter(mImpl->rpg, mImpl->world->esm, raceId, classId, female);
    else {
        mImpl->rpg = RpgCharacter{};
        mImpl->rpg.raceId = raceId.empty() ? "Imperial" : raceId;
        mImpl->rpg.classId = classId.empty() ? "Acrobat" : classId;
        mImpl->rpg.female = female;
    }
    mImpl->rpg.factionId = factionId;
    mImpl->rpg.factionRank = std::max(0, factionRank);
    mImpl->rpg.birthSignId = birthSignId;
    if (!birthSignId.empty() && mImpl->world != nullptr) {
        const EsmObject *sign = mImpl->world->esm.FindObjectByEditorId(birthSignId);
        if (sign != nullptr && sign->type == "BSGN")
            mImpl->rpg.birthSignId = sign->editorId;
        else
            mImpl->rpg.birthSignId.clear();
    }
    mImpl->rpg.level = std::max(1, mImpl->stats.level);
    mImpl->SyncIdentityAbilities();
    mImpl->SyncConstantEnchantments();
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(true);
    mImpl->RefreshSpellbook();
    mImpl->PickDefaultSpell();
}

bool GameSession::SetBirthSign(const std::string &birthSignId)
{
    if (!IsInitialized() || mImpl->world == nullptr)
        return false;
    if (birthSignId.empty()) {
        mImpl->rpg.birthSignId.clear();
        mImpl->SyncIdentityAbilities();
        mImpl->SyncDerivedStats(false);
        mImpl->RefreshSpellbook();
        mImpl->PickDefaultSpell();
        return true;
    }
    const EsmObject *sign = mImpl->world->esm.FindObjectByEditorId(birthSignId);
    if (sign == nullptr || sign->type != "BSGN")
        return false;
    mImpl->rpg.birthSignId = sign->editorId;
    mImpl->SyncIdentityAbilities();
    mImpl->SyncDerivedStats(false);
    mImpl->RefreshSpellbook();
    mImpl->PickDefaultSpell();
    return true;
}

bool GameSession::LearnSpell(const std::string &spellId)
{
    if (!IsInitialized() || mImpl->world == nullptr || spellId.empty())
        return false;
    const EsmObject *spell = mImpl->world->esm.FindObjectByEditorId(spellId);
    if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present || spell->spell.effects.empty())
        return false;
    if (spell->spell.type != 0 && spell->spell.type != 5)
        return false;
    for (const std::string &known : mImpl->learnedSpells) {
        if (LowerAscii(known) == LowerAscii(spell->editorId)) {
            mImpl->RefreshSpellbook();
            return true;
        }
    }
    mImpl->learnedSpells.push_back(spell->editorId);
    mImpl->RefreshSpellbook();
    if (mImpl->activeSpellId.empty())
        mImpl->PickDefaultSpell();
    ShowMessage("Learned spell: " + (spell->fullName.empty() ? spell->editorId : spell->fullName));
    return true;
}

bool GameSession::AddSkillUse(int skillIndex, float amount)
{
    if (!IsInitialized())
        return false;
    const int before = skillIndex >= 0 && skillIndex < kRpgSkillCount
                           ? static_cast<int>(mImpl->rpg.skills[skillIndex])
                           : 0;
    const int gained = mImpl->AddSkillUseInternal(skillIndex, amount);
    if (gained > 0) {
        ShowMessage(std::string("Skill up: ") + RpgSystem::SkillName(skillIndex) + " " +
                    std::to_string(static_cast<int>(mImpl->rpg.skills[skillIndex])));
    }
    return gained > 0 || (skillIndex >= 0 && skillIndex < kRpgSkillCount &&
                          static_cast<int>(mImpl->rpg.skills[skillIndex]) > before);
}

bool GameSession::LevelUpReady() const { return mImpl && RpgSystem::LevelUpReady(mImpl->rpg); }
int GameSession::LevelUpProgress() const { return mImpl ? mImpl->rpg.levelProgress : 0; }

const std::vector<std::string> &GameSession::Spellbook() const { return mImpl->spellbook; }
const std::string &GameSession::ActiveSpellId() const { return mImpl->activeSpellId; }

bool GameSession::SelectSpell(const std::string &spellId)
{
    if (spellId.empty())
        return false;
    const std::string wanted = LowerAscii(spellId);
    for (const std::string &id : mImpl->spellbook) {
        if (LowerAscii(id) == wanted) {
            mImpl->activeSpellId = id;
            return true;
        }
    }
    return false;
}

bool GameSession::SelectSpellByIndex(size_t index)
{
    if (index >= mImpl->spellbook.size())
        return false;
    mImpl->activeSpellId = mImpl->spellbook[index];
    return true;
}

bool GameSession::CycleSpell(int direction)
{
    if (mImpl->spellbook.empty())
        return false;
    size_t current = 0;
    for (size_t i = 0; i < mImpl->spellbook.size(); ++i) {
        if (LowerAscii(mImpl->spellbook[i]) == LowerAscii(mImpl->activeSpellId)) {
            current = i;
            break;
        }
    }
    const int count = static_cast<int>(mImpl->spellbook.size());
    int next = static_cast<int>(current) + (direction >= 0 ? 1 : -1);
    next = ((next % count) + count) % count;
    mImpl->activeSpellId = mImpl->spellbook[static_cast<size_t>(next)];
    return true;
}

namespace {

const char *SummonCreatureEditorId(int effectIndex)
{
    switch (effectIndex) {
    case 102: return "scamp_summon";
    case 103: return "clannfear_summon";
    case 104: return "daedroth_summon";
    case 105: return "dremora_summon";
    case 106: return "ancestor_ghost_summon";
    case 107: return "skeleton_summon";
    case 108: return "bonewalker_summon";
    case 109: return "Bonewalker_Greater_summ";
    case 110: return "bonelord_summon";
    case 111: return "winged twilight_summon";
    case 112: return "hunger_summon";
    case 113: return "golden saint_summon";
    case 114: return "atronach_flame_summon";
    case 115: return "atronach_frost_summon";
    case 116: return "atronach_storm_summon";
    default: return nullptr;
    }
}

} // namespace

bool GameSession::CastActiveSpell(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (mImpl->stats.dead)
        return Fail(error, "cannot cast while dead");
    if (mImpl->isWerewolf)
        return Fail(error, "werewolves cannot cast spells");
    const EsmObject *spell = mImpl->ActiveSpellObject();
    if (spell == nullptr)
        return Fail(error, "no active spell selected");
    if (mImpl->rpgRules && RpgSystem::HasEffect(mImpl->rpg, RpgEffect::Silence))
        return Fail(error, "you are silenced");
    const std::string powerKey = LowerAscii(spell->editorId);
    const bool isPower = spell->spell.type == 5;
    if (isPower && mImpl->usedPowers.count(powerKey) != 0)
        return Fail(error, "power already used today; rest to recover");
    const float cost = RpgSystem::SpellCost(*spell);
    if (mImpl->stats.magicka + 1.0e-4f < cost)
        return Fail(error, "not enough magicka");
    if (mImpl->rpgRules && spell->spell.type == 0 && (spell->spell.flags & 4) == 0) {
        const float chance = mImpl->SpellCastChance(*spell);
        if (chance < 100.0f) {
            mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
            const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
            if (roll >= static_cast<int>(chance)) {
                mImpl->stats.magicka = std::max(0.0f, mImpl->stats.magicka - cost);
                mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 6.0f);
                ShowMessage("Spell failed");
                return Fail(error, "spell failed");
            }
        }
    }
    bool applied = false;
    std::vector<EsmSpellEffect> selfEffects;
    std::vector<EsmSpellEffect> npcEffectsBase;
    for (const EsmSpellEffect &fx : spell->spell.effects) {
        // Spell range: 0 = on self, 1 = on touch, 2 = on target. Direct damage in
        // legacy range-0 custom spells is resolved like a targeted/touch attack.
        if (fx.range == 0 && !IsDirectDamageSpellEffect(fx.effectIndex))
            selfEffects.push_back(fx);
        else
            npcEffectsBase.push_back(fx);
    }
    bool hasSoulTrap = false;
    for (const EsmSpellEffect &effect : spell->spell.effects) {
        if (effect.effectIndex == RpgEffect::Soultrap)
            hasSoulTrap = true;
    }

    // Resolve crosshair target(s) before spending magicka so a wall or empty air
    // returns a clear failure instead of silently charging the player.
    std::vector<size_t> targetIndices;
    if (!npcEffectsBase.empty() || hasSoulTrap) {
        int maxRangeType = 0;
        int maxAreaRaw = 0;
        for (const EsmSpellEffect &fx : npcEffectsBase) {
            maxRangeType = std::max(maxRangeType, static_cast<int>(fx.range));
            maxAreaRaw = std::max(maxAreaRaw, static_cast<int>(fx.area));
        }
        const Vec3 eye = Add(PlayerPosition(), {0.0f, kEyeHeight * mImpl->playerScale, 0.0f});
        const Vec3 aimDir = Normalize(ForwardFromYawPitch(mImpl->yaw, mImpl->pitch));
        const float maxDist = (maxRangeType == 1) ? 2.8f : 25.0f;
        const float minCos = maxRangeType >= 2 ? 0.965f : (maxRangeType == 1 ? 0.25f : 0.45f);
        size_t best = mImpl->npcs.size();
        float bestScore = -2.0f;
        for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
            const NpcEntry &cand = mImpl->npcs[i];
            if (!cand.alive || cand.disabled || cand.movedAway)
                continue;
            const Vec3 pos = NpcPosition(cand);
            const Vec3 center{pos.x, pos.y + 1.05f, pos.z};
            const Vec3 delta = Sub(center, eye);
            const float dist = Length(delta);
            if (dist > maxDist)
                continue;
            if (dist > 1.0e-4f) {
                const float cosA = (delta.x * aimDir.x + delta.y * aimDir.y + delta.z * aimDir.z) / dist;
                if (cosA < minCos)
                    continue;
                if (!mImpl->HasClearLineToNpc(eye, center, i))
                    continue;
                const float score = cosA - dist * 0.002f;
                if (best == mImpl->npcs.size() || score > bestScore) {
                    best = i;
                    bestScore = score;
                }
            }
        }
        if (best < mImpl->npcs.size()) {
            targetIndices.push_back(best);
            const float areaMeters = static_cast<float>(std::max(0, maxAreaRaw)) * 0.3048f;
            if (areaMeters > 0.0f) {
                const Vec3 impact = NpcPosition(mImpl->npcs[best]);
                for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
                    if (i == best)
                        continue;
                    const NpcEntry &cand = mImpl->npcs[i];
                    if (!cand.alive || cand.disabled || cand.movedAway)
                        continue;
                    if (Length(Sub(NpcPosition(cand), impact)) <= areaMeters + 0.35f)
                        targetIndices.push_back(i);
                }
            }
        }
        if (targetIndices.empty()) {
            if (selfEffects.empty())
                return Fail(error, "no target in range and line of sight");
            ShowMessage("Spell had no target");
        }
    }
    mImpl->stats.magicka = std::max(0.0f, mImpl->stats.magicka - cost);
    mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 6.0f);
    if (isPower)
        mImpl->usedPowers.insert(powerKey);
    RpgVitals vitals = mImpl->ReadVitals();
    float targetDamage = 0.0f;
    if (!selfEffects.empty())
        applied = RpgSystem::CastEffects(mImpl->rpg, vitals, selfEffects, targetDamage);
    if (!spell->spell.effects.empty())
        applied = true;
    mImpl->WriteVitals(vitals);
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    mImpl->ApplyCuresFromEffects(selfEffects);
    (void)mImpl->HandleSelfUtilityEffects(selfEffects, error);
    mImpl->ApplyBoundItems(selfEffects);
    {
        const Vec3 castOrigin = PlayerPosition();
        VfxEvent burst;
        burst.kind = VfxEvent::Kind::SpellBurst;
        burst.r = 0.45f;
        burst.g = 0.72f;
        burst.b = 1.0f;
        for (const EsmSpellEffect &effect : spell->spell.effects) {
            if (effect.effectIndex == RpgEffect::FireDamage) {
                burst.r = 1.0f;
                burst.g = 0.45f;
                burst.b = 0.18f;
                break;
            }
            if (effect.effectIndex == RpgEffect::FrostDamage) {
                burst.r = 0.45f;
                burst.g = 0.88f;
                burst.b = 1.0f;
                break;
            }
            if (effect.effectIndex == RpgEffect::ShockDamage) {
                burst.r = 0.82f;
                burst.g = 0.55f;
                burst.b = 1.0f;
                break;
            }
            if (effect.effectIndex == RpgEffect::RestoreHealth) {
                burst.r = 0.42f;
                burst.g = 1.0f;
                burst.b = 0.55f;
                break;
            }
        }
        burst.position = {castOrigin.x + std::sin(mImpl->yaw) * 2.0f, castOrigin.y + 1.25f,
                          castOrigin.z - std::cos(mImpl->yaw) * 2.0f};
        burst.radius = 1.1f;
        mImpl->pendingVfx.push_back(burst);
        VfxEvent castFx = burst;
        castFx.kind = VfxEvent::Kind::SpellCast;
        castFx.position = {castOrigin.x + std::sin(mImpl->yaw) * 0.6f, castOrigin.y + 1.2f,
                           castOrigin.z - std::cos(mImpl->yaw) * 0.6f};
        castFx.radius = 0.45f;
        mImpl->pendingVfx.push_back(castFx);
        while (mImpl->pendingVfx.size() > 64)
            mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
    }
    for (size_t targetIndex : targetIndices) {
        if (targetIndex >= mImpl->npcs.size())
            continue;
        NpcEntry &spellTarget = mImpl->npcs[targetIndex];
        if (!spellTarget.alive)
            continue;
        if (hasSoulTrap) {
            if (spellTarget.soulValue > 0) {
                spellTarget.soulTrapped = true;
                spellTarget.soulTrapTimer = 10.0f;
                ShowMessage("Soultrap cast on " + spellTarget.name);
            } else {
                ShowMessage("Soultrap has no effect on humanoids");
            }
        }
        if (npcEffectsBase.empty())
            continue;
        const ScriptResistProfile resist = spellTarget.resist;
        std::vector<EsmSpellEffect> npcEffects;
        mImpl->ScaleEffectsForNpcResist(spellTarget, npcEffectsBase, npcEffects);
        if (npcEffects.empty())
            continue;
        bool reflected = false;
        bool absorbed = false;
        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
        const int reflectRoll = static_cast<int>((mImpl->rngState >> 16) % 100u);
        if (reflectRoll < static_cast<int>(std::clamp(resist.reflect, 0.0f, 100.0f))) {
            reflected = true;
        } else {
            mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
            const int absorbRoll = static_cast<int>((mImpl->rngState >> 16) % 100u);
            absorbed = absorbRoll < static_cast<int>(std::clamp(resist.absorb, 0.0f, 100.0f));
        }
        if (reflected) {
            ShowMessage(spellTarget.name + " reflected the spell!");
            RpgVitals reflectedVitals = mImpl->ReadVitals();
            float reflectedDamage = 0.0f;
            (void)RpgSystem::CastEffects(mImpl->rpg, reflectedVitals, npcEffects, reflectedDamage);
            mImpl->WriteVitals(reflectedVitals);
            mImpl->ApplyCuresFromEffects(npcEffects);
            if (reflectedDamage > 0.0f)
                mImpl->ApplyPlayerDamage(reflectedDamage);
        } else if (absorbed) {
            ShowMessage(spellTarget.name + " absorbed the spell.");
        } else {
            if (!spellTarget.hostile && !spellTarget.assaultReported) {
                spellTarget.assaultReported = true;
                if (mImpl->HasWitness(NpcPosition(spellTarget), 15.0f))
                    AddBounty(40, "assault");
            }
            const std::string targetName = spellTarget.name;
            mImpl->ApplySpellEffectsToNpc(spellTarget, npcEffects, spell->editorId);
            for (const EsmSpellEffect &fx : npcEffectsBase) {
                const float amount = RpgSystem::EffectMagnitude(fx) *
                                     static_cast<float>(std::max(1, fx.duration));
                if (fx.effectIndex == RpgEffect::AbsorbHealth)
                    mImpl->stats.health = std::min(mImpl->stats.maxHealth, mImpl->stats.health + amount);
                else if (fx.effectIndex == RpgEffect::AbsorbMagicka)
                    mImpl->stats.magicka = std::min(mImpl->stats.maxMagicka, mImpl->stats.magicka + amount);
                else if (fx.effectIndex == RpgEffect::AbsorbFatigue)
                    mImpl->stats.stamina = std::min(mImpl->stats.maxStamina, mImpl->stats.stamina + amount);
            }
            const bool defeated = targetIndex < mImpl->npcs.size() && !mImpl->npcs[targetIndex].alive;
            mImpl->hitMarkerTimer = 0.25f;
            if (defeated) {
                AddXp(kNpcXpReward);
                ShowMessage(targetName + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
                mImpl->SyncNpcSnapshots();
            }
        }
    }
    int summonsSpawned = 0;
    for (const EsmSpellEffect &effect : spell->spell.effects) {
        const char *creatureId = SummonCreatureEditorId(effect.effectIndex);
        if (creatureId == nullptr || mImpl->world == nullptr)
            continue;
        const EsmObject *creature = mImpl->world->esm.FindObjectByEditorId(creatureId);
        if (creature == nullptr || creature->type != "CREA")
            continue;
        const Vec3 origin = PlayerPosition();
        const Vec3 forward{std::sin(mImpl->yaw), 0.0f, -std::cos(mImpl->yaw)};
        const float side = (summonsSpawned % 2 == 0) ? 0.7f : -0.7f;
        const Vec3 spawnPos{origin.x + forward.x * 2.2f - forward.z * side, origin.y,
                            origin.z + forward.z * 2.2f + forward.x * side};
        if (mImpl->SpawnDynamicActor(*creature, spawnPos, false, true,
                                     std::max(1.0f, static_cast<float>(effect.duration))))
            ++summonsSpawned;
    }
    if (summonsSpawned > 0)
        ShowMessage("Summoned " + std::to_string(summonsSpawned) + " creature(s)");
    if (!spell->spell.effects.empty() && mImpl->rpgRules) {
        int school = -1;
        for (const EsmSpellEffect &effect : spell->spell.effects) {
            const EsmObject *mgef = mImpl->FindMagicEffect(effect.effectIndex);
            if (mgef != nullptr && mgef->type == "MGEF" && mgef->magicEffect.present) {
                school = mgef->magicEffect.school;
                break;
            }
        }
        if (school >= 0) {
            const int skillIndex = RpgSystem::MagicSchoolSkill(school);
            if (skillIndex >= 0)
                mImpl->AddSkillUseInternal(skillIndex, 0.25f);
        }
    }
    const std::string spellName = spell->fullName.empty() ? spell->editorId : spell->fullName;
    ShowMessage("Cast " + spellName + " (-" + std::to_string(static_cast<int>(cost)) + " magicka)");
    return applied;
}

const std::vector<RpgActiveEffect> &GameSession::ActiveEffects() const { return mImpl->rpg.activeEffects; }
bool GameSession::IsParalyzed() const { return mImpl && RpgSystem::IsParalyzed(mImpl->rpg); }
bool GameSession::IsLevitating() const { return mImpl && RpgSystem::LevitateMagnitude(mImpl->rpg) > 0.0f; }
float GameSession::LevitateMagnitude() const { return mImpl ? RpgSystem::LevitateMagnitude(mImpl->rpg) : 0.0f; }
bool GameSession::IsWerewolf() const { return mImpl && mImpl->isWerewolf; }
bool GameSession::PlayerForceRun() const { return mImpl && mImpl->playerForceRun; }
bool GameSession::MoonRed() const { return mImpl && mImpl->moonRed; }
float GameSession::PlayerScale() const { return mImpl ? mImpl->playerScale : 1.0f; }
float GameSession::PlayerRunSpeedMultiplier() const
{
    if (mImpl == nullptr)
        return 1.0f;
    return mImpl->isWerewolf ? std::max(0.1f, mImpl->GameSettingFloat("fWereWolfRunMult", 1.3f)) : 1.0f;
}
uint64_t GameSession::NavMeshBakeCount() const { return mImpl ? mImpl->navMeshBakeSerial : 0; }
int GameSession::CommonDiseaseCount() const { return mImpl ? mImpl->CountDiseaseSpells(3) : 0; }
int GameSession::BlightDiseaseCount() const { return mImpl ? mImpl->CountDiseaseSpells(2) : 0; }
bool GameSession::HasActiveEffect(int effectIndex) const
{
    return mImpl && RpgSystem::HasEffect(mImpl->rpg, effectIndex);
}
std::vector<std::string> GameSession::SummonedCreatures() const
{
    std::vector<std::string> out;
    if (!mImpl)
        return out;
    for (const RpgActiveEffect &fx : mImpl->rpg.activeEffects) {
        if (fx.remaining > 0.0f && fx.effectIndex >= RpgEffect::SummonScamp &&
            fx.effectIndex <= RpgEffect::SummonCreature05)
            out.push_back(fx.effectName);
    }
    return out;
}
bool GameSession::TryInfectFromNpcBase(const std::string &baseEditorId)
{
    return mImpl && mImpl->TryInfectFromNpcBaseInternal(baseEditorId);
}
bool GameSession::HasCorprus() const { return mImpl && mImpl->HasCorprusInternal(); }
bool GameSession::IsWaterWalking() const { return mImpl && RpgSystem::WaterWalking(mImpl->rpg); }
bool GameSession::IsWaterBreathing() const { return mImpl && RpgSystem::WaterBreathing(mImpl->rpg); }
float GameSession::ShieldMagnitude() const { return mImpl ? RpgSystem::ShieldMagnitude(mImpl->rpg) : 0.0f; }

bool GameSession::UsePotion(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (ItemCount(itemId) <= 0)
        return Fail(error, "potion '" + itemId + "' is not in inventory");
    if (const auto brewed = mImpl->customPotionEffects.find(itemId); brewed != mImpl->customPotionEffects.end()) {
        RpgVitals vitals = mImpl->ReadVitals();
        float ignoredTargetDamage = 0.0f;
        if (!RpgSystem::CastEffects(mImpl->rpg, vitals, brewed->second, ignoredTargetDamage))
            return Fail(error, "brewed potion '" + itemId + "' has no effects");
        mImpl->WriteVitals(vitals);
        if (mImpl->rpgRules)
            mImpl->SyncDerivedStats(false);
        mImpl->ApplyCuresFromEffects(brewed->second);
        RemoveItem(itemId, 1);
        const auto nameIt = mImpl->customItemNames.find(itemId);
        ShowMessage("Used " + (nameIt != mImpl->customItemNames.end() ? nameIt->second : itemId));
        return true;
    }
    const EsmObject *potion = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (potion == nullptr || potion->type != "ALCH")
        return Fail(error, "unknown potion '" + itemId + "'");
    if (ItemCount(potion->editorId) <= 0)
        return Fail(error, "potion '" + potion->editorId + "' is not in inventory");
    RpgVitals vitals = mImpl->ReadVitals();
    if (!RpgSystem::ApplyPotion(mImpl->rpg, vitals, *potion))
        return Fail(error, "potion '" + potion->editorId + "' has no effects");
    mImpl->WriteVitals(vitals);
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    mImpl->ApplyCuresFromEffects(potion->potion.effects);
    RemoveItem(potion->editorId, 1);
    const std::string potionName = potion->fullName.empty() ? potion->editorId : potion->fullName;
    ShowMessage("Used " + potionName);
    return true;
}

bool GameSession::Rest(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (mImpl->stats.dead)
        return Fail(error, "cannot rest while dead");
    const Vec3 restPos = PlayerPosition();
    for (const NpcEntry &npc : mImpl->npcs) {
        if (!npc.alive || !npc.hostile)
            continue;
        const Vec3 pos = NpcPosition(npc);
        const float dx = pos.x - restPos.x;
        const float dz = pos.z - restPos.z;
        if (dx * dx + dz * dz <= 25.0f * 25.0f)
            return Fail(error, "There are enemies nearby");
    }
    if (!mImpl->restEnabled)
        return Fail(error, "You cannot rest right now");
    bool nearBed = false;
    bool nearNpc = false;
    if (mImpl->world != nullptr) {
        for (const GameInstance &inst : mImpl->world->cell.instances) {
            if (inst.collected)
                continue;
            const float dx = inst.position.x - restPos.x;
            const float dz = inst.position.z - restPos.z;
            const float d2 = dx * dx + dz * dz;
            const std::string lowerBase = LowerAscii(inst.baseEditorId);
            const std::string lowerRef = LowerAscii(inst.refEditorId);
            if (d2 <= 2.5f * 2.5f && std::fabs(inst.position.y - restPos.y) <= 2.5f &&
                (lowerBase.find("bed") != std::string::npos || lowerRef.find("bed") != std::string::npos))
                nearBed = true;
        }
        if (mImpl->world->cell.exterior) {
            for (const NpcEntry &npc : mImpl->npcs) {
                if (!npc.alive || npc.disabled || npc.movedAway)
                    continue;
                if (Length(Sub(NpcPosition(npc), restPos)) <= 20.0f) {
                    nearNpc = true;
                    break;
                }
            }
        }
    }
    const bool exterior = mImpl->world != nullptr && mImpl->world->cell.exterior;
    if (exterior && nearNpc && !nearBed)
        return Fail(error, "You must find a bed to rest in town");
    if (exterior && !nearBed) {
        AdvanceGameHours(8.0f);
        mImpl->usedPowers.clear();
        ShowMessage("Waited 8 hours");
        return true;
    }
    AdvanceGameHours(8.0f);
    mImpl->usedPowers.clear();
    mImpl->stats.health = mImpl->stats.maxHealth;
    mImpl->stats.magicka = mImpl->stats.maxMagicka;
    mImpl->stats.stamina = mImpl->stats.maxStamina;
    mImpl->stats.dead = false;
    const bool ready = mImpl->rpgRules && RpgSystem::LevelUpReady(mImpl->rpg);
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    mImpl->stats.health = mImpl->stats.maxHealth;
    mImpl->stats.magicka = mImpl->stats.maxMagicka;
    mImpl->stats.stamina = mImpl->stats.maxStamina;
    mImpl->stats.dead = false;
    ShowMessage(ready ? "Rested. You are ready to level up (choose three attributes)." : "Rested");
    return true;
}

bool GameSession::TakeRestMenuRequest()
{
    if (!mImpl || !mImpl->restMenuRequested)
        return false;
    mImpl->restMenuRequested = false;
    return true;
}

bool GameSession::IsRestEnabled() const { return mImpl && mImpl->restEnabled; }
bool GameSession::PlayerMovementEnabled() const { return mImpl && mImpl->playerMovementEnabled; }
bool GameSession::PlayerFightingEnabled() const { return mImpl && mImpl->playerFightingEnabled; }
bool GameSession::PlayerMagicEnabled() const { return mImpl && mImpl->playerMagicEnabled; }
bool GameSession::PlayerLookingEnabled() const { return mImpl && mImpl->playerLookingEnabled; }

ChargenMenu GameSession::ActiveChargenMenu() const
{
    return mImpl ? mImpl->chargenMenu : ChargenMenu::None;
}

bool GameSession::InventoryMenuEnabled() const { return mImpl && mImpl->inventoryMenuEnabled; }
bool GameSession::MapMenuEnabled() const { return mImpl && mImpl->mapMenuEnabled; }
bool GameSession::MagicMenuEnabled() const { return mImpl && mImpl->magicMenuEnabled; }

const std::map<std::pair<int32_t, int32_t>, std::string> &GameSession::VisitedLocations() const
{
    static const std::map<std::pair<int32_t, int32_t>, std::string> kEmpty;
    return mImpl ? mImpl->visitedLocations : kEmpty;
}

std::vector<std::string> GameSession::ChargenMenuChoices() const
{
    std::vector<std::string> choices;
    if (!mImpl || !mImpl->world || mImpl->chargenMenu == ChargenMenu::None ||
        mImpl->chargenMenu == ChargenMenu::StatReview || mImpl->chargenMenu == ChargenMenu::Stats ||
        mImpl->chargenMenu == ChargenMenu::Name)
        return choices;
    const char *type = mImpl->chargenMenu == ChargenMenu::Race    ? "RACE"
                     : mImpl->chargenMenu == ChargenMenu::Class   ? "CLAS"
                                                                  : "BSGN";
    for (const EsmObject &obj : mImpl->world->esm.objects) {
        if (obj.type == type && !obj.editorId.empty())
            choices.push_back(obj.editorId);
    }
    std::sort(choices.begin(), choices.end(), [this](const std::string &a, const std::string &b) {
        const EsmObject *oa = mImpl->world->esm.FindObjectByEditorId(a);
        const EsmObject *ob = mImpl->world->esm.FindObjectByEditorId(b);
        const std::string la = oa != nullptr && !oa->fullName.empty() ? oa->fullName : a;
        const std::string lb = ob != nullptr && !ob->fullName.empty() ? ob->fullName : b;
        return la != lb ? la < lb : a < b;
    });
    return choices;
}

void GameSession::ConfirmChargenMenu(const std::string &choiceId)
{
    if (!IsInitialized() || mImpl->chargenMenu == ChargenMenu::None)
        return;
    const ChargenMenu menu = mImpl->chargenMenu;
    if (menu == ChargenMenu::Race || menu == ChargenMenu::Class || menu == ChargenMenu::Birthsign) {
        if (choiceId.empty()) {
            mImpl->chargenMenu = ChargenMenu::None;
            return;
        }
        const EsmObject *obj = mImpl->world->esm.FindObjectByEditorId(choiceId);
        const char *type = menu == ChargenMenu::Race    ? "RACE"
                         : menu == ChargenMenu::Class   ? "CLAS"
                                                        : "BSGN";
        if (obj == nullptr || obj->type != type)
            return;
        const RpgCharacter current = mImpl->rpg;
        const std::string race = menu == ChargenMenu::Race ? obj->editorId : current.raceId;
        const std::string cls = menu == ChargenMenu::Class ? obj->editorId : current.classId;
        const std::string sign = menu == ChargenMenu::Birthsign ? obj->editorId : current.birthSignId;
        SetPlayerIdentity(race, cls, current.female, current.factionId, current.factionRank, sign);
    }
    mImpl->chargenMenu = ChargenMenu::None;
}

float GameSession::SayTimeRemaining() const { return mImpl ? mImpl->sayRemaining : 0.0f; }
bool GameSession::MessageBoxOpen() const { return mImpl && mImpl->modalMessageOpen; }
const std::string &GameSession::MessageBoxText() const
{
    static const std::string empty;
    return mImpl ? mImpl->modalMessage : empty;
}
void GameSession::DismissMessageBox()
{
    if (mImpl)
        mImpl->modalMessageOpen = false;
}

void GameSession::SetUiMenuOpen(bool open)
{
    if (mImpl)
        mImpl->uiMenuOpen = open;
}

void GameSession::SetFastScriptTimers(bool fast)
{
    if (mImpl)
        mImpl->fastScriptTimers = fast;
}

bool GameSession::LoadPexScript(const std::string &scriptName, PexScript &out, std::string *error) const
{
    if (error != nullptr)
        error->clear();
    out = PexScript{};
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    std::string name = scriptName;
    for (char &ch : name) {
        if (ch == '\\')
            ch = '/';
    }
    while (!name.empty() && name.front() == '/')
        name.erase(name.begin());
    const std::string lowerPrefix = LowerAscii(name);
    if (lowerPrefix.rfind("scripts/", 0) == 0)
        name.erase(0, 8);
    else if (lowerPrefix.rfind("data/scripts/", 0) == 0)
        name.erase(0, 13);
    if (name.size() >= 4 && LowerAscii(name.substr(name.size() - 4)) == ".pex")
        name.erase(name.size() - 4);
    if (name.empty() || name.find("..") != std::string::npos)
        return Fail(error, "invalid PEX script name '" + scriptName + "'");

    std::error_code ec;
    const std::filesystem::path loosePath =
        std::filesystem::u8path(mImpl->world->manifest.dataDirPath) / "Scripts" / (name + ".pex");
    if (std::filesystem::is_regular_file(loosePath, ec)) {
        std::string parseError;
        if (!PexVm::ParseFile(loosePath.u8string(), out, parseError)) {
            if (error != nullptr)
                *error = loosePath.u8string() + ": " + parseError;
            return false;
        }
        return true;
    }
    const std::string archivePath = "scripts/" + name + ".pex";
    for (const BsaReader &archive : mImpl->world->bsaArchives) {
        std::vector<uint8_t> bytes;
        if (!archive.Extract(archivePath, bytes, nullptr))
            continue;
        std::string parseError;
        if (!PexVm::Parse(bytes.data(), bytes.size(), out, parseError)) {
            if (error != nullptr)
                *error = archive.Path() + ":" + archivePath + ": " + parseError;
            return false;
        }
        return true;
    }
    for (const Ba2Reader &archive : mImpl->world->ba2Archives) {
        std::vector<uint8_t> bytes;
        if (!archive.Extract(archivePath, bytes, nullptr))
            continue;
        std::string parseError;
        if (!PexVm::Parse(bytes.data(), bytes.size(), out, parseError)) {
            if (error != nullptr)
                *error = archive.Path() + ":" + archivePath + ": " + parseError;
            return false;
        }
        return true;
    }
    return Fail(error, "PEX script '" + scriptName + "' not found in loose Scripts or BSA/BA2 archives");
}

bool GameSession::ExecutePexScript(const std::string &scriptName, const std::string &functionName,
                                   const std::vector<PexValue> &args, PexExecutionResult *result,
                                   const std::string &stateName)
{
    if (!IsInitialized() || mImpl->world == nullptr) {
        if (result != nullptr) {
            *result = PexExecutionResult{};
            result->error = "game session is not initialized";
        }
        return false;
    }
    PexScript script;
    std::string error;
    if (!LoadPexScript(scriptName, script, &error)) {
        if (result != nullptr) {
            *result = PexExecutionResult{};
            result->error = error;
        }
        return false;
    }
    PexVm vm;
    if (!vm.LoadScript(std::move(script), &error)) {
        if (result != nullptr) {
            *result = PexExecutionResult{};
            result->error = error;
        }
        return false;
    }
    vm.SetHost(MakeGameSessionPexHost(*this));
    PexExecutionResult execution = vm.Execute(functionName, stateName, args);
    const bool ok = execution.ok;
    if (result != nullptr)
        *result = execution;
    return ok;
}

bool GameSession::ExecuteScriptSource(const std::string &source, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    MwScriptHost host;
    host.journal = [this](const std::string &id, int stage) {
        SetJournalStage(id, stage);
        return true;
    };
    host.addTopic = [this](const std::string &topic) {
        mImpl->AddKnownTopic(topic);
        return true;
    };
    host.messageBox = [this](const std::string &text) { mImpl->ShowModalMessage(text); };
    host.addItem = [this](const std::string &id, int count) { return AddItem(id, count); };
    host.removeItem = [this](const std::string &id, int count) { return RemoveItem(id, count); };
    host.getItemCount = [this](const std::string &id) { return ItemCount(id); };
    host.getJournalIndex = [this](const std::string &id) { return GetJournalStage(id); };
    host.menuMode = [this]() {
        return (mImpl->chargenMenu != ChargenMenu::None || mImpl->uiMenuOpen || mImpl->dialogue.active ||
                mImpl->modalMessageOpen)
                   ? 1
                   : 0;
    };
    host.setRefEnabled = [this](const std::string &ref, bool enabled) {
        if (ref.empty())
            return true;
        mImpl->SetRefEnabledInternal(ref, enabled);
        return true;
    };
    host.unlockRef = [this](const std::string &ref) {
        if (!ref.empty())
            mImpl->unlockedRefs.insert(ref);
        return true;
    };
    host.goodbye = [this]() {
        if (mImpl->dialogue.active)
            mImpl->dialogue.goodbye = true;
    };
    mImpl->ConfigureScriptHost(host);
    ++mImpl->scriptDepth;
    MwScriptResult result = MwScript::Execute(source, host);
    --mImpl->scriptDepth;
    mImpl->FlushPendingCellTravel();
    if (!result.ok && error != nullptr)
        *error = result.error;
    return result.ok;
}

bool GameSession::StartScript(const std::string &scriptId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    return mImpl->StartScriptInternal(scriptId, error);
}

bool GameSession::StartObjectScript(const std::string &refEditorId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmRef *ref = mImpl->FindActiveRef(refEditorId);
    if (ref == nullptr)
        return Fail(error, "unknown ref '" + refEditorId + "'");
    const EsmObject *base = nullptr;
    for (const GameInstance &inst : mImpl->world->cell.instances) {
        if (inst.refEditorId == refEditorId) {
            base = mImpl->world->esm.FindObjectByEditorId(inst.baseEditorId);
            break;
        }
    }
    if (base == nullptr)
        base = mImpl->world->esm.FindObject(ref->baseFormId);
    if (base == nullptr)
        return Fail(error, "ref '" + refEditorId + "' has no base object");
    if (base->scriptEditorId.empty())
        return Fail(error, "base object has no attached script");
    const EsmObject *script = mImpl->FindScriptObject(base->scriptEditorId);
    if (script == nullptr || !script->mwScript.present)
        return Fail(error, "unknown script '" + base->scriptEditorId + "'");
    const std::string canonical = script->editorId.empty() ? script->mwScript.id : script->editorId;
    mImpl->EnsureObjectScript(refEditorId, base->scriptEditorId);
    mImpl->RunObjectScript(refEditorId + "|" + LowerAscii(canonical));
    return true;
}

bool GameSession::StopScript(const std::string &scriptId)
{
    if (!IsInitialized())
        return false;
    bool stopped = mImpl->StopScriptInternal(scriptId);
    const std::string lower = LowerAscii(scriptId);
    for (auto it = mImpl->objectScripts.begin(); it != mImpl->objectScripts.end();) {
        if (it->second.scriptId == lower) {
            it = mImpl->objectScripts.erase(it);
            stopped = true;
        } else {
            ++it;
        }
    }
    return stopped;
}

bool GameSession::IsScriptActive(const std::string &scriptId) const
{
    if (!IsInitialized())
        return false;
    const std::string lower = LowerAscii(scriptId);
    if (mImpl->activeScripts.count(lower) != 0)
        return true;
    for (const auto &entry : mImpl->objectScripts) {
        if (entry.second.active && entry.second.scriptId == lower)
            return true;
    }
    return false;
}

std::string GameSession::TakePendingSound()
{
    if (!mImpl || mImpl->pendingSound.empty())
        return std::string();
    std::string sound = std::move(mImpl->pendingSound);
    mImpl->pendingSound.clear();
    return sound;
}

bool GameSession::TakePendingSoundEvent(SoundEvent &out)
{
    if (!mImpl || mImpl->pendingSoundEvents.empty())
        return false;
    const GameSession::Impl::PendingSoundEvent &front = mImpl->pendingSoundEvents.front();
    out.path = front.path;
    out.position = front.position;
    out.volume = front.volume;
    out.relative = front.relative;
    mImpl->pendingSoundEvents.erase(mImpl->pendingSoundEvents.begin());
    return true;
}

bool GameSession::TakePendingVfxEvent(VfxEvent &out)
{
    if (!mImpl || mImpl->pendingVfx.empty())
        return false;
    out = mImpl->pendingVfx.front();
    mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
    return true;
}

bool GameSession::IsRefDisabled(const std::string &refEditorId) const
{
    return mImpl && mImpl->disabledRefs.count(refEditorId) != 0;
}

bool GameSession::IsRefUnlocked(const std::string &refEditorId) const
{
    return mImpl && mImpl->unlockedRefs.count(refEditorId) != 0;
}

float GameSession::GameHour() const { return mImpl ? mImpl->gameHour : 0.0f; }
float GameSession::GameTimeScale() const { return mImpl ? mImpl->timeScale : 60.0f; }

void GameSession::SetGameHour(float hour)
{
    if (!mImpl || !std::isfinite(hour))
        return;
    mImpl->gameHour = NormalizeHour(hour);
    if (!mImpl->weatherManual)
        mImpl->RefreshWeatherFromRegion(false);
}

void GameSession::AdvanceGameHours(float hours)
{
    if (!mImpl || !std::isfinite(hours))
        return;
    const double total = static_cast<double>(mImpl->gameHour) + static_cast<double>(hours);
    const long long dayOffset = static_cast<long long>(std::floor(total / 24.0));
    if (dayOffset != 0) {
        mImpl->gameDay = std::max(0, mImpl->gameDay + static_cast<int>(dayOffset));
        mImpl->usedPowers.clear();
    }
    mImpl->gameHour = NormalizeHour(static_cast<float>(total));
    if (hours > 0.0f)
        mImpl->AdvanceVampirismDays(hours / 24.0f);
    if (!mImpl->weatherManual)
        mImpl->RefreshWeatherFromRegion(false);
}

WeatherType GameSession::CurrentWeather() const { return mImpl ? mImpl->weather : WeatherType::Clear; }

void GameSession::SetWeather(WeatherType weather)
{
    if (!mImpl)
        return;
    if (mImpl->weather != weather) {
        mImpl->previousWeather = mImpl->weather;
        mImpl->weatherTransition = 1.0f;
    }
    mImpl->weather = weather;
    mImpl->weatherManual = true;
}

RenderEnvironment GameSession::CurrentEnvironment() const
{
    auto unpackBgr = [](uint32_t packed) -> Vec3 {
        return {static_cast<float>(packed & 0xffu) / 255.0f,
                static_cast<float>((packed >> 8) & 0xffu) / 255.0f,
                static_cast<float>((packed >> 16) & 0xffu) / 255.0f};
    };
    auto sampleWthrColor = [&](const std::vector<uint32_t> &skyColors, size_t comp, float hour) -> Vec3 {
        const size_t base = comp * 4u;
        if (base + 3u >= skyColors.size())
            return {0.5f, 0.5f, 0.5f};
        const Vec3 cSunrise = unpackBgr(skyColors[base + 0u]);
        const Vec3 cDay = unpackBgr(skyColors[base + 1u]);
        const Vec3 cSunset = unpackBgr(skyColors[base + 2u]);
        const Vec3 cNight = unpackBgr(skyColors[base + 3u]);
        const float h = NormalizeHour(hour);
        if (h < 6.0f) return Mix(cNight, cSunrise, h / 6.0f);
        if (h < 12.0f) return Mix(cSunrise, cDay, (h - 6.0f) / 6.0f);
        if (h < 18.0f) return Mix(cDay, cSunset, (h - 12.0f) / 6.0f);
        return Mix(cSunset, cNight, (h - 18.0f) / 6.0f);
    };
    auto findWeatherObject = [&](WeatherType wt) -> const EsmObject * {
        if (!mImpl || !mImpl->world)
            return nullptr;
        const EsmPlugin *esmPtr = &mImpl->world->esm;
        if (!mImpl->weatherRecordCacheValid || mImpl->weatherRecordCacheEsm != esmPtr) {
            mImpl->weatherRecordCache.clear();
            mImpl->weatherRecordCacheEsm = esmPtr;
            mImpl->weatherRecordCacheValid = true;
            auto matchKind = [](const std::string &id, WeatherType type) -> bool {
                switch (type) {
                case WeatherType::Clear: return id.find("clear") != std::string::npos || id.find("pleasant") != std::string::npos;
                case WeatherType::Cloudy: return id.find("cloud") != std::string::npos;
                case WeatherType::Foggy: return id.find("fog") != std::string::npos;
                case WeatherType::Overcast: return id.find("overcast") != std::string::npos;
                case WeatherType::Rain: return id.find("rain") != std::string::npos;
                case WeatherType::Thunder: return id.find("thunder") != std::string::npos || id.find("storm") != std::string::npos;
                case WeatherType::Ashstorm: return id.find("ash") != std::string::npos || id.find("dust") != std::string::npos;
                case WeatherType::Snow: return id.find("snow") != std::string::npos;
                case WeatherType::Blizzard: return id.find("blizzard") != std::string::npos;
                }
                return false;
            };
            const WeatherType allTypes[] = {
                WeatherType::Clear, WeatherType::Cloudy, WeatherType::Foggy,
                WeatherType::Overcast, WeatherType::Rain, WeatherType::Thunder,
                WeatherType::Ashstorm, WeatherType::Snow, WeatherType::Blizzard,
            };
            for (const EsmObject &obj : esmPtr->objects) {
                if (obj.type != "WTHR" || !obj.weather.present || obj.weather.skyColors.size() < 36u)
                    continue;
                std::string id = obj.editorId;
                for (char &ch : id)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                for (WeatherType t : allTypes) {
                    const int key = static_cast<int>(t);
                    if (mImpl->weatherRecordCache.find(key) == mImpl->weatherRecordCache.end() && matchKind(id, t))
                        mImpl->weatherRecordCache.emplace(key, &obj);
                }
            }
        }
        const auto it = mImpl->weatherRecordCache.find(static_cast<int>(wt));
        return it != mImpl->weatherRecordCache.end() ? it->second : nullptr;
    };

    if (mImpl && mImpl->world && !mImpl->world->cell.exterior) {
        // Interior lighting: apply cell XCLL/AMBI when present, plus nearby LIGH fixtures.
        RenderEnvironment env = ComputeEnvironmentLighting(mImpl->gameHour, WeatherType::Clear);
        env.sunColor = Scale(env.sunColor, 0.30f);
        env.ambient = Add(Scale(env.ambient, 0.85f), {0.18f, 0.17f, 0.15f});
        env.fogColor = {0.025f, 0.023f, 0.028f};
        env.fogStart = 10.0f;
        env.fogEnd = 65.0f;
        const EsmCell *cell = mImpl->world->esm.FindCell(mImpl->world->cell.editorId);
        if (cell != nullptr && (cell->lighting.present || cell->lightingTemplateFormId != 0)) {
            EsmCellLighting lt = cell->lighting;
            if (cell->lightingTemplateFormId != 0) {
                const auto tmplIt = mImpl->world->esm.lightingTemplates.find(cell->lightingTemplateFormId);
                if (tmplIt != mImpl->world->esm.lightingTemplates.end()) {
                    const EsmCellLighting &tmpl = tmplIt->second;
                    if (!lt.present) {
                        lt = tmpl;
                    } else if (lt.hasInheritFlags) {
                        const uint32_t f = lt.inheritFlags;
                        if (f & 0x001u) lt.ambientColor = tmpl.ambientColor;
                        if (f & 0x002u) lt.directionalColor = tmpl.directionalColor;
                        if (f & 0x004u) lt.fogColor = tmpl.fogColor;
                        if (f & 0x008u) lt.fogNear = tmpl.fogNear;
                        if (f & 0x010u) lt.fogFar = tmpl.fogFar;
                        if (f & 0x020u) { lt.directionalRotXY = tmpl.directionalRotXY; lt.directionalRotZ = tmpl.directionalRotZ; }
                        if (f & 0x040u) lt.directionalFade = tmpl.directionalFade;
                        if (f & 0x080u) lt.fogClipDist = tmpl.fogClipDist;
                        if (f & 0x100u) { lt.fogPower = tmpl.fogPower; lt.fogMax = tmpl.fogMax; }
                        if (f & 0x200u) { lt.lightFadeStart = tmpl.lightFadeStart; lt.lightFadeEnd = tmpl.lightFadeEnd; }
                        const bool cellDalcZero =
                            !lt.hasDalc ||
                            (lt.dalcColors[0] == 0u && lt.dalcColors[1] == 0u && lt.dalcColors[2] == 0u &&
                             lt.dalcColors[3] == 0u && lt.dalcColors[4] == 0u && lt.dalcColors[5] == 0u);
                        if (tmpl.hasDalc && (((f & 0x001u) && cellDalcZero) || (f & 0x400u))) {
                            lt.hasDalc = true;
                            for (int di = 0; di < 6; ++di)
                                lt.dalcColors[di] = tmpl.dalcColors[di];
                            lt.dalcSpecular = tmpl.dalcSpecular;
                            lt.dalcFresnelPower = tmpl.dalcFresnelPower;
                        }
                    }
                }
            }
            const Vec3 amb = unpackBgr(lt.ambientColor);
            const Vec3 dir = unpackBgr(lt.directionalColor);
            const Vec3 fog = unpackBgr(lt.fogColor);
            const float ambPeak = std::max({amb.x, amb.y, amb.z});
            if (ambPeak > 0.01f)
                env.ambient = {std::max(0.14f, amb.x), std::max(0.14f, amb.y), std::max(0.14f, amb.z)};
            if (lt.hasDalc) {
                float dalcPeak = 0.0f;
                for (int di = 0; di < 6; ++di) {
                    const Vec3 c = unpackBgr(lt.dalcColors[di]);
                    env.dalcColors[di] = c;
                    dalcPeak = std::max({dalcPeak, c.x, c.y, c.z});
                }
                if (dalcPeak > 0.01f) {
                    env.hasDalc = true;
                    env.dalcSpecular = unpackBgr(lt.dalcSpecular);
                    env.dalcFresnelPower = lt.dalcFresnelPower > 0.0f ? lt.dalcFresnelPower : 1.0f;
                }
            }
            const float dirPeak = std::max({dir.x, dir.y, dir.z});
            if (dirPeak > 0.01f) {
                const float df = lt.hasInheritFlags ? lt.directionalFade : (lt.directionalFade > 0.0f ? lt.directionalFade : 1.0f);
                env.sunColor = Scale(dir, df);
            } else {
                // Interior explicitly specifies zero directional color: do not leak 30% outdoor sun.
                env.sunColor = {0.0f, 0.0f, 0.0f};
            }
            if (lt.fogColor != 0u)
                env.fogColor = fog;
            if (lt.directionalRotXY != 0 || lt.directionalRotZ != 0) {
                constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
                const float rxy = static_cast<float>(lt.directionalRotXY) * kDegToRad;
                const float rz = static_cast<float>(lt.directionalRotZ) * kDegToRad;
                env.sunDirection = Normalize({std::cos(rz) * std::cos(rxy), std::sin(rxy), std::sin(rz) * std::cos(rxy)});
            }
            const float unitScale = (mImpl->world->esm.format == EsmPlugin::Starfield)
                                        ? 1.0f
                                        : (mImpl->world->esm.format == EsmPlugin::Tes3 ? (1.0f / 64.0f) : (1.0f / 70.0f));
            if (lt.fogFar > 0.0f) {
                env.fogStart = std::max(0.0f, lt.fogNear * unitScale);
                env.fogEnd = std::max(35.0f, lt.fogFar * unitScale);
            } else if (cell->tes3FogDensity > 0.0f) {
                env.fogEnd = std::clamp(80.0f / cell->tes3FogDensity, 35.0f, 250.0f);
            }
        }
        env.skyZenith = env.fogColor;
        env.skyHorizon = env.fogColor;
        env.groundColor = {0.02f, 0.02f, 0.025f};
        env.waterColor = {0.02f, 0.03f, 0.04f};
        // Avoid double-lighting Starfield interiors whose DAT2 lights are already rendered as point lights.
        if (mImpl->world->esm.format != EsmPlugin::Starfield) {
            const Vec3 playerPos = PlayerPosition();
            float lightBoost = 0.0f;
            for (const GameInstance &inst : mImpl->world->cell.instances) {
                if (!mImpl->world->IsInActiveCell(inst) || inst.baseType != "LIGH" || inst.collected)
                    continue;
                const float dx = inst.position.x - playerPos.x;
                const float dy = inst.position.y - (playerPos.y + 1.2f);
                const float dz = inst.position.z - playerPos.z;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                lightBoost += std::max(0.0f, 1.0f - dist / 12.0f);
            }
            lightBoost = std::min(1.5f, lightBoost);
            env.ambient = Add(env.ambient, Scale({0.42f, 0.34f, 0.22f}, lightBoost));
            env.sunColor = Add(env.sunColor, Scale({0.35f, 0.30f, 0.22f}, lightBoost * 0.5f));
        }
        if (mImpl != nullptr) {
            const float nightEye = std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::NightEye));
            const float spellLight = std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Light));
            const float boost = std::min(0.6f, nightEye * 0.004f + spellLight * 0.006f);
            if (boost > 0.0f)
                env.ambient = Add(env.ambient, {boost, boost, boost * 0.95f});
        }
        env.moonRed = mImpl && mImpl->moonRed;
        return env;
    }
    RenderEnvironment env = ComputeEnvironmentLighting(mImpl ? mImpl->gameHour : 12.0f,
                                                      mImpl ? mImpl->weather : WeatherType::Clear);
    if (mImpl && mImpl->world) {
        const EsmObject *wobj = nullptr;
        const EsmObject *wthsObj = nullptr;
        if (mImpl->selectedWeatherFormId != 0) {
            const EsmObject *cand = mImpl->world->esm.FindObject(mImpl->selectedWeatherFormId);
            if (cand != nullptr && cand->type == "WTHR" && cand->weather.skyColors.size() >= 36u)
                wobj = cand;
            else if (cand != nullptr && cand->type == "WTHS" && cand->weatherSettings.present)
                wthsObj = cand;
        }
        if (wthsObj != nullptr) {
            auto applyWths = [&](const EsmWeatherSettingsData &ws) {
                auto validRgb = [](const float c[3]) {
                    return std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) &&
                           (c[0] > 0.001f || c[1] > 0.001f || c[2] > 0.001f);
                };
                if (ws.hasFogFar && validRgb(ws.fogFarColor)) {
                    env.fogColor = Mix(env.fogColor, {ws.fogFarColor[0], ws.fogFarColor[1], ws.fogFarColor[2]}, 0.65f);
                    env.skyHorizon = Mix(env.skyHorizon, {ws.fogFarColor[0], ws.fogFarColor[1], ws.fogFarColor[2]}, 0.55f);
                }
                if (ws.hasSunlightColor && validRgb(ws.sunlightColor))
                    env.sunColor = Mix(env.sunColor, {ws.sunlightColor[0], ws.sunlightColor[1], ws.sunlightColor[2]}, 0.60f);
                else if (ws.hasSunColor && validRgb(ws.sunColor))
                    env.sunColor = Mix(env.sunColor, {ws.sunColor[0], ws.sunColor[1], ws.sunColor[2]}, 0.60f);
            };
            const EsmWeatherSettingsData &ws = wthsObj->weatherSettings;
            uint32_t imgId = ws.imageSpaceFormId;
            uint32_t voliId = ws.volumetricLightingFormId;
            if (ws.isDiff && ws.parentFormId != 0) {
                if (const EsmObject *par = mImpl->world->esm.FindObject(ws.parentFormId);
                    par != nullptr && par->type == "WTHS" && par->weatherSettings.present) {
                    applyWths(par->weatherSettings);
                    if (imgId == 0) imgId = par->weatherSettings.imageSpaceFormId;
                    if (voliId == 0) voliId = par->weatherSettings.volumetricLightingFormId;
                }
            }
            applyWths(ws);
            if (imgId != 0) {
                if (const EsmObject *io = mImpl->world->esm.FindObject(imgId);
                    io != nullptr && io->type == "IMGS" && io->imageSpace.hasStarfieldSettings) {
                    const auto &im = io->imageSpace;
                    env.hasImageSpace = true;
                    env.imgSaturation = std::clamp(im.saturation, 0.0f, 2.5f);
                    env.imgBrightness = std::clamp(im.brightness, 0.25f, 2.5f);
                    env.imgContrast = std::clamp(im.contrast, 0.5f, 2.0f);
                    env.imgBloomScale = std::clamp(im.bloomScale, 0.0f, 1.5f);
                    if (im.hasTintColor) {
                        env.imgTintColor = {im.tintColorRgb[0], im.tintColorRgb[1], im.tintColorRgb[2]};
                        env.imgTintAmount = std::clamp(im.tintBlendAmount, 0.0f, 0.85f);
                    }
                }
            }
            if (voliId != 0) {
                if (const EsmObject *vo = mImpl->world->esm.FindObject(voliId);
                    vo != nullptr && vo->type == "VOLI" && vo->volumetricLighting.present) {
                    const auto &vl = vo->volumetricLighting;
                    env.hasVolumetricLighting = true;
                    env.voliFogDensity = std::max(vl.minFogDensity, vl.maxFogDensity);
                    env.voliAlbedo = {vl.albedo[0], vl.albedo[1], vl.albedo[2]};
                    env.voliAnisotropy = std::clamp(vl.anisotropy, -0.9f, 0.9f);
                }
            }
        }
        if (wobj == nullptr && wthsObj == nullptr)
            wobj = findWeatherObject(mImpl->weather);
        if (wobj != nullptr) {
            const auto &sc = wobj->weather.skyColors;
            const float h = mImpl->gameHour;
            env.skyZenith = Mix(env.skyZenith, sampleWthrColor(sc, 0u, h), 0.75f);
            env.fogColor = Mix(env.fogColor, sampleWthrColor(sc, 1u, h), 0.75f);
            env.ambient = Mix(env.ambient, sampleWthrColor(sc, 3u, h), 0.75f);
            env.sunColor = Mix(env.sunColor, sampleWthrColor(sc, 4u, h), 0.75f);
            env.skyHorizon = Mix(env.skyHorizon, sampleWthrColor(sc, 7u, h), 0.75f);
            if (sc.size() >= 60u)
                env.waterColor = Mix(env.waterColor, sampleWthrColor(sc, 14u, h), 0.75f);
        }
    }
    env.moonRed = mImpl && mImpl->moonRed;
    if (mImpl && mImpl->weatherTransition < 1.0f && mImpl->previousWeather != mImpl->weather) {
        const RenderEnvironment previous = ComputeEnvironmentLighting(mImpl->gameHour, mImpl->previousWeather);
        const float raw = std::max(0.0f, std::min(1.0f, mImpl->weatherTransition));
        const float t = raw * raw * (3.0f - 2.0f * raw);
        env.sunDirection = Mix(previous.sunDirection, env.sunDirection, t);
        env.sunColor = Mix(previous.sunColor, env.sunColor, t);
        env.ambient = Mix(previous.ambient, env.ambient, t);
        env.fogColor = Mix(previous.fogColor, env.fogColor, t);
        env.fogStart = previous.fogStart + (env.fogStart - previous.fogStart) * t;
        env.fogEnd = previous.fogEnd + (env.fogEnd - previous.fogEnd) * t;
        env.skyZenith = Mix(previous.skyZenith, env.skyZenith, t);
        env.skyHorizon = Mix(previous.skyHorizon, env.skyHorizon, t);
        env.groundColor = Mix(previous.groundColor, env.groundColor, t);
        env.waterColor = Mix(previous.waterColor, env.waterColor, t);
        env.weatherColor = Mix(previous.weatherColor, env.weatherColor, t);
        env.weatherIntensity = previous.weatherIntensity + (env.weatherIntensity - previous.weatherIntensity) * t;
        env.cloudCover = previous.cloudCover + (env.cloudCover - previous.cloudCover) * t;
        if (t < 0.5f)
            env.weatherKind = previous.weatherKind;
    }
    // Scale outdoor fog appropriately per Gamebryo/Creation Engine generation so
    // Morrowind keeps its classic close haze while newer/larger-world games stay clear.
    if (mImpl && mImpl->world) {
        const EsmPlugin::Format fmt = mImpl->world->esm.format;
        if (fmt == EsmPlugin::Starfield) {
            if (mImpl->weather == WeatherType::Clear || mImpl->weather == WeatherType::Cloudy) {
                env.fogStart = 220.0f;
                env.fogEnd = 420.0f;
            } else {
                env.fogStart *= 4.0f;
                env.fogEnd *= 4.0f;
            }
        } else if (fmt == EsmPlugin::Fallout4) {
            env.fogStart *= 3.0f;
            env.fogEnd *= 3.0f;
        } else if (EsmPlugin::IsTes4Family(fmt)) {
            env.fogStart *= 2.5f;
            env.fogEnd *= 2.5f;
        }
    }
    if (mImpl != nullptr) {
        const float nightEye = std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::NightEye));
        const float spellLight = std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Light));
        const float boost = std::min(0.5f, nightEye * 0.003f + spellLight * 0.004f);
        if (boost > 0.0f)
            env.ambient = Add(env.ambient, {boost, boost, boost * 0.95f});
    }
    return env;
}

std::string GameSession::ItemType(const std::string &id) const
{
    for (const auto &category : mImpl->inventory) {
        if (category.second.count(id) != 0)
            return category.first;
    }
    const auto it = mImpl->itemTypes.find(id);
    if (it != mImpl->itemTypes.end())
        return it->second;
    if (mImpl->world != nullptr) {
        const EsmObject *obj = mImpl->world->esm.FindObjectByEditorId(id);
        if (obj != nullptr)
            return obj->type;
    }
    return std::string();
}

float GameSession::ItemWeight(const std::string &id) const
{
    if (!mImpl->world || id.empty())
        return 0.0f;
    return EconomySystem::ItemWeight(mImpl->world->esm, id);
}

int GameSession::ItemValue(const std::string &id) const
{
    if (!mImpl->world || id.empty())
        return 0;
    return EconomySystem::ItemValue(mImpl->world->esm, id);
}

float GameSession::CurrentWeight() const
{
    if (!mImpl->world)
        return 0.0f;
    return EconomySystem::InventoryWeight(mImpl->world->esm, mImpl->inventory);
}

float GameSession::MaxEncumbrance() const
{
    return RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrStrength) * 5.0f;
}

int GameSession::PlayerGold() const { return mImpl->playerGold; }

void GameSession::SetPlayerGold(int gold) { mImpl->playerGold = std::max(0, gold); }

bool GameSession::AddItem(const std::string &id, int count, const std::string &type)
{
    if (id.empty() || count <= 0)
        return false;
    std::string category = type;
    if (category.empty())
        category = ItemType(id);
    if (category.empty())
        category = "MISC";
    mImpl->inventory[category][id] += count;
    if (category == "LOCK")
        mImpl->toolUses.erase(id);
    const std::string slot = EquipSlotForItem(id);
    if ((category == "WEAP" || category == "ARMO" || category == "CLOT" || category == "AMMO") &&
        !slot.empty() && Equipped(slot).empty()) {
        const bool previous = mImpl->suppressEquipEvents;
        mImpl->suppressEquipEvents = true;
        Equip(id);
        mImpl->suppressEquipEvents = previous;
    }
    mImpl->TriggerItemEvent(id, "onpcadd");
    return true;
}

bool GameSession::RemoveItem(const std::string &id, int count)
{
    if (id.empty() || count <= 0)
        return false;
    for (auto &category : mImpl->inventory) {
        const auto it = category.second.find(id);
        if (it == category.second.end())
            continue;
        if (it->second < count)
            return false;
        it->second -= count;
        const std::string lowerId = LowerAscii(id);
        if (auto filled = mImpl->soulGemCharges.find(lowerId); filled != mImpl->soulGemCharges.end()) {
            const size_t maxFilled = static_cast<size_t>(std::max(0, it->second));
            if (filled->second.size() > maxFilled)
                filled->second.resize(maxFilled);
            if (filled->second.empty())
                mImpl->soulGemCharges.erase(filled);
        }
        if (it->second == 0) {
            category.second.erase(it);
            bool unequippedAny = false;
            for (auto eq = mImpl->equipment.begin(); eq != mImpl->equipment.end();) {
                if (eq->second == id) {
                    eq = mImpl->equipment.erase(eq);
                    unequippedAny = true;
                } else {
                    ++eq;
                }
            }
            if (unequippedAny) {
                mImpl->SyncConstantEnchantments();
                if (mImpl->rpgRules)
                    mImpl->SyncDerivedStats(false);
            }
        }
        return true;
    }
    return false;
}

bool GameSession::DropItem(const std::string &id, int count, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (id.empty() || count <= 0)
        return Fail(error, "invalid item drop");
    if (ItemCount(id) < count)
        return Fail(error, "not enough items to drop");
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(id);
    if (base == nullptr)
        return Fail(error, "unknown item '" + id + "'");
    if (base->modelPath.empty())
        return Fail(error, "item '" + id + "' has no world model");
    const Vec3 playerPos = PlayerPosition();
    const Vec3 forward = Normalize(ForwardFromYawPitch(mImpl->yaw, mImpl->pitch));
    Vec3 baseDrop = Add(Add(playerPos, {0.0f, 1.2f, 0.0f}), Scale(forward, 0.8f));
    if (baseDrop.y < playerPos.y + 0.25f)
        baseDrop.y = playerPos.y + 0.35f;
    const int toDrop = std::min(count, 32);
    int spawned = 0;
    for (int i = 0; i < toDrop; ++i) {
        const int row = i / 4;
        const Vec3 offset{0.16f * static_cast<float>(i % 4) - 0.24f, 0.05f * static_cast<float>(row),
                          (row % 2 == 0 ? 0.12f : -0.12f)};
        const Vec3 dropPos = Add(baseDrop, offset);
        const long long instanceIndex = SpawnDroppedPickup(*mImpl->world, *base, dropPos, Quat{});
        if (instanceIndex < 0)
            break;
        ++spawned;
        GameSession::Impl::DroppedPickup entry;
        entry.itemId = base->editorId;
        entry.position = dropPos;
        entry.exterior = mImpl->world->cell.exterior;
        entry.gridX = mImpl->world->cell.gridX;
        entry.gridY = mImpl->world->cell.gridY;
        entry.cellEditorId = mImpl->cellEditorId;
        if (static_cast<size_t>(instanceIndex) < mImpl->world->cell.instances.size())
            entry.refEditorId = mImpl->world->cell.instances[static_cast<size_t>(instanceIndex)].refEditorId;
        mImpl->droppedPickups.push_back(std::move(entry));
    }
    if (spawned == 0)
        return Fail(error, "could not spawn dropped item '" + id + "'");
    RemoveItem(id, spawned);
    ShowMessage("Dropped " + (base->fullName.empty() ? id : base->fullName) + " x" + std::to_string(spawned));
    return true;
}

int GameSession::ItemCount(const std::string &id) const
{
    const std::string lower = LowerAscii(id);
    if (lower.empty())
        return 0;
    int total = 0;
    for (const auto &category : mImpl->inventory) {
        for (const auto &entry : category.second) {
            if (LowerAscii(entry.first) == lower)
                total += entry.second;
        }
    }
    return total;
}

int GameSession::FilledSoulGemCount(const std::string &itemId) const
{
    if (!mImpl)
        return 0;
    if (!itemId.empty()) {
        const auto it = mImpl->soulGemCharges.find(LowerAscii(itemId));
        return it == mImpl->soulGemCharges.end() ? 0 : static_cast<int>(it->second.size());
    }
    int total = 0;
    for (const auto &entry : mImpl->soulGemCharges)
        total += static_cast<int>(entry.second.size());
    return total;
}

std::vector<GameSession::FilledSoulGemInfo> GameSession::FilledSoulGems() const
{
    std::vector<FilledSoulGemInfo> out;
    if (!mImpl)
        return out;
    for (const auto &entry : mImpl->soulGemCharges) {
        std::string canonical;
        for (const auto &category : mImpl->inventory) {
            for (const auto &item : category.second) {
                if (item.second > 0 && LowerAscii(item.first) == entry.first) {
                    canonical = item.first;
                    break;
                }
            }
            if (!canonical.empty())
                break;
        }
        if (canonical.empty())
            continue;
        for (const FilledSoulGem &gem : entry.second)
            out.push_back(FilledSoulGemInfo{canonical, gem.soul, gem.creatureId});
    }
    return out;
}

bool GameSession::FillSoulGemWithSoul(const std::string &gemItemId, int soulValue, std::string *error,
                                      const std::string &creatureEditorId)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (gemItemId.empty() || ItemCount(gemItemId) <= 0)
        return Fail(error, "soul gem '" + gemItemId + "' is not in inventory");
    if (!mImpl->IsSoulGemItemId(gemItemId))
        return Fail(error, "'" + gemItemId + "' is not a soul gem");
    if (soulValue <= 0)
        return Fail(error, "invalid soul value");
    const int capacity = mImpl->SoulGemCapacity(gemItemId);
    if (capacity < soulValue)
        return Fail(error, "soul (" + std::to_string(soulValue) + ") is too large for soul gem capacity " +
                               std::to_string(capacity));
    auto &charges = mImpl->soulGemCharges[LowerAscii(gemItemId)];
    if (static_cast<int>(charges.size()) >= ItemCount(gemItemId))
        return Fail(error, "no empty soul gem of that kind");
    FilledSoulGem charge;
    charge.soul = soulValue;
    charge.creatureId = LowerAscii(creatureEditorId);
    charges.push_back(std::move(charge));
    return true;
}

int GameSession::EnchantedItemCharge(const std::string &itemId) const
{
    if (!mImpl)
        return 0;
    const auto it = mImpl->enchantedItemCharges.find(itemId);
    return it == mImpl->enchantedItemCharges.end() ? 0 : it->second;
}

int GameSession::EnchantedItemMaxCharge(const std::string &itemId) const
{
    if (!mImpl)
        return 0;
    const auto it = mImpl->enchantedItemMaxCharge.find(itemId);
    if (it != mImpl->enchantedItemMaxCharge.end())
        return it->second;
    const auto charge = mImpl->enchantedItemCharges.find(itemId);
    return charge == mImpl->enchantedItemCharges.end() ? 0 : charge->second;
}

bool GameSession::RechargeEnchantedItem(const std::string &itemId, const std::string &soulGemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (mImpl->enchantedItems.count(itemId) == 0)
        return Fail(error, "item '" + itemId + "' is not enchanted");
    if (ItemCount(itemId) <= 0)
        return Fail(error, "item '" + itemId + "' is not in inventory");
    const int maxCharge = EnchantedItemMaxCharge(itemId);
    const int currentCharge = EnchantedItemCharge(itemId);
    if (maxCharge > 0 && currentCharge >= maxCharge)
        return Fail(error, "item is already fully charged");
    if (soulGemId.empty() || ItemCount(soulGemId) <= 0 || !mImpl->IsSoulGemItemId(soulGemId))
        return Fail(error, "no filled soul gem selected");
    auto filled = mImpl->soulGemCharges.find(LowerAscii(soulGemId));
    if (filled == mImpl->soulGemCharges.end() || filled->second.empty())
        return Fail(error, "selected soul gem is empty");
    auto slot = std::max_element(filled->second.begin(), filled->second.end(),
                                 [](const FilledSoulGem &a, const FilledSoulGem &b) { return a.soul < b.soul; });
    FilledSoulGem used = *slot;
    filled->second.erase(slot);
    if (filled->second.empty())
        mImpl->soulGemCharges.erase(filled);
    RemoveItem(soulGemId, 1);
    if (LowerAscii(soulGemId) == "misc_soulgem_azura") {
        AddItem(soulGemId, 1, "MISC");
        mImpl->soulGemCharges[LowerAscii(soulGemId)].push_back(used);
    }
    const int added = std::max(1, used.soul);
    mImpl->enchantedItemCharges[itemId] =
        maxCharge > 0 ? std::min(maxCharge, currentCharge + added) : currentCharge + added;
    ShowMessage("Recharged " + itemId + " (+" + std::to_string(added) + " charge)");
    return true;
}

int GameSession::CategoryCount(const std::string &type) const
{
    int total = 0;
    const auto it = mImpl->inventory.find(type);
    if (it != mImpl->inventory.end()) {
        for (const auto &item : it->second)
            total += item.second;
    }
    return total;
}

const std::map<std::string, int> &GameSession::Items(const std::string &type) const
{
    static const std::map<std::string, int> kEmpty;
    const auto it = mImpl->inventory.find(type);
    return it == mImpl->inventory.end() ? kEmpty : it->second;
}

std::string GameSession::EquipSlotForItem(const std::string &id) const
{
    if (id.empty())
        return std::string();
    if (mImpl->world != nullptr)
        return EconomySystem::SlotForItem(mImpl->world->esm, id, ItemType(id));
    return EconomySystem::SlotForObject(nullptr, ItemType(id));
}

bool GameSession::Equip(const std::string &id)
{
    const std::string type = ItemType(id);
    if (type != "WEAP" && type != "ARMO" && type != "CLOT" && type != "AMMO")
        return false;
    if (ItemCount(id) <= 0)
        return false;
    const std::string slot = EquipSlotForItem(id);
    if (slot.empty())
        return false;
    mImpl->equipment[slot] = id;
    if (type == "WEAP")
        mImpl->equipment["WEAP"] = id;
    else if (type == "ARMO")
        mImpl->equipment["ARMO"] = id;
    else if (type == "AMMO")
        mImpl->equipment["AMMO"] = id;
    if (int maxCond = ItemMaxCondition(id); maxCond > 0 && mImpl->itemConditions.find(id) == mImpl->itemConditions.end())
        mImpl->itemConditions[id] = maxCond;
    mImpl->SyncConstantEnchantments();
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    if (!mImpl->suppressEquipEvents)
        mImpl->TriggerItemEvent(id, "onpcequip");
    return true;
}

bool GameSession::Unequip(const std::string &slot)
{
    if (slot.empty())
        return false;
    std::string targetSlot = slot;
    std::string legacyKey;
    if (slot == "WEAP") {
        targetSlot = "weapon";
        legacyKey = "WEAP";
    } else if (slot == "ARMO") {
        legacyKey = "ARMO";
        const auto legacyIt = mImpl->equipment.find("ARMO");
        if (legacyIt == mImpl->equipment.end() || legacyIt->second.empty())
            return false;
        targetSlot = EquipSlotForItem(legacyIt->second);
    } else if (slot == "AMMO") {
        targetSlot = "ammo";
        legacyKey = "AMMO";
    }
    const auto it = mImpl->equipment.find(targetSlot);
    if (it == mImpl->equipment.end() || it->second.empty())
        return false;
    const std::string removedId = it->second;
    mImpl->equipment.erase(it);
    if (!legacyKey.empty()) {
        const auto legacy = mImpl->equipment.find(legacyKey);
        if (legacy != mImpl->equipment.end() && legacy->second == removedId)
            mImpl->equipment.erase(legacy);
    }
    const auto legacyArmor = mImpl->equipment.find("ARMO");
    if (legacyArmor != mImpl->equipment.end() && legacyArmor->second == removedId)
        mImpl->equipment.erase(legacyArmor);
    mImpl->SyncConstantEnchantments();
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    if (!mImpl->suppressEquipEvents)
        mImpl->TriggerItemEvent(removedId, "onpcequip");
    return true;
}

const std::string &GameSession::Equipped(const std::string &slot) const
{
    static const std::string kEmpty;
    const auto it = mImpl->equipment.find(slot);
    return it == mImpl->equipment.end() ? kEmpty : it->second;
}

const std::map<std::string, std::string> &GameSession::Equipment() const { return mImpl->equipment; }

const ContainerPanel &GameSession::OpenContainer() const { return mImpl->openContainer; }

bool GameSession::CloseContainer()
{
    if (!mImpl->openContainer.active)
        return false;
    mImpl->openContainer = ContainerPanel{};
    return true;
}

bool GameSession::TakeContainerItem(const std::string &itemId, int count, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->openContainer.active)
        return Fail(error, "no container is open");
    const auto it = mImpl->openContainer.items.find(itemId);
    if (it == mImpl->openContainer.items.end() || it->second <= 0)
        return Fail(error, "item '" + itemId + "' is not in the container");
    if (count <= 0)
        count = it->second;
    if (count > it->second)
        return Fail(error, "not enough of '" + itemId + "' in the container");
    std::string type = ItemType(itemId);
    if (type.empty())
        type = "MISC";
    if (!AddItem(itemId, count, type))
        return Fail(error, "could not add '" + itemId + "' to inventory");
    it->second -= count;
    if (it->second <= 0)
        mImpl->openContainer.items.erase(it);
    const std::string refEditorId = mImpl->openContainer.refEditorId;
    mImpl->containerContents[refEditorId] = mImpl->openContainer.items;
    const EsmRef *ref = mImpl->FindActiveRef(refEditorId);
    if (ref != nullptr && !ref->ownerEditorId.empty() && mImpl->HasWitness(PlayerPosition(), 15.0f)) {
        const int value = EconomySystem::ItemValue(mImpl->world->esm, itemId);
        AddBounty(std::max(1, value * count), "theft");
        mImpl->stolenItems.insert(LowerAscii(itemId));
    }
    ShowMessage("Took " + itemId + " x" + std::to_string(count));
    return true;
}

bool GameSession::TakeAllContainerItems()
{
    if (!IsInitialized() || !mImpl->openContainer.active)
        return false;
    const std::map<std::string, int> items = mImpl->openContainer.items;
    if (items.empty()) {
        ShowMessage("Container is empty");
        return false;
    }
    bool takenAny = false;
    for (const auto &item : items) {
        if (item.second <= 0)
            continue;
        std::string error;
        if (TakeContainerItem(item.first, item.second, &error))
            takenAny = true;
    }
    return takenAny;
}

int GameSession::Bounty() const { return mImpl->bounty; }

void GameSession::AddBounty(int amount, const std::string &reason)
{
    if (amount <= 0)
        return;
    mImpl->bounty += amount;
    ShowMessage("Bounty +" + std::to_string(amount) + (reason.empty() ? "" : " (" + reason + ")"));
}

bool GameSession::DialogueIsGuard() const
{
    if (!IsInitialized() || !mImpl->dialogue.active)
        return false;
    const auto npcIt = mImpl->npcByRef.find(mImpl->dialogue.npcRefEditorId);
    if (npcIt == mImpl->npcByRef.end() || npcIt->second >= mImpl->npcs.size())
        return false;
    const NpcEntry &npc = mImpl->npcs[npcIt->second];
    const auto mentionsGuard = [](const std::string &value) {
        return LowerAscii(value).find("guard") != std::string::npos;
    };
    if (mentionsGuard(npc.name) || mentionsGuard(npc.baseEditorId) || mentionsGuard(npc.refEditorId))
        return true;
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
    return base != nullptr && (mentionsGuard(base->factionEditorId) || mentionsGuard(base->editorId));
}

bool GameSession::DialogueCanBarter() const
{
    return IsInitialized() && mImpl->dialogue.active && EconomySystem::IsMerchant(mImpl->dialogueServices);
}

bool GameSession::DialogueHasTravel() const
{
    return IsInitialized() && mImpl->dialogue.active && !mImpl->dialogueTravelNames.empty();
}

const std::map<std::string, int> &GameSession::MerchantStock() const
{
    static const std::map<std::string, int> kEmpty;
    if (!IsInitialized() || !mImpl->dialogue.active)
        return kEmpty;
    const auto it = mImpl->merchantStocks.find(mImpl->dialogue.npcRefEditorId);
    return it == mImpl->merchantStocks.end() ? kEmpty : it->second;
}

int GameSession::MerchantGold() const
{
    if (!IsInitialized() || !mImpl->dialogue.active)
        return 0;
    const auto it = mImpl->merchantGold.find(mImpl->dialogue.npcRefEditorId);
    return it == mImpl->merchantGold.end() ? 0 : it->second;
}

int GameSession::DialogueBuyPrice(const std::string &itemId) const
{
    if (!DialogueCanBarter() || !mImpl->world)
        return -1;
    const std::map<std::string, int> &stock = MerchantStock();
    const auto stockIt = stock.find(itemId);
    if (stockIt == stock.end() || stockIt->second <= 0)
        return -1;
    const EsmObject *object = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (object == nullptr)
        return -1;
    return EconomySystem::BuyPrice(EconomySystem::ObjectValue(*object),
                                   mImpl->MakeBarterContext(mImpl->CurrentDialogueBase()));
}

int GameSession::DialogueSellPrice(const std::string &itemId) const
{
    if (!DialogueCanBarter() || !mImpl->world || ItemCount(itemId) <= 0)
        return -1;
    const EsmObject *object = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (object == nullptr || !EconomySystem::MerchantTradesType(mImpl->dialogueServices, object->type))
        return -1;
    return EconomySystem::SellPrice(EconomySystem::ObjectValue(*object),
                                    mImpl->MakeBarterContext(mImpl->CurrentDialogueBase()));
}

bool GameSession::BuyFromMerchant(const std::string &itemId, int count, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue for barter");
    if (!DialogueCanBarter())
        return Fail(error, "this speaker does not trade");
    if (itemId.empty() || count <= 0)
        return Fail(error, "invalid purchase");
    const std::string ref = mImpl->dialogue.npcRefEditorId;
    auto stockMapIt = mImpl->merchantStocks.find(ref);
    if (stockMapIt == mImpl->merchantStocks.end())
        return Fail(error, "merchant has no stock");
    auto stockIt = stockMapIt->second.find(itemId);
    if (stockIt == stockMapIt->second.end() || stockIt->second < count)
        return Fail(error, "merchant does not have enough of '" + itemId + "'");
    const EsmObject *object = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (object == nullptr)
        return Fail(error, "unknown item '" + itemId + "'");
    if (!EconomySystem::MerchantTradesType(mImpl->dialogueServices, object->type))
        return Fail(error, "merchant does not trade this item type");
    const int unitPrice = DialogueBuyPrice(itemId);
    if (unitPrice < 0)
        return Fail(error, "item is not for sale");
    const int totalPrice = unitPrice * count;
    if (mImpl->playerGold < totalPrice)
        return Fail(error, "not enough gold");
    mImpl->playerGold -= totalPrice;
    mImpl->merchantGold[ref] += totalPrice;
    stockIt->second -= count;
    if (stockIt->second <= 0)
        stockMapIt->second.erase(stockIt);
    if (!AddItem(itemId, count, object->type))
        return Fail(error, "could not add purchased item");
    ShowMessage("Bought " + itemId + " x" + std::to_string(count) + " (-" + std::to_string(totalPrice) +
                " gold)");
    return true;
}

bool GameSession::SellToMerchant(const std::string &itemId, int count, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue for barter");
    if (!DialogueCanBarter())
        return Fail(error, "this speaker does not trade");
    if (itemId.empty() || count <= 0)
        return Fail(error, "invalid sale");
    if (ItemCount(itemId) < count)
        return Fail(error, "not enough of '" + itemId + "' in inventory");
    const EsmObject *object = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (object == nullptr)
        return Fail(error, "unknown item '" + itemId + "'");
    if (!EconomySystem::MerchantTradesType(mImpl->dialogueServices, object->type))
        return Fail(error, "merchant does not trade this item type");
    const int unitPrice = DialogueSellPrice(itemId);
    if (unitPrice < 0)
        return Fail(error, "item cannot be sold");
    const int totalPrice = unitPrice * count;
    const std::string ref = mImpl->dialogue.npcRefEditorId;
    if (mImpl->merchantGold[ref] < totalPrice)
        return Fail(error, "merchant cannot afford this");
    if (!RemoveItem(itemId, count))
        return Fail(error, "could not remove sold item");
    mImpl->merchantGold[ref] -= totalPrice;
    mImpl->playerGold += totalPrice;
    mImpl->merchantStocks[ref][itemId] += count;
    ShowMessage("Sold " + itemId + " x" + std::to_string(count) + " (+" + std::to_string(totalPrice) +
                " gold)");
    return true;
}

const std::vector<std::string> &GameSession::TravelDestinations() const
{
    return mImpl->dialogueTravelNames;
}

bool GameSession::TravelToDestination(const std::string &destination, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue for travel");
    if (mImpl->dialogueTravelNames.empty() || mImpl->dialogueTravelDests.empty())
        return Fail(error, "this speaker offers no travel destinations");
    size_t index = mImpl->dialogueTravelNames.size();
    for (size_t i = 0; i < mImpl->dialogueTravelNames.size(); ++i) {
        if (LowerAscii(mImpl->dialogueTravelNames[i]) == LowerAscii(destination)) {
            index = i;
            break;
        }
    }
    if (index >= mImpl->dialogueTravelDests.size())
        return Fail(error, "unknown travel destination '" + destination + "'");
    const EsmTransportDest dest = mImpl->dialogueTravelDests[index];
    const std::string label = mImpl->dialogueTravelNames[index];
    const int fare = TravelCost(label);
    const float hours = TravelHours(label);
    if (fare > 0 && mImpl->playerGold < fare)
        return Fail(error, "not enough gold for travel (need " + std::to_string(fare) + ")");

    const EsmCell *targetCell = nullptr;
    if (!dest.cellName.empty()) {
        targetCell = mImpl->world->esm.FindCell(dest.cellName);
        if (targetCell == nullptr) {
            for (const EsmCell &cell : mImpl->world->esm.cells) {
                if (LowerAscii(cell.editorId) == LowerAscii(dest.cellName) ||
                    LowerAscii(cell.fullName) == LowerAscii(dest.cellName)) {
                    targetCell = &cell;
                    break;
                }
            }
        }
    }
    std::string targetCellId;
    bool targetExterior = false;
    int32_t targetGridX = 0;
    int32_t targetGridY = 0;
    if (targetCell != nullptr && targetCell->IsInterior()) {
        targetCellId = targetCell->editorId;
    } else {
        if (targetCell != nullptr) {
            targetGridX = targetCell->gridX;
            targetGridY = targetCell->gridY;
        } else {
            const float cellUnits = CellUnitsForEsm(mImpl->world->esm);
            targetGridX = static_cast<int32_t>(std::floor(dest.position.x / cellUnits));
            targetGridY = static_cast<int32_t>(std::floor(dest.position.y / cellUnits));
        }
        const EsmCell *exterior = targetCell != nullptr
                                      ? targetCell
                                      : mImpl->world->esm.FindExteriorCell(targetGridX, targetGridY);
        if (exterior == nullptr && mImpl->world->esm.FindLandRef(targetGridX, targetGridY) == nullptr)
            return Fail(error, "travel destination cell '" + dest.cellName + "' not found");
        targetExterior = true;
        targetCellId = exterior != nullptr ? exterior->editorId
                                           : "Cell_" + std::to_string(targetGridX) + "_" +
                                                 std::to_string(targetGridY);
    }
    if (!mImpl->LoadCell(targetCellId, error, targetExterior, targetGridX, targetGridY))
        return false;
    Vec3 targetPos = GameToEnginePoint(dest.position);
    const RayHit hit = mImpl->world->physics.CastRay({targetPos.x, targetPos.y + 1.5f, targetPos.z},
                                                     {0.0f, -10.0f, 0.0f});
    if (hit.hit && hit.normal.y > 0.5f)
        targetPos.y = hit.point.y + 0.05f;
    SetPlayerPosition(targetPos);
    SetPlayerAim(dest.rotation.z, 0.0f);
    if (fare > 0)
        mImpl->playerGold -= fare;
    if (hours > 0.0f)
        AdvanceGameHours(hours);
    ShowMessage("Traveled to " + label + (fare > 0 ? " (-" + std::to_string(fare) + " gold)" : ""));
    return true;
}

bool GameSession::PayBounty(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue");
    if (!DialogueIsGuard())
        return Fail(error, "this speaker cannot collect a bounty");
    if (mImpl->bounty <= 0)
        return Fail(error, "you have no bounty to pay");
    if (mImpl->playerGold < mImpl->bounty)
        return Fail(error, "not enough gold to pay the bounty");
    const int paid = mImpl->bounty;
    mImpl->playerGold -= paid;
    mImpl->bounty = 0;
    ShowMessage("Paid bounty of " + std::to_string(paid) + " gold");
    return true;
}

bool GameSession::ResistArrest(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue");
    if (!DialogueIsGuard())
        return Fail(error, "this speaker is not a guard");
    if (mImpl->bounty <= 0)
        return Fail(error, "you have no bounty to answer for");
    const auto npcIt = mImpl->npcByRef.find(mImpl->dialogue.npcRefEditorId);
    if (npcIt != mImpl->npcByRef.end() && npcIt->second < mImpl->npcs.size()) {
        mImpl->npcs[npcIt->second].hostile = true;
        mImpl->npcs[npcIt->second].assaultReported = true;
    }
    mImpl->dialogue.goodbye = true;
    ShowMessage("You resisted arrest");
    return true;
}

bool GameSession::GoToJail(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (mImpl->stats.dead)
        return Fail(error, "cannot go to jail while dead");
    const int previousBounty = mImpl->bounty;
    const int days = std::max(1, previousBounty / 100 + 1);
    int confiscated = 0;
    for (auto &category : mImpl->inventory) {
        for (auto it = category.second.begin(); it != category.second.end();) {
            if (mImpl->stolenItems.count(LowerAscii(it->first)) != 0) {
                confiscated += it->second;
                it = category.second.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto it = mImpl->equipment.begin(); it != mImpl->equipment.end();) {
        if (mImpl->stolenItems.count(LowerAscii(it->second)) != 0 || ItemCount(it->second) <= 0)
            it = mImpl->equipment.erase(it);
        else
            ++it;
    }
    mImpl->stolenItems.clear();
    mImpl->pickpocketedLoot.clear();

    const EsmCell *jailCell = nullptr;
    for (const EsmCell &cell : mImpl->world->esm.cells) {
        if (!cell.IsInterior())
            continue;
        const std::string label = LowerAscii(cell.editorId + " " + cell.fullName);
        if (label.find("prison") == std::string::npos && label.find("jail") == std::string::npos)
            continue;
        if (jailCell == nullptr || label.find("prison ship") != std::string::npos) {
            jailCell = &cell;
            if (label.find("prison ship") != std::string::npos)
                break;
        }
    }
    std::string jailCellId;
    Vec3 jailPos{};
    if (jailCell != nullptr) {
        jailCellId = jailCell->editorId;
        for (const EsmRef &ref : jailCell->refs) {
            const EsmObject *base = mImpl->world->esm.FindObject(ref.baseFormId);
            if (base == nullptr)
                continue;
            if (base->type != "DOOR" && base->type != "STAT" && base->modelPath.empty())
                continue;
            jailPos = GameToEnginePoint(ref.position);
            if (base->type == "DOOR")
                break;
        }
    }
    mImpl->bounty = 0;
    if (previousBounty > 0)
        AdvanceGameHours(24.0f * static_cast<float>(days));
    for (NpcEntry &npc : mImpl->npcs) {
        std::string label = LowerAscii(npc.name + " " + npc.refEditorId + " " + npc.baseEditorId);
        if (const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId))
            label += " " + LowerAscii(base->factionEditorId);
        if (label.find("guard") != std::string::npos) {
            npc.hostile = false;
            npc.assaultReported = false;
        }
    }
    if (!jailCellId.empty()) {
        if (jailCellId == mImpl->cellEditorId) {
            RayHit hit = mImpl->world->physics.CastRay({jailPos.x, jailPos.y + 1.5f, jailPos.z},
                                                       {0.0f, -10.0f, 0.0f});
            if (hit.hit && hit.normal.y > 0.5f)
                jailPos.y = hit.point.y + 0.05f;
            SetPlayerPosition(jailPos);
        } else if (mImpl->inUpdate || mImpl->scriptDepth > 0) {
            mImpl->pendingCellTravel.active = true;
            mImpl->pendingCellTravel.cellName = jailCellId;
            mImpl->pendingCellTravel.position = jailPos;
            mImpl->pendingCellTravel.yaw = mImpl->yaw;
        } else {
            std::string loadError;
            const bool exterior = !jailCell->IsInterior();
            if (mImpl->LoadCell(jailCell->editorId, &loadError, exterior, jailCell->gridX, jailCell->gridY)) {
                RayHit hit = mImpl->world->physics.CastRay({jailPos.x, jailPos.y + 1.5f, jailPos.z},
                                                           {0.0f, -10.0f, 0.0f});
                if (hit.hit && hit.normal.y > 0.5f)
                    jailPos.y = hit.point.y + 0.05f;
                SetPlayerPosition(jailPos);
            } else if (error != nullptr) {
                *error = loadError;
            }
        }
    }
    ShowMessage("Served " + std::to_string(days) + (days == 1 ? " day" : " days") + " in jail" +
                (confiscated > 0 ? " (" + std::to_string(confiscated) + " stolen items confiscated)" : ""));
    return true;
}

void GameSession::SetJournalStage(const std::string &id, int stage)
{
    if (mImpl->ApplyJournalStage(id, stage))
        ShowMessage("Quest " + id + " stage " + std::to_string(std::max(0, stage)));
}

void GameSession::SetQuestStage(const std::string &id, int stage) { SetJournalStage(id, stage); }

int GameSession::GetJournalStage(const std::string &id) const
{
    const auto it = mImpl->questStages.find(id);
    return it == mImpl->questStages.end() ? 0 : it->second;
}

int GameSession::GetQuestStage(const std::string &id) const { return GetJournalStage(id); }

const std::map<std::string, int> &GameSession::QuestStages() const { return mImpl->questStages; }

bool GameSession::IsQuestStageDone(const std::string &id, int stage) const
{
    if (!mImpl || id.empty())
        return false;
    const auto it = mImpl->questStates.find(LowerAscii(id));
    if (it != mImpl->questStates.end())
        return it->second.completedStages.count(stage) != 0u;
    const auto jt = mImpl->questStages.find(id);
    return jt != mImpl->questStages.end() && stage > 0 && jt->second == stage;
}

bool GameSession::IsQuestRunning(const std::string &id) const
{
    if (!mImpl || id.empty())
        return false;
    const auto it = mImpl->questStates.find(LowerAscii(id));
    return it != mImpl->questStates.end() && it->second.running;
}

bool GameSession::IsQuestCompleted(const std::string &id) const
{
    if (!mImpl || id.empty())
        return false;
    const auto it = mImpl->questStates.find(LowerAscii(id));
    return it != mImpl->questStates.end() && it->second.completed;
}

bool GameSession::IsQuestObjectiveDisplayed(const std::string &id, int objective) const
{
    if (!mImpl || id.empty())
        return false;
    const auto qit = mImpl->questStates.find(LowerAscii(id));
    if (qit == mImpl->questStates.end())
        return false;
    const auto oit = qit->second.objectives.find(objective);
    return oit != qit->second.objectives.end() && oit->second.displayed;
}

bool GameSession::IsQuestObjectiveCompleted(const std::string &id, int objective) const
{
    if (!mImpl || id.empty())
        return false;
    const auto qit = mImpl->questStates.find(LowerAscii(id));
    if (qit == mImpl->questStates.end())
        return false;
    const auto oit = qit->second.objectives.find(objective);
    return oit != qit->second.objectives.end() && oit->second.completed;
}

float GameSession::GetGlobalValue(const std::string &id) const
{
    if (!mImpl || id.empty())
        return 0.0f;
    const std::string lower = LowerAscii(id);
    if (lower == "gamehour")
        return mImpl->gameHour;
    if (lower == "timescale")
        return mImpl->timeScale;
    if (const auto rt = mImpl->runtimeGlobals.find(lower); rt != mImpl->runtimeGlobals.end())
        return static_cast<float>(rt->second);
    if (mImpl->world != nullptr) {
        if (const EsmObject *obj = mImpl->FindEsmObjectByKey(id)) {
            if (obj->type == "GLOB" && obj->global.present) {
                return (obj->global.type == 's' || obj->global.type == 'l')
                           ? static_cast<float>(obj->global.intValue)
                           : obj->global.floatValue;
            }
        }
    }
    return 0.0f;
}

void GameSession::SetGlobalValue(const std::string &id, float value)
{
    if (!mImpl || id.empty())
        return;
    const std::string lower = LowerAscii(id);
    if (lower == "gamehour") {
        SetGameHour(value);
        return;
    }
    if (lower == "timescale") {
        mImpl->timeScale = std::max(0.0f, value);
        return;
    }
    std::string key = lower;
    if (const EsmObject *obj = mImpl->FindEsmObjectByKey(id); obj != nullptr && !obj->editorId.empty())
        key = LowerAscii(obj->editorId);
    mImpl->runtimeGlobals[key] = static_cast<double>(value);
}

float GameSession::GetActorValue(const std::string &actorRef, const std::string &avName) const
{
    return mImpl ? mImpl->ReadActorValue(actorRef, avName, false) : 0.0f;
}

void GameSession::SetActorValue(const std::string &actorRef, const std::string &avName, float value)
{
    if (mImpl)
        mImpl->WriteActorValue(actorRef, avName, value, false, false);
}

void GameSession::ModActorValue(const std::string &actorRef, const std::string &avName, float delta)
{
    if (mImpl)
        mImpl->WriteActorValue(actorRef, avName, delta, true, false);
}

bool GameSession::AddActorToFaction(const std::string &actorRef, const std::string &factionId, int rank)
{
    if (!mImpl || factionId.empty())
        return false;
    const std::string key = mImpl->CanonicalActorKey(actorRef);
    mImpl->actorScriptStates[key].factions[LowerAscii(factionId)] = rank;
    return true;
}

int GameSession::GetActorFactionRank(const std::string &actorRef, const std::string &factionId) const
{
    if (!mImpl || factionId.empty())
        return -1;
    const std::string key = mImpl->CanonicalActorKey(actorRef);
    const auto ait = mImpl->actorScriptStates.find(key);
    if (ait == mImpl->actorScriptStates.end())
        return -1;
    const auto fit = ait->second.factions.find(LowerAscii(factionId));
    return fit == ait->second.factions.end() ? -1 : fit->second;
}

PexVm &GameSession::PersistentPexVm() { return mImpl->EnsurePersistentPexVm(); }

const std::vector<JournalEntry> &GameSession::JournalEntries() const { return mImpl->journalEntries; }

const std::vector<std::string> &GameSession::KnownTopics() const { return mImpl->knownTopics; }
uint64_t GameSession::DialogueFragmentExecutions() const { return mImpl->dialogueFragmentExecutions; }
uint64_t GameSession::DialogueFragmentFailures() const { return mImpl->dialogueFragmentFailures; }
const std::string &GameSession::LastDialogueFragmentError() const { return mImpl->lastDialogueFragmentError; }

void GameSession::ShowMessage(const std::string &message)
{
    if (message.empty())
        return;
    mImpl->lastMessage = message;
    PushNotification(mImpl->notifications, message);
}

const std::vector<std::string> &GameSession::Notifications() const { return mImpl->notifications; }
const std::string &GameSession::LastMessage() const { return mImpl->lastMessage; }
const DialogueState &GameSession::Dialogue() const { return mImpl->dialogue; }

bool GameSession::EndDialogue()
{
    if (!mImpl->dialogue.active)
        return false;
    mImpl->dialogue = DialogueState{};
    mImpl->dialogueServices = 0;
    mImpl->dialogueTravelNames.clear();
    mImpl->dialogueTravelDests.clear();
    return true;
}

bool GameSession::SelectDialogueTopic(const std::string &topic, std::string *error)
{
    if (!IsInitialized() || !mImpl->dialogue.active)
        return Fail(error, "no active dialogue");
    const auto npcIt = mImpl->npcByRef.find(mImpl->dialogue.npcRefEditorId);
    if (npcIt == mImpl->npcByRef.end() || !mImpl->npcs[npcIt->second].alive)
        return Fail(error, "dialogue NPC is unavailable");
    NpcEntry &npc = mImpl->npcs[npcIt->second];
    DialogueActor actor = mImpl->MakeDialogueActor(npc);
    DialogueWorldState ws = mImpl->MakeDialogueWorldState(&npc);
    std::string text;
    std::string script;
    std::string sound;
    bool refusal = false;
    const EsmDialogueInfo *matchedInfo = nullptr;
    bool matched = mImpl->dialogueSystem.FindResponse(topic, actor, ws, text, script, nullptr, &sound, &matchedInfo);
    if (!matched) {
        std::string refusalScript;
        std::string refusalSound;
        const EsmDialogueInfo *refusalInfo = nullptr;
        if (mImpl->dialogueSystem.FindResponse("Info Refusal", actor, ws, text, refusalScript, nullptr,
                                               &refusalSound, &refusalInfo)) {
            matched = true;
            refusal = true;
            script = refusalScript;
            sound = refusalSound;
            matchedInfo = refusalInfo;
        }
    }
    if (!matched)
        return Fail(error, "no matching response for topic '" + topic + "'");
    mImpl->dialogue.topic = topic;
    mImpl->dialogue.text = text;
    mImpl->dialogue.goodbye = false;
    mImpl->QueueVoiceSound(sound);
    if (!refusal)
        mImpl->AddKnownTopic(topic);
    mImpl->RunDialogueScript(script);
    if (matchedInfo != nullptr && matchedInfo->vmad.present && !matchedInfo->vmad.fragments.empty())
        mImpl->ExecuteDialogueFragment(*matchedInfo);
    if (matchedInfo != nullptr && !matchedInfo->obResultScripts.empty()) {
        const ObScriptHost obHost = mImpl->MakeObScriptHost();
        for (const EsmObScriptData &rs : matchedInfo->obResultScripts) {
            if (rs.present)
                ObScriptVm::Execute(rs, obHost, mImpl->dialogue.npcRefEditorId);
        }
    }

    // Refresh clickable topics after journal/topic changes.
    ws = mImpl->MakeDialogueWorldState(&npc);
    DialogueActor refreshedActor = mImpl->MakeDialogueActor(npc);
    mImpl->dialogue.topics = mImpl->dialogueSystem.AvailableTopics(refreshedActor, ws, text, 64, &mImpl->knownTopics);
    return true;
}

bool GameSession::FireWeapon()
{
    if (!IsInitialized() || mImpl->stats.dead)
        return false;
    if (mImpl->reloading)
        return false;
    if (mImpl->magazineAmmo <= 0) {
        ShowMessage("Magazine empty - press R to reload");
        return false;
    }
    --mImpl->magazineAmmo;
    mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 3.0f);
    mImpl->recoilOffset = std::min(0.25f, mImpl->recoilOffset + 0.045f);

    const Vec3 origin = Add(PlayerPosition(), {0.0f, kEyeHeight * mImpl->playerScale, 0.0f});
    const Vec3 dir = Normalize(ForwardFromYawPitch(mImpl->yaw, mImpl->pitch + mImpl->recoilOffset));
    const Vec3 rayVec = Scale(dir, kWeaponRange);
    const RayHit worldHit = mImpl->world->physics.CastRay(origin, rayVec);
    float bestFraction = worldHit.hit ? worldHit.fraction : 1.0f;
    size_t hitNpc = mImpl->npcs.size();

    if (worldHit.hit) {
        const auto it = mImpl->bodyToNpc.find(worldHit.body.value);
        if (it != mImpl->bodyToNpc.end() && it->second < mImpl->npcs.size() && mImpl->npcs[it->second].alive)
            hitNpc = it->second;
    }
    if (hitNpc == mImpl->npcs.size()) {
        for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
            if (!mImpl->npcs[i].alive)
                continue;
            const Vec3 pos = NpcPosition(mImpl->npcs[i]);
            const Vec3 mn{pos.x - kNpcRadius, pos.y, pos.z - kNpcRadius};
            const Vec3 mx{pos.x + kNpcRadius, pos.y + kNpcHeight, pos.z + kNpcRadius};
            float t = 0.0f;
            if (RayAabbFraction(origin, rayVec, mn, mx, t) && t < bestFraction - 1.0e-4f) {
                bestFraction = t;
                hitNpc = i;
            }
        }
    }

    if (hitNpc < mImpl->npcs.size()) {
        const std::string name = mImpl->npcs[hitNpc].name;
        float damage = kWeaponDamage;
        const auto equipIt = mImpl->equipment.find("WEAP");
        if (equipIt != mImpl->equipment.end()) {
            const auto enchanted = mImpl->enchantedItems.find(equipIt->second);
            if (enchanted != mImpl->enchantedItems.end() && mImpl->ConsumeEnchantedItemCharge(equipIt->second)) {
                float enchantDamage = 0.0f;
                RpgVitals vitals = mImpl->ReadVitals();
                if (RpgSystem::CastEffects(mImpl->rpg, vitals, enchanted->second, enchantDamage))
                    mImpl->WriteVitals(vitals);
                damage += enchantDamage;
            }
        }
        {
            VfxEvent vfx;
            vfx.kind = VfxEvent::Kind::HitSpark;
            vfx.position = Add(NpcPosition(mImpl->npcs[hitNpc]), {0.0f, 1.1f, 0.0f});
            vfx.r = 1.0f;
            vfx.g = 0.72f;
            vfx.b = 0.32f;
            vfx.radius = 0.75f;
            mImpl->pendingVfx.push_back(vfx);
            if (mImpl->pendingVfx.size() > 64)
                mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
        }
        const bool defeated = mImpl->DamageNpc(hitNpc, damage, dir);
        mImpl->hitMarkerTimer = 0.25f;
        if (defeated) {
            AddXp(kNpcXpReward);
            ShowMessage(name + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
            mImpl->SyncNpcSnapshots();
        }
    }
    return true;
}

bool GameSession::MeleeAttack()
{
    if (!IsInitialized() || mImpl->stats.dead || mImpl->meleeCooldown > 0.0f)
        return false;
    const EsmObject *weapon = nullptr;
    if (mImpl->world != nullptr && !mImpl->isWerewolf) {
        auto equipIt = mImpl->equipment.find("weapon");
        if (equipIt == mImpl->equipment.end() || equipIt->second.empty())
            equipIt = mImpl->equipment.find("WEAP");
        if (equipIt != mImpl->equipment.end() && !equipIt->second.empty()) {
            const EsmObject *candidate = mImpl->world->esm.FindObjectByEditorId(equipIt->second);
            if (candidate != nullptr && candidate->type == "WEAP" && candidate->weapon.present)
                weapon = candidate;
        }
    }
    const bool marksmanEquipped =
        weapon != nullptr && weapon->weapon.type >= 9 && weapon->weapon.type <= 13;
    if (marksmanEquipped)
        return false; // marksman weapons use MarksmanAttack
    const bool unarmed = mImpl->rpgRules && !mImpl->isWerewolf && weapon == nullptr;
    float meleeRange = kMeleeRange;
    float cooldown = 0.45f;
    if (mImpl->isWerewolf) {
        meleeRange *= 1.0f + std::clamp(mImpl->GameSettingFloat("fCombatDistanceWerewolfMod", 0.3f), 0.0f, 2.0f);
    } else if (weapon != nullptr) {
        const float reach = weapon->weapon.reach > 0.0f ? weapon->weapon.reach : 1.6f;
        meleeRange = std::clamp(1.4f + reach * 0.75f, 1.5f, 4.5f);
        const float speed = weapon->weapon.speed > 0.0f ? weapon->weapon.speed : 1.0f;
        cooldown = std::clamp(0.45f / std::max(0.3f, speed), 0.2f, 1.2f);
    } else if (unarmed) {
        meleeRange = 2.0f;
        cooldown = 0.40f;
    }
    mImpl->meleeCooldown = cooldown;
    mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 7.0f);
    const Vec3 playerPos = PlayerPosition();
    const Vec3 origin = Add(playerPos, {0.0f, 1.2f * mImpl->playerScale, 0.0f});
    const Vec3 forward = Normalize({std::sin(mImpl->yaw), 0.0f, -std::cos(mImpl->yaw)});
    size_t best = mImpl->npcs.size();
    float bestDist = meleeRange + 1.0e-4f;
    for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
        if (!mImpl->npcs[i].alive || mImpl->npcs[i].disabled || mImpl->npcs[i].movedAway)
            continue;
        const Vec3 pos = NpcPosition(mImpl->npcs[i]);
        const Vec3 delta{pos.x - playerPos.x, 0.0f, pos.z - playerPos.z};
        const float dist = Length(delta);
        if (dist > meleeRange || std::fabs(pos.y - playerPos.y) > 1.0f)
            continue;
        if (dist > 1.0e-4f) {
            const float dot = (delta.x * forward.x + delta.z * forward.z) / dist;
            if (dot < 0.1f)
                continue;
        }
        const Vec3 target{pos.x, pos.y + kNpcMeleeHeight, pos.z};
        if (!mImpl->HasClearLineToNpc(origin, target, i))
            continue;
        if (dist < bestDist) {
            bestDist = dist;
            best = i;
        }
    }
    if (best == mImpl->npcs.size())
        return false;
    NpcEntry &targetNpc = mImpl->npcs[best];
    const std::string name = targetNpc.name;
    float damage = kMeleeDamage;
    bool skipHealthDamage = false;
    if (mImpl->isWerewolf) {
        const float skillValue = RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillHandToHand);
        if (mImpl->rpgRules) {
            const float agility = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility);
            const float luck = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck);
            const float targetEvasion = mImpl->NpcEvasion(targetNpc);
            const float chance = RpgSystem::HitChance(skillValue, agility, luck, mImpl->stats.stamina,
                                                      mImpl->stats.maxStamina, targetEvasion);
            mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
            const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
            const bool hit = chance > 0.0f && (chance >= 100.0f || roll < chance);
            if (!hit) {
                ShowMessage("Claw missed " + targetNpc.name);
                return true;
            }
        }
        const float minStrike = mImpl->GameSettingFloat("fMinHandToHandMult", 0.1f);
        const float maxStrike = mImpl->GameSettingFloat("fMaxHandToHandMult", 0.5f);
        const float healthPer = mImpl->GameSettingFloat("fHandtoHandHealthPer", 0.1f);
        double clawMult = 25.0;
        (void)mImpl->GetGlobalValue("werewolfclawmult", clawMult);
        damage = skillValue * (minStrike + (maxStrike - minStrike)) * static_cast<float>(clawMult) * healthPer;
        damage = std::max(1.0f, RpgSystem::MitigateDamage(damage, targetNpc.armorRating));
        mImpl->AddSkillUseInternal(RpgSkillHandToHand, 0.25f);
    } else if (mImpl->rpgRules) {
        const int skillIndex = weapon != nullptr ? RpgSystem::WeaponSkillForType(weapon->weapon.type)
                                                 : RpgSkillHandToHand;
        const float skillValue = RpgSystem::EffectiveSkill(mImpl->rpg, skillIndex);
        const float agility = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility);
        const float luck = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck);
        const float targetEvasion = mImpl->NpcEvasion(targetNpc);
        const float chance = RpgSystem::HitChance(skillValue, agility, luck, mImpl->stats.stamina,
                                                  mImpl->stats.maxStamina, targetEvasion) +
                             RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::FortifyAttack) -
                             RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Blind);
        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
        const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
        const bool hit = chance > 0.0f && (chance >= 100.0f || roll < chance);
        if (!hit) {
            ShowMessage((unarmed ? "Punch missed " : "Attack missed ") + targetNpc.name);
            return true;
        }
        const float strength = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrStrength);
        if (weapon != nullptr) {
            float bestDamage = 0.0f;
            for (int attackType = 0; attackType < 3; ++attackType)
                bestDamage = std::max(bestDamage, RpgSystem::WeaponDamage(weapon->weapon, attackType, 1.0f, strength));
            damage = RpgSystem::MitigateDamage(bestDamage, targetNpc.armorRating);
            mImpl->AddSkillUseInternal(skillIndex, 0.25f);
        } else {
            damage = RpgSystem::HandToHandDamage(skillValue, strength);
            mImpl->AddSkillUseInternal(RpgSkillHandToHand, 0.25f);
            if (targetNpc.fatigue > 0.0f) {
                targetNpc.fatigue = std::max(0.0f, targetNpc.fatigue - damage * 2.0f);
                skipHealthDamage = true; // hand-to-hand hits fatigue first, not health
                if (targetNpc.fatigue <= 0.0f && targetNpc.knockoutTimer <= 0.0f) {
                    targetNpc.knockoutTimer = 3.0f;
                    if (!targetNpc.hostile && !targetNpc.assaultReported) {
                        targetNpc.assaultReported = true;
                        if (mImpl->HasWitness(NpcPosition(targetNpc), 15.0f))
                            AddBounty(40, "assault");
                    }
                    VfxEvent vfx;
                    vfx.kind = VfxEvent::Kind::HitSpark;
                    vfx.position = Add(NpcPosition(targetNpc), {0.0f, 1.15f, 0.0f});
                    vfx.r = 1.0f;
                    vfx.g = 0.9f;
                    vfx.b = 0.5f;
                    vfx.radius = 0.7f;
                    mImpl->pendingVfx.push_back(vfx);
                    if (mImpl->pendingVfx.size() > 64)
                        mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
                    mImpl->hitMarkerTimer = 0.25f;
                    const std::string knockedRef = targetNpc.refEditorId;
                    mImpl->SyncNpcSnapshots();
                    mImpl->TriggerObjectEvent(knockedRef, "onknockout");
                    ShowMessage(name + " is knocked out");
                    return true;
                }
            } else {
                damage = RpgSystem::MitigateDamage(damage, targetNpc.armorRating);
            }
        }
    }
    if (mImpl->sneaking && !targetNpc.hostile && !targetNpc.assaultReported && mImpl->rpgRules) {
        // Sneak attack: unaware target takes double damage and trains Sneak.
        damage *= 2.0f;
        mImpl->AddSkillUseInternal(RpgSkillSneak, 1.0f);
    }
    mImpl->OnPlayerStrikeEnchantment(best);
    mImpl->DamageEquippedCondition("weapon");
    if (!targetNpc.hostile && !targetNpc.assaultReported) {
        targetNpc.assaultReported = true;
        if (mImpl->HasWitness(NpcPosition(targetNpc), 15.0f))
            AddBounty(40, "assault");
    }
    {
        VfxEvent vfx;
        vfx.kind = VfxEvent::Kind::HitSpark;
        vfx.position = Add(NpcPosition(targetNpc), {0.0f, 1.15f, 0.0f});
        vfx.r = 1.0f;
        vfx.g = 0.76f;
        vfx.b = 0.36f;
        vfx.radius = 0.7f;
        mImpl->pendingVfx.push_back(vfx);
        if (mImpl->pendingVfx.size() > 64)
            mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
    }
    if (skipHealthDamage) {
        mImpl->hitMarkerTimer = 0.25f;
        mImpl->SyncNpcSnapshots();
        return true;
    }
    const bool defeated = mImpl->DamageNpc(best, damage, forward);
    mImpl->hitMarkerTimer = 0.25f;
    if (defeated) {
        AddXp(kNpcXpReward);
        ShowMessage(name + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
        mImpl->SyncNpcSnapshots();
    }
    return true;
}

bool GameSession::IsMarksmanEquipped() const
{
    if (!IsInitialized() || mImpl->world == nullptr)
        return false;
    auto it = mImpl->equipment.find("weapon");
    if (it == mImpl->equipment.end() || it->second.empty())
        it = mImpl->equipment.find("WEAP");
    if (it == mImpl->equipment.end())
        return false;
    const EsmObject *weapon = mImpl->world->esm.FindObjectByEditorId(it->second);
    return weapon != nullptr && weapon->type == "WEAP" && weapon->weapon.present && weapon->weapon.type >= 9 &&
           weapon->weapon.type <= 13;
}

float GameSession::BlockTimer() const { return mImpl ? mImpl->blockTimer : 0.0f; }

bool GameSession::Block()
{
    if (!IsInitialized() || mImpl->stats.dead || IsParalyzed())
        return false;
    if (mImpl->blockCooldown > 0.0f)
        return false;
    mImpl->blockTimer = 0.65f;
    mImpl->blockCooldown = 0.85f;
    mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 2.0f);
    return true;
}

bool GameSession::MarksmanAttack(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (mImpl->stats.dead)
        return Fail(error, "cannot attack while dead");
    if (mImpl->meleeCooldown > 0.0f)
        return Fail(error, "attack is on cooldown");
    const EsmObject *weapon = nullptr;
    {
        auto it = mImpl->equipment.find("weapon");
        if (it == mImpl->equipment.end() || it->second.empty())
            it = mImpl->equipment.find("WEAP");
        if (it != mImpl->equipment.end() && !it->second.empty())
            weapon = mImpl->world->esm.FindObjectByEditorId(it->second);
    }
    if (weapon == nullptr || weapon->type != "WEAP" || !weapon->weapon.present || weapon->weapon.type < 9 ||
        weapon->weapon.type > 13)
        return Fail(error, "no marksman weapon equipped");
    const bool needsAmmo = weapon->weapon.type <= 10;
    std::string ammoId;
    if (needsAmmo) {
        const auto ammoIt = mImpl->equipment.find("ammo");
        if (ammoIt == mImpl->equipment.end() || ammoIt->second.empty() || ItemCount(ammoIt->second) <= 0)
            return Fail(error, "no ammunition equipped");
        ammoId = ammoIt->second;
    } else if (ItemCount(weapon->editorId) <= 0) {
        return Fail(error, "no throwing weapon left");
    }
    const float speed = weapon->weapon.speed > 0.0f ? weapon->weapon.speed : 1.0f;
    mImpl->meleeCooldown = std::clamp(0.55f / std::max(0.3f, speed), 0.25f, 1.5f);
    mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - 5.0f);
    if (needsAmmo)
        RemoveItem(ammoId, 1);
    else
        RemoveItem(weapon->editorId, 1);

    const Vec3 origin = Add(PlayerPosition(), {0.0f, kEyeHeight * mImpl->playerScale, 0.0f});
    const Vec3 dir = Normalize(ForwardFromYawPitch(mImpl->yaw, mImpl->pitch));
    const Vec3 rayVec = Scale(dir, kWeaponRange);
    const RayHit worldHit = mImpl->world->physics.CastRay(origin, rayVec);
    float bestFraction = worldHit.hit ? worldHit.fraction : 1.0f;
    size_t hitNpc = mImpl->npcs.size();
    if (worldHit.hit) {
        const auto it = mImpl->bodyToNpc.find(worldHit.body.value);
        if (it != mImpl->bodyToNpc.end() && it->second < mImpl->npcs.size() && mImpl->npcs[it->second].alive)
            hitNpc = it->second;
    }
    if (hitNpc == mImpl->npcs.size()) {
        for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
            if (!mImpl->npcs[i].alive || mImpl->npcs[i].disabled || mImpl->npcs[i].movedAway)
                continue;
            const Vec3 pos = NpcPosition(mImpl->npcs[i]);
            const Vec3 mn{pos.x - kNpcRadius, pos.y, pos.z - kNpcRadius};
            const Vec3 mx{pos.x + kNpcRadius, pos.y + kNpcHeight, pos.z + kNpcRadius};
            float t = 0.0f;
            if (RayAabbFraction(origin, rayVec, mn, mx, t) && t < bestFraction - 1.0e-4f) {
                bestFraction = t;
                hitNpc = i;
            }
        }
    }
    if (hitNpc >= mImpl->npcs.size()) {
        ShowMessage("Marksman shot missed");
        return true;
    }
    NpcEntry &targetNpc = mImpl->npcs[hitNpc];
    const std::string targetName = targetNpc.name;
    float damage = RpgSystem::WeaponDamage(
        weapon->weapon, 0, 1.0f,
        mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrStrength) : 40.0f);
    if (mImpl->rpgRules) {
        const int skillIndex = RpgSystem::WeaponSkillForType(weapon->weapon.type);
        const float skillValue = RpgSystem::EffectiveSkill(mImpl->rpg, skillIndex);
        const float agility = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility);
        const float luck = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck);
        const float targetEvasion = mImpl->NpcEvasion(targetNpc);
        const float chance = RpgSystem::HitChance(skillValue, agility, luck, mImpl->stats.stamina,
                                                  mImpl->stats.maxStamina, targetEvasion) +
                             RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::FortifyAttack) -
                             RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Blind);
        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
        const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
        mImpl->AddSkillUseInternal(skillIndex, 0.5f);
        if (!(chance > 0.0f && (chance >= 100.0f || roll < chance))) {
            ShowMessage("Shot missed " + targetNpc.name);
            return true;
        }
        damage = RpgSystem::MitigateDamage(damage, targetNpc.armorRating);
    }
    if (!targetNpc.hostile && !targetNpc.assaultReported) {
        targetNpc.assaultReported = true;
        if (mImpl->HasWitness(NpcPosition(targetNpc), 15.0f))
            AddBounty(40, "assault");
    }
    {
        VfxEvent vfx;
        vfx.kind = VfxEvent::Kind::HitSpark;
        vfx.position = Add(NpcPosition(targetNpc), {0.0f, 1.15f, 0.0f});
        vfx.r = 1.0f;
        vfx.g = 0.76f;
        vfx.b = 0.36f;
        vfx.radius = 0.7f;
        mImpl->pendingVfx.push_back(vfx);
        if (mImpl->pendingVfx.size() > 64)
            mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
    }
    mImpl->OnPlayerStrikeEnchantment(hitNpc);
    mImpl->DamageEquippedCondition("weapon");
    const bool defeated = mImpl->DamageNpc(hitNpc, damage, dir);
    mImpl->hitMarkerTimer = 0.25f;
    ShowMessage("Shot " + targetName + " for " + std::to_string(static_cast<int>(std::max(1.0f, damage))) + " damage");
    if (defeated) {
        AddXp(kNpcXpReward);
        ShowMessage(targetName + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
        mImpl->SyncNpcSnapshots();
    }
    return true;
}

bool GameSession::Reload()
{
    if (!IsInitialized() || mImpl->stats.dead || mImpl->reloading)
        return false;
    if (mImpl->magazineAmmo >= mImpl->magazineSize)
        return false;
    mImpl->reloading = true;
    mImpl->reloadTimer = kReloadDuration;
    ShowMessage("Reloading...");
    return true;
}

void GameSession::Update(float deltaSeconds)
{
    if (!IsInitialized())
        return;
    if (!Finite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;
    mImpl->lastUpdateDelta = deltaSeconds;
    mImpl->inUpdate = true;
    const float prevHour = mImpl->gameHour;
    if (deltaSeconds > 0.0f) {
        const float advanced = mImpl->gameHour + deltaSeconds * mImpl->timeScale / 3600.0f;
        if (advanced >= 24.0f) {
            mImpl->gameDay += static_cast<int>(std::floor(advanced / 24.0f));
            mImpl->usedPowers.clear();
        }
        mImpl->gameHour = NormalizeHour(advanced);
    }
    if (!mImpl->weatherManual &&
        static_cast<int>(std::floor(mImpl->gameHour / 2.0f)) != static_cast<int>(std::floor(prevHour / 2.0f)))
        mImpl->RefreshWeatherFromRegion(false);
    if (mImpl->weatherTransition < 1.0f)
        mImpl->weatherTransition = std::min(1.0f, mImpl->weatherTransition + std::max(0.0f, deltaSeconds) / 3.0f);

    if (mImpl->reloading) {
        mImpl->reloadTimer -= deltaSeconds;
        if (mImpl->reloadTimer <= 0.0f) {
            mImpl->reloadTimer = 0.0f;
            mImpl->reloading = false;
            mImpl->magazineAmmo = mImpl->magazineSize;
            ShowMessage("Reloaded");
        }
    }
    mImpl->recoilOffset = std::max(0.0f, mImpl->recoilOffset - 0.18f * deltaSeconds);
    mImpl->hitMarkerTimer = std::max(0.0f, mImpl->hitMarkerTimer - deltaSeconds);
    mImpl->meleeCooldown = std::max(0.0f, mImpl->meleeCooldown - deltaSeconds);
    auto appendSceneLog = [&](Impl::ActiveSceneState &sc, const std::string &line) {
        sc.log.push_back(line);
        mImpl->sceneHistoryLog.push_back(line);
    };
    for (Impl::ActiveSceneState &sc : mImpl->activeScenes) {
        if (!sc.active)
            continue;
        const uint32_t totalPhases =
            sc.scene.phases.empty() ? 1u : static_cast<uint32_t>(sc.scene.phases.size());
        if (sc.currentPhase < sc.scene.phases.size() && !sc.scene.phases[sc.currentPhase].conditions.empty()) {
            const SkyrimConditionContext ctx = mImpl->MakeSkyrimConditionContext(nullptr);
            if (!SkyrimConditionsPass(sc.scene.phases[sc.currentPhase].conditions, ctx)) {
                ++sc.currentPhase;
                if (sc.currentPhase >= totalPhases) {
                    appendSceneLog(sc, "[SCEN:" + sc.scene.editorId + "] Scene completed");
                    sc.active = false;
                }
                continue;
            }
        }
        bool phaseComplete = true;
        for (size_t i = 0; i < sc.scene.actions.size() && i < sc.actionStates.size(); ++i) {
            const EsmSceneAction &act = sc.scene.actions[i];
            auto &st = sc.actionStates[i];
            if (st.completed)
                continue;
            const bool inPhase = (sc.currentPhase >= act.startPhase && sc.currentPhase <= act.endPhase) ||
                                 (act.startPhase == 0 && act.endPhase == 0 && sc.currentPhase == 0);
            if (!inPhase)
                continue;
            if (!st.started && !act.conditions.empty()) {
                const std::string actorKey = mImpl->ResolveSceneActorRef(sc, act.actorAliasId);
                const NpcEntry *actorNpc = !actorKey.empty() ? mImpl->FindNpcByAnyKey(actorKey) : nullptr;
                const SkyrimConditionContext ctx = mImpl->MakeSkyrimConditionContext(actorNpc);
                if (!SkyrimConditionsPass(act.conditions, ctx)) {
                    st.started = true;
                    st.completed = true;
                    ++sc.actionsCompleted;
                    continue;
                }
            }
            if (!st.started) {
                st.started = true;
                st.resolvedActorRef = mImpl->ResolveSceneActorRef(sc, act.actorAliasId);
                NpcEntry *actorNpc =
                    !st.resolvedActorRef.empty() ? mImpl->FindNpcByAnyKey(st.resolvedActorRef) : nullptr;
                if (act.type == EsmSceneAction::Timer) {
                    st.remainingSeconds = std::max(0.0f, act.timerSeconds);
                    appendSceneLog(sc, "[SCEN:" + sc.scene.editorId + "] Timer '" + act.name + "' started");
                } else if (act.type == EsmSceneAction::Dialogue) {
                    std::string spokenText;
                    if (mImpl->world != nullptr && act.topicFormId != 0) {
                        const EsmDialogue *topicDial = nullptr;
                        for (const EsmDialogue &d : mImpl->world->esm.dialogues) {
                            if (d.formId == act.topicFormId) {
                                topicDial = &d;
                                break;
                            }
                        }
                        if (topicDial != nullptr) {
                            DialogueActor dActor;
                            if (actorNpc != nullptr) {
                                dActor = mImpl->MakeDialogueActor(*actorNpc);
                            } else {
                                dActor.refEditorId = st.resolvedActorRef;
                                dActor.name = st.resolvedActorRef;
                            }
                            const DialogueWorldState ws = mImpl->MakeDialogueWorldState(actorNpc);
                            std::string scriptText;
                            std::string soundPath;
                            const EsmDialogueInfo *matchedInfo = nullptr;
                            if (mImpl->dialogueSystem.FindResponse(topicDial->editorId, dActor, ws, spokenText,
                                                                   scriptText, nullptr, &soundPath, &matchedInfo)) {
                                mImpl->QueueVoiceSound(soundPath);
                                mImpl->RunDialogueScript(scriptText);
                                if (matchedInfo != nullptr && matchedInfo->vmad.present &&
                                    !matchedInfo->vmad.fragments.empty()) {
                                    (void)mImpl->ExecuteVmadChain(matchedInfo->vmad, std::string(),
                                                                  "SCEN:INFO:" + topicDial->editorId, -1,
                                                                  st.resolvedActorRef);
                                }
                            }
                        }
                    }
                    std::string entry = "[SCEN:" + sc.scene.editorId + "] Dialogue '" + act.name +
                                        "' actor=" + std::to_string(act.actorAliasId);
                    if (!spokenText.empty())
                        entry += " line=\"" + spokenText + "\"";
                    appendSceneLog(sc, entry);
                    st.completed = true;
                    ++sc.actionsCompleted;
                    continue;
                } else if (act.type == EsmSceneAction::Package) {
                    const EsmObject *packObj =
                        (mImpl->world != nullptr && act.packageFormId != 0)
                            ? mImpl->world->esm.FindObject(act.packageFormId)
                            : nullptr;
                    if (actorNpc != nullptr && packObj != nullptr) {
                        actorNpc->aiPackage = packObj->editorId.empty() ? "Package" : packObj->editorId;
                        actorNpc->aiPackageDone = false;
                        if (packObj->vmad.present) {
                            (void)mImpl->ExecuteVmadChain(packObj->vmad, std::string(),
                                                          "SCEN:PACK:" + packObj->editorId, -1,
                                                          actorNpc->refEditorId);
                        }
                        if (packObj->skyrimPackage.present && actorNpc->hasAgent && mImpl->navMesh.IsBaked()) {
                            for (const EsmSkyrimPackageLocation &loc : packObj->skyrimPackage.locations) {
                                if (loc.type == 0 && loc.formId != 0) {
                                    if (const EsmRef *ref = mImpl->world->esm.FindRef(loc.formId)) {
                                        const Vec3 goal = GameToEnginePoint(ref->position);
                                        Vec3 snapped{};
                                        if (mImpl->navMesh.FindNearestPoint(goal, snapped, 2.0f)) {
                                            actorNpc->aiPackage = "Travel";
                                            actorNpc->packageGoal = snapped;
                                            actorNpc->hasPackageGoal = true;
                                            actorNpc->agent.SetPatrolPoints({snapped});
                                            st.waitForPackageDone = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    } else if (packObj != nullptr && packObj->vmad.present) {
                        (void)mImpl->ExecuteVmadChain(packObj->vmad, std::string(),
                                                      "SCEN:PACK:" + packObj->editorId, -1,
                                                      st.resolvedActorRef);
                    }
                    std::string entry = "[SCEN:" + sc.scene.editorId + "] Package '" + act.name +
                                        "' actor=" + std::to_string(act.actorAliasId);
                    if (packObj != nullptr && !packObj->editorId.empty())
                        entry += " pkg=" + packObj->editorId;
                    appendSceneLog(sc, entry);
                    if (!st.waitForPackageDone) {
                        st.completed = true;
                        ++sc.actionsCompleted;
                        continue;
                    }
                }
            }
            if (act.type == EsmSceneAction::Timer) {
                st.remainingSeconds -= deltaSeconds;
                if (st.remainingSeconds <= 0.0f) {
                    st.remainingSeconds = 0.0f;
                    st.completed = true;
                    ++sc.actionsCompleted;
                    appendSceneLog(sc, "[SCEN:" + sc.scene.editorId + "] Timer '" + act.name + "' finished");
                } else {
                    phaseComplete = false;
                }
            } else if (act.type == EsmSceneAction::Package && st.waitForPackageDone) {
                st.packageElapsed += deltaSeconds;
                NpcEntry *actorNpc =
                    !st.resolvedActorRef.empty() ? mImpl->FindNpcByAnyKey(st.resolvedActorRef) : nullptr;
                if (actorNpc == nullptr || actorNpc->aiPackageDone || st.packageElapsed >= 5.0f) {
                    st.completed = true;
                    ++sc.actionsCompleted;
                } else {
                    phaseComplete = false;
                }
            }
        }
        if (phaseComplete) {
            ++sc.currentPhase;
            if (sc.currentPhase >= totalPhases) {
                appendSceneLog(sc, "[SCEN:" + sc.scene.editorId + "] Scene completed");
                sc.active = false;
            }
        }
    }
    mImpl->blockTimer = std::max(0.0f, mImpl->blockTimer - deltaSeconds);
    mImpl->blockCooldown = std::max(0.0f, mImpl->blockCooldown - deltaSeconds);
    if (mImpl->persistentPexVm)
        mImpl->persistentPexVm->Tick(deltaSeconds);
    if (!mImpl->obScriptInstances.empty() && deltaSeconds > 0.0f) {
        const ObScriptHost obHost = mImpl->MakeObScriptHost();
        const std::string block = (mImpl->chargenMenu != ChargenMenu::None || mImpl->uiMenuOpen ||
                                   mImpl->dialogue.active || mImpl->modalMessageOpen)
                                      ? "MenuMode"
                                      : "GameMode";
        std::vector<std::string> keys;
        keys.reserve(mImpl->obScriptInstances.size());
        for (const auto &kv : mImpl->obScriptInstances)
            keys.push_back(kv.first);
        for (const std::string &k : keys) {
            auto oit = mImpl->obScriptInstances.find(k);
            if (oit != mImpl->obScriptInstances.end())
                ObScriptVm::ExecuteInstance(oit->second, obHost, block);
        }
    }
    mImpl->sayRemaining = std::max(0.0f, mImpl->sayRemaining - deltaSeconds * (mImpl->fastScriptTimers ? 30.0f : 1.0f));
    if (mImpl->fadeAlpha != mImpl->fadeTarget) {
        const float step = mImpl->fadeRate * deltaSeconds;
        if (mImpl->fadeAlpha < mImpl->fadeTarget)
            mImpl->fadeAlpha = std::min(mImpl->fadeTarget, mImpl->fadeAlpha + step);
        else
            mImpl->fadeAlpha = std::max(mImpl->fadeTarget, mImpl->fadeAlpha - step);
    }
    for (auto soundIt = mImpl->playingSounds.begin(); soundIt != mImpl->playingSounds.end();) {
        soundIt->second -= deltaSeconds;
        if (soundIt->second <= 0.0f)
            soundIt = mImpl->playingSounds.erase(soundIt);
        else
            ++soundIt;
    }

    if (deltaSeconds > 0.0f && !mImpl->stats.dead && mImpl->world != nullptr) {
        // Movement-based fatigue drain (walking, running, swimming, jumping) and idle recovery.
        const Vec3 playerPos = PlayerPosition();
        float moved = 0.0f;
        if (mImpl->hasLastStaminaPos)
            moved = Length(Sub(playerPos, mImpl->lastStaminaPos));
        if (moved > 2.5f)
            moved = 0.0f; // teleports/cell loads must not drain fatigue
        mImpl->lastStaminaPos = playerPos;
        mImpl->hasLastStaminaPos = true;
        const float speed = moved / deltaSeconds;
        if (speed > 0.25f) {
            const float normalized = std::clamp(speed / 4.3f, 0.0f, 1.5f);
            const float drain = (0.6f + 2.4f * normalized) * deltaSeconds * (mImpl->swimming ? 1.4f : 1.0f);
            mImpl->stats.stamina = std::max(0.0f, mImpl->stats.stamina - drain);
            mImpl->staminaIdleTimer = 0.0f;
        } else {
            mImpl->staminaIdleTimer += deltaSeconds;
            if (mImpl->staminaIdleTimer >= 0.6f) {
                const float endurance =
                    mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrEndurance) : 40.0f;
                const float regen = (4.0f + endurance * 0.08f) * deltaSeconds;
                mImpl->stats.stamina = std::min(mImpl->stats.maxStamina, mImpl->stats.stamina + regen);
            }
        }
    }
    if (!mImpl->rpg.activeEffects.empty() && deltaSeconds > 0.0f) {
        RpgVitals vitals = mImpl->ReadVitals();
        RpgSystem::UpdateEffects(mImpl->rpg, vitals, deltaSeconds);
        mImpl->WriteVitals(vitals);
        if (mImpl->rpgRules)
            mImpl->SyncDerivedStats(false);
    }
    if (deltaSeconds > 0.0f) {
        mImpl->UpdateVampireAndHazards(deltaSeconds);
        mImpl->UpdateBoundItems(deltaSeconds);
    }
    mImpl->UpdateRestock();
    if (mImpl->HasCorprusInternal() && deltaSeconds > 0.0f && !mImpl->fastScriptTimers) {
        mImpl->corprusDays += deltaSeconds * mImpl->timeScale / 86400.0f;
        while (mImpl->corprusDays >= 1.0f) {
            mImpl->corprusDays -= 1.0f;
            for (int attribute : {RpgAttrStrength, RpgAttrWillpower, RpgAttrAgility, RpgAttrSpeed, RpgAttrEndurance,
                                  RpgAttrPersonality}) {
                float &value = mImpl->rpg.attributes[static_cast<size_t>(attribute)];
                value = std::max(1.0f, value - 1.0f);
            }
            mImpl->SyncDerivedStats(false);
            PushNotification(mImpl->notifications, "Corprus weakens you...");
        }
    }
    mImpl->UpdateDoors(deltaSeconds);
    mImpl->TickScripts(deltaSeconds);

    const Vec3 playerPos = PlayerPosition();
    const bool playerAlive = !mImpl->stats.dead;
    for (size_t npcIndex = 0; npcIndex < mImpl->npcs.size(); ++npcIndex) {
        NpcEntry &npc = mImpl->npcs[npcIndex];
        if (npc.summoned && npc.alive) {
            npc.summonTimer -= deltaSeconds;
            if (npc.summonTimer <= 0.0f) {
                npc.alive = false;
                npc.health = 0.0f;
                mImpl->SetRefEnabledInternal(npc.refEditorId, false);
                mImpl->SyncNpcSnapshots();
                continue;
            }
        }
        if (!npc.alive || npc.movedAway || (npc.disabled && !npc.projected && npc.skyrimPackageIndex != -2) ||
            (npc.disabled && npc.skyrimPackages.empty()))
            continue;
        if (!npc.skyrimPackages.empty() &&
            !(mImpl->world->esm.format == EsmPlugin::Starfield && !npc.config.patrolPoints.empty()))
            mImpl->UpdateSkyrimNpcPackageSchedule(npc);
        else if (mImpl->world->esm.format != EsmPlugin::Starfield)
            mImpl->UpdateNpcPackageSchedule(npc);
        if (npc.disabled)
            continue;
        if (npc.knockoutTimer > 0.0f) {
            npc.knockoutTimer = std::max(0.0f, npc.knockoutTimer - deltaSeconds);
            npc.fatigue = std::min(npc.maxFatigue, npc.fatigue + 8.0f * deltaSeconds);
            if (npc.characterIndex < mImpl->world->characterInstances.size()) {
                CharacterInstance &ci = mImpl->world->characterInstances[npc.characterIndex];
                ci.speed = 0.0f;
                ci.attacking = false;
            }
            continue;
        }
        if (npc.soulTrapTimer > 0.0f) {
            npc.soulTrapTimer = std::max(0.0f, npc.soulTrapTimer - deltaSeconds);
            if (npc.soulTrapTimer <= 0.0f)
                npc.soulTrapped = false;
        }
        mImpl->TickNpcEffects(npc, deltaSeconds);
        if (!npc.alive || npc.disabled || !npc.hasAgent) {
            if (npc.alive && !npc.disabled && !npc.hasAgent &&
                mImpl->world->esm.format == EsmPlugin::Starfield &&
                npc.config.patrolPoints.size() > 1) {
                const size_t n = npc.config.patrolPoints.size();
                const size_t targetIdx = (static_cast<size_t>(npc.packageIndex >= 0 ? npc.packageIndex : 1)) % n;
                const Vec3 target = npc.config.patrolPoints[targetIdx];
                const Vec3 cur = npc.staticPosition;
                const float dx = target.x - cur.x;
                const float dz = target.z - cur.z;
                const float dist = std::sqrt(dx * dx + dz * dz);
                constexpr float kWalkSpeed = 1.2f;
                const float step = kWalkSpeed * deltaSeconds;
                Vec3 next = cur;
                float speed = 0.0f;
                float yaw = 0.0f;
                if (dist > 0.05f) {
                    const float inv = 1.0f / dist;
                    const float move = std::min(step, dist);
                    next.x = cur.x + dx * inv * move;
                    next.z = cur.z + dz * inv * move;
                    yaw = std::atan2(dx, dz);
                    speed = kWalkSpeed;
                }
                if (dist <= step + 0.05f)
                    npc.packageIndex = static_cast<int>((targetIdx + 1) % n);
                npc.staticPosition = next;
                if (npc.instanceIndex < mImpl->world->cell.instances.size()) {
                    GameInstance &gi = mImpl->world->cell.instances[npc.instanceIndex];
                    gi.position = next;
                    gi.rotation = Quat{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
                    if (gi.body.IsValid())
                        mImpl->world->physics.SetBodyPosition(gi.body, next);
                }
                if (npc.characterIndex < mImpl->world->characterInstances.size()) {
                    CharacterInstance &ci = mImpl->world->characterInstances[npc.characterIndex];
                    ci.speed = speed;
                }
            }
            continue;
        }
        if (mImpl->NpcHasEffect(npc, RpgEffect::Paralyze)) {
            if (npc.characterIndex < mImpl->world->characterInstances.size()) {
                CharacterInstance &ci = mImpl->world->characterInstances[npc.characterIndex];
                ci.speed = 0.0f;
                ci.attacking = false;
            }
            continue;
        }
        if (mImpl->NpcHasEffect(npc, RpgEffect::Burden) && mImpl->NpcEffectMagnitude(npc, RpgEffect::Burden) > 0.0f) {
            if (npc.characterIndex < mImpl->world->characterInstances.size()) {
                CharacterInstance &ci = mImpl->world->characterInstances[npc.characterIndex];
                ci.speed = 0.0f;
                ci.attacking = false;
            }
            continue;
        }
        GameInstance *inst = npc.instanceIndex < mImpl->world->cell.instances.size()
                                 ? &mImpl->world->cell.instances[npc.instanceIndex]
                                 : nullptr;
        const BodyId ignoreBody = inst != nullptr ? inst->body : BodyId{};
        bool effectiveHostile = npc.hostile;
        if (mImpl->NpcHasEffect(npc, RpgEffect::CalmHumanoid) || mImpl->NpcHasEffect(npc, RpgEffect::CalmCreature) ||
            mImpl->NpcHasEffect(npc, RpgEffect::DemoralizeHumanoid) ||
            mImpl->NpcHasEffect(npc, RpgEffect::DemoralizeCreature) ||
            mImpl->NpcHasEffect(npc, RpgEffect::CommandHumanoid) ||
            mImpl->NpcHasEffect(npc, RpgEffect::CommandCreature))
            effectiveHostile = false;
        if (mImpl->NpcHasEffect(npc, RpgEffect::FrenzyHumanoid) || mImpl->NpcHasEffect(npc, RpgEffect::FrenzyCreature))
            effectiveHostile = true;
        if (effectiveHostile && mImpl->rpgRules && RpgSystem::HasEffect(mImpl->rpg, RpgEffect::TurnUndead)) {
            const EsmObject *npcBase = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
            if (npcBase != nullptr && npcBase->type == "CREA" && !npc.summoned)
                effectiveHostile = false;
        }
        const bool npcTarget = playerAlive && (effectiveHostile || mImpl->genre == GenreMode::Shooter);
        Vec3 agentTarget = playerPos;
        bool agentTargetAlive = npcTarget;
        if (!npc.followRef.empty() && mImpl->navMesh.IsBaked()) {
            double gx = 0.0, gy = 0.0, gz = 0.0;
            if (mImpl->ScriptTargetPosition(npc.followRef, true, gx, gy, gz)) {
                const Vec3 followPos =
                    GameToEnginePoint({static_cast<float>(gx), static_cast<float>(gy), static_cast<float>(gz)});
                if (!npc.hasFollowTarget || Length(Sub(followPos, npc.followLastTarget)) > 0.5f) {
                    npc.agent.SetTravelGoal(followPos);
                    npc.followLastTarget = followPos;
                    npc.hasFollowTarget = true;
                }
                agentTarget = followPos;
                agentTargetAlive = false;
            }
        }
        size_t summonHostile = mImpl->npcs.size();
        if (npc.summoned) {
            float bestSummonDist = 16.0f;
            for (size_t j = 0; j < mImpl->npcs.size(); ++j) {
                if (j == npcIndex || !mImpl->npcs[j].alive || mImpl->npcs[j].disabled || !mImpl->npcs[j].hostile)
                    continue;
                const float d = Length(Sub(NpcPosition(mImpl->npcs[j]), NpcPosition(npc)));
                if (d < bestSummonDist) {
                    bestSummonDist = d;
                    summonHostile = j;
                }
            }
            if (summonHostile < mImpl->npcs.size()) {
                const Vec3 goal = NpcPosition(mImpl->npcs[summonHostile]);
                if (!npc.hasSummonGoal || Length(Sub(goal, npc.summonGoal)) > 0.75f) {
                    npc.summonGoal = goal;
                    npc.hasSummonGoal = true;
                    npc.agent.SetTravelGoal(goal);
                }
            } else if (Length(Sub(playerPos, NpcPosition(npc))) > 4.0f) {
                if (!npc.hasSummonGoal || Length(Sub(playerPos, npc.summonGoal)) > 0.75f) {
                    npc.summonGoal = playerPos;
                    npc.hasSummonGoal = true;
                    npc.agent.SetTravelGoal(playerPos);
                }
            }
        }
        npc.agent.Update(deltaSeconds, agentTarget, agentTargetAlive, mImpl->world->physics, ignoreBody);
        if (npc.aiPackage == "Activate" && !npc.activateRef.empty()) {
            double gx = 0.0, gy = 0.0, gz = 0.0;
            if (mImpl->ScriptTargetPosition(npc.activateRef, true, gx, gy, gz)) {
                const Vec3 activatePos =
                    GameToEnginePoint({static_cast<float>(gx), static_cast<float>(gy), static_cast<float>(gz)});
                if (!npc.hasPackageGoal || Length(Sub(activatePos, npc.packageGoal)) > 0.35f) {
                    npc.packageGoal = activatePos;
                    npc.hasPackageGoal = true;
                    npc.agent.SetTravelGoal(activatePos);
                }
                if (Length(Sub(activatePos, npc.agent.Position())) <= 1.8f) {
                    const std::string ref = npc.activateRef;
                    const std::string refLower = LowerAscii(ref);
                    for (const GameInstance &gi : mImpl->world->cell.instances) {
                        if (gi.baseType == "DOOR" && LowerAscii(gi.refEditorId) == refLower) {
                            mImpl->SetDoorOpen(gi.refEditorId, true, false);
                            break;
                        }
                    }
                    mImpl->TriggerObjectEvent(ref, "onactivate");
                    npc.aiPackageDone = true;
                    npc.activateRef.clear();
                    npc.hasPackageGoal = false;
                    mImpl->SyncNpcSnapshots();
                }
            }
        } else if (npc.aiPackage == "Travel" && npc.hasPackageGoal &&
                   Length(Sub(npc.agent.Position(), npc.packageGoal)) <= 1.0f) {
            npc.aiPackageDone = true;
            mImpl->SyncNpcSnapshots();
        }
        if (inst != nullptr) {
            const Vec3 nextPos = npc.agent.Position();
            if (!npc.skyrimPackages.empty()) {
                const float mdx = nextPos.x - inst->position.x;
                const float mdz = nextPos.z - inst->position.z;
                if (mdx * mdx + mdz * mdz > 1.0e-6f) {
                    const float yaw = std::atan2(-mdx, -mdz);
                    inst->rotation = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yaw);
                    if (inst->body.IsValid())
                        mImpl->world->physics.SetBodyRotation(inst->body, inst->rotation);
                }
            }
            inst->position = nextPos;
            npc.staticPosition = inst->position;
            if (inst->body.IsValid()) {
                const float halfY = (inst->baseType == "CREA" ? 0.55f : 0.85f) * inst->scale;
                mImpl->world->physics.SetBodyPosition(
                    inst->body, {inst->position.x, inst->position.y + halfY, inst->position.z});
            }
        }
        npc.attackCooldown = std::max(0.0f, npc.attackCooldown - deltaSeconds);
        if (npc.summoned && npc.attackCooldown <= 0.0f && summonHostile < mImpl->npcs.size() &&
            mImpl->npcs[summonHostile].alive &&
            Length(Sub(NpcPosition(mImpl->npcs[summonHostile]), NpcPosition(npc))) <= 2.4f) {
            npc.attackCooldown = 1.6f;
            float damage = mImpl->NpcEffectiveAttackDamage(npc);
            if (npc.attackMax > npc.attackMin && npc.attackMin > 0.0f) {
                mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                const float roll = static_cast<float>((mImpl->rngState >> 8) & 0xffffu) / 65535.0f;
                damage = npc.attackMin + (npc.attackMax - npc.attackMin) * roll;
            }
            const Vec3 victimPos = NpcPosition(mImpl->npcs[summonHostile]);
            const std::string victimName = mImpl->npcs[summonHostile].name;
            VfxEvent vfx;
            vfx.kind = VfxEvent::Kind::HitSpark;
            vfx.position = Add(victimPos, {0.0f, 1.15f, 0.0f});
            vfx.r = 0.85f;
            vfx.g = 0.55f;
            vfx.b = 1.0f;
            vfx.radius = 0.7f;
            mImpl->pendingVfx.push_back(vfx);
            if (mImpl->pendingVfx.size() > 64)
                mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
            const bool summonDefeated = mImpl->DamageNpc(summonHostile, damage);
            mImpl->SyncNpcSnapshots();
            if (summonDefeated)
                ShowMessage(victimName + " defeated by your summon");
        }
        if (npc.attackCooldown <= 0.0f && playerAlive &&
            (effectiveHostile || mImpl->genre == GenreMode::Shooter)) {
            const NpcAgentState state = NpcState(npc);
            const float dist = Length(Sub(playerPos, NpcPosition(npc)));
            const float reach = 2.4f + (mImpl->NpcHasEffect(npc, RpgEffect::Levitate) ? 1.2f : 0.0f);
            if (dist < reach && (state == NpcAgentState::Chase || state == NpcAgentState::Strafe)) {
                npc.attackCooldown = 1.6f;
                float damage = mImpl->NpcEffectiveAttackDamage(npc);
                if (npc.attackMax > npc.attackMin && npc.attackMin > 0.0f) {
                    mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                    const float roll = static_cast<float>((mImpl->rngState >> 8) & 0xffffu) / 65535.0f;
                    damage = npc.attackMin + (npc.attackMax - npc.attackMin) * roll;
                }
                bool blindedMiss = false;
                if (mImpl->NpcHasEffect(npc, RpgEffect::Blind)) {
                    mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                    blindedMiss = static_cast<int>((mImpl->rngState >> 16) % 100u) < 50;
                }
                bool evadedMiss = false;
                if (!blindedMiss && mImpl->rpgRules) {
                    const float evade = std::clamp(
                        RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Sanctuary) +
                            RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Chameleon) +
                            (RpgSystem::HasEffect(mImpl->rpg, RpgEffect::Invisibility) ? 100.0f : 0.0f),
                        0.0f, 100.0f);
                    if (evade > 0.0f) {
                        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                        evadedMiss = static_cast<int>((mImpl->rngState >> 16) % 100u) < static_cast<int>(evade);
                    }
                }
                if (blindedMiss) {
                    ShowMessage(npc.name + " swings blindly and misses");
                } else if (evadedMiss) {
                    ShowMessage(npc.name + " misses you");
                } else {
                    bool blocked = mImpl->blockTimer > 0.0f;
                    if (blocked) {
                        float blockChance = 15.0f;
                        if (mImpl->rpgRules) {
                            const float blockSkill = RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillBlock);
                            const float agility = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility);
                            blockChance = 20.0f + blockSkill * 0.6f + agility * 0.25f;
                            for (const auto &slot : mImpl->equipment) {
                                if (slot.first == "shield" && !slot.second.empty()) {
                                    blockChance += 15.0f;
                                    break;
                                }
                            }
                        }
                        blockChance = std::clamp(blockChance, 5.0f, 95.0f);
                        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                        const int blockRoll = static_cast<int>((mImpl->rngState >> 16) % 100u);
                        blocked = blockRoll < static_cast<int>(blockChance);
                    }
                    if (blocked) {
                        mImpl->blockTimer = 0.0f;
                        if (mImpl->rpgRules)
                            mImpl->AddSkillUseInternal(RpgSkillBlock, 1.0f);
                        ShowMessage("Blocked " + npc.name + "'s attack");
                    } else {
                        if (mImpl->rpgRules) {
                            damage = RpgSystem::MitigateDamage(
                                damage, mImpl->PlayerArmorRating() + RpgSystem::ShieldMagnitude(mImpl->rpg));
                            std::vector<std::string> armorSlots;
                            for (const auto &entry : mImpl->equipment) {
                                if (entry.first == "weapon" || entry.first == "WEAP" || entry.first == "ARMO" ||
                                    entry.first == "AMMO")
                                    continue;
                                armorSlots.push_back(entry.first);
                            }
                            for (const std::string &slot : armorSlots)
                                mImpl->DamageEquippedCondition(slot);
                        }
                        mImpl->ApplyArmorStrikeEnchantment();
                        mImpl->ApplyPlayerDamage(damage);
                        mImpl->TryInfectFromNpcBaseInternal(npc.baseEditorId);
                    }
                }
            }
        }
        npc.magicka = std::min(npc.maxMagicka, npc.magicka + 2.0f * deltaSeconds);
        npc.spellCooldown = std::max(0.0f, npc.spellCooldown - deltaSeconds);
        bool npcSpellLos = true;
        if (playerAlive && !npc.attackSpells.empty()) {
            const Vec3 casterPos = NpcPosition(npc);
            if (Length(Sub(playerPos, casterPos)) < 14.0f) {
                const Vec3 casterEye = Add(casterPos, {0.0f, 1.5f, 0.0f});
                const Vec3 targetEye = Add(playerPos, {0.0f, 1.5f * mImpl->playerScale, 0.0f});
                const BodyId ignoreCaster = inst != nullptr ? inst->body : BodyId{};
                const RayHit losHit =
                    mImpl->world->physics.CastRay(casterEye, Sub(targetEye, casterEye), ignoreCaster);
                bool clear = !losHit.hit || losHit.fraction >= 0.99f ||
                             losHit.body.value == mImpl->world->player.value;
                if (!clear) {
                    const auto hitNpc = mImpl->bodyToNpc.find(losHit.body.value);
                    if (hitNpc != mImpl->bodyToNpc.end() && hitNpc->second == npcIndex)
                        clear = true;
                }
                npcSpellLos = clear;
            }
        }
        if (effectiveHostile && playerAlive && npc.spellCooldown <= 0.0f && !npc.attackSpells.empty() &&
            !mImpl->NpcHasEffect(npc, RpgEffect::Silence) && npcSpellLos &&
            Length(Sub(playerPos, NpcPosition(npc))) < 14.0f) {
            const std::string &spellId =
                npc.attackSpells[static_cast<size_t>(mImpl->npcSpellSerial++) % npc.attackSpells.size()];
            const EsmObject *spell = mImpl->world->esm.FindObjectByEditorId(spellId);
            const float spellCost = spell != nullptr ? RpgSystem::SpellCost(*spell) : 0.0f;
            if (spell != nullptr && spell->type == "SPEL" && spell->spell.present &&
                npc.magicka + 1.0e-3f >= spellCost) {
                std::vector<EsmSpellEffect> appliedEffects;
                appliedEffects.reserve(spell->spell.effects.size());
                float damage = 0.0f;
                for (const EsmSpellEffect &fx : spell->spell.effects) {
                    const bool damageEffect =
                        fx.effectIndex == RpgEffect::FireDamage || fx.effectIndex == RpgEffect::ShockDamage ||
                        fx.effectIndex == RpgEffect::FrostDamage || fx.effectIndex == RpgEffect::DamageHealth ||
                        fx.effectIndex == RpgEffect::DrainHealth || fx.effectIndex == RpgEffect::AbsorbHealth;
                    float scale = 1.0f;
                    if (damageEffect) {
                        scale = RpgSystem::ElementalMultiplier(mImpl->rpg, fx.effectIndex);
                    } else if (fx.effectIndex == RpgEffect::Paralyze) {
                        scale = std::clamp(
                            RpgSystem::ResistMultiplier(mImpl->rpg, RpgEffect::ResistParalysis, -1), 0.0f, 1.0f);
                    } else if (fx.effectIndex == RpgEffect::Poison) {
                        scale = std::clamp(RpgSystem::ResistMultiplier(mImpl->rpg, RpgEffect::ResistPoison,
                                                                       RpgEffect::WeaknessToPoison),
                                           0.0f, 2.0f);
                    } else if (fx.effectIndex >= 0 && fx.effectIndex < 143) {
                        scale = std::clamp(RpgSystem::ResistMultiplier(mImpl->rpg, RpgEffect::ResistMagicka,
                                                                       RpgEffect::WeaknessToMagicka),
                                           0.0f, 2.0f);
                    }
                    if (!(scale > 0.0f))
                        continue;
                    EsmSpellEffect applied = fx;
                    if (std::fabs(scale - 1.0f) > 1.0e-4f) {
                        applied.magnitudeMin = static_cast<int32_t>(std::lround(fx.magnitudeMin * scale));
                        applied.magnitudeMax = static_cast<int32_t>(std::lround(fx.magnitudeMax * scale));
                        if ((fx.magnitudeMin != 0 || fx.magnitudeMax != 0) && applied.magnitudeMin == 0 &&
                            applied.magnitudeMax == 0) {
                            applied.magnitudeMin = 1;
                            applied.magnitudeMax = 1;
                        }
                    }
                    if (damageEffect) {
                        const float part = RpgSystem::EffectMagnitude(applied) *
                                           static_cast<float>(std::max(1, fx.duration));
                        damage += std::max(0.0f, part);
                    }
                    appliedEffects.push_back(applied);
                }
                if (!appliedEffects.empty()) {
                    npc.magicka = std::max(0.0f, npc.magicka - spellCost);
                    npc.spellCooldown = 3.0f;
                    mImpl->SyncNpcSnapshots();
                    if (npc.characterIndex < mImpl->world->characterInstances.size()) {
                        CharacterInstance &caster = mImpl->world->characterInstances[npc.characterIndex];
                        caster.attackPulse = std::max(caster.attackPulse, 0.7f);
                        caster.attacking = true;
                    }
                    {
                        GameSession::Impl::PendingSoundEvent castSound;
                        castSound.path = "Sound/Fx/sggnmagic.wav";
                        castSound.position = NpcPosition(npc);
                        castSound.volume = 0.75f;
                        castSound.relative = false;
                        if (mImpl->pendingSoundEvents.size() >= 16)
                            mImpl->pendingSoundEvents.erase(mImpl->pendingSoundEvents.begin());
                        mImpl->pendingSoundEvents.push_back(std::move(castSound));
                    }
                    {
                        VfxEvent burst;
                        burst.kind = VfxEvent::Kind::SpellBurst;
                        burst.r = 0.45f;
                        burst.g = 0.72f;
                        burst.b = 1.0f;
                        for (const EsmSpellEffect &fx : spell->spell.effects) {
                            if (fx.effectIndex == RpgEffect::FireDamage) {
                                burst.r = 1.0f;
                                burst.g = 0.45f;
                                burst.b = 0.18f;
                                break;
                            }
                            if (fx.effectIndex == RpgEffect::FrostDamage) {
                                burst.r = 0.45f;
                                burst.g = 0.88f;
                                burst.b = 1.0f;
                                break;
                            }
                            if (fx.effectIndex == RpgEffect::ShockDamage) {
                                burst.r = 0.82f;
                                burst.g = 0.55f;
                                burst.b = 1.0f;
                                break;
                            }
                        }
                        burst.radius = 0.9f;
                        burst.position = Add(NpcPosition(npc), {0.0f, 1.1f, 0.0f});
                        if (mImpl->pendingVfx.size() >= 64)
                            mImpl->pendingVfx.erase(mImpl->pendingVfx.begin());
                        mImpl->pendingVfx.push_back(burst);
                    }
                    const std::string spellName = spell->fullName.empty() ? spell->editorId : spell->fullName;
                    mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                    const int reflectRoll = static_cast<int>((mImpl->rngState >> 16) % 100u);
                    const bool reflected = reflectRoll < static_cast<int>(RpgSystem::ReflectChance(mImpl->rpg));
                    bool absorbed = false;
                    if (!reflected) {
                        mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                        const int absorbRoll = static_cast<int>((mImpl->rngState >> 16) % 100u);
                        absorbed = absorbRoll < static_cast<int>(RpgSystem::SpellAbsorptionChance(mImpl->rpg));
                    }
                    if (reflected) {
                        ShowMessage("Reflected " + spellName + " back at " + npc.name);
                        std::vector<EsmSpellEffect> reflectedEffects;
                        mImpl->ScaleEffectsForNpcResist(npc, spell->spell.effects, reflectedEffects);
                        mImpl->ApplySpellEffectsToNpc(npc, reflectedEffects, spellId);
                        mImpl->SyncNpcSnapshots();
                    } else if (absorbed) {
                        const float gain = std::max(damage * 0.5f, spellCost * 0.5f);
                        mImpl->stats.magicka = std::min(mImpl->stats.maxMagicka, mImpl->stats.magicka + gain);
                        ShowMessage("Absorbed " + spellName);
                    } else {
                        RpgVitals vitals = mImpl->ReadVitals();
                        float targetDamage = 0.0f;
                        (void)RpgSystem::CastEffects(mImpl->rpg, vitals, appliedEffects, targetDamage);
                        mImpl->WriteVitals(vitals);
                        mImpl->ApplyCuresFromEffects(appliedEffects);
                        if (targetDamage > 0.0f)
                            mImpl->ApplyPlayerDamage(targetDamage);
                        ShowMessage(npc.name + " casts " + spellName);
                    }
                }
            }
        }
    }

    // Drive assembled character animation state (idle / walk / attack / death).
    for (NpcEntry &npc : mImpl->npcs) {
        if (npc.disabled)
            continue;
        if (npc.characterIndex >= mImpl->world->characterInstances.size())
            continue;
        CharacterInstance &ci = mImpl->world->characterInstances[npc.characterIndex];
        ci.dead = !npc.alive;
        if (!npc.alive) {
            ci.speed = 0.0f;
            ci.attacking = false;
            continue;
        }
        const Vec3 pos = NpcPosition(npc);
        if (deltaSeconds > 1.0e-5f && npc.hasLastCharacterPos) {
            const float dx = pos.x - npc.lastCharacterPos.x;
            const float dz = pos.z - npc.lastCharacterPos.z;
            ci.speed = std::sqrt(dx * dx + dz * dz) / deltaSeconds;
        }
        npc.lastCharacterPos = pos;
        npc.hasLastCharacterPos = true;
        ci.attackPulse = std::max(0.0f, ci.attackPulse - deltaSeconds);
        ci.attackCooldown = std::max(0.0f, ci.attackCooldown - deltaSeconds);
        const float dist = Length(Sub(playerPos, pos));
        const NpcAgentState agentState = NpcState(npc);
        if (ci.attackPulse <= 0.0f && ci.attackCooldown <= 0.0f && dist < 2.4f &&
            (agentState == NpcAgentState::Chase || agentState == NpcAgentState::Strafe)) {
            ci.attackPulse = 0.7f;
            ci.attackCooldown = 1.6f;
        }
        ci.attacking = ci.attackPulse > 0.0f;

        // TES3 SoundGen events from SNDG/SOUN: footsteps while moving, periodic vocalizations.
        if (!npc.sounds[0].empty() || !npc.sounds[4].empty()) {
            if (ci.speed > 0.35f && deltaSeconds > 1.0e-5f) {
                npc.stepDistance += ci.speed * deltaSeconds;
                if (npc.stepDistance >= 0.85f) {
                    npc.stepDistance = 0.0f;
                    mImpl->QueueNpcSound(npc, npc.stepLeft ? 0 : 1, 0.45f);
                    npc.stepLeft = !npc.stepLeft;
                }
            } else if (npc.stepDistance > 0.0f) {
                npc.stepDistance = std::max(0.0f, npc.stepDistance - 0.25f * deltaSeconds);
            }
            if (deltaSeconds > 0.0f) {
                npc.soundTimer -= deltaSeconds;
                if (npc.soundTimer <= 0.0f) {
                    npc.soundTimer =
                        4.2f + static_cast<float>((++mImpl->soundSequence + npc.instanceIndex) % 5);
                    if (dist < 35.0f) {
                        int soundType = 4;
                        if (npc.hostile)
                            soundType = npc.sounds[5].empty() ? 6 : (mImpl->soundSequence % 2 == 0 ? 5 : 6);
                        mImpl->QueueNpcSound(npc, soundType, npc.hostile ? 0.7f : 0.45f);
                    }
                }
            }
        }
    }
    UpdateCharacterAnimations(*mImpl->world, deltaSeconds);
    mImpl->SyncNpcSnapshots();

    // Exterior streaming: when the player crosses a cell boundary (with hysteresis margin to
    // prevent reload thrashing right on a seam), slide the 3x3 window.
    if (mImpl->world && mImpl->world->cell.exterior && mImpl->world->player.IsValid()) {
        const CharacterState st = mImpl->world->physics.GetCharacterState(mImpl->world->player);
        int32_t gx = 0, gy = 0;
        EnginePositionToCellGrid(mImpl->world->esm, st.position, gx, gy);
        const bool crossedCell = (gx != mImpl->world->cell.gridX || gy != mImpl->world->cell.gridY);
        bool pastHysteresis = false;
        if (crossedCell) {
            const float cellMeters =
                CellUnitsForEsm(mImpl->world->esm) *
                (mImpl->world->esm.format == EsmPlugin::Starfield ? 1.0f : kNifGameUnitToMeters);
            const float margin = mImpl->world->esm.format == EsmPlugin::Starfield ? 8.0f : 4.0f;
            const float minX = static_cast<float>(mImpl->world->cell.gridX) * cellMeters;
            const float maxX = minX + cellMeters;
            const float minZ = -static_cast<float>(mImpl->world->cell.gridY + 1) * cellMeters;
            const float maxZ = minZ + cellMeters;
            pastHysteresis = st.position.x < minX - margin || st.position.x > maxX + margin ||
                             st.position.z < minZ - margin || st.position.z > maxZ + margin;
        }
        if (pastHysteresis) {
            bool changed = false;
            std::string streamError;
            mImpl->world->playerLevel = std::max(1, mImpl->stats.level);
            mImpl->world->leveledRngState = mImpl->rngState;
            const bool streamed = StreamExteriorWindow(*mImpl->world, gx, gy, changed, streamError);
            mImpl->rngState = mImpl->world->leveledRngState;
            if (streamed && changed) {
                mImpl->cellEditorId = mImpl->world->cell.editorId;
                mImpl->dialogue = DialogueState{};
                mImpl->navMesh.Clear();
                if (!mImpl->BuildNavMesh(nullptr))
                    mImpl->navMesh.Clear(); // streamed cells without walkable terrain keep static NPCs
                if (!mImpl->InitNpcs(nullptr)) {
                    mImpl->npcs.clear();
                    mImpl->npcSnapshots.clear();
                    mImpl->bodyToNpc.clear();
                    mImpl->npcByRef.clear();
                }
                mImpl->SyncObjectScripts();
                mImpl->ReapplyDisabledRefs();
                ++mImpl->worldRevision;
            } else if (!streamError.empty()) {
                ShowMessage("Streaming error: " + streamError);
            }
        }
    }
    mImpl->UpdateSwimming();
    mImpl->UpdatePendingDoor(deltaSeconds);
    if (mImpl->pendingCellTravel.active) {
        std::string travelError;
        if (!mImpl->ProcessPendingCellTravel(&travelError) && !travelError.empty())
            ShowMessage("PositionCell failed: " + travelError);
    }
    mImpl->inUpdate = false;
}

bool GameSession::Interact()
{
    if (!IsInitialized() || mImpl->stats.dead || mImpl->pendingDoor.active)
        return false;
    if (mImpl->dialogue.active)
        return EndDialogue();
    if (mImpl->openContainer.active)
        return CloseContainer();
    const Vec3 playerPos = PlayerPosition();
    auto isCandidate = [&](const GameInstance &inst) {
        if (inst.collected || inst.disabled)
            return false;
        if (!IsInteractableType(inst.baseType)) {
            if (inst.baseType != "ACTI" || mImpl->world == nullptr)
                return false;
            const EsmObject *baseObj = mImpl->world->esm.FindObjectByEditorId(inst.baseEditorId);
            if (baseObj == nullptr || baseObj->scriptFormId == 0)
                return false;
        }
        if (!mImpl->world->IsInActiveCell(inst) && inst.baseType != "NPC_")
            return false;
        if (inst.baseType == "NPC_") {
            const auto npcIt = mImpl->npcByRef.find(inst.refEditorId);
            if (npcIt == mImpl->npcByRef.end() || mImpl->npcs[npcIt->second].movedAway)
                return false;
        }
        return true;
    };

    const Vec3 eye = Add(playerPos, {0.0f, kEyeHeight * mImpl->playerScale, 0.0f});
    const Vec3 aim = Normalize(ForwardFromYawPitch(mImpl->yaw, mImpl->pitch));
    const size_t instanceCount = mImpl->world->cell.instances.size();
    size_t bestIndex = instanceCount;

    // Crosshair ray first: whatever solid interactable is under the crosshair wins.
    const RayHit aimHit = mImpl->world->physics.CastRay(eye, Scale(aim, kInteractRange));
    if (aimHit.hit) {
        for (size_t i = 0; i < instanceCount; ++i) {
            const GameInstance &inst = mImpl->world->cell.instances[i];
            if (!isCandidate(inst) || !inst.body.IsValid() || inst.body.value != aimHit.body.value)
                continue;
            bestIndex = i;
            break;
        }
    }

    // Forward-cone fallback for targets the ray barely misses; require line of sight.
    if (bestIndex >= instanceCount) {
        bool found = false;
        float bestDot = 0.5f;
        float bestDist = kInteractRange + 1.0e-4f;
        for (size_t i = 0; i < instanceCount; ++i) {
            const GameInstance &inst = mImpl->world->cell.instances[i];
            if (!isCandidate(inst))
                continue;
            Vec3 pos = inst.position;
            if (inst.baseType == "NPC_") {
                const auto npcIt = mImpl->npcByRef.find(inst.refEditorId);
                pos = NpcPosition(mImpl->npcs[npcIt->second]);
            }
            const float dist = Length(Sub(pos, playerPos));
            if (dist > kInteractRange)
                continue;
            const Vec3 center{pos.x, pos.y + (inst.baseType == "NPC_" ? 1.0f : 0.5f), pos.z};
            const Vec3 toCenter = Sub(center, eye);
            const float centerLen = Length(toCenter);
            if (centerLen <= 1.0e-4f)
                continue;
            const float dot = (toCenter.x * aim.x + toCenter.y * aim.y + toCenter.z * aim.z) / centerLen;
            if (dot < 0.5f)
                continue;
            if (found && (dot < bestDot - 1.0e-4f ||
                          (std::fabs(dot - bestDot) <= 1.0e-4f && dist >= bestDist)))
                continue;
            const RayHit block = mImpl->world->physics.CastRay(eye, toCenter, inst.body);
            if (block.hit && block.fraction < 0.97f)
                continue;
            found = true;
            bestDot = dot;
            bestDist = dist;
            bestIndex = i;
        }
    }

    // Legacy proximity fallback for callers that do not aim (keeps API behavior for plain nearest).
    if (bestIndex >= instanceCount) {
        float bestDist = kInteractRange + 1.0e-4f;
        for (size_t i = 0; i < instanceCount; ++i) {
            const GameInstance &inst = mImpl->world->cell.instances[i];
            if (!isCandidate(inst))
                continue;
            Vec3 pos = inst.position;
            if (inst.baseType == "NPC_") {
                const auto npcIt = mImpl->npcByRef.find(inst.refEditorId);
                pos = NpcPosition(mImpl->npcs[npcIt->second]);
            }
            const float dist = Length(Sub(pos, playerPos));
            if (dist < bestDist) {
                bestDist = dist;
                bestIndex = i;
            }
        }
    }
    if (bestIndex >= instanceCount) {
        ShowMessage("Nothing to interact with");
        return false;
    }

    const std::string refEditorId = mImpl->world->cell.instances[bestIndex].refEditorId;
    const std::string baseType = mImpl->world->cell.instances[bestIndex].baseType;
    const std::string baseEditorId = mImpl->world->cell.instances[bestIndex].baseEditorId;
    if (mImpl->disabledRefs.count(refEditorId) != 0)
        return false;
    mImpl->TriggerObjectEvent(refEditorId, "onactivate");
    if (mImpl->sneaking) {
        const EsmRef *trapRef = mImpl->FindActiveRef(refEditorId);
        if (trapRef != nullptr && !trapRef->trapEditorId.empty() &&
            mImpl->disarmedTraps.count(refEditorId) == 0 && mImpl->triggeredTraps.count(refEditorId) == 0) {
            std::string disarmError;
            if (DisarmTrap(refEditorId, &disarmError))
                return true;
            if (disarmError.find("probe") == std::string::npos) {
                ShowMessage(disarmError);
                return false;
            }
        }
    }

    if (baseType == "NPC_") {
        const auto npcIt = mImpl->npcByRef.find(refEditorId);
        if (npcIt == mImpl->npcByRef.end() || mImpl->npcs[npcIt->second].movedAway)
            return false;
        NpcEntry &npc = mImpl->npcs[npcIt->second];
        if (!npc.alive) {
            auto contentsIt = mImpl->containerContents.find(refEditorId);
            if (contentsIt == mImpl->containerContents.end()) {
                std::map<std::string, int> contents;
                for (const auto &entry : npc.initialInventory) {
                    if (entry.second > 0 && !entry.first.empty())
                        contents[entry.first] += entry.second;
                }
                contentsIt = mImpl->containerContents.emplace(refEditorId, std::move(contents)).first;
            }
            mImpl->openedContainers.insert(refEditorId);
            mImpl->openContainer = ContainerPanel{};
            mImpl->openContainer.active = true;
            mImpl->openContainer.refEditorId = refEditorId;
            mImpl->openContainer.baseEditorId = npc.baseEditorId;
            mImpl->openContainer.name = npc.name + " (corpse)";
            mImpl->openContainer.items = contentsIt->second;
            ShowMessage("Searching corpse of " + npc.name);
            return true;
        }
        mImpl->dialogue = DialogueState{};
        mImpl->dialogue.active = true;
        mImpl->dialogue.npcRefEditorId = refEditorId;
        mImpl->dialogue.npcName = npc.name;
        const EsmObject *npcBase = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
        if (npcBase != nullptr && !npcBase->scriptEditorId.empty())
            mImpl->EnsureObjectScript(refEditorId, npcBase->scriptEditorId);
        mImpl->dialogueServices = npcBase != nullptr ? npcBase->aiData.services : 0;
        mImpl->dialogueTravelNames.clear();
        mImpl->dialogueTravelDests.clear();
        if (npcBase != nullptr) {
            for (size_t i = 0; i < npcBase->transport.size(); ++i) {
                mImpl->dialogueTravelDests.push_back(npcBase->transport[i]);
                mImpl->dialogueTravelNames.push_back(
                    EconomySystem::TravelDestinationLabel(mImpl->world->esm, npcBase->transport[i], i));
            }
        }
        mImpl->EnsureMerchantState(refEditorId, npcBase);
        const DialogueActor actor = mImpl->MakeDialogueActor(npc);
        DialogueWorldState ws = mImpl->MakeDialogueWorldState(&npc);
        std::string greetingTopic;
        std::string greetingScript;
        std::string greetingSound;
        const EsmDialogueInfo *matchedGreeting = nullptr;
        std::string greeting = mImpl->dialogueSystem.FindGreeting(actor, ws, &greetingTopic, &greetingScript,
                                                                  &greetingSound, &matchedGreeting);
        if (greeting.empty())
            greeting = "Greeting";
        mImpl->dialogue.text = greeting;
        mImpl->dialogue.topic = greetingTopic.empty() ? std::string("Greeting") : greetingTopic;
        mImpl->dialogue.goodbye = false;
        mImpl->QueueVoiceSound(greetingSound);
        npc.talkedToPlayer = true;
        mImpl->RunDialogueScript(greetingScript);
        if (matchedGreeting != nullptr && matchedGreeting->vmad.present && !matchedGreeting->vmad.fragments.empty())
            mImpl->ExecuteDialogueFragment(*matchedGreeting);
        ws = mImpl->MakeDialogueWorldState(&npc);
        mImpl->dialogue.topics = mImpl->dialogueSystem.AvailableTopics(actor, ws, greeting, 64, &mImpl->knownTopics);
        ShowMessage("Talking to " + npc.name);
        return true;
    }
    if (baseType == "DOOR") {
        const EsmRef *doorRef = mImpl->FindActiveRef(refEditorId);
        if (doorRef != nullptr) {
            mImpl->TriggerTrap(*doorRef);
            if (mImpl->stats.dead)
                return false;
            std::string lockMessage;
            if (!mImpl->CheckLocked(*doorRef, baseEditorId, lockMessage)) {
                ShowMessage(lockMessage);
                return false;
            }
            if (!lockMessage.empty())
                ShowMessage(lockMessage);
        }
        if (doorRef != nullptr && !doorRef->hasXtel) {
            const bool wasOpen = mImpl->openedDoors.count(refEditorId) != 0;
            if (!mImpl->SetDoorOpen(refEditorId, !wasOpen, false)) {
                ShowMessage("Door cannot move");
                return false;
            }
            const EsmObject *doorBase = mImpl->world->esm.FindObjectByEditorId(baseEditorId);
            const std::string doorName =
                doorBase != nullptr && !doorBase->fullName.empty() ? doorBase->fullName : baseEditorId;
            ShowMessage((wasOpen ? "Closed " : "Opened ") + doorName);
            return true;
        }
        if (!mImpl->SetDoorOpen(refEditorId, true, false)) {
            ShowMessage("Door cannot move");
            return false;
        }
        mImpl->pendingDoor.refEditorId = refEditorId;
        mImpl->pendingDoor.timer = 0.35f;
        mImpl->pendingDoor.active = true;
        ShowMessage("Opening door...");
        return true;
    }
    if (baseType == "CONT") {
        const EsmObject *containerBase = mImpl->world->esm.FindObjectByEditorId(baseEditorId);
        if (const EsmRef *containerRef = mImpl->FindActiveRef(refEditorId)) {
            mImpl->TriggerTrap(*containerRef);
            if (mImpl->stats.dead)
                return false;
            std::string lockMessage;
            if (!mImpl->CheckLocked(*containerRef,
                                    containerBase != nullptr ? containerBase->editorId : baseEditorId,
                                    lockMessage)) {
                ShowMessage(lockMessage);
                return false;
            }
            if (!lockMessage.empty())
                ShowMessage(lockMessage);
        }
        if (containerBase == nullptr || !containerBase->container.present) {
            // Non-TES3 / legacy sandbox fallback (keeps older save worlds functional).
            if (mImpl->openedContainers.count(refEditorId) != 0) {
                ShowMessage("Container is empty");
                return true;
            }
            mImpl->openedContainers.insert(refEditorId);
            if (baseEditorId == "Starter_ArmoryChest") {
                AddItem("Starter_SunwardCuirass", 1, "ARMO");
                AddItem("Starter_VitalityDraught", 2, "ALCH");
                ShowMessage("Opened Armory Chest: Sunward Cuirass + 2 Vitality Draught");
            } else {
                AddItem("Starter_VitalityDraught", 1, "ALCH");
                ShowMessage("Opened " + baseEditorId);
            }
            return true;
        }
        auto contentsIt = mImpl->containerContents.find(refEditorId);
        if (contentsIt == mImpl->containerContents.end()) {
            std::map<std::string, int> contents;
            if (mImpl->openedContainers.count(refEditorId) == 0) {
                for (const auto &entry : ResolveInitialInventory(mImpl->world->esm, *containerBase,
                                                                 std::max(1, mImpl->stats.level), mImpl->rngState)) {
                    if (entry.second > 0 && !entry.first.empty())
                        contents[entry.first] += entry.second;
                }
            }
            contentsIt = mImpl->containerContents.emplace(refEditorId, std::move(contents)).first;
        }
        mImpl->openedContainers.insert(refEditorId);
        if (mImpl->containerOpenDay.find(refEditorId) == mImpl->containerOpenDay.end())
            mImpl->containerOpenDay[refEditorId] = mImpl->gameDay;
        mImpl->openContainer = ContainerPanel{};
        mImpl->openContainer.active = true;
        mImpl->openContainer.refEditorId = refEditorId;
        mImpl->openContainer.baseEditorId = baseEditorId;
        mImpl->openContainer.name =
            containerBase->fullName.empty() ? containerBase->editorId : containerBase->fullName;
        mImpl->openContainer.maxWeight = containerBase->container.maxWeight;
        mImpl->openContainer.items = contentsIt->second;
        ShowMessage("Opened " + mImpl->openContainer.name);
        return true;
    }
    if (IsPickupType(baseType)) {
        const int count = baseType == "AMMO" ? 12 : 1;
        const float addedWeight = std::max(0.0f, ItemWeight(baseEditorId)) * static_cast<float>(count);
        if (IsOverEncumbered() || CurrentWeight() + addedWeight > MaxEncumbrance() + 1.0e-4f) {
            ShowMessage("Too encumbered to pick up " + baseEditorId);
            return false;
        }
        const EsmRef *ref = mImpl->FindActiveRef(refEditorId);
        if (ref != nullptr && !ref->ownerEditorId.empty() && mImpl->HasWitness(playerPos, 15.0f)) {
            const int value = EconomySystem::ItemValue(mImpl->world->esm, baseEditorId);
            AddBounty(std::max(1, value * count), "theft");
            mImpl->stolenItems.insert(LowerAscii(baseEditorId));
        }
        AddItem(baseEditorId, count, baseType);
        GameInstance &inst = mImpl->world->cell.instances[bestIndex];
        inst.collected = true;
        mImpl->collectedPickups.insert(refEditorId);
        if (inst.body.IsValid()) {
            mImpl->world->physics.RemoveBody(inst.body);
            inst.body = BodyId{};
        }
        if (refEditorId.rfind("__dropped_", 0) == 0) {
            auto &list = mImpl->droppedPickups;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const GameSession::Impl::DroppedPickup &entry) {
                           return !entry.refEditorId.empty() && entry.refEditorId == refEditorId;
                       }),
                       list.end());
        }
        ShowMessage("Picked up " + baseEditorId + " x" + std::to_string(count));
        return true;
    }
    if (baseType == "ACTI") {
        mImpl->TryRunRefObScript(refEditorId, baseEditorId, "OnActivate", "Player");
        return true;
    }
    return false;
}

bool GameSession::TeleportThroughDoor(const std::string &doorRefEditorId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    std::string targetCell;
    Vec3 targetPos;
    float targetYaw = 0.0f;
    bool targetExterior = false;
    int32_t targetGridX = 0, targetGridY = 0;
    if (!mImpl->FindDoorTarget(doorRefEditorId, targetCell, targetPos, targetYaw, targetExterior, targetGridX,
                               targetGridY, error))
        return false;
    std::string pendingCellId;
    if (!targetExterior) {
        pendingCellId = targetCell;
    } else {
        const EsmCell *dest = mImpl->world->esm.FindExteriorCell(targetGridX, targetGridY);
        if (dest != nullptr && !dest->editorId.empty())
            pendingCellId = dest->editorId;
        else if (dest != nullptr && !dest->fullName.empty())
            pendingCellId = dest->fullName;
        else
            pendingCellId = targetCell.empty() ? ("Cell_" + std::to_string(targetGridX) + "_" +
                                                  std::to_string(targetGridY))
                                               : targetCell;
    }
    {
        // Followers near the player pass through the same loading door.
        const Vec3 playerPos = PlayerPosition();
        std::vector<std::string> followerKeys;
        for (const NpcEntry &npc : mImpl->npcs) {
            if (!npc.alive || npc.disabled || npc.movedAway)
                continue;
            const std::string follow = LowerAscii(npc.followRef);
            const bool followsPlayer = follow == "player" ||
                                       ((npc.aiPackage == "Follow" || npc.aiPackage == "Escort") && follow.empty());
            if (!followsPlayer)
                continue;
            if (Length(Sub(NpcPosition(npc), playerPos)) > 6.0f)
                continue;
            followerKeys.push_back(LowerAscii(npc.refEditorId));
        }
        if (!followerKeys.empty()) {
            mImpl->CaptureNpcRuntimeState();
            int slot = 0;
            const Vec3 right{std::cos(PlayerYaw()), 0.0f, std::sin(PlayerYaw())};
            for (const std::string &key : followerKeys) {
                const auto it = mImpl->persistentNpcs.find(key);
                if (it == mImpl->persistentNpcs.end())
                    continue;
                PersistentNpcState &state = it->second;
                const float side = (slot % 2 == 0 ? 1.0f : -1.0f) * 0.65f * static_cast<float>((slot / 2) + 1);
                state.hasPendingCell = true;
                state.pendingCell = pendingCellId;
                state.position = Add(targetPos, Scale(right, side));
                state.hasPosition = true;
                ++slot;
            }
        }
    }
    if (!mImpl->LoadCell(targetCell, error, targetExterior, targetGridX, targetGridY))
        return false;
    {
        // Clamp the downward floor-settle probe below any overhead ceiling (e.g. Morrowind
        // RootCollisionNode ceilings lower than targetPos.y + 1.5 m) because single-hit Jolt
        // MeshShape::CastRay tests triangles two-sided.
        const RayHit ceilHit = mImpl->world->physics.CastRay({targetPos.x, targetPos.y + 0.05f, targetPos.z},
                                                             {0.0f, 1.45f, 0.0f});
        float startOffset = 1.5f;
        if (ceilHit.hit && ceilHit.normal.y < -0.2f)
            startOffset = std::max(0.05f, std::min(1.5f, ceilHit.point.y - targetPos.y - 0.10f));
        const RayHit hit = mImpl->world->physics.CastRay({targetPos.x, targetPos.y + startOffset, targetPos.z},
                                                         {0.0f, -(startOffset + 8.5f), 0.0f});
        if (hit.hit && hit.normal.y > 0.5f)
            targetPos.y = hit.point.y + 0.05f;
    }
    SetPlayerPosition(targetPos);
    SetPlayerAim(targetYaw, 0.0f);
    ShowMessage("Entered " + mImpl->world->cell.name);
    return true;
}

bool GameSession::TransitionToStarfieldCell(uint32_t cellFormId, uint32_t shipFormId, int shipView,
                                            const Vec3 *spawnPos, bool preserveSpawn, float gravity,
                                            std::string *error, bool combatTest, uint32_t dockStationFormId)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    mImpl->loadOptions.cellFormIdOverride = cellFormId;
    mImpl->loadOptions.spaceshipTestFormId = shipFormId;
    mImpl->loadOptions.spaceshipView = shipView;
    mImpl->loadOptions.spaceshipCombatTest = combatTest;
    mImpl->loadOptions.spaceshipDockStationFormId = dockStationFormId;
    mImpl->loadOptions.hasGravityOverride = true;
    mImpl->loadOptions.gravityOverride = gravity;
    if (spawnPos != nullptr) {
        mImpl->loadOptions.hasSpawn = true;
        mImpl->loadOptions.spawnPosition = *spawnPos;
        mImpl->loadOptions.groundSnap = !preserveSpawn;
    } else {
        mImpl->loadOptions.hasSpawn = false;
        mImpl->loadOptions.groundSnap = true;
    }
    if (!mImpl->LoadCell("", error, false, 0, 0))
        return false;
    mImpl->world->gravity = gravity;
    mImpl->world->physics.SetGravity(gravity);
    return true;
}

bool GameSession::IsOverEncumbered() const
{
    return IsInitialized() && EffectiveWeight() > MaxEncumbrance() + 1.0e-4f;
}

bool GameSession::IsSneaking() const { return mImpl && mImpl->sneaking; }

void GameSession::SetSneaking(bool sneaking)
{
    if (mImpl)
        mImpl->sneaking = sneaking;
}

int GameSession::DialogueDisposition() const
{
    if (!IsInitialized() || mImpl->world == nullptr)
        return 0;
    const auto it = mImpl->npcByRef.find(mImpl->dialogue.npcRefEditorId);
    if (!mImpl->dialogue.active || it == mImpl->npcByRef.end() || it->second >= mImpl->npcs.size())
        return 0;
    return mImpl->DialogueDispositionFor(mImpl->npcs[it->second]);
}

bool GameSession::Admire(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    NpcEntry *npc = mImpl->ActiveDialogueNpc();
    if (npc == nullptr)
        return Fail(error, "no active dialogue");
    bool success = false;
    int tempChange = 0;
    int permChange = 0;
    mImpl->PersuasionChange(*npc, 0, success, tempChange, permChange);
    const int before = mImpl->DialogueDispositionFor(*npc);
    mImpl->ApplyDisposition(npc->refEditorId, before + permChange);
    mImpl->AddSkillUseInternal(RpgSkillSpeechcraft, 1.0f);
    ShowMessage((success ? "Admired " : "Admire failed: ") + npc->name + " (" +
                std::to_string(before) + " -> " + std::to_string(mImpl->DialogueDispositionFor(*npc)) + ")");
    return success;
}

bool GameSession::Intimidate(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    NpcEntry *npc = mImpl->ActiveDialogueNpc();
    if (npc == nullptr)
        return Fail(error, "no active dialogue");
    bool success = false;
    int tempChange = 0;
    int permChange = 0;
    mImpl->PersuasionChange(*npc, 1, success, tempChange, permChange);
    const int before = mImpl->DialogueDispositionFor(*npc);
    mImpl->ApplyDisposition(npc->refEditorId, before + permChange);
    mImpl->AddSkillUseInternal(RpgSkillSpeechcraft, 1.0f);
    ShowMessage((success ? "Intimidated " : "Intimidate failed: ") + npc->name + " (" +
                std::to_string(before) + " -> " + std::to_string(mImpl->DialogueDispositionFor(*npc)) + ", flee " +
                std::to_string(npc->fleeAi) + ", fight " + std::to_string(npc->fightAi) + ")");
    return success;
}

bool GameSession::Taunt(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    NpcEntry *npc = mImpl->ActiveDialogueNpc();
    if (npc == nullptr)
        return Fail(error, "no active dialogue");
    bool success = false;
    int tempChange = 0;
    int permChange = 0;
    mImpl->PersuasionChange(*npc, 2, success, tempChange, permChange);
    const int before = mImpl->DialogueDispositionFor(*npc);
    mImpl->ApplyDisposition(npc->refEditorId, before + permChange);
    mImpl->AddSkillUseInternal(RpgSkillSpeechcraft, 1.0f);
    if (success) {
        npc->hostile = true;
        ShowMessage(npc->name + " is provoked and attacks! (" + std::to_string(before) + " -> " +
                    std::to_string(mImpl->DialogueDispositionFor(*npc)) + ")");
    } else {
        ShowMessage("Taunt failed: " + npc->name + " (" + std::to_string(before) + " -> " +
                    std::to_string(mImpl->DialogueDispositionFor(*npc)) + ")");
    }
    return success;
}

bool GameSession::Bribe(int gold, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    NpcEntry *npc = mImpl->ActiveDialogueNpc();
    if (npc == nullptr)
        return Fail(error, "no active dialogue");
    if (gold <= 0 || mImpl->playerGold < gold)
        return Fail(error, "not enough gold to bribe");
    mImpl->playerGold -= gold;
    bool success = false;
    int tempChange = 0;
    int permChange = 0;
    const int type = gold >= 1000 ? 5 : (gold >= 100 ? 4 : 3);
    mImpl->PersuasionChange(*npc, type, success, tempChange, permChange);
    const int before = mImpl->DialogueDispositionFor(*npc);
    mImpl->ApplyDisposition(npc->refEditorId, before + permChange);
    ShowMessage((success ? "Bribed " : "Bribe had no effect: ") + npc->name + " " + std::to_string(gold) + "g (" +
                std::to_string(before) + " -> " + std::to_string(mImpl->DialogueDispositionFor(*npc)) + ")");
    return true;
}

bool GameSession::Pickpocket(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    NpcEntry *npc = mImpl->ActiveDialogueNpc();
    if (npc == nullptr)
        return Fail(error, "no active dialogue");
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc->baseEditorId);
    if (base == nullptr)
        return Fail(error, "dialogue NPC has no base record");
    std::string stolenId;
    int stolenCount = 0;
    float stolenValue = 0.0f;
    std::string stolenType = "MISC";
    for (const auto &item : npc->initialInventory) {
        if (item.first.empty() || item.second <= 0)
            continue;
        const std::string key = npc->refEditorId + "|" + LowerAscii(item.first);
        if (mImpl->pickpocketedLoot.count(key) != 0)
            continue;
        stolenId = item.first;
        stolenCount = 1;
        const EsmObject *itemBase = mImpl->world->esm.FindObjectByEditorId(stolenId);
        if (itemBase != nullptr && !itemBase->type.empty())
            stolenType = itemBase->type;
        stolenValue = itemBase != nullptr ? static_cast<float>(std::max(1, itemBase->item.value)) : 1.0f;
        break;
    }
    if (stolenId.empty())
        return Fail(error, "nothing left to pickpocket");
    const float sneaking = mImpl->rpgRules ? RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillSneak) : 5.0f;
    const float agility = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility) : 40.0f;
    const float luck = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck) : 40.0f;
    if (!mImpl->sneaking)
        AddBounty(5, "pickpocket");
    // OpenMW Pickpocket::getChanceModifier / getDetected / pick.
    const float valueTerm =
        10.0f * mImpl->GameSettingFloat("fPickPocketMod", 0.3f) * stolenValue * static_cast<float>(stolenCount);
    const float x = (0.2f * agility + 0.1f * luck + sneaking) * mImpl->PlayerFatigueTerm();
    const float y = (valueTerm + 0.2f * npc->agility + 0.1f * npc->luck + npc->sneak) * mImpl->NpcFatigueTerm(*npc);
    float t = 2.0f * x - y;
    const int minChance = mImpl->GameSettingInt("iPickMinChance", 5);
    const int maxChance = mImpl->GameSettingInt("iPickMaxChance", 75);
    const int roll = mImpl->NextRoll0To99();
    bool detected = false;
    if (t < sneaking / static_cast<float>(minChance)) {
        detected = roll > static_cast<int>(sneaking / static_cast<float>(minChance));
    } else {
        t = std::min(static_cast<float>(maxChance), t);
        detected = roll > static_cast<int>(t);
    }
    const bool success = !detected;
    mImpl->AddSkillUseInternal(RpgSkillSneak, 0.5f);
    mImpl->AddSkillUseInternal(RpgSkillSecurity, 0.5f);
    if (!success) {
        npc->hostile = true;
        AddBounty(40, "pickpocket");
        ShowMessage("Pickpocket failed! " + npc->name + " catches you");
        return Fail(error, "pickpocket failed");
    }
    mImpl->pickpocketedLoot.insert(npc->refEditorId + "|" + LowerAscii(stolenId));
    mImpl->stolenItems.insert(LowerAscii(stolenId));
    AddItem(stolenId, stolenCount, stolenType);
    ShowMessage("Pickpocketed " + stolenId + " from " + npc->name);
    return true;
}

bool GameSession::JoinFaction(const std::string &factionId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmObject *faction = mImpl->world->esm.FindObjectByEditorId(factionId);
    if (faction == nullptr || faction->type != "FACT" || !faction->faction.present)
        return Fail(error, "unknown faction '" + factionId + "'");
    mImpl->rpg.factionId = faction->editorId;
    mImpl->rpg.factionRank = 0;
    const std::string &label = !faction->fullName.empty() ? faction->fullName : faction->editorId;
    ShowMessage("Joined " + label);
    return true;
}

bool GameSession::AdvanceFaction(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (mImpl->rpg.factionId.empty())
        return Fail(error, "not in a faction");
    const EsmObject *faction = mImpl->world->esm.FindObjectByEditorId(mImpl->rpg.factionId);
    if (faction == nullptr || faction->type != "FACT" || !faction->faction.present)
        return Fail(error, "faction record not found");
    if (mImpl->rpg.factionRank >= 9)
        return Fail(error, "already at the highest rank");
    const int nextRank = mImpl->rpg.factionRank + 1;
    const EsmFactionRankData &req = faction->faction.ranks[nextRank];
    if (mImpl->rpgRules) {
        auto attributeValue = [&](int attributeIndex) {
            const int idx = std::max(0, std::min(kRpgAttributeCount - 1, attributeIndex));
            return RpgSystem::EffectiveAttribute(mImpl->rpg, idx);
        };
        const float attrA = attributeValue(faction->faction.attributes[0]);
        const float attrB = attributeValue(faction->faction.attributes[1]);
        std::vector<float> skillValues;
        for (int skillIndex : faction->faction.skills) {
            if (skillIndex >= 0 && skillIndex < kRpgSkillCount)
                skillValues.push_back(RpgSystem::EffectiveSkill(mImpl->rpg, skillIndex));
        }
        std::sort(skillValues.begin(), skillValues.end(), [](float a, float b) { return a > b; });
        const float bestSkill = skillValues.empty() ? 0.0f : skillValues[0];
        const float secondSkill = skillValues.size() > 1 ? skillValues[1] : 0.0f;
        const bool attributesOk = attrA >= static_cast<float>(req.attribute1) &&
                                  attrB >= static_cast<float>(req.attribute2);
        const bool skillsOk = bestSkill >= static_cast<float>(req.primarySkill) &&
                              (req.favouredSkill <= 0 || secondSkill >= static_cast<float>(req.favouredSkill));
        if (!attributesOk || !skillsOk)
            return Fail(error, "does not meet the attribute/skill requirements for promotion");
    }
    mImpl->rpg.factionRank = nextRank;
    const std::string rankName =
        static_cast<size_t>(nextRank) < faction->faction.rankNames.size() &&
                !faction->faction.rankNames[static_cast<size_t>(nextRank)].empty()
            ? faction->faction.rankNames[static_cast<size_t>(nextRank)]
            : ("rank " + std::to_string(nextRank));
    const std::string &label = !faction->fullName.empty() ? faction->fullName : faction->editorId;
    ShowMessage("Promoted to " + rankName + " of " + label);
    return true;
}

bool GameSession::CreateSpell(const std::string &name, int effectA, int effectB, std::string *error, int magnitude,
                              int duration, int range, int area)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmObject *mgefA = mImpl->FindMagicEffect(effectA);
    if (mgefA == nullptr || !mgefA->magicEffect.present)
        return Fail(error, "unknown magic effect " + std::to_string(effectA));
    const EsmObject *mgefB = effectB >= 0 ? mImpl->FindMagicEffect(effectB) : nullptr;
    if (effectB >= 0 && (mgefB == nullptr || !mgefB->magicEffect.present))
        return Fail(error, "unknown magic effect " + std::to_string(effectB));
    const int schoolSkill = RpgSystem::MagicSchoolSkill(mgefA->magicEffect.school);
    float skillLevel = 30.0f;
    if (mImpl->rpgRules && schoolSkill >= 0) {
        skillLevel = RpgSystem::EffectiveSkill(mImpl->rpg, schoolSkill);
        if (skillLevel < 10.0f)
            return Fail(error, "school skill is too low to create this spell");
    }
    const int resolvedMagnitude =
        magnitude > 0 ? std::max(1, std::min(100, magnitude))
                      : std::max(1, static_cast<int>(5.0f + skillLevel / 10.0f));
    const int resolvedDuration =
        duration > 0 ? std::max(1, std::min(120, duration))
                     : std::max(1, static_cast<int>(5.0f + skillLevel / 5.0f));
    std::vector<EsmSpellEffect> effects;
    auto appendEffect = [&](int effectIndex) {
        EsmSpellEffect fx;
        fx.effectIndex = static_cast<int16_t>(effectIndex);
        fx.duration = resolvedDuration;
        fx.magnitudeMin = resolvedMagnitude;
        fx.magnitudeMax = resolvedMagnitude;
        fx.range = std::clamp(range, 0, 2);
        fx.area = std::max(0, std::min(50, area));
        fx.skill = -1;
        fx.attribute = -1;
        effects.push_back(fx);
    };
    appendEffect(effectA);
    if (mgefB != nullptr)
        appendEffect(effectB);
    if (!CreateSpellFromEffects(name, effects, error))
        return false;
    if (mImpl->rpgRules && schoolSkill >= 0)
        mImpl->AddSkillUseInternal(schoolSkill, 1.0f);
    return true;
}

bool GameSession::CreateSpellFromEffects(const std::string &name, const std::vector<EsmSpellEffect> &effects,
                                         std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (effects.empty())
        return Fail(error, "spell needs at least one effect");
    float rawCost = 0.0f;
    int schoolSkill = -1;
    for (const EsmSpellEffect &fx : effects) {
        const EsmObject *mgef = mImpl->FindMagicEffect(fx.effectIndex);
        if (mgef == nullptr || !mgef->magicEffect.present)
            return Fail(error, "unknown magic effect " + std::to_string(fx.effectIndex));
        if ((mgef->magicEffect.flags & 0x200) == 0) // AllowSpellmaking
            return Fail(error, "magic effect cannot be used for spellmaking");
        if (schoolSkill < 0)
            schoolSkill = RpgSystem::MagicSchoolSkill(mgef->magicEffect.school);
        const float baseCost = std::max(1.0f, mgef->magicEffect.baseCost);
        const float mag = 0.5f * static_cast<float>(fx.magnitudeMin + fx.magnitudeMax);
        float cost = baseCost * (1.0f + std::max(0.0f, mag) / 10.0f) *
                     (1.0f + static_cast<float>(std::max(0, fx.duration)) / 10.0f) *
                     (1.0f + static_cast<float>(std::max(0, fx.area)) / 20.0f);
        if (fx.range == 2)
            cost *= 1.25f;
        rawCost += cost;
    }
    if (mImpl->rpgRules && schoolSkill >= 0 && RpgSystem::EffectiveSkill(mImpl->rpg, schoolSkill) < 10.0f)
        return Fail(error, "school skill is too low to create this spell");
    const int cost = std::max(5, std::min(500, static_cast<int>(std::lround(rawCost))));
    const int goldCost = mImpl->rpgRules ? cost : 0;
    if (mImpl->playerGold < goldCost)
        return Fail(error, "not enough gold to create this spell (need " + std::to_string(goldCost) + ")");
    mImpl->playerGold -= goldCost;
    EsmObject spell;
    spell.type = "SPEL";
    spell.editorId = "__custom_spell_" + std::to_string(++mImpl->customSpellSerial);
    spell.fullName = name.empty() ? ("Custom Spell " + std::to_string(mImpl->customSpellSerial)) : name;
    spell.spell.present = true;
    spell.spell.type = 0;
    spell.spell.cost = cost;
    spell.spell.flags = 0;
    spell.spell.effects = effects;
    const std::string id = spell.editorId;
    const std::string displayName = spell.fullName;
    mImpl->customSpells[id] = std::move(spell);
    mImpl->RefreshSpellbook();
    if (mImpl->activeSpellId.empty())
        mImpl->PickDefaultSpell();
    ShowMessage("Created spell " + displayName + " (cost " + std::to_string(cost) + " magicka" +
                (goldCost > 0 ? ", " + std::to_string(goldCost) + " gold)" : ")"));
    return true;
}

bool GameSession::BrewPotion(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    auto sameEffect = [](const EsmObject &a, int i, const EsmObject &b, int j) {
        return a.ingredientEffects[static_cast<size_t>(i)] >= 0 &&
               a.ingredientEffects[static_cast<size_t>(i)] == b.ingredientEffects[static_cast<size_t>(j)] &&
               a.ingredientEffectSkill[static_cast<size_t>(i)] == b.ingredientEffectSkill[static_cast<size_t>(j)] &&
               a.ingredientEffectAttribute[static_cast<size_t>(i)] ==
                   b.ingredientEffectAttribute[static_cast<size_t>(j)];
    };
    std::vector<std::pair<std::string, const EsmObject *>> ingredients;
    for (const auto &category : mImpl->inventory) {
        for (const auto &item : category.second) {
            if (item.second <= 0)
                continue;
            const EsmObject *obj = mImpl->world->esm.FindObjectByEditorId(item.first);
            if (obj == nullptr || obj->type != "INGR")
                continue;
            if (std::find_if(ingredients.begin(), ingredients.end(),
                             [&](const auto &entry) { return entry.first == item.first; }) == ingredients.end())
                ingredients.emplace_back(item.first, obj);
        }
    }
    if (ingredients.size() < 2)
        return Fail(error, "need two different ingredients");
    for (size_t a = 0; a < ingredients.size(); ++a) {
        for (size_t b = a + 1; b < ingredients.size(); ++b) {
            bool shares = false;
            for (int i = 0; i < 4 && !shares; ++i) {
                for (int j = 0; j < 4; ++j) {
                    if (sameEffect(*ingredients[a].second, i, *ingredients[b].second, j)) {
                        shares = true;
                        break;
                    }
                }
            }
            if (shares)
                return BrewPotionFromIngredients({ingredients[a].first, ingredients[b].first}, error);
        }
    }
    return Fail(error, "ingredients share no effect");
}

bool GameSession::BrewPotionFromIngredients(const std::vector<std::string> &ingredientIds, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    auto sameEffect = [](const EsmObject &a, int i, const EsmObject &b, int j) {
        return a.ingredientEffects[static_cast<size_t>(i)] >= 0 &&
               a.ingredientEffects[static_cast<size_t>(i)] == b.ingredientEffects[static_cast<size_t>(j)] &&
               a.ingredientEffectSkill[static_cast<size_t>(i)] == b.ingredientEffectSkill[static_cast<size_t>(j)] &&
               a.ingredientEffectAttribute[static_cast<size_t>(i)] ==
                   b.ingredientEffectAttribute[static_cast<size_t>(j)];
    };
    if (ingredientIds.size() < 2 || ingredientIds.size() > 4)
        return Fail(error, "choose 2 to 4 ingredients");
    std::vector<std::pair<std::string, const EsmObject *>> ingredients;
    for (const std::string &id : ingredientIds) {
        if (id.empty() || ItemCount(id) <= 0)
            return Fail(error, "missing ingredient '" + id + "'");
        if (std::find_if(ingredients.begin(), ingredients.end(),
                         [&](const auto &entry) { return LowerAscii(entry.first) == LowerAscii(id); }) !=
            ingredients.end())
            return Fail(error, "duplicate ingredient '" + id + "'");
        const EsmObject *obj = mImpl->world->esm.FindObjectByEditorId(id);
        if (obj == nullptr || obj->type != "INGR")
            return Fail(error, "'" + id + "' is not an ingredient");
        ingredients.emplace_back(id, obj);
    }
    // Best quality apparatus per type: 0 mortar, 1 alembic, 2 calcinator, 3 retort.
    float toolQuality[4] = {};
    bool toolPresent[4] = {};
    for (const auto &category : mImpl->inventory) {
        for (const auto &item : category.second) {
            if (item.second <= 0)
                continue;
            const EsmObject *tool = mImpl->world->esm.FindObjectByEditorId(item.first);
            if (tool == nullptr || tool->type != "APPA" || !tool->item.present)
                continue;
            const int type = tool->item.type;
            if (type < 0 || type >= 4)
                continue;
            if (!toolPresent[type] || tool->item.quality > toolQuality[type]) {
                toolPresent[type] = true;
                toolQuality[type] = std::max(0.0f, tool->item.quality);
            }
        }
    }
    if (!toolPresent[0])
        return Fail(error, "need a mortar and pestle to brew potions");
    std::vector<std::pair<const EsmObject *, int>> sharedSlots;
    for (const auto &ingredient : ingredients) {
        const EsmObject *carrier = ingredient.second;
        for (int slot = 0; slot < 4; ++slot) {
            const int effectIndex = carrier->ingredientEffects[static_cast<size_t>(slot)];
            if (effectIndex < 0)
                continue;
            bool duplicate = false;
            for (const auto &existing : sharedSlots) {
                if (sameEffect(*carrier, slot, *existing.first, existing.second))
                    duplicate = true;
            }
            if (duplicate)
                continue;
            int carriers = 0;
            for (const auto &other : ingredients) {
                for (int j = 0; j < 4; ++j) {
                    if (sameEffect(*carrier, slot, *other.second, j)) {
                        ++carriers;
                        break;
                    }
                }
            }
            if (carriers >= 2)
                sharedSlots.emplace_back(carrier, slot);
        }
    }
    if (sharedSlots.empty())
        return Fail(error, "ingredients share no effect");
    const float alchemySkill = mImpl->rpgRules ? RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillAlchemy) : 5.0f;
    const float intelligence =
        mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrIntelligence) : 40.0f;
    const float luck = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck) : 40.0f;
    // OpenMW Alchemy::getAlchemyFactor / updateEffects.
    const float alchemyFactor = alchemySkill + 0.1f * intelligence + 0.1f * luck;
    const float strengthMult = mImpl->GameSettingFloat("fPotionStrengthMult", 0.5f);
    const float potionX = alchemyFactor * toolQuality[0] * strengthMult;
    const float magMult = std::max(0.01f, mImpl->GameSettingFloat("fPotionT1MagMult", 1.5f));
    const float durMult = std::max(0.01f, mImpl->GameSettingFloat("fPotionT1DurMult", 0.5f));
    auto applyTools = [&](int flags, float &value) {
        const bool hasMagnitude = (flags & 0x8) == 0;
        const bool hasDuration = (flags & 0x4) == 0;
        const bool negative = (flags & 0x10) != 0;
        const int tool = negative ? 1 : 3;
        int setup = 0;
        if (toolPresent[tool] && toolPresent[2])
            setup = 1;
        else if (toolPresent[tool])
            setup = 2;
        else if (toolPresent[2])
            setup = 3;
        else
            return;
        const float toolQ = (setup == 1 || setup == 2) ? toolQuality[tool] : 0.0f;
        const float calQ = (setup == 1 || setup == 3) ? toolQuality[2] : 0.0f;
        float quality = 1.0f;
        switch (setup) {
        case 1:
            quality = negative
                          ? 2.0f * toolQ + 3.0f * calQ
                          : (hasMagnitude && hasDuration ? 2.0f * toolQ + calQ
                                                         : (2.0f / 3.0f) * (toolQ + calQ) + 0.5f);
            break;
        case 2:
            quality = negative ? 1.0f + toolQ
                               : (hasMagnitude && hasDuration ? toolQ : toolQ + 0.5f);
            break;
        case 3:
            quality = hasMagnitude && hasDuration ? calQ : calQ + 0.5f;
            break;
        default:
            break;
        }
        if (setup == 3 || !negative)
            value += quality;
        else if (quality != 0.0f)
            value /= quality;
    };
    std::vector<EsmSpellEffect> effects;
    for (const auto &shared : sharedSlots) {
        const EsmObject *carrier = shared.first;
        const int slot = shared.second;
        const int effectIndex = carrier->ingredientEffects[static_cast<size_t>(slot)];
        const EsmObject *mgef = mImpl->FindMagicEffect(effectIndex);
        if (mgef == nullptr || !mgef->magicEffect.present || mgef->magicEffect.baseCost <= 0.0f)
            return Fail(error, "invalid magic effect data for ingredient");
        const int flags = mgef->magicEffect.flags;
        const float baseCost = mgef->magicEffect.baseCost;
        float magnitude = (flags & 0x8) ? 1.0f : (potionX / magMult) / baseCost;
        float duration = (flags & 0x4) ? 1.0f : (potionX / durMult) / baseCost;
        if ((flags & 0x8) == 0)
            applyTools(flags, magnitude);
        if ((flags & 0x4) == 0)
            applyTools(flags, duration);
        duration = std::round(duration);
        magnitude = std::round(magnitude);
        if (magnitude > 0.0f && duration > 0.0f) {
            EsmSpellEffect fx;
            fx.effectIndex = static_cast<int16_t>(effectIndex);
            fx.skill = (flags & 0x1) && carrier->ingredientEffectSkill[static_cast<size_t>(slot)] >= 0
                           ? carrier->ingredientEffectSkill[static_cast<size_t>(slot)]
                           : -1;
            fx.attribute = (flags & 0x2) && carrier->ingredientEffectAttribute[static_cast<size_t>(slot)] >= 0
                               ? carrier->ingredientEffectAttribute[static_cast<size_t>(slot)]
                               : -1;
            fx.magnitudeMin = static_cast<int>(magnitude);
            fx.magnitudeMax = static_cast<int>(magnitude);
            // Our effect runtime keys instants off duration == 0; TES3 NoDuration effects are instant.
            fx.duration = (flags & 0x4) ? 0 : static_cast<int>(duration);
            fx.range = 0;
            fx.area = 0;
            effects.push_back(fx);
        }
    }
    for (const auto &ingredient : ingredients)
        RemoveItem(ingredient.first, 1);
    if (effects.empty()) {
        mImpl->AddSkillUseInternal(RpgSkillAlchemy, 1.0f);
        return Fail(error, "alchemy produced no effect");
    }
    if (alchemyFactor < static_cast<float>(mImpl->NextRoll0To99()))
        return Fail(error, "brewing failed");
    mImpl->AddSkillUseInternal(RpgSkillAlchemy, 1.0f);
    const std::string potionId = "__brewed_potion_" + std::to_string(++mImpl->brewedPotionSerial);
    mImpl->customPotionEffects[potionId] = effects;
    mImpl->customItemNames[potionId] = std::string("Brewed ") + RpgSystem::EffectName(effects.front().effectIndex) +
                                       " potion";
    AddItem(potionId, 1, "ALCH");
    ShowMessage("Brewed a potion (" + std::to_string(effects.size()) + " effects)");
    return true;
}

bool GameSession::EnchantItem(const std::string &itemId, int effectIndex, std::string *error, int magnitude,
                              int duration, const std::string &soulGemId, int enchantType, int range, int area)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (ItemCount(itemId) <= 0)
        return Fail(error, "item '" + itemId + "' is not in inventory");
    const EsmObject *item = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (item == nullptr || (item->type != "WEAP" && item->type != "ARMO" && item->type != "CLOT"))
        return Fail(error, "only weapons, armor and clothing can be enchanted");
    if (enchantType < 0 || enchantType > 3)
        return Fail(error, "invalid enchantment type");
    const EsmObject *mgef = mImpl->FindMagicEffect(effectIndex);
    if (mgef == nullptr || !mgef->magicEffect.present)
        return Fail(error, "unknown magic effect " + std::to_string(effectIndex));
    if ((mgef->magicEffect.flags & 0x400) == 0) // AllowEnchanting
        return Fail(error, "magic effect cannot be used for enchanting");
    std::string gemId;
    int bestGemCharge = 0;
    if (!soulGemId.empty()) {
        const auto filled = mImpl->soulGemCharges.find(LowerAscii(soulGemId));
        if (ItemCount(soulGemId) <= 0 || !mImpl->IsSoulGemItemId(soulGemId) || filled == mImpl->soulGemCharges.end() ||
            filled->second.empty())
            return Fail(error, "selected filled soul gem is not available");
        for (const FilledSoulGem &gem : filled->second)
            bestGemCharge = std::max(bestGemCharge, gem.soul);
        gemId = soulGemId;
    } else {
        for (const auto &category : mImpl->inventory) {
            for (const auto &entry : category.second) {
                if (entry.second <= 0 || !mImpl->IsSoulGemItemId(entry.first))
                    continue;
                const auto filled = mImpl->soulGemCharges.find(LowerAscii(entry.first));
                if (filled == mImpl->soulGemCharges.end() || filled->second.empty())
                    continue;
                int charge = 0;
                for (const FilledSoulGem &gem : filled->second)
                    charge = std::max(charge, gem.soul);
                if (gemId.empty() || charge > bestGemCharge) {
                    gemId = entry.first;
                    bestGemCharge = charge;
                }
            }
        }
    }
    if (gemId.empty())
        return Fail(error, "no filled soul gem in inventory");
    const float enchantSkill = mImpl->rpgRules ? RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillEnchant) : 5.0f;
    const int resolvedMagnitude = magnitude > 0 ? std::max(1, std::min(100, magnitude)) : 1;
    const int resolvedDuration = enchantType == 3 ? 1 : (duration > 0 ? std::max(1, std::min(120, duration)) : 1);
    EsmSpellEffect fx;
    fx.effectIndex = static_cast<int16_t>(effectIndex);
    fx.magnitudeMin = resolvedMagnitude;
    fx.magnitudeMax = resolvedMagnitude;
    fx.duration = resolvedDuration;
    fx.skill = -1;
    fx.attribute = -1;
    fx.range = std::clamp(range, 0, 2);
    fx.area = std::max(0, std::min(50, area));
    // OpenMW Enchanting::getEffectCosts / getEnchantPoints(false).
    const float effectCostMult = mImpl->GameSettingFloat("fEffectCostMult", 0.5f);
    const float baseCost = std::max(0.0f, mgef->magicEffect.baseCost);
    float cost = (static_cast<float>(2 * resolvedMagnitude) * static_cast<float>(resolvedDuration) + 1.0f) *
                 baseCost * effectCostMult * 0.05f;
    cost = std::max(1.0f, cost);
    if (fx.range == 2) // RT_Target
        cost *= 1.5f;
    if (enchantType == 3)
        cost *= 0.5f;
    const float enchantPoints = std::floor(cost);
    int itemEnchantPoints = 0;
    if (item->type == "WEAP")
        itemEnchantPoints = std::max(0, static_cast<int>(item->weapon.enchant));
    else if (item->type == "ARMO")
        itemEnchantPoints = std::max(0, item->armor.enchant);
    else
        itemEnchantPoints = std::max(20, 100 + item->item.value);
    const float maxEnchantValue =
        static_cast<float>(itemEnchantPoints) * mImpl->GameSettingFloat("fEnchantmentMult", 0.1f);
    if (enchantPoints > maxEnchantValue)
        return Fail(error, "effect exceeds item enchantment capacity (" +
                               std::to_string(static_cast<int>(maxEnchantValue)) + ")");
    const int goldCost = mImpl->rpgRules ? std::max(1, static_cast<int>(enchantPoints)) : 0;
    if (mImpl->playerGold < goldCost)
        return Fail(error, "not enough gold for enchanting (need " + std::to_string(goldCost) + ")");
    // OpenMW Enchanting::getEnchantChance for self-enchant CastOnUse.
    const float intelligence =
        mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrIntelligence) : 40.0f;
    const float luck = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck) : 40.0f;
    const float chanceMult = mImpl->GameSettingFloat("fEnchantmentChanceMult", 3.0f);
    const float x = (enchantSkill - enchantPoints * chanceMult * 1.0f + 0.2f * intelligence + 0.1f * luck) *
                    mImpl->PlayerFatigueTerm();
    const int chance = static_cast<int>(x);
    FilledSoulGem consumedGem;
    if (auto filled = mImpl->soulGemCharges.find(LowerAscii(gemId)); filled != mImpl->soulGemCharges.end()) {
        auto slot = std::max_element(filled->second.begin(), filled->second.end(),
                                     [](const FilledSoulGem &a, const FilledSoulGem &b) { return a.soul < b.soul; });
        if (slot != filled->second.end()) {
            consumedGem = *slot;
            filled->second.erase(slot);
        }
        if (filled->second.empty())
            mImpl->soulGemCharges.erase(filled);
    }
    RemoveItem(gemId, 1);
    if (LowerAscii(gemId) == "misc_soulgem_azura") {
        AddItem(gemId, 1, "MISC");
        // Azura's Star is reusable; restore one charge entry on the returned star.
        mImpl->soulGemCharges[LowerAscii(gemId)].push_back(consumedGem);
    }
    const int roll = mImpl->NextRoll0To99();
    if (chance <= roll)
        return Fail(error, "enchanting failed (soul gem consumed)");
    mImpl->playerGold -= goldCost;
    mImpl->AddSkillUseInternal(RpgSkillEnchant, 1.0f);
    mImpl->enchantedItems[itemId].push_back(fx);
    mImpl->enchantedItemCastCosts[itemId] += std::max(1, static_cast<int>(enchantPoints));
    mImpl->enchantedItemCharges[itemId] += std::max(1, consumedGem.soul);
    mImpl->enchantedItemMaxCharge[itemId] = std::max(mImpl->enchantedItemMaxCharge[itemId],
                                                     mImpl->enchantedItemCharges[itemId]);
    mImpl->enchantedItemTypes[itemId] = enchantType;
    if (enchantType == 3) {
        mImpl->SyncConstantEnchantments();
        mImpl->SyncDerivedStats(false);
    }
    const char *typeLabel = enchantType == 3   ? "constant effect"
                            : enchantType == 1 ? "cast on strike"
                            : enchantType == 0 ? "cast once"
                                               : "cast when used";
    ShowMessage("Enchanted " + (item->fullName.empty() ? itemId : item->fullName) + " (" + typeLabel + ", " +
                std::to_string(goldCost) + " gold)");
    return true;
}

bool GameSession::EnchantEquippedWeapon(int effectIndex, std::string *error, int magnitude, int duration,
                                        const std::string &soulGemId)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    auto it = mImpl->equipment.find("weapon");
    if (it == mImpl->equipment.end() || it->second.empty())
        it = mImpl->equipment.find("WEAP");
    if (it == mImpl->equipment.end() || it->second.empty())
        return Fail(error, "no weapon equipped");
    return EnchantItem(it->second, effectIndex, error, magnitude, duration, soulGemId);
}

bool GameSession::UseItem(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (itemId.empty() || ItemCount(itemId) <= 0)
        return Fail(error, "item '" + itemId + "' is not in inventory");
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr)
        return Fail(error, "unknown item '" + itemId + "'");
    if (base->type == "ALCH")
        return UsePotion(itemId, error);
    if (base->type == "BOOK") {
        if (!base->enchantEditorId.empty()) {
            return UseEnchantedItem(itemId, error);
        }
        return ReadBook(itemId, error);
    }
    if (base->type == "WEAP" || base->type == "ARMO" || base->type == "CLOT")
        return UseEnchantedItem(itemId, error);
    return Fail(error, "item '" + itemId + "' cannot be used");
}

bool GameSession::UseEnchantedItem(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (itemId.empty() || ItemCount(itemId) <= 0)
        return Fail(error, "item '" + itemId + "' is not in inventory");
    mImpl->EnsureEnchantedItemState(itemId);
    const int type = ItemEnchantmentType(itemId);
    if (type < 0)
        return Fail(error, "item '" + itemId + "' is not enchanted");
    const auto effectsIt = mImpl->enchantedItems.find(itemId);
    if (effectsIt == mImpl->enchantedItems.end() || effectsIt->second.empty())
        return Fail(error, "item '" + itemId + "' has no enchantment");
    if (type == 3)
        return Fail(error, "constant enchantments apply while equipped");
    if (type == 1)
        return Fail(error, "this enchantment triggers when striking");
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(itemId);
    const bool scroll = base != nullptr && base->type == "BOOK";
    if (scroll) {
        const bool ok = mImpl->PlayerCastSpellEffects(base->fullName.empty() ? itemId : base->fullName,
                                                       effectsIt->second, error);
        if (ok)
            RemoveItem(itemId, 1);
        return ok;
    }
    if (!mImpl->ConsumeEnchantedItemCharge(itemId))
        return Fail(error, "enchanted item is out of charge");
    const std::string label = base != nullptr && !base->fullName.empty() ? base->fullName : itemId;
    return mImpl->PlayerCastSpellEffects(label, effectsIt->second, error);
}

bool GameSession::ReadBook(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmObject *book = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (book == nullptr || book->type != "BOOK" || !book->item.present)
        return Fail(error, "item '" + itemId + "' is not a book");
    mImpl->lastBookText = book->bookText;
    const std::string title = book->fullName.empty() ? book->editorId : book->fullName;
    if (book->item.type == 1)
        return UseItem(itemId, error);
    bool gainedSkill = false;
    if (book->item.uses >= 0 && book->item.uses < kRpgSkillCount &&
        mImpl->readBooks.insert(LowerAscii(itemId)).second) {
        if (mImpl->rpgRules) {
            RpgSystem::AddSkillUse(mImpl->rpg, book->item.uses, 1.0f);
            mImpl->SyncDerivedStats(false);
        }
        gainedSkill = true;
    }
    ShowMessage(gainedSkill ? "Read " + title + " - " + RpgSystem::SkillName(book->item.uses) + " increased"
                            : "Read " + title);
    return true;
}

const std::string &GameSession::LastBookText() const
{
    static const std::string kEmpty;
    return mImpl ? mImpl->lastBookText : kEmpty;
}

std::string GameSession::ItemEnchantmentId(const std::string &itemId) const
{
    if (mImpl == nullptr || mImpl->world == nullptr)
        return std::string();
    const EsmObject *ench = mImpl->ResolveItemEnchantment(itemId);
    if (ench != nullptr)
        return ench->editorId;
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (base != nullptr && !base->enchantEditorId.empty())
        return base->enchantEditorId;
    if (mImpl->enchantedItems.count(itemId) != 0)
        return "crafted";
    return std::string();
}

int GameSession::ItemEnchantmentType(const std::string &itemId) const
{
    if (mImpl == nullptr)
        return -1;
    const_cast<Impl *>(mImpl.get())->EnsureEnchantedItemState(itemId);
    const auto it = mImpl->enchantedItemTypes.find(itemId);
    return it == mImpl->enchantedItemTypes.end() ? -1 : it->second;
}

bool GameSession::IsBookRead(const std::string &itemId) const
{
    return mImpl != nullptr && mImpl->readBooks.count(LowerAscii(itemId)) != 0;
}

bool GameSession::IsVampire() const { return mImpl && mImpl->isVampire; }
int GameSession::VampireStage() const { return mImpl && mImpl->isVampire ? mImpl->vampireStage : 0; }

bool GameSession::FeedVampire(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    if (!mImpl->isVampire)
        return Fail(error, "you are not a vampire");
    const Vec3 playerPos = PlayerPosition();
    size_t best = mImpl->npcs.size();
    float bestDist = 2.2f;
    for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
        const NpcEntry &npc = mImpl->npcs[i];
        if (!npc.alive || npc.disabled || npc.movedAway || npc.summoned)
            continue;
        const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
        if (base == nullptr || base->type != "NPC_")
            continue;
        const float dist = Length(Sub(NpcPosition(npc), playerPos));
        if (dist < bestDist) {
            bestDist = dist;
            best = i;
        }
    }
    if (best == mImpl->npcs.size())
        return Fail(error, "no one nearby to feed on");
    mImpl->vampireStage = std::max(1, mImpl->vampireStage - 1);
    mImpl->vampireLastDay = mImpl->gameDay;
    mImpl->stats.health = std::min(mImpl->stats.maxHealth, mImpl->stats.health + 25.0f);
    ShowMessage("You fed on " + mImpl->npcs[best].name + " (vampire stage " + std::to_string(mImpl->vampireStage) + ")");
    return true;
}

bool GameSession::HasServiceNearby(int serviceMask, float range) const
{
    if (!IsInitialized() || mImpl->world == nullptr || serviceMask == 0)
        return false;
    const Vec3 playerPos = PlayerPosition();
    for (const NpcEntry &npc : mImpl->npcs) {
        if (!npc.alive || npc.disabled || npc.movedAway)
            continue;
        if (Length(Sub(NpcPosition(npc), playerPos)) > range)
            continue;
        const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
        if (base != nullptr && (base->aiData.services & serviceMask) != 0)
            return true;
    }
    return false;
}

int GameSession::ItemMaxCondition(const std::string &itemId) const
{
    if (mImpl == nullptr || mImpl->world == nullptr)
        return 0;
    const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (base == nullptr)
        return 0;
    if (base->type == "WEAP" && base->weapon.present)
        return std::max(0, static_cast<int>(base->weapon.health));
    if (base->type == "ARMO" && base->armor.present)
        return std::max(0, base->armor.health);
    return 0;
}

int GameSession::ItemCondition(const std::string &itemId) const
{
    if (mImpl == nullptr)
        return 0;
    const auto it = mImpl->itemConditions.find(itemId);
    if (it != mImpl->itemConditions.end())
        return it->second;
    return ItemMaxCondition(itemId);
}

bool GameSession::RepairItem(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const int maxCond = ItemMaxCondition(itemId);
    if (maxCond <= 0 || ItemCount(itemId) <= 0)
        return Fail(error, "item '" + itemId + "' cannot be repaired");
    int &condition = mImpl->itemConditions[itemId];
    if (condition <= 0)
        condition = maxCond;
    if (condition >= maxCond)
        return Fail(error, "item is already in good condition");
    const float armorer = mImpl->rpgRules ? RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillArmorer) : 5.0f;
    // Prefer a repair tool from inventory (REPA item: uses + quality).
    std::string toolId;
    float toolQuality = 0.0f;
    int toolRemaining = 0;
    for (const auto &category : mImpl->inventory) {
        for (const auto &entry : category.second) {
            if (entry.second <= 0)
                continue;
            const EsmObject *obj = mImpl->world->esm.FindObjectByEditorId(entry.first);
            if (obj == nullptr || obj->type != "REPA" || !obj->item.present)
                continue;
            const auto usesIt = mImpl->toolUses.find(entry.first);
            const int remaining = usesIt != mImpl->toolUses.end() ? usesIt->second : obj->item.uses;
            if (remaining <= 0)
                continue;
            if (toolId.empty() || obj->item.quality > toolQuality) {
                toolId = entry.first;
                toolQuality = obj->item.quality;
                toolRemaining = remaining;
            }
        }
    }
    if (!toolId.empty()) {
        const int restore = std::max(1, static_cast<int>(std::lround(toolQuality * (1.0f + armorer / 100.0f))));
        condition = std::min(maxCond, condition + restore);
        if (toolRemaining <= 1) {
            mImpl->toolUses.erase(toolId);
            RemoveItem(toolId, 1);
        } else {
            mImpl->toolUses[toolId] = toolRemaining - 1;
        }
        if (mImpl->rpgRules)
            mImpl->AddSkillUseInternal(RpgSkillArmorer, 0.5f);
        ShowMessage("Repaired " + itemId + " (" + std::to_string(condition) + "/" + std::to_string(maxCond) + ")");
        return true;
    }
    const EsmObject *repairNpc = nullptr;
    for (const NpcEntry &npc : mImpl->npcs) {
        if (!npc.alive || npc.disabled)
            continue;
        if (Length(Sub(NpcPosition(npc), PlayerPosition())) > 4.0f)
            continue;
        const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
        if (base != nullptr && (base->aiData.services & EconomyService::kRepair) != 0) {
            repairNpc = base;
            break;
        }
    }
    if (repairNpc == nullptr)
        return Fail(error, "need repair tools or a repair service");
    const int cost = std::max(1, (maxCond - condition) * 2);
    if (mImpl->playerGold < cost)
        return Fail(error, "not enough gold for repairs (need " + std::to_string(cost) + ")");
    mImpl->playerGold -= cost;
    condition = maxCond;
    ShowMessage("Repaired " + itemId + " for " + std::to_string(cost) + " gold");
    return true;
}

std::array<int, kRpgAttributeCount> GameSession::LevelUpMultipliers() const
{
    if (mImpl == nullptr)
        return {};
    return RpgSystem::LevelUpMultipliers(mImpl->rpg);
}

bool GameSession::ConfirmLevelUp(const std::vector<int> &attributes, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (!mImpl->rpgRules || !RpgSystem::LevelUpReady(mImpl->rpg))
        return Fail(error, "no level-up is pending");
    if (attributes.size() != 3)
        return Fail(error, "choose exactly three attributes");
    if (!RpgSystem::ApplyLevelUp(mImpl->rpg, attributes))
        return Fail(error, "invalid attribute selection");
    mImpl->stats.level = std::max(mImpl->stats.level, mImpl->rpg.level);
    const float oldMaxHealth = mImpl->stats.maxHealth;
    const float oldMaxMagicka = mImpl->stats.maxMagicka;
    const float oldMaxStamina = mImpl->stats.maxStamina;
    mImpl->SyncDerivedStats(false);
    mImpl->stats.health = std::min(mImpl->stats.maxHealth,
                                   mImpl->stats.health + std::max(0.0f, mImpl->stats.maxHealth - oldMaxHealth));
    mImpl->stats.magicka = std::min(mImpl->stats.maxMagicka,
                                    mImpl->stats.magicka + std::max(0.0f, mImpl->stats.maxMagicka - oldMaxMagicka));
    mImpl->stats.stamina = std::min(mImpl->stats.maxStamina,
                                    mImpl->stats.stamina + std::max(0.0f, mImpl->stats.maxStamina - oldMaxStamina));
    mImpl->SyncIdentityAbilities();
    ShowMessage("Level up! You are now level " + std::to_string(mImpl->stats.level));
    return true;
}

int GameSession::TravelCost(const std::string &destination) const
{
    if (mImpl == nullptr || destination.empty())
        return 0;
    for (size_t i = 0; i < mImpl->dialogueTravelNames.size() && i < mImpl->dialogueTravelDests.size(); ++i) {
        if (LowerAscii(mImpl->dialogueTravelNames[i]) != LowerAscii(destination))
            continue;
        const Vec3 target = GameToEnginePoint(mImpl->dialogueTravelDests[i].position);
        const float distance = Length(Sub(target, PlayerPosition()));
        return std::clamp(1 + static_cast<int>(distance / 120.0f), 1, 100);
    }
    return 0;
}

float GameSession::TravelHours(const std::string &destination) const
{
    if (mImpl == nullptr || destination.empty())
        return 0.0f;
    for (size_t i = 0; i < mImpl->dialogueTravelNames.size() && i < mImpl->dialogueTravelDests.size(); ++i) {
        if (LowerAscii(mImpl->dialogueTravelNames[i]) != LowerAscii(destination))
            continue;
        const Vec3 target = GameToEnginePoint(mImpl->dialogueTravelDests[i].position);
        const float distance = Length(Sub(target, PlayerPosition()));
        return std::clamp(distance / 300.0f, 0.5f, 24.0f);
    }
    return 0.0f;
}

float GameSession::SwimSpeedMultiplier() const
{
    if (mImpl == nullptr)
        return 1.0f;
    return 1.0f + std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::SwiftSwim)) / 100.0f;
}

float GameSession::JumpMultiplier() const
{
    if (mImpl == nullptr)
        return 1.0f;
    return 1.0f + std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Jump)) / 100.0f;
}

float GameSession::BreathRemaining() const
{
    return mImpl ? std::max(0.0f, mImpl->breathRemaining) : 0.0f;
}

float GameSession::EffectiveWeight() const
{
    if (mImpl == nullptr)
        return 0.0f;
    return std::max(0.0f, CurrentWeight() -
                               std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Feather)) +
                               std::max(0.0f, RpgSystem::ActiveEffectMagnitude(mImpl->rpg, RpgEffect::Burden)));
}

std::vector<std::string> GameSession::DetectedTargets() const
{
    std::vector<std::string> out;
    if (mImpl == nullptr || mImpl->world == nullptr)
        return out;
    const Vec3 playerPos = PlayerPosition();
    std::set<std::string> seen;
    for (const RpgActiveEffect &fx : mImpl->rpg.activeEffects) {
        if (fx.remaining <= 0.0f)
            continue;
        if (fx.effectIndex != RpgEffect::DetectAnimal && fx.effectIndex != RpgEffect::DetectEnchantment &&
            fx.effectIndex != RpgEffect::DetectKey)
            continue;
        const float radius = std::max(3.0f, std::min(60.0f, fx.magnitude * 0.2f));
        if (fx.effectIndex == RpgEffect::DetectAnimal) {
            for (const NpcEntry &npc : mImpl->npcs) {
                if (!npc.alive || npc.disabled || npc.movedAway)
                    continue;
                const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
                if (base == nullptr || base->type != "CREA")
                    continue;
                if (Length(Sub(NpcPosition(npc), playerPos)) <= radius && seen.insert(npc.name).second)
                    out.push_back(npc.name);
            }
        } else {
            for (const GameInstance &inst : mImpl->world->cell.instances) {
                if (inst.collected)
                    continue;
                if (Length(Sub(inst.position, playerPos)) > radius)
                    continue;
                const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(inst.baseEditorId);
                if (base == nullptr)
                    continue;
                const bool key = LowerAscii(base->editorId).find("key") != std::string::npos ||
                                 LowerAscii(base->fullName).find("key") != std::string::npos;
                const bool enchanted = !base->enchantEditorId.empty();
                if ((fx.effectIndex == RpgEffect::DetectKey && key) ||
                    (fx.effectIndex == RpgEffect::DetectEnchantment && enchanted)) {
                    const std::string label = base->fullName.empty() ? base->editorId : base->fullName;
                    if (seen.insert(label).second)
                        out.push_back(label);
                }
            }
        }
    }
    return out;
}

bool GameSession::HasMarkedLocation() const { return mImpl && mImpl->markedLocation.valid; }

bool GameSession::RecallToMark(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (!mImpl->markedLocation.valid)
        return Fail(error, "you have no marked location");
    mImpl->pendingCellTravel.active = true;
    mImpl->pendingCellTravel.cellName = mImpl->markedLocation.cellId;
    mImpl->pendingCellTravel.position = mImpl->markedLocation.position;
    mImpl->pendingCellTravel.yaw = mImpl->markedLocation.yaw;
    mImpl->pendingCellTravel.exterior = mImpl->markedLocation.exterior;
    mImpl->pendingCellTravel.gridX = mImpl->markedLocation.gridX;
    mImpl->pendingCellTravel.gridY = mImpl->markedLocation.gridY;
    ShowMessage("Recalled to marked location");
    return true;
}

bool GameSession::Intervention(bool almsivi, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmPlugin &esm = mImpl->world->esm;
    const Vec3 playerPos = PlayerPosition();
    bool found = false;
    float bestDist = 1.0e30f;
    std::string bestCellId;
    bool bestExterior = false;
    int32_t bestGx = 0, bestGy = 0;
    Vec3 bestPos{};
    for (const EsmCell &cell : esm.cells) {
        const bool exterior = !cell.IsInterior();
        for (const EsmRef &ref : cell.refs) {
            const EsmObject *base = esm.FindObject(ref.baseFormId);
            if (base == nullptr || (base->type != "STAT" && base->type != "ACTI" && base->type != "DOOR"))
                continue;
            const std::string text = LowerAscii(base->editorId + " " + base->fullName);
            if (almsivi) {
                if (text.find("shrine") == std::string::npos && text.find("temple") == std::string::npos &&
                    text.find("almsivi") == std::string::npos)
                    continue;
            } else {
                if (text.find("shrine") == std::string::npos && text.find("imperial") == std::string::npos &&
                    text.find("divine") == std::string::npos)
                    continue;
            }
            const Vec3 pos = GameToEnginePoint(ref.position);
            const float dist = Length(Sub(pos, playerPos));
            if (dist < bestDist) {
                bestDist = dist;
                found = true;
                bestCellId = cell.editorId.empty() ? ("Cell_" + std::to_string(cell.gridX) + "_" + std::to_string(cell.gridY))
                                                    : cell.editorId;
                bestExterior = exterior;
                bestGx = cell.gridX;
                bestGy = cell.gridY;
                bestPos = pos;
            }
        }
    }
    if (!found)
        return Fail(error, "no shrine found");
    mImpl->pendingCellTravel.active = true;
    mImpl->pendingCellTravel.cellName = bestCellId;
    mImpl->pendingCellTravel.position = bestPos;
    mImpl->pendingCellTravel.yaw = 0.0f;
    mImpl->pendingCellTravel.exterior = bestExterior;
    mImpl->pendingCellTravel.gridX = bestGx;
    mImpl->pendingCellTravel.gridY = bestGy;
    (void)playerPos;
    return true;
}

bool GameSession::DisarmTrap(const std::string &refEditorId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized() || mImpl->world == nullptr)
        return Fail(error, "game session is not initialized");
    const EsmRef *ref = mImpl->FindActiveRef(refEditorId);
    if (ref == nullptr)
        return Fail(error, "unknown trap reference '" + refEditorId + "'");
    if (ref->trapEditorId.empty())
        return Fail(error, "reference has no trap");
    if (mImpl->disarmedTraps.count(refEditorId) != 0 || mImpl->triggeredTraps.count(refEditorId) != 0)
        return Fail(error, "trap is already spent");
    std::string probeId;
    for (const auto &entry : mImpl->inventory) {
        if (entry.first != "PROB")
            continue;
        for (const auto &item : entry.second) {
            if (item.second > 0) {
                probeId = item.first;
                break;
            }
        }
        if (!probeId.empty())
            break;
    }
    if (probeId.empty())
        return Fail(error, "need a probe to disarm the trap");
    const float security = mImpl->rpgRules ? RpgSystem::EffectiveSkill(mImpl->rpg, RpgSkillSecurity) : 5.0f;
    const float agility = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility) : 40.0f;
    const float luck = mImpl->rpgRules ? RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck) : 40.0f;
    const float chance = std::clamp(security + agility * 0.2f + luck * 0.1f - ref->lockLevel * 0.5f, 5.0f, 95.0f);
    mImpl->ConsumeLockpickUse(probeId);
    if (mImpl->rpgRules)
        mImpl->AddSkillUseInternal(RpgSkillSecurity, 0.5f);
    mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
    const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
    if (roll >= static_cast<int>(chance))
        return Fail(error, "failed to disarm the trap");
    mImpl->disarmedTraps.insert(refEditorId);
    ShowMessage("Disarmed trap");
    return true;
}

bool GameSession::Save(const std::string &path, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    mImpl->CaptureNpcRuntimeState();
    const std::time_t now = std::time(nullptr);
    std::tm tmValue{};
#ifdef _WIN32
    localtime_s(&tmValue, &now);
#else
    localtime_r(&now, &tmValue);
#endif
    std::ostringstream timeStream;
    timeStream << std::put_time(&tmValue, "%Y-%m-%d %H:%M");
    const std::string characterLabel =
        RpgSystem::RaceDisplayName(mImpl->world->esm, mImpl->rpg.raceId) + " " +
        RpgSystem::ClassDisplayName(mImpl->world->esm, mImpl->rpg.classId) + " Lv " +
        std::to_string(std::max(1, mImpl->stats.level));
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9);
    {
        std::error_code dirEc;
        const std::filesystem::path parent = std::filesystem::u8path(path).parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, dirEc);
            std::error_code existsEc;
            if (dirEc && !std::filesystem::exists(parent, existsEc))
                return Fail(error, "failed to create save directory '" + parent.u8string() + "': " + dirEc.message());
        }
    }
    const Vec3 pos = PlayerPosition();
    const PlayerStats &s = mImpl->stats;
    out << "{\n";
    out << "  \"version\": 1,\n";
    out << "  \"saveSchemaVersion\": " << kCurrentSaveSchemaVersion << ",\n";
    out << "  \"meta\": {\"character\": \"" << JsonEscape(characterLabel) << "\", \"cell\": \""
        << JsonEscape(mImpl->cellEditorId) << "\", \"savedAt\": \"" << JsonEscape(timeStream.str()) << "\"},\n";
    out << "  \"cell\": \"" << JsonEscape(mImpl->cellEditorId) << "\",\n";
    out << "  \"hasGrid\": " << (mImpl->world->cell.exterior ? "true" : "false") << ",\n";
    out << "  \"gridX\": " << (mImpl->world->cell.exterior ? mImpl->world->cell.gridX : 0) << ",\n";
    out << "  \"gridY\": " << (mImpl->world->cell.exterior ? mImpl->world->cell.gridY : 0) << ",\n";
    out << "  \"player\": {\"x\": " << pos.x << ", \"y\": " << pos.y << ", \"z\": " << pos.z
        << ", \"yaw\": " << mImpl->yaw << ", \"pitch\": " << mImpl->pitch << "},\n";
    out << "  \"stats\": {\"health\": " << s.health << ", \"maxHealth\": " << s.maxHealth
        << ", \"magicka\": " << s.magicka << ", \"maxMagicka\": " << s.maxMagicka
        << ", \"stamina\": " << s.stamina << ", \"maxStamina\": " << s.maxStamina
        << ", \"level\": " << s.level << ", \"xp\": " << s.xp
        << ", \"dead\": " << (s.dead ? "true" : "false") << "},\n";
    out << "  \"inventory\": {";
    bool firstCategory = true;
    for (const auto &category : mImpl->inventory) {
        if (!firstCategory)
            out << ", ";
        firstCategory = false;
        out << "\"" << JsonEscape(category.first) << "\": {";
        bool firstItem = true;
        for (const auto &item : category.second) {
            if (!firstItem)
                out << ", ";
            firstItem = false;
            out << "\"" << JsonEscape(item.first) << "\": " << item.second;
        }
        out << "}";
    }
    out << "},\n";
    out << "  \"equipment\": {";
    bool firstEquip = true;
    for (const auto &slot : mImpl->equipment) {
        if (!firstEquip)
            out << ", ";
        firstEquip = false;
        out << "\"" << JsonEscape(slot.first) << "\": \"" << JsonEscape(slot.second) << "\"";
    }
    out << "},\n";
    out << "  \"gold\": " << mImpl->playerGold << ",\n";
    out << "  \"bounty\": " << mImpl->bounty << ",\n";
    out << "  \"containerContents\": {";
    bool firstContainer = true;
    for (const auto &container : mImpl->containerContents) {
        if (!firstContainer)
            out << ", ";
        firstContainer = false;
        out << "\"" << JsonEscape(container.first) << "\": {";
        bool firstItem = true;
        for (const auto &item : container.second) {
            if (!firstItem)
                out << ", ";
            firstItem = false;
            out << "\"" << JsonEscape(item.first) << "\": " << item.second;
        }
        out << "}";
    }
    out << "},\n";
    out << "  \"gameHour\": " << mImpl->gameHour << ",\n";
    out << "  \"weather\": \"" << WeatherTypeName(mImpl->weather) << "\",\n";
    out << "  \"quests\": {";
    bool firstQuest = true;
    for (const auto &quest : mImpl->questStages) {
        if (!firstQuest)
            out << ", ";
        firstQuest = false;
        out << "\"" << JsonEscape(quest.first) << "\": " << quest.second;
    }
    out << "},\n";
    out << "  \"journal\": [";
    for (size_t i = 0; i < mImpl->journalEntries.size(); ++i) {
        const JournalEntry &entry = mImpl->journalEntries[i];
        if (i != 0)
            out << ", ";
        out << "{\"quest\": \"" << JsonEscape(entry.questId) << "\", \"stage\": " << entry.stage
            << ", \"text\": \"" << JsonEscape(entry.text) << "\"}";
    }
    out << "],\n";
    {
        const RpgCharacter &rpg = mImpl->rpg;
        out << "  \"rpg\": {\"race\": \"" << JsonEscape(rpg.raceId) << "\", \"class\": \"" << JsonEscape(rpg.classId)
            << "\", \"female\": " << (rpg.female ? "true" : "false") << ", \"faction\": \""
            << JsonEscape(rpg.factionId) << "\", \"factionRank\": " << rpg.factionRank
            << ", \"reputation\": " << rpg.reputation << ", \"birthSign\": \""
            << JsonEscape(rpg.birthSignId) << "\", \"activeSpell\": \""
            << JsonEscape(mImpl->activeSpellId) << "\", \"attributes\": [";
        for (int i = 0; i < kRpgAttributeCount; ++i) {
            if (i != 0)
                out << ", ";
            out << rpg.attributes[static_cast<size_t>(i)];
        }
        out << "], \"skills\": [";
        for (int i = 0; i < kRpgSkillCount; ++i) {
            if (i != 0)
                out << ", ";
            out << rpg.skills[static_cast<size_t>(i)];
        }
        out << "], \"skillProgress\": [";
        for (int i = 0; i < kRpgSkillCount; ++i) {
            if (i != 0)
                out << ", ";
            out << rpg.skillProgress[static_cast<size_t>(i)];
        }
        out << "], \"skillTiers\": [";
        for (int i = 0; i < kRpgSkillCount; ++i) {
            if (i != 0)
                out << ", ";
            out << static_cast<int>(rpg.skillTiers[static_cast<size_t>(i)]);
        }
        out << "], \"attributeProgress\": [";
        for (int i = 0; i < kRpgAttributeCount; ++i) {
            if (i != 0)
                out << ", ";
            out << rpg.attributeProgress[static_cast<size_t>(i)];
        }
        out << "], \"levelProgress\": " << rpg.levelProgress << ", \"levelHealthBonus\": " << rpg.levelHealthBonus
            << ", \"activeEffects\": [";
        for (size_t i = 0; i < rpg.activeEffects.size(); ++i) {
            const RpgActiveEffect &fx = rpg.activeEffects[i];
            if (i != 0)
                out << ", ";
            out << "{\"effect\": " << fx.effectIndex << ", \"name\": \"" << JsonEscape(fx.effectName)
                << "\", \"sourceSpell\": \"" << JsonEscape(fx.sourceSpell) << "\", \"attribute\": " << fx.attribute
                << ", \"skill\": " << fx.skill
                << ", \"magnitude\": " << fx.magnitude << ", \"remaining\": " << fx.remaining
                << ", \"duration\": " << fx.duration << ", \"permanent\": " << (fx.permanent ? "true" : "false")
                << "}";
        }
        out << "]},\n";
    }
    auto writeStringArray = [&](const char *key, const std::set<std::string> &values, bool last) {
        out << "  \"" << key << "\": [";
        bool first = true;
        for (const std::string &value : values) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(value) << "\"";
        }
        out << "]" << (last ? "\n" : ",\n");
    };
    writeStringArray("defeatedNpcs", mImpl->defeatedNpcs, false);
    writeStringArray("collectedPickups", mImpl->collectedPickups, false);
    writeStringArray("openedContainers", mImpl->openedContainers, false);
    writeStringArray("disabledRefs", mImpl->disabledRefs, false);
    writeStringArray("unlockedRefs", mImpl->unlockedRefs, false);
    writeStringArray("lockedRefs", mImpl->lockedRefs, false);
    writeStringArray("triggeredTraps", mImpl->triggeredTraps, false);
    writeStringArray("openedDoors", mImpl->openedDoors, false);
    writeStringArray("pickpocketedLoot", mImpl->pickpocketedLoot, false);
    out << "  \"runtimeGlobals\": {";
    {
        bool firstGlobal = true;
        for (const auto &entry : mImpl->runtimeGlobals) {
            if (!firstGlobal)
                out << ", ";
            firstGlobal = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
    }
    out << "},\n";
    out << "  \"soulGemCharges\": {";
    {
        bool firstGem = true;
        for (const auto &entry : mImpl->soulGemCharges) {
            if (entry.second.empty())
                continue;
            if (!firstGem)
                out << ", ";
            firstGem = false;
            out << "\"" << JsonEscape(entry.first) << "\": [";
            for (size_t i = 0; i < entry.second.size(); ++i) {
                if (i != 0)
                    out << ", ";
                out << "{\"soul\": " << entry.second[i].soul << ", \"creature\": \""
                    << JsonEscape(entry.second[i].creatureId) << "\"}";
            }
            out << "]";
        }
    }
    out << "},\n";
    out << "  \"knownTopics\": [";
    for (size_t i = 0; i < mImpl->knownTopics.size(); ++i) {
        if (i != 0)
            out << ", ";
        out << "\"" << JsonEscape(mImpl->knownTopics[i]) << "\"";
    }
    out << "],\n";
    out << "  \"learnedSpells\": [";
    for (size_t i = 0; i < mImpl->learnedSpells.size(); ++i) {
        if (i != 0)
            out << ", ";
        out << "\"" << JsonEscape(mImpl->learnedSpells[i]) << "\"";
    }
    out << "],\n";
    out << "  \"merchantGold\": {";
    bool firstMerchantGold = true;
    for (const auto &entry : mImpl->merchantGold) {
        if (!firstMerchantGold)
            out << ", ";
        firstMerchantGold = false;
        out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
    }
    out << "},\n";
    out << "  \"toolUses\": {";
    bool firstToolUse = true;
    for (const auto &entry : mImpl->toolUses) {
        if (!firstToolUse)
            out << ", ";
        firstToolUse = false;
        out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
    }
    out << "},\n";
    out << "  \"merchantStocks\": {";
    bool firstMerchantStock = true;
    for (const auto &merchant : mImpl->merchantStocks) {
        if (!firstMerchantStock)
            out << ", ";
        firstMerchantStock = false;
        out << "\"" << JsonEscape(merchant.first) << "\": {";
        bool firstItem = true;
        for (const auto &item : merchant.second) {
            if (!firstItem)
                out << ", ";
            firstItem = false;
            out << "\"" << JsonEscape(item.first) << "\": " << item.second;
        }
        out << "}";
    }
    out << "},\n";
    out << "  \"npcs\": [";
    bool firstNpc = true;
    for (const NpcEntry &npc : mImpl->npcs) {
        Vec3 npcPos = NpcPosition(npc);
        if (!npc.alive && mImpl->world != nullptr && npc.instanceIndex < mImpl->world->cell.instances.size())
            npcPos = mImpl->world->cell.instances[npc.instanceIndex].position;
        if (!firstNpc)
            out << ", ";
        firstNpc = false;
        out << "{\"ref\": \"" << JsonEscape(npc.refEditorId) << "\", \"health\": " << npc.health
            << ", \"maxHealth\": " << npc.maxHealth << ", \"alive\": " << (npc.alive ? "true" : "false")
            << ", \"hostile\": " << (npc.hostile ? "true" : "false")
            << ", \"talked\": " << (npc.talkedToPlayer ? "true" : "false") << ", \"x\": " << npcPos.x
            << ", \"y\": " << npcPos.y << ", \"z\": " << npcPos.z << "}";
    }
    out << "],\n";
    out << "  \"dispositions\": {";
    bool firstDisposition = true;
    for (const auto &entry : mImpl->npcDispositions) {
        if (!firstDisposition)
            out << ", ";
        firstDisposition = false;
        out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
    }
    out << "},\n";
    out << "  \"brewedPotions\": [";
    bool firstPotion = true;
    for (const auto &entry : mImpl->customPotionEffects) {
        if (!firstPotion)
            out << ", ";
        firstPotion = false;
        const auto nameIt = mImpl->customItemNames.find(entry.first);
        out << "{\"id\": \"" << JsonEscape(entry.first) << "\", \"name\": \""
            << JsonEscape(nameIt != mImpl->customItemNames.end() ? nameIt->second : entry.first) << "\", \"effects\": ";
        WriteSpellEffectsJson(out, entry.second);
        out << "}";
    }
    out << "],\n";
    out << "  \"customSpells\": [";
    bool firstCustomSpell = true;
    for (const auto &entry : mImpl->customSpells) {
        if (!firstCustomSpell)
            out << ", ";
        firstCustomSpell = false;
        out << "{\"id\": \"" << JsonEscape(entry.first) << "\", \"name\": \""
            << JsonEscape(entry.second.fullName) << "\", \"cost\": " << entry.second.spell.cost << ", \"effects\": ";
        WriteSpellEffectsJson(out, entry.second.spell.effects);
        out << "}";
    }
    out << "],\n";
    out << "  \"enchantedItems\": [";
    bool firstEnchanted = true;
    for (const auto &entry : mImpl->enchantedItems) {
        if (!firstEnchanted)
            out << ", ";
        firstEnchanted = false;
        out << "{\"item\": \"" << JsonEscape(entry.first) << "\", \"effects\": ";
        WriteSpellEffectsJson(out, entry.second);
        out << "}";
    }
    out << "],\n";
    out << "  \"enchantedItemCharges\": {";
    {
        bool first = true;
        for (const auto &entry : mImpl->enchantedItemCharges) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
    }
    out << "},\n";
    out << "  \"enchantedItemMaxCharge\": {";
    {
        bool first = true;
        for (const auto &entry : mImpl->enchantedItemMaxCharge) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
    }
    out << "},\n";
    out << "  \"enchantedItemCastCosts\": {";
    {
        bool first = true;
        for (const auto &entry : mImpl->enchantedItemCastCosts) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
    }
    out << "},\n";
    auto writeNumberMap = [&](const char *key, const std::map<std::string, double> &values, bool last) {
        out << "  \"" << key << "\": {";
        bool first = true;
        for (const auto &entry : values) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
        out << "}" << (last ? "\n" : ",\n");
    };
    auto writeLocalMap = [&](const std::map<std::string, double> &values) {
        out << "{";
        bool first = true;
        for (const auto &entry : values) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
        out << "}";
    };
    out << "  \"gameDay\": " << mImpl->gameDay << ",\n";
    writeStringArray("usedPowers", mImpl->usedPowers, false);
    writeStringArray("expelledFactions", mImpl->expelledFactions, false);
    writeStringArray("stolenItems", mImpl->stolenItems, false);
    writeStringArray("activeScripts", mImpl->activeScripts, false);
    out << "  \"regionForcedWeather\": {";
    bool firstForced = true;
    for (const auto &entry : mImpl->regionForcedWeather) {
        if (!firstForced)
            out << ", ";
        firstForced = false;
        out << "\"" << JsonEscape(entry.first) << "\": \"" << WeatherTypeName(entry.second) << "\"";
    }
    out << "},\n  \"regionWeatherMods\": {";
    bool firstRegionMod = true;
    for (const auto &entry : mImpl->regionWeatherMods) {
        if (!firstRegionMod)
            out << ", ";
        firstRegionMod = false;
        out << "\"" << JsonEscape(entry.first) << "\": [";
        for (size_t i = 0; i < entry.second.size(); ++i) {
            if (i != 0)
                out << ", ";
            out << entry.second[i];
        }
        out << "]";
    }
    out << "},\n  \"npcRuntime\": [";
    bool firstRuntime = true;
    for (const auto &entry : mImpl->persistentNpcs) {
        const PersistentNpcState &st = entry.second;
        if (!firstRuntime)
            out << ", ";
        firstRuntime = false;
        out << "{\"ref\": \""
            << JsonEscape(st.refEditorId.empty() ? entry.first : st.refEditorId) << "\", \"base\": \""
            << JsonEscape(st.baseEditorId) << "\", \"health\": " << st.health
            << ", \"maxHealth\": " << st.maxHealth << ", \"magicka\": " << st.magicka
            << ", \"maxMagicka\": " << st.maxMagicka << ", \"fatigue\": " << st.fatigue
            << ", \"maxFatigue\": " << st.maxFatigue << ", \"attackDamage\": " << st.attackDamage
            << ", \"armorRating\": " << st.armorRating << ", \"alive\": " << (st.alive ? "true" : "false")
            << ", \"hostile\": " << (st.hostile ? "true" : "false")
            << ", \"talked\": " << (st.talkedToPlayer ? "true" : "false")
            << ", \"disabled\": " << (st.disabled ? "true" : "false")
            << ", \"movedAway\": " << (st.movedAway ? "true" : "false")
            << ", \"aiPackageDone\": " << (st.aiPackageDone ? "true" : "false")
            << ", \"aiPackage\": \"" << JsonEscape(st.aiPackage) << "\", \"followRef\": \""
            << JsonEscape(st.followRef) << "\", \"alarm\": " << st.alarm
            << ", \"forcedRun\": " << (st.forcedRun ? "true" : "false")
            << ", \"hasPosition\": " << (st.hasPosition ? "true" : "false") << ", \"x\": " << st.position.x
            << ", \"y\": " << st.position.y << ", \"z\": " << st.position.z
            << ", \"hasRotation\": " << (st.hasRotation ? "true" : "false") << ", \"qx\": " << st.rotation.x
            << ", \"qy\": " << st.rotation.y << ", \"qz\": " << st.rotation.z << ", \"qw\": " << st.rotation.w
            << ", \"hasPendingCell\": " << (st.hasPendingCell ? "true" : "false") << ", \"pendingCell\": \""
            << JsonEscape(st.pendingCell) << "\"}";
    }
    out << "],\n  \"objectScripts\": [";
    bool firstObjectScript = true;
    for (const auto &entry : mImpl->objectScripts) {
        const GameSession::Impl::ObjectScriptInstance &inst = entry.second;
        if (!firstObjectScript)
            out << ", ";
        firstObjectScript = false;
        out << "{\"key\": \"" << JsonEscape(entry.first) << "\", \"ref\": \"" << JsonEscape(inst.refEditorId)
            << "\", \"script\": \"" << JsonEscape(inst.scriptId) << "\", \"active\": "
            << (inst.active ? "true" : "false") << ", \"locals\": ";
        writeLocalMap(inst.locals);
        out << ", \"events\": ";
        writeLocalMap(inst.events);
        out << "}";
    }
    out << "],\n  \"scriptAngles\": {";
    bool firstAngle = true;
    for (const auto &entry : mImpl->scriptAngles) {
        if (!firstAngle)
            out << ", ";
        firstAngle = false;
        out << "\"" << JsonEscape(entry.first) << "\": [" << entry.second[0] << ", " << entry.second[1] << ", "
            << entry.second[2] << "]";
    }
    out << "},\n  \"scriptLocals\": {";
    bool firstScriptLocals = true;
    for (const auto &entry : mImpl->scriptLocals) {
        if (!firstScriptLocals)
            out << ", ";
        firstScriptLocals = false;
        out << "\"" << JsonEscape(entry.first) << "\": ";
        writeLocalMap(entry.second);
    }
    out << "},\n";
    writeNumberMap("refAuxLocals", mImpl->refAuxLocals, false);
    out << "  \"droppedPickups\": [";
    bool firstDropped = true;
    for (const GameSession::Impl::DroppedPickup &entry : mImpl->droppedPickups) {
        if (!firstDropped)
            out << ", ";
        firstDropped = false;
        out << "{\"item\": \"" << JsonEscape(entry.itemId) << "\", \"ref\": \"" << JsonEscape(entry.refEditorId)
            << "\", \"x\": " << entry.position.x << ", \"y\": " << entry.position.y << ", \"z\": "
            << entry.position.z << ", \"exterior\": " << (entry.exterior ? "true" : "false")
            << ", \"gridX\": " << entry.gridX << ", \"gridY\": " << entry.gridY << ", \"cell\": \""
            << JsonEscape(entry.cellEditorId) << "\"}";
    }
    auto writeIntMap = [&](const char *key, const std::map<std::string, int> &values, bool last) {
        out << "  \"" << key << "\": {";
        bool first = true;
        for (const auto &entry : values) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(entry.first) << "\": " << entry.second;
        }
        out << "}" << (last ? "\n" : ",\n");
    };
    out << "],\n";
    out << "  \"parity\": {\n";
    out << "    \"restEnabled\": " << (mImpl->restEnabled ? "true" : "false") << ",\n";
    out << "    \"isVampire\": " << (mImpl->isVampire ? "true" : "false")
        << ", \"vampireStage\": " << mImpl->vampireStage << ", \"vampirismDays\": " << mImpl->vampirismDays << ",\n";
    out << "    \"readBooks\": [";
    bool firstReadBook = true;
    for (const std::string &id : mImpl->readBooks) {
        if (!firstReadBook)
            out << ", ";
        firstReadBook = false;
        out << "\"" << JsonEscape(id) << "\"";
    }
    out << "],\n";
    out << "    \"disarmedTraps\": [";
    bool firstDisarmed = true;
    for (const std::string &id : mImpl->disarmedTraps) {
        if (!firstDisarmed)
            out << ", ";
        firstDisarmed = false;
        out << "\"" << JsonEscape(id) << "\"";
    }
    out << "],\n";
    out << "    \"visitedLocations\": [";
    bool firstVisited = true;
    for (const auto &entry : mImpl->visitedLocations) {
        if (!firstVisited)
            out << ", ";
        firstVisited = false;
        out << "{\"name\": \"" << JsonEscape(entry.second) << "\", \"gridX\": " << entry.first.first
            << ", \"gridY\": " << entry.first.second << "}";
    }
    out << "],\n";
    out << "    \"mark\": {\"valid\": " << (mImpl->markedLocation.valid ? "true" : "false") << ", \"cell\": \""
        << JsonEscape(mImpl->markedLocation.cellId) << "\", \"exterior\": "
        << (mImpl->markedLocation.exterior ? "true" : "false") << ", \"gridX\": " << mImpl->markedLocation.gridX
        << ", \"gridY\": " << mImpl->markedLocation.gridY << ", \"x\": " << mImpl->markedLocation.position.x
        << ", \"y\": " << mImpl->markedLocation.position.y << ", \"z\": " << mImpl->markedLocation.position.z
        << ", \"yaw\": " << mImpl->markedLocation.yaw << "},\n";
    auto writeMapSection = [&](const char *key, const std::map<std::string, std::map<std::string, int>> &values,
                               bool last) {
        out << "    \"" << key << "\": {";
        bool first = true;
        for (const auto &outer : values) {
            if (!first)
                out << ", ";
            first = false;
            out << "\"" << JsonEscape(outer.first) << "\": {";
            bool firstInner = true;
            for (const auto &inner : outer.second) {
                if (!firstInner)
                    out << ", ";
                firstInner = false;
                out << "\"" << JsonEscape(inner.first) << "\": " << inner.second;
            }
            out << "}";
        }
        out << "}" << (last ? "\n" : ",\n");
    };
    // Nested maps placed at 4-space indent; writeIntMap uses 2-space (still valid JSON).
    writeIntMap("itemConditions", mImpl->itemConditions, false);
    writeIntMap("merchantRestockDay", mImpl->merchantRestockDay, false);
    writeIntMap("merchantInitialGold", mImpl->merchantInitialGold, false);
    writeIntMap("containerOpenDay", mImpl->containerOpenDay, false);
    writeIntMap("enchantedItemTypes", mImpl->enchantedItemTypes, false);
    writeMapSection("merchantInitialStocks", mImpl->merchantInitialStocks, true);
    out << "  },\n";
    out << "  \"waterLevel\": " << (mImpl->world ? mImpl->world->waterLevel : 0.0f) << ",\n";
    out << "  \"hasWaterLevel\": " << ((mImpl->world && mImpl->world->hasWater) ? "true" : "false") << ",\n";
    out << "  \"questStates\": [";
    {
        bool firstQs = true;
        for (const auto &qEntry : mImpl->questStates) {
            if (!firstQs)
                out << ", ";
            firstQs = false;
            const Impl::QuestRuntimeState &qs = qEntry.second;
            out << "{\"id\": \"" << JsonEscape(qEntry.first) << "\", \"running\": "
                << (qs.running ? "true" : "false") << ", \"completed\": " << (qs.completed ? "true" : "false")
                << ", \"active\": " << (qs.active ? "true" : "false") << ", \"currentStage\": " << qs.currentStage
                << ", \"completedStages\": [";
            bool firstSt = true;
            for (int st : qs.completedStages) {
                if (!firstSt)
                    out << ", ";
                firstSt = false;
                out << st;
            }
            out << "], \"objectives\": [";
            bool firstObj = true;
            for (const auto &objEntry : qs.objectives) {
                if (!firstObj)
                    out << ", ";
                firstObj = false;
                out << "{\"id\": " << objEntry.first << ", \"displayed\": "
                    << (objEntry.second.displayed ? "true" : "false") << ", \"completed\": "
                    << (objEntry.second.completed ? "true" : "false") << ", \"failed\": "
                    << (objEntry.second.failed ? "true" : "false") << "}";
            }
            out << "], \"aliases\": {";
            bool firstAl = true;
            for (const auto &al : qs.aliases) {
                if (!firstAl)
                    out << ", ";
                firstAl = false;
                out << "\"" << JsonEscape(al.first) << "\": \"" << JsonEscape(al.second) << "\"";
            }
            out << "}}";
        }
    }
    out << "],\n";
    out << "  \"activeScenes\": [";
    {
        bool firstSc = true;
        for (const Impl::ActiveSceneState &sc : mImpl->activeScenes) {
            if (!firstSc)
                out << ", ";
            firstSc = false;
            out << "{\"editorId\": \"" << JsonEscape(sc.scene.editorId) << "\", \"formId\": " << sc.scene.formId
                << ", \"active\": " << (sc.active ? "true" : "false") << ", \"currentPhase\": " << sc.currentPhase
                << ", \"actionsCompleted\": " << sc.actionsCompleted << ", \"actionStates\": [";
            for (size_t ai = 0; ai < sc.actionStates.size(); ++ai) {
                if (ai != 0)
                    out << ", ";
                const Impl::ActiveSceneActionState &ast = sc.actionStates[ai];
                out << "{\"actionIndex\": " << ast.actionIndex << ", \"started\": "
                    << (ast.started ? "true" : "false") << ", \"completed\": "
                    << (ast.completed ? "true" : "false") << ", \"remainingSeconds\": " << ast.remainingSeconds
                    << ", \"packageElapsed\": " << ast.packageElapsed << ", \"waitForPackageDone\": "
                    << (ast.waitForPackageDone ? "true" : "false") << ", \"resolvedActorRef\": \""
                    << JsonEscape(ast.resolvedActorRef) << "\"}";
            }
            out << "], \"log\": [";
            for (size_t li = 0; li < sc.log.size(); ++li) {
                if (li != 0)
                    out << ", ";
                out << "\"" << JsonEscape(sc.log[li]) << "\"";
            }
            out << "]}";
        }
    }
    out << "],\n";
    out << "  \"sceneLog\": [";
    for (size_t i = 0; i < mImpl->sceneHistoryLog.size(); ++i) {
        if (i != 0)
            out << ", ";
        out << "\"" << JsonEscape(mImpl->sceneHistoryLog[i]) << "\"";
    }
    out << "],\n";
    out << "  \"obScripts\": [";
    {
        bool firstOb = true;
        for (const auto &entry : mImpl->obScriptInstances) {
            if (!firstOb)
                out << ", ";
            firstOb = false;
            const ObScriptInstance &ob = entry.second;
            out << "{\"key\": \"" << JsonEscape(entry.first) << "\", \"scriptId\": \"" << JsonEscape(ob.scriptId)
                << "\", \"ownerRef\": \"" << JsonEscape(ob.ownerRef) << "\", \"varsByIndex\": {";
            bool firstVar = true;
            for (const auto &v : ob.varsByIndex) {
                if (!firstVar)
                    out << ", ";
                firstVar = false;
                out << "\"" << v.first << "\": " << v.second;
            }
            out << "}, \"varNameToIndex\": {";
            bool firstMap = true;
            for (const auto &m : ob.varNameToIndex) {
                if (!firstMap)
                    out << ", ";
                firstMap = false;
                out << "\"" << JsonEscape(m.first) << "\": " << m.second;
            }
            out << "}, \"refHandles\": {";
            bool firstRh = true;
            for (const auto &rh : ob.refHandlesByIndex) {
                if (!firstRh)
                    out << ", ";
                firstRh = false;
                out << "\"" << rh.first << "\": \"" << JsonEscape(rh.second) << "\"";
            }
            out << "}}";
        }
    }
    out << "],\n";
    out << "  \"pexVm\": {";
    if (mImpl->persistentPexVm) {
        const PexVm::StateSnapshot snap = mImpl->persistentPexVm->SnapshotState();
        out << "\"primaryInstanceKey\": \"" << JsonEscape(snap.primaryInstanceKey) << "\", \"instances\": [";
        for (size_t ii = 0; ii < snap.instances.size(); ++ii) {
            if (ii != 0)
                out << ", ";
            const PexVm::InstanceStateSnapshot &inst = snap.instances[ii];
            out << "{\"key\": \"" << JsonEscape(inst.key) << "\", \"className\": \"" << JsonEscape(inst.className)
                << "\", \"activeState\": \"" << JsonEscape(inst.activeState) << "\", \"lockedGuards\": [";
            for (size_t gi = 0; gi < inst.lockedGuards.size(); ++gi) {
                if (gi != 0)
                    out << ", ";
                out << "\"" << JsonEscape(inst.lockedGuards[gi]) << "\"";
            }
            out << "], \"varTypes\": {";
            bool firstVt = true;
            for (const auto &vt : inst.varTypes) {
                if (!firstVt)
                    out << ", ";
                firstVt = false;
                out << "\"" << JsonEscape(vt.first) << "\": \"" << JsonEscape(vt.second) << "\"";
            }
            out << "}, \"variables\": {";
            bool firstPv = true;
            for (const auto &pv : inst.variables) {
                if (!firstPv)
                    out << ", ";
                firstPv = false;
                out << "\"" << JsonEscape(pv.first) << "\": {\"type\": ";
                switch (pv.second.type) {
                case PexValue::Type::Int:
                    out << "\"int\", \"intValue\": " << pv.second.intValue;
                    break;
                case PexValue::Type::Float:
                    out << "\"float\", \"floatValue\": " << pv.second.floatValue;
                    break;
                case PexValue::Type::Bool:
                    out << "\"bool\", \"boolValue\": " << (pv.second.boolValue ? "true" : "false");
                    break;
                case PexValue::Type::String:
                    out << "\"string\", \"stringValue\": \"" << JsonEscape(pv.second.stringValue) << "\"";
                    break;
                case PexValue::Type::Ident:
                    out << "\"ident\", \"stringValue\": \"" << JsonEscape(pv.second.stringValue) << "\"";
                    break;
                case PexValue::Type::Object:
                    out << "\"object\", \"stringValue\": \"" << JsonEscape(pv.second.stringValue) << "\"";
                    break;
                default:
                    out << "\"none\"";
                    break;
                }
                out << "}";
            }
            out << "}}";
        }
        out << "], \"timers\": [";
        for (size_t ti = 0; ti < snap.timers.size(); ++ti) {
            if (ti != 0)
                out << ", ";
            const PexVm::TimerSnapshot &tm = snap.timers[ti];
            out << "{\"instanceKey\": \"" << JsonEscape(tm.instanceKey) << "\", \"eventName\": \""
                << JsonEscape(tm.eventName) << "\", \"interval\": " << tm.interval
                << ", \"remaining\": " << tm.remaining << ", \"repeating\": "
                << (tm.repeating ? "true" : "false") << "}";
        }
        out << "]";
    }
    out << "},\n";
    out << "  \"dynamicTransforms\": [";
    if (mImpl->world != nullptr) {
        bool firstDyn = true;
        const EsmCell *activeCell = mImpl->ActiveEsmCell();
        for (const GameInstance &inst : mImpl->world->cell.instances) {
            if (inst.refEditorId.empty() || mImpl->npcByRef.count(inst.refEditorId) != 0)
                continue;
            bool changed = !mImpl->scriptAngles.empty() && mImpl->scriptAngles.count(inst.refEditorId) != 0;
            if (!changed && activeCell != nullptr) {
                const std::string lower = LowerAscii(inst.refEditorId);
                for (const EsmRef &er : activeCell->refs) {
                    if (LowerAscii(er.editorId) == lower) {
                        const Vec3 spawnPos = GameToEnginePoint(er.position);
                        if (Length(Sub(inst.position, spawnPos)) > 1.0e-3f)
                            changed = true;
                        break;
                    }
                }
            }
            if (!changed && inst.body.IsValid() && inst.dynamic)
                changed = true;
            if (!changed)
                continue;
            if (!firstDyn)
                out << ", ";
            firstDyn = false;
            out << "{\"ref\": \"" << JsonEscape(inst.refEditorId) << "\", \"x\": " << inst.position.x
                << ", \"y\": " << inst.position.y << ", \"z\": " << inst.position.z << ", \"qx\": "
                << inst.rotation.x << ", \"qy\": " << inst.rotation.y << ", \"qz\": " << inst.rotation.z
                << ", \"qw\": " << inst.rotation.w << "}";
        }
    }
    out << "],\n";
    out << "  \"spaceship\": {"
        << "\"active\": " << ((mImpl->world && mImpl->world->spaceshipActive) ? "true" : "false")
        << ", \"formId\": " << mImpl->loadOptions.spaceshipTestFormId
        << ", \"view\": " << mImpl->loadOptions.spaceshipView
        << ", \"dockStation\": " << mImpl->loadOptions.spaceshipDockStationFormId
        << ", \"combatTest\": " << (mImpl->loadOptions.spaceshipCombatTest ? "true" : "false")
        << ", \"hull\": " << (mImpl->world ? mImpl->world->shipRuntime.hull : 0.0f)
        << ", \"shield\": " << (mImpl->world ? mImpl->world->shipRuntime.shield : 0.0f)
        << "}\n";
    out << "}\n";
    return WriteFileAtomic(path, out.str(), error);
}

bool GameSession::Load(const std::string &path, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open save file '" + path + "'");
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    JsonValue root;
    JsonParser parser{text};
    if (!parser.Parse(root))
        return Fail(error, "save JSON parse error: " + parser.error);
    if (root.type != JsonValue::Type::Object)
        return Fail(error, "save root must be a JSON object");

    int schemaVersion = 1; // legacy saves omit saveSchemaVersion
    if (const JsonValue *schemaValue = root.Find("saveSchemaVersion")) {
        if (!JsonInt(schemaValue, schemaVersion))
            return Fail(error, "save has invalid 'saveSchemaVersion'");
    }
    if (schemaVersion <= 0 || schemaVersion > kCurrentSaveSchemaVersion) {
        return Fail(error, "unsupported save schema version " + std::to_string(schemaVersion) +
                               " (max supported: " + std::to_string(kCurrentSaveSchemaVersion) + ")");
    }
    if (schemaVersion < kCurrentSaveSchemaVersion)
        MigrateSaveJson(schemaVersion, root);

    const JsonValue *cellValue = root.Find("cell");
    if (cellValue == nullptr || cellValue->type != JsonValue::Type::String || cellValue->string.empty())
        return Fail(error, "save is missing valid 'cell'");
    const std::string savedCell = cellValue->string;
    bool savedHasGrid = false;
    int32_t savedGridX = 0;
    int32_t savedGridY = 0;
    if (const JsonValue *hasGridValue = root.Find("hasGrid")) {
        if (hasGridValue->type != JsonValue::Type::Bool)
            return Fail(error, "save has invalid 'hasGrid'");
        savedHasGrid = hasGridValue->boolean;
    }
    if (const JsonValue *gridXValue = root.Find("gridX")) {
        int gx = 0;
        if (!JsonInt(gridXValue, gx))
            return Fail(error, "save has invalid 'gridX'");
        savedGridX = static_cast<int32_t>(gx);
    }
    if (const JsonValue *gridYValue = root.Find("gridY")) {
        int gy = 0;
        if (!JsonInt(gridYValue, gy))
            return Fail(error, "save has invalid 'gridY'");
        savedGridY = static_cast<int32_t>(gy);
    }
    if (savedHasGrid) {
        if (root.Find("gridX") == nullptr || root.Find("gridY") == nullptr)
            return Fail(error, "save has hasGrid=true but is missing gridX/gridY");
        if (mImpl->world->esm.FindExteriorCell(savedGridX, savedGridY) == nullptr &&
            mImpl->world->esm.FindLandRef(savedGridX, savedGridY) == nullptr)
            return Fail(error, "save references unknown exterior cell grid");
    } else if (mImpl->world->esm.FindCell(savedCell) == nullptr) {
        return Fail(error, "save references unknown cell '" + savedCell + "'");
    }

    const JsonValue *playerValue = root.Find("player");
    if (playerValue == nullptr || playerValue->type != JsonValue::Type::Object)
        return Fail(error, "save is missing valid 'player'");
    Vec3 savedPos;
    float savedYaw = 0.0f;
    float savedPitch = 0.0f;
    if (!JsonFloat(playerValue->Find("x"), savedPos.x) || !JsonFloat(playerValue->Find("y"), savedPos.y) ||
        !JsonFloat(playerValue->Find("z"), savedPos.z) || !JsonFloat(playerValue->Find("yaw"), savedYaw) ||
        !JsonFloat(playerValue->Find("pitch"), savedPitch))
        return Fail(error, "save has invalid 'player' transform");

    const JsonValue *statsValue = root.Find("stats");
    if (statsValue == nullptr || statsValue->type != JsonValue::Type::Object)
        return Fail(error, "save is missing valid 'stats'");
    PlayerStats savedStats;
    if (!JsonFloat(statsValue->Find("health"), savedStats.health) ||
        !JsonFloat(statsValue->Find("maxHealth"), savedStats.maxHealth) ||
        !JsonFloat(statsValue->Find("magicka"), savedStats.magicka) ||
        !JsonFloat(statsValue->Find("maxMagicka"), savedStats.maxMagicka) ||
        !JsonFloat(statsValue->Find("stamina"), savedStats.stamina) ||
        !JsonFloat(statsValue->Find("maxStamina"), savedStats.maxStamina) ||
        !JsonInt(statsValue->Find("level"), savedStats.level) ||
        !JsonInt(statsValue->Find("xp"), savedStats.xp))
        return Fail(error, "save has invalid 'stats' values");
    const JsonValue *deadValue = statsValue->Find("dead");
    if (deadValue == nullptr || deadValue->type != JsonValue::Type::Bool)
        return Fail(error, "save is missing valid 'stats.dead'");
    savedStats.dead = deadValue->boolean;
    if (savedStats.maxHealth <= 0.0f || savedStats.maxMagicka < 0.0f || savedStats.maxStamina < 0.0f ||
        savedStats.level < 1 || savedStats.xp < 0)
        return Fail(error, "save has out-of-range 'stats' values");

    std::map<std::string, std::map<std::string, int>> savedInventory;
    const JsonValue *inventoryValue = root.Find("inventory");
    if (inventoryValue == nullptr || inventoryValue->type != JsonValue::Type::Object)
        return Fail(error, "save is missing valid 'inventory'");
    for (const auto &category : inventoryValue->object) {
        if (category.second.type != JsonValue::Type::Object)
            return Fail(error, "save inventory category '" + category.first + "' is not an object");
        for (const auto &item : category.second.object) {
            int count = 0;
            if (!JsonInt(&item.second, count) || count <= 0)
                return Fail(error, "save inventory item '" + item.first + "' has invalid count");
            savedInventory[category.first][item.first] = count;
        }
    }

    std::map<std::string, std::string> savedEquipment;
    if (const JsonValue *equipmentValue = root.Find("equipment")) {
        if (equipmentValue->type != JsonValue::Type::Object)
            return Fail(error, "save 'equipment' is not an object");
        for (const auto &slot : equipmentValue->object) {
            if (slot.second.type != JsonValue::Type::String)
                return Fail(error, "save equipment slot '" + slot.first + "' is not a string");
            if (!slot.second.string.empty())
                savedEquipment[slot.first] = slot.second.string;
        }
    }

    int savedGold = 0;
    if (const JsonValue *goldValue = root.Find("gold")) {
        if (!JsonInt(goldValue, savedGold) || savedGold < 0)
            return Fail(error, "save has invalid 'gold'");
    }
    int savedBounty = 0;
    if (const JsonValue *bountyValue = root.Find("bounty")) {
        if (!JsonInt(bountyValue, savedBounty) || savedBounty < 0)
            return Fail(error, "save has invalid 'bounty'");
    }
    std::map<std::string, std::map<std::string, int>> savedContainerContents;
    if (const JsonValue *containerValue = root.Find("containerContents")) {
        if (containerValue->type != JsonValue::Type::Object)
            return Fail(error, "save 'containerContents' is not an object");
        for (const auto &container : containerValue->object) {
            if (container.second.type != JsonValue::Type::Object)
                return Fail(error, "save container '" + container.first + "' is not an object");
            for (const auto &item : container.second.object) {
                int count = 0;
                if (!JsonInt(&item.second, count) || count <= 0)
                    return Fail(error, "save container item '" + item.first + "' has invalid count");
                savedContainerContents[container.first][item.first] = count;
            }
        }
    }

    float savedGameHour = mImpl->gameHour;
    if (const JsonValue *hourValue = root.Find("gameHour")) {
        if (!JsonFloat(hourValue, savedGameHour) || !std::isfinite(savedGameHour) || savedGameHour < 0.0f ||
            savedGameHour >= 24.0f)
            return Fail(error, "save has invalid 'gameHour'");
    }
    bool savedHasWeather = false;
    WeatherType savedWeather = WeatherType::Clear;
    if (const JsonValue *weatherValue = root.Find("weather")) {
        if (weatherValue->type != JsonValue::Type::String ||
            !ParseWeatherName(weatherValue->string, savedWeather))
            return Fail(error, "save has invalid 'weather'");
        savedHasWeather = true;
    }

    std::map<std::string, int> savedQuests;
    const JsonValue *questsValue = root.Find("quests");
    if (questsValue == nullptr || questsValue->type != JsonValue::Type::Object)
        return Fail(error, "save is missing valid 'quests'");
    for (const auto &quest : questsValue->object) {
        int stage = 0;
        if (!JsonInt(&quest.second, stage) || stage < 0)
            return Fail(error, "save quest '" + quest.first + "' has invalid stage");
        savedQuests[quest.first] = stage;
    }
    std::vector<JournalEntry> savedJournal;
    if (const JsonValue *journalValue = root.Find("journal")) {
        if (journalValue->type != JsonValue::Type::Array)
            return Fail(error, "save 'journal' is not an array");
        for (const JsonValue &item : journalValue->array) {
            if (item.type != JsonValue::Type::Object)
                return Fail(error, "save journal entry is not an object");
            const JsonValue *quest = item.Find("quest");
            const JsonValue *stage = item.Find("stage");
            const JsonValue *textValue = item.Find("text");
            int stageNumber = 0;
            if (quest == nullptr || quest->type != JsonValue::Type::String || quest->string.empty() ||
                !JsonInt(stage, stageNumber) || stageNumber < 0 ||
                (textValue != nullptr && textValue->type != JsonValue::Type::String))
                return Fail(error, "save has invalid journal entry");
            JournalEntry entry;
            entry.questId = quest->string;
            entry.stage = stageNumber;
            if (textValue != nullptr)
                entry.text = textValue->string;
            savedJournal.push_back(std::move(entry));
        }
    }

    bool savedHasRpg = false;
    RpgCharacter savedRpg;
    std::string savedActiveSpell;
    if (const JsonValue *rpgValue = root.Find("rpg")) {
        if (rpgValue->type != JsonValue::Type::Object)
            return Fail(error, "save 'rpg' is not an object");
        savedHasRpg = true;
        const JsonValue *raceValue = rpgValue->Find("race");
        const JsonValue *classValue = rpgValue->Find("class");
        const JsonValue *femaleValue = rpgValue->Find("female");
        if (raceValue == nullptr || raceValue->type != JsonValue::Type::String || raceValue->string.empty() ||
            classValue == nullptr || classValue->type != JsonValue::Type::String || classValue->string.empty() ||
            femaleValue == nullptr || femaleValue->type != JsonValue::Type::Bool)
            return Fail(error, "save 'rpg' has invalid identity fields");
        savedRpg.raceId = raceValue->string;
        savedRpg.classId = classValue->string;
        savedRpg.female = femaleValue->boolean;
        if (const JsonValue *factionValue = rpgValue->Find("faction")) {
            if (factionValue->type != JsonValue::Type::String)
                return Fail(error, "save 'rpg.faction' is not a string");
            savedRpg.factionId = factionValue->string;
        }
        if (const JsonValue *rankValue = rpgValue->Find("factionRank")) {
            int rank = 0;
            if (!JsonInt(rankValue, rank) || rank < 0)
                return Fail(error, "save 'rpg.factionRank' is invalid");
            savedRpg.factionRank = rank;
        }
        if (const JsonValue *reputationValue = rpgValue->Find("reputation")) {
            int reputation = 0;
            if (!JsonInt(reputationValue, reputation) || reputation < 0)
                return Fail(error, "save 'rpg.reputation' is invalid");
            savedRpg.reputation = reputation;
        }
        if (const JsonValue *signValue = rpgValue->Find("birthSign")) {
            if (signValue->type != JsonValue::Type::String)
                return Fail(error, "save 'rpg.birthSign' is not a string");
            savedRpg.birthSignId = signValue->string;
        }
        if (const JsonValue *spellValue = rpgValue->Find("activeSpell")) {
            if (spellValue->type != JsonValue::Type::String)
                return Fail(error, "save 'rpg.activeSpell' is not a string");
            savedActiveSpell = spellValue->string;
        }
        auto parseFloatArray = [&](const char *key, float *out, size_t count) -> bool {
            const JsonValue *value = rpgValue->Find(key);
            if (value == nullptr || value->type != JsonValue::Type::Array || value->array.size() != count)
                return false;
            for (size_t i = 0; i < count; ++i) {
                if (!JsonFloat(&value->array[i], out[i]))
                    return false;
            }
            return true;
        };
        auto parseIntArray = [&](const char *key, int32_t *out, size_t count, int32_t minimum, int32_t maximum) -> bool {
            const JsonValue *value = rpgValue->Find(key);
            if (value == nullptr || value->type != JsonValue::Type::Array || value->array.size() != count)
                return false;
            for (size_t i = 0; i < count; ++i) {
                int number = 0;
                if (!JsonInt(&value->array[i], number) || number < minimum || number > maximum)
                    return false;
                out[i] = static_cast<int32_t>(number);
            }
            return true;
        };
        if (!parseFloatArray("attributes", savedRpg.attributes.data(), kRpgAttributeCount) ||
            !parseFloatArray("skills", savedRpg.skills.data(), kRpgSkillCount) ||
            !parseFloatArray("skillProgress", savedRpg.skillProgress.data(), kRpgSkillCount))
            return Fail(error, "save 'rpg' has invalid attribute/skill arrays");
        std::array<int32_t, kRpgSkillCount> tiers{};
        if (!parseIntArray("skillTiers", tiers.data(), kRpgSkillCount, 0, 2) ||
            !parseIntArray("attributeProgress", savedRpg.attributeProgress.data(), kRpgAttributeCount, 0, 1000000))
            return Fail(error, "save 'rpg' has invalid progression arrays");
        for (size_t i = 0; i < tiers.size(); ++i)
            savedRpg.skillTiers[i] = static_cast<uint8_t>(tiers[i]);
        for (float value : savedRpg.skills) {
            if (value < 0.0f || value > 100.0f)
                return Fail(error, "save 'rpg.skills' is out of range");
        }
        for (float value : savedRpg.skillProgress) {
            if (value < 0.0f || value > 1.0f)
                return Fail(error, "save 'rpg.skillProgress' is out of range");
        }
        int levelProgress = 0;
        const JsonValue *levelProgressValue = rpgValue->Find("levelProgress");
        if (!JsonInt(levelProgressValue, levelProgress) || levelProgress < 0)
            return Fail(error, "save 'rpg.levelProgress' is invalid");
        savedRpg.levelProgress = levelProgress;
        float healthBonus = 0.0f;
        if (!JsonFloat(rpgValue->Find("levelHealthBonus"), healthBonus) || healthBonus < 0.0f)
            return Fail(error, "save 'rpg.levelHealthBonus' is invalid");
        savedRpg.levelHealthBonus = healthBonus;
        if (const JsonValue *effectsValue = rpgValue->Find("activeEffects")) {
            if (effectsValue->type != JsonValue::Type::Array)
                return Fail(error, "save 'rpg.activeEffects' is not an array");
            for (const JsonValue &entry : effectsValue->array) {
                if (entry.type != JsonValue::Type::Object)
                    return Fail(error, "save 'rpg.activeEffects' entries must be objects");
                int effectIndex = -1, attribute = -1, skill = -1;
                RpgActiveEffect fx;
                if (!JsonInt(entry.Find("effect"), effectIndex) || effectIndex < 0 ||
                    !JsonInt(entry.Find("attribute"), attribute) || attribute < -1 ||
                    attribute >= kRpgAttributeCount || !JsonInt(entry.Find("skill"), skill) || skill < -1 ||
                    skill >= kRpgSkillCount || !JsonFloat(entry.Find("magnitude"), fx.magnitude) ||
                    !JsonFloat(entry.Find("remaining"), fx.remaining) || fx.remaining < 0.0f ||
                    !JsonFloat(entry.Find("duration"), fx.duration) || fx.duration < 0.0f)
                    return Fail(error, "save 'rpg.activeEffects' entry is invalid");
                fx.effectIndex = effectIndex;
                fx.attribute = attribute;
                fx.skill = skill;
                if (const JsonValue *nameValue = entry.Find("name")) {
                    if (nameValue->type != JsonValue::Type::String)
                        return Fail(error, "save 'rpg.activeEffects.name' is not a string");
                    fx.effectName = nameValue->string;
                }
                if (const JsonValue *sourceValue = entry.Find("sourceSpell")) {
                    if (sourceValue->type != JsonValue::Type::String)
                        return Fail(error, "save 'rpg.activeEffects.sourceSpell' is not a string");
                    fx.sourceSpell = LowerAscii(sourceValue->string);
                }
                if (const JsonValue *permanentValue = entry.Find("permanent")) {
                    if (permanentValue->type != JsonValue::Type::Bool)
                        return Fail(error, "save 'rpg.activeEffects.permanent' is not a bool");
                    fx.permanent = permanentValue->boolean;
                }
                if (fx.effectName.empty())
                    fx.effectName = RpgSystem::EffectName(fx.effectIndex);
                savedRpg.activeEffects.push_back(std::move(fx));
            }
        }
    }

    auto parseStringSet = [&](const char *key, std::set<std::string> &out) -> bool {
        const JsonValue *value = root.Find(key);
        if (value == nullptr)
            return true;
        if (value->type != JsonValue::Type::Array)
            return false;
        for (const JsonValue &entry : value->array) {
            if (entry.type != JsonValue::Type::String)
                return false;
            out.insert(entry.string);
        }
        return true;
    };
    std::set<std::string> savedDefeated;
    std::set<std::string> savedCollected;
    std::set<std::string> savedOpened;
    std::set<std::string> savedDisabled;
    std::set<std::string> savedUnlocked;
    std::set<std::string> savedLocked;
    std::set<std::string> savedTriggeredTraps;
    std::set<std::string> savedOpenedDoors;
    std::set<std::string> savedPickpocketedLoot;
    if (!parseStringSet("defeatedNpcs", savedDefeated) || !parseStringSet("collectedPickups", savedCollected) ||
        !parseStringSet("openedContainers", savedOpened) || !parseStringSet("disabledRefs", savedDisabled) ||
        !parseStringSet("unlockedRefs", savedUnlocked) || !parseStringSet("lockedRefs", savedLocked) ||
        !parseStringSet("triggeredTraps", savedTriggeredTraps) ||
        !parseStringSet("openedDoors", savedOpenedDoors) ||
        !parseStringSet("pickpocketedLoot", savedPickpocketedLoot))
        return Fail(error, "save has invalid string array fields");
    std::map<std::string, std::vector<FilledSoulGem>> savedSoulGemCharges;
    if (const JsonValue *gemsValue = root.Find("soulGemCharges")) {
        if (gemsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'soulGemCharges'");
        for (const auto &gem : gemsValue->object) {
            if (gem.second.type != JsonValue::Type::Array)
                return Fail(error, "save soulGemCharges entry '" + gem.first + "' is not an array");
            std::vector<FilledSoulGem> charges;
            for (const JsonValue &chargeValue : gem.second.array) {
                FilledSoulGem charge;
                if (chargeValue.type == JsonValue::Type::Object) {
                    const JsonValue *soulValue = chargeValue.Find("soul");
                    if (soulValue == nullptr || !JsonInt(soulValue, charge.soul) || charge.soul <= 0)
                        return Fail(error, "save soulGemCharges entry '" + gem.first +
                                               "' has invalid soul value");
                    if (const JsonValue *creatureValue = chargeValue.Find("creature")) {
                        if (creatureValue->type != JsonValue::Type::String)
                            return Fail(error, "save soulGemCharges creature must be a string");
                        charge.creatureId = LowerAscii(creatureValue->string);
                    }
                } else if (!JsonInt(&chargeValue, charge.soul) || charge.soul <= 0) {
                    return Fail(error, "save soulGemCharges entry '" + gem.first + "' has invalid soul value");
                }
                charges.push_back(std::move(charge));
            }
            if (!charges.empty())
                savedSoulGemCharges[LowerAscii(gem.first)] = std::move(charges);
        }
    }
    std::map<std::string, double> savedRuntimeGlobals;
    if (const JsonValue *globalsValue = root.Find("runtimeGlobals")) {
        if (globalsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'runtimeGlobals'");
        for (const auto &entry : globalsValue->object) {
            float value = 0.0f;
            if (!JsonFloat(&entry.second, value) || !std::isfinite(value))
                return Fail(error, "save runtimeGlobals '" + entry.first + "' is invalid");
            savedRuntimeGlobals[LowerAscii(entry.first)] = static_cast<double>(value);
        }
    }
    std::vector<std::string> savedKnownTopics;
    if (const JsonValue *topicsValue = root.Find("knownTopics")) {
        if (topicsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'knownTopics'");
        for (const JsonValue &entry : topicsValue->array) {
            if (entry.type != JsonValue::Type::String)
                return Fail(error, "save 'knownTopics' entries must be strings");
            savedKnownTopics.push_back(entry.string);
        }
    }
    std::vector<std::string> savedLearnedSpells;
    if (const JsonValue *spellsValue = root.Find("learnedSpells")) {
        if (spellsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'learnedSpells'");
        for (const JsonValue &entry : spellsValue->array) {
            if (entry.type != JsonValue::Type::String)
                return Fail(error, "save 'learnedSpells' entries must be strings");
            savedLearnedSpells.push_back(entry.string);
        }
    }
    std::map<std::string, int> savedToolUses;
    if (const JsonValue *usesValue = root.Find("toolUses")) {
        if (usesValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'toolUses'");
        for (const auto &entry : usesValue->object) {
            int uses = 0;
            if (!JsonInt(&entry.second, uses) || uses < 0)
                return Fail(error, "save 'toolUses' values must be non-negative integers");
            savedToolUses[entry.first] = uses;
        }
    }
    std::map<std::string, int> savedMerchantGold;
    if (const JsonValue *goldValue = root.Find("merchantGold")) {
        if (goldValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'merchantGold'");
        for (const auto &entry : goldValue->object) {
            int gold = 0;
            if (!JsonInt(&entry.second, gold) || gold < 0)
                return Fail(error, "save 'merchantGold' values must be non-negative integers");
            savedMerchantGold[entry.first] = gold;
        }
    }
    std::map<std::string, std::map<std::string, int>> savedMerchantStocks;
    if (const JsonValue *stocksValue = root.Find("merchantStocks")) {
        if (stocksValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'merchantStocks'");
        for (const auto &merchant : stocksValue->object) {
            if (merchant.second.type != JsonValue::Type::Object)
                return Fail(error, "save 'merchantStocks' entries must be objects");
            std::map<std::string, int> stock;
            for (const auto &item : merchant.second.object) {
                int count = 0;
                if (!JsonInt(&item.second, count) || count < 0)
                    return Fail(error, "save 'merchantStocks' counts must be non-negative integers");
                stock[item.first] = count;
            }
            savedMerchantStocks[merchant.first] = std::move(stock);
        }
    }
    struct SavedNpcState {
        std::string ref;
        float health = 100.0f;
        float maxHealth = 100.0f;
        bool alive = true;
        bool hostile = false;
        bool talked = false;
        Vec3 position{};
    };
    std::vector<SavedNpcState> savedNpcStates;
    if (const JsonValue *npcsValue = root.Find("npcs")) {
        if (npcsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'npcs'");
        for (const JsonValue &entry : npcsValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'npcs' entries must be objects");
            SavedNpcState state;
            const JsonValue *refValue = entry.Find("ref");
            const JsonValue *aliveValue = entry.Find("alive");
            const JsonValue *hostileValue = entry.Find("hostile");
            const JsonValue *talkedValue = entry.Find("talked");
            const JsonValue *xValue = entry.Find("x");
            const JsonValue *yValue = entry.Find("y");
            const JsonValue *zValue = entry.Find("z");
            if (refValue == nullptr || refValue->type != JsonValue::Type::String || refValue->string.empty() ||
                !JsonFloat(entry.Find("health"), state.health) || state.health < 0.0f ||
                !JsonFloat(entry.Find("maxHealth"), state.maxHealth) || state.maxHealth <= 0.0f ||
                aliveValue == nullptr || aliveValue->type != JsonValue::Type::Bool ||
                hostileValue == nullptr || hostileValue->type != JsonValue::Type::Bool ||
                (talkedValue != nullptr && talkedValue->type != JsonValue::Type::Bool) ||
                !JsonFloat(xValue, state.position.x) || !JsonFloat(yValue, state.position.y) ||
                !JsonFloat(zValue, state.position.z))
                return Fail(error, "save has invalid NPC state entry");
            state.ref = refValue->string;
            state.alive = aliveValue->boolean;
            state.hostile = hostileValue->boolean;
            state.talked = talkedValue != nullptr && talkedValue->boolean;
            savedNpcStates.push_back(std::move(state));
        }
    }
    std::map<std::string, int> savedDispositions;
    if (const JsonValue *dispositionsValue = root.Find("dispositions")) {
        if (dispositionsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'dispositions'");
        for (const auto &entry : dispositionsValue->object) {
            int value = 0;
            if (!JsonInt(&entry.second, value) || value < 0 || value > 100)
                return Fail(error, "save 'dispositions' values must be integers 0..100");
            savedDispositions[entry.first] = value;
        }
    }
    struct SavedBrewedPotion {
        std::string id;
        std::string name;
        std::vector<EsmSpellEffect> effects;
    };
    std::vector<SavedBrewedPotion> savedBrewedPotions;
    if (const JsonValue *potionsValue = root.Find("brewedPotions")) {
        if (potionsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'brewedPotions'");
        for (const JsonValue &entry : potionsValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'brewedPotions' entries must be objects");
            const JsonValue *idValue = entry.Find("id");
            if (idValue == nullptr || idValue->type != JsonValue::Type::String || idValue->string.empty())
                return Fail(error, "save 'brewedPotions' entry is missing id");
            SavedBrewedPotion potion;
            potion.id = idValue->string;
            if (const JsonValue *nameValue = entry.Find("name")) {
                if (nameValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'brewedPotions.name' must be a string");
                potion.name = nameValue->string;
            }
            if (potion.name.empty())
                potion.name = potion.id;
            if (!ParseSpellEffectsJson(entry.Find("effects"), potion.effects) || potion.effects.empty())
                return Fail(error, "save 'brewedPotions.effects' is invalid");
            savedBrewedPotions.push_back(std::move(potion));
        }
    }
    struct SavedCustomSpell {
        std::string id;
        std::string name;
        int cost = 0;
        std::vector<EsmSpellEffect> effects;
    };
    std::vector<SavedCustomSpell> savedCustomSpells;
    if (const JsonValue *spellsValue = root.Find("customSpells")) {
        if (spellsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'customSpells'");
        for (const JsonValue &entry : spellsValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'customSpells' entries must be objects");
            const JsonValue *idValue = entry.Find("id");
            if (idValue == nullptr || idValue->type != JsonValue::Type::String || idValue->string.empty())
                return Fail(error, "save 'customSpells' entry is missing id");
            SavedCustomSpell spell;
            spell.id = idValue->string;
            if (!JsonInt(entry.Find("cost"), spell.cost) || spell.cost < 0)
                return Fail(error, "save 'customSpells.cost' is invalid");
            if (const JsonValue *nameValue = entry.Find("name")) {
                if (nameValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'customSpells.name' must be a string");
                spell.name = nameValue->string;
            }
            if (spell.name.empty())
                spell.name = spell.id;
            if (!ParseSpellEffectsJson(entry.Find("effects"), spell.effects) || spell.effects.empty())
                return Fail(error, "save 'customSpells.effects' is invalid");
            savedCustomSpells.push_back(std::move(spell));
        }
    }
    std::map<std::string, std::vector<EsmSpellEffect>> savedEnchantedItems;
    if (const JsonValue *enchantedValue = root.Find("enchantedItems")) {
        if (enchantedValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'enchantedItems'");
        for (const JsonValue &entry : enchantedValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'enchantedItems' entries must be objects");
            const JsonValue *itemValue = entry.Find("item");
            if (itemValue == nullptr || itemValue->type != JsonValue::Type::String || itemValue->string.empty())
                return Fail(error, "save 'enchantedItems' entry is missing item");
            std::vector<EsmSpellEffect> effects;
            if (!ParseSpellEffectsJson(entry.Find("effects"), effects) || effects.empty())
                return Fail(error, "save 'enchantedItems.effects' is invalid");
            savedEnchantedItems[itemValue->string] = std::move(effects);
        }
    }
    std::map<std::string, int> savedEnchantedItemCharges;
    if (const JsonValue *chargesValue = root.Find("enchantedItemCharges")) {
        if (chargesValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'enchantedItemCharges'");
        for (const auto &entry : chargesValue->object) {
            int charge = 0;
            if (!JsonInt(&entry.second, charge) || charge < 0)
                return Fail(error, "save enchantedItemCharges '" + entry.first + "' is invalid");
            savedEnchantedItemCharges[entry.first] = charge;
        }
    }
    std::map<std::string, int> savedEnchantedItemMaxCharge;
    if (const JsonValue *maxValue = root.Find("enchantedItemMaxCharge")) {
        if (maxValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'enchantedItemMaxCharge'");
        for (const auto &entry : maxValue->object) {
            int charge = 0;
            if (!JsonInt(&entry.second, charge) || charge < 0)
                return Fail(error, "save enchantedItemMaxCharge '" + entry.first + "' is invalid");
            savedEnchantedItemMaxCharge[entry.first] = charge;
        }
    }
    std::map<std::string, int> savedEnchantedItemCastCosts;
    if (const JsonValue *costsValue = root.Find("enchantedItemCastCosts")) {
        if (costsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'enchantedItemCastCosts'");
        for (const auto &entry : costsValue->object) {
            int cost = 0;
            if (!JsonInt(&entry.second, cost) || cost <= 0)
                return Fail(error, "save enchantedItemCastCosts '" + entry.first + "' is invalid");
            savedEnchantedItemCastCosts[entry.first] = cost;
        }
    }
    std::vector<GameSession::Impl::DroppedPickup> savedDroppedPickups;
    if (const JsonValue *droppedValue = root.Find("droppedPickups")) {
        if (droppedValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'droppedPickups'");
        for (const JsonValue &entry : droppedValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'droppedPickups' entries must be objects");
            const JsonValue *itemValue = entry.Find("item");
            const JsonValue *extValue = entry.Find("exterior");
            GameSession::Impl::DroppedPickup dropped;
            if (itemValue == nullptr || itemValue->type != JsonValue::Type::String || itemValue->string.empty() ||
                extValue == nullptr || extValue->type != JsonValue::Type::Bool ||
                !JsonFloat(entry.Find("x"), dropped.position.x) ||
                !JsonFloat(entry.Find("y"), dropped.position.y) ||
                !JsonFloat(entry.Find("z"), dropped.position.z) ||
                !JsonInt(entry.Find("gridX"), dropped.gridX) || !JsonInt(entry.Find("gridY"), dropped.gridY))
                return Fail(error, "save 'droppedPickups' entry is invalid");
            dropped.itemId = itemValue->string;
            dropped.exterior = extValue->boolean;
            if (const JsonValue *refValue = entry.Find("ref")) {
                if (refValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'droppedPickups.ref' must be a string");
                dropped.refEditorId = refValue->string;
            }
            if (const JsonValue *droppedCellValue = entry.Find("cell")) {
                if (droppedCellValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'droppedPickups.cell' must be a string");
                dropped.cellEditorId = droppedCellValue->string;
            }
            savedDroppedPickups.push_back(std::move(dropped));
        }
    }

    auto parseNumberMap = [](const JsonValue *value, std::map<std::string, double> &out) -> bool {
        if (value == nullptr)
            return true;
        if (value->type != JsonValue::Type::Object)
            return false;
        for (const auto &entry : value->object) {
            if (entry.second.type != JsonValue::Type::Number || !std::isfinite(entry.second.number))
                return false;
            out[entry.first] = entry.second.number;
        }
        return true;
    };
    std::set<std::string> savedActiveScripts;
    std::set<std::string> savedUsedPowers;
    std::set<std::string> savedExpelledFactions;
    std::set<std::string> savedStolenItems;
    if (!parseStringSet("activeScripts", savedActiveScripts) || !parseStringSet("usedPowers", savedUsedPowers) ||
        !parseStringSet("expelledFactions", savedExpelledFactions) ||
        !parseStringSet("stolenItems", savedStolenItems))
        return Fail(error, "save has invalid script/faction string arrays");
    int savedGameDay = 0;
    if (const JsonValue *dayValue = root.Find("gameDay")) {
        if (!JsonInt(dayValue, savedGameDay) || savedGameDay < 0)
            return Fail(error, "save has invalid 'gameDay'");
    }
    std::map<std::string, double> savedRefAuxLocals;
    if (!parseNumberMap(root.Find("refAuxLocals"), savedRefAuxLocals))
        return Fail(error, "save has invalid 'refAuxLocals'");
    std::map<std::string, WeatherType> savedRegionForcedWeather;
    if (const JsonValue *forcedValue = root.Find("regionForcedWeather")) {
        if (forcedValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'regionForcedWeather'");
        for (const auto &entry : forcedValue->object) {
            WeatherType weather = WeatherType::Clear;
            if (entry.second.type != JsonValue::Type::String || !ParseWeatherName(entry.second.string, weather))
                return Fail(error, "save has invalid regionForcedWeather entry");
            savedRegionForcedWeather[entry.first] = weather;
        }
    }
    std::map<std::string, std::array<int, 8>> savedRegionWeatherMods;
    if (const JsonValue *modsValue = root.Find("regionWeatherMods")) {
        if (modsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'regionWeatherMods'");
        for (const auto &entry : modsValue->object) {
            if (entry.second.type != JsonValue::Type::Array || entry.second.array.size() != 8)
                return Fail(error, "save has invalid regionWeatherMods entry");
            std::array<int, 8> mods{};
            for (size_t i = 0; i < 8; ++i) {
                int value = 0;
                if (!JsonInt(&entry.second.array[i], value) || value < 0 || value > 100)
                    return Fail(error, "save regionWeatherMods value out of range");
                mods[i] = value;
            }
            savedRegionWeatherMods[entry.first] = mods;
        }
    }
    std::map<std::string, std::array<double, 3>> savedScriptAngles;
    if (const JsonValue *anglesValue = root.Find("scriptAngles")) {
        if (anglesValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'scriptAngles'");
        for (const auto &entry : anglesValue->object) {
            if (entry.second.type != JsonValue::Type::Array || entry.second.array.size() != 3)
                return Fail(error, "save has invalid scriptAngles entry");
            std::array<double, 3> angle{};
            for (size_t i = 0; i < 3; ++i) {
                if (entry.second.array[i].type != JsonValue::Type::Number ||
                    !std::isfinite(entry.second.array[i].number))
                    return Fail(error, "save scriptAngles entry is not numeric");
                angle[i] = entry.second.array[i].number;
            }
            savedScriptAngles[entry.first] = angle;
        }
    }
    std::map<std::string, std::map<std::string, double>> savedScriptLocals;
    if (const JsonValue *localsValue = root.Find("scriptLocals")) {
        if (localsValue->type != JsonValue::Type::Object)
            return Fail(error, "save has invalid 'scriptLocals'");
        for (const auto &entry : localsValue->object) {
            std::map<std::string, double> locals;
            if (!parseNumberMap(&entry.second, locals))
                return Fail(error, "save scriptLocals entry '" + entry.first + "' is invalid");
            savedScriptLocals[entry.first] = std::move(locals);
        }
    }
    std::map<std::string, PersistentNpcState> savedPersistentNpcs;
    if (const JsonValue *runtimeValue = root.Find("npcRuntime")) {
        if (runtimeValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'npcRuntime'");
        for (const JsonValue &entry : runtimeValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'npcRuntime' entries must be objects");
            const JsonValue *refValue = entry.Find("ref");
            if (refValue == nullptr || refValue->type != JsonValue::Type::String || refValue->string.empty())
                return Fail(error, "save 'npcRuntime' entry is missing ref");
            PersistentNpcState st;
            st.refEditorId = refValue->string;
            if (const JsonValue *baseValue = entry.Find("base")) {
                if (baseValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'npcRuntime.base' must be a string");
                st.baseEditorId = baseValue->string;
            }
            if (!JsonFloat(entry.Find("health"), st.health) || !JsonFloat(entry.Find("maxHealth"), st.maxHealth) ||
                !JsonFloat(entry.Find("magicka"), st.magicka) || !JsonFloat(entry.Find("maxMagicka"), st.maxMagicka) ||
                !JsonFloat(entry.Find("fatigue"), st.fatigue) || !JsonFloat(entry.Find("maxFatigue"), st.maxFatigue) ||
                !JsonFloat(entry.Find("attackDamage"), st.attackDamage) ||
                !JsonFloat(entry.Find("armorRating"), st.armorRating) ||
                !JsonFloat(entry.Find("x"), st.position.x) || !JsonFloat(entry.Find("y"), st.position.y) ||
                !JsonFloat(entry.Find("z"), st.position.z) || !JsonFloat(entry.Find("qx"), st.rotation.x) ||
                !JsonFloat(entry.Find("qy"), st.rotation.y) || !JsonFloat(entry.Find("qz"), st.rotation.z) ||
                !JsonFloat(entry.Find("qw"), st.rotation.w) || !JsonInt(entry.Find("alarm"), st.alarm))
                return Fail(error, "save 'npcRuntime' entry has invalid numbers");
            auto readBool = [&](const char *key, bool &out) -> bool {
                const JsonValue *v = entry.Find(key);
                if (v == nullptr)
                    return true;
                if (v->type != JsonValue::Type::Bool)
                    return false;
                out = v->boolean;
                return true;
            };
            if (!readBool("alive", st.alive) || !readBool("hostile", st.hostile) ||
                !readBool("talked", st.talkedToPlayer) || !readBool("disabled", st.disabled) ||
                !readBool("movedAway", st.movedAway) || !readBool("aiPackageDone", st.aiPackageDone) ||
                !readBool("forcedRun", st.forcedRun) || !readBool("hasPosition", st.hasPosition) ||
                !readBool("hasRotation", st.hasRotation) || !readBool("hasPendingCell", st.hasPendingCell))
                return Fail(error, "save 'npcRuntime' entry has invalid booleans");
            if (const JsonValue *aiValue = entry.Find("aiPackage")) {
                if (aiValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'npcRuntime.aiPackage' must be a string");
                st.aiPackage = aiValue->string;
            }
            if (const JsonValue *followValue = entry.Find("followRef")) {
                if (followValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'npcRuntime.followRef' must be a string");
                st.followRef = followValue->string;
            }
            if (const JsonValue *pendingValue = entry.Find("pendingCell")) {
                if (pendingValue->type != JsonValue::Type::String)
                    return Fail(error, "save 'npcRuntime.pendingCell' must be a string");
                st.pendingCell = pendingValue->string;
            }
            savedPersistentNpcs[LowerAscii(refValue->string)] = std::move(st);
        }
    }
    std::map<std::string, GameSession::Impl::ObjectScriptInstance> savedObjectScripts;
    if (const JsonValue *scriptsValue = root.Find("objectScripts")) {
        if (scriptsValue->type != JsonValue::Type::Array)
            return Fail(error, "save has invalid 'objectScripts'");
        for (const JsonValue &entry : scriptsValue->array) {
            if (entry.type != JsonValue::Type::Object)
                return Fail(error, "save 'objectScripts' entries must be objects");
            const JsonValue *refValue = entry.Find("ref");
            const JsonValue *scriptValue = entry.Find("script");
            const JsonValue *activeValue = entry.Find("active");
            if (refValue == nullptr || refValue->type != JsonValue::Type::String || refValue->string.empty() ||
                scriptValue == nullptr || scriptValue->type != JsonValue::Type::String || scriptValue->string.empty() ||
                activeValue == nullptr || activeValue->type != JsonValue::Type::Bool)
                return Fail(error, "save 'objectScripts' entry is invalid");
            GameSession::Impl::ObjectScriptInstance inst;
            inst.refEditorId = refValue->string;
            inst.scriptId = LowerAscii(scriptValue->string);
            inst.active = activeValue->boolean;
            if (!parseNumberMap(entry.Find("locals"), inst.locals) ||
                !parseNumberMap(entry.Find("events"), inst.events))
                return Fail(error, "save 'objectScripts' locals/events are invalid");
            const JsonValue *keyValue = entry.Find("key");
            const std::string key =
                keyValue != nullptr && keyValue->type == JsonValue::Type::String && !keyValue->string.empty()
                    ? keyValue->string
                    : inst.refEditorId + "|" + inst.scriptId;
            savedObjectScripts[key] = std::move(inst);
        }
    }

    bool savedRestEnabled = mImpl->restEnabled;
    bool savedIsVampire = false;
    int savedVampireStage = 0;
    float savedVampirismDays = 0.0f;
    std::set<std::string> savedReadBooks;
    std::set<std::string> savedDisarmedTraps;
    std::map<std::pair<int32_t, int32_t>, std::string> savedVisitedLocations;
    std::map<std::string, int> savedItemConditions;
    std::map<std::string, int> savedMerchantRestockDay;
    std::map<std::string, int> savedMerchantInitialGold;
    std::map<std::string, int> savedContainerOpenDay;
    std::map<std::string, int> savedEnchantedItemTypes;
    std::map<std::string, std::map<std::string, int>> savedMerchantInitialStocks;
    Impl::MarkedLocation savedMarkedLocation;
    if (const JsonValue *parityValue = root.Find("parity")) {
        if (parityValue->type != JsonValue::Type::Object)
            return Fail(error, "save 'parity' is not an object");
        auto readBool = [&](const char *key, bool &out) -> bool {
            const JsonValue *value = parityValue->Find(key);
            if (value == nullptr)
                return true;
            if (value->type != JsonValue::Type::Bool)
                return false;
            out = value->boolean;
            return true;
        };
        auto readIntMap = [&](const char *key, std::map<std::string, int> &outMap) -> bool {
            const JsonValue *value = parityValue->Find(key);
            if (value == nullptr)
                return true;
            if (value->type != JsonValue::Type::Object)
                return false;
            for (const auto &entry : value->object) {
                int number = 0;
                if (!JsonInt(&entry.second, number) || number < 0)
                    return false;
                outMap[entry.first] = number;
            }
            return true;
        };
        if (!readBool("restEnabled", savedRestEnabled) || !readBool("isVampire", savedIsVampire))
            return Fail(error, "save 'parity' has invalid booleans");
        if (const JsonValue *stageValue = parityValue->Find("vampireStage")) {
            if (!JsonInt(stageValue, savedVampireStage) || savedVampireStage < 0 || savedVampireStage > 4)
                return Fail(error, "save 'parity.vampireStage' is invalid");
        }
        if (const JsonValue *daysValue = parityValue->Find("vampirismDays")) {
            if (!JsonFloat(daysValue, savedVampirismDays) || savedVampirismDays < 0.0f ||
                !std::isfinite(savedVampirismDays))
                return Fail(error, "save 'parity.vampirismDays' is invalid");
        }
        if (const JsonValue *booksValue = parityValue->Find("readBooks")) {
            if (booksValue->type != JsonValue::Type::Array)
                return Fail(error, "save 'parity.readBooks' is not an array");
            for (const JsonValue &entry : booksValue->array) {
                if (entry.type != JsonValue::Type::String)
                    return Fail(error, "save 'parity.readBooks' entry is not a string");
                savedReadBooks.insert(entry.string);
            }
        }
        if (const JsonValue *disarmedValue = parityValue->Find("disarmedTraps")) {
            if (disarmedValue->type != JsonValue::Type::Array)
                return Fail(error, "save 'parity.disarmedTraps' is not an array");
            for (const JsonValue &entry : disarmedValue->array) {
                if (entry.type != JsonValue::Type::String)
                    return Fail(error, "save 'parity.disarmedTraps' entry is not a string");
                savedDisarmedTraps.insert(entry.string);
            }
        }
        if (const JsonValue *visitedValue = parityValue->Find("visitedLocations")) {
            if (visitedValue->type != JsonValue::Type::Array)
                return Fail(error, "save 'parity.visitedLocations' is not an array");
            for (const JsonValue &entry : visitedValue->array) {
                const JsonValue *nameValue = entry.type == JsonValue::Type::Object ? entry.Find("name") : nullptr;
                int gx = 0, gy = 0;
                if (nameValue == nullptr || nameValue->type != JsonValue::Type::String || nameValue->string.empty() ||
                    !JsonInt(entry.Find("gridX"), gx) || !JsonInt(entry.Find("gridY"), gy))
                    return Fail(error, "save 'parity.visitedLocations' entry is invalid");
                savedVisitedLocations[{static_cast<int32_t>(gx), static_cast<int32_t>(gy)}] = nameValue->string;
            }
        }
        if (!readIntMap("itemConditions", savedItemConditions) ||
            !readIntMap("merchantRestockDay", savedMerchantRestockDay) ||
            !readIntMap("merchantInitialGold", savedMerchantInitialGold) ||
            !readIntMap("containerOpenDay", savedContainerOpenDay) ||
            !readIntMap("enchantedItemTypes", savedEnchantedItemTypes))
            return Fail(error, "save 'parity' has invalid numeric maps");
        if (const JsonValue *stocksValue = parityValue->Find("merchantInitialStocks")) {
            if (stocksValue->type != JsonValue::Type::Object)
                return Fail(error, "save 'parity.merchantInitialStocks' is invalid");
            for (const auto &merchant : stocksValue->object) {
                if (merchant.second.type != JsonValue::Type::Object)
                    return Fail(error, "save 'parity.merchantInitialStocks' entry is invalid");
                for (const auto &item : merchant.second.object) {
                    int count = 0;
                    if (!JsonInt(&item.second, count) || count < 0)
                        return Fail(error, "save 'parity.merchantInitialStocks' count is invalid");
                    savedMerchantInitialStocks[merchant.first][item.first] = count;
                }
            }
        }
        if (const JsonValue *markValue = parityValue->Find("mark")) {
            if (markValue->type != JsonValue::Type::Object)
                return Fail(error, "save 'parity.mark' is not an object");
            bool valid = false;
            if (markValue->Find("valid") != nullptr) {
                if (markValue->Find("valid")->type != JsonValue::Type::Bool)
                    return Fail(error, "save 'parity.mark.valid' is invalid");
                valid = markValue->Find("valid")->boolean;
            }
            savedMarkedLocation.valid = valid;
            if (const JsonValue *cell = markValue->Find("cell");
                cell != nullptr && cell->type == JsonValue::Type::String)
                savedMarkedLocation.cellId = cell->string;
            if (const JsonValue *ext = markValue->Find("exterior");
                ext != nullptr && ext->type == JsonValue::Type::Bool)
                savedMarkedLocation.exterior = ext->boolean;
            if (const JsonValue *gx = markValue->Find("gridX"); gx != nullptr)
                (void)JsonInt(gx, savedMarkedLocation.gridX);
            if (const JsonValue *gy = markValue->Find("gridY"); gy != nullptr)
                (void)JsonInt(gy, savedMarkedLocation.gridY);
            (void)JsonFloat(markValue->Find("x"), savedMarkedLocation.position.x);
            (void)JsonFloat(markValue->Find("y"), savedMarkedLocation.position.y);
            (void)JsonFloat(markValue->Find("z"), savedMarkedLocation.position.z);
            (void)JsonFloat(markValue->Find("yaw"), savedMarkedLocation.yaw);
        }
    }
    const std::set<std::string> oldDefeated = mImpl->defeatedNpcs;
    const std::set<std::string> oldCollected = mImpl->collectedPickups;
    const std::set<std::string> oldOpened = mImpl->openedContainers;
    const std::set<std::string> oldOpenedDoors = mImpl->openedDoors;
    const std::vector<GameSession::Impl::DroppedPickup> oldDroppedPickups = mImpl->droppedPickups;
    const std::map<std::string, PersistentNpcState> oldPersistentNpcs = mImpl->persistentNpcs;
    mImpl->stats.level = savedStats.level;
    mImpl->defeatedNpcs = savedDefeated;
    mImpl->collectedPickups = savedCollected;
    mImpl->openedContainers = savedOpened;
    mImpl->openedDoors = savedOpenedDoors;
    mImpl->droppedPickups = std::move(savedDroppedPickups);
    mImpl->persistentNpcs = savedPersistentNpcs;
    std::string loadError;
    if (!mImpl->LoadCell(savedCell, &loadError, savedHasGrid, savedGridX, savedGridY)) {
        mImpl->defeatedNpcs = oldDefeated;
        mImpl->collectedPickups = oldCollected;
        mImpl->openedContainers = oldOpened;
        mImpl->openedDoors = oldOpenedDoors;
        mImpl->droppedPickups = oldDroppedPickups;
        mImpl->persistentNpcs = oldPersistentNpcs;
        return Fail(error, loadError);
    }
    // Restore serialized object/global script state; old saves without it start fresh.
    mImpl->objectScripts = std::move(savedObjectScripts);
    mImpl->activeScripts = std::move(savedActiveScripts);
    mImpl->scriptLocals = std::move(savedScriptLocals);
    mImpl->scriptAngles = std::move(savedScriptAngles);
    mImpl->refAuxLocals = std::move(savedRefAuxLocals);
    mImpl->gameDay = savedGameDay;
    mImpl->restEnabled = savedRestEnabled;
    mImpl->isVampire = savedIsVampire;
    mImpl->vampireStage = savedVampireStage;
    mImpl->vampirismDays = savedVampirismDays;
    mImpl->vampireLastDay = savedGameDay;
    mImpl->markedLocation = savedMarkedLocation;
    mImpl->readBooks = std::move(savedReadBooks);
    mImpl->disarmedTraps = std::move(savedDisarmedTraps);
    mImpl->visitedLocations = std::move(savedVisitedLocations);
    mImpl->itemConditions = std::move(savedItemConditions);
    mImpl->merchantRestockDay = std::move(savedMerchantRestockDay);
    mImpl->merchantInitialGold = std::move(savedMerchantInitialGold);
    mImpl->merchantInitialStocks = std::move(savedMerchantInitialStocks);
    mImpl->containerOpenDay = std::move(savedContainerOpenDay);
    mImpl->enchantedItemTypes = std::move(savedEnchantedItemTypes);
    mImpl->usedPowers = std::move(savedUsedPowers);
    mImpl->expelledFactions = std::move(savedExpelledFactions);
    mImpl->stolenItems = std::move(savedStolenItems);
    mImpl->regionForcedWeather = std::move(savedRegionForcedWeather);
    mImpl->regionWeatherMods = std::move(savedRegionWeatherMods);

    // Schema v3 state restoration (safe defaults when loading migrated v1/v2 saves).
    if (const JsonValue *waterVal = root.Find("waterLevel")) {
        float wl = 0.0f;
        if (JsonFloat(waterVal, wl) && std::isfinite(wl) && mImpl->world != nullptr)
            mImpl->world->waterLevel = wl;
    }
    if (const JsonValue *hasWaterVal = root.Find("hasWaterLevel");
        hasWaterVal != nullptr && hasWaterVal->type == JsonValue::Type::Bool && mImpl->world != nullptr) {
        mImpl->world->hasWater = hasWaterVal->boolean;
    }

    if (const JsonValue *qsVal = root.Find("questStates"); qsVal != nullptr && qsVal->type == JsonValue::Type::Array) {
        mImpl->questStates.clear();
        for (const JsonValue &entry : qsVal->array) {
            if (entry.type != JsonValue::Type::Object)
                continue;
            const JsonValue *idVal = entry.Find("id");
            if (idVal == nullptr || idVal->type != JsonValue::Type::String || idVal->string.empty())
                continue;
            Impl::QuestRuntimeState qs;
            if (const JsonValue *b = entry.Find("running"); b != nullptr && b->type == JsonValue::Type::Bool)
                qs.running = b->boolean;
            if (const JsonValue *b = entry.Find("completed"); b != nullptr && b->type == JsonValue::Type::Bool)
                qs.completed = b->boolean;
            if (const JsonValue *b = entry.Find("active"); b != nullptr && b->type == JsonValue::Type::Bool)
                qs.active = b->boolean;
            (void)JsonInt(entry.Find("currentStage"), qs.currentStage);
            if (const JsonValue *stagesArr = entry.Find("completedStages");
                stagesArr != nullptr && stagesArr->type == JsonValue::Type::Array) {
                for (const JsonValue &stVal : stagesArr->array) {
                    int st = 0;
                    if (JsonInt(&stVal, st))
                        qs.completedStages.insert(st);
                }
            }
            if (const JsonValue *objArr = entry.Find("objectives");
                objArr != nullptr && objArr->type == JsonValue::Type::Array) {
                for (const JsonValue &oEntry : objArr->array) {
                    if (oEntry.type != JsonValue::Type::Object)
                        continue;
                    int objId = 0;
                    if (!JsonInt(oEntry.Find("id"), objId))
                        continue;
                    Impl::QuestObjectiveState oState;
                    if (const JsonValue *b = oEntry.Find("displayed"); b != nullptr && b->type == JsonValue::Type::Bool)
                        oState.displayed = b->boolean;
                    if (const JsonValue *b = oEntry.Find("completed"); b != nullptr && b->type == JsonValue::Type::Bool)
                        oState.completed = b->boolean;
                    if (const JsonValue *b = oEntry.Find("failed"); b != nullptr && b->type == JsonValue::Type::Bool)
                        oState.failed = b->boolean;
                    qs.objectives[objId] = oState;
                }
            }
            if (const JsonValue *alObj = entry.Find("aliases");
                alObj != nullptr && alObj->type == JsonValue::Type::Object) {
                for (const auto &al : alObj->object) {
                    if (al.second.type == JsonValue::Type::String)
                        qs.aliases[al.first] = al.second.string;
                }
            }
            mImpl->questStates[LowerAscii(idVal->string)] = std::move(qs);
        }
    }

    if (const JsonValue *scArr = root.Find("activeScenes"); scArr != nullptr && scArr->type == JsonValue::Type::Array) {
        mImpl->activeScenes.clear();
        for (const JsonValue &scVal : scArr->array) {
            if (scVal.type != JsonValue::Type::Object)
                continue;
            const JsonValue *edVal = scVal.Find("editorId");
            uint32_t formIdU32 = 0;
            if (const JsonValue *fidVal = scVal.Find("formId");
                fidVal != nullptr && fidVal->type == JsonValue::Type::Number && std::isfinite(fidVal->number) &&
                fidVal->number >= 0.0 && fidVal->number <= 4294967295.0) {
                formIdU32 = static_cast<uint32_t>(std::llround(fidVal->number));
            }
            const EsmScene *found = nullptr;
            EsmScene lazyScene;
            if (mImpl->world != nullptr) {
                if (edVal != nullptr && edVal->type == JsonValue::Type::String && !edVal->string.empty())
                    found = mImpl->world->esm.FindScene(edVal->string);
                if (found == nullptr && formIdU32 != 0) {
                    found = mImpl->world->esm.FindSceneByFormId(formIdU32);
                    if (found == nullptr && EsmReader::LoadScene(mImpl->world->esm, formIdU32, lazyScene, nullptr))
                        found = &lazyScene;
                }
            }
            if (found == nullptr)
                continue;
            Impl::ActiveSceneState sc;
            sc.scene = *found;
            if (const JsonValue *b = scVal.Find("active"); b != nullptr && b->type == JsonValue::Type::Bool)
                sc.active = b->boolean;
            int phaseInt = 0;
            if (JsonInt(scVal.Find("currentPhase"), phaseInt) && phaseInt >= 0)
                sc.currentPhase = static_cast<uint32_t>(phaseInt);
            int doneInt = 0;
            if (JsonInt(scVal.Find("actionsCompleted"), doneInt) && doneInt >= 0)
                sc.actionsCompleted = static_cast<size_t>(doneInt);
            sc.actionStates.resize(found->actions.size());
            for (size_t ai = 0; ai < sc.actionStates.size(); ++ai)
                sc.actionStates[ai].actionIndex = ai;
            if (const JsonValue *astArr = scVal.Find("actionStates");
                astArr != nullptr && astArr->type == JsonValue::Type::Array) {
                for (size_t ai = 0; ai < astArr->array.size() && ai < sc.actionStates.size(); ++ai) {
                    const JsonValue &astObj = astArr->array[ai];
                    if (astObj.type != JsonValue::Type::Object)
                        continue;
                    if (const JsonValue *b = astObj.Find("started"); b != nullptr && b->type == JsonValue::Type::Bool)
                        sc.actionStates[ai].started = b->boolean;
                    if (const JsonValue *b = astObj.Find("completed"); b != nullptr && b->type == JsonValue::Type::Bool)
                        sc.actionStates[ai].completed = b->boolean;
                    (void)JsonFloat(astObj.Find("remainingSeconds"), sc.actionStates[ai].remainingSeconds);
                    (void)JsonFloat(astObj.Find("packageElapsed"), sc.actionStates[ai].packageElapsed);
                    if (const JsonValue *b = astObj.Find("waitForPackageDone");
                        b != nullptr && b->type == JsonValue::Type::Bool)
                        sc.actionStates[ai].waitForPackageDone = b->boolean;
                    if (const JsonValue *r = astObj.Find("resolvedActorRef");
                        r != nullptr && r->type == JsonValue::Type::String)
                        sc.actionStates[ai].resolvedActorRef = r->string;
                }
            }
            if (const JsonValue *logArr = scVal.Find("log");
                logArr != nullptr && logArr->type == JsonValue::Type::Array) {
                for (const JsonValue &le : logArr->array) {
                    if (le.type == JsonValue::Type::String)
                        sc.log.push_back(le.string);
                }
            }
            mImpl->activeScenes.push_back(std::move(sc));
        }
    }
    if (const JsonValue *slArr = root.Find("sceneLog"); slArr != nullptr && slArr->type == JsonValue::Type::Array) {
        mImpl->sceneHistoryLog.clear();
        for (const JsonValue &le : slArr->array) {
            if (le.type == JsonValue::Type::String)
                mImpl->sceneHistoryLog.push_back(le.string);
        }
    }

    for (auto &obEntry : mImpl->obScriptInstances) {
        obEntry.second.varsByIndex.clear();
        obEntry.second.refHandlesByIndex.clear();
    }
    if (const JsonValue *obArr = root.Find("obScripts"); obArr != nullptr && obArr->type == JsonValue::Type::Array) {
        for (const JsonValue &obObj : obArr->array) {
            if (obObj.type != JsonValue::Type::Object)
                continue;
            const JsonValue *keyVal = obObj.Find("key");
            if (keyVal == nullptr || keyVal->type != JsonValue::Type::String || keyVal->string.empty())
                continue;
            auto it = mImpl->obScriptInstances.find(keyVal->string);
            if (it == mImpl->obScriptInstances.end()) {
                ObScriptInstance inst;
                if (const JsonValue *sv = obObj.Find("scriptId"); sv != nullptr && sv->type == JsonValue::Type::String)
                    inst.scriptId = sv->string;
                if (const JsonValue *ov = obObj.Find("ownerRef"); ov != nullptr && ov->type == JsonValue::Type::String)
                    inst.ownerRef = ov->string;
                it = mImpl->obScriptInstances.emplace(keyVal->string, std::move(inst)).first;
            }
            if (const JsonValue *nm = obObj.Find("varNameToIndex"); nm != nullptr && nm->type == JsonValue::Type::Object) {
                for (const auto &kv : nm->object) {
                    int idx = 0;
                    if (JsonInt(&kv.second, idx) && idx >= 0)
                        it->second.varNameToIndex[kv.first] = static_cast<uint32_t>(idx);
                }
            }
            if (const JsonValue *vm = obObj.Find("varsByIndex"); vm != nullptr && vm->type == JsonValue::Type::Object) {
                for (const auto &kv : vm->object) {
                    char *end = nullptr;
                    const unsigned long idx = std::strtoul(kv.first.c_str(), &end, 10);
                    float fv = 0.0f;
                    if (end != kv.first.c_str() && *end == '\0' && kv.second.type == JsonValue::Type::Number)
                        it->second.varsByIndex[static_cast<uint32_t>(idx)] = kv.second.number;
                    else if (end != kv.first.c_str() && *end == '\0' && JsonFloat(&kv.second, fv))
                        it->second.varsByIndex[static_cast<uint32_t>(idx)] = static_cast<double>(fv);
                }
            }
            if (const JsonValue *rm = obObj.Find("refHandles"); rm != nullptr && rm->type == JsonValue::Type::Object) {
                for (const auto &kv : rm->object) {
                    char *end = nullptr;
                    const unsigned long idx = std::strtoul(kv.first.c_str(), &end, 10);
                    if (end != kv.first.c_str() && *end == '\0' && kv.second.type == JsonValue::Type::String)
                        it->second.refHandlesByIndex[static_cast<uint32_t>(idx)] = kv.second.string;
                }
            }
        }
    }

    if (const JsonValue *pexObj = root.Find("pexVm");
        pexObj != nullptr && pexObj->type == JsonValue::Type::Object && !pexObj->object.empty()) {
        PexVm::StateSnapshot snap;
        if (const JsonValue *pk = pexObj->Find("primaryInstanceKey"); pk != nullptr && pk->type == JsonValue::Type::String)
            snap.primaryInstanceKey = pk->string;
        if (const JsonValue *instArr = pexObj->Find("instances");
            instArr != nullptr && instArr->type == JsonValue::Type::Array) {
            for (const JsonValue &iv : instArr->array) {
                if (iv.type != JsonValue::Type::Object)
                    continue;
                const JsonValue *kv = iv.Find("key");
                if (kv == nullptr || kv->type != JsonValue::Type::String || kv->string.empty())
                    continue;
                PexVm::InstanceStateSnapshot is;
                is.key = kv->string;
                if (const JsonValue *cn = iv.Find("className"); cn != nullptr && cn->type == JsonValue::Type::String)
                    is.className = cn->string;
                if (const JsonValue *as = iv.Find("activeState"); as != nullptr && as->type == JsonValue::Type::String)
                    is.activeState = as->string;
                if (const JsonValue *lg = iv.Find("lockedGuards"); lg != nullptr && lg->type == JsonValue::Type::Array) {
                    for (const JsonValue &g : lg->array) {
                        if (g.type == JsonValue::Type::String)
                            is.lockedGuards.push_back(g.string);
                    }
                }
                if (const JsonValue *vt = iv.Find("varTypes"); vt != nullptr && vt->type == JsonValue::Type::Object) {
                    for (const auto &ve : vt->object) {
                        if (ve.second.type == JsonValue::Type::String)
                            is.varTypes[ve.first] = ve.second.string;
                    }
                }
                if (const JsonValue *vars = iv.Find("variables"); vars != nullptr && vars->type == JsonValue::Type::Object) {
                    for (const auto &ve : vars->object) {
                        if (ve.second.type != JsonValue::Type::Object)
                            continue;
                        const JsonValue *tv = ve.second.Find("type");
                        if (tv == nullptr || tv->type != JsonValue::Type::String)
                            continue;
                        PexValue pv;
                        if (tv->string == "int") {
                            pv.type = PexValue::Type::Int;
                            (void)JsonInt(ve.second.Find("intValue"), pv.intValue);
                        } else if (tv->string == "float") {
                            pv.type = PexValue::Type::Float;
                            (void)JsonFloat(ve.second.Find("floatValue"), pv.floatValue);
                        } else if (tv->string == "bool") {
                            pv.type = PexValue::Type::Bool;
                            if (const JsonValue *bv = ve.second.Find("boolValue");
                                bv != nullptr && bv->type == JsonValue::Type::Bool)
                                pv.boolValue = bv->boolean;
                        } else if (tv->string == "string" || tv->string == "ident" || tv->string == "object") {
                            pv.type = tv->string == "object"
                                          ? PexValue::Type::Object
                                          : (tv->string == "ident" ? PexValue::Type::Ident : PexValue::Type::String);
                            if (const JsonValue *sv = ve.second.Find("stringValue");
                                sv != nullptr && sv->type == JsonValue::Type::String)
                                pv.stringValue = sv->string;
                        }
                        is.variables[ve.first] = std::move(pv);
                    }
                }
                snap.instances.push_back(std::move(is));
            }
        }
        if (const JsonValue *tmArr = pexObj->Find("timers"); tmArr != nullptr && tmArr->type == JsonValue::Type::Array) {
            for (const JsonValue &tv : tmArr->array) {
                if (tv.type != JsonValue::Type::Object)
                    continue;
                PexVm::TimerSnapshot ts;
                if (const JsonValue *s = tv.Find("instanceKey"); s != nullptr && s->type == JsonValue::Type::String)
                    ts.instanceKey = s->string;
                if (const JsonValue *s = tv.Find("eventName"); s != nullptr && s->type == JsonValue::Type::String)
                    ts.eventName = s->string;
                (void)JsonFloat(tv.Find("interval"), ts.interval);
                (void)JsonFloat(tv.Find("remaining"), ts.remaining);
                if (const JsonValue *b = tv.Find("repeating"); b != nullptr && b->type == JsonValue::Type::Bool)
                    ts.repeating = b->boolean;
                snap.timers.push_back(std::move(ts));
            }
        }
        mImpl->EnsurePersistentPexVm().RestoreState(snap);
    } else if (mImpl->persistentPexVm) {
        mImpl->persistentPexVm->ClearState();
    }

    if (const JsonValue *dynArr = root.Find("dynamicTransforms");
        dynArr != nullptr && dynArr->type == JsonValue::Type::Array && mImpl->world != nullptr) {
        for (const JsonValue &dv : dynArr->array) {
            if (dv.type != JsonValue::Type::Object)
                continue;
            const JsonValue *rv = dv.Find("ref");
            if (rv == nullptr || rv->type != JsonValue::Type::String || rv->string.empty())
                continue;
            Vec3 pos{};
            Quat rot{};
            if (!JsonFloat(dv.Find("x"), pos.x) || !JsonFloat(dv.Find("y"), pos.y) ||
                !JsonFloat(dv.Find("z"), pos.z) || !JsonFloat(dv.Find("qx"), rot.x) ||
                !JsonFloat(dv.Find("qy"), rot.y) || !JsonFloat(dv.Find("qz"), rot.z) ||
                !JsonFloat(dv.Find("qw"), rot.w))
                continue;
            const std::string lower = LowerAscii(rv->string);
            for (GameInstance &inst : mImpl->world->cell.instances) {
                if (LowerAscii(inst.refEditorId) != lower)
                    continue;
                inst.position = pos;
                inst.rotation = rot;
                if (inst.body.IsValid()) {
                    mImpl->world->physics.SetBodyPosition(inst.body, pos);
                    mImpl->world->physics.SetBodyRotation(inst.body, rot);
                }
            }
        }
    }

    if (const JsonValue *shipObj = root.Find("spaceship");
        shipObj != nullptr && shipObj->type == JsonValue::Type::Object && mImpl->world != nullptr &&
        mImpl->world->spaceshipActive) {
        (void)JsonFloat(shipObj->Find("hull"), mImpl->world->shipRuntime.hull);
        (void)JsonFloat(shipObj->Find("shield"), mImpl->world->shipRuntime.shield);
    }
    mImpl->playingSounds.clear();
    for (const GameInstance &inst : mImpl->world->cell.instances) {
        if (!mImpl->world->IsInActiveCell(inst) || inst.isTerrain)
            continue;
        const EsmObject *base = mImpl->world->esm.FindObjectByEditorId(inst.baseEditorId);
        if (base != nullptr && !base->scriptEditorId.empty())
            mImpl->EnsureObjectScript(inst.refEditorId, base->scriptEditorId, false);
    }

    mImpl->npcDispositions = std::move(savedDispositions);
    mImpl->pickpocketedLoot = std::move(savedPickpocketedLoot);
    mImpl->customPotionEffects.clear();
    mImpl->customItemNames.clear();
    mImpl->brewedPotionSerial = static_cast<int>(savedBrewedPotions.size());
    for (SavedBrewedPotion &potion : savedBrewedPotions) {
        mImpl->customPotionEffects[potion.id] = std::move(potion.effects);
        mImpl->customItemNames[potion.id] = std::move(potion.name);
    }
    mImpl->customSpells.clear();
    mImpl->customSpellSerial = static_cast<int>(savedCustomSpells.size());
    for (SavedCustomSpell &saved : savedCustomSpells) {
        EsmObject spell;
        spell.type = "SPEL";
        spell.editorId = saved.id;
        spell.fullName = saved.name;
        spell.spell.present = true;
        spell.spell.type = 0;
        spell.spell.cost = saved.cost;
        spell.spell.effects = std::move(saved.effects);
        mImpl->customSpells[saved.id] = std::move(spell);
    }
    mImpl->enchantedItems = std::move(savedEnchantedItems);
    mImpl->enchantedItemCharges = std::move(savedEnchantedItemCharges);
    if (savedEnchantedItemMaxCharge.empty()) {
        for (const auto &entry : mImpl->enchantedItemCharges)
            savedEnchantedItemMaxCharge[entry.first] = entry.second;
    }
    mImpl->enchantedItemMaxCharge = std::move(savedEnchantedItemMaxCharge);
    mImpl->enchantedItemCastCosts = std::move(savedEnchantedItemCastCosts);
    if (mImpl->enchantedItemTypes.empty()) {
        for (const auto &entry : mImpl->enchantedItems)
            mImpl->enchantedItemTypes[entry.first] = 2;
    }
    mImpl->stats = savedStats;
    mImpl->inventory = std::move(savedInventory);
    mImpl->equipment = std::move(savedEquipment);
    mImpl->NormalizeLoadedEquipment();
    mImpl->playerGold = savedGold;
    mImpl->bounty = savedBounty;
    mImpl->containerContents = std::move(savedContainerContents);
    mImpl->openContainer = ContainerPanel{};
    mImpl->gameHour = NormalizeHour(savedGameHour);
    if (savedHasWeather) {
        mImpl->previousWeather = savedWeather;
        mImpl->weather = savedWeather;
        mImpl->weatherTransition = 1.0f;
        mImpl->weatherManual = true;
    } else {
        mImpl->weatherManual = false;
        mImpl->RefreshWeatherFromRegion(true);
    }
    mImpl->questStages = std::move(savedQuests);
    mImpl->journalEntries = std::move(savedJournal);
    if (savedHasRpg) {
        mImpl->rpg = std::move(savedRpg);
        mImpl->rpg.level = savedStats.level;
        mImpl->learnedSpells = std::move(savedLearnedSpells);
        mImpl->RefreshSpellbook();
        if (!savedActiveSpell.empty() && SelectSpell(savedActiveSpell)) {
            // selected saved spell
        } else {
            mImpl->PickDefaultSpell();
        }
    } else {
        mImpl->learnedSpells = std::move(savedLearnedSpells);
        mImpl->RefreshSpellbook();
        mImpl->rpg.level = savedStats.level;
        mImpl->rpg.activeEffects.clear();
        if (mImpl->activeSpellId.empty())
            mImpl->PickDefaultSpell();
    }
    if (savedHasRpg) {
        mImpl->SyncIdentityAbilities();
        mImpl->SyncConstantEnchantments();
        if (mImpl->rpgRules)
            mImpl->SyncDerivedStats(false);
    }
    mImpl->knownTopics = std::move(savedKnownTopics);
    mImpl->disabledRefs = std::move(savedDisabled);
    mImpl->unlockedRefs = std::move(savedUnlocked);
    mImpl->lockedRefs = std::move(savedLocked);
    mImpl->runtimeGlobals = std::move(savedRuntimeGlobals);
    mImpl->soulGemCharges = std::move(savedSoulGemCharges);
    mImpl->ReapplyDisabledRefs();
    mImpl->triggeredTraps = std::move(savedTriggeredTraps);
    mImpl->toolUses = std::move(savedToolUses);
    mImpl->merchantGold = std::move(savedMerchantGold);
    mImpl->merchantStocks = std::move(savedMerchantStocks);
    for (const SavedNpcState &saved : savedNpcStates) {
        const auto npcIt = mImpl->npcByRef.find(saved.ref);
        if (npcIt == mImpl->npcByRef.end() || npcIt->second >= mImpl->npcs.size())
            continue;
        NpcEntry &npc = mImpl->npcs[npcIt->second];
        npc.maxHealth = saved.maxHealth;
        npc.hostile = saved.hostile;
        npc.talkedToPlayer = saved.talked;
        if (!saved.alive) {
            npc.alive = false;
            npc.health = 0.0f;
            if (mImpl->world != nullptr && npc.instanceIndex < mImpl->world->cell.instances.size()) {
                GameInstance &inst = mImpl->world->cell.instances[npc.instanceIndex];
                inst.position = saved.position;
                if (inst.body.IsValid()) {
                    mImpl->world->physics.RemoveBody(inst.body);
                    inst.body = BodyId{};
                }
            }
            if (npc.characterIndex < mImpl->world->characterInstances.size())
                mImpl->world->characterInstances[npc.characterIndex].dead = true;
            continue;
        }
        npc.health = std::min(saved.health, npc.maxHealth);
        npc.staticPosition = saved.position;
        if (npc.hasAgent)
            npc.agent.SetPosition(saved.position);
        if (mImpl->world != nullptr && npc.instanceIndex < mImpl->world->cell.instances.size()) {
            GameInstance &inst = mImpl->world->cell.instances[npc.instanceIndex];
            inst.position = saved.position;
            if (inst.body.IsValid())
                mImpl->world->physics.SetBodyPosition(inst.body, saved.position);
        }
    }
    mImpl->SyncNpcSnapshots();
    SetPlayerPosition(savedPos);
    SetPlayerAim(savedYaw, savedPitch);
    mImpl->magazineSize = kDefaultMagazineSize;
    mImpl->magazineAmmo = mImpl->magazineSize;
    mImpl->reloading = false;
    mImpl->reloadTimer = 0.0f;
    mImpl->recoilOffset = 0.0f;
    mImpl->hitMarkerTimer = 0.0f;
    mImpl->meleeCooldown = 0.0f;
    mImpl->blockTimer = 0.0f;
    mImpl->blockCooldown = 0.0f;
    mImpl->fadeAlpha = 0.0f;
    mImpl->fadeTarget = 0.0f;
    mImpl->fadeRate = 1.0f;
    mImpl->pendingCellTravel.active = false;
    mImpl->staminaIdleTimer = 0.0f;
    mImpl->hasLastStaminaPos = false;
    mImpl->dialogue = DialogueState{};
    mImpl->lastLoadedSaveSchemaVersion = schemaVersion;
    ShowMessage("Loaded save");
    return true;
}

bool GameSession::StartScene(const std::string &editorIdOrFormId)
{
    if (!IsInitialized() || mImpl->world == nullptr || editorIdOrFormId.empty())
        return false;
    return mImpl->ExecuteScriptCommand(std::string(), std::string(), "startscene", {editorIdOrFormId});
}

bool GameSession::StopScene(const std::string &editorIdOrFormId)
{
    if (!IsInitialized())
        return false;
    if (editorIdOrFormId.empty())
        return mImpl->ExecuteScriptCommand(std::string(), std::string(), "stopscene", {});
    return mImpl->ExecuteScriptCommand(std::string(), std::string(), "stopscene", {editorIdOrFormId});
}

bool GameSession::IsSceneActive() const
{
    if (!IsInitialized())
        return false;
    for (const Impl::ActiveSceneState &sc : mImpl->activeScenes) {
        if (sc.active)
            return true;
    }
    return false;
}

bool GameSession::IsSceneActive(const std::string &editorIdOrFormId) const
{
    if (!IsInitialized() || editorIdOrFormId.empty())
        return IsSceneActive();
    const std::string lower = LowerAscii(editorIdOrFormId);
    char *end = nullptr;
    const unsigned long fid = std::strtoul(editorIdOrFormId.c_str(), &end, 16);
    const uint32_t matchFid = (end != editorIdOrFormId.c_str() && *end == '\0') ? static_cast<uint32_t>(fid) : 0u;
    for (const Impl::ActiveSceneState &sc : mImpl->activeScenes) {
        if (!sc.active)
            continue;
        if (LowerAscii(sc.scene.editorId) == lower || (matchFid != 0 && sc.scene.formId == matchFid))
            return true;
    }
    return false;
}

size_t GameSession::ActiveSceneCount() const
{
    if (!IsInitialized())
        return 0u;
    size_t count = 0u;
    for (const Impl::ActiveSceneState &sc : mImpl->activeScenes) {
        if (sc.active)
            ++count;
    }
    return count;
}

std::string GameSession::ActiveSceneId() const
{
    if (!IsInitialized())
        return std::string();
    const Impl::ActiveSceneState *sc = mImpl->PrimaryScene(true);
    return sc != nullptr ? sc->scene.editorId : std::string();
}

uint32_t GameSession::ActiveScenePhase() const
{
    if (!IsInitialized())
        return 0u;
    const Impl::ActiveSceneState *sc = mImpl->PrimaryScene(true);
    return sc != nullptr ? sc->currentPhase : 0u;
}

size_t GameSession::SceneActionsCompleted() const
{
    if (!IsInitialized())
        return 0u;
    const Impl::ActiveSceneState *sc = mImpl->PrimaryScene(true);
    return sc != nullptr ? sc->actionsCompleted : 0u;
}

std::vector<std::string> GameSession::SceneLog() const
{
    if (!IsInitialized())
        return {};
    return mImpl->sceneHistoryLog;
}

std::string GameSession::SaveDirectory()
{
#ifdef _WIN32
    auto getWideEnv = [](const wchar_t *name) -> std::filesystem::path {
        wchar_t *value = nullptr;
        size_t len = 0;
        if (_wdupenv_s(&value, &len, name) == 0 && value != nullptr) {
            std::filesystem::path out;
            if (*value != L'\0')
                out = std::filesystem::path(value);
            std::free(value);
            return out;
        }
        return {};
    };
    if (const std::filesystem::path overrideDir = getWideEnv(L"OPENCK_SAVE_DIR"); !overrideDir.empty())
        return overrideDir.u8string();
    if (const std::filesystem::path local = getWideEnv(L"LOCALAPPDATA"); !local.empty())
        return (local / "OpenCK" / "saves").u8string();
#else
    if (const char *overrideDir = std::getenv("OPENCK_SAVE_DIR"); overrideDir != nullptr && *overrideDir != '\0')
        return overrideDir;
#endif
    return (std::filesystem::current_path() / "OpenCK_saves").u8string();
}

std::string GameSession::SaveSlotPath(int slot)
{
    const std::filesystem::path dir = std::filesystem::u8path(SaveDirectory());
    if (slot <= 0)
        return (dir / "quicksave.json").u8string();
    return (dir / ("slot" + std::to_string(slot) + ".json")).u8string();
}

std::vector<GameSession::SaveSlotInfo> GameSession::ListSaveSlots()
{
    std::vector<SaveSlotInfo> slots;
    for (int slot = 0; slot <= 3; ++slot) {
        SaveSlotInfo info;
        info.slot = slot;
        info.quick = slot == 0;
        info.name = slot == 0 ? "Quicksave" : "Slot " + std::to_string(slot);
        info.path = SaveSlotPath(slot);
        std::ifstream file(std::filesystem::u8path(info.path), std::ios::binary);
        if (!file)
            continue;
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        JsonValue root;
        JsonParser parser{text};
        if (!parser.Parse(root) || root.type != JsonValue::Type::Object)
            continue;
        if (const JsonValue *meta = root.Find("meta"); meta != nullptr && meta->type == JsonValue::Type::Object) {
            if (const JsonValue *character = meta->Find("character");
                character != nullptr && character->type == JsonValue::Type::String)
                info.character = character->string;
            if (const JsonValue *savedAt = meta->Find("savedAt");
                savedAt != nullptr && savedAt->type == JsonValue::Type::String)
                info.savedAt = savedAt->string;
        }
        if (const JsonValue *cell = root.Find("cell"); cell != nullptr && cell->type == JsonValue::Type::String)
            info.cell = cell->string;
        if (info.character.empty())
            info.character = "Unknown character";
        std::error_code ec;
        const auto writeTime = std::filesystem::last_write_time(std::filesystem::u8path(info.path), ec);
        if (!ec)
            info.modified = static_cast<long long>(writeTime.time_since_epoch().count());
        slots.push_back(std::move(info));
    }
    return slots;
}

bool GameSession::IsScriptCommandSupported(const std::string &command)
{
    static const std::set<std::string> kSupported = {
        // MwScript interpreter built-ins.
        "journal", "addtopic", "messagebox", "additem", "removeitem", "goodbye", "enable", "disable", "unlock",
        "startscript", "stopscript", "playsound", "addspell", "removespell", "return", "set", "if", "elseif",
        "else", "endif", "while", "endwhile", "begin", "end",
        // GameSession command dispatcher.
        "setfight", "modfight", "setflee", "sethello", "setdisposition", "moddisposition", "modreputation",
        "modpcfacrep", "modfactionreaction", "aitravel",
        "aiwander", "aifollow", "aiescort", "aiactivate", "pcraiserank", "raiserank", "resurrect", "wakeuppc",
        "sethealth", "modhealth",
        "modcurrenthealth", "stopcombat", "startcombat", "forcegreeting", "say", "activate", "playsound3d",
        "playsound3dvp", "playsoundvp", "playloopsound3d", "playloopsound3dvp", "streammusic", "stopsound",
        "rotate", "rotateworld", "setangle", "setpos", "move", "moveworld", "setatstart", "lock", "dontsaveobject",
        "enablerest", "showrestmenu", "showmap", "playbink", "fall",
        "disableplayercontrols",
        "enableplayercontrols", "enableclassmenu", "enablebirthmenu", "enableracemenu", "enablestatreviewmenu",
        "enablestatsmenu", "enablenamemenu", "enableinventorymenu", "enablemapmenu", "enablemagicmenu",
        "enableplayerviewswitch", "disableplayerviewswitch", "enablevanitymode", "disablevanitymode",
        "enableplayerjumping", "disableplayerjumping", "enableteleporting", "disableteleporting",
        "enableplayermovement",
        "disableplayermovement", "enableplayerlooking", "disableplayerlooking", "enableplayerfighting",
        "disableplayerfighting", "enableplayermagic", "disableplayermagic", "cast", "addsoulgem", "removesoulgem",
        "playgroup", "loopgroup", "placeatpc", "placeatme", "placeitem", "placeitemcell", "setwaterlevel",
        "modwaterlevel", "setscale", "enablelevitation", "disablelevitation", "exprstmt", "setalarm", "forcerun",
        "clearforcerun", "hurtcollidingactor", "hurtstandingactor", "setwerewolfacrobatics", "modresistmagicka",
        "modresistfire",
        "modresistfrost", "modresistpoison", "modresistparalysis", "becomewerewolf", "undowerewolf", "turnmoonred",
        "turnmoonwhite", "gotojail", "face", "setdelete", "explodespell", "forcesneak", "clearforcesneak", "drop",
        "position", "positioncell", "changeweather", "modregion", "fadein", "fadeout", "pcexpelled",
        "pcclearexpelled", "pcjoinfaction", "setpccrimelevel", "payfine", "setmagicka", "modmagicka",
        "modcurrentmagicka", "setfatigue", "modfatigue", "modcurrentfatigue", "modstrength", "modintelligence",
        "modwillpower", "modagility", "modspeed", "modendurance", "modpersonality", "modluck", "modblock",
        "modarmorer", "modmediumarmor", "modheavyarmor", "modbluntweapon", "modlongblade", "modaxe", "modspear",
        "modathletics", "modenchant", "moddestruction", "modalteration", "modillusion", "modconjuration",
        "modmysticism", "modrestoration", "modalchemy", "modunarmored", "modsecurity", "modsneak", "modacrobatics",
        "modlightarmor", "modshortblade", "modmarksman", "modmercantile", "modspeechcraft", "modhandtohand",
        "setstrength", "setintelligence", "setwillpower", "setagility", "setspeed", "setendurance", "setpersonality",
        "setluck", "setblock", "setarmorer", "setmediumarmor", "setheavyarmor", "setbluntweapon", "setlongblade",
        "setaxe", "setspear", "setathletics", "setenchant", "setdestruction", "setalteration", "setillusion",
        "setconjuration", "setmysticism", "setrestoration", "setalchemy", "setunarmored", "setsecurity", "setsneak",
        "setacrobatics", "setlightarmor", "setshortblade", "setmarksman", "setmercantile", "setspeechcraft",
        "sethandtohand"};
    return kSupported.count(LowerAscii(command)) != 0;
}

float GameSession::ScreenFadeAlpha() const
{
    return mImpl ? std::clamp(mImpl->fadeAlpha, 0.0f, 1.0f) : 0.0f;
}

bool GameSession::IsPowerUsed(const std::string &spellId) const
{
    return mImpl != nullptr && !spellId.empty() && mImpl->usedPowers.count(LowerAscii(spellId)) != 0;
}

bool GameSession::IsExpelledFromFaction(const std::string &factionId) const
{
    return mImpl != nullptr && !factionId.empty() && mImpl->expelledFactions.count(LowerAscii(factionId)) != 0;
}

const std::set<std::string> &GameSession::UnsupportedScriptCommands() const
{
    static const std::set<std::string> kEmpty;
    return mImpl ? mImpl->unsupportedScriptCommands : kEmpty;
}

bool GameSession::SaveToSlot(int slot, std::string *error)
{
    if (slot < 0 || slot > 3)
        return Fail(error, "save slot must be 0..3");
    return Save(SaveSlotPath(slot), error);
}

bool GameSession::LoadFromSlot(int slot, std::string *error)
{
    if (slot < 0 || slot > 3)
        return Fail(error, "save slot must be 0..3");
    return Load(SaveSlotPath(slot), error);
}

bool GameSession::QuickSave(std::string *error)
{
    // Keep one previous quicksave so F5 cannot silently destroy the last good state.
    const std::string path = SaveSlotPath(0);
    std::error_code ec;
    const std::filesystem::path source = std::filesystem::u8path(path);
    if (std::filesystem::exists(source, ec))
        std::filesystem::copy_file(source, std::filesystem::u8path(path + ".bak"),
                                   std::filesystem::copy_options::overwrite_existing, ec);
    return Save(path, error);
}
bool GameSession::QuickLoad(std::string *error) { return Load(SaveSlotPath(0), error); }
int GameSession::LastLoadedSaveSchemaVersion() const
{
    return mImpl ? mImpl->lastLoadedSaveSchemaVersion : 0;
}

int GameSession::MagazineAmmo() const { return mImpl->magazineAmmo; }
int GameSession::MagazineSize() const { return mImpl->magazineSize; }
bool GameSession::IsReloading() const { return mImpl->reloading; }
float GameSession::ReloadTimer() const { return mImpl->reloadTimer; }
float GameSession::RecoilOffset() const { return mImpl->recoilOffset; }
float GameSession::HitMarkerTimer() const { return mImpl->hitMarkerTimer; }
float GameSession::MeleeCooldown() const { return mImpl->meleeCooldown; }

const std::vector<NpcSnapshot> &GameSession::Npcs() const { return mImpl->npcSnapshots; }
float GameSession::NpcAttribute(const std::string &refEditorId, int attributeIndex) const
{
    if (!mImpl || attributeIndex < 0 || attributeIndex >= kRpgAttributeCount || refEditorId.empty())
        return -1.0f;
    const std::string lower = LowerAscii(refEditorId);
    for (const NpcEntry &npc : mImpl->npcs) {
        if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower)
            return mImpl->NpcEffectiveAttribute(npc, attributeIndex);
    }
    return -1.0f;
}
bool GameSession::IsNpcDefeated(const std::string &refEditorId) const
{
    return mImpl->defeatedNpcs.count(refEditorId) != 0;
}
bool GameSession::IsPickupCollected(const std::string &refEditorId) const
{
    return mImpl->collectedPickups.count(refEditorId) != 0;
}
bool GameSession::IsContainerOpened(const std::string &refEditorId) const
{
    return mImpl->openedContainers.count(refEditorId) != 0;
}

namespace {

bool TryParseHexFormId(const std::string &text, uint32_t &outFormId)
{
    if (text.empty())
        return false;
    const char *p = text.c_str();
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        p += 2;
    else {
        // Accept plain decimal or 8-hex-digit strings; prefer decimal when digits only and no hex letters?
        // Only treat 0x... or hex strings with A-F as FormID, OR exact 8-digit hex.
        bool hasHexAlpha = false;
        for (char c : text) {
            if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))
                hasHexAlpha = true;
            else if (!std::isdigit(static_cast<unsigned char>(c)))
                return false;
        }
        if (!hasHexAlpha && text.size() != 8)
            return false;
    }
    char *end = nullptr;
    const unsigned long v = std::strtoul(p, &end, 16);
    if (end == p || *end != '\0' || v == 0)
        return false;
    outFormId = static_cast<uint32_t>(v);
    return true;
}

int ResolveSkillSlotByAvName(const std::string &avLower)
{
    if (avLower == "block") return RpgSkillBlock;
    if (avLower == "heavyarmor") return RpgSkillHeavyArmor;
    if (avLower == "lightarmor") return RpgSkillLightArmor;
    if (avLower == "marksman" || avLower == "archery") return RpgSkillMarksman;
    if (avLower == "sneak") return RpgSkillSneak;
    if (avLower == "alchemy") return RpgSkillAlchemy;
    if (avLower == "speechcraft" || avLower == "speech") return RpgSkillSpeechcraft;
    if (avLower == "alteration") return RpgSkillAlteration;
    if (avLower == "conjuration") return RpgSkillConjuration;
    if (avLower == "destruction") return RpgSkillDestruction;
    if (avLower == "illusion") return RpgSkillIllusion;
    if (avLower == "restoration") return RpgSkillRestoration;
    if (avLower == "enchanting" || avLower == "enchant") return RpgSkillEnchant;
    if (avLower == "smithing" || avLower == "armorer") return RpgSkillArmorer;
    if (avLower == "onehanded" || avLower == "longblade") return RpgSkillLongBlade;
    if (avLower == "twohanded" || avLower == "axe") return RpgSkillAxe;
    if (avLower == "lockpicking" || avLower == "security") return RpgSkillSecurity;
    return -1;
}

PexValue MakePexNull() { return PexValue{}; }
PexValue MakePexInt(int32_t v)
{
    PexValue p;
    p.type = PexValue::Type::Int;
    p.intValue = v;
    return p;
}
PexValue MakePexFloat(float v)
{
    PexValue p;
    p.type = PexValue::Type::Float;
    p.floatValue = v;
    return p;
}
PexValue MakePexBool(bool v)
{
    PexValue p;
    p.type = PexValue::Type::Bool;
    p.boolValue = v;
    return p;
}
PexValue MakePexStr(const std::string &v)
{
    PexValue p;
    p.type = PexValue::Type::String;
    p.stringValue = v;
    return p;
}
PexValue MakePexObj(const std::string &v)
{
    PexValue p;
    p.type = PexValue::Type::Object;
    p.stringValue = v;
    return p;
}

std::string PexAsKey(const PexValue &v)
{
    if (v.type == PexValue::Type::Object || v.type == PexValue::Type::String || v.type == PexValue::Type::Ident)
        return v.stringValue;
    if (v.type == PexValue::Type::Int && v.intValue != 0)
        return std::to_string(v.intValue);
    return {};
}

int PexAsInt(const PexValue &v, int fallback = 0)
{
    switch (v.type) {
    case PexValue::Type::Int: return v.intValue;
    case PexValue::Type::Float: return static_cast<int>(v.floatValue);
    case PexValue::Type::Bool: return v.boolValue ? 1 : 0;
    case PexValue::Type::String:
    case PexValue::Type::Ident: return static_cast<int>(std::strtol(v.stringValue.c_str(), nullptr, 10));
    default: return fallback;
    }
}

float PexAsFloat(const PexValue &v, float fallback = 0.0f)
{
    switch (v.type) {
    case PexValue::Type::Float: return v.floatValue;
    case PexValue::Type::Int: return static_cast<float>(v.intValue);
    case PexValue::Type::Bool: return v.boolValue ? 1.0f : 0.0f;
    case PexValue::Type::String:
    case PexValue::Type::Ident: return static_cast<float>(std::strtod(v.stringValue.c_str(), nullptr));
    default: return fallback;
    }
}

bool PexAsBool(const PexValue &v)
{
    switch (v.type) {
    case PexValue::Type::Bool: return v.boolValue;
    case PexValue::Type::Int: return v.intValue != 0;
    case PexValue::Type::Float: return v.floatValue != 0.0f;
    case PexValue::Type::Object:
    case PexValue::Type::String:
    case PexValue::Type::Ident: return !v.stringValue.empty();
    default: return false;
    }
}

} // namespace

std::string GameSession::Impl::CanonicalActorKey(const std::string &actorRef) const
{
    const std::string lower = LowerAscii(actorRef);
    if (lower.empty() || lower == "player" || lower == "playerref" || lower == "0x00000014" || lower == "0x14")
        return "player";
    if (const NpcEntry *npc = FindNpcByAnyKey(actorRef))
        return LowerAscii(!npc->refEditorId.empty() ? npc->refEditorId : npc->baseEditorId);
    return lower;
}

const EsmObject *GameSession::Impl::FindEsmObjectByKey(const std::string &key) const
{
    if (world == nullptr || key.empty())
        return nullptr;
    if (const EsmObject *byId = world->esm.FindObjectByEditorId(key))
        return byId;
    uint32_t formId = 0;
    if (TryParseHexFormId(key, formId))
        return world->esm.FindObject(formId);
    return nullptr;
}

NpcEntry *GameSession::Impl::FindNpcByAnyKey(const std::string &key)
{
    if (key.empty())
        return nullptr;
    const std::string lower = LowerAscii(key);
    for (NpcEntry &npc : npcs) {
        if (LowerAscii(npc.refEditorId) == lower || LowerAscii(npc.baseEditorId) == lower ||
            LowerAscii(npc.name) == lower)
            return &npc;
    }
    uint32_t formId = 0;
    if (world != nullptr && TryParseHexFormId(key, formId)) {
        if (const EsmRef *ref = world->esm.FindRef(formId)) {
            const std::string rLower = LowerAscii(ref->editorId);
            for (NpcEntry &npc : npcs) {
                if (LowerAscii(npc.refEditorId) == rLower)
                    return &npc;
            }
        }
    }
    return nullptr;
}

const NpcEntry *GameSession::Impl::FindNpcByAnyKey(const std::string &key) const
{
    return const_cast<GameSession::Impl *>(this)->FindNpcByAnyKey(key);
}

float GameSession::Impl::ReadActorValue(const std::string &actorRef, const std::string &avName, bool baseOnly) const
{
    const std::string key = CanonicalActorKey(actorRef);
    const std::string av = LowerAscii(avName);
    if (key == "player") {
        if (av == "health") return baseOnly ? stats.maxHealth : stats.health;
        if (av == "magicka") return baseOnly ? stats.maxMagicka : stats.magicka;
        if (av == "stamina" || av == "fatigue") return baseOnly ? stats.maxStamina : stats.stamina;
        if (av == "carryweight") {
            const auto it = actorScriptStates.find(key);
            if (it != actorScriptStates.end()) {
                const auto fit = it->second.customAvs.find("carryweight");
                if (fit != it->second.customAvs.end())
                    return fit->second;
            }
            return owner != nullptr ? owner->MaxEncumbrance() : 300.0f;
        }
        if (av == "inventoryweight") return owner != nullptr ? owner->CurrentWeight() : 0.0f;
        if (const int skill = ResolveSkillSlotByAvName(av); skill >= 0 && skill < kRpgSkillCount)
            return rpgRules ? (baseOnly ? rpg.skills[skill] : RpgSystem::EffectiveSkill(rpg, skill)) : 25.0f;
        if (av == "magicresist" || av == "resistmagic") return rpg.baseEffectMagnitude[RpgEffect::ResistMagicka];
        if (av == "fireresist" || av == "resistfire") return rpg.baseEffectMagnitude[RpgEffect::ResistFire];
        if (av == "frostresist" || av == "resistfrost") return rpg.baseEffectMagnitude[RpgEffect::ResistFrost];
        if (av == "poisonresist" || av == "resistpoison") return rpg.baseEffectMagnitude[RpgEffect::ResistPoison];
        if (av == "shockresist" || av == "resistshock") return rpg.baseEffectMagnitude[RpgEffect::ResistShock];
    } else if (const NpcEntry *npc = FindNpcByAnyKey(actorRef)) {
        if (av == "health") return baseOnly ? npc->maxHealth : npc->health;
        if (av == "magicka") return baseOnly ? npc->maxMagicka : npc->magicka;
        if (av == "stamina" || av == "fatigue") return baseOnly ? npc->maxFatigue : npc->fatigue;
        if (av == "damageresist") return npc->armorRating;
        if (av == "magicresist") return npc->resist.magicka;
        if (av == "fireresist") return npc->resist.fire;
        if (av == "frostresist") return npc->resist.frost;
        if (av == "poisonresist") return npc->resist.poison;
    }

    const auto ait = actorScriptStates.find(key);
    if (ait != actorScriptStates.end()) {
        const auto &m = baseOnly ? ait->second.customBaseAvs : ait->second.customAvs;
        if (const auto vit = m.find(av); vit != m.end())
            return vit->second;
    }
    if (av == "speedmult") return 100.0f;
    if (av == "attackdamagemult") return 1.0f;
    return 0.0f;
}

void GameSession::Impl::WriteActorValue(const std::string &actorRef, const std::string &avName, float value, bool isMod,
                                        bool setBase)
{
    const std::string key = CanonicalActorKey(actorRef);
    const std::string av = LowerAscii(avName);
    if (key == "player") {
        if (av == "health") {
            if (setBase)
                stats.maxHealth = std::max(1.0f, value);
            if (isMod && owner != nullptr)
                owner->ModifyHealth(value);
            else if (!isMod) {
                stats.health = std::clamp(value, 0.0f, stats.maxHealth);
                if (stats.health <= 0.0f)
                    stats.dead = true;
            }
            return;
        }
        if (av == "magicka") {
            if (setBase)
                stats.maxMagicka = std::max(0.0f, value);
            stats.magicka = std::clamp(isMod ? stats.magicka + value : value, 0.0f, stats.maxMagicka);
            return;
        }
        if (av == "stamina" || av == "fatigue") {
            if (setBase)
                stats.maxStamina = std::max(0.0f, value);
            stats.stamina = std::clamp(isMod ? stats.stamina + value : value, 0.0f, stats.maxStamina);
            return;
        }
        if (const int skill = ResolveSkillSlotByAvName(av); skill >= 0 && skill < kRpgSkillCount) {
            rpg.skills[skill] = std::clamp(isMod ? rpg.skills[skill] + value : value, 0.0f, 100.0f);
            return;
        }
    } else if (NpcEntry *npc = FindNpcByAnyKey(actorRef)) {
        if (av == "health") {
            if (setBase)
                npc->maxHealth = std::max(1.0f, value);
            const float next = isMod ? npc->health + value : value;
            if (isMod && value < 0.0f) {
                for (size_t idx = 0; idx < npcs.size(); ++idx) {
                    if (&npcs[idx] == npc) {
                        DamageNpc(idx, -value, Vec3{});
                        return;
                    }
                }
            }
            npc->health = std::clamp(next, 0.0f, npc->maxHealth);
            if (npc->health <= 0.0f)
                npc->alive = false;
            SyncNpcSnapshots();
            return;
        }
        if (av == "magicka") {
            if (setBase)
                npc->maxMagicka = std::max(0.0f, value);
            npc->magicka = std::clamp(isMod ? npc->magicka + value : value, 0.0f, std::max(npc->maxMagicka, value));
            return;
        }
        if (av == "stamina" || av == "fatigue") {
            if (setBase)
                npc->maxFatigue = std::max(0.0f, value);
            npc->fatigue = std::clamp(isMod ? npc->fatigue + value : value, 0.0f, std::max(npc->maxFatigue, value));
            return;
        }
        if (av == "damageresist") {
            npc->armorRating = isMod ? npc->armorRating + value : value;
            return;
        }
    }

    ActorScriptState &st = actorScriptStates[key];
    const float baseDefault = (av == "speedmult") ? 100.0f : (av == "attackdamagemult" ? 1.0f : 0.0f);
    if (setBase) {
        st.customBaseAvs[av] = value;
        st.customAvs[av] = value;
    } else if (isMod) {
        const float cur = st.customAvs.count(av) ? st.customAvs[av] : baseDefault;
        st.customAvs[av] = cur + value;
    } else {
        st.customAvs[av] = value;
        if (st.customBaseAvs.find(av) == st.customBaseAvs.end())
            st.customBaseAvs[av] = value;
    }
}

PexVm &GameSession::Impl::EnsurePersistentPexVm()
{
    if (!persistentPexVm) {
        persistentPexVm = std::make_unique<PexVm>();
        if (owner != nullptr)
            persistentPexVm->SetHost(MakeGameSessionPexHost(*owner));
    }
    return *persistentPexVm;
}

PexValue GameSession::Impl::DispatchPapyrusNative(const std::string &scriptName, const std::string &methodName,
                                                  const PexValue &selfEval, const std::vector<PexValue> &args)
{
    const std::string s = LowerAscii(scriptName);
    const std::string m = LowerAscii(methodName);
    const std::string selfKey = PexAsKey(selfEval);
    const std::string selfLower = LowerAscii(selfKey);
    const bool selfIsPlayer =
        selfLower.empty() || selfLower == "player" || selfLower == "playerref" || selfLower == "0x00000014";
    auto argK = [&](size_t i) -> std::string { return i < args.size() ? PexAsKey(args[i]) : std::string(); };
    auto argI = [&](size_t i, int fb = 0) -> int { return i < args.size() ? PexAsInt(args[i], fb) : fb; };
    auto argF = [&](size_t i, float fb = 0.0f) -> float { return i < args.size() ? PexAsFloat(args[i], fb) : fb; };
    auto argB = [&](size_t i) -> bool { return i < args.size() && PexAsBool(args[i]); };

    // 1. Utility world/time natives (pure helpers already handled in PexVm::cpp).
    if (s == "utility") {
        if (m == "isinmenumode")
            return MakePexBool(chargenMenu != ChargenMenu::None || uiMenuOpen || dialogue.active || modalMessageOpen);
        if (m == "getcurrentgametime")
            return MakePexFloat(static_cast<float>(gameDay) + gameHour / 24.0f);
        if (m == "getcurrentrealtime")
            return MakePexFloat(static_cast<float>(scriptSecondsPassed));
        if (m == "waitgametime") {
            if (owner != nullptr)
                owner->AdvanceGameHours(std::max(0.0f, argF(0)));
            return MakePexNull();
        }
        if (m == "gametimetostring") {
            const float dayFrac = std::clamp(argF(0), 0.0f, 10000.0f);
            const int totalMins = static_cast<int>(dayFrac * 24.0f * 60.0f);
            const int hh = (totalMins / 60) % 24;
            const int mm = totalMins % 60;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
            return MakePexStr(buf);
        }
    }

    // 2. Game global natives.
    if (s == "game") {
        if (m == "getplayer")
            return MakePexObj("Player");
        if (m == "getform" || m == "getformfromfile") {
            const uint32_t formId = static_cast<uint32_t>(argI(0));
            if (formId == 0x14u)
                return MakePexObj("Player");
            if (world != nullptr) {
                if (const EsmObject *obj = world->esm.FindObject(formId))
                    return MakePexObj(!obj->editorId.empty() ? obj->editorId : argK(0));
            }
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%08x", formId);
            return MakePexObj(formId != 0 ? std::string(buf) : std::string());
        }
        if (m == "getgamesettingfloat" || m == "getgamesettingint" || m == "getgamesettingstring") {
            if (world != nullptr) {
                if (const EsmObject *gmst = world->esm.FindObjectByEditorId(argK(0))) {
                    if (m == "getgamesettingfloat")
                        return MakePexFloat(gmst->gameSetting.floatValue);
                    if (m == "getgamesettingint")
                        return MakePexInt(gmst->gameSetting.intValue);
                    return MakePexStr(gmst->gameSetting.stringValue);
                }
            }
            return m == "getgamesettingstring" ? MakePexStr("") : MakePexInt(0);
        }
        if (m == "incrementstat") {
            const std::string stat = LowerAscii(argK(0));
            const int delta = argI(1, 1);
            if (!stat.empty())
                gameStats[stat] += delta;
            return MakePexNull();
        }
        if (m == "querystat")
            return MakePexInt(gameStats[LowerAscii(argK(0))]);
        if (m == "enablefasttravel") { fastTravelEnabled = args.empty() || argB(0); return MakePexNull(); }
        if (m == "isfasttravelenabled") return MakePexBool(fastTravelEnabled);
        if (m == "forcefirstperson") { firstPersonForced = true; return MakePexNull(); }
        if (m == "forcethirdperson") { firstPersonForced = false; return MakePexNull(); }
        if (m == "disableplayercontrols") { playerControlsDisabled = true; return MakePexNull(); }
        if (m == "enableplayercontrols") { playerControlsDisabled = false; return MakePexNull(); }
        if (m == "isplayercontrolsdisabled") return MakePexBool(playerControlsDisabled);
        if (m == "getrealhourspassed") return MakePexFloat(static_cast<float>(scriptSecondsPassed / 3600.0));
        if (m == "advanceskill" && owner != nullptr) {
            owner->AddXp(static_cast<int>(std::max(1.0f, argF(1, 10.0f))));
            return MakePexNull();
        }
        if ((m == "rewardplayerxp" || m == "addachievement" || m == "shakecamera" || m == "fadeoutgame") &&
            owner != nullptr) {
            if (m == "rewardplayerxp")
                owner->AddXp(argI(0, 0));
            return MakePexNull();
        }
    }

    // 3. GlobalVariable.
    if (s == "globalvariable" || m == "getvalue" || m == "setvalue" || m == "getvalueint" || m == "setvalueint" ||
        m == "mod") {
        if (m == "getvalue") return MakePexFloat(owner != nullptr ? owner->GetGlobalValue(selfKey) : 0.0f);
        if (m == "getvalueint") return MakePexInt(owner != nullptr ? static_cast<int>(owner->GetGlobalValue(selfKey)) : 0);
        if (m == "setvalue" || m == "setvalueint") {
            if (owner != nullptr)
                owner->SetGlobalValue(selfKey, argF(0));
            return MakePexNull();
        }
        if (m == "mod" && owner != nullptr) {
            const float next = owner->GetGlobalValue(selfKey) + argF(0);
            owner->SetGlobalValue(selfKey, next);
            return MakePexFloat(next);
        }
    }

    // 4. Quest methods (works regardless of whether scriptName is Quest or empty).
    if (s == "quest" || m == "setstage" || m == "setcurrentstageid" || m == "getstage" || m == "getcurrentstageid" ||
        m == "getstagedone" || m == "completequest" || m == "setobjectivedisplayed" || m == "isobjectivedisplayed" ||
        m == "setobjectivecompleted" || m == "isobjectivecompleted" || m == "setobjectivefailed" ||
        m == "isobjectivefailed" || m == "completeallobjectives" || m == "isrunning" || m == "iscompleted" ||
        m == "isstarting" || m == "isstopping" || m == "isstopped" || m == "isactive" || m == "setactive" ||
        m == "getalias" || m == "getaliasbyname" || m == "start" || m == "stop" || m == "reset") {
        if (s == "scene") {
            if ((m == "start" || m == "forcestart") && owner != nullptr)
                return MakePexBool(owner->StartScene(selfKey));
            if (m == "stop" && owner != nullptr)
                return MakePexBool(owner->StopScene(selfKey));
        } else {
            QuestRuntimeState &qs = questStates[selfLower];
            if (m == "setstage" || m == "setcurrentstageid") {
                const int st = argI(0, 0);
                if (owner != nullptr)
                    owner->SetQuestStage(selfKey, st);
                return MakePexBool(true);
            }
            if (m == "getstage" || m == "getcurrentstageid")
                return MakePexInt(owner != nullptr ? owner->GetQuestStage(selfKey) : qs.currentStage);
            if (m == "getstagedone")
                return MakePexBool(owner != nullptr ? owner->IsQuestStageDone(selfKey, argI(0, 0))
                                                    : (qs.completedStages.count(argI(0, 0)) != 0u));
            if (m == "start") { qs.running = true; return MakePexBool(true); }
            if (m == "stop") { qs.running = false; return MakePexNull(); }
            if (m == "reset") {
                qs.currentStage = 0;
                qs.completed = false;
                qs.completedStages.clear();
                qs.objectives.clear();
                return MakePexNull();
            }
            if (m == "completequest") { qs.completed = true; qs.running = false; return MakePexNull(); }
            if (m == "isrunning") return MakePexBool(qs.running);
            if (m == "isstopped") return MakePexBool(!qs.running);
            if (m == "isstarting" || m == "isstopping") return MakePexBool(false);
            if (m == "iscompleted") return MakePexBool(qs.completed);
            if (m == "isactive") return MakePexBool(qs.active);
            if (m == "setactive") { qs.active = args.empty() || argB(0); return MakePexNull(); }
            if (m == "setobjectivedisplayed") {
                qs.objectives[argI(0, 0)].displayed = args.size() < 2 || argB(1);
                return MakePexNull();
            }
            if (m == "isobjectivedisplayed") return MakePexBool(qs.objectives[argI(0, 0)].displayed);
            if (m == "setobjectivecompleted") {
                qs.objectives[argI(0, 0)].completed = args.size() < 2 || argB(1);
                return MakePexNull();
            }
            if (m == "isobjectivecompleted") return MakePexBool(qs.objectives[argI(0, 0)].completed);
            if (m == "setobjectivefailed") {
                qs.objectives[argI(0, 0)].failed = args.size() < 2 || argB(1);
                return MakePexNull();
            }
            if (m == "isobjectivefailed") return MakePexBool(qs.objectives[argI(0, 0)].failed);
            if (m == "completeallobjectives") {
                for (auto &kv : qs.objectives)
                    kv.second.completed = true;
                return MakePexNull();
            }
            if (m == "getalias" || m == "getaliasbyname") {
                return MakePexObj(selfKey + "::alias::" + argK(0));
            }
        }
    }

    // 5. ReferenceAlias / Alias methods (`questKey::alias::aliasId` or standalone alias ref).
    if (s == "referencealias" || s == "alias" || m == "getreference" || m == "getactorreference" || m == "forcerefto" ||
        m == "clear") {
        auto sep = selfLower.find("::alias::");
        std::string qKey = sep != std::string::npos ? selfLower.substr(0, sep) : std::string("_global");
        std::string aKey = sep != std::string::npos ? selfLower.substr(sep + 9) : selfLower;
        QuestRuntimeState &qs = questStates[qKey];
        if (m == "getreference" || m == "getactorreference") {
            const auto it = qs.aliases.find(aKey);
            return it != qs.aliases.end() ? MakePexObj(it->second) : MakePexNull();
        }
        if (m == "forcerefto") {
            qs.aliases[aKey] = argK(0);
            return MakePexNull();
        }
        if (m == "clear") {
            qs.aliases.erase(aKey);
            return MakePexNull();
        }
    }

    // 6. Scene methods.
    if (s == "scene" || m == "isplaying") {
        if (m == "start" || m == "forcestart")
            return MakePexBool(owner != nullptr && owner->StartScene(selfKey));
        if (m == "stop")
            return MakePexBool(owner != nullptr && owner->StopScene(selfKey));
        if (m == "isplaying") {
            return MakePexBool(owner != nullptr &&
                               (selfLower.empty() ? owner->IsSceneActive() : owner->IsSceneActive(selfKey)));
        }
    }

    // 7. Form methods.
    if (s == "form" || m == "getformid" || m == "getname" || m == "getgoldvalue" || m == "getweight" ||
        m == "haskeyword" || m == "haskeywordstring" || m == "isplayable") {
        const EsmObject *obj = FindEsmObjectByKey(selfKey);
        if (m == "getformid") {
            if (selfIsPlayer) return MakePexInt(0x14);
            if (obj != nullptr) return MakePexInt(static_cast<int32_t>(obj->formId));
            uint32_t fid = 0;
            return MakePexInt(TryParseHexFormId(selfKey, fid) ? static_cast<int32_t>(fid) : 0);
        }
        if (m == "getname") {
            if (selfIsPlayer) return MakePexStr("Player");
            if (obj != nullptr) return MakePexStr(!obj->fullName.empty() ? obj->fullName : obj->editorId);
            if (const NpcEntry *npc = FindNpcByAnyKey(selfKey))
                return MakePexStr(!npc->name.empty() ? npc->name : npc->refEditorId);
            return MakePexStr(selfKey);
        }
        if (m == "getgoldvalue") return MakePexInt(obj != nullptr ? obj->item.value : 0);
        if (m == "getweight") return MakePexFloat(obj != nullptr ? obj->item.weight : 0.0f);
        if (m == "isplayable") return MakePexBool(obj != nullptr);
        if (m == "haskeyword" || m == "haskeywordstring") {
            if (obj != nullptr && world != nullptr) {
                const std::string needle = LowerAscii(argK(0));
                auto matchKw = [&](uint32_t kwFid) -> bool {
                    if (const EsmObject *kw = world->esm.FindObject(kwFid))
                        return LowerAscii(kw->editorId) == needle || LowerAscii(kw->fullName) == needle;
                    return false;
                };
                for (uint32_t kwFid : obj->packIn.keywords)
                    if (matchKw(kwFid)) return MakePexBool(true);
                for (uint32_t kwFid : obj->spaceship.flkw)
                    if (matchKw(kwFid)) return MakePexBool(true);
            }
            return MakePexBool(false);
        }
    }

    // 8. Actor methods (AVs, spells, equip, combat, factions).
    if (s == "actor" || m == "getactorvalue" || m == "getav" || m == "getbaseactorvalue" || m == "getbaseav" ||
        m == "getactorvaluepercentage" || m == "getavpercentage" || m == "modactorvalue" || m == "modav" ||
        m == "setactorvalue" || m == "setav" || m == "damageactorvalue" || m == "damageav" ||
        m == "restoreactorvalue" || m == "restoreav" || m == "forceactorvalue" || m == "forceav" ||
        m == "addspell" || m == "removespell" || m == "hasspell" || m == "equipitem" || m == "unequipitem" ||
        m == "unequipall" || m == "isequipped" || m == "kill" || m == "resurrect" || m == "isdead" ||
        m == "isunconscious" || m == "isincombat" || m == "startcombat" || m == "stopcombat" || m == "setalert" ||
        m == "isalerted" || m == "issneaking" || m == "setghost" || m == "isghost" || m == "getlevel" ||
        m == "addtofaction" || m == "removefromfaction" || m == "isinfaction" || m == "getfactionrank" ||
        m == "setfactionrank" || m == "setrelationshiprank" || m == "getrelationshiprank" || m == "setrestrained" ||
        m == "isweapondrawn" || m == "drawweapon") {
        const std::string actorKey = CanonicalActorKey(selfKey);
        if (m == "getactorvalue" || m == "getav")
            return MakePexFloat(ReadActorValue(selfKey, argK(0), false));
        if (m == "getbaseactorvalue" || m == "getbaseav")
            return MakePexFloat(ReadActorValue(selfKey, argK(0), true));
        if (m == "getactorvaluepercentage" || m == "getavpercentage") {
            const float cur = ReadActorValue(selfKey, argK(0), false);
            const float base = std::max(1e-5f, ReadActorValue(selfKey, argK(0), true));
            return MakePexFloat(std::clamp(cur / base, 0.0f, 1.0f));
        }
        if (m == "modactorvalue" || m == "modav") {
            WriteActorValue(selfKey, argK(0), argF(1), true, false);
            return MakePexNull();
        }
        if (m == "setactorvalue" || m == "setav") {
            WriteActorValue(selfKey, argK(0), argF(1), false, true);
            return MakePexNull();
        }
        if (m == "forceactorvalue" || m == "forceav") {
            WriteActorValue(selfKey, argK(0), argF(1), false, false);
            return MakePexNull();
        }
        if (m == "damageactorvalue" || m == "damageav") {
            WriteActorValue(selfKey, argK(0), -std::abs(argF(1)), true, false);
            return MakePexNull();
        }
        if (m == "restoreactorvalue" || m == "restoreav") {
            WriteActorValue(selfKey, argK(0), std::abs(argF(1)), true, false);
            return MakePexNull();
        }
        if (m == "addspell") {
            if (selfIsPlayer && owner != nullptr)
                return MakePexBool(owner->LearnSpell(argK(0)));
            if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                npc->attackSpells.push_back(argK(0));
                return MakePexBool(true);
            }
            return MakePexBool(false);
        }
        if (m == "removespell") {
            const std::string spLower = LowerAscii(argK(0));
            if (selfIsPlayer) {
                auto it = std::find_if(learnedSpells.begin(), learnedSpells.end(),
                                       [&](const std::string &x) { return LowerAscii(x) == spLower; });
                if (it != learnedSpells.end()) {
                    learnedSpells.erase(it);
                    return MakePexBool(true);
                }
            } else if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                auto it = std::find_if(npc->attackSpells.begin(), npc->attackSpells.end(),
                                       [&](const std::string &x) { return LowerAscii(x) == spLower; });
                if (it != npc->attackSpells.end()) {
                    npc->attackSpells.erase(it);
                    return MakePexBool(true);
                }
            }
            return MakePexBool(false);
        }
        if (m == "hasspell") {
            const std::string spLower = LowerAscii(argK(0));
            if (selfIsPlayer) {
                for (const std::string &x : learnedSpells)
                    if (LowerAscii(x) == spLower) return MakePexBool(true);
                return MakePexBool(false);
            }
            if (const NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                for (const std::string &x : npc->attackSpells)
                    if (LowerAscii(x) == spLower) return MakePexBool(true);
            }
            return MakePexBool(false);
        }
        if (m == "equipitem" && selfIsPlayer && owner != nullptr) {
            return MakePexBool(owner->Equip(argK(0)));
        }
        if (m == "unequipitem" && selfIsPlayer && owner != nullptr) {
            const std::string slot = owner->EquipSlotForItem(argK(0));
            return MakePexBool(!slot.empty() && owner->Unequip(slot));
        }
        if (m == "unequipall" && selfIsPlayer && owner != nullptr) {
            equipment.clear();
            return MakePexNull();
        }
        if (m == "isequipped" && selfIsPlayer) {
            const std::string needle = LowerAscii(argK(0));
            for (const auto &kv : equipment)
                if (LowerAscii(kv.second) == needle) return MakePexBool(true);
            return MakePexBool(false);
        }
        if (m == "kill") {
            if (selfIsPlayer) {
                stats.health = 0.0f;
                stats.dead = true;
            } else if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                npc->health = 0.0f;
                npc->alive = false;
                if (!npc->refEditorId.empty())
                    defeatedNpcs.insert(npc->refEditorId);
                SyncNpcSnapshots();
            }
            return MakePexNull();
        }
        if (m == "resurrect") {
            if (selfIsPlayer) {
                stats.dead = false;
                stats.health = stats.maxHealth;
            } else if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                npc->alive = true;
                npc->health = npc->maxHealth;
                defeatedNpcs.erase(npc->refEditorId);
                SyncNpcSnapshots();
            }
            return MakePexNull();
        }
        if (m == "isdead") {
            if (selfIsPlayer) return MakePexBool(stats.dead);
            if (const NpcEntry *npc = FindNpcByAnyKey(selfKey)) return MakePexBool(!npc->alive);
            return MakePexBool(false);
        }
        if (m == "startcombat") {
            if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                npc->hostile = true;
                SyncNpcSnapshots();
            }
            actorScriptStates[actorKey].combatTarget = argK(0);
            return MakePexNull();
        }
        if (m == "stopcombat") {
            if (NpcEntry *npc = FindNpcByAnyKey(selfKey)) {
                npc->hostile = false;
                SyncNpcSnapshots();
            }
            actorScriptStates[actorKey].combatTarget.clear();
            return MakePexNull();
        }
        if (m == "isincombat") {
            if (const NpcEntry *npc = FindNpcByAnyKey(selfKey))
                return MakePexBool(npc->hostile || !actorScriptStates[actorKey].combatTarget.empty());
            return MakePexBool(!actorScriptStates[actorKey].combatTarget.empty());
        }
        if (m == "issneaking") return MakePexBool(selfIsPlayer ? sneaking : false);
        if (m == "setalert") { actorScriptStates[actorKey].alerted = args.empty() || argB(0); return MakePexNull(); }
        if (m == "isalerted") return MakePexBool(actorScriptStates[actorKey].alerted);
        if (m == "setghost") { actorScriptStates[actorKey].ghost = args.empty() || argB(0); return MakePexNull(); }
        if (m == "isghost") return MakePexBool(actorScriptStates[actorKey].ghost);
        if (m == "isunconscious") return MakePexBool(actorScriptStates[actorKey].unconscious);
        if (m == "setrestrained") { actorScriptStates[actorKey].restrained = args.empty() || argB(0); return MakePexNull(); }
        if (m == "isweapondrawn") return MakePexBool(actorScriptStates[actorKey].weaponDrawn);
        if (m == "drawweapon") { actorScriptStates[actorKey].weaponDrawn = true; return MakePexNull(); }
        if (m == "getlevel") {
            if (selfIsPlayer) return MakePexInt(stats.level);
            if (const NpcEntry *npc = FindNpcByAnyKey(selfKey)) return MakePexInt(npc->level);
            return MakePexInt(1);
        }
        if (m == "addtofaction") {
            actorScriptStates[actorKey].factions[LowerAscii(argK(0))] = 0;
            return MakePexBool(true);
        }
        if (m == "removefromfaction") {
            actorScriptStates[actorKey].factions.erase(LowerAscii(argK(0)));
            return MakePexNull();
        }
        if (m == "isinfaction")
            return MakePexBool(actorScriptStates[actorKey].factions.count(LowerAscii(argK(0))) != 0u);
        if (m == "getfactionrank") {
            const auto &f = actorScriptStates[actorKey].factions;
            const auto fit = f.find(LowerAscii(argK(0)));
            return MakePexInt(fit == f.end() ? -1 : fit->second);
        }
        if (m == "setfactionrank") {
            actorScriptStates[actorKey].factions[LowerAscii(argK(0))] = argI(1, 0);
            return MakePexNull();
        }
        if (m == "setrelationshiprank") {
            actorScriptStates[actorKey].relationships[LowerAscii(argK(0))] = argI(1, 0);
            return MakePexNull();
        }
        if (m == "getrelationshiprank") {
            const auto &r = actorScriptStates[actorKey].relationships;
            const auto rit = r.find(LowerAscii(argK(0)));
            return MakePexInt(rit == r.end() ? 0 : rit->second);
        }
    }

    // 9. ObjectReference methods (inventory, enable/disable, lock/unlock, open, move, transform).
    if (s == "objectreference" || m == "additem" || m == "removeitem" || m == "getitemcount" || m == "enable" ||
        m == "disable" || m == "isenabled" || m == "isdisabled" || m == "lock" || m == "unlock" || m == "islocked" ||
        m == "setopen" || m == "isopen" || m == "activate" || m == "moveto" || m == "setposition" ||
        m == "getpositionx" || m == "getpositiony" || m == "getpositionz" || m == "getdistance" || m == "setscale" ||
        m == "getscale" || m == "getparentcell" || m == "isinitinterior" || m == "isininterior" || m == "placeatme") {
        if (m == "additem") {
            const std::string item = argK(0);
            const int cnt = argI(1, 1);
            if (selfIsPlayer && owner != nullptr)
                return MakePexBool(owner->AddItem(item, cnt));
            containerContents[selfLower][item] += std::max(0, cnt);
            return MakePexBool(true);
        }
        if (m == "removeitem") {
            const std::string item = argK(0);
            const int cnt = argI(1, 1);
            if (selfIsPlayer && owner != nullptr)
                return MakePexBool(owner->RemoveItem(item, cnt));
            auto &cont = containerContents[selfLower];
            auto it = cont.find(item);
            if (it == cont.end() || it->second < cnt)
                return MakePexBool(false);
            it->second -= cnt;
            if (it->second <= 0)
                cont.erase(it);
            return MakePexBool(true);
        }
        if (m == "getitemcount") {
            const std::string item = argK(0);
            if (selfIsPlayer && owner != nullptr)
                return MakePexInt(owner->ItemCount(item));
            const auto cit = containerContents.find(selfLower);
            if (cit == containerContents.end())
                return MakePexInt(0);
            const auto it = cit->second.find(item);
            return MakePexInt(it == cit->second.end() ? 0 : it->second);
        }
        if (m == "enable") {
            disabledRefs.erase(selfKey);
            ExecuteScriptCommand(selfKey, selfKey, "enable", {});
            return MakePexNull();
        }
        if (m == "disable") {
            disabledRefs.insert(selfKey);
            ExecuteScriptCommand(selfKey, selfKey, "disable", {});
            return MakePexNull();
        }
        if (m == "isdisabled") return MakePexBool(owner != nullptr && owner->IsRefDisabled(selfKey));
        if (m == "isenabled") return MakePexBool(owner == nullptr || !owner->IsRefDisabled(selfKey));
        if (m == "lock") {
            unlockedRefs.erase(selfKey);
            lockedRefs.insert(selfKey);
            return MakePexNull();
        }
        if (m == "unlock") {
            lockedRefs.erase(selfKey);
            unlockedRefs.insert(selfKey);
            return MakePexNull();
        }
        if (m == "islocked") return MakePexBool(lockedRefs.count(selfKey) != 0u && unlockedRefs.count(selfKey) == 0u);
        if (m == "setopen") {
            SetDoorOpen(selfKey, args.empty() || argB(0), false);
            return MakePexNull();
        }
        if (m == "isopen") return MakePexBool(openedDoors.count(selfKey) != 0u);
        auto resolveRefPos = [&](const std::string &refKey, Vec3 &outPos) -> bool {
            const std::string low = LowerAscii(refKey);
            if (low.empty() || low == "player" || low == "playerref" || low == "0x00000014") {
                if (owner != nullptr) {
                    outPos = owner->PlayerPosition();
                    return true;
                }
                return false;
            }
            if (const NpcEntry *npc = FindNpcByAnyKey(refKey)) {
                outPos = NpcPosition(*npc);
                return true;
            }
            if (world != nullptr) {
                for (const GameInstance &inst : world->cell.instances) {
                    if (LowerAscii(inst.refEditorId) == low) {
                        outPos = inst.position;
                        return true;
                    }
                }
            }
            return false;
        };
        auto applyRefPos = [&](const std::string &refKey, const Vec3 &pos) {
            const std::string low = LowerAscii(refKey);
            if (low.empty() || low == "player" || low == "playerref" || low == "0x00000014") {
                if (owner != nullptr)
                    owner->SetPlayerPosition(pos);
                return;
            }
            if (NpcEntry *npc = FindNpcByAnyKey(refKey)) {
                if (world != nullptr && npc->instanceIndex < world->cell.instances.size())
                    world->cell.instances[npc->instanceIndex].position = pos;
                SyncNpcSnapshots();
                return;
            }
            if (world != nullptr) {
                for (GameInstance &inst : world->cell.instances) {
                    if (LowerAscii(inst.refEditorId) == low) {
                        inst.position = pos;
                        break;
                    }
                }
            }
        };
        if (m == "moveto" && !args.empty()) {
            Vec3 dst{};
            if (resolveRefPos(argK(0), dst)) {
                dst.x += argF(1, 0.0f) * kNifGameUnitToMeters;
                dst.y += argF(3, 0.0f) * kNifGameUnitToMeters;
                dst.z -= argF(2, 0.0f) * kNifGameUnitToMeters;
                applyRefPos(selfKey, dst);
            }
            return MakePexNull();
        }
        if (m == "getdistance") {
            Vec3 a{}, b{};
            if (resolveRefPos(selfKey, a) && resolveRefPos(argK(0), b))
                return MakePexFloat(Length(Sub(a, b)) / kNifGameUnitToMeters);
            return MakePexFloat(0.0f);
        }
        if (m == "activate") {
            if (owner != nullptr)
                owner->Interact();
            return MakePexBool(true);
        }
        if (m == "setposition" && args.size() >= 3) {
            const Vec3 pos{argF(0) * kNifGameUnitToMeters, argF(2) * kNifGameUnitToMeters,
                           -argF(1) * kNifGameUnitToMeters};
            applyRefPos(selfKey, pos);
            return MakePexNull();
        }
        if (m == "getpositionx" || m == "getpositiony" || m == "getpositionz") {
            Vec3 pos{};
            (void)resolveRefPos(selfKey, pos);
            // Engine Y-up meters -> Bethesda Z-up units (~100u/m): gx=x*100, gy=-z*100, gz=y*100.
            if (m == "getpositionx") return MakePexFloat(pos.x / kNifGameUnitToMeters);
            if (m == "getpositiony") return MakePexFloat(-pos.z / kNifGameUnitToMeters);
            return MakePexFloat(pos.y / kNifGameUnitToMeters);
        }
        if (m == "getparentcell") return MakePexObj(cellEditorId);
        if (m == "isininterior") return MakePexBool(world != nullptr && !world->cell.exterior);
        if (m == "setscale") {
            ExecuteScriptCommand(selfKey, selfKey, "setscale", {std::to_string(argF(0, 1.0f))});
            return MakePexNull();
        }
        if (m == "getscale") {
            if (selfIsPlayer) return MakePexFloat(playerScale);
            if (world != nullptr) {
                for (const GameInstance &inst : world->cell.instances)
                    if (LowerAscii(inst.refEditorId) == selfLower) return MakePexFloat(inst.scale);
            }
            return MakePexFloat(1.0f);
        }
        if (m == "placeatme") {
            ExecuteScriptCommand(selfKey, selfKey, "placeatme",
                                 {argK(0), std::to_string(std::max(1, argI(1, 1))), "128", "0"});
            return MakePexObj(argK(0));
        }
    }

    return MakePexNull();
}

PexHost MakeGameSessionPexHost(GameSession &session)
{
    PexHost host;
    host.showMessage = [&session](const std::string &message) { session.ShowMessage(message); };
    host.trace = [](const std::string &) {};
    host.resolveScript = [&session](const std::string &name, PexScript &out) {
        return session.LoadPexScript(name, out, nullptr);
    };
    host.setStage = [&session](const std::string &id, int stage) { session.SetQuestStage(id, stage); };
    host.getStage = [&session](const std::string &id) { return session.GetQuestStage(id); };
    host.getStageDone = [&session](const std::string &id, int stage) { return session.IsQuestStageDone(id, stage); };
    host.addItem = [&session](const std::string &id, int count) { return session.AddItem(id, count); };
    host.removeItem = [&session](const std::string &id, int count) { return session.RemoveItem(id, count); };
    host.getItemCount = [&session](const std::string &id) { return session.ItemCount(id); };
    host.modActorValue = [&session](const std::string &actorValue, float delta) {
        session.ModActorValue("Player", actorValue, delta);
    };
    host.getActorValue = [&session](const std::string &actorValue) -> float {
        return session.GetActorValue("Player", actorValue);
    };
    host.callNative = [&session](const std::string &scriptName, const std::string &methodName,
                                 const PexValue &selfEval, const std::vector<PexValue> &args) -> PexValue {
        return session.mImpl->DispatchPapyrusNative(scriptName, methodName, selfEval, args);
    };
    return host;
}

void GameSession::Impl::SeedObScriptsForLoadedWorld()
{
    if (world == nullptr)
        return;
    // Attach StartGameEnabled TES4/FO3 quest scripts.
    for (const EsmObject &obj : world->esm.objects) {
        if (obj.type != "QUST" || !obj.quest.present || (obj.quest.flags & 0x01u) == 0u)
            continue;
        questStates[LowerAscii(obj.editorId)].running = true;
        if (obj.quest.scriptFormId == 0u)
            continue;
        const EsmObject *scpt = world->esm.FindObject(obj.quest.scriptFormId);
        if (scpt == nullptr || scpt->type != "SCPT" || !scpt->obScript.present)
            continue;
        const std::string key = "quest::" + LowerAscii(obj.editorId);
        if (obScriptInstances.find(key) == obScriptInstances.end()) {
            ObScriptInstance inst;
            inst.InitFromData(scpt->editorId, obj.editorId, scpt->obScript);
            obScriptInstances.emplace(key, std::move(inst));
        }
        questStates[LowerAscii(obj.editorId)].running = true;
    }
    // Attach active cell ref scripts backed by TES4/FO3 SCPT.
    for (const GameInstance &gi : world->cell.instances) {
        if (gi.refEditorId.empty() || gi.baseEditorId.empty())
            continue;
        const EsmObject *base = world->esm.FindObjectByEditorId(gi.baseEditorId);
        if (base == nullptr || base->scriptFormId == 0u)
            continue;
        const EsmObject *scpt = world->esm.FindObject(base->scriptFormId);
        if (scpt == nullptr || scpt->type != "SCPT" || !scpt->obScript.present)
            continue;
        const std::string key = "ref::" + LowerAscii(gi.refEditorId);
        if (obScriptInstances.find(key) == obScriptInstances.end()) {
            ObScriptInstance inst;
            inst.InitFromData(scpt->editorId, gi.refEditorId, scpt->obScript);
            obScriptInstances.emplace(key, std::move(inst));
        }
    }
}

void GameSession::Impl::TryRunRefObScript(const std::string &refEditorId, const std::string &baseEditorId,
                                          const std::string &block, const std::string &actionRef)
{
    if (world == nullptr || refEditorId.empty())
        return;
    const std::string key = "ref::" + LowerAscii(refEditorId);
    auto it = obScriptInstances.find(key);
    if (it == obScriptInstances.end() && !baseEditorId.empty()) {
        const EsmObject *base = world->esm.FindObjectByEditorId(baseEditorId);
        if (base != nullptr && base->scriptFormId != 0u) {
            if (const EsmObject *scpt = world->esm.FindObject(base->scriptFormId);
                scpt != nullptr && scpt->type == "SCPT" && scpt->obScript.present) {
                ObScriptInstance inst;
                inst.InitFromData(scpt->editorId, refEditorId, scpt->obScript);
                it = obScriptInstances.emplace(key, std::move(inst)).first;
            }
        }
    }
    if (it != obScriptInstances.end())
        ObScriptVm::ExecuteInstance(it->second, MakeObScriptHost(), block, actionRef);
}

ObScriptHost GameSession::Impl::MakeObScriptHost()
{
    ObScriptHost h;
    h.resolveFormId = [this](uint32_t formId) -> std::string {
        if (formId == 0x14u)
            return "Player";
        if (world == nullptr)
            return {};
        if (const EsmObject *obj = world->esm.FindObject(formId))
            return obj->editorId;
        if (const EsmRef *ref = world->esm.FindRef(formId))
            return ref->editorId;
        return {};
    };
    h.setStage = [this](const std::string &q, int st) {
        if (owner != nullptr)
            owner->SetQuestStage(q, st);
    };
    h.getStage = [this](const std::string &q) { return owner != nullptr ? owner->GetQuestStage(q) : 0; };
    h.getStageDone = [this](const std::string &q, int st) {
        return owner != nullptr && owner->IsQuestStageDone(q, st);
    };
    h.startQuest = [this](const std::string &q) { questStates[LowerAscii(q)].running = true; };
    h.stopQuest = [this](const std::string &q) { questStates[LowerAscii(q)].running = false; };
    h.completeQuest = [this](const std::string &q) {
        auto &qs = questStates[LowerAscii(q)];
        qs.completed = true;
        qs.running = false;
    };
    h.isQuestRunning = [this](const std::string &q) { return owner != nullptr && owner->IsQuestRunning(q); };
    h.isQuestCompleted = [this](const std::string &q) { return owner != nullptr && owner->IsQuestCompleted(q); };
    h.setObjectiveDisplayed = [this](const std::string &q, int obj, bool d) {
        questStates[LowerAscii(q)].objectives[obj].displayed = d;
    };
    h.setObjectiveCompleted = [this](const std::string &q, int obj, bool c) {
        questStates[LowerAscii(q)].objectives[obj].completed = c;
    };
    h.getObjectiveDisplayed = [this](const std::string &q, int obj) {
        return owner != nullptr && owner->IsQuestObjectiveDisplayed(q, obj);
    };
    h.getObjectiveCompleted = [this](const std::string &q, int obj) {
        return owner != nullptr && owner->IsQuestObjectiveCompleted(q, obj);
    };
    h.addItem = [this](const std::string &target, const std::string &item, int cnt) {
        const std::string low = LowerAscii(target);
        if (low.empty() || low == "player" || low == "playerref")
            return owner != nullptr && owner->AddItem(item, cnt);
        containerContents[low][item] += std::max(0, cnt);
        return true;
    };
    h.removeItem = [this](const std::string &target, const std::string &item, int cnt) {
        const std::string low = LowerAscii(target);
        if (low.empty() || low == "player" || low == "playerref")
            return owner != nullptr && owner->RemoveItem(item, cnt);
        auto &cont = containerContents[low];
        auto it = cont.find(item);
        if (it == cont.end() || it->second < cnt)
            return false;
        it->second -= cnt;
        if (it->second <= 0)
            cont.erase(it);
        return true;
    };
    h.getItemCount = [this](const std::string &target, const std::string &item) {
        const std::string low = LowerAscii(target);
        if (low.empty() || low == "player" || low == "playerref")
            return owner != nullptr ? owner->ItemCount(item) : 0;
        const auto cit = containerContents.find(low);
        if (cit == containerContents.end())
            return 0;
        const auto it = cit->second.find(item);
        return it == cit->second.end() ? 0 : it->second;
    };
    h.getGlobal = [this](const std::string &name) -> double {
        return owner != nullptr ? static_cast<double>(owner->GetGlobalValue(name)) : 0.0;
    };
    h.setGlobal = [this](const std::string &name, double val) {
        if (owner != nullptr)
            owner->SetGlobalValue(name, static_cast<float>(val));
    };
    h.getRefVar = [this](const std::string &ref, uint32_t varIdx) -> double {
        const std::string low = LowerAscii(ref);
        for (const auto &kv : obScriptInstances) {
            if (LowerAscii(kv.second.ownerRef) == low || LowerAscii(kv.second.scriptId) == low) {
                const auto vit = kv.second.varsByIndex.find(varIdx);
                return vit == kv.second.varsByIndex.end() ? 0.0 : vit->second;
            }
        }
        return 0.0;
    };
    h.setRefVar = [this](const std::string &ref, uint32_t varIdx, double val) {
        const std::string low = LowerAscii(ref);
        for (auto &kv : obScriptInstances) {
            if (LowerAscii(kv.second.ownerRef) == low || LowerAscii(kv.second.scriptId) == low) {
                kv.second.varsByIndex[varIdx] = val;
                return;
            }
        }
    };
    h.getAv = [this](const std::string &t, const std::string &av) { return ReadActorValue(t, av, false); };
    h.getBaseAv = [this](const std::string &t, const std::string &av) { return ReadActorValue(t, av, true); };
    h.setAv = [this](const std::string &t, const std::string &av, float v) { WriteActorValue(t, av, v, false, true); };
    h.modAv = [this](const std::string &t, const std::string &av, float d) { WriteActorValue(t, av, d, true, false); };
    h.damageAv = [this](const std::string &t, const std::string &av, float d) {
        WriteActorValue(t, av, -std::abs(d), true, false);
    };
    h.restoreAv = [this](const std::string &t, const std::string &av, float d) {
        WriteActorValue(t, av, std::abs(d), true, false);
    };
    h.setDisabled = [this](const std::string &r, bool dis) {
        ExecuteScriptCommand(r, r, dis ? "disable" : "enable", {});
    };
    h.isDisabled = [this](const std::string &r) { return owner != nullptr && owner->IsRefDisabled(r); };
    h.setLocked = [this](const std::string &r, bool lck) {
        if (lck) {
            unlockedRefs.erase(r);
            lockedRefs.insert(r);
        } else {
            lockedRefs.erase(r);
            unlockedRefs.insert(r);
        }
    };
    h.isLocked = [this](const std::string &r) {
        return lockedRefs.count(r) != 0u && unlockedRefs.count(r) == 0u;
    };
    h.setOpen = [this](const std::string &r, bool o) { SetDoorOpen(r, o, false); };
    h.isOpen = [this](const std::string &r) { return openedDoors.count(r) != 0u; };
    h.kill = [this](const std::string &t) {
        const std::string key = CanonicalActorKey(t);
        if (key == "player") {
            stats.health = 0.0f;
            stats.dead = true;
        } else if (NpcEntry *npc = FindNpcByAnyKey(t)) {
            npc->health = 0.0f;
            npc->alive = false;
            SyncNpcSnapshots();
        }
    };
    h.resurrect = [this](const std::string &t) {
        const std::string key = CanonicalActorKey(t);
        if (key == "player") {
            stats.dead = false;
            stats.health = stats.maxHealth;
        } else if (NpcEntry *npc = FindNpcByAnyKey(t)) {
            npc->alive = true;
            npc->health = npc->maxHealth;
            SyncNpcSnapshots();
        }
    };
    h.isDead = [this](const std::string &t) {
        if (CanonicalActorKey(t) == "player")
            return stats.dead;
        const NpcEntry *npc = FindNpcByAnyKey(t);
        return npc != nullptr && !npc->alive;
    };
    h.addToFaction = [this](const std::string &t, const std::string &f, int rk) {
        if (owner != nullptr)
            return owner->AddActorToFaction(t, f, rk);
        return false;
    };
    h.isInFaction = [this](const std::string &t, const std::string &f) {
        return owner != nullptr && owner->GetActorFactionRank(t, f) >= 0;
    };
    h.addTopic = [this](const std::string &t) { AddKnownTopic(t); };
    h.showMessage = [this](const std::string &msg) {
        if (owner != nullptr)
            owner->ShowMessage(msg);
    };
    h.rewardXp = [this](int xp) {
        if (owner != nullptr)
            owner->AddXp(xp);
    };
    h.getSecondsPassed = [this]() { return lastUpdateDelta; };
    h.menuMode = [this]() {
        return chargenMenu != ChargenMenu::None || uiMenuOpen || dialogue.active || modalMessageOpen;
    };
    h.executeCommand = [this](const std::string &t, const std::string &cmd, const std::vector<std::string> &args) {
        return ExecuteScriptCommand(t, t, cmd, args);
    };
    return h;
}

bool GameSession::ExecuteObScript(const std::string &scriptIdOrRef, const std::string &block,
                                  ObScriptExecResult *result, const std::string &actionRef)
{
    if (!IsInitialized() || mImpl->world == nullptr || scriptIdOrRef.empty()) {
        if (result != nullptr) {
            *result = ObScriptExecResult{};
            result->error = "game session is not initialized";
        }
        return false;
    }
    const ObScriptHost obHost = mImpl->MakeObScriptHost();
    const std::string low = LowerAscii(scriptIdOrRef);
    for (auto &kv : mImpl->obScriptInstances) {
        if (LowerAscii(kv.second.scriptId) == low || LowerAscii(kv.second.ownerRef) == low) {
            ObScriptExecResult r = ObScriptVm::ExecuteInstance(kv.second, obHost, block, actionRef);
            if (result != nullptr)
                *result = r;
            return r.ok;
        }
    }
    const EsmObject *obj = mImpl->FindEsmObjectByKey(scriptIdOrRef);
    if (obj != nullptr && obj->type == "SCPT" && obj->obScript.present) {
        ObScriptInstance &inst = mImpl->obScriptInstances["direct::" + low];
        inst.InitFromData(obj->editorId, scriptIdOrRef, obj->obScript);
        ObScriptExecResult r = ObScriptVm::ExecuteInstance(inst, obHost, block, actionRef);
        if (result != nullptr)
            *result = r;
        return r.ok;
    }
    if (result != nullptr) {
        *result = ObScriptExecResult{};
        result->error = "ObScript '" + scriptIdOrRef + "' not found";
    }
    return false;
}

} // namespace openck
