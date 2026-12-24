#ifndef FILEPATH_H
#define FILEPATH_H

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QSettings>
#include <QMap>
#include <QMetaType>
#include <QPair>
#include <QTemporaryFile>
#include <QVector>
#include <QSet>
#include <algorithm>

#ifdef _WIN32
#include <Windows.h>
#endif

enum GameId
{
    Game_None = 0,
    Game_Morrowind,
    Game_Oblivion,
    Game_Skyrim,
    Game_SkyrimSpecialEdition,
    Game_SkyrimAnniversaryEdition,
    Game_Fallout3,
    Game_FalloutNewVegas,
    Game_Fallout4,
    Game_Starfield,
    Game_NumGames
};

Q_DECLARE_METATYPE(GameId)

inline QString getEnvironmentVariable(const char* name)
{
#ifdef _WIN32
    char* buffer = nullptr;
    size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr)
    {
        QString result = QString::fromUtf8(buffer);
        free(buffer);
        return result;
    }
    return QString();
#else
    const char* value = getenv(name);
    return value ? QString::fromUtf8(value) : QString();
#endif
}

struct FilePaths
{
    QDir appDir;
    QDir dataDir;
    QDir programDir;

    QString appPath;
    QString configPath;
    QString iniName = "editor.ini";
    GameId gameId = Game_None;

    FilePaths()
    {
    }

    FilePaths(QString applicationName)
    {
        init(applicationName, Game_None);
    }

    FilePaths(QString applicationName, GameId game)
    {
        init(applicationName, game);
    }

    // Exact selected install so each Document owns its asset root instead of
    // sharing detectGames().first().
    FilePaths(QString applicationName, GameId game, const QString& dataPath, const QString& programPath) : FilePaths(applicationName, game)
    {
        if (!dataPath.isEmpty())
            dataDir.setPath(dataPath);
        if (!programPath.isEmpty())
            programDir.setPath(programPath);
    }

    void init(QString applicationName, GameId game)
    {
        gameId = game;
        appDir = QCoreApplication::applicationDirPath();
        configPath = userConfigFilePath(iniName);

        dataDir = getDefaultDataDir(game);

        QString homeDir = getEnvironmentVariable("HOME");
        QString programFiles = getEnvironmentVariable("PROGRAMFILES(X86)");
        if (programFiles.isEmpty())
            programFiles = "C:/Program Files (x86)";

        QMap<GameId, QString> defaultPaths;
        defaultPaths.insert(Game_Morrowind, QString("%1/.openmw/data").arg(homeDir));
        defaultPaths.insert(Game_Oblivion, QString("%1/Steam/steamapps/common/Oblivion").arg(programFiles));
        defaultPaths.insert(Game_Skyrim, QString("%1/Steam/steamapps/common/Skyrim").arg(programFiles));
        defaultPaths.insert(Game_SkyrimSpecialEdition, QString("%1/Steam/steamapps/common/Skyrim Special Edition").arg(programFiles));
        defaultPaths.insert(Game_SkyrimAnniversaryEdition, QString("%1/Steam/steamapps/common/Skyrim Special Edition").arg(programFiles));
        defaultPaths.insert(Game_Fallout3, QString("%1/Steam/steamapps/common/Fallout 3 GOTY").arg(programFiles));
        defaultPaths.insert(Game_FalloutNewVegas, QString("%1/Steam/steamapps/common/Fallout New Vegas").arg(programFiles));
        defaultPaths.insert(Game_Fallout4, QString("%1/Steam/steamapps/common/Fallout 4").arg(programFiles));
        defaultPaths.insert(Game_Starfield, QString("%1/Steam/steamapps/common/Starfield").arg(programFiles));

        if (defaultPaths.contains(game) && !defaultPaths[game].isEmpty())
        {
            programDir.setPath(defaultPaths[game]);
        }

        if (gameId == Game_None)
        {
            auto detected = detectGames();
            if (!detected.isEmpty())
            {
                dataDir = QDir(detected.first().dataPath);
            }
            else
            {
                dataDir.setPath(QString("%1/Steam/steamapps/common/Skyrim").arg(programFiles));
            }
        }
    }

    static QDir getDefaultDataDir(GameId game)
    {
        QString homeDir = getEnvironmentVariable("HOME");
        QString programFiles = getEnvironmentVariable("PROGRAMFILES(X86)");
        if (programFiles.isEmpty())
            programFiles = "C:/Program Files (x86)";

        if (game == Game_None)
        {
            return QDir(QString("%1/Steam/steamapps/common/Skyrim/Data").arg(programFiles));
        }

        QMap<GameId, QString> dataPaths;
        dataPaths.insert(Game_Morrowind, QString("%1/.openmw/data").arg(homeDir));
        dataPaths.insert(Game_Oblivion, QString("%1/Steam/steamapps/common/Oblivion/Data").arg(programFiles));
        dataPaths.insert(Game_Skyrim, QString("%1/Steam/steamapps/common/Skyrim/Data").arg(programFiles));
        dataPaths.insert(Game_SkyrimSpecialEdition, QString("%1/Steam/steamapps/common/Skyrim Special Edition/Data").arg(programFiles));
        dataPaths.insert(Game_SkyrimAnniversaryEdition, QString("%1/Steam/steamapps/common/Skyrim Special Edition/Data").arg(programFiles));
        dataPaths.insert(Game_Fallout3, QString("%1/Steam/steamapps/common/Fallout 3 GOTY/Data").arg(programFiles));
        dataPaths.insert(Game_FalloutNewVegas, QString("%1/Steam/steamapps/common/Fallout New Vegas/Data").arg(programFiles));
        dataPaths.insert(Game_Fallout4, QString("%1/Steam/steamapps/common/Fallout 4/Data").arg(programFiles));
        dataPaths.insert(Game_Starfield, QString("%1/Steam/steamapps/common/Starfield/Data").arg(programFiles));

        if (dataPaths.contains(game) && !dataPaths[game].isEmpty())
        {
            return QDir(dataPaths[game]);
        }

        return QDir();
    }

    static GameId detectGameFromVersion(float hedrVersion, quint32 incc)
    {
        // Order matters: check the most specific signatures first.
        // Skyrim AE/SE are uniquely identified by the combination of version
        // and incc, so they take precedence over the legacy range checks.
        if (hedrVersion >= 1.8f && incc == 17)
            return Game_SkyrimAnniversaryEdition;
        if (hedrVersion >= 1.6f && incc == 17)
            return Game_SkyrimSpecialEdition;
        // Legacy/fallback: non-Skyrim-family games use a synthetic high version
        // range (3.x=Morrowind, 4.x=Oblivion) when this function is called
        // outside its normal TES4 detection path. These checks must precede
        // the generic >= 1.5f Skyrim SE fallback so they remain reachable.
        if (hedrVersion >= 4.0f && hedrVersion < 5.0f)
            return Game_Oblivion;
        if (hedrVersion >= 3.0f && hedrVersion < 4.0f)
            return Game_Morrowind;
        if (hedrVersion >= 1.5f)
            return Game_SkyrimSpecialEdition;
        if (hedrVersion >= 0.94f && hedrVersion < 1.5f)
            return Game_Skyrim;
        return Game_None;
    }

    static QString gameName(GameId game)
    {
        switch (game)
        {
        case Game_Morrowind: return "Morrowind";
        case Game_Oblivion: return "Oblivion";
        case Game_Skyrim: return "Skyrim";
        case Game_SkyrimSpecialEdition: return "Skyrim Special Edition";
        case Game_SkyrimAnniversaryEdition: return "Skyrim Anniversary Edition";
        case Game_Fallout3: return "Fallout 3";
        case Game_FalloutNewVegas: return "Fallout: New Vegas";
        case Game_Fallout4: return "Fallout 4";
        case Game_Starfield: return "Starfield";
        default: return "Unknown";
        }
    }

    static QString dataDirKey(GameId game)
    {
        switch (game)
        {
        case Game_Morrowind: return "MorrowindDataDirectory";
        case Game_Oblivion: return "OblivionDataDirectory";
        case Game_Skyrim: return "SkyrimDataDirectory";
        case Game_SkyrimSpecialEdition:
        case Game_SkyrimAnniversaryEdition: return "SkyrimSEDataDirectory";
        case Game_Fallout3: return "Fallout3DataDirectory";
        case Game_FalloutNewVegas: return "FalloutNVDataDirectory";
        case Game_Fallout4: return "Fallout4DataDirectory";
        case Game_Starfield: return "StarfieldDataDirectory";
        default: return "DataDirectory";
        }
    }
    struct GameDetect {
        QString dataPath;
        GameId gameId;
        // Install/program root kept beside the Data dir so ContentResources.zip and
        // per-install archive resolution survive selection.
        QString programDir;
        QString displayName;
    };

    // Returns the local AppData path for storage
    static QString localAppDataPath()
    {
#ifdef _WIN32
        return getEnvironmentVariable("LOCALAPPDATA");
#else
        return getEnvironmentVariable("HOME") + "/.local/share";
#endif
    }

    // Returns the centralized config file path (editor.ini)
    static QString configFilePath()
    {
        return userConfigFilePath();
    }

    static bool isDirectoryWritable(const QString& dirPath)
    {
        if (dirPath.isEmpty())
            return false;
        if (!QDir(dirPath).exists() && !QDir().mkpath(dirPath))
            return false;
        QTemporaryFile probe(QDir(dirPath).filePath(QStringLiteral(".openck_write_test_XXXXXX")));
        return probe.open();
    }

    static QString userAppDataDir()
    {
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty())
            base = QDir::tempPath() + QStringLiteral("/OpenCK");
        QDir().mkpath(base);
        return base;
    }

    // Portable-style config beside the exe when that folder is writable;
    // otherwise fall back to the per-user AppData location (Program Files).
    static QString userConfigFilePath(const QString& fileName = QStringLiteral("editor.ini"))
    {
        const QString appDirPath = QCoreApplication::applicationDirPath();
        if (!appDirPath.isEmpty() && isDirectoryWritable(appDirPath))
            return QDir(appDirPath).filePath(fileName);
        return QDir(userAppDataDir()).filePath(fileName);
    }

    static QString cacheDirForDataDir(const QString& dataDir)
    {
        if (!dataDir.isEmpty())
        {
            const QDir root(dataDir);
            const QString preferred = root.filePath(QStringLiteral(".openck_cache"));
            const bool writable = QFileInfo::exists(preferred)
                ? isDirectoryWritable(preferred)
                : (root.exists() && isDirectoryWritable(dataDir));
            if (writable)
                return preferred;
        }
        const QByteArray key = QCryptographicHash::hash(
            QDir::cleanPath(dataDir).toLower().toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
        const QString fallback = QDir(userAppDataDir())
            .filePath(QStringLiteral("cache/%1").arg(QString::fromLatin1(key)));
        QDir().mkpath(fallback);
        return fallback;
    }

    // Returns the plugins.txt path for a given game
    static QStringList pluginsFilePaths(GameId game, const QString& dataPath)
    {
        QStringList paths;
        QString localApp = localAppDataPath();
        if (localApp.isEmpty())
            return paths;

        // Determine the game's AppData folder name
        QString gameFolder;
        QString msGameFolder;
        QString xboxPkgFolder;

        switch (game)
        {
        case Game_Oblivion:
            gameFolder = "Oblivion";
            msGameFolder = "Oblivion";
            break;
        case Game_Skyrim:
            gameFolder = "Skyrim";
            msGameFolder = "Skyrim";
            break;
        case Game_SkyrimSpecialEdition:
        case Game_SkyrimAnniversaryEdition:
            gameFolder = "Skyrim Special Edition";
            msGameFolder = "Skyrim Special Edition MS";
            xboxPkgFolder = "BethesdaSoftworks.SkyrimSE-PC_3275kfvn8vcwc";
            break;
        case Game_Fallout3:
            gameFolder = "Fallout3";
            msGameFolder = "Fallout3";
            break;
        case Game_FalloutNewVegas:
            gameFolder = "FalloutNV";
            msGameFolder = "FalloutNV";
            break;
        case Game_Fallout4:
            gameFolder = "Fallout4";
            msGameFolder = "Fallout4 MS";
            break;
        case Game_Starfield:
            gameFolder = "Starfield";
            msGameFolder = "Starfield";
            xboxPkgFolder = "BethesdaSoftworks.Starfield_3275kfvn8vcwc";
            break;
        default:
            return paths;
        }

        // Steam/GOG/Epic path
        QString steamPath = QString("%1/%2/plugins.txt").arg(localApp, gameFolder);
        paths.append(steamPath);

        // Xbox Game Pass path (via package folder)
        if (!xboxPkgFolder.isEmpty())
        {
            QString xboxPath = QString("%1/Packages/%2/LocalCache/Local/%3/plugins.txt")
                .arg(localApp, xboxPkgFolder, msGameFolder);
            paths.append(xboxPath);
        }

        // Fallback MS path
        if (msGameFolder != gameFolder)
        {
            QString msPath = QString("%1/%2/plugins.txt").arg(localApp, msGameFolder);
            paths.append(msPath);
        }

        return paths;
    }

    // Reads active plugins from plugins.txt
    static QStringList readActivePlugins(GameId game, const QString& dataPath)
    {
        QStringList activePlugins;
        QStringList possiblePaths = pluginsFilePaths(game, dataPath);

        // Games that use * prefix for active plugins
        bool useStarPrefix = (game == Game_SkyrimSpecialEdition || game == Game_SkyrimAnniversaryEdition || 
                              game == Game_Fallout4 || game == Game_Starfield);

        for (const auto& path : possiblePaths)
        {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
                continue;

            while (!file.atEnd())
            {
                QString line = QString::fromUtf8(file.readLine()).trimmed();
                if (line.isEmpty() || line.startsWith('#'))
                    continue;

                if (useStarPrefix)
                {
                    // Starfield/SSE/AE/FO4: only * prefixed entries are active
                    if (line.startsWith('*'))
                    {
                        activePlugins.append(line.mid(1));
                    }
                    // Non-* entries are inactive, ignore them
                }
                else
                {
                    // Oldrim/Oblivion/Fallout3/NV: all listed plugins are active
                    activePlugins.append(line);
                }
            }
            file.close();

            if (!activePlugins.isEmpty())
                break;
        }

        return activePlugins;
    }

    static QVector<GameDetect> detectGames()
    {
        QVector<GameDetect> found;

#ifdef _WIN32
        // Prefer scanning Windows Programs Listing (Installed Apps & Programs registry)
        // rather than guessing and crawling directory trees.
        auto scanWindowsProgramsListing = [&]() -> QVector<GameDetect> {
            QVector<GameDetect> detected;
            QSet<QString> seenPaths;

            auto findDataDir = [](const QString& root, const QString& leafName) -> QString {
                const QString direct = root + "/" + leafName;
                if (QDir(direct).exists())
                    return direct;
                const QDir dir(root);
                const QFileInfoList children = dir.entryInfoList(
                    QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
                for (const QFileInfo& child : children)
                {
                    const QString nested = child.absoluteFilePath() + "/" + leafName;
                    if (QDir(nested).exists())
                        return nested;
                    const QDir subDir(child.absoluteFilePath());
                    const QFileInfoList subChildren = subDir.entryInfoList(
                        QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
                    for (const QFileInfo& subChild : subChildren)
                    {
                        const QString deep = subChild.absoluteFilePath() + "/" + leafName;
                        if (QDir(deep).exists())
                            return deep;
                    }
                }
                return QString();
            };

            auto tryAddGame = [&](const QString& displayName, const QString& installPath, const QString& subkeyName) {
                if (installPath.isEmpty() || !QDir(installPath).exists())
                    return;

                QString nameToTest = displayName.isEmpty() ? subkeyName : displayName;
                QString nameLower = nameToTest.toLower();

                GameId gameId = Game_None;
                QString leaf = QStringLiteral("Data");

                if (nameLower.contains("morrowind") || subkeyName.contains("TESMorrowind", Qt::CaseInsensitive))
                {
                    gameId = Game_Morrowind;
                    leaf = QStringLiteral("Data Files");
                }
                else if (nameLower.contains("oblivion remastered") || subkeyName.contains("ProjectAltar", Qt::CaseInsensitive))
                {
                    gameId = Game_Oblivion;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("oblivion") || subkeyName.contains("TESOblivion", Qt::CaseInsensitive))
                {
                    gameId = Game_Oblivion;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("skyrim special edition") || nameLower.contains("skyrim se") || subkeyName.contains("SkyrimSE", Qt::CaseInsensitive))
                {
                    gameId = Game_SkyrimSpecialEdition;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("skyrim anniversary edition"))
                {
                    gameId = Game_SkyrimAnniversaryEdition;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("skyrim"))
                {
                    gameId = Game_Skyrim;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("fallout 4") || nameLower.contains("fallout4") || subkeyName.contains("Fallout4", Qt::CaseInsensitive))
                {
                    gameId = Game_Fallout4;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("fallout 3"))
                {
                    gameId = Game_Fallout3;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("fallout new vegas") || nameLower.contains("fallout: new vegas") || nameLower.contains("falloutnv"))
                {
                    gameId = Game_FalloutNewVegas;
                    leaf = QStringLiteral("Data");
                }
                else if (nameLower.contains("starfield") || subkeyName.contains("ProjectGold", Qt::CaseInsensitive))
                {
                    gameId = Game_Starfield;
                    leaf = QStringLiteral("Data");
                }

                if (gameId == Game_None)
                    return;

                // If installed under WindowsApps, check if XboxGames has an unlocked/moddable Content folder for this game
                QString effectiveRoot = installPath;
                if (installPath.contains("WindowsApps", Qt::CaseInsensitive))
                {
                    const QString xboxRoot = QStringLiteral("C:/XboxGames");
                    if (QDir(xboxRoot).exists())
                    {
                        QDirIterator it(xboxRoot, QDir::Dirs | QDir::NoDotAndDotDot);
                        while (it.hasNext())
                        {
                            it.next();
                            QString xName = it.fileName().toLower();
                            bool match = false;
                            if (gameId == Game_Morrowind && xName.contains("morrowind")) match = true;
                            else if (gameId == Game_Oblivion && xName.contains("oblivion")) match = true;
                            else if ((gameId == Game_Skyrim || gameId == Game_SkyrimSpecialEdition) && xName.contains("skyrim")) match = true;
                            else if (gameId == Game_Fallout4 && (xName.contains("fallout 4") || xName.contains("fallout4"))) match = true;
                            else if (gameId == Game_Starfield && xName.contains("starfield")) match = true;

                            if (match)
                            {
                                QString cPath = it.filePath() + "/Content";
                                if (QDir(cPath).exists() && !findDataDir(cPath, leaf).isEmpty())
                                {
                                    effectiveRoot = cPath;
                                    break;
                                }
                            }
                        }
                    }
                }

                QString dataDir = findDataDir(effectiveRoot, leaf);
                if (dataDir.isEmpty())
                    dataDir = findDataDir(installPath, leaf);

                if (!dataDir.isEmpty() && QDir(dataDir).exists())
                {
                    QString norm = QDir::toNativeSeparators(dataDir).toLower();
                    if (!seenPaths.contains(norm))
                    {
                        seenPaths.insert(norm);
                        detected.append({dataDir, gameId, effectiveRoot, displayName.isEmpty() ? nameToTest : displayName});
                    }
                }
            };

            auto readRegString = [](HKEY hKey, const wchar_t* valName) -> QString {
                wchar_t buf[1024] = {};
                DWORD size = sizeof(buf);
                DWORD type = 0;
                if (RegQueryValueExW(hKey, valName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS)
                {
                    if (type == REG_SZ || type == REG_EXPAND_SZ)
                        return QString::fromWCharArray(buf);
                }
                return QString();
            };

            // 1. Uninstall registry keys (64-bit and 32-bit views)
            struct RegKeyQuery {
                HKEY root;
                const wchar_t* subkey;
                REGSAM samDesired;
            };
            const QVector<RegKeyQuery> uninstallKeys = {
                {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", KEY_READ | KEY_WOW64_64KEY},
                {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", KEY_READ | KEY_WOW64_32KEY},
            };

            for (const auto& uq : uninstallKeys)
            {
                HKEY hKey = nullptr;
                if (RegOpenKeyExW(uq.root, uq.subkey, 0, uq.samDesired, &hKey) == ERROR_SUCCESS)
                {
                    DWORD numSubKeys = 0;
                    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSubKeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                    {
                        wchar_t subName[256];
                        for (DWORD i = 0; i < numSubKeys; ++i)
                        {
                            DWORD nameLen = 256;
                            if (RegEnumKeyExW(hKey, i, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                            {
                                HKEY hSub = nullptr;
                                if (RegOpenKeyExW(hKey, subName, 0, uq.samDesired, &hSub) == ERROR_SUCCESS)
                                {
                                    QString displayName = readRegString(hSub, L"DisplayName");
                                    QString installLoc = readRegString(hSub, L"InstallLocation");
                                    if (installLoc.isEmpty())
                                        installLoc = readRegString(hSub, L"InstallSource");
                                    if (installLoc.isEmpty())
                                    {
                                        QString icon = readRegString(hSub, L"DisplayIcon");
                                        if (!icon.isEmpty())
                                        {
                                            icon = icon.split(',').first().remove('"');
                                            if (icon.endsWith(".exe", Qt::CaseInsensitive))
                                                installLoc = QFileInfo(icon).absolutePath();
                                        }
                                    }
                                    tryAddGame(displayName, installLoc, QString::fromWCharArray(subName));
                                    RegCloseKey(hSub);
                                }
                            }
                        }
                    }
                    RegCloseKey(hKey);
                }
            }

            // 2. Windows AppModel Packages (Xbox Game Pass & Windows Store Apps)
            const QVector<RegKeyQuery> appModelKeys = {
                {HKEY_CURRENT_USER, L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages", KEY_READ},
                {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\PackageRepository\\Packages", KEY_READ},
            };
            for (const auto& am : appModelKeys)
            {
                HKEY hKey = nullptr;
                if (RegOpenKeyExW(am.root, am.subkey, 0, am.samDesired, &hKey) == ERROR_SUCCESS)
                {
                    DWORD numSubKeys = 0;
                    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSubKeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                    {
                        wchar_t subName[512];
                        for (DWORD i = 0; i < numSubKeys; ++i)
                        {
                            DWORD nameLen = 512;
                            if (RegEnumKeyExW(hKey, i, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                            {
                                HKEY hSub = nullptr;
                                if (RegOpenKeyExW(hKey, subName, 0, am.samDesired, &hSub) == ERROR_SUCCESS)
                                {
                                    QString displayName = readRegString(hSub, L"DisplayName");
                                    QString pkgRoot = readRegString(hSub, L"PackageRootFolder");
                                    if (pkgRoot.isEmpty())
                                        pkgRoot = readRegString(hSub, L"Path");
                                    tryAddGame(displayName, pkgRoot, QString::fromWCharArray(subName));
                                    RegCloseKey(hSub);
                                }
                            }
                        }
                    }
                    RegCloseKey(hKey);
                }
            }

            // 3. Bethesda Softworks registry keys
            for (REGSAM sam : {KEY_READ | KEY_WOW64_64KEY, KEY_READ | KEY_WOW64_32KEY})
            {
                HKEY hKey = nullptr;
                if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Bethesda Softworks", 0, sam, &hKey) == ERROR_SUCCESS)
                {
                    DWORD numSubKeys = 0;
                    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSubKeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                    {
                        wchar_t subName[256];
                        for (DWORD i = 0; i < numSubKeys; ++i)
                        {
                            DWORD nameLen = 256;
                            if (RegEnumKeyExW(hKey, i, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                            {
                                HKEY hSub = nullptr;
                                if (RegOpenKeyExW(hKey, subName, 0, sam, &hSub) == ERROR_SUCCESS)
                                {
                                    QString instPath = readRegString(hSub, L"Installed Path");
                                    tryAddGame(QString::fromWCharArray(subName), instPath, QString::fromWCharArray(subName));
                                    RegCloseKey(hSub);
                                }
                            }
                        }
                    }
                    RegCloseKey(hKey);
                }
            }

            // 4. GOG installed games
            for (REGSAM sam : {KEY_READ | KEY_WOW64_64KEY, KEY_READ | KEY_WOW64_32KEY})
            {
                HKEY hKey = nullptr;
                if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\GOG.com\\Games", 0, sam, &hKey) == ERROR_SUCCESS)
                {
                    DWORD numSubKeys = 0;
                    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSubKeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                    {
                        wchar_t subName[256];
                        for (DWORD i = 0; i < numSubKeys; ++i)
                        {
                            DWORD nameLen = 256;
                            if (RegEnumKeyExW(hKey, i, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                            {
                                HKEY hSub = nullptr;
                                if (RegOpenKeyExW(hKey, subName, 0, sam, &hSub) == ERROR_SUCCESS)
                                {
                                    QString gName = readRegString(hSub, L"gameName");
                                    QString gPath = readRegString(hSub, L"path");
                                    tryAddGame(gName, gPath, QString::fromWCharArray(subName));
                                    RegCloseKey(hSub);
                                }
                            }
                        }
                    }
                    RegCloseKey(hKey);
                }
            }

            return detected;
        };

        found = scanWindowsProgramsListing();
#endif

        // Fallback: search known folder paths only if registry listing yielded no results
        if (found.isEmpty())
        {
            QStringList searchPaths;
            auto addSteamPath = [&](const QString& steamDir) {
                QString commonPath = QString("%1/steamapps/common").arg(steamDir);
                if (QDir(commonPath).exists())
                    searchPaths.append(commonPath);
            };

#ifdef _WIN32
            QString programFiles = getEnvironmentVariable("PROGRAMFILES(X86)");
            if (programFiles.isEmpty())
                programFiles = "C:/Program Files (x86)";
            addSteamPath(programFiles + "/Steam");
            addSteamPath("C:/Program Files/Steam");

            QString xboxGamesPath = "C:/XboxGames";
            if (QDir(xboxGamesPath).exists())
            {
                QDirIterator xboxIt(xboxGamesPath, QDir::Dirs | QDir::NoDotAndDotDot);
                while (xboxIt.hasNext())
                {
                    xboxIt.next();
                    QString dirName = xboxIt.fileName();
                    QString dataPath;
                    GameId gameId = Game_None;
                    QString contentPath = xboxIt.filePath() + "/Content";
                    if (!QDir(contentPath).exists())
                        contentPath = xboxIt.filePath();

                    auto findDataDir = [](const QString& root, const QString& leaf) -> QString {
                        const QString direct = root + "/" + leaf;
                        if (QDir(direct).exists())
                            return direct;
                        const QDir dir(root);
                        const QFileInfoList children = dir.entryInfoList(
                            QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
                        for (const QFileInfo& child : children)
                        {
                            const QString nested = child.absoluteFilePath() + "/" + leaf;
                            if (QDir(nested).exists())
                                return nested;
                        }
                        return QString();
                    };

                    if (dirName.contains("Skyrim Special Edition"))
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        gameId = Game_SkyrimSpecialEdition;
                    }
                    else if (dirName.contains("Morrowind"))
                    {
                        dataPath = findDataDir(contentPath, "Data Files");
                        gameId = Game_Morrowind;
                    }
                    else if (dirName.contains("Oblivion"))
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        if (dataPath.isEmpty())
                        {
                            const QString remastered = contentPath
                                + "/OblivionRemastered/Content/Dev/ObvData/Data";
                            if (QDir(remastered).exists())
                                dataPath = remastered;
                        }
                        gameId = Game_Oblivion;
                    }
                    else if (dirName.contains("Fallout 4"))
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        gameId = Game_Fallout4;
                    }
                    else if (dirName.contains("Fallout 3"))
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        gameId = Game_Fallout3;
                    }
                    else if (dirName.contains("Fallout New Vegas") || dirName.contains("FalloutNV"))
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        gameId = Game_FalloutNewVegas;
                    }
                    else if (dirName == "Starfield")
                    {
                        dataPath = findDataDir(contentPath, "Data");
                        gameId = Game_Starfield;
                    }

                    if (gameId != Game_None && QDir(dataPath).exists())
                        found.append({dataPath, gameId, contentPath, dirName});
                }
            }
#else
            addSteamPath(getEnvironmentVariable("HOME") + "/.local/share/Steam");
#endif

            struct FolderMap {
                QString name;
                GameId gameId;
                QString dataSub;
            };
            QVector<FolderMap> knownFolders = {
                {"Skyrim", Game_Skyrim, QStringLiteral("Data")},
                {"Skyrim Special Edition", Game_SkyrimSpecialEdition, QStringLiteral("Data")},
                {"Skyrim Anniversary Edition", Game_SkyrimAnniversaryEdition, QStringLiteral("Data")},
                {"Oblivion", Game_Oblivion, QStringLiteral("Data")},
                {"Fallout 4", Game_Fallout4, QStringLiteral("Data")},
                {"Fallout 3 GOTY", Game_Fallout3, QStringLiteral("Data")},
                {"Fallout New Vegas", Game_FalloutNewVegas, QStringLiteral("Data")},
                {"Starfield", Game_Starfield, QStringLiteral("Data")},
                {"Morrowind", Game_Morrowind, QStringLiteral("Data Files")},
            };

            for (const auto& basePath : searchPaths)
            {
                QDir baseDir(basePath);
                if (!baseDir.exists())
                    continue;

                for (const auto& folder : knownFolders)
                {
                    QString gameDir = baseDir.absolutePath() + "/" + folder.name;
                    QString dataDir = gameDir + "/" + folder.dataSub;
                    if (QDir(dataDir).exists())
                        found.append({dataDir, folder.gameId, gameDir, folder.name});
                }
            }
        }


        // Morrowind is special - check OpenMW path
        QString homeDir = getEnvironmentVariable("HOME");
        if (!homeDir.isEmpty())
        {
            QString mwPath = homeDir + "/.openmw/data";
            if (QDir(mwPath).exists())
            {
                bool alreadyFound = false;
                for (const auto& f : found)
                    if (f.gameId == Game_Morrowind) { alreadyFound = true; break; }
                if (!alreadyFound)
                    found.append({mwPath, Game_Morrowind});
            }
        }

        // Remove exact duplicate paths
        QVector<GameDetect> deduped;
        QSet<QString> seenPaths;
        for (const auto& f : found)
        {
            QString normalized = QDir::toNativeSeparators(f.dataPath).toLower();
            if (!seenPaths.contains(normalized))
            {
                seenPaths.insert(normalized);
                deduped.append(f);
            }
        }

        // Group by game, then by install path, so several installs of the same
        // title (Steam and Xbox side by side) read as one entry the user can
        // pick between instead of an arbitrary interleaving.
        std::sort(deduped.begin(), deduped.end(),
            [](const GameDetect& a, const GameDetect& b) {
                const int byGame = QString::compare(FilePaths::gameName(a.gameId),
                                                    FilePaths::gameName(b.gameId));
                if (byGame != 0)
                    return byGame < 0;
                return QString::compare(a.dataPath, b.dataPath, Qt::CaseInsensitive) < 0;
            });

        return deduped;
    }
    // Install root for a selected Data dir: detected installs carry it; a manually
    // browsed dir only counts when its parent holds Tools/ContentResources.zip.
    static QString programDirFor(GameId game, const QString& dataPath)
    {
        for (const auto& g : detectGames())
            if (g.gameId == game && QDir(g.dataPath) == QDir(dataPath))
                return g.programDir;
        QDir parent(QDir(dataPath).absolutePath() + "/..");
        if (QFile::exists(parent.absolutePath() + "/Tools/ContentResources.zip"))
            return parent.absolutePath();
        // shortcut: one level up only; upgrade to walking ancestors if installs nest deeper.
        return QString();
    }
};

// Default paths for callers that predate the per-document handoff (same detection as before).
inline FilePaths defaultFilePaths()
{
    return FilePaths(QCoreApplication::applicationName());
}

inline FilePaths pathsFor(GameId game, const QString& dataDir, const QString& programDir)
{
    return FilePaths(QCoreApplication::applicationName(), game, dataDir, programDir);
}

#endif // FILEPATH_H
