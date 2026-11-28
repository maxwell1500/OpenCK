#ifndef AchrRECORD_H
#define AchrRECORD_H
#include "records.hpp"
#include "variant.hpp"
#include "../../components/formcomponents.hpp"
#include <QString>
#include <QVector>
class ESMReader;
class ESMWriter;
struct AchrRecord {
    openck::FormComponents components;
    QString editorId;
    quint32 formId = 0;
    quint32 baseId = 0;
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
    float rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
    float scale = 1.0f;
    bool initiallyDisabled = false;
    QVector<RawSubRecord> rawSubRecords;
    bool hasEdid = false;
    void load(ESMReader& esm, bool base);
    void save(ESMWriter& esm) const;
    void blank();
    void initComponents();
    void applyTransform(float px, float py, float pz,
                        float rx, float ry, float rz, float s);
};

inline bool operator==(const AchrRecord& l, const AchrRecord& r)
{
    return l.editorId == r.editorId && l.formId == r.formId
        && l.baseId == r.baseId
        && l.posX == r.posX && l.posY == r.posY && l.posZ == r.posZ
        && l.rotX == r.rotX && l.rotY == r.rotY && l.rotZ == r.rotZ
        && l.scale == r.scale && l.initiallyDisabled == r.initiallyDisabled
        && l.rawSubRecords == r.rawSubRecords;
}

inline bool operator!=(const AchrRecord& l, const AchrRecord& r)
{
    return !(l == r);
}
#endif