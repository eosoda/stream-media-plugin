/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <cstdint>
#include <functional>
#include <string>

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
class QWidget;
#endif

namespace sm {

// Pure audio routing policy for the isolated Cue Preview player.
// Safety invariant: audio_mixers is ALWAYS 0 so cue preview audio can NEVER
// reach OBS stream/recording tracks 1-6.
struct sm_cue_audio_config_t {
	uint32_t audio_mixers = 0;
	bool muted = true;
	bool monitor_only = false;
	float volume_scalar = 1.0f;
};

sm_cue_audio_config_t sm_cue_compute_audio_config(bool monitor_enabled, int volume_percent = 100);
int sm_cue_compute_canvas_height_16_9(int available_width);

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

// Self-contained, reversible Cue Preview Monitor panel for the StreamMedia Dock.
// Renders an isolated private ffmpeg_source or image_source via obs_display_create()
// without touching the live Program StreamMedia source or OBS Audio Mixer.
class sm_cue_preview_panel_t {
public:
	explicit sm_cue_preview_panel_t(QWidget *parent = nullptr);
	~sm_cue_preview_panel_t();

	sm_cue_preview_panel_t(const sm_cue_preview_panel_t &) = delete;
	sm_cue_preview_panel_t &operator=(const sm_cue_preview_panel_t &) = delete;

	QWidget *widget() const;

	void set_on_take_callback(std::function<void(const std::string &item_id)> cb);
	void set_on_take_at_callback(std::function<void(const std::string &item_id, int64_t position_ms)> cb);
	void load_item(const sm_playlist_item_t &item, const sm_browser_settings_t *source_browser = nullptr);
	void clear_and_hide();
	void shutdown();
	bool is_open() const;
	void refresh_theme();

private:
	struct impl_t;
	impl_t *impl_ = nullptr;
};

// Reusable on-demand GPU preview player for the Item Editor's Trim/Cue tab.
// Uses the same mixers == 0 safety invariant (muted by default, optional headphone monitor).
class sm_trim_preview_panel_t {
public:
	explicit sm_trim_preview_panel_t(QWidget *parent = nullptr);
	~sm_trim_preview_panel_t();

	sm_trim_preview_panel_t(const sm_trim_preview_panel_t &) = delete;
	sm_trim_preview_panel_t &operator=(const sm_trim_preview_panel_t &) = delete;

	QWidget *widget() const;

	void set_on_mark_in(std::function<void(int64_t pos_ms)> cb);
	void set_on_mark_out(std::function<void(int64_t pos_ms)> cb);
	void set_on_duration_known(std::function<void(int64_t duration_ms)> cb);

	void load_file(const std::string &file_path, int64_t trim_in_ms, int64_t trim_out_ms,
		       int64_t cue_remaining_ms = 0, const sm_playlist_item_t *overlay_item = nullptr,
		       const sm_browser_settings_t *source_browser = nullptr);
	void set_overlay_preview(const sm_playlist_item_t *overlay_item,
				 const sm_browser_settings_t *source_browser = nullptr);
	void update_trim_bounds(int64_t trim_in_ms, int64_t trim_out_ms, int64_t cue_remaining_ms = 0);
	void test_trim_segment();
	void jump_to_in();
	void jump_to_cue();
	void jump_to_out_preview();
	void stop_and_release();
	void refresh_theme();

private:
	struct impl_t;
	impl_t *impl_ = nullptr;
};

#endif

} // namespace sm
