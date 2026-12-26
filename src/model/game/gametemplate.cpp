#include "gametemplate.hpp"

#include "../doc/document.hpp"
#include "../tools/procedurallandscape.hpp"
#include "../tools/proceduraltextures.hpp"
#include "../tools/worldspacebuilder.hpp"
#include "../tools/worldauthoring.hpp"
#include "../world/data.hpp"
#include "../../../libs/components/tesfullname.hpp"
#include "../../../libs/components/tier1_components.hpp"
#include "../../../libs/components/tier3_components.hpp"
#include "../../../libs/files/esm/alchrecord.hpp"
#include "../../../libs/files/esm/ammorecord.hpp"
#include "../../../libs/files/esm/armorrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/conditionrecord.hpp"
#include "../../../libs/files/esm/contrecord.hpp"
#include "../../../libs/files/esm/dialrecord.hpp"
#include "../../../libs/files/esm/doorrecord.hpp"
#include "../../../libs/files/esm/glob.hpp"
#include "../../../libs/files/esm/inforecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/pexwriter.hpp"
#include "../../../libs/files/esm/questrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/scriptrecord.hpp"
#include "../../../libs/files/esm/spellrecord.hpp"
#include "../../../libs/files/esm/statrecord.hpp"
#include "../../../libs/files/esm/texturesetrecord.hpp"
#include "../../../libs/files/esm/Tes3record.hpp"
#include "../../../libs/files/esm/weaprecord.hpp"
#include "../../../libs/files/nif/nifblockfile.hpp"
#include "../../../libs/files/nif/nifparser.hpp"

#include <QDir>
#include <QFileInfo>
#include <QVector>

#include <cmath>
#include <cstring>

namespace
{

constexpr float kPi = 3.14159265358979323846f;

QString slugifyTitle(const QString& title)
{
    QString out;
    bool prevUnderscore = false;
    for (QChar ch : title.toLower())
    {
        if (ch.isLetterOrNumber())
        {
            out.append(ch);
            prevUnderscore = false;
        }
        else if (!prevUnderscore && !out.isEmpty())
        {
            out.append(QLatin1Char('_'));
            prevUnderscore = true;
        }
    }
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("starter_game");
    return out;
}

Nif::Color4 shadeColor(const Nif::Color4& c, float factor)
{
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    return { clamp01(c.r * factor), clamp01(c.g * factor), clamp01(c.b * factor), c.a };
}

Nif::Vector3 normalizeVec(const Nif::Vector3& v)
{
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-6f)
        return { 0.0f, 0.0f, 1.0f };
    return { v.x / len, v.y / len, v.z / len };
}

Nif::Vector3 crossVec(const Nif::Vector3& a, const Nif::Vector3& b)
{
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

void appendTri(Nif::TriShape& shape,
               const Nif::Vector3& p0,
               const Nif::Vector3& p1,
               const Nif::Vector3& p2,
               const Nif::Vector2& uv0,
               const Nif::Vector2& uv1,
               const Nif::Vector2& uv2,
               const Nif::Color4& color)
{
    const Nif::Vector3 e1{ p1.x - p0.x, p1.y - p0.y, p1.z - p0.z };
    const Nif::Vector3 e2{ p2.x - p0.x, p2.y - p0.y, p2.z - p0.z };
    const Nif::Vector3 n = normalizeVec(crossVec(e1, e2));

    const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append(p0);
    shape.vertices.append(p1);
    shape.vertices.append(p2);
    shape.uvs.append(uv0);
    shape.uvs.append(uv1);
    shape.uvs.append(uv2);
    for (int i = 0; i < 3; ++i)
    {
        shape.normals.append(n);
        shape.colors.append(color);
    }
    shape.indices.append(base + 0);
    shape.indices.append(base + 1);
    shape.indices.append(base + 2);
}

void appendQuad(Nif::TriShape& shape,
                const Nif::Vector3& p0,
                const Nif::Vector3& p1,
                const Nif::Vector3& p2,
                const Nif::Vector3& p3,
                const Nif::Color4& color)
{
    const Nif::Vector3 e1{ p1.x - p0.x, p1.y - p0.y, p1.z - p0.z };
    const Nif::Vector3 e2{ p2.x - p0.x, p2.y - p0.y, p2.z - p0.z };
    const Nif::Vector3 n = normalizeVec(crossVec(e1, e2));

    const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append(p0);
    shape.vertices.append(p1);
    shape.vertices.append(p2);
    shape.vertices.append(p3);
    shape.uvs.append({ 0.0f, 0.0f });
    shape.uvs.append({ 1.0f, 0.0f });
    shape.uvs.append({ 1.0f, 1.0f });
    shape.uvs.append({ 0.0f, 1.0f });
    for (int i = 0; i < 4; ++i)
    {
        shape.normals.append(n);
        shape.colors.append(color);
    }
    shape.indices.append(base + 0);
    shape.indices.append(base + 1);
    shape.indices.append(base + 2);
    shape.indices.append(base + 0);
    shape.indices.append(base + 2);
    shape.indices.append(base + 3);
}

void appendBoxToShape(Nif::TriShape& shape,
                      float minX, float minY, float minZ,
                      float maxX, float maxY, float maxZ,
                      const Nif::Color4& color)
{
    struct FaceDef
    {
        Nif::Vector3 corners[4];
        Nif::Vector3 normal;
    };

    const FaceDef faces[6] = {
        { { {minX, minY, maxZ}, {maxX, minY, maxZ}, {maxX, maxY, maxZ}, {minX, maxY, maxZ} }, {0, 0, 1} },
        { { {minX, maxY, minZ}, {maxX, maxY, minZ}, {maxX, minY, minZ}, {minX, minY, minZ} }, {0, 0, -1} },
        { { {maxX, maxY, minZ}, {minX, maxY, minZ}, {minX, maxY, maxZ}, {maxX, maxY, maxZ} }, {0, 1, 0} },
        { { {minX, minY, minZ}, {maxX, minY, minZ}, {maxX, minY, maxZ}, {minX, minY, maxZ} }, {0, -1, 0} },
        { { {maxX, minY, minZ}, {maxX, maxY, minZ}, {maxX, maxY, maxZ}, {maxX, minY, maxZ} }, {1, 0, 0} },
        { { {minX, maxY, minZ}, {minX, minY, minZ}, {minX, minY, maxZ}, {minX, maxY, maxZ} }, {-1, 0, 0} },
    };

    const Nif::Vector2 uvs[4] = { {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f} };

    for (const FaceDef& f : faces)
    {
        const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
        for (int i = 0; i < 4; ++i)
        {
            shape.vertices.append(f.corners[i]);
            shape.uvs.append(uvs[i]);
            shape.normals.append(f.normal);
            shape.colors.append(color);
        }
        shape.indices.append(base + 0);
        shape.indices.append(base + 1);
        shape.indices.append(base + 2);
        shape.indices.append(base + 0);
        shape.indices.append(base + 2);
        shape.indices.append(base + 3);
    }
}

void appendStrutToShape(Nif::TriShape& shape,
                        const Nif::Vector3& p0,
                        const Nif::Vector3& p1,
                        float halfW,
                        float halfH,
                        const Nif::Color4& color,
                        const Nif::Vector3& upHint = { 0.0f, 0.0f, 1.0f })
{
    const Nif::Vector3 dir = normalizeVec({ p1.x - p0.x, p1.y - p0.y, p1.z - p0.z });
    const float dotUp = std::fabs(dir.x * upHint.x + dir.y * upHint.y + dir.z * upHint.z);
    const Nif::Vector3 refUp = (dotUp > 0.92f) ? Nif::Vector3{ 1.0f, 0.0f, 0.0f } : upHint;
    const Nif::Vector3 side = normalizeVec(crossVec(dir, refUp));
    const Nif::Vector3 up = normalizeVec(crossVec(side, dir));

    auto off = [&](const Nif::Vector3& p, float s, float u) -> Nif::Vector3 {
        return {
            p.x + side.x * s + up.x * u,
            p.y + side.y * s + up.y * u,
            p.z + side.z * s + up.z * u
        };
    };

    const Nif::Vector3 a0 = off(p0, -halfW, -halfH);
    const Nif::Vector3 a1 = off(p0,  halfW, -halfH);
    const Nif::Vector3 a2 = off(p0,  halfW,  halfH);
    const Nif::Vector3 a3 = off(p0, -halfW,  halfH);
    const Nif::Vector3 b0 = off(p1, -halfW, -halfH);
    const Nif::Vector3 b1 = off(p1,  halfW, -halfH);
    const Nif::Vector3 b2 = off(p1,  halfW,  halfH);
    const Nif::Vector3 b3 = off(p1, -halfW,  halfH);

    appendQuad(shape, a1, a0, b0, b1, color); // -up
    appendQuad(shape, a1, b1, b2, a2, color); // +side
    appendQuad(shape, a2, b2, b3, a3, color); // +up
    appendQuad(shape, a3, b3, b0, a0, color); // -side
    appendQuad(shape, a0, a1, a2, a3, color); // start (-dir)
    appendQuad(shape, b0, b3, b2, b1, color); // end (+dir)
}

Nif::TriShape makeBoxShape(const QString& name,
                           float minX, float minY, float minZ,
                           float maxX, float maxY, float maxZ,
                           const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;
    appendBoxToShape(shape, minX, minY, minZ, maxX, maxY, maxZ, color);
    return shape;
}

void appendFrustumToShape(Nif::TriShape& shape,
                          float cx, float cy, float z0, float z1,
                          float r0, float r1, int sides,
                          const Nif::Color4& color,
                          float phaseRad = 0.0f)
{
    const float dz = z1 - z0;
    const float dr = r0 - r1;

    for (int i = 0; i < sides; ++i)
    {
        const float a0 = phaseRad + (2.0f * kPi * i) / sides;
        const float a1 = phaseRad + (2.0f * kPi * (i + 1)) / sides;
        const float amid = (a0 + a1) * 0.5f;

        const Nif::Vector3 p00{ cx + r0 * std::cos(a0), cy + r0 * std::sin(a0), z0 };
        const Nif::Vector3 p10{ cx + r0 * std::cos(a1), cy + r0 * std::sin(a1), z0 };
        const Nif::Vector3 p11{ cx + r1 * std::cos(a1), cy + r1 * std::sin(a1), z1 };
        const Nif::Vector3 p01{ cx + r1 * std::cos(a0), cy + r1 * std::sin(a0), z1 };

        const Nif::Vector3 n = normalizeVec({ dz * std::cos(amid), dz * std::sin(amid), dr });
        if (r1 <= 1e-4f)
        {
            appendTri(shape, p00, p10, { cx, cy, z1 }, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f }, color);
            const int sz = shape.normals.size();
            shape.normals[sz - 3] = n;
            shape.normals[sz - 2] = n;
            shape.normals[sz - 1] = n;
        }
        else if (r0 <= 1e-4f)
        {
            appendTri(shape, { cx, cy, z0 }, p11, p01, { 0.5f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f }, color);
            const int sz = shape.normals.size();
            shape.normals[sz - 3] = n;
            shape.normals[sz - 2] = n;
            shape.normals[sz - 1] = n;
        }
        else
        {
            const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
            shape.vertices.append(p00);
            shape.vertices.append(p10);
            shape.vertices.append(p11);
            shape.vertices.append(p01);
            for (int k = 0; k < 4; ++k)
            {
                shape.normals.append(n);
                shape.colors.append(color);
            }
            shape.uvs.append({ 0.0f, 0.0f });
            shape.uvs.append({ 1.0f, 0.0f });
            shape.uvs.append({ 1.0f, 1.0f });
            shape.uvs.append({ 0.0f, 1.0f });
            shape.indices.append(base + 0);
            shape.indices.append(base + 1);
            shape.indices.append(base + 2);
            shape.indices.append(base + 0);
            shape.indices.append(base + 2);
            shape.indices.append(base + 3);
        }
    }

    if (r1 > 1e-4f)
    {
        const Nif::Vector3 topCenter{ cx, cy, z1 };
        for (int i = 0; i < sides; ++i)
        {
            const float a0 = phaseRad + (2.0f * kPi * i) / sides;
            const float a1 = phaseRad + (2.0f * kPi * (i + 1)) / sides;
            appendTri(shape,
                      topCenter,
                      { cx + r1 * std::cos(a0), cy + r1 * std::sin(a0), z1 },
                      { cx + r1 * std::cos(a1), cy + r1 * std::sin(a1), z1 },
                      { 0.5f, 0.5f },
                      { 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) },
                      { 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) },
                      color);
        }
    }

    if (r0 > 1e-4f)
    {
        const Nif::Vector3 botCenter{ cx, cy, z0 };
        for (int i = 0; i < sides; ++i)
        {
            const float a0 = phaseRad + (2.0f * kPi * i) / sides;
            const float a1 = phaseRad + (2.0f * kPi * (i + 1)) / sides;
            appendTri(shape,
                      botCenter,
                      { cx + r0 * std::cos(a1), cy + r0 * std::sin(a1), z0 },
                      { cx + r0 * std::cos(a0), cy + r0 * std::sin(a0), z0 },
                      { 0.5f, 0.5f },
                      { 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) },
                      { 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) },
                      color);
        }
    }
}

Nif::TriShape makeFrustumShape(const QString& name,
                               float cx, float cy, float z0, float z1,
                               float r0, float r1, int sides,
                               const Nif::Color4& color,
                               float phaseRad = 0.0f)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;
    appendFrustumToShape(shape, cx, cy, z0, z1, r0, r1, sides, color, phaseRad);
    return shape;
}

Nif::TriShape makeYCylinderShape(const QString& name,
                                 float cx, float y0, float y1, float cz,
                                 float radius, int sides,
                                 const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * (i + 1)) / sides;
        const Nif::Vector3 p0{ cx + radius * std::cos(a1), y0, cz + radius * std::sin(a1) };
        const Nif::Vector3 p1{ cx + radius * std::cos(a0), y0, cz + radius * std::sin(a0) };
        const Nif::Vector3 p2{ cx + radius * std::cos(a0), y1, cz + radius * std::sin(a0) };
        const Nif::Vector3 p3{ cx + radius * std::cos(a1), y1, cz + radius * std::sin(a1) };
        appendQuad(shape, p0, p1, p2, p3, color);
    }

    const Nif::Vector3 frontCenter{ cx, y1, cz };
    const Nif::Vector3 backCenter{ cx, y0, cz };
    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * (i + 1)) / sides;
        appendTri(shape,
                  frontCenter,
                  { cx + radius * std::cos(a1), y1, cz + radius * std::sin(a1) },
                  { cx + radius * std::cos(a0), y1, cz + radius * std::sin(a0) },
                  { 0.5f, 0.5f },
                  { 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) },
                  { 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) },
                  color);
        appendTri(shape,
                  backCenter,
                  { cx + radius * std::cos(a0), y0, cz + radius * std::sin(a0) },
                  { cx + radius * std::cos(a1), y0, cz + radius * std::sin(a1) },
                  { 0.5f, 0.5f },
                  { 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) },
                  { 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) },
                  color);
    }
    return shape;
}

Nif::TriShape makeCrystalShape(const QString& name,
                               float cx, float cy,
                               float zBottom, float zMid, float zTop,
                               float radius, int sides,
                               const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;
    appendFrustumToShape(shape, cx, cy, zBottom, zMid, 0.0f, radius, sides, shadeColor(color, 0.90f));
    appendFrustumToShape(shape, cx, cy, zMid, zTop, radius, 0.0f, sides, color);
    return shape;
}

Nif::TriShape makeBeveledBladeShape(const QString& name,
                                    float baseHW, float baseHT,
                                    float midHW, float midHT,
                                    float zBase, float zMid, float zTip,
                                    const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    const Nif::Color4 edgeCol = shadeColor(color, 1.08f);
    const Nif::Color4 bevelCol = shadeColor(color, 0.88f);

    const Nif::Vector3 bL{ -baseHW, 0.0f, zBase };
    const Nif::Vector3 bR{  baseHW, 0.0f, zBase };
    const Nif::Vector3 bF{ 0.0f,  baseHT, zBase };
    const Nif::Vector3 bB{ 0.0f, -baseHT, zBase };

    const Nif::Vector3 mL{ -midHW, 0.0f, zMid };
    const Nif::Vector3 mR{  midHW, 0.0f, zMid };
    const Nif::Vector3 mF{ 0.0f,  midHT, zMid };
    const Nif::Vector3 mB{ 0.0f, -midHT, zMid };

    const Nif::Vector3 tip{ 0.0f, 0.0f, zTip };

    // Base to mid bevel quads (CCW outward winding)
    appendQuad(shape, bR, bF, mF, mR, edgeCol);
    appendQuad(shape, bF, bL, mL, mF, bevelCol);
    appendQuad(shape, bL, bB, mB, mL, edgeCol);
    appendQuad(shape, bB, bR, mR, mB, bevelCol);

    // Mid to sharp tip triangles (CCW outward winding)
    appendTri(shape, mR, mF, tip, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f }, edgeCol);
    appendTri(shape, mF, mL, tip, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f }, bevelCol);
    appendTri(shape, mL, mB, tip, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f }, edgeCol);
    appendTri(shape, mB, mR, tip, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f }, bevelCol);

    // Base cap
    appendTri(shape, bR, bB, bL, { 1.0f, 0.5f }, { 0.5f, 0.0f }, { 0.0f, 0.5f }, bevelCol);
    appendTri(shape, bR, bL, bF, { 1.0f, 0.5f }, { 0.0f, 0.5f }, { 0.5f, 1.0f }, bevelCol);

    return shape;
}

Nif::TriShape makeHollowRingShape(const QString& name,
                                  float cx, float cy,
                                  float z0, float z1,
                                  float innerR, float outerR,
                                  int sides,
                                  const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * (i + 1)) / sides;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);

        const Nif::Vector3 o00{ cx + outerR * c0, cy + outerR * s0, z0 };
        const Nif::Vector3 o10{ cx + outerR * c1, cy + outerR * s1, z0 };
        const Nif::Vector3 o11{ cx + outerR * c1, cy + outerR * s1, z1 };
        const Nif::Vector3 o01{ cx + outerR * c0, cy + outerR * s0, z1 };

        const Nif::Vector3 i00{ cx + innerR * c0, cy + innerR * s0, z0 };
        const Nif::Vector3 i10{ cx + innerR * c1, cy + innerR * s1, z0 };
        const Nif::Vector3 i11{ cx + innerR * c1, cy + innerR * s1, z1 };
        const Nif::Vector3 i01{ cx + innerR * c0, cy + innerR * s0, z1 };

        appendQuad(shape, o00, o10, o11, o01, color);                  // outer
        appendQuad(shape, i10, i00, i01, i11, shadeColor(color, 0.9f)); // inner
        appendQuad(shape, i01, o01, o11, i11, color);                  // top
        appendQuad(shape, o00, i00, i10, o10, shadeColor(color, 0.85f)); // bottom
    }
    return shape;
}

Nif::TriShape makeCylinderShape(const QString& name,
                                float cx, float cy, float z0, float z1,
                                float radius, int sides,
                                const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    // Side ring vertices
    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * ((i + 1) % sides)) / sides;
        const float x0 = cx + radius * std::cos(a0);
        const float y0 = cy + radius * std::sin(a0);
        const float x1 = cx + radius * std::cos(a1);
        const float y1 = cy + radius * std::sin(a1);
        const float nx = std::cos((a0 + a1) * 0.5f);
        const float ny = std::sin((a0 + a1) * 0.5f);

        const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x0, y0, z0 });
        shape.vertices.append({ x1, y1, z0 });
        shape.vertices.append({ x1, y1, z1 });
        shape.vertices.append({ x0, y0, z1 });
        for (int k = 0; k < 4; ++k)
        {
            shape.normals.append({ nx, ny, 0.0f });
            shape.colors.append(color);
        }
        shape.uvs.append({ 0.0f, 0.0f });
        shape.uvs.append({ 1.0f, 0.0f });
        shape.uvs.append({ 1.0f, 1.0f });
        shape.uvs.append({ 0.0f, 1.0f });

        shape.indices.append(base + 0);
        shape.indices.append(base + 1);
        shape.indices.append(base + 2);
        shape.indices.append(base + 0);
        shape.indices.append(base + 2);
        shape.indices.append(base + 3);
    }

    // Top and bottom caps
    const unsigned int topCenter = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append({ cx, cy, z1 });
    shape.normals.append({ 0.0f, 0.0f, 1.0f });
    shape.uvs.append({ 0.5f, 0.5f });
    shape.colors.append(color);

    const unsigned int botCenter = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append({ cx, cy, z0 });
    shape.normals.append({ 0.0f, 0.0f, -1.0f });
    shape.uvs.append({ 0.5f, 0.5f });
    shape.colors.append(color);

    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * ((i + 1) % sides)) / sides;
        const float x0 = cx + radius * std::cos(a0);
        const float y0 = cy + radius * std::sin(a0);
        const float x1 = cx + radius * std::cos(a1);
        const float y1 = cy + radius * std::sin(a1);

        const unsigned int t0 = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x0, y0, z1 });
        shape.normals.append({ 0.0f, 0.0f, 1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) });
        shape.colors.append(color);

        shape.vertices.append({ x1, y1, z1 });
        shape.normals.append({ 0.0f, 0.0f, 1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) });
        shape.colors.append(color);

        shape.indices.append(topCenter);
        shape.indices.append(t0);
        shape.indices.append(t0 + 1);

        const unsigned int b0 = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x1, y1, z0 });
        shape.normals.append({ 0.0f, 0.0f, -1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) });
        shape.colors.append(color);

        shape.vertices.append({ x0, y0, z0 });
        shape.normals.append({ 0.0f, 0.0f, -1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) });
        shape.colors.append(color);

        shape.indices.append(botCenter);
        shape.indices.append(b0);
        shape.indices.append(b0 + 1);
    }

    return shape;
}

bool saveStarterNif(const QString& absPath, const QString& rootName, const QVector<Nif::TriShape>& shapes, QString* errorOut)
{
    QVector<Nif::TriShape> prepared;
    prepared.reserve(shapes.size());
    for (Nif::TriShape s : shapes)
    {
        if (s.normals.size() != s.vertices.size())
            s.recalculateNormals();
        prepared.append(s);
    }
    return NifBlockFile::saveGamebryoStaticMesh(absPath, prepared, rootName, errorOut);
}

QByteArray makeZBytes(const QString& text)
{
    QByteArray b = text.toUtf8();
    b.append('\0');
    return b;
}

QByteArray makeXtelPayload(quint32 destDoorRefFormId, float x, float y, float z, float rx, float ry, float rz)
{
    QByteArray bytes(32, '\0');
    char* p = bytes.data();
    std::memcpy(p + 0, &destDoorRefFormId, 4);
    std::memcpy(p + 4, &x, 4);
    std::memcpy(p + 8, &y, 4);
    std::memcpy(p + 12, &z, 4);
    std::memcpy(p + 16, &rx, 4);
    std::memcpy(p + 20, &ry, 4);
    std::memcpy(p + 24, &rz, 4);
    return bytes;
}

CtdaCondition makeGetStageCondition(quint32 questFormId, CtdaCondition::Comparison cmp, float stageValue)
{
    CtdaCondition cond;
    cond.comparison = cmp;
    cond.flags = 0;
    cond.functionId = 58; // GetStage
    cond.param1 = questFormId;
    cond.param2 = 0;
    cond.runOn = CtdaCondition::RunOn::Subject;
    cond.reference = 0;
    std::memcpy(&cond.unk1, &stageValue, sizeof(float));
    return cond;
}

void setFullAndModel(openck::FormComponents& components, const QString& fullName, const QString& modelPath)
{
    if (!fullName.isEmpty())
    {
        auto* fn = static_cast<tescomponents::TESFullName_Component*>(
            components.findByName(QStringLiteral("TESFullName")));
        if (!fn)
        {
            components.add<tescomponents::TESFullName_Component>();
            fn = static_cast<tescomponents::TESFullName_Component*>(
                components.findByName(QStringLiteral("TESFullName")));
        }
        if (fn)
            fn->fullName = fullName;
    }
    if (!modelPath.isEmpty())
    {
        auto* mdl = static_cast<tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel")));
        if (!mdl)
        {
            components.add<tescomponents::TESModel_Component>();
            mdl = static_cast<tescomponents::TESModel_Component*>(
                components.findByName(QStringLiteral("TESModel")));
        }
        if (mdl)
            mdl->modelPath = modelPath;
    }
}

void setNpcAggression(NpcRecord& npc, quint8 aggression)
{
    if (auto* ai = static_cast<tescomponents::TESAIForm_Component*>(
            npc.components.findByName(QStringLiteral("TESAIForm"))))
    {
        ai->aggression = aggression;
        ai->confidence = 3;
        ai->morality = (aggression >= 2) ? 0 : 2;
        ai->disposition = (aggression >= 2) ? 0 : 60;
    }
}

// Helper to add a placed REFR to both Data and its parent CELL cleanly.
void addPlacedRef(Data& data,
                  quint32& nextId,
                  quint32 cellFormId,
                  const QString& editorId,
                  quint32 baseFormId,
                  float x, float y, float z,
                  float rx = 0.0f, float ry = 0.0f, float rz = 0.0f,
                  float scale = 1.0f,
                  const QByteArray& xtelPayload = QByteArray(),
                  quint32 explicitFormId = 0)
{
    RefrRecord refr;
    refr.blank();
    refr.formId = (explicitFormId != 0) ? explicitFormId : nextId++;
    refr.editorId = editorId;
    refr.baseId = baseFormId;
    refr.posX = x;
    refr.posY = y;
    refr.posZ = z;
    refr.rotX = rx;
    refr.rotY = ry;
    refr.rotZ = rz;
    refr.scale = scale;

    if (auto* comp = static_cast<tescomponents::BGSRefData_Component*>(
            refr.components.findByName(QStringLiteral("BGSRefData"))))
    {
        comp->hasName = true;
        comp->hasData = true;
        comp->dataFloats = 6;
    }

    if (!refr.editorId.isEmpty())
        refr.loadOrder.append(NAME('EDID'));
    refr.loadOrder.append(NAME('NAME'));
    refr.loadOrder.append(NAME('DATA'));
    if (scale != 1.0f)
        refr.loadOrder.append(NAME('XSCL'));
    if (!xtelPayload.isEmpty())
    {
        refr.rawSubRecords.append(RawSubRecord{ NAME('XTEL'), xtelPayload });
        refr.loadOrder.append(NAME('XTEL'));
    }

    data.addRef(refr);
    data.setRefrParentCell(refr.formId, cellFormId);
}

// TES3 helpers
QByteArray makeTes3FixedString(const QString& s, int width)
{
    QByteArray out(width, '\0');
    const QByteArray utf = s.toUtf8();
    std::memcpy(out.data(), utf.constData(), static_cast<size_t>(qMin(utf.size(), width)));
    return out;
}

void addTes3Sub(Tes3Record& rec, NAME tag, const QByteArray& payload)
{
    rec.rawSubRecords.append(RawSubRecord{ tag, payload });
    rec.loadOrder.append(tag);
}

void initTes3NamedRecord(Tes3Record& rec, NAME code, quint32 formId, const QString& editorId)
{
    rec.blank();
    rec.code = code;
    rec.formId = formId;
    rec.editorId = editorId;
    if (!editorId.isEmpty())
    {
        rec.nameIndex = 0;
        rec.nameRaw = makeZBytes(editorId);
        rec.loadOrder.append(NAME('NAME'));
    }
}

void appendTes3CellPlacedRef(Tes3Record& cell,
                              quint32 refNum,
                              const QString& baseId,
                              float x, float y, float z,
                              float rx = 0.0f, float ry = 0.0f, float rz = 0.0f,
                              const QString& destCell = QString(),
                              float destX = 0.0f, float destY = 0.0f, float destZ = 0.0f,
                              float destRz = 0.0f)
{
    QByteArray frmr(4, '\0');
    std::memcpy(frmr.data(), &refNum, 4);
    addTes3Sub(cell, NAME('FRMR'), frmr);
    addTes3Sub(cell, NAME('NAME'), makeZBytes(baseId));

    QByteArray posData(24, '\0');
    float vals[6] = { x, y, z, rx, ry, rz };
    std::memcpy(posData.data(), vals, 24);
    addTes3Sub(cell, NAME('DATA'), posData);

    if (!destCell.isEmpty())
    {
        QByteArray dodt(24, '\0');
        float dvals[6] = { destX, destY, destZ, 0.0f, 0.0f, destRz };
        std::memcpy(dodt.data(), dvals, 24);
        addTes3Sub(cell, NAME('DODT'), dodt);
        addTes3Sub(cell, NAME('DNAM'), makeZBytes(destCell));
    }
}

struct Tes3SpecItem
{
    QString editorId;
    QString fullName;
    QString modelPath;
    float weight = 1.0f;
    quint32 value = 10;
    quint16 damageOrRating = 10;
    quint32 cost = 15;
    quint8 aggression = 0;
};

void addTes3Stat(Data& data, const QString& editorId, const QString& modelPath)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('STAT'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    rec.parseComponents();
    data.tes3CollectionFor(NAME('STAT'))->add(rec);
}

void addTes3Door(Data& data, const QString& editorId, const QString& fullName, const QString& modelPath)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('DOOR'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(fullName));
    rec.parseComponents();
    data.tes3CollectionFor(NAME('DOOR'))->add(rec);
}

void addTes3Weap(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('WEAP'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray wpdt(32, '\0');
    std::memcpy(wpdt.data() + 0, &item.weight, 4);
    std::memcpy(wpdt.data() + 4, &item.value, 4);
    quint16 type = 1;
    quint16 health = 200;
    float speed = 1.1f;
    float reach = 1.0f;
    std::memcpy(wpdt.data() + 8, &type, 2);
    std::memcpy(wpdt.data() + 10, &health, 2);
    std::memcpy(wpdt.data() + 12, &speed, 4);
    std::memcpy(wpdt.data() + 16, &reach, 4);
    quint8 dmg = static_cast<quint8>(qMin<quint16>(item.damageOrRating, 250));
    wpdt[22] = static_cast<char>(dmg);
    wpdt[23] = static_cast<char>(dmg + 4);
    addTes3Sub(rec, NAME('WPDT'), wpdt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('WEAP'))->add(rec);
}

void addTes3Armo(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('ARMO'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray aodt(24, '\0');
    quint32 type = 1; // Cuirass
    std::memcpy(aodt.data() + 0, &type, 4);
    std::memcpy(aodt.data() + 4, &item.weight, 4);
    std::memcpy(aodt.data() + 8, &item.value, 4);
    quint32 health = 250;
    quint32 rating = item.damageOrRating;
    std::memcpy(aodt.data() + 16, &health, 4);
    std::memcpy(aodt.data() + 20, &rating, 4);
    addTes3Sub(rec, NAME('AODT'), aodt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('ARMO'))->add(rec);
}

void addTes3Alch(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('ALCH'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray aldt(12, '\0');
    std::memcpy(aldt.data() + 0, &item.weight, 4);
    std::memcpy(aldt.data() + 4, &item.value, 4);
    addTes3Sub(rec, NAME('ALDT'), aldt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('ALCH'))->add(rec);
}

void addTes3Spel(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('SPEL'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray spdt(12, '\0');
    quint32 type = 0;
    quint32 cost = item.cost;
    std::memcpy(spdt.data() + 0, &type, 4);
    std::memcpy(spdt.data() + 4, &cost, 4);
    addTes3Sub(rec, NAME('SPDT'), spdt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('SPEL'))->add(rec);
}

void addTes3Cont(Data& data,
                 const QString& editorId,
                 const QString& fullName,
                 const QString& modelPath,
                 const QVector<QPair<QString, qint32>>& items)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('CONT'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(fullName));
    QByteArray cndt(4, '\0');
    float cap = 200.0f;
    std::memcpy(cndt.data(), &cap, 4);
    addTes3Sub(rec, NAME('CNDT'), cndt);
    QByteArray flag(4, '\0');
    quint32 fl = 8;
    std::memcpy(flag.data(), &fl, 4);
    addTes3Sub(rec, NAME('FLAG'), flag);
    for (const auto& entry : items)
    {
        QByteArray npco(36, '\0');
        std::memcpy(npco.data(), &entry.second, 4);
        const QByteArray nameBytes = makeTes3FixedString(entry.first, 32);
        std::memcpy(npco.data() + 4, nameBytes.constData(), 32);
        addTes3Sub(rec, NAME('NPCO'), npco);
    }
    rec.parseComponents();
    data.tes3CollectionFor(NAME('CONT'))->add(rec);
}

void addTes3Npc(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('NPC_'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    addTes3Sub(rec, NAME('RNAM'), makeZBytes(QStringLiteral("Outlander")));
    addTes3Sub(rec, NAME('CNAM'), makeZBytes(QStringLiteral("Explorer")));
    QByteArray npdt(52, '\0');
    qint16 level = 5;
    std::memcpy(npdt.data() + 0, &level, 2);
    qint16 hp = (item.aggression >= 2) ? 120 : 100;
    std::memcpy(npdt.data() + 40, &hp, 2);
    addTes3Sub(rec, NAME('NPDT'), npdt);
    QByteArray aidt(12, '\0');
    aidt[0] = static_cast<char>(item.aggression);
    addTes3Sub(rec, NAME('AIDT'), aidt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('NPC_'))->add(rec);
}

void addTes3DialAndInfo(Data& data,
                        const QString& topicId,
                        const QString& infoId,
                        const QString& responseText,
                        const QString& scriptFragment)
{
    Tes3Record dial;
    initTes3NamedRecord(dial, NAME('DIAL'), data.nextTes3FormId(), topicId);
    QByteArray ddata(1, '\0');
    addTes3Sub(dial, NAME('DATA'), ddata);
    dial.parseComponents();
    data.tes3CollectionFor(NAME('DIAL'))->add(dial);

    Tes3Record info;
    info.blank();
    info.code = NAME('INFO');
    info.formId = data.nextTes3FormId();
    addTes3Sub(info, NAME('INAM'), makeZBytes(infoId));
    addTes3Sub(info, NAME('PNAM'), QByteArray(1, '\0'));
    addTes3Sub(info, NAME('NNAM'), QByteArray(1, '\0'));
    addTes3Sub(info, NAME('DATA'), QByteArray(12, '\0'));
    addTes3Sub(info, NAME('NAME'), makeZBytes(responseText));
    if (!scriptFragment.isEmpty())
        addTes3Sub(info, NAME('BNAM'), makeZBytes(scriptFragment));
    info.parseComponents();
    data.tes3CollectionFor(NAME('INFO'))->add(info);
}

void addTes3Scpt(Data& data, const QString& editorId, const QString& scriptText)
{
    Tes3Record rec;
    rec.blank();
    rec.code = NAME('SCPT');
    rec.formId = data.nextTes3FormId();
    rec.editorId = editorId;
    QByteArray schd(52, '\0');
    const QByteArray nm = makeTes3FixedString(editorId, 32);
    std::memcpy(schd.data(), nm.constData(), 32);
    const quint32 textSize = static_cast<quint32>(scriptText.toUtf8().size());
    std::memcpy(schd.data() + 44, &textSize, 4);
    addTes3Sub(rec, NAME('SCHD'), schd);
    addTes3Sub(rec, NAME('SCTX'), scriptText.toUtf8());
    rec.parseComponents();
    data.tes3CollectionFor(NAME('SCPT'))->add(rec);
}

void addTes3Glob(Data& data, const QString& editorId, float val)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('GLOB'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('FNAM'), QByteArray("f", 1));
    QByteArray fltv(4, '\0');
    std::memcpy(fltv.data(), &val, 4);
    addTes3Sub(rec, NAME('FLTV'), fltv);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('GLOB'))->add(rec);
}

float sampleTes3CenterLandHeight(Data& data, float localX, float localY, float fallbackZ)
{
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!lands)
        return fallbackZ;
    for (int i = 0; i < lands->size(); ++i)
    {
        const Tes3Record& land = lands->getRecord(i).get();
        bool isOrigin = false;
        const RawSubRecord* vhgt = nullptr;
        for (const RawSubRecord& raw : land.rawSubRecords)
        {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8)
            {
                qint32 gx = 0, gy = 0;
                std::memcpy(&gx, raw.data.constData(), 4);
                std::memcpy(&gy, raw.data.constData() + 4, 4);
                isOrigin = (gx == 0 && gy == 0);
            }
            else if (raw.name == NAME('VHGT') && raw.data.size() >= 4 + 65 * 65)
            {
                vhgt = &raw;
            }
        }
        if (!isOrigin || !vhgt)
            continue;
        float rowUnits = 0.0f;
        std::memcpy(&rowUnits, vhgt->data.constData(), 4);
        QVector<float> heights(65 * 65);
        for (int y = 0; y < 65; ++y)
        {
            rowUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * 65]));
            float colUnits = rowUnits;
            heights[y * 65] = colUnits * 8.0f;
            for (int x = 1; x < 65; ++x)
            {
                colUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * 65 + x]));
                heights[y * 65 + x] = colUnits * 8.0f;
            }
        }
        const float fx = std::clamp(localX / 128.0f, 0.0f, 64.0f);
        const float fy = std::clamp(localY / 128.0f, 0.0f, 64.0f);
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(std::floor(fy));
        const int x1 = (std::min)(x0 + 1, 64);
        const int y1 = (std::min)(y0 + 1, 64);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const float top = heights[y0 * 65 + x0] + (heights[y0 * 65 + x1] - heights[y0 * 65 + x0]) * tx;
        const float bot = heights[y1 * 65 + x0] + (heights[y1 * 65 + x1] - heights[y1 * 65 + x0]) * tx;
        return top + (bot - top) * ty;
    }
    return fallbackZ;
}

bool appendStarterTes5Exterior(Data& data,
                               const GameTemplateConfig& config,
                               quint32 hubCellFormId,
                               quint32 doorBaseFormId,
                               quint32 landmarkBaseFormId,
                               quint32 coverOrBeaconFormId,
                               quint32 naturalAFormId,
                               quint32 naturalBFormId,
                               quint32 outdoorEnemyFormId,
                               GameTemplateResult& result)
{
    auto fail = [&](const QString& message) {
        result.ok = false;
        result.error = message;
        return false;
    };
    const bool isFantasy = (config.kind != GameTemplateKind::SciFiShooterStarter);
    const QString prefix = isFantasy ? QStringLiteral("Starter_Sunforge") : QStringLiteral("Starter_Orbital");
    const QString groundLtexId = prefix + QStringLiteral("_GroundLtex");
    const QString roadLtexId = prefix + QStringLiteral("_RoadLtex");
    const QString cliffLtexId = prefix + QStringLiteral("_CliffLtex");
    const QString accentLtexId = prefix + QStringLiteral("_AccentLtex");
    const QString groundStem = isFantasy ? QStringLiteral("grass")       : QStringLiteral("desert_sand");
    const QString roadStem   = isFantasy ? QStringLiteral("cobble_road") : QStringLiteral("desert_road");
    const QString cliffStem  = isFantasy ? QStringLiteral("rock_cliff")  : QStringLiteral("basalt_cliff");
    const QString accentStem = isFantasy ? QStringLiteral("snow")        : QStringLiteral("ochre_dune");
    auto addTxstAndLtex = [&](const QString& editorId, const QString& stem) -> bool {
        const QString txstId = editorId + QStringLiteral("_Txst");
        const QString diffusePath = QStringLiteral("textures\\openck_starter\\%1.dds").arg(stem);
        const QString normalPath = QStringLiteral("textures\\openck_starter\\%1_n.dds").arg(stem);

        quint32 txstFormId = 0;
        const int existingTxst = data.getTxstCollection().searchId(txstId);
        if (existingTxst >= 0)
        {
            txstFormId = data.getTxstCollection().getRecord(existingTxst).get().formId;
        }
        else
        {
            TextureSetRecord txst;
            txst.blank();
            txst.editorId = txstId;
            txst.formId = data.createNewRecord(CkId::Type_Txst_, txstId);
            txst.rawSubRecords.append(RawSubRecord{ NAME('TX00'), makeZBytes(diffusePath) });
            txst.rawSubRecords.append(RawSubRecord{ NAME('TX01'), makeZBytes(normalPath) });
            data.getTxstCollection().add(txst);
            txstFormId = txst.formId;
        }

        LtexRecord ltex;
        ltex.blank();
        ltex.editorId = editorId;
        ltex.formId = data.createNewRecord(CkId::Type_Ltex_, editorId);
        ltex.iconPath.clear();
        QByteArray tnam(4, '\0');
        std::memcpy(tnam.data(), &txstFormId, 4);
        ltex.rawSubRecords.append(RawSubRecord{ NAME('TNAM'), tnam });
        return data.addLtex(ltex);
    };
    if (!addTxstAndLtex(groundLtexId, groundStem) || !addTxstAndLtex(roadLtexId, roadStem) ||
        !addTxstAndLtex(cliffLtexId, cliffStem) || !addTxstAndLtex(accentLtexId, accentStem))
        return fail(QStringLiteral("failed to register starter terrain LTEX/TXST records"));

    ProceduralLandscapeOptions procOpts;
    procOpts.worldspaceEditorId = prefix + QStringLiteral("World");
    procOpts.displayName = isFantasy ? QStringLiteral("Sunforge Vale") : QStringLiteral("Orbital Rim");
    procOpts.format = WorldspaceFormat::Tes5SkyrimSe;
    procOpts.gridSize = 3;
    procOpts.createWorldspaceIfMissing = true;
    procOpts.biome = isFantasy ? ProceduralBiome::TemperateValley : ProceduralBiome::DesertAshland;
    procOpts.seed = isFantasy ? 0x5053554eull : 0x4f524249ull;
    procOpts.baseGroundHeight = 256.0f;
    procOpts.waterHeight = 0.0f;
    procOpts.elevationScale = isFantasy ? 0.90f : 0.85f;
    procOpts.erosionIterations = 6;
    procOpts.carveRiverOrCoast = true;
    procOpts.generateRoad = true;
    procOpts.roadWidth = 224.0f;
    procOpts.roadFalloff = 192.0f;
    procOpts.defaultGroundLtex = groundLtexId;
    procOpts.roadLtex = roadLtexId;
    procOpts.cliffLtex = cliffLtexId;
    procOpts.accentLtex = accentLtexId;
    procOpts.scatterFoliage = true;
    procOpts.scatterCount = 120;
    procOpts.scatterMinSpacing = 192.0f;
    procOpts.scatterMinScale = 0.85f;
    procOpts.scatterMaxScale = 1.25f;
    procOpts.bakeNavMesh = true;
    if (isFantasy)
    {
        procOpts.scatterProps = {
            BaseObjectRef{ 0, QStringLiteral("Starter_PineTree") },
            BaseObjectRef{ 0, QStringLiteral("Starter_PineTree") },
            BaseObjectRef{ 0, QStringLiteral("Starter_Boulder") },
            BaseObjectRef{ 0, QStringLiteral("Starter_LanternPost") }
        };
    }
    else
    {
        procOpts.scatterProps = {
            BaseObjectRef{ 0, QStringLiteral("Starter_CoverBarrier") },
            BaseObjectRef{ 0, QStringLiteral("Starter_RockSpire") },
            BaseObjectRef{ 0, QStringLiteral("Starter_SciPylon") }
        };
    }

    ProceduralLandscapeResult procResult;
    if (!ProceduralLandscapeGenerator::generate(data, procOpts, nullptr, &procResult))
        return fail(QStringLiteral("starter procedural exterior failed: %1").arg(procResult.error));

    quint32 centerCellFormId = 0;
    for (int i = 0; i < procResult.cellGrids.size(); ++i)
    {
        if (procResult.cellGrids.at(i).first == 0 && procResult.cellGrids.at(i).second == 0)
        {
            centerCellFormId = procResult.cellFormIds.at(i);
            break;
        }
    }
    if (centerCellFormId == 0)
        return fail(QStringLiteral("starter exterior worldspace has no cell (0,0)"));
    result.exteriorWorldEditorId = procOpts.worldspaceEditorId;
    result.exteriorStartCellEditorId = procOpts.worldspaceEditorId + QStringLiteral("_Cell_0_0");

    // Pick a guaranteed dry spot inside cell (0,0) for the hub entrance gate.
    const LandRecord* centerLand = nullptr;
    const IdCollection<LandRecord>& lands = data.getLandCollection();
    for (int i = 0; i < lands.size(); ++i)
    {
        const LandRecord& land = lands.getRecord(i).get();
        if (land.cellX == 0 && land.cellY == 0)
        {
            centerLand = &land;
            break;
        }
    }
    auto sampleCenterZ = [&](float x, float y) -> float {
        if (!centerLand)
            return procOpts.baseGroundHeight;
        return centerLand->sampleHeight(std::clamp(x / 4096.0f, 0.0f, 1.0f),
                                        std::clamp(y / 4096.0f, 0.0f, 1.0f));
    };

    float gateX = 2048.0f;
    float gateY = 2048.0f;
    float gateZ = sampleCenterZ(gateX, gateY);
    if (gateZ < procOpts.waterHeight + 32.0f)
    {
        for (float candY : { 1024.0f, 2048.0f, 3072.0f })
        {
            for (float candX : { 1024.0f, 2048.0f, 3072.0f })
            {
                const float z = sampleCenterZ(candX, candY);
                if (z > gateZ)
                {
                    gateX = candX;
                    gateY = candY;
                    gateZ = z;
                }
            }
        }
    }

    RefrRecord extDoor;
    extDoor.blank();
    extDoor.formId = data.createNewRecord(CkId::Type_Refr_, QStringLiteral("Starter_ExteriorGateRef"));
    extDoor.editorId = QStringLiteral("Starter_ExteriorGateRef");
    extDoor.baseId = doorBaseFormId;
    extDoor.posX = gateX;
    extDoor.posY = gateY;
    extDoor.posZ = gateZ;
    extDoor.scale = 1.0f;
    if (!data.addRef(extDoor))
        return fail(QStringLiteral("failed to place starter exterior gate"));
    data.setRefrParentCell(extDoor.formId, centerCellFormId);

    // Place flanking outdoor landmarks & an outdoor scout encounter near the gate.
    auto placeExtRef = [&](const QString& edid, quint32 baseId, float x, float y, float yaw = 0.0f) {
        if (baseId == 0)
            return;
        RefrRecord r;
        r.blank();
        r.formId = data.createNewRecord(CkId::Type_Refr_, edid);
        r.editorId = edid;
        r.baseId = baseId;
        r.posX = x;
        r.posY = y;
        r.posZ = sampleCenterZ(x, y);
        r.rotZ = yaw;
        r.scale = 1.0f;
        if (data.addRef(r))
            data.setRefrParentCell(r.formId, centerCellFormId);
    };
    placeExtRef(QStringLiteral("Starter_GateLandmarkLRef"), landmarkBaseFormId, gateX - 180.0f, gateY + 140.0f, 0.0f);
    placeExtRef(QStringLiteral("Starter_GateLandmarkRRef"), landmarkBaseFormId, gateX + 180.0f, gateY + 140.0f, kPi);
    placeExtRef(QStringLiteral("Starter_GateOutpostPropRef"), coverOrBeaconFormId, gateX, gateY + 340.0f, 0.0f);
    placeExtRef(QStringLiteral("Starter_GateFlankCoverLRef"), coverOrBeaconFormId, gateX - 240.0f, gateY + 380.0f, 0.35f);
    placeExtRef(QStringLiteral("Starter_GateFlankCoverRRef"), coverOrBeaconFormId, gateX + 240.0f, gateY + 380.0f, -0.35f);
    placeExtRef(QStringLiteral("Starter_GateGrove1Ref"), naturalAFormId, gateX - 420.0f, gateY + 260.0f, 0.4f);
    placeExtRef(QStringLiteral("Starter_GateGrove2Ref"), naturalAFormId, gateX + 430.0f, gateY + 310.0f, 1.8f);
    placeExtRef(QStringLiteral("Starter_GateGrove3Ref"), naturalAFormId, gateX - 300.0f, gateY + 620.0f, 2.7f);
    placeExtRef(QStringLiteral("Starter_GateGrove4Ref"), naturalAFormId, gateX + 340.0f, gateY + 660.0f, 0.9f);
    placeExtRef(QStringLiteral("Starter_GateRock1Ref"), naturalBFormId, gateX - 260.0f, gateY + 180.0f, 1.1f);
    placeExtRef(QStringLiteral("Starter_GateRock2Ref"), naturalBFormId, gateX + 320.0f, gateY + 220.0f, 2.3f);
    placeExtRef(QStringLiteral("Starter_ExteriorScoutRef"), outdoorEnemyFormId, gateX + 120.0f, gateY + 540.0f, kPi);

    RefrRecord intDoor;
    intDoor.blank();
    intDoor.formId = data.createNewRecord(CkId::Type_Refr_, QStringLiteral("Starter_HubGateRef"));
    intDoor.editorId = QStringLiteral("Starter_HubGateRef");
    intDoor.baseId = doorBaseFormId;
    intDoor.posX = -480.0f;
    intDoor.posY = -450.0f;
    intDoor.posZ = 0.0f;
    intDoor.scale = 1.0f;
    if (!data.addRef(intDoor))
        return fail(QStringLiteral("failed to place starter interior gate"));
    data.setRefrParentCell(intDoor.formId, hubCellFormId);

    DoorLinkOptions linkOptions;
    linkOptions.arrivalOffset = 128.0f;
    linkOptions.bidirectional = true;
    DoorLinkResult linkResult;
    if (!linkDoorsBidirectional(data,
                                DoorRef{ centerCellFormId, extDoor.formId, {}, -1 },
                                DoorRef{ hubCellFormId, intDoor.formId, {}, -1 },
                                linkOptions, nullptr, &linkResult))
        return fail(QStringLiteral("starter door link failed: %1").arg(linkResult.error));
    return true;
}

bool appendStarterTes3Exterior(Data& data,
                               const GameTemplateConfig& config,
                               const QString& hubCellEditorId,
                               const QString& doorBaseEditorId,
                               const QString& landmarkEditorId,
                               GameTemplateResult& result)
{
    auto fail = [&](const QString& message) {
        result.ok = false;
        result.error = message;
        return false;
    };
    const bool isFantasy = (config.kind != GameTemplateKind::SciFiShooterStarter);
    const QString prefix = isFantasy ? QStringLiteral("Starter_Sunforge") : QStringLiteral("Starter_Orbital");
    const QString groundLtexId = prefix + QStringLiteral("_GroundLtex");
    const QString roadLtexId = prefix + QStringLiteral("_RoadLtex");
    const QString cliffLtexId = prefix + QStringLiteral("_CliffLtex");
    const QString accentLtexId = prefix + QStringLiteral("_AccentLtex");
    const QString groundStem = isFantasy ? QStringLiteral("grass")       : QStringLiteral("desert_sand");
    const QString roadStem   = isFantasy ? QStringLiteral("cobble_road") : QStringLiteral("desert_road");
    const QString cliffStem  = isFantasy ? QStringLiteral("rock_cliff")  : QStringLiteral("basalt_cliff");
    const QString accentStem = isFantasy ? QStringLiteral("snow")        : QStringLiteral("ochre_dune");
    auto addLtex = [&](const QString& editorId, int index, const QString& stem) -> bool {
        Tes3Record ltex;
        initTes3NamedRecord(ltex, NAME('LTEX'), data.nextTes3FormId(), editorId);
        QByteArray intv(4, '\0');
        std::memcpy(intv.data(), &index, 4);
        addTes3Sub(ltex, NAME('INTV'), intv);
        const QString texPath = QStringLiteral("textures\\openck_starter\\%1.dds").arg(stem);
        addTes3Sub(ltex, NAME('DATA'), makeZBytes(texPath));
        ltex.parseComponents();
        if (IdCollection<Tes3Record>* ltexes = data.tes3CollectionFor(NAME('LTEX')))
            ltexes->add(ltex);
        return true;
    };
    if (!addLtex(groundLtexId, 1, groundStem) || !addLtex(roadLtexId, 2, roadStem) ||
        !addLtex(cliffLtexId, 3, cliffStem) || !addLtex(accentLtexId, 4, accentStem))
        return fail(QStringLiteral("failed to register starter TES3 terrain LTEX records"));

    ProceduralLandscapeOptions procOpts;
    procOpts.worldspaceEditorId = prefix + QStringLiteral("World");
    procOpts.displayName = isFantasy ? QStringLiteral("Sunforge Vale") : QStringLiteral("Orbital Rim");
    procOpts.format = WorldspaceFormat::Tes3Morrowind;
    procOpts.gridSize = 3;
    procOpts.createWorldspaceIfMissing = true;
    procOpts.biome = isFantasy ? ProceduralBiome::TemperateValley : ProceduralBiome::DesertAshland;
    procOpts.seed = isFantasy ? 0x5053554eull : 0x4f524249ull;
    procOpts.baseGroundHeight = 256.0f;
    procOpts.waterHeight = 0.0f;
    procOpts.elevationScale = isFantasy ? 0.90f : 0.85f;
    procOpts.erosionIterations = 4;
    procOpts.carveRiverOrCoast = true;
    procOpts.generateRoad = true;
    procOpts.roadWidth = 224.0f;
    procOpts.roadFalloff = 192.0f;
    procOpts.defaultGroundLtex = QStringLiteral("1");
    procOpts.roadLtex = QStringLiteral("2");
    procOpts.cliffLtex = QStringLiteral("3");
    procOpts.accentLtex = QStringLiteral("4");
    procOpts.scatterFoliage = true;
    procOpts.scatterCount = 90;
    procOpts.scatterMinSpacing = 256.0f;
    procOpts.bakeNavMesh = true;
    if (isFantasy)
    {
        procOpts.scatterProps = {
            BaseObjectRef{ 0, QStringLiteral("Starter_PineTree") },
            BaseObjectRef{ 0, QStringLiteral("Starter_Boulder") },
            BaseObjectRef{ 0, QStringLiteral("Starter_LanternPost") }
        };
    }
    else
    {
        procOpts.scatterProps = {
            BaseObjectRef{ 0, QStringLiteral("Starter_CoverBarrier") },
            BaseObjectRef{ 0, QStringLiteral("Starter_RockSpire") },
            BaseObjectRef{ 0, QStringLiteral("Starter_SciPylon") }
        };
    }

    ProceduralLandscapeResult procResult;
    if (!ProceduralLandscapeGenerator::generate(data, procOpts, nullptr, &procResult))
        return fail(QStringLiteral("starter TES3 procedural exterior failed: %1").arg(procResult.error));
    result.exteriorWorldEditorId = procOpts.worldspaceEditorId;
    result.exteriorStartCellEditorId = procOpts.worldspaceEditorId + QStringLiteral("_Cell_0_0");

    IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
    if (!cells)
        return fail(QStringLiteral("TES3 CELL collection missing"));
    const QString centerCellEditorId = procOpts.worldspaceEditorId + QStringLiteral("_Cell_0_0");
    int hubIndex = -1;
    int extIndex = -1;
    for (int i = 0; i < cells->size(); ++i)
    {
        const Tes3Record& cell = cells->getRecord(i).get();
        if (cell.editorId == hubCellEditorId)
            hubIndex = i;
        else if (cell.editorId == centerCellEditorId)
            extIndex = i;
    }
    if (hubIndex < 0 || extIndex < 0)
        return fail(QStringLiteral("starter TES3 interior/exterior cells missing for door link"));

    const quint32 hubCellFormId = cells->getRecord(hubIndex).get().formId;
    const quint32 extCellFormId = cells->getRecord(extIndex).get().formId;

    float gateX = 4096.0f;
    float gateY = 4096.0f;
    float gateZ = sampleTes3CenterLandHeight(data, gateX, gateY, procOpts.baseGroundHeight);
    if (gateZ < procOpts.waterHeight + 32.0f)
    {
        for (float candY : { 2048.0f, 4096.0f, 6144.0f })
        {
            for (float candX : { 2048.0f, 4096.0f, 6144.0f })
            {
                const float z = sampleTes3CenterLandHeight(data, candX, candY, procOpts.baseGroundHeight);
                if (z > gateZ)
                {
                    gateX = candX;
                    gateY = candY;
                    gateZ = z;
                }
            }
        }
    }

    const int extRefIndex = data.tes3CellRefs(extCellFormId).size();
    Tes3Record extCellAfter = cells->getRecord(extIndex).get();
    appendTes3CellPlacedRef(extCellAfter, static_cast<quint32>(extRefIndex + 1), doorBaseEditorId,
                            gateX, gateY, gateZ);
    if (!landmarkEditorId.isEmpty())
    {
        const float lmZ1 = sampleTes3CenterLandHeight(data, gateX - 180.0f, gateY + 120.0f, gateZ);
        const float lmZ2 = sampleTes3CenterLandHeight(data, gateX + 180.0f, gateY + 120.0f, gateZ);
        appendTes3CellPlacedRef(extCellAfter, static_cast<quint32>(extRefIndex + 2), landmarkEditorId,
                                gateX - 180.0f, gateY + 120.0f, lmZ1);
        appendTes3CellPlacedRef(extCellAfter, static_cast<quint32>(extRefIndex + 3), landmarkEditorId,
                                gateX + 180.0f, gateY + 120.0f, lmZ2);
    }
    extCellAfter.parseComponents();
    cells->getRecord(extIndex).setModified(extCellAfter);

    const int hubRefIndex = data.tes3CellRefs(hubCellFormId).size();
    Tes3Record hubCellAfter = cells->getRecord(hubIndex).get();
    appendTes3CellPlacedRef(hubCellAfter, static_cast<quint32>(hubRefIndex + 1), doorBaseEditorId,
                            -480.0f, -450.0f, 0.0f);
    hubCellAfter.parseComponents();
    cells->getRecord(hubIndex).setModified(hubCellAfter);

    DoorLinkOptions linkOptions;
    linkOptions.arrivalOffset = 128.0f;
    linkOptions.bidirectional = true;
    DoorLinkResult linkResult;
    if (!linkDoorsBidirectional(data,
                                DoorRef{ hubCellFormId, 0, {}, hubRefIndex },
                                DoorRef{ extCellFormId, 0, {}, extRefIndex },
                                linkOptions, nullptr, &linkResult))
        return fail(QStringLiteral("starter TES3 door link failed: %1").arg(linkResult.error));
    return true;
}

void populateTes3(Data& data, const GameTemplateConfig& config, GameTemplateResult& result)
{
    if (config.kind == GameTemplateKind::BlankOriginal)
    {
        addTes3Stat(data, QStringLiteral("Starter_SanctumFloor"), QStringLiteral("meshes/openck_starter/keep_floor.nif"));
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), QStringLiteral("Starter_Sanctum"));
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        appendTes3CellPlacedRef(cell, 1, QStringLiteral("Starter_SanctumFloor"), 0.0f, 0.0f, 0.0f);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
        result.startCellEditorId = QStringLiteral("Starter_Sanctum");
        result.ok = true;
        return;
    }

    const bool isFantasy = (config.kind == GameTemplateKind::FantasyRpgStarter);
    const QString hubCell = isFantasy ? QStringLiteral("Starter_SunforgeKeep") : QStringLiteral("Starter_OrbitalDeck");
    const QString dungeonCell = isFantasy ? QStringLiteral("Starter_IronvaultCatacomb") : QStringLiteral("Starter_ReactorCore");
    result.startCellEditorId = hubCell;

    // Statics
    addTes3Stat(data, QStringLiteral("Starter_KeepFloor"), QStringLiteral("meshes/openck_starter/keep_floor.nif"));
    addTes3Stat(data, QStringLiteral("Starter_KeepWall"), QStringLiteral("meshes/openck_starter/keep_wall.nif"));
    addTes3Stat(data, QStringLiteral("Starter_KeepPillar"), QStringLiteral("meshes/openck_starter/pillar.nif"));
    addTes3Stat(data,
                isFantasy ? QStringLiteral("Starter_SunforgeBeacon") : QStringLiteral("Starter_ReactorCoreProp"),
                isFantasy ? QStringLiteral("meshes/openck_starter/sunforge_beacon.nif") : QStringLiteral("meshes/openck_starter/reactor_core.nif"));
    if (isFantasy)
    {
        addTes3Stat(data, QStringLiteral("Starter_PineTree"), QStringLiteral("meshes/openck_starter/pine_tree.nif"));
        addTes3Stat(data, QStringLiteral("Starter_Boulder"), QStringLiteral("meshes/openck_starter/boulder.nif"));
        addTes3Stat(data, QStringLiteral("Starter_LanternPost"), QStringLiteral("meshes/openck_starter/lantern_post.nif"));
    }
    else
    {
        addTes3Stat(data, QStringLiteral("Starter_CoverBarrier"), QStringLiteral("meshes/openck_starter/cover_barrier.nif"));
        addTes3Stat(data, QStringLiteral("Starter_RockSpire"), QStringLiteral("meshes/openck_starter/rock_spire.nif"));
        addTes3Stat(data, QStringLiteral("Starter_SciPylon"), QStringLiteral("meshes/openck_starter/sci_pylon.nif"));
    }

    // Doors
    const QString doorA = isFantasy ? QStringLiteral("Starter_KeepToCatacombDoor") : QStringLiteral("Starter_DeckToReactorDoor");
    const QString doorB = isFantasy ? QStringLiteral("Starter_CatacombToKeepDoor") : QStringLiteral("Starter_ReactorToDeckDoor");
    addTes3Door(data, doorA, isFantasy ? QStringLiteral("Ironvault Gate") : QStringLiteral("Reactor Airlock"), QStringLiteral("meshes/openck_starter/door_arch.nif"));
    addTes3Door(data, doorB, isFantasy ? QStringLiteral("Sunforge Ascent") : QStringLiteral("Command Airlock"), QStringLiteral("meshes/openck_starter/door_arch.nif"));

    // Weapons, Armor, Alchemy, Spells
    const QString weap1 = isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine");
    const QString weap2 = isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm");
    const QString armo1 = isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig");
    const QString alch1 = isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit");
    const QString spel1 = isFantasy ? QStringLiteral("Starter_SparkBolt") : QStringLiteral("Starter_ShieldSurge");
    const QString cont1 = isFantasy ? QStringLiteral("Starter_ArmoryChest") : QStringLiteral("Starter_SupplyLocker");
    const QString npc1 = isFantasy ? QStringLiteral("Starter_ElderAlaric") : QStringLiteral("Starter_CmdrVance");
    const QString npc2 = isFantasy ? QStringLiteral("Starter_MiraVarn") : QStringLiteral("Starter_SynthDrone01");
    const QString npc3 = isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander");

    addTes3Weap(data, { weap1, isFantasy ? QStringLiteral("Sunsteel Blade") : QStringLiteral("Pulse Carbine"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/hero_blade.nif") : QStringLiteral("meshes/openck_starter/pulse_carbine.nif"),
                        3.5f, 120, 18, 0, 0 });
    addTes3Weap(data, { weap2, isFantasy ? QStringLiteral("Runebolt Arbalest") : QStringLiteral("Plasma Sidearm"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/arbalest.nif") : QStringLiteral("meshes/openck_starter/plasma_sidearm.nif"),
                        4.5f, 160, 22, 0, 0 });
    addTes3Armo(data, { armo1, isFantasy ? QStringLiteral("Sunward Cuirass") : QStringLiteral("Vanguard Exo-Rig"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/sunward_cuirass.nif") : QStringLiteral("meshes/openck_starter/exo_rig.nif"),
                        12.0f, 180, 25, 0, 0 });
    addTes3Alch(data, { alch1, isFantasy ? QStringLiteral("Vitality Draught") : QStringLiteral("Nano-Medkit"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/potion_vial.nif") : QStringLiteral("meshes/openck_starter/med_injector.nif"),
                        0.5f, 35, 0, 0, 0 });
    addTes3Spel(data, { spel1, isFantasy ? QStringLiteral("Spark Bolt") : QStringLiteral("Shield Surge"),
                        QString(), 0.0f, 0, 0, 15, 0 });
    addTes3Cont(data, cont1,
                isFantasy ? QStringLiteral("Sunforge Armory Chest") : QStringLiteral("Orbital Supply Locker"),
                QStringLiteral("meshes/openck_starter/crate.nif"),
                { { weap1, 1 }, { armo1, 1 }, { alch1, 2 } });

    addTes3Npc(data, { npc1, isFantasy ? QStringLiteral("Elder Alaric") : QStringLiteral("Cmdr. Vance"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, 0 });
    addTes3Npc(data, { npc2, isFantasy ? QStringLiteral("Mira Varn") : QStringLiteral("Rogue Recon Drone"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, isFantasy ? quint8(0) : quint8(2) });
    addTes3Npc(data, { npc3, isFantasy ? QStringLiteral("Ashblade Marauder") : QStringLiteral("Rogue Unit Prime"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, 2 });

    // Dialogue + Script + Global
    const QString questId = isFantasy ? QStringLiteral("Starter_SunforgeTrial") : QStringLiteral("Starter_ReactorBreach");
    const QString globId = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
    const QString scptId = isFantasy ? QStringLiteral("Starter_BossWatcherScript") : QStringLiteral("Starter_ReactorMonitorScript");

    addTes3DialAndInfo(data,
                       QStringLiteral("Starter_Briefing"),
                       QStringLiteral("Starter_Info_01"),
                       isFantasy
                           ? QStringLiteral("Take the Sunsteel Blade and clear the Ashblade Marauder from the catacombs.")
                           : QStringLiteral("Take this Pulse Carbine and neutralize the Rogue Unit Prime in the Reactor Core."),
                       QStringLiteral("SetStage(\"%1\", 10)\nAddItem(\"%2\", 1)").arg(questId, weap1));

    addTes3Scpt(data, scptId,
                QStringLiteral("scn %1\nshort triggered\nbegin GameMode\nif (triggered == 0)\n    if (GetStage(\"%2\") == 10)\n        if (IsActorDead(\"%3\") == 1)\n            set triggered to 1\n            SetStage(\"%2\", 20)\n            SetGlobalValue(\"%4\", 1)\n            ShowMessage(\"Objective complete! Return to base.\")\n        endif\n    endif\nendif\nend")
                    .arg(scptId, questId, npc3, globId));
    addTes3Glob(data, globId, 0.0f);

    // Hub CELL
    {
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), hubCell);
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        quint32 refNum = 1;
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepFloor"), 0.0f, 0.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepWall"), 0.0f, 600.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepPillar"), -300.0f, 300.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepPillar"), 300.0f, 300.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, npc1, 0.0f, 220.0f, 0.0f, 0.0f, 0.0f, kPi);
        appendTes3CellPlacedRef(cell, refNum++, cont1, 240.0f, 200.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, doorA, 0.0f, 560.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                dungeonCell, 0.0f, -450.0f, 0.0f, 0.0f);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
    }

    // Dungeon CELL
    {
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), dungeonCell);
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        quint32 refNum = 1;
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepFloor"), 0.0f, 0.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepWall"), 0.0f, 600.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, npc3, 0.0f, 260.0f, 0.0f, 0.0f, 0.0f, kPi);
        appendTes3CellPlacedRef(cell, refNum++, doorB, 0.0f, -560.0f, 0.0f, 0.0f, 0.0f, kPi,
                                hubCell, 0.0f, 450.0f, 0.0f, kPi);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
    }

    const QString tes3Landmark = isFantasy ? QStringLiteral("Starter_LanternPost") : QStringLiteral("Starter_SciPylon");
    if (!appendStarterTes3Exterior(data, config, hubCell, doorA, tes3Landmark, result))
        return;

    result.ok = true;
}

} // namespace

QStringList GameTemplate::supportedSchemaNames()
{
    return {
        QStringLiteral("Morrowind (TES3)"),
        QStringLiteral("Oblivion"),
        QStringLiteral("Skyrim"),
        QStringLiteral("Fallout4"),
        QStringLiteral("Starfield")
    };
}

GameFormat::Game GameTemplate::schemaFromIndex(int index)
{
    switch (index)
    {
    case 0: return GameFormat::Game::Morrowind;
    case 1: return GameFormat::Game::Oblivion;
    case 2: return GameFormat::Game::Skyrim;
    case 3: return GameFormat::Game::Fallout4;
    case 4: return GameFormat::Game::Starfield;
    default: return GameFormat::Game::Skyrim;
    }
}

QStringList GameTemplate::ensureStarterMeshes(const QString& dataDir,
                                               GameTemplateKind kind,
                                               QString* errorOut)
{
    QStringList created;
    if (dataDir.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Target Data directory is empty.");
        return created;
    }

    const QString meshRelDir = QStringLiteral("meshes/openck_starter");
    const QString meshAbsDir = QDir(dataDir).filePath(meshRelDir);
    if (!QDir().mkpath(meshAbsDir))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to create mesh directory '%1'.").arg(meshAbsDir);
        return created;
    }

    auto emitMesh = [&](const QString& fileName, const QVector<Nif::TriShape>& shapes) -> bool {
        const QString rel = meshRelDir + QLatin1Char('/') + fileName;
        const QString abs = QDir(dataDir).filePath(rel);
        if (!saveStarterNif(abs, fileName, shapes, errorOut))
            return false;
        created.append(rel);
        return true;
    };

    const bool isSciFi = (kind == GameTemplateKind::SciFiShooterStarter);

    // Cohesive theme palettes (exact filenames & paths preserved across all templates)
    const Nif::Color4 floorBaseCol  = isSciFi ? Nif::Color4{0.20f, 0.24f, 0.29f, 1.0f} : Nif::Color4{0.31f, 0.30f, 0.29f, 1.0f};
    const Nif::Color4 floorTileA    = isSciFi ? Nif::Color4{0.32f, 0.37f, 0.43f, 1.0f} : Nif::Color4{0.46f, 0.45f, 0.42f, 1.0f};
    const Nif::Color4 floorTileB    = isSciFi ? Nif::Color4{0.28f, 0.33f, 0.39f, 1.0f} : Nif::Color4{0.41f, 0.40f, 0.38f, 1.0f};
    const Nif::Color4 floorTrimCol  = isSciFi ? Nif::Color4{0.18f, 0.62f, 0.76f, 1.0f} : Nif::Color4{0.56f, 0.49f, 0.36f, 1.0f};

    const Nif::Color4 wallCoreCol   = isSciFi ? Nif::Color4{0.33f, 0.37f, 0.43f, 1.0f} : Nif::Color4{0.53f, 0.50f, 0.46f, 1.0f};
    const Nif::Color4 wallTrimCol   = isSciFi ? Nif::Color4{0.22f, 0.26f, 0.32f, 1.0f} : Nif::Color4{0.37f, 0.35f, 0.33f, 1.0f};
    const Nif::Color4 wallAccentCol = isSciFi ? Nif::Color4{0.18f, 0.78f, 0.94f, 1.0f} : Nif::Color4{0.62f, 0.52f, 0.34f, 1.0f};

    const Nif::Color4 pillarStone   = isSciFi ? Nif::Color4{0.38f, 0.43f, 0.49f, 1.0f} : Nif::Color4{0.58f, 0.55f, 0.50f, 1.0f};
    const Nif::Color4 pillarTrim    = isSciFi ? Nif::Color4{0.22f, 0.26f, 0.32f, 1.0f} : Nif::Color4{0.38f, 0.36f, 0.34f, 1.0f};
    const Nif::Color4 pillarFlute   = isSciFi ? Nif::Color4{0.26f, 0.31f, 0.38f, 1.0f} : Nif::Color4{0.46f, 0.44f, 0.41f, 1.0f};
    const Nif::Color4 pillarAccent  = isSciFi ? Nif::Color4{0.20f, 0.80f, 0.95f, 1.0f} : Nif::Color4{0.76f, 0.60f, 0.28f, 1.0f};

    // 1. keep_floor.nif (tiled floor slab with recessed border trim)
    {
        Nif::TriShape floorTiles;
        floorTiles.name = QStringLiteral("FloorTiles");
        floorTiles.baseColor = floorTileA;
        constexpr int kTilesPerAxis = 4;
        constexpr float kSpan = 1120.0f;
        constexpr float kStart = -kSpan * 0.5f;
        constexpr float kCell = kSpan / kTilesPerAxis;
        constexpr float kGap = 8.0f;
        for (int ix = 0; ix < kTilesPerAxis; ++ix)
        {
            for (int iy = 0; iy < kTilesPerAxis; ++iy)
            {
                const float x0 = kStart + ix * kCell + kGap;
                const float x1 = kStart + (ix + 1) * kCell - kGap;
                const float y0 = kStart + iy * kCell + kGap;
                const float y1 = kStart + (iy + 1) * kCell - kGap;
                const Nif::Color4 col = ((ix + iy) % 2 == 0) ? floorTileA : floorTileB;
                appendBoxToShape(floorTiles, x0, y0, -2.5f, x1, y1, 0.0f, col);
            }
        }

        Nif::TriShape borderTrim;
        borderTrim.name = QStringLiteral("BorderTrim");
        borderTrim.baseColor = wallTrimCol;
        appendBoxToShape(borderTrim, -600.0f,  560.0f, -4.0f,  600.0f,  600.0f, 0.0f, wallTrimCol);
        appendBoxToShape(borderTrim, -600.0f, -600.0f, -4.0f,  600.0f, -560.0f, 0.0f, wallTrimCol);
        appendBoxToShape(borderTrim,  560.0f, -560.0f, -4.0f,  600.0f,  560.0f, 0.0f, wallTrimCol);
        appendBoxToShape(borderTrim, -600.0f, -560.0f, -4.0f, -560.0f,  560.0f, 0.0f, wallTrimCol);

        Nif::TriShape inlayStrip;
        inlayStrip.name = QStringLiteral("RecessedInlayTrim");
        inlayStrip.baseColor = floorTrimCol;
        appendBoxToShape(inlayStrip, -560.0f,  548.0f, -1.8f,  560.0f,  560.0f, -0.4f, floorTrimCol);
        appendBoxToShape(inlayStrip, -560.0f, -560.0f, -1.8f,  560.0f, -548.0f, -0.4f, floorTrimCol);
        appendBoxToShape(inlayStrip,  548.0f, -548.0f, -1.8f,  560.0f,  548.0f, -0.4f, floorTrimCol);
        appendBoxToShape(inlayStrip, -560.0f, -548.0f, -1.8f, -548.0f,  548.0f, -0.4f, floorTrimCol);

        if (!emitMesh(QStringLiteral("keep_floor.nif"), {
                makeBoxShape(QStringLiteral("FloorSlab"), -600.0f, -600.0f, -20.0f, 600.0f, 600.0f, -2.5f, floorBaseCol),
                floorTiles,
                borderTrim,
                inlayStrip
            }))
            return {};
    }

    // 2. keep_wall.nif (wall with baseboard, cornice, belt trim, and vertical ribs)
    {
        Nif::TriShape ribs;
        ribs.name = QStringLiteral("VerticalRibs");
        ribs.baseColor = wallTrimCol;
        const float ribXs[5] = { -480.0f, -240.0f, 0.0f, 240.0f, 480.0f };
        for (float rx : ribXs)
        {
            appendBoxToShape(ribs, rx - 18.0f, -22.0f, 34.0f, rx + 18.0f, 22.0f, 326.0f, wallTrimCol);
            appendBoxToShape(ribs, rx - 23.0f, -25.0f, 34.0f, rx + 23.0f, 25.0f, 52.0f, shadeColor(wallTrimCol, 0.90f));
            appendBoxToShape(ribs, rx - 23.0f, -25.0f, 308.0f, rx + 23.0f, 25.0f, 326.0f, shadeColor(wallTrimCol, 0.90f));
        }

        if (!emitMesh(QStringLiteral("keep_wall.nif"), {
                makeBoxShape(QStringLiteral("WallPanel"), -600.0f, -16.0f, 0.0f, 600.0f, 16.0f, 360.0f, wallCoreCol),
                makeBoxShape(QStringLiteral("Baseboard"), -600.0f, -23.0f, 0.0f, 600.0f, 23.0f, 30.0f, wallTrimCol),
                makeBoxShape(QStringLiteral("BaseboardLip"), -600.0f, -19.5f, 30.0f, 600.0f, 19.5f, 40.0f, shadeColor(wallTrimCol, 1.10f)),
                makeBoxShape(QStringLiteral("MidBeltTrim"), -600.0f, -19.0f, 128.0f, 600.0f, 19.0f, 138.0f, wallAccentCol),
                makeBoxShape(QStringLiteral("CorniceLower"), -600.0f, -20.5f, 322.0f, 600.0f, 20.5f, 336.0f, shadeColor(wallTrimCol, 1.08f)),
                makeBoxShape(QStringLiteral("CorniceTop"), -600.0f, -26.0f, 336.0f, 600.0f, 26.0f, 360.0f, wallTrimCol),
                ribs
            }))
            return {};
    }

    // 3. pillar.nif (stepped plinth, fluted/tapered shaft, mid-collar, and capital)
    {
        Nif::TriShape flutes;
        flutes.name = QStringLiteral("ShaftFlutes");
        flutes.baseColor = pillarFlute;
        constexpr int kFluteCount = 8;
        for (int i = 0; i < kFluteCount; ++i)
        {
            const float a = (2.0f * kPi * i) / kFluteCount;
            const Nif::Vector3 p0{ 28.5f * std::cos(a), 28.5f * std::sin(a), 44.0f };
            const Nif::Vector3 p1{ 23.5f * std::cos(a), 23.5f * std::sin(a), 314.0f };
            appendStrutToShape(flutes, p0, p1, 3.2f, 3.2f, pillarFlute, { 0.0f, 0.0f, 1.0f });
        }

        if (!emitMesh(QStringLiteral("pillar.nif"), {
                makeBoxShape(QStringLiteral("PlinthBottom"), -54.0f, -54.0f, 0.0f, 54.0f, 54.0f, 14.0f, pillarTrim),
                makeBoxShape(QStringLiteral("PlinthUpper"), -44.0f, -44.0f, 14.0f, 44.0f, 44.0f, 28.0f, shadeColor(pillarTrim, 1.12f)),
                makeFrustumShape(QStringLiteral("PlinthCollar"), 0.0f, 0.0f, 28.0f, 44.0f, 37.0f, 29.0f, 8, pillarAccent, kPi / 8.0f),
                makeFrustumShape(QStringLiteral("Shaft"), 0.0f, 0.0f, 44.0f, 316.0f, 28.0f, 23.0f, 12, pillarStone),
                flutes,
                makeCylinderShape(QStringLiteral("ShaftBandMid"), 0.0f, 0.0f, 172.0f, 186.0f, 30.5f, 12, pillarAccent),
                makeFrustumShape(QStringLiteral("CapitalNeck"), 0.0f, 0.0f, 316.0f, 336.0f, 24.0f, 38.0f, 8, pillarAccent, kPi / 8.0f),
                makeBoxShape(QStringLiteral("CapitalLower"), -44.0f, -44.0f, 336.0f, 44.0f, 44.0f, 348.0f, shadeColor(pillarTrim, 1.12f)),
                makeBoxShape(QStringLiteral("CapitalTop"), -54.0f, -54.0f, 348.0f, 54.0f, 54.0f, 360.0f, pillarTrim)
            }))
            return {};
    }

    // 4. door_arch.nif (threshold, twin jamb posts, stepped arched lintel, paneled leaf + straps)
    {
        const Nif::Color4 leafCol  = isSciFi ? Nif::Color4{0.34f, 0.39f, 0.46f, 1.0f} : Nif::Color4{0.49f, 0.31f, 0.16f, 1.0f};
        const Nif::Color4 strapCol = isSciFi ? Nif::Color4{0.18f, 0.78f, 0.94f, 1.0f} : Nif::Color4{0.26f, 0.25f, 0.24f, 1.0f};

        Nif::TriShape arch;
        arch.name = QStringLiteral("ArchLintel");
        arch.baseColor = wallTrimCol;
        appendBoxToShape(arch, -94.0f, -21.0f, 212.0f,  94.0f, 21.0f, 228.0f, wallTrimCol);
        appendBoxToShape(arch, -82.0f, -23.0f, 228.0f,  82.0f, 23.0f, 242.0f, shadeColor(wallTrimCol, 1.10f));
        appendBoxToShape(arch, -56.0f, -24.0f, 242.0f,  56.0f, 24.0f, 252.0f, shadeColor(wallTrimCol, 1.16f));
        // Keystone
        appendBoxToShape(arch, -16.0f, -27.0f, 220.0f,  16.0f, 27.0f, 258.0f, pillarAccent);

        Nif::TriShape hardware;
        hardware.name = QStringLiteral("DoorHardware");
        hardware.baseColor = strapCol;
        appendBoxToShape(hardware, -62.0f, -10.5f,  46.0f, 62.0f, 10.5f,  56.0f, strapCol);
        appendBoxToShape(hardware, -62.0f, -10.5f, 160.0f, 62.0f, 10.5f, 170.0f, strapCol);
        appendBoxToShape(hardware,  -5.0f, -11.0f,  10.0f,  5.0f, 11.0f, 212.0f, shadeColor(wallTrimCol, 0.90f));
        // Dual handles
        appendBoxToShape(hardware,  22.0f, -14.5f,  96.0f, 34.0f, 14.5f, 120.0f, pillarAccent);

        if (!emitMesh(QStringLiteral("door_arch.nif"), {
                makeBoxShape(QStringLiteral("Threshold"), -98.0f, -26.0f, 0.0f, 98.0f, 26.0f, 10.0f, wallTrimCol),
                makeBoxShape(QStringLiteral("LeftJambBase"), -94.0f, -24.0f, 10.0f, -60.0f, 24.0f, 28.0f, shadeColor(wallTrimCol, 0.90f)),
                makeBoxShape(QStringLiteral("RightJambBase"), 60.0f, -24.0f, 10.0f, 94.0f, 24.0f, 28.0f, shadeColor(wallTrimCol, 0.90f)),
                makeBoxShape(QStringLiteral("LeftJamb"), -90.0f, -19.0f, 28.0f, -62.0f, 19.0f, 212.0f, pillarStone),
                makeBoxShape(QStringLiteral("RightJamb"), 62.0f, -19.0f, 28.0f, 90.0f, 19.0f, 212.0f, pillarStone),
                arch,
                makeBoxShape(QStringLiteral("DoorLeaf"), -62.0f, -8.0f, 10.0f, 62.0f, 8.0f, 212.0f, leafCol),
                hardware
            }))
            return {};
    }

    // 5. crate.nif (body box with raised corner/edge frame straps, stepped lid, and clasp)
    {
        const Nif::Color4 bodyCol  = isSciFi ? Nif::Color4{0.28f, 0.33f, 0.39f, 1.0f} : Nif::Color4{0.46f, 0.30f, 0.16f, 1.0f};
        const Nif::Color4 lidCol   = isSciFi ? Nif::Color4{0.34f, 0.40f, 0.47f, 1.0f} : Nif::Color4{0.52f, 0.35f, 0.19f, 1.0f};
        const Nif::Color4 strapCol = isSciFi ? Nif::Color4{0.18f, 0.22f, 0.27f, 1.0f} : Nif::Color4{0.28f, 0.26f, 0.24f, 1.0f};
        const Nif::Color4 claspCol = isSciFi ? Nif::Color4{0.20f, 0.85f, 1.00f, 1.0f} : Nif::Color4{0.82f, 0.65f, 0.24f, 1.0f};

        Nif::TriShape frameStraps;
        frameStraps.name = QStringLiteral("CornerFrameStraps");
        frameStraps.baseColor = strapCol;
        // Vertical corner braces
        const float cx[2] = { -43.0f, 37.0f };
        const float cy[2] = { -25.0f, 19.0f };
        for (float x : cx)
        {
            for (float y : cy)
                appendBoxToShape(frameStraps, x, y, 0.0f, x + 6.0f, y + 6.0f, 39.0f, strapCol);
        }
        // Bottom and top body horizontal edge bands
        appendBoxToShape(frameStraps, -45.5f, -27.5f, 0.0f, 45.5f, 27.5f, 4.5f, strapCol);
        appendBoxToShape(frameStraps, -45.5f, -27.5f, 33.5f, 45.5f, 27.5f, 38.0f, strapCol);
        // Crossing lid straps
        appendBoxToShape(frameStraps, -28.0f, -29.0f, 38.0f, -20.0f, 29.0f, 54.0f, shadeColor(strapCol, 1.15f));
        appendBoxToShape(frameStraps,  20.0f, -29.0f, 38.0f,  28.0f, 29.0f, 54.0f, shadeColor(strapCol, 1.15f));

        Nif::TriShape clasps;
        clasps.name = QStringLiteral("LockClasp");
        clasps.baseColor = claspCol;
        appendBoxToShape(clasps, -7.0f,  25.5f, 28.0f, 7.0f,  30.0f, 43.0f, claspCol);
        appendBoxToShape(clasps, -7.0f, -30.0f, 28.0f, 7.0f, -25.5f, 43.0f, claspCol);

        if (!emitMesh(QStringLiteral("crate.nif"), {
                makeBoxShape(QStringLiteral("ChestBody"), -43.0f, -25.0f, 0.0f, 43.0f, 25.0f, 38.0f, bodyCol),
                makeBoxShape(QStringLiteral("ChestLid"), -46.0f, -28.0f, 38.0f, 46.0f, 28.0f, 46.0f, lidCol),
                makeBoxShape(QStringLiteral("ChestLidCrown"), -40.0f, -22.0f, 46.0f, 40.0f, 22.0f, 52.5f, shadeColor(lidCol, 1.08f)),
                frameStraps,
                clasps
            }))
            return {};
    }

    // 6. npc_humanoid.nif (boots, legs, belt, tunic/torso, pauldrons, arms, neck, head, helm/hair accent)
    {
        const Nif::Color4 bootCol    = isSciFi ? Nif::Color4{0.18f, 0.21f, 0.26f, 1.0f} : Nif::Color4{0.27f, 0.19f, 0.12f, 1.0f};
        const Nif::Color4 legCol     = isSciFi ? Nif::Color4{0.28f, 0.34f, 0.41f, 1.0f} : Nif::Color4{0.24f, 0.26f, 0.34f, 1.0f};
        const Nif::Color4 tunicCol   = isSciFi ? Nif::Color4{0.34f, 0.43f, 0.54f, 1.0f} : Nif::Color4{0.30f, 0.42f, 0.62f, 1.0f};
        const Nif::Color4 pauldCol   = isSciFi ? Nif::Color4{0.22f, 0.72f, 0.88f, 1.0f} : Nif::Color4{0.72f, 0.58f, 0.26f, 1.0f};
        const Nif::Color4 skinCol    = isSciFi ? Nif::Color4{0.68f, 0.74f, 0.80f, 1.0f} : Nif::Color4{0.84f, 0.69f, 0.56f, 1.0f};
        const Nif::Color4 helmCol    = isSciFi ? Nif::Color4{0.20f, 0.84f, 0.98f, 1.0f} : Nif::Color4{0.42f, 0.29f, 0.18f, 1.0f};

        Nif::TriShape boots;
        boots.name = QStringLiteral("Boots");
        boots.baseColor = bootCol;
        appendBoxToShape(boots, -17.0f, -9.0f, 0.0f, -3.0f, 15.0f, 18.0f, bootCol);
        appendBoxToShape(boots,   3.0f, -9.0f, 0.0f, 17.0f, 15.0f, 18.0f, bootCol);

        Nif::TriShape legs;
        legs.name = QStringLiteral("Legs");
        legs.baseColor = legCol;
        appendFrustumToShape(legs, -10.0f, 0.0f, 18.0f, 78.0f, 7.5f, 9.2f, 8, legCol);
        appendFrustumToShape(legs,  10.0f, 0.0f, 18.0f, 78.0f, 7.5f, 9.2f, 8, legCol);

        Nif::TriShape belt;
        belt.name = QStringLiteral("Belt");
        belt.baseColor = bootCol;
        appendBoxToShape(belt, -21.0f, -13.0f, 76.0f, 21.0f, 13.0f, 86.0f, bootCol);
        appendBoxToShape(belt,  -5.5f,  11.5f, 77.5f, 5.5f, 15.0f, 84.5f, pauldCol); // buckle

        Nif::TriShape torso;
        torso.name = QStringLiteral("TorsoTunic");
        torso.baseColor = tunicCol;
        appendBoxToShape(torso, -19.0f, -12.0f, 58.0f, 19.0f, 12.0f, 76.0f, shadeColor(tunicCol, 0.85f)); // tunic skirt
        appendBoxToShape(torso, -22.0f, -13.0f, 86.0f, 22.0f, 13.0f, 140.0f, tunicCol);
        appendBoxToShape(torso,  -9.0f,  12.0f, 92.0f,  9.0f, 15.0f, 134.0f, shadeColor(tunicCol, 1.12f)); // front tabard

        Nif::TriShape pauldrons;
        pauldrons.name = QStringLiteral("Pauldrons");
        pauldrons.baseColor = pauldCol;
        appendBoxToShape(pauldrons, -35.0f, -12.0f, 124.0f, -20.0f, 12.0f, 143.0f, pauldCol);
        appendBoxToShape(pauldrons,  20.0f, -12.0f, 124.0f,  35.0f, 12.0f, 143.0f, pauldCol);

        Nif::TriShape arms;
        arms.name = QStringLiteral("Arms");
        arms.baseColor = tunicCol;
        appendBoxToShape(arms, -33.0f, -7.5f, 94.0f, -22.0f, 7.5f, 126.0f, shadeColor(tunicCol, 0.94f));
        appendBoxToShape(arms,  22.0f, -7.5f, 94.0f,  33.0f, 7.5f, 126.0f, shadeColor(tunicCol, 0.94f));
        // Gauntlets / hands
        appendBoxToShape(arms, -32.5f, -6.5f, 80.0f, -22.5f, 6.5f, 94.0f, bootCol);
        appendBoxToShape(arms,  22.5f, -6.5f, 80.0f,  32.5f, 6.5f, 94.0f, bootCol);

        Nif::TriShape helmAccent;
        helmAccent.name = QStringLiteral("HelmAccent");
        helmAccent.baseColor = helmCol;
        appendFrustumToShape(helmAccent, 0.0f, -1.0f, 158.0f, 176.0f, 14.5f, 11.5f, 10, helmCol);
        // Forward visor / brow crest facing +Y
        appendBoxToShape(helmAccent, -10.5f, 9.5f, 155.0f, 10.5f, 15.0f, 161.5f, shadeColor(helmCol, isSciFi ? 1.0f : 0.85f));
        appendBoxToShape(helmAccent,  -2.5f, -10.0f, 172.0f, 2.5f, 10.0f, 180.0f, pauldCol); // crest

        if (!emitMesh(QStringLiteral("npc_humanoid.nif"), {
                boots,
                legs,
                belt,
                torso,
                pauldrons,
                arms,
                makeCylinderShape(QStringLiteral("Neck"), 0.0f, 0.0f, 140.0f, 148.0f, 6.5f, 8, skinCol),
                makeCylinderShape(QStringLiteral("Head"), 0.0f, 0.0f, 147.0f, 170.0f, 12.5f, 10, skinCol),
                helmAccent
            }))
            return {};
    }

    if (kind == GameTemplateKind::FantasyRpgStarter)
    {
        // hero_blade.nif: pommel, grip with bands, winged crossguard, beveled diamond blade, fuller
        {
            Nif::TriShape guard;
            guard.name = QStringLiteral("Crossguard");
            guard.baseColor = { 0.85f, 0.68f, 0.24f, 1.0f };
            appendBoxToShape(guard, -16.0f, -4.0f, 0.0f, 16.0f, 4.0f, 4.5f, { 0.85f, 0.68f, 0.24f, 1.0f });
            appendStrutToShape(guard, { -15.5f, 0.0f, 2.2f }, { -20.0f, 0.0f, 5.5f }, 3.2f, 2.2f, { 0.78f, 0.60f, 0.20f, 1.0f });
            appendStrutToShape(guard, {  15.5f, 0.0f, 2.2f }, {  20.0f, 0.0f, 5.5f }, 3.2f, 2.2f, { 0.78f, 0.60f, 0.20f, 1.0f });

            Nif::TriShape fuller;
            fuller.name = QStringLiteral("BladeFuller");
            fuller.baseColor = { 0.45f, 0.50f, 0.58f, 1.0f };
            appendBoxToShape(fuller, -5.0f, -2.2f, 4.5f, 5.0f, 2.2f, 10.5f, { 0.86f, 0.68f, 0.24f, 1.0f }); // ricasso collar
            appendBoxToShape(fuller, -1.1f, -2.0f, 10.5f, 1.1f, 2.0f, 54.0f, { 0.45f, 0.50f, 0.58f, 1.0f });

            if (!emitMesh(QStringLiteral("hero_blade.nif"), {
                    makeCrystalShape(QStringLiteral("Pommel"), 0.0f, 0.0f, -25.0f, -21.0f, -17.0f, 5.2f, 8,
                                     { 0.85f, 0.68f, 0.24f, 1.0f }),
                    makeCylinderShape(QStringLiteral("Grip"), 0.0f, 0.0f, -17.0f, 0.0f, 2.8f, 8,
                                      { 0.34f, 0.20f, 0.11f, 1.0f }),
                    guard,
                    makeBeveledBladeShape(QStringLiteral("Blade"), 4.8f, 1.9f, 3.2f, 1.3f, 4.5f, 58.0f, 82.0f,
                                          { 0.84f, 0.88f, 0.94f, 1.0f }),
                    fuller
                }))
                return {};
        }

        // arbalest.nif: sculpted wooden stock, steel rail, swept bow limbs, taut bowstring, stirrup
        {
            Nif::TriShape stock;
            stock.name = QStringLiteral("Stock");
            stock.baseColor = { 0.44f, 0.26f, 0.14f, 1.0f };
            appendBoxToShape(stock, -3.5f, -34.0f, -5.0f, 3.5f, -18.0f, 3.5f, { 0.38f, 0.22f, 0.12f, 1.0f }); // buttstock
            appendBoxToShape(stock, -4.0f, -18.0f, -3.5f, 4.0f,  22.0f, 4.0f, { 0.46f, 0.28f, 0.15f, 1.0f }); // tiller
            appendStrutToShape(stock, { 0.0f, -10.0f, -3.5f }, { 0.0f, -14.0f, -12.0f }, 2.6f, 2.8f, { 0.35f, 0.20f, 0.10f, 1.0f });

            Nif::TriShape limbs;
            limbs.name = QStringLiteral("BowLimbs");
            limbs.baseColor = { 0.62f, 0.66f, 0.72f, 1.0f };
            appendBoxToShape(limbs, -6.0f, 18.0f, -2.5f, 6.0f, 25.0f, 4.5f, { 0.78f, 0.62f, 0.24f, 1.0f }); // mount
            appendStrutToShape(limbs, { -5.0f, 21.0f, 1.0f }, { -34.0f,  8.0f, 1.0f }, 2.4f, 2.0f, { 0.62f, 0.66f, 0.72f, 1.0f });
            appendStrutToShape(limbs, {  5.0f, 21.0f, 1.0f }, {  34.0f,  8.0f, 1.0f }, 2.4f, 2.0f, { 0.62f, 0.66f, 0.72f, 1.0f });

            Nif::TriShape stringAndStirrup;
            stringAndStirrup.name = QStringLiteral("StringAndStirrup");
            stringAndStirrup.baseColor = { 0.85f, 0.82f, 0.74f, 1.0f };
            appendStrutToShape(stringAndStirrup, { -33.0f, 8.0f, 2.0f }, { 0.0f, -4.0f, 2.0f }, 0.6f, 0.6f, { 0.88f, 0.85f, 0.76f, 1.0f });
            appendStrutToShape(stringAndStirrup, {  33.0f, 8.0f, 2.0f }, { 0.0f, -4.0f, 2.0f }, 0.6f, 0.6f, { 0.88f, 0.85f, 0.76f, 1.0f });
            // Front foot stirrup
            appendStrutToShape(stringAndStirrup, { -6.0f, 22.0f, 0.0f }, { -6.0f, 30.0f, 0.0f }, 1.1f, 1.1f, { 0.45f, 0.48f, 0.54f, 1.0f });
            appendStrutToShape(stringAndStirrup, {  6.0f, 22.0f, 0.0f }, {  6.0f, 30.0f, 0.0f }, 1.1f, 1.1f, { 0.45f, 0.48f, 0.54f, 1.0f });
            appendStrutToShape(stringAndStirrup, { -6.0f, 30.0f, 0.0f }, {  6.0f, 30.0f, 0.0f }, 1.1f, 1.1f, { 0.45f, 0.48f, 0.54f, 1.0f });

            if (!emitMesh(QStringLiteral("arbalest.nif"), {
                    stock,
                    makeBoxShape(QStringLiteral("FlightRail"), -2.2f, -14.0f, 4.0f, 2.2f, 23.0f, 5.8f,
                                 { 0.70f, 0.74f, 0.80f, 1.0f }),
                    limbs,
                    stringAndStirrup
                }))
                return {};
        }

        // silver_bolt.nif: fletched shaft, brass collar, sharp broadhead tip
        {
            Nif::TriShape fletching;
            fletching.name = QStringLiteral("Fletching");
            fletching.baseColor = { 0.86f, 0.24f, 0.24f, 1.0f };
            for (int i = 0; i < 3; ++i)
            {
                const float a = (2.0f * kPi * i) / 3.0f;
                const float c = std::cos(a), s = std::sin(a);
                appendStrutToShape(fletching,
                                   { 1.4f * c, 1.4f * s, -11.5f },
                                   { 3.6f * c, 3.6f * s, -6.5f },
                                   0.35f, 2.2f, { 0.86f, 0.24f, 0.24f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("silver_bolt.nif"), {
                    makeCylinderShape(QStringLiteral("Shaft"), 0.0f, 0.0f, -12.0f, 10.5f, 1.25f, 8,
                                      { 0.78f, 0.82f, 0.88f, 1.0f }),
                    makeCylinderShape(QStringLiteral("HeadCollar"), 0.0f, 0.0f, 10.5f, 12.6f, 1.75f, 8,
                                      { 0.85f, 0.68f, 0.24f, 1.0f }),
                    makeFrustumShape(QStringLiteral("Broadhead"), 0.0f, 0.0f, 12.6f, 20.0f, 2.9f, 0.0f, 4,
                                     { 0.94f, 0.96f, 1.0f, 1.0f }, kPi * 0.25f),
                    fletching
                }))
                return {};
        }

        // sunward_cuirass.nif: waist fauld, breastplate with sunburst crest, gorget collar, layered pauldrons, straps
        {
            Nif::TriShape pauldrons;
            pauldrons.name = QStringLiteral("LayeredPauldrons");
            pauldrons.baseColor = { 0.70f, 0.56f, 0.22f, 1.0f };
            appendBoxToShape(pauldrons, -34.0f, -12.5f, 34.0f, -20.0f, 12.5f, 48.0f, { 0.68f, 0.54f, 0.22f, 1.0f });
            appendBoxToShape(pauldrons, -30.0f, -11.0f, 44.0f, -21.0f, 11.0f, 54.0f, { 0.82f, 0.66f, 0.26f, 1.0f });
            appendBoxToShape(pauldrons,  20.0f, -12.5f, 34.0f,  34.0f, 12.5f, 48.0f, { 0.68f, 0.54f, 0.22f, 1.0f });
            appendBoxToShape(pauldrons,  21.0f, -11.0f, 44.0f,  30.0f, 11.0f, 54.0f, { 0.82f, 0.66f, 0.26f, 1.0f });

            Nif::TriShape crestAndTrim;
            crestAndTrim.name = QStringLiteral("SunburstCrest");
            crestAndTrim.baseColor = { 0.95f, 0.78f, 0.28f, 1.0f };
            appendBoxToShape(crestAndTrim, -4.5f, 13.0f, 18.0f, 4.5f, 16.5f, 42.0f, { 0.95f, 0.78f, 0.28f, 1.0f });
            appendBoxToShape(crestAndTrim, -12.0f, 13.0f, 29.0f, 12.0f, 16.0f, 35.0f, { 0.95f, 0.78f, 0.28f, 1.0f });
            // Back leather straps
            appendStrutToShape(crestAndTrim, { -14.0f, -14.5f, 4.0f }, { 14.0f, -14.5f, 44.0f }, 1.6f, 1.2f, { 0.34f, 0.20f, 0.11f, 1.0f });
            appendStrutToShape(crestAndTrim, {  14.0f, -14.5f, 4.0f }, { -14.0f, -14.5f, 44.0f }, 1.6f, 1.2f, { 0.34f, 0.20f, 0.11f, 1.0f });

            if (!emitMesh(QStringLiteral("sunward_cuirass.nif"), {
                    makeBoxShape(QStringLiteral("WaistFauld"), -20.0f, -13.0f, 0.0f, 20.0f, 13.0f, 14.0f,
                                 { 0.56f, 0.44f, 0.19f, 1.0f }),
                    makeBoxShape(QStringLiteral("Breastplate"), -22.0f, -14.0f, 14.0f, 22.0f, 14.0f, 45.0f,
                                 { 0.78f, 0.63f, 0.27f, 1.0f }),
                    makeCylinderShape(QStringLiteral("CollarGorget"), 0.0f, 0.0f, 45.0f, 51.0f, 11.5f, 10,
                                      { 0.66f, 0.54f, 0.24f, 1.0f }),
                    pauldrons,
                    crestAndTrim
                }))
                return {};
        }

        // potion_vial.nif: flared base, rounded bulbous flask, shoulder taper, neck lip, cork stopper
        if (!emitMesh(QStringLiteral("potion_vial.nif"), {
                makeFrustumShape(QStringLiteral("FlaskBase"), 0.0f, 0.0f, 0.0f, 4.0f, 6.4f, 8.4f, 10,
                                 { 0.76f, 0.16f, 0.22f, 1.0f }),
                makeCylinderShape(QStringLiteral("FlaskBody"), 0.0f, 0.0f, 4.0f, 11.0f, 8.4f, 10,
                                  { 0.88f, 0.20f, 0.26f, 1.0f }),
                makeFrustumShape(QStringLiteral("FlaskShoulder"), 0.0f, 0.0f, 11.0f, 16.5f, 8.4f, 3.2f, 10,
                                 { 0.80f, 0.88f, 0.94f, 1.0f }),
                makeCylinderShape(QStringLiteral("Neck"), 0.0f, 0.0f, 16.5f, 21.5f, 3.0f, 10,
                                  { 0.76f, 0.86f, 0.94f, 1.0f }),
                makeCylinderShape(QStringLiteral("NeckLip"), 0.0f, 0.0f, 21.0f, 22.8f, 4.0f, 10,
                                  { 0.82f, 0.90f, 0.96f, 1.0f }),
                makeFrustumShape(QStringLiteral("Cork"), 0.0f, 0.0f, 22.5f, 26.2f, 2.5f, 3.0f, 8,
                                 { 0.62f, 0.44f, 0.24f, 1.0f })
            }))
            return {};

        // sunforge_beacon.nif: stepped pedestal, containment ribs, brass halo ring, glowing core crystal
        {
            Nif::TriShape ribs;
            ribs.name = QStringLiteral("ContainmentRibs");
            ribs.baseColor = { 0.30f, 0.29f, 0.32f, 1.0f };
            for (int i = 0; i < 4; ++i)
            {
                const float a = (kPi * 0.25f) + (kPi * 0.5f * i);
                const float c = std::cos(a), s = std::sin(a);
                appendStrutToShape(ribs,
                                   { 40.0f * c, 40.0f * s, 16.0f },
                                   { 27.0f * c, 27.0f * s, 146.0f },
                                   4.2f, 5.2f, { 0.32f, 0.31f, 0.35f, 1.0f });
                appendStrutToShape(ribs,
                                   { 27.0f * c, 27.0f * s, 146.0f },
                                   { 17.0f * c, 17.0f * s, 160.0f },
                                   3.2f, 3.2f, { 0.82f, 0.64f, 0.24f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("sunforge_beacon.nif"), {
                    makeBoxShape(QStringLiteral("BaseStep1"), -48.0f, -48.0f, 0.0f, 48.0f, 48.0f, 16.0f,
                                 { 0.30f, 0.30f, 0.34f, 1.0f }),
                    makeBoxShape(QStringLiteral("BaseStep2"), -37.0f, -37.0f, 16.0f, 37.0f, 37.0f, 34.0f,
                                 { 0.37f, 0.36f, 0.40f, 1.0f }),
                    makeBoxShape(QStringLiteral("Pedestal"), -26.0f, -26.0f, 34.0f, 26.0f, 26.0f, 66.0f,
                                 { 0.42f, 0.41f, 0.45f, 1.0f }),
                    makeFrustumShape(QStringLiteral("BrazierCrown"), 0.0f, 0.0f, 66.0f, 80.0f, 22.0f, 33.0f, 8,
                                     { 0.78f, 0.62f, 0.24f, 1.0f }, kPi / 8.0f),
                    ribs,
                    makeHollowRingShape(QStringLiteral("HaloRing"), 0.0f, 0.0f, 124.0f, 132.0f, 27.0f, 33.0f, 12,
                                        { 0.90f, 0.72f, 0.26f, 1.0f }),
                    makeCrystalShape(QStringLiteral("BeaconCore"), 0.0f, 0.0f, 86.0f, 128.0f, 174.0f, 19.5f, 8,
                                     { 1.0f, 0.78f, 0.22f, 1.0f })
                }))
                return {};
        }

        // M43 outdoor RPG starter pack: pine_tree.nif, boulder.nif, lantern_post.nif
        {
            if (!emitMesh(QStringLiteral("pine_tree.nif"), {
                    makeFrustumShape(QStringLiteral("RootFlare"), 0.0f, 0.0f, 0.0f, 36.0f, 26.0f, 15.0f, 8,
                                     { 0.32f, 0.22f, 0.14f, 1.0f }),
                    makeFrustumShape(QStringLiteral("Trunk"), 0.0f, 0.0f, 32.0f, 260.0f, 15.0f, 6.0f, 8,
                                     { 0.38f, 0.25f, 0.15f, 1.0f }),
                    makeFrustumShape(QStringLiteral("BoughTier1"), 0.0f, 0.0f, 96.0f, 210.0f, 108.0f, 26.0f, 10,
                                     { 0.14f, 0.34f, 0.16f, 1.0f }),
                    makeFrustumShape(QStringLiteral("BoughTier2"), 0.0f, 0.0f, 165.0f, 275.0f, 84.0f, 18.0f, 10,
                                     { 0.17f, 0.40f, 0.19f, 1.0f }, 0.31f),
                    makeFrustumShape(QStringLiteral("BoughTier3"), 0.0f, 0.0f, 232.0f, 332.0f, 58.0f, 10.0f, 10,
                                     { 0.20f, 0.46f, 0.22f, 1.0f }, 0.62f),
                    makeFrustumShape(QStringLiteral("Crown"), 0.0f, 0.0f, 295.0f, 385.0f, 34.0f, 0.0f, 8,
                                     { 0.24f, 0.50f, 0.25f, 1.0f })
                }))
                return {};
        }
        {
            if (!emitMesh(QStringLiteral("boulder.nif"), {
                    makeFrustumShape(QStringLiteral("MainRockBase"), 0.0f, 0.0f, -8.0f, 44.0f, 76.0f, 64.0f, 7,
                                     { 0.44f, 0.45f, 0.43f, 1.0f }),
                    makeFrustumShape(QStringLiteral("MainRockCap"), 4.0f, -2.0f, 44.0f, 78.0f, 62.0f, 24.0f, 7,
                                     { 0.50f, 0.51f, 0.48f, 1.0f }, 0.35f),
                    makeFrustumShape(QStringLiteral("SideRockA"), 56.0f, 26.0f, -6.0f, 42.0f, 42.0f, 18.0f, 6,
                                     { 0.40f, 0.42f, 0.38f, 1.0f }, 0.20f),
                    makeFrustumShape(QStringLiteral("SideRockB"), -52.0f, -22.0f, -6.0f, 34.0f, 36.0f, 16.0f, 6,
                                     { 0.36f, 0.44f, 0.34f, 1.0f }, 0.50f)
                }))
                return {};
        }
        {
            Nif::TriShape arm;
            arm.name = QStringLiteral("LanternBracket");
            arm.baseColor = { 0.22f, 0.22f, 0.24f, 1.0f };
            appendBoxToShape(arm, -4.0f, 0.0f, 224.0f, 4.0f, 52.0f, 232.0f, { 0.22f, 0.22f, 0.24f, 1.0f });
            appendStrutToShape(arm, { 0.0f, 8.0f, 188.0f }, { 0.0f, 38.0f, 226.0f }, 3.0f, 3.0f, { 0.22f, 0.22f, 0.24f, 1.0f });

            if (!emitMesh(QStringLiteral("lantern_post.nif"), {
                    makeBoxShape(QStringLiteral("StoneBase"), -20.0f, -20.0f, 0.0f, 20.0f, 20.0f, 32.0f,
                                 { 0.44f, 0.42f, 0.40f, 1.0f }),
                    makeFrustumShape(QStringLiteral("TimberPost"), 0.0f, 0.0f, 32.0f, 240.0f, 10.0f, 7.5f, 8,
                                     { 0.38f, 0.24f, 0.14f, 1.0f }),
                    arm,
                    makeBoxShape(QStringLiteral("LanternCap"), -12.0f, 34.0f, 212.0f, 12.0f, 58.0f, 222.0f,
                                 { 0.24f, 0.24f, 0.26f, 1.0f }),
                    makeCrystalShape(QStringLiteral("LanternGlow"), 0.0f, 46.0f, 184.0f, 198.0f, 212.0f, 11.0f, 6,
                                     { 1.0f, 0.82f, 0.32f, 1.0f })
                }))
                return {};
        }
    }
    else if (kind == GameTemplateKind::SciFiShooterStarter)
    {
        // pulse_carbine.nif: stock, pistol grip, receiver, handguard shroud, +Y barrel + muzzle, optic, magazine
        {
            Nif::TriShape stock;
            stock.name = QStringLiteral("Stock");
            stock.baseColor = { 0.20f, 0.23f, 0.28f, 1.0f };
            appendBoxToShape(stock, -3.4f, -40.0f, -5.0f, 3.4f, -21.0f, 3.5f, { 0.22f, 0.26f, 0.31f, 1.0f });
            appendBoxToShape(stock, -3.8f, -43.5f, -7.5f, 3.8f, -40.0f, 4.0f, { 0.14f, 0.16f, 0.20f, 1.0f }); // buttpad
            appendStrutToShape(stock, { 0.0f, -15.0f, -4.5f }, { 0.0f, -18.5f, -15.5f }, 2.6f, 2.8f, { 0.18f, 0.20f, 0.25f, 1.0f });

            Nif::TriShape optic;
            optic.name = QStringLiteral("OpticSight");
            optic.baseColor = { 0.22f, 0.26f, 0.32f, 1.0f };
            appendBoxToShape(optic, -2.5f, -14.0f, 6.0f, 2.5f, 14.0f, 8.2f, { 0.30f, 0.34f, 0.40f, 1.0f }); // rail
            appendBoxToShape(optic, -3.0f,  -5.0f, 8.2f, 3.0f,  8.0f, 13.5f, { 0.22f, 0.26f, 0.32f, 1.0f }); // optic body
            appendBoxToShape(optic, -2.2f,   7.5f, 9.0f, 2.2f,  8.6f, 12.6f, { 0.20f, 0.85f, 1.0f, 1.0f }); // lens

            Nif::TriShape mag;
            mag.name = QStringLiteral("Magazine");
            mag.baseColor = { 0.34f, 0.39f, 0.46f, 1.0f };
            appendBoxToShape(mag, -2.8f, 1.0f, -19.0f, 2.8f, 9.5f, -5.0f, { 0.34f, 0.39f, 0.46f, 1.0f });
            appendBoxToShape(mag, -3.1f, 3.2f, -16.5f, 3.1f, 7.2f, -7.5f, { 0.20f, 0.82f, 0.96f, 1.0f }); // charge window

            if (!emitMesh(QStringLiteral("pulse_carbine.nif"), {
                    stock,
                    makeBoxShape(QStringLiteral("Receiver"), -4.2f, -21.0f, -5.0f, 4.2f, 17.0f, 6.0f,
                                 { 0.28f, 0.33f, 0.39f, 1.0f }),
                    makeBoxShape(QStringLiteral("BarrelShroud"), -3.6f, 17.0f, -2.5f, 3.6f, 32.0f, 5.2f,
                                 { 0.22f, 0.26f, 0.32f, 1.0f }),
                    makeYCylinderShape(QStringLiteral("Barrel"), 0.0f, 17.0f, 44.0f, 2.0f, 2.1f, 8,
                                       { 0.20f, 0.80f, 0.96f, 1.0f }),
                    makeYCylinderShape(QStringLiteral("MuzzleBrake"), 0.0f, 41.5f, 46.5f, 2.0f, 2.8f, 8,
                                       { 0.36f, 0.40f, 0.46f, 1.0f }),
                    optic,
                    mag
                }))
                return {};
        }

        // plasma_sidearm.nif: ergonomic grip, trigger frame, beveled slide, plasma barrel, side rails, sights
        {
            Nif::TriShape frame;
            frame.name = QStringLiteral("FrameAndGrip");
            frame.baseColor = { 0.20f, 0.23f, 0.28f, 1.0f };
            appendStrutToShape(frame, { 0.0f, -7.0f, -1.0f }, { 0.0f, -11.5f, -14.0f }, 2.6f, 3.4f, { 0.20f, 0.23f, 0.28f, 1.0f });
            appendBoxToShape(frame, -2.8f, -10.5f, -2.5f, 2.8f, 14.0f, 2.0f, { 0.25f, 0.29f, 0.34f, 1.0f });
            appendBoxToShape(frame, -1.4f, -3.5f, -6.0f, 1.4f, 3.5f, -2.5f, { 0.18f, 0.20f, 0.24f, 1.0f }); // trigger guard

            Nif::TriShape glowRails;
            glowRails.name = QStringLiteral("PlasmaRails");
            glowRails.baseColor = { 0.28f, 0.90f, 0.66f, 1.0f };
            appendBoxToShape(glowRails, -3.4f, -6.0f, 4.0f, 3.4f, 14.5f, 5.8f, { 0.28f, 0.90f, 0.66f, 1.0f });
            appendBoxToShape(glowRails, -1.0f, 13.5f, 8.0f, 1.0f, 16.0f, 9.8f, { 0.28f, 0.90f, 0.66f, 1.0f }); // front sight
            appendBoxToShape(glowRails, -1.8f, -9.8f, 8.0f, 1.8f, -7.5f, 9.6f, { 0.36f, 0.40f, 0.46f, 1.0f }); // rear sight

            if (!emitMesh(QStringLiteral("plasma_sidearm.nif"), {
                    frame,
                    makeBoxShape(QStringLiteral("Slide"), -3.1f, -10.5f, 2.0f, 3.1f, 17.0f, 8.0f,
                                 { 0.34f, 0.40f, 0.46f, 1.0f }),
                    makeYCylinderShape(QStringLiteral("EmitterBarrel"), 0.0f, 16.0f, 22.5f, 5.0f, 1.8f, 8,
                                       { 0.24f, 0.86f, 0.64f, 1.0f }),
                    glowRails
                }))
                return {};
        }

        // ammo_cell.nif (preserved exact filename): armored base/top caps, glowing energy core, 4 cage ribs
        {
            Nif::TriShape cage;
            cage.name = QStringLiteral("ArmorCage");
            cage.baseColor = { 0.30f, 0.34f, 0.39f, 1.0f };
            for (int i = 0; i < 4; ++i)
            {
                const float a = (kPi * 0.25f) + (kPi * 0.5f * i);
                const float cx = 5.1f * std::cos(a);
                const float cy = 5.1f * std::sin(a);
                appendBoxToShape(cage, cx - 0.9f, cy - 0.9f, 2.4f, cx + 0.9f, cy + 0.9f, 14.6f, { 0.30f, 0.34f, 0.39f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("ammo_cell.nif"), {
                    makeCylinderShape(QStringLiteral("BaseCap"), 0.0f, 0.0f, 0.0f, 2.6f, 5.8f, 10,
                                      { 0.28f, 0.32f, 0.38f, 1.0f }),
                    makeCylinderShape(QStringLiteral("CellBody"), 0.0f, 0.0f, 2.6f, 14.4f, 4.4f, 10,
                                      { 0.18f, 0.84f, 0.95f, 1.0f }),
                    cage,
                    makeCylinderShape(QStringLiteral("TopCap"), 0.0f, 0.0f, 14.4f, 17.2f, 5.8f, 10,
                                      { 0.32f, 0.36f, 0.42f, 1.0f }),
                    makeCylinderShape(QStringLiteral("ContactNub"), 0.0f, 0.0f, 17.2f, 18.8f, 2.4f, 8,
                                      { 0.82f, 0.72f, 0.32f, 1.0f })
                }))
                return {};
        }

        // exo_rig.nif: titanium chassis, front pectoral plates + core pip, shoulder frames, dual thruster pods
        {
            Nif::TriShape plates;
            plates.name = QStringLiteral("ArmorPlates");
            plates.baseColor = { 0.42f, 0.50f, 0.58f, 1.0f };
            appendBoxToShape(plates, -19.5f, 13.0f, 22.0f, -2.0f, 16.5f, 42.0f, { 0.44f, 0.52f, 0.60f, 1.0f });
            appendBoxToShape(plates,   2.0f, 13.0f, 22.0f, 19.5f, 16.5f, 42.0f, { 0.44f, 0.52f, 0.60f, 1.0f });
            appendBoxToShape(plates, -31.0f, -12.0f, 34.0f, -21.0f, 12.0f, 49.0f, { 0.38f, 0.46f, 0.54f, 1.0f });
            appendBoxToShape(plates,  21.0f, -12.0f, 34.0f,  31.0f, 12.0f, 49.0f, { 0.38f, 0.46f, 0.54f, 1.0f });
            appendBoxToShape(plates,  -4.0f,  15.5f, 28.0f,   4.0f, 17.8f, 36.0f, { 0.20f, 0.86f, 1.0f, 1.0f }); // core pip

            Nif::TriShape thrusters;
            thrusters.name = QStringLiteral("ThrusterPack");
            thrusters.baseColor = { 0.24f, 0.30f, 0.36f, 1.0f };
            appendBoxToShape(thrusters, -16.0f, -22.0f, 16.0f, 16.0f, -14.0f, 44.0f, { 0.26f, 0.32f, 0.38f, 1.0f });
            appendFrustumToShape(thrusters, -10.0f, -20.0f, 8.0f, 16.0f, 5.5f, 4.0f, 8, { 0.20f, 0.78f, 0.96f, 1.0f });
            appendFrustumToShape(thrusters,  10.0f, -20.0f, 8.0f, 16.0f, 5.5f, 4.0f, 8, { 0.20f, 0.78f, 0.96f, 1.0f });

            if (!emitMesh(QStringLiteral("exo_rig.nif"), {
                    makeBoxShape(QStringLiteral("BeltFrame"), -21.0f, -13.0f, 0.0f, 21.0f, 13.0f, 10.0f,
                                 { 0.22f, 0.26f, 0.32f, 1.0f }),
                    makeBoxShape(QStringLiteral("ChestRig"), -21.0f, -14.0f, 10.0f, 21.0f, 14.0f, 46.0f,
                                 { 0.32f, 0.39f, 0.47f, 1.0f }),
                    plates,
                    thrusters
                }))
                return {};
        }

        // med_injector.nif (preserved exact filename): white canister, grip caps, emerald cross emblem, nozzle
        {
            Nif::TriShape emblem;
            emblem.name = QStringLiteral("MedEmblem");
            emblem.baseColor = { 0.18f, 0.88f, 0.46f, 1.0f };
            // Emerald band + raised cross on +Y and -Y
            appendBoxToShape(emblem, -5.2f, -1.3f, 6.5f, 5.2f, 1.3f, 11.5f, { 0.18f, 0.88f, 0.46f, 1.0f });
            appendBoxToShape(emblem, -1.2f, -5.5f, 6.2f, 1.2f, 5.5f, 11.8f, { 0.18f, 0.88f, 0.46f, 1.0f });
            appendBoxToShape(emblem, -2.8f, -5.5f, 7.8f, 2.8f, 5.5f, 10.2f, { 0.18f, 0.88f, 0.46f, 1.0f });

            if (!emitMesh(QStringLiteral("med_injector.nif"), {
                    makeCylinderShape(QStringLiteral("BaseCap"), 0.0f, 0.0f, 0.0f, 2.5f, 4.9f, 10,
                                      { 0.24f, 0.28f, 0.34f, 1.0f }),
                    makeCylinderShape(QStringLiteral("Barrel"), 0.0f, 0.0f, 2.5f, 16.5f, 4.6f, 10,
                                      { 0.90f, 0.94f, 0.97f, 1.0f }),
                    emblem,
                    makeCylinderShape(QStringLiteral("TopCollar"), 0.0f, 0.0f, 16.5f, 19.0f, 5.0f, 10,
                                      { 0.24f, 0.28f, 0.34f, 1.0f }),
                    makeFrustumShape(QStringLiteral("Nozzle"), 0.0f, 0.0f, 19.0f, 23.2f, 2.4f, 0.6f, 8,
                                     { 0.72f, 0.78f, 0.84f, 1.0f })
                }))
                return {};
        }

        // reactor_core.nif: stepped base, 6 containment pylon ribs, field emitter rings, glowing core crystal
        {
            Nif::TriShape ribs;
            ribs.name = QStringLiteral("ContainmentRibs");
            ribs.baseColor = { 0.30f, 0.34f, 0.40f, 1.0f };
            for (int i = 0; i < 6; ++i)
            {
                const float a = (2.0f * kPi * i) / 6.0f;
                const float c = std::cos(a), s = std::sin(a);
                appendStrutToShape(ribs,
                                   { 64.0f * c, 64.0f * s, 26.0f },
                                   { 60.0f * c, 60.0f * s, 224.0f },
                                   6.5f, 8.0f, { 0.30f, 0.34f, 0.40f, 1.0f });
                // Horizontal brace arms connecting inward toward field rings
                appendStrutToShape(ribs,
                                   { 60.0f * c, 60.0f * s, 93.0f },
                                   { 40.0f * c, 40.0f * s, 93.0f },
                                   4.0f, 4.0f, { 0.22f, 0.72f, 0.88f, 1.0f });
                appendStrutToShape(ribs,
                                   { 60.0f * c, 60.0f * s, 157.0f },
                                   { 40.0f * c, 40.0f * s, 157.0f },
                                   4.0f, 4.0f, { 0.22f, 0.72f, 0.88f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("reactor_core.nif"), {
                    makeFrustumShape(QStringLiteral("BasePlinth"), 0.0f, 0.0f, 0.0f, 20.0f, 82.0f, 70.0f, 12,
                                     { 0.24f, 0.27f, 0.33f, 1.0f }),
                    makeCylinderShape(QStringLiteral("BaseRing"), 0.0f, 0.0f, 20.0f, 36.0f, 68.0f, 12,
                                      { 0.30f, 0.34f, 0.40f, 1.0f }),
                    makeCylinderShape(QStringLiteral("EnergyColumn"), 0.0f, 0.0f, 36.0f, 218.0f, 18.0f, 12,
                                      { 0.18f, 0.80f, 0.98f, 1.0f }),
                    makeCrystalShape(QStringLiteral("CoreCrystal"), 0.0f, 0.0f, 54.0f, 125.0f, 196.0f, 30.0f, 8,
                                     { 0.32f, 0.92f, 1.0f, 1.0f }),
                    makeHollowRingShape(QStringLiteral("FieldRingLower"), 0.0f, 0.0f, 88.0f, 98.0f, 38.0f, 48.0f, 12,
                                        { 0.22f, 0.82f, 0.98f, 1.0f }),
                    makeHollowRingShape(QStringLiteral("FieldRingUpper"), 0.0f, 0.0f, 152.0f, 162.0f, 38.0f, 48.0f, 12,
                                        { 0.22f, 0.82f, 0.98f, 1.0f }),
                    ribs,
                    makeFrustumShape(QStringLiteral("TopRing"), 0.0f, 0.0f, 218.0f, 250.0f, 68.0f, 78.0f, 12,
                                     { 0.26f, 0.29f, 0.35f, 1.0f })
                }))
                return {};
        }

        // M43 outdoor Shooter starter pack: cover_barrier.nif, rock_spire.nif, sci_pylon.nif
        {
            Nif::TriShape struts;
            struts.name = QStringLiteral("SupportStruts");
            struts.baseColor = { 0.20f, 0.24f, 0.30f, 1.0f };
            for (float sx : { -64.0f, 0.0f, 64.0f })
            {
                appendBoxToShape(struts, sx - 8.0f, -26.0f, 0.0f, sx + 8.0f, 26.0f, 20.0f, { 0.20f, 0.24f, 0.30f, 1.0f });
                appendStrutToShape(struts, { sx, -22.0f, 16.0f }, { sx, -10.0f, 82.0f }, 5.0f, 5.0f, { 0.24f, 0.28f, 0.35f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("cover_barrier.nif"), {
                    makeBoxShape(QStringLiteral("BarrierBase"), -84.0f, -22.0f, 0.0f, 84.0f, 22.0f, 28.0f,
                                 { 0.26f, 0.30f, 0.36f, 1.0f }),
                    makeBoxShape(QStringLiteral("BlastShield"), -82.0f, -12.0f, 28.0f, 82.0f, 12.0f, 86.0f,
                                 { 0.38f, 0.43f, 0.50f, 1.0f }),
                    makeBoxShape(QStringLiteral("TacticalStripe"), -83.0f, -13.5f, 66.0f, 83.0f, 13.5f, 74.0f,
                                 { 0.18f, 0.84f, 0.96f, 1.0f }),
                    makeBoxShape(QStringLiteral("TopLip"), -84.0f, -14.0f, 86.0f, 84.0f, 14.0f, 94.0f,
                                 { 0.24f, 0.28f, 0.34f, 1.0f }),
                    struts
                }))
                return {};
        }
        {
            if (!emitMesh(QStringLiteral("rock_spire.nif"), {
                    makeFrustumShape(QStringLiteral("TalusBase"), 0.0f, 0.0f, -10.0f, 64.0f, 92.0f, 56.0f, 7,
                                     { 0.58f, 0.42f, 0.30f, 1.0f }),
                    makeFrustumShape(QStringLiteral("MidSpire"), 4.0f, -4.0f, 60.0f, 195.0f, 52.0f, 24.0f, 6,
                                     { 0.66f, 0.46f, 0.32f, 1.0f }, 0.30f),
                    makeFrustumShape(QStringLiteral("PeakTip"), 8.0f, -6.0f, 190.0f, 290.0f, 24.0f, 4.0f, 5,
                                     { 0.72f, 0.52f, 0.36f, 1.0f }, 0.50f),
                    makeFrustumShape(QStringLiteral("SideCrag"), -54.0f, 28.0f, -8.0f, 120.0f, 44.0f, 12.0f, 6,
                                     { 0.54f, 0.38f, 0.28f, 1.0f }, 0.15f)
                }))
                return {};
        }
        {
            Nif::TriShape fins;
            fins.name = QStringLiteral("RelayFins");
            fins.baseColor = { 0.30f, 0.36f, 0.44f, 1.0f };
            for (int i = 0; i < 4; ++i)
            {
                const float a = (kPi * 0.5f) * i;
                const float c = std::cos(a), s = std::sin(a);
                appendStrutToShape(fins, { 16.0f * c, 16.0f * s, 160.0f }, { 48.0f * c, 48.0f * s, 210.0f },
                                   4.5f, 10.0f, { 0.30f, 0.36f, 0.44f, 1.0f });
            }

            if (!emitMesh(QStringLiteral("sci_pylon.nif"), {
                    makeFrustumShape(QStringLiteral("PylonBase"), 0.0f, 0.0f, 0.0f, 36.0f, 44.0f, 28.0f, 8,
                                     { 0.24f, 0.28f, 0.34f, 1.0f }),
                    makeFrustumShape(QStringLiteral("Mast"), 0.0f, 0.0f, 36.0f, 224.0f, 18.0f, 10.0f, 8,
                                     { 0.36f, 0.42f, 0.49f, 1.0f }),
                    fins,
                    makeCrystalShape(QStringLiteral("RelayBeacon"), 0.0f, 0.0f, 218.0f, 246.0f, 274.0f, 16.0f, 8,
                                     { 0.18f, 0.88f, 1.0f, 1.0f })
                }))
                return {};
        }
    }

    return created;
}

GameTemplateResult GameTemplate::populateData(Data& data,
                                              const GameTemplateConfig& config,
                                              QStringList* generatedMeshesOut)
{
    GameTemplateResult result;
    const QString author = config.author.isEmpty() ? QStringLiteral("OpenCK Creator") : config.author;

    const QString meshTargetDir = !config.outputDataDir.isEmpty()
        ? config.outputDataDir
        : data.getPaths().dataDir.absolutePath();
    if (!meshTargetDir.isEmpty())
    {
        QString meshErr;
        result.generatedMeshes = ensureStarterMeshes(meshTargetDir, config.kind, &meshErr);
        if (result.generatedMeshes.isEmpty() && !meshErr.isEmpty())
        {
            result.error = meshErr;
            return result;
        }
        if (generatedMeshesOut)
            *generatedMeshesOut = result.generatedMeshes;
        // Generate procedural tileable terrain DDS diffuse + normal maps separately
        // (kept out of result.generatedMeshes, which only lists meshes/openck_starter/).
        if (config.kind == GameTemplateKind::FantasyRpgStarter
            || config.kind == GameTemplateKind::SciFiShooterStarter)
        {
            QString texErr;
            if (!ProceduralTextureGenerator::generateStarterTerrainTextures(meshTargetDir, nullptr, &texErr))
            {
                result.error = texErr;
                return result;
            }
        }
    }

    data.configureNewFile(config.schemaFormat, {}, author, 0x00000800u);

    if (config.schemaFormat == GameFormat::Game::Morrowind)
    {
        populateTes3(data, config, result);
        return result;
    }

    quint32 nextId = 0x00000800u;

    if (config.kind == GameTemplateKind::BlankOriginal)
    {
        StatRecord floorStat;
        floorStat.blank();
        floorStat.formId = nextId++;
        floorStat.editorId = QStringLiteral("Starter_SanctumFloor");
        floorStat.modelPath = QStringLiteral("meshes/openck_starter/keep_floor.nif");
        data.addStat(floorStat);

        CellRecord cell;
        cell.blank();
        cell.formId = nextId++;
        cell.editorId = QStringLiteral("Starter_Sanctum");
        cell.cellName = QStringLiteral("Starter Sanctum");
        cell.hasFull = true;
        cell.flags = 0x0001;
        cell.hasData = true;
        data.addCell(cell);

        addPlacedRef(data, nextId, cell.formId,
                     QStringLiteral("Starter_SanctumFloorRef"), floorStat.formId,
                     0.0f, 0.0f, 0.0f);

        result.startCellEditorId = cell.editorId;
        result.ok = true;
        return result;
    }

    const bool isFantasy = (config.kind == GameTemplateKind::FantasyRpgStarter);

    // 1. Statics
    auto addStat = [&](const QString& edid, const QString& nif) -> quint32 {
        StatRecord s;
        s.blank();
        s.formId = nextId++;
        s.editorId = edid;
        s.modelPath = nif;
        data.addStat(s);
        return s.formId;
    };

    const quint32 floorId = addStat(QStringLiteral("Starter_KeepFloor"),
                                    QStringLiteral("meshes/openck_starter/keep_floor.nif"));
    const quint32 wallId = addStat(QStringLiteral("Starter_KeepWall"),
                                   QStringLiteral("meshes/openck_starter/keep_wall.nif"));
    const quint32 pillarId = addStat(QStringLiteral("Starter_KeepPillar"),
                                     QStringLiteral("meshes/openck_starter/pillar.nif"));
    const quint32 focalPropId = addStat(
        isFantasy ? QStringLiteral("Starter_SunforgeBeacon") : QStringLiteral("Starter_ReactorCoreProp"),
        isFantasy ? QStringLiteral("meshes/openck_starter/sunforge_beacon.nif") : QStringLiteral("meshes/openck_starter/reactor_core.nif"));

    quint32 extLandmarkId = 0;
    quint32 extCoverOrBeaconId = focalPropId;
    quint32 extNaturalAId = 0;
    quint32 extNaturalBId = 0;
    if (isFantasy)
    {
        extNaturalAId = addStat(QStringLiteral("Starter_PineTree"), QStringLiteral("meshes/openck_starter/pine_tree.nif"));
        extNaturalBId = addStat(QStringLiteral("Starter_Boulder"), QStringLiteral("meshes/openck_starter/boulder.nif"));
        extLandmarkId = addStat(QStringLiteral("Starter_LanternPost"), QStringLiteral("meshes/openck_starter/lantern_post.nif"));
    }
    else
    {
        extCoverOrBeaconId = addStat(QStringLiteral("Starter_CoverBarrier"), QStringLiteral("meshes/openck_starter/cover_barrier.nif"));
        extNaturalAId = addStat(QStringLiteral("Starter_RockSpire"), QStringLiteral("meshes/openck_starter/rock_spire.nif"));
        extNaturalBId = addStat(QStringLiteral("Starter_SciPylon"), QStringLiteral("meshes/openck_starter/sci_pylon.nif"));
        extLandmarkId = extNaturalBId;
    }

    // 2. Doors
    auto addDoor = [&](const QString& edid, const QString& full) -> quint32 {
        DoorRecord d;
        d.blank();
        d.formId = nextId++;
        d.editorId = edid;
        d.fullName = full;
        d.modelPath = QStringLiteral("meshes/openck_starter/door_arch.nif");
        d.hasEdid = true;
        setFullAndModel(d.components, d.fullName, d.modelPath);
        data.getDoorCollection().add(d);
        return d.formId;
    };

    const quint32 doorAId = addDoor(
        isFantasy ? QStringLiteral("Starter_KeepToCatacombDoor") : QStringLiteral("Starter_DeckToReactorDoor"),
        isFantasy ? QStringLiteral("Ironvault Gate") : QStringLiteral("Reactor Airlock"));
    const quint32 doorBId = addDoor(
        isFantasy ? QStringLiteral("Starter_CatacombToKeepDoor") : QStringLiteral("Starter_ReactorToDeckDoor"),
        isFantasy ? QStringLiteral("Sunforge Ascent") : QStringLiteral("Command Airlock"));

    // 3. Ammo
    auto addAmmo = [&](const QString& edid, const QString& full, const QString& nif, float dmg, quint32 val) -> quint32 {
        AmmoRecord a;
        a.blank();
        a.formId = nextId++;
        a.editorId = edid;
        a.fullName = full;
        a.modelPath = nif;
        a.speed = 3200.0f;
        a.weight = 0.05f;
        a.value = val;
        a.damage = dmg;
        a.dataSize = 20;
        setFullAndModel(a.components, full, nif);
        data.getAmmoCollection().add(a);
        return a.formId;
    };

    const quint32 ammoId = addAmmo(
        isFantasy ? QStringLiteral("Starter_SilverBolt") : QStringLiteral("Starter_FusionCell"),
        isFantasy ? QStringLiteral("Silver Bolt") : QStringLiteral("Fusion Cell"),
        isFantasy ? QStringLiteral("meshes/openck_starter/silver_bolt.nif") : QStringLiteral("meshes/openck_starter/ammo_cell.nif"),
        isFantasy ? 8.0f : 10.0f,
        isFantasy ? 4u : 6u);

    // 4. Weapons
    auto addWeap = [&](const QString& edid, const QString& full, const QString& nif,
                       quint32 weapType, float dmg, float spd, float reach, float wt, quint32 val) -> quint32 {
        WeaponRecord w;
        w.blank();
        w.formId = nextId++;
        w.editorId = edid;
        w.fullName = full;
        w.modelPath = nif;
        w.weaponType = weapType;
        w.damage = dmg;
        w.speed = spd;
        w.reach = reach;
        w.weight = wt;
        w.value = val;
        w.hasEdid = true;
        w.hasData = true;
        // Preserve damage inside DNAM raw subrecord for TES4/Skyrim round-trip
        QByteArray dnam(12, '\0');
        quint16 dmgU16 = static_cast<quint16>(dmg);
        std::memcpy(dnam.data() + 0, &dmgU16, 2);
        std::memcpy(dnam.data() + 4, &ammoId, 4);
        w.rawSubRecords.append(RawSubRecord{ NAME('DNAM'), dnam });
        data.addWeapon(w);
        return w.formId;
    };

    const quint32 weap1Id = addWeap(
        isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine"),
        isFantasy ? QStringLiteral("Sunsteel Blade") : QStringLiteral("Pulse Carbine"),
        isFantasy ? QStringLiteral("meshes/openck_starter/hero_blade.nif") : QStringLiteral("meshes/openck_starter/pulse_carbine.nif"),
        isFantasy ? 1u : 5u,
        isFantasy ? 18.0f : 22.0f,
        1.2f,
        isFantasy ? 1.1f : 32.0f,
        isFantasy ? 3.5f : 4.2f,
        isFantasy ? 120u : 240u);

    const quint32 weap2Id = addWeap(
        isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm"),
        isFantasy ? QStringLiteral("Runebolt Arbalest") : QStringLiteral("Plasma Sidearm"),
        isFantasy ? QStringLiteral("meshes/openck_starter/arbalest.nif") : QStringLiteral("meshes/openck_starter/plasma_sidearm.nif"),
        5u,
        isFantasy ? 24.0f : 18.0f,
        1.0f,
        35.0f,
        isFantasy ? 4.8f : 2.2f,
        isFantasy ? 180u : 150u);

    // 5. Armor
    auto addArmo = [&](const QString& edid, const QString& full, const QString& nif,
                       quint32 rating, float wt, quint32 val) -> quint32 {
        ArmorRecord ar;
        ar.blank();
        ar.formId = nextId++;
        ar.editorId = edid;
        ar.fullName = full;
        ar.modelPath = nif;
        ar.armorRating = rating;
        ar.weight = wt;
        ar.value = val;
        ar.hasEdid = true;
        ar.hasDnam = true;
        ar.dnamWidth = 4;
        ar.hasData = true;
        data.addArmor(ar);
        return ar.formId;
    };

    const quint32 armorId = addArmo(
        isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig"),
        isFantasy ? QStringLiteral("Sunward Cuirass") : QStringLiteral("Vanguard Exo-Rig"),
        isFantasy ? QStringLiteral("meshes/openck_starter/sunward_cuirass.nif") : QStringLiteral("meshes/openck_starter/exo_rig.nif"),
        isFantasy ? 25u : 30u,
        12.0f,
        220u);

    // 6. Alchemy
    auto addAlch = [&](const QString& edid, const QString& full, const QString& nif,
                       float wt, quint32 val) -> quint32 {
        AlchRecord al;
        al.blank();
        al.formId = nextId++;
        al.editorId = edid;
        al.modelPath = nif;
        al.weight = wt;
        al.value = val;
        al.hasEdid = true;
        al.hasData = true;
        al.dataFields = 2;
        al.rawSubRecords.append(RawSubRecord{ NAME('FULL'), makeZBytes(full) });
        data.addAlch(al);
        return al.formId;
    };

    const quint32 alch1Id = addAlch(
        isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit"),
        isFantasy ? QStringLiteral("Vitality Draught") : QStringLiteral("Nano-Medkit"),
        isFantasy ? QStringLiteral("meshes/openck_starter/potion_vial.nif") : QStringLiteral("meshes/openck_starter/med_injector.nif"),
        0.5f, 35u);

    quint32 alch2Id = 0;
    if (isFantasy)
    {
        alch2Id = addAlch(QStringLiteral("Starter_AetherElixir"),
                          QStringLiteral("Aether Elixir"),
                          QStringLiteral("meshes/openck_starter/potion_vial.nif"),
                          0.5f, 40u);
    }

    // 7. Spells
    auto addSpel = [&](const QString& edid, const QString& full, quint32 cost, quint32 spellType) -> quint32 {
        SpellRecord sp;
        sp.blank();
        sp.formId = nextId++;
        sp.editorId = edid;
        sp.fullName = full;
        sp.cost = cost;
        sp.spellType = spellType;
        sp.hasSpit = true;
        if (config.schemaFormat == GameFormat::Game::Skyrim
            || config.schemaFormat == GameFormat::Game::Fallout4
            || config.schemaFormat == GameFormat::Game::Starfield)
        {
            // Skyrim SE / FO4 / Starfield SPIT is 36 bytes (12 base + 24 extra).
            sp.spitExtra = QByteArray(24, '\0');
        }
        data.addSpell(sp);
        return sp.formId;
    };

    const quint32 spell1Id = addSpel(
        isFantasy ? QStringLiteral("Starter_SparkBolt") : QStringLiteral("Starter_ShieldSurge"),
        isFantasy ? QStringLiteral("Spark Bolt") : QStringLiteral("Shield Surge"),
        isFantasy ? 15u : 18u,
        0u);

    if (isFantasy)
    {
        addSpel(QStringLiteral("Starter_MendLight"),
                QStringLiteral("Mend Light"),
                12u, 0u);
    }

    // 8. Container (CONT + CNTO)
    const quint32 contId = [&]() -> quint32 {
        ContRecord c;
        c.blank();
        c.formId = nextId++;
        c.editorId = isFantasy ? QStringLiteral("Starter_ArmoryChest") : QStringLiteral("Starter_SupplyLocker");
        c.modelPath = QStringLiteral("meshes/openck_starter/crate.nif");
        c.flags = 0;
        const QString contFull = isFantasy ? QStringLiteral("Sunforge Armory Chest") : QStringLiteral("Orbital Supply Locker");
        c.rawSubRecords.append(RawSubRecord{ NAME('FULL'), makeZBytes(contFull) });

        auto* tc = static_cast<tescomponents::TESContainer_Component*>(
            c.components.findByName(QStringLiteral("TESContainer")));
        if (tc)
        {
            tc->items.append({ weap1Id, 1 });
            if (isFantasy)
            {
                tc->items.append({ armorId, 1 });
                tc->items.append({ alch1Id, 2 });
            }
            else
            {
                tc->items.append({ ammoId, 24 });
                tc->items.append({ alch1Id, 2 });
            }
            c.inventoryControl = static_cast<quint32>(tc->items.size());
        }

        c.loadOrder.append(NAME('EDID'));
        c.loadOrder.append(NAME('FULL'));
        c.loadOrder.append(NAME('MODL'));
        c.loadOrder.append(NAME('FNAM'));
        c.loadOrder.append(NAME('DATA'));
        c.loadOrder.append(NAME('COCT'));
        if (tc)
        {
            for (int i = 0; i < tc->items.size(); ++i)
                c.loadOrder.append(NAME('CNTO'));
        }
        data.addCont(c);
        return c.formId;
    }();

    // 9. NPCs
    const bool useExtendedAcbs = (config.schemaFormat == GameFormat::Game::Skyrim
        || config.schemaFormat == GameFormat::Game::Fallout4
        || config.schemaFormat == GameFormat::Game::Starfield);
    auto addNpc = [&](const QString& edid, const QString& full, quint8 aggression,
                      quint32 hp, quint32 level, const QVector<quint32>& items, quint32 spellId) -> quint32 {
        NpcRecord npc;
        npc.blank();
        npc.formId = nextId++;
        npc.editorId = edid;
        npc.fullName = full;
        npc.level = level;
        npc.acbs.level = static_cast<qint16>(level);
        npc.acbs.speedMult = 100;
        if (auto* ab = static_cast<tescomponents::TESActorBaseData_Component*>(
                npc.components.findByName(QStringLiteral("TESActorBaseData"))))
        {
            ab->extendedAcbs = useExtendedAcbs;
        }
        npc.health = hp;
        npc.magicka = 80;
        npc.stamina = 100;
        npc.inventoryItems = items;
        if (spellId != 0)
            npc.spells.append(spellId);
        setNpcAggression(npc, aggression);
        npc.rawSubRecords.append(RawSubRecord{
            NAME('MODL'),
            makeZBytes(QStringLiteral("meshes/openck_starter/npc_humanoid.nif"))
        });
        data.addNpc(npc);
        return npc.formId;
    };

    const quint32 mentorNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_ElderAlaric") : QStringLiteral("Starter_CmdrVance"),
        isFantasy ? QStringLiteral("Elder Alaric") : QStringLiteral("Cmdr. Vance"),
        0, 150, 10, { weap1Id }, spell1Id);

    const quint32 secondNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_MiraVarn") : QStringLiteral("Starter_SynthDrone01"),
        isFantasy ? QStringLiteral("Mira Varn") : QStringLiteral("Rogue Recon Drone"),
        isFantasy ? 0 : 2, isFantasy ? 120 : 60, isFantasy ? 8 : 3,
        { isFantasy ? weap2Id : ammoId }, 0);

    const quint32 bossNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander"),
        isFantasy ? QStringLiteral("Ashblade Marauder") : QStringLiteral("Rogue Unit Prime"),
        2, 110, 6, { weap1Id }, 0);

    const quint32 outdoorScoutId = addNpc(
        isFantasy ? QStringLiteral("Starter_ValleyScout") : QStringLiteral("Starter_OutpostDrone"),
        isFantasy ? QStringLiteral("Valley Raider Scout") : QStringLiteral("Perimeter Recon Drone"),
        2, isFantasy ? 75 : 65, 3, { isFantasy ? weap1Id : ammoId }, 0);

    // 10. Global Variable (GLOB)
    const quint32 globId = [&]() -> quint32 {
        GlobalVariable g;
        g.blank();
        g.formId = nextId++;
        g.editorId = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
        g.constant = false;
        g.hasType = true;
        g.value.setFloat(0.0f);
        data.addGlobVar(g);
        return g.formId;
    }();
    Q_UNUSED(globId);

    // 11. Quest (QUST)
    const QString questEdid = isFantasy ? QStringLiteral("Starter_SunforgeTrial") : QStringLiteral("Starter_ReactorBreach");
    const quint32 questId = [&]() -> quint32 {
        QuestRecord q;
        q.blank();
        q.formId = nextId++;
        q.editorId = questEdid;
        q.questName = isFantasy ? QStringLiteral("Trial of the Sunforge") : QStringLiteral("Contain the Reactor Breach");
        q.questDesc = isFantasy
            ? QStringLiteral("Speak with Elder Alaric and defeat the Ashblade Marauder in Ironvault Catacomb.")
            : QStringLiteral("Report to Cmdr. Vance and neutralize Rogue Unit Prime in the Reactor Core.");
        q.hasEdid = true;
        q.stageIds = { 0u, 10u, 20u, 30u };
        q.stageFlags = { 0, 0, 0, 1 };
        q.stageDescriptions = {
            QStringLiteral("Speak with the hub commander to begin."),
            isFantasy ? QStringLiteral("Enter Ironvault Catacomb and defeat the Ashblade Marauder.")
                      : QStringLiteral("Enter the Reactor Core and neutralize Rogue Unit Prime."),
            isFantasy ? QStringLiteral("Return to Elder Alaric at Sunforge Keep.")
                      : QStringLiteral("Return to Cmdr. Vance on the Orbital Command Deck."),
            QStringLiteral("Quest completed.")
        };
        if (config.schemaFormat == GameFormat::Game::Skyrim
            || config.schemaFormat == GameFormat::Game::Fallout4
            || config.schemaFormat == GameFormat::Game::Starfield)
        {
            // Real Skyrim SE DNAM (12 bytes): flags=0x0111 (StartGameEnabled|AllowRepeatedStages),
            // priority=50, unused=0, questType=1 (MainQuest).
            QByteArray dnam(12, '\0');
            const quint16 qFlags = 0x0111;
            const quint8 qPriority = 50;
            const quint32 qType = 1;
            std::memcpy(dnam.data() + 0, &qFlags, 2);
            std::memcpy(dnam.data() + 2, &qPriority, 1);
            std::memcpy(dnam.data() + 8, &qType, 4);
            q.rawSubRecords.append(RawSubRecord{ NAME('DNAM'), dnam });

            // Real Skyrim SE objectives: QOBJ(u16) + FNAM(u32) + NNAM(ZString).
            auto appendObjective = [&](quint16 objIndex, const QString& text) {
                QByteArray qobj(2, '\0');
                std::memcpy(qobj.data(), &objIndex, 2);
                q.rawSubRecords.append(RawSubRecord{ NAME('QOBJ'), qobj });
                q.rawSubRecords.append(RawSubRecord{ NAME('FNAM'), QByteArray(4, '\0') });
                q.rawSubRecords.append(RawSubRecord{ NAME('NNAM'), makeZBytes(text) });
            };
            appendObjective(10, isFantasy
                ? QStringLiteral("Defeat the Ashblade Marauder in Ironvault Catacomb")
                : QStringLiteral("Neutralize Rogue Unit Prime in the Reactor Core"));
            appendObjective(20, isFantasy
                ? QStringLiteral("Return to Elder Alaric at Sunforge Keep")
                : QStringLiteral("Report back to Cmdr. Vance on the Orbital Command Deck"));
        }
        data.addQuest(q);
        return q.formId;
    }();

    // 12. Dialogue (DIAL -> INFO + CTDA + scriptFragment)
    auto addDialTopic = [&](const QString& dialEdid,
                            const QString& topicText,
                            const QString& infoEdid,
                            const QString& responseText,
                            const CtdaCondition& cond,
                            const QString& fragment) {
        const quint32 dialFormId = nextId++;
        const quint32 infoFormId = nextId++;

        InfoRecord info;
        info.blank();
        info.formId = infoFormId;
        info.editorId = infoEdid;
        info.responseText = responseText;
        info.hasCnam = true;
        info.targetId = mentorNpcId;
        info.hasTloi = true;
        info.conditions.append(cond);
        info.scriptFragment = fragment;
        if (!fragment.isEmpty()
            && (config.schemaFormat == GameFormat::Game::Skyrim
                || config.schemaFormat == GameFormat::Game::Fallout4))
        {
            const QString scriptName = QStringLiteral("TIF__") + infoEdid;
            const QString fragFuncName = QStringLiteral("Fragment_0");
            const quint16 pexGameId = (config.schemaFormat == GameFormat::Game::Fallout4) ? 2 : 1;

            QVector<Papyrus::FragmentBinding> bindings;
            bindings.append({ questEdid, questEdid, QStringLiteral("Quest"), questId });
            bindings.append({
                isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine"),
                isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine"),
                QStringLiteral("Form"),
                weap1Id
            });
            bindings.append({
                isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm"),
                isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm"),
                QStringLiteral("Form"),
                weap2Id
            });
            bindings.append({
                isFantasy ? QStringLiteral("Starter_SilverBolt") : QStringLiteral("Starter_FusionCell"),
                isFantasy ? QStringLiteral("Starter_SilverBolt") : QStringLiteral("Starter_FusionCell"),
                QStringLiteral("Form"),
                ammoId
            });
            bindings.append({
                isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig"),
                isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig"),
                QStringLiteral("Form"),
                armorId
            });
            bindings.append({
                isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit"),
                isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit"),
                QStringLiteral("Form"),
                alch1Id
            });

            const Papyrus::CompiledFragmentResult compiled = Papyrus::PexWriter::compileTopicInfoFragment(
                scriptName,
                fragFuncName,
                fragment,
                bindings,
                pexGameId,
                config.author.isEmpty() ? QStringLiteral("OpenCK Creator") : config.author);

            for (const QString& w : compiled.warnings)
                result.warnings.append(QStringLiteral("%1: %2").arg(scriptName, w));

            info.rawSubRecords.append(RawSubRecord{ NAME('VMAD'), VmadData::pack(compiled.vmad) });

            if (!config.outputDataDir.isEmpty())
            {
                const QString pscPath = QDir(config.outputDataDir).filePath(
                    QStringLiteral("Scripts/Source/%1.psc").arg(scriptName));
                const QString pexPath = QDir(config.outputDataDir).filePath(
                    QStringLiteral("Scripts/%1.pex").arg(scriptName));
                QDir().mkpath(QFileInfo(pscPath).absolutePath());
                QFile pscFile(pscPath);
                if (pscFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    pscFile.write(compiled.pscSource.toUtf8());

                QString pexErr;
                if (!Papyrus::PexWriter::savePexFile(pexPath, compiled.pexSpec, &pexErr))
                    result.warnings.append(QStringLiteral("Failed to write PEX '%1': %2").arg(pexPath, pexErr));
            }
        }
        data.addInfo(info);

        DialRecord dial;
        dial.blank();
        dial.formId = dialFormId;
        dial.editorId = dialEdid;
        dial.topicName = topicText;
        dial.hasEdid = true;
        dial.hasInam = true;
        dial.responseIds.append(infoFormId);
        data.addDial(dial);

        data.setInfoParentDial(infoFormId, dialFormId);
    };

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_GreetingTopic") : QStringLiteral("Starter_CommandBriefingTopic"),
        isFantasy ? QStringLiteral("Greetings, initiate") : QStringLiteral("Status report, Commander"),
        QStringLiteral("Starter_InfoBriefing"),
        isFantasy
            ? QStringLiteral("Welcome to Sunforge Keep! Take this Sunsteel Blade, enter Ironvault Catacomb, and defeat the Ashblade Marauder.")
            : QStringLiteral("Reactor Core is compromised! Take this Pulse Carbine and Fusion Cells, enter the Reactor Core, and neutralize Rogue Unit Prime."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 0.0f),
        isFantasy
            ? QStringLiteral("SetStage(\"Starter_SunforgeTrial\", 10)\nAddItem(\"Starter_SunsteelBlade\", 1)")
            : QStringLiteral("SetStage(\"Starter_ReactorBreach\", 10)\nAddItem(\"Starter_PulseCarbine\", 1)\nAddItem(\"Starter_FusionCell\", 24)"));

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_StatusTopic") : QStringLiteral("Starter_ReactorStatusTopic"),
        isFantasy ? QStringLiteral("What is my task?") : QStringLiteral("Repeat my orders"),
        QStringLiteral("Starter_InfoStatus"),
        isFantasy
            ? QStringLiteral("Head through the Ironvault Gate and defeat the Ashblade Marauder.")
            : QStringLiteral("Proceed through the Reactor Airlock and eliminate Rogue Unit Prime."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 10.0f),
        QString());

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_TurnInTopic") : QStringLiteral("Starter_ReactorReportTopic"),
        isFantasy ? QStringLiteral("The Marauder is defeated") : QStringLiteral("The Reactor Core is clear"),
        QStringLiteral("Starter_InfoTurnIn"),
        isFantasy
            ? QStringLiteral("Well fought, initiate! Sunforge Keep owes you a great debt.")
            : QStringLiteral("Outstanding work. The Orbital Deck and Reactor Core are secure."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 20.0f),
        isFantasy
            ? QStringLiteral("SetStage(\"Starter_SunforgeTrial\", 30)\nShowMessage(\"Victory! The Sunforge stands secure.\")")
            : QStringLiteral("SetStage(\"Starter_ReactorBreach\", 30)\nShowMessage(\"Reactor Core stabilized. Orbital Deck secure.\")"));

    // 13. Script (SCPT)
    {
        ScriptRecord scpt;
        scpt.blank();
        scpt.formId = nextId++;
        scpt.editorId = isFantasy ? QStringLiteral("Starter_BossWatcherScript") : QStringLiteral("Starter_ReactorMonitorScript");
        const QString bossEdid = isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander");
        const QString globEdid = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
        const QString msgText = isFantasy
            ? QStringLiteral("The Ashblade Marauder is defeated! Return to Elder Alaric.")
            : QStringLiteral("Rogue Unit Prime neutralized! Report back to Cmdr. Vance.");
        scpt.scriptText = QStringLiteral(
            "scn %1\n"
            "short triggered\n"
            "begin GameMode\n"
            "if (triggered == 0)\n"
            "    if (GetStage(\"%2\") == 10)\n"
            "        if (IsActorDead(\"%3\") == 1)\n"
            "            set triggered to 1\n"
            "            SetStage(\"%2\", 20)\n"
            "            SetGlobalValue(\"%4\", 1)\n"
            "            ShowMessage(\"%5\")\n"
            "        endif\n"
            "    endif\n"
            "endif\n"
            "end")
            .arg(scpt.editorId, questEdid, bossEdid, globEdid, msgText);
        data.getScptCollection().add(scpt);
    }

    // 14. Cells & Placed References (CELL + REFR + bi-directional XTEL)
    CellRecord hubCell;
    hubCell.blank();
    hubCell.formId = nextId++;
    hubCell.editorId = isFantasy ? QStringLiteral("Starter_SunforgeKeep") : QStringLiteral("Starter_OrbitalDeck");
    hubCell.cellName = isFantasy ? QStringLiteral("Sunforge Keep") : QStringLiteral("Orbital Command Deck");
    hubCell.hasFull = true;
    hubCell.flags = 0x0001;
    hubCell.hasData = true;
    data.addCell(hubCell);

    CellRecord dungeonCell;
    dungeonCell.blank();
    dungeonCell.formId = nextId++;
    dungeonCell.editorId = isFantasy ? QStringLiteral("Starter_IronvaultCatacomb") : QStringLiteral("Starter_ReactorCore");
    dungeonCell.cellName = isFantasy ? QStringLiteral("Ironvault Catacomb") : QStringLiteral("Reactor Core Bay");
    dungeonCell.hasFull = true;
    dungeonCell.flags = 0x0001;
    dungeonCell.hasData = true;
    data.addCell(dungeonCell);

    const quint32 hubDoorRefId = nextId++;
    const quint32 dungeonDoorRefId = nextId++;

    // Hub geometry + actors + chest + items + portal door
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubFloorRef"), floorId, 0.0f, 0.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallNRef"), wallId, 0.0f, 600.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallSRef"), wallId, 0.0f, -600.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallERef"), wallId, 600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallWRef"), wallId, -600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarNWRef"), pillarId, -300.0f, 300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarNERef"), pillarId, 300.0f, 300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarSWRef"), pillarId, -300.0f, -300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarSERef"), pillarId, 300.0f, -300.0f, 0.0f);
    if (isFantasy)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubBeaconRef"), focalPropId, 0.0f, 360.0f, 0.0f);

    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_MentorNpcRef"), mentorNpcId, 0.0f, 220.0f, 0.0f, 0.0f, 0.0f, kPi);
    if (isFantasy)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_QuartermasterRef"), secondNpcId, -220.0f, 180.0f, 0.0f, 0.0f, 0.0f, kPi * 0.75f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubChestRef"), contId, 240.0f, 200.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWeaponPickupRef"), weap1Id, 140.0f, 120.0f, 20.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPotionPickupRef"), alch1Id, 180.0f, 120.0f, 10.0f);
    if (alch2Id != 0)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubElixirPickupRef"), alch2Id, 210.0f, 120.0f, 10.0f);

    addPlacedRef(data, nextId, hubCell.formId,
                 QStringLiteral("Starter_HubToDungeonDoorRef"), doorAId,
                 0.0f, 560.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                 makeXtelPayload(dungeonDoorRefId, 0.0f, -450.0f, 0.0f, 0.0f, 0.0f, 0.0f),
                 hubDoorRefId);

    // Dungeon geometry + enemies + loot + return portal door
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonFloorRef"), floorId, 0.0f, 0.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallNRef"), wallId, 0.0f, 600.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallSRef"), wallId, 0.0f, -600.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallERef"), wallId, 600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallWRef"), wallId, -600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonPillarWRef"), pillarId, -260.0f, 120.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonPillarERef"), pillarId, 260.0f, 120.0f, 0.0f);
    if (!isFantasy)
        addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonReactorRef"), focalPropId, 0.0f, 400.0f, 0.0f);

    if (!isFantasy)
        addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonDroneRef"), secondNpcId, -180.0f, 180.0f, 0.0f, 0.0f, 0.0f, kPi);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonBossRef"), bossNpcId, 0.0f, 260.0f, 0.0f, 0.0f, 0.0f, kPi);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWeaponPickupRef"), weap2Id, -180.0f, -120.0f, 20.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonAmmoPickupRef"), ammoId, -140.0f, -120.0f, 10.0f);

    addPlacedRef(data, nextId, dungeonCell.formId,
                 QStringLiteral("Starter_DungeonToHubDoorRef"), doorBId,
                 0.0f, -560.0f, 0.0f, 0.0f, 0.0f, kPi, 1.0f,
                 makeXtelPayload(hubDoorRefId, 0.0f, 450.0f, 0.0f, 0.0f, 0.0f, kPi),
                 dungeonDoorRefId);

    if (config.schemaFormat == GameFormat::Game::Skyrim)
    {
        if (!appendStarterTes5Exterior(data, config, hubCell.formId, doorAId,
                                       extLandmarkId, extCoverOrBeaconId,
                                       extNaturalAId, extNaturalBId,
                                       outdoorScoutId, result))
            return result;
    }

    result.startCellEditorId = hubCell.editorId;
    result.ok = true;
    return result;
}

GameTemplateResult GameTemplate::createInDirectory(const GameTemplateConfig& config)
{
    GameTemplateResult result;
    if (config.outputDataDir.trimmed().isEmpty())
    {
        result.error = QStringLiteral("Target output Data directory is empty.");
        return result;
    }

    if (!QDir().mkpath(config.outputDataDir))
    {
        result.error = QStringLiteral("Failed to create Data directory '%1'.").arg(config.outputDataDir);
        return result;
    }

    QString fileName = config.esmFileName.trimmed();
    if (fileName.isEmpty())
        fileName = slugifyTitle(config.gameTitle) + QStringLiteral(".esm");
    else if (!fileName.contains(QLatin1Char('.')))
        fileName += QStringLiteral(".esm");

    const QString pluginPath = QDir(config.outputDataDir).filePath(fileName);

    FilePaths paths(QStringLiteral("openck"));
    paths.dataDir.setPath(config.outputDataDir);

    Document doc({}, pluginPath, /*isNew=*/true, NewPluginOptions{}, paths);
    result = populateData(doc.getData(), config, &result.generatedMeshes);
    if (!result.ok)
        return result;

    doc.save(pluginPath);
    const QFileInfo fi(pluginPath);
    if (!fi.exists() || fi.size() <= 0)
    {
        result.ok = false;
        result.error = QStringLiteral("Failed to write starter plugin '%1'.").arg(pluginPath);
        return result;
    }

    result.pluginPath = pluginPath;
    return result;
}
