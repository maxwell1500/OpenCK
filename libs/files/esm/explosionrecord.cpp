#include "explosionrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"

void ExplRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    modelPath.clear();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        bool handled = false;
        switch (sub) {
        case 'EDID': editorId = esm.readZString(); handled = true; break;
        default: break;
        }
        if (handled) continue;
        for (auto& c : components.all())
            if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        if (handled) continue;
        RawSubRecord raw; raw.name = sub; esm.readRawSubData(raw.data);
        if (sub == 'MODL') {
            const int nul = raw.data.indexOf('\0');
            modelPath = QString::fromUtf8(raw.data.constData(), nul >= 0 ? nul : raw.data.size());
        }
        rawSubRecords.push_back(raw);
    }
}

void ExplRecord::save(ESMWriter& esm) const
{
    esm.writeSubZString('EDID', editorId);
    components.saveAll(esm);
    for (const auto& raw : rawSubRecords) {
        esm.writeRawSubRecord(raw);
    }
}

void ExplRecord::blank() { editorId = ""; formId = 0; flags = 0; modelPath.clear(); rawSubRecords.clear(); components.clear(); verbatimBody.clear(); verbatimFlags = 0; verbatimSnapshot.reset(); }

void ExplRecord::setModelPath(const QString& path)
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
