/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "video/video-engine.h"
#include "audio/audio-loudness.h"
#include "audio/audio-mixer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <media-io/audio-io.h>
#include <obs-module.h>
#endif

namespace sm {

namespace {

std::string lower_extension(const std::string &path)
{
	const std::filesystem::path p = sm_path_from_utf8(path);
	std::string ext = sm_path_to_utf8(p.extension());
	std::transform(ext.begin(), ext.end(), ext.begin(),
		       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return ext;
}

} // namespace

const char *sm_playback_state_to_string(sm_playback_state_t state)
{
	switch (state) {
	case sm_playback_state_t::SM_MEDIA_STATE_OPENING:
		return "OPENING";
	case sm_playback_state_t::SM_MEDIA_STATE_PLAYING:
		return "PLAYING";
	case sm_playback_state_t::SM_MEDIA_STATE_PAUSED:
		return "PAUSED";
	case sm_playback_state_t::SM_MEDIA_STATE_STOPPED:
		return "STOPPED";
	case sm_playback_state_t::SM_MEDIA_STATE_ENDED:
		return "ENDED";
	case sm_playback_state_t::SM_MEDIA_STATE_ERROR:
		return "ERROR";
	case sm_playback_state_t::SM_MEDIA_STATE_NONE:
	default:
		return "NONE";
	}
}

bool sm_video_is_supported_extension(const std::string &file_path)
{
	if (file_path.empty())
		return false;
	static constexpr std::array<const char *, 11> kSupportedExts = {
		".mp4", ".mov", ".mkv", ".avi", ".mpeg", ".mpg", ".webm", ".flv", ".m4v", ".ts", ".wmv",
	};
	const std::string ext = lower_extension(file_path);
	return std::find(kSupportedExts.begin(), kSupportedExts.end(), ext) != kSupportedExts.end();
}

sm_video_validation_t sm_video_validate_file(const std::string &file_path, bool check_disk_exists)
{
	if (file_path.empty())
		return {false, "Nenhum arquivo de vídeo selecionado."};

	if (!sm_video_is_supported_extension(file_path)) {
		return {false, "Formato de arquivo incompatível para o Video Engine: " + file_path};
	}

	if (check_disk_exists) {
		std::error_code ec;
		const std::filesystem::path p = sm_path_from_utf8(file_path);
		if (!std::filesystem::exists(p, ec) || ec)
			return {false, "Arquivo de vídeo não encontrado: " + file_path};
		if (!std::filesystem::is_regular_file(p, ec) || ec)
			return {false, "O caminho informado não é um arquivo regular: " + file_path};
	}

	return {true, ""};
}

sm_video_validation_t sm_video_validate_media_file(const std::string &file_path, bool check_disk_exists)
{
	if (file_path.empty())
		return {false, "Nenhum arquivo de mídia selecionado."};

	if (!sm_video_is_supported_extension(file_path) && !sm_is_supported_image_extension(file_path)) {
		return {false, "Formato de arquivo incompatível: " + file_path};
	}

	if (check_disk_exists) {
		std::error_code ec;
		const std::filesystem::path p = sm_path_from_utf8(file_path);
		if (!std::filesystem::exists(p, ec) || ec)
			return {false, "Arquivo de mídia não encontrado: " + file_path};
		if (!std::filesystem::is_regular_file(p, ec) || ec)
			return {false, "O caminho informado não é um arquivo regular: " + file_path};
	}

	return {true, ""};
}

sm_trim_eval_t sm_video_evaluate_trim(int64_t position_ms, int64_t duration_ms, int64_t trim_in_ms,
				      int64_t trim_out_ms, bool loop)
{
	sm_trim_eval_t eval;
	int64_t start = std::max<int64_t>(0, trim_in_ms);
	if (duration_ms > 0)
		start = std::min(start, duration_ms);
	eval.effective_start_ms = start;

	int64_t end = duration_ms;
	if (trim_out_ms > start)
		end = (duration_ms > 0) ? std::min(trim_out_ms, duration_ms) : trim_out_ms;
	eval.effective_end_ms = end;
	eval.effective_remaining_ms = (end > position_ms) ? (end - position_ms) : 0;

	if (start > 0 && position_ms >= 0 && position_ms + 35 < start)
		eval.should_seek_to_in = true;

	if (trim_out_ms > start && end > start && position_ms >= end) {
		if (loop)
			eval.should_loop_to_in = true;
		else
			eval.should_end_at_out = true;
	}

	return eval;
}

bool sm_video_slot_needs_fresh_source(bool force_reopen, const std::string &current_loaded_file,
				      const std::string &target_file)
{
	return force_reopen && !target_file.empty() && !current_loaded_file.empty();
}

sm_video_engine_t::~sm_video_engine_t()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	shutdown();
#endif
}

void sm_video_engine_t::set_callbacks(sm_video_callbacks_t callbacks)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	callbacks_ = std::move(callbacks);
}

void sm_video_engine_t::set_check_disk_exists(bool check_disk)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	check_disk_exists_ = check_disk;
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

obs_source_t *sm_video_engine_t::create_ffmpeg_child_locked(const sm_video_settings_t &cfg)
{
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_bool(s, "looping", cfg.loop);
	obs_data_set_bool(s, "restart_on_activate", false);
	obs_data_set_bool(s, "clear_on_media_end", cfg.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_data_set_int(s, "speed_percent", sm_clamp_speed_percent(cfg.speed_percent));
	if (!cfg.file_path.empty() && !sm_is_supported_image_extension(cfg.file_path))
		obs_data_set_string(s, "local_file", cfg.file_path.c_str());

	obs_source_t *child = obs_source_create_private("ffmpeg_source", nullptr, s);
	obs_data_release(s);
	if (child)
		obs_source_set_volume(child, static_cast<float>(sm_clamp_volume_percent(cfg.volume_percent) / 100.0));
	return child;
}

obs_source_t *sm_video_engine_t::create_image_child_locked(const std::string &file_path)
{
	if (obs_get_source_output_flags("image_source") == 0)
		return nullptr;
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "file", file_path.c_str());
	obs_data_set_bool(s, "unload", false);
	obs_source_t *child = obs_source_create_private("image_source", nullptr, s);
	obs_data_release(s);
	return child;
}

obs_source_t *sm_video_engine_t::slot_source_locked(int slot) const
{
	if (slot < 0 || slot > 1)
		return nullptr;
	return slot_is_image_[slot] ? image_slots_[slot] : slots_[slot];
}

void sm_video_engine_t::sync_image_slot_settings_locked(int slot, const std::string &file_path)
{
	if (slot < 0 || slot > 1 || !image_slots_[slot])
		return;
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "file", file_path.c_str());
	obs_data_set_bool(s, "unload", false);
	obs_source_update(image_slots_[slot], s);
	obs_data_release(s);
	image_slot_loaded_file_[slot] = file_path;
}

bool sm_video_engine_t::initialize(obs_source_t *owner)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	owner_ = owner;
	if (slots_[0] && slots_[1])
		return true;

	if (obs_get_source_output_flags("ffmpeg_source") == 0) {
		last_error_ = "Dependência ausente: ffmpeg_source do OBS não está disponível.";
		state_ = sm_playback_state_t::SM_MEDIA_STATE_ERROR;
		blog(LOG_WARNING, "[StreamMedia] ffmpeg_source not available; video engine disabled");
		return false;
	}

	if (!slots_[0]) {
		slots_[0] = create_ffmpeg_child_locked(settings_);
		slot_loaded_file_[0] = sm_is_supported_image_extension(settings_.file_path) ? "" : settings_.file_path;
	}
	if (!slots_[1]) {
		sm_video_settings_t empty_cfg = settings_;
		empty_cfg.file_path.clear();
		slots_[1] = create_ffmpeg_child_locked(empty_cfg);
		slot_loaded_file_[1].clear();
	}
	if (!image_slots_[0]) {
		image_slots_[0] = create_image_child_locked("");
		image_slot_loaded_file_[0].clear();
	}
	if (!image_slots_[1]) {
		image_slots_[1] = create_image_child_locked("");
		image_slot_loaded_file_[1].clear();
	}

	if (!slots_[0]) {
		last_error_ = "Falha ao instanciar ffmpeg_source privado.";
		state_ = sm_playback_state_t::SM_MEDIA_STATE_ERROR;
		return false;
	}

	slot_ctx_[0] = {this, 0};
	slot_ctx_[1] = {this, 1};
	connect_slot_signals_locked(0);
	if (slots_[1])
		connect_slot_signals_locked(1);
	return true;
}

void sm_video_engine_t::shutdown()
{
	obs_source_t *to_release[4]{nullptr, nullptr, nullptr, nullptr};
	obs_source_t *owner = nullptr;
	bool active = false;
	bool showing = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		disconnect_slot_signals_locked(0);
		disconnect_slot_signals_locked(1);
		to_release[0] = slots_[0];
		to_release[1] = slots_[1];
		to_release[2] = image_slots_[0];
		to_release[3] = image_slots_[1];
		slots_[0] = nullptr;
		slots_[1] = nullptr;
		image_slots_[0] = nullptr;
		image_slots_[1] = nullptr;
		slot_loaded_file_[0].clear();
		slot_loaded_file_[1].clear();
		image_slot_loaded_file_[0].clear();
		image_slot_loaded_file_[1].clear();
		slot_is_image_[0] = false;
		slot_is_image_[1] = false;
		preloaded_slot_ = -1;
		preloaded_is_image_ = false;
		preloaded_file_path_.clear();
		preloaded_ready_ms_ = 0.0;
		owner = owner_;
		active = owner_active_;
		showing = owner_showing_;
	}
	for (obs_source_t *rel : to_release) {
		if (!rel)
			continue;
		if (showing)
			obs_source_dec_showing(rel);
		if (active && owner)
			obs_source_remove_active_child(owner, rel);
		obs_source_release(rel);
	}
}

obs_source_t *sm_video_engine_t::child_source() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return slot_source_locked(active_slot_);
}

obs_source_t *sm_video_engine_t::fading_child_source() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (fading_slot_ >= 0 && fading_slot_ < 2)
		return slot_source_locked(fading_slot_);
	return nullptr;
}

sm_video_render_snapshot_t sm_video_engine_t::capture_render_snapshot() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	sm_video_render_snapshot_t snap;
	obs_source_t *active_src = slot_source_locked(active_slot_);
	if (active_src) {
		snap.video_child = obs_source_get_ref(active_src);
		snap.video_width = obs_source_get_width(active_src);
		snap.video_height = obs_source_get_height(active_src);
	}
	obs_source_t *fading_src = slot_source_locked(fading_slot_);
	if (fading_src && transition_alpha_ < 1.0f) {
		snap.fading_child = obs_source_get_ref(fading_src);
		snap.fading_width = obs_source_get_width(fading_src);
		snap.fading_height = obs_source_get_height(fading_src);
	}
	snap.fading_scale_mode = fading_scale_mode_;
	snap.transition_alpha = transition_alpha_;
	snap.transition_type = active_transition_type_;
	snap.state = query_obs_state_locked();
	return snap;
}

void sm_video_engine_t::enum_child_sources(obs_source_t *owner, obs_source_enum_proc_t callback, void *param) const
{
	obs_source_t *refs[4]{nullptr, nullptr, nullptr, nullptr};
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (slots_[0])
			refs[0] = obs_source_get_ref(slots_[0]);
		if (slots_[1])
			refs[1] = obs_source_get_ref(slots_[1]);
		if (image_slots_[0])
			refs[2] = obs_source_get_ref(image_slots_[0]);
		if (image_slots_[1])
			refs[3] = obs_source_get_ref(image_slots_[1]);
	}
	for (obs_source_t *s : refs) {
		if (s) {
			callback(owner, s, param);
			obs_source_release(s);
		}
	}
}

bool sm_video_engine_t::on_owner_activate(bool active)
{
	obs_source_t *children[4]{nullptr, nullptr, nullptr, nullptr};
	obs_source_t *active_video_child = nullptr;
	obs_source_t *owner = nullptr;
	bool restart_on_act = false;
	bool autoplay = false;
	bool should_auto_stop = false;
	bool should_auto_pause = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_active_ == active)
			return false;
		const bool was_active = owner_active_;
		owner_active_ = active;
		if (slots_[0])
			children[0] = obs_source_get_ref(slots_[0]);
		if (slots_[1])
			children[1] = obs_source_get_ref(slots_[1]);
		if (image_slots_[0])
			children[2] = obs_source_get_ref(image_slots_[0]);
		if (image_slots_[1])
			children[3] = obs_source_get_ref(image_slots_[1]);
		if (!slot_is_image_[active_slot_] && slots_[active_slot_])
			active_video_child = obs_source_get_ref(slots_[active_slot_]);
		if (owner_)
			owner = obs_source_get_ref(owner_);
		restart_on_act = settings_.restart_on_activate;
		autoplay = settings_.autoplay;
		if (active && restart_on_act) {
			manual_stop_pending_ = false;
			natural_end_fired_ = false;
			trim_initial_seek_done_ = false;
			if (slot_is_image_[active_slot_]) {
				still_elapsed_ms_ = 0.0;
				position_ms_ = 0;
			}
		}
		if (was_active && !active) {
			sm_scene_leave_action_t eff = scene_leave_action_;
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL) {
				eff = sm_global_config_get().stop_on_scene_leave
					      ? sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP
					      : sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE;
			}
			const sm_playback_state_t cur = query_obs_state_locked();
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP) {
				should_auto_stop = (cur == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						    cur == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
						    cur == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
			} else if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE) {
				should_auto_pause = (cur == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						     cur == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			}
		}
	}
	if (owner) {
		for (obs_source_t *c : children) {
			if (!c)
				continue;
			if (active)
				obs_source_add_active_child(owner, c);
			else
				obs_source_remove_active_child(owner, c);
		}
		if (active && active_video_child && restart_on_act && autoplay)
			obs_source_media_restart(active_video_child);
		obs_source_release(owner);
	}
	if (active_video_child)
		obs_source_release(active_video_child);
	for (obs_source_t *c : children) {
		if (c)
			obs_source_release(c);
	}
	if (should_auto_stop) {
		stop();
		return true;
	}
	if (should_auto_pause) {
		pause();
		return false;
	}
	return false;
}

bool sm_video_engine_t::on_owner_show(bool showing)
{
	obs_source_t *children[4]{nullptr, nullptr, nullptr, nullptr};
	bool should_auto_stop = false;
	bool should_auto_pause = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_showing_ == showing)
			return false;
		const bool was_showing = owner_showing_;
		owner_showing_ = showing;
		if (slots_[0])
			children[0] = obs_source_get_ref(slots_[0]);
		if (slots_[1])
			children[1] = obs_source_get_ref(slots_[1]);
		if (image_slots_[0])
			children[2] = obs_source_get_ref(image_slots_[0]);
		if (image_slots_[1])
			children[3] = obs_source_get_ref(image_slots_[1]);
		if (was_showing && !showing) {
			sm_scene_leave_action_t eff = scene_leave_action_;
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL) {
				eff = sm_global_config_get().stop_on_scene_leave
					      ? sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP
					      : sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE;
			}
			const sm_playback_state_t cur = query_obs_state_locked();
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP) {
				should_auto_stop = (cur == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						    cur == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
						    cur == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
			} else if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE) {
				should_auto_pause = (cur == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						     cur == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			}
		}
	}
	for (obs_source_t *c : children) {
		if (!c)
			continue;
		if (showing)
			obs_source_inc_showing(c);
		else
			obs_source_dec_showing(c);
		obs_source_release(c);
	}
	if (should_auto_stop) {
		stop();
		return true;
	}
	if (should_auto_pause) {
		pause();
		return false;
	}
	return false;
}

void sm_video_engine_t::connect_slot_signals_locked(int slot)
{
	if (!slots_[slot] || slot_signals_connected_[slot])
		return;
	signal_handler_t *sh = obs_source_get_signal_handler(slots_[slot]);
	if (!sh)
		return;
	signal_handler_connect(sh, "media_started", on_obs_media_started, &slot_ctx_[slot]);
	signal_handler_connect(sh, "media_play", on_obs_media_play, &slot_ctx_[slot]);
	signal_handler_connect(sh, "media_pause", on_obs_media_pause, &slot_ctx_[slot]);
	signal_handler_connect(sh, "media_restart", on_obs_media_restart, &slot_ctx_[slot]);
	signal_handler_connect(sh, "media_stopped", on_obs_media_stopped, &slot_ctx_[slot]);
	signal_handler_connect(sh, "media_ended", on_obs_media_ended, &slot_ctx_[slot]);
	obs_source_add_audio_capture_callback(slots_[slot], on_obs_audio_capture, &slot_ctx_[slot]);
	slot_signals_connected_[slot] = true;
}

void sm_video_engine_t::disconnect_slot_signals_locked(int slot)
{
	if (!slots_[slot] || !slot_signals_connected_[slot])
		return;
	obs_source_remove_audio_capture_callback(slots_[slot], on_obs_audio_capture, &slot_ctx_[slot]);
	signal_handler_t *sh = obs_source_get_signal_handler(slots_[slot]);
	if (sh) {
		signal_handler_disconnect(sh, "media_started", on_obs_media_started, &slot_ctx_[slot]);
		signal_handler_disconnect(sh, "media_play", on_obs_media_play, &slot_ctx_[slot]);
		signal_handler_disconnect(sh, "media_pause", on_obs_media_pause, &slot_ctx_[slot]);
		signal_handler_disconnect(sh, "media_restart", on_obs_media_restart, &slot_ctx_[slot]);
		signal_handler_disconnect(sh, "media_stopped", on_obs_media_stopped, &slot_ctx_[slot]);
		signal_handler_disconnect(sh, "media_ended", on_obs_media_ended, &slot_ctx_[slot]);
	}
	slot_signals_connected_[slot] = false;
}

void sm_video_engine_t::release_retired_slot(retired_slot_t &retired)
{
	if (retired.slot) {
		if (retired.was_showing)
			obs_source_dec_showing(retired.slot);
		if (retired.was_active && retired.owner)
			obs_source_remove_active_child(retired.owner, retired.slot);
		obs_source_release(retired.slot);
		retired.slot = nullptr;
	}
	if (retired.owner) {
		obs_source_release(retired.owner);
		retired.owner = nullptr;
	}
}

void sm_video_engine_t::sync_obs_slot_settings_locked(int slot_idx, const sm_video_settings_t &cfg, bool force_reopen,
						      retired_slot_t *out_retired)
{
	if (slot_idx < 0 || slot_idx > 1 || !slots_[slot_idx])
		return;

	if (sm_video_slot_needs_fresh_source(force_reopen, slot_loaded_file_[slot_idx], cfg.file_path)) {
		// Create a fresh private ffmpeg_source child when reopening/replaying on a previously
		// loaded slot because libobs defers obs_source_update() to the video tick, which would
		// coalesce a clear+reopen update into a no-op strcmp match in ffmpeg_source_update().
		sm_video_settings_t empty_cfg = cfg;
		empty_cfg.file_path.clear();
		empty_cfg.loop = false;
		obs_source_t *fresh = create_ffmpeg_child_locked(empty_cfg);
		if (fresh) {
			obs_source_set_monitoring_type(fresh, OBS_MONITORING_TYPE_NONE);
			const bool showing = owner_showing_.load(std::memory_order_relaxed);
			const bool active = owner_active_.load(std::memory_order_relaxed);
			if (showing)
				obs_source_inc_showing(fresh);
			if (active && owner_)
				obs_source_add_active_child(owner_, fresh);

			obs_source_t *old_slot = slots_[slot_idx];
			disconnect_slot_signals_locked(slot_idx);
			obs_source_media_stop(old_slot);
			if (out_retired) {
				out_retired->slot = old_slot;
				out_retired->owner = owner_ ? obs_source_get_ref(owner_) : nullptr;
				out_retired->was_showing = showing;
				out_retired->was_active = active;
			} else {
				if (showing)
					obs_source_dec_showing(old_slot);
				if (active && owner_)
					obs_source_remove_active_child(owner_, old_slot);
				obs_source_release(old_slot);
			}
			slots_[slot_idx] = fresh;
			slot_loaded_file_[slot_idx].clear();
			connect_slot_signals_locked(slot_idx);
		} else if (slot_loaded_file_[slot_idx] == cfg.file_path) {
			obs_source_media_restart(slots_[slot_idx]);
		}
	}

	obs_source_t *slot_src = slots_[slot_idx];
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_string(s, "local_file", cfg.file_path.c_str());
	obs_data_set_bool(s, "looping", false);
	obs_data_set_bool(s, "restart_on_activate", false);
	obs_data_set_bool(s, "clear_on_media_end", cfg.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_data_set_int(s, "speed_percent", sm_clamp_speed_percent(cfg.speed_percent));
	obs_source_update(slot_src, s);
	obs_data_release(s);

	slot_loaded_file_[slot_idx] = cfg.file_path;

	obs_source_set_volume(slot_src, static_cast<float>(sm_clamp_volume_percent(cfg.volume_percent) / 100.0));
	obs_source_set_monitoring_type(slot_src, OBS_MONITORING_TYPE_NONE);
}

void sm_video_engine_t::commit_pending_slot_locked()
{
	if (pending_slot_ < 0 || pending_slot_ > 1)
		return;

	const int old_slot = active_slot_;
	active_slot_ = pending_slot_;
	active_slot_atomic_.store(active_slot_, std::memory_order_relaxed);
	active_is_image_atomic_.store(slot_is_image_[active_slot_], std::memory_order_relaxed);
	pending_slot_ = -1;
	pending_wait_ms_ = 0.0;
	manual_stop_pending_ = false;
	restart_pending_ = false;
	natural_end_fired_ = false;
	trim_ended_ = false;
	cancel_stop_fade_locked();
	if (audio_mixer_) {
		audio_mixer_->set_trim_fade_gain(1.0f);
		audio_mixer_->reset_realtime_lufs();
	}

	const int64_t seek_target = pending_start_seek_ms_ >= 0 ? pending_start_seek_ms_ : settings_.trim_in_ms;
	if (!slot_is_image_[active_slot_] && seek_target > 0 && !trim_initial_seek_done_ && slots_[active_slot_]) {
		obs_source_media_set_time(slots_[active_slot_], seek_target);
		position_ms_ = seek_target;
		trim_initial_seek_done_ = true;
	}
	pending_start_seek_ms_ = -1;
	if (slot_is_image_[active_slot_]) {
		still_elapsed_ms_ = 0.0;
		position_ms_ = 0;
		duration_ms_ = std::max<int64_t>(0, settings_.still_duration_ms);
	}

	if (pending_crossfade_ms_ > 0 && slot_source_locked(old_slot)) {
		if (audio_mixer_)
			audio_mixer_->snapshot_active_to_fading_gain();
		fading_slot_ = old_slot;
		fading_slot_atomic_.store(old_slot, std::memory_order_release);
		transition_duration_ms_ = pending_crossfade_ms_;
		active_transition_type_ = pending_transition_type_;
		transition_elapsed_ms_ = 0.0;
		transition_alpha_ = 0.0f;
		transition_alpha_atomic_.store(0.0f, std::memory_order_release);
	} else {
		fading_slot_ = -1;
		fading_slot_atomic_.store(-1, std::memory_order_release);
		transition_duration_ms_ = 0;
		transition_elapsed_ms_ = 0.0;
		transition_alpha_ = 1.0f;
		transition_alpha_atomic_.store(1.0f, std::memory_order_release);
		if (!slot_is_image_[old_slot] && slots_[old_slot])
			obs_source_media_stop(slots_[old_slot]);
	}
	pending_crossfade_ms_ = 0;
}

sm_playback_state_t sm_video_engine_t::query_obs_state_locked() const
{
	if (trim_ended_)
		return sm_playback_state_t::SM_MEDIA_STATE_ENDED;
	if (slot_is_image_[active_slot_])
		return state_;
	obs_source_t *c = slots_[active_slot_];
	if (!c)
		return state_;
	switch (obs_source_media_get_state(c)) {
	case OBS_MEDIA_STATE_OPENING:
		return sm_playback_state_t::SM_MEDIA_STATE_OPENING;
	case OBS_MEDIA_STATE_PLAYING:
	case OBS_MEDIA_STATE_BUFFERING:
		return sm_playback_state_t::SM_MEDIA_STATE_PLAYING;
	case OBS_MEDIA_STATE_PAUSED:
		return sm_playback_state_t::SM_MEDIA_STATE_PAUSED;
	case OBS_MEDIA_STATE_STOPPED:
		return sm_playback_state_t::SM_MEDIA_STATE_STOPPED;
	case OBS_MEDIA_STATE_ENDED:
		return sm_playback_state_t::SM_MEDIA_STATE_ENDED;
	case OBS_MEDIA_STATE_ERROR:
		return sm_playback_state_t::SM_MEDIA_STATE_ERROR;
	case OBS_MEDIA_STATE_NONE:
	default:
		return state_;
	}
}

void sm_video_engine_t::on_obs_media_started(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot == self->preloaded_slot_ && !self->preloaded_is_image_) {
			// Hold preloaded slot strictly stopped at 00:00 (avoids OBS mp_media_reset unpause drift)
			if (self->slots_[ctx->slot])
				obs_source_media_stop(self->slots_[ctx->slot]);
			return;
		}
		if (ctx->slot == self->pending_slot_ && !self->slot_is_image_[ctx->slot]) {
			const int64_t seek_target = self->pending_start_seek_ms_ >= 0 ? self->pending_start_seek_ms_
										      : self->settings_.trim_in_ms;
			if (seek_target > 0 && !self->trim_initial_seek_done_ && self->slots_[ctx->slot]) {
				obs_source_media_set_time(self->slots_[ctx->slot], seek_target);
				self->position_ms_ = seek_target;
				self->trim_initial_seek_done_ = true;
			}
			self->pending_start_seek_ms_ = -1;
			if (self->slots_[ctx->slot] && obs_source_get_width(self->slots_[ctx->slot]) > 0)
				self->commit_pending_slot_locked();
			return;
		}
		if (ctx->slot != self->active_slot_ || self->slot_is_image_[self->active_slot_])
			return;
		self->manual_stop_pending_ = false;
		self->restart_pending_ = false;
		self->natural_end_fired_ = false;
		const int64_t seek_target =
			self->pending_start_seek_ms_ >= 0 ? self->pending_start_seek_ms_ : self->settings_.trim_in_ms;
		if (seek_target > 0 && !self->trim_initial_seek_done_ && self->slots_[self->active_slot_]) {
			obs_source_media_set_time(self->slots_[self->active_slot_], seek_target);
			self->position_ms_ = seek_target;
			self->trim_initial_seek_done_ = true;
		}
		self->pending_start_seek_ms_ = -1;
		sc = self->prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	}
	dispatch_state_change(sc);
}

void sm_video_engine_t::on_obs_media_play(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot != self->active_slot_ || self->slot_is_image_[self->active_slot_])
			return;
		self->manual_stop_pending_ = false;
		self->restart_pending_ = false;
		sc = self->prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	}
	dispatch_state_change(sc);
}

void sm_video_engine_t::on_obs_media_pause(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot != self->active_slot_ || self->slot_is_image_[self->active_slot_])
			return;
		sc = self->prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
	}
	dispatch_state_change(sc);
}

void sm_video_engine_t::on_obs_media_restart(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot != self->active_slot_ || self->slot_is_image_[self->active_slot_])
			return;
		self->manual_stop_pending_ = false;
		self->restart_pending_ = false;
		self->natural_end_fired_ = false;
		self->trim_initial_seek_done_ = false;
		if (self->settings_.trim_in_ms > 0 && self->slots_[self->active_slot_]) {
			obs_source_media_set_time(self->slots_[self->active_slot_], self->settings_.trim_in_ms);
			self->trim_initial_seek_done_ = true;
		}
		sc = self->prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	}
	dispatch_state_change(sc);
}

void sm_video_engine_t::on_obs_media_stopped(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot != self->active_slot_ || self->slot_is_image_[self->active_slot_])
			return;
		sc = self->prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
	}
	dispatch_state_change(sc);
}

void sm_video_engine_t::on_obs_media_ended(void *data, calldata_t *)
{
	auto *ctx = static_cast<slot_signal_ctx_t *>(data);
	if (!ctx || !ctx->engine)
		return;
	auto *self = ctx->engine;
	{
		std::lock_guard<std::recursive_mutex> lock(self->mutex_);
		if (ctx->slot != self->active_slot_ || self->pending_slot_ >= 0 ||
		    self->slot_is_image_[self->active_slot_])
			return;
	}
	self->handle_media_ended_event();
}

void sm_video_engine_t::on_obs_audio_capture(void *param, obs_source_t *source, const struct audio_data *audio_data,
					     bool muted)
{
	(void)source;
	auto *ctx = static_cast<slot_signal_ctx_t *>(param);
	if (!ctx || !ctx->engine || !audio_data || audio_data->frames == 0 || muted)
		return;

	auto *self = ctx->engine;
	const int active_slot = self->active_slot_atomic_.load(std::memory_order_acquire);
	const int fading_slot = self->fading_slot_atomic_.load(std::memory_order_acquire);
	const float alpha = self->transition_alpha_atomic_.load(std::memory_order_acquire);

	// Route fading slot audio into the unified lock-free crossfade mixer
	if (self->audio_mixer_ && fading_slot >= 0 && ctx->slot == fading_slot && ctx->slot != active_slot &&
	    alpha < 1.0f) {
		const struct audio_output_info *oai = audio_output_get_info(obs_get_audio());
		if (oai) {
			const size_t ch = get_audio_channels(oai->speakers);
			self->audio_mixer_->on_fading_video_audio(audio_data, ch);
		}
		return;
	}

	if (self->active_is_image_atomic_.load(std::memory_order_relaxed) || ctx->slot != active_slot)
		return;

	// Unified lock-free audio mixer path (sums active + fading crossfade + browser audio)
	if (self->audio_mixer_) {
		if (obs_source_t *owner = self->owner_) {
			const struct audio_output_info *oai = audio_output_get_info(obs_get_audio());
			if (oai) {
				const size_t ch = get_audio_channels(oai->speakers);
				const float peak = self->audio_mixer_->on_active_video_audio(
					owner, audio_data, oai->speakers, oai->samples_per_sec, ch, alpha,
					fading_slot >= 0, self->audio_fade_remaining_frames_,
					self->audio_fade_total_frames_);
				if (peak > 0.0f) {
					auto &atom = self->captured_peak_level_;
					float prev = atom.load(std::memory_order_relaxed);
					while (peak > prev &&
					       !atom.compare_exchange_weak(prev, peak, std::memory_order_relaxed)) {
					}
				}
			}
		}
		return;
	}

	// Fallback direct path when no audio mixer is attached
	float peak = 0.0f;
	for (size_t ch = 0; ch < MAX_AV_PLANES; ++ch) {
		if (!audio_data->data[ch])
			continue;
		const auto *samples = reinterpret_cast<const float *>(audio_data->data[ch]);
		for (uint32_t i = 0; i < audio_data->frames; ++i) {
			const float mag = std::fabs(samples[i]);
			if (mag > peak)
				peak = mag;
		}
	}

	const float clamped_peak = std::clamp(peak, 0.0f, 1.0f);
	if (clamped_peak > 0.0f) {
		auto &atom = self->captured_peak_level_;
		float prev = atom.load(std::memory_order_relaxed);
		while (clamped_peak > prev && !atom.compare_exchange_weak(prev, clamped_peak, std::memory_order_relaxed)) {
		}
	}

	if (obs_source_t *owner = self->owner_) {
		const struct audio_output_info *oai = audio_output_get_info(obs_get_audio());
		if (oai) {
			struct obs_source_audio out {};
			out.frames = audio_data->frames;
			out.speakers = oai->speakers;
			out.format = AUDIO_FORMAT_FLOAT_PLANAR;
			out.samples_per_sec = oai->samples_per_sec;
			out.timestamp = audio_data->timestamp;
			for (size_t ch = 0; ch < MAX_AV_PLANES; ++ch)
				out.data[ch] = audio_data->data[ch];
			obs_source_output_audio(owner, &out);
		}
	}
}

#else

bool sm_video_engine_t::on_owner_activate(bool active)
{
	bool should_auto_stop = false;
	bool should_auto_pause = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_active_ == active)
			return false;
		const bool was_active = owner_active_;
		owner_active_ = active;
		if (was_active && !active) {
			sm_scene_leave_action_t eff = scene_leave_action_;
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL) {
				eff = sm_global_config_get().stop_on_scene_leave
					      ? sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP
					      : sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE;
			}
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP) {
				should_auto_stop = (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
			} else if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE) {
				should_auto_pause = (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						     state_ == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			}
		}
	}
	if (should_auto_stop) {
		stop();
		return true;
	}
	if (should_auto_pause) {
		pause();
		return false;
	}
	return false;
}

bool sm_video_engine_t::on_owner_show(bool showing)
{
	bool should_auto_stop = false;
	bool should_auto_pause = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_showing_ == showing)
			return false;
		const bool was_showing = owner_showing_;
		owner_showing_ = showing;
		if (was_showing && !showing) {
			sm_scene_leave_action_t eff = scene_leave_action_;
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL) {
				eff = sm_global_config_get().stop_on_scene_leave
					      ? sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP
					      : sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE;
			}
			if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP) {
				should_auto_stop = (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
			} else if (eff == sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE) {
				should_auto_pause = (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						     state_ == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			}
		}
	}
	if (should_auto_stop) {
		stop();
		return true;
	}
	if (should_auto_pause) {
		pause();
		return false;
	}
	return false;
}

#endif

void sm_video_engine_t::set_scene_leave_action(sm_scene_leave_action_t action)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	scene_leave_action_ = action;
}

sm_scene_leave_action_t sm_video_engine_t::scene_leave_action() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return scene_leave_action_;
}

bool sm_video_engine_t::is_owner_active() const
{
	return owner_active_.load(std::memory_order_relaxed);
}

bool sm_video_engine_t::is_owner_showing() const
{
	return owner_showing_.load(std::memory_order_relaxed);
}

void sm_video_engine_t::tick(float seconds)
{
	bool trigger_natural_end = false;
	state_change_dispatch_t stop_sc;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);

		// 0. Advance active manual Stop fade-out and stop backend cleanly once silent
		if (stop_fade_active_) {
			stop_fade_elapsed_ms_ += static_cast<double>(seconds) * 1000.0;
			const bool mixer_done = audio_mixer_ && audio_mixer_->is_stop_fade_out_finished();
			if (stop_fade_elapsed_ms_ >= static_cast<double>(stop_fade_duration_ms_) || mixer_done) {
				cancel_stop_fade_locked();
				trim_ended_ = false;
				trim_initial_seek_done_ = false;
				still_elapsed_ms_ = 0.0;
				position_ms_ = slot_is_image_[active_slot_] ? 0 : settings_.trim_in_ms;
				fading_slot_ = -1;
				fading_slot_atomic_.store(-1, std::memory_order_release);
				pending_slot_ = -1;
				preloaded_slot_ = -1;
				preloaded_is_image_ = false;
				preloaded_file_path_.clear();
				preloaded_ready_ms_ = 0.0;
				transition_alpha_ = 1.0f;
				transition_alpha_atomic_.store(1.0f, std::memory_order_release);
				if (audio_mixer_) {
					audio_mixer_->set_trim_fade_gain(1.0f);
					audio_mixer_->reset_rings();
					audio_mixer_->reset_timestamps();
				}
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
				for (obs_source_t *c : slots_) {
					if (c)
						obs_source_media_stop(c);
				}
#endif
				stop_sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
			}
		}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		// Keep any preloaded video slot stopped at 00:00 and measure codec readiness
		if (preloaded_slot_ >= 0 && preloaded_slot_ < 2 && !preloaded_is_image_ && slots_[preloaded_slot_]) {
			if (obs_source_media_get_state(slots_[preloaded_slot_]) != OBS_MEDIA_STATE_STOPPED)
				obs_source_media_stop(slots_[preloaded_slot_]);
			if (obs_source_media_get_duration(slots_[preloaded_slot_]) > 0)
				preloaded_ready_ms_ += static_cast<double>(seconds) * 1000.0;
		}

		// 1. Promote pending double-buffer slot once its first frame is decoded (video or still image)
		if (pending_slot_ >= 0) {
			obs_source_t *psrc = slot_source_locked(pending_slot_);
			if (psrc) {
				pending_wait_ms_ += static_cast<double>(seconds) * 1000.0;
				const uint32_t pw = obs_source_get_width(psrc);
				const uint32_t ph = obs_source_get_height(psrc);
				const bool is_img = slot_is_image_[pending_slot_];
				const obs_media_state pstate =
					is_img ? OBS_MEDIA_STATE_PLAYING : obs_source_media_get_state(psrc);
				if ((pw > 0 && ph > 0 && (is_img || pstate == OBS_MEDIA_STATE_PLAYING)) ||
				    pstate == OBS_MEDIA_STATE_ERROR || pending_wait_ms_ >= 800.0)
					commit_pending_slot_locked();
			} else {
				commit_pending_slot_locked();
			}
		}
#endif

		// 2. Advance active GPU transition (Crossfade / DipToBlack / SlideLeft / WipeLeft)
		if (fading_slot_ >= 0) {
			transition_elapsed_ms_ += static_cast<double>(seconds) * 1000.0;
			if (transition_duration_ms_ > 0) {
				transition_alpha_ = std::clamp(
					static_cast<float>(transition_elapsed_ms_ /
							   static_cast<double>(transition_duration_ms_)),
					0.0f, 1.0f);
			} else {
				transition_alpha_ = 1.0f;
			}
			transition_alpha_atomic_.store(transition_alpha_, std::memory_order_release);
			if (transition_alpha_ >= 1.0f) {
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
				if (!slot_is_image_[fading_slot_] && slots_[fading_slot_])
					obs_source_media_stop(slots_[fading_slot_]);
#endif
				fading_slot_ = -1;
				fading_slot_atomic_.store(-1, std::memory_order_release);
				transition_duration_ms_ = 0;
				transition_elapsed_ms_ = 0.0;
			}
		}

		// 3a. Still image internal timer (when active item is SM_ITEM_IMAGE)
		if (slot_is_image_[active_slot_]) {
			duration_ms_ = std::max<int64_t>(0, settings_.still_duration_ms);
			if (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING) {
				still_elapsed_ms_ += static_cast<double>(seconds) * 1000.0;
				position_ms_ = static_cast<int64_t>(still_elapsed_ms_);
				if (duration_ms_ > 0 && position_ms_ >= duration_ms_ && !natural_end_fired_) {
					position_ms_ = duration_ms_;
					trigger_natural_end = true;
				}
			}
		} else if (pending_slot_ < 0) {
			// 3b. Enforce Trim In / Trim Out during active video playback (only once active_slot_ is settled)
			sm_playback_state_t cur_state = state_;
			int64_t pos_ms = position_ms_;
			int64_t dur_ms = duration_ms_;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
			obs_source_t *active_src = slots_[active_slot_];
			if (active_src) {
				cur_state = query_obs_state_locked();
				const int64_t obs_pos = obs_source_media_get_time(active_src);
				const int64_t obs_dur = obs_source_media_get_duration(active_src);
				if (obs_pos >= 0)
					pos_ms = obs_pos;
				if (obs_dur >= 0)
					dur_ms = obs_dur;
			}
#endif
			if (cur_state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING) {
				const bool allow_loop = settings_.loop && owner_active_;
				const int fade_ms = effective_fade_out_ms_locked();
				if (audio_mixer_ && !stop_fade_active_) {
					if (settings_.trim_out_ms > 0 && !allow_loop && fade_ms > 0 &&
					    pos_ms < settings_.trim_out_ms) {
						const int64_t rem_ms = settings_.trim_out_ms - pos_ms;
						const float tg = (rem_ms <= fade_ms)
									 ? std::clamp(static_cast<float>(rem_ms) /
											      static_cast<float>(fade_ms),
										      0.0f, 1.0f)
									 : 1.0f;
						audio_mixer_->set_trim_fade_gain(tg);
					} else {
						audio_mixer_->set_trim_fade_gain(1.0f);
					}
				}
				const sm_trim_eval_t trim = sm_video_evaluate_trim(
					pos_ms, dur_ms, settings_.trim_in_ms, settings_.trim_out_ms, allow_loop);
				if (trim.should_seek_to_in || trim.should_loop_to_in) {
					position_ms_ = trim.effective_start_ms;
					if (audio_mixer_)
						audio_mixer_->set_trim_fade_gain(1.0f);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
					if (active_src)
						obs_source_media_set_time(active_src, trim.effective_start_ms);
#endif
				} else if (trim.should_end_at_out && !natural_end_fired_) {
					trim_ended_ = true;
					if (audio_mixer_)
						audio_mixer_->set_trim_fade_gain(1.0f);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
					if (active_src) {
						if (settings_.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
							obs_source_media_stop(active_src);
						else
							obs_source_media_play_pause(active_src, true);
					}
#endif
					trigger_natural_end = true;
				}
			}
		}
	}

	dispatch_state_change(stop_sc);
	if (trigger_natural_end)
		handle_media_ended_event();
}

void sm_video_engine_t::apply_settings(const sm_video_settings_t &settings, bool force_restart)
{
	std::string prev_file;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_scale_mode_t prev_scale = sm_scale_mode_t::SM_SCALE_FIT;
#endif
	bool file_changed = false;
	bool treat_as_new = false;
	sm_video_validation_t validation{true, ""};
	state_change_dispatch_t sc;
	std::function<void(const std::string &)> err_cb;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	retired_slot_t retired;
#endif

	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		prev_file = settings_.file_path;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		prev_scale = settings_.scale_mode;
#endif
		file_changed = (settings.file_path != prev_file);
		treat_as_new = (file_changed || (force_restart && settings.autoplay && !settings.file_path.empty()));
		settings_ = settings;
		settings_.volume_percent = sm_clamp_volume_percent(settings_.volume_percent);
		settings_.crossfade_ms = sm_clamp_crossfade_ms(settings_.crossfade_ms);
		settings_.speed_percent = sm_clamp_speed_percent(settings_.speed_percent);
		settings_.trim_in_ms = std::max<int64_t>(0, settings_.trim_in_ms);
		settings_.trim_out_ms = std::max<int64_t>(0, settings_.trim_out_ms);
		settings_.still_duration_ms = std::max<int64_t>(0, settings_.still_duration_ms);
		const bool next_is_image =
			(!settings_.file_path.empty() && sm_is_supported_image_extension(settings_.file_path));
		settings_.item_type =
			next_is_image ? sm_item_type_t::SM_ITEM_IMAGE : sm_item_type_t::SM_ITEM_VIDEO;

		if (treat_as_new) {
			cancel_stop_fade_locked();
			if (audio_mixer_) {
				audio_mixer_->set_trim_fade_gain(1.0f);
				audio_mixer_->reset_realtime_lufs();
			}
			manual_stop_pending_ = false;
			restart_pending_ = false;
			natural_end_fired_ = false;
			trim_ended_ = false;
			trim_initial_seek_done_ = false;
			still_elapsed_ms_ = 0.0;
			position_ms_ = next_is_image ? 0 : settings_.trim_in_ms;
			if (next_is_image)
				duration_ms_ = settings_.still_duration_ms;

			if (!settings_.file_path.empty()) {
				validation = sm_video_validate_media_file(settings_.file_path, check_disk_exists_);
				if (!validation.valid) {
					last_error_ = validation.error_message;
					sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_ERROR,
									 validation.error_message);
					err_cb = callbacks_.on_error;
				} else {
					last_error_.clear();
					sc = prepare_state_change_locked(
						settings_.autoplay ? sm_playback_state_t::SM_MEDIA_STATE_PLAYING
								   : sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
				}
			} else {
				last_error_.clear();
				duration_ms_ = 0;
				position_ms_ = 0;
				still_elapsed_ms_ = 0.0;
				width_ = 0;
				height_ = 0;
				slot_is_image_[active_slot_] = false;
				active_is_image_atomic_.store(false, std::memory_order_relaxed);
				sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_NONE);
			}
		} else if (next_is_image) {
			duration_ms_ = settings_.still_duration_ms;
		}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		obs_source_t *cur = slot_source_locked(active_slot_);
		const int next_slot = 1 - active_slot_;
		obs_source_t *next_target_src = next_is_image ? image_slots_[next_slot] : slots_[next_slot];
		const bool can_double_buffer =
			treat_as_new && validation.valid && !prev_file.empty() && !settings_.file_path.empty() &&
			settings_.autoplay && cur && next_target_src && obs_source_get_width(cur) > 0;

		if (can_double_buffer) {
			if (fading_slot_ == next_slot) {
				// Rapid switch during an active crossfade: end previous fade before reusing next_slot
				fading_slot_ = -1;
				fading_slot_atomic_.store(-1, std::memory_order_release);
				transition_alpha_ = 1.0f;
				transition_alpha_atomic_.store(1.0f, std::memory_order_release);
				transition_duration_ms_ = 0;
				transition_elapsed_ms_ = 0.0;
			}
			const bool hit_preload =
				(preloaded_slot_ == next_slot && preloaded_is_image_ == next_is_image &&
				 preloaded_file_path_ == settings_.file_path &&
				 (next_is_image || (preloaded_speed_percent_ == settings_.speed_percent &&
						    preloaded_end_behavior_ == settings_.end_behavior &&
						    preloaded_ready_ms_ >= 250.0 && slots_[next_slot] &&
						    obs_source_showing(slots_[next_slot]))));
			preloaded_slot_ = -1;
			preloaded_is_image_ = false;
			preloaded_file_path_.clear();
			preloaded_ready_ms_ = 0.0;

			fading_scale_mode_ = prev_scale;
			slot_is_image_[next_slot] = next_is_image;
			pending_slot_ = next_slot;
			pending_crossfade_ms_ = settings_.crossfade_ms;
			pending_transition_type_ = settings_.transition_type;
			pending_wait_ms_ = 0.0;
			if (hit_preload) {
				if (!next_is_image && slots_[next_slot]) {
					obs_source_set_volume(
						slots_[next_slot],
						static_cast<float>(sm_clamp_volume_percent(settings_.volume_percent) /
								   100.0));
					obs_source_media_restart(slots_[next_slot]);
					const int64_t seek_target = pending_start_seek_ms_ >= 0
									    ? pending_start_seek_ms_
									    : settings_.trim_in_ms;
					if (seek_target > 0) {
						obs_source_media_set_time(slots_[next_slot], seek_target);
						position_ms_ = seek_target;
						trim_initial_seek_done_ = true;
					}
					pending_start_seek_ms_ = -1;
				}
				if (next_is_image && obs_source_get_width(next_target_src) > 0 &&
				    obs_source_get_height(next_target_src) > 0) {
					commit_pending_slot_locked();
				}
			} else if (next_is_image) {
				sync_image_slot_settings_locked(next_slot, settings_.file_path);
			} else {
				sync_obs_slot_settings_locked(next_slot, settings_, true, &retired);
			}
		} else if (treat_as_new) {
			if (preloaded_slot_ >= 0 && preloaded_slot_ < 2 && !preloaded_is_image_ &&
			    preloaded_slot_ != active_slot_ && slots_[preloaded_slot_]) {
				obs_source_media_stop(slots_[preloaded_slot_]);
			}
			preloaded_slot_ = -1;
			preloaded_is_image_ = false;
			preloaded_file_path_.clear();
			preloaded_ready_ms_ = 0.0;
			pending_slot_ = -1;
			fading_slot_ = -1;
			fading_slot_atomic_.store(-1, std::memory_order_release);
			transition_alpha_ = 1.0f;
			transition_alpha_atomic_.store(1.0f, std::memory_order_release);
			if (settings_.file_path.empty()) {
				for (int i = 0; i < 2; ++i) {
					if (slots_[i]) {
						obs_source_media_stop(slots_[i]);
						sync_obs_slot_settings_locked(i, settings_, false, nullptr);
					}
					if (image_slots_[i])
						sync_image_slot_settings_locked(i, "");
					slot_loaded_file_[i].clear();
					image_slot_loaded_file_[i].clear();
					slot_is_image_[i] = false;
				}
				active_is_image_atomic_.store(false, std::memory_order_relaxed);
			} else if (settings_.autoplay && validation.valid) {
				slot_is_image_[active_slot_] = next_is_image;
				active_is_image_atomic_.store(next_is_image, std::memory_order_relaxed);
				if (next_is_image) {
					if (slots_[active_slot_])
						obs_source_media_stop(slots_[active_slot_]);
					sync_image_slot_settings_locked(active_slot_, settings_.file_path);
				} else if (slots_[active_slot_]) {
					sync_obs_slot_settings_locked(active_slot_, settings_, true, &retired);
				}
			}
		} else if (!next_is_image && slots_[active_slot_] &&
			   slot_loaded_file_[active_slot_] == settings_.file_path) {
			obs_data_t *s = obs_data_create();
			obs_data_set_bool(s, "looping", false);
			obs_data_set_bool(s, "clear_on_media_end",
					  settings_.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
			obs_data_set_int(s, "speed_percent", sm_clamp_speed_percent(settings_.speed_percent));
			obs_source_update(slots_[active_slot_], s);
			obs_data_release(s);
			obs_source_set_volume(slots_[active_slot_],
					      static_cast<float>(settings_.volume_percent / 100.0));
		}
#else
		if (treat_as_new && validation.valid && !settings_.file_path.empty()) {
			const bool hit_preload = (preloaded_slot_ >= 0 && preloaded_file_path_ == settings_.file_path);
			if (hit_preload) {
				active_slot_ = preloaded_slot_;
				active_slot_atomic_.store(active_slot_, std::memory_order_relaxed);
			}
			preloaded_slot_ = -1;
			preloaded_is_image_ = false;
			preloaded_file_path_.clear();
			preloaded_ready_ms_ = 0.0;
			slot_is_image_[active_slot_] = next_is_image;
			active_is_image_atomic_.store(next_is_image, std::memory_order_relaxed);
			active_transition_type_ = settings_.transition_type;
		} else if (treat_as_new) {
			preloaded_slot_ = -1;
			preloaded_is_image_ = false;
			preloaded_file_path_.clear();
			preloaded_ready_ms_ = 0.0;
		}
#endif
	}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	release_retired_slot(retired);
#endif
	dispatch_state_change(sc);
	if (treat_as_new && !validation.valid && err_cb)
		err_cb(validation.error_message);
}

bool sm_video_engine_t::set_file(const std::string &file_path)
{
	sm_video_settings_t next;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		next = settings_;
	}
	next.file_path = file_path;
	next.item_type = sm_is_supported_image_extension(file_path) ? sm_item_type_t::SM_ITEM_IMAGE
								    : sm_item_type_t::SM_ITEM_VIDEO;
	apply_settings(next);
	return get_status().state != sm_playback_state_t::SM_MEDIA_STATE_ERROR;
}

bool sm_video_engine_t::preload_next(const sm_video_settings_t &next_settings)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	retired_slot_t retired;
#endif
	bool ok = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (next_settings.file_path.empty()) {
			clear_preloaded();
			return false;
		}
		if (pending_slot_ >= 0 || fading_slot_ >= 0)
			return false;

		const sm_video_validation_t validation =
			sm_video_validate_media_file(next_settings.file_path, check_disk_exists_);
		if (!validation.valid)
			return false;

		const int inactive_slot = 1 - active_slot_;
		const bool next_is_image = sm_is_supported_image_extension(next_settings.file_path);
		const int64_t trim_in = std::max<int64_t>(0, next_settings.trim_in_ms);
		const int spd = sm_clamp_speed_percent(next_settings.speed_percent);

		if (preloaded_slot_ == inactive_slot && preloaded_is_image_ == next_is_image &&
		    preloaded_file_path_ == next_settings.file_path && preloaded_trim_in_ms_ == trim_in &&
		    preloaded_speed_percent_ == spd && preloaded_end_behavior_ == next_settings.end_behavior) {
			return true;
		}

		preloaded_slot_ = inactive_slot;
		preloaded_is_image_ = next_is_image;
		preloaded_file_path_ = next_settings.file_path;
		preloaded_trim_in_ms_ = trim_in;
		preloaded_speed_percent_ = spd;
		preloaded_end_behavior_ = next_settings.end_behavior;
		preloaded_ready_ms_ = 0.0;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		if (next_is_image) {
			if (image_slots_[inactive_slot])
				sync_image_slot_settings_locked(inactive_slot, next_settings.file_path);
		} else if (slots_[inactive_slot]) {
			sm_video_settings_t cfg = next_settings;
			cfg.trim_in_ms = trim_in;
			cfg.speed_percent = spd;
			sync_obs_slot_settings_locked(inactive_slot, cfg, true, &retired);
		}
#endif
		ok = true;
	}
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	release_retired_slot(retired);
#endif
	return ok;
}

void sm_video_engine_t::clear_preloaded()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (preloaded_slot_ < 0)
		return;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!preloaded_is_image_ && preloaded_slot_ >= 0 && preloaded_slot_ < 2 && preloaded_slot_ != active_slot_ &&
	    preloaded_slot_ != pending_slot_ && preloaded_slot_ != fading_slot_ && slots_[preloaded_slot_]) {
		obs_source_media_stop(slots_[preloaded_slot_]);
	}
#endif
	preloaded_slot_ = -1;
	preloaded_is_image_ = false;
	preloaded_file_path_.clear();
	preloaded_trim_in_ms_ = 0;
	preloaded_speed_percent_ = 100;
	preloaded_ready_ms_ = 0.0;
}

std::string sm_video_engine_t::preloaded_file_path() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return preloaded_file_path_;
}

bool sm_video_engine_t::play()
{
	state_change_dispatch_t sc;
	std::function<void(const std::string &)> err_cb;
	std::string err_msg;
	bool ok = true;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	retired_slot_t retired;
#endif

	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (settings_.file_path.empty()) {
			last_error_ = "Nenhum arquivo de mídia configurado.";
			err_cb = callbacks_.on_error;
			err_msg = last_error_;
			ok = false;
		} else {
			const sm_video_validation_t validation =
				sm_video_validate_media_file(settings_.file_path, check_disk_exists_);
			if (!validation.valid) {
				last_error_ = validation.error_message;
				sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_ERROR,
								 last_error_);
				err_cb = callbacks_.on_error;
				err_msg = last_error_;
				ok = false;
			} else {
				cancel_stop_fade_locked();
				if (audio_mixer_)
					audio_mixer_->set_trim_fade_gain(1.0f);
				manual_stop_pending_ = false;
				restart_pending_ = false;
				natural_end_fired_ = false;
				trim_ended_ = false;
				last_error_.clear();

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
				// Preserve active_slot_ when double-buffer is loading the next item in pending_slot_
				if (pending_slot_ >= 0) {
					sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
				} else
#endif
				{
					const bool is_img = (settings_.item_type == sm_item_type_t::SM_ITEM_IMAGE ||
							     sm_is_supported_image_extension(settings_.file_path));
					if (is_img) {
						slot_is_image_[active_slot_] = true;
						active_is_image_atomic_.store(true, std::memory_order_relaxed);
						duration_ms_ = std::max<int64_t>(0, settings_.still_duration_ms);
						if (state_ == sm_playback_state_t::SM_MEDIA_STATE_STOPPED ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_ENDED ||
						    state_ == sm_playback_state_t::SM_MEDIA_STATE_NONE) {
							still_elapsed_ms_ = 0.0;
							position_ms_ = 0;
						}
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
						if (slots_[active_slot_])
							obs_source_media_stop(slots_[active_slot_]);
						if (image_slot_loaded_file_[active_slot_] != settings_.file_path)
							sync_image_slot_settings_locked(active_slot_,
											settings_.file_path);
#endif
						sc = prepare_state_change_locked(
							sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
					} else {
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
						slot_is_image_[active_slot_] = false;
						active_is_image_atomic_.store(false, std::memory_order_relaxed);
						if (obs_source_t *c = slots_[active_slot_]) {
							const sm_playback_state_t cur = query_obs_state_locked();
							const bool need_reopen =
								(slot_loaded_file_[active_slot_] != settings_.file_path) ||
								(cur == sm_playback_state_t::SM_MEDIA_STATE_STOPPED ||
								 cur == sm_playback_state_t::SM_MEDIA_STATE_ENDED ||
								 cur == sm_playback_state_t::SM_MEDIA_STATE_NONE);
							if (need_reopen) {
								trim_initial_seek_done_ = false;
								sync_obs_slot_settings_locked(active_slot_, settings_,
											      true, &retired);
							} else {
								obs_source_media_play_pause(c, false);
							}
						}
#endif
						sc = prepare_state_change_locked(
							sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
					}
				}
			}
		}
	}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	release_retired_slot(retired);
#endif
	dispatch_state_change(sc);
	if (!ok && err_cb)
		err_cb(err_msg);
	return ok;
}

bool sm_video_engine_t::pause()
{
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (settings_.file_path.empty())
			return false;
		manual_stop_pending_ = false;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		if (!slot_is_image_[active_slot_]) {
			if (obs_source_t *c = slots_[active_slot_])
				obs_source_media_play_pause(c, true);
		}
#endif
		sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
	}
	dispatch_state_change(sc);
	return true;
}

bool sm_video_engine_t::stop()
{
	state_change_dispatch_t sc;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (settings_.file_path.empty())
			return false;

		const int fade_ms = effective_fade_out_ms_locked();
		bool is_playing = (state_ == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
				   state_ == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		if (!slot_is_image_[active_slot_] && slots_[active_slot_]) {
			const sm_playback_state_t q = query_obs_state_locked();
			if (q == sm_playback_state_t::SM_MEDIA_STATE_PLAYING)
				is_playing = true;
		}
#endif
		// Graceful audio fade-out on first Stop press while actively playing a video
		if (!stop_fade_active_ && fade_ms > 0 && audio_mixer_ && !slot_is_image_[active_slot_] && is_playing) {
			manual_stop_pending_ = true;
			stop_fade_active_ = true;
			stop_fade_elapsed_ms_ = 0.0;
			stop_fade_duration_ms_ = fade_ms;
			uint32_t sample_rate = 48000;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
			if (const struct audio_output_info *oai = audio_output_get_info(obs_get_audio()))
				sample_rate = (oai->samples_per_sec > 0) ? oai->samples_per_sec : 48000;
#endif
			const uint32_t fade_frames = static_cast<uint32_t>(
				(static_cast<uint64_t>(fade_ms) * sample_rate) / 1000ULL);
			audio_mixer_->begin_stop_fade_out(std::max<uint32_t>(1, fade_frames));
			return true;
		}

		// Immediate hard stop (second Stop click, fade disabled, image, or already paused)
		cancel_stop_fade_locked();
		manual_stop_pending_ = true;
		restart_pending_ = false;
		trim_ended_ = false;
		trim_initial_seek_done_ = false;
		still_elapsed_ms_ = 0.0;
		position_ms_ = slot_is_image_[active_slot_] ? 0 : settings_.trim_in_ms;
		fading_slot_ = -1;
		fading_slot_atomic_.store(-1, std::memory_order_release);
		pending_slot_ = -1;
		preloaded_slot_ = -1;
		preloaded_is_image_ = false;
		preloaded_file_path_.clear();
		preloaded_ready_ms_ = 0.0;
		transition_alpha_ = 1.0f;
		transition_alpha_atomic_.store(1.0f, std::memory_order_release);
		if (audio_mixer_) {
			audio_mixer_->set_trim_fade_gain(1.0f);
			audio_mixer_->reset_rings();
			audio_mixer_->reset_timestamps();
		}
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		for (obs_source_t *c : slots_) {
			if (c)
				obs_source_media_stop(c);
		}
#endif
		sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
	}
	dispatch_state_change(sc);
	return true;
}

bool sm_video_engine_t::restart()
{
	state_change_dispatch_t sc;
	std::function<void(const std::string &)> err_cb;
	std::string err_msg;
	bool ok = true;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	retired_slot_t retired;
#endif

	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (settings_.file_path.empty())
			return false;
		const sm_video_validation_t validation =
			sm_video_validate_media_file(settings_.file_path, check_disk_exists_);
		if (!validation.valid) {
			last_error_ = validation.error_message;
			sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_ERROR, last_error_);
			err_cb = callbacks_.on_error;
			err_msg = last_error_;
			ok = false;
		} else {
			const bool is_img = (settings_.item_type == sm_item_type_t::SM_ITEM_IMAGE ||
					     sm_is_supported_image_extension(settings_.file_path));
			cancel_stop_fade_locked();
			if (audio_mixer_) {
				audio_mixer_->set_trim_fade_gain(1.0f);
				audio_mixer_->reset_realtime_lufs();
			}
			manual_stop_pending_ = false;
			restart_pending_ = true;
			natural_end_fired_ = false;
			trim_ended_ = false;
			trim_initial_seek_done_ = false;
			still_elapsed_ms_ = 0.0;
			position_ms_ = is_img ? 0 : settings_.trim_in_ms;
			last_error_.clear();

			if (is_img) {
				slot_is_image_[active_slot_] = true;
				active_is_image_atomic_.store(true, std::memory_order_relaxed);
				duration_ms_ = std::max<int64_t>(0, settings_.still_duration_ms);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
				if (slots_[active_slot_])
					obs_source_media_stop(slots_[active_slot_]);
				if (image_slot_loaded_file_[active_slot_] != settings_.file_path)
					sync_image_slot_settings_locked(active_slot_, settings_.file_path);
#endif
				sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
				restart_pending_ = false;
			} else {
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
				pending_slot_ = -1;
				fading_slot_ = -1;
				fading_slot_atomic_.store(-1, std::memory_order_release);
				transition_alpha_ = 1.0f;
				transition_alpha_atomic_.store(1.0f, std::memory_order_release);
				if (preloaded_slot_ >= 0 && preloaded_slot_ < 2 && !preloaded_is_image_ &&
				    preloaded_slot_ != active_slot_ && slots_[preloaded_slot_]) {
					obs_source_media_stop(slots_[preloaded_slot_]);
				}
				preloaded_slot_ = -1;
				preloaded_is_image_ = false;
				preloaded_file_path_.clear();
				preloaded_ready_ms_ = 0.0;
				slot_is_image_[active_slot_] = false;
				active_is_image_atomic_.store(false, std::memory_order_relaxed);
				if (slots_[active_slot_]) {
					sync_obs_slot_settings_locked(active_slot_, settings_, true, &retired);
				}
#endif
				sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
				restart_pending_ = false;
			}
		}
	}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	release_retired_slot(retired);
#endif
	dispatch_state_change(sc);
	if (!ok && err_cb)
		err_cb(err_msg);
	return ok;
}

bool sm_video_engine_t::seek(int64_t position_ms)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (settings_.file_path.empty())
		return false;
	int64_t clamped = std::max<int64_t>(0, position_ms);
	int64_t dur = slot_is_image_[active_slot_] ? std::max<int64_t>(0, settings_.still_duration_ms) : duration_ms_;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!slot_is_image_[active_slot_]) {
		if (obs_source_t *c = slots_[active_slot_]) {
			const int64_t obs_dur = obs_source_media_get_duration(c);
			if (obs_dur > 0)
				dur = obs_dur;
		}
	}
#endif
	if (dur > 0)
		clamped = std::min(clamped, dur);

	position_ms_ = clamped;
	trim_ended_ = false;
	if (slot_is_image_[active_slot_])
		still_elapsed_ms_ = static_cast<double>(clamped);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!slot_is_image_[active_slot_]) {
		if (obs_source_t *c = slots_[active_slot_])
			obs_source_media_set_time(c, clamped);
	}
#endif
	return true;
}

void sm_video_engine_t::set_pending_start_seek_ms(int64_t ms)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	pending_start_seek_ms_ = ms;
}

void sm_video_engine_t::set_volume(double volume_percent)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.volume_percent = sm_clamp_volume_percent(volume_percent);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	const float vol = static_cast<float>(settings_.volume_percent / 100.0);
	for (obs_source_t *c : slots_) {
		if (c)
			obs_source_set_volume(c, vol);
	}
#endif
}

void sm_video_engine_t::set_audio_monitoring(sm_audio_monitoring_t mode)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.audio_monitoring = mode;
}

void sm_video_engine_t::trigger_audio_fade_in(int duration_ms)
{
	const sm_global_config_t cfg = sm_global_config_get();
	if (!cfg.audio_anti_pop_enabled || duration_ms <= 0) {
		audio_fade_total_frames_.store(0, std::memory_order_relaxed);
		audio_fade_remaining_frames_.store(0, std::memory_order_relaxed);
		return;
	}
	uint32_t sample_rate = 48000;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (const struct audio_output_info *oai = audio_output_get_info(obs_get_audio()))
		sample_rate = oai->samples_per_sec > 0 ? oai->samples_per_sec : 48000;
#endif
	const uint32_t frames = static_cast<uint32_t>(
		(static_cast<uint64_t>(sm_clamp_anti_pop_ms(duration_ms)) * sample_rate) / 1000u);
	audio_fade_total_frames_.store(frames, std::memory_order_relaxed);
	audio_fade_remaining_frames_.store(frames, std::memory_order_relaxed);
}

void sm_video_engine_t::set_loop(bool looping)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.loop = looping;
}

void sm_video_engine_t::set_end_behavior(sm_end_behavior_t behavior)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.end_behavior = behavior;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (obs_source_t *c = slots_[active_slot_]) {
		obs_data_t *s = obs_data_create();
		obs_data_set_bool(s, "clear_on_media_end", behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
		obs_source_update(c, s);
		obs_data_release(s);
	}
#endif
}

void sm_video_engine_t::set_scale_mode(sm_scale_mode_t mode)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.scale_mode = mode;
}

void sm_video_engine_t::set_speed_percent(int speed_percent)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.speed_percent = sm_clamp_speed_percent(speed_percent);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!slot_is_image_[active_slot_] && slots_[active_slot_]) {
		obs_data_t *s = obs_data_create();
		obs_data_set_int(s, "speed_percent", settings_.speed_percent);
		obs_source_update(slots_[active_slot_], s);
		obs_data_release(s);
	}
#endif
}

void sm_video_engine_t::set_audio_fade_out_ms(int fade_out_ms)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.audio_fade_out_ms = (fade_out_ms < 0) ? -1 : sm_clamp_fade_out_ms(fade_out_ms);
}

int sm_video_engine_t::effective_fade_out_ms_locked() const
{
	if (settings_.audio_fade_out_ms >= 0)
		return sm_clamp_fade_out_ms(settings_.audio_fade_out_ms);
	return sm_clamp_fade_out_ms(sm_global_config_get().audio_fade_out_ms);
}

void sm_video_engine_t::cancel_stop_fade_locked()
{
	stop_fade_active_ = false;
	stop_fade_elapsed_ms_ = 0.0;
	stop_fade_duration_ms_ = 0;
	if (audio_mixer_)
		audio_mixer_->cancel_stop_fade_out();
}

float sm_video_engine_t::transition_alpha() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return transition_alpha_;
}

sm_transition_type_t sm_video_engine_t::transition_type() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return active_transition_type_;
}

sm_scale_mode_t sm_video_engine_t::fading_scale_mode() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return fading_scale_mode_;
}

uint32_t sm_video_engine_t::fading_video_width() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (obs_source_t *src = slot_source_locked(fading_slot_))
		return obs_source_get_width(src);
#endif
	return 0;
}

uint32_t sm_video_engine_t::fading_video_height() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (obs_source_t *src = slot_source_locked(fading_slot_))
		return obs_source_get_height(src);
#endif
	return 0;
}

sm_video_status_t sm_video_engine_t::build_status_snapshot_locked() const
{
	sm_video_status_t st;
	st.file_path = settings_.file_path;
	st.item_type = settings_.item_type;
	st.state = state_;
	st.duration_ms = duration_ms_;
	st.position_ms = position_ms_;
	st.still_duration_ms = settings_.still_duration_ms;
	st.speed_percent = sm_clamp_speed_percent(settings_.speed_percent);
	st.transition_type = settings_.transition_type;
	st.volume_percent = settings_.volume_percent;
	st.looping = settings_.loop;
	st.autoplay = settings_.autoplay;
	st.restart_on_activate = settings_.restart_on_activate;
	st.scale_mode = settings_.scale_mode;
	st.end_behavior = settings_.end_behavior;
	st.trim_in_ms = settings_.trim_in_ms;
	st.trim_out_ms = settings_.trim_out_ms;
	st.crossfade_ms = settings_.crossfade_ms;
	st.width = width_;
	st.height = height_;
	st.error_message = last_error_;
	return st;
}

sm_video_status_t sm_video_engine_t::get_status() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	sm_video_status_t st = build_status_snapshot_locked();

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (slot_is_image_[active_slot_]) {
		st.duration_ms = std::max<int64_t>(0, settings_.still_duration_ms);
		if (obs_source_t *img = image_slots_[active_slot_]) {
			st.width = obs_source_get_width(img);
			st.height = obs_source_get_height(img);
		}
	} else if (obs_source_t *c = slots_[active_slot_]) {
		st.state = query_obs_state_locked();
		const int64_t obs_dur = obs_source_media_get_duration(c);
		const int64_t obs_pos = obs_source_media_get_time(c);
		if (obs_dur >= 0)
			st.duration_ms = obs_dur;
		if (obs_pos >= 0)
			st.position_ms = obs_pos;
		st.width = obs_source_get_width(c);
		st.height = obs_source_get_height(c);
	}
#endif
	return st;
}

uint32_t sm_video_engine_t::video_width() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (obs_source_t *src = slot_source_locked(active_slot_))
		return obs_source_get_width(src);
#endif
	return width_;
}

uint32_t sm_video_engine_t::video_height() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (obs_source_t *src = slot_source_locked(active_slot_))
		return obs_source_get_height(src);
#endif
	return height_;
}

float sm_video_engine_t::consume_captured_peak_level()
{
	return captured_peak_level_.exchange(0.0f, std::memory_order_relaxed);
}

void sm_video_engine_t::set_media_dimensions_for_test(uint32_t w, uint32_t h, int64_t duration_ms)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	width_ = w;
	height_ = h;
	duration_ms_ = std::max<int64_t>(0, duration_ms);
}

void sm_video_engine_t::set_position_for_test(int64_t position_ms)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	position_ms_ = std::max<int64_t>(0, position_ms);
}

void sm_video_engine_t::simulate_natural_end_for_test()
{
	handle_media_ended_event();
}

sm_video_engine_t::state_change_dispatch_t sm_video_engine_t::prepare_state_change_locked(sm_playback_state_t new_state,
											  const std::string &err)
{
	state_ = new_state;
	if (!err.empty())
		last_error_ = err;

	state_change_dispatch_t d;
	if (callbacks_.on_state_changed) {
		d.cb = callbacks_.on_state_changed;
		d.state = new_state;
		d.snapshot = build_status_snapshot_locked();
		d.pending = true;
	}
	return d;
}

void sm_video_engine_t::dispatch_state_change(const state_change_dispatch_t &d)
{
	if (d.pending && d.cb)
		d.cb(d.state, d.snapshot);
}

void sm_video_engine_t::handle_media_ended_event()
{
	state_change_dispatch_t sc;
	std::function<void(const sm_video_status_t &)> end_cb;
	sm_video_status_t snapshot;
	bool should_notify_end = false;
	bool should_restart_loop = false;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *restart_src = nullptr;
	int64_t restart_trim_in = 0;
#endif

	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (duration_ms_ > 0)
			position_ms_ = (settings_.trim_out_ms > settings_.trim_in_ms)
					       ? std::min(settings_.trim_out_ms, duration_ms_)
					       : duration_ms_;

		// Loop only when active in Program (never loop infinitely in Preview)
		if (settings_.loop && owner_active_) {
			still_elapsed_ms_ = 0.0;
			position_ms_ = slot_is_image_[active_slot_] ? 0 : settings_.trim_in_ms;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
			if (!slot_is_image_[active_slot_] && slots_[active_slot_]) {
				restart_src = obs_source_get_ref(slots_[active_slot_]);
				restart_trim_in = settings_.trim_in_ms;
			}
#endif
			sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
			should_restart_loop = true;
		} else {
			sc = prepare_state_change_locked(sm_playback_state_t::SM_MEDIA_STATE_ENDED);

			if (!manual_stop_pending_ && !restart_pending_ && !natural_end_fired_ &&
			    state_ == sm_playback_state_t::SM_MEDIA_STATE_ENDED) {
				natural_end_fired_ = true;
				should_notify_end = true;
				end_cb = callbacks_.on_natural_end;
				snapshot = build_status_snapshot_locked();
			}
		}
	}

	dispatch_state_change(sc);

	if (should_restart_loop) {
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		if (restart_src) {
			obs_source_media_restart(restart_src);
			if (restart_trim_in > 0)
				obs_source_media_set_time(restart_src, restart_trim_in);
			obs_source_release(restart_src);
		}
#endif
		return;
	}

	if (should_notify_end && end_cb)
		end_cb(snapshot);
}

} // namespace sm
