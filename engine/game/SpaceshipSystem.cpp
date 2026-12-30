#include "game/SpaceshipSystem.hpp"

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

} // namespace openck
