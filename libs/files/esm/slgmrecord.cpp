#include "slgmrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier2_components.hpp"

#include <cstring>

void SlgmRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();

    if (!components.findByName(QStringLiteral("TESFullName")))
        components.add<tescomponents::TESFullName_Component>();
    if (!components.findByName(QStringLiteral("TESModel")))
        components.add<tescomponents::TESModel_Component>();
    if (!components.findByName(QStringLiteral("TESTexture")))
        components.add<tescomponents::TESTexture_Component>();
    if (!components.findByName(QStringLiteral("BGSPickupPutdownSounds")))
        components.add<tescomponents::BGSPickupPutdownSounds_Component>();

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
            case 'DATA':
            {
                hasData = true;
                QByteArray data;
                esm.readRawSubData(data);
                dataWidth = static_cast<quint8>(qMin<qsizetype>(8, data.size()));
                if (data.size() >= 4) std::memcpy(&weight, data.constData(), 4);
                if (data.size() >= 8) std::memcpy(&value, data.constData() + 4, 4);
                dataExtra = data.mid(8);
                handled = true;
                break;
            }
            case 'SOUL':
            {
                hasSoul = true;
                QByteArray data;
                esm.readRawSubData(data);
                soulWidth = static_cast<quint8>(qMin<qsizetype>(4, data.size()));
                soul = 0;
                for (int i = 0; i < data.size() && i < 4; ++i)
                    soul |= static_cast<quint32>(static_cast<quint8>(data.at(i))) << (8 * i);
                handled = true;
                break;
            }
            case 'SLCP':
            {
                hasCapacity = true;
                QByteArray data;
                esm.readRawSubData(data);
                capacityWidth = static_cast<quint8>(qMin<qsizetype>(4, data.size()));
                capacity = 0;
                for (int i = 0; i < data.size() && i < 4; ++i)
                    capacity |= static_cast<quint32>(static_cast<quint8>(data.at(i))) << (8 * i);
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

void SlgmRecord::save(ESMWriter& esm) const
{
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    const auto writeWidth = [&](NAME name, quint32 value, quint8 width)
    {
        const quint8 w = width == 0 ? 1 : width;
        esm.startSubRecord(name);
        for (quint8 i = 0; i < w; ++i)
            esm.writeType<quint8>(static_cast<quint8>((value >> (8 * i)) & 0xFF));
        esm.endSubRecord();
    };
    const auto writeData = [&]()
    {
        esm.startSubRecord('DATA');
        esm.writeType<float>(weight);
        esm.writeType<quint32>(value);
        if (!dataExtra.isEmpty())
            esm.writeRawData(dataExtra.constData(), dataExtra.size());
        esm.endSubRecord();
    };

    bool wroteEdid = false, wroteFlags = false, wroteData = false,
        wroteSoul = false, wroteCapacity = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'FNAM': case 'FLAG':
                if (!wroteFlags && (hasFlags || flags != 0))
                {
                    writeWidth(flagsSpelling, flags, flagsWidth);
                    wroteFlags = true;
                }
                break;
            case 'DATA':
                if (!wroteData && hasData) { writeData(); wroteData = true; }
                break;
            case 'SOUL':
                if (!wroteSoul && hasSoul) { writeWidth('SOUL', soul, soulWidth); wroteSoul = true; }
                break;
            case 'SLCP':
                if (!wroteCapacity && hasCapacity) { writeWidth('SLCP', capacity, capacityWidth); wroteCapacity = true; }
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
        writeWidth(flagsSpelling, flags, flagsWidth);
    if (!wroteData && hasData)
        writeData();
    if (!wroteSoul && hasSoul)
        writeWidth('SOUL', soul, soulWidth);
    if (!wroteCapacity && hasCapacity)
        writeWidth('SLCP', capacity, capacityWidth);

    replay.writeLeftover(esm);
}

void SlgmRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    fullName = "";
    iconPath = "";
    modelPath = "";
    weight = 0.0f;
    value = 0;
    capacity = 0;
    soul = 0;
    rawSubRecords.clear();
    loadOrder.clear();
    hasFlags = false;
    flagsSpelling = NAME('FNAM');
    flagsWidth = 4;
    hasData = false;
    dataWidth = 8;
    dataExtra.clear();
    hasSoul = false;
    hasCapacity = false;
    soulWidth = 4;
    capacityWidth = 4;
    components.clear();
}
