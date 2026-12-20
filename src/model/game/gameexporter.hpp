#ifndef GAMEEXPORTER_HPP
#define GAMEEXPORTER_HPP

#include "gameownershipguard.hpp"

#include <QString>
#include <QStringList>

struct GameExportOptions
{
    QString pluginPath;
    QString sourceDataDir;
    QString outputDir;
    QString gameTitle;
    QString gameSlug;
    QString author;
    QString version = QStringLiteral("1.0.0");
    QString startCell;
    QString schemaName;
    QString genre = QStringLiteral("rpg"); // "rpg", "shooter", "hybrid"
    QString iconPath;                      // Optional custom .ico / .png -> game_icon.<ext>
    QString splashPath;                    // Optional custom .png / .jpg -> splash.<ext>
    QStringList modPlugins;                // Optional creator-owned extra .esp/.esm plugins
    bool bundleAssets = true;
    bool createPortableZip = false;
    QString playerBinaryOverride; // Optional test/custom path to openck_player.exe
};

struct GameExportResult
{
    bool ok = false;
    QString outputDir;
    QString exePath;
    QString pluginDestPath;
    QString gameJsonPath;
    QString portableZipPath;
    int assetsCopied = 0;
    int retailFilesBlocked = 0;
    QStringList blockedFiles;
    QStringList missingAssets;
    QStringList warnings;
    QString error;
    GameOwnershipGuard::OwnershipCheckResult ownershipCheck;
};

class GameExporter
{
public:
    static QString slugify(const QString& title);
    static bool isBlockedRetailPackageFile(const QString& fileName);
    static bool embedWindowsExeIcon(const QString& exePath,
                                    const QString& iconPath,
                                    QString* warningOut = nullptr);

    static GameExportResult exportGame(const GameExportOptions& options,
                                       const GameOwnershipGuard::InstallScannerFn& customScanner = {});
};

#endif // GAMEEXPORTER_HPP
