#include "ecznrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "../../components/tier1_components.hpp"

#include <cstring>

void EcznRecord::initComponents()
{
    components.clear();
}

void EcznRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    initComponents();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        bool handled = false;
        for (auto& c : components.all())
        {
            if (c->canHandle(sub))
            {
                c->handleSubrecord(sub, esm);
                handled = true;
                break;
            }
        }
        if (handled) continue;

        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); break;
            case 'DATA':
            {
                hasData = true;
                QByteArray data;
                esm.readRawSubData(data);
                dataWidth = static_cast<quint8>(qMin<qsizetype>(13, data.size()));
                if (data.size() >= 4) std::memcpy(&zoneFormId, data.constData(), 4);
                if (data.size() >= 8) std::memcpy(&locationFormId, data.constData() + 4, 4);
                if (data.size() >= 12) std::memcpy(&unusedFormId, data.constData() + 8, 4);
                if (data.size() >= 13) flags = static_cast<quint8>(data.at(12));
                dataExtra = data.mid(13);
                break;
            }
            default:
            {
                RawSubRecord raw;
                raw.name = sub;
                esm.readRawSubData(raw.data);
                rawSubRecords.push_back(raw);
                break;
            }
        }
    }
}

void EcznRecord::save(ESMWriter& esm) const
{
    esm.writeSubZString('EDID', editorId);
    const bool emitData = hasData || zoneFormId != 0 || locationFormId != 0
        || unusedFormId != 0 || flags != 0;
    if (emitData)
    {
        const quint8 width = (flags != 0 && dataWidth < 13) ? 13 : dataWidth;
        esm.startSubRecord('DATA');
        if (width >= 4)
            esm.writeRawData(reinterpret_cast<const char*>(&zoneFormId), 4);
        if (width >= 8)
            esm.writeRawData(reinterpret_cast<const char*>(&locationFormId), 4);
        if (width >= 12)
            esm.writeRawData(reinterpret_cast<const char*>(&unusedFormId), 4);
        if (width >= 13)
            esm.writeRawData(reinterpret_cast<const char*>(&flags), 1);
        if (!dataExtra.isEmpty())
            esm.writeRawData(dataExtra.constData(), dataExtra.size());
        esm.endSubRecord();
    }

    for (const auto& raw : rawSubRecords)
    {
        esm.writeRawSubRecord(raw);
    }
}

void EcznRecord::blank()
{
    editorId.clear();
    formId = 0;
    zoneFormId = 0;
    locationFormId = 0;
    unusedFormId = 0;
    flags = 0;
    dataWidth = 12;
    dataExtra.clear();
    hasData = false;
    rawSubRecords.clear();
    initComponents();
}
