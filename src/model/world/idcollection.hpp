#ifndef IDCOLLECTION_HPP
#define IDCOLLECTION_HPP

#include "../../../libs/files/esm/esmreader.hpp"
#include "../../../libs/files/log/logger.hpp"
#include "collection.hpp"
#include "verbatimrecord.hpp"
#include "../../../libs/files/esm/Tes3record.hpp"

// TES3 names repeat legitimately (INFO/PGRD/CELL), so the editor id cannot key
// these collections without dropping records; identity is the synthetic form id.
template<>
struct IdAccessor<Tes3Record>
{
    void setId(Tes3Record& record, const QString& id) const { record.editorId = id; }
    QString getId(const Tes3Record& record) const
    {
        return QStringLiteral("%1").arg(record.formId, 8, 16, QLatin1Char('0'));
    }
};

#include <memory>

template<typename ESXRecord, typename IdAccessorT = IdAccessor<ESXRecord>>
class IdCollection : public Collection<ESXRecord, IdAccessorT>
{
public:
    int load(ESMReader& esm, bool base);
    int load(const ESXRecord& record, int index, bool base);

private:
    virtual void loadRecord(ESXRecord& record, ESMReader& reader, bool base);
};

template<typename ESXRecord, typename IdAccessorT>
void IdCollection<ESXRecord, IdAccessorT>::loadRecord(ESXRecord& record, ESMReader& reader, bool base)
{
    record.load(reader, base);
    // Verbatim round-trip support: stash the exact on-disk payload plus a
    // snapshot of the parsed state. Guard on the form id so a loader that
    // never called readHeader (stale snapshot) cannot misattribute bytes.
    if constexpr (HasVerbatimRecord<ESXRecord>::value)
    {
        bool match = true;
        if constexpr (HasFormIdField<ESXRecord>::value)
            match = (record.formId == reader.currentFormId());
        if (match && reader.lastRecordSize() > 0)
        {
            record.verbatimBody = reader.lastRecordBody();
            record.verbatimFlags = reader.currentHeaderFlags();
            record.verbatimSnapshot = std::make_shared<ESXRecord>(record);
        }
    }
}

template<typename ESXRecord, typename IdAccessorT>
int IdCollection<ESXRecord, IdAccessorT>::load(const ESXRecord& record, int index, bool base)
{
    if (index == -1)
    {
        Record<ESXRecord> rec;
        rec.state = base ? State::State_Base : State::State_ModifiedOnly;
        (base ? rec.baseRecord : rec.modifiedRecord) = record;

        index = this->size();
        this->appendRecord(rec);
    }

    return index;
}

template<typename ESXRecord, typename IdAccessorT>
int IdCollection<ESXRecord, IdAccessorT>::load(ESMReader& esm, bool base)
{
    ESXRecord record;
    loadRecord(record, esm, base);

    if (esm.recLeft() != 0)
    {
        // A loader that does not consume exactly its declared record size
        // desyncs every following record in the file. Surface it loudly so
        // misparses are caught against real data instead of producing
        // silently corrupted records.
        const NAME recName = esm.currentRecordName();
        LOG_WARNING(QString("Record %1 [%2 0x%3] left %4 unconsumed bytes in record")
            .arg(IdAccessorT().getId(record))
            .arg(QString::fromLatin1(reinterpret_cast<const char*>(&recName), 4))
            .arg(esm.currentFormId(), 8, 16, QChar('0'))
            .arg(esm.recLeft()));
    }

    QString id = IdAccessorT().getId(record);
    int index = this->searchId(id);

    const int loaded = load(record, index, base);
    if (loaded >= 0 && loaded < this->size())
        this->getRecord(loaded).headerFlags = esm.currentHeaderFlags();
    return loaded;
}

#endif // IDCOLLECTION_HPP
