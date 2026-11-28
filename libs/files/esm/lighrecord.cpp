#include "lighrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"

#include <cstring>

void LighRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();

    if (!components.findByName(QStringLiteral("TESFullName")))
        components.add<tescomponents::TESFullName_Component>();
    if (!components.findByName(QStringLiteral("TESModel")))
        components.add<tescomponents::TESModel_Component>();
    if (!components.findByName(QStringLiteral("TESTexture")))
        components.add<tescomponents::TESTexture_Component>();

    loadOrder.clear();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        loadOrder.append(sub);

        bool handled = false;
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); handled = true; break;
            case 'FNAM': case 'FLAG':
                flags = esm.readSubU32(&flagsWidth);
                hasFlags = true;
                flagsSpelling = sub;
                handled = true;
                break;
            case 'FNDS':
                if (esm.subLeft() >= 4) fade = esm.readType<float>();
                if (esm.subLeft() > 0) esm.skip(static_cast<int>(esm.subLeft()));
                hasFnds = true;
                handled = true;
                break;
            case 'DATA':
            {
                hasData = true;
                QByteArray data;
                esm.readRawSubData(data);
                dataWidth = static_cast<quint8>(qMin<qsizetype>(32, data.size()));
                if (data.size() >= 4) std::memcpy(&time, data.constData() + 0, 4);
                if (data.size() >= 8) std::memcpy(&radius, data.constData() + 4, 4);
                if (data.size() >= 12) std::memcpy(&color, data.constData() + 8, 4);
                if (data.size() >= 16) std::memcpy(&lightFlags, data.constData() + 12, 4);
                if (data.size() >= 20) std::memcpy(&falloff, data.constData() + 16, 4);
                if (data.size() >= 24) std::memcpy(&fov, data.constData() + 20, 4);
                if (data.size() >= 28) std::memcpy(&value, data.constData() + 24, 4);
                if (data.size() >= 32) std::memcpy(&weight, data.constData() + 28, 4);
                dataExtra = data.mid(32);
                handled = true;
                break;
            }
            default: break;
        }
        if (handled) continue;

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

    if (auto* n = static_cast<tescomponents::TESFullName_Component*>(
            components.findByName(QStringLiteral("TESFullName"))))
    {
        fullName = n->fullName;
    }
    if (auto* m = static_cast<tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel"))))
    {
        modelPath = m->modelPath;
    }
    if (auto* t = static_cast<tescomponents::TESTexture_Component*>(
            components.findByName(QStringLiteral("TESTexture"))))
    {
        iconPath = t->iconPath;
    }
}

void LighRecord::save(ESMWriter& esm) const
{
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
    const auto writeData = [&]()
    {
        const quint8 w = dataWidth == 0 ? 32 : dataWidth;
        esm.startSubRecord('DATA');
        esm.writeType<qint32>(time);
        if (w >= 8) esm.writeType<quint32>(radius);
        if (w >= 12) esm.writeType<quint32>(color);
        if (w >= 16) esm.writeType<quint32>(lightFlags);
        if (w >= 20) esm.writeType<float>(falloff);
        if (w >= 24) esm.writeType<float>(fov);
        if (w >= 28) esm.writeType<quint32>(value);
        if (w >= 32) esm.writeType<float>(weight);
        if (!dataExtra.isEmpty())
            esm.writeRawData(dataExtra.constData(), dataExtra.size());
        esm.endSubRecord();
    };

    bool wroteEdid = false, wroteFlags = false, wroteData = false, wroteFnds = false;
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
            case 'FNDS':
                if (!wroteFnds && (hasFnds || fade != 0.0f)) { esm.writeSubData<float>('FNDS', fade); wroteFnds = true; }
                break;
            case 'DATA':
                if (!wroteData && (hasData || time != 0 || radius != 0 || color != 0
                        || lightFlags != 0 || falloff != 0.0f || fov != 0.0f
                        || value != 0 || weight != 0.0f))
                {
                    writeData();
                    wroteData = true;
                }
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
    if (!wroteFnds && (hasFnds || fade != 0.0f))
        esm.writeSubData<float>('FNDS', fade);
    if (!wroteData && (hasData || time != 0 || radius != 0 || color != 0
            || lightFlags != 0 || falloff != 0.0f || fov != 0.0f
            || value != 0 || weight != 0.0f))
        writeData();

    replay.writeLeftover(esm);
}

void LighRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    fullName = "";
    iconPath = "";
    modelPath = "";
    time = 0;
    radius = 0;
    color = 0;
    lightFlags = 0;
    falloff = 0.0f;
    fov = 0.0f;
    fade = 0.0f;
    value = 0;
    weight = 0.0f;
    dataExtra.clear();
    dataWidth = 32;
    rawSubRecords.clear();
    loadOrder.clear();
    hasFlags = false;
    flagsSpelling = NAME('FNAM');
    flagsWidth = 4;
    hasData = false;
    hasFnds = false;
    components.clear();
}
