#include "staticcollectionrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier1_components.hpp"
void StaticCollectionRecord::initComponents() {
    components.clear();
    components.add<tescomponents::TESModel_Component>();
}
void StaticCollectionRecord::load(ESMReader& esm, bool) {
    esm.readHeader(); formId = esm.currentFormId();
    initComponents();
    loadOrder.clear();
    while (esm.isRecLeft()) {
        NAME sub = esm.readNSubHeader(); if (sub == 0) break;
        loadOrder.append(sub);
        bool handled = false;
        switch (sub) { case 'EDID': editorId = esm.readZString(); handled = true; break; default: break; }
        if (handled) continue;
        for (auto& c : components.all()) if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        if (handled) continue;
        RawSubRecord raw; raw.name = sub; esm.readRawSubData(raw.data); rawSubRecords.push_back(raw);
    }
    if (auto* m = static_cast<tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel"))))
        modelPath = m->modelPath;
}
void StaticCollectionRecord::save(ESMWriter& esm) const {
    if (auto* m = static_cast<tescomponents::TESModel_Component*>(
            const_cast<StaticCollectionRecord*>(this)->components.findByName(
                QStringLiteral("TESModel"))))
        m->modelPath = modelPath;
    SubrecordReplay replay;
    replay.init(rawSubRecords);
    bool wroteEdid = false;
    for (NAME sub : loadOrder) {
        if (sub == 'EDID') {
            if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
        } else if (!components.writeSubrecord(sub, esm)) {
            replay.write(sub, esm);
        }
    }
    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    replay.writeLeftover(esm);
}
void StaticCollectionRecord::blank() {
    editorId = "";
    formId = 0;
    flags = 0;
    modelPath.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    initComponents();
}
