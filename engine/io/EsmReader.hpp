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
    std::string type; // STAT, NPC_, DOOR, CONT, WEAP, ARMO, ALCH, AMMO, ...
    std::string editorId;
    std::string fullName;
    std::string modelPath;
    std::string raceEditorId; // TES3 RNAM (NPC_ race)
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

struct EsmPlugin;

// TES3 LAND record: 65x65 heightmap (game units), int8 normals, optional RGB colors and 16x16 VTEX tiles.
struct EsmLandData {
    static constexpr int kSize = 65;
    static constexpr size_t kNumVerts = 65u * 65u;
    static constexpr int kTextureSize = 16;
    static constexpr size_t kNumTextures = 16u * 16u;
    int32_t gridX = 0;
    int32_t gridY = 0;
    uint32_t flags = 0;
    bool hasHeights = false;
    bool hasNormals = false;
    bool hasColors = false;
    bool hasTextures = false;
    float heightOffset = 0.0f;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    std::vector<float> heights;     // 65*65 game units, index = x + y*65
    std::vector<int8_t> normals;    // 65*65*3 int8
    std::vector<uint8_t> colors;    // 65*65*3 RGB
    std::vector<uint16_t> textures; // 16*16 VTEX, value = LTEX index + 1 (0 = default terrain texture)
};

struct EsmLandTexture {
    std::string editorId;
    int32_t index = 0;
    std::string texturePath; // DATA path, e.g. Tx_sand_01.tga
};

struct EsmLandRef {
    int32_t gridX = 0;
    int32_t gridY = 0;
    uint64_t fileOffset = 0; // payload offset inside the plugin file
    uint32_t payloadSize = 0;
};

struct EsmPlugin {
    std::vector<EsmObject> objects;
    std::vector<EsmCell> cells;
    std::unordered_map<uint32_t, size_t> objectIndex;
    std::vector<EsmLandRef> lands;
    std::unordered_map<uint64_t, size_t> landIndex;
    std::vector<EsmLandData> inlineLands; // populated only by in-memory Parse()
    std::vector<EsmLandTexture> landTextures;
    std::unordered_map<int32_t, size_t> landTextureIndex;
    std::string sourcePath; // set by LoadFile() for lazy LAND reads

    const EsmObject *FindObject(uint32_t formId) const;
    const EsmCell *FindCell(const std::string &editorId) const;
    const EsmCell *FindExteriorCell(int32_t gridX, int32_t gridY) const;
    const EsmLandRef *FindLandRef(int32_t gridX, int32_t gridY) const;
    const EsmLandData *FindInlineLand(int32_t gridX, int32_t gridY) const;
    const EsmLandTexture *FindLandTexture(int32_t index) const;
};

class EsmReader {
public:
    static bool LoadFile(const std::string &path, EsmPlugin &out, std::string &error);
    static bool Parse(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error);
    // Parses one LAND record payload (INTV/DATA/VNML/VHGT/VCLR subrecords).
    static bool ParseLand(const uint8_t *data, size_t size, EsmLandData &out, std::string &error);
    // Reads the LAND payload for (gridX, gridY) from the indexed plugin file (or inline Parse data).
    static bool LoadLand(const EsmPlugin &plugin, int32_t gridX, int32_t gridY, EsmLandData &out,
                         std::string *error = nullptr);
};

} // namespace openck
