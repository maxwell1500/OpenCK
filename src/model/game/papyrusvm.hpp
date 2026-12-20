#pragma once

#include <QHash>
#include <QPair>
#include <QSharedPointer>
#include <QString>
#include <QVector>

#include "obscriptvm.hpp"

namespace Papyrus {

struct Diagnostic {
    int line = 0;       // 1-based source line number (0 if not line-specific)
    QString severity;   // "error" or "warning"
    QString message;
};

struct PropertyDef {
    QString typeName;
    QString name;
    ObScript::Value defaultValue;
    bool isAuto = false;
    bool isConst = false;
    bool isHidden = false;
    int line = 0;
};

struct ParamDef {
    QString typeName;
    QString name;
    ObScript::Value defaultValue;
    bool hasDefault = false;
};

struct Expr {
    enum class Kind {
        Literal,
        Var,
        Unary,
        Binary,
        Call,
        MemberAccess
    };

    Kind kind = Kind::Literal;
    int line = 0;
    ObScript::Value literal;
    QString name;       // Var name, operator ("+", "-", "&&", ...), or member/function name
    QString objectName; // Optional qualifier for Call/MemberAccess (e.g. "Debug", "Self", "Game")
    QVector<QSharedPointer<Expr>> args; // Operands (1 for Unary, 2 for Binary) or call arguments
};

struct Stmt {
    enum class Kind {
        VarDecl,
        Assign,
        ExprStmt,
        Return,
        If,
        While
    };

    struct Branch {
        QSharedPointer<Expr> condition; // Empty for Else branch
        QVector<QSharedPointer<Stmt>> body;
        int line = 0;
    };

    Kind kind = Kind::ExprStmt;
    int line = 0;
    QString typeName;       // VarDecl
    QString targetName;     // VarDecl / Assign
    QString op;             // Assign: "=", "+=", "-="
    QSharedPointer<Expr> expr; // VarDecl init / Assign rhs / ExprStmt / Return / While condition
    QVector<Branch> branches;  // If / ElseIf / Else
    QVector<QSharedPointer<Stmt>> body; // While body
};

struct CallableDef {
    QString name;
    QString returnType; // Empty for events and void functions
    QVector<ParamDef> params;
    QVector<QSharedPointer<Stmt>> body;
    bool isEvent = false;
    int line = 0;
};

struct CompiledScript {
    QString scriptName;
    QString parentClass;
    QVector<PropertyDef> properties;
    QHash<QString, CallableDef> events;    // lowercase event name -> definition
    QHash<QString, CallableDef> functions; // lowercase function name -> definition
    QVector<Diagnostic> diagnostics;

    bool isValid() const;
};

class VM {
public:
    struct InstanceState {
        QHash<QString, ObScript::Value> vars; // lowercase var/property name -> value
        bool initialized = false;
    };

    static CompiledScript compileSource(const QString& source);

    bool executeEvent(const CompiledScript& script,
                      const QString& eventName,
                      const QVector<ObScript::Value>& args,
                      ObScript::ScriptHostInterface& host,
                      const ObScript::ExecutionContext& ctx,
                      InstanceState& state,
                      QVector<Diagnostic>* diagnosticsOut = nullptr) const;

    ObScript::Value callFunction(const CompiledScript& script,
                                 const QString& funcName,
                                 const QVector<ObScript::Value>& args,
                                 ObScript::ScriptHostInterface& host,
                                 const ObScript::ExecutionContext& ctx,
                                 InstanceState& state,
                                 QVector<Diagnostic>* diagnosticsOut = nullptr) const;

    static QVector<QPair<QString, QString>> starterRecipes();
};

} // namespace Papyrus
