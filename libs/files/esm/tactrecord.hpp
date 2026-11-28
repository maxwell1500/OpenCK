#ifndef TactRECORD_H
#define TactRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/formcomponents.hpp"
#include "../../components/tier1_components.hpp"
#include <QString>
#include <QVector>

class ESMReader;
class ESMWriter;

struct TactRecord {
    openck::FormComponents components;
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QString modelPath;
    QVector<RawSubRecord> rawSubRecords;
    QVector<NAME> loadOrder;
    bool hasEdid = false;

    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
};

inline bool operator==(const TactRecord& l, const TactRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.modelPath == r.modelPath && l.rawSubRecords == r.rawSubRecords
        && l.components == r.components;
}

inline bool operator!=(const TactRecord& l, const TactRecord& r)
{
    return !(l == r);
}

#endif // TactRECORD_H
