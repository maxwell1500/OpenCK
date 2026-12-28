#include "btdterrain.hpp"

#include "io/BtdReader.hpp"
#include "logger.hpp"

// Thin Qt wrapper delegating to zero-Qt openck::BtdReader (single source of truth).
BtdTerrain BtdTerrain::read(const QByteArray& b)
{
    BtdTerrain t;
    openck::BtdReader reader;
    std::string err;
    if (!reader.LoadMemory(reinterpret_cast<const uint8_t*>(b.constData()),
                           static_cast<size_t>(b.size()), &err))
    {
        if (!err.empty())
            LOG_WARNING(QString("BtdTerrain: %1").arg(QString::fromStdString(err)));
        return t;
    }

    const openck::BtdHeader& h = reader.Header();
    t.version = h.version;
    t.worldHeightMin = h.minHeight;
    t.worldHeightMax = h.maxHeight;
    t.resX = h.resX;
    t.resY = h.resY;
    t.cellMinX = h.minCellX;
    t.cellMinY = h.minCellY;
    t.cellMaxX = h.maxCellX;
    t.cellMaxY = h.maxCellY;
    t.nCellsX = h.cellCountX;
    t.nCellsY = h.cellCountY;
    t.ltexCount = h.ltexCount;
    t.ltexFormIds.reserve(static_cast<int>(h.ltexFormIds.size()));
    for (uint32_t fid : h.ltexFormIds)
        t.ltexFormIds.append(fid);

    std::vector<uint16_t> lod4H, lod4T;
    if (reader.LoadLod4Maps(lod4H, lod4T, &err))
    {
        t.heightMapLOD4.resize(static_cast<int>(lod4H.size()));
        t.landTexturesLOD4.resize(static_cast<int>(lod4T.size()));
        for (size_t i = 0; i < lod4H.size(); ++i)
        {
            t.heightMapLOD4[static_cast<int>(i)] = lod4H[i];
            t.landTexturesLOD4[static_cast<int>(i)] = lod4T[i];
        }
    }

    std::vector<uint16_t> cellH, cellT;
    if (reader.LoadCellRaw(h.minCellX, h.minCellY, cellH, cellT, &err))
    {
        t.cellHeightMap.resize(static_cast<int>(cellH.size()));
        t.cellLandTextures.resize(static_cast<int>(cellT.size()));
        for (size_t i = 0; i < cellH.size(); ++i)
        {
            t.cellHeightMap[static_cast<int>(i)] = cellH[i];
            t.cellLandTextures[static_cast<int>(i)] = cellT[i];
        }
    }
    else if (!err.empty())
    {
        LOG_WARNING(QString("BtdTerrain: LOD0 block decompress failed (%1)").arg(QString::fromStdString(err)));
    }

    t.ok = true;
    return t;
}
