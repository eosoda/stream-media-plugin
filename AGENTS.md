# AGENTS.md — StreamMedia Engine (`stream-media-plugin`)

Standalone OBS Studio 31+ C++20/Qt6 plugin implementing a composite video player + transparent Browser Layer + scene Media Deck dock + OBS WebSocket 5.x vendor.

## Identity & Scope

- **Product name:** `StreamMedia Engine`
- **OBS source display name:** `StreamMedia`
- **OBS internal source ID:** `stream_media` (`SM_SOURCE_ID`)
- **OBS WebSocket vendor:** `stream_media` (`SM_VENDOR_NAME`)
- **Symbol prefix:** `sm_` inside `namespace sm`
- **Plugin boundary:** Implement all behavior inside this plugin. Keep OBS Studio binaries, installation files, and upstream sources untouched.

## Non-Negotiable Invariants

1. **OBS source flags (`src/stream-media.cpp` -> `sm_register_source`)**:
   Register `stream_media` with `OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CONTROLLABLE_MEDIA` and `info.icon_type = OBS_ICON_TYPE_MEDIA`. Keep `OBS_SOURCE_COMPOSITE` omitted because `libobs` rejects sources combining `OBS_SOURCE_COMPOSITE` and `OBS_SOURCE_AUDIO`, and `OBS_SOURCE_AUDIO` is required so `StreamMedia` appears natively in OBS's Audio Mixer (with fader, mute, filters, tracks 1–6, and Advanced Audio Properties / Audio Monitoring) using zero-copy `obs_source_output_audio()` from internal audio capture callbacks. Keep `OBS_SOURCE_DO_NOT_DUPLICATE` so OBS Studio Mode transitions share the single source instance instead of cloning it.
2. **Studio Mode (`Modo Estúdio`) scene targeting**:
   When `obs_frontend_preview_program_mode_active()` is true, resolve the editable scene via `obs_frontend_get_current_preview_scene()` (falling back to `obs_frontend_get_current_scene()`). Transition to Program only on explicit user action (`PGM` / `→ Program` -> `obs_frontend_preview_program_trigger_transition()`).
3. **Non-disruptive add and configure**:
   Adding, dropping, or saving edits on playlist items (`play_now == false`) must leave any currently playing video and Browser Layer undisturbed. Keep `"video_autoplay"` and `"video_restart_on_activate"` defaults at `false` in `sm_settings_apply_defaults`, and keep `preview_drop_action` default at `SM_PREVIEW_DROP_ADD_ONLY`. Always pass `"restart_on_activate": false` to private `ffmpeg_source` children.
4. **Browser/Video layer independence**:
   Hiding, showing, or reloading the Browser Layer must never pause or restart video playback; pausing or ending video playback must never freeze HTML animations.
5. **Stream-stop safety**:
   `Stop Stream` automation only fires on a natural video end while streaming is active, once per playback, and never on pause, manual stop, restart, loop, or local recording. End-of-video priority is strictly `Stop Stream > Switch Scene > Sequential Next`.
6. **Build & test discipline**:
   The `windows-x64` OBS target compiles with MSVC `/WX` (warnings as errors). Guard all OBS/Qt calls with `#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)` (and `SM_HAS_QT` / `SM_HAS_FRONTEND`) so all 6 standalone CTest targets build without OBS or Qt headers.
7. **Qt / OBS `Yami` Dock UI**:
   Keep Qt classes inside `.cpp` files (no `Q_OBJECT` in headers). Render compact icon buttons with `make_dock_icon()` (`QPainter` vector `QIcon`) and explicit `padding: 0px; margin: 0px; min-width: 0px;` to prevent `Yami` stylesheet clipping. For compact **text** buttons inside `QHBoxLayout`, always use `configure_compact_text_btn()` / `fit_text_button_width()` (`margin: 0px;` + `QFontMetrics` `setMinimumWidth`) and `sm_flow_layout_t` for wrapping chip bars. Escape literal `&` as `&&` in `QGroupBox` locale strings.
8. **Local-only CI/release policy (GitHub Actions free-tier quota)**:
   Keep commit `b91ab31`'s decision: do **not** create or restore GitHub Actions workflows, CodeQL, or Dependabot in this private repository (`eosoda/stream-media-plugin`). Perform all builds, tests, and GitHub Release uploads locally (`build-windows.ps1` + `gh release create`). If a temporary workflow is ever explicitly requested: use manual `workflow_dispatch` only (never simultaneous `push` on `main` + tag), set `retention-days: 3` (max `7`) on every `upload-artifact` (never the 90-day default), avoid heavy caches, and avoid Windows (`2x`) / macOS (`10x`) runners.

## Verification Command

Before concluding any code or installer change, run from repository root:

```powershell
# Full verification: 6/6 CTest suites + OBS x64 DLL (/WX) + Inno Setup installer
powershell -ExecutionPolicy Bypass -File ".\build-windows.ps1" -Mode all -Configuration RelWithDebInfo
```

Use `-Mode tests` for fast unit-test iteration or `-Mode installer` when only `installer/` or `scripts/` changed. Done means `6/6` CTest suites pass, zero compiler warnings under `/WX`, and expected artifacts exist under `release/`.

## Context Pointers (`docs/`)

Read only the document matching your current branch of work:

- **Modifying engine modules, double-buffering, GPU crossfade, audio mix, threading, or Studio Mode flow** → read [`docs/architecture.md`](docs/architecture.md)
- **Checking naming, OBS/libobs gotchas, Qt6/Yami UI rules, `/WX` portability, or review checklist** → read [`docs/standards.md`](docs/standards.md)
- **Changing WebSocket 5.x commands/events, Browser Layer JS events, OBS Hotkeys, or JSON schemas** → read [`docs/api-and-integrations.md`](docs/api-and-integrations.md)
- **Creating, cloning, or validating Overlay Templates (GC / Lower Thirds) and `sm-template-manifest` schemas** → read [`docs/overlay-templates.md`](docs/overlay-templates.md)
- **Editing CMake presets, `build-windows.ps1`, Inno Setup installer, upgrade detection, Authenticode signing, or local release policy** → read [`docs/build-packaging-and-ci.md`](docs/build-packaging-and-ci.md)
- **Reviewing release history and shipped features (v1.0.0 → v1.7.4)** → read [`docs/changelog.md`](docs/changelog.md)
