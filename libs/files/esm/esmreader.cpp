#include "esmreader.hpp"
#include "../log/logger.hpp"

#include <zlib.h>
#include <limits>
#include <sstream>
#include <cstring>

ESMReader::ESMReader(const QString& path)
    : esm(path)
{
}

ESMReader::ESMReader(const QString& path, const FilePaths& filePaths)
    : esm(path, filePaths)
{
}

ESMReader::~ESMReader()
{
    if (m_zstream)
    {
        auto* zs = static_cast<z_stream*>(m_zstream);
        inflateEnd(zs);
        delete zs;
        m_zstream = nullptr;
    }
    // QFile unmaps its views when closed/destroyed; m_mapped becomes stale
    // by then but is never dereferenced again.
}

void ESMReader::openMemorySlice(const uchar* mapped, qint64 startOff, qint64 endOff,
                                bool isTes3, quint32 recHeaderExtra, bool isLocalised)
{
    m_mapped = mapped;
    m_mappedSize = endOff;
    m_pos = startOff;
    m_tes3 = isTes3;
    mRecHeaderExtra = recHeaderExtra;
    m_inDecomp = false;
    m_decompSize = 0;
    m_decompPos = 0;
    esm.size = endOff;
    esm.left = qMax<qint64>(0, endOff - startOff);
    esm.recLeft = 0;
    esm.subLeft = 0;
    esm.inCompressedBuffer = false;
    esm.localised = isLocalised;
}

bool ESMReader::scanTopLevelGrups(QVector<TopLevelGrup>& out) const
{
    out.clear();
    if (!m_mapped || m_tes3 || m_pos < 0 || m_pos >= m_mappedSize)
        return false;

    const qint64 headerLen = 20 + static_cast<qint64>(mRecHeaderExtra);
    qint64 pos = m_pos;
    while (pos + headerLen <= m_mappedSize)
    {
        quint32 rawName = 0;
        quint32 grupSize = 0;
        quint32 rawLabel = 0;
        quint32 grupType = 0;
        memcpy(&rawName, m_mapped + pos, 4);
        if (swapName(rawName) != NAME('GRUP'))
            return false;
        memcpy(&grupSize, m_mapped + pos + 4, 4);
        memcpy(&rawLabel, m_mapped + pos + 8, 4);
        memcpy(&grupType, m_mapped + pos + 12, 4);
        if (grupSize < static_cast<quint32>(headerLen) || grupType != 0)
            return false;

        qint64 end = pos + static_cast<qint64>(grupSize);
        if (end > m_mappedSize)
            end = m_mappedSize;

        TopLevelGrup g;
        g.label = swapName(rawLabel);
        g.grupStart = pos;
        g.bodyStart = pos + headerLen;
        g.grupEnd = end;
        out.append(g);
        pos = end;
    }
    return !out.isEmpty() && pos == m_mappedSize;
}

void ESMReader::startStream()
{
}

void ESMReader::open()
{
    esm.file.close();
    m_mapped = nullptr;
    m_mappedSize = 0;
    m_pos = 0;
    m_inDecomp = false;
    m_decompSize = 0;
    m_decompPos = 0;

    if (!esm.file.open(QIODevice::ReadOnly))
    {
        std::ostringstream oss;
        oss << "Error: cannot open data file \""
            << esm.file.fileName().toStdString()
            << "\".";
        throw std::runtime_error(oss.str());
    }

    m_mappedSize = esm.file.size();
    m_mapped = esm.file.map(0, m_mappedSize);

    // TES4 masters (Oblivion/Skyrim/FO4/Starfield) start with a 'TES4'
    // record; TES3 (Morrowind) plugins start with 'TES3', whose record
    // bodies use a 16-byte header and 4-byte subrecord sizes.
    const NAME magic = readName();
    if (magic == NAME('TES3'))
    {
        m_tes3 = true;
    }
    else if (magic != NAME('TES4'))
    {
        notifyFailure("not a valid ESM file!");
    }
    if (!m_tes3 && m_mapped) {
        quint32 firstRecSize = 0;
        peekBytesAt(4, &firstRecSize, 4);
        auto nameLikeAt = [&](qint64 off) -> bool {
            char nm[5] = {};
            if (!peekBytesAt(off, nm, 4))
                return false;
            for (int k = 0; k < 4; ++k)
                if (nm[k] < 'A' || nm[k] > 'Z')
                    return false;
            quint32 sz = 0;
            peekBytesAt(off + 4, &sz, 4);
            return sz != 0 && sz < (1u << 28);
        };
        const bool shortOk = nameLikeAt(20 + qint64(firstRecSize));
        const bool longOk = nameLikeAt(24 + qint64(firstRecSize));
        mRecHeaderExtra = (shortOk && !longOk) ? 0 : 4;
    }

    header.load(*this);
    endCurrentRecord();
    esm.recCount = header.numRecords;

    if (header.flags.test(FileFlag::Localized))
    {
        esm.localised = true;
    }

}

static bool plausibleZlibRecord(const uchar* body, qint64 size)
{
    if (!body || size < 6)
        return false;
    const quint32 uncomp = quint32(body[0]) | (quint32(body[1]) << 8)
                         | (quint32(body[2]) << 16) | (quint32(body[3]) << 24);
    // Bethesda framing: u32 uncompressed size then a zlib stream. Validate the
    // full CMF/FLG pair rather than assuming compression shrinks the payload:
    // tiny records legitimately expand (30 bytes -> 38 on disk). Vanilla TES4
    // masters (Oblivion) set flag bit 0x40000 for unrelated reasons, so the
    // zlib header check is what distinguishes a real compressed record.
    const quint8 cmf = body[4];
    const quint8 flg = body[5];
    const bool zlibHeader = cmf == 0x78
        && ((static_cast<unsigned>(cmf) * 256u + flg) % 31u == 0)
        && (flg & 0x20u) == 0;
    return uncomp >= 1u && uncomp <= (1u << 27) && zlibHeader;
}
void ESMReader::readRaw(char* dest, qint64 len)
{
    if (m_inDecomp)
    {
        const qint64 avail = (m_decompPos >= 0 && m_decompPos < m_decompSize)
            ? m_decompSize - m_decompPos : 0;
        const qint64 n = qMin(len, avail);
        if (n > 0)
            memcpy(dest, m_decompData.constData() + m_decompPos, static_cast<size_t>(n));
        if (n < len)
            memset(dest + n, 0, static_cast<size_t>(len - n));
        m_decompPos += len;
    }
    else
    {
        const qint64 avail = (m_mapped && m_pos >= 0 && m_pos < m_mappedSize)
            ? m_mappedSize - m_pos : 0;
        const qint64 n = qMin(len, avail);
        if (n > 0)
            memcpy(dest, m_mapped + m_pos, static_cast<size_t>(n));
        if (n < len)
            memset(dest + n, 0, static_cast<size_t>(len - n));
        m_pos += len;
    }
}

void ESMReader::peekRaw(char* dest, qint64 len) const
{
    const qint64 avail = (m_mapped && m_pos >= 0 && m_pos < m_mappedSize)
        ? m_mappedSize - m_pos : 0;
    const qint64 n = qMin(len, avail);
    if (n > 0)
        memcpy(dest, m_mapped + m_pos, static_cast<size_t>(n));
    if (n < len)
        memset(dest + n, 0, static_cast<size_t>(len - n));
}

bool ESMReader::peekBytesAt(qint64 off, void* dest, int len) const
{
    if (!m_mapped || off < 0 || off + len > m_mappedSize)
        return false;
    memcpy(dest, m_mapped + off, static_cast<size_t>(len));
    return true;
}

QByteArray ESMReader::lastRecordBody() const
{
    QByteArray out;
    if (mLastRecordBodyOff < 0 || mLastRecordBodySize <= 0
        || mLastRecordBodySize > std::numeric_limits<int>::max())
        return out;
    out.resize(static_cast<int>(mLastRecordBodySize));
    if (!peekBytesAt(mLastRecordBodyOff, out.data(),
            static_cast<int>(mLastRecordBodySize)))
        out.clear();
    return out;
}

void ESMReader::buildRecordIndex(QVector<RecordIndexEntry>& out)
{
    struct GrupFrame
    {
        qint64 end;
        quint32 cellFid;
        quint32 wsFid;
    };
    QVector<GrupFrame> grupStack;

    while (true)
    {
        const qint64 pos = m_pos;
        while (!grupStack.isEmpty() && pos >= grupStack.last().end)
            grupStack.pop_back();

        quint32 rawName = 0;
        if (!peekBytesAt(pos, &rawName, 4))
            break;
        const NAME name = swapName(rawName);
        if (name == 0)
            break;
        if (name == NAME('GRUP'))
        {
            if (m_tes3)
            {
                m_pos = pos + 16;
                continue;
            }
            quint32 grupSize = 0;
            quint32 label = 0;
            quint32 grupType = 0;
            if (!peekBytesAt(pos + 4, &grupSize, 4) ||
                !peekBytesAt(pos + 8, &label, 4) ||
                !peekBytesAt(pos + 12, &grupType, 4))
                break;

            quint32 cellFid = grupStack.isEmpty() ? 0 : grupStack.last().cellFid;
            quint32 wsFid = grupStack.isEmpty() ? 0 : grupStack.last().wsFid;
            if (grupType == 1)
            {
                wsFid = label;
                cellFid = 0;
            }
            else if (grupType == 6 || grupType == 8 || grupType == 9 || grupType == 10)
            {
                cellFid = label;
            }
            if (grupSize >= 24)
                grupStack.push_back({ pos + static_cast<qint64>(grupSize), cellFid, wsFid });
            m_pos = pos + 24;
            continue;
        }
        quint32 size = 0;
        quint32 id = 0;
        if (!peekBytesAt(pos + 4, &size, 4))
            break;
        if (m_tes3)
        {
            // TES3 has no numeric formId in the header; the third uint32 is
            // the record flags and the old-format ID is a NAME string.
            id = 0;
            m_pos = pos + 16 + size;
        }
        else
        {
            if (!peekBytesAt(pos + 12, &id, 4))
                break;
            m_pos = pos + 24 + size;
        }
        const quint32 parentCellId = grupStack.isEmpty() ? 0 : grupStack.last().cellFid;
        const quint32 parentWorldspaceId = grupStack.isEmpty() ? 0 : grupStack.last().wsFid;
        out.push_back({ name, id, pos, parentCellId, parentWorldspaceId });
        if (m_pos > m_mappedSize)
            m_pos = m_mappedSize;
    }

    // Resync the byte accounting: the scan advanced via peek+seek, so
    // `left` no longer matches the position. Nothing below depends on the
    // absolute value of `left` except isLeft() and error offsets, so set it
    // to "remaining bytes from the current position".
    esm.left = esm.size - m_pos;
}

NAME ESMReader::readName()
{
    // If a decompression buffer is open but fully consumed, the previous
    // record is done — switch back to the file so this read gets the next
    // record, regardless of how the caller drained the buffer.
    if (m_inDecomp && m_decompPos >= m_decompSize)
    {
        restoreStreamFromCompression();
    }

    NAME name = 0;
    readRaw(reinterpret_cast<char*>(&name), sizeof(NAME));
    esm.forward(sizeof(NAME));
    return swapName(name);
}

bool ESMReader::isNextName(NAME name)
{
    NAME cmp = 0;
    peekRaw(reinterpret_cast<char*>(&cmp), sizeof(NAME));
    return swapName(cmp) == name;
}

void ESMReader::skipGrupHeader()
{
    quint32 grupSize = readType<quint32>(true);    // size
    // Bethesda GRUP sizes include the full 24-byte group header (proven by
    // exact tiling of consecutive groups in Starfield.esm: each group starts
    // exactly where the previous one's size ends it). m_pos here is just
    // past the size field, so subtract those 8 bytes. TES3 keeps the legacy
    // formula: no shipped TES3 group exists to ground a change.
    mGrupEnd = m_pos + grupSize - (m_tes3 ? 0 : 8);
    if (m_tes3)
    {
        // TES3 group header: 4 name + 4 size + 4 unknown + 4 flags.
        readType<quint32>(true);    // unknown
        mLastGrupType = readType<quint32>(true);    // flags
        return;
    }
    mLastGrupLabel = readType<quint32>(true);    // label
    mLastGrupType = readType<quint32>(true);    // group type
    readType<quint8>(true);        // vc day
    readType<quint8>(true);        // vc month
    readType<quint8>(true);        // recent user
    readType<quint8>(true);        // current user
    if (recHeaderExtra())
        readType<quint32>(true);    // unknown (24-byte header variant only)
}

RecHeader ESMReader::readHeader()
{
    // If we're inside a decompressed record buffer, restore the file stream
    // so the next record is read from the file. Any leftover recLeft in the
    // compressed buffer is silently dropped — the caller's readNSubHeader
    // should have drained it.
    if (m_inDecomp)
    {
        restoreStreamFromCompression();
    }

    RecHeader header;
    if (m_tes3)
    {
        // TES3 record header: 4 name + 4 size + 4 unknown + 4 flags = 16
        // bytes. The size excludes the header (as in TES4). Old-format
        // object IDs are strings in the NAME subrecord, not in the header;
        // the third uint32 is the record flags (deleted/persistent/...).
        header.size = readType<quint32>(true);
        esm.recLeft = header.size;
        esm.subLeft = 0;
        readType<quint32>(true);
        header.flags.val = readType<quint32>(true);
        mCurrentHeaderFlags = header.flags.val;
        header.id = 0;
        mCurrentFormId = 0;
        mLastRecordBodyOff = m_pos;
        mLastRecordBodySize = header.size;
        return header;
    }

    header.size = readType<quint32>(true);
    esm.recLeft = header.size;
    esm.subLeft = 0;

    header.flags.val = readType<quint32>(true);
    mCurrentHeaderFlags = header.flags.val;
    header.id = readType<quint32>(true);
    mCurrentFormId = header.id;
    header.vcDay = readType<quint8>(true);
    header.vcMonth = readType<quint8>(true);
    header.vcLastUser = readType<quint8>(true);
    header.vcCurrUser = readType<quint8>(true);
    if (mRecHeaderExtra) {
        header.version = readType<quint16>(true);
        header.unknown = readType<quint16>(true);
    } else {
        header.version = 0;
        header.unknown = 0;
    }

    // Snapshot the on-disk payload span before any decompression consumes
    // it, so the verbatim path can copy the exact bytes later.
    mLastRecordBodyOff = m_pos;
    mLastRecordBodySize = header.size;

    // Detect compressed records (Starfield/Skyrim/FO4 use zlib).
    // Flag 0x00040000 = record data is zlib-compressed.
    constexpr quint32 FLAG_COMPRESSED = 0x00040000;
    if (header.flags.val & FLAG_COMPRESSED
        && plausibleZlibRecord(m_mapped ? m_mapped + mLastRecordBodyOff : nullptr,
                               static_cast<qint64>(header.size)))
    {
        decompressCurrentRecord(static_cast<int>(header.size));
    }

    return header;
}

void ESMReader::decompressCurrentRecord(int compressedSize)
{
    // Compressed record layout (Bethesda):
    //   4 bytes: uncompressed size (LE uint32)
    //   N bytes: zlib-compressed data (0x78 0x9C + deflate + 4-byte adler32)
    // Zero-copy path: feed zlib directly from the memory-mapped file and reuse
    // a single persistent z_stream + scratch buffer across records.
    if (compressedSize <= 4 || !m_mapped || m_pos < 0 || m_pos + compressedSize > m_mappedSize)
    {
        throw std::runtime_error("Compressed record too small or out of bounds");
    }

    const uchar* payloadPtr = m_mapped + m_pos;
    m_pos += compressedSize;
    esm.left -= compressedSize;
    esm.recLeft -= compressedSize;

    const quint32 uncompressedSize = static_cast<quint32>(payloadPtr[0])
        | (static_cast<quint32>(payloadPtr[1]) << 8)
        | (static_cast<quint32>(payloadPtr[2]) << 16)
        | (static_cast<quint32>(payloadPtr[3]) << 24);

    if (m_decompData.size() < static_cast<int>(uncompressedSize))
        m_decompData.resize(static_cast<int>(uncompressedSize));

    auto* zs = static_cast<z_stream*>(m_zstream);
    if (!zs)
    {
        zs = new z_stream{};
        if (inflateInit(zs) != Z_OK)
        {
            delete zs;
            throw std::runtime_error("Failed to initialize zlib decompression");
        }
        m_zstream = zs;
    }
    else
    {
        inflateReset(zs);
    }

    const uInt streamSize = static_cast<uInt>(compressedSize - 4);
    zs->next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(payloadPtr + 4));
    zs->avail_in = streamSize;
    zs->next_out = reinterpret_cast<Bytef*>(m_decompData.data());
    zs->avail_out = static_cast<uInt>(uncompressedSize);

    int res = inflate(zs, Z_FINISH);
    if (res != Z_STREAM_END && zs->total_out != uncompressedSize)
    {
        while (res == Z_OK && zs->avail_in > 0 && zs->avail_out > 0)
            res = inflate(zs, Z_NO_FLUSH);
    }

    if (res != Z_STREAM_END && zs->total_out != uncompressedSize)
    {
        throw std::runtime_error(
            QString("Failed to decompress record (compressed=%1 bytes, expected uncompressed=%2, zlib res=%3, got %4)")
                .arg(streamSize)
                .arg(uncompressedSize)
                .arg(res)
                .arg(zs->total_out)
                .toStdString());
    }

    m_decompSize = static_cast<int>(zs->total_out);
    esm.recLeft = m_decompSize;
    esm.subLeft = 0;

    m_decompPos = 0;
    m_inDecomp = true;
    esm.inCompressedBuffer = true;
}

void ESMReader::restoreStreamFromCompression()
{
    if (!m_inDecomp)
    {
        return;
    }
    m_inDecomp = false;
    m_decompSize = 0;
    m_decompPos = 0;
    esm.inCompressedBuffer = false;
    // recLeft should be 0 (the entire decompressed buffer was consumed) at
    // this point. If it isn't, the caller didn't fully drain the record,
    // and we've already lost those bytes from the file cursor — the next
    // read will be misaligned. This is logged as a warning.
    if (esm.recLeft != 0)
    {
        LOG_WARNING(QString("ESMReader: restoreStreamFromCompression with recLeft=%1, possible misalignment (record 0x%2)")
            .arg(esm.recLeft)
            .arg(mCurrentFormId, 8, 16, QChar('0')));
    }
}

NAME ESMReader::readNSubHeader()
{
    if (esm.subLeft > 0)
    {
        skip(static_cast<int>(esm.subLeft));
    }

    if (esm.recLeft < (m_tes3 ? 8 : 6))
    {
        if (esm.recLeft > 0)
        {
            skip(static_cast<int>(esm.recLeft));
        }
        return 0;
    }

    NAME name{ readName() };
    // TES3 subrecord headers are 8 bytes with a 4-byte size; TES4's are
    // 6 bytes with a 2-byte size.
    quint32 sz = m_tes3 ? readType<quint32>() : readType<quint16>();

    // XXXX is the extended-size prefix for subrecords larger than 64 KiB
    // (TES4 only): its 4-byte payload is the real size of the NEXT
    // subrecord, whose own size field is 0. Without this, the following
    // data is misread as subrecord headers and the whole record desyncs.
    if (!m_tes3 && name == NAME('XXXX') && sz == 4 && esm.recLeft >= 10)
    {
        const quint32 extendedSize = readType<quint32>();
        name = readName();
        readType<quint16>();        // the real subrecord's size field (0)
        sz = extendedSize;
    }

    // A subrecord can never extend past its record. Some records carry a
    // few trailing bytes beyond their subrecords; without this clamp the
    // tail would be misread as a subrecord with a huge size and the reader
    // would run past the record end.
    if (sz > esm.recLeft)
        sz = static_cast<quint32>(qMax<qint64>(0, esm.recLeft));

    esm.subLeft = sz;

    return name;
}

quint16 ESMReader::readSubHeader()
{
    if (m_tes3)
    {
        // TES3 subrecord size is 4 bytes; the quint16 return value is only
        // used by callers that re-read the header, so report the clamped size.
        esm.subLeft = readType<quint32>();
        return static_cast<quint16>(qMin<qint64>(esm.subLeft, 65535));
    }
    quint16 sz = readType<quint16>();
    esm.subLeft = sz;

    return sz;
}

QString ESMReader::readZString()
{
    const quint16 sz = static_cast<quint16>(esm.subLeft);
    QByteArray data(static_cast<int>(sz), '\0');
    readRaw(data.data(), sz);
    esm.forward(sz);
    QString str = QString::fromUtf8(data.constData(), sz);
    while (str.endsWith(QChar(0)))
        str.chop(1);
    return str;
}

QString ESMReader::readSubZString(NAME expectedName)
{
    NAME actualName = readNSubHeader();

    if (actualName != expectedName)
    {
        throw std::runtime_error("Error process subrecord - unexpected name.");
    }

    return readZString();
}

bool ESMReader::isLeft()
{
    return esm.left > 0;
}

bool ESMReader::isRecLeft()
{
    return esm.recLeft > 0;
}

bool ESMReader::isSubLeft()
{
    return esm.subLeft > 0;
}

int ESMReader::recordCount()
{
    return esm.recCount;
}

void ESMReader::skipRecord()
{
    readHeader();
    if (esm.recLeft > 0)
        skip(static_cast<int>(esm.recLeft));
    // readHeader may have switched reads to a decompression buffer;
    // restore the file stream so the next record is read from the file.
    restoreStreamFromCompression();
}

void ESMReader::skipRemainingRecord()
{
    if (esm.recLeft > 0)
    {
        skip(static_cast<int>(esm.recLeft));
    }
}

void ESMReader::skipSub()
{
    readSubHeader();
    skip(esm.subLeft);
}

void ESMReader::skip(int bytes)
{
    // When reading from a decompressed buffer, use the buffer's position.
    // Otherwise use the mapped-file position.
    if (m_inDecomp)
    {
        m_decompPos += bytes;
    }
    else
    {
        m_pos += bytes;
    }
    esm.forward(bytes);
}

void ESMReader::skipToGrupEnd()
{
    if (mGrupEnd > 0)
    {
        qint64 remaining = mGrupEnd - m_pos;
        if (remaining > 0)
        {
            skip(static_cast<int>(remaining));
        }
        mGrupEnd = 0;
    }
}

void ESMReader::notifyFailure(const QString& msg)
{
    std::ostringstream oss;
    oss << "Error: " << msg.toStdString()
        << "\nFile: " << esm.file.fileName().toStdString()
        << "\nOffset: "
        << QString("0x%1").arg(esm.size - esm.left, 0, 16).toUpper().toStdString();
    throw std::runtime_error(oss.str());
}

const Header& ESMReader::getHeader() const
{
    return header;
}

Header& ESMReader::getHeader()
{
    return header;
}

const Strings& ESMReader::getStrings() const
{
    return esm.strings;
}

void ESMReader::setStrings(const Strings& strings)
{
    esm.strings = strings;
}

bool ESMReader::localised() const
{
    return esm.localised;
}

qint64 ESMReader::filePos() const
{
    return m_pos;
}

void ESMReader::endCurrentRecord()
{
    if (m_inDecomp)
        restoreStreamFromCompression();
    // Resync the cursor from readHeader()'s exact body span instead of trusting
    // where a structured subrecord walk happened to stop (Header::load overshoots
    // by trailing fields on vanilla TES4 masters, mis-framing every later record).
    if (mLastRecordBodyOff >= 0 && mLastRecordBodySize > 0)
        seekTo(mLastRecordBodyOff + mLastRecordBodySize);
}
void ESMReader::seekTo(qint64 pos)
{
    m_pos = pos;
    // Keep the byte accounting consistent with the new position so
    // isLeft()/continueLoading() work after an arbitrary seek (e.g.
    // on-demand record materialization from the record index).
    esm.left = esm.size - pos;
}
