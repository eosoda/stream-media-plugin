# Build, Testes, Instalador e CI/CD — StreamMedia Engine

Guia operacional para compilar, testar, empacotar, assinar e distribuir o **StreamMedia Engine** no Windows x64.

---

## 1. Pré-requisitos Locais (Windows x64)

- **Visual Studio 2022 / Build Tools** com workload de C++ e componente CMake (o script `build-windows.ps1` detecta automaticamente `cmake.exe` dentro da instalação do Visual Studio caso não esteja no `PATH`).
- **Inno Setup 6** (`ISCC.exe` em `%LOCALAPPDATA%\Programs\Inno Setup 6\` ou `Program Files (x86)\Inno Setup 6\`) para geração do instalador `.exe`.
- **Dependências OBS 31.1.1**: baixadas e mantidas em cache em `.deps/` automaticamente pelo CMake preset `windows-x64` conforme hashes em [`buildspec.json`](../buildspec.json).

---

## 2. Comandos de Build e Testes (`build-windows.ps1`)

```powershell
# Pipeline completo: [1/3] CTest + [2/3] DLL x64 OBS + [3/3] Instalador Inno Setup
powershell -ExecutionPolicy Bypass -File ".\build-windows.ps1" -Mode all -Configuration RelWithDebInfo

# Apenas compilar e rodar as 6 suítes de testes unitários standalone
powershell -ExecutionPolicy Bypass -File ".\build-windows.ps1" -Mode tests -Configuration RelWithDebInfo

# Apenas compilar e instalar a DLL do plugin OBS em release/RelWithDebInfo/
powershell -ExecutionPolicy Bypass -File ".\build-windows.ps1" -Mode plugin -Configuration RelWithDebInfo

# Apenas empacotar o instalador .exe (a partir da DLL já compilada)
powershell -ExecutionPolicy Bypass -File ".\build-windows.ps1" -Mode installer -Configuration RelWithDebInfo
```

### Suítes de Testes Unitários (`tests/`, executadas via CTest)

| Suíte | Arquivo | Cobertura principal |
|---|---|---|
| `sm-video-tests` | `tests/video-tests/video-tests.cpp` | Extensões, controles de reprodução, `sm_video_evaluate_trim`, round-trip JSON v1.1.0, export/import em arquivo, `sm_playlist_find_next_playable_index` |
| `sm-browser-tests` | `tests/browser-tests/browser-tests.cpp` | Transparência, auto-resolução/manual, URL vs HTML local, reload, `sm_browser_build_js_event_json` e `dispatch_js_event`, parser `sm-template-manifest`, links bidirecionais e payload `streammedia:template` |
| `sm-composition-tests` | `tests/composition-tests/composition-tests.cpp` | `FIT`/`COVER`/`STRETCH`, `FREEZE` vs `CLEAR`, plano de crossfade, `sm_audio_evaluate_fade_gain`, `sm_audio_compute_peak`, envelope de fade |
| `sm-websocket-tests` | `tests/websocket-tests/websocket-tests.cpp` | 45 comandos WebSocket (incl. Templates/GC, Template Studio global e `ListInstances`), isolamento multi-instância por UUID, campos v1.1.0 em `GetPlaylist`, `MediaCuePointReached` e `MediaError` |
| `sm-dragdrop-tests` | `tests/dragdrop-tests/dragdrop-tests.cpp` | Filtro de extensões, matriz de modos, detecção de pré-visualização, persistência de `stream-media-config.json` |
| `sm-automation-tests` | `tests/automation-tests/automation-tests.cpp` | 7 regras de segurança de `Stop Stream`, prioridade `Stop > Scene > Next`, limiar de `sm_automation_should_fire_cue` |

---

## 3. Instalador Windows (`installer/stream-media-plugin.iss`)

### Por que instala em `C:\ProgramData\obs-studio\plugins\stream-media-plugin`
- É o diretório oficial do OBS Studio para plugins de terceiros:
  - **OBS Studio 33.0+ (formato moderno — sem aviso *Legacy* no Plugin Manager):** `stream-media-plugin.dll` diretamente na raiz da pasta do plugin ao lado de `data\` (`C:\ProgramData\obs-studio\plugins\stream-media-plugin\stream-media-plugin.dll` e `data\`).
  - **OBS Studio 30–32 (compatibilidade automática):** detecta a versão de `obs64.exe` via `GetVersionNumbers` e instala em `bin\64bit\stream-media-plugin.dll` + `data\`.
  - **OBS Portable:** instala em `<OBS>\plugins\stream-media-plugin\` no OBS 33+ (ou `<OBS>\obs-plugins\64bit\` + `<OBS>\data\obs-plugins\stream-media-plugin\` no OBS < 33).
- **Migração automática (`[InstallDelete]`):** ao atualizar no OBS 33+, remove automaticamente a DLL legada em `bin\64bit\` (ou `obs-plugins\64bit\` no Portable) e diretórios vazios antigos para eliminar a tag **Legacy** no Plugin Manager.
- Mantém a instalação original do OBS (`C:\Program Files\obs-studio`) completamente intocada.
- Sobrevive a atualizações/reinstalações do OBS Studio e funciona mesmo se o OBS estiver em outro disco.
- Permite que o desinstalador (`unins000.exe`) remova apenas a pasta exclusiva do plugin.

### Comportamento de Instalação, Atualização e Desinstalação
- **`AppId` fixo**: `{9E5A3B71-4D8C-4F2A-A91E-8C72D15B6043}` (garante atualização in-place e registro único em *Aplicativos instalados*).
- **Sem diálogo de escopo de usuário**: `PrivilegesRequired=admin` sem `PrivilegesRequiredOverridesAllowed` (não pergunta entre "todos os usuários" ou "apenas para mim").
- **Detecção automática de atualização (`IsUpgradeInstall`)**:
  - Verifica a chave de desinstalação em `HKLM`/`HKCU` ou a existência da DLL instalada em `ProgramData` (tanto no layout OBS 33+ quanto no layout legado `bin\64bit`).
  - Quando detecta instalação prévia, **pula a seleção de OBS Portable (`wpSelectTasks`)**, preserva o modo/pasta anteriores (`UsePreviousAppDir=yes`, `UsePreviousTasks=yes`) e exibe **"Pronto para Atualizar"** com o botão **Atualizar**.
  - Na primeira instalação limpa, oferece a tarefa opcional *"Instalar em uma pasta do OBS Portable"*.
- **Proteção com OBS aberto**: verifica o mutex `OBSStudio` antes de instalar, atualizar ou desinstalar.
- **Desinstalador completo**: `Uninstallable=yes` e `CreateUninstallRegKey=yes`, limpando diretórios vazios em `[UninstallDelete]`.

---

## 4. Assinatura Authenticode e Publicação Local

### Assinatura Condicional (`scripts/Sign-WindowsArtifact.ps1` + `scripts/Build-Installer.ps1`)
- Quando as variáveis de ambiente `WINDOWS_SIGNING_CERTIFICATE_BASE64` e `WINDOWS_SIGNING_CERTIFICATE_PASSWORD` estão configuradas:
  1. `Build-Installer.ps1` assina `stream-media-plugin.dll` via `Sign-WindowsArtifact.ps1` (`signtool.exe` SHA256 + timestamp DigiCert).
  2. Passa `/DSignBuild=1` e `/Sstreammedia=...` para o `ISCC.exe`, assinando o instalador e o desinstalador (`SignedUninstaller=yes`).
- Quando as variáveis não estão definidas (builds locais), a assinatura é pulada sem erro.

### Publicação de Releases (Build Local) e Política de Cota
- **Regra do repositório (`commit b91ab31`)**: não criar nem restaurar workflows de GitHub Actions, CodeQL ou Dependabot neste repositório privado (`eosoda/stream-media-plugin`). Todo build, bateria de testes e publicação de releases ocorre localmente.
- Antes de publicar uma versão, execute localmente `scripts/Check-LocaleParity.ps1` e `.\build-windows.ps1 -Mode all -Configuration RelWithDebInfo` para validar os `6/6` testes CTest, compilar a DLL com `/WX` e gerar os artefatos em `release/`.
- Publique a GitHub Release diretamente a partir dos artefatos locais (`release/stream-media-plugin-<versão>-windows-x64-installer.exe` e `release/stream-media-plugin-<versão>-windows-x64.zip`) com `gh release create v<versão> ...`.
- **Exceção para workflow temporário (apenas se solicitado explicitamente)**: usar exclusivamente gatilho manual (`workflow_dispatch`, nunca `push` simultâneo em `main` + tag para evitar runs duplicados), configurar `retention-days: 3` (máximo `7`) em todo `upload-artifact` (nunca o padrão de `90` dias, mantendo-se abaixo da cota gratuita de `500 MB`), não criar caches pesados (`.deps` gerou ~`3,41 GB` em runs antigos) e evitar runners Windows (`2x`) / macOS (`10x`).
