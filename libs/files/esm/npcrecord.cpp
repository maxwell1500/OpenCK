#include "npcrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "../../components/tier1_components.hpp"
#include "../../components/tier3_components.hpp"
#include "../../components/tesfullname.hpp"

void NpcRecord::initComponents()
{
    components.clear();
    components.add<tescomponents::TESFullName_Component>();
    components.add<tescomponents::TESActorBaseData_Component>();
    components.add<tescomponents::TESSpellList_Component>();
    components.add<tescomponents::TESBodyParts_Component>();
    components.add<tescomponents::TESAIForm_Component>();
    components.add<tescomponents::TESSkills_Component>();
    components.add<tescomponents::TESAttributes_Component>();
    components.add<tescomponents::TESNPCFaceGen_Component>();
}

void NpcRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    initComponents();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0)
        {
            // Some compressed NPC records embed non-subrecord binary blobs
            // (NUL names, sometimes with a zero size field). Capture them
            // verbatim - name=0 + declared size round-trips to identical
            // bytes - and keep draining: readNSubHeader always consumes at
            // least its 6-byte header once recLeft >= 6, so this terminates.
            if (esm.recLeft() > 0 || esm.subLeft() > 0)
            {
                RawSubRecord raw;
                raw.name = 0;
                esm.readRawSubData(raw.data);
                rawSubRecords.push_back(raw);
                continue;
            }
            break;
        }
        bool handled = false;
        for (auto& c : components.all())
        {
            if (c->canHandle(sub)) { c->handleSubrecord(sub, esm); handled = true; break; }
        }
        if (handled) continue;
        if (sub == 'FULL')
        {
            auto* fn = static_cast<tescomponents::TESFullName_Component*>(components.findByName(QStringLiteral("TESFullName")));
            if (fn) fn->fullName = esm.readZString();
            continue;
        }
        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); break;
            case 'RNAM': race = esm.readType<quint32>(); break;
            case 'CNAM': class_ = esm.readType<quint32>(); break;
            case 'ANAM':
                faction = esm.readType<quint32>();
                factionIds.append(faction);
                break;
            case 'CNTO':
            {
                // One CNTO subrecord per inventory entry: itemId (u32)
                // followed by count (s32). The struct models item ids
                // only; counts are consumed to stay aligned.
                if (esm.subLeft() >= 8)
                {
                    inventoryItems.append(esm.readType<quint32>());
                    esm.readType<qint32>();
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
    auto* fn = static_cast<tescomponents::TESFullName_Component*>(components.findByName(QStringLiteral("TESFullName")));
    if (fn) fullName = fn->fullName;
    auto* ab = static_cast<tescomponents::TESActorBaseData_Component*>(components.findByName(QStringLiteral("TESActorBaseData")));
    if (ab)
    {
        acbs.flags = ab->flags;
        acbs.baseSpell = ab->baseSpell;
        acbs.fatigue = ab->fatigue;
        acbs.barterGold = ab->barterGold;
        acbs.level = ab->level;
        acbs.calcMin = ab->calcMin;
        acbs.calcMax = ab->calcMax;
        acbs.speedMult = ab->speedMult;
        flags = ab->flags;
        level = static_cast<quint32>(ab->level);
    }
    auto* sl = static_cast<tescomponents::TESSpellList_Component*>(components.findByName(QStringLiteral("TESSpellList")));
    if (sl) spells = sl->spells;
}

void NpcRecord::save(ESMWriter& esm) const
{
    auto* fn = const_cast<NpcRecord*>(this)->components.findByName(QStringLiteral("TESFullName"));
    if (fn) static_cast<tescomponents::TESFullName_Component*>(fn)->fullName = fullName;
    auto* ab = static_cast<tescomponents::TESActorBaseData_Component*>(const_cast<NpcRecord*>(this)->components.findByName(QStringLiteral("TESActorBaseData")));
    if (ab)
    {
        ab->flags = flags;
        ab->baseSpell = acbs.baseSpell;
        ab->fatigue = acbs.fatigue;
        ab->barterGold = acbs.barterGold;
        ab->level = acbs.level;
        ab->calcMin = acbs.calcMin;
        ab->calcMax = acbs.calcMax;
        ab->speedMult = acbs.speedMult;
    }
    auto* sl = static_cast<tescomponents::TESSpellList_Component*>(const_cast<NpcRecord*>(this)->components.findByName(QStringLiteral("TESSpellList")));
    if (sl) sl->spells = spells;

    esm.writeSubZString('EDID', editorId);
    components.saveAll(esm);
    if (race != 0)
        esm.writeSubData<quint32>('RNAM', race);
    if (class_ != 0)
        esm.writeSubData<quint32>('CNAM', class_);
    if (!factionIds.isEmpty())
    {
        for (quint32 f : factionIds)
        {
            if (f != 0)
                esm.writeSubData<quint32>('ANAM', f);
        }
    }
    else if (faction != 0)
    {
        esm.writeSubData<quint32>('ANAM', faction);
    }
    for (auto item : inventoryItems)
    {
        esm.startSubRecord('CNTO');
        esm.writeType<quint32>(item);
        esm.writeType<qint32>(1);
        esm.endSubRecord();
    }

    for (const auto& raw : rawSubRecords)
    {
        esm.writeRawSubRecord(raw);
    }
}

void NpcRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    acbs = {};
    level = 0;
    fullName = "";
    race = 0;
    class_ = 0;
    faction = 0;
    sex = 0;
    health = 0;
    magicka = 0;
    stamina = 0;
    attack = 0;
    defense = 0;
    personality = 0;
    intelligence = 0;
    willpower = 0;
    agility = 0;
    luck = 0;
    disposition = 0;
    reputation = 0;
    spells.clear();
    inventoryItems.clear();
    relationships.clear();
    factionIds.clear();
    rawSubRecords.clear();
    verbatimBody.clear();
    verbatimFlags = 0;
    verbatimSnapshot.reset();
    initComponents();
}
