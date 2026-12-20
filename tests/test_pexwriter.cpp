#include <QtTest>
#include <QDataStream>
#include <QIODevice>
#include <QVector>
#include <cmath>

#include "esm/pexwriter.hpp"
#include "esm/vmad.hpp"

namespace {

struct ParsedArg
{
    quint8 type = 0;
    QString strVal;
    qint32 intVal = 0;
    float floatVal = 0.0f;
    bool boolVal = false;
};

struct ParsedInstr
{
    quint8 opcode = 0;
    QVector<ParsedArg> args;
};

struct ParsedFunction
{
    QString name;
    QString returnType;
    QString docString;
    quint32 userFlags = 0;
    quint8 flags = 0;
    QVector<QPair<QString, QString>> params;
    QVector<QPair<QString, QString>> locals;
    QVector<ParsedInstr> instructions;
};

struct ParsedVariable
{
    QString name;
    QString typeName;
    quint32 userFlags = 0;
    quint8 initialValueType = 0;
};

struct ParsedProperty
{
    QString name;
    QString typeName;
    QString docString;
    quint32 userFlags = 0;
    quint8 flags = 0;
    QString autoVarName;
};

struct ParsedPex
{
    quint32 magic = 0;
    quint8 major = 0;
    quint8 minor = 0;
    quint16 gameId = 0;
    quint64 compilationTime = 0;
    QString sourceFile;
    QString userName;
    QString machineName;
    QVector<QString> strings;
    quint8 hasDebugInfo = 0;
    quint16 numUserFlags = 0;
    QString objectName;
    quint32 objectDataSize = 0;
    quint32 actualObjectPayloadSize = 0;
    QString parentClass;
    QString objectDocString;
    quint32 objectUserFlags = 0;
    QString autoStateName;
    QVector<ParsedVariable> variables;
    QVector<ParsedProperty> properties;
    QString stateName;
    QVector<ParsedFunction> functions;
    bool atExactEof = false;
};

bool readU16Utf8NoNul(QDataStream& s, QString& out, QString& err)
{
    quint16 len = 0;
    s >> len;
    if (s.status() != QDataStream::Ok)
    {
        err = QStringLiteral("Failed to read uint16 string length");
        return false;
    }
    QByteArray raw(len, '\0');
    if (len > 0 && s.readRawData(raw.data(), len) != len)
    {
        err = QStringLiteral("Truncated uint16 string payload");
        return false;
    }
    if (raw.contains('\0'))
    {
        err = QStringLiteral("PEX string contains embedded NUL byte");
        return false;
    }
    out = QString::fromUtf8(raw);
    return true;
}

bool readStrRef(QDataStream& s, const QVector<QString>& strings, QString& out, QString& err)
{
    quint16 idx = 0;
    s >> idx;
    if (s.status() != QDataStream::Ok || idx >= strings.size())
    {
        err = QStringLiteral("String table index %1 out of range (%2)").arg(idx).arg(strings.size());
        return false;
    }
    out = strings[idx];
    return true;
}

bool readArg(QDataStream& s, const QVector<QString>& strings, ParsedArg& arg, QString& err)
{
    s >> arg.type;
    if (s.status() != QDataStream::Ok)
    {
        err = QStringLiteral("Failed to read instruction arg type");
        return false;
    }
    switch (arg.type)
    {
    case Papyrus::PexArg::Null:
        return true;
    case Papyrus::PexArg::Ident:
    case Papyrus::PexArg::String:
        return readStrRef(s, strings, arg.strVal, err);
    case Papyrus::PexArg::Int:
        s >> arg.intVal;
        return s.status() == QDataStream::Ok;
    case Papyrus::PexArg::Float:
        s >> arg.floatVal;
        return s.status() == QDataStream::Ok;
    case Papyrus::PexArg::Bool:
    {
        quint8 b = 0;
        s >> b;
        arg.boolVal = (b != 0);
        return s.status() == QDataStream::Ok;
    }
    default:
        err = QStringLiteral("Unknown PEX arg type %1").arg(arg.type);
        return false;
    }
}

bool parsePex(const QByteArray& bytes, ParsedPex& out, QString& err)
{
    QDataStream s(bytes);
    s.setByteOrder(QDataStream::BigEndian);
    s.setFloatingPointPrecision(QDataStream::SinglePrecision);

    s >> out.magic >> out.major >> out.minor >> out.gameId >> out.compilationTime;
    if (!readU16Utf8NoNul(s, out.sourceFile, err)
        || !readU16Utf8NoNul(s, out.userName, err)
        || !readU16Utf8NoNul(s, out.machineName, err))
    {
        return false;
    }

    quint16 strCount = 0;
    s >> strCount;
    out.strings.reserve(strCount);
    for (quint16 i = 0; i < strCount; ++i)
    {
        QString entry;
        if (!readU16Utf8NoNul(s, entry, err))
            return false;
        out.strings.append(entry);
    }

    s >> out.hasDebugInfo >> out.numUserFlags;
    if (out.hasDebugInfo != 0 || out.numUserFlags != 0)
    {
        err = QStringLiteral("Expected no debug info and 0 user flags");
        return false;
    }

    quint16 numObjects = 0;
    s >> numObjects;
    if (numObjects != 1)
    {
        err = QStringLiteral("Expected 1 object, got %1").arg(numObjects);
        return false;
    }

    if (!readStrRef(s, out.strings, out.objectName, err))
        return false;

    const qint64 dataSizeStart = s.device()->pos();
    s >> out.objectDataSize;
    const qint64 payloadStart = s.device()->pos();
    if (payloadStart - dataSizeStart != 4)
    {
        err = QStringLiteral("Unexpected dataSize field width");
        return false;
    }

    if (!readStrRef(s, out.strings, out.parentClass, err)
        || !readStrRef(s, out.strings, out.objectDocString, err))
    {
        return false;
    }
    s >> out.objectUserFlags;
    if (!readStrRef(s, out.strings, out.autoStateName, err))
        return false;

    quint16 numVars = 0;
    s >> numVars;
    out.variables.reserve(numVars);
    for (quint16 i = 0; i < numVars; ++i)
    {
        ParsedVariable v;
        if (!readStrRef(s, out.strings, v.name, err)
            || !readStrRef(s, out.strings, v.typeName, err))
        {
            return false;
        }
        s >> v.userFlags >> v.initialValueType;
        if (v.initialValueType != 0)
        {
            err = QStringLiteral("Unexpected non-null variable initializer %1").arg(v.initialValueType);
            return false;
        }
        out.variables.append(v);
    }

    quint16 numProps = 0;
    s >> numProps;
    out.properties.reserve(numProps);
    for (quint16 i = 0; i < numProps; ++i)
    {
        ParsedProperty p;
        if (!readStrRef(s, out.strings, p.name, err)
            || !readStrRef(s, out.strings, p.typeName, err)
            || !readStrRef(s, out.strings, p.docString, err))
        {
            return false;
        }
        s >> p.userFlags >> p.flags;
        if (p.flags & 0x04u)
        {
            if (!readStrRef(s, out.strings, p.autoVarName, err))
                return false;
        }
        out.properties.append(p);
    }

    quint16 numStates = 0;
    s >> numStates;
    if (numStates != 1)
    {
        err = QStringLiteral("Expected 1 state, got %1").arg(numStates);
        return false;
    }
    if (!readStrRef(s, out.strings, out.stateName, err))
        return false;

    quint16 numFuncs = 0;
    s >> numFuncs;
    out.functions.reserve(numFuncs);
    for (quint16 i = 0; i < numFuncs; ++i)
    {
        ParsedFunction fn;
        if (!readStrRef(s, out.strings, fn.name, err)
            || !readStrRef(s, out.strings, fn.returnType, err)
            || !readStrRef(s, out.strings, fn.docString, err))
        {
            return false;
        }
        s >> fn.userFlags >> fn.flags;

        quint16 numParams = 0;
        s >> numParams;
        for (quint16 p = 0; p < numParams; ++p)
        {
            QString pn, pt;
            if (!readStrRef(s, out.strings, pn, err) || !readStrRef(s, out.strings, pt, err))
                return false;
            fn.params.append({ pn, pt });
        }

        quint16 numLocals = 0;
        s >> numLocals;
        for (quint16 l = 0; l < numLocals; ++l)
        {
            QString ln, lt;
            if (!readStrRef(s, out.strings, ln, err) || !readStrRef(s, out.strings, lt, err))
                return false;
            fn.locals.append({ ln, lt });
        }

        quint16 numInstrs = 0;
        s >> numInstrs;
        for (quint16 k = 0; k < numInstrs; ++k)
        {
            ParsedInstr instr;
            s >> instr.opcode;
            if (instr.opcode == Papyrus::PexWriter::opcodeCallMethod())
            {
                // methodName, self, dest, numArgs, args...
                for (int a = 0; a < 4; ++a)
                {
                    ParsedArg arg;
                    if (!readArg(s, out.strings, arg, err))
                        return false;
                    instr.args.append(arg);
                }
                const qint32 argc = instr.args[3].intVal;
                for (qint32 a = 0; a < argc; ++a)
                {
                    ParsedArg arg;
                    if (!readArg(s, out.strings, arg, err))
                        return false;
                    instr.args.append(arg);
                }
            }
            else if (instr.opcode == Papyrus::PexWriter::opcodeCallStatic())
            {
                // className, methodName, dest, numArgs, args...
                for (int a = 0; a < 4; ++a)
                {
                    ParsedArg arg;
                    if (!readArg(s, out.strings, arg, err))
                        return false;
                    instr.args.append(arg);
                }
                const qint32 argc = instr.args[3].intVal;
                for (qint32 a = 0; a < argc; ++a)
                {
                    ParsedArg arg;
                    if (!readArg(s, out.strings, arg, err))
                        return false;
                    instr.args.append(arg);
                }
            }
            else if (instr.opcode == Papyrus::PexWriter::opcodeReturn())
            {
                ParsedArg arg;
                if (!readArg(s, out.strings, arg, err))
                    return false;
                instr.args.append(arg);
            }
            else if (instr.opcode == Papyrus::PexWriter::opcodePropGet())
            {
                for (int a = 0; a < 3; ++a)
                {
                    ParsedArg arg;
                    if (!readArg(s, out.strings, arg, err))
                        return false;
                    instr.args.append(arg);
                }
            }
            else
            {
                err = QStringLiteral("Unexpected opcode 0x%1").arg(instr.opcode, 2, 16, QLatin1Char('0'));
                return false;
            }
            fn.instructions.append(instr);
        }

        out.functions.append(fn);
    }

    const qint64 endPos = s.device()->pos();
    out.actualObjectPayloadSize = static_cast<quint32>(endPos - payloadStart);
    out.atExactEof = (endPos == bytes.size()) && (s.status() == QDataStream::Ok);
    return true;
}

} // namespace

class TestPexWriter : public QObject
{
    Q_OBJECT

private slots:
    void testOpcodes();
    void testHeaderVariablesAndProperties();
    void testValidationAndLegacyBuildPex();
    void testCompileTopicInfoFragmentRealStatements();
    void testCompileTopicInfoFragmentWarnings();
    void testBuildTopicInfoFragmentVmadLegacy();
};

void TestPexWriter::testOpcodes()
{
    QCOMPARE(Papyrus::PexWriter::opcodeCallMethod(), quint8(0x17));
    QCOMPARE(Papyrus::PexWriter::opcodeCallStatic(), quint8(0x19));
    QCOMPARE(Papyrus::PexWriter::opcodeReturn(), quint8(0x1A));
    // UESP Compiled Script File Format: 0x1B is STRCAT, 0x1C is PROPGET, 0x1D is PROPSET.
    QCOMPARE(Papyrus::PexWriter::opcodePropGet(), quint8(0x1C));
}

void TestPexWriter::testHeaderVariablesAndProperties()
{
    Papyrus::PexScriptSpec spec;
    spec.gameId = 1;
    spec.scriptName = QStringLiteral("TIF__TestScript");
    spec.parentClass = QStringLiteral("TopicInfo");
    spec.author = QStringLiteral("UnitTester");
    spec.machine = QStringLiteral("TestBox");
    spec.variables.append({ QStringLiteral("::CustomBacking_var"), QStringLiteral("Quest") });
    spec.variables.append({ QStringLiteral("::Standalone_var"), QStringLiteral("Int") });
    spec.properties.append({ QStringLiteral("MyQuest"), QStringLiteral("Quest"), QStringLiteral("::CustomBacking_var") });
    spec.properties.append({ QStringLiteral("MyItem"), QStringLiteral("Form"), QString() }); // defaults to ::MyItem_var

    Papyrus::PexFunction fn;
    fn.name = QStringLiteral("Fragment_0");
    fn.params.append({ QStringLiteral("akSpeakerRef"), QStringLiteral("ObjectReference") });
    Papyrus::PexInstr ret;
    ret.opcode = Papyrus::PexWriter::opcodeReturn();
    Papyrus::PexArg nullArg;
    nullArg.type = Papyrus::PexArg::Null;
    ret.args = { nullArg };
    fn.instructions.append(ret);
    spec.functions.append(fn);

    QString buildErr;
    const QByteArray bytes = Papyrus::PexWriter::buildPex(spec, &buildErr);
    QVERIFY2(!bytes.isEmpty(), qPrintable(buildErr));
    QVERIFY(buildErr.isEmpty());

    ParsedPex pex;
    QString parseErr;
    QVERIFY2(parsePex(bytes, pex, parseErr), qPrintable(parseErr));
    QVERIFY(pex.atExactEof);

    QCOMPARE(pex.magic, quint32(0xFA57C0DEu));
    QCOMPARE(pex.major, quint8(3));
    QCOMPARE(pex.minor, quint8(2));
    QCOMPARE(pex.gameId, quint16(1));
    QVERIFY(pex.compilationTime > 0);
    QCOMPARE(pex.sourceFile, QStringLiteral("TIF__TestScript.psc"));
    QCOMPARE(pex.userName, QStringLiteral("UnitTester"));
    QCOMPARE(pex.machineName, QStringLiteral("TestBox"));
    QCOMPARE(pex.objectName, QStringLiteral("TIF__TestScript"));
    QCOMPARE(pex.parentClass, QStringLiteral("TopicInfo"));
    QCOMPARE(pex.objectDataSize, pex.actualObjectPayloadSize + 4u);

    // Explicit ::CustomBacking_var was reused (not duplicated); ::MyItem_var was auto-emitted.
    QCOMPARE(pex.variables.size(), 3);
    QCOMPARE(pex.variables[0].name, QStringLiteral("::CustomBacking_var"));
    QCOMPARE(pex.variables[0].typeName, QStringLiteral("Quest"));
    QCOMPARE(pex.variables[0].userFlags, quint32(0));
    QCOMPARE(pex.variables[0].initialValueType, quint8(0));
    QCOMPARE(pex.variables[1].name, QStringLiteral("::Standalone_var"));
    QCOMPARE(pex.variables[1].typeName, QStringLiteral("Int"));
    QCOMPARE(pex.variables[2].name, QStringLiteral("::MyItem_var"));
    QCOMPARE(pex.variables[2].typeName, QStringLiteral("Form"));

    QCOMPARE(pex.properties.size(), 2);
    QCOMPARE(pex.properties[0].name, QStringLiteral("MyQuest"));
    QCOMPARE(pex.properties[0].typeName, QStringLiteral("Quest"));
    QCOMPARE(pex.properties[0].flags, quint8(0x07));
    QCOMPARE(pex.properties[0].autoVarName, QStringLiteral("::CustomBacking_var"));
    QCOMPARE(pex.properties[1].name, QStringLiteral("MyItem"));
    QCOMPARE(pex.properties[1].typeName, QStringLiteral("Form"));
    QCOMPARE(pex.properties[1].flags, quint8(0x07));
    QCOMPARE(pex.properties[1].autoVarName, QStringLiteral("::MyItem_var"));
}

void TestPexWriter::testValidationAndLegacyBuildPex()
{
    // Legacy spec with no variables or properties must still serialize cleanly.
    Papyrus::PexScriptSpec legacy;
    legacy.scriptName = QStringLiteral("LegacyScript");
    QString err;
    const QByteArray legacyBytes = Papyrus::PexWriter::buildPex(legacy, &err);
    QVERIFY2(!legacyBytes.isEmpty(), qPrintable(err));

    ParsedPex parsed;
    QVERIFY2(parsePex(legacyBytes, parsed, err), qPrintable(err));
    QVERIFY(parsed.atExactEof);
    QCOMPARE(parsed.variables.size(), 0);
    QCOMPARE(parsed.properties.size(), 0);
    QCOMPARE(parsed.objectDataSize, parsed.actualObjectPayloadSize + 4u);

    // Invalid property name must fail with error.
    Papyrus::PexScriptSpec badProp;
    badProp.scriptName = QStringLiteral("BadPropScript");
    badProp.properties.append({ QString(), QStringLiteral("Quest"), QString() });
    QVERIFY(Papyrus::PexWriter::buildPex(badProp, &err).isEmpty());
    QVERIFY(!err.isEmpty());

    // Invalid variable type must fail with error.
    Papyrus::PexScriptSpec badVar;
    badVar.scriptName = QStringLiteral("BadVarScript");
    badVar.variables.append({ QStringLiteral("::x_var"), QString() });
    QVERIFY(Papyrus::PexWriter::buildPex(badVar, &err).isEmpty());
    QVERIFY(!err.isEmpty());
}

void TestPexWriter::testCompileTopicInfoFragmentRealStatements()
{
    const QString fragment = QStringLiteral(
        "\n"
        "; Start the trial and grant the blade\n"
        "SetStage(\"starter_sunforgetrial\", 10)\n"
        "AddItem(\"Starter_SunsteelBlade\", 2)\n"
        "RemoveItem(\"STARTER_SUNSTEELBLADE\", 1)\n"
        "ModActorValue(\"Health\", 25.5)\n"
        "ShowMessage(\"Trial begun!\")\n"
        "Debug.Notification(\"Good luck.\")\n");

    const QVector<Papyrus::FragmentBinding> bindings = {
        { QStringLiteral("Starter_SunforgeTrial"), QString(), QStringLiteral("Quest"), 0x01000810u },
        { QStringLiteral("Starter_SunsteelBlade"), QString(), QStringLiteral("Form"),  0x01000825u },
    };

    const Papyrus::CompiledFragmentResult compiled = Papyrus::PexWriter::compileTopicInfoFragment(
        QStringLiteral("TIF__01000900"),
        QStringLiteral("Fragment_0"),
        fragment,
        bindings,
        1,
        QStringLiteral("OpenCK"));

    QVERIFY2(compiled.warnings.isEmpty(), qPrintable(compiled.warnings.join(QStringLiteral("; "))));

    QString err;
    const QByteArray pexBytes = Papyrus::PexWriter::buildPex(compiled.pexSpec, &err);
    QVERIFY2(!pexBytes.isEmpty(), qPrintable(err));

    ParsedPex pex;
    QVERIFY2(parsePex(pexBytes, pex, err), qPrintable(err));
    QVERIFY(pex.atExactEof);
    QCOMPARE(pex.magic, quint32(0xFA57C0DEu));
    QCOMPARE(pex.major, quint8(3));
    QCOMPARE(pex.minor, quint8(2));
    QCOMPARE(pex.objectDataSize, pex.actualObjectPayloadSize + 4u);

    // Exactly two auto properties (Quest + Form) and two backing variables (no duplication on RemoveItem).
    QCOMPARE(pex.properties.size(), 2);
    QCOMPARE(pex.variables.size(), 2);
    QCOMPARE(pex.properties[0].name, QStringLiteral("Starter_SunforgeTrial"));
    QCOMPARE(pex.properties[0].typeName, QStringLiteral("Quest"));
    QCOMPARE(pex.properties[0].flags, quint8(0x07));
    QCOMPARE(pex.properties[0].autoVarName, QStringLiteral("::Starter_SunforgeTrial_var"));
    QCOMPARE(pex.properties[1].name, QStringLiteral("Starter_SunsteelBlade"));
    QCOMPARE(pex.properties[1].typeName, QStringLiteral("Form"));
    QCOMPARE(pex.properties[1].flags, quint8(0x07));
    QCOMPARE(pex.properties[1].autoVarName, QStringLiteral("::Starter_SunsteelBlade_var"));

    // Expected instructions:
    // 0: CALLMETHOD SetStage
    // 1: CALLSTATIC Game.GetPlayer
    // 2: CALLMETHOD AddItem
    // 3: CALLSTATIC Game.GetPlayer
    // 4: CALLMETHOD RemoveItem
    // 5: CALLSTATIC Game.GetPlayer
    // 6: CALLMETHOD ModActorValue
    // 7: CALLSTATIC Debug.Notification ("Trial begun!")
    // 8: CALLSTATIC Debug.Notification ("Good luck.")
    // 9: RETURN Null
    QCOMPARE(pex.functions.size(), 1);
    const ParsedFunction& fn = pex.functions[0];
    QCOMPARE(fn.name, QStringLiteral("Fragment_0"));
    QCOMPARE(fn.instructions.size(), 10);

    // 0: SetStage
    QCOMPARE(fn.instructions[0].opcode, quint8(0x17));
    QCOMPARE(fn.instructions[0].args[0].strVal, QStringLiteral("SetStage"));
    QCOMPARE(fn.instructions[0].args[1].strVal, QStringLiteral("::Starter_SunforgeTrial_var"));
    QCOMPARE(fn.instructions[0].args[3].intVal, 1);
    QCOMPARE(fn.instructions[0].args[4].intVal, 10);

    // 1 & 2: Game.GetPlayer + AddItem(::Starter_SunsteelBlade_var, 2, false)
    QCOMPARE(fn.instructions[1].opcode, quint8(0x19));
    QCOMPARE(fn.instructions[1].args[0].strVal, QStringLiteral("Game"));
    QCOMPARE(fn.instructions[1].args[1].strVal, QStringLiteral("GetPlayer"));
    QCOMPARE(fn.instructions[1].args[2].strVal, QStringLiteral("::temp_actor"));
    QCOMPARE(fn.instructions[1].args[3].intVal, 0);

    QCOMPARE(fn.instructions[2].opcode, quint8(0x17));
    QCOMPARE(fn.instructions[2].args[0].strVal, QStringLiteral("AddItem"));
    QCOMPARE(fn.instructions[2].args[1].strVal, QStringLiteral("::temp_actor"));
    QCOMPARE(fn.instructions[2].args[3].intVal, 3);
    QCOMPARE(fn.instructions[2].args[4].strVal, QStringLiteral("::Starter_SunsteelBlade_var"));
    QCOMPARE(fn.instructions[2].args[5].intVal, 2);
    QCOMPARE(fn.instructions[2].args[6].type, quint8(Papyrus::PexArg::Bool));
    QCOMPARE(fn.instructions[2].args[6].boolVal, false);

    // 3 & 4: Game.GetPlayer + RemoveItem(::Starter_SunsteelBlade_var, 1, false)
    QCOMPARE(fn.instructions[3].opcode, quint8(0x19));
    QCOMPARE(fn.instructions[4].opcode, quint8(0x17));
    QCOMPARE(fn.instructions[4].args[0].strVal, QStringLiteral("RemoveItem"));
    QCOMPARE(fn.instructions[4].args[3].intVal, 3);
    QCOMPARE(fn.instructions[4].args[4].strVal, QStringLiteral("::Starter_SunsteelBlade_var"));
    QCOMPARE(fn.instructions[4].args[5].intVal, 1);
    QCOMPARE(fn.instructions[4].args[6].boolVal, false);

    // 5 & 6: Game.GetPlayer + ModActorValue("Health", 25.5f)
    QCOMPARE(fn.instructions[5].opcode, quint8(0x19));
    QCOMPARE(fn.instructions[6].opcode, quint8(0x17));
    QCOMPARE(fn.instructions[6].args[0].strVal, QStringLiteral("ModActorValue"));
    QCOMPARE(fn.instructions[6].args[3].intVal, 2);
    QCOMPARE(fn.instructions[6].args[4].strVal, QStringLiteral("Health"));
    QVERIFY(std::fabs(fn.instructions[6].args[5].floatVal - 25.5f) < 0.0001f);

    // 7 & 8: ShowMessage / Debug.Notification (never raw SetStage/AddItem text!)
    QCOMPARE(fn.instructions[7].opcode, quint8(0x19));
    QCOMPARE(fn.instructions[7].args[0].strVal, QStringLiteral("Debug"));
    QCOMPARE(fn.instructions[7].args[1].strVal, QStringLiteral("Notification"));
    QCOMPARE(fn.instructions[7].args[4].strVal, QStringLiteral("Trial begun!"));

    QCOMPARE(fn.instructions[8].opcode, quint8(0x19));
    QCOMPARE(fn.instructions[8].args[4].strVal, QStringLiteral("Good luck."));

    // 9: RETURN None
    QCOMPARE(fn.instructions[9].opcode, quint8(0x1A));
    QCOMPARE(fn.instructions[9].args[0].type, quint8(Papyrus::PexArg::Null));

    // Verify no notification contains raw fragment code.
    for (const ParsedInstr& instr : fn.instructions)
    {
        if (instr.opcode == quint8(0x19) && instr.args.size() >= 5)
        {
            QVERIFY(!instr.args[4].strVal.contains(QStringLiteral("SetStage")));
            QVERIFY(!instr.args[4].strVal.contains(QStringLiteral("AddItem")));
        }
    }

    // Verify VMAD pack/unpack round-trip and exact Object formId bindings.
    const QByteArray vmadBytes = VmadData::pack(compiled.vmad);
    QVERIFY(!vmadBytes.isEmpty());
    VmadData roundTripped;
    QVERIFY(VmadData::unpack(vmadBytes, roundTripped));
    QVERIFY(roundTripped == compiled.vmad);
    QCOMPARE(roundTripped.scripts.size(), 1);
    QCOMPARE(roundTripped.scripts[0].scriptName, QStringLiteral("TIF__01000900"));
    QCOMPARE(roundTripped.scripts[0].properties.size(), 2);

    QCOMPARE(roundTripped.scripts[0].properties[0].name, QStringLiteral("Starter_SunforgeTrial"));
    QCOMPARE(roundTripped.scripts[0].properties[0].type, ScriptProperty::Object);
    QCOMPARE(roundTripped.scripts[0].properties[0].status, quint8(1));
    QCOMPARE(roundTripped.scripts[0].properties[0].objectVal.alias, quint16(0));
    QCOMPARE(roundTripped.scripts[0].properties[0].objectVal.unused, quint16(0xFFFF));
    QCOMPARE(roundTripped.scripts[0].properties[0].objectVal.formId, quint32(0x01000810u));

    QCOMPARE(roundTripped.scripts[0].properties[1].name, QStringLiteral("Starter_SunsteelBlade"));
    QCOMPARE(roundTripped.scripts[0].properties[1].type, ScriptProperty::Object);
    QCOMPARE(roundTripped.scripts[0].properties[1].status, quint8(1));
    QCOMPARE(roundTripped.scripts[0].properties[1].objectVal.alias, quint16(0));
    QCOMPARE(roundTripped.scripts[0].properties[1].objectVal.unused, quint16(0xFFFF));
    QCOMPARE(roundTripped.scripts[0].properties[1].objectVal.formId, quint32(0x01000825u));
    QVERIFY(!roundTripped.rawTail.isEmpty());

    // Verify matching PSC source contains Auto properties and compiled calls.
    QVERIFY(compiled.pscSource.contains(QStringLiteral("Quest Property Starter_SunforgeTrial Auto")));
    QVERIFY(compiled.pscSource.contains(QStringLiteral("Form Property Starter_SunsteelBlade Auto")));
    QVERIFY(compiled.pscSource.contains(QStringLiteral("Starter_SunforgeTrial.SetStage(10)")));
    QVERIFY(compiled.pscSource.contains(QStringLiteral("Game.GetPlayer().AddItem(Starter_SunsteelBlade, 2, false)")));
    QVERIFY(compiled.pscSource.contains(QStringLiteral("Debug.Notification(\"Trial begun!\")")));
}

void TestPexWriter::testCompileTopicInfoFragmentWarnings()
{
    const QString fragment = QStringLiteral(
        "TotallyUnknownCall(42)\n"
        "SetStage(\"BadIntQuest\", notAnInt)\n"
        "SetStage(\"UnboundQuest\", 20)\n"
        "ShowMessage(\"Still compiled\")\n");

    const Papyrus::CompiledFragmentResult compiled = Papyrus::PexWriter::compileTopicInfoFragment(
        QStringLiteral("TIF__WarnTest"),
        QStringLiteral("Fragment_0"),
        fragment,
        {});

    // Expect warnings for: unknown statement, bad SetStage syntax, unbound Quest.
    QCOMPARE(compiled.warnings.size(), 3);
    QVERIFY(compiled.warnings[0].contains(QStringLiteral("TotallyUnknownCall")));
    QVERIFY(compiled.warnings[1].contains(QStringLiteral("SetStage")));
    QVERIFY(compiled.warnings[2].contains(QStringLiteral("UnboundQuest")));

    // Unbound property must NOT be fabricated in VMAD.
    QCOMPARE(compiled.vmad.scripts.size(), 1);
    QCOMPARE(compiled.vmad.scripts[0].properties.size(), 0);

    // Valid statements still compile and end with RETURN Null.
    const auto& instrs = compiled.pexSpec.functions[0].instructions;
    QCOMPARE(instrs.size(), 3); // SetStage(UnboundQuest) + Notification + RETURN
    QCOMPARE(instrs[0].opcode, quint8(0x17));
    QCOMPARE(instrs[1].opcode, quint8(0x19));
    QCOMPARE(instrs[2].opcode, quint8(0x1A));
    QCOMPARE(instrs[2].args[0].type, Papyrus::PexArg::Null);
}

void TestPexWriter::testBuildTopicInfoFragmentVmadLegacy()
{
    const VmadData vmad = Papyrus::PexWriter::buildTopicInfoFragmentVmad(
        QStringLiteral("TIF__Legacy"),
        QStringLiteral("Fragment_0"));
    const QByteArray packed = VmadData::pack(vmad);
    VmadData unpacked;
    QVERIFY(VmadData::unpack(packed, unpacked));
    QVERIFY(unpacked == vmad);
    QCOMPARE(unpacked.version, qint16(5));
    QCOMPARE(unpacked.objectFormat, qint16(2));
    QCOMPARE(unpacked.scripts.size(), 1);
    QCOMPARE(unpacked.scripts[0].scriptName, QStringLiteral("TIF__Legacy"));
    QCOMPARE(unpacked.scripts[0].properties.size(), 0);
    QVERIFY(!unpacked.rawTail.isEmpty());
}

QTEST_GUILESS_MAIN(TestPexWriter)
#include "test_pexwriter.moc"
