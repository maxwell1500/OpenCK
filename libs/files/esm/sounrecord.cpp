#include "sounrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "../../components/tier3_components.hpp"

#include <QHash>
#include <cstring>

void SounRecord::initComponents()
{
    components.clear();
    components.add<tescomponents::BGSSoundDescriptor_Component>();
}

void SounRecord::load(ESMReader& esm, bool)
{
    esm.readHeader();
    formId = esm.currentFormId();
    initComponents();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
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
    auto* comp = static_cast<tescomponents::BGSSoundDescriptor_Component*>(
        components.findByName(QStringLiteral("BGSSoundDescriptor")));
    if (comp)
    {
        soundFile = comp->soundFile;
        flags = comp->soundFlags;
    }
}

void SounRecord::save(ESMWriter& esm) const
{
    auto* comp = static_cast<tescomponents::BGSSoundDescriptor_Component*>(
        const_cast<SounRecord*>(this)->components.findByName(QStringLiteral("BGSSoundDescriptor")));
    if (comp)
    {
        comp->soundFile = soundFile;
        comp->soundFlags = flags;
    }

    QHash<NAME, QVector<int>> rawByName;
    for (int i = 0; i < rawSubRecords.size(); ++i)
        rawByName[rawSubRecords[i].name].append(i);
    QHash<NAME, int> rawCursor;

    const auto writeFlags = [&]() {
        if (!comp)
            return;
        if (!comp->flagsData.isEmpty())
        {
            QByteArray data = comp->flagsData;
            if (data.size() >= 4)
                std::memcpy(data.data(), &flags, 4);
            esm.startSubRecord(comp->flagsSpelling);
            esm.writeRawData(data.constData(), data.size());
            esm.endSubRecord();
        }
        else if (comp->hasFlags || flags != 0)
        {
            esm.writeSubData<quint32>(comp->flagsSpelling, flags);
        }
    };

    bool wroteEdid = false, wroteFnam = false, wroteFlags = false;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid)
                {
                    if (!editorId.isEmpty())
                        esm.writeSubZString('EDID', editorId);
                    wroteEdid = true;
                }
                break;
            case 'FNAM':
                if (!wroteFnam)
                {
                    if ((comp && comp->hasFnam) || !soundFile.isEmpty())
                        esm.writeSubZString('FNAM', soundFile);
                    wroteFnam = true;
                }
                break;
            case 'SNDD': case 'SNDX':
                if (!wroteFlags)
                {
                    writeFlags();
                    wroteFlags = true;
                }
                break;
            default:
            {
                const QVector<int>& idx = rawByName[sub];
                int& cur = rawCursor[sub];
                if (cur < idx.size())
                    esm.writeRawSubRecord(rawSubRecords[idx[cur++]]);
                break;
            }
        }
    }

    if (!wroteEdid && !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);
    if (!wroteFnam && ((comp && comp->hasFnam) || !soundFile.isEmpty()))
        esm.writeSubZString('FNAM', soundFile);
    if (!wroteFlags)
        writeFlags();

    for (auto it = rawByName.constBegin(); it != rawByName.constEnd(); ++it)
    {
        const QVector<int>& idx = it.value();
        int& cur = rawCursor[it.key()];
        while (cur < idx.size())
            esm.writeRawSubRecord(rawSubRecords[idx[cur++]]);
    }
}

void SounRecord::blank()
{
    editorId.clear();
    formId = 0;
    flags = 0;
    soundFile.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    initComponents();
}
