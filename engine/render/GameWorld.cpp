#include "render/GameWorld.hpp"
#include "game/SpaceshipSystem.hpp"
#include "io/MaterialReader.hpp"
#include "io/MeshReader.hpp"
#include "io/SptReader.hpp"
#include "render/CharacterAssembly.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace openck {

float GameUnitToMetersForEsm(const EsmPlugin &esm)
{
    return esm.format == EsmPlugin::Starfield ? 1.0f : kNifGameUnitToMeters;
}

float CellUnitsForEsm(const EsmPlugin &esm)
{
    if (esm.format == EsmPlugin::Starfield)
        return 100.0f;
    return EsmPlugin::IsTes4Family(esm.format) ? 4096.0f : 8192.0f;
}

namespace {

constexpr float kCellUnits = 8192.0f;
constexpr float kCellCenterOffset = 4096.0f;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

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

Quat Multiply(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat Conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

Vec3 GameToEnginePoint(Vec3 p, float scale = kNifGameUnitToMeters)
{
    return {p.x * scale, p.z * scale, -p.y * scale};
}

Quat EngineQuatFromGameEuler(Vec3 r)
{
    // TES3 ESM Euler rotations use the opposite sign around each axis relative to
    // a right-handed engine basis (OpenMW negates all three angles too).
    const Quat qx = Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -r.x);
    const Quat qy = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, -r.y);
    const Quat qz = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, -r.z);
    const Quat qg = Multiply(qx, Multiply(qy, qz));
    const Quat qe{qg.x, qg.z, -qg.y, qg.w};
    const float len = std::sqrt(qe.x * qe.x + qe.y * qe.y + qe.z * qe.z + qe.w * qe.w);
    if (len <= 1.0e-8f)
        return Quat{};
    return {qe.x / len, qe.y / len, qe.z / len, qe.w / len};
}

Quat RefEngineRotation(const EsmRef &ref)
{
    if (ref.hasEngineRotation) {
        const Quat q{ref.engineRotation[0], ref.engineRotation[1], ref.engineRotation[2], ref.engineRotation[3]};
        const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        return len > 1e-8f ? Quat{q.x / len, q.y / len, q.z / len, q.w / len} : Quat{};
    }
    return EngineQuatFromGameEuler(ref.rotation);
}

bool IsDynamicPickupType(const std::string &type)
{
    return type == "WEAP" || type == "ARMO" || type == "ALCH" || type == "AMMO" || type == "MISC" ||
           type == "BOOK" || type == "INGR" || type == "CLOT" || type == "LOCK" || type == "PROB" ||
           type == "REPA" || type == "APPA";
}

bool IsHiddenMarkerBase(const EsmObject &base)
{
    std::string id = base.editorId;
    std::string model = base.modelPath;
    for (char &ch : id)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (char &ch : model)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (id == "prisonmarker" || id == "divinemarker" || id == "templemarker" || id == "northmarker")
        return true;
    // Editor-only marker bases/models (XMarker, COC/map/critter/civil-war markers,
    // wall-lean/placement markers) have no diffuse texture and render as debug boxes.
    if (model.find("marker") != std::string::npos)
        return true;
    const std::string &type = base.type;
    if (type == "STAT" || type == "DOOR" || type == "FURN" || type == "ACTI" || type == "MSTT")
        return id.find("marker") != std::string::npos;
    return false;
}

void ScaleBhkBody(BhkBodyDesc &body, float scale)
{
    if (scale == 1.0f)
        return;
    body.position = {body.position.x * scale, body.position.y * scale, body.position.z * scale};
    body.shape.halfExtents = {body.shape.halfExtents.x * scale, body.shape.halfExtents.y * scale,
                              body.shape.halfExtents.z * scale};
    body.shape.radius *= scale;
    body.shape.radius1 *= scale;
    body.shape.radius2 *= scale;
    body.shape.pointA = {body.shape.pointA.x * scale, body.shape.pointA.y * scale, body.shape.pointA.z * scale};
    body.shape.pointB = {body.shape.pointB.x * scale, body.shape.pointB.y * scale, body.shape.pointB.z * scale};
    for (Vec3 &p : body.shape.points)
        p = {p.x * scale, p.y * scale, p.z * scale};
}

bool IsVisualOnlyDecor(const EsmObject &base)
{
    if (base.type == "LIGH")
        return true;
    if (base.type != "STAT" && base.type != "ACTI")
        return false;
    std::string key = base.editorId + " " + base.modelPath;
    for (char &ch : key)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    static const char *const kTokens[] = {"rug",  "carpet", "tapestry", "banner", "curtain",
                                          "cobweb", "clothesline", "decor"};
    for (const char *token : kTokens) {
        if (key.find(token) != std::string::npos)
            return true;
    }
    return false;
}

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

uint32_t HashString(const std::string &s)
{
    uint32_t h = 2166136261u;
    for (const unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

bool FileExists(const std::string &path)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec);
}

std::string NormalizeRelAssetPath(const std::string &raw)
{
    std::string rel = raw;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    while (!rel.empty() && rel.front() == '/')
        rel.erase(rel.begin());
    return rel;
}

bool HasSafeRelPath(const std::string &rel)
{
    if (rel.empty())
        return false;
    size_t start = 0;
    while (start <= rel.size()) {
        const size_t slash = rel.find('/', start);
        const size_t len = (slash == std::string::npos) ? (rel.size() - start) : (slash - start);
        if (len == 2 && rel[start] == '.' && rel[start + 1] == '.')
            return false;
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return true;
}

bool EndsWithInsensitive(const std::string &value, const std::string &suffix)
{
    if (value.size() < suffix.size())
        return false;
    const size_t off = value.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(value[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i])))
            return false;
    }
    return true;
}

bool ReadLooseFileBytes(const std::string &path, std::vector<uint8_t> &out)
{
    out.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return false;
    file.seekg(0, std::ios::end);
    const std::streamoff len = file.tellg();
    if (len <= 0)
        return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(len));
    return static_cast<bool>(file.read(reinterpret_cast<char *>(out.data()), len));
}

bool LoosePathMayExist(const GameWorld &world, const std::string &dataDir, const std::string &rel)
{
    if (!world.looseDirScanned || dataDir != world.manifest.dataDirPath)
        return true;
    const size_t slash = rel.find('/');
    if (slash == std::string::npos)
        return true;
    return world.existingLooseTopDirs.find(LowerAscii(rel.substr(0, slash))) !=
           world.existingLooseTopDirs.end();
}

bool ExtractFromArchiveIndex(const GameWorld &world, const std::string &cand,
                             std::vector<uint8_t> &outBytes, std::string &outSource)
{
    const std::string key = LowerAscii(cand);
    if (!world.ba2Index.empty()) {
        const auto it = world.ba2Index.find(key);
        if (it != world.ba2Index.end() && it->second < world.ba2Archives.size()) {
            const Ba2Reader &archive = world.ba2Archives[it->second];
            if (archive.Extract(cand, outBytes, nullptr)) {
                outSource = archive.Path() + ":" + cand;
                return true;
            }
        }
    } else {
        for (const Ba2Reader &archive : world.ba2Archives) {
            if (archive.Extract(cand, outBytes, nullptr)) {
                outSource = archive.Path() + ":" + cand;
                return true;
            }
        }
    }
    if (!world.bsaIndex.empty()) {
        const auto it = world.bsaIndex.find(key);
        if (it != world.bsaIndex.end() && it->second < world.bsaArchives.size()) {
            const BsaReader &archive = world.bsaArchives[it->second];
            if (archive.Extract(cand, outBytes, nullptr)) {
                outSource = archive.Path() + ":" + cand;
                return true;
            }
        }
    } else {
        for (const BsaReader &archive : world.bsaArchives) {
            if (archive.Extract(cand, outBytes, nullptr)) {
                outSource = archive.Path() + ":" + cand;
                return true;
            }
        }
    }
    return false;
}

bool TryLoadAssetBytes(const std::string &rawRel, const std::string &extraPrefix,
                       const std::string &dataDir, const GameWorld &world,
                       std::vector<uint8_t> &outBytes, std::string &outSource)
{
    outBytes.clear();
    outSource.clear();
    const std::string rel = NormalizeRelAssetPath(rawRel);
    if (!HasSafeRelPath(rel))
        return false;

    std::vector<std::string> candidates;
    candidates.push_back(rel);
    if (!extraPrefix.empty()) {
        const std::string lowerRel = LowerAscii(rel);
        const std::string prefixSlash = LowerAscii(extraPrefix) + "/";
        // Bethesda NIFs occasionally embed dev-workstation absolute prefixes
        // (e.g. "\Projects\Fallout4\Build\PC\Data\materials\...").
        const size_t marker = lowerRel.find("/" + prefixSlash);
        if (marker != std::string::npos)
            candidates.push_back(rel.substr(marker + 1));
        if (lowerRel.rfind(prefixSlash, 0) != 0)
            candidates.push_back(extraPrefix + "/" + rel);
    }

    if (!dataDir.empty()) {
        for (const std::string &cand : candidates) {
            if (!LoosePathMayExist(world, dataDir, cand))
                continue;
            const std::string full = dataDir + "/" + cand;
            if (FileExists(full) && ReadLooseFileBytes(full, outBytes)) {
                outSource = full;
                return true;
            }
        }
    }
    for (const std::string &cand : candidates) {
        if (ExtractFromArchiveIndex(world, cand, outBytes, outSource))
            return true;
    }
    return false;
}

bool AssetExistsInWorld(const std::string &rawPath, const char *category, const std::string &dataDir,
                        const GameWorld &world);

// Parses a model file (NIF / .spt / .mesh) into a standalone GameModel without touching
// world.models or resolving external texture/material refs. Safe to call on the async
// worker thread; ResolveModelExternalRefs() must run on the main thread in CommitReady().
bool BuildModelAsset(const std::string &modelRel, const std::string &dataDir, const GameWorld &world,
                     GameModel &model, std::string &error)
{
    model = GameModel{};
    model.relativePath = modelRel;
    const std::string key = LowerAscii(modelRel);
    const std::string rel = NormalizeRelAssetPath(modelRel);

    if (EndsWithInsensitive(rel, ".spt")) {
        std::vector<uint8_t> bytes;
        std::string source;
        std::string sptRel = rel;
        while (!sptRel.empty() && (sptRel.front() == '/' || sptRel.front() == '\\'))
            sptRel.erase(sptRel.begin());
        const size_t lastSlash = sptRel.find_last_of("/\\");
        const std::string sptBase = (lastSlash == std::string::npos) ? sptRel : sptRel.substr(lastSlash + 1u);
        bool foundSpt = TryLoadAssetBytes(sptRel, "meshes", dataDir, world, bytes, source);
        if (!foundSpt)
            foundSpt = TryLoadAssetBytes(std::string("trees/") + sptBase, "meshes", dataDir, world, bytes, source);
        if (!foundSpt)
            foundSpt = TryLoadAssetBytes(std::string("meshes/trees/") + sptBase, "", dataDir, world, bytes, source);
        if (!foundSpt) {
            return Fail(error, "missing .spt for model '" + modelRel +
                                   "' (not found loose or in BA2/BSA archives)");
        }
        model.path = source;
        SptTreeDesc spt;
        if (!SptReader::Parse(bytes.data(), bytes.size(), spt, error)) {
            error = model.path + ": " + error;
            return false;
        }
        auto findSptTex = [&](const std::string &authPath, bool isLeaf, bool normalSuffix) -> std::string {
            const std::string base = SptReader::ExtractTextureBaseName(authPath);
            if (base.empty())
                return {};
            auto tryBase = [&](const std::string &b) -> std::string {
                const std::string file = normalSuffix ? (b + "_n.dds") : (b + ".dds");
                const std::string cands[] = {
                    std::string(isLeaf ? "textures/trees/leaves/" : "textures/trees/branches/") + file,
                    std::string(isLeaf ? "textures/trees/branches/" : "textures/trees/leaves/") + file,
                    std::string("textures/trees/") + file,
                };
                for (const std::string &c : cands) {
                    if (AssetExistsInWorld(c, "textures", dataDir, world))
                        return c;
                }
                return {};
            };
            if (std::string hit = tryBase(base); !hit.empty())
                return hit;
            // Oblivion SpeedTree strips variant digits (e.g. Leaves01SU -> LeavesSU, Needles01 -> Needles)
            // when packing individual leaf textures into a species atlas.
            if (isLeaf && !normalSuffix) {
                std::string stripped;
                for (size_t i = 0; i < base.size(); ++i) {
                    if (i + 1u < base.size() && base[i] == '0' && base[i + 1u] >= '1' && base[i + 1u] <= '9') {
                        ++i;
                        continue;
                    }
                    stripped.push_back(base[i]);
                }
                if (stripped != base) {
                    if (std::string hit = tryBase(stripped); !hit.empty())
                        return hit;
                }
            }
            return {};
        };
        const std::string barkTex = findSptTex(spt.barkTexturePath, false, false);
        const std::string barkNorm = findSptTex(spt.barkTexturePath, false, true);
        std::string leafTex;
        for (const SptLeafCluster &cl : spt.leafClusters) {
            leafTex = findSptTex(cl.texturePath, true, false);
            if (!leafTex.empty())
                break;
        }
        uint32_t seed = 2166136261u;
        for (unsigned char ch : key) {
            seed ^= ch;
            seed *= 16777619u;
        }
        if (!SptReader::BuildModel(spt, barkTex, barkNorm, leafTex, seed, model.nif, error)) {
            error = model.path + ": " + error;
            return false;
        }
        return true;
    }

    if (EndsWithInsensitive(rel, ".mesh")) {
        std::vector<uint8_t> bytes;
        std::string source;
        if (!TryLoadAssetBytes(rel, "geometries", dataDir, world, bytes, source)) {
            return Fail(error, "missing .mesh for model '" + modelRel +
                                   "' (not found loose or in BA2/BSA archives)");
        }
        model.path = source;
        if (!MeshReader::Parse(bytes.data(), bytes.size(), model.nif, error)) {
            error = model.path + ": " + error;
            return false;
        }
        return true;
    }

    std::string loosePath;
    if (!dataDir.empty()) {
        for (const std::string &relCand : {rel, std::string("meshes/") + rel}) {
            if (!LoosePathMayExist(world, dataDir, relCand))
                continue;
            const std::string candidate = dataDir + "/" + relCand;
            if (FileExists(candidate)) {
                loosePath = candidate;
                break;
            }
        }
    }
    if (!loosePath.empty()) {
        model.path = loosePath;
        if (!NifReader::LoadFile(loosePath, model.nif, error))
            return false;
    } else {
        std::vector<uint8_t> bytes;
        bool found = false;
        // Check BA2 before BSA (matches TryLoadAssetBytes and AssetExistsInWorld), using O(1) index when built.
        for (const std::string &candidate : {rel, std::string("meshes/") + rel}) {
            if (ExtractFromArchiveIndex(world, candidate, bytes, model.path)) {
                found = true;
                break;
            }
        }
        if (!found) {
            return Fail(error, "missing NIF for model '" + modelRel +
                                   "' (not found loose or in BSA/BA2 archives)");
        }
        if (!NifReader::Parse(bytes.data(), bytes.size(), model.nif, error)) {
            error = model.path + ": " + error;
            return false;
        }
    }
    return true;
}

bool LoadCachedModel(const std::string &modelRel, const std::string &dataDir, GameWorld &world,
                     const std::unordered_map<std::string, size_t> &cache, size_t &outIndex, std::string &error)
{
    const std::string key = LowerAscii(modelRel);
    auto it = cache.find(key);
    if (it != cache.end()) {
        if (it->second == std::numeric_limits<size_t>::max())
            return Fail(error, "cached missing/invalid model '" + modelRel + "'");
        outIndex = it->second;
        return true;
    }
    GameModel model;
    if (!BuildModelAsset(modelRel, dataDir, world, model, error))
        return false;
    ResolveModelExternalRefs(world, dataDir, model.nif);
    outIndex = world.models.size();
    world.models.push_back(std::move(model));
    return true;
}

std::string SummarizeModelError(const std::string &error)
{
    const std::string marker = "unsupported NetImmerse 4.0.0.2 record type '";
    const size_t pos = error.find(marker);
    if (pos != std::string::npos) {
        const size_t start = pos + marker.size();
        const size_t end = error.find('\'', start);
        if (end != std::string::npos)
            return "unsupported NIF block '" + error.substr(start, end - start) + "'";
    }
    if (error.find("no NiTriShape geometry") != std::string::npos)
        return "no renderable geometry (particles/effects only)";
    if (error.find("missing NIF for model") != std::string::npos)
        return "missing NIF file";
    std::string summary = error;
    if (summary.size() > 300)
        summary = summary.substr(0, 297) + "...";
    return summary;
}

void RecordModelError(GameWorld &world, const std::string &error)
{
    world.modelErrors[SummarizeModelError(error)] += 1;
}

bool LoadBsaArchives(GameWorld &world, double *outBa2Ms = nullptr, double *outCdbMs = nullptr)
{
    const auto tStart = std::chrono::steady_clock::now();
    world.bsaArchives.clear();
    world.ba2Archives.clear();
    world.bsaIndex.clear();
    world.ba2Index.clear();
    world.existingLooseTopDirs.clear();
    world.looseDirScanned = true;
    std::error_code ec;
    std::vector<std::filesystem::path> paths;
    std::vector<std::filesystem::path> ba2Paths;
    for (std::filesystem::directory_iterator it(std::filesystem::u8path(world.manifest.dataDirPath), ec), end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec)) {
            world.existingLooseTopDirs.insert(LowerAscii(it->path().filename().u8string()));
            continue;
        }
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().u8string();
        for (char &ch : ext)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (ext == ".bsa")
            paths.push_back(it->path());
        else if (ext == ".ba2")
            ba2Paths.push_back(it->path());
    }
    // Parse optional game INI [Archive] lists in the parent directory of Data/ so archives
    // follow retail load order (sResourceStartUpArchiveList, sResourceArchiveList,
    // sResourceArchiveList2, sResourceIndexFileList). Custom INIs append higher-priority ranks.
    std::unordered_map<std::string, int> iniOrder;
    {
        const std::filesystem::path dataPath = std::filesystem::u8path(world.manifest.dataDirPath);
        const std::filesystem::path rootDir = dataPath.parent_path();
        const std::vector<std::pair<std::string, std::string>> iniPairs = {
            {"Starfield.ini", "StarfieldCustom.ini"},
            {"Fallout4.ini", "Fallout4Custom.ini"},
            {"Skyrim.ini", "SkyrimCustom.ini"},
            {"Oblivion.ini", ""},
            {"Fallout.ini", ""},
        };
        int nextRank = 0;
        auto parseIni = [&](const std::string &iniName) {
            if (iniName.empty())
                return false;
            std::ifstream iniFile(rootDir / iniName);
            if (!iniFile)
                return false;
            std::string line;
            bool inArchive = false;
            while (std::getline(iniFile, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
                    line.pop_back();
                size_t start = 0;
                while (start < line.size() && (line[start] == ' ' || line[start] == '\t'))
                    ++start;
                if (start >= line.size() || line[start] == ';' || line[start] == '#')
                    continue;
                if (line[start] == '[') {
                    const std::string sec = LowerAscii(line.substr(start));
                    inArchive = (sec.find("[archive]") == 0);
                    continue;
                }
                if (!inArchive)
                    continue;
                const size_t eq = line.find('=', start);
                if (eq == std::string::npos)
                    continue;
                const std::string key = LowerAscii(line.substr(start, eq - start));
                if (key.find("sresourcearchivelist") != 0 && key.find("sresourcestartuparchivelist") != 0 &&
                    key.find("sresourceindexfilelist") != 0)
                    continue;
                const std::string val = line.substr(eq + 1);
                size_t p = 0;
                while (p < val.size()) {
                    const size_t comma = val.find(',', p);
                    std::string item = val.substr(p, comma == std::string::npos ? std::string::npos : comma - p);
                    size_t s = 0;
                    while (s < item.size() && (item[s] == ' ' || item[s] == '\t'))
                        ++s;
                    while (!item.empty() && (item.back() == ' ' || item.back() == '\t'))
                        item.pop_back();
                    if (s < item.size()) {
                        const std::string lowerItem = LowerAscii(item.substr(s));
                        iniOrder[lowerItem] = nextRank++; // last-wins: later entries get higher rank
                    }
                    if (comma == std::string::npos)
                        break;
                    p = comma + 1;
                }
            }
            return true;
        };
        for (const auto &pair : iniPairs) {
            const bool foundBase = parseIni(pair.first);
            const bool foundCustom = parseIni(pair.second);
            if (foundBase || foundCustom)
                break;
        }
    }
    // Sort archives in override-first order (highest priority at index 0) because every
    // lookup iterates forward and returns the first match:
    //   1. "*patch*" archives first (descending, so Patch02 overrides Patch01 overrides base)
    //   2. Unlisted non-base archives (DLC/mod overrides) before INI-listed base archives
    //   3. Higher INI rank before lower INI rank (Creation Engine INI lists are last-wins)
    //   4. Reverse alphabetical fallback
    auto isPatchName = [](const std::string &name) { return name.find("patch") != std::string::npos; };
    auto overrideFirst = [&](const std::filesystem::path &a, const std::filesystem::path &b) {
        const std::string an = LowerAscii(a.filename().u8string());
        const std::string bn = LowerAscii(b.filename().u8string());
        const bool aPatch = isPatchName(an);
        const bool bPatch = isPatchName(bn);
        if (aPatch != bPatch)
            return aPatch;
        if (aPatch && bPatch)
            return an > bn;
        const auto ait = iniOrder.find(an);
        const auto bit = iniOrder.find(bn);
        const bool aListed = (ait != iniOrder.end());
        const bool bListed = (bit != iniOrder.end());
        if (aListed != bListed)
            return !aListed; // unlisted DLC/mod overrides beat base INI entries
        if (aListed && bListed && ait->second != bit->second)
            return ait->second > bit->second; // higher INI rank overrides earlier entries
        return an > bn;
    };
    std::sort(paths.begin(), paths.end(), overrideFirst);
    for (const std::filesystem::path &path : paths) {
        BsaReader reader;
        if (reader.LoadFile(path.u8string(), nullptr))
            world.bsaArchives.push_back(std::move(reader));
    }
    std::sort(ba2Paths.begin(), ba2Paths.end(), overrideFirst);
    if (!ba2Paths.empty()) {
        std::vector<Ba2Reader> loaded(ba2Paths.size());
        std::vector<uint8_t> ok(ba2Paths.size(), 0);
        const size_t hw = std::max<size_t>(1, std::thread::hardware_concurrency());
        const size_t workers = std::min<size_t>({size_t(8), hw, ba2Paths.size()});
        if (workers <= 1) {
            for (size_t i = 0; i < ba2Paths.size(); ++i)
                ok[i] = loaded[i].LoadFile(ba2Paths[i].u8string(), nullptr) ? 1 : 0;
        } else {
            std::atomic<size_t> next{0};
            std::vector<std::thread> threads;
            threads.reserve(workers);
            for (size_t t = 0; t < workers; ++t) {
                threads.emplace_back([&]() {
                    for (;;) {
                        const size_t idx = next.fetch_add(1, std::memory_order_relaxed);
                        if (idx >= ba2Paths.size())
                            break;
                        ok[idx] = loaded[idx].LoadFile(ba2Paths[idx].u8string(), nullptr) ? 1 : 0;
                    }
                });
            }
            for (std::thread &th : threads)
                th.join();
        }
        world.ba2Archives.reserve(ba2Paths.size());
        for (size_t i = 0; i < ba2Paths.size(); ++i) {
            if (ok[i])
                world.ba2Archives.push_back(std::move(loaded[i]));
        }
    }
    const auto tBa2LoadDone = std::chrono::steady_clock::now();
    {
        size_t totalBsaEntries = 0;
        for (const BsaReader &a : world.bsaArchives)
            totalBsaEntries += a.EntryCount();
        world.bsaIndex.reserve(totalBsaEntries);
        for (size_t i = 0; i < world.bsaArchives.size(); ++i) {
            for (const BsaReader::Entry &e : world.bsaArchives[i].Entries())
                world.bsaIndex.emplace(LowerAscii(e.normalized), static_cast<uint32_t>(i));
        }
        size_t totalBa2Entries = 0;
        for (const Ba2Reader &a : world.ba2Archives)
            totalBa2Entries += a.EntryCount();
        world.ba2Index.reserve(totalBa2Entries + totalBa2Entries / 4u + 8u);
        for (size_t i = 0; i < world.ba2Archives.size(); ++i) {
            for (const Ba2Reader::Entry &e : world.ba2Archives[i].Entries())
                world.ba2Index.emplace(e.normalized, static_cast<uint32_t>(i));
        }
    }
    const auto tBa2Done = std::chrono::steady_clock::now();
    if (outBa2Ms != nullptr) {
        *outBa2Ms = std::chrono::duration<double, std::milli>(tBa2Done - tStart).count();
        if (!world.ba2Archives.empty()) {
            std::fprintf(stderr, "openck_engine: ba2_detail: load=%.0fms index=%.0fms archives=%zu entries=%zu\n",
                         std::chrono::duration<double, std::milli>(tBa2LoadDone - tStart).count(),
                         std::chrono::duration<double, std::milli>(tBa2Done - tBa2LoadDone).count(),
                         world.ba2Archives.size(), world.ba2Index.size());
        }
    }
    const auto tCdbStart = tBa2Done;
    if (!world.starfieldCdb.Loaded()) {
        std::vector<uint8_t> cdbBytes;
        const auto cdbIt = world.ba2Index.find("materials/materialsbeta.cdb");
        if (cdbIt != world.ba2Index.end() && cdbIt->second < world.ba2Archives.size() &&
            world.ba2Archives[cdbIt->second].Extract("materials/materialsbeta.cdb", cdbBytes, nullptr)) {
            world.starfieldCdb.Load(cdbBytes.data(), cdbBytes.size(), nullptr);
        } else {
            for (const Ba2Reader &archive : world.ba2Archives) {
                if (archive.Extract("materials/materialsbeta.cdb", cdbBytes, nullptr)) {
                    world.starfieldCdb.Load(cdbBytes.data(), cdbBytes.size(), nullptr);
                    break;
                }
            }
        }
    }
    if (outCdbMs != nullptr)
        *outCdbMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tCdbStart).count();
    return true;
}

std::vector<Vec3> ModelPositions(const NifModel &model)
{
    std::vector<Vec3> positions;
    positions.reserve(model.vertices.size());
    for (const NifVertex &v : model.vertices)
        positions.push_back({v.px, v.py, v.pz});
    return positions;
}

// ---- Procedural terrain & NPC placeholder meshes ------------------------------

std::string TerrainTexturePath(const EsmPlugin &esm, uint16_t vtex)
{
    if (vtex == 0)
        return "textures/_land_default.dds";
    const EsmLandTexture *ltex = esm.FindLandTexture(static_cast<int32_t>(vtex) - 1);
    if (ltex != nullptr && !ltex->texturePath.empty())
        return ltex->texturePath;
    return "textures/_land_default.dds";
}

struct TerrainBorderStrips {
    const std::vector<float> *west = nullptr;  // height at (gridSize-2) in west neighbor for each iy
    const std::vector<float> *east = nullptr;  // height at (1) in east neighbor for each iy
    const std::vector<float> *south = nullptr; // height at (gridSize-2) in south neighbor for each ix
    const std::vector<float> *north = nullptr; // height at (1) in north neighbor for each ix
};

NifModel BuildTerrainModelImpl(const EsmLandData &land, const EsmPlugin &esm,
                               const TerrainBorderStrips *borders = nullptr)
{
    const int gridSize = land.gridSize > 1 ? land.gridSize : EsmLandData::kSize;
    const int quads = gridSize - 1;
    const float cellUnits = (esm.format == EsmPlugin::Starfield) ? 100.0f : (land.tes4 ? 4096.0f : CellUnitsForEsm(esm));
    const float unitScale = GameUnitToMetersForEsm(esm);
    const size_t numVerts = size_t(gridSize) * size_t(gridSize);
    const float step = cellUnits / float(quads);
    const float baseX = static_cast<float>(land.gridX) * cellUnits;
    const float baseY = static_cast<float>(land.gridY) * cellUnits;

    NifModel model;
    model.rootName = "TERRAIN";
    model.vertexCount = static_cast<uint32_t>(numVerts);
    model.triangleCount = static_cast<uint32_t>(quads * quads * 2);
    model.vertices.resize(numVerts);

    for (int iy = 0; iy < gridSize; ++iy) {
        for (int ix = 0; ix < gridSize; ++ix) {
            const size_t idx = size_t(iy) * gridSize + size_t(ix);
            const float height = idx < land.heights.size() ? land.heights[idx] : 0.0f;
            const Vec3 enginePos = GameToEnginePoint({baseX + float(ix) * step, baseY + float(iy) * step, height}, unitScale);
            NifVertex v;
            v.px = enginePos.x;
            v.py = enginePos.y;
            v.pz = enginePos.z;

            Vec3 gameNormal{0.0f, 0.0f, 1.0f};
            if (land.hasNormals && land.normals.size() >= numVerts * 3u) {
                const float nx = static_cast<float>(land.normals[idx * 3u]) / 127.0f;
                const float ny = static_cast<float>(land.normals[idx * 3u + 1u]) / 127.0f;
                const float nz = static_cast<float>(land.normals[idx * 3u + 2u]) / 127.0f;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1.0e-4f)
                    gameNormal = {nx / len, ny / len, nz / len};
            } else {
                float hL = 0.0f, hR = 0.0f, dxSpan = step;
                if (ix > 0) {
                    hL = land.heights[size_t(iy) * gridSize + size_t(ix - 1)];
                } else if (borders != nullptr && borders->west != nullptr &&
                           size_t(iy) < borders->west->size()) {
                    hL = (*borders->west)[size_t(iy)];
                } else {
                    hL = land.heights[size_t(iy) * gridSize + size_t(ix)];
                    dxSpan = 0.0f;
                }
                if (ix + 1 < gridSize) {
                    hR = land.heights[size_t(iy) * gridSize + size_t(ix + 1)];
                    dxSpan += step;
                } else if (borders != nullptr && borders->east != nullptr &&
                           size_t(iy) < borders->east->size()) {
                    hR = (*borders->east)[size_t(iy)];
                    dxSpan += step;
                } else {
                    hR = land.heights[size_t(iy) * gridSize + size_t(ix)];
                }
                float hD = 0.0f, hU = 0.0f, dySpan = step;
                if (iy > 0) {
                    hD = land.heights[size_t(iy - 1) * gridSize + size_t(ix)];
                } else if (borders != nullptr && borders->south != nullptr &&
                           size_t(ix) < borders->south->size()) {
                    hD = (*borders->south)[size_t(ix)];
                } else {
                    hD = land.heights[size_t(iy) * gridSize + size_t(ix)];
                    dySpan = 0.0f;
                }
                if (iy + 1 < gridSize) {
                    hU = land.heights[size_t(iy + 1) * gridSize + size_t(ix)];
                    dySpan += step;
                } else if (borders != nullptr && borders->north != nullptr &&
                           size_t(ix) < borders->north->size()) {
                    hU = (*borders->north)[size_t(ix)];
                    dySpan += step;
                } else {
                    hU = land.heights[size_t(iy) * gridSize + size_t(ix)];
                }
                const float dhdx = dxSpan > 1.0e-6f ? (hR - hL) / dxSpan : 0.0f;
                const float dhdy = dySpan > 1.0e-6f ? (hU - hD) / dySpan : 0.0f;
                const float len = std::sqrt(dhdx * dhdx + dhdy * dhdy + 1.0f);
                gameNormal = {-dhdx / len, -dhdy / len, 1.0f / len};
            }
            Vec3 en = GameToEnginePoint(gameNormal);
            const float nlen = std::sqrt(en.x * en.x + en.y * en.y + en.z * en.z);
            if (nlen > 1.0e-6f) {
                en.x /= nlen;
                en.y /= nlen;
                en.z /= nlen;
            } else {
                en = {0.0f, 1.0f, 0.0f};
            }
            v.nx = en.x;
            v.ny = en.y;
            v.nz = en.z;

            if (land.hasColors && land.colors.size() >= numVerts * 3u) {
                v.r = static_cast<float>(land.colors[idx * 3u]) / 255.0f;
                v.g = static_cast<float>(land.colors[idx * 3u + 1u]) / 255.0f;
                v.b = static_cast<float>(land.colors[idx * 3u + 2u]) / 255.0f;
            } else if (land.tes4 && land.hasLayers) {
                v.r = v.g = v.b = 1.0f;
            } else {
                // Subtle grassy/earthy default when VCLR is absent.
                v.r = 0.36f;
                v.g = 0.46f;
                v.b = 0.27f;
            }
            v.a = 1.0f;
            const float uvRepeats = (!land.tes4 && esm.format != EsmPlugin::Starfield)
                                        ? (float(quads) / 4.0f)
                                        : (land.tes4 ? (float(quads) / 8.0f) : 1.0f);
            v.u = (float(ix) / float(quads)) * uvRepeats;
            v.v = (float(iy) / float(quads)) * uvRepeats;
            model.vertices[idx] = v;
        }
    }

    auto appendQuad = [&](int ix, int iy) {
        const uint32_t v00 = static_cast<uint32_t>(iy * gridSize + ix);
        const uint32_t v10 = v00 + 1u;
        const uint32_t v01 = v00 + static_cast<uint32_t>(gridSize);
        const uint32_t v11 = v01 + 1u;
        model.indices.push_back(v00);
        model.indices.push_back(v10);
        model.indices.push_back(v01);
        model.indices.push_back(v10);
        model.indices.push_back(v11);
        model.indices.push_back(v01);
    };

    if (!land.tes4 && land.hasTextures && land.textures.size() == EsmLandData::kNumTextures) {
        // 16x16 VTEX tiles: each tile covers 4x4 quads of the 64x64 quad grid.
        std::map<std::string, std::vector<std::pair<int, int>>> groups;
        for (int iy = 0; iy < quads; ++iy) {
            for (int ix = 0; ix < quads; ++ix) {
                const uint16_t vtex = land.textures[size_t(iy / 4) * EsmLandData::kTextureSize + size_t(ix / 4)];
                groups[TerrainTexturePath(esm, vtex)].push_back({ix, iy});
            }
        }
        model.indices.reserve(size_t(quads) * quads * 6u);
        for (const auto &entry : groups) {
            NifShape shape;
            shape.name = "terrain_" + std::to_string(land.gridX) + "_" + std::to_string(land.gridY) + "_" +
                         std::to_string(model.shapes.size());
            shape.diffuseTexture = entry.first.empty() ? "textures/landscape/default.dds" : entry.first;
            shape.firstIndex = static_cast<uint32_t>(model.indices.size());
            for (const auto &quad : entry.second)
                appendQuad(quad.first, quad.second);
            shape.indexCount = static_cast<uint32_t>(model.indices.size()) - shape.firstIndex;
            model.shapes.push_back(std::move(shape));
        }
    } else if (land.tes4) {
        // TES4/TES5: each quadrant has a BTXT base texture; VCLR supplies per-vertex tint.
        std::map<uint8_t, std::string> quadrantTexture;
        for (const EsmLandLayer &layer : land.layers) {
            if (!layer.base)
                continue;
            if (quadrantTexture.find(layer.quadrant) != quadrantTexture.end())
                continue;
            const EsmLandTexture *ltex = esm.FindLandTextureByFormId(layer.textureFormId);
            if (ltex != nullptr && !ltex->texturePath.empty())
                quadrantTexture.emplace(layer.quadrant, ltex->texturePath);
            else
                quadrantTexture.emplace(layer.quadrant, std::string());
        }
        std::map<std::string, std::vector<std::pair<int, int>>> groups;
        const int half = quads / 2;
        for (int iy = 0; iy < quads; ++iy) {
            for (int ix = 0; ix < quads; ++ix) {
                const uint8_t quadrant = static_cast<uint8_t>((iy >= half ? 2 : 0) + (ix >= half ? 1 : 0));
                std::string texturePath;
                const auto it = quadrantTexture.find(quadrant);
                if (it != quadrantTexture.end())
                    texturePath = it->second;
                groups[texturePath].push_back({ix, iy});
            }
        }
        model.indices.reserve(size_t(quads) * quads * 6u);
        for (const auto &entry : groups) {
            NifShape shape;
            shape.name = "terrain_" + std::to_string(land.gridX) + "_" + std::to_string(land.gridY) +
                         (entry.first.empty() ? "" : "_" + std::to_string(model.shapes.size()));
            shape.diffuseTexture = entry.first.empty() ? "textures/landscape/default.dds" : entry.first;
            shape.firstIndex = static_cast<uint32_t>(model.indices.size());
            for (const auto &quad : entry.second)
                appendQuad(quad.first, quad.second);
            shape.indexCount = static_cast<uint32_t>(model.indices.size()) - shape.firstIndex;
            model.shapes.push_back(std::move(shape));
        }

        // ATXT overlays use duplicated vertices so each layer carries its own VTXT opacity without
        // changing the opaque base layer's vertex alpha. Sort ascending by layer index so overlays
        // composite in authored order.
        const int layerGrid = half + 1;
        std::vector<const EsmLandLayer *> sortedLayers;
        sortedLayers.reserve(land.layers.size());
        for (const EsmLandLayer &layer : land.layers) {
            if (!layer.base)
                sortedLayers.push_back(&layer);
        }
        std::stable_sort(sortedLayers.begin(), sortedLayers.end(),
                         [](const EsmLandLayer *a, const EsmLandLayer *b) {
                             return a->layer < b->layer;
                         });
        for (const EsmLandLayer *layerPtr : sortedLayers) {
            const EsmLandLayer &layer = *layerPtr;
            const EsmLandTexture *ltex = esm.FindLandTextureByFormId(layer.textureFormId);
            if (ltex == nullptr || ltex->texturePath.empty())
                continue;
            std::vector<float> opacity(size_t(layerGrid) * size_t(layerGrid), 0.0f);
            bool anyOpacity = false;
            const size_t count = std::min(layer.positions.size(), layer.opacities.size());
            for (size_t i = 0; i < count; ++i) {
                const uint16_t pos = layer.positions[i];
                if (pos >= opacity.size())
                    continue;
                opacity[pos] = std::clamp(layer.opacities[i], 0.0f, 1.0f);
                if (opacity[pos] > 0.0f)
                    anyOpacity = true;
            }
            if (!anyOpacity)
                continue;
            const int qx = (layer.quadrant & 1u) ? half : 0;
            const int qy = (layer.quadrant & 2u) ? half : 0;
            if (qx + half > quads || qy + half > quads)
                continue;
            const size_t vertexBase = model.vertices.size();
            model.vertices.reserve(model.vertices.size() + size_t(layerGrid) * size_t(layerGrid));
            for (int ly = 0; ly < layerGrid; ++ly) {
                for (int lx = 0; lx < layerGrid; ++lx) {
                    NifVertex v = model.vertices[size_t(qy + ly) * gridSize + size_t(qx + lx)];
                    v.a = opacity[size_t(ly) * layerGrid + lx];
                    model.vertices.push_back(v);
                }
            }
            NifShape shape;
            shape.name = "terrain_layer_" + std::to_string(land.gridX) + "_" + std::to_string(land.gridY) + "_" +
                         std::to_string(model.shapes.size());
            shape.diffuseTexture = ltex->texturePath;
            shape.alphaTest = false;
            shape.alphaBlend = true;
            shape.firstVertex = static_cast<uint32_t>(vertexBase);
            shape.vertexCount = static_cast<uint32_t>(size_t(layerGrid) * size_t(layerGrid));
            shape.firstIndex = static_cast<uint32_t>(model.indices.size());
            for (int ly = 0; ly < half; ++ly) {
                for (int lx = 0; lx < half; ++lx) {
                    const float a00 = opacity[size_t(ly) * layerGrid + lx];
                    const float a10 = opacity[size_t(ly) * layerGrid + lx + 1];
                    const float a01 = opacity[size_t(ly + 1) * layerGrid + lx];
                    const float a11 = opacity[size_t(ly + 1) * layerGrid + lx + 1];
                    if (std::max(std::max(a00, a10), std::max(a01, a11)) <= 0.0f)
                        continue;
                    const uint32_t v00 = static_cast<uint32_t>(vertexBase + size_t(ly) * layerGrid + lx);
                    const uint32_t v10 = v00 + 1u;
                    const uint32_t v01 = v00 + static_cast<uint32_t>(layerGrid);
                    const uint32_t v11 = v01 + 1u;
                    model.indices.push_back(v00);
                    model.indices.push_back(v10);
                    model.indices.push_back(v01);
                    model.indices.push_back(v10);
                    model.indices.push_back(v11);
                    model.indices.push_back(v01);
                }
            }
            shape.indexCount = static_cast<uint32_t>(model.indices.size()) - shape.firstIndex;
            if (shape.indexCount > 0)
                model.shapes.push_back(std::move(shape));
        }
    } else {
        model.indices.reserve(size_t(quads) * quads * 6u);
        for (int iy = 0; iy < quads; ++iy) {
            for (int ix = 0; ix < quads; ++ix)
                appendQuad(ix, iy);
        }
        NifShape shape;
        shape.name = "terrain_" + std::to_string(land.gridX) + "_" + std::to_string(land.gridY);
        shape.firstIndex = 0;
        shape.indexCount = static_cast<uint32_t>(model.indices.size());
        model.shapes.push_back(std::move(shape));
    }
    model.vertexCount = static_cast<uint32_t>(model.vertices.size());
    model.triangleCount = static_cast<uint32_t>(model.indices.size() / 3u);
    model.shapeCount = static_cast<uint32_t>(model.shapes.size());
    return model;
}

constexpr int kLodGridSize = 9; // 9x9 vertices per distant LOD tile
constexpr float kLodVerticalOffset = -0.25f; // keep LOD under high-res edges (no z-fighting)

NifModel BuildLodTerrainModelImpl(const EsmLandData &land, const EsmPlugin &esm)
{
    const int gridSize = land.gridSize > 1 ? land.gridSize : EsmLandData::kSize;
    const int quads = kLodGridSize - 1;
    const int sampleStep = std::max(1, (gridSize - 1) / quads);
    const float cellUnits = (esm.format == EsmPlugin::Starfield) ? 100.0f : (land.tes4 ? 4096.0f : CellUnitsForEsm(esm));
    const float unitScale = GameUnitToMetersForEsm(esm);
    const float step = cellUnits / float(quads);
    const float baseX = static_cast<float>(land.gridX) * cellUnits;
    const float baseY = static_cast<float>(land.gridY) * cellUnits;
    const size_t numVerts = size_t(kLodGridSize) * size_t(kLodGridSize);

    float sampled[kLodGridSize * kLodGridSize] = {};
    float minH = std::numeric_limits<float>::max();
    float maxH = -std::numeric_limits<float>::max();
    for (int iy = 0; iy < kLodGridSize; ++iy) {
        for (int ix = 0; ix < kLodGridSize; ++ix) {
            const int sx = std::min(ix * sampleStep, gridSize - 1);
            const int sy = std::min(iy * sampleStep, gridSize - 1);
            const size_t idx = size_t(sy) * size_t(gridSize) + size_t(sx);
            const float h = idx < land.heights.size() ? land.heights[idx] : 0.0f;
            sampled[size_t(iy) * kLodGridSize + ix] = h;
            minH = std::min(minH, h);
            maxH = std::max(maxH, h);
        }
    }
    const float hRange = std::max(1.0f, maxH - minH);

    NifModel model;
    model.rootName = "TERRAIN_LOD";
    model.vertexCount = static_cast<uint32_t>(numVerts);
    model.triangleCount = static_cast<uint32_t>(quads * quads * 2);
    model.vertices.resize(numVerts);
    const bool hasColors = land.hasColors && land.colors.size() >= size_t(gridSize) * size_t(gridSize) * 3u;
    for (int iy = 0; iy < kLodGridSize; ++iy) {
        for (int ix = 0; ix < kLodGridSize; ++ix) {
            const size_t idx = size_t(iy) * kLodGridSize + size_t(ix);
            const float h = sampled[idx];
            const int xm = std::max(0, ix - 1), xp = std::min(quads, ix + 1);
            const int ym = std::max(0, iy - 1), yp = std::min(quads, iy + 1);
            const float dhdx =
                (sampled[size_t(iy) * kLodGridSize + size_t(xp)] - sampled[size_t(iy) * kLodGridSize + size_t(xm)]) /
                (float(xp - xm) * step);
            const float dhdy =
                (sampled[size_t(yp) * kLodGridSize + size_t(ix)] - sampled[size_t(ym) * kLodGridSize + size_t(ix)]) /
                (float(yp - ym) * step);

            NifVertex v;
            const Vec3 enginePos = GameToEnginePoint({baseX + float(ix) * step, baseY + float(iy) * step, h}, unitScale);
            v.px = enginePos.x;
            v.py = enginePos.y + kLodVerticalOffset;
            v.pz = enginePos.z;
            Vec3 en = GameToEnginePoint({-dhdx, -dhdy, 1.0f});
            const float nlen = std::sqrt(en.x * en.x + en.y * en.y + en.z * en.z);
            if (nlen > 1.0e-6f) {
                en.x /= nlen;
                en.y /= nlen;
                en.z /= nlen;
            } else {
                en = {0.0f, 1.0f, 0.0f};
            }
            v.nx = en.x;
            v.ny = en.y;
            v.nz = en.z;

            if (hasColors) {
                const int sx = std::min(ix * sampleStep, gridSize - 1);
                const int sy = std::min(iy * sampleStep, gridSize - 1);
                const size_t cidx = (size_t(sy) * size_t(gridSize) + size_t(sx)) * 3u;
                v.r = static_cast<float>(land.colors[cidx]) / 255.0f;
                v.g = static_cast<float>(land.colors[cidx + 1u]) / 255.0f;
                v.b = static_cast<float>(land.colors[cidx + 2u]) / 255.0f;
            } else {
                const float t = std::clamp((h - minH) / hRange, 0.0f, 1.0f);
                v.r = 0.28f + 0.24f * t;
                v.g = 0.40f + 0.08f * t;
                v.b = 0.22f + 0.20f * t;
                if (t > 0.82f) {
                    const float u = (t - 0.82f) / 0.18f;
                    v.r = std::min(1.0f, v.r + 0.15f * u);
                    v.g = std::min(1.0f, v.g + 0.13f * u);
                    v.b = std::min(1.0f, v.b + 0.14f * u);
                }
            }
            v.a = 1.0f;
            const float uvRepeats = (!land.tes4 && esm.format != EsmPlugin::Starfield)
                                        ? (float(quads) / 4.0f)
                                        : (land.tes4 ? (float(quads) / 8.0f) : 1.0f);
            v.u = (float(ix) / float(quads)) * uvRepeats;
            v.v = (float(iy) / float(quads)) * uvRepeats;
            model.vertices[idx] = v;
        }
    }

    model.indices.reserve(size_t(quads) * size_t(quads) * 6u);
    for (int iy = 0; iy < quads; ++iy) {
        for (int ix = 0; ix < quads; ++ix) {
            const uint32_t v00 = static_cast<uint32_t>(iy * kLodGridSize + ix);
            const uint32_t v10 = v00 + 1u;
            const uint32_t v01 = v00 + static_cast<uint32_t>(kLodGridSize);
            const uint32_t v11 = v01 + 1u;
            model.indices.push_back(v00);
            model.indices.push_back(v10);
            model.indices.push_back(v01);
            model.indices.push_back(v10);
            model.indices.push_back(v11);
            model.indices.push_back(v01);
        }
    }
    std::string lodTexture;
    if (land.tes4) {
        std::map<uint32_t, int> counts;
        uint32_t bestId = 0;
        int bestCount = 0;
        for (const EsmLandLayer &layer : land.layers) {
            if (!layer.base)
                continue;
            const int count = ++counts[layer.textureFormId];
            if (count > bestCount) {
                bestCount = count;
                bestId = layer.textureFormId;
            }
        }
        const EsmLandTexture *ltex = esm.FindLandTextureByFormId(bestId);
        if (ltex != nullptr)
            lodTexture = ltex->texturePath;
    } else if (!land.textures.empty()) {
        std::map<uint16_t, int> counts;
        uint16_t bestTex = 0;
        int bestCount = 0;
        for (uint16_t tex : land.textures) {
            const int count = ++counts[tex];
            if (count > bestCount) {
                bestCount = count;
                bestTex = tex;
            }
        }
        if (bestTex == 0) {
            lodTexture = "textures/_land_default.dds";
        } else if (const EsmLandTexture *ltex = esm.FindLandTexture(static_cast<int32_t>(bestTex) - 1)) {
            lodTexture = ltex->texturePath;
        }
    }
    NifShape shape;
    shape.name = "terrain_lod_" + std::to_string(land.gridX) + "_" + std::to_string(land.gridY);
    shape.diffuseTexture = lodTexture;
    shape.alphaTest = false;
    shape.firstIndex = 0;
    shape.indexCount = static_cast<uint32_t>(model.indices.size());
    model.shapes.push_back(std::move(shape));
    model.shapeCount = 1;
    return model;
}

void AppendBox(NifModel &model, Vec3 center, Vec3 half, float r, float g, float b)
{
    auto comp = [&](Vec3 dir) {
        return std::fabs(dir.x) * half.x + std::fabs(dir.y) * half.y + std::fabs(dir.z) * half.z;
    };
    auto addFace = [&](Vec3 n, Vec3 u, Vec3 v) {
        const Vec3 nc = Add(center, {n.x * comp(n), n.y * comp(n), n.z * comp(n)});
        const Vec3 uc{u.x * comp(u), u.y * comp(u), u.z * comp(u)};
        const Vec3 vc{v.x * comp(v), v.y * comp(v), v.z * comp(v)};
        const Vec3 pts[4] = {Sub(Sub(nc, uc), vc), Add(Sub(nc, uc), vc), Add(Add(nc, uc), vc), Sub(Add(nc, uc), vc)};
        const uint32_t base = static_cast<uint32_t>(model.vertices.size());
        for (const Vec3 &p : pts) {
            NifVertex vert;
            vert.px = p.x;
            vert.py = p.y;
            vert.pz = p.z;
            vert.nx = n.x;
            vert.ny = n.y;
            vert.nz = n.z;
            vert.r = r;
            vert.g = g;
            vert.b = b;
            vert.a = 1.0f;
            model.vertices.push_back(vert);
        }
        const uint32_t idx[6] = {base, base + 1u, base + 2u, base, base + 2u, base + 3u};
        model.indices.insert(model.indices.end(), idx, idx + 6);
    };
    addFace({1, 0, 0}, {0, 1, 0}, {0, 0, 1});
    addFace({-1, 0, 0}, {0, 0, 1}, {0, 1, 0});
    addFace({0, 1, 0}, {0, 0, 1}, {1, 0, 0});
    addFace({0, -1, 0}, {1, 0, 0}, {0, 0, 1});
    addFace({0, 0, 1}, {1, 0, 0}, {0, 1, 0});
    addFace({0, 0, -1}, {0, 1, 0}, {1, 0, 0});
}

NifModel BuildNpcPlaceholderModel(uint32_t colorIndex, int scaleIndex)
{
    static const float kTunics[6][3] = {
        {0.20f, 0.38f, 0.62f}, {0.22f, 0.50f, 0.30f}, {0.58f, 0.24f, 0.22f},
        {0.42f, 0.28f, 0.56f}, {0.16f, 0.48f, 0.50f}, {0.48f, 0.36f, 0.22f},
    };
    static const float kScales[3] = {0.94f, 1.0f, 1.06f};
    const float s = kScales[std::min(2, std::max(0, scaleIndex))];
    const float *tunic = kTunics[colorIndex % 6u];
    const float skin[3] = {0.78f, 0.62f, 0.48f};
    const float pants[3] = {0.24f, 0.22f, 0.20f};

    NifModel model;
    model.rootName = "NPC_PLACEHOLDER";
    AppendBox(model, {0.0f, 1.05f * s, 0.0f}, {0.22f * s, 0.35f * s, 0.14f * s}, tunic[0], tunic[1], tunic[2]);
    AppendBox(model, {0.0f, 1.56f * s, 0.0f}, {0.11f * s, 0.13f * s, 0.11f * s}, skin[0], skin[1], skin[2]);
    AppendBox(model, {-0.10f * s, 0.35f * s, 0.0f}, {0.085f * s, 0.35f * s, 0.10f * s}, pants[0], pants[1], pants[2]);
    AppendBox(model, {0.10f * s, 0.35f * s, 0.0f}, {0.085f * s, 0.35f * s, 0.10f * s}, pants[0], pants[1], pants[2]);
    AppendBox(model, {-0.29f * s, 1.05f * s, 0.0f}, {0.065f * s, 0.30f * s, 0.09f * s}, tunic[0], tunic[1], tunic[2]);
    AppendBox(model, {0.29f * s, 1.05f * s, 0.0f}, {0.065f * s, 0.30f * s, 0.09f * s}, tunic[0], tunic[1], tunic[2]);
    model.vertexCount = static_cast<uint32_t>(model.vertices.size());
    model.triangleCount = static_cast<uint32_t>(model.indices.size() / 3u);
    model.shapeCount = 1;
    NifShape shape;
    shape.name = "npc_placeholder";
    shape.firstIndex = 0;
    shape.indexCount = static_cast<uint32_t>(model.indices.size());
    model.shapes.push_back(std::move(shape));
    return model;
}

size_t EnsureNpcPlaceholderModel(GameWorld &world, const EsmObject &base, std::unordered_map<std::string, size_t> &cache)
{
    const std::string race = base.raceEditorId.empty() ? base.type : base.raceEditorId;
    const uint32_t colorIndex = HashString(race) % 6u;
    const int scaleIndex = static_cast<int>(HashString(base.editorId) % 3u);
    const std::string key = "__npc_placeholder__:" + std::to_string(colorIndex) + ":" + std::to_string(scaleIndex);
    const std::string cacheKey = LowerAscii(key);
    auto it = cache.find(cacheKey);
    if (it != cache.end())
        return it->second;
    GameModel model;
    model.relativePath = key;
    model.path = "procedural:" + key;
    model.nif = BuildNpcPlaceholderModel(colorIndex, scaleIndex);
    const size_t index = world.models.size();
    world.models.push_back(std::move(model));
    cache[cacheKey] = index;
    return index;
}

// ---- World bookkeeping --------------------------------------------------------

void ApplyActiveCounts(GameWorld &world, const StreamedCell &active)
{
    world.esmRefCount = active.esmRefCount;
    world.resolvedRefCount = active.resolvedRefCount;
    world.skippedRefCount = active.skippedRefCount;
    world.skippedNoModelRefs = active.skippedNoModelRefs;
}

void RecomputeCounters(GameWorld &world)
{
    world.staticBodies = 0;
    world.dynamicBodies = 0;
    world.nifWithBhk = 0;
    world.collisionHknpDecoded = 0;
    world.collisionBhkDecoded = 0;
    world.visualMeshFallbackBodies = 0;
    world.collisionNoBlockFallback = 0;
    world.collisionDecodeFailedFallback = 0;
    world.collisionPickupBoundsFallback = 0;
    world.terrainCells = 0;
    world.placeholderNpcs = 0;
    world.assembledNpcs = 0;
    world.hasWater = false;
    world.waterLevel = 0.0f;
    for (const GameInstance &inst : world.cell.instances) {
        if (inst.body.IsValid()) {
            if (inst.dynamic)
                ++world.dynamicBodies;
            else
                ++world.staticBodies;
        }
        if (!inst.assembledCharacter && inst.modelIndex < world.models.size() &&
            world.models[inst.modelIndex].nif.hasCollision)
            ++world.nifWithBhk;
        if (!inst.assembledCharacter && inst.modelIndex < world.models.size() && inst.body.IsValid()) {
            const NifModel &nif = world.models[inst.modelIndex].nif;
            if (inst.bhkCollision) {
                if (nif.bsVersion >= 130u)
                    ++world.collisionHknpDecoded;
                else
                    ++world.collisionBhkDecoded;
            } else if (!inst.isTerrain) {
                ++world.visualMeshFallbackBodies;
                if (nif.hasCollision && !nif.collisionDecodeFailed && inst.dynamic)
                    ++world.collisionPickupBoundsFallback;
                else if (nif.hasCollision || nif.hasCollisionBlock || nif.collisionDecodeFailed)
                    ++world.collisionDecodeFailedFallback;
                else
                    ++world.collisionNoBlockFallback;
            }
        }
        if (inst.isTerrain)
            ++world.terrainCells;
    }
    for (const StreamedCell &sc : world.streamedCells) {
        if (sc.exterior && sc.hasWater) {
            world.hasWater = true;
            if (sc.gridX == world.cell.gridX && sc.gridY == world.cell.gridY)
                world.waterLevel = sc.waterLevel;
        } else if (!sc.exterior && sc.hasWater && !world.cell.exterior) {
            world.hasWater = true;
            world.waterLevel = sc.waterLevel;
        }
        world.placeholderNpcs += sc.placeholderNpcs;
        world.assembledNpcs += sc.assembledNpcs;
    }
    world.lodTerrainTileCount = world.lodTerrainTiles.size();
}

bool BuildBtdLodTileFromGrid(GameWorld &world, const std::vector<float> &raw, uint32_t gridSide,
                             int32_t gridX, int32_t gridY, EsmLandData &land)
{
    if (gridSide == 0 || raw.size() < size_t(gridSide) * size_t(gridSide))
        return false;
    constexpr int kBtdLodGrid = 17;
    land = EsmLandData{};
    land.gridX = gridX;
    land.gridY = gridY;
    land.gridSize = kBtdLodGrid;
    land.tes4 = false;
    land.hasHeights = true;
    land.heights.resize(size_t(kBtdLodGrid) * size_t(kBtdLodGrid));
    float minH = raw[0];
    float maxH = raw[0];
    for (int iy = 0; iy < kBtdLodGrid; ++iy) {
        const uint32_t sy = std::min<uint32_t>(
            gridSide - 1u, static_cast<uint32_t>((iy * (gridSide - 1u)) / (kBtdLodGrid - 1)));
        for (int ix = 0; ix < kBtdLodGrid; ++ix) {
            const uint32_t sx = std::min<uint32_t>(
                gridSide - 1u, static_cast<uint32_t>((ix * (gridSide - 1u)) / (kBtdLodGrid - 1)));
            const float h = raw[size_t(sy) * gridSide + size_t(sx)];
            land.heights[size_t(iy) * kBtdLodGrid + size_t(ix)] = h;
            minH = std::min(minH, h);
            maxH = std::max(maxH, h);
        }
    }
    land.minHeight = minH;
    land.maxHeight = maxH;
    return true;
}

bool LoadBtdLodTile(GameWorld &world, int32_t gridX, int32_t gridY, EsmLandData &land)
{
    const BtdHeader &hdr = world.starfieldBtd.Header();
    const float hSpan = hdr.maxHeight - hdr.minHeight;
    const int64_t dx = int64_t(gridX) - int64_t(hdr.minCellX);
    const int64_t dy = int64_t(gridY) - int64_t(hdr.minCellY);
    if (dx < 0 || dy < 0 || dx >= int64_t(hdr.cellCountX) || dy >= int64_t(hdr.cellCountY))
        return false;
    // Prefer decoded LOD1..3 block maps (LoadLodBlockRaw) for the distant ring.
    for (uint32_t lod = 1u; lod <= 3u; ++lod) {
        const int64_t cellsPerBlock = int64_t(1) << lod;
        const uint32_t blockX = static_cast<uint32_t>(dx / cellsPerBlock);
        const uint32_t blockY = static_cast<uint32_t>(dy / cellsPerBlock);
        const uint32_t subX = static_cast<uint32_t>(dx % cellsPerBlock);
        const uint32_t subY = static_cast<uint32_t>(dy % cellsPerBlock);
        std::vector<uint8_t> raw;
        if (!world.starfieldBtd.LoadLodBlockRaw(lod, blockX, blockY, raw, nullptr) || raw.size() < 4u)
            continue;
        if ((raw.size() % 4u) != 0u)
            continue;
        const size_t totalSamples = raw.size() / 4u; // u16 height + u16 texture per sample
        uint32_t samplesPerSide = static_cast<uint32_t>(std::sqrt(static_cast<double>(totalSamples)));
        while (uint64_t(samplesPerSide) * samplesPerSide < totalSamples) ++samplesPerSide;
        while (samplesPerSide > 0 && uint64_t(samplesPerSide) * samplesPerSide > totalSamples) --samplesPerSide;
        // Validate exact square block layout so partially-decoded/corrupt blocks never
        // sample zero-filled tails as height spikes.
        if (samplesPerSide < 2 || uint64_t(samplesPerSide) * samplesPerSide != totalSamples ||
            (samplesPerSide % uint32_t(cellsPerBlock)) != 0)
            continue;
        const uint32_t samplesPerCell = samplesPerSide / uint32_t(cellsPerBlock);
        if (samplesPerCell < 2u || samplesPerCell > BtdReader::kCellGridSize)
            continue;
        const size_t heightSamples = totalSamples; // first half of raw bytes are u16 heights
        const size_t baseX = size_t(subX) * samplesPerCell;
        const size_t baseY = size_t(subY) * samplesPerCell;
        std::vector<float> cellHeights(size_t(samplesPerCell) * size_t(samplesPerCell));
        for (uint32_t y = 0; y < samplesPerCell; ++y) {
            for (uint32_t x = 0; x < samplesPerCell; ++x) {
                const size_t src = (baseY + y) * samplesPerSide + (baseX + x);
                if (src >= heightSamples) continue;
                const uint16_t v = uint16_t(raw[src * 2u]) | (uint16_t(raw[src * 2u + 1u]) << 8);
                cellHeights[size_t(y) * samplesPerCell + x] =
                    hdr.minHeight + (static_cast<float>(v) / 65535.0f) * hSpan;
            }
        }
        if (BuildBtdLodTileFromGrid(world, cellHeights, samplesPerCell, gridX, gridY, land)) {
            ++world.starfieldBtdLodBlockCount;
            return true;
        }
    }
    // Fallback: global LOD4 maps are a 2D grid of cellCountX*8 by cellCountY*8 samples
    // (not a per-cell contiguous 8x8 tile).
    if (!world.starfieldBtdLod4Heights.empty()) {
        const uint32_t lod4PerCell = BtdReader::kLod4GridPerCell;
        const size_t gridW = size_t(hdr.cellCountX) * size_t(lod4PerCell);
        const size_t gridH = size_t(hdr.cellCountY) * size_t(lod4PerCell);
        if (gridW > 0 && gridH > 0 && world.starfieldBtdLod4Heights.size() >= gridW * gridH) {
            std::vector<float> cellHeights(size_t(lod4PerCell) * size_t(lod4PerCell));
            for (uint32_t y = 0; y < lod4PerCell; ++y) {
                for (uint32_t x = 0; x < lod4PerCell; ++x) {
                    const size_t idx = BtdLod4SampleIndex(uint32_t(dx), uint32_t(dy), x, y, lod4PerCell,
                                                          hdr.cellCountX);
                    const uint16_t v = world.starfieldBtdLod4Heights[idx];
                    cellHeights[size_t(y) * lod4PerCell + x] =
                        hdr.minHeight + (static_cast<float>(v) / 65535.0f) * hSpan;
                }
            }
            if (BuildBtdLodTileFromGrid(world, cellHeights, lod4PerCell, gridX, gridY, land))
                return true;
        }
    }
    return false;
}

bool LoadLodTerrainTile(GameWorld &world, int32_t gridX, int32_t gridY)
{
    EsmLandData land;
    std::string landError;
    if (!EsmReader::LoadLand(world.esm, world.exteriorWorldspaceFormId, gridX, gridY, land, &landError)) {
        if (world.esm.format != EsmPlugin::Starfield || !world.starfieldBtd.IsLoaded())
            return false;
        if (!LoadBtdLodTile(world, gridX, gridY, land)) {
            std::vector<float> rawHeights;
            if (!world.starfieldBtd.LoadCellHeights(gridX, gridY, rawHeights, nullptr) ||
                rawHeights.size() != BtdReader::kCellSampleCount) {
                return false;
            }
            if (!BuildBtdLodTileFromGrid(world, rawHeights, BtdReader::kCellGridSize, gridX, gridY, land))
                return false;
        }
    }
    const int gridSize = land.gridSize > 1 ? land.gridSize : EsmLandData::kSize;
    if (!land.hasHeights || land.heights.size() != size_t(gridSize) * size_t(gridSize))
        return false;
    LodTerrainTile tile;
    tile.gridX = gridX;
    tile.gridY = gridY;
    tile.mesh = BuildLodTerrainModelImpl(land, world.esm);
    world.lodTerrainTiles.push_back(std::move(tile));
    return true;
}

void UpdateLodTerrainRing(GameWorld &world, int32_t centerGridX, int32_t centerGridY)
{
    const int radius = std::clamp(world.lodRadius, 0, 8);
    if (radius <= 1) {
        world.lodTerrainTiles.clear();
        world.lodTerrainTileCount = 0;
        return;
    }
    auto outOfRing = [&](const LodTerrainTile &tile) {
        const int dx = std::abs(tile.gridX - centerGridX);
        const int dy = std::abs(tile.gridY - centerGridY);
        return dx > radius || dy > radius || (dx <= 1 && dy <= 1);
    };
    world.lodTerrainTiles.erase(
        std::remove_if(world.lodTerrainTiles.begin(), world.lodTerrainTiles.end(), outOfRing),
        world.lodTerrainTiles.end());
    for (int32_t dy = -radius; dy <= radius; ++dy) {
        for (int32_t dx = -radius; dx <= radius; ++dx) {
            if (std::abs(dx) <= 1 && std::abs(dy) <= 1)
                continue;
            const int32_t gx = centerGridX + dx;
            const int32_t gy = centerGridY + dy;
            if (world.FindLodTerrainTile(gx, gy) != nullptr)
                continue;
            LoadLodTerrainTile(world, gx, gy);
        }
    }
    std::sort(world.lodTerrainTiles.begin(), world.lodTerrainTiles.end(),
              [](const LodTerrainTile &a, const LodTerrainTile &b) {
                  if (a.gridX != b.gridX)
                      return a.gridX < b.gridX;
                  return a.gridY < b.gridY;
              });
    world.lodTerrainTileCount = world.lodTerrainTiles.size();
}

void PruneUnusedModels(GameWorld &world)
{
    std::vector<size_t> remap(world.models.size(), std::numeric_limits<size_t>::max());
    std::vector<GameModel> kept;
    kept.reserve(world.models.size());
    for (GameInstance &inst : world.cell.instances) {
        if (inst.assembledCharacter)
            continue;
        if (inst.modelIndex >= world.models.size())
            continue;
        if (remap[inst.modelIndex] == std::numeric_limits<size_t>::max()) {
            remap[inst.modelIndex] = kept.size();
            kept.push_back(std::move(world.models[inst.modelIndex]));
        }
        inst.modelIndex = remap[inst.modelIndex];
    }
    world.models = std::move(kept);
}

void RebuildModelCache(const GameWorld &world, std::unordered_map<std::string, size_t> &cache)
{
    cache.clear();
    for (size_t i = 0; i < world.models.size(); ++i) {
        const std::string &rel = world.models[i].relativePath;
        if (rel.rfind("__terrain__:", 0) == 0)
            continue;
        cache[LowerAscii(rel)] = i;
    }
}

uint32_t NextLeveledRandom(uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return state >> 16;
}

int Roll0To99(uint32_t &state) { return static_cast<int>(NextLeveledRandom(state) % 100u); }

size_t RollBelow(size_t count, uint32_t &state)
{
    return count > 0 ? static_cast<size_t>(NextLeveledRandom(state) % count) : 0;
}

std::string ResolveLeveledObject(const EsmPlugin &esm, const EsmObject &list, int playerLevel, uint32_t &rngState,
                                 int depth)
{
    if (depth > 8 || !list.leveledList.present || list.leveledList.items.empty())
        return {};
    if (Roll0To99(rngState) < list.leveledList.chanceNone)
        return {};
    const int level = std::max(1, playerLevel);
    const bool allLevels = list.type == "LEVI" ? (list.leveledList.flags & 0x2) != 0  // ItemLevList::AllLevels
                                               : (list.leveledList.flags & 0x1) != 0; // CreatureLevList::AllLevels
    int highestLevel = 0;
    for (const EsmLevelItem &item : list.leveledList.items) {
        if (item.level > highestLevel && item.level <= level)
            highestLevel = item.level;
    }
    std::vector<const EsmLevelItem *> candidates;
    for (const EsmLevelItem &item : list.leveledList.items) {
        if (level >= item.level && (allLevels || item.level == highestLevel))
            candidates.push_back(&item);
    }
    if (candidates.empty())
        return {};
    const EsmLevelItem &picked = *candidates[RollBelow(candidates.size(), rngState)];
    const EsmObject *object = esm.FindObjectByEditorId(picked.editorId);
    if (object == nullptr)
        return {};
    if (object->type == "LEVI" || object->type == "LEVC")
        return ResolveLeveledObject(esm, *object, level, rngState, depth + 1);
    return object->editorId;
}

void AppendInitialInventoryItem(const EsmPlugin &esm, const std::string &itemId, int count,
                                std::vector<std::pair<std::string, int>> &out, int playerLevel, uint32_t &rngState,
                                bool topLevel, int depth)
{
    if (itemId.empty() || count == 0 || depth > 8)
        return;
    const EsmObject *object = esm.FindObjectByEditorId(itemId);
    if (object != nullptr && object->type == "LEVI" && object->leveledList.present) {
        const int absCount = std::abs(count);
        if (topLevel && absCount > 1 && (object->leveledList.flags & 0x1)) { // Each
            for (int i = 0; i < absCount; ++i)
                AppendInitialInventoryItem(esm, itemId, count > 0 ? 1 : -1, out, playerLevel, rngState, true,
                                           depth + 1);
            return;
        }
        const std::string resolved = ResolveLeveledObject(esm, *object, playerLevel, rngState, 0);
        if (resolved.empty())
            return;
        AppendInitialInventoryItem(esm, resolved, count, out, playerLevel, rngState, false, depth + 1);
        return;
    }
    for (auto &entry : out) {
        if (entry.first == itemId) {
            entry.second += count;
            return;
        }
    }
    out.emplace_back(itemId, count);
}

bool RefInitiallyEnabled(const EsmPlugin &esm, const EsmRef &ref, int)
{
    return esm.IsRefInitiallyEnabled(ref);
}

bool LoadCellIntoWorld(GameWorld &world, const EsmCell *esmCell, int32_t gridX, int32_t gridY, bool exterior,
                       std::unordered_map<std::string, size_t> &modelCache, StreamedCell &info, std::string &error)
{
    info = StreamedCell{};
    info.formId = esmCell != nullptr ? esmCell->formId : 0;
    info.gridX = gridX;
    info.gridY = gridY;
    info.exterior = exterior;
    if (esmCell != nullptr) {
        info.editorId = esmCell->editorId;
        info.name = esmCell->fullName.empty() ? esmCell->editorId : esmCell->fullName;
    } else {
        info.editorId = "Cell_" + std::to_string(gridX) + "_" + std::to_string(gridY);
        info.name = info.editorId;
    }

    if (exterior) {
        bool tes4Water = false;
        float tes4WaterGame = 0.0f;
        if (EsmPlugin::IsTes4Family(world.esm.format)) {
            if (esmCell != nullptr && esmCell->hasWaterHeight) {
                tes4Water = true;
                tes4WaterGame = esmCell->waterHeight;
            } else {
                const uint32_t wsId = esmCell != nullptr ? esmCell->worldspaceFormId : world.exteriorWorldspaceFormId;
                for (const EsmWorldspace &space : world.esm.worldspaces) {
                    if (space.formId != wsId)
                        continue;
                    if (space.hasWaterHeight) {
                        tes4Water = true;
                        tes4WaterGame = space.defaultWaterHeight;
                    } else if (space.hasLodWaterHeight) {
                        tes4Water = true;
                        tes4WaterGame = space.lodWaterHeight;
                    }
                    break;
                }
            }
            info.hasWater = true; // sea-level fallback even when no WRLD/cell water height is authored
            info.waterLevel = tes4Water ? tes4WaterGame * GameUnitToMetersForEsm(world.esm) : 0.0f;
        } else if (esmCell != nullptr && esmCell->hasWaterHeight) {
            info.hasWater = true;
            info.waterLevel = esmCell->waterHeight * GameUnitToMetersForEsm(world.esm);
        }
        EsmLandData land;
        std::string landError;
        bool hasLand = EsmReader::LoadLand(world.esm, world.exteriorWorldspaceFormId, gridX, gridY, land, &landError);
        std::vector<uint16_t> btdRawTex;
        uint8_t btdQuadLtex[32];
        std::memset(btdQuadLtex, 0xFF, sizeof(btdQuadLtex));
        bool hasBtdTextures = false;
        std::vector<float> westH, eastH, southH, northH;
        bool hasWest = false, hasEast = false, hasSouth = false, hasNorth = false;
        if (!hasLand && world.esm.format == EsmPlugin::Starfield) {
            const uint32_t wsId = esmCell != nullptr ? esmCell->worldspaceFormId : world.exteriorWorldspaceFormId;
            if (wsId != 0 && world.starfieldBtdWorldspace != wsId) {
                world.starfieldBtd.Clear();
                world.starfieldBtdWorldspace = wsId;
                std::string wsEditorId;
                for (const EsmWorldspace &space : world.esm.worldspaces) {
                    if (space.formId == wsId) {
                        wsEditorId = space.editorId;
                        break;
                    }
                }
                if (!wsEditorId.empty()) {
                    const std::string btdRel = "terrain/" + LowerAscii(wsEditorId) + ".btd";
                    std::vector<uint8_t> btdBytes;
                    std::string btdSource;
                    if (TryLoadAssetBytes(btdRel, "", world.manifest.dataDirPath, world, btdBytes, btdSource)) {
                        world.starfieldBtd.LoadMemory(btdBytes.data(), btdBytes.size(), nullptr);
                        world.starfieldBtdLod4Heights.clear();
                        world.starfieldBtdLod4Textures.clear();
                        world.starfieldBtdLodBlockCount = 0;
                        if (world.starfieldBtd.IsLoaded()) {
                            world.starfieldBtd.LoadLod4Maps(world.starfieldBtdLod4Heights,
                                                             world.starfieldBtdLod4Textures, nullptr);
                        }
                    }
                }
            }
            if (world.starfieldBtd.IsLoaded()) {
                std::vector<uint16_t> rawH;
                if (world.starfieldBtd.LoadCellRaw(gridX, gridY, rawH, btdRawTex, nullptr) &&
                    rawH.size() == BtdReader::kCellSampleCount) {
                    const BtdHeader &hdr = world.starfieldBtd.Header();
                    const float hSpan = hdr.maxHeight - hdr.minHeight;
                    std::vector<float> rawHeights(rawH.size());
                    for (size_t i = 0; i < rawH.size(); ++i)
                        rawHeights[i] = hdr.minHeight + (static_cast<float>(rawH[i]) / 65535.0f) * hSpan;
                    hasBtdTextures = world.starfieldBtd.LoadCellQuadrantLtex(gridX, gridY, btdQuadLtex, nullptr) &&
                                     btdRawTex.size() == BtdReader::kCellSampleCount;
                    constexpr int kBtdMeshGrid = 65;
                    constexpr int kBtdQuads = kBtdMeshGrid - 1;
                    // Load border neighbor cells so ix==64 / iy==64 stitch seamlessly across BTD cell edges.
                    auto loadNeighborHeights = [&](int32_t ngx, int32_t ngy, std::vector<float> &outH) {
                        if (ngx < hdr.minCellX || ngx > hdr.maxCellX || ngy < hdr.minCellY || ngy > hdr.maxCellY)
                            return false;
                        std::vector<uint16_t> nRawH;
                        std::vector<uint16_t> nRawT;
                        if (!world.starfieldBtd.LoadCellRaw(ngx, ngy, nRawH, nRawT, nullptr) ||
                            nRawH.size() != BtdReader::kCellSampleCount)
                            return false;
                        outH.resize(nRawH.size());
                        for (size_t i = 0; i < nRawH.size(); ++i)
                            outH[i] = hdr.minHeight + (static_cast<float>(nRawH[i]) / 65535.0f) * hSpan;
                        return true;
                    };
                    std::vector<float> northEastH;
                    hasWest = loadNeighborHeights(gridX - 1, gridY, westH);
                    hasEast = loadNeighborHeights(gridX + 1, gridY, eastH);
                    hasSouth = loadNeighborHeights(gridX, gridY - 1, southH);
                    hasNorth = loadNeighborHeights(gridX, gridY + 1, northH);
                    const bool hasNorthEast = loadNeighborHeights(gridX + 1, gridY + 1, northEastH);
                    land = EsmLandData{};
                    land.gridX = gridX;
                    land.gridY = gridY;
                    land.gridSize = kBtdMeshGrid;
                    land.tes4 = false;
                    land.hasHeights = true;
                    land.heights.resize(size_t(kBtdMeshGrid) * size_t(kBtdMeshGrid));
                    float minH = rawHeights[0];
                    float maxH = rawHeights[0];
                    for (int iy = 0; iy < kBtdMeshGrid; ++iy) {
                        const uint32_t sy = static_cast<uint32_t>(std::min(iy * 2, int(BtdReader::kCellGridSize) - 1));
                        for (int ix = 0; ix < kBtdMeshGrid; ++ix) {
                            const uint32_t sx = static_cast<uint32_t>(std::min(ix * 2, int(BtdReader::kCellGridSize) - 1));
                            float h = 0.0f;
                            if (ix == kBtdQuads && iy == kBtdQuads && hasNorthEast)
                                h = northEastH[0];
                            else if (ix == kBtdQuads && hasEast)
                                h = eastH[size_t(sy) * BtdReader::kCellGridSize];
                            else if (iy == kBtdQuads && hasNorth)
                                h = northH[size_t(sx)];
                            else
                                h = rawHeights[size_t(sy) * BtdReader::kCellGridSize + size_t(sx)];
                            land.heights[size_t(iy) * kBtdMeshGrid + size_t(ix)] = h;
                            minH = std::min(minH, h);
                            maxH = std::max(maxH, h);
                        }
                    }
                    land.minHeight = minH;
                    land.maxHeight = maxH;
                    hasLand = true;
                }
            }
        }
        if (hasLand) {
            const int gridSize = land.gridSize > 1 ? land.gridSize : EsmLandData::kSize;
            if (land.hasHeights && land.heights.size() == size_t(gridSize) * size_t(gridSize)) {
                GameModel model;
                model.relativePath = "__terrain__:" + std::to_string(gridX) + "," + std::to_string(gridY);
                model.path = "land://" + std::to_string(gridX) + "," + std::to_string(gridY);
                std::vector<float> bWest, bEast, bSouth, bNorth;
                TerrainBorderStrips borderStrips;
                if (world.esm.format == EsmPlugin::Starfield && gridSize == 65) {
                    auto sampleStrip = [&](const std::vector<float> &nbr, bool col, uint32_t fixedIdx,
                                           std::vector<float> &out) {
                        out.resize(size_t(gridSize));
                        for (int k = 0; k < gridSize; ++k) {
                            const uint32_t sk = static_cast<uint32_t>(std::min(k * 2, int(BtdReader::kCellGridSize) - 1));
                            const size_t idx = col ? (size_t(sk) * BtdReader::kCellGridSize + size_t(fixedIdx))
                                                   : (size_t(fixedIdx) * BtdReader::kCellGridSize + size_t(sk));
                            out[size_t(k)] = nbr[idx];
                        }
                    };
                    if (hasWest) {
                        sampleStrip(westH, true, 126u, bWest);
                        borderStrips.west = &bWest;
                    }
                    if (hasEast) {
                        sampleStrip(eastH, true, 2u, bEast);
                        borderStrips.east = &bEast;
                    }
                    if (hasSouth) {
                        sampleStrip(southH, false, 126u, bSouth);
                        borderStrips.south = &bSouth;
                    }
                    if (hasNorth) {
                        sampleStrip(northH, false, 2u, bNorth);
                        borderStrips.north = &bNorth;
                    }
                }
                model.nif = BuildTerrainModelImpl(
                    land, world.esm,
                    (borderStrips.west || borderStrips.east || borderStrips.south || borderStrips.north)
                        ? &borderStrips
                        : nullptr);
                if (world.esm.format == EsmPlugin::Starfield && world.starfieldBtd.IsLoaded() &&
                    world.starfieldCdb.Loaded()) {
                    const BtdHeader &hdr = world.starfieldBtd.Header();
                    if (hasBtdTextures && !hdr.ltexFormIds.empty()) {
                        struct ResolvedTerrainMat {
                            bool ok = false;
                            std::string matPath;
                            MaterialInfo info;
                        };
                        ResolvedTerrainMat slotMats[4][8];
                        ResolvedTerrainMat fallbackMat;
                        auto resolveSlot = [&](uint8_t rawIdx) {
                            ResolvedTerrainMat r;
                            if (rawIdx == 0xFFu || rawIdx >= hdr.ltexFormIds.size())
                                return r;
                            const EsmLandTexture *lt = world.esm.FindLandTextureByFormId(hdr.ltexFormIds[rawIdx]);
                            if (lt == nullptr || lt->texturePath.empty())
                                return r;
                            r.matPath = lt->texturePath;
                            if (world.starfieldCdb.Resolve(lt->texturePath, r.info) &&
                                !r.info.diffuseTexture.empty()) {
                                r.ok = true;
                            }
                            return r;
                        };
                        for (int q = 0; q < 4; ++q) {
                            for (int s = 0; s < 8; ++s) {
                                slotMats[q][s] = resolveSlot(btdQuadLtex[q * 8 + s]);
                                if (!fallbackMat.ok && slotMats[q][s].ok)
                                    fallbackMat = slotMats[q][s];
                            }
                        }
                        if (!fallbackMat.ok) {
                            // Fallback: pick the first resolvable LTEX from the worldspace palette.
                            for (size_t i = 0; i < hdr.ltexFormIds.size() && !fallbackMat.ok; ++i) {
                                const EsmLandTexture *lt = world.esm.FindLandTextureByFormId(hdr.ltexFormIds[i]);
                                if (lt == nullptr || lt->texturePath.empty())
                                    continue;
                                MaterialInfo ltInfo;
                                if (world.starfieldCdb.Resolve(lt->texturePath, ltInfo) &&
                                    !ltInfo.diffuseTexture.empty()) {
                                    fallbackMat.ok = true;
                                    fallbackMat.matPath = lt->texturePath;
                                    fallbackMat.info = std::move(ltInfo);
                                }
                            }
                        }
                        if (fallbackMat.ok) {
                            const int quads = gridSize - 1;
                            const int half = quads / 2;
                            std::map<std::string, std::pair<ResolvedTerrainMat, std::vector<std::pair<int, int>>>> groups;
                            for (int iy = 0; iy < quads; ++iy) {
                                const uint32_t sy = std::min<uint32_t>(BtdReader::kCellGridSize - 1u,
                                                                       static_cast<uint32_t>(iy * 2));
                                for (int ix = 0; ix < quads; ++ix) {
                                    const uint32_t sx = std::min<uint32_t>(BtdReader::kCellGridSize - 1u,
                                                                           static_cast<uint32_t>(ix * 2));
                                    const int q = (iy >= half ? 2 : 0) + (ix >= half ? 1 : 0);
                                    const int s = static_cast<int>(
                                        btdRawTex[size_t(sy) * BtdReader::kCellGridSize + size_t(sx)] & 0x7u);
                                    const ResolvedTerrainMat *chosen = &slotMats[q][s];
                                    if (!chosen->ok) {
                                        for (int k = 0; k < 8; ++k) {
                                            if (slotMats[q][k].ok) {
                                                chosen = &slotMats[q][k];
                                                break;
                                            }
                                        }
                                    }
                                    if (!chosen->ok)
                                        chosen = &fallbackMat;
                                    auto &grp = groups[LowerAscii(chosen->info.diffuseTexture)];
                                    if (!grp.first.ok)
                                        grp.first = *chosen;
                                    grp.second.push_back({ix, iy});
                                }
                            }
                            if (!groups.empty()) {
                                for (NifVertex &v : model.nif.vertices) {
                                    v.r = 1.0f;
                                    v.g = 1.0f;
                                    v.b = 1.0f;
                                    v.a = 1.0f;
                                    v.u = v.px * 0.25f;
                                    v.v = v.pz * 0.25f;
                                }
                                // Find dominant texture across the cell to serve as the opaque base layer.
                                const std::string *dominantKey = nullptr;
                                size_t dominantCount = 0;
                                for (const auto &entry : groups) {
                                    if (entry.second.second.size() > dominantCount) {
                                        dominantCount = entry.second.second.size();
                                        dominantKey = &entry.first;
                                    }
                                }
                                // Build a per-vertex texture key index for smooth alpha-feathered overlays.
                                std::vector<std::string> vertMatKey(size_t(gridSize) * size_t(gridSize));
                                for (int iy = 0; iy < gridSize; ++iy) {
                                    const uint32_t sy = std::min<uint32_t>(BtdReader::kCellGridSize - 1u,
                                                                           static_cast<uint32_t>(iy * 2));
                                    const int qy = (iy >= half) ? 2 : 0;
                                    for (int ix = 0; ix < gridSize; ++ix) {
                                        const uint32_t sx = std::min<uint32_t>(BtdReader::kCellGridSize - 1u,
                                                                               static_cast<uint32_t>(ix * 2));
                                        const int q = qy + ((ix >= half) ? 1 : 0);
                                        const int s = static_cast<int>(
                                            btdRawTex[size_t(sy) * BtdReader::kCellGridSize + size_t(sx)] & 0x7u);
                                        const ResolvedTerrainMat *chosen = &slotMats[q][s];
                                        if (!chosen->ok) {
                                            for (int k = 0; k < 8; ++k) {
                                                if (slotMats[q][k].ok) {
                                                    chosen = &slotMats[q][k];
                                                    break;
                                                }
                                            }
                                        }
                                        if (!chosen->ok)
                                            chosen = &fallbackMat;
                                        vertMatKey[size_t(iy) * size_t(gridSize) + size_t(ix)] =
                                            LowerAscii(chosen->info.diffuseTexture);
                                    }
                                }
                                model.nif.indices.clear();
                                model.nif.indices.reserve(size_t(quads) * quads * 12u);
                                model.nif.shapes.clear();
                                // Base shape: dominant texture opaque across all quads.
                                if (dominantKey != nullptr) {
                                    const ResolvedTerrainMat &rm = groups[*dominantKey].first;
                                    NifShape baseShape;
                                    baseShape.name = "btd_terrain_" + std::to_string(gridX) + "_" +
                                                     std::to_string(gridY) + "_base";
                                    baseShape.materialPath = rm.matPath;
                                    baseShape.diffuseTexture = rm.info.diffuseTexture;
                                    baseShape.normalTexture = rm.info.normalTexture;
                                    baseShape.roughnessTexture = rm.info.roughnessTexture;
                                    baseShape.metalnessTexture = rm.info.metalnessTexture;
                                    baseShape.aoTexture = rm.info.aoTexture;
                                    baseShape.firstIndex = static_cast<uint32_t>(model.nif.indices.size());
                                    for (int iy = 0; iy < quads; ++iy) {
                                        for (int ix = 0; ix < quads; ++ix) {
                                            const uint32_t v00 = static_cast<uint32_t>(iy * gridSize + ix);
                                            const uint32_t v10 = v00 + 1u;
                                            const uint32_t v01 = v00 + static_cast<uint32_t>(gridSize);
                                            const uint32_t v11 = v01 + 1u;
                                            model.nif.indices.push_back(v00);
                                            model.nif.indices.push_back(v10);
                                            model.nif.indices.push_back(v01);
                                            model.nif.indices.push_back(v10);
                                            model.nif.indices.push_back(v11);
                                            model.nif.indices.push_back(v01);
                                        }
                                    }
                                    baseShape.indexCount =
                                        static_cast<uint32_t>(model.nif.indices.size()) - baseShape.firstIndex;
                                    model.nif.shapes.push_back(std::move(baseShape));
                                }
                                // Secondary layers: alpha-blended overlays feathering smoothly across quads.
                                const size_t baseVertCount = size_t(gridSize) * size_t(gridSize);
                                for (const auto &entry : groups) {
                                    if (dominantKey != nullptr && entry.first == *dominantKey)
                                        continue;
                                    const ResolvedTerrainMat &rm = entry.second.first;
                                    std::vector<uint32_t> remap(baseVertCount, UINT32_MAX);
                                    auto getOverlayVert = [&](uint32_t srcIdx) {
                                        uint32_t &dst = remap[srcIdx];
                                        if (dst != UINT32_MAX)
                                            return dst;
                                        NifVertex v = model.nif.vertices[srcIdx];
                                        v.a = (vertMatKey[srcIdx] == entry.first) ? 1.0f : 0.0f;
                                        dst = static_cast<uint32_t>(model.nif.vertices.size());
                                        model.nif.vertices.push_back(v);
                                        return dst;
                                    };
                                    NifShape shape;
                                    shape.name = "btd_terrain_" + std::to_string(gridX) + "_" +
                                                 std::to_string(gridY) + "_splat_" +
                                                 std::to_string(model.nif.shapes.size());
                                    shape.materialPath = rm.matPath;
                                    shape.diffuseTexture = rm.info.diffuseTexture;
                                    shape.normalTexture = rm.info.normalTexture;
                                    shape.roughnessTexture = rm.info.roughnessTexture;
                                    shape.metalnessTexture = rm.info.metalnessTexture;
                                    shape.aoTexture = rm.info.aoTexture;
                                    shape.alphaBlend = true;
                                    shape.firstIndex = static_cast<uint32_t>(model.nif.indices.size());
                                    for (int iy = 0; iy < quads; ++iy) {
                                        for (int ix = 0; ix < quads; ++ix) {
                                            const uint32_t i00 = static_cast<uint32_t>(iy * gridSize + ix);
                                            const uint32_t i10 = i00 + 1u;
                                            const uint32_t i01 = i00 + static_cast<uint32_t>(gridSize);
                                            const uint32_t i11 = i01 + 1u;
                                            const bool touches =
                                                vertMatKey[i00] == entry.first ||
                                                vertMatKey[i10] == entry.first ||
                                                vertMatKey[i01] == entry.first ||
                                                vertMatKey[i11] == entry.first;
                                            if (!touches)
                                                continue;
                                            const uint32_t v00 = getOverlayVert(i00);
                                            const uint32_t v10 = getOverlayVert(i10);
                                            const uint32_t v01 = getOverlayVert(i01);
                                            const uint32_t v11 = getOverlayVert(i11);
                                            model.nif.indices.push_back(v00);
                                            model.nif.indices.push_back(v10);
                                            model.nif.indices.push_back(v01);
                                            model.nif.indices.push_back(v10);
                                            model.nif.indices.push_back(v11);
                                            model.nif.indices.push_back(v01);
                                        }
                                    }
                                    shape.indexCount =
                                        static_cast<uint32_t>(model.nif.indices.size()) - shape.firstIndex;
                                    if (shape.indexCount > 0)
                                        model.nif.shapes.push_back(std::move(shape));
                                }
                            }
                        }
                    }
                }
                const size_t modelIndex = world.models.size();
                world.models.push_back(std::move(model));

                GameInstance inst;
                inst.modelIndex = modelIndex;
                inst.refEditorId = "TERRAIN_" + std::to_string(gridX) + "_" + std::to_string(gridY);
                inst.baseEditorId = "TERRAIN";
                inst.baseType = "LAND";
                inst.cellExterior = true;
                inst.cellGridX = gridX;
                inst.cellGridY = gridY;
                inst.isTerrain = true;
                inst.position = {0.0f, 0.0f, 0.0f};
                inst.rotation = Quat{};
                BodySettings settings;
                settings.position = inst.position;
                settings.rotation = inst.rotation;
                const NifModel &terrainNif = world.models[modelIndex].nif;
                const std::vector<Vec3> positions = ModelPositions(terrainNif);
                std::vector<uint32_t> collisionIndices;
                const bool hasAlphaOverlays = std::any_of(
                    terrainNif.shapes.begin(), terrainNif.shapes.end(),
                    [](const NifShape &s) { return s.alphaBlend; });
                if (hasAlphaOverlays && !terrainNif.shapes.empty()) {
                    // Include ALL non-overlay base shapes (TES4 cells split up to 4 quadrants
                    // into separate opaque NifShapes; taking only shapes.front() dropped 25-75%
                    // of terrain collision and let players fall through quadrant boundaries).
                    for (const NifShape &s : terrainNif.shapes) {
                        if (s.alphaBlend)
                            continue;
                        const size_t start = std::min<size_t>(s.firstIndex, terrainNif.indices.size());
                        const size_t end = std::min<size_t>(start + s.indexCount, terrainNif.indices.size());
                        collisionIndices.insert(collisionIndices.end(),
                                                terrainNif.indices.begin() + static_cast<ptrdiff_t>(start),
                                                terrainNif.indices.begin() + static_cast<ptrdiff_t>(end));
                    }
                }
                const std::vector<uint32_t> &physIndices =
                    hasAlphaOverlays && !collisionIndices.empty() ? collisionIndices : terrainNif.indices;
                const BodyId id = world.physics.AddTriangleMesh(positions, physIndices, settings);
                if (!id.IsValid()) {
                    return Fail(error, "terrain collision failed for cell (" + std::to_string(gridX) + "," +
                                           std::to_string(gridY) + "): " + world.physics.GetLastError());
                }
                inst.body = id;
                world.cell.instances.push_back(std::move(inst));
                info.hasTerrain = true;
                const int mid = gridSize / 2;
                info.centerTerrainHeight = land.heights[size_t(mid) + size_t(mid) * size_t(gridSize)] *
                                           GameUnitToMetersForEsm(world.esm);
                if (!EsmPlugin::IsTes4Family(world.esm.format))
                    info.hasWater = land.minHeight < 0.0f;
            } else if (!EsmPlugin::IsTes4Family(world.esm.format)) {
                info.hasWater = true; // flat ocean LAND record without VHGT
            }
        } else if (!EsmPlugin::IsTes4Family(world.esm.format)) {
            info.hasWater = true; // no LAND record: open ocean
        }
    } else if (esmCell != nullptr && esmCell->hasWaterHeight) {
        // Interior XCLW water plane (engine y up).
        info.hasWater = true;
        info.waterLevel = esmCell->waterHeight * GameUnitToMetersForEsm(world.esm);
    }

    std::vector<const EsmRef *> cellRefs;
    if (esmCell != nullptr) {
        cellRefs.reserve(esmCell->refs.size());
        for (const EsmRef &ref : esmCell->refs)
            cellRefs.push_back(&ref);
    }
    if (exterior && world.exteriorWorldspaceFormId != 0) {
        const EsmCell *persCell = world.esm.FindWorldspacePersistentCell(world.exteriorWorldspaceFormId);
        if (persCell != nullptr && persCell != esmCell) {
            const float cellUnits = CellUnitsForEsm(world.esm);
            for (const EsmRef &pref : persCell->refs) {
                const int32_t pgx = static_cast<int32_t>(std::floor(pref.position.x / cellUnits));
                const int32_t pgy = static_cast<int32_t>(std::floor(pref.position.y / cellUnits));
                if (pgx == gridX && pgy == gridY)
                    cellRefs.push_back(&pref);
            }
        }
    }
    if (cellRefs.empty())
        return true;

    for (const EsmRef *refPtr : cellRefs) {
        const EsmRef &ref = *refPtr;
        ++info.esmRefCount;
        if (!RefInitiallyEnabled(world.esm, ref, 0)) {
            ++info.skippedRefCount;
            continue;
        }
        const EsmObject *base = world.esm.FindObject(ref.baseFormId);
        if (base != nullptr && base->type == "LEVC") {
            const std::string resolved = ResolveLeveledObject(world.esm, *base, world.playerLevel,
                                                              world.leveledRngState, 0);
            base = resolved.empty() ? nullptr : world.esm.FindObjectByEditorId(resolved);
            if (base == nullptr) {
                ++info.skippedRefCount;
                continue; // chance-none or no eligible creature at this level
            }
        }
        if (base == nullptr) {
            ++info.skippedRefCount;
            ++info.skippedNoModelRefs;
            continue;
        }
        if (IsHiddenMarkerBase(*base)) {
            ++info.skippedRefCount;
            continue;
        }
        bool assembled = false;
        size_t characterModelIndex = 0;
        bool usePlaceholder = false;
        size_t modelIndex = 0;
        if (base->type == "NPC_") {
            bool customLoaded = false;
            if (!base->modelPath.empty()) {
                std::string modelError;
                if (LoadCachedModel(base->modelPath, world.manifest.dataDirPath, world, modelCache, modelIndex,
                                    modelError)) {
                    modelCache[LowerAscii(base->modelPath)] = modelIndex;
                    customLoaded = true;
                }
            }
            if (!customLoaded) {
                std::string assemblyError;
                const long long characterModel = EnsureCharacterModel(world, *base, &assemblyError);
                if (characterModel >= 0) {
                    assembled = true;
                    characterModelIndex = static_cast<size_t>(characterModel);
                    ++info.assembledNpcs;
                } else {
                    // Missing race/body-part mesh: keep the procedural humanoid placeholder.
                    usePlaceholder = true;
                    modelIndex = EnsureNpcPlaceholderModel(world, *base, modelCache);
                    ++info.placeholderNpcs;
                }
            }
        } else if (base->type == "CREA" && base->creature.present) {
            std::string assemblyError;
            const long long characterModel = EnsureCreatureModel(world, *base, &assemblyError);
            if (characterModel >= 0) {
                assembled = true;
                characterModelIndex = static_cast<size_t>(characterModel);
                ++info.assembledNpcs;
            } else if (!base->modelPath.empty()) {
                std::string resolvedCreaModel = base->modelPath;
                const std::string lowerCrea = LowerAscii(resolvedCreaModel);
                if (lowerCrea.size() > 13u &&
                    (lowerCrea.compare(lowerCrea.size() - 13u, 13u, "\\skeleton.nif") == 0 ||
                     lowerCrea.compare(lowerCrea.size() - 13u, 13u, "/skeleton.nif") == 0)) {
                    // Oblivion/FO3 CREA MODL points at Skeleton.NIF; probe sibling <dir><creature>.nif.
                    const std::string dir = resolvedCreaModel.substr(0, resolvedCreaModel.size() - 12u);
                    std::string trimmedDir = dir;
                    while (!trimmedDir.empty() && (trimmedDir.back() == '\\' || trimmedDir.back() == '/'))
                        trimmedDir.pop_back();
                    const size_t sep = trimmedDir.find_last_of("\\/");
                    const std::string folderName =
                        (sep == std::string::npos) ? trimmedDir : trimmedDir.substr(sep + 1u);
                    if (!folderName.empty()) {
                        const std::string sibling = dir + folderName + ".nif";
                        if (AssetExistsInWorld(sibling, "meshes", world.manifest.dataDirPath, world))
                            resolvedCreaModel = sibling;
                    }
                }
                std::string modelError;
                if (!LoadCachedModel(resolvedCreaModel, world.manifest.dataDirPath, world, modelCache, modelIndex,
                                     modelError)) {
                    RecordModelError(world, modelError);
                    if (world.directPlugin) {
                        ++info.skippedRefCount;
                        continue;
                    }
                    return Fail(error, "REFR '" + ref.editorId + "': " + modelError);
                }
                modelCache[LowerAscii(resolvedCreaModel)] = modelIndex;
            } else {
                ++info.skippedRefCount;
                ++info.skippedNoModelRefs;
                continue;
            }
        } else if (base->modelPath.empty()) {
            if (base->type == "LIGH") {
                // Invisible point-light emitter (no MODL): keep instance for the renderer's light pass.
                GameInstance lightInst;
                lightInst.modelIndex = std::numeric_limits<size_t>::max();
                lightInst.refEditorId = ref.editorId;
                lightInst.baseEditorId = base->editorId;
                lightInst.baseType = base->type;
                lightInst.cellExterior = exterior;
                lightInst.cellGridX = gridX;
                lightInst.cellGridY = gridY;
                lightInst.position = GameToEnginePoint(ref.position, GameUnitToMetersForEsm(world.esm));
                lightInst.rotation = RefEngineRotation(ref);
                lightInst.scale = std::isfinite(ref.scale) && ref.scale > 0.0f ? ref.scale : 1.0f;
                lightInst.dynamic = false;
                lightInst.visualOnly = true;
                world.cell.instances.push_back(std::move(lightInst));
                ++info.resolvedRefCount;
                continue;
            }
            ++info.skippedRefCount;
            ++info.skippedNoModelRefs;
            continue;
        } else {
            std::string resolvedModelPath = base->modelPath;
            if (base->type == "CREA") {
                const std::string lowerCrea = LowerAscii(resolvedModelPath);
                if (lowerCrea.size() > 13u &&
                    (lowerCrea.compare(lowerCrea.size() - 13u, 13u, "\\skeleton.nif") == 0 ||
                     lowerCrea.compare(lowerCrea.size() - 13u, 13u, "/skeleton.nif") == 0)) {
                    const std::string dir = resolvedModelPath.substr(0, resolvedModelPath.size() - 12u);
                    std::string trimmedDir = dir;
                    while (!trimmedDir.empty() && (trimmedDir.back() == '\\' || trimmedDir.back() == '/'))
                        trimmedDir.pop_back();
                    const size_t sep = trimmedDir.find_last_of("\\/");
                    const std::string folderName =
                        (sep == std::string::npos) ? trimmedDir : trimmedDir.substr(sep + 1u);
                    if (!folderName.empty()) {
                        const std::string sibling = dir + folderName + ".nif";
                        if (AssetExistsInWorld(sibling, "meshes", world.manifest.dataDirPath, world))
                            resolvedModelPath = sibling;
                    }
                }
            }
            std::string modelError;
            if (!LoadCachedModel(resolvedModelPath, world.manifest.dataDirPath, world, modelCache, modelIndex,
                                 modelError)) {
                modelCache[LowerAscii(resolvedModelPath)] = std::numeric_limits<size_t>::max();
                RecordModelError(world, modelError);
                if (world.directPlugin) {
                    ++info.skippedRefCount;
                    continue;
                }
                return Fail(error, "REFR '" + ref.editorId + "': " + modelError);
            }
            modelCache[LowerAscii(resolvedModelPath)] = modelIndex;
        }
        (void)usePlaceholder;

        GameInstance inst;
        inst.modelIndex = modelIndex;
        inst.refEditorId = !ref.editorId.empty()
                               ? ref.editorId
                               : (base->type == "DOOR" && ref.formId != 0
                                      ? ("__ref_" + std::to_string(ref.formId))
                                      : std::string{});
        inst.baseEditorId = base->editorId;
        inst.baseType = base->type;
        inst.cellExterior = exterior;
        inst.cellGridX = gridX;
        inst.cellGridY = gridY;
        inst.position = GameToEnginePoint(ref.position, GameUnitToMetersForEsm(world.esm));
        inst.rotation = RefEngineRotation(ref);
        const float scale = std::isfinite(ref.scale) && ref.scale > 0.0f ? ref.scale : 1.0f;
        inst.scale = scale;

        auto meshBounds = [](const NifModel &nif, Vec3 &minOut, Vec3 &maxOut) -> bool {
            if (nif.vertices.empty())
                return false;
            minOut = {nif.vertices[0].px, nif.vertices[0].py, nif.vertices[0].pz};
            maxOut = minOut;
            for (const NifVertex &v : nif.vertices) {
                minOut.x = std::min(minOut.x, v.px); minOut.y = std::min(minOut.y, v.py); minOut.z = std::min(minOut.z, v.pz);
                maxOut.x = std::max(maxOut.x, v.px); maxOut.y = std::max(maxOut.y, v.py); maxOut.z = std::max(maxOut.z, v.pz);
            }
            return true;
        };
        if (assembled) {
            CharacterModel &character = world.characterModels[characterModelIndex];
            inst.assembledCharacter = true;
            inst.characterModelIndex = characterModelIndex;
            inst.modelIndex = 0; // assembled characters render via characterModels
            const bool creature = base->type == "CREA";
            BodySettings settings;
            settings.rotation = inst.rotation;
            Vec3 halfExtents = creature ? Vec3{0.45f * scale, 0.55f * scale, 0.45f * scale}
                                        : Vec3{0.28f * scale, 0.85f * scale, 0.28f * scale};
            float centerY = (creature ? 0.55f : 0.85f) * scale;
            if (creature)
                (void)ComputeCreatureColliderBounds(character.mesh, scale, halfExtents, centerY);
            settings.position = {inst.position.x, inst.position.y + centerY, inst.position.z};
            const BodyId id = world.physics.AddBox(halfExtents, settings);
            if (!id.IsValid()) {
                const std::string message = "character collision body failed: " + world.physics.GetLastError();
                if (world.directPlugin) {
                    RecordModelError(world, message);
                    ++info.skippedRefCount;
                    continue;
                }
                return Fail(error, "REFR '" + ref.editorId + "': " + message);
            }
            CharacterInstance ci;
            ci.modelIndex = characterModelIndex;
            ci.refEditorId = ref.editorId;
            ci.baseEditorId = base->editorId;
            ci.cellExterior = exterior;
            ci.cellGridX = gridX;
            ci.cellGridY = gridY;
            ci.scale = scale;
            ci.anim = CreateCharacterAnimator(world, character);
            inst.characterIndex = static_cast<int32_t>(world.characterInstances.size());
            world.characterInstances.push_back(std::move(ci));
            inst.dynamic = false;
            inst.body = id;
            world.cell.instances.push_back(std::move(inst));
            ++info.resolvedRefCount;
            continue;
        }
        GameModel &model = world.models[modelIndex];

        if (base->type == "CREA") {
            Vec3 halfExtents{0.45f * scale, 0.55f * scale, 0.45f * scale};
            float centerY = 0.55f * scale;
            (void)ComputeCreatureColliderBounds(model.nif, scale, halfExtents, centerY);
            BodySettings settings;
            settings.position = {inst.position.x, inst.position.y + centerY, inst.position.z};
            settings.rotation = inst.rotation;
            const BodyId id = world.physics.AddBox(halfExtents, settings);
            if (!id.IsValid()) {
                const std::string message = "creature collision body failed: " + world.physics.GetLastError();
                if (world.directPlugin) {
                    RecordModelError(world, message);
                    ++info.skippedRefCount;
                    continue;
                }
                return Fail(error, "REFR '" + ref.editorId + "': " + message);
            }
            inst.dynamic = false;
            inst.body = id;
            world.cell.instances.push_back(std::move(inst));
            ++info.resolvedRefCount;
            continue;
        }

        if (IsVisualOnlyDecor(*base)) {
            // Visual-only fixtures (lights, rugs, wall hangings): keep rendering, skip physics/navmesh.
            inst.dynamic = false;
            inst.visualOnly = true;
            inst.body = BodyId{};
            world.cell.instances.push_back(std::move(inst));
            ++info.resolvedRefCount;
            continue;
        }

        const bool pickup = IsDynamicPickupType(base->type);
        auto spawnPickupBox = [&](std::string &errorOut) -> BodyId {
            if (model.nif.vertices.empty()) {
                errorOut = "pickup has no geometry";
                return BodyId{};
            }
            float mn[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max()};
            float mx[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                           -std::numeric_limits<float>::max()};
            for (const NifVertex &v : model.nif.vertices) {
                mn[0] = std::min(mn[0], v.px); mx[0] = std::max(mx[0], v.px);
                mn[1] = std::min(mn[1], v.py); mx[1] = std::max(mx[1], v.py);
                mn[2] = std::min(mn[2], v.pz); mx[2] = std::max(mx[2], v.pz);
            }
            const float s = scale;
            const Vec3 localCenter{0.5f * (mn[0] + mx[0]) * s, 0.5f * (mn[1] + mx[1]) * s,
                                   0.5f * (mn[2] + mx[2]) * s};
            // Jolt's default box convex radius is 0.05 m; keep every half extent above it.
            const float minHalfExtent = 0.06f;
            const Vec3 halfExtents{std::max(0.5f * (mx[0] - mn[0]) * s, minHalfExtent),
                                   std::max(0.5f * (mx[1] - mn[1]) * s, minHalfExtent),
                                   std::max(0.5f * (mx[2] - mn[2]) * s, minHalfExtent)};
            BodySettings settings;
            settings.dynamic = true;
            settings.position = Add(inst.position, Rotate(inst.rotation, localCenter));
            settings.rotation = inst.rotation;
            settings.friction = 0.6f;
            settings.restitution = 0.05f;
            settings.linearDamping = 0.05f;
            settings.angularDamping = 0.2f;
            const BodyId id = world.physics.AddBox(halfExtents, settings);
            if (!id.IsValid())
                errorOut = world.physics.GetLastError();
            return id;
        };
        auto spawnStaticMesh = [&](std::string &errorOut) -> BodyId {
            if (model.nif.vertices.empty() || model.nif.indices.empty()) {
                errorOut = "mesh has no geometry";
                return BodyId{};
            }
            BodySettings settings;
            settings.position = inst.position;
            settings.rotation = inst.rotation;
            if (!model.cachedStaticMeshShape.IsValid()) {
                model.cachedStaticMeshShape =
                    world.physics.CreateTriangleMeshShape(ModelPositions(model.nif), model.nif.indices);
                if (!model.cachedStaticMeshShape.IsValid()) {
                    errorOut = world.physics.GetLastError();
                    return BodyId{};
                }
            }
            const BodyId id = world.physics.AddSharedTriangleMesh(model.cachedStaticMeshShape, scale, settings);
            if (!id.IsValid())
                errorOut = world.physics.GetLastError();
            return id;
        };

        // Use decoded hknp/bhk collision when valid; malformed/missing payloads fall through to
        // the visual-mesh triangle fallback below.
        if (model.nif.hasCollision) {
            BhkBodyDesc body = model.nif.collision;
            if (pickup)
                body.dynamic = true; // loose pickups are simulated even if their NIF authors a fixed box
            else if (EsmPlugin::IsTes4Family(world.esm.format) &&
                     (base->type == "STAT" || base->type == "SCOL" || base->type == "TREE" ||
                      base->type == "ACTI"))
                body.dynamic = false; // architectural/static records stay static; movable props keep authored motion
            ScaleBhkBody(body, scale);
            body.position = Add(inst.position, Rotate(inst.rotation, body.position));
            body.rotation = Multiply(inst.rotation, body.rotation);
            body.linearVelocity = Rotate(inst.rotation, body.linearVelocity);
            body.angularVelocity = Rotate(inst.rotation, body.angularVelocity);
            std::string spawnError;
            BodyId id = SpawnBhkBody(world.physics, body, spawnError);
            if (id.IsValid()) {
                inst.dynamic = body.dynamic;
                inst.bhkCollision = true;
                inst.body = id;
                // Multi-body constrained NIF (ragdoll/cart/articulated prop): spawn the remaining
                // collision bodies and wire their authored bhk constraints into Jolt.
                if (model.nif.collisionBodies.size() > 1u && !model.nif.constraints.empty()) {
                    std::vector<BodyId> graphBodies(model.nif.collisionBodies.size(), BodyId{});
                    for (size_t bi = 0; bi < model.nif.collisionBodies.size(); ++bi) {
                        if (bi < model.nif.collisionBodyBlocks.size() &&
                            model.nif.collisionBodyBlocks[bi] == model.nif.primaryCollisionBodyBlock) {
                            graphBodies[bi] = id;
                            continue;
                        }
                        BhkBodyDesc extra = model.nif.collisionBodies[bi];
                        if (EsmPlugin::IsTes4Family(world.esm.format) &&
                            (base->type == "STAT" || base->type == "SCOL" || base->type == "TREE" ||
                             base->type == "ACTI"))
                            extra.dynamic = false;
                        ScaleBhkBody(extra, scale);
                        extra.position = Add(inst.position, Rotate(inst.rotation, extra.position));
                        extra.rotation = Multiply(inst.rotation, extra.rotation);
                        extra.linearVelocity = Rotate(inst.rotation, extra.linearVelocity);
                        extra.angularVelocity = Rotate(inst.rotation, extra.angularVelocity);
                        std::string extraError;
                        const BodyId extraId = SpawnBhkBody(world.physics, extra, extraError);
                        if (extraId.IsValid()) {
                            graphBodies[bi] = extraId;
                            inst.extraBodies.push_back(extraId);
                        }
                    }
                    auto bodyForBlock = [&](uint32_t blockIndex) -> BodyId {
                        for (size_t bi = 0; bi < model.nif.collisionBodyBlocks.size() && bi < graphBodies.size(); ++bi) {
                            if (model.nif.collisionBodyBlocks[bi] == blockIndex)
                                return graphBodies[bi];
                        }
                        return BodyId{};
                    };
                    for (const BhkConstraintDesc &authored : model.nif.constraints) {
                        BhkConstraintDesc c = authored;
                        c.pivotA = {c.pivotA.x * scale, c.pivotA.y * scale, c.pivotA.z * scale};
                        c.pivotB = {c.pivotB.x * scale, c.pivotB.y * scale, c.pivotB.z * scale};
                        const BodyId a = bodyForBlock(c.entityBlockA);
                        const BodyId b = bodyForBlock(c.entityBlockB);
                        if (!a.IsValid() || !b.IsValid() || a.value == b.value)
                            continue;
                        std::string constraintError;
                        (void)InstantiateBhkConstraint(world.physics, c, a, b, constraintError);
                    }
                }
            } else if (pickup) {
                // Static-only bhk mesh/convex hulls cannot be dynamic; use a bounds box for pickups.
                std::string pickupError;
                id = spawnPickupBox(pickupError);
                if (id.IsValid()) {
                    inst.dynamic = true;
                    inst.body = id;
                } else {
                    const std::string message = "dynamic pickup body failed: " + pickupError;
                    if (world.directPlugin) {
                        RecordModelError(world, message);
                        ++info.skippedRefCount;
                        continue;
                    }
                    return Fail(error, "REFR '" + ref.editorId + "': " + message);
                }
            } else {
                // Unsupported/degenerate bhk shape: keep the visible mesh with a static triangle-mesh body.
                std::string meshError;
                id = spawnStaticMesh(meshError);
                if (id.IsValid()) {
                    inst.dynamic = false;
                    inst.body = id;
                } else {
                    const std::string message = "bhk body spawn failed: " + spawnError + "; static mesh fallback: " +
                                                meshError;
                    if (world.directPlugin) {
                        RecordModelError(world, message);
                        ++info.skippedRefCount;
                        continue;
                    }
                    return Fail(error, "REFR '" + ref.editorId + "': " + message);
                }
            }
        } else if (pickup) {
            std::string pickupError;
            const BodyId id = spawnPickupBox(pickupError);
            if (!id.IsValid()) {
                const std::string message = "dynamic body failed: " + pickupError;
                if (world.directPlugin) {
                    RecordModelError(world, message);
                    ++info.skippedRefCount;
                    continue;
                }
                return Fail(error, "REFR '" + ref.editorId + "': " + message);
            }
            inst.dynamic = true;
            inst.body = id;
        } else if (model.nif.vertices.empty() && !model.nif.connectPoints.empty()) {
            // Attach-point-only NIF with no render mesh or collision body.
            inst.dynamic = false;
            inst.visualOnly = true;
            inst.body = BodyId{};
        } else {
            std::string meshError;
            const BodyId id = spawnStaticMesh(meshError);
            if (!id.IsValid()) {
                const std::string message = "static mesh body failed: " + meshError;
                if (world.directPlugin) {
                    RecordModelError(world, message);
                    ++info.skippedRefCount;
                    continue;
                }
                return Fail(error, "REFR '" + ref.editorId + "': " + message);
            }
            inst.dynamic = false;
            inst.body = id;
        }

        if (inst.dynamic) {
            const Vec3 bodyPos = world.physics.GetPosition(inst.body);
            const Quat bodyRot = world.physics.GetRotation(inst.body);
            inst.bodyToModelPos = Rotate(Conjugate(bodyRot), Sub(inst.position, bodyPos));
            inst.bodyToModelRot = Multiply(Conjugate(bodyRot), inst.rotation);
        }
        world.cell.instances.push_back(std::move(inst));
        ++info.resolvedRefCount;
    }
    return true;
}

// ---- Spawn selection ----------------------------------------------------------

struct SpawnCandidate {
    float x = 0.0f;
    float z = 0.0f;
    float startY = 0.0f;
    float minY = 0.0f;
};

bool HasSpawnClearance(const PhysicsWorld &physics, Vec3 feet)
{
    // Headroom for the 0.25 m radius / 1.7 m total height character capsule.
    if (physics.CastShape(0.26f, {feet.x, feet.y + 0.28f, feet.z}, {0.0f, 1.15f, 0.0f}).hit)
        return false;
    constexpr float dirs[4][2] = {{1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f}};
    for (const auto &dir : dirs) {
        const ShapeCastHit hit = physics.CastShape(0.25f, {feet.x, feet.y + 0.55f, feet.z},
                                                   {dir[0] * 0.35f, 0.0f, dir[1] * 0.35f});
        if (hit.hit && hit.fraction < 0.85f)
            return false;
    }
    return true;
}

bool FindPathgridSpawnPosition(GameWorld &world, Vec3 &out)
{
    if (!world.cell.exterior)
        return false;
    const EsmPathgridData *pathgrid = nullptr;
    if (world.esm.format != EsmPlugin::Tes3) {
        const auto pgIt = world.esm.pathgridIndex.find(LowerAscii(world.cell.editorId));
        if (pgIt != world.esm.pathgridIndex.end()) {
            for (size_t idx : pgIt->second) {
                const EsmObject &obj = world.esm.objects[idx];
                if (obj.type == "PGRD" && obj.pathgrid.present &&
                    obj.pathgrid.worldspaceFormId == world.exteriorWorldspaceFormId &&
                    obj.pathgrid.gridX == world.cell.gridX && obj.pathgrid.gridY == world.cell.gridY) {
                    pathgrid = &obj.pathgrid;
                    break;
                }
            }
        }
    }
    if (pathgrid == nullptr)
        pathgrid = world.esm.FindPathgrid(world.cell.editorId, world.cell.gridX, world.cell.gridY);
    if (pathgrid == nullptr) {
        for (const EsmObject &obj : world.esm.objects) {
            if (obj.type == "PGRD" && obj.pathgrid.present &&
                (world.esm.format == EsmPlugin::Tes3 ||
                 obj.pathgrid.worldspaceFormId == world.exteriorWorldspaceFormId) &&
                obj.pathgrid.gridX == world.cell.gridX && obj.pathgrid.gridY == world.cell.gridY) {
                pathgrid = &obj.pathgrid;
                break;
            }
        }
    }
    if (pathgrid == nullptr || pathgrid->points.empty())
        return false;
    const float cellUnits = CellUnitsForEsm(world.esm);
    const float unitScale = GameUnitToMetersForEsm(world.esm);
    const float cellCenterX = (static_cast<float>(world.cell.gridX) * cellUnits + cellUnits * 0.5f) * unitScale;
    const float cellCenterZ = -(static_cast<float>(world.cell.gridY) * cellUnits + cellUnits * 0.5f) * unitScale;
    auto pointGamePos = [&](const EsmPathgridPoint &pt) -> Vec3 {
        if (pathgrid->worldSpace)
            return {pt.fx, pt.fy, pt.fz};
        return {static_cast<float>(world.cell.gridX) * cellUnits + static_cast<float>(pt.x),
                static_cast<float>(world.cell.gridY) * cellUnits + static_cast<float>(pt.y),
                static_cast<float>(pt.z)};
    };
    std::vector<const EsmPathgridPoint *> points;
    points.reserve(pathgrid->points.size());
    for (const EsmPathgridPoint &point : pathgrid->points)
        points.push_back(&point);
    std::sort(points.begin(), points.end(), [&](const EsmPathgridPoint *a, const EsmPathgridPoint *b) {
        if (a->connectionCount != b->connectionCount)
            return a->connectionCount > b->connectionCount;
        const Vec3 ap = GameToEnginePoint(pointGamePos(*a), unitScale);
        const Vec3 bp = GameToEnginePoint(pointGamePos(*b), unitScale);
        const float adx = ap.x - cellCenterX, adz = ap.z - cellCenterZ;
        const float bdx = bp.x - cellCenterX, bdz = bp.z - cellCenterZ;
        return adx * adx + adz * adz < bdx * bdx + bdz * bdz;
    });
    for (const EsmPathgridPoint *point : points) {
        const Vec3 expected = GameToEnginePoint(pointGamePos(*point), unitScale);
        const RayHit hit = world.physics.CastRay({expected.x, expected.y + 2.0f, expected.z}, {0.0f, -5.0f, 0.0f});
        if (!hit.hit || hit.normal.y < 0.6f)
            continue;
        if (std::fabs(hit.point.y - expected.y) > 1.5f)
            continue;
        const Vec3 feet{hit.point.x, hit.point.y + 0.05f, hit.point.z};
        if (!HasSpawnClearance(world.physics, feet))
            continue;
        out = feet;
        return true;
    }
    return false;
}

void FindSpawnPosition(GameWorld &world, Vec3 &out)
{
    out = {0.0f, 0.0f, 0.0f};
    if (world.cell.instances.empty())
        return;
    float minX = std::numeric_limits<float>::max();
    float maxX = -std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxY = -std::numeric_limits<float>::max();
    float minZ = std::numeric_limits<float>::max();
    float maxZ = -std::numeric_limits<float>::max();
    float minRefY = std::numeric_limits<float>::max();
    float maxRefY = -std::numeric_limits<float>::max();
    bool any = false;
    for (const GameInstance &inst : world.cell.instances) {
        if (!world.IsInActiveCell(inst) || inst.isTerrain)
            continue;
        any = true;
        minX = std::min(minX, inst.position.x);
        maxX = std::max(maxX, inst.position.x);
        minY = std::min(minY, inst.position.y);
        maxY = std::max(maxY, inst.position.y);
        minZ = std::min(minZ, inst.position.z);
        maxZ = std::max(maxZ, inst.position.z);
        if (!inst.dynamic) {
            minRefY = std::min(minRefY, inst.position.y);
            maxRefY = std::max(maxRefY, inst.position.y);
        }
    }
    if (!any)
        return;
    if (!(minRefY <= maxRefY)) {
        minRefY = minY;
        maxRefY = maxY;
    }
    const Vec3 bboxCenter{0.5f * (minX + maxX), 0.5f * (minY + maxY), 0.5f * (minZ + maxZ)};
    Vec3 target = bboxCenter;
    if (!world.cell.exterior) {
        // Prefer the arrival point of a door that leads into this interior cell (the same
        // destination TeleportThroughDoor uses), like vanilla new-game arrival positions.
        for (const EsmCell &cell : world.esm.cells) {
            if (cell.IsInterior())
                continue;
            for (const EsmRef &ref : cell.refs) {
                if (!ref.hasXtel || ref.xtelCellEditorId != world.cell.editorId)
                    continue;
                const EsmObject *base = world.esm.FindObjectByEditorId(ref.baseEditorId);
                if (base == nullptr || base->type != "DOOR")
                    continue;
                const Vec3 arrival = GameToEnginePoint(ref.xtelPosition, GameUnitToMetersForEsm(world.esm));
                // Clamp the downward floor-settle probe below any overhead ceiling (e.g. Morrowind
                // RootCollisionNode ceilings lower than arrival.y + 1.5 m) because single-hit Jolt
                // MeshShape::CastRay tests triangles two-sided.
                const RayHit ceilHit = world.physics.CastRay({arrival.x, arrival.y + 0.05f, arrival.z},
                                                             {0.0f, 1.45f, 0.0f});
                float startOffset = 1.5f;
                if (ceilHit.hit && ceilHit.normal.y < -0.2f)
                    startOffset = std::max(0.05f, std::min(1.5f, ceilHit.point.y - arrival.y - 0.10f));
                const RayHit hit = world.physics.CastRay({arrival.x, arrival.y + startOffset, arrival.z},
                                                         {0.0f, -(startOffset + 6.0f), 0.0f});
                if (!hit.hit || hit.normal.y < 0.6f)
                    continue;
                const Vec3 feet{hit.point.x, hit.point.y + 0.05f, hit.point.z};
                if (!HasSpawnClearance(world.physics, feet))
                    continue;
                out = feet;
                return;
            }
        }
    }
    std::vector<SpawnCandidate> candidates;
    if (world.cell.exterior) {
        const float cellUnits = CellUnitsForEsm(world.esm);
        const float unitScale = GameUnitToMetersForEsm(world.esm);
        const float centerOffset = cellUnits * 0.5f;
        const float cx = (static_cast<float>(world.cell.gridX) * cellUnits + centerOffset) * unitScale;
        const float cy = (static_cast<float>(world.cell.gridY) * cellUnits + centerOffset) * unitScale;
        const Vec3 exteriorCenter{cx, 0.0f, -cy};
        target = exteriorCenter;
        SpawnCandidate center;
        center.x = exteriorCenter.x;
        center.z = exteriorCenter.z;
        center.startY = maxRefY + 5.0f;
        center.minY = minRefY - 20.0f;
        candidates.push_back(center);
    }
    std::vector<const GameInstance *> statics;
    statics.reserve(world.cell.instances.size());
    std::vector<float> staticHeights;
    for (const GameInstance &inst : world.cell.instances) {
        if (!world.IsInActiveCell(inst) || inst.isTerrain)
            continue;
        if (!inst.dynamic && !inst.collected) {
            statics.push_back(&inst);
            staticHeights.push_back(inst.position.y);
        }
    }
    float floorHeight = 0.0f;
    if (!staticHeights.empty()) {
        std::sort(staticHeights.begin(), staticHeights.end());
        // Low quantile tracks the real floor; the median sits at table/decoration height and
        // used to pick tabletops as interior spawn surfaces.
        floorHeight = staticHeights[staticHeights.size() * 15 / 100];
    }
    std::sort(statics.begin(), statics.end(), [&](const GameInstance *a, const GameInstance *b) {
        const float adx = a->position.x - target.x, adz = a->position.z - target.z;
        const float bdx = b->position.x - target.x, bdz = b->position.z - target.z;
        return adx * adx + adz * adz < bdx * bdx + bdz * bdz;
    });
    const size_t limit = std::min<size_t>(statics.size(), 96);
    for (size_t i = 0; i < limit; ++i) {
        const GameInstance &inst = *statics[i];
        SpawnCandidate candidate;
        candidate.x = inst.position.x;
        candidate.z = inst.position.z;
        // Start 2 m above the ref origin so interior ceilings stay above the ray while floors stay below.
        candidate.startY = inst.position.y + 2.0f;
        candidate.minY = inst.position.y - 6.0f;
        candidates.push_back(candidate);
    }
    bool found = false;
    bool foundAny = false;
    float bestScore = std::numeric_limits<float>::max();
    float bestAnyScore = std::numeric_limits<float>::max();
    Vec3 best{};
    Vec3 bestAny{};
    for (const SpawnCandidate &candidate : candidates) {
        if (!(candidate.startY > candidate.minY + 0.5f))
            continue;
        const Vec3 origin{candidate.x, candidate.startY, candidate.z};
        const Vec3 direction{0.0f, -(candidate.startY - candidate.minY), 0.0f};
        const RayHit hit = world.physics.CastRay(origin, direction);
        if (!hit.hit || hit.normal.y < 0.6f)
            continue;
        if (hit.point.y > candidate.startY - 0.05f)
            continue;
        // Prefer surfaces near the cell's floor height (over tabletops, rooftops and ceilings).
        const float score = std::fabs(hit.point.y - floorHeight);
        const Vec3 feet{hit.point.x, hit.point.y + 0.05f, hit.point.z};
        if (!foundAny || score < bestAnyScore) {
            foundAny = true;
            bestAnyScore = score;
            bestAny = feet;
        }
        if (found && score >= bestScore)
            continue;
        if (!HasSpawnClearance(world.physics, feet))
            continue;
        found = true;
        bestScore = score;
        best = feet;
    }
    if (found) {
        out = best;
        return;
    }
    if (foundAny) {
        out = bestAny;
        return;
    }
    out = {bboxCenter.x, minRefY + 1.0f, bboxCenter.z};
}

bool AssetExistsInWorld(const std::string &rawPath, const char *category, const std::string &dataDir,
                        const GameWorld &world)
{
    if (rawPath.empty())
        return false;
    std::string rel = NormalizeRelAssetPath(rawPath);
    std::vector<std::string> candidates;
    candidates.push_back(rel);
    if (category != nullptr && category[0] != '\0') {
        const std::string prefix = std::string(category) + "/";
        if (rel.size() < prefix.size() || LowerAscii(rel.substr(0, prefix.size())) != prefix)
            candidates.push_back(prefix + rel);
    }
    for (const std::string &cand : candidates) {
        if (LoosePathMayExist(world, dataDir, cand)) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(std::filesystem::u8path(dataDir) / std::filesystem::u8path(cand), ec))
                return true;
        }
        const std::string key = LowerAscii(cand);
        if (!world.ba2Index.empty()) {
            if (world.ba2Index.find(key) != world.ba2Index.end())
                return true;
        } else {
            for (const Ba2Reader &ba2 : world.ba2Archives) {
                if (ba2.Contains(cand))
                    return true;
            }
        }
        if (!world.bsaIndex.empty()) {
            if (world.bsaIndex.find(key) != world.bsaIndex.end())
                return true;
        } else {
            for (const BsaReader &bsa : world.bsaArchives) {
                if (bsa.Contains(cand))
                    return true;
            }
        }
    }
    return false;
}

} // namespace

bool ComputeCreatureColliderBounds(const NifModel &nif, float scale, Vec3 &halfExtents, float &centerY)
{
    if (nif.vertices.empty())
        return false;
    float minX = nif.vertices[0].px, maxX = minX;
    float minY = nif.vertices[0].py, maxY = minY;
    float minZ = nif.vertices[0].pz, maxZ = minZ;
    for (const NifVertex &v : nif.vertices) {
        minX = std::min(minX, v.px); maxX = std::max(maxX, v.px);
        minY = std::min(minY, v.py); maxY = std::max(maxY, v.py);
        minZ = std::min(minZ, v.pz); maxZ = std::max(maxZ, v.pz);
    }
    halfExtents = {std::max(0.5f * (maxX - minX) * scale, 0.08f),
                   std::max(0.5f * (maxY - minY) * scale, 0.08f),
                   std::max(0.5f * (maxZ - minZ) * scale, 0.08f)};
    centerY = 0.5f * (minY + maxY) * scale;
    return true;
}

void ResolveModelExternalRefs(const GameWorld &world, const std::string &dataDir, NifModel &model)
{
    for (NifShape &shape : model.shapes) {
        // Bridge BSGeometry external .mesh references using existing NifShape fields.
        if (shape.vertexCount == 0u && shape.indexCount == 0u && !shape.name.empty()) {
            const std::string normalizedName = NormalizeRelAssetPath(shape.name);
            std::vector<std::string> meshCandidates;
            if (EndsWithInsensitive(normalizedName, ".mesh")) {
                meshCandidates.push_back(normalizedName);
            } else {
                meshCandidates.push_back(normalizedName + ".mesh");
            }
            for (const std::string &cand : meshCandidates) {
                std::vector<uint8_t> meshBytes;
                std::string meshSource;
                if (!TryLoadAssetBytes(cand, "geometries", dataDir, world, meshBytes, meshSource))
                    continue;
                NifModel externalMesh;
                std::string meshError;
                if (!MeshReader::Parse(meshBytes.data(), meshBytes.size(), externalMesh, meshError))
                    continue;
                if (externalMesh.vertices.empty() || externalMesh.indices.empty())
                    continue;
                const uint32_t baseVertex = static_cast<uint32_t>(model.vertices.size());
                const uint32_t baseIndex = static_cast<uint32_t>(model.indices.size());
                model.vertices.reserve(model.vertices.size() + externalMesh.vertices.size());
                const bool hasSkinBoneData =
                    shape.skinInfoIndex >= 0 &&
                    static_cast<size_t>(shape.skinInfoIndex) < model.skinInfos.size() &&
                    model.skinInfos[static_cast<size_t>(shape.skinInfoIndex)].hasSkinData &&
                    !model.skinInfos[static_cast<size_t>(shape.skinInfoIndex)].boneData.empty();
                // Skinned CE2 shapes with BSSkin::BoneData are already aligned from mesh-local space
                // directly into skeleton bind space via world[bone] * BoneData[bone] in AppendSkyrimShape;
                // applying BSGeometry localTransform here would double-translate/rotate bodies and heads.
                const bool applyXform = shape.hasLocalTransform && !hasSkinBoneData;
                const Quat q = shape.localRotation;
                const Vec3 t = shape.localTranslation;
                const Vec3 sc = shape.localScale;
                const float invSx = std::fabs(sc.x) > 1.0e-6f ? (1.0f / sc.x) : 1.0f;
                const float invSy = std::fabs(sc.y) > 1.0e-6f ? (1.0f / sc.y) : 1.0f;
                const float invSz = std::fabs(sc.z) > 1.0e-6f ? (1.0f / sc.z) : 1.0f;
                const bool flipWinding = (sc.x * sc.y * sc.z) < 0.0f;
                auto rotVec = [&](Vec3 v) -> Vec3 {
                    const Vec3 u{q.x, q.y, q.z};
                    const Vec3 uv{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
                    const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
                    return {v.x + 2.0f * (q.w * uv.x + uuv.x), v.y + 2.0f * (q.w * uv.y + uuv.y),
                            v.z + 2.0f * (q.w * uv.z + uuv.z)};
                };
                for (NifVertex v : externalMesh.vertices) {
                    if (applyXform) {
                        const Vec3 p = rotVec({v.px * sc.x, v.py * sc.y, v.pz * sc.z});
                        v.px = p.x + t.x;
                        v.py = p.y + t.y;
                        v.pz = p.z + t.z;
                        Vec3 ns{v.nx * invSx, v.ny * invSy, v.nz * invSz};
                        const float nlen = std::sqrt(ns.x * ns.x + ns.y * ns.y + ns.z * ns.z);
                        if (nlen > 1.0e-6f) {
                            ns.x /= nlen;
                            ns.y /= nlen;
                            ns.z /= nlen;
                        }
                        const Vec3 n = rotVec(ns);
                        v.nx = n.x;
                        v.ny = n.y;
                        v.nz = n.z;
                        if (v.tw != 0.0f) {
                            Vec3 ts = rotVec({v.tx, v.ty, v.tz});
                            const float tlen = std::sqrt(ts.x * ts.x + ts.y * ts.y + ts.z * ts.z);
                            if (tlen > 1.0e-6f) {
                                v.tx = ts.x / tlen;
                                v.ty = ts.y / tlen;
                                v.tz = ts.z / tlen;
                            }
                            if (flipWinding)
                                v.tw = -v.tw;
                        }
                    }
                    model.vertices.push_back(v);
                }
                model.indices.reserve(model.indices.size() + externalMesh.indices.size());
                if (applyXform && flipWinding) {
                    for (size_t ii = 0; ii + 2 < externalMesh.indices.size(); ii += 3) {
                        model.indices.push_back(baseVertex + externalMesh.indices[ii]);
                        model.indices.push_back(baseVertex + externalMesh.indices[ii + 2]);
                        model.indices.push_back(baseVertex + externalMesh.indices[ii + 1]);
                    }
                } else {
                    for (uint32_t idx : externalMesh.indices)
                        model.indices.push_back(baseVertex + idx);
                }
                shape.firstVertex = baseVertex;
                shape.vertexCount = static_cast<uint32_t>(externalMesh.vertices.size());
                shape.firstIndex = baseIndex;
                shape.indexCount = static_cast<uint32_t>(externalMesh.indices.size());
                shape.hasLocalTransform = false;
                if (!externalMesh.shapeSkins.empty() &&
                    !externalMesh.shapeSkins[0].boneIndices.empty() &&
                    externalMesh.shapeSkins[0].boneIndices.size() == externalMesh.vertices.size()) {
                    if (shape.skinIndex >= 0 && static_cast<size_t>(shape.skinIndex) < model.shapeSkins.size()) {
                        NifShapeSkin &dstSkin = model.shapeSkins[static_cast<size_t>(shape.skinIndex)];
                        dstSkin.boneIndices = std::move(externalMesh.shapeSkins[0].boneIndices);
                        dstSkin.boneWeights = std::move(externalMesh.shapeSkins[0].boneWeights);
                    } else {
                        shape.skinIndex = static_cast<int32_t>(model.shapeSkins.size());
                        model.shapeSkins.push_back(std::move(externalMesh.shapeSkins[0]));
                    }
                }
                break;
            }
        }

        // Resolve .bgsm / .bgem / .mat material references to populate diffuse/normal slots.
        if (!shape.materialPath.empty()) {
            std::vector<uint8_t> matBytes;
            std::string matSource;
            MaterialInfo matInfo;
            bool resolvedMat = false;
            const std::string lowMatPath = LowerAscii(shape.materialPath);
            const bool isStarfieldMat = EndsWithInsensitive(lowMatPath, ".mat");
            if (isStarfieldMat && world.starfieldCdb.Loaded()) {
                // Fast-path Starfield .mat straight to CDB; fall through to .mat file if diffuse is missing.
                resolvedMat = world.starfieldCdb.Resolve(shape.materialPath, matInfo);
            }
            if ((!resolvedMat || (isStarfieldMat && matInfo.diffuseTexture.empty())) &&
                TryLoadAssetBytes(shape.materialPath, "materials", dataDir, world, matBytes, matSource)) {
                MaterialInfo fileMat;
                if (ParseMaterial(shape.materialPath, matBytes.data(), matBytes.size(), fileMat, nullptr)) {
                    if (!resolvedMat) {
                        matInfo = std::move(fileMat);
                        resolvedMat = true;
                    } else {
                        if (matInfo.diffuseTexture.empty()) matInfo.diffuseTexture = fileMat.diffuseTexture;
                        if (matInfo.normalTexture.empty()) matInfo.normalTexture = fileMat.normalTexture;
                        if (matInfo.roughnessTexture.empty()) matInfo.roughnessTexture = fileMat.roughnessTexture;
                        if (matInfo.metalnessTexture.empty()) matInfo.metalnessTexture = fileMat.metalnessTexture;
                        if (matInfo.aoTexture.empty()) matInfo.aoTexture = fileMat.aoTexture;
                        if (matInfo.emissiveTexture.empty()) matInfo.emissiveTexture = fileMat.emissiveTexture;
                        if (matInfo.opacityTexture.empty()) matInfo.opacityTexture = fileMat.opacityTexture;
                    }
                }
                if (!isStarfieldMat && world.starfieldCdb.Loaded()) {
                    MaterialInfo cdbInfo;
                    if (world.starfieldCdb.Resolve(shape.materialPath, cdbInfo)) {
                        if (matInfo.diffuseTexture.empty()) matInfo.diffuseTexture = cdbInfo.diffuseTexture;
                        if (matInfo.normalTexture.empty()) matInfo.normalTexture = cdbInfo.normalTexture;
                        if (matInfo.roughnessTexture.empty()) matInfo.roughnessTexture = cdbInfo.roughnessTexture;
                        if (matInfo.metalnessTexture.empty()) matInfo.metalnessTexture = cdbInfo.metalnessTexture;
                        if (matInfo.aoTexture.empty()) matInfo.aoTexture = cdbInfo.aoTexture;
                        if (matInfo.emissiveTexture.empty()) matInfo.emissiveTexture = cdbInfo.emissiveTexture;
                        if (matInfo.opacityTexture.empty()) matInfo.opacityTexture = cdbInfo.opacityTexture;
                        if (!matInfo.hasBaseTint && cdbInfo.hasBaseTint) {
                            matInfo.hasBaseTint = true;
                            matInfo.baseTintIsLerp = cdbInfo.baseTintIsLerp;
                            std::memcpy(matInfo.baseTint, cdbInfo.baseTint, sizeof(matInfo.baseTint));
                            matInfo.baseTintWeight = cdbInfo.baseTintWeight;
                        }
                    }
                }
            } else if (!resolvedMat && world.starfieldCdb.Loaded()) {
                resolvedMat = world.starfieldCdb.Resolve(shape.materialPath, matInfo);
            }
            if (resolvedMat) {
                if (shape.diffuseTexture.empty() && !matInfo.diffuseTexture.empty())
                    shape.diffuseTexture = matInfo.diffuseTexture;
                if (shape.normalTexture.empty() && !matInfo.normalTexture.empty())
                    shape.normalTexture = matInfo.normalTexture;
                if (shape.roughnessTexture.empty() && !matInfo.roughnessTexture.empty())
                    shape.roughnessTexture = matInfo.roughnessTexture;
                if (shape.metalnessTexture.empty() && !matInfo.metalnessTexture.empty())
                    shape.metalnessTexture = matInfo.metalnessTexture;
                if (shape.aoTexture.empty() && !matInfo.aoTexture.empty())
                    shape.aoTexture = matInfo.aoTexture;
                if (shape.emissiveTexture.empty() && !matInfo.emissiveTexture.empty())
                    shape.emissiveTexture = matInfo.emissiveTexture;
                if (shape.opacityTexture.empty() && !matInfo.opacityTexture.empty()) {
                    if (AssetExistsInWorld(matInfo.opacityTexture, "textures", dataDir, world))
                        shape.opacityTexture = matInfo.opacityTexture;
                }
                if (matInfo.alphaTest) {
                    shape.alphaTest = true;
                    shape.alphaBlend = false;
                    if (matInfo.alphaRef > 0.0f)
                        shape.alphaThreshold = matInfo.alphaRef;
                } else if (matInfo.alphaBlend) {
                    shape.alphaBlend = true;
                    shape.alphaTest = false;
                } else if (isStarfieldMat) {
                    shape.alphaTest = false;
                    shape.alphaBlend = false;
                }
                if (matInfo.isDecal)
                    shape.isDecal = true;
                if (matInfo.twoSided)
                    shape.twoSided = true;
                shape.ssr = shape.ssr || matInfo.ssr;
                shape.wetnessSsr = shape.wetnessSsr || matInfo.wetnessSsr;
                if (matInfo.hasBaseTint) {
                    shape.hasBaseTint = true;
                    shape.baseTintIsLerp = matInfo.baseTintIsLerp;
                    std::memcpy(shape.baseTint, matInfo.baseTint, sizeof(shape.baseTint));
                    shape.baseTintWeight = matInfo.baseTintWeight;
                }
                if (matInfo.hasLayer1 && !matInfo.layer1Diffuse.empty()) {
                    shape.hasLayer1 = true;
                    shape.layer1Diffuse = matInfo.layer1Diffuse;
                    shape.layer1Normal = matInfo.layer1Normal;
                    shape.layer1Roughness = matInfo.layer1Roughness;
                    shape.blendMaskTexture = matInfo.blendMaskTexture;
                    shape.layer1UvScale[0] = matInfo.layer1UvScale[0];
                    shape.layer1UvScale[1] = matInfo.layer1UvScale[1];
                    shape.layer1UvOffset[0] = matInfo.layer1UvOffset[0];
                    shape.layer1UvOffset[1] = matInfo.layer1UvOffset[1];
                    shape.layer1BlendMode = matInfo.layer1BlendMode;
                }
                if (matInfo.hasUvScale && world.esm.format == EsmPlugin::Starfield && shape.skinIndex < 0) {
                    const uint32_t vStart = shape.firstVertex;
                    const uint32_t vEnd = std::min<uint32_t>(
                        static_cast<uint32_t>(model.vertices.size()), vStart + shape.vertexCount);
                    for (uint32_t vi = vStart; vi < vEnd; ++vi) {
                        model.vertices[vi].u *= matInfo.uvScale[0];
                        model.vertices[vi].v *= matInfo.uvScale[1];
                    }
                }
            }
        }
    }
    model.vertexCount = static_cast<uint32_t>(model.vertices.size());
    model.triangleCount = static_cast<uint32_t>(model.indices.size() / 3u);
    model.shapeCount = static_cast<uint32_t>(model.shapes.size());
}

NifModel BuildTerrainModel(const EsmLandData &land, const EsmPlugin &esm)
{
    return BuildTerrainModelImpl(land, esm);
}

std::string ResolveLeveledItemId(const EsmPlugin &esm, const std::string &listEditorId, bool creature,
                                 int playerLevel, uint32_t &rngState)
{
    const EsmObject *list = esm.FindObjectByEditorId(listEditorId);
    if (list == nullptr || (list->type != "LEVI" && list->type != "LEVC") || !list->leveledList.present)
        return {};
    (void)creature;
    return ResolveLeveledObject(esm, *list, playerLevel, rngState, 0);
}

std::vector<std::pair<std::string, int>> ResolveInitialInventory(const EsmPlugin &esm, const EsmObject &base,
                                                                 int playerLevel, uint32_t &rngState)
{
    std::vector<std::pair<std::string, int>> out;
    for (const EsmNpcItem &item : base.inventory) {
        if (item.count <= 0 || item.itemEditorId.empty())
            continue;
        AppendInitialInventoryItem(esm, item.itemEditorId, item.count, out, playerLevel, rngState, true, 0);
    }
    return out;
}

const StreamedCell *GameWorld::FindStreamedCell(int32_t gridX, int32_t gridY) const
{
    for (const StreamedCell &c : streamedCells) {
        if (c.gridX == gridX && c.gridY == gridY)
            return &c;
    }
    return nullptr;
}

const StreamedCell *GameWorld::ActiveStreamedCell() const
{
    return FindStreamedCell(cell.gridX, cell.gridY);
}

const LodTerrainTile *GameWorld::FindLodTerrainTile(int32_t gridX, int32_t gridY) const
{
    for (const LodTerrainTile &tile : lodTerrainTiles) {
        if (tile.gridX == gridX && tile.gridY == gridY)
            return &tile;
    }
    return nullptr;
}

bool GameWorld::IsInActiveCell(const GameInstance &inst) const
{
    if (!cell.exterior)
        return !inst.cellExterior;
    return inst.cellExterior && inst.cellGridX == cell.gridX && inst.cellGridY == cell.gridY;
}

CharacterInstance *GameWorld::FindCharacterForInstance(const GameInstance &inst)
{
    if (!inst.assembledCharacter || inst.characterIndex < 0 ||
        static_cast<size_t>(inst.characterIndex) >= characterInstances.size())
        return nullptr;
    return &characterInstances[static_cast<size_t>(inst.characterIndex)];
}

const CharacterInstance *GameWorld::FindCharacterForInstance(const GameInstance &inst) const
{
    if (!inst.assembledCharacter || inst.characterIndex < 0 ||
        static_cast<size_t>(inst.characterIndex) >= characterInstances.size())
        return nullptr;
    return &characterInstances[static_cast<size_t>(inst.characterIndex)];
}

const CharacterAnimSet *GameWorld::FindCharacterAnimSet(const std::string &kind) const
{
    const auto it = characterAnimSets.find(kind);
    return it == characterAnimSets.end() ? nullptr : &it->second;
}

void EnginePositionToCellGrid(Vec3 enginePosition, int32_t &gridX, int32_t &gridY)
{
    const float gameX = enginePosition.x / kNifGameUnitToMeters;
    const float gameY = -enginePosition.z / kNifGameUnitToMeters;
    gridX = static_cast<int32_t>(std::floor(gameX / kCellUnits));
    gridY = static_cast<int32_t>(std::floor(gameY / kCellUnits));
}

void EnginePositionToCellGrid(const EsmPlugin &esm, Vec3 enginePosition, int32_t &gridX, int32_t &gridY)
{
    const float units = CellUnitsForEsm(esm);
    const float unitScale = GameUnitToMetersForEsm(esm);
    const float gameX = enginePosition.x / unitScale;
    const float gameY = -enginePosition.z / unitScale;
    gridX = static_cast<int32_t>(std::floor(gameX / units));
    gridY = static_cast<int32_t>(std::floor(gameY / units));
}

static void AppendCellRefsAtOffset(const EsmPlugin &esm, const EsmCell &src, Vec3 originEngine, Quat rotEngine,
                                     const std::string &refPrefix, EsmCell &dst,
                                     std::vector<std::string> *filteredOut)
{
    for (const EsmRef &r : src.refs) {
        if (IsSpaceshipHelperRef(esm, r)) {
            if (filteredOut != nullptr) {
                const EsmObject *base = esm.FindObject(r.baseFormId);
                char line[512];
                std::snprintf(line, sizeof(line), "REFR=0x%08x cell=0x%08x base=0x%08x type=%s edid=%s model=%s%s",
                              r.formId, src.formId, r.baseFormId, base ? base->type.c_str() : "?",
                              base ? base->editorId.c_str() : "", base ? base->modelPath.c_str() : "",
                              r.initiallyDisabled ? " [initially-disabled]" : "");
                filteredOut->push_back(line);
            }
            continue;
        }
        EsmRef nr = r;
        if (!refPrefix.empty())
            nr.editorId = refPrefix + r.editorId;
        const Vec3 localE = GameToEnginePoint(r.position, 1.0f);
        const Vec3 shift = Rotate(rotEngine, localE);
        const Vec3 targetE{originEngine.x + shift.x, originEngine.y + shift.y, originEngine.z + shift.z};
        nr.position = Vec3{targetE.x, -targetE.z, targetE.y};
        const Quat composed = Multiply(rotEngine, EngineQuatFromGameEuler(r.rotation));
        nr.hasEngineRotation = true;
        nr.engineRotation[0] = composed.x;
        nr.engineRotation[1] = composed.y;
        nr.engineRotation[2] = composed.z;
        nr.engineRotation[3] = composed.w;
        nr.rotation = Vec3{};
        dst.refs.push_back(nr);
    }
}

static void AppendShipModulesToCell(const EsmPlugin &esm, const AssembledSpaceship &ship, bool interior,
                                      Vec3 originEngine, Quat rotEngine, const std::string &refPrefix,
                                      EsmCell &cell, std::vector<std::string> *filteredOut)
{
    for (const SpaceshipModuleInfo &m : ship.modules) {
        const uint32_t cid = interior ? m.interiorCell : m.exteriorCell;
        if (cid == 0u)
            continue;
        const EsmCell *src = esm.FindCellByFormId(cid);
        if (src == nullptr)
            continue;
        const Vec3 modLocal =
            GameToEnginePoint(Vec3{m.placement.position[0], m.placement.position[1], m.placement.position[2]}, 1.0f);
        const Quat modLocalRot = EngineQuatFromGameEuler(
            Vec3{m.placement.rotation[0], m.placement.rotation[1], m.placement.rotation[2]});
        const Vec3 modPos{originEngine.x + Rotate(rotEngine, modLocal).x,
                          originEngine.y + Rotate(rotEngine, modLocal).y,
                          originEngine.z + Rotate(rotEngine, modLocal).z};
        const Quat modRot = Multiply(rotEngine, modLocalRot);
        AppendCellRefsAtOffset(esm, *src, modPos, modRot, refPrefix, cell, filteredOut);
    }
}

EsmCell BuildSpaceshipSyntheticCell(const EsmPlugin &esm, const AssembledSpaceship &ship, bool interior,
                                    std::vector<std::string> *filteredOut)
{
    EsmCell cell;
    cell.formId = 0xFEEB0001u;
    cell.editorId = interior ? "ShipTestInterior" : "ShipTestExterior";
    cell.fullName = cell.editorId;
    cell.flags = 0x01u; // interior: no exterior terrain/worldspace streaming
    cell.isWorldspacePersistent = false;
    AppendShipModulesToCell(esm, ship, interior, Vec3{}, Quat{}, "", cell, filteredOut);
    return cell;
}

bool LoadGameWorld(const std::string &gameJsonPath, GameWorld &world, std::string &error,
                   const std::string &cellOverride, int32_t cellGridX, int32_t cellGridY,
                   EsmPlugin *reuseEsm, const GameWorldLoadOptions *loadOptions)
{
    error.clear();
    // Stop any background cell worker before the ESM/world it reads is replaced.
    world.asyncStreamer.reset();
    ++world.revision;
    bool reusedEsm = false;
    if (reuseEsm != nullptr && !reuseEsm->cells.empty()) {
        world.esm = std::move(*reuseEsm);
        *reuseEsm = EsmPlugin{};
        reusedEsm = true;
    } else {
        world.esm = EsmPlugin{};
    }
    world.bsaArchives.clear();
    world.ba2Archives.clear();
    world.models.clear();
    world.cell = GameCell{};
    world.streamedCells.clear();
    world.esmRefCount = 0;
    world.resolvedRefCount = 0;
    world.skippedRefCount = 0;
    world.skippedNoModelRefs = 0;
    world.staticBodies = 0;
    world.dynamicBodies = 0;
    world.nifWithBhk = 0;
    world.collisionHknpDecoded = 0;
    world.collisionBhkDecoded = 0;
    world.visualMeshFallbackBodies = 0;
    world.collisionNoBlockFallback = 0;
    world.collisionDecodeFailedFallback = 0;
    world.collisionPickupBoundsFallback = 0;
    world.terrainCells = 0;
    world.lodTerrainTileCount = 0;
    world.lodTerrainTiles.clear();
    world.lodRadius = loadOptions != nullptr ? std::clamp(loadOptions->lodRadius, 0, 8) : 3;
    world.placeholderNpcs = 0;
    world.assembledNpcs = 0;
    world.hasWater = false;
    world.waterLevel = 0.0f;
    world.gravity = (loadOptions != nullptr && loadOptions->hasGravityOverride)
                        ? loadOptions->gravityOverride
                        : PhysicsWorld::DefaultGravity;
    world.droppedSerial = 1;
    world.physics.SetGravity(world.gravity);
    world.player = CharacterId{};
    world.directPlugin = false;
    world.exteriorWorldspaceFormId = 0;
    world.modelErrors.clear();
    world.characterInstances.clear();
    world.characterModels.clear();
    world.characterAnimSets.clear();
    world.partModels.clear();
    world.partModelCache.clear();
    world.characterModelCache.clear();

    bool directPlugin = false;
    {
        std::string ext = std::filesystem::u8path(gameJsonPath).extension().u8string();
        for (char &ch : ext)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        directPlugin = (ext == ".esm" || ext == ".esp" || ext == ".esl");
    }
    world.directPlugin = directPlugin;
    if (directPlugin) {
        const std::filesystem::path pluginFsPath = std::filesystem::u8path(gameJsonPath);
        world.manifest = GameManifest{};
        world.manifest.title = pluginFsPath.stem().u8string();
        world.manifest.plugin = pluginFsPath.filename().u8string();
        world.manifest.pluginPath = pluginFsPath.u8string();
        world.manifest.dataDirPath = pluginFsPath.parent_path().u8string();
        world.manifest.startCell = !cellOverride.empty() ? cellOverride : std::string("Seyda Neen");
    } else if (!LoadGameManifest(gameJsonPath, world.manifest, error)) {
        return false;
    }
    if (loadOptions != nullptr && !loadOptions->dataDirOverride.empty()) {
        std::error_code dirEc;
        std::filesystem::path overrideDir = std::filesystem::u8path(loadOptions->dataDirOverride);
        if (overrideDir.is_relative()) {
            const std::filesystem::path absoluteDir = std::filesystem::absolute(overrideDir, dirEc);
            if (!dirEc)
                overrideDir = absoluteDir;
        }
        world.manifest.dataDirPath = overrideDir.lexically_normal().generic_u8string();
        if (!directPlugin && !world.manifest.plugin.empty()) {
            const std::filesystem::path pluginRel = std::filesystem::u8path(world.manifest.plugin);
            if (!pluginRel.is_absolute()) {
                std::error_code pluginEc;
                const std::filesystem::path candidate = overrideDir / pluginRel;
                if (std::filesystem::is_regular_file(candidate, pluginEc))
                    world.manifest.pluginPath = candidate.lexically_normal().generic_u8string();
            }
        }
    }
    const auto tWorldStart = std::chrono::steady_clock::now();
    double ba2Ms = 0.0, cdbMs = 0.0;
    LoadBsaArchives(world, &ba2Ms, &cdbMs);
    const auto tEsmStart = std::chrono::steady_clock::now();
    if (!reusedEsm) {
        const std::vector<std::string> noMasters;
        const std::vector<std::string> &masters =
            loadOptions != nullptr ? loadOptions->masterPaths : noMasters;
        const std::string stringsLanguage = (loadOptions != nullptr && !loadOptions->stringsLanguage.empty())
                                                ? loadOptions->stringsLanguage
                                                : std::string("en");
        if (!EsmReader::LoadWithOverlay(world.manifest.pluginPath, masters, world.manifest.dataDirPath,
                                        world.esm, error, stringsLanguage))
            return false;
    }
    const double esmMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tEsmStart).count();

    std::string shipCellOverride;
    world.enemyShipSpawns.clear();
    world.dockStationSpawns.clear();
    const uint32_t shipTestFormId = loadOptions != nullptr ? loadOptions->spaceshipTestFormId : 0u;
    if (shipTestFormId != 0u) {
        AssembledSpaceship ship;
        std::string shipErr;
        if (!AssembleSpaceship(world.esm, shipTestFormId, ship, shipErr))
            return Fail(error, "spaceship test: " + shipErr);
        world.spaceship = ship;
        world.spaceshipActive = true;
        const bool interiorView = loadOptions != nullptr && loadOptions->spaceshipView != 0;
        world.shipFilteredHelpers.clear();
        EsmCell shipCell = BuildSpaceshipSyntheticCell(world.esm, ship, interiorView, &world.shipFilteredHelpers);
        if (!interiorView && loadOptions != nullptr && loadOptions->spaceshipCombatTest) {
            struct EnemyPlacement {
                uint32_t formId;
                Vec3 pos;
                float yaw;
            };
            const EnemyPlacement spawns[2] = {
                {kEnemyShipEclipticScimitar01, {-34.0f, 5.0f, -92.0f}, 2.82f},
                {kEnemyShipCfPrototype01, {40.0f, -4.0f, -108.0f}, -2.75f},
            };
            for (size_t ei = 0; ei < 2; ++ei) {
                AssembledSpaceship enemyTpl;
                std::string enErr;
                if (!AssembleSpaceship(world.esm, spawns[ei].formId, enemyTpl, enErr))
                    return Fail(error, "enemy ship test: " + enErr);
                const Quat rot = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, spawns[ei].yaw);
                AppendShipModulesToCell(world.esm, enemyTpl, false, spawns[ei].pos, rot,
                                        "EnemyShip_" + std::to_string(ei) + "_", shipCell,
                                        &world.shipFilteredHelpers);
                EnemyShipSpawnInfo info;
                info.blueprint = std::move(enemyTpl);
                info.spawnPosition = spawns[ei].pos;
                info.spawnRotation = rot;
                world.enemyShipSpawns.push_back(std::move(info));
            }
        }
        if (!interiorView && loadOptions != nullptr && loadOptions->spaceshipDockStationFormId != 0u) {
            DockingStationInfo stInfo;
            if (!ResolveDockingStation(world.esm, loadOptions->spaceshipDockStationFormId, stInfo))
                return Fail(error, "docking station GBFM not found or has no linked cell");
            const Vec3 dockerTargetPos{0.0f, 5.0f, -70.0f};
            const Vec3 stationOrigin{dockerTargetPos.x - stInfo.dockerLocal.x,
                                     dockerTargetPos.y - stInfo.dockerLocal.y,
                                     dockerTargetPos.z - stInfo.dockerLocal.z};
            if (const EsmCell *extCell = world.esm.FindCellByFormId(stInfo.exteriorCellFormId)) {
                AppendCellRefsAtOffset(world.esm, *extCell, stationOrigin, Quat{}, "DockStation_0_", shipCell,
                                       &world.shipFilteredHelpers);
            }
            DockStationSpawnInfo spawn;
            spawn.info = stInfo;
            spawn.spawnPosition = stationOrigin;
            spawn.spawnRotation = Quat{};
            world.dockStationSpawns.push_back(std::move(spawn));
        }
        if (const auto existing = world.esm.cellIndex.find(0xFEEB0001u);
            existing != world.esm.cellIndex.end() && existing->second < world.esm.cells.size()) {
            world.esm.cells[existing->second] = std::move(shipCell);
        } else {
            world.esm.cells.push_back(std::move(shipCell));
            world.esm.cellIndex[0xFEEB0001u] = world.esm.cells.size() - 1;
        }
        shipCellOverride = world.esm.FindCellByFormId(0xFEEB0001u)->editorId;
        world.gravity = 0.0f;
        world.physics.SetGravity(0.0f);
    }

    const bool hasGridOverride = cellGridX != std::numeric_limits<int32_t>::min() &&
                                 cellGridY != std::numeric_limits<int32_t>::min();
    const std::string wantedCell = !shipCellOverride.empty()
                                       ? shipCellOverride
                                       : (!cellOverride.empty() ? cellOverride : world.manifest.startCell);
    const EsmCell *sourceCell = nullptr;
    if (hasGridOverride) {
        sourceCell = world.esm.FindExteriorCell(cellGridX, cellGridY);
    } else if (shipCellOverride.empty() && loadOptions != nullptr && loadOptions->cellFormIdOverride != 0u) {
        sourceCell = world.esm.FindCellByFormId(loadOptions->cellFormIdOverride);
        if (sourceCell == nullptr)
            return Fail(error, "cell formId 0x" + std::to_string(loadOptions->cellFormIdOverride) + " not found");
    } else {
        if (!wantedCell.empty()) {
            sourceCell = world.esm.FindCell(wantedCell);
            // A direct plugin's default start cell is a fallback hint, but an explicit
            // --cell miss must fail instead of silently rendering a different cell.
            if (sourceCell == nullptr && (!directPlugin || !cellOverride.empty()))
                return Fail(error, "cell '" + wantedCell + "' not found in '" + world.manifest.pluginPath + "'");
        }
        if (sourceCell == nullptr && !world.esm.cells.empty()) {
            for (const EsmCell &candidate : world.esm.cells) {
                if (!candidate.isWorldspacePersistent && !candidate.refs.empty()) {
                    sourceCell = &candidate;
                    break;
                }
            }
            if (sourceCell == nullptr) {
                for (const EsmCell &candidate : world.esm.cells) {
                    if (!candidate.isWorldspacePersistent) {
                        sourceCell = &candidate;
                        break;
                    }
                }
            }
            if (sourceCell == nullptr)
                sourceCell = &world.esm.cells.front();
        }
    }
    if (!hasGridOverride && sourceCell == nullptr)
        return Fail(error, "plugin contains no cells");

    const bool activeExterior = hasGridOverride ? true : (sourceCell != nullptr ? !sourceCell->IsInterior() : true);
    const int32_t activeGridX = hasGridOverride ? cellGridX : (sourceCell != nullptr ? sourceCell->gridX : 0);
    const int32_t activeGridY = hasGridOverride ? cellGridY : (sourceCell != nullptr ? sourceCell->gridY : 0);
    world.exteriorWorldspaceFormId = activeExterior && sourceCell != nullptr ? sourceCell->worldspaceFormId : 0;

    const auto tCellsStart = std::chrono::steady_clock::now();
    double lodMs = 0.0;
    std::unordered_map<std::string, size_t> modelCache;
    if (!activeExterior) {
        StreamedCell info;
        if (!LoadCellIntoWorld(world, sourceCell, 0, 0, false, modelCache, info, error))
            return false;
        world.streamedCells.push_back(info);
        world.cell.editorId = info.editorId;
        world.cell.name = info.name;
        world.cell.gridX = 0;
        world.cell.gridY = 0;
        world.cell.exterior = false;
        ApplyActiveCounts(world, world.streamedCells.front());
    } else {
        for (int32_t dy = -1; dy <= 1; ++dy) {
            for (int32_t dx = -1; dx <= 1; ++dx) {
                const int32_t gx = activeGridX + dx;
                const int32_t gy = activeGridY + dy;
                const EsmCell *c = world.esm.FindExteriorCell(world.exteriorWorldspaceFormId, gx, gy);
                const bool hasLand = world.esm.FindLandRef(world.exteriorWorldspaceFormId, gx, gy) != nullptr;
                const bool hasBtd = world.starfieldBtd.IsLoaded() &&
                                    gx >= world.starfieldBtd.Header().minCellX &&
                                    gx <= world.starfieldBtd.Header().maxCellX &&
                                    gy >= world.starfieldBtd.Header().minCellY &&
                                    gy <= world.starfieldBtd.Header().maxCellY;
                if (c == nullptr && !hasLand && !hasBtd)
                    continue;
                StreamedCell info;
                if (!LoadCellIntoWorld(world, c, gx, gy, true, modelCache, info, error))
                    return false;
                world.streamedCells.push_back(info);
            }
        }
        if (world.FindStreamedCell(activeGridX, activeGridY) == nullptr) {
            StreamedCell info;
            info.gridX = activeGridX;
            info.gridY = activeGridY;
            info.exterior = true;
            info.hasWater = true;
            info.editorId = "Cell_" + std::to_string(activeGridX) + "_" + std::to_string(activeGridY);
            info.name = info.editorId;
            world.streamedCells.push_back(info);
        }
        std::sort(world.streamedCells.begin(), world.streamedCells.end(),
                  [](const StreamedCell &a, const StreamedCell &b) {
                      if (a.gridX != b.gridX)
                          return a.gridX < b.gridX;
                      return a.gridY < b.gridY;
                  });
        const StreamedCell *active = world.FindStreamedCell(activeGridX, activeGridY);
        if (active != nullptr) {
            world.cell.editorId = active->editorId;
            world.cell.name = active->name;
            ApplyActiveCounts(world, *active);
        }
        world.cell.gridX = activeGridX;
        world.cell.gridY = activeGridY;
        world.cell.exterior = true;
        const auto tLodStart = std::chrono::steady_clock::now();
        UpdateLodTerrainRing(world, activeGridX, activeGridY);
        lodMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tLodStart).count();
    }
    const double cellsMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tCellsStart).count() - lodMs;
    const auto tSpawnStart = std::chrono::steady_clock::now();
    world.physics.OptimizeBroadPhase();
    // Snap exterior NPCs/creatures to nearby walkable ground/deck surfaces after broadphase bake
    // so placed refs on sloped terrain or cobblestone roads do not sink knee-deep.
    if (world.cell.exterior) {
        for (GameInstance &inst : world.cell.instances) {
            if (inst.baseType != "NPC_" && inst.baseType != "CREA")
                continue;
            const RayHit hit = world.physics.CastRay({inst.position.x, inst.position.y + 1.0f, inst.position.z},
                                                     {0.0f, -2.5f, 0.0f}, inst.body);
            if (hit.hit && hit.normal.y >= 0.5f && std::fabs(hit.point.y - inst.position.y) <= 1.25f) {
                inst.position.y = hit.point.y;
                if (inst.body.IsValid()) {
                    const float halfY = (inst.baseType == "CREA" ? 0.55f : 0.85f) * inst.scale;
                    world.physics.SetBodyPosition(
                        inst.body, {inst.position.x, inst.position.y + halfY, inst.position.z});
                }
            }
        }
    }
    RecomputeCounters(world);

    // Spawn the player on terrain at the cell center when available, otherwise above nearby collision.
    // TES3 exteriors with a PGRD pathgrid: if the raw cell center is a high hillside peak far above
    // the walkable town/road level, spawn on the best connected pathgrid node instead.
    Vec3 spawnPosition{};
    if (world.cell.exterior) {
        const StreamedCell *active = world.ActiveStreamedCell();
        Vec3 pathgridSpawn{};
        const bool havePathgridSpawn = FindPathgridSpawnPosition(world, pathgridSpawn);
        if (active != nullptr && active->hasTerrain && world.esm.format != EsmPlugin::Starfield) {
            const float cellUnits = CellUnitsForEsm(world.esm);
            const float unitScale = GameUnitToMetersForEsm(world.esm);
            const float centerOffset = cellUnits * 0.5f;
            const float cx = (static_cast<float>(world.cell.gridX) * cellUnits + centerOffset) * unitScale;
            const float cy = (static_cast<float>(world.cell.gridY) * cellUnits + centerOffset) * unitScale;
            const Vec3 centerSpawn{cx, active->centerTerrainHeight + 0.05f, -cy};
            if (havePathgridSpawn &&
                ((world.esm.format != EsmPlugin::Tes3 && world.esm.format != EsmPlugin::Starfield) ||
                 std::fabs(centerSpawn.y - pathgridSpawn.y) > 4.0f))
                spawnPosition = pathgridSpawn;
            else
                spawnPosition = centerSpawn;
        } else if (havePathgridSpawn) {
            spawnPosition = pathgridSpawn;
        } else {
            FindSpawnPosition(world, spawnPosition);
        }
    } else {
        FindSpawnPosition(world, spawnPosition);
    }
    world.hasDefaultYaw = false;
    world.defaultYaw = 0.0f;
    if (world.cell.exterior && (loadOptions == nullptr || !loadOptions->hasSpawn)) {
        const float cellUnits = CellUnitsForEsm(world.esm);
        const float unitScale = GameUnitToMetersForEsm(world.esm);
        const float minX = static_cast<float>(world.cell.gridX) * cellUnits;
        const float maxX = minX + cellUnits;
        const float minY = static_cast<float>(world.cell.gridY) * cellUnits;
        const float maxY = minY + cellUnits;
        std::unordered_set<uint32_t> targetDoorIds;
        if (world.esm.format != EsmPlugin::Tes3) {
            if (const EsmCell *activeCell = world.esm.FindExteriorCell(
                    world.exteriorWorldspaceFormId, world.cell.gridX, world.cell.gridY)) {
                for (const EsmRef &r : activeCell->refs) {
                    if (r.formId != 0)
                        targetDoorIds.insert(r.formId);
                }
            }
            if (const EsmCell *pers = world.esm.FindWorldspacePersistentCell(world.exteriorWorldspaceFormId)) {
                for (const EsmRef &r : pers->refs) {
                    if (r.formId != 0 && r.position.x >= minX && r.position.x < maxX &&
                        r.position.y >= minY && r.position.y < maxY)
                        targetDoorIds.insert(r.formId);
                }
            }
        }
        float bestDistSq = std::numeric_limits<float>::max();
        for (const EsmCell &c : world.esm.cells) {
            for (const EsmRef &r : c.refs) {
                if (!r.hasXtel)
                    continue;
                bool matches = false;
                if (world.esm.format == EsmPlugin::Tes3) {
                    matches = (!world.cell.editorId.empty() && r.xtelCellEditorId == world.cell.editorId);
                } else {
                    matches = (r.xtelDoorRef != 0 && targetDoorIds.count(r.xtelDoorRef) > 0);
                }
                if (!matches)
                    continue;
                const Vec3 arr = GameToEnginePoint(r.xtelPosition, unitScale);
                const float dx = arr.x - spawnPosition.x;
                const float dy = arr.y - spawnPosition.y;
                const float dz = arr.z - spawnPosition.z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < bestDistSq && std::isfinite(r.xtelRotation.z)) {
                    bestDistSq = d2;
                    world.hasDefaultYaw = true;
                    world.defaultYaw = r.xtelRotation.z;
                }
            }
        }
    }
    if (loadOptions != nullptr && loadOptions->hasSpawn) {
        spawnPosition = loadOptions->spawnPosition;
        if (loadOptions->groundSnap) {
            const RayHit floorHit = world.physics.CastRay({spawnPosition.x, spawnPosition.y + 0.25f, spawnPosition.z},
                                                          {0.0f, -1.0f, 0.0f});
            if (floorHit.hit && floorHit.normal.y >= 0.5f)
                spawnPosition = {floorHit.point.x, floorHit.point.y + 0.05f, floorHit.point.z};
        }
    }
    CharacterSettings character;
    character.position = spawnPosition;
    character.radius = 0.25f;
    character.standingHeight = 1.2f;
    character.crouchHeight = 0.7f;
    character.maxStepHeight = 0.35f;
    character.jumpSpeed = 4.8f;
    world.player = world.physics.AddCharacter(character);
    if (!world.player.IsValid())
        return Fail(error, "character spawn failed: " + world.physics.GetLastError());
    world.playerAvatarInstance = -1;
    if (loadOptions != nullptr)
        world.playerAvatarEnabled = loadOptions->playerAvatar;
    if (world.playerAvatarEnabled && world.esm.format == EsmPlugin::Starfield && !world.characterModels.empty()) {
        size_t avatarModelIdx = world.characterModels.size();
        // Prefer an assembled human rig (matching the Player NPC) when available.
        for (size_t i = 0; i < world.characterModels.size(); ++i) {
            if (LowerAscii(world.characterModels[i].skeletonKind).find("human") != std::string::npos) {
                avatarModelIdx = i;
                break;
            }
        }
        if (avatarModelIdx >= world.characterModels.size())
            avatarModelIdx = 0;
        const CharacterModel &cm = world.characterModels[avatarModelIdx];
        GameInstance inst;
        inst.modelIndex = 0;
        inst.refEditorId = "PLAYER_AVATAR";
        inst.baseEditorId = "Player";
        inst.baseType = "NPC_";
        inst.cellExterior = world.cell.exterior;
        inst.cellGridX = world.cell.gridX;
        inst.cellGridY = world.cell.gridY;
        inst.position = spawnPosition;
        inst.rotation = Quat{};
        inst.scale = 1.0f;
        inst.assembledCharacter = true;
        inst.characterIndex = static_cast<int>(world.characterInstances.size());
        CharacterInstance ci;
        ci.modelIndex = avatarModelIdx;
        ci.refEditorId = "PLAYER_AVATAR";
        ci.baseEditorId = "Player";
        ci.cellExterior = world.cell.exterior;
        ci.cellGridX = world.cell.gridX;
        ci.cellGridY = world.cell.gridY;
        ci.scale = 1.0f;
        int hasIdle = 0, hasWalk = 0;
        size_t boneCount = 0;
        if (const auto ait = world.characterAnimSets.find(cm.skeletonKind); ait != world.characterAnimSets.end()) {
            hasIdle = ait->second.hasIdle ? 1 : 0;
            hasWalk = ait->second.hasWalk ? 1 : 0;
            boneCount = ait->second.skeleton.bones.size();
        }
        ci.anim = CreateCharacterAnimator(world, cm);
        ci.consumeRootMotion = true;
        world.playerAvatarInstance = static_cast<int>(world.characterInstances.size());
        world.characterInstances.push_back(std::move(ci));
        std::fprintf(stderr, "openck_engine: player_avatar: spawned=1 skeleton=%s bones=%zu idle=%d walk=%d\n",
                     cm.skeletonKind.c_str(), boneCount, hasIdle, hasWalk);
    }
    if (world.spaceshipActive) {
        const bool interiorView = loadOptions != nullptr && loadOptions->spaceshipView != 0;
        if (!InitializeShipRuntime(world, interiorView))
            return Fail(error, "spaceship runtime init failed: " + world.physics.GetLastError());
    }
    RebuildWorldParticleEmitters(world);
    ++world.revision;
    const auto tWorldEnd = std::chrono::steady_clock::now();
    const double spawnMs = std::chrono::duration<double, std::milli>(tWorldEnd - tSpawnStart).count();
    const double totalMs = std::chrono::duration<double, std::milli>(tWorldEnd - tWorldStart).count();
    if (totalMs >= 500.0) {
        std::fprintf(stderr,
                     "openck_engine: load_timing: ba2=%.0fms cdb=%.0fms esm=%.0fms cells=%.0fms lod=%.0fms spawn=%.0fms total=%.0fms\n",
                     ba2Ms, cdbMs, esmMs, cellsMs, lodMs, spawnMs, totalMs);
    }
    return true;
}


namespace {

struct PreparedModel {
    std::string relativePath;
    std::string path;
    NifModel nif;
};

struct AsyncCellJob {
    int32_t gx = 0;
    int32_t gy = 0;
    uint64_t generation = 0;
    bool cancelled = false;
    bool ready = false;
    bool committed = false;
    bool failed = false;
    std::string error;
    std::vector<PreparedModel> models;
};

bool PrepareCellModels(const GameWorld &world, int32_t gx, int32_t gy, std::vector<PreparedModel> &out,
                       std::string &error)
{
    out.clear();
    error.clear();
    const EsmCell *esmCell = world.esm.FindExteriorCell(world.exteriorWorldspaceFormId, gx, gy);
    if (esmCell == nullptr)
        return true;
    std::vector<const EsmRef *> refs;
    refs.reserve(esmCell->refs.size());
    for (const EsmRef &r : esmCell->refs)
        refs.push_back(&r);
    const EsmCell *persCell = world.esm.FindWorldspacePersistentCell(world.exteriorWorldspaceFormId);
    if (persCell != nullptr && persCell != esmCell) {
        const float cellUnits = CellUnitsForEsm(world.esm);
        for (const EsmRef &pref : persCell->refs) {
            const int32_t pgx = static_cast<int32_t>(std::floor(pref.position.x / cellUnits));
            const int32_t pgy = static_cast<int32_t>(std::floor(pref.position.y / cellUnits));
            if (pgx == gx && pgy == gy)
                refs.push_back(&pref);
        }
    }
    std::unordered_set<std::string> seen;
    for (const EsmRef *rp : refs) {
        const EsmObject *base = world.esm.FindObject(rp->baseFormId);
        if (base == nullptr || base->modelPath.empty())
            continue;
        const std::string key = LowerAscii(base->modelPath);
        if (!seen.insert(key).second)
            continue;
        // Mirror LoadCachedModel (meshes/ fallback, .spt/.mesh, gm.path) on the worker thread;
        // external texture/material resolution runs on the main thread in CommitReady().
        GameModel model;
        std::string perr;
        if (!BuildModelAsset(base->modelPath, world.manifest.dataDirPath, world, model, perr))
            continue;
        PreparedModel pm;
        pm.relativePath = model.relativePath;
        pm.path = model.path;
        pm.nif = std::move(model.nif);
        out.push_back(std::move(pm));
    }
    return true;
}

void RemoveInstanceBodies(GameWorld &world, GameInstance &inst)
{
    if (inst.body.IsValid())
        world.physics.RemoveBody(inst.body);
    for (BodyId extra : inst.extraBodies) {
        if (extra.IsValid())
            world.physics.RemoveBody(extra);
    }
    inst.body = BodyId{};
    inst.extraBodies.clear();
}

} // namespace

class AsyncCellStreamer {
public:
    explicit AsyncCellStreamer(GameWorld *world) : mWorld(world) {
        mThread = std::thread([this] { WorkerLoop(); });
    }
    ~AsyncCellStreamer() {
        {
            std::lock_guard<std::mutex> lk(mMutex);
            mStop = true;
        }
        mCv.notify_all();
        if (mThread.joinable())
            mThread.join();
    }

    static uint64_t Key(int32_t gx, int32_t gy) {
        return (uint64_t(uint32_t(gx)) << 32) | uint64_t(uint32_t(gy));
    }

    void Request(int32_t gx, int32_t gy) {
        std::lock_guard<std::mutex> lk(mMutex);
        const uint64_t key = Key(gx, gy);
        auto it = mJobs.find(key);
        if (it != mJobs.end()) {
            if (it->second.failed)
                return; // permanent failure for this cell: never requeue
            if (!it->second.cancelled && !it->second.committed)
                return;
        }
        AsyncCellJob job;
        job.gx = gx;
        job.gy = gy;
        job.generation = ++mGeneration;
        mJobs[key] = std::move(job);
        mQueue.push_back(key);
        mCv.notify_one();
    }

    void CancelOutside(int32_t cx, int32_t cy, int radius) {
        std::lock_guard<std::mutex> lk(mMutex);
        for (auto &kv : mJobs) {
            if (kv.second.cancelled || kv.second.committed || kv.second.failed)
                continue;
            if (std::abs(kv.second.gx - cx) > radius || std::abs(kv.second.gy - cy) > radius) {
                kv.second.cancelled = true;
                kv.second.models.clear();
                ++mCancelled;
            }
        }
    }

    bool CommitReady(GameWorld &world, bool &anyCommitted, std::string &error) {
        anyCommitted = false;
        std::vector<std::pair<uint64_t, std::pair<int32_t, int32_t>>> pending;
        {
            std::lock_guard<std::mutex> lk(mMutex);
            for (auto &kv : mJobs) {
                if (!kv.second.ready || kv.second.cancelled || kv.second.committed || kv.second.failed)
                    continue;
                pending.push_back({kv.first, {kv.second.gx, kv.second.gy}});
            }
        }
        if (pending.empty())
            return true;
        std::unordered_map<std::string, size_t> modelCache;
        RebuildModelCache(world, modelCache);
        for (auto &entry : pending) {
            const uint64_t key = entry.first;
            const int32_t gx = entry.second.first;
            const int32_t gy = entry.second.second;
            std::vector<PreparedModel> models;
            {
                std::lock_guard<std::mutex> lk(mMutex);
                auto it = mJobs.find(key);
                if (it == mJobs.end() || it->second.cancelled || it->second.committed)
                    continue;
                models = std::move(it->second.models);
            }
            if (world.FindStreamedCell(gx, gy) != nullptr) {
                std::lock_guard<std::mutex> lk(mMutex);
                mJobs[key].committed = true;
                continue;
            }
            for (auto &pm : models) {
                const std::string lk2 = LowerAscii(pm.relativePath);
                if (modelCache.find(lk2) != modelCache.end())
                    continue;
                const size_t idx = world.models.size();
                GameModel gm;
                gm.relativePath = pm.relativePath;
                gm.path = pm.path;
                gm.nif = std::move(pm.nif);
                ResolveModelExternalRefs(world, world.manifest.dataDirPath, gm.nif);
                world.models.push_back(std::move(gm));
                modelCache[lk2] = idx;
            }
            const EsmCell *cell = world.esm.FindExteriorCell(world.exteriorWorldspaceFormId, gx, gy);
            StreamedCell info;
            std::string cerr;
            if (!LoadCellIntoWorld(world, cell, gx, gy, true, modelCache, info, cerr)) {
                error = cerr;
                std::lock_guard<std::mutex> lk(mMutex);
                mJobs[key].failed = true;
                mJobs[key].error = cerr;
                continue;
            }
            world.streamedCells.push_back(info);
            {
                std::lock_guard<std::mutex> lk(mMutex);
                mJobs[key].committed = true;
                ++mCommitted;
            }
            anyCommitted = true;
        }
        return true;
    }

    void WaitIdle() {
        std::unique_lock<std::mutex> lk(mMutex);
        mIdleCv.wait(lk, [this] {
            for (const auto &kv : mJobs)
                if (!kv.second.committed && !kv.second.cancelled && !kv.second.failed && !kv.second.ready)
                    return false;
            return mQueue.empty() && !mRunning;
        });
    }

    size_t PendingCount() const {
        std::lock_guard<std::mutex> lk(mMutex);
        size_t n = 0;
        for (const auto &kv : mJobs)
            if (!kv.second.cancelled && !kv.second.committed && !kv.second.failed && !kv.second.ready)
                ++n;
        return n;
    }
    size_t ReadyCount() const {
        std::lock_guard<std::mutex> lk(mMutex);
        size_t n = 0;
        for (const auto &kv : mJobs)
            if (kv.second.ready && !kv.second.cancelled && !kv.second.committed && !kv.second.failed)
                ++n;
        return n;
    }
    size_t CancelledCount() const { std::lock_guard<std::mutex> lk(mMutex); return mCancelled; }
    size_t CommittedCount() const { std::lock_guard<std::mutex> lk(mMutex); return mCommitted; }

private:
    void WorkerLoop() {
        for (;;) {
            uint64_t key = 0;
            int32_t gx = 0, gy = 0;
            uint64_t gen = 0;
            {
                std::unique_lock<std::mutex> lk(mMutex);
                mCv.wait(lk, [this] { return mStop || !mQueue.empty(); });
                if (mStop && mQueue.empty())
                    return;
                key = mQueue.front();
                mQueue.pop_front();
                auto it = mJobs.find(key);
                if (it == mJobs.end() || it->second.cancelled || it->second.committed)
                    continue;
                gx = it->second.gx;
                gy = it->second.gy;
                gen = it->second.generation;
                mRunning = true;
            }
            std::vector<PreparedModel> models;
            std::string err;
            const bool ok = mWorld != nullptr && PrepareCellModels(*mWorld, gx, gy, models, err);
            {
                std::lock_guard<std::mutex> lk(mMutex);
                mRunning = false;
                auto it = mJobs.find(key);
                if (it != mJobs.end() && it->second.generation == gen && !it->second.cancelled) {
                    it->second.models = std::move(models);
                    it->second.ready = true;
                    it->second.failed = !ok;
                    it->second.error = err;
                }
            }
            mIdleCv.notify_all();
        }
    }

    GameWorld *mWorld = nullptr;
    mutable std::mutex mMutex;
    std::condition_variable mCv;
    std::condition_variable mIdleCv;
    std::thread mThread;
    bool mStop = false;
    bool mRunning = false;
    uint64_t mGeneration = 0;
    std::deque<uint64_t> mQueue;
    std::unordered_map<uint64_t, AsyncCellJob> mJobs;
    size_t mCancelled = 0;
    size_t mCommitted = 0;
};

bool StreamExteriorWindow(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                          std::string &error)
{
    changed = false;
    error.clear();
    if (!world.cell.exterior)
        return true;
    if (world.cell.gridX == centerGridX && world.cell.gridY == centerGridY)
        return true;

    auto inWindow = [](int32_t gx, int32_t gy, int32_t cx, int32_t cy) {
        return std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1;
    };

    // Unload cells outside the new 3x3 window and remove their Jolt bodies.
    for (auto it = world.streamedCells.begin(); it != world.streamedCells.end();) {
        if (!inWindow(it->gridX, it->gridY, centerGridX, centerGridY)) {
            const int32_t ugx = it->gridX;
            const int32_t ugy = it->gridY;
            for (auto iit = world.cell.instances.begin(); iit != world.cell.instances.end();) {
                if (iit->cellExterior && iit->cellGridX == ugx && iit->cellGridY == ugy) {
                    RemoveInstanceBodies(world, *iit);
                    iit = world.cell.instances.erase(iit);
                } else {
                    ++iit;
                }
            }
            it = world.streamedCells.erase(it);
        } else {
            ++it;
        }
    }
    PruneUnusedModels(world);
    PruneUnloadedCharacters(world);
    std::unordered_map<std::string, size_t> modelCache;
    RebuildModelCache(world, modelCache);

    // Load only the newly entered neighbor cells.
    for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
            const int32_t gx = centerGridX + dx;
            const int32_t gy = centerGridY + dy;
            if (world.FindStreamedCell(gx, gy) != nullptr)
                continue;
            const EsmCell *c = world.esm.FindExteriorCell(world.exteriorWorldspaceFormId, gx, gy);
            const bool hasLand = world.esm.FindLandRef(world.exteriorWorldspaceFormId, gx, gy) != nullptr;
            const bool hasBtd = world.starfieldBtd.IsLoaded() &&
                                gx >= world.starfieldBtd.Header().minCellX &&
                                gx <= world.starfieldBtd.Header().maxCellX &&
                                gy >= world.starfieldBtd.Header().minCellY &&
                                gy <= world.starfieldBtd.Header().maxCellY;
            if (c == nullptr && !hasLand && !hasBtd)
                continue;
            StreamedCell info;
            if (!LoadCellIntoWorld(world, c, gx, gy, true, modelCache, info, error))
                return false;
            world.streamedCells.push_back(info);
        }
    }
    if (world.FindStreamedCell(centerGridX, centerGridY) == nullptr) {
        StreamedCell info;
        info.gridX = centerGridX;
        info.gridY = centerGridY;
        info.exterior = true;
        info.hasWater = true;
        info.editorId = "Cell_" + std::to_string(centerGridX) + "_" + std::to_string(centerGridY);
        info.name = info.editorId;
        world.streamedCells.push_back(info);
    }
    std::sort(world.streamedCells.begin(), world.streamedCells.end(),
              [](const StreamedCell &a, const StreamedCell &b) {
                  if (a.gridX != b.gridX)
                      return a.gridX < b.gridX;
                  return a.gridY < b.gridY;
              });
    const StreamedCell *active = world.FindStreamedCell(centerGridX, centerGridY);
    if (active != nullptr) {
        world.cell.editorId = active->editorId;
        world.cell.name = active->name;
        ApplyActiveCounts(world, *active);
    }
    world.cell.gridX = centerGridX;
    world.cell.gridY = centerGridY;
    world.cell.exterior = true;
    world.physics.OptimizeBroadPhase();
    // Snap exterior NPCs/creatures to nearby walkable ground/deck surfaces after broadphase bake
    // so placed refs on sloped terrain or cobblestone roads do not sink knee-deep.
    if (world.cell.exterior) {
        for (GameInstance &inst : world.cell.instances) {
            if (inst.baseType != "NPC_" && inst.baseType != "CREA")
                continue;
            const RayHit hit = world.physics.CastRay({inst.position.x, inst.position.y + 1.0f, inst.position.z},
                                                     {0.0f, -2.5f, 0.0f}, inst.body);
            if (hit.hit && hit.normal.y >= 0.5f && std::fabs(hit.point.y - inst.position.y) <= 1.25f) {
                inst.position.y = hit.point.y;
                if (inst.body.IsValid()) {
                    const float halfY = (inst.baseType == "CREA" ? 0.55f : 0.85f) * inst.scale;
                    world.physics.SetBodyPosition(
                        inst.body, {inst.position.x, inst.position.y + halfY, inst.position.z});
                }
            }
        }
    }
    RecomputeCounters(world);
    UpdateLodTerrainRing(world, centerGridX, centerGridY);
    ++world.revision;
    changed = true;
    return true;
}

bool StreamExteriorWindowAsync(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                               std::string &error)
{
    changed = false;
    error.clear();
    if (!world.cell.exterior)
        return true;
    if (world.cell.gridX == centerGridX && world.cell.gridY == centerGridY &&
        world.FindStreamedCell(centerGridX, centerGridY) != nullptr &&
        (!world.asyncStreamer ||
         (world.asyncStreamer->PendingCount() == 0 && world.asyncStreamer->ReadyCount() == 0)))
        return true;
    if (!world.asyncStreamer)
        world.asyncStreamer = std::make_unique<AsyncCellStreamer>(&world);
    auto inWindow = [](int32_t gx, int32_t gy, int32_t cx, int32_t cy) {
        return std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1;
    };
    // Unload cells outside the new 3x3 window and remove their Jolt bodies.
    bool unloaded = false;
    for (auto it = world.streamedCells.begin(); it != world.streamedCells.end();) {
        if (!inWindow(it->gridX, it->gridY, centerGridX, centerGridY)) {
            const int32_t ugx = it->gridX;
            const int32_t ugy = it->gridY;
            for (auto iit = world.cell.instances.begin(); iit != world.cell.instances.end();) {
                if (iit->cellExterior && iit->cellGridX == ugx && iit->cellGridY == ugy) {
                    RemoveInstanceBodies(world, *iit);
                    iit = world.cell.instances.erase(iit);
                } else {
                    ++iit;
                }
            }
            it = world.streamedCells.erase(it);
            unloaded = true;
        } else {
            ++it;
        }
    }
    PruneUnusedModels(world);
    PruneUnloadedCharacters(world);
    world.asyncStreamer->CancelOutside(centerGridX, centerGridY, 1);
    for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
            const int32_t gx = centerGridX + dx;
            const int32_t gy = centerGridY + dy;
            if (world.FindStreamedCell(gx, gy) != nullptr)
                continue;
            const EsmCell *c = world.esm.FindExteriorCell(world.exteriorWorldspaceFormId, gx, gy);
            const bool hasLand = world.esm.FindLandRef(world.exteriorWorldspaceFormId, gx, gy) != nullptr;
            const bool hasBtd = world.starfieldBtd.IsLoaded() &&
                                gx >= world.starfieldBtd.Header().minCellX &&
                                gx <= world.starfieldBtd.Header().maxCellX &&
                                gy >= world.starfieldBtd.Header().minCellY &&
                                gy <= world.starfieldBtd.Header().maxCellY;
            if (c == nullptr && !hasLand && !hasBtd)
                continue;
            world.asyncStreamer->Request(gx, gy);
        }
    }
    bool anyCommitted = false;
    world.asyncStreamer->CommitReady(world, anyCommitted, error);
    const StreamedCell *active = world.FindStreamedCell(centerGridX, centerGridY);
    if (active != nullptr) {
        world.cell.editorId = active->editorId;
        world.cell.name = active->name;
        ApplyActiveCounts(world, *active);
        world.cell.gridX = centerGridX;
        world.cell.gridY = centerGridY;
        world.cell.exterior = true;
    }
    std::sort(world.streamedCells.begin(), world.streamedCells.end(),
              [](const StreamedCell &a, const StreamedCell &b) {
                  if (a.gridX != b.gridX)
                      return a.gridX < b.gridX;
                  return a.gridY < b.gridY;
              });
    if (anyCommitted || unloaded) {
        if (anyCommitted)
            world.physics.OptimizeBroadPhase();
        RecomputeCounters(world);
        UpdateLodTerrainRing(world, centerGridX, centerGridY);
        ++world.revision;
        changed = true;
    }
    return true;
}

void FlushExteriorWindowAsync(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                              std::string &error)
{
    changed = false;
    error.clear();
    if (!world.cell.exterior)
        return;
    if (!world.asyncStreamer) {
        StreamExteriorWindow(world, centerGridX, centerGridY, changed, error);
        return;
    }
    for (int iter = 0; iter < 256; ++iter) {
        bool ch = false;
        StreamExteriorWindowAsync(world, centerGridX, centerGridY, ch, error);
        changed = changed || ch;
        if (!error.empty())
            return;
        const bool jobsDone = AsyncStreamPendingCount(world) == 0 && AsyncStreamReadyCount(world) == 0;
        if (jobsDone && world.cell.gridX == centerGridX && world.cell.gridY == centerGridY &&
            world.FindStreamedCell(centerGridX, centerGridY) != nullptr)
            return;
        world.asyncStreamer->WaitIdle();
    }
}

size_t AsyncStreamPendingCount(const GameWorld &world)
{
    return world.asyncStreamer ? world.asyncStreamer->PendingCount() : 0;
}
size_t AsyncStreamReadyCount(const GameWorld &world)
{
    return world.asyncStreamer ? world.asyncStreamer->ReadyCount() : 0;
}
size_t AsyncStreamCancelledCount(const GameWorld &world)
{
    return world.asyncStreamer ? world.asyncStreamer->CancelledCount() : 0;
}
size_t AsyncStreamCommittedCount(const GameWorld &world)
{
    return world.asyncStreamer ? world.asyncStreamer->CommittedCount() : 0;
}

bool SetWorldLodRadius(GameWorld &world, int lodRadius, bool &changed, std::string &error)
{
    error.clear();
    const int clamped = std::clamp(lodRadius, 0, 8);
    if (world.lodRadius == clamped) {
        changed = false;
        return true;
    }
    world.lodRadius = clamped;
    if (world.cell.exterior) {
        UpdateLodTerrainRing(world, world.cell.gridX, world.cell.gridY);
    } else {
        world.lodTerrainTiles.clear();
        world.lodTerrainTileCount = 0;
    }
    changed = true;
    return true;
}

void SyncDynamicInstances(GameWorld &world)
{
    for (GameInstance &inst : world.cell.instances) {
        if (inst.collected || !inst.dynamic || !inst.body.IsValid())
            continue;
        const Vec3 bodyPos = world.physics.GetPosition(inst.body);
        const Quat bodyRot = world.physics.GetRotation(inst.body);
        inst.position = Add(bodyPos, Rotate(bodyRot, inst.bodyToModelPos));
        inst.rotation = Multiply(bodyRot, inst.bodyToModelRot);
    }
}

long long SpawnDroppedPickup(GameWorld &world, const EsmObject &base, Vec3 position, Quat rotation)
{
    if (base.modelPath.empty() || !std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z))
        return -1;
    std::unordered_map<std::string, size_t> cache;
    for (size_t i = 0; i < world.models.size(); ++i)
        cache.emplace(LowerAscii(world.models[i].relativePath), i);
    const size_t modelsBefore = world.models.size();
    size_t modelIndex = 0;
    std::string error;
    if (!LoadCachedModel(base.modelPath, world.manifest.dataDirPath, world, cache, modelIndex, error))
        return -1;
    const bool modelAdded = world.models.size() > modelsBefore;
    cache[LowerAscii(base.modelPath)] = modelIndex;
    const GameModel &model = world.models[modelIndex];
    if (model.nif.vertices.empty()) {
        if (modelAdded)
            world.models.pop_back();
        return -1;
    }
    float mn[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                   std::numeric_limits<float>::max()};
    float mx[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                   -std::numeric_limits<float>::max()};
    for (const NifVertex &v : model.nif.vertices) {
        mn[0] = std::min(mn[0], v.px);
        mx[0] = std::max(mx[0], v.px);
        mn[1] = std::min(mn[1], v.py);
        mx[1] = std::max(mx[1], v.py);
        mn[2] = std::min(mn[2], v.pz);
        mx[2] = std::max(mx[2], v.pz);
    }
    const Vec3 localCenter{0.5f * (mn[0] + mx[0]), 0.5f * (mn[1] + mx[1]), 0.5f * (mn[2] + mx[2])};
    const float minHalfExtent = 0.06f;
    const Vec3 halfExtents{std::max(0.5f * (mx[0] - mn[0]), minHalfExtent),
                           std::max(0.5f * (mx[1] - mn[1]), minHalfExtent),
                           std::max(0.5f * (mx[2] - mn[2]), minHalfExtent)};
    GameInstance inst;
    inst.modelIndex = modelIndex;
    inst.refEditorId = "__dropped_" + std::to_string(world.droppedSerial++);
    inst.baseEditorId = base.editorId;
    inst.baseType = base.type;
    inst.cellExterior = world.cell.exterior;
    inst.cellGridX = world.cell.gridX;
    inst.cellGridY = world.cell.gridY;
    inst.position = position;
    inst.rotation = rotation;
    inst.dynamic = true;
    BodySettings settings;
    settings.dynamic = true;
    settings.position = Add(inst.position, Rotate(inst.rotation, localCenter));
    settings.rotation = inst.rotation;
    settings.friction = 0.6f;
    settings.restitution = 0.05f;
    settings.linearDamping = 0.05f;
    settings.angularDamping = 0.2f;
    const BodyId id = world.physics.AddBox(halfExtents, settings);
    if (!id.IsValid()) {
        if (modelAdded)
            world.models.pop_back();
        return -1;
    }
    inst.body = id;
    const Vec3 bodyPos = world.physics.GetPosition(id);
    const Quat bodyRot = world.physics.GetRotation(id);
    inst.bodyToModelPos = Rotate(Conjugate(bodyRot), Sub(inst.position, bodyPos));
    inst.bodyToModelRot = Multiply(Conjugate(bodyRot), inst.rotation);
    const size_t index = world.cell.instances.size();
    world.cell.instances.push_back(std::move(inst));
    ++world.dynamicBodies;
    return static_cast<long long>(index);
}

bool VerifyCellPlayer(GameWorld &world, std::string &error)
{
    error.clear();
    if (world.cell.instances.empty())
        return Fail(error, "cell has no spawned REFR instances");
    if (!world.player.IsValid())
        return Fail(error, "player character is invalid");
    CharacterInput idle;
    for (int i = 0; i < 30; ++i) {
        world.physics.SetCharacterInput(world.player, idle);
        world.physics.StepFixed();
    }
    SyncDynamicInstances(world);
    const CharacterState settled = world.physics.GetCharacterState(world.player);
    if (!settled.onGround)
        return Fail(error, "character is not grounded after load");
    return true;
}

bool VerifyGameWorld(GameWorld &world, std::string &error)
{
    error.clear();
    if (world.cell.instances.empty())
        return Fail(error, "cell has no spawned REFR instances");
    if (!world.player.IsValid())
        return Fail(error, "player character is invalid");

    CharacterInput idle;
    for (int i = 0; i < 30; ++i) {
        world.physics.SetCharacterInput(world.player, idle);
        world.physics.StepFixed();
    }
    SyncDynamicInstances(world);
    const CharacterState settled = world.physics.GetCharacterState(world.player);
    if (!settled.onGround)
        return Fail(error, "character is not grounded after load");
    if (std::fabs(settled.position.x) > 0.5f || std::fabs(settled.position.z) > 0.5f ||
        std::fabs(settled.position.y) > 0.5f)
        return Fail(error, "character drifted off the spawn origin");

    const RayHit floorHit = world.physics.CastRay({0.0f, 1.0f, 0.0f}, {0.0f, -3.0f, 0.0f});
    if (!floorHit.hit || std::fabs(floorHit.point.y) > 0.1f)
        return Fail(error, "floor ray cast missed the Jolt collision floor");

    // Walk in +Z (game south) until the south wall stops the character.
    CharacterInput walk;
    walk.velocity = {0.0f, 0.0f, 3.2f};
    for (int i = 0; i < 240; ++i) {
        world.physics.SetCharacterInput(world.player, walk);
        world.physics.StepFixed();
    }
    SyncDynamicInstances(world);
    const CharacterState stopped = world.physics.GetCharacterState(world.player);
    if (!stopped.onGround)
        return Fail(error, "character left the floor while walking to the wall");
    if (stopped.position.z < 4.0f || stopped.position.z > 6.05f)
        return Fail(error, "character was not stopped by the south wall at z~5.5m (z=" +
                               std::to_string(stopped.position.z) + ")");
    const RayHit wallHit = world.physics.CastRay({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 12.0f});
    if (!wallHit.hit || wallHit.point.z < 5.0f)
        return Fail(error, "wall ray cast missed the Jolt collision wall");
    return true;
}

void RebuildWorldParticleEmitters(GameWorld &world)
{
    world.particles.Clear();
    if (world.models.empty())
        return;
    for (const GameInstance &inst : world.cell.instances) {
        if (inst.collected || inst.disabled || inst.assembledCharacter || inst.modelIndex >= world.models.size())
            continue;
        const NifModel &nif = world.models[inst.modelIndex].nif;
        if (nif.particleEmitters.empty())
            continue;
        const Quat &q = inst.rotation;
        const float qlen = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        const float inv = qlen > 1e-6f ? 1.0f / qlen : 1.0f;
        const Quat qn{q.x * inv, q.y * inv, q.z * inv, q.w * inv};
        const float instScale = std::isfinite(inst.scale) && inst.scale > 0.0f ? inst.scale : 1.0f;
        for (const NifParticleEmitter &src : nif.particleEmitters) {
            const Vec3 local{src.position.x * instScale, src.position.y * instScale, src.position.z * instScale};
            // Rotate local emitter offset by instance rotation.
            const Vec3 u{qn.x, qn.y, qn.z};
            const Vec3 uv{u.y * local.z - u.z * local.y, u.z * local.x - u.x * local.z,
                          u.x * local.y - u.y * local.x};
            const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
            const Vec3 rotated{local.x + 2.0f * (qn.w * uv.x + uuv.x), local.y + 2.0f * (qn.w * uv.y + uuv.y),
                               local.z + 2.0f * (qn.w * uv.z + uuv.z)};
            NifParticleEmitter worldEmitter = src;
            worldEmitter.position = {inst.position.x + rotated.x, inst.position.y + rotated.y,
                                     inst.position.z + rotated.z};
            worldEmitter.scale = src.scale * std::min(instScale, 4.0f);
            world.particles.AddEmitter(MakeParticleEmitterPreset(worldEmitter));
        }
    }
}

GameWorld::GameWorld() = default;

GameWorld::~GameWorld()
{
    // Stop the async cell worker before any world data it reads is destroyed.
    asyncStreamer.reset();
    // Destroy ragdolls before physics (their bodies/constraints live in physics) and
    // release every remaining cell body explicitly so PhysicsWorld teardown sees zero.
    characterInstances.clear();
    for (GameInstance &inst : cell.instances) {
        if (inst.body.IsValid())
            physics.RemoveBody(inst.body);
        for (BodyId extra : inst.extraBodies) {
            if (extra.IsValid())
                physics.RemoveBody(extra);
        }
        inst.body = BodyId{};
        inst.extraBodies.clear();
    }
    cell.instances.clear();
}

} // namespace openck
