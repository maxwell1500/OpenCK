#include "io/GameManifest.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace openck {
namespace {

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

struct JsonReader {
    const std::string &text;
    size_t pos = 0;

    void SkipWs()
    {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
            ++pos;
    }

    bool Consume(char c)
    {
        SkipWs();
        if (pos < text.size() && text[pos] == c) {
            ++pos;
            return true;
        }
        return false;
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

    bool ParseString(std::string &out, std::string &error)
    {
        SkipWs();
        if (pos >= text.size() || text[pos] != '"')
            return Fail(error, "JSON string expected");
        ++pos;
        out.clear();
        while (pos < text.size()) {
            const char ch = text[pos++];
            if (ch == '"')
                return true;
            if (ch == '\\') {
                if (pos >= text.size())
                    return Fail(error, "unterminated JSON escape");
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
                    if (pos + 4 > text.size())
                        return Fail(error, "truncated JSON unicode escape");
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
                        else
                            return Fail(error, "invalid JSON unicode escape");
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return Fail(error, "invalid JSON escape");
                }
            } else if (static_cast<unsigned char>(ch) < 0x20u) {
                return Fail(error, "control character in JSON string");
            } else {
                out.push_back(ch);
            }
        }
        return Fail(error, "unterminated JSON string");
    }

    bool SkipValue(int depth, std::string &error)
    {
        if (depth > 32)
            return Fail(error, "JSON nesting too deep");
        SkipWs();
        if (pos >= text.size())
            return Fail(error, "unexpected end of JSON");
        const char ch = text[pos];
        if (ch == '"') {
            std::string unused;
            return ParseString(unused, error);
        }
        if (ch == '{' || ch == '[') {
            const char close = ch == '{' ? '}' : ']';
            ++pos;
            SkipWs();
            if (pos < text.size() && text[pos] == close) {
                ++pos;
                return true;
            }
            for (;;) {
                SkipWs();
                if (ch == '{') {
                    std::string key;
                    if (!ParseString(key, error))
                        return false;
                    if (!Consume(':'))
                        return Fail(error, "JSON ':' expected");
                }
                if (!SkipValue(depth + 1, error))
                    return false;
                SkipWs();
                if (pos < text.size() && text[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (pos < text.size() && text[pos] == close) {
                    ++pos;
                    return true;
                }
                return Fail(error, "JSON ',' or closing bracket expected");
            }
        }
        // number / true / false / null
        const size_t start = pos;
        while (pos < text.size() && (std::isalnum(static_cast<unsigned char>(text[pos])) || text[pos] == '-' ||
                                     text[pos] == '+' || text[pos] == '.'))
            ++pos;
        if (pos == start)
            return Fail(error, "invalid JSON value");
        return true;
    }

    bool ParseNumber(int &out, std::string &error)
    {
        SkipWs();
        const size_t start = pos;
        while (pos < text.size() &&
               (std::isdigit(static_cast<unsigned char>(text[pos])) || text[pos] == '-' || text[pos] == '+'))
            ++pos;
        if (pos == start)
            return Fail(error, "JSON number expected");
        out = std::atoi(text.substr(start, pos - start).c_str());
        return true;
    }
};

} // namespace

bool LoadGameManifest(const std::string &gameJsonPath, GameManifest &out, std::string &error)
{
    out = GameManifest{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(gameJsonPath), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open game manifest '" + gameJsonPath + "'");
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    JsonReader reader{text};
    reader.SkipWs();
    if (reader.pos >= text.size() || text[reader.pos] != '{')
        return Fail(error, "game.json must be a JSON object");
    ++reader.pos;
    reader.SkipWs();
    if (reader.pos < text.size() && text[reader.pos] == '}') {
        ++reader.pos;
    } else {
        for (;;) {
            std::string key;
            if (!reader.ParseString(key, error))
                return false;
            if (!reader.Consume(':'))
                return Fail(error, "game.json: ':' expected after key '" + key + "'");
            reader.SkipWs();
            if (key == "title" || key == "genre" || key == "plugin" || key == "dataDir" || key == "startCell") {
                std::string value;
                if (!reader.ParseString(value, error))
                    return false;
                if (key == "title") out.title = value;
                else if (key == "genre") out.genre = value;
                else if (key == "plugin") out.plugin = value;
                else if (key == "dataDir") out.dataDir = value;
                else out.startCell = value;
            } else if (key == "windowWidth" || key == "windowHeight") {
                int value = 0;
                if (!reader.ParseNumber(value, error))
                    return false;
                if (key == "windowWidth") out.windowWidth = value;
                else out.windowHeight = value;
            } else {
                if (!reader.SkipValue(0, error))
                    return false;
            }
            reader.SkipWs();
            if (reader.pos < text.size() && text[reader.pos] == ',') {
                ++reader.pos;
                continue;
            }
            if (reader.pos < text.size() && text[reader.pos] == '}') {
                ++reader.pos;
                break;
            }
            return Fail(error, "game.json: ',' or '}' expected");
        }
    }
    reader.SkipWs();
    if (reader.pos != text.size())
        return Fail(error, "game.json has trailing characters");

    if (out.plugin.empty())
        return Fail(error, "game.json does not specify a 'plugin' field");
    if (out.dataDir.empty())
        out.dataDir = "Data";
    if (out.windowWidth < 320 || out.windowWidth > 7680)
        out.windowWidth = 1280;
    if (out.windowHeight < 240 || out.windowHeight > 4320)
        out.windowHeight = 720;

    std::error_code ec;
    const std::filesystem::path manifestAbs = std::filesystem::absolute(std::filesystem::u8path(gameJsonPath), ec);
    out.manifestPath = (ec ? std::filesystem::u8path(gameJsonPath) : manifestAbs).lexically_normal().generic_u8string();
    const std::filesystem::path baseDir = std::filesystem::u8path(out.manifestPath).parent_path();
    std::filesystem::path dataDir = std::filesystem::u8path(out.dataDir);
    if (dataDir.is_relative())
        dataDir = baseDir / dataDir;
    dataDir = dataDir.lexically_normal();
    out.dataDirPath = dataDir.generic_u8string();

    std::filesystem::path plugin = std::filesystem::u8path(out.plugin);
    std::filesystem::path resolvedPlugin;
    if (plugin.is_absolute()) {
        resolvedPlugin = plugin;
    } else {
        resolvedPlugin = dataDir / plugin;
        if (!std::filesystem::exists(resolvedPlugin, ec)) {
            const std::filesystem::path inManifest = baseDir / plugin;
            if (std::filesystem::exists(inManifest, ec))
                resolvedPlugin = inManifest;
        }
    }
    out.pluginPath = resolvedPlugin.lexically_normal().generic_u8string();
    return true;
}

} // namespace openck
