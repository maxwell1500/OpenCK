#include "apparatusrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"

#include <cstring>

void AppaRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    loadOrder.clear();
    modelPath.clear();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        loadOrder.append(sub);
        bool handled = false;
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); handled = true; break;
            case 'DATA':
            {
                hasData = true;
                QByteArray data;
                esm.readRawSubData(data);
                dataWidth = static_cast<quint8>(qMin<qsizetype>(12, data.size()));
                if (data.size() >= 4) std::memcpy(&type, data.constData(), 4);
                if (data.size() >= 8) std::memcpy(&value, data.constData() + 4, 4);
                if (data.size() >= 12) std::memcpy(&weight, data.constData() + 8, 4);
                dataExtra = data.mid(12);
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
        if (sub == 'MODL') {
            const int nul = raw.data.indexOf('\0');
            modelPath = QString::fromUtf8(raw.data.constData(), nul >= 0 ? nul : raw.data.size());
        }
        rawSubRecords.push_back(raw);
    }
}

void AppaRecord::save(ESMWriter& esm) const
{
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    const auto writeData = [&]()
    {
        const quint8 width = hasData && dataWidth != 0 ? dataWidth : 12;
        esm.startSubRecord('DATA');
        esm.writeType<quint32>(type);
        if (width >= 8)
            esm.writeType<float>(value);
        if (width >= 12)
            esm.writeType<float>(weight);
        if (!dataExtra.isEmpty())
            esm.writeRawData(dataExtra.constData(), dataExtra.size());
        esm.endSubRecord();
    };

    bool wroteEdid = false, wroteData = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'DATA':
                if (!wroteData) { writeData(); wroteData = true; }
                break;
            default:
                if (!components.writeSubrecord(sub, esm))
                    replay.write(sub, esm);
                break;
        }
    }

    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    if (!wroteData && hasData)
        writeData();

    replay.writeLeftover(esm);
}

void AppaRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    type = 0;
    value = 0;
    weight = 0;
    dataExtra.clear();
    dataWidth = 0;
    hasData = false;
    modelPath.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    components.clear();
}

void AppaRecord::setModelPath(const QString& path)
{
    modelPath = path;
    QByteArray bytes = path.toUtf8();
    bytes.append('\0');
    for (auto& raw : rawSubRecords) {
        if (raw.name == 'MODL') {
            raw.data = bytes;
            return;
        }
    }
    rawSubRecords.push_back(RawSubRecord{ 'MODL', bytes });
}
