#ifndef LvspRECORD_H
#define LvspRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/component.hpp"
#include "../../components/formcomponents.hpp"
#include "lvlistrecord.hpp"
#include <QString>
class ESMReader;
class ESMWriter;

struct LvspRecord {
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    quint8 chanceNone = 0;
    quint8 levelFlags = 0;
    quint32 levelFlagsSize = 1;
    QVector<LvloEntry> entries;
    QVector<RawSubRecord> rawSubRecords;
    QVector<NAME> loadOrder;
    bool hasLvld = false;
    bool hasLvlf = false;

    openck::FormComponents components;

    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
};

inline bool operator==(const LvspRecord& l, const LvspRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.chanceNone == r.chanceNone && l.levelFlags == r.levelFlags
        && l.levelFlagsSize == r.levelFlagsSize
        && l.entries == r.entries
        && l.rawSubRecords == r.rawSubRecords && l.components == r.components;
}
inline bool operator!=(const LvspRecord& l, const LvspRecord& r) { return !(l == r); }
#endif
