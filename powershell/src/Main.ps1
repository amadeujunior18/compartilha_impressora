#Requires -Version 5.1
<#
.SYNOPSIS
    Interface interativa para corrigir erros de compartilhamento de impressora no Windows.
#>

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$ScriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectRoot = Split-Path -Parent $ScriptRoot
$BackupDir = Join-Path -Path $ProjectRoot -ChildPath 'backups'

. (Join-Path -Path $ScriptRoot -ChildPath 'RegistryHelper.ps1')
. (Join-Path -Path $ScriptRoot -ChildPath 'PrinterFix.ps1')

function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Write-Header {
    Clear-Host
    Write-Host '======================================================================' -ForegroundColor Cyan
    Write-Host '   CORRETOR DE COMPARTILHAMENTO DE IMPRESSORA - WINDOWS 10 / 11' -ForegroundColor White
    Write-Host '   Corrige erros: 0x00000040 | 0x0000011b | 0x00000709 | 0x00000bcb' -ForegroundColor Gray
    Write-Host '======================================================================' -ForegroundColor Cyan
    Write-Host " Computador: $env:COMPUTERNAME   |   Usuario: $env:USERNAME" -ForegroundColor DarkGray
    Write-Host ''
}

function Write-SectionTitle {
    param([string]$Title)
    Write-Host ''
    Write-Host "--- $Title ---" -ForegroundColor Yellow
}

function Wait-ForEnter {
    Write-Host ''
    Read-Host 'Pressione ENTER para voltar ao menu' | Out-Null
}

function Show-FixSummary {
    param([PSCustomObject]$Result)

    Write-SectionTitle "Backup automatico criado"
    Write-Host "  [OK] $($Result.BackupFile)" -ForegroundColor Green

    Write-SectionTitle "Alteracoes no Registro (Perfil: $($Result.Profile))"
    foreach ($item in $Result.RegistryResults) {
        if ($item.Success) {
            Write-Host "  [OK] $($item.Target) = $($item.Value)" -ForegroundColor Green
            Write-Host "       $($item.Description) ($($item.ErrorCodes))" -ForegroundColor DarkGray
        }
        else {
            Write-Host "  [ERRO] $($item.Target): $($item.Message)" -ForegroundColor Red
        }
    }

    Write-SectionTitle "Firewall do Windows"
    foreach ($fw in $Result.FirewallResults) {
        $color = if ($fw.Success) { 'Green' } else { 'Yellow' }
        $tag = if ($fw.Success) { '[OK]' } else { '[AVISO]' }
        Write-Host "  $tag $($fw.Item): $($fw.Message)" -ForegroundColor $color
    }

    Write-SectionTitle "Servicos do Windows"
    foreach ($svc in $Result.ServiceResults) {
        $color = if ($svc.Success) { 'Green' } else { 'Red' }
        $tag = if ($svc.Success) { '[OK]' } else { '[ERRO]' }
        Write-Host "  $tag $($svc.Service): $($svc.Message)" -ForegroundColor $color
    }

    Write-Host ''
    Write-Host 'IMPORTANTE: Recomenda-se reiniciar o computador para garantir que' -ForegroundColor Cyan
    Write-Host 'todas as politicas RPC e SMB entrem em vigor.' -ForegroundColor Cyan
}

function Invoke-FixFlow {
    param(
        [ValidateSet('Server', 'Client', 'All')]
        [string]$Profile,

        [string]$Label
    )

    Write-Header
    Write-Host "Modo selecionado: $Label" -ForegroundColor Cyan
    Write-Host 'Um backup do registro sera salvo automaticamente antes das alteracoes.' -ForegroundColor Gray
    Write-Host ''

    $clearQueueAnswer = Read-Host 'Deseja limpar tambem a fila de impressao travada ao reiniciar o Spooler? (S/N)'
    $clearQueue = $clearQueueAnswer -match '^[sS]'

    Write-Host ''
    Write-Host 'Aplicando correcoes, aguarde...' -ForegroundColor Yellow

    try {
        $result = Invoke-PrinterFix -Profile $Profile -BackupRootDir $BackupDir -ClearSpoolerQueue:$clearQueue
        Show-FixSummary -Result $result
    }
    catch {
        Write-Host ''
        Write-Host "[ERRO CRITICO] $($_.Exception.Message)" -ForegroundColor Red
    }

    Wait-ForEnter
}

function Invoke-DiagnosticsFlow {
    Write-Header
    Write-Host 'Coletando diagnostico do sistema...' -ForegroundColor Yellow

    $diag = Get-PrinterDiagnostics

    Write-SectionTitle 'Sistema Operacional'
    Write-Host "  Computador : $($diag.ComputerName)"
    Write-Host "  Windows    : $($diag.OsCaption)"
    Write-Host "  Versao     : $($diag.OsVersion)"

    Write-SectionTitle 'Perfis de Rede Ativos'
    if ($diag.NetworkProfiles.Count -eq 0) {
        Write-Host '  [AVISO] Nenhum perfil de rede ativo encontrado.' -ForegroundColor Yellow
    }
    else {
        foreach ($net in $diag.NetworkProfiles) {
            if ($net.IsPublicWarning) {
                Write-Host "  [ALERTA] $($net.Name) ($($net.InterfaceAlias)) -> $($net.NetworkCategory) (Rede Publica bloqueia compartilhamento!)" -ForegroundColor Red
            }
            else {
                Write-Host "  [OK] $($net.Name) ($($net.InterfaceAlias)) -> $($net.NetworkCategory)" -ForegroundColor Green
            }
        }
    }

    Write-SectionTitle 'Firewall (Compartilhamento de Arquivos e Impressoras)'
    $fwSummary = $diag.FirewallSummary
    $fwColor = if ($fwSummary.EnabledFpsRules -gt 0) { 'Green' } else { 'Red' }
    Write-Host "  Regras FPS-* habilitadas: $($fwSummary.EnabledFpsRules) de $($fwSummary.TotalFpsRules)" -ForegroundColor $fwColor

    Write-SectionTitle 'Servicos Essenciais'
    foreach ($svc in $diag.ServiceChecks) {
        $color = if ($svc.Status -eq 'Running') { 'Green' } else { 'Red' }
        Write-Host ("  [{0,-10}] {1,-18} | Inicializacao: {2}" -f $svc.Status, $svc.Name, $svc.StartupType) -ForegroundColor $color
    }

    Write-SectionTitle 'Chaves de Registro Monitoradas'
    foreach ($reg in $diag.RegistryChecks) {
        $color = switch -Wildcard ($reg.Status) {
            'OK'         { 'Green' }
            'Ausente'    { 'Yellow' }
            default      { 'Red' }
        }
        Write-Host ("  [{0,-12}] {1} (Escopo: {2} | Erros: {3})" -f $reg.Status, $reg.Name, $reg.Scope, $reg.ErrorCodes) -ForegroundColor $color
    }

    Write-Host ''
    $testNet = Read-Host 'Deseja testar conectividade (Ping + SMB 445 + RPC 135) com o PC da impressora? (S/N)'
    if ($testNet -match '^[sS]') {
        $targetHost = Read-Host 'Digite o IP ou nome do computador onde a impressora esta conectada (ex: 192.168.0.10 ou PC-CAIXA)'
        try {
            Write-Host "Testando conectividade com '$targetHost'..." -ForegroundColor Yellow
            $netResult = Test-PrintServerConnectivity -ServerHost $targetHost
            Write-Host ''
            Write-Host "  Host testado : $($netResult.ServerHost) (IP: $($netResult.RemoteIp))"
            Write-Host "  Ping (ICMP)  : $(if ($netResult.PingSuccess) { 'OK' } else { 'FALHOU (pode estar bloqueado no firewall)' })" -ForegroundColor $(if ($netResult.PingSuccess) { 'Green' } else { 'Yellow' })
            Write-Host "  Porta 445 SMB: $(if ($netResult.Port445Open) { 'ABERTA (OK)' } else { 'FECHADA/BLOQUEADA' })" -ForegroundColor $(if ($netResult.Port445Open) { 'Green' } else { 'Red' })
            Write-Host "  Porta 135 RPC: $(if ($netResult.Port135Open) { 'ABERTA (OK)' } else { 'FECHADA/BLOQUEADA' })" -ForegroundColor $(if ($netResult.Port135Open) { 'Green' } else { 'Red' })
        }
        catch {
            Write-Host "  [ERRO] $($_.Exception.Message)" -ForegroundColor Red
        }
    }

    Wait-ForEnter
}

function Invoke-RestoreFlow {
    Write-Header
    Write-SectionTitle 'Restaurar Backup do Registro'

    $backups = @(Get-AvailableBackups -BackupRootDir $BackupDir)
    if ($backups.Count -eq 0) {
        Write-Host "  Nenhum backup encontrado em: $BackupDir" -ForegroundColor Yellow
        Wait-ForEnter
        return
    }

    for ($i = 0; $i -lt $backups.Count; $i++) {
        $file = $backups[$i]
        Write-Host ("  [{0}] {1}  ({2})" -f ($i + 1), $file.Name, $file.LastWriteTime.ToString('dd/MM/yyyy HH:mm:ss'))
    }
    Write-Host '  [0] Cancelar'
    Write-Host ''

    $choice = Read-Host 'Escolha o numero do backup para restaurar'
    if ($choice -eq '0' -or [string]::IsNullOrWhiteSpace($choice)) {
        return
    }

    $index = 0
    if (-not [int]::TryParse($choice, [ref]$index) -or $index -lt 1 -or $index -gt $backups.Count) {
        Write-Host 'Opcao invalida.' -ForegroundColor Red
        Wait-ForEnter
        return
    }

    $selectedFile = $backups[$index - 1]
    $confirm = Read-Host "Confirma restauracao de '$($selectedFile.Name)'? (S/N)"
    if ($confirm -notmatch '^[sS]') {
        return
    }

    try {
        $results = Restore-RegistryBackup -BackupFilePath $selectedFile.FullName
        Write-SectionTitle 'Resultado da Restauracao'
        foreach ($item in $results) {
            $color = if ($item.Success) { 'Green' } else { 'Red' }
            $tag = if ($item.Success) { '[OK]' } else { '[ERRO]' }
            Write-Host "  $tag $($item.Target) -> $($item.Action)" -ForegroundColor $color
        }

        Write-Host ''
        Write-Host 'Reiniciando servico Spooler...' -ForegroundColor Yellow
        Repair-PrinterServices -ServiceNames @('Spooler') | Out-Null
        Write-Host '[OK] Spooler reiniciado. Reinicie o computador para aplicar completamente.' -ForegroundColor Green
    }
    catch {
        Write-Host "[ERRO] $($_.Exception.Message)" -ForegroundColor Red
    }

    Wait-ForEnter
}

function Start-MainMenu {
    if (-not (Test-IsAdministrator)) {
        Write-Host '[ERRO] Este script precisa ser executado como Administrador.' -ForegroundColor Red
        Write-Host 'Use o arquivo Corrigir-Impressora.bat ou abra o PowerShell como Administrador.' -ForegroundColor Yellow
        Read-Host 'Pressione ENTER para sair' | Out-Null
        exit 1
    }

    while ($true) {
        Write-Header
        Write-Host '  [1] Corrigir PC SERVIDOR (onde a impressora esta conectada/compartilhada)' -ForegroundColor White
        Write-Host '  [2] Corrigir PC CLIENTE  (PC que acessa a impressora pela rede)' -ForegroundColor White
        Write-Host '  [3] Aplicar TUDO         (Servidor + Cliente - recomendado em duvida)' -ForegroundColor Green
        Write-Host '  [4] Diagnostico          (verificar registro, servicos, firewall e rede)' -ForegroundColor Cyan
        Write-Host '  [5] Restaurar Backup     (reverter alteracoes anteriores do registro)' -ForegroundColor Yellow
        Write-Host '  [0] Sair' -ForegroundColor Gray
        Write-Host ''

        $option = Read-Host 'Digite a opcao desejada'

        switch ($option.Trim()) {
            '1' { Invoke-FixFlow -Profile 'Server' -Label 'PC SERVIDOR DA IMPRESSORA' }
            '2' { Invoke-FixFlow -Profile 'Client' -Label 'PC CLIENTE DA IMPRESSORA' }
            '3' { Invoke-FixFlow -Profile 'All'    -Label 'COMPLETO (SERVIDOR + CLIENTE)' }
            '4' { Invoke-DiagnosticsFlow }
            '5' { Invoke-RestoreFlow }
            '0' { return }
            default {
                Write-Host 'Opcao invalida. Tente novamente.' -ForegroundColor Red
                Start-Sleep -Seconds 1
            }
        }
    }
}

Start-MainMenu
