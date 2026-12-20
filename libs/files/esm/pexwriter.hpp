#ifndef PEXWRITER_HPP
#define PEXWRITER_HPP

#include "vmad.hpp"

#include <QByteArray>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace Papyrus {

struct PexVariable
{
    QString name;
    QString typeName;
};

struct PexProperty
{
    QString name;
    QString typeName;
    QString autoVarName; // defaults to "::" + name + "_var" when empty
};

struct FragmentBinding
{
    QString editorId;     // e.g. "Starter_SunforgeTrial" or "Starter_SunsteelBlade"
    QString propertyName; // safe Papyrus identifier (defaults to editorId)
    QString typeName;     // e.g. "Quest", "Form", "Weapon", "Actor"
    quint32 formId = 0;   // bound in VMAD ScriptProperty::Object
};

struct PexArg
{
    enum Type : quint8
    {
        Null = 0,
        Ident = 1,
        String = 2,
        Int = 3,
        Float = 4,
        Bool = 5
    };

    Type type = Null;
    QString strVal;
    qint32 intVal = 0;
    float floatVal = 0.0f;
    bool boolVal = false;
};

struct PexInstr
{
    quint8 opcode = 0;
    QVector<PexArg> args;
};

struct PexFunction
{
    QString name;
    QString returnType = QStringLiteral("None");
    QVector<QPair<QString, QString>> params;
    QVector<QPair<QString, QString>> locals;
    QVector<PexInstr> instructions;
};

struct PexScriptSpec
{
    quint16 gameId = 1; // 1 = Skyrim LE/SE, 2 = Fallout 4
    QString scriptName;
    QString parentClass = QStringLiteral("TopicInfo");
    QString sourceFileName;
    QString author = QStringLiteral("OpenCK");
    QString machine = QStringLiteral("OpenCK");
    QVector<PexVariable> variables;
    QVector<PexProperty> properties;
    QVector<PexFunction> functions;
};

struct CompiledFragmentResult
{
    PexScriptSpec pexSpec;
    VmadData vmad;
    QString pscSource;
    QStringList warnings;
};

class PexWriter
{
public:
    static quint8 opcodeCallMethod();
    static quint8 opcodeCallStatic();
    static quint8 opcodeReturn();
    static quint8 opcodePropGet();

    static QByteArray buildPex(const PexScriptSpec& spec, QString* errorOut = nullptr);
    static bool savePexFile(const QString& path, const PexScriptSpec& spec, QString* errorOut = nullptr);

    static VmadData buildTopicInfoFragmentVmad(
        const QString& scriptName,
        const QString& fragmentFuncName,
        qint16 version = 5,
        qint16 objectFormat = 2);

    static CompiledFragmentResult compileTopicInfoFragment(
        const QString& scriptName,
        const QString& fragmentFuncName,
        const QString& fragmentSource,
        const QVector<FragmentBinding>& bindings,
        quint16 gameId = 1,
        const QString& author = QStringLiteral("OpenCK"));
};

} // namespace Papyrus

#endif // PEXWRITER_HPP
