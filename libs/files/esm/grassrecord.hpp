#ifndef GrasRECORD_H
#define GrasRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/component.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
class ESMReader;
class ESMWriter;

struct GrassRecord {
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QString modelPath;
    QVector<RawSubRecord> rawSubRecords;
    openck::FormComponents components;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void setModelPath(const QString& path);
};

inline bool operator==(const GrassRecord& l, const GrassRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.modelPath == r.modelPath && l.rawSubRecords == r.rawSubRecords
        && l.components == r.components;
}
inline bool operator!=(const GrassRecord& l, const GrassRecord& r) { return !(l == r); }
#endif
