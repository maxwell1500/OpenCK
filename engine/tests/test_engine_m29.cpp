// Standalone M29 test (no Qt): BC7 DDS modes 0-7, malformed/truncated rejection,
// texture cache env budget parsing, and Skyrim SE 99-bone ragdoll name mapping.
#include "PhysicsWorld.hpp"
#include "anim/Skeleton.hpp"
#include "io/BsaReader.hpp"
#include "io/NifReader.hpp"
#include "physics/Ragdoll.hpp"
#include "render/GlRenderer.hpp"
#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace openck;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (std::fabs(a_ - e_) > double(tol)) {                                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

struct Bytes {
    std::vector<uint8_t> b;

    void U8(uint8_t v) { b.push_back(v); }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void Str(const char *s) { b.insert(b.end(), reinterpret_cast<const uint8_t *>(s), reinterpret_cast<const uint8_t *>(s) + std::strlen(s)); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
};

Bytes BuildDx10Dds(uint32_t dxgiFormat, const Bytes &payload, uint32_t width = 4, uint32_t height = 4)
{
    Bytes out;
    out.Str("DDS ");
    out.U32(124);
    out.U32(0x00081007u);
    out.U32(height);
    out.U32(width);
    out.U32(0);
    out.U32(0);
    out.U32(1);
    out.Zeros(44);
    out.U32(32);          // pixel format size
    out.U32(0x4u);        // DDPF_FOURCC
    out.U32(0x30315844u); // "DX10"
    out.Zeros(20);
    out.Zeros(20);
    out.U32(dxgiFormat);
    out.U32(3); // texture2d
    out.U32(0);
    out.U32(1);
    out.U32(0);
    out.Append(payload);
    return out;
}

// LSB-first bit writer matching BC7's little-endian 128-bit bitstream.
struct Bc7Writer {
    uint8_t block[16] = {};
    int bitPos = 0;

    void Write(uint32_t value, int bits)
    {
        for (int i = 0; i < bits; ++i) {
            if ((value >> i) & 1u)
                block[(bitPos + i) / 8] |= static_cast<uint8_t>(1u << ((bitPos + i) % 8));
        }
        bitPos += bits;
    }
};

Bytes BlockBytes(const uint8_t block[16])
{
    Bytes out;
    out.b.assign(block, block + 16);
    return out;
}

void CheckPixel(const RgbaImage &image, uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                int line)
{
    ++g_checks;
    if (image.pixels.size() != 64) {
        std::fprintf(stderr, "FAIL line %d: expected 4x4 RGBA, got %zu bytes\n", line, image.pixels.size());
        ++g_failures;
        return;
    }
    const uint8_t *p = &image.pixels[(size_t(y) * image.width + x) * 4u];
    if (p[0] != r || p[1] != g || p[2] != b || p[3] != a) {
        std::fprintf(stderr, "FAIL line %d: pixel(%u,%u)=(%u,%u,%u,%u) expected (%u,%u,%u,%u)\n", line, x, y, p[0],
                     p[1], p[2], p[3], r, g, b, a);
        ++g_failures;
    }
}

void TestBc7()
{
    std::string error;
    RgbaImage image;

    // Every mode 0..7 with zero payload bits after the mode prefix must decode
    // to deterministic opaque black (modes 0-3) or transparent black (4-7).
    for (uint32_t mode = 0; mode < 8; ++mode) {
        Bc7Writer w;
        w.Write(0, static_cast<int>(mode));
        w.Write(1, 1);
        const Bytes block = BlockBytes(w.block);
        const Bytes dds = BuildDx10Dds(98u, block);
        error.clear();
        const bool ok = DecodeDds(dds.b.data(), dds.b.size(), image, error);
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "BC7 mode %u decode error: %s\n", mode, error.c_str());
            continue;
        }
        CHECK(image.width == 4 && image.height == 4 && image.pixels.size() == 64);
        const uint8_t expectedAlpha = mode < 4 ? 255u : 0u;
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < 4; ++x)
                CheckPixel(image, x, y, 0, 0, 0, expectedAlpha, __LINE__);
    }

    // Mode 0: 3-subset partition 0, every RGB endpoint nibble 15, all p-bits 0.
    // Expanded 5-bit value 30 -> (30<<3)|(30>>2) = 247; alpha implicit 255.
    {
        Bc7Writer w;
        w.Write(1, 1);  // mode 0
        w.Write(0, 4);  // partition 0
        for (int c = 0; c < 3; ++c)
            for (int e = 0; e < 6; ++e)
                w.Write(15, 4);
        for (int e = 0; e < 6; ++e)
            w.Write(0, 1); // p-bits
        CHECK(w.bitPos == 83); // 45 index bits follow (with 3 anchor bits shortened)
        const Bytes block = BlockBytes(w.block);
        const Bytes dds = BuildDx10Dds(99u, block); // BC7_UNORM_SRGB path too
        error.clear();
        CHECK(DecodeDds(dds.b.data(), dds.b.size(), image, error));
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < 4; ++x)
                CheckPixel(image, x, y, 247, 247, 247, 255, __LINE__);
    }

    // Mode 5: rotation 0, RGB 7-bit endpoints (255,0,0)->(0,255,0), alpha 8-bit
    // endpoints 255->0, primary index 0 everywhere, secondary alpha index 0 for
    // pixel 0 and 3 (=weight 64 -> endpoint 1) for pixel 1.
    {
        Bc7Writer w;
        w.Write(0, 5);
        w.Write(1, 1);  // mode 5, bit 5
        w.Write(0, 2);  // rotation = 0
        const uint8_t rgb0[3] = {127, 0, 0};
        const uint8_t rgb1[3] = {0, 127, 0};
        for (int c = 0; c < 3; ++c) {
            w.Write(rgb0[c], 7);
            w.Write(rgb1[c], 7);
        }
        w.Write(255, 8);
        w.Write(0, 8);
        CHECK(w.bitPos == 66);
        w.Write(0, 1); // pixel 0 primary anchor index
        for (int i = 1; i < 16; ++i)
            w.Write(0, 2);
        w.Write(0, 1); // pixel 0 secondary anchor index
        w.Write(3, 2); // pixel 1 secondary index -> alpha endpoint 1 (0)
        for (int i = 2; i < 16; ++i)
            w.Write(0, 2);
        CHECK(w.bitPos == 128);
        const Bytes block = BlockBytes(w.block);
        const Bytes dds = BuildDx10Dds(98u, block);
        error.clear();
        CHECK(DecodeDds(dds.b.data(), dds.b.size(), image, error));
        CheckPixel(image, 0, 0, 255, 0, 0, 255, __LINE__);
        CheckPixel(image, 1, 0, 255, 0, 0, 0, __LINE__);
        for (uint32_t x = 2; x < 4; ++x)
            CheckPixel(image, x, 0, 255, 0, 0, 255, __LINE__);
        CheckPixel(image, 0, 1, 255, 0, 0, 255, __LINE__);
    }

    // Mode 6: 1 subset, endpoint0 RGB=(255,129,65), A=255; endpoint1 RGB=(0,254,0),
    // A=0 (via 7-bit endpoints + p-bit). Pixel 0 index 0, pixel 1 index 8 (weight 34).
    {
        Bc7Writer w;
        w.Write(0, 6);
        w.Write(1, 1); // mode 6, bit 6 = 0x40
        const uint8_t rgb0[3] = {127, 64, 32};
        const uint8_t rgb1[3] = {0, 127, 0};
        for (int c = 0; c < 3; ++c) {
            w.Write(rgb0[c], 7);
            w.Write(rgb1[c], 7);
        }
        w.Write(127, 7);
        w.Write(0, 7);
        w.Write(1, 1); // p-bit endpoint 0
        w.Write(0, 1); // p-bit endpoint 1
        CHECK(w.bitPos == 65);
        w.Write(0, 3); // pixel 0 anchor index (3 bits)
        w.Write(8, 4); // pixel 1 index -> 34/64 blend
        for (int i = 2; i < 16; ++i)
            w.Write(0, 4);
        CHECK(w.bitPos == 128);
        const Bytes block = BlockBytes(w.block);
        const Bytes dds98 = BuildDx10Dds(98u, block);
        error.clear();
        CHECK(DecodeDds(dds98.b.data(), dds98.b.size(), image, error));
        CheckPixel(image, 0, 0, 255, 129, 65, 255, __LINE__);
        CheckPixel(image, 1, 0, 120, 195, 30, 120, __LINE__);
        CheckPixel(image, 3, 3, 255, 129, 65, 255, __LINE__);
        RgbaImage srgbImage;
        const Bytes dds99 = BuildDx10Dds(99u, block);
        CHECK(DecodeDds(dds99.b.data(), dds99.b.size(), srgbImage, error));
        CHECK(srgbImage.pixels == image.pixels);
    }

    // Malformed: all-zero mode bits (first byte == 0) must be rejected.
    {
        Bytes zeroBlock;
        zeroBlock.Zeros(16);
        const Bytes dds = BuildDx10Dds(98u, zeroBlock);
        error.clear();
        CHECK(!DecodeDds(dds.b.data(), dds.b.size(), image, error));
        CHECK(error.find("BC7") != std::string::npos);
    }

    // Truncated payload: valid mode 6 DDS missing its final byte must fail.
    {
        Bc7Writer w;
        w.Write(0, 6);
        w.Write(1, 1);
        Bytes block = BlockBytes(w.block);
        Bytes valid = BuildDx10Dds(98u, block);
        valid.b.pop_back();
        error.clear();
        CHECK(!DecodeDds(valid.b.data(), valid.b.size(), image, error));
        CHECK(error.find("truncated") != std::string::npos);

        // Truncated DX10 extension header.
        Bytes shortHeader;
        shortHeader.Zeros(147);
        std::memcpy(shortHeader.b.data(), "DDS ", 4);
        error.clear();
        CHECK(!DecodeDds(shortHeader.b.data(), shortHeader.b.size(), image, error));
    }

    // Multi-block 8x4 BC7 image: two mode-6 blocks, second malformed.
    {
        Bc7Writer w;
        w.Write(0, 6);
        w.Write(1, 1);
        Bytes payload = BlockBytes(w.block);
        payload.Zeros(16); // malformed second block
        const Bytes dds = BuildDx10Dds(98u, payload, 8, 4);
        error.clear();
        CHECK(!DecodeDds(dds.b.data(), dds.b.size(), image, error));
        CHECK(error.find("BC7") != std::string::npos);
    }

    std::printf("M29 BC7: modes0-7 decoded, mode0=247 gray, mode5 alpha-index, mode6 blend=(120,195,30,120), "
                "malformed/truncated rejected\n");
}

void TestTextureCacheBudgetParsing()
{
    const uint64_t def = kDefaultTextureCacheBudgetBytes;
    const bool defaultBudget512 = def == 512ull * 1024ull * 1024ull;
    CHECK(defaultBudget512);
    CHECK(ParseTextureCacheBudgetBytes(nullptr) == def);
    CHECK(ParseTextureCacheBudgetBytes("") == def);
    CHECK(ParseTextureCacheBudgetBytes("   ") == def);
    CHECK(ParseTextureCacheBudgetBytes("64") == 64ull * 1024ull * 1024ull);
    CHECK(ParseTextureCacheBudgetBytes(" 128 ") == 128ull * 1024ull * 1024ull);
    CHECK(ParseTextureCacheBudgetBytes("65536") == 65536ull * 1024ull * 1024ull);
    CHECK(ParseTextureCacheBudgetBytes("0") == def);
    CHECK(ParseTextureCacheBudgetBytes("-5") == def);
    CHECK(ParseTextureCacheBudgetBytes("64MB") == def);
    CHECK(ParseTextureCacheBudgetBytes("abc") == def);
    CHECK(ParseTextureCacheBudgetBytes("65537") == def);

    // Budget plan keeps referenced textures and evicts LRU unreferenced ones.
    std::vector<TextureCacheCandidate> candidates = {{"live", 500, 1}, {"old", 200, 0}, {"new", 100, 0}};
    uint64_t remaining = 0;
    const std::vector<std::string> evicted = PlanTextureBudgetEviction(candidates, 700, &remaining);
    CHECK(evicted.size() == 1u && evicted[0] == "old");
    CHECK(remaining == 600u);
    std::printf("M29 texture cache: OPENCK_TEXTURE_CACHE_MB parse ok, default=512MB, LRU budget plan ok\n");
}

anim::Skeleton MakeSse99BoneSkeleton()
{
    anim::Skeleton s;
    auto add = [&](const char *name, int32_t parent, Vec3 localTranslation) {
        anim::Bone b;
        b.name = name;
        b.parentIndex = parent;
        b.localBindPose.translation = localTranslation;
        b.localBindPose.rotation = Quat{};
        b.localBindPose.scale = {1.0f, 1.0f, 1.0f};
        s.bones.push_back(std::move(b));
        return static_cast<int32_t>(s.bones.size() - 1);
    };
    const int32_t root = add("NPC Root [Root]", -1, {0.0f, 0.0f, 0.0f});
    const int32_t com = add("NPC COM [COM ]", root, {0.0f, 0.95f, 0.0f});
    add("NPC Pelvis [Pelv]", com, {0.0f, 0.0f, 0.0f});
    const int32_t spine = add("NPC Spine [Spn0]", 2, {0.0f, 0.15f, 0.0f});
    const int32_t spine1 = add("NPC Spine1 [Spn1]", spine, {0.0f, 0.15f, 0.0f});
    const int32_t spine2 = add("NPC Spine2 [Spn2]", spine1, {0.0f, 0.15f, 0.0f});
    const int32_t neck = add("NPC Neck [Neck]", spine2, {0.0f, 0.18f, 0.0f});
    const int32_t head = add("NPC Head [Head]", neck, {0.0f, 0.12f, 0.0f});
    const int32_t lClav = add("NPC L Clavicle [LCla]", spine2, {-0.08f, 0.05f, 0.0f});
    const int32_t lUpperArm = add("NPC L UpperArm [LUar]", lClav, {-0.12f, 0.0f, 0.0f});
    const int32_t lForearm = add("NPC L Forearm [LLar]", lUpperArm, {0.0f, -0.26f, 0.0f});
    add("NPC L Hand [LHnd]", lForearm, {0.0f, -0.25f, 0.0f});
    const int32_t rClav = add("NPC R Clavicle [RCla]", spine2, {0.08f, 0.05f, 0.0f});
    const int32_t rUpperArm = add("NPC R UpperArm [RUar]", rClav, {0.12f, 0.0f, 0.0f});
    const int32_t rForearm = add("NPC R Forearm [RLar]", rUpperArm, {0.0f, -0.26f, 0.0f});
    add("NPC R Hand [RHnd]", rForearm, {0.0f, -0.25f, 0.0f});
    const int32_t lThigh = add("NPC L Thigh [LThg]", 2, {-0.10f, -0.08f, 0.0f});
    const int32_t lCalf = add("NPC L Calf [LClf]", lThigh, {0.0f, -0.40f, 0.0f});
    const int32_t lFoot = add("NPC L Foot [Lft ]", lCalf, {0.0f, -0.42f, 0.0f});
    add("NPC L Toe0 [LToe]", lFoot, {0.0f, -0.08f, 0.12f});
    const int32_t rThigh = add("NPC R Thigh [RThg]", 2, {0.10f, -0.08f, 0.0f});
    const int32_t rCalf = add("NPC R Calf [RClf]", rThigh, {0.0f, -0.40f, 0.0f});
    const int32_t rFoot = add("NPC R Foot [Rft ]", rCalf, {0.0f, -0.42f, 0.0f});
    add("NPC R Toe0 [RToe]", rFoot, {0.0f, -0.08f, 0.12f});

    CHECK(s.bones.size() == 24);
    CHECK(s.bones[static_cast<size_t>(lUpperArm)].name == "NPC L UpperArm [LUar]");
    CHECK(s.bones[static_cast<size_t>(rCalf)].name == "NPC R Calf [RClf]");
    CHECK(s.bones[static_cast<size_t>(head)].name == "NPC Head [Head]");

    // Fill to the retail Skyrim SE 99-bone count with finger/face/twist/weapon
    // entries so mapping must skip unrelated bones without ambiguous matches.
    const char *extras[] = {
        "NPC Jaw [Jaw ]", "NPC L Eye [LEye]", "NPC R Eye [REye]",
        "NPC L ForearmTwist [LLaT]", "NPC L UpperArmTwist [LUaT]",
        "NPC R ForearmTwist [RLaT]", "NPC R UpperArmTwist [RUaT]",
        "WeaponSword [WpnS]", "WeaponAxe [WpnA]", "WeaponBow [WpnB]",
        "WeaponQuiver [WpnQ]", "Shield [Shld ]", "NPC Tailbone [Tail]",
    };
    for (const char *name : extras)
        add(name, root, {0.0f, 0.0f, 0.0f});
    for (int side = 0; side < 2; ++side) {
        const char *sideName = side == 0 ? "L" : "R";
        char name[64];
        for (int finger = 0; finger < 5; ++finger) {
            for (int segment = 0; segment < 3; ++segment) {
                std::snprintf(name, sizeof(name), "NPC %s Finger%d%s [%sF%d%d]", sideName, finger,
                              segment == 0 ? "" : (segment == 1 ? "1" : "2"), sideName, finger, segment);
                add(name, root, {0.0f, 0.0f, 0.0f});
            }
        }
    }
    int aux = 0;
    while (s.bones.size() < 99) {
        char name[64];
        std::snprintf(name, sizeof(name), "NPC SSE Aux%02d [Aux%02d]", aux, aux);
        add(name, root, {0.0f, 0.0f, 0.0f});
        ++aux;
    }
    CHECK(s.bones.size() == 99);
    std::string error;
    CHECK(s.ComputeBindPose(&error));
    if (!error.empty())
        std::fprintf(stderr, "M29 synthetic SSE bind pose error: %s\n", error.c_str());
    return s;
}

bool VerifySseRagdoll(const anim::Skeleton &skeleton, const char *label, float maxJointDistance)
{
    std::vector<anim::Transform> localPose;
    localPose.reserve(skeleton.bones.size());
    for (const anim::Bone &bone : skeleton.bones)
        localPose.push_back(bone.localBindPose);
    std::vector<anim::Mat4> worlds;
    std::string error;
    const bool evaluated = skeleton.EvaluateWorld(localPose, worlds, &error);
    CHECK(evaluated);
    if (!evaluated) {
        std::fprintf(stderr, "M29 %s EvaluateWorld error: %s\n", label, error.c_str());
        return false;
    }
    CHECK(worlds.size() == skeleton.bones.size());
    if (worlds.size() != skeleton.bones.size())
        return false;

    PhysicsWorld world;
    bool ok = true;
    {
        BodySettings floorSettings;
        floorSettings.position = {0.0f, -0.5f, 0.0f};
        const BodyId floor = world.AddBox({10.0f, 0.5f, 10.0f}, floorSettings);
        CHECK(floor.IsValid());
        const size_t baselineBodies = world.LiveBodyCount();
        CHECK(baselineBodies == 1u);
        {
            Ragdoll ragdoll;
            error.clear();
            const bool created = ragdoll.Create(world, skeleton, worlds, error);
            CHECK(created);
            if (!created) {
                std::fprintf(stderr, "M29 %s ragdoll create error: %s\n", label, error.c_str());
                ok = false;
            } else {
                CHECK(ragdoll.IsValid());
                CHECK(ragdoll.Parts().size() == 11u);
                CHECK(ragdoll.JointCount() == 10u);
                CHECK(world.LiveBodyCount() == baselineBodies + 11u);

                // Mapped bone names must carry the expected SSE skeleton markers.
                auto partBoneName = [&](const char *part) -> std::string {
                    const RagdollPart *p = ragdoll.FindPart(part);
                    if (p == nullptr || p->boneIndex < 0 ||
                        static_cast<size_t>(p->boneIndex) >= skeleton.bones.size())
                        return {};
                    return skeleton.bones[static_cast<size_t>(p->boneIndex)].name;
                };
                auto lower = [](std::string s) {
                    for (char &ch : s)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    return s;
                };
                const std::string pelvisName = lower(partBoneName("pelvis"));
                const std::string spineName = lower(partBoneName("spine"));
                const std::string headName = lower(partBoneName("head"));
                const std::string upperArmL = lower(partBoneName("upper_arm_l"));
                const std::string lowerArmL = lower(partBoneName("lower_arm_l"));
                const std::string upperLegR = lower(partBoneName("upper_leg_r"));
                const std::string lowerLegR = lower(partBoneName("lower_leg_r"));
                CHECK(pelvisName.find("pelvis") != std::string::npos);
                CHECK(spineName.find("spine") != std::string::npos);
                CHECK(headName.find("head") != std::string::npos);
                CHECK(upperArmL.find("upperarm") != std::string::npos && upperArmL.find(" l ") != std::string::npos);
                CHECK(lowerArmL.find("forearm") != std::string::npos && lowerArmL.find(" l ") != std::string::npos);
                CHECK(upperLegR.find("thigh") != std::string::npos && upperLegR.find(" r ") != std::string::npos);
                CHECK(lowerLegR.find("calf") != std::string::npos && lowerLegR.find(" r ") != std::string::npos);

                const RagdollPart *headPart = ragdoll.FindPart("head");
                const float headY0 = headPart != nullptr ? world.GetPosition(headPart->body).y : 0.0f;
                for (int i = 0; i < 180; ++i)
                    world.StepFixed();
                bool finite = true, aboveFloor = true, connected = true;
                float maxJoint = 0.0f;
                for (const RagdollPart &part : ragdoll.Parts()) {
                    const Vec3 p = world.GetPosition(part.body);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                        finite = false;
                    if (p.y < -0.05f)
                        aboveFloor = false;
                    if (part.parentPart >= 0) {
                        const Vec3 pp = world.GetPosition(ragdoll.Parts()[static_cast<size_t>(part.parentPart)].body);
                        const float dx = p.x - pp.x, dy = p.y - pp.y, dz = p.z - pp.z;
                        maxJoint = std::max(maxJoint, std::sqrt(dx * dx + dy * dy + dz * dz));
                    }
                }
                if (maxJoint > maxJointDistance)
                    connected = false;
                CHECK(finite);
                CHECK(aboveFloor);
                CHECK(connected);
                const float headY = headPart != nullptr ? world.GetPosition(headPart->body).y : 0.0f;
                CHECK(headY < headY0 - 0.30f);
                std::printf("M29 %s ragdoll: bones=%zu parts=%zu joints=%zu pelvis='%s' spine='%s' head='%s' "
                            "upperarm_l='%s' forearm_l='%s' thigh_r='%s' calf_r='%s' headY %.3f->%.3f "
                            "maxJoint=%.3f\n",
                            label, skeleton.bones.size(), ragdoll.Parts().size(), ragdoll.JointCount(),
                            pelvisName.c_str(), spineName.c_str(), headName.c_str(), upperArmL.c_str(),
                            lowerArmL.c_str(), upperLegR.c_str(), lowerLegR.c_str(), headY0, headY, maxJoint);
            }
        }
        CHECK(world.LiveBodyCount() == baselineBodies);
        world.RemoveBody(floor);
        CHECK(world.LiveBodyCount() == 0);
        if (!ok)
            return false;
    }
    return ok;
}

void BuildSkeletonFromNifBones(const std::vector<NifBone> &nifBones, anim::Skeleton &out, std::string &error)
{
    out = anim::Skeleton{};
    out.bones.reserve(nifBones.size());
    for (const NifBone &nb : nifBones) {
        anim::Bone b;
        b.name = nb.name;
        b.parentIndex = nb.parentIndex;
        b.localBindPose.translation = nb.translation;
        b.localBindPose.rotation = nb.rotation;
        b.localBindPose.scale = {nb.scale, nb.scale, nb.scale};
        out.bones.push_back(std::move(b));
    }
    out.ComputeBindPose(&error);
}

void TestSseRagdollMapping()
{
    PhysicsWorld::InitializeJolt();
    const anim::Skeleton synthetic = MakeSse99BoneSkeleton();
    const bool syntheticOk = VerifySseRagdoll(synthetic, "synthetic-99", 1.2f);
    CHECK(syntheticOk);
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);

    // Optional: read the real SSE skeleton.nif straight out of the licensed
    // Skyrim - Meshes0.bsa (never copied into the repo) and map its 99 bones.
    std::string envBsa;
#ifdef _WIN32
    char *bsaValue = nullptr;
    size_t bsaLength = 0;
    if (_dupenv_s(&bsaValue, &bsaLength, "OPENCK_TEST_SKYRIM_MESHES_BSA") == 0 && bsaValue != nullptr) {
        envBsa = bsaValue;
        std::free(bsaValue);
    }
#else
    const char *bsaValue = std::getenv("OPENCK_TEST_SKYRIM_MESHES_BSA");
    if (bsaValue != nullptr)
        envBsa = bsaValue;
#endif
    std::filesystem::path bsaPath;
    std::error_code ec;
    if (!envBsa.empty())
        bsaPath = std::filesystem::u8path(envBsa);
    if (bsaPath.empty())
        bsaPath = std::filesystem::u8path(
            "C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim - Meshes0.bsa");
    if (!std::filesystem::is_regular_file(bsaPath, ec)) {
        std::printf("M29 live Skyrim skeleton: skipped (Skyrim - Meshes0.bsa not found)\n");
    } else {
        BsaReader archive;
        std::string error;
        if (!archive.LoadFile(bsaPath.u8string(), &error)) {
            std::printf("M29 live Skyrim skeleton: skipped (BSA load failed: %s)\n", error.c_str());
        } else {
            std::vector<uint8_t> bytes;
            const char *skeletonPath = "meshes/actors/character/character assets/skeleton.nif";
            if (!archive.Extract(skeletonPath, bytes, &error)) {
                std::printf("M29 live Skyrim skeleton: skipped (skeleton.nif extract failed: %s)\n", error.c_str());
            } else {
                std::vector<NifBone> nifBones;
                error.clear();
                const bool parsed = NifReader::ParseSseSkeleton(bytes.data(), bytes.size(), nifBones, error);
                CHECK(parsed);
                if (!parsed) {
                    std::fprintf(stderr, "M29 live Skyrim skeleton parse error: %s\n", error.c_str());
                } else {
                    std::printf("M29 live Skyrim skeleton: extracted bones=%zu bytes=%zu\n", nifBones.size(),
                                bytes.size());
                    CHECK(nifBones.size() == 99u);
                    anim::Skeleton live;
                    error.clear();
                    BuildSkeletonFromNifBones(nifBones, live, error);
                    CHECK(error.empty());
                    CHECK(live.bones.size() == nifBones.size());
                    const bool liveOk = VerifySseRagdoll(live, "live-skyrim", 1.5f);
                    CHECK(liveOk);
                }
            }
        }
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);
    PhysicsWorld::ShutdownJolt();
}

} // namespace

int main()
{
    TestBc7();
    TestTextureCacheBudgetParsing();
    TestSseRagdollMapping();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
