#include "game/SpaceshipSystem.hpp"

#include "render/GameWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openck {

namespace {

uint32_t LeU32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
float LeF32(const uint8_t *p) {
    float v = 0.0f;
    std::memcpy(&v, p, 4);
    return v;
}

std::string LowerAscii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

bool ParseSpaceshipBuo4(const std::vector<uint8_t> &buo4, std::vector<SpaceshipBlueprintEntry> &out) {
    out.clear();
    if (buo4.size() % 36u != 0u)
        return false;
    const size_t count = buo4.size() / 36u;
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = buo4.data() + i * 36u;
        SpaceshipBlueprintEntry e;
        e.formId = LeU32(p);
        e.u1 = LeU32(p + 4);
        e.position[0] = LeF32(p + 8);
        e.position[1] = LeF32(p + 12);
        e.position[2] = LeF32(p + 16);
        e.rotation[0] = LeF32(p + 20);
        e.rotation[1] = LeF32(p + 24);
        e.rotation[2] = LeF32(p + 28);
        e.index = LeU32(p + 32);
        out.push_back(e);
    }
    return true;
}

bool AssembleSpaceship(const EsmPlugin &esm, uint32_t templateFormId, AssembledSpaceship &out,
                       std::string &error) {
    out = AssembledSpaceship{};
    error.clear();
    const EsmObject *tpl = esm.FindObject(templateFormId);
    if (tpl == nullptr || tpl->type != "GBFM" || !tpl->spaceship.present) {
        error = "spaceship template GBFM 0x" + std::to_string(templateFormId) + " not found";
        return false;
    }
    out.templateFormId = templateFormId;
    out.editorId = tpl->editorId;
    out.fullName = tpl->fullName.empty() ? tpl->editorId : tpl->fullName;
    if (tpl->spaceship.hasShwb) {
        for (int i = 0; i < 3; ++i) out.shwb[i] = tpl->spaceship.shwb[i];
    }
    std::vector<SpaceshipBlueprintEntry> entries;
    if (!ParseSpaceshipBuo4(tpl->spaceship.buo4, entries)) {
        error = "spaceship template has malformed BUO4 blueprint";
        return false;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        const SpaceshipBlueprintEntry &e = entries[i];
        const EsmObject *mod = esm.FindObject(e.formId);
        if (mod == nullptr || mod->type != "GBFM")
            continue;
        SpaceshipModuleInfo info;
        info.formId = e.formId;
        info.editorId = mod->editorId;
        info.modelPath = mod->modelPath;
        info.placement = e;
        info.enginePosition = GameToEnginePoint(e.position[0], e.position[1], e.position[2]);
        // Resolve BGSFormLinkData_Component FLKW/FLFM pairs to linked PKIN storage cells.
        const size_t pairs = std::min(mod->spaceship.flkw.size(), mod->spaceship.flfm.size());
        for (size_t k = 0; k < pairs; ++k) {
            const uint32_t kw = mod->spaceship.flkw[k];
            const uint32_t form = mod->spaceship.flfm[k];
            const EsmObject *pkin = esm.FindObject(form);
            if (pkin == nullptr || pkin->type != "PKIN" || !pkin->packIn.present)
                continue;
            if (kw == 0x0000662fu) {
                info.exteriorPackIn = form;
                info.exteriorCell = pkin->packIn.cellFormId;
            } else if (kw == 0x000055e9u) {
                info.interiorPackIn = form;
                info.interiorCell = pkin->packIn.cellFormId;
            }
        }
        // Aggregate PRPS (AVIF lookup by editorId).
        for (const EsmShipPrps &p : mod->spaceship.prps) {
            const EsmObject *avif = esm.FindObject(p.avif);
            const std::string name = avif != nullptr ? avif->editorId : std::string();
            const float v = p.value;
            if (name == "Health") info.health += v;
            else if (name == "SpaceshipPartMass") info.mass += v;
            else if (name == "SpaceshipEnginePartForce") info.engineThrust += v;
            else if (name == "SpaceshipThrusterPartForce") info.engineThrust += v;
            else if (name == "SpaceshipEnginePartMaxForwardSpeed") info.maxForwardSpeed = std::max(info.maxForwardSpeed, v);
            else if (name == "SpaceshipBoostSpeed") info.boostSpeed = std::max(info.boostSpeed, v);
            else if (name == "ShieldMaxHealth" || name == "ShieldHealth") info.shield += v;
            else if (name == "SpaceshipMaxAvailablePower") info.reactorPower += v;
            else if (name == "SpaceshipGravJumpThrust") info.gravJumpThrust += v;
            else if (name == "SpaceshipGravJumpFuel") info.fuel += v;
            else if (name == "CarryWeight") info.cargo += v;
            else if (name == "SpaceshipCrew" || name == "SpaceshipCrewSlots") info.crew += v;
            else if (name == "SpaceshipWeaponPower") info.weaponPower += v;
        }
        out.modules.push_back(info);
    }
    if (out.modules.empty()) {
        error = "spaceship template resolved no BUO4 modules";
        return false;
    }
    out.stats.moduleCount = static_cast<int>(out.modules.size());
    for (const SpaceshipModuleInfo &m : out.modules) {
        out.stats.mass += m.mass;
        out.stats.hullHealth += m.health;
        out.stats.shieldCapacity += m.shield;
        out.stats.engineThrust += m.engineThrust;
        out.stats.reactorPower += m.reactorPower;
        out.stats.gravJumpThrust += m.gravJumpThrust;
        out.stats.fuel += m.fuel;
        out.stats.crewSlots += m.crew;
        out.stats.cargoCapacity += m.cargo;
        out.stats.maxForwardSpeed = std::max(out.stats.maxForwardSpeed, m.maxForwardSpeed);
        out.stats.boostSpeed = std::max(out.stats.boostSpeed, m.boostSpeed);
    }
    // SHWB weapon groups index directly into the BUO4 entry list.
    for (int w = 0; w < 3; ++w) {
        const uint32_t slot = out.shwb[w];
        SpaceshipWeaponGroup &wg = out.weapons[w];
        wg.slot = slot;
        wg.weaponType = w;
        if (slot < out.modules.size()) {
            wg.moduleFormId = out.modules[slot].formId;
            wg.moduleEditorId = out.modules[slot].editorId;
            wg.mountPosition = out.modules[slot].enginePosition;
        }
    }
    return true;
}

bool IsSpaceshipHelperRef(const EsmPlugin &esm, const EsmRef &ref) {
    if (ref.initiallyDisabled)
        return true;
    const EsmObject *base = esm.FindObject(ref.baseFormId);
    if (base == nullptr) {
        for (const EsmObject &o : esm.objects) {
            if (o.formId == ref.baseFormId) {
                base = &o;
                break;
            }
        }
    }
    if (base == nullptr)
        return false;
    std::string mp = LowerAscii(base->modelPath);
    std::string ed = LowerAscii(base->editorId);
    // Verified in Frontier exterior PKIN cells: ShipExt_PushOutCollider (wireframe
    // collision volume), CameraLeveler (arrow gizmo), ModuleEffects\* (engine/nav
    // thruster plume meshes) are non-gameplay helper geometry.
    const bool helperModel = mp.find("marker") != std::string::npos ||
                             mp.find("editor") != std::string::npos ||
                             mp.find("helper") != std::string::npos ||
                             mp.find("gizmo") != std::string::npos ||
                             mp.find("debug") != std::string::npos ||
                             mp.find("collider") != std::string::npos ||
                             mp.find("cameraleveler") != std::string::npos ||
                             mp.find("moduleeffects") != std::string::npos ||
                             mp.find("landengnova") != std::string::npos;
    const bool helperName = ed.find("marker") != std::string::npos ||
                            ed.find("editor") != std::string::npos ||
                            ed.find("snap") != std::string::npos ||
                            ed.find("trigger") != std::string::npos ||
                            ed.find("collider") != std::string::npos ||
                            ed.find("_fx_") != std::string::npos ||
                            ed.find("landeng") != std::string::npos;
    return helperModel || helperName;
}

namespace {
Vec3 RotateQ(Quat q, Vec3 v) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1e-8f) return v;
    const float inv = 1.0f / len;
    const Vec3 u{q.x * inv, q.y * inv, q.z * inv};
    const float w = q.w * inv;
    const Vec3 uv{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
    return {v.x + 2.0f * (w * uv.x + uuv.x), v.y + 2.0f * (w * uv.y + uuv.y),
            v.z + 2.0f * (w * uv.z + uuv.z)};
}
Quat QuatMulQ(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat AxisAngle(Vec3 axis, float radians) {
    const float len = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    if (len <= 1e-8f) return {};
    const float h = radians * 0.5f;
    const float s = std::sin(h) / len;
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}
float VLen(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
} // namespace

void StepShipFlight(ShipFlightState &state, const ShipFlightInput &input, const SpaceshipStats &stats, float dt) {
    if (dt <= 0.0f) return;
    const float mass = std::max(1.0f, stats.mass);
    const float baseAccel = stats.engineThrust > 0.0f ? stats.engineThrust / mass : 10.0f;
    const float boostMul = input.boost && state.boostFuel > 0.0f ? (1.0f + 0.5f * std::max(0.0f, stats.boostSpeed)) : 1.0f;
    const float accel = baseAccel * boostMul;
    const Vec3 fwd = RotateQ(state.rotation, Vec3{0.0f, 0.0f, -1.0f});
    const Vec3 right = RotateQ(state.rotation, Vec3{1.0f, 0.0f, 0.0f});
    const Vec3 up = RotateQ(state.rotation, Vec3{0.0f, 1.0f, 0.0f});
    const Vec3 thrust{fwd.x * input.forward + right.x * input.strafe + up.x * input.vertical,
                      fwd.y * input.forward + right.y * input.strafe + up.y * input.vertical,
                      fwd.z * input.forward + right.z * input.strafe + up.z * input.vertical};
    state.velocity.x += thrust.x * accel * dt;
    state.velocity.y += thrust.y * accel * dt;
    state.velocity.z += thrust.z * accel * dt;
    if (input.dampeners) {
        const float decay = std::exp(-1.8f * dt);
        state.velocity.x *= decay;
        state.velocity.y *= decay;
        state.velocity.z *= decay;
    }
    // Clamp linear speed to maxSpeed (boost scales the cap).
    const float maxSpeed = (stats.maxForwardSpeed > 0.0f ? stats.maxForwardSpeed : 100.0f) * boostMul;
    const float speed = VLen(state.velocity);
    if (speed > maxSpeed && speed > 1e-5f) {
        const float k = maxSpeed / speed;
        state.velocity.x *= k;
        state.velocity.y *= k;
        state.velocity.z *= k;
    }
    // Angular acceleration proportional to thrust/mass (agile cap).
    const float angAccel = std::max(1.0f, baseAccel * 0.35f);
    state.angularVelocity.x += input.pitch * angAccel * dt;
    state.angularVelocity.y += input.yaw * angAccel * dt;
    state.angularVelocity.z += input.roll * angAccel * dt;
    state.angularVelocity.x = std::clamp(state.angularVelocity.x, -1.4f, 1.4f);
    state.angularVelocity.y = std::clamp(state.angularVelocity.y, -1.4f, 1.4f);
    state.angularVelocity.z = std::clamp(state.angularVelocity.z, -2.4f, 2.4f);
    const Quat dq = QuatMulQ(AxisAngle({0.0f, 1.0f, 0.0f}, state.angularVelocity.y * dt),
                             QuatMulQ(AxisAngle({1.0f, 0.0f, 0.0f}, state.angularVelocity.x * dt),
                                      AxisAngle({0.0f, 0.0f, 1.0f}, state.angularVelocity.z * dt)));
    state.rotation = QuatMulQ(state.rotation, dq);
    state.position.x += state.velocity.x * dt;
    state.position.y += state.velocity.y * dt;
    state.position.z += state.velocity.z * dt;
    // Boost fuel drain / regen.
    if (input.boost && state.boostFuel > 0.0f)
        state.boostFuel = std::max(0.0f, state.boostFuel - 0.35f * dt);
    else
        state.boostFuel = std::min(1.0f, state.boostFuel + 0.15f * dt);
    // Floating-origin recentering: if the ship travels beyond 5000 m, rebase to origin and
    // record the shift in the caller-visible position (position is local to the rebased frame).
    if (VLen(state.position) > 5000.0f) {
        state.position = Vec3{};
    }
}

void TickShipWeapons(ShipWeaponState &state, float dt) {
    for (int i = 0; i < 3; ++i)
        state.cooldown[i] = std::max(0.0f, state.cooldown[i] - std::max(0.0f, dt));
}

bool FireShipWeapon(ShipWeaponState &state, int group, const AssembledSpaceship &ship, Vec3 &muzzle,
                    Vec3 &direction) {
    if (group < 0 || group > 2)
        return false;
    if (state.cooldown[group] > 0.0f)
        return false;
    if (state.ammo[group] <= 0)
        return false;
    const SpaceshipWeaponGroup &wg = ship.weapons[group];
    muzzle = wg.mountPosition;
    direction = Vec3{0.0f, 0.0f, -1.0f}; // ship-local forward; caller rotates by ship pose
    static const float kCooldown[3] = {0.08f, 0.25f, 1.2f};
    state.cooldown[group] = kCooldown[group];
    if (state.ammo[group] < 100000)
        --state.ammo[group];
    return true;
}

int TestShipProjectileHit(Vec3 origin, Vec3 direction, float range, const std::vector<Vec3> &targets,
                          const std::vector<float> &radii, float &tHit) {
    tHit = 0.0f;
    const float dl = VLen(direction);
    if (dl <= 1e-6f)
        return -1;
    const Vec3 d{direction.x / dl, direction.y / dl, direction.z / dl};
    int best = -1;
    float bestT = range;
    for (size_t i = 0; i < targets.size() && i < radii.size(); ++i) {
        const Vec3 oc{targets[i].x - origin.x, targets[i].y - origin.y, targets[i].z - origin.z};
        const float proj = oc.x * d.x + oc.y * d.y + oc.z * d.z;
        if (proj < 0.0f)
            continue;
        const float distSq = oc.x * oc.x + oc.y * oc.y + oc.z * oc.z - proj * proj;
        const float r = radii[i];
        if (distSq <= r * r && proj <= bestT) {
            best = static_cast<int>(i);
            bestT = proj;
        }
    }
    if (best >= 0)
        tHit = bestT;
    return best;
}

void TransformShipMount(Vec3 mountLocal, Vec3 dirLocal, Vec3 shipPosition, Quat shipRotation, Vec3 &outMuzzle,
                        Vec3 &outDirection) {
    const Vec3 r = RotateQ(shipRotation, mountLocal);
    outMuzzle = {shipPosition.x + r.x, shipPosition.y + r.y, shipPosition.z + r.z};
    outDirection = RotateQ(shipRotation, dirLocal);
}

float ShipWeaponDamage(int group) {
    static const float kDamage[3] = {20.0f, 30.0f, 80.0f};
    return kDamage[std::clamp(group, 0, 2)];
}
float ShipWeaponRange(int group) {
    static const float kRange[3] = {140.0f, 110.0f, 130.0f};
    return kRange[std::clamp(group, 0, 2)];
}
float ShipWeaponSpeed(int group) {
    static const float kSpeed[3] = {150.0f, 120.0f, 60.0f};
    return kSpeed[std::clamp(group, 0, 2)];
}

bool ApplyShipTargetDamage(std::vector<ShipTarget> &targets, int hitIndex, float damage, float &damageDealt) {
    if (hitIndex < 0 || hitIndex >= static_cast<int>(targets.size()))
        return false;
    ShipTarget &t = targets[static_cast<size_t>(hitIndex)];
    if (!t.alive)
        return false;
    const float applied = std::min(std::max(0.0f, damage), std::max(0.0f, t.health));
    t.health = std::max(0.0f, t.health - damage);
    damageDealt += applied;
    if (t.health <= 0.0f) {
        t.alive = false;
        return true;
    }
    return false;
}

void MaintainShipCharacterAnchor(PhysicsWorld &physics, CharacterId character, BodyId parent, bool seated,
                                 Vec3 seatLocal) {
    if (!character.IsValid() || !parent.IsValid())
        return;
    if (seated) {
        physics.AttachCharacterToParent(character, parent, seatLocal, Quat{});
        return;
    }
    const CharacterState st = physics.GetCharacterState(character);
    Vec3 localPos;
    Quat localRot;
    if (physics.WorldToLocal(parent, st.position, Quat{}, localPos, localRot))
        physics.AttachCharacterToParent(character, parent, localPos, Quat{});
}

namespace {

Quat EngineQuatFromEuler(Vec3 r) {
    const Quat qx = Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -r.x);
    const Quat qy = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, -r.y);
    const Quat qz = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, -r.z);
    const Quat qg = QuatMulQ(qx, QuatMulQ(qy, qz));
    const Quat qe{qg.x, qg.z, -qg.y, qg.w};
    const float len = std::sqrt(qe.x * qe.x + qe.y * qe.y + qe.z * qe.z + qe.w * qe.w);
    if (len <= 1e-8f)
        return Quat{};
    return {qe.x / len, qe.y / len, qe.z / len, qe.w / len};
}

Vec3 VecAdd(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 VecSub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 VecScale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }

// Unit-radius faceted asteroid (icosahedron subdivided once, flat shaded).
NifModel BuildAsteroidModel() {
    const float t = 0.5f * (1.0f + std::sqrt(5.0f));
    std::vector<Vec3> v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                           {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    for (Vec3 &p : v) {
        const float len = VLen(p);
        p = VecScale(p, 1.0f / len);
    }
    static const int kFaces[20][3] = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                                     {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                     {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                                     {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}};
    auto bump = [](Vec3 p) {
        const float len = VLen(p);
        const Vec3 n = VecScale(p, 1.0f / std::max(len, 1e-5f));
        const float r = 1.0f + 0.20f * std::sin(n.x * 5.3f + 1.1f) * std::cos(n.y * 4.1f + 0.3f) +
                        0.12f * std::sin(n.z * 6.7f + 0.7f);
        return VecScale(n, r);
    };
    NifModel model;
    model.rootName = "ShipTargetRock";
    auto addTri = [&](Vec3 a, Vec3 b, Vec3 c) {
        Vec3 n = {a.y * (b.z - c.z) + b.y * (c.z - a.z) + c.y * (a.z - b.z),
                  a.z * (b.x - c.x) + b.z * (c.x - a.x) + c.z * (a.x - b.x),
                  a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y)};
        const float nl = VLen(n);
        if (nl > 1e-8f)
            n = VecScale(n, 1.0f / nl);
        for (Vec3 p : {a, b, c}) {
            NifVertex vx;
            vx.px = p.x;
            vx.py = p.y;
            vx.pz = p.z;
            vx.nx = n.x;
            vx.ny = n.y;
            vx.nz = n.z;
            vx.r = 0.88f;
            vx.g = 0.82f;
            vx.b = 0.74f;
            vx.a = 1.0f;
            model.vertices.push_back(vx);
            model.indices.push_back(static_cast<uint32_t>(model.indices.size()));
        }
    };
    for (const auto &f : kFaces) {
        const Vec3 a = bump(v[f[0]]), b = bump(v[f[1]]), c = bump(v[f[2]]);
        // Ensure outward winding.
        const Vec3 outward = VecAdd(VecAdd(a, b), c);
        const Vec3 n = {(b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y),
                        (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z),
                        (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)};
        const bool flip = n.x * outward.x + n.y * outward.y + n.z * outward.z < 0.0f;
        const Vec3 ab = bump(VecAdd(a, b)), bc = bump(VecAdd(b, c)), ca = bump(VecAdd(c, a));
        auto tri = [&](Vec3 p, Vec3 q, Vec3 r) {
            if (flip)
                addTri(p, r, q);
            else
                addTri(p, q, r);
        };
        tri(a, ab, ca);
        tri(ab, b, bc);
        tri(ca, bc, c);
        tri(ab, bc, ca);
    }
    NifShape shape;
    shape.name = "ShipTargetRock";
    shape.alphaTest = false;
    shape.firstIndex = 0;
    shape.indexCount = static_cast<uint32_t>(model.indices.size());
    shape.firstVertex = 0;
    shape.vertexCount = static_cast<uint32_t>(model.vertices.size());
    model.shapes.push_back(shape);
    model.vertexCount = static_cast<uint32_t>(model.vertices.size());
    model.triangleCount = static_cast<uint32_t>(model.indices.size() / 3u);
    model.shapeCount = 1;
    return model;
}

} // namespace

bool InitializeShipRuntime(GameWorld &world, bool interiorView) {
    world.shipRuntime = ShipRuntime{};
    ShipRuntime &rt = world.shipRuntime;
    if (!world.spaceshipActive || !world.player.IsValid())
        return false;
    rt.active = true;
    rt.interiorView = interiorView;
    rt.piloting = !interiorView;
    rt.thirdPerson = !interiorView;
    rt.dampeners = true;
    rt.hull = world.spaceship.stats.hullHealth;
    rt.shield = world.spaceship.stats.shieldCapacity;

    // Derive the cockpit seat anchor from the cockpit module placement and its
    // interior PKIN PilotSeatFurniture REFR; derive the hab spawn from its XMarkerHeading.
    bool haveSeat = false, haveSpawn = false;
    Vec3 cockpitPos{};
    Quat cockpitRot{};
    for (const SpaceshipModuleInfo &m : world.spaceship.modules) {
        const std::string ed = LowerAscii(m.editorId);
        if (m.interiorCell == 0u)
            continue;
        const EsmCell *cell = world.esm.FindCellByFormId(m.interiorCell);
        if (cell == nullptr)
            continue;
        const Vec3 modPos = GameToEnginePoint(m.placement.position[0], m.placement.position[1],
                                              m.placement.position[2]);
        const Quat modRot =
            EngineQuatFromEuler({m.placement.rotation[0], m.placement.rotation[1], m.placement.rotation[2]});
        if (ed.find("cockpit") != std::string::npos) {
            cockpitPos = modPos;
            cockpitRot = modRot;
            for (const EsmRef &r : cell->refs) {
                const EsmObject *base = world.esm.FindObject(r.baseFormId);
                if (base != nullptr && LowerAscii(base->editorId) == "pilotseatfurniture") {
                    const Vec3 local = RotateQ(modRot, GameToEnginePoint(r.position.x, r.position.y, r.position.z));
                    rt.seatLocal = VecAdd(modPos, local);
                    haveSeat = true;
                    break;
                }
            }
        }
        if (ed.find("hab") != std::string::npos && !haveSpawn) {
            for (const EsmRef &r : cell->refs) {
                const EsmObject *base = world.esm.FindObject(r.baseFormId);
                if (base != nullptr && LowerAscii(base->editorId) == "xmarkerheading") {
                    const Vec3 local = RotateQ(modRot, GameToEnginePoint(r.position.x, r.position.y, r.position.z));
                    rt.spawnLocal = VecAdd(modPos, local);
                    haveSpawn = true;
                    break;
                }
            }
            if (!haveSpawn) {
                rt.spawnLocal = VecAdd(modPos, Vec3{0.0f, -1.25f, 3.0f});
                haveSpawn = true;
            }
        }
    }
    (void)cockpitPos;
    (void)cockpitRot;
    if (!haveSeat)
        rt.seatLocal = {-0.78f, -1.25f, -18.0f};
    if (!haveSpawn)
        rt.spawnLocal = {-0.77f, -1.25f, 4.0f};
    rt.eyeLocal = {rt.seatLocal.x, rt.seatLocal.y + 1.15f, rt.seatLocal.z - 0.15f};
    rt.standLocal = {rt.seatLocal.x + 0.85f, rt.seatLocal.y, rt.seatLocal.z + 1.4f};

    // Kinematic parent frame for the whole ship. The 12 cm frame box gives the parent a
    // valid Jolt shape (default convex radius is 5 cm) at the rotation pivot, offset from
    // the hab walkway centerline so interior walking is not blocked.
    BodySettings frame;
    frame.kinematic = true;
    frame.position = {0.0f, 0.0f, 0.0f};
    frame.rotation = Quat{};
    rt.body = world.physics.AddBox({0.06f, 0.06f, 0.06f}, frame);
    if (!rt.body.IsValid())
        return false;

    const size_t instanceCount = world.cell.instances.size();
    rt.shipInstances.reserve(instanceCount);
    rt.shipLocalPos.reserve(instanceCount);
    rt.shipLocalRot.reserve(instanceCount);
    for (size_t i = 0; i < instanceCount; ++i) {
        GameInstance &inst = world.cell.instances[i];
        rt.shipInstances.push_back(i);
        rt.shipLocalPos.push_back(inst.position);
        rt.shipLocalRot.push_back(inst.rotation);
        if (inst.body.IsValid())
            world.physics.AttachToParent(inst.body, rt.body, inst.position, inst.rotation);
    }

    // Target asteroids aligned with the three SHWB mounts' firing lines (-Z).
    if (!interiorView) {
        GameModel rock;
        rock.path = "__ship_target_rock__";
        rock.relativePath = "__ship_target_rock__";
        rock.nif = BuildAsteroidModel();
        rt.targetModelIndex = static_cast<int>(world.models.size());
        world.models.push_back(std::move(rock));
        struct TargetSpec {
            Vec3 position;
            float radius;
            float health;
        };
        const TargetSpec specs[3] = {{{-3.72f, -0.02f, -32.0f}, 3.2f, 120.0f},
                                     {{2.41f, 3.65f, -36.0f}, 3.2f, 150.0f},
                                     {{-3.95f, 3.65f, -44.0f}, 3.8f, 200.0f}};
        for (int i = 0; i < 3; ++i) {
            GameInstance inst;
            inst.modelIndex = static_cast<size_t>(rt.targetModelIndex);
            inst.refEditorId = "ShipTarget_" + std::to_string(i);
            inst.baseEditorId = "ShipTargetAsteroid";
            inst.baseType = "STAT";
            inst.cellExterior = world.cell.exterior;
            inst.cellGridX = world.cell.gridX;
            inst.cellGridY = world.cell.gridY;
            inst.position = specs[i].position;
            inst.rotation = Quat::FromAxisAngle({0.3f + 0.2f * i, 1.0f, 0.2f}, 0.7f * i + 0.4f);
            inst.scale = specs[i].radius;
            inst.visualOnly = true;
            const int index = static_cast<int>(world.cell.instances.size());
            world.cell.instances.push_back(inst);
            ShipTarget target;
            target.instanceIndex = index;
            target.position = specs[i].position;
            target.radius = specs[i].radius;
            target.health = specs[i].health;
            target.maxHealth = specs[i].health;
            rt.targets.push_back(target);
        }
    }

    // Seat / spawn the character in the ship's local frame.
    world.physics.SetCharacterPosition(world.player, interiorView ? rt.spawnLocal : rt.seatLocal);
    MaintainShipCharacterAnchor(world.physics, world.player, rt.body, rt.piloting, rt.seatLocal);
    return true;
}

void SyncShipRuntime(GameWorld &world) {
    ShipRuntime &rt = world.shipRuntime;
    if (!rt.active || !rt.body.IsValid())
        return;
    Vec3 pos = world.physics.GetPosition(rt.body);
    Quat rot = world.physics.GetRotation(rt.body);
    if (VLen(pos) > 5000.0f) {
        const Vec3 shift = pos;
        rt.originShift = VecAdd(rt.originShift, shift);
        pos = {0.0f, 0.0f, 0.0f};
        world.physics.SetBodyPosition(rt.body, pos);
        for (ShipTarget &t : rt.targets) {
            t.position = VecSub(t.position, shift);
            if (t.instanceIndex >= 0 && static_cast<size_t>(t.instanceIndex) < world.cell.instances.size())
                world.cell.instances[static_cast<size_t>(t.instanceIndex)].position =
                    VecSub(world.cell.instances[static_cast<size_t>(t.instanceIndex)].position, shift);
        }
        for (ShipBolt &b : rt.bolts)
            b.position = VecSub(b.position, shift);
        for (ShipImpact &i : rt.impacts)
            i.position = VecSub(i.position, shift);
        for (int g = 0; g < 3; ++g)
            rt.muzzlePos[g] = VecSub(rt.muzzlePos[g], shift);
    }
    rt.flight.position = pos;
    rt.flight.rotation = rot;
    for (size_t k = 0; k < rt.shipInstances.size(); ++k) {
        const size_t idx = rt.shipInstances[k];
        if (idx >= world.cell.instances.size())
            continue;
        GameInstance &inst = world.cell.instances[idx];
        inst.position = VecAdd(pos, RotateQ(rot, rt.shipLocalPos[k]));
        inst.rotation = QuatMulQ(rot, rt.shipLocalRot[k]);
    }
    MaintainShipCharacterAnchor(world.physics, world.player, rt.body, rt.piloting, rt.seatLocal);
}

void TickShip(GameWorld &world, const ShipFlightInput &input, int fireMask, float dt) {
    ShipRuntime &rt = world.shipRuntime;
    if (!rt.active || !rt.body.IsValid()) {
        world.physics.StepFixed();
        return;
    }
    rt.dampeners = input.dampeners;
    StepShipFlight(rt.flight, input, world.spaceship.stats, dt);
    world.physics.MoveKinematic(rt.body, rt.flight.velocity, rt.flight.angularVelocity);
    TickShipWeapons(rt.weapons, dt);

    const Vec3 shipPos = world.physics.GetPosition(rt.body);
    const Quat shipRot = world.physics.GetRotation(rt.body);
    for (int g = 0; g < 3; ++g) {
        if ((fireMask & (1 << g)) == 0)
            continue;
        Vec3 muzzleLocal{}, dirLocal{};
        if (!FireShipWeapon(rt.weapons, g, world.spaceship, muzzleLocal, dirLocal))
            continue;
        Vec3 muzzleWorld{}, dirWorld{};
        TransformShipMount(muzzleLocal, dirLocal, shipPos, shipRot, muzzleWorld, dirWorld);
        rt.muzzlePos[g] = muzzleWorld;
        rt.muzzleLife[g] = 0.11f;
        std::vector<Vec3> targetPositions;
        std::vector<float> targetRadii;
        std::vector<int> targetMap;
        for (size_t i = 0; i < rt.targets.size(); ++i) {
            if (!rt.targets[i].alive)
                continue;
            targetPositions.push_back(rt.targets[i].position);
            targetRadii.push_back(rt.targets[i].radius);
            targetMap.push_back(static_cast<int>(i));
        }
        float tHit = 0.0f;
        const int hitLocal = TestShipProjectileHit(muzzleWorld, dirWorld, ShipWeaponRange(g), targetPositions,
                                                   targetRadii, tHit);
        ShipBolt bolt;
        bolt.position = muzzleWorld;
        bolt.direction = dirWorld;
        bolt.speed = ShipWeaponSpeed(g);
        bolt.group = g;
        if (g == 0) {
            bolt.r = 0.25f; bolt.g = 0.85f; bolt.b = 1.0f; bolt.size = 0.50f;
        } else if (g == 1) {
            bolt.r = 1.0f; bolt.g = 0.72f; bolt.b = 0.25f; bolt.size = 0.38f;
        } else {
            bolt.r = 1.0f; bolt.g = 0.42f; bolt.b = 0.14f; bolt.size = 0.58f;
        }
        float travel = ShipWeaponRange(g);
        if (hitLocal >= 0) {
            const int targetIndex = targetMap[static_cast<size_t>(hitLocal)];
            float dealt = 0.0f;
            const bool killed = ApplyShipTargetDamage(rt.targets, targetIndex, ShipWeaponDamage(g), dealt);
            ++rt.hits;
            rt.damageDealt += dealt;
            ShipImpact impact;
            impact.position = VecAdd(muzzleWorld, VecScale(dirWorld, tHit));
            impact.r = bolt.r; impact.g = bolt.g; impact.b = bolt.b;
            impact.life = impact.maxLife = 0.32f;
            impact.size = g == 2 ? 2.6f : 1.8f;
            rt.impacts.push_back(impact);
            bolt.hasImpact = true;
            bolt.impactPosition = impact.position;
            travel = tHit;
            if (killed) {
                ShipTarget &target = rt.targets[static_cast<size_t>(targetIndex)];
                if (target.instanceIndex >= 0 &&
                    static_cast<size_t>(target.instanceIndex) < world.cell.instances.size())
                    world.cell.instances[static_cast<size_t>(target.instanceIndex)].disabled = true;
                ShipImpact boom = impact;
                boom.life = boom.maxLife = 0.5f;
                boom.size = 4.5f;
                rt.impacts.push_back(boom);
            }
        }
        bolt.life = bolt.maxLife = std::max(0.02f, travel / std::max(1.0f, bolt.speed));
        rt.bolts.push_back(bolt);
    }

    for (ShipBolt &b : rt.bolts) {
        b.position = VecAdd(b.position, VecScale(b.direction, b.speed * dt));
        b.life -= dt;
    }
    rt.bolts.erase(std::remove_if(rt.bolts.begin(), rt.bolts.end(),
                                  [](const ShipBolt &b) { return b.life <= 0.0f; }),
                   rt.bolts.end());
    for (ShipImpact &i : rt.impacts)
        i.life -= dt;
    rt.impacts.erase(std::remove_if(rt.impacts.begin(), rt.impacts.end(),
                                    [](const ShipImpact &i) { return i.life <= 0.0f; }),
                     rt.impacts.end());
    for (int g = 0; g < 3; ++g)
        rt.muzzleLife[g] = std::max(0.0f, rt.muzzleLife[g] - dt);

    world.physics.StepFixed();
    SyncShipRuntime(world);
}

} // namespace openck
