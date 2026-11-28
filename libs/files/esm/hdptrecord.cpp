#include "hdptrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "../../components/tier1_components.hpp"

void HdptRecord::initComponents()
{
    components.clear();
}

void HdptRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    modelPath.clear();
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
            default:
            {
                RawSubRecord raw;
                raw.name = sub;
                esm.readRawSubData(raw.data);
                if (sub == 'MODL') {
                    const int nul = raw.data.indexOf('\0');
                    modelPath = QString::fromUtf8(raw.data.constData(), nul >= 0 ? nul : raw.data.size());
                }
                rawSubRecords.push_back(raw);
                break;
            }
        }
    }
}

void HdptRecord::save(ESMWriter& esm) const
{
    esm.writeSubZString('EDID', editorId);

    for (const auto& raw : rawSubRecords)
    {
        esm.writeRawSubRecord(raw);
    }
}

void HdptRecord::blank()
{
    editorId.clear();
    formId = 0;
    modelPath.clear();
    rawSubRecords.clear();
    initComponents();
}

void HdptRecord::setModelPath(const QString& path)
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
