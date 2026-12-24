#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace openck {
namespace ownership {

struct Inspection {
    bool readable = false;
    bool isTes3 = false;
    uint32_t fileFlags = 0;
    std::string pluginFileName;
    std::vector<std::string> masterNames;
    std::string error;
};

struct Install {
    std::string game;
    std::string programDir;
    std::string dataPath;
    std::string displayName;
    std::string source;
};

struct CheckResult {
    bool allowed = false;
    bool retailRequired = false;
    std::string requiredGame;
    std::string matchedRetailMaster;
    std::string matchedInstallPath;
    std::string verificationSource;
    std::string reason;
};

using InstallScannerFn = std::function<std::vector<Install>()>;

bool IsReservedRetailMasterName(const std::string &fileName);
std::string RequiredGameForMaster(const std::string &fileName);
Inspection InspectPluginDependencies(const std::string &pluginPath);
std::vector<Install> ScanLicensedInstalls();
CheckResult VerifyExecutionAllowed(const std::string &pluginPath,
                                   const InstallScannerFn &customScanner = {});

} // namespace ownership
} // namespace openck
