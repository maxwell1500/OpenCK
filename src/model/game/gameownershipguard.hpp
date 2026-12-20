#ifndef GAMEOWNERSHIPGUARD_HPP
#define GAMEOWNERSHIPGUARD_HPP

#include "../../../libs/files/filepaths.hpp"
#include "../../../libs/files/esm/gameformat.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class GameOwnershipGuard
{
public:
    enum class OwnershipRequirement
    {
        OriginalStandalone,
        RetailBaseRequired
    };

    struct PluginInspection
    {
        bool readable = false;
        bool isTes3 = false;
        GameFormat::Game detectedFormat = GameFormat::Game::Unknown;
        QString pluginFileName;
        QStringList masterNames;
        QString error;
    };

    struct DetectedRetailInstall
    {
        GameId gameId = Game_None;
        QString programDir;
        QString dataPath;
        QString displayName;
        QString verificationSource; // "Steam", "GOG", "Xbox", "BethesdaRegistry", "Injected"
    };

    struct OwnershipCheckResult
    {
        bool allowed = false;
        OwnershipRequirement requirement = OwnershipRequirement::OriginalStandalone;
        GameId requiredGame = Game_None;
        QString matchedRetailMaster;
        QString matchedInstallPath;
        QString verificationSource;
        QString reason;
    };

    using InstallScannerFn = std::function<QVector<DetectedRetailInstall>()>;

    static bool isReservedRetailMasterName(const QString& fileName);
    static GameId requiredGameForMaster(const QString& fileName);

    static PluginInspection inspectPluginDependencies(const QString& pluginPath);
    static QVector<DetectedRetailInstall> scanLicensedInstalls();

    // Production entrypoint (uses real system/store/registry scan; no bypasses)
    static OwnershipCheckResult verifyExecutionAllowed(const QString& pluginPath);

    // Unit-test dependency-injection overload (C++ API only; never exposed to CLI/env)
    static OwnershipCheckResult verifyExecutionAllowed(const QString& pluginPath,
                                                       const InstallScannerFn& customScanner);
};

#endif // GAMEOWNERSHIPGUARD_HPP
