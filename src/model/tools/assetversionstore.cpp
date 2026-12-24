#include "assetversionstore.hpp"

#include "../../../libs/files/log/logger.hpp"
#include "../../../libs/files/nif/nifparser.hpp"
#include "filepaths.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>

#include <functional>

namespace {

constexpr int kDefaultMaxRevisions = 25;

QString sanitizeTag(const QString& tag)
{
    QString out = tag.trimmed().toLower();
    out.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("_"));
    while (out.startsWith(QLatin1Char('_')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("snapshot");
    return out.left(28);
}

bool readFileBytes(const QString& path, QByteArray& out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    out = f.readAll();
    return true;
}

bool writeFileBytesAtomic(const QString& destPath, const QByteArray& bytes, QString* error = nullptr)
{
    QDir().mkpath(QFileInfo(destPath).absolutePath());
    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly))
    {
        if (error)
            *error = out.errorString();
        return false;
    }
    if (!bytes.isEmpty() && out.write(bytes) != bytes.size())
    {
        if (error)
            *error = QStringLiteral("short write to %1").arg(destPath);
        out.cancelWriting();
        return false;
    }
    if (!out.commit())
    {
        if (error)
            *error = out.errorString();
        return false;
    }
    return true;
}

int countNodeTriangles(const Nif::Node* node)
{
    if (!node)
        return 0;
    int tris = 0;
    for (const auto& shape : node->shapes)
        tris += static_cast<int>(shape.indices.size() / 3);
    for (const Nif::Node* child : node->children)
        tris += countNodeTriangles(child);
    return tris;
}

void probeNifGeometry(const QString& path, int& outVerts, int& outTris)
{
    outVerts = 0;
    outTris = 0;
    Nif::NifParser parser;
    if (parser.load(path))
    {
        outVerts = parser.totalVertexCount();
        outTris = countNodeTriangles(parser.getRoot());
    }
}

QString manifestFilePath(const QString& vaultDir)
{
    return QDir(vaultDir).filePath(QStringLiteral("manifest.json"));
}

struct StoredManifest
{
    QString assetPath;
    int nextNumber = 1;
    QVector<AssetVersionStore::AssetRevision> revisions;
};

StoredManifest loadManifest(const QString& vaultDir)
{
    StoredManifest m;
    QByteArray raw;
    if (!readFileBytes(manifestFilePath(vaultDir), raw))
        return m;

    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isObject())
        return m;

    const QJsonObject obj = doc.object();
    m.assetPath = obj.value(QStringLiteral("assetPath")).toString();
    m.nextNumber = qMax(1, obj.value(QStringLiteral("nextNumber")).toInt(1));

    const QJsonArray arr = obj.value(QStringLiteral("revisions")).toArray();
    for (const QJsonValue& val : arr)
    {
        if (!val.isObject())
            continue;
        const QJsonObject r = val.toObject();
        AssetVersionStore::AssetRevision rev;
        rev.id = r.value(QStringLiteral("id")).toString();
        rev.timestamp = QDateTime::fromString(r.value(QStringLiteral("timestamp")).toString(), Qt::ISODateWithMs);
        if (!rev.timestamp.isValid())
            rev.timestamp = QDateTime::fromString(r.value(QStringLiteral("timestamp")).toString(), Qt::ISODate);
        rev.source = r.value(QStringLiteral("source")).toString();
        rev.note = r.value(QStringLiteral("note")).toString();

        const QString nifRel = r.value(QStringLiteral("nifBlob")).toString();
        if (!nifRel.isEmpty())
            rev.nifBlobPath = QDir(vaultDir).filePath(nifRel);

        const QString blendRel = r.value(QStringLiteral("blendBlob")).toString();
        if (!blendRel.isEmpty())
            rev.blendBlobPath = QDir(vaultDir).filePath(blendRel);

        rev.sha256 = r.value(QStringLiteral("sha256")).toString();
        rev.byteSize = static_cast<qint64>(r.value(QStringLiteral("byteSize")).toDouble(0));
        rev.vertexCount = r.value(QStringLiteral("vertexCount")).toInt(0);
        rev.triangleCount = r.value(QStringLiteral("triangleCount")).toInt(0);
        rev.pinned = r.value(QStringLiteral("pinned")).toBool(false);
        if (!rev.id.isEmpty())
            m.revisions.append(rev);
    }
    return m;
}

bool saveManifest(const QString& vaultDir, const StoredManifest& m, QString* error = nullptr)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("assetPath"), m.assetPath);
    obj.insert(QStringLiteral("nextNumber"), m.nextNumber);

    QJsonArray arr;
    const QDir vDir(vaultDir);
    for (const auto& rev : m.revisions)
    {
        QJsonObject r;
        r.insert(QStringLiteral("id"), rev.id);
        r.insert(QStringLiteral("timestamp"), rev.timestamp.toUTC().toString(Qt::ISODateWithMs));
        r.insert(QStringLiteral("source"), rev.source);
        r.insert(QStringLiteral("note"), rev.note);
        r.insert(QStringLiteral("nifBlob"),
                 rev.nifBlobPath.isEmpty() ? QString() : vDir.relativeFilePath(rev.nifBlobPath));
        r.insert(QStringLiteral("blendBlob"),
                 rev.blendBlobPath.isEmpty() ? QString() : vDir.relativeFilePath(rev.blendBlobPath));
        r.insert(QStringLiteral("sha256"), rev.sha256);
        r.insert(QStringLiteral("byteSize"), static_cast<double>(rev.byteSize));
        r.insert(QStringLiteral("vertexCount"), rev.vertexCount);
        r.insert(QStringLiteral("triangleCount"), rev.triangleCount);
        r.insert(QStringLiteral("pinned"), rev.pinned);
        arr.append(r);
    }
    obj.insert(QStringLiteral("revisions"), arr);

    return writeFileBytesAtomic(manifestFilePath(vaultDir),
                                QJsonDocument(obj).toJson(QJsonDocument::Indented),
                                error);
}

int pruneManifestLocked(StoredManifest& m, int maxUnpinned)
{
    const int limit = qMax(1, maxUnpinned);
    int unpinnedCount = 0;
    for (const auto& rev : m.revisions)
    {
        if (!rev.pinned)
            ++unpinnedCount;
    }

    int removed = 0;
    while (unpinnedCount > limit)
    {
        int eraseIdx = -1;
        for (int i = 0; i < m.revisions.size(); ++i)
        {
            if (!m.revisions[i].pinned)
            {
                eraseIdx = i;
                break;
            }
        }
        if (eraseIdx < 0)
            break;

        const auto victim = m.revisions.takeAt(eraseIdx);
        if (!victim.nifBlobPath.isEmpty())
            QFile::remove(victim.nifBlobPath);
        if (!victim.blendBlobPath.isEmpty())
            QFile::remove(victim.blendBlobPath);
        --unpinnedCount;
        ++removed;
    }
    return removed;
}

} // namespace

int AssetVersionStore::configuredMaxRevisions()
{
    QSettings conf(FilePaths::configFilePath(), QSettings::IniFormat);
    conf.beginGroup(QStringLiteral("Blender"));
    const int val = conf.value(QStringLiteral("MaxRevisions"), kDefaultMaxRevisions).toInt();
    conf.endGroup();
    return qBound(1, val, 500);
}

QString AssetVersionStore::vaultDirFor(const QString& liveNifPath, const QString& historyRoot)
{
    const QFileInfo fi(liveNifPath);
    const QString canonPath = QDir::cleanPath(fi.absoluteFilePath());
    const QByteArray keyHash = QCryptographicHash::hash(canonPath.toLower().toUtf8(),
                                                        QCryptographicHash::Sha256).toHex().left(12);
    const QString folderName = QStringLiteral("%1_%2")
        .arg(sanitizeTag(fi.completeBaseName()), QString::fromLatin1(keyHash));

    if (!historyRoot.isEmpty())
        return QDir(historyRoot).filePath(folderName);

    // If inside `<dataDir>/.openck_cache/...`, store alongside it in `<dataDir>/.openck_history/`.
    QString rootDir;
    QDir walk(fi.absolutePath());
    for (int depth = 0; depth < 8 && walk.exists(); ++depth)
    {
        if (walk.dirName().compare(QStringLiteral(".openck_cache"), Qt::CaseInsensitive) == 0)
        {
            if (walk.cdUp())
                rootDir = walk.filePath(QStringLiteral(".openck_history"));
            break;
        }
        if (walk.dirName().compare(QStringLiteral("Data"), Qt::CaseInsensitive) == 0
            || walk.dirName().compare(QStringLiteral("Data Files"), Qt::CaseInsensitive) == 0)
        {
            rootDir = walk.filePath(QStringLiteral(".openck_history"));
            break;
        }
        if (!walk.cdUp())
            break;
    }

    if (rootDir.isEmpty())
        rootDir = QDir(fi.absolutePath()).filePath(QStringLiteral(".openck_history"));

    const QFileInfo rootInfo(rootDir);
    const QString probeDir = rootInfo.exists() ? rootDir : rootInfo.absolutePath();
    if (!FilePaths::isDirectoryWritable(probeDir))
    {
        const QByteArray key = QCryptographicHash::hash(
            QDir::cleanPath(rootDir).toLower().toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
        rootDir = QDir(FilePaths::userAppDataDir())
            .filePath(QStringLiteral("asset_history/%1").arg(QString::fromLatin1(key)));
    }

    return QDir(rootDir).filePath(folderName);
}

QString AssetVersionStore::findSidecarBlend(const QString& nifOrExportPath)
{
    if (nifOrExportPath.isEmpty())
        return QString();
    const QFileInfo fi(nifOrExportPath);
    const QString candidate = fi.absolutePath() + QLatin1Char('/')
        + fi.completeBaseName() + QStringLiteral(".blend");
    return QFileInfo::exists(candidate) ? candidate : QString();
}

QString AssetVersionStore::captureSnapshot(const QString& liveNifPath,
                                           const QString& source,
                                           const QString& note,
                                           const QString& blendSourcePath,
                                           bool pin,
                                           const QString& historyRoot)
{
    if (liveNifPath.isEmpty() || !QFileInfo::exists(liveNifPath))
        return QString();

    QByteArray nifBytes;
    if (!readFileBytes(liveNifPath, nifBytes) || nifBytes.isEmpty())
        return QString();

    const QString sha = QString::fromLatin1(
        QCryptographicHash::hash(nifBytes, QCryptographicHash::Sha256).toHex());
    const QString vaultDir = vaultDirFor(liveNifPath, historyRoot);
    StoredManifest m = loadManifest(vaultDir);
    if (m.assetPath.isEmpty())
        m.assetPath = QDir::cleanPath(QFileInfo(liveNifPath).absoluteFilePath());

    const bool isFirst = m.revisions.isEmpty();
    const QString effectiveBlend = (!blendSourcePath.isEmpty() && QFileInfo::exists(blendSourcePath))
        ? blendSourcePath
        : findSidecarBlend(liveNifPath);

    // Deduplicate only when the newest revision holds the exact same NIF bytes,
    // no new note was supplied, and no new .blend scene needs attaching.
    if (!isFirst)
    {
        AssetRevision& latest = m.revisions.last();
        const bool sameNif = (latest.sha256 == sha) && QFileInfo::exists(latest.nifBlobPath);
        const bool needsNewBlend = !effectiveBlend.isEmpty() && latest.blendBlobPath.isEmpty();
        if (sameNif && note.isEmpty() && !needsNewBlend)
        {
            if (pin && !latest.pinned)
            {
                latest.pinned = true;
                saveManifest(vaultDir, m);
            }
            return latest.id;
        }
    }

    const QString revId = QStringLiteral("rev_%1").arg(m.nextNumber++, 4, 10, QChar('0'));
    const QString tag = sanitizeTag(source);
    const QString nifBlobPath = QDir(vaultDir).filePath(QStringLiteral("%1_%2.nif").arg(revId, tag));

    QString writeErr;
    if (!writeFileBytesAtomic(nifBlobPath, nifBytes, &writeErr))
    {
        LOG_ERROR(QString("AssetVersionStore: snapshot write failed (%1): %2").arg(nifBlobPath, writeErr));
        return QString();
    }

    QString blendBlobPath;
    if (!effectiveBlend.isEmpty())
    {
        QByteArray blendBytes;
        if (readFileBytes(effectiveBlend, blendBytes) && !blendBytes.isEmpty())
        {
            const QString candidateBlend = QDir(vaultDir).filePath(
                QStringLiteral("%1_%2.blend").arg(revId, tag));
            if (writeFileBytesAtomic(candidateBlend, blendBytes))
                blendBlobPath = candidateBlend;
        }
    }

    int verts = 0;
    int tris = 0;
    probeNifGeometry(liveNifPath, verts, tris);

    AssetRevision rev;
    rev.id = revId;
    rev.timestamp = QDateTime::currentDateTimeUtc();
    rev.source = source.isEmpty() ? QStringLiteral("Snapshot") : source;
    rev.note = note;
    rev.nifBlobPath = nifBlobPath;
    rev.blendBlobPath = blendBlobPath;
    rev.sha256 = sha;
    rev.byteSize = nifBytes.size();
    rev.vertexCount = verts;
    rev.triangleCount = tris;
    rev.pinned = pin || isFirst; // Pin baseline Revision 0001 automatically.
    m.revisions.append(rev);

    pruneManifestLocked(m, configuredMaxRevisions());

    if (!saveManifest(vaultDir, m, &writeErr))
    {
        LOG_ERROR(QString("AssetVersionStore: manifest save failed (%1): %2").arg(vaultDir, writeErr));
        return QString();
    }

    LOG_INFO(QString("AssetVersionStore: captured %1 for %2 (%3, %4 bytes)")
                 .arg(rev.id, QFileInfo(liveNifPath).fileName(), rev.source)
                 .arg(rev.byteSize));
    return rev.id;
}

QVector<AssetVersionStore::AssetRevision> AssetVersionStore::listRevisions(const QString& liveNifPath,
                                                                           const QString& historyRoot)
{
    if (liveNifPath.isEmpty())
        return {};
    return loadManifest(vaultDirFor(liveNifPath, historyRoot)).revisions;
}

bool AssetVersionStore::revertToRevision(const QString& liveNifPath,
                                         const QString& revisionId,
                                         QString* error,
                                         const QString& historyRoot)
{
    if (liveNifPath.isEmpty())
    {
        if (error) *error = QStringLiteral("target asset path is empty");
        return false;
    }

    const QString vaultDir = vaultDirFor(liveNifPath, historyRoot);
    const StoredManifest m = loadManifest(vaultDir);
    const AssetRevision* target = nullptr;
    for (const auto& rev : m.revisions)
    {
        if (rev.id == revisionId)
        {
            target = &rev;
            break;
        }
    }

    if (!target)
    {
        if (error) *error = QStringLiteral("revision '%1' not found").arg(revisionId);
        return false;
    }
    if (target->nifBlobPath.isEmpty() || !QFileInfo::exists(target->nifBlobPath))
    {
        if (error) *error = QStringLiteral("snapshot file missing: %1").arg(target->nifBlobPath);
        return false;
    }

    QByteArray restoreBytes;
    if (!readFileBytes(target->nifBlobPath, restoreBytes) || restoreBytes.isEmpty())
    {
        if (error) *error = QStringLiteral("could not read snapshot %1").arg(target->nifBlobPath);
        return false;
    }

    // Preserve whatever is currently on disk before overwriting so the revert
    // itself can always be rolled back.
    if (QFileInfo::exists(liveNifPath))
    {
        const QString backupId = captureSnapshot(
            liveNifPath,
            QStringLiteral("Pre-Revert Backup"),
            QStringLiteral("Automatic backup before reverting to %1").arg(revisionId),
            QString(),
            false,
            historyRoot);
        if (backupId.isEmpty())
        {
            if (error) *error = QStringLiteral("could not create pre-revert backup");
            return false;
        }
    }

    QString writeErr;
    if (!writeFileBytesAtomic(liveNifPath, restoreBytes, &writeErr))
    {
        if (error) *error = writeErr;
        return false;
    }

    // If the snapshot carries a paired .blend scene, restore the sibling .blend too.
    if (!target->blendBlobPath.isEmpty() && QFileInfo::exists(target->blendBlobPath))
    {
        QByteArray blendBytes;
        if (!readFileBytes(target->blendBlobPath, blendBytes) || blendBytes.isEmpty())
        {
            if (error) *error = QStringLiteral("could not read paired .blend snapshot");
            return false;
        }
        const QFileInfo liveFi(liveNifPath);
        const QString targetBlend = liveFi.absolutePath() + QLatin1Char('/')
            + liveFi.completeBaseName() + QStringLiteral(".blend");
        if (!writeFileBytesAtomic(targetBlend, blendBytes, &writeErr))
        {
            if (error) *error = QStringLiteral("failed to restore paired .blend: %1").arg(writeErr);
            return false;
        }
    }

    LOG_INFO(QString("AssetVersionStore: reverted %1 to %2 (%3)")
                 .arg(liveNifPath, revisionId, target->source));
    return true;
}

bool AssetVersionStore::pinRevision(const QString& liveNifPath,
                                    const QString& revisionId,
                                    bool pinned,
                                    const QString& historyRoot)
{
    if (liveNifPath.isEmpty())
        return false;
    const QString vaultDir = vaultDirFor(liveNifPath, historyRoot);
    StoredManifest m = loadManifest(vaultDir);
    bool updated = false;
    for (auto& rev : m.revisions)
    {
        if (rev.id == revisionId)
        {
            rev.pinned = pinned;
            updated = true;
            break;
        }
    }
    return updated && saveManifest(vaultDir, m);
}

int AssetVersionStore::pruneOldRevisions(const QString& liveNifPath,
                                         int maxUnpinned,
                                         const QString& historyRoot)
{
    if (liveNifPath.isEmpty())
        return 0;
    const QString vaultDir = vaultDirFor(liveNifPath, historyRoot);
    StoredManifest m = loadManifest(vaultDir);
    const int limit = (maxUnpinned > 0) ? maxUnpinned : configuredMaxRevisions();
    const int removed = pruneManifestLocked(m, limit);
    if (removed > 0)
        saveManifest(vaultDir, m);
    return removed;
}
