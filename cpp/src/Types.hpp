#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace PrinterFixer {

enum class FixProfile {
    Server,
    Client,
    All
};

inline std::wstring ProfileToString(FixProfile profile) {
    switch (profile) {
        case FixProfile::Server: return L"Server";
        case FixProfile::Client: return L"Client";
        case FixProfile::All:    return L"All";
    }
    return L"All";
}

struct RegistrySpec {
    std::wstring subKey;       // Sem prefixo HKLM
    std::wstring valueName;
    uint32_t expectedValue;
    bool applyServer;
    bool applyClient;
    std::wstring errorCodes;
    std::wstring description;

    std::wstring FullDisplayPath() const {
        return L"HKLM:\\" + subKey + L"\\" + valueName;
    }

    std::wstring ScopeLabel() const {
        if (applyServer && applyClient) return L"Server/Client";
        if (applyServer) return L"Server";
        return L"Client";
    }
};

struct RegistryValueInfo {
    bool exists = false;
    uint32_t type = 0;         // REG_DWORD, REG_SZ, etc.
    uint32_t dwordValue = 0;
    std::wstring stringValue;
    std::wstring typeName;
};

struct ActionResult {
    std::wstring target;
    bool success = false;
    std::wstring message;
    std::wstring extra;
};

struct FixSummary {
    FixProfile profile = FixProfile::All;
    std::filesystem::path backupFile;
    std::vector<ActionResult> registryResults;
    std::vector<ActionResult> firewallResults;
    std::vector<ActionResult> serviceResults;
};

struct RegistryCheckItem {
    std::wstring name;
    std::wstring fullPath;
    std::wstring scope;
    std::wstring errorCodes;
    uint32_t expectedValue = 0;
    std::wstring currentDisplay;
    std::wstring status;       // "OK", "Ausente", "Divergente (...)"
};

struct ServiceCheckItem {
    std::wstring name;
    std::wstring status;
    std::wstring startupType;
    bool isRunning = false;
};

struct NetworkProfileItem {
    std::wstring name;
    std::wstring category;
    bool isPublicWarning = false;
};

struct DiagnosticsReport {
    std::wstring computerName;
    std::wstring userName;
    std::wstring osCaption;
    std::wstring osVersion;
    std::vector<NetworkProfileItem> networkProfiles;
    int totalFpsRules = 0;
    int enabledFpsRules = 0;
    std::vector<ServiceCheckItem> serviceChecks;
    std::vector<RegistryCheckItem> registryChecks;
};

struct ConnectivityResult {
    std::wstring serverHost;
    std::wstring resolvedIp;
    bool dnsResolved = false;
    bool pingSuccess = false;
    uint32_t pingMs = 0;
    bool port445Open = false;
    bool port135Open = false;
    std::wstring errorMessage;
};

struct BackupFileInfo {
    std::filesystem::path fullPath;
    std::wstring fileName;
    std::wstring formattedTime;
};

} // namespace PrinterFixer
