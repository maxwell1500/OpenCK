#include "gameexporterdialog.hpp"

#include "../../model/game/gameproject.hpp"
#include "../../model/world/data.hpp"
#include "../../../libs/files/esm/gameformat.hpp"

#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

namespace
{

int schemaComboIndexForFormat(GameFormat::Game game)
{
    switch (game)
    {
    case GameFormat::Game::Morrowind: return 0;
    case GameFormat::Game::Oblivion:  return 1;
    case GameFormat::Game::Skyrim:    return 2;
    case GameFormat::Game::Fallout4:  return 3;
    case GameFormat::Game::Starfield: return 4;
    default:                          return 2;
    }
}

QString defaultProjectDataDir(const QString& slug)
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (base.isEmpty())
        base = QDir::homePath();
    return QDir(base).filePath(QStringLiteral("OpenCK/Games/%1/Data").arg(slug));
}

QString defaultExportOutputDir(const QString& slug)
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (base.isEmpty())
        base = QDir::homePath();
    return QDir(base).filePath(QStringLiteral("OpenCK/Exports/%1").arg(slug));
}

QString normalizedPathKey(const QString& path)
{
    if (path.trimmed().isEmpty())
        return QString();
    return QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed())).toLower();
}

QString findProjectManifestPath(const QString& pluginPath, const QString& sourceDataDir)
{
    QStringList candidateDirs;
    auto addDirAndParent = [&candidateDirs](const QString& rawDir) {
        const QString trimmed = rawDir.trimmed();
        if (trimmed.isEmpty())
            return;
        const QDir dir(QDir::fromNativeSeparators(trimmed));
        const QString clean = QDir::cleanPath(dir.absolutePath());
        if (!candidateDirs.contains(clean, Qt::CaseInsensitive))
            candidateDirs.append(clean);
        QDir parent = dir;
        if (parent.cdUp())
        {
            const QString parentClean = QDir::cleanPath(parent.absolutePath());
            if (!candidateDirs.contains(parentClean, Qt::CaseInsensitive))
                candidateDirs.append(parentClean);
        }
    };

    if (!sourceDataDir.trimmed().isEmpty())
        addDirAndParent(sourceDataDir);
    if (!pluginPath.trimmed().isEmpty())
        addDirAndParent(QFileInfo(QDir::fromNativeSeparators(pluginPath.trimmed())).absolutePath());

    for (const QString& dir : candidateDirs)
    {
        const QString manifest = GameProject::defaultManifestPath(dir);
        if (!manifest.isEmpty() && QFileInfo::exists(manifest) && QFileInfo(manifest).isFile())
            return manifest;
    }
    return QString();
}

QString deriveDefaultProjectDirForSave(const QString& pluginPath, const QString& sourceDataDir)
{
    QString baseDir = sourceDataDir.trimmed();
    if (baseDir.isEmpty() && !pluginPath.trimmed().isEmpty())
        baseDir = QFileInfo(QDir::fromNativeSeparators(pluginPath.trimmed())).absolutePath();
    if (baseDir.isEmpty())
        return QString();

    QDir dir(QDir::fromNativeSeparators(baseDir));
    if (dir.dirName().compare(QStringLiteral("Data"), Qt::CaseInsensitive) == 0 && dir.cdUp())
        return QDir::cleanPath(dir.absolutePath());
    return QDir::cleanPath(dir.absolutePath());
}

QString resolveRelativePathIfExists(const QString& rawPath, const QStringList& baseDirs)
{
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty())
        return QString();
    const QString cleanRaw = QDir::fromNativeSeparators(trimmed);
    const QFileInfo fi(cleanRaw);
    if (fi.isAbsolute())
        return QDir::cleanPath(cleanRaw);

    for (const QString& baseDir : baseDirs)
    {
        if (baseDir.trimmed().isEmpty())
            continue;
        const QString candidate = QDir::cleanPath(QDir(baseDir).filePath(cleanRaw));
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    if (!baseDirs.isEmpty() && !baseDirs.first().trimmed().isEmpty())
        return QDir::cleanPath(QDir(baseDirs.first()).filePath(cleanRaw));
    return QDir::cleanPath(cleanRaw);
}

QString toProjectRelativeIfInside(const QString& baseDir, const QString& absPath)
{
    const QString cleanPath = QDir::cleanPath(QDir::fromNativeSeparators(absPath.trimmed()));
    if (cleanPath.isEmpty() || baseDir.trimmed().isEmpty())
        return cleanPath;

    QString cleanBase = QDir::cleanPath(QDir(baseDir).absolutePath());
    QString cleanCand = QDir::cleanPath(QFileInfo(cleanPath).absoluteFilePath());
#ifdef Q_OS_WIN
    const bool inside = cleanCand.toLower().startsWith(
        (cleanBase.endsWith(QLatin1Char('/')) ? cleanBase : cleanBase + QLatin1Char('/')).toLower());
#else
    const bool inside = cleanCand.startsWith(
        cleanBase.endsWith(QLatin1Char('/')) ? cleanBase : cleanBase + QLatin1Char('/'));
#endif
    if (inside)
        return QDir(cleanBase).relativeFilePath(cleanCand);
    return cleanPath;
}

} // namespace

// ============================================================================
// GameExporterDialog
// ============================================================================

GameExporterDialog::GameExporterDialog(QWidget* parent)
    : GameExporterDialog(QString(), QString(), nullptr, QString(), parent)
{
}

GameExporterDialog::GameExporterDialog(const QString& pluginPath,
                                       const QString& sourceDataDir,
                                       Data* loadedData,
                                       const QString& initialStartCell,
                                       QWidget* parent)
    : QDialog(parent)
    , mLoadedData(loadedData)
{
    mInitializing = true;
    setupUi();

    if (!pluginPath.isEmpty())
        setPluginPath(pluginPath);
    if (!sourceDataDir.isEmpty())
        setSourceDataDir(sourceDataDir);
    if (mLoadedData)
        populateCellsFromData();
    if (!initialStartCell.isEmpty())
        setStartCell(initialStartCell);

    mInitializing = false;

    tryLoadProjectManifest();
    refreshModPluginsStatus();
    refreshOwnershipStatus();
    updateActionButtons();
}

void GameExporterDialog::setupUi()
{
    setWindowTitle(tr("Build Standalone Game Executable (.exe)"));
    resize(700, 760);

    auto* mainLayout = new QVBoxLayout(this);

    // Ownership status banner
    mOwnershipBadge = new QLabel(this);
    mOwnershipBadge->setObjectName(QStringLiteral("ownershipBadge"));
    mOwnershipBadge->setWordWrap(true);
    mOwnershipBadge->setMargin(8);
    mainLayout->addWidget(mOwnershipBadge);

    // Source & Output group
    auto* pathsGroup = new QGroupBox(tr("Plugin & Export Paths"), this);
    auto* pathsForm = new QFormLayout(pathsGroup);

    auto* pluginRow = new QHBoxLayout();
    mPluginEdit = new QLineEdit(this);
    mPluginEdit->setObjectName(QStringLiteral("pluginPathEdit"));
    mPluginEdit->setPlaceholderText(tr("Select an .esm, .esp, or .esl plugin..."));
    auto* browsePluginBtn = new QPushButton(tr("Browse..."), this);
    pluginRow->addWidget(mPluginEdit, 1);
    pluginRow->addWidget(browsePluginBtn);
    pathsForm->addRow(tr("Plugin File:"), pluginRow);

    auto* dataRow = new QHBoxLayout();
    mSourceDataEdit = new QLineEdit(this);
    mSourceDataEdit->setObjectName(QStringLiteral("sourceDataDirEdit"));
    mSourceDataEdit->setPlaceholderText(tr("Source Data directory (loose meshes/textures/sounds)"));
    auto* browseDataBtn = new QPushButton(tr("Browse..."), this);
    dataRow->addWidget(mSourceDataEdit, 1);
    dataRow->addWidget(browseDataBtn);
    pathsForm->addRow(tr("Source Data Dir:"), dataRow);

    auto* outRow = new QHBoxLayout();
    mOutputDirEdit = new QLineEdit(this);
    mOutputDirEdit->setObjectName(QStringLiteral("outputDirEdit"));
    mOutputDirEdit->setText(defaultExportOutputDir(QStringLiteral("openck_game")));
    auto* browseOutBtn = new QPushButton(tr("Browse..."), this);
    outRow->addWidget(mOutputDirEdit, 1);
    outRow->addWidget(browseOutBtn);
    pathsForm->addRow(tr("Output Folder:"), outRow);

    mainLayout->addWidget(pathsGroup);

    // Metadata & Game Configuration group
    auto* metaGroup = new QGroupBox(tr("Game Configuration"), this);
    auto* metaForm = new QFormLayout(metaGroup);

    mTitleEdit = new QLineEdit(this);
    mTitleEdit->setObjectName(QStringLiteral("gameTitleEdit"));
    mTitleEdit->setPlaceholderText(tr("My Standalone Game"));
    metaForm->addRow(tr("Game Title:"), mTitleEdit);

    mSlugEdit = new QLineEdit(this);
    mSlugEdit->setObjectName(QStringLiteral("gameSlugEdit"));
    mSlugEdit->setPlaceholderText(tr("Used for <slug>.exe and <slug>_portable.zip"));
    metaForm->addRow(tr("Executable Slug:"), mSlugEdit);

    mAuthorEdit = new QLineEdit(QStringLiteral("OpenCK Creator"), this);
    mAuthorEdit->setObjectName(QStringLiteral("authorEdit"));
    metaForm->addRow(tr("Author:"), mAuthorEdit);

    mVersionEdit = new QLineEdit(QStringLiteral("1.0.0"), this);
    mVersionEdit->setObjectName(QStringLiteral("versionEdit"));
    metaForm->addRow(tr("Version:"), mVersionEdit);

    mSchemaCombo = new QComboBox(this);
    mSchemaCombo->setObjectName(QStringLiteral("schemaCombo"));
    mSchemaCombo->addItems(GameTemplate::supportedSchemaNames());
    mSchemaCombo->setCurrentIndex(2); // Skyrim default
    metaForm->addRow(tr("Game Schema:"), mSchemaCombo);

    mGenreCombo = new QComboBox(this);
    mGenreCombo->setObjectName(QStringLiteral("genreCombo"));
    mGenreCombo->addItem(tr("RPG"), QStringLiteral("rpg"));
    mGenreCombo->addItem(tr("Shooter"), QStringLiteral("shooter"));
    mGenreCombo->addItem(tr("Hybrid"), QStringLiteral("hybrid"));
    mGenreCombo->setCurrentIndex(0);
    metaForm->addRow(tr("Genre:"), mGenreCombo);

    mStartCellCombo = new QComboBox(this);
    mStartCellCombo->setObjectName(QStringLiteral("startCellCombo"));
    mStartCellCombo->setEditable(true);
    mStartCellCombo->setInsertPolicy(QComboBox::NoInsert);
    metaForm->addRow(tr("Start Cell:"), mStartCellCombo);

    auto* iconRow = new QHBoxLayout();
    mIconEdit = new QLineEdit(this);
    mIconEdit->setObjectName(QStringLiteral("iconPathEdit"));
    mIconEdit->setPlaceholderText(tr("Optional custom icon (.ico or .png)"));
    auto* browseIconBtn = new QPushButton(tr("Browse..."), this);
    iconRow->addWidget(mIconEdit, 1);
    iconRow->addWidget(browseIconBtn);
    metaForm->addRow(tr("Custom Icon:"), iconRow);

    auto* splashRow = new QHBoxLayout();
    mSplashEdit = new QLineEdit(this);
    mSplashEdit->setObjectName(QStringLiteral("splashPathEdit"));
    mSplashEdit->setPlaceholderText(tr("Optional splash image (.png or .jpg)"));
    auto* browseSplashBtn = new QPushButton(tr("Browse..."), this);
    splashRow->addWidget(mSplashEdit, 1);
    splashRow->addWidget(browseSplashBtn);
    metaForm->addRow(tr("Splash Image:"), splashRow);

    auto* optRow = new QHBoxLayout();
    mBundleAssetsCheck = new QCheckBox(tr("Bundle loose non-retail assets"), this);
    mBundleAssetsCheck->setObjectName(QStringLiteral("bundleAssetsCheck"));
    mBundleAssetsCheck->setChecked(true);
    mPortableZipCheck = new QCheckBox(tr("Create portable .zip package"), this);
    mPortableZipCheck->setObjectName(QStringLiteral("portableZipCheck"));
    optRow->addWidget(mBundleAssetsCheck);
    optRow->addWidget(mPortableZipCheck);
    optRow->addStretch();
    metaForm->addRow(tr("Packaging:"), optRow);

    mainLayout->addWidget(metaGroup);

    // Creator Add-on Mods (Optional) section
    auto* modsGroup = new QGroupBox(tr("Creator Add-on Mods (Optional)"), this);
    auto* modsLayout = new QHBoxLayout(modsGroup);
    mModPluginsList = new QListWidget(this);
    mModPluginsList->setObjectName(QStringLiteral("modPluginsList"));
    mModPluginsList->setMinimumHeight(68);
    mModPluginsList->setMaximumHeight(110);
    mModPluginsList->setAlternatingRowColors(true);
    modsLayout->addWidget(mModPluginsList, 1);

    auto* modBtnCol = new QVBoxLayout();
    modBtnCol->setSpacing(4);
    mAddModBtn = new QPushButton(tr("Add Mod..."), this);
    mAddModBtn->setObjectName(QStringLiteral("addModButton"));
    mRemoveModBtn = new QPushButton(tr("Remove"), this);
    mRemoveModBtn->setObjectName(QStringLiteral("removeModButton"));
    mMoveModUpBtn = new QPushButton(tr("Up"), this);
    mMoveModUpBtn->setObjectName(QStringLiteral("moveModUpButton"));
    mMoveModDownBtn = new QPushButton(tr("Down"), this);
    mMoveModDownBtn->setObjectName(QStringLiteral("moveModDownButton"));
    modBtnCol->addWidget(mAddModBtn);
    modBtnCol->addWidget(mRemoveModBtn);
    modBtnCol->addWidget(mMoveModUpBtn);
    modBtnCol->addWidget(mMoveModDownBtn);
    modBtnCol->addStretch();
    modsLayout->addLayout(modBtnCol);
    mainLayout->addWidget(modsGroup);

    auto* manifestRow = new QHBoxLayout();
    mProjectManifestLabel = new QLabel(tr("Project Manifest: No project.json detected."), this);
    mProjectManifestLabel->setObjectName(QStringLiteral("projectManifestLabel"));
    mProjectManifestLabel->setWordWrap(true);
    mProjectManifestLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: #8b949e; font-size: 11px; padding: 1px 4px; }"));
    mSaveProjectCheck = new QCheckBox(tr("Save settings to project.json on Export"), this);
    mSaveProjectCheck->setObjectName(QStringLiteral("saveProjectCheck"));
    mSaveProjectCheck->setChecked(false);
    manifestRow->addWidget(mProjectManifestLabel, 1);
    manifestRow->addWidget(mSaveProjectCheck);
    mainLayout->addLayout(manifestRow);

    mScriptingRuntimeLabel = new QLabel(
        tr("Scripting Runtime: ObScript::VM is live for runtime scripts and dialogue conditions; "
           "Papyrus::VM handles core Papyrus scripts."),
        this);
    mScriptingRuntimeLabel->setObjectName(QStringLiteral("scriptingRuntimeLabel"));
    mScriptingRuntimeLabel->setWordWrap(true);
    mScriptingRuntimeLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: #8b949e; font-size: 11px; padding: 2px 4px; }"));
    mainLayout->addWidget(mScriptingRuntimeLabel);

    // Audit & Output Log
    mAuditSummaryLabel = new QLabel(tr("Ready to export."), this);
    mAuditSummaryLabel->setObjectName(QStringLiteral("auditSummaryLabel"));
    mAuditSummaryLabel->setWordWrap(true);
    mainLayout->addWidget(mAuditSummaryLabel);

    mProgressBar = new QProgressBar(this);
    mProgressBar->setObjectName(QStringLiteral("exportProgressBar"));
    mProgressBar->setRange(0, 100);
    mProgressBar->setValue(0);
    mainLayout->addWidget(mProgressBar);

    mLogEdit = new QPlainTextEdit(this);
    mLogEdit->setObjectName(QStringLiteral("exportLogEdit"));
    mLogEdit->setReadOnly(true);
    mainLayout->addWidget(mLogEdit, 1);

    // Action buttons
    auto* btnRow = new QHBoxLayout();
    mExportBtn = new QPushButton(tr("Export Game .exe"), this);
    mExportBtn->setObjectName(QStringLiteral("exportButton"));
    mExportBtn->setDefault(true);

    mSaveProjectBtn = new QPushButton(tr("Save Settings to project.json"), this);
    mSaveProjectBtn->setObjectName(QStringLiteral("saveProjectButton"));

    mOpenFolderBtn = new QPushButton(tr("Open Output Folder"), this);
    mOpenFolderBtn->setObjectName(QStringLiteral("openFolderButton"));
    mOpenFolderBtn->setEnabled(false);

    mLaunchBtn = new QPushButton(tr("Launch Exported .exe"), this);
    mLaunchBtn->setObjectName(QStringLiteral("launchExeButton"));
    mLaunchBtn->setEnabled(false);

    mCloseBtn = new QPushButton(tr("Close"), this);

    btnRow->addWidget(mExportBtn);
    btnRow->addWidget(mSaveProjectBtn);
    btnRow->addWidget(mOpenFolderBtn);
    btnRow->addWidget(mLaunchBtn);
    btnRow->addStretch();
    btnRow->addWidget(mCloseBtn);
    mainLayout->addLayout(btnRow);

    connect(browsePluginBtn, &QPushButton::clicked, this, &GameExporterDialog::browsePlugin);
    connect(browseDataBtn, &QPushButton::clicked, this, &GameExporterDialog::browseSourceDataDir);
    connect(browseOutBtn, &QPushButton::clicked, this, &GameExporterDialog::browseOutputDir);
    connect(browseIconBtn, &QPushButton::clicked, this, &GameExporterDialog::browseIcon);
    connect(browseSplashBtn, &QPushButton::clicked, this, &GameExporterDialog::browseSplash);
    connect(mPluginEdit, &QLineEdit::textChanged, this, &GameExporterDialog::refreshOwnershipStatus);
    connect(mTitleEdit, &QLineEdit::textChanged, this, &GameExporterDialog::onTitleChanged);
    connect(mSlugEdit, &QLineEdit::textEdited, this, &GameExporterDialog::onSlugEdited);
    connect(mAddModBtn, &QPushButton::clicked, this, &GameExporterDialog::addModPlugin);
    connect(mRemoveModBtn, &QPushButton::clicked, this, &GameExporterDialog::removeSelectedModPlugin);
    connect(mMoveModUpBtn, &QPushButton::clicked, this, &GameExporterDialog::moveModPluginUp);
    connect(mMoveModDownBtn, &QPushButton::clicked, this, &GameExporterDialog::moveModPluginDown);
    connect(mModPluginsList, &QListWidget::currentRowChanged, this, &GameExporterDialog::updateModButtons);
    connect(mSaveProjectBtn, &QPushButton::clicked, this, &GameExporterDialog::saveSettingsToProject);
    connect(mExportBtn, &QPushButton::clicked, this, &GameExporterDialog::runExport);
    connect(mOpenFolderBtn, &QPushButton::clicked, this, &GameExporterDialog::openOutputFolder);
    connect(mLaunchBtn, &QPushButton::clicked, this, &GameExporterDialog::launchExportedGame);
    connect(mCloseBtn, &QPushButton::clicked, this, &QDialog::accept);
    updateModButtons();
}

void GameExporterDialog::setPluginPath(const QString& pluginPath)
{
    mPluginEdit->setText(QDir::toNativeSeparators(pluginPath));
    const QFileInfo fi(pluginPath);
    if (mSourceDataEdit->text().trimmed().isEmpty() && fi.exists())
        mSourceDataEdit->setText(QDir::toNativeSeparators(fi.absolutePath()));

    if (mTitleEdit->text().trimmed().isEmpty() && !fi.completeBaseName().isEmpty())
    {
        mTitleEdit->setText(fi.completeBaseName());
        if (!mSlugManuallyEdited)
        {
            const QString slug = GameExporter::slugify(fi.completeBaseName());
            mSlugEdit->setText(slug);
            mOutputDirEdit->setText(QDir::toNativeSeparators(defaultExportOutputDir(slug)));
        }
    }
    if (!mInitializing)
    {
        tryLoadProjectManifest();
        refreshOwnershipStatus();
    }
}

void GameExporterDialog::setSourceDataDir(const QString& dataDir)
{
    mSourceDataEdit->setText(QDir::toNativeSeparators(dataDir));
    if (!mInitializing)
    {
        tryLoadProjectManifest();
        refreshOwnershipStatus();
    }
}

void GameExporterDialog::setLoadedData(Data* data)
{
    mLoadedData = data;
    populateCellsFromData();
}

void GameExporterDialog::setStartCell(const QString& cellEditorId)
{
    if (cellEditorId.isEmpty())
        return;
    const int idx = mStartCellCombo->findText(cellEditorId, Qt::MatchFixedString);
    if (idx >= 0)
        mStartCellCombo->setCurrentIndex(idx);
    else
        mStartCellCombo->setCurrentText(cellEditorId);
}

void GameExporterDialog::populateCellsFromData()
{
    const QString prevText = mStartCellCombo->currentText();
    mStartCellCombo->clear();
    if (!mLoadedData)
        return;

    if (mLoadedData->currentGame() == GameFormat::Game::Morrowind)
    {
        if (const auto* cells = mLoadedData->tes3CollectionFor(NAME('CELL')))
        {
            for (int i = 0; i < cells->size(); ++i)
            {
                const QString edid = cells->getRecord(i).get().editorId;
                if (!edid.isEmpty())
                    mStartCellCombo->addItem(edid);
            }
        }
    }
    else
    {
        const auto& cells = mLoadedData->getCellCollection();
        for (int i = 0; i < cells.size(); ++i)
        {
            const QString edid = cells.getRecord(i).get().editorId;
            if (!edid.isEmpty())
                mStartCellCombo->addItem(edid);
        }
    }

    if (!prevText.isEmpty())
        setStartCell(prevText);
}

void GameExporterDialog::browsePlugin()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Select Plugin File"),
        mSourceDataEdit->text().trimmed(),
        tr("Plugin Files (*.esm *.esp *.esl);;All Files (*)"));
    if (!path.isEmpty())
        setPluginPath(path);
}

void GameExporterDialog::browseSourceDataDir()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this,
        tr("Select Source Data Directory"),
        mSourceDataEdit->text().trimmed());
    if (!dir.isEmpty())
        setSourceDataDir(dir);
}

void GameExporterDialog::browseOutputDir()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this,
        tr("Select Export Output Directory"),
        mOutputDirEdit->text().trimmed());
    if (!dir.isEmpty())
        mOutputDirEdit->setText(QDir::toNativeSeparators(dir));
}

void GameExporterDialog::browseIcon()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Select Custom Game Icon"),
        mIconEdit->text().trimmed(),
        tr("Image Files (*.ico *.png);;All Files (*)"));
    if (!path.isEmpty())
        mIconEdit->setText(QDir::toNativeSeparators(path));
}

void GameExporterDialog::browseSplash()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Select Splash Image"),
        mSplashEdit->text().trimmed(),
        tr("Image Files (*.png *.jpg *.jpeg);;All Files (*)"));
    if (!path.isEmpty())
        mSplashEdit->setText(QDir::toNativeSeparators(path));
}

void GameExporterDialog::onTitleChanged(const QString& title)
{
    if (!mSlugManuallyEdited)
    {
        const QString slug = GameExporter::slugify(title);
        mSlugEdit->setText(slug);
    }
}

void GameExporterDialog::onSlugEdited()
{
    mSlugManuallyEdited = !mSlugEdit->text().trimmed().isEmpty();
}

void GameExporterDialog::addModPlugin()
{
    const QString initialDir = mSourceDataEdit->text().trimmed();
    const QStringList paths = QFileDialog::getOpenFileNames(
        this,
        tr("Select Creator Add-on Mod Plugin(s)"),
        initialDir,
        tr("Plugin Files (*.esp *.esm);;All Files (*)"));
    if (paths.isEmpty())
        return;

    for (const QString& path : paths)
        addModPluginEntry(path);

    refreshModPluginsStatus();
    refreshOwnershipStatus();
}

void GameExporterDialog::removeSelectedModPlugin()
{
    const int row = mModPluginsList->currentRow();
    if (row < 0)
        return;
    delete mModPluginsList->takeItem(row);
    refreshModPluginsStatus();
    refreshOwnershipStatus();
}

void GameExporterDialog::moveModPluginUp()
{
    const int row = mModPluginsList->currentRow();
    if (row <= 0)
        return;
    QListWidgetItem* item = mModPluginsList->takeItem(row);
    mModPluginsList->insertItem(row - 1, item);
    mModPluginsList->setCurrentRow(row - 1);
    updateModButtons();
}

void GameExporterDialog::moveModPluginDown()
{
    const int row = mModPluginsList->currentRow();
    if (row < 0 || row >= mModPluginsList->count() - 1)
        return;
    QListWidgetItem* item = mModPluginsList->takeItem(row);
    mModPluginsList->insertItem(row + 1, item);
    mModPluginsList->setCurrentRow(row + 1);
    updateModButtons();
}

void GameExporterDialog::updateModButtons()
{
    const int row = mModPluginsList->currentRow();
    const int count = mModPluginsList->count();
    mRemoveModBtn->setEnabled(row >= 0);
    mMoveModUpBtn->setEnabled(row > 0);
    mMoveModDownBtn->setEnabled(row >= 0 && row < count - 1);
}

void GameExporterDialog::setModPlugins(const QStringList& modPaths)
{
    mModPluginsList->clear();
    for (const QString& path : modPaths)
        addModPluginEntry(path);
    refreshModPluginsStatus();
}

QStringList GameExporterDialog::modPluginPaths() const
{
    QStringList out;
    out.reserve(mModPluginsList->count());
    for (int i = 0; i < mModPluginsList->count(); ++i)
    {
        const QString p = mModPluginsList->item(i)->data(Qt::UserRole).toString().trimmed();
        if (!p.isEmpty())
            out.append(p);
    }
    return out;
}

void GameExporterDialog::addModPluginEntry(const QString& modPath)
{
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(modPath.trimmed()));
    if (clean.isEmpty())
        return;

    const QString key = normalizedPathKey(clean);
    for (int i = 0; i < mModPluginsList->count(); ++i)
    {
        if (normalizedPathKey(mModPluginsList->item(i)->data(Qt::UserRole).toString()) == key)
            return;
    }

    auto* item = new QListWidgetItem(mModPluginsList);
    item->setData(Qt::UserRole, clean);
    updateModPluginItemStatus(item);
}

bool GameExporterDialog::updateModPluginItemStatus(QListWidgetItem* item)
{
    if (!item)
        return false;

    const QString modPath = item->data(Qt::UserRole).toString().trimmed();
    const QFileInfo fi(modPath);
    const QString fileName = fi.fileName().isEmpty() ? modPath : fi.fileName();
    const QString ext = fi.suffix().toLower();
    const QString nativePath = QDir::toNativeSeparators(modPath);

    const bool isReservedRetail =
        GameExporter::isBlockedRetailPackageFile(fileName)
        || (!fi.symLinkTarget().isEmpty()
            && GameExporter::isBlockedRetailPackageFile(QFileInfo(fi.symLinkTarget()).fileName()))
        || (!fi.canonicalFilePath().isEmpty()
            && GameExporter::isBlockedRetailPackageFile(QFileInfo(fi.canonicalFilePath()).fileName()));

    if (!fi.exists() || !fi.isFile())
    {
        if (isReservedRetail)
        {
            item->setText(tr("[Blocked - Reserved Retail] %1").arg(fileName));
            item->setForeground(QColor(QStringLiteral("#ffa198")));
            item->setBackground(QColor(QStringLiteral("#3d181a")));
            item->setToolTip(tr("Blocked: '%1' is a reserved retail master and cannot be bundled.\nPath: %2")
                                 .arg(fileName, nativePath));
            return false;
        }
        item->setText(tr("[Missing] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#d29922")));
        item->setBackground(QBrush());
        item->setToolTip(tr("Mod plugin file not found; exporter will skip it with a warning.\nPath: %1")
                             .arg(nativePath));
        return false;
    }

    if (ext != QLatin1String("esp") && ext != QLatin1String("esm"))
    {
        item->setText(tr("[Unsupported] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#d29922")));
        item->setBackground(QBrush());
        item->setToolTip(tr("Unsupported extension '.%1' (expected .esp or .esm); exporter will skip it.\nPath: %2")
                             .arg(ext, nativePath));
        return false;
    }

    const GameOwnershipGuard::OwnershipCheckResult check =
        GameOwnershipGuard::verifyExecutionAllowed(modPath);

    if (!check.allowed)
    {
        item->setText(tr("[Blocked - Unowned] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#ffa198")));
        item->setBackground(QColor(QStringLiteral("#3d181a")));
        item->setToolTip(tr("Blocked by Ownership Guard: %1\nPath: %2")
                             .arg(check.reason, nativePath));
        return true;
    }

    if (isReservedRetail)
    {
        item->setText(tr("[Blocked - Reserved Retail] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#ffa198")));
        item->setBackground(QColor(QStringLiteral("#3d181a")));
        item->setToolTip(tr("Reserved retail master '%1' (%2) will NOT be bundled as an add-on mod.\nPath: %3")
                             .arg(fileName, check.verificationSource, nativePath));
        return false;
    }

    if (check.requirement == GameOwnershipGuard::OwnershipRequirement::OriginalStandalone)
    {
        item->setText(tr("[OK - Standalone] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#7ee787")));
        item->setBackground(QBrush());
        item->setToolTip(tr("Original standalone add-on mod (zero retail masters).\nPath: %1")
                             .arg(nativePath));
    }
    else
    {
        item->setText(tr("[OK - Retail Licensed] %1").arg(fileName));
        item->setForeground(QColor(QStringLiteral("#79c0ff")));
        item->setBackground(QBrush());
        item->setToolTip(tr("Requires licensed retail master '%1' (verified via %2).\nPath: %3")
                             .arg(check.matchedRetailMaster, check.verificationSource, nativePath));
    }
    return false;
}

void GameExporterDialog::refreshModPluginsStatus()
{
    bool anyBlocked = false;
    for (int i = 0; i < mModPluginsList->count(); ++i)
    {
        if (updateModPluginItemStatus(mModPluginsList->item(i)))
            anyBlocked = true;
    }
    mHasBlockedModPlugin = anyBlocked;
    updateModButtons();
}

void GameExporterDialog::tryLoadProjectManifest()
{
    const QString manifestPath = findProjectManifestPath(
        mPluginEdit->text().trimmed(),
        mSourceDataEdit->text().trimmed());

    if (manifestPath.isEmpty())
    {
        if (mProjectJsonPath.isEmpty())
        {
            mProjectManifestLabel->setText(tr("Project Manifest: No project.json detected."));
            mSaveProjectCheck->setChecked(false);
        }
        return;
    }

    if (normalizedPathKey(manifestPath) == normalizedPathKey(mProjectJsonPath))
        return;

    GameProject proj;
    QString err;
    if (!GameProject::loadFromFile(manifestPath, &proj, &err))
    {
        mProjectManifestLabel->setText(
            tr("Project Manifest: Failed to load '%1' (%2).")
                .arg(QDir::toNativeSeparators(manifestPath), err));
        return;
    }

    mProjectJsonPath = manifestPath;
    const QString projectDir = QFileInfo(manifestPath).absolutePath();
    QString effectiveDataDir = QDir::fromNativeSeparators(mSourceDataEdit->text().trimmed());
    if (effectiveDataDir.isEmpty() && !proj.workspaceDataDir.trimmed().isEmpty())
        effectiveDataDir = QDir::cleanPath(QDir::fromNativeSeparators(proj.workspaceDataDir.trimmed()));
    else if (effectiveDataDir.isEmpty())
        effectiveDataDir = QFileInfo(QDir::fromNativeSeparators(mPluginEdit->text().trimmed())).absolutePath();

    const QStringList resolveBases = { effectiveDataDir, projectDir };

    {
        const QSignalBlocker bPlugin(mPluginEdit);
        if (mPluginEdit->text().trimmed().isEmpty() && !proj.pluginFileName.trimmed().isEmpty())
        {
            const QString resolvedPlugin = resolveRelativePathIfExists(proj.pluginFileName, resolveBases);
            mPluginEdit->setText(QDir::toNativeSeparators(resolvedPlugin));
        }
    }
    if (mSourceDataEdit->text().trimmed().isEmpty() && !proj.workspaceDataDir.trimmed().isEmpty())
        mSourceDataEdit->setText(QDir::toNativeSeparators(proj.workspaceDataDir.trimmed()));

    {
        const QSignalBlocker bTitle(mTitleEdit);
        if (!proj.title.trimmed().isEmpty())
            mTitleEdit->setText(proj.title.trimmed());
    }

    if (!proj.slug.trimmed().isEmpty())
    {
        mSlugEdit->setText(proj.slug.trimmed());
        mSlugManuallyEdited = true;
    }
    else if (!proj.title.trimmed().isEmpty())
    {
        mSlugEdit->setText(GameExporter::slugify(proj.title.trimmed()));
        mSlugManuallyEdited = false;
    }

    if (!proj.author.trimmed().isEmpty())
        mAuthorEdit->setText(proj.author.trimmed());
    if (!proj.version.trimmed().isEmpty())
        mVersionEdit->setText(proj.version.trimmed());
    if (proj.schemaFormat != GameFormat::Game::Unknown)
        mSchemaCombo->setCurrentIndex(schemaComboIndexForFormat(proj.schemaFormat));

    const int genreIdx = mGenreCombo->findData(proj.genre.trimmed().toLower());
    if (genreIdx >= 0)
        mGenreCombo->setCurrentIndex(genreIdx);

    if (!proj.startCell.trimmed().isEmpty())
        setStartCell(proj.startCell.trimmed());

    if (!proj.exportOutputDir.trimmed().isEmpty())
        mOutputDirEdit->setText(QDir::toNativeSeparators(proj.exportOutputDir.trimmed()));

    if (!proj.customIconPath.trimmed().isEmpty())
    {
        const QString iconResolved = resolveRelativePathIfExists(proj.customIconPath, resolveBases);
        mIconEdit->setText(QDir::toNativeSeparators(iconResolved));
    }
    if (!proj.customSplashPath.trimmed().isEmpty())
    {
        const QString splashResolved = resolveRelativePathIfExists(proj.customSplashPath, resolveBases);
        mSplashEdit->setText(QDir::toNativeSeparators(splashResolved));
    }

    QStringList resolvedMods;
    for (const QString& mod : proj.modPlugins)
    {
        if (!mod.trimmed().isEmpty())
            resolvedMods.append(resolveRelativePathIfExists(mod, resolveBases));
    }
    setModPlugins(resolvedMods);

    mSaveProjectCheck->setChecked(true);
    mProjectManifestLabel->setText(
        tr("Project Manifest: Synced with %1").arg(QDir::toNativeSeparators(manifestPath)));
}

void GameExporterDialog::saveSettingsToProject()
{
    saveSettingsToProjectInternal(/*interactive=*/true);
}

bool GameExporterDialog::saveSettingsToProjectInternal(bool interactive)
{
    const QString pluginPath = QDir::fromNativeSeparators(mPluginEdit->text().trimmed());
    const QString sourceDataDir = QDir::fromNativeSeparators(mSourceDataEdit->text().trimmed());

    QString manifestPath = mProjectJsonPath;
    if (manifestPath.isEmpty())
        manifestPath = findProjectManifestPath(pluginPath, sourceDataDir);
    if (manifestPath.isEmpty())
    {
        const QString projectDir = deriveDefaultProjectDirForSave(pluginPath, sourceDataDir);
        if (projectDir.isEmpty())
        {
            if (interactive)
            {
                QMessageBox::warning(this, tr("Save Project Settings"),
                                     tr("Select a plugin or source Data directory before saving project.json."));
            }
            return false;
        }
        manifestPath = GameProject::defaultManifestPath(projectDir);
    }

    GameProject proj;
    if (QFileInfo::exists(manifestPath))
        GameProject::loadFromFile(manifestPath, &proj);

    proj.title = mTitleEdit->text().trimmed();
    proj.slug = mSlugEdit->text().trimmed();
    proj.author = mAuthorEdit->text().trimmed();
    proj.version = mVersionEdit->text().trimmed().isEmpty()
        ? QStringLiteral("1.0.0")
        : mVersionEdit->text().trimmed();
    proj.schemaFormat = GameTemplate::schemaFromIndex(mSchemaCombo->currentIndex());
    proj.schemaName = mSchemaCombo->currentText().trimmed();
    proj.genre = mGenreCombo->currentData().toString();

    if (!sourceDataDir.isEmpty())
        proj.workspaceDataDir = QDir::cleanPath(sourceDataDir);
    else if (proj.workspaceDataDir.isEmpty() && !pluginPath.isEmpty())
        proj.workspaceDataDir = QDir::cleanPath(QFileInfo(pluginPath).absolutePath());

    if (!pluginPath.isEmpty())
        proj.pluginFileName = toProjectRelativeIfInside(proj.workspaceDataDir, pluginPath);

    proj.startCell = mStartCellCombo->currentText().trimmed();
    proj.exportOutputDir = QDir::fromNativeSeparators(mOutputDirEdit->text().trimmed());
    proj.customIconPath = QDir::fromNativeSeparators(mIconEdit->text().trimmed());
    proj.customSplashPath = QDir::fromNativeSeparators(mSplashEdit->text().trimmed());

    QStringList savedMods;
    for (const QString& modPath : modPluginPaths())
        savedMods.append(toProjectRelativeIfInside(proj.workspaceDataDir, modPath));
    proj.modPlugins = savedMods;

    QString err;
    if (!proj.saveToFile(manifestPath, &err))
    {
        if (interactive)
        {
            QMessageBox::warning(this, tr("Save Project Settings Failed"),
                                 tr("Failed to save '%1': %2").arg(QDir::toNativeSeparators(manifestPath), err));
        }
        else if (mLogEdit)
        {
            mLogEdit->appendPlainText(tr("Warning: Failed to sync project.json: %1").arg(err));
        }
        return false;
    }

    mProjectJsonPath = manifestPath;
    mSaveProjectCheck->setChecked(true);
    mProjectManifestLabel->setText(
        tr("Project Manifest: Synced with %1").arg(QDir::toNativeSeparators(manifestPath)));
    if (interactive && mAuditSummaryLabel)
        mAuditSummaryLabel->setText(tr("Saved settings to %1").arg(QDir::toNativeSeparators(manifestPath)));
    if (mLogEdit)
        mLogEdit->appendPlainText(tr("Synced settings to project.json: %1").arg(QDir::toNativeSeparators(manifestPath)));
    return true;
}

void GameExporterDialog::refreshOwnershipStatus()
{
    const QString pluginPath = mPluginEdit->text().trimmed();
    if (pluginPath.isEmpty())
    {
        mOwnershipBadge->setText(tr("Ownership Status: Select a plugin (.esm/.esp/.esl) to inspect."));
        mOwnershipBadge->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #2b2f36; color: #d0d7de; border: 1px solid #444c56; border-radius: 4px; }"));
        mExportBtn->setEnabled(false);
        return;
    }

    const GameOwnershipGuard::PluginInspection inspection =
        GameOwnershipGuard::inspectPluginDependencies(pluginPath);
    if (inspection.readable && inspection.detectedFormat != GameFormat::Game::Unknown)
    {
        mSchemaCombo->setCurrentIndex(schemaComboIndexForFormat(inspection.detectedFormat));
    }

    const GameOwnershipGuard::OwnershipCheckResult check =
        GameOwnershipGuard::verifyExecutionAllowed(pluginPath);

    if (!check.allowed)
    {
        mOwnershipBadge->setText(tr("Blocked by Ownership Guard: %1").arg(check.reason));
        mOwnershipBadge->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #3d181a; color: #ffa198; border: 1px solid #f85149; border-radius: 4px; }"));
        mExportBtn->setEnabled(false);
        return;
    }

    if (mHasBlockedModPlugin)
    {
        mOwnershipBadge->setText(tr("Blocked by Ownership Guard: One or more add-on mod plugins require an unowned retail master. Remove blocked mods to export."));
        mOwnershipBadge->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #3d181a; color: #ffa198; border: 1px solid #f85149; border-radius: 4px; }"));
        mExportBtn->setEnabled(false);
        return;
    }

    if (check.requirement == GameOwnershipGuard::OwnershipRequirement::OriginalStandalone)
    {
        mOwnershipBadge->setText(tr("Standalone Original Game: Allowed on any PC (zero retail masters)."));
        mOwnershipBadge->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #163322; color: #7ee787; border: 1px solid #2ea043; border-radius: 4px; }"));
        mExportBtn->setEnabled(true);
    }
    else
    {
        mOwnershipBadge->setText(tr("Licensed Retail Dependency Verified (%1 via %2): Export allowed; retail archives/masters will NOT be bundled.")
                                     .arg(check.matchedRetailMaster, check.verificationSource));
        mOwnershipBadge->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #122d44; color: #79c0ff; border: 1px solid #388bfd; border-radius: 4px; }"));
        mExportBtn->setEnabled(true);
    }
}

void GameExporterDialog::runExport()
{
    GameExportOptions opts;
    opts.pluginPath = QDir::fromNativeSeparators(mPluginEdit->text().trimmed());
    opts.sourceDataDir = QDir::fromNativeSeparators(mSourceDataEdit->text().trimmed());
    opts.outputDir = QDir::fromNativeSeparators(mOutputDirEdit->text().trimmed());
    opts.gameTitle = mTitleEdit->text().trimmed();
    opts.gameSlug = mSlugEdit->text().trimmed();
    opts.author = mAuthorEdit->text().trimmed();
    opts.version = mVersionEdit->text().trimmed();
    opts.startCell = mStartCellCombo->currentText().trimmed();
    opts.schemaName = mSchemaCombo->currentText().trimmed();
    opts.genre = mGenreCombo->currentData().toString();
    opts.iconPath = QDir::fromNativeSeparators(mIconEdit->text().trimmed());
    opts.splashPath = QDir::fromNativeSeparators(mSplashEdit->text().trimmed());
    opts.modPlugins = modPluginPaths();
    opts.bundleAssets = mBundleAssetsCheck->isChecked();
    opts.createPortableZip = mPortableZipCheck->isChecked();

    mProgressBar->setValue(15);
    mLogEdit->clear();
    if (mSaveProjectCheck && mSaveProjectCheck->isChecked())
        saveSettingsToProjectInternal(/*interactive=*/false);
    mLogEdit->appendPlainText(tr("Running GameOwnershipGuard preflight check..."));

    mLastResult = GameExporter::exportGame(opts);

    if (!mLastResult.ok)
    {
        mProgressBar->setValue(0);
        mAuditSummaryLabel->setText(tr("Export failed: %1").arg(mLastResult.error));
        mLogEdit->appendPlainText(tr("ERROR: %1").arg(mLastResult.error));
        updateActionButtons();
        QMessageBox::critical(this, tr("Export Failed"), mLastResult.error);
        return;
    }

    mProgressBar->setValue(100);
    mAuditSummaryLabel->setText(
        tr("Export succeeded! Assets bundled: %1 | Retail files blocked: %2 | Missing loose assets: %3")
            .arg(mLastResult.assetsCopied)
            .arg(mLastResult.retailFilesBlocked)
            .arg(mLastResult.missingAssets.size()));

    mLogEdit->appendPlainText(tr("Executable: %1").arg(QDir::toNativeSeparators(mLastResult.exePath)));
    mLogEdit->appendPlainText(tr("Manifest:   %1").arg(QDir::toNativeSeparators(mLastResult.gameJsonPath)));
    if (!mLastResult.pluginDestPath.isEmpty())
        mLogEdit->appendPlainText(tr("Plugin:     %1").arg(QDir::toNativeSeparators(mLastResult.pluginDestPath)));
    if (!mLastResult.portableZipPath.isEmpty())
        mLogEdit->appendPlainText(tr("Zip Pack:   %1").arg(QDir::toNativeSeparators(mLastResult.portableZipPath)));

    if (!mLastResult.blockedFiles.isEmpty())
    {
        mLogEdit->appendPlainText(tr("Blocked retail files (%1): %2")
                                      .arg(mLastResult.retailFilesBlocked)
                                      .arg(mLastResult.blockedFiles.join(QStringLiteral(", "))));
    }
    if (!mLastResult.missingAssets.isEmpty())
    {
        mLogEdit->appendPlainText(tr("Missing loose assets (%1): %2")
                                      .arg(mLastResult.missingAssets.size())
                                      .arg(mLastResult.missingAssets.join(QStringLiteral(", "))));
    }
    for (const QString& warn : mLastResult.warnings)
        mLogEdit->appendPlainText(tr("Warning: %1").arg(warn));

    updateActionButtons();
}

void GameExporterDialog::updateActionButtons()
{
    const bool ok = mLastResult.ok;
    mOpenFolderBtn->setEnabled(ok && !mLastResult.outputDir.isEmpty());
    mLaunchBtn->setEnabled(ok && QFileInfo::exists(mLastResult.exePath));
}

void GameExporterDialog::openOutputFolder()
{
    if (!mLastResult.outputDir.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(mLastResult.outputDir));
}

void GameExporterDialog::launchExportedGame()
{
    if (mLastResult.exePath.isEmpty() || !QFileInfo::exists(mLastResult.exePath))
        return;

    if (!QProcess::startDetached(mLastResult.exePath, {}, mLastResult.outputDir))
    {
        QMessageBox::warning(this, tr("Launch Failed"),
                             tr("Unable to start '%1'.").arg(mLastResult.exePath));
    }
}

// ============================================================================
// NewGameTemplateDialog
// ============================================================================

NewGameTemplateDialog::NewGameTemplateDialog(QWidget* parent)
    : QDialog(parent)
{
    setupUi();
}

void NewGameTemplateDialog::setupUi()
{
    setWindowTitle(tr("New Starter Game Project"));
    resize(560, 360);

    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();

    mTitleEdit = new QLineEdit(QStringLiteral("Chronicles of the Sunforge"), this);
    mTitleEdit->setObjectName(QStringLiteral("templateTitleEdit"));
    form->addRow(tr("Game Title:"), mTitleEdit);

    mAuthorEdit = new QLineEdit(QStringLiteral("OpenCK Creator"), this);
    mAuthorEdit->setObjectName(QStringLiteral("templateAuthorEdit"));
    form->addRow(tr("Author:"), mAuthorEdit);

    mTemplateCombo = new QComboBox(this);
    mTemplateCombo->setObjectName(QStringLiteral("templateKindCombo"));
    mTemplateCombo->addItem(tr("Fantasy RPG Starter"), static_cast<int>(GameTemplateKind::FantasyRpgStarter));
    mTemplateCombo->addItem(tr("Sci-Fi Shooter Starter"), static_cast<int>(GameTemplateKind::SciFiShooterStarter));
    mTemplateCombo->addItem(tr("Blank Original"), static_cast<int>(GameTemplateKind::BlankOriginal));
    form->addRow(tr("Template Preset:"), mTemplateCombo);

    mSchemaCombo = new QComboBox(this);
    mSchemaCombo->setObjectName(QStringLiteral("templateSchemaCombo"));
    mSchemaCombo->addItem(tr("TES5 / Skyrim SE"), static_cast<int>(GameFormat::Game::Skyrim));
    mSchemaCombo->addItem(tr("TES3 / Morrowind"), static_cast<int>(GameFormat::Game::Morrowind));
    mSchemaCombo->setCurrentIndex(0); // TES5 / Skyrim SE default
    form->addRow(tr("Target Engine Format:"), mSchemaCombo);

    mGenreCombo = new QComboBox(this);
    mGenreCombo->setObjectName(QStringLiteral("templateGenreCombo"));
    mGenreCombo->addItem(tr("RPG"), QStringLiteral("rpg"));
    mGenreCombo->addItem(tr("Shooter"), QStringLiteral("shooter"));
    mGenreCombo->addItem(tr("Hybrid"), QStringLiteral("hybrid"));
    mGenreCombo->setCurrentIndex(0);
    form->addRow(tr("Genre:"), mGenreCombo);

    mPluginNameEdit = new QLineEdit(this);
    mPluginNameEdit->setObjectName(QStringLiteral("templatePluginNameEdit"));
    mPluginNameEdit->setPlaceholderText(tr("Derived from title (<slug>.esm)"));
    form->addRow(tr("Plugin File Name:"), mPluginNameEdit);

    auto* dirRow = new QHBoxLayout();
    mOutputDirEdit = new QLineEdit(this);
    mOutputDirEdit->setObjectName(QStringLiteral("templateOutputDirEdit"));
    mOutputDirEdit->setText(QDir::toNativeSeparators(
        defaultProjectDataDir(GameExporter::slugify(mTitleEdit->text()))));
    auto* browseBtn = new QPushButton(tr("Browse..."), this);
    dirRow->addWidget(mOutputDirEdit, 1);
    dirRow->addWidget(browseBtn);
    form->addRow(tr("Project Data Folder:"), dirRow);

    layout->addLayout(form);

    mSummaryLabel = new QLabel(
        tr("Creates an original standalone .esm (0 retail masters) with a real 3x3 exterior worldspace, "
           "seam-stitched LAND terrain, a painted road, scattered starter props, a linked interior cell, "
           "procedural .nif meshes, NPCs, weapons, quests, dialogue, and script logic."),
        this);
    mSummaryLabel->setWordWrap(true);
    layout->addWidget(mSummaryLabel);
    layout->addStretch();

    auto* btnRow = new QHBoxLayout();
    mCreateBtn = new QPushButton(tr("Create Starter Game"), this);
    mCreateBtn->setObjectName(QStringLiteral("createTemplateButton"));
    mCreateBtn->setDefault(true);
    mCancelBtn = new QPushButton(tr("Cancel"), this);
    btnRow->addStretch();
    btnRow->addWidget(mCreateBtn);
    btnRow->addWidget(mCancelBtn);
    layout->addLayout(btnRow);

    connect(browseBtn, &QPushButton::clicked, this, &NewGameTemplateDialog::browseOutputDir);
    connect(mTitleEdit, &QLineEdit::textChanged, this, &NewGameTemplateDialog::onTitleChanged);
    connect(mOutputDirEdit, &QLineEdit::textEdited, this, [this]() {
        mDirManuallyEdited = !mOutputDirEdit->text().trimmed().isEmpty();
    });
    connect(mCreateBtn, &QPushButton::clicked, this, &NewGameTemplateDialog::onCreateClicked);
    connect(mCancelBtn, &QPushButton::clicked, this, &QDialog::reject);
}

void NewGameTemplateDialog::browseOutputDir()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this,
        tr("Select Project Data Directory"),
        mOutputDirEdit->text().trimmed());
    if (!dir.isEmpty())
    {
        mDirManuallyEdited = true;
        mOutputDirEdit->setText(QDir::toNativeSeparators(dir));
    }
}

void NewGameTemplateDialog::onTitleChanged(const QString& title)
{
    if (!mDirManuallyEdited)
    {
        const QString slug = GameExporter::slugify(title);
        mOutputDirEdit->setText(QDir::toNativeSeparators(defaultProjectDataDir(slug)));
    }
}

GameTemplateConfig NewGameTemplateDialog::config() const
{
    GameTemplateConfig cfg;
    cfg.kind = static_cast<GameTemplateKind>(mTemplateCombo->currentData().toInt());
    cfg.schemaFormat = static_cast<GameFormat::Game>(mSchemaCombo->currentData().toInt());
    cfg.genre = mGenreCombo->currentData().toString();
    cfg.gameTitle = mTitleEdit->text().trimmed();
    cfg.author = mAuthorEdit->text().trimmed();
    cfg.esmFileName = mPluginNameEdit->text().trimmed();
    cfg.outputDataDir = QDir::fromNativeSeparators(mOutputDirEdit->text().trimmed());
    return cfg;
}

void NewGameTemplateDialog::onCreateClicked()
{
    const GameTemplateConfig cfg = config();
    if (cfg.gameTitle.isEmpty())
    {
        QMessageBox::warning(this, tr("Missing Title"), tr("Please enter a game title."));
        return;
    }
    if (cfg.outputDataDir.isEmpty())
    {
        QMessageBox::warning(this, tr("Missing Output Directory"), tr("Please choose a target Data directory."));
        return;
    }

    mResult = GameTemplate::createInDirectory(cfg);
    if (!mResult.ok)
    {
        QMessageBox::critical(this, tr("Template Creation Failed"), mResult.error);
        return;
    }

    accept();
}
