#ifndef ScolRECORD_H
#define ScolRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/component.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
#include <QVector>
class ESMReader;
class ESMWriter;

struct StaticCollectionRecord {
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QString modelPath;
    QVector<RawSubRecord> rawSubRecords;
    QVector<NAME> loadOrder;
    openck::FormComponents components;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
};

inline bool operator==(const StaticCollectionRecord& l, const StaticCollectionRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.modelPath == r.modelPath
        && l.rawSubRecords == r.rawSubRecords && l.components == r.components;
}
inline bool operator!=(const StaticCollectionRecord& l, const StaticCollectionRecord& r) { return !(l == r); }
#endif
