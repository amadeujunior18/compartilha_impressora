#Requires -Version 5.1
<#
.SYNOPSIS
    Compila o Corretor de Compartilhamento de Impressora (Win32 GUI em C++20)
    para Windows 64 bits (x64) e/ou Windows 32 bits (x86) usando LLVM-MinGW.
.PARAMETER Arch
    Arquitetura alvo: 'x64' (padrao), 'x86' ou 'all'.
#>

param(
    [ValidateSet('x64', 'x86', 'all')]
    [string]$Arch = 'x64'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$CppRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$SrcDir = Join-Path $CppRoot 'src'
$ResDir = Join-Path $CppRoot 'res'
$BuildDir = Join-Path $CppRoot 'build'

if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -Path $BuildDir -ItemType Directory -Force | Out-Null
}

function Invoke-BuildTarget {
    param(
        [ValidateSet('x64', 'x86')]
        [string]$TargetArch
    )

    $prefix = if ($TargetArch -eq 'x64') { 'x86_64-w64-mingw32-' } else { 'i686-w64-mingw32-' }
    $outName = if ($TargetArch -eq 'x64') { 'CorretorImpressora-win64.exe' } else { 'CorretorImpressora-win32.exe' }

    $compiler = Get-Command "${prefix}clang++" -ErrorAction SilentlyContinue
    if (-not $compiler) {
        $compiler = Get-Command "${prefix}g++" -ErrorAction SilentlyContinue
    }
    if (-not $compiler -and $TargetArch -eq 'x64') {
        $compiler = Get-Command 'clang++' -ErrorAction SilentlyContinue
    }
    if (-not $compiler) {
        throw "Compilador C++ para $TargetArch (${prefix}clang++ ou ${prefix}g++) nao encontrado no PATH."
    }

    $windres = Get-Command "${prefix}windres" -ErrorAction SilentlyContinue
    if (-not $windres) {
        $windres = Get-Command 'windres' -ErrorAction SilentlyContinue
    }
    if (-not $windres) {
        $windres = Get-Command 'llvm-windres' -ErrorAction SilentlyContinue
    }
    if (-not $windres) {
        throw "Ferramenta windres para $TargetArch nao encontrada no PATH."
    }

    $rcFile = Join-Path $ResDir 'app.rc'
    $resObj = Join-Path $BuildDir "app.$TargetArch.res.o"
    $outExe = Join-Path $BuildDir $outName

    Write-Host ""
    Write-Host "=== Compilando alvo: Windows $TargetArch ===" -ForegroundColor Yellow
    Write-Host "[1/2] Compilando recursos ($($windres.Name))..." -ForegroundColor Cyan

    $windresTarget = if ($TargetArch -eq 'x64') { 'pe-x86-64' } else { 'pe-i386' }
    & $windres.Source -F $windresTarget -I $ResDir $rcFile -O coff -o $resObj
    if ($LASTEXITCODE -ne 0) {
        throw "Falha ao compilar arquivo de recurso para $TargetArch."
    }

    $sources = @(
        (Join-Path $SrcDir 'main.cpp'),
        (Join-Path $SrcDir 'MainWindow.cpp'),
        (Join-Path $SrcDir 'PrinterFix.cpp'),
        (Join-Path $SrcDir 'RegistryHelper.cpp'),
        $resObj
    )

    $flags = @(
        '-std=c++20',
        '-O2',
        '-Wall',
        '-Wextra',
        '-DUNICODE',
        '-D_UNICODE',
        '-DWIN32_LEAN_AND_MEAN',
        '-municode',
        '-mwindows',
        '-static',
        '-o', $outExe
    )

    $libs = @(
        '-lcomctl32',
        '-ldwmapi',
        '-lgdiplus',
        '-ladvapi32',
        '-lole32',
        '-loleaut32',
        '-luuid',
        '-lws2_32',
        '-liphlpapi',
        '-lshell32',
        '-luser32',
        '-lgdi32'
    )

    Write-Host "[2/2] Compilando executavel C++20 ($($compiler.Name))..." -ForegroundColor Cyan
    & $compiler.Source @flags @sources @libs
    if ($LASTEXITCODE -ne 0) {
        throw "Falha na compilacao do executavel $TargetArch."
    }

    $exeInfo = Get-Item -LiteralPath $outExe
    $sizeKb = [math]::Round($exeInfo.Length / 1KB, 1)
    Write-Host "[OK] Gerado: $outExe ($sizeKb KB)" -ForegroundColor Green
}

if ($Arch -eq 'all') {
    Invoke-BuildTarget -TargetArch 'x64'
    Invoke-BuildTarget -TargetArch 'x86'
}
else {
    Invoke-BuildTarget -TargetArch $Arch
}
