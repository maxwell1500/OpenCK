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
        // Resolve BGSFormLinkData_Component FLKW/FLFM links in record order so an omitted
        // tag cannot shift later links onto the wrong keyword; fall back to array zipping
        // for programmatically built objects without a recorded sequence.
        auto applyLink = [&](uint32_t kw, uint32_t form) {
            if (kw == 0x000179ddu) { // SpaceshipPartLinkedWeapon -> WEAP
                info.linkedWeaponFormId = form;
                return;
            }
            const EsmObject *pkin = esm.FindObject(form);
            if (pkin == nullptr || pkin->type != "PKIN" || !pkin->packIn.present)
                return;
            if (kw == 0x0000662fu)
                info.exteriorCell = pkin->packIn.cellFormId;
            else if (kw == 0x000055e9u)
                info.interiorCell = pkin->packIn.cellFormId;
        };
        if (!mod->spaceship.flSequence.empty()) {
            bool havePendingKw = false;
            uint32_t pendingKw = 0;
            for (const auto &ev : mod->spaceship.flSequence) {
                if (ev.first == 0u) {
                    pendingKw = ev.second;
                    havePendingKw = true;
                } else if (havePendingKw) {
                    applyLink(pendingKw, ev.second);
                    havePendingKw = false;
                }
            }
        } else {
            const size_t pairs = std::min(mod->spaceship.flkw.size(), mod->spaceship.flfm.size());
            for (size_t k = 0; k < pairs; ++k)
                applyLink(mod->spaceship.flkw[k], mod->spaceship.flfm[k]);
        }
        // Aggregate PRPS (case-insensitive AVIF editorId lookup).
        for (const EsmShipPrps &p : mod->spaceship.prps) {
            const EsmObject *avif = esm.FindObject(p.avif);
            const std::string name = avif != nullptr ? LowerAscii(avif->editorId) : std::string();
            const float v = p.value;
            if (name == "health") info.health += v;
            else if (name == "spaceshippartmass") info.mass += v;
            else if (name == "spaceshipenginepartforce") info.engineThrust += v;
            else if (name == "spaceshipthrusterpartforce") info.engineThrust += v;
            else if (name == "spaceshipenginepartmaxpower") info.engineMaxPower += v;
            else if (name == "spaceshipenginepartmaxforwardspeed") info.maxForwardSpeed = std::max(info.maxForwardSpeed, v);
            else if (name == "spaceshipboostspeed") info.boostSpeed = std::max(info.boostSpeed, v);
            else if (name == "shieldmaxhealth" || name == "shieldhealth") info.shield += v;
            else if (name == "spaceshipshieldpartmaxpower") info.shieldMaxPower += v;
            else if (name == "shieldregenrate") info.shieldRegenRate = std::max(info.shieldRegenRate, v);
            else if (name == "shieldregenratenoncombat") info.shieldRegenRateNonCombat = std::max(info.shieldRegenRateNonCombat, v);
            else if (name == "spaceshipmaxavailablepower") info.reactorPower += v;
            else if (name == "spaceshiprepairrate") info.repairRate = std::max(info.repairRate, v);
            else if (name == "spaceshipgravjumpfuel") info.fuel += v;
            else if (name == "spaceshipgravjumpthrust") info.gravThrust += v;
            else if (name == "spaceshipgravjumpmaxpower") info.gravMaxPower += v;
            else if (name == "spaceshipweaponpower") info.weaponPower += v;
            else if (name == "shipsystemenginehealth") info.engineHealth += v;
            else if (name == "shipsystemshieldshealth") info.shieldSystemHealth += v;
            else if (name == "shipsystemgravdrivehealth") info.gravDriveHealth += v;
            else if (name == "shipsystemreactorhealth") info.reactorHealth += v;
            else if (name == "shipsystemweaponhealth") info.weaponSystemHealth += v;
            else if (name == "carryweight") info.cargo += v;
            else if (name == "spaceshipcrew" || name == "spaceshipcrewslots") info.crew += v;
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
        out.stats.shieldMaxPower += m.shieldMaxPower;
        out.stats.shieldRegenRate = std::max(out.stats.shieldRegenRate, m.shieldRegenRate);
        out.stats.shieldRegenRateNonCombat =
            std::max(out.stats.shieldRegenRateNonCombat, m.shieldRegenRateNonCombat);
        out.stats.engineThrust += m.engineThrust;
        out.stats.engineMaxPower += m.engineMaxPower;
        out.stats.reactorPower += m.reactorPower;
        out.stats.repairRate = std::max(out.stats.repairRate, m.repairRate);
        out.stats.fuel += m.fuel;
        out.stats.gravJumpThrust += m.gravThrust;
        out.stats.gravJumpMaxPower += m.gravMaxPower;
        out.stats.engineSystemHealth += m.engineHealth;
        out.stats.shieldSystemHealth += m.shieldSystemHealth;
        out.stats.gravDriveSystemHealth += m.gravDriveHealth;
        out.stats.reactorSystemHealth += m.reactorHealth;
        out.stats.crewSlots += m.crew;
        out.stats.cargoCapacity += m.cargo;
        out.stats.maxForwardSpeed = std::max(out.stats.maxForwardSpeed, m.maxForwardSpeed);
        out.stats.boostSpeed = std::max(out.stats.boostSpeed, m.boostSpeed);
    }
    // SHWB weapon groups index directly into the BUO4 entry list. If a retail SHWB
    // override points at a non-weapon module (e.g. Scimitar01 slot 35 Shield), fall
    // back to an unassigned armed module so all real ship weapons remain active.
    std::vector<bool> usedSlot(out.modules.size(), false);
    for (int w = 0; w < 3; ++w) {
        if (out.shwb[w] < out.modules.size() && out.modules[out.shwb[w]].linkedWeaponFormId != 0u)
            usedSlot[out.shwb[w]] = true;
    }
    for (int w = 0; w < 3; ++w) {
        uint32_t slot = out.shwb[w];
        if (slot < out.modules.size() && out.modules[slot].linkedWeaponFormId == 0u) {
            bool hasWeaponModules = false;
            for (const SpaceshipModuleInfo &cand : out.modules) {
                if (cand.linkedWeaponFormId != 0u) {
                    hasWeaponModules = true;
                    break;
                }
            }
            if (hasWeaponModules) {
                for (size_t mi = 0; mi < out.modules.size(); ++mi) {
                    if (!usedSlot[mi] && out.modules[mi].linkedWeaponFormId != 0u) {
                        slot = static_cast<uint32_t>(mi);
                        usedSlot[mi] = true;
                        break;
                    }
                }
            }
        }
        SpaceshipWeaponGroup &wg = out.weapons[w];
        wg.weaponType = w;
        if (slot < out.modules.size()) {
            const SpaceshipModuleInfo &mod = out.modules[slot];
            wg.moduleFormId = mod.formId;
            wg.linkedWeaponFormId = mod.linkedWeaponFormId;
            wg.mountPosition = mod.enginePosition;
            wg.maxPower = mod.weaponPower;
            float groupSysHp = mod.weaponSystemHealth;
            if (wg.linkedWeaponFormId != 0u) {
                float sumPower = 0.0f;
                float sumHp = 0.0f;
                for (const SpaceshipModuleInfo &other : out.modules) {
                    if (other.linkedWeaponFormId == wg.linkedWeaponFormId) {
                        sumPower += other.weaponPower;
                        sumHp += other.weaponSystemHealth;
                    }
                }
                if (sumPower > 0.0f)
                    wg.maxPower = sumPower;
                if (sumHp > 0.0f)
                    groupSysHp = sumHp;
                const EsmObject *weap = esm.FindObject(wg.linkedWeaponFormId);
                if (weap != nullptr) {
                    wg.name = !weap->fullName.empty() ? weap->fullName : weap->editorId;
                    if (weap->weapon.hasStarfieldWeaponStats) {
                        wg.hullDamage = weap->weapon.starfieldDamage;
                        wg.shieldDamage = weap->weapon.starfieldShieldDamage > 0.0f
                                              ? weap->weapon.starfieldShieldDamage
                                              : weap->weapon.starfieldDamage;
                        wg.fireRate = weap->weapon.starfieldFireRate;
                        wg.maxRange = weap->weapon.starfieldMaxRange;
                    }
                }
            }
            if (wg.name.empty())
                wg.name = mod.editorId;
            out.stats.weaponMaxPower[w] = wg.maxPower > 0.0f ? wg.maxPower : 4.0f;
            out.stats.weaponSystemHealth[w] = groupSysHp;
        }
    }
    if (tpl->spaceship.hasAiActor) {
        out.aiActorFormId = tpl->spaceship.aiActor;
        const EsmObject *npc = esm.FindObject(out.aiActorFormId);
        if (npc != nullptr) {
            out.combatStyleFormId = npc->skyrimNpc.combatStyleFormId;
            if (npc->skyrimNpc.starfieldAiData.present) {
                out.aiAggression = npc->skyrimNpc.starfieldAiData.fight;
                out.aiConfidence = static_cast<uint8_t>(npc->skyrimNpc.starfieldAiData.hello);
            }
            const EsmObject *cs =
                out.combatStyleFormId != 0u ? esm.FindObject(out.combatStyleFormId) : nullptr;
            if (cs != nullptr && cs->combatStyle.present) {
                if (cs->combatStyle.hasCssd) {
                    out.aiEngageMinRange = cs->combatStyle.minRange;
                    out.aiEngageOptRange = cs->combatStyle.engageRange;
                    out.aiEngageMaxRange = cs->combatStyle.maxRange;
                }
                if (cs->combatStyle.hasCstn && cs->combatStyle.cstn[0] > 0.0f)
                    out.aiTurnRateScale = std::clamp(cs->combatStyle.cstn[0], 0.4f, 2.5f);
            }
        }
    }
    return true;
}

bool IsSpaceshipHelperRef(const EsmPlugin &esm, const EsmRef &ref) {
    if (ref.initiallyDisabled)
        return true;
    const EsmObject *base = esm.FindObject(ref.baseFormId);
    if (base == nullptr)
        return false;
    const std::string mp = LowerAscii(base->modelPath);
    const std::string ed = LowerAscii(base->editorId);
    const bool fxHint = ed.find("_fx_") != std::string::npos || mp.find("fx") != std::string::npos ||
                        mp.find("plume") != std::string::npos;
    const bool markerHint = mp.find("marker") != std::string::npos || ed.find("marker") != std::string::npos ||
                            ed.find("helper") != std::string::npos || mp.find("helper") != std::string::npos;
    // Verified Frontier exterior PKIN helpers: ShipExt_PushOutCollider (wireframe volume),
    // CameraLeveler (arrow gizmo), ModuleEffects\* plumes, ships\rigged\landengnova\*
    // landing-thruster plumes. Generic landeng/snap names only count alongside FX/marker/
    // helper hints so real landing engines and gears are never dropped.
    const bool helperModel = mp.find("marker") != std::string::npos ||
                             mp.find("editor") != std::string::npos ||
                             mp.find("helper") != std::string::npos ||
                             mp.find("gizmo") != std::string::npos ||
                             mp.find("debug") != std::string::npos ||
                             mp.find("pushoutcollider") != std::string::npos ||
                             mp.find("cameraleveler") != std::string::npos ||
                             mp.find("moduleeffects") != std::string::npos ||
                             mp.find("landengnova") != std::string::npos;
    const bool helperName = ed.find("marker") != std::string::npos ||
                            ed.find("editor") != std::string::npos ||
                            ed.find("trigger") != std::string::npos ||
                            ed.find("pushoutcollider") != std::string::npos ||
                            ed.find("_fx_") != std::string::npos ||
                            (ed.find("snap") != std::string::npos && (fxHint || markerHint)) ||
                            (ed.find("landeng") != std::string::npos && fxHint);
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
Quat QuatNormalizeQ(Quat q) {
    const float lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(lenSq) || lenSq <= 1e-12f) return {};
    const float inv = 1.0f / std::sqrt(lenSq);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}
float VLen(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
} // namespace

void StepShipFlight(ShipFlightState &state, const ShipFlightInput &input, const SpaceshipStats &stats, float dt,
                    float thrustPowerScale) {
    if (dt <= 0.0f) return;
    const float mass = std::max(1.0f, stats.mass);
    const float pwrScale = std::clamp(thrustPowerScale, 0.0f, 1.5f);
    const float baseAccel = (stats.engineThrust > 0.0f ? stats.engineThrust / mass : 10.0f) * pwrScale;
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
    if (input.dampeners) {
        const float angDecay = std::exp(-2.4f * dt);
        state.angularVelocity.x *= angDecay;
        state.angularVelocity.y *= angDecay;
        state.angularVelocity.z *= angDecay;
    }
    state.angularVelocity.x = std::clamp(state.angularVelocity.x, -1.4f, 1.4f);
    state.angularVelocity.y = std::clamp(state.angularVelocity.y, -1.4f, 1.4f);
    state.angularVelocity.z = std::clamp(state.angularVelocity.z, -2.4f, 2.4f);
    // Boost fuel drain / regen.
    if (input.boost && state.boostFuel > 0.0f)
        state.boostFuel = std::max(0.0f, state.boostFuel - 0.35f * dt);
    else
        state.boostFuel = std::min(1.0f, state.boostFuel + 0.15f * dt);
}

void IntegrateShipKinematics(ShipFlightState &state, float dt) {
    if (dt <= 0.0f) return;
    const Quat dq = QuatMulQ(AxisAngle({0.0f, 1.0f, 0.0f}, state.angularVelocity.y * dt),
                             QuatMulQ(AxisAngle({1.0f, 0.0f, 0.0f}, state.angularVelocity.x * dt),
                                      AxisAngle({0.0f, 0.0f, 1.0f}, state.angularVelocity.z * dt)));
    state.rotation = QuatNormalizeQ(QuatMulQ(state.rotation, dq));
    state.position.x += state.velocity.x * dt;
    state.position.y += state.velocity.y * dt;
    state.position.z += state.velocity.z * dt;
}

void TickShipWeapons(ShipWeaponState &state, float dt, const float rateScales[3]) {
    for (int i = 0; i < 3; ++i) {
        const float scale = rateScales != nullptr ? std::max(0.0f, rateScales[i]) : 1.0f;
        state.cooldown[i] = std::max(0.0f, state.cooldown[i] - std::max(0.0f, dt) * scale);
    }
}

void EffectiveShipWeaponStats(const AssembledSpaceship &ship, int group, float &outHullDamage,
                              float &outShieldDamage, float &outBaseCooldown, float &outRange) {
    static const float kDefaultCooldown[3] = {0.08f, 0.25f, 1.2f};
    const int g = std::clamp(group, 0, 2);
    const SpaceshipWeaponGroup &wg = ship.weapons[g];
    outHullDamage = wg.hullDamage > 0.0f ? wg.hullDamage : ShipWeaponDamage(g);
    outShieldDamage = wg.shieldDamage > 0.0f ? wg.shieldDamage : outHullDamage;
    outBaseCooldown = wg.fireRate > 0.0f ? std::clamp(1.0f / wg.fireRate, 0.06f, 2.5f) : kDefaultCooldown[g];
    outRange = wg.maxRange > 0.0f ? std::max(ShipWeaponRange(g), wg.maxRange) : ShipWeaponRange(g);
}

bool FireShipWeapon(ShipWeaponState &state, int group, const AssembledSpaceship &ship, Vec3 &muzzle,
                    Vec3 &direction, float customBaseCooldown) {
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
    state.cooldown[group] = customBaseCooldown > 0.0f ? customBaseCooldown : kCooldown[group];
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
bool ShipWeaponIsHitscan(int group) { return group != 2; }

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
        // Seated/passenger: rigid full-3D pin to the seat anchor.
        physics.AttachCharacterToParent(character, parent, seatLocal, Quat{}, true);
        return;
    }
    // Free-walk: PhysicsWorld carries the character by the parent's yaw+translation delta
    // and refreshes localPosition post-step; only attach when switching from seated/other.
    if (physics.IsCharacterFreeWalkAttached(character, parent))
        return;
    const CharacterState st = physics.GetCharacterState(character);
    Vec3 localPos;
    Quat localRot;
    if (physics.WorldToLocal(parent, st.position, Quat{}, localPos, localRot))
        physics.AttachCharacterToParent(character, parent, localPos, Quat{}, false);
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
    rt.shieldRegenDelay = 0.0f;
    rt.destroyed = false;
    InitializeShipPower(world.spaceship.stats, rt.power, rt.subsystems);
    rt.gravPowerPips = rt.power.pips[kSubGravDrive];
    rt.remainingFuel = world.spaceship.stats.fuel;
    rt.gravJumping = false;
    rt.gravSpoolElapsed = 0.0f;
    rt.gravWarpEffect = 0.0f;
    rt.gravFlashTimer = 0.0f;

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
    // valid Jolt shape (default convex radius is 5 cm) at the rotation pivot; the sensor
    // layer keeps it out of all collisions and queries so interior walking is unobstructed.
    BodySettings frame;
    frame.kinematic = true;
    frame.position = {0.0f, 0.0f, 0.0f};
    frame.rotation = Quat{};
    frame.objectLayer = PhysicsWorld::kSensorObjectLayer;
    rt.body = world.physics.AddBox({0.06f, 0.06f, 0.06f}, frame);
    if (!rt.body.IsValid())
        return false;

    float maxPlayerModR = 10.0f;
    for (const SpaceshipModuleInfo &m : world.spaceship.modules)
        maxPlayerModR = std::max(maxPlayerModR, VLen(m.enginePosition));
    rt.playerHitRadius = std::clamp(maxPlayerModR * 0.85f, 12.0f, 32.0f);
    rt.dockerLocal = ResolveShipDockerLocal(world.esm, world.spaceship);

    const size_t enemyCount = world.enemyShipSpawns.size();
    rt.enemies.resize(enemyCount);
    for (size_t ei = 0; ei < enemyCount; ++ei) {
        const EnemyShipSpawnInfo &sp = world.enemyShipSpawns[ei];
        ShipEnemy &en = rt.enemies[ei];
        InitializeEnemyShipState(en, sp.blueprint, sp.spawnPosition, sp.spawnRotation);
        BodySettings ef;
        ef.kinematic = true;
        ef.position = sp.spawnPosition;
        ef.rotation = QuatNormalizeQ(sp.spawnRotation);
        ef.objectLayer = PhysicsWorld::kSensorObjectLayer;
        en.body = world.physics.AddBox({0.06f, 0.06f, 0.06f}, ef);
        if (!en.body.IsValid())
            return false;
    }

    const size_t instanceCount = world.cell.instances.size();
    rt.shipInstances.reserve(instanceCount);
    rt.shipLocalPos.reserve(instanceCount);
    rt.shipLocalRot.reserve(instanceCount);
    for (size_t i = 0; i < instanceCount; ++i) {
        GameInstance &inst = world.cell.instances[i];
        int enemyIdx = -1;
        if (inst.refEditorId.rfind("EnemyShip_", 0) == 0) {
            const size_t us = inst.refEditorId.find('_', 10);
            if (us != std::string::npos) {
                const int parsed = std::atoi(inst.refEditorId.substr(10, us - 10).c_str());
                if (parsed >= 0 && static_cast<size_t>(parsed) < enemyCount)
                    enemyIdx = parsed;
            }
        }
        const bool isDockStation = inst.refEditorId.rfind("DockStation_", 0) == 0;
        if (enemyIdx >= 0) {
            ShipEnemy &en = rt.enemies[static_cast<size_t>(enemyIdx)];
            const EnemyShipSpawnInfo &sp = world.enemyShipSpawns[static_cast<size_t>(enemyIdx)];
            const Quat q = QuatNormalizeQ(sp.spawnRotation);
            const Quat invQ{-q.x, -q.y, -q.z, q.w};
            const Vec3 localP = RotateQ(invQ, VecSub(inst.position, sp.spawnPosition));
            const Quat localR = QuatNormalizeQ(QuatMulQ(invQ, inst.rotation));
            en.instanceIndices.push_back(i);
            en.localPos.push_back(localP);
            en.localRot.push_back(localR);
            if (inst.body.IsValid())
                world.physics.AttachToParent(inst.body, en.body, localP, localR);
        } else if (isDockStation) {
            // Static orbital station remains stationary at its orbit pose.
        } else {
            rt.shipInstances.push_back(i);
            rt.shipLocalPos.push_back(inst.position);
            rt.shipLocalRot.push_back(inst.rotation);
            if (inst.body.IsValid())
                world.physics.AttachToParent(inst.body, rt.body, inst.position, inst.rotation);
        }
    }
    rt.lockedEnemyIndex = rt.enemies.empty() ? -1 : 0;

    // Populate docking targets from orbital stations and enemy ships (disabled enemy ships become boardable).
    for (const DockStationSpawnInfo &ds : world.dockStationSpawns) {
        DockingTarget dt;
        dt.gbfmFormId = ds.info.gbfmFormId;
        dt.name = ds.info.name;
        dt.exteriorCellFormId = ds.info.exteriorCellFormId;
        dt.interiorCellFormId = ds.info.interiorCellFormId;
        dt.position = ds.spawnPosition;
        dt.rotation = ds.spawnRotation;
        dt.dockerLocal = ds.info.dockerLocal;
        dt.interiorSpawn = ds.info.interiorSpawnLocal;
        dt.isStation = true;
        dt.boardable = true;
        rt.dockingTargets.push_back(dt);
    }
    for (size_t ei = 0; ei < rt.enemies.size(); ++ei) {
        const ShipEnemy &en = rt.enemies[ei];
        DockingTarget dt;
        dt.gbfmFormId = en.blueprint.templateFormId;
        dt.name = en.label;
        dt.position = en.flight.position;
        dt.rotation = en.flight.rotation;
        dt.dockerLocal = ResolveShipDockerLocal(world.esm, en.blueprint);
        dt.body = en.body;
        dt.isStation = false;
        dt.boardable = en.enginesDisabled;
        dt.enemyIndex = static_cast<int>(ei);
        rt.dockingTargets.push_back(dt);
    }

    // Target asteroids aligned with the three SHWB mounts' firing lines (-Z) when no enemy ships
    // and no docking station spawned.
    if (!interiorView && rt.enemies.empty() && rt.dockingTargets.empty()) {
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
    for (DockingTarget &dt : rt.dockingTargets) {
        if (dt.enemyIndex >= 0 && static_cast<size_t>(dt.enemyIndex) < rt.enemies.size()) {
            const ShipEnemy &en = rt.enemies[static_cast<size_t>(dt.enemyIndex)];
            dt.position = en.flight.position;
            dt.rotation = en.flight.rotation;
            dt.boardable = en.alive && en.enginesDisabled;
        }
    }
    MaintainShipCharacterAnchor(world.physics, world.player, rt.body, rt.piloting, rt.seatLocal);
    return true;
}

void SyncShipRuntime(GameWorld &world) {
    ShipRuntime &rt = world.shipRuntime;
    if (!rt.active || !rt.body.IsValid())
        return;
    Vec3 pos = world.physics.GetPosition(rt.body);
    Quat rot = QuatNormalizeQ(world.physics.GetRotation(rt.body));
    if (VLen(pos) > 5000.0f) {
        const Vec3 shift = pos;
        pos = {0.0f, 0.0f, 0.0f};
        world.physics.SetBodyPosition(rt.body, pos);
        for (ShipTarget &t : rt.targets) {
            t.position = VecSub(t.position, shift);
            if (t.instanceIndex >= 0 && static_cast<size_t>(t.instanceIndex) < world.cell.instances.size())
                world.cell.instances[static_cast<size_t>(t.instanceIndex)].position =
                    VecSub(world.cell.instances[static_cast<size_t>(t.instanceIndex)].position, shift);
        }
        for (ShipEnemy &en : rt.enemies) {
            en.flight.position = VecSub(en.flight.position, shift);
            if (en.body.IsValid())
                world.physics.SetBodyPosition(en.body, en.flight.position);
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
        inst.rotation = QuatNormalizeQ(QuatMulQ(rot, rt.shipLocalRot[k]));
    }
    for (ShipEnemy &en : rt.enemies) {
        if (!en.body.IsValid())
            continue;
        const Vec3 ep = world.physics.GetPosition(en.body);
        const Quat er = QuatNormalizeQ(world.physics.GetRotation(en.body));
        en.flight.position = ep;
        en.flight.rotation = er;
        for (size_t k = 0; k < en.instanceIndices.size(); ++k) {
            const size_t idx = en.instanceIndices[k];
            if (idx >= world.cell.instances.size())
                continue;
            GameInstance &inst = world.cell.instances[idx];
            inst.position = VecAdd(ep, RotateQ(er, en.localPos[k]));
            inst.rotation = QuatNormalizeQ(QuatMulQ(er, en.localRot[k]));
        }
    }
    for (DockingTarget &dt : rt.dockingTargets) {
        if (dt.enemyIndex >= 0 && static_cast<size_t>(dt.enemyIndex) < rt.enemies.size()) {
            const ShipEnemy &en = rt.enemies[static_cast<size_t>(dt.enemyIndex)];
            dt.position = en.flight.position;
            dt.rotation = en.flight.rotation;
            dt.boardable = en.alive && en.enginesDisabled;
        }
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
    TickShipSystems(rt, world.spaceship.stats, dt, rt.inCombat);
    if (rt.docked) {
        rt.flight.velocity = {};
        rt.flight.angularVelocity = {};
        world.physics.MoveKinematic(rt.body, {}, {});
    } else {
        StepShipFlight(rt.flight, input, world.spaceship.stats, dt, EffectiveEngineThrustRatio(rt));
        world.physics.MoveKinematic(rt.body, rt.flight.velocity, rt.flight.angularVelocity);
    }
    const float wpnRateScales[3] = {EffectiveWeaponCooldownRate(rt, 0), EffectiveWeaponCooldownRate(rt, 1),
                                    EffectiveWeaponCooldownRate(rt, 2)};
    TickShipWeapons(rt.weapons, dt, wpnRateScales);

    const Vec3 shipPos = world.physics.GetPosition(rt.body);
    const Quat shipRot = QuatNormalizeQ(world.physics.GetRotation(rt.body));
    auto spawnImpact = [&](Vec3 pos, float r, float g, float b, float size, float life) {
        ShipImpact impact;
        impact.position = pos;
        impact.r = r;
        impact.g = g;
        impact.b = b;
        impact.life = impact.maxLife = life;
        impact.size = size;
        rt.impacts.push_back(impact);
    };
    auto killTargetInstance = [&](int targetIndex) {
        if (targetIndex < 0 || static_cast<size_t>(targetIndex) >= rt.targets.size())
            return;
        ShipTarget &target = rt.targets[static_cast<size_t>(targetIndex)];
        if (target.instanceIndex >= 0 &&
            static_cast<size_t>(target.instanceIndex) < world.cell.instances.size())
            world.cell.instances[static_cast<size_t>(target.instanceIndex)].disabled = true;
    };
    auto killEnemyInstances = [&](ShipEnemy &en) {
        for (size_t idx : en.instanceIndices) {
            if (idx < world.cell.instances.size())
                world.cell.instances[idx].disabled = true;
        }
        if (en.body.IsValid())
            world.physics.MoveKinematic(en.body, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    };
    auto applyPlayerShotHit = [&](int hitTargetIdx, int hitEnemyIdx, Vec3 impactPos, float hullDmg,
                                  float shieldDmg, const ShipBolt &bolt) {
        if (hitEnemyIdx >= 0 && static_cast<size_t>(hitEnemyIdx) < rt.enemies.size()) {
            ShipEnemy &en = rt.enemies[static_cast<size_t>(hitEnemyIdx)];
            if (!en.alive)
                return;
            const bool killed = ApplyEnemyShipDamage(en, hullDmg, shieldDmg, rt.targetedSubsystem);
            ++rt.hits;
            rt.damageDealt += std::max(hullDmg, shieldDmg);
            spawnImpact(impactPos, bolt.r, bolt.g, bolt.b, 2.4f, 0.35f);
            if (killed) {
                ++rt.enemyKills;
                killEnemyInstances(en);
                spawnImpact(en.flight.position, 1.0f, 0.72f, 0.25f, 8.5f, 0.65f);
                if (rt.lockedEnemyIndex == hitEnemyIdx) {
                    rt.lockedEnemyIndex = -1;
                    for (size_t k = 0; k < rt.enemies.size(); ++k) {
                        if (rt.enemies[k].alive) {
                            rt.lockedEnemyIndex = static_cast<int>(k);
                            break;
                        }
                    }
                }
            }
        } else if (hitTargetIdx >= 0) {
            float dealt = 0.0f;
            const bool killed =
                ApplyShipTargetDamage(rt.targets, hitTargetIdx, std::max(hullDmg, shieldDmg), dealt);
            if (dealt > 0.0f) {
                ++rt.hits;
                rt.damageDealt += dealt;
            }
            spawnImpact(impactPos, bolt.r, bolt.g, bolt.b, 1.8f, 0.32f);
            if (killed) {
                killTargetInstance(hitTargetIdx);
                spawnImpact(impactPos, 1.0f, 0.75f, 0.35f, 4.5f, 0.5f);
            }
        }
    };

    for (int g = 0; g < 3; ++g) {
        if ((fireMask & (1 << g)) == 0)
            continue;
        if (rt.power.pips[g] <= 0 || rt.subsystems.health[g] <= 0.0f)
            continue;
        float wHullDmg = 0.0f, wShieldDmg = 0.0f, wBaseCooldown = 0.0f, wRange = 0.0f;
        EffectiveShipWeaponStats(world.spaceship, g, wHullDmg, wShieldDmg, wBaseCooldown, wRange);
        Vec3 muzzleLocal{}, dirLocal{};
        if (!FireShipWeapon(rt.weapons, g, world.spaceship, muzzleLocal, dirLocal, wBaseCooldown))
            continue;
        Vec3 muzzleWorld{}, dirWorld{};
        TransformShipMount(muzzleLocal, dirLocal, shipPos, shipRot, muzzleWorld, dirWorld);
        rt.muzzlePos[g] = muzzleWorld;
        rt.muzzleLife[g] = 0.11f;
        std::vector<Vec3> targetPositions;
        std::vector<float> targetRadii;
        std::vector<int> targetMap;
        std::vector<bool> targetIsEnemy;
        for (size_t i = 0; i < rt.targets.size(); ++i) {
            if (!rt.targets[i].alive)
                continue;
            targetPositions.push_back(rt.targets[i].position);
            targetRadii.push_back(rt.targets[i].radius);
            targetMap.push_back(static_cast<int>(i));
            targetIsEnemy.push_back(false);
        }
        for (size_t i = 0; i < rt.enemies.size(); ++i) {
            if (!rt.enemies[i].alive)
                continue;
            targetPositions.push_back(rt.enemies[i].flight.position);
            targetRadii.push_back(rt.enemies[i].radius);
            targetMap.push_back(static_cast<int>(i));
            targetIsEnemy.push_back(true);
        }
        float tHit = 0.0f;
        const int hitLocal = TestShipProjectileHit(muzzleWorld, dirWorld, wRange, targetPositions, targetRadii, tHit);
        const int targetIndex =
            (hitLocal >= 0 && !targetIsEnemy[static_cast<size_t>(hitLocal)]) ? targetMap[static_cast<size_t>(hitLocal)]
                                                                            : -1;
        const int enemyIndex =
            (hitLocal >= 0 && targetIsEnemy[static_cast<size_t>(hitLocal)]) ? targetMap[static_cast<size_t>(hitLocal)]
                                                                           : -1;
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
        if (ShipWeaponIsHitscan(g)) {
            float length = wRange;
            if (targetIndex >= 0 || enemyIndex >= 0) {
                length = tHit;
                const Vec3 impactPos = VecAdd(muzzleWorld, VecScale(dirWorld, tHit));
                bolt.hasImpact = true;
                bolt.impactPosition = impactPos;
                applyPlayerShotHit(targetIndex, enemyIndex, impactPos, wHullDmg, wShieldDmg, bolt);
            }
            bolt.beam = true;
            bolt.beamLength = length;
            bolt.life = bolt.maxLife = g == 0 ? 0.12f : 0.10f;
            rt.bolts.push_back(bolt);
        } else {
            const float travel = (targetIndex >= 0 || enemyIndex >= 0) ? tHit : wRange;
            bolt.hasImpact = (targetIndex >= 0 || enemyIndex >= 0);
            bolt.impactPosition = VecAdd(muzzleWorld, VecScale(dirWorld, travel));
            bolt.targetIndex = targetIndex;
            bolt.enemyIndex = enemyIndex;
            bolt.damage = wHullDmg;
            bolt.shieldDamage = wShieldDmg;
            bolt.life = bolt.maxLife = std::max(0.02f, travel / std::max(1.0f, bolt.speed));
            rt.bolts.push_back(bolt);
        }
    }

    // Step retail enemy ships: shield/subsystem regen, CSTY-guided 6-DOF combat AI & weapons.
    for (size_t ei = 0; ei < rt.enemies.size(); ++ei) {
        ShipEnemy &en = rt.enemies[ei];
        if (!en.alive || !en.body.IsValid())
            continue;
        bool enDead = !en.alive;
        TickShipVitals(en.hull, en.shield, en.shieldRegenDelay, en.power, en.subsystems, enDead,
                       en.blueprint.stats, dt, true);
        if (en.subsystems.maxHealth[kSubEngine] > 0.0f && en.subsystems.health[kSubEngine] <= 0.0f)
            en.enginesDisabled = true;
        else if (en.enginesDisabled && en.subsystems.health[kSubEngine] > en.subsystems.maxHealth[kSubEngine] * 0.2f)
            en.enginesDisabled = false;

        en.aiTimer += dt;
        if (en.aiTimer > 3.5f) {
            en.aiTimer = 0.0f;
            en.strafeSign = -en.strafeSign;
            en.fireGroupCycle = (en.fireGroupCycle + 1) % 3;
        }
        ShipFlightInput aiInput;
        int aiFire = 0;
        ComputeEnemyShipAiInput(en, shipPos, rt.flight.velocity, dt, aiInput, aiFire);
        const float enEngScale =
            en.enginesDisabled ? 0.0f
                               : (en.subsystems.maxHealth[kSubEngine] > 0.0f
                                      ? std::clamp(en.subsystems.health[kSubEngine] /
                                                       en.subsystems.maxHealth[kSubEngine],
                                                   0.15f, 1.0f)
                                      : 1.0f);
        StepShipFlight(en.flight, aiInput, en.blueprint.stats, dt, enEngScale);
        world.physics.MoveKinematic(en.body, en.flight.velocity, en.flight.angularVelocity);
        TickShipWeapons(en.weapons, dt, nullptr);

        for (int g = 0; g < 3; ++g) {
            if ((aiFire & (1 << g)) == 0)
                continue;
            float eHullDmg = 0.0f, eShieldDmg = 0.0f, eCd = 0.0f, eRange = 0.0f;
            EffectiveShipWeaponStats(en.blueprint, g, eHullDmg, eShieldDmg, eCd, eRange);
            Vec3 muzzleLocal{}, dirLocal{};
            if (!FireShipWeapon(en.weapons, g, en.blueprint, muzzleLocal, dirLocal, std::max(0.45f, eCd * 2.2f)))
                continue;
            Vec3 muzzleWorld{}, dirWorld{};
            const Quat enRot = QuatNormalizeQ(world.physics.GetRotation(en.body));
            const Vec3 enPos = world.physics.GetPosition(en.body);
            TransformShipMount(muzzleLocal, dirLocal, enPos, enRot, muzzleWorld, dirWorld);
            // Aim directly along the vector toward Frontier within an authentic gimbal cone.
            const Vec3 toPlayer = VecSub(shipPos, muzzleWorld);
            const float dPlayer = VLen(toPlayer);
            if (dPlayer > 1e-3f) {
                const Vec3 aimDir = VecScale(toPlayer, 1.0f / dPlayer);
                if (dirWorld.x * aimDir.x + dirWorld.y * aimDir.y + dirWorld.z * aimDir.z > 0.80f)
                    dirWorld = aimDir;
            }
            const std::vector<Vec3> pTargets = {shipPos};
            const std::vector<float> pRadii = {rt.playerHitRadius};
            float tHit = 0.0f;
            const int hitPlayer = TestShipProjectileHit(muzzleWorld, dirWorld, eRange, pTargets, pRadii, tHit);
            ShipBolt eb;
            eb.position = muzzleWorld;
            eb.direction = dirWorld;
            eb.speed = ShipWeaponSpeed(g);
            eb.group = g;
            eb.fromEnemy = true;
            eb.r = 1.0f;
            eb.g = (g == 0) ? 0.25f : 0.45f;
            eb.b = 0.22f;
            eb.size = (g == 0) ? 0.48f : 0.52f;
            if (ShipWeaponIsHitscan(g)) {
                float len = eRange;
                if (hitPlayer >= 0) {
                    len = tHit;
                    const Vec3 impactPos = VecAdd(muzzleWorld, VecScale(dirWorld, tHit));
                    ApplyShipDamage(rt, world.spaceship.stats, eHullDmg * 0.35f, eShieldDmg * 0.35f, kSubShield);
                    spawnImpact(impactPos, eb.r, eb.g, eb.b, 1.6f, 0.28f);
                }
                eb.beam = true;
                eb.beamLength = len;
                eb.life = eb.maxLife = 0.11f;
            } else {
                const float travel = hitPlayer >= 0 ? tHit : eRange;
                eb.hasImpact = hitPlayer >= 0;
                eb.impactPosition = VecAdd(muzzleWorld, VecScale(dirWorld, travel));
                eb.damage = eHullDmg * 0.4f;
                eb.shieldDamage = eShieldDmg * 0.4f;
                eb.life = eb.maxLife = std::max(0.02f, travel / std::max(1.0f, eb.speed));
            }
            rt.bolts.push_back(eb);
        }
    }

    for (ShipBolt &b : rt.bolts) {
        if (b.beam) {
            b.life -= dt;
            continue;
        }
        b.position = VecAdd(b.position, VecScale(b.direction, b.speed * dt));
        b.life -= dt;
        if (b.life <= 0.0f && b.fromEnemy && b.hasImpact) {
            ApplyShipDamage(rt, world.spaceship.stats, b.damage, b.shieldDamage > 0.0f ? b.shieldDamage : b.damage,
                            kSubShield);
            spawnImpact(b.impactPosition, b.r, b.g, b.b, 2.2f, 0.30f);
        } else if (b.life <= 0.0f && !b.fromEnemy && (b.targetIndex >= 0 || b.enemyIndex >= 0)) {
            const Vec3 impactPos = b.hasImpact ? b.impactPosition : b.position;
            applyPlayerShotHit(b.targetIndex, b.enemyIndex, impactPos, b.damage,
                               b.shieldDamage > 0.0f ? b.shieldDamage : b.damage, b);
        }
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


ShipControlAction ClassifyShipControlKey(const ShipRuntime &rt, char key, bool seatNear)
{
    switch (key) {
    case 'v': return rt.piloting ? ShipControlAction::ToggleCamera : ShipControlAction::None;
    case 'c': return ShipControlAction::ToggleSeat;
    case 'e': return (!rt.piloting && seatNear) ? ShipControlAction::ToggleSeat : ShipControlAction::None;
    case 'x': return rt.piloting ? ShipControlAction::ToggleDampeners : ShipControlAction::None;
    case 'g': return rt.piloting ? ShipControlAction::QueueMissile : ShipControlAction::None;
    case 'j': return rt.piloting ? ShipControlAction::GravJump : ShipControlAction::None;
    case 't': return rt.piloting ? ShipControlAction::CycleTarget : ShipControlAction::None;
    case 'y': return rt.piloting ? ShipControlAction::CycleSubsystem : ShipControlAction::None;
    case 'r': return ShipControlAction::DockOrBoard;
    case 'u': return ShipControlAction::Undock;
    case 'l': return rt.piloting ? ShipControlAction::LandOrTakeoff : ShipControlAction::None;
    default: return ShipControlAction::None;
    }
}

void ApplyShipControlAction(ShipRuntime &rt, ShipControlAction action, int &shipFireMask)
{
    switch (action) {
    case ShipControlAction::ToggleCamera:
        if (rt.piloting) rt.thirdPerson = !rt.thirdPerson;
        break;
    case ShipControlAction::ToggleDampeners:
        if (rt.piloting) rt.dampeners = !rt.dampeners;
        break;
    case ShipControlAction::QueueMissile:
        if (rt.piloting) shipFireMask |= 4;
        break;
    case ShipControlAction::CycleTarget:
        if (!rt.enemies.empty()) {
            const int n = static_cast<int>(rt.enemies.size());
            for (int step = 1; step <= n; ++step) {
                const int cand = (std::max(-1, rt.lockedEnemyIndex) + step) % n;
                if (rt.enemies[static_cast<size_t>(cand)].alive) {
                    rt.lockedEnemyIndex = cand;
                    break;
                }
            }
        }
        break;
    case ShipControlAction::CycleSubsystem: {
        static const int kOrder[5] = {-1, kSubShield, kSubEngine, kSubWeapon0, kSubReactor};
        int idx = 0;
        for (int i = 0; i < 5; ++i) {
            if (kOrder[i] == rt.targetedSubsystem) {
                idx = i;
                break;
            }
        }
        rt.targetedSubsystem = kOrder[(idx + 1) % 5];
        break;
    }
    case ShipControlAction::DockOrBoard:
    case ShipControlAction::Undock:
    case ShipControlAction::LandOrTakeoff:
    case ShipControlAction::GravJump:
    case ShipControlAction::ToggleSeat:
    case ShipControlAction::None:
        break;
    }
}

float StarSystemDistanceLy(const StarMapSystem &a, const StarMapSystem &b)
{
    if (!a.hasPosition || !b.hasPosition)
        return 0.0f;
    const float dx = b.parsecPosition[0] - a.parsecPosition[0];
    const float dy = b.parsecPosition[1] - a.parsecPosition[1];
    const float dz = b.parsecPosition[2] - a.parsecPosition[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz) * kLightYearsPerParsec;
}

float MaxGravJumpRangeLy(const SpaceshipStats &stats, int grvPips)
{
    if (grvPips <= 0 || stats.gravJumpThrust <= 0.0f)
        return 0.0f;
    const float mass = std::max(100.0f, stats.mass);
    const int cappedPips = std::min(grvPips, std::max(1, static_cast<int>(std::lround(stats.gravJumpMaxPower))));
    const float pipFactor = 0.72f + 0.08f * float(cappedPips);
    const float thrustRatio = (stats.gravJumpThrust * 650.0f) / mass;
    return std::clamp(thrustRatio * pipFactor, 12.0f, 36.0f);
}

float GravJumpFuelCost(float distanceLy)
{
    return std::max(0.0f, distanceLy) * kGravJumpFuelPerLy;
}

float GravJumpSpoolDuration(int grvPips)
{
    if (grvPips <= 0)
        return 0.0f;
    return std::clamp(5.2f - 0.5f * float(grvPips), 1.0f, 6.0f);
}

GravJumpPlan EvaluateGravJump(const StarMap &map, int currentSystemIndex, int targetSystemIndex,
                              const SpaceshipStats &stats, float currentFuel, int grvPips)
{
    GravJumpPlan plan;
    plan.maxRangeLy = MaxGravJumpRangeLy(stats, grvPips);
    plan.spoolSeconds = GravJumpSpoolDuration(grvPips);
    if (targetSystemIndex < 0 || static_cast<size_t>(targetSystemIndex) >= map.systems.size()) {
        plan.reason = "No destination system selected";
        return plan;
    }
    if (currentSystemIndex < 0 || static_cast<size_t>(currentSystemIndex) >= map.systems.size()) {
        plan.reason = "Current star system unknown";
        return plan;
    }
    if (targetSystemIndex == currentSystemIndex) {
        plan.reason = "Already in target system";
        return plan;
    }
    const StarMapSystem &src = map.systems[static_cast<size_t>(currentSystemIndex)];
    const StarMapSystem &dst = map.systems[static_cast<size_t>(targetSystemIndex)];
    plan.distanceLy = StarSystemDistanceLy(src, dst);
    plan.fuelCost = GravJumpFuelCost(plan.distanceLy);
    if (grvPips <= 0 || stats.gravJumpThrust <= 0.0f) {
        plan.reason = "Grav Drive unpowered (need >= 1 GRV pip)";
        return plan;
    }
    if (plan.distanceLy > plan.maxRangeLy + 1e-4f) {
        plan.reason = "Out of Grav Drive range";
        return plan;
    }
    if (currentFuel + 1e-4f < plan.fuelCost) {
        plan.reason = "Insufficient He-3 fuel";
        return plan;
    }
    plan.canJump = true;
    return plan;
}

void ApplySystemOrbitVisuals(ShipRuntime &rt, const StarMap &map, int systemIndex, int planetIndex)
{
    if (systemIndex < 0 || static_cast<size_t>(systemIndex) >= map.systems.size())
        return;
    const StarMapSystem &sys = map.systems[static_cast<size_t>(systemIndex)];
    rt.currentSystemIndex = systemIndex;
    rt.currentSystemName = sys.name;
    if (sys.hasSunColor) {
        rt.spaceSunColor = {std::clamp(sys.sunColor[0] * 1.25f, 0.2f, 2.0f),
                            std::clamp(sys.sunColor[1] * 1.25f, 0.2f, 2.0f),
                            std::clamp(sys.sunColor[2] * 1.25f, 0.2f, 2.0f)};
    } else {
        const float r = float(sys.color & 0xffu) / 255.0f;
        const float g = float((sys.color >> 8) & 0xffu) / 255.0f;
        const float b = float((sys.color >> 16) & 0xffu) / 255.0f;
        rt.spaceSunColor = {std::max(0.25f, r * 1.2f), std::max(0.25f, g * 1.2f), std::max(0.25f, b * 1.2f)};
    }

    if (!sys.planets.empty()) {
        const int clampedPlanet =
            std::clamp(planetIndex, 0, static_cast<int>(sys.planets.size()) - 1);
        rt.currentPlanetIndex = clampedPlanet;
        const StarMapPlanet &pl = sys.planets[static_cast<size_t>(clampedPlanet)];
        rt.currentPlanetName = pl.name;
        const std::string t = LowerAscii(pl.type);
        if (t.find("gas") != std::string::npos) {
            rt.spacePlanetColor = {0.66f, 0.54f, 0.40f};
            rt.spacePlanetRadius = 0.16f;
        } else if (t.find("ice") != std::string::npos) {
            rt.spacePlanetColor = {0.48f, 0.68f, 0.86f};
            rt.spacePlanetRadius = 0.14f;
        } else if (t.find("barren") != std::string::npos) {
            rt.spacePlanetColor = {0.42f, 0.40f, 0.38f};
            rt.spacePlanetRadius = 0.09f;
        } else if (t.find("asteroid") != std::string::npos) {
            rt.spacePlanetColor = {0.34f, 0.32f, 0.30f};
            rt.spacePlanetRadius = 0.06f;
        } else {
            // Temperate/rocky world (e.g. Jemison / Earth / Akila).
            rt.spacePlanetColor = {0.32f, 0.46f, 0.62f};
            rt.spacePlanetRadius = 0.12f;
        }
    } else {
        rt.currentPlanetIndex = 0;
        rt.currentPlanetName = sys.name;
        rt.spacePlanetRadius = 0.0f;
    }
}

bool StartGravJump(ShipRuntime &rt, const StarMap &map, int targetSystemIndex, int targetPlanetIndex,
                   const SpaceshipStats &stats, int grvPips, std::string *outReason)
{
    if (rt.gravJumping) {
        if (outReason) *outReason = "Grav Jump already spooling";
        return false;
    }
    const GravJumpPlan plan =
        EvaluateGravJump(map, rt.currentSystemIndex, targetSystemIndex, stats, rt.remainingFuel, grvPips);
    if (!plan.canJump) {
        if (outReason) *outReason = plan.reason;
        return false;
    }
    rt.gravJumping = true;
    rt.gravTargetSystem = targetSystemIndex;
    rt.gravTargetPlanet = targetPlanetIndex;
    rt.gravSpoolElapsed = 0.0f;
    rt.gravSpoolDuration = plan.spoolSeconds;
    if (outReason) outReason->clear();
    return true;
}

bool StepGravJump(ShipRuntime &rt, const StarMap &map, float dt, std::string *outArrivedSystem)
{
    bool arrived = false;
    if (rt.gravFlashTimer > 0.0f)
        rt.gravFlashTimer = std::max(0.0f, rt.gravFlashTimer - std::max(0.0f, dt));

    if (rt.gravJumping) {
        rt.gravSpoolElapsed += std::max(0.0f, dt);
        const float frac = rt.gravSpoolDuration > 1e-4f
                               ? std::clamp(rt.gravSpoolElapsed / rt.gravSpoolDuration, 0.0f, 1.0f)
                               : 1.0f;
        // Ramp star streaks smoothly in final 40% of spool.
        rt.gravWarpEffect = std::clamp((frac - 0.55f) / 0.45f, 0.0f, 1.0f) * 0.65f;
        if (rt.gravSpoolElapsed >= rt.gravSpoolDuration) {
            if (rt.currentSystemIndex >= 0 &&
                static_cast<size_t>(rt.currentSystemIndex) < map.systems.size() &&
                rt.gravTargetSystem >= 0 &&
                static_cast<size_t>(rt.gravTargetSystem) < map.systems.size()) {
                const float ly = StarSystemDistanceLy(map.systems[static_cast<size_t>(rt.currentSystemIndex)],
                                                      map.systems[static_cast<size_t>(rt.gravTargetSystem)]);
                rt.remainingFuel = std::max(0.0f, rt.remainingFuel - GravJumpFuelCost(ly));
            }
            ApplySystemOrbitVisuals(rt, map, rt.gravTargetSystem, rt.gravTargetPlanet);
            ++rt.gravJumpCount;
            rt.gravJumping = false;
            rt.gravSpoolElapsed = 0.0f;
            rt.gravFlashTimer = 0.85f;
            rt.gravWarpEffect = 1.0f;
            arrived = true;
            if (outArrivedSystem != nullptr)
                *outArrivedSystem = rt.currentSystemName;
        }
    } else if (rt.gravFlashTimer > 0.0f) {
        rt.gravWarpEffect = std::clamp(rt.gravFlashTimer / 0.85f, 0.0f, 1.0f);
    } else {
        rt.gravWarpEffect = 0.0f;
    }
    return arrived;
}

int ResolveShipHoldFireMask(int queuedMask, bool leftMouse, bool rightMouse, bool uiCaptureMouse)
{
    int mask = queuedMask;
    if (!uiCaptureMouse) {
        if (leftMouse) mask |= 1;
        if (rightMouse) mask |= 2;
    }
    return mask;
}

int AllocatedPowerPips(const ShipPowerState &power)
{
    int sum = 0;
    for (int i = 0; i < kShipSubsystemPowerCount; ++i)
        sum += std::max(0, power.pips[i]);
    return sum;
}

int EffectiveReactorCapacity(const ShipPowerState &power, const ShipSubsystemHealth &subHealth)
{
    const float maxHp = subHealth.maxHealth[kSubReactor];
    if (maxHp <= 0.0f)
        return std::max(0, power.reactorCapacity);
    const float ratio = std::clamp(subHealth.health[kSubReactor] / maxHp, 0.0f, 1.0f);
    if (ratio <= 0.0f)
        return 0;
    return std::clamp(static_cast<int>(std::ceil(float(power.reactorCapacity) * ratio)), 1,
                      std::max(1, power.reactorCapacity));
}

int EffectiveSubsystemMaxPips(const ShipPowerState &power, const ShipSubsystemHealth &subHealth, int slot)
{
    if (slot < 0 || slot >= kShipSubsystemPowerCount)
        return 0;
    const int baseMax = std::max(0, power.maxPips[slot]);
    const float maxHp = subHealth.maxHealth[slot];
    if (maxHp <= 0.0f)
        return baseMax;
    const float ratio = std::clamp(subHealth.health[slot] / maxHp, 0.0f, 1.0f);
    if (ratio <= 0.0f)
        return 0;
    return std::clamp(static_cast<int>(std::ceil(float(baseMax) * ratio)), 1, baseMax);
}

int AvailablePowerPips(const ShipPowerState &power, const ShipSubsystemHealth &subHealth)
{
    return std::max(0, EffectiveReactorCapacity(power, subHealth) - AllocatedPowerPips(power));
}

void ReclaimExcessPowerPips(ShipPowerState &power, const ShipSubsystemHealth &subHealth)
{
    for (int i = 0; i < kShipSubsystemPowerCount; ++i)
        power.pips[i] = std::clamp(power.pips[i], 0, EffectiveSubsystemMaxPips(power, subHealth, i));
    const int cap = EffectiveReactorCapacity(power, subHealth);
    static const int kTrimOrder[kShipSubsystemPowerCount] = {kSubGravDrive, kSubWeapon2, kSubWeapon1,
                                                             kSubWeapon0,   kSubShield,  kSubEngine};
    while (AllocatedPowerPips(power) > cap) {
        bool trimmed = false;
        for (int idx : kTrimOrder) {
            if (power.pips[idx] > 0) {
                --power.pips[idx];
                trimmed = true;
                break;
            }
        }
        if (!trimmed)
            break;
    }
}

bool AdjustSubsystemPower(ShipPowerState &power, const ShipSubsystemHealth &subHealth, int slot, int delta)
{
    if (slot < 0 || slot >= kShipSubsystemPowerCount || delta == 0)
        return false;
    bool changed = false;
    const int steps = std::abs(delta);
    for (int s = 0; s < steps; ++s) {
        if (delta > 0) {
            if (power.pips[slot] < EffectiveSubsystemMaxPips(power, subHealth, slot) &&
                AvailablePowerPips(power, subHealth) > 0) {
                ++power.pips[slot];
                changed = true;
            } else {
                break;
            }
        } else {
            if (power.pips[slot] > 0) {
                --power.pips[slot];
                changed = true;
            } else {
                break;
            }
        }
    }
    return changed;
}

void InitializeShipPower(const SpaceshipStats &stats, ShipPowerState &power, ShipSubsystemHealth &subHealth)
{
    power.reactorCapacity =
        stats.reactorPower > 0.0f ? static_cast<int>(std::lround(stats.reactorPower)) : 14;
    power.maxPips[kSubWeapon0] = std::max(1, static_cast<int>(std::lround(stats.weaponMaxPower[0])));
    power.maxPips[kSubWeapon1] = std::max(1, static_cast<int>(std::lround(stats.weaponMaxPower[1])));
    power.maxPips[kSubWeapon2] = std::max(1, static_cast<int>(std::lround(stats.weaponMaxPower[2])));
    power.maxPips[kSubEngine] =
        stats.engineMaxPower > 0.0f ? static_cast<int>(std::lround(stats.engineMaxPower)) : 6;
    power.maxPips[kSubShield] =
        stats.shieldMaxPower > 0.0f ? static_cast<int>(std::lround(stats.shieldMaxPower)) : 3;
    power.maxPips[kSubGravDrive] =
        stats.gravJumpMaxPower > 0.0f ? static_cast<int>(std::lround(stats.gravJumpMaxPower)) : 8;

    auto setHp = [&](int idx, float v, float fallback) {
        const float m = v > 0.0f ? v : fallback;
        subHealth.maxHealth[idx] = m;
        subHealth.health[idx] = m;
    };
    setHp(kSubWeapon0, stats.weaponSystemHealth[0], 50.0f);
    setHp(kSubWeapon1, stats.weaponSystemHealth[1], 50.0f);
    setHp(kSubWeapon2, stats.weaponSystemHealth[2], 50.0f);
    setHp(kSubEngine, stats.engineSystemHealth, 100.0f);
    setHp(kSubShield, stats.shieldSystemHealth, 50.0f);
    setHp(kSubGravDrive, stats.gravDriveSystemHealth, 50.0f);
    setHp(kSubReactor, stats.reactorSystemHealth, 50.0f);

    for (int i = 0; i < kShipSubsystemPowerCount; ++i)
        power.pips[i] = 0;
    const int desired[kShipSubsystemPowerCount] = {2, 1, 1, 3, 3, 4};
    const int fillOrder[kShipSubsystemPowerCount] = {kSubShield,  kSubEngine,  kSubGravDrive,
                                                     kSubWeapon0, kSubWeapon1, kSubWeapon2};
    for (int idx : fillOrder) {
        AdjustSubsystemPower(power, subHealth, idx, desired[idx]);
    }
    // Distribute any leftover capacity (for higher-reactor ships) across weapons then engines.
    static const int kTopUp[kShipSubsystemPowerCount] = {kSubWeapon0, kSubWeapon1, kSubWeapon2,
                                                         kSubEngine,  kSubShield,  kSubGravDrive};
    for (int idx : kTopUp) {
        if (AvailablePowerPips(power, subHealth) <= 0)
            break;
        AdjustSubsystemPower(power, subHealth, idx, power.maxPips[idx]);
    }
}

bool ApplyShipVitalsDamage(float &hull, float &shield, float &shieldRegenDelay, ShipPowerState &power,
                           ShipSubsystemHealth &subsystems, bool &destroyed, const SpaceshipStats &stats,
                           float hullDamage, float shieldDamage, int targetSubsystem)
{
    const float hDmg = std::max(0.0f, hullDamage);
    const float sDmg = std::max(0.0f, shieldDamage);
    if (hDmg <= 0.0f && sDmg <= 0.0f)
        return destroyed;
    float overflowHull = hDmg;
    if (shield > 0.0f) {
        const float shieldHit = sDmg > 0.0f ? sDmg : hDmg;
        const float absorbed = std::min(shield, shieldHit);
        shield = std::max(0.0f, shield - absorbed);
        const float overflowFrac = shieldHit > 1e-5f ? std::max(0.0f, (shieldHit - absorbed) / shieldHit) : 0.0f;
        overflowHull = hDmg * overflowFrac;
        shieldRegenDelay = shield > 0.0f ? kShieldRegenDelayDamagedSec : kShieldRegenDelayDestroyedSec;
    } else {
        shieldRegenDelay = std::max(shieldRegenDelay, kShieldRegenDelayDestroyedSec);
    }

    if (overflowHull > 0.0f) {
        hull = std::max(0.0f, hull - overflowHull);
        if (targetSubsystem >= 0 && targetSubsystem < kShipSubsystemHealthCount) {
            subsystems.health[targetSubsystem] =
                std::max(0.0f, subsystems.health[targetSubsystem] - overflowHull * 0.65f);
            ReclaimExcessPowerPips(power, subsystems);
        }
        if (hull <= 0.0f) {
            hull = 0.0f;
            destroyed = true;
        }
    }
    (void)stats;
    return destroyed;
}

void TickShipVitals(float &hull, float &shield, float &shieldRegenDelay, ShipPowerState &power,
                    ShipSubsystemHealth &subsystems, bool destroyed, const SpaceshipStats &stats, float dt,
                    bool inCombat)
{
    if (dt <= 0.0f || destroyed || hull <= 0.0f)
        return;
    ReclaimExcessPowerPips(power, subsystems);

    shieldRegenDelay = std::max(0.0f, shieldRegenDelay - dt);
    if (shieldRegenDelay <= 0.0f && stats.shieldCapacity > 0.0f && shield < stats.shieldCapacity &&
        subsystems.health[kSubShield] > 0.0f && power.pips[kSubShield] > 0) {
        const float rate = inCombat
                               ? (stats.shieldRegenRate > 0.0f ? stats.shieldRegenRate : 0.10f)
                               : (stats.shieldRegenRateNonCombat > 0.0f ? stats.shieldRegenRateNonCombat : 0.20f);
        const float powerFrac = float(power.pips[kSubShield]) / float(std::max(1, power.maxPips[kSubShield]));
        shield = std::min(stats.shieldCapacity, shield + stats.shieldCapacity * rate * powerFrac * dt);
    }

    const float repairRate = stats.repairRate > 0.0f ? stats.repairRate : 1.15f;
    for (int i = 0; i < kShipSubsystemHealthCount; ++i) {
        if (subsystems.health[i] < subsystems.maxHealth[i])
            subsystems.health[i] = std::min(subsystems.maxHealth[i], subsystems.health[i] + repairRate * dt);
    }
}

bool ApplyShipDamage(ShipRuntime &rt, const SpaceshipStats &stats, float hullDamage, float shieldDamage,
                     int targetSubsystem)
{
    if (hullDamage > 0.0f || shieldDamage > 0.0f)
        rt.inCombat = true;
    const bool dead = ApplyShipVitalsDamage(rt.hull, rt.shield, rt.shieldRegenDelay, rt.power, rt.subsystems,
                                            rt.destroyed, stats, hullDamage, shieldDamage, targetSubsystem);
    rt.gravPowerPips = rt.power.pips[kSubGravDrive];
    return dead;
}

void TickShipSystems(ShipRuntime &rt, const SpaceshipStats &stats, float dt, bool inCombat)
{
    TickShipVitals(rt.hull, rt.shield, rt.shieldRegenDelay, rt.power, rt.subsystems, rt.destroyed, stats, dt,
                   inCombat);
    rt.gravPowerPips = rt.power.pips[kSubGravDrive];
}

float EffectiveEngineThrustRatio(const ShipRuntime &rt)
{
    if (rt.subsystems.maxHealth[kSubEngine] > 0.0f && rt.subsystems.health[kSubEngine] <= 0.0f)
        return 0.0f;
    const float hpFrac = rt.subsystems.maxHealth[kSubEngine] > 0.0f
                             ? std::clamp(rt.subsystems.health[kSubEngine] / rt.subsystems.maxHealth[kSubEngine],
                                          0.0f, 1.0f)
                             : 1.0f;
    const float pFrac =
        float(rt.power.pips[kSubEngine]) / float(std::max(1, rt.power.maxPips[kSubEngine]));
    return std::clamp(pFrac * hpFrac, 0.0f, 1.0f);
}

float EffectiveWeaponCooldownRate(const ShipRuntime &rt, int group)
{
    if (group < 0 || group > 2)
        return 0.0f;
    if (rt.subsystems.maxHealth[group] > 0.0f && rt.subsystems.health[group] <= 0.0f)
        return 0.0f;
    if (rt.power.pips[group] <= 0)
        return 0.0f;
    const float pFrac = float(rt.power.pips[group]) / float(std::max(1, rt.power.maxPips[group]));
    return 0.35f + 0.65f * pFrac;
}

bool ClassifyShipPowerKey(char key, bool shiftHeld, int &outSlot, int &outDelta)
{
    if (key < '1' || key > '6')
        return false;
    outSlot = int(key - '1');
    outDelta = shiftHeld ? -1 : 1;
    return true;
}

void InitializeEnemyShipState(ShipEnemy &enemy, const AssembledSpaceship &blueprint, Vec3 position, Quat rotation)
{
    enemy = ShipEnemy{};
    enemy.blueprint = blueprint;
    enemy.label = !blueprint.fullName.empty() ? blueprint.fullName : blueprint.editorId;
    if (enemy.label.empty())
        enemy.label = "Hostile Vessel";
    enemy.flight.position = position;
    enemy.flight.rotation = QuatNormalizeQ(rotation);
    enemy.hull = blueprint.stats.hullHealth > 0.0f ? blueprint.stats.hullHealth : 400.0f;
    enemy.shield = blueprint.stats.shieldCapacity;
    InitializeShipPower(blueprint.stats, enemy.power, enemy.subsystems);
    float maxR = 12.0f;
    for (const SpaceshipModuleInfo &m : blueprint.modules)
        maxR = std::max(maxR, VLen(m.enginePosition) + 5.0f);
    enemy.radius = std::clamp(maxR, 14.0f, 38.0f);
    enemy.alive = true;
}

void ComputeEnemyShipAiInput(const ShipEnemy &enemy, Vec3 targetPos, Vec3 targetVel, float dt,
                             ShipFlightInput &outInput, int &outFireMask)
{
    (void)dt;
    outInput = ShipFlightInput{};
    outInput.dampeners = true;
    outFireMask = 0;
    if (!enemy.alive)
        return;

    const Vec3 rawTo = VecSub(targetPos, enemy.flight.position);
    const float rawDist = VLen(rawTo);
    if (rawDist <= 1e-4f)
        return;
    const float leadT = std::clamp(rawDist / 140.0f, 0.0f, 0.45f);
    const Vec3 aimPos = VecAdd(targetPos, VecScale(targetVel, leadT));
    const Vec3 toAim = VecSub(aimPos, enemy.flight.position);
    const float aimDist = std::max(1e-4f, VLen(toAim));
    const Vec3 dir{toAim.x / aimDist, toAim.y / aimDist, toAim.z / aimDist};

    const Vec3 fwd = RotateQ(enemy.flight.rotation, {0.0f, 0.0f, -1.0f});
    const Vec3 right = RotateQ(enemy.flight.rotation, {1.0f, 0.0f, 0.0f});
    const Vec3 up = RotateQ(enemy.flight.rotation, {0.0f, 1.0f, 0.0f});

    const float dotR = dir.x * right.x + dir.y * right.y + dir.z * right.z;
    const float dotU = dir.x * up.x + dir.y * up.y + dir.z * up.z;
    const float dotF = dir.x * fwd.x + dir.y * fwd.y + dir.z * fwd.z;
    const float turnGain = std::clamp(enemy.blueprint.aiTurnRateScale, 0.5f, 2.0f);
    outInput.yaw = std::clamp(-dotR * 2.2f * turnGain, -1.0f, 1.0f);
    outInput.pitch = std::clamp(dotU * 2.2f * turnGain, -1.0f, 1.0f);

    // Map CSSD [min, opt, max] into orbital dogfight engagement distances.
    const float minDist = std::clamp(enemy.blueprint.aiEngageMinRange * 0.10f, 45.0f, 80.0f);
    const float optDist = std::clamp(enemy.blueprint.aiEngageOptRange * 0.055f, 75.0f, 150.0f);
    if (rawDist > optDist) {
        outInput.forward = 0.95f;
        outInput.boost = rawDist > optDist * 1.45f;
        outInput.strafe = enemy.strafeSign * 0.25f;
    } else if (rawDist < minDist) {
        outInput.forward = -0.55f;
        outInput.strafe = enemy.strafeSign * 0.90f;
    } else {
        outInput.forward = 0.35f;
        outInput.strafe = enemy.strafeSign * 0.75f;
    }

    if (dotF > 0.85f && rawDist < 320.0f && enemy.blueprint.aiAggression < 255u) {
        for (int g = 0; g < 3; ++g) {
            if (enemy.blueprint.weapons[g].moduleFormId != 0u || enemy.blueprint.weapons[g].linkedWeaponFormId != 0u) {
                if ((enemy.fireGroupCycle == g) || g < 2)
                    outFireMask |= (1 << g);
            }
        }
    }
}

bool ApplyEnemyShipDamage(ShipEnemy &enemy, float hullDamage, float shieldDamage, int targetSubsystem)
{
    bool dead = !enemy.alive;
    ApplyShipVitalsDamage(enemy.hull, enemy.shield, enemy.shieldRegenDelay, enemy.power, enemy.subsystems, dead,
                          enemy.blueprint.stats, hullDamage, shieldDamage, targetSubsystem);
    if (dead)
        enemy.alive = false;
    if (enemy.subsystems.maxHealth[kSubEngine] > 0.0f && enemy.subsystems.health[kSubEngine] <= 0.0f)
        enemy.enginesDisabled = true;
    return !enemy.alive;
}

Vec3 ResolveShipDockerLocal(const EsmPlugin &esm, const AssembledSpaceship &ship)
{
    for (const SpaceshipModuleInfo &m : ship.modules) {
        if (m.exteriorCell == 0u)
            continue;
        const EsmCell *cell = esm.FindCellByFormId(m.exteriorCell);
        if (cell == nullptr)
            continue;
        const Vec3 modPos =
            GameToEnginePoint(m.placement.position[0], m.placement.position[1], m.placement.position[2]);
        const Quat modRot =
            EngineQuatFromEuler({m.placement.rotation[0], m.placement.rotation[1], m.placement.rotation[2]});
        for (const EsmRef &r : cell->refs) {
            if (r.baseFormId == 0x00133678u || r.baseFormId == 0x000140d3u || r.baseFormId == 0x00315fd2u) {
                const Vec3 local = RotateQ(modRot, GameToEnginePoint(r.position.x, r.position.y, r.position.z));
                return VecAdd(modPos, local);
            }
            const EsmObject *base = esm.FindObject(r.baseFormId);
            if (base != nullptr && LowerAscii(base->editorId).find("shipdocking") != std::string::npos) {
                const Vec3 local = RotateQ(modRot, GameToEnginePoint(r.position.x, r.position.y, r.position.z));
                return VecAdd(modPos, local);
            }
        }
    }
    return {0.0f, 3.5f, 0.0f};
}

bool ResolveDockingStation(const EsmPlugin &esm, uint32_t gbfmFormId, DockingStationInfo &out)
{
    out = DockingStationInfo{};
    const EsmObject *tpl = esm.FindObject(gbfmFormId);
    if (tpl == nullptr || tpl->type != "GBFM" || !tpl->spaceship.present)
        return false;
    out.gbfmFormId = gbfmFormId;
    out.name = !tpl->fullName.empty() ? tpl->fullName : tpl->editorId;

    auto resolveCellLink = [&](uint32_t kw, uint32_t form) {
        const EsmObject *obj = esm.FindObject(form);
        uint32_t cid = 0u;
        if (obj != nullptr && obj->type == "PKIN" && obj->packIn.present)
            cid = obj->packIn.cellFormId;
        else if (esm.FindCellByFormId(form) != nullptr)
            cid = form;
        if (cid == 0u)
            return;
        if (kw == 0x0000662fu && out.exteriorCellFormId == 0u)
            out.exteriorCellFormId = cid;
        else if (kw == 0x000055e9u && out.interiorCellFormId == 0u)
            out.interiorCellFormId = cid;
    };
    if (!tpl->spaceship.flSequence.empty()) {
        bool haveKw = false;
        uint32_t kw = 0;
        for (const auto &ev : tpl->spaceship.flSequence) {
            if (ev.first == 0u) {
                kw = ev.second;
                haveKw = true;
            } else if (haveKw) {
                resolveCellLink(kw, ev.second);
                haveKw = false;
            }
        }
    } else {
        const size_t pairs = std::min(tpl->spaceship.flkw.size(), tpl->spaceship.flfm.size());
        for (size_t k = 0; k < pairs; ++k)
            resolveCellLink(tpl->spaceship.flkw[k], tpl->spaceship.flfm[k]);
    }

    if (out.exteriorCellFormId != 0u) {
        if (const EsmCell *extCell = esm.FindCellByFormId(out.exteriorCellFormId)) {
            for (const EsmRef &r : extCell->refs) {
                if (r.baseFormId == 0x00133678u || r.baseFormId == 0x000140d3u || r.baseFormId == 0x00315fd2u) {
                    out.dockerLocal = GameToEnginePoint(r.position.x, r.position.y, r.position.z);
                    break;
                }
                const EsmObject *base = esm.FindObject(r.baseFormId);
                if (base != nullptr && LowerAscii(base->editorId).find("shipdocking") != std::string::npos) {
                    out.dockerLocal = GameToEnginePoint(r.position.x, r.position.y, r.position.z);
                    break;
                }
            }
        }
    }
    if (out.interiorCellFormId != 0u) {
        if (const EsmCell *intCell = esm.FindCellByFormId(out.interiorCellFormId)) {
            bool foundPrimary = false;
            for (const EsmRef &r : intCell->refs) {
                if (r.formId == 0x00214003u) { // StationTheDen primary docking arrival marker
                    out.interiorSpawnLocal = GameToEnginePoint(r.position.x, r.position.y, r.position.z);
                    foundPrimary = true;
                    break;
                }
                const EsmObject *base = esm.FindObject(r.baseFormId);
                if (!foundPrimary && base != nullptr && LowerAscii(base->editorId) == "xmarkerheading") {
                    out.interiorSpawnLocal = GameToEnginePoint(r.position.x, r.position.y, r.position.z);
                    foundPrimary = true;
                }
            }
        }
    }
    out.valid = (out.exteriorCellFormId != 0u || out.interiorCellFormId != 0u);
    return out.valid;
}

Vec3 DockingTargetWorldDocker(const DockingTarget &target)
{
    return VecAdd(target.position, RotateQ(target.rotation, target.dockerLocal));
}

Vec3 ShipWorldDocker(const ShipRuntime &rt)
{
    return VecAdd(rt.flight.position, RotateQ(rt.flight.rotation, rt.dockerLocal));
}

bool CanDockWithTarget(const ShipRuntime &rt, const DockingTarget &target, float maxRangeMeters,
                       std::string *outReason)
{
    if (!rt.piloting) {
        if (outReason) *outReason = "Must be seated at pilot controls";
        return false;
    }
    if (rt.docked) {
        if (outReason) *outReason = "Already docked";
        return false;
    }
    const bool allowBoard =
        target.boardable || (target.enemyIndex >= 0 && static_cast<size_t>(target.enemyIndex) < rt.enemies.size() &&
                             rt.enemies[static_cast<size_t>(target.enemyIndex)].enginesDisabled);
    if (!allowBoard) {
        if (outReason) *outReason = "Disable enemy engines before docking";
        return false;
    }
    const Vec3 a = ShipWorldDocker(rt);
    const Vec3 b = DockingTargetWorldDocker(target);
    const float dist = VLen(VecSub(b, a));
    if (dist > maxRangeMeters) {
        if (outReason) *outReason = "Too far to dock (move within 180 m)";
        return false;
    }
    if (outReason) outReason->clear();
    return true;
}

int FindNearestDockingTarget(const ShipRuntime &rt, float maxRangeMeters)
{
    int best = -1;
    float bestDist = maxRangeMeters;
    const Vec3 sd = ShipWorldDocker(rt);
    for (size_t i = 0; i < rt.dockingTargets.size(); ++i) {
        const DockingTarget &dt = rt.dockingTargets[i];
        std::string ignored;
        if (!CanDockWithTarget(rt, dt, maxRangeMeters, &ignored))
            continue;
        const float d = VLen(VecSub(DockingTargetWorldDocker(dt), sd));
        if (d <= bestDist) {
            bestDist = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

bool DockShipToTarget(GameWorld &world, int targetIndex, std::string *outReason)
{
    ShipRuntime &rt = world.shipRuntime;
    if (targetIndex < 0 || static_cast<size_t>(targetIndex) >= rt.dockingTargets.size()) {
        if (outReason) *outReason = "No docking target available";
        return false;
    }
    const DockingTarget &dt = rt.dockingTargets[static_cast<size_t>(targetIndex)];
    if (!CanDockWithTarget(rt, dt, 180.0f, outReason))
        return false;
    const Vec3 targetDocker = DockingTargetWorldDocker(dt);
    const Quat shipRot = QuatNormalizeQ(world.physics.GetRotation(rt.body));
    const Vec3 shipDockerOffset = RotateQ(shipRot, rt.dockerLocal);
    // Align ship docker slightly below/against station docking collar with zeroed drift.
    const Vec3 alignedShipPos = VecSub(VecSub(targetDocker, shipDockerOffset), Vec3{0.0f, 1.2f, 0.0f});
    rt.flight.velocity = {};
    rt.flight.angularVelocity = {};
    world.physics.SetBodyPosition(rt.body, alignedShipPos);
    world.physics.MoveKinematic(rt.body, {}, {});
    if (dt.body.IsValid())
        world.physics.AttachToParent(rt.body, dt.body,
                                     VecSub(alignedShipPos, dt.position), Quat{});
    rt.docked = true;
    rt.dockedTargetIndex = targetIndex;
    rt.dockedTargetName = dt.name;
    rt.dockedInteriorCellId = dt.interiorCellFormId;
    rt.dockedTargetGbfmId = dt.gbfmFormId;
    rt.dockedInteriorSpawn = dt.interiorSpawn;
    rt.dockedTargetIsStation = dt.isStation;
    SyncShipRuntime(world);
    if (outReason) outReason->clear();
    return true;
}

bool UndockShip(GameWorld &world)
{
    ShipRuntime &rt = world.shipRuntime;
    if (!rt.docked)
        return false;
    if (rt.body.IsValid()) {
        world.physics.DetachFromParent(rt.body);
        const Vec3 curPos = world.physics.GetPosition(rt.body);
        world.physics.SetBodyPosition(rt.body, VecAdd(curPos, Vec3{0.0f, -4.5f, 8.0f}));
        world.physics.MoveKinematic(rt.body, {}, {});
    }
    rt.docked = false;
    rt.dockedTargetIndex = -1;
    rt.dockedTargetName.clear();
    rt.dockedInteriorCellId = 0u;
    rt.dockedTargetGbfmId = 0u;
    SyncShipRuntime(world);
    return true;
}

float PlanetGravityMps2(float earthGravityG)
{
    const float clampedG = std::clamp(earthGravityG > 0.0f ? earthGravityG : 1.0f, 0.02f, 10.0f);
    return PhysicsWorld::DefaultGravity * clampedG;
}

PlanetLandingInfo ResolvePlanetLandingSite(const EsmPlugin &esm, const StarMapPlanet &planet)
{
    PlanetLandingInfo out;
    out.planetName = planet.name;
    out.surfaceGravityG = planet.surfaceGravityG > 0.0f ? planet.surfaceGravityG : 1.0f;
    out.gravityMps2 = PlanetGravityMps2(out.surfaceGravityG);
    const std::string tLow = LowerAscii(planet.type);
    if (tLow.find("gas") != std::string::npos) {
        out.isGasGiant = true;
        out.reason = "Gas Giant: no solid landing surface";
        return out;
    }

    std::vector<uint32_t> candidates = planet.landingWorldspaceFormIds;
    if (candidates.empty() && planet.landingWorldspaceFormId != 0u)
        candidates.push_back(planet.landingWorldspaceFormId);

    const EsmCell *bestCell = nullptr;
    for (uint32_t wrld : candidates) {
        if (wrld == 0u)
            continue;
        for (const EsmCell &c : esm.cells) {
            if (c.worldspaceFormId != wrld || c.isWorldspacePersistent || c.IsInterior() || c.refs.empty())
                continue;
            const std::string ed = LowerAscii(c.editorId);
            if (ed.find("spaceport") != std::string::npos) {
                bestCell = &c;
                out.worldspaceFormId = wrld;
                break;
            }
            if (bestCell == nullptr) {
                bestCell = &c;
                out.worldspaceFormId = wrld;
            }
        }
        if (bestCell != nullptr && LowerAscii(bestCell->editorId).find("spaceport") != std::string::npos)
            break;
    }
    if (bestCell != nullptr) {
        out.canLand = true;
        out.cellFormId = bestCell->formId;
        out.cellEditorId = bestCell->editorId;
    } else {
        out.reason = "No surveyed landing worldspace in PNDT CNAM";
    }
    return out;
}

float ApplyPlanetGravity(PhysicsWorld &physics, const StarMapPlanet &planet)
{
    const float g = PlanetGravityMps2(planet.surfaceGravityG);
    physics.SetGravity(g);
    return g;
}

} // namespace openck
