#include <QtTest>

#include "model/game/papyrusvm.hpp"

namespace {

class MockHost : public ObScript::ScriptHostInterface {
public:
    QStringList messages;
    QHash<QString, int> questStages;
    QHash<QString, int> inventory;
    QHash<QString, double> actorValues;
    QStringList enabledRefs;
    QStringList disabledRefs;
    QStringList activatedRefs;
    QStringList unlockedRefs;
    QStringList spellsCast;
    QStringList soundsPlayed;
    QStringList killedRefs;
    QStringList resurrectedRefs;
    QStringList spawnedActors;
    QStringList customCalls;

    void showMessage(const QString& text) override { messages.push_back(text); }
    void setQuestStage(const QString& questId, int stage) override { questStages[questId.toLower()] = stage; }
    int getQuestStage(const QString& questId) const override { return questStages.value(questId.toLower(), 0); }

    void addItem(const QString& itemId, int count, const QString&) override {
        inventory[itemId.toLower()] += count;
    }
    void removeItem(const QString& itemId, int count, const QString&) override {
        inventory[itemId.toLower()] = qMax(0, inventory.value(itemId.toLower(), 0) - count);
    }
    int getItemCount(const QString& itemId, const QString& = QString()) const override {
        return inventory.value(itemId.toLower(), 0);
    }

    double getActorValue(const QString& stat, const QString& = QString()) const override {
        return actorValues.value(stat.toLower(), 0.0);
    }
    void setActorValue(const QString& stat, double value, const QString&) override {
        actorValues[stat.toLower()] = value;
    }
    void modActorValue(const QString& stat, double delta, const QString&) override {
        actorValues[stat.toLower()] += delta;
    }

    void enableRef(const QString& refId) override { enabledRefs.push_back(refId); }
    void disableRef(const QString& refId) override { disabledRefs.push_back(refId); }
    void activateRef(const QString& refId) override { activatedRefs.push_back(refId); }
    void unlockRef(const QString& refId) override { unlockedRefs.push_back(refId); }

    void castSpell(const QString& spellId, const QString& targetRef) override {
        spellsCast.push_back(spellId + QLatin1Char(':') + targetRef);
    }
    void playSound(const QString& soundId) override { soundsPlayed.push_back(soundId); }
    void killActor(const QString& targetRef) override { killedRefs.push_back(targetRef); }
    void resurrectActor(const QString& targetRef) override { resurrectedRefs.push_back(targetRef); }
    void spawnActor(const QString& npcId, double, double, double) override { spawnedActors.push_back(npcId); }

    ObScript::Value callCustom(const QString& funcName, const QVector<ObScript::Value>& args, const QString&) override {
        customCalls.push_back(funcName);
        return ObScript::Value::fromInt(args.size());
    }
};

} // namespace

class TestPapyrusVM : public QObject {
    Q_OBJECT

private slots:
    void propertiesAndOnInit()
    {
        const QString src = QStringLiteral(
            "; Leading comment\n"
            "ScriptName PropTest extends Quest\n"
            "Int Property Count = 5 Auto\n"
            "String Property Greeting = \"Hello\" Auto\n"
            "Bool Property Done = false Auto\n"
            "Float Property Multiplier = 2.5 Auto\n"
            "\n"
            "Event OnInit()\n"
            "    Count += 3\n"
            "    Done = true\n"
            "    Debug.Notification(Greeting + \" \" + Count)\n"
            "EndEvent\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(src);
        QVERIFY(script.isValid());
        QCOMPARE(script.scriptName, QStringLiteral("PropTest"));
        QCOMPARE(script.parentClass, QStringLiteral("Quest"));
        QCOMPARE(script.properties.size(), 4);

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        ctx.selfRefId = QStringLiteral("quest01");
        Papyrus::VM::InstanceState state;

        QVERIFY(vm.executeEvent(script, QStringLiteral("OnInit"), {}, host, ctx, state));
        QVERIFY(state.initialized);
        QCOMPARE(state.vars.value(QStringLiteral("count")).asInt(), 8);
        QCOMPARE(state.vars.value(QStringLiteral("done")).boolVal, true);
        QCOMPARE(state.vars.value(QStringLiteral("multiplier")).asFloat(), 2.5);
        QCOMPARE(host.messages, QStringList{ QStringLiteral("Hello 8") });
    }

    void ifElseIfElseAndPersistence()
    {
        const QString src = QStringLiteral(
            "ScriptName CounterDoor extends ObjectReference\n"
            "Int Property Uses = 0 Auto\n"
            "\n"
            "Event OnActivate(ObjectReference akActionRef)\n"
            "    Uses += 1\n"
            "    If Uses == 1\n"
            "        Debug.Notification(\"first\")\n"
            "    ElseIf Uses == 2\n"
            "        Debug.Notification(\"second\")\n"
            "    Else\n"
            "        Debug.Notification(\"many\")\n"
            "    EndIf\n"
            "EndEvent\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(src);
        QVERIFY(script.isValid());

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        ctx.selfRefId = QStringLiteral("door01");
        Papyrus::VM::InstanceState state;

        QVERIFY(vm.executeEvent(script, QStringLiteral("OnActivate"), { ObScript::Value::fromString(QStringLiteral("player")) }, host, ctx, state));
        QVERIFY(vm.executeEvent(script, QStringLiteral("OnActivate"), { ObScript::Value::fromString(QStringLiteral("player")) }, host, ctx, state));
        QVERIFY(vm.executeEvent(script, QStringLiteral("OnActivate"), { ObScript::Value::fromString(QStringLiteral("player")) }, host, ctx, state));

        QCOMPARE(state.vars.value(QStringLiteral("uses")).asInt(), 3);
        QCOMPARE(host.messages, (QStringList{ QStringLiteral("first"), QStringLiteral("second"), QStringLiteral("many") }));
    }

    void whileLoopAndWatchdog()
    {
        const QString finiteSrc = QStringLiteral(
            "ScriptName SumScript extends Quest\n"
            "Int Property Total = 0 Auto\n"
            "Event OnInit()\n"
            "    Int i = 1\n"
            "    While i <= 5\n"
            "        Total += i\n"
            "        i += 1\n"
            "    EndWhile\n"
            "EndEvent\n");

        const Papyrus::CompiledScript finiteScript = Papyrus::VM::compileSource(finiteSrc);
        QVERIFY(finiteScript.isValid());

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        Papyrus::VM::InstanceState state;
        QVERIFY(vm.executeEvent(finiteScript, QStringLiteral("OnInit"), {}, host, ctx, state));
        QCOMPARE(state.vars.value(QStringLiteral("total")).asInt(), 15);

        const QString infSrc = QStringLiteral(
            "ScriptName InfiniteScript extends Quest\n"
            "Event OnInit()\n"
            "    While true\n"
            "        Int x = 1\n"
            "    EndWhile\n"
            "EndEvent\n");

        const Papyrus::CompiledScript infScript = Papyrus::VM::compileSource(infSrc);
        QVERIFY(infScript.isValid());

        ObScript::ExecutionContext tightCtx;
        tightCtx.maxInstructions = 50;
        Papyrus::VM::InstanceState infState;
        QVector<Papyrus::Diagnostic> runtimeDiags;
        QVERIFY(!vm.executeEvent(infScript, QStringLiteral("OnInit"), {}, host, tightCtx, infState, &runtimeDiags));
        QVERIFY(!runtimeDiags.isEmpty());
        QVERIFY(runtimeDiags.first().message.contains(QStringLiteral("budget"), Qt::CaseInsensitive));
    }

    void divisionByZeroSafe()
    {
        const QString src = QStringLiteral(
            "ScriptName DivTest extends Quest\n"
            "Int Property Result = 99 Auto\n"
            "Int Property ModResult = 99 Auto\n"
            "Event OnInit()\n"
            "    Result = 10 / 0\n"
            "    ModResult = 10 % 0\n"
            "EndEvent\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(src);
        QVERIFY(script.isValid());

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        Papyrus::VM::InstanceState state;
        QVector<Papyrus::Diagnostic> diags;
        QVERIFY(vm.executeEvent(script, QStringLiteral("OnInit"), {}, host, ctx, state, &diags));
        QCOMPARE(state.vars.value(QStringLiteral("result")).asInt(), 0);
        QCOMPARE(state.vars.value(QStringLiteral("modresult")).asInt(), 0);
        QCOMPARE(diags.size(), 2);
        QCOMPARE(diags[0].severity, QStringLiteral("warning"));
    }

    void hostCallbacks()
    {
        const QString src = QStringLiteral(
            "ScriptName HostTest extends ObjectReference\n"
            "Event OnActivate(ObjectReference akActionRef)\n"
            "    Debug.MessageBox(\"hi\")\n"
            "    SetQuestStage(\"MQ101\", 30)\n"
            "    AddItem(\"Gold001\", 50)\n"
            "    ModActorValue(\"Health\", -10.0)\n"
            "    Self.Disable()\n"
            "    Self.Enable()\n"
            "    Unlock()\n"
            "    Play(\"UISound\")\n"
            "    Cast(\"Fireball\", \"target01\")\n"
            "    MyCustomFunc(1, 2)\n"
            "EndEvent\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(src);
        QVERIFY(script.isValid());

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        ctx.selfRefId = QStringLiteral("ref42");
        Papyrus::VM::InstanceState state;

        QVERIFY(vm.executeEvent(script, QStringLiteral("OnActivate"), {}, host, ctx, state));
        QCOMPARE(host.messages, QStringList{ QStringLiteral("hi") });
        QCOMPARE(host.getQuestStage(QStringLiteral("MQ101")), 30);
        QCOMPARE(host.getItemCount(QStringLiteral("Gold001")), 50);
        QCOMPARE(host.getActorValue(QStringLiteral("Health")), -10.0);
        QCOMPARE(host.disabledRefs, QStringList{ QStringLiteral("ref42") });
        QCOMPARE(host.enabledRefs, QStringList{ QStringLiteral("ref42") });
        QCOMPARE(host.unlockedRefs, QStringList{ QStringLiteral("ref42") });
        QCOMPARE(host.soundsPlayed, QStringList{ QStringLiteral("UISound") });
        QCOMPARE(host.spellsCast, QStringList{ QStringLiteral("Fireball:target01") });
        QCOMPARE(host.customCalls, QStringList{ QStringLiteral("MyCustomFunc") });
    }

    void functionsAndRecursionGuard()
    {
        const QString src = QStringLiteral(
            "ScriptName FuncTest extends Quest\n"
            "Int Function Add(Int a, Int b)\n"
            "    Return a + b\n"
            "EndFunction\n"
            "Int Function Recurse(Int n)\n"
            "    Return Recurse(n + 1)\n"
            "EndFunction\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(src);
        QVERIFY(script.isValid());

        Papyrus::VM vm;
        MockHost host;
        ObScript::ExecutionContext ctx;
        Papyrus::VM::InstanceState state;

        const ObScript::Value sum = vm.callFunction(
            script, QStringLiteral("Add"),
            { ObScript::Value::fromInt(19), ObScript::Value::fromInt(23) },
            host, ctx, state);
        QCOMPARE(sum.asInt(), 42);

        QVector<Papyrus::Diagnostic> diags;
        vm.callFunction(script, QStringLiteral("Recurse"), { ObScript::Value::fromInt(0) }, host, ctx, state, &diags);
        QVERIFY(!diags.isEmpty());
        QVERIFY(diags.first().message.contains(QStringLiteral("recursion"), Qt::CaseInsensitive));
    }

    void compileDiagnosticsLineNumbers()
    {
        const QString badSrc = QStringLiteral(
            "ScriptName BadScript extends Quest\n"
            "Event OnInit()\n"
            "    If true\n"
            "        Debug.Notification(\"oops\")\n"
            "EndEvent\n");

        const Papyrus::CompiledScript script = Papyrus::VM::compileSource(badSrc);
        QVERIFY(!script.isValid());
        QVERIFY(!script.diagnostics.isEmpty());
        QCOMPARE(script.diagnostics.first().severity, QStringLiteral("error"));
        QCOMPARE(script.diagnostics.first().line, 3);
    }

    void starterRecipesCompileCleanly()
    {
        const auto recipes = Papyrus::VM::starterRecipes();
        QVERIFY(recipes.size() >= 4);
        for (const auto& pair : recipes) {
            const Papyrus::CompiledScript script = Papyrus::VM::compileSource(pair.second);
            QVERIFY2(script.isValid(),
                     qPrintable(QStringLiteral("Recipe '%1' failed to compile: %2")
                                    .arg(pair.first,
                                         script.diagnostics.isEmpty() ? QStringLiteral("unknown")
                                                                      : script.diagnostics.first().message)));
        }
    }
};

QTEST_MAIN(TestPapyrusVM)
#include "test_papyrusvm.moc"
