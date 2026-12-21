// OpenCK v3.0: pure C++17 retail-ownership guard for the zero-Qt engine runtime.
#pragma once

#include <string>
#include <vector>

namespace openck {

struct OwnershipInspection {
    bool readable = false;
    bool isTes3 = false;
    std::string pluginFileName;
    std::vector<std::string> masterNames;
    std::string error;
};

struct OwnershipInstall {
    std::string game;
    std::string programDir;
    std::string dataPath;
    std::string displayName;
    std::string source;
};

struct OwnershipResult {
    bool allowed = false;
    bool retailRequired = false;
    std::string requiredGame;
    std::string matchedRetailMaster;
    std::string matchedInstallPath;
    std::string verificationSource;
    std::string reason;
};

class OwnershipGuard {
public:
    static bool IsReservedRetailMasterName(const std::string &fileName);
    static std::string RequiredGameForMaster(const std::string &fileName);
    static OwnershipInspection InspectPluginDependencies(const std::string &pluginPath);
    static std::vector<OwnershipInstall> ScanLicensedInstalls();
    static OwnershipResult VerifyExecutionAllowed(const std::string &pluginPath);
};

} // namespace openck
