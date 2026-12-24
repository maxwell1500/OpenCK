#include "assetresolver.hpp"
#include "logger.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include "../../../libs/files/ba2/bsaarchive.hpp"
#include "../../../libs/files/ba2/ba2archive.hpp"
#include "../../../libs/files/filepaths.hpp"

#include <memory>

namespace {

struct ArchiveEntryRef {
    QString archivePath;
    quint32 index = 0;
    bool isBa2 = false;
};

QHash<QString, ArchiveEntryRef> s_index;
QString s_cachedDir;
QStringList s_archiveFiles;
QSet<QString> s_indexedArchives;
QHash<QString, std::shared_ptr<BsaArchive>> s_openBsa;
QHash<QString, std::shared_ptr<Ba2Archive>> s_openBa2;

bool isSafeRelativeAssetPath(const QString& path)
{
    if (path.isEmpty() || path.contains(QLatin1Char(':'))
        || path.startsWith(QLatin1Char('/')) || QDir::isAbsolutePath(path))
        return false;
    const QStringList parts = QDir::fromNativeSeparators(path).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return false;
    for (const QString& part : parts)
    {
        if (part == QLatin1String(".."))
            return false;
    }
    const QString clean = QDir::cleanPath(path);
    return !clean.isEmpty() && clean != QLatin1String(".") && clean != QLatin1String("..")
        && !clean.startsWith(QLatin1String("../"));
}

} // namespace

void AssetResolver::clearResolveCache()
{
    s_index.clear();
    s_cachedDir.clear();
    s_archiveFiles.clear();
    s_indexedArchives.clear();
    s_openBsa.clear();
    s_openBa2.clear();
}

AssetResolver::AssetResolver() = default;

AssetResolver::AssetResolver(const QString& dataDir)
{
    scan(dataDir);
}

QString AssetResolver::canonical(const QString& path)
{
    return path.toLower().replace(QLatin1Char('/'), QLatin1Char('\\'));
}

void AssetResolver::scan(const QString& dataDir)
{
    mPaths.clear();
    mPathSet.clear();
    mLooseSet.clear();
    mArchiveOfPath.clear();
    mArchiveCount = 0;

    QDir dir(dataDir);
    if (!dir.exists()) return;

    addLooseFiles(dataDir);

    // Top level first, then every subdirectory: almost every shipped archive sits
    // directly in the Data root and only DLC archives are nested. A single
    // recursive walk filtered on QDir::Dirs would visit only directories and miss
    // every archive in the root, which is what happened the first time this was
    // written.
    const auto openArchivesIn = [this](const QString& dir) {
        const QFileInfoList archives =
            QDir(dir).entryInfoList({ QStringLiteral("*.bsa"), QStringLiteral("*.ba2") },
                                    QDir::Files, QDir::Name);
        for (const QFileInfo& info : archives) {
            const QString full = info.absoluteFilePath();
            if (info.fileName().endsWith(QStringLiteral(".ba2"), Qt::CaseInsensitive))
                addBa2(full);
            else
                addBsa(full);
        }
    };

    openArchivesIn(dataDir);

    // Recursive, matching ArchiveBrowserDialog::findArchives(): an archive under
    // Data\DLC used to be invisible to asset resolution while the browser listed
    // the same directory.
    QDirIterator it(dataDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        it.next();
        openArchivesIn(it.filePath());
    }
}

void AssetResolver::addLooseFiles(const QString& dataDir)
{
    QDirIterator it(dataDir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        it.next();
        const QString rel = QDir(dataDir).relativeFilePath(it.filePath());
        const QString canon = canonical(rel);
        mLooseSet.insert(canon);
        if (!mPathSet.contains(canon))
        {
            mPathSet.insert(canon);
            mPaths.append(canon);
        }
    }
}

void AssetResolver::addBsa(const QString& path)
{
    BsaArchive bsa;
    if (!bsa.open(path))
    {
        LOG_WARNING(QString("AssetResolver: failed to open BSA %1").arg(path));
        return;
    }
    const auto& entries = bsa.entries();
    for (const auto& e : entries)
    {
        const QString canon = canonical(e.fullPath);
        if (!mPathSet.contains(canon))
        {
            mPathSet.insert(canon);
            mPaths.append(canon);
        }
        // First archive to claim a path wins, which is load order: a DLC archive
        // read before the base archive will shadow it. Collection only needs *an*
        // archive that has the file, and Bethesda's own override order is a
        // separate problem from knowing where to read a file from.
        if (!mArchiveOfPath.contains(canon) && !containsLoose(canon))
            mArchiveOfPath.insert(canon, path);
    }
    ++mArchiveCount;
}

void AssetResolver::addBa2(const QString& path)
{
    Ba2Archive ba2;
    if (!ba2.open(path))
    {
        LOG_WARNING(QString("AssetResolver: failed to open BA2 %1").arg(path));
        return;
    }
    const auto& entries = ba2.entries();
    for (const auto& e : entries)
    {
        const QString canon = canonical(e.relativePath);
        if (!mPathSet.contains(canon))
        {
            mPathSet.insert(canon);
            mPaths.append(canon);
        }
        if (!mArchiveOfPath.contains(canon) && !containsLoose(canon))
            mArchiveOfPath.insert(canon, path);
    }
    ++mArchiveCount;
}

QString AssetResolver::archiveContaining(const QString& relativePath) const
{
    if (relativePath.isEmpty()) return QString();
    return mArchiveOfPath.value(canonical(relativePath), QString());
}

bool AssetResolver::contains(const QString& relativePath) const
{
    if (relativePath.isEmpty()) return false;
    return mPathSet.contains(canonical(relativePath));
}

bool AssetResolver::containsLoose(const QString& relativePath) const
{
    if (relativePath.isEmpty()) return false;
    return mLooseSet.contains(canonical(relativePath));
}

QString AssetResolver::absoluteLoosePath(const QString& relativePath, const QString& dataDir) const
{
    if (!containsLoose(relativePath)) return QString();
    return QDir(dataDir).absoluteFilePath(relativePath);
}

QString AssetResolver::resolveOrExtract(const QString& relativePath, const QString& dataDir)
{
    if (relativePath.isEmpty())
        return QString();

    if (QFileInfo::exists(relativePath))
        return relativePath;

    QString norm = relativePath;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (norm.startsWith(QLatin1Char('/')))
        norm.remove(0, 1);

    // Strip internal studio build prefixes (".../data/textures/...", ".../textures/...", ".../meshes/...", ".../materials/..."):
    for (const QString& prefix : { QStringLiteral("textures/"), QStringLiteral("meshes/"), QStringLiteral("materials/") }) {
        int idx = norm.indexOf(prefix, 0, Qt::CaseInsensitive);
        if (idx > 0) {
            norm = norm.mid(idx);
            break;
        }
    }

    if (norm.startsWith(QLatin1String("data/"), Qt::CaseInsensitive) &&
        norm.size() > 5)
    {
        norm.remove(0, 5);
        while (norm.startsWith(QLatin1Char('/')))
            norm.remove(0, 1);
    }

    if (dataDir.isEmpty())
        return QString();

    if (!isSafeRelativeAssetPath(norm))
    {
        LOG_WARNING(QString("AssetResolver: refusing unsafe asset path '%1'").arg(relativePath));
        return QString();
    }
    norm = QDir::cleanPath(norm);

    // 1. Loose file in dataDir
    const QString loose1 = dataDir + QLatin1Char('/') + norm;
    if (QFileInfo::exists(loose1))
        return loose1;

    if (!norm.startsWith(QLatin1String("meshes/"), Qt::CaseInsensitive) &&
        !norm.startsWith(QLatin1String("textures/"), Qt::CaseInsensitive))
    {
        const QString looseMesh = dataDir + QStringLiteral("/meshes/") + norm;
        if (QFileInfo::exists(looseMesh))
            return looseMesh;

        const QString looseTex = dataDir + QStringLiteral("/textures/") + norm;
        if (QFileInfo::exists(looseTex))
            return looseTex;
    }

    // 2. Extracted cache directory
    const QString cacheRoot = FilePaths::cacheDirForDataDir(dataDir);
    const QString cacheRootClean = QDir::cleanPath(QDir(cacheRoot).absolutePath());
    const QString cachePath = QDir(cacheRoot).filePath(norm);
    const QString cachePathClean = QDir::cleanPath(QFileInfo(cachePath).absoluteFilePath());
    if (!cachePathClean.startsWith(cacheRootClean + QLatin1Char('/'), Qt::CaseInsensitive))
    {
        LOG_WARNING(QString("AssetResolver: refusing cache path outside root '%1'").arg(relativePath));
        return QString();
    }
    if (QFileInfo::exists(cachePath))
        return cachePath;

    // 3. On-demand search and extraction from archives (*.ba2, *.bsa)

    if (s_cachedDir != dataDir) {
        s_index.clear();
        s_archiveFiles.clear();
        s_indexedArchives.clear();
        s_openBsa.clear();
        s_openBa2.clear();
        s_cachedDir = dataDir;

        // Mesh archives first: a NIF never lands in a Textures*.ba2, and those
        // are the largest ones, so trying them first wastes the most time.
        QStringList searchDirs{dataDir};
        QDir baseDir(dataDir);
        if (baseDir.exists(QStringLiteral("Data")))
            searchDirs.append(baseDir.filePath(QStringLiteral("Data")));
        if (baseDir.exists(QStringLiteral("DLC")))
            searchDirs.append(baseDir.filePath(QStringLiteral("DLC")));

        for (const QString& sDir : searchDirs)
        {
            QDir dir(sDir);
            const QStringList archives = dir.entryList({QStringLiteral("*.ba2"), QStringLiteral("*.bsa")}, QDir::Files);
            for (const QString& archFile : archives)
            {
                if (archFile.endsWith(QStringLiteral(".ba2"), Qt::CaseInsensitive) ||
                    archFile.endsWith(QStringLiteral(".bsa"), Qt::CaseInsensitive))
                {
                    s_archiveFiles.append(dir.filePath(archFile));
                }
            }
        }
    }

    const QString canon = canonical(norm);
    const QString canonMesh = canonical(QStringLiteral("meshes/") + norm);
    const QString canonTex = canonical(QStringLiteral("textures/") + norm);

    auto findEntry = [&]() -> ArchiveEntryRef {
        ArchiveEntryRef r = s_index.value(canon);
        if (r.archivePath.isEmpty())
            r = s_index.value(canonMesh);
        if (r.archivePath.isEmpty())
            r = s_index.value(canonTex);
        return r;
    };

    ArchiveEntryRef ref = findEntry();
    if (ref.archivePath.isEmpty())
    {
        for (const QString& fullArch : s_archiveFiles)
        {
            if (s_indexedArchives.contains(fullArch))
                continue;

            s_indexedArchives.insert(fullArch);
            const bool ba2 = fullArch.endsWith(QStringLiteral(".ba2"), Qt::CaseInsensitive);
            if (ba2) {
                auto& a = s_openBa2[fullArch];
                if (!a) {
                    a = std::make_shared<Ba2Archive>();
                    if (!a->open(fullArch)) a.reset();
                }
                if (!a) continue;
                const auto& entries = a->entries();
                for (int i = 0; i < entries.size(); ++i) {
                    const QString c = canonical(entries[i].relativePath);
                    if (!s_index.contains(c))
                        s_index.insert(c, {fullArch, static_cast<quint32>(i), true});
                }
                if (a->isTexture()) {
                    const auto& tx = a->textureEntries();
                    for (int i = 0; i < tx.size(); ++i) {
                        const QString c = canonical(tx[i].relativePath);
                        if (!s_index.contains(c))
                            s_index.insert(c, {fullArch, static_cast<quint32>(i), true});
                    }
                }
            } else {
                auto& a = s_openBsa[fullArch];
                if (!a) {
                    a = std::make_shared<BsaArchive>();
                    if (!a->open(fullArch)) a.reset();
                }
                if (!a) continue;
                const auto& entries = a->entries();
                for (int i = 0; i < entries.size(); ++i) {
                    const QString c = canonical(entries[i].fullPath);
                    if (!s_index.contains(c))
                        s_index.insert(c, {fullArch, static_cast<quint32>(i), false});
                }
            }

            ref = findEntry();
            if (!ref.archivePath.isEmpty())
                break; // Found; stop opening further archives.
        }
    }
    if (!ref.archivePath.isEmpty())
    {
        QDir().mkpath(QFileInfo(cachePath).absolutePath());
        if (ref.isBa2)
        {
            auto it = s_openBa2.find(ref.archivePath);
            if (it == s_openBa2.end() || !*it) {
                auto a = std::make_shared<Ba2Archive>();
                if (a->open(ref.archivePath)) {
                    s_openBa2.insert(ref.archivePath, a);
                    it = s_openBa2.find(ref.archivePath);
                }
            }
            if (it != s_openBa2.end() && *it)
            {
                if ((*it)->extract(ref.index, cachePath) && QFileInfo::exists(cachePath))
                    return cachePath;
            }
        }
        else
        {
            auto it = s_openBsa.find(ref.archivePath);
            if (it == s_openBsa.end() || !*it) {
                auto a = std::make_shared<BsaArchive>();
                if (a->open(ref.archivePath)) {
                    s_openBsa.insert(ref.archivePath, a);
                    it = s_openBsa.find(ref.archivePath);
                }
            }
            if (it != s_openBsa.end() && *it)
            {
                const bool ok = (*it)->extract(ref.index, cachePath);
                if (ok && QFileInfo::exists(cachePath))
                    return cachePath;
            }
        }
    }
    return QString();
}
