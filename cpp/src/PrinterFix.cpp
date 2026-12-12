#include "PrinterFix.hpp"
#include "RegistryHelper.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <netfw.h>
#include <netlistmgr.h>
#include <oleauto.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <sstream>

namespace PrinterFixer {

namespace {

class ScopedCom {
public:
    ScopedCom() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized_ = SUCCEEDED(hr);
    }
    ~ScopedCom() {
        if (initialized_) {
            CoUninitialize();
        }
    }
    bool Ok() const { return initialized_; }

private:
    bool initialized_ = false;
};

std::wstring TrimAndCleanHost(const std::wstring& input) {
    size_t start = 0;
    while (start < input.size() && (std::iswspace(input[start]) || input[start] == L'\\')) {
        start++;
    }
    size_t end = input.size();
    while (end > start && std::iswspace(input[end - 1])) {
        end--;
    }
    return input.substr(start, end - start);
}

bool StartsWithCaseInsensitive(const std::wstring& text, const std::wstring& prefix) {
    if (text.size() < prefix.size()) return false;
    return _wcsnicmp(text.c_str(), prefix.c_str(), prefix.size()) == 0;
}

bool ContainsCaseInsensitive(const std::wstring& text, const std::wstring& sub) {
    if (sub.empty()) return true;
    std::wstring lowText = text;
    std::wstring lowSub = sub;
    std::transform(lowText.begin(), lowText.end(), lowText.begin(), ::towlower);
    std::transform(lowSub.begin(), lowSub.end(), lowSub.begin(), ::towlower);
    return lowText.find(lowSub) != std::wstring::npos;
}

std::wstring GetComputerNameSafe() {
    wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(buf, &size)) {
        return std::wstring(buf, size);
    }
    return L"UNKNOWN";
}

std::wstring GetUserNameSafe() {
    wchar_t buf[256] = {};
    DWORD size = 256;
    if (GetUserNameW(buf, &size) && size > 0) {
        return std::wstring(buf, size - 1);
    }
    return L"UNKNOWN";
}

void GetOsInfo(std::wstring& outCaption, std::wstring& outVersion) {
    auto prodName = RegistryHelper::GetValueSafe(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    auto displayVer = RegistryHelper::GetValueSafe(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    auto buildStr = RegistryHelper::GetValueSafe(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber");

    DWORD major = 10, minor = 0, build = 0;
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (hNtdll) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(hNtdll, "RtlGetVersion"));
        if (fn) {
            RTL_OSVERSIONINFOW rovi{};
            rovi.dwOSVersionInfoSize = sizeof(rovi);
            if (fn(&rovi) == 0) {
                major = rovi.dwMajorVersion;
                minor = rovi.dwMinorVersion;
                build = rovi.dwBuildNumber;
            }
        }
    }

    if (build == 0 && buildStr.exists && !buildStr.stringValue.empty()) {
        build = static_cast<DWORD>(_wtoi(buildStr.stringValue.c_str()));
    }

    std::wstring caption = prodName.exists && !prodName.stringValue.empty()
        ? prodName.stringValue
        : L"Microsoft Windows";

    // No Windows 11 (Build >= 22000), ProductName no Registro ainda pode dizer "Windows 10"
    if (build >= 22000) {
        size_t pos = caption.find(L"Windows 10");
        if (pos != std::wstring::npos) {
            caption.replace(pos, 10, L"Windows 11");
        }
    }

    outCaption = caption;

    std::wostringstream oss;
    oss << major << L"." << minor << L" (Build " << build << L")";
    if (displayVer.exists && !displayVer.stringValue.empty()) {
        oss << L" - " << displayVer.stringValue;
    }
    outVersion = oss.str();
}

std::wstring ServiceStateToString(DWORD state) {
    switch (state) {
        case SERVICE_STOPPED:          return L"Stopped";
        case SERVICE_START_PENDING:    return L"StartPending";
        case SERVICE_STOP_PENDING:     return L"StopPending";
        case SERVICE_RUNNING:          return L"Running";
        case SERVICE_CONTINUE_PENDING: return L"ContinuePending";
        case SERVICE_PAUSE_PENDING:    return L"PausePending";
        case SERVICE_PAUSED:           return L"Paused";
        default:                       return L"Unknown";
    }
}

std::wstring ServiceStartTypeToString(DWORD startType) {
    switch (startType) {
        case SERVICE_BOOT_START:   return L"Boot";
        case SERVICE_SYSTEM_START: return L"System";
        case SERVICE_AUTO_START:   return L"Automatic";
        case SERVICE_DEMAND_START: return L"Manual";
        case SERVICE_DISABLED:     return L"Disabled";
        default:                   return L"Unknown";
    }
}

bool WaitForServiceState(SC_HANDLE hSvc, DWORD desiredState, DWORD timeoutMs) {
    DWORD startTick = GetTickCount();
    SERVICE_STATUS_PROCESS ssp{};
    DWORD bytesNeeded = 0;

    while (true) {
        if (!QueryServiceStatusEx(hSvc, SC_STATUS_PROCESS_INFO,
                                  reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
            return false;
        }
        if (ssp.dwCurrentState == desiredState) {
            return true;
        }
        if (GetTickCount() - startTick >= timeoutMs) {
            return false;
        }
        Sleep(200);
    }
}

void ClearSpoolerQueueFiles() {
    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0) return;

    std::filesystem::path spoolDir = std::filesystem::path(winDir) / L"System32" / L"spool" / L"PRINTERS";
    std::error_code ec;
    if (!std::filesystem::exists(spoolDir, ec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(spoolDir, ec)) {
        if (entry.is_regular_file(ec)) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

bool TestTcpPort(const sockaddr_in& addrTemplate, uint16_t port, int timeoutMs) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) return false;

    u_long nonBlocking = 1;
    ioctlsocket(sock, FIONBIO, &nonBlocking);

    sockaddr_in target = addrTemplate;
    target.sin_port = htons(port);

    int res = connect(sock, reinterpret_cast<const sockaddr*>(&target), sizeof(target));
    bool open = false;

    if (res == 0) {
        open = true;
    } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(sock, &writeSet);

        timeval tv{};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;

        int sel = select(0, nullptr, &writeSet, nullptr, &tv);
        if (sel > 0 && FD_ISSET(sock, &writeSet)) {
            int soError = 0;
            int len = sizeof(soError);
            if (getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &len) == 0 && soError == 0) {
                open = true;
            }
        }
    }

    closesocket(sock);
    return open;
}

bool IsRuleInCategory(INetFwRule* rule, bool isFps) {
    BSTR bstrGrouping = nullptr;
    BSTR bstrName = nullptr;
    rule->get_Grouping(&bstrGrouping);
    rule->get_Name(&bstrName);

    std::wstring grouping = bstrGrouping ? std::wstring(bstrGrouping) : L"";
    std::wstring name = bstrName ? std::wstring(bstrName) : L"";

    if (bstrGrouping) SysFreeString(bstrGrouping);
    if (bstrName) SysFreeString(bstrName);

    if (isFps) {
        // Recurso oficial do Windows para "File and Printer Sharing": @FirewallAPI.dll,-28502
        return ContainsCaseInsensitive(grouping, L"-28502") ||
               ContainsCaseInsensitive(grouping, L"File and Printer Sharing") ||
               ContainsCaseInsensitive(grouping, L"Compartilhamento de Arquivos e Impressoras") ||
               StartsWithCaseInsensitive(name, L"FPS-");
    } else {
        // Recurso oficial do Windows para "Network Discovery": @FirewallAPI.dll,-32752
        return ContainsCaseInsensitive(grouping, L"-32752") ||
               ContainsCaseInsensitive(grouping, L"Network Discovery") ||
               ContainsCaseInsensitive(grouping, L"Descoberta de Rede") ||
               StartsWithCaseInsensitive(name, L"NETDIS-");
    }
}

void QueryFpsFirewallSummary(int& outTotal, int& outEnabled) {
    outTotal = 0;
    outEnabled = 0;

    ScopedCom com;
    INetFwPolicy2* policy = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(INetFwPolicy2), reinterpret_cast<void**>(&policy));
    if (FAILED(hr) || !policy) return;

    INetFwRules* rules = nullptr;
    if (SUCCEEDED(policy->get_Rules(&rules)) && rules) {
        IUnknown* pUnk = nullptr;
        if (SUCCEEDED(rules->get__NewEnum(&pUnk)) && pUnk) {
            IEnumVARIANT* pEnum = nullptr;
            if (SUCCEEDED(pUnk->QueryInterface(__uuidof(IEnumVARIANT), reinterpret_cast<void**>(&pEnum))) && pEnum) {
                VARIANT var;
                VariantInit(&var);
                ULONG fetched = 0;
                while (pEnum->Next(1, &var, &fetched) == S_OK && fetched == 1) {
                    if (var.vt == VT_DISPATCH && var.pdispVal) {
                        INetFwRule* rule = nullptr;
                        if (SUCCEEDED(var.pdispVal->QueryInterface(__uuidof(INetFwRule), reinterpret_cast<void**>(&rule))) && rule) {
                            if (IsRuleInCategory(rule, true)) {
                                outTotal++;
                                VARIANT_BOOL enabled = VARIANT_FALSE;
                                if (SUCCEEDED(rule->get_Enabled(&enabled)) && enabled == VARIANT_TRUE) {
                                    outEnabled++;
                                }
                            }
                            rule->Release();
                        }
                    }
                    VariantClear(&var);
                }
                pEnum->Release();
            }
            pUnk->Release();
        }
        rules->Release();
    }
    policy->Release();
}

std::vector<NetworkProfileItem> QueryNetworkProfiles() {
    std::vector<NetworkProfileItem> items;
    ScopedCom com;

    INetworkListManager* nlm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                  IID_INetworkListManager, reinterpret_cast<void**>(&nlm));
    if (FAILED(hr) || !nlm) return items;

    IEnumNetworks* enumNets = nullptr;
    if (SUCCEEDED(nlm->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &enumNets)) && enumNets) {
        INetwork* net = nullptr;
        ULONG fetched = 0;
        while (enumNets->Next(1, &net, &fetched) == S_OK && fetched == 1 && net) {
            BSTR bstrName = nullptr;
            NLM_NETWORK_CATEGORY cat = NLM_NETWORK_CATEGORY_PUBLIC;

            net->GetName(&bstrName);
            net->GetCategory(&cat);

            NetworkProfileItem item;
            item.name = bstrName ? std::wstring(bstrName) : L"(Sem nome)";
            if (bstrName) SysFreeString(bstrName);

            switch (cat) {
                case NLM_NETWORK_CATEGORY_PUBLIC:
                    item.category = L"Public";
                    item.isPublicWarning = true;
                    break;
                case NLM_NETWORK_CATEGORY_PRIVATE:
                    item.category = L"Private";
                    item.isPublicWarning = false;
                    break;
                case NLM_NETWORK_CATEGORY_DOMAIN_AUTHENTICATED:
                    item.category = L"DomainAuthenticated";
                    item.isPublicWarning = false;
                    break;
                default:
                    item.category = L"Unknown";
                    item.isPublicWarning = false;
                    break;
            }
            items.push_back(std::move(item));
            net->Release();
        }
        enumNets->Release();
    }
    nlm->Release();
    return items;
}

} // namespace

bool PrinterFix::IsAdministrator() {
    BOOL isAdmin = FALSE;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID adminGroup = nullptr;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin == TRUE;
}

std::vector<RegistrySpec> PrinterFix::GetRegistrySpecs(FixProfile profile) {
    const std::vector<RegistrySpec> allSpecs = {
        // Erro 0x0000011b - Privacidade RPC (PrintNightmare)
        {
            L"SYSTEM\\CurrentControlSet\\Control\\Print",
            L"RpcAuthnLevelPrivacyEnabled",
            0, true, true, L"0x0000011b",
            L"Desativa exigencia de privacidade RPC no Spooler"
        },
        // Erros 0x00000040 e 0x00000709 - RPC sobre Named Pipes (Windows 11 22H2+)
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\RPC",
            L"RpcUseNamedPipeProtocol",
            1, true, true, L"0x00000040, 0x00000709",
            L"Habilita RPC sobre Named Pipes para impressoras"
        },
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\RPC",
            L"RpcProtocols",
            7, true, true, L"0x00000040, 0x00000709",
            L"Permite protocolos RPC sobre Named Pipes e TCP"
        },
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\RPC",
            L"ForceKerberosForRpc",
            0, true, true, L"0x00000040, 0x00000709",
            L"Permite negociacao de autenticacao RPC alem de Kerberos"
        },
        // Erro 0x00000bcb - Point and Print Restrictions
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\PointAndPrint",
            L"RestrictDriverInstallationToAdministrators",
            0, true, true, L"0x00000bcb",
            L"Permite instalacao de drivers de impressora compartilhada"
        },
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\PointAndPrint",
            L"NoWarningNoElevationOnInstall",
            1, false, true, L"0x00000bcb",
            L"Evita bloqueio de elevacao ao instalar driver compartilhado"
        },
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Printers\\PointAndPrint",
            L"UpdatePromptSettings",
            2, false, true, L"0x00000bcb",
            L"Nao exibe prompt de bloqueio ao atualizar driver"
        },
        // Erro 0x00000040 / SMB Guest e Assinatura SMB (Windows 11 24H2)
        {
            L"SYSTEM\\CurrentControlSet\\Services\\LanmanServer\\Parameters",
            L"RequireSecuritySignature",
            0, true, false, L"0x00000040",
            L"Desativa obrigatoriedade de assinatura SMB no Servidor"
        },
        {
            L"SYSTEM\\CurrentControlSet\\Services\\LanmanWorkstation\\Parameters",
            L"AllowInsecureGuestAuth",
            1, false, true, L"0x00000040",
            L"Permite logon convidado SMB (compartilhamento sem senha)"
        },
        {
            L"SYSTEM\\CurrentControlSet\\Services\\LanmanWorkstation\\Parameters",
            L"RequireSecuritySignature",
            0, false, true, L"0x00000040",
            L"Desativa obrigatoriedade de assinatura SMB no Cliente"
        },
        {
            L"SOFTWARE\\Policies\\Microsoft\\Windows\\LanmanWorkstation",
            L"AllowInsecureGuestAuth",
            1, false, true, L"0x00000040",
            L"Politica de grupo: permite logon convidado SMB"
        }
    };

    if (profile == FixProfile::All) {
        return allSpecs;
    }

    std::vector<RegistrySpec> filtered;
    for (const auto& spec : allSpecs) {
        if ((profile == FixProfile::Server && spec.applyServer) ||
            (profile == FixProfile::Client && spec.applyClient)) {
            filtered.push_back(spec);
        }
    }
    return filtered;
}

std::vector<std::wstring> PrinterFix::GetRequiredServices(FixProfile profile) {
    switch (profile) {
        case FixProfile::Server:
            return { L"Spooler", L"LanmanServer", L"FDResPub", L"fdPHost" };
        case FixProfile::Client:
            return { L"Spooler", L"LanmanWorkstation", L"fdPHost" };
        case FixProfile::All:
            return { L"Spooler", L"LanmanServer", L"LanmanWorkstation", L"FDResPub", L"fdPHost" };
    }
    return { L"Spooler" };
}

std::vector<ActionResult> PrinterFix::EnableFirewallRules() {
    std::vector<ActionResult> results;
    ScopedCom com;

    INetFwPolicy2* policy = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(INetFwPolicy2), reinterpret_cast<void**>(&policy));
    if (FAILED(hr) || !policy) {
        results.push_back({ L"Firewall do Windows", false, L"Falha ao inicializar API COM do Firewall.", L"" });
        return results;
    }

    INetFwRules* rules = nullptr;
    hr = policy->get_Rules(&rules);
    if (FAILED(hr) || !rules) {
        policy->Release();
        results.push_back({ L"Firewall do Windows", false, L"Nao foi possivel listar regras do Firewall.", L"" });
        return results;
    }

    int fpsEnabledCount = 0;
    int netdisEnabledCount = 0;

    IUnknown* pUnk = nullptr;
    if (SUCCEEDED(rules->get__NewEnum(&pUnk)) && pUnk) {
        IEnumVARIANT* pEnum = nullptr;
        if (SUCCEEDED(pUnk->QueryInterface(__uuidof(IEnumVARIANT), reinterpret_cast<void**>(&pEnum))) && pEnum) {
            VARIANT var;
            VariantInit(&var);
            ULONG fetched = 0;
            while (pEnum->Next(1, &var, &fetched) == S_OK && fetched == 1) {
                if (var.vt == VT_DISPATCH && var.pdispVal) {
                    INetFwRule* rule = nullptr;
                    if (SUCCEEDED(var.pdispVal->QueryInterface(__uuidof(INetFwRule), reinterpret_cast<void**>(&rule))) && rule) {
                        long profiles = 0;
                        rule->get_Profiles(&profiles);

                        // Evita habilitar regras exclusivas do perfil Publico por seguranca
                        bool safeProfile = (profiles & (NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_DOMAIN)) != 0;

                        if (safeProfile && IsRuleInCategory(rule, true)) {
                            if (SUCCEEDED(rule->put_Enabled(VARIANT_TRUE))) {
                                fpsEnabledCount++;
                            }
                        } else if (safeProfile && IsRuleInCategory(rule, false)) {
                            if (SUCCEEDED(rule->put_Enabled(VARIANT_TRUE))) {
                                netdisEnabledCount++;
                            }
                        }
                        rule->Release();
                    }
                }
                VariantClear(&var);
            }
            pEnum->Release();
        }
        pUnk->Release();
    }

    rules->Release();
    policy->Release();

    results.push_back({
        L"Compartilhamento de Arquivos e Impressoras (Privado/Dominio)",
        fpsEnabledCount > 0,
        fpsEnabledCount > 0
            ? (std::to_wstring(fpsEnabledCount) + L" regras habilitadas")
            : L"Nenhuma regra encontrada",
        L""
    });

    results.push_back({
        L"Descoberta de Rede (Privado/Dominio)",
        netdisEnabledCount > 0,
        netdisEnabledCount > 0
            ? (std::to_wstring(netdisEnabledCount) + L" regras habilitadas")
            : L"Nenhuma regra encontrada",
        L""
    });

    return results;
}

std::vector<ActionResult> PrinterFix::RepairServices(const std::vector<std::wstring>& serviceNames,
                                                     bool clearSpoolerQueue) {
    std::vector<ActionResult> results;
    SC_HANDLE hScm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!hScm) {
        results.push_back({ L"Service Control Manager", false,
                            L"Erro ao abrir SCM: " + RegistryHelper::FormatWin32Error(GetLastError()), L"" });
        return results;
    }

    for (const auto& svcName : serviceNames) {
        SC_HANDLE hSvc = OpenServiceW(hScm, svcName.c_str(),
                                      SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_STOP);
        if (!hSvc) {
            results.push_back({ svcName, false,
                                L"Erro ao abrir servico: " + RegistryHelper::FormatWin32Error(GetLastError()), L"" });
            continue;
        }

        bool ok = true;
        std::wstring msg;

        if (!ChangeServiceConfigW(hSvc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
            ok = false;
            msg = L"Falha ao definir inicializacao Automatica: " + RegistryHelper::FormatWin32Error(GetLastError());
        }

        SERVICE_STATUS_PROCESS ssp{};
        DWORD bytesNeeded = 0;
        if (ok && !QueryServiceStatusEx(hSvc, SC_STATUS_PROCESS_INFO,
                                        reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
            ok = false;
            msg = L"Falha ao consultar status: " + RegistryHelper::FormatWin32Error(GetLastError());
        }

        if (ok) {
            if (_wcsicmp(svcName.c_str(), L"Spooler") == 0) {
                if (ssp.dwCurrentState != SERVICE_STOPPED) {
                    SERVICE_STATUS ss{};
                    ControlService(hSvc, SERVICE_CONTROL_STOP, &ss);
                    WaitForServiceState(hSvc, SERVICE_STOPPED, 10000);
                }

                if (clearSpoolerQueue) {
                    ClearSpoolerQueueFiles();
                }

                if (!StartServiceW(hSvc, 0, nullptr)) {
                    DWORD err = GetLastError();
                    if (err != ERROR_SERVICE_ALREADY_RUNNING) {
                        ok = false;
                        msg = L"Falha ao iniciar Spooler: " + RegistryHelper::FormatWin32Error(err);
                    }
                } else {
                    WaitForServiceState(hSvc, SERVICE_RUNNING, 10000);
                }

                if (ok) {
                    msg = clearSpoolerQueue
                        ? L"Reiniciado (fila limpa) e definido como Automatico"
                        : L"Reiniciado e definido como Automatico";
                }
            } else {
                if (ssp.dwCurrentState != SERVICE_RUNNING) {
                    if (!StartServiceW(hSvc, 0, nullptr)) {
                        DWORD err = GetLastError();
                        if (err != ERROR_SERVICE_ALREADY_RUNNING) {
                            ok = false;
                            msg = L"Falha ao iniciar servico: " + RegistryHelper::FormatWin32Error(err);
                        }
                    } else {
                        WaitForServiceState(hSvc, SERVICE_RUNNING, 8000);
                    }
                }
                if (ok) {
                    msg = L"Em execucao e definido como Automatico";
                }
            }
        }

        CloseServiceHandle(hSvc);
        results.push_back({ svcName, ok, msg, L"" });
    }

    CloseServiceHandle(hScm);
    return results;
}

FixSummary PrinterFix::ApplyFix(FixProfile profile,
                                const std::filesystem::path& backupRootDir,
                                bool clearSpoolerQueue,
                                std::wstring& outFatalError) {
    FixSummary summary;
    summary.profile = profile;

    auto specs = GetRegistrySpecs(profile);

    std::wstring backupErr;
    summary.backupFile = RegistryHelper::CreateBackup(specs, backupRootDir, backupErr);
    if (summary.backupFile.empty()) {
        outFatalError = backupErr;
        return summary;
    }

    for (const auto& spec : specs) {
        std::wstring err;
        bool ok = RegistryHelper::SetDwordSafe(spec.subKey, spec.valueName, spec.expectedValue, err);
        summary.registryResults.push_back({
            spec.FullDisplayPath(),
            ok,
            ok ? (L"= " + std::to_wstring(spec.expectedValue) + L" (Aplicado)") : err,
            spec.description + L" (" + spec.errorCodes + L")"
        });
    }

    summary.firewallResults = EnableFirewallRules();

    auto services = GetRequiredServices(profile);
    summary.serviceResults = RepairServices(services, clearSpoolerQueue);

    return summary;
}

DiagnosticsReport PrinterFix::RunDiagnostics() {
    DiagnosticsReport report;
    report.computerName = GetComputerNameSafe();
    report.userName = GetUserNameSafe();
    GetOsInfo(report.osCaption, report.osVersion);
    report.networkProfiles = QueryNetworkProfiles();
    QueryFpsFirewallSummary(report.totalFpsRules, report.enabledFpsRules);

    // Servicos
    SC_HANDLE hScm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    auto serviceNames = GetRequiredServices(FixProfile::All);
    for (const auto& svcName : serviceNames) {
        ServiceCheckItem item;
        item.name = svcName;
        if (!hScm) {
            item.status = L"Erro SCM";
            item.startupType = L"N/A";
            report.serviceChecks.push_back(std::move(item));
            continue;
        }

        SC_HANDLE hSvc = OpenServiceW(hScm, svcName.c_str(), SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
        if (!hSvc) {
            item.status = L"Nao encontrado";
            item.startupType = L"N/A";
        } else {
            SERVICE_STATUS_PROCESS ssp{};
            DWORD bytesNeeded = 0;
            if (QueryServiceStatusEx(hSvc, SC_STATUS_PROCESS_INFO,
                                     reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
                item.status = ServiceStateToString(ssp.dwCurrentState);
                item.isRunning = (ssp.dwCurrentState == SERVICE_RUNNING);
            } else {
                item.status = L"Desconhecido";
            }

            DWORD cfgBytes = 0;
            QueryServiceConfigW(hSvc, nullptr, 0, &cfgBytes);
            if (cfgBytes > 0) {
                std::vector<BYTE> buf(cfgBytes);
                auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
                if (QueryServiceConfigW(hSvc, cfg, cfgBytes, &cfgBytes)) {
                    item.startupType = ServiceStartTypeToString(cfg->dwStartType);
                }
            }
            CloseServiceHandle(hSvc);
        }
        report.serviceChecks.push_back(std::move(item));
    }
    if (hScm) CloseServiceHandle(hScm);

    // Registro
    auto specs = GetRegistrySpecs(FixProfile::All);
    for (const auto& spec : specs) {
        auto current = RegistryHelper::GetValueSafe(spec.subKey, spec.valueName);
        RegistryCheckItem check;
        check.name = spec.valueName;
        check.fullPath = spec.FullDisplayPath();
        check.scope = spec.ScopeLabel();
        check.errorCodes = spec.errorCodes;
        check.expectedValue = spec.expectedValue;

        if (!current.exists) {
            check.currentDisplay = L"<nao definido>";
            check.status = L"Ausente";
        } else if (current.type == REG_DWORD) {
            check.currentDisplay = std::to_wstring(current.dwordValue);
            if (current.dwordValue == spec.expectedValue) {
                check.status = L"OK";
            } else {
                check.status = L"Divergente (atual=" + std::to_wstring(current.dwordValue) +
                               L", esperado=" + std::to_wstring(spec.expectedValue) + L")";
            }
        } else {
            check.currentDisplay = current.stringValue.empty() ? (L"<" + current.typeName + L">") : current.stringValue;
            check.status = L"Tipo inesperado (" + current.typeName + L")";
        }

        report.registryChecks.push_back(std::move(check));
    }

    return report;
}

ConnectivityResult PrinterFix::TestServerConnectivity(const std::wstring& serverHost) {
    ConnectivityResult res;
    res.serverHost = TrimAndCleanHost(serverHost);
    if (res.serverHost.empty()) {
        res.errorMessage = L"Informe um IP ou nome de computador valido.";
        return res;
    }

    WSADATA wsaData{};
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        res.errorMessage = L"Falha ao inicializar Winsock.";
        return res;
    }

    ADDRINFOW hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    ADDRINFOW* addrList = nullptr;
    int gaiRes = GetAddrInfoW(res.serverHost.c_str(), nullptr, &hints, &addrList);
    if (gaiRes != 0 || !addrList) {
        res.errorMessage = L"Nao foi possivel resolver o host '" + res.serverHost + L"' (DNS/NetBIOS).";
        WSACleanup();
        return res;
    }

    sockaddr_in ipv4Addr = *reinterpret_cast<sockaddr_in*>(addrList->ai_addr);
    FreeAddrInfoW(addrList);

    wchar_t ipBuf[INET_ADDRSTRLEN] = {};
    InetNtopW(AF_INET, &ipv4Addr.sin_addr, ipBuf, INET_ADDRSTRLEN);
    res.resolvedIp = ipBuf;
    res.dnsResolved = true;

    // Ping ICMP
    HANDLE hIcmp = IcmpCreateFile();
    if (hIcmp != INVALID_HANDLE_VALUE) {
        const char sendData[] = "PrinterFixPing";
        BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64] = {};
        DWORD replyCount = IcmpSendEcho(hIcmp, ipv4Addr.sin_addr.S_un.S_addr,
                                        const_cast<char*>(sendData), sizeof(sendData) - 1,
                                        nullptr, replyBuf, sizeof(replyBuf), 1500);
        if (replyCount > 0) {
            auto* echoReply = reinterpret_cast<ICMP_ECHO_REPLY*>(replyBuf);
            if (echoReply->Status == IP_SUCCESS) {
                res.pingSuccess = true;
                res.pingMs = echoReply->RoundTripTime;
            }
        }
        IcmpCloseHandle(hIcmp);
    }

    // Portas TCP 445 (SMB) e 135 (RPC)
    res.port445Open = TestTcpPort(ipv4Addr, 445, 2500);
    res.port135Open = TestTcpPort(ipv4Addr, 135, 2500);

    WSACleanup();
    return res;
}

} // namespace PrinterFixer
