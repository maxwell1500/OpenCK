// OpenCK v3.0: minimal zero-Qt diffuse texture decoder (uncompressed TGA and 32-bit DDS).
#pragma once

#include <array>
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

enum class DdsCompressedFormat { Bc1, Bc2, Bc3, Bc4, Bc4Snorm, Bc5, Bc5Snorm, Bc6hUf16, Bc6hSf16, Bc7 };

struct DdsCompressedMip {
    uint32_t width = 0;
    uint32_t height = 0;
    size_t dataOffset = 0; // byte offset into the source DDS bytes
    size_t dataSize = 0;
};

struct CompressedDdsImage {
    DdsCompressedFormat format = DdsCompressedFormat::Bc1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipCount = 0;
    uint32_t arraySize = 1;
    bool isCubemap = false;
    bool srgb = false;
    std::vector<DdsCompressedMip> mips;
    std::array<std::vector<DdsCompressedMip>, 6> cubeFaceMips; // populated when isCubemap is true
};

bool DecodeTga(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool DecodeDds(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool DecodeTextureMemory(const uint8_t *data, size_t size, RgbaImage &out, std::string &error);
bool LoadTextureImage(const std::string &path, RgbaImage &out, std::string &error);

// Parses block-compressed DDS (DXT1/3/5, ATI1/2, DX10 BC1-BC5/BC7) headers + mip chain.
// Fails for malformed/truncated payloads and non-block-compressed inputs.
bool ParseCompressedDds(const uint8_t *data, size_t size, CompressedDdsImage &out, std::string &error);

// OPENCK_MAX_TEX_DIM: positive whole pixels (1..16384); 0/empty/malformed disables cap.
inline uint32_t ParseMaxTextureDim(const char *text)
{
    if (text == nullptr)
        return 0;
    while (*text == ' ' || *text == '\t')
        ++text;
    if (*text == '\0')
        return 0;
    uint64_t value = 0;
    int digits = 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10u + uint64_t(*text - '0');
        if (value > 16384u)
            value = 16384u;
        ++digits;
        ++text;
    }
    while (*text == ' ' || *text == '\t')
        ++text;
    if (digits == 0 || *text != '\0' || value == 0u)
        return 0;
    return static_cast<uint32_t>(value);
}

// Returns the first mip index whose dimensions fit within maxDim (0 cap -> level 0).
inline uint32_t SelectCompressedDdsMipStart(const CompressedDdsImage &image, uint32_t maxDim)
{
    if (maxDim == 0u || image.mips.empty())
        return 0u;
    for (uint32_t i = 0; i < image.mips.size(); ++i) {
        if (image.mips[i].width <= maxDim && image.mips[i].height <= maxDim)
            return i;
    }
    return static_cast<uint32_t>(image.mips.size() - 1u);
}

// Uncompressed RGBA fallback cap: box-downsamples in place when either side exceeds maxDim.
void DownsampleRgbaImage(RgbaImage &image, uint32_t maxDim);

} // namespace openck
