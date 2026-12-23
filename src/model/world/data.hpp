#ifndef WORLDDATA_H
#define WORLDDATA_H

#include "idcollection.hpp"
#include <functional>
#include <memory>
#include <vector>
#include <QSet>
#include "../../../libs/files/esm/tes3datalayout.hpp"
#include "metadata.hpp"
#include "../../../libs/files/filepaths.hpp"
#include "../../../libs/files/data/strings.hpp"
#include "../../../libs/files/esm/esmreader.hpp"
#include "../../../libs/files/esm/gameformat.hpp"
#include "../../../libs/files/esm/gmst.hpp"
#include "../../../libs/files/esm/tes4.hpp"
#include "../../../libs/files/esm/Tes3record.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/weaprecord.hpp"
#include "../../../libs/files/esm/armorrecord.hpp"
#include "../../../libs/files/esm/spellrecord.hpp"
#include "../../../libs/files/esm/magicrecord.hpp"
#include "../../../libs/files/esm/questrecord.hpp"
#include "../../../libs/files/esm/dialrecord.hpp"
#include "../../../libs/files/esm/inforecord.hpp"
#include "../../../libs/files/esm/glob.hpp"
#include "../../../libs/files/esm/lcrt.hpp"
#include "../../../libs/files/esm/Packagerecord.hpp"
#include "../../../libs/files/esm/treerecord.hpp"
#include "../../../libs/files/esm/alchrecord.hpp"
#include "../../../libs/files/esm/ingrrecord.hpp"
#include "../../../libs/files/esm/contrecord.hpp"
#include "../../../libs/files/esm/enchrecord.hpp"
#include "../../../libs/files/esm/bookrecord.hpp"
#include "../../../libs/files/esm/miscrecord.hpp"
#include "../../../libs/files/esm/actirecord.hpp"
#include "../../../libs/files/esm/tactrecord.hpp"
#include "../../../libs/files/esm/statrecord.hpp"
#include "../../../libs/files/esm/racerecord.hpp"
#include "../../../libs/files/esm/classrecord.hpp"
#include "../../../libs/files/esm/factrecord.hpp"
#include "../../../libs/files/esm/perkrecord.hpp"
#include "../../../libs/files/esm/materialrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"
#include "../../../libs/files/esm/locationrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/sounrecord.hpp"
#include "../../../libs/files/esm/wthrrecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/scenrecord.hpp"
#include "../../../libs/files/esm/ammorecord.hpp"
#include "../../../libs/files/esm/apparatusrecord.hpp"
#include "../../../libs/files/esm/actorvalueinforecord.hpp"
#include "../../../libs/files/esm/birthsignrecord.hpp"
#include "../../../libs/files/esm/climaterecord.hpp"
#include "../../../libs/files/esm/clothrecord.hpp"
#include "../../../libs/files/esm/constructibleobjectrecord.hpp"
#include "../../../libs/files/esm/creaturerecord.hpp"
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
#include "../../../libs/files/esm/slgmrecord.hpp"
#include "../../../libs/files/esm/soundmarkerrecord.hpp"
#include "../../../libs/files/esm/shaderparticlerecord.hpp"
#include "../../../libs/files/esm/staticcollectionrecord.hpp"
#include "../../../libs/files/esm/pndrecord.hpp"
#include "../../../libs/files/esm/texturesetrecord.hpp"
#include "../../../libs/files/esm/waterecord.hpp"
#include "../../../libs/files/esm/aniorecord.hpp"
#include "../../../libs/files/esm/artvrecord.hpp"
#include "../../../libs/files/esm/clfmrecord.hpp"
#include "../../../libs/files/esm/debrrecord.hpp"
#include "../../../libs/files/esm/ecznrecord.hpp"
#include "../../../libs/files/esm/hazdrecord.hpp"
#include "../../../libs/files/esm/ipctrecord.hpp"
#include "../../../libs/files/esm/ipdsrecord.hpp"
#include "../../../libs/files/esm/mustrecord.hpp"
#include "../../../libs/files/esm/relarecord.hpp"
#include "../../../libs/files/esm/revbrecord.hpp"
#include "../../../libs/files/esm/shourecord.hpp"
#include "../../../libs/files/esm/hdptrecord.hpp"
#include "../../../libs/files/esm/termrecord.hpp"
#include "../../../libs/files/esm/mattrecord.hpp"
#include "../../../libs/files/esm/movtrecord.hpp"
#include "../../../libs/files/esm/muscrecord.hpp"
#include "../../../libs/files/esm/aactrecord.hpp"
#include "../../../libs/files/esm/aamdrecord.hpp"
#include "../../../libs/files/esm/aapdrecord.hpp"
#include "../../../libs/files/esm/achrrecord.hpp"
#include "../../../libs/files/esm/addnrecord.hpp"
#include "../../../libs/files/esm/afferecord.hpp"
#include "../../../libs/files/esm/ambsrecord.hpp"
#include "../../../libs/files/esm/amdlrecord.hpp"
#include "../../../libs/files/esm/aopfrecord.hpp"
#include "../../../libs/files/esm/aopsrecord.hpp"
#include "../../../libs/files/esm/aorurecord.hpp"
#include "../../../libs/files/esm/armarecord.hpp"
#include "../../../libs/files/esm/artorecord.hpp"
#include "../../../libs/files/esm/aspcrecord.hpp"
#include "../../../libs/files/esm/atmrecord.hpp"
#include "../../../libs/files/esm/avmdrecord.hpp"
#include "../../../libs/files/esm/biomrecord.hpp"
#include "../../../libs/files/esm/bmmorecord.hpp"
#include "../../../libs/files/esm/bmodrecord.hpp"
#include "../../../libs/files/esm/bndsrecord.hpp"
#include "../../../libs/files/esm/bptdrecord.hpp"
#include "../../../libs/files/esm/camsrecord.hpp"
#include "../../../libs/files/esm/chalrecord.hpp"
#include "../../../libs/files/esm/cldfrecord.hpp"
#include "../../../libs/files/esm/cndfrecord.hpp"
#include "../../../libs/files/esm/collrecord.hpp"
#include "../../../libs/files/esm/cpthrecord.hpp"
#include "../../../libs/files/esm/dlbrrecord.hpp"
#include "../../../libs/files/esm/cur3record.hpp"
#include "../../../libs/files/esm/curvrecord.hpp"
#include "../../../libs/files/esm/dfobrecord.hpp"
#include "../../../libs/files/esm/dmgtrecord.hpp"
#include "../../../libs/files/esm/dobjrecord.hpp"
#include "../../../libs/files/esm/efsqrecord.hpp"
#include "../../../libs/files/esm/equprecord.hpp"
#include "../../../libs/files/esm/ffkwrecord.hpp"
#include "../../../libs/files/esm/fogvrecord.hpp"
#include "../../../libs/files/esm/forcrecord.hpp"
#include "../../../libs/files/esm/fstprecord.hpp"
#include "../../../libs/files/esm/fstsrecord.hpp"
#include "../../../libs/files/esm/fxpdrecord.hpp"
#include "../../../libs/files/esm/gbfmrecord.hpp"
#include "../../../libs/files/esm/gbftrecord.hpp"
#include "../../../libs/files/esm/gcvrrecord.hpp"
#include "../../../libs/files/esm/imadrecord.hpp"
#include "../../../libs/files/esm/innrrecord.hpp"
#include "../../../libs/files/esm/iresrecord.hpp"
#include "../../../libs/files/esm/kssmrecord.hpp"
#include "../../../libs/files/esm/layrrecord.hpp"
#include "../../../libs/files/esm/lensrecord.hpp"
#include "../../../libs/files/esm/lgdirecord.hpp"
#include "../../../libs/files/esm/lgtmrecord.hpp"
#include "../../../libs/files/esm/lmswrecord.hpp"
#include "../../../libs/files/esm/lvlbrecord.hpp"
#include "../../../libs/files/esm/lvlnrecord.hpp"
#include "../../../libs/files/esm/lvlprecord.hpp"
#include "../../../libs/files/esm/lvscrecord.hpp"
#include "../../../libs/files/esm/maamrecord.hpp"
#include "../../../libs/files/esm/mrhprecord.hpp"
#include "../../../libs/files/esm/mtptrecord.hpp"
#include "../../../libs/files/esm/navirecord.hpp"
#include "../../../libs/files/esm/nocmrecord.hpp"
#include "../../../libs/files/esm/omodrecord.hpp"
#include "../../../libs/files/esm/oswprecord.hpp"
#include "../../../libs/files/esm/ovisrecord.hpp"
#include "../../../libs/files/esm/pcbnrecord.hpp"
#include "../../../libs/files/esm/pccnrecord.hpp"
#include "../../../libs/files/esm/pcmtrecord.hpp"
#include "../../../libs/files/esm/pdclrecord.hpp"
#include "../../../libs/files/esm/pgrerecord.hpp"
#include "../../../libs/files/esm/phzdrecord.hpp"
#include "../../../libs/files/esm/pkinrecord.hpp"
#include "../../../libs/files/esm/pmftrecord.hpp"
#include "../../../libs/files/esm/psdcrecord.hpp"
#include "../../../libs/files/esm/ptstrecord.hpp"
#include "../../../libs/files/esm/rfgprecord.hpp"
#include "../../../libs/files/esm/rsgdrecord.hpp"
#include "../../../libs/files/esm/rspjrecord.hpp"
#include "../../../libs/files/esm/sdltrecord.hpp"
#include "../../../libs/files/esm/sechrecord.hpp"
#include "../../../libs/files/esm/sfbkrecord.hpp"
#include "../../../libs/files/esm/sfpcrecord.hpp"
#include "../../../libs/files/esm/sfptrecord.hpp"
#include "../../../libs/files/esm/sftrrecord.hpp"
#include "../../../libs/files/esm/smbnrecord.hpp"
#include "../../../libs/files/esm/smenrecord.hpp"
#include "../../../libs/files/esm/spchrecord.hpp"
#include "../../../libs/files/esm/stagrecord.hpp"
#include "../../../libs/files/esm/stbhrecord.hpp"
#include "../../../libs/files/esm/stdtrecord.hpp"
#include "../../../libs/files/esm/stmprecord.hpp"
#include "../../../libs/files/esm/stndrecord.hpp"
#include "../../../libs/files/esm/sunprecord.hpp"
#include "../../../libs/files/esm/tmlmrecord.hpp"
#include "../../../libs/files/esm/toddrecord.hpp"
#include "../../../libs/files/esm/travrecord.hpp"
#include "../../../libs/files/esm/trnsrecord.hpp"
#include "../../../libs/files/esm/volirecord.hpp"
#include "../../../libs/files/esm/vtyprecord.hpp"
#include "../../../libs/files/esm/wbarrecord.hpp"
#include "../../../libs/files/esm/wkmfrecord.hpp"
#include "../../../libs/files/esm/wthsrecord.hpp"
#include "../../../libs/files/esm/wwedrecord.hpp"
#include "../../../libs/files/esm/zoomrecord.hpp"

#include <QObject>
#include <QStringList>
#include <QMap>
#include <QHash>
#include <QVector>

class MacroCommand;

/// \brief Message structure for loading progress and error reporting
class Messages;
/// \brief Qt abstract item model interface
class QAbstractItemModel;
/// \brief Undo stack for managing command history
class UndoStack;

/// \brief Central data management class for all ESM/ESP records
/// 
/// The Data class is the core of OpenCK's data layer. It manages:
/// - Loading and saving ESM/ESP files
/// - 30+ record type collections (NPC_, WEAP, ARMOR, etc.)
/// - Model-view integration for UI display
/// - Undo/redo operations across all plugins
/// - Conflict detection between plugins
/// 
/// Architecture:
/// 1. preload() reads file headers and metadata
/// 2. continueLoading() processes records in chunks
/// 3. getTableModel() provides Qt models for UI binding
/// 4. add*() methods insert new records into collections
/// 
/// Thread Safety: Data operations are not thread-safe. All access
/// must occur on the main thread via Qt's signal/slot mechanism.
class Data : public QObject
{
    Q_OBJECT

public:
    /// \brief Construct Data object and prepare for loading
    /// \param files List of ESM/ESP file paths to load
    /// \param paths File paths configuration (game dirs, config dir)
    /// 
    /// Initializes all record collections with column definitions
    /// and registers Qt models for UI binding. Does not load data
    /// yet � call preload() and continueLoading() to load files.
    Data(const QStringList& files, const FilePaths& paths);
    ~Data();

    /// \brief Get the file paths configuration
    const FilePaths& getPaths() const { return paths; }

    /// \brief Mutable access to the file paths configuration
    FilePaths& getPaths() { return paths; }

    /// \brief Preload a file's header and metadata
    /// \param filename Path to ESM/ESP file
    /// \param base True if this is a master file, false if plugin
    /// \return Number of records found in file
    /// 
    /// Reads TES4 header, master list, and file metadata.
    /// Does not load individual records � call continueLoading() for that.
    int preload(const QString& filename, bool base);

    /// \brief TES4 header of the last preloaded plugin (for flag preservation).
    // Returns by VALUE on purpose: reader->getHeader() resolves to the
    // by-value overload here, and binding that temporary to a returned
    // reference left every caller holding a dangling reference.
    Header getReaderHeader() const { return reader ? reader->getHeader() : m_fallbackHeader; }

    /// \brief Game family detected for the last preloaded file
    /// (basename + master list + HEDR flags).
    GameFormat::Game currentGame() const { return m_currentGame; }

    void configureNewFile(GameFormat::Game game, const QVector<MasterData>& masters,
                          const QString& author, quint32 nextObjectId);
    void addMaster(const QString& name, quint64 size = 0);
    bool removeMaster(const QString& name);
    bool hasMaster(const QString& name) const;
    QVector<MasterData> getMasters() const;
    QString getModelPathForFormId(quint32 formId) const;
    QString resolveOmodTemplateModel(const QVector<RawSubRecord>& rawSubRecords) const;
    QStringList resolveOmodTemplateModels(const QVector<RawSubRecord>& rawSubRecords) const;
    QString resolveArmorModel(const ArmorRecord& rec) const;
    /// \brief Fast Editor ID lookup for a FormID across loaded collections
    /// and deferred masters (reads only the EDID subrecord on demand).
    QString editorIdForFormId(quint32 formId) const;

    /// \brief True if this record type is a known, game-specific record of
    /// the detected game (recognized even when not yet implemented).
    bool isGameSpecificRecord(NAME type) const
    {
        return GameFormat::gameSpecificRecords(m_currentGame).contains(type);
    }

    /// \brief Continue loading records from preloaded files
    /// \param messages Reference to messages container for progress reporting
    /// \return True if loading complete, false if more data needed
    /// 
    /// Processes records in chunks to avoid blocking UI.
    /// Each call processes one record type's worth of data.
    /// Call repeatedly until returns true.
    bool continueLoading(Messages& messages);

    /// Eagerly parses all top-level GRUPs of the currently open plugin in
    /// parallel across CPU cores using zero-copy memory-mapped slices.
    /// Returns true if the file was fully loaded; returns false to fall back
    /// to sequential continueLoading() (e.g. TES3 or tiny/non-GRUP plugins).
    bool loadAllParallel(Messages& messages, int* recordsLoadedOut = nullptr);

    /// \brief Number of records of a type known from the deferred-master
    /// index (records not yet parsed into collections). 0 for eagerly
    /// loaded files and unknown types.
    int masterIndexCount(int typeId) const;

    /// \brief Materializes one record type from the deferred-master index:
    /// reopens each master that contributed records of this type and parses
    /// those records into their collections. Returns the number of records
    /// parsed. No-op (0) when the type has no deferred master records.
    int ensureTypeLoaded(int typeId);

    using MaterializeProgressCallback = std::function<void(const QString& typeName, int done, int total)>;
    void setMaterializeProgressCallback(MaterializeProgressCallback cb) { m_materializeProgressCb = std::move(cb); }

    /// \brief Materializes placed REFR records belonging to a single cell
    /// from the deferred-master index so selecting a cell in Cell View
    /// populates its Objects list without loading all ~2M master REFRs.
    /// Returns the number of records parsed (0 if already loaded or none).
    int ensureCellRefsLoaded(quint32 cellFormId);

    /// \brief Materializes LAND records for the 3x3 exterior cell grid
    /// around \p cellFormId in its worldspace from the deferred-master index.
    int ensureCellTerrainLoaded(quint32 cellFormId);

    /// \brief Begins a time-sliced materialization of one type from the
    /// deferred-master index. Parsing happens in bounded batches via
    /// materializeNextBatch() so the UI thread never blocks on a multi-GB
    /// master. Returns false when the type has no deferred records (or one
    /// is already in flight).
    bool beginTypeMaterialization(int typeId);

    /// \brief Parses up to \p maxRecords deferred-master records of the type
    /// started with beginTypeMaterialization(). Returns the number parsed;
    /// the materialization is complete (and the index restored) once
    /// isMaterializing() returns false.
    int materializeNextBatch(int typeId, int maxRecords);

    /// \brief True between beginTypeMaterialization() and completion.
    bool isMaterializing() const { return m_matting; }

    /// \brief Form IDs of the non-interior CELL records that belong to the
    /// given worldspace, derived from the flat record stream while loading
    /// (cells physically nested under a WRLD's groups are attributed to it).
    /// Empty when the worldspace (or its cells) has not been loaded.
    QVector<quint32> cellsInWorldspace(quint32 worldspaceId);

    /// \brief Form IDs of the INFO records attached to the given DIAL,
    /// derived from the flat record stream while loading (INFO records
    /// physically nested under a DIAL's branch are attributed to it).
    /// Backed by a reverse index, so one call costs O(responses), not
    /// O(all infos). Empty when the dialogue (or its responses) has not
    /// been loaded.
    QVector<quint32> infosUnderDial(quint32 dialFormId);

    /// \brief How many loaded INFO records have a parent DIAL. Linear
    /// single pass.
    int infosWithParentDialCount();

    // One record of the edited plugin in file sequence (GRUPs excluded).
    struct PluginRecordRef
    {
        NAME type = 0;
        quint32 formId = 0;
    };

    // Cell-children tracking for the save path. While the edited file is
    // parsed eagerly, each REFR/ACHR records the CELL it is a child of, so
    // saving can rebuild the cell-children GRUPs instead of emitting a flat
    // list of references.
    quint32 parentCellOfRefr(quint32 refrFormId) const
    {
        return m_recordParentCell.value(refrFormId, 0);
    }
    quint32 parentWorldspaceOfCell(quint32 cellFormId) const
    {
        return m_cellParentWorldspace.value(cellFormId, 0);
    }
    const CellRecord* cellByFormId(quint32 formId) const;
    int cellIndexByFormId(quint32 formId) const;
    const WorldspaceRecord* worldspaceByFormId(quint32 formId) const;
    Strings& getStrings() { return m_strings; }
    const Strings& getStrings() const { return m_strings; }

    /// \brief Attach a record (REFR/ACHR/LAND/...) to its owning CELL so the
    /// save path emits it inside the cell-children GRUP. Pass cellFormId = 0
    /// to detach.
    void setRecordParentCell(NAME type, quint32 formId, quint32 cellFormId)
    {
        if (formId == 0)
            return;
        if (cellFormId == 0)
        {
            m_recordParentCell.remove(formId);
            for (int i = 0; i < m_pluginOrder.size(); ++i)
            {
                if (m_pluginOrder[i].type == type && m_pluginOrder[i].formId == formId)
                {
                    m_pluginOrder.removeAt(i);
                    break;
                }
            }
        }
        else
        {
            m_recordParentCell[formId] = cellFormId;
            // The replay pass walks m_pluginOrder linearly and emits a CELL
            // followed by its cell-children group. Newly built cells are added
            // through the collections, so make sure the owning CELL precedes
            // its newly attached child in replay order.
            if (type != NAME('CELL') && cellFormId != 0)
            {
                bool cellPresent = false;
                for (const PluginRecordRef& ref : m_pluginOrder)
                {
                    if (ref.type == NAME('CELL') && ref.formId == cellFormId)
                    {
                        cellPresent = true;
                        break;
                    }
                }
                if (!cellPresent)
                    m_pluginOrder.append({ NAME('CELL'), cellFormId });
            }
            bool present = false;
            for (const PluginRecordRef& ref : m_pluginOrder)
            {
                if (ref.type == type && ref.formId == formId)
                {
                    present = true;
                    break;
                }
            }
            if (!present)
                m_pluginOrder.append({ type, formId });
        }
        m_childIndexDirty = true;
    }

    /// \brief Associate an exterior CELL with its WRLD so cellsInWorldspace()
    /// and the editor's worldspace views resolve builder-created cells.
    void setCellParentWorldspace(quint32 cellFormId, quint32 worldspaceFormId)
    {
        if (cellFormId == 0)
            return;
        if (worldspaceFormId == 0)
        {
            m_cellParentWorldspace.remove(cellFormId);
            return;
        }
        const auto old = m_cellParentWorldspace.find(cellFormId);
        if (old != m_cellParentWorldspace.end() && old.value() == worldspaceFormId)
            return;
        m_cellParentWorldspace[cellFormId] = worldspaceFormId;
        QVector<quint32>& list = m_worldspaceCells[worldspaceFormId];
        if (!list.contains(cellFormId))
            list.append(cellFormId);
    }

    void setRefrParentCell(quint32 refrFormId, quint32 cellFormId)
    {
        setRecordParentCell(NAME('REFR'), refrFormId, cellFormId);
    }

    /// \brief Owning CELL of any placeable record (REFR/ACHR/PGRE/PHZD/...)
    /// recorded inside that cell's children group while loading, or 0.
    quint32 parentCellOfRecord(quint32 formId) const
    {
        return m_recordParentCell.value(formId, 0);
    }

    /// \brief The placeable records owned by the given CELL in their
    /// original file order, so the save path can rebuild the interleaved
    /// cell-children sequence instead of regrouping by type.
    const QVector<PluginRecordRef>& childrenOfCell(quint32 cellFormId) const;

    // One record the editor has no typed loader for. Its header and
    // subrecords are kept verbatim so an untouched round-trip re-emits it in
    // place instead of silently dropping it.
    struct OpaqueRecord
    {
        NAME type = 0;
        RecHeader header;
        QVector<RawSubRecord> subs;
    };

    const QVector<OpaqueRecord>& opaqueRecords() const { return m_opaqueRecords; }

    /// \brief Link an INFO record to its parent DIAL (for tree walking).
    /// Maintains the m_dialInfoChildren reverse index alongside
    /// m_infoParentDial. infoIndex is the INFO's position in the info
    /// collection when known (-1 = resolve lazily on read); the load path
    /// passes it so the first walk needs no scan.
    void setInfoParentDial(quint32 infoFormId, quint32 dialFormId, int infoIndex = -1)
    {
        const quint32 old = m_infoParentDial.value(infoFormId, 0);
        if (old != 0 && old != dialFormId)
            removeInfoChild(old, infoFormId);
        if (dialFormId == 0)
            m_infoParentDial.remove(infoFormId);
        else
        {
            m_infoParentDial[infoFormId] = dialFormId;
            appendInfoChild(dialFormId, infoFormId, infoIndex);
        }
    }

    /// \brief Flat load order of the edited plugin's own records, recorded
    /// during eager load. The save path replays it so an untouched
    /// round-trip preserves the source layout instead of regrouping by type.
    const QVector<PluginRecordRef>& pluginOrder() const { return m_pluginOrder; }

    /// \brief Register a Qt model for a record type
    /// \param model Pointer to QAbstractItemModel subclass
    /// \param type Record type enum (NPC_, WEAP, etc.)
    /// \param update Whether to trigger model change signals
    /// 
    /// Associates a data model with a record type for UI display.
    /// Models are created automatically from IdCollection objects.
    void addModel(QAbstractItemModel* model, CkId::Type type, bool update = true);
    
    /// \brief Get the Qt model for a specific record type
    /// \param id Record type identifier
    /// \return Pointer to QAbstractItemModel, or nullptr if not found
    /// 
    /// Used by UI components to access data models for tables/views.
    QAbstractItemModel* getTableModel(const CkId& id);
    
    /// \brief Get game settings collection (GMST records)
    /// \return Const reference to the game settings collection
    const IdCollection<GameSetting>& getGameSettings() const;
    /// \brief Get metadata collection
    /// \return Const reference to the metadata collection
    const Collection<MetaData>& getMetaData() const;
    /// \brief Get NPC collection (NPC_ records)
    /// \return Const reference to the NPC record collection
    const IdCollection<NpcRecord>& getNpcCollection() const;
    /// \brief Get weapon collection (WEAP records)
    /// \return Const reference to the weapon record collection
    const IdCollection<WeaponRecord>& getWeaponCollection() const;
    /// \brief Get armor collection (ARMOR records)
    /// \return Const reference to the armor record collection
    const IdCollection<ArmorRecord>& getArmorCollection() const;
    /// \brief Get spell collection (SPEL records)
    /// \return Const reference to the spell record collection
    const IdCollection<SpellRecord>& getSpellCollection() const;
    /// \brief Get magic effect collection (MAGIC records)
    /// \return Const reference to the magic effect record collection
    const IdCollection<MagicRecord>& getMagicCollection() const;
    /// \brief Get quest collection (QUEST records)
    /// \return Const reference to the quest record collection
    const IdCollection<QuestRecord>& getQuestCollection() const;
    /// \brief Get dialogue collection (DIAL records)
    /// \return Const reference to the dialogue record collection
    const IdCollection<DialRecord>& getDialCollection() const;
    /// \brief Get dialogue info collection (INFO records)
    /// \return Const reference to the dialogue info record collection
    const IdCollection<InfoRecord>& getInfoCollection() const;
    /// \brief Get global variable collection (GLOB records)
    /// \return Const reference to the global variable collection
    const IdCollection<GlobalVariable>& getGlobCollection() const;
    /// \brief Get location reference collection (LCRT records)
    /// \return Const reference to the location reference type collection
    const IdCollection<LocationRefType>& getLcrtCollection() const;
    /// \brief Get package collection (PACK records)
    /// \return Const reference to the package record collection
    const IdCollection<PackageRecord>& getPackCollection() const;
    /// \brief Get tree collection (TREE records)
    /// \return Const reference to the tree record collection
    const IdCollection<TreeRecord>& getTreeCollection() const;
    /// \brief Get alchemy collection (ALCH records)
    /// \return Const reference to the alchemy record collection
    const IdCollection<AlchRecord>& getAlchCollection() const;
    /// \brief Get ingredient collection (INGR records)
    /// \return Const reference to the ingredient record collection
    const IdCollection<IngrRecord>& getIngrCollection() const;
    /// \brief Get container collection (CONT records)
    /// \return Const reference to the container record collection
    const IdCollection<ContRecord>& getContCollection() const;
    /// \brief Get enchantment collection (ENCH records)
    /// \return Const reference to the enchantment record collection
    const IdCollection<EnchRecord>& getEnchCollection() const;
    /// \brief Get book collection (BOOK records)
    /// \return Const reference to the book record collection
    const IdCollection<BookRecord>& getBookCollection() const;
    /// \brief Get misc item collection (MISC records)
    /// \return Const reference to the misc item record collection
    const IdCollection<MiscRecord>& getMiscCollection() const;
    /// \brief Get activator collection (ACTI records)
    /// \return Const reference to the activator record collection
    const IdCollection<ActiRecord>& getActiCollection() const;
    /// \brief Get static collection (STAT records)
    /// \return Const reference to the static record collection
    const IdCollection<StatRecord>& getStatCollection() const;
    /// \brief Get race collection (RACE records)
    /// \return Const reference to the race record collection
    const IdCollection<RaceRecord>& getRaceCollection() const;
    /// \brief Get class collection (CLASS records)
    /// \return Const reference to the class record collection
    const IdCollection<ClassRecord>& getClassCollection() const;
    /// \brief Get faction collection (FACT records)
    /// \return Const reference to the faction record collection
    const IdCollection<FactRecord>& getFactCollection() const;
    /// \brief Get perk collection (PERK records)
    /// \return Const reference to the perk record collection
    const IdCollection<PerkRecord>& getPerkCollection() const;
    /// \brief Get cell collection (CELL records)
    /// \return Const reference to the cell record collection
    const IdCollection<CellRecord>& getCellCollection() const;
    /// \brief Get worldspace collection (WRLD records)
    /// \return Const reference to the worldspace record collection
    const IdCollection<WorldspaceRecord>& getWorldspaceCollection() const;
    /// \brief Get location collection (LCTN records)
    /// \return Const reference to the location record collection
    const IdCollection<LocationRecord>& getLocationCollection() const;
    /// \brief Get planet collection (PNDT records)
    /// \return Const reference to the planet record collection
    const IdCollection<PndRecord>& getPlanetCollection() const;
    /// \brief Get reference collection (REFR records)
    /// \return Const reference to the reference record collection
    const IdCollection<RefrRecord>& getRefrCollection() const;
    /// \brief Get material collection (MATL records)
    /// \return Const reference to the material record collection
    const IdCollection<MaterialRecord>& getMaterialCollection() const;
    /// \brief Get landscape collection (LAND records)
    /// \return Const reference to the landscape record collection
    const IdCollection<LandRecord>& getLandCollection() const;
    /// \brief Get sound collection (SOUN records)
    /// \return Const reference to the sound record collection
    const IdCollection<SounRecord>& getSounCollection() const;
    /// \brief Get weather collection (WTHR records)
    /// \return Const reference to the weather record collection
    const IdCollection<WthrRecord>& getWthrCollection() const;
    /// \brief Get land texture collection (LTEX records)
    /// \return Const reference to the land texture record collection
    const IdCollection<LtexRecord>& getLtexCollection() const;
    /// \brief Get SCEN collection
    /// \return Const reference to the SCEN record collection
    const IdCollection<ScenRecord>& getScenCollection() const;
    /// \brief Get AMMO collection
    /// \return Const reference to the AMMO record collection
    const IdCollection<AmmoRecord>& getAmmoCollection() const;
    /// \brief Get APPA collection
    /// \return Const reference to the APPA record collection
    const IdCollection<AppaRecord>& getAppaCollection() const;
    /// \brief Get AVIF collection
    /// \return Const reference to the AVIF record collection
    const IdCollection<ActorValueInfoRecord>& getAvifCollection() const;
    /// \brief Get BSGN collection
    /// \return Const reference to the BSGN record collection
    const IdCollection<BsgnRecord>& getBsgnCollection() const;
    /// \brief Get CLMT collection
    /// \return Const reference to the CLMT record collection
    const IdCollection<ClimateRecord>& getClmtCollection() const;
    /// \brief Get CLOT collection
    /// \return Const reference to the CLOT record collection
    const IdCollection<ClotRecord>& getClotCollection() const;
    /// \brief Get COBJ collection
    /// \return Const reference to the COBJ record collection
    const IdCollection<CobjRecord>& getCobjCollection() const;
    /// \brief Get CREA collection
    /// \return Const reference to the CREA record collection
    const IdCollection<CreatureRecord>& getCreatureCollection() const;
    /// \brief Get CSTY collection
    /// \return Const reference to the CSTY record collection
    const IdCollection<CstyRecord>& getCstyCollection() const;
    /// \brief Get DOOR collection
    /// \return Const reference to the DOOR record collection
    const IdCollection<DoorRecord>& getDoorCollection() const;
    /// \brief Get EFSH collection
    /// \return Const reference to the EFSH record collection
    const IdCollection<EfshRecord>& getEfshCollection() const;
    /// \brief Get EXPL collection
    /// \return Const reference to the EXPL record collection
    const IdCollection<ExplRecord>& getExplCollection() const;
    /// \brief Get EYES collection
    /// \return Const reference to the EYES record collection
    const IdCollection<EyesRecord>& getEyesCollection() const;
    /// \brief Get FLOR collection
    /// \return Const reference to the FLOR record collection
    const IdCollection<FlorRecord>& getFlorCollection() const;
    /// \brief Get FLST collection
    /// \return Const reference to the FLST record collection
    const IdCollection<FormListRecord>& getFlstCollection() const;
    /// \brief Get FURN collection
    /// \return Const reference to the FURN record collection
    const IdCollection<FurnRecord>& getFurnCollection() const;
    /// \brief Get GRAS collection
    /// \return Const reference to the GRAS record collection
    const IdCollection<GrassRecord>& getGrassCollection() const;
    /// \brief Get HAIR collection
    /// \return Const reference to the HAIR record collection
    const IdCollection<HairRecord>& getHairCollection() const;
    /// \brief Get IDLE collection
    /// \return Const reference to the IDLE record collection
    const IdCollection<IdleAnimationRecord>& getIdleCollection() const;
    /// \brief Get IDLM collection
    /// \return Const reference to the IDLM record collection
    const IdCollection<IdleMarkerRecord>& getIdlmCollection() const;
    /// \brief Get IMGS collection
    /// \return Const reference to the IMGS record collection
    const IdCollection<ImgsRecord>& getImgsCollection() const;
    /// \brief Get KEYM collection
    /// \return Const reference to the KEYM record collection
    const IdCollection<KeymRecord>& getKeymCollection() const;
    /// \brief Get KYWD collection
    /// \return Const reference to the KYWD record collection
    const IdCollection<KeywordRecord>& getKywdCollection() const;
    /// \brief Get LIGH collection
    /// \return Const reference to the LIGH record collection
    const IdCollection<LighRecord>& getLighCollection() const;
    /// \brief Get LSCR collection
    /// \return Const reference to the LSCR record collection
    const IdCollection<LoadScreenRecord>& getLscrCollection() const;
    /// \brief Get LVLC collection
    /// \return Const reference to the LVLC record collection
    const IdCollection<LvlcRecord>& getLvlcCollection() const;
    /// \brief Get LVLI collection
    /// \return Const reference to the LVLI record collection
    const IdCollection<LvliRecord>& getLvliCollection() const;
    /// \brief Get LVSP collection
    /// \return Const reference to the LVSP record collection
    const IdCollection<LvspRecord>& getLvspCollection() const;
    /// \brief Get MESG collection
    /// \return Const reference to the MESG record collection
    const IdCollection<MesgRecord>& getMesgCollection() const;
    /// \brief Get MSTT collection
    /// \return Const reference to the MSTT record collection
    const IdCollection<MsttRecord>& getMsttCollection() const;
    /// \brief Get TACT collection
    /// \return Const reference to the TACT record collection
    const IdCollection<TactRecord>& getTactCollection() const;
    /// \brief Get NAVM collection
    /// \return Const reference to the NAVM record collection
    const IdCollection<NavmRecord>& getNavmCollection() const;
    /// \brief Get NOTE collection
    /// \return Const reference to the NOTE record collection
    const IdCollection<NoteRecord>& getNoteCollection() const;
    /// \brief Get OTFT collection
    /// \return Const reference to the OTFT record collection
    const IdCollection<OutfitRecord>& getOtftCollection() const;
    /// \brief Get PROJ collection
    /// \return Const reference to the PROJ record collection
    const IdCollection<ProjRecord>& getProjCollection() const;
    /// \brief Get REGN collection
    /// \return Const reference to the REGN record collection
    const IdCollection<RegionRecord>& getRegnCollection() const;
    /// \brief Get ROAD collection
    /// \return Const reference to the ROAD record collection
    const IdCollection<RoadRecord>& getRoadCollection() const;
    /// \brief Get SCPT collection
    /// \return Const reference to the SCPT record collection
    const IdCollection<ScriptRecord>& getScptCollection() const;
    /// \brief Get SCRL collection
    /// \return Const reference to the SCRL record collection
    const IdCollection<ScrRecord>& getScrlCollection() const;
    /// \brief Get SLGM collection
    /// \return Const reference to the SLGM record collection
    const IdCollection<SlgmRecord>& getSlgmCollection() const;
    /// \brief Get SMQN collection
    /// \return Const reference to the SMQN record collection
    const IdCollection<SmqnRecord>& getSmqnCollection() const;
    /// \brief Get SPGD collection
    /// \return Const reference to the SPGD record collection
    const IdCollection<SpgdRecord>& getSpgdCollection() const;
    /// \brief Get SCOL collection
    /// \return Const reference to the SCOL record collection
    const IdCollection<StaticCollectionRecord>& getScolCollection() const;
    /// \brief Get TXST collection
    /// \return Const reference to the TXST record collection
    const IdCollection<TextureSetRecord>& getTxstCollection() const;
    /// \brief Get WATR collection
    /// \return Const reference to the WATR record collection
    const IdCollection<WateRecord>& getWateCollection() const;
    /// \brief Get ANIO collection
    /// \return Const reference to the ANIO record collection
    const IdCollection<AnioRecord>& getAnioCollection() const;
    /// \brief Get ARTV collection
    /// \return Const reference to the ARTV record collection
    const IdCollection<ArtvRecord>& getArtvCollection() const;
    /// \brief Get CLFM collection
    /// \return Const reference to the CLFM record collection
    const IdCollection<ClfmRecord>& getClfmCollection() const;
    /// \brief Get DEBR collection
    /// \return Const reference to the DEBR record collection
    const IdCollection<DebrRecord>& getDebrCollection() const;
    /// \brief Get ECZN collection
    /// \return Const reference to the ECZN record collection
    const IdCollection<EcznRecord>& getEcznCollection() const;
    /// \brief Get HAZD collection
    /// \return Const reference to the HAZD record collection
    const IdCollection<HazdRecord>& getHazdCollection() const;
    /// \brief Get IPCT collection
    /// \return Const reference to the IPCT record collection
    const IdCollection<IpctRecord>& getIpctCollection() const;
    /// \brief Get IPDS collection
    /// \return Const reference to the IPDS record collection
    const IdCollection<IpdsRecord>& getIpdsCollection() const;
    /// \brief Get MUST collection
    /// \return Const reference to the MUST record collection
    const IdCollection<MustRecord>& getMustCollection() const;
    /// \brief Get RELA collection
    /// \return Const reference to the RELA record collection
    const IdCollection<RelaRecord>& getRelaCollection() const;
    /// \brief Get REVB collection
    /// \return Const reference to the REVB record collection
    const IdCollection<RevbRecord>& getRevbCollection() const;
    /// \brief Get SHOU collection
    /// \return Const reference to the SHOU record collection
    const IdCollection<ShouRecord>& getShouCollection() const;
    /// \brief Get HDPT collection
    /// \return Const reference to the HDPT record collection
    const IdCollection<HdptRecord>& getHdptCollection() const;
    /// \brief Get TERM collection
    /// \return Const reference to the TERM record collection
    const IdCollection<TermRecord>& getTermCollection() const;
    /// \brief Get MATT collection
    /// \return Const reference to the MATT record collection
    const IdCollection<MattRecord>& getMattCollection() const;
    /// \brief Get MOVT collection
    /// \return Const reference to the MOVT record collection
    const IdCollection<MovtRecord>& getMovtCollection() const;
    /// \brief Get MUSC collection
    /// \return Const reference to the MUSC record collection
    const IdCollection<MuscRecord>& getMuscCollection() const;
    /// \brief Get AACT collection
    /// \return Const reference to the AACT record collection
    const IdCollection<AactRecord>& getAactCollection() const;
    /// \brief Get AAMD collection
    /// \return Const reference to the AAMD record collection
    const IdCollection<AamdRecord>& getAamdCollection() const;
    /// \brief Get AAPD collection
    /// \return Const reference to the AAPD record collection
    const IdCollection<AapdRecord>& getAapdCollection() const;
    /// \brief Get ACHR collection
    /// \return Const reference to the ACHR record collection
    const IdCollection<AchrRecord>& getAchrCollection() const;
    /// \brief Get ADDN collection
    /// \return Const reference to the ADDN record collection
    const IdCollection<AddnRecord>& getAddnCollection() const;
    /// \brief Get AFFE collection
    /// \return Const reference to the AFFE record collection
    const IdCollection<AffeRecord>& getAffeCollection() const;
    /// \brief Get AMBS collection
    /// \return Const reference to the AMBS record collection
    const IdCollection<AmbsRecord>& getAmbsCollection() const;
    /// \brief Get AMDL collection
    /// \return Const reference to the AMDL record collection
    const IdCollection<AmdlRecord>& getAmdlCollection() const;
    /// \brief Get AOPF collection
    /// \return Const reference to the AOPF record collection
    const IdCollection<AopfRecord>& getAopfCollection() const;
    /// \brief Get AOPS collection
    /// \return Const reference to the AOPS record collection
    const IdCollection<AopsRecord>& getAopsCollection() const;
    /// \brief Get AORU collection
    /// \return Const reference to the AORU record collection
    const IdCollection<AoruRecord>& getAoruCollection() const;
    /// \brief Get ARMA collection
    /// \return Const reference to the ARMA record collection
    const IdCollection<ArmaRecord>& getArmaCollection() const;
    /// \brief Get ARTO collection
    /// \return Const reference to the ARTO record collection
    const IdCollection<ArtoRecord>& getArtoCollection() const;
    /// \brief Get ASPC collection
    /// \return Const reference to the ASPC record collection
    const IdCollection<AspcRecord>& getAspcCollection() const;
    /// \brief Get ATMO collection
    /// \return Const reference to the ATMO record collection
    const IdCollection<AtmoRecord>& getAtmoCollection() const;
    /// \brief Get AVMD collection
    /// \return Const reference to the AVMD record collection
    const IdCollection<AvmdRecord>& getAvmdCollection() const;
    /// \brief Get BIOM collection
    /// \return Const reference to the BIOM record collection
    const IdCollection<BiomRecord>& getBiomCollection() const;
    /// \brief Get BMMO collection
    /// \return Const reference to the BMMO record collection
    const IdCollection<BmmoRecord>& getBmmoCollection() const;
    /// \brief Get BMOD collection
    /// \return Const reference to the BMOD record collection
    const IdCollection<BmodRecord>& getBmodCollection() const;
    /// \brief Get BNDS collection
    /// \return Const reference to the BNDS record collection
    const IdCollection<BndsRecord>& getBndsCollection() const;
    /// \brief Get BPTD collection
    /// \return Const reference to the BPTD record collection
    const IdCollection<BptdRecord>& getBptdCollection() const;
    /// \brief Get CAMS collection
    /// \return Const reference to the CAMS record collection
    const IdCollection<CamsRecord>& getCamsCollection() const;
    /// \brief Get CHAL collection
    /// \return Const reference to the CHAL record collection
    const IdCollection<ChalRecord>& getChalCollection() const;
    /// \brief Get CLDF collection
    /// \return Const reference to the CLDF record collection
    const IdCollection<CldfRecord>& getCldfCollection() const;
    /// \brief Get CNDF collection
    /// \return Const reference to the CNDF record collection
    const IdCollection<CndfRecord>& getCndfCollection() const;
    /// \brief Get COLL collection
    /// \return Const reference to the COLL record collection
    const IdCollection<CollRecord>& getCollCollection() const;
    /// \brief Get CPTH collection
    /// \return Const reference to the CPTH record collection
    const IdCollection<CpthRecord>& getCpthCollection() const;
    /// \brief Get DLBR collection
    /// \return Const reference to the DLBR record collection
    const IdCollection<DlbrRecord>& getDlbrCollection() const;
    /// \brief Get CUR3 collection
    /// \return Const reference to the CUR3 record collection
    const IdCollection<Cur3Record>& getCur3Collection() const;
    /// \brief Get CURV collection
    /// \return Const reference to the CURV record collection
    const IdCollection<CurvRecord>& getCurvCollection() const;
    /// \brief Get DFOB collection
    /// \return Const reference to the DFOB record collection
    const IdCollection<DfobRecord>& getDfobCollection() const;
    /// \brief Get DMGT collection
    /// \return Const reference to the DMGT record collection
    const IdCollection<DmgtRecord>& getDmgtCollection() const;
    /// \brief Get DOBJ collection
    /// \return Const reference to the DOBJ record collection
    const IdCollection<DobjRecord>& getDobjCollection() const;
    /// \brief Get EFSQ collection
    /// \return Const reference to the EFSQ record collection
    const IdCollection<EfsqRecord>& getEfsqCollection() const;
    /// \brief Get EQUP collection
    /// \return Const reference to the EQUP record collection
    const IdCollection<EqupRecord>& getEqupCollection() const;
    /// \brief Get FFKW collection
    /// \return Const reference to the FFKW record collection
    const IdCollection<FfkwRecord>& getFfkwCollection() const;
    /// \brief Get FOGV collection
    /// \return Const reference to the FOGV record collection
    const IdCollection<FogvRecord>& getFogvCollection() const;
    /// \brief Get FORC collection
    /// \return Const reference to the FORC record collection
    const IdCollection<ForcRecord>& getForcCollection() const;
    /// \brief Get FSTP collection
    /// \return Const reference to the FSTP record collection
    const IdCollection<FstpRecord>& getFstpCollection() const;
    /// \brief Get FSTS collection
    /// \return Const reference to the FSTS record collection
    const IdCollection<FstsRecord>& getFstsCollection() const;
    /// \brief Get FXPD collection
    /// \return Const reference to the FXPD record collection
    const IdCollection<FxpdRecord>& getFxpdCollection() const;
    /// \brief Get GBFM collection
    /// \return Const reference to the GBFM record collection
    const IdCollection<GbfmRecord>& getGbfmCollection() const;
    /// \brief Get GBFT collection
    /// \return Const reference to the GBFT record collection
    const IdCollection<GbftRecord>& getGbftCollection() const;
    /// \brief Get GCVR collection
    /// \return Const reference to the GCVR record collection
    const IdCollection<GcvrRecord>& getGcvrCollection() const;
    /// \brief Get IMAD collection
    /// \return Const reference to the IMAD record collection
    const IdCollection<ImadRecord>& getImadCollection() const;
    /// \brief Get INNR collection
    /// \return Const reference to the INNR record collection
    const IdCollection<InnrRecord>& getInnrCollection() const;
    /// \brief Get IRES collection
    /// \return Const reference to the IRES record collection
    const IdCollection<IresRecord>& getIresCollection() const;
    /// \brief Get KSSM collection
    /// \return Const reference to the KSSM record collection
    const IdCollection<KssmRecord>& getKssmCollection() const;
    /// \brief Get LAYR collection
    /// \return Const reference to the LAYR record collection
    const IdCollection<LayrRecord>& getLayrCollection() const;
    /// \brief Get LENS collection
    /// \return Const reference to the LENS record collection
    const IdCollection<LensRecord>& getLensCollection() const;
    /// \brief Get LGDI collection
    /// \return Const reference to the LGDI record collection
    const IdCollection<LgdiRecord>& getLgdiCollection() const;
    /// \brief Get LGTM collection
    /// \return Const reference to the LGTM record collection
    const IdCollection<LgtmRecord>& getLgtmCollection() const;
    /// \brief Get LMSW collection
    /// \return Const reference to the LMSW record collection
    const IdCollection<LmswRecord>& getLmswCollection() const;
    /// \brief Get LVLB collection
    /// \return Const reference to the LVLB record collection
    const IdCollection<LvlbRecord>& getLvlbCollection() const;
    /// \brief Get LVLN collection
    /// \return Const reference to the LVLN record collection
    const IdCollection<LvlnRecord>& getLvlnCollection() const;
    /// \brief Get LVLP collection
    /// \return Const reference to the LVLP record collection
    const IdCollection<LvlpRecord>& getLvlpCollection() const;
    /// \brief Get LVSC collection
    /// \return Const reference to the LVSC record collection
    const IdCollection<LvscRecord>& getLvscCollection() const;
    /// \brief Get MAAM collection
    /// \return Const reference to the MAAM record collection
    const IdCollection<MaamRecord>& getMaamCollection() const;
    /// \brief Get MRPH collection
    /// \return Const reference to the MRPH record collection
    const IdCollection<MrhpRecord>& getMrhpCollection() const;
    /// \brief Get MTPT collection
    /// \return Const reference to the MTPT record collection
    const IdCollection<MtptRecord>& getMtptCollection() const;
    /// \brief Get NAVI collection
    /// \return Const reference to the NAVI record collection
    const IdCollection<NaviRecord>& getNaviCollection() const;
    /// \brief Get NOCM collection
    /// \return Const reference to the NOCM record collection
    const IdCollection<NocmRecord>& getNocmCollection() const;
    /// \brief Get OMOD collection
    /// \return Const reference to the OMOD record collection
    const IdCollection<OmodRecord>& getOmodCollection() const;
    /// \brief Get OSWP collection
    /// \return Const reference to the OSWP record collection
    const IdCollection<OswpRecord>& getOswpCollection() const;
    /// \brief Get OVIS collection
    /// \return Const reference to the OVIS record collection
    const IdCollection<OvisRecord>& getOvisCollection() const;
    /// \brief Get PCBN collection
    /// \return Const reference to the PCBN record collection
    const IdCollection<PcbnRecord>& getPcbnCollection() const;
    /// \brief Get PCCN collection
    /// \return Const reference to the PCCN record collection
    const IdCollection<PccnRecord>& getPccnCollection() const;
    /// \brief Get PCMT collection
    /// \return Const reference to the PCMT record collection
    const IdCollection<PcmtRecord>& getPcmtCollection() const;
    /// \brief Get PDCL collection
    /// \return Const reference to the PDCL record collection
    const IdCollection<PdclRecord>& getPdclCollection() const;
    /// \brief Get PGRE collection
    /// \return Const reference to the PGRE record collection
    const IdCollection<PgreRecord>& getPgreCollection() const;
    /// \brief Get PHZD collection
    /// \return Const reference to the PHZD record collection
    const IdCollection<PhzdRecord>& getPhzdCollection() const;
    /// \brief Get PKIN collection
    /// \return Const reference to the PKIN record collection
    const IdCollection<PkinRecord>& getPkinCollection() const;
    /// \brief Get PMFT collection
    /// \return Const reference to the PMFT record collection
    const IdCollection<PmftRecord>& getPmftCollection() const;
    /// \brief Get PSDC collection
    /// \return Const reference to the PSDC record collection
    const IdCollection<PsdcRecord>& getPsdcCollection() const;
    /// \brief Get PTST collection
    /// \return Const reference to the PTST record collection
    const IdCollection<PtstRecord>& getPtstCollection() const;
    /// \brief Get RFGP collection
    /// \return Const reference to the RFGP record collection
    const IdCollection<RfgpRecord>& getRfgpCollection() const;
    /// \brief Get RSGD collection
    /// \return Const reference to the RSGD record collection
    const IdCollection<RsgdRecord>& getRsgdCollection() const;
    /// \brief Get RSPJ collection
    /// \return Const reference to the RSPJ record collection
    const IdCollection<RspjRecord>& getRspjCollection() const;
    /// \brief Get SDLT collection
    /// \return Const reference to the SDLT record collection
    const IdCollection<SdltRecord>& getSdltCollection() const;
    /// \brief Get SECH collection
    /// \return Const reference to the SECH record collection
    const IdCollection<SechRecord>& getSechCollection() const;
    /// \brief Get SFBK collection
    /// \return Const reference to the SFBK record collection
    const IdCollection<SfbkRecord>& getSfbkCollection() const;
    /// \brief Get SFPC collection
    /// \return Const reference to the SFPC record collection
    const IdCollection<SfpcRecord>& getSfpcCollection() const;
    /// \brief Get SFPT collection
    /// \return Const reference to the SFPT record collection
    const IdCollection<SfptRecord>& getSfptCollection() const;
    /// \brief Get SFTR collection
    /// \return Const reference to the SFTR record collection
    const IdCollection<SftrRecord>& getSftrCollection() const;
    /// \brief Get SMBN collection
    /// \return Const reference to the SMBN record collection
    const IdCollection<SmbnRecord>& getSmbnCollection() const;
    /// \brief Get SMEN collection
    /// \return Const reference to the SMEN record collection
    const IdCollection<SmenRecord>& getSmenCollection() const;
    /// \brief Get SPCH collection
    /// \return Const reference to the SPCH record collection
    const IdCollection<SpchRecord>& getSpchCollection() const;
    /// \brief Get STAG collection
    /// \return Const reference to the STAG record collection
    const IdCollection<StagRecord>& getStagCollection() const;
    /// \brief Get STBH collection
    /// \return Const reference to the STBH record collection
    const IdCollection<StbhRecord>& getStbhCollection() const;
    /// \brief Get STDT collection
    /// \return Const reference to the STDT record collection
    const IdCollection<StdtRecord>& getStdtCollection() const;
    /// \brief Get STMP collection
    /// \return Const reference to the STMP record collection
    const IdCollection<StmpRecord>& getStmpCollection() const;
    /// \brief Get STND collection
    /// \return Const reference to the STND record collection
    const IdCollection<StndRecord>& getStndCollection() const;
    /// \brief Get SUNP collection
    /// \return Const reference to the SUNP record collection
    const IdCollection<SunpRecord>& getSunpCollection() const;
    /// \brief Get TMLM collection
    /// \return Const reference to the TMLM record collection
    const IdCollection<TmlmRecord>& getTmlmCollection() const;
    /// \brief Get TODD collection
    /// \return Const reference to the TODD record collection
    const IdCollection<ToddRecord>& getToddCollection() const;
    /// \brief Get TRAV collection
    /// \return Const reference to the TRAV record collection
    const IdCollection<TravRecord>& getTravCollection() const;
    /// \brief Get TRNS collection
    /// \return Const reference to the TRNS record collection
    const IdCollection<TrnsRecord>& getTrnsCollection() const;
    /// \brief Get VOLI collection
    /// \return Const reference to the VOLI record collection
    const IdCollection<VoliRecord>& getVoliCollection() const;
    /// \brief Get VTYP collection
    /// \return Const reference to the VTYP record collection
    const IdCollection<VtypRecord>& getVtypCollection() const;
    /// \brief Get WBAR collection
    /// \return Const reference to the WBAR record collection
    const IdCollection<WbarRecord>& getWbarCollection() const;
    /// \brief Get WKMF collection
    /// \return Const reference to the WKMF record collection
    const IdCollection<WkmfRecord>& getWkmfCollection() const;
    /// \brief Get WTHS collection
    /// \return Const reference to the WTHS record collection
    const IdCollection<WthsRecord>& getWthsCollection() const;
    /// \brief Get WWED collection
    /// \return Const reference to the WWED record collection
    const IdCollection<WwedRecord>& getWwedCollection() const;
    /// \brief Get ZOOM collection
    /// \return Const reference to the ZOOM record collection
    const IdCollection<ZoomRecord>& getZoomCollection() const;

    // --- Non-const overloads for mutation ---

    /// \brief Get game settings collection (mutable)
    /// \return Reference to the game settings collection for modification
    IdCollection<GameSetting>& getGameSettings();
    /// \brief Get metadata collection (mutable)
    /// \return Reference to the metadata collection for modification
    Collection<MetaData>& getMetaData();
    /// \brief Get NPC collection (mutable)
    /// \return Reference to the NPC record collection for modification
    IdCollection<NpcRecord>& getNpcCollection();
    /// \brief Get weapon collection (mutable)
    /// \return Reference to the weapon record collection for modification
    IdCollection<WeaponRecord>& getWeaponCollection();
    /// \brief Get armor collection (mutable)
    /// \return Reference to the armor record collection for modification
    IdCollection<ArmorRecord>& getArmorCollection();
    /// \brief Get spell collection (mutable)
    /// \return Reference to the spell record collection for modification
    IdCollection<SpellRecord>& getSpellCollection();
    /// \brief Get magic effect collection (mutable)
    /// \return Reference to the magic effect record collection for modification
    IdCollection<MagicRecord>& getMagicCollection();
    /// \brief Get quest collection (mutable)
    /// \return Reference to the quest record collection for modification
    IdCollection<QuestRecord>& getQuestCollection();
    /// \brief Get dialogue collection (mutable)
    /// \return Reference to the dialogue record collection for modification
    IdCollection<DialRecord>& getDialCollection();
    /// \brief Get dialogue info collection (mutable)
    /// \return Reference to the dialogue info record collection for modification
    IdCollection<InfoRecord>& getInfoCollection();
    /// \brief Get global variable collection (mutable)
    /// \return Reference to the global variable collection for modification
    IdCollection<GlobalVariable>& getGlobCollection();
    /// \brief Get location reference collection (mutable)
    /// \return Reference to the location reference type collection for modification
    IdCollection<LocationRefType>& getLcrtCollection();
    /// \brief Get package collection (mutable)
    /// \return Reference to the package record collection for modification
    IdCollection<PackageRecord>& getPackCollection();
    /// \brief Get tree collection (mutable)
    /// \return Reference to the tree record collection for modification
    IdCollection<TreeRecord>& getTreeCollection();
    /// \brief Get alchemy collection (mutable)
    /// \return Reference to the alchemy record collection for modification
    IdCollection<AlchRecord>& getAlchCollection();
    /// \brief Get ingredient collection (mutable)
    /// \return Reference to the ingredient record collection for modification
    IdCollection<IngrRecord>& getIngrCollection();
    /// \brief Get container collection (mutable)
    /// \return Reference to the container record collection for modification
    IdCollection<ContRecord>& getContCollection();
    /// \brief Get enchantment collection (mutable)
    /// \return Reference to the enchantment record collection for modification
    IdCollection<EnchRecord>& getEnchCollection();
    /// \brief Get book collection (mutable)
    /// \return Reference to the book record collection for modification
    IdCollection<BookRecord>& getBookCollection();
    /// \brief Get misc item collection (mutable)
    /// \return Reference to the misc item record collection for modification
    IdCollection<MiscRecord>& getMiscCollection();
    /// \brief Get activator collection (mutable)
    /// \return Reference to the activator record collection for modification
    IdCollection<ActiRecord>& getActiCollection();
    /// \brief Get static collection (mutable)
    /// \return Reference to the static record collection for modification
    IdCollection<StatRecord>& getStatCollection();
    /// \brief Get race collection (mutable)
    /// \return Reference to the race record collection for modification
    IdCollection<RaceRecord>& getRaceCollection();
    /// \brief Get class collection (mutable)
    /// \return Reference to the class record collection for modification
    IdCollection<ClassRecord>& getClassCollection();
    /// \brief Get faction collection (mutable)
    /// \return Reference to the faction record collection for modification
    IdCollection<FactRecord>& getFactCollection();
    /// \brief Get perk collection (mutable)
    /// \return Reference to the perk record collection for modification
    IdCollection<PerkRecord>& getPerkCollection();
    /// \brief Get cell collection (mutable)
    /// \return Reference to the cell record collection for modification
    IdCollection<CellRecord>& getCellCollection();
    /// \brief Get worldspace collection (mutable)
    /// \return Reference to the worldspace record collection for modification
    IdCollection<WorldspaceRecord>& getWorldspaceCollection();
    /// \brief Get location collection (mutable)
    /// \return Reference to the location record collection for modification
    IdCollection<LocationRecord>& getLocationCollection();
    /// \brief Get planet collection (mutable)
    /// \return Reference to the planet record collection for modification
    IdCollection<PndRecord>& getPlanetCollection();
    /// \brief Get reference collection (mutable)
    /// \return Reference to the reference record collection for modification
    IdCollection<RefrRecord>& getRefrCollection();
    /// \brief Get material collection (mutable)
    /// \return Reference to the material record collection for modification
    IdCollection<MaterialRecord>& getMaterialCollection();
    /// \brief Get landscape collection (mutable)
    /// \return Reference to the landscape record collection for modification
    IdCollection<LandRecord>& getLandCollection();
    /// \brief Get sound collection (mutable)
    /// \return Reference to the sound record collection for modification
    IdCollection<SounRecord>& getSounCollection();
    /// \brief Get weather collection (mutable)
    /// \return Reference to the weather record collection for modification
    IdCollection<WthrRecord>& getWthrCollection();
    /// \brief Get land texture collection (mutable)
    /// \return Reference to the land texture record collection for modification
    IdCollection<LtexRecord>& getLtexCollection();
    /// \brief Get SCEN collection (mutable)
    /// \return Reference to the SCEN record collection for modification
    IdCollection<ScenRecord>& getScenCollection();
    /// \brief Get AMMO collection (mutable)
    /// \return Reference to the AMMO record collection for modification
    IdCollection<AmmoRecord>& getAmmoCollection();
    /// \brief Get APPA collection (mutable)
    /// \return Reference to the APPA record collection for modification
    IdCollection<AppaRecord>& getAppaCollection();
    /// \brief Get AVIF collection (mutable)
    /// \return Reference to the AVIF record collection for modification
    IdCollection<ActorValueInfoRecord>& getAvifCollection();
    /// \brief Get BSGN collection (mutable)
    /// \return Reference to the BSGN record collection for modification
    IdCollection<BsgnRecord>& getBsgnCollection();
    /// \brief Get CLMT collection (mutable)
    /// \return Reference to the CLMT record collection for modification
    IdCollection<ClimateRecord>& getClmtCollection();
    /// \brief Get CLOT collection (mutable)
    /// \return Reference to the CLOT record collection for modification
    IdCollection<ClotRecord>& getClotCollection();
    /// \brief Get COBJ collection (mutable)
    /// \return Reference to the COBJ record collection for modification
    IdCollection<CobjRecord>& getCobjCollection();
    /// \brief Get CREA collection (mutable)
    /// \return Reference to the CREA record collection for modification
    IdCollection<CreatureRecord>& getCreatureCollection();
    /// \brief Get CSTY collection (mutable)
    /// \return Reference to the CSTY record collection for modification
    IdCollection<CstyRecord>& getCstyCollection();
    /// \brief Get DOOR collection (mutable)
    /// \return Reference to the DOOR record collection for modification
    IdCollection<DoorRecord>& getDoorCollection();
    /// \brief Get EFSH collection (mutable)
    /// \return Reference to the EFSH record collection for modification
    IdCollection<EfshRecord>& getEfshCollection();
    /// \brief Get EXPL collection (mutable)
    /// \return Reference to the EXPL record collection for modification
    IdCollection<ExplRecord>& getExplCollection();
    /// \brief Get EYES collection (mutable)
    /// \return Reference to the EYES record collection for modification
    IdCollection<EyesRecord>& getEyesCollection();
    /// \brief Get FLOR collection (mutable)
    /// \return Reference to the FLOR record collection for modification
    IdCollection<FlorRecord>& getFlorCollection();
    /// \brief Get FLST collection (mutable)
    /// \return Reference to the FLST record collection for modification
    IdCollection<FormListRecord>& getFlstCollection();
    /// \brief Get FURN collection (mutable)
    /// \return Reference to the FURN record collection for modification
    IdCollection<FurnRecord>& getFurnCollection();
    /// \brief Get GRAS collection (mutable)
    /// \return Reference to the GRAS record collection for modification
    IdCollection<GrassRecord>& getGrassCollection();
    /// \brief Get HAIR collection (mutable)
    /// \return Reference to the HAIR record collection for modification
    IdCollection<HairRecord>& getHairCollection();
    /// \brief Get IDLE collection (mutable)
    /// \return Reference to the IDLE record collection for modification
    IdCollection<IdleAnimationRecord>& getIdleCollection();
    /// \brief Get IDLM collection (mutable)
    /// \return Reference to the IDLM record collection for modification
    IdCollection<IdleMarkerRecord>& getIdlmCollection();
    /// \brief Get IMGS collection (mutable)
    /// \return Reference to the IMGS record collection for modification
    IdCollection<ImgsRecord>& getImgsCollection();
    /// \brief Get KEYM collection (mutable)
    /// \return Reference to the KEYM record collection for modification
    IdCollection<KeymRecord>& getKeymCollection();
    /// \brief Get KYWD collection (mutable)
    /// \return Reference to the KYWD record collection for modification
    IdCollection<KeywordRecord>& getKywdCollection();
    /// \brief Get LIGH collection (mutable)
    /// \return Reference to the LIGH record collection for modification
    IdCollection<LighRecord>& getLighCollection();
    /// \brief Get LSCR collection (mutable)
    /// \return Reference to the LSCR record collection for modification
    IdCollection<LoadScreenRecord>& getLscrCollection();
    /// \brief Get LVLC collection (mutable)
    /// \return Reference to the LVLC record collection for modification
    IdCollection<LvlcRecord>& getLvlcCollection();
    /// \brief Get LVLI collection (mutable)
    /// \return Reference to the LVLI record collection for modification
    IdCollection<LvliRecord>& getLvliCollection();
    /// \brief Get LVSP collection (mutable)
    /// \return Reference to the LVSP record collection for modification
    IdCollection<LvspRecord>& getLvspCollection();
    /// \brief Get MESG collection (mutable)
    /// \return Reference to the MESG record collection for modification
    IdCollection<MesgRecord>& getMesgCollection();
    /// \brief Get MSTT collection (mutable)
    /// \return Reference to the MSTT record collection for modification
    IdCollection<MsttRecord>& getMsttCollection();
    /// \brief Get TACT collection (mutable)
    /// \return Reference to the TACT record collection for modification
    IdCollection<TactRecord>& getTactCollection();
    /// \brief Get NAVM collection (mutable)
    /// \return Reference to the NAVM record collection for modification
    IdCollection<NavmRecord>& getNavmCollection();
    /// \brief Get NOTE collection (mutable)
    /// \return Reference to the NOTE record collection for modification
    IdCollection<NoteRecord>& getNoteCollection();
    /// \brief Get OTFT collection (mutable)
    /// \return Reference to the OTFT record collection for modification
    IdCollection<OutfitRecord>& getOtftCollection();
    /// \brief Get PROJ collection (mutable)
    /// \return Reference to the PROJ record collection for modification
    IdCollection<ProjRecord>& getProjCollection();
    /// \brief Get REGN collection (mutable)
    /// \return Reference to the REGN record collection for modification
    IdCollection<RegionRecord>& getRegnCollection();
    /// \brief Get ROAD collection (mutable)
    /// \return Reference to the ROAD record collection for modification
    IdCollection<RoadRecord>& getRoadCollection();
    /// \brief Get SCPT collection (mutable)
    /// \return Reference to the SCPT record collection for modification
    IdCollection<ScriptRecord>& getScptCollection();
    /// \brief Get SCRL collection (mutable)
    /// \return Reference to the SCRL record collection for modification
    IdCollection<ScrRecord>& getScrlCollection();
    /// \brief Get SLGM collection (mutable)
    /// \return Reference to the SLGM record collection for modification
    IdCollection<SlgmRecord>& getSlgmCollection();
    /// \brief Get SMQN collection (mutable)
    /// \return Reference to the SMQN record collection for modification
    IdCollection<SmqnRecord>& getSmqnCollection();
    /// \brief Get SPGD collection (mutable)
    /// \return Reference to the SPGD record collection for modification
    IdCollection<SpgdRecord>& getSpgdCollection();
    /// \brief Get SCOL collection (mutable)
    /// \return Reference to the SCOL record collection for modification
    IdCollection<StaticCollectionRecord>& getScolCollection();
    /// \brief Get TXST collection (mutable)
    /// \return Reference to the TXST record collection for modification
    IdCollection<TextureSetRecord>& getTxstCollection();
    /// \brief Get WATR collection (mutable)
    /// \return Reference to the WATR record collection for modification
    IdCollection<WateRecord>& getWateCollection();
    /// \brief Get ANIO collection (mutable)
    /// \return Reference to the ANIO record collection for modification
    IdCollection<AnioRecord>& getAnioCollection();
    /// \brief Get ARTV collection (mutable)
    /// \return Reference to the ARTV record collection for modification
    IdCollection<ArtvRecord>& getArtvCollection();
    /// \brief Get CLFM collection (mutable)
    /// \return Reference to the CLFM record collection for modification
    IdCollection<ClfmRecord>& getClfmCollection();
    /// \brief Get DEBR collection (mutable)
    /// \return Reference to the DEBR record collection for modification
    IdCollection<DebrRecord>& getDebrCollection();
    /// \brief Get ECZN collection (mutable)
    /// \return Reference to the ECZN record collection for modification
    IdCollection<EcznRecord>& getEcznCollection();
    /// \brief Get HAZD collection (mutable)
    /// \return Reference to the HAZD record collection for modification
    IdCollection<HazdRecord>& getHazdCollection();
    /// \brief Get IPCT collection (mutable)
    /// \return Reference to the IPCT record collection for modification
    IdCollection<IpctRecord>& getIpctCollection();
    /// \brief Get IPDS collection (mutable)
    /// \return Reference to the IPDS record collection for modification
    IdCollection<IpdsRecord>& getIpdsCollection();
    /// \brief Get MUST collection (mutable)
    /// \return Reference to the MUST record collection for modification
    IdCollection<MustRecord>& getMustCollection();
    /// \brief Get RELA collection (mutable)
    /// \return Reference to the RELA record collection for modification
    IdCollection<RelaRecord>& getRelaCollection();
    /// \brief Get REVB collection (mutable)
    /// \return Reference to the REVB record collection for modification
    IdCollection<RevbRecord>& getRevbCollection();
    /// \brief Get SHOU collection (mutable)
    /// \return Reference to the SHOU record collection for modification
    IdCollection<ShouRecord>& getShouCollection();
    /// \brief Get HDPT collection (mutable)
    /// \return Reference to the HDPT record collection for modification
    IdCollection<HdptRecord>& getHdptCollection();
    /// \brief Get TERM collection (mutable)
    /// \return Reference to the TERM record collection for modification
    IdCollection<TermRecord>& getTermCollection();
    /// \brief Get MATT collection (mutable)
    /// \return Reference to the MATT record collection for modification
    IdCollection<MattRecord>& getMattCollection();
    /// \brief Get MOVT collection (mutable)
    /// \return Reference to the MOVT record collection for modification
    IdCollection<MovtRecord>& getMovtCollection();
    /// \brief Get MUSC collection (mutable)
    /// \return Reference to the MUSC record collection for modification
    IdCollection<MuscRecord>& getMuscCollection();
    IdCollection<AactRecord>& getAactCollection();
    IdCollection<AamdRecord>& getAamdCollection();
    IdCollection<AapdRecord>& getAapdCollection();
    IdCollection<AchrRecord>& getAchrCollection();
    IdCollection<AddnRecord>& getAddnCollection();
    IdCollection<AffeRecord>& getAffeCollection();
    IdCollection<AmbsRecord>& getAmbsCollection();
    IdCollection<AmdlRecord>& getAmdlCollection();
    IdCollection<AopfRecord>& getAopfCollection();
    IdCollection<AopsRecord>& getAopsCollection();
    IdCollection<AoruRecord>& getAoruCollection();
    IdCollection<ArmaRecord>& getArmaCollection();
    IdCollection<ArtoRecord>& getArtoCollection();
    IdCollection<AspcRecord>& getAspcCollection();
    IdCollection<AtmoRecord>& getAtmoCollection();
    IdCollection<AvmdRecord>& getAvmdCollection();
    IdCollection<BiomRecord>& getBiomCollection();
    IdCollection<BmmoRecord>& getBmmoCollection();
    IdCollection<BmodRecord>& getBmodCollection();
    IdCollection<BndsRecord>& getBndsCollection();
    IdCollection<BptdRecord>& getBptdCollection();
    IdCollection<CamsRecord>& getCamsCollection();
    IdCollection<ChalRecord>& getChalCollection();
    IdCollection<CldfRecord>& getCldfCollection();
    IdCollection<CndfRecord>& getCndfCollection();
    IdCollection<CollRecord>& getCollCollection();
    IdCollection<CpthRecord>& getCpthCollection();
    IdCollection<DlbrRecord>& getDlbrCollection();
    IdCollection<Cur3Record>& getCur3Collection();
    IdCollection<CurvRecord>& getCurvCollection();
    IdCollection<DfobRecord>& getDfobCollection();
    IdCollection<DmgtRecord>& getDmgtCollection();
    IdCollection<DobjRecord>& getDobjCollection();
    IdCollection<EfsqRecord>& getEfsqCollection();
    IdCollection<EqupRecord>& getEqupCollection();
    /// \brief Get FFKW collection (mutable)
    /// \return Reference to the FFKW record collection for modification
    IdCollection<FfkwRecord>& getFfkwCollection();
    /// \brief Get FOGV collection (mutable)
    /// \return Reference to the FOGV record collection for modification
    IdCollection<FogvRecord>& getFogvCollection();
    /// \brief Get FORC collection (mutable)
    /// \return Reference to the FORC record collection for modification
    IdCollection<ForcRecord>& getForcCollection();
    /// \brief Get FSTP collection (mutable)
    /// \return Reference to the FSTP record collection for modification
    IdCollection<FstpRecord>& getFstpCollection();
    /// \brief Get FSTS collection (mutable)
    /// \return Reference to the FSTS record collection for modification
    IdCollection<FstsRecord>& getFstsCollection();
    /// \brief Get FXPD collection (mutable)
    /// \return Reference to the FXPD record collection for modification
    IdCollection<FxpdRecord>& getFxpdCollection();
    /// \brief Get GBFM collection (mutable)
    /// \return Reference to the GBFM record collection for modification
    IdCollection<GbfmRecord>& getGbfmCollection();
    /// \brief Get GBFT collection (mutable)
    /// \return Reference to the GBFT record collection for modification
    IdCollection<GbftRecord>& getGbftCollection();
    /// \brief Get GCVR collection (mutable)
    /// \return Reference to the GCVR record collection for modification
    IdCollection<GcvrRecord>& getGcvrCollection();
    /// \brief Get IMAD collection (mutable)
    /// \return Reference to the IMAD record collection for modification
    IdCollection<ImadRecord>& getImadCollection();
    /// \brief Get INNR collection (mutable)
    /// \return Reference to the INNR record collection for modification
    IdCollection<InnrRecord>& getInnrCollection();
    /// \brief Get IRES collection (mutable)
    /// \return Reference to the IRES record collection for modification
    IdCollection<IresRecord>& getIresCollection();
    /// \brief Get KSSM collection (mutable)
    /// \return Reference to the KSSM record collection for modification
    IdCollection<KssmRecord>& getKssmCollection();
    /// \brief Get LAYR collection (mutable)
    /// \return Reference to the LAYR record collection for modification
    IdCollection<LayrRecord>& getLayrCollection();
    /// \brief Get LENS collection (mutable)
    /// \return Reference to the LENS record collection for modification
    IdCollection<LensRecord>& getLensCollection();
    /// \brief Get LGDI collection (mutable)
    /// \return Reference to the LGDI record collection for modification
    IdCollection<LgdiRecord>& getLgdiCollection();
    /// \brief Get LGTM collection (mutable)
    /// \return Reference to the LGTM record collection for modification
    IdCollection<LgtmRecord>& getLgtmCollection();
    /// \brief Get LMSW collection (mutable)
    /// \return Reference to the LMSW record collection for modification
    IdCollection<LmswRecord>& getLmswCollection();
    /// \brief Get LVLB collection (mutable)
    /// \return Reference to the LVLB record collection for modification
    IdCollection<LvlbRecord>& getLvlbCollection();
    /// \brief Get LVLN collection (mutable)
    /// \return Reference to the LVLN record collection for modification
    IdCollection<LvlnRecord>& getLvlnCollection();
    /// \brief Get LVLP collection (mutable)
    /// \return Reference to the LVLP record collection for modification
    IdCollection<LvlpRecord>& getLvlpCollection();
    /// \brief Get LVSC collection (mutable)
    /// \return Reference to the LVSC record collection for modification
    IdCollection<LvscRecord>& getLvscCollection();
    /// \brief Get MAAM collection (mutable)
    /// \return Reference to the MAAM record collection for modification
    IdCollection<MaamRecord>& getMaamCollection();
    /// \brief Get MRPH collection (mutable)
    /// \return Reference to the MRPH record collection for modification
    IdCollection<MrhpRecord>& getMrhpCollection();
    /// \brief Get MTPT collection (mutable)
    /// \return Reference to the MTPT record collection for modification
    IdCollection<MtptRecord>& getMtptCollection();
    /// \brief Get NAVI collection (mutable)
    /// \return Reference to the NAVI record collection for modification
    IdCollection<NaviRecord>& getNaviCollection();
    /// \brief Get NOCM collection (mutable)
    /// \return Reference to the NOCM record collection for modification
    IdCollection<NocmRecord>& getNocmCollection();
    /// \brief Get OMOD collection (mutable)
    /// \return Reference to the OMOD record collection for modification
    IdCollection<OmodRecord>& getOmodCollection();
    /// \brief Get OSWP collection (mutable)
    /// \return Reference to the OSWP record collection for modification
    IdCollection<OswpRecord>& getOswpCollection();
    /// \brief Get OVIS collection (mutable)
    /// \return Reference to the OVIS record collection for modification
    IdCollection<OvisRecord>& getOvisCollection();
    /// \brief Get PCBN collection (mutable)
    /// \return Reference to the PCBN record collection for modification
    IdCollection<PcbnRecord>& getPcbnCollection();
    /// \brief Get PCCN collection (mutable)
    /// \return Reference to the PCCN record collection for modification
    IdCollection<PccnRecord>& getPccnCollection();
    /// \brief Get PCMT collection (mutable)
    /// \return Reference to the PCMT record collection for modification
    IdCollection<PcmtRecord>& getPcmtCollection();
    /// \brief Get PDCL collection (mutable)
    /// \return Reference to the PDCL record collection for modification
    IdCollection<PdclRecord>& getPdclCollection();
    /// \brief Get PGRE collection (mutable)
    /// \return Reference to the PGRE record collection for modification
    IdCollection<PgreRecord>& getPgreCollection();
    /// \brief Get PHZD collection (mutable)
    /// \return Reference to the PHZD record collection for modification
    IdCollection<PhzdRecord>& getPhzdCollection();
    /// \brief Get PKIN collection (mutable)
    /// \return Reference to the PKIN record collection for modification
    IdCollection<PkinRecord>& getPkinCollection();
    /// \brief Get PMFT collection (mutable)
    /// \return Reference to the PMFT record collection for modification
    IdCollection<PmftRecord>& getPmftCollection();
    /// \brief Get PSDC collection (mutable)
    /// \return Reference to the PSDC record collection for modification
    IdCollection<PsdcRecord>& getPsdcCollection();
    /// \brief Get PTST collection (mutable)
    /// \return Reference to the PTST record collection for modification
    IdCollection<PtstRecord>& getPtstCollection();
    /// \brief Get RFGP collection (mutable)
    /// \return Reference to the RFGP record collection for modification
    IdCollection<RfgpRecord>& getRfgpCollection();
    /// \brief Get RSGD collection (mutable)
    /// \return Reference to the RSGD record collection for modification
    IdCollection<RsgdRecord>& getRsgdCollection();
    /// \brief Get RSPJ collection (mutable)
    /// \return Reference to the RSPJ record collection for modification
    IdCollection<RspjRecord>& getRspjCollection();
    /// \brief Get SDLT collection (mutable)
    /// \return Reference to the SDLT record collection for modification
    IdCollection<SdltRecord>& getSdltCollection();
    /// \brief Get SECH collection (mutable)
    /// \return Reference to the SECH record collection for modification
    IdCollection<SechRecord>& getSechCollection();
    /// \brief Get SFBK collection (mutable)
    /// \return Reference to the SFBK record collection for modification
    IdCollection<SfbkRecord>& getSfbkCollection();
    /// \brief Get SFPC collection (mutable)
    /// \return Reference to the SFPC record collection for modification
    IdCollection<SfpcRecord>& getSfpcCollection();
    /// \brief Get SFPT collection (mutable)
    /// \return Reference to the SFPT record collection for modification
    IdCollection<SfptRecord>& getSfptCollection();
    /// \brief Get SFTR collection (mutable)
    /// \return Reference to the SFTR record collection for modification
    IdCollection<SftrRecord>& getSftrCollection();
    /// \brief Get SMBN collection (mutable)
    /// \return Reference to the SMBN record collection for modification
    IdCollection<SmbnRecord>& getSmbnCollection();
    /// \brief Get SMEN collection (mutable)
    /// \return Reference to the SMEN record collection for modification
    IdCollection<SmenRecord>& getSmenCollection();
    /// \brief Get SPCH collection (mutable)
    /// \return Reference to the SPCH record collection for modification
    IdCollection<SpchRecord>& getSpchCollection();
    /// \brief Get STAG collection (mutable)
    /// \return Reference to the STAG record collection for modification
    IdCollection<StagRecord>& getStagCollection();
    /// \brief Get STBH collection (mutable)
    /// \return Reference to the STBH record collection for modification
    IdCollection<StbhRecord>& getStbhCollection();
    /// \brief Get STDT collection (mutable)
    /// \return Reference to the STDT record collection for modification
    IdCollection<StdtRecord>& getStdtCollection();
    /// \brief Get STMP collection (mutable)
    /// \return Reference to the STMP record collection for modification
    IdCollection<StmpRecord>& getStmpCollection();
    /// \brief Get STND collection (mutable)
    /// \return Reference to the STND record collection for modification
    IdCollection<StndRecord>& getStndCollection();
    /// \brief Get SUNP collection (mutable)
    /// \return Reference to the SUNP record collection for modification
    IdCollection<SunpRecord>& getSunpCollection();
    /// \brief Get TMLM collection (mutable)
    /// \return Reference to the TMLM record collection for modification
    IdCollection<TmlmRecord>& getTmlmCollection();
    /// \brief Get TODD collection (mutable)
    /// \return Reference to the TODD record collection for modification
    IdCollection<ToddRecord>& getToddCollection();
    /// \brief Get TRAV collection (mutable)
    /// \return Reference to the TRAV record collection for modification
    IdCollection<TravRecord>& getTravCollection();
    /// \brief Get TRNS collection (mutable)
    /// \return Reference to the TRNS record collection for modification
    IdCollection<TrnsRecord>& getTrnsCollection();
    /// \brief Get VOLI collection (mutable)
    /// \return Reference to the VOLI record collection for modification
    IdCollection<VoliRecord>& getVoliCollection();
    /// \brief Get VTYP collection (mutable)
    /// \return Reference to the VTYP record collection for modification
    IdCollection<VtypRecord>& getVtypCollection();
    /// \brief Get WBAR collection (mutable)
    /// \return Reference to the WBAR record collection for modification
    IdCollection<WbarRecord>& getWbarCollection();
    /// \brief Get WKMF collection (mutable)
    /// \return Reference to the WKMF record collection for modification
    IdCollection<WkmfRecord>& getWkmfCollection();
    /// \brief Get WTHS collection (mutable)
    /// \return Reference to the WTHS record collection for modification
    IdCollection<WthsRecord>& getWthsCollection();
    /// \brief Get WWED collection (mutable)
    /// \return Reference to the WWED record collection for modification
    IdCollection<WwedRecord>& getWwedCollection();
    /// \brief Get ZOOM collection (mutable)
    /// \return Reference to the ZOOM record collection for modification
    IdCollection<ZoomRecord>& getZoomCollection();

    /// \brief Get collection by record type (const version)
    /// \param type Record type identifier
    /// \return Const pointer to the collection, or nullptr if not found
    const BaseCollection* getCollectionByType(CkId::Type type) const;
    /// \brief Get collection by record type (non-const version)
    /// \param type Record type identifier
    /// \return Pointer to the collection, or nullptr if not found
    BaseCollection* getCollectionByType(CkId::Type type);

    /// \brief Get (creating on first use) the generic TES3 collection for an
    /// on-disk Morrowind record code (e.g. NAME('GMST')). Morrowind records
    /// carry no form id, so collections key on the synthetic in-memory form id.
    IdCollection<Tes3Record>* tes3CollectionFor(NAME code);

    /// \brief Monotonic synthetic form id for TES3 records.
    quint32 nextTes3FormId() { return m_nextTes3FormId++; }

    /// \brief Map an on-disk Morrowind record code to a CkId::Type.
    static CkId::Type tes3TypeForName(NAME code);

    /// \brief Every on-disk Morrowind record code with a CkId::Type mapping.
    static QVector<NAME> tes3MappedCodes();

    /// \brief Map a CkId::Type to its on-disk record code (0 if unknown).
    static NAME recordNameForType(CkId::Type type)
    {
        return typeNameFor(static_cast<int>(type));
    }

    /// \brief All TES3 type codes currently in use.
    QVector<NAME> tes3CollectionCodes() const;

    /// \brief Write every saveable TES3 record to \p writer. Morrowind files
    /// have no GRUPs, so the plugin's load order is replayed flat and any
    /// records added after load are appended.
    void saveTes3Records(ESMWriter& writer);

    /// \brief Placed references embedded in one TES3 CELL record, in file order.
    QVector<Tes3CellRef> tes3CellRefs(quint32 cellFormId) const;

    /// \brief Model path of the first TES3 base object named \p editorId that
    /// carries a model subrecord ("" when no such record exists).
    QString tes3ModelPathForName(const QString& editorId) const;

    /// \brief Get all collections as a vector
    /// \return Vector of all record collection pointers
    QVector<IRecordCollection*> allCollections();
    /// \brief Get all collections as a vector (const)
    /// \return Vector of all record collection pointers
    QVector<IRecordCollection*> allCollections() const;

    /// \brief Collection type pairing structure
    struct TypedCollection {
        IRecordCollection* collection;  ///< Pointer to the collection
        CkId::Type type;                ///< Record type enum
    };
    /// \brief Get all collections with their types
    /// \return Vector of TypedCollection pairs
    QVector<TypedCollection> allCollectionsWithTypes();
    /// \brief Get all collections with their types (const)
    /// \return Vector of TypedCollection pairs
    QVector<TypedCollection> allCollectionsWithTypes() const;

    /// \brief Clone a record from source to destination
    /// \param type Record type to clone
    /// \param src Editor ID of source record
    /// \param dest Editor ID for cloned record
    /// \return true if clone successful
    bool cloneRecord(CkId::Type type, const QString& src, const QString& dest);

    /// \brief Clone a record with undo support
    /// \param type Record type to clone
    /// \param src Editor ID of source record
    /// \param dest Editor ID for cloned record
    /// \return true if clone successful
    bool cloneRecordWithUndo(CkId::Type type, const QString& src, const QString& dest);

    /// \brief Batch clone multiple records with undo support
    /// \param type Record type to clone
    /// \param srcIds List of source editor IDs
    /// \param destIds List of destination editor IDs (one-to-one with srcIds)
    void batchCloneWithUndo(CkId::Type type, const QVector<QString>& srcIds, const QVector<QString>& destIds);

    /// \brief Batch set editor ID for multiple records with undo support
    /// \param type Record type to modify
    /// \param srcIds List of record editor IDs to modify
    /// \param newEditorId New editor ID to assign to all specified records
    void batchSetEditorIdWithUndo(CkId::Type type, const QVector<QString>& srcIds, const QString& newEditorId);

    /// \brief Remove a record by ID
    /// \param type Record type of the record to remove
    /// \param id Editor ID of the record to remove
    /// \return true if record was found and removed
    bool removeRecord(CkId::Type type, const QString& id);

    /// \brief Create new record with auto-assigned FormID
    /// \param type Record type to create (e.g., CkId::Npc_)
    /// \param editorId Optional editor ID (auto-generated if empty)
    /// \return New FormID assigned to the created record
    quint32 createNewRecord(CkId::Type type, const QString& editorId = "");

    /// \brief Conflict information structure for plugin conflicts
    struct ConflictInfo {
        CkId::Type type;        ///< Record type
        QString editorId;       ///< Editor ID of conflicting record
        int pluginIndexA;       ///< Plugin index A
        int pluginIndexB;       ///< Plugin index B
        QString pluginNameA;    ///< Plugin name A
        QString pluginNameB;    ///< Plugin name B
    };
    /// \brief Detect conflicts between loaded plugins
    /// \return QList of ConflictInfo for each detected conflict
    QList<ConflictInfo> detectConflicts();

    /// \brief Add NPC record to collection
    /// \param record Reference to the NPC record to add
    /// \return true if record was added successfully
    bool addNpc(NpcRecord& record);
    /// \brief Add weapon record to collection
    /// \param record Reference to the weapon record to add
    /// \return true if record was added successfully
    bool addWeapon(WeaponRecord& record);
    /// \brief Add armor record to collection
    /// \param record Reference to the armor record to add
    /// \return true if record was added successfully
    bool addArmor(ArmorRecord& record);
    /// \brief Add spell record to collection
    /// \param record Reference to the spell record to add
    /// \return true if record was added successfully
    bool addSpell(SpellRecord& record);
    /// \brief Add quest record to collection
    /// \param record Reference to the quest record to add
    /// \return true if record was added successfully
    bool addQuest(QuestRecord& record);
    /// \brief Add global variable record to collection
    /// \param record Reference to the global variable record to add
    /// \return true if record was added successfully
    bool addGlobVar(GlobalVariable& record);
    /// \brief Add dialogue record to collection
    /// \param record Reference to the dialogue record to add
    /// \return true if record was added successfully
    bool addDial(DialRecord& record);
    /// \brief Add dialogue info record to collection
    /// \param record Reference to the dialogue info record to add
    /// \return true if record was added successfully
    bool addInfo(InfoRecord& record);
    /// \brief Add tree record to collection
    /// \param record Reference to the tree record to add
    /// \return true if record was added successfully
    bool addTree(TreeRecord& record);
    /// \brief Add static record to collection
    /// \param record Reference to the static record to add
    /// \return true if record was added successfully
    bool addStat(StatRecord& record);
    /// \brief Add activator record to collection
    /// \param record Reference to the activator record to add
    /// \return true if record was added successfully
    bool addActi(ActiRecord& record);
    /// \brief Add misc item record to collection
    /// \param record Reference to the misc item record to add
    /// \return true if record was added successfully
    bool addMisc(MiscRecord& record);
    /// \brief Add alchemy record to collection
    /// \param record Reference to the alchemy record to add
    /// \return true if record was added successfully
    bool addAlch(AlchRecord& record);
    /// \brief Add ingredient record to collection
    /// \param record Reference to the ingredient record to add
    /// \return true if record was added successfully
    bool addIngr(IngrRecord& record);
    /// \brief Add book record to collection
    /// \param record Reference to the book record to add
    /// \return true if record was added successfully
    bool addBook(BookRecord& record);
    /// \brief Add enchantment record to collection
    /// \param record Reference to the enchantment record to add
    /// \return true if record was added successfully
    bool addEnch(EnchRecord& record);
    /// \brief Add container record to collection
    /// \param record Reference to the container record to add
    /// \return true if record was added successfully
    bool addCont(ContRecord& record);
    /// \brief Add race record to collection
    /// \param record Reference to the race record to add
    /// \return true if record was added successfully
    bool addRace(RaceRecord& record);
    /// \brief Add talking activator record to collection
    bool addTact(const TactRecord& record);
    /// \brief Add perk record to collection
    /// \param record Reference to the perk record to add
    /// \return true if record was added successfully
    bool addPerk(PerkRecord& record);
    /// \brief Add magic effect record to collection
    /// \param record Reference to the magic effect record to add
    /// \return true if record was added successfully
    bool addMagic(MagicRecord& record);
    /// \brief Add package record to collection
    /// \param record Reference to the package record to add
    /// \return true if record was added successfully
    bool addPack(PackageRecord& record);
    /// \brief Add location reference record to collection
    /// \param record Reference to the location reference type record to add
    /// \return true if record was added successfully
    bool addLcrt(LocationRefType& record);
    /// \brief Add class record to collection
    /// \param record Reference to the class record to add
    /// \return true if record was added successfully
    bool addClass(ClassRecord& record);
    /// \brief Add faction record to collection
    /// \param record Reference to the faction record to add
    /// \return true if record was added successfully
    bool addFact(FactRecord& record);
    /// \brief Add cell record to collection
    /// \param record Reference to the cell record to add
    /// \return true if record was added successfully
    bool addCell(CellRecord& record);
    /// \brief Add worldspace record to collection
    /// \param record Reference to the worldspace record to add
    /// \return true if record was added successfully
    bool addWorldspace(WorldspaceRecord& record);
    /// \brief Add location record to collection
    /// \param record Reference to the location record to add
    /// \return true if record was added successfully
    bool addLocation(LocationRecord& record);
bool addPlanet(PndRecord& record);
    /// \brief Add reference record to collection
    /// \param record Reference to the reference record to add
    /// \return true if record was added successfully
    bool addRef(RefrRecord& record);
    /// \brief Add material record to collection
    /// \param record Reference to the material record to add
    /// \return true if record was added successfully
    bool addMaterial(MaterialRecord& record);
    /// \brief Add landscape record to collection
    /// \param record Reference to the landscape record to add
    /// \return true if record was added successfully
    bool addLand(LandRecord& record);
    /// \brief Add sound record to collection
    /// \param record Reference to the sound record to add
    /// \return true if record was added successfully
    bool addSoun(SounRecord& record);
    /// \brief Add weather record to collection
    /// \param record Reference to the weather record to add
    /// \return true if record was added successfully
    bool addWthr(WthrRecord& record);
    /// \brief Add land texture record to collection
    /// \param record Reference to the land texture record to add
    /// \return true if record was added successfully
    bool addLtex(LtexRecord& record);

    /// \brief Get the main undo stack for all operations
    /// \return Pointer to the global undo stack
    UndoStack* getUndoStack();
    /// \brief Get undo stack for a specific plugin
    /// \param pluginIndex Plugin index (0 = master, 1+ = plugins)
    /// \return Pointer to the plugin's undo stack, or nullptr if not found
    UndoStack* getPluginUndoStack(int pluginIndex);
    /// \brief Set undo stack for a specific plugin
    /// \param pluginIndex Plugin index (0 = master, 1+ = plugins)
    /// \param stack Pointer to the undo stack to assign
    void setPluginUndoStack(int pluginIndex, UndoStack* stack);
    /// \brief Create a macro command for batch operations
    /// \param description Human-readable description of the batch operation
    /// \return Pointer to the newly created MacroCommand
    MacroCommand* createMacroCommand(const QString& description);
    /// \brief Get list of content file paths
    /// \return QStringList of ESM/ESP file paths loaded as content
    QStringList getContentFiles() const;

signals:
    /// \brief Emitted when record IDs change (e.g., after clone/remove)
    void idListChanged();

private:
    std::unique_ptr<ESMReader> reader;
    Header m_fallbackHeader;

    QStringList contentFiles;
    FilePaths paths;
    bool base;

    // Deferred-master index: records of master files that were indexed
    // (headers only) instead of parsed, plus the master file paths, so a
    // record type can be materialized on demand later.
    struct MasterIndexEntry
    {
        NAME type;
        quint32 formId;
        qint64 offset;
        int fileIndex;
    };
    QVector<MasterIndexEntry> m_masterIndex;
    QHash<quint32, int> m_masterIndexByFormId;
    QHash<quint32, QVector<MasterIndexEntry>> m_masterRefsByCell;
    QSet<NAME> m_materializedTypes;
    MaterializeProgressCallback m_materializeProgressCb;
    // Memo for getModelPathForFormId / editorIdForFormId. Mutable because
    // these lookups are const and resolved values don't change on masters.
    mutable QHash<quint32, QString> m_modelPathCache;
    mutable QHash<quint32, QString> m_editorIdCache;
    QStringList m_deferredMasterFiles;
    mutable std::vector<std::unique_ptr<ESMReader>> m_deferredMasterReaders;
    ESMReader* deferredMasterReader(int fileIndex) const;
    bool seekAndPrepareDeferredRecord(int fileIndex, qint64 offset, ESMReader*& outReader) const;
    QString m_lastPreloadPath;
    GameFormat::Game m_currentGame = GameFormat::Game::Unknown;

    // Generic Morrowind (TES3) record storage, keyed by on-disk record code.
    // Lazily created on first load/materialization.
    QHash<NAME, IdCollection<Tes3Record>*> m_tes3Collections;
    quint32 m_nextTes3FormId = 0xF0000000;

    // Time-sliced materialization state (see beginTypeMaterialization /
    // materializeNextBatch). All access stays on the main thread.
    void finishTypeMaterialization();
    QVector<MasterIndexEntry> m_pendingMaterialize;
    NAME m_matType = 0;
    int m_matPos = 0;
    int m_matFile = -1;
    int m_matLoaded = 0;
    int m_matTypeId = 0;
    bool m_matting = false;
    bool m_matPrevBase = false;
    int m_matLimit = 0;

    static NAME typeNameFor(int typeId);
    
    IdCollection<GameSetting> gameSettings;
    Collection<MetaData> metaData;

    IdCollection<NpcRecord> npcCollection;
    IdCollection<WeaponRecord> weaponCollection;
    IdCollection<ArmorRecord> armorCollection;
    IdCollection<SpellRecord> spellCollection;
    IdCollection<MagicRecord> magicCollection;
    IdCollection<QuestRecord> questCollection;
    IdCollection<DialRecord> dialCollection;
    IdCollection<InfoRecord> infoCollection;
    IdCollection<GlobalVariable> globCollection;
    IdCollection<LocationRefType> lcrtCollection;
    IdCollection<PackageRecord> packCollection;
    IdCollection<TreeRecord> treeCollection;
    IdCollection<AlchRecord> alchCollection;
    IdCollection<IngrRecord> ingrCollection;
    IdCollection<ContRecord> contCollection;
    IdCollection<EnchRecord> enchCollection;
    IdCollection<BookRecord> bookCollection;
    IdCollection<MiscRecord> miscCollection;
    IdCollection<ActiRecord> actiCollection;
    IdCollection<StatRecord> statCollection;
    IdCollection<RaceRecord> raceCollection;
    IdCollection<ClassRecord> classCollection;
    IdCollection<FactRecord> factCollection;
    IdCollection<PerkRecord> perkCollection;
    IdCollection<CellRecord> cellCollection;
    IdCollection<WorldspaceRecord> worldspaceCollection;
    IdCollection<LocationRecord> locationCollection;
    IdCollection<PndRecord> planetCollection;
    IdCollection<RefrRecord> refrCollection;
    IdCollection<MaterialRecord> materialCollection;
    IdCollection<LandRecord> landCollection;
    IdCollection<SounRecord> sounCollection;
    IdCollection<WthrRecord> wthrCollection;
    IdCollection<LtexRecord> ltexCollection;
    IdCollection<ScenRecord> scenCollection;
    IdCollection<AmmoRecord> ammoCollection;
    IdCollection<AppaRecord> appaCollection;
    IdCollection<ActorValueInfoRecord> avifCollection;
    IdCollection<BsgnRecord> bsgnCollection;
    IdCollection<ClimateRecord> clmtCollection;
    IdCollection<ClotRecord> clotCollection;
    IdCollection<CobjRecord> cobjCollection;
    IdCollection<CreatureRecord> creatureCollection;
    IdCollection<CstyRecord> cstyCollection;
    IdCollection<DoorRecord> doorCollection;
    IdCollection<EfshRecord> efshCollection;
    IdCollection<ExplRecord> explCollection;
    IdCollection<EyesRecord> eyesCollection;
    IdCollection<FlorRecord> florCollection;
    IdCollection<FormListRecord> flstCollection;
    IdCollection<FurnRecord> furnCollection;
    IdCollection<GrassRecord> grassCollection;
    IdCollection<HairRecord> hairCollection;
    IdCollection<IdleAnimationRecord> idleCollection;
    IdCollection<IdleMarkerRecord> idlmCollection;
    IdCollection<ImgsRecord> imgsCollection;
    IdCollection<KeymRecord> keymCollection;
    IdCollection<KeywordRecord> kywdCollection;
    IdCollection<LighRecord> lighCollection;
    IdCollection<LoadScreenRecord> lscrCollection;
    IdCollection<LvlcRecord> lvlcCollection;
    IdCollection<LvliRecord> lvliCollection;
    IdCollection<LvspRecord> lvspCollection;
    IdCollection<MesgRecord> mesgCollection;
    IdCollection<MsttRecord> msttCollection;
    IdCollection<TactRecord> tactCollection;
    IdCollection<NavmRecord> navmCollection;
    IdCollection<NoteRecord> noteCollection;
    IdCollection<OutfitRecord> otftCollection;
    IdCollection<ProjRecord> projCollection;
    IdCollection<RegionRecord> regnCollection;
    IdCollection<RoadRecord> roadCollection;
    IdCollection<ScriptRecord> scptCollection;
    IdCollection<ScrRecord> scrlCollection;
    IdCollection<SlgmRecord> slgmCollection;
    IdCollection<SmqnRecord> smqnCollection;
    IdCollection<SpgdRecord> spgdCollection;
    IdCollection<StaticCollectionRecord> scolCollection;
    IdCollection<TextureSetRecord> txstCollection;
    IdCollection<WateRecord> wateCollection;
    IdCollection<AnioRecord> anioCollection;
    IdCollection<ArtvRecord> artvCollection;
    IdCollection<ClfmRecord> clfmCollection;
    IdCollection<DebrRecord> debrCollection;
    IdCollection<EcznRecord> ecznCollection;
    IdCollection<HazdRecord> hazdCollection;
    IdCollection<IpctRecord> ipctCollection;
    IdCollection<IpdsRecord> ipdsCollection;
    IdCollection<MustRecord> mustCollection;
    IdCollection<RelaRecord> relaCollection;
    IdCollection<RevbRecord> revbCollection;
    IdCollection<ShouRecord> shouCollection;
    IdCollection<HdptRecord> hdptCollection;
    IdCollection<TermRecord> termCollection;
    IdCollection<MattRecord> mattCollection;
    IdCollection<MovtRecord> movtCollection;
    IdCollection<MuscRecord> muscCollection;
    IdCollection<AactRecord> aactCollection;
    IdCollection<AamdRecord> aamdCollection;
    IdCollection<AapdRecord> aapdCollection;
    IdCollection<AchrRecord> achrCollection;
    IdCollection<AddnRecord> addnCollection;
    IdCollection<AffeRecord> affeCollection;
    IdCollection<AmbsRecord> ambsCollection;
    IdCollection<AmdlRecord> amdlCollection;
    IdCollection<AopfRecord> aopfCollection;
    IdCollection<AopsRecord> aopsCollection;
    IdCollection<AoruRecord> aoruCollection;
    IdCollection<ArmaRecord> armaCollection;
    IdCollection<ArtoRecord> artoCollection;
    IdCollection<AspcRecord> aspcCollection;
    IdCollection<AtmoRecord> atmoCollection;
    IdCollection<AvmdRecord> avmdCollection;
    IdCollection<BiomRecord> biomCollection;
    IdCollection<BmmoRecord> bmmoCollection;
    IdCollection<BmodRecord> bmodCollection;
    IdCollection<BndsRecord> bndsCollection;
    IdCollection<BptdRecord> bptdCollection;
    IdCollection<CamsRecord> camsCollection;
    IdCollection<ChalRecord> chalCollection;
    IdCollection<CldfRecord> cldfCollection;
    IdCollection<CndfRecord> cndfCollection;
    IdCollection<CollRecord> collCollection;
    IdCollection<CpthRecord> cpthCollection;
    IdCollection<DlbrRecord> dlbrCollection;
    IdCollection<Cur3Record> cur3Collection;
    IdCollection<CurvRecord> curvCollection;
    IdCollection<DfobRecord> dfobCollection;
    IdCollection<DmgtRecord> dmgtCollection;
    IdCollection<DobjRecord> dobjCollection;
    IdCollection<EfsqRecord> efsqCollection;
    IdCollection<EqupRecord> equpCollection;
    IdCollection<FfkwRecord> ffkwCollection;
    IdCollection<FogvRecord> fogvCollection;
    IdCollection<ForcRecord> forcCollection;
    IdCollection<FstpRecord> fstpCollection;
    IdCollection<FstsRecord> fstsCollection;
    IdCollection<FxpdRecord> fxpdCollection;
    IdCollection<GbfmRecord> gbfmCollection;
    IdCollection<GbftRecord> gbftCollection;
    IdCollection<GcvrRecord> gcvrCollection;
    IdCollection<ImadRecord> imadCollection;
    IdCollection<InnrRecord> innrCollection;
    IdCollection<IresRecord> iresCollection;
    IdCollection<KssmRecord> kssmCollection;
    IdCollection<LayrRecord> layrCollection;
    IdCollection<LensRecord> lensCollection;
    IdCollection<LgdiRecord> lgdiCollection;
    IdCollection<LgtmRecord> lgtmCollection;
    IdCollection<LmswRecord> lmswCollection;
    IdCollection<LvlbRecord> lvlbCollection;
    IdCollection<LvlnRecord> lvlnCollection;
    IdCollection<LvlpRecord> lvlpCollection;
    IdCollection<LvscRecord> lvscCollection;
    IdCollection<MaamRecord> maamCollection;
    IdCollection<MrhpRecord> mrhpCollection;
    IdCollection<MtptRecord> mtptCollection;
    IdCollection<NaviRecord> naviCollection;
    IdCollection<NocmRecord> nocmCollection;
    IdCollection<OmodRecord> omodCollection;
    IdCollection<OswpRecord> oswpCollection;
    IdCollection<OvisRecord> ovisCollection;
    IdCollection<PcbnRecord> pcbnCollection;
    IdCollection<PccnRecord> pccnCollection;
    IdCollection<PcmtRecord> pcmtCollection;
    IdCollection<PdclRecord> pdclCollection;
    IdCollection<PgreRecord> pgreCollection;
    IdCollection<PhzdRecord> phzdCollection;
    IdCollection<PkinRecord> pkinCollection;
    IdCollection<PmftRecord> pmftCollection;
    IdCollection<PsdcRecord> psdcCollection;
    IdCollection<PtstRecord> ptstCollection;
    IdCollection<RfgpRecord> rfgpCollection;
    IdCollection<RsgdRecord> rsgdCollection;
    IdCollection<RspjRecord> rspjCollection;
    IdCollection<SdltRecord> sdltCollection;
    IdCollection<SechRecord> sechCollection;
    IdCollection<SfbkRecord> sfbkCollection;
    IdCollection<SfpcRecord> sfpcCollection;
    IdCollection<SfptRecord> sfptCollection;
    IdCollection<SftrRecord> sftrCollection;
    IdCollection<SmbnRecord> smbnCollection;
    IdCollection<SmenRecord> smenCollection;
    IdCollection<SpchRecord> spchCollection;
    IdCollection<StagRecord> stagCollection;
    IdCollection<StbhRecord> stbhCollection;
    IdCollection<StdtRecord> stdtCollection;
    IdCollection<StmpRecord> stmpCollection;
    IdCollection<StndRecord> stndCollection;
    IdCollection<SunpRecord> sunpCollection;
    IdCollection<TmlmRecord> tmlmCollection;
    IdCollection<ToddRecord> toddCollection;
    IdCollection<TravRecord> travCollection;
    IdCollection<TrnsRecord> trnsCollection;
    IdCollection<VoliRecord> voliCollection;
    IdCollection<VtypRecord> vtypCollection;
    IdCollection<WbarRecord> wbarCollection;
    IdCollection<WkmfRecord> wkmfCollection;
    IdCollection<WthsRecord> wthsCollection;
    IdCollection<WwedRecord> wwedCollection;
    IdCollection<ZoomRecord> zoomCollection;

    QVector<QAbstractItemModel*> models;
    QMap<CkId::Type, QAbstractItemModel*> modelIndexes;
    UndoStack* mUndoStack;
    QMap<int, UndoStack*> mPluginUndoStacks;
    quint32 mNextLocalId = 0x800;

    // Cell-children tracking for saving: the owning CELL of any placeable
    // record (REFR/ACHR/PGRE/PHZD/...) found inside a cell-children group
    // while parsing the edited file, keyed by the record's form id.
    quint32 m_lastCellFormId = 0;
    QHash<quint32, quint32> m_recordParentCell;
    // Lazy per-cell ordered child index derived from m_pluginOrder.
    mutable QHash<quint32, QVector<PluginRecordRef>> m_cellChildren;
    mutable bool m_childIndexDirty = true;

    // Records with no typed loader, preserved verbatim on the edited
    // plugin's behalf so the save pass can re-emit them.
    QVector<OpaqueRecord> m_opaqueRecords;

    // Open GRUP frames (end offset + group type) while walking the edited
    // file, so a record can tell whether it sits inside a cell-children
    // group (type 6) and should be saved back under its CELL.
    struct GrupFrame
    {
        qint64 end = 0;
        quint32 type = 0;
        quint32 cellFormId = 0;
        quint32 worldspaceFormId = 0;
    };
    QVector<GrupFrame> m_grupStack;
    bool inCellChildrenGroup(qint64 pos) const;

    // Worldspace-membership tracking for the cell list: the CELL records
    // physically following a WRLD record belong to that worldspace. Used by
    // cellsInWorldspace() and to populate WorldspaceRecord::cellIds.
    quint32 m_lastWorldspaceFormId = 0;
    QHash<quint32, quint32> m_cellParentWorldspace;
    QHash<quint32, QVector<quint32>> m_worldspaceCells;
    QHash<quint32, int> m_cellIndexByFormId;
    Strings m_strings;

    // Dialogue-branch tracking: the INFO records physically following a DIAL
    // record belong to that dialogue. Used by infosUnderDial() so the
    // dialogue editor can walk a topic's responses.
    quint32 m_lastDialFormId = 0;
    QHash<quint32, quint32> m_infoParentDial;
    // Reverse index: parent DIAL form id -> (INFO form id, INFO collection
    // index) pairs in load order. The stored index can go stale when the
    // info collection is edited (insert/remove shift positions) or is -1
    // when the caller did not know it; infosUnderDial() validates each
    // entry against the collection and repairs it with a linear scan, so
    // reads stay correct while the common case stays O(responses).
    QHash<quint32, QVector<QPair<quint32, int>>> m_dialInfoChildren;
    void appendInfoChild(quint32 dialFormId, quint32 infoFormId, int infoIndex);
    void removeInfoChild(quint32 dialFormId, quint32 infoFormId);

    // Flat load order of the edited plugin's own records, recorded during
    // eager load (GRUP headers excluded). Lets the save path replay the
    // source layout so an untouched round-trip is payload-identical.
    QVector<PluginRecordRef> m_pluginOrder;

    // editorId -> (recordCode << 32 | collectionIndex), rebuilt whenever the
    // total TES3 record count changes. TES3 names repeat, so this keeps only
    // the first model-bearing match per name.
    mutable QHash<QString, quint64> m_tes3NameIndex;
    mutable int m_tes3NameIndexCount = -1;

private slots:
    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight);
};

#endif // WORLDDATA_H
