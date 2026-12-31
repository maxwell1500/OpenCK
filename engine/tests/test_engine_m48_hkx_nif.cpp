// Standalone M48 test (zero Qt):
// - Havok container format detection (hk_2010 packfile vs TAG0 tagfile vs garbage)
// - Havok TAG0 tagfile chunk framing, SDKV/TYPE/TPTR/TSTR/TNAM/FSTR/TBDY/DATA/INDX/ITEM/PTCH
// - TAG0 skeleton (hkaSkeleton) & animation clip (hkaSplineCompressedAnimation) extraction
// - TAG0 truncated/malformed chunk rejection
// - Fallout 4 (bsVersion 130) BSTriShape + BSSkin::Instance + BSSkin::BoneData parsing
// - Oblivion (20.0.0.5, bsVersion 11) expanded sequential walker:
//   NiLODNode, NiBillboardNode, NiStencilProperty, NiSpecularProperty,
//   NiMaterialProperty, NiVertexColorProperty, NiTexturingProperty, bhkCollisionObject
#include "anim/AnimStateMachine.hpp"
#include "io/BsaReader.hpp"
#include "io/HkxReader.hpp"
#include "io/NifReader.hpp"
#include "io/StarfieldAnimReader.hpp"
#include "physics/BhkToJolt.hpp"
#include "render/ParticleRuntime.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace openck;

namespace {

Quat MulQuatTest(const Quat &a, const Quat &b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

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
        if (!(std::fabs(a_ - e_) <= double(tol))) {                                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

struct Bytes {
    std::vector<uint8_t> b;

    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
    }
    void BeU32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
        b.push_back(static_cast<uint8_t>(v & 0xffu));
    }
    void U64(uint64_t v)
    {
        U32(static_cast<uint32_t>(v & 0xffffffffu));
        U32(static_cast<uint32_t>(v >> 32));
    }
    void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Str(const std::string &s)
    {
        b.insert(b.end(), s.begin(), s.end());
    }
    void ZStr(const std::string &s)
    {
        Str(s);
        U8(0);
    }
    void Append(const Bytes &other)
    {
        b.insert(b.end(), other.b.begin(), other.b.end());
    }
    void Zeros(size_t n)
    {
        b.insert(b.end(), n, 0u);
    }
};

Bytes MakeTagChunk(const char fourcc[4], const Bytes &payload, uint8_t flags = 0x40u)
{
    Bytes out;
    const uint32_t total = static_cast<uint32_t>(8u + payload.b.size());
    out.BeU32((static_cast<uint32_t>(flags) << 24) | (total & 0x00FFFFFFu));
    out.Str(std::string(fourcc, 4));
    out.Append(payload);
    return out;
}

bool HasSection(const HkxTagfileInfo &info, const char *fourcc)
{
    for (const HkxTagSection &s : info.sections) {
        if (s.fourcc == fourcc)
            return true;
    }
    return false;
}

void AppendTagItem(Bytes &items, uint32_t typeAndFlags, uint32_t dataOffset, uint32_t count)
{
    items.U32(typeAndFlags);
    items.U32(dataOffset);
    items.U32(count);
}

Bytes BuildTagTypeChunk(const std::vector<std::string> &typeNames, const std::vector<std::string> &fieldNames)
{
    Bytes tptr;
    tptr.Zeros(8);

    Bytes tstr;
    for (const std::string &n : typeNames)
        tstr.ZStr(n);

    Bytes tnam;
    tnam.U8(static_cast<uint8_t>(typeNames.size() + 1u)); // slot 0 is null
    for (size_t i = 0; i < typeNames.size(); ++i) {
        tnam.U8(static_cast<uint8_t>(i)); // nameIndex
        tnam.U8(0u);                      // 0 template args
    }

    Bytes fstr;
    for (const std::string &f : fieldNames)
        fstr.ZStr(f);

    Bytes tbdy;
    tbdy.Zeros(4);

    Bytes payload;
    payload.Append(MakeTagChunk("TPTR", tptr, 0x40u));
    payload.Append(MakeTagChunk("TSTR", tstr, 0x40u));
    payload.Append(MakeTagChunk("TNAM", tnam, 0x40u));
    payload.Append(MakeTagChunk("FSTR", fstr, 0x40u));
    payload.Append(MakeTagChunk("TBDY", tbdy, 0x40u));
    return MakeTagChunk("TYPE", payload, 0x00u);
}

Bytes BuildSyntheticTagSkeleton()
{
    // 1-based type indices matching typeNames order:
    // 1=hkaSkeleton, 2=hkaBone, 3=hkInt16, 4=hkQsTransform, 5=char
    const std::vector<std::string> typeNames = {"hkaSkeleton", "hkaBone", "hkInt16", "hkQsTransform", "char"};
    const std::vector<std::string> fieldNames = {"name", "parentIndices", "bones", "referencePose"};

    Bytes data;
    // Offset 0: hkaSkeleton header stub (64 bytes)
    const uint32_t skelOff = 0u;
    data.Zeros(64);
    // Strings
    const uint32_t skelNameOff = static_cast<uint32_t>(data.b.size());
    data.ZStr("M48Skel");
    const uint32_t skelNameLen = static_cast<uint32_t>(data.b.size()) - skelNameOff;
    const uint32_t bone0Off = static_cast<uint32_t>(data.b.size());
    data.ZStr("Pelvis");
    const uint32_t bone0Len = static_cast<uint32_t>(data.b.size()) - bone0Off;
    const uint32_t bone1Off = static_cast<uint32_t>(data.b.size());
    data.ZStr("Spine");
    const uint32_t bone1Len = static_cast<uint32_t>(data.b.size()) - bone1Off;
    while (data.b.size() % 4u != 0u)
        data.U8(0);
    // hkaBone stubs (2 * 16 bytes)
    const uint32_t bonesOff = static_cast<uint32_t>(data.b.size());
    data.Zeros(32);
    // parentIndices (2 * int16)
    const uint32_t parentsOff = static_cast<uint32_t>(data.b.size());
    data.I16(-1);
    data.I16(0);
    while (data.b.size() % 16u != 0u)
        data.U8(0);
    // referencePose (2 * 48 bytes hkQsTransform)
    const uint32_t poseOff = static_cast<uint32_t>(data.b.size());
    // Pose 0
    data.F32(1.0f); data.F32(2.0f); data.F32(3.0f); data.F32(0.0f);
    data.F32(0.0f); data.F32(0.0f); data.F32(0.0f); data.F32(1.0f);
    data.F32(1.0f); data.F32(1.0f); data.F32(1.0f); data.F32(0.0f);
    // Pose 1
    data.F32(0.0f); data.F32(0.0f); data.F32(42.5f); data.F32(0.0f);
    data.F32(0.0f); data.F32(0.0f); data.F32(0.70710678f); data.F32(0.70710678f);
    data.F32(1.0f); data.F32(1.5f); data.F32(2.0f); data.F32(0.0f);

    Bytes items;
    AppendTagItem(items, 0x10000001u, skelOff, 1u);
    AppendTagItem(items, 0x20000005u, skelNameOff, skelNameLen);
    AppendTagItem(items, 0x20000005u, bone0Off, bone0Len);
    AppendTagItem(items, 0x20000005u, bone1Off, bone1Len);
    AppendTagItem(items, 0x20000002u, bonesOff, 2u);
    AppendTagItem(items, 0x20000003u, parentsOff, 2u);
    AppendTagItem(items, 0x20000004u, poseOff, 2u);

    Bytes ptch;
    ptch.U32(0x20000002u);
    ptch.U32(1u);
    ptch.U32(32u);

    Bytes indxPayload;
    indxPayload.Append(MakeTagChunk("ITEM", items, 0x40u));
    indxPayload.Append(MakeTagChunk("PTCH", ptch, 0x40u));

    Bytes sdkv;
    sdkv.Str("20190200");

    Bytes rootPayload;
    rootPayload.Append(MakeTagChunk("SDKV", sdkv, 0x40u));
    rootPayload.Append(MakeTagChunk("DATA", data, 0x40u));
    rootPayload.Append(BuildTagTypeChunk(typeNames, fieldNames));
    rootPayload.Append(MakeTagChunk("INDX", indxPayload, 0x00u));
    return MakeTagChunk("TAG0", rootPayload, 0x00u);
}

Bytes BuildSyntheticTagAnimation()
{
    // 1=hkaSplineCompressedAnimation, 2=hkaAnimationBinding, 3=hkInt16
    const std::vector<std::string> typeNames = {"hkaSplineCompressedAnimation", "hkaAnimationBinding", "hkInt16"};
    const std::vector<std::string> fieldNames = {"duration", "numFrames", "trackToBoneIndices"};

    Bytes data;
    // hkaSplineCompressedAnimation header (96 bytes)
    const uint32_t animOff = 0u;
    data.Zeros(16);        // hkReferencedObject (0..15)
    data.I32(3);           // type = HK_SPLINE_COMPRESSED_ANIMATION (16)
    data.F32(1.5f);        // duration (20)
    data.I32(2);           // numTracks (24)
    data.I32(0);           // numFloatTracks (28)
    data.U64(0);           // extractedMotion ptr (32)
    data.U64(0); data.U32(0); data.U32(0); // annotationTracks hkArray (40..55)
    data.I32(30);          // numFrames (56)
    data.I32(1);           // numBlocks (60)
    data.I32(256);         // maxFramesPerBlock (64)
    data.I32(8);           // maskAndQuantizationSize (68)
    data.F32(1.5f);        // blockDuration (72)
    data.F32(1.0f / 1.5f); // blockInverseDuration (76)
    data.F32(0.05f);       // frameDuration (80)
    data.Zeros(12);        // pad to 96

    // hkaAnimationBinding stub (64 bytes)
    const uint32_t bindOff = static_cast<uint32_t>(data.b.size());
    data.Zeros(56);
    data.I32(1); // blendHint (offset 56)
    data.Zeros(4);

    // trackToBoneIndices (2 * int16)
    const uint32_t ttbOff = static_cast<uint32_t>(data.b.size());
    data.I16(0);
    data.I16(1);

    Bytes items;
    AppendTagItem(items, 0x10000001u, animOff, 1u);
    AppendTagItem(items, 0x10000002u, bindOff, 1u);
    AppendTagItem(items, 0x20000003u, ttbOff, 2u);

    Bytes indxPayload;
    indxPayload.Append(MakeTagChunk("ITEM", items, 0x40u));

    Bytes sdkv;
    sdkv.Str("20190200");

    Bytes rootPayload;
    rootPayload.Append(MakeTagChunk("SDKV", sdkv, 0x40u));
    rootPayload.Append(MakeTagChunk("DATA", data, 0x40u));
    rootPayload.Append(BuildTagTypeChunk(typeNames, fieldNames));
    rootPayload.Append(MakeTagChunk("INDX", indxPayload, 0x00u));
    return MakeTagChunk("TAG0", rootPayload, 0x00u);
}

void TestHkxDetectFormat()
{
    Bytes packfile;
    packfile.U32(0x57E0E057u);
    packfile.U32(0x10C0C010u);
    packfile.Zeros(56);
    CHECK(HkxReader::DetectFormat(packfile.b.data(), packfile.b.size()) == HkxContainerFormat::Packfile2010);

    const Bytes tag = BuildSyntheticTagSkeleton();
    CHECK(HkxReader::DetectFormat(tag.b.data(), tag.b.size()) == HkxContainerFormat::Tagfile2014Plus);

    const uint8_t garbage[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04};
    CHECK(HkxReader::DetectFormat(garbage, sizeof(garbage)) == HkxContainerFormat::Unknown);
    CHECK(HkxReader::DetectFormat(nullptr, 0) == HkxContainerFormat::Unknown);
    CHECK(HkxReader::DetectFormat(garbage, 4) == HkxContainerFormat::Unknown);
    std::printf("M48 HkxReader::DetectFormat: packfile + TAG0 + garbage/null=ok\n");
}

void TestHkxTag0ParsingAndErrors()
{
    const Bytes skelTag = BuildSyntheticTagSkeleton();
    HkxTagfileInfo info;
    std::string error;
    CHECK(HkxReader::ParseTagfileInfo(skelTag.b.data(), skelTag.b.size(), info, &error));
    CHECK(error.empty());
    CHECK(info.sdkVersion == "20190200");
    CHECK(info.hasData && info.hasType && info.hasIndex);
    CHECK(HasSection(info, "TAG0"));
    CHECK(HasSection(info, "SDKV"));
    CHECK(HasSection(info, "DATA"));
    CHECK(HasSection(info, "TYPE"));
    CHECK(HasSection(info, "TPTR"));
    CHECK(HasSection(info, "TSTR"));
    CHECK(HasSection(info, "TNAM"));
    CHECK(HasSection(info, "FSTR"));
    CHECK(HasSection(info, "TBDY"));
    CHECK(HasSection(info, "INDX"));
    CHECK(HasSection(info, "ITEM"));
    CHECK(HasSection(info, "PTCH"));
    CHECK(info.typeNames.size() == 5u);
    CHECK(info.fieldNames.size() == 4u);
    CHECK(info.items.size() == 7u);

    HkxSkeleton skel;
    error.clear();
    CHECK(HkxReader::ParseSkeleton(skelTag.b.data(), skelTag.b.size(), skel, &error));
    CHECK(error.empty());
    CHECK(skel.sdkVersion == "20190200");
    CHECK(skel.name == "M48Skel");
    CHECK(skel.bones.size() == 2u);
    if (skel.bones.size() == 2u) {
        CHECK(skel.bones[0] == "Pelvis");
        CHECK(skel.bones[1] == "Spine");
    }
    CHECK(skel.parents.size() == 2u);
    if (skel.parents.size() == 2u) {
        CHECK(skel.parents[0] == -1);
        CHECK(skel.parents[1] == 0);
    }
    CHECK(skel.referencePose.size() == 2u);
    if (skel.referencePose.size() == 2u) {
        CHECK_NEAR(skel.referencePose[0].translation.x, 1.0, 1e-4);
        CHECK_NEAR(skel.referencePose[0].translation.y, 2.0, 1e-4);
        CHECK_NEAR(skel.referencePose[0].translation.z, 3.0, 1e-4);
        CHECK_NEAR(skel.referencePose[0].rotation.w, 1.0, 1e-4);
        CHECK_NEAR(skel.referencePose[1].translation.z, 42.5, 1e-4);
        CHECK_NEAR(skel.referencePose[1].rotation.z, 0.70710678, 1e-4);
        CHECK_NEAR(skel.referencePose[1].scale.y, 1.5, 1e-4);
        CHECK_NEAR(skel.referencePose[1].scale.z, 2.0, 1e-4);
    }

    const Bytes animTag = BuildSyntheticTagAnimation();
    HkxAnimation anim;
    error.clear();
    CHECK(HkxReader::ParseAnimation(animTag.b.data(), animTag.b.size(), anim, &error));
    CHECK(error.empty());
    CHECK(anim.sdkVersion == "20190200");
    CHECK_NEAR(anim.duration, 1.5, 1e-4);
    CHECK(anim.numTracks == 2);
    CHECK(anim.numFrames == 30);
    CHECK(anim.numBlocks == 1);
    CHECK(anim.maxFramesPerBlock == 256);
    CHECK_NEAR(anim.blockDuration, 1.5, 1e-4);
    CHECK_NEAR(anim.frameDuration, 0.05, 1e-4);
    CHECK(anim.blendHint == 1);
    CHECK(anim.trackToBone.size() == 2u);
    if (anim.trackToBone.size() == 2u) {
        CHECK(anim.trackToBone[0] == 0);
        CHECK(anim.trackToBone[1] == 1);
    }

    // Wrong object kind requested
    HkxSkeleton wrongSkel;
    error.clear();
    CHECK(!HkxReader::ParseSkeleton(animTag.b.data(), animTag.b.size(), wrongSkel, &error));
    CHECK(!error.empty());

    HkxAnimation wrongAnim;
    error.clear();
    CHECK(!HkxReader::ParseAnimation(skelTag.b.data(), skelTag.b.size(), wrongAnim, &error));
    CHECK(!error.empty());

    // Truncated root chunk
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(skelTag.b.data(), skelTag.b.size() - 4u, info, &error));
    CHECK(!error.empty());

    // Root chunk smaller than 8 bytes
    Bytes tinyRoot;
    tinyRoot.BeU32(0x00000004u);
    tinyRoot.Str("TAG0");
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(tinyRoot.b.data(), tinyRoot.b.size(), info, &error));
    CHECK(!error.empty());

    // Corrupt child chunk length overflowing TAG0
    Bytes badChildPayload;
    badChildPayload.BeU32(0x400000FFu); // claims 255 bytes
    badChildPayload.Str("SDKV");
    badChildPayload.Str("20190200");
    Bytes badChild = MakeTagChunk("TAG0", badChildPayload, 0x00u);
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(badChild.b.data(), badChild.b.size(), info, &error));
    CHECK(!error.empty());

    // ITEM payload not multiple of 12 bytes
    Bytes badItemPayload;
    badItemPayload.Zeros(13);
    Bytes badIndx = MakeTagChunk("INDX", MakeTagChunk("ITEM", badItemPayload, 0x40u), 0x00u);
    Bytes badItemTag = MakeTagChunk("TAG0", badIndx, 0x00u);
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(badItemTag.b.data(), badItemTag.b.size(), info, &error));
    CHECK(!error.empty());

    // Truncated PTCH offset table
    Bytes badPtchPayload;
    badPtchPayload.U32(0x20000001u);
    badPtchPayload.U32(10u); // claims 40 bytes of offsets, none present
    Bytes badPtchTag = MakeTagChunk("TAG0", MakeTagChunk("INDX", MakeTagChunk("PTCH", badPtchPayload, 0x40u), 0x00u), 0x00u);
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(badPtchTag.b.data(), badPtchTag.b.size(), info, &error));
    CHECK(!error.empty());

    // Truncated TNAM varint
    Bytes badTnamPayload;
    badTnamPayload.U8(3u); // claims 2 entries, none present
    Bytes badTnamTag = MakeTagChunk("TAG0", MakeTagChunk("TYPE", MakeTagChunk("TNAM", badTnamPayload, 0x40u), 0x00u), 0x00u);
    error.clear();
    CHECK(!HkxReader::ParseTagfileInfo(badTnamTag.b.data(), badTnamTag.b.size(), info, &error));
    CHECK(!error.empty());

    std::printf("M48 TAG0: sdk='%s' sections=12 skel=2bones anim=1.5s/30f corrupt=6 rejected\n",
                skel.sdkVersion.c_str());
}

// ---- NIF helpers -------------------------------------------------------------

void ExportString(Bytes &out, const std::string &s)
{
    out.U8(static_cast<uint8_t>(s.size() + 1u));
    out.Str(s);
    out.U8(0u);
}

void NifSizedString(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

void AppendIdentityTransform(Bytes &out)
{
    out.F32(0.0f); out.F32(0.0f); out.F32(0.0f);
    for (int i = 0; i < 9; ++i)
        out.F32((i % 4) == 0 ? 1.0f : 0.0f);
    out.F32(1.0f);
}

uint16_t FloatToHalf(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xffu) - 127 + 15;
    uint32_t mantissa = bits & 0x7fffffu;
    if (exponent <= 0)
        return sign;
    if (exponent >= 31)
        return static_cast<uint16_t>(sign | 0x7c00u);
    return static_cast<uint16_t>(sign | (static_cast<uint16_t>(exponent) << 10) | (mantissa >> 13));
}

Bytes MakeFo4SkinnedNif(bool withBoneData, bool truncateBoneData)
{
    const std::vector<std::string> types = {
        "BSFadeNode", "NiNode", "BSTriShape", "BSSkin::Instance", "BSSkin::BoneData"};
    const std::vector<std::string> strings = {
        "M48Fo4Root", "NPC_Pelvis", "NPC_Spine", "M48SkinnedShape"};
    auto strIdx = [&](const std::string &s) -> uint32_t {
        for (size_t i = 0; i < strings.size(); ++i)
            if (strings[i] == s)
                return static_cast<uint32_t>(i);
        return 0xffffffffu;
    };

    std::vector<uint16_t> typeIndices;
    std::vector<Bytes> payloads;
    auto addBlock = [&](uint16_t typeIdx, const Bytes &p) {
        typeIndices.push_back(typeIdx);
        payloads.push_back(p);
    };

    auto appendPrefix = [&](Bytes &p, const std::string &name) {
        p.U32(strIdx(name));
        p.U32(0u);  // extra data
        p.I32(-1);  // controller
        p.U32(14u); // flags
        AppendIdentityTransform(p);
    };

    // 0: BSFadeNode root
    {
        Bytes p;
        appendPrefix(p, "M48Fo4Root");
        p.I32(-1); // collision
        p.U32(3u); // children: bone0, bone1, shape
        p.I32(1);
        p.I32(2);
        p.I32(3);
        addBlock(0u, p);
    }
    // 1: NiNode bone 0
    {
        Bytes p;
        appendPrefix(p, "NPC_Pelvis");
        p.I32(-1);
        p.U32(0u);
        addBlock(1u, p);
    }
    // 2: NiNode bone 1
    {
        Bytes p;
        appendPrefix(p, "NPC_Spine");
        p.I32(-1);
        p.U32(0u);
        addBlock(1u, p);
    }
    // 3: BSTriShape referencing BSSkin::Instance (block 4)
    {
        Bytes p;
        appendPrefix(p, "M48SkinnedShape");
        p.I32(-1); // collision
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(120.0f); // bounding sphere
        p.I32(4);  // skin -> BSSkin::Instance
        p.I32(-1); // shader
        p.I32(-1); // alpha
        const uint64_t desc = uint64_t(8u) | (uint64_t(4u) << 8) | (uint64_t(5u) << 16) |
                              (uint64_t(6u) << 24) | (uint64_t(0x42Bu) << 44);
        p.U64(desc);
        p.U32(1u); // num triangles (u32 for bsVersion 130)
        p.U16(3u); // num vertices
        const uint32_t dataSize = 3u * 32u + 3u * 2u;
        p.U32(dataSize);
        const float pos[3][3] = {{-50.0f, 0.0f, 0.0f}, {50.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 100.0f}};
        for (int i = 0; i < 3; ++i) {
            p.F32(pos[i][0]); p.F32(pos[i][1]); p.F32(pos[i][2]); p.F32(0.0f);
            p.U16(FloatToHalf(float(i) * 0.5f)); p.U16(FloatToHalf(0.0f));
            p.U8(0); p.U8(127); p.U8(0); p.U8(0);
            p.U8(255); p.U8(255); p.U8(255); p.U8(255);
            p.Zeros(4);
        }
        p.U16(0u); p.U16(1u); p.U16(2u);
        addBlock(2u, p);
    }
    // 4: BSSkin::Instance
    {
        Bytes p;
        p.I32(0); // skeletonRoot
        p.I32(withBoneData ? 5 : -1); // boneDataRef
        p.U32(2u); // numBones
        p.I32(1);
        p.I32(2);
        p.U32(2u); // numScales
        p.F32(1.0f); p.F32(1.0f); p.F32(1.0f);
        p.F32(1.0f); p.F32(1.25f); p.F32(1.0f);
        addBlock(3u, p);
    }
    // 5: BSSkin::BoneData (optional)
    if (withBoneData) {
        Bytes p;
        p.U32(2u); // dataBones
        // Bone 0
        p.F32(1.0f); p.F32(2.0f); p.F32(3.0f); p.F32(15.0f); // NiBound
        for (int i = 0; i < 9; ++i)
            p.F32((i % 4) == 0 ? 1.0f : 0.0f);
        p.F32(0.0f); p.F32(0.0f); p.F32(90.0f); p.F32(1.0f);
        // Bone 1
        p.F32(4.0f); p.F32(5.0f); p.F32(6.0f); p.F32(25.0f); // NiBound
        for (int i = 0; i < 9; ++i)
            p.F32((i % 4) == 0 ? 1.0f : 0.0f);
        p.F32(0.0f); p.F32(2.0f); p.F32(120.0f); p.F32(1.5f);
        if (truncateBoneData)
            p.b.resize(p.b.size() - 20u);
        addBlock(4u, p);
    }

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1u);
    out.U32(12u);
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(130u);
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    out.U8(1u); // bsVersion 130+ fourth short string (maxFilePath / source path)
    out.U8(0u);
    out.U16(static_cast<uint16_t>(types.size()));
    for (const std::string &t : types)
        NifSizedString(out, t);
    for (uint16_t ti : typeIndices)
        out.U16(ti);
    for (const Bytes &p : payloads)
        out.U32(static_cast<uint32_t>(p.b.size()));
    out.U32(static_cast<uint32_t>(strings.size()));
    uint32_t maxLen = 0;
    for (const std::string &s : strings)
        maxLen = (std::max)(maxLen, static_cast<uint32_t>(s.size()));
    out.U32(maxLen);
    for (const std::string &s : strings)
        NifSizedString(out, s);
    out.U32(0u); // groups
    for (const Bytes &p : payloads)
        out.Append(p);
    out.U32(1u);
    out.I32(0);
    return out;
}

void TestFo4BsSkinParsing()
{
    const Bytes nif = MakeFo4SkinnedNif(true, false);
    NifModel model;
    std::string error;
    CHECK(NifReader::Parse(nif.b.data(), nif.b.size(), model, error));
    CHECK(error.empty());
    CHECK(model.bsVersion == 130u);
    CHECK(model.shapes.size() == 1u);
    CHECK(model.vertexCount == 3u && model.triangleCount == 1u);
    CHECK(model.skinInfos.size() == 1u);
    if (model.shapes.size() == 1u && model.skinInfos.size() == 1u) {
        CHECK(model.shapes[0].skinInfoIndex == 0);
        const NifSkinInfo &skin = model.skinInfos[0];
        CHECK(skin.skeletonRoot == 0);
        CHECK(skin.boneDataRef == 5);
        CHECK(skin.boneRefs.size() == 2u);
        if (skin.boneRefs.size() == 2u) {
            CHECK(skin.boneRefs[0] == 1 && skin.boneRefs[1] == 2);
            CHECK(skin.boneNames[0] == "NPC_Pelvis");
            CHECK(skin.boneNames[1] == "NPC_Spine");
        }
        CHECK(skin.boneScales.size() == 2u);
        if (skin.boneScales.size() == 2u)
            CHECK_NEAR(skin.boneScales[1].y, 1.25, 1e-4);
        CHECK(skin.hasSkinData);
        CHECK(skin.boneData.size() == 2u);
        if (skin.boneData.size() == 2u) {
            CHECK_NEAR(skin.boneData[0].boundCenter.x, 1.0, 1e-4);
            CHECK_NEAR(skin.boneData[0].boundRadius, 15.0, 1e-4);
            CHECK_NEAR(skin.boneData[0].translation.z, 90.0, 1e-4);
            CHECK_NEAR(skin.boneData[1].boundCenter.z, 6.0, 1e-4);
            CHECK_NEAR(skin.boneData[1].boundRadius, 25.0, 1e-4);
            CHECK_NEAR(skin.boneData[1].translation.y, 2.0, 1e-4);
            CHECK_NEAR(skin.boneData[1].scale, 1.5, 1e-4);
        }
    }

    // Without BSSkin::BoneData, geometry still loads cleanly with hasSkinData == false.
    const Bytes noData = MakeFo4SkinnedNif(false, false);
    NifModel noDataModel;
    error.clear();
    CHECK(NifReader::Parse(noData.b.data(), noData.b.size(), noDataModel, error));
    CHECK(noDataModel.skinInfos.size() == 1u);
    if (noDataModel.skinInfos.size() == 1u) {
        CHECK(!noDataModel.skinInfos[0].hasSkinData);
        CHECK(noDataModel.skinInfos[0].boneRefs.size() == 2u);
    }

    // Truncated BSSkin::BoneData is explicitly rejected.
    const Bytes bad = MakeFo4SkinnedNif(true, true);
    NifModel badModel;
    error.clear();
    CHECK(!NifReader::Parse(bad.b.data(), bad.b.size(), badModel, error));
    CHECK(!error.empty());

    // Non-finite vertex positions are counted/logged and clamped to the previous valid
    // vertex instead of silently snapping to a (0,0,0) origin spike.
    {
        Bytes nanNif = MakeFo4SkinnedNif(true, false);
        const uint8_t pat[4] = {0x00, 0x00, 0x48, 0x42}; // 50.0f (second vertex X)
        const uint8_t nanBytes[4] = {0x00, 0x00, 0xC0, 0x7F};
        int replaced = 0;
        for (size_t i = 0; i + 4u <= nanNif.b.size(); ++i) {
            if (std::memcmp(&nanNif.b[i], pat, 4u) == 0) {
                std::memcpy(&nanNif.b[i], nanBytes, 4u);
                ++replaced;
                i += 3u;
            }
        }
        CHECK(replaced >= 1);
        NifModel nanModel;
        error.clear();
        CHECK(NifReader::Parse(nanNif.b.data(), nanNif.b.size(), nanModel, error));
        CHECK(nanModel.sanitizedVertexCount >= static_cast<uint32_t>(replaced));
        bool allFinite = true;
        for (const NifVertex &v : nanModel.vertices) {
            if (!std::isfinite(v.px) || !std::isfinite(v.py) || !std::isfinite(v.pz))
                allFinite = false;
        }
        CHECK(allFinite);
        if (nanModel.vertices.size() >= 2u) {
            // Vertex 1 was NaN X and must reuse vertex 0's position, not (0,0,0).
            CHECK_NEAR(nanModel.vertices[1].px, nanModel.vertices[0].px, 1e-3);
            CHECK_NEAR(nanModel.vertices[1].pz, nanModel.vertices[0].pz, 1e-3);
        }
    }

    std::printf("M48 FO4 BSSkin: instance+boneData(2bones)+noData+truncated+nanVertex=ok\n");
}

Bytes MakeOblivionExpandedNif20005(bool truncateCollision = false)
{
    const std::vector<std::string> types = {
        "NiNode",
        "NiLODNode",
        "NiBillboardNode",
        "NiTriShape",
        "NiTriShapeData",
        "NiTexturingProperty",
        "NiSourceTexture",
        "NiMaterialProperty",
        "NiStencilProperty",
        "NiSpecularProperty",
        "NiVertexColorProperty",
        "bhkCollisionObject",
        "NiStringExtraData",
    };
    auto appendObjectNet = [](Bytes &out, const std::string &name) {
        NifSizedString(out, name);
        out.U32(0u);
        out.I32(-1);
    };

    std::vector<Bytes> payloads(types.size());
    // 0: NiNode root -> child 1 (NiLODNode)
    {
        Bytes &p = payloads[0];
        appendObjectNet(p, "M48OblRoot");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.U32(1u);
        p.I32(1);
        p.U32(0u);
    }
    // 1: NiLODNode -> child 2 (NiBillboardNode)
    {
        Bytes &p = payloads[1];
        appendObjectNet(p, "M48Lod");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.U32(1u);
        p.I32(2);
        p.U32(0u);
        p.U16(0u); // switchFlags
        p.I32(0);  // switchIndex
        p.I32(-1); // lodLevelData ref
    }
    // 2: NiBillboardNode -> child 3 (NiTriShape)
    {
        Bytes &p = payloads[2];
        appendObjectNet(p, "M48Billboard");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.U32(1u);
        p.I32(3);
        p.U32(0u);
        p.U16(0u); // billboardMode
    }
    // 3: NiTriShape with all 5 property blocks attached
    {
        Bytes &p = payloads[3];
        appendObjectNet(p, "M48Quad");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(5u);
        p.I32(5); // NiTexturingProperty
        p.I32(7); // NiMaterialProperty
        p.I32(8); // NiStencilProperty
        p.I32(9); // NiSpecularProperty
        p.I32(10); // NiVertexColorProperty
        p.I32(-1); // collision
        p.I32(4);  // data
        p.I32(-1); // skin
        p.U8(0u);  // has_shader
    }
    // 4: NiTriShapeData (quad)
    {
        Bytes &p = payloads[4];
        p.I32(0);
        p.U16(4u);
        p.U8(0u); p.U8(0u);
        p.U8(1u);
        const float pos[4][3] = {
            {-50.0f, -50.0f, 0.0f}, {50.0f, -50.0f, 0.0f}, {50.0f, 50.0f, 0.0f}, {-50.0f, 50.0f, 0.0f}};
        for (const auto &v : pos) { p.F32(v[0]); p.F32(v[1]); p.F32(v[2]); }
        p.U16(1u); // 1 UV set
        p.U8(1u);  // has normals
        for (int i = 0; i < 4; ++i) { p.F32(0.0f); p.F32(0.0f); p.F32(1.0f); }
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(100.0f); // bound sphere
        p.U8(0u); // no vertex colors
        const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (const auto &uv : uvs) { p.F32(uv[0]); p.F32(uv[1]); }
        p.U16(0u);
        p.I32(-1);
        p.U16(2u); p.U32(6u); p.U8(1u);
        const uint16_t idx[6] = {0u, 1u, 2u, 0u, 2u, 3u};
        for (uint16_t v : idx) p.U16(v);
        p.U16(0u); // match groups
    }
    // 5: NiTexturingProperty
    {
        Bytes &p = payloads[5];
        appendObjectNet(p, "M48TexProp");
        p.U32(2u); p.U32(1u); p.U8(1u);
        p.I32(6); p.U32(3u); p.U32(2u); p.U32(0u); p.U8(0u);
        p.U32(0u);
    }
    // 6: NiSourceTexture
    {
        Bytes &p = payloads[6];
        appendObjectNet(p, "M48TexFile");
        p.U8(1u);
        NifSizedString(p, "textures\\oblivion\\m48_brick.dds");
        p.I32(-1);
        p.Zeros(12);
        p.U8(1u); p.U8(1u);
    }
    // 7: NiMaterialProperty
    {
        Bytes &p = payloads[7];
        appendObjectNet(p, "M48Mat");
        p.Zeros(48);
        p.F32(12.0f);
        p.F32(1.0f);
    }
    // 8: NiStencilProperty (20.0.0.5: enabled u8 + 7 u32 words)
    {
        Bytes &p = payloads[8];
        appendObjectNet(p, "M48Stencil");
        p.U8(1u);
        p.Zeros(28);
    }
    // 9: NiSpecularProperty
    {
        Bytes &p = payloads[9];
        appendObjectNet(p, "M48Specular");
        p.U16(1u);
    }
    // 10: NiVertexColorProperty
    {
        Bytes &p = payloads[10];
        appendObjectNet(p, "M48VertColor");
        p.U16(0u);
        p.U32(2u);
        p.U32(1u);
    }
    // 11: bhkCollisionObject wrapper header (10 bytes)
    {
        Bytes &p = payloads[11];
        p.I32(0);    // target
        p.U16(0x80u); // flags
        p.I32(-1);   // body ref
        if (truncateCollision)
            p.b.resize(6u);
    }
    // 12: trailing NiStringExtraData (proves zero walker drift)
    {
        Bytes &p = payloads[12];
        NifSizedString(p, "M48Trail");
        NifSizedString(p, "ok");
    }

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.0.0.5\n");
    out.U32(0x14000005u);
    out.U8(1u);
    out.U32(11u);
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(11u);
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    out.U16(static_cast<uint16_t>(types.size()));
    for (const std::string &t : types)
        NifSizedString(out, t);
    for (uint32_t i = 0; i < payloads.size(); ++i)
        out.U16(static_cast<uint16_t>(i));
    out.U32(0u); // groups
    for (const Bytes &p : payloads)
        out.Append(p);
    out.U32(1u);
    out.I32(0);
    return out;
}

void TestOblivion20005ExpandedWalker()
{
    const Bytes nif = MakeOblivionExpandedNif20005(false);
    NifModel model;
    std::string error;
    CHECK(NifReader::Parse(nif.b.data(), nif.b.size(), model, error));
    CHECK(error.empty());
    CHECK(model.nifVersion == 0x14000005u);
    CHECK(model.bsVersion == 11u);
    CHECK(model.blockCount == 13u);
    CHECK(model.rootName == "M48OblRoot");
    CHECK(model.shapes.size() == 1u);
    CHECK(model.vertexCount == 4u && model.triangleCount == 2u);
    if (model.shapes.size() == 1u) {
        CHECK(model.shapes[0].name == "M48Quad");
        CHECK(model.shapes[0].diffuseTexture == "textures\\oblivion\\m48_brick.dds");
    }

    // Truncated bhkCollisionObject causes trailing block drift / explicit failure.
    const Bytes truncCol = MakeOblivionExpandedNif20005(true);
    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(truncCol.b.data(), truncCol.b.size(), bad, error));
    CHECK(!error.empty());

    // Genuinely unknown block type is still explicitly rejected.
    Bytes unknownType = nif;
    const std::string needle = "NiStringExtraData";
    const std::string repl = "BhkNotSupported__";
    const auto it = std::search(unknownType.b.begin(), unknownType.b.end(), needle.begin(), needle.end());
    CHECK(it != unknownType.b.end());
    if (it != unknownType.b.end())
        std::memcpy(&*it, repl.data(), repl.size());
    error.clear();
    CHECK(!NifReader::Parse(unknownType.b.data(), unknownType.b.size(), bad, error));
    CHECK(error.find("unsupported") != std::string::npos || error.find("BhkNotSupported") != std::string::npos);

    std::printf("M48 Oblivion 20.0.0.5: 13 blocks (NiLODNode/NiBillboardNode/Stencil/Specular/VertexColor/bhkCollisionObject)=ok\n");
}

void TestPhase3ParticleRuntime()
{
    using namespace openck;
    // Preset profiles for the three authored NIF emitter styles.
    for (int style = 0; style < 3; ++style) {
        NifParticleEmitter src;
        src.style = style;
        src.scale = 1.5f;
        const ParticleEmitterDesc d = MakeParticleEmitterPreset(src);
        CHECK(d.spawnRate > 0.0f && d.lifetime > 0.0f && d.maxParticles > 0);
        CHECK(d.startSize > 0.0f && d.endSize > 0.0f && d.colorStartA > 0.0f && d.colorEndA == 0.0f);
        CHECK(d.velocityMax.y > d.velocityMin.y);
    }

    // Stepping spawns particles, advances them, and applies gravity + fade.
    {
        ParticleRuntime rt;
        rt.SetPoolCap(256);
        ParticleEmitterDesc d;
        d.position = {1.0f, 2.0f, 3.0f};
        d.spawnRate = 60.0f;
        d.lifetime = 1.0f;
        d.gravityFactor = 1.0f;
        d.velocityMin = {0.0f, 0.0f, 0.0f};
        d.velocityMax = {0.0f, 0.0f, 0.0f};
        d.startSize = 0.4f;
        d.endSize = 0.1f;
        d.colorStartA = 1.0f;
        d.colorEndA = 0.0f;
        d.maxParticles = 64;
        rt.AddEmitter(d);
        CHECK(rt.EmitterCount() == 1u);
        rt.Step(1.0f / 60.0f, {0.0f, -10.0f, 0.0f});
        CHECK(!rt.Particles().empty());
        const RuntimeParticle first = rt.Particles().front();
        CHECK(std::fabs(first.position.x - 1.0f) < 1e-5f && std::fabs(first.position.z - 3.0f) < 1e-5f);
        const float y0 = first.position.y;
        for (int i = 0; i < 20; ++i)
            rt.Step(1.0f / 60.0f, {0.0f, -10.0f, 0.0f});
        bool allFalling = true;
        for (const RuntimeParticle &p : rt.Particles())
            allFalling = allFalling && p.position.y < 2.0f + 1e-3f;
        CHECK(allFalling);
        CHECK(!rt.Particles().empty() && rt.Particles().front().position.y < y0);

        // Fade: a particle's size/alpha interpolate from start to end over its life.
        ParticleRuntime fade;
        ParticleEmitterDesc fd = d;
        fd.spawnRate = 0.0f; // manually seed via a tiny rate then inspect
        fade.AddEmitter(fd);
        // Seed one particle with spawnRate 1 for one tick, then stop spawning.
        ParticleRuntime seeded;
        ParticleEmitterDesc sd = d;
        sd.spawnRate = 60.0f;
        sd.maxParticles = 1;
        seeded.AddEmitter(sd);
        seeded.Step(0.5f / 6.0f, {0.0f, 0.0f, 0.0f}); // accumulator = 5 -> 0.0833*60 = 5 -> 1 capped
        CHECK(seeded.Particles().size() == 1u);
        if (!seeded.Particles().empty()) {
            const RuntimeParticle p0 = seeded.Particles().front();
            CHECK(p0.a > 0.9f && std::fabs(p0.size - 0.4f) < 0.05f);
            seeded.Step(0.05f, {0.0f, 0.0f, 0.0f});
            const RuntimeParticle p1 = seeded.Particles().front();
            CHECK(p1.age > p0.age && p1.a < p0.a && p1.size < p0.size);
        }
    }

    // Gravity changes trajectory: same seed, stronger gravity -> lower y.
    {
        auto runGravity = [](float g, std::vector<float> &ys) {
            ParticleRuntime rt;
            rt.SetPoolCap(64);
            ParticleEmitterDesc d;
            d.position = {0.0f, 10.0f, 0.0f};
            d.spawnRate = 60.0f;
            d.lifetime = 1.0f;
            d.gravityFactor = 1.0f;
            d.velocityMin = {0.0f, 0.0f, 0.0f};
            d.velocityMax = {0.0f, 0.0f, 0.0f};
            d.maxParticles = 32;
            rt.AddEmitter(d);
            for (int i = 0; i < 12; ++i) {
                rt.Step(1.0f / 60.0f, {0.0f, g, 0.0f});
                ys.push_back(rt.Particles().empty() ? 0.0f : rt.Particles().front().position.y);
            }
        };
        std::vector<float> yZero, yG, yG2;
        runGravity(0.0f, yZero);
        runGravity(-10.0f, yG);
        runGravity(-10.0f, yG2);
        CHECK(yG == yG2); // deterministic RNG + stepping
        CHECK(yG.back() < yZero.back());
    }

    // Pool cap: high spawn rate never exceeds pool or per-emitter cap.
    {
        ParticleRuntime rt;
        rt.SetPoolCap(16);
        ParticleEmitterDesc d;
        d.spawnRate = 500.0f;
        d.lifetime = 2.0f;
        d.maxParticles = 100;
        rt.AddEmitter(d);
        for (int i = 0; i < 30; ++i) {
            rt.Step(0.1f, {0.0f, -9.8f, 0.0f});
            CHECK(rt.Particles().size() <= 16u);
        }
        CHECK(!rt.Particles().empty());
    }

    // Lifetime expiry: finite-duration emitter stops and all particles expire.
    {
        ParticleRuntime rt;
        rt.SetPoolCap(128);
        ParticleEmitterDesc d;
        d.spawnRate = 120.0f;
        d.lifetime = 0.3f;
        d.duration = 0.1f;
        d.maxParticles = 64;
        rt.AddEmitter(d);
        for (int i = 0; i < 5; ++i)
            rt.Step(0.05f, {0.0f, -9.8f, 0.0f});
        CHECK(!rt.Particles().empty());
        for (int i = 0; i < 60; ++i)
            rt.Step(0.05f, {0.0f, -9.8f, 0.0f});
        CHECK(rt.Particles().empty());
    }

    // Invalid dt is ignored.
    {
        ParticleRuntime rt;
        ParticleEmitterDesc d;
        d.spawnRate = 60.0f;
        rt.AddEmitter(d);
        rt.Step(0.0f, {0.0f, -9.8f, 0.0f});
        rt.Step(-1.0f, {0.0f, -9.8f, 0.0f});
        rt.Step(std::numeric_limits<float>::quiet_NaN(), {0.0f, -9.8f, 0.0f});
        CHECK(rt.Particles().empty());
    }
    std::printf("M48 Phase3 particle runtime (gravity/lifetime/cap): ok\n");
}

void TestPhase4ParticleController()
{
    // Authored NiPSys emitter parameters -> cone velocity, sphere volume, controller emission window.
    NifParticleEmitter src;
    src.position = {1.0f, 2.0f, 3.0f};
    src.hasAuthoredParams = true;
    src.shape = 2;
    src.sphereRadius = 50.0f; // cm -> 0.5 m
    src.speed = 100.0f;       // cm/s -> 1.0 m/s
    src.speedVar = 20.0f;
    src.declination = 0.10f;
    src.declinationVar = 0.05f;
    src.planarAngleVar = 6.2831853f;
    src.minLife = 1.0f;
    src.maxLife = 1.0f;
    src.initialRadius = 5.0f;
    src.controllerStart = 0.5f;
    src.controllerStop = 1.5f;
    const ParticleEmitterDesc d = MakeParticleEmitterPreset(src);
    CHECK(d.useConeEmission && d.emitShape == 2);
    CHECK_NEAR(d.sphereRadius, 0.5, 1e-5);
    CHECK_NEAR(d.speedMin, 0.8, 1e-5);
    CHECK_NEAR(d.speedMax, 1.2, 1e-5);
    CHECK_NEAR(d.startTime, 0.5, 1e-5);
    CHECK_NEAR(d.duration, 1.0, 1e-5);
    CHECK(d.lifetime > 0.9f && d.lifetime < 1.1f);

    ParticleRuntime rt;
    rt.SetPoolCap(256);
    rt.AddEmitter(d);
    for (int i = 0; i < 4; ++i)
        rt.Step(0.1f, {0.0f, -9.81f, 0.0f});
    CHECK(rt.Particles().empty()); // controller start offset (0.5 s) not reached yet
    for (int i = 0; i < 2; ++i)
        rt.Step(0.1f, {0.0f, -9.81f, 0.0f});
    CHECK(!rt.Particles().empty());
    if (!rt.Particles().empty()) {
        const RuntimeParticle &p = rt.Particles().front();
        const float dx = p.position.x - d.position.x;
        const float dy = p.position.y - d.position.y;
        const float dz = p.position.z - d.position.z;
        CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) <= d.sphereRadius + 1e-3f);
        const float speed = std::sqrt(p.velocity.x * p.velocity.x + p.velocity.y * p.velocity.y +
                                      p.velocity.z * p.velocity.z);
        CHECK(speed >= 0.8f * 0.9f && speed <= 1.2f * 1.1f);
        CHECK(p.velocity.y > 0.5f); // cone around +Z game -> +Y engine, declination ~0.1
    }
    // Finite controller window stops emitting after stopTime.
    for (int i = 0; i < 20; ++i)
        rt.Step(0.05f, {0.0f, -9.81f, 0.0f});
    const size_t countAfterStop = rt.Particles().size();
    for (int i = 0; i < 60; ++i)
        rt.Step(0.05f, {0.0f, -9.81f, 0.0f});
    CHECK(rt.Particles().size() < countAfterStop || rt.Particles().empty());
    std::printf("M48 Phase4 particle controller: cone+sphere+window ok\n");

    // Live binary probe: Oblivion NiPSysSphereEmitter + NiPSysEmitterCtlr parameters.
    const std::filesystem::path nifPath =
        "F:/XboxGames/The Elder Scrolls IV- Oblivion (PC)/Content/Oblivion GOTY English/Data/.openck_cache/Dungeons/"
        "FortRuins/Traps/RFTrapDarts01.NIF";
    if (std::filesystem::is_regular_file(nifPath)) {
        openck::NifModel model;
        std::string err;
        const bool loaded = openck::NifReader::LoadFile(nifPath.u8string(), model, err);
        CHECK(loaded);
        if (loaded) {
            CHECK(model.particleEmitters.size() >= 1u);
            bool sawAuthored = false;
            for (const NifParticleEmitter &em : model.particleEmitters) {
                if (em.hasAuthoredParams) {
                    sawAuthored = true;
                    CHECK(em.shape == 2);
                    CHECK(em.speed > 8.0f && em.speed < 16.0f);
                    CHECK(em.minLife > 0.5f && em.maxLife < 2.5f);
                    CHECK(em.initialRadius > 0.5f && em.initialRadius < 2.0f);
                    CHECK(em.controllerStop > 2.0f && em.controllerStop < 3.5f);
                }
            }
            CHECK(sawAuthored);
            std::printf("M48 live Oblivion particles: emitters=%zu authored=%d\n", model.particleEmitters.size(),
                        int(sawAuthored));
        }
    } else {
        std::printf("M48 live Oblivion particle probe skipped (retail NIF not present)\n");
    }
}

Bytes MakeLegacyParticleCurveNif()
{
    const std::vector<std::string> types = {
        "NiNode", "NiParticleSystem", "NiPSysSphereEmitter", "NiPSysEmitterCtlr",
        "NiFloatInterpolator", "NiFloatData", "NiPSysEmitterSpeedCtlr",
        "NiFloatInterpolator", "NiFloatData", "NiTriShape", "NiTriShapeData"};
    auto appendObjectNet = [](Bytes &p, const std::string &name) {
        NifSizedString(p, name);
        p.U32(0u);
        p.I32(-1);
    };
    std::vector<Bytes> payloads(types.size());

    // 0: NiNode root -> particle system (1) + quad shape (9)
    {
        Bytes &p = payloads[0];
        appendObjectNet(p, "CurveRoot");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.U32(2u);
        p.I32(1);
        p.I32(9);
        p.U32(0u);
    }
    // 1: NiParticleSystem -> modifier 2
    {
        Bytes &p = payloads[1];
        appendObjectNet(p, "CurveParticles");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.I32(-1); // data
        p.I32(-1); // skin
        p.U8(0u);  // has shader
        p.U8(1u);  // world space
        p.U32(1u);
        p.I32(2); // emitter modifier
    }
    // 2: NiPSysSphereEmitter (name must match the speed controller's modifier_name)
    {
        Bytes &p = payloads[2];
        NifSizedString(p, "NiPSysSphereEmitter:0");
        p.U32(0u); // order
        p.I32(1);  // target
        p.U8(1u);  // active
        // NiPSysEmitter: speed..radiusVar (11 floats) + radiusEvolve + radiusEvolveSpeed
        const float fl[12] = {100.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.5f, 1.5f, 4.0f, 0.0f, 1.0f, 0.0f};
        for (float f : fl) p.F32(f);
        p.Zeros(12u); // base emitter tail
        p.F32(50.0f); // sphere radius
    }
    // 3: NiPSysEmitterCtlr (birth rate -> interpolator 4, modifier_name)
    {
        Bytes &p = payloads[3];
        p.I32(-1); // next
        p.U16(0x4Cu);
        p.F32(1.0f); p.F32(0.0f); p.F32(0.0f); p.F32(5.0f);
        p.I32(1); // target particle system
        p.I32(4); // interpolator -> NiFloatInterpolator
        NifSizedString(p, "NiPSysSphereEmitter:0");
        p.I32(-1); // visibility interpolator
    }
    // 4: NiFloatInterpolator (value, dataRef 5)
    {
        Bytes &p = payloads[4];
        p.F32(0.0f);
        p.I32(5);
    }
    // 5: NiFloatData quadratic keys: rate 10 -> 60 over 1s with linear tangents
    {
        Bytes &p = payloads[5];
        p.U32(2u);
        p.U32(2u); // QUADRATIC_KEY
        p.F32(0.0f); p.F32(10.0f); p.F32(50.0f); p.F32(50.0f);
        p.F32(1.0f); p.F32(60.0f); p.F32(50.0f); p.F32(50.0f);
    }
    // 6: NiPSysEmitterSpeedCtlr (speed -> interpolator 7)
    {
        Bytes &p = payloads[6];
        p.I32(-1);
        p.U16(0x4Cu);
        p.F32(1.0f); p.F32(0.0f); p.F32(0.0f); p.F32(5.0f);
        p.I32(1);
        p.I32(7);
        NifSizedString(p, "NiPSysSphereEmitter:0");
    }
    // 7: NiFloatInterpolator -> dataRef 8
    {
        Bytes &p = payloads[7];
        p.F32(0.0f);
        p.I32(8);
    }
    // 8: NiFloatData linear speed keys 100 -> 400 cm/s over 5s
    {
        Bytes &p = payloads[8];
        p.U32(2u);
        p.U32(1u); // LINEAR_KEY
        p.F32(0.0f); p.F32(100.0f);
        p.F32(5.0f); p.F32(400.0f);
    }
    // 9: NiTriShape (quad so the NIF has render geometry)
    {
        Bytes &p = payloads[9];
        appendObjectNet(p, "CurveQuad");
        p.U16(0u);
        AppendIdentityTransform(p);
        p.U32(0u);
        p.I32(-1);
        p.I32(10); // data
        p.I32(-1); // skin
        p.U8(0u);  // has shader
    }
    // 10: NiTriShapeData (unit quad)
    {
        Bytes &p = payloads[10];
        p.I32(0);
        p.U16(4u);
        p.U8(0u); p.U8(0u); p.U8(1u);
        const float pos[4][3] = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}};
        for (const auto &v : pos) { p.F32(v[0]); p.F32(v[1]); p.F32(v[2]); }
        p.U16(1u);
        p.U8(1u);
        for (int i = 0; i < 4; ++i) { p.F32(0.0f); p.F32(0.0f); p.F32(1.0f); }
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(100.0f);
        p.U8(0u);
        const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (const auto &uv : uvs) { p.F32(uv[0]); p.F32(uv[1]); }
        p.U16(0u);
        p.I32(-1);
        p.U16(2u); p.U32(6u); p.U8(1u);
        const uint16_t idx[6] = {0u, 1u, 2u, 0u, 2u, 3u};
        for (uint16_t v : idx) p.U16(v);
        p.U16(0u);
    }
    Bytes out;
    out.Str("Gamebryo File Format, Version 20.0.0.5\n");
    out.U32(0x14000005u);
    out.U8(1u);
    out.U32(11u);
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(11u);
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    out.U16(static_cast<uint16_t>(types.size()));
    for (const std::string &t : types)
        NifSizedString(out, t);
    for (uint32_t i = 0; i < payloads.size(); ++i)
        out.U16(static_cast<uint16_t>(i));
    out.U32(0u);
    for (const Bytes &p : payloads)
        out.Append(p);
    out.U32(1u);
    out.I32(0);
    return out;
}

void TestPhase4bParticleCurves()
{
    using namespace openck;
    // Linear + quadratic curve sampling.
    std::vector<NifParticleFloatKey> linear = {{0.0f, 10.0f, 0.0f, 0.0f}, {2.0f, 30.0f, 0.0f, 0.0f}};
    CHECK_NEAR(SampleParticleCurve(linear, 1u, 0.0f, 0.0f), 10.0, 1e-4);
    CHECK_NEAR(SampleParticleCurve(linear, 1u, 1.0f, 0.0f), 20.0, 1e-4);
    CHECK_NEAR(SampleParticleCurve(linear, 1u, 5.0f, 0.0f), 30.0, 1e-4);
    std::vector<NifParticleFloatKey> quad = {{0.0f, 0.0f, 0.0f, 2.0f}, {1.0f, 1.0f, 2.0f, 0.0f}};
    CHECK_NEAR(SampleParticleCurve(quad, 2u, 0.5f, 0.0f), 0.5, 1e-4); // tangents cancel at midpoint
    CHECK_NEAR(SampleParticleCurve(quad, 2u, 0.25f, 0.0f), 0.34375, 1e-3);

    // Birth-rate keys vary emission: first half sparse, second half dense.
    ParticleEmitterDesc desc;
    desc.spawnRate = 10.0f;
    desc.lifetime = 5.0f;
    desc.maxParticles = 400;
    desc.useConeEmission = true;
    desc.speedMin = desc.speedMax = 1.0f;
    desc.hasBirthRateCurve = true;
    desc.birthRateInterp = 1u;
    desc.birthRateKeys = {{0.0f, 10.0f, 0.0f, 0.0f}, {1.0f, 100.0f, 0.0f, 0.0f}};
    ParticleRuntime rt;
    rt.SetPoolCap(1000);
    rt.AddEmitter(desc);
    for (int i = 0; i < 5; ++i) rt.Step(0.1f, {0.0f, 0.0f, 0.0f});
    const size_t firstHalf = rt.Particles().size();
    for (int i = 0; i < 5; ++i) rt.Step(0.1f, {0.0f, 0.0f, 0.0f});
    const size_t secondHalf = rt.Particles().size() - firstHalf;
    CHECK(firstHalf > 10u);
    CHECK(secondHalf > firstHalf * 3u / 2u);

    // Speed keys scale spawned particle speed across time.
    NifParticleEmitter src;
    src.position = {0.0f, 0.0f, 0.0f};
    src.hasAuthoredParams = true;
    src.shape = 0;
    src.speed = 100.0f;
    src.speedVar = 0.0f;
    src.minLife = 3.0f;
    src.maxLife = 3.0f;
    src.hasSpeedCurve = true;
    src.speedInterp = 1u;
    src.speedKeys = {{0.0f, 100.0f, 0.0f, 0.0f}, {1.0f, 500.0f, 0.0f, 0.0f}};
    const ParticleEmitterDesc preset = MakeParticleEmitterPreset(src);
    CHECK(preset.hasSpeedCurve && preset.speedKeys.size() == 2u);
    CHECK_NEAR(preset.speedKeys[1].value, 5.0, 1e-5); // cm/s -> m/s
    ParticleRuntime rt2;
    rt2.SetPoolCap(128);
    rt2.AddEmitter(preset);
    rt2.Step(0.1f, {0.0f, 0.0f, 0.0f});
    bool speedNear14 = !rt2.Particles().empty();
    for (const RuntimeParticle &p : rt2.Particles()) {
        const float spd = std::sqrt(p.velocity.x * p.velocity.x + p.velocity.y * p.velocity.y +
                                    p.velocity.z * p.velocity.z);
        if (std::fabs(spd - 1.4f) > 0.05f)
            speedNear14 = false;
    }
    CHECK(speedNear14);
    for (int i = 0; i < 8; ++i) rt2.Step(0.1f, {0.0f, 0.0f, 0.0f});
    rt2.Step(0.1f, {0.0f, 0.0f, 0.0f}); // newly emitted near t=0.9-1.0s use ~4.6-5 m/s
    bool sawFast = false;
    for (const RuntimeParticle &p : rt2.Particles()) {
        if (p.age < 0.12f) {
            const float spd = std::sqrt(p.velocity.x * p.velocity.x + p.velocity.y * p.velocity.y +
                                        p.velocity.z * p.velocity.z);
            if (spd > 4.2f)
                sawFast = true;
        }
    }
    CHECK(sawFast);

    // Legacy NIF fixture: NiPSysEmitterCtlr -> NiFloatInterpolator/NiFloatData birth-rate curve
    // and NiPSysEmitterSpeedCtlr -> NiFloatInterpolator/NiFloatData speed curve.
    const Bytes nif = MakeLegacyParticleCurveNif();
    NifModel model;
    std::string error;
    CHECK(NifReader::Parse(nif.b.data(), nif.b.size(), model, error));
    if (!error.empty())
        std::fprintf(stderr, "legacy particle curve fixture error: %s\n", error.c_str());
    CHECK(model.particleEmitters.size() == 1u);
    if (model.particleEmitters.size() == 1u) {
        const NifParticleEmitter &em = model.particleEmitters[0];
        CHECK(em.hasAuthoredParams && em.shape == 2);
        CHECK(em.hasBirthRateCurve && em.birthRateKeys.size() == 2u && em.birthRateInterp == 2u);
        CHECK(em.hasSpeedCurve && em.speedKeys.size() == 2u && em.speedInterp == 1u);
        if (em.birthRateKeys.size() == 2u) {
            CHECK_NEAR(em.birthRateKeys[0].value, 10.0, 1e-4);
            CHECK_NEAR(em.birthRateKeys[1].value, 60.0, 1e-4);
            CHECK_NEAR(SampleParticleCurve(em.birthRateKeys, em.birthRateInterp, 0.25f, 0.0f), 22.5, 1e-3);
        }
        if (em.speedKeys.size() == 2u) {
            CHECK_NEAR(em.speedKeys[0].value, 100.0, 1e-4);
            CHECK_NEAR(em.speedKeys[1].value, 400.0, 1e-4);
        }
        const ParticleEmitterDesc runtimePreset = MakeParticleEmitterPreset(em);
        CHECK(runtimePreset.hasBirthRateCurve && runtimePreset.hasSpeedCurve);
        CHECK_NEAR(runtimePreset.speedKeys[1].value, 4.0, 1e-4);
    }
    std::printf("M48 Phase4b particle curves: sampling + runtime rate/speed + legacy NIF fixture ok\n");
}

void TestPhase4bTwistBones()
{
    using namespace openck;
    using namespace openck::anim;
    Skeleton skel = MakeHumanoidSkeleton();
    const int32_t driver = skel.FindBone("spine");
    CHECK(driver >= 0);
    if (driver < 0)
        return;
    const int32_t parent = skel.bones[static_cast<size_t>(driver)].parentIndex;
    const Quat driverBind = skel.bones[static_cast<size_t>(driver)].localBindPose.rotation;
    std::vector<int32_t> twistIdx;
    for (int k = 0; k < 3; ++k) {
        Bone tb;
        tb.name = "spine_twist_" + std::to_string(k);
        tb.parentIndex = parent;
        tb.localBindPose.translation = {0.0f, 0.0f, 0.0f};
        tb.localBindPose.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        skel.bones.push_back(tb);
        twistIdx.push_back(static_cast<int32_t>(skel.bones.size() - 1));
    }
    CHECK(skel.ComputeBindPose());

    auto makePoseClip = [&](Quat driverDelta) {
        AnimationClip clip;
        clip.name = "Pose";
        clip.loop = true;
        clip.duration = 1.0f;
        BoneTrack track;
        track.boneIndex = driver;
        const Transform &bind = skel.bones[static_cast<size_t>(driver)].localBindPose;
        track.rotation.push_back({0.0f, MulQuatTest(bind.rotation, driverDelta)});
        track.rotation.push_back({1.0f, MulQuatTest(bind.rotation, driverDelta)});
        track.translation.push_back({0.0f, bind.translation});
        track.translation.push_back({1.0f, bind.translation});
        clip.tracks.push_back(std::move(track));
        return clip;
    };
    auto quatAngleY = [](const Quat &q) { return 2.0f * std::atan2(q.y, q.w); };

    const float driverAngle = 1.2f;
    const Quat driverDelta = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, driverAngle);
    const AnimationClip clip = makePoseClip(driverDelta);
    AnimStateMachine sm(skel, 0.1f);
    sm.SetClip("Pose", clip);
    CHECK(sm.Start("Pose", 0.0f));
    const float shares[3] = {0.25f, 0.5f, 0.75f};
    for (int k = 0; k < 3; ++k)
        sm.SetTwistBone(twistIdx[static_cast<size_t>(k)], driver, shares[k], {0.0f, 1.0f, 0.0f});
    CHECK(sm.TwistBones().size() == 3u);
    std::vector<Transform> local;
    CHECK(sm.SamplePose(local));
    CHECK(local.size() == skel.bones.size());
    float lastAngle = -1.0f;
    bool monotonic = true;
    for (int k = 0; k < 3; ++k) {
        const Quat q = local[static_cast<size_t>(twistIdx[static_cast<size_t>(k)])].rotation;
        const float angle = quatAngleY(q);
        const float expected = driverAngle * shares[k];
        CHECK(q.w > 0.0f);
        CHECK_NEAR(angle, expected, 1e-4);
        CHECK(angle > 0.0f && angle < driverAngle);
        if (angle <= lastAngle)
            monotonic = false;
        lastAngle = angle;
    }
    CHECK(monotonic);

    // Swing-only driver rotation (about X) produces zero twist on the local Y roll axis.
    const AnimationClip swingClip = makePoseClip(Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, 0.7f));
    AnimStateMachine sm2(skel, 0.1f);
    sm2.SetClip("Pose", swingClip);
    CHECK(sm2.Start("Pose", 0.0f));
    sm2.SetTwistBone(twistIdx[1], driver, 0.5f, {0.0f, 1.0f, 0.0f});
    std::vector<Transform> local2;
    CHECK(sm2.SamplePose(local2));
    const Quat tq = local2[static_cast<size_t>(twistIdx[1])].rotation;
    CHECK_NEAR(std::fabs(quatAngleY(tq)), 0.0, 1e-5);
    std::printf("M48 Phase4b twist bones: 3 shares monotonic between bind and driver, swing zero-twist ok\n");
}

void TestPhase4bBehaviorGraph()
{
    using namespace openck;
    using namespace openck::anim;
    const std::string agx =
        "<root><Name>Test\\Graph.agx</Name>"
        "<node><node_type>NT_STATE_MACHINE_EMBEDDED</node_type><name>State Machine Embedded</name>"
        "<property_sheet><row><prop><type>2</type><value>State Machine Name</value></prop>"
        "<prop><type>2</type><value>Test_SM</value></prop></row></property_sheet>"
        "<graph><node><node_type>NT_ANIMATION_NODE</node_type><name>Anim</name>"
        "<property_sheet><row><prop><type>2</type><value>TagName</value></prop>"
        "<prop><type>2</type><value>WalkForward</value></prop></row>"
        "<row><prop><type>2</type><value>Speed Multiplier</value></prop>"
        "<prop><type>1</type><value>1.5</value></prop></row>"
        "<row><prop><type>2</type><value>Send Event On End</value></prop>"
        "<prop><type>2</type><value>WalkDone</value></prop></row></property_sheet>"
        "</node></graph>"
        "<input><name></name><id>1</id><idx>0</idx><link><node>2</node><output>0</output>"
        "<property_sheet>"
        "<row><prop><type>2</type><value>Event</value></prop><prop><type>2</type><value>GoWalk</value></prop></row>"
        "<row><prop><type>2</type><value>Blend Time</value></prop><prop><type>1</type><value>0.35</value></prop></row>"
        "<row><prop><type>2</type><value>Allow Self Transition</value></prop><prop><type>3</type><value>False</value></prop></row>"
        "<row><prop><type>2</type><value>Transition Type</value></prop><prop><type>2</type><value>Smooth</value></prop></row>"
        "</property_sheet></link></input></node></root>";
    StarfieldAgxInfo info;
    std::string error;
    CHECK(ParseStarfieldAgx(reinterpret_cast<const uint8_t *>(agx.data()), agx.size(), info, &error));
    CHECK(info.stateMachines.size() == 1u && info.stateMachines[0] == "Test_SM");
    CHECK(info.states.size() == 1u && info.states[0].name == "WalkForward");
    if (info.states.size() == 1u) {
        CHECK_NEAR(info.states[0].speedMultiplier, 1.5, 1e-4);
        CHECK(info.states[0].sendEventOnEnd == "WalkDone");
    }
    CHECK(info.transitions.size() == 1u);
    if (info.transitions.size() == 1u) {
        CHECK(info.transitions[0].fromNode == "2");
        CHECK(info.transitions[0].eventName == "GoWalk");
        CHECK_NEAR(info.transitions[0].blendTime, 0.35, 1e-4);
        CHECK(!info.transitions[0].allowSelfTransition);
        CHECK(info.transitions[0].transitionType == "Smooth");
    }

    // Live retail Starfield ladder.agx probe (transition events + blend times + animation states).
    const std::filesystem::path liveAgx =
        "F:/XboxGames/Starfield/Content/Data/meshes/animtextdata/tables/graphs/ladder.agx";
    if (std::filesystem::is_regular_file(liveAgx)) {
        std::ifstream in(liveAgx, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        StarfieldAgxInfo live;
        std::string liveErr;
        CHECK(ParseStarfieldAgx(bytes.data(), bytes.size(), live, &liveErr));
        bool sawExit = false, sawEnterUp = false, sawSmooth = false, sawLadderSm = false;
        for (const StarfieldAgxTransition &tr : live.transitions) {
            if (tr.eventName == "LadderExit" && std::fabs(tr.blendTime - 0.1f) < 1e-4f)
                sawExit = true;
            if (tr.eventName == "LadderEnterClimbUp" && std::fabs(tr.blendTime - 0.3f) < 1e-4f)
                sawEnterUp = true;
            if (tr.transitionType == "Smooth")
                sawSmooth = true;
        }
        for (const std::string &smName : live.stateMachines) {
            if (smName == "Ladder_SM")
                sawLadderSm = true;
        }
        CHECK(live.transitions.size() >= 20u);
        CHECK(live.states.size() >= 5u);
        CHECK(sawExit && sawEnterUp && sawSmooth && sawLadderSm);
        std::printf("M48 live Starfield ladder.agx: nodes=%zu states=%zu transitions=%zu events=%zu sm=%zu\n",
                    live.nodes.size(), live.states.size(), live.transitions.size(), live.events.size(),
                    live.stateMachines.size());
    } else {
        std::printf("M48 live Starfield ladder.agx skipped (not installed)\n");
    }

    // AnimStateMachine event-driven transition uses the authored blend duration.
    Skeleton skel = MakeHumanoidSkeleton();
    auto makeClip = [&](const char *name, float dx) {
        AnimationClip c;
        c.name = name;
        c.loop = true;
        c.duration = 1.0f;
        BoneTrack t;
        t.boneIndex = 0;
        const Transform &bind = skel.bones[0].localBindPose;
        t.translation.push_back({0.0f, {bind.translation.x + dx, bind.translation.y, bind.translation.z}});
        t.translation.push_back({1.0f, {bind.translation.x + dx, bind.translation.y, bind.translation.z}});
        c.tracks.push_back(std::move(t));
        return c;
    };
    AnimStateMachine sm(skel, 0.2f);
    sm.SetClip(AnimStateMachine::Idle, makeClip("idle", 0.0f));
    sm.SetClip(AnimStateMachine::Walk, makeClip("walk", 1.0f));
    CHECK(sm.Start(AnimStateMachine::Idle, 0.0f));
    AnimTransition tr;
    tr.fromState = AnimStateMachine::Idle;
    tr.toState = AnimStateMachine::Walk;
    tr.eventName = "GoWalk";
    tr.blendDuration = 0.8f;
    sm.AddTransition(tr);
    CHECK(sm.TransitionCount() == 1u);
    CHECK(sm.TriggerEvent("GoWalk"));
    CHECK(sm.CurrentState() == AnimStateMachine::Walk);
    CHECK(sm.IsCrossFading());
    AnimParameters p;
    p.speed = 1.0f; // stay in Walk while measuring the cross-fade
    sm.Update(0.4f, p);
    CHECK(sm.IsCrossFading());
    CHECK_NEAR(sm.CrossFadeAlpha(), 0.5, 0.06);
    sm.Update(0.45f, p);
    CHECK(!sm.IsCrossFading());
    // Self transitions are rejected unless allowed.
    AnimTransition selfTr;
    selfTr.fromState = AnimStateMachine::Walk;
    selfTr.toState = AnimStateMachine::Walk;
    selfTr.eventName = "Restart";
    selfTr.blendDuration = 0.0f;
    selfTr.allowSelfTransition = false;
    sm.AddTransition(selfTr);
    CHECK(!sm.TriggerEvent("Restart"));
    selfTr.allowSelfTransition = true;
    sm.AddTransition(selfTr);
    sm.Update(0.3f, p);
    CHECK(sm.StateTime() > 0.2f);
    CHECK(sm.TriggerEvent("Restart"));
    CHECK_NEAR(sm.StateTime(), 0.0, 1e-6);
    // Non-event transition entry overrides the hardcoded Walk -> Idle blend duration.
    AnimTransition blendTr;
    blendTr.fromState = AnimStateMachine::Walk;
    blendTr.toState = AnimStateMachine::Idle;
    blendTr.eventName = "";
    blendTr.blendDuration = 0.6f;
    sm.AddTransition(blendTr);
    p.speed = 0.0f;
    sm.Update(0.016f, p);
    CHECK(sm.CurrentState() == AnimStateMachine::Idle);
    CHECK(sm.IsCrossFading());
    sm.Update(0.3f, p);
    CHECK(sm.IsCrossFading());
    CHECK_NEAR(sm.CrossFadeAlpha(), 0.5, 0.08);
    sm.Update(0.35f, p);
    CHECK(!sm.IsCrossFading());
    std::printf("M48 Phase4b behavior graph: agx XML transitions/events/blend durations -> state machine ok\n");
}

Bytes BuildSyntheticBehaviorPackfile()
{
    // Real Skyrim SE layout: 64-bit little-endian packfile, section tags at header +0.
    Bytes cn;
    auto addClassName = [&](const char *name) -> uint32_t {
        const uint32_t off = static_cast<uint32_t>(cn.b.size());
        cn.Str(name);
        cn.U8(0);
        return off;
    };
    const uint32_t cnGraph = addClassName("hkbBehaviorGraph");
    const uint32_t cnGraphData = addClassName("hkbBehaviorGraphData");
    const uint32_t cnStringData = addClassName("hkbBehaviorGraphStringData");
    const uint32_t cnStateMachine = addClassName("hkbStateMachine");
    const uint32_t cnStateInfo = addClassName("hkbStateMachineStateInfo");
    const uint32_t cnTransArray = addClassName("hkbStateMachineTransitionInfoArray");
    const uint32_t cnEffect = addClassName("hkbBlendingTransitionEffect");
    const uint32_t cnClip = addClassName("hkbClipGenerator");
    while (cn.b.size() % 16u != 0u) cn.U8(0);

    const uint32_t graphRel = 0x000, smRel = 0x100, stateARel = 0x230, stateBRel = 0x2c0;
    const uint32_t clipARel = 0x350, clipBRel = 0x450, transARel = 0x550, transDataRel = 0x590;
    const uint32_t effectARel = 0x5d8, wildArrRel = 0x658, wildDataRel = 0x698, effectWRel = 0x6e0;
    const uint32_t statesDataRel = 0x760, stringDataRel = 0x770, evtDataRel = 0x870, varDataRel = 0x880;
    std::vector<uint8_t> data(0x890u, 0u);
    std::vector<std::pair<uint32_t, uint32_t>> gfix;
    auto addFix = [&](uint32_t src, uint32_t dst) { gfix.emplace_back(src, dst); };
    auto putU32At = [&](uint32_t off, uint32_t v) {
        data[off + 0] = uint8_t(v & 0xffu); data[off + 1] = uint8_t((v >> 8) & 0xffu);
        data[off + 2] = uint8_t((v >> 16) & 0xffu); data[off + 3] = uint8_t((v >> 24) & 0xffu);
    };
    auto putF32At = [&](uint32_t off, float v) {
        uint32_t bits = 0; std::memcpy(&bits, &v, 4); putU32At(off, bits);
    };
    auto addString = [&](const char *s) -> uint32_t {
        const uint32_t off = static_cast<uint32_t>(data.size());
        data.insert(data.end(), s, s + std::strlen(s) + 1u);
        return off;
    };
    const uint32_t strGraph = addString("TestGraph"), strSm = addString("TestSM");
    const uint32_t strStateA = addString("StateA"), strStateB = addString("StateB");
    const uint32_t strClipA = addString("ClipA"), strAnimA = addString("Animations\\A.hkx");
    const uint32_t strClipB = addString("ClipB"), strAnimB = addString("Animations\\B.hkx");
    const uint32_t strEventA = addString("EventA"), strEventB = addString("EventB"), strVarA = addString("VarA");
    data.resize((data.size() + 15u) & ~size_t(15u), 0u);
    const uint32_t graphDataRel = static_cast<uint32_t>(data.size());
    data.resize(graphDataRel + 0x80u, 0u);
    addFix(graphDataRel + 0x78u, stringDataRel);

    // hkbBehaviorGraph: name @0x38, rootGenerator @0x80, data @0x88.
    addFix(graphRel + 0x38u, strGraph); addFix(graphRel + 0x80u, smRel); addFix(graphRel + 0x88u, graphDataRel);
    // hkbStateMachine: name @0x38, startStateId @0x68, states array @0x90, wildcardTransitions @0xa0.
    addFix(smRel + 0x38u, strSm); putU32At(smRel + 0x68u, 1u);
    addFix(smRel + 0x90u, statesDataRel); putU32At(smRel + 0x98u, 2u); putU32At(smRel + 0x9cu, 0x80000002u);
    addFix(smRel + 0xa0u, wildArrRel);
    // StateInfos: transitions @0x50, generator @0x58, name @0x60, stateId @0x68.
    addFix(stateARel + 0x50u, transARel); addFix(stateARel + 0x58u, clipARel); addFix(stateARel + 0x60u, strStateA);
    putU32At(stateARel + 0x68u, 1u); putF32At(stateARel + 0x6cu, 1.0f);
    addFix(stateBRel + 0x58u, clipBRel); addFix(stateBRel + 0x60u, strStateB);
    putU32At(stateBRel + 0x68u, 2u); putF32At(stateBRel + 0x6cu, 1.0f);
    // Clips: name @0x38, animationName @0x48, playbackSpeed @0x64, mode @0x72.
    addFix(clipARel + 0x38u, strClipA); addFix(clipARel + 0x48u, strAnimA);
    putF32At(clipARel + 0x64u, 0.75f); data[clipARel + 0x72u] = 1u;
    addFix(clipBRel + 0x38u, strClipB); addFix(clipBRel + 0x48u, strAnimB);
    putF32At(clipBRel + 0x64u, 1.25f); data[clipBRel + 0x72u] = 3u;
    // Transition array object: hkArray header @0x10 (ptr, count @0x18).
    addFix(transARel + 0x10u, transDataRel); putU32At(transARel + 0x18u, 1u); putU32At(transARel + 0x1cu, 0x80000001u);
    addFix(transDataRel + 0x20u, effectARel); putU32At(transDataRel + 0x30u, 1u); putU32At(transDataRel + 0x34u, 2u);
    putU32At(transDataRel + 0x40u, 3u); putU32At(transDataRel + 0x44u, 1u << 9u);
    putF32At(effectARel + 0x50u, 0.35f);
    addFix(wildArrRel + 0x10u, wildDataRel); putU32At(wildArrRel + 0x18u, 1u); putU32At(wildArrRel + 0x1cu, 0x80000001u);
    addFix(wildDataRel + 0x20u, effectWRel); putU32At(wildDataRel + 0x30u, 0u); putU32At(wildDataRel + 0x34u, 1u);
    putU32At(wildDataRel + 0x40u, 1u); putU32At(wildDataRel + 0x44u, 0u);
    putF32At(effectWRel + 0x50u, 0.5f);
    addFix(statesDataRel + 0u, stateARel); addFix(statesDataRel + 8u, stateBRel);
    // String data: eventNames @0x10 (2), variableNames @0x30 (1).
    addFix(stringDataRel + 0x10u, evtDataRel); putU32At(stringDataRel + 0x18u, 2u); putU32At(stringDataRel + 0x1cu, 0x80000002u);
    addFix(stringDataRel + 0x30u, varDataRel); putU32At(stringDataRel + 0x38u, 1u); putU32At(stringDataRel + 0x3cu, 0x80000001u);
    addFix(evtDataRel + 0u, strEventA); addFix(evtDataRel + 8u, strEventB);
    addFix(varDataRel + 0u, strVarA);

    struct ObjSpec { uint32_t rel; uint32_t classNameOff; };
    const ObjSpec objects[] = {{graphRel, cnGraph}, {smRel, cnStateMachine}, {stateARel, cnStateInfo},
                               {stateBRel, cnStateInfo}, {clipARel, cnClip}, {clipBRel, cnClip},
                               {transARel, cnTransArray}, {effectARel, cnEffect}, {wildArrRel, cnTransArray},
                               {effectWRel, cnEffect}, {stringDataRel, cnStringData}, {graphDataRel, cnGraphData}};
    std::vector<uint8_t> ds = data;
    while (ds.size() % 16u != 0u) ds.push_back(0u);
    const uint32_t localOff = static_cast<uint32_t>(ds.size());
    ds.insert(ds.end(), {0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0}); // empty local fixup table terminator
    const uint32_t globalOff = static_cast<uint32_t>(ds.size());
    auto appendBe32To = [](std::vector<uint8_t> &v, uint32_t x) {
        v.push_back(uint8_t(x & 0xffu)); v.push_back(uint8_t((x >> 8) & 0xffu));
        v.push_back(uint8_t((x >> 16) & 0xffu)); v.push_back(uint8_t((x >> 24) & 0xffu));
    };
    for (const auto &[src, dst] : gfix) { appendBe32To(ds, src); appendBe32To(ds, 2u); appendBe32To(ds, dst); }
    appendBe32To(ds, 0xffffffffu); appendBe32To(ds, 0u); appendBe32To(ds, 0u);
    const uint32_t virtualOff = static_cast<uint32_t>(ds.size());
    for (const ObjSpec &o : objects) { appendBe32To(ds, o.rel); appendBe32To(ds, 2u); appendBe32To(ds, o.classNameOff); }
    appendBe32To(ds, 0xffffffffu); appendBe32To(ds, 0u); appendBe32To(ds, 0u);
    const uint32_t exportsOff = static_cast<uint32_t>(ds.size());
    const uint32_t endOff = exportsOff;

    Bytes file;
    file.Zeros(0x40u + 3u * 0x30u);
    auto putAt = [&](size_t off, uint32_t v) {
        file.b[off] = uint8_t(v & 0xffu); file.b[off + 1] = uint8_t((v >> 8) & 0xffu);
        file.b[off + 2] = uint8_t((v >> 16) & 0xffu); file.b[off + 3] = uint8_t((v >> 24) & 0xffu);
    };
    putAt(0x00u, 0x57E0E057u); putAt(0x04u, 0x10C0C010u); putAt(0x0cu, 8u);
    file.b[0x10u] = 8u; file.b[0x11u] = 1u; file.b[0x12u] = 0u; file.b[0x13u] = 1u;
    putAt(0x14u, 3u); putAt(0x18u, 2u); putAt(0x20u, 0u); putAt(0x24u, 0u);
    std::memcpy(file.b.data() + 0x28u, "hk_2010.2.0-r1", 14u);
    const uint32_t cnStart = static_cast<uint32_t>(file.b.size());
    file.Append(cn);
    const uint32_t cnEnd = static_cast<uint32_t>(file.b.size());
    const uint32_t tyStart = cnEnd;
    const uint32_t dataStart = tyStart;
    file.Append(Bytes{ds});
    auto writeSec = [&](size_t idx, const char *name, uint32_t absStart, uint32_t l, uint32_t g, uint32_t v,
                        uint32_t e, uint32_t end) {
        const size_t base = 0x40u + idx * 0x30u;
        std::memcpy(file.b.data() + base, name, std::strlen(name));
        putAt(base + 0x14u, absStart); putAt(base + 0x18u, l); putAt(base + 0x1cu, g);
        putAt(base + 0x20u, v); putAt(base + 0x24u, e); putAt(base + 0x28u, e); putAt(base + 0x2cu, end);
    };
    writeSec(0, "__classnames__", cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart);
    writeSec(1, "__types__", tyStart, 0, 0, 0, 0, 0);
    writeSec(2, "__data__", dataStart, localOff, globalOff, virtualOff, exportsOff, endOff);
    return file;
}

void TestPhase4cBehaviorHkx()
{
    using namespace openck;
    using namespace openck::anim;
    {
        const Bytes synth = BuildSyntheticBehaviorPackfile();
        HkxBehaviorGraph graph;
        std::string error;
        CHECK(HkxReader::ParseBehaviorGraph(synth.b.data(), synth.b.size(), graph, &error));
        CHECK(error.empty());
        CHECK(graph.stateMachineName == "TestSM");
        CHECK(graph.startStateId == 1);
        CHECK(graph.states.size() == 2u);
        if (graph.states.size() == 2u) {
            CHECK(graph.states[0].stateId == 1);
            CHECK(graph.states[0].stateName == "StateA");
            CHECK(graph.states[0].animationName == "Animations\\A.hkx");
            CHECK(graph.states[1].stateId == 2);
            CHECK(graph.states[1].stateName == "StateB");
            CHECK(graph.states[1].animationName == "Animations\\B.hkx");
        }
        CHECK(graph.eventNames.size() == 2u && graph.eventNames[0] == "EventA" && graph.eventNames[1] == "EventB");
        CHECK(graph.variableNames.size() == 1u && graph.variableNames[0] == "VarA");
        CHECK(graph.clips.size() == 2u);
        if (graph.clips.size() == 2u) {
            CHECK(graph.clips[0].name == "ClipA" && graph.clips[0].animationName == "Animations\\A.hkx");
            CHECK_NEAR(graph.clips[0].playbackSpeed, 0.75, 1e-4);
            CHECK(graph.clips[0].mode == 1u);
            CHECK(graph.clips[1].name == "ClipB" && graph.clips[1].animationName == "Animations\\B.hkx");
            CHECK_NEAR(graph.clips[1].playbackSpeed, 1.25, 1e-4);
            CHECK(graph.clips[1].mode == 3u);
        }
        CHECK(graph.transitions.size() == 2u);
        bool sawStateTransition = false, sawWildcard = false;
        for (const HkxBehaviorTransition &tr : graph.transitions) {
            if (tr.fromStateId == 1 && tr.toStateId == 2 && tr.eventId == 1) {
                sawStateTransition = true;
                CHECK_NEAR(tr.blendDuration, 0.35, 1e-4);
                CHECK(tr.priority == 3);
                CHECK((tr.flags & (1 << 9)) != 0);
                CHECK(tr.transitionClass == "hkbBlendingTransitionEffect");
            }
            if (tr.fromStateId == -1 && tr.toStateId == 1 && tr.eventId == 0) {
                sawWildcard = true;
                CHECK_NEAR(tr.blendDuration, 0.5, 1e-4);
            }
        }
        CHECK(sawStateTransition && sawWildcard);
        // Apply to runtime state machine: EventB blends StateA -> StateB using the 0.35s duration.
        Skeleton skel = MakeHumanoidSkeleton();
        AnimStateMachine sm(skel, 0.2f);
        AnimationClip clipA; clipA.name = "StateA"; clipA.duration = 1.0f;
        AnimationClip clipB; clipB.name = "StateB"; clipB.duration = 1.0f;
        sm.SetClip("StateA", clipA); sm.SetClip("StateB", clipB);
        CHECK(ApplyHkxBehaviorGraph(graph, sm) == 2u);
        CHECK(sm.Start("StateA", 0.0f));
        CHECK(sm.TriggerEvent("EventB"));
        CHECK(sm.CurrentState() == "StateB");
        CHECK(sm.IsCrossFading());
        AnimParameters params;
        sm.Update(0.175f, params);
        CHECK(sm.IsCrossFading());
        CHECK_NEAR(sm.CrossFadeAlpha(), 0.5, 0.08);
        sm.Update(0.18f, params);
        CHECK(!sm.IsCrossFading());
        std::printf("M48 Phase4c synthetic HKX behavior: 2 states, 2 events, 2 transitions (0.35s/0.5s) ok\n");
    }

    // Real retail Skyrim SE behavior packfiles extracted from Skyrim - Animations.bsa.
    const std::filesystem::path bsaPath =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Animations.bsa";
    if (std::filesystem::is_regular_file(bsaPath)) {
        BsaReader bsa;
        std::string bsaErr;
        CHECK(bsa.LoadFile(bsaPath.u8string(), &bsaErr));
        std::vector<uint8_t> staggerBytes, bashBytes;
        CHECK(bsa.Extract("meshes/actors/character/behaviors/staggerbehavior.hkx", staggerBytes, &bsaErr));
        CHECK(bsa.Extract("meshes/actors/character/behaviors/bashbehavior.hkx", bashBytes, &bsaErr));
        HkxBehaviorGraph stagger;
        std::string err;
        CHECK(HkxReader::ParseBehaviorGraph(staggerBytes.data(), staggerBytes.size(), stagger, &err));
        CHECK(err.empty());
        CHECK(stagger.stateMachineName == "StaggerBehaviorRoot");
        CHECK(stagger.startStateId == 7);
        CHECK(stagger.states.size() == 2u);
        if (stagger.states.size() == 2u) {
            CHECK(stagger.states[0].stateId == 4 && stagger.states[0].stateName == "WardBreak");
            CHECK(stagger.states[1].stateId == 7 && stagger.states[1].stateName == "Stagger_State");
            CHECK(stagger.states[1].enterEventIds.size() == 1u && stagger.states[1].enterEventIds[0] == 5);
            CHECK(stagger.states[1].exitEventIds.size() == 1u && stagger.states[1].exitEventIds[0] == 6);
        }
        CHECK(stagger.eventNames.size() == 9u);
        if (stagger.eventNames.size() == 9u) {
            CHECK(stagger.eventNames[4] == "WardBreak");
            CHECK(stagger.eventNames[5] == "HeadTrackingOff");
            CHECK(stagger.eventNames[6] == "HeadTrackingOn");
        }
        CHECK(stagger.variableNames.size() == 9u);
        CHECK(stagger.variableNames.size() >= 2u && stagger.variableNames[0] == "staggerMagnitude" &&
              stagger.variableNames[1] == "IsStaggering");
        CHECK(stagger.clips.size() == 26u);
        bool sawStaggerClip = false;
        for (const HkxBehaviorClip &clip : stagger.clips) {
            if (clip.animationName == "Animations\\1HM_StaggerBackSmallest.hkx" && clip.name == "1HM_StaggerBackSmallest") {
                sawStaggerClip = true;
                CHECK_NEAR(clip.playbackSpeed, 1.0, 1e-4);
                CHECK(clip.mode == 0u);
            }
        }
        CHECK(sawStaggerClip);
        CHECK(stagger.transitions.empty());

        HkxBehaviorGraph bash;
        err.clear();
        CHECK(HkxReader::ParseBehaviorGraph(bashBytes.data(), bashBytes.size(), bash, &err));
        CHECK(err.empty());
        CHECK(bash.stateMachineName == "BashBehavior");
        CHECK(bash.startStateId == 0);
        CHECK(!bash.stateMachines.empty());
        CHECK(bash.stateMachines[0].stateIndexes.size() == 3u);
        if (bash.stateMachines[0].stateIndexes.size() == 3u) {
            const HkxBehaviorStateRef &bs0 = bash.states[bash.stateMachines[0].stateIndexes[0]];
            const HkxBehaviorStateRef &bs1 = bash.states[bash.stateMachines[0].stateIndexes[1]];
            const HkxBehaviorStateRef &bs2 = bash.states[bash.stateMachines[0].stateIndexes[2]];
            CHECK(bs0.stateId == 0 && bs0.stateName == "Bash_State");
            CHECK(bs1.stateId == 2 && bs1.stateName == "BashPower_State");
            CHECK(bs2.stateId == 1 && bs2.stateName == "BlockBashIntro_State");
        }
        CHECK(bash.eventNames.size() == 21u);
        if (bash.eventNames.size() >= 21u) {
            CHECK(bash.eventNames[0] == "bashPowerStart");
            CHECK(bash.eventNames[2] == "bashRelease");
            CHECK(bash.eventNames[15] == "attackPowerStartLeftHand");
        }
        CHECK(bash.variableNames.size() == 6u);
        CHECK(bash.clips.size() == 25u);
        CHECK(bash.transitions.size() >= 4u);
        bool sawBashRelease = false, sawBashPower = false, sawAttackPower = false;
        size_t bashRootTransitions = 0;
        for (const HkxBehaviorTransition &tr : bash.transitions) {
            if (tr.machineIndex != 0)
                continue;
            ++bashRootTransitions;
            if (tr.fromStateId == 0 && tr.toStateId == 2 && tr.eventId == 0) {
                CHECK_NEAR(tr.blendDuration, 0.1, 1e-4);
                sawBashPower = true;
            }
            if (tr.fromStateId == 1 && tr.toStateId == 0 && tr.eventId == 2) {
                CHECK_NEAR(tr.blendDuration, 0.0, 1e-5);
                sawBashRelease = true;
            }
            if (tr.fromStateId == 1 && tr.toStateId == 2 && tr.eventId == 15) {
                CHECK_NEAR(tr.blendDuration, 0.1, 1e-4);
                sawAttackPower = true;
            }
        }
        CHECK(bashRootTransitions == 4u);
        CHECK(sawBashPower && sawBashRelease && sawAttackPower);
        std::printf("M48 live Skyrim HKX behavior: stagger states=%zu events=%zu vars=%zu clips=%zu trans=%zu; "
                    "bash states=%zu events=%zu trans=%zu\n",
                    stagger.states.size(), stagger.eventNames.size(), stagger.variableNames.size(),
                    stagger.clips.size(), stagger.transitions.size(), bash.states.size(), bash.eventNames.size(),
                    bash.transitions.size());
    } else {
        std::printf("M48 live Skyrim HKX behavior skipped (Skyrim - Animations.bsa not installed)\n");
    }
}

Bytes BuildSyntheticExtendedBehaviorPackfile()
{
    struct SynthBuilder {
        Bytes cn;
        std::vector<uint8_t> data;
        struct ObjSpec { uint32_t rel; uint32_t cnOff; };
        std::vector<ObjSpec> objects;
        std::vector<std::pair<uint32_t, uint32_t>> gfix;
        uint32_t addClassName(const char *name) {
            const uint32_t off = static_cast<uint32_t>(cn.b.size());
            const size_t len = std::strlen(name);
            for (size_t i = 0; i < len; ++i) cn.b.push_back(static_cast<uint8_t>(name[i]));
            cn.b.push_back(0);
            return off;
        }
        uint32_t addRaw(size_t bytes) {
            while (data.size() % 8u != 0u) data.push_back(0u);
            const uint32_t rel = static_cast<uint32_t>(data.size());
            data.resize(data.size() + bytes, 0u);
            return rel;
        }
        uint32_t addString(const char *s) {
            const uint32_t rel = addRaw(std::strlen(s) + 1u);
            std::memcpy(data.data() + rel, s, std::strlen(s) + 1u);
            return rel;
        }
        uint32_t addObject(size_t bytes, uint32_t cnOff) {
            const uint32_t rel = addRaw(bytes);
            objects.push_back({rel, cnOff});
            return rel;
        }
        void putU32(uint32_t rel, uint32_t off, uint32_t v) {
            data[rel + off + 0] = uint8_t(v & 0xffu); data[rel + off + 1] = uint8_t((v >> 8) & 0xffu);
            data[rel + off + 2] = uint8_t((v >> 16) & 0xffu); data[rel + off + 3] = uint8_t((v >> 24) & 0xffu);
        }
        void putF32(uint32_t rel, uint32_t off, float v) {
            uint32_t bits = 0; std::memcpy(&bits, &v, 4); putU32(rel, off, bits);
        }
        void fix(uint32_t src, uint32_t dst) { gfix.emplace_back(src, dst); }
        Bytes finish() {
            while (cn.b.size() % 16u != 0u) cn.b.push_back(0u);
            std::vector<uint8_t> ds = data;
            while (ds.size() % 16u != 0u) ds.push_back(0u);
            const uint32_t localOff = static_cast<uint32_t>(ds.size());
            ds.insert(ds.end(), {0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0});
            const uint32_t globalOff = static_cast<uint32_t>(ds.size());
            auto appendU32 = [](std::vector<uint8_t> &v, uint32_t x) {
                v.push_back(uint8_t(x & 0xffu)); v.push_back(uint8_t((x >> 8) & 0xffu));
                v.push_back(uint8_t((x >> 16) & 0xffu)); v.push_back(uint8_t((x >> 24) & 0xffu));
            };
            for (const auto &[src, dst] : gfix) {
                appendU32(ds, src); appendU32(ds, 2u); appendU32(ds, dst);
            }
            appendU32(ds, 0xffffffffu); appendU32(ds, 0u); appendU32(ds, 0u);
            const uint32_t virtualOff = static_cast<uint32_t>(ds.size());
            for (const ObjSpec &o : objects) {
                appendU32(ds, o.rel); appendU32(ds, 2u); appendU32(ds, o.cnOff);
            }
            appendU32(ds, 0xffffffffu); appendU32(ds, 0u); appendU32(ds, 0u);
            const uint32_t exportsOff = static_cast<uint32_t>(ds.size());
            const uint32_t endOff = exportsOff;
            Bytes file;
            file.Zeros(0x40u + 3u * 0x30u);
            auto putAt = [&](size_t off, uint32_t v) {
                file.b[off] = uint8_t(v & 0xffu); file.b[off + 1] = uint8_t((v >> 8) & 0xffu);
                file.b[off + 2] = uint8_t((v >> 16) & 0xffu); file.b[off + 3] = uint8_t((v >> 24) & 0xffu);
            };
            putAt(0x00u, 0x57E0E057u); putAt(0x04u, 0x10C0C010u); putAt(0x0cu, 8u);
            file.b[0x10u] = 8u; file.b[0x11u] = 1u; file.b[0x12u] = 0u; file.b[0x13u] = 1u;
            putAt(0x14u, 3u); putAt(0x18u, 2u); putAt(0x20u, 0u); putAt(0x24u, 0u);
            std::memcpy(file.b.data() + 0x28u, "hk_2010.2.0-r1", 14u);
            const uint32_t cnStart = static_cast<uint32_t>(file.b.size());
            file.Append(cn);
            const uint32_t cnEnd = static_cast<uint32_t>(file.b.size());
            const uint32_t tyStart = cnEnd;
            const uint32_t dataStart = tyStart;
            file.Append(Bytes{ds});
            auto writeSec = [&](size_t idx, const char *name, uint32_t absStart, uint32_t l, uint32_t g,
                                uint32_t v, uint32_t e, uint32_t end) {
                const size_t base = 0x40u + idx * 0x30u;
                std::memcpy(file.b.data() + base, name, std::strlen(name));
                putAt(base + 0x14u, absStart); putAt(base + 0x18u, l); putAt(base + 0x1cu, g);
                putAt(base + 0x20u, v); putAt(base + 0x24u, e); putAt(base + 0x28u, e); putAt(base + 0x2cu, end);
            };
            writeSec(0, "__classnames__", cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart,
                     cnEnd - cnStart, cnEnd - cnStart);
            writeSec(1, "__types__", tyStart, 0, 0, 0, 0, 0);
            writeSec(2, "__data__", dataStart, localOff, globalOff, virtualOff, exportsOff, endOff);
            return file;
        }
    } b;

    const uint32_t cnGraph = b.addClassName("hkbBehaviorGraph");
    const uint32_t cnGraphData = b.addClassName("hkbBehaviorGraphData");
    const uint32_t cnStringData = b.addClassName("hkbBehaviorGraphStringData");
    const uint32_t cnStateMachine = b.addClassName("hkbStateMachine");
    const uint32_t cnStateInfo = b.addClassName("hkbStateMachineStateInfo");
    const uint32_t cnTransArray = b.addClassName("hkbStateMachineTransitionInfoArray");
    const uint32_t cnEffect = b.addClassName("hkbBlendingTransitionEffect");
    const uint32_t cnClip = b.addClassName("hkbClipGenerator");
    const uint32_t cnBlender = b.addClassName("hkbBlenderGenerator");
    const uint32_t cnBlenderChild = b.addClassName("hkbBlenderGeneratorChild");
    const uint32_t cnModifierGen = b.addClassName("hkbModifierGenerator");
    const uint32_t cnManualSelector = b.addClassName("hkbManualSelectorGenerator");
    const uint32_t cnBehaviorRef = b.addClassName("hkbBehaviorReferenceGenerator");
    const uint32_t cnModifierList = b.addClassName("hkbModifierList");

    const uint32_t strGraph = b.addString("ExtGraph");
    const uint32_t strSm = b.addString("ExtSM");
    const uint32_t strNestedSm = b.addString("NestedSM");
    const uint32_t strBlendState = b.addString("BlendState");
    const uint32_t strNestedState = b.addString("NestedState");
    const uint32_t strCycleState = b.addString("CycleState");
    const uint32_t strDepthState = b.addString("DepthState");
    const uint32_t strNested1 = b.addString("N1");
    const uint32_t strNested2 = b.addString("N2");
    const uint32_t strBlendGen = b.addString("BlendGen");
    const uint32_t strModGen = b.addString("ModGen");
    const uint32_t strSelGen = b.addString("SelGen");
    const uint32_t strRefGen = b.addString("RefGen");
    const uint32_t strSubBehavior = b.addString("Behaviors\\Sub.hkx");
    const uint32_t strClipA = b.addString("ClipA");
    const uint32_t strAnimA = b.addString("Animations\\A.hkx");
    const uint32_t strClipB = b.addString("ClipB");
    const uint32_t strAnimB = b.addString("Animations\\B.hkx");
    const uint32_t strClipC = b.addString("ClipC");
    const uint32_t strAnimC = b.addString("Animations\\C.hkx");
    const uint32_t strClipD = b.addString("ClipD");
    const uint32_t strAnimD = b.addString("Animations\\D.hkx");
    const uint32_t strClipE = b.addString("ClipE");
    const uint32_t strAnimE = b.addString("Animations\\E.hkx");
    const uint32_t strEvent0 = b.addString("GoNested");
    const uint32_t strEvent1 = b.addString("Next");
    const uint32_t strClipNested1 = b.addString("NestedClip1");
    const uint32_t strClipNested2 = b.addString("NestedClip2");

    const uint32_t graph = b.addObject(0x90u, cnGraph);
    const uint32_t graphData = b.addObject(0x80u, cnGraphData);
    const uint32_t stringData = b.addObject(0x40u, cnStringData);
    const uint32_t eventData = b.addRaw(2u * 8u);
    const uint32_t rootSm = b.addObject(0xa8u, cnStateMachine);
    const uint32_t rootStateData = b.addRaw(4u * 8u);
    const uint32_t stateBlend = b.addObject(0x80u, cnStateInfo);
    const uint32_t stateNested = b.addObject(0x80u, cnStateInfo);
    const uint32_t stateCycle = b.addObject(0x80u, cnStateInfo);
    const uint32_t stateDepth = b.addObject(0x80u, cnStateInfo);
    const uint32_t rootTrans = b.addObject(0x20u, cnTransArray);
    const uint32_t rootTransData = b.addRaw(0x48u);
    const uint32_t rootEffect = b.addObject(0x60u, cnEffect);
    const uint32_t blendGen = b.addObject(0x70u, cnBlender);
    const uint32_t blendChildrenData = b.addRaw(3u * 8u);
    const uint32_t child0 = b.addObject(0x50u, cnBlenderChild);
    const uint32_t child1 = b.addObject(0x50u, cnBlenderChild);
    const uint32_t child2 = b.addObject(0x50u, cnBlenderChild);
    const uint32_t clipA = b.addObject(0x80u, cnClip);
    const uint32_t modGen = b.addObject(0x58u, cnModifierGen);
    const uint32_t modifierList = b.addObject(0x20u, cnModifierList);
    const uint32_t clipB = b.addObject(0x80u, cnClip);
    const uint32_t clipC = b.addObject(0x80u, cnClip);
    const uint32_t selectorGen = b.addObject(0x60u, cnManualSelector);
    const uint32_t selectorData = b.addRaw(2u * 8u);
    const uint32_t behaviorRef = b.addObject(0x50u, cnBehaviorRef);
    const uint32_t nestedSm = b.addObject(0xa8u, cnStateMachine);
    const uint32_t nestedStateData = b.addRaw(2u * 8u);
    const uint32_t nestedState1 = b.addObject(0x80u, cnStateInfo);
    const uint32_t nestedState2 = b.addObject(0x80u, cnStateInfo);
    const uint32_t nestedTrans = b.addObject(0x20u, cnTransArray);
    const uint32_t nestedTransData = b.addRaw(0x48u);
    const uint32_t nestedEffect = b.addObject(0x60u, cnEffect);
    const uint32_t clipD = b.addObject(0x80u, cnClip);
    const uint32_t clipE = b.addObject(0x80u, cnClip);
    const uint32_t cycleGen = b.addObject(0x58u, cnModifierGen);
    std::vector<uint32_t> depthChain;
    for (int i = 0; i < 30; ++i) depthChain.push_back(b.addObject(0x58u, cnModifierGen));

    // Behavior graph + string tables.
    b.fix(graph + 0x38u, strGraph); b.fix(graph + 0x80u, rootSm); b.fix(graph + 0x88u, graphData);
    b.fix(graphData + 0x78u, stringData);
    b.fix(stringData + 0x10u, eventData); b.putU32(stringData, 0x18u, 2u); b.putU32(stringData, 0x1cu, 0x80000002u);
    b.fix(eventData + 0u, strEvent0); b.fix(eventData + 8u, strEvent1);

    // Clips.
    auto setupClip = [&](uint32_t clip, uint32_t name, uint32_t anim, float speed, uint8_t mode) {
        b.fix(clip + 0x38u, name); b.fix(clip + 0x48u, anim);
        b.putF32(clip, 0x64u, speed); b.data[clip + 0x72u] = mode;
    };
    setupClip(clipA, strClipA, strAnimA, 0.75f, 1u);
    setupClip(clipB, strClipB, strAnimB, 1.0f, 0u);
    setupClip(clipC, strClipC, strAnimC, 1.25f, 2u);
    setupClip(clipD, strClipNested1, strAnimD, 1.0f, 0u);
    setupClip(clipE, strClipNested2, strAnimE, 1.0f, 0u);

    // Blender generator + wrapped children with blend weights.
    b.fix(blendGen + 0x38u, strBlendGen);
    b.fix(blendGen + 0x60u, blendChildrenData); b.putU32(blendGen, 0x68u, 3u); b.putU32(blendGen, 0x6cu, 0x80000003u);
    b.fix(blendChildrenData + 0u, child0); b.fix(blendChildrenData + 8u, child1); b.fix(blendChildrenData + 16u, child2);
    b.fix(child0 + 0x30u, clipA); b.putF32(child0, 0x40u, 0.25f); b.putF32(child0, 0x44u, 1.0f);
    b.fix(child1 + 0x30u, modGen); b.putF32(child1, 0x40u, 0.75f); b.putF32(child1, 0x44u, 0.5f);
    b.fix(child2 + 0x30u, behaviorRef); b.putF32(child2, 0x40u, 0.5f); b.putF32(child2, 0x44u, 1.0f);

    // Modifier generator -> manual selector (selectedIndex=1 selects ClipC).
    b.fix(modGen + 0x38u, strModGen); b.fix(modGen + 0x48u, modifierList); b.fix(modGen + 0x50u, selectorGen);
    b.fix(selectorGen + 0x38u, strSelGen);
    b.fix(selectorGen + 0x48u, selectorData); b.putU32(selectorGen, 0x50u, 2u); b.putU32(selectorGen, 0x54u, 0x80000002u);
    b.putU32(selectorGen, 0x58u, 1u); b.putU32(selectorGen, 0x5cu, 0u);
    b.fix(selectorData + 0u, clipB); b.fix(selectorData + 8u, clipC);

    // Behavior reference generator (external sub-graph filename).
    b.fix(behaviorRef + 0x38u, strRefGen); b.fix(behaviorRef + 0x48u, strSubBehavior);

    // Root state machine: 4 states (blend, nested SM, cyclic generator, depth chain).
    b.fix(rootSm + 0x38u, strSm); b.putU32(rootSm, 0x68u, 1u);
    b.fix(rootSm + 0x90u, rootStateData); b.putU32(rootSm, 0x98u, 4u); b.putU32(rootSm, 0x9cu, 0x80000004u);
    b.fix(rootStateData + 0u, stateBlend); b.fix(rootStateData + 8u, stateNested);
    b.fix(rootStateData + 16u, stateCycle); b.fix(rootStateData + 24u, stateDepth);
    b.fix(stateBlend + 0x50u, rootTrans); b.fix(stateBlend + 0x58u, blendGen);
    b.fix(stateBlend + 0x60u, strBlendState); b.putU32(stateBlend, 0x68u, 1u);
    b.fix(stateNested + 0x58u, nestedSm); b.fix(stateNested + 0x60u, strNestedState);
    b.putU32(stateNested, 0x68u, 2u);
    b.fix(stateCycle + 0x58u, cycleGen); b.fix(stateCycle + 0x60u, strCycleState);
    b.putU32(stateCycle, 0x68u, 3u);
    b.fix(stateDepth + 0x58u, depthChain[0]); b.fix(stateDepth + 0x60u, strDepthState);
    b.putU32(stateDepth, 0x68u, 4u);
    b.fix(rootTrans + 0x10u, rootTransData); b.putU32(rootTrans, 0x18u, 1u); b.putU32(rootTrans, 0x1cu, 0x80000001u);
    b.fix(rootTransData + 0x20u, rootEffect); b.putU32(rootTransData, 0x30u, 0u);
    b.putU32(rootTransData, 0x34u, 2u); b.putU32(rootTransData, 0x40u, 1u); b.putU32(rootTransData, 0x44u, 1u << 9u);
    b.putF32(rootEffect, 0x50u, 0.4f);

    // Nested state machine: N1 -> N2 on event "Next".
    b.fix(nestedSm + 0x38u, strNestedSm); b.putU32(nestedSm, 0x68u, 0u);
    b.fix(nestedSm + 0x90u, nestedStateData); b.putU32(nestedSm, 0x98u, 2u); b.putU32(nestedSm, 0x9cu, 0x80000002u);
    b.fix(nestedStateData + 0u, nestedState1); b.fix(nestedStateData + 8u, nestedState2);
    b.fix(nestedState1 + 0x50u, nestedTrans); b.fix(nestedState1 + 0x58u, clipD);
    b.fix(nestedState1 + 0x60u, strNested1); b.putU32(nestedState1, 0x68u, 0u);
    b.fix(nestedState2 + 0x58u, clipE); b.fix(nestedState2 + 0x60u, strNested2); b.putU32(nestedState2, 0x68u, 1u);
    b.fix(nestedTrans + 0x10u, nestedTransData); b.putU32(nestedTrans, 0x18u, 1u); b.putU32(nestedTrans, 0x1cu, 0x80000001u);
    b.fix(nestedTransData + 0x20u, nestedEffect); b.putU32(nestedTransData, 0x30u, 1u);
    b.putU32(nestedTransData, 0x34u, 1u); b.putU32(nestedTransData, 0x40u, 0u); b.putU32(nestedTransData, 0x44u, 1u << 9u);
    b.putF32(nestedEffect, 0x50u, 0.2f);

    // Cyclic modifier generator (generator points back to itself).
    b.fix(cycleGen + 0x50u, cycleGen);

    // Deep modifier-generator chain (30 levels) to exercise the max recursion depth guard.
    for (size_t i = 0; i + 1u < depthChain.size(); ++i)
        b.fix(depthChain[i] + 0x50u, depthChain[i + 1u]);
    b.fix(depthChain.back() + 0x50u, clipA);

    return b.finish();
}

void TestPhase4dBehaviorGraphNodes()
{
    using namespace openck;
    using namespace openck::anim;
    {
        const Bytes synth = BuildSyntheticExtendedBehaviorPackfile();
        HkxBehaviorGraph graph;
        std::string error;
        CHECK(HkxReader::ParseBehaviorGraph(synth.b.data(), synth.b.size(), graph, &error));
        CHECK(error.empty());
        CHECK(graph.behaviorName == "ExtGraph");
        CHECK(graph.stateMachineName == "ExtSM");
        CHECK(graph.startStateId == 1);
        CHECK(graph.stateMachines.size() == 2u);
        CHECK(graph.states.size() == 6u);
        CHECK(graph.transitions.size() == 2u);
        if (graph.states.size() == 6u && graph.stateMachines.size() == 2u) {
            const HkxBehaviorStateRef &blendState = graph.states[graph.stateMachines[0].stateIndexes[0]];
            CHECK(blendState.stateName == "BlendState" && blendState.machineIndex == 0);
            CHECK(blendState.generatorClass == "hkbBlenderGenerator");
            CHECK(blendState.animationName == "Animations\\C.hkx"); // selectedIndex=1 + heaviest blend child
            const HkxBehaviorGeneratorNode &blendTree = blendState.generatorTree;
            CHECK(blendTree.name == "BlendGen" && blendTree.children.size() == 3u);
            if (blendTree.children.size() == 3u) {
                CHECK(blendTree.children[0].generatorClass == "hkbBlenderGeneratorChild");
                CHECK_NEAR(blendTree.children[0].blendWeight, 0.25, 1e-5);
                CHECK_NEAR(blendTree.children[0].worldFromModelWeight, 1.0, 1e-5);
                CHECK(blendTree.children[0].children.size() == 1u &&
                      blendTree.children[0].children[0].animationName == "Animations\\A.hkx");
                CHECK_NEAR(blendTree.children[1].blendWeight, 0.75, 1e-5);
                const HkxBehaviorGeneratorNode &modNode = blendTree.children[1].children[0];
                CHECK(modNode.generatorClass == "hkbModifierGenerator");
                CHECK(modNode.modifierClass == "hkbModifierList");
                CHECK(modNode.children.size() == 1u);
                if (modNode.children.size() == 1u) {
                    const HkxBehaviorGeneratorNode &sel = modNode.children[0];
                    CHECK(sel.generatorClass == "hkbManualSelectorGenerator");
                    CHECK(sel.selectedIndex == 1 && sel.currentIndex == 0);
                    CHECK(sel.children.size() == 2u);
                    if (sel.children.size() == 2u)
                        CHECK(sel.children[1].animationName == "Animations\\C.hkx");
                }
                const HkxBehaviorGeneratorNode &refNode = blendTree.children[2].children[0];
                CHECK(refNode.generatorClass == "hkbBehaviorReferenceGenerator");
                CHECK(refNode.behaviorFileName == "Behaviors\\Sub.hkx");
            }

            const HkxBehaviorStateRef &nestedState = graph.states[graph.stateMachines[0].stateIndexes[1]];
            CHECK(nestedState.stateName == "NestedState");
            CHECK(nestedState.generatorClass == "hkbStateMachine");
            CHECK(nestedState.generatorTree.stateMachineName == "NestedSM");
            CHECK(nestedState.generatorTree.stateMachineIndex == 1);
            CHECK(nestedState.generatorTree.startStateId == 0);
            CHECK(graph.stateMachines[1].name == "NestedSM");
            CHECK(graph.stateMachines[1].stateIndexes.size() == 2u);
            if (graph.stateMachines[1].stateIndexes.size() == 2u) {
                const HkxBehaviorStateRef &n1 = graph.states[graph.stateMachines[1].stateIndexes[0]];
                const HkxBehaviorStateRef &n2 = graph.states[graph.stateMachines[1].stateIndexes[1]];
                CHECK(n1.stateName == "N1" && n1.statePath == "NestedState/N1" && n1.machineIndex == 1);
                CHECK(n1.animationName == "Animations\\D.hkx");
                CHECK(n2.stateName == "N2" && n2.statePath == "NestedState/N2");
                CHECK(n2.animationName == "Animations\\E.hkx");
            }

            const HkxBehaviorStateRef &cycleState = graph.states[graph.stateMachines[0].stateIndexes[2]];
            CHECK(cycleState.generatorClass == "hkbModifierGenerator");
            CHECK(cycleState.generatorTree.children.size() == 1u);
            if (cycleState.generatorTree.children.size() == 1u)
                CHECK(cycleState.generatorTree.children[0].cyclic);

            const HkxBehaviorStateRef &depthState = graph.states[graph.stateMachines[0].stateIndexes[3]];
            bool sawDepthLimit = false;
            const HkxBehaviorGeneratorNode *cursor = &depthState.generatorTree;
            int depthSteps = 0;
            while (cursor != nullptr && depthSteps < 40) {
                if (cursor->depthLimited) { sawDepthLimit = true; break; }
                cursor = cursor->children.empty() ? nullptr : &cursor->children[0];
                ++depthSteps;
            }
            CHECK(sawDepthLimit);
        }
        bool sawRootTransition = false, sawNestedTransition = false;
        for (const HkxBehaviorTransition &tr : graph.transitions) {
            if (tr.machineIndex == 0 && tr.fromStateId == 1 && tr.toStateId == 2 && tr.eventId == 0) {
                sawRootTransition = true;
                CHECK_NEAR(tr.blendDuration, 0.4, 1e-5);
            }
            if (tr.machineIndex == 1 && tr.fromStateId == 0 && tr.toStateId == 1 && tr.eventId == 1) {
                sawNestedTransition = true;
                CHECK_NEAR(tr.blendDuration, 0.2, 1e-5);
            }
        }
        CHECK(sawRootTransition && sawNestedTransition);

        Skeleton skel = MakeHumanoidSkeleton();
        AnimStateMachine sm(skel, 0.2f);
        AnimationClip clipBlend; clipBlend.name = "BlendState"; clipBlend.duration = 1.0f;
        AnimationClip clipNested; clipNested.name = "NestedState"; clipNested.duration = 1.0f;
        sm.SetClip("BlendState", clipBlend); sm.SetClip("NestedState", clipNested);
        CHECK(ApplyHkxBehaviorGraph(graph, sm) == 2u);
        CHECK(sm.Start("BlendState", 0.0f));
        CHECK(sm.TriggerEvent("GoNested"));
        CHECK(sm.CurrentState() == "NestedState");
        bool sawNestedRuntimeTransition = false;
        for (const AnimTransition &tr : sm.Transitions()) {
            if (tr.fromState == "NestedState/N1" && tr.toState == "NestedState/N2" && tr.eventName == "Next")
                sawNestedRuntimeTransition = true;
        }
        CHECK(sawNestedRuntimeTransition);
        std::printf("M48 Phase4d synthetic HKX generator nodes: blender/manual-selector/modifier/behavior-ref/"
                    "nested-sm/cycle/depth ok\n");
    }

    // Real retail Skyrim SE master behavior graph (0_master.hkx in Skyrim - Animations.bsa).
    const std::filesystem::path bsaPath =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Animations.bsa";
    if (std::filesystem::is_regular_file(bsaPath)) {
        BsaReader bsa;
        std::string bsaErr;
        CHECK(bsa.LoadFile(bsaPath.u8string(), &bsaErr));
        std::vector<uint8_t> masterBytes;
        CHECK(bsa.Extract("meshes/actors/character/behaviors/0_master.hkx", masterBytes, &bsaErr));
        HkxBehaviorGraph master;
        std::string err;
        CHECK(HkxReader::ParseBehaviorGraph(masterBytes.data(), masterBytes.size(), master, &err));
        CHECK(err.empty());
        CHECK(master.behaviorName == "0_Master.hkb");
        CHECK(master.stateMachineName == "Master_Behavior");
        CHECK(master.stateMachines.size() == 112u);
        CHECK(master.states.size() == 336u);
        CHECK(master.transitions.size() >= 300u);
        CHECK(!master.stateMachines.empty() && master.stateMachines[0].stateIndexes.size() == 10u);
        bool sawBlender = false, sawSelector = false, sawModifier = false, sawBehaviorRef = false;
        bool sawNestedStateMachine = false;
        int blenderChildrenCounts = 0;
        for (const HkxBehaviorStateRef &st : master.states) {
            const HkxBehaviorGeneratorNode &rootNode = st.generatorTree;
            if (rootNode.generatorClass == "hkbBlenderGenerator") {
                sawBlender = true;
                blenderChildrenCounts += static_cast<int>(rootNode.children.size());
                for (const HkxBehaviorGeneratorNode &child : rootNode.children) {
                    CHECK(child.generatorClass == "hkbBlenderGeneratorChild");
                    CHECK(std::isfinite(child.blendWeight));
                    CHECK(child.children.size() == 1u);
                }
            }
            if (rootNode.generatorClass == "hkbManualSelectorGenerator") {
                sawSelector = true;
                CHECK(rootNode.children.size() >= 2u);
                CHECK(rootNode.selectedIndex >= 0 &&
                      static_cast<size_t>(rootNode.selectedIndex) < rootNode.children.size());
            }
            if (rootNode.generatorClass == "hkbModifierGenerator") {
                sawModifier = true;
                CHECK(!rootNode.modifierClass.empty());
                CHECK(!rootNode.children.empty());
            }
            if (rootNode.generatorClass == "hkbBehaviorReferenceGenerator") {
                sawBehaviorRef = true;
                CHECK(!rootNode.behaviorFileName.empty());
            }
            if (rootNode.generatorClass == "hkbStateMachine") {
                sawNestedStateMachine = true;
                CHECK(rootNode.stateMachineIndex >= 0 &&
                      static_cast<size_t>(rootNode.stateMachineIndex) < master.stateMachines.size());
            }
        }
        CHECK(sawBlender && sawSelector && sawModifier && sawBehaviorRef && sawNestedStateMachine);
        CHECK(blenderChildrenCounts > 0);
        // Specific authored master-graph chains verified against retail bytes.
        bool sawJumpBlend = false, sawRootChain = false, sawMtBehaviorRef = false;
        for (const HkxBehaviorStateRef &st : master.states) {
            if (st.stateName == "MT_Jump_Sprint" && st.generatorClass == "hkbBlenderGenerator") {
                sawJumpBlend = true;
                CHECK(st.generatorTree.name == "MT_Jump_SprintBlend");
                CHECK(st.generatorTree.children.size() == 2u);
                if (st.generatorTree.children.size() == 2u) {
                    const HkxBehaviorGeneratorNode &c0 = st.generatorTree.children[0];
                    const HkxBehaviorGeneratorNode &c1 = st.generatorTree.children[1];
                    CHECK_NEAR(c0.blendWeight, 1.0, 1e-4);
                    CHECK_NEAR(c0.worldFromModelWeight, 1.0, 1e-4);
                    CHECK_NEAR(c1.blendWeight, 1.0, 1e-4);
                    CHECK_NEAR(c1.worldFromModelWeight, 0.0, 1e-4);
                    CHECK(c0.children.size() == 1u && c1.children.size() == 1u);
                    if (c0.children.size() == 1u && c1.children.size() == 1u) {
                        CHECK(c0.children[0].animationName == "Animations\\MT_Jump.hkx");
                        CHECK(c1.children[0].animationName == "Animations\\male\\MT_SprintForward.hkx");
                    }
                }
            }
            if (st.stateName == "Root" && st.generatorClass == "hkbModifierGenerator") {
                sawRootChain = true;
                CHECK(st.generatorTree.name == "RootModifierGenerator");
                CHECK(st.generatorTree.modifierClass == "hkbModifierList");
                CHECK(st.generatorTree.children.size() == 1u);
                if (st.generatorTree.children.size() == 1u) {
                    const HkxBehaviorGeneratorNode &sel = st.generatorTree.children[0];
                    CHECK(sel.generatorClass == "hkbManualSelectorGenerator");
                    CHECK(sel.name == "RootBoneSwitch_MSG");
                    CHECK(sel.children.size() == 13u);
                    CHECK(sel.selectedIndex == 0);
                }
            }
            if (st.stateName == "MT_H2H_State" && st.generatorClass == "hkbBehaviorReferenceGenerator") {
                sawMtBehaviorRef = true;
                CHECK(st.generatorTree.name == "MT_BehaviorBFR");
                CHECK(st.generatorTree.behaviorFileName == "Behaviors\\MT_Behavior.hkx");
            }
        }
        CHECK(sawJumpBlend && sawRootChain && sawMtBehaviorRef);
        std::printf("M48 live Skyrim 0_master HKX: behavior='%s' machines=%zu states=%zu transitions=%zu "
                    "blender/manual/modifier/ref/nested ok\n",
                    master.behaviorName.c_str(), master.stateMachines.size(), master.states.size(),
                    master.transitions.size());
    } else {
        std::printf("M48 live Skyrim 0_master HKX behavior skipped (Skyrim - Animations.bsa not installed)\n");
    }
}

void TestPhase4cHknpShapes()
{
    using namespace openck;
    const std::string cache = "F:/XboxGames/Starfield/Content/Data/.openck_cache/";
    struct Case {
        const char *rel;
        BhkShapeKind kind;
        size_t minPoints;
        const char *label;
    };
    const Case cases[] = {
        {"Architecture/City/Akila/Buildings/AK_Ext_North_Tower_01.nif", BhkShapeKind::Mesh, 100,
         "compressed packed+shared"},
        {"Architecture/Generic/Commercial/Interiors/AddOns/ComIntAddonRmSmMidCeiling01.nif", BhkShapeKind::Mesh, 4,
         "compressed shared-only"},
        {"Architecture/City/Buildings/BldgExt_Addon_Bolt_01.nif", BhkShapeKind::Mesh, 4, "compressed packed-only"},
        {"Architecture/City/Akila/Animated/Doors/AK_Ext_Bld_WallA_DoorA_03/AK_Ext_Bld_WallA_DoorA_03.nif",
         BhkShapeKind::ConvexHull, 8, "box hull"},
        {"Architecture/City/Akila/Unique/Toys/AK_Plushy_02.nif", BhkShapeKind::Mesh, 20, "compound children"},
        {"Architecture/City/Buildings/BldgExt_RailingA_01_01.nif", BhkShapeKind::Mesh, 20, "lod variant"},
    };
    size_t checked = 0;
    for (const Case &c : cases) {
        const std::filesystem::path path = cache + c.rel;
        if (!std::filesystem::is_regular_file(path)) {
            std::printf("M48 Phase4c hknp case '%s' skipped (not installed)\n", c.label);
            continue;
        }
        NifModel model;
        std::string err;
        CHECK(NifReader::LoadFile(path.u8string(), model, err));
        CHECK(err.empty());
        CHECK(model.hasCollision);
        CHECK(model.hasCollisionBlock);
        CHECK(!model.collisionDecodeFailed);
        CHECK(model.collision.shape.kind == c.kind);
        CHECK(model.collision.shape.points.size() >= c.minPoints);
        if (c.kind == BhkShapeKind::Mesh)
            CHECK(model.collision.shape.indices.size() >= 6u);
        ++checked;
    }
    if (checked > 0)
        std::printf("M48 Phase4c Starfield hknp shapes: %zu retail NIFs decoded (compressed/lod/compound/box)\n", checked);
}

void TestPhase4AnimBlendAndRootMotion()
{
    anim::Skeleton skel = anim::MakeHumanoidSkeleton();
    auto makeClip = [&](const char *name, float bx, float by, bool rootMotion) {
        anim::AnimationClip c;
        c.name = name;
        c.loop = true;
        c.duration = 1.0f;
        anim::BoneTrack t;
        t.boneIndex = 0;
        const anim::Transform &bind = skel.bones[0].localBindPose;
        t.translation.push_back({0.0f, {bind.translation.x + bx, bind.translation.y + by, bind.translation.z}});
        t.translation.push_back({1.0f, {bind.translation.x + bx, bind.translation.y + by, bind.translation.z}});
        c.tracks.push_back(std::move(t));
        if (rootMotion) {
            c.rootMotionDelta = {1.0f, 0.0f, 0.0f};
            c.hasRootMotion = true;
        }
        return c;
    };
    // 1D blend space: x=0 poses at 0, x=2 poses at +2 -> x=1 blends to +1.
    anim::AnimBlendSpace1D bs1;
    bs1.AddSample(0.0f, makeClip("lo", 0.0f, 0.0f, false));
    bs1.AddSample(2.0f, makeClip("hi", 2.0f, 0.0f, false));
    {
        anim::AnimStateMachine sm(skel, 0.1f);
        sm.SetBlendSpace1D("Locomotion", bs1);
        CHECK(sm.Start("Locomotion", 0.0f));
        anim::AnimParameters p;
        p.speed = 1.0f;
        sm.Update(0.1f, p);
        std::vector<anim::Transform> local;
        CHECK(sm.SamplePose(local) && !local.empty());
        CHECK_NEAR(local[0].translation.x - skel.bones[0].localBindPose.translation.x, 1.0f, 1e-3);
        CHECK(sm.CurrentState() == "Locomotion");
    }
    // 2D blend space: exact sample hit at (2,0) resolves to that clip's pose.
    anim::AnimBlendSpace2D bs2;
    bs2.AddSample(0.0f, 0.0f, makeClip("c00", 0.0f, 0.0f, false));
    bs2.AddSample(2.0f, 0.0f, makeClip("c20", 2.0f, 0.0f, false));
    bs2.AddSample(0.0f, 2.0f, makeClip("c02", 0.0f, 4.0f, false));
    {
        anim::AnimStateMachine sm(skel, 0.1f);
        sm.SetBlendSpace2D("Locomotion2D", bs2);
        CHECK(sm.Start("Locomotion2D", 0.0f));
        anim::AnimParameters p;
        p.speed = 2.0f;
        p.strafe = 0.0f;
        sm.Update(0.1f, p);
        std::vector<anim::Transform> local;
        CHECK(sm.SamplePose(local) && !local.empty());
        CHECK_NEAR(local[0].translation.x - skel.bones[0].localBindPose.translation.x, 2.0f, 1e-2);
        p.speed = 0.0f;
        p.strafe = 2.0f;
        sm.Update(0.1f, p);
        CHECK(sm.SamplePose(local) && !local.empty());
        CHECK_NEAR(local[0].translation.y - skel.bones[0].localBindPose.translation.y, 4.0f, 1e-2);
    }
    // Root motion consumption is opt-in and integrates only locomotion clip deltas.
    {
        anim::AnimStateMachine sm(skel, 0.1f);
        sm.SetClip(anim::AnimStateMachine::Idle, makeClip("idle", 0.0f, 0.0f, false));
        sm.SetClip(anim::AnimStateMachine::Walk, makeClip("walk", 0.0f, 0.0f, true));
        CHECK(sm.Start("Walk", 0.0f));
        CHECK(sm.TakeRootMotionDelta(0.5f).x == 0.0f); // disabled by default
        sm.SetConsumeRootMotion(true);
        const Vec3 half = sm.TakeRootMotionDelta(0.5f);
        CHECK_NEAR(half.x, 0.5f, 1e-4);
        anim::AnimParameters p;
        p.speed = 0.0f;
        sm.Update(0.1f, p);
        CHECK(sm.CurrentState() == anim::AnimStateMachine::Idle);
        CHECK(sm.TakeRootMotionDelta(0.5f).x == 0.0f);
    }
    std::printf("M48 Phase4 anim state machine: 1D/2D blend spaces + opt-in root motion ok\n");
}

void TestPhase4bLiveBhkConstraints()
{
    using namespace openck;
    const std::filesystem::path wheel =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/.openck_cache/Clutter/Carts/"
        "HandCart01Wheel.nif";
    if (std::filesystem::is_regular_file(wheel)) {
        NifModel model;
        std::string error;
        CHECK(NifReader::LoadFile(wheel.u8string(), model, error));
        if (!error.empty())
            std::fprintf(stderr, "live HandCart parse error: %s\n", error.c_str());
        CHECK(model.hasCollision && model.collisionBodies.size() >= 2u);
        CHECK(model.constraints.size() >= 2u);
        bool sawHinge = false;
        for (const BhkConstraintDesc &c : model.constraints) {
            if (c.kind == BhkConstraintKind::Hinge)
                sawHinge = true;
            bool aKnown = false, bKnown = false;
            for (uint32_t block : model.collisionBodyBlocks) {
                if (block == c.entityBlockA) aKnown = true;
                if (block == c.entityBlockB) bKnown = true;
            }
            CHECK(aKnown && bKnown);
        }
        CHECK(sawHinge);
        std::printf("M48 live Skyrim HandCart: bodies=%zu constraints=%zu\n", model.collisionBodies.size(),
                    model.constraints.size());
    } else {
        std::printf("M48 live Skyrim HandCart probe skipped (retail NIF not present)\n");
    }
    const std::filesystem::path dead =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/.openck_cache/Clutter/DeadSoldiers/"
        "DesecratedImperial.nif";
    if (std::filesystem::is_regular_file(dead)) {
        NifModel model;
        std::string error;
        CHECK(NifReader::LoadFile(dead.u8string(), model, error));
        CHECK(model.hasCollision && model.collisionBodies.size() >= 2u);
        bool sawLimited = false, sawRagdoll = false;
        for (const BhkConstraintDesc &c : model.constraints) {
            if (c.kind == BhkConstraintKind::LimitedHinge) {
                sawLimited = true;
                CHECK(std::isfinite(c.minAngle) && std::isfinite(c.maxAngle));
            }
            if (c.kind == BhkConstraintKind::Ragdoll) {
                sawRagdoll = true;
                CHECK(c.coneMaxAngle > 0.0f && c.twistMaxAngle >= c.twistMinAngle);
            }
        }
        CHECK(sawLimited && sawRagdoll);
        std::printf("M48 live Skyrim DesecratedImperial: bodies=%zu constraints=%zu limited=%d ragdoll=%d\n",
                    model.collisionBodies.size(), model.constraints.size(), int(sawLimited), int(sawRagdoll));
    }
}

void TestPhase4dRetailBhkStability()
{
    using namespace openck;
    const std::filesystem::path wheel =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/.openck_cache/Clutter/Carts/"
        "HandCart01Wheel.nif";
    const std::filesystem::path dead =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/.openck_cache/Clutter/DeadSoldiers/"
        "DesecratedImperial.nif";
    if (!std::filesystem::is_regular_file(wheel) || !std::filesystem::is_regular_file(dead)) {
        std::printf("M48 Phase4d retail BHK multi-step: skipped (retail cached NIFs not present)\n");
        return;
    }
    PhysicsWorld::InitializeJolt();
    auto runProp = [&](const std::filesystem::path &path, const char *label) {
        NifModel model;
        std::string error;
        CHECK(NifReader::LoadFile(path.u8string(), model, error));
        CHECK(model.hasCollision && model.collisionBodies.size() >= 2u);
        CHECK(!model.constraints.empty());
        {
            PhysicsWorld world;
            world.SetGravity(-9.81f);
            std::vector<BodyId> bodies;
            std::vector<BodyId> byBlock(model.collisionBodies.size());
            std::vector<uint32_t> blockToBodyIndex(model.collisionBodies.size(), 0);
            size_t dynamicCount = 0;
            for (size_t bi = 0; bi < model.collisionBodies.size(); ++bi) {
                BhkBodyDesc body = model.collisionBodies[bi];
                if (!body.dynamic) {
                    body.dynamic = true; // stress constrained prop bodies as dynamic furniture/ragdoll
                }
                ++dynamicCount;
                std::string spawnError;
                const BodyId id = SpawnBhkBody(world, body, spawnError);
                CHECK(id.IsValid());
                if (!id.IsValid())
                    continue;
                bodies.push_back(id);
                if (bi < blockToBodyIndex.size())
                    blockToBodyIndex[bi] = static_cast<uint32_t>(bodies.size() - 1);
                if (bi < model.collisionBodyBlocks.size())
                    byBlock[bi] = id;
            }
            auto bodyForBlock = [&](uint32_t blockIndex) -> BodyId {
                for (size_t bi = 0; bi < model.collisionBodyBlocks.size() && bi < byBlock.size(); ++bi) {
                    if (model.collisionBodyBlocks[bi] == blockIndex)
                        return byBlock[bi];
                }
                return BodyId{};
            };
            size_t appliedConstraints = 0;
            for (const BhkConstraintDesc &c : model.constraints) {
                const BodyId a = bodyForBlock(c.entityBlockA);
                const BodyId b = bodyForBlock(c.entityBlockB);
                if (!a.IsValid() || !b.IsValid() || a.value == b.value)
                    continue;
                std::string constraintError;
                if (InstantiateBhkConstraint(world, c, a, b, constraintError))
                    ++appliedConstraints;
            }
            CHECK(appliedConstraints == model.constraints.size());
            CHECK(dynamicCount == model.collisionBodies.size());

            auto maxPairDistance = [&]() {
                float maxDist = 0.0f;
                for (size_t i = 0; i < bodies.size(); ++i) {
                    const Vec3 pi = world.GetPosition(bodies[i]);
                    for (size_t j = i + 1; j < bodies.size(); ++j) {
                        const Vec3 pj = world.GetPosition(bodies[j]);
                        const float dx = pi.x - pj.x, dy = pi.y - pj.y, dz = pi.z - pj.z;
                        maxDist = std::max(maxDist, std::sqrt(dx * dx + dy * dy + dz * dz));
                    }
                }
                return maxDist;
            };
            const float initialSpread = maxPairDistance();
            if (!bodies.empty())
                world.SetLinearVelocity(bodies.front(), {1.5f, 0.0f, -0.75f});

            float maxLinearSpeed = 0.0f;
            float maxAngularSpeed = 0.0f;
            bool allFinite = true;
            for (int step = 0; step < 180; ++step) {
                world.StepFixed();
                for (BodyId id : bodies) {
                    const Vec3 p = world.GetPosition(id);
                    const Vec3 v = world.GetLinearVelocity(id);
                    const Vec3 w = world.GetAngularVelocity(id);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                        !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
                        !std::isfinite(w.x) || !std::isfinite(w.y) || !std::isfinite(w.z)) {
                        allFinite = false;
                    }
                    const float lin = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
                    const float ang = std::sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
                    if (std::isfinite(lin)) maxLinearSpeed = std::max(maxLinearSpeed, lin);
                    if (std::isfinite(ang)) maxAngularSpeed = std::max(maxAngularSpeed, ang);
                }
            }
            const float finalSpread = maxPairDistance();
            CHECK(allFinite);
            CHECK(maxLinearSpeed < 80.0f);
            CHECK(maxAngularSpeed < 80.0f);
            CHECK(std::isfinite(finalSpread));
            CHECK(finalSpread < initialSpread + 3.0f);

            // Clean unload/destroy: removing every body must also drop the attached Jolt constraints.
            for (BodyId id : bodies)
                world.RemoveBody(id);
            CHECK(world.LiveBodyCount() == 0u);
            world.StepFixed();
            CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
            std::printf("M48 Phase4d retail BHK stability %s: bodies=%zu constraints=%zu spread=%.2f->%.2f m "
                        "vmax=%.2f rad/s=%.2f finite=%d cleanup=ok\n",
                        label, bodies.size(), appliedConstraints, initialSpread, finalSpread,
                        maxLinearSpeed, maxAngularSpeed, allFinite ? 1 : 0);
        }
        CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
    };
    runProp(wheel, "HandCart01Wheel");
    runProp(dead, "DesecratedImperial");
    PhysicsWorld::ShutdownJolt();
}

void TestBigEndianHkxPackfile()
{
    auto pushBeU16 = [](std::vector<uint8_t> &b, uint16_t v) {
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        b.push_back(static_cast<uint8_t>(v & 0xFFu));
    };
    auto pushBeU32 = [](std::vector<uint8_t> &b, uint32_t v) {
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        b.push_back(static_cast<uint8_t>(v & 0xFFu));
    };
    auto pushBeF32 = [&](std::vector<uint8_t> &b, float f) {
        uint32_t u = 0;
        std::memcpy(&u, &f, 4);
        pushBeU32(b, u);
    };
    auto putBeU32 = [](std::vector<uint8_t> &b, size_t off, uint32_t v) {
        b[off + 0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        b[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        b[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        b[off + 3] = static_cast<uint8_t>(v & 0xFFu);
    };

    // Build minimal big-endian 32-bit HKX packfile with 1 hkaSkeleton (2 bones).
    std::vector<uint8_t> hkx(0x40u + 3u * 0x30u, 0u);
    putBeU32(hkx, 0x00u, 0x57E0E057u);
    putBeU32(hkx, 0x04u, 0x10C0C010u);
    hkx[0x10u] = 4u; // 32-bit ptrs
    hkx[0x11u] = 0u; // big-endian!
    putBeU32(hkx, 0x14u, 3u); // 3 sections

    // Section 0: __classnames__
    const uint32_t cnStart = static_cast<uint32_t>(hkx.size());
    const std::string clsName = "hkaSkeleton";
    hkx.insert(hkx.end(), clsName.begin(), clsName.end());
    hkx.push_back(0u);
    while (hkx.size() % 16u != 0u) hkx.push_back(0u);
    const uint32_t cnEnd = static_cast<uint32_t>(hkx.size());

    // Section 1: __types__ (empty)
    const uint32_t tyStart = cnEnd;
    const uint32_t tyEnd = tyStart;

    // Section 2: __data__
    const uint32_t dStart = tyEnd;
    // hkaSkeleton @0 (P=4, arr=12, base=8):
    //   nameField=8, parentsField=12, bonesField=24, poseField=36 (total 48B)
    std::vector<uint8_t> data(48u, 0u);
    // parents[2] @48: -1, 0
    const uint32_t parentsOff = 48u;
    pushBeU16(data, 0xFFFFu);
    pushBeU16(data, 0u);
    // bones[2] @52 (stride 8 for P=4)
    const uint32_t bonesOff = 52u;
    data.resize(data.size() + 16u, 0u);
    // pose[2] @68 (stride 48)
    const uint32_t poseOff = 68u;
    for (int i = 0; i < 2; ++i) {
        pushBeF32(data, float(i)); pushBeF32(data, 0.0f); pushBeF32(data, 0.0f); pushBeF32(data, 0.0f);
        pushBeF32(data, 0.0f); pushBeF32(data, 0.0f); pushBeF32(data, 0.0f); pushBeF32(data, 1.0f);
        pushBeF32(data, 1.0f); pushBeF32(data, 1.0f); pushBeF32(data, 1.0f); pushBeF32(data, 0.0f);
    }
    const uint32_t skelNameOff = static_cast<uint32_t>(data.size());
    for (char c : std::string("BESkel")) data.push_back(static_cast<uint8_t>(c));
    data.push_back(0u);
    const uint32_t b0Off = static_cast<uint32_t>(data.size());
    for (char c : std::string("Root")) data.push_back(static_cast<uint8_t>(c));
    data.push_back(0u);
    const uint32_t b1Off = static_cast<uint32_t>(data.size());
    for (char c : std::string("Spine")) data.push_back(static_cast<uint8_t>(c));
    data.push_back(0u);
    while (data.size() % 4u != 0u) data.push_back(0u);

    // Array counts
    putBeU32(data, 12u + 4u, 2u); // parents count
    putBeU32(data, 24u + 4u, 2u); // bones count
    putBeU32(data, 36u + 4u, 2u); // pose count

    const uint32_t localOff = static_cast<uint32_t>(data.size());
    auto addLocal = [&](uint32_t src, uint32_t dst) { pushBeU32(data, src); pushBeU32(data, dst); };
    addLocal(8u, skelNameOff);
    addLocal(12u, parentsOff);
    addLocal(24u, bonesOff);
    addLocal(bonesOff, b0Off);
    addLocal(bonesOff + 8u, b1Off);
    addLocal(36u, poseOff);
    const uint32_t globalOff = static_cast<uint32_t>(data.size());
    const uint32_t virtualOff = globalOff;
    pushBeU32(data, 0u); // src=0
    pushBeU32(data, 0u); // sec=0
    pushBeU32(data, 0u); // nameOff=0 ("hkaSkeleton")
    const uint32_t exportsOff = static_cast<uint32_t>(data.size());
    const uint32_t endOff = exportsOff;

    hkx.insert(hkx.end(), data.begin(), data.end());

    auto writeSec = [&](size_t idx, const char *name, uint32_t absStart, uint32_t l, uint32_t g, uint32_t v, uint32_t e, uint32_t end) {
        size_t base = 0x40u + idx * 0x30u;
        std::memcpy(hkx.data() + base, name, std::strlen(name));
        putBeU32(hkx, base + 0x14u, absStart);
        putBeU32(hkx, base + 0x18u, l);
        putBeU32(hkx, base + 0x1Cu, g);
        putBeU32(hkx, base + 0x20u, v);
        putBeU32(hkx, base + 0x24u, e);
        putBeU32(hkx, base + 0x2Cu, end);
    };
    writeSec(0, "__classnames__", cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart, cnEnd - cnStart);
    writeSec(1, "__types__", tyStart, 0, 0, 0, 0, 0);
    writeSec(2, "__data__", dStart, localOff, globalOff, virtualOff, exportsOff, endOff);

    CHECK(HkxReader::DetectFormat(hkx.data(), hkx.size()) == HkxContainerFormat::Packfile2010);
    HkxSkeleton skel;
    std::string error;
    CHECK(HkxReader::ParseSkeleton(hkx.data(), hkx.size(), skel, &error));
    CHECK(error.empty());
    CHECK(skel.name == "BESkel");
    CHECK(skel.bones.size() == 2u && skel.bones[0] == "Root" && skel.bones[1] == "Spine");
    CHECK(skel.parents.size() == 2u && skel.parents[0] == -1 && skel.parents[1] == 0);
    CHECK(skel.referencePose.size() == 2u);
    if (skel.referencePose.size() == 2u)
        CHECK_NEAR(skel.referencePose[1].translation.x, 1.0, 1e-5);
    std::printf("M48 Big-Endian HKX packfile: ok\n");
}

} // namespace

int main()
{
    TestHkxDetectFormat();
    TestHkxTag0ParsingAndErrors();
    TestBigEndianHkxPackfile();
    TestFo4BsSkinParsing();
    TestOblivion20005ExpandedWalker();
    TestPhase3ParticleRuntime();
    TestPhase4ParticleController();
    TestPhase4bParticleCurves();
    TestPhase4bTwistBones();
    TestPhase4bBehaviorGraph();
    TestPhase4cBehaviorHkx();
    TestPhase4dBehaviorGraphNodes();
    TestPhase4cHknpShapes();
    TestPhase4dRetailBhkStability();
    TestPhase4bLiveBhkConstraints();
    TestPhase4AnimBlendAndRootMotion();

    if (g_failures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
