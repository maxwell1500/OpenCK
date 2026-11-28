#ifndef PerkRECORD_H
#define PerkRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
#include <QVector>
class ESMReader;
class ESMWriter;
struct PerkRecord {
    openck::FormComponents components;
    QString editorId;
    quint32 formId = 0;
    quint32 flags = 0;
    QString description;
    QString requirements;
    QString iconPath;
    QString fnamPath;
    QVector<quint32> conditions;
    QVector<RawSubRecord> rawSubRecords;
    QVector<NAME> loadOrder;
    bool hasFlags = false;
    bool hasFnam = false;
    NAME flagsSpelling = NAME('FNAM');
    quint8 flagsWidth = 4;
    QVector<QByteArray> descRaws;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
};

inline bool operator==(const PerkRecord& l, const PerkRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId && l.flags == r.flags
        && l.description == r.description && l.requirements == r.requirements
        && l.iconPath == r.iconPath && l.fnamPath == r.fnamPath && l.conditions == r.conditions
        && l.rawSubRecords == r.rawSubRecords && l.components == r.components;
}

inline bool operator!=(const PerkRecord& l, const PerkRecord& r)
{
    return !(l == r);
}
#endif
