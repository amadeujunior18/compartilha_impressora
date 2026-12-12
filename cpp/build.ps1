#Requires -Version 5.1
<#
.SYNOPSIS
    Compila o Corretor de Compartilhamento de Impressora (Win32 GUI em C++20)
    como executavel standalone usando LLVM-MinGW (clang++ / g++).
#>

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$CppRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$SrcDir = Join-Path $CppRoot 'src'
$ResDir = Join-Path $CppRoot 'res'
$BuildDir = Join-Path $CppRoot 'build'

if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -Path $BuildDir -ItemType Directory -Force | Out-Null
}

$compiler = Get-Command 'clang++' -ErrorAction SilentlyContinue
if (-not $compiler) {
    $compiler = Get-Command 'g++' -ErrorAction SilentlyContinue
}
if (-not $compiler) {
    throw 'Nenhum compilador C++ (clang++ ou g++) encontrado no PATH.'
}

$windres = Get-Command 'windres' -ErrorAction SilentlyContinue
if (-not $windres) {
    $windres = Get-Command 'llvm-windres' -ErrorAction SilentlyContinue
}
if (-not $windres) {
    throw 'Ferramenta windres/llvm-windres nao encontrada no PATH.'
}

$rcFile = Join-Path $ResDir 'app.rc'
$resObj = Join-Path $BuildDir 'app.res.o'
$outExe = Join-Path $BuildDir 'CorretorImpressora.exe'

Write-Host "[1/2] Compilando recursos (manifest UAC + Visual Styles)..." -ForegroundColor Cyan
& $windres.Source -I $ResDir $rcFile -O coff -o $resObj
if ($LASTEXITCODE -ne 0) {
    throw "Falha ao compilar arquivo de recurso: $rcFile"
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

Write-Host "[2/2] Compilando executavel C++20 com $($compiler.Name)..." -ForegroundColor Cyan
& $compiler.Source @flags @sources @libs
if ($LASTEXITCODE -ne 0) {
    throw 'Falha na compilacao do executavel C++.'
}

$exeInfo = Get-Item -LiteralPath $outExe
$sizeKb = [math]::Round($exeInfo.Length / 1KB, 1)
Write-Host ""
Write-Host "[OK] Compilado com sucesso: $outExe ($sizeKb KB)" -ForegroundColor Green
