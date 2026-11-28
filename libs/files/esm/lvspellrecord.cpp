#include "lvspellrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"

#include <cstring>

void LvspRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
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
        case 'LVLD': chanceNone = esm.readType<quint8>(); hasLvld = true; handled = true; break;
        case 'LVLF':
        {
            if (esm.subLeft() >= 4)
            {
                levelFlags = static_cast<quint8>(esm.readType<quint32>());
                levelFlagsSize = 4;
                if (esm.subLeft() > 0)
                    esm.skip(static_cast<int>(esm.subLeft()));
                hasLvlf = true;
                handled = true;
            }
            else if (esm.subLeft() >= 1)
            {
                levelFlags = esm.readType<quint8>();
                levelFlagsSize = 1;
                if (esm.subLeft() > 0)
                    esm.skip(static_cast<int>(esm.subLeft()));
                hasLvlf = true;
                handled = true;
            }
            break;
        }
        case 'LVLO':
        {
            QByteArray data;
            esm.readRawSubData(data);
            LvloEntry entry;
            if (data.size() >= 2) std::memcpy(&entry.level, data.constData(), 2);
            if (data.size() >= 6) std::memcpy(&entry.formId, data.constData() + 2, 4);
            if (data.size() >= 8) std::memcpy(&entry.count, data.constData() + 6, 2);
            entry.extra = data.mid(8);
            entries.append(entry);
            handled = true;
            break;
        }
        default: break;
        }
        if (handled) continue;
        for (auto& c : components.all())
            if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        if (handled) continue;
        RawSubRecord raw; raw.name = sub; esm.readRawSubData(raw.data); rawSubRecords.push_back(raw);
    }
}

void LvspRecord::save(ESMWriter& esm) const
{
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    bool wroteEdid = false, wroteLvld = false, wroteLvlf = false;
    int nextEntry = 0;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'LVLD':
                if (!wroteLvld && hasLvld) { esm.writeSubData<quint8>('LVLD', chanceNone); wroteLvld = true; }
                break;
            case 'LVLF':
                if (!wroteLvlf && hasLvlf)
                {
                    if (levelFlagsSize >= 4)
                        esm.writeSubData<quint32>('LVLF', levelFlags);
                    else
                        esm.writeSubData<quint8>('LVLF', levelFlags);
                    wroteLvlf = true;
                }
                break;
            case 'LVLO':
                if (nextEntry < entries.size())
                {
                    const LvloEntry& entry = entries.at(nextEntry++);
                    esm.startSubRecord('LVLO');
                    esm.writeType<qint16>(entry.level);
                    esm.writeType<quint32>(entry.formId);
                    esm.writeType<qint16>(entry.count);
                    if (!entry.extra.isEmpty())
                        esm.writeRawData(entry.extra.constData(), entry.extra.size());
                    esm.endSubRecord();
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
    if (!wroteLvld && hasLvld)
        esm.writeSubData<quint8>('LVLD', chanceNone);
    if (!wroteLvlf && hasLvlf)
    {
        if (levelFlagsSize >= 4)
            esm.writeSubData<quint32>('LVLF', levelFlags);
        else
            esm.writeSubData<quint8>('LVLF', levelFlags);
    }
    while (nextEntry < entries.size())
    {
        const LvloEntry& entry = entries.at(nextEntry++);
        esm.startSubRecord('LVLO');
        esm.writeType<qint16>(entry.level);
        esm.writeType<quint32>(entry.formId);
        esm.writeType<qint16>(entry.count);
        if (!entry.extra.isEmpty())
            esm.writeRawData(entry.extra.constData(), entry.extra.size());
        esm.endSubRecord();
    }

    replay.writeLeftover(esm);
}

void LvspRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    chanceNone = 0;
    levelFlags = 0;
    levelFlagsSize = 1;
    entries.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    hasLvld = false;
    hasLvlf = false;
    components.clear();
}
