#include "objectwindowdialog.hpp"
#include "../widgets/iconhelper.hpp"
#include <QToolButton>
#include <QSplitter>
#include <QTableView>
#include <QSortFilterProxyModel>
#include <QAbstractTableModel>
#include <QHeaderView>
#include <QStandardItemModel>
#include <QTimer>
#include <QSignalBlocker>
#include <QSet>


#include "livesyncdialog.hpp"
#include "assethistorydialog.hpp"
#include "preferencesdialog.hpp"
#include "../../model/tools/assetresolver.hpp"
#include "../../model/tools/blenderbridge.hpp"

#include "scripteditordialog.hpp"

#include <QJsonArray>
#include "useinfodialog.hpp"
#include "../../model/window/objectwindow.hpp"
#include "../../model/tools/objectwindowfilter.hpp"
#include "../../model/world/data.hpp"
#include "../../model/world/collection.hpp"
#include "../../model/world/idcollection.hpp"
#include "../../model/tools/editrecordcommand.hpp"
#include "../../model/tools/addrecordcommand.hpp"
#include "../../model/tools/blankrecordfactory.hpp"
#include "../../model/tools/recordpaste.hpp"
#include "../../model/world/idtable.hpp"
#include "../../model/tools/undostack.hpp"
#include "../../view/messageboxhelper.hpp"
#include "qtformdialogmanager.hpp"
#include "referencebatchdialog.hpp"
#include "npcrecorddatawidget.hpp"
#include "racedatawidget.hpp"
#include "wthrdatawidget.hpp"
#include "sounddatawidget.hpp"
#include "classdatawidget.hpp"
#include "celldatawidget.hpp"
#include "dialdatawidget.hpp"
#include "infodatawidget.hpp"
#include "questdatawidget.hpp"
#include "globvar_editor.hpp"
#include "creatureeditor.hpp"
#include "packdatawidget.hpp"
#include "worldspacedatawidget.hpp"
#include "locationdatawidget.hpp"
#include "factdatawidget.hpp"
#include "hazddatawidget.hpp"
#include "regndatawidget.hpp"
#include "scenetimelinewidget.hpp"
#include "navmesheditordialog.hpp"
#include "rawsubrecordwidget.hpp"
#include "tes3recorddatawidget.hpp"
#include "../../model/tools/navmeshtoolkit.hpp"
#include <QInputDialog>
#include "../../libs/files/esm/tactrecord.hpp"
#include "../../libs/files/esm/gmst.hpp"

#include "../../model/world/ckid.hpp"

// Record table filter by model-directory folder. Text filtering already
// happens in ObjectWindowModel, so rows stay 1:1 with the category's visible
// records and every proxy -> source row mapping in the dialog stays a
// visible-record index.
class RecordFolderProxyModel : public QSortFilterProxyModel
{
public:
    static constexpr int kModelColumn = 3;

    using QSortFilterProxyModel::QSortFilterProxyModel;

    const QString& folder() const { return mFolder; }
    void setFolder(const QString& folder)
    {
        if (folder == mFolder)
            return;
        mFolder = folder;
        invalidateFilter();
    }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override
    {
        if (!mFolder.isEmpty())
        {
            const QString dir = ObjectWindowModel::modelFolder(
                sourceModel()->index(sourceRow, kModelColumn, sourceParent).data().toString());
            const bool inFolder = mFolder == ObjectWindowModel::NoFolder
                ? dir.isEmpty()
                : dir == mFolder || dir.startsWith(mFolder + QLatin1Char('/'));
            if (!inFolder)
                return false;
        }
        return QSortFilterProxyModel::filterAcceptsRow(sourceRow, sourceParent);
    }

    bool lessThan(const QModelIndex& source_left, const QModelIndex& source_right) const override
    {
        if (source_left.column() == 1 && source_right.column() == 1)
        {
            bool ok1 = false, ok2 = false;
            quint32 fid1 = source_left.data().toString().toUInt(&ok1, 16);
            quint32 fid2 = source_right.data().toString().toUInt(&ok2, 16);
            if (ok1 && ok2)
                return fid1 < fid2;
        }
        const QString leftStr = source_left.data().toString();
        const QString rightStr = source_right.data().toString();
        return QString::compare(leftStr, rightStr, Qt::CaseInsensitive) < 0;
    }

private:
    QString mFolder;
};

// Left-tree node roles (QStandardItemModel built by rebuildNav/rebuildFolders).
enum NavKind { NavGroup, NavCategory, NavFolder };
constexpr int kNavKindRole = Qt::UserRole + 1;
constexpr int kNavCategoryRole = Qt::UserRole + 2; // flat category id
constexpr int kNavFolderRole = Qt::UserRole + 3;   // lowercase folder path

class ObjectRecordTableModel : public QAbstractTableModel
{
public:
    explicit ObjectRecordTableModel(ObjectWindowModel* sourceModel, QObject* parent = nullptr)
        : QAbstractTableModel(parent), mSourceModel(sourceModel), mCategoryId(-1) {}

    void setSourceModel(ObjectWindowModel* sourceModel)
    {
        beginResetModel();
        mSourceModel = sourceModel;
        endResetModel();
    }

    void setCategory(int categoryId)
    {
        beginResetModel();
        mCategoryId = categoryId;
        mGroupCategoryIds.clear();
        mGroupName.clear();
        mGroupRows.clear();
        endResetModel();
    }

    void setGroup(const QString& groupName, const QVector<int>& categoryIds)
    {
        beginResetModel();
        mCategoryId = -1;
        mGroupName = groupName;
        mGroupCategoryIds.clear();
        QSet<int> seen;
        for (int cid : categoryIds)
        {
            if (cid >= 0 && !seen.contains(cid))
            {
                seen.insert(cid);
                mGroupCategoryIds.append(cid);
            }
        }
        rebuildGroupRowsLocked();
        endResetModel();
    }

    void refresh()
    {
        beginResetModel();
        if (mCategoryId < 0 && !mGroupCategoryIds.isEmpty())
            rebuildGroupRowsLocked();
        endResetModel();
    }

    int categoryId() const { return mCategoryId; }
    bool isGroupMode() const { return mCategoryId < 0 && !mGroupCategoryIds.isEmpty(); }
    const QString& groupName() const { return mGroupName; }
    const QVector<int>& groupCategories() const { return mGroupCategoryIds; }

    bool resolveRow(int sourceRow, int& outCategoryId, int& outVisibleRow) const
    {
        if (!mSourceModel || sourceRow < 0)
            return false;
        if (mCategoryId >= 0)
        {
            if (sourceRow >= mSourceModel->getRecordCountForCategory(mCategoryId))
                return false;
            outCategoryId = mCategoryId;
            outVisibleRow = sourceRow;
            return true;
        }
        if (sourceRow < mGroupRows.size())
        {
            outCategoryId = mGroupRows[sourceRow].first;
            outVisibleRow = mGroupRows[sourceRow].second;
            return true;
        }
        return false;
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        if (parent.isValid() || !mSourceModel)
            return 0;
        if (mCategoryId >= 0)
            return mSourceModel->getRecordCountForCategory(mCategoryId);
        return mGroupRows.size();
    }

    int columnCount(const QModelIndex& /*parent*/ = QModelIndex()) const override
    {
        return 4;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return QVariant();
        switch (section)
        {
        case 0: return QStringLiteral("Editor ID");
        case 1: return QStringLiteral("Form ID");
        case 2: return QStringLiteral("Type");
        case 3: return QStringLiteral("Model");
        default: return QVariant();
        }
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!index.isValid() || !mSourceModel || role != Qt::DisplayRole)
            return QVariant();

        int catId = -1;
        int visRow = -1;
        if (!resolveRow(index.row(), catId, visRow))
            return QVariant();

        switch (index.column())
        {
        case 0: return mSourceModel->getVisibleRecordEditorId(catId, visRow);
        case 1: return mSourceModel->getVisibleRecordFormId(catId, visRow);
        case 2: {
            int typeId = mSourceModel->getCategoryType(catId);
            return (typeId == CkId::Type_None) ? QStringLiteral("-") : CkId(static_cast<CkId::Type>(typeId)).getTypeName();
        }
        case 3: return mSourceModel->getVisibleRecordModelPath(catId, visRow);
        default: return QVariant();
        }
    }

    Qt::ItemFlags flags(const QModelIndex& index) const override
    {
        if (!index.isValid())
            return Qt::NoItemFlags;
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
    }

    QStringList mimeTypes() const override
    {
        return { QStringLiteral("application/x-openck-record"), QStringLiteral("text/plain") };
    }

    QMimeData* mimeData(const QModelIndexList& indexes) const override
    {
        if (indexes.isEmpty() || !mSourceModel)
            return nullptr;
        int catId = -1;
        int visRow = -1;
        if (!resolveRow(indexes.first().row(), catId, visRow))
            return nullptr;
        int actualIndex = mSourceModel->getRecordActualIndex(catId, visRow);
        QModelIndex srcIdx = mSourceModel->getRecordIndexModel(catId, actualIndex);
        if (srcIdx.isValid())
            return mSourceModel->mimeData({srcIdx});
        return nullptr;
    }

    int mModelActualIndex(int visibleRow) const
    {
        if (!mSourceModel || mCategoryId < 0)
            return visibleRow;
        return mSourceModel->getRecordActualIndex(mCategoryId, visibleRow);
    }

private:
    void rebuildGroupRowsLocked()
    {
        mGroupRows.clear();
        if (!mSourceModel)
            return;
        int total = 0;
        for (int cid : mGroupCategoryIds)
            total += mSourceModel->getRecordCountForCategory(cid);
        mGroupRows.reserve(total);
        for (int cid : mGroupCategoryIds)
        {
            const int count = mSourceModel->getRecordCountForCategory(cid);
            for (int r = 0; r < count; ++r)
                mGroupRows.append({cid, r});
        }
    }

    ObjectWindowModel* mSourceModel;
    int mCategoryId;
    QVector<int> mGroupCategoryIds;
    QString mGroupName;
    QVector<QPair<int, int>> mGroupRows;
};

#include "../../../libs/files/esm/effectshaderrecord.hpp"
#include "../../../libs/files/esm/imagespacerecord.hpp"
#include "../../../libs/files/esm/scenrecord.hpp"
#include "lcrteditor.hpp"
#include "logger.hpp"
#include "../../model/tools/blenderlauncher.hpp"
#include "nifpreviewdialog.hpp"
#include "nifcomparisondialog.hpp"
#include "../../../libs/files/esm/glob.hpp"
#include "../../../libs/files/esm/gmst.hpp"
#include "../../../libs/files/esm/packagerecord.hpp"
#include "../../../libs/files/esm/classrecord.hpp"
#include "../../../libs/files/esm/factrecord.hpp"
#include "../../../libs/files/esm/perkrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"
#include "../../../libs/files/esm/locationrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/cellreferencedata.hpp"
#include "../../../libs/files/esm/sounrecord.hpp"
#include "../../../libs/files/esm/wthrrecord.hpp"
#include "../../../libs/files/esm/materialrecord.hpp"
#include "../../../libs/files/esm/creaturerecord.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/weaprecord.hpp"
#include "../../../libs/files/esm/armorrecord.hpp"
#include "../../../libs/files/esm/spellrecord.hpp"
#include "../../../libs/files/esm/magicrecord.hpp"
#include "../../../libs/files/esm/questrecord.hpp"
#include "../../../libs/files/esm/dialrecord.hpp"
#include "../../../libs/files/esm/inforecord.hpp"
#include "../../../libs/files/esm/treerecord.hpp"
#include "../../../libs/files/esm/alchrecord.hpp"
#include "../../../libs/files/esm/ingrrecord.hpp"
#include "../../../libs/files/esm/bookrecord.hpp"
#include "../../../libs/files/esm/miscrecord.hpp"
#include "../../../libs/files/esm/contrecord.hpp"
#include "../../../libs/files/esm/enchrecord.hpp"
#include "../../../libs/files/esm/actirecord.hpp"
#include "../../../libs/files/esm/statrecord.hpp"
#include "../../../libs/files/esm/racerecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/ammorecord.hpp"
#include "../../../libs/files/esm/aniorecord.hpp"
#include "../../../libs/files/esm/apparatusrecord.hpp"
#include "../../../libs/files/esm/actorvalueinforecord.hpp"
#include "../../../libs/files/esm/birthsignrecord.hpp"
#include "../../../libs/files/esm/climaterecord.hpp"
#include "../../../libs/files/esm/clothrecord.hpp"
#include "../../../libs/files/esm/constructibleobjectrecord.hpp"
#include "../../../libs/files/esm/combatstylerecord.hpp"
#include "../../../libs/files/esm/doorrecord.hpp"
#include "../../../libs/files/esm/effectshaderrecord.hpp"
#include "../../../libs/files/esm/explosionrecord.hpp"
#include "../../../libs/files/esm/eyesrecord.hpp"
#include "../../../libs/files/esm/florrecord.hpp"
#include "../../../libs/files/esm/formlistrecord.hpp"
#include "../../../libs/files/esm/furnrecord.hpp"
#include "../../../libs/files/esm/grassrecord.hpp"
#include "../../../libs/files/esm/hairrecord.hpp"
#include "../../../libs/files/esm/idleanimationrecord.hpp"
#include "../../../libs/files/esm/idlemarkerrecord.hpp"
#include "../../../libs/files/esm/imagespacerecord.hpp"
#include "../../../libs/files/esm/keymrecord.hpp"
#include "../../../libs/files/esm/keywordrecord.hpp"
#include "../../../libs/files/esm/lighrecord.hpp"
#include "../../../libs/files/esm/loadscreenrecord.hpp"
#include "../../../libs/files/esm/lvlcreaturerecord.hpp"
#include "../../../libs/files/esm/lvlistrecord.hpp"
#include "../../../libs/files/esm/lvspellrecord.hpp"
#include "../../../libs/files/esm/messagerecord.hpp"
#include "../../../libs/files/esm/msttrecord.hpp"
#include "../../../libs/files/esm/navmrecord.hpp"
#include "../../../libs/files/esm/noterecord.hpp"
#include "../../../libs/files/esm/outfitrecord.hpp"
#include "../../../libs/files/esm/projectilerecord.hpp"
#include "../../../libs/files/esm/regionrecord.hpp"
#include "../../../libs/files/esm/roadrecord.hpp"
#include "../../../libs/files/esm/scriptrecord.hpp"
#include "../../../libs/files/esm/scrollrecord.hpp"
#include "../../../libs/files/esm/shaderparticlerecord.hpp"
#include "../../../libs/files/esm/slgmrecord.hpp"
#include "../../../libs/files/esm/soundmarkerrecord.hpp"
#include "../../../libs/files/esm/staticcollectionrecord.hpp"
#include "../../../libs/files/esm/texturesetrecord.hpp"
#include "../../../libs/files/esm/waterecord.hpp"

#include "../../model/tools/formcomponentsresolver.hpp"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QAction>
#include <QMessageBox>
#include <utility>
#include <QInputDialog>
#include <QSettings>
#include <QFileDialog>

namespace {

// Maps a loaded game to the OBScript catalog flavor used for diagnostics.
QString flavorNameFor(GameId game)
{
    switch (game)
    {
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition:
        return QStringLiteral("Skyrim Special Edition");
    case Game_Skyrim:
        return QStringLiteral("Skyrim");
    case Game_Oblivion:
        return QStringLiteral("Oblivion");
    case Game_Morrowind:
        return QStringLiteral("Morrowind");
    case Game_FalloutNewVegas:
        return QStringLiteral("Fallout New Vegas");
    case Game_Fallout4:
        return QStringLiteral("Fallout 4");
    case Game_Starfield:
        return QStringLiteral("Starfield");
    case Game_None:
    case Game_Fallout3:
    case Game_NumGames:
        break;
    }
    return QStringLiteral("Unknown");
}


template <typename RecordType>
void openTransactionalForm(Data* data, const QString& formIdKey,
    const QString& recordType, const Collection<RecordType>& collection,
    int index, RecordType& record, QWidget* parent)
{
    Q_UNUSED(record);
    auto* mutableCollection = const_cast<Collection<RecordType>*>(&collection);
    // A session owns a working copy of the whole record. The dialog's property
    // grid and any registered custom data widget both edit that copy, so
    // nothing reaches the live record until OK pushes one undo command for the
    // lot, and Cancel throws it away.
    auto session = std::make_unique<openck::TypedRecordEditSession<RecordType>>(
        mutableCollection, index, data ? data->getUndoStack() : nullptr,
        QStringLiteral("Edit %1").arg(recordType));
    openck::QtFormDialogManager::instance().openOrFocus(
        formIdKey, recordType, std::move(session), parent, data);
}

}

ObjectWindowDialog::ObjectWindowDialog(Data* data, QWidget* parent)
    : QWidget(parent),
      mData(data),
      mModel(nullptr),
      mTreeView(nullptr),
      mFilterEdit(nullptr),
      mSavedFilterCombo(nullptr),
      mColumnLayoutCombo(nullptr),
      mEditButton(nullptr),
      mDeleteButton(nullptr),
      mCloneButton(nullptr),
      mStatusLabel(nullptr),
      mContextMenu(nullptr)
{
    setWindowTitle("Object Window");
    setupUI();

    static bool factoriesRegistered = false;
    if (!factoriesRegistered)
    {
        factoriesRegistered = true;
        using namespace openck;
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("NPC_"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new NpcRecordDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("RACE"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new RaceDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("WTHR"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new WthrDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("SOUN"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new SoundDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("CLAS"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new ClassDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("DIAL"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new DialDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("INFO"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new InfoDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("QUST"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new QuestDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("FACT"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new FactDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("HAZD"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new HazdDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("REGN"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new RegnDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("CREA"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new CreatureDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("PACK"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new PackDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("WRLD"),
            [this](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new WorldspaceDataWidget(recPtr, comps, mData, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("LCTN"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new LocationDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("CELL"),
            [](FormComponents* comps, void* recPtr, QWidget* parent) -> QWidget* {
                return new CellDataWidget(recPtr, comps, parent);
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("EFSH"),
            [](FormComponents*, void* recPtr, QWidget* parent) -> QWidget* {
                auto* w = new RawSubrecordWidget(parent);
                if (auto* rec = static_cast<EfshRecord*>(recPtr))
                    w->setSubrecords(rec->rawSubRecords);
                return w;
            });
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("IMGS"),
            [](FormComponents*, void* recPtr, QWidget* parent) -> QWidget* {
                auto* w = new RawSubrecordWidget(parent);
                if (auto* rec = static_cast<ImgsRecord*>(recPtr))
                    w->setSubrecords(rec->rawSubRecords);
                return w;
            });
        // SCEN is deliberately registered only once, as a read-only view of the
        // raw subrecords. It previously had a second, later registration for a
        // timeline widget that overwrote this one, and that widget only ever
        // edited a vector it owned itself — the phases were never read from or
        // written back to the record, so it looked editable and silently
        // discarded every change. registerFactory() now logs a warning on
        // replacement so that failure cannot happen quietly again.
        //
        // The phase timeline is still not persisted, and deliberately so: the
        // PHDA layout is unverified. A byte scan of Skyrim.esm, Dawnguard.esm,
        // Dragonborn.esm and HearthFires.esm (329 MB, 9,143 SCEN records) found
        // no PHDA subrecords at all, so there is no real phase data anywhere on
        // this machine to check an encoding against. Writing guessed bytes into
        // a user's scene would be worse than offering no editor. The notice
        // below says so rather than leaving the user to wonder.
        QtFormDialogManager::instance().registerFactory(
            QStringLiteral("SCEN"),
            [](FormComponents*, void* recPtr, QWidget* parent) -> QWidget* {
                auto* container = new QWidget(parent);
                auto* layout = new QVBoxLayout(container);
                layout->setContentsMargins(0, 0, 0, 0);
                auto* notice = new QLabel(
                    tr("Scene phases (PHDA) are shown below as stored bytes. "
                       "They cannot be edited yet: the on-disk layout has not "
                       "been validated against real data."), container);
                notice->setWordWrap(true);
                layout->addWidget(notice);
                auto* raw = new RawSubrecordWidget(container);
                if (auto* rec = static_cast<ScenRecord*>(recPtr))
                    raw->setSubrecords(rec->rawSubRecords);
                layout->addWidget(raw, 1);
                return container;
            });
        for (NAME code : Data::tes3MappedCodes())
        {
            QtFormDialogManager::instance().registerFactory(
                QStringLiteral("T3:") + nameToQString(code),
                [](FormComponents* comps, void* recPtr,
                   QWidget* parent) -> QWidget* {
                    return new Tes3RecordDataWidget(recPtr, comps, parent);
                });
        }
    }
}

ObjectWindowDialog::~ObjectWindowDialog()
{
}

void ObjectWindowDialog::setupUI()
{
    setMinimumSize(320, 300);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);

    // Compact Option C single-row filter bar + Filters/Columns popover menus
    auto* filterLayout = new QHBoxLayout();
    filterLayout->setSpacing(4);
    mFilterEdit = new QLineEdit(this);
    mFilterEdit->setPlaceholderText("Filter Editor ID or Form ID...");
    mFilterEdit->setClearButtonEnabled(true);
    filterLayout->addWidget(mFilterEdit, 1);

    // Keep legacy combos parented (hidden) so saved-filter / column-layout slots stay 100% compatible
    mSavedFilterCombo = new QComboBox(this);
    mSavedFilterCombo->setVisible(false);
    mColumnLayoutCombo = new QComboBox(this);
    mColumnLayoutCombo->setVisible(false);

    auto* filtersBtn = new QToolButton(this);
    filtersBtn->setIcon(openck::IconHelper::icon(QStringLiteral("filter")));
    filtersBtn->setText(tr("Filters"));
    filtersBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    filtersBtn->setPopupMode(QToolButton::InstantPopup);
    filtersBtn->setToolTip(tr("Saved filters & .filter files"));
    auto* filtersMenu = new QMenu(filtersBtn);
    connect(filtersMenu, &QMenu::aboutToShow, this, [this, filtersMenu]() {
        filtersMenu->clear();
        QAction* saveAct = filtersMenu->addAction(tr("Save Current Filter..."));
        connect(saveAct, &QAction::triggered, this, &ObjectWindowDialog::saveFilter);
        QAction* delAct = filtersMenu->addAction(tr("Delete Selected Saved Filter"));
        connect(delAct, &QAction::triggered, this, &ObjectWindowDialog::deleteSavedFilter);
        filtersMenu->addSeparator();
        QAction* loadFileAct = filtersMenu->addAction(tr("Load .filter File..."));
        connect(loadFileAct, &QAction::triggered, this, &ObjectWindowDialog::loadFilterFile);
        QAction* saveFileAct = filtersMenu->addAction(tr("Save .filter File..."));
        connect(saveFileAct, &QAction::triggered, this, &ObjectWindowDialog::saveFilterFile);
        if (mSavedFilterCombo && mSavedFilterCombo->count() > 1)
        {
            filtersMenu->addSeparator();
            for (int i = 1; i < mSavedFilterCombo->count(); ++i)
            {
                const QString name = mSavedFilterCombo->itemText(i);
                QAction* presetAct = filtersMenu->addAction(name);
                connect(presetAct, &QAction::triggered, this, [this, i]() {
                    mSavedFilterCombo->setCurrentIndex(i);
                    loadFilter();
                });
            }
        }
    });
    filtersBtn->setMenu(filtersMenu);
    filterLayout->addWidget(filtersBtn);

    auto* columnsBtn = new QToolButton(this);
    columnsBtn->setIcon(openck::IconHelper::icon(QStringLiteral("columns")));
    columnsBtn->setText(tr("Columns"));
    columnsBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    columnsBtn->setPopupMode(QToolButton::InstantPopup);
    columnsBtn->setToolTip(tr("Column layouts"));
    auto* columnsMenu = new QMenu(columnsBtn);
    connect(columnsMenu, &QMenu::aboutToShow, this, [this, columnsMenu]() {
        columnsMenu->clear();
        QAction* saveAct = columnsMenu->addAction(tr("Save Column Layout..."));
        connect(saveAct, &QAction::triggered, this, &ObjectWindowDialog::saveColumnLayout);
        QAction* delAct = columnsMenu->addAction(tr("Delete Selected Column Layout"));
        connect(delAct, &QAction::triggered, this, &ObjectWindowDialog::deleteColumnLayout);
        if (mColumnLayoutCombo && mColumnLayoutCombo->count() > 1)
        {
            columnsMenu->addSeparator();
            for (int i = 1; i < mColumnLayoutCombo->count(); ++i)
            {
                const QString name = mColumnLayoutCombo->itemText(i);
                QAction* layoutAct = columnsMenu->addAction(name);
                connect(layoutAct, &QAction::triggered, this, [this, i]() {
                    mColumnLayoutCombo->setCurrentIndex(i);
                    loadColumnLayout();
                });
            }
        }
    });
    columnsBtn->setMenu(columnsMenu);
    filterLayout->addWidget(columnsBtn);

    mainLayout->addLayout(filterLayout);

    mModel = new ObjectWindowModel(this);
    mModel->setData(mData);

    // Two-pane horizontal split: Left = Category Tree, Right = Record Table (Dialog 122)
    mSplitter = new QSplitter(Qt::Horizontal, this);

    auto* leftPane = new QWidget(mSplitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);

    mTreeView = new QTreeView(leftPane);
    mTreeView->setAlternatingRowColors(true);
    mTreeView->setSelectionMode(QAbstractItemView::SingleSelection);
    mTreeView->setRootIsDecorated(true);
    mTreeView->setHeaderHidden(true);
    mTreeView->setContextMenuPolicy(Qt::CustomContextMenu);
    mTreeView->setEditTriggers(QAbstractItemView::NoEditTriggers);

    mNavModel = new QStandardItemModel(this);
    mTreeView->setModel(mNavModel);

    leftLayout->addWidget(mTreeView, 1);
    mSplitter->addWidget(leftPane);

    auto* rightPane = new QWidget(mSplitter);
    auto* rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(0, 0, 0, 0);

    mRecordTable = new QTableView(rightPane);
    mRecordTable->setAlternatingRowColors(true);
    mRecordTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mRecordTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    mRecordTable->verticalHeader()->setVisible(false);
    mRecordTable->setSortingEnabled(true);
    mRecordTable->setContextMenuPolicy(Qt::CustomContextMenu);
    mRecordTable->setDragEnabled(true);
    mRecordTable->setDragDropMode(QAbstractItemView::DragOnly);

    mRecordTableModel = new ObjectRecordTableModel(mModel, this);
    mRecordProxyModel = new RecordFolderProxyModel(this);
    mRecordProxyModel->setSourceModel(mRecordTableModel);
    mRecordProxyModel->setFilterCaseSensitivity(Qt::CaseInsensitive);
    mRecordProxyModel->setFilterKeyColumn(-1);
    mRecordTable->setModel(mRecordProxyModel);

    mRecordTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    mRecordTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    mRecordTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    mRecordTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);

    rightLayout->addWidget(mRecordTable, 1);
    mSplitter->addWidget(rightPane);

    mSplitter->setSizes({220, 680});
    mainLayout->addWidget(mSplitter, 1);

    auto* buttonLayout = new QHBoxLayout();
    buttonLayout->setSpacing(4);

    mStatusLabel = new QLabel(this);
    mStatusLabel->setProperty("role", "muted");
    buttonLayout->addWidget(mStatusLabel, 1);

    mAddButton = new QPushButton("Add...", this);
    mAddButton->setToolTip("Create a new record of the selected category");
    buttonLayout->addWidget(mAddButton);

    mEditButton = new QPushButton("Edit...", this);
    mEditButton->setToolTip("Edit the selected record");
    buttonLayout->addWidget(mEditButton);

    mCloneButton = new QPushButton("Clone", this);
    mCloneButton->setToolTip("Clone the selected record");
    buttonLayout->addWidget(mCloneButton);

    mDeleteButton = new QPushButton("Delete", this);
    mDeleteButton->setToolTip("Delete the selected record");
    buttonLayout->addWidget(mDeleteButton);

    mainLayout->addLayout(buttonLayout);

    auto applyFilterNow = [this]() {
        if (mModel)
            mModel->applyFilter(mFilterEdit->text());
        // If no specific category is selected yet (or All Forms is highlighted),
        // default into All Forms group mode so typing immediately shows matches.
        if (mRecordTableModel && mRecordTableModel->categoryId() < 0
            && mRecordTableModel->groupCategories().isEmpty()
            && mNavModel && mNavModel->rowCount() > 0)
        {
            const QModelIndex allIdx = mNavModel->index(0, 0);
            if (mTreeView && !mTreeView->currentIndex().isValid())
                mTreeView->setCurrentIndex(allIdx);
            QVector<int> cats;
            for (int r = 0; r < mNavModel->rowCount(allIdx); ++r)
                cats.append(mNavModel->index(r, 0, allIdx).data(kNavCategoryRole).toInt());
            mRecordTableModel->setGroup(allIdx.data(Qt::DisplayRole).toString(), cats);
        }
        else if (mRecordTableModel)
        {
            mRecordTableModel->refresh();
        }
        updateStatus();
    };
    auto* filterDebounce = new QTimer(this);
    filterDebounce->setSingleShot(true);
    filterDebounce->setInterval(180);
    connect(filterDebounce, &QTimer::timeout, this, applyFilterNow);
    connect(mFilterEdit, &QLineEdit::textChanged, this, [this, filterDebounce, applyFilterNow](const QString&) {
        if (mFilterEdit->hasFocus())
            filterDebounce->start();
        else
        {
            filterDebounce->stop();
            applyFilterNow();
        }
    });
    connect(mSavedFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
        this, &ObjectWindowDialog::loadFilter);
    refreshSavedFilters();

    connect(mEditButton, &QPushButton::clicked, this, &ObjectWindowDialog::editSelected);
    connect(mDeleteButton, &QPushButton::clicked, this, &ObjectWindowDialog::deleteSelected);
    connect(mCloneButton, &QPushButton::clicked, this, &ObjectWindowDialog::cloneSelected);
    connect(mAddButton, &QPushButton::clicked, this, &ObjectWindowDialog::addRecordInSelectedCategory);
    connect(mColumnLayoutCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
        this, &ObjectWindowDialog::loadColumnLayout);
    refreshColumnLayouts();

    mRefreshTimer = new QTimer(this);
    mRefreshTimer->setSingleShot(true);
    mRefreshTimer->setInterval(150);
    connect(mRefreshTimer, &QTimer::timeout, this, [this]() {
        mRecordTableModel->refresh();
        refreshNav();
    });
    connect(mModel, &QAbstractItemModel::layoutChanged, this, [this]() {
        mRecordTableModel->refresh();
        refreshNav();
    });
    connect(mModel, &QAbstractItemModel::modelReset, this, [this]() { rebuildNav(); });
    // Deferred-master categories fill in time slices; coalesce into one refresh.
    connect(mModel, &QAbstractItemModel::rowsInserted, mRefreshTimer, qOverload<>(&QTimer::start));
    connect(mModel, &QAbstractItemModel::dataChanged, mRefreshTimer, qOverload<>(&QTimer::start));

    connect(mTreeView, &QTreeView::expanded, this, [this](const QModelIndex& navIdx) {
        const QModelIndex src = navToSource(navIdx);
        if (mModel->canFetchMore(src))
            mModel->fetchMore(src);
    });
    connect(mTreeView, &QTreeView::doubleClicked, this, &ObjectWindowDialog::onDoubleClick);
    connect(mTreeView->selectionModel(), &QItemSelectionModel::currentChanged, this,
        [this](const QModelIndex& current, const QModelIndex&) {
            const QModelIndex src = navToSource(current);
            updateAddButton(src);
            if (!current.isValid())
                return;
            if (current.data(kNavKindRole).toInt() == NavGroup)
            {
                QVector<int> catIds;
                const int rows = mNavModel ? mNavModel->rowCount(current) : 0;
                catIds.reserve(rows);
                for (int r = 0; r < rows; ++r)
                    catIds.append(mNavModel->index(r, 0, current).data(kNavCategoryRole).toInt());
                mRecordProxyModel->setFolder(QString());
                mRecordTableModel->setGroup(current.data(Qt::DisplayRole).toString(), catIds);
                rebuildFolders(-1);
                updateStatus();
                return;
            }
            const int cat = current.data(kNavCategoryRole).toInt();
            const bool isFolder = current.data(kNavKindRole).toInt() == NavFolder;
            if (mModel->canFetchMore(src))
                mModel->fetchMore(src);
            mRecordProxyModel->setFolder(isFolder ? current.data(kNavFolderRole).toString() : QString());
            if (mRecordTableModel->categoryId() != cat)
            {
                mRecordTableModel->setCategory(cat);
                rebuildFolders(cat);
                QStandardItem* catItem = mCategoryItems.value(cat, nullptr);
                if (catItem && catItem->rowCount())
                    mTreeView->expand(catItem->index());
            }
            updateStatus();
        });

    connect(mRecordTable->selectionModel(), &QItemSelectionModel::currentChanged, this,
        [this](const QModelIndex& current, const QModelIndex&) {
            if (!current.isValid() || !mRecordProxyModel || !mRecordTableModel || !mModel)
                return;
            QModelIndex srcIdx = mRecordProxyModel->mapToSource(current);
            int cat = -1;
            int visibleRow = -1;
            if (mRecordTableModel->resolveRow(srcIdx.row(), cat, visibleRow)) {
                int actualIndex = mModel->getRecordActualIndex(cat, visibleRow);
                QString eid = mModel->getVisibleRecordEditorId(cat, visibleRow);
                emit recordSelected(cat, actualIndex, eid);
            }
        });

    connect(mRecordTable, &QTableView::doubleClicked, this, [this](const QModelIndex& proxyIdx) {
        if (!proxyIdx.isValid() || !mRecordProxyModel || !mRecordTableModel || !mModel)
            return;
        QModelIndex srcIdx = mRecordProxyModel->mapToSource(proxyIdx);
        int cat = -1;
        int visibleRow = -1;
        if (mRecordTableModel->resolveRow(srcIdx.row(), cat, visibleRow)) {
            int actualIndex = mModel->getRecordActualIndex(cat, visibleRow);
            QString eid = mModel->getVisibleRecordEditorId(cat, visibleRow);
            emit recordSelected(cat, actualIndex, eid);
            emit recordFitToWindow();
            editSelected();
        }
    });

    connect(mRecordTable, &QTableView::customContextMenuRequested, this, [this](const QPoint& pos) {
        QModelIndex proxyIdx = mRecordTable->indexAt(pos);
        QModelIndex modelIdx;
        if (proxyIdx.isValid() && mRecordProxyModel && mRecordTableModel && mModel) {
            QModelIndex srcIdx = mRecordProxyModel->mapToSource(proxyIdx);
            int cat = -1;
            int visibleRow = -1;
            if (mRecordTableModel->resolveRow(srcIdx.row(), cat, visibleRow)) {
                int actualIndex = mModel->getRecordActualIndex(cat, visibleRow);
                modelIdx = mModel->getRecordIndexModel(cat, actualIndex);
            }
        }
        updateContextMenu(modelIdx);
        mContextMenu->exec(mRecordTable->viewport()->mapToGlobal(pos));
    });

    connect(mTreeView, &QTreeView::customContextMenuRequested, this, [this](const QPoint& pos) {
        updateContextMenu(navToSource(mTreeView->indexAt(pos)));
        mContextMenu->exec(mTreeView->viewport()->mapToGlobal(pos));
    });

    rebuildNav();
    updateContextMenu(QModelIndex());
}

void ObjectWindowDialog::updateContextMenu(const QModelIndex& index)
{
    if (mContextMenu)
    {
        delete mContextMenu;
    }

    mContextMenu = new QMenu();

    if (!index.isValid() || mModel->isRecord(index))
    {
        QList<QModelIndex> selectedIndices = getSelectedIndices();
        int count = selectedIndices.count();

        if (count <= 1)
        {
            QAction* editAction = mContextMenu->addAction(tr("Properties..."));
            editAction->setShortcut(QKeySequence(Qt::Key_Return));
            QAction* duplicateAction = mContextMenu->addAction(tr("Duplicate"));
            duplicateAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
            QAction* deleteAction = mContextMenu->addAction(tr("Delete"));
            deleteAction->setShortcut(QKeySequence(Qt::Key_Delete));

            mContextMenu->addSeparator();

            QAction* useInfoAction = mContextMenu->addAction(tr("Use Info..."));
            useInfoAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
            connect(useInfoAction, &QAction::triggered, this, &ObjectWindowDialog::useInfoSelected);

            QAction* findRenderAction = mContextMenu->addAction(tr("Find in Render Window"));
            connect(findRenderAction, &QAction::triggered, this, &ObjectWindowDialog::findInRenderWindowSelected);

            mContextMenu->addSeparator();

            QAction* copyAction = mContextMenu->addAction(tr("Copy"));
            copyAction->setShortcut(QKeySequence::Copy);
            connect(copyAction, &QAction::triggered, this, &ObjectWindowDialog::copyRecord);

            QAction* cutAction = mContextMenu->addAction(tr("Cut"));
            cutAction->setShortcut(QKeySequence::Cut);
            connect(cutAction, &QAction::triggered, this, &ObjectWindowDialog::cutRecord);

            QAction* pasteAction = mContextMenu->addAction(tr("Paste"));
            pasteAction->setShortcut(QKeySequence::Paste);
            pasteAction->setEnabled(hasClipboardData());
            connect(pasteAction, &QAction::triggered, this, &ObjectWindowDialog::pasteRecord);

            mContextMenu->addSeparator();

            connect(editAction, &QAction::triggered, this, &ObjectWindowDialog::editSelected);
            connect(duplicateAction, &QAction::triggered, this, &ObjectWindowDialog::cloneSelected);
            connect(deleteAction, &QAction::triggered, this, &ObjectWindowDialog::deleteSelected);

            // Add "Open in Blender" for records with 3D models
            int categoryId = getSelectedCategoryId(index);
            CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
            
            bool hasModel = (type == CkId::Type_Weap_ || type == CkId::Type_Armor_ ||
                           type == CkId::Type_Stat_ || type == CkId::Type_Tree_ ||
                           type == CkId::Type_Mstt_ || type == CkId::Type_Acti_ ||
                           type == CkId::Type_Misc_ || type == CkId::Type_Book_ ||
                           type == CkId::Type_Ingr_ || type == CkId::Type_Alch_ ||
                           type == CkId::Type_Cont_ || type == CkId::Type_Door_ ||
                           type == CkId::Type_Furn_ || type == CkId::Type_Flor_ ||
                           type == CkId::Type_Ligh_);
            
            if (hasModel) {
                QAction* blenderAction = mContextMenu->addAction("Open in Blender...");
                connect(blenderAction, &QAction::triggered, this, &ObjectWindowDialog::openInBlender);

                QAction* liveSyncAction = mContextMenu->addAction("Open in Blender (Live Sync)...");
                liveSyncAction->setToolTip(
                    "Open the mesh, skeleton and collision in Blender and watch "
                    "what you save back into the plugin");
                connect(liveSyncAction, &QAction::triggered, this, &ObjectWindowDialog::openInBlenderLiveSync);

                QAction* historyAction = mContextMenu->addAction("Asset Version History / Revert...");
                historyAction->setToolTip(
                    "View NIF and Blender snapshots, compare changes in 3D, or revert to an earlier backup");
                connect(historyAction, &QAction::triggered, this, &ObjectWindowDialog::openAssetHistory);

                QAction* previewAction = mContextMenu->addAction("Preview NIF...");
                connect(previewAction, &QAction::triggered, this, &ObjectWindowDialog::previewNif);

                QAction* compareAction = mContextMenu->addAction("Compare NIFs...");
                connect(compareAction, &QAction::triggered, this, &ObjectWindowDialog::compareNifs);
            }
        }

        if (count > 1)
        {
            QAction* batchSetIdAction = mContextMenu->addAction(
                QString("Set EditorID for %1 records...").arg(count));
            QAction* batchDuplicateAction = mContextMenu->addAction(
                QString("Duplicate %1 records...").arg(count));

            connect(batchSetIdAction, &QAction::triggered, this, &ObjectWindowDialog::batchSetEditorId);
            connect(batchDuplicateAction, &QAction::triggered, this, &ObjectWindowDialog::batchDuplicateIds);

            // Reference batch actions apply to selected REFR records.
            bool allRefr = true;
            for (const QModelIndex& idx : selectedIndices)
            {
                if (!idx.isValid() || !mModel->isRecord(idx)) { allRefr = false; break; }
                int cat = mModel->getCategoryIndex(idx);
                if (mModel->getCategoryType(cat) != static_cast<int>(CkId::Type_Refr_))
                {
                    allRefr = false;
                    break;
                }
            }
            if (allRefr)
            {
                QAction* batchRefAction = mContextMenu->addAction(
                    QString("Batch Actions on %1 References...").arg(count));
                connect(batchRefAction, &QAction::triggered, this, &ObjectWindowDialog::batchReferenceActions);
            }
        }
    }
    else
    {
        int categoryId = getSelectedCategoryId(index);
        CkId::Type type = categoryId >= 0
            ? static_cast<CkId::Type>(mModel->getCategoryType(categoryId))
            : CkId::Type_None;
        if (BlankRecordFactory::supports(mData->getCollectionByType(type)))
        {
            QAction* addAction = mContextMenu->addAction("Add Record...");
            connect(addAction, &QAction::triggered, this, &ObjectWindowDialog::addRecordInSelectedCategory);
        }

        QAction* collapseAllAction = mContextMenu->addAction("Collapse All");
        QAction* expandAllAction = mContextMenu->addAction("Expand All");

        connect(collapseAllAction, &QAction::triggered, mTreeView, &QTreeView::collapseAll);
        connect(expandAllAction, &QAction::triggered, mTreeView, &QTreeView::expandAll);
    }
}
QModelIndex ObjectWindowDialog::navToSource(const QModelIndex& navIndex) const
{
    if (!navIndex.isValid() || !mModel)
        return QModelIndex();
    if (navIndex.data(kNavKindRole).toInt() == NavGroup)
        return mModel->index(navIndex.row(), 0);
    return mModel->getCategoryIndexModel(navIndex.data(kNavCategoryRole).toInt());
}

void ObjectWindowDialog::rebuildNav()
{
    mCategoryItems.clear();
    mNavModel->clear();
    mRecordProxyModel->setFolder(QString());
    mRecordTableModel->setCategory(-1);
    for (int g = 0; g < mModel->rowCount(); ++g)
    {
        const QModelIndex groupIdx = mModel->index(g, 0);
        auto* groupItem = new QStandardItem(mModel->data(groupIdx).toString());
        groupItem->setData(NavGroup, kNavKindRole);
        for (int c = 0; c < mModel->rowCount(groupIdx); ++c)
        {
            const QModelIndex catIdx = mModel->index(c, 0, groupIdx);
            const int cat = mModel->getCategoryIndex(catIdx);
            auto* catItem = new QStandardItem(mModel->data(catIdx).toString());
            catItem->setData(NavCategory, kNavKindRole);
            catItem->setData(cat, kNavCategoryRole);
            groupItem->appendRow(catItem);
            mCategoryItems.insert(cat, catItem);
        }
        mNavModel->appendRow(groupItem);
    }
    if (mNavModel->rowCount() > 0 && mTreeView && mTreeView->selectionModel())
    {
        const QModelIndex allIdx = mNavModel->index(0, 0);
        mTreeView->setCurrentIndex(allIdx);
        QVector<int> catIds;
        for (int r = 0; r < mNavModel->rowCount(allIdx); ++r)
            catIds.append(mNavModel->index(r, 0, allIdx).data(kNavCategoryRole).toInt());
        mRecordTableModel->setGroup(allIdx.data(Qt::DisplayRole).toString(), catIds);
    }
    updateStatus();
}

void ObjectWindowDialog::refreshNav()
{
    const auto setText = [](QStandardItem* item, const QString& text) {
        if (item->text() != text)
            item->setText(text);
    };
    for (int g = 0; g < mNavModel->rowCount(); ++g)
        setText(mNavModel->item(g), mModel->data(mModel->index(g, 0)).toString());
    for (auto it = mCategoryItems.cbegin(); it != mCategoryItems.cend(); ++it)
        setText(it.value(), mModel->data(mModel->getCategoryIndexModel(it.key())).toString());
    rebuildFolders(mRecordTableModel->categoryId());
}

void ObjectWindowDialog::rebuildFolders(int categoryId)
{
    QStandardItem* catItem = mCategoryItems.value(categoryId, nullptr);
    // The selection model is the tree's own; silence it so removing the
    // selected folder does not re-enter the category/folder switch.
    QSignalBlocker blocker(mTreeView->selectionModel());

    for (auto it = mCategoryItems.cbegin(); it != mCategoryItems.cend(); ++it)
        if (it.value() != catItem && it.value()->rowCount())
            it.value()->removeRows(0, it.value()->rowCount());
    if (!catItem)
        return;

    QSet<QString> expanded;
    const std::function<void(QStandardItem*)> collect = [&](QStandardItem* parent) {
        for (int r = 0; r < parent->rowCount(); ++r)
        {
            QStandardItem* child = parent->child(r);
            if (mTreeView->isExpanded(child->index()))
                expanded.insert(child->data(kNavFolderRole).toString());
            collect(child);
        }
    };
    collect(catItem);
    catItem->removeRows(0, catItem->rowCount());

    QHash<QString, QStandardItem*> byPath;
    for (const ModelFolder& f : mModel->getModelFolders(categoryId))
    {
        const int slash = f.path.lastIndexOf(QLatin1Char('/'));
        QStandardItem* parent = slash <= 0 ? catItem : byPath.value(f.path.left(slash), catItem);
        auto* item = new QStandardItem(QStringLiteral("%1 (%2)").arg(f.name).arg(f.count));
        item->setData(NavFolder, kNavKindRole);
        item->setData(categoryId, kNavCategoryRole);
        item->setData(f.path, kNavFolderRole);
        parent->appendRow(item);
        byPath.insert(f.path, item);
    }
    for (const QString& path : expanded)
        if (QStandardItem* item = byPath.value(path, nullptr))
            mTreeView->expand(item->index());

    const QString selected = mRecordProxyModel->folder();
    if (!selected.isEmpty())
    {
        if (QStandardItem* item = byPath.value(selected, nullptr))
            mTreeView->setCurrentIndex(item->index());
        else
        {
            mRecordProxyModel->setFolder(QString());
            mTreeView->setCurrentIndex(catItem->index());
        }
    }
    mTreeView->viewport()->update();
}

void ObjectWindowDialog::updateStatus()
{
    if (!mStatusLabel)
        return;
    if (mRecordTableModel && mRecordTableModel->isGroupMode())
    {
        mStatusLabel->setText(tr("%1: %2 records")
            .arg(mRecordTableModel->groupName())
            .arg(mRecordProxyModel->rowCount()));
        return;
    }
    const int cat = mRecordTableModel->categoryId();
    if (cat < 0)
    {
        mStatusLabel->clear();
        return;
    }
    QString where = mModel->getCategoryName(cat);
    if (!mRecordProxyModel->folder().isEmpty())
        where += QLatin1Char('/') + (mRecordProxyModel->folder() == ObjectWindowModel::NoFolder
                                         ? tr("(no folder)") : mRecordProxyModel->folder());
    const int visibleCount = mRecordProxyModel->rowCount();
    if (visibleCount == 0 && mFilterEdit && !mFilterEdit->text().trimmed().isEmpty())
    {
        mStatusLabel->setText(tr("%1: 0 matches — select 'All Forms' to search all categories").arg(where));
        return;
    }
    mStatusLabel->setText(tr("%1: %2 records").arg(where).arg(visibleCount));
}

void ObjectWindowDialog::updateAddButton(const QModelIndex& index)
{
    bool enabled = false;
    if (index.isValid() && mModel && !mModel->isRecord(index))
    {
        int categoryId = getSelectedCategoryId(index);
        if (categoryId >= 0)
        {
            CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
            enabled = BlankRecordFactory::supports(mData->getCollectionByType(type));
        }
    }
    if (mAddButton)
        mAddButton->setEnabled(enabled);
}

void ObjectWindowDialog::addRecordInSelectedCategory()
{
    if (!mData || !mModel)
        return;
    const QModelIndex index = mTreeView ? navToSource(mTreeView->currentIndex()) : QModelIndex();
    if (!index.isValid() || mModel->isRecord(index))
        return;

    int categoryId = getSelectedCategoryId(index);
    if (categoryId < 0)
        return;
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    if (type == CkId::Type_Glob_)
    {
        GlobalVariable newGlob;
        newGlob.blank();
        newGlob.editorId = QStringLiteral("new");

        GlobVarEditor editor(mData, &newGlob, this);
        if (editor.exec() != QDialog::Accepted)
            return;
        if (newGlob.editorId.isEmpty())
            return;

        auto& coll = mData->getGlobCollection();
        if (coll.searchId(newGlob.editorId) >= 0)
        {
            QMessageBox::warning(this, "Add Global",
                QString("A global named '%1' already exists.").arg(newGlob.editorId));
            return;
        }

        const int indexInColl = coll.getAppendIndex(newGlob.editorId, type);
        Record<GlobalVariable> rec(State_ModifiedOnly, nullptr, &newGlob);
        IdTable* table = qobject_cast<IdTable*>(mData->getTableModel(type));
        if (table)
        {
            mData->getUndoStack()->push(
                new AddRecordCommand(table, &coll, indexInColl, rec,
                    QString("Add Global: %1").arg(newGlob.editorId)));
        }
        else
        {
            coll.appendRecord(rec, type);
        }
        LOG_INFO(QString("Added global '%1'").arg(newGlob.editorId));
        return;
    }

    if (type == CkId::Type_Gmst)
    {
        bool ok = false;
        const QString editorId = QInputDialog::getText(this, "Add Game Setting",
            "Editor ID for the new game setting:", QLineEdit::Normal, "sNewSetting", &ok);
        if (!ok || editorId.trimmed().isEmpty())
            return;
        const QString finalId = editorId.trimmed();

        auto& coll = mData->getGameSettings();
        if (coll.searchId(finalId) >= 0)
        {
            QMessageBox::warning(this, "Add Game Setting",
                QString("A game setting named '%1' already exists.").arg(finalId));
            return;
        }

        GameSetting gs;
        gs.blank();
        gs.editorId = finalId;
        try
        {
            gs.formId = mData->createNewRecord(CkId::Type_Gmst, finalId);
        }
        catch (const std::exception&)
        {
            gs.formId = 0;
        }

        const int indexInColl = coll.getAppendIndex(finalId, type);
        Record<GameSetting> rec(State_ModifiedOnly, nullptr, &gs);
        IdTable* table = qobject_cast<IdTable*>(mData->getTableModel(type));
        if (table)
        {
            mData->getUndoStack()->push(
                new AddRecordCommand(table, &coll, indexInColl, rec,
                    QString("Add Game Setting: %1").arg(finalId)));
        }
        else
        {
            coll.appendRecord(rec, type);
        }
        LOG_INFO(QString("Added game setting '%1'").arg(finalId));
        return;
    }

    BaseCollection* blankCollection = mData->getCollectionByType(type);
    if (BlankRecordFactory::supports(blankCollection))
    {
        bool ok = false;
        const QString editorId = QInputDialog::getText(this, tr("Add Record"),
            tr("Editor ID for the new record:"), QLineEdit::Normal, "new", &ok).trimmed();
        if (!ok || editorId.isEmpty()) return;

        BaseCollection* collection = mData->getCollectionByType(type);
        if (!collection || collection->searchId(editorId) >= 0)
        {
            QMessageBox::warning(this, tr("Add Record"),
                tr("A record with Editor ID '%1' already exists.").arg(editorId));
            return;
        }

        quint32 formId = 0;
        try
        {
            formId = mData->createNewRecord(type, editorId);
        }
        catch (const std::exception& e)
        {
            QMessageBox::warning(this, tr("Add Record"),
                tr("Could not allocate a form ID: %1").arg(QString::fromUtf8(e.what())));
            return;
        }

        auto record = BlankRecordFactory::create(blankCollection, editorId, formId);
        auto* table = qobject_cast<IdTable*>(mData->getTableModel(type));
        if (!record || !table || !mData->getUndoStack())
        {
            QMessageBox::warning(this, tr("Add Record"), tr("The record could not be created."));
            return;
        }
        mData->getUndoStack()->push(new AddRecordCommand(table, collection,
            collection->getAppendIndex(editorId, type), *record,
            QString("Add record: %1").arg(editorId)));
        LOG_INFO(QString("Added record '%1' with FormID 0x%2")
            .arg(editorId).arg(formId, 8, 16, QChar('0')));
        return;
    }

    QMessageBox::information(this, "Add Record",
        "Adding records of this type from the Object Window is not supported yet.");
}

void ObjectWindowDialog::editSelected()
{
    QModelIndex index = currentIndex();
    if (!index.isValid())
        return;

    if (!mModel->isRecord(index))
    {
        onDoubleClick(mTreeView->currentIndex());
        return;
    }

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        if (type != CkId::Type_None)
        {
            BaseCollection* coll = mData->getCollectionByType(type);
            if (coll && recordIndex >= 0 && recordIndex < coll->size())
            {
                const NAME code = Data::recordNameForType(type);
                const QString recordType = QStringLiteral("T3:") + nameToQString(code);
                // The Morrowind route only holds a BaseCollection, so it cannot
                // name the record type. resolveEditSession() uses the same
                // record-type list as resolveComponents() to build a typed
                // session anyway, which keeps the edit on the undo stack and
                // gives the dialog a working copy instead of the live record.
                std::unique_ptr<openck::RecordEditSession> session;
                if (resolveEditSession(coll, recordIndex, mData->getUndoStack(),
                                       QStringLiteral("Edit %1").arg(recordType), session))
                {
                    quint32 formId = coll->getFormId(recordIndex);
                    QString formIdKey = formId != 0
                        ? QStringLiteral("0x%1").arg(formId, 8, 16, QChar('0'))
                        : QStringLiteral("%1|%2").arg(editorId, QStringLiteral("0"));
                    openck::QtFormDialogManager::instance().openOrFocus(
                        formIdKey, recordType, std::move(session), this, mData);
                    return;
                }
            }
        }
        QMessageBox::information(this, "Edit Record",
            QString("Record '%1' cannot be opened for editing because its data is not available.")
                .arg(editorId));
        return;
    }

    switch (type)
    {
    case CkId::Type_Scpt_:
    {
        auto& collection = mData->getScptCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ScriptRecord& rec = record.get();
            ScriptRecord originalState = rec;

            // Script names in this plugin power the cross-script resolver;
            // the flavor picks which native catalog the diagnostics use.
            QStringList scriptNames;
            for (int i = 0; i < collection.size(); ++i)
            {
                const QString otherId = collection.getRecord(i).get().editorId;
                if (otherId != rec.editorId)
                {
                    scriptNames.append(otherId);
                }
            }

            ScriptEditorDialog dlg(rec.editorId, rec.scriptText,
                                   flavorNameFor(mData->getPaths().gameId),
                                   scriptNames, this);
            if (dlg.exec() == QDialog::Accepted)
            {
                ScriptRecord editedState = originalState;
                editedState.scriptText = dlg.scriptText();
                if (mData->getUndoStack())
                {
                    EditRecordCommand<ScriptRecord>* cmd = new EditRecordCommand<ScriptRecord>(&collection, recordIndex, originalState, editedState,
                        "Edit Script: " + editedState.editorId);
                    cmd && cmd->hasChanged() ? mData->getUndoStack()->push(cmd) : delete cmd;
                }
                else
                {
                    record.setModified(editedState);
                }
            }
        }
        break;
    }
    case CkId::Type_Npc_:
    {
        auto& collection = mData->getNpcCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            NpcRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("NPC_"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Crea_:
    {
        auto& collection = mData->getCreatureCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            CreatureRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("CREA"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Weap_:
    {
        auto& collection = mData->getWeaponCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            WeaponRecord& weap = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(weap.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("WEAP"), collection,
                recordIndex, weap, this);
        }
        break;
    }
    case CkId::Type_Armor_:
    {
        auto& collection = mData->getArmorCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ArmorRecord& armor = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(armor.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("ARMO"), collection,
                recordIndex, armor, this);
        }
        break;
    }
    case CkId::Type_Spel_:
    {
        auto& collection = mData->getSpellCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            SpellRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("SPEL"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Quest_:
    {
        auto& collection = mData->getQuestCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            QuestRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("QUST"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Glob_:
    {
        auto& collection = mData->getGlobCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            GlobalVariable originalState = collection.getRecord(recordIndex).get();
            GlobalVariable editedState = originalState;
            GlobVarEditor editor(mData, &editedState, this);
            if (editor.exec() == QDialog::Accepted)
            {
                auto& coll = mData->getGlobCollection();
                int idx = coll.searchId(editedState.editorId);
                if (idx >= 0 && mData->getUndoStack())
                {
                    EditRecordCommand<GlobalVariable>* cmd = new EditRecordCommand<GlobalVariable>(&coll, idx, originalState, editedState,
                        "Edit Global: " + editedState.editorId);
                    cmd && cmd->hasChanged() ? mData->getUndoStack()->push(cmd) : delete cmd;
                }
                LOG_INFO(QString("Global '%1' edited").arg(editorId));
            }
        }
        break;
    }
    case CkId::Type_Tree_:
    {
        auto& collection = mData->getTreeCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            TreeRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("TREE"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Stat_:
    {
        auto& collection = mData->getStatCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            StatRecord& stat = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(stat.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("STAT"), collection,
                recordIndex, stat, this);
        }
        break;
    }
    case CkId::Type_Acti_:
    {
        auto& collection = mData->getActiCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ActiRecord& acti = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(acti.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("ACTI"), collection,
                recordIndex, acti, this);
        }
        break;
    }
    case CkId::Type_Misc_:
    {
        auto& collection = mData->getMiscCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            MiscRecord& misc = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(misc.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("MISC"), collection,
                recordIndex, misc, this);
        }
        break;
    }
    case CkId::Type_Alch_:
    {
        auto& collection = mData->getAlchCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            AlchRecord& alch = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(alch.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("ALCH"), collection,
                recordIndex, alch, this);
        }
        break;
    }
    case CkId::Type_Ingr_:
    {
        auto& collection = mData->getIngrCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            IngrRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("INGR"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Book_:
    {
        auto& collection = mData->getBookCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            BookRecord& book = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(book.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("BOOK"), collection,
                recordIndex, book, this);
        }
        break;
    }
    case CkId::Type_Ench_:
    {
        auto& collection = mData->getEnchCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            EnchRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("ENCH"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Cont_:
    {
        auto& collection = mData->getContCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ContRecord& cont = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(cont.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("CONT"), collection,
                recordIndex, cont, this);
        }
        break;
    }
    case CkId::Type_Race_:
    {
        auto& collection = mData->getRaceCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            RaceRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("RACE"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_PerK_:
    {
        auto& collection = mData->getPerkCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            PerkRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("PERK"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Magic_:
    {
        auto& collection = mData->getMagicCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            MagicRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("MGEF"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Pack_:
    {
        auto& collection = mData->getPackCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            PackageRecord& pack = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(pack.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("PACK"),
                collection, recordIndex, pack, this);
        }
        break;
    }
    case CkId::Type_Lcrt_:
    {
        auto& collection = mData->getLcrtCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            LocationRefType originalState = collection.getRecord(recordIndex).get();
            LocationRefType editedState = originalState;
            LcrtEditor editor(mData, &editedState, this);
            if (editor.exec() == QDialog::Accepted)
            {
                auto& coll = mData->getLcrtCollection();
                int idx = coll.searchId(editedState.editorId);
                if (idx >= 0 && mData->getUndoStack())
                {
                    EditRecordCommand<LocationRefType>* cmd = new EditRecordCommand<LocationRefType>(&coll, idx, originalState, editedState,
                        "Edit LocationRef: " + editedState.editorId);
                    cmd && cmd->hasChanged() ? mData->getUndoStack()->push(cmd) : delete cmd;
                }
                LOG_INFO(QString("LocationRef '%1' edited").arg(editorId));
            }
        }
        break;
    }
    case CkId::Type_Class_:
    {
        auto& collection = mData->getClassCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ClassRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("CLAS"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Cel_:
    {
        auto& collection = mData->getCellCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            CellRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("CELL"), collection,
                recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_WRLD_:
    {
        auto& collection = mData->getWorldspaceCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            WorldspaceRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("WRLD"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_LOCT_:
    {
        auto& collection = mData->getLocationCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            LocationRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("LCTN"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Plnt_:
    {
        auto& collection = mData->getPlanetCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            PndRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("PNDT"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Refr_:
    {
        auto& collection = mData->getRefrCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            RefrRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("REFR"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Dial_:
    {
        auto& collection = mData->getDialCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            DialRecord& dial = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(dial.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("DIAL"),
                collection, recordIndex, dial, this);
        }
        break;
    }
    case CkId::Type_Info_:
    {
        auto& collection = mData->getInfoCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            InfoRecord& info = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(info.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("INFO"),
                collection, recordIndex, info, this);
        }
        break;
    }
    case CkId::Type_Fact_:
    {
        auto& collection = mData->getFactCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            FactRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("FACT"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Regn_:
    {
        auto& collection = mData->getRegnCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            RegionRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("REGN"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Hazd_:
    {
        auto& collection = mData->getHazdCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            HazdRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("HAZD"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Soun_:
    {
        auto& collection = mData->getSounCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            SounRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("SOUN"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Wthr_:
    {
        auto& collection = mData->getWthrCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            WthrRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("WTHR"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Ligh_:
    {
        auto& collection = mData->getLighCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            LighRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("LIGH"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Wate_:
    {
        auto& collection = mData->getWateCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            WateRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("WATR"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Navm_:
    {
        auto& collection = mData->getNavmCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            NavmRecord original = record.get();

            NavMeshData navData;
            navData.vertices = original.vertices;
            navData.triangles.reserve(original.triangles.size());
            for (const auto& t : original.triangles)
            {
                NavTriangle nt;
                nt.v0 = t.v0;
                nt.v1 = t.v1;
                nt.v2 = t.v2;
                nt.walkable = (t.flags & 1) != 0;
                if (nt.v0 >= 0 && nt.v0 < navData.vertices.size() &&
                    nt.v1 >= 0 && nt.v1 < navData.vertices.size() &&
                    nt.v2 >= 0 && nt.v2 < navData.vertices.size())
                {
                    const QVector3D a = navData.vertices[nt.v1] - navData.vertices[nt.v0];
                    const QVector3D b = navData.vertices[nt.v2] - navData.vertices[nt.v0];
                    nt.normal = QVector3D::crossProduct(a, b);
                    if (nt.normal.lengthSquared() > 0.0f)
                        nt.normal.normalize();
                }
                navData.triangles.append(nt);
            }

            NavmeshEditorDialog dialog(this);
            dialog.setNavMesh(navData);
            if (dialog.exec() == QDialog::Accepted)
            {
                const NavMeshData edited = dialog.getNavMesh();
                NavmRecord editedRecord = original;
                editedRecord.vertices = edited.vertices;
                editedRecord.triangles.clear();
                editedRecord.triangles.reserve(edited.triangles.size());
                QVector<NavMeshTools::MeshTriangle> meshTriangles;
                meshTriangles.reserve(edited.triangles.size());
                for (const auto& nt : edited.triangles)
                {
                    meshTriangles.append({nt.v0, nt.v1, nt.v2});
                }
                QVector<QVector<int>> adjacency = NavMeshTools::rebuildAdjacency(edited.vertices, meshTriangles);
                for (int ti = 0; ti < edited.triangles.size(); ++ti)
                {
                    const auto& nt = edited.triangles[ti];
                    NavmTriangle t;
                    t.v0 = static_cast<qint16>(nt.v0);
                    t.v1 = static_cast<qint16>(nt.v1);
                    t.v2 = static_cast<qint16>(nt.v2);
                    t.flags = nt.walkable ? 1 : 0;
                    if (ti < adjacency.size())
                    {
                        const auto& adj = adjacency[ti];
                        t.edge0 = adj.size() > 0 ? static_cast<qint16>(adj[0]) : -1;
                        t.edge1 = adj.size() > 1 ? static_cast<qint16>(adj[1]) : -1;
                        t.edge2 = adj.size() > 2 ? static_cast<qint16>(adj[2]) : -1;
                    }
                    editedRecord.triangles.append(t);
                }

                auto& coll = mData->getNavmCollection();
                int idx = coll.searchId(original.editorId);
                if (idx >= 0 && mData->getUndoStack())
                {
                    EditRecordCommand<NavmRecord>* cmd = new EditRecordCommand<NavmRecord>(
                        &coll, idx, original, editedRecord,
                        "Edit Navmesh: " + original.editorId);
                    cmd && cmd->hasChanged() ? mData->getUndoStack()->push(cmd) : delete cmd;
                }
                LOG_INFO(QString("Navmesh '%1' edited").arg(original.editorId));
            }
        }
        break;
    }
    case CkId::Type_Efsh_:
    {
        auto& collection = mData->getEfshCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            EfshRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("EFSH"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Imgs_:
    {
        auto& collection = mData->getImgsCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ImgsRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("IMGS"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Scen_:
    {
        auto& collection = mData->getScenCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            ScenRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("SCEN"),
                collection, recordIndex, rec, this);
        }
        break;
    }
    case CkId::Type_Tact_:
    {
        auto& collection = mData->getTactCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            TactRecord& tact = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(tact.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QStringLiteral("TACT"), collection,
                recordIndex, tact, this);
        }
        break;
    }
    case CkId::Type_Gmst:
    {
        auto& collection = mData->getGameSettings();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            GameSetting original = collection.getRecord(recordIndex).get();
            QString currentVal = original.value.getData().toString();
            bool ok = false;
            QString newVal = QInputDialog::getText(this, tr("Edit Game Setting: %1").arg(original.editorId),
                tr("Value:"), QLineEdit::Normal, currentVal, &ok);
            if (ok && newVal != currentVal)
            {
                GameSetting edited = original;
                switch (original.value.getType())
                {
                case Var_Bool:
                    edited.value.setBool(newVal == "1" || newVal.compare("true", Qt::CaseInsensitive) == 0);
                    break;
                case Var_Short:
                    edited.value.setShort(static_cast<quint16>(newVal.toUShort()));
                    break;
                case Var_Int:
                case Var_Long:
                    edited.value.setInt(newVal.toUInt());
                    break;
                case Var_Float:
                    edited.value.setFloat(newVal.toFloat());
                    break;
                case Var_String:
                default:
                    edited.value.setString(newVal);
                    break;
                }
                auto* cmd = new EditRecordCommand<GameSetting>(&collection, recordIndex, original, edited,
                    "Edit GMST: " + original.editorId);
                if (cmd->hasChanged() && mData->getUndoStack())
                    mData->getUndoStack()->push(cmd);
                else
                    delete cmd;
            }
        }
        break;
    }
    case CkId::Type_Material_:
    {
        auto& collection = mData->getMaterialCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            auto& record = collection.getRecord(recordIndex);
            MaterialRecord& rec = record.get();
            QString formIdKey = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
            openTransactionalForm(mData, formIdKey, QString(), collection,
                recordIndex, rec, this);
        }
        break;
    }
    default:
    {
        if (type != CkId::Type_None)
        {
            BaseCollection* coll = mData->getCollectionByType(type);
            if (coll && recordIndex >= 0 && recordIndex < coll->size())
            {
                const QString recordType = nameToQString(Data::recordNameForType(type));
                std::unique_ptr<openck::RecordEditSession> session;
                if (resolveEditSession(coll, recordIndex, mData->getUndoStack(),
                                       QStringLiteral("Edit %1").arg(recordType), session))
                {
                    quint32 formId = coll->getFormId(recordIndex);
                    QString formIdKey = formId != 0
                        ? QStringLiteral("0x%1").arg(formId, 8, 16, QChar('0'))
                        : QStringLiteral("%1|%2").arg(editorId, QStringLiteral("0"));
                    openck::QtFormDialogManager::instance().openOrFocus(
                        formIdKey, recordType, std::move(session), this, mData);
                    break;
                }
            }
        }
        QMessageBox::information(this, "Edit Record",
            QString("Record '%1' cannot be opened for editing because its data is not available.")
                .arg(editorId));
        break;
    }
    }
}
void ObjectWindowDialog::deleteSelected()
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    auto result = QMessageBox::question(this, "Delete Record",
        QString("Are you sure you want to delete '%1'?\n\nThis action can be undone with Ctrl+Z.").arg(editorId),
        QMessageBox::Yes | QMessageBox::No);

    if (result == QMessageBox::Yes)
    {
        if (mData->removeRecord(type, editorId))
        {
            LOG_INFO(QString("Record '%1' deleted").arg(editorId));
            mModel->setData(mData);
        }
        else
        {
            QMessageBox::warning(this, "Delete Failed",
                QString("Could not delete '%1'.").arg(editorId));
        }
    }
}

void ObjectWindowDialog::filterChanged(const QString& text)
{
    if (mModel)
    {
        mModel->applyFilter(text);
    }
}

void ObjectWindowDialog::refreshSavedFilters()
{
    if (!mSavedFilterCombo) return;

    const int current = mSavedFilterCombo->currentIndex();
    const QString selectedName = (current >= 0)
        ? mSavedFilterCombo->itemText(current) : QString();

    mSavedFilterCombo->blockSignals(true);
    mSavedFilterCombo->clear();
    mSavedFilterCombo->addItem("");

    QSettings settings;
    const QStringList names = settings.childGroups();
    for (const QString& name : names)
    {
        if (name.startsWith(QStringLiteral("SavedFilter/")))
        {
            mSavedFilterCombo->addItem(name.mid(QStringLiteral("SavedFilter/").size()));
        }
    }

    // Scan for shipped Creation Kit .filter files
    QString filterDir;
    if (mData)
        filterDir = mData->getPaths().dataDir.absolutePath() + QStringLiteral("/DataViews/ObjectWindow/_common");
    if (filterDir.isEmpty() || !QDir(filterDir).exists())
    {
        const QString envData = qEnvironmentVariable("OPENCK_DATA_DIR");
        if (!envData.isEmpty())
            filterDir = envData + QStringLiteral("/DataViews/ObjectWindow/_common");
    }
    if (filterDir.isEmpty() || !QDir(filterDir).exists())
    {
        filterDir = QStringLiteral("C:/XboxGames/Starfield/Content/Data/DataViews/ObjectWindow/_common");
    }

    if (QDir(filterDir).exists())
    {
        const QFileInfoList filterFiles = QDir(filterDir).entryInfoList({ QStringLiteral("*.filter") }, QDir::Files);
        for (const QFileInfo& fi : filterFiles)
        {
            mSavedFilterCombo->addItem(fi.fileName(), fi.absoluteFilePath());
        }
    }

    const int restore = mSavedFilterCombo->findText(selectedName);
    mSavedFilterCombo->setCurrentIndex(restore >= 0 ? restore : 0);
    mSavedFilterCombo->blockSignals(false);
}

void ObjectWindowDialog::saveFilter()
{
    const QString text = mFilterEdit ? mFilterEdit->text() : QString();
    if (text.trimmed().isEmpty())
    {
        QMessageBox::information(this, "Save Filter",
            "Enter filter text before saving.");
        return;
    }

    bool ok = false;
    QString name = QInputDialog::getText(this, "Save Filter",
        "Filter name:", QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    name = name.trimmed();

    QSettings settings;
    settings.setValue(QStringLiteral("SavedFilter/%1/text").arg(name), text);
    settings.sync();
    refreshSavedFilters();
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Saved filter '%1'").arg(name));
    }
    LOG_INFO(QString("Saved Object Window filter '%1'").arg(name));
}

void ObjectWindowDialog::loadFilter()
{
    const int idx = mSavedFilterCombo ? mSavedFilterCombo->currentIndex() : -1;
    if (idx < 0) return;

    const QString filePath = mSavedFilterCombo->itemData(idx).toString();
    const QString name = mSavedFilterCombo->itemText(idx);
    if (name.isEmpty())
    {
        if (mModel) mModel->applyFilter(QString());
        return;
    }

    if (!filePath.isEmpty() && QFile::exists(filePath))
    {
        QFile file(filePath);
        if (file.open(QIODevice::ReadOnly))
        {
            const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
            const ObjectWindowFilter filter = ObjectWindowFilter::fromJson(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()));
            if (mModel)
            {
                mModel->applyObjectFilter(filter);
            }
            if (mStatusLabel)
            {
                mStatusLabel->setText(QString("Loaded filter file '%1' (%2 rules)").arg(name).arg(filter.count()));
            }
            return;
        }
    }

    QSettings settings;
    const QString text = settings.value(
        QStringLiteral("SavedFilter/%1/text").arg(name)).toString();
    if (mFilterEdit && !text.isEmpty())
    {
        mFilterEdit->setText(text);
        if (mModel)
        {
            mModel->applyFilter(text);
        }
        if (mStatusLabel)
        {
            mStatusLabel->setText(QString("Loaded filter '%1'").arg(name));
        }
    }
}

void ObjectWindowDialog::useInfoSelected()
{
    const QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    const QString formIdStr = mModel->getRecordFormId(categoryId, recordIndex);
    const QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);

    bool ok = false;
    quint32 formId = formIdStr.toUInt(&ok, 16);
    if (!ok && formIdStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        formId = formIdStr.mid(2).toUInt(&ok, 16);

    UseInfoDialog dlg(mData, formId, editorId, this);
    connect(&dlg, &UseInfoDialog::referenceDoubleClicked, this, [this](quint32 refrId) {
        selectRecord(QString("0x%1").arg(refrId, 8, 16, QChar('0')));
    });
    dlg.exec();
}

void ObjectWindowDialog::findInRenderWindowSelected()
{
    const QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    const QString formIdStr = mModel->getRecordFormId(categoryId, recordIndex);
    const QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);

    bool ok = false;
    quint32 formId = formIdStr.toUInt(&ok, 16);
    if (!ok && formIdStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        formId = formIdStr.mid(2).toUInt(&ok, 16);

    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
    if (type == CkId::Type_Refr_ || type == CkId::Type_Achr_)
    {
        emit recordSelected(categoryId, recordIndex, editorId);
        return;
    }

    if (mData)
    {
        const auto& refrs = mData->getRefrCollection();
        for (int i = 0; i < refrs.size(); ++i)
        {
            if (refrs.getRecord(i).get().baseId == formId)
            {
                selectRecord(QString("0x%1").arg(refrs.getRecord(i).get().formId, 8, 16, QChar('0')));
                return;
            }
        }
    }
}

void ObjectWindowDialog::deleteSavedFilter()
{
    const QString name = mSavedFilterCombo
        ? mSavedFilterCombo->currentText() : QString();
    if (name.isEmpty()) return;

    QSettings settings;
    settings.remove(QStringLiteral("SavedFilter/%1").arg(name));
    settings.sync();
    refreshSavedFilters();
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Deleted filter '%1'").arg(name));
    }
    LOG_INFO(QString("Deleted Object Window filter '%1'").arg(name));
}

void ObjectWindowDialog::loadFilterFile()
{
    const QString path = QFileDialog::getOpenFileName(this,
        tr("Open Object Window Filter"), QString(),
        tr("Filter files (*.filter);;JSON files (*.json);;All files (*)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        QMessageBox::warning(this, tr("Open Object Window Filter"),
            tr("Could not read %1.").arg(path));
        return;
    }
    const QByteArray data = file.readAll();
    file.close();

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError)
    {
        QMessageBox::warning(this, tr("Open Object Window Filter"),
            tr("The file is not valid JSON: %1")
                .arg(parseError.errorString()));
        return;
    }
    const ObjectWindowFilter filter = ObjectWindowFilter::fromJson(doc.object());
    if (filter.count() == 0)
    {
        QMessageBox::information(this, tr("Open Object Window Filter"),
            tr("The filter file contains no rules."));
        return;
    }

    mModel->applyObjectFilter(filter);
    if (mFilterEdit)
        mFilterEdit->setText(QString());
    if (mStatusLabel)
    {
        mStatusLabel->setText(
            tr("Loaded filter '%1' (%2 rules)")
                .arg(QFileInfo(path).fileName())
                .arg(filter.count()));
    }
    LOG_INFO(QString("Loaded Object Window filter '%1' with %2 rules")
        .arg(path).arg(filter.count()));
}

void ObjectWindowDialog::saveFilterFile()
{
    const ObjectWindowFilter filter = mModel ? mModel->activeObjectFilter() : ObjectWindowFilter();
    if (filter.count() == 0)
    {
        QMessageBox::information(this, tr("Save Object Window Filter"),
            tr("No structured filter is active. Load a .filter file first, then "
               "Save .filter File... to re-export it."));
        return;
    }

    const QString path = QFileDialog::getSaveFileName(this,
        tr("Save Object Window Filter"), QString(),
        tr("Filter files (*.filter);;JSON files (*.json)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        QMessageBox::warning(this, tr("Save Object Window Filter"),
            tr("Could not write %1.").arg(path));
        return;
    }
    const QJsonDocument doc(filter.toJson());
    file.write(doc.toJson(QJsonDocument::Indented));
    file.close();

    if (mStatusLabel)
    {
        mStatusLabel->setText(
            tr("Saved filter '%1' (%2 rules)")
                .arg(QFileInfo(path).fileName())
                .arg(filter.count()));
    }
    LOG_INFO(QString("Saved Object Window filter '%1' with %2 rules")
        .arg(path).arg(filter.count()));
}

QByteArray ObjectWindowDialog::captureColumnState() const
{
    if (mRecordTable && mRecordTable->horizontalHeader())
        return mRecordTable->horizontalHeader()->saveState();
    return mTreeView ? mTreeView->header()->saveState() : QByteArray();
}

void ObjectWindowDialog::applyColumnState(const QByteArray& state)
{
    if (state.isEmpty())
        return;
    if (mRecordTable && mRecordTable->horizontalHeader())
        mRecordTable->horizontalHeader()->restoreState(state);
    else if (mTreeView && mTreeView->header())
        mTreeView->header()->restoreState(state);
}

void ObjectWindowDialog::refreshColumnLayouts()
{
    if (!mColumnLayoutCombo) return;

    const int current = mColumnLayoutCombo->currentIndex();
    const QString selectedName = (current >= 0)
        ? mColumnLayoutCombo->itemText(current) : QString();

    mColumnLayoutCombo->blockSignals(true);
    mColumnLayoutCombo->clear();
    mColumnLayoutCombo->addItem("");

    QSettings settings;
    const QStringList names = settings.childGroups();
    for (const QString& name : names)
    {
        if (name.startsWith(QStringLiteral("ColumnLayout/")))
        {
            mColumnLayoutCombo->addItem(name.mid(QStringLiteral("ColumnLayout/").size()));
        }
    }

    const int restore = mColumnLayoutCombo->findText(selectedName);
    mColumnLayoutCombo->setCurrentIndex(restore >= 0 ? restore : 0);
    mColumnLayoutCombo->blockSignals(false);
}

void ObjectWindowDialog::saveColumnLayout()
{
    if (!mTreeView) return;

    bool ok = false;
    QString name = QInputDialog::getText(this, "Save Column Layout",
        "Layout name:", QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    name = name.trimmed();

    QSettings settings;
    settings.setValue(QStringLiteral("ColumnLayout/%1/state").arg(name),
        captureColumnState());
    settings.sync();
    refreshColumnLayouts();
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Saved column layout '%1'").arg(name));
    }
    LOG_INFO(QString("Saved Object Window column layout '%1'").arg(name));
}

void ObjectWindowDialog::loadColumnLayout()
{
    const QString name = mColumnLayoutCombo
        ? mColumnLayoutCombo->currentText() : QString();
    if (name.isEmpty()) return;

    QSettings settings;
    const QByteArray state = settings.value(
        QStringLiteral("ColumnLayout/%1/state").arg(name)).toByteArray();
    applyColumnState(state);
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Loaded column layout '%1'").arg(name));
    }
}

void ObjectWindowDialog::deleteColumnLayout()
{
    const QString name = mColumnLayoutCombo
        ? mColumnLayoutCombo->currentText() : QString();
    if (name.isEmpty()) return;

    QSettings settings;
    settings.remove(QStringLiteral("ColumnLayout/%1").arg(name));
    settings.sync();
    refreshColumnLayouts();
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Deleted column layout '%1'").arg(name));
    }
    LOG_INFO(QString("Deleted Object Window column layout '%1'").arg(name));
}

void ObjectWindowDialog::cloneSelected()
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    bool ok = false;
    QString newId = QInputDialog::getText(this, "Clone Record",
        QString("New Editor ID for clone of '%1':").arg(editorId),
        QLineEdit::Normal, editorId + "_clone", &ok);

    if (ok && !newId.isEmpty())
    {
        if (mData->cloneRecordWithUndo(type, editorId, newId))
        {
            LOG_INFO(QString("Record '%1' cloned to '%2'").arg(editorId, newId));
            mModel->setData(mData);
        }
        else
        {
            QMessageBox::warning(this, "Clone Failed",
                QString("Could not clone '%1'.\n\nID '%2' may already exist.").arg(editorId, newId));
        }
    }
}

void ObjectWindowDialog::onDoubleClick(const QModelIndex& navIndex)
{
    // Tree rows are groups, categories and folders; records open from the table.
    if (!navIndex.isValid())
        return;
    mTreeView->setExpanded(navIndex, !mTreeView->isExpanded(navIndex));
}

int ObjectWindowDialog::getCategoryType(int categoryId) const
{
    return mModel ? mModel->getCategoryType(categoryId) : 0;
}


QString ObjectWindowDialog::getModelPathForRecord(int categoryId, int recordIndex) const
{
    QString path = mModel ? mModel->getRecordModelPath(categoryId, recordIndex) : QString();
    if (!mData || !mModel)
        return path;

    const bool isDummy = path.isEmpty() || path.contains(QLatin1String("Dummy"), Qt::CaseInsensitive);
    if (!isDummy)
        return path;

    const CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
    if (type == CkId::Type_Weap_)
    {
        const auto& coll = mData->getWeaponCollection();
        if (recordIndex >= 0 && recordIndex < coll.size())
        {
            QString resolved = mData->resolveOmodTemplateModel(coll.getRecord(recordIndex).get().rawSubRecords);
            if (!resolved.isEmpty())
                return resolved;
        }
    }
    else if (type == CkId::Type_Armor_)
    {
        const auto& coll = mData->getArmorCollection();
        if (recordIndex >= 0 && recordIndex < coll.size())
        {
            QString resolved = mData->resolveArmorModel(coll.getRecord(recordIndex).get());
            if (!resolved.isEmpty())
                return resolved;
        }
    }
    return path;
}

QStringList ObjectWindowDialog::getModelPathsForRecord(int categoryId, int recordIndex) const
{
    QStringList paths;
    if (mData && mModel)
    {
        const CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
        if (type == CkId::Type_Weap_)
        {
            const auto& coll = mData->getWeaponCollection();
            if (recordIndex >= 0 && recordIndex < coll.size())
                paths = mData->resolveOmodTemplateModels(coll.getRecord(recordIndex).get().rawSubRecords);
        }
        else if (type == CkId::Type_Armor_)
        {
            const auto& coll = mData->getArmorCollection();
            if (recordIndex >= 0 && recordIndex < coll.size())
                paths = mData->resolveOmodTemplateModels(coll.getRecord(recordIndex).get().rawSubRecords);
        }
    }
    if (paths.isEmpty())
    {
        const QString single = getModelPathForRecord(categoryId, recordIndex);
        if (!single.isEmpty())
            paths.append(single);
    }
    return paths;
}

QString ObjectWindowDialog::resolveModelDiskPath(const QString& modelPath) const
{
    if (modelPath.isEmpty())
        return QString();
    if (QFileInfo::exists(modelPath))
        return modelPath;
    if (mData)
    {
        const QString dataDir = mData->getPaths().dataDir.path();
        if (!dataDir.isEmpty())
        {
            const QString resolved = AssetResolver::resolveOrExtract(modelPath, dataDir);
            if (!resolved.isEmpty() && QFileInfo::exists(resolved))
                return resolved;
        }
    }
    return QString();
}

QString ObjectWindowDialog::ensureBlenderAvailableOrPrompt()
{
    const BlenderLauncher::BlenderInfo info = BlenderLauncher::findBlender();
    if (!info.path.isEmpty())
        return info.path;

    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(tr("Blender Not Configured"));
    box.setText(tr("OpenCK could not locate Blender on this system."));
    box.setInformativeText(tr("Open Preferences > Blender to browse for blender.exe or auto-detect an installation."));
    QPushButton* prefsBtn = box.addButton(tr("Open Preferences..."), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() == prefsBtn)
    {
        PreferencesDialog prefs(this);
        prefs.selectCategory(QStringLiteral("Blender"));
        if (prefs.exec() == QDialog::Accepted)
            return BlenderLauncher::findBlender().path;
    }
    return QString();
}

bool ObjectWindowDialog::resolveSelectedRecordModel(QString& outEditorId,
                                                      int& outCategoryId,
                                                      int& outRecordIndex,
                                                      QString& outResolvedPath)
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return false;

    outCategoryId = mModel->getCategoryIndex(index);
    outRecordIndex = mModel->getRecordIndex(index);
    outEditorId = mModel->getRecordEditorId(outCategoryId, outRecordIndex);

    const QString modelPath = getModelPathForRecord(outCategoryId, outRecordIndex);
    if (modelPath.isEmpty())
    {
        QMessageBox::warning(this, "No Model",
            QString("The record '%1' does not have a 3D model assigned.\n\n"
                    "Please set a model path in the editor first.")
            .arg(outEditorId));
        return false;
    }

    outResolvedPath = resolveModelDiskPath(modelPath);
    if (outResolvedPath.isEmpty())
    {
        QMessageBox::warning(this, "Model Not Found",
            QString("The model file could not be found on disk or in loaded game archives:\n\n%1\n\n"
                    "Please verify the model path and game Data directory.")
            .arg(modelPath));
        return false;
    }
    return true;
}

void ObjectWindowDialog::openInBlender()
{
    QString editorId;
    int categoryId = -1;
    int recordIndex = -1;
    QString resolvedPath;
    if (!resolveSelectedRecordModel(editorId, categoryId, recordIndex, resolvedPath))
        return;

    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
    const QString blenderExe = ensureBlenderAvailableOrPrompt();
    if (blenderExe.isEmpty())
        return;

    if (BlenderLauncher::openInBlender(resolvedPath, blenderExe))
    {
        LOG_INFO(QString("Opened %1 (%2) in Blender: %3")
                     .arg(editorId, CkId(type).getTypeName(), resolvedPath));
    }
    else
    {
        QMessageBox::critical(this, "Blender Error",
            "Failed to open file in Blender.\n\n"
            "Please verify the Blender path under Settings > Preferences > Blender.");
    }
}

void ObjectWindowDialog::openInBlenderLiveSync()
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return;

    const int categoryId = mModel->getCategoryIndex(index);
    const int recordIndex = mModel->getRecordIndex(index);
    const QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    const QString modelPath = getModelPathForRecord(categoryId, recordIndex);

    if (modelPath.isEmpty())
    {
        QMessageBox::warning(this, "No Model",
            QString("The record '%1' does not have a 3D model assigned.\n\n"
                    "Set a model path in the editor first.")
            .arg(editorId));
        return;
    }

    const QString resolvedPath = resolveModelDiskPath(modelPath);
    if (resolvedPath.isEmpty())
    {
        QMessageBox::warning(this, "Model Not Found",
            QString("The record '%1' model file could not be found on disk or in game archives:\n\n%2")
            .arg(editorId, modelPath));
        return;
    }

    const QString blenderExe = ensureBlenderAvailableOrPrompt();
    if (blenderExe.isEmpty())
        return;

    if (!mBlenderBridge)
        mBlenderBridge = std::make_unique<BlenderBridge>(this);

    QString error;
    if (!mBlenderBridge->start(resolvedPath, blenderExe, &error))
    {
        QMessageBox::critical(this, "Blender Live-Sync",
            QString("Could not start the live-sync session for %1:\n\n%2\n\n"
                    "Check Settings > Preferences > Blender for your Blender path and NIF addon.")
            .arg(editorId, error));
        return;
    }

    // Open modelessly so the artist can inspect OpenCK alongside Blender.
    if (!mLiveSyncDialog)
    {
        mLiveSyncDialog = new LiveSyncDialog(mBlenderBridge.get(), this);
        mLiveSyncDialog->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(mLiveSyncDialog, &LiveSyncDialog::assetReverted,
                this, &ObjectWindowDialog::assetReverted);
    }
    else
    {
        mLiveSyncDialog->refresh();
    }
    mLiveSyncDialog->show();
    mLiveSyncDialog->raise();
    mLiveSyncDialog->activateWindow();
    LOG_INFO(QString("Live-sync session started for %1 (%2)")
                 .arg(editorId, resolvedPath));
}

void ObjectWindowDialog::openAssetHistory()
{
    QString editorId;
    int categoryId = -1;
    int recordIndex = -1;
    QString resolvedPath;
    if (!resolveSelectedRecordModel(editorId, categoryId, recordIndex, resolvedPath))
        return;

    AssetHistoryDialog dlg(resolvedPath, editorId, this);
    connect(&dlg, &AssetHistoryDialog::assetReverted, this, &ObjectWindowDialog::assetReverted);
    dlg.exec();
}

void ObjectWindowDialog::previewNif()
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);

    QString modelPath = getModelPathForRecord(categoryId, recordIndex);

    if (modelPath.isEmpty())
    {
        QMessageBox::warning(this, "No Model",
            QString("The record '%1' does not have a 3D model assigned.\n\n"
                    "Please set a model path in the editor first.")
            .arg(editorId));
        return;
    }

    const QString resolvedPath = resolveModelDiskPath(modelPath);
    if (resolvedPath.isEmpty())
    {
        QMessageBox::warning(this, "Model Not Found",
            QString("The model file could not be found on disk or in game archives:\n\n%1\n\n"
                    "Please verify the model path is correct.")
            .arg(modelPath));
        return;
    }

    NifPreviewDialog previewDialog(resolvedPath, this);
    previewDialog.exec();
}

void ObjectWindowDialog::compareNifs()
{
    QModelIndex index1 = currentIndex();
    if (!index1.isValid() || !mModel->isRecord(index1))
        return;

    int categoryId1 = mModel->getCategoryIndex(index1);
    int recordIndex1 = mModel->getRecordIndex(index1);
    QString editorId1 = mModel->getRecordEditorId(categoryId1, recordIndex1);

    QString modelPath1 = getModelPathForRecord(categoryId1, recordIndex1);

    if (modelPath1.isEmpty())
    {
        QMessageBox::warning(this, "No Model",
            QString("The record '%1' does not have a 3D model assigned.\n\n"
                    "Please set a model path in the editor first.")
            .arg(editorId1));
        return;
    }

    const QString resolvedPath1 = resolveModelDiskPath(modelPath1);
    if (resolvedPath1.isEmpty())
    {
        QMessageBox::warning(this, "Model Not Found",
            QString("The model file could not be found on disk or in game archives:\n\n%1\n\n"
                    "Please verify the model path is correct.")
            .arg(modelPath1));
        return;
    }

    QString modelPath2 = QFileDialog::getOpenFileName(this, "Select Second NIF File", "", "NIF Files (*.nif)");
    if (modelPath2.isEmpty())
        return;

    QFileInfo fileInfo2(modelPath2);
    if (!fileInfo2.exists())
    {
        QMessageBox::warning(this, "Model Not Found",
            QString("The second model file could not be found:\n\n%1\n\n"
                    "Please verify the model path is correct.")
            .arg(modelPath2));
        return;
    }

    NifComparisonDialog compareDialog(resolvedPath1, modelPath2, this);
    compareDialog.exec();
}

QModelIndex ObjectWindowDialog::currentIndex() const
{
    if (mRecordTable && mRecordTable->selectionModel() && mRecordProxyModel && mRecordTableModel && mModel)
    {
        QModelIndex current = mRecordTable->selectionModel()->currentIndex();
        if (current.isValid())
        {
            QModelIndex srcIdx = mRecordProxyModel->mapToSource(current);
            int catId = -1;
            int visibleRow = -1;
            if (mRecordTableModel->resolveRow(srcIdx.row(), catId, visibleRow))
            {
                int actualIndex = mModel->getRecordActualIndex(catId, visibleRow);
                return mModel->getRecordIndexModel(catId, actualIndex);
            }
        }
    }
    if (mTreeView && mTreeView->selectionModel())
    {
        return navToSource(mTreeView->selectionModel()->currentIndex());
    }
    return QModelIndex();
}

int ObjectWindowDialog::getSelectedCategoryId(const QModelIndex& index) const
{
    if (!index.isValid() || !mModel) {
        return -1;
    }
    return mModel->getCategoryIndex(index);
}

ObjectWindowDialog::ClipboardRecord ObjectWindowDialog::sClipboardData;
bool ObjectWindowDialog::sHasClipboardData = false;

bool ObjectWindowDialog::hasClipboardData()
{
    return sHasClipboardData;
}

ObjectWindowDialog::ClipboardRecord ObjectWindowDialog::getClipboardData()
{
    return sClipboardData;
}

void ObjectWindowDialog::setClipboardData(const ClipboardRecord& record)
{
    sClipboardData = record;
    sHasClipboardData = true;
}

void ObjectWindowDialog::clearClipboardData()
{
    sHasClipboardData = false;
}

void ObjectWindowDialog::copyRecord()
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->isRecord(index))
        return;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    ClipboardRecord record;
    record.recordType = static_cast<int>(type);
    record.editorId = editorId;
    record.sourceRecordIndex = recordIndex;

    switch (type)
    {
    case CkId::Type_Npc_:
    {
        auto& collection = mData->getNpcCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const NpcRecord& npc = collection.getRecord(recordIndex).get();
            record.formId = npc.formId;
            record.fields["fullName"] = npc.fullName;
            record.fields["level"] = static_cast<int>(npc.level);
            record.fields["health"] = static_cast<double>(npc.health);
            record.fields["magicka"] = static_cast<double>(npc.magicka);
            record.fields["stamina"] = static_cast<double>(npc.stamina);
            record.fields["intelligence"] = static_cast<int>(npc.intelligence);
            record.fields["race"] = static_cast<int>(npc.race);
            record.fields["sex"] = static_cast<int>(npc.sex);
            record.fields["class"] = static_cast<int>(npc.class_);
            record.fields["faction"] = static_cast<int>(npc.faction);
            setClipboardData(record);
            LOG_INFO(QString("NPC '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Weap_:
    {
        auto& collection = mData->getWeaponCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const WeaponRecord& weapon = collection.getRecord(recordIndex).get();
            record.formId = weapon.formId;
            record.fields["damage"] = static_cast<double>(weapon.damage);
            record.fields["speed"] = static_cast<double>(weapon.speed);
            record.fields["reach"] = static_cast<double>(weapon.reach);
            record.fields["weight"] = static_cast<double>(weapon.weight);
            record.fields["value"] = static_cast<int>(weapon.value);
            record.fields["weaponType"] = static_cast<int>(weapon.weaponType);
            setClipboardData(record);
            LOG_INFO(QString("Weapon '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Armor_:
    {
        auto& collection = mData->getArmorCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const ArmorRecord& armor = collection.getRecord(recordIndex).get();
            record.formId = armor.formId;
            record.fields["armorRating"] = static_cast<int>(armor.armorRating);
            record.fields["weight"] = static_cast<double>(armor.weight);
            record.fields["value"] = static_cast<int>(armor.value);
            record.fields["health"] = static_cast<double>(armor.health);
            setClipboardData(record);
            LOG_INFO(QString("Armor '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Spel_:
    {
        auto& collection = mData->getSpellCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const SpellRecord& spell = collection.getRecord(recordIndex).get();
            record.formId = spell.formId;
            record.fields["cost"] = static_cast<int>(spell.cost);
            record.fields["castingSound"] = static_cast<int>(spell.castingSound);
            setClipboardData(record);
            LOG_INFO(QString("Spell '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Quest_:
    {
        auto& collection = mData->getQuestCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const QuestRecord& quest = collection.getRecord(recordIndex).get();
            record.formId = quest.formId;
            record.fields["questName"] = quest.questName;
            record.fields["questDesc"] = quest.questDesc;
            record.fields["questType"] = static_cast<int>(quest.questType);
            record.fields["dialogueView"] = quest.dialogueView;
            setClipboardData(record);
            LOG_INFO(QString("Quest '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Glob_:
    {
        auto& collection = mData->getGlobCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const GlobalVariable& glob = collection.getRecord(recordIndex).get();
            record.fields["value"] = glob.value.getFloat();
            setClipboardData(record);
            LOG_INFO(QString("Global '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Tree_:
    {
        auto& collection = mData->getTreeCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const TreeRecord& tree = collection.getRecord(recordIndex).get();
            record.formId = tree.formId;
            record.fields["modelPath"] = tree.modelPath;
            setClipboardData(record);
            LOG_INFO(QString("Tree '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Stat_:
    {
        auto& collection = mData->getStatCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const StatRecord& stat = collection.getRecord(recordIndex).get();
            record.formId = stat.formId;
            record.fields["modelPath"] = stat.modelPath;
            setClipboardData(record);
            LOG_INFO(QString("Stat '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Acti_:
    {
        auto& collection = mData->getActiCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const ActiRecord& acti = collection.getRecord(recordIndex).get();
            record.formId = acti.formId;
            record.fields["iconPath"] = acti.iconPath;
            record.fields["modelPath"] = acti.modelPath;
            setClipboardData(record);
            LOG_INFO(QString("Acti '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Misc_:
    {
        auto& collection = mData->getMiscCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const MiscRecord& misc = collection.getRecord(recordIndex).get();
            record.formId = misc.formId;
            record.fields["iconPath"] = misc.iconPath;
            record.fields["modelPath"] = misc.modelPath;
            record.fields["weight"] = static_cast<double>(misc.weight);
            record.fields["value"] = static_cast<int>(misc.value);
            setClipboardData(record);
            LOG_INFO(QString("Misc '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Alch_:
    {
        auto& collection = mData->getAlchCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const AlchRecord& alch = collection.getRecord(recordIndex).get();
            record.formId = alch.formId;
            record.fields["iconPath"] = alch.iconPath;
            record.fields["modelPath"] = alch.modelPath;
            record.fields["weight"] = static_cast<double>(alch.weight);
            record.fields["value"] = static_cast<int>(alch.value);
            setClipboardData(record);
            LOG_INFO(QString("Alch '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Ingr_:
    {
        auto& collection = mData->getIngrCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const IngrRecord& ingr = collection.getRecord(recordIndex).get();
            record.formId = ingr.formId;
            record.fields["iconPath"] = ingr.iconPath;
            record.fields["modelPath"] = ingr.modelPath;
            record.fields["weight"] = static_cast<double>(ingr.weight);
            record.fields["value"] = static_cast<int>(ingr.value);
            setClipboardData(record);
            LOG_INFO(QString("Ingr '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Book_:
    {
        auto& collection = mData->getBookCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const BookRecord& book = collection.getRecord(recordIndex).get();
            record.formId = book.formId;
            record.fields["iconPath"] = book.iconPath;
            record.fields["modelPath"] = book.modelPath;
            record.fields["pageCount"] = static_cast<int>(book.pageCount);
            record.fields["pages"] = book.pages;
            setClipboardData(record);
            LOG_INFO(QString("Book '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Ench_:
    {
        auto& collection = mData->getEnchCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const EnchRecord& ench = collection.getRecord(recordIndex).get();
            record.formId = ench.formId;
            record.fields["name"] = ench.name;
            record.fields["costLimit"] = static_cast<int>(ench.costLimit);
            record.fields["charges"] = static_cast<int>(ench.charges);
            record.fields["enchantmentData"] = static_cast<int>(ench.enchantmentData);
            setClipboardData(record);
            LOG_INFO(QString("Ench '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Cont_:
    {
        auto& collection = mData->getContCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const ContRecord& cont = collection.getRecord(recordIndex).get();
            record.formId = cont.formId;
            record.fields["iconPath"] = cont.iconPath;
            record.fields["modelPath"] = cont.modelPath;
            record.fields["contents"] = static_cast<int>(cont.contents);
            record.fields["inventoryControl"] = static_cast<int>(cont.inventoryControl);
            record.fields["weight"] = static_cast<double>(cont.weight);
            record.fields["value"] = static_cast<int>(cont.value);
            setClipboardData(record);
            LOG_INFO(QString("Cont '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Race_:
    {
        auto& collection = mData->getRaceCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const RaceRecord& race = collection.getRecord(recordIndex).get();
            record.formId = race.formId;
            record.fields["raceFlags"] = static_cast<int>(race.raceFlags);
            setClipboardData(record);
            LOG_INFO(QString("Race '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_PerK_:
    {
        auto& collection = mData->getPerkCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const PerkRecord& perk = collection.getRecord(recordIndex).get();
            record.formId = perk.formId;
            record.fields["description"] = perk.description;
            record.fields["requirements"] = perk.requirements;
            record.fields["iconPath"] = perk.iconPath;
            setClipboardData(record);
            LOG_INFO(QString("Perk '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Magic_:
    {
        auto& collection = mData->getMagicCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const MagicRecord& magic = collection.getRecord(recordIndex).get();
            record.formId = magic.formId;
            record.fields["schools"] = static_cast<int>(magic.schools);
            record.fields["damageType"] = static_cast<int>(magic.damageType);
            record.fields["castingSound"] = static_cast<int>(magic.castingSound);
            record.fields["iconPath"] = magic.iconPath;
            record.fields["modelPath"] = magic.modelPath;
            setClipboardData(record);
            LOG_INFO(QString("Magic '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Pack_:
    {
        auto& collection = mData->getPackCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const PackageRecord& pack = collection.getRecord(recordIndex).get();
            record.formId = pack.formId;
            record.fields["packageType"] = static_cast<int>(pack.packageType);
            record.fields["targetType"] = static_cast<int>(pack.targetType);
            setClipboardData(record);
            LOG_INFO(QString("Package '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Lcrt_:
    {
        auto& collection = mData->getLcrtCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const LocationRefType& lcrt = collection.getRecord(recordIndex).get();
            record.formId = 0;
            record.fields["color"] = static_cast<int>(lcrt.color);
            setClipboardData(record);
            LOG_INFO(QString("LocationRef '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Class_:
    {
        auto& collection = mData->getClassCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const ClassRecord& classRec = collection.getRecord(recordIndex).get();
            record.formId = classRec.formId;
            record.fields["className"] = classRec.className;
            record.fields["description"] = classRec.description;
            record.fields["serviceFlags"] = static_cast<int>(classRec.serviceFlags);
            record.fields["iconPath"] = classRec.iconPath;
            setClipboardData(record);
            LOG_INFO(QString("Class '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Cel_:
    {
        auto& collection = mData->getCellCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const CellRecord& cellRec = collection.getRecord(recordIndex).get();
            record.formId = cellRec.formId;
            record.fields["editorId"] = cellRec.editorId;
            record.fields["cellName"] = cellRec.cellName;
            record.fields["cellX"] = static_cast<int>(cellRec.cellX);
            record.fields["cellY"] = static_cast<int>(cellRec.cellY);
            record.fields["owner"] = static_cast<int>(cellRec.owner);
            record.fields["lockLevel"] = static_cast<int>(cellRec.lockLevel);
            setClipboardData(record);
            LOG_INFO(QString("Cell '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_WRLD_:
    {
        auto& collection = mData->getWorldspaceCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const WorldspaceRecord& wrldRec = collection.getRecord(recordIndex).get();
            record.formId = wrldRec.formId;
            record.fields["editorId"] = wrldRec.editorId;
            record.fields["waterType"] = static_cast<int>(wrldRec.waterType);
            setClipboardData(record);
            LOG_INFO(QString("Worldspace '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_LOCT_:
    {
        auto& collection = mData->getLocationCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const LocationRecord& locRec = collection.getRecord(recordIndex).get();
            record.formId = locRec.formId;
            record.fields["editorId"] = locRec.editorId;
            record.fields["locationName"] = locRec.locationName;
            record.fields["parentId"] = static_cast<int>(locRec.parentId);
            record.fields["x"] = static_cast<int>(locRec.x);
            record.fields["y"] = static_cast<int>(locRec.y);
            record.fields["z"] = static_cast<int>(locRec.z);
            setClipboardData(record);
            LOG_INFO(QString("Location '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Plnt_:
    {
        auto& collection = mData->getPlanetCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const PndRecord& pndRec = collection.getRecord(recordIndex).get();
            record.formId = pndRec.formId;
            record.fields["editorId"] = pndRec.editorId;
            record.fields["starSystem"] = pndRec.starSystem;
            record.fields["temperature"] = pndRec.temperature;
            record.fields["density"] = pndRec.density;
            record.fields["phase"] = pndRec.phase;
            record.fields["resources"] = static_cast<int>(pndRec.resources);
            setClipboardData(record);
            LOG_INFO(QString("Planet '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Refr_:
    {
        auto& collection = mData->getRefrCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const RefrRecord& refRec = collection.getRecord(recordIndex).get();
            record.formId = refRec.formId;
            record.fields["baseId"] = static_cast<int>(refRec.baseId);
            record.fields["posX"] = refRec.posX;
            record.fields["posY"] = refRec.posY;
            record.fields["posZ"] = refRec.posZ;
            record.fields["rotX"] = refRec.rotX;
            record.fields["rotY"] = refRec.rotY;
            record.fields["rotZ"] = refRec.rotZ;
            record.fields["scale"] = refRec.scale;
            record.fields["owner"] = static_cast<int>(refRec.owner);
            record.fields["lockLevel"] = static_cast<int>(refRec.lockLevel);
            record.fields["initiallyDisabled"] = refRec.initiallyDisabled;
            setClipboardData(record);
            LOG_INFO(QString("Reference '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Dial_:
    {
        auto& collection = mData->getDialCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const DialRecord& dial = collection.getRecord(recordIndex).get();
            record.formId = dial.formId;
            record.fields["editorId"] = dial.editorId;
            record.fields["topicName"] = dial.topicName;
            setClipboardData(record);
            LOG_INFO(QString("Dialogue '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    case CkId::Type_Info_:
    {
        auto& collection = mData->getInfoCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            const InfoRecord& info = collection.getRecord(recordIndex).get();
            record.formId = info.formId;
            record.fields["editorId"] = info.editorId;
            record.fields["responseText"] = info.responseText;
            setClipboardData(record);
            LOG_INFO(QString("Dialogue Info '%1' copied to clipboard").arg(editorId));
        }
        break;
    }
    default:
    {
        setClipboardData(record);
        LOG_INFO(QString("Generic copy: %1 '%2'").arg(CkId(type).getTypeName()).arg(editorId));
        break;
    }
    }

    if (sHasClipboardData)
    {
        QMessageBox::information(this, "Copied",
            QString("Record '%1' copied to clipboard.").arg(editorId));
    }
}

void ObjectWindowDialog::cutRecord()
{
    copyRecord();
    if (sHasClipboardData)
    {
        QModelIndex index = currentIndex();
        if (!index.isValid() || !mModel->isRecord(index))
            return;

        int categoryId = mModel->getCategoryIndex(index);
        int recordIndex = mModel->getRecordIndex(index);
        QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
        CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

        auto result = QMessageBox::question(this, "Cut Record",
            QString("Cut '%1' from the object window?\n\n"
                    "The record will be removed from this location and stored in the clipboard.\n"
                    "Use Paste to insert it into another plugin.")
                .arg(editorId),
            QMessageBox::Yes | QMessageBox::No);

        if (result == QMessageBox::Yes)
        {
            if (mData->removeRecord(type, editorId))
            {
                LOG_INFO(QString("Record '%1' cut to clipboard").arg(editorId));
                mModel->setData(mData);
            }
            else
            {
                QMessageBox::warning(this, "Cut Failed",
                    QString("Could not cut '%1'.").arg(editorId));
            }
        }
        else
        {
            clearClipboardData();
        }
    }
}

void ObjectWindowDialog::pasteRecord()
{
    if (!sHasClipboardData)
    {
        QMessageBox::information(this, "Paste", "Nothing in the clipboard.");
        return;
    }

    ClipboardRecord clipData = getClipboardData();
    CkId::Type type = static_cast<CkId::Type>(clipData.recordType);

    bool ok = false;
    QString newId = QInputDialog::getText(this, "Paste Record",
        QString("Editor ID for pasted record (type: %1):").arg(CkId(type).getTypeName()),
        QLineEdit::Normal, clipData.editorId + "_paste", &ok);

    if (!ok || newId.isEmpty())
        return;

    // Resolve the source from the clipboard's recorded type and index rather
    // than holding a collection pointer, which could outlive the collection.
    BaseCollection* source = mData->getCollectionByType(type);
    if (!source || clipData.sourceRecordIndex < 0
        || clipData.sourceRecordIndex >= source->size())
    {
        QMessageBox::warning(this, tr("Paste Failed"),
            tr("The copied record is no longer available."));
        return;
    }

    if (source->searchId(newId) >= 0)
    {
        QMessageBox::warning(this, tr("Paste Failed"),
            tr("A record with Editor ID '%1' already exists.").arg(newId));
        return;
    }

    quint32 newFormId = 0;
    try
    {
        newFormId = mData->createNewRecord(type, newId);
    }
    catch (const std::exception& e)
    {
        QMessageBox::warning(this, tr("Paste Record"),
            tr("Could not allocate a form ID: %1").arg(QString::fromUtf8(e.what())));
        return;
    }

    auto* table = qobject_cast<IdTable*>(mData->getTableModel(type));
    if (!table || !mData->getUndoStack())
    {
        QMessageBox::warning(this, tr("Paste Record"), tr("The record could not be added."));
        return;
    }

    // Paste duplicates the whole record, not the handful of fields the
    // clipboard's JSON map happened to list, and it goes through the undo
    // stack so Ctrl+Z removes it again.
    if (!openck::addRecordCopyThroughUndo(source, clipData.sourceRecordIndex,
                                          newId, newFormId, table, mData->getUndoStack(),
                                          QString("Paste record: %1").arg(newId)))
    {
        QMessageBox::warning(this, "Paste Failed",
            QString("Could not paste record as '%1'.").arg(newId));
        return;
    }

    LOG_INFO(QString("Pasted %1 '%2' -> '%3' with FormID 0x%4")
        .arg(CkId(type).getTypeName()).arg(clipData.editorId).arg(newId)
        .arg(newFormId, 8, 16, QChar('0')));
    QMessageBox::information(this, "Paste",
        QString("Record '%1' pasted successfully.").arg(newId));
    mModel->setData(mData);
}
void ObjectWindowDialog::enableMultiSelect(bool enabled)
{
    mRecordTable->setSelectionMode(enabled ? QAbstractItemView::ExtendedSelection
                                           : QAbstractItemView::SingleSelection);
}

QList<QModelIndex> ObjectWindowDialog::getSelectedIndices() const
{
    QList<QModelIndex> indices;
    if (mRecordTable && mRecordTable->selectionModel() && mRecordProxyModel && mRecordTableModel && mModel)
    {
        QModelIndexList selectedRows = mRecordTable->selectionModel()->selectedRows();
        int catId = mRecordTableModel->categoryId();
        if (catId >= 0)
        {
            for (const QModelIndex& proxyIdx : selectedRows)
            {
                QModelIndex srcIdx = mRecordProxyModel->mapToSource(proxyIdx);
                int visibleRow = srcIdx.row();
                if (visibleRow >= 0 && visibleRow < mModel->getRecordCountForCategory(catId))
                {
                    int actualIndex = mModel->getRecordActualIndex(catId, visibleRow);
                    QModelIndex recIdx = mModel->getRecordIndexModel(catId, actualIndex);
                    if (recIdx.isValid())
                        indices.append(recIdx);
                }
            }
            if (!indices.isEmpty())
                return indices;
        }
    }
    return indices;
}

void ObjectWindowDialog::batchSetEditorId()
{
    QList<QModelIndex> selectedIndices = getSelectedIndices();
    if (selectedIndices.isEmpty())
    {
        QMessageBox::warning(this, "No Selection",
            "Please select one or more records to batch edit.\n\nUse Ctrl+Click for multi-select.");
        return;
    }

    bool ok = false;
    QString newEditorId = QInputDialog::getText(this,
        "Batch Set EditorID",
        QString("Enter the same EditorID for %1 record(s):").arg(selectedIndices.count()),
        QLineEdit::Normal, "", &ok);

    if (!ok || newEditorId.isEmpty())
        return;

    int successCount = 0;

    for (const QModelIndex& idx : selectedIndices)
    {
        int categoryId = mModel->getCategoryIndex(idx);
        int recordIndex = mModel->getRecordIndex(idx);
        QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
        CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

        if (mData->cloneRecord(type, editorId, newEditorId))
            successCount++;
    }

    mModel->setData(mData);
    mStatusLabel->setText(QString("Batch edit: %1 record(s) updated").arg(successCount));
}

void ObjectWindowDialog::batchDuplicateIds()
{
    QList<QModelIndex> selectedIndices = getSelectedIndices();
    if (selectedIndices.isEmpty())
    {
        QMessageBox::warning(this, "No Selection",
            "Please select one or more records to duplicate.\n\nUse Ctrl+Click for multi-select.");
        return;
    }

    bool ok = false;
    int offset = QInputDialog::getInt(this, "Batch Duplicate",
        "Enter ID offset (e.g. 1000):", 1000, 1, 99999, 1, &ok);

    if (!ok)
        return;

    int successCount = 0;
    int counter = 0;

    for (const QModelIndex& idx : selectedIndices)
    {
        int categoryId = mModel->getCategoryIndex(idx);
        int recordIndex = mModel->getRecordIndex(idx);
        QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
        CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

        QString newId = editorId + "_clone" + QString::number(offset + counter++);

        if (mData->cloneRecord(type, editorId, newId))
            successCount++;
    }

    mModel->setData(mData);
    mStatusLabel->setText(QString("Batch duplicate: %1 record(s) cloned").arg(successCount));
}

void ObjectWindowDialog::batchReferenceActions()
{
    QList<QModelIndex> selectedIndices = getSelectedIndices();
    if (selectedIndices.isEmpty())
    {
        QMessageBox::warning(this, "No Selection",
            "Please select one or more reference records.\n\nUse Ctrl+Click for multi-select.");
        return;
    }

    auto& collection = mData->getRefrCollection();
    const int collectionSize = collection.size();

    QVector<CellRefEntry> refs;
    QVector<int> recordIndices;
    QVector<RefrRecord> originals;

    for (const QModelIndex& idx : selectedIndices)
    {
        int categoryId = mModel->getCategoryIndex(idx);
        int recordIndex = mModel->getRecordIndex(idx);
        CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));
        if (type != CkId::Type_Refr_ || recordIndex < 0 || recordIndex >= collectionSize)
            continue;

        const RefrRecord& rec = collection.getRecord(recordIndex).get();

        CellRefEntry entry;
        entry.formId = rec.formId;
        entry.baseObject = rec.baseId;
        entry.posX = rec.posX;
        entry.posY = rec.posY;
        entry.posZ = rec.posZ;
        entry.rotX = rec.rotX;
        entry.rotY = rec.rotY;
        entry.rotZ = rec.rotZ;
        entry.scale = rec.scale;
        entry.flags = rec.initiallyDisabled ? 0x01 : 0;

        refs.append(entry);
        recordIndices.append(recordIndex);
        originals.append(rec);
    }

    if (refs.isEmpty())
    {
        QMessageBox::information(this, "Batch Reference Actions",
            "None of the selected records are cell references.");
        return;
    }

    ReferenceBatchDialog dialog(refs, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const QVector<CellRefEntry> result = dialog.getReferences();

    int changed = 0;
    for (int i = 0; i < result.size() && i < recordIndices.size(); ++i)
    {
        const CellRefEntry& entry = result[i];
        RefrRecord& rec = originals[i];
        rec.posX = entry.posX;
        rec.posY = entry.posY;
        rec.posZ = entry.posZ;
        rec.rotX = entry.rotX;
        rec.rotY = entry.rotY;
        rec.rotZ = entry.rotZ;
        rec.scale = entry.scale;
        rec.initiallyDisabled = entry.isDisabled();

        auto& record = collection.getRecord(recordIndices[i]);
        if (record.get() == rec)
            continue;

        if (mData->getUndoStack())
        {
            mData->getUndoStack()->push(new EditRecordCommand<RefrRecord>(
                &collection, recordIndices[i],
                record.get(), rec, "Batch reference actions"));
        }
        ++changed;
    }

    mModel->setData(mData);
    if (mStatusLabel)
    {
        mStatusLabel->setText(QString("Batch reference actions applied to %1 record(s)").arg(changed));
    }
    LOG_INFO(QString("Batch reference actions applied to %1 reference record(s)").arg(changed));
}

CellRecord* ObjectWindowDialog::getSelectedCell() const
{
    QModelIndex index = currentIndex();
    if (!index.isValid() || !mModel->parent(index).isValid())
        return nullptr;

    int categoryId = mModel->getCategoryIndex(index);
    int recordIndex = mModel->getRecordIndex(index);
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    if (type == CkId::Type_Cel_)
    {
        auto& collection = mData->getCellCollection();
        if (recordIndex >= 0 && recordIndex < collection.size())
        {
            return &collection.getRecord(recordIndex).get();
        }
    }
    return nullptr;
}

ObjectWindowDialog::RecordLookupResult ObjectWindowDialog::getFormComponentsForIndex(
    int categoryId, int recordIndex) const
{
    RecordLookupResult result;
    CkId::Type type = static_cast<CkId::Type>(mModel->getCategoryType(categoryId));

    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        if (type != CkId::Type_None)
        {
            BaseCollection* coll = mData->getCollectionByType(type);
            if (coll && recordIndex >= 0 && recordIndex < coll->size())
            {
                openck::FormComponents* comps = nullptr;
                void* recPtr = nullptr;
                if (resolveComponents(coll, recordIndex, comps, recPtr) && comps)
                {
                    result.components = comps;
                    result.recordPtr = recPtr;
                    result.recordType = CkId(type).getTypeName();
                }
            }
        }
        return result;
    }

    switch (type)
    {
#define CASE_RECORD(ctype, getter, recType) \
    case ctype: { \
        auto& coll = mData->getter(); \
        if (recordIndex >= 0 && recordIndex < coll.size()) { \
            auto& rec = coll.getRecord(recordIndex).get(); \
            result.components = &rec.components; \
            result.recordPtr = &rec; \
            result.recordType = CkId(ctype).getTypeName(); \
        } \
        break; \
    }
    CASE_RECORD(CkId::Type_Npc_, getNpcCollection, NpcRecord)
    CASE_RECORD(CkId::Type_Weap_, getWeaponCollection, WeaponRecord)
    CASE_RECORD(CkId::Type_Armor_, getArmorCollection, ArmorRecord)
    CASE_RECORD(CkId::Type_Spel_, getSpellCollection, SpellRecord)
    CASE_RECORD(CkId::Type_Magic_, getMagicCollection, MagicRecord)
    CASE_RECORD(CkId::Type_Quest_, getQuestCollection, QuestRecord)
    CASE_RECORD(CkId::Type_Dial_, getDialCollection, DialRecord)
    CASE_RECORD(CkId::Type_Info_, getInfoCollection, InfoRecord)
    CASE_RECORD(CkId::Type_Tree_, getTreeCollection, TreeRecord)
    CASE_RECORD(CkId::Type_Alch_, getAlchCollection, AlchRecord)
    CASE_RECORD(CkId::Type_Ingr_, getIngrCollection, IngrRecord)
    CASE_RECORD(CkId::Type_Book_, getBookCollection, BookRecord)
    CASE_RECORD(CkId::Type_Misc_, getMiscCollection, MiscRecord)
    CASE_RECORD(CkId::Type_Cont_, getContCollection, ContRecord)
    CASE_RECORD(CkId::Type_Ench_, getEnchCollection, EnchRecord)
    CASE_RECORD(CkId::Type_Acti_, getActiCollection, ActiRecord)
    CASE_RECORD(CkId::Type_Stat_, getStatCollection, StatRecord)
    CASE_RECORD(CkId::Type_Race_, getRaceCollection, RaceRecord)
    CASE_RECORD(CkId::Type_Class_, getClassCollection, ClassRecord)
    CASE_RECORD(CkId::Type_Fact_, getFactCollection, FactRecord)
    CASE_RECORD(CkId::Type_PerK_, getPerkCollection, PerkRecord)
    CASE_RECORD(CkId::Type_Soun_, getSounCollection, SounRecord)
    CASE_RECORD(CkId::Type_Wthr_, getWthrCollection, WthrRecord)
    CASE_RECORD(CkId::Type_Ltex_, getLtexCollection, LtexRecord)
    CASE_RECORD(CkId::Type_Cel_, getCellCollection, CellRecord)
    CASE_RECORD(CkId::Type_WRLD_, getWorldspaceCollection, WorldspaceRecord)
    CASE_RECORD(CkId::Type_LOCT_, getLocationCollection, LocationRecord)
    CASE_RECORD(CkId::Type_Plnt_, getPlanetCollection, PndRecord)
    CASE_RECORD(CkId::Type_Refr_, getRefrCollection, RefrRecord)
    CASE_RECORD(CkId::Type_Land_, getLandCollection, LandRecord)
    CASE_RECORD(CkId::Type_Pack_, getPackCollection, PackRecord)
    CASE_RECORD(CkId::Type_Material_, getMaterialCollection, MaterialRecord)
#undef CASE_RECORD
    default:
    {
        if (type == CkId::Type_None)
            break;
        BaseCollection* coll = mData->getCollectionByType(type);
        if (!coll || recordIndex < 0 || recordIndex >= coll->size())
            break;
        openck::FormComponents* comps = nullptr;
        void* recPtr = nullptr;
        if (resolveComponents(coll, recordIndex, comps, recPtr) && comps)
        {
            result.components = comps;
            result.recordPtr = recPtr;
            result.recordType = CkId(type).getTypeName();
        }
        break;
    }
    }
    return result;
}

bool ObjectWindowDialog::selectRecord(const QString& idOrFormId)
{
    if (!mModel || idOrFormId.isEmpty())
        return false;

    int categoryId = -1;
    int recordIndex = -1;
    QModelIndex modelIndex;

    bool found = mModel->findRecord(idOrFormId, categoryId, recordIndex, modelIndex);
    if (!found && mFilterEdit && !mFilterEdit->text().isEmpty())
    {
        mFilterEdit->clear();
        found = mModel->findRecord(idOrFormId, categoryId, recordIndex, modelIndex);
    }

    if (!found || !modelIndex.isValid())
        return false;

    selectRecordAt(categoryId, recordIndex);
    this->raise();
    this->activateWindow();
    return true;
}

bool ObjectWindowDialog::findRecordText(const QString& text, bool forward)
{
    if (!mModel || text.isEmpty())
        return false;
    const int cats = mModel->getCategoryCount();
    if (cats <= 0)
        return false;

    // Start after/before the current record; with only a category selected, start at its edge.
    int startCat = mRecordTableModel->categoryId();
    int startRow = -1;
    const QModelIndex cur = mRecordTable->currentIndex();
    if (startCat >= 0 && cur.isValid())
        startRow = mRecordProxyModel->mapToSource(cur).row();
    else
    {
        startCat = forward ? 0 : cats - 1;
        startRow = forward ? -1 : mModel->getRecordCountForCategory(startCat);
    }

    // cats + 1 passes: the last one returns to the start category for the wrapped half.
    const int step = forward ? 1 : -1;
    for (int k = 0; k <= cats; ++k)
    {
        const int cat = ((startCat + step * k) % cats + cats) % cats;
        const int count = mModel->getRecordCountForCategory(cat);
        int lo = 0, hi = count - 1;
        if (forward)
        {
            if (k == 0) lo = startRow + 1;
            else if (k == cats) hi = qMin(startRow, hi);
        }
        else
        {
            if (k == 0) hi = startRow - 1;
            else if (k == cats) lo = qMax(startRow, 0);
        }
        for (int row = forward ? lo : hi; forward ? row <= hi : row >= lo; row += step)
        {
            if (mModel->getVisibleRecordEditorId(cat, row).contains(text, Qt::CaseInsensitive))
                return selectRecordAt(cat, mModel->getRecordActualIndex(cat, row));
        }
    }
    return false;
}

bool ObjectWindowDialog::selectRecordAt(int categoryId, int recordIndex)
{
    // Selecting the category node drops any folder filter and switches the table.
    if (QStandardItem* catItem = mCategoryItems.value(categoryId, nullptr))
    {
        const QModelIndex catNavIdx = catItem->index();
        mTreeView->expand(catNavIdx.parent());
        mTreeView->setCurrentIndex(catNavIdx);
        mTreeView->scrollTo(catNavIdx);
    }
    mRecordProxyModel->setFolder(QString());

    if (mRecordTableModel)
    {
        mRecordTableModel->setCategory(categoryId);
    }

    if (mRecordTable && mRecordProxyModel)
    {
        int rowInCat = -1;
        int count = mModel->getRecordCountForCategory(categoryId);
        for (int i = 0; i < count; i++)
        {
            if (mModel->getRecordActualIndex(categoryId, i) == recordIndex)
            {
                rowInCat = i;
                break;
            }
        }
        if (rowInCat >= 0)
        {
            QModelIndex tableSrcIdx = mRecordTableModel->index(rowInCat, 0);
            QModelIndex tableProxyIdx = mRecordProxyModel->mapFromSource(tableSrcIdx);
            if (tableProxyIdx.isValid())
            {
                mRecordTable->setCurrentIndex(tableProxyIdx);
                mRecordTable->scrollTo(tableProxyIdx, QAbstractItemView::PositionAtCenter);
            }
        }
    }

    QString editorId = mModel->getRecordEditorId(categoryId, recordIndex);
    emit recordSelected(categoryId, recordIndex, editorId);
    return true;
}
