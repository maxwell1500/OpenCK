#include "landrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier3_components.hpp"

#include <cstring>
#include <cmath>
#include <algorithm>

void LandRecord::initComponents()
{
    components.clear();
    components.add<tescomponents::TESFlags_Component>();
}

void LandRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    initComponents();
    loadOrder.clear();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        loadOrder.append(sub);
        bool handled = false;
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); handled = true; break;
            default: break;
        }
        if (handled) continue;

        switch (sub)
        {
            case 'VHGT':
            {
                hasHeightData = true;
                QByteArray data;
                esm.readRawSubData(data);
                if (data.size() >= 4)
                {
                    float vhgtOffset = 0.0f;
                    std::memcpy(&vhgtOffset, data.constData(), 4);
                    // VHGT stores the base offset in 8-unit steps; LandRecord::baseHeight is game units.
                    baseHeight = vhgtOffset * 8.0f;
                }
                for (int z = 0; z < 33; ++z)
                    for (int x = 0; x < 33; ++x)
                    {
                        const int off = 4 + z * 33 + x;
                        heightData[z][x] = off < data.size() ? data.at(off) : 0;
                    }
                heightExtra = data.mid(4 + 33 * 33);
                handled = true;
                break;
            }
            case 'VNML':
            {
                hasNormalData = true;
                QByteArray data;
                esm.readRawSubData(data);
                for (int z = 0; z < 33; ++z)
                    for (int x = 0; x < 33; ++x)
                    {
                        const int off = (z * 33 + x) * 3;
                        if (off + 2 < data.size())
                        {
                            normalData[z][x].nx = data.at(off);
                            normalData[z][x].ny = data.at(off + 1);
                            normalData[z][x].nz = data.at(off + 2);
                        }
                    }
                handled = true;
                break;
            }
            case 'VCLR':
            {
                hasColorData = true;
                QByteArray data;
                esm.readRawSubData(data);
                colorChannels = (data.size() == 33 * 33 * 4) ? 4 : 3;
                for (int z = 0; z < 33; ++z)
                    for (int x = 0; x < 33; ++x)
                    {
                        const int off = (z * 33 + x) * colorChannels;
                        if (off + 2 < data.size())
                        {
                            colorData[z][x].r = data.at(off);
                            colorData[z][x].g = data.at(off + 1);
                            colorData[z][x].b = data.at(off + 2);
                            if (colorChannels == 4 && off + 3 < data.size())
                                colorData[z][x].a = data.at(off + 3);
                        }
                    }
                handled = true;
                break;
            }
            case 'VTEX':
            {
                esm.readRawSubData(vtexRaw);
                numTextureLayers = 0;
                if (vtexRaw.size() <= 20)
                {
                    for (int i = 0; i + 5 <= vtexRaw.size() && numTextureLayers < 4; i += 5)
                    {
                        std::memcpy(&textureLayers[numTextureLayers].textureFormId,
                                    vtexRaw.constData() + i, 4);
                        textureLayers[numTextureLayers].opacity =
                            static_cast<quint8>(vtexRaw.at(i + 4));
                        ++numTextureLayers;
                    }
                }
                handled = true;
                break;
            }
            default: break;
        }
        if (handled) continue;

        for (auto& c : components.all())
            if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        if (handled) continue;
        RawSubRecord raw;
        raw.name = sub;
        esm.readRawSubData(raw.data);
        rawSubRecords.push_back(raw);
    }
    if (auto* f = static_cast<tescomponents::TESFlags_Component*>(
            components.findByName(QStringLiteral("TESFlags"))))
    {
        flags = f->flags;
    }
}

void LandRecord::save(ESMWriter& esm) const
{
    if (auto* f = const_cast<LandRecord*>(this)->components.findByName(
            QStringLiteral("TESFlags")))
    {
        static_cast<tescomponents::TESFlags_Component*>(f)->flags = flags;
    }

    SubrecordReplay replay;
    replay.init(rawSubRecords);

    const auto writeVhgt = [&]()
    {
        esm.startSubRecord('VHGT');
        // VHGT on disk stores the base offset in 8-unit steps (exact IEEE-754 exponent shift).
        esm.writeType<float>(baseHeight / 8.0f);
        for (int z = 0; z < 33; ++z)
            for (int x = 0; x < 33; ++x)
                esm.writeType<qint8>(heightData[z][x]);
        if (!heightExtra.isEmpty())
            esm.writeRawData(heightExtra.constData(), heightExtra.size());
        esm.endSubRecord();
    };
    const auto writeVnml = [&]()
    {
        esm.startSubRecord('VNML');
        for (int z = 0; z < 33; ++z)
            for (int x = 0; x < 33; ++x)
            {
                esm.writeType<qint8>(normalData[z][x].nx);
                esm.writeType<qint8>(normalData[z][x].ny);
                esm.writeType<qint8>(normalData[z][x].nz);
            }
        esm.endSubRecord();
    };
    const auto writeVclr = [&]()
    {
        esm.startSubRecord('VCLR');
        for (int z = 0; z < 33; ++z)
            for (int x = 0; x < 33; ++x)
            {
                esm.writeType<quint8>(colorData[z][x].r);
                esm.writeType<quint8>(colorData[z][x].g);
                esm.writeType<quint8>(colorData[z][x].b);
                if (colorChannels == 4)
                    esm.writeType<quint8>(colorData[z][x].a);
            }
        esm.endSubRecord();
    };
    const auto writeVtex = [&]()
    {
        esm.startSubRecord('VTEX');
        if (!vtexRaw.isEmpty() && vtexRaw.size() > 20)
        {
            esm.writeRawData(vtexRaw.constData(), vtexRaw.size());
        }
        else
        {
            for (int i = 0; i < numTextureLayers; ++i)
            {
                esm.writeType<quint32>(textureLayers[i].textureFormId);
                esm.writeType<quint8>(textureLayers[i].opacity);
            }
        }
        esm.endSubRecord();
    };

    bool wroteEdid = false, wroteVhgt = false, wroteVnml = false,
        wroteVclr = false, wroteVtex = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'VHGT':
                if (!wroteVhgt && hasHeightData) { writeVhgt(); wroteVhgt = true; }
                break;
            case 'VNML':
                if (!wroteVnml && hasNormalData) { writeVnml(); wroteVnml = true; }
                break;
            case 'VCLR':
                if (!wroteVclr && hasColorData) { writeVclr(); wroteVclr = true; }
                break;
            case 'VTEX':
                if (!wroteVtex && (numTextureLayers > 0 || !vtexRaw.isEmpty())) { writeVtex(); wroteVtex = true; }
                break;
            default:
                if (!components.writeSubrecord(sub, esm))
                    replay.write(sub, esm);
                break;
        }
    }

    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    if (!wroteVhgt && hasHeightData)
        writeVhgt();
    if (!wroteVnml && hasNormalData)
        writeVnml();
    if (!wroteVclr && hasColorData)
        writeVclr();
    if (!wroteVtex && (numTextureLayers > 0 || !vtexRaw.isEmpty()))
        writeVtex();

    replay.writeLeftover(esm);
}

void LandRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    cellX = 0;
    cellY = 0;
    baseHeight = 0.0f;
    hasHeightData = false;
    memset(heightData, 0, sizeof(heightData));
    heightExtra.clear();
    hasNormalData = false;
    memset(normalData, 0, sizeof(normalData));
    hasColorData = false;
    memset(colorData, 0, sizeof(colorData));
    colorChannels = 3;
    memset(textureLayers, 0, sizeof(textureLayers));
    numTextureLayers = 0;
    vtexRaw.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    initComponents();
}

void LandRecord::getDecodedHeights(float out[33][33]) const
{
    float rowHeight = baseHeight;
    for (int row = 0; row < 33; ++row)
    {
        rowHeight += static_cast<float>(heightData[row][0]) * 8.0f;
        out[row][0] = rowHeight;
        float colHeight = rowHeight;
        for (int col = 1; col < 33; ++col)
        {
            colHeight += static_cast<float>(heightData[row][col]) * 8.0f;
            out[row][col] = colHeight;
        }
    }
}

void LandRecord::setFromDecodedHeights(float baseH, const float in[33][33])
{
    baseHeight = baseH;
    hasHeightData = true;
    float prevRow = baseHeight;
    for (int row = 0; row < 33; ++row)
    {
        float diffRow = (in[row][0] - prevRow) / 8.0f;
        qint8 deltaRow = static_cast<qint8>(std::clamp<double>(std::round(diffRow), -128.0, 127.0));
        heightData[row][0] = deltaRow;
        prevRow += static_cast<float>(deltaRow) * 8.0f;

        float prevCol = prevRow;
        for (int col = 1; col < 33; ++col)
        {
            float diffCol = (in[row][col] - prevCol) / 8.0f;
            qint8 deltaCol = static_cast<qint8>(std::clamp<double>(std::round(diffCol), -128.0, 127.0));
            heightData[row][col] = deltaCol;
            prevCol += static_cast<float>(deltaCol) * 8.0f;
        }
    }
}

float LandRecord::sampleHeight(float relX, float relY) const
{
    if (!hasHeightData)
        return baseHeight;
    float heights[33][33];
    getDecodedHeights(heights);

    float fx = std::clamp(relX * 32.0f, 0.0f, 32.0f);
    float fy = std::clamp(relY * 32.0f, 0.0f, 32.0f);
    int x0 = static_cast<int>(std::floor(fx));
    int y0 = static_cast<int>(std::floor(fy));
    int x1 = std::min(x0 + 1, 32);
    int y1 = std::min(y0 + 1, 32);
    float tx = fx - static_cast<float>(x0);
    float ty = fy - static_cast<float>(y0);

    float h00 = heights[y0][x0];
    float h10 = heights[y0][x1];
    float h01 = heights[y1][x0];
    float h11 = heights[y1][x1];

    float h0 = h00 * (1.0f - tx) + h10 * tx;
    float h1 = h01 * (1.0f - tx) + h11 * tx;
    return h0 * (1.0f - ty) + h1 * ty;
}
