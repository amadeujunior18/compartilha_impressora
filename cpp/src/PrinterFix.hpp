#pragma once

#include "Types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace PrinterFixer {

class PrinterFix {
public:
    static bool IsAdministrator();

    static std::vector<RegistrySpec> GetRegistrySpecs(FixProfile profile);

    static std::vector<std::wstring> GetRequiredServices(FixProfile profile);

    static std::vector<ActionResult> EnableFirewallRules();

    static std::vector<ActionResult> RepairServices(const std::vector<std::wstring>& serviceNames,
                                                    bool clearSpoolerQueue);

    static FixSummary ApplyFix(FixProfile profile,
                               const std::filesystem::path& backupRootDir,
                               bool clearSpoolerQueue,
                               std::wstring& outFatalError);

    static DiagnosticsReport RunDiagnostics();

    static ConnectivityResult TestServerConnectivity(const std::wstring& serverHost);
};

} // namespace PrinterFixer
