#ifndef SmqnRECORD_H
#define SmqnRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/component.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
class ESMReader;
class ESMWriter;

struct SmqnRecord {
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    bool hasEdid = false;
    QVector<RawSubRecord> rawSubRecords;
    openck::FormComponents components;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
};

inline bool operator==(const SmqnRecord& l, const SmqnRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.rawSubRecords == r.rawSubRecords && l.components == r.components;
}
inline bool operator!=(const SmqnRecord& l, const SmqnRecord& r) { return !(l == r); }
#endif
