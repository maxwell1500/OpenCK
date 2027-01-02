#include "render/GlRenderer.hpp"

#include "io/Ba2Reader.hpp"
#include "io/BsaReader.hpp"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_RED_RGTC1
#define GL_COMPRESSED_RED_RGTC1 0x8DBB
#endif
#ifndef GL_COMPRESSED_SIGNED_RED_RGTC1
#define GL_COMPRESSED_SIGNED_RED_RGTC1 0x8DBC
#endif
#ifndef GL_COMPRESSED_RG_RGTC2
#define GL_COMPRESSED_RG_RGTC2 0x8DBD
#endif
#ifndef GL_COMPRESSED_SIGNED_RG_RGTC2
#define GL_COMPRESSED_SIGNED_RG_RGTC2 0x8DBE
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#endif
#ifndef GL_TEXTURE_SWIZZLE_R
#define GL_TEXTURE_SWIZZLE_R 0x8E42
#define GL_TEXTURE_SWIZZLE_G 0x8E43
#define GL_TEXTURE_SWIZZLE_B 0x8E44
#define GL_TEXTURE_SWIZZLE_A 0x8E45
#endif
#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS 0x821D
#endif

#ifndef GL_PROGRAM_POINT_SIZE
#define GL_PROGRAM_POINT_SIZE 0x8642
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_TEXTURE3
#define GL_TEXTURE3 0x84C3
#endif
#ifndef GL_TEXTURE_BUFFER
#define GL_TEXTURE_BUFFER 0x8C2A
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_DEPTH_COMPONENT
#define GL_DEPTH_COMPONENT 0x1902
#endif

namespace openck {
namespace {

struct GlApi {
#define OPENCK_GL_FUNCTIONS(X)                                                                                         \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                                                                     \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                                                               \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                                                                     \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                                                           \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)                                                       \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                                                           \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                                                           \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                                                                         \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                                                             \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                                                                   \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                                                           \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                                                                         \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                                                           \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                                                             \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                                                           \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                                                                 \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                                                               \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                                                                         \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                                                               \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                                                                 \
    X(PFNGLUNIFORM1FPROC, glUniform1f)                                                                                 \
    X(PFNGLUNIFORM2FPROC, glUniform2f)                                                                                 \
    X(PFNGLUNIFORM3FPROC, glUniform3f)                                                                                 \
    X(PFNGLUNIFORM1IVPROC, glUniform1iv)                                                                               \
    X(PFNGLUNIFORM4FVPROC, glUniform4fv)                                                                               \
    X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv)                                                                   \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                                                                     \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                                                                     \
    X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)                                                               \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                                                               \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                                                               \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                                                               \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                                                                         \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                                                     \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                                                             \
    X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer)                                                           \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                                                                         \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                                                                       \
    X(PFNGLCOMPRESSEDTEXIMAGE2DPROC, glCompressedTexImage2D)                                                           \
    X(PFNGLTEXBUFFERPROC, glTexBuffer)                                                                                 \
    X(PFNGLFRAMEBUFFERTEXTURELAYERPROC, glFramebufferTextureLayer)                                                     \
    X(PFNGLTEXIMAGE3DPROC, glTexImage3D)                                                                               \
    X(PFNGLDRAWBUFFERSPROC, glDrawBuffers)

#define OPENCK_DECL_GL(type, name) type name = nullptr;
    OPENCK_GL_FUNCTIONS(OPENCK_DECL_GL)
#undef OPENCK_DECL_GL

    bool Load(std::string &error)
    {
#define OPENCK_LOAD_GL(type, name)                                                                                     \
    name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name));                                                       \
    if (name == nullptr) {                                                                                             \
        error = "missing OpenGL function " #name;                                                                      \
        return false;                                                                                                  \
    }
        OPENCK_GL_FUNCTIONS(OPENCK_LOAD_GL)
#undef OPENCK_LOAD_GL
        return true;
    }
};

struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Mat4 MulMat(const Mat4 &a, const Mat4 &b)
{
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

bool InvertMat4(const Mat4 &in, Mat4 &out)
{
    const float *m = in.m;
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (std::fabs(det) < 1e-12f)
        return false;
    const float invDet = 1.0f / det;
    for (int i = 0; i < 16; ++i)
        out.m[i] = inv[i] * invDet;
    return true;
}

Mat4 Perspective(float fovY, float aspect, float nearZ, float farZ)
{
    Mat4 r;
    std::memset(r.m, 0, sizeof(r.m));
    const float f = 1.0f / std::tan(fovY * 0.5f);
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (farZ + nearZ) / (nearZ - farZ);
    r.m[11] = -1.0f;
    r.m[14] = 2.0f * farZ * nearZ / (nearZ - farZ);
    return r;
}

Mat4 OrthoMatrix(float left, float right, float bottom, float top, float nearZ, float farZ)
{
    Mat4 r;
    std::memset(r.m, 0, sizeof(r.m));
    r.m[0] = 2.0f / (right - left);
    r.m[5] = 2.0f / (top - bottom);
    r.m[10] = -2.0f / (farZ - nearZ);
    r.m[12] = -(right + left) / (right - left);
    r.m[13] = -(top + bottom) / (top - bottom);
    r.m[14] = -(farZ + nearZ) / (farZ - nearZ);
    r.m[15] = 1.0f;
    return r;
}

Mat4 ModelMatrix(Vec3 position, Quat q, float scale = 1.0f)
{
    float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f) {
        q = Quat{};
        len = 1.0f;
    }
    const float s = std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
    const float inv = 1.0f / len;
    const float x = q.x * inv, y = q.y * inv, z = q.z * inv, w = q.w * inv;
    Mat4 r;
    r.m[0] = (1.0f - 2.0f * (y * y + z * z)) * s;
    r.m[1] = 2.0f * (x * y + w * z) * s;
    r.m[2] = 2.0f * (x * z - w * y) * s;
    r.m[3] = 0.0f;
    r.m[4] = 2.0f * (x * y - w * z) * s;
    r.m[5] = (1.0f - 2.0f * (x * x + z * z)) * s;
    r.m[6] = 2.0f * (y * z + w * x) * s;
    r.m[7] = 0.0f;
    r.m[8] = 2.0f * (x * z + w * y) * s;
    r.m[9] = 2.0f * (y * z - w * x) * s;
    r.m[10] = (1.0f - 2.0f * (x * x + y * y)) * s;
    r.m[11] = 0.0f;
    r.m[12] = position.x;
    r.m[13] = position.y;
    r.m[14] = position.z;
    r.m[15] = 1.0f;
    return r;
}

Vec3 ForwardFromYawPitch(float yaw, float pitch)
{
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp};
}

Vec3 RightFromYaw(float yaw) { return {std::cos(yaw), 0.0f, std::sin(yaw)}; }

Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Normalize(Vec3 v)
{
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1.0e-8f)
        return {0.0f, 0.0f, -1.0f};
    return {v.x / len, v.y / len, v.z / len};
}

Mat4 ViewMatrix(Vec3 eye, Vec3 forward, Vec3 right, Vec3 up)
{
    Mat4 r;
    r.m[0] = right.x;
    r.m[1] = up.x;
    r.m[2] = -forward.x;
    r.m[3] = 0.0f;
    r.m[4] = right.y;
    r.m[5] = up.y;
    r.m[6] = -forward.y;
    r.m[7] = 0.0f;
    r.m[8] = right.z;
    r.m[9] = up.z;
    r.m[10] = -forward.z;
    r.m[11] = 0.0f;
    r.m[12] = -(right.x * eye.x + right.y * eye.y + right.z * eye.z);
    r.m[13] = -(up.x * eye.x + up.y * eye.y + up.z * eye.z);
    r.m[14] = (forward.x * eye.x + forward.y * eye.y + forward.z * eye.z);
    r.m[15] = 1.0f;
    return r;
}

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif

const char *kLitVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUV;
layout(location = 4) in ivec4 aBoneIndices;
layout(location = 5) in vec4 aBoneWeights;
layout(location = 6) in vec4 aTangent;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform samplerBuffer uBonePaletteTex; // RGBA32F texel buffer: 4 texels per bone matrix
uniform int uSkinned;
out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec2 vUV;
out vec4 vTangent;
out vec3 vNormalMat0;
out vec3 vNormalMat1;
out vec3 vNormalMat2;
mat4 fetchBone(int index) {
    int base = index * 4;
    return mat4(texelFetch(uBonePaletteTex, base + 0), texelFetch(uBonePaletteTex, base + 1),
                texelFetch(uBonePaletteTex, base + 2), texelFetch(uBonePaletteTex, base + 3));
}
void main() {
    mat4 skinMatrix = mat4(1.0);
    if (uSkinned != 0) {
        skinMatrix = fetchBone(aBoneIndices.x) * aBoneWeights.x +
                     fetchBone(aBoneIndices.y) * aBoneWeights.y +
                     fetchBone(aBoneIndices.z) * aBoneWeights.z +
                     fetchBone(aBoneIndices.w) * aBoneWeights.w;
    }
    vec4 world = uModel * (skinMatrix * vec4(aPos, 1.0));
    mat3 nm = mat3(uModel) * mat3(skinMatrix);
    vNormalMat0 = nm[0];
    vNormalMat1 = nm[1];
    vNormalMat2 = nm[2];
    vWorldPos = world.xyz;
    vNormal = nm * aNormal;
    vColor = aColor;
    vUV = aUV;
    vTangent = vec4(nm * aTangent.xyz, aTangent.w);
    gl_Position = uViewProj * world;
}
)GLSL";

const char *kShadowVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec2 aUV;
layout(location = 4) in ivec4 aBoneIndices;
layout(location = 5) in vec4 aBoneWeights;
uniform mat4 uModel;
uniform mat4 uLightViewProj;
uniform samplerBuffer uBonePaletteTex;
uniform int uSkinned;
out vec2 vUV;
mat4 fetchBone(int index) {
    int base = index * 4;
    return mat4(texelFetch(uBonePaletteTex, base + 0), texelFetch(uBonePaletteTex, base + 1),
                texelFetch(uBonePaletteTex, base + 2), texelFetch(uBonePaletteTex, base + 3));
}
void main() {
    mat4 skinMatrix = mat4(1.0);
    if (uSkinned != 0) {
        skinMatrix = fetchBone(aBoneIndices.x) * aBoneWeights.x +
                     fetchBone(aBoneIndices.y) * aBoneWeights.y +
                     fetchBone(aBoneIndices.z) * aBoneWeights.z +
                     fetchBone(aBoneIndices.w) * aBoneWeights.w;
    }
    vec4 world = uModel * (skinMatrix * vec4(aPos, 1.0));
    vUV = aUV;
    gl_Position = uLightViewProj * world;
}
)GLSL";

const char *kShadowFragmentShader = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uDiffuse;
uniform int uHasDiffuse;
uniform sampler2D uOpacityMap;
uniform int uHasOpacityMap;
uniform int uAlphaTest;
uniform float uAlphaCutoff;
void main() {
    if (uAlphaTest != 0) {
        float op = 1.0;
        if (uHasOpacityMap != 0) {
            op = texture(uOpacityMap, vUV).r;
        } else if (uHasDiffuse != 0) {
            op = texture(uDiffuse, vUV).a;
        }
        if (op < uAlphaCutoff) discard;
    }
}
)GLSL";

const char *kLitFragmentShader = R"GLSL(#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColor;
in vec2 vUV;
in vec4 vTangent;
in vec3 vNormalMat0;
in vec3 vNormalMat1;
in vec3 vNormalMat2;
uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform int uHasDalc;
uniform vec4 uDalcColors[6];
uniform vec3 uFogColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform int uVoliEnabled;
uniform vec3 uVoliAlbedo;
uniform float uVoliAniso;
uniform sampler2D uDiffuse;
uniform int uHasDiffuse;
uniform sampler2D uNormalMap;
uniform int uHasNormalMap;
uniform int uNormalMapSigned;
uniform int uNormalMapModelSpace;
uniform sampler2D uRoughnessMap;
uniform int uHasRoughnessMap;
uniform sampler2D uMetalnessMap;
uniform int uHasMetalnessMap;
uniform sampler2D uAoMap;
uniform int uHasAoMap;
uniform sampler2D uEmissiveMap;
uniform int uHasEmissiveMap;
uniform sampler2D uOpacityMap;
uniform int uHasOpacityMap;
uniform samplerCube uEnvCubeMap;
uniform int uHasEnvCubeMap;
uniform sampler2D uEnvMaskMap;
uniform int uHasEnvMaskMap;
uniform float uEnvMapScale;
uniform vec4 uBaseTint;
uniform int uBaseTintMode;
uniform int uLayer1BlendMode;
uniform vec4 uLayer1UvScaleOffset;
uniform sampler2D uLayer1Diffuse;
uniform sampler2D uLayer1Normal;
uniform int uHasLayer1Normal;
uniform int uLayer1NormalSigned;
uniform sampler2D uLayer1Rough;
uniform int uHasLayer1Rough;
uniform sampler2D uBlendMask;
uniform int uAlphaTest;
uniform float uAlphaCutoff;
uniform sampler2D uShadowMap0;
uniform sampler2D uShadowMap1;
uniform int uShadowEnabled;
uniform float uShadowTexel0;
uniform float uShadowTexel1;
uniform mat4 uLightViewProj[2];
uniform vec3 uShadowSplits;
uniform sampler2DArray uShadowMaps; // layer 0/1 = sun cascades
uniform sampler2D uShadowAtlas;    // two 512x512 spot shadow maps side by side
uniform vec2 uSpotShadowTexel;
uniform int uSpotShadowCount;
uniform mat4 uSpotShadowMat[2];
uniform vec4 uSpotShadowRect[2]; // xy = atlas offset, zw = atlas scale
uniform int uPointLightCount;
uniform vec4 uPointLightPosRadius[64];
uniform vec4 uPointLightColor[64];
uniform int uSpotLightCount;
uniform vec4 uSpotLightPosRadius[16];
uniform vec4 uSpotLightDirCos[16]; // xyz = unit direction from light, w = outer cone cosine
uniform vec4 uSpotLightColor[16];
uniform int uHdrOutput;
uniform float uSsrWeight; // 0 = matte/no SSR, 0.75 = wetnessSsr, 1 = ssr
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 gBuffer; // world normal xyz + (1+roughness when SSR enabled, else 0)

vec3 toLinear(vec3 c) {
    return pow(max(c, vec3(0.0)), vec3(2.2));
}
vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
vec3 encodeDisplay(vec3 linearColor) {
    if (uHdrOutput != 0)
        return max(linearColor, vec3(0.0));
    vec3 mapped = acesToneMap(max(linearColor, vec3(0.0)) * 0.75);
    return pow(max(mapped, vec3(0.0)), vec3(1.0 / 2.2));
}

float distributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * d * d, 1e-5);
}

float geometrySchlickGGX(float NdotX, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return NdotX / max(NdotX * (1.0 - k) + k, 1e-5);
}

float geometrySmith(float NdotV, float NdotL, float roughness) {
    return geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 sampleProceduralIBL(vec3 dir, float roughness, vec3 sunDir, vec3 sunCol) {
    vec3 zenith = toLinear(uSkyZenith);
    vec3 horizon = toLinear(uSkyHorizon);
    vec3 ground = toLinear(uGroundColor);
    float up = clamp(dir.y, -1.0, 1.0);
    vec3 envCol = up >= 0.0
        ? mix(horizon, zenith, pow(up, 0.6))
        : mix(horizon * 0.85, ground, clamp(-up * 2.0, 0.0, 1.0));
    // Soft sun lobe in reflections that widens with roughness.
    float sunDot = max(dot(dir, sunDir), 0.0);
    float lobeExp = mix(220.0, 6.0, roughness * roughness);
    float lobeStrength = mix(1.6, 0.12, roughness);
    envCol += sunCol * pow(sunDot, lobeExp) * lobeStrength;
    // Rougher surfaces average toward the hemisphere mean.
    vec3 avgEnv = mix(ground, (zenith + horizon) * 0.5, 0.55);
    return mix(envCol, avgEnv, clamp(roughness * roughness * 0.85, 0.0, 0.85));
}

float sampleShadowCascade0(vec3 worldPos, vec3 worldNormal, float ndl) {
    vec3 samplePos = worldPos + worldNormal * (0.012 + 0.018 * (1.0 - ndl));
    vec4 clip = uLightViewProj[0] * vec4(samplePos, 1.0);
    vec3 sc = clip.xyz / max(clip.w, 1e-6) * 0.5 + 0.5;
    if (sc.x <= 0.0 || sc.x >= 1.0 || sc.y <= 0.0 || sc.y >= 1.0 || sc.z <= 0.0 || sc.z >= 1.0)
        return 1.0;
    float bias = 0.00008 + 0.00030 * (1.0 - ndl);
    float occ = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            vec2 uv = sc.xy + vec2(float(x), float(y)) * uShadowTexel0;
            float depth = texture(uShadowMaps, vec3(uv, 0.0)).r;
            occ += (sc.z - bias > depth) ? 0.0 : 1.0;
        }
    }
    return occ / 9.0;
}

float sampleShadowCascade1(vec3 worldPos, vec3 worldNormal, float ndl) {
    vec3 samplePos = worldPos + worldNormal * (0.035 + 0.050 * (1.0 - ndl));
    vec4 clip = uLightViewProj[1] * vec4(samplePos, 1.0);
    vec3 sc = clip.xyz / max(clip.w, 1e-6) * 0.5 + 0.5;
    if (sc.x <= 0.0 || sc.x >= 1.0 || sc.y <= 0.0 || sc.y >= 1.0 || sc.z <= 0.0 || sc.z >= 1.0)
        return 1.0;
    float bias = 0.00015 + 0.00060 * (1.0 - ndl);
    float occ = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            vec2 uv = sc.xy + vec2(float(x), float(y)) * uShadowTexel1;
            float depth = texture(uShadowMaps, vec3(uv, 1.0)).r;
            occ += (sc.z - bias > depth) ? 0.0 : 1.0;
        }
    }
    return occ / 9.0;
}

float sampleSpotShadow(int slot, vec3 worldPos, float ndl) {
    if (slot >= uSpotShadowCount) return 1.0;
    vec4 clip = uSpotShadowMat[slot] * vec4(worldPos, 1.0);
    if (clip.w <= 1e-5) return 1.0;
    vec3 sc = clip.xyz / clip.w * 0.5 + 0.5;
    if (sc.x <= 0.0 || sc.x >= 1.0 || sc.y <= 0.0 || sc.y >= 1.0 || sc.z <= 0.0 || sc.z >= 1.0)
        return 1.0;
    vec4 rect = uSpotShadowRect[slot];
    float bias = 0.0009 + 0.0030 * (1.0 - ndl);
    float occ = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            vec2 uv = rect.xy + (sc.xy + vec2(float(x), float(y)) * uSpotShadowTexel) * rect.zw;
            float depth = texture(uShadowAtlas, uv).r;
            occ += (sc.z - bias > depth) ? 0.0 : 1.0;
        }
    }
    return occ / 9.0;
}

void main() {
    float nLen = length(vNormal);
    vec3 N = nLen > 1e-5 ? (vNormal / nLen) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) {
        N = -N;
    }
    vec3 geomN = N;
    if (uHasNormalMap != 0) {
        if (uNormalMapModelSpace != 0) {
            vec3 nraw3 = texture(uNormalMap, vUV).rgb * 2.0 - 1.0;
            // Object-space game Z-up (x,y,z) -> engine Y-up (x,z,-y), transformed by model+skin basis.
            vec3 nEng = vec3(nraw3.x, nraw3.z, -nraw3.y);
            vec3 mN = mat3(vNormalMat0, vNormalMat1, vNormalMat2) * nEng;
            float mLen = length(mN);
            if (mLen > 1e-5) {
                N = mN / mLen;
                if (!gl_FrontFacing) N = -N;
            }
        } else {
            vec2 nraw = texture(uNormalMap, vUV).rg;
            // Starfield BC5 (_normal.dds, signed) uses DirectX Y-down tangent normals.
            vec2 tnxy = (uNormalMapSigned != 0) ? vec2(nraw.x, -nraw.y) : (nraw * 2.0 - 1.0);
            float tnz = sqrt(clamp(1.0 - dot(tnxy, tnxy), 0.0, 1.0));
            vec3 mapN = vec3(tnxy, tnz);
            if (abs(vTangent.w) > 0.5 && dot(vTangent.xyz, vTangent.xyz) > 1e-6) {
                vec3 T = normalize(vTangent.xyz - N * dot(vTangent.xyz, N));
                vec3 B = cross(N, T) * vTangent.w;
                N = normalize(mat3(T, B, N) * mapN);
            } else {
                vec3 dp1 = dFdx(vWorldPos);
                vec3 dp2 = dFdy(vWorldPos);
                vec2 duv1 = dFdx(vUV);
                vec2 duv2 = dFdy(vUV);
                vec3 dp2perp = cross(dp2, N);
                vec3 dp1perp = cross(N, dp1);
                vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
                vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
                float maxLen = max(dot(T, T), dot(B, B));
                if (maxLen > 1e-8) {
                    float invmax = inversesqrt(maxLen);
                    N = normalize(mat3(T * invmax, B * invmax, N) * mapN);
                }
            }
        }
    }
    vec4 base = vColor;
)GLSL" R"GLSL(    if (uHasDiffuse != 0) {
        vec4 texel = texture(uDiffuse, vUV);
        base.rgb *= texel.rgb;
        base.a *= texel.a;
    }
    if (uBaseTintMode == 1) {
        base.rgb *= uBaseTint.rgb;
    } else if (uBaseTintMode == 2) {
        base.rgb = mix(base.rgb, uBaseTint.rgb, clamp(uBaseTint.a, 0.0, 1.0));
    }
    if (uLayer1BlendMode != 0) {
        vec2 uv1 = vUV * uLayer1UvScaleOffset.xy + uLayer1UvScaleOffset.zw;
        float w1 = (uLayer1BlendMode == 5) ? texture(uBlendMask, vUV).r : clamp(vColor.a, 0.0, 1.0);
        vec3 l1 = texture(uLayer1Diffuse, uv1).rgb;
        base.rgb = mix(base.rgb, l1, w1);
        if (uHasLayer1Normal != 0) {
            vec2 lnraw = texture(uLayer1Normal, uv1).rg;
            vec2 lnxy = (uLayer1NormalSigned != 0) ? vec2(lnraw.x, -lnraw.y) : (lnraw * 2.0 - 1.0);
            float lnz = sqrt(clamp(1.0 - dot(lnxy, lnxy), 0.0, 1.0));
            vec3 l1MapN = vec3(lnxy, lnz);
            vec3 l1WorldN = geomN;
            if (abs(vTangent.w) > 0.5 && dot(vTangent.xyz, vTangent.xyz) > 1e-6) {
                vec3 T = normalize(vTangent.xyz - geomN * dot(vTangent.xyz, geomN));
                vec3 B = cross(geomN, T) * vTangent.w;
                l1WorldN = normalize(mat3(T, B, geomN) * l1MapN);
            } else {
                vec3 dp1 = dFdx(vWorldPos);
                vec3 dp2 = dFdy(vWorldPos);
                vec2 duv1 = dFdx(uv1);
                vec2 duv2 = dFdy(uv1);
                vec3 dp2perp = cross(dp2, geomN);
                vec3 dp1perp = cross(geomN, dp1);
                vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
                vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
                float maxLen = max(dot(T, T), dot(B, B));
                if (maxLen > 1e-8) {
                    float invmax = inversesqrt(maxLen);
                    l1WorldN = normalize(mat3(T * invmax, B * invmax, geomN) * l1MapN);
                }
            }
            vec3 blendedN = mix(N, l1WorldN, w1);
            float blendedLen = length(blendedN);
            if (blendedLen > 1e-5)
                N = blendedN / blendedLen;
        }
    }
    float sunLen = length(uSunDir);
    vec3 L = sunLen > 1e-5 ? (uSunDir / sunLen) : vec3(0.35, 0.80, 0.45);
    float ndl = max(dot(N, L), 0.0);
    float camDist = distance(vWorldPos, uCameraPos);
    float shadow = 1.0;
    if (uShadowEnabled != 0 && camDist < uShadowSplits.z) {
        float blendStart = mix(uShadowSplits.x, uShadowSplits.y, 0.80);
        if (camDist < blendStart) {
            shadow = sampleShadowCascade0(vWorldPos, geomN, ndl);
        } else if (camDist < uShadowSplits.y) {
            float blendT = smoothstep(blendStart, uShadowSplits.y, camDist);
            float s0 = sampleShadowCascade0(vWorldPos, geomN, ndl);
            float s1 = sampleShadowCascade1(vWorldPos, geomN, ndl);
            shadow = mix(s0, s1, blendT);
        } else {
            shadow = sampleShadowCascade1(vWorldPos, geomN, ndl);
        }
        float fadeStart = mix(uShadowSplits.y, uShadowSplits.z, 0.90);
        float farFade = 1.0 - smoothstep(fadeStart, uShadowSplits.z, camDist);
        shadow = mix(1.0, shadow, farFade);
    }
    vec3 albedoLin = toLinear(base.rgb);
    float opacity = base.a;
    if (uHasOpacityMap != 0) {
        // Dedicated opacity maps supersede diffuse alpha so a dummy/zero alpha channel in _color.dds
        // does not prematurely discard alpha-tested hair, lashes, brows, or signage.
        opacity = vColor.a * texture(uOpacityMap, vUV).r;
    }
    if (uAlphaTest != 0 && opacity < uAlphaCutoff) {
        discard;
    }
    float ao = uHasAoMap != 0 ? clamp(texture(uAoMap, vUV).r, 0.15, 1.0) : 1.0;
    float metal = uHasMetalnessMap != 0 ? clamp(texture(uMetalnessMap, vUV).r, 0.0, 1.0) : 0.0;
    float rough = uHasRoughnessMap != 0 ? clamp(texture(uRoughnessMap, vUV).r, 0.06, 1.0) : 0.68;
    if (uLayer1BlendMode != 0 && uHasLayer1Rough != 0) {
        vec2 uv1r = vUV * uLayer1UvScaleOffset.xy + uLayer1UvScaleOffset.zw;
        float w1r = (uLayer1BlendMode == 5) ? texture(uBlendMask, vUV).r : clamp(vColor.a, 0.0, 1.0);
        float lr = texture(uLayer1Rough, uv1r).r;
        rough = mix(rough, clamp(lr, 0.06, 1.0), w1r);
    }
    vec3 toCam = uCameraPos - vWorldPos;
    float vLen = length(toCam);
    vec3 V = vLen > 1e-5 ? (toCam / vLen) : vec3(0.0, 0.0, 1.0);
    float NdotV = max(dot(N, V), 0.001);
    vec3 F0 = mix(vec3(0.04), albedoLin, metal);
    vec3 fogLin = toLinear(uFogColor);
    vec3 skyZenLin = toLinear(uSkyZenith);
    vec3 skyHorLin = toLinear(uSkyHorizon);
    vec3 groundLin = toLinear(uGroundColor);
    float upFactor = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
    // Warm bounce from ground, cool sky fill from zenith -> real sunlight vs shadow separation.
    vec3 skyIrradiance;
    if (uHasDalc != 0) {
        // Inverse of GameToEnginePoint(x,y,z) = (x,z,-y). Skyrim stores Z- (index 5) as bright top/ceiling
        // fill and Z+ (index 4) as dark bottom/floor underside.
        vec3 nGame = vec3(N.x, -N.z, N.y);
        vec3 n2 = nGame * nGame;
        vec3 dx = toLinear((nGame.x >= 0.0 ? uDalcColors[0] : uDalcColors[1]).rgb);
        vec3 dy = toLinear((nGame.y >= 0.0 ? uDalcColors[2] : uDalcColors[3]).rgb);
        vec3 dz = toLinear((nGame.z >= 0.0 ? uDalcColors[5] : uDalcColors[4]).rgb);
        skyIrradiance = (dx * n2.x + dy * n2.y + dz * n2.z) * 1.4;
    } else {
        skyIrradiance = mix(groundLin * 0.55 + uAmbient * 0.35,
                            mix(skyHorLin, skyZenLin, 0.45) * 0.65 + uAmbient * 0.45,
                            upFactor);
    }
    vec3 sunHdr = uSunColor * 2.15;

    // Direct sun: Cook-Torrance GGX microfacet BRDF with zero sun leak inside cast shadows.
    vec3 H = normalize(L + V);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);
    float D = distributionGGX(NdotH, rough);
    float G = geometrySmith(NdotV, max(ndl, 0.001), rough);
    vec3 F = fresnelSchlick(HdotV, F0);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metal);
    vec3 directDiff = kD * albedoLin * ndl * shadow;
    vec3 directSpec = (D * G * F) / max(4.0 * NdotV * max(ndl, 0.001), 0.001) * ndl * shadow;
    vec3 color = (directDiff + directSpec * 1.1) * sunHdr;

    // Sky hemisphere irradiance + procedural sky IBL reflection with analytical split-sum BRDF.
    vec3 F_ibl = fresnelSchlickRoughness(NdotV, F0, rough);
    vec3 kD_ibl = (vec3(1.0) - F_ibl) * (1.0 - metal);
    vec3 R = reflect(-V, N);
    vec3 iblRefl = sampleProceduralIBL(R, rough, L, sunHdr * 0.5);
    // Karis analytical GGX split-sum BRDF LUT approximation.
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 brdfR = rough * c0 + c1;
    float brdfA004 = min(brdfR.x * brdfR.x, exp2(-9.28 * NdotV)) * brdfR.x + brdfR.y;
    vec2 envBrdf = vec2(-1.04, 1.04) * brdfA004 + brdfR.zw;
    float specOcc = clamp(ao * 0.85 + 0.15, 0.15, 1.0);
    vec3 envDiff = kD_ibl * albedoLin * skyIrradiance * ao;
    vec3 envSpec = iblRefl * (F_ibl * envBrdf.x + envBrdf.y) * specOcc;
    color += envDiff + envSpec;
    if (uHasEnvCubeMap != 0 && uEnvMapScale > 0.0) {
        vec3 rGame = vec3(R.x, -R.z, R.y);
        float envMask = uHasEnvMaskMap != 0 ? texture(uEnvMaskMap, vUV).r : 1.0;
        // Roughness-aware IBL mip selection (OpenGL clamps safely to the cubemap's max mip).
        vec3 envColor = toLinear(textureLod(uEnvCubeMap, rGame, clamp(rough, 0.0, 1.0) * 5.0).rgb);
        color += envColor * envMask * uEnvMapScale;
    }

    if (uHasEmissiveMap != 0) {
        color += toLinear(texture(uEmissiveMap, vUV).rgb) * 1.35;
    }
    for (int i = 0; i < 64; ++i) {
        if (i >= uPointLightCount) break;
        vec3 toLight = uPointLightPosRadius[i].xyz - vWorldPos;
        float ld = length(toLight);
        float radius = max(uPointLightPosRadius[i].w, 0.001);
        float x = clamp(ld / radius, 0.0, 1.0);
        float x2 = x * x;
        float window = clamp(1.0 - x2 * x2, 0.0, 1.0);
        float att = (window * window) / (1.0 + 0.35 * ld * ld);
        vec3 pL = toLight / max(ld, 0.001);
        float pndl = max(dot(N, pL), 0.0);
        vec3 pH = normalize(pL + V);
        vec3 pF = fresnelSchlick(max(dot(pH, V), 0.0), F0);
        vec3 pKD = (vec3(1.0) - pF) * (1.0 - metal);
        float pSpec = distributionGGX(max(dot(N, pH), 0.0), rough) *
                      geometrySmith(NdotV, max(pndl, 0.001), rough) /
                      max(4.0 * NdotV * max(pndl, 0.001), 0.001);
        vec3 pContrib = pKD * albedoLin * pndl + pF * pSpec * pndl * 0.45;
        color += pContrib * uPointLightColor[i].rgb * att;
    }
    for (int i = 0; i < 16; ++i) {
        if (i >= uSpotLightCount) break;
        vec3 toLight = uSpotLightPosRadius[i].xyz - vWorldPos;
        float ld = length(toLight);
        float radius = max(uSpotLightPosRadius[i].w, 0.001);
        float x = clamp(ld / radius, 0.0, 1.0);
        float x2 = x * x;
        float window = clamp(1.0 - x2 * x2, 0.0, 1.0);
        vec3 sL = toLight / max(ld, 0.001);
        float spotCos = dot(-sL, normalize(uSpotLightDirCos[i].xyz));
        float outerCos = uSpotLightDirCos[i].w;
        float innerCos = mix(outerCos, 1.0, 0.25);
        float cone = smoothstep(outerCos, innerCos, spotCos);
        if (cone <= 0.001) continue;
        float att = cone * (window * window) / (1.0 + 0.35 * ld * ld);
        float sndl = max(dot(N, sL), 0.0);
        vec3 sH = normalize(sL + V);
        vec3 sF = fresnelSchlick(max(dot(sH, V), 0.0), F0);
        vec3 sKD = (vec3(1.0) - sF) * (1.0 - metal);
        float sSpec = distributionGGX(max(dot(N, sH), 0.0), rough) *
                      geometrySmith(NdotV, max(sndl, 0.001), rough) /
                      max(4.0 * NdotV * max(sndl, 0.001), 0.001);
        vec3 sContrib = sKD * albedoLin * sndl + sF * sSpec * sndl * 0.45;
        float spotShadow = (i < 2) ? sampleSpotShadow(i, vWorldPos, sndl) : 1.0;
        color += sContrib * uSpotLightColor[i].rgb * att * spotShadow;
    }
    float fog = clamp((camDist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
    float mieExp = (uVoliEnabled != 0) ? mix(2.0, 12.0, clamp(uVoliAniso, 0.0, 0.9)) : 6.0;
    float mie = pow(max(dot(-V, L), 0.0), mieExp);
    vec3 fogBase = (uVoliEnabled != 0) ? (fogLin * mix(vec3(1.0), toLinear(uVoliAlbedo), 0.45)) : fogLin;
    vec3 atmFog = mix(fogBase, toLinear(uSunColor) * 0.95 + fogBase * 0.35, mie * 0.38);
    color = mix(color, atmFog, fog * fog * (3.0 - 2.0 * fog));
    fragColor = vec4(encodeDisplay(color), opacity);
    gBuffer = vec4(N, (uSsrWeight > 0.0) ? (1.0 + clamp(rough, 0.0, 0.98)) : 0.0);
}
)GLSL";

const char *kSkyVertexShader = R"GLSL(#version 330 core
out vec2 vNdc;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    vNdc = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
)GLSL";

const char *kSkyFragmentShader = R"GLSL(#version 330 core
in vec2 vNdc;
uniform vec3 uCamForward;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform float uTanHalfFov;
uniform float uAspect;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundColor;
uniform vec3 uFogColor;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uDayFactor;
uniform float uCloudCover;
uniform float uMoonRed;
uniform float uTime;
uniform int uHdrOutput;
uniform int uSpaceMode;
uniform vec3 uPlanetDir;
uniform vec3 uPlanetColor;
uniform float uPlanetRadius;
uniform float uSpaceWarp;
out vec4 fragColor;

vec3 toLinear(vec3 c) {
    return pow(max(c, vec3(0.0)), vec3(2.2));
}
vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
vec3 encodeDisplay(vec3 linearColor) {
    if (uHdrOutput != 0)
        return max(linearColor, vec3(0.0));
    vec3 mapped = acesToneMap(max(linearColor, vec3(0.0)) * 0.75);
    return pow(max(mapped, vec3(0.0)), vec3(1.0 / 2.2));
}
float cloudHash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}
float cloudNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = cloudHash(i);
    float b = cloudHash(i + vec2(1.0, 0.0));
    float c = cloudHash(i + vec2(0.0, 1.0));
    float d = cloudHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float cloudFbm(vec2 p) {
    float sum = 0.0;
    float amp = 0.5;
    mat2 rot = mat2(0.8, 0.6, -0.6, 0.8);
    for (int i = 0; i < 4; ++i) {
        sum += cloudNoise(p) * amp;
        p = rot * p * 2.04 + vec2(3.1, 1.7);
        amp *= 0.5;
    }
    return sum;
}
// Anti-aliased circular sub-pixel stars: hashed points with smooth radial falloff.
float starField(vec3 dir, float scale, float density, out vec3 tint) {
    vec3 p = dir * scale;
    vec3 cell = floor(p);
    vec3 f = fract(p) - 0.5;
    float h = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
    tint = vec3(0.85, 0.90, 1.0);
    if (h < 1.0 - density) return 0.0;
    vec3 offs = (vec3(fract(h * 13.1), fract(h * 71.7), fract(h * 37.3)) - 0.5) * 0.5;
    vec3 d = f - offs;
    float r = 0.030 + 0.065 * fract(h * 53.0);
    float dist = length(d) / r;
    float core = exp(-dist * dist * 4.0) + 0.28 * exp(-dist * dist * 0.9);
    float temp = fract(h * 29.0);
    tint = mix(vec3(0.72, 0.82, 1.0), vec3(1.0, 0.88, 0.72), temp);
    return core * (0.45 + 1.4 * fract(h * 17.0));
}
void main() {
    vec3 dir = normalize(uCamForward + uCamRight * (vNdc.x * uAspect * uTanHalfFov) +
                         uCamUp * (vNdc.y * uTanHalfFov));
    if (uSpaceMode != 0) {
        vec3 space = vec3(0.003, 0.005, 0.011);
        // Crisp anti-aliased circular stars in the colour-temperature range.
        vec3 tint1, tint2, tint3;
        space += starField(dir, 90.0, 0.022, tint1) * tint1;
        space += starField(dir, 170.0, 0.017, tint2) * tint2 * 0.7;
        space += starField(dir, 300.0, 0.020, tint3) * tint3 * 0.45;
        // Subtle nebula bands along two tilted planes against deeper space black.
        float band1 = exp(-pow(dot(dir, normalize(vec3(0.25, 0.85, -0.45))) * 3.2, 2.0));
        space += vec3(0.14, 0.08, 0.26) * band1 * 0.34;
        float band2 = exp(-pow(dot(dir, normalize(vec3(-0.6, -0.3, 0.7))) * 2.6, 2.0));
        space += vec3(0.06, 0.13, 0.22) * band2 * 0.26;
        // Solar disc + halo (tinted by active STDT SUNP sun color).
        vec3 sunDirS = length(uSunDir) > 1e-5 ? normalize(uSunDir) : vec3(0.35, 0.5, 0.7);
        vec3 sunColS = max(uSunColor, vec3(0.25));
        float sdot = max(dot(dir, sunDirS), 0.0);
        space += sunColS * smoothstep(0.9992, 0.9997, sdot) * 5.2;
        space += sunColS * pow(sdot, 180.0) * 0.72;
        space += sunColS * 0.75 * pow(sdot, 16.0) * 0.12;
        // Optional nearby planet sphere.
        if (uPlanetRadius > 0.001) {
            vec3 pdir = normalize(uPlanetDir);
            float pdot = dot(dir, pdir);
            float edge = cos(uPlanetRadius);
            if (pdot > edge) {
                vec3 nd = (dir - pdir * pdot) / sin(uPlanetRadius);
                float lit = clamp(0.45 + 0.55 * dot(nd, normalize(sunDirS)), 0.0, 1.0);
                space = uPlanetColor * lit * 0.9;
                float rim = smoothstep(edge, edge + 0.006, pdot) * (1.0 - smoothstep(edge + 0.006, edge + 0.02, pdot));
                space += mix(vec3(0.35, 0.5, 0.75), sunColS, 0.35) * rim * 0.5;
            }
        }
        // Phase 5c: grav-jump radial star streaks + arrival burst.
        if (uSpaceWarp > 0.001) {
            float cdot = clamp(dot(dir, normalize(uCamForward)), 0.0, 1.0);
            vec3 tang = dir - normalize(uCamForward) * cdot;
            float tLen = length(tang);
            vec3 warpDir = tLen > 1e-4 ? normalize(mix(dir, tang / tLen, 0.38 * uSpaceWarp)) : dir;
            vec3 wt1, wt2;
            space += starField(warpDir, 85.0, 0.032, wt1) * wt1 * (1.6 * uSpaceWarp);
            space += starField(warpDir, 150.0, 0.024, wt2) * vec3(0.65, 0.88, 1.0) * (1.1 * uSpaceWarp);
            float ring = smoothstep(0.45, 0.98, cdot) * (1.0 - smoothstep(0.98, 1.0, cdot));
            space += vec3(0.45, 0.78, 1.0) * (ring * 0.30 + 0.08) * uSpaceWarp;
        }
        fragColor = vec4(encodeDisplay(space), 1.0);
        return;
    }
    float up = clamp(dir.y, -1.0, 1.0);
    float sunLen = length(uSunDir);
    vec3 sunDir = sunLen > 1e-5 ? (uSunDir / sunLen) : vec3(0.35, 0.80, 0.45);
    float day = clamp(uDayFactor, 0.0, 1.0);
    float night = 1.0 - day;
    float cloudAmt = clamp(uCloudCover, 0.0, 1.0);

    vec3 zenithLin = toLinear(uSkyZenith);
    vec3 horizonLin = mix(toLinear(uSkyHorizon), toLinear(uFogColor), 0.35);
    vec3 groundLin = toLinear(uGroundColor);
    vec3 sunTint = max(uSunColor, vec3(0.05));

    float sunDot = dot(dir, sunDir);
    float twilight = pow(clamp(1.0 - abs(sunDir.y), 0.0, 1.0), 3.0) * smoothstep(-0.22, 0.08, sunDir.y);
    float sunAz = pow(max(sunDot, 0.0), 4.0);
    horizonLin = mix(horizonLin, vec3(1.0, 0.42, 0.16), twilight * sunAz * 0.45 * (1.0 - 0.55 * cloudAmt));

    vec3 sky = mix(horizonLin, zenithLin, pow(clamp(up, 0.0, 1.0), 0.52));
    if (up >= 0.0) {
        float sunVis = smoothstep(-0.10, 0.06, sunDir.y) * (1.0 - 0.65 * cloudAmt);
        // Soft Mie scattering halo + solar disc along sun direction.
        float mieWide = pow(max(sunDot, 0.0), 8.0) * 0.28;
        float mieTight = pow(max(sunDot, 0.0), 64.0) * 0.72;
        sky += sunTint * (mieWide + mieTight) * sunVis;
        float sunDisc = smoothstep(0.9988, 0.9996, sunDot);
        sky += sunTint * sunDisc * 4.0 * sunVis;

        float moonAmt = smoothstep(0.9992, 0.9997, dot(dir, -sunDir));
        vec3 moonColor = mix(vec3(0.70, 0.80, 1.0), vec3(0.85, 0.08, 0.06), clamp(uMoonRed, 0.0, 1.0));
        sky += moonColor * moonAmt * night * (1.0 - 0.7 * cloudAmt) * 1.1;

        vec3 cell = floor(dir * 180.0);
        float h = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
        float star = step(0.9955, h) * clamp(up * 3.0, 0.0, 1.0) * night * (1.0 - cloudAmt);
        sky += vec3(0.78, 0.86, 1.0) * star * 0.85;

        // Drifting procedural 4-octave FBM cloud layer.
        if (cloudAmt > 0.005 && up > 0.01) {
            vec2 cloudUv = dir.xz / max(up + 0.16, 0.08) * 1.45;
            vec2 driftA = vec2(uTime * 0.018, uTime * 0.008);
            vec2 driftB = vec2(-uTime * 0.011, uTime * 0.015);
            float nBase = cloudFbm(cloudUv + driftA);
            float nDetail = cloudFbm(cloudUv * 2.15 + driftB + vec2(5.2, 1.3));
            float n = nBase * 0.72 + nDetail * 0.28;
            float threshold = mix(0.72, 0.16, cloudAmt);
            float softness = mix(0.24, 0.42, cloudAmt);
            float density = smoothstep(threshold, threshold + softness, n) * smoothstep(0.0, 0.05, cloudAmt);
            float nLit = cloudFbm(cloudUv + driftA + sunDir.xz * 0.14);
            float litTerm = clamp(0.55 + (nBase - nLit) * 2.2, 0.15, 1.0);
            float silverLining = pow(max(sunDot, 0.0), 10.0) * 0.42 * (1.0 - density * 0.5);
            vec3 cloudDark = mix(horizonLin, zenithLin, 0.35) * (0.45 + 0.15 * day);
            vec3 cloudLight = mix(vec3(0.90, 0.92, 0.96), sunTint, 0.35) * (0.18 + 0.92 * day);
            vec3 cloudColor = mix(cloudDark, cloudLight, litTerm) + sunTint * silverLining * day;
            float horizonFade = smoothstep(0.01, 0.16, up);
            sky = mix(sky, cloudColor, density * 0.85 * horizonFade);
        }
    }
    vec3 ground = mix(horizonLin, groundLin, clamp(-up * 2.2, 0.0, 1.0));
    vec3 finalLinear = up >= 0.0 ? sky : ground;
    fragColor = vec4(encodeDisplay(finalLinear), 1.0);
}
)GLSL";

const char *kWeatherVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec4 aSeed;
uniform mat4 uViewProj;
uniform vec3 uCamPos;
uniform float uTime;
uniform int uKind;
uniform float uIntensity;
out float vAlpha;
void main() {
    vec3 box = vec3(18.0, 12.0, 18.0);
    float phase = aSeed.w;
    vec3 drift = (uKind == 1) ? vec3(2.2, 0.0, 0.9) : ((uKind >= 3) ? vec3(2.6, 0.0, 1.3) : vec3(3.4, 0.0, 1.7));
    float fallSpeed = (uKind == 1) ? 19.0 : ((uKind == 3) ? 2.2 : ((uKind == 4) ? 4.5 : 2.4));
    vec3 local;
    local.x = mod(aSeed.x * box.x + uTime * drift.x * (0.6 + phase) +
                      ((uKind >= 3) ? sin(uTime * 0.9 + phase * 21.0) * 0.55 : 0.0), box.x) - box.x * 0.5;
    local.z = mod(aSeed.z * box.z + uTime * drift.z * (0.5 + 0.7 * phase), box.z) - box.z * 0.5;
    local.y = mod(aSeed.y * box.y - uTime * fallSpeed * (0.55 + 0.75 * phase), box.y);
    vec3 world = uCamPos + vec3(local.x, local.y - 3.5, local.z);
    vec4 clip = uViewProj * vec4(world, 1.0);
    gl_Position = clip;
    float size = (uKind == 1) ? (1.5 + 1.5 * phase) : ((uKind >= 3) ? (2.0 + 2.5 * phase) : (2.5 + 4.0 * phase));
    gl_PointSize = clamp(size * 140.0 / max(clip.w, 0.1), 1.0, 10.0);
    vAlpha = uIntensity * (0.35 + 0.65 * phase);
}
)GLSL";

const char *kWeatherFragmentShader = R"GLSL(#version 330 core
in float vAlpha;
uniform vec3 uColor;
uniform int uKind;
out vec4 fragColor;
void main() {
    vec2 c = gl_PointCoord - vec2(0.5);
    if (uKind == 1) {
        if (abs(c.x) > 0.16 || abs(c.y) > 0.5) discard;
    } else if (dot(c, c) > 0.25) {
        discard;
    }
    fragColor = vec4(uColor, vAlpha * 0.7);
}
)GLSL";

const char *kVfxVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(location = 2) in float aSize;
uniform mat4 uViewProj;
out vec4 vColor;
void main() {
    vec4 clip = uViewProj * vec4(aPos, 1.0);
    gl_Position = clip;
    gl_PointSize = clamp(aSize * 260.0 / max(clip.w, 0.1), 1.0, 160.0);
    vColor = aColor;
}
)GLSL";

const char *kVfxFragmentShader = R"GLSL(#version 330 core
in vec4 vColor;
out vec4 fragColor;
void main() {
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(c, c);
    if (r2 > 1.0) discard;
    float glow = (1.0 - r2) * (1.0 - r2);
    fragColor = vec4(vColor.rgb * glow, vColor.a * glow);
}
)GLSL";

const char *kWaterVertexShader = R"GLSL(#version 330 core
uniform mat4 uViewProj;
uniform vec3 uCenter;
uniform float uHalfExtent;
uniform float uWaterY;
out vec3 vWorldPos;
void main() {
    vec2 p = vec2(
        (gl_VertexID == 1 || gl_VertexID == 4 || gl_VertexID == 5) ? 1.0 : -1.0,
        (gl_VertexID == 2 || gl_VertexID == 3 || gl_VertexID == 5) ? 1.0 : -1.0);
    vec3 world = vec3(uCenter.x + p.x * uHalfExtent, uWaterY, uCenter.z + p.y * uHalfExtent);
    vWorldPos = world;
    gl_Position = uViewProj * vec4(world, 1.0);
}
)GLSL";

const char *kWaterFragmentShader = R"GLSL(#version 330 core
in vec3 vWorldPos;
uniform vec3 uCameraPos;
uniform vec3 uWaterColor;
uniform vec3 uFogColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uTime;
uniform float uCloudCover;
uniform int uHdrOutput;
out vec4 fragColor;

vec3 toLinear(vec3 c) {
    return pow(max(c, vec3(0.0)), vec3(2.2));
}
vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
vec3 encodeDisplay(vec3 linearColor) {
    if (uHdrOutput != 0)
        return max(linearColor, vec3(0.0));
    vec3 mapped = acesToneMap(max(linearColor, vec3(0.0)) * 0.75);
    return pow(max(mapped, vec3(0.0)), vec3(1.0 / 2.2));
}
float waterHash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}
float waterNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = waterHash(i);
    float b = waterHash(i + vec2(1.0, 0.0));
    float c = waterHash(i + vec2(0.0, 1.0));
    float d = waterHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
// Dual-scrolling animated ripple height field + capillary detail.
float waterHeight(vec2 xz, float t) {
    vec2 p1 = xz * 0.20 + vec2(t * 0.22, t * 0.13);
    vec2 p2 = xz * 0.37 + vec2(-t * 0.17, t * 0.25);
    float h1 = waterNoise(p1);
    float h2 = waterNoise(p2);
    float swell = 0.5 + 0.5 * sin(xz.x * 0.42 + t * 0.95) * cos(xz.y * 0.31 - t * 0.72);
    return h1 * 0.45 + h2 * 0.35 + swell * 0.20;
}
void main() {
    vec3 toCam = uCameraPos - vWorldPos;
    float dist = length(toCam);
    vec3 V = dist > 1e-5 ? (toCam / dist) : vec3(0.0, 1.0, 0.0);
    float sunLen = length(uSunDir);
    vec3 sunDir = sunLen > 1e-5 ? (uSunDir / sunLen) : vec3(0.35, 0.80, 0.45);
    float cloudAmt = clamp(uCloudCover, 0.0, 1.0);

    // Finite-difference ripple normal attenuated with distance to avoid horizon aliasing.
    float eps = 0.25;
    float hC = waterHeight(vWorldPos.xz, uTime);
    float hX = waterHeight(vWorldPos.xz + vec2(eps, 0.0), uTime);
    float hZ = waterHeight(vWorldPos.xz + vec2(0.0, eps), uTime);
    float normalStrength = mix(0.28, 0.04, clamp(dist / 120.0, 0.0, 1.0));
    vec3 N = normalize(vec3((hC - hX) * normalStrength / eps, 1.0, (hC - hZ) * normalStrength / eps));

    vec3 waterLin = toLinear(uWaterColor);
    vec3 zenithLin = toLinear(uSkyZenith);
    vec3 horizonLin = mix(toLinear(uSkyHorizon), toLinear(uFogColor), 0.35);
    vec3 fogLin = toLinear(uFogColor);
    vec3 sunTint = max(uSunColor, vec3(0.05));

    // Schlick Fresnel sky reflection tint.
    float ndv = max(dot(N, V), 0.0);
    float f0 = 0.04;
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - ndv, 4.0);
    vec3 R = reflect(-V, N);
    vec3 skyRefl = mix(horizonLin, zenithLin, pow(clamp(R.y, 0.0, 1.0), 0.55));
    vec3 color = mix(waterLin * 0.85, skyRefl, clamp(fresnel * 0.88, 0.0, 0.92));

    // Crisp sun specular glint across animated ripples.
    float sunVis = smoothstep(-0.04, 0.10, sunDir.y) * (1.0 - 0.65 * cloudAmt);
    vec3 H = normalize(sunDir + V);
    float specBroad = pow(max(dot(N, H), 0.0), 48.0) * 0.18;
    float specSharp = pow(max(dot(N, H), 0.0), 220.0) * 0.85;
    color += sunTint * (specBroad + specSharp) * sunVis;

    // Subtle crest / shoreline shimmer foam highlight.
    float foamNoise = waterNoise(vWorldPos.xz * 1.15 + vec2(uTime * 0.28, -uTime * 0.21));
    float crest = hC * 0.7 + foamNoise * 0.3;
    float foam = smoothstep(0.68, 0.94, crest) * (1.0 - clamp(dist / 90.0, 0.0, 1.0));
    vec3 foamColor = mix(horizonLin, vec3(0.88, 0.92, 0.96), 0.55) * (0.45 + 0.55 * sunVis);
    color = mix(color, foamColor, foam * 0.42);

    float fog = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
    color = mix(color, fogLin, fog * fog * (3.0 - 2.0 * fog));
    float alpha = clamp(mix(0.68, 0.92, fresnel) + foam * 0.10, 0.0, 0.96);
    fragColor = vec4(encodeDisplay(color), alpha);
}
)GLSL";

} // namespace

const char *kPostVertexShader = R"GLSL(#version 330 core
out vec2 vUV;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char *kBloomExtractFragmentShader = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uScene;
out vec4 fragColor;
void main() {
    vec3 col = max(texture(uScene, vUV).rgb, vec3(0.0));
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float threshold = 1.05;
    float knee = 0.5;
    float soft = clamp(lum - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(4.0 * knee, 1e-4);
    float contrib = max(soft, lum - threshold) / max(lum, 1e-4);
    fragColor = vec4(col * max(contrib, 0.0), 1.0);
}
)GLSL";

const char *kBloomBlurFragmentShader = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uTex;
uniform vec2 uDir;
out vec4 fragColor;
void main() {
    float w[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    vec3 sum = texture(uTex, vUV).rgb * w[0];
    for (int i = 1; i < 5; ++i) {
        vec2 off = uDir * float(i);
        sum += texture(uTex, vUV + off).rgb * w[i];
        sum += texture(uTex, vUV - off).rgb * w[i];
    }
    fragColor = vec4(sum, 1.0);
}
)GLSL";

const char *kCompositeFragmentShader = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uScene;
uniform sampler2D uBloom;
uniform sampler2D uDepth;
uniform sampler2D uGBuffer;
uniform vec2 uTexelSize;
uniform float uNear;
uniform float uFar;
uniform float uBloomScale;
uniform int uImgHasGrading;
uniform vec3 uImgSatBrightContrast;
uniform vec4 uImgTint; // rgb + amount
uniform int uSsaoEnabled;
uniform mat4 uInvViewProj;
uniform mat4 uViewProj;
uniform vec3 uCamPos;
uniform int uSsrEnabled;
uniform vec3 uSsrSkyZenith;
uniform vec3 uSsrSkyHorizon;
uniform vec3 uSsrGround;
uniform int uWaterEnabled;
uniform float uWaterLevel;
uniform float uWaterTime;
uniform vec3 uWaterColor;
uniform vec3 uWaterSkyZenith;
uniform vec3 uWaterSkyHorizon;
uniform vec3 uWaterSunDir;
uniform vec3 uWaterSunColor;
uniform vec4 uWaterBounds; // xy = xz center, zw = half extents (huge zw = unbounded exterior)
out vec4 fragColor;

float linearizeDepth(float d) {
    float z = d * 2.0 - 1.0;
    return (2.0 * uNear * uFar) / max(uFar + uNear - z * (uFar - uNear), 1e-4);
}

float computeSsao(vec2 uv) {
    float rawD = texture(uDepth, uv).r;
    if (rawD >= 0.9999) return 1.0;
    float centerD = linearizeDepth(rawD);
    if (centerD > 120.0) return 1.0;
    vec3 surfN = normalize(vec3(-dFdx(centerD) * (1.0 / max(uTexelSize.x, 1e-5)) * 0.002,
                                -dFdy(centerD) * (1.0 / max(uTexelSize.y, 1e-5)) * 0.002,
                                1.0));
    vec2 dirs[8] = vec2[](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0,  1.0), vec2( 0.0, -1.0),
        vec2( 0.707,  0.707), vec2(-0.707,  0.707), vec2( 0.707, -0.707), vec2(-0.707, -0.707)
    );
    float radiusPx = clamp(24.0 / max(centerD, 1.5), 2.5, 14.0);
    float occ = 0.0;
    float wSum = 0.0;
    for (int i = 0; i < 8; ++i) {
        float scale = (i < 4) ? 1.0 : 0.55;
        vec2 stepUv = dirs[i] * uTexelSize * radiusPx * scale;
        vec2 suv = clamp(uv + stepUv, vec2(0.001), vec2(0.999));
        float sd = linearizeDepth(texture(uDepth, suv).r);
        float diff = centerD - sd;
        float rangeCheck = smoothstep(0.0, 1.0, 1.8 / max(abs(diff), 0.001));
        vec3 sDir = normalize(vec3(dirs[i] * scale, max(diff, 0.0)));
        float nWeight = clamp(dot(surfN, sDir) * 0.8 + 0.2, 0.0, 1.0);
        if (diff > 0.08 && diff < 2.2)
            occ += rangeCheck * nWeight;
        wSum += nWeight;
    }
    float fade = 1.0 - smoothstep(50.0, 110.0, centerD);
    return clamp(1.0 - (occ / max(wSum, 1.0)) * 0.72 * fade, 0.30, 1.0);
}

vec3 reconstructWorld(vec2 uv, float rawDepth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);
    vec4 world = uInvViewProj * clip;
    return world.xyz / max(abs(world.w), 1e-6) * (world.w < 0.0 ? -1.0 : 1.0);
}

vec3 computeSsr(vec2 uv, vec3 worldPos, vec3 hdr) {
    vec4 gb = texture(uGBuffer, uv);
    if (gb.a <= 0.5) return hdr;
    float rough = clamp(gb.a - 1.0, 0.0, 0.98);
    vec3 N = normalize(gb.xyz);
    vec3 toCam = uCamPos - worldPos;
    float camDist = length(toCam);
    if (camDist < 0.05) return hdr;
    vec3 V = toCam / camDist;
    if (dot(N, V) < 0.0) N = -N;
    vec3 R = reflect(-V, N);
    float ndv = max(dot(N, V), 0.0);
    float fresnel = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
    vec3 origin = worldPos + N * 0.06;
    float maxDist = mix(7.0, 24.0, 1.0 - rough);
    float stepLen = max(0.35, maxDist / 22.0);
    float t = 0.25;
    bool hit = false;
    vec2 hitUv = vec2(0.0);
    for (int i = 0; i < 24; ++i) {
        t += stepLen * (1.0 + 0.07 * float(i));
        if (t > maxDist) break;
        vec3 p = origin + R * t;
        vec4 clip = uViewProj * vec4(p, 1.0);
        if (clip.w <= 1e-4) break;
        vec3 ndc = clip.xyz / clip.w;
        if (ndc.x < -1.0 || ndc.x > 1.0 || ndc.y < -1.0 || ndc.y > 1.0 || ndc.z < -1.0 || ndc.z > 1.0)
            continue;
        vec2 suv = ndc.xy * 0.5 + 0.5;
        float rawD = texture(uDepth, suv).r;
        if (rawD >= 0.9999) continue;
        float sceneZ = rawD * 2.0 - 1.0;
        float dz = ndc.z - sceneZ;
        if (dz > 0.008 && dz < 0.12) {
            hit = true;
            hitUv = suv;
            break;
        }
    }
    vec3 fallback = mix(uSsrGround,
                        mix(uSsrSkyHorizon, uSsrSkyZenith, clamp(R.y * 0.5 + 0.5, 0.0, 1.0)),
                        smoothstep(-0.2, 0.25, R.y));
    vec3 reflected = fallback;
    if (hit) {
        vec3 sceneHit = max(texture(uScene, hitUv).rgb, vec3(0.0));
        vec2 edge = smoothstep(vec2(0.0), vec2(0.08), hitUv) * (1.0 - smoothstep(vec2(0.92), vec2(1.0), hitUv));
        float edgeFade = edge.x * edge.y;
        reflected = mix(fallback, sceneHit, edgeFade * mix(0.85, 0.40, rough));
    }
    float gloss = 1.0 - rough * rough;
    float weight = fresnel * mix(0.35, 1.0, gloss);
    return hdr + reflected * weight;
}

vec3 computeWater(vec2 uv, float rawDepth, vec3 worldPos, vec3 hdr) {
    vec3 toPoint = worldPos - uCamPos;
    float pointDist = length(toPoint);
    if (pointDist < 0.05) return hdr;
    vec3 rayDir = toPoint / pointDist;
    if (abs(rayDir.y) < 1e-4) return hdr;
    float t = (uWaterLevel - uCamPos.y) / rayDir.y;
    if (t <= 0.05) return hdr;
    vec3 surf = uCamPos + rayDir * t;
    if (uWaterBounds.z < 1e7) {
        if (abs(surf.x - uWaterBounds.x) > uWaterBounds.z || abs(surf.z - uWaterBounds.y) > uWaterBounds.w)
            return hdr;
    }
    float sceneDist = (rawDepth >= 0.9999) ? uFar * 4.0 : pointDist;
    if (t >= sceneDist) return hdr;
    float depthBehind = max(sceneDist - t, 0.0);
    vec2 p = surf.xz;
    float r1 = sin(p.x * 0.55 + uWaterTime * 0.8) + sin(p.y * 0.8 - uWaterTime * 0.6);
    float r2 = cos(p.y * 1.3 + uWaterTime * 0.9) + sin((p.x + p.y) * 0.4 - uWaterTime * 0.5);
    vec3 N = normalize(vec3(r1 * 0.035, 1.0, r2 * 0.035));
    vec3 V = -rayDir;
    float ndv = max(dot(N, V), 0.02);
    float fresnel = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
    vec3 R = reflect(rayDir, N);
    vec3 skyRefl = mix(uWaterSkyHorizon, uWaterSkyZenith, pow(clamp(R.y, 0.0, 1.0), 0.55));
    float absorb = 1.0 - exp(-depthBehind * 0.42);
    float foam = 1.0 - smoothstep(0.0, 0.9, depthBehind);
    vec3 sunDirN = normalize(uWaterSunDir);
    float spec = pow(max(dot(R, sunDirN), 0.0), 140.0) * 1.2;
    vec3 deepCol = uWaterColor * mix(0.95, 0.42, absorb);
    vec3 waterCol = mix(deepCol, skyRefl, clamp(fresnel * 0.85, 0.0, 0.82)) +
                    uWaterSunColor * spec + vec3(0.75, 0.82, 0.86) * foam * 0.16;
    float alpha = clamp(mix(0.45, 0.90, absorb) + fresnel * 0.25 + foam * 0.18, 0.0, 0.96);
    return mix(hdr, waterCol, alpha);
}

vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 sampleSceneFxaa(vec2 uv) {
    vec3 rgbM = max(texture(uScene, uv).rgb, vec3(0.0));
    vec3 rgbN = max(texture(uScene, uv + vec2(0.0, uTexelSize.y)).rgb, vec3(0.0));
    vec3 rgbS = max(texture(uScene, uv - vec2(0.0, uTexelSize.y)).rgb, vec3(0.0));
    vec3 rgbE = max(texture(uScene, uv + vec2(uTexelSize.x, 0.0)).rgb, vec3(0.0));
    vec3 rgbW = max(texture(uScene, uv - vec2(uTexelSize.x, 0.0)).rgb, vec3(0.0));
    const vec3 lumaW = vec3(0.2126, 0.7152, 0.0722);
    float lM = dot(rgbM, lumaW);
    float lN = dot(rgbN, lumaW);
    float lS = dot(rgbS, lumaW);
    float lE = dot(rgbE, lumaW);
    float lW = dot(rgbW, lumaW);
    float lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    float lMax = max(lM, max(max(lN, lS), max(lE, lW)));
    float range = lMax - lMin;
    if (range < max(0.0312, lMax * 0.125))
        return rgbM;
    float edgeH = abs(lN + lS - 2.0 * lM);
    float edgeV = abs(lE + lW - 2.0 * lM);
    vec2 dir = (edgeH >= edgeV) ? vec2(uTexelSize.x, 0.0) : vec2(0.0, uTexelSize.y);
    vec3 rgbA = 0.5 * (max(texture(uScene, uv - dir * 0.35).rgb, vec3(0.0)) +
                       max(texture(uScene, uv + dir * 0.35).rgb, vec3(0.0)));
    return mix(rgbM, rgbA, clamp(range * 2.5, 0.0, 0.65));
}

void main() {
    float rawDepth = texture(uDepth, vUV).r;
    vec3 worldPos = reconstructWorld(vUV, rawDepth);
    vec3 hdr = sampleSceneFxaa(vUV);
    vec3 bloom = max(texture(uBloom, vUV).rgb, vec3(0.0));
    float ao = (uSsaoEnabled != 0) ? computeSsao(vUV) : 1.0;
    // Fade SSAO out in bright directly-lit/emissive regions so it grounds shadows without darkening sun/glow.
    float lum = dot(hdr, vec3(0.2126, 0.7152, 0.0722));
    float aoApply = mix(ao, 1.0, smoothstep(0.6, 2.2, lum));
    hdr *= aoApply;
    if (uSsrEnabled != 0 && rawDepth < 0.9999)
        hdr = computeSsr(vUV, worldPos, hdr);
    if (uWaterEnabled != 0)
        hdr = computeWater(vUV, rawDepth, worldPos, hdr);
    float bScale = (uImgHasGrading != 0) ? uBloomScale : 0.22;
    vec3 col = hdr + bloom * bScale;
    vec3 mapped = acesToneMap(max(col, vec3(0.0)) * 0.72);
    // Gentle S-curve contrast lift in display space for crisp modern dynamic range.
    float contrastPow = (uImgHasGrading != 0) ? clamp(uImgSatBrightContrast.z, 0.5, 2.0) : 1.06;
    mapped = clamp(pow(max(mapped, vec3(0.0)), vec3(contrastPow)), 0.0, 1.0);
    if (uImgHasGrading != 0) {
        float l = dot(mapped, vec3(0.2126, 0.7152, 0.0722));
        mapped = mix(vec3(l), mapped, clamp(uImgSatBrightContrast.x, 0.0, 2.5));
        mapped *= clamp(uImgSatBrightContrast.y, 0.25, 2.5);
        mapped = mix(mapped, uImgTint.rgb, clamp(uImgTint.a, 0.0, 0.85));
        mapped = clamp(mapped, 0.0, 1.0);
    }
    // Subtle vignette for filmic grounding without crushing edges.
    vec2 centered = vUV * 2.0 - 1.0;
    float vig = clamp(1.0 - dot(centered, centered) * 0.08, 0.88, 1.0);
    fragColor = vec4(pow(max(mapped * vig, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);
}
)GLSL";

struct GlRenderer::Impl {
    GlApi gl;
    unsigned int litProgram = 0;
    unsigned int shadowProgram = 0;
    unsigned int bloomExtractProgram = 0;
    unsigned int bloomBlurProgram = 0;
    unsigned int compositeProgram = 0;
    unsigned int hdrFbo = 0;
    unsigned int hdrColorTex = 0;
    unsigned int hdrNormalTex = 0;
    unsigned int hdrDepthTex = 0;
    unsigned int bonePaletteBuffer = 0;
    unsigned int bonePaletteTex = 0;
    unsigned int bloomFbo[2] = {0, 0};
    unsigned int bloomTex[2] = {0, 0};
    int hdrWidth = 0;
    int hdrHeight = 0;
    bool postProcessEnabled = true;
    unsigned int skyProgram = 0;
    unsigned int waterProgram = 0;
    unsigned int weatherProgram = 0;
    static constexpr int kShadowCascades = 2;
    int shadowResolution = kDefaultShadowResolution;
    // [0] = 2-layer GL_TEXTURE_2D_ARRAY cascade maps, [1] = 2-spot 2D atlas.
    unsigned int shadowFbo[2] = {0, 0};
    unsigned int shadowDepthTex[2] = {0, 0};
    unsigned int skyVao = 0;
    unsigned int weatherVao = 0;
    unsigned int weatherVbo = 0;
    unsigned int vfxProgram = 0;
    unsigned int vfxVao = 0;
    unsigned int vfxVbo = 0;
    unsigned int whiteTexture = 0;
    unsigned int defaultNormalTexture = 0;
    unsigned int blackCubeTexture = 0;
    uint64_t lastCulledInstances = 0;
    uint64_t lastShadowCulled = 0;
    std::vector<size_t> cachedLightIndices;
    std::vector<float> cachedLightRadii;
    std::vector<Vec3> cachedLightColors;
    std::vector<float> cachedLightYOffset;
    std::vector<size_t> cachedSpotIndices;
    std::vector<float> cachedSpotRadii;
    std::vector<Vec3> cachedSpotColors;
    std::vector<float> cachedSpotYOffset;
    const void *lightCacheData = nullptr;
    size_t lightCacheSize = 0;
    uint64_t lightCacheSignature = 0;

    int uLitModel = -1, uLitViewProj = -1, uLitCameraPos = -1, uLitSunDir = -1, uLitSunColor = -1, uLitAmbient = -1;
    int uLitHasDalc = -1, uLitDalcColors = -1;
    int uLitFogColor = -1, uLitSkyZenith = -1, uLitSkyHorizon = -1, uLitGroundColor = -1;
    int uLitFogStart = -1, uLitFogEnd = -1, uLitDiffuse = -1, uLitHasDiffuse = -1, uLitNormalMap = -1, uLitHasNormalMap = -1, uLitNormalMapSigned = -1, uLitNormalMapModelSpace = -1;
    int uLitVoliEnabled = -1, uLitVoliAlbedo = -1, uLitVoliAniso = -1;
    int uLitRoughnessMap = -1, uLitHasRoughnessMap = -1, uLitMetalnessMap = -1, uLitHasMetalnessMap = -1;
    int uLitAoMap = -1, uLitHasAoMap = -1, uLitEmissiveMap = -1, uLitHasEmissiveMap = -1;
    int uLitOpacityMap = -1, uLitHasOpacityMap = -1;
    int uLitEnvCubeMap = -1, uLitHasEnvCubeMap = -1;
    int uLitEnvMaskMap = -1, uLitHasEnvMaskMap = -1;
    int uLitEnvMapScale = -1;
    int uLitBaseTint = -1, uLitBaseTintMode = -1;
    int uLitLayer1BlendMode = -1, uLitLayer1UvScaleOffset = -1, uLitLayer1Diffuse = -1, uLitLayer1Normal = -1,
        uLitHasLayer1Normal = -1, uLitLayer1NormalSigned = -1, uLitLayer1Rough = -1, uLitHasLayer1Rough = -1,
        uLitBlendMask = -1;
    int uLitAlphaTest = -1,
        uLitAlphaCutoff = -1;
    int uLitBones = -1, uLitSkinned = -1;
    int uLitLightViewProj = -1, uLitShadowMaps = -1, uLitShadowAtlas = -1, uLitShadowEnabled = -1;
    int uLitShadowTexel0 = -1, uLitShadowTexel1 = -1, uLitShadowSplits = -1;
    int uLitSpotShadowTexel = -1, uLitSpotShadowCount = -1, uLitSpotShadowMat = -1, uLitSpotShadowRect = -1;
    int uLitSsrWeight = -1;
    int uShadowModel = -1, uShadowLightViewProj = -1, uShadowSkinned = -1, uShadowBones = -1;
    int uShadowDiffuse = -1, uShadowHasDiffuse = -1, uShadowOpacityMap = -1, uShadowHasOpacityMap = -1;
    int uShadowAlphaTest = -1, uShadowAlphaCutoff = -1;
    int uLitPointCount = -1, uLitPointPosRadius = -1, uLitPointColor = -1;
    int uLitSpotCount = -1, uLitSpotPosRadius = -1, uLitSpotDirCos = -1, uLitSpotColor = -1;
    int uSkyForward = -1, uSkyRight = -1, uSkyUp = -1, uSkyTanHalfFov = -1, uSkyAspect = -1;
    int uSkyZenith = -1, uSkyHorizon = -1, uSkyGround = -1, uSkyFogColor = -1;
    int uSkySpaceMode = -1, uSkyPlanetDir = -1, uSkyPlanetColor = -1, uSkyPlanetRadius = -1;
    int uSkySpaceWarp = -1;
    int uSkySunDir = -1, uSkySunColor = -1, uSkyDayFactor = -1, uSkyCloudCover = -1;
    int uSkyMoonRed = -1, uSkyTime = -1;
    int uWaterViewProj = -1, uWaterCenter = -1, uWaterHalfExtent = -1, uWaterY = -1, uWaterCameraPos = -1;
    int uWaterColor = -1, uWaterFogColor = -1, uWaterFogStart = -1, uWaterFogEnd = -1;
    int uWaterSkyZenith = -1, uWaterSkyHorizon = -1, uWaterSunDir = -1, uWaterSunColor = -1;
    int uWaterTime = -1, uWaterCloudCover = -1;
    int uWeatherViewProj = -1, uWeatherCamPos = -1, uWeatherTime = -1, uWeatherKind = -1, uWeatherIntensity = -1;
    int uLitHdrOutput = -1, uSkyHdrOutput = -1, uWaterHdrOutput = -1;
    int uBloomExtractScene = -1, uBloomBlurTex = -1, uBloomBlurDir = -1;
    int uCompScene = -1, uCompBloom = -1, uCompDepth = -1, uCompGBuffer = -1, uCompTexelSize = -1;
    int uCompNear = -1, uCompFar = -1, uCompSsaoEnabled = -1;
    int uCompBloomScale = -1, uCompImgHasGrading = -1, uCompImgSatBrightContrast = -1, uCompImgTint = -1;
    int uCompInvViewProj = -1, uCompViewProj = -1, uCompCamPos = -1, uCompSsrEnabled = -1;
    int uCompSsrSkyZenith = -1, uCompSsrSkyHorizon = -1, uCompSsrGround = -1;
    int uCompWaterEnabled = -1, uCompWaterLevel = -1, uCompWaterTime = -1, uCompWaterColor = -1;
    int uCompWaterSkyZenith = -1, uCompWaterSkyHorizon = -1, uCompWaterSunDir = -1, uCompWaterSunColor = -1;
    int uCompWaterBounds = -1;
    int uVfxViewProj = -1;
    int uWeatherColor = -1;

    std::unordered_map<std::string, unsigned int> textureCache;
    std::unordered_map<std::string, uint64_t> textureBytes;
    std::unordered_map<std::string, uint64_t> textureLastUse;
    std::unordered_map<unsigned int, int> textureRefs;
    std::unordered_map<unsigned int, bool> textureIsSigned;
    std::unordered_map<unsigned int, bool> textureIsCubemap;
    const std::unordered_map<std::string, uint32_t> *archiveBa2Index = nullptr;
    const std::unordered_map<std::string, uint32_t> *archiveBsaIndex = nullptr;
    const std::unordered_set<std::string> *archiveLooseTopDirs = nullptr;
    std::string archiveLooseDataDir;
    uint64_t textureClock = 0;
    uint64_t textureBytesTotal = 0;
    uint64_t evictedTextureCount = 0;
    uint64_t textureBudgetBytes = kDefaultTextureCacheBudgetBytes;
    uint32_t maxTextureDim = 1024; // default 1024px cap to prevent 4K VRAM thrash; override via OPENCK_MAX_TEX_DIM (0 = uncapped)
    bool compressionS3tc = false;
    bool compressionRgtc = false;
    bool compressionBptc = false;
    float maxAnisotropy = 1.0f;
    size_t compressedTextureUploads = 0;
    uint64_t compressedTextureBytes = 0;
    float viewDistanceMeters = kDefaultViewDistanceMeters;
    PFNGLGETSTRINGIPROC glGetStringi = nullptr;
    std::string glVersion;
    std::string glRendererName;
    bool initialized = false;

    bool CompileProgram(const char *vsSource, const char *fsSource, unsigned int &program, std::string &error)
    {
        auto compile = [&](GLenum type, const char *source, unsigned int &shader) {
            shader = gl.glCreateShader(type);
            if (shader == 0) {
                error = "glCreateShader failed";
                return false;
            }
            gl.glShaderSource(shader, 1, &source, nullptr);
            gl.glCompileShader(shader);
            GLint ok = 0;
            gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
            if (ok == GL_FALSE) {
                char log[2048] = {};
                GLsizei length = 0;
                gl.glGetShaderInfoLog(shader, sizeof(log) - 1, &length, log);
                error = std::string("shader compile failed: ") + log;
                gl.glDeleteShader(shader);
                shader = 0;
                return false;
            }
            return true;
        };
        unsigned int vs = 0, fs = 0;
        if (!compile(GL_VERTEX_SHADER, vsSource, vs))
            return false;
        if (!compile(GL_FRAGMENT_SHADER, fsSource, fs)) {
            gl.glDeleteShader(vs);
            return false;
        }
        program = gl.glCreateProgram();
        if (program == 0) {
            error = "glCreateProgram failed";
            gl.glDeleteShader(vs);
            gl.glDeleteShader(fs);
            return false;
        }
        gl.glAttachShader(program, vs);
        gl.glAttachShader(program, fs);
        gl.glLinkProgram(program);
        gl.glDeleteShader(vs);
        gl.glDeleteShader(fs);
        GLint ok = 0;
        gl.glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok == GL_FALSE) {
            char log[2048] = {};
            GLsizei length = 0;
            gl.glGetProgramInfoLog(program, sizeof(log) - 1, &length, log);
            error = std::string("shader link failed: ") + log;
            gl.glDeleteProgram(program);
            program = 0;
            return false;
        }
        return true;
    }

    void DeleteShadowResources()
    {
        for (int i = 0; i < kShadowCascades; ++i) {
            if (shadowFbo[i] != 0) {
                gl.glDeleteFramebuffers(1, &shadowFbo[i]);
                shadowFbo[i] = 0;
            }
            if (shadowDepthTex[i] != 0) {
                glDeleteTextures(1, &shadowDepthTex[i]);
                shadowDepthTex[i] = 0;
            }
        }
    }

    bool CreateCascadeShadowResources(std::string *error)
    {
        if (shadowFbo[0] != 0) {
            gl.glDeleteFramebuffers(1, &shadowFbo[0]);
            shadowFbo[0] = 0;
        }
        if (shadowDepthTex[0] != 0) {
            glDeleteTextures(1, &shadowDepthTex[0]);
            shadowDepthTex[0] = 0;
        }
        const int sz = shadowResolution;
        glGenTextures(1, &shadowDepthTex[0]);
        glBindTexture(GL_TEXTURE_2D_ARRAY, shadowDepthTex[0]);
        gl.glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, sz, sz, 2, 0, GL_DEPTH_COMPONENT,
                        GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        gl.glGenFramebuffers(1, &shadowFbo[0]);
        gl.glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo[0]);
        gl.glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowDepthTex[0], 0, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        const GLenum status = gl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
        gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            if (error != nullptr)
                *error = "shadow cascade array framebuffer incomplete";
            if (shadowFbo[0] != 0) {
                gl.glDeleteFramebuffers(1, &shadowFbo[0]);
                shadowFbo[0] = 0;
            }
            if (shadowDepthTex[0] != 0) {
                glDeleteTextures(1, &shadowDepthTex[0]);
                shadowDepthTex[0] = 0;
            }
            return false;
        }
        return true;
    }

    void DeleteHdrResources()
    {
        if (hdrFbo != 0) {
            gl.glDeleteFramebuffers(1, &hdrFbo);
            hdrFbo = 0;
        }
        if (hdrColorTex != 0) {
            glDeleteTextures(1, &hdrColorTex);
            hdrColorTex = 0;
        }
        if (hdrNormalTex != 0) {
            glDeleteTextures(1, &hdrNormalTex);
            hdrNormalTex = 0;
        }
        if (hdrDepthTex != 0) {
            glDeleteTextures(1, &hdrDepthTex);
            hdrDepthTex = 0;
        }
        for (int i = 0; i < 2; ++i) {
            if (bloomFbo[i] != 0) {
                gl.glDeleteFramebuffers(1, &bloomFbo[i]);
                bloomFbo[i] = 0;
            }
            if (bloomTex[i] != 0) {
                glDeleteTextures(1, &bloomTex[i]);
                bloomTex[i] = 0;
            }
        }
        hdrWidth = 0;
        hdrHeight = 0;
    }

    bool EnsureHdrTargets(int w, int h)
    {
        if (!postProcessEnabled || w <= 0 || h <= 0)
            return false;
        if (hdrFbo != 0 && hdrWidth == w && hdrHeight == h)
            return true;
        DeleteHdrResources();

        glGenTextures(1, &hdrColorTex);
        glBindTexture(GL_TEXTURE_2D, hdrColorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        // G-buffer attachment 1: world normal xyz + SSR packed roughness/mask.
        glGenTextures(1, &hdrNormalTex);
        glBindTexture(GL_TEXTURE_2D, hdrNormalTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glGenTextures(1, &hdrDepthTex);
        glBindTexture(GL_TEXTURE_2D, hdrDepthTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        gl.glGenFramebuffers(1, &hdrFbo);
        gl.glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdrColorTex, 0);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, hdrNormalTex, 0);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, hdrDepthTex, 0);
        const GLenum hdrDrawBuffers[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        gl.glDrawBuffers(2, hdrDrawBuffers);
        if (gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
            DeleteHdrResources();
            return false;
        }

        const int bw = std::max(1, w / 2);
        const int bh = std::max(1, h / 2);
        for (int i = 0; i < 2; ++i) {
            glGenTextures(1, &bloomTex[i]);
            glBindTexture(GL_TEXTURE_2D, bloomTex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, bw, bh, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            gl.glGenFramebuffers(1, &bloomFbo[i]);
            gl.glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo[i]);
            gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloomTex[i], 0);
            if (gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
                DeleteHdrResources();
                return false;
            }
        }
        gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        hdrWidth = w;
        hdrHeight = h;
        return true;
    }

    void DeletePrograms()
    {
        auto del = [&](unsigned int &prog) {
            if (prog != 0) {
                gl.glDeleteProgram(prog);
                prog = 0;
            }
        };
        del(litProgram);
        del(skyProgram);
        del(waterProgram);
        del(weatherProgram);
        del(vfxProgram);
        del(shadowProgram);
        del(bloomExtractProgram);
        del(bloomBlurProgram);
        del(compositeProgram);
    }

    void DeleteCachedTexture(const std::string &key)
    {
        const auto it = textureCache.find(key);
        if (it == textureCache.end())
            return;
        const unsigned int tex = it->second;
        if (tex != 0)
            glDeleteTextures(1, &tex);
        const auto bytesIt = textureBytes.find(key);
        if (bytesIt != textureBytes.end()) {
            textureBytesTotal = textureBytesTotal >= bytesIt->second ? textureBytesTotal - bytesIt->second : 0;
            textureBytes.erase(bytesIt);
        }
        textureCache.erase(it);
        textureLastUse.erase(key);
        textureIsSigned.erase(tex);
        textureIsCubemap.erase(tex);
        ++evictedTextureCount;
    }

    void EnforceTextureBudget(const std::string &protectedKey)
    {
        if (textureBytesTotal <= textureBudgetBytes)
            return;
        std::vector<TextureCacheCandidate> candidates;
        candidates.reserve(textureCache.size());
        for (const auto &entry : textureCache) {
            TextureCacheCandidate candidate;
            candidate.key = entry.first;
            const auto bytesIt = textureBytes.find(entry.first);
            candidate.bytes = bytesIt != textureBytes.end() ? bytesIt->second : 0;
            if (entry.first == protectedKey) {
                candidate.refs = 1;
            } else {
                const auto refIt = textureRefs.find(entry.second);
                candidate.refs = refIt != textureRefs.end() ? refIt->second : 0;
            }
            candidates.push_back(std::move(candidate));
        }
        std::sort(candidates.begin(), candidates.end(), [&](const TextureCacheCandidate &a, const TextureCacheCandidate &b) {
            const auto aIt = textureLastUse.find(a.key);
            const auto bIt = textureLastUse.find(b.key);
            const uint64_t aTick = aIt != textureLastUse.end() ? aIt->second : 0;
            const uint64_t bTick = bIt != textureLastUse.end() ? bIt->second : 0;
            return aTick < bTick;
        });
        uint64_t remaining = textureBytesTotal;
        const std::vector<std::string> evicted = PlanTextureBudgetEviction(candidates, textureBudgetBytes, &remaining);
        for (const std::string &key : evicted)
            DeleteCachedTexture(key);
    }

    bool SupportsCompressedFormat(DdsCompressedFormat format) const
    {
        switch (format) {
        case DdsCompressedFormat::Bc1:
        case DdsCompressedFormat::Bc2:
        case DdsCompressedFormat::Bc3:
            return compressionS3tc;
        case DdsCompressedFormat::Bc4:
        case DdsCompressedFormat::Bc4Snorm:
        case DdsCompressedFormat::Bc5:
        case DdsCompressedFormat::Bc5Snorm:
            return compressionRgtc;
        case DdsCompressedFormat::Bc6hUf16:
        case DdsCompressedFormat::Bc6hSf16:
        case DdsCompressedFormat::Bc7:
            return compressionBptc;
        }
        return false;
    }

    static GLint CompressedInternalFormat(DdsCompressedFormat format)
    {
        switch (format) {
        case DdsCompressedFormat::Bc1:
            return GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
        case DdsCompressedFormat::Bc2:
            return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
        case DdsCompressedFormat::Bc3:
            return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
        case DdsCompressedFormat::Bc4:
            return GL_COMPRESSED_RED_RGTC1;
        case DdsCompressedFormat::Bc4Snorm:
            return GL_COMPRESSED_SIGNED_RED_RGTC1;
        case DdsCompressedFormat::Bc5:
            return GL_COMPRESSED_RG_RGTC2;
        case DdsCompressedFormat::Bc5Snorm:
            return GL_COMPRESSED_SIGNED_RG_RGTC2;
        case DdsCompressedFormat::Bc6hUf16:
            return 0x8E8F; // GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT
        case DdsCompressedFormat::Bc6hSf16:
            return 0x8E8E; // GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT
        case DdsCompressedFormat::Bc7:
            return GL_COMPRESSED_RGBA_BPTC_UNORM;
        }
        return 0;
    }

    static bool ReadTextureBytes(const std::string &path, std::vector<uint8_t> &bytes, std::string &error)
    {
        error.clear();
        std::error_code ec;
        const std::filesystem::path filePath = std::filesystem::u8path(path);
        if (!std::filesystem::is_regular_file(filePath, ec))
            return false;
        std::ifstream file(filePath, std::ios::binary);
        if (!file) {
            error = "cannot open texture '" + path + "'";
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff length = file.tellg();
        constexpr uint64_t kMaxFileBytes = 256ull * 1024ull * 1024ull;
        if (length <= 0 || static_cast<uint64_t>(length) > kMaxFileBytes) {
            error = "texture '" + path + "' has an invalid size";
            return false;
        }
        file.seekg(0, std::ios::beg);
        bytes.resize(static_cast<size_t>(length));
        if (!file.read(reinterpret_cast<char *>(bytes.data()), length)) {
            bytes.clear();
            error = "failed to read texture '" + path + "'";
            return false;
        }
        return true;
    }

    unsigned int UploadCompressedTexture(const CompressedDdsImage &compressed, const std::vector<uint8_t> &bytes,
                                         uint64_t &outBytes, std::string &error)
    {
        outBytes = 0;
        error.clear();
        if (!SupportsCompressedFormat(compressed.format)) {
            error = "compressed texture format unsupported by GPU";
            return 0;
        }
        const uint32_t startMip = SelectCompressedDdsMipStart(compressed, maxTextureDim);
        if (startMip >= compressed.mips.size()) {
            error = "compressed DDS has no usable mip levels";
            return 0;
        }
        const GLint internalFormat = CompressedInternalFormat(compressed.format);
        unsigned int tex = 0;
        glGenTextures(1, &tex);
        if (tex == 0) {
            error = "glGenTextures failed";
            return 0;
        }
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#endif
#ifndef GL_TEXTURE_CUBE_MAP_POSITIVE_X
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R 0x8072
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
        const GLenum bindTarget = compressed.isCubemap ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        glBindTexture(bindTarget, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        while (glGetError() != GL_NO_ERROR) {
        }
        uint64_t uploadedBytes = 0;
        if (compressed.isCubemap) {
            for (uint32_t face = 0; face < 6u; ++face) {
                const auto &fm = compressed.cubeFaceMips[face];
                if (startMip >= fm.size()) {
                    error = "compressed DDS cubemap missing mip chain";
                    glBindTexture(bindTarget, 0);
                    glDeleteTextures(1, &tex);
                    return 0;
                }
                for (uint32_t level = 0; startMip + level < fm.size(); ++level) {
                    const DdsCompressedMip &mip = fm[startMip + level];
                    if (mip.dataOffset > bytes.size() || mip.dataSize > bytes.size() - mip.dataOffset) {
                        error = "truncated compressed DDS cubemap mip data";
                        glBindTexture(bindTarget, 0);
                        glDeleteTextures(1, &tex);
                        return 0;
                    }
                    gl.glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, static_cast<GLint>(level),
                                              internalFormat, static_cast<GLsizei>(mip.width),
                                              static_cast<GLsizei>(mip.height), 0,
                                              static_cast<GLsizei>(mip.dataSize), bytes.data() + mip.dataOffset);
                    const GLenum glError = glGetError();
                    if (glError != GL_NO_ERROR) {
                        error = "glCompressedTexImage2D (cubemap) failed (GL error " + std::to_string(glError) + ")";
                        glBindTexture(bindTarget, 0);
                        glDeleteTextures(1, &tex);
                        return 0;
                    }
                    uploadedBytes += mip.dataSize;
                }
            }
        } else {
            for (uint32_t level = 0; startMip + level < compressed.mips.size(); ++level) {
                const DdsCompressedMip &mip = compressed.mips[startMip + level];
                if (mip.dataOffset > bytes.size() || mip.dataSize > bytes.size() - mip.dataOffset) {
                    error = "truncated compressed DDS mip data";
                    glBindTexture(bindTarget, 0);
                    glDeleteTextures(1, &tex);
                    return 0;
                }
                gl.glCompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), internalFormat,
                                          static_cast<GLsizei>(mip.width), static_cast<GLsizei>(mip.height), 0,
                                          static_cast<GLsizei>(mip.dataSize), bytes.data() + mip.dataOffset);
                const GLenum glError = glGetError();
                if (glError != GL_NO_ERROR) {
                    error = "glCompressedTexImage2D failed (GL error " + std::to_string(glError) + ")";
                    glBindTexture(bindTarget, 0);
                    glDeleteTextures(1, &tex);
                    return 0;
                }
                uploadedBytes += mip.dataSize;
            }
        }
        const uint32_t uploadedLevels = static_cast<uint32_t>(compressed.mips.size() - startMip);
        glTexParameteri(bindTarget, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(bindTarget, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(uploadedLevels - 1u));
        glTexParameteri(bindTarget, GL_TEXTURE_MIN_FILTER,
                        uploadedLevels > 1u ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(bindTarget, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (!compressed.isCubemap && uploadedLevels > 1u && maxAnisotropy > 1.0f)
            glTexParameterf(bindTarget, 0x84FEu /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, maxAnisotropy);
        if (compressed.isCubemap) {
            glTexParameteri(bindTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(bindTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(bindTarget, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        } else {
            glTexParameteri(bindTarget, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(bindTarget, GL_TEXTURE_WRAP_T, GL_REPEAT);
            if (compressed.format == DdsCompressedFormat::Bc4 ||
                compressed.format == DdsCompressedFormat::Bc4Snorm) {
                glTexParameteri(bindTarget, GL_TEXTURE_SWIZZLE_R, GL_RED);
                glTexParameteri(bindTarget, GL_TEXTURE_SWIZZLE_G, GL_RED);
                glTexParameteri(bindTarget, GL_TEXTURE_SWIZZLE_B, GL_RED);
                glTexParameteri(bindTarget, GL_TEXTURE_SWIZZLE_A, GL_ONE);
            }
        }
        textureIsSigned[tex] = (compressed.format == DdsCompressedFormat::Bc4Snorm ||
                                compressed.format == DdsCompressedFormat::Bc5Snorm);
        textureIsCubemap[tex] = compressed.isCubemap;
        glBindTexture(bindTarget, 0);
        outBytes = uploadedBytes;
        return tex;
    }

    unsigned int UploadRgbaTexture(RgbaImage &image, uint64_t &outBytes, std::string &error)
    {
        outBytes = 0;
        error.clear();
        DownsampleRgbaImage(image, maxTextureDim);
        if (image.width == 0 || image.height == 0 ||
            image.pixels.size() != size_t(image.width) * size_t(image.height) * 4u) {
            error = "decoded texture has invalid dimensions";
            return 0;
        }
        unsigned int tex = 0;
        glGenTextures(1, &tex);
        if (tex == 0) {
            error = "glGenTextures failed";
            return 0;
        }
        glBindTexture(GL_TEXTURE_2D, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        while (glGetError() != GL_NO_ERROR) {
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(image.width), GLsizei(image.height), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, image.pixels.data());
        const GLenum glError = glGetError();
        // The upload copied the RGBA8 pixels into the GL texture; release the CPU decode buffer now.
        std::vector<uint8_t>().swap(image.pixels);
        if (glError != GL_NO_ERROR) {
            error = "glTexImage2D failed (GL error " + std::to_string(glError) + ")";
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &tex);
            return 0;
        }
        gl.glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (maxAnisotropy > 1.0f)
            glTexParameterf(GL_TEXTURE_2D, 0x84FEu /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, maxAnisotropy);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glBindTexture(GL_TEXTURE_2D, 0);
        textureIsSigned[tex] = false;
        const uint64_t baseBytes = uint64_t(image.width) * uint64_t(image.height) * 4u;
        outBytes = baseBytes + baseBytes / 3u;
        return tex;
    }

    static std::string TextureCacheKey(const std::string &texturePath, const std::string &dataDir)
    {
        std::string rel = texturePath;
        std::replace(rel.begin(), rel.end(), '\\', '/');
        while (!rel.empty() && rel.front() == '/')
            rel.erase(rel.begin());
        std::string key = dataDir + "/" + rel;
        for (char &ch : key)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return key;
    }

    static std::vector<std::string> BuildTextureCandidates(const std::string &texturePath)
    {
        std::string rel = texturePath;
        std::replace(rel.begin(), rel.end(), '\\', '/');
        while (!rel.empty() && rel.front() == '/')
            rel.erase(rel.begin());
        auto withDds = [](const std::string &name) {
            if (name.size() >= 4) {
                std::string ext = name.substr(name.size() - 4);
                for (char &ch : ext)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".tga" || ext == ".bmp")
                    return name.substr(0, name.size() - 4) + ".dds";
            }
            return name;
        };
        std::vector<std::string> candidates;
        auto addBase = [&](const std::string &base) {
            if (base.empty())
                return;
            candidates.push_back(base);
            if (base.rfind("textures/", 0) != 0)
                candidates.push_back("textures/" + base);
            const std::string dds = withDds(base);
            if (dds != base) {
                candidates.push_back(dds);
                if (dds.rfind("textures/", 0) != 0)
                    candidates.push_back("textures/" + dds);
            }
        };
        std::vector<std::string> bases{rel};
        std::string lowerRel = rel;
        for (char &ch : lowerRel)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const size_t textureMarker = lowerRel.find("/textures/");
        if (textureMarker != std::string::npos)
            bases.push_back(rel.substr(textureMarker + 1));
        for (const std::string &base : bases)
            addBase(base);
        return candidates;
    }

    static std::string LowerAsciiCopy(const std::string &s)
    {
        std::string out = s;
        for (char &ch : out)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return out;
    }

    bool LooseTextureMayExist(const std::string &dataDir, const std::string &rel) const
    {
        if (archiveLooseTopDirs == nullptr || dataDir != archiveLooseDataDir)
            return true;
        const size_t slash = rel.find('/');
        if (slash == std::string::npos)
            return true;
        return archiveLooseTopDirs->find(LowerAsciiCopy(rel.substr(0, slash))) != archiveLooseTopDirs->end();
    }

    template <typename AcceptFn>
    bool LoadTextureCandidateBytes(const std::string &texturePath, const std::string &dataDir,
                                   const std::vector<BsaReader> *bsaArchives,
                                   const std::vector<Ba2Reader> *ba2Archives,
                                   std::vector<uint8_t> &outBytes, std::string &outLabel,
                                   std::string &outError, AcceptFn &&accept) const
    {
        outBytes.clear();
        outLabel.clear();
        outError.clear();
        const std::vector<std::string> candidates = BuildTextureCandidates(texturePath);
        for (const std::string &candidate : candidates) {
            if (!LooseTextureMayExist(dataDir, candidate))
                continue;
            std::string ioError;
            std::vector<uint8_t> bytes;
            if (!ReadTextureBytes(dataDir + "/" + candidate, bytes, ioError)) {
                if (!ioError.empty())
                    outError = candidate + ": " + ioError;
                continue;
            }
            const std::string label = dataDir + "/" + candidate;
            if (accept(bytes, label, outError)) {
                outBytes = std::move(bytes);
                outLabel = label;
                return true;
            }
        }
        // Match TryLoadAssetBytes/AssetExistsInWorld order: BA2 before BSA, using O(1) index when set.
        if (ba2Archives != nullptr) {
            if (archiveBa2Index != nullptr && !archiveBa2Index->empty()) {
                for (const std::string &candidate : candidates) {
                    const auto it = archiveBa2Index->find(LowerAsciiCopy(candidate));
                    if (it != archiveBa2Index->end() && it->second < ba2Archives->size()) {
                        const Ba2Reader &archive = (*ba2Archives)[it->second];
                        std::vector<uint8_t> bytes;
                        if (!archive.Extract(candidate, bytes, nullptr, maxTextureDim))
                            continue;
                        const std::string label = archive.Path() + ":" + candidate;
                        if (accept(bytes, label, outError)) {
                            outBytes = std::move(bytes);
                            outLabel = label;
                            return true;
                        }
                    }
                }
            } else {
                for (const Ba2Reader &archive : *ba2Archives) {
                    for (const std::string &candidate : candidates) {
                        std::vector<uint8_t> bytes;
                        if (!archive.Extract(candidate, bytes, nullptr, maxTextureDim))
                            continue;
                        const std::string label = archive.Path() + ":" + candidate;
                        if (accept(bytes, label, outError)) {
                            outBytes = std::move(bytes);
                            outLabel = label;
                            return true;
                        }
                    }
                }
            }
        }
        if (bsaArchives != nullptr) {
            if (archiveBsaIndex != nullptr && !archiveBsaIndex->empty()) {
                for (const std::string &candidate : candidates) {
                    const auto it = archiveBsaIndex->find(LowerAsciiCopy(candidate));
                    if (it != archiveBsaIndex->end() && it->second < bsaArchives->size()) {
                        const BsaReader &archive = (*bsaArchives)[it->second];
                        std::vector<uint8_t> bytes;
                        if (!archive.Extract(candidate, bytes, nullptr))
                            continue;
                        const std::string label = archive.Path() + ":" + candidate;
                        if (accept(bytes, label, outError)) {
                            outBytes = std::move(bytes);
                            outLabel = label;
                            return true;
                        }
                    }
                }
            } else {
                for (const BsaReader &archive : *bsaArchives) {
                    for (const std::string &candidate : candidates) {
                        std::vector<uint8_t> bytes;
                        if (!archive.Extract(candidate, bytes, nullptr))
                            continue;
                        const std::string label = archive.Path() + ":" + candidate;
                        if (accept(bytes, label, outError)) {
                            outBytes = std::move(bytes);
                            outLabel = label;
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    unsigned int ResolveTexture(const std::string &texturePath, const std::string &dataDir,
                                const std::vector<BsaReader> *bsaArchives = nullptr,
                                const std::vector<Ba2Reader> *ba2Archives = nullptr,
                                bool logMissing = true)
    {
        if (texturePath.empty())
            return 0;
        const std::string key = TextureCacheKey(texturePath, dataDir);
        auto it = textureCache.find(key);
        if (it != textureCache.end()) {
            textureLastUse[key] = ++textureClock;
            return it->second;
        }
        unsigned int tex = 0;
        uint64_t uploadedBytes = 0;
        bool compressedUpload = false;
        std::string error;
        auto uploadBytes = [&](const std::vector<uint8_t> &bytes, const std::string &label, std::string &errOut) -> bool {
            CompressedDdsImage compressed;
            std::string parseError;
            if (ParseCompressedDds(bytes.data(), bytes.size(), compressed, parseError) &&
                SupportsCompressedFormat(compressed.format)) {
                std::string uploadError;
                uint64_t candidateBytes = 0;
                const unsigned int candidateTex =
                    UploadCompressedTexture(compressed, bytes, candidateBytes, uploadError);
                if (candidateTex != 0) {
                    tex = candidateTex;
                    uploadedBytes = candidateBytes;
                    compressedUpload = true;
                    errOut.clear();
                    return true;
                }
                errOut = label + ": " + uploadError;
            }
            RgbaImage decoded;
            std::string decodeError;
            if (DecodeTextureMemory(bytes.data(), bytes.size(), decoded, decodeError)) {
                std::string uploadError;
                uint64_t candidateBytes = 0;
                const unsigned int candidateTex = UploadRgbaTexture(decoded, candidateBytes, uploadError);
                if (candidateTex != 0) {
                    tex = candidateTex;
                    uploadedBytes = candidateBytes;
                    compressedUpload = false;
                    errOut.clear();
                    return true;
                }
                errOut = label + ": " + uploadError;
                return false;
            }
            errOut = label + ": " + (!parseError.empty() ? parseError : decodeError);
            return false;
        };

        std::vector<uint8_t> bytes;
        std::string label;
        const bool loaded = LoadTextureCandidateBytes(texturePath, dataDir, bsaArchives, ba2Archives,
                                                      bytes, label, error, uploadBytes);
        if (!loaded) {
            if (logMissing) {
                std::fprintf(stderr, "openck_engine: texture skipped: %s\n",
                             error.empty() ? (texturePath + " (not found)").c_str() : error.c_str());
            }
            textureCache[key] = 0;
            textureBytes[key] = 0;
            textureLastUse[key] = ++textureClock;
            return 0;
        }
        textureCache[key] = tex;
        textureBytes[key] = uploadedBytes;
        textureBytesTotal += uploadedBytes;
        if (compressedUpload) {
            ++compressedTextureUploads;
            compressedTextureBytes += uploadedBytes;
        }
        textureLastUse[key] = ++textureClock;
        EnforceTextureBudget(key);
        return tex;
    }
};

GlRenderer::GlRenderer() : mImpl(std::make_unique<Impl>())
{
#ifdef _WIN32
    char *budgetMb = nullptr;
    size_t budgetLength = 0;
    if (_dupenv_s(&budgetMb, &budgetLength, "OPENCK_TEXTURE_CACHE_MB") == 0 && budgetMb != nullptr) {
        mImpl->textureBudgetBytes = ParseTextureCacheBudgetBytes(budgetMb);
        std::free(budgetMb);
    }
    char *maxDimText = nullptr;
    size_t maxDimLength = 0;
    if (_dupenv_s(&maxDimText, &maxDimLength, "OPENCK_MAX_TEX_DIM") == 0 && maxDimText != nullptr) {
        mImpl->maxTextureDim = ParseMaxTextureDim(maxDimText);
        std::free(maxDimText);
    }
#else
    mImpl->textureBudgetBytes = ParseTextureCacheBudgetBytes(std::getenv("OPENCK_TEXTURE_CACHE_MB"));
    mImpl->maxTextureDim = ParseMaxTextureDim(std::getenv("OPENCK_MAX_TEX_DIM"));
#endif
}
GlRenderer::~GlRenderer() { Shutdown(); }

bool GlRenderer::Initialize(std::string &error)
{
    error.clear();
    if (mImpl->initialized)
        return true;
    if (!mImpl->gl.Load(error))
        return false;
    auto glString = [](GLenum name) {
        const GLubyte *s = glGetString(name);
        return s ? std::string(reinterpret_cast<const char *>(s)) : std::string();
    };
    mImpl->glVersion = glString(GL_VERSION);
    mImpl->glRendererName = glString(GL_RENDERER);
    mImpl->glGetStringi = reinterpret_cast<PFNGLGETSTRINGIPROC>(SDL_GL_GetProcAddress("glGetStringi"));
    auto hasExtension = [&](const char *target) {
        if (mImpl->glGetStringi != nullptr) {
            GLint count = 0;
            glGetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint i = 0; i < count; ++i) {
                const GLubyte *ext = mImpl->glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
                if (ext != nullptr && std::strcmp(reinterpret_cast<const char *>(ext), target) == 0)
                    return true;
            }
            return false;
        }
        const GLubyte *all = glGetString(GL_EXTENSIONS);
        if (all == nullptr)
            return false;
        const std::string list = std::string(" ") + reinterpret_cast<const char *>(all) + " ";
        return list.find(std::string(" ") + target + " ") != std::string::npos;
    };
    mImpl->compressionS3tc = hasExtension("GL_EXT_texture_compression_s3tc") ||
                             hasExtension("GL_ARB_texture_compression_s3tc");
    mImpl->compressionRgtc = hasExtension("GL_EXT_texture_compression_rgtc") ||
                             hasExtension("GL_ARB_texture_compression_rgtc");
    mImpl->compressionBptc = hasExtension("GL_ARB_texture_compression_bptc") ||
                             hasExtension("GL_EXT_texture_compression_bptc");
    if (hasExtension("GL_EXT_texture_filter_anisotropic") ||
        hasExtension("GL_ARB_texture_filter_anisotropic")) {
        GLfloat gpuMaxAniso = 1.0f;
        glGetFloatv(0x84FFu /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &gpuMaxAniso);
        if (std::isfinite(gpuMaxAniso) && gpuMaxAniso > 1.0f)
            mImpl->maxAnisotropy = std::clamp(gpuMaxAniso, 1.0f, 16.0f);
    }
    std::printf("texture compression: s3tc=%d rgtc=%d bptc=%d max_tex_dim=%u aniso=%.0fx\n",
                mImpl->compressionS3tc ? 1 : 0, mImpl->compressionRgtc ? 1 : 0,
                mImpl->compressionBptc ? 1 : 0, mImpl->maxTextureDim, mImpl->maxAnisotropy);

    if (!mImpl->CompileProgram(kLitVertexShader, kLitFragmentShader, mImpl->litProgram, error) ||
        !mImpl->CompileProgram(kSkyVertexShader, kSkyFragmentShader, mImpl->skyProgram, error) ||
        !mImpl->CompileProgram(kWaterVertexShader, kWaterFragmentShader, mImpl->waterProgram, error) ||
        !mImpl->CompileProgram(kWeatherVertexShader, kWeatherFragmentShader, mImpl->weatherProgram, error) ||
        !mImpl->CompileProgram(kVfxVertexShader, kVfxFragmentShader, mImpl->vfxProgram, error) ||
        !mImpl->CompileProgram(kShadowVertexShader, kShadowFragmentShader, mImpl->shadowProgram, error) ||
        !mImpl->CompileProgram(kPostVertexShader, kBloomExtractFragmentShader, mImpl->bloomExtractProgram, error) ||
        !mImpl->CompileProgram(kPostVertexShader, kBloomBlurFragmentShader, mImpl->bloomBlurProgram, error) ||
        !mImpl->CompileProgram(kPostVertexShader, kCompositeFragmentShader, mImpl->compositeProgram, error)) {
        mImpl->DeletePrograms();
        return false;
    }
    bool disablePost = false;
#ifdef _WIN32
    char *noPostBuf = nullptr;
    size_t noPostLen = 0;
    if (_dupenv_s(&noPostBuf, &noPostLen, "OPENCK_NO_POSTPROCESS") == 0 && noPostBuf != nullptr) {
        disablePost = (noPostBuf[0] != '\0' && noPostBuf[0] != '0');
        std::free(noPostBuf);
    }
#else
    const char *noPost = std::getenv("OPENCK_NO_POSTPROCESS");
    disablePost = (noPost != nullptr && noPost[0] != '\0' && noPost[0] != '0');
#endif
    mImpl->postProcessEnabled = !disablePost;
    // Directional shadow cascades: 2-layer depth array (uses one texture unit), resolution configurable.
    {
        std::string shadowError;
        if (!mImpl->CreateCascadeShadowResources(&shadowError)) {
            error = shadowError;
            mImpl->DeleteShadowResources();
            mImpl->DeletePrograms();
            return false;
        }
    }
    // Primary local spot shadow atlas: two 512x512 depth maps side by side.
    {
        glGenTextures(1, &mImpl->shadowDepthTex[1]);
        glBindTexture(GL_TEXTURE_2D, mImpl->shadowDepthTex[1]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kSpotShadowAtlasWidth, kSpotShadowAtlasHeight, 0,
                     GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        mImpl->gl.glGenFramebuffers(1, &mImpl->shadowFbo[1]);
        mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->shadowFbo[1]);
        mImpl->gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                                         mImpl->shadowDepthTex[1], 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        const GLenum status = mImpl->gl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
        mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            error = "spot shadow atlas framebuffer incomplete";
            mImpl->DeleteShadowResources();
            mImpl->DeletePrograms();
            return false;
        }
    }
    // Bone palette texel buffer (RGBA32F, 4 texels per mat4) bound to texture unit 15.
    glGenTextures(1, &mImpl->bonePaletteTex);
    glBindTexture(GL_TEXTURE_BUFFER, mImpl->bonePaletteTex);
    mImpl->gl.glGenBuffers(1, &mImpl->bonePaletteBuffer);
    mImpl->gl.glBindBuffer(GL_TEXTURE_BUFFER, mImpl->bonePaletteBuffer);
    mImpl->gl.glBufferData(GL_TEXTURE_BUFFER, GLsizeiptr(64 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    mImpl->gl.glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, mImpl->bonePaletteBuffer);
    mImpl->gl.glBindBuffer(GL_TEXTURE_BUFFER, 0);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    mImpl->gl.glGenVertexArrays(1, &mImpl->skyVao);
    mImpl->gl.glGenVertexArrays(1, &mImpl->weatherVao);
    mImpl->gl.glGenBuffers(1, &mImpl->weatherVbo);
    mImpl->gl.glGenVertexArrays(1, &mImpl->vfxVao);
    mImpl->gl.glGenBuffers(1, &mImpl->vfxVbo);
    {
        mImpl->gl.glBindVertexArray(mImpl->vfxVao);
        mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, mImpl->vfxVbo);
        mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(8 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
        mImpl->gl.glEnableVertexAttribArray(0);
        mImpl->gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                                        reinterpret_cast<const void *>(0));
        mImpl->gl.glEnableVertexAttribArray(1);
        mImpl->gl.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                                        reinterpret_cast<const void *>(3 * sizeof(float)));
        mImpl->gl.glEnableVertexAttribArray(2);
        mImpl->gl.glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                                        reinterpret_cast<const void *>(7 * sizeof(float)));
        mImpl->gl.glBindVertexArray(0);
    }
    {
        std::vector<float> seeds;
        seeds.reserve(900 * 4);
        uint32_t state = 0x1234567u;
        for (int i = 0; i < 900 * 4; ++i) {
            state = state * 1664525u + 1013904223u;
            seeds.push_back(static_cast<float>((state >> 8) & 0xffffu) / 65535.0f);
        }
        mImpl->gl.glBindVertexArray(mImpl->weatherVao);
        mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, mImpl->weatherVbo);
        mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(seeds.size() * sizeof(float)), seeds.data(), GL_STATIC_DRAW);
        mImpl->gl.glEnableVertexAttribArray(0);
        mImpl->gl.glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void *>(0));
        mImpl->gl.glBindVertexArray(0);
        mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    mImpl->uLitModel = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uModel");
    mImpl->uLitViewProj = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uViewProj");
    mImpl->uLitCameraPos = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uCameraPos");
    mImpl->uLitSunDir = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSunDir");
    mImpl->uLitSunColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSunColor");
    mImpl->uLitAmbient = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uAmbient");
    mImpl->uLitHasDalc = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasDalc");
    mImpl->uLitDalcColors = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uDalcColors[0]");
    mImpl->uLitFogColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogColor");
    mImpl->uLitSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSkyZenith");
    mImpl->uLitSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSkyHorizon");
    mImpl->uLitGroundColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uGroundColor");
    mImpl->uLitFogStart = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogStart");
    mImpl->uLitFogEnd = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogEnd");
    mImpl->uLitVoliEnabled = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uVoliEnabled");
    mImpl->uLitVoliAlbedo = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uVoliAlbedo");
    mImpl->uLitVoliAniso = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uVoliAniso");
    mImpl->uLitDiffuse = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uDiffuse");
    mImpl->uLitHasDiffuse = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasDiffuse");
    mImpl->uLitNormalMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uNormalMap");
    mImpl->uLitHasNormalMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasNormalMap");
    mImpl->uLitNormalMapSigned = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uNormalMapSigned");
    mImpl->uLitNormalMapModelSpace = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uNormalMapModelSpace");
    mImpl->uLitRoughnessMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uRoughnessMap");
    mImpl->uLitHasRoughnessMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasRoughnessMap");
    mImpl->uLitMetalnessMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uMetalnessMap");
    mImpl->uLitHasMetalnessMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasMetalnessMap");
    mImpl->uLitAoMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uAoMap");
    mImpl->uLitHasAoMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasAoMap");
    mImpl->uLitEmissiveMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uEmissiveMap");
    mImpl->uLitHasEmissiveMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasEmissiveMap");
    mImpl->uLitOpacityMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uOpacityMap");
    mImpl->uLitHasOpacityMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasOpacityMap");
    mImpl->uLitEnvCubeMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uEnvCubeMap");
    mImpl->uLitHasEnvCubeMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasEnvCubeMap");
    mImpl->uLitEnvMaskMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uEnvMaskMap");
    mImpl->uLitHasEnvMaskMap = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasEnvMaskMap");
    mImpl->uLitEnvMapScale = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uEnvMapScale");
    mImpl->uLitBaseTint = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uBaseTint");
    mImpl->uLitBaseTintMode = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uBaseTintMode");
    mImpl->uLitLayer1BlendMode = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1BlendMode");
    mImpl->uLitLayer1UvScaleOffset = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1UvScaleOffset");
    mImpl->uLitLayer1Diffuse = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1Diffuse");
    mImpl->uLitLayer1Normal = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1Normal");
    mImpl->uLitHasLayer1Normal = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasLayer1Normal");
    mImpl->uLitLayer1NormalSigned = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1NormalSigned");
    mImpl->uLitLayer1Rough = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLayer1Rough");
    mImpl->uLitHasLayer1Rough = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasLayer1Rough");
    mImpl->uLitBlendMask = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uBlendMask");
    mImpl->uLitAlphaTest = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uAlphaTest");
    mImpl->uLitAlphaCutoff = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uAlphaCutoff");
    mImpl->uLitBones = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uBonePaletteTex");
    mImpl->uLitSkinned = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSkinned");
    mImpl->uLitLightViewProj = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uLightViewProj[0]");
    mImpl->uLitShadowMaps = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowMaps");
    mImpl->uLitShadowAtlas = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowAtlas");
    mImpl->uLitShadowEnabled = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowEnabled");
    mImpl->uLitShadowTexel0 = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowTexel0");
    mImpl->uLitShadowTexel1 = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowTexel1");
    mImpl->uLitShadowSplits = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uShadowSplits");
    mImpl->uLitSpotShadowTexel = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotShadowTexel");
    mImpl->uLitSpotShadowCount = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotShadowCount");
    mImpl->uLitSpotShadowMat = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotShadowMat[0]");
    mImpl->uLitSpotShadowRect = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotShadowRect[0]");
    mImpl->uLitSsrWeight = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSsrWeight");
    mImpl->uShadowModel = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uModel");
    mImpl->uShadowLightViewProj = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uLightViewProj");
    mImpl->uShadowBones = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uBonePaletteTex");
    mImpl->uShadowSkinned = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uSkinned");
    mImpl->uShadowDiffuse = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uDiffuse");
    mImpl->uShadowHasDiffuse = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uHasDiffuse");
    mImpl->uShadowOpacityMap = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uOpacityMap");
    mImpl->uShadowHasOpacityMap = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uHasOpacityMap");
    mImpl->uShadowAlphaTest = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uAlphaTest");
    mImpl->uShadowAlphaCutoff = mImpl->gl.glGetUniformLocation(mImpl->shadowProgram, "uAlphaCutoff");
    mImpl->uLitPointCount = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uPointLightCount");
    mImpl->uLitPointPosRadius = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uPointLightPosRadius[0]");
    mImpl->uLitPointColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uPointLightColor[0]");
    mImpl->uLitSpotCount = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotLightCount");
    mImpl->uLitSpotPosRadius = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotLightPosRadius[0]");
    mImpl->uLitSpotDirCos = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotLightDirCos[0]");
    mImpl->uLitSpotColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSpotLightColor[0]");
    mImpl->uSkyForward = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamForward");
    mImpl->uSkyRight = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamRight");
    mImpl->uSkyUp = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamUp");
    mImpl->uSkyTanHalfFov = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uTanHalfFov");
    mImpl->uSkyAspect = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uAspect");
    mImpl->uSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSkyZenith");
    mImpl->uSkySpaceMode = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSpaceMode");
    mImpl->uSkyPlanetDir = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uPlanetDir");
    mImpl->uSkyPlanetColor = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uPlanetColor");
    mImpl->uSkyPlanetRadius = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uPlanetRadius");
    mImpl->uSkySpaceWarp = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSpaceWarp");
    mImpl->uSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSkyHorizon");
    mImpl->uSkyGround = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uGroundColor");
    mImpl->uSkyFogColor = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uFogColor");
    mImpl->uSkySunDir = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSunDir");
    mImpl->uSkySunColor = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSunColor");
    mImpl->uSkyDayFactor = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uDayFactor");
    mImpl->uSkyCloudCover = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCloudCover");
    mImpl->uSkyMoonRed = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uMoonRed");
    mImpl->uSkyTime = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uTime");
    mImpl->uWaterViewProj = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uViewProj");
    mImpl->uWaterCenter = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uCenter");
    mImpl->uWaterHalfExtent = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uHalfExtent");
    mImpl->uWaterY = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uWaterY");
    mImpl->uWaterCameraPos = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uCameraPos");
    mImpl->uWaterColor = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uWaterColor");
    mImpl->uWaterFogColor = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogColor");
    mImpl->uWaterFogStart = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogStart");
    mImpl->uWaterFogEnd = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogEnd");
    mImpl->uWaterSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uSkyZenith");
    mImpl->uWaterSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uSkyHorizon");
    mImpl->uWaterSunDir = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uSunDir");
    mImpl->uWaterSunColor = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uSunColor");
    mImpl->uWaterTime = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uTime");
    mImpl->uWaterCloudCover = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uCloudCover");
    mImpl->uWeatherViewProj = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uViewProj");
    mImpl->uWeatherCamPos = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uCamPos");
    mImpl->uWeatherTime = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uTime");
    mImpl->uWeatherKind = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uKind");
    mImpl->uWeatherIntensity = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uIntensity");
    mImpl->uVfxViewProj = mImpl->gl.glGetUniformLocation(mImpl->vfxProgram, "uViewProj");
    mImpl->uWeatherColor = mImpl->gl.glGetUniformLocation(mImpl->weatherProgram, "uColor");
    mImpl->uLitHdrOutput = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHdrOutput");
    mImpl->uSkyHdrOutput = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uHdrOutput");
    mImpl->uWaterHdrOutput = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uHdrOutput");
    mImpl->uBloomExtractScene = mImpl->gl.glGetUniformLocation(mImpl->bloomExtractProgram, "uScene");
    mImpl->uBloomBlurTex = mImpl->gl.glGetUniformLocation(mImpl->bloomBlurProgram, "uTex");
    mImpl->uBloomBlurDir = mImpl->gl.glGetUniformLocation(mImpl->bloomBlurProgram, "uDir");
    mImpl->uCompScene = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uScene");
    mImpl->uCompBloom = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uBloom");
    mImpl->uCompDepth = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uDepth");
    mImpl->uCompGBuffer = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uGBuffer");
    mImpl->uCompTexelSize = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uTexelSize");
    mImpl->uCompNear = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uNear");
    mImpl->uCompFar = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uFar");
    mImpl->uCompSsaoEnabled = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uSsaoEnabled");
    mImpl->uCompBloomScale = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uBloomScale");
    mImpl->uCompImgHasGrading = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uImgHasGrading");
    mImpl->uCompImgSatBrightContrast = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uImgSatBrightContrast");
    mImpl->uCompImgTint = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uImgTint");
    mImpl->uCompInvViewProj = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uInvViewProj");
    mImpl->uCompViewProj = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uViewProj");
    mImpl->uCompCamPos = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uCamPos");
    mImpl->uCompSsrEnabled = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uSsrEnabled");
    mImpl->uCompSsrSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uSsrSkyZenith");
    mImpl->uCompSsrSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uSsrSkyHorizon");
    mImpl->uCompSsrGround = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uSsrGround");
    mImpl->uCompWaterEnabled = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterEnabled");
    mImpl->uCompWaterLevel = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterLevel");
    mImpl->uCompWaterTime = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterTime");
    mImpl->uCompWaterColor = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterColor");
    mImpl->uCompWaterSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterSkyZenith");
    mImpl->uCompWaterSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterSkyHorizon");
    mImpl->uCompWaterSunDir = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterSunDir");
    mImpl->uCompWaterSunColor = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterSunColor");
    mImpl->uCompWaterBounds = mImpl->gl.glGetUniformLocation(mImpl->compositeProgram, "uWaterBounds");

    // 1x1 white texture for untextured ranges.
    const uint8_t white[4] = {255, 255, 255, 255};
    glGenTextures(1, &mImpl->whiteTexture);
    glBindTexture(GL_TEXTURE_2D, mImpl->whiteTexture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    const uint8_t flatNormal[4] = {128, 128, 255, 255};
    glGenTextures(1, &mImpl->defaultNormalTexture);
    glBindTexture(GL_TEXTURE_2D, mImpl->defaultNormalTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, flatNormal);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#endif
#ifndef GL_TEXTURE_CUBE_MAP_POSITIVE_X
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#endif
#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R 0x8072
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
    glGenTextures(1, &mImpl->blackCubeTexture);
    glBindTexture(GL_TEXTURE_CUBE_MAP, mImpl->blackCubeTexture);
    const unsigned char black[4] = {0, 0, 0, 255};
    for (int face = 0; face < 6; ++face)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    mImpl->initialized = true;
    return true;
}

bool GlRenderer::SetShadowResolution(int resolution, std::string *error)
{
    const int clamped = ClampShadowResolution(resolution);
    if (!mImpl->initialized) {
        mImpl->shadowResolution = clamped;
        return true;
    }
    if (mImpl->shadowResolution == clamped && mImpl->shadowFbo[0] != 0)
        return true;
    const int previous = mImpl->shadowResolution;
    mImpl->shadowResolution = clamped;
    std::string err;
    if (!mImpl->CreateCascadeShadowResources(&err)) {
        mImpl->shadowResolution = previous;
        std::string ignored;
        (void)mImpl->CreateCascadeShadowResources(&ignored);
        if (error != nullptr)
            *error = err;
        return false;
    }
    return true;
}

int GlRenderer::ShadowResolution() const { return mImpl->shadowResolution; }

void GlRenderer::Shutdown()
{
    if (!mImpl || !mImpl->initialized)
        return;
    for (auto &entry : mImpl->textureCache) {
        if (entry.second != 0)
            glDeleteTextures(1, &entry.second);
    }
    mImpl->textureCache.clear();
    mImpl->textureBytes.clear();
    mImpl->textureLastUse.clear();
    mImpl->textureRefs.clear();
    mImpl->textureIsSigned.clear();
    mImpl->textureIsCubemap.clear();
    mImpl->textureBytesTotal = 0;
    mImpl->textureClock = 0;
    if (mImpl->whiteTexture != 0) {
        glDeleteTextures(1, &mImpl->whiteTexture);
        mImpl->whiteTexture = 0;
    }
    if (mImpl->defaultNormalTexture != 0) {
        glDeleteTextures(1, &mImpl->defaultNormalTexture);
        mImpl->defaultNormalTexture = 0;
    }
    if (mImpl->bonePaletteTex != 0) {
        glDeleteTextures(1, &mImpl->bonePaletteTex);
        mImpl->bonePaletteTex = 0;
    }
    if (mImpl->bonePaletteBuffer != 0) {
        mImpl->gl.glDeleteBuffers(1, &mImpl->bonePaletteBuffer);
        mImpl->bonePaletteBuffer = 0;
    }
    if (mImpl->blackCubeTexture != 0) {
        glDeleteTextures(1, &mImpl->blackCubeTexture);
        mImpl->blackCubeTexture = 0;
    }
    if (mImpl->skyVao != 0) {
        mImpl->gl.glDeleteVertexArrays(1, &mImpl->skyVao);
        mImpl->skyVao = 0;
    }
    if (mImpl->weatherVao != 0) {
        mImpl->gl.glDeleteVertexArrays(1, &mImpl->weatherVao);
        mImpl->weatherVao = 0;
    }
    if (mImpl->weatherVbo != 0) {
        mImpl->gl.glDeleteBuffers(1, &mImpl->weatherVbo);
        mImpl->weatherVbo = 0;
    }
    if (mImpl->vfxVbo != 0) {
        mImpl->gl.glDeleteBuffers(1, &mImpl->vfxVbo);
        mImpl->vfxVbo = 0;
    }
    if (mImpl->vfxVao != 0) {
        mImpl->gl.glDeleteVertexArrays(1, &mImpl->vfxVao);
        mImpl->vfxVao = 0;
    }
    mImpl->DeletePrograms();
    mImpl->DeleteShadowResources();
    mImpl->DeleteHdrResources();
    mImpl->initialized = false;
}

bool GlRenderer::CreateModelMesh(const NifModel &model, const std::string &dataDir, RenderMesh &out, std::string &error,
                                 const std::vector<BsaReader> *bsaArchives,
                                 const std::vector<Ba2Reader> *ba2Archives)
{
    out = RenderMesh{};
    error.clear();
    if (!mImpl->initialized) {
        error = "renderer is not initialized";
        return false;
    }
    static_assert(sizeof(NifVertex) == 16 * sizeof(float), "NifVertex must be tightly packed");
    if (model.vertices.empty() || model.indices.empty()) {
        error = "model has no geometry";
        return false;
    }
    if (model.vertices.size() > size_t(std::numeric_limits<uint32_t>::max())) {
        error = "model vertex buffer too large";
        return false;
    }
    {
        Vec3 minP{model.vertices[0].px, model.vertices[0].py, model.vertices[0].pz};
        Vec3 maxP = minP;
        for (const NifVertex &v : model.vertices) {
            minP.x = std::min(minP.x, v.px);
            minP.y = std::min(minP.y, v.py);
            minP.z = std::min(minP.z, v.pz);
            maxP.x = std::max(maxP.x, v.px);
            maxP.y = std::max(maxP.y, v.py);
            maxP.z = std::max(maxP.z, v.pz);
        }
        out.boundsCenter = {(minP.x + maxP.x) * 0.5f, (minP.y + maxP.y) * 0.5f, (minP.z + maxP.z) * 0.5f};
        float maxDistSq = 0.0f;
        for (const NifVertex &v : model.vertices) {
            const float dx = v.px - out.boundsCenter.x;
            const float dy = v.py - out.boundsCenter.y;
            const float dz = v.pz - out.boundsCenter.z;
            maxDistSq = std::max(maxDistSq, dx * dx + dy * dy + dz * dz);
        }
        out.boundsRadius = std::sqrt(maxDistSq);
    }

    mImpl->gl.glGenVertexArrays(1, &out.vao);
    mImpl->gl.glGenBuffers(1, &out.vbo);
    mImpl->gl.glGenBuffers(1, &out.ebo);
    mImpl->gl.glBindVertexArray(out.vao);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
    mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(model.vertices.size() * sizeof(NifVertex)), model.vertices.data(),
                           GL_STATIC_DRAW);
    mImpl->gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ebo);
    mImpl->gl.glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(model.indices.size() * sizeof(uint32_t)),
                           model.indices.data(), GL_STATIC_DRAW);
    const GLsizei stride = GLsizei(sizeof(NifVertex));
    mImpl->gl.glEnableVertexAttribArray(0);
    mImpl->gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(0));
    mImpl->gl.glEnableVertexAttribArray(1);
    mImpl->gl.glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(12));
    mImpl->gl.glEnableVertexAttribArray(2);
    mImpl->gl.glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(24));
    mImpl->gl.glEnableVertexAttribArray(3);
    mImpl->gl.glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(40));
    mImpl->gl.glEnableVertexAttribArray(6);
    mImpl->gl.glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(48));
    mImpl->gl.glBindVertexArray(0);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    mImpl->gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    const bool hasDetailShape = std::any_of(model.shapes.begin(), model.shapes.end(),
                                            [](const NifShape &shape) { return !shape.isLod && shape.indexCount != 0; });
    for (const NifShape &shape : model.shapes) {
        if (shape.indexCount == 0 || (hasDetailShape && shape.isLod))
            continue;
        RenderMesh::Range range;
        range.firstIndex = shape.firstIndex;
        range.indexCount = std::min<unsigned int>(shape.indexCount, static_cast<unsigned int>(model.indices.size() -
                                                                                             std::min<size_t>(shape.firstIndex, model.indices.size())));
        if (range.firstIndex >= model.indices.size())
            continue;
        range.texture = mImpl->ResolveTexture(shape.diffuseTexture, dataDir, bsaArchives, ba2Archives);
        // Pin the diffuse texture before resolving the normal map so EnforceTextureBudget
        // cannot evict (and recycle the GL handle of) range.texture during the second load.
        if (range.texture != 0)
            ++mImpl->textureRefs[range.texture];
        std::string normalPath = shape.normalTexture;
        const bool normalIsGuessed = normalPath.empty() && !shape.diffuseTexture.empty();
        if (normalIsGuessed) {
            const size_t dot = shape.diffuseTexture.find_last_of('.');
            if (dot != std::string::npos) {
                const std::string stem = shape.diffuseTexture.substr(0, dot);
                std::string lowerStem = stem;
                for (char &ch : lowerStem)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lowerStem.size() >= 6 && lowerStem.substr(lowerStem.size() - 6) == "_color")
                    normalPath = stem.substr(0, stem.size() - 6) + "_normal.dds";
                else if (lowerStem.size() < 2 || lowerStem.substr(lowerStem.size() - 2) != "_n")
                    normalPath = stem + "_n.dds";
            }
        }
        bool isMsnPath = shape.modelSpaceNormals;
        if (!normalPath.empty() && !isMsnPath) {
            std::string ln = normalPath;
            for (char &ch : ln)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (ln.size() >= 8 && ln.substr(ln.size() - 8) == "_msn.dds")
                isMsnPath = true;
        }
        range.modelSpaceNormals = isMsnPath;
        range.normalTexture = normalPath.empty()
                                  ? 0u
                                  : mImpl->ResolveTexture(normalPath, dataDir, bsaArchives, ba2Archives, !normalIsGuessed);
        if (range.normalTexture != 0) {
            ++mImpl->textureRefs[range.normalTexture];
            const auto sit = mImpl->textureIsSigned.find(range.normalTexture);
            range.normalMapSigned = (sit != mImpl->textureIsSigned.end() && sit->second);
        }
        range.roughnessTexture = shape.roughnessTexture.empty()
                                     ? 0u
                                     : mImpl->ResolveTexture(shape.roughnessTexture, dataDir, bsaArchives, ba2Archives);
        if (range.roughnessTexture != 0)
            ++mImpl->textureRefs[range.roughnessTexture];
        range.metalnessTexture = shape.metalnessTexture.empty()
                                     ? 0u
                                     : mImpl->ResolveTexture(shape.metalnessTexture, dataDir, bsaArchives, ba2Archives);
        if (range.metalnessTexture != 0)
            ++mImpl->textureRefs[range.metalnessTexture];
        range.aoTexture = shape.aoTexture.empty()
                              ? 0u
                              : mImpl->ResolveTexture(shape.aoTexture, dataDir, bsaArchives, ba2Archives);
        if (range.aoTexture != 0)
            ++mImpl->textureRefs[range.aoTexture];
        range.emissiveTexture = shape.emissiveTexture.empty()
                                    ? 0u
                                    : mImpl->ResolveTexture(shape.emissiveTexture, dataDir, bsaArchives, ba2Archives);
        if (range.emissiveTexture != 0)
            ++mImpl->textureRefs[range.emissiveTexture];
        range.opacityTexture = shape.opacityTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(shape.opacityTexture, dataDir, bsaArchives, ba2Archives);
        if (range.opacityTexture != 0)
            ++mImpl->textureRefs[range.opacityTexture];
        range.envCubeTexture = shape.envCubeTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(shape.envCubeTexture, dataDir, bsaArchives, ba2Archives);
        if (range.envCubeTexture != 0) {
            const auto cit = mImpl->textureIsCubemap.find(range.envCubeTexture);
            if (cit == mImpl->textureIsCubemap.end() || !cit->second)
                range.envCubeTexture = 0u;
            else
                ++mImpl->textureRefs[range.envCubeTexture];
        }
        range.envMaskTexture = shape.envMaskTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(shape.envMaskTexture, dataDir, bsaArchives, ba2Archives);
        if (range.envMaskTexture != 0)
            ++mImpl->textureRefs[range.envMaskTexture];
        range.envMapScale = shape.envMapScale;
        range.baseTint[0] = shape.baseTint[0];
        range.baseTint[1] = shape.baseTint[1];
        range.baseTint[2] = shape.baseTint[2];
        range.baseTintWeight = shape.baseTintWeight;
        range.baseTintMode = shape.hasBaseTint ? (shape.baseTintIsLerp ? 2 : 1) : 0;
        if (shape.hasLayer1 && !shape.layer1Diffuse.empty()) {
            range.layer1Diffuse = mImpl->ResolveTexture(shape.layer1Diffuse, dataDir, bsaArchives, ba2Archives);
            if (range.layer1Diffuse != 0)
                ++mImpl->textureRefs[range.layer1Diffuse];
            if (!shape.layer1Normal.empty()) {
                range.layer1Normal = mImpl->ResolveTexture(shape.layer1Normal, dataDir, bsaArchives, ba2Archives);
                if (range.layer1Normal != 0) {
                    ++mImpl->textureRefs[range.layer1Normal];
                    const auto l1sit = mImpl->textureIsSigned.find(range.layer1Normal);
                    range.layer1NormalSigned = (l1sit != mImpl->textureIsSigned.end() && l1sit->second);
                }
            }
            if (!shape.layer1Roughness.empty()) {
                range.layer1Rough = mImpl->ResolveTexture(shape.layer1Roughness, dataDir, bsaArchives, ba2Archives);
                if (range.layer1Rough != 0)
                    ++mImpl->textureRefs[range.layer1Rough];
            }
            if (!shape.blendMaskTexture.empty()) {
                range.blendMask = mImpl->ResolveTexture(shape.blendMaskTexture, dataDir, bsaArchives, ba2Archives);
                if (range.blendMask != 0)
                    ++mImpl->textureRefs[range.blendMask];
            }
            if (range.layer1Diffuse != 0) {
                range.layer1BlendMode = (range.blendMask != 0) ? 5u : 4u;
                range.layer1UvScaleOffset[0] = shape.layer1UvScale[0];
                range.layer1UvScaleOffset[1] = shape.layer1UvScale[1];
                range.layer1UvScaleOffset[2] = shape.layer1UvOffset[0];
                range.layer1UvScaleOffset[3] = shape.layer1UvOffset[1];
            }
        }
        range.alphaTest = shape.name.rfind("terrain_", 0) == 0 ? false : shape.alphaTest;
        range.alphaCutoff = shape.alphaThreshold;
        range.alphaBlend = shape.alphaBlend;
        range.isDecal = shape.isDecal;
        range.ssr = shape.ssr;
        range.wetnessSsr = shape.wetnessSsr;
        range.alphaSrcBlend = shape.alphaSrcBlend;
        range.alphaDstBlend = shape.alphaDstBlend;
        range.lodLevel = shape.lodLevel;
        range.twoSided = shape.twoSided;
        if (shape.lodLevel != 0)
            out.hasLodRanges = true;
        out.ranges.push_back(range);
    }
    if (out.ranges.empty()) {
        error = "model has no non-empty shape ranges";
        DestroyMesh(out);
        return false;
    }
    return true;
}

bool GlRenderer::CreateSkinnedMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                                   const std::string &diffuseTexture, const std::string &dataDir, RenderMesh &out,
                                   std::string &error, const std::vector<BsaReader> *bsaArchives,
                                   const std::vector<Ba2Reader> *ba2Archives)
{
    SkinnedMeshRange range;
    range.firstIndex = 0;
    range.indexCount = static_cast<uint32_t>(indices.size());
    range.diffuseTexture = diffuseTexture;
    return CreateSkinnedModelMesh(vertices, indices, {range}, dataDir, out, error, bsaArchives, ba2Archives);
}

bool GlRenderer::CreateSkinnedModelMesh(const std::vector<SkinnedVertex> &vertices,
                                        const std::vector<uint32_t> &indices,
                                        const std::vector<SkinnedMeshRange> &ranges, const std::string &dataDir,
                                        RenderMesh &out, std::string &error,
                                        const std::vector<BsaReader> *bsaArchives,
                                        const std::vector<Ba2Reader> *ba2Archives)
{
    out = RenderMesh{};
    error.clear();
    if (!mImpl->initialized) {
        error = "renderer is not initialized";
        return false;
    }
    static_assert(sizeof(SkinnedVertex) == 96, "SkinnedVertex layout must be 96 bytes");
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0) {
        error = "skinned mesh needs vertices and a non-empty multiple of 3 indices";
        return false;
    }
    for (uint32_t idx : indices) {
        if (idx >= vertices.size()) {
            error = "skinned mesh index out of range";
            return false;
        }
    }
    // Bone palette is stored in an RGBA32F texel buffer (4 texels per mat4), so there is no
    // 240-bone uniform limit; accept arbitrary skeleton sizes with a sanity cap.
    constexpr uint32_t kMaxBoneIndex = 1u << 20;
    std::vector<SkinnedVertex> sanitized = vertices;
    int maxBoneIndex = -1;
    for (SkinnedVertex &v : sanitized) {
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            float &w = v.boneWeights[k];
            if (!std::isfinite(w) || w <= 0.0f) {
                w = 0.0f;
                v.boneIndices[k] = 0;
            } else {
                if (v.boneIndices[k] >= kMaxBoneIndex) {
                    error = "skinned vertex bone index out of range";
                    return false;
                }
                maxBoneIndex = std::max(maxBoneIndex, static_cast<int>(v.boneIndices[k]));
                sum += w;
            }
        }
        if (sum <= 1.0e-8f) {
            v.boneIndices[0] = 0;
            v.boneWeights[0] = 1.0f;
            v.boneWeights[1] = v.boneWeights[2] = v.boneWeights[3] = 0.0f;
            maxBoneIndex = std::max(maxBoneIndex, 0);
        } else {
            for (float &w : v.boneWeights)
                w /= sum;
        }
    }

    mImpl->gl.glGenVertexArrays(1, &out.vao);
    mImpl->gl.glGenBuffers(1, &out.vbo);
    mImpl->gl.glGenBuffers(1, &out.ebo);
    mImpl->gl.glBindVertexArray(out.vao);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
    mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sanitized.size() * sizeof(SkinnedVertex)), sanitized.data(),
                           GL_STATIC_DRAW);
    mImpl->gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ebo);
    mImpl->gl.glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indices.size() * sizeof(uint32_t)), indices.data(),
                           GL_STATIC_DRAW);
    const GLsizei stride = GLsizei(sizeof(SkinnedVertex));
    mImpl->gl.glEnableVertexAttribArray(0);
    mImpl->gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(0));
    mImpl->gl.glEnableVertexAttribArray(1);
    mImpl->gl.glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(12));
    mImpl->gl.glEnableVertexAttribArray(2);
    mImpl->gl.glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(24));
    mImpl->gl.glEnableVertexAttribArray(3);
    mImpl->gl.glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(40));
    mImpl->gl.glEnableVertexAttribArray(6);
    mImpl->gl.glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(48));
    mImpl->gl.glEnableVertexAttribArray(4);
    mImpl->gl.glVertexAttribIPointer(4, 4, GL_UNSIGNED_INT, stride,
                                     reinterpret_cast<const void *>(offsetof(SkinnedVertex, boneIndices)));
    mImpl->gl.glEnableVertexAttribArray(5);
    mImpl->gl.glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride,
                                    reinterpret_cast<const void *>(offsetof(SkinnedVertex, boneWeights)));
    mImpl->gl.glBindVertexArray(0);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    mImpl->gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    for (const SkinnedMeshRange &srcRange : ranges) {
        if (srcRange.indexCount == 0 || srcRange.firstIndex >= indices.size())
            continue;
        RenderMesh::Range range;
        range.firstIndex = srcRange.firstIndex;
        range.indexCount = std::min<unsigned int>(
            srcRange.indexCount, static_cast<unsigned int>(indices.size() - srcRange.firstIndex));
        range.texture = mImpl->ResolveTexture(srcRange.diffuseTexture, dataDir, bsaArchives, ba2Archives);
        if (range.texture != 0)
            ++mImpl->textureRefs[range.texture];
        std::string normalPath = srcRange.normalTexture;
        const bool normalIsGuessed = normalPath.empty() && !srcRange.diffuseTexture.empty();
        if (normalIsGuessed) {
            const size_t dot = srcRange.diffuseTexture.find_last_of('.');
            if (dot != std::string::npos) {
                const std::string stem = srcRange.diffuseTexture.substr(0, dot);
                std::string lowerStem = stem;
                for (char &ch : lowerStem)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lowerStem.size() >= 6 && lowerStem.substr(lowerStem.size() - 6) == "_color")
                    normalPath = stem.substr(0, stem.size() - 6) + "_normal.dds";
                else if (lowerStem.size() < 2 || lowerStem.substr(lowerStem.size() - 2) != "_n")
                    normalPath = stem + "_n.dds";
            }
        }
        bool isMsnPath = srcRange.modelSpaceNormals;
        if (!normalPath.empty() && !isMsnPath) {
            std::string ln = normalPath;
            for (char &ch : ln)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (ln.size() >= 8 && ln.substr(ln.size() - 8) == "_msn.dds")
                isMsnPath = true;
        }
        range.modelSpaceNormals = isMsnPath;
        range.normalTexture = normalPath.empty()
                                  ? 0u
                                  : mImpl->ResolveTexture(normalPath, dataDir, bsaArchives, ba2Archives, !normalIsGuessed);
        if (range.normalTexture != 0) {
            ++mImpl->textureRefs[range.normalTexture];
            const auto sit = mImpl->textureIsSigned.find(range.normalTexture);
            range.normalMapSigned = (sit != mImpl->textureIsSigned.end() && sit->second);
        }
        range.roughnessTexture = srcRange.roughnessTexture.empty()
                                     ? 0u
                                     : mImpl->ResolveTexture(srcRange.roughnessTexture, dataDir, bsaArchives, ba2Archives);
        if (range.roughnessTexture != 0)
            ++mImpl->textureRefs[range.roughnessTexture];
        range.metalnessTexture = srcRange.metalnessTexture.empty()
                                     ? 0u
                                     : mImpl->ResolveTexture(srcRange.metalnessTexture, dataDir, bsaArchives, ba2Archives);
        if (range.metalnessTexture != 0)
            ++mImpl->textureRefs[range.metalnessTexture];
        range.aoTexture = srcRange.aoTexture.empty()
                              ? 0u
                              : mImpl->ResolveTexture(srcRange.aoTexture, dataDir, bsaArchives, ba2Archives);
        if (range.aoTexture != 0)
            ++mImpl->textureRefs[range.aoTexture];
        range.emissiveTexture = srcRange.emissiveTexture.empty()
                                    ? 0u
                                    : mImpl->ResolveTexture(srcRange.emissiveTexture, dataDir, bsaArchives, ba2Archives);
        if (range.emissiveTexture != 0)
            ++mImpl->textureRefs[range.emissiveTexture];
        range.opacityTexture = srcRange.opacityTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(srcRange.opacityTexture, dataDir, bsaArchives, ba2Archives);
        if (range.opacityTexture != 0)
            ++mImpl->textureRefs[range.opacityTexture];
        range.envCubeTexture = srcRange.envCubeTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(srcRange.envCubeTexture, dataDir, bsaArchives, ba2Archives);
        if (range.envCubeTexture != 0) {
            const auto cit = mImpl->textureIsCubemap.find(range.envCubeTexture);
            if (cit == mImpl->textureIsCubemap.end() || !cit->second)
                range.envCubeTexture = 0u;
            else
                ++mImpl->textureRefs[range.envCubeTexture];
        }
        range.envMaskTexture = srcRange.envMaskTexture.empty()
                                   ? 0u
                                   : mImpl->ResolveTexture(srcRange.envMaskTexture, dataDir, bsaArchives, ba2Archives);
        if (range.envMaskTexture != 0)
            ++mImpl->textureRefs[range.envMaskTexture];
        range.envMapScale = srcRange.envMapScale;
        range.baseTint[0] = srcRange.baseTint[0];
        range.baseTint[1] = srcRange.baseTint[1];
        range.baseTint[2] = srcRange.baseTint[2];
        range.baseTintWeight = srcRange.baseTintWeight;
        range.baseTintMode = srcRange.baseTintMode;
        range.alphaTest = srcRange.alphaTest;
        range.alphaCutoff = srcRange.alphaCutoff;
        range.alphaBlend = srcRange.alphaBlend;
        range.isDecal = srcRange.isDecal;
        range.ssr = srcRange.ssr;
        range.wetnessSsr = srcRange.wetnessSsr;
        range.alphaSrcBlend = srcRange.alphaSrcBlend;
        range.alphaDstBlend = srcRange.alphaDstBlend;
        range.twoSided = srcRange.twoSided;
        out.ranges.push_back(range);
    }
    if (out.ranges.empty()) {
        error = "skinned model has no non-empty ranges";
        DestroyMesh(out);
        return false;
    }
    // Compute conservative animation-padded bounding sphere for skinned frustum culling.
    {
        float minX = sanitized[0].vertex.px, maxX = minX;
        float minY = sanitized[0].vertex.py, maxY = minY;
        float minZ = sanitized[0].vertex.pz, maxZ = minZ;
        for (const SkinnedVertex &v : sanitized) {
            minX = std::min(minX, v.vertex.px); maxX = std::max(maxX, v.vertex.px);
            minY = std::min(minY, v.vertex.py); maxY = std::max(maxY, v.vertex.py);
            minZ = std::min(minZ, v.vertex.pz); maxZ = std::max(maxZ, v.vertex.pz);
        }
        out.boundsCenter = {0.5f * (minX + maxX), 0.5f * (minY + maxY), 0.5f * (minZ + maxZ)};
        const float hx = 0.5f * (maxX - minX);
        const float hy = 0.5f * (maxY - minY);
        const float hz = 0.5f * (maxZ - minZ);
        out.boundsRadius = std::sqrt(hx * hx + hy * hy + hz * hz) + 0.5f;
    }
    out.skinned = true;
    out.maxBoneIndex = maxBoneIndex;
    return true;
}

bool GlRenderer::UpdateSkinnedMeshVertices(RenderMesh &mesh, const std::vector<SkinnedVertex> &vertices)
{
    if (!mImpl || !mImpl->initialized || mesh.vbo == 0 || vertices.empty())
        return false;
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
    mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(SkinnedVertex)), vertices.data(),
                           GL_DYNAMIC_DRAW);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

void GlRenderer::DestroyMesh(RenderMesh &mesh)
{
    if (mImpl && mImpl->initialized) {
        for (const RenderMesh::Range &range : mesh.ranges) {
            for (unsigned int tex : {range.texture, range.normalTexture, range.roughnessTexture,
                                     range.metalnessTexture, range.aoTexture, range.emissiveTexture,
                                     range.opacityTexture, range.envCubeTexture, range.envMaskTexture}) {
                if (tex == 0)
                    continue;
                const auto it = mImpl->textureRefs.find(tex);
                if (it == mImpl->textureRefs.end())
                    continue;
                if (--it->second <= 0)
                    mImpl->textureRefs.erase(it);
            }
        }
    }
    if (!mImpl || !mImpl->initialized) {
        mesh = RenderMesh{};
        return;
    }
    if (mesh.vao != 0)
        mImpl->gl.glDeleteVertexArrays(1, &mesh.vao);
    if (mesh.vbo != 0)
        mImpl->gl.glDeleteBuffers(1, &mesh.vbo);
    if (mesh.ebo != 0)
        mImpl->gl.glDeleteBuffers(1, &mesh.ebo);
    mesh = RenderMesh{};
}

void GlRenderer::PruneTextures()
{
    if (!mImpl || !mImpl->initialized)
        return;
    std::vector<std::string> residentKeys;
    std::vector<std::string> referencedKeys;
    residentKeys.reserve(mImpl->textureCache.size());
    referencedKeys.reserve(mImpl->textureRefs.size());
    for (const auto &entry : mImpl->textureCache) {
        residentKeys.push_back(entry.first);
        if (entry.second == 0)
            continue;
        const auto refIt = mImpl->textureRefs.find(entry.second);
        if (refIt != mImpl->textureRefs.end() && refIt->second > 0)
            referencedKeys.push_back(entry.first);
    }
    const std::vector<std::string> evicted = PlanTextureCachePrune(residentKeys, referencedKeys);
    for (const std::string &key : evicted)
        mImpl->DeleteCachedTexture(key);
}

size_t GlRenderer::CachedTextureCount() const { return mImpl ? mImpl->textureCache.size() : 0; }
uint64_t GlRenderer::CachedTextureBytes() const { return mImpl ? mImpl->textureBytesTotal : 0; }
uint64_t GlRenderer::EvictedTextureCount() const { return mImpl ? mImpl->evictedTextureCount : 0; }
void GlRenderer::SetTextureCacheBudgetBytes(uint64_t bytes) { if (mImpl) mImpl->textureBudgetBytes = bytes; }
size_t GlRenderer::CompressedTextureUploadCount() const { return mImpl ? mImpl->compressedTextureUploads : 0; }
uint64_t GlRenderer::CompressedTextureBytes() const { return mImpl ? mImpl->compressedTextureBytes : 0; }
void GlRenderer::SetArchiveLookupContext(const std::unordered_map<std::string, uint32_t> *ba2Index,
                                         const std::unordered_map<std::string, uint32_t> *bsaIndex,
                                         const std::unordered_set<std::string> *existingLooseTopDirs,
                                         const std::string &looseDataDir)
{
    if (!mImpl)
        return;
    mImpl->archiveBa2Index = ba2Index;
    mImpl->archiveBsaIndex = bsaIndex;
    mImpl->archiveLooseTopDirs = existingLooseTopDirs;
    mImpl->archiveLooseDataDir = looseDataDir;
}
void GlRenderer::PrefetchTextures(const std::vector<std::string> &texturePaths, const std::string &dataDir,
                                  const std::vector<BsaReader> *bsaArchives,
                                  const std::vector<Ba2Reader> *ba2Archives)
{
    if (!mImpl || !mImpl->initialized || texturePaths.empty())
        return;
    if (mImpl->textureBytesTotal >= mImpl->textureBudgetBytes)
        return;
    std::vector<std::pair<std::string, std::string>> unique;
    std::unordered_set<std::string> seen;
    unique.reserve(texturePaths.size());
    seen.reserve(texturePaths.size());
    for (const std::string &path : texturePaths) {
        if (path.empty())
            continue;
        const std::string key = Impl::TextureCacheKey(path, dataDir);
        if (mImpl->textureCache.find(key) != mImpl->textureCache.end())
            continue;
        if (seen.insert(key).second)
            unique.emplace_back(path, key);
    }
    if (unique.empty())
        return;

    struct PrefetchedTex {
        bool found = false;
        bool isCompressed = false;
        bool isRgba = false;
        std::vector<uint8_t> bytes;
        CompressedDdsImage compressed;
        RgbaImage rgba;
        std::string label;
        std::string error;
    };

    const size_t hw = std::max<size_t>(1, std::thread::hardware_concurrency());
    const size_t workers = std::min<size_t>({size_t(8), hw, unique.size()});
    std::atomic<size_t> next{0};
    std::atomic<bool> stopWorkers{false};
    std::mutex readyMutex;
    std::condition_variable readyCv;
    std::vector<std::pair<size_t, PrefetchedTex>> readyQueue;
    readyQueue.reserve(workers * 4);
    size_t workersDone = 0;

    auto workerFn = [&]() {
        for (;;) {
            if (stopWorkers.load(std::memory_order_relaxed))
                break;
            const size_t idx = next.fetch_add(1, std::memory_order_relaxed);
            if (idx >= unique.size())
                break;
            PrefetchedTex res;
            const std::string &texPath = unique[idx].first;
            auto tryDecode = [&](const std::vector<uint8_t> &bytes, const std::string &label, std::string &errOut) -> bool {
                std::string parseError;
                if (ParseCompressedDds(bytes.data(), bytes.size(), res.compressed, parseError) &&
                    mImpl->SupportsCompressedFormat(res.compressed.format)) {
                    res.isCompressed = true;
                    errOut.clear();
                    return true;
                }
                std::string decodeError;
                if (DecodeTextureMemory(bytes.data(), bytes.size(), res.rgba, decodeError)) {
                    res.isRgba = true;
                    errOut.clear();
                    return true;
                }
                errOut = label + ": " + (!parseError.empty() ? parseError : decodeError);
                return false;
            };
            res.found = mImpl->LoadTextureCandidateBytes(texPath, dataDir, bsaArchives, ba2Archives,
                                                         res.bytes, res.label, res.error, tryDecode);
            if (res.isRgba)
                std::vector<uint8_t>().swap(res.bytes);
            {
                std::lock_guard<std::mutex> lock(readyMutex);
                readyQueue.emplace_back(idx, std::move(res));
            }
            readyCv.notify_one();
        }
        {
            std::lock_guard<std::mutex> lock(readyMutex);
            ++workersDone;
        }
        readyCv.notify_one();
    };

    std::vector<std::thread> threads;
    threads.reserve(workers);
    for (size_t t = 0; t < workers; ++t)
        threads.emplace_back(workerFn);

    // Main GL thread continuously drains decoded textures and overlaps uploads with worker I/O.
    std::vector<std::pair<size_t, PrefetchedTex>> localBatch;
    localBatch.reserve(64);
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(readyMutex);
            readyCv.wait(lock, [&]() { return !readyQueue.empty() || workersDone == workers; });
            if (readyQueue.empty() && workersDone == workers)
                break;
            localBatch.swap(readyQueue);
        }
        for (auto &item : localBatch) {
            if (mImpl->textureBytesTotal >= mImpl->textureBudgetBytes) {
                stopWorkers.store(true, std::memory_order_relaxed);
                break;
            }
            const size_t idx = item.first;
            PrefetchedTex &res = item.second;
            const std::string &texPath = unique[idx].first;
            const std::string &key = unique[idx].second;
            if (mImpl->textureCache.find(key) != mImpl->textureCache.end())
                continue;
            unsigned int tex = 0;
            uint64_t uploadedBytes = 0;
            bool compressedUpload = false;
            std::string uploadError;
            if (res.isCompressed) {
                tex = mImpl->UploadCompressedTexture(res.compressed, res.bytes, uploadedBytes, uploadError);
                compressedUpload = (tex != 0);
            } else if (res.isRgba) {
                tex = mImpl->UploadRgbaTexture(res.rgba, uploadedBytes, uploadError);
            }
            if (tex == 0) {
                if (!res.found || !res.error.empty() || !uploadError.empty()) {
                    const std::string &msg = !uploadError.empty() ? uploadError : res.error;
                    std::fprintf(stderr, "openck_engine: texture skipped: %s\n",
                                 msg.empty() ? (texPath + " (not found)").c_str() : msg.c_str());
                }
                mImpl->textureCache[key] = 0;
                mImpl->textureBytes[key] = 0;
                mImpl->textureLastUse[key] = ++mImpl->textureClock;
                continue;
            }
            mImpl->textureCache[key] = tex;
            mImpl->textureBytes[key] = uploadedBytes;
            mImpl->textureBytesTotal += uploadedBytes;
            if (compressedUpload) {
                ++mImpl->compressedTextureUploads;
                mImpl->compressedTextureBytes += uploadedBytes;
            }
            mImpl->textureLastUse[key] = ++mImpl->textureClock;
        }
        localBatch.clear();
        if (stopWorkers.load(std::memory_order_relaxed))
            break;
    }
    stopWorkers.store(true, std::memory_order_relaxed);
    for (std::thread &th : threads)
        th.join();
}
void GlRenderer::SetViewDistanceMeters(float meters)
{
    if (mImpl)
        mImpl->viewDistanceMeters = ClampViewDistanceMeters(meters);
}
void GlRenderer::SetMaxTextureDim(uint32_t dim)
{
    if (mImpl)
        mImpl->maxTextureDim = (dim == 0u) ? 0u : std::clamp(dim, 64u, 16384u);
}
uint32_t GlRenderer::MaxTextureDim() const
{
    return mImpl ? mImpl->maxTextureDim : 1024u;
}
void GlRenderer::SetMaxAnisotropy(float aniso)
{
    if (mImpl)
        mImpl->maxAnisotropy = std::clamp(aniso, 1.0f, 16.0f);
}
float GlRenderer::MaxAnisotropy() const
{
    return mImpl ? mImpl->maxAnisotropy : 1.0f;
}
float GlRenderer::ViewDistanceMeters() const
{
    return mImpl ? mImpl->viewDistanceMeters : kDefaultViewDistanceMeters;
}

void GlRenderer::RenderFrame(const GameWorld &world, const std::vector<RenderMesh> &meshes, const RenderCamera &camera,
                             int width, int height, const std::vector<SkinnedDraw> &skinnedDraws,
                             const RenderEnvironment *environment, float timeSeconds,
                             const std::vector<RenderVfxParticle> &vfxParticles)
{
    if (!mImpl->initialized || width <= 0 || height <= 0)
        return;
    const RenderEnvironment env = environment != nullptr ? *environment : RenderEnvironment{};
    const Vec3 sunDir = Normalize(env.sunDirection);
    const float aspect = height > 0 ? float(width) / float(height) : 1.0f;
    const float fovY = camera.fovY;
    const Vec3 forward = ForwardFromYawPitch(camera.yaw, camera.pitch);
    const Vec3 right = RightFromYaw(camera.yaw);
    const Vec3 up = Normalize(Cross(right, forward));

    const bool exteriorCell = world.cell.exterior;
    const bool skyDomeVisible = exteriorCell || env.spaceMode;
    const bool exteriorShipShadows = world.spaceshipActive && !world.shipRuntime.interiorView;
    constexpr float kNearPlane = 0.05f;
    const Mat4 mainView = ViewMatrix(camera.eye, forward, right, up);
    const Mat4 mainProj = Perspective(fovY, aspect, kNearPlane, mImpl->viewDistanceMeters);
    const Mat4 mainViewProj = MulMat(mainProj, mainView);
    const FrustumPlanes mainFrustum = ExtractFrustumPlanes(mainViewProj.m);
    mImpl->lastCulledInstances = 0;
    mImpl->lastShadowCulled = 0;
    auto rotateByQuat = [](Vec3 v, Quat q) {
        const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        if (len <= 1.0e-8f)
            return v;
        const float inv = 1.0f / len;
        const float x = q.x * inv, y = q.y * inv, z = q.z * inv, w = q.w * inv;
        const Vec3 uv{y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x};
        const Vec3 uuv{y * uv.z - z * uv.y, z * uv.x - x * uv.z, x * uv.y - y * uv.x};
        return Vec3{v.x + 2.0f * (w * uv.x + uuv.x), v.y + 2.0f * (w * uv.y + uuv.y),
                    v.z + 2.0f * (w * uv.z + uuv.z)};
    };
    auto instanceSphere = [&](const GameInstance &inst, const RenderMesh &mesh, Vec3 &center, float &radius) {
        const float scale = (std::isfinite(inst.scale) && inst.scale > 0.0f) ? inst.scale : 1.0f;
        const Vec3 offset = rotateByQuat(mesh.boundsCenter, inst.rotation);
        center = {inst.position.x + offset.x * scale, inst.position.y + offset.y * scale,
                  inst.position.z + offset.z * scale};
        radius = std::max(0.05f, mesh.boundsRadius * scale);
    };
    const bool hdrActive = mImpl->EnsureHdrTargets(width, height);
    mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, hdrActive ? mImpl->hdrFbo : 0);
    glViewport(0, 0, width, height);
    if (skyDomeVisible)
        glClearColor(env.fogColor.x, env.fogColor.y, env.fogColor.z, 1.0f);
    else
        glClearColor(0.02f, 0.02f, 0.025f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Procedural sky dome: exterior only (or orbital space mode); interior cells must never
    // show outdoor sky through gaps. Drawn with depth write disabled so geometry occludes it.
    if (skyDomeVisible) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_FALSE);
        mImpl->gl.glUseProgram(mImpl->skyProgram);
        mImpl->gl.glUniform1i(mImpl->uSkyHdrOutput, hdrActive ? 1 : 0);
        mImpl->gl.glUniform3f(mImpl->uSkyForward, forward.x, forward.y, forward.z);
        mImpl->gl.glUniform3f(mImpl->uSkyRight, right.x, right.y, right.z);
        mImpl->gl.glUniform3f(mImpl->uSkyUp, up.x, up.y, up.z);
        mImpl->gl.glUniform1f(mImpl->uSkyTanHalfFov, std::tan(fovY * 0.5f));
        mImpl->gl.glUniform1f(mImpl->uSkyAspect, aspect);
        mImpl->gl.glUniform3f(mImpl->uSkyZenith, env.skyZenith.x, env.skyZenith.y, env.skyZenith.z);
        mImpl->gl.glUniform3f(mImpl->uSkyHorizon, env.skyHorizon.x, env.skyHorizon.y, env.skyHorizon.z);
        mImpl->gl.glUniform3f(mImpl->uSkyGround, env.groundColor.x, env.groundColor.y, env.groundColor.z);
        mImpl->gl.glUniform3f(mImpl->uSkyFogColor, env.fogColor.x, env.fogColor.y, env.fogColor.z);
        mImpl->gl.glUniform1i(mImpl->uSkySpaceMode, env.spaceMode ? 1 : 0);
        mImpl->gl.glUniform3f(mImpl->uSkyPlanetDir, env.planetDir.x, env.planetDir.y, env.planetDir.z);
        mImpl->gl.glUniform3f(mImpl->uSkyPlanetColor, env.planetColor.x, env.planetColor.y, env.planetColor.z);
        mImpl->gl.glUniform1f(mImpl->uSkyPlanetRadius, env.planetRadius);
        if (mImpl->uSkySpaceWarp >= 0)
            mImpl->gl.glUniform1f(mImpl->uSkySpaceWarp, std::clamp(env.spaceWarpEffect, 0.0f, 1.0f));
        mImpl->gl.glUniform3f(mImpl->uSkySunDir, sunDir.x, sunDir.y, sunDir.z);
        mImpl->gl.glUniform3f(mImpl->uSkySunColor, env.sunColor.x, env.sunColor.y, env.sunColor.z);
        mImpl->gl.glUniform1f(mImpl->uSkyDayFactor, std::clamp((sunDir.y + 0.08f) / 0.30f, 0.0f, 1.0f));
        mImpl->gl.glUniform1f(mImpl->uSkyCloudCover, std::clamp(env.cloudCover, 0.0f, 1.0f));
        mImpl->gl.glUniform1f(mImpl->uSkyMoonRed, env.moonRed ? 1.0f : 0.0f);
        mImpl->gl.glUniform1f(mImpl->uSkyTime, timeSeconds);
        mImpl->gl.glBindVertexArray(mImpl->skyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthMask(GL_TRUE);
    }

    // Forward-lit LIGH fixtures: shared DAT2/legacy resolver, spotlights split from point
    // lights, nearest-first culling and cache invalidated by instance/baseEditorId/revision hash.
    struct LightCandidate {
        float distSq = 0.0f;
        Vec3 position{};
        float radius = 4.0f;
        Vec3 color{1.0f, 0.85f, 0.65f};
        Vec3 direction{0.0f, -1.0f, 0.0f};
        float outerCos = 0.0f;
    };
    const auto &lightInstances = world.cell.instances;
    uint64_t lightSig = HashCombine64(0x6c69676874536967ULL, world.revision);
    lightSig = HashCombine64(lightSig, static_cast<uint64_t>(world.esm.objects.size()));
    lightSig = HashCombine64(lightSig, static_cast<uint64_t>(lightInstances.size()));
    for (size_t i = 0; i < lightInstances.size(); ++i) {
        const GameInstance &inst = lightInstances[i];
        uint64_t h = HashString64(inst.baseEditorId);
        h = HashCombine64(h, static_cast<uint64_t>(inst.collected ? 1u : 0u) |
                                 (static_cast<uint64_t>(inst.disabled ? 1u : 0u) << 1));
        uint32_t bits[3] = {};
        std::memcpy(&bits[0], &inst.position.x, sizeof(uint32_t));
        std::memcpy(&bits[1], &inst.position.y, sizeof(uint32_t));
        std::memcpy(&bits[2], &inst.position.z, sizeof(uint32_t));
        for (uint32_t b : bits)
            h = HashCombine64(h, b);
        uint32_t qbits[4] = {};
        std::memcpy(&qbits[0], &inst.rotation.x, sizeof(uint32_t));
        std::memcpy(&qbits[1], &inst.rotation.y, sizeof(uint32_t));
        std::memcpy(&qbits[2], &inst.rotation.z, sizeof(uint32_t));
        std::memcpy(&qbits[3], &inst.rotation.w, sizeof(uint32_t));
        for (uint32_t b : qbits)
            h = HashCombine64(h, b);
        lightSig = HashCombine64(lightSig, h);
    }
    bool rebuildLights = mImpl->lightCacheData != lightInstances.data() ||
                         mImpl->lightCacheSize != lightInstances.size() ||
                         mImpl->lightCacheSignature != lightSig;
    if (!rebuildLights) {
        for (size_t idx : mImpl->cachedLightIndices) {
            if (idx >= lightInstances.size() || lightInstances[idx].baseType != "LIGH") {
                rebuildLights = true;
                break;
            }
        }
        for (size_t idx : mImpl->cachedSpotIndices) {
            if (idx >= lightInstances.size() || lightInstances[idx].baseType != "LIGH") {
                rebuildLights = true;
                break;
            }
        }
    }
    if (rebuildLights) {
        mImpl->cachedLightIndices.clear();
        mImpl->cachedLightRadii.clear();
        mImpl->cachedLightColors.clear();
        mImpl->cachedLightYOffset.clear();
        mImpl->cachedSpotIndices.clear();
        mImpl->cachedSpotRadii.clear();
        mImpl->cachedSpotColors.clear();
        mImpl->cachedSpotYOffset.clear();
        const float unitScale = GameUnitToMetersForEsm(world.esm);
        for (size_t i = 0; i < lightInstances.size(); ++i) {
            const GameInstance &inst = lightInstances[i];
            if (inst.baseType != "LIGH")
                continue;
            const EsmObject *base = world.esm.FindObjectByEditorId(inst.baseEditorId);
            bool haveLight = false;
            bool isDat2 = false;
            bool isSpot = false;
            ResolvedLightEmission emission;
            if (base != nullptr && base->type == "LIGH" && base->light.present) {
                haveLight = true;
                isDat2 = base->light.isDat2;
                isSpot = IsSpotLightFovDeg(base->light.fov);
                const float radiusRaw =
                    isDat2 ? base->light.radiusMeters : static_cast<float>(base->light.radius);
                emission = ResolveLightEmission(isDat2, base->light.color, radiusRaw,
                                                base->light.intensityLumens, base->light.fadeValue, unitScale);
            }
            const float yOffset = (!haveLight || !isDat2) ? 0.3f : 0.0f;
            if (isSpot) {
                mImpl->cachedSpotIndices.push_back(i);
                mImpl->cachedSpotRadii.push_back(emission.radius);
                mImpl->cachedSpotColors.push_back(emission.color);
                mImpl->cachedSpotYOffset.push_back(yOffset);
            } else {
                mImpl->cachedLightIndices.push_back(i);
                mImpl->cachedLightRadii.push_back(emission.radius);
                mImpl->cachedLightColors.push_back(emission.color);
                mImpl->cachedLightYOffset.push_back(yOffset);
            }
        }
        mImpl->lightCacheData = lightInstances.data();
        mImpl->lightCacheSize = lightInstances.size();
        mImpl->lightCacheSignature = lightSig;
    }
    constexpr float kLightCullMargin = 28.0f;

    // Shadow pass: 2-layer directional cascade array + up to 2 nearest spot shadow maps
    // packed in one 1024x512 depth atlas (16-unit texture budget).
    Mat4 shadowLightViewProj[Impl::kShadowCascades];
    float shadowSplits[3] = {};
    ComputeCascadeSplits(kNearPlane, mImpl->viewDistanceMeters, shadowSplits);
    bool shadowEnabled = false;
    int shadowSpotCount = 0;
    Mat4 shadowSpotMat[kShadowSpotCasters];
    for (int i = 0; i < kShadowSpotCasters; ++i)
        shadowSpotMat[i] = Mat4{};
    auto uploadBonePalette = [&](const std::vector<anim::Mat4> &palette) {
        if (palette.empty())
            return;
        mImpl->gl.glBindBuffer(GL_TEXTURE_BUFFER, mImpl->bonePaletteBuffer);
        mImpl->gl.glBufferData(GL_TEXTURE_BUFFER, GLsizeiptr(palette.size() * 16u * sizeof(float)),
                               palette[0].m, GL_DYNAMIC_DRAW);
        mImpl->gl.glActiveTexture(GL_TEXTURE0 + 15);
        glBindTexture(GL_TEXTURE_BUFFER, mImpl->bonePaletteTex);
        mImpl->gl.glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, mImpl->bonePaletteBuffer);
        mImpl->gl.glActiveTexture(GL_TEXTURE0);
    };
    struct SpotShadowInfo {
        Vec3 position{};
        Vec3 direction{0.0f, -1.0f, 0.0f};
        float fovDeg = 90.0f;
        float radius = 4.0f;
        float distSq = 0.0f;
    };
    std::vector<SpotShadowInfo> shadowSpotInfos;
    for (size_t spotSlot = 0; spotSlot < mImpl->cachedSpotIndices.size(); ++spotSlot) {
        const GameInstance &inst = lightInstances[mImpl->cachedSpotIndices[spotSlot]];
        if (inst.collected || inst.disabled)
            continue;
        const EsmObject *base = world.esm.FindObjectByEditorId(inst.baseEditorId);
        if (base == nullptr || base->type != "LIGH" || !base->light.present)
            continue;
        const float fovDeg = base->light.fov;
        if (!IsSpotLightFovDeg(fovDeg))
            continue;
        SpotShadowInfo info;
        info.fovDeg = fovDeg;
        info.radius = mImpl->cachedSpotRadii[spotSlot];
        info.position = {inst.position.x, inst.position.y + mImpl->cachedSpotYOffset[spotSlot], inst.position.z};
        const float ddx = info.position.x - camera.eye.x;
        const float ddy = info.position.y - camera.eye.y;
        const float ddz = info.position.z - camera.eye.z;
        info.distSq = ddx * ddx + ddy * ddy + ddz * ddz;
        const float range = info.radius + kLightCullMargin;
        if (info.distSq > range * range)
            continue;
        const Vec3 baseDir{0.0f, -1.0f, 0.0f};
        const Quat &qr = inst.rotation;
        const float qlen = std::sqrt(qr.x * qr.x + qr.y * qr.y + qr.z * qr.z + qr.w * qr.w);
        Vec3 dir = baseDir;
        if (qlen > 1e-8f) {
            const float inv = 1.0f / qlen;
            const Vec3 u{qr.x * inv, qr.y * inv, qr.z * inv};
            const float w = qr.w * inv;
            const Vec3 uv{u.y * baseDir.z - u.z * baseDir.y, u.z * baseDir.x - u.x * baseDir.z,
                          u.x * baseDir.y - u.y * baseDir.x};
            const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
            dir = {baseDir.x + 2.0f * (w * uv.x + uuv.x), baseDir.y + 2.0f * (w * uv.y + uuv.y),
                   baseDir.z + 2.0f * (w * uv.z + uuv.z)};
        }
        const float dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        info.direction = dl > 1e-6f ? Vec3{dir.x / dl, dir.y / dl, dir.z / dl} : baseDir;
        shadowSpotInfos.push_back(info);
    }
    std::sort(shadowSpotInfos.begin(), shadowSpotInfos.end(),
              [](const SpotShadowInfo &a, const SpotShadowInfo &b) { return a.distSq < b.distSq; });
    if (shadowSpotInfos.size() > static_cast<size_t>(kShadowSpotCasters))
        shadowSpotInfos.resize(static_cast<size_t>(kShadowSpotCasters));

    const bool directionalShadowWanted = (exteriorCell || exteriorShipShadows) && sunDir.y > 0.03f;
    const bool shadowResourcesReady = mImpl->shadowFbo[0] != 0 && mImpl->shadowFbo[1] != 0 &&
                                      mImpl->shadowDepthTex[0] != 0 && mImpl->shadowDepthTex[1] != 0;
    if (shadowResourcesReady && (directionalShadowWanted || !shadowSpotInfos.empty())) {
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glEnable(GL_POLYGON_OFFSET_FILL);
        mImpl->gl.glUseProgram(mImpl->shadowProgram);
        mImpl->gl.glUniform1i(mImpl->uShadowDiffuse, 0);
        mImpl->gl.glUniform1i(mImpl->uShadowOpacityMap, 1);
        mImpl->gl.glUniform1i(mImpl->uShadowBones, 15);

        auto renderShadowGeometry = [&](const FrustumPlanes &lightFrustum) {
            int lastShadowSkinned = -1;
            int lastShadowAlphaTest = -1;
            float lastShadowCutoff = -1.0f;
            GLuint lastShadowTex0 = 0;
            GLuint lastShadowTex1 = 0;
            GLuint lastShadowVao = 0;
            auto drawShadowRange = [&](const RenderMesh::Range &range) {
                if (range.alphaTest && (range.opacityTexture != 0 || range.texture != 0)) {
                    if (lastShadowAlphaTest != 1) {
                        mImpl->gl.glUniform1i(mImpl->uShadowAlphaTest, 1);
                        lastShadowAlphaTest = 1;
                    }
                    if (lastShadowCutoff != range.alphaCutoff) {
                        mImpl->gl.glUniform1f(mImpl->uShadowAlphaCutoff, range.alphaCutoff);
                        lastShadowCutoff = range.alphaCutoff;
                    }
                    const GLuint tex0 = range.texture != 0 ? range.texture : mImpl->whiteTexture;
                    if (lastShadowTex0 != tex0) {
                        mImpl->gl.glActiveTexture(GL_TEXTURE0);
                        glBindTexture(GL_TEXTURE_2D, tex0);
                        lastShadowTex0 = tex0;
                    }
                    mImpl->gl.glUniform1i(mImpl->uShadowHasDiffuse, range.texture != 0 ? 1 : 0);
                    const GLuint tex1 = range.opacityTexture != 0 ? range.opacityTexture : mImpl->whiteTexture;
                    if (lastShadowTex1 != tex1) {
                        mImpl->gl.glActiveTexture(GL_TEXTURE1);
                        glBindTexture(GL_TEXTURE_2D, tex1);
                        lastShadowTex1 = tex1;
                    }
                    mImpl->gl.glUniform1i(mImpl->uShadowHasOpacityMap, range.opacityTexture != 0 ? 1 : 0);
                } else if (lastShadowAlphaTest != 0) {
                    mImpl->gl.glUniform1i(mImpl->uShadowAlphaTest, 0);
                    lastShadowAlphaTest = 0;
                }
                glDrawElements(GL_TRIANGLES, GLsizei(range.indexCount), GL_UNSIGNED_INT,
                               reinterpret_cast<const void *>(uintptr_t(range.firstIndex) * sizeof(uint32_t)));
            };
            mImpl->gl.glUniform1i(mImpl->uShadowSkinned, 0);
            lastShadowSkinned = 0;
            for (const GameInstance &inst : world.cell.instances) {
                if (inst.collected || inst.disabled || inst.modelIndex >= meshes.size() || inst.assembledCharacter)
                    continue;
                const RenderMesh &mesh = meshes[inst.modelIndex];
                if (mesh.vao == 0 || mesh.skinned)
                    continue;
                if (mesh.boundsRadius > 0.0f) {
                    Vec3 center{};
                    float radius = 0.0f;
                    instanceSphere(inst, mesh, center, radius);
                    if (!FrustumIntersectsSphere(lightFrustum, center.x, center.y, center.z, radius)) {
                        ++mImpl->lastShadowCulled;
                        continue;
                    }
                }
                const Mat4 model = ModelMatrix(inst.position, inst.rotation, inst.scale);
                mImpl->gl.glUniformMatrix4fv(mImpl->uShadowModel, 1, GL_FALSE, model.m);
                if (lastShadowVao != mesh.vao) {
                    mImpl->gl.glBindVertexArray(mesh.vao);
                    lastShadowVao = mesh.vao;
                }
                for (const RenderMesh::Range &range : mesh.ranges) {
                    if (range.alphaBlend)
                        continue;
                    drawShadowRange(range);
                }
            }
            for (const SkinnedDraw &draw : skinnedDraws) {
                if (draw.viewModel)
                    continue;
                if (draw.mesh == nullptr || draw.mesh->vao == 0 || !draw.mesh->skinned)
                    continue;
                if (draw.bonePalette.empty() || draw.mesh->maxBoneIndex < 0 ||
                    static_cast<size_t>(draw.mesh->maxBoneIndex) >= draw.bonePalette.size())
                    continue;
                const Mat4 model = ModelMatrix(draw.position, draw.rotation, draw.scale);
                if (draw.mesh->boundsRadius > 0.0f) {
                    const Vec3 &bc = draw.mesh->boundsCenter;
                    const float cx = model.m[0] * bc.x + model.m[4] * bc.y + model.m[8] * bc.z + model.m[12];
                    const float cy = model.m[1] * bc.x + model.m[5] * bc.y + model.m[9] * bc.z + model.m[13];
                    const float cz = model.m[2] * bc.x + model.m[6] * bc.y + model.m[10] * bc.z + model.m[14];
                    const float wr = draw.mesh->boundsRadius * std::fabs(draw.scale);
                    if (!FrustumIntersectsSphere(lightFrustum, cx, cy, cz, wr)) {
                        ++mImpl->lastShadowCulled;
                        continue;
                    }
                }
                mImpl->gl.glUniformMatrix4fv(mImpl->uShadowModel, 1, GL_FALSE, model.m);
                uploadBonePalette(draw.bonePalette);
                if (lastShadowSkinned != 1) {
                    mImpl->gl.glUniform1i(mImpl->uShadowSkinned, 1);
                    lastShadowSkinned = 1;
                }
                if (lastShadowVao != draw.mesh->vao) {
                    mImpl->gl.glBindVertexArray(draw.mesh->vao);
                    lastShadowVao = draw.mesh->vao;
                }
                for (const RenderMesh::Range &range : draw.mesh->ranges) {
                    if (range.alphaBlend)
                        continue;
                    drawShadowRange(range);
                }
            }
            mImpl->gl.glActiveTexture(GL_TEXTURE0);
        };

        if (directionalShadowWanted) {
            const Vec3 lightForward{-sunDir.x, -sunDir.y, -sunDir.z};
            Vec3 lightRight = Cross(lightForward, {0.0f, 1.0f, 0.0f});
            const float lightRightLen =
                std::sqrt(lightRight.x * lightRight.x + lightRight.y * lightRight.y + lightRight.z * lightRight.z);
            lightRight = lightRightLen < 1.0e-4f
                             ? Vec3{1.0f, 0.0f, 0.0f}
                             : Vec3{lightRight.x / lightRightLen, lightRight.y / lightRightLen,
                                    lightRight.z / lightRightLen};
            const Vec3 lightUp = Normalize(Cross(lightRight, lightForward));
            const float tanHalfV = std::tan(fovY * 0.5f);
            const float tanHalfH = tanHalfV * aspect;
            const float kSq = tanHalfV * tanHalfV + tanHalfH * tanHalfH;
            mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->shadowFbo[0]);
            glDisable(GL_SCISSOR_TEST);
            for (int cascade = 0; cascade < Impl::kShadowCascades; ++cascade) {
                const int cascadeRes = mImpl->shadowResolution;
                const float sliceNear = (cascade == 0) ? shadowSplits[0] : shadowSplits[1];
                const float sliceFar = (cascade == 0) ? shadowSplits[1] : shadowSplits[2];
                const float midZ = 0.5f * (sliceNear + sliceFar);
                const float sphereCenterZ =
                    std::clamp(midZ + (sliceFar - sliceNear) * 0.5f * kSq, midZ, sliceFar);
                const float dzF = sliceFar - sphereCenterZ;
                const float dzN = sphereCenterZ - sliceNear;
                const float radF = std::sqrt(dzF * dzF + sliceFar * sliceFar * kSq);
                const float radN = std::sqrt(dzN * dzN + sliceNear * sliceNear * kSq);
                const float maxExtent = (cascade == 0) ? 28.0f : 140.0f;
                const float halfExtent = (std::max)(8.0f, (std::min)((std::max)(radF, radN), maxExtent));
                const Vec3 rawCenter{camera.eye.x + forward.x * sphereCenterZ,
                                     camera.eye.y + forward.y * sphereCenterZ,
                                     camera.eye.z + forward.z * sphereCenterZ};
                const Vec3 shadowCenter =
                    SnapShadowCascadeCenter(rawCenter, lightRight, lightUp, lightForward, halfExtent, cascadeRes);
                const Vec3 lightEye{shadowCenter.x + sunDir.x * 160.0f, shadowCenter.y + sunDir.y * 160.0f,
                                    shadowCenter.z + sunDir.z * 160.0f};
                const Mat4 lightView = ViewMatrix(lightEye, lightForward, lightRight, lightUp);
                const Mat4 lightProj = OrthoMatrix(-halfExtent, halfExtent, -halfExtent, halfExtent, 1.0f, 360.0f);
                shadowLightViewProj[cascade] = MulMat(lightProj, lightView);
                const FrustumPlanes lightFrustum = ExtractFrustumPlanes(shadowLightViewProj[cascade].m);
                mImpl->gl.glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, mImpl->shadowDepthTex[0],
                                                    0, cascade);
                glViewport(0, 0, cascadeRes, cascadeRes);
                glClear(GL_DEPTH_BUFFER_BIT);
                glPolygonOffset(cascade == 0 ? 1.5f : 2.0f, cascade == 0 ? 3.0f : 4.0f);
                mImpl->gl.glUniformMatrix4fv(mImpl->uShadowLightViewProj, 1, GL_FALSE,
                                             shadowLightViewProj[cascade].m);
                renderShadowGeometry(lightFrustum);
            }
            shadowEnabled = true;
        }

        if (!shadowSpotInfos.empty()) {
            mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->shadowFbo[1]);
            glDisable(GL_SCISSOR_TEST);
            glViewport(0, 0, kSpotShadowAtlasWidth, kSpotShadowAtlasHeight);
            glClear(GL_DEPTH_BUFFER_BIT);
            glPolygonOffset(1.5f, 3.0f);
            for (size_t i = 0; i < shadowSpotInfos.size(); ++i) {
                const SpotShadowInfo &spot = shadowSpotInfos[i];
                float mat[16];
                BuildSpotShadowViewProj(spot.position, spot.direction, spot.fovDeg, 0.15f, spot.radius + 4.0f, mat);
                for (int k = 0; k < 16; ++k)
                    shadowSpotMat[i].m[k] = mat[k];
                const FrustumPlanes lightFrustum = ExtractFrustumPlanes(shadowSpotMat[i].m);
                const int px = int(i) * kSpotShadowSize;
                glViewport(px, 0, kSpotShadowSize, kSpotShadowSize);
                mImpl->gl.glUniformMatrix4fv(mImpl->uShadowLightViewProj, 1, GL_FALSE, shadowSpotMat[i].m);
                renderShadowGeometry(lightFrustum);
            }
            shadowSpotCount = static_cast<int>(shadowSpotInfos.size());
        }
        mImpl->gl.glUniform1i(mImpl->uShadowAlphaTest, 0);
        mImpl->gl.glUniform1i(mImpl->uShadowSkinned, 0);
        glDisable(GL_POLYGON_OFFSET_FILL);
        mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, hdrActive ? mImpl->hdrFbo : 0);
        glViewport(0, 0, width, height);
    }

    // Opaque lit scene.
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    const Mat4 &viewProj = mainViewProj;

    mImpl->gl.glUseProgram(mImpl->litProgram);
    mImpl->gl.glUniform1i(mImpl->uLitHdrOutput, hdrActive ? 1 : 0);
    mImpl->gl.glUniformMatrix4fv(mImpl->uLitViewProj, 1, GL_FALSE, viewProj.m);
    mImpl->gl.glUniformMatrix4fv(mImpl->uLitLightViewProj, Impl::kShadowCascades, GL_FALSE, shadowLightViewProj[0].m);
    mImpl->gl.glUniform3f(mImpl->uLitShadowSplits, shadowSplits[0], shadowSplits[1], shadowSplits[2]);
    mImpl->gl.glUniform1i(mImpl->uLitShadowMaps, 1);
    mImpl->gl.glUniform1i(mImpl->uLitShadowAtlas, 3);
    mImpl->gl.glUniform1i(mImpl->uLitShadowEnabled, shadowEnabled ? 1 : 0);
    mImpl->gl.glUniform1f(mImpl->uLitShadowTexel0, 1.0f / float(mImpl->shadowResolution));
    mImpl->gl.glUniform1f(mImpl->uLitShadowTexel1, 1.0f / float(mImpl->shadowResolution));
    mImpl->gl.glUniform1i(mImpl->uLitBones, 15);
    mImpl->gl.glUniform1i(mImpl->uLitSpotShadowCount, shadowSpotCount);
    mImpl->gl.glUniform2f(mImpl->uLitSpotShadowTexel, 1.0f / float(kSpotShadowAtlasWidth),
                          1.0f / float(kSpotShadowAtlasHeight));
    {
        float spotMats[2 * 16] = {};
        float spotRects[2 * 4] = {};
        for (int i = 0; i < kShadowSpotCasters; ++i) {
            for (int k = 0; k < 16; ++k)
                spotMats[i * 16 + k] = shadowSpotMat[i].m[k];
            const ShadowAtlasRect r = SpotShadowAtlasRect(i);
            spotRects[i * 4 + 0] = r.u0;
            spotRects[i * 4 + 1] = r.v0;
            spotRects[i * 4 + 2] = r.u1 - r.u0;
            spotRects[i * 4 + 3] = r.v1 - r.v0;
        }
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitSpotShadowMat, kShadowSpotCasters, GL_FALSE, spotMats);
        mImpl->gl.glUniform4fv(mImpl->uLitSpotShadowRect, kShadowSpotCasters, spotRects);
    }
    if (mImpl->shadowDepthTex[0] != 0) {
        mImpl->gl.glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, mImpl->shadowDepthTex[0]);
    }
    if (mImpl->shadowDepthTex[1] != 0) {
        mImpl->gl.glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, mImpl->shadowDepthTex[1]);
    }
    mImpl->gl.glActiveTexture(GL_TEXTURE0);
    mImpl->gl.glUniform3f(mImpl->uLitCameraPos, camera.eye.x, camera.eye.y, camera.eye.z);
    mImpl->gl.glUniform3f(mImpl->uLitSunDir, sunDir.x, sunDir.y, sunDir.z);
    mImpl->gl.glUniform3f(mImpl->uLitSunColor, env.sunColor.x, env.sunColor.y, env.sunColor.z);
    mImpl->gl.glUniform3f(mImpl->uLitAmbient, env.ambient.x, env.ambient.y, env.ambient.z);
    mImpl->gl.glUniform1i(mImpl->uLitHasDalc, (!exteriorCell && !env.spaceMode && env.hasDalc) ? 1 : 0);
    if (!exteriorCell && !env.spaceMode && env.hasDalc && mImpl->uLitDalcColors >= 0) {
        float dalcFlat[24];
        for (int di = 0; di < 6; ++di) {
            dalcFlat[di * 4 + 0] = env.dalcColors[di].x;
            dalcFlat[di * 4 + 1] = env.dalcColors[di].y;
            dalcFlat[di * 4 + 2] = env.dalcColors[di].z;
            dalcFlat[di * 4 + 3] = 1.0f;
        }
        mImpl->gl.glUniform4fv(mImpl->uLitDalcColors, 6, dalcFlat);
    }
    mImpl->gl.glUniform3f(mImpl->uLitFogColor, env.fogColor.x, env.fogColor.y, env.fogColor.z);
    const Vec3 iblZenith =
        exteriorCell ? env.skyZenith
                     : Vec3{env.ambient.x * 1.1f, env.ambient.y * 1.1f, env.ambient.z * 1.15f};
    const Vec3 iblHorizon = exteriorCell ? env.skyHorizon : env.ambient;
    const Vec3 iblGround =
        exteriorCell ? env.groundColor
                     : Vec3{env.ambient.x * 0.6f, env.ambient.y * 0.6f, env.ambient.z * 0.62f};
    mImpl->gl.glUniform3f(mImpl->uLitSkyZenith, iblZenith.x, iblZenith.y, iblZenith.z);
    mImpl->gl.glUniform3f(mImpl->uLitSkyHorizon, iblHorizon.x, iblHorizon.y, iblHorizon.z);
    mImpl->gl.glUniform3f(mImpl->uLitGroundColor, iblGround.x, iblGround.y, iblGround.z);
    mImpl->gl.glUniform1f(mImpl->uLitFogStart, env.fogStart);
    mImpl->gl.glUniform1f(mImpl->uLitFogEnd, env.fogEnd);
    mImpl->gl.glUniform1i(mImpl->uLitVoliEnabled, env.hasVolumetricLighting ? 1 : 0);
    if (env.hasVolumetricLighting) {
        mImpl->gl.glUniform3f(mImpl->uLitVoliAlbedo, env.voliAlbedo.x, env.voliAlbedo.y, env.voliAlbedo.z);
        mImpl->gl.glUniform1f(mImpl->uLitVoliAniso, env.voliAnisotropy);
    }
    mImpl->gl.glUniform1i(mImpl->uLitDiffuse, 0);
    mImpl->gl.glUniform1i(mImpl->uLitNormalMap, 2);
    mImpl->gl.glUniform1i(mImpl->uLitRoughnessMap, 4);
    mImpl->gl.glUniform1i(mImpl->uLitMetalnessMap, 5);
    mImpl->gl.glUniform1i(mImpl->uLitAoMap, 6);
    mImpl->gl.glUniform1i(mImpl->uLitEmissiveMap, 7);
    mImpl->gl.glUniform1i(mImpl->uLitOpacityMap, 8);
    mImpl->gl.glUniform1i(mImpl->uLitEnvCubeMap, 9);
    mImpl->gl.glUniform1i(mImpl->uLitEnvMaskMap, 10);
    mImpl->gl.glUniform1i(mImpl->uLitLayer1Diffuse, 11);
    mImpl->gl.glUniform1i(mImpl->uLitLayer1Normal, 12);
    mImpl->gl.glUniform1i(mImpl->uLitLayer1Rough, 13);
    mImpl->gl.glUniform1i(mImpl->uLitBlendMask, 14);
    mImpl->gl.glUniform1i(mImpl->uLitAlphaTest, 1);
    mImpl->gl.glUniform1f(mImpl->uLitAlphaCutoff, 0.33f);
    mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);
    mImpl->gl.glActiveTexture(GL_TEXTURE0);

    std::vector<LightCandidate> lightCandidates;
    for (size_t lightSlot = 0; lightSlot < mImpl->cachedLightIndices.size(); ++lightSlot) {
        const GameInstance &inst = lightInstances[mImpl->cachedLightIndices[lightSlot]];
        if (inst.collected || inst.disabled)
            continue;
        LightCandidate candidate;
        candidate.radius = mImpl->cachedLightRadii[lightSlot];
        candidate.color = mImpl->cachedLightColors[lightSlot];
        candidate.position = {inst.position.x, inst.position.y + mImpl->cachedLightYOffset[lightSlot],
                              inst.position.z};
        const float dx = candidate.position.x - camera.eye.x;
        const float dy = candidate.position.y - camera.eye.y;
        const float dz = candidate.position.z - camera.eye.z;
        candidate.distSq = dx * dx + dy * dy + dz * dz;
        const float range = candidate.radius + kLightCullMargin;
        if (candidate.distSq > range * range)
            continue;
        lightCandidates.push_back(candidate);
    }
    std::sort(lightCandidates.begin(), lightCandidates.end(),
              [](const LightCandidate &a, const LightCandidate &b) { return a.distSq < b.distSq; });
    const int pointLightCount = static_cast<int>(std::min<size_t>(64, lightCandidates.size()));
    float pointPosRadius[64 * 4] = {};
    float pointColors[64 * 4] = {};
    for (int i = 0; i < pointLightCount; ++i) {
        const LightCandidate &light = lightCandidates[static_cast<size_t>(i)];
        pointPosRadius[i * 4 + 0] = light.position.x;
        pointPosRadius[i * 4 + 1] = light.position.y;
        pointPosRadius[i * 4 + 2] = light.position.z;
        pointPosRadius[i * 4 + 3] = light.radius;
        pointColors[i * 4 + 0] = light.color.x;
        pointColors[i * 4 + 1] = light.color.y;
        pointColors[i * 4 + 2] = light.color.z;
        pointColors[i * 4 + 3] = 1.0f;
    }
    mImpl->gl.glUniform1i(mImpl->uLitPointCount, pointLightCount);
    if (pointLightCount > 0) {
        mImpl->gl.glUniform4fv(mImpl->uLitPointPosRadius, pointLightCount, pointPosRadius);
        mImpl->gl.glUniform4fv(mImpl->uLitPointColor, pointLightCount, pointColors);
    }

    std::vector<LightCandidate> spotCandidates;
    for (size_t spotSlot = 0; spotSlot < mImpl->cachedSpotIndices.size(); ++spotSlot) {
        const GameInstance &inst = lightInstances[mImpl->cachedSpotIndices[spotSlot]];
        if (inst.collected || inst.disabled)
            continue;
        const EsmObject *base = world.esm.FindObjectByEditorId(inst.baseEditorId);
        if (base == nullptr || base->type != "LIGH" || !base->light.present)
            continue;
        const float fovDeg = base->light.fov;
        if (!IsSpotLightFovDeg(fovDeg))
            continue;
        LightCandidate candidate;
        candidate.radius = mImpl->cachedSpotRadii[spotSlot];
        candidate.color = mImpl->cachedSpotColors[spotSlot];
        candidate.position = {inst.position.x, inst.position.y + mImpl->cachedSpotYOffset[spotSlot],
                              inst.position.z};
        const float dx = candidate.position.x - camera.eye.x;
        const float dy = candidate.position.y - camera.eye.y;
        const float dz = candidate.position.z - camera.eye.z;
        candidate.distSq = dx * dx + dy * dy + dz * dz;
        const float range = candidate.radius + kLightCullMargin;
        if (candidate.distSq > range * range)
            continue;
        candidate.outerCos = std::cos(fovDeg * 0.5f * 3.14159265f / 180.0f);
        // Creation Engine spotlights emit down local -Z (engine Y-up: 0, -1, 0).
        const Vec3 baseDir{0.0f, -1.0f, 0.0f};
        const Quat &qr = inst.rotation;
        const float qlen = std::sqrt(qr.x * qr.x + qr.y * qr.y + qr.z * qr.z + qr.w * qr.w);
        Vec3 dir = baseDir;
        if (qlen > 1e-8f) {
            const float inv = 1.0f / qlen;
            const Vec3 u{qr.x * inv, qr.y * inv, qr.z * inv};
            const float w = qr.w * inv;
            const Vec3 uv{u.y * baseDir.z - u.z * baseDir.y, u.z * baseDir.x - u.x * baseDir.z,
                          u.x * baseDir.y - u.y * baseDir.x};
            const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
            dir = {baseDir.x + 2.0f * (w * uv.x + uuv.x), baseDir.y + 2.0f * (w * uv.y + uuv.y),
                   baseDir.z + 2.0f * (w * uv.z + uuv.z)};
        }
        const float dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        if (dl > 1e-6f) {
            dir.x /= dl;
            dir.y /= dl;
            dir.z /= dl;
        } else {
            dir = {0.0f, -1.0f, 0.0f};
        }
        candidate.direction = dir;
        spotCandidates.push_back(candidate);
    }
    std::sort(spotCandidates.begin(), spotCandidates.end(),
              [](const LightCandidate &a, const LightCandidate &b) { return a.distSq < b.distSq; });
    const int spotLightCount = static_cast<int>(std::min<size_t>(16, spotCandidates.size()));
    float spotPosRadius[16 * 4] = {};
    float spotDirCos[16 * 4] = {};
    float spotColors[16 * 4] = {};
    for (int i = 0; i < spotLightCount; ++i) {
        const LightCandidate &light = spotCandidates[static_cast<size_t>(i)];
        spotPosRadius[i * 4 + 0] = light.position.x;
        spotPosRadius[i * 4 + 1] = light.position.y;
        spotPosRadius[i * 4 + 2] = light.position.z;
        spotPosRadius[i * 4 + 3] = light.radius;
        spotDirCos[i * 4 + 0] = light.direction.x;
        spotDirCos[i * 4 + 1] = light.direction.y;
        spotDirCos[i * 4 + 2] = light.direction.z;
        spotDirCos[i * 4 + 3] = light.outerCos;
        spotColors[i * 4 + 0] = light.color.x;
        spotColors[i * 4 + 1] = light.color.y;
        spotColors[i * 4 + 2] = light.color.z;
        spotColors[i * 4 + 3] = 1.0f;
    }
    mImpl->gl.glUniform1i(mImpl->uLitSpotCount, spotLightCount);
    if (spotLightCount > 0) {
        mImpl->gl.glUniform4fv(mImpl->uLitSpotPosRadius, spotLightCount, spotPosRadius);
        mImpl->gl.glUniform4fv(mImpl->uLitSpotDirCos, spotLightCount, spotDirCos);
        mImpl->gl.glUniform4fv(mImpl->uLitSpotColor, spotLightCount, spotColors);
    }

    struct PendingBlendDraw {
        const RenderMesh *mesh = nullptr;
        const RenderMesh::Range *range = nullptr;
        Mat4 model{};
        bool skinned = false;
        bool shadowEnabled = false;
        const std::vector<anim::Mat4> *bonePalette = nullptr;
        float distSq = 0.0f;
    };
    std::vector<PendingBlendDraw> pendingBlends;
    pendingBlends.reserve(64);

    GLuint boundTex[15] = {0, mImpl->shadowDepthTex[0], 0, mImpl->shadowDepthTex[1], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    int lastAlphaTest = 1;
    float lastAlphaCutoff = 0.33f;
    int lastHas[15] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    int lastNormalSigned = -1;
    int lastLayer1NormalSigned = -1;
    int lastNormalModelSpace = -1;
    float lastEnvMapScale = -1.0f;
    int lastBaseTintMode = -1;
    float lastBaseTint[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    int lastLayer1Mode = -1;
    float lastSsrWeight = -1.0f;
    GLuint boundVao = 0;

    auto bindSlot = [&](int unit, unsigned int tex, int hasLoc, int hasVal) {
        const GLuint target = tex != 0 ? tex : mImpl->whiteTexture;
        if (boundTex[unit] != target) {
            mImpl->gl.glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, target);
            boundTex[unit] = target;
        }
        if (lastHas[unit] != hasVal) {
            mImpl->gl.glUniform1i(hasLoc, hasVal);
            lastHas[unit] = hasVal;
        }
    };

    auto bindAndDrawRange = [&](const RenderMesh::Range &range) {
        const int wantAlphaTest = range.alphaTest ? 1 : 0;
        if (lastAlphaTest != wantAlphaTest) {
            mImpl->gl.glUniform1i(mImpl->uLitAlphaTest, wantAlphaTest);
            lastAlphaTest = wantAlphaTest;
        }
        if (lastAlphaCutoff != range.alphaCutoff) {
            mImpl->gl.glUniform1f(mImpl->uLitAlphaCutoff, range.alphaCutoff);
            lastAlphaCutoff = range.alphaCutoff;
        }
        const float ssrWeight = range.ssr ? 1.0f : (range.wetnessSsr ? 0.75f : 0.0f);
        if (lastSsrWeight != ssrWeight) {
            mImpl->gl.glUniform1f(mImpl->uLitSsrWeight, ssrWeight);
            lastSsrWeight = ssrWeight;
        }
        bindSlot(0, range.texture, mImpl->uLitHasDiffuse, range.texture != 0 ? 1 : 0);
        bindSlot(2, range.normalTexture, mImpl->uLitHasNormalMap, range.normalTexture != 0 ? 1 : 0);
        const int wantSigned = (range.normalTexture != 0 && range.normalMapSigned) ? 1 : 0;
        if (lastNormalSigned != wantSigned) {
            mImpl->gl.glUniform1i(mImpl->uLitNormalMapSigned, wantSigned);
            lastNormalSigned = wantSigned;
        }
        const int wantMsn = (range.normalTexture != 0 && range.modelSpaceNormals) ? 1 : 0;
        if (lastNormalModelSpace != wantMsn) {
            mImpl->gl.glUniform1i(mImpl->uLitNormalMapModelSpace, wantMsn);
            lastNormalModelSpace = wantMsn;
        }
        bindSlot(4, range.roughnessTexture, mImpl->uLitHasRoughnessMap, range.roughnessTexture != 0 ? 1 : 0);
        bindSlot(5, range.metalnessTexture, mImpl->uLitHasMetalnessMap, range.metalnessTexture != 0 ? 1 : 0);
        bindSlot(6, range.aoTexture, mImpl->uLitHasAoMap, range.aoTexture != 0 ? 1 : 0);
        bindSlot(7, range.emissiveTexture, mImpl->uLitHasEmissiveMap, range.emissiveTexture != 0 ? 1 : 0);
        bindSlot(8, range.opacityTexture, mImpl->uLitHasOpacityMap, range.opacityTexture != 0 ? 1 : 0);
        const GLuint cubeTarget = range.envCubeTexture != 0 ? range.envCubeTexture : mImpl->blackCubeTexture;
        if (boundTex[9] != cubeTarget) {
            mImpl->gl.glActiveTexture(GL_TEXTURE0 + 9);
            glBindTexture(GL_TEXTURE_CUBE_MAP, cubeTarget);
            boundTex[9] = cubeTarget;
        }
        const int wantEnvCube = range.envCubeTexture != 0 ? 1 : 0;
        if (lastHas[9] != wantEnvCube) {
            mImpl->gl.glUniform1i(mImpl->uLitHasEnvCubeMap, wantEnvCube);
            lastHas[9] = wantEnvCube;
        }
        bindSlot(10, range.envMaskTexture, mImpl->uLitHasEnvMaskMap, range.envMaskTexture != 0 ? 1 : 0);
        if (lastEnvMapScale != range.envMapScale) {
            mImpl->gl.glUniform1f(mImpl->uLitEnvMapScale, range.envMapScale);
            lastEnvMapScale = range.envMapScale;
        }
        const int wantTintMode = int(range.baseTintMode);
        if (lastBaseTintMode != wantTintMode) {
            mImpl->gl.glUniform1i(mImpl->uLitBaseTintMode, wantTintMode);
            lastBaseTintMode = wantTintMode;
        }
        if (wantTintMode != 0 &&
            (lastBaseTint[0] != range.baseTint[0] || lastBaseTint[1] != range.baseTint[1] ||
             lastBaseTint[2] != range.baseTint[2] || lastBaseTint[3] != range.baseTintWeight)) {
            const float tintVec[4] = {range.baseTint[0], range.baseTint[1],
                                      range.baseTint[2], range.baseTintWeight};
            mImpl->gl.glUniform4fv(mImpl->uLitBaseTint, 1, tintVec);
            lastBaseTint[0] = range.baseTint[0];
            lastBaseTint[1] = range.baseTint[1];
            lastBaseTint[2] = range.baseTint[2];
            lastBaseTint[3] = range.baseTintWeight;
        }
        const int wantL1Mode = (range.layer1Diffuse != 0) ? int(range.layer1BlendMode) : 0;
        if (lastLayer1Mode != wantL1Mode) {
            mImpl->gl.glUniform1i(mImpl->uLitLayer1BlendMode, wantL1Mode);
            lastLayer1Mode = wantL1Mode;
        }
        if (wantL1Mode != 0) {
            mImpl->gl.glUniform4fv(mImpl->uLitLayer1UvScaleOffset, 1, range.layer1UvScaleOffset);
            if (boundTex[11] != range.layer1Diffuse) {
                mImpl->gl.glActiveTexture(GL_TEXTURE0 + 11);
                glBindTexture(GL_TEXTURE_2D, range.layer1Diffuse);
                boundTex[11] = range.layer1Diffuse;
            }
            const GLuint normalTarget = range.layer1Normal != 0 ? range.layer1Normal : mImpl->defaultNormalTexture;
            if (boundTex[12] != normalTarget) {
                mImpl->gl.glActiveTexture(GL_TEXTURE0 + 12);
                glBindTexture(GL_TEXTURE_2D, normalTarget);
                boundTex[12] = normalTarget;
            }
            const int wantL1Normal = range.layer1Normal != 0 ? 1 : 0;
            if (lastHas[12] != wantL1Normal) {
                mImpl->gl.glUniform1i(mImpl->uLitHasLayer1Normal, wantL1Normal);
                lastHas[12] = wantL1Normal;
            }
            const int wantL1Signed = (range.layer1Normal != 0 && range.layer1NormalSigned) ? 1 : 0;
            if (lastLayer1NormalSigned != wantL1Signed) {
                mImpl->gl.glUniform1i(mImpl->uLitLayer1NormalSigned, wantL1Signed);
                lastLayer1NormalSigned = wantL1Signed;
            }
            const GLuint roughTarget = range.layer1Rough != 0 ? range.layer1Rough : mImpl->whiteTexture;
            if (boundTex[13] != roughTarget) {
                mImpl->gl.glActiveTexture(GL_TEXTURE0 + 13);
                glBindTexture(GL_TEXTURE_2D, roughTarget);
                boundTex[13] = roughTarget;
            }
            const int wantL1Rough = range.layer1Rough != 0 ? 1 : 0;
            if (lastHas[13] != wantL1Rough) {
                mImpl->gl.glUniform1i(mImpl->uLitHasLayer1Rough, wantL1Rough);
                lastHas[13] = wantL1Rough;
            }
            const GLuint maskTarget = range.blendMask != 0 ? range.blendMask : mImpl->whiteTexture;
            if (boundTex[14] != maskTarget) {
                mImpl->gl.glActiveTexture(GL_TEXTURE0 + 14);
                glBindTexture(GL_TEXTURE_2D, maskTarget);
                boundTex[14] = maskTarget;
            }
        }
        glDrawElements(GL_TRIANGLES, GLsizei(range.indexCount), GL_UNSIGNED_INT,
                       reinterpret_cast<const void *>(uintptr_t(range.firstIndex) * sizeof(uint32_t)));
    };

    auto drawMeshOpaqueOrQueueBlend = [&](const RenderMesh &mesh, const Mat4 &model, bool skinned,
                                           bool useShadow, const std::vector<anim::Mat4> *bonePalette, float distSq) {
        uint8_t wantLod = 0;
        if (mesh.hasLodRanges) {
            const uint8_t targetLod = (distSq < 35.0f * 35.0f) ? 0u
                                    : (distSq < 85.0f * 85.0f) ? 1u
                                    : (distSq < 160.0f * 160.0f) ? 2u : 3u;
            uint8_t bestDiff = 255u;
            for (const RenderMesh::Range &r : mesh.ranges) {
                const uint8_t diff = (r.lodLevel >= targetLod) ? uint8_t(r.lodLevel - targetLod)
                                                               : uint8_t(targetLod - r.lodLevel);
                if (diff < bestDiff) {
                    bestDiff = diff;
                    wantLod = r.lodLevel;
                }
            }
        }
        for (const RenderMesh::Range &range : mesh.ranges) {
            if (mesh.hasLodRanges && range.lodLevel != wantLod)
                continue;
            if (range.alphaBlend) {
                pendingBlends.push_back(
                    PendingBlendDraw{&mesh, &range, model, skinned, useShadow, bonePalette, distSq});
                continue;
            }
            bindAndDrawRange(range);
        }
    };

    // Pass 1: all opaque and alpha-tested geometry with depth writes enabled.
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDisable(GL_POLYGON_OFFSET_FILL);

    for (const GameInstance &inst : world.cell.instances) {
        if (inst.collected || inst.disabled || inst.modelIndex >= meshes.size() || inst.assembledCharacter)
            continue;
        const RenderMesh &mesh = meshes[inst.modelIndex];
        if (mesh.vao == 0 || mesh.skinned)
            continue;
        Vec3 center = inst.position;
        if (mesh.boundsRadius > 0.0f) {
            float radius = 0.0f;
            instanceSphere(inst, mesh, center, radius);
            if (!FrustumIntersectsSphere(mainFrustum, center.x, center.y, center.z, radius)) {
                ++mImpl->lastCulledInstances;
                continue;
            }
        }
        const float dx = center.x - camera.eye.x;
        const float dy = center.y - camera.eye.y;
        const float dz = center.z - camera.eye.z;
        const float distSq = dx * dx + dy * dy + dz * dz;
        const Mat4 model = ModelMatrix(inst.position, inst.rotation, inst.scale);
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, model.m);
        if (boundVao != mesh.vao) {
            mImpl->gl.glBindVertexArray(mesh.vao);
            boundVao = mesh.vao;
        }
        drawMeshOpaqueOrQueueBlend(mesh, model, false, shadowEnabled, nullptr, distSq);
    }

    // Distant terrain LOD ring: skip shadows, render vertex-colored with distance fog.
    const size_t lodBase = world.models.size();
    if (!world.lodTerrainTiles.empty() && lodBase < meshes.size()) {
        mImpl->gl.glUniform1i(mImpl->uLitShadowEnabled, 0);
        for (size_t i = 0; i < world.lodTerrainTiles.size(); ++i) {
            const size_t meshIndex = lodBase + i;
            if (meshIndex >= meshes.size())
                break;
            const RenderMesh &mesh = meshes[meshIndex];
            if (mesh.vao == 0 || mesh.skinned)
                continue;
            if (mesh.boundsRadius > 0.0f &&
                !FrustumIntersectsSphere(mainFrustum, mesh.boundsCenter.x, mesh.boundsCenter.y, mesh.boundsCenter.z,
                                         mesh.boundsRadius)) {
                ++mImpl->lastCulledInstances;
                continue;
            }
            const float dx = mesh.boundsCenter.x - camera.eye.x;
            const float dy = mesh.boundsCenter.y - camera.eye.y;
            const float dz = mesh.boundsCenter.z - camera.eye.z;
            const float distSq = dx * dx + dy * dy + dz * dz;
            const Mat4 model = ModelMatrix({0.0f, 0.0f, 0.0f}, Quat{}, 1.0f);
            mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, model.m);
            if (boundVao != mesh.vao) {
                mImpl->gl.glBindVertexArray(mesh.vao);
                boundVao = mesh.vao;
            }
            drawMeshOpaqueOrQueueBlend(mesh, model, false, false, nullptr, distSq);
        }
        mImpl->gl.glUniform1i(mImpl->uLitShadowEnabled, shadowEnabled ? 1 : 0);
    }

    for (const SkinnedDraw &draw : skinnedDraws) {
        if (draw.mesh == nullptr || draw.mesh->vao == 0 || !draw.mesh->skinned)
            continue;
        if (draw.bonePalette.empty() || draw.mesh->maxBoneIndex < 0 ||
            static_cast<size_t>(draw.mesh->maxBoneIndex) >= draw.bonePalette.size())
            continue;
        const Mat4 model = ModelMatrix(draw.position, draw.rotation, draw.scale);
        Vec3 center = draw.position;
        if (draw.mesh->boundsRadius > 0.0f) {
            const Vec3 &bc = draw.mesh->boundsCenter;
            center.x = model.m[0] * bc.x + model.m[4] * bc.y + model.m[8] * bc.z + model.m[12];
            center.y = model.m[1] * bc.x + model.m[5] * bc.y + model.m[9] * bc.z + model.m[13];
            center.z = model.m[2] * bc.x + model.m[6] * bc.y + model.m[10] * bc.z + model.m[14];
            const float wr = draw.mesh->boundsRadius * std::fabs(draw.scale);
            if (!FrustumIntersectsSphere(mainFrustum, center.x, center.y, center.z, wr)) {
                ++mImpl->lastCulledInstances;
                continue;
            }
        }
        const float dx = center.x - camera.eye.x;
        const float dy = center.y - camera.eye.y;
        const float dz = center.z - camera.eye.z;
        const float distSq = dx * dx + dy * dy + dz * dz;
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, model.m);
        uploadBonePalette(draw.bonePalette);
        mImpl->gl.glUniform1i(mImpl->uLitSkinned, 1);
        if (boundVao != draw.mesh->vao) {
            mImpl->gl.glBindVertexArray(draw.mesh->vao);
            boundVao = draw.mesh->vao;
        }
        drawMeshOpaqueOrQueueBlend(*draw.mesh, model, true, shadowEnabled, &draw.bonePalette, distSq);
    }
    mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);

    // Pass 2: deferred back-to-front sorted alpha-blended geometry (depth test on, depth write off).
    if (!pendingBlends.empty()) {
        std::stable_sort(pendingBlends.begin(), pendingBlends.end(),
                         [](const PendingBlendDraw &a, const PendingBlendDraw &b) {
                             return a.distSq > b.distSq;
                         });
        glEnable(GL_BLEND);
        auto nifBlendToGl = [](uint8_t mode, GLenum fallback) -> GLenum {
            switch (mode) {
            case 0: return GL_ONE;
            case 1: return GL_ZERO;
            case 2: return GL_SRC_COLOR;
            case 3: return GL_ONE_MINUS_SRC_COLOR;
            case 4: return GL_DST_COLOR;
            case 5: return GL_ONE_MINUS_DST_COLOR;
            case 6: return GL_SRC_ALPHA;
            case 7: return GL_ONE_MINUS_SRC_ALPHA;
            case 8: return GL_DST_ALPHA;
            case 9: return GL_ONE_MINUS_DST_ALPHA;
            case 10: return GL_SRC_ALPHA_SATURATE;
            default: return fallback;
            }
        };
        GLenum lastSrc = GL_SRC_ALPHA;
        GLenum lastDst = GL_ONE_MINUS_SRC_ALPHA;
        glBlendFunc(lastSrc, lastDst);
        glDepthMask(GL_FALSE);
        if (hdrActive) {
            const GLenum colorOnly[1] = {GL_COLOR_ATTACHMENT0};
            mImpl->gl.glDrawBuffers(1, colorOnly);
        }
        bool lastDecalOffset = false;
        glFrontFace(GL_CCW);
        glCullFace(GL_BACK);
        for (const PendingBlendDraw &item : pendingBlends) {
            if (item.range->isDecal != lastDecalOffset) {
                if (item.range->isDecal) {
                    glEnable(GL_POLYGON_OFFSET_FILL);
                    glPolygonOffset(-2.0f, -4.0f);
                } else {
                    glDisable(GL_POLYGON_OFFSET_FILL);
                }
                lastDecalOffset = item.range->isDecal;
            }
            const GLenum srcFactor = nifBlendToGl(item.range->alphaSrcBlend, GL_SRC_ALPHA);
            const GLenum dstFactor = nifBlendToGl(item.range->alphaDstBlend, GL_ONE_MINUS_SRC_ALPHA);
            if (srcFactor != lastSrc || dstFactor != lastDst) {
                glBlendFunc(srcFactor, dstFactor);
                lastSrc = srcFactor;
                lastDst = dstFactor;
            }
            if (item.range->twoSided)
                glDisable(GL_CULL_FACE);
            else
                glEnable(GL_CULL_FACE);
            mImpl->gl.glUniform1i(mImpl->uLitShadowEnabled, item.shadowEnabled ? 1 : 0);
            mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, item.model.m);
            if (item.skinned && item.bonePalette != nullptr && !item.bonePalette->empty()) {
                uploadBonePalette(*item.bonePalette);
                mImpl->gl.glUniform1i(mImpl->uLitSkinned, 1);
            } else {
                mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);
            }
            if (item.mesh->vao != boundVao) {
                mImpl->gl.glBindVertexArray(item.mesh->vao);
                boundVao = item.mesh->vao;
            }
            bindAndDrawRange(*item.range);
        }
        glDisable(GL_CULL_FACE);
        mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);
        mImpl->gl.glUniform1i(mImpl->uLitShadowEnabled, shadowEnabled ? 1 : 0);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        if (hdrActive) {
            const GLenum bothBuffers[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
            mImpl->gl.glDrawBuffers(2, bothBuffers);
        }
    }
    mImpl->gl.glActiveTexture(GL_TEXTURE0);

    // Fallback world-space water when post-processing/composite is unavailable. With HDR
    // active, water is shaded in the composite pass using the scene depth buffer for
    // shoreline absorption/foam, Fresnel sky tint and interior cell bounds.
    if (!hdrActive && skyDomeVisible && exteriorCell && world.hasWater) {
        // Exterior sea level: game z = 0 -> engine y = 0, depth-tested against terrain and refs.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        mImpl->gl.glUseProgram(mImpl->waterProgram);
        mImpl->gl.glUniform1i(mImpl->uWaterHdrOutput, hdrActive ? 1 : 0);
        mImpl->gl.glUniformMatrix4fv(mImpl->uWaterViewProj, 1, GL_FALSE, viewProj.m);
        mImpl->gl.glUniform3f(mImpl->uWaterCenter, camera.eye.x, 0.0f, camera.eye.z);
        mImpl->gl.glUniform1f(mImpl->uWaterHalfExtent, 2048.0f);
        mImpl->gl.glUniform1f(mImpl->uWaterY, world.waterLevel);
        mImpl->gl.glUniform3f(mImpl->uWaterCameraPos, camera.eye.x, camera.eye.y, camera.eye.z);
        mImpl->gl.glUniform3f(mImpl->uWaterColor, env.waterColor.x, env.waterColor.y, env.waterColor.z);
        mImpl->gl.glUniform3f(mImpl->uWaterFogColor, env.fogColor.x, env.fogColor.y, env.fogColor.z);
        mImpl->gl.glUniform1f(mImpl->uWaterFogStart, env.fogStart);
        mImpl->gl.glUniform1f(mImpl->uWaterFogEnd, env.fogEnd);
        mImpl->gl.glUniform3f(mImpl->uWaterSkyZenith, env.skyZenith.x, env.skyZenith.y, env.skyZenith.z);
        mImpl->gl.glUniform3f(mImpl->uWaterSkyHorizon, env.skyHorizon.x, env.skyHorizon.y, env.skyHorizon.z);
        mImpl->gl.glUniform3f(mImpl->uWaterSunDir, sunDir.x, sunDir.y, sunDir.z);
        mImpl->gl.glUniform3f(mImpl->uWaterSunColor, env.sunColor.x, env.sunColor.y, env.sunColor.z);
        mImpl->gl.glUniform1f(mImpl->uWaterTime, timeSeconds);
        mImpl->gl.glUniform1f(mImpl->uWaterCloudCover, std::clamp(env.cloudCover, 0.0f, 1.0f));
        mImpl->gl.glBindVertexArray(mImpl->skyVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    if (skyDomeVisible && exteriorCell && env.weatherKind != 0 && env.weatherIntensity > 0.0f) {
        mImpl->gl.glUseProgram(mImpl->weatherProgram);
        mImpl->gl.glUniformMatrix4fv(mImpl->uWeatherViewProj, 1, GL_FALSE, viewProj.m);
        mImpl->gl.glUniform3f(mImpl->uWeatherCamPos, camera.eye.x, camera.eye.y, camera.eye.z);
        mImpl->gl.glUniform1f(mImpl->uWeatherTime, timeSeconds);
        mImpl->gl.glUniform1i(mImpl->uWeatherKind, env.weatherKind);
        mImpl->gl.glUniform1f(mImpl->uWeatherIntensity, env.weatherIntensity);
        mImpl->gl.glUniform3f(mImpl->uWeatherColor, env.weatherColor.x, env.weatherColor.y, env.weatherColor.z);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        mImpl->gl.glBindVertexArray(mImpl->weatherVao);
        glDrawArrays(GL_POINTS, 0, 900);
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    if (!vfxParticles.empty() && mImpl->vfxProgram != 0 && mImpl->vfxVao != 0) {
        // World-space additive glow particles for combat/spell VFX.
        std::vector<float> data;
        data.reserve(vfxParticles.size() * 8);
        for (const RenderVfxParticle &p : vfxParticles) {
            data.push_back(p.position.x);
            data.push_back(p.position.y);
            data.push_back(p.position.z);
            data.push_back(p.r);
            data.push_back(p.g);
            data.push_back(p.b);
            data.push_back(p.a);
            data.push_back(p.size);
        }
        mImpl->gl.glUseProgram(mImpl->vfxProgram);
        mImpl->gl.glUniformMatrix4fv(mImpl->uVfxViewProj, 1, GL_FALSE, viewProj.m);
        mImpl->gl.glBindVertexArray(mImpl->vfxVao);
        mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, mImpl->vfxVbo);
        mImpl->gl.glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(),
                               GL_DYNAMIC_DRAW);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glDepthMask(GL_FALSE);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        glDrawArrays(GL_POINTS, 0, GLsizei(vfxParticles.size()));
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    if (hdrActive) {
        const int bw = std::max(1, width / 2);
        const int bh = std::max(1, height / 2);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        mImpl->gl.glBindVertexArray(mImpl->skyVao);

        // Pass 1: bright-pass bloom extract -> bloomFbo[0].
        mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->bloomFbo[0]);
        glViewport(0, 0, bw, bh);
        mImpl->gl.glUseProgram(mImpl->bloomExtractProgram);
        mImpl->gl.glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, mImpl->hdrColorTex);
        mImpl->gl.glUniform1i(mImpl->uBloomExtractScene, 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);

        // Pass 2: 2-iteration separable Gaussian blur (tight 1.0x + wide 2.25x spread).
        mImpl->gl.glUseProgram(mImpl->bloomBlurProgram);
        mImpl->gl.glUniform1i(mImpl->uBloomBlurTex, 0);
        const float blurScales[2] = {1.0f, 2.25f};
        for (float bScale : blurScales) {
            mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->bloomFbo[1]);
            glBindTexture(GL_TEXTURE_2D, mImpl->bloomTex[0]);
            mImpl->gl.glUniform2f(mImpl->uBloomBlurDir, bScale / float(bw), 0.0f);
            glDrawArrays(GL_TRIANGLES, 0, 3);

            mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, mImpl->bloomFbo[0]);
            glBindTexture(GL_TEXTURE_2D, mImpl->bloomTex[1]);
            mImpl->gl.glUniform2f(mImpl->uBloomBlurDir, 0.0f, bScale / float(bh));
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }

        // Pass 3: composite HDR + Bloom + depth-based SSAO + ACES tone map -> backbuffer.
        mImpl->gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        mImpl->gl.glUseProgram(mImpl->compositeProgram);
        mImpl->gl.glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, mImpl->hdrColorTex);
        mImpl->gl.glUniform1i(mImpl->uCompScene, 0);
        mImpl->gl.glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, mImpl->bloomTex[0]);
        mImpl->gl.glUniform1i(mImpl->uCompBloom, 1);
        mImpl->gl.glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, mImpl->hdrDepthTex);
        mImpl->gl.glUniform1i(mImpl->uCompDepth, 2);
        mImpl->gl.glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, mImpl->hdrNormalTex);
        mImpl->gl.glUniform1i(mImpl->uCompGBuffer, 3);
        mImpl->gl.glUniform2f(mImpl->uCompTexelSize, 1.0f / float(width), 1.0f / float(height));
        mImpl->gl.glUniform1f(mImpl->uCompNear, kNearPlane);
        mImpl->gl.glUniform1f(mImpl->uCompFar, mImpl->viewDistanceMeters);
        mImpl->gl.glUniform1i(mImpl->uCompSsaoEnabled, 1);
        Mat4 invViewProj{};
        if (InvertMat4(viewProj, invViewProj)) {
            mImpl->gl.glUniformMatrix4fv(mImpl->uCompInvViewProj, 1, GL_FALSE, invViewProj.m);
        }
        mImpl->gl.glUniformMatrix4fv(mImpl->uCompViewProj, 1, GL_FALSE, viewProj.m);
        mImpl->gl.glUniform3f(mImpl->uCompCamPos, camera.eye.x, camera.eye.y, camera.eye.z);
        mImpl->gl.glUniform1i(mImpl->uCompSsrEnabled, 1);
        // Composite runs in linear HDR space: convert authored sRGB env colours like the lit/sky shaders do.
        auto toLin3 = [](const Vec3 &c) {
            return Vec3{std::pow(std::clamp(c.x, 0.0f, 1.0f), 2.2f),
                        std::pow(std::clamp(c.y, 0.0f, 1.0f), 2.2f),
                        std::pow(std::clamp(c.z, 0.0f, 1.0f), 2.2f)};
        };
        const Vec3 linSkyZenith = toLin3(env.skyZenith);
        const Vec3 linSkyHorizon = toLin3(env.skyHorizon);
        const Vec3 linGround = toLin3(env.groundColor);
        // Reflection fallback blends sky and ambient so interior misses never go pitch black.
        mImpl->gl.glUniform3f(mImpl->uCompSsrSkyZenith, linSkyZenith.x * 0.6f + env.ambient.x * 0.8f,
                              linSkyZenith.y * 0.6f + env.ambient.y * 0.8f,
                              linSkyZenith.z * 0.6f + env.ambient.z * 0.8f);
        mImpl->gl.glUniform3f(mImpl->uCompSsrSkyHorizon, linSkyHorizon.x * 0.6f + env.ambient.x * 0.7f,
                              linSkyHorizon.y * 0.6f + env.ambient.y * 0.7f,
                              linSkyHorizon.z * 0.6f + env.ambient.z * 0.7f);
        mImpl->gl.glUniform3f(mImpl->uCompSsrGround, linGround.x * 0.5f + env.ambient.x * 0.4f,
                              linGround.y * 0.5f + env.ambient.y * 0.4f,
                              linGround.z * 0.5f + env.ambient.z * 0.4f);
        const bool waterVisible = world.hasWater;
        mImpl->gl.glUniform1i(mImpl->uCompWaterEnabled, waterVisible ? 1 : 0);
        if (waterVisible) {
            float bounds[4] = {camera.eye.x, camera.eye.z, 1.0e9f, 1.0e9f};
            if (!exteriorCell) {
                float minX = 1.0e9f, maxX = -1.0e9f, minZ = 1.0e9f, maxZ = -1.0e9f;
                for (const GameInstance &inst : world.cell.instances) {
                    if (inst.collected)
                        continue;
                    minX = std::min(minX, inst.position.x);
                    maxX = std::max(maxX, inst.position.x);
                    minZ = std::min(minZ, inst.position.z);
                    maxZ = std::max(maxZ, inst.position.z);
                }
                if (maxX >= minX && maxZ >= minZ) {
                    bounds[0] = 0.5f * (minX + maxX);
                    bounds[1] = 0.5f * (minZ + maxZ);
                    bounds[2] = std::max(2.0f, 0.5f * (maxX - minX) + 2.0f);
                    bounds[3] = std::max(2.0f, 0.5f * (maxZ - minZ) + 2.0f);
                }
            }
            const Vec3 linWater = toLin3(env.waterColor);
            mImpl->gl.glUniform1f(mImpl->uCompWaterLevel, world.waterLevel);
            mImpl->gl.glUniform1f(mImpl->uCompWaterTime, timeSeconds);
            mImpl->gl.glUniform3f(mImpl->uCompWaterColor, linWater.x, linWater.y, linWater.z);
            mImpl->gl.glUniform3f(mImpl->uCompWaterSkyZenith, linSkyZenith.x, linSkyZenith.y, linSkyZenith.z);
            mImpl->gl.glUniform3f(mImpl->uCompWaterSkyHorizon, linSkyHorizon.x, linSkyHorizon.y, linSkyHorizon.z);
            mImpl->gl.glUniform3f(mImpl->uCompWaterSunDir, sunDir.x, sunDir.y, sunDir.z);
            mImpl->gl.glUniform3f(mImpl->uCompWaterSunColor, env.sunColor.x, env.sunColor.y, env.sunColor.z);
            mImpl->gl.glUniform4fv(mImpl->uCompWaterBounds, 1, bounds);
        }
        mImpl->gl.glUniform1i(mImpl->uCompImgHasGrading, env.hasImageSpace ? 1 : 0);
        if (env.hasImageSpace) {
            mImpl->gl.glUniform1f(mImpl->uCompBloomScale, env.imgBloomScale);
            mImpl->gl.glUniform3f(mImpl->uCompImgSatBrightContrast,
                                  env.imgSaturation, env.imgBrightness, env.imgContrast);
            const float tv[4] = {env.imgTintColor.x, env.imgTintColor.y, env.imgTintColor.z, env.imgTintAmount};
            mImpl->gl.glUniform4fv(mImpl->uCompImgTint, 1, tv);
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);

        mImpl->gl.glActiveTexture(GL_TEXTURE0);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
    }

    mImpl->gl.glBindVertexArray(0);
    mImpl->gl.glUseProgram(0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

const std::string &GlRenderer::GlVersion() const { return mImpl->glVersion; }
const std::string &GlRenderer::GlRendererName() const { return mImpl->glRendererName; }
uint64_t GlRenderer::LastFrameCulledInstances() const { return mImpl ? mImpl->lastCulledInstances : 0; }
uint64_t GlRenderer::LastFrameShadowCulled() const { return mImpl ? mImpl->lastShadowCulled : 0; }
size_t GlRenderer::CachedLightCount() const { return mImpl ? mImpl->cachedLightIndices.size() : 0; }

} // namespace openck
