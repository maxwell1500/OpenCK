#include "preferencesdialog.hpp"

#include "../../model/tools/gitrepository.hpp"
#include "../../model/tools/blenderlauncher.hpp"

#include "logger.hpp"
#include "thememanager.hpp"
#include "filepaths.hpp"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QLabel>
#include <QFileDialog>
#include <QSettings>
#include <QCoreApplication>
#include <QMessageBox>
#include <QApplication>
#include <QSplitter>
#include <QInputDialog>
#include <QListWidgetItem>
#include <QHeaderView>

PreferencesDialog::PreferencesDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Preferences");
    setMinimumSize(720, 480);
    setupUI();
    loadSettings();
}

void PreferencesDialog::setupUI()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(8, 8, 8, 8);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    outer->addWidget(splitter, 1);

    mCategoryTree = new QTreeWidget();
    mCategoryTree->setHeaderHidden(true);
    mCategoryTree->setRootIsDecorated(false);
    mCategoryTree->setMinimumWidth(180);
    mCategoryTree->setMaximumWidth(260);
    splitter->addWidget(mCategoryTree);

    mPageStack = new QStackedWidget();
    splitter->addWidget(mPageStack);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({200, 520});

    struct CatEntry { const char* label; QWidget* (PreferencesDialog::*factory)(); };
    const CatEntry cats[] = {
        {"General",  &PreferencesDialog::createGeneralPage},
        {"Display",  &PreferencesDialog::createDisplayPage},
        {"Edit",     &PreferencesDialog::createEditPage},
        {"Sound",    &PreferencesDialog::createSoundPage},
        {"Archive",  &PreferencesDialog::createArchivePage},
        {"Papyrus",  &PreferencesDialog::createPapyrusPage},
        {"Blender",  &PreferencesDialog::createBlenderPage},
        {"LOD",      &PreferencesDialog::createLODPage},
        {"Network",  &PreferencesDialog::createNetworkPage},
    };

    for (const auto& c : cats)
    {
        auto* item = new QTreeWidgetItem();
        item->setText(0, c.label);
        mCategoryTree->addTopLevelItem(item);
        QWidget* page = (this->*c.factory)();
        mPageStack->addWidget(page);
    }

    mCategoryTree->setCurrentItem(mCategoryTree->topLevelItem(0));
    mCategoryTree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);

    connect(mCategoryTree, &QTreeWidget::currentItemChanged,
        this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
            if (!cur) return;
            int idx = mCategoryTree->indexOfTopLevelItem(cur);
            if (idx >= 0 && idx < mPageStack->count())
                mPageStack->setCurrentIndex(idx);
        });

    auto* buttonRow = new QHBoxLayout();
    buttonRow->addStretch();
    auto* saveBtn   = new QPushButton("Save");
    auto* cancelBtn = new QPushButton("Cancel");
    buttonRow->addWidget(saveBtn);
    buttonRow->addWidget(cancelBtn);
    outer->addLayout(buttonRow);

    connect(saveBtn,   &QPushButton::clicked, this, &PreferencesDialog::saveSettings);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
}

void PreferencesDialog::selectCategory(const QString& categoryName)
{
    if (!mCategoryTree)
        return;
    for (int i = 0; i < mCategoryTree->topLevelItemCount(); ++i)
    {
        QTreeWidgetItem* item = mCategoryTree->topLevelItem(i);
        if (item && item->text(0).compare(categoryName, Qt::CaseInsensitive) == 0)
        {
            mCategoryTree->setCurrentItem(item);
            return;
        }
    }
}

QWidget* PreferencesDialog::createGeneralPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* generalGroup = new QGroupBox("General");
    auto* generalForm  = new QFormLayout(generalGroup);

    mDataDirEdit = new QLineEdit();
    mDataDirEdit->setPlaceholderText("Path to game Data directory...");
    auto* browseBtn = new QPushButton("Browse...");
    auto* dirLayout = new QHBoxLayout();
    dirLayout->setContentsMargins(0,0,0,0);
    dirLayout->addWidget(mDataDirEdit, 1);
    dirLayout->addWidget(browseBtn);
    auto* dirContainer = new QWidget();
    dirContainer->setLayout(dirLayout);
    generalForm->addRow("Data Directory:", dirContainer);
    connect(browseBtn, &QPushButton::clicked, this, &PreferencesDialog::browseDataDir);

    mGameCombo = new QComboBox();
    mGameCombo->addItem("Auto Detect", -1);
    mGameCombo->addItem("Morrowind", 1);
    mGameCombo->addItem("Oblivion", 2);
    mGameCombo->addItem("Skyrim", 3);
    mGameCombo->addItem("Skyrim Special Edition", 4);
    mGameCombo->addItem("Skyrim Anniversary Edition", 5);
    mGameCombo->addItem("Fallout 3", 6);
    mGameCombo->addItem("Fallout: New Vegas", 7);
    mGameCombo->addItem("Fallout 4", 8);
    mGameCombo->addItem("Starfield", 9);
    generalForm->addRow("Game:", mGameCombo);

    mLanguageCombo = new QComboBox();
    mLanguageCombo->addItem("English");
    mLanguageCombo->addItem("French");
    mLanguageCombo->addItem("German");
    mLanguageCombo->addItem("Italian");
    mLanguageCombo->addItem("Spanish");
    mLanguageCombo->addItem("Japanese");
    mLanguageCombo->addItem("Polish");
    mLanguageCombo->addItem("Russian");
    mLanguageCombo->addItem("Chinese (Traditional)");
    mLanguageCombo->addItem("Chinese (Simplified)");
    mLanguageCombo->addItem("Korean");
    generalForm->addRow("Language:", mLanguageCombo);

    form->addRow(generalGroup);

    auto* appearanceGroup = new QGroupBox("Appearance");
    auto* appearanceForm  = new QFormLayout(appearanceGroup);
    mThemeCombo = new QComboBox();
    mThemeCombo->addItem("Dark", "Dark");
    mThemeCombo->addItem("Light", "Light");
    mThemeCombo->addItem("System", "System");
    appearanceForm->addRow("Theme:", mThemeCombo);

    mUiScaleCombo = new QComboBox();
    mUiScaleCombo->addItem("Desktop", "Desktop");
    mUiScaleCombo->addItem("Touch (Steam Deck)", "Touch");
    mUiScaleCombo->addItem("Compact", "Compact");
    mUiScaleCombo->setToolTip(
        "Touch enlarges fonts and controls for handheld screens; Compact "
        "shrinks hit targets to fit more rows.");
    appearanceForm->addRow("UI Scale:", mUiScaleCombo);
    form->addRow(appearanceGroup);

    return page;
}

QWidget* PreferencesDialog::createDisplayPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Display");
    auto* gform = new QFormLayout(group);

    mFovSpin = new QDoubleSpinBox();
    mFovSpin->setRange(10.0, 170.0);
    mFovSpin->setSingleStep(1.0);
    mFovSpin->setDecimals(1);
    mFovSpin->setSuffix(" deg");
    gform->addRow("Field of View:", mFovSpin);

    mCameraSpeedSpin = new QDoubleSpinBox();
    mCameraSpeedSpin->setRange(0.0, 1000.0);
    mCameraSpeedSpin->setSingleStep(0.5);
    mCameraSpeedSpin->setDecimals(2);
    gform->addRow("Camera Speed:", mCameraSpeedSpin);

    mRenderDistanceSpin = new QSpinBox();
    mRenderDistanceSpin->setRange(100, 600);
    mRenderDistanceSpin->setSingleStep(10);
    mRenderDistanceSpin->setSuffix(" m");
    gform->addRow("View Distance:", mRenderDistanceSpin);

    mLodRadiusSpin = new QSpinBox();
    mLodRadiusSpin->setRange(0, 8);
    mLodRadiusSpin->setSingleStep(1);
    mLodRadiusSpin->setSuffix(" cells");
    gform->addRow("LOD Radius:", mLodRadiusSpin);

    mVsyncCheck = new QCheckBox("Enable vertical sync");
    gform->addRow("", mVsyncCheck);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createEditPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Edit");
    auto* gform = new QFormLayout(group);

    mAutoSaveSpin = new QSpinBox();
    mAutoSaveSpin->setRange(0, 60);
    mAutoSaveSpin->setSuffix(" minutes");
    mAutoSaveSpin->setSpecialValueText("Disabled");
    gform->addRow("Auto Save Every:", mAutoSaveSpin);

    mUndoDepthSpin = new QSpinBox();
    mUndoDepthSpin->setRange(0, 100000);
    mUndoDepthSpin->setSingleStep(10);
    mUndoDepthSpin->setSpecialValueText("Unlimited");
    gform->addRow("Undo Depth:", mUndoDepthSpin);

    mSnapSpin = new QDoubleSpinBox();
    mSnapSpin->setRange(0.0, 4096.0);
    mSnapSpin->setSingleStep(1.0);
    mSnapSpin->setDecimals(3);
    mSnapSpin->setSuffix(" u");
    gform->addRow("Default Snap:", mSnapSpin);

    mWarnMoveStaticCheck = new QCheckBox("Warn when moving static objects");
    gform->addRow("", mWarnMoveStaticCheck);

    mSkipCellLoadCheck = new QCheckBox("Skip initial cell load on editor start");
    gform->addRow("", mSkipCellLoadCheck);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createSoundPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Sound");
    auto* gform = new QFormLayout(group);

    mVolumeSpin = new QSpinBox();
    mVolumeSpin->setRange(0, 100);
    mVolumeSpin->setSingleStep(5);
    mVolumeSpin->setSuffix("%");
    gform->addRow("Volume:", mVolumeSpin);

    mWwiseCodecSpin = new QSpinBox();
    mWwiseCodecSpin->setRange(0, 0xFFFF);
    mWwiseCodecSpin->setDisplayIntegerBase(16);
    mWwiseCodecSpin->setPrefix("0x");
    gform->addRow("Wwise Codec ID:", mWwiseCodecSpin);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createArchivePage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Loaded Archives");
    auto* vlay  = new QVBoxLayout(group);
    mArchiveList = new QListWidget();
    mArchiveList->setSelectionMode(QAbstractItemView::NoSelection);
    mArchiveList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    vlay->addWidget(mArchiveList);

    auto* hint = new QLabel("Archives loaded by the active document are listed here (read-only).");
    hint->setWordWrap(true);
    vlay->addWidget(hint);

    // The game tool's own INI names which archives belong to the game rather
    // than to a mod, which is what tells external-data collection a referenced
    // file is already covered by the game. Left blank, the collection window
    // falls back to guessing the file beside the data directory.
    mToolIniEdit = new QLineEdit();
    mToolIniEdit->setPlaceholderText("Path to CreationKit.ini...");
    form->addRow("Tool INI:", mToolIniEdit);

    // The Creation Kit opens the archive browser and immediately gathers the
    // assets a plugin references but does not carry. Off keeps collection
    // manual via the browser's own button.
    mAutoCollectCheck = new QCheckBox("Collect external data when the archive browser opens");
    form->addRow("Auto-collect:", mAutoCollectCheck);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createPapyrusPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Papyrus");
    auto* gform = new QFormLayout(group);

    mCompilerDirEdit = new QLineEdit();
    mCompilerDirEdit->setPlaceholderText("Papyrus compiler directory...");
    auto* compBrowse = new QPushButton("Browse...");
    auto* compLayout = new QHBoxLayout();
    compLayout->setContentsMargins(0,0,0,0);
    compLayout->addWidget(mCompilerDirEdit, 1);
    compLayout->addWidget(compBrowse);
    auto* compCont = new QWidget();
    compCont->setLayout(compLayout);
    gform->addRow("Compiler Folder:", compCont);
    connect(compBrowse, &QPushButton::clicked, this, &PreferencesDialog::browseCompilerDir);

    mScriptSourceDirEdit = new QLineEdit();
    mScriptSourceDirEdit->setPlaceholderText("Script source directory...");
    auto* srcBrowse = new QPushButton("Browse...");
    auto* srcLayout = new QHBoxLayout();
    srcLayout->setContentsMargins(0,0,0,0);
    srcLayout->addWidget(mScriptSourceDirEdit, 1);
    srcLayout->addWidget(srcBrowse);
    auto* srcCont = new QWidget();
    srcCont->setLayout(srcLayout);
    gform->addRow("Script Source Folder:", srcCont);
    connect(srcBrowse, &QPushButton::clicked, this, &PreferencesDialog::browseScriptSourceDir);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createBlenderPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox(tr("Blender Integration"));
    auto* gform = new QFormLayout(group);

    mBlenderPathEdit = new QLineEdit();
    mBlenderPathEdit->setPlaceholderText(tr("Auto-detect (or browse to blender.exe)..."));
    auto* browseBtn = new QPushButton(tr("Browse..."));
    auto* detectBtn = new QPushButton(tr("Auto-Detect"));
    auto* pathLayout = new QHBoxLayout();
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->addWidget(mBlenderPathEdit, 1);
    pathLayout->addWidget(browseBtn);
    pathLayout->addWidget(detectBtn);
    auto* pathCont = new QWidget();
    pathCont->setLayout(pathLayout);
    gform->addRow(tr("Blender Executable:"), pathCont);

    mBlenderStatusLabel = new QLabel();
    mBlenderStatusLabel->setWordWrap(true);
    gform->addRow(tr("Status:"), mBlenderStatusLabel);

    mBlenderMaxRevisionsSpin = new QSpinBox();
    mBlenderMaxRevisionsSpin->setRange(1, 500);
    mBlenderMaxRevisionsSpin->setValue(25);
    mBlenderMaxRevisionsSpin->setToolTip(
        tr("Maximum unpinned NIF/Blender backup snapshots kept per asset (pinned baselines are never pruned)."));
    gform->addRow(tr("Max History Snapshots:"), mBlenderMaxRevisionsSpin);

    auto* hintLabel = new QLabel(
        tr("Leave blank to auto-detect bundled or system Blender installations. "
           "For NIF import/export, install PyNifly or the NifTools addon in Blender."));
    hintLabel->setWordWrap(true);
    hintLabel->setProperty("role", "muted");
    gform->addRow(QString(), hintLabel);

    connect(browseBtn, &QPushButton::clicked, this, &PreferencesDialog::browseBlenderPath);
    connect(detectBtn, &QPushButton::clicked, this, &PreferencesDialog::detectBlenderPath);
    connect(mBlenderPathEdit, &QLineEdit::editingFinished, this, &PreferencesDialog::refreshBlenderStatus);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createLODPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Level of Detail");
    auto* gform = new QFormLayout(group);

    mMeshLODCheck = new QCheckBox("Enable mesh LOD streaming");
    gform->addRow("", mMeshLODCheck);

    mDynamicLODCheck = new QCheckBox("Enable dynamic LOD");
    gform->addRow("", mDynamicLODCheck);

    form->addRow(group);
    return page;
}

QWidget* PreferencesDialog::createNetworkPage()
{
    auto* page = new QWidget();
    auto* form = new QFormLayout(page);
    form->setContentsMargins(12, 12, 12, 12);

    auto* group = new QGroupBox("Network / Version Control");
    auto* gform = new QFormLayout(group);

    mVersionControlCheck = new QCheckBox("Enable version control integration");
    mVersionControlCheck->setEnabled(true);
    gform->addRow("", mVersionControlCheck);

    mGitRepoEdit = new QLineEdit();
    mGitRepoEdit->setToolTip(tr("Working tree tracked by Git (usually the Data folder)"));
    auto* repoRow = new QHBoxLayout();
    repoRow->addWidget(mGitRepoEdit);
    auto* repoBtn = new QPushButton(tr("Browse..."));
    repoRow->addWidget(repoBtn);
    connect(repoBtn, &QPushButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, tr("Git Working Tree"), mGitRepoEdit->text());
        if (!dir.isEmpty())
        {
            mGitRepoEdit->setText(dir);
            onGitRepoChanged();
        }
    });
    gform->addRow(tr("Repository:"), repoRow);

    connect(mGitRepoEdit, &QLineEdit::editingFinished,
            this, &PreferencesDialog::onGitRepoChanged);

    mGitStatusLabel = new QLabel();
    mGitStatusLabel->setWordWrap(true);
    gform->addRow(tr("Status:"), mGitStatusLabel);

    mGitBranchCombo = new QComboBox();
    mGitBranchCombo->setEnabled(false);
    connect(mGitBranchCombo, &QComboBox::currentTextChanged, this, [this]() {
        if (mGitBranchUpdating || mGitBranchCombo->count() == 0)
            return;
        const QString repo = mGitRepoEdit->text().trimmed();
        const QString branch = mGitBranchCombo->currentText();
        if (!GitRepository::isRepository(repo))
            return;
        if (GitRepository::currentBranch(repo) == branch)
            return;
        const GitRepository::Result r = GitRepository::checkout(repo, branch);
        if (!r.ok)
            QMessageBox::warning(this, tr("Version Control"),
                                 tr("Switch to %1 failed: %2")
                                     .arg(branch, r.stderrText.trimmed()));
        refreshGitPanel();
    });
    gform->addRow(tr("Branch:"), mGitBranchCombo);

    auto* opsRow = new QHBoxLayout();
    mGitRefreshBtn = new QPushButton(tr("Refresh"));
    mGitCommitBtn = new QPushButton(tr("Commit..."));
    mGitPullBtn = new QPushButton(tr("Pull"));
    mGitPushBtn = new QPushButton(tr("Push"));
    for (QPushButton* b : { mGitRefreshBtn, mGitCommitBtn, mGitPullBtn, mGitPushBtn })
        b->setEnabled(false);
    opsRow->addWidget(mGitRefreshBtn);
    opsRow->addWidget(mGitCommitBtn);
    opsRow->addWidget(mGitPullBtn);
    opsRow->addWidget(mGitPushBtn);
    opsRow->addStretch();
    connect(mGitRefreshBtn, &QPushButton::clicked,
            this, &PreferencesDialog::onGitRefresh);
    connect(mGitCommitBtn, &QPushButton::clicked,
            this, &PreferencesDialog::onGitCommit);
    connect(mGitPullBtn, &QPushButton::clicked,
            this, &PreferencesDialog::onGitPull);
    connect(mGitPushBtn, &QPushButton::clicked,
            this, &PreferencesDialog::onGitPush);
    gform->addRow(tr("Operations:"), opsRow);

    auto* note = new QLabel(tr("Perforce check-in/check-out is configured from the Tools menu and external tools."));
    note->setWordWrap(true);
    gform->addRow("", note);

    form->addRow(group);
    return page;
}

void PreferencesDialog::changePage(int index)
{
    if (index >= 0 && index < mPageStack->count())
        mPageStack->setCurrentIndex(index);
}

void PreferencesDialog::loadSettings()
{
    QString configPath = FilePaths::configFilePath();
    QSettings conf(configPath, QSettings::IniFormat);

    conf.beginGroup("General");
    mDataDirEdit->setText(conf.value("DataDirectory", "").toString());
    int gameId = conf.value("GameId", -1).toInt();
    mGameCombo->setCurrentIndex(mGameCombo->findData(gameId));
    QString language = conf.value("Language", "English").toString();
    int langIndex = mLanguageCombo->findText(language);
    if (langIndex >= 0)
        mLanguageCombo->setCurrentIndex(langIndex);
    QString theme = conf.value("Theme", "Dark").toString();
    int themeIndex = mThemeCombo->findData(theme);
    if (themeIndex >= 0)
        mThemeCombo->setCurrentIndex(themeIndex);
    QString uiScale = conf.value("UiScale", "Desktop").toString();
    int scaleIndex = mUiScaleCombo->findData(uiScale);
    if (scaleIndex >= 0)
        mUiScaleCombo->setCurrentIndex(scaleIndex);
    conf.endGroup();

    conf.beginGroup("Display");
    mFovSpin->setValue(conf.value("FOV", 75.0).toDouble());
    mCameraSpeedSpin->setValue(conf.value("CameraSpeed", 1.0).toDouble());
    mRenderDistanceSpin->setValue(conf.value("RenderDistance", 200).toInt());
    mLodRadiusSpin->setValue(conf.value("LodRadius", 3).toInt());
    mVsyncCheck->setChecked(conf.value("VSync", true).toBool());
    conf.endGroup();

    conf.beginGroup("Edit");
    mAutoSaveSpin->setValue(conf.value("AutoSaveMinutes", 0).toInt());
    mUndoDepthSpin->setValue(conf.value("UndoDepth", 0).toInt());
    mSnapSpin->setValue(conf.value("DefaultSnap", 1.0).toDouble());
    mWarnMoveStaticCheck->setChecked(conf.value("WarnMoveStatic", true).toBool());
    mSkipCellLoadCheck->setChecked(conf.value("SkipInitialCellLoad", false).toBool());
    conf.endGroup();

    conf.beginGroup("Sound");
    mVolumeSpin->setValue(conf.value("Volume", 100).toInt());
    mWwiseCodecSpin->setValue(conf.value("WwiseCodecID", 0x190).toInt());
    conf.endGroup();

    conf.beginGroup("Archive");
    mArchiveList->clear();
    int n = conf.beginReadArray("Archives");
    for (int i = 0; i < n; ++i) {
        conf.setArrayIndex(i);
        mArchiveList->addItem(conf.value("path").toString());
    }
    conf.endArray();
    if (mArchiveList->count() == 0)
        mArchiveList->addItem("(no archives loaded)");
    mToolIniEdit->setText(conf.value("ToolIniPath", "").toString());
    mAutoCollectCheck->setChecked(conf.value("AutoCollectOnOpen", false).toBool());
    conf.endGroup();

    conf.beginGroup("Papyrus");
    mCompilerDirEdit->setText(conf.value("sScriptCompilerFolder", "").toString());
    mScriptSourceDirEdit->setText(conf.value("sScriptSourceFolder", "").toString());
    conf.endGroup();

    conf.beginGroup("Blender");
    mBlenderPathEdit->setText(conf.value("ExecutablePath", "").toString());
    if (mBlenderMaxRevisionsSpin)
        mBlenderMaxRevisionsSpin->setValue(conf.value("MaxRevisions", 25).toInt());
    conf.endGroup();
    if (mBlenderStatusLabel)
    {
        const QString configured = mBlenderPathEdit->text().trimmed();
        if (!configured.isEmpty() && !QFileInfo::exists(configured))
            mBlenderStatusLabel->setText(tr("Configured executable not found on disk. Click Auto-Detect or Browse..."));
        else if (!configured.isEmpty())
            mBlenderStatusLabel->setText(tr("Configured: %1 (click Auto-Detect to probe addons)").arg(configured));
        else
            mBlenderStatusLabel->setText(tr("Click Auto-Detect to probe bundled/system Blender and NIF addons."));
    }

    conf.beginGroup("LOD");
    mMeshLODCheck->setChecked(conf.value("bEnableMeshLODStreaming", false).toBool());
    mDynamicLODCheck->setChecked(conf.value("bEnableDynamicLOD", false).toBool());
    conf.endGroup();

    conf.beginGroup("Network");
    mVersionControlCheck->setChecked(conf.value("bEnableVersionControl", false).toBool());
    mGitRepoEdit->setText(conf.value("sGitWorkingTree", "").toString());
    conf.endGroup();
    onGitRepoChanged();
}

void PreferencesDialog::saveSettings()
{
    QString configPath = FilePaths::configFilePath();
    QSettings conf(configPath, QSettings::IniFormat);

    conf.beginGroup("General");
    conf.setValue("DataDirectory", mDataDirEdit->text());
    conf.setValue("GameId", mGameCombo->currentData().toInt());
    conf.setValue("Language", mLanguageCombo->currentText());
    conf.setValue("Theme", mThemeCombo->currentData().toString());
    conf.endGroup();

    conf.beginGroup("Display");
    conf.setValue("FOV", mFovSpin->value());
    conf.setValue("CameraSpeed", mCameraSpeedSpin->value());
    conf.setValue("RenderDistance", mRenderDistanceSpin->value());
    conf.setValue("LodRadius", mLodRadiusSpin->value());
    conf.setValue("VSync", mVsyncCheck->isChecked());
    conf.endGroup();

    conf.beginGroup("Edit");
    conf.setValue("AutoSaveMinutes", mAutoSaveSpin->value());
    conf.setValue("UndoDepth", mUndoDepthSpin->value());
    conf.setValue("DefaultSnap", mSnapSpin->value());
    conf.setValue("WarnMoveStatic", mWarnMoveStaticCheck->isChecked());
    conf.setValue("SkipInitialCellLoad", mSkipCellLoadCheck->isChecked());
    conf.endGroup();

    conf.beginGroup("Sound");
    conf.setValue("Volume", mVolumeSpin->value());
    conf.setValue("WwiseCodecID", mWwiseCodecSpin->value());
    conf.endGroup();

    conf.beginGroup("Papyrus");
    conf.setValue("sScriptCompilerFolder", mCompilerDirEdit->text());
    conf.setValue("sScriptSourceFolder", mScriptSourceDirEdit->text());
    conf.endGroup();

    conf.beginGroup("Blender");
    conf.setValue("ExecutablePath", mBlenderPathEdit->text().trimmed());
    if (mBlenderMaxRevisionsSpin)
        conf.setValue("MaxRevisions", mBlenderMaxRevisionsSpin->value());
    conf.endGroup();

    conf.beginGroup("LOD");
    conf.setValue("bEnableMeshLODStreaming", mMeshLODCheck->isChecked());
    conf.setValue("bEnableDynamicLOD", mDynamicLODCheck->isChecked());
    conf.endGroup();

    conf.beginGroup("Network");
    conf.setValue("bEnableVersionControl", mVersionControlCheck->isChecked());
    conf.setValue("sGitWorkingTree", mGitRepoEdit->text());
    conf.endGroup();

    // The archive list used to be read but never written, so it stayed stuck at
    // "(no archives loaded)". Round-tripping it keeps the read side honest.
    conf.beginGroup("Archive");
    conf.setValue("ToolIniPath", mToolIniEdit->text());
    conf.setValue("AutoCollectOnOpen", mAutoCollectCheck->isChecked());
    conf.beginWriteArray("Archives");
    int archiveIndex = 0;
    for (int i = 0; i < mArchiveList->count(); ++i) {
        const QString name = mArchiveList->item(i)->text();
        if (name == QStringLiteral("(no archives loaded)"))
            continue;
        conf.setArrayIndex(archiveIndex++);
        conf.setValue("path", name);
    }
    conf.endArray();
    conf.endGroup();

    conf.sync();

    QString themeName = mThemeCombo->currentData().toString();
    ThemeManager::Theme theme = ThemeManager::themeFromName(themeName);
    QString uiScaleName = mUiScaleCombo->currentData().toString();
    ThemeManager::Scale scale = ThemeManager::scaleFromName(uiScaleName);
    auto* app = qobject_cast<QApplication*>(QApplication::instance());
    if (app) {
        ThemeManager::setTheme(*app, theme);
        ThemeManager::setScale(*app, scale);
    }

    LOG_INFO("Preferences saved");
    accept();
}

void PreferencesDialog::browseDataDir()
{
    QString dir = QFileDialog::getExistingDirectory(
        this,
        "Select Game Data Directory",
        mDataDirEdit->text(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );

    if (!dir.isEmpty())
        mDataDirEdit->setText(dir);
}

void PreferencesDialog::browseCompilerDir()
{
    QString dir = QFileDialog::getExistingDirectory(
        this,
        "Select Papyrus Compiler Directory",
        mCompilerDirEdit->text(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );
    if (!dir.isEmpty())
        mCompilerDirEdit->setText(dir);
}

void PreferencesDialog::browseScriptSourceDir()
{
    QString dir = QFileDialog::getExistingDirectory(
        this,
        "Select Papyrus Script Source Directory",
        mScriptSourceDirEdit->text(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );
    if (!dir.isEmpty())
        mScriptSourceDirEdit->setText(dir);
}

void PreferencesDialog::browseBlenderPath()
{
#ifdef Q_OS_WIN
    const QString filter = tr("Blender Executable (blender.exe);;All Executables (*.exe)");
#else
    const QString filter = tr("Blender Executable (blender);;All Files (*)");
#endif
    const QString file = QFileDialog::getOpenFileName(
        this,
        tr("Select Blender Executable"),
        mBlenderPathEdit->text(),
        filter);
    if (!file.isEmpty())
    {
        mBlenderPathEdit->setText(file);
        refreshBlenderStatus();
    }
}

void PreferencesDialog::detectBlenderPath()
{
    const QString saved = mBlenderPathEdit->text();
    mBlenderPathEdit->clear();
    const BlenderLauncher::BlenderInfo info = BlenderLauncher::findBlender();
    if (!info.path.isEmpty())
        mBlenderPathEdit->setText(info.path);
    else
        mBlenderPathEdit->setText(saved);
    refreshBlenderStatus();
}

void PreferencesDialog::refreshBlenderStatus()
{
    if (!mBlenderStatusLabel)
        return;

    const QString candidate = mBlenderPathEdit->text().trimmed();
    QString exePath = candidate;
    QString ver;
    QString addon;

    if (!candidate.isEmpty())
    {
        if (!QFileInfo::exists(candidate))
        {
            mBlenderStatusLabel->setText(tr("Executable not found at the specified path."));
            return;
        }
        ver = BlenderLauncher::getBlenderVersion(candidate);
        if (ver.isEmpty())
        {
            mBlenderStatusLabel->setText(tr("Could not run the specified Blender executable."));
            return;
        }
        addon = BlenderLauncher::detectPyNiflyInstallation(candidate).isEmpty()
            ? (BlenderLauncher::detectNifToolsInstallation(candidate).isEmpty() ? QString() : QStringLiteral("NifTools"))
            : QStringLiteral("PyNifly");
    }
    else
    {
        const BlenderLauncher::BlenderInfo info = BlenderLauncher::findBlender();
        exePath = info.path;
        ver = info.version;
        addon = info.nifAddonName;
    }

    if (exePath.isEmpty())
    {
        mBlenderStatusLabel->setText(tr("Blender not detected. Use Browse... to locate blender.exe."));
        return;
    }

    const QString addonText = addon.isEmpty()
        ? tr("no NIF addon detected")
        : tr("NIF addon: %1").arg(addon);
    mBlenderStatusLabel->setText(tr("Detected Blender %1 at %2 (%3)")
        .arg(ver.isEmpty() ? tr("unknown") : ver, exePath, addonText));
}

void PreferencesDialog::onGitRepoChanged()
{
    refreshGitPanel();
}

void PreferencesDialog::onGitRefresh()
{
    refreshGitPanel();
}

void PreferencesDialog::onGitCommit()
{
    const QString repo = mGitRepoEdit->text().trimmed();
    if (repo.isEmpty() || !GitRepository::isRepository(repo))
    {
        QMessageBox::warning(this, tr("Version Control"),
                             tr("Pick a folder inside a Git repository."));
        return;
    }

    const GitRepository::Result status = GitRepository::status(repo);
    QStringList paths;
    for (const QString& line : status.stdoutText.split(QChar('\n'), Qt::SkipEmptyParts))
    {
        // Porcelain v1 short format: "XY <path>"; renames carry two paths.
        if (line.size() < 4)
            continue;
        QString entry = line.mid(3).trimmed();
        const int arrow = entry.indexOf(QLatin1String(" -> "));
        if (arrow >= 0)
            entry = entry.mid(arrow + 4);
        paths.append(entry);
    }
    if (paths.isEmpty())
    {
        QMessageBox::information(this, tr("Version Control"),
                                 tr("Nothing to commit."));
        return;
    }

    bool ok = false;
    const QString message = QInputDialog::getText(
        this, tr("Commit %1 file(s)").arg(paths.size()),
        tr("Commit message:"), QLineEdit::Normal,
        QStringLiteral("OpenCK save"), &ok);
    if (!ok || message.trimmed().isEmpty())
        return;

    if (!GitRepository::stageFiles(repo, paths).ok)
    {
        QMessageBox::warning(this, tr("Version Control"),
                             tr("Staging failed; see the log."));
        return;
    }
    const GitRepository::Result committed =
        GitRepository::commitFiles(repo, paths, message);
    if (!committed.ok)
    {
        QMessageBox::warning(this, tr("Version Control"),
                             tr("Commit failed: %1").arg(committed.stderrText.trimmed()));
        return;
    }
    refreshGitPanel();
}

void PreferencesDialog::onGitPull()
{
    const QString repo = mGitRepoEdit->text().trimmed();
    if (repo.isEmpty() || !GitRepository::isRepository(repo))
        return;
    const GitRepository::Result r = GitRepository::pull(repo);
    if (!r.ok)
        QMessageBox::warning(this, tr("Version Control"),
                             tr("Pull failed: %1").arg(r.stderrText.trimmed()));
    refreshGitPanel();
}

void PreferencesDialog::onGitPush()
{
    const QString repo = mGitRepoEdit->text().trimmed();
    if (repo.isEmpty() || !GitRepository::isRepository(repo))
        return;
    const GitRepository::Result r = GitRepository::push(repo);
    if (!r.ok)
        QMessageBox::warning(this, tr("Version Control"),
                             tr("Push failed: %1").arg(r.stderrText.trimmed()));
    refreshGitPanel();
}

// Repaints the whole git panel for the current repository path. Every
// operation below calls back into here after a successful command.
void PreferencesDialog::refreshGitPanel()
{
    const QString repo = mGitRepoEdit->text().trimmed();
    const bool usable = mVersionControlCheck->isChecked()
        && !repo.isEmpty() && GitRepository::isRepository(repo);

    mGitStatusLabel->setText(usable ? QString() : tr("No Git repository selected."));
    const bool available = usable && GitRepository::isAvailable();
    mGitRefreshBtn->setEnabled(true);
    mGitCommitBtn->setEnabled(available);
    mGitPullBtn->setEnabled(available);
    mGitPushBtn->setEnabled(available);

    mGitBranchUpdating = true;
    mGitBranchCombo->blockSignals(true);
    mGitBranchCombo->clear();
    if (available)
    {
        const QString current = GitRepository::currentBranch(repo);
        mGitBranchCombo->addItems(GitRepository::branches(repo));
        const int idx = mGitBranchCombo->findText(current);
        mGitBranchCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    mGitBranchCombo->setEnabled(available && mGitBranchCombo->count() > 0);
    mGitBranchCombo->blockSignals(false);
    mGitBranchUpdating = false;

    if (!usable)
        return;
    if (!GitRepository::isAvailable())
    {
        mGitStatusLabel->setText(
            tr("Git is not on PATH; branch switching and remote operations are unavailable."));
        return;
    }
    const GitRepository::Result status = GitRepository::status(repo);
    mGitStatusLabel->setText(
        tr("Branch %1\n%2").arg(GitRepository::currentBranch(repo),
                              status.stdoutText.trimmed().isEmpty()
                                  ? tr("(clean)") : status.stdoutText.trimmed()));
}
