# StreamMedia Engine (`stream-media-plugin`)

Plugin independente para **OBS Studio** que funciona como um player de vídeo avançado com camada de navegador integrada, adaptação automática à resolução do canvas, automações de transmissão, controle remoto via **OBS WebSocket 5.x** e integração com Drag & Drop na pré-visualização.

## Identidade e Convenções

- **Nome do produto:** StreamMedia Engine
- **Nome exibido da fonte no OBS:** `StreamMedia`
- **Identificador interno da fonte:** `stream_media`
- **Prefixo interno:** `sm_`
- **Vendor WebSocket:** `stream_media`

## Arquitetura dos Módulos

```text
stream-media-plugin/
├── src/
│   ├── plugin-main.cpp                 # Ciclo de vida do módulo OBS
│   ├── stream-media.{h,cpp}            # Fonte composta `stream_media` e callbacks nativos
│   ├── video/video-engine.{h,cpp}      # Reprodução via `ffmpeg_source` privado
│   ├── browser/browser-layer.{h,cpp}   # Camada transparente via `browser_source` privado
│   ├── overlay/overlay-template.{h,cpp} # Motor de Templates de Overlay (GC), manifesto e vínculos
│   ├── compositor/compositor.{h,cpp}   # Renderização combinada (FIT / COVER / STRETCH)
│   ├── audio/audio-manager.{h,cpp}     # Mixagem de áudio sem duplicação e mute padrão do browser
│   ├── canvas/canvas-manager.{h,cpp}   # Sincronização automática com `base_width` × `base_height`
│   ├── websocket/websocket-api.{h,cpp} # Vendor `stream_media` no OBS WebSocket 5.x (45 cmds)
│   ├── automation/stream-automation.{h,cpp} # Encerramento seguro da transmissão ao término
│   ├── dragdrop/drop-handler.{h,cpp}   # Interceptação Qt na pré-visualização + ponte Dock
│   ├── ui/                             # Dock Compact Pro, Cards expansíveis, Modais e Gerenciador GC
│   ├── media/media-probe-cache.{h,cpp} # Miniaturas Windows Shell + duração assíncrona em disco
│   ├── media/watch-folder.{h,cpp}      # Monitoramento seguro de pastas em segundo plano
│   ├── preview/cue-preview-widget.{h,cpp} # Monitor de Prévia (Cue/Trim) isolado na GPU
│   └── settings/settings.{h,cpp}       # Configurações, blocos, templates GC, perfis e persistência JSON
├── data/
│   ├── locale/                         # Traduções (`pt-BR.ini`, `en-US.ini`)
│   ├── templates/                      # Templates HTML/JS do Browser Layer
│   ├── remote/                         # Painel Web Remoto autocontido (`index.html`)
│   └── studio/                         # StreamMedia Template Studio web autocontido (`index.html`)
└── tests/                              # Suítes de testes unitários via CTest (`6/6`)
```

## Funcionalidades Principais

1. **Reprodução de vídeo (`Video Engine`)**
   - Seleção de arquivo de vídeo (MP4, MOV, MKV, AVI, MPEG e compatíveis), play, pause, stop, restart, seek, loop, autoplay, volume, barra de progresso nativa do OBS e tratamento de arquivos incompatíveis.
   - Modos de dimensionamento: `FIT` (padrão), `COVER` (recorte offscreen preciso) e `STRETCH`.
2. **Camada de navegador & Templates de Overlay / GC Dinâmico (`Browser Layer` + `Overlay Templates`)**
   - **2 modos com herança Fonte/Cena → Mídia**: **Template de Overlay (Padrão)** e **Browser Source**, configuráveis por fonte (`[⚙ Fonte]` ou menu rápido `GC ▾` no Player Card) e sobrescritos individualmente por mídia (`Herdar`, `Template específico`, `Browser Source` ou `Desativar`).
   - **Lower Thirds & GCs dinâmicos**: templates HTML autocontidos com manifesto `<script type="application/json" id="sm-template-manifest">`, múltiplos campos (*slots*) e subcampos compostos (ex.: *Nome + Profissão* e *Título da Matéria*), múltiplos registros cadastráveis por campo e **vínculos (`🔗 Links`) bidirecionais opcionais** entre campos.
   - **Troca ao vivo no card expandido da Dock**: clique em um item para expandir botões de GC ao vivo (atualiza sem recarregar o HTML no item no ar; pré-arma com segurança itens fora do ar), além de botão dedicado `GC`, chip `GC N`, `Copiar GC` / `Colar GC` e Gerenciador Global de Templates (com template base `data/templates/news-gc-lower-third.html` e especificação em [`docs/overlay-templates.md`](docs/overlay-templates.md)).
   - Resolução inicial de referência `1920 × 1080` com adaptação automática ao canvas do OBS, transparência habilitada por padrão, áudio desativado por padrão e suporte a URL externa ou arquivo HTML local no modo Browser Source.
3. **Encerramento automático e Automações por Vídeo (`Stream Automation`)**
   - Opção individual por vídeo/fonte: *Encerrar transmissão ao terminar o vídeo* (`Stop Stream`), **Trocar cena ao terminar** (`target_scene_on_end`, prioridade `Stop Stream > Troca de cena > Próximo vídeo sequencial`) e **Cue Points** configuráveis por tempo restante (`cue_remaining_ms`) com opção de exibir o Browser Layer automaticamente.
   - Protegido contra disparos em pausa, parada manual, reinício, loop, gravação local ou disparos duplicados por reprodução.
4. **StreamMedia Dock Compact Pro, Multi-Fonte & Blocos Executáveis (`v1.4.8`)**
   - **3 Modos da Dock (`Automático`, `Fixo`, `Abas`)**: barra de abas rolável com Mini-Tally em tempo real, abas fixadas por **Fonte** ou **Bloco específico** com resolução resiliente por `source_uuid`, criação de fontes nomeadas e atalho 1-clique de Modo/Pin.
   - **Blocos / Intervalos Executáveis (`SM_ITEM_HEADER`)**: movimentação atômica de blocos inteiros, drop externo direcionado ao bloco, contador `2/5 · 01:45`, contagem `Bloco: -MM:SS` no Player Card, remoção segura (escolher só separador vs. bloco + vídeos), submenu **Mover para o bloco**, Templates reutilizáveis e 7 ações ao fim do bloco.
   - **Double-buffering, Pré-carregamento Antecipado (`NEXT`) & Crossfade GPU**: alternância sem quadros pretos entre vídeos e imagens/cartelas (`.png`/`.jpg`/`.webp`/`.bmp`) com pré-carregamento automático do próximo vídeo (~5 s antes do fim no slot inativo pausado, sem vazar áudio), 4 transições GPU (`Crossfade`, `Dip to Black`, `Slide`, `Wipe`) e velocidade (`50%–200%`).
   - **Pacote Portátil (*Collect Files*) & Produtividade**: exportação completa (`⋯ → Lista → Exportar pacote portátil`) com `playlist.json` em caminhos relativos + `media/` + `templates/` e resolução automática na importação; **Audio Mixer nativo** (`OBS_SOURCE_AUDIO`), **Monitor de Prévia (Cue)** isolado em GPU com `PGM` e `PGM ⏵ daqui`, split button `[ OVL | ▾ ]` com animação, cards seguros sem duplo clique acidental para o PGM, janela unificada `[⚙ Fonte]` (4 abas) e editor de vídeo (4 abas).
   - **Atalhos Nativos do OBS (Hotkeys)**: 17 atalhos configuráveis em *Configurações → Teclas de Atalho* (Play/Pause, Stop, Restart, Next, Previous, Toggle/Reload Browser Layer e `Tocar vídeo #1..#10`).
5. **Eventos JavaScript & Painel Web Remoto em Tempo Real**
   - Dispara eventos nativos `javascript_event`: `streammedia:state`, `streammedia:time` (~250 ms), `streammedia:cue` e `streammedia:template` (incluindo `templates/` prontos em 1 clique).
   - Inclui [Painel Web Remoto](data/remote/index.html) autocontido via `obs-websocket 5.x` para celular/tablet/2º monitor com sincronização instantânea (`ListInstances`, resolução por `obs_uuid` e push `PlaylistChanged`), controle de blocos, próximo item automático e **edição rápida de GC ao vivo** (criar, editar e excluir registros de GC direto do celular/tablet sem recarregar o overlay).

## API OBS WebSocket 5.x (`CallVendorRequest`)

Envie requisições `CallVendorRequest` com `"vendorName": "stream_media"` e identifique a instância pelo campo `"uuid"` (ou `"sourceName"`):

### Comandos de Vídeo
- `Play`
- `Pause`
- `Stop`
- `Restart`
- `Seek` (`{"uuid": "...", "positionMs": 15000}`)
- `SetVideo` (`{"uuid": "...", "filePath": "C:/videos/intro.mp4", "autoplay": true}`)
- `SetVolume` (`{"uuid": "...", "volume": 80.0}`)
- `SetLooping` (`{"uuid": "...", "looping": true}`)
- `GetMediaStatus`

### Comandos do Browser Layer
- `SetOverlayVisible` (`{"uuid": "...", "visible": true}`)
- `SetOverlayUrl` (`{"uuid": "...", "url": "https://...", "isLocalFile": false}`)
- `ReloadOverlay`
- `GetOverlayStatus`

### Comandos de Automação, Lista da Cena, Blocos, Templates/GC, Descoberta e Estado (45 comandos no total)
- `SetStopStreamOnVideoEnd` (`{"uuid": "...", "enabled": true}`)
- `ListInstances` (descoberta de todas as fontes `StreamMedia` com `uuid`, `obsUuid` e `sourceName`)
- `GetStreamMediaState`
- `GetPlaylist`
- `PlayPlaylistItem` (`{"uuid": "...", "itemId": "..."}` ou `{"uuid": "...", "index": 0}`)
- `PlayItemToProgram` (`{"uuid": "...", "itemId": "..."}` ou `{"uuid": "...", "index": 0}`)
- `SendToProgram`
- `NextPlaylistItem`
- `PreviousPlaylistItem`
- `SetPlaylistModes` (`{"uuid": "...", "sequentialPlayback": false, "playlistLoop": false}`)
- `SetItemPlayed` / `ResetPlayed` / `SetItemColor` / `SetItemNote`
- `ReorderItem` / `SetNextItem` / `SetItemSpeed` / `SetItemTransition`
- `PlayBlock` / `PlayBlockToProgram` / `DuplicateItem`
- `GetOverlayTemplates` / `GetOverlayTemplateSource` / `SaveOverlayTemplate` / `DuplicateOverlayTemplate` / `DeleteOverlayTemplate` / `GetItemTemplateState` / `ActivateTemplateEntry` / `SetTemplateLinksEnabled` / `ClearTemplateOverlay` / `UpsertTemplateEntry` / `DeleteTemplateEntry`

### Eventos Emitidos
- `MediaStateChanged`
- `OverlayStateChanged`
- `TemplateStateChanged`
- `PlaylistChanged`
- `AutomationTriggered`
- `MediaCuePointReached`
- `MediaError`

## Instalação (Windows x64 — OBS Studio 30–33+)

### Opção 1 — Instalador Automático (`.exe`, Recomendado)
Baixe `stream-media-plugin-<versão>-windows-x64-installer.exe` na página de **Releases** do GitHub, feche o OBS Studio e execute o instalador:
- **OBS Studio 33.0+ (nativo, sem alerta *Legacy*):** instala automaticamente em `C:\ProgramData\obs-studio\plugins\stream-media-plugin\` (`stream-media-plugin.dll` ao lado de `data\`) e remove a estrutura antiga `bin\64bit\` durante atualizações.
- **OBS Studio 30–32:** detecta automaticamente a versão do `obs64.exe` e instala no layout `bin\64bit\` compatível.
- **OBS Portable:** suportado via tarefa opcional durante a instalação limpa (layout `plugins\stream-media-plugin\` no OBS 33+ ou `obs-plugins\64bit\` no OBS < 33).

### Opção 2 — Instalação Manual (`.zip` — OBS Studio 33+)
Baixe `stream-media-plugin-<versão>-windows-x64.zip` na página de **Releases** e extraia a pasta `stream-media-plugin\` para:
- **OBS Studio padrão (Windows):** `C:\ProgramData\obs-studio\plugins\` *(atalho `Win + R` → `%ProgramData%\obs-studio\plugins`)*
- **OBS Studio Portable:** `<pasta-do-obs-portable>\plugins\`

Estrutura esperada após extrair:
```text
C:\ProgramData\obs-studio\plugins\stream-media-plugin\
├── stream-media-plugin.dll
└── data\
    ├── locale\
    ├── remote\
    ├── studio\
    └── templates\
```
> **Observação:** se você estiver migrando manualmente de uma versão anterior no OBS 33+, remova a subpasta antiga `bin\` dentro de `C:\ProgramData\obs-studio\plugins\stream-media-plugin\` para eliminar o aviso *Legacy* no Plugin Manager.

## Compilação e Testes

### Script Rápido no Windows (PowerShell)

Caso `cmake` não esteja registrado no `PATH` global da sua sessão PowerShell, utilize o script [build-windows.ps1](build-windows.ps1), que detecta automaticamente o `cmake.exe` do Visual Studio e executa testes e/ou build do plugin:

```powershell
# Executar testes unitários + compilar a DLL + gerar o instalador .exe
.\build-windows.ps1

# Apenas compilar e instalar a DLL do plugin OBS
.\build-windows.ps1 -Mode plugin

# Apenas gerar o instalador .exe (a partir da DLL já compilada)
.\build-windows.ps1 -Mode installer

# Apenas compilar e executar os testes unitários
.\build-windows.ps1 -Mode tests
```

### Instalador, Pacote `.zip`, Atualizações e Desinstalação (Windows x64)

O script [scripts/Build-Installer.ps1](scripts/Build-Installer.ps1) e a definição [installer/stream-media-plugin.iss](installer/stream-media-plugin.iss) geram:
- `release\stream-media-plugin-<versão>-windows-x64-installer.exe` via **Inno Setup 6**
- `release\stream-media-plugin-<versão>-windows-x64.zip` (pacote portátil no layout plano oficial OBS 33+)

- **Instalação padrão e OBS Portable**: instala por padrão em `%ProgramData%\obs-studio\plugins\stream-media-plugin\` (adaptando automaticamente entre OBS 33+ e OBS 30–32) ou em uma pasta escolhida do **OBS Portable**.
- **Compatível com atualizações**: mantém um `AppId` fixo (`{9E5A3B71-4D8C-4F2A-A91E-8C72D15B6043}`), preserva o diretório e o modo de instalação anteriores, migra automaticamente de `bin\64bit\` no OBS 33+ e verifica se o OBS Studio está fechado antes de atualizar.
- **Desinstalador integrado**: registra o aplicativo em **Aplicativos instalados** do Windows e gera `unins000.exe` no diretório de instalação para remoção limpa do plugin sem modificar arquivos do OBS Studio.

Se preferir rodar os comandos `cmake` diretamente no PowerShell atual, adicione primeiro o diretório do CMake do Visual Studio ao `$env:PATH`:

```powershell
$env:PATH = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$env:PATH"
```

### Executar Suíte de Testes Unitários (Standalone via CTest)

```powershell
cmake --preset standalone-tests
cmake --build --preset standalone-tests --config RelWithDebInfo
ctest --test-dir build_tests --output-on-failure -C RelWithDebInfo
```

### Compilar o Plugin Completo para OBS Studio (Windows x64)

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
cmake --install build_x64 --prefix release/RelWithDebInfo --config RelWithDebInfo
```

Para instalar manualmente a partir do build local no OBS Studio 33+ sem modificar arquivos internos do programa, copie o diretório gerado `release\RelWithDebInfo\stream-media-plugin\` (`stream-media-plugin.dll` e `data\`) para:
- Global (recomendado): `%ProgramData%\obs-studio\plugins\stream-media-plugin\`

## Documentação Técnica e Padrões

- [`AGENTS.md`](AGENTS.md) (e [`CLAUDE.md`](CLAUDE.md)) — Guia de entrada, invariantes obrigatórias e comandos de verificação para agentes de codificação (Claude Code, Codex, Antigravity, Cursor, etc.).
- [`docs/architecture.md`](docs/architecture.md) — Arquitetura dos 9 módulos, double-buffering, pré-carregamento, shader GPU, áudio, modelo de threads e Modo Estúdio.
- [`docs/standards.md`](docs/standards.md) — Padrões de nomenclatura, armadilhas de `libobs`/Qt6/`Yami`, regras `/WX` e checklist de revisão.
- [`docs/api-and-integrations.md`](docs/api-and-integrations.md) — Referência completa da WebSocket API 5.x (57 comandos), eventos JavaScript no Browser Layer, 17 Hotkeys nativas e schemas JSON.
- [`docs/overlay-templates.md`](docs/overlay-templates.md) — Especificação completa de Templates de Overlay (GC / Lower Thirds), schema `sm-template-manifest`, evento `streammedia:template` e guia de criação/clonagem offline.
- [`docs/build-packaging-and-ci.md`](docs/build-packaging-and-ci.md) — Build local, suítes CTest, instalador/atualizador Inno Setup 6, pacote `.zip` OBS 33+, assinatura Authenticode e política local de releases.
- [`docs/changelog.md`](docs/changelog.md) — Histórico completo de funcionalidades e correções (`v1.0.0` → `v1.7.3`).
