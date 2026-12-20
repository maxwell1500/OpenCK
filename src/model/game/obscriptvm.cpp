#include "obscriptvm.hpp"

#include <QRandomGenerator>
#include <QSet>
#include <QtGlobal>

#include <cmath>
#include <limits>

#include "obscriptparser.hpp"

namespace ObScript {

// ─── Value ──────────────────────────────────────────────────────────────────

Value Value::nil()
{
    return Value{};
}

Value Value::fromBool(bool b)
{
    Value v;
    v.type = ValueType::Bool;
    v.boolVal = b;
    v.intVal = b ? 1 : 0;
    v.floatVal = b ? 1.0 : 0.0;
    return v;
}

Value Value::fromInt(qint64 i)
{
    Value v;
    v.type = ValueType::Int;
    v.boolVal = (i != 0);
    v.intVal = i;
    v.floatVal = static_cast<double>(i);
    return v;
}

Value Value::fromFloat(double f)
{
    Value v;
    v.type = ValueType::Float;
    v.boolVal = (f != 0.0 && !std::isnan(f));
    v.intVal = static_cast<qint64>(f);
    v.floatVal = f;
    return v;
}

Value Value::fromString(const QString& s)
{
    Value v;
    v.type = ValueType::String;
    v.boolVal = !s.isEmpty();
    v.stringVal = s;
    return v;
}

bool Value::isTruthy() const
{
    switch (type) {
    case ValueType::Nil:
        return false;
    case ValueType::Bool:
        return boolVal;
    case ValueType::Int:
        return intVal != 0;
    case ValueType::Float:
        return floatVal != 0.0 && !std::isnan(floatVal);
    case ValueType::String:
        return !stringVal.isEmpty();
    }
    return false;
}

bool Value::isNumeric() const
{
    return type == ValueType::Int || type == ValueType::Float;
}

qint64 Value::asInt() const
{
    switch (type) {
    case ValueType::Nil:
        return 0;
    case ValueType::Bool:
        return boolVal ? 1 : 0;
    case ValueType::Int:
        return intVal;
    case ValueType::Float:
        return static_cast<qint64>(floatVal);
    case ValueType::String: {
        const QString trimmed = stringVal.trimmed();
        bool ok = false;
        if (trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            const qint64 hexVal = trimmed.toLongLong(&ok, 16);
            if (ok)
                return hexVal;
        }
        const qint64 intParsed = trimmed.toLongLong(&ok, 10);
        if (ok)
            return intParsed;
        const double floatParsed = trimmed.toDouble(&ok);
        return ok ? static_cast<qint64>(floatParsed) : 0;
    }
    }
    return 0;
}

double Value::asFloat() const
{
    switch (type) {
    case ValueType::Nil:
        return 0.0;
    case ValueType::Bool:
        return boolVal ? 1.0 : 0.0;
    case ValueType::Int:
        return static_cast<double>(intVal);
    case ValueType::Float:
        return floatVal;
    case ValueType::String: {
        bool ok = false;
        const double d = stringVal.trimmed().toDouble(&ok);
        return ok ? d : 0.0;
    }
    }
    return 0.0;
}

QString Value::asString() const
{
    switch (type) {
    case ValueType::Nil:
        return QString();
    case ValueType::Bool:
        return boolVal ? QStringLiteral("true") : QStringLiteral("false");
    case ValueType::Int:
        return QString::number(intVal);
    case ValueType::Float:
        return QString::number(floatVal);
    case ValueType::String:
        return stringVal;
    }
    return QString();
}

// ─── Builtins & Helpers ─────────────────────────────────────────────────────

namespace {

const QSet<QString>& builtinNames()
{
    static const QSet<QString> k = {
        QStringLiteral("getglobalvalue"),
        QStringLiteral("getglobal"),
        QStringLiteral("setglobalvalue"),
        QStringLiteral("setglobal"),
        QStringLiteral("setstage"),
        QStringLiteral("getstage"),
        QStringLiteral("getstagedone"),
        QStringLiteral("startquest"),
        QStringLiteral("isquestrunning"),
        QStringLiteral("getquestrunning"),
        QStringLiteral("additem"),
        QStringLiteral("removeitem"),
        QStringLiteral("getitemcount"),
        QStringLiteral("getactorvalue"),
        QStringLiteral("getav"),
        QStringLiteral("setactorvalue"),
        QStringLiteral("setav"),
        QStringLiteral("modactorvalue"),
        QStringLiteral("modav"),
        QStringLiteral("isactordead"),
        QStringLiteral("getdead"),
        QStringLiteral("kill"),
        QStringLiteral("resurrect"),
        QStringLiteral("movetocell"),
        QStringLiteral("centeroncell"),
        QStringLiteral("coc"),
        QStringLiteral("getincell"),
        QStringLiteral("getdistance"),
        QStringLiteral("enable"),
        QStringLiteral("disable"),
        QStringLiteral("activate"),
        QStringLiteral("unlock"),
        QStringLiteral("showmessage"),
        QStringLiteral("messagebox"),
        QStringLiteral("playsound"),
        QStringLiteral("startconversation"),
        QStringLiteral("cast"),
        QStringLiteral("placeatme"),
        QStringLiteral("spawnactor"),
        QStringLiteral("triggerexplosion"),
        QStringLiteral("min"),
        QStringLiteral("max"),
        QStringLiteral("abs"),
        QStringLiteral("clamp"),
        QStringLiteral("floor"),
        QStringLiteral("ceil"),
        QStringLiteral("rand"),
        QStringLiteral("getrandompercent"),
        QStringLiteral("strlen"),
        QStringLiteral("toint"),
        QStringLiteral("tofloat"),
        QStringLiteral("tostring"),
    };
    return k;
}

bool isBuiltinName(const QString& lowerName)
{
    return builtinNames().contains(lowerName);
}

bool isZeroArgFriendlyBuiltin(const QString& lowerName)
{
    static const QSet<QString> k = {
        QStringLiteral("getrandompercent"),
        QStringLiteral("rand"),
        QStringLiteral("isactordead"),
        QStringLiteral("getdead"),
        QStringLiteral("activate"),
        QStringLiteral("kill"),
        QStringLiteral("resurrect"),
        QStringLiteral("enable"),
        QStringLiteral("disable"),
        QStringLiteral("unlock"),
        QStringLiteral("startconversation"),
    };
    return k.contains(lowerName);
}

Value dispatchBuiltin(const QString& funcName,
                      const QVector<Value>& args,
                      const QString& explicitTarget,
                      ScriptHostInterface& host,
                      const ExecutionContext& ctx)
{
    const QString fn = funcName.toLower();
    const QString effectiveTarget = !explicitTarget.isEmpty() ? explicitTarget : ctx.selfRefId;

    if (fn == QLatin1String("getglobalvalue") || fn == QLatin1String("getglobal"))
        return host.getGlobal(args.value(0).asString());

    if (fn == QLatin1String("setglobalvalue") || fn == QLatin1String("setglobal")) {
        host.setGlobal(args.value(0).asString(), args.value(1));
        return Value::nil();
    }

    if (fn == QLatin1String("setstage")) {
        host.setQuestStage(args.value(0).asString(), static_cast<int>(args.value(1).asInt()));
        return Value::nil();
    }

    if (fn == QLatin1String("getstage"))
        return Value::fromInt(host.getQuestStage(args.value(0).asString()));

    if (fn == QLatin1String("getstagedone"))
        return Value::fromBool(host.getStageDone(args.value(0).asString(),
                                                 static_cast<int>(args.value(1).asInt())));

    if (fn == QLatin1String("isquestrunning") || fn == QLatin1String("getquestrunning"))
        return Value::fromBool(host.isQuestRunning(args.value(0).asString()));

    if (fn == QLatin1String("startquest"))
        return host.callCustom(QStringLiteral("StartQuest"), args, effectiveTarget);

    if (fn == QLatin1String("additem")) {
        const int count = args.size() >= 2 ? static_cast<int>(args[1].asInt()) : 1;
        const QString target = args.size() >= 3 ? args[2].asString() : effectiveTarget;
        host.addItem(args.value(0).asString(), count, target);
        return Value::nil();
    }

    if (fn == QLatin1String("removeitem")) {
        const int count = args.size() >= 2 ? static_cast<int>(args[1].asInt()) : 1;
        const QString target = args.size() >= 3 ? args[2].asString() : effectiveTarget;
        host.removeItem(args.value(0).asString(), count, target);
        return Value::nil();
    }

    if (fn == QLatin1String("getitemcount")) {
        const QString target = args.size() >= 2 ? args[1].asString() : effectiveTarget;
        return Value::fromInt(host.getItemCount(args.value(0).asString(), target));
    }

    if (fn == QLatin1String("getactorvalue") || fn == QLatin1String("getav")) {
        const QString target = args.size() >= 2 ? args[1].asString() : effectiveTarget;
        return Value::fromFloat(host.getActorValue(args.value(0).asString(), target));
    }

    if (fn == QLatin1String("setactorvalue") || fn == QLatin1String("setav")) {
        const QString target = args.size() >= 3 ? args[2].asString() : effectiveTarget;
        host.setActorValue(args.value(0).asString(), args.value(1).asFloat(), target);
        return Value::nil();
    }

    if (fn == QLatin1String("modactorvalue") || fn == QLatin1String("modav")) {
        const QString target = args.size() >= 3 ? args[2].asString() : effectiveTarget;
        host.modActorValue(args.value(0).asString(), args.value(1).asFloat(), target);
        return Value::nil();
    }

    if (fn == QLatin1String("isactordead") || fn == QLatin1String("getdead")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        return Value::fromBool(host.isActorDead(target));
    }

    if (fn == QLatin1String("kill")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.killActor(target);
        return Value::nil();
    }

    if (fn == QLatin1String("resurrect")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.resurrectActor(target);
        return Value::nil();
    }

    if (fn == QLatin1String("movetocell")
        || fn == QLatin1String("centeroncell")
        || fn == QLatin1String("coc")) {
        const double x = args.size() >= 2 ? args[1].asFloat() : 0.0;
        const double y = args.size() >= 3 ? args[2].asFloat() : 0.0;
        const double z = args.size() >= 4 ? args[3].asFloat() : 0.0;
        host.moveToCell(args.value(0).asString(), x, y, z);
        return Value::nil();
    }

    if (fn == QLatin1String("getincell")) {
        return Value::fromBool(
            host.currentCell().compare(args.value(0).asString(), Qt::CaseInsensitive) == 0);
    }

    if (fn == QLatin1String("getdistance")) {
        QString refA;
        QString refB;
        if (!explicitTarget.isEmpty()) {
            refA = explicitTarget;
            refB = args.isEmpty() ? QStringLiteral("player") : args[0].asString();
        } else {
            refA = args.value(0).asString();
            refB = args.size() >= 2 ? args[1].asString() : QStringLiteral("player");
        }
        return Value::fromFloat(host.getDistance(refA, refB));
    }

    if (fn == QLatin1String("enable")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.enableRef(target);
        return Value::nil();
    }

    if (fn == QLatin1String("disable")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.disableRef(target);
        return Value::nil();
    }

    if (fn == QLatin1String("activate")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.activateRef(target);
        return Value::nil();
    }

    if (fn == QLatin1String("unlock")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.unlockRef(target);
        return Value::nil();
    }

    if (fn == QLatin1String("showmessage") || fn == QLatin1String("messagebox")) {
        host.showMessage(args.value(0).asString());
        return Value::nil();
    }

    if (fn == QLatin1String("playsound")) {
        host.playSound(args.value(0).asString());
        return Value::nil();
    }

    if (fn == QLatin1String("startconversation")) {
        const QString target = args.isEmpty() ? effectiveTarget : args[0].asString();
        host.startDialogue(target);
        return Value::nil();
    }

    if (fn == QLatin1String("cast")) {
        const QString target = args.size() >= 2 ? args[1].asString() : effectiveTarget;
        host.castSpell(args.value(0).asString(), target);
        return Value::nil();
    }

    if (fn == QLatin1String("placeatme") || fn == QLatin1String("spawnactor")) {
        const double x = args.size() >= 2 ? args[1].asFloat() : 0.0;
        const double y = args.size() >= 3 ? args[2].asFloat() : 0.0;
        const double z = args.size() >= 4 ? args[3].asFloat() : 0.0;
        host.spawnActor(args.value(0).asString(), x, y, z);
        return Value::nil();
    }

    if (fn == QLatin1String("triggerexplosion")) {
        const double x = args.size() >= 1 ? args[0].asFloat() : 0.0;
        const double y = args.size() >= 2 ? args[1].asFloat() : 0.0;
        const double z = args.size() >= 3 ? args[2].asFloat() : 0.0;
        const double radius = args.size() >= 4 ? args[3].asFloat() : 256.0;
        const double damage = args.size() >= 5 ? args[4].asFloat() : 50.0;
        host.triggerExplosion(x, y, z, radius, damage);
        return Value::nil();
    }

    if (fn == QLatin1String("min")) {
        const Value a = args.value(0);
        const Value b = args.value(1);
        if (a.type == ValueType::Float || b.type == ValueType::Float)
            return Value::fromFloat(qMin(a.asFloat(), b.asFloat()));
        return Value::fromInt(qMin(a.asInt(), b.asInt()));
    }

    if (fn == QLatin1String("max")) {
        const Value a = args.value(0);
        const Value b = args.value(1);
        if (a.type == ValueType::Float || b.type == ValueType::Float)
            return Value::fromFloat(qMax(a.asFloat(), b.asFloat()));
        return Value::fromInt(qMax(a.asInt(), b.asInt()));
    }

    if (fn == QLatin1String("abs")) {
        const Value a = args.value(0);
        if (a.type == ValueType::Float)
            return Value::fromFloat(std::abs(a.asFloat()));
        return Value::fromInt(std::abs(a.asInt()));
    }

    if (fn == QLatin1String("clamp")) {
        const Value x = args.value(0);
        const Value lo = args.value(1);
        const Value hi = args.value(2);
        if (x.type == ValueType::Float || lo.type == ValueType::Float || hi.type == ValueType::Float)
            return Value::fromFloat(qBound(lo.asFloat(), x.asFloat(), hi.asFloat()));
        return Value::fromInt(qBound(lo.asInt(), x.asInt(), hi.asInt()));
    }

    if (fn == QLatin1String("floor"))
        return Value::fromInt(static_cast<qint64>(std::floor(args.value(0).asFloat())));

    if (fn == QLatin1String("ceil"))
        return Value::fromInt(static_cast<qint64>(std::ceil(args.value(0).asFloat())));

    if (fn == QLatin1String("getrandompercent"))
        return Value::fromInt(QRandomGenerator::global()->bounded(100));

    if (fn == QLatin1String("rand")) {
        if (args.isEmpty())
            return Value::fromInt(QRandomGenerator::global()->bounded(100));
        if (args.size() == 1) {
            const qint64 n = args[0].asInt();
            if (n <= 0)
                return Value::fromInt(0);
            const quint32 bound = static_cast<quint32>(qMin<qint64>(n, std::numeric_limits<int>::max()));
            return Value::fromInt(QRandomGenerator::global()->bounded(bound));
        }
        const qint64 lo = args[0].asInt();
        const qint64 hi = args[1].asInt();
        if (hi <= lo)
            return Value::fromInt(lo);
        const qint64 span = qMin<qint64>(hi - lo, std::numeric_limits<int>::max());
        return Value::fromInt(lo + QRandomGenerator::global()->bounded(static_cast<quint32>(span)));
    }

    if (fn == QLatin1String("strlen"))
        return Value::fromInt(args.value(0).asString().size());

    if (fn == QLatin1String("toint"))
        return Value::fromInt(args.value(0).asInt());

    if (fn == QLatin1String("tofloat"))
        return Value::fromFloat(args.value(0).asFloat());

    if (fn == QLatin1String("tostring"))
        return Value::fromString(args.value(0).asString());

    return host.callCustom(funcName, args, effectiveTarget);
}

// ─── Line Preprocessing & Command-Style Normalization ───────────────────────

enum class SrcTokKind { Word, Number, String, Op };

struct SrcTok {
    SrcTokKind kind = SrcTokKind::Word;
    QString text;
    bool spaceBefore = false;
};

QString stripInlineComment(const QString& line)
{
    bool inString = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('"')) {
            if (!inString || i == 0 || line.at(i - 1) != QLatin1Char('\\'))
                inString = !inString;
        } else if (c == QLatin1Char(';') && !inString) {
            return line.left(i);
        }
    }
    return line;
}

bool isWordStart(QChar c)
{
    return (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
        || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
        || c == QLatin1Char('_');
}

bool isWordChar(QChar c)
{
    return isWordStart(c) || c.isDigit();
}

QVector<SrcTok> tokenizeLine(const QString& line)
{
    QVector<SrcTok> out;
    int i = 0;
    const int n = line.size();
    bool sawSpace = false;

    while (i < n) {
        const QChar c = line.at(i);
        if (c.isSpace()) {
            sawSpace = true;
            ++i;
            continue;
        }

        SrcTok tok;
        tok.spaceBefore = sawSpace;
        sawSpace = false;

        if (c == QLatin1Char('"')) {
            const int start = i;
            ++i;
            while (i < n) {
                if (line.at(i) == QLatin1Char('\\') && i + 1 < n) {
                    i += 2;
                    continue;
                }
                if (line.at(i) == QLatin1Char('"')) {
                    ++i;
                    break;
                }
                ++i;
            }
            tok.kind = SrcTokKind::String;
            tok.text = line.mid(start, i - start);
            out.append(tok);
            continue;
        }

        if (c.isDigit() || (c == QLatin1Char('.') && i + 1 < n && line.at(i + 1).isDigit())) {
            const int start = i;
            if (c == QLatin1Char('0') && i + 1 < n
                && (line.at(i + 1) == QLatin1Char('x') || line.at(i + 1) == QLatin1Char('X'))) {
                i += 2;
                while (i < n && (line.at(i).isDigit()
                       || (line.at(i) >= QLatin1Char('a') && line.at(i) <= QLatin1Char('f'))
                       || (line.at(i) >= QLatin1Char('A') && line.at(i) <= QLatin1Char('F')))) {
                    ++i;
                }
            } else {
                while (i < n && line.at(i).isDigit())
                    ++i;
                if (i < n && line.at(i) == QLatin1Char('.')) {
                    ++i;
                    while (i < n && line.at(i).isDigit())
                        ++i;
                }
                if (i < n && (line.at(i) == QLatin1Char('e') || line.at(i) == QLatin1Char('E'))) {
                    ++i;
                    if (i < n && (line.at(i) == QLatin1Char('+') || line.at(i) == QLatin1Char('-')))
                        ++i;
                    while (i < n && line.at(i).isDigit())
                        ++i;
                }
                if (i < n && (line.at(i) == QLatin1Char('f') || line.at(i) == QLatin1Char('F')))
                    ++i;
            }
            tok.kind = SrcTokKind::Number;
            tok.text = line.mid(start, i - start);
            out.append(tok);
            continue;
        }

        if (isWordStart(c)) {
            const int start = i;
            ++i;
            while (i < n && isWordChar(line.at(i)))
                ++i;
            tok.kind = SrcTokKind::Word;
            tok.text = line.mid(start, i - start);
            out.append(tok);
            continue;
        }

        const QString two = line.mid(i, 2);
        if (two == QLatin1String("==") || two == QLatin1String("!=")
            || two == QLatin1String("<=") || two == QLatin1String(">=")
            || two == QLatin1String("&&") || two == QLatin1String("||")
            || two == QLatin1String("+=") || two == QLatin1String("-=")
            || two == QLatin1String("*=") || two == QLatin1String("/=")
            || two == QLatin1String("%=") || two == QLatin1String("&=")
            || two == QLatin1String("|=")) {
            tok.kind = SrcTokKind::Op;
            tok.text = two;
            i += 2;
            out.append(tok);
            continue;
        }

        tok.kind = SrcTokKind::Op;
        tok.text = QString(c);
        ++i;
        out.append(tok);
    }
    return out;
}

QString joinTokens(const QVector<SrcTok>& toks, int start, int end)
{
    QString out;
    for (int i = start; i < end; ++i) {
        if (i > start) {
            const QString& prev = toks[i - 1].text;
            const QString& cur = toks[i].text;
            const bool noSpace = (prev == QLatin1String("(") || prev == QLatin1String("[")
                                  || prev == QLatin1String(".") || cur == QLatin1String(")")
                                  || cur == QLatin1String("]") || cur == QLatin1String(".")
                                  || cur == QLatin1String(",") || cur == QLatin1String("("));
            if (!noSpace)
                out += QLatin1Char(' ');
        }
        out += toks[i].text;
    }
    return out;
}

bool isExprBinaryOrStopOp(const SrcTok& t)
{
    if (t.kind != SrcTokKind::Op)
        return false;
    static const QSet<QString> ops = {
        QStringLiteral("=="), QStringLiteral("!="), QStringLiteral("<"),
        QStringLiteral("<="), QStringLiteral(">"),  QStringLiteral(">="),
        QStringLiteral("&&"), QStringLiteral("||"), QStringLiteral("+"),
        QStringLiteral("-"),  QStringLiteral("*"),  QStringLiteral("/"),
        QStringLiteral("%"),  QStringLiteral("&"),  QStringLiteral("|"),
        QStringLiteral(")"),  QStringLiteral("]"),  QStringLiteral(","),
        QStringLiteral("=")
    };
    return ops.contains(t.text);
}

bool isStatementControlOrTypeKeyword(const QString& lower)
{
    static const QSet<QString> k = {
        QStringLiteral("if"), QStringLiteral("elseif"), QStringLiteral("else"),
        QStringLiteral("endif"), QStringLiteral("while"), QStringLiteral("endwhile"),
        QStringLiteral("for"), QStringLiteral("endfor"), QStringLiteral("return"),
        QStringLiteral("begin"), QStringLiteral("end"), QStringLiteral("endscript"),
        QStringLiteral("function"), QStringLiteral("endfunction"),
        QStringLiteral("let"), QStringLiteral("set"), QStringLiteral("scriptname"),
        QStringLiteral("scn"), QStringLiteral("short"), QStringLiteral("long"),
        QStringLiteral("int"), QStringLiteral("float"), QStringLiteral("bool"),
        QStringLiteral("string"), QStringLiteral("ref"), QStringLiteral("reference"),
        QStringLiteral("objectreference"), QStringLiteral("quest"),
        QStringLiteral("actorvalue"), QStringLiteral("form"), QStringLiteral("spell")
    };
    return k.contains(lower);
}

bool isLiteralKeyword(const QString& lower)
{
    return lower == QLatin1String("true") || lower == QLatin1String("false")
        || lower == QLatin1String("nil") || lower == QLatin1String("null");
}

// Consumes one command argument starting at `idx`, advancing `idx`.
QString consumeCommandArg(const QVector<SrcTok>& toks, int& idx)
{
    const int n = toks.size();
    if (idx >= n)
        return QString();

    // Parenthesized sub-expression: `(a + b)`
    if (toks[idx].kind == SrcTokKind::Op && toks[idx].text == QLatin1String("(")) {
        const int start = idx;
        int depth = 0;
        while (idx < n) {
            if (toks[idx].kind == SrcTokKind::Op) {
                if (toks[idx].text == QLatin1String("("))
                    ++depth;
                else if (toks[idx].text == QLatin1String(")")) {
                    --depth;
                    if (depth == 0) {
                        ++idx;
                        break;
                    }
                }
            }
            ++idx;
        }
        return joinTokens(toks, start, idx);
    }

    // Negative literal `-123` or `-4.5`
    if (toks[idx].kind == SrcTokKind::Op && toks[idx].text == QLatin1String("-")
        && idx + 1 < n && toks[idx + 1].kind == SrcTokKind::Number && !toks[idx + 1].spaceBefore) {
        const QString combined = QLatin1Char('-') + toks[idx + 1].text;
        idx += 2;
        return combined;
    }

    // Dotted identifier like `ref.member`
    if (toks[idx].kind == SrcTokKind::Word && idx + 2 < n
        && toks[idx + 1].kind == SrcTokKind::Op && toks[idx + 1].text == QLatin1String(".")
        && toks[idx + 2].kind == SrcTokKind::Word) {
        const QString dotted = toks[idx].text + QLatin1Char('.') + toks[idx + 2].text;
        idx += 3;
        return dotted;
    }

    const QString single = toks[idx].text;
    ++idx;
    return single;
}

// Normalizes unparenthesized builtin calls inside expression token slices,
// e.g. `GetStage MyQuest == 10` -> `GetStage(MyQuest) == 10`.
QVector<SrcTok> normalizeExprTokens(const QVector<SrcTok>& toks)
{
    QVector<SrcTok> out;
    const int n = toks.size();
    int i = 0;

    while (i < n) {
        // Detect optional `ref.` prefix + builtin name
        int nameIdx = i;
        bool hasPrefix = false;
        if (i + 2 < n && toks[i].kind == SrcTokKind::Word
            && toks[i + 1].kind == SrcTokKind::Op && toks[i + 1].text == QLatin1String(".")
            && toks[i + 2].kind == SrcTokKind::Word) {
            nameIdx = i + 2;
            hasPrefix = true;
        }

        if (toks[nameIdx].kind == SrcTokKind::Word
            && isBuiltinName(toks[nameIdx].text.toLower())) {
            const int after = nameIdx + 1;
            const bool alreadyParen = (after < n && toks[after].kind == SrcTokKind::Op
                                       && toks[after].text == QLatin1String("("));
            if (!alreadyParen) {
                const bool hasArgsAhead = (after < n
                    && !isExprBinaryOrStopOp(toks[after])
                    && !(toks[after].kind == SrcTokKind::Word
                         && (toks[after].text.compare(QLatin1String("and"), Qt::CaseInsensitive) == 0
                             || toks[after].text.compare(QLatin1String("or"), Qt::CaseInsensitive) == 0)));
                if (hasArgsAhead) {
                    if (hasPrefix) {
                        out.append(toks[i]);
                        out.append(toks[i + 1]);
                    }
                    out.append(toks[nameIdx]);
                    out.append(SrcTok{SrcTokKind::Op, QStringLiteral("("), false});

                    int cur = after;
                    bool firstArg = true;
                    while (cur < n) {
                        if (isExprBinaryOrStopOp(toks[cur])) {
                            // Allow unary `-number` inside args if no space before digit
                            if (!(toks[cur].text == QLatin1String("-") && cur + 1 < n
                                  && toks[cur + 1].kind == SrcTokKind::Number
                                  && !toks[cur + 1].spaceBefore)) {
                                break;
                            }
                        }
                        if (toks[cur].kind == SrcTokKind::Word
                            && (toks[cur].text.compare(QLatin1String("and"), Qt::CaseInsensitive) == 0
                                || toks[cur].text.compare(QLatin1String("or"), Qt::CaseInsensitive) == 0)) {
                            break;
                        }
                        if (!firstArg)
                            out.append(SrcTok{SrcTokKind::Op, QStringLiteral(","), false});
                        firstArg = false;

                        const int argStart = cur;
                        consumeCommandArg(toks, cur);
                        for (int k = argStart; k < cur; ++k)
                            out.append(toks[k]);
                        if (cur < n && toks[cur].kind == SrcTokKind::Op && toks[cur].text == QLatin1String(","))
                            ++cur;
                    }
                    out.append(SrcTok{SrcTokKind::Op, QStringLiteral(")"), false});
                    i = cur;
                    continue;
                } else if (isZeroArgFriendlyBuiltin(toks[nameIdx].text.toLower())) {
                    if (hasPrefix) {
                        out.append(toks[i]);
                        out.append(toks[i + 1]);
                    }
                    out.append(toks[nameIdx]);
                    out.append(SrcTok{SrcTokKind::Op, QStringLiteral("("), false});
                    out.append(SrcTok{SrcTokKind::Op, QStringLiteral(")"), false});
                    i = after;
                    continue;
                }
            }
        }

        out.append(toks[i]);
        ++i;
    }
    return out;
}

bool isOuterBalancedParen(const QVector<SrcTok>& toks)
{
    if (toks.size() < 2)
        return false;
    if (toks.first().kind != SrcTokKind::Op || toks.first().text != QLatin1String("("))
        return false;
    int depth = 0;
    for (int i = 0; i < toks.size(); ++i) {
        if (toks[i].kind == SrcTokKind::Op) {
            if (toks[i].text == QLatin1String("("))
                ++depth;
            else if (toks[i].text == QLatin1String(")")) {
                --depth;
                if (depth == 0)
                    return i == toks.size() - 1;
            }
        }
    }
    return false;
}

QString normalizeExecutableLine(const QString& rawLine)
{
    QVector<SrcTok> toks = tokenizeLine(rawLine);
    if (toks.isEmpty())
        return QString();

    QString w0 = toks[0].text.toLower();

    // `else if ...` -> `elseif ...`
    if (w0 == QLatin1String("else") && toks.size() >= 2
        && toks[1].kind == SrcTokKind::Word && toks[1].text.toLower() == QLatin1String("if")) {
        toks.removeAt(0);
        toks[0].text = QStringLiteral("elseif");
        w0 = QStringLiteral("elseif");
    }

    // `short x` / `long x` -> `int x`
    if (w0 == QLatin1String("short") || w0 == QLatin1String("long")) {
        toks[0].text = QStringLiteral("int");
        const int eqIdx = [&]() {
            for (int k = 1; k < toks.size(); ++k) {
                if (toks[k].kind == SrcTokKind::Op && toks[k].text == QLatin1String("="))
                    return k;
            }
            return -1;
        }();
        if (eqIdx >= 0) {
            const QVector<SrcTok> rhs = normalizeExprTokens(toks.mid(eqIdx + 1));
            return joinTokens(toks, 0, eqIdx + 1) + QLatin1Char(' ') + joinTokens(rhs, 0, rhs.size());
        }
        return joinTokens(toks, 0, toks.size());
    }

    // `if cond`, `elseif cond`, `while cond`
    if (w0 == QLatin1String("if") || w0 == QLatin1String("elseif") || w0 == QLatin1String("while")) {
        QVector<SrcTok> cond = normalizeExprTokens(toks.mid(1));
        QString condText = joinTokens(cond, 0, cond.size());
        if (!isOuterBalancedParen(cond))
            condText = QLatin1Char('(') + condText + QLatin1Char(')');
        return w0 + QLatin1Char(' ') + condText;
    }

    // `set var to expr` -> `set var = expr`
    if (w0 == QLatin1String("set")) {
        int toIdx = -1;
        for (int k = 2; k < toks.size(); ++k) {
            if (toks[k].kind == SrcTokKind::Word && toks[k].text.toLower() == QLatin1String("to")) {
                toIdx = k;
                break;
            }
            if (toks[k].kind == SrcTokKind::Op && toks[k].text == QLatin1String("=")) {
                toIdx = k;
                break;
            }
        }
        if (toIdx >= 2) {
            toks[toIdx].kind = SrcTokKind::Op;
            toks[toIdx].text = QStringLiteral("=");
            const QVector<SrcTok> rhs = normalizeExprTokens(toks.mid(toIdx + 1));
            return joinTokens(toks, 0, toIdx + 1) + QLatin1Char(' ') + joinTokens(rhs, 0, rhs.size());
        }
        return joinTokens(toks, 0, toks.size());
    }

    // `let ... = expr` or `return expr`
    if (w0 == QLatin1String("let")) {
        for (int k = 1; k < toks.size(); ++k) {
            if (toks[k].kind == SrcTokKind::Op && toks[k].text == QLatin1String("=")) {
                const QVector<SrcTok> rhs = normalizeExprTokens(toks.mid(k + 1));
                return joinTokens(toks, 0, k + 1) + QLatin1Char(' ') + joinTokens(rhs, 0, rhs.size());
            }
        }
        return joinTokens(toks, 0, toks.size());
    }

    if (w0 == QLatin1String("return")) {
        if (toks.size() == 1)
            return QStringLiteral("return");
        const QVector<SrcTok> val = normalizeExprTokens(toks.mid(1));
        return QStringLiteral("return ") + joinTokens(val, 0, val.size());
    }

    if (toks[0].kind == SrcTokKind::Word && isStatementControlOrTypeKeyword(w0))
        return joinTokens(toks, 0, toks.size());

    // Assignment `lhs = expr` or `lhs += expr`
    for (int k = 1; k < toks.size(); ++k) {
        if (toks[k].kind == SrcTokKind::Op && toks[k].text == QLatin1String("("))
            break;
        if (toks[k].kind == SrcTokKind::Op
            && (toks[k].text == QLatin1String("=") || toks[k].text == QLatin1String("+=")
                || toks[k].text == QLatin1String("-=") || toks[k].text == QLatin1String("*=")
                || toks[k].text == QLatin1String("/=") || toks[k].text == QLatin1String("%="))) {
            const QVector<SrcTok> rhs = normalizeExprTokens(toks.mid(k + 1));
            return joinTokens(toks, 0, k + 1) + QLatin1Char(' ') + joinTokens(rhs, 0, rhs.size());
        }
    }

    // Check for command-style statement: `Func arg1 arg2` or `ref.Func arg1 arg2` or bare `Activate`
    if (toks[0].kind == SrcTokKind::Word && !isLiteralKeyword(w0)) {
        int calleeEnd = 1;
        QString calleeName = toks[0].text;
        QString calleeText = toks[0].text;
        if (toks.size() >= 3 && toks[1].kind == SrcTokKind::Op && toks[1].text == QLatin1String(".")
            && toks[2].kind == SrcTokKind::Word) {
            calleeEnd = 3;
            calleeName = toks[2].text;
            calleeText = toks[0].text + QLatin1Char('.') + toks[2].text;
        }

        if (toks.size() == calleeEnd) {
            if (isBuiltinName(calleeName.toLower()))
                return calleeText + QStringLiteral("()");
            return joinTokens(toks, 0, toks.size());
        }

        const SrcTok& next = toks[calleeEnd];
        const bool isStandardExprOp = (next.kind == SrcTokKind::Op
            && (next.text == QLatin1String("(") || next.text == QLatin1String("[")
                || next.text == QLatin1String(".") || next.text == QLatin1String("==")
                || next.text == QLatin1String("!=") || next.text == QLatin1String("<")
                || next.text == QLatin1String("<=") || next.text == QLatin1String(">")
                || next.text == QLatin1String(">=") || next.text == QLatin1String("&&")
                || next.text == QLatin1String("||") || next.text == QLatin1String("+")
                || next.text == QLatin1String("*") || next.text == QLatin1String("/")
                || next.text == QLatin1String("%") || next.text == QLatin1String("&")
                || next.text == QLatin1String("|")
                || (next.text == QLatin1String("-")
                    && !(isBuiltinName(calleeName.toLower())
                         && calleeEnd + 1 < toks.size()
                         && toks[calleeEnd + 1].kind == SrcTokKind::Number
                         && !toks[calleeEnd + 1].spaceBefore))));

        if (!isStandardExprOp) {
            QStringList args;
            int idx = calleeEnd;
            while (idx < toks.size()) {
                if (toks[idx].kind == SrcTokKind::Op && toks[idx].text == QLatin1String(",")) {
                    ++idx;
                    continue;
                }
                const QString arg = consumeCommandArg(toks, idx);
                if (!arg.isEmpty())
                    args.append(arg);
            }
            return calleeText + QLatin1Char('(') + args.join(QStringLiteral(", ")) + QLatin1Char(')');
        }
    }

    return joinTokens(toks, 0, toks.size());
}

// ─── Direct AST CodeGen (supports elseif, for-end, FieldAccess, locals) ─────

Value defaultValueForType(const QString& typeName)
{
    const QString t = typeName.toLower();
    if (t == QLatin1String("float"))
        return Value::fromFloat(0.0);
    if (t == QLatin1String("bool"))
        return Value::fromBool(false);
    if (t == QLatin1String("string") || t == QLatin1String("ref") || t == QLatin1String("reference"))
        return Value::fromString(QString());
    return Value::fromInt(0);
}

bool tryEvalConstantExpr(const Expr* e, Value& out)
{
    if (!e)
        return false;
    switch (e->kind) {
    case ExprKind::LiteralInt:
        out = Value::fromInt(e->intValue);
        return true;
    case ExprKind::LiteralFloat:
        out = Value::fromFloat(e->floatValue);
        return true;
    case ExprKind::LiteralString:
        out = Value::fromString(e->stringValue);
        return true;
    case ExprKind::LiteralBool:
        out = Value::fromBool(e->boolValue);
        return true;
    case ExprKind::LiteralNil:
        out = Value::nil();
        return true;
    case ExprKind::UnaryOp: {
        Value inner;
        if (!tryEvalConstantExpr(e->operand.get(), inner))
            return false;
        if (e->op == QLatin1String("-")) {
            out = (inner.type == ValueType::Float) ? Value::fromFloat(-inner.asFloat())
                                                   : Value::fromInt(-inner.asInt());
            return true;
        }
        if (e->op == QLatin1String("!")) {
            out = Value::fromBool(!inner.isTruthy());
            return true;
        }
        return false;
    }
    default:
        return false;
    }
}

class VmCodeGen {
public:
    QString scriptName;
    QHash<QString, Value> defaultLocals;

    BytecodeProgram compile(const ParseResult& program, bool collectTopLevelLocals)
    {
        m_collectTopLevelLocals = collectTopLevelLocals;
        compileBlock(program.statements, true);
        emitInstr(Opcode::Halt);
        m_prog.ok = true;
        return m_prog;
    }

private:
    int emitInstr(Opcode op)
    {
        m_prog.code.append(Instr{op});
        return m_prog.code.size() - 1;
    }

    int symbolIndex(const QString& name)
    {
        auto it = m_symbols.constFind(name);
        if (it != m_symbols.constEnd())
            return it.value();
        const int index = m_nextSymbol++;
        m_symbols.insert(name, index);
        m_prog.symbolNames.append(name);
        return index;
    }

    void compileBlock(const std::vector<StmtPtr>& block, bool keepLastExprValue)
    {
        for (size_t i = 0; i < block.size(); ++i) {
            const bool isLast = keepLastExprValue && (i + 1 == block.size());
            if (block[i])
                compileStmt(*block[i], isLast);
        }
    }

    void compileStmt(const Statement& stmt, bool keepExprValue)
    {
        switch (stmt.kind) {
        case StmtKind::Header:
            if (scriptName.isEmpty() && !stmt.funcName.isEmpty())
                scriptName = stmt.funcName;
            break;

        case StmtKind::Property:
        case StmtKind::Local: {
            Value def = defaultValueForType(stmt.typeName);
            if (stmt.value)
                tryEvalConstantExpr(stmt.value.get(), def);
            if (!stmt.funcName.isEmpty())
                defaultLocals.insert(stmt.funcName.toLower(), def);

            // Emit runtime initialization only when an explicit initializer exists
            // and we are compiling executable code (not top-level declaration block).
            if (stmt.value && !m_collectTopLevelLocals && !stmt.funcName.isEmpty()) {
                compileExpr(*stmt.value);
                const int idx = symbolIndex(stmt.funcName);
                const int storeIdx = emitInstr(Opcode::StoreVar);
                m_prog.code[storeIdx].operand = static_cast<quint32>(idx);
            }
            break;
        }

        case StmtKind::If: {
            QVector<int> endJumps;
            compileExpr(*stmt.condition);
            int nextBranchJz = emitInstr(Opcode::Jz);
            compileBlock(stmt.body, false);
            if (!stmt.branches.empty() || !stmt.elseBody.empty())
                endJumps.append(emitInstr(Opcode::Jmp));
            m_prog.code[nextBranchJz].operand = static_cast<quint32>(m_prog.code.size());

            for (size_t i = 0; i < stmt.branches.size(); ++i) {
                const auto& branch = stmt.branches[i];
                compileExpr(*branch.first);
                nextBranchJz = emitInstr(Opcode::Jz);
                compileBlock(branch.second, false);
                const bool hasMore = (i + 1 < stmt.branches.size()) || !stmt.elseBody.empty();
                if (hasMore)
                    endJumps.append(emitInstr(Opcode::Jmp));
                m_prog.code[nextBranchJz].operand = static_cast<quint32>(m_prog.code.size());
            }

            if (!stmt.elseBody.empty())
                compileBlock(stmt.elseBody, false);

            const quint32 endTarget = static_cast<quint32>(m_prog.code.size());
            for (int jmpIdx : endJumps)
                m_prog.code[jmpIdx].operand = endTarget;
            break;
        }

        case StmtKind::While: {
            const int whileStart = m_prog.code.size();
            compileExpr(*stmt.condition);
            const int jzIdx = emitInstr(Opcode::Jz);
            compileBlock(stmt.body, false);
            const int jmpIdx = emitInstr(Opcode::Jmp);
            m_prog.code[jmpIdx].operand = static_cast<quint32>(whileStart);
            m_prog.code[jzIdx].operand = static_cast<quint32>(m_prog.code.size());
            break;
        }

        case StmtKind::For: {
            const int varIdx = symbolIndex(stmt.forVar);
            if (stmt.forInit) {
                compileExpr(*stmt.forInit);
                const int storeIdx = emitInstr(Opcode::StoreVar);
                m_prog.code[storeIdx].operand = static_cast<quint32>(varIdx);
            }
            const int loopStart = m_prog.code.size();
            int jzIdx = -1;
            if (stmt.forEnd) {
                const int loadIdx = emitInstr(Opcode::LoadVar);
                m_prog.code[loadIdx].operand = static_cast<quint32>(varIdx);
                compileExpr(*stmt.forEnd);
                emitInstr(Opcode::Leq);
                jzIdx = emitInstr(Opcode::Jz);
            }
            compileBlock(stmt.body, false);
            const int loadInc = emitInstr(Opcode::LoadVar);
            m_prog.code[loadInc].operand = static_cast<quint32>(varIdx);
            const int pushOne = emitInstr(Opcode::PushInt);
            m_prog.code[pushOne].intValue = 1;
            emitInstr(Opcode::Add);
            const int storeInc = emitInstr(Opcode::StoreVar);
            m_prog.code[storeInc].operand = static_cast<quint32>(varIdx);
            const int jmpIdx = emitInstr(Opcode::Jmp);
            m_prog.code[jmpIdx].operand = static_cast<quint32>(loopStart);
            if (jzIdx >= 0)
                m_prog.code[jzIdx].operand = static_cast<quint32>(m_prog.code.size());
            break;
        }

        case StmtKind::Return:
            if (stmt.value) {
                compileExpr(*stmt.value);
                emitInstr(Opcode::RetVal);
            } else {
                emitInstr(Opcode::Ret);
            }
            break;

        case StmtKind::Let:
            if (stmt.value)
                compileExpr(*stmt.value);
            if (stmt.lhs && stmt.lhs->kind == ExprKind::Identifier) {
                const int index = symbolIndex(stmt.lhs->name);
                const int storeIdx = emitInstr(Opcode::StoreVar);
                m_prog.code[storeIdx].operand = static_cast<quint32>(index);
            }
            break;

        case StmtKind::ExprStmt:
            if (stmt.value) {
                compileExpr(*stmt.value);
                if (!keepExprValue)
                    emitInstr(Opcode::Pop);
            }
            break;

        case StmtKind::Function:
            break;
        }
    }

    void compileExpr(const Expr& expr)
    {
        switch (expr.kind) {
        case ExprKind::Identifier: {
            const int index = symbolIndex(expr.name);
            const int loadIdx = emitInstr(Opcode::LoadVar);
            m_prog.code[loadIdx].operand = static_cast<quint32>(index);
            break;
        }
        case ExprKind::LiteralInt: {
            const int idx = emitInstr(Opcode::PushInt);
            m_prog.code[idx].intValue = expr.intValue;
            break;
        }
        case ExprKind::LiteralFloat: {
            const int idx = emitInstr(Opcode::PushFloat);
            m_prog.code[idx].floatValue = expr.floatValue;
            break;
        }
        case ExprKind::LiteralString: {
            const int idx = emitInstr(Opcode::PushString);
            m_prog.code[idx].stringValue = expr.stringValue;
            break;
        }
        case ExprKind::LiteralBool: {
            const int idx = emitInstr(Opcode::PushBool);
            m_prog.code[idx].intValue = expr.boolValue ? 1 : 0;
            break;
        }
        case ExprKind::LiteralNil:
            emitInstr(Opcode::PushNil);
            break;
        case ExprKind::BinaryOp:
            compileExpr(*expr.left);
            compileExpr(*expr.right);
            if (expr.op == QLatin1String("+")) emitInstr(Opcode::Add);
            else if (expr.op == QLatin1String("-")) emitInstr(Opcode::Sub);
            else if (expr.op == QLatin1String("*")) emitInstr(Opcode::Mul);
            else if (expr.op == QLatin1String("/")) emitInstr(Opcode::Div);
            else if (expr.op == QLatin1String("%")) emitInstr(Opcode::Mod);
            else if (expr.op == QLatin1String("==")) emitInstr(Opcode::Eq);
            else if (expr.op == QLatin1String("!=")) emitInstr(Opcode::Neq);
            else if (expr.op == QLatin1String("<")) emitInstr(Opcode::Lt);
            else if (expr.op == QLatin1String("<=")) emitInstr(Opcode::Leq);
            else if (expr.op == QLatin1String(">")) emitInstr(Opcode::Gt);
            else if (expr.op == QLatin1String(">=")) emitInstr(Opcode::Geq);
            else if (expr.op == QLatin1String("&&")) emitInstr(Opcode::And);
            else if (expr.op == QLatin1String("||")) emitInstr(Opcode::Or);
            else if (expr.op == QLatin1String("&")) emitInstr(Opcode::BitAnd);
            else if (expr.op == QLatin1String("|")) emitInstr(Opcode::BitOr);
            break;
        case ExprKind::UnaryOp:
            compileExpr(*expr.operand);
            if (expr.op == QLatin1String("-")) emitInstr(Opcode::Neg);
            else if (expr.op == QLatin1String("!")) emitInstr(Opcode::Not);
            else if (expr.op == QLatin1String("~")) emitInstr(Opcode::BitNot);
            break;
        case ExprKind::Call: {
            if (expr.callee && expr.callee->kind == ExprKind::FieldAccess && expr.callee->base) {
                const int tagIdx = emitInstr(Opcode::PushString);
                m_prog.code[tagIdx].stringValue = QStringLiteral("__thiscall__:") + expr.callee->name;
                compileExpr(*expr.callee->base);
                for (const auto& arg : expr.args)
                    compileExpr(*arg);
                const int callIdx = emitInstr(Opcode::Call);
                m_prog.code[callIdx].operand = static_cast<quint32>(expr.args.size() + 1);
            } else {
                if (expr.callee)
                    compileExpr(*expr.callee);
                else
                    emitInstr(Opcode::PushNil);
                for (const auto& arg : expr.args)
                    compileExpr(*arg);
                const int callIdx = emitInstr(Opcode::Call);
                m_prog.code[callIdx].operand = static_cast<quint32>(expr.args.size());
            }
            break;
        }
        case ExprKind::FieldAccess: {
            // Bare `ref.Method` without parens (e.g., if parsed standalone)
            if (expr.base && expr.base->kind == ExprKind::Identifier) {
                const int idx = emitInstr(Opcode::PushString);
                m_prog.code[idx].stringValue = expr.base->name + QLatin1Char('.') + expr.name;
            } else {
                emitInstr(Opcode::PushString);
                m_prog.code.last().stringValue = expr.name;
            }
            break;
        }
        case ExprKind::Index:
            emitInstr(Opcode::PushNil);
            break;
        }
    }

    BytecodeProgram m_prog;
    QHash<QString, int> m_symbols;
    int m_nextSymbol = 0;
    bool m_collectTopLevelLocals = false;
};

// Case-insensitive lookup in a locals hash (fast exact/lowercase match first).
bool lookupLocal(const QHash<QString, Value>& locals, const QString& name, Value& out)
{
    auto exact = locals.constFind(name);
    if (exact != locals.constEnd()) {
        out = exact.value();
        return true;
    }
    const QString lower = name.toLower();
    if (lower != name) {
        auto lowerIt = locals.constFind(lower);
        if (lowerIt != locals.constEnd()) {
            out = lowerIt.value();
            return true;
        }
    }
    for (auto it = locals.constBegin(); it != locals.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            out = it.value();
            return true;
        }
    }
    return false;
}

void storeLocal(QHash<QString, Value>& locals, const QString& name, const Value& value)
{
    const QString lower = name.toLower();
    if (locals.contains(lower)) {
        locals[lower] = value;
        return;
    }
    if (locals.contains(name)) {
        locals[name] = value;
        return;
    }
    for (auto it = locals.begin(); it != locals.end(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            it.value() = value;
            return;
        }
    }
    locals.insert(lower, value);
}

void seedInstanceLocals(const CompiledUnit& unit, QHash<QString, Value>& target)
{
    for (auto it = unit.defaultLocals.constBegin(); it != unit.defaultLocals.constEnd(); ++it) {
        Value existing;
        if (!lookupLocal(target, it.key(), existing))
            target.insert(it.key(), it.value());
    }
}

} // namespace

// ─── VM Compilation ─────────────────────────────────────────────────────────

CompiledUnit VM::compileSource(const QString& source, bool isFragment)
{
    CompiledUnit unit;

    const QStringList rawLines = source.split(QLatin1Char('\n'));

    if (isFragment) {
        QStringList normLines;
        normLines.reserve(rawLines.size());
        for (const QString& raw : rawLines) {
            const QString clean = stripInlineComment(raw).trimmed();
            normLines.append(clean.isEmpty() ? QString() : normalizeExecutableLine(clean));
        }

        const ParseResult pr = parse(normLines.join(QLatin1Char('\n')));
        if (!pr.ok) {
            unit.ok = false;
            unit.error = pr.error;
            unit.errorLine = pr.errorLine;
            return unit;
        }

        VmCodeGen cg;
        unit.program = cg.compile(pr, false);
        unit.scriptName = cg.scriptName;
        unit.defaultLocals = cg.defaultLocals;
        unit.ok = unit.program.ok;
        unit.error = unit.program.error;
        unit.errorLine = unit.program.errorLine;
        return unit;
    }

    struct BlockSection {
        QString key;
        int startLine = 1;
        QStringList lines;
    };

    QStringList preambleLines;
    QVector<BlockSection> blocks;
    int activeBlockIdx = -1;

    for (int lineIdx = 0; lineIdx < rawLines.size(); ++lineIdx) {
        const int lineNo = lineIdx + 1;
        const QString clean = stripInlineComment(rawLines[lineIdx]).trimmed();
        if (clean.isEmpty()) {
            if (activeBlockIdx >= 0)
                blocks[activeBlockIdx].lines.append(QString());
            else
                preambleLines.append(QString());
            continue;
        }

        const QVector<SrcTok> toks = tokenizeLine(clean);
        if (toks.isEmpty())
            continue;

        const QString w0 = toks[0].text.toLower();

        if (w0 == QLatin1String("scn") || w0 == QLatin1String("scriptname")) {
            if (toks.size() >= 2 && unit.scriptName.isEmpty())
                unit.scriptName = toks[1].text;
            if (activeBlockIdx >= 0)
                blocks[activeBlockIdx].lines.append(QString());
            else
                preambleLines.append(QString());
            continue;
        }

        if (w0 == QLatin1String("begin")) {
            if (activeBlockIdx >= 0) {
                unit.ok = false;
                unit.error = QStringLiteral("Nested 'begin' block is not allowed");
                unit.errorLine = lineNo;
                return unit;
            }
            if (toks.size() < 2) {
                unit.ok = false;
                unit.error = QStringLiteral("Expected block type after 'begin'");
                unit.errorLine = lineNo;
                return unit;
            }
            const QString key = toks[1].text.toLower();
            int existing = -1;
            for (int b = 0; b < blocks.size(); ++b) {
                if (blocks[b].key == key) {
                    existing = b;
                    break;
                }
            }
            if (existing >= 0) {
                activeBlockIdx = existing;
            } else {
                BlockSection sec;
                sec.key = key;
                sec.startLine = lineNo + 1;
                blocks.append(sec);
                activeBlockIdx = blocks.size() - 1;
            }
            continue;
        }

        if (w0 == QLatin1String("end") || w0 == QLatin1String("endscript")) {
            if (activeBlockIdx < 0) {
                unit.ok = false;
                unit.error = QStringLiteral("Unexpected '%1' outside begin block").arg(w0);
                unit.errorLine = lineNo;
                return unit;
            }
            activeBlockIdx = -1;
            continue;
        }

        const QString normalized = normalizeExecutableLine(clean);
        if (activeBlockIdx >= 0)
            blocks[activeBlockIdx].lines.append(normalized);
        else
            preambleLines.append(normalized);
    }

    if (activeBlockIdx >= 0) {
        unit.ok = false;
        unit.error = QStringLiteral("Unterminated 'begin' block");
        unit.errorLine = blocks[activeBlockIdx].startLine - 1;
        return unit;
    }

    if (blocks.isEmpty()) {
        // Whole script without `begin ... end`: treat as a single program.
        const ParseResult pr = parse(preambleLines.join(QLatin1Char('\n')));
        if (!pr.ok) {
            unit.ok = false;
            unit.error = pr.error;
            unit.errorLine = pr.errorLine;
            return unit;
        }
        VmCodeGen cg;
        unit.program = cg.compile(pr, false);
        if (unit.scriptName.isEmpty())
            unit.scriptName = cg.scriptName;
        unit.defaultLocals = cg.defaultLocals;
        unit.ok = unit.program.ok;
        unit.error = unit.program.error;
        unit.errorLine = unit.program.errorLine;
        return unit;
    }

    // Parse preamble declarations (short/long/int/float/ref/string/bool)
    if (!preambleLines.isEmpty()) {
        const ParseResult preambleAst = parse(preambleLines.join(QLatin1Char('\n')));
        if (!preambleAst.ok) {
            unit.ok = false;
            unit.error = preambleAst.error;
            unit.errorLine = preambleAst.errorLine;
            return unit;
        }
        VmCodeGen preambleCg;
        preambleCg.compile(preambleAst, true);
        if (unit.scriptName.isEmpty())
            unit.scriptName = preambleCg.scriptName;
        unit.defaultLocals = preambleCg.defaultLocals;
    }

    // Compile each `begin <BlockType> ... end` block
    for (const BlockSection& sec : blocks) {
        const ParseResult blockAst = parse(sec.lines.join(QLatin1Char('\n')));
        if (!blockAst.ok) {
            unit.ok = false;
            unit.error = blockAst.error;
            unit.errorLine = sec.startLine + qMax(0, blockAst.errorLine - 1);
            return unit;
        }
        VmCodeGen blockCg;
        BytecodeProgram bp = blockCg.compile(blockAst, false);
        for (auto it = blockCg.defaultLocals.constBegin(); it != blockCg.defaultLocals.constEnd(); ++it) {
            if (!unit.defaultLocals.contains(it.key()))
                unit.defaultLocals.insert(it.key(), it.value());
        }
        unit.blockPrograms.insert(sec.key, std::move(bp));
    }

    unit.ok = true;
    return unit;
}

const CompiledUnit& VM::compileAndCache(const QString& cacheKey, const QString& source, bool isFragment)
{
    auto it = m_cache.constFind(cacheKey);
    if (it != m_cache.constEnd()) {
        const QSharedPointer<CacheEntry>& entry = it.value();
        if (entry->source == source && entry->isFragment == isFragment)
            return entry->unit;
    }

    auto entry = QSharedPointer<CacheEntry>::create();
    entry->source = source;
    entry->isFragment = isFragment;
    entry->unit = compileSource(source, isFragment);
    m_cache.insert(cacheKey, entry);
    return entry->unit;
}

void VM::clearCache()
{
    m_cache.clear();
}

// ─── VM Execution ───────────────────────────────────────────────────────────

ExecutionResult VM::execute(const BytecodeProgram& program,
                            ScriptHostInterface& host,
                            const ExecutionContext& ctx,
                            QHash<QString, Value>* instanceLocals) const
{
    ExecutionResult res;
    if (!program.ok) {
        res.ok = false;
        res.error = program.error.isEmpty() ? QStringLiteral("Invalid bytecode program") : program.error;
        return res;
    }

    if (program.code.isEmpty()) {
        res.ok = true;
        res.halted = true;
        return res;
    }

    QHash<QString, Value> fallbackLocals;
    QHash<QString, Value>& locals = instanceLocals ? *instanceLocals : fallbackLocals;

    QVector<Value> stack;
    stack.reserve(64);

    const auto pushVal = [&](const Value& v) -> bool {
        if (stack.size() >= ctx.maxStackDepth) {
            res.ok = false;
            res.error = QStringLiteral("Stack overflow");
            return false;
        }
        stack.append(v);
        return true;
    };

    const auto popVal = [&](Value& out) -> bool {
        if (stack.isEmpty()) {
            res.ok = false;
            res.error = QStringLiteral("Stack underflow");
            return false;
        }
        out = stack.takeLast();
        return true;
    };

    int pc = 0;
    const int codeSize = program.code.size();

    while (pc >= 0 && pc < codeSize) {
        ++res.instructionsExecuted;
        if (res.instructionsExecuted > ctx.maxInstructions) {
            res.ok = false;
            res.budgetExceeded = true;
            res.error = QStringLiteral("Instruction budget exceeded");
            return res;
        }

        const Instr& instr = program.code.at(pc);
        switch (instr.op) {
        case Opcode::Nop:
            ++pc;
            break;

        case Opcode::Halt:
        case Opcode::End:
            res.ok = true;
            res.halted = true;
            res.returnValue = stack.isEmpty() ? Value::nil() : stack.last();
            return res;

        case Opcode::Ret:
            res.ok = true;
            res.halted = true;
            res.returnValue = Value::nil();
            return res;

        case Opcode::RetVal: {
            Value v;
            if (!popVal(v))
                return res;
            res.ok = true;
            res.halted = true;
            res.returnValue = v;
            return res;
        }

        case Opcode::Jmp:
            if (instr.operand >= static_cast<quint32>(codeSize)) {
                res.ok = false;
                res.error = QStringLiteral("Jump target out of range");
                return res;
            }
            pc = static_cast<int>(instr.operand);
            break;

        case Opcode::Jz: {
            Value cond;
            if (!popVal(cond))
                return res;
            if (!cond.isTruthy()) {
                if (instr.operand >= static_cast<quint32>(codeSize)) {
                    res.ok = false;
                    res.error = QStringLiteral("Jump target out of range");
                    return res;
                }
                pc = static_cast<int>(instr.operand);
            } else {
                ++pc;
            }
            break;
        }

        case Opcode::Jnz: {
            Value cond;
            if (!popVal(cond))
                return res;
            if (cond.isTruthy()) {
                if (instr.operand >= static_cast<quint32>(codeSize)) {
                    res.ok = false;
                    res.error = QStringLiteral("Jump target out of range");
                    return res;
                }
                pc = static_cast<int>(instr.operand);
            } else {
                ++pc;
            }
            break;
        }

        case Opcode::PushInt:
            if (!pushVal(Value::fromInt(instr.intValue)))
                return res;
            ++pc;
            break;

        case Opcode::PushFloat:
            if (!pushVal(Value::fromFloat(instr.floatValue)))
                return res;
            ++pc;
            break;

        case Opcode::PushString:
            if (!pushVal(Value::fromString(instr.stringValue)))
                return res;
            ++pc;
            break;

        case Opcode::PushBool:
            if (!pushVal(Value::fromBool(instr.intValue != 0)))
                return res;
            ++pc;
            break;

        case Opcode::PushNil:
            if (!pushVal(Value::nil()))
                return res;
            ++pc;
            break;

        case Opcode::Pop: {
            Value discarded;
            if (!popVal(discarded))
                return res;
            ++pc;
            break;
        }

        case Opcode::Dup:
            if (stack.isEmpty()) {
                res.ok = false;
                res.error = QStringLiteral("Stack underflow");
                return res;
            }
            if (!pushVal(stack.last()))
                return res;
            ++pc;
            break;

        case Opcode::LoadVar: {
            if (instr.operand >= static_cast<quint32>(program.symbolNames.size())) {
                res.ok = false;
                res.error = QStringLiteral("Symbol index out of range");
                return res;
            }
            const QString& sym = program.symbolNames.at(static_cast<int>(instr.operand));
            Value val;
            if (!lookupLocal(locals, sym, val)) {
                // Unbound identifiers (builtin/host function names and unquoted IDs)
                // evaluate to their symbol name string.
                val = Value::fromString(sym);
            }
            if (!pushVal(val))
                return res;
            ++pc;
            break;
        }

        case Opcode::StoreVar: {
            if (instr.operand >= static_cast<quint32>(program.symbolNames.size())) {
                res.ok = false;
                res.error = QStringLiteral("Symbol index out of range");
                return res;
            }
            Value val;
            if (!popVal(val))
                return res;
            const QString& sym = program.symbolNames.at(static_cast<int>(instr.operand));
            storeLocal(locals, sym, val);
            ++pc;
            break;
        }

        case Opcode::Add: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            Value out;
            if (lhs.type == ValueType::String || rhs.type == ValueType::String)
                out = Value::fromString(lhs.asString() + rhs.asString());
            else if (lhs.type == ValueType::Float || rhs.type == ValueType::Float)
                out = Value::fromFloat(lhs.asFloat() + rhs.asFloat());
            else
                out = Value::fromInt(lhs.asInt() + rhs.asInt());
            if (!pushVal(out))
                return res;
            ++pc;
            break;
        }

        case Opcode::Sub: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            const Value out = (lhs.type == ValueType::Float || rhs.type == ValueType::Float)
                ? Value::fromFloat(lhs.asFloat() - rhs.asFloat())
                : Value::fromInt(lhs.asInt() - rhs.asInt());
            if (!pushVal(out))
                return res;
            ++pc;
            break;
        }

        case Opcode::Mul: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            const Value out = (lhs.type == ValueType::Float || rhs.type == ValueType::Float)
                ? Value::fromFloat(lhs.asFloat() * rhs.asFloat())
                : Value::fromInt(lhs.asInt() * rhs.asInt());
            if (!pushVal(out))
                return res;
            ++pc;
            break;
        }

        case Opcode::Div: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            if (lhs.type == ValueType::Float || rhs.type == ValueType::Float) {
                const double d = rhs.asFloat();
                if (d == 0.0) {
                    res.ok = false;
                    res.error = QStringLiteral("Division by zero");
                    return res;
                }
                if (!pushVal(Value::fromFloat(lhs.asFloat() / d)))
                    return res;
            } else {
                const qint64 d = rhs.asInt();
                if (d == 0) {
                    res.ok = false;
                    res.error = QStringLiteral("Division by zero");
                    return res;
                }
                const qint64 a = lhs.asInt();
                const qint64 q = (a == std::numeric_limits<qint64>::min() && d == -1)
                    ? std::numeric_limits<qint64>::max()
                    : (a / d);
                if (!pushVal(Value::fromInt(q)))
                    return res;
            }
            ++pc;
            break;
        }

        case Opcode::Mod: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            const qint64 d = rhs.asInt();
            if (d == 0) {
                res.ok = false;
                res.error = QStringLiteral("Modulo by zero");
                return res;
            }
            const qint64 a = lhs.asInt();
            const qint64 r = (a == std::numeric_limits<qint64>::min() && d == -1) ? 0 : (a % d);
            if (!pushVal(Value::fromInt(r)))
                return res;
            ++pc;
            break;
        }

        case Opcode::Neg: {
            Value v;
            if (!popVal(v))
                return res;
            const Value out = (v.type == ValueType::Float)
                ? Value::fromFloat(-v.asFloat())
                : Value::fromInt(-v.asInt());
            if (!pushVal(out))
                return res;
            ++pc;
            break;
        }

        case Opcode::Not: {
            Value v;
            if (!popVal(v))
                return res;
            if (!pushVal(Value::fromBool(!v.isTruthy())))
                return res;
            ++pc;
            break;
        }

        case Opcode::BitNot: {
            Value v;
            if (!popVal(v))
                return res;
            if (!pushVal(Value::fromInt(~v.asInt())))
                return res;
            ++pc;
            break;
        }

        case Opcode::BitAnd: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            if (!pushVal(Value::fromInt(lhs.asInt() & rhs.asInt())))
                return res;
            ++pc;
            break;
        }

        case Opcode::BitOr: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            if (!pushVal(Value::fromInt(lhs.asInt() | rhs.asInt())))
                return res;
            ++pc;
            break;
        }

        case Opcode::And: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            if (!pushVal(Value::fromBool(lhs.isTruthy() && rhs.isTruthy())))
                return res;
            ++pc;
            break;
        }

        case Opcode::Or: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            if (!pushVal(Value::fromBool(lhs.isTruthy() || rhs.isTruthy())))
                return res;
            ++pc;
            break;
        }

        case Opcode::Eq:
        case Opcode::Neq: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            bool eq = false;
            if (lhs.type == ValueType::Nil || rhs.type == ValueType::Nil)
                eq = (lhs.type == ValueType::Nil && rhs.type == ValueType::Nil);
            else if (lhs.type == ValueType::String && rhs.type == ValueType::String)
                eq = (lhs.stringVal == rhs.stringVal);
            else if (lhs.type == ValueType::Float || rhs.type == ValueType::Float)
                eq = (lhs.asFloat() == rhs.asFloat());
            else if (lhs.type == ValueType::Bool && rhs.type == ValueType::Bool)
                eq = (lhs.boolVal == rhs.boolVal);
            else
                eq = (lhs.asInt() == rhs.asInt());

            if (instr.op == Opcode::Neq)
                eq = !eq;
            if (!pushVal(Value::fromBool(eq)))
                return res;
            ++pc;
            break;
        }

        case Opcode::Lt:
        case Opcode::Leq:
        case Opcode::Gt:
        case Opcode::Geq: {
            Value rhs, lhs;
            if (!popVal(rhs) || !popVal(lhs))
                return res;
            bool cmp = false;
            if (lhs.type == ValueType::String && rhs.type == ValueType::String) {
                if (instr.op == Opcode::Lt) cmp = lhs.stringVal < rhs.stringVal;
                else if (instr.op == Opcode::Leq) cmp = lhs.stringVal <= rhs.stringVal;
                else if (instr.op == Opcode::Gt) cmp = lhs.stringVal > rhs.stringVal;
                else cmp = lhs.stringVal >= rhs.stringVal;
            } else if (lhs.type == ValueType::Float || rhs.type == ValueType::Float) {
                const double a = lhs.asFloat();
                const double b = rhs.asFloat();
                if (instr.op == Opcode::Lt) cmp = a < b;
                else if (instr.op == Opcode::Leq) cmp = a <= b;
                else if (instr.op == Opcode::Gt) cmp = a > b;
                else cmp = a >= b;
            } else {
                const qint64 a = lhs.asInt();
                const qint64 b = rhs.asInt();
                if (instr.op == Opcode::Lt) cmp = a < b;
                else if (instr.op == Opcode::Leq) cmp = a <= b;
                else if (instr.op == Opcode::Gt) cmp = a > b;
                else cmp = a >= b;
            }
            if (!pushVal(Value::fromBool(cmp)))
                return res;
            ++pc;
            break;
        }

        case Opcode::Call: {
            const int argCount = static_cast<int>(instr.operand);
            if (stack.size() < argCount + 1) {
                res.ok = false;
                res.error = QStringLiteral("Stack underflow in Call");
                return res;
            }
            QVector<Value> args(argCount);
            for (int a = argCount - 1; a >= 0; --a)
                args[a] = stack.takeLast();
            const Value calleeVal = stack.takeLast();
            QString funcName = calleeVal.asString();
            QString explicitTarget;

            static const QString kThisPrefix = QStringLiteral("__thiscall__:");
            if (funcName.startsWith(kThisPrefix)) {
                funcName = funcName.mid(kThisPrefix.size());
                if (!args.isEmpty()) {
                    explicitTarget = args.first().asString();
                    args.removeFirst();
                }
            }

            const Value ret = dispatchBuiltin(funcName, args, explicitTarget, host, ctx);
            if (!pushVal(ret))
                return res;
            ++pc;
            break;
        }
        }
    }

    res.ok = true;
    res.halted = true;
    res.returnValue = stack.isEmpty() ? Value::nil() : stack.last();
    return res;
}

ExecutionResult VM::executeUnit(const CompiledUnit& unit,
                                ScriptHostInterface& host,
                                const ExecutionContext& ctx,
                                QHash<QString, Value>* instanceLocals) const
{
    if (!unit.ok) {
        ExecutionResult err;
        err.ok = false;
        err.error = unit.error.isEmpty() ? QStringLiteral("Compilation failed") : unit.error;
        return err;
    }

    QHash<QString, Value> localFallback;
    QHash<QString, Value>& locals = instanceLocals ? *instanceLocals : localFallback;
    seedInstanceLocals(unit, locals);

    const QString blockKey = ctx.activeBlock.trimmed().toLower();
    if (!blockKey.isEmpty()) {
        auto it = unit.blockPrograms.constFind(blockKey);
        if (it != unit.blockPrograms.constEnd())
            return execute(it.value(), host, ctx, &locals);

        if (blockKey == QLatin1String("fragment") && !unit.program.code.isEmpty())
            return execute(unit.program, host, ctx, &locals);

        if (!unit.blockPrograms.isEmpty()) {
            ExecutionResult noop;
            noop.ok = true;
            noop.halted = true;
            return noop;
        }
    }

    if (!unit.program.code.isEmpty())
        return execute(unit.program, host, ctx, &locals);

    if (!unit.blockPrograms.isEmpty()) {
        auto gm = unit.blockPrograms.constFind(QStringLiteral("gamemode"));
        if (gm != unit.blockPrograms.constEnd())
            return execute(gm.value(), host, ctx, &locals);
        if (unit.blockPrograms.size() == 1)
            return execute(unit.blockPrograms.constBegin().value(), host, ctx, &locals);
    }

    ExecutionResult emptyRes;
    emptyRes.ok = true;
    emptyRes.halted = true;
    return emptyRes;
}

ExecutionResult VM::executeSource(const QString& cacheKey,
                                  const QString& source,
                                  bool isFragment,
                                  ScriptHostInterface& host,
                                  const ExecutionContext& ctx,
                                  QHash<QString, Value>* instanceLocals)
{
    const CompiledUnit& unit = compileAndCache(cacheKey, source, isFragment);
    return executeUnit(unit, host, ctx, instanceLocals);
}

} // namespace ObScript
