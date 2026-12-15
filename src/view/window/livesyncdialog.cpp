#include "livesyncdialog.hpp"
#include "assethistorydialog.hpp"
#include "../../model/tools/assetversionstore.hpp"
#include "../../model/tools/blenderbridge.hpp"

#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

LiveSyncDialog::LiveSyncDialog(BlenderBridge* bridge, QWidget* parent)
    : QDialog(parent), mBridge(bridge)
{
    setWindowTitle(tr("Blender Live-Sync"));
    setMinimumWidth(520);
    buildUi();

    connect(mBridge, &BlenderBridge::exportChanged, this, &LiveSyncDialog::onExportChanged);
    connect(mBridge, &BlenderBridge::exportVerified, this, &LiveSyncDialog::onExportVerified);
    connect(mBridge, &BlenderBridge::exportRejected, this, &LiveSyncDialog::onExportRejected);
    connect(mBridge, &BlenderBridge::committed, this, &LiveSyncDialog::onCommitted);
    refresh();
}

LiveSyncDialog::~LiveSyncDialog() = default;

void LiveSyncDialog::buildUi()
{
    auto* layout = new QVBoxLayout(this);

    auto* workflowHint = new QLabel(
        tr("<b>Workflow:</b> 1. Edit the model in Blender  →  "
           "2. Press <b>Ctrl+S</b> in Blender to auto-export & verify  →  "
           "3. Click <b>Commit Verified Export to Asset</b> below."),
        this);
    workflowHint->setWordWrap(true);
    workflowHint->setProperty("role", "muted");
    layout->addWidget(workflowHint);

    mList = new QListWidget(this);
    layout->addWidget(mList);

    mDetailLabel = new QLabel(tr("No session. Right-click a record with a 3D model "
                                  "and choose \"Open in Blender (Live Sync)...\"."), this);
    mDetailLabel->setWordWrap(true);
    layout->addWidget(mDetailLabel);

    mCommitBtn = new QPushButton(tr("Commit Verified Export to Asset"), this);
    mCommitBtn->setEnabled(false);
    connect(mCommitBtn, &QPushButton::clicked, this, &LiveSyncDialog::onCommit);
    layout->addWidget(mCommitBtn);

    mHistoryLabel = new QLabel(tr("Revisions saved: 0"), this);
    mHistoryLabel->setProperty("role", "muted");
    layout->addWidget(mHistoryLabel);

    mHistoryBtn = new QPushButton(tr("Version History / Revert..."), this);
    mHistoryBtn->setEnabled(false);
    connect(mHistoryBtn, &QPushButton::clicked, this, &LiveSyncDialog::onOpenHistory);
    layout->addWidget(mHistoryBtn);

    mStopBtn = new QPushButton(tr("Stop Watching"), this);
    mStopBtn->setEnabled(false);
    connect(mStopBtn, &QPushButton::clicked, this, &LiveSyncDialog::onStopWatching);
    layout->addWidget(mStopBtn);

    auto* closeBtn = new QPushButton(tr("Close"), this);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    layout->addWidget(closeBtn);
}

void LiveSyncDialog::refresh()
{
    mList->clear();
    if (!mBridge || !mBridge->hasSession())
    {
        mHasVerifiedExport = false;
        mDetailLabel->setText(tr("No Blender session is being watched."));
        mCommitBtn->setEnabled(false);
        if (mHistoryBtn) mHistoryBtn->setEnabled(false);
        if (mHistoryLabel) mHistoryLabel->setText(tr("Revisions saved: 0"));
        mStopBtn->setEnabled(false);
        return;
    }

    const BlenderBridge::AssetContext& context = mBridge->context();
    const int revCount = AssetVersionStore::listRevisions(context.nifPath).size();
    QStringList rows;
    rows << tr("Mesh: %1").arg(context.nifPath);
    rows << (context.skeletonPath.isEmpty()
                 ? tr("Skeleton: (none resolved)")
                 : tr("Skeleton: %1").arg(context.skeletonPath));
    rows << (context.collisionPaths.isEmpty()
                 ? tr("Collision: (none found)")
                 : tr("Collision: %1").arg(context.collisionPaths.size()));
    rows << tr("Watching: %1").arg(mBridge->outputPath());
    mList->addItems(rows);

    mCommitBtn->setEnabled(mHasVerifiedExport);
    if (!mHasVerifiedExport)
    {
        mDetailLabel->setText(tr("Waiting for Ctrl+S export in Blender before Commit becomes available."));
    }
    if (mHistoryBtn) mHistoryBtn->setEnabled(true);
    if (mHistoryLabel) mHistoryLabel->setText(tr("Revisions saved: %1").arg(revCount));
    mStopBtn->setEnabled(true);
}

void LiveSyncDialog::onExportChanged(const QString& path)
{
    mDetailLabel->setText(tr("Export changed: %1 — verifying...")
                              .arg(QFileInfo(path).fileName()));
}

void LiveSyncDialog::onExportVerified(const QString& path, qint64 size)
{
    mHasVerifiedExport = true;
    mDetailLabel->setText(tr("Export verified (%1 bytes, parses as a NIF): %2 — ready to commit.")
                              .arg(size)
                              .arg(QFileInfo(path).fileName()));
    mCommitBtn->setEnabled(true);
}

void LiveSyncDialog::onExportRejected(const QString& path, const QString& reason)
{
    // The original asset was never touched; say so explicitly, because a
    // failed round trip is exactly when a modder wonders what state their
    // plugin is in.
    mHasVerifiedExport = false;
    mDetailLabel->setText(tr("Export rejected (%1): %2. The plugin asset is unchanged.")
                              .arg(QFileInfo(path).fileName(), reason));
    mCommitBtn->setEnabled(false);
}

void LiveSyncDialog::onCommitted(const QString& assetPath, const QString&)
{
    mHasVerifiedExport = false;
    mDetailLabel->setText(tr("Committed to %1 — viewport updated. Press Ctrl+S in Blender for further edits.").arg(assetPath));
    mCommitBtn->setEnabled(false);
    if (mHistoryLabel)
    {
        const int revCount = AssetVersionStore::listRevisions(assetPath).size();
        mHistoryLabel->setText(tr("Revisions saved: %1").arg(revCount));
    }
}

void LiveSyncDialog::onOpenHistory()
{
    if (!mBridge || !mBridge->hasSession())
        return;
    AssetHistoryDialog dlg(mBridge->context().nifPath, QString(), this);
    connect(&dlg, &AssetHistoryDialog::assetReverted, this, &LiveSyncDialog::assetReverted);
    dlg.exec();
    refresh();
}

void LiveSyncDialog::onCommit()
{
    if (!mBridge || !mBridge->hasSession())
        return;
    QString error;
    if (!mBridge->commit(&error))
    {
        QMessageBox::warning(this, tr("Blender Live-Sync"),
                             tr("Commit failed: %1").arg(error));
        return;
    }
    refresh();
}

void LiveSyncDialog::onStopWatching()
{
    if (mBridge)
        mBridge->stop();
    refresh();
}
