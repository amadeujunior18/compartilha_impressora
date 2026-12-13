# Corretor de Compartilhamento de Impressora (Windows 10 / 11)

Ferramenta para diagnosticar e corrigir os erros mais comuns ao conectar impressoras compartilhadas em rede no Windows 10 e Windows 11 (incluindo 22H2, 23H2 e 24H2).

O repositório mantém **duas implementações independentes** em pastas separadas:
- **`cpp/`** — Versão nativa em **C++20 (Win32 GUI)** com executável standalone, manifest UAC embutido e zero dependências externas.
- **`powershell/`** — Versão em **PowerShell 5.1** com menu no terminal e lançador `.bat`.

<p align="center">
  <img src="docs/app-screenshot.png" alt="Interface do Printer Fixer (C++ Win32 GUI)" width="780" />
</p>

## Erros corrigidos

| Código de Erro | Causa comum | O que a ferramenta corrige |
| --- | --- | --- |
| **`0x00000040`** | *"O nome da rede especificado não está mais disponível"* — RPC sobre Named Pipes desabilitado no Win 11 22H2+ ou bloqueio de SMB Guest / Assinatura SMB no Win 11 24H2 | Habilita `RpcUseNamedPipeProtocol`, `RpcProtocols`, `AllowInsecureGuestAuth`, ajusta `RequireSecuritySignature`, libera regras de Firewall (`FPS` e Descoberta de Rede) e reinicia serviços |
| **`0x0000011b`** | Exigência de privacidade RPC introduzida após atualizações *PrintNightmare* | Define `RpcAuthnLevelPrivacyEnabled = 0` no Spooler |
| **`0x00000709`** | Mudança de protocolo RPC padrão no Windows 11 22H2+ | Habilita RPC sobre Named Pipes e TCP (`RpcProtocols = 7`) e `ForceKerberosForRpc = 0` |
| **`0x00000bcb`** | Restrição *Point and Print* bloqueando instalação de driver compartilhado | Ajusta políticas de `PointAndPrint` para permitir instalação em redes locais confiáveis |

## Versão C++ (Win32 GUI) — `cpp/`

Interface gráfica nativa do Windows (API Win32, Common Controls v6, DPI-aware) com execução assíncrona em thread separada e elevação UAC automática via manifest.

### Como compilar
Requer LLVM-MinGW (`clang++` ou `g++` + `windres` no `PATH`):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\cpp\build.ps1
```

O executável será gerado em `cpp/build/CorretorImpressora.exe`.

### Recursos da versão C++
- Botões diretos para **PC Servidor**, **PC Cliente** e **Aplicar TUDO (Recomendado)** com opção de limpar a fila de impressão travada.
- **Diagnóstico do sistema**: identifica versão real do Windows (`RtlGetVersion`), perfis de rede ativos (`INetworkListManager`), regras de firewall, status dos serviços e chaves de Registro.
- **Teste de conectividade**: testa resolução DNS, Ping ICMP (`iphlpapi`) e portas TCP `445` (SMB) e `135` (RPC) com timeout não-bloqueante.
- **Firewall seguro**: habilita regras de compartilhamento apenas nos perfis **Privado / Domínio** (sem expor perfil Público).
- **Backup e Restauração**: salva snapshots JSON automaticamente na pasta `backups/` ao lado do executável e oferece janela modal para restaurar qualquer backup anterior.

## Versão PowerShell — `powershell/`

1. Dê um **duplo clique** em `powershell/Corrigir-Impressora.bat`.
2. Aceite o aviso de **Administrador (UAC)**.
3. Escolha uma opção no menu interativo (`[1]` Servidor, `[2]` Cliente, `[3]` Tudo, `[4]` Diagnóstico, `[5]` Restaurar Backup).

## Estrutura do projeto

```text
├── cpp/
│   ├── build.ps1                 # Script de compilação standalone (clang++/g++)
│   ├── res/
│   │   ├── app.ico               # Ícone multi-resolução (impressora + chave fix)
│   │   ├── app.manifest          # Elevação UAC (requireAdministrator) + Visual Styles + DPI
│   │   └── app.rc                # Recurso Win32
│   └── src/
│       ├── main.cpp              # Ponto de entrada wWinMain
│       ├── MainWindow.hpp/.cpp   # Interface gráfica nativa Win32 GUI
│       ├── PrinterFix.hpp/.cpp   # Regras de Registro, Serviços, Firewall, Diagnóstico e Rede
│       ├── RegistryHelper.hpp/.cpp # Manipulação segura do Registro e backup/restore JSON
│       └── Types.hpp             # Estruturas de dados
├── docs/
│   └── app-screenshot.png        # Captura de tela da interface C++
├── powershell/
│   ├── Corrigir-Impressora.bat   # Lançador com elevação UAC automática
│   └── src/
│       ├── Main.ps1
│       ├── PrinterFix.ps1
│       └── RegistryHelper.ps1
├── .gitignore
└── README.md
```

## Aviso de segurança

As alterações de `RpcAuthnLevelPrivacyEnabled`, `PointAndPrint` e `AllowInsecureGuestAuth` relaxam restrições de segurança do Windows para restaurar a compatibilidade de compartilhamento de impressoras em **redes locais confiáveis** (escritórios, comércios, residências). Utilize a opção **Restaurar Backup** caso precise reverter o computador ao estado original.
