#include "render/ImageLoader.hpp"

// BC7 block decoding uses the MIT/Unlicense single-header bcdec v0.985
// (Copyright (c) 2022 Sergii Kudlai, https://github.com/iOrange/bcdec).
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4505)
#endif
#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include "render/bcdec.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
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

void ExpandRgb565(uint16_t color, uint8_t out[3])
{
    const uint8_t r = static_cast<uint8_t>((color >> 11) & 0x1fu);
    const uint8_t g = static_cast<uint8_t>((color >> 5) & 0x3fu);
    const uint8_t b = static_cast<uint8_t>(color & 0x1fu);
    out[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
    out[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
    out[2] = static_cast<uint8_t>((b << 3) | (b >> 2));
}

void DecodeDxtColorBlock(const uint8_t *block, bool dxt1, uint8_t pixels[16][4])
{
    const uint16_t c0 = LeU16(block);
    const uint16_t c1 = LeU16(block + 2);
    const uint32_t bits = LeU32(block + 4);
    uint8_t palette[4][4];
    ExpandRgb565(c0, palette[0]);
    ExpandRgb565(c1, palette[1]);
    palette[0][3] = 255;
    palette[1][3] = 255;
    if (!dxt1 || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            palette[2][i] = static_cast<uint8_t>((2 * palette[0][i] + palette[1][i]) / 3);
            palette[3][i] = static_cast<uint8_t>((palette[0][i] + 2 * palette[1][i]) / 3);
        }
        palette[2][3] = 255;
        palette[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i)
            palette[2][i] = static_cast<uint8_t>((palette[0][i] + palette[1][i]) / 2);
        palette[2][3] = 255;
        palette[3][0] = palette[3][1] = palette[3][2] = palette[3][3] = 0;
    }
    for (int i = 0; i < 16; ++i) {
        const uint32_t index = (bits >> (2 * i)) & 3u;
        for (int c = 0; c < 4; ++c)
            pixels[i][c] = palette[index][c];
    }
}

void DecodeBc4Block(const uint8_t *block, uint8_t out[16])
{
    uint8_t palette[8];
    palette[0] = block[0];
    palette[1] = block[1];
    if (palette[0] > palette[1]) {
        for (int i = 1; i <= 6; ++i)
            palette[1 + i] = static_cast<uint8_t>(((7 - i) * palette[0] + i * palette[1]) / 7);
    } else {
        for (int i = 1; i <= 4; ++i)
            palette[1 + i] = static_cast<uint8_t>(((5 - i) * palette[0] + i * palette[1]) / 5);
        palette[6] = 0;
        palette[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= uint64_t(block[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        out[i] = palette[(bits >> (3 * i)) & 7u];
}

enum class DdsBlockFormat { Dxt1, Dxt2, Dxt3, Dxt4, Dxt5, Bc4, Bc4Snorm, Bc5, Bc5Snorm, Bc6hUf16, Bc6hSf16, Bc7 };

void DecodeBc4SnormBlock(const uint8_t *block, uint8_t out[16])
{
    int8_t p[8];
    p[0] = static_cast<int8_t>(block[0]);
    p[1] = static_cast<int8_t>(block[1]);
    if (p[0] > p[1]) {
        for (int i = 1; i <= 6; ++i)
            p[1 + i] = static_cast<int8_t>(((7 - i) * int(p[0]) + i * int(p[1])) / 7);
    } else {
        for (int i = 1; i <= 4; ++i)
            p[1 + i] = static_cast<int8_t>(((5 - i) * int(p[0]) + i * int(p[1])) / 5);
        p[6] = -127;
        p[7] = 127;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= uint64_t(block[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) {
        const float sn = std::clamp(static_cast<float>(p[(bits >> (3 * i)) & 7u]) / 127.0f, -1.0f, 1.0f);
        out[i] = static_cast<uint8_t>(std::lround((sn * 0.5f + 0.5f) * 255.0f));
    }
}

bool DecodeDdsBlocks(const uint8_t *data, size_t size, size_t dataOffset, DdsBlockFormat format, uint32_t width,
                     uint32_t height, RgbaImage &out, std::string &error)
{
    if (dataOffset > size)
        return Fail(error, "truncated DDS pixel data");
    const size_t blockBytes =
        (format == DdsBlockFormat::Dxt1 || format == DdsBlockFormat::Bc4 ||
         format == DdsBlockFormat::Bc4Snorm)
            ? 8u
            : 16u;
    const uint64_t blocksX = (uint64_t(width) + 3u) / 4u;
    const uint64_t blocksY = (uint64_t(height) + 3u) / 4u;
    const uint64_t payload = blocksX * blocksY * blockBytes;
    if (payload > kMaxTextureBytes || payload > size - dataOffset)
        return Fail(error, "truncated DDS pixel data");
    out.width = width;
    out.height = height;
    out.pixels.assign(size_t(width) * size_t(height) * 4u, 255u);
    const uint8_t *src = data + dataOffset;
    for (uint64_t by = 0; by < blocksY; ++by) {
        for (uint64_t bx = 0; bx < blocksX; ++bx) {
            const uint8_t *block = src + size_t((by * blocksX + bx) * blockBytes);
            uint8_t pixels[16][4];
            if (format == DdsBlockFormat::Dxt1) {
                DecodeDxtColorBlock(block, true, pixels);
            } else if (format == DdsBlockFormat::Dxt3 || format == DdsBlockFormat::Dxt2) {
                DecodeDxtColorBlock(block + 8, false, pixels);
                for (int i = 0; i < 16; ++i) {
                    const uint8_t nibble = (i % 2 == 0) ? (block[i / 2] & 0x0fu) : (block[i / 2] >> 4);
                    pixels[i][3] = static_cast<uint8_t>(nibble * 17u);
                    if (format == DdsBlockFormat::Dxt2 && pixels[i][3] > 0) {
                        for (int c = 0; c < 3; ++c)
                            pixels[i][c] = static_cast<uint8_t>(std::min(255, (pixels[i][c] * 255) / pixels[i][3]));
                    }
                }
            } else if (format == DdsBlockFormat::Dxt5 || format == DdsBlockFormat::Dxt4) {
                DecodeDxtColorBlock(block + 8, false, pixels);
                const uint8_t a0 = block[0];
                const uint8_t a1 = block[1];
                uint8_t alphaPalette[8];
                alphaPalette[0] = a0;
                alphaPalette[1] = a1;
                if (a0 > a1) {
                    for (int i = 1; i <= 6; ++i)
                        alphaPalette[1 + i] = static_cast<uint8_t>(((7 - i) * a0 + i * a1) / 7);
                } else {
                    for (int i = 1; i <= 4; ++i)
                        alphaPalette[1 + i] = static_cast<uint8_t>(((5 - i) * a0 + i * a1) / 5);
                    alphaPalette[6] = 0;
                    alphaPalette[7] = 255;
                }
                uint64_t alphaIndices = 0;
                for (int i = 0; i < 6; ++i)
                    alphaIndices |= uint64_t(block[2 + i]) << (8 * i);
                for (int i = 0; i < 16; ++i) {
                    const uint32_t index = static_cast<uint32_t>((alphaIndices >> (3 * i)) & 7u);
                    pixels[i][3] = alphaPalette[index];
                    if (format == DdsBlockFormat::Dxt4 && pixels[i][3] > 0) {
                        for (int c = 0; c < 3; ++c)
                            pixels[i][c] = static_cast<uint8_t>(std::min(255, (pixels[i][c] * 255) / pixels[i][3]));
                    }
                }
            } else if (format == DdsBlockFormat::Bc4 || format == DdsBlockFormat::Bc4Snorm) {
                uint8_t red[16];
                if (format == DdsBlockFormat::Bc4Snorm)
                    DecodeBc4SnormBlock(block, red);
                else
                    DecodeBc4Block(block, red);
                for (int i = 0; i < 16; ++i) {
                    pixels[i][0] = pixels[i][1] = pixels[i][2] = red[i];
                    pixels[i][3] = 255;
                }
            } else if (format == DdsBlockFormat::Bc6hUf16 || format == DdsBlockFormat::Bc6hSf16) {
                float decoded[48];
                bcdec_bc6h_float(block, decoded, 12, format == DdsBlockFormat::Bc6hSf16 ? 1 : 0);
                for (int i = 0; i < 16; ++i) {
                    for (int c = 0; c < 3; ++c) {
                        const float v = std::max(0.0f, decoded[i * 3 + c]);
                        const float mapped = v / (1.0f + v); // Reinhard tonemap HDR -> [0,1]
                        const float srgb = std::pow(std::clamp(mapped, 0.0f, 1.0f), 1.0f / 2.2f);
                        pixels[i][c] = static_cast<uint8_t>(std::lround(srgb * 255.0f));
                    }
                    pixels[i][3] = 255;
                }
            } else if (format == DdsBlockFormat::Bc7) {
                // BC7 mode bits are unary (0..6 zeroes then a one); byte 0 == 0 is
                // an invalid mode and signals a malformed/truncated block.
                if (block[0] == 0)
                    return Fail(error, "malformed BC7 block: invalid mode bits");
                uint8_t decoded[64];
                bcdec_bc7(block, decoded, 16);
                for (int i = 0; i < 16; ++i)
                    for (int c = 0; c < 4; ++c)
                        pixels[i][c] = decoded[i * 4 + c];
            } else {
                uint8_t red[16];
                uint8_t green[16];
                if (format == DdsBlockFormat::Bc5Snorm) {
                    DecodeBc4SnormBlock(block, red);
                    DecodeBc4SnormBlock(block + 8, green);
                } else {
                    DecodeBc4Block(block, red);
                    DecodeBc4Block(block + 8, green);
                }
                for (int i = 0; i < 16; ++i) {
                    pixels[i][0] = red[i];
                    pixels[i][1] = (format == DdsBlockFormat::Bc5Snorm) ? static_cast<uint8_t>(255u - green[i]) : green[i];
                    pixels[i][2] = 0;
                    pixels[i][3] = 255;
                }
            }
            for (int py = 0; py < 4; ++py) {
                const uint64_t y = by * 4u + uint64_t(py);
                if (y >= height)
                    continue;
                for (int px = 0; px < 4; ++px) {
                    const uint64_t x = bx * 4u + uint64_t(px);
                    if (x >= width)
                        continue;
                    const uint8_t *p = pixels[py * 4 + px];
                    uint8_t *dst = out.pixels.data() + (size_t(y) * width + size_t(x)) * 4u;
                    dst[0] = p[0];
                    dst[1] = p[1];
                    dst[2] = p[2];
                    dst[3] = p[3];
                }
            }
        }
    }
    return true;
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
    const bool isRle = (imageType == 10 || imageType == 11);
    const bool isGray = (imageType == 3 || imageType == 11);
    if (imageType != 2 && imageType != 3 && imageType != 10 && imageType != 11)
        return Fail(error, "unsupported TGA image type " + std::to_string(imageType));
    if (isGray ? (depth != 8) : (depth != 24 && depth != 32))
        return Fail(error, "unsupported TGA bit depth");
    if (width == 0 || height == 0 || width > kMaxTextureDim || height > kMaxTextureDim)
        return Fail(error, "TGA dimensions out of range");
    const uint32_t bytesPerPixel = depth / 8u;
    const size_t offset = 18u + idLength;
    if (offset > size)
        return Fail(error, "truncated TGA pixel data");
    const uint64_t totalPixels = uint64_t(width) * uint64_t(height);
    if (totalPixels * 4u > kMaxTextureBytes)
        return Fail(error, "TGA dimensions out of range");
    const bool topLeft = (descriptor & 0x20u) != 0;
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<size_t>(totalPixels) * 4u);

    auto writePixel = [&](uint64_t idx, const uint8_t *p) {
        const uint32_t y = static_cast<uint32_t>(idx / width);
        const uint32_t x = static_cast<uint32_t>(idx % width);
        const uint32_t dstRow = topLeft ? y : (height - 1u - y);
        uint8_t *dst = out.pixels.data() + (size_t(dstRow) * width + x) * 4u;
        if (isGray) {
            dst[0] = dst[1] = dst[2] = p[0];
            dst[3] = 255u;
        } else {
            dst[0] = p[2];
            dst[1] = p[1];
            dst[2] = p[0];
            dst[3] = bytesPerPixel == 4 ? p[3] : 255u;
        }
    };

    if (!isRle) {
        const uint64_t pixelBytes = totalPixels * bytesPerPixel;
        if (pixelBytes > size - offset)
            return Fail(error, "truncated TGA pixel data");
        const uint8_t *src = data + offset;
        for (uint64_t i = 0; i < totalPixels; ++i)
            writePixel(i, src + size_t(i) * bytesPerPixel);
    } else {
        size_t pos = offset;
        uint64_t idx = 0;
        while (idx < totalPixels) {
            if (pos >= size)
                return Fail(error, "truncated RLE TGA packet");
            const uint8_t hdr = data[pos++];
            const uint32_t count = (hdr & 0x7fu) + 1u;
            if (idx + count > totalPixels)
                return Fail(error, "RLE TGA packet overflows image");
            if (hdr & 0x80u) {
                if (pos + bytesPerPixel > size)
                    return Fail(error, "truncated RLE TGA pixel");
                const uint8_t *px = data + pos;
                pos += bytesPerPixel;
                for (uint32_t k = 0; k < count; ++k)
                    writePixel(idx++, px);
            } else {
                const size_t rawBytes = size_t(count) * bytesPerPixel;
                if (pos + rawBytes > size)
                    return Fail(error, "truncated raw TGA packet");
                for (uint32_t k = 0; k < count; ++k) {
                    writePixel(idx++, data + pos);
                    pos += bytesPerPixel;
                }
            }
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
    if ((pfFlags & 0x4u) != 0) {
        if (fourCC == 0x31545844u) // DXT1
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Dxt1, width, height, out, error);
        if (fourCC == 0x32545844u) // DXT2 (premultiplied DXT3)
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Dxt2, width, height, out, error);
        if (fourCC == 0x33545844u) // DXT3
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Dxt3, width, height, out, error);
        if (fourCC == 0x34545844u) // DXT4 (premultiplied DXT5)
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Dxt4, width, height, out, error);
        if (fourCC == 0x35545844u) // DXT5
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Dxt5, width, height, out, error);
        if (fourCC == 0x31495441u) // ATI1 / BC4
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Bc4, width, height, out, error);
        if (fourCC == 0x32495441u) // ATI2 / BC5
            return DecodeDdsBlocks(data, size, 128, DdsBlockFormat::Bc5, width, height, out, error);
        if (fourCC == 0x30315844u) { // DX10 extended header
            if (size < 148)
                return Fail(error, "truncated DDS DX10 header");
            const uint32_t dxgiFormat = LeU32(data + 128);
            switch (dxgiFormat) {
            case 28u: // R8G8B8A8_UNORM
            case 29u: // R8G8B8A8_UNORM_SRGB
            {
                const size_t pixelBytes = size_t(width) * size_t(height) * 4u;
                if (size < 148u + pixelBytes)
                    return Fail(error, "truncated DDS RGBA8 payload");
                out.width = width;
                out.height = height;
                out.pixels.assign(data + 148u, data + 148u + pixelBytes);
                return true;
            }
            case 31u: // R8G8B8A8_SNORM (Starfield face/character normal maps)
            {
                const size_t pixelBytes = size_t(width) * size_t(height) * 4u;
                if (size < 148u + pixelBytes)
                    return Fail(error, "truncated DDS RGBA8_SNORM payload");
                out.width = width;
                out.height = height;
                out.pixels.resize(pixelBytes);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < pixelBytes; ++i) {
                    float sn = std::clamp(static_cast<float>(static_cast<int8_t>(src[i])) / 127.0f, -1.0f, 1.0f);
                    // Starfield DXGI 31 face/character normal maps use DirectX Y-down tangent space;
                    // negate G when converting to OpenGL Y-up UNORM so they match BC5_SNORM shaders.
                    if ((i & 3u) == 1u)
                        sn = -sn;
                    out.pixels[i] = static_cast<uint8_t>(std::lround((sn * 0.5f + 0.5f) * 255.0f));
                }
                return true;
            }
            case 10u: // R16G16B16A16_FLOAT (HDR cubemaps / LUTs / linear float maps)
            {
                auto halfToFloat = [](uint16_t h) -> float {
                    const uint32_t sign = uint32_t(h & 0x8000u) << 16u;
                    const uint32_t exp = (h >> 10u) & 0x1Fu;
                    const uint32_t mant = h & 0x03FFu;
                    uint32_t bits = 0;
                    if (exp == 0u) {
                        if (mant == 0u) {
                            bits = sign;
                        } else {
                            int e = -14;
                            uint32_t m = mant;
                            while ((m & 0x0400u) == 0u) {
                                m <<= 1u;
                                --e;
                            }
                            m &= 0x03FFu;
                            bits = sign | (uint32_t(e + 127) << 23u) | (m << 13u);
                        }
                    } else if (exp == 31u) {
                        bits = sign | 0x7F800000u | (mant << 13u);
                    } else {
                        bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
                    }
                    float f = 0.0f;
                    std::memcpy(&f, &bits, sizeof(f));
                    return f;
                };
                const size_t count = size_t(width) * size_t(height);
                if (size < 148u + count * 8u)
                    return Fail(error, "truncated DDS R16G16B16A16F payload");
                out.width = width;
                out.height = height;
                out.pixels.resize(count * 4u);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < count; ++i) {
                    const uint16_t r = uint16_t(src[i * 8u + 0]) | (uint16_t(src[i * 8u + 1]) << 8u);
                    const uint16_t g = uint16_t(src[i * 8u + 2]) | (uint16_t(src[i * 8u + 3]) << 8u);
                    const uint16_t b = uint16_t(src[i * 8u + 4]) | (uint16_t(src[i * 8u + 5]) << 8u);
                    const uint16_t a = uint16_t(src[i * 8u + 6]) | (uint16_t(src[i * 8u + 7]) << 8u);
                    auto toU8 = [](float v) -> uint8_t {
                        if (!std::isfinite(v) || v <= 0.0f) return 0u;
                        return static_cast<uint8_t>(std::lround(std::min(1.0f, v) * 255.0f));
                    };
                    out.pixels[i * 4u + 0] = toU8(halfToFloat(r));
                    out.pixels[i * 4u + 1] = toU8(halfToFloat(g));
                    out.pixels[i * 4u + 2] = toU8(halfToFloat(b));
                    out.pixels[i * 4u + 3] = toU8(halfToFloat(a));
                }
                return true;
            }
            case 26u: // R11G11B10_FLOAT
            {
                auto ufToFloat = [](uint32_t raw, uint32_t mantBits) -> float {
                    const uint32_t mantMask = (1u << mantBits) - 1u;
                    const uint32_t exp = (raw >> mantBits) & 0x1Fu;
                    const uint32_t mant = raw & mantMask;
                    if (exp == 0u) {
                        if (mant == 0u) return 0.0f;
                        return std::ldexp(static_cast<float>(mant), -14 - static_cast<int>(mantBits));
                    }
                    if (exp == 31u) return mant == 0u ? 65504.0f : 0.0f;
                    return std::ldexp(1.0f + static_cast<float>(mant) / static_cast<float>(1u << mantBits),
                                      static_cast<int>(exp) - 15);
                };
                const size_t count = size_t(width) * size_t(height);
                if (size < 148u + count * 4u)
                    return Fail(error, "truncated DDS R11G11B10F payload");
                out.width = width;
                out.height = height;
                out.pixels.resize(count * 4u);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < count; ++i) {
                    const uint32_t p = LeU32(src + i * 4u);
                    auto toU8 = [](float v) -> uint8_t {
                        if (!std::isfinite(v) || v <= 0.0f) return 0u;
                        return static_cast<uint8_t>(std::lround(std::min(1.0f, v) * 255.0f));
                    };
                    out.pixels[i * 4u + 0] = toU8(ufToFloat(p & 0x7FFu, 6u));
                    out.pixels[i * 4u + 1] = toU8(ufToFloat((p >> 11u) & 0x7FFu, 6u));
                    out.pixels[i * 4u + 2] = toU8(ufToFloat((p >> 22u) & 0x3FFu, 5u));
                    out.pixels[i * 4u + 3] = 255u;
                }
                return true;
            }
            case 49u: // R8G8_UNORM
            {
                const size_t count = size_t(width) * size_t(height);
                if (size < 148u + count * 2u)
                    return Fail(error, "truncated DDS R8G8 payload");
                out.width = width;
                out.height = height;
                out.pixels.resize(count * 4u);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < count; ++i) {
                    out.pixels[i * 4u + 0] = src[i * 2u + 0];
                    out.pixels[i * 4u + 1] = src[i * 2u + 1];
                    out.pixels[i * 4u + 2] = 0;
                    out.pixels[i * 4u + 3] = 255;
                }
                return true;
            }
            case 61u: // R8_UNORM (Starfield face/character roughness & AO maps)
            {
                const size_t count = size_t(width) * size_t(height);
                if (size < 148u + count)
                    return Fail(error, "truncated DDS R8 payload");
                out.width = width;
                out.height = height;
                out.pixels.resize(count * 4u);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t v = src[i];
                    out.pixels[i * 4u + 0] = v;
                    out.pixels[i * 4u + 1] = v;
                    out.pixels[i * 4u + 2] = v;
                    out.pixels[i * 4u + 3] = 255;
                }
                return true;
            }
            case 87u: // B8G8R8A8_UNORM
            case 88u: // B8G8R8X8_UNORM
            case 91u: // B8G8R8A8_UNORM_SRGB
            case 93u: // B8G8R8X8_UNORM_SRGB
            {
                const size_t count = size_t(width) * size_t(height);
                if (size < 148u + count * 4u)
                    return Fail(error, "truncated DDS BGRA8 payload");
                const bool opaque = (dxgiFormat == 88u || dxgiFormat == 93u);
                out.width = width;
                out.height = height;
                out.pixels.resize(count * 4u);
                const uint8_t *src = data + 148u;
                for (size_t i = 0; i < count; ++i) {
                    out.pixels[i * 4u + 0] = src[i * 4u + 2];
                    out.pixels[i * 4u + 1] = src[i * 4u + 1];
                    out.pixels[i * 4u + 2] = src[i * 4u + 0];
                    out.pixels[i * 4u + 3] = opaque ? 255u : src[i * 4u + 3];
                }
                return true;
            }
            case 71u: // BC1_UNORM
            case 72u: // BC1_UNORM_SRGB
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Dxt1, width, height, out, error);
            case 74u: // BC2_UNORM
            case 75u: // BC2_UNORM_SRGB
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Dxt3, width, height, out, error);
            case 77u: // BC3_UNORM
            case 78u: // BC3_UNORM_SRGB
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Dxt5, width, height, out, error);
            case 80u: // BC4_UNORM
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc4, width, height, out, error);
            case 81u: // BC4_SNORM
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc4Snorm, width, height, out, error);
            case 83u: // BC5_UNORM
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc5, width, height, out, error);
            case 84u: // BC5_SNORM
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc5Snorm, width, height, out, error);
            case 95u: // BC6H_UF16
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc6hUf16, width, height, out, error);
            case 96u: // BC6H_SF16
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc6hSf16, width, height, out, error);
            case 98u: // BC7_UNORM
            case 99u: // BC7_UNORM_SRGB
                return DecodeDdsBlocks(data, size, 148, DdsBlockFormat::Bc7, width, height, out, error);
            default:
                return Fail(error, "unsupported DDS DX10 DXGI format " + std::to_string(dxgiFormat));
            }
        }
        return Fail(error, "unsupported DDS compressed fourCC");
    }
    const uint32_t bitCount = LeU32(data + 88);
    const uint32_t rMask = LeU32(data + 92);
    const uint32_t gMask = LeU32(data + 96);
    const uint32_t bMask = LeU32(data + 100);
    const uint32_t aMask = LeU32(data + 104);
    if (fourCC != 0 || (bitCount != 32 && bitCount != 24 && bitCount != 8))
        return Fail(error, "only uncompressed 8/24/32-bit RGB(A)/L DDS and block-compressed textures are supported");
    const uint32_t bpp = bitCount / 8u;
    const uint64_t pixelBytes = uint64_t(width) * uint64_t(height) * bpp;
    if (pixelBytes > kMaxTextureBytes || pixelBytes > size - 128u)
        return Fail(error, "truncated DDS pixel data");
    out.width = width;
    out.height = height;
    out.pixels.resize(size_t(width) * size_t(height) * 4u);
    const uint8_t *src = data + 128;
    for (uint32_t i = 0; i < width * height; ++i) {
        uint8_t *dst = out.pixels.data() + size_t(i) * 4u;
        if (bitCount == 8) {
            const uint8_t v = src[i];
            dst[0] = dst[1] = dst[2] = v;
            dst[3] = 255;
        } else if (bitCount == 24) {
            const uint32_t pixel = uint32_t(src[size_t(i) * 3u]) |
                                   (uint32_t(src[size_t(i) * 3u + 1u]) << 8) |
                                   (uint32_t(src[size_t(i) * 3u + 2u]) << 16);
            dst[0] = ChannelFromMask(pixel, rMask ? rMask : 0x00ff0000u, 0);
            dst[1] = ChannelFromMask(pixel, gMask ? gMask : 0x0000ff00u, 0);
            dst[2] = ChannelFromMask(pixel, bMask ? bMask : 0x000000ffu, 0);
            dst[3] = 255;
        } else {
            const uint32_t pixel = LeU32(src + size_t(i) * 4u);
            dst[0] = ChannelFromMask(pixel, rMask, 0);
            dst[1] = ChannelFromMask(pixel, gMask, 0);
            dst[2] = ChannelFromMask(pixel, bMask, 0);
            dst[3] = ChannelFromMask(pixel, aMask, 255);
        }
    }
    return true;
}

bool ParseCompressedDds(const uint8_t *data, size_t size, CompressedDdsImage &out, std::string &error)
{
    out = CompressedDdsImage{};
    error.clear();
    if (data == nullptr || size < 128)
        return Fail(error, "truncated DDS header");
    if (std::memcmp(data, "DDS ", 4) != 0)
        return Fail(error, "not a DDS file (missing 'DDS ' magic)");
    if (LeU32(data + 4) != 124)
        return Fail(error, "unsupported DDS header size");
    const uint32_t height = LeU32(data + 12);
    const uint32_t width = LeU32(data + 16);
    if (width == 0 || height == 0 || width > kMaxTextureDim || height > kMaxTextureDim)
        return Fail(error, "DDS dimensions out of range");
    if (LeU32(data + 76) != 32)
        return Fail(error, "unsupported DDS pixel format size");
    const uint32_t pfFlags = LeU32(data + 80);
    const uint32_t fourCC = LeU32(data + 84);
    if ((pfFlags & 0x4u) == 0)
        return Fail(error, "DDS texture is not block-compressed");
    size_t dataOffset = 128;
    DdsCompressedFormat format = DdsCompressedFormat::Bc1;
    bool srgb = false;
    if (fourCC == 0x31545844u) { // "DXT1"
        format = DdsCompressedFormat::Bc1;
    } else if (fourCC == 0x33545844u) { // "DXT3"
        format = DdsCompressedFormat::Bc2;
    } else if (fourCC == 0x35545844u) { // "DXT5"
        format = DdsCompressedFormat::Bc3;
    } else if (fourCC == 0x31495441u) { // "ATI1" / BC4
        format = DdsCompressedFormat::Bc4;
    } else if (fourCC == 0x32495441u) { // "ATI2" / BC5
        format = DdsCompressedFormat::Bc5;
    } else if (fourCC == 0x30315844u) { // "DX10"
        if (size < 148)
            return Fail(error, "truncated DDS DX10 header");
        const uint32_t dxgiFormat = LeU32(data + 128);
        const uint32_t resourceDimension = LeU32(data + 132);
        const uint32_t miscFlag = LeU32(data + 136);
        const uint32_t arraySize = LeU32(data + 140);
        if (resourceDimension != 3u)
            return Fail(error, "DDS DX10 resource is not a 2D texture");
        if (arraySize == 0u || arraySize > 2048u)
            return Fail(error, "DDS DX10 array size out of range");
        out.isCubemap = (miscFlag & 0x4u) != 0;
        if (out.isCubemap && width != height)
            return Fail(error, "DDS cubemap faces must be square");
        out.arraySize = out.isCubemap ? std::max(arraySize, 6u) : arraySize;
        dataOffset = 148;
        switch (dxgiFormat) {
        case 71u: // BC1_UNORM
            format = DdsCompressedFormat::Bc1;
            break;
        case 72u: // BC1_UNORM_SRGB
            format = DdsCompressedFormat::Bc1;
            srgb = true;
            break;
        case 74u: // BC2_UNORM
            format = DdsCompressedFormat::Bc2;
            break;
        case 75u: // BC2_UNORM_SRGB
            format = DdsCompressedFormat::Bc2;
            srgb = true;
            break;
        case 77u: // BC3_UNORM
            format = DdsCompressedFormat::Bc3;
            break;
        case 78u: // BC3_UNORM_SRGB
            format = DdsCompressedFormat::Bc3;
            srgb = true;
            break;
        case 80u: // BC4_UNORM
            format = DdsCompressedFormat::Bc4;
            break;
        case 81u: // BC4_SNORM
            format = DdsCompressedFormat::Bc4Snorm;
            break;
        case 83u: // BC5_UNORM
            format = DdsCompressedFormat::Bc5;
            break;
        case 84u: // BC5_SNORM
            format = DdsCompressedFormat::Bc5Snorm;
            break;
        case 95u: // BC6H_UF16
            format = DdsCompressedFormat::Bc6hUf16;
            break;
        case 96u: // BC6H_SF16
            format = DdsCompressedFormat::Bc6hSf16;
            break;
        case 98u: // BC7_UNORM
            format = DdsCompressedFormat::Bc7;
            break;
        case 99u: // BC7_UNORM_SRGB
            format = DdsCompressedFormat::Bc7;
            srgb = true;
            break;
        default:
            return Fail(error, "unsupported DDS DX10 DXGI compressed format " + std::to_string(dxgiFormat));
        }
    } else {
        return Fail(error, "unsupported DDS compressed fourCC");
    }
    if (fourCC != 0x30315844u) {
        const uint32_t caps2 = LeU32(data + 112);
        if ((caps2 & 0x200u) != 0u) { // DDSCAPS2_CUBEMAP
            if ((caps2 & 0xFC00u) != 0xFC00u)
                return Fail(error, "incomplete DDS cubemap (missing faces)");
            if (width != height)
                return Fail(error, "DDS cubemap faces must be square");
            out.isCubemap = true;
            out.arraySize = 6u;
        }
    }

    const uint32_t declaredMips = LeU32(data + 28);
    const uint32_t mipCount = declaredMips == 0u ? 1u : declaredMips;
    uint32_t maxMips = 1u;
    for (uint32_t side = std::max(width, height); side > 1u; side >>= 1)
        ++maxMips;
    if (mipCount > maxMips || mipCount > 32u)
        return Fail(error, "invalid DDS mip count");

    const size_t blockBytes =
        (format == DdsCompressedFormat::Bc1 || format == DdsCompressedFormat::Bc4 ||
         format == DdsCompressedFormat::Bc4Snorm)
            ? 8u
            : 16u;
    out.format = format;
    out.width = width;
    out.height = height;
    out.mipCount = mipCount;
    out.srgb = srgb;
    out.mips.clear();
    for (auto &fm : out.cubeFaceMips)
        fm.clear();
    uint64_t offset = dataOffset;
    const uint32_t faceCount = out.isCubemap ? 6u : 1u;
    for (uint32_t face = 0; face < faceCount; ++face) {
        uint32_t mipWidth = width;
        uint32_t mipHeight = height;
        std::vector<DdsCompressedMip> faceMips;
        faceMips.reserve(mipCount);
        for (uint32_t level = 0; level < mipCount; ++level) {
            const uint64_t blocksX = (uint64_t(mipWidth) + 3u) / 4u;
            const uint64_t blocksY = (uint64_t(mipHeight) + 3u) / 4u;
            const uint64_t levelBytes = blocksX * blocksY * blockBytes;
            if (levelBytes > kMaxTextureBytes || offset > size || levelBytes > size - offset)
                return Fail(error, "truncated DDS mip data");
            if (format == DdsCompressedFormat::Bc7) {
                // BC7 mode bits are unary; byte 0 == 0 is an invalid/malformed block.
                for (size_t blockOffset = 0; blockOffset < size_t(levelBytes); blockOffset += 16u) {
                    if (data[offset + blockOffset] == 0)
                        return Fail(error, "malformed BC7 block: invalid mode bits");
                }
            }
            DdsCompressedMip mip;
            mip.width = mipWidth;
            mip.height = mipHeight;
            mip.dataOffset = static_cast<size_t>(offset);
            mip.dataSize = static_cast<size_t>(levelBytes);
            faceMips.push_back(mip);
            offset += levelBytes;
            mipWidth = mipWidth > 1u ? mipWidth >> 1 : 1u;
            mipHeight = mipHeight > 1u ? mipHeight >> 1 : 1u;
        }
        if (out.isCubemap)
            out.cubeFaceMips[face] = faceMips;
        if (face == 0u)
            out.mips = std::move(faceMips);
    }
    return true;
}

void DownsampleRgbaImage(RgbaImage &image, uint32_t maxDim)
{
    if (maxDim == 0u || image.width == 0u || image.height == 0u ||
        image.pixels.size() != size_t(image.width) * size_t(image.height) * 4u)
        return;
    const uint32_t maxSide = std::max(image.width, image.height);
    if (maxSide <= maxDim)
        return;
    const double scale = double(maxDim) / double(maxSide);
    const uint32_t newWidth =
        std::max(1u, std::min(maxDim, static_cast<uint32_t>(std::lround(double(image.width) * scale))));
    const uint32_t newHeight =
        std::max(1u, std::min(maxDim, static_cast<uint32_t>(std::lround(double(image.height) * scale))));
    std::vector<uint8_t> pixels(size_t(newWidth) * size_t(newHeight) * 4u, 0u);
    for (uint32_t y = 0; y < newHeight; ++y) {
        const uint32_t sy0 = static_cast<uint32_t>(uint64_t(y) * image.height / newHeight);
        uint32_t sy1 = static_cast<uint32_t>(uint64_t(y + 1u) * image.height / newHeight);
        if (sy1 <= sy0)
            sy1 = std::min(image.height, sy0 + 1u);
        for (uint32_t x = 0; x < newWidth; ++x) {
            const uint32_t sx0 = static_cast<uint32_t>(uint64_t(x) * image.width / newWidth);
            uint32_t sx1 = static_cast<uint32_t>(uint64_t(x + 1u) * image.width / newWidth);
            if (sx1 <= sx0)
                sx1 = std::min(image.width, sx0 + 1u);
            uint64_t sums[4] = {0, 0, 0, 0};
            uint64_t count = 0;
            for (uint32_t sy = sy0; sy < sy1; ++sy) {
                for (uint32_t sx = sx0; sx < sx1; ++sx) {
                    const uint8_t *src = image.pixels.data() + (size_t(sy) * image.width + sx) * 4u;
                    for (int c = 0; c < 4; ++c)
                        sums[c] += src[c];
                    ++count;
                }
            }
            uint8_t *dst = pixels.data() + (size_t(y) * newWidth + x) * 4u;
            for (int c = 0; c < 4; ++c)
                dst[c] = static_cast<uint8_t>((sums[c] + count / 2u) / std::max<uint64_t>(1u, count));
        }
    }
    image.width = newWidth;
    image.height = newHeight;
    image.pixels.swap(pixels);
}

bool DecodeBmp(const uint8_t *data, size_t size, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    if (data == nullptr || size < 54 || data[0] != 'B' || data[1] != 'M')
        return Fail(error, "not a BMP file");
    const uint32_t dataOffset = LeU32(data + 10);
    const uint32_t dibSize = LeU32(data + 14);
    if (dibSize < 40 || dataOffset >= size)
        return Fail(error, "unsupported BMP header");
    const int32_t rawW = static_cast<int32_t>(LeU32(data + 18));
    const int32_t rawH = static_cast<int32_t>(LeU32(data + 22));
    const uint16_t bpp = LeU16(data + 28);
    const uint32_t compression = LeU32(data + 30);
    if (rawW <= 0 || rawH == 0 || (bpp != 24 && bpp != 32) || compression != 0)
        return Fail(error, "only uncompressed 24/32-bit BMP is supported");
    const uint32_t width = static_cast<uint32_t>(rawW);
    const uint32_t height = static_cast<uint32_t>(rawH < 0 ? -rawH : rawH);
    const bool topDown = rawH < 0;
    if (width > kMaxTextureDim || height > kMaxTextureDim)
        return Fail(error, "BMP dimensions out of range");
    const uint32_t bytesPerPixel = bpp / 8u;
    const size_t rowStride = ((size_t(width) * bytesPerPixel) + 3u) & ~size_t(3u);
    if (uint64_t(rowStride) * height > size - dataOffset)
        return Fail(error, "truncated BMP pixel data");
    out.width = width;
    out.height = height;
    out.pixels.resize(size_t(width) * size_t(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t srcRow = topDown ? y : (height - 1u - y);
        const uint8_t *row = data + dataOffset + size_t(srcRow) * rowStride;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *p = row + size_t(x) * bytesPerPixel;
            uint8_t *dst = out.pixels.data() + (size_t(y) * width + x) * 4u;
            dst[0] = p[2];
            dst[1] = p[1];
            dst[2] = p[0];
            dst[3] = bytesPerPixel == 4 ? p[3] : 255u;
        }
    }
    return true;
}

bool DecodeTextureMemory(const uint8_t *data, size_t size, RgbaImage &out, std::string &error)
{
    out = RgbaImage{};
    error.clear();
    if (data == nullptr || size < 4)
        return Fail(error, "truncated texture data");
    if (std::memcmp(data, "DDS ", 4) == 0)
        return DecodeDds(data, size, out, error);
    if (data[0] == 'B' && data[1] == 'M')
        return DecodeBmp(data, size, out, error);
    return DecodeTga(data, size, out, error);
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
