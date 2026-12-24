// Thin engine adapter over the shared zero-Qt ownership guard core.
#include "security/OwnershipGuard.hpp"

#include "../../libs/files/security/ownershipguardcore.hpp"

#include <utility>

namespace openck {

bool OwnershipGuard::IsReservedRetailMasterName(const std::string &fileName)
{
    return ownership::IsReservedRetailMasterName(fileName);
}

std::string OwnershipGuard::RequiredGameForMaster(const std::string &fileName)
{
    return ownership::RequiredGameForMaster(fileName);
}

OwnershipInspection OwnershipGuard::InspectPluginDependencies(const std::string &pluginPath)
{
    const ownership::Inspection core = ownership::InspectPluginDependencies(pluginPath);
    OwnershipInspection out;
    out.readable = core.readable;
    out.isTes3 = core.isTes3;
    out.pluginFileName = core.pluginFileName;
    out.masterNames = core.masterNames;
    out.error = core.error;
    return out;
}

std::vector<OwnershipInstall> OwnershipGuard::ScanLicensedInstalls()
{
    std::vector<OwnershipInstall> out;
    for (const ownership::Install &src : ownership::ScanLicensedInstalls()) {
        OwnershipInstall dst;
        dst.game = src.game;
        dst.programDir = src.programDir;
        dst.dataPath = src.dataPath;
        dst.displayName = src.displayName;
        dst.source = src.source;
        out.push_back(std::move(dst));
    }
    return out;
}

OwnershipResult OwnershipGuard::VerifyExecutionAllowed(const std::string &pluginPath)
{
    const ownership::CheckResult core = ownership::VerifyExecutionAllowed(pluginPath);
    OwnershipResult out;
    out.allowed = core.allowed;
    out.retailRequired = core.retailRequired;
    out.requiredGame = core.requiredGame;
    out.matchedRetailMaster = core.matchedRetailMaster;
    out.matchedInstallPath = core.matchedInstallPath;
    out.verificationSource = core.verificationSource;
    out.reason = core.reason;
    return out;
}

} // namespace openck
