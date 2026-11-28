#include "Treerecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier1_components.hpp"

#include <cstring>

void TreeRecord::initComponents()
{
    components.clear();
    components.add<tescomponents::TESModel_Component>();
    components.add<tescomponents::TESTexture_Component>();
}

void TreeRecord::load(ESMReader& esm, bool)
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
            if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        }
        if (handled) continue;
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); break;
            case 'FNAM': case 'FLAG':
                flags = esm.readSubU32(&flagsWidth);
                hasFlags = true;
                flagsSpelling = sub;
                break;
            case 'DATA':
            {
                hasData = true;
                QByteArray data;
                esm.readRawSubData(data);
                if (data.size() >= 4) std::memcpy(&leafCurvature, data.constData(), 4);
                if (data.size() >= 8) std::memcpy(&leafAmplitude, data.constData() + 4, 4);
                break;
            }
            case 'PFIG': lodFlags = esm.readType<quint32>(); break;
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
    auto* tex = static_cast<tescomponents::TESTexture_Component*>(components.findByName(QStringLiteral("TESTexture")));
    if (tex) iconPath = tex->iconPath;
    auto* model = static_cast<tescomponents::TESModel_Component*>(components.findByName(QStringLiteral("TESModel")));
    if (model) { modelPath = model->modelPath; lodModelPath = model->lodModelPath; }
}

void TreeRecord::save(ESMWriter& esm) const
{
    auto* tex = static_cast<tescomponents::TESTexture_Component*>(const_cast<TreeRecord*>(this)->components.findByName(QStringLiteral("TESTexture")));
    if (tex) tex->iconPath = iconPath;
    auto* model = static_cast<tescomponents::TESModel_Component*>(const_cast<TreeRecord*>(this)->components.findByName(QStringLiteral("TESModel")));
    if (model) { model->modelPath = modelPath; model->lodModelPath = lodModelPath; }

    SubrecordReplay replay;
    replay.init(rawSubRecords);

    const auto writeFlags = [&]()
    {
        esm.startSubRecord(flagsSpelling);
        const quint8 w = flagsWidth == 0 ? 1 : flagsWidth;
        for (quint8 i = 0; i < w; ++i)
            esm.writeType<quint8>(static_cast<quint8>((flags >> (8 * i)) & 0xFF));
        esm.endSubRecord();
    };

    bool wroteEdid = false, wroteFlags = false, wroteData = false, wrotePfig = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'FNAM': case 'FLAG':
                if (!wroteFlags && (hasFlags || flags != 0)) { writeFlags(); wroteFlags = true; }
                break;
            case 'DATA':
                if (!wroteData && hasData)
                {
                    esm.startSubRecord('DATA');
                    esm.writeType<float>(leafCurvature);
                    esm.writeType<float>(leafAmplitude);
                    esm.endSubRecord();
                    wroteData = true;
                }
                break;
            case 'PFIG':
                if (!wrotePfig && lodFlags != 0) { esm.writeSubData<quint32>('PFIG', lodFlags); wrotePfig = true; }
                break;
            default:
                if (!components.writeSubrecord(sub, esm))
                    replay.write(sub, esm);
                break;
        }
    }

    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    if (!wroteFlags && (hasFlags || flags != 0))
        writeFlags();
    if (!wroteData && hasData)
    {
        esm.startSubRecord('DATA');
        esm.writeType<float>(leafCurvature);
        esm.writeType<float>(leafAmplitude);
        esm.endSubRecord();
    }
    if (!wrotePfig && lodFlags != 0)
        esm.writeSubData<quint32>('PFIG', lodFlags);

    replay.writeLeftover(esm);
}

void TreeRecord::blank()
{
    editorId.clear();
    formId = 0;
    flags = 0;
    iconPath.clear();
    modelPath.clear();
    leafCurvature = 0.0f;
    leafAmplitude = 0.0f;
    lodModelPath.clear();
    lodFlags = 0;
    rawSubRecords.clear();
    loadOrder.clear();
    hasFlags = false;
    flagsSpelling = NAME('FNAM');
    flagsWidth = 4;
    hasData = false;
    initComponents();
}
