#ifndef HdptRECORD_H
#define HdptRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
#include <QVector>
class ESMReader;
class ESMWriter;
struct HdptRecord {
    openck::FormComponents components;
    QString editorId;
    quint32 formId = 0;
    QString modelPath;
    QVector<RawSubRecord> rawSubRecords;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
    void setModelPath(const QString& path);
};

inline bool operator==(const HdptRecord& l, const HdptRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId
        && l.modelPath == r.modelPath && l.rawSubRecords == r.rawSubRecords;
}

inline bool operator!=(const HdptRecord& l, const HdptRecord& r)
{
    return !(l == r);
}
#endif
