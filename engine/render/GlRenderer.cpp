#include "render/GlRenderer.hpp"

#include "io/BsaReader.hpp"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace openck {
namespace {

struct GlApi {
#define OPENCK_GL_FUNCTIONS(X)                                                                                         \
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
    X(PFNGLUNIFORM3FPROC, glUniform3f)                                                                                 \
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
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)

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

Mat4 ModelMatrix(Vec3 position, Quat q)
{
    float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f) {
        q = Quat{};
        len = 1.0f;
    }
    const float inv = 1.0f / len;
    const float x = q.x * inv, y = q.y * inv, z = q.z * inv, w = q.w * inv;
    Mat4 r;
    r.m[0] = 1.0f - 2.0f * (y * y + z * z);
    r.m[1] = 2.0f * (x * y + w * z);
    r.m[2] = 2.0f * (x * z - w * y);
    r.m[3] = 0.0f;
    r.m[4] = 2.0f * (x * y - w * z);
    r.m[5] = 1.0f - 2.0f * (x * x + z * z);
    r.m[6] = 2.0f * (y * z + w * x);
    r.m[7] = 0.0f;
    r.m[8] = 2.0f * (x * z + w * y);
    r.m[9] = 2.0f * (y * z - w * x);
    r.m[10] = 1.0f - 2.0f * (x * x + y * y);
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

const char *kLitVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUV;
layout(location = 4) in ivec4 aBoneIndices;
layout(location = 5) in vec4 aBoneWeights;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat4 uBonePalette[64];
uniform int uSkinned;
out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
out vec2 vUV;
void main() {
    mat4 skinMatrix = mat4(1.0);
    if (uSkinned != 0) {
        skinMatrix = uBonePalette[aBoneIndices.x] * aBoneWeights.x +
                     uBonePalette[aBoneIndices.y] * aBoneWeights.y +
                     uBonePalette[aBoneIndices.z] * aBoneWeights.z +
                     uBonePalette[aBoneIndices.w] * aBoneWeights.w;
    }
    vec4 world = uModel * (skinMatrix * vec4(aPos, 1.0));
    vWorldPos = world.xyz;
    vNormal = mat3(uModel) * (mat3(skinMatrix) * aNormal);
    vColor = aColor;
    vUV = aUV;
    gl_Position = uViewProj * world;
}
)GLSL";

const char *kLitFragmentShader = R"GLSL(#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColor;
in vec2 vUV;
uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform vec3 uFogColor;
uniform float uFogStart;
uniform float uFogEnd;
uniform sampler2D uDiffuse;
uniform int uHasDiffuse;
out vec4 fragColor;
void main() {
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) {
        N = -N;
    }
    vec4 base = vColor;
    if (uHasDiffuse != 0) {
        base.rgb *= texture(uDiffuse, vUV).rgb;
    }
    float ndl = max(dot(N, normalize(uSunDir)), 0.0);
    vec3 hemi = mix(vec3(0.55, 0.55, 0.60), vec3(1.0, 1.0, 1.0), N.y * 0.5 + 0.5);
    vec3 light = uAmbient * hemi + uSunColor * ndl;
    vec3 color = base.rgb * light;
    float dist = distance(vWorldPos, uCameraPos);
    float fog = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
    color = mix(color, uFogColor, fog * fog * (3.0 - 2.0 * fog));
    fragColor = vec4(color, base.a);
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
out vec4 fragColor;
void main() {
    vec3 dir = normalize(uCamForward + uCamRight * (vNdc.x * uAspect * uTanHalfFov) +
                         uCamUp * (vNdc.y * uTanHalfFov));
    float up = clamp(dir.y, -1.0, 1.0);
    vec3 sky = mix(uSkyHorizon, uSkyZenith, pow(clamp(up, 0.0, 1.0), 0.55));
    vec3 ground = mix(uSkyHorizon, uGroundColor, clamp(-up * 2.0, 0.0, 1.0));
    fragColor = vec4(up >= 0.0 ? sky : ground, 1.0);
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
out vec4 fragColor;
void main() {
    float dist = distance(vWorldPos, uCameraPos);
    float fog = clamp((dist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);
    vec3 color = mix(uWaterColor, uFogColor, fog * fog * (3.0 - 2.0 * fog));
    fragColor = vec4(color, 0.72);
}
)GLSL";

} // namespace

struct GlRenderer::Impl {
    GlApi gl;
    unsigned int litProgram = 0;
    unsigned int skyProgram = 0;
    unsigned int waterProgram = 0;
    unsigned int skyVao = 0;
    unsigned int whiteTexture = 0;

    int uLitModel = -1, uLitViewProj = -1, uLitCameraPos = -1, uLitSunDir = -1, uLitSunColor = -1, uLitAmbient = -1;
    int uLitFogColor = -1, uLitFogStart = -1, uLitFogEnd = -1, uLitDiffuse = -1, uLitHasDiffuse = -1;
    int uLitBones = -1, uLitSkinned = -1;
    int uSkyForward = -1, uSkyRight = -1, uSkyUp = -1, uSkyTanHalfFov = -1, uSkyAspect = -1;
    int uSkyZenith = -1, uSkyHorizon = -1, uSkyGround = -1;
    int uWaterViewProj = -1, uWaterCenter = -1, uWaterHalfExtent = -1, uWaterY = -1, uWaterCameraPos = -1;
    int uWaterColor = -1, uWaterFogColor = -1, uWaterFogStart = -1, uWaterFogEnd = -1;

    std::unordered_map<std::string, unsigned int> textureCache;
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

    unsigned int ResolveTexture(const std::string &texturePath, const std::string &dataDir,
                                const std::vector<BsaReader> *bsaArchives = nullptr)
    {
        if (texturePath.empty())
            return 0;
        std::string rel = texturePath;
        std::replace(rel.begin(), rel.end(), '\\', '/');
        while (!rel.empty() && rel.front() == '/')
            rel.erase(rel.begin());
        const std::string full = dataDir + "/" + rel;
        const std::string key = full;
        auto it = textureCache.find(key);
        if (it != textureCache.end())
            return it->second;
        // Morrowind NIFs reference bare TGA names; retail BSAs store textures/<name>.dds.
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
        candidates.push_back(rel);
        candidates.push_back("textures/" + rel);
        if (withDds(rel) != rel) {
            candidates.push_back(withDds(rel));
            candidates.push_back("textures/" + withDds(rel));
        }
        RgbaImage image;
        std::string error;
        bool loaded = false;
        for (const std::string &candidate : candidates) {
            if (LoadTextureImage(dataDir + "/" + candidate, image, error)) {
                loaded = true;
                break;
            }
        }
        if (!loaded && bsaArchives != nullptr) {
            for (const BsaReader &archive : *bsaArchives) {
                for (const std::string &candidate : candidates) {
                    std::vector<uint8_t> bytes;
                    if (!archive.Extract(candidate, bytes, nullptr))
                        continue;
                    std::string decodeError;
                    if (DecodeTextureMemory(bytes.data(), bytes.size(), image, decodeError)) {
                        loaded = true;
                        error.clear();
                        break;
                    }
                    error = archive.Path() + ":" + candidate + ": " + decodeError;
                }
                if (loaded)
                    break;
            }
        }
        if (!loaded) {
            std::fprintf(stderr, "openck_engine: texture skipped: %s\n", error.c_str());
            textureCache[key] = 0;
            return 0;
        }
        unsigned int tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(image.width), GLsizei(image.height), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, image.pixels.data());
        gl.glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glBindTexture(GL_TEXTURE_2D, 0);
        textureCache[key] = tex;
        return tex;
    }
};

GlRenderer::GlRenderer() : mImpl(std::make_unique<Impl>()) {}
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

    if (!mImpl->CompileProgram(kLitVertexShader, kLitFragmentShader, mImpl->litProgram, error))
        return false;
    if (!mImpl->CompileProgram(kSkyVertexShader, kSkyFragmentShader, mImpl->skyProgram, error)) {
        mImpl->gl.glDeleteProgram(mImpl->litProgram);
        mImpl->litProgram = 0;
        return false;
    }
    if (!mImpl->CompileProgram(kWaterVertexShader, kWaterFragmentShader, mImpl->waterProgram, error)) {
        mImpl->gl.glDeleteProgram(mImpl->litProgram);
        mImpl->litProgram = 0;
        mImpl->gl.glDeleteProgram(mImpl->skyProgram);
        mImpl->skyProgram = 0;
        return false;
    }
    mImpl->gl.glGenVertexArrays(1, &mImpl->skyVao);

    mImpl->uLitModel = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uModel");
    mImpl->uLitViewProj = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uViewProj");
    mImpl->uLitCameraPos = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uCameraPos");
    mImpl->uLitSunDir = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSunDir");
    mImpl->uLitSunColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSunColor");
    mImpl->uLitAmbient = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uAmbient");
    mImpl->uLitFogColor = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogColor");
    mImpl->uLitFogStart = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogStart");
    mImpl->uLitFogEnd = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uFogEnd");
    mImpl->uLitDiffuse = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uDiffuse");
    mImpl->uLitHasDiffuse = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uHasDiffuse");
    mImpl->uLitBones = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uBonePalette[0]");
    mImpl->uLitSkinned = mImpl->gl.glGetUniformLocation(mImpl->litProgram, "uSkinned");
    mImpl->uSkyForward = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamForward");
    mImpl->uSkyRight = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamRight");
    mImpl->uSkyUp = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uCamUp");
    mImpl->uSkyTanHalfFov = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uTanHalfFov");
    mImpl->uSkyAspect = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uAspect");
    mImpl->uSkyZenith = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSkyZenith");
    mImpl->uSkyHorizon = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSkyHorizon");
    mImpl->uSkyGround = mImpl->gl.glGetUniformLocation(mImpl->skyProgram, "uSkyGround");
    mImpl->uWaterViewProj = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uViewProj");
    mImpl->uWaterCenter = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uCenter");
    mImpl->uWaterHalfExtent = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uHalfExtent");
    mImpl->uWaterY = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uWaterY");
    mImpl->uWaterCameraPos = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uCameraPos");
    mImpl->uWaterColor = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uWaterColor");
    mImpl->uWaterFogColor = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogColor");
    mImpl->uWaterFogStart = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogStart");
    mImpl->uWaterFogEnd = mImpl->gl.glGetUniformLocation(mImpl->waterProgram, "uFogEnd");

    // 1x1 white texture for untextured ranges.
    const uint8_t white[4] = {255, 255, 255, 255};
    glGenTextures(1, &mImpl->whiteTexture);
    glBindTexture(GL_TEXTURE_2D, mImpl->whiteTexture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    mImpl->initialized = true;
    return true;
}

void GlRenderer::Shutdown()
{
    if (!mImpl || !mImpl->initialized)
        return;
    for (auto &entry : mImpl->textureCache) {
        if (entry.second != 0)
            glDeleteTextures(1, &entry.second);
    }
    mImpl->textureCache.clear();
    if (mImpl->whiteTexture != 0) {
        glDeleteTextures(1, &mImpl->whiteTexture);
        mImpl->whiteTexture = 0;
    }
    if (mImpl->skyVao != 0) {
        mImpl->gl.glDeleteVertexArrays(1, &mImpl->skyVao);
        mImpl->skyVao = 0;
    }
    if (mImpl->litProgram != 0) {
        mImpl->gl.glDeleteProgram(mImpl->litProgram);
        mImpl->litProgram = 0;
    }
    if (mImpl->skyProgram != 0) {
        mImpl->gl.glDeleteProgram(mImpl->skyProgram);
        mImpl->skyProgram = 0;
    }
    if (mImpl->waterProgram != 0) {
        mImpl->gl.glDeleteProgram(mImpl->waterProgram);
        mImpl->waterProgram = 0;
    }
    mImpl->initialized = false;
}

bool GlRenderer::CreateModelMesh(const NifModel &model, const std::string &dataDir, RenderMesh &out, std::string &error,
                                 const std::vector<BsaReader> *bsaArchives)
{
    out = RenderMesh{};
    error.clear();
    if (!mImpl->initialized) {
        error = "renderer is not initialized";
        return false;
    }
    static_assert(sizeof(NifVertex) == 12 * sizeof(float), "NifVertex must be tightly packed");
    if (model.vertices.empty() || model.indices.empty()) {
        error = "model has no geometry";
        return false;
    }
    if (model.vertices.size() > size_t(std::numeric_limits<uint32_t>::max())) {
        error = "model vertex buffer too large";
        return false;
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
    mImpl->gl.glBindVertexArray(0);
    mImpl->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    mImpl->gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    for (const NifShape &shape : model.shapes) {
        if (shape.indexCount == 0)
            continue;
        RenderMesh::Range range;
        range.firstIndex = shape.firstIndex;
        range.indexCount = std::min<unsigned int>(shape.indexCount, static_cast<unsigned int>(model.indices.size() -
                                                                                             std::min<size_t>(shape.firstIndex, model.indices.size())));
        if (range.firstIndex >= model.indices.size())
            continue;
        range.texture = mImpl->ResolveTexture(shape.diffuseTexture, dataDir, bsaArchives);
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
                                   std::string &error, const std::vector<BsaReader> *bsaArchives)
{
    SkinnedMeshRange range;
    range.firstIndex = 0;
    range.indexCount = static_cast<uint32_t>(indices.size());
    range.diffuseTexture = diffuseTexture;
    return CreateSkinnedModelMesh(vertices, indices, {range}, dataDir, out, error, bsaArchives);
}

bool GlRenderer::CreateSkinnedModelMesh(const std::vector<SkinnedVertex> &vertices,
                                        const std::vector<uint32_t> &indices,
                                        const std::vector<SkinnedMeshRange> &ranges, const std::string &dataDir,
                                        RenderMesh &out, std::string &error,
                                        const std::vector<BsaReader> *bsaArchives)
{
    out = RenderMesh{};
    error.clear();
    if (!mImpl->initialized) {
        error = "renderer is not initialized";
        return false;
    }
    static_assert(sizeof(SkinnedVertex) == 80, "SkinnedVertex layout must be 80 bytes");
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
    constexpr int kMaxBones = 64;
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
                if (v.boneIndices[k] >= static_cast<uint32_t>(kMaxBones)) {
                    error = "skinned vertex bone index out of range (max 64 bones)";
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
    mImpl->gl.glEnableVertexAttribArray(4);
    mImpl->gl.glVertexAttribIPointer(4, 4, GL_UNSIGNED_INT, stride, reinterpret_cast<const void *>(48));
    mImpl->gl.glEnableVertexAttribArray(5);
    mImpl->gl.glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(64));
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
        range.texture = mImpl->ResolveTexture(srcRange.diffuseTexture, dataDir, bsaArchives);
        out.ranges.push_back(range);
    }
    if (out.ranges.empty()) {
        error = "skinned model has no non-empty ranges";
        DestroyMesh(out);
        return false;
    }
    out.skinned = true;
    out.maxBoneIndex = maxBoneIndex;
    return true;
}

void GlRenderer::DestroyMesh(RenderMesh &mesh)
{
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

void GlRenderer::RenderFrame(const GameWorld &world, const std::vector<RenderMesh> &meshes, const RenderCamera &camera,
                             int width, int height, const std::vector<SkinnedDraw> &skinnedDraws,
                             const RenderEnvironment *environment)
{
    if (!mImpl->initialized || width <= 0 || height <= 0)
        return;
    const RenderEnvironment env = environment != nullptr ? *environment : RenderEnvironment{};
    const float aspect = height > 0 ? float(width) / float(height) : 1.0f;
    const float fovY = camera.fovY;
    const Vec3 forward = ForwardFromYawPitch(camera.yaw, camera.pitch);
    const Vec3 right = RightFromYaw(camera.yaw);
    const Vec3 up = Normalize(Cross(right, forward));

    glViewport(0, 0, width, height);
    glClearColor(env.fogColor.x, env.fogColor.y, env.fogColor.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Sky gradient.
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    mImpl->gl.glUseProgram(mImpl->skyProgram);
    mImpl->gl.glUniform3f(mImpl->uSkyForward, forward.x, forward.y, forward.z);
    mImpl->gl.glUniform3f(mImpl->uSkyRight, right.x, right.y, right.z);
    mImpl->gl.glUniform3f(mImpl->uSkyUp, up.x, up.y, up.z);
    mImpl->gl.glUniform1f(mImpl->uSkyTanHalfFov, std::tan(fovY * 0.5f));
    mImpl->gl.glUniform1f(mImpl->uSkyAspect, aspect);
    mImpl->gl.glUniform3f(mImpl->uSkyZenith, env.skyZenith.x, env.skyZenith.y, env.skyZenith.z);
    mImpl->gl.glUniform3f(mImpl->uSkyHorizon, env.skyHorizon.x, env.skyHorizon.y, env.skyHorizon.z);
    mImpl->gl.glUniform3f(mImpl->uSkyGround, env.groundColor.x, env.groundColor.y, env.groundColor.z);
    mImpl->gl.glBindVertexArray(mImpl->skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // Opaque lit scene.
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    const Mat4 view = ViewMatrix(camera.eye, forward, right, up);
    const Mat4 proj = Perspective(fovY, aspect, 0.05f, 200.0f);
    const Mat4 viewProj = MulMat(proj, view);

    mImpl->gl.glUseProgram(mImpl->litProgram);
    mImpl->gl.glUniformMatrix4fv(mImpl->uLitViewProj, 1, GL_FALSE, viewProj.m);
    mImpl->gl.glUniform3f(mImpl->uLitCameraPos, camera.eye.x, camera.eye.y, camera.eye.z);
    const Vec3 sunDir = Normalize(env.sunDirection);
    mImpl->gl.glUniform3f(mImpl->uLitSunDir, sunDir.x, sunDir.y, sunDir.z);
    mImpl->gl.glUniform3f(mImpl->uLitSunColor, env.sunColor.x, env.sunColor.y, env.sunColor.z);
    mImpl->gl.glUniform3f(mImpl->uLitAmbient, env.ambient.x, env.ambient.y, env.ambient.z);
    mImpl->gl.glUniform3f(mImpl->uLitFogColor, env.fogColor.x, env.fogColor.y, env.fogColor.z);
    mImpl->gl.glUniform1f(mImpl->uLitFogStart, env.fogStart);
    mImpl->gl.glUniform1f(mImpl->uLitFogEnd, env.fogEnd);
    mImpl->gl.glUniform1i(mImpl->uLitDiffuse, 0);
    mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);
    mImpl->gl.glActiveTexture(GL_TEXTURE0);

    auto drawMeshRanges = [&](const RenderMesh &mesh) {
        for (const RenderMesh::Range &range : mesh.ranges) {
            if (range.texture != 0) {
                glBindTexture(GL_TEXTURE_2D, range.texture);
                mImpl->gl.glUniform1i(mImpl->uLitHasDiffuse, 1);
            } else {
                glBindTexture(GL_TEXTURE_2D, mImpl->whiteTexture);
                mImpl->gl.glUniform1i(mImpl->uLitHasDiffuse, 0);
            }
            glDrawElements(GL_TRIANGLES, GLsizei(range.indexCount), GL_UNSIGNED_INT,
                           reinterpret_cast<const void *>(uintptr_t(range.firstIndex) * sizeof(uint32_t)));
        }
    };

    for (const GameInstance &inst : world.cell.instances) {
        if (inst.collected || inst.modelIndex >= meshes.size() || inst.assembledCharacter)
            continue;
        const RenderMesh &mesh = meshes[inst.modelIndex];
        if (mesh.vao == 0 || mesh.skinned)
            continue;
        const Mat4 model = ModelMatrix(inst.position, inst.rotation);
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, model.m);
        mImpl->gl.glBindVertexArray(mesh.vao);
        drawMeshRanges(mesh);
    }

    constexpr size_t kMaxBones = 64;
    for (const SkinnedDraw &draw : skinnedDraws) {
        if (draw.mesh == nullptr || draw.mesh->vao == 0 || !draw.mesh->skinned)
            continue;
        if (draw.bonePalette.empty() || draw.bonePalette.size() > kMaxBones || draw.mesh->maxBoneIndex < 0 ||
            static_cast<size_t>(draw.mesh->maxBoneIndex) >= draw.bonePalette.size())
            continue;
        const Mat4 model = ModelMatrix(draw.position, draw.rotation);
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitModel, 1, GL_FALSE, model.m);
        mImpl->gl.glUniformMatrix4fv(mImpl->uLitBones, GLsizei(draw.bonePalette.size()), GL_FALSE,
                                     &draw.bonePalette[0].m[0]);
        mImpl->gl.glUniform1i(mImpl->uLitSkinned, 1);
        mImpl->gl.glBindVertexArray(draw.mesh->vao);
        drawMeshRanges(*draw.mesh);
    }
    mImpl->gl.glUniform1i(mImpl->uLitSkinned, 0);

    if (world.hasWater) {
        // Exterior sea level: game z = 0 -> engine y = 0, depth-tested against terrain and refs.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        mImpl->gl.glUseProgram(mImpl->waterProgram);
        mImpl->gl.glUniformMatrix4fv(mImpl->uWaterViewProj, 1, GL_FALSE, viewProj.m);
        mImpl->gl.glUniform3f(mImpl->uWaterCenter, camera.eye.x, 0.0f, camera.eye.z);
        mImpl->gl.glUniform1f(mImpl->uWaterHalfExtent, 2048.0f);
        mImpl->gl.glUniform1f(mImpl->uWaterY, 0.0f);
        mImpl->gl.glUniform3f(mImpl->uWaterCameraPos, camera.eye.x, camera.eye.y, camera.eye.z);
        mImpl->gl.glUniform3f(mImpl->uWaterColor, env.waterColor.x, env.waterColor.y, env.waterColor.z);
        mImpl->gl.glUniform3f(mImpl->uWaterFogColor, env.fogColor.x, env.fogColor.y, env.fogColor.z);
        mImpl->gl.glUniform1f(mImpl->uWaterFogStart, env.fogStart);
        mImpl->gl.glUniform1f(mImpl->uWaterFogEnd, env.fogEnd);
        mImpl->gl.glBindVertexArray(mImpl->skyVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    mImpl->gl.glBindVertexArray(0);
    mImpl->gl.glUseProgram(0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

const std::string &GlRenderer::GlVersion() const { return mImpl->glVersion; }
const std::string &GlRenderer::GlRendererName() const { return mImpl->glRendererName; }

} // namespace openck
