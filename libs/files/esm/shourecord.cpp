#include "shourecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "subrecordreplay.hpp"
#include "../../components/tier1_components.hpp"

void ShouRecord::initComponents()
{
    components.clear();
}

void ShouRecord::load(ESMReader& esm, bool)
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
            case 'FULL':
            {
                hasFull = true;
                esm.readRawSubData(fullRaw);
                int len = fullRaw.indexOf('\0');
                if (len < 0) len = fullRaw.size();
                bool printable = true;
                for (int i = 0; i < len; ++i)
                    if (static_cast<quint8>(fullRaw.at(i)) < 0x20)
                        printable = false;
                if (printable)
                    fullName = QString::fromLatin1(fullRaw.constData(), len);
                break;
            }
            case 'SNAM':
            {
                const quint32 n = static_cast<quint32>(esm.subLeft()) / 12;
                for (quint32 i = 0; i < n; ++i)
                {
                    ShoutWord w;
                    w.wordFormId = esm.readType<quint32>();
                    w.spellFormId = esm.readType<quint32>();
                    w.recoveryTime = esm.readType<float>();
                    words.push_back(w);
                }
                break;
            }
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

void ShouRecord::save(ESMWriter& esm) const
{
    SubrecordReplay replay;
    replay.init(rawSubRecords);

    bool wroteEdid = false, wroteFull = false;
    int nextWord = 0;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
            case 'EDID':
                if (!wroteEdid) { esm.writeSubZString('EDID', editorId); wroteEdid = true; }
                break;
            case 'FULL':
                if (!wroteFull)
                {
                    if (hasFull)
                    {
                        esm.startSubRecord('FULL');
                        esm.writeRawData(fullRaw.constData(), fullRaw.size());
                        esm.endSubRecord();
                    }
                    else if (!fullName.isEmpty())
                    {
                        esm.writeSubZString('FULL', fullName);
                    }
                    wroteFull = true;
                }
                break;
            case 'SNAM':
                if (nextWord < words.size())
                {
                    const ShoutWord& w = words.at(nextWord++);
                    esm.startSubRecord('SNAM');
                    esm.writeType<quint32>(w.wordFormId);
                    esm.writeType<quint32>(w.spellFormId);
                    esm.writeType<float>(w.recoveryTime);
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
    if (!wroteFull)
    {
        if (hasFull)
        {
            esm.startSubRecord('FULL');
            esm.writeRawData(fullRaw.constData(), fullRaw.size());
            esm.endSubRecord();
        }
        else if (!fullName.isEmpty())
        {
            esm.writeSubZString('FULL', fullName);
        }
    }
    while (nextWord < words.size())
    {
        const ShoutWord& w = words.at(nextWord++);
        esm.startSubRecord('SNAM');
        esm.writeType<quint32>(w.wordFormId);
        esm.writeType<quint32>(w.spellFormId);
        esm.writeType<float>(w.recoveryTime);
        esm.endSubRecord();
    }

    replay.writeLeftover(esm);
}

void ShouRecord::blank()
{
    editorId.clear();
    formId = 0;
    fullName.clear();
    fullRaw.clear();
    hasFull = false;
    words.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    initComponents();
}
