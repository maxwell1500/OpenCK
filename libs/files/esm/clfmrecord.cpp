#include "clfmrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier1_components.hpp"

void ClfmRecord::initComponents()
{
    components.clear();
}

void ClfmRecord::load(ESMReader& esm, bool)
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
            case 'CNAM': colorRgba = esm.readType<quint32>(); break;
            case 'FNAM': flags = esm.readType<quint32>(); break;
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

void ClfmRecord::save(ESMWriter& esm) const
{
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    bool wroteEdid = false, wroteCnam = false, wroteFnam = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'CNAM':
                if (!wroteCnam) { esm.writeSubData<quint32>('CNAM', colorRgba); wroteCnam = true; }
                break;
            case 'FNAM':
                if (!wroteFnam) { esm.writeSubData<quint32>('FNAM', flags); wroteFnam = true; }
                break;
            default:
                if (!components.writeSubrecord(sub, esm))
                    replay.write(sub, esm);
                break;
        }
    }

    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    if (!wroteCnam)
        esm.writeSubData<quint32>('CNAM', colorRgba);
    if (!wroteFnam)
        esm.writeSubData<quint32>('FNAM', flags);

    replay.writeLeftover(esm);
}

void ClfmRecord::blank()
{
    editorId.clear();
    formId = 0;
    colorRgba = 0;
    flags = 0;
    rawSubRecords.clear();
    loadOrder.clear();
    initComponents();
}
