#include "gameexporter.hpp"

#include "../doc/messages.hpp"
#include "../tools/assetdependencyscanner.hpp"
#include "../world/data.hpp"
#include "../../../libs/components/tier1_components.hpp"
#include "../../../libs/files/data/zipwriter.hpp"
#include "../../../libs/files/esm/gameformat.hpp"
#include "../../../libs/files/filepaths.hpp"
#include "../../../libs/files/log/logger.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <QVector>

#include <cstring>
#include <exception>
#include <string>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace
{

bool copyFileOverwrite(const QString& src, const QString& dst, QString* errorOut = nullptr);

QString normalizeGenre(const QString& rawGenre)
{
    const QString lower = rawGenre.trimmed().toLower();
    if (lower == QLatin1String("shooter"))
        return QStringLiteral("shooter");
    if (lower == QLatin1String("hybrid"))
        return QStringLiteral("hybrid");
    return QStringLiteral("rpg");
}

bool isProhibitedQtArtifactFile(const QString& fileName)
{
    const QString lower = fileName.trimmed().toLower();
    if (lower == QLatin1String("opengl32sw.dll"))
        return true;
    if (!lower.endsWith(QLatin1String(".dll")))
        return false;
    return lower.startsWith(QLatin1String("qt6"))
        || lower.startsWith(QLatin1String("qt5"))
        || lower.startsWith(QLatin1String("qtadvanceddocking"));
}

bool isProhibitedQtPluginDirName(const QString& dirName)
{
    static const QStringList kDirs = {
        QStringLiteral("platforms"),
        QStringLiteral("styles"),
        QStringLiteral("imageformats"),
        QStringLiteral("tls"),
    };
    return kDirs.contains(dirName.trimmed().toLower());
}

QString canonicalSchemaName(const QString& requested, GameFormat::Game detected)
{
    const QString lower = requested.trimmed().toLower();
    if (!lower.isEmpty()) {
        if (lower.contains(QLatin1String("morrowind")) || lower.contains(QLatin1String("tes3")))
            return QStringLiteral("Morrowind");
        if (lower.contains(QLatin1String("skyrim")) || lower.contains(QLatin1String("tes5")))
            return QStringLiteral("Skyrim");
        if (lower.contains(QLatin1String("oblivion")) || lower.contains(QLatin1String("tes4")))
            return QStringLiteral("Oblivion");
        if (lower.contains(QLatin1String("fallout4")) || lower.contains(QLatin1String("fallout 4"))
            || lower.contains(QLatin1String("fo4")))
            return QStringLiteral("Fallout4");
        if (lower.contains(QLatin1String("starfield")))
            return QStringLiteral("Starfield");
        return requested.trimmed();
    }
    switch (detected) {
    case GameFormat::Game::Morrowind: return QStringLiteral("Morrowind");
    case GameFormat::Game::Oblivion:  return QStringLiteral("Oblivion");
    case GameFormat::Game::Skyrim:    return QStringLiteral("Skyrim");
    case GameFormat::Game::Fallout4:  return QStringLiteral("Fallout4");
    case GameFormat::Game::Starfield: return QStringLiteral("Starfield");
    default:                          return QStringLiteral("Skyrim");
    }
}

QString copyOptionalBrandingFile(const QString& srcPath,
                                 const QString& outputDirPath,
                                 const QString& baseName,
                                 const QStringList& allowedExts,
                                 const QString& label,
                                 QStringList& warnings)
{
    const QString trimmed = srcPath.trimmed();
    if (trimmed.isEmpty())
        return QString();

    const QFileInfo fi(trimmed);
    if (!fi.exists() || !fi.isFile())
    {
        warnings.append(QStringLiteral("Optional %1 not found at '%2'; skipping.").arg(label, trimmed));
        return QString();
    }

    const QString ext = fi.suffix().toLower();
    if (!allowedExts.contains(ext))
    {
        warnings.append(QStringLiteral("Unsupported %1 extension '.%2' (expected %3); skipping.")
                            .arg(label, ext, allowedExts.join(QStringLiteral(", "))));
        return QString();
    }

    const QString destName = QStringLiteral("%1.%2").arg(baseName, ext);
    const QString destPath = QDir(outputDirPath).filePath(destName);
    QString copyErr;
    if (!copyFileOverwrite(fi.absoluteFilePath(), destPath, &copyErr))
    {
        warnings.append(QStringLiteral("Failed to copy %1: %2").arg(label, copyErr));
        return QString();
    }
    return destName;
}

QString extractBaseName(const QString& path)
{
    QString norm = path;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int idx = norm.lastIndexOf(QLatin1Char('/'));
    if (idx >= 0)
        norm = norm.mid(idx + 1);
    return norm.trimmed();
}

QString sanitizeExplicitSlug(const QString& raw)
{
    QString s = raw.trimmed();
    static const QString badChars = QStringLiteral("/\\:*?\"<>|");
    QString out;
    out.reserve(s.size());
    for (QChar ch : s)
    {
        if (badChars.contains(ch) || ch.isSpace())
        {
            if (!out.isEmpty() && out.back() != QLatin1Char('_'))
                out.append(QLatin1Char('_'));
        }
        else
        {
            out.append(ch);
        }
    }
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out == QLatin1String(".") || out == QLatin1String(".."))
        return QStringLiteral("openck_game");
    return out;
}

bool copyFileOverwrite(const QString& src, const QString& dst, QString* errorOut)
{
    const QFileInfo srcInfo(src);
    const QFileInfo dstInfo(dst);
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity pathCase = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity pathCase = Qt::CaseSensitive;
#endif
    if (srcInfo.exists() && dstInfo.exists()
        && srcInfo.canonicalFilePath().compare(dstInfo.canonicalFilePath(), pathCase) == 0)
        return true;
    if (srcInfo.exists()
        && QDir::cleanPath(srcInfo.absoluteFilePath()).compare(
               QDir::cleanPath(dstInfo.absoluteFilePath()), pathCase) == 0)
        return true;
    if (!QDir().mkpath(dstInfo.absolutePath()))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create directory for '%1'.").arg(dst);
        return false;
    }
    QFile in(src);
    if (!in.open(QIODevice::ReadOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open source file '%1'.").arg(src);
        return false;
    }
    QSaveFile out(dst);
    if (!out.open(QIODevice::WriteOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to overwrite existing file '%1': %2")
                            .arg(dst, out.errorString());
        return false;
    }
    char buffer[65536];
    while (true)
    {
        const qint64 got = in.read(buffer, sizeof(buffer));
        if (got < 0)
        {
            out.cancelWriting();
            if (errorOut)
                *errorOut = QStringLiteral("Failed to read '%1'.").arg(src);
            return false;
        }
        if (got == 0)
            break;
        if (out.write(buffer, got) != got)
        {
            out.cancelWriting();
            if (errorOut)
                *errorOut = QStringLiteral("Failed to copy '%1' to '%2'.").arg(src, dst);
            return false;
        }
    }
    if (!out.commit())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to copy '%1' to '%2': %3")
                            .arg(src, dst, out.errorString());
        return false;
    }
    return true;
}

bool isMsvcRuntimeDllName(const QString& fileName)
{
    static const QStringList kCrtDlls = {
        QStringLiteral("vcruntime140.dll"),
        QStringLiteral("vcruntime140_1.dll"),
        QStringLiteral("msvcp140.dll"),
        QStringLiteral("msvcp140_1.dll"),
        QStringLiteral("msvcp140_2.dll"),
        QStringLiteral("msvcp140_atomic_wait.dll"),
        QStringLiteral("msvcp140_codecvt_ids.dll"),
        QStringLiteral("concrt140.dll"),
    };
    return kCrtDlls.contains(fileName.toLower());
}

QString locateDefaultEngineBinary()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("openck_engine.exe")),
        QDir(appDir).filePath(QStringLiteral("../openck_engine.exe")),
        QDir(appDir).filePath(QStringLiteral("../../bin/RelWithDebInfo/openck_engine.exe")),
        QDir(appDir).filePath(QStringLiteral("../../bin/Release/openck_engine.exe")),
        QDir(appDir).filePath(QStringLiteral("../../bin/Debug/openck_engine.exe")),
        QDir::current().filePath(QStringLiteral("openck_engine.exe")),
        QDir::current().filePath(QStringLiteral("build/bin/RelWithDebInfo/openck_engine.exe")),
        QDir::current().filePath(QStringLiteral("build/bin/Release/openck_engine.exe")),
    };
    for (const QString& candidate : candidates)
    {
        const QFileInfo fi(QDir::cleanPath(candidate));
        if (fi.exists() && fi.isFile())
            return fi.absoluteFilePath();
    }
    return QString();
}

// Zero-Qt engine packaging: copy only release MSVC CRT DLLs and optional OpenAL Soft sidecar.
bool copyEngineRuntimeDependencies(const QString& engineDirPath,
                                   const QString& outputDirPath,
                                   QStringList& warnings)
{
    const QDir engineDir(engineDirPath);
    if (!engineDir.exists())
        return true;

    const QFileInfoList dlls = engineDir.entryInfoList({ QStringLiteral("*.dll") }, QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : dlls)
    {
        const QString lower = fi.fileName().toLower();
        const bool isSoftOpenAl = lower == QLatin1String("soft_oal.dll");
        if (!isMsvcRuntimeDllName(fi.fileName()) && !isSoftOpenAl)
            continue;

        const QString dest = QDir(outputDirPath).filePath(fi.fileName());
        QString err;
        if (!copyFileOverwrite(fi.absoluteFilePath(), dest, &err))
            warnings.append(err);
    }
    return true;
}

QString readZString(const QByteArray& raw)
{
    int nul = raw.indexOf('\0');
    const QByteArray trimmed = (nul >= 0) ? raw.left(nul) : raw;
    return QString::fromUtf8(trimmed).trimmed();
}

QString normalizeRelativeAssetPath(const QString& rawPath)
{
    QString s = rawPath.trimmed();
    s.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (s.startsWith(QLatin1String("./")))
        s.remove(0, 2);
    while (s.startsWith(QLatin1Char('/')))
        s.remove(0, 1);
    return s;
}

bool isSafeRelativeSubPath(const QString& relPath)
{
    if (relPath.isEmpty())
        return false;
    if (relPath.contains(QLatin1Char(':')))
        return false;
    if (QDir::isAbsolutePath(relPath))
        return false;
    const QStringList parts = relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts)
    {
        if (part == QLatin1String("..") || part == QLatin1String("."))
            return false;
    }
    return !parts.isEmpty();
}

QString resolveCanonicalOrCleanPath(const QString& path)
{
    const QFileInfo fi(path);
    if (fi.exists())
    {
        const QString canon = fi.canonicalFilePath();
        if (!canon.isEmpty())
            return canon;
    }
    if (fi.isSymLink())
    {
        const QString target = fi.symLinkTarget();
        if (!target.isEmpty())
            return QDir::cleanPath(target);
    }
    QString cur = QDir::cleanPath(fi.absoluteFilePath());
    QStringList tail;
    while (!cur.isEmpty())
    {
        const QFileInfo curFi(cur);
        if (curFi.exists())
        {
            const QString canon = curFi.canonicalFilePath();
            if (!canon.isEmpty())
            {
                if (tail.isEmpty())
                    return canon;
                return QDir::cleanPath(canon + QLatin1Char('/') + tail.join(QLatin1Char('/')));
            }
            break;
        }
        const int slash = cur.lastIndexOf(QLatin1Char('/'));
        if (slash <= 0)
            break;
        if (slash == 2 && cur.at(1) == QLatin1Char(':'))
            break;
        tail.prepend(cur.mid(slash + 1));
        cur = cur.left(slash);
    }
    return QDir::cleanPath(path);
}

bool isInsideDirectory(const QString& rootDir, const QString& candidatePath)
{
    QString cleanRoot = resolveCanonicalOrCleanPath(QDir(rootDir).absolutePath());
    QString cleanCand = resolveCanonicalOrCleanPath(candidatePath);
#ifdef _WIN32
    cleanRoot = cleanRoot.toLower();
    cleanCand = cleanCand.toLower();
#endif
    if (!cleanRoot.endsWith(QLatin1Char('/')))
        cleanRoot.append(QLatin1Char('/'));
    return cleanCand.startsWith(cleanRoot);
}

QStringList collectPluginAssetCandidates(const QString& pluginPath,
                                         const QString& sourceDataDir,
                                         GameFormat::Game* detectedGameOut,
                                         QStringList& warnings)
{
    QStringList candidates;
    const QFileInfo pluginFi(pluginPath);
    const QString pluginDir = pluginFi.absolutePath();
    const QString pluginFileName = pluginFi.fileName();

    FilePaths paths(QStringLiteral("openck"));
    paths.dataDir.setPath(pluginDir);

    Data data(QStringList{ pluginFileName }, paths);
    try
    {
        data.preload(pluginFileName, /*base=*/false);
        if (detectedGameOut)
            *detectedGameOut = data.currentGame();

        Messages msgs(Message::Info);
        if (!data.loadAllParallel(msgs))
        {
            int guard = 0;
            constexpr int kMaxRecords = 2000000;
            while (!data.continueLoading(msgs) && guard < kMaxRecords)
                ++guard;
        }

        // Standard collection walk via AssetDependencyScanner (STAT, WEAP, ARMO, BOOK, MISC, INGR, ALCH, CONT, ACTI, TREE)
        const QVector<AssetReference> baseRefs = AssetDependencyScanner::collectReferences(data);
        for (const AssetReference& ref : baseRefs)
        {
            if (!ref.assetPath.isEmpty())
                candidates.append(ref.assetPath);
        }

        auto addModelAndIconComponents = [&candidates](const openck::FormComponents& comps) {
            if (const auto* mdl = static_cast<const tescomponents::TESModel_Component*>(
                    comps.findByName(QStringLiteral("TESModel"))))
            {
                if (!mdl->modelPath.isEmpty())
                    candidates.append(mdl->modelPath);
                if (!mdl->lodModelPath.isEmpty())
                    candidates.append(mdl->lodModelPath);
            }
            if (const auto* tex = static_cast<const tescomponents::TESTexture_Component*>(
                    comps.findByName(QStringLiteral("TESTexture"))))
            {
                if (!tex->iconPath.isEmpty())
                    candidates.append(tex->iconPath);
                if (!tex->smallIconPath.isEmpty())
                    candidates.append(tex->smallIconPath);
            }
        };

        // DOOR
        const auto& doors = data.getDoorCollection();
        for (int i = 0; i < doors.size(); ++i)
        {
            const auto& rec = doors.getRecord(i).get();
            if (!rec.modelPath.isEmpty())
                candidates.append(rec.modelPath);
            addModelAndIconComponents(rec.components);
        }

        // NPC_
        const auto& npcs = data.getNpcCollection();
        for (int i = 0; i < npcs.size(); ++i)
        {
            const auto& rec = npcs.getRecord(i).get();
            addModelAndIconComponents(rec.components);
            for (const RawSubRecord& sub : rec.rawSubRecords)
            {
                if (sub.name == NAME('MODL'))
                {
                    const QString p = readZString(sub.data);
                    if (!p.isEmpty())
                        candidates.append(p);
                }
            }
        }

        // AMMO
        const auto& ammos = data.getAmmoCollection();
        for (int i = 0; i < ammos.size(); ++i)
        {
            const auto& rec = ammos.getRecord(i).get();
            if (!rec.modelPath.isEmpty())
                candidates.append(rec.modelPath);
            if (!rec.iconPath.isEmpty())
                candidates.append(rec.iconPath);
            addModelAndIconComponents(rec.components);
        }

        // CREA
        const auto& creatures = data.getCreatureCollection();
        for (int i = 0; i < creatures.size(); ++i)
        {
            const auto& rec = creatures.getRecord(i).get();
            if (!rec.modelPath.isEmpty())
                candidates.append(rec.modelPath);
            addModelAndIconComponents(rec.components);
        }

        // LIGH
        const auto& lights = data.getLighCollection();
        for (int i = 0; i < lights.size(); ++i)
        {
            const auto& rec = lights.getRecord(i).get();
            if (!rec.modelPath.isEmpty())
                candidates.append(rec.modelPath);
            if (!rec.iconPath.isEmpty())
                candidates.append(rec.iconPath);
            addModelAndIconComponents(rec.components);
        }

        // MSTT
        const auto& mstts = data.getMsttCollection();
        for (int i = 0; i < mstts.size(); ++i)
        {
            const auto& rec = mstts.getRecord(i).get();
            if (!rec.modelPath.isEmpty())
                candidates.append(rec.modelPath);
            addModelAndIconComponents(rec.components);
        }

        // SOUN
        const auto& sounds = data.getSounCollection();
        for (int i = 0; i < sounds.size(); ++i)
        {
            const auto& rec = sounds.getRecord(i).get();
            if (!rec.soundFile.isEmpty())
                candidates.append(rec.soundFile);
            for (const RawSubRecord& sub : rec.rawSubRecords)
            {
                if (sub.name == NAME('FNAM'))
                {
                    const QString p = readZString(sub.data);
                    if (!p.isEmpty())
                        candidates.append(p);
                }
            }
        }

        // TES3 generic records
        const QVector<NAME> tes3Codes = data.tes3CollectionCodes();
        for (NAME code : tes3Codes)
        {
            const auto* coll = data.tes3CollectionFor(code);
            if (!coll)
                continue;
            for (int i = 0; i < coll->size(); ++i)
            {
                const Tes3Record& rec = coll->getRecord(i).get();
                addModelAndIconComponents(rec.components);
                for (const RawSubRecord& sub : rec.rawSubRecords)
                {
                    if (sub.name == NAME('MODL') || sub.name == NAME('ICON')
                        || (rec.code == NAME('SOUN') && sub.name == NAME('FNAM')))
                    {
                        const QString p = readZString(sub.data);
                        if (!p.isEmpty())
                            candidates.append(p);
                    }
                }
            }
        }
    }
    catch (const std::exception& e)
    {
        warnings.append(QStringLiteral("Asset dependency scan warning: %1").arg(QString::fromUtf8(e.what())));
    }

    // Supplement with starter meshes directory if present in sourceDataDir.
    const QDir srcDir(sourceDataDir);
    const QString starterMeshesDir = srcDir.filePath(QStringLiteral("meshes/openck_starter"));
    if (QDir(starterMeshesDir).exists())
    {
        QDirIterator it(starterMeshesDir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext())
        {
            it.next();
            candidates.append(srcDir.relativeFilePath(it.filePath()));
        }
    }

    return candidates;
}

#ifdef Q_OS_WIN

#pragma pack(push, 1)
struct IconDirHeader
{
    quint16 reserved;
    quint16 type;
    quint16 count;
};

struct IconDirEntryFile
{
    quint8 width;
    quint8 height;
    quint8 colorCount;
    quint8 reserved;
    quint16 planes;
    quint16 bitCount;
    quint32 bytesInRes;
    quint32 imageOffset;
};

struct GrpIconDirEntry
{
    quint8 width;
    quint8 height;
    quint8 colorCount;
    quint8 reserved;
    quint16 planes;
    quint16 bitCount;
    quint32 bytesInRes;
    quint16 id;
};
#pragma pack(pop)

static_assert(sizeof(IconDirHeader) == 6, "IconDirHeader must be 6 bytes");
static_assert(sizeof(IconDirEntryFile) == 16, "IconDirEntryFile must be 16 bytes");
static_assert(sizeof(GrpIconDirEntry) == 14, "GrpIconDirEntry must be 14 bytes");

struct IconFrame
{
    quint8 width = 0;
    quint8 height = 0;
    quint8 colorCount = 0;
    quint8 reserved = 0;
    quint16 planes = 1;
    quint16 bitCount = 32;
    QByteArray data;
};

quint16 readLe16(const char* p)
{
    quint16 v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

quint32 readLe32(const char* p)
{
    quint32 v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void writeLe16(QByteArray& out, quint16 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

void writeLe32(QByteArray& out, quint32 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

bool parseIcoFrames(const QString& iconPath, QVector<IconFrame>* framesOut, QString* warningOut)
{
    QFile file(iconPath);
    if (!file.open(QIODevice::ReadOnly))
    {
        if (warningOut)
            *warningOut = QStringLiteral("Failed to open icon file '%1' for embedding.").arg(iconPath);
        return false;
    }

    constexpr qint64 kMaxIconBytes = 32LL * 1024 * 1024;
    if (file.size() < static_cast<qint64>(sizeof(IconDirHeader)) || file.size() > kMaxIconBytes)
    {
        if (warningOut)
            *warningOut = QStringLiteral("Icon file '%1' is empty, truncated, or exceeds size limit.").arg(iconPath);
        return false;
    }

    const QByteArray bytes = file.readAll();
    if (bytes.size() < static_cast<int>(sizeof(IconDirHeader)))
    {
        if (warningOut)
            *warningOut = QStringLiteral("Icon file '%1' is truncated.").arg(iconPath);
        return false;
    }

    IconDirHeader header{};
    std::memcpy(&header, bytes.constData(), sizeof(header));
    if (header.reserved != 0 || header.type != 1 || header.count == 0 || header.count > 64)
    {
        if (warningOut)
            *warningOut = QStringLiteral("Icon file '%1' has an invalid ICO header.").arg(iconPath);
        return false;
    }

    const quint64 dirTableEnd = static_cast<quint64>(sizeof(IconDirHeader))
        + static_cast<quint64>(header.count) * static_cast<quint64>(sizeof(IconDirEntryFile));
    if (dirTableEnd > static_cast<quint64>(bytes.size()))
    {
        if (warningOut)
            *warningOut = QStringLiteral("Icon file '%1' directory table is truncated.").arg(iconPath);
        return false;
    }

    static const QByteArray kPngSig("\x89PNG\r\n\x1a\n", 8);
    QVector<IconFrame> frames;
    frames.reserve(header.count);

    for (quint16 i = 0; i < header.count; ++i)
    {
        IconDirEntryFile entry{};
        const char* entryPtr = bytes.constData() + sizeof(IconDirHeader) + i * sizeof(IconDirEntryFile);
        std::memcpy(&entry, entryPtr, sizeof(entry));

        if (entry.bytesInRes == 0
            || static_cast<quint64>(entry.imageOffset) < dirTableEnd
            || static_cast<quint64>(entry.imageOffset) + static_cast<quint64>(entry.bytesInRes)
                > static_cast<quint64>(bytes.size()))
        {
            if (warningOut)
            {
                *warningOut = QStringLiteral("Icon file '%1' contains an out-of-bounds image entry (#%2).")
                                  .arg(iconPath)
                                  .arg(i + 1);
            }
            return false;
        }

        IconFrame frame;
        frame.width = entry.width;
        frame.height = entry.height;
        frame.colorCount = entry.colorCount;
        frame.reserved = 0;
        frame.planes = entry.planes;
        frame.bitCount = entry.bitCount;
        frame.data = bytes.mid(static_cast<int>(entry.imageOffset), static_cast<int>(entry.bytesInRes));

        if (frame.data.startsWith(kPngSig))
        {
            if (frame.planes == 0)
                frame.planes = 1;
            if (frame.bitCount == 0)
                frame.bitCount = 32;
        }
        else if (frame.data.size() >= 40)
        {
            const quint32 biSize = readLe32(frame.data.constData());
            if (biSize < 40 || biSize > static_cast<quint32>(frame.data.size()))
            {
                if (warningOut)
                {
                    *warningOut = QStringLiteral("Icon file '%1' entry #%2 has a malformed DIB header.")
                                      .arg(iconPath)
                                      .arg(i + 1);
                }
                return false;
            }
            if (frame.planes == 0)
            {
                const quint16 biPlanes = readLe16(frame.data.constData() + 12);
                frame.planes = biPlanes != 0 ? biPlanes : 1;
            }
            if (frame.bitCount == 0)
            {
                const quint16 biBits = readLe16(frame.data.constData() + 14);
                frame.bitCount = biBits != 0 ? biBits : 32;
            }
        }
        else
        {
            if (warningOut)
            {
                *warningOut = QStringLiteral("Icon file '%1' entry #%2 is neither a valid PNG nor a valid DIB.")
                                  .arg(iconPath)
                                  .arg(i + 1);
            }
            return false;
        }

        frames.append(std::move(frame));
    }

    *framesOut = std::move(frames);
    return true;
}

bool buildDibFramesFromPng(const QString& iconPath, QVector<IconFrame>* framesOut, QString* warningOut)
{
    QImage src(iconPath);
    if (src.isNull() || src.width() <= 0 || src.height() <= 0)
    {
        if (warningOut)
            *warningOut = QStringLiteral("Failed to decode PNG icon '%1'.").arg(iconPath);
        return false;
    }

    static const int kSizes[] = { 16, 32, 48, 256 };
    QVector<IconFrame> frames;
    frames.reserve(4);

    for (int sz : kSizes)
    {
        QImage canvas(sz, sz, QImage::Format_ARGB32);
        canvas.fill(Qt::transparent);

        const QImage scaled = src.scaled(sz, sz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage((sz - scaled.width()) / 2, (sz - scaled.height()) / 2, scaled);
        painter.end();

        const int xorStride = sz * 4;
        const int andStride = ((sz + 31) / 32) * 4;
        const quint32 xorBytes = static_cast<quint32>(xorStride * sz);
        const quint32 andBytes = static_cast<quint32>(andStride * sz);

        QByteArray dib;
        dib.reserve(40 + static_cast<int>(xorBytes + andBytes));

        // BITMAPINFOHEADER (40 bytes)
        writeLe32(dib, 40u);                            // biSize
        writeLe32(dib, static_cast<quint32>(sz));       // biWidth
        writeLe32(dib, static_cast<quint32>(sz * 2));   // biHeight (XOR + AND)
        writeLe16(dib, 1u);                             // biPlanes
        writeLe16(dib, 32u);                            // biBitCount
        writeLe32(dib, 0u);                             // biCompression (BI_RGB)
        writeLe32(dib, xorBytes + andBytes);            // biSizeImage
        writeLe32(dib, 0u);                             // biXPelsPerMeter
        writeLe32(dib, 0u);                             // biYPelsPerMeter
        writeLe32(dib, 0u);                             // biClrUsed
        writeLe32(dib, 0u);                             // biClrImportant

        // Bottom-up 32-bit BGRA XOR mask
        QByteArray andMask(static_cast<int>(andBytes), '\0');
        for (int y = sz - 1; y >= 0; --y)
        {
            const int andRow = (sz - 1) - y;
            const QRgb* scan = reinterpret_cast<const QRgb*>(canvas.constScanLine(y));
            for (int x = 0; x < sz; ++x)
            {
                const QRgb px = scan[x];
                const char bgra[4] = {
                    static_cast<char>(qBlue(px)),
                    static_cast<char>(qGreen(px)),
                    static_cast<char>(qRed(px)),
                    static_cast<char>(qAlpha(px))
                };
                dib.append(bgra, 4);

                if (qAlpha(px) < 128)
                {
                    const int byteIdx = andRow * andStride + (x >> 3);
                    andMask[byteIdx] = static_cast<char>(
                        static_cast<unsigned char>(andMask[byteIdx]) | (0x80u >> (x & 7)));
                }
            }
        }

        dib.append(andMask);

        IconFrame frame;
        frame.width = (sz >= 256) ? 0 : static_cast<quint8>(sz);
        frame.height = (sz >= 256) ? 0 : static_cast<quint8>(sz);
        frame.colorCount = 0;
        frame.reserved = 0;
        frame.planes = 1;
        frame.bitCount = 32;
        frame.data = std::move(dib);
        frames.append(std::move(frame));
    }

    *framesOut = std::move(frames);
    return true;
}

#endif // Q_OS_WIN

} // namespace

QString GameExporter::slugify(const QString& title)
{
    QString out;
    bool prevUnderscore = false;
    for (QChar ch : title.toLower())
    {
        if (ch.isLetterOrNumber())
        {
            out.append(ch);
            prevUnderscore = false;
        }
        else if (!prevUnderscore && !out.isEmpty())
        {
            out.append(QLatin1Char('_'));
            prevUnderscore = true;
        }
    }
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("openck_game");
    return out;
}

bool GameExporter::isBlockedRetailPackageFile(const QString& fileName)
{
    const QString base = extractBaseName(fileName);
    if (base.isEmpty())
        return false;
    const QString lower = base.toLower();
    if (lower.endsWith(QStringLiteral(".bsa")) || lower.endsWith(QStringLiteral(".ba2")))
        return true;
    return GameOwnershipGuard::isReservedRetailMasterName(base);
}

bool GameExporter::embedWindowsExeIcon(const QString& exePath,
                                       const QString& iconPath,
                                       QString* warningOut)
{
    const QString trimmedExe = exePath.trimmed();
    const QString trimmedIcon = iconPath.trimmed();
    if (trimmedExe.isEmpty() || !QFileInfo::exists(trimmedExe))
    {
        if (warningOut)
            *warningOut = QStringLiteral("Cannot embed icon: executable '%1' not found.").arg(trimmedExe);
        return false;
    }
    if (trimmedIcon.isEmpty() || !QFileInfo::exists(trimmedIcon) || !QFileInfo(trimmedIcon).isFile())
    {
        if (warningOut)
            *warningOut = QStringLiteral("Cannot embed icon: icon file '%1' not found.").arg(trimmedIcon);
        return false;
    }

    const QString ext = QFileInfo(trimmedIcon).suffix().toLower();
    if (ext != QLatin1String("ico") && ext != QLatin1String("png"))
    {
        if (warningOut)
        {
            *warningOut = QStringLiteral("Cannot embed icon: unsupported extension '.%1' (expected .ico or .png).")
                              .arg(ext);
        }
        return false;
    }

#ifdef Q_OS_WIN
    QVector<IconFrame> frames;
    const bool parsed = (ext == QLatin1String("ico"))
        ? parseIcoFrames(trimmedIcon, &frames, warningOut)
        : buildDibFramesFromPng(trimmedIcon, &frames, warningOut);
    if (!parsed || frames.isEmpty())
        return false;

    const std::wstring exeWide = QDir::toNativeSeparators(trimmedExe).toStdWString();
    HANDLE hUpdate = BeginUpdateResourceW(exeWide.c_str(), FALSE);
    if (!hUpdate)
    {
        if (warningOut)
        {
            *warningOut = QStringLiteral("Failed to open PE resources in '%1' for icon embedding (Win32 error %2).")
                              .arg(trimmedExe)
                              .arg(GetLastError());
        }
        return false;
    }

    const WORD langId = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
    QByteArray groupDir;
    groupDir.reserve(static_cast<int>(sizeof(IconDirHeader) + frames.size() * sizeof(GrpIconDirEntry)));

    IconDirHeader grpHeader{};
    grpHeader.reserved = 0;
    grpHeader.type = 1;
    grpHeader.count = static_cast<quint16>(frames.size());
    groupDir.append(reinterpret_cast<const char*>(&grpHeader), sizeof(grpHeader));

    for (int i = 0; i < frames.size(); ++i)
    {
        const IconFrame& frame = frames.at(i);
        const quint16 iconId = static_cast<quint16>(i + 1);
        if (!UpdateResourceW(hUpdate,
                             RT_ICON,
                             MAKEINTRESOURCEW(iconId),
                             langId,
                             const_cast<char*>(frame.data.constData()),
                             static_cast<DWORD>(frame.data.size())))
        {
            const DWORD err = GetLastError();
            EndUpdateResourceW(hUpdate, TRUE);
            if (warningOut)
            {
                *warningOut = QStringLiteral("Failed to write RT_ICON #%1 into '%2' (Win32 error %3).")
                                  .arg(iconId)
                                  .arg(trimmedExe)
                                  .arg(err);
            }
            return false;
        }

        GrpIconDirEntry grpEntry{};
        grpEntry.width = frame.width;
        grpEntry.height = frame.height;
        grpEntry.colorCount = frame.colorCount;
        grpEntry.reserved = 0;
        grpEntry.planes = frame.planes;
        grpEntry.bitCount = frame.bitCount;
        grpEntry.bytesInRes = static_cast<quint32>(frame.data.size());
        grpEntry.id = iconId;
        groupDir.append(reinterpret_cast<const char*>(&grpEntry), sizeof(grpEntry));
    }

    if (!UpdateResourceW(hUpdate,
                         RT_GROUP_ICON,
                         MAKEINTRESOURCEW(1),
                         langId,
                         groupDir.data(),
                         static_cast<DWORD>(groupDir.size())))
    {
        const DWORD err = GetLastError();
        EndUpdateResourceW(hUpdate, TRUE);
        if (warningOut)
        {
            *warningOut = QStringLiteral("Failed to write RT_GROUP_ICON #1 into '%1' (Win32 error %2).")
                              .arg(trimmedExe)
                              .arg(err);
        }
        return false;
    }

    if (!EndUpdateResourceW(hUpdate, FALSE))
    {
        if (warningOut)
        {
            *warningOut = QStringLiteral("Failed to commit embedded icon resources to '%1' (Win32 error %2).")
                              .arg(trimmedExe)
                              .arg(GetLastError());
        }
        return false;
    }

    return true;
#else
    if (warningOut)
    {
        *warningOut = QStringLiteral(
            "Windows PE icon embedding is only supported on Windows builds; copied game_icon.%1 alongside the executable.")
                          .arg(ext);
    }
    return false;
#endif
}

GameExportResult GameExporter::exportGame(const GameExportOptions& options,
                                          const GameOwnershipGuard::InstallScannerFn& customScanner)
{
    GameExportResult result;

    // 1. Verify ownership FIRST before copying or loading any game assets.
    result.ownershipCheck = GameOwnershipGuard::verifyExecutionAllowed(options.pluginPath, customScanner);
    if (!result.ownershipCheck.allowed)
    {
        result.ok = false;
        result.error = result.ownershipCheck.reason;
        return result;
    }

    if (options.outputDir.trimmed().isEmpty())
    {
        result.ok = false;
        result.error = QStringLiteral("Output directory is empty.");
        return result;
    }

    const QFileInfo pluginFi(options.pluginPath);
    const QString pluginFileName = pluginFi.fileName();
    const QString sourceDataDir = !options.sourceDataDir.trimmed().isEmpty()
        ? QDir::cleanPath(options.sourceDataDir.trimmed())
        : pluginFi.absolutePath();

    const QString gameTitle = options.gameTitle.trimmed().isEmpty()
        ? pluginFi.completeBaseName()
        : options.gameTitle.trimmed();

    QString gameSlug = sanitizeExplicitSlug(options.gameSlug);
    if (gameSlug.isEmpty())
        gameSlug = slugify(gameTitle);

    // 2. Locate openck_engine.exe (zero-Qt runtime). Override is only for tests/custom builds.
    QString playerSrc = options.playerBinaryOverride.trimmed();
    if (playerSrc.isEmpty())
    {
        playerSrc = locateDefaultEngineBinary();
        if (playerSrc.isEmpty())
        {
            result.ok = false;
            result.error = QStringLiteral(
                "Standalone engine binary 'openck_engine.exe' not found beside openck.exe or in build output.");
            return result;
        }
    }

    const QFileInfo playerFi(playerSrc);
    if (!playerFi.exists() || !playerFi.isFile())
    {
        result.ok = false;
        result.error = QStringLiteral("Standalone engine binary not found at '%1'.").arg(playerSrc);
        return result;
    }

    const QString outputDirPath = QDir::cleanPath(options.outputDir.trimmed());
    const QString outputDataDirPath = QDir(outputDirPath).filePath(QStringLiteral("Data"));
    const QString outputSavesDirPath = QDir(outputDataDirPath).filePath(QStringLiteral("Saves"));

    if (!QDir().mkpath(outputDataDirPath) || !QDir().mkpath(outputSavesDirPath))
    {
        result.ok = false;
        result.error = QStringLiteral("Failed to create export directories under '%1'.").arg(outputDirPath);
        return result;
    }
    result.outputDir = outputDirPath;

    // Copy executable -> <outputDir>/<GameSlug>.exe and only clean non-Qt runtime DLLs.
    const QString exeDest = QDir(outputDirPath).filePath(gameSlug + QStringLiteral(".exe"));
    if (!copyFileOverwrite(playerFi.absoluteFilePath(), exeDest, &result.error))
    {
        result.ok = false;
        return result;
    }
    result.exePath = exeDest;

    copyEngineRuntimeDependencies(playerFi.absolutePath(), outputDirPath, result.warnings);

    QSet<QString> blockedSeenLower;
    auto recordBlocked = [&](const QString& rawName) {
        const QString base = extractBaseName(rawName);
        if (base.isEmpty())
            return;
        const QString key = base.toLower();
        if (!blockedSeenLower.contains(key))
        {
            blockedSeenLower.insert(key);
            result.blockedFiles.append(base);
            ++result.retailFilesBlocked;
        }
    };

    // 3. Copy plugin -> <outputDir>/Data/<pluginFileName> unless it is itself a reserved retail master.
    const bool pluginIsReservedRetail =
        GameOwnershipGuard::isReservedRetailMasterName(pluginFileName)
        || (!pluginFi.symLinkTarget().isEmpty()
            && GameOwnershipGuard::isReservedRetailMasterName(QFileInfo(pluginFi.symLinkTarget()).fileName()))
        || (!pluginFi.canonicalFilePath().isEmpty()
            && GameOwnershipGuard::isReservedRetailMasterName(QFileInfo(pluginFi.canonicalFilePath()).fileName()));
    if (pluginIsReservedRetail)
    {
        recordBlocked(pluginFileName);
        result.warnings.append(QStringLiteral(
            "Reserved retail master '%1' was not bundled; runtime will resolve it from the licensed local install.")
                                   .arg(pluginFileName));
    }
    else
    {
        const QString pluginDest = QDir(outputDataDirPath).filePath(pluginFileName);
        if (!copyFileOverwrite(pluginFi.absoluteFilePath(), pluginDest, &result.error))
        {
            result.ok = false;
            return result;
        }
        result.pluginDestPath = pluginDest;
    }

    // 3b. Copy optional creator-owned extra .esp/.esm mod plugins into <outputDir>/Data/.
    QStringList bundledMods;
    if (!options.modPlugins.isEmpty())
    {
        QSet<QString> seenModsLower;
        seenModsLower.insert(pluginFileName.toLower());

        for (const QString& rawModPath : options.modPlugins)
        {
            const QString modPath = rawModPath.trimmed();
            if (modPath.isEmpty())
                continue;

            const QFileInfo modFi(modPath);
            const QString modFileName = modFi.fileName();
            const QString modExt = modFi.suffix().toLower();

            if (!modFi.exists() || !modFi.isFile())
            {
                result.warnings.append(
                    QStringLiteral("Optional mod plugin not found at '%1'; skipping.").arg(modPath));
                continue;
            }
            if (modExt != QLatin1String("esp") && modExt != QLatin1String("esm"))
            {
                result.warnings.append(
                    QStringLiteral("Skipping unsupported mod plugin '%1' (expected .esp or .esm).").arg(modFileName));
                continue;
            }

            const bool modIsReservedRetail =
                isBlockedRetailPackageFile(modFileName)
                || (!modFi.symLinkTarget().isEmpty()
                    && isBlockedRetailPackageFile(QFileInfo(modFi.symLinkTarget()).fileName()))
                || (!modFi.canonicalFilePath().isEmpty()
                    && isBlockedRetailPackageFile(QFileInfo(modFi.canonicalFilePath()).fileName()));
            if (modIsReservedRetail)
            {
                recordBlocked(modFileName);
                result.warnings.append(QStringLiteral(
                    "Reserved retail master '%1' was blocked and not bundled as a mod plugin.")
                                           .arg(modFileName));
                continue;
            }

            const QString modKey = modFileName.toLower();
            if (seenModsLower.contains(modKey))
                continue;

            const GameOwnershipGuard::OwnershipCheckResult modCheck =
                GameOwnershipGuard::verifyExecutionAllowed(modPath, customScanner);
            if (!modCheck.allowed)
            {
                result.ok = false;
                result.error = QStringLiteral("Mod plugin '%1' blocked by ownership guard: %2")
                                   .arg(modFileName, modCheck.reason);
                return result;
            }

            const QString modDest = QDir(outputDataDirPath).filePath(modFileName);
            if (!copyFileOverwrite(modFi.absoluteFilePath(), modDest, &result.error))
            {
                result.ok = false;
                return result;
            }

            seenModsLower.insert(modKey);
            bundledMods.append(modFileName);
        }
    }

    // 3c. Copy optional branding assets (icon & splash image) into <outputDir>/.
    const QString iconFileName = copyOptionalBrandingFile(
        options.iconPath,
        outputDirPath,
        QStringLiteral("game_icon"),
        { QStringLiteral("ico"), QStringLiteral("png") },
        QStringLiteral("custom icon"),
        result.warnings);
    const QString splashFileName = copyOptionalBrandingFile(
        options.splashPath,
        outputDirPath,
        QStringLiteral("splash"),
        { QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg") },
        QStringLiteral("splash image"),
        result.warnings);
    if (!iconFileName.isEmpty())
    {
        QString embedWarn;
        if (!embedWindowsExeIcon(exeDest, QDir(outputDirPath).filePath(iconFileName), &embedWarn)
            && !embedWarn.isEmpty())
        {
            result.warnings.append(embedWarn);
        }
    }

    // 4 & 5. Audit & bundle loose assets (if enabled), and detect game schema.
    GameFormat::Game detectedGame = GameFormat::Game::Unknown;
    const GameOwnershipGuard::PluginInspection headerInfo =
        GameOwnershipGuard::inspectPluginDependencies(options.pluginPath);
    if (headerInfo.readable)
        detectedGame = headerInfo.detectedFormat;

    if (options.bundleAssets)
    {
        // Audit top-level files in sourceDataDir first.
        const QDir srcDir(sourceDataDir);
        if (srcDir.exists())
        {
            const QFileInfoList topFiles = srcDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
            for (const QFileInfo& fi : topFiles)
            {
                if (isBlockedRetailPackageFile(fi.fileName()))
                    recordBlocked(fi.fileName());
            }
        }

        const QStringList candidates = collectPluginAssetCandidates(
            options.pluginPath, sourceDataDir, &detectedGame, result.warnings);

        QSet<QString> copiedLower;
        QSet<QString> missingLower;

        for (const QString& rawCandidate : candidates)
        {
            const QString relPath = normalizeRelativeAssetPath(rawCandidate);
            if (relPath.isEmpty())
                continue;

            if (isBlockedRetailPackageFile(relPath))
            {
                recordBlocked(relPath);
                continue;
            }

            if (!isSafeRelativeSubPath(relPath))
            {
                result.warnings.append(QStringLiteral("Rejected unsafe asset path '%1'.").arg(rawCandidate));
                continue;
            }

            const QString srcAsset = QDir(sourceDataDir).absoluteFilePath(relPath);
            if (!isInsideDirectory(sourceDataDir, srcAsset))
            {
                result.warnings.append(QStringLiteral("Rejected out-of-root asset path '%1'.").arg(rawCandidate));
                continue;
            }

            const QString key = relPath.toLower();
            if (copiedLower.contains(key))
                continue;

            const QFileInfo srcFi(srcAsset);
            if (!srcFi.exists() || !srcFi.isFile())
            {
                if (!missingLower.contains(key))
                {
                    missingLower.insert(key);
                    result.missingAssets.append(relPath);
                }
                continue;
            }

            const QString dstAsset = QDir(outputDataDirPath).absoluteFilePath(relPath);
            if (!isInsideDirectory(outputDataDirPath, dstAsset))
            {
                result.warnings.append(QStringLiteral("Rejected unsafe destination asset path '%1'.").arg(relPath));
                continue;
            }

            QString copyErr;
            if (!copyFileOverwrite(srcAsset, dstAsset, &copyErr))
            {
                result.warnings.append(copyErr);
                continue;
            }

            copiedLower.insert(key);
            ++result.assetsCopied;
        }

        // Also bundle creator-authored compiled Papyrus scripts (.pex) and optional sources (.psc).
        const QString scriptsDir = srcDir.filePath(QStringLiteral("Scripts"));
        if (QDir(scriptsDir).exists())
        {
            QDirIterator sIt(scriptsDir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (sIt.hasNext())
            {
                sIt.next();
                const QFileInfo sfi = sIt.fileInfo();
                if (sfi.isSymLink())
                    continue;
                const QString ext = sfi.suffix().toLower();
                if (ext != QLatin1String("pex") && ext != QLatin1String("psc"))
                    continue;
                if (isBlockedRetailPackageFile(sfi.fileName()))
                    continue;
                const QString rel = srcDir.relativeFilePath(sfi.absoluteFilePath());
                const QString key = rel.toLower();
                if (copiedLower.contains(key))
                    continue;
                const QString dstScript = QDir(outputDataDirPath).filePath(rel);
                QString copyErr;
                if (!copyFileOverwrite(sfi.absoluteFilePath(), dstScript, &copyErr))
                {
                    result.warnings.append(copyErr);
                    continue;
                }
                copiedLower.insert(key);
                ++result.assetsCopied;
            }
        }

        // Also bundle creator-authored Lua scripts (*.lua), preserving relative paths.
        QDirIterator luaIt(srcDir.absolutePath(), QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (luaIt.hasNext())
        {
            luaIt.next();
            const QFileInfo lfi = luaIt.fileInfo();
            if (lfi.isSymLink())
                continue;
            if (lfi.suffix().toLower() != QLatin1String("lua"))
                continue;
            if (isBlockedRetailPackageFile(lfi.fileName()))
                continue;
            const QString rel = srcDir.relativeFilePath(lfi.absoluteFilePath());
            const QString key = rel.toLower();
            if (copiedLower.contains(key))
                continue;
            const QString dstScript = QDir(outputDataDirPath).filePath(rel);
            QString copyErr;
            if (!copyFileOverwrite(lfi.absoluteFilePath(), dstScript, &copyErr))
            {
                result.warnings.append(copyErr);
                continue;
            }
            copiedLower.insert(key);
            ++result.assetsCopied;
        }
    }

    // Post-copy verification: guarantee 0 .bsa, 0 .ba2, and 0 reserved retail masters exist in <outputDir>/Data/.
    {
        QDirIterator verifyIt(outputDataDirPath, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (verifyIt.hasNext())
        {
            verifyIt.next();
            const QString fname = verifyIt.fileName();
            if (isBlockedRetailPackageFile(fname))
            {
                QFile::remove(verifyIt.filePath());
                result.ok = false;
                result.error = QStringLiteral(
                    "Post-export verification failed: prohibited retail package '%1' found in exported Data directory.")
                                   .arg(fname);
                return result;
            }
        }
    }

    // Post-copy verification: zero Qt runtime DLLs/plugin dirs or software GL DLLs in the exported folder.
    {
        QDirIterator verifyQt(outputDirPath, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (verifyQt.hasNext())
        {
            verifyQt.next();
            if (isProhibitedQtArtifactFile(verifyQt.fileName()))
            {
                result.ok = false;
                result.error = QStringLiteral(
                    "Post-export verification failed: prohibited Qt/software GL runtime '%1' found in exported game folder. Choose an empty output folder.")
                                   .arg(verifyQt.filePath());
                return result;
            }
        }
        QDirIterator verifyQtDirs(outputDirPath, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (verifyQtDirs.hasNext())
        {
            verifyQtDirs.next();
            if (isProhibitedQtPluginDirName(verifyQtDirs.fileName()))
            {
                result.ok = false;
                result.error = QStringLiteral(
                    "Post-export verification failed: prohibited Qt plugin directory '%1' found in exported game folder. Choose an empty output folder.")
                                   .arg(verifyQtDirs.filePath());
                return result;
            }
        }
    }

    // 4. Write <outputDir>/game.json
    const bool requiresRetail =
        (result.ownershipCheck.requirement == GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    const QString schemaName = canonicalSchemaName(options.schemaName, detectedGame);

    QJsonObject jsonObj;
    jsonObj.insert(QStringLiteral("formatVersion"), 1);
    jsonObj.insert(QStringLiteral("title"), gameTitle);
    jsonObj.insert(QStringLiteral("slug"), gameSlug);
    jsonObj.insert(QStringLiteral("author"), options.author.trimmed());
    jsonObj.insert(QStringLiteral("version"),
                   options.version.trimmed().isEmpty() ? QStringLiteral("1.0.0") : options.version.trimmed());
    jsonObj.insert(QStringLiteral("plugin"), pluginFileName);
    jsonObj.insert(QStringLiteral("dataDir"), QStringLiteral("Data"));
    jsonObj.insert(QStringLiteral("startCell"), options.startCell.trimmed());
    jsonObj.insert(QStringLiteral("schema"), schemaName);
    jsonObj.insert(QStringLiteral("requiresRetailOwnership"), requiresRetail);
    jsonObj.insert(QStringLiteral("requiredRetailMaster"),
                   requiresRetail ? result.ownershipCheck.matchedRetailMaster : QString());
    jsonObj.insert(QStringLiteral("windowWidth"), 1280);
    jsonObj.insert(QStringLiteral("windowHeight"), 720);
    jsonObj.insert(QStringLiteral("genre"), normalizeGenre(options.genre));
    if (!iconFileName.isEmpty())
        jsonObj.insert(QStringLiteral("icon"), iconFileName);
    if (!splashFileName.isEmpty())
        jsonObj.insert(QStringLiteral("splash"), splashFileName);
    if (!bundledMods.isEmpty())
        jsonObj.insert(QStringLiteral("mods"), QJsonArray::fromStringList(bundledMods));

    const QString gameJsonPath = QDir(outputDirPath).filePath(QStringLiteral("game.json"));
    {
        QFile jf(gameJsonPath);
        if (!jf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        {
            result.ok = false;
            result.error = QStringLiteral("Failed to write '%1'.").arg(gameJsonPath);
            return result;
        }
        const QByteArray jsonBytes = QJsonDocument(jsonObj).toJson(QJsonDocument::Indented);
        if (jf.write(jsonBytes) != jsonBytes.size())
        {
            result.ok = false;
            result.error = QStringLiteral("Incomplete write to '%1'.").arg(gameJsonPath);
            return result;
        }
    }
    result.gameJsonPath = gameJsonPath;

    // 6. Optional portable ZIP archive.
    if (options.createPortableZip)
    {
        const QString zipPath = QDir(outputDirPath).filePath(gameSlug + QStringLiteral("_portable.zip"));
        if (QFile::exists(zipPath))
            QFile::remove(zipPath);

        ZipWriter zip;
        if (!zip.open(zipPath))
        {
            result.ok = false;
            result.error = QStringLiteral("Failed to create portable zip '%1'.").arg(zipPath);
            return result;
        }

        QString cleanZip = QDir::cleanPath(QFileInfo(zipPath).absoluteFilePath());
#ifdef _WIN32
        cleanZip = cleanZip.toLower();
#endif
        const QDir outRoot(outputDirPath);
        QDirIterator zipIt(outputDirPath, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (zipIt.hasNext())
        {
            zipIt.next();
            QString cleanEntry = QDir::cleanPath(zipIt.fileInfo().absoluteFilePath());
#ifdef _WIN32
            cleanEntry = cleanEntry.toLower();
#endif
            if (cleanEntry == cleanZip)
                continue;
            if (isBlockedRetailPackageFile(zipIt.fileName()))
                continue;

            QString rel = outRoot.relativeFilePath(zipIt.filePath());
            rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (!zip.addFileFromDisk(zipIt.filePath(), rel))
            {
                zip.close();
                result.ok = false;
                result.error = QStringLiteral("Failed to add '%1' to portable zip.").arg(rel);
                return result;
            }
        }
        zip.close();
        result.portableZipPath = zipPath;
    }

    LOG_INFO(QStringLiteral("GameExporter: exported '%1' to '%2' (assetsCopied=%3, retailBlocked=%4)")
                 .arg(gameTitle, outputDirPath)
                 .arg(result.assetsCopied)
                 .arg(result.retailFilesBlocked));

    result.ok = true;
    return result;
}
