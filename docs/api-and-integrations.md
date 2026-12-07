# APIs, Eventos, Hotkeys e Schemas — StreamMedia Engine

Referência completa de integrações externas do **StreamMedia Engine** (`stream-media-plugin` v1.4.8).

---

## 1. OBS WebSocket 5.x (`CallVendorRequest`)

- **Vendor Name:** `stream_media`
- **Endereçamento de instância:** passe `"uuid"` (aceita tanto o `instance_uuid` interno quanto o `inputUuid` nativo do OBS) ou `"sourceName"` em `requestData`. Quando existem múltiplas instâncias e nenhum identificador é fornecido, o roteador recusa com erro para evitar ambiguidade (exceto `ListInstances`).

### 1.1 Comandos Suportados (57 comandos)

| Grupo | Comando | Parâmetros principais (`requestData`) | Retorno / Efeito |
|---|---|---|---|
| **Vídeo** | `Play` | `uuid` | Inicia ou retoma reprodução |
| **Vídeo** | `Pause` | `uuid` | Pausa reprodução |
| **Vídeo** | `Stop` | `uuid` | Para reprodução (marca parada manual, bloqueando Stop Stream) |
| **Vídeo** | `Restart` | `uuid` | Reinicia a partir de `trim_in_ms` |
| **Vídeo** | `Seek` | `uuid`, `positionMs` | Reposiciona linha do tempo (ms) |
| **Vídeo** | `SetVideo` | `uuid`, `filePath`, `autoplay` (opcional) | Define arquivo de mídia (vídeo ou imagem) |
| **Vídeo** | `SetVolume` | `uuid`, `volume` (`0..100`) | Ajusta volume percentual |
| **Vídeo** | `SetLooping` | `uuid`, `looping` (`bool`) | Liga/desliga loop individual |
| **Vídeo** | `GetMediaStatus` | `uuid` | Retorna estado, duração, posição, tipo, velocidade, transição, trim, crossfade |
| **Browser** | `SetOverlayVisible` | `uuid`, `visible` (`bool`) | Mostra/oculta Browser Layer sem interromper a mídia |
| **Browser** | `SetOverlayUrl` | `uuid`, `url`, `isLocalFile` (opcional) | Altera URL externa ou arquivo HTML local |
| **Browser** | `ReloadOverlay` | `uuid` | Recarrega Browser Layer sem cache |
| **Browser** | `GetOverlayStatus` | `uuid` | Retorna estado, URL/arquivo, resolução, FPS, visibilidade, `reloadCount` |
| **Automação** | `SetStopStreamOnVideoEnd` | `uuid`, `enabled` (`bool`) | Ativa/desativa encerramento automático ao fim do vídeo legado |
| **Automação** | `SetStopStreamOnPlaylistEnd` | `uuid`, `enabled` (`bool`) | Arma/desarma encerramento automático ao fim do último vídeo da playlist |
| **Automação** | `GetStreamOutputs` | `includeOffline` (opcional, padrão `true`) | Lista saídas de transmissão detectadas (OBS Padrão + Aitum Multistream / outputs `OBS_OUTPUT_SERVICE`), status `isActive` e `hasAnyActiveStream` |
| **Estado** | `GetStreamMediaState` | `uuid` | Estado completo: canvas, `inProgram`, `inPreview`, `activeBlockId`, `queuedNextItemId`, `resolvedNextItemId`, `resolvedNextTitle`, `stopStreamOnPlaylistEnd`, mídia, overlay e playlist |
| **Playlist** | `GetPlaylist` | `uuid` | Retorna itens (incl. `itemType`, `headerCollapsed`, `blockEndAction`, `blockEndActionName`, `blockEndTargetScene`, `blockEndTargetId`, `blockSequential`, `played`, `colorTag`, `colorHex`, `note`, `speedPercent`, `transitionType`, `stillDurationMs`, `effectiveDurationMs`), `activeItemId`, `queuedNextItemId`, `sequentialPlayback`, `playlistLoop`, `stopStreamOnPlaylistEnd` |
| **Playlist** | `PlayPlaylistItem` | `uuid`, `itemId` **ou** `index` (`0`-based) | Reproduz item específico com suas configurações individuais |
| **Playlist** | `PlayItemToProgram` | `uuid`, `itemId` **ou** `index` (`0`-based) | Reproduz item específico e transiciona a cena da fonte para o Program |
| **Playlist** | `SendToProgram` | `uuid` | Transiciona a cena da fonte para o Program |
| **Playlist** | `NextPlaylistItem` | `uuid` | Avança para o próximo item válido (priorizando `queuedNextItemId`, pulando blocos e ausentes) |
| **Playlist** | `PreviousPlaylistItem` | `uuid` | Volta ao item válido anterior |
| **Playlist** | `SetPlaylistModes` | `uuid`, `sequentialPlayback` (`bool`), `playlistLoop` (`bool`) | Atualiza modos da lista |
| **Rundown** | `SetItemPlayed` | `uuid`, `itemId`, `played` (`bool`) | Marca ou desmarca item como "Já exibido" |
| **Rundown** | `ResetPlayed` | `uuid` | Limpa o estado "Já exibido" de toda a playlist |
| **Rundown** | `SetItemColor` | `uuid`, `itemId`, `colorTag` (`0..5` ou `"none"/"blue"/"purple"/"red"/"green"/"amber"`) | Define cor broadcast do item |
| **Rundown** | `SetItemNote` | `uuid`, `itemId`, `note` (`string`) | Define anotação curta do item |
| **Rundown** | `ReorderItem` | `uuid`, `itemId`, `targetIndex` (`0`-based) | Reordena o item na playlist |
| **Rundown** | `SetNextItem` | `uuid`, `itemId` (`""` limpa fila) | Define/cancela a fila manual *Play Next* |
| **Rundown** | `SetItemSpeed` | `uuid`, `itemId`, `speedPercent` (`50..200`) | Ajusta velocidade de reprodução do vídeo (ao vivo se ativo) |
| **Rundown** | `SetItemTransition` | `uuid`, `itemId`, `transitionType` (`"Crossfade"/"DipToBlack"/"SlideLeft"/"WipeLeft"` ou `0..3`), `durationMs` (`0..2000`) | Ajusta estilo e duração da transição GPU do item |
| **Blocos / Ocorrências** | `PlayBlock` | `uuid`, `blockId` | Inicia o bloco/intervalo especificado na cena da fonte (Prévia) |
| **Blocos / Ocorrências** | `PlayBlockToProgram` | `uuid`, `blockId` | Inicia o bloco/intervalo especificado e transiciona a cena da fonte para o Program |
| **Blocos / Ocorrências** | `DuplicateItem` | `uuid`, `itemId` | Duplica a ocorrência com novo UUID e estado limpo (`played = false`), preservando dados de GC |
| **Templates / GC** | `GetOverlayTemplates` | *(nenhum)* ou `uuid` | Lista templates nativos e cadastrados (`isBuiltin`, `slots`, `options`, comportamento padrão) mesmo sem fonte na cena |
| **Template Studio** | `GetOverlayTemplateSource` | `templateId` | Retorna o código `.html` completo e o manifesto de um template registrado pelo `templateId` |
| **Template Studio** | `SaveOverlayTemplate` | `templateId` (opcional), `html`, `overwrite` (opcional) | Salva um template customizado na pasta gerenciada (clonando automaticamente se `templateId` for nativo) e faz hot-reload das fontes ativas |
| **Template Studio** | `DuplicateOverlayTemplate` | `sourceTemplateId`, `newId` (opcional), `newName` (opcional) | Clona um template nativo ou customizado preservando chaves de `slots`/`subfields` |
| **Template Studio** | `DeleteOverlayTemplate` | `templateId`, `deleteFile` (opcional) | Remove um template customizado do registro (e o arquivo físico se residir na pasta gerenciada) |
| **Templates / GC** | `GetItemTemplateState` | `uuid`, `itemId` (opcional) | Retorna template efetivo, slots, registros, estados ativo/visível e `linksEnabled` (do item ou do ativo/cena) |
| **Templates / GC** | `ActivateTemplateEntry` | `uuid`, `itemId` (opcional), `slotKey`, `entryId`, `respectLinks` (opcional), `toggleOff` (opcional) | Ativa/alterna um registro no slot (com links bidirecionais se ativos); pré-arma se o item não estiver no ar |
| **Templates / GC** | `SetTemplateLinksEnabled` | `uuid`, `itemId` (opcional), `enabled` (`bool`) | Ativa ou desativa a propagação de vínculos (`🔗 Links`) ao vivo |
| **Templates / GC** | `ClearTemplateOverlay` | `uuid`, `itemId` (opcional), `slotKey` (opcional) | Oculta um slot específico ou todos os slots do template suavemente |
| **Templates / GC** | `UpsertTemplateEntry` | `uuid`, `itemId` (opcional), `slotKey`, `entryId` (opcional), `labelOverride` (opcional), `values` (`object`), `activate` (`bool`, opcional) | Cria ou edita registro de GC no slot; atualiza ao vivo se já estiver visível no ar ou ativa imediatamente se `activate=true` |
| **Templates / GC** | `DeleteTemplateEntry` | `uuid`, `itemId` (opcional), `slotKey`, `entryId` | Remove o registro de GC do slot, limpa vínculos órfãos e oculta o slot caso estivesse visível no ar |
| **Descoberta** | `ListInstances` | *(nenhum)* | Lista todas as fontes `stream_media` registradas (`uuid`, `obsUuid`, `sourceName`, `inProgram`, `inPreview`, `itemCount`) |
| **Overlay Sources** | `ListOverlaySources` | `currentSceneOnly` (opcional) | Lista fontes independentes `StreamMedia Overlay` (`uuid`, `obsUuid`, `sourceName`, `templateId`, `slots`, `previewActive`) |
| **Overlay Sources** | `GetOverlaySourceState` | `overlayUuid` | Retorna estado completo da fonte `StreamMedia Overlay`, manifesto e registros dos slots |
| **Overlay Sources** | `ActivateOverlayEntry` | `overlayUuid`, `slotKey`, `entryId`, `respectLinks`, `toggleOff` | Exibe/alterna um registro de GC na fonte `StreamMedia Overlay` |
| **Overlay Sources** | `ClearOverlaySource` | `overlayUuid`, `slotKey` (opcional) | Oculta um slot ou todos os slots da fonte `StreamMedia Overlay` |
| **Overlay Sources** | `UpsertOverlayEntry` | `overlayUuid`, `slotKey`, `entryId`, `labelOverride`, `values`, `activate` | Cria ou edita registro de GC na fonte `StreamMedia Overlay` |
| **Overlay Sources** | `DeleteOverlayEntry` | `overlayUuid`, `slotKey`, `entryId` | Remove registro de GC da fonte `StreamMedia Overlay` |
| **Widgets / Live** | `AdjustOverlayCounter` | `uuid` ou `overlayUuid`, `slotKey`, `entryId`, `fieldKey`, `delta`, `itemId` (se `StreamMedia`) | Incrementa/decrementa campo `"counter"` (ex.: placar +1/-1) ao vivo e retorna `value` |
| **Widgets / Live** | `ControlOverlayTimer` | `uuid` ou `overlayUuid`, `slotKey`, `entryId`, `fieldKey`, `action` (`start`/`pause`/`reset`/`set`/`toggle`), `seconds`, `direction`, `itemId` | Controla campo `"timer"` (`base_sec\|running\|direction\|started_epoch_ms`) e retorna `timerRaw` e `timerDisplay` |
| **Live Preview** | `PreviewOverlayTemplate` | `uuid` ou `overlayUuid`, `html`, `payload` (opcional) | Aplica HTML + payload efêmeros para teste na cena sem salvar em disco (`_live_preview_*.html`) |
| **Live Preview** | `ClearOverlayPreview` | `uuid` ou `overlayUuid` | Limpa o preview temporário e restaura o template original da fonte |

### 1.2 Eventos Emitidos (`VendorEvent`)

| Evento | Campos principais | Quando dispara |
|---|---|---|
| `MediaStateChanged` | `uuid`, `sourceName`, `state`, `filePath` | Transição de estado de mídia (`PLAYING`, `PAUSED`, `STOPPED`, `ENDED`, `ERROR`) |
| `OverlayStateChanged` | `uuid`, `sourceName`, `visible`, `url` | Mudança de visibilidade, URL ou recarregamento do Browser Layer |
| `TemplateStateChanged` | `uuid`, `sourceName`, `state` (`itemId`), `message` (`templateId\|revision`) | Alteração ao vivo de qualquer slot, vínculo ou opção do Template de Overlay |
| `OverlaySourcesChanged` | `uuid` (`overlayUuid`), `sourceName`, `state` (`activated`/`cleared`/`upserted`/`deleted`/`counter`/`timer`/`preview`), `message` (`templateId\|revision`) | Qualquer alteração de conteúdo, widget ou preview em uma fonte `StreamMedia Overlay` |
| `OverlayTemplatesChanged` | `uuid` (`templateId`), `state` (`saved`/`duplicated`/`deleted`), `sourceName` (`totalCount`) | Criação, edição, clonagem ou exclusão de um template na biblioteca global |
| `PlaylistChanged` | `uuid`, `sourceName`, `state` (`itemCount`), `message` (`revision`) | Qualquer adição, importação, Watch Folder, edição, reordenação ou remoção na playlist |
| `AutomationTriggered` | `uuid`, `sourceName`, `state: "STOP_STREAM_REQUESTED"`, `triggerReason` (`"VIDEO_END"` / `"BLOCK_END"` / `"PLAYLIST_END"`), `stoppedOutputs` | Encerramento automático da transmissão disparado com segurança (OBS e/ou Multistream) |
| `MediaCuePointReached` | `uuid`, `sourceName`, `state` (`itemId`), `message` (`remainingMs`) | Disparo único quando tempo restante atinge `cue_remaining_ms` |
| `MediaError` | `uuid`, `sourceName`, `state: "ERROR"`, `message` | Arquivo ausente, incompatível ou falha de mídia |

---

## 2. Eventos JavaScript no Browser Layer (`obs-browser`)

O módulo `sm_browser_layer_t` envia eventos nativos via `proc_handler_call(ph, "javascript_event", ...)` para a página HTML carregada no Browser Layer:

| Evento DOM (`window`) | Frequência | Uso típico |
|---|---|---|
| `streammedia:state` | A cada mudança de estado ou troca de vídeo | Mostrar/ocultar lower-thirds, atualizar título do vídeo no ar |
| `streammedia:time` | A cada ~250 ms durante `PLAYING` | Barras de progresso, contadores regressivos (`remainingMs`) |
| `streammedia:cue` | Uma vez por reprodução ao atingir `cue_remaining_ms` | Animar vinheta de saída ou próximo assunto antes do fim do vídeo |
| `streammedia:template` | A cada clique de GC, início/parada de mídia ou replay pós-load | Atualizar slots independentes, subcampos e opções visuais de Templates de Overlay (ver [`docs/overlay-templates.md`](overlay-templates.md)) |

### Exemplo de consumo em HTML/JS

```javascript
window.addEventListener("streammedia:state", (ev) => {
  const data = ev.detail;
  console.log("Estado:", data.state, "Título:", data.title);
});

window.addEventListener("streammedia:time", (ev) => {
  const { positionMs, durationMs, remainingMs } = ev.detail;
  // Atualizar contador regressivo na tela
});

window.addEventListener("streammedia:cue", (ev) => {
  console.log("Cue Point atingido! Restam ms:", ev.detail.remainingMs);
});
```

### Estrutura JSON do `ev.detail`

```json
{
  "itemId": "uuid-do-item",
  "title": "Abertura Live",
  "filePath": "C:\\Videos\\abertura.mp4",
  "state": "PLAYING",
  "positionMs": 12500,
  "durationMs": 60000,
  "remainingMs": 47500,
  "trimInMs": 2000,
  "trimOutMs": 55000,
  "loop": false,
  "progress": 0.1981,
  "note": "Bloco 1",
  "colorTag": 1,
  "colorHex": "#3b82f6",
  "inProgram": true,
  "nextTitle": "Matéria Principal"
}
```

### Templates Prontos (`data/templates/`) & Painel Web Remoto (`data/remote/`)

- `data/templates/lower-third.html`: lower-third broadcast reativo a `streammedia:state` (`title`, `note`, `colorHex`, `inProgram`).
- `data/templates/progress-bar.html`: barra de progresso + contagem regressiva reativa a `streammedia:time` / `streammedia:cue`.
- `data/templates/cue-countdown.html`: badge de contagem regressiva que aparece apenas ao disparar `streammedia:cue`.
- `data/templates/news-gc-lower-third.html`: **Template de Overlay (GC) base** com manifesto `sm-template-manifest`, slots `Entrevistado` (Nome + Profissão) e `Matéria`, reativo a `streammedia:template` (ver [`docs/overlay-templates.md`](overlay-templates.md)).
- `data/remote/index.html`: painel web remoto autocontido (sem CDN, autenticação SHA-256 compatível com rede local HTTP) conectado diretamente ao `obs-websocket 5.x` (`ws://<host>:4455`), com controles de blocos (`▶` / `PGM`), próximo item automático (`NEXT`), contador restante do bloco (`Bloco: -MM:SS`) e progresso (`2/5 · 01:45`), aberto pela Dock em `⋯ → Abrir Painel Remoto (Web)...`.

---

## 3. Atalhos Nativos do OBS (17 Frontend Hotkeys)

Registrados em `src/plugin-main.cpp` via `obs_hotkey_register_frontend` e configuráveis em **Configurações → Teclas de Atalho** no OBS Studio (executados sempre na thread `OBS_TASK_UI`):

| Identificador interno | Ação |
|---|---|
| `sm_play_pause` | Alternar Play / Pause na cena editável |
| `sm_stop` | Parar reprodução |
| `sm_restart` | Reiniciar vídeo atual (em `trim_in_ms`) |
| `sm_next` | Próximo vídeo válido da lista |
| `sm_previous` | Vídeo válido anterior da lista |
| `sm_toggle_overlay` | Alternar visibilidade do Browser Layer |
| `sm_reload_overlay` | Recarregar Browser Layer |
| `sm_play_item_1` … `sm_play_item_10` | Tocar diretamente os itens `#1` a `#10` da lista da cena |

---

## 4. Schemas de Persistência JSON

### 4.1 Playlist Export/Import (`.json`)

Gerado por `sm_playlist_export_to_file()` e lido por `sm_playlist_import_from_file()`:

```json
[
  {
    "id": "uuid-item",
    "title": "Vinheta Principal",
    "file_path": "C:\\Videos\\vinheta.mp4",
    "volume_percent": 100.0,
    "loop": false,
    "scale_mode": 0,
    "end_behavior": 0,
    "stop_stream_on_end": false,
    "trim_in_ms": 0,
    "trim_out_ms": 0,
    "crossfade_ms": 500,
    "audio_gain_db": 0.0,
    "audio_norm_mode": 0,
    "audio_fade_out_ms": -1,
    "target_scene_on_end": "Cena Camera",
    "cue_remaining_ms": 3000,
    "cue_show_overlay": true,
    "use_custom_overlay": false,
    "overlay_visible": true,
    "overlay_is_local_file": false,
    "overlay_url": "",
    "overlay_local_file": ""
  }
]
```

Valores de enum:
- `scale_mode`: `0` = `FIT`, `1` = `COVER`, `2` = `STRETCH`
- `end_behavior`: `0` = `SM_END_FREEZE_LAST_FRAME` (Congelar), `1` = `SM_END_CLEAR_SCREEN` (Limpar)

Campos de Templates de Overlay por item (v1.4.6): `overlay_mode` (`Herdar` / `Template específico` / `Browser Source` / `Desativar`), `overlay_template_id` e `overlay_template_data` (slots → registros com subcampos, `links` opcionais, `links_enabled`, `active_entries`). A configuração global também mantém `overlay_templates` (templates cadastrados/importados). O schema detalhado está em [`docs/overlay-templates.md`](overlay-templates.md).

### 4.2 Configuração Global (`stream-media-config.json`)

Salva em `%APPDATA%\obs-studio\plugin_config\stream-media-plugin\stream-media-config.json`:

```json
{
  "drop_mode": 0,
  "preview_drop_action": 1,
  "prefer_stream_media": true,
  "safety_strict_mode": true,
  "audio_normalize_enabled": false,
  "audio_target_lufs": -16.0,
  "audio_max_gain_db": 12.0,
  "audio_fade_out_ms": 250
}
```

- `drop_mode`: `0` = `SM_DROP_MODE_STREAM_MEDIA_DEFAULT`, `1` = `SM_DROP_MODE_PRESERVE_OBS`, `2` = `SM_DROP_MODE_ASK`
- `preview_drop_action`: `0` = `SM_PREVIEW_DROP_ADD_AND_PLAY`, `1` = `SM_PREVIEW_DROP_ADD_ONLY` (**padrão**)
