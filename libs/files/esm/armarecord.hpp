#ifndef ArmaRECORD_H
#define ArmaRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
#include <QVector>
class ESMReader;
class ESMWriter;
struct ArmaRecord {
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

inline bool operator==(const ArmaRecord& l, const ArmaRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId
        && l.modelPath == r.modelPath && l.rawSubRecords == r.rawSubRecords;
}

inline bool operator!=(const ArmaRecord& l, const ArmaRecord& r)
{
    return !(l == r);
}
#endif