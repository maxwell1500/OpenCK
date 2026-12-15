#include "assethistorydialog.hpp"

#include "../../model/tools/blenderlauncher.hpp"
#include "nifcomparisondialog.hpp"

#include <QAbstractItemView>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

QString formatByteSize(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
}

} // namespace

AssetHistoryDialog::AssetHistoryDialog(const QString& nifPath,
                                       const QString& displayTitle,
                                       QWidget* parent)
    : QDialog(parent)
    , mNifPath(nifPath)
{
    setWindowTitle(displayTitle.isEmpty()
        ? tr("Asset Version History — %1").arg(QFileInfo(nifPath).fileName())
        : tr("Asset Version History — %1").arg(displayTitle));
    setMinimumSize(780, 440);
    buildUi(displayTitle);
    refresh();
}

void AssetHistoryDialog::buildUi(const QString& displayTitle)
{
    Q_UNUSED(displayTitle);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    mPathLabel = new QLabel(tr("<b>Asset:</b> %1").arg(mNifPath), this);
    mPathLabel->setWordWrap(true);
    mPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mPathLabel);

    auto* infoLabel = new QLabel(
        tr("Snapshots are captured automatically before Blender Live-Sync commits and mesh saves. "
           "Reverting saves a Pre-Revert Backup first so rollback itself is reversible."),
        this);
    infoLabel->setWordWrap(true);
    infoLabel->setProperty("role", "muted");
    layout->addWidget(infoLabel);

    mTable = new QTableWidget(this);
    mTable->setColumnCount(7);
    mTable->setHorizontalHeaderLabels({
        tr("Rev"), tr("Timestamp (Local)"), tr("Source"),
        tr("Note"), tr("Verts / Tris"), tr("Size"), tr("Extras")
    });
    mTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    mTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setSectionResizeMode(6, QHeaderView::ResizeToContents);
    mTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->verticalHeader()->setVisible(false);
    layout->addWidget(mTable, 1);

    mStatusLabel = new QLabel(this);
    mStatusLabel->setProperty("role", "muted");
    layout->addWidget(mStatusLabel);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(6);

    mCheckpointBtn = new QPushButton(tr("Create Checkpoint..."), this);
    mCompareBtn = new QPushButton(tr("Compare with Current..."), this);
    mBlenderBtn = new QPushButton(tr("Open in Blender..."), this);
    mPinBtn = new QPushButton(tr("Pin"), this);
    mRevertBtn = new QPushButton(tr("Revert to Selected"), this);
    mRevertBtn->setProperty("role", "primary");
    auto* closeBtn = new QPushButton(tr("Close"), this);

    btnRow->addWidget(mCheckpointBtn);
    btnRow->addWidget(mCompareBtn);
    btnRow->addWidget(mBlenderBtn);
    btnRow->addWidget(mPinBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(mRevertBtn);
    btnRow->addWidget(closeBtn);
    layout->addLayout(btnRow);

    connect(mTable->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &AssetHistoryDialog::updateButtons);
    connect(mCheckpointBtn, &QPushButton::clicked, this, &AssetHistoryDialog::onCreateCheckpoint);
    connect(mCompareBtn, &QPushButton::clicked, this, &AssetHistoryDialog::onCompareWithCurrent);
    connect(mBlenderBtn, &QPushButton::clicked, this, &AssetHistoryDialog::onOpenInBlender);
    connect(mPinBtn, &QPushButton::clicked, this, &AssetHistoryDialog::onTogglePin);
    connect(mRevertBtn, &QPushButton::clicked, this, &AssetHistoryDialog::onRevertSelected);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
}

void AssetHistoryDialog::refresh()
{
    mRevisions = AssetVersionStore::listRevisions(mNifPath);
    mTable->setRowCount(mRevisions.size());

    // Show newest snapshots at the top so recent Blender saves are immediate.
    int row = 0;
    for (int i = mRevisions.size() - 1; i >= 0; --i)
    {
        const auto& rev = mRevisions[i];
        auto* idItem = new QTableWidgetItem(rev.id);
        idItem->setData(Qt::UserRole, rev.id);
        mTable->setItem(row, 0, idItem);

        const QString timeStr = rev.timestamp.isValid()
            ? rev.timestamp.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
            : tr("Unknown");
        mTable->setItem(row, 1, new QTableWidgetItem(timeStr));
        mTable->setItem(row, 2, new QTableWidgetItem(rev.source));
        mTable->setItem(row, 3, new QTableWidgetItem(rev.note));
        mTable->setItem(row, 4, new QTableWidgetItem(
            QStringLiteral("%1 / %2").arg(rev.vertexCount).arg(rev.triangleCount)));
        mTable->setItem(row, 5, new QTableWidgetItem(formatByteSize(rev.byteSize)));

        QStringList extras;
        if (!rev.blendBlobPath.isEmpty())
            extras << QStringLiteral(".blend");
        if (rev.pinned)
            extras << QStringLiteral("Pinned");
        mTable->setItem(row, 6, new QTableWidgetItem(extras.join(QStringLiteral(", "))));
        ++row;
    }

    if (mRevisions.isEmpty())
    {
        mStatusLabel->setText(
            tr("No snapshots recorded yet. Click 'Create Checkpoint...' to save the current state as Revision 1."));
    }
    else
    {
        mStatusLabel->setText(tr("%1 revision(s) stored in %2")
            .arg(mRevisions.size())
            .arg(AssetVersionStore::vaultDirFor(mNifPath)));
        mTable->selectRow(0);
    }
    updateButtons();
}

const AssetVersionStore::AssetRevision* AssetHistoryDialog::selectedRevision() const
{
    if (!mTable || !mTable->selectionModel())
        return nullptr;
    const QModelIndex idx = mTable->selectionModel()->currentIndex();
    if (!idx.isValid())
        return nullptr;
    const QTableWidgetItem* idItem = mTable->item(idx.row(), 0);
    if (!idItem)
        return nullptr;
    const QString revId = idItem->data(Qt::UserRole).toString();
    for (const auto& rev : mRevisions)
    {
        if (rev.id == revId)
            return &rev;
    }
    return nullptr;
}

void AssetHistoryDialog::updateButtons()
{
    const auto* rev = selectedRevision();
    const bool hasSel = (rev != nullptr);
    const bool liveExists = QFileInfo::exists(mNifPath);

    mCheckpointBtn->setEnabled(liveExists);
    mCompareBtn->setEnabled(hasSel && liveExists && QFileInfo::exists(rev->nifBlobPath));
    mBlenderBtn->setEnabled(hasSel && (!rev->blendBlobPath.isEmpty() || QFileInfo::exists(rev->nifBlobPath)));
    mPinBtn->setEnabled(hasSel);
    mPinBtn->setText(hasSel && rev->pinned ? tr("Unpin") : tr("Pin"));
    mRevertBtn->setEnabled(hasSel && QFileInfo::exists(rev->nifBlobPath));
}

void AssetHistoryDialog::onCreateCheckpoint()
{
    if (!QFileInfo::exists(mNifPath))
        return;

    bool ok = false;
    const QString note = QInputDialog::getText(
        this,
        tr("Create Asset Checkpoint"),
        tr("Optional note for this snapshot of %1:").arg(QFileInfo(mNifPath).fileName()),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok)
        return;

    const QString revId = AssetVersionStore::captureSnapshot(
        mNifPath,
        QStringLiteral("Manual Checkpoint"),
        note.trimmed(),
        AssetVersionStore::findSidecarBlend(mNifPath));
    if (revId.isEmpty())
    {
        QMessageBox::warning(this, tr("Checkpoint Failed"),
                             tr("Could not capture a snapshot of %1.").arg(mNifPath));
        return;
    }
    refresh();
}

void AssetHistoryDialog::onCompareWithCurrent()
{
    const auto* rev = selectedRevision();
    if (!rev || !QFileInfo::exists(rev->nifBlobPath) || !QFileInfo::exists(mNifPath))
        return;

    NifComparisonDialog dlg(rev->nifBlobPath, mNifPath, this);
    dlg.exec();
}

void AssetHistoryDialog::onOpenInBlender()
{
    const auto* rev = selectedRevision();
    if (!rev)
        return;

    const QString target = (!rev->blendBlobPath.isEmpty() && QFileInfo::exists(rev->blendBlobPath))
        ? rev->blendBlobPath
        : rev->nifBlobPath;
    if (target.isEmpty() || !QFileInfo::exists(target))
        return;

    if (!BlenderLauncher::openInBlender(target))
    {
        QMessageBox::warning(this, tr("Blender"),
                             tr("Could not launch Blender. Configure Blender under Settings > Preferences > Blender."));
    }
}

void AssetHistoryDialog::onTogglePin()
{
    const auto* rev = selectedRevision();
    if (!rev)
        return;
    AssetVersionStore::pinRevision(mNifPath, rev->id, !rev->pinned);
    refresh();
}

void AssetHistoryDialog::onRevertSelected()
{
    const auto* rev = selectedRevision();
    if (!rev)
        return;

    const auto reply = QMessageBox::question(
        this,
        tr("Revert Asset"),
        tr("Restore '%1' (%2) over:\n%3?\n\n"
           "Your current file will be saved automatically as a Pre-Revert Backup first.")
            .arg(rev->id, rev->source, mNifPath),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;

    QString err;
    if (!AssetVersionStore::revertToRevision(mNifPath, rev->id, &err))
    {
        QMessageBox::critical(this, tr("Revert Failed"),
                              tr("Could not revert to %1:\n%2").arg(rev->id, err));
        return;
    }

    refresh();
    emit assetReverted(mNifPath);
}
