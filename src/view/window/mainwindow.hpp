#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QAction>
#include <QMainWindow>
#include <QLabel>
#include <QPointer>
#include <QProgressBar>

#include <DockManager.h>
#include <DockWidget.h>

#include "../../../libs/files/filepaths.hpp"
#include "../../controller/piecontroller.hpp"
#include "../../model/game/gameproject.hpp"
#include "../../model/world/ckid.hpp"

class Data;
class QPlainTextEdit;
class QListWidget;
class QProcess;
class UndoStack;
class NifViewportWidget;
class ScriptEditorWidget;
class DialogueEditorWidget;
class FormIdEditorWidget;
class AssetBrowserWidget;
class ObjectWindowDialog;
class ExportDialog;
class BatchExportDialog;
class ArchiveBrowserDialog;
class ConflictResolutionDialog;
class DialogueTreeEditor;
class QuestGraphEditor;
class AIPackageEditor;
class WeatherLightEditor;
class NavmeshEditor;
class WaterEditor;
class CellTransitionsEditor;
class LandscapeEditor;
class ObjectPalette;
class BashedPatchDialog;
class CellViewPanel;
class InspectorWidget;
class WarningsDockWidget;
class PreviewWindowDock;
class Document;
struct CellRecord;

namespace Ui {
class mainwindow;
}

/// Main application window hosting dockable editor panels and menus.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    /// Sets the active Data model backing the editor windows.
    void setData(Data* data);
    void setDocument(Document* document);
    bool saveActiveDocument();
    /// Updates the status bar with a transient message.
    void updateStatus(const QString& message);
    void updateRecordCount(int count);
    void updatePluginInfo(const QString& pluginName);
    void showProgress(int value, int maximum);
    void hideProgress();
    void dropViewportSelectionToGround();
    void duplicateViewportSelection();
    void deleteViewportSelection();
    void loadCellIntoViewport(quint32 cellFormId);
    quint32 loadedCellFormId() const { return mLoadedCellFormId; }
    bool isNavMeshOverlayBaked() const { return mNavMeshOverlayBaked; }
    bool isNavMeshOverlayVisible() const { return mNavMeshOverlayVisible; }
    int navMeshTriangleCount() const { return mNavMeshTriangleCount; }
    double navMeshWalkableArea() const { return mNavMeshWalkableArea; }
    void editReferenceByDataIndex(int dataIndex);
    void onObjectDroppedIntoCell(quint32 baseFormId, const QString& baseEditorId, const QVector3D& worldPos);
    bool openProjectManifest(const QString& projectJsonPath);
signals:
    void actionData_triggered();
    void actionSave_triggered();
    void actionNewPlugin_triggered();
    void actionSaveAs_triggered();
    void actionClosePlugin_triggered();
    void actionSettings_triggered();
    void actionObjectWindow_triggered();
    void openStarterPluginRequested(const QStringList& files, const QString& savePath, bool isNew,
                                    GameId gameId, const QString& dataDir, const QString& programDir);

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void on_actionExit_triggered();
    void on_actionSaveLayout_triggered();
    void on_actionLoadLayout_triggered();
    void on_actionData_triggered();
    void on_actionNewPlugin_triggered();
    void on_actionNewStarterGameProject_triggered();
    void on_actionBuildGameExecutable_triggered();
    void on_actionTestPlay_triggered();
    void on_actionSaveAs_triggered();
    void on_actionClosePlugin_triggered();
    void on_actionOpenButton_triggered();
    void on_actionSave_triggered();
    void on_actionSaveButton_triggered();
    void on_actionSettings_triggered();
    void on_actionObjectWindow_triggered();
    void on_actionPreferences_triggered();
    void on_actionValidate_triggered();
    void on_actionSearchAndReplace_triggered();
    void on_actionAbout_triggered();
    void on_actionUndo_triggered();
    void on_actionRedo_triggered();
    void on_actionLoadOrder_triggered();
    void on_actionMasterFiles_triggered();
    void on_actionConflictDetection_triggered();
    void openNifViewport();
    void on_actionScriptEditor_triggered();
    void on_actionDialogueEditor_triggered();
    void on_actionFormIdEditor_triggered();
    void openAssetBrowser();
    void on_actionPluginMerge_triggered();
    void on_actionConflictResolution_triggered();
    void on_actionDialogueTree_triggered();
    void on_actionQuestGraph_triggered();
    void on_actionAIPackages_triggered();
    void on_actionWeatherLight_triggered();
    void on_actionNavmesh_triggered();
    void on_actionWater_triggered();
    void on_actionCellTransitions_triggered();
    void on_actionMaterialEditor_triggered();
    void on_actionPapyrusDebugger_triggered();
    void on_actionLoadOrderOptimizer_triggered();
    void on_actionExternalTools_triggered();
    void on_actionBnetLogin_triggered();
    void on_actionBnetLogout_triggered();
    void on_actionBnetUpload_triggered();
    void on_actionSoundEditor_triggered();
    void on_actionArchiveBrowser_triggered();
    void on_actionAnimationEditor_triggered();
    void on_actionParticleEffectsEditor_triggered();
    void openSpellWizard();
    void on_actionWorldspaces_triggered();
    void on_actionNewWorldspace_triggered();
    void on_actionGenerateProceduralLandscape_triggered();
    void on_actionMigrateTes3To5_triggered();
    void on_actionImportHeightmap_triggered();
    void on_actionLinkDoors_triggered();
    void on_actionScatterProps_triggered();
    void on_actionPaintRoadPath_triggered();
    void on_actionBakeNavMesh_triggered();
    void on_actionCells_triggered();
    void on_actionLandscapeEditing_triggered();
    void on_actionObjectPalette_triggered();
    void on_actionModManager_triggered();
    void on_actionBashedPatch_triggered();
    void openAssetValidation();
    void openAssetDependencyScanner();
    void on_actionCopy_triggered();
    void on_actionCut_triggered();
    void on_actionPaste_triggered();
    void on_actionDelete_triggered();
    void on_actionSelectAll_triggered();
    void on_actionDuplicate_triggered();
    void on_actionFindNext_triggered();
    void on_actionFindPrevious_triggered();
    void on_actionNextRecord_triggered();
    void on_actionPreviousRecord_triggered();
    void on_actionFirstRecord_triggered();
    void on_actionLastRecord_triggered();
    void on_actionExpandAll_triggered();
    void on_actionCollapseAll_triggered();
    void on_actionExportDialogue_triggered();
    void on_actionExportScripts_triggered();
    void on_actionExportTextures_triggered();
    void openBatchExport();
    void on_actionShortcuts_triggered();
    void on_actionCreateArchive_triggered();
    void on_actionPreviewWindow_triggered();
    void on_actionNpcEditor_triggered();
    void on_actionRaceEditor_triggered();
    void on_actionClassEditor_triggered();
    void on_actionFactionEditor_triggered();
    void on_actionCompilePapyrusScripts_triggered();
    void on_actionCompactSmallMaster_triggered();
    void on_actionConvertToESL_triggered();
    void on_actionSaveAllButton_triggered();
    void on_actionCheckOut_triggered();
    void on_actionCheckIn_triggered();
    void runAllTests();
    void runValidation();
    void createAndOpenRecord(CkId::Type type, const QString& recordTypeName,
                             const QString& actionName);

private:
    void setupCanonicalMenus();
    void setupOptionCChrome();
    void setupWelcomeWidget();
    void refreshRecentProjectsList();
    void stopActivePreview();
    void updateWarningsBadge(int count);
    void openCommandPalette();
    void ensureViewport();
    void bindViewportActions();
    void populateDocksMenu();
    void setupEditMenu();
    void setupTerrainMenu();
    void setupPrimitivePreviewMenu();
    void setupTestsMenu();
    void setupShortcuts();
    void applyShortcuts();
    void updateUndoRedoActions();
    void saveUiState();
    void restoreUiState();
    void updateWindowTitle();
    QString resolveNifFilePath(const QString& relPath) const;
    void configureViewportData();
    void ensurePreviewWindowDock();
    QString activeCellEditorId() const;
    QString resolveCurrentPluginPath() const;
    bool writeTestPlaySnapshot(Data* data, const QString& destPath) const;
    bool canStartPlayInEditor() const;
    PieController* ensurePieController();
    void playMigratedOutput(const QString& pluginPath, const QString& dataDir);
    void updatePieActionState();
    void ensurePieConsoleDock();
    void appendPieConsoleLine(const QString& line);
    quint32 mLoadedCellFormId = 0;
    bool mNavMeshOverlayBaked = false;
    bool mNavMeshOverlayVisible = false;
    quint32 mNavMeshCellFormId = 0;
    int mNavMeshTriangleCount = 0;
    double mNavMeshWalkableArea = 0.0;
    int mNavMeshNpcMarkerCount = 0;
    QString mPendingStartCellEditorId;
    GameProject mActiveProject;
    bool mHasActiveProject = false;
    QString mActiveProjectPath;
    QPointer<QProcess> mActivePreviewProcess;
    PieController* mPieController = nullptr;
    QAction* mReturnCameraOnStopAction = nullptr;
    QPlainTextEdit* mPieConsole = nullptr;
    class QPushButton* mPieStopBtn = nullptr;
    ads::CDockWidget* mPieConsoleDock = nullptr;
    PieExitPose mLastPieExitPose;
    bool mHasPieExitPose = false;
    QPointer<QListWidget> mRecentProjectsList;
    QPointer<QLabel> mRecentProjectsEmptyLabel;
    bool mViewportDataConfigured = false;
    QString mCurrentPluginName;
    Ui::mainwindow *ui;
    Data* mData;
    Document* mDocument = nullptr;
    // Kept alive (not stack-allocated) so the browser can stay open as a window.
    // Null when it has been closed; the destroyed connection clears it.
    ArchiveBrowserDialog* mArchiveBrowser = nullptr;
    /// When set, saving asks for confirmation if validation reports an error.
    bool mValidateBeforeSave = false;
    QAction* mValidateBeforeSaveAction = nullptr;
    UndoStack* mUndoStack;
    QAction* mUndoAction;
    QAction* mRedoAction;
    QMenu* mExportMenu;
    QList<QAction*> mDynamicActions;
    QList<QShortcut*> mDynamicShortcuts;
    NifViewportWidget* nifViewportWidget;
    class GamepadNavigator* mGamepadNavigator = nullptr;
    ScriptEditorWidget* scriptEditorWidget;
    DialogueEditorWidget* dialogueEditorWidget;
    FormIdEditorWidget* formIdEditorWidget;
    AssetBrowserWidget* assetBrowserWidget;
    ObjectWindowDialog* objectWindowDock;
    LandscapeEditor* landscapeEditor;
    ads::CDockWidget* landscapeDock;
    ObjectPalette* objectPalette;
    CellViewPanel* mCellViewPanel;
    ads::CDockWidget* mCellViewDock;
    ads::CDockWidget* mWarningsDock;
    WarningsDockWidget* mWarningsWidget;
    InspectorWidget* mInspectorWidget;
    ads::CDockWidget* mInspectorDock;
    PreviewWindowDock* previewWindowDock = nullptr;
    ads::CDockWidget* mPreviewDock = nullptr;
    ads::CDockManager* mDockManager;
    QLabel* mStatusRecordCount;
    QLabel* mStatusPluginInfo;
    QLabel* mStatusCellCoords;
    QLabel* mStatusSelectedObject;
    class QPushButton* mStatusWarningsBtn = nullptr;
    QProgressBar* mStatusProgressBar;
    QAction* mTbSelectAction = nullptr;
    QAction* mTbMoveAction = nullptr;
    QAction* mTbRotateAction = nullptr;
    QAction* mTbScaleAction = nullptr;
    QAction* mTbSnapGridAction = nullptr;
    QAction* mTbSnapAngleAction = nullptr;
    ads::CDockWidget* mWelcomeDock = nullptr;
    QString mBnetToken;
    bool mViewportRefsConnected = false;
    bool mCellViewConnected = false;
    bool mDockTogglesAdded = false;
    float mCameraSpeed = 1.0f;
};

#endif //MAINWINDOW_H
