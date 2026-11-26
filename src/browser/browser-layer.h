/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

class sm_audio_mixer_t;

struct sm_browser_status_t {
	bool available = false;
	bool enabled = true;
	bool visible = true;
	sm_overlay_mode_t overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
	std::string template_id;
	bool is_local_file = false;
	std::string url;
	std::string local_file;
	bool auto_resolution = true;
	uint32_t width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t height = SM_DEFAULT_CANVAS_HEIGHT;
	bool transparent = true;
	int fps = 30;
	bool audio_enabled = false;
	uint64_t reload_count = 0;
	std::string css;
};

struct sm_browser_js_event_t {
	std::string item_id;
	std::string title;
	std::string file_path;
	std::string state;
	int64_t position_ms = 0;
	int64_t duration_ms = 0;
	int64_t remaining_ms = 0;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	bool loop = false;
	std::string note;
	int color_tag = 0;
	std::string color_hex;
	bool in_program = false;
	std::string next_title;
};

std::string sm_browser_build_css(bool transparent);
bool sm_browser_looks_like_url(const std::string &value);
std::string sm_browser_build_js_event_json(const sm_browser_js_event_t &payload);

class sm_browser_layer_t {
public:
	sm_browser_layer_t() = default;
	~sm_browser_layer_t();

	sm_browser_layer_t(const sm_browser_layer_t &) = delete;
	sm_browser_layer_t &operator=(const sm_browser_layer_t &) = delete;

	void set_on_state_changed(std::function<void(const sm_browser_status_t &)> cb);
	void set_audio_mixer(sm_audio_mixer_t *mixer) { audio_mixer_ = mixer; }

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	bool initialize(obs_source_t *owner);
	void shutdown();
	obs_source_t *child_source() const;
	void on_owner_activate(bool active);
	void on_owner_show(bool showing);
#endif

	void apply_settings(const sm_browser_settings_t &settings);
	void sync_canvas_size(uint32_t canvas_width, uint32_t canvas_height);

	void set_enabled(bool enabled);
	void set_visible(bool visible);
	void set_url(const std::string &url_or_path, bool force_local_file = false);
	void set_local_file(const std::string &local_file);
	bool reload();
	bool dispatch_js_event(const std::string &event_name, const std::string &json_payload);

	sm_browser_status_t get_status() const;
	uint32_t effective_width() const;
	uint32_t effective_height() const;
	uint64_t dispatched_event_count() const;
	uint64_t content_generation() const;
	std::string last_dispatched_event_name() const;
	std::string last_dispatched_event_payload() const;

private:
	sm_browser_status_t build_status_snapshot_locked() const;
	void notify_changed_locked();

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	void sync_obs_child_locked();
	void sync_audio_capture_locked();
	static void on_obs_browser_audio_capture(void *param, obs_source_t *source, const struct audio_data *audio_data,
						 bool muted);
#endif

	mutable std::recursive_mutex mutex_;
	sm_browser_settings_t settings_;
	uint32_t canvas_width_ = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t canvas_height_ = SM_DEFAULT_CANVAS_HEIGHT;
	uint64_t reload_count_ = 0;
	uint64_t content_generation_ = 0;
	uint64_t dispatched_event_count_ = 0;
	std::string last_event_name_;
	std::string last_event_payload_;
	bool available_ = true;
	sm_audio_mixer_t *audio_mixer_ = nullptr;
	std::function<void(const sm_browser_status_t &)> on_state_changed_;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *owner_ = nullptr;
	obs_source_t *child_ = nullptr;
	std::atomic<bool> owner_active_{false};
	std::atomic<bool> owner_showing_{false};
	bool audio_capture_connected_ = false;
#endif
};

} // namespace sm
