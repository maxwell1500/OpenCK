#include "esmwriter.hpp"

#include "../log/logger.hpp"
#include "common.hpp"

ESMWriter::ESMWriter()
{
    header.blank();
}

void ESMWriter::setVersion(float version)
{
    header.version = version;
}

void ESMWriter::setAuthor(const QString& author)
{
    header.author = author;
}

void ESMWriter::setDescription(const QString& description)
{
    header.description = description;
}

void ESMWriter::setNumRecords(qint32 numRecords)
{
    header.numRecords = numRecords;
}

void ESMWriter::setNextObjectId(quint32 nextObjectId)
{
    header.nextObjectID = nextObjectId;
}

void ESMWriter::setInternalVersion(quint32 v)
{
    header.internalVersion = v;
}

void ESMWriter::clearMasters()
{
    header.masters.clear();
}

void ESMWriter::addMaster(QString name, quint64 size)
{
    MasterData master{ name, size };
    header.masters.push_back(master);
}

void ESMWriter::setFileFlags(quint32 flags)
{
    mFileFlags = flags;
}

void ESMWriter::save(QIODevice& device)
{
    stream.setDevice(&device);
    stream.setByteOrder(QDataStream::LittleEndian);
    recordsWritten = 0;
    grupSizePosStack.clear();

    RecHeader tes4Header;
    tes4Header.flags.val = mFileFlags;
    startRecord(m_tes3 ? NAME('TES3') : NAME('TES4'), tes4Header);
    header.save(*this);
    endRecord();
}

void ESMWriter::startRecord(NAME name, RecHeader header)
{
    recordsWritten++;
    m_wroteFullInCurrentRecord = false;
    if (m_tes3)
    {
        // TES3 record header: name(4) + size(4) + unknown(4) + flags(4).
        writeType<NAME>(swapName(name));
        recSizePos = stream.device()->pos();
        writeType<quint32>(0);
        writeType<quint32>(0);
        writeType<quint32>(header.flags.val);
        recPos = stream.device()->pos();
        return;
    }
    if (header.version == 0 && m_defaultFormVersion != 0)
        header.version = m_defaultFormVersion;
    recSizePos = stream.device()->pos() + static_cast<qint64>(sizeof(NAME));
    header.save(*this, swapName(name));
    recPos = stream.device()->pos();
}

void ESMWriter::endRecord()
{
    qint64 currentPos{ stream.device()->pos() };
    stream.device()->seek(recSizePos);
    writeType<quint32>(static_cast<quint32>(currentPos - recPos));
    stream.device()->seek(currentPos);
}

void ESMWriter::startSubRecord(NAME name)
{
    if (name == NAME('FULL'))
        m_wroteFullInCurrentRecord = true;
    writeType<NAME>(swapName(name));
    subSizePos = stream.device()->pos();
    if (m_tes3)
        writeType<quint32>(0);
    else
        writeType<quint16>(0);
    subPos = stream.device()->pos();
}

void ESMWriter::endSubRecord()
{
    qint64 currentPos{ stream.device()->pos() };
    stream.device()->seek(subSizePos);
    if (m_tes3)
        writeType<quint32>(static_cast<quint32>(currentPos - subPos));
    else
        writeType<quint16>(static_cast<quint16>(currentPos - subPos));
    stream.device()->seek(currentPos);
}

void ESMWriter::startGrup(quint32 label, quint32 groupType)
{
    writeType<NAME>(swapName(NAME('GRUP')));
    grupSizePosStack.append(stream.device()->pos());
    writeType<quint32>(0);      // size, patched in endGrup
    // Top-level group labels are record-type names stored as ASCII; cell
    // children group labels are the owning cell's form id, stored raw.
    writeType<quint32>(groupType == 0 ? swapName(label) : label);
    writeType<quint32>(groupType);
    writeType<quint8>(0);       // vc day
    writeType<quint8>(0);       // vc month
    writeType<quint8>(0);       // recent user
    writeType<quint8>(0);       // current user
    writeType<quint32>(0);      // unknown
}

void ESMWriter::endGrup()
{
    if (grupSizePosStack.isEmpty())
    {
        LOG_WARNING(QStringLiteral("ESMWriter::endGrup without open grup"));
        return;
    }
    qint64 currentPos{ stream.device()->pos() };
    // Bethesda group sizes include the full 24-byte group header (name +
    // size + 16-byte tail), matching ESMReader::skipGrupHeader. grupSizePos
    // points at the size field itself, so the span is currentPos -
    // grupSizePos + 4. Inner groups are counted as part of the outer
    // group's payload, so pop the stack: this patches the most recently
    // opened (innermost) group.
    const qint64 grupSizePos = grupSizePosStack.takeLast();
    stream.device()->seek(grupSizePos);
    writeType<quint32>(static_cast<quint32>(currentPos - grupSizePos + 4));
    stream.device()->seek(currentPos);
}

void ESMWriter::writeZString(const QString& str)
{
    if (m_tes3)
    {
        // TES3 strings carry no trailing NUL; the subrecord size is the
        // exact byte count.
        QByteArray bytes{ str.toUtf8() };
        stream.writeRawData(bytes.data(), bytes.size());
        return;
    }
    qint32 size = static_cast<qint32>(str.size()) + 1;
    buf.resize(size);
    buf.fill('\0', size);
    QByteArray bytes{ str.toUtf8() };
    bytes.push_back('\0');
    stream.writeRawData(bytes.data(), bytes.size());
}

void ESMWriter::writeSubZString(NAME name, const QString &str)
{
    startSubRecord(name);
    writeZString(str);
    endSubRecord();
}

void ESMWriter::writeRawSubRecord(const RawSubRecord& raw)
{
    if (raw.name == NAME('FULL'))
        m_wroteFullInCurrentRecord = true;
    const qint32 size = static_cast<qint32>(raw.data.size());
    if (!m_tes3 && size > 0xFFFF)
    {
        // Extended-size subrecord: XXXX prefix carries the real size, then
        // the subrecord header with a 0 size field.
        writeType<NAME>(swapName(NAME('XXXX')));
        writeType<quint16>(4);
        writeType<quint32>(static_cast<quint32>(size));
        writeType<NAME>(swapName(raw.name));
        writeType<quint16>(0);
        writeRawData(raw.data.constData(), size);
    }
    else
    {
        startSubRecord(raw.name);
        writeRawData(raw.data.constData(), size);
        endSubRecord();
    }
}

void ESMWriter::close()
{
    // Do not include the header record in numRecords.
    stream.device()->seek(m_tes3 ? tes3NumRecordsPos : numRecordsPos);
    writeType<quint32>(static_cast<quint32>(recordsWritten - 1));
}
