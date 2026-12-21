#include "render/GameWorld.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>

namespace openck {
namespace {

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

Vec3 GameToEnginePoint(Vec3 p)
{
    return {p.x * kNifGameUnitToMeters, p.z * kNifGameUnitToMeters, -p.y * kNifGameUnitToMeters};
}

Quat EngineQuatFromGameEuler(Vec3 r)
{
    const Quat qx = Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, r.x);
    const Quat qy = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, r.y);
    const Quat qz = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, r.z);
    const Quat qg = Multiply(qz, Multiply(qy, qx));
    const Quat qe{qg.x, qg.z, -qg.y, qg.w};
    const float len = std::sqrt(qe.x * qe.x + qe.y * qe.y + qe.z * qe.z + qe.w * qe.w);
    if (len <= 1.0e-8f)
        return Quat{};
    return {qe.x / len, qe.y / len, qe.z / len, qe.w / len};
}

bool IsDynamicPickupType(const std::string &type)
{
    return type == "WEAP" || type == "ARMO" || type == "ALCH" || type == "AMMO";
}

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool FileExists(const std::string &path)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec);
}

bool LoadCachedModel(const std::string &modelRel, const std::string &dataDir, GameWorld &world,
                     const std::unordered_map<std::string, size_t> &cache, size_t &outIndex, std::string &error)
{
    const std::string key = LowerAscii(modelRel);
    auto it = cache.find(key);
    if (it != cache.end()) {
        outIndex = it->second;
        return true;
    }
    std::string rel = modelRel;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    while (!rel.empty() && rel.front() == '/')
        rel.erase(rel.begin());
    const std::string absPath = dataDir + "/" + rel;
    GameModel model;
    model.relativePath = modelRel;
    if (FileExists(absPath)) {
        model.path = absPath;
        if (!NifReader::LoadFile(absPath, model.nif, error))
            return false;
    } else {
        std::vector<uint8_t> bytes;
        bool found = false;
        for (const BsaReader &archive : world.bsaArchives) {
            if (archive.Extract(rel, bytes, nullptr)) {
                found = true;
                model.path = archive.Path() + ":" + rel;
                break;
            }
        }
        if (!found) {
            return Fail(error, "missing NIF for model '" + modelRel + "' at '" + absPath +
                                   "' (not found loose or in BSA archives)");
        }
        if (!NifReader::Parse(bytes.data(), bytes.size(), model.nif, error)) {
            error = model.path + ": " + error;
            return false;
        }
    }
    outIndex = world.models.size();
    world.models.push_back(std::move(model));
    return true;
}

bool LoadBsaArchives(GameWorld &world)
{
    world.bsaArchives.clear();
    std::error_code ec;
    std::vector<std::filesystem::path> paths;
    for (std::filesystem::directory_iterator it(std::filesystem::u8path(world.manifest.dataDirPath), ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().u8string();
        for (char &ch : ext)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (ext == ".bsa")
            paths.push_back(it->path());
    }
    std::sort(paths.begin(), paths.end(), [](const std::filesystem::path &a, const std::filesystem::path &b) {
        const std::string an = LowerAscii(a.filename().u8string());
        const std::string bn = LowerAscii(b.filename().u8string());
        const bool aMain = an == "morrowind.bsa";
        const bool bMain = bn == "morrowind.bsa";
        if (aMain != bMain)
            return aMain;
        return an < bn;
    });
    for (const std::filesystem::path &path : paths) {
        BsaReader reader;
        if (reader.LoadFile(path.u8string(), nullptr))
            world.bsaArchives.push_back(std::move(reader));
    }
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

} // namespace

bool LoadGameWorld(const std::string &gameJsonPath, GameWorld &world, std::string &error,
                   const std::string &cellOverride)
{
    error.clear();
    world.esm = EsmPlugin{};
    world.bsaArchives.clear();
    world.models.clear();
    world.cell = GameCell{};
    world.esmRefCount = 0;
    world.resolvedRefCount = 0;
    world.skippedRefCount = 0;
    world.staticBodies = 0;
    world.dynamicBodies = 0;
    world.nifWithBhk = 0;
    world.player = CharacterId{};

    bool directPlugin = false;
    {
        std::string ext = std::filesystem::u8path(gameJsonPath).extension().u8string();
        for (char &ch : ext)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        directPlugin = (ext == ".esm" || ext == ".esp");
    }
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
    LoadBsaArchives(world);
    if (!EsmReader::LoadFile(world.manifest.pluginPath, world.esm, error))
        return false;

    const std::string wantedCell = !cellOverride.empty() ? cellOverride : world.manifest.startCell;
    const EsmCell *sourceCell = nullptr;
    if (!wantedCell.empty()) {
        sourceCell = world.esm.FindCell(wantedCell);
        if (sourceCell == nullptr && !directPlugin)
            return Fail(error, "cell '" + wantedCell + "' not found in '" + world.manifest.pluginPath + "'");
    }
    if (sourceCell == nullptr && !world.esm.cells.empty()) {
        for (const EsmCell &candidate : world.esm.cells) {
            if (!candidate.refs.empty()) {
                sourceCell = &candidate;
                break;
            }
        }
        if (sourceCell == nullptr)
            sourceCell = &world.esm.cells.front();
    }
    if (sourceCell == nullptr)
        return Fail(error, "plugin contains no cells");
    world.cell.editorId = sourceCell->editorId;
    world.cell.name = sourceCell->fullName;

    std::unordered_map<std::string, size_t> modelCache;
    for (const EsmRef &ref : sourceCell->refs) {
        ++world.esmRefCount;
        const EsmObject *base = world.esm.FindObject(ref.baseFormId);
        if (base == nullptr || base->modelPath.empty()) {
            ++world.skippedRefCount;
            continue;
        }
        size_t modelIndex = 0;
        std::string modelError;
        if (!LoadCachedModel(base->modelPath, world.manifest.dataDirPath, world, modelCache, modelIndex, modelError)) {
            if (directPlugin) {
                ++world.skippedRefCount;
                continue;
            }
            return Fail(error, "REFR '" + ref.editorId + "': " + modelError);
        }
        modelCache[LowerAscii(base->modelPath)] = modelIndex;
        const GameModel &model = world.models[modelIndex];
        if (model.nif.hasCollision)
            ++world.nifWithBhk;

        GameInstance inst;
        inst.modelIndex = modelIndex;
        inst.refEditorId = ref.editorId;
        inst.baseEditorId = base->editorId;
        inst.baseType = base->type;
        inst.position = GameToEnginePoint(ref.position);
        inst.rotation = EngineQuatFromGameEuler(ref.rotation);

        if (model.nif.hasCollision) {
            BhkBodyDesc body = model.nif.collision;
            if (IsDynamicPickupType(base->type))
                body.dynamic = true; // loose pickups are simulated even if their NIF authors a fixed box
            body.position = Add(inst.position, Rotate(inst.rotation, body.position));
            body.rotation = Multiply(inst.rotation, body.rotation);
            body.linearVelocity = Rotate(inst.rotation, body.linearVelocity);
            body.angularVelocity = Rotate(inst.rotation, body.angularVelocity);
            std::string spawnError;
            const BodyId id = SpawnBhkBody(world.physics, body, spawnError);
            if (!id.IsValid())
                return Fail(error, "REFR '" + ref.editorId + "': bhk body spawn failed: " + spawnError);
            inst.dynamic = body.dynamic;
            inst.bhkCollision = true;
            inst.body = id;
        } else if (IsDynamicPickupType(base->type)) {
            float mn[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max()};
            float mx[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                           -std::numeric_limits<float>::max()};
            for (const NifVertex &v : model.nif.vertices) {
                mn[0] = std::min(mn[0], v.px); mx[0] = std::max(mx[0], v.px);
                mn[1] = std::min(mn[1], v.py); mx[1] = std::max(mx[1], v.py);
                mn[2] = std::min(mn[2], v.pz); mx[2] = std::max(mx[2], v.pz);
            }
            const Vec3 localCenter{0.5f * (mn[0] + mx[0]), 0.5f * (mn[1] + mx[1]), 0.5f * (mn[2] + mx[2])};
            // Jolt's default box convex radius is 0.05 m; keep every half extent above it.
            const float minHalfExtent = 0.06f;
            const Vec3 halfExtents{std::max(0.5f * (mx[0] - mn[0]), minHalfExtent),
                                   std::max(0.5f * (mx[1] - mn[1]), minHalfExtent),
                                   std::max(0.5f * (mx[2] - mn[2]), minHalfExtent)};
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
                return Fail(error, "REFR '" + ref.editorId + "': dynamic body failed: " +
                                       world.physics.GetLastError());
            inst.dynamic = true;
            inst.body = id;
        } else {
            BodySettings settings;
            settings.position = inst.position;
            settings.rotation = inst.rotation;
            const std::vector<Vec3> positions = ModelPositions(model.nif);
            const BodyId id = world.physics.AddTriangleMesh(positions, model.nif.indices, settings);
            if (!id.IsValid())
                return Fail(error, "REFR '" + ref.editorId + "': static mesh body failed: " +
                                       world.physics.GetLastError());
            inst.dynamic = false;
            inst.body = id;
        }

        if (inst.dynamic) {
            const Vec3 bodyPos = world.physics.GetPosition(inst.body);
            const Quat bodyRot = world.physics.GetRotation(inst.body);
            inst.bodyToModelPos = Rotate(Conjugate(bodyRot), Sub(inst.position, bodyPos));
            inst.bodyToModelRot = Multiply(Conjugate(bodyRot), inst.rotation);
            ++world.dynamicBodies;
        } else {
            ++world.staticBodies;
        }
        world.cell.instances.push_back(std::move(inst));
        ++world.resolvedRefCount;
    }

    // Spawn a player character at the (0,0,0) floor origin of the cell.
    CharacterSettings character;
    character.position = {0.0f, 0.0f, 0.0f};
    character.radius = 0.25f;
    character.standingHeight = 1.2f;
    character.crouchHeight = 0.7f;
    character.maxStepHeight = 0.35f;
    character.jumpSpeed = 4.8f;
    world.player = world.physics.AddCharacter(character);
    if (!world.player.IsValid())
        return Fail(error, "character spawn failed: " + world.physics.GetLastError());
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

} // namespace openck
