#include "worldspacedialog.hpp"

#include "logger.hpp"

#include "model/world/data.hpp"

#include <QVBoxLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QHeaderView>
#include <QMessageBox>

struct WorldspaceEntry
{
    quint32 formId = 0;
    QString editorId;
    QString name;
};

class WorldspaceTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    explicit WorldspaceTableModel(Data* data, QObject* parent = nullptr)
        : QAbstractTableModel(parent), mData(data)
    {
        refresh();
    }

    void refresh()
    {
        beginResetModel();
        mEntries.clear();
        if (!mData)
        {
            endResetModel();
            return;
        }

        if (mData->currentGame() == GameFormat::Game::Morrowind)
        {
            mEntries.append({ 1, QStringLiteral("Morrowind"), QStringLiteral("Vvardenfell") });
        }
        else
        {
            mData->ensureTypeLoaded(static_cast<int>(CkId::Type_WRLD_));
            const auto& collection = mData->getWorldspaceCollection();
            const int n = collection.size();
            for (int i = 0; i < n; ++i)
            {
                const auto& rec = collection.getRecord(i);
                if (rec.isDeleted())
                    continue;
                const auto& ws = rec.get();
                mEntries.append({ ws.formId, ws.editorId, ws.name });
            }
        }
        endResetModel();
    }

    const WorldspaceEntry* entry(int row) const
    {
        if (row >= 0 && row < mEntries.size())
            return &mEntries[row];
        return nullptr;
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        if (parent.isValid())
            return 0;
        return mEntries.size();
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        Q_UNUSED(parent)
        return 3;
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= mEntries.size())
            return {};

        if (role == Qt::DisplayRole)
        {
            const auto& rec = mEntries[index.row()];
            switch (index.column())
            {
            case 0: return QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            case 1: return rec.editorId;
            case 2: return rec.name;
            }
        }
        return {};
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Horizontal)
        {
            switch (section)
            {
            case 0: return QStringLiteral("Form ID");
            case 1: return QStringLiteral("Editor ID");
            case 2: return QStringLiteral("Name");
            }
        }
        return {};
    }

private:
    Data* mData;
    QVector<WorldspaceEntry> mEntries;
};

WorldspacesDialog::WorldspacesDialog(Data* data, QWidget* parent)
    : QDialog(parent), mData(data), mTreeView(nullptr), mModel(nullptr)
{
    setWindowTitle("Worldspaces");
    setMinimumSize(600, 400);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);

    mTreeView = new QTreeView();
    mModel = new WorldspaceTableModel(mData, this);
    mTreeView->setModel(mModel);
    mTreeView->setRootIsDecorated(false);
    mTreeView->setAlternatingRowColors(true);
    mTreeView->header()->setStretchLastSection(true);
    mTreeView->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    mTreeView->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    mTreeView->header()->setSectionResizeMode(2, QHeaderView::Stretch);

    mainLayout->addWidget(mTreeView);

    auto* buttonLayout = new QHBoxLayout();
    auto* openCellViewBtn = new QPushButton(tr("Open in Cell View"));
    openCellViewBtn->setToolTip(tr("Switch the Cell View panel to display this worldspace"));
    buttonLayout->addWidget(openCellViewBtn);

    auto* editDetailsBtn = new QPushButton(tr("Edit Details..."));
    editDetailsBtn->setToolTip(tr("Edit this worldspace's properties (climate, water, land)"));
    buttonLayout->addWidget(editDetailsBtn);

    buttonLayout->addStretch();

    auto* closeBtn = new QPushButton(tr("Close"));
    buttonLayout->addWidget(closeBtn);
    mainLayout->addLayout(buttonLayout);

    connect(openCellViewBtn, &QPushButton::clicked, this, &WorldspacesDialog::onOpenInCellView);
    connect(editDetailsBtn, &QPushButton::clicked, this, &WorldspacesDialog::onEditDetails);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    connect(mTreeView, &QTreeView::doubleClicked, this, &WorldspacesDialog::onItemDoubleClicked);
}

void WorldspacesDialog::onOpenInCellView()
{
    if (!mData || !mTreeView || !mModel) return;
    QModelIndex idx = mTreeView->currentIndex();
    if (!idx.isValid()) return;
    const auto* rec = mModel->entry(idx.row());
    if (!rec) return;

    QString id = rec->editorId.isEmpty() ? QStringLiteral("0x%1").arg(rec->formId, 8, 16, QChar('0')) : rec->editorId;
    emit worldspaceSelected(id);
    accept();
}

void WorldspacesDialog::onEditDetails()
{
    if (!mData || !mTreeView || !mModel) return;
    QModelIndex idx = mTreeView->currentIndex();
    if (!idx.isValid()) return;
    const auto* rec = mModel->entry(idx.row());
    if (!rec) return;

    QString formIdKey = QStringLiteral("0x%1").arg(rec->formId, 8, 16, QChar('0'));
    QMessageBox::information(this, tr("Worldspace"),
        tr("Worldspace: %1 (FormID %2)\nUse the Object Window to edit full properties.")
            .arg(rec->editorId, formIdKey));
}

void WorldspacesDialog::onItemDoubleClicked(const QModelIndex& index)
{
    Q_UNUSED(index);
    onOpenInCellView();
}

#include "worldspacedialog.moc"