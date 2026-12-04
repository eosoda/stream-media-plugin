# Padrões de Engenharia e Diretrizes de Revisão — StreamMedia Engine

Este guia consolida as convenções obrigatórias, armadilhas conhecidas do OBS Studio / Qt6 / MSVC e o checklist de revisão humana ou por agentes antes de aprovar qualquer alteração.

---

## 1. Identidade e Nomenclatura

| Elemento | Padrão Obrigatório |
|---|---|
| Nome do produto (docs / instalador / módulo) | `StreamMedia Engine` |
| Nome exibido da fonte na UI do OBS | `StreamMedia` |
| Identificador interno da fonte OBS | `stream_media` (`SM_SOURCE_ID`) |
| Vendor no OBS WebSocket 5.x | `stream_media` (`SM_VENDOR_NAME`) |
| ID interno da Dock Qt | `stream_media_dock` (`SM_DOCK_ID`) |
| Namespace e prefixo de símbolos C++ | `namespace sm`, prefixo `sm_` |
| Nome do repositório / pacote | `stream-media-plugin` |

---

## 2. Regras Críticas do OBS / `libobs`

1. **Proibição de `OBS_SOURCE_COMPOSITE | OBS_SOURCE_AUDIO`**:
   - Em `libobs/obs-module.c`, `obs_register_source_s` aborta o registro se ambas as flags estiverem setadas (`Composite sources cannot be audio sources`).
   - O `StreamMedia` usa `OBS_SOURCE_AUDIO` (sem `OBS_SOURCE_COMPOSITE`) com encaminhamento `obs_source_output_audio()` a partir dos callbacks de captura dos filhos privados, garantindo presença nativa no **Audio Mixer** do OBS (volume, mudo, faixas 1–6, filtros e Propriedades de Áudio Avançadas / Monitoramento).
2. **`OBS_SOURCE_DO_NOT_DUPLICATE` obrigatório**:
   - Sem essa flag, o Modo Estúdio pode duplicar a fonte `stream_media` ao transicionar, gerando colisões de `instance_uuid` e reinício de reprodução.
3. **Nunca passar `restart_on_activate = true` ao `ffmpeg_source` privado**:
   - O `obs-ffmpeg` ignora `ffmpeg_source_start` quando `active == false` (cena em Prévia no Modo Estúdio) e para a mídia em `deactivate` quando `restart_on_activate == true`.
   - O controle de `restart_on_activate` pertence exclusivamente ao `sm_video_engine_t` (com padrão `false` em `sm_settings_apply_defaults`).
4. **Resolução de cena compatível com Modo Estúdio**:
   - Sempre usar `obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene() : obs_frontend_get_current_scene()` (com fallback para `obs_frontend_get_current_scene()`) ao localizar/criar fontes ou editar a playlist da cena.
   - Sempre liberar referências retornadas por `obs_frontend_get_current_*scene()`, `obs_source_get_ref()` e `obs_source_get_settings()`.
5. **Não interferir na reprodução ativa**:
   - Adicionar vídeos (`+ Adicionar` ou Drag & Drop) nunca deve iniciar reprodução automaticamente quando já existe mídia tocando/pausada ou quando o Modo Estúdio está ativo.
   - Salvar edições no modal de item (`play_now == false`) ou clicar OK nas Propriedades nativas do OBS nunca deve reiniciar o vídeo nem recarregar o Browser Layer se os campos efetivos não mudaram.

---

## 3. Regras de UI Qt6 no OBS Studio

1. **Compatibilidade com o tema `Yami` (QSS global do OBS)**:
   - O tema padrão do OBS aplica `padding` horizontal (`12–16px`), `margin` e `min-width` globais em `QPushButton`. Botões compactos sem override de estilo ficam grandes demais ou cortam texto quando esmagados em um `QHBoxLayout`.
   - **Padrão obrigatório**:
     - Botões de ícone: usar `make_dock_icon()` (`QPainter` em `QPixmap` HiDPI) + `make_compact_icon_btn_style()` (`padding: 0px; margin: 0px; min-width: 0px; min-height: 0px;`).
     - Botões de texto compacto (`22–28 px`): usar `configure_compact_text_btn()` / `fit_text_button_width()` + `make_compact_text_btn_style()` (sempre com `margin: 0px;` explícito e largura mínima calculada via `QFontMetrics`), evitando QSS inline apenas com `min-width: 0px;`.
     - Barras dinâmicas de chips em docks estreitas: usar `sm_flow_layout_t` (definido em `src/ui/theme.{h,cpp}`) com quebra automática de linha.
2. **Escape de `&` em `QGroupBox` e botões**:
   - O Qt interpreta `&` simples como mnemônico de teclado. Em `data/locale/*.ini`, usar `&&` em títulos de `QGroupBox` (ex.: `DropMode="Drag && Drop settings"`).
3. **Sem `Q_OBJECT` em headers**:
   - Manter widgets Qt (`sm_playlist_item_dialog_t`, `sm_playlist_row_widget_t`, `sm_preview_event_filter_t`, `sm_drop_dock_widget_t`, `sm_cue_preview_panel_t`) confinados em `.cpp` (`src/ui/`, `src/dragdrop/`, `src/preview/`) usando conexões por lambda para manter o `AUTOMOC` simples e compatível com `SM_STANDALONE_TESTS`.
4. **Traduções sincronizadas**:
   - Toda nova chave de interface deve ser adicionada simultaneamente em `data/locale/pt-BR.ini` e `data/locale/en-US.ini`.

---

## 4. Regras de Compilação C++20 (`/WX`) e Testes Standalone

1. **Zero avisos (`/WX`)**:
   - O preset `windows-x64` ativa `CMAKE_COMPILE_WARNING_AS_ERROR=ON`.
   - Evitar conversões implícitas entre `int64_t`, `size_t`, `double`, `float` e `int` — usar `static_cast<...>` explícito.
   - Evitar funções inseguras da CRT (`sscanf`, `sprintf`, `strcpy`) que geram avisos `C4996` no MSVC; preferir `std::string`, `std::to_string`, `std::snprintf` (sempre com string literal de formato) ou parsers C++.
2. **Isolamento para testes standalone (`SM_STANDALONE_TESTS`)**:
   - Todo código que referencia tipos/funções do OBS (`obs_source_t`, `obs_data_t`, `obs_frontend_*`) ou do Qt (`QWidget`, `QPainter`) deve ficar sob `#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)` (e `SM_HAS_QT` / `SM_HAS_FRONTEND`).
   - Manter a lógica pura (cálculo de transformação, plano de composição, decisão de automação, avaliação de Trim, envelope de fade/pico de áudio, serialização JSON, filtro de extensões) testável fora do OBS.

---

## 5. Checklist de Revisão (Humano e Agente)

Antes de finalizar uma alteração ou abrir PR, verificar todos os itens abaixo:

- [ ] Nenhuma modificação em arquivos internos ou binários do OBS Studio.
- [ ] `sm_register_source()` mantém `OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE` e **não** inclui `OBS_SOURCE_COMPOSITE`.
- [ ] Alterações de cena/UI respeitam Modo Estúdio (`obs_frontend_get_current_preview_scene()` vs transição explícita ao Program).
- [ ] Adicionar/configurar um vídeo não interrompe um vídeo em reprodução.
- [ ] Novos botões/labels têm chaves em `data/locale/pt-BR.ini` e `data/locale/en-US.ini`, e botões compactos usam `make_dock_icon()` + `margin: 0px;` (ou `configure_compact_text_btn()` para texto).
- [ ] Toda nova lógica de negócio possui cobertura nas suítes em `tests/`.
- [ ] `.\build-windows.ps1 -Mode all -Configuration RelWithDebInfo` concluiu com código `0`, **6/6** testes aprovados no CTest, zero avisos na DLL e instalador `.exe` gerado.
