#include "tes3to5migratedialog.hpp"

#include "../../../libs/files/log/logger.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

Tes3To5MigrateDialog::Tes3To5MigrateDialog(QWidget* parent)
    : QDialog(parent)
{
    LOG_INFO("Tes3To5MigrateDialog opened");
    setWindowTitle(tr("Migrate TES3 to TES5"));
    setMinimumSize(780, 640);
    setupUi();
}

Tes3To5MigrateDialog::~Tes3To5MigrateDialog() = default;

void Tes3To5MigrateDialog::setupUi()
{
    auto* root = new QVBoxLayout(this);
    mStack = new QStackedWidget(this);
    root->addWidget(mStack);

    auto* setupPage = new QWidget(mStack);
    auto* setupLayout = new QVBoxLayout(setupPage);

    auto* intro = new QLabel(
        tr("Migrate a Morrowind (TES3) plugin to a Skyrim SE (TES5) plugin. "
           "Optionally point at a loose Data directory to upgrade referenced "
           "NetImmerse 4.0.0.2 meshes to Gamebryo 20.2.0.7 static meshes."),
        setupPage);
    intro->setWordWrap(true);
    setupLayout->addWidget(intro);

    auto* form = new QGridLayout();
    int row = 0;

    form->addWidget(new QLabel(tr("Source plugin (.esp/.esm):"), setupPage), row, 0);
    mSourceEdit = new QLineEdit(setupPage);
    mSourceEdit->setPlaceholderText(tr("path to a Morrowind .esp or .esm"));
    form->addWidget(mSourceEdit, row, 1);
    auto* sourceBrowse = new QPushButton(tr("Browse..."), setupPage);
    form->addWidget(sourceBrowse, row, 2);
    connect(sourceBrowse, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onBrowseSource);
    ++row;

    form->addWidget(new QLabel(tr("Source Data directory (optional):"), setupPage), row, 0);
    mSourceDataEdit = new QLineEdit(setupPage);
    mSourceDataEdit->setPlaceholderText(tr("loose Data directory containing meshes\\..."));
    form->addWidget(mSourceDataEdit, row, 1);
    auto* sourceDataBrowse = new QPushButton(tr("Browse..."), setupPage);
    form->addWidget(sourceDataBrowse, row, 2);
    connect(sourceDataBrowse, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onBrowseSourceData);
    ++row;

    form->addWidget(new QLabel(tr("Output directory:"), setupPage), row, 0);
    mOutputDirEdit = new QLineEdit(setupPage);
    mOutputDirEdit->setPlaceholderText(tr("folder that will contain the .esp and Data/"));
    form->addWidget(mOutputDirEdit, row, 1);
    auto* outputBrowse = new QPushButton(tr("Browse..."), setupPage);
    form->addWidget(outputBrowse, row, 2);
    connect(outputBrowse, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onBrowseOutputDir);
    ++row;

    form->addWidget(new QLabel(tr("Output filename:"), setupPage), row, 0);
    mOutputNameEdit = new QLineEdit(setupPage);
    mOutputNameEdit->setPlaceholderText(tr("MyMigratedMod.esp"));
    form->addWidget(mOutputNameEdit, row, 1, 1, 2);
    ++row;

    mMasterCheck = new QCheckBox(tr("Mark output as Master"), setupPage);
    form->addWidget(mMasterCheck, row, 1);
    ++row;

    setupLayout->addLayout(form);

    auto* setupButtons = new QHBoxLayout();
    setupButtons->addStretch();
    mMigrateBtn = new QPushButton(tr("Migrate"), setupPage);
    mMigrateBtn->setDefault(true);
    setupButtons->addWidget(mMigrateBtn);
    auto* cancelBtn = new QPushButton(tr("Cancel"), setupPage);
    setupButtons->addWidget(cancelBtn);
    connect(mMigrateBtn, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onMigrate);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    setupLayout->addLayout(setupButtons);

    setupLayout->addWidget(new QLabel(tr("Progress:"), setupPage));
    mProgressLog = new QPlainTextEdit(setupPage);
    mProgressLog->setReadOnly(true);
    mProgressLog->setMinimumHeight(180);
    setupLayout->addWidget(mProgressLog, 1);

    mStack->addWidget(setupPage);

    auto* reportPage = new QWidget(mStack);
    auto* reportLayout = new QVBoxLayout(reportPage);

    mSummaryLabel = new QLabel(reportPage);
    mSummaryLabel->setWordWrap(true);
    mSummaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    reportLayout->addWidget(mSummaryLabel);

    reportLayout->addWidget(new QLabel(tr("Warnings and TODOs:"), reportPage));
    mReportText = new QPlainTextEdit(reportPage);
    mReportText->setReadOnly(true);
    reportLayout->addWidget(mReportText, 1);

    auto* reportButtons = new QHBoxLayout();
    mOpenOutputBtn = new QPushButton(tr("Open Output in Editor"), reportPage);
    mPlayOutputBtn = new QPushButton(tr("Play in Engine (F5)"), reportPage);
    mPlayOutputBtn->setShortcut(QKeySequence(Qt::Key_F5));
    auto* closeBtn = new QPushButton(tr("Close"), reportPage);
    reportButtons->addWidget(mOpenOutputBtn);
    reportButtons->addWidget(mPlayOutputBtn);
    reportButtons->addStretch();
    reportButtons->addWidget(closeBtn);
    reportLayout->addLayout(reportButtons);

    connect(mOpenOutputBtn, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onOpenOutput);
    connect(mPlayOutputBtn, &QPushButton::clicked, this, &Tes3To5MigrateDialog::onPlayOutput);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    mStack->addWidget(reportPage);
    mStack->setCurrentIndex(0);
}

void Tes3To5MigrateDialog::appendLog(const QString& line)
{
    if (!line.trimmed().isEmpty())
        mProgressLog->appendPlainText(line);
}

void Tes3To5MigrateDialog::onBrowseSource()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Source TES3 Plugin"), QString(),
        tr("Morrowind plugins (*.esp *.esm);;All Files (*)"));
    if (path.isEmpty())
        return;
    mSourceEdit->setText(QDir::toNativeSeparators(path));
    const QFileInfo info(path);
    if (mOutputDirEdit->text().trimmed().isEmpty())
        mOutputDirEdit->setText(QDir::toNativeSeparators(info.absolutePath()));
    if (mOutputNameEdit->text().trimmed().isEmpty())
        mOutputNameEdit->setText(info.completeBaseName() + QStringLiteral("_TES5.esp"));
}

void Tes3To5MigrateDialog::onBrowseSourceData()
{
    const QString path = QFileDialog::getExistingDirectory(
        this, tr("Source Data Directory"), mSourceDataEdit->text().trimmed());
    if (!path.isEmpty())
        mSourceDataEdit->setText(QDir::toNativeSeparators(path));
}

void Tes3To5MigrateDialog::onBrowseOutputDir()
{
    const QString path = QFileDialog::getExistingDirectory(
        this, tr("Output Directory"), mOutputDirEdit->text().trimmed());
    if (!path.isEmpty())
        mOutputDirEdit->setText(QDir::toNativeSeparators(path));
}

void Tes3To5MigrateDialog::onMigrate()
{
    const QString source = mSourceEdit->text().trimmed();
    const QFileInfo sourceInfo(source);
    if (source.isEmpty() || !sourceInfo.exists() || !sourceInfo.isFile()) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("Pick an existing source TES3 .esp or .esm file."));
        return;
    }
    const QString suffix = sourceInfo.suffix().toLower();
    if (suffix != QStringLiteral("esp") && suffix != QStringLiteral("esm")) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("The source plugin must be a .esp or .esm file."));
        return;
    }

    const QString outputDir = mOutputDirEdit->text().trimmed();
    if (outputDir.isEmpty()) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("Choose an output directory."));
        return;
    }
    QString outputName = mOutputNameEdit->text().trimmed();
    if (outputName.isEmpty()) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("Enter an output .esp filename."));
        return;
    }
    if (!outputName.endsWith(QStringLiteral(".esp"), Qt::CaseInsensitive)) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("The output filename must end with .esp."));
        return;
    }
    if (!QDir().mkpath(outputDir)) {
        QMessageBox::warning(this, tr("Migrate TES3 to TES5"),
                             tr("Could not create output directory '%1'.").arg(outputDir));
        return;
    }

    const QString outputPath = QDir(outputDir).filePath(outputName);
    const QString reportPath = QDir(outputDir).filePath(QStringLiteral("migration_report.json"));
    mOutputPluginPath.clear();
    mOutputDataDir.clear();

    Tes3To5Options options;
    options.master = mMasterCheck->isChecked();
    options.sourceDataDir = mSourceDataEdit->text().trimmed();
    options.progress = [this](const QString& message) {
        appendLog(message);
        QCoreApplication::processEvents();
    };

    mMigrateBtn->setEnabled(false);
    mProgressLog->clear();
    appendLog(tr("Starting migration: %1").arg(sourceInfo.fileName()));
    QCoreApplication::processEvents();

    MigrationReport report;
    const bool ok = migrateTes3ToTes5(source, outputPath, reportPath, options, &report);

    if (ok && QFileInfo::exists(outputPath)) {
        mOutputPluginPath = QFileInfo(outputPath).absoluteFilePath();
        mOutputDataDir = QDir(outputDir).filePath(QStringLiteral("Data"));
    }
    mMigrateBtn->setEnabled(true);
    showReport(report);
}

void Tes3To5MigrateDialog::showReport(const MigrationReport& report)
{
    QStringList summary;
    summary << (report.ok ? tr("Migration completed successfully.") : tr("Migration failed: %1").arg(report.error));
    if (!mOutputPluginPath.isEmpty())
        summary << tr("Output: %1").arg(QDir::toNativeSeparators(mOutputPluginPath));
    summary << tr("Objects: %1   Cells: %2 (exterior split: %3)   LAND cells: %4   Refs: %5 (doors linked: %6)")
                   .arg(report.objectsConverted).arg(report.cellsConverted).arg(report.exteriorCellsSplit)
                   .arg(report.landCellsWritten).arg(report.refsConverted).arg(report.doorsLinked);
    summary << tr("NPCs: %1   AI packages: %2 (%3 approximated)   Quests: %4   Dialogs: %5   Infos: %6")
                   .arg(report.npcsConverted).arg(report.aiPackagesConverted).arg(report.aiPackagesApproximated)
                   .arg(report.questsConverted).arg(report.dialogsConverted).arg(report.infosConverted);
    summary << tr("Conditions: %1 (%2 unmapped)   Scripts: %3 (%4 TODO lines)   Meshes: %5 converted, %6 skipped")
                   .arg(report.conditionsConverted).arg(report.conditionsUnmapped)
                   .arg(report.scriptsConverted).arg(report.scriptTodoLines)
                   .arg(report.meshesConverted).arg(report.meshesSkipped);
    summary << tr("Approximated: %1   Skipped: %2   Warnings: %3   TODOs: %4")
                   .arg(report.approximated).arg(report.skipped)
                   .arg(report.warnings.size()).arg(report.todos.size());
    mSummaryLabel->setText(summary.join(QLatin1Char('\n')));

    QStringList lines;
    if (!report.ok && !report.error.isEmpty())
        lines << tr("ERROR: %1").arg(report.error);
    if (!report.warnings.isEmpty()) {
        lines << tr("Warnings (%1):").arg(report.warnings.size());
        for (const QString& warning : report.warnings)
            lines << QStringLiteral("  [warning] ") + warning;
    }
    if (!report.todos.isEmpty()) {
        lines << tr("TODOs (%1):").arg(report.todos.size());
        for (const QString& todo : report.todos)
            lines << QStringLiteral("  [todo] ") + todo;
    }
    if (lines.isEmpty())
        lines << tr("No warnings or TODOs were reported.");
    mReportText->setPlainText(lines.join(QLatin1Char('\n')));

    const bool hasOutput = !mOutputPluginPath.isEmpty();
    mOpenOutputBtn->setEnabled(hasOutput);
    mPlayOutputBtn->setEnabled(hasOutput);
    mStack->setCurrentIndex(1);
}

void Tes3To5MigrateDialog::onOpenOutput()
{
    if (mOutputPluginPath.isEmpty())
        return;
    emit openOutputRequested(mOutputPluginPath, mOutputDataDir);
    accept();
}

void Tes3To5MigrateDialog::onPlayOutput()
{
    if (mOutputPluginPath.isEmpty())
        return;
    emit playOutputRequested(mOutputPluginPath, mOutputDataDir);
    accept();
}
