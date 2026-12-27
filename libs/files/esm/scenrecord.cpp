#include "scenrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "conditionrecord.hpp"

#include <QHash>
#include <cstring>

namespace {

quint16 readU16LE(const QByteArray& bytes)
{
    if (bytes.size() < 2) return 0;
    quint16 v = 0;
    std::memcpy(&v, bytes.constData(), sizeof(v));
    return v;
}

quint32 readU32LE(const QByteArray& bytes)
{
    if (bytes.size() < 4) return 0;
    quint32 v = 0;
    std::memcpy(&v, bytes.constData(), sizeof(v));
    return v;
}

float readF32LE(const QByteArray& bytes)
{
    if (bytes.size() < 4) return 0.0f;
    float v = 0.0f;
    std::memcpy(&v, bytes.constData(), sizeof(v));
    return v;
}

QByteArray u16LE(quint16 v)
{
    return QByteArray(reinterpret_cast<const char*>(&v), sizeof(v));
}

QByteArray u32LE(quint32 v)
{
    return QByteArray(reinterpret_cast<const char*>(&v), sizeof(v));
}

QByteArray f32LE(float v)
{
    return QByteArray(reinterpret_cast<const char*>(&v), sizeof(v));
}

QString readZStr(const QByteArray& bytes)
{
    int nul = bytes.indexOf('\0');
    return QString::fromUtf8(nul >= 0 ? bytes.left(nul) : bytes);
}

QByteArray zStr(const QString& s)
{
    QByteArray out = s.toUtf8();
    out.append('\0');
    return out;
}

RawSubRecord makeRaw(NAME name, const QByteArray& data)
{
    RawSubRecord r;
    r.name = name;
    r.data = data;
    return r;
}

} // namespace

bool ScenRecord::parseData(ScenData& out) const
{
    out = ScenData{};

    // Reconstruct the exact ordered stream of subrecords (including parsed CTDA).
    QVector<RawSubRecord> ordered;
    if (loadOrder.isEmpty())
    {
        ordered = rawSubRecords;
    }
    else
    {
        QHash<NAME, QVector<int>> rawByName;
        for (int i = 0; i < rawSubRecords.size(); ++i)
            rawByName[rawSubRecords[i].name].append(i);
        QHash<NAME, int> rawCursor;
        int parsedIdx = 0;
        int ctdaSeen = 0;
        for (NAME sub : loadOrder)
        {
            if (sub == 'EDID')
                continue;
            if (sub == 'CTDA')
            {
                const int rawIdx = (ctdaSeen < conditionOrder.size()) ? conditionOrder[ctdaSeen] : -1;
                if (rawIdx >= 0 && rawIdx < rawSubRecords.size())
                    ordered.append(rawSubRecords[rawIdx]);
                else if (parsedIdx < conditions.size())
                    ordered.append(makeRaw('CTDA', conditions[parsedIdx].pack()));
                ++parsedIdx;
                ++ctdaSeen;
                continue;
            }
            const QVector<int>& idx = rawByName[sub];
            int& cur = rawCursor[sub];
            if (cur < idx.size())
                ordered.append(rawSubRecords[idx[cur++]]);
        }
    }

    int i = 0;
    const int n = ordered.size();
    bool sawFnam = false;
    while (i < n && ordered[i].name != 'HNAM' && ordered[i].name != 'ALID' && ordered[i].name != 'ANAM')
    {
        if (ordered[i].name == 'FNAM' && ordered[i].data.size() == 4)
        {
            out.sceneFlags = readU32LE(ordered[i].data);
            sawFnam = true;
        }
        else if (ordered[i].name == 'PNAM' && ordered[i].data.size() == 4 && sawFnam)
        {
            out.questFormId = readU32LE(ordered[i].data);
        }
        else if (ordered[i].name == 'INAM' && ordered[i].data.size() == 4 && sawFnam)
        {
            out.lastActionIndex = readU32LE(ordered[i].data);
        }
        else if (ordered[i].name == 'VNAM' && sawFnam)
        {
            out.vnam = ordered[i].data;
        }
        else
        {
            out.headerExtra.append(ordered[i]);
        }
        ++i;
    }

    // Phases: HNAM(0) ... HNAM(0)
    while (i < n && ordered[i].name == 'HNAM' && ordered[i].data.isEmpty())
    {
        ++i; // opening HNAM
        ScenPhaseData phase;
        int nextCount = 0;
        while (i < n && !(ordered[i].name == 'HNAM' && ordered[i].data.isEmpty()))
        {
            const RawSubRecord& sr = ordered[i++];
            if (sr.name == 'NAM0')
                phase.name = readZStr(sr.data);
            else if (sr.name == 'NEXT')
                ++nextCount;
            else if (sr.name == 'WNAM' && sr.data.size() == 4)
                phase.width = readU32LE(sr.data);
            else if (nextCount == 0 && (sr.name == 'SCHR' || sr.name == 'CTDA' || sr.name == 'CIS2'))
                phase.startConditionRaw.append(sr);
            else if (nextCount == 1 && (sr.name == 'SCHR' || sr.name == 'CTDA' || sr.name == 'CIS2'))
                phase.endConditionRaw.append(sr);
            else
                phase.extraRaw.append(sr);
        }
        if (i < n && ordered[i].name == 'HNAM')
            ++i; // closing HNAM
        out.phases.append(phase);
    }

    // Actors: ALID / LNAM / DNAM
    while (i < n && ordered[i].name == 'ALID' && ordered[i].data.size() == 4)
    {
        ScenActorData actor;
        actor.aliasId = readU32LE(ordered[i++].data);
        if (i < n && ordered[i].name == 'LNAM' && ordered[i].data.size() == 4)
            actor.flags = readU32LE(ordered[i++].data);
        if (i < n && ordered[i].name == 'DNAM' && ordered[i].data.size() == 4)
            actor.behaviorFlags = readU32LE(ordered[i++].data);
        out.actors.append(actor);
    }

    // Actions: ANAM(u16 type) ... ANAM(0)
    while (i < n && ordered[i].name == 'ANAM' && ordered[i].data.size() >= 2)
    {
        ScenActionData action;
        action.type = readU16LE(ordered[i++].data);
        bool sawEndPhase = false;
        while (i < n && !(ordered[i].name == 'ANAM' && ordered[i].data.isEmpty()))
        {
            const RawSubRecord& sr = ordered[i++];
            if (sr.name == 'NAM0')
                action.name = readZStr(sr.data);
            else if (sr.name == 'ALID' && sr.data.size() == 4)
                action.actorAliasId = readU32LE(sr.data);
            else if (sr.name == 'INAM' && sr.data.size() == 4)
                action.index = readU32LE(sr.data);
            else if (sr.name == 'SNAM' && sr.data.size() == 4)
            {
                if (!sawEndPhase)
                    action.startPhase = readU32LE(sr.data);
                else if (action.type == ScenActionData::Timer)
                    action.timerSeconds = readF32LE(sr.data);
                else
                    action.extraRaw.append(sr);
            }
            else if (sr.name == 'ENAM' && sr.data.size() == 4)
            {
                action.endPhase = readU32LE(sr.data);
                sawEndPhase = true;
            }
            else if (sr.name == 'DATA' && sr.data.size() == 4 && action.type == ScenActionData::Dialogue)
                action.topicFormId = readU32LE(sr.data);
            else if (sr.name == 'PNAM' && sr.data.size() == 4 && action.type == ScenActionData::Package)
                action.packageFormId = readU32LE(sr.data);
            else if (sr.name == 'HTID' && sr.data.size() == 4)
                action.headtrackAliasId = readU32LE(sr.data);
            else if (sr.name == 'DMAX' && sr.data.size() == 4)
                action.dmax = readF32LE(sr.data);
            else if (sr.name == 'DMIN' && sr.data.size() == 4)
                action.dmin = readF32LE(sr.data);
            else if (sr.name == 'DEMO' && sr.data.size() == 4)
                action.emotion = readU32LE(sr.data);
            else if (sr.name == 'DEVA' && sr.data.size() == 4)
                action.emotionValue = readU32LE(sr.data);
            else
                action.extraRaw.append(sr);
        }
        if (i < n && ordered[i].name == 'ANAM')
            ++i; // closing ANAM(0)
        out.actions.append(action);
    }

    // Footer: PNAM, INAM, VNAM, extras.
    while (i < n)
    {
        const RawSubRecord& sr = ordered[i++];
        if (sr.name == 'PNAM' && sr.data.size() == 4)
            out.questFormId = readU32LE(sr.data);
        else if (sr.name == 'INAM' && sr.data.size() == 4)
            out.lastActionIndex = readU32LE(sr.data);
        else if (sr.name == 'VNAM')
            out.vnam = sr.data;
        else
            out.footerExtra.append(sr);
    }

    return true;
}

void ScenRecord::applyData(const ScenData& data)
{
    conditions.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    conditionOrder.clear();

    auto emitSub = [&](const RawSubRecord& sr) {
        loadOrder.append(sr.name);
        if (sr.name == 'CTDA')
        {
            CtdaCondition c;
            if (CtdaCondition::unpack(sr.data, c))
            {
                conditions.append(c);
                conditionOrder.append(-1);
                return;
            }
            rawSubRecords.append(sr);
            conditionOrder.append(rawSubRecords.size() - 1);
            return;
        }
        rawSubRecords.append(sr);
    };

    loadOrder.append('EDID');
    for (const RawSubRecord& sr : data.headerExtra)
        emitSub(sr);
    emitSub(makeRaw('FNAM', u32LE(data.sceneFlags)));

    for (const ScenPhaseData& phase : data.phases)
    {
        emitSub(makeRaw('HNAM', QByteArray()));
        emitSub(makeRaw('NAM0', zStr(phase.name)));
        for (const RawSubRecord& sr : phase.startConditionRaw)
            emitSub(sr);
        emitSub(makeRaw('NEXT', QByteArray()));
        for (const RawSubRecord& sr : phase.endConditionRaw)
            emitSub(sr);
        emitSub(makeRaw('NEXT', QByteArray()));
        emitSub(makeRaw('WNAM', u32LE(phase.width)));
        for (const RawSubRecord& sr : phase.extraRaw)
            emitSub(sr);
        emitSub(makeRaw('HNAM', QByteArray()));
    }

    for (const ScenActorData& actor : data.actors)
    {
        emitSub(makeRaw('ALID', u32LE(actor.aliasId)));
        emitSub(makeRaw('LNAM', u32LE(actor.flags)));
        emitSub(makeRaw('DNAM', u32LE(actor.behaviorFlags)));
    }

    for (const ScenActionData& action : data.actions)
    {
        emitSub(makeRaw('ANAM', u16LE(action.type)));
        emitSub(makeRaw('NAM0', zStr(action.name)));
        emitSub(makeRaw('ALID', u32LE(action.actorAliasId)));
        emitSub(makeRaw('INAM', u32LE(action.index)));
        emitSub(makeRaw('SNAM', u32LE(action.startPhase)));
        emitSub(makeRaw('ENAM', u32LE(action.endPhase)));
        if (action.type == ScenActionData::Dialogue)
        {
            emitSub(makeRaw('DATA', u32LE(action.topicFormId)));
            emitSub(makeRaw('HTID', u32LE(action.headtrackAliasId)));
            emitSub(makeRaw('DMAX', f32LE(action.dmax)));
            emitSub(makeRaw('DMIN', f32LE(action.dmin)));
            emitSub(makeRaw('DEMO', u32LE(action.emotion)));
            emitSub(makeRaw('DEVA', u32LE(action.emotionValue)));
        }
        else if (action.type == ScenActionData::Package)
        {
            emitSub(makeRaw('PNAM', u32LE(action.packageFormId)));
        }
        else if (action.type == ScenActionData::Timer)
        {
            emitSub(makeRaw('SNAM', f32LE(action.timerSeconds)));
        }
        for (const RawSubRecord& sr : action.extraRaw)
            emitSub(sr);
        emitSub(makeRaw('ANAM', QByteArray()));
    }

    if (data.questFormId != 0 || data.lastActionIndex != 0 || !data.vnam.isEmpty())
    {
        if (data.questFormId != 0)
            emitSub(makeRaw('PNAM', u32LE(data.questFormId)));
        if (data.lastActionIndex != 0)
            emitSub(makeRaw('INAM', u32LE(data.lastActionIndex)));
        if (!data.vnam.isEmpty())
            emitSub(makeRaw('VNAM', data.vnam));
    }
    for (const RawSubRecord& sr : data.footerExtra)
        emitSub(sr);
}

void ScenRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    loadOrder.clear();
    conditionOrder.clear();

    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        if (sub == 0) break;
        loadOrder.append(sub);

        bool handled = false;
        switch (sub)
        {
        case 'EDID': editorId = esm.readZString(); handled = true; break;
        case 'CTDA':
        {
            QByteArray bytes;
            esm.readRawSubData(bytes);
            CtdaCondition condition;
            if (CtdaCondition::unpack(bytes, condition))
            {
                conditions.append(condition);
                conditionOrder.append(-1);
            }
            else
            {
                const QVector<CtdaCondition> parsed = CtdaCondition::unpackList(bytes);
                if (!parsed.isEmpty())
                {
                    for (const CtdaCondition& c : parsed)
                    {
                        conditions.append(c);
                        conditionOrder.append(-1);
                    }
                }
                else
                {
                    RawSubRecord raw;
                    raw.name = sub;
                    raw.data = bytes;
                    rawSubRecords.push_back(raw);
                    conditionOrder.append(rawSubRecords.size() - 1);
                }
            }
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
}

void ScenRecord::save(ESMWriter& esm) const
{
    const auto writeCondition = [&](int conditionRawIndex, int parsedIndex) -> bool
    {
        if (conditionRawIndex >= 0)
        {
            if (conditionRawIndex >= rawSubRecords.size())
                return false;
            esm.writeRawSubRecord(rawSubRecords[conditionRawIndex]);
            return true;
        }
        if (parsedIndex >= conditions.size())
            return false;
        const QByteArray bytes = conditions[parsedIndex].pack();
        esm.startSubRecord('CTDA');
        esm.writeRawData(bytes.constData(), bytes.size());
        esm.endSubRecord();
        return true;
    };

    if (loadOrder.isEmpty())
    {
        esm.writeSubZString('EDID', editorId);
        components.saveAll(esm);
        for (const CtdaCondition& condition : conditions)
        {
            const QByteArray bytes = condition.pack();
            esm.startSubRecord('CTDA');
            esm.writeRawData(bytes.constData(), bytes.size());
            esm.endSubRecord();
        }
        for (const auto& raw : rawSubRecords)
            esm.writeRawSubRecord(raw);
        return;
    }

    QHash<NAME, QVector<int>> rawByName;
    for (int i = 0; i < rawSubRecords.size(); ++i)
        rawByName[rawSubRecords[i].name].append(i);
    QHash<NAME, int> rawCursor;

    int parsedIdx = 0;
    int ctdaSeen = 0;
    for (NAME sub : loadOrder)
    {
        switch (sub)
        {
        case 'EDID':
            esm.writeSubZString('EDID', editorId);
            break;
        case 'CTDA':
            if (ctdaSeen < conditionOrder.size())
                writeCondition(conditionOrder[ctdaSeen], parsedIdx++);
            else
                writeCondition(-1, parsedIdx++);
            ++ctdaSeen;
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
}

void ScenRecord::blank()
{
    editorId = "";
    formId = 0;
    flags = 0;
    conditions.clear();
    rawSubRecords.clear();
    loadOrder.clear();
    conditionOrder.clear();
    components.clear();
}
