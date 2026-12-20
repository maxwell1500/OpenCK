#ifndef InfoRECORD_H
#define InfoRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "conditionrecord.hpp"
#include "vmad.hpp"
#include "../../components/formcomponents.hpp"
#include <QByteArray>
#include <QString>
#include <QVariant>
#include <QVector>

#include <memory>
class ESMReader;
class ESMWriter;

struct DialogueCondition {
    QString function;
    QString comparison;
    QVariant value;
    bool useAND = true;

    bool operator==(const DialogueCondition& other) const
    {
        return function == other.function && comparison == other.comparison
            && value == other.value && useAND == other.useAND;
    }
};

struct InfoRecord {
    openck::FormComponents components;
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QString responseText;
    QString voiceFile;
    QVector<quint32> conditionIds;
    QVector<CtdaCondition> conditions;
    QString scriptFragment;
    quint32 targetId = 0;
    QVector<quint32> scriptIds;
    QVector<RawSubRecord> rawSubRecords;
    // Subrecord names in on-disk order so save can re-emit them positionally
    // (notably CTDA, which is parsed out of rawSubRecords).
    QVector<NAME> loadOrder;
    // Per CTDA occurrence: index into rawSubRecords for an unparsed condition
    // or -1 when it lives in `conditions` (consumed in order).
    QVector<int> conditionOrder;
    bool hasCnam = false;
    bool hasTloi = false;
    bool hasVmap = false;
    bool hasSctx = false;
    QByteArray sctxRaw;
    // Verbatim round-trip (see src/model/world/verbatimrecord.hpp).
    QByteArray verbatimBody;
    quint32 verbatimFlags = 0;
    std::shared_ptr<InfoRecord> verbatimSnapshot;
    VmadData vmad;
    bool hasVmad = false;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
};

inline bool operator==(const InfoRecord& l, const InfoRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.responseText == r.responseText && l.voiceFile == r.voiceFile
        && l.conditionIds == r.conditionIds && l.conditions == r.conditions
        && l.scriptFragment == r.scriptFragment && l.targetId == r.targetId
        && l.scriptIds == r.scriptIds && l.rawSubRecords == r.rawSubRecords
        && l.components == r.components
        && l.hasVmad == r.hasVmad && (!l.hasVmad || l.vmad == r.vmad);
}

inline bool operator!=(const InfoRecord& l, const InfoRecord& r)
{
    return !(l == r);
}
#endif
