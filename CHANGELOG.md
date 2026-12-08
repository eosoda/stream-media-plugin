# Changelog — StreamMedia Engine

Todas as alterações relevantes do **StreamMedia Engine** (`stream-media-plugin`) são documentadas neste arquivo.

O formato segue [Keep a Changelog](https://keepachangelog.com/pt-BR/1.1.0/) e [Versionamento Semântico](https://semver.org/lang/pt-BR/).

---

## [1.7.5] — 2026-12-08

### Corrigido
- **Replay confiável do mesmo vídeo já exibido (`✓`) no PGM/Preview/Blocos** (`src/video/video-engine.{h,cpp}`, `tests/video-tests/video-tests.cpp`):
  - Corrigido o coalescimento de `obs_source_update()` adiado no `libobs` (`ffmpeg_source_update` ignorava a reabertura quando `local_file` voltava ao mesmo caminho após `obs_source_media_stop`), substituindo o `ffmpeg_source` privado do slot por uma nova instância limpa (`sm_video_slot_needs_fresh_source()` + `release_retired_slot()` fora de `mutex_`) sempre que um slot já usado é reaberto; vídeos marcados como exibidos (`✓`) agora tocam normalmente em qualquer repetição sem ficar presos apenas no overlay.
  - Corrigido o seek inicial (`trim_in_ms` / `pending_start_seek_ms_`) para executar em `on_obs_media_started()` / `commit_pending_slot_locked()` depois que a mídia é aberta (em vez de antes do `obs_source_deferred_update()`).
- **Eliminação do flash inicial do overlay quando configurado com atraso ou modo Manual/Cue** (`src/overlay/overlay-template.{h,cpp}`, `src/stream-media.cpp`, `tests/browser-tests/browser-tests.cpp`):
  - Novo helper `sm_template_decide_stage_overlay()` unifica a decisão de estágio em `evaluate_active_item_overlay_for_stage_locked()` para templates e Browser customizado: o overlay só aparece imediatamente no carregamento quando configurado para início automático imediato (`delay_ms == 0`), mantendo `settings_.browser.visible = false` desde o frame 0 quando há atraso (`delay_ms > 0`), modo *Manual* ou *Cue Point* (tanto no Preview quanto no Programa).
  - `show_template_overlay()` agora restaura `browser.visible = true` antes de disparar o evento quando o timer de atraso ou acionamento manual revela o overlay, e `restore_active_item_overlay_if_pending()` avalia o estágio antes de aplicar a Browser Layer.

---

## [1.7.4] — 2026-12-07

### Corrigido
- **Repetição do mesmo vídeo (`[A, A]`, `[A, B, A]`) e reprodução de itens já marcados como exibidos (`✓`) em blocos/separadores** (`src/video/video-engine.{h,cpp}`, `src/stream-media.cpp`):
  - `sync_obs_slot_settings_locked(..., force_reopen)` agora interrompe o slot (`obs_source_media_stop`) e limpa `local_file` antes de reaplicar o mesmo caminho no `ffmpeg_source`, garantindo reabertura limpa a partir de `00:00` inclusive quando itens ou blocos inteiros já possuem vídeos marcados como exibidos (`✓`).
  - `apply_settings(..., force_restart)` unificou o início em `apply_item_runtime_config()` eliminando a corrida `obs_source_update` + `restart()`, e `play()`/`restart()` reabrem slots parados/encerrados mesmo quando ainda fora do ar.
- **Vídeos em sequência começando adiantados (sem tocar do início)** (`src/video/video-engine.cpp`):
  - `preload_next()` e `on_obs_media_started()` agora mantêm o slot pré-carregado estritamente parado (`obs_source_media_stop`) em `00:00` (contornando o `m->pause = false` interno do `mp_media_reset` do OBS) até o momento exato da promoção.
  - `on_obs_media_ended()` e a avaliação de `Trim In / Trim Out` no `tick()` ignoram eventos e posições do slot anterior enquanto `pending_slot_ >= 0`, aguardando o primeiro frame real do novo vídeo.
- **Áudio mudo nos primeiros segundos do próximo vídeo em sequência** (`src/audio/audio-mixer.{h,cpp}`):
  - Adicionado `sm_audio_mixer_t::compute_output_timestamp()` ancorado em `os_gettime_ns()` com avanço contínuo exato por bloco (`frames / sample_rate`) entre slots e para o Browser Layer, impedindo o descarte de pacotes de áudio pelo `libobs` quando o timestamp interno (`base_ts`) de um novo slot reinicia.
- **Testes unitários de regressão** (`tests/composition-tests/composition-tests.cpp`, `tests/video-tests/video-tests.cpp`):
  - Adicionados testes para continuidade da linha do tempo de áudio entre slots, repetição do mesmo arquivo `[A, A]` com preload e travessia sequencial de blocos com itens `played = true`.

---

## [1.7.3] — 2026-12-07

### Adicionado & Melhorado
- **Encerramento Automático de Transmissão Multistream (OBS Padrão + Aitum Multistream / Aitum Vertical / Multi-RTMP)** (`src/automation/stream-automation.{h,cpp}`, `src/settings/settings.{h,cpp}`, `src/stream-media.{h,cpp}`, `src/ui/dialogs.{h,cpp}`, `src/ui/dock-widget.{h,cpp}`):
  - Novo gatilho dedicado **Encerrar transmissão ao fim da lista (último vídeo reproduzível)** no Perfil da Fonte e botão de armamento rápido na Dock `SM Media` (com aviso de conflito quando *Loop da lista* está ativo), somando-se aos gatilhos por vídeo individual e por bloco isolado (prioridade estrita `Stop Stream > Switch Scene > Sequential Next`, sem nunca afetar gravações locais, Replay Buffer ou Virtual Camera).
  - Compatibilidade nativa com saídas multistream via enumeração de `obs_output_t` (`OBS_OUTPUT_SERVICE`), encerrando transmissões do **Aitum Multistream**, **Aitum Vertical**, **obs-multi-rtmp** e demais saídas RTMP/SRT/WHIP mesmo quando a transmissão padrão do OBS estiver desligada.
  - Seletor **Qual transmissão encerrar** (padrão global em *Configurações Globais* + sobrescrita opcional por vídeo, bloco isolado e Perfil da Fonte): *Todas ativas (OBS + Multistream)*, *Apenas OBS padrão*, *Apenas Multistream* ou *Saídas específicas* (com lista dinâmica das saídas detectadas e inclusão de nomes personalizados), toast de confirmação na Dock e cobertura completa de testes unitários (`sm-automation-tests` e `sm-websocket-tests`).
- **API WebSocket 5.x (57 comandos)** (`src/websocket/websocket-api.{h,cpp}`):
  - Novos comandos `GetStreamOutputs` e `SetStopStreamOnPlaylistEnd`, além do evento `AutomationTriggered` enriquecido com `stoppedOutputs` e `triggerScope`.

### Corrigido
- **Crash na inicialização do OBS sem plugins Multistream instalados** (`src/plugin-main.cpp`, `src/automation/stream-automation.cpp`):
  - Adicionada guarda de ciclo de vida do frontend (`sm_automation_set_frontend_ready` ativada apenas em `OBS_FRONTEND_EVENT_FINISHED_LOADING` e desativada em `PROFILE_CHANGING`/`EXIT`/`obs_module_unload`), consulta a `obs_frontend_get_streaming_output()` somente com `obs_frontend_streaming_active()` verdadeiro e filtro das saídas internas do OBS (`simple_stream`, `adv_stream`), eliminando o `Access Violation` durante o carregamento do OBS.
- **Botões colapsáveis unificados & Auto-Scroll ao expandir** (`src/ui/theme.{h,cpp}`, `src/ui/overlay-template-dialogs.cpp`, `src/ui/dialogs.cpp`, `src/ui/overlay-dock-widget.cpp`):
  - Novos helpers `configure_collapsible_section_btn` (altura fixa `30 px`, alinhamento e borda consistentes no tema `Yami`) e `scroll_reveal_expanded_section` (rolagem automática da `QScrollArea` para exibir a seção recém-aberta em *Configurações avançadas do template*, *Configurações avançadas* e *Cenas excluídas*).
- **Tradução completa em Inglês (`en-US`) dos templates embutidos & UI** (`src/overlay/overlay-template.{h,cpp}`, `src/stream-media.cpp`, `src/ui/overlay-dock-widget.cpp`, `src/ui/overlay-template-dialogs.cpp`, `data/locale/{en-US,pt-BR}.ini`):
  - Nova função `sm_template_localize_builtin()` que traduz em tempo de execução nomes, descrições, slots, campos, placeholders e opções visuais dos 5 templates embutidos conforme o idioma do OBS (preservando chaves internas e projetos salvos), além da tradução dos nomes sugeridos de overlay e placeholders do editor de slots (`926` chaves com paridade 100%).
- **Campo de Cor de Destaque compacto** (`src/ui/overlay-template-dialogs.cpp`):
  - `QLineEdit` hexadecimal ajustado para largura fixa de `150 px` com botão de amostra `28×26 px` adjacente e espaçador flexível à direita.

---

## [1.7.2] — 2026-12-04

### Adicionado & Melhorado
- **Exibição Programada de Overlay após Entrar no Program (Padrão `1,0 s`)**: herança configurável Fonte → Vídeo (`start_delay_ms`, `0,0 s` a `60,0 s`) mantendo o overlay visível imediatamente no Preview para conferência e exibindo automaticamente após o atraso ao entrar no Program.
- **Preview Composto Vídeo + Overlay (`PRV · CUE` e Trim Preview)**: mini-player **`PRV · CUE`** na Dock `SM Media` (com botão **`GC`**) e **Trim Preview** agora renderizam a camada de overlay via GPU sobre o vídeo sem afetar áudio ou mixer.

### Corrigido
- **Layout em *Editar Overlay* e *Gerenciador de Templates***: `QScrollArea` com cabeçalho e rodapé fixos impedindo o esmagamento vertical de listas/grupos ao expandir seções, descrição multi-linha em `QPlainTextEdit`, `setWordWrap(true)`, `setCursorPosition(0)` e paridade de `785` chaves de localização.

---

## [1.7.1] — 2026-12-04

### Adicionado & Melhorado
- **Template Studio — Redesign Canvas-First (`data/studio/index.html`)**:
  - Nova organização focada no palco `1920 × 1080`: Topbar enxuta de 1 linha (`44 px`), painéis laterais recolhíveis e redimensionáveis (`Camadas` padrão à esquerda + Inspetor em 3 abas `Design | Animação | Dados` à direita), atalho **`Tab`** para **Modo Foco 100% Canvas** e Simulador recolhido em **mini-barra (`36 px`)** na base com chips rápidos de visibilidade e expansão/redimensionamento sob demanda.
  - **Canvas infinito com Pan & Zoom livres** (`Ctrl+Scroll`, `Espaço + Arrastar` ou botão do meio, `Shift+1` Ajustar, `Shift+0` 100%, backdrop dot-grid) + HUD flutuante discreto na base do canvas (`Zoom`, `Fundo`, `Safe Area`, `Snap`, `Editar`, `▶ Animação`) e botão flutuante **`+ Inserir`** no topo esquerdo.
  - **Edição direta completa no Canvas sem lag (60 FPS)**: seleção direta tanto de Slots quanto de elementos internos (`.el-hitbox`), arraste e redimensionamento nas duas laterais com atualização direta no DOM (sem recarregar iframe a cada pixel), snap slot-com-slot (linhas magenta) + Safe Area/centro, **edição inline de texto por duplo clique**, barra flutuante contextual sobre a seleção (`#canvasQuickbar`), menu de clique direito no canvas, seletor visual de **Âncora 3×3 (9 pontos)** com suporte a `center-left`/`center`/`center-right`, cascata visual de *Stagger* e atalhos de teclado (`Setas`/`Shift+Setas`, `Ctrl+D`, `Delete`, `Esc`).
- **Overlays Globais (DSK — Sem Fontes nas Cenas) (`src/overlay/overlay-source.{h,cpp}`, `src/plugin-main.cpp`, `src/ui/overlay-dock-widget.cpp`, `data/remote/index.html`)**:
  - Novo modo padrão **Global (Todas as cenas)** no diálogo `+ Novo Overlay`: renderiza múltiplos overlays simultaneamente sobre qualquer cena e transição do OBS sem adicionar nenhuma fonte às cenas nem poluir o painel Fontes/Mixer de Áudio, usando uma cena privada (`__sm_global_dsk__`) montada em canal de saída livre (`63..7`).
  - Persistência automática **por Coleção de Cenas** do OBS (`obs_frontend_add_save_callback` na chave `"stream_media_global_overlays"`), Z-order sincronizado com a ordem dos cards na Dock (`Fixar`, `Mover para cima/baixo`), suporte opcional ao áudio do navegador mixado nativamente no Program e compatibilidade total com todos os comandos WebSocket 5.x, Web Remote (badges `GLOBAL` / `PAUSADO`) e Template Studio Live Preview.
  - Regra opcional de **Cenas excluídas (ocultar automaticamente)** em *Edit Overlay* para suprimir automaticamente um Overlay Global em cenas específicas (como Vinhetas/Intervalos) sem perder os itens armados, restaurando ao retornar ao ar.
- **Dock `SM Overlays` — Organização & Operação Multi-Overlay (`src/ui/overlay-dock-widget.{h,cpp}`)**:
  - Nova barra de controle rápida com filtros **`Todos | Global | Cena | No Ar (N)`**, badges **`GLOBAL`** e **`PAUSADO`**, busca instantânea (filtra por nome da fonte, template e texto das entradas), botão **Recolher / Expandir todos** e banner condicional **`Ocultar Todos`** quando houver overlays no ar.
  - Cards recolhíveis (clicando no chevron `▸`/`▾`) mantendo sempre visível no cabeçalho o estado **`NO AR`/`PGM`/`PRV`**, resumo da entrada ativa e botões `Links` + `Exibir`/`Ocultar`.
  - Favoritos fixáveis no topo (`★`), reordenação salva (`Mover para cima/baixo`), botão **`+`** direto em cada slot do card para criar entradas em 1 clique, **menu de clique direito nos chips** (*Exibir/Ocultar*, *Editar entrada…*, *Duplicar entrada*, *Remover entrada*) e menu **`⋯`** completo no card (*Editar*, *Renomear fonte*, *Fixar*, *Subir/Descer*, *Recarregar HTML*, *Abrir no Studio*, *Remover da cena*).
  - Diálogo guiado **`+ Novo Overlay`**: lista selecionável de templates com badge, descrição e resumo de campos (`Slots`), auto-sugestão de nome (`SM Placar`, `SM Notícias`, `SM Overlay`, etc.), opção de abrir o editor em seguida e atalho **Criar template no Studio**.
  - Chips e controles ao vivo de placar/cronômetro organizados com `sm_flow_layout_t` responsivo (quebra automática de linha em docks estreitas, sem cortes horizontais e com texto completo no tooltip).
- **Nomenclatura Compacta nas Abas e Fontes (`settings.h`, `overlay-source.h`)**:
  - Abas das docks renomeadas para **`SM Overlays`** e **`SM Media`** e nome padrão das novas fontes de overlay para **`SM Overlay`** (preservando todos os IDs internos `stream_media`, `stream_media_overlay`, `stream_media_dock` e `stream_media_overlay_dock`).
- **Janela `Edit Overlay` & Gerenciador de Templates (`overlay-template-dialogs.cpp`)**:
  - Atalhos rápidos **`[Templates...]`** e **`[Studio]`** ao lado do seletor de template em *Edit Overlay*, barra de vínculos e CSV separada em 2 linhas, ícones vetoriais `↑`/`↓` (`26×26`) e painel esquerdo do Gerenciador de Templates ampliado (`820×520`).

### Corrigido
- **Chave de idioma ausente (`data/locale/*.ini`)**: adicionada `OverlayTemplateLabel="Template:"` em `pt-BR.ini` e `en-US.ini`.
- **Prevenção global de cortes de texto no tema OBS `Yami` (`theme.{h,cpp}`, `dialogs.cpp`, `dock-widget.cpp`)**:
  - Inclusão de `margin: 0px;` em todas as fábricas de QSS e criação de `configure_compact_text_btn` / `fit_text_button_width` (cálculo via `QFontMetrics` + `setMinimumWidth`), eliminando cortes de texto nos botões de *Edit Overlay*, *Gerenciador de Templates*, *Editar Pares*, *Editor de Vídeo*, *Edição em Lote*, *Perfil da Fonte*, *Configurações Globais* e ambas as Docks, além do ajuste vertical do botão *Configurações avançadas do template*.
- **Build standalone Linux (`src/video/video-engine.cpp`)**: corrigido warning `-Werror=unused-but-set-variable` na variável `prev_scale` quando compilado com `SM_STANDALONE_TESTS`.

---

## [1.7.0] — 2026-12-03

### Adicionado & Melhorado
- **Áudio Broadcast Configurável (Global + Por Vídeo)**:
  - Novo motor ITU-R BS.1770-4 (`src/audio/audio-loudness.{h,cpp}`) com medição offline assíncrona via Windows Media Foundation (`IMFSourceReader`, amostragem multi-janela em vídeos >10 min) persistida no cache em disco v3 (`lufs_x100`), além de nivelador lock-free em tempo real (`sm_realtime_lufs_leveler_t`) para formatos não decodificados offline (`.mkv`, `.webm`, `.flv`).
  - Ajuste manual de ganho por item (`-24..+12 dB`), alvo de normalização configurável (`-23..-14 LUFS`), teto de ganho automático e herança em 2 níveis (aba *Áudio Broadcast* em Configurações Globais + controles no Editor de Vídeo e badges na Dock).
  - **Fade-out suave** configurável (`0..2000 ms`) no comando manual **Stop** (com corte imediato no 2º clique) e rampa automática ao aproximar do **Trim Out**, além de separação de ganho entre slot ativo e `fading_slot_` durante crossfades em `sm_audio_mixer_t`.
- **Template Studio v2 — Broadcast Pro (`data/studio/index.html`)**:
  - **Stagger em cascata**: atraso por elemento (`staggerMs`) e modo de saída (`reverse` / `none`) compilados para variáveis CSS `--sm-delay-in` / `--sm-delay-out`.
  - **Brand Kit Offline**: paletas reutilizáveis (`localStorage` + JSON import/export), logos Data URI inseridos em 1 clique e fontes `.woff2/.ttf/.otf` convertidas em `@font-face` Base64 dentro do próprio `.html`.
  - **Live Preview no OBS**: envio não-destrutivo do template em edição direto para fontes `StreamMedia` ou `StreamMedia Overlay` sem salvar em disco (`_live_preview_*.html`), com opção de auto-sync.
  - Novo preset **Placar + Cronômetro Ao Vivo** (`scoreboard_live_pro`) e simulador interativo com controles `+1/-1` e `▶/⏸/↺`.
- **Overlays Interativos, Web Remote & WebSocket 5.x (`55` comandos)**:
  - Novos subcampos `"counter"` e `"timer"` (`base_sec|running|direction|started_epoch_ms`) no template nativo `corner-bug-scoreboard.html`, com barra ao vivo na Dock `StreamMedia Overlays` e nova aba **Overlays & Placar** (`250 ms` tick) no Painel Web Remoto (`data/remote/index.html`).
  - 10 novos comandos WebSocket (`ListOverlaySources`, `GetOverlaySourceState`, `ActivateOverlayEntry`, `ClearOverlaySource`, `UpsertOverlayEntry`, `DeleteOverlayEntry`, `AdjustOverlayCounter`, `ControlOverlayTimer`, `PreviewOverlayTemplate`, `ClearOverlayPreview`) e evento `OverlaySourcesChanged`.
- **Abas da Dock — Criação Rápida, Botões Maiores & Ergonomia Broadcast**:
  - Barra de abas sempre acessível nos modos **Automático** e **Abas** (mostrando a aba `Auto` + pílula `+ Nova Aba`, alternando para o Modo Abas ao criar/fixar).
  - Botões maiores (`32 px` de altura, área `36 px`, fonte `12 px`, ponto tally `10 px`, `+` de `32×32 px`, topo `28×28 px`) e setas discretas `‹ ›` quando há overflow lateral.
  - Fluxo híbrido no `+`: **`Nova Aba de Playlist (nesta fonte)...`** (cria bloco isolado com nome, cor e reprodução sequencial e fixa como aba), **`Fixar fonte atual`**, **`Fixar todas as fontes existentes`** e **`+ Criar nova fonte StreamMedia...`**.
  - Interações diretas no chip: fechar no `×` ou clique do meio, duplo clique para renomear, drag-and-drop para reordenar (`sm_dock_tabs_reorder`), faixa esquerda de cor e contador sutil de itens `(N)`.
- **Instalador Windows (`installer/stream-media-plugin.iss`)**:
  - Adicionado checkbox opcional na conclusão *"Abrir o OBS Studio"* / *"Launch OBS Studio"*, **desmarcado por padrão**.

### Corrigido & Simplificado
- **Fonte `StreamMedia Overlay` (`src/overlay/overlay-source.cpp`)**: removidas as opções redundantes de HTML local / Browser Source (`url`, `local_file`, `is_local_file`, `overlay_mode`), dedicando a fonte exclusivamente aos Templates de Overlay.
- **Dock `StreamMedia Overlays` (`src/ui/overlay-dock-widget.cpp`)**: barra superior reorganizada em 2 linhas (`28 px` de altura, largura mínima via `QFontMetrics`) para evitar cortes nos rótulos em painéis estreitos.

---

## [1.6.0] — 2026-12-02

### Adicionado & Melhorado
- **StreamMedia Template Studio (Web — `data/studio/index.html`)**:
  - Aplicação web standalone offline-first (zero CDN externo) para criação e edição de templates de overlay (GC / Lower Thirds / Placares / Tickers / Créditos).
  - **Edição Híbrida**: Editor Visual em palco `1920 × 1080` com arraste/redimensionamento de slots, guias de Safe Area (`5%` / `10%`) e snap de `8 px`, 6 Presets Broadcast prontos, Editor Visual de Manifesto (`sm-template-manifest`), painel automático de Variáveis CSS (`:root`), Editor de Código HTML/CSS/JS e Preview ao vivo.
  - **Edição Segura de Templates Existentes**: templates criados no Studio restauram o projeto visual completo via `sm-template-studio`; templates nativos são protegidos (clonados automaticamente ao salvar preservando chaves de `slots`/`subfields`); HTMLs feitos à mão permitem edição via Manifesto, `:root`, Código ou conversão para Preset Visual.
  - **Simulador & Validador Broadcast**: simulador de slots, vínculos, cross-swap, opções e eventos de vídeo (`streammedia:state`, `streammedia:time`, `streammedia:cue`), suporte a logos inline em Data URI e validador automático do contrato StreamMedia.
- **API WebSocket 5.x Global de Templates & Hot-Reload (45 comandos no total)**:
  - Novos comandos `GetOverlayTemplateSource`, `SaveOverlayTemplate`, `DuplicateOverlayTemplate` e `DeleteOverlayTemplate`, além de `GetOverlayTemplates` global (funciona mesmo sem nenhuma fonte `StreamMedia` na cena) e evento `OverlayTemplatesChanged`.
  - Store sandboxed com gravação atômica, proteção contra path traversal e limite de `5 MiB`, além de **hot-reload automático** em fontes `StreamMedia` e `StreamMedia Overlay` que utilizam o template editado.
- **Atalhos Integrados no OBS & Web Remote**:
  - Menu `⋯ → Ferramentas → Abrir Template Studio (Web)...` na Dock principal, botão `Studio` na Dock `StreamMedia Overlays`, botões `Criar no Studio...` e `Editar no Studio...` no Gerenciador de Templates (`?template=<id>` / `?mode=new`) e botão `Template Studio` no topo do Painel Web Remoto.

### Corrigido
- **Monitoramento de Áudio no OBS (`src/stream-media.cpp`)**: removida a sobrescrita de `obs_source_set_monitoring_type(owner_, ...)` ao reproduzir/enviar vídeos para o Program ou atualizar propriedades, preservando o modo de monitoramento configurado pelo usuário nas *Propriedades de Áudio Avançadas* do OBS.

---

## [1.5.0] — 2026-11-25

### Adicionado & Melhorado
- **Nova Fonte OBS `StreamMedia Overlay` (`stream_media_overlay`) & Dock Dedicada `StreamMedia Overlays`**:
  - Fonte independente de mídia/vídeo dedicada exclusivamente a GC e Overlays HTML interativos (com suporte opcional a áudio de efeitos sonoros no Mixer do OBS), operável e editável de forma autônoma em qualquer cena.
  - Nova Dock opcional **StreamMedia Overlays** para operar e editar todas as fontes de overlay (da cena atual ou de todas as cenas) lado a lado com a Dock principal, além de criação/edição rápida integrada ao menu `OVL ▾`.
- **4 Novos Templates HTML Nativos de GC**:
  - **Plantão / Última Hora** (`breaking-news-ticker.html`) com faixa deslizante e cor configurável.
  - **Selo de Canto / Placar** (`corner-bug-scoreboard.html`) com posicionamento nos 4 cantos.
  - **Crédito de Palestrante / Entrevistado** (`speaker-credit.html`) com badge de função e alinhamento configurável.
  - **Cartão de Pauta / Agenda** (`agenda-rundown-card.html`) lateral com destaque do tópico atual.
  - Importação e exportação **CSV** de entradas de GC no editor de dados e validação defensiva de cores nos templates.
- **Audio Mixer Lock-Free Unificado**:
  - Novo motor lock-free (`sm_audio_mixer_t` + ring buffer planar SPSC sem alocações ou mutexes na thread de áudio) com **crossfade real ponderado de áudio** entre vídeos em transição, soma simultânea com áudio da camada Browser, *soft-clipping* suave acima de `0.95` e guarda de timestamp monotônico.
- **Operação ao Vivo, Hotkeys de GC & Painel Web Remoto**:
  - 8 novos **OBS Hotkeys** para GC/Overlay (`Limpar GC`, `Alternar vínculos`, `Alternar StreamMedia Overlay`, `Disparar Slot 1–5`).
  - Toggle condicional `🔗 Vínculos: ON/OFF` e botão rápido de edição `✎` no card expandido da Dock; botão discreto `+ Adicionar GC` quando o item não possui GC.
  - Painel Web Remoto atualizado com slider de **Volume**, toggle **⏹ Parar Live**, botão **↻ Overlay** e atalhos `Enter` / `Escape` no modal de GC.
- **Pre-Flight, Backtiming & Performance**:
  - Rodapé do rundown com **Backtiming** (`~HH:MM:SS`), alerta de arquivos offline (`⚠ N offline`) e indicador `⏹ Stop`.
  - Poll de 10 Hz da Dock otimizado via payload leve (`sm_playback_poll_t`) sem cópia profunda da playlist e cálculo de ocorrências em $O(N)$.
  - Reconexão automática de **Watch Folder** para pastas de rede temporariamente offline.

### Corrigido & Polimento de UI / High-DPI
- **Padronização High-DPI e Tema `Yami`**:
  - Swatches de cor nos diálogos padronizados no mesmo estilo quadrado arredondado do dropdown (com quadrado tracejado no lugar do `×` para *Sem cor*), ícones vetoriais rasterizados em `3×` DPR, split buttons `[ + | ⌄ ]` e `[ OVL | ⌄ ]` unificados, `min-height: 0px` em todos os botões compactos e larguras confortáveis sem corte em *Scaling mode* a 125%–150% DPI.
  - Card expandido priorizando GC no topo; resolução/FPS/duração movidos para o *tooltip* da miniatura (desligados por padrão na lista) e miniaturas em modo `FIT` (`KeepAspectRatio`) com DPR 1:1 sem corte em vídeos verticais (`1080×1920`).
  - Avisos silenciosos (`NoIcon`) no editor de templates (sem beep do Windows durante lives), seek diferido de `trim_in_ms` no Trim Preview e estilo visual de seleção nos cabeçalhos de bloco.

---

## [1.4.8] — 2026-11-24

### Adicionado & Melhorado
- **Compatibilidade Nativa OBS Studio 33+ (Fim do alerta *Legacy*)**:
  - Artefatos CMake, instalador Windows e pacote portátil `.zip` (`stream-media-plugin-1.4.8-windows-x64.zip`) atualizados para o layout plano oficial do OBS 33+ (`stream-media-plugin.dll` diretamente ao lado de `data\`).
  - O instalador detecta automaticamente a versão de `obs64.exe` (`>= 33` vs `< 33`), mantendo compatibilidade com OBS 30–32 e removendo automaticamente a pasta legada `bin\64bit\` (ou `obs-plugins\64bit\` no Portable) durante atualizações no OBS 33+.
- **Pré-carregamento Antecipado do Próximo Vídeo (`NEXT`)**:
  - Pré-carrega automaticamente o próximo vídeo/imagem da fila no slot inativo do *double-buffer* ~5 s antes do término do vídeo atual (pausado em `trim_in_ms`, sem vazamento de áudio), reduzindo a latência de transição a praticamente `0 ms`.
  - Configurável em **Configurações Globais → Geral → Segurança e Automação** (ativado por padrão).
- **Edição Rápida de GC ao Vivo pelo Painel Web Remoto**:
  - Novos comandos WebSocket 5.x (`UpsertTemplateEntry` e `DeleteTemplateEntry`) e modal responsivo no Painel Remoto (`data/remote/index.html`) para criar, editar e excluir registros de GC por slot direto do celular/tablet, atualizando o overlay no ar instantaneamente sem recarregar o HTML.
- **Exportação e Importação de Pacote Portátil (*Collect Files*)**:
  - Nova ação `⋯ → Lista → Exportar pacote portátil (Collect Files)...` que copia mídias (com deduplicação) para `media/`, templates customizados/overlays locais para `templates/` e gera `playlist.json` com caminhos relativos.
  - `Importar lista...` resolve automaticamente caminhos relativos e registra templates customizados incluídos no pacote.

### Corrigido & UX
- **Painel Web Remoto sincronizado em tempo real**:
  - Corrigido o desencontro de UUID entre `GetInputList` (`inputUuid` nativo do OBS) e o `instance_uuid` interno do plugin (`sm_websocket_router_t` agora resolve `instance_uuid`, `obs_uuid` e `sourceName`, além do novo comando `ListInstances`).
  - Adicionado evento `VendorEvent` `PlaylistChanged` emitido em todas as alterações da playlist (arrastar, importar, Watch Folder, reordenar, editar), atualizando o Painel Remoto instantaneamente.
- **Remoção do duplo clique para dar play no PGM**:
  - Removido o disparo de reprodução por duplo clique nos cards da playlist (e a opção correspondente em Configurações Globais); cliques rápidos agora apenas expandem/recolhem o card com segurança, evitando disparos acidentais no Programa.

---

## [1.4.7] — 2026-11-24

### Adicionado & Melhorado
- **Controle Dinâmico de Preview e Overlay na Dock**:
  - **Ocultação inteligente do botão Preview**: quando um vídeo está no ar (reproduzindo ou ativo), o botão `👁 Preview` do seu card é automaticamente ocultado para evitar acionamentos acidentais durante a transmissão.
  - **Botão dinâmico de alternância de Overlay com animação**: vídeos com dados de overlay exibem um botão dinâmico no card (`Ocultar overlay` ⇄ `Mostrar overlay`) que sincroniza o estado de visibilidade animada do GC ativo.
  - **Botão dividido OVL no Player Card (`[ OVL | ▾ ]`)**: substitui o menu antigo `GC ▾` por um botão dividido unificado onde o clique principal no botão `OVL` dispara a exibição/ocultação animada do template ativo (ou visibilidade da camada web) com indicação visual de estado, e a seta `▾` abre o menu rápido de seleção de template ("— Nenhum —", templates cadastrados e atalho para o Gerenciador).
  - **Remoção de botões redundantes na dock**: removidos os botões `GC` e `Ocultar tudo` redundantes do card expandido, mantendo a edição via `✎` / `⚙` e a operação centralizada nos botões de ação e pílulas de registros.
- **Ferramentas de Vínculo de Dados de Overlay**:
  - **🔗 Vincular por ordem**: vincula automaticamente os registros de dois campos pela sua ordem posicional (1º ⇄ 1º, 2º ⇄ 2º, etc.) em 1 clique.
  - **⇄ Editar pares vinculados**: novo diálogo modal com tabela lado a lado para visualizar, editar, adicionar e remover pares de correspondência entre slots com seletores suspensos.
  - **✖ Limpar vínculos**: remove todos os links entre registros de slots com um clique.
  - **☐ Vincular automaticamente ao criar**: opção configurável persistente na configuração global que vincula automaticamente novos registros adicionados aos registros correspondentes de outros slots.
- **Redesign da Aba "Overlay & GC" na Janela Configurar Vídeo**:
  - **Dados no topo**: lista de slots e registros de GC posicionados imediatamente no topo da aba para edição rápida e direta.
  - **Painel CTA dinâmico**: quando nenhum template estiver selecionado, exibe um painel de boas-vindas com orientações e botões de ação direta (`🎨 Escolher template`, `📁 Importar / Gerenciar templates…`, `🌐 Usar Browser Source personalizada`).
  - **Opção "— Nenhum —"**: templates nativos não são mais ativados por padrão; novas fontes e mídias iniciam sem template ativo até que um seja explicitamente escolhido.
  - **Configurações avançadas colapsáveis**: modo de overlay, disparo automático, auto-ocultação, opções visuais e Browser Source agrupados em seção retrátil "▸ Configurações avançadas".
- **Cue Preview Monitor: "PGM ⏵ daqui"**:
  - Novo botão de transição rápida no monitor de pré-escuta que envia o vídeo diretamente para o Programa continuando exatamente da posição em que o preview se encontra, ao lado do botão tradicional `PGM` (que reinicia a partir do início).
- **Simplificação e Agrupamento dos Menus de Contexto**:
  - Menu de contexto do item reestruturado com submenus temáticos compactos (`Mover ▸`, `Marcar status ▸`, `Overlay / GC ▸`, `Arquivo ▸`), eliminando ações redundantes.
  - Menu de contexto de blocos enxugado com agrupamento em `Mais ações ▸`.
  - Menu `⋯` da lista organizado em categorias claras (`Ferramentas ▸`, `Lista ▸`, `+ Bloco`, `Limpar playlist`).

---

## [1.4.6] — 2026-11-24

### Adicionado
- **Sistema de Templates de Overlay (GC / Lower Thirds Dinâmicos)**:
  - **2 modos de Overlay com herança Fonte/Cena → Mídia**: **Template de Overlay (Padrão)** e **Browser Source**, configuráveis como padrão global da fonte em `[⚙ Fonte] → Overlay & GC` (ou via menu rápido **`GC ▾`** no Player Card) e sobrescritos individualmente por mídia (`Herdar da fonte`, `Template específico`, `Browser Source` ou `Desativar`).
  - **Arquitetura de template HTML autocontido**: manifesto JSON embutido (`<script type="application/json" id="sm-template-manifest">`) interpretado nativamente em C++ (`src/overlay/overlay-template.{h,cpp}`), com suporte a múltiplos **campos (*slots*) dinâmicos**, subcampos compostos (ex.: `Nome` + `Profissão` e `Título da Matéria`), múltiplos registros cadastráveis por campo e opções visuais personalizáveis por template.
  - **Vínculos (*Links*) bidirecionais opcionais entre campos**: conecte registros entre campos (ex.: *José — Pedreiro* ⇄ *Como é o trabalho de um pedreiro*) para alternar ambos em 1 clique, com chave ao vivo **`🔗 Links`** para ligar/desligar a propagação instantaneamente sem perder o cadastro.
  - **Operação ao vivo no Card Expandido da Dock**: ao clicar em um item da lista, o card expande botões dinâmicos por campo (*pill buttons* com quebra automática de linha) para trocar/ocultar GCs ao vivo sem recarregar o HTML quando o item está no ar, ou **pré-armar** o GC de itens fora do ar com segurança; inclui chip **`GC N`**, botão dedicado **`GC`**, **`Ocultar tudo`**, atalhos **`Copiar GC` / `Colar GC`** no menu de contexto e opção global para mostrar/ocultar os controles rápidos no card.
  - **Cadastro de dados por mídia & Gerenciador Global de Templates**: nova aba **`Overlay & GC`** na janela **Configurar Vídeo / Mídia** (com navegação `◀ Anterior` / `Próximo ▶` preservada) e modal **Gerenciador de Templates de Overlay** (`⋯ → Gerenciar Templates de Overlay...`) para cadastrar/importar templates `.html` locais, recarregar manifesto, duplicar, pré-visualizar no navegador ou excluir.
  - **Comportamento de disparo, auto-ocultação e Cue**: suporte a início manual, exibição automática ao iniciar mídia (1º registro ou último pré-armado), disparo em Cue Point, `auto_hide_sec`, `hide_on_stop` e *replay burst* pós-carregamento (`250 ms` / `800 ms`) garantindo sincronização confiável mesmo após recarregamento do `obs-browser`.
  - **Template Base Nativo & Especificação para Agent Harness**: incluso o template de referência offline [`data/templates/news-gc-lower-third.html`](data/templates/news-gc-lower-third.html) e o contrato técnico completo em [`docs/overlay-templates.md`](docs/overlay-templates.md) para criação, clonagem e validação de novos templates.
- **WebSocket 5.x (38 comandos) & Painel Web Remoto**:
  - 5 novos comandos no vendor `stream_media`: `GetOverlayTemplates`, `GetItemTemplateState`, `ActivateTemplateEntry`, `SetTemplateLinksEnabled` e `ClearTemplateOverlay`, além do evento `TemplateStateChanged`, payload JS `streammedia:template` e metadados de GC em `GetPlaylist` e `GetOverlayStatus`.
  - Painel Web Remoto ([`data/remote/index.html`](data/remote/index.html)) atualizado com painel de GC ao vivo no card *No Ar*, toggle `🔗 Links`, botão *Ocultar* e gaveta expansível `GC N` nos itens da playlist.

### Alterado & Compatibilidade
- Migração automática de fontes e itens legados com URL ou arquivo HTML customizado diretamente para o modo **Browser Source**, preservando 100% das configurações anteriores.
- Suítes CTest (`sm-browser-tests` e `sm-websocket-tests`) ampliadas para cobrir parser de manifesto, resolução de links bidirecionais, persistência JSON de dados de GC e os 5 novos comandos WebSocket.

---

## [1.4.5] — 2026-11-22

### Adicionado & Melhorado
- **Redesign Completo das Janelas & Modais (`v1.4.2`–`v1.4.4`)**:
  - Janela unificada **Configurações da Fonte (`[⚙ Fonte]`)** em 4 abas (*Perfil & Comportamento*, *Padrões de Novos Itens*, *Pasta Monitorada* e *Browser Layer Base*), com opção para aplicar padrões a todos os itens existentes em 1 clique.
  - Modal **Configurar Vídeo / Mídia** com cabeçalho identidade sempre visível no topo, mini-preview GPU com botões de salto rápidos (`⇥ In`, `⇥ Cue`, `⇥ Out - 3s`), botão **`Abrir HTML`** e navegação **`◀ Anterior` / `Próximo ▶`** in-place sem fechar a janela.
  - **Dock Compact Pro & Evoluções UI/UX**: movimentação atômica de blocos inteiros (`sm_playlist_move_block`), drop externo direcionado sobre blocos, contador `2/5 · 01:45` e botão `+` nos cabeçalhos, contagem regressiva do bloco (`Bloco: -MM:SS`) no Player Card, timer clicável/responsivo, rolagem horizontal em abas, atalho 1-clique de Modo/Fixar (`📌`), botão rápido de renomear (`✎`) e auto-scroll inteligente para o item ativo.
- **Produtividade por Teclado & Ações em Bloco (`v1.4.5`)**:
  - Navegação na Dock por teclado (`↑`/`↓`, `Shift+↑`/`↓` para múltipla seleção, `Alt+↑`/`↓` para mover, `Ctrl+A`, `Ctrl+E`, `F2`, `Delete`).
  - Submenu **`Mover para o bloco ▸`** no menu de contexto de itens/lote e novas ações no menu do bloco (*Selecionar todos os itens deste bloco* e *Resetar exibidos deste bloco*).
  - **Painel Web Remoto & WebSocket (`v1.4.5`)**: `GetStreamMediaState` passa a exportar `activeBlockId`, `resolvedNextItemId` e `resolvedNextTitle`, e [data/remote/index.html](data/remote/index.html) exibe `NEXT` automático, `Bloco: -MM:SS` e contador `2/5 · 01:45` nos cabeçalhos.

### Corrigido
- **Remoção segura de blocos (`v1.4.5`)**: remover um cabeçalho com vídeos filhos agora pergunta entre remover apenas o separador ou remover o bloco inteiro com seus vídeos (evitando fusões acidentais).
- **Consistência de seleção & bloco ativo**: `Shift+Clique` e `Ctrl+A` ignoram cabeçalhos de bloco durante seleção em lote, e `active_block_id_` é recalculado automaticamente após mover, reordenar ou remover itens/blocos.
- **Engine & Studio Mode**: transição `PGM`/`→ Program` resiliente via UUID mesmo com cena renomeada, preservação de overlay personalizado durante atualizações no OBS, proteção contra reentrância em mutex e Watch Folder multi-fonte em segundo plano.

---

## [1.4.0] — 2026-11-22

### Adicionado
- **Múltiplas Fontes Independentes & 3 Modos de Operação da Dock (`Automático`, `Fixo`, `Abas`)**:
  - Novo **Modo Abas** com barra compacta no topo da Dock, aba dinâmica `Auto` opcional à esquerda, abas fixadas apontando para uma **Fonte completa** ou para um **Bloco/Intervalo específico**, indicador **Mini-Tally** em tempo real (`🔴`/`🟠`/`🟢`) em cada aba, menu `[+]` para fixar abas ou criar novas fontes nomeadas em qualquer cena do OBS, menu de contexto nas abas (Renomear, Configurar Fonte, Duplicar, Mover, Fechar) e recuperação elegante (*Reconectar / Fechar*) caso uma fonte seja removida.
  - Resolução resiliente por `source_uuid` caso o usuário renomeie a cena no OBS.
- **Blocos Executáveis / Múltiplos Intervalos (`Intervalo 1`, `Intervalo 2`, `Intervalo 3`)**:
  - Os separadores (`SM_ITEM_HEADER`) agora possuem botões **`▶`** (Tocar Bloco no Preview), **`PGM`** (Tocar Bloco no Program) e **`⚙`** (Configurar Bloco), além de duração parcial e contador de tempo restante do bloco no rodapé.
  - **Isolamento automático de blocos (`isolate_blocks = true`)**: ao terminar o último vídeo de um bloco, a reprodução nunca vaza automaticamente para o bloco seguinte.
  - **7 ações configuráveis ao finalizar cada bloco**: *Parar completamente*, *Repetir bloco em loop*, *Parar e preparar 1º item (Cue)*, *Reproduzir 1º item (Abertura) uma vez e parar* (com trava anti-loop), *Trocar para outra cena* (incluindo `(Voltar para cena anterior)`), *Tocar outro bloco ou item* e *Encerrar transmissão (Stop Stream)* (obedecendo todas as regras de segurança).
- **Ocorrências Independentes & Repetição Intencional de Vídeos**:
  - Diálogo de confirmação ao adicionar um vídeo já presente na sequência (`"Este vídeo já foi adicionado à sequência. Deseja adicioná-lo novamente?"` -> `Adicionar novamente` / `Cancelar`, e variante em lote `Adicionar todos` / `Ignorar repetidos` / `Cancelar`), com política configurável por fonte (`Perguntar`, `Ignorar`, `Permitir`).
  - Chip visual de ocorrência (`#1`, `#2`) para arquivos repetidos, atalho **`F2`** e menu de contexto para **`Renomear ocorrência...`** (ex.: *Abertura* / *Encerramento*) e **`Duplicar ocorrência`**, além do submenu **`Reutilizar mídia desta fonte`** no botão `+ Adicionar ▾`.
- **Templates Reutilizáveis de Bloco**:
  - Salve qualquer bloco/intervalo como template global (*Salvar como Template...*), insira novos blocos prontos em 1 clique com UUIDs independentes e estado limpo (`played = false`), duplique blocos existentes e gerencie templates no modal dedicado.
- **Configurações Independentes por Fonte (`[⚙ Fonte]`)**:
  - Modal dedicado com presets de finalidade (**Matérias / Individual**, **Intervalos / Sequências**, **Personalizado**), política individual ao sair da cena (*Herdar global*, *Parar*, *Pausar mantendo posição*, *Continuar em segundo plano*), isolamento de blocos, política de repetidos e valores padrão para novos itens (escala, fim de vídeo, transição, crossfade e cena destino).
- **WebSocket 5.x (33 comandos) & Painel Web Remoto**:
  - Novos comandos `PlayBlock`, `PlayBlockToProgram` e `DuplicateItem`, metadados de bloco no `GetPlaylist` e botões `▶` / `PGM` nos cabeçalhos de bloco no Painel Web Remoto (`data/remote/index.html`).

---

## [1.3.0] — 2026-11-22

### Adicionado
- **Dock Pro & Ergonomia em Larguras Estreitas**:
  - Títulos com elipse limpa (`sm_elided_label_t`), ações da linha (`👁 ⚙ ×`) exibidas sob demanda no hover (configurável em *Aparência da Dock*) e **tooltip rico** com arquivo, duração efetiva, corte, velocidade, transição, ação ao terminar e anotação.
  - **Atualização incremental in-place** dos cards da playlist: chegadas de miniaturas/durações, alternância de *Já exibido*, *NEXT* e mudança de Tally atualizam os widgets existentes sem destruir a lista nem perder a posição do scroll.
  - **Separadores / Blocos de Rundown recolhíveis**: organize listas grandes em blocos (`▾ BLOCO 1 — MATÉRIAS`) com cor de destaque, soma automática da duração parcial do bloco e suporte a arraste (Drag & Drop), ignorados automaticamente na reprodução sequencial.
  - **Indicador `NEXT` & *Play Next* (fila manual)**: defina qualquer mídia como próxima pelo menu de contexto (`Definir como próximo`), exibindo chip ciano `NEXT` no card e linha compacta `A seguir: <título>` no Player Card (com prioridade acima do sequencial).
  - **Timeline visual de Trim & Cue**: os sliders do Player Card, Monitor de Prévia (Cue) e Trim Visual pintam regiões escurecidas fora de `[Trim In, Trim Out]`, colchetes verticais e marcador amarelo no ponto de `Cue Point`.
  - **Filtros rápidos na linha da busca**: botão toggle **`Pendentes`** (ocultar itens já exibidos) e filtro por **cor de identificação** sem ocupar altura extra.
  - **Auto-ocultar inteligente de `Overlay / Reload`**: a linha do Browser Layer no Player só aparece quando há URL/arquivo HTML configurado na fonte ou em algum item da playlist.
  - **Voltar para cena anterior (`__previous_scene__`)**: nova opção no topo de *Trocar cena ao terminar* (e em *Editar em lote*) retornando automaticamente para a cena anterior do Program.
  - **Relocalização inteligente em lote**: ao relocalizar um arquivo ausente, o plugin detecta automaticamente outros itens ausentes na mesma pasta nova e oferece relocalizar todos com 1 clique.
  - **Cache persistente de miniaturas e durações em disco (`thumb_cache/`)**: até 500 entradas validadas por `tamanho + data de modificação`, tornando a abertura do OBS praticamente instantânea mesmo em pastas de rede (limpo automaticamente ao usar *Reverificar arquivos*).
- **Suporte a Imagens / Cartelas (`image_source`) na Playlist**:
  - Adicione `.png`, `.jpg`, `.jpeg`, `.webp` e `.bmp` via `+ Adicionar`, arraste na Dock ou Watch Folder (mantendo o arraste de imagens no Preview do OBS no comportamento nativo).
  - Duração configurável por cartela (`0 s` = manual/infinito `∞`, ou tempo fixo com contagem regressiva e disparo de automações/próximo item) + chip `IMG`.
- **4 Transições GPU & Velocidade de Reprodução (`50%–200%`)**:
  - Shader GPU expandido com **`Crossfade`**, **`Dip to Black`**, **`Slide (deslizar)`** e **`Wipe suave`** operando entre Vídeo ↔ Vídeo, Vídeo ↔ Imagem e Imagem ↔ Imagem.
  - Controle de velocidade (`50%–200%` com presets `0.5× / 1.0× / 1.25× / 1.5× / 2.0×`) em *Configurar Vídeo* e *Editar em lote*, com ajuste automático da duração efetiva e da contagem regressiva.
- **Pasta Monitorada (`Watch Folder`) por Fonte**:
  - Configure uma pasta monitorada no menu `⋯` da Dock com verificação de estabilidade de tamanho (`~1,5 s`), importando vídeos e/ou imagens apenas após o fim da cópia/exportação sem nunca interromper a reprodução no ar, com badge clicável `WF:` no rodapé.
- **3 Templates Prontos de Browser Layer (`data/templates/`)**:
  - `lower-third.html`, `progress-bar.html` e `cue-countdown.html` selecionáveis em 1 clique em *Configurar Vídeo → Automação & Browser Layer* e nas *Propriedades da Fonte*, alimentados por eventos `streammedia:*` enriquecidos (`note`, `colorTag`, `colorHex`, `inProgram`, `nextTitle`).
- **OBS WebSocket 5.x Pro (30 comandos)**:
  - 8 novos comandos no vendor `stream_media`: `SetItemPlayed`, `ResetPlayed`, `SetItemColor`, `SetItemNote`, `ReorderItem`, `SetNextItem`, `SetItemSpeed` e `SetItemTransition`, além de `GetStreamMediaState` e `GetPlaylist` enriquecidos com `inProgram`, `inPreview`, `queuedNextItemId`, `itemType`, `played`, `colorTag`, `colorHex`, `note`, `speedPercent`, `transitionType`, `stillDurationMs` e `effectiveDurationMs`.
- **Painel Web Remoto Autocontido (`data/remote/index.html`)**:
  - Interface responsiva (celular, tablet ou 2º monitor) sem dependências externas/CDN, conectada nativamente ao `obs-websocket 5.x` com autenticação SHA-256 (inclusive em rede local HTTP), Tally ao vivo (`PGM`/`PRV`), transporte, rundown com blocos/cores e atalho **`Abrir Painel Remoto (Web)...`** no menu `⋯` da Dock.

---

## [1.2.5] — 2026-11-22

### Adicionado
- **Duração efetiva na lista & Rodapé do Rundown**: cada card da playlist exibe sua duração efetiva (`MM:SS`, descontando `Trim In/Out`), e o rodapé da Dock mostra **`Total: MM:SS · Restante: MM:SS`** (somando apenas os itens ainda não exibidos) — ambos com toggle em *Aparência da Dock*.
- **Miniaturas (Thumbnails) em background (`48×27 px`)**: geradas de forma assíncrona via APIs nativas do Windows Shell (sem dependência de DLLs do FFmpeg — compatível com OBS 30, 31, 32, 33+), ativas por padrão na densidade *Confortável* e ocultas automaticamente na densidade *Compacta* ou pelo toggle em *Aparência da Dock*.
- **Verificação assíncrona de arquivos (NAS / rede)**: existência em disco, duração e miniatura rodam em um worker dedicado em background com cache em memória (zero travamentos na UI thread mesmo com listas em pastas de rede) + opção **Reverificar arquivos** no menu `⋯`.
- **Estado "Já exibido" (`✓`)**: marcado automaticamente somente quando o vídeo toca no **Program** (nunca apenas na Prévia), com check discreto `✓`, título esmaecido, opção no clique direito e **Resetar vídeos exibidos** no menu `⋯`.
- **Ações em lote (Multi-seleção `Ctrl` / `Shift`)**: ao selecionar 2 ou mais vídeos, surge a barra contextual (`N selecionados · Editar em lote · Remover · Limpar seleção`) com modal de edição em lote (checkboxes individuais para Escala, Fim do vídeo, Crossfade, Cor, Anotação e Estado Exibido).
- **Cores Broadcast & Anotação curta por item**: 6 cores pré-definidas (Sem cor, Azul = Matéria, Roxo = Vinheta, Vermelho = Comercial, Verde = Ao Vivo/Link, Âmbar = Destaque) na borda esquerda do card + chip de anotação curta, editáveis via *Configurar Vídeo*, edição em lote ou clique direito.
- **Menu de Contexto completo (clique direito)**: nos cards (ícones + textos curtos: Prévia, Program, Cue, Mover topo/fim, Exibido, Cor, Abrir pasta, Relocalizar, Configurar, Remover) e na área vazia da lista (`+ Adicionar`, `Selecionar todos`, `Resetar exibidos`, `Reverificar arquivos`, `Limpar lista`).
- **Evolução da janela *Configurar Vídeo***: cabeçalho rico com miniatura `64×36` + duração + tamanho em MB, botões segmentados visuais (`FIT / COVER / STRETCH` e `Congelar / Limpar`), bolinhas clicáveis de cor, indicador `•` nas abas com ajustes ativos e rodapé simplificado apenas com **Restaurar padrões**, **Cancelar** e **Salvar** (removido *Salvar e tocar* para evitar disparos acidentais ao vivo).
- **Botão Play/Pause na linha da playlist**: clicar em `▶` no vídeo ativo alterna entre **Pausar (`⏸`)** e **Retomar (`▶`)** em vez de reiniciar do zero, com atualização do ícone em tempo real.

### Alterado / Corrigido
- **Volume principal centralizado no Audio Mixer do OBS**: removidos os controles redundantes de volume dos vídeos (slider `Vol` na Dock, tag `%` nos cards, *Configurar Vídeo*, *Edição em lote* e Propriedades da fonte) com ganho unitário (`100%`) enviado diretamente ao Audio Mixer nativo do OBS — mantendo o **Medidor VU na Dock** e o **volume local do fone no Monitor de Prévia (Cue)**.
- **Estabilidade dos botões da lista de vídeos**: corrigido loop infinito de re-enfileiramento no cache de miniaturas (quando um arquivo não possuía miniatura do Shell) e proteção contra destruição de widgets durante cliques, menus de contexto e modais de confirmação (*Remover* / *Relocalizar* / *Configurar*), preservando a posição do scroll e evitando roubo de foco de teclado (`Espaço`).

---

## [1.2.0] — 2026-11-21

### Adicionado
- **Audio Mixer nativo do OBS (`OBS_SOURCE_AUDIO`)**: a fonte `StreamMedia` agora aparece diretamente no Audio Mixer do OBS com fader, mudo, medidor VU nativo, filtros de áudio, faixas 1–6 e **Propriedades de Áudio Avançadas (Retorno / Monitoramento)** usando encaminhamento zero-copy via `obs_source_output_audio()`.
- **Migração automática de faixas de áudio (`sm_load`)**: fontes salvas em versões anteriores sem faixas atribuídas recebem automaticamente faixas 1–6 (`0x3F`), evitando o aviso *Unassigned*.
- **Modal de Configurações Globais em 4 abas** (`Geral`, `Aparência da Dock`, `Drag & Drop`, `Áudio`) com botão **Restaurar padrões**, acessível pelo botão `⚙` no cabeçalho da Dock.
- **Personalização completa da Dock**: toggles individuais para exibir/ocultar cada elemento (Player, `→ Program`, Volume, Overlay/Recarregar, VU, Contagem regressiva, Modos da lista, Busca rápida, Exportar/Importar, Numeração `01, 02...`, botão `PGM`, Metadados, Monitor de Prévia Cue), densidade configurável (**Confortável** / **Compacta**) e presets rápidos (**Completo** e **Compacto Ao Vivo**).
- **Evolução Visual *Broadcast Studio Moderno* na Dock**: Tally visual real no Player (`PGM` vermelho no Program, `PRV` verde/âmbar na Prévia), tipografia tabular monospace em tempos/contagem, sliders finos clicáveis, barra de ferramentas consolidada em 1 linha com menu `⋯`, cards de rundown com índice monospace `01, 02...`, chips coloridos (`TRIM`, `FADE`, `LOOP`, `OVL`, `END LIVE`), barra de progresso de `2px` no item ativo e destaque visual ao arrastar (Drag & Drop).
- **Monitor de Prévia (`PRV · CUE`) embutido na Dock**: pré-visualize outro vídeo da mesma playlist em GPU nativo (`obs_display_create`) enquanto um vídeo toca ao vivo no Program, com scrub, Play/Pause, escuta local opcional no fone (`🎧` com `mixers = 0`, zero risco de vazamento para a live), controle de volume global persistente e botão **`→ PGM (Take)`** (100% desligável nas Configurações Globais ou via flag CMake `SM_ENABLE_CUE_PREVIEW`).
- **Nova janela *Configurar Vídeo* em 3 abas**: *Vídeo & Reprodução*, *Corte (Trim) & Cue* (com **Mini-Preview GPU sob demanda**, **Marcar In**, **Marcar Out**, **Testar Corte**, escuta `🎧` e duração efetiva calculada) e *Automação & Browser Layer*, com cabeçalho de status do arquivo + **Abrir pasta**, presets rápidos de Crossfade (`0 / 300 / 500 / 1000 ms`), validação silenciosa inline e botão **Restaurar padrões**.
- **Clique direto nas barras de progresso e volume**: todos os sliders da Dock, Prévia e Configurar Vídeo agora saltam diretamente para o ponto clicado (além de suportar arrastar).
- **Contagem regressiva (`-MM:SS`)** no card *No Ar* respeitando `Trim Out`, com alertas visuais configuráveis (amarelo nos últimos `15s` e vermelho nos últimos `5s` por padrão).
- **Seletores de Cena e Fonte na Dock**: filtro exibindo apenas cenas com fontes `StreamMedia` (além de *Auto*), persistência da cena/fonte escolhida entre reinícios do OBS e estado vazio limpo com CTA (**+ Criar StreamMedia** e **+ Criar e adicionar vídeos...**).
- **Reordenação por Drag & Drop nas linhas da playlist**, **barra de busca/filtro rápido** e **atalhos de teclado na Dock** (`Delete`, `Enter`, `Espaço`, configuráveis).
- **Duplo clique em item da lista → Program** (configurável para Prévia).
- **Prevenção de vídeos duplicados** na lista (normalizando barras e maiúsculas/minúsculas) com aviso silencioso.
- **Modais silenciosos de confirmação** para ações destrutivas (**Limpar lista** e **Remover item**), sem som de alerta do Windows e com o botão **Confirmar** pré-selecionado para confirmação rápida com `Enter`.
- **Ciclo de vida Program vs. Prévia**: parada automática ao sair do Program ou da Prévia (`stop_on_scene_leave`, ativada por padrão) e bloqueio de loop infinito e automações de fim de vídeo enquanto estiver apenas em Prévia.
- **Áudio avançado**: Anti-pop fade configurável (`0..300 ms`) no encaminhamento de áudio e encaminhamento opcional de áudio da Browser Layer para o Audio Mixer do OBS (zero custo quando desligado).
- **Hotkeys `#1..#10` configuráveis** (tocar na Prévia ou enviar direto ao Program).
- **OBS WebSocket 5.x (22 comandos)**: adicionados `PlayItemToProgram` e `SendToProgram`.

### Corrigido
- **Persistência de posição/visibilidade da Dock**: registro movido para `obs_module_post_load()` antes do `restoreState()` do OBS, mantendo a Dock aberta e acoplada no mesmo local ao reiniciar o OBS.
- **VU Meter da Dock**: captura direta lock-free em escala dB (`-60 dB` a `0 dB`) com decaimento suave e atualização a cada `100 ms`.
- **Responsividade da Dock**: layout otimizado para larguras estreitas sem corte lateral de botões, combos ou títulos longos.
- **Suporte completo UTF-8 para nomes de arquivo no Windows**: vídeos com caracteres coreanos, japoneses, chineses, emojis ou acentos não geram mais falso positivo de *"Arquivo ausente"*.
- **Limpeza ao remover vídeo ativo ou limpar a lista**: para e limpa ambos os slots de vídeo e restaura a `Browser Layer` para a configuração base da fonte (sem contaminar a configuração salva ao reiniciar o OBS).

---

## [1.1.0] — 2026-04-01

### Adicionado
- **Double-buffering + Crossfade GPU**: dois slots privados `ffmpeg_source` com promoção sem quadros pretos e shader GPU inline `Fade` (`0..2000 ms`).
- **Trim In / Trim Out**: corte não-destrutivo por vídeo (`trim_in_ms`, `trim_out_ms`).
- **17 Hotkeys nativas do OBS** (`obs_hotkey_register_frontend`).
- **Exportar / Importar lista JSON** (Substituir ou Anexar).
- **Troca automática de cena ao terminar** (`target_scene_on_end`) com prioridade `Stop Stream > Switch Scene > Sequential Next`.
- **Cue Point por tempo restante** (`cue_remaining_ms`, `cue_show_overlay`) com eventos WebSocket e JavaScript (`streammedia:state`, `streammedia:time`, `streammedia:cue`).
- **Detecção de arquivos ausentes** (`⚠ Arquivo ausente`) com botão **Relocalizar...** e skip automático na reprodução sequencial.
- **Modo Estúdio (`Studio Mode`)**: botões `PGM` e `→ Program`, resolução pela cena de Prévia e proteção contra interrupção ao adicionar/editar itens.
- **UI compatível com tema `Yami`**: ícones vetoriais HiDPI (`QPainter`) e botões compactos sem clipping.
- **CI/CD & Assinatura Windows**: workflow GitHub Actions e script Authenticode condicional.

---

## [1.0.0] — 2026-03-01

### Adicionado
- Primeira versão estável do **StreamMedia Engine** (`stream_media`) para OBS Studio 31+ (C++20 / Qt6).
- Fonte composta com player de vídeo (`FIT` / `COVER` / `STRETCH`, `Congelar` / `Limpar`), camada HTML transparente (`Browser Layer`), automação segura de encerramento de transmissão (`Stop Stream`), Drag & Drop na pré-visualização e Dock Qt.
- Integração **OBS WebSocket 5.x** (vendor `stream_media`, 20 comandos iniciais) e 6 suítes de testes unitários standalone (`CTest`).
- Instalador Windows 64-bit (Inno Setup 6) com suporte a OBS padrão e OBS Portable.
