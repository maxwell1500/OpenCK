#include "tactrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"

void TactRecord::initComponents()
{
    components.clear();
    components.add<tescomponents::TESModel_Component>();
}

void TactRecord::load(ESMReader& esm, bool)
{
    esm.readHeader();
    formId = esm.currentFormId();
    initComponents();
    loadOrder.clear();
    hasEdid = false;

    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        loadOrder.append(sub);

        if (sub == 'EDID')
        {
            editorId = esm.readZString();
            hasEdid = true;
            continue;
        }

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

        RawSubRecord raw;
        raw.name = sub;
        esm.readRawSubData(raw.data);
        rawSubRecords.push_back(raw);
    }

    if (auto* m = static_cast<tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel"))))
    {
        modelPath = m->modelPath;
    }
}

void TactRecord::save(ESMWriter& esm) const
{
    auto* model = static_cast<tescomponents::TESModel_Component*>(
        const_cast<TactRecord*>(this)->components.findByName(QStringLiteral("TESModel")));
    if (model) model->modelPath = modelPath;

    SubrecordReplay replay;
    replay.init(rawSubRecords);

    bool wroteEdid = false;
    for (NAME sub : loadOrder)
    {
        if (sub == 'EDID')
        {
            if (!wroteEdid && (hasEdid || !editorId.isEmpty()))
            {
                esm.writeSubZString('EDID', editorId);
                wroteEdid = true;
            }
            continue;
        }

        if (!const_cast<TactRecord*>(this)->components.writeSubrecord(sub, esm))
            replay.write(sub, esm);
    }

    if (!wroteEdid && (hasEdid || !editorId.isEmpty()))
        esm.writeSubZString('EDID', editorId);

    const_cast<TactRecord*>(this)->components.saveAll(esm);
    replay.writeLeftover(esm);
}

void TactRecord::blank()
{
    editorId.clear();
    formId = 0;
    flags = 0;
    modelPath.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    hasEdid = false;
    initComponents();
}
