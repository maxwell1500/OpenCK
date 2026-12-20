#include "papyrusvm.hpp"

#include <QSet>
#include <QStringList>
#include <cmath>

namespace Papyrus {

namespace {

constexpr int kMaxRecursionDepth = 32;

// ─── Diagnostics helper ────────────────────────────────────────────────────

void addDiag(QVector<Diagnostic>* diags, int line, const QString& severity, const QString& message)
{
    if (!diags) {
        return;
    }
    Diagnostic d;
    d.line = line;
    d.severity = severity;
    d.message = message;
    diags->push_back(d);
}

ObScript::Value defaultForType(const QString& typeName)
{
    const QString lower = typeName.toLower();
    if (lower == QLatin1String("int")) {
        return ObScript::Value::fromInt(0);
    }
    if (lower == QLatin1String("float")) {
        return ObScript::Value::fromFloat(0.0);
    }
    if (lower == QLatin1String("bool")) {
        return ObScript::Value::fromBool(false);
    }
    if (lower == QLatin1String("string")) {
        return ObScript::Value::fromString(QString());
    }
    return ObScript::Value::nil();
}

// ─── Comment stripping (preserves line numbers) ────────────────────────────

struct LogicalLine {
    int lineNumber = 0; // 1-based
    QString text;
};

QVector<LogicalLine> preprocessLines(const QString& source)
{
    QVector<LogicalLine> out;
    const QStringList rawLines = source.split(QLatin1Char('\n'));

    bool inSlashSemiComment = false; // ;/ ... /;
    bool inSlashDashComment = false; // /- ... -/
    bool inBraceDoc = false;         // { ... }

    for (int i = 0; i < rawLines.size(); ++i) {
        const QString& raw = rawLines[i];
        QString clean;
        clean.reserve(raw.size());

        bool inString = false;
        const int n = raw.size();
        for (int j = 0; j < n; ++j) {
            const QChar c = raw[j];
            const QChar next = (j + 1 < n) ? raw[j + 1] : QChar();

            if (inSlashSemiComment) {
                if (c == QLatin1Char('/') && next == QLatin1Char(';')) {
                    inSlashSemiComment = false;
                    ++j;
                }
                continue;
            }
            if (inSlashDashComment) {
                if (c == QLatin1Char('-') && next == QLatin1Char('/')) {
                    inSlashDashComment = false;
                    ++j;
                }
                continue;
            }
            if (inBraceDoc) {
                if (c == QLatin1Char('}')) {
                    inBraceDoc = false;
                }
                continue;
            }

            if (inString) {
                clean.append(c);
                if (c == QLatin1Char('\\') && j + 1 < n) {
                    clean.append(raw[j + 1]);
                    ++j;
                } else if (c == QLatin1Char('"')) {
                    inString = false;
                }
                continue;
            }

            if (c == QLatin1Char('"')) {
                inString = true;
                clean.append(c);
                continue;
            }
            if (c == QLatin1Char(';') && next == QLatin1Char('/')) {
                inSlashSemiComment = true;
                ++j;
                continue;
            }
            if (c == QLatin1Char('/') && next == QLatin1Char('-')) {
                inSlashDashComment = true;
                ++j;
                continue;
            }
            if (c == QLatin1Char('{')) {
                inBraceDoc = true;
                continue;
            }
            if (c == QLatin1Char(';')) {
                break; // Line comment
            }
            clean.append(c);
        }

        const QString trimmed = clean.trimmed();
        if (!trimmed.isEmpty()) {
            LogicalLine ll;
            ll.lineNumber = i + 1;
            ll.text = trimmed;
            out.push_back(ll);
        }
    }
    return out;
}

// ─── Tokenizer ─────────────────────────────────────────────────────────────

enum class TokKind {
    End,
    Ident,
    Int,
    Float,
    String,
    LParen,
    RParen,
    Comma,
    Dot,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Eq,
    EqEq,
    NotEq,
    Lt,
    LtEq,
    Gt,
    GtEq,
    AndAnd,
    OrOr,
    Bang,
    PlusEq,
    MinusEq
};

struct Token {
    TokKind kind = TokKind::End;
    QString text;
    qint64 intVal = 0;
    double floatVal = 0.0;
};

QVector<Token> tokenize(const QString& text, int line, QVector<Diagnostic>* diags)
{
    QVector<Token> tokens;
    const int n = text.size();
    int i = 0;

    while (i < n) {
        const QChar c = text[i];
        if (c.isSpace()) {
            ++i;
            continue;
        }

        if (c == QLatin1Char('"')) {
            ++i;
            QString s;
            bool closed = false;
            while (i < n) {
                const QChar sc = text[i++];
                if (sc == QLatin1Char('\\') && i < n) {
                    const QChar esc = text[i++];
                    switch (esc.unicode()) {
                    case 'n': s.append(QLatin1Char('\n')); break;
                    case 't': s.append(QLatin1Char('\t')); break;
                    case 'r': s.append(QLatin1Char('\r')); break;
                    case '"': s.append(QLatin1Char('"')); break;
                    case '\\': s.append(QLatin1Char('\\')); break;
                    default: s.append(esc); break;
                    }
                } else if (sc == QLatin1Char('"')) {
                    closed = true;
                    break;
                } else {
                    s.append(sc);
                }
            }
            if (!closed) {
                addDiag(diags, line, QStringLiteral("error"), QStringLiteral("Unterminated string literal"));
            }
            Token t;
            t.kind = TokKind::String;
            t.text = s;
            tokens.push_back(t);
            continue;
        }

        if (c.isDigit()) {
            int start = i;
            if (c == QLatin1Char('0') && i + 1 < n
                && (text[i + 1] == QLatin1Char('x') || text[i + 1] == QLatin1Char('X'))) {
                i += 2;
                while (i < n && (text[i].isDigit() || (text[i].toLower() >= QLatin1Char('a') && text[i].toLower() <= QLatin1Char('f')))) {
                    ++i;
                }
                const QString lex = text.mid(start, i - start);
                bool ok = false;
                Token t;
                t.kind = TokKind::Int;
                t.text = lex;
                t.intVal = lex.toLongLong(&ok, 16);
                tokens.push_back(t);
                continue;
            }
            bool isFloat = false;
            while (i < n && text[i].isDigit()) {
                ++i;
            }
            if (i < n && text[i] == QLatin1Char('.') && i + 1 < n && text[i + 1].isDigit()) {
                isFloat = true;
                ++i;
                while (i < n && text[i].isDigit()) {
                    ++i;
                }
            }
            const QString lex = text.mid(start, i - start);
            Token t;
            t.text = lex;
            if (isFloat) {
                t.kind = TokKind::Float;
                t.floatVal = lex.toDouble();
            } else {
                t.kind = TokKind::Int;
                t.intVal = lex.toLongLong();
            }
            tokens.push_back(t);
            continue;
        }

        if (c.isLetter() || c == QLatin1Char('_')) {
            int start = i;
            while (i < n && (text[i].isLetterOrNumber() || text[i] == QLatin1Char('_'))) {
                ++i;
            }
            Token t;
            t.kind = TokKind::Ident;
            t.text = text.mid(start, i - start);
            tokens.push_back(t);
            continue;
        }

        const QChar next = (i + 1 < n) ? text[i + 1] : QChar();
        auto pushTwo = [&](TokKind k, const char* s) {
            Token t;
            t.kind = k;
            t.text = QLatin1String(s);
            tokens.push_back(t);
            i += 2;
        };
        auto pushOne = [&](TokKind k) {
            Token t;
            t.kind = k;
            t.text = QString(c);
            tokens.push_back(t);
            ++i;
        };

        if (c == QLatin1Char('=') && next == QLatin1Char('=')) { pushTwo(TokKind::EqEq, "=="); continue; }
        if (c == QLatin1Char('!') && next == QLatin1Char('=')) { pushTwo(TokKind::NotEq, "!="); continue; }
        if (c == QLatin1Char('<') && next == QLatin1Char('=')) { pushTwo(TokKind::LtEq, "<="); continue; }
        if (c == QLatin1Char('>') && next == QLatin1Char('=')) { pushTwo(TokKind::GtEq, ">="); continue; }
        if (c == QLatin1Char('&') && next == QLatin1Char('&')) { pushTwo(TokKind::AndAnd, "&&"); continue; }
        if (c == QLatin1Char('|') && next == QLatin1Char('|')) { pushTwo(TokKind::OrOr, "||"); continue; }
        if (c == QLatin1Char('+') && next == QLatin1Char('=')) { pushTwo(TokKind::PlusEq, "+="); continue; }
        if (c == QLatin1Char('-') && next == QLatin1Char('=')) { pushTwo(TokKind::MinusEq, "-="); continue; }

        switch (c.unicode()) {
        case '(': pushOne(TokKind::LParen); break;
        case ')': pushOne(TokKind::RParen); break;
        case ',': pushOne(TokKind::Comma); break;
        case '.': pushOne(TokKind::Dot); break;
        case '+': pushOne(TokKind::Plus); break;
        case '-': pushOne(TokKind::Minus); break;
        case '*': pushOne(TokKind::Star); break;
        case '/': pushOne(TokKind::Slash); break;
        case '%': pushOne(TokKind::Percent); break;
        case '=': pushOne(TokKind::Eq); break;
        case '<': pushOne(TokKind::Lt); break;
        case '>': pushOne(TokKind::Gt); break;
        case '!': pushOne(TokKind::Bang); break;
        default:
            addDiag(diags, line, QStringLiteral("error"),
                    QStringLiteral("Unexpected character '%1'").arg(c));
            ++i;
            break;
        }
    }

    Token endTok;
    endTok.kind = TokKind::End;
    tokens.push_back(endTok);
    return tokens;
}

// ─── Expression Parser ─────────────────────────────────────────────────────

class ExprParser {
public:
    ExprParser(const QVector<Token>& tokens, int line, QVector<Diagnostic>* diags, int startPos = 0)
        : m_tokens(tokens), m_line(line), m_diags(diags), m_pos(startPos)
    {
    }

    int pos() const { return m_pos; }
    bool atEnd() const { return peek().kind == TokKind::End; }

    QSharedPointer<Expr> parse()
    {
        return parseOr();
    }

    const Token& peek(int offset = 0) const
    {
        const int idx = m_pos + offset;
        if (idx >= 0 && idx < m_tokens.size()) {
            return m_tokens[idx];
        }
        return m_tokens.last();
    }

    Token advance()
    {
        const Token& t = peek();
        if (m_pos < m_tokens.size() - 1) {
            ++m_pos;
        }
        return t;
    }

    bool match(TokKind k)
    {
        if (peek().kind == k) {
            advance();
            return true;
        }
        return false;
    }

private:
    QSharedPointer<Expr> makeBinary(const QString& op, QSharedPointer<Expr> lhs, QSharedPointer<Expr> rhs)
    {
        auto e = QSharedPointer<Expr>::create();
        e->kind = Expr::Kind::Binary;
        e->line = m_line;
        e->name = op;
        e->args = { lhs, rhs };
        return e;
    }

    QSharedPointer<Expr> parseOr()
    {
        auto left = parseAnd();
        while (match(TokKind::OrOr)) {
            auto right = parseAnd();
            left = makeBinary(QStringLiteral("||"), left, right);
        }
        return left;
    }

    QSharedPointer<Expr> parseAnd()
    {
        auto left = parseEquality();
        while (match(TokKind::AndAnd)) {
            auto right = parseEquality();
            left = makeBinary(QStringLiteral("&&"), left, right);
        }
        return left;
    }

    QSharedPointer<Expr> parseEquality()
    {
        auto left = parseComparison();
        while (true) {
            if (match(TokKind::EqEq)) {
                left = makeBinary(QStringLiteral("=="), left, parseComparison());
            } else if (match(TokKind::NotEq)) {
                left = makeBinary(QStringLiteral("!="), left, parseComparison());
            } else {
                break;
            }
        }
        return left;
    }

    QSharedPointer<Expr> parseComparison()
    {
        auto left = parseAddSub();
        while (true) {
            if (match(TokKind::Lt)) {
                left = makeBinary(QStringLiteral("<"), left, parseAddSub());
            } else if (match(TokKind::LtEq)) {
                left = makeBinary(QStringLiteral("<="), left, parseAddSub());
            } else if (match(TokKind::Gt)) {
                left = makeBinary(QStringLiteral(">"), left, parseAddSub());
            } else if (match(TokKind::GtEq)) {
                left = makeBinary(QStringLiteral(">="), left, parseAddSub());
            } else {
                break;
            }
        }
        return left;
    }

    QSharedPointer<Expr> parseAddSub()
    {
        auto left = parseMulDiv();
        while (true) {
            if (match(TokKind::Plus)) {
                left = makeBinary(QStringLiteral("+"), left, parseMulDiv());
            } else if (match(TokKind::Minus)) {
                left = makeBinary(QStringLiteral("-"), left, parseMulDiv());
            } else {
                break;
            }
        }
        return left;
    }

    QSharedPointer<Expr> parseMulDiv()
    {
        auto left = parseUnary();
        while (true) {
            if (match(TokKind::Star)) {
                left = makeBinary(QStringLiteral("*"), left, parseUnary());
            } else if (match(TokKind::Slash)) {
                left = makeBinary(QStringLiteral("/"), left, parseUnary());
            } else if (match(TokKind::Percent)) {
                left = makeBinary(QStringLiteral("%"), left, parseUnary());
            } else {
                break;
            }
        }
        return left;
    }

    QSharedPointer<Expr> parseUnary()
    {
        if (match(TokKind::Bang)) {
            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Unary;
            e->line = m_line;
            e->name = QStringLiteral("!");
            e->args = { parseUnary() };
            return e;
        }
        if (match(TokKind::Minus)) {
            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Unary;
            e->line = m_line;
            e->name = QStringLiteral("-");
            e->args = { parseUnary() };
            return e;
        }
        if (match(TokKind::Plus)) {
            return parseUnary();
        }
        return parsePrimary();
    }

    QSharedPointer<Expr> parsePrimary()
    {
        const Token tok = peek();
        if (tok.kind == TokKind::Int) {
            advance();
            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Literal;
            e->line = m_line;
            e->literal = ObScript::Value::fromInt(tok.intVal);
            return e;
        }
        if (tok.kind == TokKind::Float) {
            advance();
            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Literal;
            e->line = m_line;
            e->literal = ObScript::Value::fromFloat(tok.floatVal);
            return e;
        }
        if (tok.kind == TokKind::String) {
            advance();
            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Literal;
            e->line = m_line;
            e->literal = ObScript::Value::fromString(tok.text);
            return e;
        }
        if (tok.kind == TokKind::LParen) {
            advance();
            auto inner = parseOr();
            if (!match(TokKind::RParen)) {
                addDiag(m_diags, m_line, QStringLiteral("error"), QStringLiteral("Expected ')'"));
            }
            return inner;
        }
        if (tok.kind == TokKind::Ident) {
            advance();
            const QString lower = tok.text.toLower();
            if (lower == QLatin1String("true")) {
                auto e = QSharedPointer<Expr>::create();
                e->kind = Expr::Kind::Literal;
                e->line = m_line;
                e->literal = ObScript::Value::fromBool(true);
                return e;
            }
            if (lower == QLatin1String("false")) {
                auto e = QSharedPointer<Expr>::create();
                e->kind = Expr::Kind::Literal;
                e->line = m_line;
                e->literal = ObScript::Value::fromBool(false);
                return e;
            }
            if (lower == QLatin1String("none")) {
                auto e = QSharedPointer<Expr>::create();
                e->kind = Expr::Kind::Literal;
                e->line = m_line;
                e->literal = ObScript::Value::nil();
                return e;
            }

            // Member access or qualified call: Obj.Member or Obj.Method(...)
            if (match(TokKind::Dot)) {
                const Token member = peek();
                if (member.kind != TokKind::Ident) {
                    addDiag(m_diags, m_line, QStringLiteral("error"),
                            QStringLiteral("Expected identifier after '.'"));
                    auto e = QSharedPointer<Expr>::create();
                    e->kind = Expr::Kind::Literal;
                    e->line = m_line;
                    return e;
                }
                advance();
                if (match(TokKind::LParen)) {
                    auto e = QSharedPointer<Expr>::create();
                    e->kind = Expr::Kind::Call;
                    e->line = m_line;
                    e->objectName = tok.text;
                    e->name = member.text;
                    parseArgList(e->args);
                    return e;
                }
                auto e = QSharedPointer<Expr>::create();
                e->kind = Expr::Kind::MemberAccess;
                e->line = m_line;
                e->objectName = tok.text;
                e->name = member.text;
                return e;
            }

            // Unqualified call: Foo(...)
            if (match(TokKind::LParen)) {
                auto e = QSharedPointer<Expr>::create();
                e->kind = Expr::Kind::Call;
                e->line = m_line;
                e->name = tok.text;
                parseArgList(e->args);
                return e;
            }

            auto e = QSharedPointer<Expr>::create();
            e->kind = Expr::Kind::Var;
            e->line = m_line;
            e->name = tok.text;
            return e;
        }

        addDiag(m_diags, m_line, QStringLiteral("error"),
                tok.kind == TokKind::End
                    ? QStringLiteral("Unexpected end of expression")
                    : QStringLiteral("Unexpected token '%1' in expression").arg(tok.text));
        auto e = QSharedPointer<Expr>::create();
        e->kind = Expr::Kind::Literal;
        e->line = m_line;
        return e;
    }

    void parseArgList(QVector<QSharedPointer<Expr>>& args)
    {
        if (match(TokKind::RParen)) {
            return;
        }
        while (true) {
            args.push_back(parseOr());
            if (match(TokKind::Comma)) {
                continue;
            }
            if (match(TokKind::RParen)) {
                return;
            }
            addDiag(m_diags, m_line, QStringLiteral("error"),
                    QStringLiteral("Expected ',' or ')' in argument list"));
            return;
        }
    }

    const QVector<Token>& m_tokens;
    int m_line = 0;
    QVector<Diagnostic>* m_diags = nullptr;
    int m_pos = 0;
};

QSharedPointer<Expr> parseExprSlice(const QVector<Token>& tokens, int startPos, int line, QVector<Diagnostic>* diags)
{
    ExprParser p(tokens, line, diags, startPos);
    auto expr = p.parse();
    if (!p.atEnd()) {
        addDiag(diags, line, QStringLiteral("error"),
                QStringLiteral("Unexpected trailing token '%1'").arg(p.peek().text));
    }
    return expr;
}

bool parseParamList(const QVector<Token>& tokens, int startPos, int line,
                    QVector<ParamDef>& outParams, QVector<Diagnostic>* diags)
{
    int pos = startPos;
    if (pos >= tokens.size() || tokens[pos].kind != TokKind::LParen) {
        addDiag(diags, line, QStringLiteral("error"), QStringLiteral("Expected '(' in parameter list"));
        return false;
    }
    ++pos;
    if (pos < tokens.size() && tokens[pos].kind == TokKind::RParen) {
        return true;
    }
    while (pos < tokens.size()) {
        if (tokens[pos].kind != TokKind::Ident) {
            addDiag(diags, line, QStringLiteral("error"), QStringLiteral("Expected parameter type"));
            return false;
        }
        ParamDef param;
        param.typeName = tokens[pos++].text;
        if (pos >= tokens.size() || tokens[pos].kind != TokKind::Ident) {
            addDiag(diags, line, QStringLiteral("error"), QStringLiteral("Expected parameter name"));
            return false;
        }
        param.name = tokens[pos++].text;
        if (pos < tokens.size() && tokens[pos].kind == TokKind::Eq) {
            ++pos;
            param.hasDefault = true;
            if (pos < tokens.size()) {
                const Token& dv = tokens[pos++];
                if (dv.kind == TokKind::Int) {
                    param.defaultValue = ObScript::Value::fromInt(dv.intVal);
                } else if (dv.kind == TokKind::Float) {
                    param.defaultValue = ObScript::Value::fromFloat(dv.floatVal);
                } else if (dv.kind == TokKind::String) {
                    param.defaultValue = ObScript::Value::fromString(dv.text);
                } else if (dv.kind == TokKind::Ident) {
                    const QString dl = dv.text.toLower();
                    if (dl == QLatin1String("true")) {
                        param.defaultValue = ObScript::Value::fromBool(true);
                    } else if (dl == QLatin1String("false")) {
                        param.defaultValue = ObScript::Value::fromBool(false);
                    } else {
                        param.defaultValue = ObScript::Value::nil();
                    }
                }
            }
        }
        outParams.push_back(param);
        if (pos < tokens.size() && tokens[pos].kind == TokKind::Comma) {
            ++pos;
            continue;
        }
        if (pos < tokens.size() && tokens[pos].kind == TokKind::RParen) {
            return true;
        }
        addDiag(diags, line, QStringLiteral("error"), QStringLiteral("Expected ',' or ')' in parameter list"));
        return false;
    }
    return false;
}

bool isKnownTypeOrIdent(const QVector<Token>& tokens, int pos)
{
    return pos + 1 < tokens.size()
        && tokens[pos].kind == TokKind::Ident
        && tokens[pos + 1].kind == TokKind::Ident;
}

// ─── Statement Parser ──────────────────────────────────────────────────────

struct BlockFrame {
    enum class Kind { Root, If, While };
    Kind kind = Kind::Root;
    QSharedPointer<Stmt> stmt;
    QVector<QSharedPointer<Stmt>>* activeBody = nullptr;
    int openLine = 0;
};

QSharedPointer<Stmt> parseSingleStmt(const QVector<Token>& tokens, int line, QVector<Diagnostic>* diags)
{
    if (tokens.isEmpty() || tokens[0].kind == TokKind::End) {
        return nullptr;
    }

    const QString firstLower = (tokens[0].kind == TokKind::Ident) ? tokens[0].text.toLower() : QString();

    if (firstLower == QLatin1String("return")) {
        auto s = QSharedPointer<Stmt>::create();
        s->kind = Stmt::Kind::Return;
        s->line = line;
        if (tokens.size() > 2 || tokens[1].kind != TokKind::End) {
            s->expr = parseExprSlice(tokens, 1, line, diags);
        }
        return s;
    }

    // Assignment: ident (= | += | -=) expr
    if (tokens[0].kind == TokKind::Ident && tokens.size() >= 3
        && (tokens[1].kind == TokKind::Eq || tokens[1].kind == TokKind::PlusEq || tokens[1].kind == TokKind::MinusEq)) {
        auto s = QSharedPointer<Stmt>::create();
        s->kind = Stmt::Kind::Assign;
        s->line = line;
        s->targetName = tokens[0].text;
        s->op = tokens[1].text;
        s->expr = parseExprSlice(tokens, 2, line, diags);
        return s;
    }

    // Local variable declaration: Type Name [= expr]
    if (isKnownTypeOrIdent(tokens, 0)) {
        const QString secondLower = tokens[1].text.toLower();
        if (secondLower != QLatin1String("property")) {
            if (tokens.size() == 3 && tokens[2].kind == TokKind::End) {
                auto s = QSharedPointer<Stmt>::create();
                s->kind = Stmt::Kind::VarDecl;
                s->line = line;
                s->typeName = tokens[0].text;
                s->targetName = tokens[1].text;
                return s;
            }
            if (tokens.size() >= 4 && tokens[2].kind == TokKind::Eq) {
                auto s = QSharedPointer<Stmt>::create();
                s->kind = Stmt::Kind::VarDecl;
                s->line = line;
                s->typeName = tokens[0].text;
                s->targetName = tokens[1].text;
                s->expr = parseExprSlice(tokens, 3, line, diags);
                return s;
            }
        }
    }

    // Expression statement (e.g. function call)
    auto s = QSharedPointer<Stmt>::create();
    s->kind = Stmt::Kind::ExprStmt;
    s->line = line;
    s->expr = parseExprSlice(tokens, 0, line, diags);
    return s;
}

// ─── Execution Engine ──────────────────────────────────────────────────────

struct ExecEnv {
    const CompiledScript* script = nullptr;
    ObScript::ScriptHostInterface* host = nullptr;
    const ObScript::ExecutionContext* ctx = nullptr;
    VM::InstanceState* state = nullptr;
    QVector<Diagnostic>* diags = nullptr;
    QSet<QString> propertyNamesLower;
    int instructions = 0;
    int recursionDepth = 0;
    bool budgetExceeded = false;

    bool tick(int line)
    {
        ++instructions;
        if (ctx->maxInstructions > 0 && instructions > ctx->maxInstructions) {
            if (!budgetExceeded) {
                budgetExceeded = true;
                addDiag(diags, line, QStringLiteral("error"),
                        QStringLiteral("Instruction budget exceeded (max %1)").arg(ctx->maxInstructions));
            }
            return false;
        }
        return true;
    }
};

struct Frame {
    QHash<QString, ObScript::Value> locals;
    bool returned = false;
    ObScript::Value returnValue;
};

ObScript::Value evalExpr(const QSharedPointer<Expr>& expr, ExecEnv& env, Frame& frame);

ObScript::Value lookupVar(const QString& name, ExecEnv& env, const Frame& frame)
{
    const QString key = name.toLower();
    if (key == QLatin1String("self")) {
        return ObScript::Value::fromString(env.ctx->selfRefId.isEmpty() ? env.ctx->selfEditorId : env.ctx->selfRefId);
    }
    auto locIt = frame.locals.constFind(key);
    if (locIt != frame.locals.constEnd()) {
        return locIt.value();
    }
    auto stateIt = env.state->vars.constFind(key);
    if (stateIt != env.state->vars.constEnd()) {
        return stateIt.value();
    }
    return ObScript::Value::nil();
}

void assignVar(const QString& name, const ObScript::Value& val, ExecEnv& env, Frame& frame)
{
    const QString key = name.toLower();
    if (frame.locals.contains(key)) {
        frame.locals[key] = val;
        return;
    }
    if (env.propertyNamesLower.contains(key) || env.state->vars.contains(key)) {
        env.state->vars[key] = val;
        return;
    }
    env.state->vars[key] = val;
}

bool valuesEqual(const ObScript::Value& a, const ObScript::Value& b)
{
    if (a.type == ObScript::ValueType::Nil && b.type == ObScript::ValueType::Nil) {
        return true;
    }
    if (a.type == ObScript::ValueType::Nil || b.type == ObScript::ValueType::Nil) {
        return false;
    }
    if (a.type == ObScript::ValueType::String || b.type == ObScript::ValueType::String) {
        return a.asString().compare(b.asString(), Qt::CaseInsensitive) == 0;
    }
    if (a.type == ObScript::ValueType::Bool && b.type == ObScript::ValueType::Bool) {
        return a.boolVal == b.boolVal;
    }
    if (a.type == ObScript::ValueType::Int && b.type == ObScript::ValueType::Int) {
        return a.intVal == b.intVal;
    }
    return a.asFloat() == b.asFloat();
}

QString resolveTargetRef(const QString& objectName, ExecEnv& env, const Frame& frame)
{
    if (objectName.isEmpty() || objectName.compare(QLatin1String("self"), Qt::CaseInsensitive) == 0) {
        return env.ctx->selfRefId;
    }
    const ObScript::Value v = lookupVar(objectName, env, frame);
    if (v.type == ObScript::ValueType::String && !v.stringVal.isEmpty()) {
        return v.stringVal;
    }
    return objectName;
}

bool execCallable(const CallableDef& def,
                  const QVector<ObScript::Value>& args,
                  ExecEnv& env,
                  ObScript::Value& outReturn);

ObScript::Value dispatchCall(const QString& objectName,
                             const QString& funcName,
                             const QVector<ObScript::Value>& args,
                             int line,
                             ExecEnv& env,
                             const Frame& frame)
{
    const QString objLower = objectName.toLower();
    const QString fnLower = funcName.toLower();
    const bool isSelfOrUnqualified = objLower.isEmpty() || objLower == QLatin1String("self");

    // Script-defined function call
    if (isSelfOrUnqualified) {
        auto it = env.script->functions.constFind(fnLower);
        if (it != env.script->functions.constEnd()) {
            ObScript::Value ret;
            execCallable(it.value(), args, env, ret);
            return ret;
        }
    }

    auto argStr = [&](int i) -> QString { return (i < args.size()) ? args[i].asString() : QString(); };
    auto argInt = [&](int i, int def = 0) -> int { return (i < args.size()) ? static_cast<int>(args[i].asInt()) : def; };
    auto argFlt = [&](int i, double def = 0.0) -> double { return (i < args.size()) ? args[i].asFloat() : def; };

    // Debug.*
    if (objLower == QLatin1String("debug")) {
        if (fnLower == QLatin1String("notification") || fnLower == QLatin1String("messagebox")
            || fnLower == QLatin1String("trace")) {
            env.host->showMessage(argStr(0));
            return ObScript::Value::nil();
        }
    }

    // Game.*
    if (objLower == QLatin1String("game")) {
        if (fnLower == QLatin1String("getplayer")) {
            return ObScript::Value::fromString(QStringLiteral("player"));
        }
    }

    // Quests
    if (fnLower == QLatin1String("setstage")) {
        if (args.size() >= 2) {
            env.host->setQuestStage(argStr(0), argInt(1));
        } else {
            const QString questId = !objectName.isEmpty() && !isSelfOrUnqualified
                ? resolveTargetRef(objectName, env, frame)
                : (env.ctx->selfEditorId.isEmpty() ? env.ctx->selfRefId : env.ctx->selfEditorId);
            env.host->setQuestStage(questId, argInt(0));
        }
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("setqueststage")) {
        env.host->setQuestStage(argStr(0), argInt(1));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("getstage") || fnLower == QLatin1String("getqueststage")) {
        const QString questId = !args.isEmpty()
            ? argStr(0)
            : (!objectName.isEmpty() && !isSelfOrUnqualified
                ? resolveTargetRef(objectName, env, frame)
                : (env.ctx->selfEditorId.isEmpty() ? env.ctx->selfRefId : env.ctx->selfEditorId));
        return ObScript::Value::fromInt(env.host->getQuestStage(questId));
    }

    // Inventory
    if (fnLower == QLatin1String("additem")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        env.host->addItem(argStr(0), args.size() >= 2 ? argInt(1, 1) : 1, target);
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("removeitem")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        env.host->removeItem(argStr(0), args.size() >= 2 ? argInt(1, 1) : 1, target);
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("getitemcount")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        return ObScript::Value::fromInt(env.host->getItemCount(argStr(0), target));
    }

    // Actor values
    if (fnLower == QLatin1String("modactorvalue")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        env.host->modActorValue(argStr(0), argFlt(1), target);
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("getactorvalue")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        return ObScript::Value::fromFloat(env.host->getActorValue(argStr(0), target));
    }
    if (fnLower == QLatin1String("setactorvalue")) {
        const QString target = resolveTargetRef(objectName, env, frame);
        env.host->setActorValue(argStr(0), argFlt(1), target);
        return ObScript::Value::nil();
    }

    // World / Refs
    if (fnLower == QLatin1String("enable")) {
        env.host->enableRef(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("disable")) {
        env.host->disableRef(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("activate")) {
        env.host->activateRef(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("unlock")) {
        env.host->unlockRef(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }

    // Combat / Audio / Spawning
    if (fnLower == QLatin1String("cast")) {
        const QString spellId = argStr(0);
        const QString target = args.size() >= 2 ? argStr(1) : resolveTargetRef(objectName, env, frame);
        env.host->castSpell(spellId, target);
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("play") || fnLower == QLatin1String("playsound")) {
        env.host->playSound(args.isEmpty() && !objectName.isEmpty() ? resolveTargetRef(objectName, env, frame) : argStr(0));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("kill")) {
        env.host->killActor(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("resurrect")) {
        env.host->resurrectActor(resolveTargetRef(objectName, env, frame));
        return ObScript::Value::nil();
    }
    if (fnLower == QLatin1String("spawnactor")) {
        env.host->spawnActor(argStr(0), argFlt(1), argFlt(2), argFlt(3));
        return ObScript::Value::nil();
    }

    Q_UNUSED(line);
    const QString fullName = objectName.isEmpty() ? funcName : (objectName + QLatin1Char('.') + funcName);
    return env.host->callCustom(fullName, args, env.ctx->selfRefId);
}

ObScript::Value evalExpr(const QSharedPointer<Expr>& expr, ExecEnv& env, Frame& frame)
{
    if (!expr || env.budgetExceeded) {
        return ObScript::Value::nil();
    }

    switch (expr->kind) {
    case Expr::Kind::Literal:
        return expr->literal;

    case Expr::Kind::Var:
        return lookupVar(expr->name, env, frame);

    case Expr::Kind::MemberAccess: {
        // Basic property/member lookup; fallback to nil
        const QString full = expr->objectName + QLatin1Char('.') + expr->name;
        const ObScript::Value v = lookupVar(full, env, frame);
        return v;
    }

    case Expr::Kind::Unary: {
        if (expr->args.isEmpty()) {
            return ObScript::Value::nil();
        }
        const ObScript::Value v = evalExpr(expr->args[0], env, frame);
        if (expr->name == QLatin1String("!")) {
            return ObScript::Value::fromBool(!v.isTruthy());
        }
        if (expr->name == QLatin1String("-")) {
            if (v.type == ObScript::ValueType::Float) {
                return ObScript::Value::fromFloat(-v.floatVal);
            }
            return ObScript::Value::fromInt(-v.asInt());
        }
        return v;
    }

    case Expr::Kind::Binary: {
        if (expr->args.size() < 2) {
            return ObScript::Value::nil();
        }
        const QString& op = expr->name;

        // Short-circuit logical operators
        if (op == QLatin1String("&&")) {
            const ObScript::Value l = evalExpr(expr->args[0], env, frame);
            if (!l.isTruthy()) {
                return ObScript::Value::fromBool(false);
            }
            return ObScript::Value::fromBool(evalExpr(expr->args[1], env, frame).isTruthy());
        }
        if (op == QLatin1String("||")) {
            const ObScript::Value l = evalExpr(expr->args[0], env, frame);
            if (l.isTruthy()) {
                return ObScript::Value::fromBool(true);
            }
            return ObScript::Value::fromBool(evalExpr(expr->args[1], env, frame).isTruthy());
        }

        const ObScript::Value l = evalExpr(expr->args[0], env, frame);
        const ObScript::Value r = evalExpr(expr->args[1], env, frame);

        if (op == QLatin1String("==")) return ObScript::Value::fromBool(valuesEqual(l, r));
        if (op == QLatin1String("!=")) return ObScript::Value::fromBool(!valuesEqual(l, r));
        if (op == QLatin1String("<"))  return ObScript::Value::fromBool(l.asFloat() < r.asFloat());
        if (op == QLatin1String("<=")) return ObScript::Value::fromBool(l.asFloat() <= r.asFloat());
        if (op == QLatin1String(">"))  return ObScript::Value::fromBool(l.asFloat() > r.asFloat());
        if (op == QLatin1String(">=")) return ObScript::Value::fromBool(l.asFloat() >= r.asFloat());

        if (op == QLatin1String("+")) {
            if (l.type == ObScript::ValueType::String || r.type == ObScript::ValueType::String) {
                return ObScript::Value::fromString(l.asString() + r.asString());
            }
            if (l.type == ObScript::ValueType::Float || r.type == ObScript::ValueType::Float) {
                return ObScript::Value::fromFloat(l.asFloat() + r.asFloat());
            }
            return ObScript::Value::fromInt(l.asInt() + r.asInt());
        }
        if (op == QLatin1String("-")) {
            if (l.type == ObScript::ValueType::Float || r.type == ObScript::ValueType::Float) {
                return ObScript::Value::fromFloat(l.asFloat() - r.asFloat());
            }
            return ObScript::Value::fromInt(l.asInt() - r.asInt());
        }
        if (op == QLatin1String("*")) {
            if (l.type == ObScript::ValueType::Float || r.type == ObScript::ValueType::Float) {
                return ObScript::Value::fromFloat(l.asFloat() * r.asFloat());
            }
            return ObScript::Value::fromInt(l.asInt() * r.asInt());
        }
        if (op == QLatin1String("/")) {
            if (l.type == ObScript::ValueType::Float || r.type == ObScript::ValueType::Float) {
                const double denom = r.asFloat();
                if (denom == 0.0) {
                    addDiag(env.diags, expr->line, QStringLiteral("warning"),
                            QStringLiteral("Division by zero"));
                    return ObScript::Value::fromFloat(0.0);
                }
                return ObScript::Value::fromFloat(l.asFloat() / denom);
            }
            const qint64 denom = r.asInt();
            if (denom == 0) {
                addDiag(env.diags, expr->line, QStringLiteral("warning"),
                        QStringLiteral("Division by zero"));
                return ObScript::Value::fromInt(0);
            }
            return ObScript::Value::fromInt(l.asInt() / denom);
        }
        if (op == QLatin1String("%")) {
            const qint64 denom = r.asInt();
            if (denom == 0) {
                addDiag(env.diags, expr->line, QStringLiteral("warning"),
                        QStringLiteral("Modulo by zero"));
                return ObScript::Value::fromInt(0);
            }
            return ObScript::Value::fromInt(l.asInt() % denom);
        }
        return ObScript::Value::nil();
    }

    case Expr::Kind::Call: {
        QVector<ObScript::Value> evaluatedArgs;
        evaluatedArgs.reserve(expr->args.size());
        for (const auto& a : expr->args) {
            evaluatedArgs.push_back(evalExpr(a, env, frame));
            if (env.budgetExceeded) {
                return ObScript::Value::nil();
            }
        }
        return dispatchCall(expr->objectName, expr->name, evaluatedArgs, expr->line, env, frame);
    }
    }
    return ObScript::Value::nil();
}

void execStmts(const QVector<QSharedPointer<Stmt>>& stmts, ExecEnv& env, Frame& frame)
{
    for (const auto& s : stmts) {
        if (!s || frame.returned || env.budgetExceeded) {
            return;
        }
        if (!env.tick(s->line)) {
            return;
        }

        switch (s->kind) {
        case Stmt::Kind::VarDecl: {
            const QString key = s->targetName.toLower();
            if (s->expr) {
                frame.locals[key] = evalExpr(s->expr, env, frame);
            } else {
                frame.locals[key] = defaultForType(s->typeName);
            }
            break;
        }
        case Stmt::Kind::Assign: {
            const ObScript::Value rhs = evalExpr(s->expr, env, frame);
            if (env.budgetExceeded) {
                return;
            }
            if (s->op == QLatin1String("=")) {
                assignVar(s->targetName, rhs, env, frame);
            } else {
                const ObScript::Value cur = lookupVar(s->targetName, env, frame);
                if (s->op == QLatin1String("+=")) {
                    if (cur.type == ObScript::ValueType::String || rhs.type == ObScript::ValueType::String) {
                        assignVar(s->targetName, ObScript::Value::fromString(cur.asString() + rhs.asString()), env, frame);
                    } else if (cur.type == ObScript::ValueType::Float || rhs.type == ObScript::ValueType::Float) {
                        assignVar(s->targetName, ObScript::Value::fromFloat(cur.asFloat() + rhs.asFloat()), env, frame);
                    } else {
                        assignVar(s->targetName, ObScript::Value::fromInt(cur.asInt() + rhs.asInt()), env, frame);
                    }
                } else if (s->op == QLatin1String("-=")) {
                    if (cur.type == ObScript::ValueType::Float || rhs.type == ObScript::ValueType::Float) {
                        assignVar(s->targetName, ObScript::Value::fromFloat(cur.asFloat() - rhs.asFloat()), env, frame);
                    } else {
                        assignVar(s->targetName, ObScript::Value::fromInt(cur.asInt() - rhs.asInt()), env, frame);
                    }
                }
            }
            break;
        }
        case Stmt::Kind::ExprStmt:
            evalExpr(s->expr, env, frame);
            break;

        case Stmt::Kind::Return:
            frame.returnValue = s->expr ? evalExpr(s->expr, env, frame) : ObScript::Value::nil();
            frame.returned = true;
            return;

        case Stmt::Kind::If:
            for (const auto& br : s->branches) {
                if (!br.condition || evalExpr(br.condition, env, frame).isTruthy()) {
                    if (!env.budgetExceeded) {
                        execStmts(br.body, env, frame);
                    }
                    break;
                }
                if (env.budgetExceeded) {
                    return;
                }
            }
            break;

        case Stmt::Kind::While:
            while (!frame.returned && !env.budgetExceeded) {
                if (!env.tick(s->line)) {
                    return;
                }
                if (!evalExpr(s->expr, env, frame).isTruthy()) {
                    break;
                }
                execStmts(s->body, env, frame);
            }
            break;
        }
    }
}

bool execCallable(const CallableDef& def,
                  const QVector<ObScript::Value>& args,
                  ExecEnv& env,
                  ObScript::Value& outReturn)
{
    if (env.recursionDepth >= kMaxRecursionDepth) {
        addDiag(env.diags, def.line, QStringLiteral("error"),
                QStringLiteral("Maximum recursion depth (%1) exceeded in '%2'").arg(kMaxRecursionDepth).arg(def.name));
        outReturn = ObScript::Value::nil();
        return false;
    }

    Frame frame;
    for (int i = 0; i < def.params.size(); ++i) {
        const ParamDef& p = def.params[i];
        if (i < args.size()) {
            frame.locals[p.name.toLower()] = args[i];
        } else if (p.hasDefault) {
            frame.locals[p.name.toLower()] = p.defaultValue;
        } else {
            frame.locals[p.name.toLower()] = defaultForType(p.typeName);
        }
    }

    ++env.recursionDepth;
    execStmts(def.body, env, frame);
    --env.recursionDepth;

    outReturn = frame.returnValue;
    return !env.budgetExceeded;
}

void initProperties(const CompiledScript& script, ExecEnv& env)
{
    for (const auto& prop : script.properties) {
        const QString key = prop.name.toLower();
        env.propertyNamesLower.insert(key);
        if (!env.state->vars.contains(key)) {
            env.state->vars.insert(key, prop.defaultValue);
        }
    }
}

} // namespace

// ─── CompiledScript ────────────────────────────────────────────────────────

bool CompiledScript::isValid() const
{
    for (const auto& d : diagnostics) {
        if (d.severity.compare(QLatin1String("error"), Qt::CaseInsensitive) == 0) {
            return false;
        }
    }
    return true;
}

// ─── VM::compileSource ─────────────────────────────────────────────────────

CompiledScript VM::compileSource(const QString& source)
{
    CompiledScript script;
    const QVector<LogicalLine> lines = preprocessLines(source);

    bool inCallable = false;
    CallableDef currentCallable;
    QVector<BlockFrame> stack;

    auto finishCallable = [&](int endLine, bool expectedEvent) {
        if (!inCallable) {
            addDiag(&script.diagnostics, endLine, QStringLiteral("error"),
                    expectedEvent ? QStringLiteral("Unexpected EndEvent outside Event block")
                                  : QStringLiteral("Unexpected EndFunction outside Function block"));
            return;
        }
        if (stack.size() > 1) {
            const BlockFrame& unclosed = stack.last();
            addDiag(&script.diagnostics, unclosed.openLine, QStringLiteral("error"),
                    unclosed.kind == BlockFrame::Kind::If
                        ? QStringLiteral("Unclosed If block before end of %1").arg(currentCallable.name)
                        : QStringLiteral("Unclosed While block before end of %1").arg(currentCallable.name));
        }
        if (currentCallable.isEvent != expectedEvent) {
            addDiag(&script.diagnostics, endLine, QStringLiteral("error"),
                    expectedEvent ? QStringLiteral("Mismatched EndEvent for Function '%1'").arg(currentCallable.name)
                                  : QStringLiteral("Mismatched EndFunction for Event '%1'").arg(currentCallable.name));
        }
        if (currentCallable.isEvent) {
            script.events.insert(currentCallable.name.toLower(), currentCallable);
        } else {
            script.functions.insert(currentCallable.name.toLower(), currentCallable);
        }
        inCallable = false;
        currentCallable = CallableDef{};
        stack.clear();
    };

    for (const LogicalLine& ll : lines) {
        const QVector<Token> tokens = tokenize(ll.text, ll.lineNumber, &script.diagnostics);
        if (tokens.isEmpty() || tokens[0].kind == TokKind::End) {
            continue;
        }

        const QString firstLower = (tokens[0].kind == TokKind::Ident) ? tokens[0].text.toLower() : QString();

        if (!inCallable) {
            // ScriptName Foo [extends Parent] [flags...]
            if (firstLower == QLatin1String("scriptname")) {
                if (tokens.size() < 2 || tokens[1].kind != TokKind::Ident) {
                    addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                            QStringLiteral("Expected script name after ScriptName"));
                    continue;
                }
                script.scriptName = tokens[1].text;
                if (tokens.size() >= 4 && tokens[2].kind == TokKind::Ident
                    && tokens[2].text.compare(QLatin1String("extends"), Qt::CaseInsensitive) == 0
                    && tokens[3].kind == TokKind::Ident) {
                    script.parentClass = tokens[3].text;
                }
                continue;
            }

            // Property: <Type> Property <Name> [= <default>] [Auto|AutoReadOnly|Const|Hidden|Conditional]
            if (tokens.size() >= 3 && tokens[0].kind == TokKind::Ident
                && tokens[1].kind == TokKind::Ident
                && tokens[1].text.compare(QLatin1String("property"), Qt::CaseInsensitive) == 0
                && tokens[2].kind == TokKind::Ident) {
                PropertyDef prop;
                prop.typeName = tokens[0].text;
                prop.name = tokens[2].text;
                prop.line = ll.lineNumber;
                prop.defaultValue = defaultForType(prop.typeName);

                int idx = 3;
                if (idx < tokens.size() && tokens[idx].kind == TokKind::Eq) {
                    ++idx;
                    bool neg = false;
                    if (idx < tokens.size() && tokens[idx].kind == TokKind::Minus) {
                        neg = true;
                        ++idx;
                    }
                    if (idx < tokens.size()) {
                        const Token& vt = tokens[idx++];
                        if (vt.kind == TokKind::Int) {
                            prop.defaultValue = ObScript::Value::fromInt(neg ? -vt.intVal : vt.intVal);
                        } else if (vt.kind == TokKind::Float) {
                            prop.defaultValue = ObScript::Value::fromFloat(neg ? -vt.floatVal : vt.floatVal);
                        } else if (vt.kind == TokKind::String) {
                            prop.defaultValue = ObScript::Value::fromString(vt.text);
                        } else if (vt.kind == TokKind::Ident) {
                            const QString vl = vt.text.toLower();
                            if (vl == QLatin1String("true")) {
                                prop.defaultValue = ObScript::Value::fromBool(true);
                            } else if (vl == QLatin1String("false")) {
                                prop.defaultValue = ObScript::Value::fromBool(false);
                            } else if (vl == QLatin1String("none")) {
                                prop.defaultValue = ObScript::Value::nil();
                            }
                        }
                    }
                }
                while (idx < tokens.size() && tokens[idx].kind == TokKind::Ident) {
                    const QString mod = tokens[idx++].text.toLower();
                    if (mod == QLatin1String("auto") || mod == QLatin1String("autoreadonly")) {
                        prop.isAuto = true;
                    } else if (mod == QLatin1String("const")) {
                        prop.isConst = true;
                    } else if (mod == QLatin1String("hidden")) {
                        prop.isHidden = true;
                    }
                }
                script.properties.push_back(prop);
                continue;
            }

            // Event Name(params)
            if (firstLower == QLatin1String("event")) {
                if (tokens.size() < 3 || tokens[1].kind != TokKind::Ident) {
                    addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                            QStringLiteral("Malformed Event declaration"));
                    continue;
                }
                currentCallable = CallableDef{};
                currentCallable.name = tokens[1].text;
                currentCallable.isEvent = true;
                currentCallable.line = ll.lineNumber;
                parseParamList(tokens, 2, ll.lineNumber, currentCallable.params, &script.diagnostics);
                inCallable = true;
                stack.clear();
                BlockFrame root;
                root.kind = BlockFrame::Kind::Root;
                root.activeBody = &currentCallable.body;
                root.openLine = ll.lineNumber;
                stack.push_back(root);
                continue;
            }

            // [ReturnType] Function Name(params)
            int fnIdx = -1;
            QString returnType;
            if (firstLower == QLatin1String("function")) {
                fnIdx = 0;
            } else if (tokens.size() >= 3 && tokens[0].kind == TokKind::Ident
                       && tokens[1].kind == TokKind::Ident
                       && tokens[1].text.compare(QLatin1String("function"), Qt::CaseInsensitive) == 0) {
                returnType = tokens[0].text;
                fnIdx = 1;
            }
            if (fnIdx >= 0) {
                if (fnIdx + 2 >= tokens.size() || tokens[fnIdx + 1].kind != TokKind::Ident) {
                    addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                            QStringLiteral("Malformed Function declaration"));
                    continue;
                }
                currentCallable = CallableDef{};
                currentCallable.name = tokens[fnIdx + 1].text;
                currentCallable.returnType = returnType;
                currentCallable.isEvent = false;
                currentCallable.line = ll.lineNumber;
                parseParamList(tokens, fnIdx + 2, ll.lineNumber, currentCallable.params, &script.diagnostics);
                inCallable = true;
                stack.clear();
                BlockFrame root;
                root.kind = BlockFrame::Kind::Root;
                root.activeBody = &currentCallable.body;
                root.openLine = ll.lineNumber;
                stack.push_back(root);
                continue;
            }

            if (firstLower == QLatin1String("endevent") || firstLower == QLatin1String("endfunction")) {
                finishCallable(ll.lineNumber, firstLower == QLatin1String("endevent"));
                continue;
            }

            addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                    QStringLiteral("Unexpected top-level statement '%1'").arg(tokens[0].text));
            continue;
        }

        // Inside Event / Function body
        if (firstLower == QLatin1String("endevent")) {
            finishCallable(ll.lineNumber, true);
            continue;
        }
        if (firstLower == QLatin1String("endfunction")) {
            finishCallable(ll.lineNumber, false);
            continue;
        }
        if (firstLower == QLatin1String("if")) {
            auto ifStmt = QSharedPointer<Stmt>::create();
            ifStmt->kind = Stmt::Kind::If;
            ifStmt->line = ll.lineNumber;
            Stmt::Branch br;
            br.line = ll.lineNumber;
            br.condition = parseExprSlice(tokens, 1, ll.lineNumber, &script.diagnostics);
            ifStmt->branches.push_back(br);
            stack.last().activeBody->push_back(ifStmt);

            BlockFrame bf;
            bf.kind = BlockFrame::Kind::If;
            bf.stmt = ifStmt;
            bf.activeBody = &ifStmt->branches.last().body;
            bf.openLine = ll.lineNumber;
            stack.push_back(bf);
            continue;
        }
        if (firstLower == QLatin1String("elseif")) {
            if (stack.size() <= 1 || stack.last().kind != BlockFrame::Kind::If) {
                addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                        QStringLiteral("ElseIf without matching If"));
                continue;
            }
            Stmt::Branch br;
            br.line = ll.lineNumber;
            br.condition = parseExprSlice(tokens, 1, ll.lineNumber, &script.diagnostics);
            stack.last().stmt->branches.push_back(br);
            stack.last().activeBody = &stack.last().stmt->branches.last().body;
            continue;
        }
        if (firstLower == QLatin1String("else")) {
            if (stack.size() <= 1 || stack.last().kind != BlockFrame::Kind::If) {
                addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                        QStringLiteral("Else without matching If"));
                continue;
            }
            Stmt::Branch br;
            br.line = ll.lineNumber;
            stack.last().stmt->branches.push_back(br);
            stack.last().activeBody = &stack.last().stmt->branches.last().body;
            continue;
        }
        if (firstLower == QLatin1String("endif")) {
            if (stack.size() <= 1 || stack.last().kind != BlockFrame::Kind::If) {
                addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                        QStringLiteral("EndIf without matching If"));
                continue;
            }
            stack.pop_back();
            continue;
        }
        if (firstLower == QLatin1String("while")) {
            auto wStmt = QSharedPointer<Stmt>::create();
            wStmt->kind = Stmt::Kind::While;
            wStmt->line = ll.lineNumber;
            wStmt->expr = parseExprSlice(tokens, 1, ll.lineNumber, &script.diagnostics);
            stack.last().activeBody->push_back(wStmt);

            BlockFrame bf;
            bf.kind = BlockFrame::Kind::While;
            bf.stmt = wStmt;
            bf.activeBody = &wStmt->body;
            bf.openLine = ll.lineNumber;
            stack.push_back(bf);
            continue;
        }
        if (firstLower == QLatin1String("endwhile")) {
            if (stack.size() <= 1 || stack.last().kind != BlockFrame::Kind::While) {
                addDiag(&script.diagnostics, ll.lineNumber, QStringLiteral("error"),
                        QStringLiteral("EndWhile without matching While"));
                continue;
            }
            stack.pop_back();
            continue;
        }

        if (auto stmt = parseSingleStmt(tokens, ll.lineNumber, &script.diagnostics)) {
            stack.last().activeBody->push_back(stmt);
        }
    }

    if (inCallable) {
        addDiag(&script.diagnostics, currentCallable.line, QStringLiteral("error"),
                currentCallable.isEvent
                    ? QStringLiteral("Unclosed Event '%1'").arg(currentCallable.name)
                    : QStringLiteral("Unclosed Function '%1'").arg(currentCallable.name));
    }

    return script;
}

// ─── VM::executeEvent / callFunction ───────────────────────────────────────

bool VM::executeEvent(const CompiledScript& script,
                      const QString& eventName,
                      const QVector<ObScript::Value>& args,
                      ObScript::ScriptHostInterface& host,
                      const ObScript::ExecutionContext& ctx,
                      InstanceState& state,
                      QVector<Diagnostic>* diagnosticsOut) const
{
    ExecEnv env;
    env.script = &script;
    env.host = &host;
    env.ctx = &ctx;
    env.state = &state;
    env.diags = diagnosticsOut;
    initProperties(script, env);

    const QString key = eventName.toLower();
    auto it = script.events.constFind(key);
    if (it == script.events.constEnd()) {
        return false;
    }

    if (key == QLatin1String("oninit")) {
        state.initialized = true;
    }

    ObScript::Value ignored;
    return execCallable(it.value(), args, env, ignored);
}

ObScript::Value VM::callFunction(const CompiledScript& script,
                                 const QString& funcName,
                                 const QVector<ObScript::Value>& args,
                                 ObScript::ScriptHostInterface& host,
                                 const ObScript::ExecutionContext& ctx,
                                 InstanceState& state,
                                 QVector<Diagnostic>* diagnosticsOut) const
{
    ExecEnv env;
    env.script = &script;
    env.host = &host;
    env.ctx = &ctx;
    env.state = &state;
    env.diags = diagnosticsOut;
    initProperties(script, env);

    const QString key = funcName.toLower();
    auto it = script.functions.constFind(key);
    if (it == script.functions.constEnd()) {
        addDiag(diagnosticsOut, 0, QStringLiteral("error"),
                QStringLiteral("Function '%1' not found in script '%2'").arg(funcName, script.scriptName));
        return ObScript::Value::nil();
    }

    ObScript::Value ret;
    execCallable(it.value(), args, env, ret);
    return ret;
}

// ─── Starter Recipes ───────────────────────────────────────────────────────

QVector<QPair<QString, QString>> VM::starterRecipes()
{
    return {
        {
            QStringLiteral("Door Key/Lock"),
            QStringLiteral(
                "ScriptName DoorKeyLockScript extends ObjectReference\n"
                "\n"
                "String Property RequiredKey = \"IronKey\" Auto\n"
                "Bool Property IsUnlocked = false Auto\n"
                "\n"
                "Event OnActivate(ObjectReference akActionRef)\n"
                "    If IsUnlocked\n"
                "        Debug.Notification(\"The door opens.\")\n"
                "        Self.Activate()\n"
                "    ElseIf GetItemCount(RequiredKey) > 0\n"
                "        IsUnlocked = true\n"
                "        Unlock()\n"
                "        Debug.Notification(\"Unlocked with \" + RequiredKey)\n"
                "    Else\n"
                "        Debug.Notification(\"Locked. Requires \" + RequiredKey)\n"
                "    EndIf\n"
                "EndEvent\n")
        },
        {
            QStringLiteral("Quest Stage Trigger"),
            QStringLiteral(
                "ScriptName QuestStageTriggerScript extends ObjectReference\n"
                "\n"
                "String Property TargetQuest = \"MQ101\" Auto\n"
                "Int Property TargetStage = 20 Auto\n"
                "Bool Property Triggered = false Auto\n"
                "\n"
                "Event OnActivate(ObjectReference akActionRef)\n"
                "    If !Triggered && GetStage(TargetQuest) < TargetStage\n"
                "        Triggered = true\n"
                "        SetQuestStage(TargetQuest, TargetStage)\n"
                "        Debug.Notification(\"Quest updated: \" + TargetQuest)\n"
                "    EndIf\n"
                "EndEvent\n")
        },
        {
            QStringLiteral("Ambient Wave Spawner"),
            QStringLiteral(
                "ScriptName AmbientWaveSpawnerScript extends ObjectReference\n"
                "\n"
                "String Property EnemyId = \"Bandit01\" Auto\n"
                "Int Property WaveCount = 3 Auto\n"
                "Int Property Spawned = 0 Auto\n"
                "\n"
                "Event OnInit()\n"
                "    Spawned = 0\n"
                "EndEvent\n"
                "\n"
                "Event OnUpdate()\n"
                "    Int i = 0\n"
                "    While i < WaveCount\n"
                "        SpawnActor(EnemyId, i * 128.0, 0.0, 0.0)\n"
                "        Spawned += 1\n"
                "        i += 1\n"
                "    EndWhile\n"
                "    Debug.Notification(\"Spawned wave of \" + WaveCount)\n"
                "EndEvent\n")
        },
        {
            QStringLiteral("Loot Chest Reward"),
            QStringLiteral(
                "ScriptName LootChestRewardScript extends ObjectReference\n"
                "\n"
                "String Property RewardItem = \"Gold001\" Auto\n"
                "Int Property RewardAmount = 100 Auto\n"
                "Bool Property Claimed = false Auto\n"
                "\n"
                "Event OnActivate(ObjectReference akActionRef)\n"
                "    If !Claimed\n"
                "        Claimed = true\n"
                "        AddItem(RewardItem, RewardAmount)\n"
                "        Play(\"UILootCoin\")\n"
                "        Debug.MessageBox(\"You found \" + RewardAmount + \" \" + RewardItem)\n"
                "    Else\n"
                "        Debug.Notification(\"The chest is empty.\")\n"
                "    EndIf\n"
                "EndEvent\n")
        }
    };
}

} // namespace Papyrus
