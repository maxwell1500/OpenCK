#include "pexwriter.hpp"

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QSaveFile>
#include <QSet>
#include <limits>

namespace Papyrus {

namespace {

constexpr quint32 kPexMagic = 0xFA57C0DEu;
constexpr quint8 kPexMajorVersion = 3u;
constexpr quint8 kPexMinorVersion = 2u;

// Verified Skyrim LE/SE Papyrus PEX 3.2 opcodes (UESP Compiled Script File Format):
// 0x00 NOP, 0x01..0x09 IADD..IMOD, 0x0A NOT, 0x0B INEG, 0x0C FNEG,
// 0x0D ASSIGN, 0x0E CAST, 0x0F..0x13 CMP_EQ..CMP_GTE,
// 0x14 JMP, 0x15 JMPT, 0x16 JMPF,
// 0x17 CALLMETHOD, 0x18 CALLPARENT, 0x19 CALLSTATIC, 0x1A RETURN,
// 0x1B STRCAT, 0x1C PROPGET, 0x1D PROPSET
constexpr quint8 kOpCallMethod = 0x17u;
constexpr quint8 kOpCallStatic = 0x19u;
constexpr quint8 kOpReturn = 0x1Au;
constexpr quint8 kOpPropGet = 0x1Cu;

// PEX property flags (UESP Compiled Script File Format):
// 0x01 = read, 0x02 = write, 0x04 = autovar (followed by uint16 autoVarNameIdx)
constexpr quint8 kPropFlagRead = 0x01u;
constexpr quint8 kPropFlagWrite = 0x02u;
constexpr quint8 kPropFlagAutoVar = 0x04u;
constexpr quint8 kPropFlagAutoReadWrite = kPropFlagRead | kPropFlagWrite | kPropFlagAutoVar; // 0x07

// PEX VariableData type tag for Null/None initial value
constexpr quint8 kVarDataNull = 0u;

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

PexArg makeIdentArg(const QString& ident)
{
    PexArg a;
    a.type = PexArg::Ident;
    a.strVal = ident;
    return a;
}

PexArg makeStringArg(const QString& value)
{
    PexArg a;
    a.type = PexArg::String;
    a.strVal = value;
    return a;
}

PexArg makeIntArg(qint32 value)
{
    PexArg a;
    a.type = PexArg::Int;
    a.intVal = value;
    return a;
}

PexArg makeFloatArg(float value)
{
    PexArg a;
    a.type = PexArg::Float;
    a.floatVal = value;
    return a;
}

PexArg makeBoolArg(bool value)
{
    PexArg a;
    a.type = PexArg::Bool;
    a.boolVal = value;
    return a;
}

PexArg makeNullArg()
{
    PexArg a;
    a.type = PexArg::Null;
    return a;
}

QString sanitizePapyrusIdent(const QString& raw)
{
    QString out;
    out.reserve(raw.size() + 1);
    for (const QChar ch : raw)
    {
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
            || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
            || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || ch == QLatin1Char('_'))
        {
            out.append(ch);
        }
        else
        {
            out.append(QLatin1Char('_'));
        }
    }
    if (out.isEmpty())
        return QStringLiteral("Prop");
    if (out[0].isDigit())
        out.prepend(QLatin1Char('_'));
    return out;
}

QString escapePapyrusString(const QString& s)
{
    QString out;
    out.reserve(s.size());
    for (const QChar ch : s)
    {
        if (ch == QLatin1Char('\\'))
            out.append(QStringLiteral("\\\\"));
        else if (ch == QLatin1Char('"'))
            out.append(QStringLiteral("\\\""));
        else if (ch == QLatin1Char('\n'))
            out.append(QStringLiteral("\\n"));
        else if (ch == QLatin1Char('\r'))
            continue;
        else if (ch == QLatin1Char('\t'))
            out.append(QStringLiteral("\\t"));
        else
            out.append(ch);
    }
    return out;
}

QString formatPapyrusFloat(float value)
{
    QString text = QString::number(static_cast<double>(value), 'g', 7);
    if (!text.contains(QLatin1Char('.')) && !text.contains(QLatin1Char('e'), Qt::CaseInsensitive))
        text.append(QStringLiteral(".0"));
    return text;
}

QString stripInlineComment(const QString& line)
{
    bool inString = false;
    bool escaped = false;
    for (int i = 0; i < line.size(); ++i)
    {
        const QChar ch = line[i];
        if (inString)
        {
            if (escaped)
                escaped = false;
            else if (ch == QLatin1Char('\\'))
                escaped = true;
            else if (ch == QLatin1Char('"'))
                inString = false;
        }
        else
        {
            if (ch == QLatin1Char('"'))
                inString = true;
            else if (ch == QLatin1Char(';'))
                return line.left(i);
        }
    }
    return line;
}

bool splitCallArgs(const QString& argsText, QStringList& argsOut, QString& errorOut)
{
    argsOut.clear();
    const QString trimmed = argsText.trimmed();
    if (trimmed.isEmpty())
        return true;

    QString current;
    bool inString = false;
    bool escaped = false;

    for (int i = 0; i < trimmed.size(); ++i)
    {
        const QChar ch = trimmed[i];
        if (inString)
        {
            current.append(ch);
            if (escaped)
                escaped = false;
            else if (ch == QLatin1Char('\\'))
                escaped = true;
            else if (ch == QLatin1Char('"'))
                inString = false;
        }
        else if (ch == QLatin1Char('"'))
        {
            inString = true;
            current.append(ch);
        }
        else if (ch == QLatin1Char(','))
        {
            argsOut.append(current.trimmed());
            current.clear();
        }
        else
        {
            current.append(ch);
        }
    }

    if (inString || escaped)
    {
        errorOut = QStringLiteral("unterminated string literal");
        return false;
    }

    argsOut.append(current.trimmed());
    return true;
}

bool parseStringLiteral(const QString& token, QString& valueOut)
{
    if (token.size() < 2 || token.front() != QLatin1Char('"') || token.back() != QLatin1Char('"'))
        return false;

    valueOut.clear();
    valueOut.reserve(token.size() - 2);
    for (int i = 1; i < token.size() - 1; ++i)
    {
        const QChar ch = token[i];
        if (ch == QLatin1Char('\\'))
        {
            if (i + 1 >= token.size() - 1)
                return false;
            const QChar next = token[++i];
            if (next == QLatin1Char('"'))
                valueOut.append(QLatin1Char('"'));
            else if (next == QLatin1Char('\\'))
                valueOut.append(QLatin1Char('\\'));
            else if (next == QLatin1Char('n'))
                valueOut.append(QLatin1Char('\n'));
            else if (next == QLatin1Char('t'))
                valueOut.append(QLatin1Char('\t'));
            else
                valueOut.append(next);
        }
        else if (ch == QLatin1Char('"'))
        {
            return false;
        }
        else
        {
            valueOut.append(ch);
        }
    }
    return true;
}

bool parseStatementCall(const QString& line, QString& callNameOut, QStringList& argsOut, QString& errorOut)
{
    const int openIdx = line.indexOf(QLatin1Char('('));
    if (openIdx <= 0 || !line.endsWith(QLatin1Char(')')))
    {
        errorOut = QStringLiteral("expected Function(args) call syntax");
        return false;
    }
    callNameOut = line.left(openIdx).trimmed();
    if (callNameOut.isEmpty())
    {
        errorOut = QStringLiteral("missing function name");
        return false;
    }
    const QString argsText = line.mid(openIdx + 1, line.size() - openIdx - 2);
    return splitCallArgs(argsText, argsOut, errorOut);
}

const FragmentBinding* findBinding(const QVector<FragmentBinding>& bindings, const QString& editorId)
{
    for (const FragmentBinding& b : bindings)
    {
        if (b.editorId.compare(editorId, Qt::CaseInsensitive) == 0)
            return &b;
    }
    return nullptr;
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

quint8 PexWriter::opcodePropGet()
{
    return kOpPropGet;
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

    // Resolve effective variables (caller-supplied + auto-generated backing variables for properties)
    QVector<PexVariable> effectiveVariables = spec.variables;
    QSet<QString> existingVarKeys;
    existingVarKeys.reserve(effectiveVariables.size() + spec.properties.size());
    for (const PexVariable& var : effectiveVariables)
    {
        if (var.name.isEmpty())
        {
            setError(errorOut, QStringLiteral("PEX variable name cannot be empty"));
            return QByteArray();
        }
        if (var.typeName.isEmpty())
        {
            setError(errorOut, QStringLiteral("PEX variable '%1' type cannot be empty").arg(var.name));
            return QByteArray();
        }
        existingVarKeys.insert(var.name.toLower());
    }

    QVector<QString> resolvedAutoVarNames;
    resolvedAutoVarNames.reserve(spec.properties.size());
    for (const PexProperty& prop : spec.properties)
    {
        if (prop.name.isEmpty())
        {
            setError(errorOut, QStringLiteral("PEX property name cannot be empty"));
            return QByteArray();
        }
        if (prop.typeName.isEmpty())
        {
            setError(errorOut, QStringLiteral("PEX property '%1' type cannot be empty").arg(prop.name));
            return QByteArray();
        }

        const QString autoVarName = prop.autoVarName.isEmpty()
            ? (QStringLiteral("::") + prop.name + QStringLiteral("_var"))
            : prop.autoVarName;
        resolvedAutoVarNames.append(autoVarName);

        const QString key = autoVarName.toLower();
        if (!existingVarKeys.contains(key))
        {
            existingVarKeys.insert(key);
            effectiveVariables.append(PexVariable{ autoVarName, prop.typeName });
        }
    }

    if (effectiveVariables.size() > kMaxU16)
    {
        setError(errorOut, QStringLiteral("PEX variable count exceeds 65535"));
        return QByteArray();
    }
    if (spec.properties.size() > kMaxU16)
    {
        setError(errorOut, QStringLiteral("PEX property count exceeds 65535"));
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

    // Variables: nameIdx:u16, typeIdx:u16, userFlags:u32, VariableData initialValue (Null = 0)
    objStream << static_cast<quint16>(effectiveVariables.size());
    for (const PexVariable& var : effectiveVariables)
    {
        quint16 vNameIdx = 0;
        quint16 vTypeIdx = 0;
        if (!strings.intern(var.name, vNameIdx, errorOut)
            || !strings.intern(var.typeName, vTypeIdx, errorOut))
        {
            return QByteArray();
        }
        objStream << vNameIdx;
        objStream << vTypeIdx;
        objStream << static_cast<quint32>(0); // userFlags
        objStream << kVarDataNull;            // VariableData initial value = None/Null
    }

    // Properties: nameIdx:u16, typeIdx:u16, docStringIdx:u16, userFlags:u32, flags:u8 (0x07), autoVarNameIdx:u16
    objStream << static_cast<quint16>(spec.properties.size());
    for (int i = 0; i < spec.properties.size(); ++i)
    {
        const PexProperty& prop = spec.properties[i];
        quint16 pNameIdx = 0;
        quint16 pTypeIdx = 0;
        quint16 pAutoVarIdx = 0;
        if (!strings.intern(prop.name, pNameIdx, errorOut)
            || !strings.intern(prop.typeName, pTypeIdx, errorOut)
            || !strings.intern(resolvedAutoVarNames[i], pAutoVarIdx, errorOut))
        {
            return QByteArray();
        }
        objStream << pNameIdx;
        objStream << pTypeIdx;
        objStream << emptyStrIdx;             // docString
        objStream << static_cast<quint32>(0); // userFlags
        objStream << kPropFlagAutoReadWrite;  // 0x07 = read | write | autovar
        objStream << pAutoVarIdx;             // present because flags & 0x04
    }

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

CompiledFragmentResult PexWriter::compileTopicInfoFragment(
    const QString& scriptName,
    const QString& fragmentFuncName,
    const QString& fragmentSource,
    const QVector<FragmentBinding>& bindings,
    quint16 gameId,
    const QString& author)
{
    CompiledFragmentResult result;
    const QString effectiveFuncName = fragmentFuncName.isEmpty()
        ? QStringLiteral("Fragment_0")
        : fragmentFuncName;

    result.pexSpec.gameId = gameId;
    result.pexSpec.scriptName = scriptName;
    result.pexSpec.parentClass = QStringLiteral("TopicInfo");
    result.pexSpec.sourceFileName = scriptName.isEmpty()
        ? QString()
        : (scriptName + QStringLiteral(".psc"));
    result.pexSpec.author = author.isEmpty() ? QStringLiteral("OpenCK") : author;
    result.pexSpec.machine = QStringLiteral("OpenCK");

    result.vmad = buildTopicInfoFragmentVmad(scriptName, effectiveFuncName, 5, 2);
    if (scriptName.isEmpty())
    {
        result.warnings.append(QStringLiteral("Fragment script name cannot be empty"));
        return result;
    }

    PexFunction fn;
    fn.name = effectiveFuncName;
    fn.returnType = QStringLiteral("None");
    fn.params.append({ QStringLiteral("akSpeakerRef"), QStringLiteral("ObjectReference") });

    QHash<QString, int> propIndexByEditorId;
    QSet<QString> boundPropKeys;
    QStringList pscBodyLines;
    bool needsTempActor = false;
    bool needsTempBool = false;

    auto ensureObjectProperty = [&](const QString& targetEditorId, const QString& defaultType) -> QString {
        const QString key = targetEditorId.toLower();
        const auto existingIt = propIndexByEditorId.constFind(key);
        if (existingIt != propIndexByEditorId.constEnd())
        {
            const PexProperty& existingProp = result.pexSpec.properties[existingIt.value()];
            return existingProp.autoVarName;
        }

        const FragmentBinding* binding = findBinding(bindings, targetEditorId);
        QString propName;
        QString propType = defaultType;
        if (binding)
        {
            propName = sanitizePapyrusIdent(binding->propertyName.isEmpty() ? binding->editorId : binding->propertyName);
            if (!binding->typeName.isEmpty())
                propType = binding->typeName;
        }
        else
        {
            propName = sanitizePapyrusIdent(targetEditorId);
            result.warnings.append(
                QStringLiteral("No FragmentBinding found for '%1'; property '%2' will not be bound in VMAD")
                    .arg(targetEditorId, propName));
        }

        // Reuse existing property if another editorId sanitized to the same property name only if unbound;
        // otherwise ensure unique identifier so two distinct FormIDs never collide.
        QSet<QString> usedPropNames;
        for (const PexProperty& p : result.pexSpec.properties)
            usedPropNames.insert(p.name.toLower());
        if (usedPropNames.contains(propName.toLower()))
        {
            int suffix = 2;
            QString candidate;
            do
            {
                candidate = QStringLiteral("%1_%2").arg(propName).arg(suffix++);
            } while (usedPropNames.contains(candidate.toLower()));
            propName = candidate;
        }

        const QString autoVarName = QStringLiteral("::") + propName + QStringLiteral("_var");
        PexProperty prop;
        prop.name = propName;
        prop.typeName = propType;
        prop.autoVarName = autoVarName;

        const int idx = result.pexSpec.properties.size();
        result.pexSpec.properties.append(prop);
        result.pexSpec.variables.append(PexVariable{ autoVarName, propType });
        propIndexByEditorId.insert(key, idx);

        if (binding && !result.vmad.scripts.isEmpty() && !boundPropKeys.contains(propName.toLower()))
        {
            ScriptProperty vmadProp;
            vmadProp.name = propName;
            vmadProp.type = ScriptProperty::Object;
            vmadProp.status = 1; // Edited
            vmadProp.objectVal.alias = 0;
            vmadProp.objectVal.unused = 0xFFFF;
            vmadProp.objectVal.formId = binding->formId;
            result.vmad.scripts[0].properties.append(vmadProp);
            boundPropKeys.insert(propName.toLower());
        }

        return autoVarName;
    };

    const QString tempActor = QStringLiteral("::temp_actor");
    const QString tempBool = QStringLiteral("::temp_bool");
    const QString noneVar = QStringLiteral("::nonevar");

    const QStringList lines = fragmentSource.split(QLatin1Char('\n'));
    for (int lineIdx = 0; lineIdx < lines.size(); ++lineIdx)
    {
        const QString rawLine = lines[lineIdx].trimmed();
        if (rawLine.isEmpty() || rawLine.startsWith(QLatin1Char(';')))
            continue;

        const QString stmt = stripInlineComment(rawLine).trimmed();
        if (stmt.isEmpty())
            continue;

        QString callName;
        QStringList args;
        QString parseErr;
        if (!parseStatementCall(stmt, callName, args, parseErr))
        {
            result.warnings.append(
                QStringLiteral("Line %1: unsupported fragment statement '%2' (%3)")
                    .arg(lineIdx + 1)
                    .arg(stmt, parseErr));
            continue;
        }

        if (callName.compare(QStringLiteral("SetStage"), Qt::CaseInsensitive) == 0)
        {
            QString questId;
            bool okInt = false;
            const qint32 stage = (args.size() == 2) ? args[1].toInt(&okInt, 10) : 0;
            if (args.size() != 2 || !parseStringLiteral(args[0], questId) || questId.isEmpty() || !okInt)
            {
                result.warnings.append(
                    QStringLiteral("Line %1: invalid SetStage syntax '%2'; expected SetStage(\"<quest>\", <int>)")
                        .arg(lineIdx + 1)
                        .arg(stmt));
                continue;
            }

            const QString autoVar = ensureObjectProperty(questId, QStringLiteral("Quest"));
            const QString propName = result.pexSpec.properties[propIndexByEditorId.value(questId.toLower())].name;
            needsTempBool = true;

            PexInstr callInstr;
            callInstr.opcode = kOpCallMethod;
            callInstr.args = {
                makeIdentArg(QStringLiteral("SetStage")),
                makeIdentArg(autoVar),
                makeIdentArg(tempBool),
                makeIntArg(1),
                makeIntArg(stage)
            };
            fn.instructions.append(callInstr);
            pscBodyLines.append(QStringLiteral("%1.SetStage(%2)").arg(propName).arg(stage));
        }
        else if (callName.compare(QStringLiteral("AddItem"), Qt::CaseInsensitive) == 0
                 || callName.compare(QStringLiteral("RemoveItem"), Qt::CaseInsensitive) == 0)
        {
            const bool isAdd = (callName.compare(QStringLiteral("AddItem"), Qt::CaseInsensitive) == 0);
            const QString methodName = isAdd ? QStringLiteral("AddItem") : QStringLiteral("RemoveItem");

            QString itemId;
            bool okInt = false;
            const qint32 count = (args.size() == 2) ? args[1].toInt(&okInt, 10) : 0;
            if (args.size() != 2 || !parseStringLiteral(args[0], itemId) || itemId.isEmpty() || !okInt)
            {
                result.warnings.append(
                    QStringLiteral("Line %1: invalid %2 syntax '%3'; expected %2(\"<item>\", <int>)")
                        .arg(lineIdx + 1)
                        .arg(methodName, stmt));
                continue;
            }

            const QString autoVar = ensureObjectProperty(itemId, QStringLiteral("Form"));
            const QString propName = result.pexSpec.properties[propIndexByEditorId.value(itemId.toLower())].name;
            needsTempActor = true;

            PexInstr getPlayer;
            getPlayer.opcode = kOpCallStatic;
            getPlayer.args = {
                makeIdentArg(QStringLiteral("Game")),
                makeIdentArg(QStringLiteral("GetPlayer")),
                makeIdentArg(tempActor),
                makeIntArg(0)
            };
            fn.instructions.append(getPlayer);

            PexInstr itemCall;
            itemCall.opcode = kOpCallMethod;
            itemCall.args = {
                makeIdentArg(methodName),
                makeIdentArg(tempActor),
                makeIdentArg(noneVar),
                makeIntArg(3),
                makeIdentArg(autoVar),
                makeIntArg(count),
                makeBoolArg(false)
            };
            fn.instructions.append(itemCall);
            pscBodyLines.append(QStringLiteral("Game.GetPlayer().%1(%2, %3, false)")
                                    .arg(methodName, propName)
                                    .arg(count));
        }
        else if (callName.compare(QStringLiteral("ShowMessage"), Qt::CaseInsensitive) == 0
                 || callName.compare(QStringLiteral("Debug.Notification"), Qt::CaseInsensitive) == 0)
        {
            QString text;
            if (args.size() != 1 || !parseStringLiteral(args[0], text))
            {
                result.warnings.append(
                    QStringLiteral("Line %1: invalid %2 syntax '%3'; expected %2(\"<text>\")")
                        .arg(lineIdx + 1)
                        .arg(callName, stmt));
                continue;
            }

            PexInstr notify;
            notify.opcode = kOpCallStatic;
            notify.args = {
                makeIdentArg(QStringLiteral("Debug")),
                makeIdentArg(QStringLiteral("Notification")),
                makeIdentArg(noneVar),
                makeIntArg(1),
                makeStringArg(text)
            };
            fn.instructions.append(notify);
            pscBodyLines.append(QStringLiteral("Debug.Notification(\"%1\")")
                                    .arg(escapePapyrusString(text)));
        }
        else if (callName.compare(QStringLiteral("ModActorValue"), Qt::CaseInsensitive) == 0)
        {
            QString statName;
            bool okFloat = false;
            const float amount = (args.size() == 2) ? args[1].toFloat(&okFloat) : 0.0f;
            if (args.size() != 2 || !parseStringLiteral(args[0], statName) || statName.isEmpty() || !okFloat)
            {
                result.warnings.append(
                    QStringLiteral("Line %1: invalid ModActorValue syntax '%2'; expected ModActorValue(\"<stat>\", <float>)")
                        .arg(lineIdx + 1)
                        .arg(stmt));
                continue;
            }

            needsTempActor = true;

            PexInstr getPlayer;
            getPlayer.opcode = kOpCallStatic;
            getPlayer.args = {
                makeIdentArg(QStringLiteral("Game")),
                makeIdentArg(QStringLiteral("GetPlayer")),
                makeIdentArg(tempActor),
                makeIntArg(0)
            };
            fn.instructions.append(getPlayer);

            PexInstr modAv;
            modAv.opcode = kOpCallMethod;
            modAv.args = {
                makeIdentArg(QStringLiteral("ModActorValue")),
                makeIdentArg(tempActor),
                makeIdentArg(noneVar),
                makeIntArg(2),
                makeStringArg(statName),
                makeFloatArg(amount)
            };
            fn.instructions.append(modAv);
            pscBodyLines.append(QStringLiteral("Game.GetPlayer().ModActorValue(\"%1\", %2)")
                                    .arg(escapePapyrusString(statName), formatPapyrusFloat(amount)));
        }
        else
        {
            result.warnings.append(
                QStringLiteral("Line %1: unrecognized fragment statement '%2'")
                    .arg(lineIdx + 1)
                    .arg(stmt));
        }
    }

    if (needsTempBool)
        fn.locals.append({ tempBool, QStringLiteral("Bool") });
    if (needsTempActor)
        fn.locals.append({ tempActor, QStringLiteral("Actor") });

    PexInstr retInstr;
    retInstr.opcode = kOpReturn;
    retInstr.args = { makeNullArg() };
    fn.instructions.append(retInstr);

    result.pexSpec.functions.append(fn);

    QStringList pscLines;
    pscLines.append(QStringLiteral("Scriptname %1 Extends TopicInfo Hidden").arg(scriptName));
    pscLines.append(QString());
    if (!result.pexSpec.properties.isEmpty())
    {
        for (const PexProperty& prop : result.pexSpec.properties)
            pscLines.append(QStringLiteral("%1 Property %2 Auto").arg(prop.typeName, prop.name));
        pscLines.append(QString());
    }
    pscLines.append(QStringLiteral("Function %1(ObjectReference akSpeakerRef)").arg(effectiveFuncName));
    pscLines.append(QStringLiteral(";BEGIN CODE"));
    for (const QString& bodyLine : pscBodyLines)
        pscLines.append(bodyLine);
    pscLines.append(QStringLiteral(";END CODE"));
    pscLines.append(QStringLiteral("EndFunction"));
    result.pscSource = pscLines.join(QLatin1Char('\n')) + QLatin1Char('\n');

    return result;
}

} // namespace Papyrus
