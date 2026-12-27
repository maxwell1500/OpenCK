#ifndef SCENRECORD_H
#define SCENRECORD_H

#include "records.hpp"
#include "variant.hpp"
#include "../../components/component.hpp"
#include "../../components/formcomponents.hpp"
#include "conditionrecord.hpp"

#include <QString>
#include <QVector>

class ESMReader;
class ESMWriter;

// Verified TES5 SCEN phase (HNAM ... HNAM).
struct ScenPhaseData
{
    QString name;
    quint32 width = 200; // WNAM (default 0xC8 = 200)
    QVector<RawSubRecord> startConditionRaw;
    QVector<RawSubRecord> endConditionRaw;
    QVector<RawSubRecord> extraRaw;
};

// Verified TES5 SCEN actor (ALID / LNAM / DNAM).
struct ScenActorData
{
    quint32 aliasId = 0;
    quint32 flags = 0;         // LNAM
    quint32 behaviorFlags = 0; // DNAM (e.g. 0x1A or 0x02)
};

// Verified TES5 SCEN action (ANAM(u16 type) ... ANAM(0)).
struct ScenActionData
{
    enum Type : quint16 {
        Dialogue = 0,
        Package = 1,
        Timer = 2,
    };

    quint16 type = Dialogue;
    QString name;              // NAM0
    quint32 actorAliasId = 0;  // ALID
    quint32 index = 0;         // INAM
    quint32 startPhase = 0;    // SNAM
    quint32 endPhase = 0;      // ENAM
    quint32 topicFormId = 0;   // DATA (Dialogue)
    quint32 packageFormId = 0; // PNAM (Package)
    float timerSeconds = 1.0f; // SNAM float (Timer)
    quint32 headtrackAliasId = 0xFFFFFFFFu; // HTID (Dialogue)
    float dmax = 10.0f;        // DMAX (Dialogue)
    float dmin = 1.0f;         // DMIN (Dialogue)
    quint32 emotion = 0;       // DEMO (Dialogue)
    quint32 emotionValue = 0;  // DEVA (Dialogue)
    QVector<RawSubRecord> extraRaw;
};

struct ScenData
{
    quint32 sceneFlags = 0;      // FNAM
    quint32 questFormId = 0;     // trailing PNAM
    quint32 lastActionIndex = 0; // trailing INAM
    QByteArray vnam;             // trailing VNAM (16 bytes when present)
    QVector<ScenPhaseData> phases;
    QVector<ScenActorData> actors;
    QVector<ScenActionData> actions;
    QVector<RawSubRecord> headerExtra; // e.g. VMAD
    QVector<RawSubRecord> footerExtra;
};

// Scene (SCEN) record. The Editor ID is a typed field and CTDA conditions
// are parsed/round-tripped as typed conditions; the remaining scene
// definition subrecords (FNAM flags, HNAM phases, ALID actors, ANAM actions,
// PNAM/INAM/VNAM footer) round-trip losslessly through rawSubRecords and can
// be decoded/re-encoded via parseData() / applyData().
struct ScenRecord
{
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QVector<CtdaCondition> conditions;
    QVector<RawSubRecord> rawSubRecords;
    // Subrecord names in on-disk order so save can re-emit them positionally
    // (CTDA is parsed out of rawSubRecords and would otherwise be hoisted).
    QVector<NAME> loadOrder;
    // Per CTDA occurrence: index into rawSubRecords for an unparsed condition
    // or -1 when it lives in `conditions` (consumed in order).
    QVector<int> conditionOrder;

    openck::FormComponents components;

    bool parseData(ScenData& out) const;
    void applyData(const ScenData& data);

    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
};

inline bool operator==(const ScenRecord& l, const ScenRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.conditions == r.conditions
        && l.rawSubRecords == r.rawSubRecords && l.components == r.components;
}
inline bool operator!=(const ScenRecord& l, const ScenRecord& r) { return !(l == r); }

#endif // SCENRECORD_H
