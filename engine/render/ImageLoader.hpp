// OpenCK v3.0: minimal zero-Qt diffuse texture decoder (uncompressed TGA and 32-bit DDS).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct RgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // RGBA8, top-left origin
};

bool DecodeTga(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool DecodeDds(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool DecodeTextureMemory(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool LoadTextureImage(const std::string &path, RgbaImage &out, std::string &error);

} // namespace openck
