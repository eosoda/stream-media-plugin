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

enum class sm_playback_state_t : int {
	SM_MEDIA_STATE_NONE = 0,
	SM_MEDIA_STATE_OPENING = 1,
	SM_MEDIA_STATE_PLAYING = 2,
	SM_MEDIA_STATE_PAUSED = 3,
	SM_MEDIA_STATE_STOPPED = 4,
	SM_MEDIA_STATE_ENDED = 5,
	SM_MEDIA_STATE_ERROR = 6,
};

const char *sm_playback_state_to_string(sm_playback_state_t state);

struct sm_video_validation_t {
	bool valid = false;
	std::string error_message;
};

struct sm_trim_eval_t {
	int64_t effective_start_ms = 0;
	int64_t effective_end_ms = 0;
	int64_t effective_remaining_ms = 0;
	bool should_seek_to_in = false;
	bool should_loop_to_in = false;
	bool should_end_at_out = false;
};

struct sm_video_status_t {
	std::string file_path;
	sm_item_type_t item_type = sm_item_type_t::SM_ITEM_VIDEO;
	sm_playback_state_t state = sm_playback_state_t::SM_MEDIA_STATE_NONE;
	int64_t duration_ms = 0;
	int64_t position_ms = 0;
	int64_t still_duration_ms = 0;
	int speed_percent = 100;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	double volume_percent = 100.0;
	bool looping = false;
	bool autoplay = true;
	bool restart_on_activate = true;
	sm_scale_mode_t scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int crossfade_ms = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	std::string error_message;
};

struct sm_video_callbacks_t {
	std::function<void(sm_playback_state_t, const sm_video_status_t &)> on_state_changed;
	std::function<void(const sm_video_status_t &)> on_natural_end;
	std::function<void(const std::string &)> on_error;
};

bool sm_video_is_supported_extension(const std::string &file_path);
sm_video_validation_t sm_video_validate_file(const std::string &file_path, bool check_disk_exists = true);
sm_video_validation_t sm_video_validate_media_file(const std::string &file_path, bool check_disk_exists = true);
sm_trim_eval_t sm_video_evaluate_trim(int64_t position_ms, int64_t duration_ms, int64_t trim_in_ms,
				      int64_t trim_out_ms, bool loop);
bool sm_video_slot_needs_fresh_source(bool force_reopen, const std::string &current_loaded_file,
				      const std::string &target_file);

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
struct sm_video_render_snapshot_t {
	obs_source_t *video_child = nullptr;
	obs_source_t *fading_child = nullptr;
	uint32_t video_width = 0;
	uint32_t video_height = 0;
	uint32_t fading_width = 0;
	uint32_t fading_height = 0;
	sm_scale_mode_t fading_scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	float transition_alpha = 1.0f;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	sm_playback_state_t state = sm_playback_state_t::SM_MEDIA_STATE_NONE;

	sm_video_render_snapshot_t() = default;
	~sm_video_render_snapshot_t()
	{
		if (video_child)
			obs_source_release(video_child);
		if (fading_child)
			obs_source_release(fading_child);
	}
	sm_video_render_snapshot_t(const sm_video_render_snapshot_t &) = delete;
	sm_video_render_snapshot_t &operator=(const sm_video_render_snapshot_t &) = delete;
	sm_video_render_snapshot_t(sm_video_render_snapshot_t &&other) noexcept
		: video_child(other.video_child),
		  fading_child(other.fading_child),
		  video_width(other.video_width),
		  video_height(other.video_height),
		  fading_width(other.fading_width),
		  fading_height(other.fading_height),
		  fading_scale_mode(other.fading_scale_mode),
		  transition_alpha(other.transition_alpha),
		  transition_type(other.transition_type),
		  state(other.state)
	{
		other.video_child = nullptr;
		other.fading_child = nullptr;
	}
	sm_video_render_snapshot_t &operator=(sm_video_render_snapshot_t &&other) noexcept
	{
		if (this != &other) {
			if (video_child)
				obs_source_release(video_child);
			if (fading_child)
				obs_source_release(fading_child);
			video_child = other.video_child;
			fading_child = other.fading_child;
			video_width = other.video_width;
			video_height = other.video_height;
			fading_width = other.fading_width;
			fading_height = other.fading_height;
			fading_scale_mode = other.fading_scale_mode;
			transition_alpha = other.transition_alpha;
			transition_type = other.transition_type;
			state = other.state;
			other.video_child = nullptr;
			other.fading_child = nullptr;
		}
		return *this;
	}
};
#endif

class sm_video_engine_t {
public:
	sm_video_engine_t() = default;
	~sm_video_engine_t();

	sm_video_engine_t(const sm_video_engine_t &) = delete;
	sm_video_engine_t &operator=(const sm_video_engine_t &) = delete;

	void set_callbacks(sm_video_callbacks_t callbacks);
	void set_check_disk_exists(bool check_disk);
	void set_audio_mixer(sm_audio_mixer_t *mixer) { audio_mixer_ = mixer; }

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	bool initialize(obs_source_t *owner);
	void shutdown();
	obs_source_t *child_source() const;
	obs_source_t *fading_child_source() const;
	sm_video_render_snapshot_t capture_render_snapshot() const;
	void enum_child_sources(obs_source_t *owner, obs_source_enum_proc_t callback, void *param) const;
#endif

	bool on_owner_activate(bool active);
	bool on_owner_show(bool showing);
	bool is_owner_active() const;
	bool is_owner_showing() const;

	void tick(float seconds);
	void apply_settings(const sm_video_settings_t &settings, bool force_restart = false);
	bool set_file(const std::string &file_path);
	bool preload_next(const sm_video_settings_t &next_settings);
	void clear_preloaded();
	std::string preloaded_file_path() const;
	bool play();
	bool pause();
	bool stop();
	bool restart();
	bool seek(int64_t position_ms);
	void set_pending_start_seek_ms(int64_t ms);
	void set_volume(double volume_percent);
	void set_audio_monitoring(sm_audio_monitoring_t mode);
	void trigger_audio_fade_in(int duration_ms);
	void set_loop(bool looping);
	void set_end_behavior(sm_end_behavior_t behavior);
	void set_scale_mode(sm_scale_mode_t mode);
	void set_speed_percent(int speed_percent);
	void set_audio_fade_out_ms(int fade_out_ms);
	void set_scene_leave_action(sm_scene_leave_action_t action);
	sm_scene_leave_action_t scene_leave_action() const;

	float transition_alpha() const;
	sm_transition_type_t transition_type() const;
	sm_scale_mode_t fading_scale_mode() const;
	uint32_t fading_video_width() const;
	uint32_t fading_video_height() const;

	sm_video_status_t get_status() const;
	uint32_t video_width() const;
	uint32_t video_height() const;
	float consume_captured_peak_level();

	// Deterministic helpers for unit tests / standalone simulation
	void set_media_dimensions_for_test(uint32_t w, uint32_t h, int64_t duration_ms);
	void set_position_for_test(int64_t position_ms);
	void simulate_natural_end_for_test();

private:
	struct state_change_dispatch_t {
		std::function<void(sm_playback_state_t, const sm_video_status_t &)> cb;
		sm_playback_state_t state = sm_playback_state_t::SM_MEDIA_STATE_NONE;
		sm_video_status_t snapshot;
		bool pending = false;
	};

	sm_video_status_t build_status_snapshot_locked() const;
	state_change_dispatch_t prepare_state_change_locked(sm_playback_state_t new_state, const std::string &err = "");
	static void dispatch_state_change(const state_change_dispatch_t &d);
	void handle_media_ended_event();
	int effective_fade_out_ms_locked() const;
	void cancel_stop_fade_locked();

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	struct slot_signal_ctx_t {
		sm_video_engine_t *engine = nullptr;
		int slot = 0;
	};
	struct retired_slot_t {
		obs_source_t *slot = nullptr;
		obs_source_t *owner = nullptr;
		bool was_showing = false;
		bool was_active = false;
	};
	static void release_retired_slot(retired_slot_t &retired);

	obs_source_t *create_ffmpeg_child_locked(const sm_video_settings_t &cfg);
	obs_source_t *create_image_child_locked(const std::string &file_path);
	obs_source_t *slot_source_locked(int slot) const;
	void sync_obs_slot_settings_locked(int slot_idx, const sm_video_settings_t &cfg, bool force_reopen = true,
					   retired_slot_t *out_retired = nullptr);
	void sync_image_slot_settings_locked(int slot, const std::string &file_path);
	void connect_slot_signals_locked(int slot);
	void disconnect_slot_signals_locked(int slot);
	static void on_obs_media_started(void *data, calldata_t *cd);
	static void on_obs_media_play(void *data, calldata_t *cd);
	static void on_obs_media_pause(void *data, calldata_t *cd);
	static void on_obs_media_restart(void *data, calldata_t *cd);
	static void on_obs_media_stopped(void *data, calldata_t *cd);
	static void on_obs_media_ended(void *data, calldata_t *cd);
	static void on_obs_audio_capture(void *param, obs_source_t *source, const struct audio_data *audio_data,
					 bool muted);
	sm_playback_state_t query_obs_state_locked() const;
	void commit_pending_slot_locked();
#endif

	mutable std::recursive_mutex mutex_;
	sm_video_settings_t settings_;
	sm_scene_leave_action_t scene_leave_action_ = sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL;
	sm_video_callbacks_t callbacks_;
	bool check_disk_exists_ = true;

	sm_playback_state_t state_ = sm_playback_state_t::SM_MEDIA_STATE_NONE;
	int64_t duration_ms_ = 0;
	int64_t position_ms_ = 0;
	double still_elapsed_ms_ = 0.0;
	uint32_t width_ = 0;
	uint32_t height_ = 0;
	std::string last_error_;

	bool manual_stop_pending_ = false;
	bool restart_pending_ = false;
	bool natural_end_fired_ = false;
	bool trim_ended_ = false;
	bool stop_fade_active_ = false;
	double stop_fade_elapsed_ms_ = 0.0;
	int stop_fade_duration_ms_ = 0;

	// Double-buffer & GPU transition state (shared seamlessly across video & still slots)
	int active_slot_ = 0;
	std::atomic<int> active_slot_atomic_{0};
	std::atomic<int> fading_slot_atomic_{-1};
	std::atomic<float> transition_alpha_atomic_{1.0f};
	std::atomic<bool> active_is_image_atomic_{false};
	sm_audio_mixer_t *audio_mixer_ = nullptr;
	bool slot_is_image_[2]{false, false};
	int pending_slot_ = -1;
	int fading_slot_ = -1;
	int preloaded_slot_ = -1;
	bool preloaded_is_image_ = false;
	std::string preloaded_file_path_;
	int64_t preloaded_trim_in_ms_ = 0;
	int preloaded_speed_percent_ = 100;
	sm_end_behavior_t preloaded_end_behavior_ = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	double preloaded_ready_ms_ = 0.0;
	float transition_alpha_ = 1.0f;
	sm_transition_type_t active_transition_type_ = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	sm_transition_type_t pending_transition_type_ = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	double transition_elapsed_ms_ = 0.0;
	int transition_duration_ms_ = 0;
	int pending_crossfade_ms_ = 0;
	double pending_wait_ms_ = 0.0;
	sm_scale_mode_t fading_scale_mode_ = sm_scale_mode_t::SM_SCALE_FIT;
	bool trim_initial_seek_done_ = false;
	int64_t pending_start_seek_ms_ = -1;
	std::atomic<float> captured_peak_level_{0.0f};
	std::atomic<uint32_t> audio_fade_total_frames_{0};
	std::atomic<uint32_t> audio_fade_remaining_frames_{0};
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	float audio_fade_buf_[MAX_AV_PLANES][AUDIO_OUTPUT_FRAMES]{};
#endif

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *owner_ = nullptr;
	obs_source_t *slots_[2]{nullptr, nullptr};
	obs_source_t *image_slots_[2]{nullptr, nullptr};
	std::string slot_loaded_file_[2];
	std::string image_slot_loaded_file_[2];
	bool slot_signals_connected_[2]{false, false};
	slot_signal_ctx_t slot_ctx_[2]{};
	std::atomic<bool> owner_active_{false};
	std::atomic<bool> owner_showing_{false};
#else
	std::atomic<bool> owner_active_{true};
	std::atomic<bool> owner_showing_{true};
#endif
};

} // namespace sm
