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

struct EsmPartRef {
    uint8_t part = 0;           // ARMO/CLOT INDX (PartReferenceType 0..26)
    std::string maleEditorId;   // BNAM
    std::string femaleEditorId; // CNAM
};

struct EsmNpcItem {
    int32_t count = 0; // NPCO count
    std::string itemEditorId;
};

// TES3 AI package subrecords (AI_W / AI_T / AI_F / AI_E / AI_A + CNDT).
struct EsmAiPackage {
    enum class Type { Wander, Travel, Follow, Escort, Activate };
    Type type = Type::Wander;
    // AI_W
    int16_t distance = 0;
    int16_t duration = 0;
    uint8_t timeOfDay = 0;
    uint8_t idle[8] = {};
    uint8_t shouldRepeat = 0;
    // AI_T / AI_F / AI_E target position (game units).
    Vec3 position{};
    std::string targetEditorId; // AI_F / AI_E id or AI_A object name
    std::string cellName;       // CNDT
};

struct EsmDialogueCondition {
    std::string rule; // raw SCVR rule text
    uint8_t index = 0;
    char function = '0'; // '1' numeric function, '2' global, '3' local, '4' journal, '5' item, '6' dead, '7'-'C' inverted
    int functionNumber = 0;
    char valueType = 'l'; // 's' short, 'l' long, 'f' float
    char comparison = '0'; // '0' =, '1' !=, '2' >, '3' >=, '4' <, '5' <=
    std::string variable;
    bool isFloat = false;
    int32_t intValue = 0;
    float floatValue = 0.0f;
    bool valid = false;
};

struct EsmDialogueInfo {
    std::string id;             // INAM
    std::string prev;           // PNAM
    std::string next;           // NNAM
    int32_t type = 0;           // DATA[0]
    int32_t disposition = 0;    // DATA[1], or journal index when type == 4
    int8_t rank = -1;           // DATA[8]
    int8_t gender = -1;         // DATA[9]
    int8_t pcRank = -1;         // DATA[10]
    std::string actorEditorId;  // ONAM
    std::string raceEditorId;   // RNAM
    std::string classEditorId;  // CNAM
    std::string factionEditorId; // FNAM ("FFFF" = factionless)
    std::string cellEditorId;   // ANAM
    std::string pcFactionEditorId; // DNAM
    std::string responseText;   // NAME
    std::string sound;          // SNAM
    std::string resultScript;   // BNAM
    int questStatus = 0;        // QSTN/QSTF/QSTR
    std::vector<EsmDialogueCondition> conditions; // SCVR + INTV/FLTV
    bool deleted = false;
};

struct EsmDialogueInfoRef {
    uint64_t fileOffset = 0;
    uint32_t payloadSize = 0;
};

struct EsmDialogue {
    std::string editorId; // NAME (topic id)
    uint8_t type = 0;     // DATA: 0 topic, 1 voice, 2 greeting, 3 persuasion, 4 journal
    std::vector<EsmDialogueInfoRef> infoRefs; // file-backed lazy INFO index
    std::vector<EsmDialogueInfo> infos;       // populated by in-memory Parse()
};

struct EsmObject {
    uint32_t formId = 0;
    std::string type; // STAT, NPC_, DOOR, CONT, WEAP, ARMO, ALCH, AMMO, ...
    std::string editorId;
    std::string fullName;
    std::string modelPath;
    std::string raceEditorId; // TES3 RNAM (NPC_ race)
    // TES3 NPC_ BNAM/KNAM/FLAG/NPCO.
    std::string headEditorId;
    std::string hairEditorId;
    bool female = false;
    std::vector<EsmNpcItem> inventory;
    // TES3 ARMO/CLOT INDX + BNAM/CNAM body-part overrides.
    std::vector<EsmPartRef> partRefs;
    // TES3 NPC_ CNAM/ANAM/SCRI/NPDT.
    std::string classEditorId;
    std::string factionEditorId;
    std::string scriptEditorId;
    int npcDisposition = -1;
    int npcRank = 0;
    int npcLevel = 1;
    std::vector<EsmAiPackage> aiPackages;
};

struct EsmBodyPart {
    std::string editorId;
    std::string modelPath;
    std::string raceEditorId; // FNAM
    uint8_t part = 0;         // BYDT[0] MeshPart 0..14
    uint8_t vampire = 0;      // BYDT[1]
    uint8_t flags = 0;        // BYDT[2]: 1 female, 2 not playable
    uint8_t type = 0;         // BYDT[3]: 0 skin, 1 clothing, 2 armor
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
    std::vector<EsmBodyPart> bodyParts;
    std::unordered_map<std::string, size_t> bodyPartIndex; // lowercase editor id
    std::unordered_map<std::string, size_t> objectEditorIndex; // lowercase editor id
    std::vector<EsmDialogue> dialogues;
    std::unordered_map<std::string, size_t> dialogueIndex; // lowercase topic id
    std::string sourcePath; // set by LoadFile() for lazy LAND/INFO reads

    const EsmObject *FindObject(uint32_t formId) const;
    const EsmObject *FindObjectByEditorId(const std::string &editorId) const;
    const EsmBodyPart *FindBodyPart(const std::string &editorId) const;
    const EsmDialogue *FindDialogue(const std::string &editorId) const;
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
    // Parses one INFO record payload (INAM/PNAM/NNAM/DATA/SCVR/ONAM/...).
    static bool ParseDialogueInfo(const uint8_t *data, size_t size, EsmDialogueInfo &out, std::string &error);
    // Reads and parses every INFO record belonging to a DIAL topic (lazy by file offset, ordered by PNAM/NNAM).
    static bool LoadDialogueInfos(const EsmPlugin &plugin, const EsmDialogue &dialogue,
                                  std::vector<EsmDialogueInfo> &out, std::string *error = nullptr);
    // Reads every DIAL's INFO records using one file handle (called lazily by the dialogue filter).
    static bool LoadAllDialogueInfos(const EsmPlugin &plugin, std::vector<std::vector<EsmDialogueInfo>> &out,
                                     std::string *error = nullptr);
};

} // namespace openck
