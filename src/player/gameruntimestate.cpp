#include "gameruntimestate.hpp"

#include "../model/doc/messages.hpp"
#include "../model/tools/assetresolver.hpp"
#include "../model/tools/navmeshgenerator.hpp"
#include "../model/world/data.hpp"
#include "../../libs/components/tesfullname.hpp"
#include "../../libs/components/tier1_components.hpp"
#include "../../libs/components/tier3_components.hpp"
#include "../../libs/files/esm/conditionrecord.hpp"
#include "../../libs/files/nif/nifparser.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QQueue>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace
{

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

constexpr float kPlayerRadius = 24.0f;
constexpr float kPlayerHeight = 168.0f;
constexpr float kPlayerEyeHeight = 148.0f;
constexpr float kPlayerStepHeight = 28.0f;
constexpr float kWalkSpeed = 240.0f;
constexpr float kSprintMultiplier = 1.55f;
constexpr float kGravity = 980.0f;
constexpr float kJumpVelocity = 380.0f;
constexpr float kPapyrusUpdateInterval = 0.25f;
constexpr int kScriptWatchdogInstructions = 10000;
constexpr float kNpcAttackAnimDuration = 0.28f;
constexpr float kNpcDeathAnimDuration = 0.35f;

QString decodeZBytes(const QByteArray& raw)
{
    int end = raw.indexOf('\0');
    if (end < 0)
        end = raw.size();
    return QString::fromUtf8(raw.constData(), end);
}

QString firstSubString(const QVector<RawSubRecord>& subs, NAME tag)
{
    for (const RawSubRecord& sub : subs)
    {
        if (sub.name == tag)
            return decodeZBytes(sub.data);
    }
    return QString();
}

QByteArray firstSubBytes(const QVector<RawSubRecord>& subs, NAME tag)
{
    for (const RawSubRecord& sub : subs)
    {
        if (sub.name == tag)
            return sub.data;
    }
    return QByteArray();
}

QString fullNameFromComponents(const openck::FormComponents& components, const QString& fallback = QString())
{
    if (const auto* fn = static_cast<const tescomponents::TESFullName_Component*>(
            components.findByName(QStringLiteral("TESFullName"))))
    {
        if (!fn->fullName.isEmpty())
            return fn->fullName;
    }
    return fallback;
}

QString modelFromComponents(const openck::FormComponents& components, const QString& fallback = QString())
{
    if (const auto* mdl = static_cast<const tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel"))))
    {
        if (!mdl->modelPath.isEmpty())
            return mdl->modelPath;
    }
    return fallback;
}

QMatrix4x4 eulerRotationMatrix(const QVector3D& rotRad)
{
    QMatrix4x4 m;
    m.rotate(rotRad.z() * kRadToDeg, 0.0f, 0.0f, 1.0f);
    m.rotate(rotRad.y() * kRadToDeg, 0.0f, 1.0f, 0.0f);
    m.rotate(rotRad.x() * kRadToDeg, 1.0f, 0.0f, 0.0f);
    return m;
}

float rayAabbHitDistance(const QVector3D& origin, const QVector3D& dir,
                         const QVector3D& boxMin, const QVector3D& boxMax)
{
    float tmin = 0.0f;
    float tmax = 1e9f;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float o = origin[axis];
        const float d = dir[axis];
        if (std::abs(d) < 1e-6f)
        {
            if (o < boxMin[axis] || o > boxMax[axis])
                return -1.0f;
        }
        else
        {
            float t1 = (boxMin[axis] - o) / d;
            float t2 = (boxMax[axis] - o) / d;
            if (t1 > t2)
                std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax)
                return -1.0f;
        }
    }
    return tmin;
}

bool aabbOverlaps2D(const QVector3D& minA, const QVector3D& maxA,
                    const QVector3D& minB, const QVector3D& maxB)
{
    return (minA.x() < maxB.x() && maxA.x() > minB.x()
         && minA.y() < maxB.y() && maxA.y() > minB.y());
}

QString resolveFileCaseInsensitive(const QString& dirPath, const QString& fileName)
{
    if (dirPath.isEmpty() || fileName.isEmpty())
        return QString();
    const QDir dir(dirPath);
    if (!dir.exists())
        return QString();
    const QString direct = dir.filePath(fileName);
    if (QFileInfo::exists(direct))
        return QFileInfo(direct).absoluteFilePath();
    const QString lowerTarget = QFileInfo(fileName).fileName().toLower();
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : entries)
    {
        if (fi.fileName().toLower() == lowerTarget)
            return fi.absoluteFilePath();
    }
    return QString();
}

QString resolveRetailDataDirCandidate(const QString& hintPath)
{
    if (hintPath.trimmed().isEmpty())
        return QString();
    const QDir dir(hintPath);
    if (!dir.exists())
        return QString();
    // If hintPath already contains .esm/.bsa/.ba2 files, it is a Data directory.
    if (!dir.entryList({ QStringLiteral("*.esm"), QStringLiteral("*.bsa"), QStringLiteral("*.ba2") },
                       QDir::Files | QDir::NoDotAndDotDot).isEmpty())
    {
        return dir.absolutePath();
    }
    for (const QString& sub : { QStringLiteral("Data"), QStringLiteral("Data Files") })
    {
        const QDir candidate(dir.filePath(sub));
        if (candidate.exists())
            return candidate.absolutePath();
    }
    return dir.absolutePath();
}

void collectNifWorldMesh(const Nif::Node* node,
                         const QMatrix4x4& parentXform,
                         QVector<QVector3D>& outVerts,
                         QVector<unsigned int>& outIndices,
                         QVector3D& minOut,
                         QVector3D& maxOut,
                         bool& hasVerts)
{
    if (!node)
        return;
    const QMatrix4x4 curXform = parentXform * node->transform.localMatrix();
    for (const Nif::TriShape& shape : node->shapes)
    {
        const QMatrix4x4 shapeXform = curXform * shape.transform.localMatrix();
        const unsigned int baseIdx = static_cast<unsigned int>(outVerts.size());
        for (const Nif::Vector3& v : shape.vertices)
        {
            const QVector3D wp = shapeXform.map(QVector3D(v.x, v.y, v.z));
            outVerts.append(wp);
            if (!hasVerts)
            {
                minOut = wp;
                maxOut = wp;
                hasVerts = true;
            }
            else
            {
                minOut.setX(std::min(minOut.x(), wp.x()));
                minOut.setY(std::min(minOut.y(), wp.y()));
                minOut.setZ(std::min(minOut.z(), wp.z()));
                maxOut.setX(std::max(maxOut.x(), wp.x()));
                maxOut.setY(std::max(maxOut.y(), wp.y()));
                maxOut.setZ(std::max(maxOut.z(), wp.z()));
            }
        }
        if (!shape.indices.isEmpty())
        {
            for (unsigned int idx : shape.indices)
                outIndices.append(baseIdx + idx);
        }
        else
        {
            for (int i = 0; i + 2 < shape.vertices.size(); i += 3)
            {
                outIndices.append(baseIdx + static_cast<unsigned int>(i));
                outIndices.append(baseIdx + static_cast<unsigned int>(i + 1));
                outIndices.append(baseIdx + static_cast<unsigned int>(i + 2));
            }
        }
    }
    for (const Nif::Node* child : node->children)
        collectNifWorldMesh(child, curXform, outVerts, outIndices, minOut, maxOut, hasVerts);
}

QJsonObject serializeValue(const ObScript::Value& v)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), static_cast<int>(v.type));
    obj.insert(QStringLiteral("boolVal"), v.boolVal);
    obj.insert(QStringLiteral("intVal"), static_cast<qint64>(v.intVal));
    obj.insert(QStringLiteral("floatVal"), v.floatVal);
    obj.insert(QStringLiteral("stringVal"), v.stringVal);
    return obj;
}

ObScript::Value deserializeValue(const QJsonObject& obj)
{
    ObScript::Value v;
    const int t = obj.value(QStringLiteral("type")).toInt(0);
    if (t >= 0 && t <= static_cast<int>(ObScript::ValueType::String))
        v.type = static_cast<ObScript::ValueType>(t);
    v.boolVal = obj.value(QStringLiteral("boolVal")).toBool(false);
    v.intVal = obj.value(QStringLiteral("intVal")).toInteger(0);
    v.floatVal = obj.value(QStringLiteral("floatVal")).toDouble(0.0);
    v.stringVal = obj.value(QStringLiteral("stringVal")).toString();
    return v;
}

bool isRangedWeaponName(const QString& idOrName)
{
    const QString lower = idOrName.toLower();
    return lower.contains(QLatin1String("bow"))
        || lower.contains(QLatin1String("arbalest"))
        || lower.contains(QLatin1String("carbine"))
        || lower.contains(QLatin1String("rifle"))
        || lower.contains(QLatin1String("pistol"))
        || lower.contains(QLatin1String("sidearm"))
        || lower.contains(QLatin1String("gun"))
        || lower.contains(QLatin1String("launcher"));
}

bool isHealSpellName(const QString& idOrName)
{
    const QString lower = idOrName.toLower();
    return lower.contains(QLatin1String("heal"))
        || lower.contains(QLatin1String("mend"))
        || lower.contains(QLatin1String("restore"))
        || lower.contains(QLatin1String("cure"))
        || lower.contains(QLatin1String("shield"))
        || lower.contains(QLatin1String("ward"));
}

bool isPapyrusSource(const QString& source)
{
    const int n = source.size();
    int i = 0;

    while (i < n)
    {
        const QChar c = source[i];
        if (c.isSpace())
        {
            ++i;
            continue;
        }
        const QChar next = (i + 1 < n) ? source[i + 1] : QChar();
        if (c == QLatin1Char(';') && next == QLatin1Char('/'))
        {
            i += 2;
            while (i + 1 < n && !(source[i] == QLatin1Char('/') && source[i + 1] == QLatin1Char(';')))
                ++i;
            i = (i + 1 < n) ? i + 2 : n;
            continue;
        }
        if (c == QLatin1Char('/') && next == QLatin1Char('-'))
        {
            i += 2;
            while (i + 1 < n && !(source[i] == QLatin1Char('-') && source[i + 1] == QLatin1Char('/')))
                ++i;
            i = (i + 1 < n) ? i + 2 : n;
            continue;
        }
        if (c == QLatin1Char('{'))
        {
            ++i;
            while (i < n && source[i] != QLatin1Char('}'))
                ++i;
            if (i < n)
                ++i;
            continue;
        }
        if (c == QLatin1Char(';'))
        {
            while (i < n && source[i] != QLatin1Char('\n'))
                ++i;
            continue;
        }
        break;
    }

    if (i >= n)
        return false;

    const QString rest = source.mid(i);
    if (rest.startsWith(QLatin1String("scriptname"), Qt::CaseInsensitive))
    {
        constexpr int kLen = 10;
        if (rest.size() == kLen || rest[kLen].isSpace())
            return true;
    }

    if (rest.startsWith(QLatin1String("event"), Qt::CaseInsensitive)
        && rest.size() > 5
        && rest[5].isSpace()
        && rest[5] != QLatin1Char('\n'))
    {
        int j = 5;
        while (j < rest.size() && rest[j].isSpace() && rest[j] != QLatin1Char('\n'))
            ++j;
        const QString afterEvent = rest.mid(j);
        static const QLatin1String kEvents[] = {
            QLatin1String("oninit"),
            QLatin1String("onactivate"),
            QLatin1String("onupdate"),
            QLatin1String("ondeath")
        };
        for (const QLatin1String& ev : kEvents)
        {
            if (afterEvent.startsWith(ev, Qt::CaseInsensitive))
            {
                const int endPos = ev.size();
                if (afterEvent.size() == endPos
                    || afterEvent[endPos].isSpace()
                    || afterEvent[endPos] == QLatin1Char('('))
                {
                    return true;
                }
            }
        }
    }

    return false;
}

QString papyrusScriptKey(const QString& editorId, const QString& scriptName, int index)
{
    if (!editorId.isEmpty())
        return editorId;
    if (!scriptName.isEmpty())
        return scriptName;
    return QStringLiteral("papyrus_%1").arg(index);
}

} // namespace

GameRuntimeState::GameRuntimeState(QObject* parent)
    : QObject(parent)
{
}

GameRuntimeState::~GameRuntimeState() = default;

bool GameRuntimeState::loadFromGameJson(const QString& gameJsonPath,
                                        QString* errorOut,
                                        const GameOwnershipGuard::InstallScannerFn& customScanner)
{
    QFile f(gameJsonPath);
    if (!f.open(QIODevice::ReadOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to open game manifest '%1'.").arg(gameJsonPath);
        return false;
    }

    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid game.json '%1': %2").arg(gameJsonPath, parseErr.errorString());
        return false;
    }

    const QJsonObject root = doc.object();

    if (root.contains(QStringLiteral("genreMode")))
        setGenreMode(root.value(QStringLiteral("genreMode")).toString());
    const QDir manifestDir = QFileInfo(gameJsonPath).absoluteDir();

    const QString title = root.value(QStringLiteral("title")).toString();
    const QString genre = root.value(QStringLiteral("genre")).toString(QStringLiteral("rpg"));
    const QString pluginRel = root.value(QStringLiteral("plugin")).toString();
    const QString dataDirRel = root.value(QStringLiteral("dataDir")).toString(QStringLiteral("Data"));
    const QString startCell = root.value(QStringLiteral("startCell")).toString();

    setGenreMode(genre);

    if (pluginRel.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("game.json '%1' does not specify a 'plugin' field.").arg(gameJsonPath);
        return false;
    }

    const QString resolvedDataDir = QFileInfo(dataDirRel).isAbsolute()
        ? QDir::cleanPath(dataDirRel)
        : QDir::cleanPath(manifestDir.filePath(dataDirRel));

    QString resolvedPluginPath;
    if (QFileInfo(pluginRel).isAbsolute())
        resolvedPluginPath = pluginRel;
    else if (QFileInfo::exists(QDir(resolvedDataDir).filePath(pluginRel)))
        resolvedPluginPath = QDir(resolvedDataDir).filePath(pluginRel);
    else if (QFileInfo::exists(manifestDir.filePath(pluginRel)))
        resolvedPluginPath = manifestDir.filePath(pluginRel);
    else
        resolvedPluginPath = QDir(resolvedDataDir).filePath(pluginRel);

    // Ownership verification MUST run BEFORE any Data::preload() call.
    m_ownershipCheck = GameOwnershipGuard::verifyExecutionAllowed(resolvedPluginPath, customScanner);
    if (!m_ownershipCheck.allowed)
    {
        if (errorOut)
            *errorOut = m_ownershipCheck.reason;
        return false;
    }

    QString retailFallback;
    if (m_ownershipCheck.requirement == GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired
        && !m_ownershipCheck.matchedInstallPath.isEmpty())
    {
        retailFallback = resolveRetailDataDirCandidate(m_ownershipCheck.matchedInstallPath);
    }

    if (!title.isEmpty())
        m_gameTitle = title;

    return loadPluginInternal(resolvedPluginPath, resolvedDataDir, startCell, errorOut, retailFallback);
}

bool GameRuntimeState::loadPlugin(const QString& pluginPath,
                                  const QString& dataDir,
                                  const QString& startCell,
                                  QString* errorOut,
                                  const QString& retailFallbackDataDir)
{
    // Ownership verification MUST run BEFORE any Data::preload() call.
    m_ownershipCheck = GameOwnershipGuard::verifyExecutionAllowed(pluginPath);
    if (!m_ownershipCheck.allowed)
    {
        if (errorOut)
            *errorOut = m_ownershipCheck.reason;
        return false;
    }

    QString resolvedFallback = resolveRetailDataDirCandidate(retailFallbackDataDir);
    if (resolvedFallback.isEmpty()
        && m_ownershipCheck.requirement == GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired
        && !m_ownershipCheck.matchedInstallPath.isEmpty())
    {
        resolvedFallback = resolveRetailDataDirCandidate(m_ownershipCheck.matchedInstallPath);
    }

    return loadPluginInternal(pluginPath, dataDir, startCell, errorOut, resolvedFallback);
}

bool GameRuntimeState::loadPluginInternal(const QString& pluginPath,
                                          const QString& dataDir,
                                          const QString& startCell,
                                          QString* errorOut,
                                          const QString& retailFallbackDataDir)
{
    const QFileInfo pluginFi(pluginPath);
    if (!pluginFi.exists() || !pluginFi.isFile())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Plugin file '%1' does not exist.").arg(pluginPath);
        return false;
    }

    const GameOwnershipGuard::PluginInspection inspection =
        GameOwnershipGuard::inspectPluginDependencies(pluginFi.absoluteFilePath());
    if (!inspection.readable)
    {
        if (errorOut)
            *errorOut = inspection.error.isEmpty()
                ? QStringLiteral("Unable to inspect plugin '%1'.").arg(pluginPath)
                : inspection.error;
        return false;
    }

    // Reset runtime state
    m_loaded = false;
    m_vm.clearCache();
    m_pluginPath = pluginFi.absoluteFilePath();
    m_dataDir = !dataDir.isEmpty() ? QDir(dataDir).absolutePath() : pluginFi.absolutePath();
    m_retailFallbackDataDir = retailFallbackDataDir;
    if (m_gameTitle.isEmpty())
        m_gameTitle = pluginFi.completeBaseName();

    m_itemByFormId.clear();
    m_itemIdByEditorId.clear();
    m_tes3ItemByEditorId.clear();
    m_npcByFormId.clear();
    m_tes3NpcByEditorId.clear();
    m_contByFormId.clear();
    m_tes3ContByEditorId.clear();
    m_doorByFormId.clear();
    m_tes3DoorByEditorId.clear();
    m_scriptNameByFormId.clear();
    m_soundFiles.clear();

    m_globals.clear();
    m_quests.clear();
    m_questIdxByEditorId.clear();
    m_questIdxByFormId.clear();
    m_scripts.clear();
    m_fragmentLocals.clear();
    m_papyrusFragments.clear();
    m_papyrusFragmentStates.clear();
    m_scriptDiagnostics.clear();
    m_seenRuntimeDiagnostics.clear();
    m_papyrusUpdateAccum = 0.0f;

    m_currentCellEditorId.clear();
    m_currentCellName.clear();
    m_currentCellFormId = 0;
    m_cellRefs.clear();
    m_liveNpcs.clear();
    m_worldAabbs.clear();
    m_npcStateByRefFormId.clear();
    m_disabledRefs.clear();
    m_lootedContainers.clear();
    m_unlockedRefs.clear();
    m_navTriangles.clear();
    m_navAdj.clear();
    m_navTriCount = 0;

    m_playerStats = PlayerStats{};
    m_playerPos = QVector3D(0.0f, 0.0f, 0.0f);
    m_playerYawDeg = 0.0f;
    m_playerPitchDeg = 0.0f;
    m_playerVelZ = 0.0f;
    m_playerGrounded = true;
    m_inputForward = 0.0f;
    m_inputStrafe = 0.0f;
    m_inputSprint = false;
    m_inputJumpPressed = false;
    m_attackCooldown = 0.0f;

    m_inventory.clear();
    m_knownSpells.clear();
    m_equippedWeaponId.clear();
    m_equippedArmorId.clear();
    m_equippedSpellId.clear();

    m_dialogueNpcIndex = -1;
    m_lastDialogueResponseText.clear();
    m_tracerBeams.clear();
    m_notifications.clear();
    m_pendingAudioCues.clear();

    m_ammoInMagazine = m_magazineSize;
    m_reloading = false;
    m_reloadTimer = 0.0f;
    m_recoilPitchOffset = 0.0f;
    m_hitMarkerRemaining = 0.0f;
    m_muzzleFlashRemaining = 0.0f;

    // Resolve master file paths (checking dataDir first, then retailFallbackDataDir)
    struct LoadFileEntry
    {
        QString dir;
        QString fileName;
        bool isMaster = false;
    };
    QVector<LoadFileEntry> loadQueue;

    for (const QString& masterName : inspection.masterNames)
    {
        QString resolved = resolveFileCaseInsensitive(m_dataDir, masterName);
        if (resolved.isEmpty() && !m_retailFallbackDataDir.isEmpty())
            resolved = resolveFileCaseInsensitive(m_retailFallbackDataDir, masterName);

        if (resolved.isEmpty())
        {
            if (errorOut)
            {
                *errorOut = QStringLiteral("Missing required master '%1' in '%2'%3.")
                    .arg(masterName, m_dataDir,
                         m_retailFallbackDataDir.isEmpty()
                             ? QString()
                             : QStringLiteral(" or '%1'").arg(m_retailFallbackDataDir));
            }
            return false;
        }
        const QFileInfo mfi(resolved);
        loadQueue.append({ mfi.absolutePath(), mfi.fileName(), true });
    }

    loadQueue.append({ pluginFi.absolutePath(), pluginFi.fileName(), false });

    FilePaths paths(QStringLiteral("openck_player"));
    paths.dataDir.setPath(m_dataDir);

    QStringList fileNames;
    fileNames.reserve(loadQueue.size());
    for (const LoadFileEntry& e : loadQueue)
        fileNames.append(e.fileName);

    m_data = std::make_unique<Data>(fileNames, paths);

    try
    {
        Messages messages(Message::Error);
        for (const LoadFileEntry& entry : loadQueue)
        {
            m_data->getPaths().dataDir.setPath(entry.dir);
            m_data->preload(entry.fileName, entry.isMaster);
            if (!entry.isMaster)
            {
                if (!m_data->loadAllParallel(messages))
                {
                    while (!m_data->continueLoading(messages)) {}
                }
            }
        }
        m_data->getPaths().dataDir.setPath(m_dataDir);
    }
    catch (const std::exception& ex)
    {
        if (errorOut)
            *errorOut = QString::fromUtf8(ex.what());
        m_data.reset();
        return false;
    }

    m_gameFormat = m_data->currentGame();
    if (m_gameFormat == GameFormat::Game::Unknown)
        m_gameFormat = inspection.detectedFormat;

    // If this plugin depends on deferred masters, materialize core gameplay record types
    if (!inspection.masterNames.isEmpty() && m_gameFormat != GameFormat::Game::Morrowind)
    {
        const int coreTypes[] = {
            CkId::Type_Quest_, CkId::Type_Glob_, CkId::Type_Scpt_,
            CkId::Type_Dial_, CkId::Type_Info_,
            CkId::Type_Weap_, CkId::Type_Armor_, CkId::Type_Ammo_,
            CkId::Type_Alch_, CkId::Type_Spel_, CkId::Type_Door_,
            CkId::Type_Cont_, CkId::Type_Npc_, CkId::Type_Acti_,
            CkId::Type_Soun_
        };
        for (int t : coreTypes)
        {
            if (m_data->masterIndexCount(t) > 0)
                m_data->ensureTypeLoaded(t);
        }
        // Materialize CELLs only if plugin didn't define startCell locally
        bool hasLocalStart = false;
        if (!startCell.isEmpty())
        {
            const auto& cells = m_data->getCellCollection();
            for (int i = 0; i < cells.size(); ++i)
            {
                if (cells.getRecord(i).get().editorId.compare(startCell, Qt::CaseInsensitive) == 0)
                {
                    hasLocalStart = true;
                    break;
                }
            }
        }
        if (!hasLocalStart && m_data->masterIndexCount(CkId::Type_Cel_) > 0)
            m_data->ensureTypeLoaded(CkId::Type_Cel_);
    }

    indexLoadedRecords();

    // Pick initial cell
    QString targetCell = startCell.trimmed();
    if (targetCell.isEmpty())
    {
        if (m_gameFormat == GameFormat::Game::Morrowind)
        {
            const auto* cells = m_data->tes3CollectionFor(NAME('CELL'));
            if (cells && cells->size() > 0)
            {
                // Prefer interior hub cell or first cell with placed refs
                for (int i = 0; i < cells->size(); ++i)
                {
                    const Tes3Record& c = cells->getRecord(i).get();
                    if (!c.editorId.isEmpty())
                    {
                        targetCell = c.editorId;
                        break;
                    }
                }
            }
        }
        else
        {
            const auto& cells = m_data->getCellCollection();
            for (int i = 0; i < cells.size(); ++i)
            {
                if (cells.getRecord(i).isDeleted())
                    continue;
                const CellRecord& c = cells.getRecord(i).get();
                if (!c.editorId.isEmpty())
                {
                    targetCell = c.editorId;
                    break;
                }
            }
            if (targetCell.isEmpty() && cells.size() > 0)
                targetCell = QString::number(cells.getRecord(0).get().formId);
        }
    }

    if (!targetCell.isEmpty())
    {
        if (!enterCell(targetCell))
        {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to enter start cell '%1'.").arg(targetCell);
            return false;
        }
    }

    m_loaded = true;
    return true;
}

void GameRuntimeState::indexLoadedRecords()
{
    if (!m_data)
        return;

    if (m_gameFormat == GameFormat::Game::Morrowind)
        indexTes3Records();
    else
        indexTes4Records();
}

void GameRuntimeState::indexTes3Records()
{
    auto addTes3Item = [&](NAME code, const QString& kind) {
        auto* coll = m_data->tes3CollectionFor(code);
        if (!coll)
            return;
        for (int i = 0; i < coll->size(); ++i)
        {
            if (coll->getRecord(i).isDeleted())
                continue;
            const Tes3Record& rec = coll->getRecord(i).get();
            if (rec.editorId.isEmpty())
                continue;
            ItemDef def;
            def.formId = rec.formId;
            def.editorId = rec.editorId;
            def.name = fullNameFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('FNAM')));
            if (def.name.isEmpty())
                def.name = rec.editorId;
            def.modelPath = modelFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('MODL')));
            def.kind = kind;

            if (code == NAME('WEAP'))
            {
                const QByteArray wpdt = firstSubBytes(rec.rawSubRecords, NAME('WPDT'));
                if (wpdt.size() >= 24)
                {
                    std::memcpy(&def.weight, wpdt.constData() + 0, 4);
                    std::memcpy(&def.value, wpdt.constData() + 4, 4);
                    quint16 wtype = 0;
                    std::memcpy(&wtype, wpdt.constData() + 8, 2);
                    const quint8 chopMax = static_cast<quint8>(wpdt[23]);
                    def.damage = chopMax > 0 ? float(chopMax) : 16.0f;
                    def.ranged = (wtype >= 9) || isRangedWeaponName(def.editorId) || isRangedWeaponName(def.name);
                }
                else
                {
                    def.damage = 16.0f;
                    def.ranged = isRangedWeaponName(def.editorId) || isRangedWeaponName(def.name);
                }
            }
            else if (code == NAME('ARMO'))
            {
                const QByteArray aodt = firstSubBytes(rec.rawSubRecords, NAME('AODT'));
                if (aodt.size() >= 24)
                {
                    std::memcpy(&def.weight, aodt.constData() + 4, 4);
                    std::memcpy(&def.value, aodt.constData() + 8, 4);
                    quint32 rating = 0;
                    std::memcpy(&rating, aodt.constData() + 20, 4);
                    def.armorRating = float(rating);
                }
            }
            else if (code == NAME('ALCH'))
            {
                const QByteArray aldt = firstSubBytes(rec.rawSubRecords, NAME('ALDT'));
                if (aldt.size() >= 8)
                {
                    std::memcpy(&def.weight, aldt.constData() + 0, 4);
                    std::memcpy(&def.value, aldt.constData() + 4, 4);
                }
            }

            m_tes3ItemByEditorId.insert(def.editorId.toLower(), def);
            m_itemByFormId.insert(def.formId, def);
            m_itemIdByEditorId.insert(def.editorId.toLower(), def.formId);
        }
    };

    addTes3Item(NAME('WEAP'), QStringLiteral("WEAP"));
    addTes3Item(NAME('ARMO'), QStringLiteral("ARMO"));
    addTes3Item(NAME('ALCH'), QStringLiteral("ALCH"));
    addTes3Item(NAME('MISC'), QStringLiteral("MISC"));
    addTes3Item(NAME('BOOK'), QStringLiteral("BOOK"));

    if (auto* doors = m_data->tes3CollectionFor(NAME('DOOR')))
    {
        for (int i = 0; i < doors->size(); ++i)
        {
            const Tes3Record& rec = doors->getRecord(i).get();
            DoorDef d;
            d.formId = rec.formId;
            d.editorId = rec.editorId;
            d.name = fullNameFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('FNAM')));
            if (d.name.isEmpty())
                d.name = d.editorId;
            d.modelPath = modelFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('MODL')));
            m_tes3DoorByEditorId.insert(d.editorId.toLower(), d);
            m_doorByFormId.insert(d.formId, d);
        }
    }

    if (auto* conts = m_data->tes3CollectionFor(NAME('CONT')))
    {
        for (int i = 0; i < conts->size(); ++i)
        {
            const Tes3Record& rec = conts->getRecord(i).get();
            ContainerDef c;
            c.formId = rec.formId;
            c.editorId = rec.editorId;
            c.name = fullNameFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('FNAM')));
            if (c.name.isEmpty())
                c.name = c.editorId;
            c.modelPath = modelFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('MODL')));
            for (const RawSubRecord& sub : rec.rawSubRecords)
            {
                if (sub.name == NAME('NPCO') && sub.data.size() >= 36)
                {
                    qint32 count = 0;
                    std::memcpy(&count, sub.data.constData(), 4);
                    QByteArray itemRaw(sub.data.constData() + 4, 32);
                    const QString itemId = decodeZBytes(itemRaw);
                    if (!itemId.isEmpty() && count != 0)
                        c.tes3Items.append({ itemId, std::abs(count) });
                }
            }
            m_tes3ContByEditorId.insert(c.editorId.toLower(), c);
            m_contByFormId.insert(c.formId, c);
        }
    }

    if (auto* npcs = m_data->tes3CollectionFor(NAME('NPC_')))
    {
        for (int i = 0; i < npcs->size(); ++i)
        {
            const Tes3Record& rec = npcs->getRecord(i).get();
            NpcDef n;
            n.formId = rec.formId;
            n.editorId = rec.editorId;
            n.name = fullNameFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('FNAM')));
            if (n.name.isEmpty())
                n.name = n.editorId;
            n.modelPath = modelFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('MODL')));
            const QByteArray npdt = firstSubBytes(rec.rawSubRecords, NAME('NPDT'));
            if (npdt.size() >= 42)
            {
                qint16 hp = 100;
                std::memcpy(&hp, npdt.constData() + 40, 2);
                if (hp > 0)
                    n.health = float(hp);
            }
            const QByteArray aidt = firstSubBytes(rec.rawSubRecords, NAME('AIDT'));
            if (aidt.size() >= 2)
            {
                // Morrowind AIDT: byte 0 = Hello (typically 30), byte 1 = Fight (0..100, hostile >= 80).
                const quint8 fight = static_cast<quint8>(aidt[1]);
                n.hostile = (fight >= 80);
                // GameTemplate writes aggression (0 or 2) into aidt[0] with all remaining bytes 0.
                if (!n.hostile && static_cast<quint8>(aidt[0]) == 2)
                {
                    bool restZero = true;
                    for (int b = 1; b < aidt.size(); ++b)
                    {
                        if (aidt[b] != '\0')
                        {
                            restZero = false;
                            break;
                        }
                    }
                    if (restZero)
                        n.hostile = true;
                }
            }
            else if (aidt.size() == 1)
            {
                n.hostile = (static_cast<quint8>(aidt[0]) == 2);
            }
            m_tes3NpcByEditorId.insert(n.editorId.toLower(), n);
            m_npcByFormId.insert(n.formId, n);
        }
    }

    if (auto* spels = m_data->tes3CollectionFor(NAME('SPEL')))
    {
        for (int i = 0; i < spels->size(); ++i)
        {
            const Tes3Record& rec = spels->getRecord(i).get();
            SpellInfo sp;
            sp.formId = rec.formId;
            sp.editorId = rec.editorId;
            sp.name = fullNameFromComponents(rec.components, firstSubString(rec.rawSubRecords, NAME('FNAM')));
            if (sp.name.isEmpty())
                sp.name = sp.editorId;
            const QByteArray spdt = firstSubBytes(rec.rawSubRecords, NAME('SPDT'));
            if (spdt.size() >= 8)
            {
                quint32 cost = 15;
                std::memcpy(&cost, spdt.constData() + 4, 4);
                sp.magickaCost = cost > 0 ? float(cost) : 15.0f;
            }
            sp.offensive = !isHealSpellName(sp.editorId) && !isHealSpellName(sp.name);
            sp.magnitude = sp.offensive ? 24.0f : 30.0f;
            m_knownSpells.append(sp);
        }
        if (!m_knownSpells.isEmpty())
            m_equippedSpellId = m_knownSpells.first().editorId;
    }

    if (auto* globs = m_data->tes3CollectionFor(NAME('GLOB')))
    {
        for (int i = 0; i < globs->size(); ++i)
        {
            const Tes3Record& rec = globs->getRecord(i).get();
            const QByteArray fltv = firstSubBytes(rec.rawSubRecords, NAME('FLTV'));
            float val = 0.0f;
            if (fltv.size() >= 4)
                std::memcpy(&val, fltv.constData(), 4);
            m_globals.insert(rec.editorId.toLower(), val);
        }
    }

    if (auto* scpts = m_data->tes3CollectionFor(NAME('SCPT')))
    {
        for (int i = 0; i < scpts->size(); ++i)
        {
            const Tes3Record& rec = scpts->getRecord(i).get();
            const QString src = firstSubString(rec.rawSubRecords, NAME('SCTX'));
            if (src.trimmed().isEmpty())
                continue;
            registerScriptRecord(rec.editorId, src);
        }
    }

    if (auto* souns = m_data->tes3CollectionFor(NAME('SOUN')))
    {
        for (int i = 0; i < souns->size(); ++i)
        {
            const Tes3Record& rec = souns->getRecord(i).get();
            const QString fn = firstSubString(rec.rawSubRecords, NAME('FNAM'));
            if (!rec.editorId.isEmpty() && !fn.isEmpty())
                m_soundFiles.insert(rec.editorId.toLower(), fn);
        }
    }
}

void GameRuntimeState::indexTes4Records()
{
    auto registerItem = [&](const ItemDef& def) {
        m_itemByFormId.insert(def.formId, def);
        if (!def.editorId.isEmpty())
            m_itemIdByEditorId.insert(def.editorId.toLower(), def.formId);
    };

    const auto& ammos = m_data->getAmmoCollection();
    for (int i = 0; i < ammos.size(); ++i)
    {
        if (ammos.getRecord(i).isDeleted())
            continue;
        const AmmoRecord& r = ammos.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, r.fullName);
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("AMMO");
        def.damage = r.damage;
        def.weight = r.weight;
        def.value = r.value;
        registerItem(def);
    }

    const auto& weaps = m_data->getWeaponCollection();
    for (int i = 0; i < weaps.size(); ++i)
    {
        if (weaps.getRecord(i).isDeleted())
            continue;
        const WeaponRecord& r = weaps.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, r.fullName);
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("WEAP");
        def.damage = r.damage;
        def.weight = r.weight;
        def.value = r.value;
        const QByteArray dnam = firstSubBytes(r.rawSubRecords, NAME('DNAM'));
        if (dnam.size() >= 2 && def.damage <= 0.0f)
        {
            quint16 d = 0;
            std::memcpy(&d, dnam.constData(), 2);
            def.damage = float(d);
        }
        if (dnam.size() >= 8)
            std::memcpy(&def.ammoFormId, dnam.constData() + 4, 4);
        if (def.ammoFormId != 0 && m_itemByFormId.contains(def.ammoFormId))
            def.ammoEditorId = m_itemByFormId.value(def.ammoFormId).editorId;
        if (def.damage <= 0.0f)
            def.damage = 14.0f;
        def.ranged = (r.weaponType >= 5) || isRangedWeaponName(def.editorId) || isRangedWeaponName(def.name);
        registerItem(def);
    }

    const auto& armors = m_data->getArmorCollection();
    for (int i = 0; i < armors.size(); ++i)
    {
        if (armors.getRecord(i).isDeleted())
            continue;
        const ArmorRecord& r = armors.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, r.fullName);
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath.isEmpty() ? r.worldModelPath : r.modelPath);
        def.kind = QStringLiteral("ARMO");
        def.armorRating = float(r.armorRating);
        def.weight = r.weight;
        def.value = r.value;
        registerItem(def);
    }

    const auto& alchs = m_data->getAlchCollection();
    for (int i = 0; i < alchs.size(); ++i)
    {
        if (alchs.getRecord(i).isDeleted())
            continue;
        const AlchRecord& r = alchs.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('FULL')));
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("ALCH");
        def.weight = r.weight;
        def.value = r.value;
        registerItem(def);
    }

    const auto& miscs = m_data->getMiscCollection();
    for (int i = 0; i < miscs.size(); ++i)
    {
        if (miscs.getRecord(i).isDeleted())
            continue;
        const MiscRecord& r = miscs.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('FULL')));
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("MISC");
        def.weight = r.weight;
        def.value = r.value;
        registerItem(def);
    }

    const auto& books = m_data->getBookCollection();
    for (int i = 0; i < books.size(); ++i)
    {
        if (books.getRecord(i).isDeleted())
            continue;
        const BookRecord& r = books.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('FULL')));
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("BOOK");
        def.weight = r.dataWeight;
        def.value = r.dataValue;
        registerItem(def);
    }

    const auto& keys = m_data->getKeymCollection();
    for (int i = 0; i < keys.size(); ++i)
    {
        if (keys.getRecord(i).isDeleted())
            continue;
        const KeymRecord& r = keys.getRecord(i).get();
        ItemDef def;
        def.formId = r.formId;
        def.editorId = r.editorId;
        def.name = fullNameFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('FULL')));
        if (def.name.isEmpty())
            def.name = r.editorId;
        def.modelPath = modelFromComponents(r.components, r.modelPath);
        def.kind = QStringLiteral("KEYM");
        registerItem(def);
    }

    const auto& doors = m_data->getDoorCollection();
    for (int i = 0; i < doors.size(); ++i)
    {
        if (doors.getRecord(i).isDeleted())
            continue;
        const DoorRecord& r = doors.getRecord(i).get();
        DoorDef d;
        d.formId = r.formId;
        d.editorId = r.editorId;
        d.name = fullNameFromComponents(r.components, r.fullName);
        if (d.name.isEmpty())
            d.name = r.editorId;
        d.modelPath = modelFromComponents(r.components, r.modelPath);
        m_doorByFormId.insert(d.formId, d);
    }

    const auto& conts = m_data->getContCollection();
    for (int i = 0; i < conts.size(); ++i)
    {
        if (conts.getRecord(i).isDeleted())
            continue;
        const ContRecord& r = conts.getRecord(i).get();
        ContainerDef c;
        c.formId = r.formId;
        c.editorId = r.editorId;
        c.name = fullNameFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('FULL')));
        if (c.name.isEmpty())
            c.name = r.editorId;
        c.modelPath = modelFromComponents(r.components, r.modelPath);
        if (const auto* tc = static_cast<const tescomponents::TESContainer_Component*>(
                r.components.findByName(QStringLiteral("TESContainer"))))
        {
            for (const auto& entry : tc->items)
                c.tes4Items.append({ entry.formId, entry.count });
        }
        if (c.tes4Items.isEmpty())
        {
            for (const RawSubRecord& sub : r.rawSubRecords)
            {
                if (sub.name == NAME('CNTO') && sub.data.size() >= 8)
                {
                    quint32 itemFid = 0;
                    qint32 count = 0;
                    std::memcpy(&itemFid, sub.data.constData(), 4);
                    std::memcpy(&count, sub.data.constData() + 4, 4);
                    if (itemFid != 0 && count != 0)
                        c.tes4Items.append({ itemFid, std::abs(count) });
                }
            }
        }
        m_contByFormId.insert(c.formId, c);
    }

    const auto& npcs = m_data->getNpcCollection();
    for (int i = 0; i < npcs.size(); ++i)
    {
        if (npcs.getRecord(i).isDeleted())
            continue;
        const NpcRecord& r = npcs.getRecord(i).get();
        NpcDef n;
        n.formId = r.formId;
        n.editorId = r.editorId;
        n.name = fullNameFromComponents(r.components, r.fullName);
        if (n.name.isEmpty())
            n.name = r.editorId;
        n.modelPath = modelFromComponents(r.components, firstSubString(r.rawSubRecords, NAME('MODL')));
        if (n.modelPath.isEmpty())
            n.modelPath = firstSubString(r.rawSubRecords, NAME('MOD2'));
        if (n.modelPath.isEmpty())
            n.modelPath = m_data->getModelPathForFormId(r.formId);
        n.health = r.health > 0 ? float(r.health) : 100.0f;
        if (const auto* ai = static_cast<const tescomponents::TESAIForm_Component*>(
                r.components.findByName(QStringLiteral("TESAIForm"))))
        {
            n.hostile = (ai->aggression >= 2);
        }
        n.itemIds = r.inventoryItems;
        n.spellIds = r.spells;
        n.damage = 12.0f;
        for (quint32 itemFid : r.inventoryItems)
        {
            if (m_itemByFormId.contains(itemFid) && m_itemByFormId[itemFid].kind == QLatin1String("WEAP"))
                n.damage = std::max(n.damage, m_itemByFormId[itemFid].damage * 0.7f);
        }
        m_npcByFormId.insert(n.formId, n);
    }

    const auto& spels = m_data->getSpellCollection();
    for (int i = 0; i < spels.size(); ++i)
    {
        if (spels.getRecord(i).isDeleted())
            continue;
        const SpellRecord& r = spels.getRecord(i).get();
        SpellInfo sp;
        sp.formId = r.formId;
        sp.editorId = r.editorId;
        sp.name = fullNameFromComponents(r.components, r.fullName);
        if (sp.name.isEmpty())
            sp.name = r.editorId;
        sp.magickaCost = r.cost > 0 ? float(r.cost) : 15.0f;
        sp.offensive = !isHealSpellName(sp.editorId) && !isHealSpellName(sp.name);
        sp.magnitude = sp.offensive ? 24.0f : 30.0f;
        m_knownSpells.append(sp);
    }
    if (!m_knownSpells.isEmpty())
        m_equippedSpellId = m_knownSpells.first().editorId;

    const auto& globs = m_data->getGlobCollection();
    for (int i = 0; i < globs.size(); ++i)
    {
        if (globs.getRecord(i).isDeleted())
            continue;
        const GlobalVariable& g = globs.getRecord(i).get();
        if (!g.editorId.isEmpty())
            m_globals.insert(g.editorId.toLower(), g.value.getFloat());
    }

    const auto& quests = m_data->getQuestCollection();
    for (int i = 0; i < quests.size(); ++i)
    {
        if (quests.getRecord(i).isDeleted())
            continue;
        const QuestRecord& q = quests.getRecord(i).get();
        QuestState qs;
        qs.formId = q.formId;
        qs.editorId = q.editorId;
        qs.name = q.questName.isEmpty() ? q.editorId : q.questName;
        qs.description = q.questDesc;
        qs.stageIds = q.stageIds;
        qs.stageFlags = q.stageFlags;
        qs.stageDescriptions = q.stageDescriptions;
        const int idx = m_quests.size();
        m_quests.append(qs);
        if (!qs.editorId.isEmpty())
            m_questIdxByEditorId.insert(qs.editorId.toLower(), idx);
        if (qs.formId != 0)
            m_questIdxByFormId.insert(qs.formId, idx);
    }

    const auto& scpts = m_data->getScptCollection();
    for (int i = 0; i < scpts.size(); ++i)
    {
        if (scpts.getRecord(i).isDeleted())
            continue;
        const ScriptRecord& s = scpts.getRecord(i).get();
        if (s.formId != 0 && !s.editorId.isEmpty())
            m_scriptNameByFormId.insert(s.formId, s.editorId);
        if (s.scriptText.trimmed().isEmpty())
            continue;
        registerScriptRecord(s.editorId, s.scriptText);
    }

    const auto& souns = m_data->getSounCollection();
    for (int i = 0; i < souns.size(); ++i)
    {
        if (souns.getRecord(i).isDeleted())
            continue;
        const SounRecord& s = souns.getRecord(i).get();
        if (!s.editorId.isEmpty() && !s.soundFile.isEmpty())
            m_soundFiles.insert(s.editorId.toLower(), s.soundFile);
    }
}

bool GameRuntimeState::enterCell(const QString& cellIdOrFormId, const QVector3D* spawnPos, float* spawnYawDeg, bool persistCurrent)
{
    if (!m_data)
        return false;

    if (persistCurrent)
        persistCurrentCellNpcStates();
    closeDialogue();

    if (m_gameFormat == GameFormat::Game::Morrowind)
    {
        enterTes3Cell(cellIdOrFormId, spawnPos, spawnYawDeg);
        if (m_currentCellEditorId.isEmpty())
            return false;
    }
    else
    {
        quint32 cellFid = 0;
        const auto& cells = m_data->getCellCollection();
        for (int i = 0; i < cells.size(); ++i)
        {
            if (cells.getRecord(i).isDeleted())
                continue;
            const CellRecord& c = cells.getRecord(i).get();
            if (c.editorId.compare(cellIdOrFormId, Qt::CaseInsensitive) == 0
                || QString::number(c.formId) == cellIdOrFormId
                || QString::number(c.formId, 16).compare(cellIdOrFormId, Qt::CaseInsensitive) == 0)
            {
                cellFid = c.formId;
                break;
            }
        }
        if (cellFid == 0)
            return false;
        enterTes4Cell(cellFid, spawnPos, spawnYawDeg);
    }

    if (spawnPos)
        m_playerPos = *spawnPos;
    else
        m_playerPos = QVector3D(0.0f, 0.0f, 0.0f);

    if (spawnYawDeg)
        m_playerYawDeg = *spawnYawDeg;
    m_playerVelZ = 0.0f;
    m_playerGrounded = true;

    rebuildWorldAabbsAndNavmesh();
    emit cellChanged(m_currentCellEditorId);
    return true;
}

void GameRuntimeState::enterTes3Cell(const QString& cellEditorId, const QVector3D* spawnPos, float* spawnYawDeg)
{
    Q_UNUSED(spawnPos);
    Q_UNUSED(spawnYawDeg);

    auto* cells = m_data->tes3CollectionFor(NAME('CELL'));
    if (!cells)
        return;

    const Tes3Record* foundCell = nullptr;
    int foundIndex = 0;
    for (int i = 0; i < cells->size(); ++i)
    {
        const Tes3Record& c = cells->getRecord(i).get();
        if (c.editorId.compare(cellEditorId, Qt::CaseInsensitive) == 0)
        {
            foundCell = &c;
            foundIndex = i;
            break;
        }
    }
    if (!foundCell)
        return;

    m_currentCellFormId = foundCell->formId;
    m_currentCellEditorId = foundCell->editorId;
    m_currentCellName = fullNameFromComponents(foundCell->components, foundCell->editorId);
    m_cellRefs.clear();
    m_liveNpcs.clear();

    // Walk FRMR groups inside CELL
    int rawAt = 0;
    bool inGroup = false;
    int data24 = 0;
    CellWorldRef cur;
    quint32 curRefNum = 0;

    auto commitGroup = [&]() {
        if (!inGroup)
            return;
        if (cur.formId == 0)
            cur.formId = (static_cast<quint32>(foundIndex + 1) << 16) | (curRefNum & 0xFFFFu);
        if (m_disabledRefs.contains(cur.formId))
            cur.visible = false;
        if (m_lootedContainers.contains(cur.formId))
            cur.containerLooted = true;
        if (m_unlockedRefs.contains(cur.formId))
            cur.locked = false;

        const QString baseKey = cur.baseEditorId.toLower();
        if (m_tes3DoorByEditorId.contains(baseKey))
        {
            const DoorDef& d = m_tes3DoorByEditorId[baseKey];
            cur.baseFormId = d.formId;
            cur.recordType = QStringLiteral("DOOR");
            cur.displayName = d.name;
            cur.modelPath = d.modelPath;
            cur.isDoor = true;
        }
        else if (m_tes3NpcByEditorId.contains(baseKey))
        {
            const NpcDef& n = m_tes3NpcByEditorId[baseKey];
            cur.baseFormId = n.formId;
            cur.recordType = QStringLiteral("NPC_");
            cur.displayName = n.name;
            cur.modelPath = n.modelPath;
            cur.isNpc = true;

            LiveNpc npc;
            npc.refFormId = cur.formId;
            npc.baseFormId = n.formId;
            npc.editorId = n.editorId;
            npc.refEditorId = cur.editorId;
            npc.name = n.name;
            npc.modelPath = n.modelPath;
            npc.position = cur.position;
            npc.rotation = cur.rotation;
            npc.health = n.health;
            npc.maxHealth = n.health;
            npc.hostile = n.hostile;
            npc.damage = n.damage;
            npc.homePos = cur.position;
            npc.wanderTarget = cur.position;
            npc.wanderTimer = 2.0f + float((npc.refFormId % 5u)) * 0.6f;
            npc.strafeDir = (npc.refFormId & 1u) ? 1.0f : -1.0f;
            npc.animPhase = float(npc.refFormId % 100u) * 0.0628f;
            npc.ranged = (m_genreMode == QLatin1String("shooter"));
            for (const QString& itemName : n.itemNames)
            {
                if (isRangedWeaponName(itemName))
                {
                    npc.ranged = true;
                    break;
                }
            }

            if (m_npcStateByRefFormId.contains(npc.refFormId))
            {
                const PersistedNpcState& ps = m_npcStateByRefFormId[npc.refFormId];
                npc.position = ps.position;
                npc.rotation = ps.rotation;
                npc.health = ps.health;
                npc.hostile = ps.hostile;
                npc.dead = ps.dead;
                npc.deathAnimProgress = npc.dead ? 1.0f : 0.0f;
                cur.position = ps.position;
                cur.rotation = ps.rotation;
            }
            m_liveNpcs.append(npc);
        }
        else if (m_tes3ContByEditorId.contains(baseKey))
        {
            const ContainerDef& c = m_tes3ContByEditorId[baseKey];
            cur.baseFormId = c.formId;
            cur.recordType = QStringLiteral("CONT");
            cur.displayName = c.name;
            cur.modelPath = c.modelPath;
            cur.isContainer = true;
        }
        else if (m_tes3ItemByEditorId.contains(baseKey))
        {
            const ItemDef& item = m_tes3ItemByEditorId[baseKey];
            cur.baseFormId = item.formId;
            cur.recordType = item.kind;
            cur.displayName = item.name;
            cur.modelPath = item.modelPath;
            cur.isPickup = true;
        }
        else
        {
            cur.recordType = QStringLiteral("STAT");
            cur.displayName = cur.baseEditorId;
            cur.modelPath = m_data->tes3ModelPathForName(cur.baseEditorId);
        }

        m_cellRefs.append(cur);
    };

    for (int o = 0; o < foundCell->loadOrder.size() && rawAt < foundCell->rawSubRecords.size(); ++o)
    {
        if (o == foundCell->nameIndex)
            continue;
        const NAME tag = foundCell->loadOrder[o];
        const QByteArray& payload = foundCell->rawSubRecords[rawAt++].data;
        if (tag == NAME('FRMR'))
        {
            commitGroup();
            cur = CellWorldRef{};
            curRefNum = 0;
            if (payload.size() >= 4)
                std::memcpy(&curRefNum, payload.constData(), 4);
            data24 = 0;
            inGroup = true;
            continue;
        }
        if (!inGroup)
            continue;
        if (tag == NAME('NAME') && cur.baseEditorId.isEmpty())
        {
            cur.baseEditorId = decodeZBytes(payload);
        }
        else if (tag == NAME('XSCL') && payload.size() >= 4)
        {
            std::memcpy(&cur.scale, payload.constData(), 4);
        }
        else if (tag == NAME('DATA') && payload.size() == 24 && data24++ == 0)
        {
            float vals[6] = {};
            std::memcpy(vals, payload.constData(), 24);
            cur.position = QVector3D(vals[0], vals[1], vals[2]);
            cur.rotation = QVector3D(vals[3], vals[4], vals[5]);
        }
        else if (tag == NAME('DODT') && payload.size() >= 24)
        {
            float dvals[6] = {};
            std::memcpy(dvals, payload.constData(), 24);
            cur.doorDestPos = QVector3D(dvals[0], dvals[1], dvals[2]);
            cur.doorDestRot = QVector3D(dvals[3], dvals[4], dvals[5]);
            cur.isDoor = true;
        }
        else if (tag == NAME('DNAM'))
        {
            cur.doorDestCell = decodeZBytes(payload);
            cur.isDoor = true;
        }
    }
    commitGroup();
}

void GameRuntimeState::enterTes4Cell(quint32 cellFormId, const QVector3D* spawnPos, float* spawnYawDeg)
{
    Q_UNUSED(spawnPos);
    Q_UNUSED(spawnYawDeg);

    m_data->ensureCellRefsLoaded(cellFormId);
    const CellRecord* cell = m_data->cellByFormId(cellFormId);
    if (!cell)
        return;

    m_currentCellFormId = cell->formId;
    m_currentCellEditorId = cell->editorId;
    m_currentCellName = cell->cellName.isEmpty() ? cell->editorId : cell->cellName;
    m_cellRefs.clear();
    m_liveNpcs.clear();

    const auto& refrs = m_data->getRefrCollection();
    for (int i = 0; i < refrs.size(); ++i)
    {
        if (refrs.getRecord(i).isDeleted())
            continue;
        const RefrRecord& r = refrs.getRecord(i).get();
        if (m_data->parentCellOfRefr(r.formId) != cellFormId)
            continue;

        CellWorldRef ref;
        ref.formId = r.formId;
        ref.baseFormId = r.baseId;
        ref.editorId = r.editorId;
        ref.position = QVector3D(r.posX, r.posY, r.posZ);
        ref.rotation = QVector3D(r.rotX, r.rotY, r.rotZ);
        ref.scale = (r.scale > 0.01f) ? r.scale : 1.0f;
        ref.visible = !r.initiallyDisabled && !m_disabledRefs.contains(r.formId);
        ref.locked = (r.lockLevel > 0) && !m_unlockedRefs.contains(r.formId);
        ref.containerLooted = m_lootedContainers.contains(r.formId);

        const QByteArray xtel = firstSubBytes(r.rawSubRecords, NAME('XTEL'));
        if (xtel.size() >= 28)
        {
            std::memcpy(&ref.doorDestRefFormId, xtel.constData() + 0, 4);
            float dx = 0, dy = 0, dz = 0, drx = 0, dry = 0, drz = 0;
            std::memcpy(&dx, xtel.constData() + 4, 4);
            std::memcpy(&dy, xtel.constData() + 8, 4);
            std::memcpy(&dz, xtel.constData() + 12, 4);
            std::memcpy(&drx, xtel.constData() + 16, 4);
            std::memcpy(&dry, xtel.constData() + 20, 4);
            std::memcpy(&drz, xtel.constData() + 24, 4);
            ref.doorDestPos = QVector3D(dx, dy, dz);
            ref.doorDestRot = QVector3D(drx, dry, drz);
            ref.isDoor = true;
            if (ref.doorDestRefFormId != 0)
            {
                const quint32 destCellId = m_data->parentCellOfRefr(ref.doorDestRefFormId);
                if (const CellRecord* dc = m_data->cellByFormId(destCellId))
                    ref.doorDestCell = dc->editorId;
            }
        }

        if (m_doorByFormId.contains(r.baseId))
        {
            const DoorDef& d = m_doorByFormId[r.baseId];
            ref.baseEditorId = d.editorId;
            ref.displayName = d.name;
            ref.modelPath = d.modelPath;
            ref.recordType = QStringLiteral("DOOR");
            ref.isDoor = true;
        }
        else if (m_npcByFormId.contains(r.baseId))
        {
            const NpcDef& n = m_npcByFormId[r.baseId];
            ref.baseEditorId = n.editorId;
            ref.displayName = n.name;
            ref.modelPath = n.modelPath;
            ref.recordType = QStringLiteral("NPC_");
            ref.isNpc = true;

            LiveNpc npc;
            npc.refFormId = ref.formId;
            npc.baseFormId = n.formId;
            npc.editorId = n.editorId;
            npc.refEditorId = ref.editorId;
            npc.name = n.name;
            npc.modelPath = n.modelPath;
            npc.position = ref.position;
            npc.rotation = ref.rotation;
            npc.health = n.health;
            npc.maxHealth = n.health;
            npc.hostile = n.hostile;
            npc.damage = n.damage;
            npc.homePos = ref.position;
            npc.wanderTarget = ref.position;
            npc.wanderTimer = 2.0f + float((npc.refFormId % 5u)) * 0.6f;
            npc.strafeDir = (npc.refFormId & 1u) ? 1.0f : -1.0f;
            npc.animPhase = float(npc.refFormId % 100u) * 0.0628f;
            npc.ranged = (m_genreMode == QLatin1String("shooter"));
            for (quint32 itemFid : n.itemIds)
            {
                const auto it = m_itemByFormId.constFind(itemFid);
                if (it != m_itemByFormId.constEnd() && it.value().ranged)
                {
                    npc.ranged = true;
                    break;
                }
            }

            if (m_npcStateByRefFormId.contains(npc.refFormId))
            {
                const PersistedNpcState& ps = m_npcStateByRefFormId[npc.refFormId];
                npc.position = ps.position;
                npc.rotation = ps.rotation;
                npc.health = ps.health;
                npc.hostile = ps.hostile;
                npc.dead = ps.dead;
                npc.deathAnimProgress = npc.dead ? 1.0f : 0.0f;
                ref.position = ps.position;
                ref.rotation = ps.rotation;
            }
            m_liveNpcs.append(npc);
        }
        else if (m_contByFormId.contains(r.baseId))
        {
            const ContainerDef& c = m_contByFormId[r.baseId];
            ref.baseEditorId = c.editorId;
            ref.displayName = c.name;
            ref.modelPath = c.modelPath;
            ref.recordType = QStringLiteral("CONT");
            ref.isContainer = true;
        }
        else if (m_itemByFormId.contains(r.baseId))
        {
            const ItemDef& it = m_itemByFormId[r.baseId];
            ref.baseEditorId = it.editorId;
            ref.displayName = it.name;
            ref.modelPath = it.modelPath;
            ref.recordType = it.kind;
            ref.isPickup = true;
        }
        else
        {
            ref.baseEditorId = m_data->editorIdForFormId(r.baseId);
            ref.displayName = ref.baseEditorId.isEmpty() ? ref.editorId : ref.baseEditorId;
            ref.modelPath = m_data->getModelPathForFormId(r.baseId);
            // Check activators
            const auto& actis = m_data->getActiCollection();
            for (int a = 0; a < actis.size(); ++a)
            {
                if (actis.getRecord(a).get().formId == r.baseId)
                {
                    ref.recordType = QStringLiteral("ACTI");
                    ref.isActivator = true;
                    break;
                }
            }
            if (ref.recordType.isEmpty())
                ref.recordType = QStringLiteral("STAT");
        }

        m_cellRefs.append(ref);
    }
}

void GameRuntimeState::persistCurrentCellNpcStates()
{
    if (m_currentCellEditorId.isEmpty())
        return;
    for (const LiveNpc& npc : m_liveNpcs)
    {
        PersistedNpcState ps;
        ps.cellEditorId = m_currentCellEditorId;
        ps.editorId = npc.editorId;
        ps.refEditorId = npc.refEditorId;
        ps.position = npc.position;
        ps.rotation = npc.rotation;
        ps.health = npc.health;
        ps.maxHealth = npc.maxHealth;
        ps.hostile = npc.hostile;
        ps.dead = npc.dead;
        m_npcStateByRefFormId.insert(npc.refFormId, ps);
    }
}

void GameRuntimeState::rebuildWorldAabbsAndNavmesh()
{
    m_worldAabbs.clear();
    m_navTriangles.clear();
    m_navAdj.clear();
    m_navTriCount = 0;

    QVector<QVector3D> swizzledVerts;
    QVector<unsigned int> navIndices;

    for (CellWorldRef& ref : m_cellRefs)
    {
        if (!ref.visible)
            continue;

        const QString resolvedNif = resolveAssetPath(ref.modelPath);
        bool parsedMesh = false;
        QVector<QVector3D> refVerts;
        QVector<unsigned int> refIndices;
        QVector3D bmin, bmax;

        if (!resolvedNif.isEmpty())
        {
            Nif::NifParser parser;
            if (parser.load(resolvedNif) && parser.getRoot())
            {
                QMatrix4x4 worldXform;
                worldXform.translate(ref.position);
                worldXform *= eulerRotationMatrix(ref.rotation);
                worldXform.scale(ref.scale);
                bool hasV = false;
                collectNifWorldMesh(parser.getRoot(), worldXform, refVerts, refIndices, bmin, bmax, hasV);
                parsedMesh = hasV && !refVerts.isEmpty();
            }
        }

        if (!parsedMesh)
        {
            const float half = 28.0f * ref.scale;
            bmin = ref.position - QVector3D(half, half, 0.0f);
            bmax = ref.position + QVector3D(half, half, half * 2.0f);
        }

        ref.boundsMin = bmin;
        ref.boundsMax = bmax;

        // NPCs and small pickups do not create static world AABBs
        const bool solidRef = !ref.isNpc && !ref.isPickup;
        if (solidRef)
        {
            WorldAabb aabb;
            aabb.refFormId = ref.formId;
            aabb.min = bmin;
            aabb.max = bmax;
            aabb.solid = true;
            m_worldAabbs.append(aabb);
        }

        // Feed static/architectural meshes into NavMeshGenerator (swizzled Z-up -> Y-up)
        if (parsedMesh && ref.recordType == QLatin1String("STAT"))
        {
            const unsigned int vOffset = static_cast<unsigned int>(swizzledVerts.size());
            swizzledVerts.reserve(swizzledVerts.size() + refVerts.size());
            for (const QVector3D& v : refVerts)
            {
                // Swizzle (x, y, z) -> (x, z, y) for Y-up NavMeshGenerator
                swizzledVerts.append(QVector3D(v.x(), v.z(), v.y()));
            }
            for (unsigned int idx : refIndices)
                navIndices.append(vOffset + idx);
        }
    }

    if (!swizzledVerts.isEmpty() && navIndices.size() >= 3)
    {
        NavMeshGenerator gen;
        const NavMeshGenerator::NavMesh nav = gen.generateFromVertices(swizzledVerts, navIndices);
        m_navTriCount = nav.triangles.size();
        m_navTriangles.reserve(m_navTriCount);
        m_navAdj.resize(m_navTriCount);

        for (const NavMeshGenerator::NavTriangle& tri : nav.triangles)
        {
            NavTriangleZ tz;
            // Swizzle back (x, y, z) -> (x, z, y) to Bethesda Z-up
            tz.v0 = QVector3D(tri.v0.x(), tri.v0.z(), tri.v0.y());
            tz.v1 = QVector3D(tri.v1.x(), tri.v1.z(), tri.v1.y());
            tz.v2 = QVector3D(tri.v2.x(), tri.v2.z(), tri.v2.y());
            tz.center = QVector3D(tri.center.x(), tri.center.z(), tri.center.y());
            m_navTriangles.append(tz);
        }

        for (const QPair<int, int>& edge : nav.edges)
        {
            if (edge.first >= 0 && edge.first < m_navTriCount
                && edge.second >= 0 && edge.second < m_navTriCount)
            {
                m_navAdj[edge.first].append(edge.second);
                m_navAdj[edge.second].append(edge.first);
            }
        }
    }
}

QString GameRuntimeState::resolveAssetPath(const QString& relativePath) const
{
    if (relativePath.trimmed().isEmpty())
        return QString();

    QString norm = relativePath;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (norm.startsWith(QLatin1Char('/')))
        norm.remove(0, 1);

    if (QFileInfo::exists(norm))
        return QFileInfo(norm).absoluteFilePath();

    auto tryDir = [&](const QString& dir) -> QString {
        if (dir.isEmpty())
            return QString();
        const QString direct = QDir(dir).filePath(norm);
        if (QFileInfo::exists(direct))
            return direct;
        QString resolved = AssetResolver::resolveOrExtract(norm, dir);
        if (resolved.isEmpty() && !norm.startsWith(QLatin1String("meshes/"), Qt::CaseInsensitive)
            && norm.endsWith(QLatin1String(".nif"), Qt::CaseInsensitive))
        {
            resolved = AssetResolver::resolveOrExtract(QStringLiteral("meshes/") + norm, dir);
        }
        if (resolved.isEmpty() && !norm.startsWith(QLatin1String("sound/"), Qt::CaseInsensitive)
            && norm.endsWith(QLatin1String(".wav"), Qt::CaseInsensitive))
        {
            resolved = AssetResolver::resolveOrExtract(QStringLiteral("sound/") + norm, dir);
        }
        return resolved;
    };

    QString res = tryDir(m_dataDir);
    if (res.isEmpty() && !m_retailFallbackDataDir.isEmpty())
        res = tryDir(m_retailFallbackDataDir);
    return res;
}

void GameRuntimeState::setMovementInput(float forward, float strafe, bool sprint, bool jumpPressed)
{
    m_inputForward = qBound(-1.0f, forward, 1.0f);
    m_inputStrafe = qBound(-1.0f, strafe, 1.0f);
    m_inputSprint = sprint;
    if (jumpPressed)
        m_inputJumpPressed = true;
}

void GameRuntimeState::addLookDelta(float dYawDeg, float dPitchDeg)
{
    m_playerYawDeg += dYawDeg;
    while (m_playerYawDeg >= 360.0f)
        m_playerYawDeg -= 360.0f;
    while (m_playerYawDeg < 0.0f)
        m_playerYawDeg += 360.0f;
    m_playerPitchDeg = qBound(-89.0f, m_playerPitchDeg + dPitchDeg, 89.0f);
}

void GameRuntimeState::setPlayerPose(const QVector3D& feetPos, float yawDeg, float pitchDeg)
{
    m_playerPos = feetPos;
    m_playerYawDeg = yawDeg;
    m_playerPitchDeg = qBound(-89.0f, pitchDeg, 89.0f);
}

QVector3D GameRuntimeState::resolvePlayerMovement(const QVector3D& desiredDelta)
{
    QVector3D pos = m_playerPos;

    auto collidesXY = [&](const QVector3D& testPos) -> bool {
        const QVector3D pMin(testPos.x() - kPlayerRadius, testPos.y() - kPlayerRadius, testPos.z() + kPlayerStepHeight);
        const QVector3D pMax(testPos.x() + kPlayerRadius, testPos.y() + kPlayerRadius, testPos.z() + kPlayerHeight);

        for (const WorldAabb& box : m_worldAabbs)
        {
            if (!box.solid)
                continue;
            if (pMin.x() < box.max.x() && pMax.x() > box.min.x()
                && pMin.y() < box.max.y() && pMax.y() > box.min.y()
                && pMin.z() < box.max.z() && pMax.z() > box.min.z())
            {
                return true;
            }
        }
        return false;
    };

    // Separate X and Y axis sweeps for smooth wall sliding
    QVector3D tryX = pos + QVector3D(desiredDelta.x(), 0.0f, 0.0f);
    if (!collidesXY(tryX))
        pos.setX(tryX.x());

    QVector3D tryY = pos + QVector3D(0.0f, desiredDelta.y(), 0.0f);
    if (!collidesXY(tryY))
        pos.setY(tryY.y());

    return pos;
}

QVector<QVector3D> GameRuntimeState::computeNavPath(const QVector3D& start, const QVector3D& goal) const
{
    if (m_navTriangles.isEmpty())
        return { goal };

    auto nearestTri = [&](const QVector3D& pt) -> int {
        int best = -1;
        float bestD2 = std::numeric_limits<float>::max();
        for (int i = 0; i < m_navTriangles.size(); ++i)
        {
            const float d2 = (m_navTriangles[i].center - pt).lengthSquared();
            if (d2 < bestD2)
            {
                bestD2 = d2;
                best = i;
            }
        }
        return best;
    };

    const int startTri = nearestTri(start);
    const int goalTri = nearestTri(goal);
    if (startTri < 0 || goalTri < 0 || startTri == goalTri)
        return { goal };

    QVector<int> parent(m_navTriCount, -1);
    QVector<bool> visited(m_navTriCount, false);
    QQueue<int> queue;
    visited[startTri] = true;
    queue.enqueue(startTri);

    bool found = false;
    while (!queue.isEmpty())
    {
        const int cur = queue.dequeue();
        if (cur == goalTri)
        {
            found = true;
            break;
        }
        for (int nxt : m_navAdj[cur])
        {
            if (!visited[nxt])
            {
                visited[nxt] = true;
                parent[nxt] = cur;
                queue.enqueue(nxt);
            }
        }
    }

    if (!found)
        return { goal };

    QVector<int> triChain;
    for (int cur = goalTri; cur != -1; cur = parent[cur])
        triChain.append(cur);
    std::reverse(triChain.begin(), triChain.end());

    QVector<QVector3D> waypoints;
    waypoints.reserve(triChain.size() + 1);
    for (int idx : triChain)
        waypoints.append(m_navTriangles[idx].center);
    waypoints.append(goal);
    return waypoints;
}

void GameRuntimeState::updateNpcAi(float dt)
{
    auto tryMoveNpc = [&](LiveNpc& npc, const QVector3D& nextPos) -> bool {
        const QVector3D nMin(nextPos.x() - 20.0f, nextPos.y() - 20.0f, nextPos.z() + kPlayerStepHeight);
        const QVector3D nMax(nextPos.x() + 20.0f, nextPos.y() + 20.0f, nextPos.z() + 160.0f);
        for (const WorldAabb& box : m_worldAabbs)
        {
            if (nMin.x() < box.max.x() && nMax.x() > box.min.x()
                && nMin.y() < box.max.y() && nMax.y() > box.min.y()
                && nMin.z() < box.max.z() && nMax.z() > box.min.z())
            {
                return false;
            }
        }
        if ((nextPos - npc.position).lengthSquared() > 1e-4f)
            npc.movingThisTick = true;
        npc.position = nextPos;
        return true;
    };

    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        LiveNpc& npc = m_liveNpcs[i];
        npc.movingThisTick = false;
        if (npc.dead)
            continue;

        if (npc.attackCooldown > 0.0f)
            npc.attackCooldown = std::max(0.0f, npc.attackCooldown - dt);

        if (!npc.hostile)
        {
            // Friendly/neutral ambient wander around homePos (paused while in dialogue with this NPC)
            if (m_dialogueNpcIndex == i)
                continue;

            npc.wanderTimer -= dt;
            if (npc.wanderTimer <= 0.0f)
            {
                ++npc.wanderStep;
                const quint32 h = npc.refFormId * 2654435761u + static_cast<quint32>(npc.wanderStep) * 40503u;
                const float angle = (float(h & 0xFFFFu) / 65535.0f) * (2.0f * kPi);
                const float radius = 35.0f + (float((h >> 16) & 0xFFu) / 255.0f) * 85.0f;
                npc.wanderTarget = npc.homePos + QVector3D(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f);
                npc.wanderTimer = 3.0f + float((h >> 24) & 0x03u) * 0.8f;
            }

            QVector3D toTarget = npc.wanderTarget - npc.position;
            toTarget.setZ(0.0f);
            const float targetDist = toTarget.length();
            if (targetDist > 12.0f)
            {
                toTarget /= targetDist;
                npc.rotation.setZ(std::atan2(-toTarget.x(), toTarget.y()));
                const float wanderSpeed = std::min(55.0f, npc.moveSpeed * 0.4f);
                const QVector3D nextPos = npc.position + toTarget * (wanderSpeed * dt);
                if (!tryMoveNpc(npc, nextPos))
                    npc.wanderTarget = npc.homePos;
            }
            continue;
        }

        const QVector3D toPlayer = m_playerPos - npc.position;
        const float distXY = std::hypot(toPlayer.x(), toPlayer.y());
        if (distXY > 1600.0f)
            continue;

        // Face player
        if (distXY > 1e-3f)
            npc.rotation.setZ(std::atan2(-toPlayer.x(), toPlayer.y()));

        const bool useRangedBehavior = npc.ranged || (m_genreMode == QLatin1String("shooter") && distXY > 160.0f);
        if (useRangedBehavior)
        {
            const QVector3D dirToPlayer = distXY > 1e-3f
                ? QVector3D(toPlayer.x() / distXY, toPlayer.y() / distXY, 0.0f)
                : QVector3D(0.0f, 1.0f, 0.0f);
            const QVector3D lateral(-dirToPlayer.y(), dirToPlayer.x(), 0.0f);

            npc.strafeFlipTimer -= dt;
            if (npc.strafeFlipTimer <= 0.0f)
            {
                npc.strafeDir = -npc.strafeDir;
                npc.strafeFlipTimer = 1.8f + float((npc.refFormId + static_cast<quint32>(i)) % 3u) * 0.6f;
            }

            QVector3D moveDir;
            if (distXY > 560.0f)
                moveDir = dirToPlayer;
            else if (distXY < 260.0f)
                moveDir = -dirToPlayer + lateral * (0.4f * npc.strafeDir);
            else
                moveDir = lateral * npc.strafeDir;

            if (moveDir.lengthSquared() > 1e-4f)
            {
                moveDir.normalize();
                const QVector3D nextPos = npc.position + moveDir * (npc.moveSpeed * 0.85f * dt);
                if (!tryMoveNpc(npc, nextPos))
                    npc.strafeDir = -npc.strafeDir;
            }

            if (npc.attackCooldown <= 0.0f && !m_playerStats.dead && distXY <= 900.0f)
            {
                npc.attackCooldown = 1.45f;
                npc.attackAnimTimer = kNpcAttackAnimDuration;
                const QVector3D npcEye = npc.position + QVector3D(0.0f, 0.0f, 130.0f);
                const QVector3D playerCenter = m_playerPos + QVector3D(0.0f, 0.0f, 110.0f);
                RuntimeTracerBeam beam;
                beam.start = npcEye;
                beam.end = playerCenter;
                beam.color = QVector3D(1.0f, 0.35f, 0.25f);
                beam.ttl = 0.14f;
                m_tracerBeams.append(beam);

                const float mitigation = 100.0f / (100.0f + std::max(0.0f, m_playerStats.armorRating));
                const float dmg = npc.damage * mitigation;
                m_playerStats.health = std::max(0.0f, m_playerStats.health - dmg);
                if (m_playerStats.health <= 0.0f)
                {
                    m_playerStats.dead = true;
                    showMessage(QStringLiteral("You have fallen!"));
                }
                else
                {
                    showMessage(QStringLiteral("%1 fires for %2 damage!").arg(npc.name).arg(qRound(dmg)));
                }
            }
            continue;
        }

        if (distXY > 115.0f)
        {
            npc.navRepathTimer -= dt;
            if (npc.navRepathTimer <= 0.0f || npc.pathWaypoints.isEmpty())
            {
                npc.pathWaypoints = computeNavPath(npc.position, m_playerPos);
                npc.pathIndex = 0;
                npc.navRepathTimer = 0.45f;
            }

            QVector3D target = m_playerPos;
            while (npc.pathIndex < npc.pathWaypoints.size())
            {
                const QVector3D wp = npc.pathWaypoints[npc.pathIndex];
                if (std::hypot(wp.x() - npc.position.x(), wp.y() - npc.position.y()) < 36.0f
                    && npc.pathIndex + 1 < npc.pathWaypoints.size())
                {
                    ++npc.pathIndex;
                }
                else
                {
                    target = wp;
                    break;
                }
            }

            QVector3D dir = target - npc.position;
            dir.setZ(0.0f);
            if (dir.lengthSquared() > 1e-4f)
            {
                dir.normalize();
                const float step = npc.moveSpeed * dt;
                const QVector3D nextPos = npc.position + dir * step;
                tryMoveNpc(npc, nextPos);
            }
        }
        else if (npc.attackCooldown <= 0.0f && !m_playerStats.dead)
        {
            npc.attackCooldown = 1.25f;
            npc.attackAnimTimer = kNpcAttackAnimDuration;
            const float mitigation = 100.0f / (100.0f + std::max(0.0f, m_playerStats.armorRating));
            const float dmg = npc.damage * mitigation;
            m_playerStats.health = std::max(0.0f, m_playerStats.health - dmg);
            if (m_playerStats.health <= 0.0f)
            {
                m_playerStats.dead = true;
                showMessage(QStringLiteral("You have fallen!"));
            }
            else
            {
                showMessage(QStringLiteral("%1 strikes for %2 damage!").arg(npc.name).arg(qRound(dmg)));
            }
        }
    }
}

void GameRuntimeState::updateNpcProceduralAnimation(float dt)
{
    const float blend = std::min(1.0f, dt * 8.0f);

    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        LiveNpc& npc = m_liveNpcs[i];
        QVector3D visualPos = npc.position;
        QVector3D visualRot = npc.rotation;

        if (npc.dead)
        {
            if (npc.deathAnimProgress >= 1.0f)
                continue;
            npc.deathAnimProgress = std::min(1.0f, npc.deathAnimProgress + dt / kNpcDeathAnimDuration);
            const float t = npc.deathAnimProgress;
            const float s = t * t * (3.0f - 2.0f * t);
            visualRot.setX(s * npc.rotation.x());
            visualRot.setY(npc.rotation.y() + 0.08f * s);
            npc.animSpeed = 0.0f;
            npc.attackAnimTimer = 0.0f;
        }
        else
        {
            const float targetSpeed = npc.movingThisTick ? 1.0f : 0.0f;
            npc.animSpeed += (targetSpeed - npc.animSpeed) * blend;

            npc.animPhase += dt * (2.1f + 5.4f * npc.animSpeed);
            constexpr float kPhaseWrap = 2.0f * kPi * 20.0f;
            if (npc.animPhase > kPhaseWrap)
                npc.animPhase = std::fmod(npc.animPhase, kPhaseWrap);

            const float idleWeight = 1.0f - npc.animSpeed;
            const float breathZ = (std::sin(npc.animPhase) * 0.5f + 0.5f) * 1.8f * idleWeight;
            const float yawScan = (m_dialogueNpcIndex == i)
                ? 0.0f
                : std::sin(npc.animPhase * 0.45f) * 0.06f * idleWeight;

            const float strideZ = std::abs(std::sin(npc.animPhase)) * 3.8f * npc.animSpeed;
            const float strideRoll = std::sin(npc.animPhase) * 0.055f * npc.animSpeed;
            const float stridePitch = 0.045f * npc.animSpeed;

            float attackPulse = 0.0f;
            if (npc.attackAnimTimer > 0.0f)
            {
                npc.attackAnimTimer = std::max(0.0f, npc.attackAnimTimer - dt);
                const float u = 1.0f - (npc.attackAnimTimer / kNpcAttackAnimDuration);
                attackPulse = std::sin(u * kPi);
            }

            const float yaw = npc.rotation.z();
            const QVector3D fwd(-std::sin(yaw), std::cos(yaw), 0.0f);
            visualPos += QVector3D(0.0f, 0.0f, breathZ + strideZ) + fwd * (12.0f * attackPulse);
            visualRot.setX(visualRot.x() + stridePitch + 0.28f * attackPulse);
            visualRot.setY(visualRot.y() + strideRoll);
            visualRot.setZ(visualRot.z() + yawScan);
        }

        bool changed = false;
        for (CellWorldRef& cr : m_cellRefs)
        {
            if (cr.formId == npc.refFormId)
            {
                if ((cr.position - visualPos).lengthSquared() > 1e-6f
                    || (cr.rotation - visualRot).lengthSquared() > 1e-6f)
                {
                    cr.position = visualPos;
                    cr.rotation = visualRot;
                    changed = true;
                }
                break;
            }
        }
        if (changed)
            emit refTransformChanged(npc.refFormId, visualPos, visualRot);
    }
}

void GameRuntimeState::setGenreMode(const QString& genre)
{
    const QString norm = genre.trimmed().toLower();
    if (norm == QLatin1String("shooter") || norm == QLatin1String("hybrid"))
        m_genreMode = norm;
    else
        m_genreMode = QStringLiteral("rpg");
}

float GameRuntimeState::reloadProgress() const
{
    if (!m_reloading || m_reloadDuration <= 1e-4f)
        return 0.0f;
    return qBound(0.0f, 1.0f - (m_reloadTimer / m_reloadDuration), 1.0f);
}

bool GameRuntimeState::startReload()
{
    if (!m_loaded || m_playerStats.dead || m_reloading)
        return false;
    if (m_ammoInMagazine >= m_magazineSize)
        return false;

    m_reloading = true;
    m_reloadTimer = m_reloadDuration;
    showMessage(QStringLiteral("Reloading..."));
    return true;
}

void GameRuntimeState::gainXp(int amount)
{
    if (amount <= 0)
        return;
    m_playerStats.xp += amount;
    while (m_playerStats.xp >= m_playerStats.xpToNextLevel)
    {
        m_playerStats.xp -= m_playerStats.xpToNextLevel;
        ++m_playerStats.level;
        m_playerStats.xpToNextLevel = std::max(100, qRound(m_playerStats.xpToNextLevel * 1.35f));
        m_playerStats.maxHealth += 15.0f;
        m_playerStats.maxMagicka += 10.0f;
        m_playerStats.maxStamina += 10.0f;
        m_playerStats.health = m_playerStats.maxHealth;
        m_playerStats.magicka = m_playerStats.maxMagicka;
        m_playerStats.stamina = m_playerStats.maxStamina;
        showMessage(QStringLiteral("Level Up! You reached Level %1!").arg(m_playerStats.level));
    }
}

void GameRuntimeState::tick(float dtSeconds)
{
    if (!m_loaded)
        return;

    const float dt = qBound(0.0f, dtSeconds, 0.1f);
    if (m_attackCooldown > 0.0f)
        m_attackCooldown = std::max(0.0f, m_attackCooldown - dt);

    // Decay shooter feedback timers
    if (m_recoilPitchOffset > 0.0f)
        m_recoilPitchOffset = std::max(0.0f, m_recoilPitchOffset - dt * 12.0f);
    if (m_hitMarkerRemaining > 0.0f)
        m_hitMarkerRemaining = std::max(0.0f, m_hitMarkerRemaining - dt);
    if (m_muzzleFlashRemaining > 0.0f)
        m_muzzleFlashRemaining = std::max(0.0f, m_muzzleFlashRemaining - dt);

    if (m_reloading)
    {
        m_reloadTimer -= dt;
        if (m_reloadTimer <= 0.0f)
        {
            m_reloading = false;
            m_reloadTimer = 0.0f;
            m_ammoInMagazine = m_magazineSize;
            showMessage(QStringLiteral("Reloaded."));
        }
    }

    // 1. Player movement & Z gravity (paused while dead or in dialogue)
    if (!m_playerStats.dead && !isInDialogue())
    {
        const float yawRad = m_playerYawDeg * kDegToRad;
        const QVector3D forward(std::sin(yawRad), std::cos(yawRad), 0.0f);
        const QVector3D right(std::cos(yawRad), -std::sin(yawRad), 0.0f);

        QVector3D wishDir = forward * m_inputForward + right * m_inputStrafe;
        if (wishDir.lengthSquared() > 1.0f)
            wishDir.normalize();

        bool sprinting = m_inputSprint && (wishDir.lengthSquared() > 0.01f) && (m_playerStats.stamina > 2.0f);
        const float speed = kWalkSpeed * (sprinting ? kSprintMultiplier : 1.0f);
        if (sprinting)
            m_playerStats.stamina = std::max(0.0f, m_playerStats.stamina - 18.0f * dt);
        else
            m_playerStats.stamina = std::min(m_playerStats.maxStamina, m_playerStats.stamina + 14.0f * dt);

        if (m_inputJumpPressed && m_playerGrounded)
        {
            m_playerVelZ = kJumpVelocity;
            m_playerGrounded = false;
        }
        m_inputJumpPressed = false;

        if (wishDir.lengthSquared() > 1e-5f)
            m_playerPos = resolvePlayerMovement(wishDir * (speed * dt));

        // Vertical gravity & ground support
        m_playerVelZ -= kGravity * dt;
        m_playerPos.setZ(m_playerPos.z() + m_playerVelZ * dt);

        float supportZ = 0.0f;
        bool foundFloor = false;
        const QVector3D footMin(m_playerPos.x() - kPlayerRadius, m_playerPos.y() - kPlayerRadius, m_playerPos.z());
        const QVector3D footMax(m_playerPos.x() + kPlayerRadius, m_playerPos.y() + kPlayerRadius, m_playerPos.z() + kPlayerHeight);
        for (const WorldAabb& box : m_worldAabbs)
        {
            if (!box.solid)
                continue;
            if (aabbOverlaps2D(footMin, footMax, box.min, box.max)
                && box.max.z() <= m_playerPos.z() + kPlayerStepHeight)
            {
                if (!foundFloor || box.max.z() > supportZ)
                {
                    supportZ = box.max.z();
                    foundFloor = true;
                }
            }
        }
        if (!foundFloor)
            supportZ = 0.0f;

        if (m_playerPos.z() <= supportZ)
        {
            m_playerPos.setZ(supportZ);
            m_playerVelZ = 0.0f;
            m_playerGrounded = true;
        }
        else
        {
            m_playerGrounded = false;
        }
    }
    else
    {
        m_inputJumpPressed = false;
    }

    // Magicka regeneration
    m_playerStats.magicka = std::min(m_playerStats.maxMagicka, m_playerStats.magicka + 6.0f * dt);

    // 2. NPC AI, combat & procedural animation cues
    updateNpcAi(dt);
    updateNpcProceduralAnimation(dt);

    // 3. ObScript SCPT GameMode scripts + Papyrus OnInit / throttled OnUpdate (10k instruction watchdog)
    m_papyrusUpdateAccum += dt;
    const bool runPapyrusUpdate = (m_papyrusUpdateAccum >= kPapyrusUpdateInterval);
    if (runPapyrusUpdate)
        m_papyrusUpdateAccum = 0.0f;

    for (ScriptRuntime& script : m_scripts)
    {
        if (script.isPapyrus)
        {
            if (!script.papyrusOk)
                continue;
            const QString instKey = script.selfRefId.isEmpty() ? QStringLiteral("default") : script.selfRefId;
            const auto instIt = script.papyrusInstances.constFind(instKey);
            if (instIt == script.papyrusInstances.constEnd() || !instIt.value().initialized)
            {
                // runPapyrusEvent fires OnInit once and marks the instance initialized.
                runPapyrusEvent(script, QStringLiteral("OnInit"), instKey, script.selfRefId, script.editorId);
            }
            if (runPapyrusUpdate && script.papyrusScript.events.contains(QStringLiteral("onupdate")))
            {
                runPapyrusEvent(script, QStringLiteral("OnUpdate"), instKey, script.selfRefId, script.editorId);
            }
            continue;
        }
        if (!script.unit.ok)
            continue;
        const bool hasGameMode = script.unit.blockPrograms.contains(QStringLiteral("gamemode"))
                              || !script.unit.program.code.isEmpty();
        if (!hasGameMode)
            continue;
        ObScript::ExecutionContext ctx;
        ctx.selfEditorId = script.editorId;
        ctx.activeBlock = QStringLiteral("GameMode");
        ctx.maxInstructions = kScriptWatchdogInstructions;
        m_vm.executeUnit(script.unit, *this, ctx, &script.locals);
    }

    // 4. Expire tracer beams & HUD notifications
    for (int i = m_tracerBeams.size() - 1; i >= 0; --i)
    {
        m_tracerBeams[i].ttl -= dt;
        if (m_tracerBeams[i].ttl <= 0.0f)
            m_tracerBeams.removeAt(i);
    }
    for (int i = m_notifications.size() - 1; i >= 0; --i)
    {
        m_notifications[i].remainingSeconds -= dt;
        if (m_notifications[i].remainingSeconds <= 0.0f)
            m_notifications.removeAt(i);
    }
}

QString GameRuntimeState::interactionPrompt(float maxRange) const
{
    if (!m_loaded)
        return QString();

    const QVector3D eye = playerEyePosition();
    float bestScore = std::numeric_limits<float>::max();
    QString prompt;

    for (const CellWorldRef& ref : m_cellRefs)
    {
        if (!ref.visible)
            continue;
        if (!ref.isDoor && !ref.isNpc && !ref.isContainer && !ref.isPickup && !ref.isActivator)
            continue;

        if (ref.isNpc)
        {
            const int npcIdx = findLiveNpcIndexByTarget(QString::number(ref.formId));
            if (npcIdx >= 0 && (m_liveNpcs[npcIdx].dead || m_liveNpcs[npcIdx].hostile))
                continue;
        }

        const QVector3D refTarget = ref.position + QVector3D(0.0f, 0.0f, ref.isNpc ? 90.0f : 20.0f);
        const float dist = (refTarget - eye).length();
        const float flatDist = std::hypot(ref.position.x() - m_playerPos.x(), ref.position.y() - m_playerPos.y());
        const float effectiveDist = std::min(dist, flatDist);
        if (effectiveDist > maxRange)
            continue;

        if (effectiveDist < bestScore)
        {
            bestScore = effectiveDist;
            const QString label = ref.displayName.isEmpty() ? ref.baseEditorId : ref.displayName;
            if (ref.isDoor)
                prompt = QStringLiteral("[E] Enter %1").arg(label);
            else if (ref.isNpc)
                prompt = QStringLiteral("[E] Talk to %1").arg(label);
            else if (ref.isContainer)
                prompt = ref.containerLooted
                    ? QStringLiteral("[E] %1 (Empty)").arg(label)
                    : QStringLiteral("[E] Loot %1").arg(label);
            else if (ref.isPickup)
                prompt = QStringLiteral("[E] Take %1").arg(label);
            else
                prompt = QStringLiteral("[E] Activate %1").arg(label);
        }
    }
    return prompt;
}

GameRuntimeState::ActionResult GameRuntimeState::activateNearest(float maxRange)
{
    ActionResult res;
    if (!m_loaded)
        return res;

    const QVector3D eye = playerEyePosition();
    int bestRefIdx = -1;
    float bestScore = std::numeric_limits<float>::max();

    for (int i = 0; i < m_cellRefs.size(); ++i)
    {
        const CellWorldRef& ref = m_cellRefs[i];
        if (!ref.visible)
            continue;
        if (!ref.isDoor && !ref.isNpc && !ref.isContainer && !ref.isPickup && !ref.isActivator)
            continue;

        if (ref.isNpc)
        {
            const int npcIdx = findLiveNpcIndexByTarget(QString::number(ref.formId));
            if (npcIdx >= 0 && (m_liveNpcs[npcIdx].dead || m_liveNpcs[npcIdx].hostile))
                continue;
        }

        const float dist = (ref.position + QVector3D(0.0f, 0.0f, ref.isNpc ? 90.0f : 20.0f) - eye).length();
        const float flatDist = std::hypot(ref.position.x() - m_playerPos.x(), ref.position.y() - m_playerPos.y());
        const float effectiveDist = std::min(dist, flatDist);
        if (effectiveDist > maxRange)
            continue;

        if (effectiveDist < bestScore)
        {
            bestScore = effectiveDist;
            bestRefIdx = i;
        }
    }

    if (bestRefIdx < 0)
    {
        res.message = QStringLiteral("Nothing in reach.");
        return res;
    }

    CellWorldRef& ref = m_cellRefs[bestRefIdx];
    res.targetFormId = ref.formId;
    res.targetEditorId = ref.baseEditorId.isEmpty() ? ref.editorId : ref.baseEditorId;

    if (ref.isDoor)
    {
        if (ref.locked)
        {
            res.ok = false;
            res.actionType = QStringLiteral("door");
            res.message = QStringLiteral("%1 is locked.").arg(ref.displayName);
            showMessage(res.message);
            return res;
        }
        if (!ref.doorDestCell.isEmpty())
        {
            const QVector3D destPos = ref.doorDestPos;
            float destYaw = ref.doorDestRot.z() * kRadToDeg;
            if (enterCell(ref.doorDestCell, &destPos, &destYaw))
            {
                res.ok = true;
                res.actionType = QStringLiteral("door");
                res.cellChanged = true;
                res.message = QStringLiteral("Entered %1").arg(m_currentCellName);
                showMessage(res.message);
                return res;
            }
        }
        res.ok = true;
        res.actionType = QStringLiteral("door");
        res.message = QStringLiteral("Opened %1").arg(ref.displayName);
        showMessage(res.message);
        return res;
    }

    if (ref.isNpc)
    {
        const int npcIdx = findLiveNpcIndexByTarget(QString::number(ref.formId));
        if (npcIdx >= 0)
        {
            m_dialogueNpcIndex = npcIdx;
            m_lastDialogueResponseText.clear();
            res.ok = true;
            res.actionType = QStringLiteral("dialogue");
            res.dialogueStarted = true;
            res.message = QStringLiteral("Speaking with %1").arg(m_liveNpcs[npcIdx].name);
            return res;
        }
    }

    if (ref.isContainer)
    {
        if (ref.containerLooted)
        {
            res.ok = true;
            res.actionType = QStringLiteral("container");
            res.message = QStringLiteral("%1 is empty.").arg(ref.displayName);
            showMessage(res.message);
            return res;
        }

        int lootedCount = 0;
        if (m_gameFormat == GameFormat::Game::Morrowind)
        {
            const ContainerDef c = m_tes3ContByEditorId.value(ref.baseEditorId.toLower());
            for (const auto& entry : c.tes3Items)
            {
                addItem(entry.first, entry.second);
                lootedCount += entry.second;
            }
        }
        else
        {
            const ContainerDef c = m_contByFormId.value(ref.baseFormId);
            for (const auto& entry : c.tes4Items)
            {
                const ItemDef def = m_itemByFormId.value(entry.first);
                const QString itemId = def.editorId.isEmpty() ? QString::number(entry.first) : def.editorId;
                addItem(itemId, entry.second);
                lootedCount += entry.second;
            }
        }
        ref.containerLooted = true;
        m_lootedContainers.insert(ref.formId);
        res.ok = true;
        res.actionType = QStringLiteral("container");
        res.message = QStringLiteral("Looted %1 (%2 item(s))").arg(ref.displayName).arg(lootedCount);
        showMessage(res.message);
        return res;
    }

    if (ref.isPickup)
    {
        const QString itemId = !ref.baseEditorId.isEmpty() ? ref.baseEditorId : QString::number(ref.baseFormId);
        addItem(itemId, 1);
        ref.visible = false;
        m_disabledRefs.insert(ref.formId);
        emit refVisibilityChanged(ref.formId, false);
        res.ok = true;
        res.actionType = QStringLiteral("pickup");
        res.message = QStringLiteral("Picked up %1").arg(ref.displayName);
        showMessage(res.message);
        return res;
    }

    if (ref.isActivator)
    {
        const quint32 refFormId = ref.formId;
        const QString refFormIdStr = QString::number(refFormId);
        const QString selfEdid = ref.editorId.isEmpty() ? ref.baseEditorId : ref.editorId;
        const QString displayName = ref.displayName;
        const QVector<ObScript::Value> activateArgs{ ObScript::Value::fromString(QStringLiteral("player")) };

        for (ScriptRuntime& script : m_scripts)
        {
            if (script.isPapyrus)
            {
                if (script.papyrusOk && script.papyrusScript.events.contains(QStringLiteral("onactivate")))
                    runPapyrusEvent(script, QStringLiteral("OnActivate"), refFormIdStr, refFormIdStr, selfEdid, activateArgs);
                continue;
            }
            if (script.unit.ok && script.unit.blockPrograms.contains(QStringLiteral("onactivate")))
            {
                ObScript::ExecutionContext ctx;
                ctx.selfRefId = refFormIdStr;
                ctx.selfEditorId = selfEdid;
                ctx.activeBlock = QStringLiteral("OnActivate");
                ctx.maxInstructions = kScriptWatchdogInstructions;
                m_vm.executeUnit(script.unit, *this, ctx, &script.locals);
            }
        }
        res.ok = true;
        res.actionType = QStringLiteral("activator");
        res.message = QStringLiteral("Activated %1").arg(displayName);
        showMessage(res.message);
        return res;
    }

    return res;
}

void GameRuntimeState::applyDamageToNpc(int npcIdx, float amount)
{
    if (npcIdx < 0 || npcIdx >= m_liveNpcs.size())
        return;

    LiveNpc& npc = m_liveNpcs[npcIdx];
    if (npc.dead)
        return;

    npc.hostile = true;
    npc.health = std::max(0.0f, npc.health - std::max(0.0f, amount));
    if (npc.health <= 0.0f)
    {
        const quint32 npcRefFormId = npc.refFormId;
        const QString npcRefIdStr = QString::number(npcRefFormId);
        const QString npcEditorId = npc.editorId;
        const QString npcName = npc.name;
        const float npcMaxHealth = npc.maxHealth;

        npc.dead = true;
        npc.attackAnimTimer = 0.0f;
        npc.deathAnimProgress = 0.0f;
        // Canonical persisted rotation is slumped horizontally; visual tilt eases in updateNpcProceduralAnimation().
        npc.rotation.setX(kPi * 0.5f);

        PersistedNpcState ps;
        ps.cellEditorId = m_currentCellEditorId;
        ps.editorId = npcEditorId;
        ps.refEditorId = npc.refEditorId;
        ps.position = npc.position;
        ps.rotation = npc.rotation;
        ps.health = 0.0f;
        ps.maxHealth = npcMaxHealth;
        ps.hostile = npc.hostile;
        ps.dead = true;
        m_npcStateByRefFormId.insert(npcRefFormId, ps);

        const QVector<ObScript::Value> deathArgs{ ObScript::Value::fromString(QStringLiteral("player")) };
        for (ScriptRuntime& script : m_scripts)
        {
            if (script.isPapyrus)
            {
                if (script.papyrusOk && script.papyrusScript.events.contains(QStringLiteral("ondeath")))
                    runPapyrusEvent(script, QStringLiteral("OnDeath"), npcRefIdStr, npcRefIdStr, npcEditorId, deathArgs);
                continue;
            }
            if (script.unit.ok && script.unit.blockPrograms.contains(QStringLiteral("ondeath")))
            {
                ObScript::ExecutionContext ctx;
                ctx.selfRefId = npcRefIdStr;
                ctx.selfEditorId = npcEditorId;
                ctx.activeBlock = QStringLiteral("OnDeath");
                ctx.maxInstructions = kScriptWatchdogInstructions;
                m_vm.executeUnit(script.unit, *this, ctx, &script.locals);
            }
        }
        showMessage(QStringLiteral("Defeated %1!").arg(npcName));
        gainXp(std::max(25, qRound(npcMaxHealth * 0.5f)));
    }
    else
    {
        showMessage(QStringLiteral("Hit %1 (%2 HP left)").arg(npc.name).arg(qRound(npc.health)));
    }
}

GameRuntimeState::ActionResult GameRuntimeState::attackPrimary()
{
    ActionResult res;
    res.actionType = QStringLiteral("attack");
    if (!m_loaded || m_playerStats.dead)
        return res;
    if (m_attackCooldown > 0.0f)
    {
        res.message = QStringLiteral("Weapon recovering...");
        return res;
    }

    float damage = 12.0f;
    bool ranged = false;
    QString weaponName = QStringLiteral("Fists");
    QString ammoId;

    for (const InventoryItem& item : m_inventory)
    {
        if (item.kind == QLatin1String("WEAP")
            && (item.equipped || item.editorId.compare(m_equippedWeaponId, Qt::CaseInsensitive) == 0))
        {
            damage = item.damage > 0.0f ? item.damage : 16.0f;
            ranged = item.ranged;
            weaponName = item.name;
            ammoId = item.ammoEditorId;
            if (ammoId.isEmpty() && item.ammoFormId != 0 && m_itemByFormId.contains(item.ammoFormId))
                ammoId = m_itemByFormId[item.ammoFormId].editorId;
            break;
        }
    }

    if (ranged)
    {
        if (m_reloading)
        {
            res.ok = false;
            res.message = QStringLiteral("Reloading...");
            return res;
        }
        if (m_ammoInMagazine <= 0)
        {
            startReload();
            res.ok = false;
            res.message = QStringLiteral("Magazine empty — reloading!");
            return res;
        }
    }

    if (ranged && m_gameFormat != GameFormat::Game::Morrowind)
    {
        // Consume 1 matching AMMO (or any AMMO in inventory)
        QString ammoToConsume;
        if (!ammoId.isEmpty() && getItemCount(ammoId) > 0)
        {
            ammoToConsume = ammoId;
        }
        else
        {
            for (const InventoryItem& item : m_inventory)
            {
                if (item.kind == QLatin1String("AMMO") && item.count > 0)
                {
                    ammoToConsume = item.editorId;
                    break;
                }
            }
        }
        if (ammoToConsume.isEmpty())
        {
            res.ok = false;
            res.message = QStringLiteral("Out of ammunition!");
            showMessage(res.message);
            return res;
        }
        removeItem(ammoToConsume, 1);
    }

    if (ranged)
    {
        m_ammoInMagazine = std::max(0, m_ammoInMagazine - 1);
        m_recoilPitchOffset = std::min(8.0f, m_recoilPitchOffset + 1.8f);
        m_muzzleFlashRemaining = 0.08f;
    }

    m_attackCooldown = ranged ? 0.25f : 0.32f;

    const float yawRad = m_playerYawDeg * kDegToRad;
    const float pitchRad = m_playerPitchDeg * kDegToRad;
    const float cp = std::cos(pitchRad);
    const QVector3D lookDir = QVector3D(
        std::sin(yawRad) * cp,
        std::cos(yawRad) * cp,
        std::sin(pitchRad)).normalized();
    const QVector3D rightVec(std::cos(yawRad), -std::sin(yawRad), 0.0f);
    const QVector3D eye = playerEyePosition();
    const QVector3D muzzle = eye + rightVec * 10.0f - QVector3D(0.0f, 0.0f, 8.0f);

    if (ranged)
    {
        float bestHitDist = 2400.0f;
        int hitNpcIdx = -1;

        for (const WorldAabb& box : m_worldAabbs)
        {
            const float d = rayAabbHitDistance(eye, lookDir, box.min, box.max);
            if (d > 4.0f && d < bestHitDist)
                bestHitDist = d;
        }

        for (int i = 0; i < m_liveNpcs.size(); ++i)
        {
            const LiveNpc& npc = m_liveNpcs[i];
            if (npc.dead)
                continue;
            const QVector3D nMin = npc.position - QVector3D(32.0f, 32.0f, 0.0f);
            const QVector3D nMax = npc.position + QVector3D(32.0f, 32.0f, 174.0f);
            const float d = rayAabbHitDistance(eye, lookDir, nMin, nMax);
            if (d > 0.0f && d < bestHitDist)
            {
                bestHitDist = d;
                hitNpcIdx = i;
            }
        }

        RuntimeTracerBeam beam;
        beam.start = muzzle;
        beam.end = eye + lookDir * bestHitDist;
        beam.color = QVector3D(1.0f, 0.78f, 0.22f);
        beam.ttl = 0.16f;
        m_tracerBeams.append(beam);

        res.ok = true;
        if (hitNpcIdx >= 0)
        {
            m_hitMarkerRemaining = 0.18f;
            res.targetFormId = m_liveNpcs[hitNpcIdx].refFormId;
            res.targetEditorId = m_liveNpcs[hitNpcIdx].editorId;
            res.message = QStringLiteral("Shot %1 with %2").arg(m_liveNpcs[hitNpcIdx].name, weaponName);
            applyDamageToNpc(hitNpcIdx, damage);
        }
        else
        {
            res.message = QStringLiteral("Fired %1").arg(weaponName);
        }
        return res;
    }

    // Melee cone check
    const float meleeRange = 175.0f;
    int hitNpcIdx = -1;
    float bestDist = meleeRange;
    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        const LiveNpc& npc = m_liveNpcs[i];
        if (npc.dead)
            continue;
        const QVector3D targetPt = npc.position + QVector3D(0.0f, 0.0f, 95.0f);
        const QVector3D delta = targetPt - eye;
        const float dist = delta.length();
        const float flatDist = std::hypot(npc.position.x() - m_playerPos.x(), npc.position.y() - m_playerPos.y());
        const float eff = std::min(dist, flatDist);
        if (eff > meleeRange)
            continue;
        const float dot = dist > 1e-3f ? QVector3D::dotProduct(lookDir, delta / dist) : 1.0f;
        if (dot >= 0.40f && eff < bestDist)
        {
            bestDist = eff;
            hitNpcIdx = i;
        }
    }

    RuntimeTracerBeam slash;
    slash.start = muzzle;
    slash.end = eye + lookDir * (hitNpcIdx >= 0 ? bestDist : 110.0f);
    slash.color = QVector3D(0.95f, 0.90f, 0.65f);
    slash.ttl = 0.12f;
    m_tracerBeams.append(slash);

    res.ok = true;
    if (hitNpcIdx >= 0)
    {
        m_hitMarkerRemaining = 0.18f;
        res.targetFormId = m_liveNpcs[hitNpcIdx].refFormId;
        res.targetEditorId = m_liveNpcs[hitNpcIdx].editorId;
        res.message = QStringLiteral("Struck %1 with %2").arg(m_liveNpcs[hitNpcIdx].name, weaponName);
        applyDamageToNpc(hitNpcIdx, damage);
    }
    else
    {
        res.message = QStringLiteral("Swung %1").arg(weaponName);
    }
    return res;
}

GameRuntimeState::ActionResult GameRuntimeState::castEquippedSpell()
{
    ActionResult res;
    res.actionType = QStringLiteral("spell");
    if (!m_loaded || m_playerStats.dead)
        return res;

    SpellInfo spell;
    bool found = false;
    for (const SpellInfo& sp : m_knownSpells)
    {
        if (sp.editorId.compare(m_equippedSpellId, Qt::CaseInsensitive) == 0)
        {
            spell = sp;
            found = true;
            break;
        }
    }
    if (!found && !m_knownSpells.isEmpty())
    {
        spell = m_knownSpells.first();
        m_equippedSpellId = spell.editorId;
        found = true;
    }
    if (!found)
    {
        spell.editorId = QStringLiteral("DefaultArc");
        spell.name = QStringLiteral("Aether Spark");
        spell.magickaCost = 12.0f;
        spell.offensive = true;
        spell.magnitude = 20.0f;
    }

    if (m_playerStats.magicka < spell.magickaCost)
    {
        res.ok = false;
        res.message = QStringLiteral("Not enough Magicka for %1!").arg(spell.name);
        showMessage(res.message);
        return res;
    }

    m_playerStats.magicka -= spell.magickaCost;

    const float yawRad = m_playerYawDeg * kDegToRad;
    const float pitchRad = m_playerPitchDeg * kDegToRad;
    const float cp = std::cos(pitchRad);
    const QVector3D lookDir = QVector3D(
        std::sin(yawRad) * cp,
        std::cos(yawRad) * cp,
        std::sin(pitchRad)).normalized();
    const QVector3D rightVec(std::cos(yawRad), -std::sin(yawRad), 0.0f);
    const QVector3D eye = playerEyePosition();
    const QVector3D castOrigin = eye - rightVec * 10.0f - QVector3D(0.0f, 0.0f, 8.0f);

    if (!spell.offensive)
    {
        m_playerStats.health = std::min(m_playerStats.maxHealth, m_playerStats.health + spell.magnitude);
        RuntimeTracerBeam healBeam;
        healBeam.start = castOrigin;
        healBeam.end = eye + lookDir * 90.0f;
        healBeam.color = QVector3D(0.35f, 1.0f, 0.55f);
        healBeam.ttl = 0.22f;
        m_tracerBeams.append(healBeam);

        res.ok = true;
        res.message = QStringLiteral("Cast %1 (+%2 HP)").arg(spell.name).arg(qRound(spell.magnitude));
        showMessage(res.message);
        return res;
    }

    float bestHitDist = 2000.0f;
    int hitNpcIdx = -1;

    for (const WorldAabb& box : m_worldAabbs)
    {
        const float d = rayAabbHitDistance(eye, lookDir, box.min, box.max);
        if (d > 4.0f && d < bestHitDist)
            bestHitDist = d;
    }

    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        const LiveNpc& npc = m_liveNpcs[i];
        if (npc.dead)
            continue;
        const QVector3D nMin = npc.position - QVector3D(34.0f, 34.0f, 0.0f);
        const QVector3D nMax = npc.position + QVector3D(34.0f, 34.0f, 174.0f);
        const float d = rayAabbHitDistance(eye, lookDir, nMin, nMax);
        if (d > 0.0f && d < bestHitDist)
        {
            bestHitDist = d;
            hitNpcIdx = i;
        }
    }

    RuntimeTracerBeam bolt;
    bolt.start = castOrigin;
    bolt.end = eye + lookDir * bestHitDist;
    bolt.color = QVector3D(0.30f, 0.78f, 1.0f);
    bolt.ttl = 0.22f;
    m_tracerBeams.append(bolt);

    res.ok = true;
    if (hitNpcIdx >= 0)
    {
        res.targetFormId = m_liveNpcs[hitNpcIdx].refFormId;
        res.targetEditorId = m_liveNpcs[hitNpcIdx].editorId;
        res.message = QStringLiteral("Cast %1 on %2").arg(spell.name, m_liveNpcs[hitNpcIdx].name);
        applyDamageToNpc(hitNpcIdx, spell.magnitude);
    }
    else
    {
        res.message = QStringLiteral("Cast %1").arg(spell.name);
    }
    return res;
}

bool GameRuntimeState::equipItem(const QString& editorIdOrName)
{
    for (InventoryItem& item : m_inventory)
    {
        if (item.editorId.compare(editorIdOrName, Qt::CaseInsensitive) != 0
            && item.name.compare(editorIdOrName, Qt::CaseInsensitive) != 0)
        {
            continue;
        }
        if (item.kind == QLatin1String("WEAP"))
        {
            for (InventoryItem& other : m_inventory)
            {
                if (other.kind == QLatin1String("WEAP"))
                    other.equipped = false;
            }
            item.equipped = true;
            m_equippedWeaponId = item.editorId;
            showMessage(QStringLiteral("Equipped %1").arg(item.name));
            return true;
        }
        if (item.kind == QLatin1String("ARMO"))
        {
            for (InventoryItem& other : m_inventory)
            {
                if (other.kind == QLatin1String("ARMO"))
                    other.equipped = false;
            }
            item.equipped = true;
            m_equippedArmorId = item.editorId;
            recomputeArmorRating();
            showMessage(QStringLiteral("Equipped %1").arg(item.name));
            return true;
        }
        if (item.kind == QLatin1String("ALCH"))
        {
            return useItem(item.editorId);
        }
    }
    return false;
}

bool GameRuntimeState::useItem(const QString& editorIdOrName)
{
    for (int i = 0; i < m_inventory.size(); ++i)
    {
        const InventoryItem& item = m_inventory[i];
        if (item.editorId.compare(editorIdOrName, Qt::CaseInsensitive) != 0
            && item.name.compare(editorIdOrName, Qt::CaseInsensitive) != 0)
        {
            continue;
        }
        if (item.kind == QLatin1String("WEAP") || item.kind == QLatin1String("ARMO"))
            return equipItem(item.editorId);
        if (item.kind == QLatin1String("ALCH"))
        {
            const QString lower = (item.editorId + QLatin1Char(' ') + item.name).toLower();
            const QString displayName = item.name;
            if (lower.contains(QLatin1String("aether")) || lower.contains(QLatin1String("magicka"))
                || lower.contains(QLatin1String("mana")))
            {
                m_playerStats.magicka = std::min(m_playerStats.maxMagicka, m_playerStats.magicka + 45.0f);
                showMessage(QStringLiteral("Used %1 (+45 Magicka)").arg(displayName));
            }
            else
            {
                m_playerStats.health = std::min(m_playerStats.maxHealth, m_playerStats.health + 45.0f);
                showMessage(QStringLiteral("Used %1 (+45 Health)").arg(displayName));
            }
            removeItem(item.editorId, 1);
            return true;
        }
    }
    return false;
}

bool GameRuntimeState::selectSpell(const QString& editorIdOrName)
{
    for (const SpellInfo& sp : m_knownSpells)
    {
        if (sp.editorId.compare(editorIdOrName, Qt::CaseInsensitive) == 0
            || sp.name.compare(editorIdOrName, Qt::CaseInsensitive) == 0)
        {
            m_equippedSpellId = sp.editorId;
            showMessage(QStringLiteral("Readied spell: %1").arg(sp.name));
            return true;
        }
    }
    return false;
}

bool GameRuntimeState::selectQuickslot(int slotIndex)
{
    if (slotIndex < 1 || slotIndex > 9)
        return false;
    const int idx = slotIndex - 1;
    if (idx < m_inventory.size())
        return useItem(m_inventory[idx].editorId);
    const int spellIdx = idx - m_inventory.size();
    if (spellIdx >= 0 && spellIdx < m_knownSpells.size())
        return selectSpell(m_knownSpells[spellIdx].editorId);
    return false;
}

void GameRuntimeState::recomputeArmorRating()
{
    float total = 0.0f;
    for (const InventoryItem& item : m_inventory)
    {
        if (item.kind == QLatin1String("ARMO") && item.equipped)
            total += item.armorRating;
    }
    m_playerStats.armorRating = total;
}

bool GameRuntimeState::evaluateSingleCtda(const CtdaCondition& cond, quint32 speakerBaseFormId) const
{
    CtdaCondition::Comparison cmp = cond.comparison;
    quint32 fnId = cond.functionId;
    quint32 p1 = cond.param1;
    quint32 p2 = cond.param2;
    float cmpVal = 0.0f;

    // Detect OpenCK-packed vs retail CTDA payload layout
    const bool openCkPacked = cond.raw.isEmpty()
        || ((cond.raw.size() == 28 || cond.raw.size() == 36)
            && cond.functionId > 0
            && cond.functionId < 0x10000u
            && static_cast<quint8>(cond.raw[0]) <= 5);

    if (openCkPacked)
    {
        std::memcpy(&cmpVal, &cond.unk1, sizeof(float));
    }
    else if (cond.raw.size() >= 20)
    {
        const uchar* raw = reinterpret_cast<const uchar*>(cond.raw.constData());
        cmp = static_cast<CtdaCondition::Comparison>((raw[0] >> 5) & 0x07);
        std::memcpy(&cmpVal, raw + 4, 4);
        quint16 fn16 = 0;
        std::memcpy(&fn16, raw + 8, 2);
        fnId = fn16;
        std::memcpy(&p1, raw + 12, 4);
        std::memcpy(&p2, raw + 16, 4);
    }

    double actual = 0.0;
    switch (fnId)
    {
    case 14: // GetActorValue
    {
        QString stat = QStringLiteral("health");
        if (p1 == 25) stat = QStringLiteral("magicka");
        else if (p1 == 26) stat = QStringLiteral("stamina");
        actual = getActorValue(stat, QStringLiteral("player"));
        break;
    }
    case 46: // GetDead
    {
        const quint32 targetId = (p1 != 0) ? p1 : cond.reference;
        actual = (targetId != 0 && isActorDead(QString::number(targetId))) ? 1.0 : 0.0;
        break;
    }
    case 47: // GetItemCount
    {
        const ItemDef def = m_itemByFormId.value(p1);
        const QString itemKey = def.editorId.isEmpty() ? QString::number(p1) : def.editorId;
        actual = static_cast<double>(getItemCount(itemKey));
        break;
    }
    case 58: // GetStage
    {
        const int idx = m_questIdxByFormId.value(p1, -1);
        actual = (idx >= 0 && idx < m_quests.size()) ? static_cast<double>(m_quests[idx].currentStage) : 0.0;
        break;
    }
    case 59: // GetStageDone
    {
        const int idx = m_questIdxByFormId.value(p1, -1);
        actual = (idx >= 0 && idx < m_quests.size() && m_quests[idx].completedStages.contains(static_cast<int>(p2))) ? 1.0 : 0.0;
        break;
    }
    case 72: // GetIsID
        actual = (speakerBaseFormId != 0 && p1 == speakerBaseFormId) ? 1.0 : 0.0;
        break;
    case 74: // GetGlobalValue
    {
        if (m_data)
        {
            const auto& globs = m_data->getGlobCollection();
            for (int i = 0; i < globs.size(); ++i)
            {
                const GlobalVariable& g = globs.getRecord(i).get();
                if (g.formId == p1)
                {
                    actual = static_cast<double>(m_globals.value(g.editorId.toLower(), 0.0f));
                    break;
                }
            }
        }
        break;
    }
    default:
        return true;
    }

    const double target = static_cast<double>(cmpVal);
    constexpr double kEps = 1e-4;
    switch (cmp)
    {
    case CtdaCondition::Comparison::EqualTo:              return std::abs(actual - target) <= kEps;
    case CtdaCondition::Comparison::NotEqualTo:           return std::abs(actual - target) > kEps;
    case CtdaCondition::Comparison::GreaterThan:          return actual > target;
    case CtdaCondition::Comparison::GreaterThanOrEqualTo: return actual >= target - kEps;
    case CtdaCondition::Comparison::LessThan:             return actual < target;
    case CtdaCondition::Comparison::LessThanOrEqualTo:    return actual <= target + kEps;
    }
    return false;
}

bool GameRuntimeState::evaluateCtdaConditions(const QVector<CtdaCondition>& conditions, quint32 speakerBaseFormId) const
{
    if (conditions.isEmpty())
        return true;

    bool overall = true;
    bool inOrGroup = false;
    bool orAccum = false;

    for (const CtdaCondition& c : conditions)
    {
        const bool res = evaluateSingleCtda(c, speakerBaseFormId);
        bool isOr = c.useOr();
        if (!c.raw.isEmpty() && c.raw.size() != 28 && c.raw.size() != 36)
        {
            const quint8 opByte = static_cast<quint8>(c.raw[0]);
            isOr = (opByte & 0x01) != 0;
        }

        if (isOr)
        {
            if (!inOrGroup)
            {
                inOrGroup = true;
                orAccum = res;
            }
            else
            {
                orAccum = orAccum || res;
            }
        }
        else
        {
            if (inOrGroup)
            {
                orAccum = orAccum || res;
                overall = overall && orAccum;
                inOrGroup = false;
                orAccum = false;
            }
            else
            {
                overall = overall && res;
            }
        }
    }
    if (inOrGroup)
        overall = overall && orAccum;

    return overall;
}

void GameRuntimeState::registerScriptRecord(const QString& editorId, const QString& source)
{
    ScriptRuntime rt;
    rt.editorId = editorId;
    rt.source = source;
    if (isPapyrusSource(source))
    {
        rt.isPapyrus = true;
        rt.papyrusScript = Papyrus::VM::compileSource(source);
        rt.papyrusOk = rt.papyrusScript.isValid();
        const QString label = papyrusScriptKey(rt.editorId, rt.papyrusScript.scriptName, m_scripts.size());
        recordPapyrusDiagnostics(label, rt.papyrusScript.diagnostics, true);
    }
    else
    {
        rt.unit = ObScript::VM::compileSource(source, false);
        rt.locals = rt.unit.defaultLocals;
    }
    m_scripts.append(std::move(rt));
}

void GameRuntimeState::recordPapyrusDiagnostics(const QString& scriptLabel,
                                                const QVector<Papyrus::Diagnostic>& diags,
                                                bool isCompile)
{
    for (const Papyrus::Diagnostic& d : diags)
    {
        const QString sev = d.severity.isEmpty() ? QStringLiteral("error") : d.severity;
        const QString formatted = (d.line > 0)
            ? QStringLiteral("[Papyrus %1] %2:%3: %4").arg(sev, scriptLabel).arg(d.line).arg(d.message)
            : QStringLiteral("[Papyrus %1] %2: %3").arg(sev, scriptLabel, d.message);

        if (isCompile || !m_seenRuntimeDiagnostics.contains(formatted))
        {
            if (m_scriptDiagnostics.size() < 128 && !m_scriptDiagnostics.contains(formatted))
                m_scriptDiagnostics.append(formatted);
            if (!isCompile)
                m_seenRuntimeDiagnostics.insert(formatted);
            showMessage(formatted);
        }
    }
}

bool GameRuntimeState::runPapyrusEvent(ScriptRuntime& script,
                                       const QString& eventName,
                                       const QString& instanceKey,
                                       const QString& selfRefId,
                                       const QString& selfEditorId,
                                       const QVector<ObScript::Value>& args)
{
    if (!script.isPapyrus || !script.papyrusOk)
        return false;

    const QString key = instanceKey.isEmpty() ? QStringLiteral("default") : instanceKey;
    const QString label = script.editorId.isEmpty()
        ? (script.papyrusScript.scriptName.isEmpty() ? QStringLiteral("PapyrusScript") : script.papyrusScript.scriptName)
        : script.editorId;

    Papyrus::VM::InstanceState& inst = script.papyrusInstances[key];
    ObScript::ExecutionContext ctx;
    ctx.selfRefId = selfRefId;
    ctx.selfEditorId = selfEditorId.isEmpty() ? label : selfEditorId;
    ctx.maxInstructions = kScriptWatchdogInstructions;

    if (!inst.initialized)
    {
        if (script.papyrusScript.events.contains(QStringLiteral("oninit")))
        {
            ctx.activeBlock = QStringLiteral("OnInit");
            QVector<Papyrus::Diagnostic> initDiags;
            const bool initOk = m_papyrusVm.executeEvent(
                script.papyrusScript, QStringLiteral("OnInit"), {}, *this, ctx, inst, &initDiags);
            recordPapyrusDiagnostics(label, initDiags, false);
            inst.initialized = true;
            if (eventName.compare(QLatin1String("OnInit"), Qt::CaseInsensitive) == 0)
                return initOk;
        }
        else
        {
            inst.initialized = true;
            if (eventName.compare(QLatin1String("OnInit"), Qt::CaseInsensitive) == 0)
                return false;
        }
    }
    else if (eventName.compare(QLatin1String("OnInit"), Qt::CaseInsensitive) == 0)
    {
        return false;
    }

    if (!script.papyrusScript.events.contains(eventName.toLower()))
        return false;

    ctx.activeBlock = eventName;
    QVector<Papyrus::Diagnostic> runDiags;
    const bool ok = m_papyrusVm.executeEvent(
        script.papyrusScript, eventName, args, *this, ctx, inst, &runDiags);
    recordPapyrusDiagnostics(label, runDiags, false);
    return ok;
}

void GameRuntimeState::executeFragment(const QString& cacheKey,
                                       const QString& source,
                                       const QString& selfRefId,
                                       const QString& selfEditorId)
{
    if (source.trimmed().isEmpty())
        return;

    if (isPapyrusSource(source))
    {
        auto it = m_papyrusFragments.find(cacheKey);
        if (it == m_papyrusFragments.end() || it.value().source != source)
        {
            PapyrusFragmentCacheEntry entry;
            entry.source = source;
            entry.script = Papyrus::VM::compileSource(source);
            entry.ok = entry.script.isValid();
            recordPapyrusDiagnostics(cacheKey, entry.script.diagnostics, true);
            it = m_papyrusFragments.insert(cacheKey, std::move(entry));
        }
        if (!it.value().ok)
            return;

        const QString stateKey = selfRefId.isEmpty()
            ? cacheKey
            : (cacheKey + QLatin1Char(':') + selfRefId);
        Papyrus::VM::InstanceState& inst = m_papyrusFragmentStates[stateKey];

        ObScript::ExecutionContext ctx;
        ctx.selfRefId = selfRefId;
        ctx.selfEditorId = selfEditorId;
        ctx.maxInstructions = kScriptWatchdogInstructions;

        if (!inst.initialized)
        {
            if (it.value().script.events.contains(QStringLiteral("oninit")))
            {
                ctx.activeBlock = QStringLiteral("OnInit");
                QVector<Papyrus::Diagnostic> initDiags;
                m_papyrusVm.executeEvent(
                    it.value().script, QStringLiteral("OnInit"), {}, *this, ctx, inst, &initDiags);
                recordPapyrusDiagnostics(cacheKey, initDiags, false);
            }
            inst.initialized = true;
        }

        const QStringList candidateEvents = {
            QStringLiteral("OnActivate"),
            QStringLiteral("OnUpdate"),
            QStringLiteral("OnDeath")
        };
        const QVector<ObScript::Value> eventArgs{ ObScript::Value::fromString(QStringLiteral("player")) };
        for (const QString& ev : candidateEvents)
        {
            if (it.value().script.events.contains(ev.toLower()))
            {
                ctx.activeBlock = ev;
                QVector<Papyrus::Diagnostic> runDiags;
                m_papyrusVm.executeEvent(
                    it.value().script, ev, eventArgs, *this, ctx, inst, &runDiags);
                recordPapyrusDiagnostics(cacheKey, runDiags, false);
                break;
            }
        }
        return;
    }

    ObScript::ExecutionContext ctx;
    ctx.selfRefId = selfRefId;
    ctx.selfEditorId = selfEditorId;
    ctx.activeBlock = QStringLiteral("Fragment");
    ctx.maxInstructions = kScriptWatchdogInstructions;
    m_vm.executeSource(cacheKey, source, /*isFragment=*/true, *this, ctx, &m_fragmentLocals);
}

QVector<GameRuntimeState::DialogueTopicView> GameRuntimeState::availableDialogueTopics() const
{
    QVector<DialogueTopicView> topics;
    if (!m_data || !isInDialogue())
        return topics;

    const LiveNpc& speaker = m_liveNpcs[m_dialogueNpcIndex];

    if (m_gameFormat == GameFormat::Game::Morrowind)
    {
        auto* dials = m_data->tes3CollectionFor(NAME('DIAL'));
        auto* infos = m_data->tes3CollectionFor(NAME('INFO'));
        if (!dials || !infos)
            return topics;

        // Walk pluginOrder if present to associate DIAL -> INFOs; fallback 1:1
        QHash<quint32, QVector<const Tes3Record*>> dialInfos;
        quint32 currentDialId = 0;
        for (const Data::PluginRecordRef& ref : m_data->pluginOrder())
        {
            if (ref.type == NAME('DIAL'))
            {
                currentDialId = ref.formId;
            }
            else if (ref.type == NAME('INFO') && currentDialId != 0)
            {
                for (int i = 0; i < infos->size(); ++i)
                {
                    if (infos->getFormId(i) == ref.formId)
                    {
                        dialInfos[currentDialId].append(&infos->getRecord(i).get());
                        break;
                    }
                }
            }
        }

        for (int i = 0; i < dials->size(); ++i)
        {
            const Tes3Record& d = dials->getRecord(i).get();
            const QVector<const Tes3Record*> list = dialInfos.value(d.formId);
            const Tes3Record* chosen = !list.isEmpty() ? list.first() : (i < infos->size() ? &infos->getRecord(i).get() : nullptr);
            if (!chosen)
                continue;
            DialogueTopicView tv;
            tv.index = topics.size();
            tv.dialFormId = d.formId;
            tv.infoFormId = chosen->formId;
            tv.dialEditorId = d.editorId;
            tv.topicText = d.editorId;
            topics.append(tv);
        }
        return topics;
    }

    const auto& dials = m_data->getDialCollection();
    const auto& infos = m_data->getInfoCollection();
    for (int i = 0; i < dials.size(); ++i)
    {
        if (dials.getRecord(i).isDeleted())
            continue;
        const DialRecord& dial = dials.getRecord(i).get();
        const QVector<quint32> infoIds = m_data->infosUnderDial(dial.formId);
        for (quint32 infoFid : infoIds)
        {
            const InfoRecord* foundInfo = nullptr;
            for (int k = 0; k < infos.size(); ++k)
            {
                if (!infos.getRecord(k).isDeleted() && infos.getRecord(k).get().formId == infoFid)
                {
                    foundInfo = &infos.getRecord(k).get();
                    break;
                }
            }
            if (!foundInfo)
                continue;
            if (foundInfo->targetId != 0 && foundInfo->targetId != speaker.baseFormId)
                continue;
            if (!evaluateCtdaConditions(foundInfo->conditions, speaker.baseFormId))
                continue;

            DialogueTopicView tv;
            tv.index = topics.size();
            tv.dialFormId = dial.formId;
            tv.infoFormId = foundInfo->formId;
            tv.dialEditorId = dial.editorId;
            tv.topicText = dial.topicName.isEmpty() ? dial.editorId : dial.topicName;
            topics.append(tv);
            break;
        }
    }
    return topics;
}

GameRuntimeState::DialogueResponseView GameRuntimeState::selectDialogueTopic(int index)
{
    DialogueResponseView res;
    if (!isInDialogue())
        return res;

    const QVector<DialogueTopicView> topics = availableDialogueTopics();
    if (index < 0 || index >= topics.size())
        return res;

    const DialogueTopicView& tv = topics[index];
    const LiveNpc speakerCopy = m_liveNpcs[m_dialogueNpcIndex];

    res.dialFormId = tv.dialFormId;
    res.infoFormId = tv.infoFormId;
    res.speakerName = speakerCopy.name;
    res.topicText = tv.topicText;

    if (m_gameFormat == GameFormat::Game::Morrowind)
    {
        auto* infos = m_data->tes3CollectionFor(NAME('INFO'));
        if (infos)
        {
            for (int i = 0; i < infos->size(); ++i)
            {
                const Tes3Record& rec = infos->getRecord(i).get();
                if (rec.formId == tv.infoFormId)
                {
                    res.responseText = firstSubString(rec.rawSubRecords, NAME('NAME'));
                    const QString frag = firstSubString(rec.rawSubRecords, NAME('BNAM'));
                    res.ok = true;
                    m_lastDialogueResponseText = res.responseText;
                    if (!frag.isEmpty())
                    {
                        executeFragment(QStringLiteral("tes3_info_%1").arg(rec.formId),
                                        frag,
                                        QString::number(speakerCopy.refFormId),
                                        speakerCopy.editorId);
                    }
                    break;
                }
            }
        }
        return res;
    }

    const auto& infos = m_data->getInfoCollection();
    for (int i = 0; i < infos.size(); ++i)
    {
        if (infos.getRecord(i).isDeleted())
            continue;
        const InfoRecord& info = infos.getRecord(i).get();
        if (info.formId == tv.infoFormId)
        {
            res.ok = true;
            res.responseText = info.responseText;
            res.voiceFile = info.voiceFile;
            m_lastDialogueResponseText = info.responseText;
            if (!info.voiceFile.isEmpty())
                playSound(info.voiceFile);
            if (!info.scriptFragment.isEmpty())
            {
                executeFragment(QStringLiteral("info_%1").arg(info.formId),
                                info.scriptFragment,
                                QString::number(speakerCopy.refFormId),
                                speakerCopy.editorId);
            }
            break;
        }
    }
    return res;
}

void GameRuntimeState::closeDialogue()
{
    m_dialogueNpcIndex = -1;
}

QString GameRuntimeState::activeDialogueSpeakerName() const
{
    return isInDialogue() ? m_liveNpcs[m_dialogueNpcIndex].name : QString();
}

QString GameRuntimeState::activeDialogueSpeakerId() const
{
    return isInDialogue() ? m_liveNpcs[m_dialogueNpcIndex].editorId : QString();
}

QVector<GameRuntimeState::QuestView> GameRuntimeState::quests() const
{
    QVector<QuestView> out;
    out.reserve(m_quests.size());
    for (const QuestState& qs : m_quests)
    {
        QuestView v;
        v.formId = qs.formId;
        v.editorId = qs.editorId;
        v.name = qs.name;
        v.description = qs.description;
        v.currentStage = qs.currentStage;
        v.completed = qs.completed;
        for (int s : qs.completedStages)
            v.completedStages.append(s);
        std::sort(v.completedStages.begin(), v.completedStages.end());

        // Pick objective text matching current stage
        for (int i = 0; i < qs.stageIds.size(); ++i)
        {
            if (static_cast<int>(qs.stageIds[i]) == qs.currentStage
                && i < qs.stageDescriptions.size())
            {
                v.objectiveText = qs.stageDescriptions[i];
                break;
            }
        }
        if (v.objectiveText.isEmpty())
            v.objectiveText = qs.description;
        out.append(v);
    }
    return out;
}

GameRuntimeState::QuestView GameRuntimeState::activeQuest() const
{
    const QVector<QuestView> all = quests();
    for (const QuestView& q : all)
    {
        if (!q.completed && q.currentStage > 0)
            return q;
    }
    return all.isEmpty() ? QuestView{} : all.first();
}

QVector<GameRuntimeState::AudioCue> GameRuntimeState::takePendingAudioCues()
{
    QVector<AudioCue> out = m_pendingAudioCues;
    m_pendingAudioCues.clear();
    return out;
}

// ─── ObScript::ScriptHostInterface ───────────────────────────────────────────

ObScript::Value GameRuntimeState::getGlobal(const QString& name) const
{
    const QString key = name.trimmed().toLower();
    if (!m_globals.contains(key))
        return ObScript::Value::fromFloat(0.0);
    return ObScript::Value::fromFloat(static_cast<double>(m_globals.value(key)));
}

void GameRuntimeState::setGlobal(const QString& name, const ObScript::Value& value)
{
    const QString key = name.trimmed().toLower();
    if (!key.isEmpty())
        m_globals.insert(key, static_cast<float>(value.asFloat()));
}

void GameRuntimeState::setQuestStage(const QString& questId, int stage)
{
    const QString key = questId.trimmed().toLower();
    int idx = m_questIdxByEditorId.value(key, -1);
    if (idx < 0)
    {
        bool ok = false;
        const quint32 fid = key.toUInt(&ok, 0);
        if (ok)
            idx = m_questIdxByFormId.value(fid, -1);
    }
    if (idx < 0)
    {
        // Create synthetic quest tracker for TES3 or script-only quests
        QuestState qs;
        qs.editorId = questId.trimmed();
        qs.name = qs.editorId;
        idx = m_quests.size();
        m_quests.append(qs);
        m_questIdxByEditorId.insert(key, idx);
    }

    QuestState& qs = m_quests[idx];
    qs.currentStage = stage;
    qs.completedStages.insert(stage);
    for (int i = 0; i < qs.stageIds.size(); ++i)
    {
        if (static_cast<int>(qs.stageIds[i]) == stage
            && i < qs.stageFlags.size()
            && (qs.stageFlags[i] & 0x01) != 0)
        {
            qs.completed = true;
        }
    }
}

int GameRuntimeState::getQuestStage(const QString& questId) const
{
    const QString key = questId.trimmed().toLower();
    int idx = m_questIdxByEditorId.value(key, -1);
    if (idx < 0)
    {
        bool ok = false;
        const quint32 fid = key.toUInt(&ok, 0);
        if (ok)
            idx = m_questIdxByFormId.value(fid, -1);
    }
    return (idx >= 0 && idx < m_quests.size()) ? m_quests[idx].currentStage : 0;
}

bool GameRuntimeState::isQuestRunning(const QString& questId) const
{
    const QString key = questId.trimmed().toLower();
    const int idx = m_questIdxByEditorId.value(key, -1);
    return idx >= 0 && idx < m_quests.size() && !m_quests[idx].completed;
}

bool GameRuntimeState::getStageDone(const QString& questId, int stage) const
{
    const QString key = questId.trimmed().toLower();
    int idx = m_questIdxByEditorId.value(key, -1);
    if (idx < 0)
    {
        bool ok = false;
        const quint32 fid = key.toUInt(&ok, 0);
        if (ok)
            idx = m_questIdxByFormId.value(fid, -1);
    }
    return (idx >= 0 && idx < m_quests.size()) && m_quests[idx].completedStages.contains(stage);
}

const GameRuntimeState::ItemDef* GameRuntimeState::findItemDef(const QString& idOrName, quint32 formId) const
{
    if (formId != 0)
    {
        const auto it = m_itemByFormId.constFind(formId);
        if (it != m_itemByFormId.constEnd())
            return &it.value();
    }
    const QString key = idOrName.trimmed().toLower();
    {
        const auto it = m_tes3ItemByEditorId.constFind(key);
        if (it != m_tes3ItemByEditorId.constEnd())
            return &it.value();
    }
    {
        const auto idIt = m_itemIdByEditorId.constFind(key);
        if (idIt != m_itemIdByEditorId.constEnd())
        {
            const auto it = m_itemByFormId.constFind(idIt.value());
            if (it != m_itemByFormId.constEnd())
                return &it.value();
        }
    }
    bool ok = false;
    const quint32 parsedFid = key.toUInt(&ok, 0);
    if (ok)
    {
        const auto it = m_itemByFormId.constFind(parsedFid);
        if (it != m_itemByFormId.constEnd())
            return &it.value();
    }
    return nullptr;
}

void GameRuntimeState::addItem(const QString& itemId, int count, const QString& targetRef)
{
    Q_UNUSED(targetRef);
    if (count <= 0)
        return;

    const ItemDef* def = findItemDef(itemId);
    const QString resolvedEditorId = def ? def->editorId : itemId.trimmed();

    for (InventoryItem& item : m_inventory)
    {
        if (item.editorId.compare(resolvedEditorId, Qt::CaseInsensitive) == 0)
        {
            item.count += count;
            return;
        }
    }

    InventoryItem entry;
    if (def)
    {
        entry.formId = def->formId;
        entry.editorId = def->editorId;
        entry.name = def->name;
        entry.kind = def->kind;
        entry.modelPath = def->modelPath;
        entry.damage = def->damage;
        entry.armorRating = def->armorRating;
        entry.weight = def->weight;
        entry.value = def->value;
        entry.ranged = def->ranged;
        entry.ammoFormId = def->ammoFormId;
        entry.ammoEditorId = def->ammoEditorId;
    }
    else
    {
        entry.editorId = resolvedEditorId;
        entry.name = resolvedEditorId;
        entry.kind = QStringLiteral("MISC");
    }
    entry.count = count;
    m_inventory.append(entry);

    if (entry.kind == QLatin1String("WEAP") && m_equippedWeaponId.isEmpty())
        equipItem(entry.editorId);
    else if (entry.kind == QLatin1String("ARMO") && m_equippedArmorId.isEmpty())
        equipItem(entry.editorId);
}

void GameRuntimeState::removeItem(const QString& itemId, int count, const QString& targetRef)
{
    Q_UNUSED(targetRef);
    if (count <= 0)
        return;
    for (int i = 0; i < m_inventory.size(); ++i)
    {
        InventoryItem& item = m_inventory[i];
        if (item.editorId.compare(itemId.trimmed(), Qt::CaseInsensitive) == 0
            || item.name.compare(itemId.trimmed(), Qt::CaseInsensitive) == 0)
        {
            item.count -= count;
            if (item.count <= 0)
            {
                if (item.editorId.compare(m_equippedWeaponId, Qt::CaseInsensitive) == 0)
                    m_equippedWeaponId.clear();
                if (item.editorId.compare(m_equippedArmorId, Qt::CaseInsensitive) == 0)
                {
                    m_equippedArmorId.clear();
                    recomputeArmorRating();
                }
                m_inventory.removeAt(i);
            }
            return;
        }
    }
}

int GameRuntimeState::getItemCount(const QString& itemId, const QString& targetRef) const
{
    Q_UNUSED(targetRef);
    const QString key = itemId.trimmed();
    for (const InventoryItem& item : m_inventory)
    {
        if (item.editorId.compare(key, Qt::CaseInsensitive) == 0
            || item.name.compare(key, Qt::CaseInsensitive) == 0
            || (item.formId != 0 && QString::number(item.formId) == key))
        {
            return item.count;
        }
    }
    return 0;
}

int GameRuntimeState::findLiveNpcIndexByTarget(const QString& targetRef) const
{
    const QString key = targetRef.trimmed();
    if (key.isEmpty())
        return -1;
    bool numOk = false;
    const quint32 numId = key.toUInt(&numOk, 0);

    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        const LiveNpc& npc = m_liveNpcs[i];
        if (npc.editorId.compare(key, Qt::CaseInsensitive) == 0
            || npc.refEditorId.compare(key, Qt::CaseInsensitive) == 0
            || npc.name.compare(key, Qt::CaseInsensitive) == 0
            || (numOk && numId != 0 && (npc.refFormId == numId || npc.baseFormId == numId)))
        {
            return i;
        }
    }
    return -1;
}

int GameRuntimeState::findRefIndexByTarget(const QString& targetRef) const
{
    const QString key = targetRef.trimmed();
    if (key.isEmpty())
        return -1;
    bool numOk = false;
    const quint32 numId = key.toUInt(&numOk, 0);

    for (int i = 0; i < m_cellRefs.size(); ++i)
    {
        const CellWorldRef& r = m_cellRefs[i];
        if (r.editorId.compare(key, Qt::CaseInsensitive) == 0
            || r.baseEditorId.compare(key, Qt::CaseInsensitive) == 0
            || (numOk && numId != 0 && (r.formId == numId || r.baseFormId == numId)))
        {
            return i;
        }
    }
    return -1;
}

double GameRuntimeState::getActorValue(const QString& stat, const QString& targetRef) const
{
    const QString s = stat.trimmed().toLower();
    const QString t = targetRef.trimmed().toLower();
    if (t.isEmpty() || t == QLatin1String("player") || t == QLatin1String("playerref"))
    {
        if (s == QLatin1String("health")) return m_playerStats.health;
        if (s == QLatin1String("magicka")) return m_playerStats.magicka;
        if (s == QLatin1String("stamina") || s == QLatin1String("fatigue")) return m_playerStats.stamina;
        return 0.0;
    }
    const int idx = findLiveNpcIndexByTarget(targetRef);
    if (idx >= 0 && s == QLatin1String("health"))
        return m_liveNpcs[idx].health;
    return 0.0;
}

void GameRuntimeState::setActorValue(const QString& stat, double value, const QString& targetRef)
{
    const QString s = stat.trimmed().toLower();
    const QString t = targetRef.trimmed().toLower();
    if (t.isEmpty() || t == QLatin1String("player") || t == QLatin1String("playerref"))
    {
        if (s == QLatin1String("health"))
        {
            m_playerStats.health = qBound(0.0f, static_cast<float>(value), m_playerStats.maxHealth);
            m_playerStats.dead = (m_playerStats.health <= 0.0f);
        }
        else if (s == QLatin1String("magicka"))
        {
            m_playerStats.magicka = qBound(0.0f, static_cast<float>(value), m_playerStats.maxMagicka);
        }
        else if (s == QLatin1String("stamina") || s == QLatin1String("fatigue"))
        {
            m_playerStats.stamina = qBound(0.0f, static_cast<float>(value), m_playerStats.maxStamina);
        }
        return;
    }
    const int idx = findLiveNpcIndexByTarget(targetRef);
    if (idx >= 0 && s == QLatin1String("health"))
    {
        m_liveNpcs[idx].health = qBound(0.0f, static_cast<float>(value), m_liveNpcs[idx].maxHealth);
        if (m_liveNpcs[idx].health <= 0.0f)
            killActor(targetRef);
    }
}

void GameRuntimeState::modActorValue(const QString& stat, double delta, const QString& targetRef)
{
    setActorValue(stat, getActorValue(stat, targetRef) + delta, targetRef);
}

bool GameRuntimeState::isActorDead(const QString& targetRef) const
{
    const QString t = targetRef.trimmed().toLower();
    if (t == QLatin1String("player") || t == QLatin1String("playerref"))
        return m_playerStats.dead;

    const int idx = findLiveNpcIndexByTarget(targetRef);
    if (idx >= 0)
        return m_liveNpcs[idx].dead;

    // Check persisted NPC states from other cells too (e.g. player killed boss and left cell)
    for (auto it = m_npcStateByRefFormId.constBegin(); it != m_npcStateByRefFormId.constEnd(); ++it)
    {
        if (!it.value().dead)
            continue;
        const quint32 refFid = it.key();
        if (QString::number(refFid) == targetRef.trimmed())
            return true;
        if (!it.value().editorId.isEmpty() && it.value().editorId.compare(t, Qt::CaseInsensitive) == 0)
            return true;
        if (!it.value().refEditorId.isEmpty() && it.value().refEditorId.compare(t, Qt::CaseInsensitive) == 0)
            return true;
        if (m_data)
        {
            const auto& refrs = m_data->getRefrCollection();
            for (int r = 0; r < refrs.size(); ++r)
            {
                const RefrRecord& rr = refrs.getRecord(r).get();
                if (rr.formId == refFid)
                {
                    if (rr.editorId.compare(t, Qt::CaseInsensitive) == 0)
                        return true;
                    const NpcDef n = m_npcByFormId.value(rr.baseId);
                    if (n.editorId.compare(t, Qt::CaseInsensitive) == 0)
                        return true;
                }
            }
        }
    }
    return false;
}

void GameRuntimeState::killActor(const QString& targetRef)
{
    const QString t = targetRef.trimmed().toLower();
    if (t == QLatin1String("player") || t == QLatin1String("playerref"))
    {
        m_playerStats.health = 0.0f;
        m_playerStats.dead = true;
        return;
    }
    const int idx = findLiveNpcIndexByTarget(targetRef);
    if (idx >= 0)
        applyDamageToNpc(idx, m_liveNpcs[idx].health + 1.0f);
}

void GameRuntimeState::resurrectActor(const QString& targetRef)
{
    const QString t = targetRef.trimmed().toLower();
    if (t == QLatin1String("player") || t == QLatin1String("playerref"))
    {
        m_playerStats.health = m_playerStats.maxHealth;
        m_playerStats.dead = false;
        return;
    }
    const int idx = findLiveNpcIndexByTarget(targetRef);
    if (idx >= 0)
    {
        LiveNpc& npc = m_liveNpcs[idx];
        npc.dead = false;
        npc.health = npc.maxHealth;
        npc.rotation.setX(0.0f);
        npc.rotation.setY(0.0f);
        npc.animSpeed = 0.0f;
        npc.attackAnimTimer = 0.0f;
        npc.deathAnimProgress = 0.0f;
        m_npcStateByRefFormId.remove(npc.refFormId);
        for (CellWorldRef& cr : m_cellRefs)
        {
            if (cr.formId == npc.refFormId)
            {
                cr.rotation = npc.rotation;
                break;
            }
        }
        emit refTransformChanged(npc.refFormId, npc.position, npc.rotation);
    }
}

void GameRuntimeState::moveToCell(const QString& cellId, double x, double y, double z)
{
    const QVector3D pos(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
    enterCell(cellId, &pos, nullptr);
}

double GameRuntimeState::getDistance(const QString& refA, const QString& refB) const
{
    auto posOf = [&](const QString& r) -> QVector3D {
        const QString lower = r.trimmed().toLower();
        if (lower.isEmpty() || lower == QLatin1String("player") || lower == QLatin1String("playerref"))
            return m_playerPos;
        const int nIdx = findLiveNpcIndexByTarget(r);
        if (nIdx >= 0)
            return m_liveNpcs[nIdx].position;
        const int rIdx = findRefIndexByTarget(r);
        if (rIdx >= 0)
            return m_cellRefs[rIdx].position;
        return m_playerPos;
    };
    return static_cast<double>((posOf(refA) - posOf(refB)).length());
}

void GameRuntimeState::enableRef(const QString& refId)
{
    const int idx = findRefIndexByTarget(refId);
    if (idx >= 0)
    {
        m_cellRefs[idx].visible = true;
        m_disabledRefs.remove(m_cellRefs[idx].formId);
        emit refVisibilityChanged(m_cellRefs[idx].formId, true);
    }
}

void GameRuntimeState::disableRef(const QString& refId)
{
    const int idx = findRefIndexByTarget(refId);
    if (idx >= 0)
    {
        m_cellRefs[idx].visible = false;
        m_disabledRefs.insert(m_cellRefs[idx].formId);
        emit refVisibilityChanged(m_cellRefs[idx].formId, false);
    }
}

void GameRuntimeState::activateRef(const QString& refId)
{
    const int idx = findRefIndexByTarget(refId);
    if (idx >= 0)
    {
        const CellWorldRef& ref = m_cellRefs[idx];
        if (ref.isDoor && !ref.doorDestCell.isEmpty())
        {
            float yaw = ref.doorDestRot.z() * kRadToDeg;
            enterCell(ref.doorDestCell, &ref.doorDestPos, &yaw);
        }
    }
}

void GameRuntimeState::unlockRef(const QString& refId)
{
    const int idx = findRefIndexByTarget(refId);
    if (idx >= 0)
    {
        m_cellRefs[idx].locked = false;
        m_unlockedRefs.insert(m_cellRefs[idx].formId);
    }
}

void GameRuntimeState::showMessage(const QString& text)
{
    if (text.trimmed().isEmpty())
        return;
    m_notifications.append({ text, 4.5f });
    if (m_notifications.size() > 8)
        m_notifications.removeFirst();
    emit notificationAdded(text);
}

void GameRuntimeState::playSound(const QString& soundId)
{
    const QString key = soundId.trimmed();
    if (key.isEmpty())
        return;
    QString rel = m_soundFiles.value(key.toLower(), key);
    if (!rel.endsWith(QLatin1String(".wav"), Qt::CaseInsensitive) && !rel.contains(QLatin1Char('.')))
        rel += QStringLiteral(".wav");
    const QString resolved = resolveAssetPath(rel);
    m_pendingAudioCues.append({ key, resolved });
    emit audioCueQueued(key);
}

void GameRuntimeState::startDialogue(const QString& npcOrRefId)
{
    const int idx = findLiveNpcIndexByTarget(npcOrRefId);
    if (idx >= 0 && !m_liveNpcs[idx].dead)
    {
        m_dialogueNpcIndex = idx;
        m_lastDialogueResponseText.clear();
    }
}

void GameRuntimeState::castSpell(const QString& spellId, const QString& targetRef)
{
    Q_UNUSED(targetRef);
    if (selectSpell(spellId))
        castEquippedSpell();
}

void GameRuntimeState::spawnActor(const QString& npcId, double x, double y, double z)
{
    const QString key = npcId.trimmed().toLower();
    NpcDef def;
    bool found = false;
    if (m_tes3NpcByEditorId.contains(key))
    {
        def = m_tes3NpcByEditorId[key];
        found = true;
    }
    else
    {
        for (const NpcDef& n : m_npcByFormId)
        {
            if (n.editorId.compare(npcId.trimmed(), Qt::CaseInsensitive) == 0)
            {
                def = n;
                found = true;
                break;
            }
        }
    }
    if (!found)
        return;

    const quint32 synthRefId = 0x90000000u + static_cast<quint32>(m_cellRefs.size() + 1);
    const QVector3D pos(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));

    CellWorldRef ref;
    ref.formId = synthRefId;
    ref.baseFormId = def.formId;
    ref.baseEditorId = def.editorId;
    ref.displayName = def.name;
    ref.recordType = QStringLiteral("NPC_");
    ref.modelPath = def.modelPath;
    ref.position = pos;
    ref.isNpc = true;
    m_cellRefs.append(ref);

    LiveNpc npc;
    npc.refFormId = synthRefId;
    npc.baseFormId = def.formId;
    npc.editorId = def.editorId;
    npc.name = def.name;
    npc.modelPath = def.modelPath;
    npc.position = pos;
    npc.health = def.health;
    npc.maxHealth = def.health;
    npc.hostile = def.hostile;
    npc.damage = def.damage;
    npc.homePos = pos;
    npc.wanderTarget = pos;
    npc.animPhase = float(npc.refFormId % 100u) * 0.0628f;
    npc.ranged = (m_genreMode == QLatin1String("shooter"));
    m_liveNpcs.append(npc);
}

void GameRuntimeState::triggerExplosion(double x, double y, double z, double radius, double damage)
{
    const QVector3D center(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
    for (int i = 0; i < m_liveNpcs.size(); ++i)
    {
        if (!m_liveNpcs[i].dead && (m_liveNpcs[i].position - center).length() <= radius)
            applyDamageToNpc(i, static_cast<float>(damage));
    }
    if (!m_playerStats.dead && (m_playerPos - center).length() <= radius)
    {
        m_playerStats.health = std::max(0.0f, m_playerStats.health - static_cast<float>(damage));
        if (m_playerStats.health <= 0.0f)
            m_playerStats.dead = true;
    }
}

// ─── JSON Save / Load ────────────────────────────────────────────────────────

bool GameRuntimeState::saveToJson(const QString& filePath, QString* errorOut) const
{
    if (!m_loaded)
    {
        if (errorOut)
            *errorOut = QStringLiteral("Cannot save before a game plugin is loaded.");
        return false;
    }

    const QFileInfo fi(filePath);
    if (!QDir().mkpath(fi.absolutePath()))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to create save directory '%1'.").arg(fi.absolutePath());
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("formatVersion"), 1);
    root.insert(QStringLiteral("gameTitle"), m_gameTitle);
    root.insert(QStringLiteral("genreMode"), m_genreMode);
    root.insert(QStringLiteral("pluginPath"), m_pluginPath);
    root.insert(QStringLiteral("currentCellEditorId"), m_currentCellEditorId);
    root.insert(QStringLiteral("currentCellFormId"), static_cast<qint64>(m_currentCellFormId));

    root.insert(QStringLiteral("playerPos"), QJsonArray{ m_playerPos.x(), m_playerPos.y(), m_playerPos.z() });
    root.insert(QStringLiteral("playerYaw"), m_playerYawDeg);
    root.insert(QStringLiteral("playerPitch"), m_playerPitchDeg);
    root.insert(QStringLiteral("playerVelZ"), m_playerVelZ);

    QJsonObject statsObj;
    statsObj.insert(QStringLiteral("health"), m_playerStats.health);
    statsObj.insert(QStringLiteral("maxHealth"), m_playerStats.maxHealth);
    statsObj.insert(QStringLiteral("magicka"), m_playerStats.magicka);
    statsObj.insert(QStringLiteral("maxMagicka"), m_playerStats.maxMagicka);
    statsObj.insert(QStringLiteral("stamina"), m_playerStats.stamina);
    statsObj.insert(QStringLiteral("maxStamina"), m_playerStats.maxStamina);
    statsObj.insert(QStringLiteral("level"), m_playerStats.level);
    statsObj.insert(QStringLiteral("xp"), m_playerStats.xp);
    statsObj.insert(QStringLiteral("xpToNextLevel"), m_playerStats.xpToNextLevel);
    statsObj.insert(QStringLiteral("armorRating"), m_playerStats.armorRating);
    statsObj.insert(QStringLiteral("dead"), m_playerStats.dead);
    root.insert(QStringLiteral("playerStats"), statsObj);

    QJsonArray invArr;
    for (const InventoryItem& item : m_inventory)
    {
        QJsonObject io;
        io.insert(QStringLiteral("formId"), static_cast<qint64>(item.formId));
        io.insert(QStringLiteral("editorId"), item.editorId);
        io.insert(QStringLiteral("name"), item.name);
        io.insert(QStringLiteral("kind"), item.kind);
        io.insert(QStringLiteral("modelPath"), item.modelPath);
        io.insert(QStringLiteral("count"), item.count);
        io.insert(QStringLiteral("equipped"), item.equipped);
        io.insert(QStringLiteral("damage"), item.damage);
        io.insert(QStringLiteral("armorRating"), item.armorRating);
        io.insert(QStringLiteral("weight"), item.weight);
        io.insert(QStringLiteral("value"), static_cast<qint64>(item.value));
        io.insert(QStringLiteral("ranged"), item.ranged);
        io.insert(QStringLiteral("ammoFormId"), static_cast<qint64>(item.ammoFormId));
        io.insert(QStringLiteral("ammoEditorId"), item.ammoEditorId);
        invArr.append(io);
    }
    root.insert(QStringLiteral("inventory"), invArr);
    root.insert(QStringLiteral("equippedWeaponId"), m_equippedWeaponId);
    root.insert(QStringLiteral("equippedArmorId"), m_equippedArmorId);
    root.insert(QStringLiteral("equippedSpellId"), m_equippedSpellId);

    QJsonArray questsArr;
    for (const QuestState& qs : m_quests)
    {
        QJsonObject qo;
        qo.insert(QStringLiteral("formId"), static_cast<qint64>(qs.formId));
        qo.insert(QStringLiteral("editorId"), qs.editorId);
        qo.insert(QStringLiteral("currentStage"), qs.currentStage);
        qo.insert(QStringLiteral("completed"), qs.completed);
        QJsonArray doneArr;
        for (int st : qs.completedStages)
            doneArr.append(st);
        qo.insert(QStringLiteral("completedStages"), doneArr);
        questsArr.append(qo);
    }
    root.insert(QStringLiteral("quests"), questsArr);

    QJsonObject globObj;
    for (auto it = m_globals.constBegin(); it != m_globals.constEnd(); ++it)
        globObj.insert(it.key(), it.value());
    root.insert(QStringLiteral("globals"), globObj);

    // Merge persisted NPC states with current cell live NPCs
    QHash<quint32, PersistedNpcState> mergedNpcs = m_npcStateByRefFormId;
    for (const LiveNpc& npc : m_liveNpcs)
    {
        PersistedNpcState ps;
        ps.cellEditorId = m_currentCellEditorId;
        ps.editorId = npc.editorId;
        ps.refEditorId = npc.refEditorId;
        ps.position = npc.position;
        ps.rotation = npc.rotation;
        ps.health = npc.health;
        ps.maxHealth = npc.maxHealth;
        ps.hostile = npc.hostile;
        ps.dead = npc.dead;
        mergedNpcs.insert(npc.refFormId, ps);
    }
    QJsonArray npcsArr;
    for (auto it = mergedNpcs.constBegin(); it != mergedNpcs.constEnd(); ++it)
    {
        const PersistedNpcState& ps = it.value();
        QJsonObject no;
        no.insert(QStringLiteral("refFormId"), static_cast<qint64>(it.key()));
        no.insert(QStringLiteral("cellEditorId"), ps.cellEditorId);
        no.insert(QStringLiteral("editorId"), ps.editorId);
        no.insert(QStringLiteral("refEditorId"), ps.refEditorId);
        no.insert(QStringLiteral("position"), QJsonArray{ ps.position.x(), ps.position.y(), ps.position.z() });
        no.insert(QStringLiteral("rotation"), QJsonArray{ ps.rotation.x(), ps.rotation.y(), ps.rotation.z() });
        no.insert(QStringLiteral("health"), ps.health);
        no.insert(QStringLiteral("maxHealth"), ps.maxHealth);
        no.insert(QStringLiteral("hostile"), ps.hostile);
        no.insert(QStringLiteral("dead"), ps.dead);
        npcsArr.append(no);
    }
    root.insert(QStringLiteral("npcs"), npcsArr);

    QJsonArray disabledArr;
    for (quint32 fid : m_disabledRefs)
        disabledArr.append(static_cast<qint64>(fid));
    root.insert(QStringLiteral("disabledRefs"), disabledArr);

    QJsonArray lootedArr;
    for (quint32 fid : m_lootedContainers)
        lootedArr.append(static_cast<qint64>(fid));
    root.insert(QStringLiteral("lootedContainers"), lootedArr);

    QJsonArray unlockedArr;
    for (quint32 fid : m_unlockedRefs)
        unlockedArr.append(static_cast<qint64>(fid));
    root.insert(QStringLiteral("unlockedRefs"), unlockedArr);

    QJsonObject scriptsObj;
    QJsonObject papyrusObj;
    for (int i = 0; i < m_scripts.size(); ++i)
    {
        const ScriptRuntime& rt = m_scripts[i];
        if (rt.isPapyrus)
        {
            QJsonObject instMapObj;
            for (auto instIt = rt.papyrusInstances.constBegin(); instIt != rt.papyrusInstances.constEnd(); ++instIt)
            {
                QJsonObject instObj;
                instObj.insert(QStringLiteral("initialized"), instIt.value().initialized);
                QJsonObject varsObj;
                for (auto varIt = instIt.value().vars.constBegin(); varIt != instIt.value().vars.constEnd(); ++varIt)
                    varsObj.insert(varIt.key(), serializeValue(varIt.value()));
                instObj.insert(QStringLiteral("vars"), varsObj);
                instMapObj.insert(instIt.key(), instObj);
            }
            papyrusObj.insert(papyrusScriptKey(rt.editorId, rt.papyrusScript.scriptName, i), instMapObj);
            continue;
        }
        QJsonObject localsObj;
        for (auto it = rt.locals.constBegin(); it != rt.locals.constEnd(); ++it)
            localsObj.insert(it.key(), serializeValue(it.value()));
        scriptsObj.insert(rt.editorId, localsObj);
    }
    root.insert(QStringLiteral("scriptLocals"), scriptsObj);
    root.insert(QStringLiteral("papyrusState"), papyrusObj);

    QJsonObject fragObj;
    for (auto it = m_fragmentLocals.constBegin(); it != m_fragmentLocals.constEnd(); ++it)
        fragObj.insert(it.key(), serializeValue(it.value()));
    root.insert(QStringLiteral("fragmentLocals"), fragObj);

    QJsonObject papyrusFragObj;
    for (auto it = m_papyrusFragmentStates.constBegin(); it != m_papyrusFragmentStates.constEnd(); ++it)
    {
        QJsonObject instObj;
        instObj.insert(QStringLiteral("initialized"), it.value().initialized);
        QJsonObject varsObj;
        for (auto varIt = it.value().vars.constBegin(); varIt != it.value().vars.constEnd(); ++varIt)
            varsObj.insert(varIt.key(), serializeValue(varIt.value()));
        instObj.insert(QStringLiteral("vars"), varsObj);
        papyrusFragObj.insert(it.key(), instObj);
    }
    root.insert(QStringLiteral("papyrusFragmentState"), papyrusFragObj);

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open save file '%1' for writing.").arg(filePath);
        return false;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!out.commit())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to commit save file '%1'.").arg(filePath);
        return false;
    }
    return true;
}

bool GameRuntimeState::loadFromJson(const QString& filePath, QString* errorOut)
{
    if (!m_loaded)
    {
        if (errorOut)
            *errorOut = QStringLiteral("Cannot load save before a game plugin is loaded.");
        return false;
    }

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to open save file '%1'.").arg(filePath);
        return false;
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid save file '%1': %2").arg(filePath, err.errorString());
        return false;
    }

    const QJsonObject root = doc.object();

    if (root.contains(QStringLiteral("genreMode")))
        setGenreMode(root.value(QStringLiteral("genreMode")).toString());

    // Restore disabled / looted / unlocked refs first so enterCell() reflects them
    m_disabledRefs.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("disabledRefs")).toArray())
        m_disabledRefs.insert(static_cast<quint32>(v.toInteger()));

    m_lootedContainers.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("lootedContainers")).toArray())
        m_lootedContainers.insert(static_cast<quint32>(v.toInteger()));

    m_unlockedRefs.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("unlockedRefs")).toArray())
        m_unlockedRefs.insert(static_cast<quint32>(v.toInteger()));

    // Restore NPC states before enterCell()
    m_npcStateByRefFormId.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("npcs")).toArray())
    {
        const QJsonObject no = v.toObject();
        const quint32 refFid = static_cast<quint32>(no.value(QStringLiteral("refFormId")).toInteger());
        PersistedNpcState ps;
        ps.cellEditorId = no.value(QStringLiteral("cellEditorId")).toString();
        ps.editorId = no.value(QStringLiteral("editorId")).toString();
        ps.refEditorId = no.value(QStringLiteral("refEditorId")).toString();
        const QJsonArray posArr = no.value(QStringLiteral("position")).toArray();
        if (posArr.size() == 3)
            ps.position = QVector3D(float(posArr[0].toDouble()), float(posArr[1].toDouble()), float(posArr[2].toDouble()));
        const QJsonArray rotArr = no.value(QStringLiteral("rotation")).toArray();
        if (rotArr.size() == 3)
            ps.rotation = QVector3D(float(rotArr[0].toDouble()), float(rotArr[1].toDouble()), float(rotArr[2].toDouble()));
        ps.health = static_cast<float>(no.value(QStringLiteral("health")).toDouble(100.0));
        ps.maxHealth = static_cast<float>(no.value(QStringLiteral("maxHealth")).toDouble(100.0));
        ps.hostile = no.value(QStringLiteral("hostile")).toBool(false);
        ps.dead = no.value(QStringLiteral("dead")).toBool(false);
        m_npcStateByRefFormId.insert(refFid, ps);
    }

    // Restore pose & cell
    QVector3D savedPos;
    const QJsonArray pArr = root.value(QStringLiteral("playerPos")).toArray();
    if (pArr.size() == 3)
        savedPos = QVector3D(float(pArr[0].toDouble()), float(pArr[1].toDouble()), float(pArr[2].toDouble()));
    float savedYaw = static_cast<float>(root.value(QStringLiteral("playerYaw")).toDouble(0.0));
    const float savedPitch = static_cast<float>(root.value(QStringLiteral("playerPitch")).toDouble(0.0));

    const QString savedCell = root.value(QStringLiteral("currentCellEditorId")).toString();
    if (!savedCell.isEmpty())
        enterCell(savedCell, &savedPos, &savedYaw, false);
    else
        m_playerPos = savedPos;

    m_playerYawDeg = savedYaw;
    m_playerPitchDeg = savedPitch;
    m_playerVelZ = static_cast<float>(root.value(QStringLiteral("playerVelZ")).toDouble(0.0));

    const QJsonObject statsObj = root.value(QStringLiteral("playerStats")).toObject();
    if (!statsObj.isEmpty())
    {
        m_playerStats.health = static_cast<float>(statsObj.value(QStringLiteral("health")).toDouble(100.0));
        m_playerStats.maxHealth = static_cast<float>(statsObj.value(QStringLiteral("maxHealth")).toDouble(100.0));
        m_playerStats.magicka = static_cast<float>(statsObj.value(QStringLiteral("magicka")).toDouble(100.0));
        m_playerStats.maxMagicka = static_cast<float>(statsObj.value(QStringLiteral("maxMagicka")).toDouble(100.0));
        m_playerStats.stamina = static_cast<float>(statsObj.value(QStringLiteral("stamina")).toDouble(100.0));
        m_playerStats.maxStamina = static_cast<float>(statsObj.value(QStringLiteral("maxStamina")).toDouble(100.0));
        m_playerStats.level = statsObj.value(QStringLiteral("level")).toInt(1);
        m_playerStats.xp = statsObj.value(QStringLiteral("xp")).toInt(0);
        m_playerStats.xpToNextLevel = std::max(1, statsObj.value(QStringLiteral("xpToNextLevel")).toInt(100));
        m_playerStats.armorRating = static_cast<float>(statsObj.value(QStringLiteral("armorRating")).toDouble(0.0));
        m_playerStats.dead = statsObj.value(QStringLiteral("dead")).toBool(false);
    }

    m_inventory.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("inventory")).toArray())
    {
        const QJsonObject io = v.toObject();
        InventoryItem item;
        item.formId = static_cast<quint32>(io.value(QStringLiteral("formId")).toInteger());
        item.editorId = io.value(QStringLiteral("editorId")).toString();
        item.name = io.value(QStringLiteral("name")).toString();
        item.kind = io.value(QStringLiteral("kind")).toString();
        item.modelPath = io.value(QStringLiteral("modelPath")).toString();
        item.count = io.value(QStringLiteral("count")).toInt(1);
        item.equipped = io.value(QStringLiteral("equipped")).toBool(false);
        item.damage = static_cast<float>(io.value(QStringLiteral("damage")).toDouble(0.0));
        item.armorRating = static_cast<float>(io.value(QStringLiteral("armorRating")).toDouble(0.0));
        item.weight = static_cast<float>(io.value(QStringLiteral("weight")).toDouble(0.0));
        item.value = static_cast<quint32>(io.value(QStringLiteral("value")).toInteger());
        item.ranged = io.value(QStringLiteral("ranged")).toBool(false);
        item.ammoFormId = static_cast<quint32>(io.value(QStringLiteral("ammoFormId")).toInteger());
        item.ammoEditorId = io.value(QStringLiteral("ammoEditorId")).toString();
        m_inventory.append(item);
    }
    m_equippedWeaponId = root.value(QStringLiteral("equippedWeaponId")).toString();
    m_equippedArmorId = root.value(QStringLiteral("equippedArmorId")).toString();
    m_equippedSpellId = root.value(QStringLiteral("equippedSpellId")).toString();
    recomputeArmorRating();

    for (const QJsonValue& v : root.value(QStringLiteral("quests")).toArray())
    {
        const QJsonObject qo = v.toObject();
        const QString edid = qo.value(QStringLiteral("editorId")).toString();
        const int stage = qo.value(QStringLiteral("currentStage")).toInt(0);
        const bool completed = qo.value(QStringLiteral("completed")).toBool(false);
        int idx = m_questIdxByEditorId.value(edid.toLower(), -1);
        if (idx < 0)
        {
            QuestState qs;
            qs.formId = static_cast<quint32>(qo.value(QStringLiteral("formId")).toInteger());
            qs.editorId = edid;
            qs.name = edid;
            idx = m_quests.size();
            m_quests.append(qs);
            m_questIdxByEditorId.insert(edid.toLower(), idx);
        }
        m_quests[idx].currentStage = stage;
        m_quests[idx].completed = completed;
        m_quests[idx].completedStages.clear();
        for (const QJsonValue& stVal : qo.value(QStringLiteral("completedStages")).toArray())
            m_quests[idx].completedStages.insert(stVal.toInt());
    }

    const QJsonObject globObj = root.value(QStringLiteral("globals")).toObject();
    for (auto it = globObj.constBegin(); it != globObj.constEnd(); ++it)
        m_globals.insert(it.key().toLower(), static_cast<float>(it.value().toDouble()));

    const QJsonObject scriptsObj = root.value(QStringLiteral("scriptLocals")).toObject();
    const bool hasPapyrusState = root.contains(QStringLiteral("papyrusState"));
    const QJsonObject papyrusObj = hasPapyrusState
        ? root.value(QStringLiteral("papyrusState")).toObject()
        : QJsonObject();
    for (int i = 0; i < m_scripts.size(); ++i)
    {
        ScriptRuntime& rt = m_scripts[i];
        if (rt.isPapyrus)
        {
            if (hasPapyrusState)
            {
                const QString key = papyrusScriptKey(rt.editorId, rt.papyrusScript.scriptName, i);
                if (papyrusObj.contains(key))
                {
                    rt.papyrusInstances.clear();
                    const QJsonObject instMapObj = papyrusObj.value(key).toObject();
                    for (auto instIt = instMapObj.constBegin(); instIt != instMapObj.constEnd(); ++instIt)
                    {
                        const QJsonObject instObj = instIt.value().toObject();
                        Papyrus::VM::InstanceState inst;
                        inst.initialized = instObj.value(QStringLiteral("initialized")).toBool(false);
                        const QJsonObject varsObj = instObj.value(QStringLiteral("vars")).toObject();
                        for (auto varIt = varsObj.constBegin(); varIt != varsObj.constEnd(); ++varIt)
                            inst.vars.insert(varIt.key().toLower(), deserializeValue(varIt.value().toObject()));
                        rt.papyrusInstances.insert(instIt.key(), inst);
                    }
                }
            }
            continue;
        }
        if (scriptsObj.contains(rt.editorId))
        {
            const QJsonObject localsObj = scriptsObj.value(rt.editorId).toObject();
            rt.locals = rt.unit.defaultLocals;
            for (auto it = localsObj.constBegin(); it != localsObj.constEnd(); ++it)
                rt.locals.insert(it.key(), deserializeValue(it.value().toObject()));
        }
    }

    m_fragmentLocals.clear();
    const QJsonObject fragObj = root.value(QStringLiteral("fragmentLocals")).toObject();
    for (auto it = fragObj.constBegin(); it != fragObj.constEnd(); ++it)
        m_fragmentLocals.insert(it.key(), deserializeValue(it.value().toObject()));

    if (root.contains(QStringLiteral("papyrusFragmentState")))
    {
        m_papyrusFragmentStates.clear();
        const QJsonObject papyrusFragObj = root.value(QStringLiteral("papyrusFragmentState")).toObject();
        for (auto it = papyrusFragObj.constBegin(); it != papyrusFragObj.constEnd(); ++it)
        {
            const QJsonObject instObj = it.value().toObject();
            Papyrus::VM::InstanceState inst;
            inst.initialized = instObj.value(QStringLiteral("initialized")).toBool(false);
            const QJsonObject varsObj = instObj.value(QStringLiteral("vars")).toObject();
            for (auto varIt = varsObj.constBegin(); varIt != varsObj.constEnd(); ++varIt)
                inst.vars.insert(varIt.key().toLower(), deserializeValue(varIt.value().toObject()));
            m_papyrusFragmentStates.insert(it.key(), inst);
        }
    }

    showMessage(QStringLiteral("Game loaded."));
    return true;
}
