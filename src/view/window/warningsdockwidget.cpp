#include "warningsdockwidget.hpp"

#include "../../model/doc/messages.hpp"
#include "../../model/tools/reports.hpp"
#include "../../model/world/data.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>
#include <cstring>

namespace {

constexpr int kRoleLevel = Qt::UserRole;
constexpr int kRoleCategory = Qt::UserRole + 1;
constexpr int kRoleIsScanItem = Qt::UserRole + 2;

QString normalizeRelativeAssetPath(QString path)
{
    path = path.trimmed();
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (path.startsWith(QLatin1Char('/')))
        path.remove(0, 1);
    return path;
}

bool assetFileExistsOnDisk(const QString& rawPath, const QString& cleanDataDir,
                           const QString& defaultSubdir)
{
    const QString norm = normalizeRelativeAssetPath(rawPath);
    if (norm.isEmpty())
        return true;

    const QFileInfo directInfo(rawPath.trimmed());
    if (directInfo.isAbsolute())
        return directInfo.exists() && directInfo.isFile();

    if (cleanDataDir.isEmpty())
        return true;

    const QDir dir(cleanDataDir);
    const QFileInfo primary(dir.filePath(norm));
    if (primary.exists() && primary.isFile())
        return true;

    const QString prefix = defaultSubdir + QLatin1Char('/');
    if (!norm.startsWith(prefix, Qt::CaseInsensitive))
    {
        const QFileInfo prefixed(dir.filePath(prefix + norm));
        if (prefixed.exists() && prefixed.isFile())
            return true;
    }

    return false;
}

QString recordDisplayId(const QString& editorId, quint32 formId)
{
    const QString trimmed = editorId.trimmed();
    if (!trimmed.isEmpty())
        return trimmed;
    if (formId != 0)
        return QStringLiteral("0x%1").arg(formId, 8, 16, QLatin1Char('0'));
    return QString();
}

} // namespace

WarningsDockWidget::WarningsDockWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
}

void WarningsDockWidget::setupUI()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    // Compact filter & action header bar
    auto* headerLayout = new QHBoxLayout();
    headerLayout->setSpacing(4);

    auto* sevGroup = new QButtonGroup(this);
    sevGroup->setExclusive(true);

    mAllBtn = new QPushButton(tr("All"), this);
    mAllBtn->setCheckable(true);
    mAllBtn->setChecked(true);
    sevGroup->addButton(mAllBtn, 0);
    headerLayout->addWidget(mAllBtn);

    mErrorsBtn = new QPushButton(tr("Errors"), this);
    mErrorsBtn->setCheckable(true);
    sevGroup->addButton(mErrorsBtn, 1);
    headerLayout->addWidget(mErrorsBtn);

    mWarningsBtn = new QPushButton(tr("Warnings"), this);
    mWarningsBtn->setCheckable(true);
    sevGroup->addButton(mWarningsBtn, 2);
    headerLayout->addWidget(mWarningsBtn);

    mAssetsBtn = new QPushButton(tr("Assets"), this);
    mAssetsBtn->setCheckable(true);
    mAssetsBtn->setToolTip(tr("Show missing asset and broken link scan diagnostics"));
    sevGroup->addButton(mAssetsBtn, 3);
    headerLayout->addWidget(mAssetsBtn);

    mCategoryFilter = new QComboBox(this);
    mCategoryFilter->addItem(tr("All Categories"), QString());
    mCategoryFilter->addItem(tr("Missing Mesh"), QStringLiteral("Missing Mesh"));
    mCategoryFilter->addItem(tr("Broken Door Link"), QStringLiteral("Broken Door Link"));
    mCategoryFilter->addItem(tr("Missing NPC Name"), QStringLiteral("Missing NPC Name"));
    mCategoryFilter->addItem(tr("Missing Audio"), QStringLiteral("Missing Audio"));
    mCategoryFilter->setToolTip(tr("Filter asset diagnostics by category"));
    headerLayout->addWidget(mCategoryFilter);

    mFilterEdit = new QLineEdit(this);
    mFilterEdit->setPlaceholderText(tr("Filter messages or records..."));
    mFilterEdit->setClearButtonEnabled(true);
    headerLayout->addWidget(mFilterEdit, 1);

    mScanButton = new QPushButton(tr("Scan Assets"), this);
    mScanButton->setToolTip(tr("Scan loaded records for missing NIF meshes, broken DOOR XTEL links, empty NPC names, and missing audio files"));
    headerLayout->addWidget(mScanButton);

    mClearButton = new QPushButton(tr("Clear"), this);
    headerLayout->addWidget(mClearButton);

    mExportButton = new QPushButton(tr("Export Report..."), this);
    mExportButton->setToolTip(tr("Write the validation messages to a tab-separated report file"));
    headerLayout->addWidget(mExportButton);

    layout->addLayout(headerLayout);

    mTable = new QTableWidget(this);
    mTable->setColumnCount(3);
    mTable->setHorizontalHeaderLabels({"Level", "Message", "Record"});
    mTable->horizontalHeader()->setStretchLastSection(true);
    mTable->setAlternatingRowColors(true);
    mTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->verticalHeader()->setVisible(false);
    layout->addWidget(mTable, 1);

    connect(sevGroup, &QButtonGroup::idClicked, this, [this](int id) {
        mSeverityFilter = id;
        applyFilters();
    });
    connect(mCategoryFilter, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WarningsDockWidget::applyFilters);
    connect(mFilterEdit, &QLineEdit::textChanged, this, &WarningsDockWidget::applyFilters);
    connect(mScanButton, &QPushButton::clicked, this, &WarningsDockWidget::onScanAssets);
    connect(mClearButton, &QPushButton::clicked, this, &WarningsDockWidget::clear);
    connect(mExportButton, &QPushButton::clicked, this, &WarningsDockWidget::onExport);
    connect(mTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* recItem = mTable->item(row, 2))
        {
            const QString id = recItem->text().trimmed();
            if (!id.isEmpty())
                emit recordDoubleClicked(id);
        }
    });
}

void WarningsDockWidget::appendRow(const Message& message, const QString& category,
                                   bool isScanItem, const QString& toolTip)
{
    mStoredMessages.append(message);

    const int row = mTable->rowCount();
    mTable->insertRow(row);

    auto* levelItem = new QTableWidgetItem(Message::toString(message.level));
    levelItem->setData(kRoleLevel, static_cast<int>(message.level));
    levelItem->setData(kRoleCategory, category);
    levelItem->setData(kRoleIsScanItem, isScanItem);
    auto* msgItem = new QTableWidgetItem(message.message);
    auto* recordItem = new QTableWidgetItem(message.id.getId());

    if (!toolTip.isEmpty())
        msgItem->setToolTip(toolTip);

    if (message.level == Message::Error || message.level == Message::Critical)
        levelItem->setForeground(QColor(0xf4, 0x87, 0x71));
    else if (message.level == Message::Warning)
        levelItem->setForeground(QColor(0xdc, 0xdc, 0xaa));

    mTable->setItem(row, 0, levelItem);
    mTable->setItem(row, 1, msgItem);
    mTable->setItem(row, 2, recordItem);
}

void WarningsDockWidget::removeScanRows()
{
    for (int row = mTable->rowCount() - 1; row >= 0; --row)
    {
        QTableWidgetItem* levelItem = mTable->item(row, 0);
        if (levelItem && levelItem->data(kRoleIsScanItem).toBool())
        {
            mTable->removeRow(row);
            if (row < mStoredMessages.size())
                mStoredMessages.removeAt(row);
        }
    }
}

void WarningsDockWidget::addMessage(const Message& message)
{
    appendRow(message, QString(), false);
    applyFilters();
}

void WarningsDockWidget::setMessages(const Messages& messages)
{
    clear();
    for (auto it = messages.begin(); it != messages.end(); ++it)
        appendRow(*it, QString(), false);
    applyFilters();
}

void WarningsDockWidget::setWarningItems(const QVector<WarningItem>& items)
{
    removeScanRows();
    for (const WarningItem& item : items)
    {
        Message::Level lvl = static_cast<Message::Level>(item.level);
        if (lvl < Message::Info || lvl > Message::Critical)
            lvl = Message::Warning;
        QString tip = item.hint;
        if (!item.assetPath.isEmpty())
        {
            if (!tip.isEmpty())
                tip += QLatin1Char('\n');
            tip += item.assetPath;
        }
        appendRow(Message(CkId(CkId::Type_None, item.recordId), item.message, item.hint, lvl),
                  item.category, true, tip);
    }
    applyFilters();
}

void WarningsDockWidget::setDiagnosticSource(const Data* data, const QString& dataDir)
{
    mScanData = data;
    mScanDataDir = dataDir;
}

void WarningsDockWidget::clear()
{
    mStoredMessages.clear();
    mTable->setRowCount(0);
}

int WarningsDockWidget::count() const
{
    return mTable->rowCount();
}

QVector<WarningsDockWidget::WarningItem> WarningsDockWidget::scanProjectAssets(
    const Data* data, const QString& dataDir)
{
    QVector<WarningItem> results;
    if (!data)
        return results;

    const QString cleanDataDir = dataDir.trimmed();
    const bool canCheckDisk = !cleanDataDir.isEmpty();

    QSet<quint32> reportedMissingBaseFormIds;
    auto checkModelCollection = [&](const auto& coll, const QString& typeLabel) {
        if (!canCheckDisk)
            return;
        for (int i = 0; i < coll.size(); ++i)
        {
            const auto& slot = coll.getRecord(i);
            if (slot.isErased() || slot.isDeleted())
                continue;
            const auto& rec = slot.get();
            const QString modelPath = rec.modelPath.trimmed();
            if (modelPath.isEmpty() || !modelPath.endsWith(QLatin1String(".nif"), Qt::CaseInsensitive))
                continue;
            if (!assetFileExistsOnDisk(modelPath, cleanDataDir, QStringLiteral("meshes")))
            {
                if (rec.formId != 0)
                    reportedMissingBaseFormIds.insert(rec.formId);
                const QString recId = recordDisplayId(rec.editorId, rec.formId);
                results.append(WarningItem{
                    Message::Warning,
                    QStringLiteral("Missing Mesh"),
                    QStringLiteral("Missing NIF mesh for %1 '%2': %3").arg(typeLabel, recId, modelPath),
                    recId,
                    QStringLiteral("Check loose files under %1/meshes/ or extract from BSA/BA2 archive.")
                        .arg(cleanDataDir),
                    modelPath
                });
            }
        }
    };

    if (canCheckDisk)
    {
        checkModelCollection(data->getStatCollection(), QStringLiteral("STAT"));
        checkModelCollection(data->getDoorCollection(), QStringLiteral("DOOR"));
        checkModelCollection(data->getFurnCollection(), QStringLiteral("FURN"));
        checkModelCollection(data->getActiCollection(), QStringLiteral("ACTI"));
        checkModelCollection(data->getContCollection(), QStringLiteral("CONT"));
        checkModelCollection(data->getTreeCollection(), QStringLiteral("TREE"));
        checkModelCollection(data->getFlorCollection(), QStringLiteral("FLOR"));
        checkModelCollection(data->getMiscCollection(), QStringLiteral("MISC"));
        checkModelCollection(data->getMsttCollection(), QStringLiteral("MSTT"));
        checkModelCollection(data->getLighCollection(), QStringLiteral("LIGH"));
        checkModelCollection(data->getAlchCollection(), QStringLiteral("ALCH"));
        checkModelCollection(data->getIngrCollection(), QStringLiteral("INGR"));
        checkModelCollection(data->getBookCollection(), QStringLiteral("BOOK"));
        checkModelCollection(data->getWeaponCollection(), QStringLiteral("WEAP"));
        checkModelCollection(data->getKeymCollection(), QStringLiteral("KEYM"));
        checkModelCollection(data->getSlgmCollection(), QStringLiteral("SLGM"));
        checkModelCollection(data->getAmmoCollection(), QStringLiteral("AMMO"));
        checkModelCollection(data->getCreatureCollection(), QStringLiteral("CREA"));
        checkModelCollection(data->getScolCollection(), QStringLiteral("SCOL"));
        checkModelCollection(data->getProjCollection(), QStringLiteral("PROJ"));
        checkModelCollection(data->getExplCollection(), QStringLiteral("EXPL"));
        checkModelCollection(data->getGrassCollection(), QStringLiteral("GRAS"));
    }

    // Placed REFR checks: missing meshes on referenced base objects + broken DOOR XTEL links.
    const auto& refrColl = data->getRefrCollection();
    QSet<quint32> loadedRefFormIds;
    loadedRefFormIds.reserve(refrColl.size());
    for (int i = 0; i < refrColl.size(); ++i)
    {
        const auto& slot = refrColl.getRecord(i);
        if (slot.isErased() || slot.isDeleted())
            continue;
        const auto& refr = slot.get();
        if (refr.formId != 0)
            loadedRefFormIds.insert(refr.formId);
    }

    for (int i = 0; i < refrColl.size(); ++i)
    {
        const auto& slot = refrColl.getRecord(i);
        if (slot.isErased() || slot.isDeleted())
            continue;
        const auto& refr = slot.get();
        const QString recId = recordDisplayId(refr.editorId, refr.formId);

        if (canCheckDisk && refr.baseId != 0 && !reportedMissingBaseFormIds.contains(refr.baseId))
        {
            const QString modelPath = data->getModelPathForFormId(refr.baseId).trimmed();
            if (!modelPath.isEmpty()
                && modelPath.endsWith(QLatin1String(".nif"), Qt::CaseInsensitive)
                && !assetFileExistsOnDisk(modelPath, cleanDataDir, QStringLiteral("meshes")))
            {
                reportedMissingBaseFormIds.insert(refr.baseId);
                results.append(WarningItem{
                    Message::Warning,
                    QStringLiteral("Missing Mesh"),
                    QStringLiteral("Missing NIF mesh for placed REFR '%1': %2").arg(recId, modelPath),
                    recId,
                    QStringLiteral("Check loose files under %1/meshes/ or extract from BSA/BA2 archive.")
                        .arg(cleanDataDir),
                    modelPath
                });
            }
        }

        for (const RawSubRecord& sub : refr.rawSubRecords)
        {
            if (sub.name == NAME('XTEL') && sub.data.size() >= 4)
            {
                quint32 targetRefFormId = 0;
                std::memcpy(&targetRefFormId, sub.data.constData(), sizeof(targetRefFormId));
                if (targetRefFormId != 0 && !loadedRefFormIds.contains(targetRefFormId))
                {
                    const QString targetHex = QString::number(targetRefFormId, 16)
                                                  .rightJustified(8, QLatin1Char('0'))
                                                  .toUpper();
                    results.append(WarningItem{
                        Message::Error,
                        QStringLiteral("Broken Door Link"),
                        QStringLiteral("DOOR XTEL teleport target REFR 0x%1 not found in loaded references.")
                            .arg(targetHex),
                        recId,
                        QStringLiteral("Verify the target door reference exists in the loaded plugin/masters and is not deleted."),
                        QString()
                    });
                }
                break;
            }
        }
    }

    // Empty / missing NPC display names.
    const auto& npcColl = data->getNpcCollection();
    for (int i = 0; i < npcColl.size(); ++i)
    {
        const auto& slot = npcColl.getRecord(i);
        if (slot.isErased() || slot.isDeleted())
            continue;
        const auto& npc = slot.get();
        if (npc.fullName.trimmed().isEmpty())
        {
            const QString recId = recordDisplayId(npc.editorId, npc.formId);
            results.append(WarningItem{
                Message::Warning,
                QStringLiteral("Missing NPC Name"),
                QStringLiteral("NPC '%1' has an empty display name (FULL).").arg(recId),
                recId,
                QStringLiteral("Set a player-visible display name on the NPC record."),
                QString()
            });
        }
    }

    // Missing audio paths when specified on SOUN records.
    if (canCheckDisk)
    {
        const auto& sounColl = data->getSounCollection();
        for (int i = 0; i < sounColl.size(); ++i)
        {
            const auto& slot = sounColl.getRecord(i);
            if (slot.isErased() || slot.isDeleted())
                continue;
            const auto& soun = slot.get();
            const QString soundPath = soun.soundFile.trimmed();
            if (!soundPath.isEmpty()
                && !assetFileExistsOnDisk(soundPath, cleanDataDir, QStringLiteral("sound")))
            {
                const QString recId = recordDisplayId(soun.editorId, soun.formId);
                results.append(WarningItem{
                    Message::Warning,
                    QStringLiteral("Missing Audio"),
                    QStringLiteral("Missing audio file for SOUN '%1': %2").arg(recId, soundPath),
                    recId,
                    QStringLiteral("Check loose files under %1/sound/ or extract from BSA/BA2 archive.")
                        .arg(cleanDataDir),
                    soundPath
                });
            }
        }
    }

    return results;
}

void WarningsDockWidget::onScanAssets()
{
    if (mScanData)
        setWarningItems(scanProjectAssets(mScanData, mScanDataDir));
    else
        emit scanAssetsRequested();
}

void WarningsDockWidget::applyFilters()
{
    const QString query = mFilterEdit ? mFilterEdit->text().trimmed() : QString();
    const QString selectedCategory = (mCategoryFilter && mCategoryFilter->currentIndex() > 0)
        ? mCategoryFilter->currentData().toString()
        : QString();

    for (int row = 0; row < mTable->rowCount(); ++row)
    {
        auto* levelItem = mTable->item(row, 0);
        auto* msgItem = mTable->item(row, 1);
        auto* recItem = mTable->item(row, 2);
        const int lvl = levelItem ? levelItem->data(kRoleLevel).toInt() : 0;
        const QString category = levelItem ? levelItem->data(kRoleCategory).toString() : QString();
        const bool isScanItem = levelItem ? levelItem->data(kRoleIsScanItem).toBool() : false;

        bool matchSev = true;
        if (mSeverityFilter == 1)
            matchSev = (lvl == Message::Error || lvl == Message::Critical);
        else if (mSeverityFilter == 2)
            matchSev = (lvl == Message::Warning);
        else if (mSeverityFilter == 3)
            matchSev = isScanItem;

        bool matchCat = selectedCategory.isEmpty() || (category == selectedCategory);

        bool matchText = query.isEmpty()
            || (msgItem && msgItem->text().contains(query, Qt::CaseInsensitive))
            || (recItem && recItem->text().contains(query, Qt::CaseInsensitive))
            || category.contains(query, Qt::CaseInsensitive);

        mTable->setRowHidden(row, !(matchSev && matchCat && matchText));
    }
}

void WarningsDockWidget::onExport()
{
    if (mStoredMessages.isEmpty())
    {
        QMessageBox::information(this, tr("Export Report"),
            tr("No validation messages to export.\nRun Validate first."));
        return;
    }

    const QString path = QFileDialog::getSaveFileName(this, tr("Export Validation Report"),
        QString(), tr("Tab-Separated Report (*.tsv *.txt);;All Files (*)"));
    if (path.isEmpty())
        return;

    if (ReportExport::exportMessages(path, mStoredMessages))
    {
        QMessageBox::information(this, tr("Export Report"),
            tr("Report written to:\n%1\n\n%2 message(s)").arg(path).arg(mStoredMessages.size()));
    }
    else
    {
        QMessageBox::warning(this, tr("Export Report"),
            tr("Could not write the report file."));
    }
}
