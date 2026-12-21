// OpenCK v3.0: zero-Qt OpenGL 3.3 core renderer (lit vertex-color/texture shader + sky/fog).
#pragma once

#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"

#include <memory>
#include <string>
#include <vector>

namespace openck {

struct RenderMesh {
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    struct Range {
        unsigned int firstIndex = 0;
        unsigned int indexCount = 0;
        unsigned int texture = 0; // 0 = vertex colors only
    };
    std::vector<Range> ranges;
};

struct RenderCamera {
    Vec3 eye{};
    float yaw = 0.0f;   // radians, 0 looks along -Z
    float pitch = 0.0f; // radians, positive looks up
    float fovY = 1.15f;
    float aspect = 16.0f / 9.0f;
};

class GlRenderer {
public:
    GlRenderer();
    ~GlRenderer();
    GlRenderer(const GlRenderer &) = delete;
    GlRenderer &operator=(const GlRenderer &) = delete;

    bool Initialize(std::string &error);
    void Shutdown();

    bool CreateModelMesh(const NifModel &model, const std::string &dataDir, RenderMesh &out, std::string &error);
    void DestroyMesh(RenderMesh &mesh);
    void RenderFrame(const GameWorld &world, const std::vector<RenderMesh> &meshes, const RenderCamera &camera,
                     int width, int height);

    const std::string &GlVersion() const;
    const std::string &GlRendererName() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
