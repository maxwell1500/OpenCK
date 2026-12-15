#ifndef ASSETHISTORYDIALOG_HPP
#define ASSETHISTORYDIALOG_HPP

#include <QDialog>
#include <QVector>

#include "../../model/tools/assetversionstore.hpp"

class QLabel;
class QPushButton;
class QTableWidget;

/// Dialog displaying immutable NIF and paired Blender (.blend) revision
/// snapshots for an asset, with 3D comparison, Blender launch, pinning, and
/// reversible one-click rollback.
class AssetHistoryDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AssetHistoryDialog(const QString& nifPath,
                                const QString& displayTitle = QString(),
                                QWidget* parent = nullptr);

signals:
    void assetReverted(const QString& nifPath);

private slots:
    void refresh();
    void onCreateCheckpoint();
    void onCompareWithCurrent();
    void onOpenInBlender();
    void onTogglePin();
    void onRevertSelected();
    void updateButtons();

private:
    void buildUi(const QString& displayTitle);
    const AssetVersionStore::AssetRevision* selectedRevision() const;

    QString mNifPath;
    QVector<AssetVersionStore::AssetRevision> mRevisions;
    QLabel* mPathLabel = nullptr;
    QLabel* mStatusLabel = nullptr;
    QTableWidget* mTable = nullptr;
    QPushButton* mCheckpointBtn = nullptr;
    QPushButton* mCompareBtn = nullptr;
    QPushButton* mBlenderBtn = nullptr;
    QPushButton* mPinBtn = nullptr;
    QPushButton* mRevertBtn = nullptr;
};

#endif // ASSETHISTORYDIALOG_HPP
