#include <QtTest>
#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include "model/game/obscriptvm.hpp"
#include "esm/Inforecord.hpp"
#include "esm/esmreader.hpp"
#include "esm/esmwriter.hpp"

using namespace ObScript;

namespace
{

class MockScriptHost : public ScriptHostInterface
{
public:
    QHash<QString, Value> globals;
    QHash<QString, int> questStages;
    QSet<QString> runningQuests;
    QHash<QString, QHash<QString, int>> inventory; // target(lower) -> item(lower) -> count
    QHash<QString, QHash<QString, double>> actorValues;
    QSet<QString> deadActors;
    QStringList shownMessages;
    QStringList playedSounds;
    QString currentCellId = QStringLiteral("Starter_Cell");

    struct CustomCall {
        QString name;
        QVector<Value> args;
        QString selfRefId;
    };
    QVector<CustomCall> customCalls;

    static QString normTarget(const QString& target)
    {
        return target.trimmed().isEmpty() ? QStringLiteral("player") : target.trimmed().toLower();
    }

    Value getGlobal(const QString& name) const override
    {
        return globals.value(name.toLower(), Value::nil());
    }

    void setGlobal(const QString& name, const Value& value) override
    {
        globals.insert(name.toLower(), value);
    }

    void setQuestStage(const QString& questId, int stage) override
    {
        const QString key = questId.toLower();
        runningQuests.insert(key);
        questStages.insert(key, stage);
    }

    int getQuestStage(const QString& questId) const override
    {
        return questStages.value(questId.toLower(), 0);
    }

    bool isQuestRunning(const QString& questId) const override
    {
        return runningQuests.contains(questId.toLower());
    }

    bool getStageDone(const QString& questId, int stage) const override
    {
        const QString key = questId.toLower();
        return questStages.contains(key) && questStages.value(key) >= stage;
    }

    void addItem(const QString& itemId, int count, const QString& targetRef = QString()) override
    {
        const QString t = normTarget(targetRef);
        const QString item = itemId.toLower();
        inventory[t][item] = inventory[t].value(item, 0) + count;
    }

    void removeItem(const QString& itemId, int count, const QString& targetRef = QString()) override
    {
        const QString t = normTarget(targetRef);
        const QString item = itemId.toLower();
        const int next = qMax(0, inventory[t].value(item, 0) - count);
        inventory[t][item] = next;
    }

    int getItemCount(const QString& itemId, const QString& targetRef = QString()) const override
    {
        return inventory.value(normTarget(targetRef)).value(itemId.toLower(), 0);
    }

    double getActorValue(const QString& stat, const QString& targetRef = QString()) const override
    {
        return actorValues.value(normTarget(targetRef)).value(stat.toLower(), 0.0);
    }

    void setActorValue(const QString& stat, double value, const QString& targetRef = QString()) override
    {
        actorValues[normTarget(targetRef)][stat.toLower()] = value;
    }

    void modActorValue(const QString& stat, double delta, const QString& targetRef = QString()) override
    {
        const QString t = normTarget(targetRef);
        const QString s = stat.toLower();
        actorValues[t][s] = actorValues[t].value(s, 0.0) + delta;
    }

    bool isActorDead(const QString& targetRef) const override
    {
        return deadActors.contains(normTarget(targetRef));
    }

    void killActor(const QString& targetRef) override
    {
        deadActors.insert(normTarget(targetRef));
    }

    void resurrectActor(const QString& targetRef) override
    {
        deadActors.remove(normTarget(targetRef));
    }

    void moveToCell(const QString& cellId, double, double, double) override
    {
        currentCellId = cellId;
    }

    QString currentCell() const override
    {
        return currentCellId;
    }

    void showMessage(const QString& text) override
    {
        shownMessages.append(text);
    }

    void playSound(const QString& soundId) override
    {
        playedSounds.append(soundId);
    }

    Value callCustom(const QString& funcName, const QVector<Value>& args, const QString& selfRefId) override
    {
        customCalls.append({ funcName, args, selfRefId });
        if (funcName.compare(QStringLiteral("CustomEcho"), Qt::CaseInsensitive) == 0 && !args.isEmpty())
            return args.first();
        return Value::fromInt(99);
    }
};

} // namespace

class TestObScriptVM : public QObject
{
    Q_OBJECT

private slots:
    void testScptBlocksGameModeAndOnActivate();
    void testInfoScriptFragmentParenthesizedAndCommandStyle();
    void testPersistentInstanceLocalsAcrossTicks();
    void testHostCallbacksGlobalsQuestsInventoryActorStatsMessages();
    void testIfElseIfElseAndOperators();
    void testIfElseIfElseBranchTable_data();
    void testIfElseIfElseBranchTable();
    void testWatchdogInfiniteLoopAndDivByZero();
    void testInfoRecordSctxRoundTrip();
};

void TestObScriptVM::testScptBlocksGameModeAndOnActivate()
{
    const QString source = QStringLiteral(
        "scn GateControlScript\n"
        "short activated\n"
        "begin GameMode\n"
        "    if (activated == 0)\n"
        "        SetGlobalValue(\"GateReady\", 1)\n"
        "    endif\n"
        "end\n"
        "begin OnActivate\n"
        "    set activated to 1\n"
        "    SetStage(\"TrialQuest\", 15)\n"
        "    ShowMessage(\"Gate opened!\")\n"
        "end\n");

    const CompiledUnit unit = VM::compileSource(source, /*isFragment=*/false);
    QVERIFY2(unit.ok, qPrintable(unit.error));
    QCOMPARE(unit.scriptName, QStringLiteral("GateControlScript"));
    QVERIFY(unit.blockPrograms.contains(QStringLiteral("gamemode")));
    QVERIFY(unit.blockPrograms.contains(QStringLiteral("onactivate")));
    QVERIFY(unit.defaultLocals.contains(QStringLiteral("activated")));

    VM vm;
    MockScriptHost host;
    QHash<QString, Value> locals;

    ExecutionContext gmCtx;
    gmCtx.activeBlock = QStringLiteral("GameMode");
    const ExecutionResult gmRes = vm.executeUnit(unit, host, gmCtx, &locals);
    QVERIFY2(gmRes.ok, qPrintable(gmRes.error));
    QCOMPARE(host.getGlobal(QStringLiteral("GateReady")).asInt(), qint64(1));
    QCOMPARE(host.getQuestStage(QStringLiteral("TrialQuest")), 0);
    QVERIFY(host.shownMessages.isEmpty());

    ExecutionContext actCtx;
    actCtx.activeBlock = QStringLiteral("OnActivate");
    const ExecutionResult actRes = vm.executeUnit(unit, host, actCtx, &locals);
    QVERIFY2(actRes.ok, qPrintable(actRes.error));
    QCOMPARE(host.getQuestStage(QStringLiteral("TrialQuest")), 15);
    QCOMPARE(host.shownMessages, QStringList({ QStringLiteral("Gate opened!") }));
    QCOMPARE(locals.value(QStringLiteral("activated")).asInt(), qint64(1));
}

void TestObScriptVM::testInfoScriptFragmentParenthesizedAndCommandStyle()
{
    VM vm;
    MockScriptHost host;

    // Parenthesized InfoRecord::scriptFragment style
    const QString parenFragment = QStringLiteral(
        "SetStage(\"SunforgeQuest\", 10)\n"
        "AddItem(\"SunsteelBlade\", 1)\n"
        "ShowMessage(\"Quest started.\")\n");

    ExecutionContext ctx;
    ctx.activeBlock = QStringLiteral("Fragment");
    const ExecutionResult r1 = vm.executeSource(QStringLiteral("frag_paren"), parenFragment, true, host, ctx);
    QVERIFY2(r1.ok, qPrintable(r1.error));
    QCOMPARE(host.getQuestStage(QStringLiteral("SunforgeQuest")), 10);
    QCOMPARE(host.getItemCount(QStringLiteral("SunsteelBlade")), 1);
    QCOMPARE(host.shownMessages.last(), QStringLiteral("Quest started."));

    // Command-style ObScript without parentheses (both space- and comma-free arguments)
    const QString cmdFragment = QStringLiteral(
        "SetStage SunforgeQuest 20\n"
        "AddItem SilverBolt 12\n"
        "ShowMessage \"Stage twenty reached\"\n");

    const ExecutionResult r2 = vm.executeSource(QStringLiteral("frag_cmd"), cmdFragment, true, host, ctx);
    QVERIFY2(r2.ok, qPrintable(r2.error));
    QCOMPARE(host.getQuestStage(QStringLiteral("SunforgeQuest")), 20);
    QCOMPARE(host.getItemCount(QStringLiteral("SilverBolt")), 12);
    QCOMPARE(host.shownMessages.last(), QStringLiteral("Stage twenty reached"));
}

void TestObScriptVM::testPersistentInstanceLocalsAcrossTicks()
{
    const QString source = QStringLiteral(
        "scn TickerScript\n"
        "short counter\n"
        "float elapsed\n"
        "ref keeperRef\n"
        "begin GameMode\n"
        "    set counter to counter + 1\n"
        "    set elapsed to elapsed + 0.5\n"
        "    if (counter == 1)\n"
        "        set keeperRef to \"ElderAlaric\"\n"
        "    endif\n"
        "end\n");

    VM vm;
    const CompiledUnit& unit = vm.compileAndCache(QStringLiteral("ticker"), source, false);
    QVERIFY2(unit.ok, qPrintable(unit.error));
    QVERIFY(unit.defaultLocals.contains(QStringLiteral("counter")));
    QVERIFY(unit.defaultLocals.contains(QStringLiteral("elapsed")));
    QVERIFY(unit.defaultLocals.contains(QStringLiteral("keeperref")));

    MockScriptHost host;
    QHash<QString, Value> locals;
    ExecutionContext ctx;
    ctx.activeBlock = QStringLiteral("GameMode");

    for (int i = 0; i < 4; ++i) {
        const ExecutionResult res = vm.executeUnit(unit, host, ctx, &locals);
        QVERIFY2(res.ok, qPrintable(res.error));
    }

    QCOMPARE(locals.value(QStringLiteral("counter")).asInt(), qint64(4));
    QVERIFY(qAbs(locals.value(QStringLiteral("elapsed")).asFloat() - 2.0) < 1e-6);
    QCOMPARE(locals.value(QStringLiteral("keeperref")).asString(), QStringLiteral("ElderAlaric"));
}

void TestObScriptVM::testHostCallbacksGlobalsQuestsInventoryActorStatsMessages()
{
    MockScriptHost host;
    host.setActorValue(QStringLiteral("Health"), 100.0, QStringLiteral("player"));
    host.setActorValue(QStringLiteral("Health"), 60.0, QStringLiteral("RaiderBoss"));

    const QString script = QStringLiteral(
        "scn GameplayCallbacksScript\n"
        "short hadSword\n"
        "short stageNow\n"
        "short stage10Done\n"
        "short stage30Done\n"
        "float hpAfter\n"
        "short bossDeadBefore\n"
        "short bossDeadAfter\n"
        "float gVal\n"
        "begin GameMode\n"
        "    SetGlobalValue(\"TrialCounter\", 7)\n"
        "    set gVal to GetGlobalValue(\"TrialCounter\")\n"
        "    SetStage(\"TrialQuest\", 20)\n"
        "    set stageNow to GetStage(\"TrialQuest\")\n"
        "    set stage10Done to GetStageDone(\"TrialQuest\", 10)\n"
        "    set stage30Done to GetStageDone(\"TrialQuest\", 30)\n"
        "    AddItem(\"IronBlade\", 3)\n"
        "    RemoveItem(\"IronBlade\", 1)\n"
        "    set hadSword to GetItemCount(\"IronBlade\")\n"
        "    ModAV(\"Health\", -25)\n"
        "    set hpAfter to GetAV(\"Health\")\n"
        "    set bossDeadBefore to IsActorDead(\"RaiderBoss\")\n"
        "    Kill(\"RaiderBoss\")\n"
        "    set bossDeadAfter to IsActorDead(\"RaiderBoss\")\n"
        "    ShowMessage(\"All callbacks fired\")\n"
        "end\n");

    VM vm;
    QHash<QString, Value> locals;
    ExecutionContext ctx;
    ctx.activeBlock = QStringLiteral("GameMode");
    const ExecutionResult res = vm.executeSource(QStringLiteral("callbacks"), script, false, host, ctx, &locals);
    QVERIFY2(res.ok, qPrintable(res.error));

    QCOMPARE(locals.value(QStringLiteral("gval")).asInt(), qint64(7));
    QCOMPARE(host.getGlobal(QStringLiteral("TrialCounter")).asInt(), qint64(7));
    QCOMPARE(locals.value(QStringLiteral("stagenow")).asInt(), qint64(20));
    QCOMPARE(locals.value(QStringLiteral("stage10done")).asInt(), qint64(1));
    QCOMPARE(locals.value(QStringLiteral("stage30done")).asInt(), qint64(0));
    QCOMPARE(locals.value(QStringLiteral("hadsword")).asInt(), qint64(2));
    QCOMPARE(host.getItemCount(QStringLiteral("IronBlade")), 2);
    QVERIFY(qAbs(locals.value(QStringLiteral("hpafter")).asFloat() - 75.0) < 1e-6);
    QCOMPARE(locals.value(QStringLiteral("bossdeadbefore")).asInt(), qint64(0));
    QCOMPARE(locals.value(QStringLiteral("bossdeadafter")).asInt(), qint64(1));
    QVERIFY(host.isActorDead(QStringLiteral("RaiderBoss")));
    QCOMPARE(host.shownMessages, QStringList({ QStringLiteral("All callbacks fired") }));
}

void TestObScriptVM::testIfElseIfElseAndOperators()
{
    const QString script = QStringLiteral(
        "let a = (2 + 3) * 4 - 5\n"         // 15
        "let b = 15 / 3 + 17 % 5\n"         // 5 + 2 = 7
        "let neg = -b\n"                    // -7
        "let cmp1 = (a > b) && (b >= 7)\n"  // true
        "let cmp2 = (a == 15) && (b != 8)\n"// true
        "let cmp3 = (a < 10) || !(b <= 6)\n"// true
        "let out = 0\n"
        "if (cmp1 && cmp2 && cmp3)\n"
        "    out = a + b + neg\n"           // 15 + 7 - 7 = 15
        "endif\n"
        "out\n");

    VM vm;
    MockScriptHost host;
    QHash<QString, Value> locals;
    const ExecutionResult res = vm.executeSource(QStringLiteral("ops"), script, true, host, {}, &locals);
    QVERIFY2(res.ok, qPrintable(res.error));
    QCOMPARE(locals.value(QStringLiteral("a")).asInt(), qint64(15));
    QCOMPARE(locals.value(QStringLiteral("b")).asInt(), qint64(7));
    QCOMPARE(locals.value(QStringLiteral("neg")).asInt(), qint64(-7));
    QCOMPARE(locals.value(QStringLiteral("out")).asInt(), qint64(15));
    QCOMPARE(res.returnValue.asInt(), qint64(15));
}

void TestObScriptVM::testIfElseIfElseBranchTable_data()
{
    QTest::addColumn<int>("input");
    QTest::addColumn<int>("expectedBranch");

    QTest::newRow("branch_if") << 1 << 100;
    QTest::newRow("branch_elseif_1") << 2 << 200;
    QTest::newRow("branch_elseif_2") << 3 << 300;
    QTest::newRow("branch_else") << 99 << 400;
}

void TestObScriptVM::testIfElseIfElseBranchTable()
{
    QFETCH(int, input);
    QFETCH(int, expectedBranch);

    const QString script = QStringLiteral(
        "short branchResult\n"
        "begin GameMode\n"
        "    if (selector == 1)\n"
        "        set branchResult to 100\n"
        "    elseif (selector == 2)\n"
        "        set branchResult to 200\n"
        "    elseif (selector == 3)\n"
        "        set branchResult to 300\n"
        "    else\n"
        "        set branchResult to 400\n"
        "    endif\n"
        "end\n");

    VM vm;
    MockScriptHost host;
    QHash<QString, Value> locals;
    locals.insert(QStringLiteral("selector"), Value::fromInt(input));
    ExecutionContext ctx;
    ctx.activeBlock = QStringLiteral("GameMode");

    const ExecutionResult res = vm.executeSource(QStringLiteral("elseif_table"), script, false, host, ctx, &locals);
    QVERIFY2(res.ok, qPrintable(res.error));
    QCOMPARE(locals.value(QStringLiteral("branchresult")).asInt(), qint64(expectedBranch));
}

void TestObScriptVM::testWatchdogInfiniteLoopAndDivByZero()
{
    VM vm;
    MockScriptHost host;

    // 1. Infinite while (1) loop must abort cleanly at maxInstructions
    const QString infScript = QStringLiteral(
        "let i = 0\n"
        "while (1)\n"
        "    i = i + 1\n"
        "endwhile\n");

    ExecutionContext ctx;
    ctx.maxInstructions = 250;
    const ExecutionResult infRes = vm.executeSource(QStringLiteral("inf_loop"), infScript, true, host, ctx);
    QVERIFY(!infRes.ok);
    QVERIFY(infRes.budgetExceeded);
    QVERIFY(!infRes.error.isEmpty());
    QVERIFY(infRes.instructionsExecuted > 250);

    // 2. Integer division by zero must fail cleanly without crashing
    const ExecutionResult divZeroRes = vm.executeSource(QStringLiteral("div0"), QStringLiteral("let x = 10 / 0\n"), true, host);
    QVERIFY(!divZeroRes.ok);
    QVERIFY(!divZeroRes.budgetExceeded);
    QVERIFY(!divZeroRes.error.isEmpty());

    // 3. Modulo by zero must fail cleanly without crashing
    const ExecutionResult modZeroRes = vm.executeSource(QStringLiteral("mod0"), QStringLiteral("let x = 10 % 0\n"), true, host);
    QVERIFY(!modZeroRes.ok);
    QVERIFY(!modZeroRes.budgetExceeded);
    QVERIFY(!modZeroRes.error.isEmpty());
}

void TestObScriptVM::testInfoRecordSctxRoundTrip()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString path1 = tmp.path() + QStringLiteral("/info_sctx_1.esp");
    const QString fragment1 = QStringLiteral("SetStage(\"Starter_Trial\", 10)\nShowMessage(\"Begin!\")");

    InfoRecord orig;
    orig.blank();
    orig.formId = 0x00001234;
    orig.responseText = QStringLiteral("May the Sunforge guide your path.");
    orig.scriptFragment = fragment1;

    {
        QFile out(path1);
        QVERIFY(out.open(QIODevice::WriteOnly));
        ESMWriter writer;
        writer.setVersion(1.7f);
        writer.setAuthor(QStringLiteral("OpenCK Tester"));
        writer.save(out);

        RecHeader rh;
        rh.id = orig.formId;
        writer.startRecord('INFO', rh);
        orig.save(writer);
        writer.endRecord();
        writer.close();
    }

    InfoRecord loaded;
    {
        ESMReader reader(path1);
        reader.open();
        QVERIFY(reader.isLeft());
        QCOMPARE(reader.readName(), NAME('INFO'));
        loaded.load(reader, false);
    }

    QVERIFY(loaded.hasSctx);
    QCOMPARE(loaded.scriptFragment, fragment1);
    QCOMPARE(loaded.responseText, orig.responseText);
    QVERIFY(loaded.loadOrder.contains(NAME('SCTX')));
    QVERIFY(!loaded.sctxRaw.isEmpty());

    // Re-save unmodified and reload -> SCTX stays intact verbatim
    const QString path2 = tmp.path() + QStringLiteral("/info_sctx_2.esp");
    {
        QFile out(path2);
        QVERIFY(out.open(QIODevice::WriteOnly));
        ESMWriter writer;
        writer.setVersion(1.7f);
        writer.save(out);

        RecHeader rh;
        rh.id = loaded.formId;
        writer.startRecord('INFO', rh);
        loaded.save(writer);
        writer.endRecord();
        writer.close();
    }

    InfoRecord reloaded;
    {
        ESMReader reader(path2);
        reader.open();
        QCOMPARE(reader.readName(), NAME('INFO'));
        reloaded.load(reader, false);
    }
    QVERIFY(reloaded.hasSctx);
    QCOMPARE(reloaded.scriptFragment, fragment1);
    QCOMPARE(reloaded.sctxRaw, loaded.sctxRaw);

    // Edit scriptFragment and verify updated SCTX survives save/reload
    const QString fragment2 = QStringLiteral("SetStage(\"Starter_Trial\", 30)");
    reloaded.scriptFragment = fragment2;
    const QString path3 = tmp.path() + QStringLiteral("/info_sctx_3.esp");
    {
        QFile out(path3);
        QVERIFY(out.open(QIODevice::WriteOnly));
        ESMWriter writer;
        writer.setVersion(1.7f);
        writer.save(out);

        RecHeader rh;
        rh.id = reloaded.formId;
        writer.startRecord('INFO', rh);
        reloaded.save(writer);
        writer.endRecord();
        writer.close();
    }

    InfoRecord edited;
    {
        ESMReader reader(path3);
        reader.open();
        QCOMPARE(reader.readName(), NAME('INFO'));
        edited.load(reader, false);
    }
    QVERIFY(edited.hasSctx);
    QCOMPARE(edited.scriptFragment, fragment2);
}

QTEST_MAIN(TestObScriptVM)
#include "test_obscriptvm.moc"
