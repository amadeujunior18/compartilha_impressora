#Requires -Version 5.1
<#
.SYNOPSIS
    Regras de correcao e diagnostico para erros de compartilhamento de impressora no Windows
    (0x00000040, 0x0000011b, 0x00000709, 0x00000bcb e bloqueios SMB/RPC do Windows 11).
#>

Set-StrictMode -Version Latest

function Get-PrinterRegistrySpecs {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [ValidateSet('Server', 'Client', 'All')]
        [string]$Profile
    )

    $allSpecs = @(
        # Erro 0x0000011b - Privacidade RPC (PrintNightmare)
        [PSCustomObject]@{
            Path        = 'HKLM:\SYSTEM\CurrentControlSet\Control\Print'
            Name        = 'RpcAuthnLevelPrivacyEnabled'
            Value       = 0
            Scope       = @('Server', 'Client')
            ErrorCodes  = '0x0000011b'
            Description = 'Desativa exigencia de privacidade RPC no Spooler'
        }

        # Erros 0x00000040 e 0x00000709 - RPC sobre Named Pipes (Windows 11 22H2+)
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\RPC'
            Name        = 'RpcUseNamedPipeProtocol'
            Value       = 1
            Scope       = @('Server', 'Client')
            ErrorCodes  = '0x00000040, 0x00000709'
            Description = 'Habilita RPC sobre Named Pipes para impressoras'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\RPC'
            Name        = 'RpcProtocols'
            Value       = 7
            Scope       = @('Server', 'Client')
            ErrorCodes  = '0x00000040, 0x00000709'
            Description = 'Permite protocolos RPC sobre Named Pipes e TCP'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\RPC'
            Name        = 'ForceKerberosForRpc'
            Value       = 0
            Scope       = @('Server', 'Client')
            ErrorCodes  = '0x00000040, 0x00000709'
            Description = 'Permite negociacao de autenticacao RPC alem de Kerberos'
        }

        # Erro 0x00000bcb - Point and Print Restrictions
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\PointAndPrint'
            Name        = 'RestrictDriverInstallationToAdministrators'
            Value       = 0
            Scope       = @('Server', 'Client')
            ErrorCodes  = '0x00000bcb'
            Description = 'Permite instalacao de drivers de impressora compartilhada'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\PointAndPrint'
            Name        = 'NoWarningNoElevationOnInstall'
            Value       = 1
            Scope       = @('Client')
            ErrorCodes  = '0x00000bcb'
            Description = 'Evita bloqueio de elevacao ao instalar driver compartilhado'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows NT\Printers\PointAndPrint'
            Name        = 'UpdatePromptSettings'
            Value       = 2
            Scope       = @('Client')
            ErrorCodes  = '0x00000bcb'
            Description = 'Nao exibe prompt de bloqueio ao atualizar driver'
        }

        # Erro 0x00000040 / SMB Guest e Assinatura SMB (Windows 11 24H2)
        [PSCustomObject]@{
            Path        = 'HKLM:\SYSTEM\CurrentControlSet\Services\LanmanServer\Parameters'
            Name        = 'RequireSecuritySignature'
            Value       = 0
            Scope       = @('Server')
            ErrorCodes  = '0x00000040'
            Description = 'Desativa obrigatoriedade de assinatura SMB no Servidor'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SYSTEM\CurrentControlSet\Services\LanmanWorkstation\Parameters'
            Name        = 'AllowInsecureGuestAuth'
            Value       = 1
            Scope       = @('Client')
            ErrorCodes  = '0x00000040'
            Description = 'Permite logon convidado SMB (compartilhamento sem senha)'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SYSTEM\CurrentControlSet\Services\LanmanWorkstation\Parameters'
            Name        = 'RequireSecuritySignature'
            Value       = 0
            Scope       = @('Client')
            ErrorCodes  = '0x00000040'
            Description = 'Desativa obrigatoriedade de assinatura SMB no Cliente'
        }
        [PSCustomObject]@{
            Path        = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\LanmanWorkstation'
            Name        = 'AllowInsecureGuestAuth'
            Value       = 1
            Scope       = @('Client')
            ErrorCodes  = '0x00000040'
            Description = 'Politica de grupo: permite logon convidado SMB'
        }
    )

    if ($Profile -eq 'All') {
        return $allSpecs
    }

    return @($allSpecs | Where-Object { $_.Scope -contains $Profile })
}

function Get-RequiredServices {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [ValidateSet('Server', 'Client', 'All')]
        [string]$Profile
    )

    switch ($Profile) {
        'Server' { return @('Spooler', 'LanmanServer', 'FDResPub', 'fdPHost') }
        'Client' { return @('Spooler', 'LanmanWorkstation', 'fdPHost') }
        'All'    { return @('Spooler', 'LanmanServer', 'LanmanWorkstation', 'FDResPub', 'fdPHost') }
    }
}

function Enable-PrinterFirewallRules {
    [CmdletBinding()]
    param()

    $results = [System.Collections.Generic.List[object]]::new()
    $rulePatterns = @(
        @{ Pattern = 'FPS-*'; Label = 'Compartilhamento de Arquivos e Impressoras (FPS-*)' },
        @{ Pattern = 'NETDIS-*'; Label = 'Descoberta de Rede (NETDIS-*)' }
    )

    foreach ($item in $rulePatterns) {
        try {
            $rules = @(Get-NetFirewallRule -Name $item.Pattern -ErrorAction Stop)
            if ($rules.Count -eq 0) {
                $results.Add([PSCustomObject]@{
                    Item    = $item.Label
                    Success = $false
                    Message = 'Nenhuma regra encontrada'
                })
                continue
            }

            $rules | Enable-NetFirewallRule -ErrorAction Stop
            $results.Add([PSCustomObject]@{
                Item    = $item.Label
                Success = $true
                Message = "$($rules.Count) regras habilitadas"
            })
        }
        catch {
            $results.Add([PSCustomObject]@{
                Item    = $item.Label
                Success = $false
                Message = "Erro: $($_.Exception.Message)"
            })
        }
    }

    return $results
}

function Repair-PrinterServices {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string[]]$ServiceNames,

        [switch]$ClearSpoolerQueue
    )

    $results = [System.Collections.Generic.List[object]]::new()

    foreach ($svcName in $ServiceNames) {
        try {
            $svc = Get-Service -Name $svcName -ErrorAction Stop

            Set-Service -Name $svcName -StartupType Automatic -ErrorAction Stop

            if ($svcName -eq 'Spooler') {
                if ($svc.Status -ne 'Stopped') {
                    Stop-Service -Name 'Spooler' -Force -ErrorAction Stop
                }

                if ($ClearSpoolerQueue) {
                    $spoolDir = Join-Path -Path $env:SystemRoot -ChildPath 'System32\spool\PRINTERS'
                    if (Test-Path -LiteralPath $spoolDir) {
                        Get-ChildItem -LiteralPath $spoolDir -File -ErrorAction SilentlyContinue |
                            Remove-Item -Force -ErrorAction SilentlyContinue
                    }
                }

                Start-Service -Name 'Spooler' -ErrorAction Stop
                $msg = if ($ClearSpoolerQueue) { 'Reiniciado (fila limpa) e definido como Automatico' } else { 'Reiniciado e definido como Automatico' }
            }
            else {
                if ($svc.Status -ne 'Running') {
                    Start-Service -Name $svcName -ErrorAction Stop
                }
                $msg = 'Em execucao e definido como Automatico'
            }

            $results.Add([PSCustomObject]@{
                Service = $svcName
                Success = $true
                Message = $msg
            })
        }
        catch {
            $results.Add([PSCustomObject]@{
                Service = $svcName
                Success = $false
                Message = "Erro: $($_.Exception.Message)"
            })
        }
    }

    return $results
}

function Invoke-PrinterFix {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [ValidateSet('Server', 'Client', 'All')]
        [string]$Profile,

        [Parameter(Mandatory)]
        [string]$BackupRootDir,

        [switch]$ClearSpoolerQueue
    )

    $specs = Get-PrinterRegistrySpecs -Profile $Profile
    $backupFile = New-RegistryBackup -Entries $specs -BackupRootDir $BackupRootDir

    $registryResults = [System.Collections.Generic.List[object]]::new()
    foreach ($spec in $specs) {
        try {
            Set-RegistryDwordSafe -Path $spec.Path -Name $spec.Name -Value $spec.Value
            $registryResults.Add([PSCustomObject]@{
                Target      = "$($spec.Path)\$($spec.Name)"
                Value       = $spec.Value
                ErrorCodes  = $spec.ErrorCodes
                Description = $spec.Description
                Success     = $true
                Message     = 'Aplicado'
            })
        }
        catch {
            $registryResults.Add([PSCustomObject]@{
                Target      = "$($spec.Path)\$($spec.Name)"
                Value       = $spec.Value
                ErrorCodes  = $spec.ErrorCodes
                Description = $spec.Description
                Success     = $false
                Message     = $_.Exception.Message
            })
        }
    }

    $firewallResults = Enable-PrinterFirewallRules

    $services = Get-RequiredServices -Profile $Profile
    $serviceResults = Repair-PrinterServices -ServiceNames $services -ClearSpoolerQueue:$ClearSpoolerQueue

    return [PSCustomObject]@{
        Profile         = $Profile
        BackupFile      = $backupFile
        RegistryResults = $registryResults
        FirewallResults = $firewallResults
        ServiceResults  = $serviceResults
    }
}

function Get-PrinterDiagnostics {
    [CmdletBinding()]
    param()

    $os = Get-CimInstance -ClassName Win32_OperatingSystem
    $specs = Get-PrinterRegistrySpecs -Profile 'All'

    $registryChecks = foreach ($spec in $specs) {
        $current = Get-RegistryValueSafe -Path $spec.Path -Name $spec.Name
        $status = if (-not $current.Exists) {
            'Ausente'
        }
        elseif ([int]$current.Value -eq $spec.Value) {
            'OK'
        }
        else {
            "Divergente (atual=$($current.Value), esperado=$($spec.Value))"
        }

        [PSCustomObject]@{
            Name       = $spec.Name
            Scope      = ($spec.Scope -join '/')
            ErrorCodes = $spec.ErrorCodes
            Expected   = $spec.Value
            Current    = if ($current.Exists) { $current.Value } else { '<nao definido>' }
            Status     = $status
            Path       = $spec.Path
        }
    }

    $serviceNames = Get-RequiredServices -Profile 'All'
    $serviceChecks = foreach ($svcName in $serviceNames) {
        $svc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
        if ($null -eq $svc) {
            [PSCustomObject]@{
                Name        = $svcName
                Status      = 'Nao encontrado'
                StartupType = 'N/A'
            }
        }
        else {
            [PSCustomObject]@{
                Name        = $svc.Name
                Status      = $svc.Status.ToString()
                StartupType = $svc.StartType.ToString()
            }
        }
    }

    $networkProfiles = @(Get-NetConnectionProfile -ErrorAction SilentlyContinue | ForEach-Object {
        [PSCustomObject]@{
            Name             = $_.Name
            InterfaceAlias   = $_.InterfaceAlias
            NetworkCategory  = $_.NetworkCategory.ToString()
            IsPublicWarning  = ($_.NetworkCategory.ToString() -eq 'Public')
        }
    })

    $fpsRules = @(Get-NetFirewallRule -Name 'FPS-*' -ErrorAction SilentlyContinue)
    $fpsEnabled = @($fpsRules | Where-Object { $_.Enabled -eq 'True' }).Count

    return [PSCustomObject]@{
        ComputerName    = $env:COMPUTERNAME
        OsCaption       = $os.Caption
        OsVersion       = "$($os.Version) (Build $($os.BuildNumber))"
        RegistryChecks  = $registryChecks
        ServiceChecks   = $serviceChecks
        NetworkProfiles = $networkProfiles
        FirewallSummary = [PSCustomObject]@{
            TotalFpsRules   = $fpsRules.Count
            EnabledFpsRules = $fpsEnabled
        }
    }
}

function Test-PrintServerConnectivity {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string]$ServerHost
    )

    $cleanHost = $ServerHost.Trim().TrimStart('\')
    if ([string]::IsNullOrWhiteSpace($cleanHost)) {
        throw 'Informe um IP ou nome de computador valido.'
    }

    $pingOk = Test-Connection -ComputerName $cleanHost -Count 2 -Quiet -ErrorAction SilentlyContinue
    $smbTest = Test-NetConnection -ComputerName $cleanHost -Port 445 -WarningAction SilentlyContinue
    $rpcTest = Test-NetConnection -ComputerName $cleanHost -Port 135 -WarningAction SilentlyContinue

    return [PSCustomObject]@{
        ServerHost  = $cleanHost
        PingSuccess = [bool]$pingOk
        Port445Open = [bool]$smbTest.TcpTestSucceeded
        Port135Open = [bool]$rpcTest.TcpTestSucceeded
        RemoteIp    = $smbTest.RemoteAddress.IPAddressToString
    }
}
