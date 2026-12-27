#include "ownershipguardcore.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace openck {
namespace {

namespace fs = std::filesystem;

std::string TrimAscii(std::string s)
{
    size_t begin = 0;
    while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin])))
        ++begin;
    size_t end = s.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1])))
        --end;
    return s.substr(begin, end - begin);
}

std::string NormalizeBaseName(const std::string &fileName)
{
    std::string normalized = fileName;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const size_t slash = normalized.find_last_of('/');
    if (slash != std::string::npos)
        normalized = normalized.substr(slash + 1);
    normalized = TrimAscii(normalized);
    for (char &ch : normalized)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return normalized;
}

std::string BaseNameOnly(const std::string &path)
{
    std::string normalized = path;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const size_t slash = normalized.find_last_of('/');
    if (slash != std::string::npos)
        normalized = normalized.substr(slash + 1);
    return TrimAscii(normalized);
}

const std::unordered_map<std::string, std::string> &ReservedMasterTable()
{
    static const std::unordered_map<std::string, std::string> table = {
        {"morrowind.esm", "Morrowind"},
        {"tribunal.esm", "Morrowind"},
        {"bloodmoon.esm", "Morrowind"},
        {"oblivion.esm", "Oblivion"},
        {"dlcshiveringisles.esp", "Oblivion"},
        {"knights.esp", "Oblivion"},
        {"skyrim.esm", "Skyrim"},
        {"update.esm", "Skyrim"},
        {"dawnguard.esm", "Skyrim"},
        {"hearthfires.esm", "Skyrim"},
        {"dragonborn.esm", "Skyrim"},
        {"fallout3.esm", "Fallout3"},
        {"anchorage.esm", "Fallout3"},
        {"thepitt.esm", "Fallout3"},
        {"brokensteel.esm", "Fallout3"},
        {"pointlookout.esm", "Fallout3"},
        {"zeta.esm", "Fallout3"},
        {"falloutnv.esm", "FalloutNewVegas"},
        {"deadmoney.esm", "FalloutNewVegas"},
        {"honesthearts.esm", "FalloutNewVegas"},
        {"oldworldblues.esm", "FalloutNewVegas"},
        {"lonesomeroad.esm", "FalloutNewVegas"},
        {"gunrunnersarsenal.esm", "FalloutNewVegas"},
        {"fallout4.esm", "Fallout4"},
        {"dlcrobot.esm", "Fallout4"},
        {"dlcworkshop01.esm", "Fallout4"},
        {"dlcworkshop02.esm", "Fallout4"},
        {"dlcworkshop03.esm", "Fallout4"},
        {"dlccoast.esm", "Fallout4"},
        {"dlcnukaworld.esm", "Fallout4"},
        {"starfield.esm", "Starfield"},
        {"shatteredspace.esm", "Starfield"},
        {"oldmars.esm", "Starfield"},
        {"constellation.esm", "Starfield"},
        {"sfbgs003.esm", "Starfield"},
        {"sfbgs004.esm", "Starfield"},
        {"sfbgs006.esm", "Starfield"},
        {"sfbgs007.esm", "Starfield"},
        {"sfbgs008.esm", "Starfield"},
    };
    return table;
}

std::string GameDisplayName(const std::string &game)
{
    if (game == "Morrowind") return "The Elder Scrolls III: Morrowind";
    if (game == "Oblivion") return "The Elder Scrolls IV: Oblivion";
    if (game == "Skyrim") return "The Elder Scrolls V: Skyrim";
    if (game == "Fallout3") return "Fallout 3";
    if (game == "FalloutNewVegas") return "Fallout: New Vegas";
    if (game == "Fallout4") return "Fallout 4";
    if (game == "Starfield") return "Starfield";
    return game;
}

std::string ExpectedPrimaryMaster(const std::string &game)
{
    if (game == "Morrowind") return "Morrowind.esm";
    if (game == "Oblivion") return "Oblivion.esm";
    if (game == "Skyrim") return "Skyrim.esm";
    if (game == "Fallout3") return "Fallout3.esm";
    if (game == "FalloutNewVegas") return "FalloutNV.esm";
    if (game == "Fallout4") return "Fallout4.esm";
    if (game == "Starfield") return "Starfield.esm";
    return {};
}

std::vector<std::string> ExpectedExeNames(const std::string &game)
{
    if (game == "Morrowind") return {"Morrowind.exe"};
    if (game == "Oblivion") return {"Oblivion.exe", "OblivionRemastered-Win64-Shipping.exe", "OblivionRemastered.exe"};
    if (game == "Skyrim") return {"TESV.exe", "SkyrimSE.exe"};
    if (game == "Fallout3") return {"Fallout3.exe"};
    if (game == "FalloutNewVegas") return {"FalloutNV.exe"};
    if (game == "Fallout4") return {"Fallout4.exe"};
    if (game == "Starfield") return {"Starfield.exe"};
    return {};
}

uint16_t ReadU16LE(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32LE(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::string CleanMasterPath(const uint8_t *data, size_t size)
{
    std::string raw(reinterpret_cast<const char *>(data), size);
    while (!raw.empty() && raw.back() == '\0')
        raw.pop_back();
    std::replace(raw.begin(), raw.end(), '\\', '/');
    return BaseNameOnly(raw);
}

std::string NormalizeDir(const std::string &path)
{
    if (path.empty())
        return {};
    fs::path p = fs::u8path(path);
    std::string out = p.lexically_normal().generic_u8string();
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    for (char &ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool FileExistsCaseInsensitive(const fs::path &dir, const std::string &name)
{
    std::error_code ec;
    if (dir.empty() || name.empty())
        return false;
    if (fs::is_regular_file(dir / fs::u8path(name), ec))
        return true;
    const std::string target = NormalizeBaseName(name);
    fs::directory_iterator it(dir, ec);
    if (ec)
        return false;
    for (const fs::directory_entry &entry : it) {
        if (!entry.is_regular_file(ec))
            continue;
        if (NormalizeBaseName(entry.path().filename().u8string()) == target)
            return true;
    }
    return false;
}

bool HasPrimaryMaster(const std::string &game, const std::string &dataPath)
{
    return FileExistsCaseInsensitive(fs::u8path(dataPath), ExpectedPrimaryMaster(game));
}

bool HasRetailExecutable(const std::string &game, const std::string &programDir, const std::string &dataPath)
{
    std::vector<fs::path> searchDirs;
    if (!programDir.empty())
        searchDirs.push_back(fs::u8path(programDir));
    if (!dataPath.empty()) {
        fs::path parent = fs::u8path(dataPath).parent_path();
        if (!parent.empty())
            searchDirs.push_back(parent);
    }
    for (const fs::path &dir : searchDirs) {
        for (const std::string &exe : ExpectedExeNames(game)) {
            if (FileExistsCaseInsensitive(dir, exe))
                return true;
        }
    }
    return false;
}

bool GameIdSatisfies(const std::string &installed, const std::string &required)
{
    if (required.empty())
        return true;
    if (installed == required)
        return true;
    if (required == "Skyrim")
        return installed == "Skyrim";
    return false;
}

struct DetectedInstall {
    std::string game;
    std::string programDir;
    std::string dataPath;
    std::string displayName;
    std::string source;
};

bool ReadTextFile(const fs::path &path, std::string &out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return true;
}

std::string ExtractRegex(const std::string &text, const std::regex &rx)
{
    std::smatch match;
    if (std::regex_search(text, match, rx) && match.size() > 1)
        return match[1].str();
    return {};
}

#ifdef _WIN32

std::string WideToUtf8(const std::wstring &wide)
{
    if (wide.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                         nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string &utf8)
{
    if (utf8.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), size);
    return out;
}

bool ReadRegistryString(HKEY root, const std::wstring &subKey, const std::wstring &valueName, std::string &out)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key, valueName.c_str(), nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || bytes == 0) {
        RegCloseKey(key);
        return false;
    }
    std::wstring buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    DWORD actual = bytes;
    if (RegQueryValueExW(key, valueName.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(buffer.data()), &actual) !=
        ERROR_SUCCESS) {
        RegCloseKey(key);
        return false;
    }
    RegCloseKey(key);
    while (!buffer.empty() && buffer.back() == L'\0')
        buffer.pop_back();
    if (type == REG_EXPAND_SZ) {
        const DWORD needed = ExpandEnvironmentStringsW(buffer.c_str(), nullptr, 0);
        if (needed > 0) {
            std::wstring expanded(needed, L'\0');
            const DWORD written = ExpandEnvironmentStringsW(buffer.c_str(), expanded.data(), needed);
            if (written > 0 && written <= needed)
                buffer = expanded;
            while (!buffer.empty() && buffer.back() == L'\0')
                buffer.pop_back();
        }
    }
    out = WideToUtf8(buffer);
    return !out.empty();
}

std::vector<std::wstring> EnumerateRegistrySubkeys(HKEY root, const std::wstring &subKey)
{
    std::vector<std::wstring> out;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return out;
    for (DWORD index = 0; index < 4096; ++index) {
        wchar_t name[512];
        DWORD length = 512;
        const LONG result = RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (result != ERROR_SUCCESS)
            break;
        out.emplace_back(name, length);
    }
    RegCloseKey(key);
    return out;
}

std::vector<std::string> CollectSteamLibraryRoots()
{
    std::vector<std::string> roots;
    std::unordered_set<std::string> seen;
    auto addRoot = [&](std::string path) {
        if (path.empty())
            return;
        std::replace(path.begin(), path.end(), '\\', '/');
        std::error_code ec;
        if (!fs::is_directory(fs::u8path(path), ec))
            return;
        const std::string key = NormalizeDir(path);
        if (seen.insert(key).second)
            roots.push_back(path);
    };

    std::vector<std::string> steamBases;
    std::string value;
    if (ReadRegistryString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", value))
        steamBases.push_back(value);
    if (ReadRegistryString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", value))
        steamBases.push_back(value);
    if (ReadRegistryString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", value))
        steamBases.push_back(value);

    static const std::regex pathRx("\"path\"\\s+\"([^\"]+)\"", std::regex::icase);
    for (const std::string &base : steamBases) {
        addRoot(base);
        std::string vdf;
        if (!ReadTextFile(fs::u8path(base) / "steamapps" / "libraryfolders.vdf", vdf))
            continue;
        for (std::sregex_iterator it(vdf.begin(), vdf.end(), pathRx), end; it != end; ++it) {
            std::string libPath = (*it)[1].str();
            std::string unescaped;
            for (size_t i = 0; i < libPath.size(); ++i) {
                if (libPath[i] == '\\' && i + 1 < libPath.size() && libPath[i + 1] == '\\') {
                    unescaped.push_back('\\');
                    ++i;
                } else {
                    unescaped.push_back(libPath[i]);
                }
            }
            std::replace(unescaped.begin(), unescaped.end(), '\\', '/');
            addRoot(unescaped);
        }
    }
    return roots;
}

struct SteamApp {
    int appId;
    const char *game;
};

std::vector<DetectedInstall> ScanSteamInstalls()
{
    static const SteamApp kApps[] = {
        {22320, "Morrowind"},   {22330, "Oblivion"},     {900883, "Oblivion"},  {72850, "Skyrim"},
        {489830, "Skyrim"},     {611670, "Skyrim"},      {22300, "Fallout3"},   {22370, "Fallout3"},
        {22380, "FalloutNewVegas"}, {22490, "FalloutNewVegas"}, {377160, "Fallout4"}, {611660, "Fallout4"},
        {1716740, "Starfield"},
    };
    static const std::regex installDirRx("\"installdir\"\\s+\"([^\"]+)\"", std::regex::icase);
    static const std::regex stateFlagsRx("\"StateFlags\"\\s+\"([0-9]+)\"", std::regex::icase);
    static const std::regex nameRx("\"name\"\\s+\"([^\"]+)\"", std::regex::icase);

    std::vector<DetectedInstall> out;
    for (const std::string &root : CollectSteamLibraryRoots()) {
        const fs::path steamApps = fs::u8path(root) / "steamapps";
        std::error_code ec;
        if (!fs::is_directory(steamApps, ec))
            continue;
        for (const SteamApp &app : kApps) {
            const fs::path acfPath = steamApps / ("appmanifest_" + std::to_string(app.appId) + ".acf");
            std::string text;
            if (!ReadTextFile(acfPath, text))
                continue;
            const std::string installDir = ExtractRegex(text, installDirRx);
            const std::string stateText = ExtractRegex(text, stateFlagsRx);
            if (installDir.empty() || stateText.empty())
                continue;
            unsigned long stateFlags = 0;
            try {
                stateFlags = std::stoul(stateText);
            } catch (...) {
                continue;
            }
            if ((stateFlags & 4ul) == 0)
                continue;
            const fs::path fullInstall = steamApps / "common" / fs::u8path(installDir);
            if (!fs::is_directory(fullInstall, ec))
                continue;
            const std::string game = app.game;
            const std::string dataLeaf = game == "Morrowind" ? "Data Files" : "Data";
            const std::string programDir = fullInstall.generic_u8string();
            const std::string dataPath = (fullInstall / fs::u8path(dataLeaf)).generic_u8string();
            if (!HasRetailExecutable(game, programDir, dataPath) || !HasPrimaryMaster(game, dataPath))
                continue;
            DetectedInstall inst;
            inst.game = game;
            inst.programDir = programDir;
            inst.dataPath = dataPath;
            const std::string displayName = ExtractRegex(text, nameRx);
            inst.displayName = displayName.empty() ? GameDisplayName(game) : displayName;
            inst.source = "Steam";
            out.push_back(std::move(inst));
        }
    }
    return out;
}

void TryRegisterRegistryPath(const std::string &rawPath, const std::string &source, std::vector<DetectedInstall> &out,
                             std::unordered_set<std::string> &seenData)
{
    if (rawPath.empty())
        return;
    std::string path = rawPath;
    std::replace(path.begin(), path.end(), '\\', '/');
    std::error_code ec;
    fs::path root = fs::u8path(path);
    if (!fs::is_directory(root, ec))
        return;
    std::string rootLower = NormalizeBaseName(path);
    if (rootLower == "data" || rootLower == "data files") {
        fs::path parent = root.parent_path();
        if (!parent.empty())
            root = parent;
    }
    const std::string programDir = root.generic_u8string();
    static const char *kGames[] = {"Morrowind", "Oblivion", "Skyrim", "Fallout3", "FalloutNewVegas", "Fallout4",
                                   "Starfield"};
    for (const char *gamePtr : kGames) {
        const std::string game = gamePtr;
        const fs::path dataLeaf = game == "Morrowind" ? "Data Files" : "Data";
        const std::string dataPath = (root / dataLeaf).generic_u8string();
        if (!fs::is_directory(fs::u8path(dataPath), ec))
            continue;
        if (!HasRetailExecutable(game, programDir, dataPath) || !HasPrimaryMaster(game, dataPath))
            continue;
        const std::string normData = NormalizeDir(dataPath);
        if (!seenData.insert(normData).second)
            continue;
        DetectedInstall inst;
        inst.game = game;
        inst.programDir = programDir;
        inst.dataPath = dataPath;
        inst.displayName = GameDisplayName(game);
        inst.source = source;
        out.push_back(std::move(inst));
    }
}

void ScanXboxGamesInstalls(std::vector<DetectedInstall> &out, std::unordered_set<std::string> &seenData)
{
    auto tryCandidate = [&](const fs::path &programPath) {
        std::error_code ec;
        if (!fs::is_directory(programPath, ec))
            return;
        const std::string programDir = programPath.generic_u8string();
        static const char *kGames[] = {"Morrowind", "Oblivion", "Skyrim", "Fallout3", "FalloutNewVegas", "Fallout4",
                                       "Starfield"};
        for (const char *gamePtr : kGames) {
            const std::string game = gamePtr;
            const fs::path dataLeaf = game == "Morrowind" ? "Data Files" : "Data";
            const std::string dataPath = (programPath / dataLeaf).generic_u8string();
            if (!fs::is_directory(fs::u8path(dataPath), ec))
                continue;
            if (!HasRetailExecutable(game, programDir, dataPath) || !HasPrimaryMaster(game, dataPath))
                continue;
            const std::string normData = NormalizeDir(dataPath);
            if (!seenData.insert(normData).second)
                continue;
            DetectedInstall inst;
            inst.game = game;
            inst.programDir = programDir;
            inst.dataPath = dataPath;
            inst.displayName = GameDisplayName(game);
            inst.source = "XboxGames";
            out.push_back(std::move(inst));
        }
    };

    const DWORD drives = GetLogicalDrives();
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        if ((drives & (1u << (letter - L'A'))) == 0)
            continue;
        wchar_t driveRoot[4] = {letter, L':', L'\\', L'\0'};
        if (GetDriveTypeW(driveRoot) != DRIVE_FIXED)
            continue;
        std::wstring root;
        root.push_back(letter);
        root += L":\\XboxGames";
        std::error_code ec;
        const fs::path xboxRoot(root);
        if (!fs::is_directory(xboxRoot, ec))
            continue;
        for (fs::directory_iterator gameIt(xboxRoot, ec), end; !ec && gameIt != end; gameIt.increment(ec)) {
            if (!gameIt->is_directory(ec))
                continue;
            const fs::path content = gameIt->path() / "Content";
            if (!fs::is_directory(content, ec))
                continue;
            tryCandidate(content);
            std::error_code childEc;
            for (fs::directory_iterator variantIt(content, childEc), childEnd; !childEc && variantIt != childEnd;
                 variantIt.increment(childEc)) {
                if (variantIt->is_directory(childEc))
                    tryCandidate(variantIt->path());
            }
        }
    }
}

void ScanRegistryInstalls(std::vector<DetectedInstall> &out, std::unordered_set<std::string> &seenData)
{
    auto scanChildKeyPaths = [&](HKEY root, const wchar_t *subKey, const std::vector<std::wstring> &valueNames,
                                 const std::string &source) {
        for (const std::wstring &child : EnumerateRegistrySubkeys(root, subKey)) {
            const std::wstring full = std::wstring(subKey) + L"\\" + child;
            for (const std::wstring &valueName : valueNames) {
                std::string value;
                if (!ReadRegistryString(root, full, valueName, value))
                    continue;
                if (valueName == L"DisplayIcon") {
                    const size_t comma = value.find(',');
                    if (comma != std::string::npos)
                        value = value.substr(0, comma);
                    value = TrimAscii(value);
                    if (value.size() > 1 && value.front() == '"' && value.back() == '"')
                        value = value.substr(1, value.size() - 2);
                    const std::string lower = NormalizeBaseName(value);
                    if (lower.size() > 4 && lower.substr(lower.size() - 4) == ".exe")
                        value = fs::u8path(value).parent_path().generic_u8string();
                    else
                        continue;
                }
                TryRegisterRegistryPath(value, source, out, seenData);
            }
        }
    };

    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games", {L"path", L"PATH"}, "GOG");
    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\GOG.com\\Games", {L"path", L"PATH"}, "GOG");
    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Bethesda Softworks", {L"Installed Path"},
                      "BethesdaRegistry");
    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Bethesda Softworks", {L"Installed Path"}, "BethesdaRegistry");
    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                      {L"InstallLocation", L"InstallSource", L"DisplayIcon"}, "UninstallRegistry");
    scanChildKeyPaths(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                      {L"InstallLocation", L"InstallSource", L"DisplayIcon"}, "UninstallRegistry");
}

#endif

std::vector<DetectedInstall> ScanLicensedInstallsInternal()
{
    std::vector<DetectedInstall> out;
    std::unordered_set<std::string> seenData;
#ifdef _WIN32
    for (DetectedInstall &inst : ScanSteamInstalls()) {
        const std::string key = NormalizeDir(inst.dataPath);
        if (seenData.insert(key).second)
            out.push_back(std::move(inst));
    }
    ScanRegistryInstalls(out, seenData);
    ScanXboxGamesInstalls(out, seenData);
#endif
    return out;
}

} // namespace

namespace ownership {

bool IsReservedRetailMasterName(const std::string &fileName)
{
    return !RequiredGameForMaster(fileName).empty();
}

std::string RequiredGameForMaster(const std::string &fileName)
{
    const std::string base = NormalizeBaseName(fileName);
    if (base.empty())
        return {};
    const auto &table = ReservedMasterTable();
    const auto it = table.find(base);
    return it == table.end() ? std::string() : it->second;
}

Inspection InspectPluginDependencies(const std::string &pluginPath)
{
    Inspection result;
    const fs::path path = fs::u8path(pluginPath);
    result.pluginFileName = path.filename().u8string();
    if (TrimAscii(pluginPath).empty()) {
        result.error = "Plugin path is empty.";
        return result;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file || !fs::is_regular_file(path)) {
        result.error = "Unable to open plugin file '" + pluginPath + "'.";
        return result;
    }
    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < 16) {
        result.error = "Plugin file '" + pluginPath + "' is too small to contain a valid header.";
        return result;
    }
    file.seekg(0, std::ios::beg);
    uint8_t header[24] = {};
    file.read(reinterpret_cast<char *>(header), sizeof(header));
    const std::streamsize headerRead = file.gcount();
    if (headerRead < 16) {
        result.error = "Failed to read plugin header from '" + pluginPath + "'.";
        return result;
    }
    const bool isTes3 = std::memcmp(header, "TES3", 4) == 0;
    const bool isTes4 = std::memcmp(header, "TES4", 4) == 0;
    if (!isTes3 && !isTes4) {
        result.error = "Plugin '" + result.pluginFileName + "' does not start with a TES3 or TES4 header.";
        return result;
    }
    result.isTes3 = isTes3;
    result.fileFlags = ReadU32LE(header + 8);
    const uint32_t recSize = ReadU32LE(header + 4);
    std::streamoff bodyOffset = 16;
    if (isTes4) {
        if (headerRead < 24) {
            result.error = "TES4 header in '" + result.pluginFileName + "' is truncated.";
            return result;
        }
        bodyOffset = std::memcmp(header + 20, "HEDR", 4) == 0 ? 20 : 24;
    }
    if (bodyOffset > fileSize) {
        result.error = "Plugin header offset exceeds file size in '" + result.pluginFileName + "'.";
        return result;
    }
    const uint64_t available = static_cast<uint64_t>(fileSize - bodyOffset);
    const uint64_t bodyLen = std::min<uint64_t>(static_cast<uint64_t>(recSize), available);
    const auto readAt = [&](uint64_t offset, uint8_t *dst, size_t count) -> bool {
        if (bodyOffset + static_cast<std::streamoff>(offset) > fileSize)
            return false;
        file.clear();
        file.seekg(bodyOffset + static_cast<std::streamoff>(offset), std::ios::beg);
        file.read(reinterpret_cast<char *>(dst), static_cast<std::streamsize>(count));
        return static_cast<size_t>(file.gcount()) == count;
    };
    constexpr uint64_t kMaxMasterNameBytes = 65536;

    uint64_t pos = 0;
    uint32_t pendingExtendedSize = 0;
    while (pos < bodyLen) {
        if (isTes3) {
            if (pos + 8 > bodyLen)
                break;
            uint8_t recHeader[8] = {};
            if (!readAt(pos, recHeader, sizeof(recHeader)))
                break;
            const uint32_t subSize = ReadU32LE(recHeader + 4);
            pos += 8;
            const uint64_t actual = std::min<uint64_t>(subSize, bodyLen - pos);
            if (std::memcmp(recHeader, "MAST", 4) == 0 && actual > 0) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(actual, kMaxMasterNameBytes));
                std::vector<uint8_t> payload(n);
                if (readAt(pos, payload.data(), n)) {
                    const std::string name = CleanMasterPath(payload.data(), n);
                    if (!name.empty())
                        result.masterNames.push_back(name);
                }
            }
            pos += actual;
        } else {
            if (pos + 6 > bodyLen)
                break;
            uint8_t subHeader[6] = {};
            if (!readAt(pos, subHeader, sizeof(subHeader)))
                break;
            if (std::memcmp(subHeader, "GRUP", 4) == 0)
                break;
            uint32_t subSize = ReadU16LE(subHeader + 4);
            pos += 6;
            if (pendingExtendedSize != 0 && subSize == 0) {
                subSize = pendingExtendedSize;
                pendingExtendedSize = 0;
            }
            if (std::memcmp(subHeader, "XXXX", 4) == 0 && subSize == 4 && pos + 4 <= bodyLen) {
                uint8_t ext[4] = {};
                if (!readAt(pos, ext, 4))
                    break;
                pendingExtendedSize = ReadU32LE(ext);
                pos += 4;
                continue;
            }
            const uint64_t actual = std::min<uint64_t>(subSize, bodyLen - pos);
            if (std::memcmp(subHeader, "MAST", 4) == 0 && actual > 0) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(actual, kMaxMasterNameBytes));
                std::vector<uint8_t> payload(n);
                if (readAt(pos, payload.data(), n)) {
                    const std::string name = CleanMasterPath(payload.data(), n);
                    if (!name.empty())
                        result.masterNames.push_back(name);
                }
            }
            pos += actual;
        }
    }
    result.readable = true;
    return result;
}

std::vector<Install> ScanLicensedInstalls()
{
    std::vector<Install> out;
    for (const DetectedInstall &inst : ScanLicensedInstallsInternal()) {
        Install pub;
        pub.game = inst.game;
        pub.programDir = inst.programDir;
        pub.dataPath = inst.dataPath;
        pub.displayName = inst.displayName;
        pub.source = inst.source;
        out.push_back(std::move(pub));
    }
    return out;
}

CheckResult VerifyExecutionAllowed(const std::string &pluginPath,
                                   const InstallScannerFn &customScanner)
{
    CheckResult out;
    const Inspection inspection = InspectPluginDependencies(pluginPath);
    if (!inspection.readable) {
        out.allowed = false;
        out.reason = inspection.error.empty() ? "Unable to inspect plugin '" + pluginPath + "'." : inspection.error;
        return out;
    }

    struct Requirement {
        std::string name;
        std::string game;
    };
    std::vector<Requirement> requirements;
    std::unordered_set<std::string> seenNames;
    auto addRequirement = [&](const std::string &name) {
        if (name.empty())
            return;
        const std::string game = RequiredGameForMaster(name);
        if (game.empty())
            return;
        const std::string key = NormalizeBaseName(name);
        if (!seenNames.insert(key).second)
            return;
        requirements.push_back({name, game});
    };

    addRequirement(inspection.pluginFileName);
    std::error_code ec;
    const fs::path canonical = fs::weakly_canonical(fs::u8path(pluginPath), ec);
    if (!ec && !canonical.empty())
        addRequirement(canonical.filename().u8string());
    for (const std::string &master : inspection.masterNames)
        addRequirement(master);

    if (requirements.empty()) {
        out.allowed = true;
        out.retailRequired = false;
        out.reason = "Original standalone plugin '" + inspection.pluginFileName + "' requires no retail base game.";
        return out;
    }

    out.retailRequired = true;
    std::vector<DetectedInstall> installs;
    if (customScanner) {
        for (const Install &src : customScanner()) {
            DetectedInstall inst;
            inst.game = src.game;
            inst.programDir = src.programDir;
            inst.dataPath = src.dataPath;
            inst.displayName = src.displayName;
            inst.source = src.source;
            installs.push_back(std::move(inst));
        }
    } else {
        installs = ScanLicensedInstallsInternal();
    }
    for (const Requirement &req : requirements) {
        const DetectedInstall *matched = nullptr;
        for (const DetectedInstall &inst : installs) {
            if (GameIdSatisfies(inst.game, req.game)) {
                matched = &inst;
                break;
            }
        }
        if (matched == nullptr) {
            out.allowed = false;
            out.requiredGame = req.game;
            out.matchedRetailMaster = req.name;
            out.reason = "Retail ownership check failed: plugin '" + inspection.pluginFileName + "' requires '" +
                         req.name + "' (" + GameDisplayName(req.game) +
                         "), but no licensed local installation of " + GameDisplayName(req.game) + " was verified.";
            return out;
        }
        if (out.matchedRetailMaster.empty()) {
            out.requiredGame = req.game;
            out.matchedRetailMaster = req.name;
            out.matchedInstallPath = matched->dataPath.empty() ? matched->programDir : matched->dataPath;
            out.verificationSource = matched->source;
        }
    }
    out.allowed = true;
    out.reason = "Verified licensed " + GameDisplayName(out.requiredGame) + " installation (" +
                 (out.verificationSource.empty() ? std::string("Verified") : out.verificationSource) + ") for '" +
                 out.matchedRetailMaster + "'.";
    return out;
}

} // namespace ownership
} // namespace openck
