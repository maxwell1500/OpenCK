#pragma once

#include <QHash>
#include <QSharedPointer>
#include <QString>
#include <QVector>

#include "obscriptbytecode.hpp"

namespace ObScript {

enum class ValueType { Nil, Bool, Int, Float, String };

struct Value {
    ValueType type = ValueType::Nil;
    bool boolVal = false;
    qint64 intVal = 0;
    double floatVal = 0.0;
    QString stringVal;

    static Value nil();
    static Value fromBool(bool b);
    static Value fromInt(qint64 i);
    static Value fromFloat(double f);
    static Value fromString(const QString& s);

    bool isTruthy() const;
    bool isNumeric() const;
    qint64 asInt() const;
    double asFloat() const;
    QString asString() const;
};

class ScriptHostInterface {
public:
    virtual ~ScriptHostInterface() = default;

    // Globals
    virtual Value getGlobal(const QString& name) const { Q_UNUSED(name); return Value::nil(); }
    virtual void setGlobal(const QString& name, const Value& value) { Q_UNUSED(name); Q_UNUSED(value); }

    // Quests
    virtual void setQuestStage(const QString& questId, int stage) { Q_UNUSED(questId); Q_UNUSED(stage); }
    virtual int getQuestStage(const QString& questId) const { Q_UNUSED(questId); return 0; }
    virtual bool isQuestRunning(const QString& questId) const { Q_UNUSED(questId); return false; }
    virtual bool getStageDone(const QString& questId, int stage) const { Q_UNUSED(questId); Q_UNUSED(stage); return false; }

    // Inventory & Actor Stats
    virtual void addItem(const QString& itemId, int count, const QString& targetRef = QString()) { Q_UNUSED(itemId); Q_UNUSED(count); Q_UNUSED(targetRef); }
    virtual void removeItem(const QString& itemId, int count, const QString& targetRef = QString()) { Q_UNUSED(itemId); Q_UNUSED(count); Q_UNUSED(targetRef); }
    virtual int getItemCount(const QString& itemId, const QString& targetRef = QString()) const { Q_UNUSED(itemId); Q_UNUSED(targetRef); return 0; }
    virtual double getActorValue(const QString& stat, const QString& targetRef = QString()) const { Q_UNUSED(stat); Q_UNUSED(targetRef); return 0.0; }
    virtual void setActorValue(const QString& stat, double value, const QString& targetRef = QString()) { Q_UNUSED(stat); Q_UNUSED(value); Q_UNUSED(targetRef); }
    virtual void modActorValue(const QString& stat, double delta, const QString& targetRef = QString()) { Q_UNUSED(stat); Q_UNUSED(delta); Q_UNUSED(targetRef); }
    virtual bool isActorDead(const QString& targetRef) const { Q_UNUSED(targetRef); return false; }
    virtual void killActor(const QString& targetRef) { Q_UNUSED(targetRef); }
    virtual void resurrectActor(const QString& targetRef) { Q_UNUSED(targetRef); }

    // World / Spatial / Refs
    virtual void moveToCell(const QString& cellId, double x = 0.0, double y = 0.0, double z = 0.0) { Q_UNUSED(cellId); Q_UNUSED(x); Q_UNUSED(y); Q_UNUSED(z); }
    virtual QString currentCell() const { return QString(); }
    virtual double getDistance(const QString& refA, const QString& refB = QStringLiteral("player")) const { Q_UNUSED(refA); Q_UNUSED(refB); return 0.0; }
    virtual void enableRef(const QString& refId) { Q_UNUSED(refId); }
    virtual void disableRef(const QString& refId) { Q_UNUSED(refId); }
    virtual void activateRef(const QString& refId) { Q_UNUSED(refId); }
    virtual void unlockRef(const QString& refId) { Q_UNUSED(refId); }

    // UI / Audio / Dialogue / Combat
    virtual void showMessage(const QString& text) { Q_UNUSED(text); }
    virtual void playSound(const QString& soundId) { Q_UNUSED(soundId); }
    virtual void startDialogue(const QString& npcOrRefId) { Q_UNUSED(npcOrRefId); }
    virtual void castSpell(const QString& spellId, const QString& targetRef = QString()) { Q_UNUSED(spellId); Q_UNUSED(targetRef); }
    virtual void spawnActor(const QString& npcId, double x, double y, double z) { Q_UNUSED(npcId); Q_UNUSED(x); Q_UNUSED(y); Q_UNUSED(z); }
    virtual void triggerExplosion(double x, double y, double z, double radius, double damage) { Q_UNUSED(x); Q_UNUSED(y); Q_UNUSED(z); Q_UNUSED(radius); Q_UNUSED(damage); }

    // Extensible fallback for host-specific or custom functions (case-insensitive)
    virtual Value callCustom(const QString& funcName, const QVector<Value>& args, const QString& selfRefId) {
        Q_UNUSED(funcName); Q_UNUSED(args); Q_UNUSED(selfRefId);
        return Value::nil();
    }
};

struct ExecutionContext {
    QString selfRefId;
    QString selfEditorId;
    QString activeBlock;        // e.g., "GameMode", "OnActivate", "MenuMode", "OnDeath", "Fragment", or ""
    int maxInstructions = 10000;
    int maxStackDepth = 4096;
};

struct ExecutionResult {
    bool ok = true;
    bool halted = false;
    bool budgetExceeded = false;
    int instructionsExecuted = 0;
    Value returnValue;
    QString error;
};

struct CompiledUnit {
    QString scriptName;
    BytecodeProgram program;                       // Fragment or whole single-unit program
    QHash<QString, BytecodeProgram> blockPrograms; // Lowercase block key ("gamemode", "onactivate", ...) -> bytecode
    QHash<QString, Value> defaultLocals;           // Declared short/long/float/int/ref defaults
    bool ok = false;
    QString error;
    int errorLine = 0;
};

class VM {
public:
    static CompiledUnit compileSource(const QString& source, bool isFragment = false);
    const CompiledUnit& compileAndCache(const QString& cacheKey, const QString& source, bool isFragment = false);
    void clearCache();

    ExecutionResult execute(const BytecodeProgram& program,
                            ScriptHostInterface& host,
                            const ExecutionContext& ctx = {},
                            QHash<QString, Value>* instanceLocals = nullptr) const;

    ExecutionResult executeUnit(const CompiledUnit& unit,
                                ScriptHostInterface& host,
                                const ExecutionContext& ctx = {},
                                QHash<QString, Value>* instanceLocals = nullptr) const;

    ExecutionResult executeSource(const QString& cacheKey,
                                  const QString& source,
                                  bool isFragment,
                                  ScriptHostInterface& host,
                                  const ExecutionContext& ctx = {},
                                  QHash<QString, Value>* instanceLocals = nullptr);

private:
    struct CacheEntry {
        QString source;
        bool isFragment = false;
        CompiledUnit unit;
    };
    QHash<QString, QSharedPointer<CacheEntry>> m_cache;
};

} // namespace ObScript
