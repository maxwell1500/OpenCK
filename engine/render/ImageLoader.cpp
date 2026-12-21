#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace openck {
namespace {

constexpr uint32_t kMaxTextureDim = 16384u;
constexpr uint64_t kMaxTextureBytes = 256ull * 1024ull * 1024ull;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

uint16_t LeU16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint8_t ChannelFromMask(uint32_t pixel, uint32_t mask, uint32_t defaultAlpha)
{
    if (mask == 0)
        return static_cast<uint8_t>(defaultAlpha);
    unsigned shift = 0;
    while (((mask >> shift) & 1u) == 0u && shift < 32u)
        ++shift;
    const uint32_t bits = (mask >> shift);
    unsigned count = 0;
    while (((bits >> count) & 1u) != 0u && count < 32u)
        ++count;
    const uint32_t value = (pixel & mask) >> shift;
    if (count >= 8u)
        return static_cast<uint8_t>(value >> (count - 8u));
    const uint32_t maxValue = (1u << count) - 1u;
    return static_cast<uint8_t>((value * 255u + maxValue / 2u) / maxValue);
}

} // namespace

bool DecodeTga(const uint8_t *data, size_t size, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    if (data == nullptr || size < 18)
        return Fail(error, "truncated TGA header");
    const uint8_t idLength = data[0];
    const uint8_t colorMapType = data[1];
    const uint8_t imageType = data[2];
    const uint16_t width = LeU16(data + 12);
    const uint16_t height = LeU16(data + 14);
    const uint8_t depth = data[16];
    const uint8_t descriptor = data[17];
    if (colorMapType != 0)
        return Fail(error, "color-mapped TGA is unsupported");
    if (imageType != 2)
        return Fail(error, "only uncompressed truecolor TGA (type 2) is supported");
    if (depth != 24 && depth != 32)
        return Fail(error, "TGA must be 24-bit or 32-bit truecolor");
    if (width == 0 || height == 0 || width > kMaxTextureDim || height > kMaxTextureDim)
        return Fail(error, "TGA dimensions out of range");
    const uint32_t bytesPerPixel = depth / 8u;
    const uint64_t pixelBytes = uint64_t(width) * uint64_t(height) * bytesPerPixel;
    const size_t offset = 18u + idLength;
    if (pixelBytes > kMaxTextureBytes || offset > size || pixelBytes > size - offset)
        return Fail(error, "truncated TGA pixel data");
    const bool topLeft = (descriptor & 0x20u) != 0;
    out.width = width;
    out.height = height;
    out.pixels.resize(size_t(width) * size_t(height) * 4u);
    const uint8_t *src = data + offset;
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t srcRow = topLeft ? y : (height - 1u - y);
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *p = src + (size_t(srcRow) * width + x) * bytesPerPixel;
            uint8_t *dst = out.pixels.data() + (size_t(y) * width + x) * 4u;
            dst[0] = p[2];
            dst[1] = p[1];
            dst[2] = p[0];
            dst[3] = bytesPerPixel == 4 ? p[3] : 255u;
        }
    }
    return true;
}

bool DecodeDds(const uint8_t *data, size_t size, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    if (data == nullptr || size < 128)
        return Fail(error, "truncated DDS header");
    if (std::memcmp(data, "DDS ", 4) != 0)
        return Fail(error, "not a DDS file (missing 'DDS ' magic)");
    const uint32_t headerSize = LeU32(data + 4);
    const uint32_t height = LeU32(data + 12);
    const uint32_t width = LeU32(data + 16);
    if (headerSize != 124)
        return Fail(error, "unsupported DDS header size");
    if (width == 0 || height == 0 || width > kMaxTextureDim || height > kMaxTextureDim)
        return Fail(error, "DDS dimensions out of range");
    if (LeU32(data + 76) != 32)
        return Fail(error, "unsupported DDS pixel format size");
    const uint32_t pfFlags = LeU32(data + 80);
    const uint32_t fourCC = LeU32(data + 84);
    const uint32_t bitCount = LeU32(data + 88);
    const uint32_t rMask = LeU32(data + 92);
    const uint32_t gMask = LeU32(data + 96);
    const uint32_t bMask = LeU32(data + 100);
    const uint32_t aMask = LeU32(data + 104);
    if ((pfFlags & 0x40u) == 0 || fourCC != 0 || bitCount != 32)
        return Fail(error, "only uncompressed 32-bit RGB(A) DDS textures are supported");
    const uint64_t pixelBytes = uint64_t(width) * uint64_t(height) * 4u;
    if (pixelBytes > kMaxTextureBytes || pixelBytes > size - 128u)
        return Fail(error, "truncated DDS pixel data");
    out.width = width;
    out.height = height;
    out.pixels.resize(size_t(pixelBytes));
    const uint8_t *src = data + 128;
    for (uint32_t i = 0; i < width * height; ++i) {
        const uint32_t pixel = LeU32(src + size_t(i) * 4u);
        uint8_t *dst = out.pixels.data() + size_t(i) * 4u;
        dst[0] = ChannelFromMask(pixel, rMask, 0);
        dst[1] = ChannelFromMask(pixel, gMask, 0);
        dst[2] = ChannelFromMask(pixel, bMask, 0);
        dst[3] = ChannelFromMask(pixel, aMask, 255);
    }
    return true;
}

bool DecodeTextureMemory(const uint8_t *data, size_t size, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    if (data == nullptr || size < 4)
        return Fail(error, "truncated texture data");
    const bool isDds = std::memcmp(data, "DDS ", 4) == 0;
    return isDds ? DecodeDds(data, size, out, error) : DecodeTga(data, size, out, error);
}

bool LoadTextureImage(const std::string &path, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open texture '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || static_cast<uint64_t>(length) > kMaxTextureBytes)
        return Fail(error, "texture '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return Fail(error, "failed to read texture '" + path + "'");
    if (!DecodeTextureMemory(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

} // namespace openck
