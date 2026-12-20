#include "pexwriter.hpp"

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QSaveFile>
#include <limits>

namespace Papyrus {

namespace {

constexpr quint32 kPexMagic = 0xFA57C0DEu;
constexpr quint8 kPexMajorVersion = 3u;
constexpr quint8 kPexMinorVersion = 2u;

// Verified Skyrim LE/SE Papyrus PEX 3.2 opcodes:
// 0x14 JMP, 0x15 JMPT, 0x16 JMPF,
// 0x17 CALLMETHOD, 0x18 CALLPARENT, 0x19 CALLSTATIC, 0x1A RETURN
constexpr quint8 kOpCallMethod = 0x17u;
constexpr quint8 kOpCallStatic = 0x19u;
constexpr quint8 kOpReturn = 0x1Au;

// VMAD INFO (TopicInfo) script fragment constants (Skyrim LE/SE):
constexpr qint8 kInfoFragmentBindVersion = 2;
constexpr qint8 kInfoFragmentEntryVersion = 1;
constexpr quint8 kInfoFragmentFlagEnd = 0x02u;

constexpr int kMaxU16 = std::numeric_limits<quint16>::max();
constexpr quint64 kMaxU32 = std::numeric_limits<quint32>::max();

void setError(QString* errorOut, const QString& message)
{
    if (errorOut)
        *errorOut = message;
}

bool writeU16String(QDataStream& stream, const QString& str, const QString& label, QString* errorOut)
{
    const QByteArray utf8 = str.toUtf8();
    if (utf8.size() > kMaxU16)
    {
        setError(errorOut, QStringLiteral("%1 exceeds 65535 UTF-8 bytes").arg(label));
        return false;
    }
    stream << static_cast<quint16>(utf8.size());
    if (!utf8.isEmpty())
    {
        if (stream.writeRawData(utf8.constData(), static_cast<int>(utf8.size())) != utf8.size())
        {
            setError(errorOut, QStringLiteral("Failed to write %1").arg(label));
            return false;
        }
    }
    return true;
}

bool writeU16StringBytes(QDataStream& stream, const QByteArray& utf8, QString* errorOut)
{
    if (utf8.size() > kMaxU16)
    {
        setError(errorOut, QStringLiteral("PEX string table entry exceeds 65535 UTF-8 bytes"));
        return false;
    }
    stream << static_cast<quint16>(utf8.size());
    if (!utf8.isEmpty())
    {
        if (stream.writeRawData(utf8.constData(), static_cast<int>(utf8.size())) != utf8.size())
        {
            setError(errorOut, QStringLiteral("Failed to write PEX string table entry"));
            return false;
        }
    }
    return true;
}

class StringTableBuilder
{
public:
    bool intern(const QString& value, quint16& indexOut, QString* errorOut)
    {
        const auto it = m_indices.constFind(value);
        if (it != m_indices.constEnd())
        {
            indexOut = it.value();
            return true;
        }

        const QByteArray utf8 = value.toUtf8();
        if (utf8.size() > kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX string exceeds 65535 UTF-8 bytes"));
            return false;
        }
        if (m_entries.size() >= kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX string table exceeds 65535 entries"));
            return false;
        }

        const quint16 idx = static_cast<quint16>(m_entries.size());
        m_entries.append(utf8);
        m_indices.insert(value, idx);
        indexOut = idx;
        return true;
    }

    bool write(QDataStream& stream, QString* errorOut) const
    {
        if (m_entries.size() > kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX string table count exceeds uint16 range"));
            return false;
        }
        stream << static_cast<quint16>(m_entries.size());
        for (const QByteArray& entry : m_entries)
        {
            if (!writeU16StringBytes(stream, entry, errorOut))
                return false;
        }
        return true;
    }

private:
    QHash<QString, quint16> m_indices;
    QVector<QByteArray> m_entries;
};

void writeWStringLE(QDataStream& stream, const QString& str)
{
    QByteArray utf8 = str.toUtf8();
    if (utf8.size() > kMaxU16)
        utf8.truncate(kMaxU16);
    stream << static_cast<quint16>(utf8.size());
    if (!utf8.isEmpty())
        stream.writeRawData(utf8.constData(), static_cast<int>(utf8.size()));
}

} // namespace

quint8 PexWriter::opcodeCallMethod()
{
    return kOpCallMethod;
}

quint8 PexWriter::opcodeCallStatic()
{
    return kOpCallStatic;
}

quint8 PexWriter::opcodeReturn()
{
    return kOpReturn;
}

QByteArray PexWriter::buildPex(const PexScriptSpec& spec, QString* errorOut)
{
    if (errorOut)
        errorOut->clear();

    if (spec.scriptName.isEmpty())
    {
        setError(errorOut, QStringLiteral("PEX script name cannot be empty"));
        return QByteArray();
    }

    if (spec.functions.size() > kMaxU16)
    {
        setError(errorOut, QStringLiteral("PEX function count exceeds 65535"));
        return QByteArray();
    }

    const QString sourceFile = spec.sourceFileName.isEmpty()
        ? (spec.scriptName + QStringLiteral(".psc"))
        : spec.sourceFileName;

    // Build the object payload first so every referenced string is interned
    // into the string table before serializing the header and string table.
    StringTableBuilder strings;
    quint16 objectNameIdx = 0;
    quint16 parentClassIdx = 0;
    quint16 emptyStrIdx = 0;
    quint16 noneTypeIdx = 0;

    if (!strings.intern(spec.scriptName, objectNameIdx, errorOut)
        || !strings.intern(spec.parentClass, parentClassIdx, errorOut)
        || !strings.intern(QString(), emptyStrIdx, errorOut)
        || !strings.intern(QStringLiteral("None"), noneTypeIdx, errorOut))
    {
        return QByteArray();
    }

    QByteArray objectPayload;
    QDataStream objStream(&objectPayload, QIODevice::WriteOnly);
    objStream.setByteOrder(QDataStream::BigEndian);
    objStream.setFloatingPointPrecision(QDataStream::SinglePrecision);

    objStream << parentClassIdx;
    objStream << emptyStrIdx;             // docString
    objStream << static_cast<quint32>(0); // userFlags
    objStream << emptyStrIdx;             // autoStateName
    objStream << static_cast<quint16>(0); // numVariables
    objStream << static_cast<quint16>(0); // numProperties
    objStream << static_cast<quint16>(1); // numStates (default empty state only)

    // Default state ""
    objStream << emptyStrIdx; // state name
    objStream << static_cast<quint16>(spec.functions.size());

    for (const PexFunction& fn : spec.functions)
    {
        if (fn.name.isEmpty())
        {
            setError(errorOut, QStringLiteral("PEX function name cannot be empty"));
            return QByteArray();
        }
        if (fn.params.size() > kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX function '%1' parameter count exceeds 65535").arg(fn.name));
            return QByteArray();
        }
        if (fn.locals.size() > kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX function '%1' local variable count exceeds 65535").arg(fn.name));
            return QByteArray();
        }
        if (fn.instructions.size() > kMaxU16)
        {
            setError(errorOut, QStringLiteral("PEX function '%1' instruction count exceeds 65535").arg(fn.name));
            return QByteArray();
        }

        quint16 fnNameIdx = 0;
        quint16 retTypeIdx = noneTypeIdx;
        if (!strings.intern(fn.name, fnNameIdx, errorOut))
            return QByteArray();
        if (!fn.returnType.isEmpty() && !strings.intern(fn.returnType, retTypeIdx, errorOut))
            return QByteArray();

        objStream << fnNameIdx;
        objStream << retTypeIdx;
        objStream << emptyStrIdx;             // docString
        objStream << static_cast<quint32>(0); // userFlags
        objStream << static_cast<quint8>(0);  // flags (non-global, non-native)

        objStream << static_cast<quint16>(fn.params.size());
        for (const auto& param : fn.params)
        {
            quint16 pNameIdx = 0;
            quint16 pTypeIdx = 0;
            if (!strings.intern(param.first, pNameIdx, errorOut)
                || !strings.intern(param.second, pTypeIdx, errorOut))
            {
                return QByteArray();
            }
            objStream << pNameIdx << pTypeIdx;
        }

        objStream << static_cast<quint16>(fn.locals.size());
        for (const auto& local : fn.locals)
        {
            quint16 lNameIdx = 0;
            quint16 lTypeIdx = 0;
            if (!strings.intern(local.first, lNameIdx, errorOut)
                || !strings.intern(local.second, lTypeIdx, errorOut))
            {
                return QByteArray();
            }
            objStream << lNameIdx << lTypeIdx;
        }

        objStream << static_cast<quint16>(fn.instructions.size());
        for (const PexInstr& instr : fn.instructions)
        {
            objStream << instr.opcode;
            for (const PexArg& arg : instr.args)
            {
                switch (arg.type)
                {
                case PexArg::Null:
                    objStream << static_cast<quint8>(PexArg::Null);
                    break;
                case PexArg::Ident:
                case PexArg::String:
                {
                    quint16 strIdx = 0;
                    if (!strings.intern(arg.strVal, strIdx, errorOut))
                        return QByteArray();
                    objStream << static_cast<quint8>(arg.type) << strIdx;
                    break;
                }
                case PexArg::Int:
                    objStream << static_cast<quint8>(PexArg::Int) << arg.intVal;
                    break;
                case PexArg::Float:
                    objStream << static_cast<quint8>(PexArg::Float) << arg.floatVal;
                    break;
                case PexArg::Bool:
                    objStream << static_cast<quint8>(PexArg::Bool)
                              << static_cast<quint8>(arg.boolVal ? 1u : 0u);
                    break;
                default:
                    setError(errorOut,
                             QStringLiteral("Unsupported PEX instruction argument type %1")
                                 .arg(static_cast<int>(arg.type)));
                    return QByteArray();
                }
            }
        }
    }

    if (objStream.status() != QDataStream::Ok)
    {
        setError(errorOut, QStringLiteral("Failed to serialize PEX object payload"));
        return QByteArray();
    }

    // Per UESP Compiled Script File Format, the object uint32 size field
    // includes its own 4 bytes in addition to the object payload.
    const quint64 objectDataSize = static_cast<quint64>(objectPayload.size()) + 4u;
    if (objectDataSize > kMaxU32)
    {
        setError(errorOut, QStringLiteral("PEX object data size exceeds uint32 range"));
        return QByteArray();
    }

    const qint64 nowSecs = QDateTime::currentSecsSinceEpoch();
    const quint64 compilationTime = nowSecs > 0 ? static_cast<quint64>(nowSecs) : 0u;

    QByteArray out;
    QDataStream stream(&out, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::BigEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);

    // Header
    stream << kPexMagic;
    stream << kPexMajorVersion;
    stream << kPexMinorVersion;
    stream << spec.gameId;
    stream << compilationTime;
    if (!writeU16String(stream, sourceFile, QStringLiteral("PEX source file name"), errorOut)
        || !writeU16String(stream, spec.author, QStringLiteral("PEX user name"), errorOut)
        || !writeU16String(stream, spec.machine, QStringLiteral("PEX machine name"), errorOut))
    {
        return QByteArray();
    }

    // String table
    if (!strings.write(stream, errorOut))
        return QByteArray();

    // Debug info (absent) and user flags (none)
    stream << static_cast<quint8>(0);  // hasDebugInfo
    stream << static_cast<quint16>(0); // numUserFlags

    // Objects (single script object)
    stream << static_cast<quint16>(1); // numObjects
    stream << objectNameIdx;
    stream << static_cast<quint32>(objectDataSize);
    if (!objectPayload.isEmpty())
    {
        if (stream.writeRawData(objectPayload.constData(), static_cast<int>(objectPayload.size()))
            != objectPayload.size())
        {
            setError(errorOut, QStringLiteral("Failed to append PEX object payload"));
            return QByteArray();
        }
    }

    if (stream.status() != QDataStream::Ok)
    {
        setError(errorOut, QStringLiteral("Failed to finalize PEX binary stream"));
        return QByteArray();
    }

    return out;
}

bool PexWriter::savePexFile(const QString& path, const PexScriptSpec& spec, QString* errorOut)
{
    if (path.isEmpty())
    {
        setError(errorOut, QStringLiteral("PEX output path cannot be empty"));
        return false;
    }

    const QByteArray bytes = buildPex(spec, errorOut);
    if (bytes.isEmpty())
        return false;

    const QFileInfo fi(path);
    const QString dirPath = fi.absolutePath();
    if (!dirPath.isEmpty())
    {
        QDir dir(dirPath);
        if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
        {
            setError(errorOut, QStringLiteral("Failed to create output directory: %1").arg(dirPath));
            return false;
        }
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
    {
        setError(errorOut, QStringLiteral("Failed to open PEX file '%1': %2").arg(path, file.errorString()));
        return false;
    }

    if (file.write(bytes) != bytes.size())
    {
        const QString err = file.errorString();
        file.cancelWriting();
        setError(errorOut, QStringLiteral("Failed to write PEX file '%1': %2").arg(path, err));
        return false;
    }

    if (!file.commit())
    {
        setError(errorOut, QStringLiteral("Failed to commit PEX file '%1': %2").arg(path, file.errorString()));
        return false;
    }

    return true;
}

VmadData PexWriter::buildTopicInfoFragmentVmad(
    const QString& scriptName,
    const QString& fragmentFuncName,
    qint16 version,
    qint16 objectFormat)
{
    VmadData vmad;
    vmad.version = version;
    vmad.objectFormat = objectFormat;

    if (scriptName.isEmpty())
        return vmad;

    AttachedScript script;
    script.scriptName = scriptName;
    script.status = 0; // Local
    vmad.scripts.append(script);

    // Skyrim LE/SE INFO (TopicInfo) VMAD ScriptFragments tail (little-endian):
    //   int8   unknown = 2              (Extra Bind Data Version)
    //   uint8  flags                    (0x01 = OnBegin, 0x02 = OnEnd)
    //   string fileName                 (uint16 length + UTF-8 bytes, no NUL)
    //   For each set flag bit (Begin, then End; no uint16 fragmentCount field):
    //     int8   unknown2 = 1           (Extra Bind Data Version)
    //     string scriptName             (uint16 length + UTF-8 bytes, no NUL)
    //     string fragmentName           (uint16 length + UTF-8 bytes, no NUL)
    QByteArray tail;
    QDataStream stream(&tail, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);

    const quint8 flags = fragmentFuncName.isEmpty() ? 0u : kInfoFragmentFlagEnd;
    stream << kInfoFragmentBindVersion;
    stream << flags;
    writeWStringLE(stream, scriptName);

    if (flags & kInfoFragmentFlagEnd)
    {
        stream << kInfoFragmentEntryVersion;
        writeWStringLE(stream, scriptName);
        writeWStringLE(stream, fragmentFuncName);
    }

    vmad.rawTail = tail;
    return vmad;
}

} // namespace Papyrus
