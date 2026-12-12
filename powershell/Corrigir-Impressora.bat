@echo off
setlocal
chcp 65001 >nul
title Corretor de Compartilhamento de Impressora

:: Verifica se ja esta executando como Administrador
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Solicitando permissao de Administrador...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "SCRIPT_PATH=%~dp0src\Main.ps1"

if not exist "%SCRIPT_PATH%" (
    echo [ERRO] Arquivo nao encontrado: "%SCRIPT_PATH%"
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_PATH%"
endlocal
