#Requires -Version 5.1
<#
.SYNOPSIS
    Utilitarios de manipulacao segura do Registro do Windows, backup e restauracao.
#>

Set-StrictMode -Version Latest

function Get-RegistryValueSafe {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string]$Path,

        [Parameter(Mandatory)]
        [string]$Name
    )

    if (-not (Test-Path -LiteralPath $Path)) {
        return [PSCustomObject]@{
            Exists = $false
            Value  = $null
            Type   = $null
        }
    }

    try {
        $item = Get-Item -LiteralPath $Path -ErrorAction Stop
        $valueNames = $item.GetValueNames()
        if ($valueNames -contains $Name) {
            return [PSCustomObject]@{
                Exists = $true
                Value  = $item.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                Type   = $item.GetValueKind($Name).ToString()
            }
        }
    }
    catch {
        Write-Warning "Falha ao ler '$Path\$Name': $($_.Exception.Message)"
    }

    return [PSCustomObject]@{
        Exists = $false
        Value  = $null
        Type   = $null
    }
}

function Set-RegistryDwordSafe {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string]$Path,

        [Parameter(Mandatory)]
        [string]$Name,

        [Parameter(Mandatory)]
        [int]$Value
    )

    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }

    New-ItemProperty -LiteralPath $Path -Name $Name -Value $Value -PropertyType DWord -Force -ErrorAction Stop | Out-Null
}

function New-RegistryBackup {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [array]$Entries,

        [Parameter(Mandatory)]
        [string]$BackupRootDir
    )

    if (-not (Test-Path -LiteralPath $BackupRootDir)) {
        New-Item -Path $BackupRootDir -ItemType Directory -Force | Out-Null
    }

    $timestamp = Get-Date -Format 'yyyyMMdd_HHmmss'
    $backupFile = Join-Path -Path $BackupRootDir -ChildPath "backup_registro_$timestamp.json"

    $snapshot = [System.Collections.Generic.List[object]]::new()
    $seenKeys = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)

    foreach ($entry in $Entries) {
        $uniqueId = "$($entry.Path)|$($entry.Name)"
        if (-not $seenKeys.Add($uniqueId)) {
            continue
        }

        $current = Get-RegistryValueSafe -Path $entry.Path -Name $entry.Name
        $snapshot.Add([PSCustomObject]@{
            Path        = $entry.Path
            Name        = $entry.Name
            Existed     = $current.Exists
            Value       = $current.Value
            Type        = $current.Type
            Description = $entry.Description
        })
    }

    $payload = [PSCustomObject]@{
        CreatedAt    = (Get-Date).ToString('o')
        ComputerName = $env:COMPUTERNAME
        Entries      = $snapshot
    }

    $payload | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $backupFile -Encoding UTF8
    return $backupFile
}

function Get-AvailableBackups {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string]$BackupRootDir
    )

    if (-not (Test-Path -LiteralPath $BackupRootDir)) {
        return @()
    }

    return @(Get-ChildItem -LiteralPath $BackupRootDir -Filter 'backup_registro_*.json' -File |
        Sort-Object -Property LastWriteTime -Descending)
}

function Restore-RegistryBackup {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)]
        [string]$BackupFilePath
    )

    if (-not (Test-Path -LiteralPath $BackupFilePath)) {
        throw "Arquivo de backup nao encontrado: $BackupFilePath"
    }

    $rawContent = Get-Content -LiteralPath $BackupFilePath -Raw -Encoding UTF8
    $backupData = $rawContent | ConvertFrom-Json

    $results = [System.Collections.Generic.List[object]]::new()

    foreach ($entry in $backupData.Entries) {
        try {
            if ($entry.Existed) {
                if (-not (Test-Path -LiteralPath $entry.Path)) {
                    New-Item -Path $entry.Path -Force -ErrorAction Stop | Out-Null
                }
                $propType = if ($entry.Type) { $entry.Type } else { 'DWord' }
                New-ItemProperty -LiteralPath $entry.Path -Name $entry.Name -Value $entry.Value -PropertyType $propType -Force -ErrorAction Stop | Out-Null
                $results.Add([PSCustomObject]@{
                    Target  = "$($entry.Path)\$($entry.Name)"
                    Action  = "Restaurado para $($entry.Value)"
                    Success = $true
                })
            }
            else {
                if (Test-Path -LiteralPath $entry.Path) {
                    $current = Get-RegistryValueSafe -Path $entry.Path -Name $entry.Name
                    if ($current.Exists) {
                        Remove-ItemProperty -LiteralPath $entry.Path -Name $entry.Name -Force -ErrorAction Stop
                    }
                }
                $results.Add([PSCustomObject]@{
                    Target  = "$($entry.Path)\$($entry.Name)"
                    Action  = 'Removido (nao existia antes)'
                    Success = $true
                })
            }
        }
        catch {
            $results.Add([PSCustomObject]@{
                Target  = "$($entry.Path)\$($entry.Name)"
                Action  = "Erro: $($_.Exception.Message)"
                Success = $false
            })
        }
    }

    return $results
}
