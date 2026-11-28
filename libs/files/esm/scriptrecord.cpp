#include "scriptrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"

#include <cstring>

void ScriptRecord::load(ESMReader& esm, bool) {
    esm.readHeader(); formId = esm.currentFormId();
    loadOrder.clear();
    while (esm.isRecLeft()) {
        NAME sub = esm.readNSubHeader(); if (sub == 0) break;
        loadOrder.append(sub);
        bool handled = false;
        switch (sub) {
        case 'EDID': editorId = esm.readZString(); handled = true; break;
        case 'SCHR': case 'SCHD':
        {
            hasScriptHeader = true;
            scriptHeaderSpelling = sub;
            esm.readRawSubData(scriptHeaderRaw);
            if (scriptHeaderRaw.size() >= 2)
                std::memcpy(&scriptType, scriptHeaderRaw.constData(), 2);
            handled = true;
            break;
        }
        case 'SCDA': esm.readRawSubData(compiledData); handled = true; break;
        case 'SCTX':
        {
            hasScriptText = true;
            esm.readRawSubData(scriptTextRaw);
            int len = scriptTextRaw.indexOf('\0');
            if (len < 0) len = scriptTextRaw.size();
            scriptText = QString::fromUtf8(scriptTextRaw.constData(), len);
            handled = true;
            break;
        }
        case 'SCRO': refObjects.append(esm.readType<quint32>()); handled = true; break;
        default: break;
        }
        if (handled) continue;
        for (auto& c : components.all()) if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        if (handled) continue;
        RawSubRecord raw; raw.name = sub; esm.readRawSubData(raw.data); rawSubRecords.push_back(raw);
    }
}
void ScriptRecord::save(ESMWriter& esm) const {
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    const auto writeText = [&]() {
        if (hasScriptText) {
            int len = scriptTextRaw.indexOf('\0');
            if (len < 0) len = scriptTextRaw.size();
            const QString original = QString::fromUtf8(scriptTextRaw.constData(), len);
            if (original == scriptText) {
                esm.startSubRecord('SCTX');
                esm.writeRawData(scriptTextRaw.constData(), scriptTextRaw.size());
                esm.endSubRecord();
                return;
            }
        }
        esm.writeSubZString('SCTX', scriptText);
    };

    bool wroteEdid = false, wroteHeader = false, wroteText = false;
    int nextRef = 0;
    for (NAME sub : loadOrder) {
        switch (sub) {
        case 'EDID':
            if (!wroteEdid) { if (!editorId.isEmpty()) esm.writeSubZString('EDID', editorId); wroteEdid = true; }
            break;
        case 'SCHR': case 'SCHD':
            if (!wroteHeader) {
                QByteArray raw = scriptHeaderRaw;
                if (raw.size() >= 2) std::memcpy(raw.data(), &scriptType, 2);
                esm.startSubRecord(scriptHeaderSpelling);
                esm.writeRawData(raw.constData(), raw.size());
                esm.endSubRecord();
                wroteHeader = true;
            }
            break;
        case 'SCDA':
            if (!compiledData.isEmpty()) { esm.startSubRecord('SCDA'); esm.writeRawData(compiledData.data(), compiledData.size()); esm.endSubRecord(); }
            break;
        case 'SCTX':
            if (!wroteText) { writeText(); wroteText = true; }
            break;
        case 'SCRO':
            if (nextRef < refObjects.size()) esm.writeSubData<quint32>('SCRO', refObjects[nextRef++]);
            break;
        default:
            if (!components.writeSubrecord(sub, esm)) replay.write(sub, esm);
            break;
        }
    }

    if (!wroteEdid && !editorId.isEmpty()) esm.writeSubZString('EDID', editorId);
    if (!wroteHeader && hasScriptHeader) {
        QByteArray raw = scriptHeaderRaw;
        if (raw.size() >= 2) std::memcpy(raw.data(), &scriptType, 2);
        esm.startSubRecord(scriptHeaderSpelling);
        esm.writeRawData(raw.constData(), raw.size());
        esm.endSubRecord();
    }
    if (!wroteText && (hasScriptText || !scriptText.isEmpty())) writeText();
    while (nextRef < refObjects.size()) esm.writeSubData<quint32>('SCRO', refObjects[nextRef++]);
    replay.writeLeftover(esm);
}
void ScriptRecord::blank() {
    editorId = ""; formId = 0; flags = 0; scriptText = ""; compiledData.clear();
    scriptType = 0; refObjects.clear(); rawSubRecords.clear();
    scriptHeaderRaw.clear(); scriptHeaderSpelling = NAME('SCHD'); hasScriptHeader = false;
    scriptTextRaw.clear(); hasScriptText = false; loadOrder.clear(); components.clear();
}
