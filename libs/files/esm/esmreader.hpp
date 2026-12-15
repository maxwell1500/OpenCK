#ifndef ESMESMREADER_H
#define ESMESMREADER_H

#include "esmfile.hpp"
#include "records.hpp"
#include "tes4.hpp"

#include <QFile>
#include <QString>

// ESMReader reads plugin files via a memory-mapped view of the file
// (QFile::map), so parsing is zero-copy: the OS page cache pages the file
// in on demand and the reader memcpys field-sized slices out of the mapped
// region. Compressed records (flag 0x00040000) are inflated once into a
// QByteArray and reads switch to that buffer until the record is drained.

// One record's position in the file, discovered by buildRecordIndex()
// without parsing the record body.
struct RecordIndexEntry
{
    NAME type;
    quint32 formId;
    qint64 offset;
    quint32 parentCellId = 0;
    quint32 parentWorldspaceId = 0;
};

struct TopLevelGrup
{
    NAME label = 0;
    qint64 grupStart = 0;
    qint64 bodyStart = 0;
    qint64 grupEnd = 0;
};

class ESMReader
{
public:
    ESMReader(const QString& path);
    ESMReader(const QString& path, const FilePaths& filePaths);
    ~ESMReader();

    void open();
    void startStream();

    /// Initializes this reader as a lightweight zero-copy slice over an existing
    /// memory-mapped plugin buffer (used by parallel top-level GRUP workers).
    void openMemorySlice(const uchar* mapped, qint64 startOff, qint64 endOff,
                         bool isTes3, quint32 recHeaderExtra, bool isLocalised);

    /// Scans top-level GRUP headers from the current cursor to EOF in <1 ms
    /// without touching record bodies. Returns false if non-GRUP top-level
    /// records are encountered (e.g. TES3 or flat plugins).
    bool scanTopLevelGrups(QVector<TopLevelGrup>& out) const;

    const uchar* mappedData() const { return m_mapped; }
    qint64 mappedSize() const { return m_mappedSize; }

    // Scans the file from the current position, reading only record/GRUP
    // headers (no record bodies are touched, nothing is decompressed), and
    // appends one entry per record. Used to defer parsing large masters:
    // the index is built in milliseconds and bodies are parsed later, on
    // demand, by seeking to entry.offset and reading the record normally.
    void buildRecordIndex(QVector<RecordIndexEntry>& out);

    NAME readName();
    bool isNextName(NAME name);
    void skipGrupHeader();
    RecHeader readHeader();
    NAME readNSubHeader();
    quint16 readSubHeader();
    QString readZString();
    QString readSubZString(NAME name);
    // Reads exactly `size` bytes of the current subrecord — a fixed-width
    // string field inside a subrecord (e.g. TES3 HEDR's 32-byte author and
    // 256-byte description) — and trims the trailing padding.
    QString readFixedString(int size)
    {
        QByteArray data(size, '\0');
        readRaw(data.data(), size);
        esm.forward(size);
        QString str = QString::fromUtf8(data.constData(), size);
        while (str.endsWith(QChar(0)))
            str.chop(1);
        return str;
    }

    quint32 currentFormId() const { return mCurrentFormId; }
    // Exact on-disk bytes of the most recently read record payload (the
    // `size` bytes following the 24-byte header; for compressed records
    // this is the 4-byte decompressed-size word plus the zlib stream).
    // Used by the verbatim round-trip path to re-emit untouched records
    // byte-identically without trusting the structured parse.
    QByteArray lastRecordBody() const;
    qint64 lastRecordSize() const { return mLastRecordBodySize; }    // TES3 records carry no form id in the header; the caller assigns a
    void endCurrentRecord();
    // synthetic one after load so pluginOrder and save can key on it.
    void setCurrentFormId(quint32 id) { mCurrentFormId = id; }
    quint32 currentHeaderFlags() const { return mCurrentHeaderFlags; }
    // True when the opened file is a TES3 (Morrowind) plugin: 16-byte
    // record headers and 4-byte subrecord sizes, no compression.
    // Bytes beyond the 20-byte name/size/flags/formid/unknown record header that
    // this file also carries (version/unknown word). Detected once at open(): some
    // vanilla TES4-era masters omit it, others carry it; guessing wrong drifts the
    // cursor by 4 bytes on every later record.
    quint32 recHeaderExtra() const { return mRecHeaderExtra; }
    bool tes3() const { return m_tes3; }
    void setCurrentRecordName(NAME n) { mCurrentRecordName = n; }
    NAME currentRecordName() const { return mCurrentRecordName; }

    bool isLeft();
    bool isRecLeft();
    qint64 recLeft() const { return esm.recLeft; }
    bool isSubLeft();
    qint64 subLeft() const { return esm.subLeft; }
    int recordCount();

    void skipRecord();
    void skipRemainingRecord();
    void skipSub();
    void skip(int bytes);

    const Header& getHeader() const;
    Header& getHeader();

    const Strings& getStrings() const;
    void setStrings(const Strings& strings);

    bool localised() const;

    qint64 filePos() const;
    void seekTo(qint64 pos);

    template<typename T>
    T peekType()
    {
        // Always peek from the mapped file, regardless of whether reads are
        // currently drawing from a decompressed record buffer. The file
        // position is the source of truth for "where the next record starts".
        T data{};
        peekRaw(reinterpret_cast<char*>(&data), sizeof(T));
        return data;
    }

    qint64 grupEnd() const { return mGrupEnd; }
    // Group type of the most recently skipped GRUP header (0 = top-level,
    // 6 = cell children, 8/9 = persistent/temporary children, ...). Callers
    // use it to reconstruct the source's grouping without tracking labels.
    quint32 lastGrupType() const { return mLastGrupType; }
    quint32 lastGrupLabel() const { return mLastGrupLabel; }
    void skipToGrupEnd();

    template<typename T>
    inline T readType(bool recHeader = false)
    {
        T data{};
        readRaw(reinterpret_cast<char*>(&data), sizeof(T));
        esm.forward(sizeof(T), recHeader);
        return data;
    }

    template<typename T>
    T readSubData(NAME expectedName)
    {
        NAME actualName = readNSubHeader();

        if (actualName != expectedName)
        {
            throw std::runtime_error("Error process subrecord - unexpected name.");
        }

        T data{};
        readRaw(reinterpret_cast<char*>(&data), sizeof(T));
        esm.forward(sizeof(T));
        return data;
    }

    void readRawSubData(QByteArray& data)
    {
        qint64 sz = esm.subLeft;
        if (sz > 0)
        {
            data.resize(static_cast<int>(sz));
            readRaw(data.data(), sz);
            esm.forward(sz);
        }
        else
        {
            data.clear();
        }
    }

    // Reads an unsigned integer from the current subrecord, zero-extending
    // from the bytes actually present (Starfield stores some flag/word
    // subrecords narrower than 4 bytes; reading a fixed u32 would consume
    // bytes belonging to the next subrecord and desync it). Any leftover
    // bytes are skipped so the next header read starts clean. When
    // `widthOut` is given it receives the on-disk byte count so the caller
    // can re-emit the same width.
    quint32 readSubU32(quint8* widthOut = nullptr)
    {
        const qint64 left = esm.subLeft;
        if (widthOut)
            *widthOut = static_cast<quint8>(qMin<qint64>(left, 255));
        quint32 v = 0;
        const qint64 n = qMin<qint64>(left, 4);
        for (qint64 i = 0; i < n; ++i)
            v |= quint32(readType<quint8>()) << (8 * i);
        if (esm.subLeft > 0)
            skip(static_cast<int>(esm.subLeft));
        return v;
    }

private:
    // Copies `len` bytes from the current read position into `dest` and
    // advances the position. Short reads are zero-filled (mirrors the old
    // QDataStream::readRawData behavior the callers rely on).
    void readRaw(char* dest, qint64 len);
    // Like readRaw but does not advance (always from the mapped file).
    void peekRaw(char* dest, qint64 len) const;
    // Copies `len` bytes at absolute file offset `off` without moving the
    // read position. Returns false if the range is outside the mapped file.
    bool peekBytesAt(qint64 off, void* dest, int len) const;

    [[noreturn]] void notifyFailure(const QString& msg);
    void decompressCurrentRecord(int compressedSize);
    void restoreStreamFromCompression();

    ESMFile esm;
    bool m_tes3 = false;
    quint32 mCurrentFormId = 0;
    quint32 mCurrentHeaderFlags = 0;
    NAME mCurrentRecordName = 0;
    qint64 mLastRecordBodyOff = -1;
    qint64 mLastRecordBodySize = 0;
    quint32 mRecHeaderExtra = 4;
    qint64 mGrupEnd = 0;
    quint32 mLastGrupType = 0;
    quint32 mLastGrupLabel = 0;

    const uchar* m_mapped = nullptr;
    qint64 m_mappedSize = 0;
    qint64 m_pos = 0;

    QByteArray m_decompData;
    int m_decompSize = 0;
    qint64 m_decompPos = 0;
    bool m_inDecomp = false;
    void* m_zstream = nullptr;

    Header header;
};

#endif // ESMESMREADER_H
