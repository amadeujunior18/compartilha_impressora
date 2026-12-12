#pragma once

#include "Types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace PrinterFixer {

class RegistryHelper {
public:
    static RegistryValueInfo GetValueSafe(const std::wstring& subKey, const std::wstring& valueName);

    static bool SetDwordSafe(const std::wstring& subKey,
                             const std::wstring& valueName,
                             uint32_t value,
                             std::wstring& outError);

    static bool DeleteValueSafe(const std::wstring& subKey,
                                const std::wstring& valueName,
                                std::wstring& outError);

    static std::filesystem::path CreateBackup(const std::vector<RegistrySpec>& specs,
                                              const std::filesystem::path& backupRootDir,
                                              std::wstring& outError);

    static std::vector<BackupFileInfo> GetAvailableBackups(const std::filesystem::path& backupRootDir);

    static std::vector<ActionResult> RestoreBackup(const std::filesystem::path& backupFilePath,
                                                   std::wstring& outFatalError);

    static std::wstring FormatWin32Error(unsigned long errorCode);
};

} // namespace PrinterFixer
