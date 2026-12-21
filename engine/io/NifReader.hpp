// OpenCK v3.0: zero-Qt Gamebryo 20.2.0.7 (Skyrim bsVersion 83) and NetImmerse 4.0.0.2 NIF reader.
// Only real Gamebryo/NetImmerse containers are accepted; custom NNIF files are rejected.
#pragma once

#include "BhkToJolt.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

// Template game geometry and ESM placements are authored in centimetres; engine
// world space is Y-up metres. Skyrim's bhk values are NIF units / 69.99, so the
// same factor keeps aligned collision boxes matching the scaled geometry.
constexpr float kNifGameUnitToMeters = 0.01f;
constexpr float kNifHavokToMeters = kNifGameUnitToMeters / 0.0142875f;

struct NifVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float u = 0.0f, v = 0.0f;
};

struct NifShape {
    std::string name;
    std::string diffuseTexture;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
};

struct NifModel {
    std::string rootName;
    uint32_t nifVersion = 0;
    uint32_t bsVersion = 0;
    uint32_t blockCount = 0;
    uint32_t shapeCount = 0;
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    // Engine-space local geometry: Y-up, metres.
    std::vector<NifVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<NifShape> shapes;
    bool hasCollision = false;
    // Bhk collision from the node collision_object graph, converted to engine space.
    BhkBodyDesc collision;
};

class NifReader {
public:
    static bool LoadFile(const std::string& path, NifModel& out, std::string& error);
    static bool Parse(const uint8_t* data, size_t size, NifModel& out, std::string& error);
};

} // namespace openck
