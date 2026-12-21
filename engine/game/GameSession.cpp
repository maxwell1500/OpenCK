#include "game/GameSession.hpp"
#include "game/DialogueSystem.hpp"
#include "render/CharacterAssembly.hpp"
#include "script/MwScript.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
constexpr size_t kMaxNotifications = 8;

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
    case 8: return WeatherType::Overcast;
    case 9: return WeatherType::Ashstorm;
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
    return type == "WEAP" || type == "ARMO" || type == "ALCH" || type == "AMMO";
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

    switch (weather) {
    case WeatherType::Clear:
        break;
    case WeatherType::Cloudy:
        env.sunColor = Scale(env.sunColor, 0.80f);
        env.ambient = Scale(env.ambient, 0.94f);
        env.fogColor = Mix(env.fogColor, Scale({0.52f, 0.57f, 0.63f}, nightScale), 0.30f);
        env.skyZenith = Scale(env.skyZenith, 0.82f);
        env.fogStart = 8.0f;
        env.fogEnd = 50.0f;
        break;
    case WeatherType::Foggy:
        env.sunColor = Scale(env.sunColor, 0.58f);
        env.ambient = Scale(env.ambient, 0.86f);
        env.fogColor = Mix(env.fogColor, Scale({0.60f, 0.62f, 0.64f}, nightScale), 0.78f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.42f, 0.46f, 0.50f}, nightScale), 0.55f);
        env.fogStart = 2.0f;
        env.fogEnd = 24.0f;
        break;
    case WeatherType::Overcast:
        env.sunColor = Scale(env.sunColor, 0.48f);
        env.ambient = Scale(env.ambient, 0.78f);
        env.fogColor = Mix(env.fogColor, Scale({0.42f, 0.45f, 0.50f}, nightScale), 0.72f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.28f, 0.32f, 0.38f}, nightScale), 0.65f);
        env.fogStart = 5.0f;
        env.fogEnd = 36.0f;
        break;
    case WeatherType::Rain:
        env.sunColor = Scale(env.sunColor, 0.34f);
        env.ambient = Scale(env.ambient, 0.62f);
        env.fogColor = Mix(env.fogColor, Scale({0.26f, 0.32f, 0.40f}, nightScale), 0.78f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.15f, 0.20f, 0.28f}, nightScale), 0.75f);
        env.waterColor = Scale(env.waterColor, 0.75f);
        env.fogStart = 3.0f;
        env.fogEnd = 28.0f;
        break;
    case WeatherType::Thunder:
        env.sunColor = Scale(env.sunColor, 0.22f);
        env.ambient = Scale(env.ambient, 0.48f);
        env.fogColor = Mix(env.fogColor, Scale({0.18f, 0.21f, 0.28f}, nightScale), 0.82f);
        env.skyZenith = Mix(env.skyZenith, Scale({0.08f, 0.10f, 0.16f}, nightScale), 0.85f);
        env.waterColor = Scale(env.waterColor, 0.60f);
        env.fogStart = 2.0f;
        env.fogEnd = 24.0f;
        break;
    case WeatherType::Ashstorm:
        env.sunColor = Mix({0.22f, 0.10f, 0.05f}, {0.86f, 0.42f, 0.20f}, day);
        env.ambient = Mix({0.10f, 0.065f, 0.04f}, {0.38f, 0.22f, 0.12f}, halfDay);
        env.fogColor = Mix({0.09f, 0.05f, 0.03f}, {0.58f, 0.32f, 0.18f}, halfDay);
        env.skyZenith = Mix({0.05f, 0.025f, 0.02f}, {0.24f, 0.12f, 0.07f}, halfDay);
        env.groundColor = Mix({0.05f, 0.03f, 0.02f}, {0.26f, 0.16f, 0.10f}, halfDay);
        env.waterColor = Mix({0.05f, 0.03f, 0.02f}, {0.20f, 0.13f, 0.08f}, halfDay);
        env.fogStart = 1.0f;
        env.fogEnd = 16.0f;
        break;
    }
    env.skyHorizon = env.fogColor;
    return env;
}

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
    float maxFatigue = 100.0f;
    float fatigue = 100.0f;
    bool alive = true;
    bool hostile = false;
    bool assaultReported = false;
};

Vec3 NpcPosition(const NpcEntry &entry)
{
    return entry.hasAgent ? entry.agent.Position() : entry.staticPosition;
}

NpcAgentState NpcState(const NpcEntry &entry)
{
    return entry.hasAgent ? entry.agent.State() : NpcAgentState::Patrol;
}

struct GameSession::Impl {
    std::string gameJsonPath;
    std::string cellEditorId;
    std::unique_ptr<GameWorld> world;
    GenreMode genre = GenreMode::Rpg;
    uint64_t worldRevision = 0;

    NavMesh navMesh;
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
    float gameHour = 9.0f;
    WeatherType weather = WeatherType::Clear;
    bool weatherManual = false;

    PlayerStats stats;
    RpgCharacter rpg;
    bool rpgRules = false;
    std::string activeSpellId;
    std::vector<std::string> spellbook;
    uint32_t rngState = 0x9E3779B9u;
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
    bool swimming = false;

    void RefreshItemTypes();
    void RefreshSpellbook();
    void RefreshWeatherFromRegion(bool force);
    void InitRpgForWorld();
    void SyncDerivedStats(bool refill);
    RpgVitals ReadVitals() const;
    void WriteVitals(const RpgVitals &vitals);
    const EsmObject *ActiveSpellObject() const;
    void PickDefaultSpell();
    int AddSkillUseInternal(int skillIndex, float amount);
    const EsmRef *FindActiveRef(const std::string &refEditorId) const;
    bool HasWitness(Vec3 position, float radius, int excludeNpcIndex = -1) const;
    const EsmObject *CurrentDialogueBase() const;
    void EnsureMerchantState(const std::string &refEditorId, const EsmObject *base);
    BarterContext MakeBarterContext(const EsmObject *base) const;
    void NormalizeLoadedEquipment();
    void UpdateSwimming();
    const EsmCell *ActiveEsmCell() const;
    DialogueActor MakeDialogueActor(const NpcEntry &npc) const;
    DialogueWorldState MakeDialogueWorldState(const NpcEntry *npc) const;
    void AddKnownTopic(const std::string &topic);
    bool ApplyJournalStage(const std::string &id, int stage);
    void RunDialogueScript(const std::string &script);
    bool BuildNavMesh(std::string *error);
    bool InitNpcs(std::string *error);
    bool LoadCell(const std::string &cellId, std::string *error, bool exterior = false, int32_t gridX = 0,
                  int32_t gridY = 0);
    void SyncNpcSnapshots();
    bool DamageNpc(size_t index, float damage);
    bool HasClearLineToNpc(Vec3 origin, Vec3 target, size_t npcIndex) const;
    bool FindDoorTarget(const std::string &doorRefEditorId, std::string &targetCell, Vec3 &targetPos,
                        float &targetYaw, bool &targetExterior, int32_t &targetGridX, int32_t &targetGridY,
                        std::string *error) const;
};

const EsmCell *GameSession::Impl::ActiveEsmCell() const
{
    if (!world)
        return nullptr;
    if (world->cell.exterior)
        return world->esm.FindExteriorCell(world->cell.gridX, world->cell.gridY);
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
    if (!water) {
        swimming = false;
    } else if (!swimming) {
        if (st.position.y < -0.05f)
            swimming = true;
    } else if (st.position.y > 0.15f) {
        swimming = false;
    }
    world->physics.SetCharacterSwimming(world->player, swimming);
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
            if (!base->raceEditorId.empty())
                actor.raceEditorId = base->raceEditorId;
            actor.classEditorId = base->classEditorId;
            actor.factionEditorId = base->factionEditorId;
            actor.scriptEditorId = base->scriptEditorId;
            actor.female = base->female;
            actor.disposition = base->npcDisposition >= 0 ? base->npcDisposition : 50;
            actor.rank = base->npcRank;
            actor.level = std::max(1, base->npcLevel);
        }
    }
    return actor;
}

DialogueWorldState GameSession::Impl::MakeDialogueWorldState(const NpcEntry *npc) const
{
    DialogueWorldState state;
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
    state.playerLevel = stats.level;
    state.playerHealthPercent =
        stats.maxHealth > 0.0f ? static_cast<int>(100.0f * stats.health / stats.maxHealth) : 0;
    state.playerMagicka = static_cast<int>(stats.magicka);
    state.playerFatigue = static_cast<int>(stats.stamina);
    state.talkedToPlayer = npc != nullptr && npc->talkedToPlayer;
    state.journalStages = questStages;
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
}

bool GameSession::Impl::ApplyJournalStage(const std::string &id, int stage)
{
    if (id.empty())
        return false;
    const int clamped = std::max(0, stage);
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
    host.messageBox = [this](const std::string &text) {
        if (text.empty())
            return;
        lastMessage = text;
        notifications.push_back(text);
        if (notifications.size() > kMaxNotifications)
            notifications.erase(notifications.begin());
    };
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
        int total = 0;
        for (const auto &category : inventory) {
            const auto it = category.second.find(id);
            if (it != category.second.end())
                total += it->second;
        }
        return total;
    };
    host.getJournalIndex = [this](const std::string &id) {
        const auto it = questStages.find(id);
        return it == questStages.end() ? 0 : it->second;
    };
    host.menuMode = []() { return 0; };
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
    MwScript::Execute(script, host);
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

const EsmRef *GameSession::Impl::FindActiveRef(const std::string &refEditorId) const
{
    const EsmCell *cell = ActiveEsmCell();
    if (cell == nullptr)
        return nullptr;
    for (const EsmRef &ref : cell->refs) {
        if (ref.editorId == refEditorId)
            return &ref;
    }
    return nullptr;
}

bool GameSession::Impl::HasWitness(Vec3 position, float radius, int excludeNpcIndex) const
{
    for (size_t i = 0; i < npcs.size(); ++i) {
        if (static_cast<int>(i) == excludeNpcIndex || !npcs[i].alive)
            continue;
        if (Length(Sub(NpcPosition(npcs[i]), position)) <= radius)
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
    if (base != nullptr) {
        for (const EsmNpcItem &item : base->inventory) {
            if (item.count > 0 && !item.itemEditorId.empty())
                stock[item.itemEditorId] += item.count;
        }
    }
    merchantStocks[refEditorId] = std::move(stock);
    merchantGold[refEditorId] = base != nullptr ? std::max(0, base->npcGold) : 0;
}

BarterContext GameSession::Impl::MakeBarterContext(const EsmObject *base) const
{
    BarterContext context;
    context.disposition = base != nullptr && base->npcDisposition >= 0 ? base->npcDisposition : 50;
    context.mercantile =
        static_cast<int>(std::lround(RpgSystem::EffectiveSkill(rpg, RpgSkillMercantile)));
    context.luck = static_cast<int>(std::lround(RpgSystem::EffectiveAttribute(rpg, RpgAttrLuck)));
    context.personality =
        static_cast<int>(std::lround(RpgSystem::EffectiveAttribute(rpg, RpgAttrPersonality)));
    context.fatigueTerm = RpgSystem::FatigueTerm(stats.stamina, stats.maxStamina);
    context.merchantMercantile = 0;
    context.merchantLuck = 40;
    context.merchantPersonality = 40;
    context.merchantFatigueTerm = 1.0f;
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
    if (world && world->cell.exterior) {
        const EsmCell *cell = ActiveEsmCell();
        if (cell != nullptr && !cell->regionEditorId.empty()) {
            const EsmObject *region = world->esm.FindObjectByEditorId(cell->regionEditorId);
            if (region != nullptr && region->type == "REGN" && region->region.present) {
                int total = 0;
                for (int i = 0; i < 10; ++i)
                    total += region->region.weatherProbabilities[i];
                if (total > 0) {
                    const int hourSlot = static_cast<int>(std::floor(gameHour / 2.0f));
                    int seed = hourSlot * 37 + cell->gridX * 11 + cell->gridY * 17;
                    seed %= total;
                    if (seed < 0)
                        seed += total;
                    int acc = 0;
                    for (int i = 0; i < 10; ++i) {
                        acc += region->region.weatherProbabilities[i];
                        if (seed < acc) {
                            selected = WeatherFromRegionIndex(i);
                            break;
                        }
                    }
                }
            }
        }
    }
    weather = selected;
}

void GameSession::Impl::RefreshSpellbook()
{
    spellbook.clear();
    if (!world)
        return;
    for (const EsmObject &obj : world->esm.objects) {
        if (obj.type != "SPEL" || !obj.spell.present || obj.editorId.empty() || obj.spell.effects.empty())
            continue;
        if (obj.spell.type != 0 && obj.spell.type != 5) // ST_Spell and ST_Power
            continue;
        bool duplicate = false;
        for (const std::string &existing : spellbook) {
            if (LowerAscii(existing) == LowerAscii(obj.editorId)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            spellbook.push_back(obj.editorId);
    }
    std::sort(spellbook.begin(), spellbook.end(),
              [](const std::string &a, const std::string &b) { return LowerAscii(a) < LowerAscii(b); });
}

const EsmObject *GameSession::Impl::ActiveSpellObject() const
{
    if (!world || activeSpellId.empty())
        return nullptr;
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
        const EsmObject *obj = world->esm.FindObjectByEditorId(id);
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
    rpgRules = world && RpgSystem::WorldHasRpgData(world->esm);
    if (rpgRules) {
        RpgSystem::InitCharacter(rpg, world->esm, rpg.raceId, rpg.classId, rpg.female);
        rpg.level = stats.level;
        SyncDerivedStats(true);
    }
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
    for (const GameInstance &inst : world->cell.instances) {
        if (!world->IsInActiveCell(inst))
            continue;
        if (inst.collected || inst.dynamic || inst.baseType == "NPC_")
            continue;
        if (inst.modelIndex >= world->models.size())
            continue;
        const GameModel &model = world->models[inst.modelIndex];
        if (model.nif.vertices.empty() || model.nif.indices.empty())
            continue;
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.reserve(vertices.size() + model.nif.vertices.size());
        for (const NifVertex &v : model.nif.vertices) {
            const Vec3 rotated = Rotate(inst.rotation, {v.px, v.py, v.pz});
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
    const EsmCell *cell = ActiveEsmCell();
    if (cell != nullptr) {
        for (const EsmRef &ref : cell->refs) {
            const EsmObject *base = world->esm.FindObject(ref.baseFormId);
            if (base == nullptr || base->type != "NPC_")
                continue;
            size_t instanceIndex = world->cell.instances.size();
            for (size_t i = 0; i < world->cell.instances.size(); ++i) {
                const GameInstance &inst = world->cell.instances[i];
                if (world->IsInActiveCell(inst) && inst.refEditorId == ref.editorId) {
                    instanceIndex = i;
                    break;
                }
            }
            if (instanceIndex >= world->cell.instances.size())
                continue;

            NpcEntry entry;
            entry.refEditorId = ref.editorId;
            entry.baseEditorId = base->editorId;
            entry.name = base->fullName.empty() ? base->editorId : base->fullName;
            entry.instanceIndex = instanceIndex;
            entry.config.startPosition = GameToEnginePoint(ref.position);
            entry.config.visionRange = 15.0f;
            entry.config.loseTargetRange = 25.0f;
            entry.config.eyeHeight = 1.5f;
            entry.config.targetHeight = 1.2f;
            entry.exteriorNpc = world->cell.exterior;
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
            if (world->cell.exterior && navMesh.IsBaked()) {
                // Safe local patrol around the spawn point, sized by the AI_W wander package.
                std::vector<Vec3> patrol;
                auto addPatrolPoint = [&](Vec3 candidate) {
                    Vec3 snapped;
                    if (!navMesh.FindNearestPoint(candidate, snapped, 0.75f) ||
                        !navMesh.IsPointWalkable(snapped, 0.5f) ||
                        std::fabs(snapped.y - entry.config.startPosition.y) > 1.0f)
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
                        : 1.0f;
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
                if (patrol.size() > 1)
                    entry.config.patrolPoints = std::move(patrol);
            }
            entry.hasAgent = false;
            if (navMesh.IsBaked()) {
                std::string agentError;
                entry.hasAgent = entry.agent.Initialize(navMesh, entry.config, &agentError);
            }
            entry.maxHealth = 100.0f;
            entry.armorRating = RpgSystem::ArmorRatingFromInventory(world->esm, base->inventory, 30.0f);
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
            entry.maxFatigue = 100.0f;
            entry.fatigue = 100.0f;
            const bool dead = defeatedNpcs.count(ref.editorId) != 0;
            entry.health = dead ? 0.0f : entry.maxHealth;
            entry.alive = !dead;

            GameInstance &inst = world->cell.instances[instanceIndex];
            entry.staticPosition = inst.position;
            if (inst.assembledCharacter && inst.characterIndex >= 0 &&
                static_cast<size_t>(inst.characterIndex) < world->characterInstances.size()) {
                entry.characterIndex = static_cast<size_t>(inst.characterIndex);
                entry.lastCharacterPos = inst.position;
                entry.hasLastCharacterPos = true;
                world->characterInstances[entry.characterIndex].dead = !entry.alive;
            }
            if (!entry.alive) {
                if (inst.body.IsValid()) {
                    world->physics.RemoveBody(inst.body);
                    inst.body = BodyId{};
                }
            } else {
                if (entry.hasAgent) {
                    inst.position = entry.agent.Position();
                    entry.staticPosition = inst.position;
                }
                if (inst.body.IsValid())
                    bodyToNpc[inst.body.value] = npcs.size();
            }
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
    SyncNpcSnapshots();
    return true;
}

bool GameSession::Impl::LoadCell(const std::string &cellId, std::string *error, bool exterior, int32_t gridX,
                                 int32_t gridY)
{
    auto newWorld = std::make_unique<GameWorld>();
    std::string loadError;
    const bool loaded = exterior ? LoadGameWorld(gameJsonPath, *newWorld, loadError, cellId, gridX, gridY)
                                 : LoadGameWorld(gameJsonPath, *newWorld, loadError, cellId);
    if (!loaded)
        return Fail(error, loadError);
    world = std::move(newWorld);
    cellEditorId = world->cell.editorId;
    dialogueSystem.SetPlugin(&world->esm);
    RefreshItemTypes();
    RefreshSpellbook();
    if (!BuildNavMesh(nullptr))
        navMesh.Clear(); // NPC-free retail cells still play when navmesh baking has no walkable area
    if (!InitNpcs(error))
        return false;
    dialogue = DialogueState{};
    openContainer = ContainerPanel{};
    merchantStocks.clear();
    merchantGold.clear();
    dialogueServices = 0;
    dialogueTravelNames.clear();
    dialogueTravelDests.clear();
    hitMarkerTimer = 0.0f;
    recoilOffset = 0.0f;
    meleeCooldown = 0.0f;
    swimming = false;
    weatherManual = false;
    RefreshWeatherFromRegion(true);
    ++worldRevision;
    return true;
}

void GameSession::Impl::SyncNpcSnapshots()
{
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
        snap.alive = entry.alive;
        snap.state = NpcState(entry);
        npcSnapshots.push_back(std::move(snap));
    }
}

bool GameSession::Impl::DamageNpc(size_t index, float damage)
{
    if (index >= npcs.size() || !npcs[index].alive)
        return false;
    NpcEntry &npc = npcs[index];
    npc.health = std::max(0.0f, npc.health - std::max(0.0f, damage));
    bool defeated = false;
    if (npc.health <= 0.0f) {
        npc.health = 0.0f;
        npc.alive = false;
        defeated = true;
        defeatedNpcs.insert(npc.refEditorId);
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
    }
    SyncNpcSnapshots();
    return defeated;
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
    const EsmRef *door = nullptr;
    for (const EsmRef &ref : cell->refs) {
        if (ref.editorId == doorRefEditorId) {
            door = &ref;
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
        // TES3 exterior destination: DODT carries world coordinates; cells are 8192 units square.
        const int32_t gx = static_cast<int32_t>(std::floor(door->xtelPosition.x / 8192.0f));
        const int32_t gy = static_cast<int32_t>(std::floor(door->xtelPosition.y / 8192.0f));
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

GameSession::GameSession() : mImpl(std::make_unique<Impl>()) {}
GameSession::~GameSession() = default;

bool GameSession::Initialize(const std::string &gameJsonPath, std::string *error, const std::string &cellOverride)
{
    if (error != nullptr)
        error->clear();
    mImpl = std::make_unique<Impl>();
    mImpl->gameJsonPath = gameJsonPath;
    if (!mImpl->LoadCell(cellOverride, error)) {
        mImpl = std::make_unique<Impl>();
        return false;
    }
    mImpl->genre = ParseGenreMode(mImpl->world->manifest.genre);
    mImpl->stats = PlayerStats{};
    mImpl->magazineSize = kDefaultMagazineSize;
    mImpl->magazineAmmo = kDefaultMagazineSize;
    mImpl->InitRpgForWorld();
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
                                    const std::string &factionId, int factionRank)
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
    mImpl->rpg.level = std::max(1, mImpl->stats.level);
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(true);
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

bool GameSession::CastActiveSpell(std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    if (mImpl->stats.dead)
        return Fail(error, "cannot cast while dead");
    const EsmObject *spell = mImpl->ActiveSpellObject();
    if (spell == nullptr)
        return Fail(error, "no active spell selected");
    const float cost = RpgSystem::SpellCost(*spell);
    if (mImpl->stats.magicka + 1.0e-4f < cost)
        return Fail(error, "not enough magicka");
    mImpl->stats.magicka = std::max(0.0f, mImpl->stats.magicka - cost);
    RpgVitals vitals = mImpl->ReadVitals();
    float targetDamage = 0.0f;
    const bool applied = RpgSystem::CastEffects(mImpl->rpg, vitals, spell->spell.effects, targetDamage);
    mImpl->WriteVitals(vitals);
    if (targetDamage > 0.0f) {
        const Vec3 playerPos = PlayerPosition();
        size_t best = mImpl->npcs.size();
        float bestDist = 25.0f;
        for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
            if (!mImpl->npcs[i].alive)
                continue;
            const float dist = Length(Sub(NpcPosition(mImpl->npcs[i]), playerPos));
            if (dist < bestDist) {
                bestDist = dist;
                best = i;
            }
        }
        if (best < mImpl->npcs.size()) {
            NpcEntry &spellTarget = mImpl->npcs[best];
            if (!spellTarget.hostile && !spellTarget.assaultReported) {
                spellTarget.assaultReported = true;
                if (mImpl->HasWitness(NpcPosition(spellTarget), 15.0f))
                    AddBounty(40, "assault");
            }
            const std::string targetName = spellTarget.name;
            const bool defeated = mImpl->DamageNpc(best, targetDamage);
            mImpl->hitMarkerTimer = 0.25f;
            if (defeated) {
                AddXp(kNpcXpReward);
                ShowMessage(targetName + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
                mImpl->SyncNpcSnapshots();
            }
        }
    }
    if (!spell->spell.effects.empty() && mImpl->rpgRules) {
        int school = -1;
        for (const EsmSpellEffect &effect : spell->spell.effects) {
            const EsmObject *mgef =
                mImpl->world->esm.FindObjectByEditorId("MGEF_" + std::to_string(effect.effectIndex));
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
bool GameSession::IsWaterWalking() const { return mImpl && RpgSystem::WaterWalking(mImpl->rpg); }
bool GameSession::IsWaterBreathing() const { return mImpl && RpgSystem::WaterBreathing(mImpl->rpg); }
float GameSession::ShieldMagnitude() const { return mImpl ? RpgSystem::ShieldMagnitude(mImpl->rpg) : 0.0f; }

bool GameSession::UsePotion(const std::string &itemId, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    const EsmObject *potion = mImpl->world->esm.FindObjectByEditorId(itemId);
    if (potion == nullptr || potion->type != "ALCH")
        return Fail(error, "unknown potion '" + itemId + "'");
    if (ItemCount(potion->editorId) <= 0)
        return Fail(error, "potion '" + potion->editorId + "' is not in inventory");
    RpgVitals vitals = mImpl->ReadVitals();
    if (!RpgSystem::ApplyPotion(mImpl->rpg, vitals, *potion))
        return Fail(error, "potion '" + potion->editorId + "' has no effects");
    mImpl->WriteVitals(vitals);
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
    AdvanceGameHours(8.0f);
    bool leveled = false;
    if (mImpl->rpgRules && RpgSystem::LevelUpReady(mImpl->rpg)) {
        leveled = RpgSystem::ApplyLevelUp(mImpl->rpg);
        if (leveled)
            mImpl->stats.level = std::max(mImpl->stats.level, mImpl->rpg.level);
    }
    if (mImpl->rpgRules)
        mImpl->SyncDerivedStats(false);
    mImpl->stats.health = mImpl->stats.maxHealth;
    mImpl->stats.magicka = mImpl->stats.maxMagicka;
    mImpl->stats.stamina = mImpl->stats.maxStamina;
    mImpl->stats.dead = false;
    ShowMessage(leveled ? "Rested: level up! Level " + std::to_string(mImpl->stats.level) : "Rested");
    return true;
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
    host.messageBox = [this](const std::string &text) { ShowMessage(text); };
    host.addItem = [this](const std::string &id, int count) { return AddItem(id, count); };
    host.removeItem = [this](const std::string &id, int count) { return RemoveItem(id, count); };
    host.getItemCount = [this](const std::string &id) { return ItemCount(id); };
    host.getJournalIndex = [this](const std::string &id) { return GetJournalStage(id); };
    host.menuMode = []() { return 0; };
    host.setRefEnabled = [this](const std::string &ref, bool enabled) {
        if (ref.empty())
            return true;
        if (enabled)
            mImpl->disabledRefs.erase(ref);
        else
            mImpl->disabledRefs.insert(ref);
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
    MwScriptResult result = MwScript::Execute(source, host);
    if (!result.ok && error != nullptr)
        *error = result.error;
    return result.ok;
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
    mImpl->gameHour = NormalizeHour(mImpl->gameHour + hours);
    if (!mImpl->weatherManual)
        mImpl->RefreshWeatherFromRegion(false);
}

WeatherType GameSession::CurrentWeather() const { return mImpl ? mImpl->weather : WeatherType::Clear; }

void GameSession::SetWeather(WeatherType weather)
{
    if (!mImpl)
        return;
    mImpl->weather = weather;
    mImpl->weatherManual = true;
}

RenderEnvironment GameSession::CurrentEnvironment() const
{
    return ComputeEnvironmentLighting(mImpl ? mImpl->gameHour : 12.0f,
                                      mImpl ? mImpl->weather : WeatherType::Clear);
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
    const std::string slot = EquipSlotForItem(id);
    if ((category == "WEAP" || category == "ARMO" || category == "CLOT" || category == "AMMO") &&
        !slot.empty() && Equipped(slot).empty()) {
        Equip(id);
    }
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
        if (it->second == 0) {
            category.second.erase(it);
            for (auto eq = mImpl->equipment.begin(); eq != mImpl->equipment.end();) {
                if (eq->second == id)
                    eq = mImpl->equipment.erase(eq);
                else
                    ++eq;
            }
        }
        return true;
    }
    return false;
}

int GameSession::ItemCount(const std::string &id) const
{
    int total = 0;
    for (const auto &category : mImpl->inventory) {
        const auto it = category.second.find(id);
        if (it != category.second.end())
            total += it->second;
    }
    return total;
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
            targetGridX = static_cast<int32_t>(std::floor(dest.position.x / 8192.0f));
            targetGridY = static_cast<int32_t>(std::floor(dest.position.y / 8192.0f));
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
    ShowMessage("Traveled to " + label);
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

const std::vector<JournalEntry> &GameSession::JournalEntries() const { return mImpl->journalEntries; }

const std::vector<std::string> &GameSession::KnownTopics() const { return mImpl->knownTopics; }

void GameSession::ShowMessage(const std::string &message)
{
    if (message.empty())
        return;
    mImpl->lastMessage = message;
    mImpl->notifications.push_back(message);
    if (mImpl->notifications.size() > kMaxNotifications)
        mImpl->notifications.erase(mImpl->notifications.begin());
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
    if (!mImpl->dialogueSystem.FindResponse(topic, actor, ws, text, script))
        return Fail(error, "no matching response for topic '" + topic + "'");
    mImpl->dialogue.topic = topic;
    mImpl->dialogue.text = text;
    mImpl->dialogue.goodbye = false;
    mImpl->AddKnownTopic(topic);
    mImpl->RunDialogueScript(script);

    // Refresh clickable topics after journal/topic changes.
    ws = mImpl->MakeDialogueWorldState(&npc);
    DialogueActor refreshedActor = mImpl->MakeDialogueActor(npc);
    mImpl->dialogue.topics = mImpl->dialogueSystem.AvailableTopics(refreshedActor, ws, text);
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
    mImpl->recoilOffset = std::min(0.25f, mImpl->recoilOffset + 0.045f);

    const Vec3 origin = Add(PlayerPosition(), {0.0f, kEyeHeight, 0.0f});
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
        const bool defeated = mImpl->DamageNpc(hitNpc, kWeaponDamage);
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
    mImpl->meleeCooldown = 0.45f;
    const Vec3 playerPos = PlayerPosition();
    const Vec3 origin = Add(playerPos, {0.0f, 1.2f, 0.0f});
    const Vec3 forward = Normalize({std::sin(mImpl->yaw), 0.0f, -std::cos(mImpl->yaw)});
    size_t best = mImpl->npcs.size();
    float bestDist = kMeleeRange + 1.0e-4f;
    for (size_t i = 0; i < mImpl->npcs.size(); ++i) {
        if (!mImpl->npcs[i].alive)
            continue;
        const Vec3 pos = NpcPosition(mImpl->npcs[i]);
        const Vec3 delta{pos.x - playerPos.x, 0.0f, pos.z - playerPos.z};
        const float dist = Length(delta);
        if (dist > kMeleeRange || std::fabs(pos.y - playerPos.y) > 1.0f)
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
    float damage = kMeleeDamage;
    if (mImpl->rpgRules) {
        const auto equipIt = mImpl->equipment.find("WEAP");
        if (equipIt != mImpl->equipment.end() && !equipIt->second.empty()) {
            const EsmObject *weapon = mImpl->world->esm.FindObjectByEditorId(equipIt->second);
            if (weapon != nullptr && weapon->type == "WEAP" && weapon->weapon.present) {
                const int skillIndex = RpgSystem::WeaponSkillForType(weapon->weapon.type);
                const float skillValue = RpgSystem::EffectiveSkill(mImpl->rpg, skillIndex);
                const float agility = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrAgility);
                const float luck = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrLuck);
                const float targetEvasion = RpgSystem::TargetEvasion(targetNpc.agility, targetNpc.luck,
                                                                     targetNpc.fatigue, targetNpc.maxFatigue, 0.0f);
                const float chance = RpgSystem::HitChance(skillValue, agility, luck, mImpl->stats.stamina,
                                                          mImpl->stats.maxStamina, targetEvasion);
                mImpl->rngState = mImpl->rngState * 1664525u + 1013904223u;
                const int roll = static_cast<int>((mImpl->rngState >> 16) % 100u);
                const bool hit = chance > 0.0f && (chance >= 100.0f || roll < chance);
                if (!hit) {
                    ShowMessage("Attack missed " + targetNpc.name);
                    return true;
                }
                const float strength = RpgSystem::EffectiveAttribute(mImpl->rpg, RpgAttrStrength);
                damage = RpgSystem::WeaponDamage(weapon->weapon, 0, 1.0f, strength);
                damage = RpgSystem::MitigateDamage(damage, targetNpc.armorRating);
                mImpl->AddSkillUseInternal(skillIndex, 0.25f);
            }
        }
    }
    const std::string name = targetNpc.name;
    if (!targetNpc.hostile && !targetNpc.assaultReported) {
        targetNpc.assaultReported = true;
        if (mImpl->HasWitness(NpcPosition(targetNpc), 15.0f))
            AddBounty(40, "assault");
    }
    const bool defeated = mImpl->DamageNpc(best, damage);
    mImpl->hitMarkerTimer = 0.25f;
    if (defeated) {
        AddXp(kNpcXpReward);
        ShowMessage(name + " defeated (+" + std::to_string(kNpcXpReward) + " XP)");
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
    const float prevHour = mImpl->gameHour;
    if (deltaSeconds > 0.0f)
        mImpl->gameHour = NormalizeHour(mImpl->gameHour + deltaSeconds / 60.0f);
    if (!mImpl->weatherManual &&
        static_cast<int>(std::floor(mImpl->gameHour / 2.0f)) != static_cast<int>(std::floor(prevHour / 2.0f)))
        mImpl->RefreshWeatherFromRegion(false);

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

    if (!mImpl->rpg.activeEffects.empty() && deltaSeconds > 0.0f) {
        RpgVitals vitals = mImpl->ReadVitals();
        RpgSystem::UpdateEffects(mImpl->rpg, vitals, deltaSeconds);
        mImpl->WriteVitals(vitals);
    }

    const Vec3 playerPos = PlayerPosition();
    const bool playerAlive = !mImpl->stats.dead;
    for (NpcEntry &npc : mImpl->npcs) {
        if (!npc.alive || !npc.hasAgent)
            continue;
        GameInstance *inst = npc.instanceIndex < mImpl->world->cell.instances.size()
                                 ? &mImpl->world->cell.instances[npc.instanceIndex]
                                 : nullptr;
        const BodyId ignoreBody = inst != nullptr ? inst->body : BodyId{};
        npc.agent.Update(deltaSeconds, playerPos, playerAlive, mImpl->world->physics, ignoreBody);
        if (inst != nullptr) {
            inst->position = npc.agent.Position();
            npc.staticPosition = inst->position;
            if (inst->body.IsValid())
                mImpl->world->physics.SetBodyPosition(inst->body, inst->position);
        }
    }

    // Drive assembled character animation state (idle / walk / attack / death).
    for (NpcEntry &npc : mImpl->npcs) {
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
    }
    UpdateCharacterAnimations(*mImpl->world, deltaSeconds);
    mImpl->SyncNpcSnapshots();

    // Exterior streaming: when the player crosses a cell boundary, slide the 3x3 window.
    if (mImpl->world && mImpl->world->cell.exterior && mImpl->world->player.IsValid()) {
        const CharacterState st = mImpl->world->physics.GetCharacterState(mImpl->world->player);
        int32_t gx = 0, gy = 0;
        EnginePositionToCellGrid(st.position, gx, gy);
        if (gx != mImpl->world->cell.gridX || gy != mImpl->world->cell.gridY) {
            bool changed = false;
            std::string streamError;
            if (StreamExteriorWindow(*mImpl->world, gx, gy, changed, streamError) && changed) {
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
                ++mImpl->worldRevision;
            } else if (!streamError.empty()) {
                ShowMessage("Streaming error: " + streamError);
            }
        }
    }
    mImpl->UpdateSwimming();
}

bool GameSession::Interact()
{
    if (!IsInitialized() || mImpl->stats.dead)
        return false;
    if (mImpl->dialogue.active)
        return EndDialogue();
    if (mImpl->openContainer.active)
        return CloseContainer();
    const Vec3 playerPos = PlayerPosition();
    size_t bestIndex = mImpl->world->cell.instances.size();
    float bestDist = kInteractRange + 1.0e-4f;
    const EsmCell *cell = mImpl->ActiveEsmCell();
    for (size_t i = 0; i < mImpl->world->cell.instances.size(); ++i) {
        const GameInstance &inst = mImpl->world->cell.instances[i];
        if (!mImpl->world->IsInActiveCell(inst))
            continue;
        if (inst.collected || !IsInteractableType(inst.baseType))
            continue;
        Vec3 pos = inst.position;
        if (inst.baseType == "NPC_") {
            const auto npcIt = mImpl->npcByRef.find(inst.refEditorId);
            if (npcIt == mImpl->npcByRef.end() || !mImpl->npcs[npcIt->second].alive)
                continue;
            pos = NpcPosition(mImpl->npcs[npcIt->second]);
        } else if (inst.baseType == "DOOR") {
            bool hasXtel = false;
            if (cell != nullptr) {
                for (const EsmRef &ref : cell->refs) {
                    if (ref.editorId == inst.refEditorId && ref.hasXtel) {
                        hasXtel = true;
                        break;
                    }
                }
            }
            if (!hasXtel)
                continue;
        }
        const float dist = Length(Sub(pos, playerPos));
        if (dist < bestDist) {
            bestDist = dist;
            bestIndex = i;
        }
    }
    if (bestIndex >= mImpl->world->cell.instances.size()) {
        ShowMessage("Nothing to interact with");
        return false;
    }

    const std::string refEditorId = mImpl->world->cell.instances[bestIndex].refEditorId;
    const std::string baseType = mImpl->world->cell.instances[bestIndex].baseType;
    const std::string baseEditorId = mImpl->world->cell.instances[bestIndex].baseEditorId;

    if (baseType == "NPC_") {
        const auto npcIt = mImpl->npcByRef.find(refEditorId);
        if (npcIt == mImpl->npcByRef.end() || !mImpl->npcs[npcIt->second].alive)
            return false;
        NpcEntry &npc = mImpl->npcs[npcIt->second];
        mImpl->dialogue = DialogueState{};
        mImpl->dialogue.active = true;
        mImpl->dialogue.npcRefEditorId = refEditorId;
        mImpl->dialogue.npcName = npc.name;
        const EsmObject *npcBase = mImpl->world->esm.FindObjectByEditorId(npc.baseEditorId);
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
        std::string greeting =
            mImpl->dialogueSystem.FindGreeting(actor, ws, &greetingTopic, &greetingScript);
        if (greeting.empty())
            greeting = "Greeting";
        mImpl->dialogue.text = greeting;
        mImpl->dialogue.topic = greetingTopic.empty() ? std::string("Greeting") : greetingTopic;
        mImpl->dialogue.goodbye = false;
        npc.talkedToPlayer = true;
        mImpl->RunDialogueScript(greetingScript);
        ws = mImpl->MakeDialogueWorldState(&npc);
        mImpl->dialogue.topics = mImpl->dialogueSystem.AvailableTopics(actor, ws, greeting);
        ShowMessage("Talking to " + npc.name);
        return true;
    }
    if (baseType == "DOOR") {
        std::string doorError;
        if (!TeleportThroughDoor(refEditorId, &doorError)) {
            ShowMessage("Door: " + doorError);
            return false;
        }
        return true;
    }
    if (baseType == "CONT") {
        const EsmObject *containerBase = mImpl->world->esm.FindObjectByEditorId(baseEditorId);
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
                for (const EsmNpcItem &item : containerBase->inventory) {
                    if (item.count > 0 && !item.itemEditorId.empty())
                        contents[item.itemEditorId] += item.count;
                }
            }
            contentsIt = mImpl->containerContents.emplace(refEditorId, std::move(contents)).first;
        }
        mImpl->openedContainers.insert(refEditorId);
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
        const EsmRef *ref = mImpl->FindActiveRef(refEditorId);
        if (ref != nullptr && !ref->ownerEditorId.empty() && mImpl->HasWitness(playerPos, 15.0f)) {
            const int value = EconomySystem::ItemValue(mImpl->world->esm, baseEditorId);
            AddBounty(std::max(1, value * count), "theft");
        }
        AddItem(baseEditorId, count, baseType);
        GameInstance &inst = mImpl->world->cell.instances[bestIndex];
        inst.collected = true;
        mImpl->collectedPickups.insert(refEditorId);
        if (inst.body.IsValid()) {
            mImpl->world->physics.RemoveBody(inst.body);
            inst.body = BodyId{};
        }
        ShowMessage("Picked up " + baseEditorId + " x" + std::to_string(count));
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
    if (!mImpl->LoadCell(targetCell, error, targetExterior, targetGridX, targetGridY))
        return false;
    {
        const RayHit hit = mImpl->world->physics.CastRay({targetPos.x, targetPos.y + 1.5f, targetPos.z},
                                                         {0.0f, -10.0f, 0.0f});
        if (hit.hit && hit.normal.y > 0.5f)
            targetPos.y = hit.point.y + 0.05f;
    }
    SetPlayerPosition(targetPos);
    SetPlayerAim(targetYaw, 0.0f);
    ShowMessage("Entered " + mImpl->world->cell.name);
    return true;
}

bool GameSession::Save(const std::string &path, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "game session is not initialized");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9);
    const Vec3 pos = PlayerPosition();
    const PlayerStats &s = mImpl->stats;
    out << "{\n";
    out << "  \"version\": 1,\n";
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
            << JsonEscape(rpg.factionId) << "\", \"factionRank\": " << rpg.factionRank << ", \"activeSpell\": \""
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
            << "},\n";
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
    writeStringArray("openedContainers", mImpl->openedContainers, true);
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
    if (!parseStringSet("defeatedNpcs", savedDefeated) || !parseStringSet("collectedPickups", savedCollected) ||
        !parseStringSet("openedContainers", savedOpened))
        return Fail(error, "save has invalid string array fields");

    const std::set<std::string> oldDefeated = mImpl->defeatedNpcs;
    const std::set<std::string> oldCollected = mImpl->collectedPickups;
    const std::set<std::string> oldOpened = mImpl->openedContainers;
    mImpl->defeatedNpcs = savedDefeated;
    mImpl->collectedPickups = savedCollected;
    mImpl->openedContainers = savedOpened;
    std::string loadError;
    if (!mImpl->LoadCell(savedCell, &loadError, savedHasGrid, savedGridX, savedGridY)) {
        mImpl->defeatedNpcs = oldDefeated;
        mImpl->collectedPickups = oldCollected;
        mImpl->openedContainers = oldOpened;
        return Fail(error, loadError);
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
        mImpl->weather = savedWeather;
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
        mImpl->rpg.activeEffects.clear();
        if (!savedActiveSpell.empty() && SelectSpell(savedActiveSpell)) {
            // selected saved spell
        } else {
            mImpl->PickDefaultSpell();
        }
    } else {
        mImpl->rpg.level = savedStats.level;
        mImpl->rpg.activeEffects.clear();
        if (mImpl->activeSpellId.empty())
            mImpl->PickDefaultSpell();
    }
    mImpl->knownTopics.clear();
    SetPlayerPosition(savedPos);
    SetPlayerAim(savedYaw, savedPitch);
    mImpl->magazineSize = kDefaultMagazineSize;
    mImpl->magazineAmmo = mImpl->magazineSize;
    mImpl->reloading = false;
    mImpl->reloadTimer = 0.0f;
    mImpl->recoilOffset = 0.0f;
    mImpl->hitMarkerTimer = 0.0f;
    mImpl->meleeCooldown = 0.0f;
    mImpl->dialogue = DialogueState{};
    ShowMessage("Loaded save");
    return true;
}

bool GameSession::QuickSave(std::string *error) { return Save("save.json", error); }
bool GameSession::QuickLoad(std::string *error) { return Load("save.json", error); }

int GameSession::MagazineAmmo() const { return mImpl->magazineAmmo; }
int GameSession::MagazineSize() const { return mImpl->magazineSize; }
bool GameSession::IsReloading() const { return mImpl->reloading; }
float GameSession::ReloadTimer() const { return mImpl->reloadTimer; }
float GameSession::RecoilOffset() const { return mImpl->recoilOffset; }
float GameSession::HitMarkerTimer() const { return mImpl->hitMarkerTimer; }
float GameSession::MeleeCooldown() const { return mImpl->meleeCooldown; }

const std::vector<NpcSnapshot> &GameSession::Npcs() const { return mImpl->npcSnapshots; }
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

} // namespace openck
