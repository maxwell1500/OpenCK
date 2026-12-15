#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include "libs/files/filepaths.hpp"
#include "libs/files/log/logger.hpp"
#include "libs/files/nif/nifparser.hpp"
#include "src/model/tools/assetversionstore.hpp"
#include "src/model/tools/blenderbridge.hpp"
#include "src/view/window/assethistorydialog.hpp"
#include "src/view/window/livesyncdialog.hpp"
#include "src/view/window/nifcomparisondialog.hpp"
#include "src/view/window/nifviewportwidget.hpp"
#include "src/view/window/preferencesdialog.hpp"

namespace {

void writeMeshWithVerts(const QString& path, const QString& name, int vertexCount)
{
    Nif::NifParser parser;
    auto* root = new Nif::Node();
    root->name = name;
    Nif::TriShape shape;
    shape.name = name;
    for (int i = 0; i < vertexCount; ++i)
    {
        shape.vertices.append({ static_cast<float>(i), 0.0f, 0.0f });
        shape.uvs.append({ 0.0f, 0.0f });
    }
    if (vertexCount >= 3)
        shape.indices = { 0, 1, 2 };
    root->shapes.append(shape);
    parser.setRoot(root);
    QVERIFY2(parser.save(path), qPrintable(path));
}

QByteArray readAllBytes(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

QPushButton* findButtonByText(QWidget* root, const QString& text)
{
    for (QPushButton* btn : root->findChildren<QPushButton*>())
    {
        if (btn->text() == text)
            return btn;
    }
    return nullptr;
}

} // namespace

class TestAssetHistoryDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testAssetHistoryDialogRevisionsPinAndCompare();
    void testCreateCheckpointAndRevertViaDialog();
    void testLiveSyncDialogHistoryControls();
    void testNifViewportSaveAndRevertReload();
    void testPreferencesDialogMaxHistorySnapshots();
};

void TestAssetHistoryDialog::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
    OpenCK::Logging::Logger::instance().init(
        QStringLiteral("C:/Users/max/AppData/Local/Temp/opencode/test_assethistorydialog_log.txt"));
}

void TestAssetHistoryDialog::testAssetHistoryDialogRevisionsPinAndCompare()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString mesh = dir.filePath(QStringLiteral("lawgiver.nif"));
    const QString blend = dir.filePath(QStringLiteral("lawgiver.blend"));

    writeMeshWithVerts(mesh, QStringLiteral("v1"), 3);
    const QString rev1 = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Initial Baseline"), QString(), QString(), true);
    QCOMPARE(rev1, QStringLiteral("rev_0001"));

    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLENDER-LAWGIVER-V2");
    }
    writeMeshWithVerts(mesh, QStringLiteral("v2"), 5);
    const QString rev2 = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Blender Live-Sync"), QStringLiteral("Beveled barrel"), blend, false);
    QCOMPARE(rev2, QStringLiteral("rev_0002"));

    AssetHistoryDialog dlg(mesh, QStringLiteral("Lawgiver"));
    auto* table = dlg.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 2);

    // Newest revision appears first.
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("rev_0002"));
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Blender Live-Sync"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("Beveled barrel"));
    QCOMPARE(table->item(0, 4)->text(), QStringLiteral("5 / 1"));
    QCOMPARE(table->item(0, 6)->text(), QStringLiteral(".blend"));
    QCOMPARE(table->item(1, 0)->text(), QStringLiteral("rev_0001"));
    QVERIFY(table->item(1, 6)->text().contains(QStringLiteral("Pinned")));

    // Toggle Pin on selected top row (rev_0002).
    table->selectRow(0);
    QPushButton* pinBtn = findButtonByText(&dlg, QStringLiteral("Pin"));
    QVERIFY(pinBtn != nullptr);
    pinBtn->click();
    QPushButton* unpinBtn = findButtonByText(&dlg, QStringLiteral("Unpin"));
    QVERIFY(unpinBtn != nullptr);
    QVERIFY(table->item(0, 6)->text().contains(QStringLiteral("Pinned")));

    const auto revsAfterPin = AssetVersionStore::listRevisions(mesh);
    QCOMPARE(revsAfterPin.size(), 2);
    QVERIFY(revsAfterPin[1].pinned);

    // Open Compare with Current... (NifComparisonDialog) and dismiss it cleanly.
    QPushButton* compareBtn = findButtonByText(&dlg, QStringLiteral("Compare with Current..."));
    QVERIFY(compareBtn != nullptr);
    QVERIFY(compareBtn->isEnabled());
    bool modalOpened = false;
    QTimer::singleShot(100, &dlg, [&]() {
        if (auto* cmp = qobject_cast<NifComparisonDialog*>(QApplication::activeModalWidget()))
        {
            modalOpened = true;
            cmp->accept();
        }
        else if (QWidget* w = QApplication::activeModalWidget())
        {
            w->close();
        }
    });
    compareBtn->click();
    QVERIFY(modalOpened);
}

void TestAssetHistoryDialog::testCreateCheckpointAndRevertViaDialog()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString mesh = dir.filePath(QStringLiteral("rifle.nif"));
    const QString blend = dir.filePath(QStringLiteral("rifle.blend"));

    writeMeshWithVerts(mesh, QStringLiteral("v1"), 4);
    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLEND_V1_GOOD");
    }
    const QByteArray v1NifBytes = readAllBytes(mesh);
    const QString rev1 = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Initial Baseline"), QString(), blend, true);
    QCOMPARE(rev1, QStringLiteral("rev_0001"));

    AssetHistoryDialog dlg(mesh, QStringLiteral("Rifle"));
    auto* table = dlg.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);

    // Mutate mesh + blend on disk and trigger Create Checkpoint... via modal QInputDialog.
    writeMeshWithVerts(mesh, QStringLiteral("v2"), 6);
    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLEND_V2_WIP");
    }

    QPushButton* checkpointBtn = findButtonByText(&dlg, QStringLiteral("Create Checkpoint..."));
    QVERIFY(checkpointBtn != nullptr);
    QTimer::singleShot(100, &dlg, []() {
        if (auto* input = qobject_cast<QInputDialog*>(QApplication::activeModalWidget()))
        {
            input->setTextValue(QStringLiteral("WIP stock edit"));
            input->accept();
        }
    });
    checkpointBtn->click();

    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Manual Checkpoint"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("WIP stock edit"));

    // Select rev_0001 (bottom row) and click Revert to Selected, confirming QMessageBox::Yes.
    table->selectRow(1);
    QCOMPARE(table->item(1, 0)->text(), QStringLiteral("rev_0001"));

    QSignalSpy revertedSpy(&dlg, &AssetHistoryDialog::assetReverted);
    QPushButton* revertBtn = findButtonByText(&dlg, QStringLiteral("Revert to Selected"));
    QVERIFY(revertBtn != nullptr);
    QTimer::singleShot(100, &dlg, []() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
        {
            if (QAbstractButton* yesBtn = box->button(QMessageBox::Yes))
                yesBtn->click();
            else
                box->accept();
        }
    });
    revertBtn->click();

    QCOMPARE(revertedSpy.count(), 1);
    QCOMPARE(revertedSpy.at(0).at(0).toString(), mesh);
    QCOMPARE(readAllBytes(mesh), v1NifBytes);
    QCOMPARE(readAllBytes(blend), QByteArray("BLEND_V1_GOOD"));

    // Pre-Revert Backup should now be the newest row in the refreshed table.
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Pre-Revert Backup"));
}

void TestAssetHistoryDialog::testLiveSyncDialogHistoryControls()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString mesh = dir.filePath(QStringLiteral("shield.nif"));
    const QString output = dir.filePath(QStringLiteral("shield_opencklive.nif"));
    writeMeshWithVerts(mesh, QStringLiteral("shield_v1"), 3);

    BlenderBridge::AssetContext ctx;
    ctx.nifPath = mesh;
    BlenderBridge bridge;
    QVERIFY(bridge.armSession(ctx, output));

    LiveSyncDialog dlg(&bridge);
    QPushButton* commitBtn = findButtonByText(&dlg, QStringLiteral("Commit Verified Export to Asset"));
    QVERIFY(commitBtn != nullptr);
    // Must stay disabled until Blender writes a verified export.
    QVERIFY(!commitBtn->isEnabled());

    QPushButton* historyBtn = findButtonByText(&dlg, QStringLiteral("Version History / Revert..."));
    QVERIFY(historyBtn != nullptr);
    QVERIFY(historyBtn->isEnabled());

    auto hasCountLabel = [&dlg](const QString& expected) {
        for (QLabel* lbl : dlg.findChildren<QLabel*>())
        {
            if (lbl->text() == expected)
                return true;
        }
        return false;
    };
    QVERIFY(hasCountLabel(QStringLiteral("Revisions saved: 1")));

    // Write a verified export to output and wait for Commit button to enable.
    QSignalSpy verifiedSpy(&bridge, &BlenderBridge::exportVerified);
    writeMeshWithVerts(output, QStringLiteral("shield_v2"), 5);
    QTRY_COMPARE_WITH_TIMEOUT(verifiedSpy.count(), 1, 10000);
    QVERIFY(commitBtn->isEnabled());

    commitBtn->click();
    QVERIFY(!commitBtn->isEnabled());
    QVERIFY(hasCountLabel(QStringLiteral("Revisions saved: 2")));

    QPushButton* stopBtn = findButtonByText(&dlg, QStringLiteral("Stop Watching"));
    QVERIFY(stopBtn != nullptr);
    stopBtn->click();
    QVERIFY(!historyBtn->isEnabled());
}

void TestAssetHistoryDialog::testNifViewportSaveAndRevertReload()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString mesh = dir.filePath(QStringLiteral("helmet.nif"));
    writeMeshWithVerts(mesh, QStringLiteral("helmet_base"), 3);
    const QByteArray initialBytes = readAllBytes(mesh);

    QWidget host;
    NifViewportWidget viewport(&host);
    QVERIFY(viewport.loadNif(mesh));

    // Mutate geometry inside viewport and save: should create Pre-Save Backup + OpenCK Mesh Save.
    viewport.translateMesh(1.5f, 0.0f, 0.0f);
    QVERIFY(viewport.saveNif(mesh));
    const QByteArray savedBytes = readAllBytes(mesh);
    QVERIFY(savedBytes != initialBytes);

    const auto revs = AssetVersionStore::listRevisions(mesh);
    QCOMPARE(revs.size(), 2);
    QCOMPARE(revs[0].source, QStringLiteral("Pre-Save Backup"));
    QCOMPARE(revs[1].source, QStringLiteral("OpenCK Mesh Save"));

    QString err;
    QVERIFY2(AssetVersionStore::revertToRevision(mesh, revs[0].id, &err), qPrintable(err));
    QCOMPARE(readAllBytes(mesh), initialBytes);
    QVERIFY(viewport.loadNif(mesh));
}

void TestAssetHistoryDialog::testPreferencesDialogMaxHistorySnapshots()
{
    const QString confPath = FilePaths::configFilePath();
    bool hadValue = false;
    QVariant originalValue;
    {
        QSettings conf(confPath, QSettings::IniFormat);
        conf.beginGroup(QStringLiteral("Blender"));
        hadValue = conf.contains(QStringLiteral("MaxRevisions"));
        originalValue = conf.value(QStringLiteral("MaxRevisions"));
        conf.endGroup();
    }

    auto restoreConfig = [&]() {
        QSettings conf(confPath, QSettings::IniFormat);
        conf.beginGroup(QStringLiteral("Blender"));
        if (hadValue)
            conf.setValue(QStringLiteral("MaxRevisions"), originalValue);
        else
            conf.remove(QStringLiteral("MaxRevisions"));
        conf.endGroup();
        conf.sync();
    };

    try
    {
        PreferencesDialog prefs;
        prefs.selectCategory(QStringLiteral("Blender"));

        QSpinBox* maxRevSpin = nullptr;
        for (QSpinBox* sb : prefs.findChildren<QSpinBox*>())
        {
            if (sb->minimum() == 1 && sb->maximum() == 500)
            {
                maxRevSpin = sb;
                break;
            }
        }
        QVERIFY(maxRevSpin != nullptr);
        maxRevSpin->setValue(42);

        QPushButton* saveBtn = findButtonByText(&prefs, QStringLiteral("Save"));
        QVERIFY(saveBtn != nullptr);
        saveBtn->click();

        QCOMPARE(AssetVersionStore::configuredMaxRevisions(), 42);

        PreferencesDialog reloaded;
        QSpinBox* reloadedSpin = nullptr;
        for (QSpinBox* sb : reloaded.findChildren<QSpinBox*>())
        {
            if (sb->minimum() == 1 && sb->maximum() == 500)
            {
                reloadedSpin = sb;
                break;
            }
        }
        QVERIFY(reloadedSpin != nullptr);
        QCOMPARE(reloadedSpin->value(), 42);
    }
    catch (...)
    {
        restoreConfig();
        throw;
    }

    restoreConfig();
}

QTEST_MAIN(TestAssetHistoryDialog)
#include "test_assethistorydialog.moc"
