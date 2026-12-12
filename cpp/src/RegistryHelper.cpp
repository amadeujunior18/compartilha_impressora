#include "RegistryHelper.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>

namespace PrinterFixer {

namespace {

std::string WideToUtf8(const std::wstring& wstr) {
    if (wstr.empty()) return {};
    int sizeNeeded = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), nullptr, 0, nullptr, nullptr);
    if (sizeNeeded <= 0) return {};
    std::string result(sizeNeeded, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), result.data(), sizeNeeded, nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& str) {
    if (str.empty()) return {};
    int sizeNeeded = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (sizeNeeded <= 0) return {};
    std::wstring result(sizeNeeded, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), result.data(), sizeNeeded);
    return result;
}

std::string EscapeJsonString(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    for (unsigned char c : input) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::wstring RegTypeToName(DWORD type) {
    switch (type) {
        case REG_DWORD:     return L"DWord";
        case REG_QWORD:     return L"QWord";
        case REG_SZ:        return L"String";
        case REG_EXPAND_SZ: return L"ExpandString";
        case REG_MULTI_SZ:  return L"MultiString";
        case REG_BINARY:    return L"Binary";
        default:            return L"Unknown";
    }
}

std::wstring StripHklmPrefix(const std::wstring& path) {
    const std::wstring prefix1 = L"HKLM:\\";
    const std::wstring prefix2 = L"HKEY_LOCAL_MACHINE\\";
    if (path.size() >= prefix1.size() && _wcsnicmp(path.c_str(), prefix1.c_str(), prefix1.size()) == 0) {
        return path.substr(prefix1.size());
    }
    if (path.size() >= prefix2.size() && _wcsnicmp(path.c_str(), prefix2.c_str(), prefix2.size()) == 0) {
        return path.substr(prefix2.size());
    }
    return path;
}

// Parser minimalista de JSON suficiente para o formato de backup_registro_*.json
struct BackupEntry {
    std::wstring path;
    std::wstring name;
    bool existed = false;
    bool hasNumericValue = false;
    uint32_t numericValue = 0;
    std::wstring stringValue;
    std::wstring type;
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(const std::string& src) : s_(src), pos_(0) {
        // Remove UTF-8 BOM se presente
        if (s_.size() >= 3 &&
            static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB &&
            static_cast<unsigned char>(s_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool ParseBackupEntries(std::vector<BackupEntry>& outEntries) {
        SkipWs();
        if (!Consume('{')) return false;

        while (pos_ < s_.size()) {
            SkipWs();
            if (Peek() == '}') {
                pos_++;
                return true;
            }
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (!Consume(':')) return false;
            SkipWs();

            if (key == "Entries") {
                if (!ParseEntriesArray(outEntries)) return false;
            } else {
                if (!SkipValue()) return false;
            }

            SkipWs();
            if (Peek() == ',') {
                pos_++;
            } else if (Peek() == '}') {
                pos_++;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }

private:
    const std::string& s_;
    size_t pos_;

    char Peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }

    void SkipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            pos_++;
        }
    }

    bool Consume(char expected) {
        if (Peek() == expected) {
            pos_++;
            return true;
        }
        return false;
    }

    bool ParseString(std::string& out) {
        if (!Consume('"')) return false;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char esc = s_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseBool(bool& out) {
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = true;
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool ParseNull() {
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            return true;
        }
        return false;
    }

    bool ParseNumber(uint32_t& out) {
        size_t start = pos_;
        if (Peek() == '-') pos_++;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') pos_++;
        if (pos_ == start) return false;
        std::string numStr = s_.substr(start, pos_ - start);
        try {
            out = static_cast<uint32_t>(std::stoul(numStr));
            return true;
        } catch (...) {
            return false;
        }
    }

    bool SkipValue() {
        SkipWs();
        char c = Peek();
        if (c == '"') {
            std::string tmp;
            return ParseString(tmp);
        }
        if (c == '{') {
            pos_++;
            SkipWs();
            if (Peek() == '}') { pos_++; return true; }
            while (pos_ < s_.size()) {
                SkipWs();
                std::string k;
                if (!ParseString(k)) return false;
                SkipWs();
                if (!Consume(':')) return false;
                if (!SkipValue()) return false;
                SkipWs();
                if (Peek() == ',') { pos_++; continue; }
                if (Peek() == '}') { pos_++; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            pos_++;
            SkipWs();
            if (Peek() == ']') { pos_++; return true; }
            while (pos_ < s_.size()) {
                if (!SkipValue()) return false;
                SkipWs();
                if (Peek() == ',') { pos_++; continue; }
                if (Peek() == ']') { pos_++; return true; }
                return false;
            }
            return false;
        }
        if (c == 't' || c == 'f') {
            bool b = false;
            return ParseBool(b);
        }
        if (c == 'n') {
            return ParseNull();
        }
        // numero generico
        size_t start = pos_;
        if (Peek() == '-') pos_++;
        while (pos_ < s_.size() && ((s_[pos_] >= '0' && s_[pos_] <= '9') || s_[pos_] == '.' || s_[pos_] == 'e' || s_[pos_] == 'E' || s_[pos_] == '+' || s_[pos_] == '-')) {
            pos_++;
        }
        return pos_ > start;
    }

    bool ParseEntryObject(BackupEntry& entry) {
        if (!Consume('{')) return false;
        while (pos_ < s_.size()) {
            SkipWs();
            if (Peek() == '}') {
                pos_++;
                return true;
            }
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (!Consume(':')) return false;
            SkipWs();

            if (key == "Path") {
                std::string v;
                if (!ParseString(v)) return false;
                entry.path = Utf8ToWide(v);
            } else if (key == "Name") {
                std::string v;
                if (!ParseString(v)) return false;
                entry.name = Utf8ToWide(v);
            } else if (key == "Existed") {
                if (!ParseBool(entry.existed)) return false;
            } else if (key == "Type") {
                if (Peek() == 'n') {
                    if (!ParseNull()) return false;
                    entry.type.clear();
                } else {
                    std::string v;
                    if (!ParseString(v)) return false;
                    entry.type = Utf8ToWide(v);
                }
            } else if (key == "Value") {
                if (Peek() == 'n') {
                    if (!ParseNull()) return false;
                } else if (Peek() == '"') {
                    std::string v;
                    if (!ParseString(v)) return false;
                    entry.stringValue = Utf8ToWide(v);
                } else {
                    uint32_t num = 0;
                    if (!ParseNumber(num)) return false;
                    entry.hasNumericValue = true;
                    entry.numericValue = num;
                }
            } else {
                if (!SkipValue()) return false;
            }

            SkipWs();
            if (Peek() == ',') {
                pos_++;
            } else if (Peek() == '}') {
                pos_++;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }

    bool ParseEntriesArray(std::vector<BackupEntry>& outEntries) {
        if (!Consume('[')) return false;
        SkipWs();
        if (Peek() == ']') {
            pos_++;
            return true;
        }
        while (pos_ < s_.size()) {
            SkipWs();
            BackupEntry entry;
            if (!ParseEntryObject(entry)) return false;
            outEntries.push_back(std::move(entry));
            SkipWs();
            if (Peek() == ',') {
                pos_++;
            } else if (Peek() == ']') {
                pos_++;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }
};

std::wstring GetComputerNameStr() {
    wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(buf, &size)) {
        return std::wstring(buf, size);
    }
    return L"UNKNOWN";
}

} // namespace

std::wstring RegistryHelper::FormatWin32Error(unsigned long errorCode) {
    wchar_t* msgBuf = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD len = FormatMessageW(flags, nullptr, errorCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                               reinterpret_cast<LPWSTR>(&msgBuf), 0, nullptr);
    std::wstring message;
    if (len > 0 && msgBuf) {
        message.assign(msgBuf, len);
        while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ')) {
            message.pop_back();
        }
        LocalFree(msgBuf);
    } else {
        message = L"Codigo de erro Win32 " + std::to_wstring(errorCode);
    }
    return message;
}

RegistryValueInfo RegistryHelper::GetValueSafe(const std::wstring& subKey, const std::wstring& valueName) {
    RegistryValueInfo info;
    HKEY hKey = nullptr;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &hKey);
    if (status != ERROR_SUCCESS) {
        return info;
    }

    DWORD type = 0;
    DWORD dataSize = 0;
    status = RegQueryValueExW(hKey, valueName.c_str(), nullptr, &type, nullptr, &dataSize);
    if (status != ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return info;
    }

    info.exists = true;
    info.type = type;
    info.typeName = RegTypeToName(type);

    if (type == REG_DWORD && dataSize == sizeof(DWORD)) {
        DWORD val = 0;
        if (RegQueryValueExW(hKey, valueName.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(&val), &dataSize) == ERROR_SUCCESS) {
            info.dwordValue = val;
        }
    } else if ((type == REG_SZ || type == REG_EXPAND_SZ) && dataSize > 0) {
        std::wstring buf(dataSize / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(hKey, valueName.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &dataSize) == ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') {
                buf.pop_back();
            }
            info.stringValue = std::move(buf);
        }
    }

    RegCloseKey(hKey);
    return info;
}

bool RegistryHelper::SetDwordSafe(const std::wstring& subKey,
                                  const std::wstring& valueName,
                                  uint32_t value,
                                  std::wstring& outError) {
    HKEY hKey = nullptr;
    LONG status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, nullptr,
                                  REG_OPTION_NON_VOLATILE, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &hKey, nullptr);
    if (status != ERROR_SUCCESS) {
        outError = L"Falha ao criar/abrir chave: " + FormatWin32Error(status);
        return false;
    }

    DWORD dwVal = static_cast<DWORD>(value);
    status = RegSetValueExW(hKey, valueName.c_str(), 0, REG_DWORD,
                            reinterpret_cast<const BYTE*>(&dwVal), sizeof(dwVal));
    RegCloseKey(hKey);

    if (status != ERROR_SUCCESS) {
        outError = L"Falha ao gravar valor: " + FormatWin32Error(status);
        return false;
    }
    return true;
}

bool RegistryHelper::DeleteValueSafe(const std::wstring& subKey,
                                     const std::wstring& valueName,
                                     std::wstring& outError) {
    HKEY hKey = nullptr;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &hKey);
    if (status == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (status != ERROR_SUCCESS) {
        outError = L"Falha ao abrir chave: " + FormatWin32Error(status);
        return false;
    }

    status = RegDeleteValueW(hKey, valueName.c_str());
    RegCloseKey(hKey);

    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        outError = L"Falha ao remover valor: " + FormatWin32Error(status);
        return false;
    }
    return true;
}

std::filesystem::path RegistryHelper::CreateBackup(const std::vector<RegistrySpec>& specs,
                                                   const std::filesystem::path& backupRootDir,
                                                   std::wstring& outError) {
    std::error_code ec;
    std::filesystem::create_directories(backupRootDir, ec);
    if (ec) {
        outError = L"Nao foi possivel criar pasta de backup: " + backupRootDir.wstring();
        return {};
    }

    auto now = std::chrono::system_clock::now();
    std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
    localtime_s(&localTm, &nowTime);

    wchar_t tsBuf[32] = {};
    wcsftime(tsBuf, 32, L"%Y%m%d_%H%M%S", &localTm);

    char isoBuf[64] = {};
    strftime(isoBuf, sizeof(isoBuf), "%Y-%m-%dT%H:%M:%S", &localTm);

    std::filesystem::path backupFile = backupRootDir / (std::wstring(L"backup_registro_") + tsBuf + L".json");

    std::ostringstream json;
    json << "{\n";
    json << "  \"CreatedAt\": \"" << isoBuf << "\",\n";
    json << "  \"ComputerName\": \"" << EscapeJsonString(WideToUtf8(GetComputerNameStr())) << "\",\n";
    json << "  \"Entries\": [\n";

    std::set<std::wstring> seen;
    bool first = true;

    for (const auto& spec : specs) {
        std::wstring keyId = spec.subKey + L"|" + spec.valueName;
        std::transform(keyId.begin(), keyId.end(), keyId.begin(), ::towlower);
        if (!seen.insert(keyId).second) {
            continue;
        }

        RegistryValueInfo current = GetValueSafe(spec.subKey, spec.valueName);
        if (!first) {
            json << ",\n";
        }
        first = false;

        std::string fullPathUtf8 = WideToUtf8(L"HKLM:\\" + spec.subKey);
        json << "    {\n";
        json << "      \"Path\": \"" << EscapeJsonString(fullPathUtf8) << "\",\n";
        json << "      \"Name\": \"" << EscapeJsonString(WideToUtf8(spec.valueName)) << "\",\n";
        json << "      \"Existed\": " << (current.exists ? "true" : "false") << ",\n";

        if (!current.exists) {
            json << "      \"Value\": null,\n";
            json << "      \"Type\": null,\n";
        } else if (current.type == REG_DWORD) {
            json << "      \"Value\": " << current.dwordValue << ",\n";
            json << "      \"Type\": \"" << EscapeJsonString(WideToUtf8(current.typeName)) << "\",\n";
        } else {
            json << "      \"Value\": \"" << EscapeJsonString(WideToUtf8(current.stringValue)) << "\",\n";
            json << "      \"Type\": \"" << EscapeJsonString(WideToUtf8(current.typeName)) << "\",\n";
        }

        json << "      \"Description\": \"" << EscapeJsonString(WideToUtf8(spec.description)) << "\"\n";
        json << "    }";
    }

    json << "\n  ]\n";
    json << "}\n";

    std::ofstream ofs(backupFile, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        outError = L"Falha ao gravar arquivo de backup: " + backupFile.wstring();
        return {};
    }

    std::string payload = json.str();
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    ofs.close();
    return backupFile;
}

std::vector<BackupFileInfo> RegistryHelper::GetAvailableBackups(const std::filesystem::path& backupRootDir) {
    std::vector<BackupFileInfo> list;
    std::error_code ec;
    if (!std::filesystem::exists(backupRootDir, ec)) {
        return list;
    }

    struct EntryWithTime {
        BackupFileInfo info;
        std::filesystem::file_time_type mtime;
    };
    std::vector<EntryWithTime> temp;

    for (const auto& entry : std::filesystem::directory_iterator(backupRootDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::wstring fname = entry.path().filename().wstring();
        if (fname.rfind(L"backup_registro_", 0) == 0 && entry.path().extension() == L".json") {
            auto ftime = entry.last_write_time(ec);
            // Converte file_time_type para hora local de exibicao
            auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
            std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
            std::tm localTm{};
            localtime_s(&localTm, &tt);
            wchar_t timeStr[64] = {};
            wcsftime(timeStr, 64, L"%d/%m/%Y %H:%M:%S", &localTm);

            temp.push_back(EntryWithTime{
                BackupFileInfo{ entry.path(), fname, timeStr },
                ftime
            });
        }
    }

    std::sort(temp.begin(), temp.end(), [](const EntryWithTime& a, const EntryWithTime& b) {
        return a.mtime > b.mtime;
    });

    list.reserve(temp.size());
    for (auto& item : temp) {
        list.push_back(std::move(item.info));
    }
    return list;
}

std::vector<ActionResult> RegistryHelper::RestoreBackup(const std::filesystem::path& backupFilePath,
                                                        std::wstring& outFatalError) {
    std::vector<ActionResult> results;
    std::ifstream ifs(backupFilePath, std::ios::binary);
    if (!ifs.is_open()) {
        outFatalError = L"Arquivo de backup nao encontrado ou sem permissao de leitura.";
        return results;
    }

    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    std::string content = buffer.str();

    std::vector<BackupEntry> entries;
    MiniJsonParser parser(content);
    if (!parser.ParseBackupEntries(entries)) {
        outFatalError = L"Formato JSON invalido no arquivo de backup.";
        return results;
    }

    for (const auto& entry : entries) {
        std::wstring subKey = StripHklmPrefix(entry.path);
        std::wstring target = L"HKLM:\\" + subKey + L"\\" + entry.name;
        std::wstring err;

        if (entry.existed) {
            bool ok = false;
            if (entry.type == L"String" || entry.type == L"ExpandString") {
                HKEY hKey = nullptr;
                LONG st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, nullptr,
                                          REG_OPTION_NON_VOLATILE, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &hKey, nullptr);
                if (st == ERROR_SUCCESS) {
                    DWORD regType = (entry.type == L"ExpandString") ? REG_EXPAND_SZ : REG_SZ;
                    DWORD byteSize = static_cast<DWORD>((entry.stringValue.size() + 1) * sizeof(wchar_t));
                    st = RegSetValueExW(hKey, entry.name.c_str(), 0, regType,
                                        reinterpret_cast<const BYTE*>(entry.stringValue.c_str()), byteSize);
                    RegCloseKey(hKey);
                }
                ok = (st == ERROR_SUCCESS);
                if (!ok) err = FormatWin32Error(st);
            } else {
                ok = SetDwordSafe(subKey, entry.name, entry.numericValue, err);
            }

            if (ok) {
                std::wstring valText = entry.hasNumericValue ? std::to_wstring(entry.numericValue) : entry.stringValue;
                results.push_back(ActionResult{ target, true, L"Restaurado para " + valText, L"" });
            } else {
                results.push_back(ActionResult{ target, false, L"Erro: " + err, L"" });
            }
        } else {
            if (DeleteValueSafe(subKey, entry.name, err)) {
                results.push_back(ActionResult{ target, true, L"Removido (nao existia antes)", L"" });
            } else {
                results.push_back(ActionResult{ target, false, L"Erro: " + err, L"" });
            }
        }
    }

    return results;
}

} // namespace PrinterFixer
