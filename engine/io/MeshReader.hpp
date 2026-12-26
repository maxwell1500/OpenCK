// OpenCK v3.0: pure C++17 zero-Qt reader for Starfield Creation Engine 2 (.mesh) geometry streams.
#pragma once

#include "io/NifReader.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace openck {

class MeshReader {
public:
    // Parses a Starfield CE2 .mesh binary buffer into a NifModel (Y-up metres).
    static bool Parse(const uint8_t *data, size_t size, NifModel &out, std::string &error);
    static bool LoadFile(const std::string &path, NifModel &out, std::string &error);
};

} // namespace openck
