#include "lvlcreaturerecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"

#include <cstring>

void LvlcRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();

    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;

        bool handled = false;
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); handled = true; break;
            case 'LVLD': chanceNone = esm.readType<quint8>(); hasLvld = true; handled = true; break;
            case 'LVLF':
            {
                hasLvlf = true;
                if (esm.subLeft() >= 4)
                {
                    levelFlags = static_cast<quint8>(esm.readType<quint32>());
                    levelFlagsSize = 4;
                    if (esm.subLeft() > 0)
                        esm.skip(static_cast<int>(esm.subLeft()));
                    handled = true;
                }
                else if (esm.subLeft() >= 1)
                {
                    levelFlags = esm.readType<quint8>();
                    levelFlagsSize = 1;
                    if (esm.subLeft() > 0)
                        esm.skip(static_cast<int>(esm.subLeft()));
                    handled = true;
                }
                break;
            }
            case 'LVLO':
            {
                QByteArray data;
                esm.readRawSubData(data);
                if (data.size() >= 8)
                {
                    LvloEntry entry;
                    std::memcpy(&entry.level, data.constData(), 2);
                    std::memcpy(&entry.formId, data.constData() + 2, 4);
                    std::memcpy(&entry.count, data.constData() + 6, 2);
                    entry.extra = data.mid(8);
                    entries.append(entry);
                    handled = true;
                }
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
}

void LvlcRecord::save(ESMWriter& esm) const
{
    esm.writeSubZString('EDID', editorId);
    if (hasLvld || chanceNone != 0)
        esm.writeSubData<quint8>('LVLD', chanceNone);
    if (hasLvlf || levelFlags != 0)
    {
        if (levelFlagsSize >= 4)
            esm.writeSubData<quint32>('LVLF', levelFlags);
        else
            esm.writeSubData<quint8>('LVLF', levelFlags);
    }

    for (const auto& entry : entries)
    {
        esm.startSubRecord('LVLO');
        esm.writeType<qint16>(entry.level);
        esm.writeType<quint32>(entry.formId);
        esm.writeType<qint16>(entry.count);
        if (!entry.extra.isEmpty())
            esm.writeRawData(entry.extra.constData(), entry.extra.size());
        esm.endSubRecord();
    }

    components.saveAll(esm);

    for (const auto& raw : rawSubRecords)
    {
        esm.writeRawSubRecord(raw);
    }
}

void LvlcRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    chanceNone = 0;
    levelFlags = 0;
    levelFlagsSize = 1;
    hasLvld = false;
    hasLvlf = false;
    entries.clear();
    rawSubRecords.clear();
    components.clear();
}
