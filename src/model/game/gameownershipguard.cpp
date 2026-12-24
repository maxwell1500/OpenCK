// Qt adapter over the shared zero-Qt ownership guard core.
#include "gameownershipguard.hpp"

#include "../../../libs/files/security/ownershipguardcore.hpp"

#include <QByteArray>

#include <utility>

namespace
{

QString fromUtf8(const std::string& text)
{
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

GameId gameIdFromCoreString(const std::string& game)
{
    if (game == "Morrowind") return Game_Morrowind;
    if (game == "Oblivion") return Game_Oblivion;
    if (game == "Skyrim") return Game_Skyrim;
    if (game == "Fallout3") return Game_Fallout3;
    if (game == "FalloutNewVegas") return Game_FalloutNewVegas;
    if (game == "Fallout4") return Game_Fallout4;
    if (game == "Starfield") return Game_Starfield;
    return Game_None;
}

std::string gameStringFromGameId(GameId gameId)
{
    switch (gameId)
    {
    case Game_Morrowind: return "Morrowind";
    case Game_Oblivion: return "Oblivion";
    case Game_Skyrim:
    case Game_SkyrimSpecialEdition:
    case Game_SkyrimAnniversaryEdition: return "Skyrim";
    case Game_Fallout3: return "Fallout3";
    case Game_FalloutNewVegas: return "FalloutNewVegas";
    case Game_Fallout4: return "Fallout4";
    case Game_Starfield: return "Starfield";
    default: return {};
    }
}

QString verificationSourceLabel(const std::string& source)
{
    const QString label = fromUtf8(source);
    if (label == QLatin1String("XboxGames"))
        return QStringLiteral("Xbox");
    if (label == QLatin1String("UninstallRegistry"))
        return QStringLiteral("BethesdaRegistry");
    return label;
}

} // namespace

bool GameOwnershipGuard::isReservedRetailMasterName(const QString& fileName)
{
    const QByteArray utf8 = fileName.toUtf8();
    return openck::ownership::IsReservedRetailMasterName(utf8.constData());
}

GameId GameOwnershipGuard::requiredGameForMaster(const QString& fileName)
{
    const QByteArray utf8 = fileName.toUtf8();
    return gameIdFromCoreString(
        openck::ownership::RequiredGameForMaster(utf8.constData()));
}

GameOwnershipGuard::PluginInspection GameOwnershipGuard::inspectPluginDependencies(
    const QString& pluginPath)
{
    PluginInspection result;
    const QByteArray utf8 = pluginPath.toUtf8();
    const openck::ownership::Inspection core =
        openck::ownership::InspectPluginDependencies(utf8.constData());
    result.readable = core.readable;
    result.isTes3 = core.isTes3;
    result.pluginFileName = fromUtf8(core.pluginFileName);
    result.error = fromUtf8(core.error);
    result.masterNames.reserve(static_cast<int>(core.masterNames.size()));
    for (const std::string& master : core.masterNames)
        result.masterNames.append(fromUtf8(master));
    if (core.readable)
    {
        result.detectedFormat = core.isTes3
            ? GameFormat::Game::Morrowind
            : GameFormat::detectGame(result.pluginFileName, result.masterNames,
                                     static_cast<quint16>(core.fileFlags));
    }
    return result;
}

QVector<GameOwnershipGuard::DetectedRetailInstall>
GameOwnershipGuard::scanLicensedInstalls()
{
    QVector<DetectedRetailInstall> result;
    for (const openck::ownership::Install& core :
         openck::ownership::ScanLicensedInstalls())
    {
        DetectedRetailInstall inst;
        inst.gameId = gameIdFromCoreString(core.game);
        if (inst.gameId == Game_None)
            continue;
        inst.programDir = fromUtf8(core.programDir);
        inst.dataPath = fromUtf8(core.dataPath);
        inst.displayName = fromUtf8(core.displayName);
        inst.verificationSource = verificationSourceLabel(core.source);
        result.append(inst);
    }
    return result;
}

GameOwnershipGuard::OwnershipCheckResult GameOwnershipGuard::verifyExecutionAllowed(
    const QString& pluginPath)
{
    return verifyExecutionAllowed(pluginPath, InstallScannerFn{});
}

GameOwnershipGuard::OwnershipCheckResult GameOwnershipGuard::verifyExecutionAllowed(
    const QString& pluginPath,
    const InstallScannerFn& customScanner)
{
    openck::ownership::InstallScannerFn coreScanner;
    if (customScanner)
    {
        coreScanner = [&customScanner]() {
            std::vector<openck::ownership::Install> installs;
            const QVector<DetectedRetailInstall> scanned = customScanner();
            installs.reserve(static_cast<size_t>(scanned.size()));
            for (const DetectedRetailInstall& inst : scanned)
            {
                openck::ownership::Install core;
                core.game = gameStringFromGameId(inst.gameId);
                const QByteArray programDir = inst.programDir.toUtf8();
                const QByteArray dataPath = inst.dataPath.toUtf8();
                const QByteArray displayName = inst.displayName.toUtf8();
                const QByteArray source = inst.verificationSource.toUtf8();
                core.programDir = programDir.constData();
                core.dataPath = dataPath.constData();
                core.displayName = displayName.constData();
                core.source = source.constData();
                installs.push_back(std::move(core));
            }
            return installs;
        };
    }

    const QByteArray utf8 = pluginPath.toUtf8();
    const openck::ownership::CheckResult core =
        openck::ownership::VerifyExecutionAllowed(utf8.constData(), coreScanner);

    OwnershipCheckResult out;
    out.allowed = core.allowed;
    out.requirement = core.retailRequired
        ? OwnershipRequirement::RetailBaseRequired
        : OwnershipRequirement::OriginalStandalone;
    out.requiredGame = gameIdFromCoreString(core.requiredGame);
    out.matchedRetailMaster = fromUtf8(core.matchedRetailMaster);
    out.matchedInstallPath = fromUtf8(core.matchedInstallPath);
    out.verificationSource = verificationSourceLabel(core.verificationSource);
    out.reason = fromUtf8(core.reason);
    return out;
}
