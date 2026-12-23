#ifndef GAMEEXPORTERDIALOG_HPP
#define GAMEEXPORTERDIALOG_HPP

#include "../../model/game/gameexporter.hpp"
#include "../../model/game/gameownershipguard.hpp"
#include "../../model/game/gametemplate.hpp"

#include <QDialog>
#include <QString>

class Data;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

class GameExporterDialog : public QDialog
{
    Q_OBJECT

public:
    explicit GameExporterDialog(QWidget* parent = nullptr);
    GameExporterDialog(const QString& pluginPath,
                       const QString& sourceDataDir = QString(),
                       Data* loadedData = nullptr,
                       const QString& initialStartCell = QString(),
                       QWidget* parent = nullptr);

    void setPluginPath(const QString& pluginPath);
    void setSourceDataDir(const QString& dataDir);
    void setLoadedData(Data* data);
    void setStartCell(const QString& cellEditorId);

    const GameExportResult& lastResult() const { return mLastResult; }

private slots:
    void browsePlugin();
    void browseSourceDataDir();
    void browseOutputDir();
    void browseIcon();
    void browseSplash();
    void onTitleChanged(const QString& title);
    void onSlugEdited();
    void addModPlugin();
    void removeSelectedModPlugin();
    void moveModPluginUp();
    void moveModPluginDown();
    void updateModButtons();
    void saveSettingsToProject();
    void refreshOwnershipStatus();
    void runExport();
    void openOutputFolder();
    void launchExportedGame();

private:
    void setupUi();
    void populateCellsFromData();
    void updateActionButtons();
    void tryLoadProjectManifest();
    bool saveSettingsToProjectInternal(bool interactive);
    void setModPlugins(const QStringList& modPaths);
    QStringList modPluginPaths() const;
    void addModPluginEntry(const QString& modPath);
    bool updateModPluginItemStatus(QListWidgetItem* item);
    void refreshModPluginsStatus();

    Data* mLoadedData = nullptr;
    bool mInitializing = false;
    bool mSlugManuallyEdited = false;
    bool mHasBlockedModPlugin = false;
    QString mProjectJsonPath;
    GameExportResult mLastResult;

    QLineEdit* mPluginEdit = nullptr;
    QLineEdit* mSourceDataEdit = nullptr;
    QLineEdit* mOutputDirEdit = nullptr;
    QLineEdit* mTitleEdit = nullptr;
    QLineEdit* mSlugEdit = nullptr;
    QLineEdit* mAuthorEdit = nullptr;
    QLineEdit* mVersionEdit = nullptr;
    QComboBox* mSchemaCombo = nullptr;
    QComboBox* mGenreCombo = nullptr;
    QComboBox* mStartCellCombo = nullptr;
    QLineEdit* mIconEdit = nullptr;
    QLineEdit* mSplashEdit = nullptr;
    QCheckBox* mBundleAssetsCheck = nullptr;
    QCheckBox* mPortableZipCheck = nullptr;
    QCheckBox* mSaveProjectCheck = nullptr;

    QListWidget* mModPluginsList = nullptr;
    QPushButton* mAddModBtn = nullptr;
    QPushButton* mRemoveModBtn = nullptr;
    QPushButton* mMoveModUpBtn = nullptr;
    QPushButton* mMoveModDownBtn = nullptr;

    QLabel* mProjectManifestLabel = nullptr;
    QLabel* mOwnershipBadge = nullptr;
    QLabel* mScriptingRuntimeLabel = nullptr;
    QLabel* mAuditSummaryLabel = nullptr;
    QProgressBar* mProgressBar = nullptr;
    QPlainTextEdit* mLogEdit = nullptr;

    QPushButton* mExportBtn = nullptr;
    QPushButton* mSaveProjectBtn = nullptr;
    QPushButton* mOpenFolderBtn = nullptr;
    QPushButton* mLaunchBtn = nullptr;
    QPushButton* mCloseBtn = nullptr;
};

class NewGameTemplateDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewGameTemplateDialog(QWidget* parent = nullptr);

    GameTemplateConfig config() const;
    const GameTemplateResult& result() const { return mResult; }

private slots:
    void browseOutputDir();
    void onTitleChanged(const QString& title);
    void onCreateClicked();

private:
    void setupUi();

    GameTemplateResult mResult;
    bool mDirManuallyEdited = false;

    QLineEdit* mTitleEdit = nullptr;
    QLineEdit* mAuthorEdit = nullptr;
    QComboBox* mTemplateCombo = nullptr;
    QComboBox* mSchemaCombo = nullptr;
    QComboBox* mGenreCombo = nullptr;
    QLineEdit* mPluginNameEdit = nullptr;
    QLineEdit* mOutputDirEdit = nullptr;
    QLabel* mSummaryLabel = nullptr;
    QPushButton* mCreateBtn = nullptr;
    QPushButton* mCancelBtn = nullptr;
};

#endif // GAMEEXPORTERDIALOG_HPP
