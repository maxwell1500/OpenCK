// OpenCK v3.0: zero-Qt TES3 (Morrowind) and TES4 / Skyrim SE .esm reader.
// Decodes STAT/NPC_/DOOR/CONT/WEAP/ARMO/ALCH/AMMO objects, CELL and placed refs
// (EDID, MODL, DATA, NAME, FULL, XTEL; TES3 NAME/FNAM/MODL, FRMR, XSCL, DODT/DNAM).
#pragma once

#include "PhysicsWorld.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

struct EsmObject {
    uint32_t formId = 0;
    std::string type; // STAT, NPC_, DOOR, CONT, WEAP, ARMO, ALCH, AMMO
    std::string editorId;
    std::string fullName;
    std::string modelPath;
};

struct EsmRef {
    uint32_t formId = 0;
    uint32_t baseFormId = 0;
    std::string editorId;
    std::string baseEditorId; // TES3 NAME base object editor id
    Vec3 position{}; // game units (cm), Z-up
    Vec3 rotation{}; // radians
    float scale = 1.0f; // TES3 XSCL
    bool hasXtel = false;
    uint32_t xtelDoorRef = 0; // TES4 XTEL target door form id
    std::string xtelCellEditorId; // TES3 DNAM destination cell editor id
    Vec3 xtelPosition{};
    Vec3 xtelRotation{};
};

struct EsmCell {
    uint32_t formId = 0;
    std::string editorId;
    std::string fullName;
    uint8_t flags = 0;
    int32_t gridX = 0; // TES3 exterior grid X
    int32_t gridY = 0; // TES3 exterior grid Y
    std::vector<EsmRef> refs;
    bool IsInterior() const { return (flags & 0x01u) != 0; }
};

struct EsmPlugin {
    std::vector<EsmObject> objects;
    std::vector<EsmCell> cells;
    std::unordered_map<uint32_t, size_t> objectIndex;

    const EsmObject *FindObject(uint32_t formId) const;
    const EsmCell *FindCell(const std::string &editorId) const;
};

class EsmReader {
public:
    static bool LoadFile(const std::string &path, EsmPlugin &out, std::string &error);
    static bool Parse(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error);
};

} // namespace openck
