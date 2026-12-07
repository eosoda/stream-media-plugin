# Arquitetura Técnica — StreamMedia Engine

Este documento descreve a arquitetura interna do plugin **StreamMedia Engine** (`stream-media-plugin`), a responsabilidade de cada módulo, o modelo de concorrência/threads e a integração com o **Modo Estúdio** do OBS Studio.

---

## 1. Visão Geral

O **StreamMedia Engine** registra uma única fonte composta no OBS Studio (`id = "stream_media"`, exibida como `StreamMedia`), permitindo que cada cena opere um **Media Deck** completo sem exigir múltiplas fontes de mídia ou de navegador na cena.

```text
OBS Scene (Preview / Program)
 └── Source: "StreamMedia" (id: stream_media, OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE)
      ├── Video Engine (sm_video_engine_t)
      │    ├── Private ffmpeg_source slot[0..1]  ─┐ Double-buffering (zero black frames) + Speed 50..200%
      │    └── Private image_source  slot[0..1]  ─┘ + Stills timer (fixed/manual) + Zero-copy Audio Capture
      ├── Browser Layer (sm_browser_layer_t)
      │    └── Private browser_source         ── Transparência, templates HTML, JS Events & Audio Forward
      ├── Overlay Templates (src/overlay/)    ── Manifesto GC, slots/links, streammedia:template + replay pós-load
      ├── Compositor (sm_compositor_t)        ── FIT / COVER / STRETCH + 4 Shaders GPU (Fade/Dip/Slide/Wipe)
      ├── Audio Manager (sm_audio_manager_t)  ── Anti-pop fade, conversão dB VU Meter
      ├── Canvas Manager (sm_canvas_manager_t)── Sincronização com obs_get_video_info()
      └── Stream Automation (sm_stream_automation_t) ── Stop > Scene/PrevScene > PlayNext > SeqNext + Cue

Frontend / Global Singletons
 ├── Drop Handler & Dock (sm_drop_dock_widget_t) ── Dock Compact Pro (Auto/Fixo/Abas + Blocos + Watch Folder BG)
 ├── Media Probe Cache (sm_media_probe_cache_t)── Worker assíncrono Windows Shell + cache disco (<= 500)
 ├── OBS Hotkeys (plugin-main.cpp)            ── 17 atalhos nativos (obs_hotkey_register_frontend)
 └── WebSocket API (sm_websocket_router_t)    ── Vendor obs-websocket 5.x "stream_media" (45 cmds) <-> Web Remote & Studio
```

---

## 2. Módulos e Responsabilidades

### 2.1 Ciclo de Vida do Módulo (`src/plugin-main.cpp`)
- `obs_module_load()`: verifica versão do OBS (>= 30.0) e disponibilidade de `ffmpeg_source` e `browser_source`, carrega configuração global (`sm_global_config_load_default()`), registra a fonte `stream_media` (`sm_register_source()`), cria `sm_drop_handler_t` e conecta `obs_frontend_add_event_callback`.
- `obs_module_post_load()`: registra o vendor WebSocket (`sm_websocket_api_register()`) e os 17 atalhos globais (`sm_register_hotkeys()`).
- `obs_module_unload()`: garante limpeza idempotente (`g_unload_started`), remove hotkeys, desregistra o vendor WebSocket, remove callback do frontend e encerra a Dock/filtro Qt com segurança.
- Eventos do frontend tratados:
  - `OBS_FRONTEND_EVENT_FINISHED_LOADING` → inicializa Dock e event filter na pré-visualização.
  - `OBS_FRONTEND_EVENT_SCENE_CHANGED`, `OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED`, `OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED`, `OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED`, `OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED`, `OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED` → atualizam a lista da Dock para a cena editável atual.
  - `OBS_FRONTEND_EVENT_EXIT` → encerra a UI antes da destruição do Qt do OBS.

### 2.2 Fonte Composta e Orquestração (`src/stream-media.h`, `src/stream-media.cpp`)
- `sm_source_instance_t` implementa `sm_ws_target_t`, registra-se no mapa global por `instance_uuid` e coordena todos os submódulos.
- **Fonte única por cena**: `find_or_create_active_scene_instance()` busca uma fonte `stream_media` na cena editável atual (ou cria uma única instância quando `create_if_missing == true`).
- **Ações de reprodução e Modo Estúdio**:
  - `sm_active_scene_play_item(id)` → toca na cena editável (Prévia no Modo Estúdio).
  - `sm_active_scene_play_item_to_program(id)` → toca o vídeo e chama `obs_frontend_preview_program_trigger_transition()` quando em Modo Estúdio.
  - `sm_active_scene_send_to_program()` → envia/transiciona a cena atual em Prévia diretamente para o Program.
- **Orquestração de `video_tick(float seconds)`**:
  1. Atualiza `video_.tick(seconds)` (promoção de double-buffer, progresso de crossfade e Trim In/Out).
  2. Sincroniza resolução do canvas (`canvas_.sync_with_obs()` → `browser_.sync_canvas_size()`).
  3. Avalia Cue Point restante (`sm_automation_should_fire_cue`) uma única vez por reprodução (`cue_fired_for_playback_`), exibindo o Browser Layer se `cue_show_overlay` estiver ativo e disparando `MediaCuePointReached` (WebSocket) + `streammedia:cue` (JS).
  4. Emite `streammedia:time` a cada ~250 ms durante reprodução ativa.

### 2.3 Video Engine (`src/video/video-engine.h`, `src/video/video-engine.cpp`)
- Mantém **dois slots privados** `ffmpeg_source` (`slots_[2]`) com contextos de sinal isolados (`slot_ctx_[2]`) para ignorar eventos de slots inativos/antigos, e proteção contra reentrância via `std::recursive_mutex` + `owner_active_` / `owner_showing_` em `std::atomic<bool>`.
- **Double-buffering & Pré-carregamento Antecipado (`NEXT`)**: ao trocar de arquivo enquanto há um vídeo renderizado (`width > 0`), o novo arquivo é carregado no slot inativo (`pending_slot_`). Quando `preload_next_video` está ativo (padrão), o `NEXT` já é pré-carregado pausado em `trim_in_ms` no slot inativo ~5 s antes do fim do vídeo atual (`preload_next()`) sem encaminhar áudio, permitindo promoção praticamente instantânea em `commit_pending_slot_locked()` e início do crossfade (`fading_slot_`, `transition_alpha_` de `0.0` a `1.0` ao longo de `crossfade_ms`).
- **Carregamento tardio (`slot_loaded_file_[2]`)**: quando `autoplay == false`, alterar o caminho do arquivo apenas prepara o estado em memória sem chamar `obs_source_update` no `ffmpeg_source`, evitando que o vídeo comece a tocar ao ser configurado; o arquivo é carregado efetivamente em `play()` ou `restart()`.
- **Trim In / Trim Out (`sm_video_evaluate_trim`)**: aplica seek para `trim_in_ms` no início, respeita o intervalo `[trim_in_ms, trim_out_ms]` inclusive durante o loop individual (`should_loop_to_in`), e dispara o encerramento natural ao atingir `trim_out_ms` quando fora de loop (`should_end_at_out`).
- **Comportamento ao terminar (`sm_end_behavior_t`)**: `SM_END_FREEZE_LAST_FRAME` (padrão) ou `SM_END_CLEAR_SCREEN`.

### 2.4 Browser Layer (`src/browser/browser-layer.h`, `src/browser/browser-layer.cpp`)
- Instancia um `browser_source` privado com referência inicial `1920 × 1080`, CSS transparente (`background-color: rgba(0, 0, 0, 0); margin: 0; padding: 0; overflow: hidden;`), `reroute_audio = true` e mudo por padrão (`audio_enabled = false`).
- **Evita reloads desnecessários**: `apply_settings()` compara campos efetivos do navegador (`is_local_file`, `url`, `local_file`, `auto_resolution`, `width`, `height`, `transparent`, `fps`) e só invoca `obs_source_update(child_, ...)` quando há mudança real.
- **Eventos JavaScript (`dispatch_js_event`)**: chama `proc_handler_call(ph, "javascript_event", &cd)` com `eventName` e `jsonString` serializado por `sm_browser_build_js_event_json()`.
- **`content_generation()`**: incrementa a cada troca de conteúdo do navegador, permitindo que a fonte reenvie o estado do template (*replay burst* em `250 ms` / `800 ms`) após o carregamento da página.

### 2.4.1 Templates de Overlay / GC (`src/overlay/overlay-template.h`, `src/overlay/overlay-template.cpp`)
- Parser JSON sem dependências do manifesto `<script type="application/json" id="sm-template-manifest">`, descoberta de templates nativos em `data/templates/`, resolução de vínculos bidirecionais, helpers de pré-armar/ativar/limpar e builder do payload `streammedia:template`.
- **Atenção Qt:** os membros C++ usam `slot_list` (nunca `slots`, que colide com a macro do Qt); a chave JSON continua `"slots"`.
- Resolução do template efetivo: item (`overlay_mode`) → padrão da fonte/cena → Browser Source legado. Itens fora do ar são apenas pré-armados (sem tocar no Browser Layer ativo — invariante não-disruptiva).
- UI em `src/ui/overlay-template-dialogs.{h,cpp}` (editor de dados por mídia e Gerenciador de Templates) e controles inline no card expandido (`src/ui/rundown-rows.cpp`, `sm_flow_layout_t`).

### 2.5 Compositor GPU (`src/compositor/compositor.h`, `src/compositor/compositor.cpp`)
- `sm_compositor_build_plan()` produz um plano determinístico (`sm_composition_plan_t`) desacoplando visibilidade do vídeo e do Browser Layer.
- Renderiza camadas em ordem fixa:
  1. Vídeo (ou blend entre `video_child` e `fading_video_child` via shader GPU inline `Fade` criado com `gs_effect_create`, usando texrender offscreen `fade_tex_a_` e `fade_tex_b_` quando `render_crossfade == true`).
  2. Browser Layer por cima (sempre independente do estado de pausa/término do vídeo).
- Suporta `FIT` (padrão, preserva proporção), `COVER` (preenche canvas com recorte offscreen preciso) e `STRETCH`.

### 2.6 Audio Manager & Broadcast DSP (`src/audio/audio-manager.h`, `src/audio/audio-mixer.h`, `src/audio/audio-loudness.h`)
- A fonte `stream_media` é registrada com `OBS_SOURCE_AUDIO` (sem `OBS_SOURCE_COMPOSITE`), encaminhando áudio zero-copy via `obs_source_output_audio()` diretamente dos callbacks de captura dos filhos (`ffmpeg_source` e opcionalmente `browser_source`), permitindo integração nativa com o **Audio Mixer** do OBS (fader, mudo, filtros, faixas 1–6 e Monitoramento de Áudio).
- **Normalização LUFS Híbrida (ITU-R BS.1770-4)** e ganho por vídeo configurável em 2 níveis (Global → Item):
  - **Scan Offline (`media-probe-cache.cpp`)**: o worker em segundo plano decodifica áudio via Windows Media Foundation (`IMFSourceReader`, `MFAudioFormat_Float`, amostragem multi-janela em vídeos >10 min) para calcular integrated LUFS (`sm_lufs_integrator_t`) e persistir no cache em disco v3 (`lufs_x100`).
  - **Fallback em Tempo Real (`sm_realtime_lufs_leveler_t`)**: para containers não suportados pelo MF offline (ex.: `.mkv`, `.webm`, `.flv`) ou enquanto o scan offline ainda não concluiu, o nivelador lock-free na thread de áudio ajusta o ganho suavemente sem boost em silêncio.
- **Mixer Lock-Free & Fade-Out Suave**: `sm_audio_mixer_t` separa ganho do slot ativo vs `fading_slot_` durante crossfade (via `snapshot_active_to_fading_gain()`), aplica slew suave (10 ms) para edições ao vivo e rampa linear de fade-out (`0..2000 ms`) tanto no **Stop** manual (`begin_stop_fade_out`, 2º clique corta imediato) quanto na aproximação do **Trim Out** (`set_trim_fade_gain`).
- Calcula pico em tempo real (`sm_audio_compute_peak`, `current_peak_level()` em `0.0..1.0`) para o VU Meter da Dock.

### 2.4.2 Live Preview Não-Destrutivo (`overlay-source.cpp`, `stream-media.cpp`)
- O Template Studio v2 pode testar alterações em tempo real diretamente em uma fonte `StreamMedia` ou `StreamMedia Overlay` via WebSocket (`PreviewOverlayTemplate`), gravando um arquivo temporário `_live_preview_<uuid>.html` (ignorado na listagem de templates) e despachando um `streammedia:template` efêmero sem sobrescrever a configuração nem arquivos definitivos em disco. `ClearOverlayPreview` e a descarga do plugin (`sm_overlay_cleanup_all_previews()`) removem os previews temporários e restauram o template original.

### 2.4.3 Overlays Globais / Downstream Keyer — DSK (`src/overlay/overlay-source.{h,cpp}`, `src/plugin-main.cpp`)
- Permite operar múltiplos overlays independentes sobre **todas as cenas e transições** do OBS sem exigir fontes `stream_media_overlay` nas cenas visíveis do usuário.
- Implementado por meio de uma única cena privada (`obs_scene_create_private("__sm_global_dsk__")`) anexada ao primeiro canal de saída livre escaneado de `63` até `7` (`obs_set_output_source`), mantendo os canais reservados `0..6` (Program e áudio desktop/mic) intactos e evitando colisão com canais inferiores.
- Cada Global Overlay é uma fonte privada (`obs_source_create_private(SM_OVERLAY_SOURCE_ID, ...)`) com mixers de áudio explicitamente inicializados (`obs_source_set_audio_mixers(src, 0x3Fu)`), garantindo mixagem nativa no Program via `scene_audio_render` sem aparecer no Audio Mixer ou na lista de Fontes, além de suporte transparente a WebSocket 5.x, Web Remote e Template Studio Live Preview.
- **Z-order e regras de cena**: a ordem dos itens na cena privada é sincronizada (`obs_sceneitem_set_order_position`) com a ordem da Dock `SM Overlays` (`sm_overlay_dock_sort_indices` — card do topo renderizado por cima); em mudanças de cena (`OBS_FRONTEND_EVENT_SCENE_CHANGED`), `sm_overlay_on_program_scene_changed` alterna `obs_sceneitem_set_visible` conforme `excluded_scenes` sem perder entradas armadas.
- Persistido por **Coleção de Cenas** via `obs_frontend_add_save_callback` (`"stream_media_global_overlays"`) e desmontado de forma idempotente em `OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP`, `OBS_FRONTEND_EVENT_EXIT` e `obs_module_unload()`.

### 2.6.1 Monitor de Prévia Isolado (`src/preview/cue-preview-widget.h`, `src/preview/cue-preview-widget.cpp`)
- Módulo 100% isolado e reversível via opção CMake `SM_ENABLE_CUE_PREVIEW` (e toggle em runtime `dock_show_cue_preview`).
- Implementa `sm_cue_preview_panel_t` (Dock) e `sm_trim_preview_panel_t` (aba *Corte & Cue* do editor de item) usando `obs_display_create()` (GPU nativo) sobre um `ffmpeg_source` privado com invariante de segurança `audio_mixers == 0` (mudo por padrão, escuta local opcional via `OBS_MONITORING_TYPE_MONITOR_ONLY` + `obs_source_inc_active()` e volume global persistente `cue_preview_volume`).

### 2.7 Canvas Manager (`src/canvas/canvas-manager.h`, `src/canvas/canvas-manager.cpp`)
- Consulta `obs_get_video_info(&ovi)` (`base_width × base_height`) e calcula retângulos de transformação (`sm_canvas_compute_transform`) para `FIT`, `COVER` e `STRETCH`.

### 2.8 Stream Automation (`src/automation/stream-automation.h`, `src/automation/stream-automation.cpp`)
- `sm_automation_should_stop_stream()` aplica as 7 regras de segurança (nunca encerrar com opção desligada, pausado, parado manualmente, reiniciando, em loop, sem live ativa ou mais de uma vez por reprodução; nunca encerra gravações locais).
- **Compatibilidade nativa Multistream & Descoberta Segura**: `sm_automation_list_stream_outputs()`, `sm_automation_has_matching_active_stream()` e `sm_automation_stop_matching_streams()` combinam o streaming padrão do OBS (`obs_frontend_streaming_active()` / `obs_frontend_streaming_stop()`) com todas as saídas ativas/reconectando do `libobs` filtradas estritamente por `(obs_output_get_flags(o) & OBS_OUTPUT_SERVICE) != 0` via `obs_enum_outputs()`, encerrando saídas extras (`aitum_multi_output_*` do Aitum Multistream, Aitum Vertical, `obs-multi-rtmp`) com `obs_output_get_ref()` + `obs_queue_task(OBS_TASK_GRAPHICS, obs_output_stop)`. Gravações locais, replay buffer e câmera virtual nunca possuem `OBS_OUTPUT_SERVICE` e permanecem intocados. Inclui política configurável Global + override por vídeo/bloco/fonte (`Todas as transmissões ativas`, `Somente OBS padrão`, `Somente Multistream` ou `Saídas específicas...` com leitura somente-leitura opcional de `aitum-multistream/config.json`).
- `sm_automation_decide_end_action()` e `sm_automation_decide_playlist_end_stop_stream()` impõem prioridade determinística no **Program**:
  1. `SM_END_ACTION_STOP_STREAM` (item individual -> `VIDEO_END`)
  2. `SM_END_ACTION_SWITCH_SCENE` (`target_scene_on_end`)
  3. `SM_END_ACTION_NEXT_PLAYLIST_ITEM` (pulando arquivos ausentes via `sm_playlist_find_next_playable_index`)
  4. Fim de Bloco isolado (`SM_BLOCK_END_STOP_STREAM` -> `BLOCK_END`, ou demais ações do bloco)
  5. Fim da lista / Último vídeo válido (`stop_stream_on_playlist_end` -> `PLAYLIST_END`, exceto se em Loop)
- `sm_automation_should_fire_cue()` dispara o Cue Point uma vez quando `effective_end_ms - position_ms <= cue_remaining_ms`.

### 2.9 Drop Handler & StreamMedia Dock (`src/dragdrop/drop-handler.h`, `src/dragdrop/drop-handler.cpp`)
- **Interceptação na pré-visualização**: `sm_preview_event_filter_t` observa eventos Qt de arrastar/soltar na pré-visualização do OBS, interceptando apenas formatos de vídeo compatíveis (`.mp4`, `.mov`, `.mkv`, `.avi`, `.mpeg`, `.mpg`, `.webm`, `.flv`, `.m4v`, `.ts`, `.wmv`) e deixando imagens/textos/outros no fluxo padrão do OBS.
- **StreamMedia Dock (`sm_drop_dock_widget_t`)**:
  - **Modos & Multi-Fonte**: alterna entre *Automático*, *Fixo* e *Abas* (`sm_dock_mode_t`, com barra horizontal rolável via mouse wheel, Mini-Tally ao vivo via `sm_query_source_tally()`, resolução resiliente por `source_uuid`, atalho 1-clique de Modo/Pin e Watch Folders multi-fonte sincronizados em segundo plano).
  - **Card superior (*No Ar*)**: título, badge Tally (`PGM`/`PRV`), botão **`→ Program`**, slider clicável com regiões Trim/Cue, timer clicável/responsivo (`compact_timer_mode_`), barra *Up Next* com contagem restante do bloco (`Bloco: -MM:SS`), transporte (`⏮`, `⏯`, `⏹`, `↺`, `⏭`), botões compactos `OVL` / `↻` e medidor VU slimmer integrado (`3 px`).
  - **Blocos Executáveis & Ações Rápidas**: movimentação atômica de blocos (`sm_playlist_move_block`), drop externo direcionado ao bloco sob o cursor (`resolve_drop_target_block_id`), remoção segura (`confirm_and_remove_block_by_id`), submenu **`Mover para o bloco ▸`** (`sm_playlist_move_items_to_block`), ações no bloco (*Selecionar todos* / *Resetar exibidos*) e navegação por teclado (`↑/↓`, `Shift+↑/↓`, `Alt+↑/↓`, `Ctrl+A`, `Ctrl+E`, `F2`, `Delete`).
  - **Modais Unificados**: *Configurações da Fonte* em 4 abas (`sm_source_profile_dialog_t`) e *Configurar Vídeo / Mídia* (`sm_playlist_item_dialog_t`) com cabeçalho identidade persistente, preview de corte com salto rápido (`⇥ In`/`Cue`/`Out - 3s`), navegação **`◀ Anterior` / `Próximo ▶`** in-place e **`Abrir HTML`**.

### 2.10 Persistência & Configurações (`src/settings/settings.h`, `src/settings/settings.cpp`)
- Persistência por fonte/cena via `obs_data_t` (`playlist_json`, `active_item_id`, `sequential_playback`, `playlist_loop`, propriedades de vídeo, browser e automação).
- Persistência global em `%APPDATA%\obs-studio\plugin_config\stream-media-plugin\stream-media-config.json` (`drop_mode`, `preview_drop_action`, `prefer_stream_media`, `safety_strict_mode`).
- Exportação/importação portátil de playlists em JSON (`sm_playlist_export_to_file`, `sm_playlist_import_from_file` com resolução automática de caminhos relativos) e exportação de **Pacote Portátil (*Collect Files*)** (`sm_playlist_export_portable_package`, copiando mídias em `media/` e templates customizados em `templates/`).

---

## 3. Modelo de Threads e Segurança de Memória

| Thread | O que executa | Regra de sincronização |
|---|---|---|
| **OBS UI Thread** (`OBS_TASK_UI`) | Dock Qt, diálogos, eventos do frontend, hotkeys despachadas via `obs_queue_task`, criação/remoção de fontes em cena, avanço sequencial | Todas as mutações de cena, UI Qt e `obs_frontend_*` devem rodar nesta thread. |
| **OBS Video Thread** | `video_tick`, `video_render`, `gs_effect_*`, renderização de textura GPU | Nunca bloquear com diálogos Qt nem criar cenas; acesso ao estado sob `state_mutex_` curto. |
| **OBS Audio Thread** | Callbacks de captura de áudio dos filhos (`obs_source_output_audio`) + anti-pop lock-free (`sm_video_engine_t`, `sm_browser_layer_t`) | Sem alocações bloqueantes, mutexes de config ou chamadas Qt; pico VU e flag `audio_forward_browser` via `std::atomic`. |
| **Media / WebSocket Threads** | Sinais do `ffmpeg_source`, callbacks do `obs-websocket` | Callbacks de fim de vídeo agendam transições/próximo item na UI thread usando `std::weak_ptr<std::atomic_bool> alive_` para evitar use-after-free se a fonte for destruída. |

---

## 4. Comportamento no Modo Estúdio (`Studio Mode`)

- No OBS Studio, quando o Modo Estúdio está ativo:
  - `obs_frontend_get_current_preview_scene()` retorna a cena real selecionada nas listas **Cenas** e **Fontes** (`main->GetCurrentSceneSource()`).
  - `obs_frontend_get_current_scene()` retorna a cópia privada em **Programa** (`main->programScene`).
- O plugin usa `get_editable_scene_source()` para ler/editar a cena de **Prévia**, mantendo o **Programa** intocado ao adicionar/configurar vídeos.
- `OBS_SOURCE_DO_NOT_DUPLICATE` impede que a transição clone uma segunda instância de `stream_media`.
- Os `ffmpeg_source` internos recebem sempre `"restart_on_activate": false`, evitando que a troca entre Prévia e Programa pare ou reinicie a mídia inesperadamente.
