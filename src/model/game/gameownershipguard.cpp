#include "gameownershipguard.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QXmlStreamReader>

#include <cstring>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace
{

QString normalizeBaseName(const QString& fileName)
{
    QString normalized = fileName;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = normalized.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0)
        normalized = normalized.mid(slash + 1);
    return normalized.trimmed().toLower();
}

QString normalizeDirPath(const QString& path)
{
    if (path.isEmpty())
        return QString();
    QString raw = path.trimmed();
    if (raw.startsWith(QStringLiteral("\\\\?\\UNC\\"), Qt::CaseInsensitive)
        || raw.startsWith(QStringLiteral("//?/UNC/"), Qt::CaseInsensitive))
    {
        raw = QStringLiteral("//") + raw.mid(8);
    }
    else if (raw.startsWith(QStringLiteral("\\\\?\\")) || raw.startsWith(QStringLiteral("//?/")))
    {
        raw = raw.mid(4);
    }
    QString clean = QDir::cleanPath(QDir::fromNativeSeparators(raw));
    while (clean.endsWith(QLatin1Char('/')) && clean.size() > 3)
        clean.chop(1);
#ifdef _WIN32
    clean = clean.toLower();
#endif
    return clean;
}

bool pathsMatchOrRelated(const QString& a, const QString& b)
{
    const QString na = normalizeDirPath(a);
    const QString nb = normalizeDirPath(b);
    if (na.isEmpty() || nb.isEmpty())
        return false;
    if (na == nb)
        return true;
    if (na.startsWith(nb + QLatin1Char('/')) || nb.startsWith(na + QLatin1Char('/')))
        return true;
    return false;
}

quint16 readU16LE(const uchar* p)
{
    return static_cast<quint16>(p[0]) | (static_cast<quint16>(p[1]) << 8);
}

quint32 readU32LE(const uchar* p)
{
    return static_cast<quint32>(p[0])
        | (static_cast<quint32>(p[1]) << 8)
        | (static_cast<quint32>(p[2]) << 16)
        | (static_cast<quint32>(p[3]) << 24);
}

const QHash<QString, GameId>& reservedMasterTable()
{
    static const QHash<QString, GameId> table = {
        // Morrowind
        { QStringLiteral("morrowind.esm"), Game_Morrowind },
        { QStringLiteral("tribunal.esm"), Game_Morrowind },
        { QStringLiteral("bloodmoon.esm"), Game_Morrowind },
        // Oblivion
        { QStringLiteral("oblivion.esm"), Game_Oblivion },
        { QStringLiteral("dlcshiveringisles.esp"), Game_Oblivion },
        { QStringLiteral("knights.esp"), Game_Oblivion },
        // Skyrim (LE/SE/AE)
        { QStringLiteral("skyrim.esm"), Game_Skyrim },
        { QStringLiteral("update.esm"), Game_Skyrim },
        { QStringLiteral("dawnguard.esm"), Game_Skyrim },
        { QStringLiteral("hearthfires.esm"), Game_Skyrim },
        { QStringLiteral("dragonborn.esm"), Game_Skyrim },
        // Fallout 3
        { QStringLiteral("fallout3.esm"), Game_Fallout3 },
        { QStringLiteral("anchorage.esm"), Game_Fallout3 },
        { QStringLiteral("thepitt.esm"), Game_Fallout3 },
        { QStringLiteral("brokensteel.esm"), Game_Fallout3 },
        { QStringLiteral("pointlookout.esm"), Game_Fallout3 },
        { QStringLiteral("zeta.esm"), Game_Fallout3 },
        // Fallout: New Vegas
        { QStringLiteral("falloutnv.esm"), Game_FalloutNewVegas },
        { QStringLiteral("deadmoney.esm"), Game_FalloutNewVegas },
        { QStringLiteral("honesthearts.esm"), Game_FalloutNewVegas },
        { QStringLiteral("oldworldblues.esm"), Game_FalloutNewVegas },
        { QStringLiteral("lonesomeroad.esm"), Game_FalloutNewVegas },
        { QStringLiteral("gunrunnersarsenal.esm"), Game_FalloutNewVegas },
        // Fallout 4
        { QStringLiteral("fallout4.esm"), Game_Fallout4 },
        { QStringLiteral("dlcrobot.esm"), Game_Fallout4 },
        { QStringLiteral("dlcworkshop01.esm"), Game_Fallout4 },
        { QStringLiteral("dlcworkshop02.esm"), Game_Fallout4 },
        { QStringLiteral("dlcworkshop03.esm"), Game_Fallout4 },
        { QStringLiteral("dlccoast.esm"), Game_Fallout4 },
        { QStringLiteral("dlcnukaworld.esm"), Game_Fallout4 },
        // Starfield
        { QStringLiteral("starfield.esm"), Game_Starfield },
        { QStringLiteral("shatteredspace.esm"), Game_Starfield },
        { QStringLiteral("oldmars.esm"), Game_Starfield },
        { QStringLiteral("constellation.esm"), Game_Starfield },
        { QStringLiteral("sfbgs003.esm"), Game_Starfield },
        { QStringLiteral("sfbgs004.esm"), Game_Starfield },
        { QStringLiteral("sfbgs006.esm"), Game_Starfield },
        { QStringLiteral("sfbgs007.esm"), Game_Starfield },
        { QStringLiteral("sfbgs008.esm"), Game_Starfield },
    };
    return table;
}

QStringList expectedExeNames(GameId gameId)
{
    switch (gameId)
    {
    case Game_Morrowind:
        return { QStringLiteral("Morrowind.exe") };
    case Game_Oblivion:
        return { QStringLiteral("Oblivion.exe"),
                 QStringLiteral("OblivionRemastered-Win64-Shipping.exe"),
                 QStringLiteral("OblivionRemastered.exe") };
    case Game_Skyrim:
        return { QStringLiteral("TESV.exe"), QStringLiteral("SkyrimSE.exe") };
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition:
        return { QStringLiteral("SkyrimSE.exe"), QStringLiteral("TESV.exe") };
    case Game_Fallout3:
        return { QStringLiteral("Fallout3.exe") };
    case Game_FalloutNewVegas:
        return { QStringLiteral("FalloutNV.exe") };
    case Game_Fallout4:
        return { QStringLiteral("Fallout4.exe") };
    case Game_Starfield:
        return { QStringLiteral("Starfield.exe") };
    default:
        return {};
    }
}

QString expectedPrimaryMaster(GameId gameId)
{
    switch (gameId)
    {
    case Game_Morrowind:
        return QStringLiteral("Morrowind.esm");
    case Game_Oblivion:
        return QStringLiteral("Oblivion.esm");
    case Game_Skyrim:
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition:
        return QStringLiteral("Skyrim.esm");
    case Game_Fallout3:
        return QStringLiteral("Fallout3.esm");
    case Game_FalloutNewVegas:
        return QStringLiteral("FalloutNV.esm");
    case Game_Fallout4:
        return QStringLiteral("Fallout4.esm");
    case Game_Starfield:
        return QStringLiteral("Starfield.esm");
    default:
        return QString();
    }
}

QString findFileCaseInsensitive(const QString& dirPath, const QString& fileName)
{
    if (dirPath.isEmpty() || fileName.isEmpty())
        return QString();
    const QDir dir(dirPath);
    if (!dir.exists())
        return QString();
    const QString direct = dir.filePath(fileName);
    if (QFileInfo::exists(direct))
        return direct;
    const QString targetLower = fileName.toLower();
    const QStringList entries = dir.entryList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QString& entry : entries)
    {
        if (entry.toLower() == targetLower)
            return dir.filePath(entry);
    }
    return QString();
}

bool fileExistsCaseInsensitive(const QString& dirPath, const QString& fileName)
{
    return !findFileCaseInsensitive(dirPath, fileName).isEmpty();
}

bool appxManifestMatchesPackage(const QString& dirPath, const QString& pkgFullName)
{
    if (dirPath.isEmpty() || pkgFullName.isEmpty())
        return false;
    const QString expectedName = pkgFullName.section(QLatin1Char('_'), 0, 0).trimmed();
    if (expectedName.isEmpty())
        return false;

    const QString manifestPath = findFileCaseInsensitive(dirPath, QStringLiteral("appxmanifest.xml"));
    if (manifestPath.isEmpty())
        return false;

    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QXmlStreamReader xml(&file);
    while (!xml.atEnd())
    {
        const QXmlStreamReader::TokenType token = xml.readNext();
        if (token == QXmlStreamReader::StartElement && xml.name() == QLatin1String("Identity"))
        {
            const QString idName = xml.attributes().value(QLatin1String("Name")).toString().trimmed();
            if (!idName.isEmpty() && idName.compare(expectedName, Qt::CaseInsensitive) == 0)
                return true;
            break;
        }
    }
    return false;
}

bool hasRetailExecutable(GameId gameId, const QString& programDir, const QString& dataPath)
{
    const QStringList exes = expectedExeNames(gameId);
    if (exes.isEmpty())
        return false;
    QStringList searchDirs;
    if (!programDir.isEmpty())
        searchDirs.append(programDir);
    if (!dataPath.isEmpty())
    {
        const QString parentDir = QDir::cleanPath(QDir(dataPath).filePath(QStringLiteral("..")));
        if (!parentDir.isEmpty() && !searchDirs.contains(parentDir))
            searchDirs.append(parentDir);
    }
    for (const QString& dir : searchDirs)
    {
        for (const QString& exe : exes)
        {
            if (fileExistsCaseInsensitive(dir, exe))
                return true;
        }
    }
    return false;
}

bool hasPrimaryMaster(GameId gameId, const QString& dataPath)
{
    const QString master = expectedPrimaryMaster(gameId);
    return fileExistsCaseInsensitive(dataPath, master);
}

bool gameIdSatisfies(GameId installed, GameId required)
{
    if (required == Game_None)
        return true;
    if (installed == required)
        return true;
    if (required == Game_Skyrim)
    {
        return installed == Game_Skyrim
            || installed == Game_SkyrimSpecialEdition
            || installed == Game_SkyrimAnniversaryEdition;
    }
    return false;
}

QVector<int> steamAppIdsForGame(GameId gameId)
{
    switch (gameId)
    {
    case Game_Morrowind:
        return { 22320 };
    case Game_Oblivion:
        return { 22330, 900883 };
    case Game_Skyrim:
        return { 72850, 489830, 611670 };
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition:
        return { 489830, 611670, 72850 };
    case Game_Fallout3:
        return { 22300, 22370 };
    case Game_FalloutNewVegas:
        return { 22380, 22490 };
    case Game_Fallout4:
        return { 377160, 611660 };
    case Game_Starfield:
        return { 1716740 };
    default:
        return {};
    }
}

GameId gameIdForSteamAppId(int appId)
{
    switch (appId)
    {
    case 22320: return Game_Morrowind;
    case 22330:
    case 900883: return Game_Oblivion;
    case 72850: return Game_Skyrim;
    case 489830:
    case 611670: return Game_SkyrimSpecialEdition;
    case 22300:
    case 22370: return Game_Fallout3;
    case 22380:
    case 22490: return Game_FalloutNewVegas;
    case 377160:
    case 611660: return Game_Fallout4;
    case 1716740: return Game_Starfield;
    default: return Game_None;
    }
}

struct VerifiedSourceEntry
{
    GameId gameId = Game_None;
    QString installPath;
    QString displayName;
    QString source;
};

QStringList collectSteamLibraryRoots()
{
    QStringList roots;
    QSet<QString> seen;
    auto addRoot = [&](const QString& rawPath) {
        const QString norm = normalizeDirPath(rawPath);
        if (!norm.isEmpty() && !seen.contains(norm) && QDir(rawPath).exists())
        {
            seen.insert(norm);
            roots.append(QDir::cleanPath(QDir::fromNativeSeparators(rawPath)));
        }
    };

#ifdef _WIN32
    QStringList steamBases;
    {
        QSettings hkcu(QStringLiteral("HKEY_CURRENT_USER\\Software\\Valve\\Steam"), QSettings::NativeFormat);
        const QString p = hkcu.value(QStringLiteral("SteamPath")).toString();
        if (!p.isEmpty())
            steamBases.append(p);
    }
    {
        QSettings hklmWow(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Valve\\Steam"), QSettings::NativeFormat);
        const QString p = hklmWow.value(QStringLiteral("InstallPath")).toString();
        if (!p.isEmpty())
            steamBases.append(p);
    }
    {
        QSettings hklm(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Valve\\Steam"), QSettings::NativeFormat);
        const QString p = hklm.value(QStringLiteral("InstallPath")).toString();
        if (!p.isEmpty())
            steamBases.append(p);
    }

    const QRegularExpression pathRx(QStringLiteral("\"path\"\\s+\"([^\"]+)\""));
    for (const QString& base : steamBases)
    {
        addRoot(base);
        const QString vdfPath = QDir(base).filePath(QStringLiteral("steamapps/libraryfolders.vdf"));
        QFile vdf(vdfPath);
        if (!vdf.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString content = QString::fromUtf8(vdf.readAll());
        auto it = pathRx.globalMatch(content);
        while (it.hasNext())
        {
            const auto match = it.next();
            QString libPath = match.captured(1);
            libPath.replace(QStringLiteral("\\\\"), QStringLiteral("/"));
            addRoot(libPath);
        }
    }
#endif
    return roots;
}

QVector<VerifiedSourceEntry> scanSteamInstalls()
{
    QVector<VerifiedSourceEntry> out;
    const QStringList libRoots = collectSteamLibraryRoots();
    static const int kAllAppIds[] = {
        22320, 22330, 900883, 72850, 489830, 611670,
        22300, 22370, 22380, 22490, 377160, 611660, 1716740
    };
    const QRegularExpression installDirRx(QStringLiteral("\"installdir\"\\s+\"([^\"]+)\""));
    const QRegularExpression stateFlagsRx(QStringLiteral("\"StateFlags\"\\s+\"([0-9]+)\""));
    const QRegularExpression nameRx(QStringLiteral("\"name\"\\s+\"([^\"]+)\""));

    for (const QString& root : libRoots)
    {
        const QDir steamApps(QDir(root).filePath(QStringLiteral("steamapps")));
        if (!steamApps.exists())
            continue;
        for (int appId : kAllAppIds)
        {
            const QString acfPath = steamApps.filePath(QStringLiteral("appmanifest_%1.acf").arg(appId));
            QFile acf(acfPath);
            if (!acf.open(QIODevice::ReadOnly | QIODevice::Text))
                continue;
            const QString text = QString::fromUtf8(acf.readAll());
            const auto dirMatch = installDirRx.match(text);
            const auto flagMatch = stateFlagsRx.match(text);
            if (!dirMatch.hasMatch() || !flagMatch.hasMatch())
                continue;
            const quint32 stateFlags = flagMatch.captured(1).toUInt();
            if ((stateFlags & 4u) == 0u)
                continue;
            const QString installSub = dirMatch.captured(1).trimmed();
            if (installSub.isEmpty())
                continue;
            const QString fullInstall = steamApps.filePath(QStringLiteral("common/") + installSub);
            if (!QDir(fullInstall).exists())
                continue;
            const auto nameMatch = nameRx.match(text);
            VerifiedSourceEntry entry;
            entry.gameId = gameIdForSteamAppId(appId);
            entry.installPath = fullInstall;
            entry.displayName = nameMatch.hasMatch() ? nameMatch.captured(1) : FilePaths::gameName(entry.gameId);
            entry.source = QStringLiteral("Steam");
            out.append(entry);
        }
    }
    return out;
}

bool matchRegistryChildPaths(const QString& rootKey,
                             const QStringList& pathKeys,
                             const QString& programDir,
                             const QString& dataPath)
{
#ifdef _WIN32
    QSettings reg(rootKey, QSettings::NativeFormat);
    const QStringList groups = reg.childGroups();
    const QString dataParent = dataPath.isEmpty()
        ? QString()
        : QDir::cleanPath(QDir(dataPath).filePath(QStringLiteral("..")));
    for (const QString& grp : groups)
    {
        reg.beginGroup(grp);
        for (const QString& key : pathKeys)
        {
            QString val = reg.value(key).toString().trimmed();
            if (val.isEmpty())
                continue;
            if (key == QLatin1String("DisplayIcon"))
            {
                val = val.split(QLatin1Char(',')).first().remove(QLatin1Char('"')).trimmed();
                if (val.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
                    val = QFileInfo(val).absolutePath();
                else
                    val.clear();
            }
            if (!val.isEmpty()
                && (pathsMatchOrRelated(val, programDir) || pathsMatchOrRelated(val, dataParent)))
            {
                reg.endGroup();
                return true;
            }
        }
        reg.endGroup();
    }
#else
    Q_UNUSED(rootKey);
    Q_UNUSED(pathKeys);
    Q_UNUSED(programDir);
    Q_UNUSED(dataPath);
#endif
    return false;
}

bool hasGogProvenance(const QString& programDir, const QString& dataPath)
{
    const QStringList keys = { QStringLiteral("path"), QStringLiteral("PATH") };
    return matchRegistryChildPaths(
               QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\GOG.com\\Games"),
               keys, programDir, dataPath)
        || matchRegistryChildPaths(
               QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\GOG.com\\Games"),
               keys, programDir, dataPath);
}

bool xboxPackageMatchesGame(const QString& pkgName, const QString& displayName, GameId gameId)
{
    const QString combined = (pkgName + QLatin1Char(' ') + displayName).toLower();
    switch (gameId)
    {
    case Game_Morrowind:
        return combined.contains(QStringLiteral("morrowind"));
    case Game_Oblivion:
        return combined.contains(QStringLiteral("oblivion")) || combined.contains(QStringLiteral("projectaltar"));
    case Game_Skyrim:
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition:
        return combined.contains(QStringLiteral("skyrim"));
    case Game_Fallout3:
        return combined.contains(QStringLiteral("fallout3")) || combined.contains(QStringLiteral("fallout 3"));
    case Game_FalloutNewVegas:
        return combined.contains(QStringLiteral("falloutnv")) || combined.contains(QStringLiteral("new vegas"));
    case Game_Fallout4:
        return combined.contains(QStringLiteral("fallout4")) || combined.contains(QStringLiteral("fallout 4"));
    case Game_Starfield:
        return combined.contains(QStringLiteral("starfield")) || combined.contains(QStringLiteral("projectgold"));
    default:
        return false;
    }
}

bool hasXboxProvenance(GameId gameId, const QString& programDir, const QString& dataPath)
{
#ifdef _WIN32
    const QString dataParent = dataPath.isEmpty()
        ? QString()
        : QDir::cleanPath(QDir(dataPath).filePath(QStringLiteral("..")));
    const QStringList appModelRoots = {
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages"),
        QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\PackageRepository\\Packages")
    };
    for (const QString& rootKey : appModelRoots)
    {
        QSettings reg(rootKey, QSettings::NativeFormat);
        const QStringList groups = reg.childGroups();
        for (const QString& grp : groups)
        {
            reg.beginGroup(grp);
            const QString pkgRoot = reg.value(QStringLiteral("PackageRootFolder")).toString().trimmed();
            const QString pathVal = reg.value(QStringLiteral("Path")).toString().trimmed();
            const QString displayName = reg.value(QStringLiteral("DisplayName")).toString().trimmed();
            reg.endGroup();

            const QString effectivePkgPath = !pkgRoot.isEmpty() ? pkgRoot : pathVal;
            if (effectivePkgPath.isEmpty())
                continue;

            if (pathsMatchOrRelated(effectivePkgPath, programDir)
                || pathsMatchOrRelated(effectivePkgPath, dataParent))
            {
                return true;
            }
            if (effectivePkgPath.contains(QStringLiteral("WindowsApps"), Qt::CaseInsensitive)
                && xboxPackageMatchesGame(grp, displayName, gameId)
                && QFileInfo::exists(effectivePkgPath))
            {
                const bool manifestMatches =
                    appxManifestMatchesPackage(programDir, grp)
                    || appxManifestMatchesPackage(dataParent, grp);

                // 1. Check GamingServices\PackageRepository\Package mutable/root location.
                {
                    QSettings gs(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\GamingServices\\PackageRepository\\Package"),
                                 QSettings::NativeFormat);
                    const QStringList gsPkgs = gs.childGroups();
                    for (const QString& gpkg : gsPkgs)
                    {
                        if (!xboxPackageMatchesGame(gpkg, QString(), gameId))
                            continue;
                        gs.beginGroup(gpkg);
                        for (const QString& sub : gs.childGroups())
                        {
                            gs.beginGroup(sub);
                            const QString mut = gs.value(QStringLiteral("MutableLocation")).toString().trimmed();
                            const QString root = gs.value(QStringLiteral("Root")).toString().trimmed();
                            gs.endGroup();
                            if (pathsMatchOrRelated(mut, programDir) || pathsMatchOrRelated(mut, dataParent)
                                || pathsMatchOrRelated(root, programDir) || pathsMatchOrRelated(root, dataParent))
                            {
                                gs.endGroup();
                                return true;
                            }
                        }
                        gs.endGroup();
                    }
                }

                // 2. Check GamingServices\PackageRepository\Root (2-level scan, plus 3-level fallback).
                {
                    QSettings gsRoot(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\GamingServices\\PackageRepository\\Root"),
                                     QSettings::NativeFormat);
                    auto checkRootLeaf = [&](QSettings& settings) -> bool {
                        const QString mut = settings.value(QStringLiteral("MutableLocation")).toString().trimmed();
                        const QString root = settings.value(QStringLiteral("Root")).toString().trimmed();
                        const QString pkgVal = settings.value(QStringLiteral("Pkg")).toString().trimmed();
                        const QString packageVal = settings.value(QStringLiteral("Package")).toString().trimmed();
                        const QString gsPkg = !pkgVal.isEmpty() ? pkgVal : packageVal;
                        if (pathsMatchOrRelated(mut, programDir) || pathsMatchOrRelated(mut, dataParent)
                            || pathsMatchOrRelated(root, programDir) || pathsMatchOrRelated(root, dataParent))
                        {
                            return true;
                        }
                        if (manifestMatches && !gsPkg.isEmpty()
                            && gsPkg.compare(grp, Qt::CaseInsensitive) == 0)
                        {
                            return true;
                        }
                        return false;
                    };

                    const QStringList l1Groups = gsRoot.childGroups();
                    for (const QString& l1 : l1Groups)
                    {
                        gsRoot.beginGroup(l1);
                        const QStringList l2Groups = gsRoot.childGroups();
                        for (const QString& l2 : l2Groups)
                        {
                            gsRoot.beginGroup(l2);
                            if (checkRootLeaf(gsRoot))
                            {
                                gsRoot.endGroup();
                                gsRoot.endGroup();
                                return true;
                            }
                            const QStringList l3Groups = gsRoot.childGroups();
                            for (const QString& l3 : l3Groups)
                            {
                                gsRoot.beginGroup(l3);
                                if (checkRootLeaf(gsRoot))
                                {
                                    gsRoot.endGroup();
                                    gsRoot.endGroup();
                                    gsRoot.endGroup();
                                    return true;
                                }
                                gsRoot.endGroup();
                            }
                            gsRoot.endGroup();
                        }
                        gsRoot.endGroup();
                    }
                }

                // 3. Registered AppModel WindowsApps package exists on disk and programDir/dataParent
                //    carries a matching appxmanifest.xml <Identity Name="...">.
                if (manifestMatches)
                    return true;
            }
        }
    }
#else
    Q_UNUSED(gameId);
    Q_UNUSED(programDir);
    Q_UNUSED(dataPath);
#endif
    return false;
}

bool hasBethesdaOrUninstallProvenance(const QString& programDir, const QString& dataPath)
{
    const QStringList bethKeys = { QStringLiteral("Installed Path") };
    if (matchRegistryChildPaths(
            QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Bethesda Softworks"),
            bethKeys, programDir, dataPath)
        || matchRegistryChildPaths(
            QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Bethesda Softworks"),
            bethKeys, programDir, dataPath))
    {
        return true;
    }

    const QStringList uninstallPathKeys = {
        QStringLiteral("InstallLocation"),
        QStringLiteral("InstallSource"),
        QStringLiteral("DisplayIcon")
    };
    return matchRegistryChildPaths(
               QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"),
               uninstallPathKeys, programDir, dataPath)
        || matchRegistryChildPaths(
               QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"),
               uninstallPathKeys, programDir, dataPath)
        || matchRegistryChildPaths(
               QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"),
               uninstallPathKeys, programDir, dataPath);
}

QString verifyProvenance(GameId gameId,
                         const QString& programDir,
                         const QString& dataPath,
                         const QVector<VerifiedSourceEntry>& steamEntries)
{
    const QString dataParent = dataPath.isEmpty()
        ? QString()
        : QDir::cleanPath(QDir(dataPath).filePath(QStringLiteral("..")));
    for (const auto& st : steamEntries)
    {
        if (gameIdSatisfies(st.gameId, gameId) || gameIdSatisfies(gameId, st.gameId))
        {
            if (pathsMatchOrRelated(st.installPath, programDir)
                || pathsMatchOrRelated(st.installPath, dataParent))
            {
                return QStringLiteral("Steam");
            }
        }
    }
    if (hasGogProvenance(programDir, dataPath))
        return QStringLiteral("GOG");
    if (hasXboxProvenance(gameId, programDir, dataPath))
        return QStringLiteral("Xbox");
    if (hasBethesdaOrUninstallProvenance(programDir, dataPath))
        return QStringLiteral("BethesdaRegistry");
    return QString();
}

} // namespace

bool GameOwnershipGuard::isReservedRetailMasterName(const QString& fileName)
{
    return requiredGameForMaster(fileName) != Game_None;
}

GameId GameOwnershipGuard::requiredGameForMaster(const QString& fileName)
{
    const QString base = normalizeBaseName(fileName);
    if (base.isEmpty())
        return Game_None;
    return reservedMasterTable().value(base, Game_None);
}

GameOwnershipGuard::PluginInspection GameOwnershipGuard::inspectPluginDependencies(const QString& pluginPath)
{
    PluginInspection result;
    const QFileInfo fi(pluginPath);
    result.pluginFileName = fi.fileName();

    if (pluginPath.trimmed().isEmpty())
    {
        result.error = QStringLiteral("Plugin path is empty.");
        return result;
    }

    QFile file(pluginPath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly))
    {
        result.error = QStringLiteral("Unable to open plugin file '%1'.").arg(pluginPath);
        return result;
    }

    const qint64 fileSize = file.size();
    if (fileSize < 16)
    {
        result.error = QStringLiteral("Plugin file '%1' is too small to contain a valid header.").arg(pluginPath);
        return result;
    }

    QByteArray headerBytes = file.read(24);
    if (headerBytes.size() < 16)
    {
        result.error = QStringLiteral("Failed to read plugin header from '%1'.").arg(pluginPath);
        return result;
    }

    const char* magic = headerBytes.constData();
    const bool isTes3 = (std::memcmp(magic, "TES3", 4) == 0);
    const bool isTes4 = (std::memcmp(magic, "TES4", 4) == 0);
    if (!isTes3 && !isTes4)
    {
        result.error = QStringLiteral("Plugin '%1' does not start with a TES3 or TES4 header.").arg(result.pluginFileName);
        return result;
    }

    result.isTes3 = isTes3;

    const quint32 recSize = readU32LE(reinterpret_cast<const uchar*>(headerBytes.constData() + 4));
    const quint32 flags = readU32LE(reinterpret_cast<const uchar*>(headerBytes.constData() + 8));

    qint64 bodyOffset = 16;
    if (isTes4)
    {
        if (headerBytes.size() < 24)
        {
            result.error = QStringLiteral("TES4 header in '%1' is truncated.").arg(result.pluginFileName);
            return result;
        }
        // Older Oblivion-era TES4 headers omit the 4-byte version/unknown tail.
        if (std::memcmp(headerBytes.constData() + 20, "HEDR", 4) == 0)
            bodyOffset = 20;
        else
            bodyOffset = 24;
    }

    if (bodyOffset > fileSize)
    {
        result.error = QStringLiteral("Plugin header offset exceeds file size in '%1'.").arg(result.pluginFileName);
        return result;
    }

    constexpr qint64 kMaxHeaderScanBytes = 64LL * 1024 * 1024;
    const qint64 available = fileSize - bodyOffset;
    const qint64 toRead = qMin<qint64>(qMin<qint64>(recSize, available), kMaxHeaderScanBytes);

    if (!file.seek(bodyOffset))
    {
        result.error = QStringLiteral("Failed to seek to header body in '%1'.").arg(result.pluginFileName);
        return result;
    }

    const QByteArray body = file.read(toRead);
    const uchar* p = reinterpret_cast<const uchar*>(body.constData());
    const qint64 len = body.size();
    qint64 pos = 0;
    quint32 pendingExtendedSize = 0;

    while (pos < len)
    {
        if (isTes3)
        {
            if (pos + 8 > len)
                break;
            const char* subTag = reinterpret_cast<const char*>(p + pos);
            const quint32 subSize = readU32LE(p + pos + 4);
            pos += 8;
            const qint64 actualSize = qMin<qint64>(subSize, len - pos);
            if (std::memcmp(subTag, "MAST", 4) == 0 && actualSize > 0)
            {
                QByteArray raw(reinterpret_cast<const char*>(p + pos), static_cast<int>(actualSize));
                while (raw.endsWith('\0'))
                    raw.chop(1);
                const QString mName = normalizeBaseName(QString::fromUtf8(raw));
                if (!mName.isEmpty())
                    result.masterNames.append(QFileInfo(QString::fromUtf8(raw).replace(QLatin1Char('\\'), QLatin1Char('/'))).fileName().trimmed());
            }
            pos += actualSize;
        }
        else
        {
            if (pos + 6 > len)
                break;
            const char* subTag = reinterpret_cast<const char*>(p + pos);
            if (std::memcmp(subTag, "GRUP", 4) == 0)
                break;
            quint32 subSize = readU16LE(p + pos + 4);
            pos += 6;
            if (pendingExtendedSize != 0 && subSize == 0)
            {
                subSize = pendingExtendedSize;
                pendingExtendedSize = 0;
            }
            if (std::memcmp(subTag, "XXXX", 4) == 0 && subSize == 4 && pos + 4 <= len)
            {
                pendingExtendedSize = readU32LE(p + pos);
                pos += 4;
                continue;
            }
            const qint64 actualSize = qMin<qint64>(subSize, len - pos);
            if (std::memcmp(subTag, "MAST", 4) == 0 && actualSize > 0)
            {
                QByteArray raw(reinterpret_cast<const char*>(p + pos), static_cast<int>(actualSize));
                while (raw.endsWith('\0'))
                    raw.chop(1);
                const QString cleaned = QString::fromUtf8(raw).replace(QLatin1Char('\\'), QLatin1Char('/')).trimmed();
                const QString base = QFileInfo(cleaned).fileName();
                if (!base.isEmpty())
                    result.masterNames.append(base);
            }
            pos += actualSize;
        }
    }

    result.readable = true;
    result.detectedFormat = isTes3
        ? GameFormat::Game::Morrowind
        : GameFormat::detectGame(result.pluginFileName, result.masterNames, static_cast<quint16>(flags));
    return result;
}

QVector<GameOwnershipGuard::DetectedRetailInstall> GameOwnershipGuard::scanLicensedInstalls()
{
    QVector<DetectedRetailInstall> verified;
    QSet<QString> seenDataPaths;

    const QVector<VerifiedSourceEntry> steamEntries = scanSteamInstalls();

    auto tryRegister = [&](GameId gameId,
                           const QString& programDir,
                           const QString& dataPath,
                           const QString& displayName,
                           const QString& forcedSource) {
        if (gameId == Game_None || dataPath.isEmpty())
            return;
        const QString normData = normalizeDirPath(dataPath);
        if (normData.isEmpty() || seenDataPaths.contains(normData))
            return;
        if (!hasRetailExecutable(gameId, programDir, dataPath))
            return;
        if (!hasPrimaryMaster(gameId, dataPath))
            return;

        QString source = forcedSource;
        if (source.isEmpty())
            source = verifyProvenance(gameId, programDir, dataPath, steamEntries);
        if (source.isEmpty())
            return;

        seenDataPaths.insert(normData);
        DetectedRetailInstall inst;
        inst.gameId = gameId;
        inst.programDir = programDir;
        inst.dataPath = dataPath;
        inst.displayName = displayName.isEmpty() ? FilePaths::gameName(gameId) : displayName;
        inst.verificationSource = source;
        verified.append(inst);
    };

    // 1. Candidates from FilePaths::detectGames() validated against exe + master + registry/store provenance.
    const QVector<FilePaths::GameDetect> candidates = FilePaths::detectGames();
    for (const FilePaths::GameDetect& g : candidates)
        tryRegister(g.gameId, g.programDir, g.dataPath, g.displayName, QString());

    // 2. Direct Steam appmanifest entries (covers custom Steam library drives).
    for (const VerifiedSourceEntry& st : steamEntries)
    {
        const QString dataLeaf = (st.gameId == Game_Morrowind)
            ? QStringLiteral("Data Files")
            : QStringLiteral("Data");
        const QString dataPath = QDir(st.installPath).filePath(dataLeaf);
        tryRegister(st.gameId, st.installPath, dataPath, st.displayName, st.source);
    }

    return verified;
}

GameOwnershipGuard::OwnershipCheckResult GameOwnershipGuard::verifyExecutionAllowed(const QString& pluginPath)
{
    return verifyExecutionAllowed(pluginPath, InstallScannerFn{});
}

GameOwnershipGuard::OwnershipCheckResult GameOwnershipGuard::verifyExecutionAllowed(
    const QString& pluginPath,
    const InstallScannerFn& customScanner)
{
    OwnershipCheckResult out;
    const PluginInspection inspection = inspectPluginDependencies(pluginPath);
    if (!inspection.readable)
    {
        out.allowed = false;
        out.reason = inspection.error.isEmpty()
            ? QStringLiteral("Unable to inspect plugin '%1'.").arg(pluginPath)
            : inspection.error;
        return out;
    }

    struct MasterReq
    {
        QString name;
        GameId game = Game_None;
    };
    QVector<MasterReq> requirements;
    QSet<QString> seenReqNamesLower;
    auto addMasterRequirement = [&](const QString& name) {
        if (name.isEmpty())
            return;
        const GameId reqGame = requiredGameForMaster(name);
        if (reqGame == Game_None)
            return;
        const QString key = normalizeBaseName(name);
        if (seenReqNamesLower.contains(key))
            return;
        seenReqNamesLower.insert(key);
        requirements.append({ name, reqGame });
    };

    addMasterRequirement(inspection.pluginFileName);

    const QFileInfo pluginFi(pluginPath);
    const QString symTarget = pluginFi.symLinkTarget();
    if (!symTarget.isEmpty())
        addMasterRequirement(QFileInfo(symTarget).fileName());
    const QString canonicalPath = pluginFi.canonicalFilePath();
    if (!canonicalPath.isEmpty())
        addMasterRequirement(QFileInfo(canonicalPath).fileName());

    for (const QString& master : inspection.masterNames)
        addMasterRequirement(master);

    if (requirements.isEmpty())
    {
        out.allowed = true;
        out.requirement = OwnershipRequirement::OriginalStandalone;
        out.requiredGame = Game_None;
        out.reason = QStringLiteral("Original standalone plugin '%1' requires no retail base game.")
                         .arg(inspection.pluginFileName);
        return out;
    }

    out.requirement = OwnershipRequirement::RetailBaseRequired;
    const QVector<DetectedRetailInstall> installs = customScanner
        ? customScanner()
        : scanLicensedInstalls();

    DetectedRetailInstall firstMatchedInstall;
    QString firstMatchedMaster;
    GameId firstReqGame = Game_None;

    for (const MasterReq& req : requirements)
    {
        bool found = false;
        for (const DetectedRetailInstall& inst : installs)
        {
            if (!gameIdSatisfies(inst.gameId, req.game))
                continue;
            if (inst.dataPath.isEmpty() && inst.programDir.isEmpty())
                continue;
            found = true;
            if (firstMatchedMaster.isEmpty())
            {
                firstMatchedMaster = req.name;
                firstReqGame = req.game;
                firstMatchedInstall = inst;
            }
            break;
        }
        if (!found)
        {
            out.allowed = false;
            out.requiredGame = req.game;
            out.matchedRetailMaster = req.name;
            out.reason = QStringLiteral(
                "Retail ownership check failed: plugin '%1' requires '%2' (%3), "
                "but no licensed local installation of %3 was verified.")
                             .arg(inspection.pluginFileName, req.name, FilePaths::gameName(req.game));
            return out;
        }
    }

    out.allowed = true;
    out.requiredGame = firstReqGame;
    out.matchedRetailMaster = firstMatchedMaster;
    out.matchedInstallPath = !firstMatchedInstall.dataPath.isEmpty()
        ? firstMatchedInstall.dataPath
        : firstMatchedInstall.programDir;
    out.verificationSource = firstMatchedInstall.verificationSource;
    out.reason = QStringLiteral("Verified licensed %1 installation (%2) for '%3'.")
                     .arg(FilePaths::gameName(firstReqGame),
                          out.verificationSource.isEmpty() ? QStringLiteral("Verified") : out.verificationSource,
                          firstMatchedMaster);
    return out;
}
