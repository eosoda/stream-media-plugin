# Changelog — StreamMedia Engine

Registro consolidado de todas as entregas e correções realizadas no projeto `stream-media-plugin`.

---

## [1.7.5] — Replay Confiável do Mesmo Vídeo Já Exibido (`✓`) & Fim do Flash Inicial de Overlay com Atraso

- **Replay do mesmo vídeo no PGM/Preview/Blocos (`src/video/video-engine.{h,cpp}`, `tests/video-tests/video-tests.cpp`)**: `sync_obs_slot_settings_locked()` agora cria um novo `ffmpeg_source` privado limpo (`sm_video_slot_needs_fresh_source()` + `release_retired_slot()` fora de `mutex_`) ao reabrir um slot já utilizado, evitando o coalescimento de `obs_source_update()` adiado no `libobs` que travava a reprodução apenas no overlay; o seek inicial (`trim_in_ms` / `pending_start_seek_ms_`) passou a ser aplicado em `on_obs_media_started()` / `commit_pending_slot_locked()` após a mídia abrir.
- **Fim do flash do overlay ao carregar o vídeo (`src/overlay/overlay-template.{h,cpp}`, `src/stream-media.cpp`, `tests/browser-tests/browser-tests.cpp`)**: novo helper `sm_template_decide_stage_overlay()` garante `browser.visible = false` desde o frame 0 quando há atraso (`delay_ms > 0`), modo *Manual* ou *Cue Point* (exibindo no carregamento apenas quando configurado como automático imediato `delay_ms == 0`), enquanto `show_template_overlay()` reativa `browser.visible = true` ao revelar após o atraso e `restore_active_item_overlay_if_pending()` avalia o estágio antes de aplicar a camada Browser.

---

## [1.7.4] — Repetição do Mesmo Vídeo, Reprodução de Itens Exibidos em Blocos, Início em `00:00` no Preload & Continuidade de Áudio

- **Reprodução confiável de vídeo repetido e blocos já exibidos (`src/video/video-engine.{h,cpp}`, `src/stream-media.cpp`)**: `sync_obs_slot_settings_locked(..., force_reopen)` para o slot e limpa `local_file` quando reutiliza o mesmo caminho no `ffmpeg_source`, eliminando o salto de vídeos repetidos ou marcados como `played = true` (`✓`); `apply_settings(..., force_restart)` unificou o arranque em `apply_item_runtime_config()`.
- **Preload sem avanço fantasma (`src/video/video-engine.cpp`)**: `preload_next()` e `on_obs_media_started()` mantêm o slot pré-carregado parado (`obs_source_media_stop`) no `00:00`, enquanto `on_obs_media_ended()` e `Trim In / Trim Out` no `tick()` ficam bloqueados até `pending_slot_` concluir a troca.
- **Áudio instantâneo na troca entre vídeos (`src/audio/audio-mixer.{h,cpp}`)**: novo `compute_output_timestamp()` ancorado em `os_gettime_ns()` garante timestamps contínuos por bloco na troca de slots e no Browser Layer, com novos testes de regressão em `sm-video-tests` e `sm-composition-tests`.

---

## [1.7.3] — Encerramento Multistream (Aitum/OBS), Fix de Crash, Botões Colapsáveis & Tradução Completa `en-US`

- **Encerramento Automático de Transmissão Multistream (`src/automation/stream-automation.{h,cpp}`, `src/settings/settings.{h,cpp}`, `src/ui/{dialogs,dock-widget}.cpp`)**:
  - Novo gatilho **Encerrar transmissão ao fim da lista (último vídeo reproduzível)** no Perfil da Fonte e botão rápido na Dock `SM Media` (com aviso se *Loop da lista* estiver ativo), somando-se aos gatilhos por vídeo e por bloco (prioridade `Stop Stream > Switch Scene > Sequential Next`, sem afetar gravações locais).
  - Compatibilidade nativa com **Aitum Multistream**, **Aitum Vertical**, **obs-multi-rtmp** e demais saídas `OBS_OUTPUT_SERVICE` mesmo com a transmissão padrão do OBS desligada; seletor global e por gatilho **Qual transmissão encerrar** (*Todas*, *OBS padrão*, *Multistream* ou *Saídas específicas*), toast de confirmação e testes unitários (`sm-automation-tests`, `sm-websocket-tests`).
  - WebSocket 5.x atualizado para **57 comandos** (`GetStreamOutputs`, `SetStopStreamOnPlaylistEnd` e evento `AutomationTriggered` enriquecido).
- **Estabilidade & UI (`src/plugin-main.cpp`, `src/ui/theme.{h,cpp}`, `src/overlay/overlay-template.{h,cpp}`, `src/ui/*.cpp`, `data/locale/*.ini`)**:
  - Guarda de ciclo de vida do frontend (`sm_automation_set_frontend_ready`) eliminando crash `0xC0000005` na inicialização do OBS sem plugins Multistream instalados.
  - Helpers `configure_collapsible_section_btn` + `scroll_reveal_expanded_section` padronizando botões colapsáveis no tema `Yami` com auto-scroll ao expandir.
  - Localização dinâmica dos 5 templates embutidos (`sm_template_localize_builtin`) e placeholders em `en-US` / `pt-BR` (`926` chaves em paridade) e input hexadecimal de Cor de Destaque compactado para `150 px`.

---

## [1.7.2] — Atraso Programável do Overlay no Program (`1,0 s`), Preview Composto Vídeo + Overlay & Layout de Diálogos

- Herança configurável Fonte → Vídeo para atraso automático do overlay ao entrar no **Program** (`1,0 s` padrão, ajustável `0..60 s`) mantendo Preview visível para conferência.
- Preview simultâneo Vídeo + Overlay em GPU no mini-player `PRV · CUE` (com toggle `GC`) e no Trim Preview.
- Correções de layout com `QScrollArea` em *Editar Overlay* e *Gerenciador de Templates de Overlay (GC)* (`QPlainTextEdit`, `setWordWrap(true)`, `setCursorPosition(0)`).

---

## [1.7.1] — Template Studio Canvas-First, Overlays Globais (DSK), Dock `SM Overlays` & Prevenção Global de Cortes (`Yami`)

- **Template Studio Canvas-First (`data/studio/index.html`)**:
  - Redesign estilo Figma/Linear focado no palco `1920 × 1080`: Topbar em 1 linha (`44 px`), painéis laterais recolhíveis e redimensionáveis (`Tab` para Modo Foco 100% Canvas), Inspetor em 3 abas (`Design | Animação | Dados`) com grade de **Âncora 9 pontos** e barras de *Stagger*, e Simulador em gaveta recolhível (`36 px` mini-barra padrão com chips de visibilidade rápida).
  - **Edição direta no Canvas & Pan/Zoom livres**: `Ctrl+Scroll`, `Espaço + Arrastar` / botão do meio, HUD flutuante na base, botão `+ Inserir`, seleção de slots e elementos internos, drag/resize a 60 FPS sem recarregar `srcdoc`, snap slot-com-slot, **duplo clique para edição inline de texto**, barra flutuante contextual, menu de clique direito e atalhos (`Setas`, `Ctrl+D`, `Del`, `Esc`).
- **Overlays Globais / DSK sem Fontes em Cenas (`src/overlay/overlay-source.{h,cpp}`, `src/plugin-main.cpp`)**:
  - Modo padrão **Global (Todas as cenas)** ao criar novo overlay (`sm_overlay_create_global`): renderizado via cena privada (`__sm_global_dsk__`) em canal de saída livre (`63..7`), mantendo as cenas e o Mixer do OBS limpos e suportando múltiplas camadas simultâneas com áudio opcional e Z-order sincronizado à Dock.
  - Salvo automaticamente **por Coleção de Cenas** (`obs_frontend_add_save_callback`), com regra opcional de **Cenas excluídas (ocultar automaticamente)** em *Edit Overlay* e badges `GLOBAL` / `PAUSADO` na Dock e no Painel Web Remoto (`data/remote/index.html`), mantendo 100% de compatibilidade com WebSocket 5.x e Template Studio Live Preview.
- **Dock `SM Overlays` (`src/ui/overlay-dock-widget.{h,cpp}`, `src/overlay/overlay-source.{h,cpp}`)**:
  - Organização para múltiplos overlays independentes: cards recolhíveis (`overlay_dock_collapsed`), fixação de favoritos no topo (`overlay_dock_pinned`), ordem personalizada (`overlay_dock_order`), busca instantânea, filtros **`Todos | Global | Cena | No Ar (N)`** e banner de emergência **`Ocultar Todos`**.
  - Fluxo rápido de operação e edição: botão **`+`** por slot (via `sm_open_template_entry_editor_dialog`), menu de contexto nos chips (*Exibir/Ocultar*, *Editar*, *Duplicar*, *Remover*), menu **`⋯`** no card (*Renomear*, *Fixar*, *Subir/Descer*, *Recarregar HTML*, *Abrir no Studio*, *Remover da cena*) e diálogo guiado **`+ Novo Overlay`** com lista de templates e nome curto sugerido.
  - Layout responsivo com `sm_flow_layout_t` (`src/ui/theme.{h,cpp}`) para chips de entradas e widgets ao vivo de placar/cronômetro.
- **Nomenclatura Compacta & Idiomas (`pt-BR.ini` / `en-US.ini`)**:
  - Abas das docks definidas como **`SM Overlays`** (`SM_OVERLAY_DOCK_TITLE`) e **`SM Media`** (`SM_DOCK_TITLE`), e novas instâncias de overlay nomeadas como **`SM Overlay`** (`SM_OVERLAY_DEFAULT_INSTANCE_NAME`), mantendo todos os IDs internos do OBS preservados.
  - Chave ausente `OverlayTemplateLabel` adicionada com 100% de paridade (`Check-LocaleParity.ps1`).
- **Prevenção Global de Cortes de Texto (`Yami`)**:
  - Novos helpers `make_compact_text_btn_style`, `fit_text_button_width` e `configure_compact_text_btn` em `src/ui/theme.{h,cpp}` (com `margin: 0px;` explícito + largura mínima calculada via `QFontMetrics`) aplicados nas duas Docks, `Edit Overlay`, Gerenciador de Templates, Editar Pares, Editor de Vídeo, Edição em Lote, Perfil da Fonte e Configurações Globais.
  - Corrigido warning `-Werror=unused-but-set-variable` em `prev_scale` (`src/video/video-engine.cpp`) para compilações standalone.

---

## [1.7.0] — Áudio Broadcast (LUFS Híbrido + Fade-Out), Template Studio v2 (Broadcast Pro) & Overlays Interativos

- **Áudio Broadcast Configurável (Global + Por Vídeo)**:
  - Novo motor ITU-R BS.1770-4 (`src/audio/audio-loudness.{h,cpp}`) com medição offline via Windows Media Foundation (`IMFSourceReader`), persistência no cache em disco v3 (`lufs_x100`) e nivelador lock-free em tempo real para formatos não suportados offline (`.mkv`, `.webm`, `.flv`).
  - Ajuste manual de ganho (`-24..+12 dB`), normalização LUFS (`-23..-14 LUFS`) com cap de ganho máximo (`0..+18 dB`) e herança em 2 níveis (aba *Áudio Broadcast* em Configurações Globais + controles no Editor de Vídeo e badges na Dock).
  - Fade-out suave configurável (`0..2000 ms`) no comando manual **Stop** (com corte instantâneo no 2º clique) e rampa automática na aproximação do **Trim Out**, além de separação de ganho ativo vs fading durante crossfades em `sm_audio_mixer_t`.
- **Template Studio v2 — Broadcast Pro (`data/studio/index.html`)**:
  - **Stagger em cascata** por elemento (`staggerMs`) e saída reversa/simultânea (`exitStaggerMode`) compilados para variáveis CSS `--sm-delay-in` / `--sm-delay-out`.
  - **Brand Kit Offline**: paletas reutilizáveis (`localStorage` + JSON import/export), logos embutidos Data URI com inserção em 1 clique no slot e upload de fontes `.woff2/.ttf/.otf` convertidas em `@font-face` Base64 dentro do próprio `.html`.
  - **Live Preview no OBS**: envio não-destrutivo do template em edição direto para uma fonte `StreamMedia` ou `StreamMedia Overlay` sem gravar no arquivo definitivo (com opção de auto-sync).
  - Novo preset **Placar + Cronômetro Ao Vivo** e suporte visual/simulador aos subcampos `"counter"` e `"timer"`.
- **Overlays Interativos, Web Remote & WebSocket 5.x (`55` comandos)**:
  - Subcampos `"counter"` e `"timer"` (`base_sec|running|direction|started_epoch_ms`) no template nativo `corner-bug-scoreboard.html`, com botões ao vivo `+1/-1` e `▶/⏸/↺` (`250 ms`) na `Overlay Dock` e na nova aba **Overlays & Placar** do Painel Web Remoto (`data/remote/index.html`).
  - 10 novos comandos WebSocket (`ListOverlaySources`, `GetOverlaySourceState`, `ActivateOverlayEntry`, `ClearOverlaySource`, `UpsertOverlayEntry`, `DeleteOverlayEntry`, `AdjustOverlayCounter`, `ControlOverlayTimer`, `PreviewOverlayTemplate`, `ClearOverlayPreview`) e novo evento `OverlaySourcesChanged`.

- **Abas da Dock — Criação Rápida, Botões Maiores e Ergonomia Broadcast (`src/ui/dock-widget.cpp`, `src/settings/settings.cpp`)**:
  - Barra de abas sempre visível nos modos **Automático** e **Abas** (`Auto` + pílula `+ Nova Aba`), botões ampliados para `32 px` (`36 px` scroll, `28×28 px` topo) com setas `‹ ›` automáticas no overflow.
  - Fluxo híbrido no `+` (`Nova Aba de Playlist (nesta fonte)...`, fixar fonte atual, fixar todas ou criar fonte), além de fechar no `×`/botão do meio, duplo clique para renomear, reordenar por drag-and-drop (`sm_dock_tabs_reorder`), faixa de cor e contador de itens `(N)`.
- **StreamMedia Overlay, Overlay Dock & Instalador**:
  - Fonte `StreamMedia Overlay` dedicada exclusivamente a Templates de Overlay (removidas opções redundantes de HTML/Browser Source); cabeçalho da Dock `StreamMedia Overlays` reorganizado em 2 linhas sem corte de texto; e checkbox opcional *"Abrir o OBS Studio"* (desmarcado por padrão) na tela final do instalador.

---

## [1.6.0] — StreamMedia Template Studio (Web), WebSocket Global de Templates & Correção de Monitoramento de Áudio

- **Template Studio (Web — `data/studio/index.html`)**:
  - Editor web offline-first híbrido: Canvas Visual `1920 × 1080` com arraste/redimensionamento/Safe Area/snap, 6 Presets Broadcast, Editor de Manifesto, Variáveis CSS (`:root`), Editor de Código HTML/CSS/JS, logos em Data URI, Simulador completo (`template`/`state`/`time`/`cue`) e Validador de Contrato.
  - Edição de templates existentes com proteção de nativos (clone automático preservando chaves de slots) e conversão de HTMLs externos para Preset Visual.
- **WebSocket 5.x Global & Hot-Reload (`45` comandos)**:
  - Novos comandos `GetOverlayTemplateSource`, `SaveOverlayTemplate`, `DuplicateOverlayTemplate` e `DeleteOverlayTemplate`, `GetOverlayTemplates` global, evento `OverlayTemplatesChanged`, store sandboxed (`sm_template_save_custom_html`) e hot-reload automático nas fontes ativas.
- **Atalhos & Áudio**:
  - Abertura direta pela Dock principal, `Overlay Dock`, Gerenciador de Templates e Web Remote.
  - Preservação do monitoramento nativo de áudio (`obs_source_get_monitoring_type`) ao enviar ou alternar vídeos no Program.

---

## [1.5.0] — StreamMedia Overlay, 4 Novos Templates, Audio Mixer Lock-Free & Padronização High-DPI

- **Overlays & Templates**:
  - Nova fonte OBS independente `StreamMedia Overlay` (`stream_media_overlay`) + Dock dedicada `StreamMedia Overlays` (`stream_media_overlay_dock`).
  - 4 novos templates nativos (`breaking-news-ticker.html`, `corner-bug-scoreboard.html`, `speaker-credit.html`, `agenda-rundown-card.html`), importação/exportação CSV e validação defensiva de cores.
- **Áudio Lock-Free**:
  - Novo `sm_audio_mixer_t` + `sm_lockfree_audio_ring_t` (SPSC planar float) com crossfade ponderado de áudio, soma de Browser Layer, soft-clipping suave (`> 0.95f`) e guarda de timestamp monotônico.
- **Operação, Hotkeys, Web Remote & Performance**:
  - 8 novos OBS Hotkeys de GC/Overlay, replay burst de 3 estágios (`250/800/1500 ms`), Web Remote com Volume / Stop Stream / Reload Overlay, Pre-Flight & Backtiming no rodapé, poll leve de 10 Hz (`sm_playback_poll_t`), ocorrências em $O(N)$ e reconexão automática de Watch Folder.
- **UI & High-DPI**:
  - Padronização completa de botões (`min-height: 0px`), ícones vetoriais `3×` DPR, swatches de cor no padrão do dropdown, split buttons unificados, diálogos sem corte em 125%–150% DPI, miniaturas FIT sem recorte e card expandido priorizando GC.

---

## [1.4.8] — OBS 33+ Nativo, Pré-carregamento, GC Remoto em Tempo Real & Pacote Portátil

- **OBS Studio 33+ & Distribuição**:
  - Layout plano oficial OBS 33+ (`stream-media-plugin.dll` ao lado de `data\`) sem aviso *Legacy* no Plugin Manager, com detecção automática de versão no Inno Setup (`obs64.exe >= 33` vs `< 33`), limpeza automática de `bin\64bit\` e novo artefato `.zip` portátil.
- **Segurança na Dock**:
  - Remoção do duplo clique para dar play no PGM nos cards da playlist (`mouseDoubleClickEvent` encaminhado para clique simples de expandir/recolher) e remoção da opção obsoleta em Configurações Globais.
- **Pré-carregamento Antecipado (`NEXT`)**:
  - `sm_video_engine_t::preload_next()` pré-carrega o próximo item da fila no slot inativo pausado em `trim_in_ms` ~5 s antes do fim efetivo do vídeo atual (ativado por padrão via `preload_next_video`).
- **Painel Web Remoto em Tempo Real & Edição Rápida de GC**:
  - Resolução WebSocket unificada por `instance_uuid`, `obs_uuid` (`obs_source_get_uuid`) e `sourceName`, novo comando `ListInstances` e push instantâneo `PlaylistChanged`.
  - Novos comandos `UpsertTemplateEntry` e `DeleteTemplateEntry` (41 comandos WebSocket) + modal responsivo no Painel Remoto para criar/editar/excluir registros de GC ao vivo.
- **Pacote Portátil (*Collect Files*)**:
  - `sm_playlist_export_portable_package()` gera pasta com `playlist.json` (caminhos relativos), `media/` e `templates/`; `sm_playlist_import_from_file()` resolve caminhos relativos e registra templates customizados automaticamente.

---

## [1.4.7] — Otimização de Dock & Overlay: Preview Dinâmico, Toolbar de Vínculos, Redesign de Overlay & PGM da Posição Atual

- **Controle Dinâmico de Preview e Overlay na Dock**:
  - Ocultação inteligente do botão `👁 Preview` em itens no ar (evitando disparo redundante ou confusão operacional).
  - Botão dinâmico `Ocultar overlay` ⇄ `Mostrar overlay` no card de mídias com overlay ativo, sincronizado com o estado visual do GC.
  - Split button unificado `[ OVL | ▾ ]` no Player Card: clique principal aciona alternância inteligente do overlay com animação, e seta `▾` abre menu rápido de seleção com opção "— Nenhum —".
  - Remoção dos botões redundantes `GC` e `Ocultar tudo` do card expandido.
- **Ferramentas de Vínculo de Dados de Overlay**:
  - Toolbar de vinculação: `[🔗 Vincular por ordem]` (1º ⇄ 1º, 2º ⇄ 2º, etc.), `[⇄ Editar pares…]` (modal com seletores em tabela), `[✖ Limpar vínculos]` e `[ ] Vincular automaticamente ao criar`.
  - Persistência global do modo de auto-vinculação (`sm_global_config_t::overlay_auto_link_on_create`).
- **Redesign da Aba "Overlay & GC" na Janela de Mídia**:
  - Dados no topo: slots e registros de GC posicionados imediatamente na parte superior da janela para edição direta.
  - Painel CTA dinâmico com orientações quando nenhum template estiver selecionado (`Escolher template`, `Importar / Gerenciar`, `Usar Browser Source`).
  - Template nativo não ativado por padrão; início limpo com "— Nenhum —" para novas fontes e itens.
  - Configurações avançadas organizadas em grupo retrátil colapsável.
- **Cue Preview Monitor: "PGM ⏵ daqui"**:
  - Novo botão de transição no monitor de pré-escuta que comuta o vídeo diretamente para o Programa continuando da posição atual do preview.
- **Enxugamento dos Menus de Contexto**:
  - Menus de linha, cabeçalho de bloco e menu de overflow `⋯` simplificados e agrupados em submenus temáticos objetivos.

---

## [1.4.6] — Templates de Overlay (GC), Lower Thirds Dinâmicos & Vínculos Opcionais

- **Sistema de Templates de Overlay & Herança Fonte → Mídia**:
  - Dois modos de overlay (**Template de Overlay** como padrão e **Browser Source**), configuráveis por fonte em `[⚙ Fonte] → Overlay & GC` / menu rápido **`GC ▾`** no Player Card, e sobrescritos por mídia (`Herdar`, `Template específico`, `Browser Source`, `Desativar`), com migração automática de overlays legados.
  - Novo módulo `src/overlay/overlay-template.{h,cpp}` com parser JSON nativo de `<script type="application/json" id="sm-template-manifest">`, suporte a múltiplos slots dinâmicos, subcampos compostos, múltiplos registros por slot, links bidirecionais opcionais e serialização em `settings.{h,cpp}`.
- **Operação ao Vivo na Dock & Modais (`src/ui/overlay-template-dialogs.{h,cpp}`, `rundown-rows.cpp`)**:
  - Card expandido da playlist com botões inline por slot (`sm_flow_layout_t`), troca ao vivo sem reload para o item no ar, pré-armamento seguro para itens fora do ar, clique no ativo para ocultar, toggle **`🔗 Links`**, **`Ocultar tudo`**, chip **`GC N`**, botão dedicado **`GC`** e **`Copiar GC` / `Colar GC`** no menu de contexto.
  - Nova aba **`Overlay & GC`** em `sm_playlist_item_dialog_t` (mantendo `◀ Anterior / Próximo ▶`) e **Gerenciador de Templates de Overlay** (`sm_overlay_templates_dialog_t`) para importar/cadastrar/recarregar/testar templates `.html` locais.
- **Template Base, Agent Harness Spec & Runtime**:
  - Template de referência offline `data/templates/news-gc-lower-third.html` e especificação técnica [`docs/overlay-templates.md`](overlay-templates.md).
  - Evento JS `streammedia:template` em `sm_browser_layer_t` + replay pós-carregamento (`250 ms` / `800 ms`), `auto_hide_sec`, disparo em Cue e `hide_on_stop`.
- **WebSocket 5.x (38 comandos) & Painel Web Remoto**:
  - Novos comandos `GetOverlayTemplates`, `GetItemTemplateState`, `ActivateTemplateEntry`, `SetTemplateLinksEnabled`, `ClearTemplateOverlay` e evento `TemplateStateChanged`; controles completos de GC ao vivo e por item em `data/remote/index.html`.

---

## [1.4.5] — Evolução UI/UX, Janelas Unificadas, Teclado & Paridade Web (`v1.4.1` → `v1.4.5`)

- **Correções da Auditoria & Segurança Operacional (`v1.4.5`)**:
  - Remoção segura de blocos (`confirm_and_remove_block_by_id`): ao tentar remover um cabeçalho com vídeos filhos, solicita escolha entre **remover apenas o separador** ou **remover o bloco inteiro com seus N vídeos**, evitando fusões silenciosas.
  - Filtro de `SM_ITEM_HEADER` na seleção por intervalo (`Shift+Clique`) e em `Ctrl+A`, impedindo exclusão acidental de blocos durante edição/remoção em lote.
  - Helper `recompute_active_block_locked()` recalculando `active_block_id_` automaticamente após reordenação, movimentação entre blocos, inserção ou remoção de itens/cabeçalhos.
- **Produtividade por Teclado & Movimentação entre Blocos (`v1.4.5`)**:
  - Navegação na Dock via `↑` / `↓`, seleção múltipla com `Shift+↑/↓`, reordenação rápida com `Alt+↑/↓`, `Ctrl+A` (selecionar todos os vídeos), `Ctrl+E` (configurar item selecionado), `F2` (renomear ocorrência) e `Delete`.
  - Helper `sm_playlist_move_items_to_block()` / `sm_target_move_items_to_block()` e submenu de contexto **`Mover para o bloco ▸`** (para item único ou seleção em lote, incluindo *Fora de blocos* e *+ Novo bloco...*).
  - Ações por bloco no menu do cabeçalho: **`Selecionar todos os itens deste bloco`** e **`Resetar exibidos deste bloco`** (`sm_target_reset_block_played_items`).
- **Paridade WebSocket & Painel Web Remoto (`v1.4.5`)**:
  - `GetStreamMediaState` passa a incluir `activeBlockId`, `resolvedNextItemId` e `resolvedNextTitle` via helper compartilhado `resolve_next_item_locked()`.
  - `data/remote/index.html` exibe próximo item automático (`NEXT`), contador restante do bloco ativo (`Bloco: -MM:SS`) e progresso/duração nos cabeçalhos (`2/5 · 01:45`).
- **Broadcast UI/UX Pro Evolution (`v1.4.4`)**:
  - Movimentação atômica de blocos inteiros (`sm_playlist_move_block`), drop externo direcionado ao bloco sob o cursor (`resolve_drop_target_block_id`), contador `2/5 · 01:45` e botão `+` no cabeçalho do bloco.
  - Timer clicável/responsivo no Player Card (`sm_clickable_label_t`, contração automática `< 290 px`), `Bloco: -MM:SS` na barra *Up Next*, rolagem horizontal na barra de abas (`sm_tab_scroll_area_t`) + `ensureWidgetVisible`, atalho 1-clique de Modo/Pin (`📌`), auto-scroll inteligente para o item ativo, botão `✎` de renomear no card, navegação **`◀ Anterior` / `Próximo ▶`** in-place em `sm_playlist_item_dialog_t` e botão **`Abrir HTML`**.
- **Redesign Completo das Janelas & Estabilidade da Engine (`v1.4.1`–`v1.4.3`)**:
  - Janela unificada **Configurações da Fonte (`[⚙ Fonte]`)** em 4 abas (absorvendo Watch Folder e Browser Layer Base + aplicação de padrões aos itens existentes em 1 clique).
  - Janela **Configurar Vídeo / Mídia** com cabeçalho identidade persistente (`88×50`, live poll de probe, *Color Pills*, nota e atalhos de arquivo) e 3 abas em `QGroupBox`; botões **`⇥ In` / `⇥ Cue` / `⇥ Out - 3s`** no Preview de Corte; edição interativa de Templates de Bloco; layout **Dock Compact Pro**; blindagem contra reentrância de mutex (`std::recursive_mutex` + `std::atomic<bool>`); Watch Folder multi-fonte em segundo plano; e transição `PGM` / `→ Program` resiliente via `source_uuid`.

---

## [1.4.0] — Multi-Fonte, Modo Abas, Blocos Executáveis, Ocorrências & Templates

- **Modelo Híbrido Multi-Fonte & 3 Modos da Dock**:
  - `sm_dock_mode_t` (`SM_DOCK_MODE_AUTO`, `SM_DOCK_MODE_FIXED`, `SM_DOCK_MODE_TABS`) com migração automática de configurações legadas (`dock_scene_name`).
  - Barra de abas compacta no topo da Dock com Mini-Tally em tempo real (`sm_query_source_tally`), aba `Auto` opcional, abas fixadas por Fonte ou por Bloco (`block_id`), criação de fontes nomeadas em qualquer cena (`sm_create_named_source_in_scene`), fallback resiliente por `source_uuid` e cartão de reconexão graciosa para abas desconectadas.
- **Blocos Executáveis / Múltiplos Intervalos (`SM_ITEM_HEADER`)**:
  - Botões `▶`, `PGM` e `⚙` nos cabeçalhos de bloco, barreira de isolamento (`isolate_blocks = true`), duração restante do bloco no rodapé e 7 ações finais configuráveis (`sm_block_end_action_t` + `sm_automation_decide_block_end` com trava anti-loop `block_replaying_opener_once_` e proteção total de `Stop Stream`).
- **Ocorrências Independentes, Repetição Intencional & Templates**:
  - Política de duplicatas por fonte (`SM_DUP_ASK` / `SM_DUP_BLOCK` / `SM_DUP_ALLOW`), diálogo de confirmação para item único e lote, chip `#1`/`#2`, renomear ocorrência (`F2`), duplicar ocorrência, submenu `Reutilizar mídia desta fonte` e `sm_block_template_t` global com instanciação em 1 clique.
- **Perfil Independente por Fonte (`[⚙ Fonte]`) & Política ao Sair da Cena**:
  - Modal `sm_source_profile_dialog_t` com presets (*Matérias*, *Intervalos*, *Personalizado*), `sm_scene_leave_action_t` (`INHERIT_GLOBAL`, `STOP`, `PAUSE`, `CONTINUE`) honrado em `sm_video_engine_t`, e padrões para novos itens.
- **WebSocket 5.x (33 comandos) & Painel Web Remoto**:
  - Comandos `PlayBlock`, `PlayBlockToProgram` e `DuplicateItem`, campos de bloco no `GetPlaylist` e botões `▶`/`PGM` nos cabeçalhos de bloco em `data/remote/index.html`.

---

## [1.3.0] — Broadcast Playout Pro (3 Fases)

- **Fase 1 — Dock Pro, Playout Core & Performance**:
  - `sm_elided_label_t`, ações da linha no hover (`show_row_actions_on_hover`), tooltip rico e reconciliação incremental in-place dos cards (`last_structure_key_`).
  - Separadores/Blocos recolhíveis (`SM_ITEM_HEADER`) com soma de duração do bloco (`sm_playlist_compute_block_duration_ms`).
  - Fila manual *Play Next* (`queued_next_item_id`) com prioridade `Stop Stream > Switch Scene > Play Next > Sequential Next`, chip `NEXT` e barra `A seguir:` no Player.
  - Timeline visual de `[Trim In, Trim Out]` e marcador de `Cue Point` nos sliders da Dock e do Cue/Trim Preview.
  - Filtros rápidos na linha da busca (`Pendentes` + filtro por cor), auto-ocultar inteligente de `Overlay / Reload`, `(Voltar para cena anterior)` (`SM_TARGET_SCENE_PREVIOUS`), Relocalização inteligente em lote (`sm_playlist_resolve_relocate_siblings`) e cache persistente em disco (`thumb_cache/`, máx. 500 itens).
- **Fase 2 — Imagens/Cartelas, Transições GPU, Velocidade & Watch Folder**:
  - Slots privados `image_source` paralelos aos `ffmpeg_source` para cartelas `.png`/`.jpg`/`.webp`/`.bmp` (duração fixa ou manual `0 ms` / `∞`), preservando arraste de imagens no Preview do OBS nativo.
  - 4 techniques GPU em `compositor.cpp`: `Fade` (Crossfade), `DipToBlack`, `SlideLeft` e `WipeLeft`.
  - Velocidade de reprodução (`50%–200%`) em *Configurar Vídeo* e *Editar em lote*, refletida na duração efetiva e contagem regressiva.
  - Watch Folder seguro por fonte (`src/media/watch-folder.{h,cpp}`) com máquina de estabilidade de `1500 ms` e badge `WF:` clicável na Dock.
- **Fase 3 — Templates de Browser Layer, WebSocket 5.x Pro & Painel Web Remoto**:
  - 3 templates HTML/CSS/JS prontos em `data/templates/` (`lower-third.html`, `progress-bar.html`, `cue-countdown.html`) com seletor 1-clique e eventos `streammedia:*` enriquecidos (`note`, `colorTag`, `colorHex`, `inProgram`, `nextTitle`).
  - API `obs-websocket 5.x` expandida para **30 comandos** (`SetItemPlayed`, `ResetPlayed`, `SetItemColor`, `SetItemNote`, `ReorderItem`, `SetNextItem`, `SetItemSpeed`, `SetItemTransition`) + estados enriquecidos.
  - Painel Web Remoto autocontido em `data/remote/index.html` (zero CDN, autenticação SHA-256 com fallback puro JS para LAN HTTP) acessível em 1 clique pelo menu `⋯` da Dock.

---

## [1.2.5] — Broadcast Rundown Pro

- **Duração efetiva & Rodapé do Rundown**: exibição da duração efetiva (`MM:SS`, descontando `Trim In/Out`) em cada card da lista e rodapé `Total · Restante` (somando itens ainda não exibidos) na Dock.
- **Miniaturas (`48×27 px`) & Verificação assíncrona de arquivos (NAS)**: worker dedicado em background (`src/media/media-probe-cache`) usando APIs nativas do Windows Shell (`IPropertyStore` + `IShellItemImageFactory`, zero acoplamento com DLLs do FFmpeg — compatível com OBS 30, 31, 32, 33+), sem bloquear a UI thread, com cache em memória e opção **Reverificar arquivos** no menu `⋯`.
- **Estado "Já exibido" (`✓`)**: marcado automaticamente apenas ao tocar no **Program** (nunca apenas na Prévia), com check discreto, clique direito para marcar/desmarcar e **Resetar vídeos exibidos** no menu `⋯`.
- **Ações em lote (Multi-seleção `Ctrl` / `Shift`)**: barra contextual (`N selecionados · Editar em lote · Remover · ✕`) e modal compacto `sm_batch_edit_dialog_t` com checkboxes individuais por propriedade.
- **Cores Broadcast & Anotação curta**: 6 cores pré-definidas na borda esquerda do card + tag de anotação curta editáveis via *Configurar Vídeo*, edição em lote e clique direito.
- **Menu de Contexto completo**: clique direito com ícones vetoriais nas linhas (Prévia, Program, Cue, Mover topo/fim, Exibido, Cor, Abrir pasta, Relocalizar, Configurar, Remover) e na área vazia (`+ Adicionar`, `Selecionar todos`, `Resetar exibidos`, `Reverificar arquivos`, `Limpar lista`).
- **Janela *Configurar Vídeo* aprimorada**: cabeçalho rico (`64×36` + duração + MB), botões segmentados para Escala/Fim, bolinhas clicáveis de cor, indicador `•` nas abas ativas e rodapé seguro apenas com **Restaurar padrões**, **Cancelar** e **Salvar** (sem *Salvar e tocar*).
- **Botão Play/Pause na linha da lista**: alterna entre **Pausar (`⏸`)** e **Retomar (`▶`)** no vídeo ativo (em vez de reiniciar do zero) com atualização do ícone em tempo real.
- **Volume principal centralizado no Audio Mixer do OBS**: removidos os controles redundantes de volume dos vídeos (Dock, card, *Configurar Vídeo*, *Edição em lote* e Propriedades da fonte) com ganho unitário (`100%`) no Audio Mixer nativo do OBS — mantendo **VU Meter na Dock** e **volume local do fone no Monitor de Prévia (Cue)**.
- **Estabilidade de cliques na lista**: corrigido loop infinito de re-probe para vídeos sem miniatura do Shell, eliminados dangling references em modais/menus de contexto (`modal_depth_` + passagem por valor + refresh assíncrono coalescido) e preservada a posição do scroll e o foco de atalhos de teclado.
- **100% configurável**: novos toggles em *Configurações Globais → Aparência da Dock* (organizados em grid de 2 colunas).

---

## [1.2.0] — Audio Mixer Nativo, Dock Personalizável & Ciclo de Vida Broadcast

### Áudio Nativo no Audio Mixer do OBS (`OBS_SOURCE_AUDIO`)
- **Presença nativa no Audio Mixer**: migração de `OBS_SOURCE_COMPOSITE` para `OBS_SOURCE_AUDIO` com encaminhamento zero-copy via `obs_source_output_audio()`, liberando fader, mudo, VU nativo, filtros de áudio, faixas 1–6 e **Propriedades de Áudio Avançadas (Retorno / Monitoramento)** direto no OBS.
- **Migração automática de faixas (`sm_load`)**: fontes existentes salvas em versões anteriores recebem automaticamente faixas 1–6 (`0x3F`) evitando o aviso *Unassigned*.
- **Anti-pop fade configurável (`0..300 ms`)** no encaminhamento de áudio + **encaminhamento de áudio da Browser Layer** (zero custo quando desligado).
- **VU Meter da Dock em escala dB (`-60 dB` a `0 dB`)** com captura lock-free e decaimento suave.

### Dock Personalizável, Produtividade & Responsividade
- **Modal de Configurações Globais com 4 abas** (`Geral`, `Aparência da Dock`, `Drag & Drop`, `Áudio`) e botão **Restaurar padrões**, removendo a seção fixa de Drag & Drop do rodapé da Dock.
- **Customização completa da Dock**: 11 toggles individuais para exibir/ocultar qualquer bloco da Dock + presets rápidos (**Completo** / **Compacto Ao Vivo**).
- **Seletores de Cena e Fonte**: filtro listando apenas cenas com fontes `StreamMedia` (além de *Auto*), persistência da cena/fonte escolhida entre reinícios do OBS e estado vazio limpo com CTA (**+ Criar StreamMedia** e **+ Criar e adicionar vídeos...**).
- **Persistência da posição da Dock**: registro movido para `obs_module_post_load()` antes do `restoreState()` do OBS.
- **Duplo clique na lista → Program** (configurável para Prévia), **reordenação por Drag & Drop** nas linhas da playlist, **barra de busca rápida**, **contagem regressiva (`-MM:SS`)** com alertas configuráveis (amarelo/vermelho) e **atalhos de teclado na Dock** (`Delete`, `Enter`, `Espaço`).
- **Prevenção de vídeos duplicados** com aviso silencioso e **modais silenciosos de confirmação** (sem som de alerta do Windows, botão **Confirmar** pré-selecionado para uso imediato via `Enter`).

### Ciclo de Vida Program vs. Prévia, Hotkeys & WebSocket 5.x
- **Parada automática ao sair do Program ou da Prévia** (`stop_on_scene_leave`, ativada por padrão) + bloqueio de loop infinito e automações de fim de vídeo enquanto estiver apenas em Prévia.
- **Hotkeys `#1..#10` configuráveis** (tocar na Prévia ou enviar direto ao Program).
- **WebSocket 5.x (22 comandos)**: adicionados `PlayItemToProgram` e `SendToProgram`.

---

## [1.1.0] — Evolução Live Ops, Modo Estúdio, UI Vetorial & CI/CD

### Eixo 1 — Live Ops & Produtividade da Dock
- **Double-buffering + Crossfade GPU**: dois slots privados `ffmpeg_source` (`slots_[2]`) com promoção sem quadros pretos e shader GPU inline `Fade` (`0..2000 ms` configurável por vídeo).
- **Trim In / Trim Out**: corte não-destrutivo por vídeo (`trim_in_ms`, `trim_out_ms`) respeitado também no loop individual.
- **17 Hotkeys Nativas do OBS**: registro via `obs_hotkey_register_frontend` (Play/Pause, Stop, Restart, Next, Previous, Toggle/Reload Browser Layer e `Tocar vídeo #1..#10`), executadas com segurança em `OBS_TASK_UI`.
- **Exportar / Importar Lista JSON**: botões na Dock com escolha entre **Substituir** e **Anexar**.

### Eixo 2 — Automações Avançadas
- **Troca automática de cena ao terminar (`target_scene_on_end`)**: prioridade determinística `Stop Stream > Switch Scene > Sequential Next`.
- **Cue Point por tempo restante (`cue_remaining_ms`, `cue_show_overlay`)**: disparo único por reprodução com opção de exibir o Browser Layer e emitir eventos WebSocket + JS.

### Eixo 3 — Eventos JavaScript no Browser Layer
- Despacho nativo `obs-browser` (`javascript_event`) para `streammedia:state`, `streammedia:time` (~250 ms) e `streammedia:cue`.

### Eixo 4 — Áudio Profissional & VU Meter
- Envelope anti-pop linear (`120–150 ms`), mixagem de áudio durante crossfade entre os dois slots e medição de pico em tempo real exibida no **VU Meter** da Dock.

### Eixo 5 — Resiliência, Assinatura & CI/CD
- Detecção de arquivos ausentes na Dock (`⚠ Arquivo ausente`) com botão **Relocalizar...** e skip automático na reprodução sequencial sem loop infinito.
- Bump para `1.1.0`, script `scripts/Sign-WindowsArtifact.ps1` (Authenticode condicional) e workflow `.github/workflows/build-windows.yml`.

### Correções de Validação Prática no OBS Studio 31 (pós-build inicial v1.1.0)
- **Registro da fonte `stream_media`**: removida a flag incompatível `OBS_SOURCE_AUDIO` (mantendo `OBS_SOURCE_COMPOSITE`, que já provê `audio_render`), corrigindo o erro `Composite sources cannot be audio sources` que impedia criar a fonte no OBS e adicionar vídeos pela Dock. Adicionados `OBS_SOURCE_DO_NOT_DUPLICATE` e `OBS_ICON_TYPE_MEDIA`.
- **Modo Estúdio (`Studio Mode`)**:
  - Resolução de cena editável via `obs_frontend_get_current_preview_scene()` quando em Modo Estúdio e atualização da Dock nos eventos `PREVIEW_SCENE_CHANGED`, `STUDIO_MODE_ENABLED` e `STUDIO_MODE_DISABLED`.
  - Novos botões **`PGM`** por vídeo (`sm_active_scene_play_item_to_program`) e **`→ Program`** no card do player (`sm_active_scene_send_to_program`) para jogar da Prévia ao Program com 1 clique.
  - `restart_on_activate = false` fixo nos `ffmpeg_source` internos e carregamento tardio (`slot_loaded_file_`) quando `autoplay == false`.
- **Adição e configuração sem interrupção**:
  - Padrões seguros atualizados para `preview_drop_action = SM_PREVIEW_DROP_ADD_ONLY`, `video_autoplay = false` e `video_restart_on_activate = false`.
  - Adicionar ou editar itens na Dock nunca interrompe um vídeo em reprodução; `browser_source` só chama `obs_source_update` quando propriedades efetivas mudam.
- **UI da Dock (`Yami` theme)**:
  - Ícones vetoriais HiDPI (`make_dock_icon` via `QPainter`) + `padding: 0px; min-width: 0px;` em todos os botões compactos de ícone (`▶`, `⏸`, `⏹`, `↺`, `⏮`, `⏭`, `▲`, `▼`, `⚙`, `✕`).
  - Escape de `&&` em `DropMode` nas traduções `pt-BR.ini` / `en-US.ini`.
- **Instalador Windows (`Inno Setup 6`)**:
  - Removida a pergunta inicial "todos os usuários / apenas para mim" (`PrivilegesRequiredOverridesAllowed`).
  - Adicionada detecção automática de instalação prévia (`IsUpgradeInstall`), pulando a tela de OBS Portable em atualizações e exibindo fluxo explícito de **Atualização**.
  - Encerramento automático de instâncias abertas do instalador antigo em `Build-Installer.ps1` durante regeração local.

---

## [1.0.0] — Versão Inicial

- Fonte composta `StreamMedia` (`stream_media`) integrando `ffmpeg_source` privado e `browser_source` privado transparente (`1920 × 1080` com adaptação automática ao canvas).
- Modos `FIT` (padrão), `COVER` e `STRETCH`; comportamento de fim `Congelar` (padrão) ou `Limpar`.
- Encerramento automático seguro da transmissão ao final natural do vídeo (7 regras de segurança).
- StreamMedia Dock com lista de vídeos por cena salva na fonte única, modal de configuração por item, Drop Handler na pré-visualização do OBS e 20 comandos no vendor WebSocket 5.x `stream_media`.
- 6 suítes de testes unitários standalone via CTest e instalador Windows x64 via Inno Setup 6.
