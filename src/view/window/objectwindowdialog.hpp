#ifndef OBJECTWINDOWDIALOG_H
#define OBJECTWINDOWDIALOG_H

#include <QWidget>
#include <memory>
#include <QTreeView>
#include <QLineEdit>
#include <QComboBox>
#include <QPushButton>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QHash>
#include <QPointer>

class QTableView;
class QSplitter;
class QTimer;
class QStandardItem;
class QStandardItemModel;
class RecordFolderProxyModel;
class ObjectRecordTableModel;
class ObjectWindowModel;
class Data;
struct CellRecord;

namespace openck { class FormComponents; }

class BlenderBridge;

class ObjectWindowDialog : public QWidget
{
    Q_OBJECT

public:
    ObjectWindowDialog(Data* data, QWidget* parent = nullptr);
    ~ObjectWindowDialog();
    QModelIndex currentIndex() const;

    struct ClipboardRecord
    {
        int recordType;
        QString editorId;
        quint32 formId;
        // Where the copied record lives, so Paste can duplicate the whole
        // record rather than the hand-listed fields below. The collection is
        // re-resolved from recordType at paste time, so this cannot dangle.
        int sourceRecordIndex = -1;
        QJsonObject fields;
    };

    static bool hasClipboardData();
    static ClipboardRecord getClipboardData();
    static void setClipboardData(const ClipboardRecord& record);
    static void clearClipboardData();

signals:
    void recordSelected(int categoryId, int recordIndex, const QString& editorId);
    // Emitted when a record is double-clicked: the caller previews the model
    // and re-frames the viewport so it fills the window.
    void recordFitToWindow();
    void assetReverted(const QString& resolvedNifPath);
    void assetModified(const QString& resolvedNifPath);

public slots:
    void filterChanged(const QString& text);
    void editSelected();
    void deleteSelected();
    void cloneSelected();
    void copyRecord();
    void cutRecord();
    void pasteRecord();
    void useInfoSelected();
    void findInRenderWindowSelected();
    void onDoubleClick(const QModelIndex& index);
    void saveFilter();
    void loadFilter();
    void deleteSavedFilter();
    void loadFilterFile();
    void saveFilterFile();
    void saveColumnLayout();
    void loadColumnLayout();
    void deleteColumnLayout();

public:
    QTreeView* getTreeView() const { return mTreeView; }
    QTableView* getRecordTable() const { return mRecordTable; }
    QLineEdit* getFilterEdit() const { return mFilterEdit; }
    CellRecord* getSelectedCell() const;
    bool selectRecord(const QString& idOrFormId);
    /// Case-insensitive Editor ID substring search across all categories,
    /// wrapping around; selects the match. Returns false when nothing matches.
    bool findRecordText(const QString& text, bool forward);
    QString getModelPathForRecord(int categoryId, int recordIndex) const;
    QStringList getModelPathsForRecord(int categoryId, int recordIndex) const;
    int getCategoryType(int categoryId) const;
    struct RecordLookupResult {
        openck::FormComponents* components = nullptr;
        void* recordPtr = nullptr;
        QString recordType;
    };
    RecordLookupResult getFormComponentsForIndex(int categoryId, int recordIndex) const;

    // Batch Editing (Step 2) - Multi-select support for ObjectWindowDialog
    void enableMultiSelect(bool enabled = true);
    QList<QModelIndex> getSelectedIndices() const;
    
public slots:
    void batchSetEditorId();
    void batchDuplicateIds();
    void batchReferenceActions();
    void openInBlender();
    void openInBlenderLiveSync();
    bool startLiveSyncForPath(const QString& resolvedPath, const QString& displayLabel = QString());
    void openAssetHistory();
    void previewNif();
    void compareNifs();

private:
    void setupUI();
    void updateContextMenu(const QModelIndex& index);
    void addRecordInSelectedCategory();
    void updateAddButton(const QModelIndex& index);
    int getSelectedCategoryId(const QModelIndex& index) const;
    void refreshSavedFilters();
    void refreshColumnLayouts();
    QByteArray captureColumnState() const;
    void applyColumnState(const QByteArray& state);

    // Left tree: groups > categories > model-directory folders. Mirrors the
    // category structure of mModel; folders exist only under the active category.
    bool selectRecordAt(int categoryId, int recordIndex);
    void rebuildNav();
    void refreshNav();
    void rebuildFolders(int categoryId);
    void updateStatus();
    QModelIndex navToSource(const QModelIndex& navIndex) const;
    QString resolveModelDiskPath(const QString& modelPath) const;
    bool resolveSelectedRecordModel(QString& outEditorId, int& outCategoryId,
                                    int& outRecordIndex, QString& outResolvedPath);
    QString ensureBlenderAvailableOrPrompt();

    Data* mData;
    ObjectWindowModel* mModel;
    QTreeView* mTreeView;
    QSplitter* mSplitter = nullptr;
    QTableView* mRecordTable = nullptr;
    ObjectRecordTableModel* mRecordTableModel = nullptr;
    RecordFolderProxyModel* mRecordProxyModel = nullptr;
    QStandardItemModel* mNavModel = nullptr;
    QHash<int, QStandardItem*> mCategoryItems;
    QTimer* mRefreshTimer = nullptr;
    QLineEdit* mFilterEdit;
    QComboBox* mSavedFilterCombo;
    QComboBox* mColumnLayoutCombo;
    QPushButton* mEditButton;
    QPushButton* mDeleteButton;
    QPushButton* mCloneButton;
    QPushButton* mAddButton;
    QLabel* mStatusLabel;

    QMenu* mContextMenu;

    static ClipboardRecord sClipboardData;
    static bool sHasClipboardData;

    // Phase 12.2: live-sync bridge shared by the context menu and the
    // status dialog (one Blender session per editor).
    std::unique_ptr<class BlenderBridge> mBlenderBridge;
    QPointer<class LiveSyncDialog> mLiveSyncDialog;
};
#endif // OBJECTWINDOWDIALOG_H
