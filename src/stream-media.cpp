/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "stream-media.h"

#include "audio/audio-loudness.h"
#include "audio/audio-manager.h"
#include "audio/audio-mixer.h"
#include "automation/stream-automation.h"
#include "browser/browser-layer.h"
#include "canvas/canvas-manager.h"
#include "compositor/compositor.h"
#include "media/media-probe-cache.h"
#include "overlay/overlay-source.h"
#include "plugin-support.h"
#include "settings/settings.h"
#include "video/video-engine.h"
#include "websocket/websocket-api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/platform.h>
#endif

namespace sm {

namespace {

void (*g_refresh_drop_ui_cb)() = nullptr;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

class sm_source_instance_t;

std::mutex g_instance_map_mutex;
std::unordered_map<std::string, sm_source_instance_t *> g_instance_map;

struct sm_instance_lease_t {
	sm_source_instance_t *ptr = nullptr;
	obs_source_t *source_ref = nullptr;

	sm_instance_lease_t() = default;
	sm_instance_lease_t(sm_source_instance_t *p, obs_source_t *ref) : ptr(p), source_ref(ref) {}
	~sm_instance_lease_t()
	{
		if (source_ref)
			obs_source_release(source_ref);
	}
	sm_instance_lease_t(const sm_instance_lease_t &) = delete;
	sm_instance_lease_t &operator=(const sm_instance_lease_t &) = delete;
	sm_instance_lease_t(sm_instance_lease_t &&other) noexcept : ptr(other.ptr), source_ref(other.source_ref)
	{
		other.ptr = nullptr;
		other.source_ref = nullptr;
	}
	sm_instance_lease_t &operator=(sm_instance_lease_t &&other) noexcept
	{
		if (this != &other) {
			if (source_ref)
				obs_source_release(source_ref);
			ptr = other.ptr;
			source_ref = other.source_ref;
			other.ptr = nullptr;
			other.source_ref = nullptr;
		}
		return *this;
	}

	explicit operator bool() const { return ptr != nullptr; }
	bool operator==(std::nullptr_t) const { return ptr == nullptr; }
	bool operator!=(std::nullptr_t) const { return ptr != nullptr; }
	sm_source_instance_t *operator->() const { return ptr; }
	sm_source_instance_t *get() const { return ptr; }
};

void schedule_dock_refresh()
{
	if (!g_refresh_drop_ui_cb)
		return;
	if (obs_in_task_thread(OBS_TASK_UI)) {
		g_refresh_drop_ui_cb();
		return;
	}
	obs_queue_task(
		OBS_TASK_UI,
		[](void *) {
			if (g_refresh_drop_ui_cb)
				g_refresh_drop_ui_cb();
		},
		nullptr, false);
}

enum obs_monitoring_type to_obs_monitoring_type(sm_audio_monitoring_t mode)
{
	switch (mode) {
	case sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY:
		return OBS_MONITORING_TYPE_MONITOR_ONLY;
	case sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT:
		return OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT;
	case sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF:
	default:
		return OBS_MONITORING_TYPE_NONE;
	}
}

sm_audio_monitoring_t from_obs_monitoring_type(enum obs_monitoring_type type)
{
	switch (type) {
	case OBS_MONITORING_TYPE_MONITOR_ONLY:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY;
	case OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT;
	case OBS_MONITORING_TYPE_NONE:
	default:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF;
	}
}

enum obs_media_state to_obs_media_state(sm_playback_state_t st)
{
	switch (st) {
	case sm_playback_state_t::SM_MEDIA_STATE_OPENING:
		return OBS_MEDIA_STATE_OPENING;
	case sm_playback_state_t::SM_MEDIA_STATE_PLAYING:
		return OBS_MEDIA_STATE_PLAYING;
	case sm_playback_state_t::SM_MEDIA_STATE_PAUSED:
		return OBS_MEDIA_STATE_PAUSED;
	case sm_playback_state_t::SM_MEDIA_STATE_STOPPED:
		return OBS_MEDIA_STATE_STOPPED;
	case sm_playback_state_t::SM_MEDIA_STATE_ENDED:
		return OBS_MEDIA_STATE_ENDED;
	case sm_playback_state_t::SM_MEDIA_STATE_ERROR:
		return OBS_MEDIA_STATE_ERROR;
	case sm_playback_state_t::SM_MEDIA_STATE_NONE:
	default:
		return OBS_MEDIA_STATE_NONE;
	}
}

bool browser_settings_equal(const sm_browser_settings_t &a, const sm_browser_settings_t &b)
{
	return a.enabled == b.enabled && a.overlay_mode == b.overlay_mode && a.template_id == b.template_id &&
	       a.is_local_file == b.is_local_file && a.url == b.url && a.local_file == b.local_file &&
	       a.auto_resolution == b.auto_resolution && a.width == b.width && a.height == b.height &&
	       a.transparent == b.transparent && a.fps == b.fps && a.visible == b.visible &&
	       a.audio_enabled == b.audio_enabled &&
	       sm_template_data_signature(a.template_data) == sm_template_data_signature(b.template_data) &&
	       a.template_data.option_values == b.template_data.option_values &&
	       a.template_data.override_hide_on_stop == b.template_data.override_hide_on_stop &&
	       a.template_data.hide_on_stop == b.template_data.hide_on_stop;
}

std::string resolve_templates_dir_utf8()
{
	char *dir = obs_module_file("templates");
	if (dir) {
		std::string out(dir);
		bfree(dir);
		if (!out.empty())
			return out;
	}
	char *sample = obs_module_file(SM_BUILTIN_NEWS_GC_REL_PATH);
	if (sample) {
		std::string out = sm_path_to_utf8(sm_path_from_utf8(sample).parent_path());
		bfree(sample);
		return out;
	}
	return {};
}

const sm_overlay_template_def_t *resolve_template_def_in_registry(const std::vector<sm_overlay_template_def_t> &reg,
								  const std::string &template_id)
{
	if (template_id.empty())
		return nullptr;
	return sm_template_find_by_id(reg, template_id);
}

void materialize_browser_for_template(sm_browser_settings_t *bs, const std::vector<sm_overlay_template_def_t> &reg)
{
	if (!bs || bs->overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
		return;
	const sm_overlay_template_def_t *tpl = resolve_template_def_in_registry(reg, bs->template_id);
	if (tpl && !tpl->html_path.empty()) {
		bs->template_id = tpl->id;
		bs->is_local_file = true;
		bs->local_file = tpl->html_path;
	} else {
		bs->template_id.clear();
		bs->is_local_file = true;
		bs->local_file.clear();
		bs->url.clear();
	}
}

class sm_source_instance_t final : public sm_ws_target_t {
public:
	sm_source_instance_t(obs_data_t *settings, obs_source_t *owner)
		: owner_(owner), alive_(std::make_shared<std::atomic_bool>(true))
	{
		settings_ = sm_settings_load_from_data(settings);
		const bool had_playlist = !settings_.playlist.empty();
		sm_settings_sanitize_for_startup(&settings_);
		instance_uuid_ = settings_.instance_uuid;
		base_browser_settings_ = settings_.browser;
		canvas_.sync_with_obs();

		video_.set_callbacks({
			[this](sm_playback_state_t new_state, const sm_video_status_t &status) {
				if (new_state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED)
					automation_.on_paused();
				else if (new_state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING)
					automation_.on_resumed();
				sm_websocket_emit_media_state(instance_uuid_, source_name(), new_state,
							      status.file_path);
				dispatch_browser_state_event(status);
			},
			[this](const sm_video_status_t &status) { handle_natural_video_end(status); },
			[this](const std::string &err) {
				sm_websocket_emit_error(instance_uuid_, source_name(), err);
			},
		});

		browser_.set_on_state_changed([this](const sm_browser_status_t &st) {
			sm_websocket_emit_overlay_state(instance_uuid_, source_name(), st);
		});

		video_.set_audio_mixer(&audio_mixer_);
		browser_.set_audio_mixer(&audio_mixer_);
		video_.initialize(owner_);
		browser_.initialize(owner_);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());

		apply_all_settings(settings_, false);
		if (had_playlist)
			sync_settings_to_obs_data();

		{
			std::lock_guard<std::mutex> lock(g_instance_map_mutex);
			g_instance_map[instance_uuid_] = this;
		}
		sm_websocket_router_t::instance().register_instance(instance_uuid_, this);
		schedule_dock_refresh();
	}

	~sm_source_instance_t() override
	{
		alive_->store(false);
		sm_websocket_router_t::instance().unregister_instance(instance_uuid_);
		{
			std::lock_guard<std::mutex> lock(g_instance_map_mutex);
			g_instance_map.erase(instance_uuid_);
		}
		video_.set_callbacks({});
		browser_.set_on_state_changed({});
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			browser_preview_active_ = false;
			sm_overlay_remove_preview_file(browser_preview_file_path_);
			browser_preview_file_path_.clear();
			browser_preview_payload_.clear();
		}
		video_.shutdown();
		browser_.shutdown();
		compositor_.release_graphics();
		schedule_dock_refresh();
	}

	obs_source_t *owner_source() const { return owner_; }

	void on_load(obs_data_t *settings)
	{
		if (!owner_ || !settings)
			return;
		if (!obs_data_get_bool(settings, "audio_mixers_initialized")) {
			if (obs_source_get_audio_mixers(owner_) == 0)
				obs_source_set_audio_mixers(owner_, 0x3Fu);
			obs_data_set_bool(settings, "audio_mixers_initialized", true);
		}
		const sm_audio_monitoring_t obs_mon = from_obs_monitoring_type(obs_source_get_monitoring_type(owner_));
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.audio_monitoring = obs_mon;
		}
		video_.set_audio_monitoring(obs_mon);
		audio_.set_monitoring_mode(obs_mon);
	}

	void update(obs_data_t *settings)
	{
		sm_source_settings_t next = sm_settings_load_from_data(settings);
		const auto st = video_.get_status().state;
		const bool busy = (st == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
				   st == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
				   st == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (next.playlist.empty() && !settings_.playlist.empty()) {
				next.playlist = settings_.playlist;
				next.active_item_id = settings_.active_item_id;
				next.sequential_playback = settings_.sequential_playback;
				next.playlist_loop = settings_.playlist_loop;
			}
			if (next.watch_folder_path.empty() && !settings_.watch_folder_path.empty()) {
				next.watch_folder_enabled = settings_.watch_folder_enabled;
				next.watch_folder_path = settings_.watch_folder_path;
				next.watch_folder_include_images = settings_.watch_folder_include_images;
				next.watch_folder_auto_remove_missing = settings_.watch_folder_auto_remove_missing;
			}
			if (busy && !settings_.active_item_id.empty()) {
				next.video = settings_.video;
			}
			base_browser_settings_ = next.browser;
			if (!overlay_reset_on_stop_ && !settings_.active_item_id.empty()) {
				next.browser = active_item_browser_settings_locked(sm_get_all_overlay_templates());
			} else {
				materialize_browser_for_template(&next.browser, sm_get_all_overlay_templates());
			}
		}
		const uint64_t gen_before = browser_.content_generation();
		apply_all_settings(next, true);
		dispatch_template_event(browser_.content_generation() != gen_before);
		schedule_dock_refresh();
	}

	void video_tick(float seconds)
	{
		video_.tick(seconds);

		if (canvas_.sync_with_obs()) {
			browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		}

		const sm_video_status_t vst = video_.get_status();

		// Drive post-load template replay burst, delayed Program overlay reveal, and auto-hide timer
		{
			const double dt_ms = static_cast<double>(seconds) * 1000.0;
			std::string replay_payload;
			bool trigger_auto_show = false;
			bool trigger_auto_show_browser = false;
			bool trigger_auto_hide = false;
			const bool in_program = video_.is_owner_active();
			const bool playback_live = (vst.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
						    vst.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			{
				std::lock_guard<std::mutex> lock(state_mutex_);
				if (template_replay_1_ms_ > 0.0) {
					template_replay_1_ms_ -= dt_ms;
					if (template_replay_1_ms_ <= 0.0) {
						template_replay_1_ms_ = 0.0;
						replay_payload = last_template_payload_;
					}
				}
				if (template_replay_2_ms_ > 0.0) {
					template_replay_2_ms_ -= dt_ms;
					if (template_replay_2_ms_ <= 0.0) {
						template_replay_2_ms_ = 0.0;
						if (replay_payload.empty())
							replay_payload = last_template_payload_;
					}
				}
				if (template_replay_3_ms_ > 0.0) {
					template_replay_3_ms_ -= dt_ms;
					if (template_replay_3_ms_ <= 0.0) {
						template_replay_3_ms_ = 0.0;
						if (replay_payload.empty())
							replay_payload = last_template_payload_;
					}
				}
				const bool active_is_image =
					(settings_.video.item_type == sm_item_type_t::SM_ITEM_IMAGE &&
					 !settings_.active_item_id.empty());
				if (template_auto_show_pending_ && in_program && (playback_live || active_is_image) &&
				    !overlay_reset_on_stop_) {
					template_auto_show_delay_ms_ -= dt_ms;
					if (template_auto_show_delay_ms_ <= 0.0) {
						template_auto_show_pending_ = false;
						template_auto_show_delay_ms_ = 0.0;
						trigger_auto_show = true;
						trigger_auto_show_browser = template_auto_show_for_browser_;
					}
				}
				if (template_auto_hide_ms_ > 0.0) {
					template_auto_hide_ms_ -= dt_ms;
					if (template_auto_hide_ms_ <= 0.0) {
						template_auto_hide_ms_ = 0.0;
						trigger_auto_hide = true;
					}
				}
			}
			if (!replay_payload.empty()) {
				browser_.dispatch_js_event("streammedia:template", replay_payload);
			}
			if (trigger_auto_show) {
				if (trigger_auto_show_browser) {
					set_overlay_visible_runtime(true);
					arm_active_item_auto_hide_if_configured();
					schedule_dock_refresh();
				} else {
					std::string active_id;
					{
						std::lock_guard<std::mutex> lock(state_mutex_);
						active_id = settings_.active_item_id;
					}
					if (show_template_overlay(active_id))
						arm_active_item_auto_hide_if_configured();
				}
			}
			if (trigger_auto_hide) {
				std::string active_id;
				bool is_browser_mode = false;
				{
					std::lock_guard<std::mutex> lock(state_mutex_);
					active_id = settings_.active_item_id;
					is_browser_mode = (settings_.browser.overlay_mode ==
							   sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER);
				}
				if (is_browser_mode)
					set_overlay_visible_runtime(false);
				else
					clear_template_overlay(active_id, "");
			}
		}

		if (vst.state != sm_playback_state_t::SM_MEDIA_STATE_PLAYING)
			return;

		sm_playlist_item_t active_copy;
		bool has_active_item = false;
		bool cue_already_fired = false;
		std::string next_title;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (const auto &it : settings_.playlist) {
				if (it.id == settings_.active_item_id) {
					active_copy = it;
					has_active_item = true;
					break;
				}
			}
			cue_already_fired = cue_fired_for_playback_;
			next_title = resolve_next_title_locked();
		}

		// Sync Broadcast Audio DSP when offline LUFS finishes or Global Audio settings change
		if (has_active_item) {
			const uint64_t cur_probe_rev = sm_media_probe_cache_t::instance().revision();
			const sm_global_config_t gcfg = sm_global_config_get();
			if (cur_probe_rev != last_dsp_probe_rev_ ||
			    gcfg.audio_normalize_enabled != last_dsp_norm_enabled_ ||
			    gcfg.audio_target_lufs != last_dsp_target_lufs_ ||
			    gcfg.audio_max_gain_db != last_dsp_max_gain_db_) {
				sync_active_item_audio_dsp(active_copy, gcfg, cur_probe_rev);
			}
		}

		const sm_trim_eval_t trim = sm_video_evaluate_trim(
			vst.position_ms, vst.duration_ms, vst.trim_in_ms, vst.trim_out_ms, vst.looping);

		if (has_active_item && active_copy.cue_remaining_ms > 0 &&
		    sm_automation_should_fire_cue(vst.position_ms, trim.effective_end_ms, active_copy.cue_remaining_ms,
						  cue_already_fired)) {
			bool fire_tpl_on_cue = false;
			int auto_hide_sec = 0;
			const auto reg = sm_get_all_overlay_templates();
			{
				std::lock_guard<std::mutex> lock(state_mutex_);
				cue_fired_for_playback_ = true;
				for (auto &it : settings_.playlist) {
					if (it.id != active_copy.id)
						continue;
					const bool uses_tpl =
						(it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE) ||
						(it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT &&
						 base_browser_settings_.overlay_mode ==
							 sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE);
					if (uses_tpl) {
						const std::string eff_tpl_id =
							(it.overlay_mode ==
								 sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE &&
							 !it.overlay_template_id.empty())
								? it.overlay_template_id
								: base_browser_settings_.template_id;
						const auto *tpl_def = resolve_template_def_in_registry(reg, eff_tpl_id);
						const auto start_b = sm_template_resolve_start_behavior(
							tpl_def, &base_browser_settings_.template_data,
							&it.overlay_template_data);
						if (start_b == sm_template_start_behavior_t::SM_TPL_START_ON_CUE) {
							if (sm_template_show_armed_or_first(&it.overlay_template_data,
											    true)) {
								fire_tpl_on_cue = true;
								auto_hide_sec = sm_template_resolve_auto_hide_sec(
									tpl_def, &base_browser_settings_.template_data,
									&it.overlay_template_data);
							}
						}
					}
					break;
				}
				if (fire_tpl_on_cue && auto_hide_sec > 0)
					template_auto_hide_ms_ = static_cast<double>(auto_hide_sec) * 1000.0;
			}
			if (active_copy.cue_show_overlay || fire_tpl_on_cue) {
				set_overlay_visible_runtime(true);
			}
			if (fire_tpl_on_cue) {
				dispatch_template_event(false);
				schedule_dock_refresh();
			}
			sm_websocket_emit_cue_point(settings_.instance_uuid, source_name(), active_copy.id,
						    trim.effective_remaining_ms);

			const sm_browser_js_event_t cue_evt = build_js_payload(
				vst, active_copy.id, active_copy.title, active_copy.note, active_copy.color_tag,
				next_title, trim.effective_remaining_ms);
			browser_.dispatch_js_event("streammedia:cue", sm_browser_build_js_event_json(cue_evt));
		}

		// Dispatch periodic 250ms streammedia:time event to Browser Layer + evaluate NEXT video preload
		time_event_accum_ms_ += static_cast<double>(seconds) * 1000.0;
		if (time_event_accum_ms_ >= 250.0) {
			time_event_accum_ms_ = 0.0;
			const std::string item_id = has_active_item ? active_copy.id : "";
			const std::string title = has_active_item ? active_copy.title : "";
			const std::string note = has_active_item ? active_copy.note : "";
			const sm_item_color_t color_tag =
				has_active_item ? active_copy.color_tag : sm_item_color_t::SM_COLOR_NONE;
			const sm_browser_js_event_t time_evt = build_js_payload(
				vst, item_id, title, note, color_tag, next_title, trim.effective_remaining_ms);
			browser_.dispatch_js_event("streammedia:time", sm_browser_build_js_event_json(time_evt));

			// Preload NEXT video ~5s before the end of the active video (when enabled globally)
			const bool want_preload = sm_global_config_get().preload_next_video && !vst.looping &&
						  trim.effective_remaining_ms > 0 &&
						  trim.effective_remaining_ms <= 5000;
			if (want_preload) {
				sm_playlist_item_t next_item;
				bool found_next = false;
				{
					std::lock_guard<std::mutex> lock(state_mutex_);
					std::string next_id;
					resolve_next_item_locked(&next_id, nullptr);
					if (!next_id.empty() && next_id != settings_.active_item_id) {
						for (const auto &it : settings_.playlist) {
							if (it.id == next_id &&
							    it.item_type != sm_item_type_t::SM_ITEM_HEADER &&
							    !it.file_path.empty()) {
								next_item = it;
								found_next = true;
								break;
							}
						}
					}
				}
				if (found_next) {
					std::string current_preloaded_id;
					{
						std::lock_guard<std::mutex> lock(state_mutex_);
						current_preloaded_id = preloaded_item_id_;
					}
					if (current_preloaded_id != next_item.id ||
					    video_.preloaded_file_path() != next_item.file_path) {
						sm_video_settings_t nvs;
						nvs.file_path = next_item.file_path;
						nvs.item_type = next_item.item_type;
						nvs.still_duration_ms = std::max<int64_t>(0, next_item.still_duration_ms);
						nvs.speed_percent = sm_clamp_speed_percent(next_item.speed_percent);
						nvs.transition_type = next_item.transition_type;
						nvs.volume_percent = 100.0;
						nvs.loop = next_item.loop;
						nvs.scale_mode = next_item.scale_mode;
						nvs.end_behavior = next_item.end_behavior;
						nvs.trim_in_ms = std::max<int64_t>(0, next_item.trim_in_ms);
						nvs.trim_out_ms = std::max<int64_t>(0, next_item.trim_out_ms);
						nvs.crossfade_ms = sm_clamp_crossfade_ms(next_item.crossfade_ms);
						nvs.audio_gain_db = next_item.audio_gain_db;
						nvs.audio_norm_mode = next_item.audio_norm_mode;
						nvs.audio_fade_out_ms = next_item.audio_fade_out_ms;
						if (video_.preload_next(nvs)) {
							std::lock_guard<std::mutex> lock(state_mutex_);
							preloaded_item_id_ = next_item.id;
						}
					}
				} else {
					bool had_preloaded = false;
					{
						std::lock_guard<std::mutex> lock(state_mutex_);
						had_preloaded = !preloaded_item_id_.empty();
						preloaded_item_id_.clear();
					}
					if (had_preloaded)
						video_.clear_preloaded();
				}
			} else if (!sm_global_config_get().preload_next_video || vst.looping ||
				   trim.effective_remaining_ms > 6000) {
				bool had_preloaded = false;
				{
					std::lock_guard<std::mutex> lock(state_mutex_);
					had_preloaded = !preloaded_item_id_.empty();
					preloaded_item_id_.clear();
				}
				if (had_preloaded)
					video_.clear_preloaded();
			}
		}
	}

	void video_render(gs_effect_t *)
	{
		// Capture a consistent refcounted video snapshot BEFORE acquiring state_mutex_
		// to prevent AB-BA deadlocks with video_.mutex_ and torn crossfade geometry.
		const sm_video_render_snapshot_t vsnap = video_.capture_render_snapshot();
		obs_source_t *browser_child = browser_.child_source();

		sm_composition_input_t input;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			input.canvas_width = canvas_.width();
			input.canvas_height = canvas_.height();
			input.has_video_source = (vsnap.video_child != nullptr);
			input.video_width = vsnap.video_width;
			input.video_height = vsnap.video_height;
			input.scale_mode = settings_.video.scale_mode;
			input.clear_video_on_end =
				(settings_.video.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
			input.video_ended_or_stopped = (vsnap.state == sm_playback_state_t::SM_MEDIA_STATE_ENDED ||
							vsnap.state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);

			input.has_fading_video = (vsnap.fading_child != nullptr && vsnap.transition_alpha < 1.0f);
			input.fading_video_width = vsnap.fading_width;
			input.fading_video_height = vsnap.fading_height;
			input.fading_scale_mode = vsnap.fading_scale_mode;
			input.transition_alpha = vsnap.transition_alpha;
			input.transition_type = vsnap.transition_type;

			input.has_browser_source = (browser_child != nullptr);
			input.browser_enabled = browser_preview_active_ || settings_.browser.enabled;
			input.browser_visible = browser_preview_active_ || settings_.browser.visible;
			input.browser_auto_resolution = settings_.browser.auto_resolution;
			input.browser_manual_width = settings_.browser.width;
			input.browser_manual_height = settings_.browser.height;
		}

		const sm_composition_plan_t plan = sm_compositor_build_plan(input);
		compositor_.render(vsnap.video_child, vsnap.fading_child, browser_child, plan);
	}

	void on_activate(bool active)
	{
		bool restart_on_act = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			restart_on_act = settings_.video.restart_on_activate;
			if (active && restart_on_act)
				cue_fired_for_playback_ = false;
		}
		if (active && restart_on_act)
			automation_.reset_for_new_playback();
		const bool auto_stopped = video_.on_owner_activate(active);
		browser_.on_owner_activate(active);
		if (active) {
			const auto vst = video_.get_status().state;
			if (vst == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
			    vst == sm_playback_state_t::SM_MEDIA_STATE_OPENING) {
				bool marked = false;
				{
					std::lock_guard<std::mutex> lock(state_mutex_);
					if (!settings_.active_item_id.empty()) {
						for (auto &it : settings_.playlist) {
							if (it.id == settings_.active_item_id && !it.played) {
								it.played = true;
								marked = true;
								break;
							}
						}
					}
				}
				if (marked) {
					sync_settings_to_obs_data();
					schedule_dock_refresh();
				}
			}
			if (vst == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
			    vst == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
			    vst == sm_playback_state_t::SM_MEDIA_STATE_PAUSED)
				restore_active_item_overlay_if_pending();
			trigger_active_item_overlay_on_stage_change(true);
		} else {
			{
				std::lock_guard<std::mutex> lock(state_mutex_);
				template_auto_show_pending_ = false;
				template_auto_show_delay_ms_ = 0.0;
			}
			if (video_.is_owner_showing())
				trigger_active_item_overlay_on_stage_change(false);
		}
		if (auto_stopped) {
			automation_.on_manual_stop();
			hide_overlay_on_playback_stop();
			schedule_dock_refresh();
		}
	}

	void on_show(bool showing)
	{
		const bool auto_stopped = video_.on_owner_show(showing);
		browser_.on_owner_show(showing);
		if (showing && !video_.is_owner_active()) {
			trigger_active_item_overlay_on_stage_change(false);
		}
		if (auto_stopped) {
			automation_.on_manual_stop();
			hide_overlay_on_playback_stop();
			schedule_dock_refresh();
		}
	}

	void enum_active_sources(obs_source_enum_proc_t callback, void *param)
	{
		video_.enum_child_sources(owner_, callback, param);
		if (obs_source_t *b = browser_.child_source())
			callback(owner_, b, param);
	}

	uint32_t width() const { return canvas_.width(); }
	uint32_t height() const { return canvas_.height(); }
	bool in_program() const { return video_.is_owner_active(); }
	bool in_preview() const { return video_.is_owner_showing() && !video_.is_owner_active(); }
	float audio_peak_level()
	{
		const float linear = std::max(audio_.consume_peak_level(), video_.consume_captured_peak_level());
		return sm_audio_linear_to_vu_meter(linear);
	}
	sm_audio_monitoring_t audio_monitoring() const
	{
		return owner_ ? from_obs_monitoring_type(obs_source_get_monitoring_type(owner_))
			      : audio_.monitoring_mode();
	}
	bool is_muted() const { return owner_ ? obs_source_muted(owner_) : false; }

	bool set_muted(bool muted)
	{
		if (!owner_)
			return false;
		obs_source_set_muted(owner_, muted);
		schedule_dock_refresh();
		return true;
	}

	bool set_audio_monitoring(sm_audio_monitoring_t mode)
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.audio_monitoring = mode;
		}
		video_.set_audio_monitoring(mode);
		audio_.set_monitoring_mode(mode);
		if (owner_)
			obs_source_set_monitoring_type(owner_, to_obs_monitoring_type(mode));
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	// Dock / Scene Playlist Operations
	sm_add_videos_result_t add_videos(const std::vector<std::string> &file_paths, bool play_immediately,
					  bool allow_duplicates = false, const std::string &target_block_id = "")
	{
		sm_add_videos_result_t res;
		if (file_paths.empty())
			return res;

		const auto st = video_.get_status().state;
		const bool busy = (st == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
				   st == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
				   st == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
		bool studio_mode = false;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		studio_mode = obs_frontend_preview_program_mode_active();
#endif
		if (busy || studio_mode)
			play_immediately = false;

		std::string first_new_id;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			int insert_pos = static_cast<int>(settings_.playlist.size());
			int dup_lo = 0;
			int dup_hi = static_cast<int>(settings_.playlist.size());
			if (!target_block_id.empty()) {
				const int blk_idx = sm_playlist_find_block_index_by_id(settings_.playlist, target_block_id);
				if (blk_idx >= 0) {
					const sm_block_range_t r =
						sm_playlist_find_block_range(settings_.playlist, blk_idx);
					insert_pos = r.end_index;
					dup_lo = r.start_index;
					dup_hi = r.end_index;
				}
			}

			for (const auto &path : file_paths) {
				if (path.empty())
					continue;
				if (!allow_duplicates &&
				    sm_playlist_contains_file_in_range(settings_.playlist, path, dup_lo, dup_hi)) {
					++res.duplicate_count;
					res.duplicate_paths.push_back(path);
					continue;
				}
				sm_playlist_item_t item = sm_playlist_make_item_from_path(path);
				item.scale_mode = settings_.default_item_scale;
				item.end_behavior = settings_.default_item_end_behavior;
				item.crossfade_ms = sm_clamp_crossfade_ms(settings_.default_item_crossfade_ms);
				item.transition_type = settings_.default_item_transition;
				item.target_scene_on_end = settings_.default_item_target_scene;
				if (first_new_id.empty())
					first_new_id = item.id;
				settings_.playlist.insert(settings_.playlist.begin() + insert_pos, std::move(item));
				++insert_pos;
				++dup_hi;
				++res.added_count;
			}
		}
		if (first_new_id.empty())
			return res;

		if (play_immediately) {
			play_playlist_item_by_id(first_new_id);
			return res;
		}

		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return res;
	}

	bool update_source_profile(const sm_source_profile_t &profile)
	{
		if (owner_ && !profile.source_name.empty()) {
			const char *cur_name = obs_source_get_name(owner_);
			if (!cur_name || profile.source_name != cur_name)
				obs_source_set_name(owner_, profile.source_name.c_str());
		}
		bool apply_base_browser_now = false;
		sm_browser_settings_t bs_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.source_role = profile.source_role;
			settings_.sequential_playback = profile.sequential_playback;
			settings_.playlist_loop = profile.playlist_loop;
			settings_.isolate_blocks = profile.isolate_blocks;
			settings_.scene_leave_action = profile.scene_leave_action;
			settings_.duplicate_policy = profile.duplicate_policy;
			settings_.default_item_scale = profile.default_item_scale;
			settings_.default_item_end_behavior = profile.default_item_end_behavior;
			settings_.default_item_crossfade_ms = sm_clamp_crossfade_ms(profile.default_item_crossfade_ms);
			settings_.default_item_transition = profile.default_item_transition;
			settings_.default_item_target_scene = profile.default_item_target_scene;
			settings_.stop_stream_on_playlist_end = profile.stop_stream_on_playlist_end;
			settings_.playlist_stop_stream_target = profile.playlist_stop_stream_target;
			if (profile.apply_defaults_to_existing) {
				for (auto &it : settings_.playlist) {
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						continue;
					it.scale_mode = settings_.default_item_scale;
					it.end_behavior = settings_.default_item_end_behavior;
					it.crossfade_ms = settings_.default_item_crossfade_ms;
					it.transition_type = settings_.default_item_transition;
					it.target_scene_on_end = settings_.default_item_target_scene;
				}
			}
			if (profile.update_watch_folder) {
				settings_.watch_folder_enabled = profile.watch_folder_enabled;
				settings_.watch_folder_path = profile.watch_folder_path;
				settings_.watch_folder_include_images = profile.watch_folder_include_images;
				settings_.watch_folder_auto_remove_missing = profile.watch_folder_auto_remove_missing;
			}
			if (profile.update_browser) {
				const bool base_browser_changed =
					!browser_settings_equal(base_browser_settings_, profile.browser);
				base_browser_settings_ = profile.browser;
				if (base_browser_changed) {
					const auto reg = sm_get_all_overlay_templates();
					if (overlay_reset_on_stop_ || settings_.active_item_id.empty()) {
						settings_.browser = base_browser_settings_;
						materialize_browser_for_template(&settings_.browser, reg);
					} else {
						settings_.browser = active_item_browser_settings_locked(reg);
					}
					bs_copy = settings_.browser;
					apply_base_browser_now = true;
				}
			}
		}
		video_.set_scene_leave_action(profile.scene_leave_action);
		if (apply_base_browser_now) {
			const uint64_t gen_before = browser_.content_generation();
			apply_browser_runtime_settings(bs_copy);
			dispatch_template_event(browser_.content_generation() != gen_before);
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool duplicate_playlist_item(const std::string &item_id)
	{
		if (item_id.empty())
			return false;
		bool duplicated = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (size_t i = 0; i < settings_.playlist.size(); ++i) {
				if (settings_.playlist[i].id == item_id &&
				    settings_.playlist[i].item_type != sm_item_type_t::SM_ITEM_HEADER) {
					sm_playlist_item_t copy = settings_.playlist[i];
					copy.id = sm_generate_uuid();
					copy.played = false;
					settings_.playlist.insert(
						settings_.playlist.begin() + static_cast<ptrdiff_t>(i + 1),
						std::move(copy));
					duplicated = true;
					break;
				}
			}
		}
		if (duplicated) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return duplicated;
	}

	bool duplicate_block(const std::string &block_id)
	{
		if (block_id.empty())
			return false;
		bool duplicated = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int blk_idx = sm_playlist_find_block_index_by_id(settings_.playlist, block_id);
			if (blk_idx >= 0) {
				const sm_block_range_t r = sm_playlist_find_block_range(settings_.playlist, blk_idx);
				std::vector<sm_playlist_item_t> clones;
				clones.reserve(static_cast<size_t>(r.end_index - blk_idx));
				for (int i = blk_idx; i < r.end_index; ++i) {
					sm_playlist_item_t c = settings_.playlist[static_cast<size_t>(i)];
					c.id = sm_generate_uuid();
					c.played = false;
					if (i == blk_idx)
						c.title += " (2)";
					clones.push_back(std::move(c));
				}
				settings_.playlist.insert(settings_.playlist.begin() + r.end_index,
							  std::make_move_iterator(clones.begin()),
							  std::make_move_iterator(clones.end()));
				duplicated = true;
			}
		}
		if (duplicated) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return duplicated;
	}

	bool rename_playlist_item(const std::string &item_id, const std::string &new_title)
	{
		if (item_id.empty() || new_title.empty())
			return false;
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					it.title = new_title;
					changed = true;
					break;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool insert_block_from_template(const sm_block_template_t &tpl, const std::string &override_title)
	{
		std::vector<sm_playlist_item_t> items = sm_block_instantiate_from_template(tpl, override_title);
		if (items.empty())
			return false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : items)
				settings_.playlist.push_back(std::move(it));
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool play_block(const std::string &block_id)
	{
		int first_idx = -1;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int blk_idx = sm_playlist_find_block_index_by_id(settings_.playlist, block_id);
			if (blk_idx < 0)
				return false;
			first_idx = sm_playlist_find_first_playable_in_block(
				settings_.playlist, blk_idx,
				[](const std::string &p) { return sm_video_validate_media_file(p, true).valid; });
			if (first_idx < 0)
				return false;
			active_block_id_ = block_id;
			block_replaying_opener_once_ = false;
		}
		return play_playlist_item_by_index(first_idx);
	}

	std::string active_block_id() const
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return active_block_id_;
	}

	bool upsert_playlist_item(const sm_playlist_item_t &item, bool play_now)
	{
		const bool is_header = (item.item_type == sm_item_type_t::SM_ITEM_HEADER);
		if (!is_header && item.file_path.empty())
			return false;
		if (is_header)
			play_now = false;
		const std::string target_id = item.id.empty() ? sm_generate_uuid() : item.id;
		sm_playlist_item_t copy = item;
		copy.id = target_id;
		copy.volume_percent = 100.0;
		copy.crossfade_ms = sm_clamp_crossfade_ms(copy.crossfade_ms);
		copy.speed_percent = sm_clamp_speed_percent(copy.speed_percent);
		copy.still_duration_ms = std::max<int64_t>(0, copy.still_duration_ms);
		if (!is_header && sm_is_supported_image_extension(copy.file_path))
			copy.item_type = sm_item_type_t::SM_ITEM_IMAGE;

		const auto vst = video_.get_status().state;
		const bool playback_active = (vst == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
					      vst == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
					      vst == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);

		bool is_currently_active = false;
		bool same_file = false;
		bool apply_browser_now = false;
		sm_browser_settings_t bs_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			auto it = std::find_if(settings_.playlist.begin(), settings_.playlist.end(),
					       [&](const sm_playlist_item_t &x) { return x.id == target_id; });
			bool overlay_changed = false;
			if (it != settings_.playlist.end()) {
				overlay_changed =
					(it->use_custom_overlay != copy.use_custom_overlay ||
					 it->overlay_visible != copy.overlay_visible ||
					 it->overlay_is_local_file != copy.overlay_is_local_file ||
					 it->overlay_url != copy.overlay_url ||
					 it->overlay_local_file != copy.overlay_local_file ||
					 it->overlay_mode != copy.overlay_mode ||
					 it->overlay_template_id != copy.overlay_template_id ||
					 sm_template_data_signature(it->overlay_template_data) !=
						 sm_template_data_signature(copy.overlay_template_data) ||
					 it->overlay_template_data.option_values !=
						 copy.overlay_template_data.option_values);
				*it = copy;
			} else {
				overlay_changed = (copy.use_custom_overlay ||
						   copy.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT);
				settings_.playlist.push_back(copy);
			}
			is_currently_active = (!is_header && settings_.active_item_id == target_id);
			if (!play_now && is_currently_active) {
				same_file = (settings_.video.file_path == copy.file_path);
				if (same_file) {
					settings_.video.item_type = copy.item_type;
					settings_.video.still_duration_ms = copy.still_duration_ms;
					settings_.video.speed_percent = copy.speed_percent;
					settings_.video.transition_type = copy.transition_type;
					settings_.video.volume_percent = copy.volume_percent;
					settings_.video.loop = copy.loop;
					settings_.video.scale_mode = copy.scale_mode;
					settings_.video.end_behavior = copy.end_behavior;
					settings_.video.trim_in_ms = std::max<int64_t>(0, copy.trim_in_ms);
					settings_.video.trim_out_ms = std::max<int64_t>(0, copy.trim_out_ms);
					settings_.video.crossfade_ms = copy.crossfade_ms;
					settings_.video.audio_gain_db = copy.audio_gain_db;
					settings_.video.audio_norm_mode = copy.audio_norm_mode;
					settings_.video.audio_fade_out_ms = copy.audio_fade_out_ms;
					settings_.automation.stop_stream_on_video_end = copy.stop_stream_on_end;
				}
				const bool ended_frozen =
					(vst == sm_playback_state_t::SM_MEDIA_STATE_ENDED &&
					 settings_.video.end_behavior != sm_end_behavior_t::SM_END_CLEAR_SCREEN &&
					 !overlay_reset_on_stop_);
				if (overlay_changed) {
					if (playback_active || ended_frozen) {
						overlay_reset_on_stop_ = false;
						bs_copy = active_item_browser_settings_locked(
							sm_get_all_overlay_templates());
						settings_.browser = bs_copy;
						apply_browser_now = true;
					} else {
						overlay_reset_on_stop_ = true;
					}
				}
			}
		}

		if (play_now)
			return play_playlist_item_by_id(target_id);

		if (apply_browser_now) {
			const uint64_t gen_before = browser_.content_generation();
			apply_browser_runtime_settings(bs_copy);
			dispatch_template_event(browser_.content_generation() != gen_before);
		}

		if (is_currently_active && same_file) {
			video_.set_volume(copy.volume_percent);
			video_.set_scale_mode(copy.scale_mode);
			video_.set_loop(copy.loop);
			video_.set_end_behavior(copy.end_behavior);
			video_.set_speed_percent(copy.speed_percent);
			video_.set_audio_fade_out_ms(copy.audio_fade_out_ms);
			automation_.set_stop_stream_on_video_end(copy.stop_stream_on_end);
			automation_.set_looping(copy.loop);
			audio_.set_video_volume_percent(copy.volume_percent);
			sync_active_item_audio_dsp(copy, sm_global_config_get(),
						   sm_media_probe_cache_t::instance().revision());
		}

		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool insert_header_item(const std::string &title, sm_item_color_t color, int insert_index)
	{
		sm_playlist_item_t hdr = sm_playlist_make_header_item(title, color);
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int total = static_cast<int>(settings_.playlist.size());
			if (insert_index >= 0 && insert_index <= total)
				settings_.playlist.insert(settings_.playlist.begin() + insert_index, std::move(hdr));
			else
				settings_.playlist.push_back(std::move(hdr));
			recompute_active_block_locked();
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool toggle_header_collapsed(const std::string &item_id)
	{
		if (item_id.empty())
			return false;
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id && it.item_type == sm_item_type_t::SM_ITEM_HEADER) {
					it.header_collapsed = !it.header_collapsed;
					changed = true;
					break;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool set_queued_next_item(const std::string &item_id)
	{
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (item_id.empty()) {
				if (!settings_.queued_next_item_id.empty()) {
					settings_.queued_next_item_id.clear();
					changed = true;
				}
			} else {
				const auto it = std::find_if(settings_.playlist.begin(), settings_.playlist.end(),
							     [&](const sm_playlist_item_t &x) {
								     return x.id == item_id &&
									    x.item_type !=
										    sm_item_type_t::SM_ITEM_HEADER;
							     });
				if (it == settings_.playlist.end())
					return false;
				if (settings_.queued_next_item_id != item_id) {
					settings_.queued_next_item_id = item_id;
					changed = true;
				}
			}
		}
		if (changed)
			schedule_dock_refresh();
		return true;
	}

	int relocate_items_batch(const std::vector<sm_relocate_match_t> &matches)
	{
		if (matches.empty())
			return 0;
		int count = 0;
		bool active_changed = false;
		sm_playlist_item_t active_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (const auto &m : matches) {
				if (m.item_id.empty() || m.new_file_path.empty())
					continue;
				for (auto &it : settings_.playlist) {
					if (it.id == m.item_id && it.item_type != sm_item_type_t::SM_ITEM_HEADER) {
						it.file_path = m.new_file_path;
						++count;
						if (settings_.active_item_id == m.item_id) {
							active_changed = true;
							active_copy = it;
						}
						break;
					}
				}
			}
		}
		if (count > 0) {
			if (active_changed)
				apply_item_runtime_config(active_copy, false);
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return count;
	}

	bool set_watch_folder(bool enabled, const std::string &folder_path, bool include_images,
			      bool auto_remove_missing)
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.watch_folder_enabled = enabled;
			settings_.watch_folder_path = folder_path;
			settings_.watch_folder_include_images = include_images;
			settings_.watch_folder_auto_remove_missing = auto_remove_missing;
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	void fill_dock_snapshot_extras(sm_scene_dock_snapshot_t &snap) const
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		snap.watch_folder_enabled = settings_.watch_folder_enabled;
		snap.watch_folder_path = settings_.watch_folder_path;
		snap.watch_folder_include_images = settings_.watch_folder_include_images;
		snap.watch_folder_auto_remove_missing = settings_.watch_folder_auto_remove_missing;
		snap.source_role = settings_.source_role;
		snap.isolate_blocks = settings_.isolate_blocks;
		snap.scene_leave_action = settings_.scene_leave_action;
		snap.duplicate_policy = settings_.duplicate_policy;
		snap.default_item_scale = settings_.default_item_scale;
		snap.default_item_end_behavior = settings_.default_item_end_behavior;
		snap.default_item_crossfade_ms = settings_.default_item_crossfade_ms;
		snap.default_item_transition = settings_.default_item_transition;
		snap.default_item_target_scene = settings_.default_item_target_scene;
		snap.stop_stream_on_playlist_end = settings_.stop_stream_on_playlist_end;
		snap.playlist_stop_stream_target = settings_.playlist_stop_stream_target;
		snap.active_block_id = active_block_id_;
		snap.base_browser = base_browser_settings_;
		auto browser_has_content = [](const sm_browser_settings_t &b) {
			if (!b.enabled)
				return false;
			if (b.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
				return true;
			return b.is_local_file ? !b.local_file.empty() : !b.url.empty();
		};
		bool has_ov = browser_has_content(base_browser_settings_) || browser_has_content(settings_.browser);
		if (!has_ov) {
			for (const auto &it : settings_.playlist) {
				if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
					continue;
				if (it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE ||
				    (it.use_custom_overlay &&
				     (it.overlay_is_local_file ? !it.overlay_local_file.empty()
							       : !it.overlay_url.empty()))) {
					has_ov = true;
					break;
				}
			}
		}
		snap.has_configured_overlay = has_ov;
		snap.queued_next_item_id = settings_.queued_next_item_id;
		snap.playlist_revision = playlist_revision_.load(std::memory_order_relaxed);
		resolve_next_item_locked(&snap.resolved_next_item_id, &snap.resolved_next_title);
	}

	void fill_playback_poll(sm_playback_poll_t &poll)
	{
		poll.has_source = true;
		poll.in_program = in_program();
		poll.in_preview = in_preview();
		poll.audio_peak_level = audio_peak_level();
		poll.source_muted = is_muted();
		poll.media = video_.get_status();
		poll.overlay = browser_.get_status();
		poll.playlist_revision = playlist_revision_.load(std::memory_order_relaxed);

		std::lock_guard<std::mutex> lock(state_mutex_);
		poll.source_uuid = instance_uuid_;
		poll.active_item_id = settings_.active_item_id;
		poll.active_block_id = active_block_id_;
		poll.queued_next_item_id = settings_.queued_next_item_id;
		poll.playlist_size = settings_.playlist.size();
		resolve_next_item_locked(&poll.resolved_next_item_id, &poll.resolved_next_title);

		auto browser_has_content = [](const sm_browser_settings_t &b) {
			if (!b.enabled)
				return false;
			if (b.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
				return true;
			return b.is_local_file ? !b.local_file.empty() : !b.url.empty();
		};
		bool has_ov = browser_has_content(base_browser_settings_) || browser_has_content(settings_.browser);
		poll.overlay_is_lit = poll.overlay.visible;

		for (const auto &it : settings_.playlist) {
			if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
				continue;
			if (!has_ov &&
			    (it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE ||
			     (it.use_custom_overlay &&
			      (it.overlay_is_local_file ? !it.overlay_local_file.empty() : !it.overlay_url.empty())))) {
				has_ov = true;
			}
			if (!poll.active_item_id.empty() && it.id == poll.active_item_id) {
				poll.active_item_title = it.title;
				poll.active_cue_remaining_ms = it.cue_remaining_ms;
				const bool is_tpl =
					(it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE ||
					 (it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT &&
					  base_browser_settings_.overlay_mode ==
						  sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
				if (is_tpl)
					poll.overlay_is_lit = sm_template_data_has_visible_slot(it.overlay_template_data);
			}
		}
		poll.has_configured_overlay = has_ov;
	}

	bool reorder_playlist_item(const std::string &item_id, int target_index)
	{
		if (item_id.empty())
			return false;
		bool moved = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int total = static_cast<int>(settings_.playlist.size());
			if (total <= 1)
				return false;
			int cur_idx = -1;
			for (int i = 0; i < total; ++i) {
				if (settings_.playlist[static_cast<size_t>(i)].id == item_id) {
					cur_idx = i;
					break;
				}
			}
			if (cur_idx < 0)
				return false;
			if (settings_.playlist[static_cast<size_t>(cur_idx)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
				moved = sm_playlist_move_block(&settings_.playlist, item_id, target_index, false);
			} else {
				const int clamped_target = std::clamp(target_index, 0, total - 1);
				if (cur_idx != clamped_target) {
					sm_playlist_item_t item =
						std::move(settings_.playlist[static_cast<size_t>(cur_idx)]);
					settings_.playlist.erase(settings_.playlist.begin() + cur_idx);
					settings_.playlist.insert(settings_.playlist.begin() + clamped_target,
								  std::move(item));
					moved = true;
				}
			}
			if (moved)
				recompute_active_block_locked();
		}
		if (moved) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return moved;
	}

	bool relocate_item_file(const std::string &item_id, const std::string &new_file_path)
	{
		if (item_id.empty() || new_file_path.empty())
			return false;
		bool updated = false;
		bool is_active = false;
		sm_playlist_item_t updated_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					it.file_path = new_file_path;
					updated_copy = it;
					updated = true;
					is_active = (settings_.active_item_id == item_id);
					break;
				}
			}
		}
		if (!updated)
			return false;

		if (is_active)
			apply_item_runtime_config(updated_copy, false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool export_playlist(const std::string &file_path) const
	{
		std::vector<sm_playlist_item_t> copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			copy = settings_.playlist;
		}
		return sm_playlist_export_to_file(file_path, copy);
	}

	sm_portable_package_result_t export_portable_package(const std::string &dest_dir_utf8) const
	{
		std::vector<sm_playlist_item_t> copy;
		std::string default_tpl_id;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			copy = settings_.playlist;
			if (base_browser_settings_.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
				default_tpl_id = base_browser_settings_.template_id;
		}
		const auto all_tpls = sm_get_all_overlay_templates();
		return sm_playlist_export_portable_package(dest_dir_utf8, copy, all_tpls, default_tpl_id);
	}

	bool import_playlist(const std::string &file_path, bool append)
	{
		std::vector<sm_playlist_item_t> imported;
		if (!sm_playlist_import_from_file(file_path, &imported))
			return false;
		sm_playlist_register_package_templates(file_path);
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (!append) {
				settings_.playlist.clear();
				settings_.active_item_id.clear();
				settings_.queued_next_item_id.clear();
			}
			for (auto &it : imported) {
				if (append)
					it.id = sm_generate_uuid();
				settings_.playlist.push_back(std::move(it));
			}
		}
		if (!append)
			reset_active_playback_and_restore_base_overlay();
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool remove_playlist_item(const std::string &item_id)
	{
		bool removed = false;
		bool should_reset_playback = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const size_t before = settings_.playlist.size();
			settings_.playlist.erase(
				std::remove_if(settings_.playlist.begin(), settings_.playlist.end(),
					       [&](const sm_playlist_item_t &x) { return x.id == item_id; }),
				settings_.playlist.end());
			removed = (settings_.playlist.size() != before);
			if (removed && settings_.queued_next_item_id == item_id)
				settings_.queued_next_item_id.clear();
			if (removed && (settings_.active_item_id == item_id || settings_.playlist.empty())) {
				settings_.active_item_id.clear();
				should_reset_playback = true;
			}
			if (removed)
				recompute_active_block_locked();
		}
		if (removed) {
			if (should_reset_playback)
				reset_active_playback_and_restore_base_overlay();
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return removed;
	}

	bool remove_playlist_items(const std::vector<std::string> &item_ids)
	{
		if (item_ids.empty())
			return false;
		bool removed = false;
		bool should_reset_playback = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const size_t before = settings_.playlist.size();
			settings_.playlist.erase(
				std::remove_if(settings_.playlist.begin(), settings_.playlist.end(),
					       [&](const sm_playlist_item_t &x) {
						       return std::find(item_ids.begin(), item_ids.end(), x.id) !=
							      item_ids.end();
					       }),
				settings_.playlist.end());
			removed = (settings_.playlist.size() != before);
			if (removed && !settings_.queued_next_item_id.empty() &&
			    std::find(item_ids.begin(), item_ids.end(), settings_.queued_next_item_id) !=
				    item_ids.end()) {
				settings_.queued_next_item_id.clear();
			}
			const bool active_removed =
				!settings_.active_item_id.empty() &&
				std::find(item_ids.begin(), item_ids.end(), settings_.active_item_id) != item_ids.end();
			if (removed && (active_removed || settings_.playlist.empty())) {
				settings_.active_item_id.clear();
				should_reset_playback = true;
			}
			if (removed)
				recompute_active_block_locked();
		}
		if (removed) {
			if (should_reset_playback)
				reset_active_playback_and_restore_base_overlay();
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return removed;
	}

	bool batch_update_playlist_items(const std::vector<std::string> &item_ids, const sm_batch_item_patch_t &patch)
	{
		if (item_ids.empty())
			return false;
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (std::find(item_ids.begin(), item_ids.end(), it.id) == item_ids.end())
					continue;
				const bool is_header = (it.item_type == sm_item_type_t::SM_ITEM_HEADER);
				if (!is_header) {
					if (patch.set_volume)
						it.volume_percent = sm_clamp_volume_percent(patch.volume_percent);
					if (patch.set_scale_mode)
						it.scale_mode = patch.scale_mode;
					if (patch.set_end_behavior)
						it.end_behavior = patch.end_behavior;
					if (patch.set_crossfade)
						it.crossfade_ms = sm_clamp_crossfade_ms(patch.crossfade_ms);
					if (patch.set_transition_type)
						it.transition_type = patch.transition_type;
					if (patch.set_speed_percent && it.item_type == sm_item_type_t::SM_ITEM_VIDEO)
						it.speed_percent = sm_clamp_speed_percent(patch.speed_percent);
					if (patch.set_target_scene)
						it.target_scene_on_end = patch.target_scene_on_end;
					if (patch.set_played)
						it.played = patch.played;
				}
				if (patch.set_color_tag)
					it.color_tag = patch.color_tag;
				if (patch.set_note)
					it.note = patch.note;
				changed = true;
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool set_item_played(const std::string &item_id, bool played)
	{
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					if (it.played != played) {
						it.played = played;
						changed = true;
					}
					break;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool reset_played_items()
	{
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.played) {
					it.played = false;
					changed = true;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool reset_block_played_items(const std::string &block_id)
	{
		if (block_id.empty())
			return false;
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int blk_idx = sm_playlist_find_block_index_by_id(settings_.playlist, block_id);
			if (blk_idx < 0)
				return false;
			const sm_block_range_t br = sm_playlist_find_block_range(settings_.playlist, blk_idx);
			for (int i = blk_idx + 1; i < br.end_index; ++i) {
				auto &it = settings_.playlist[static_cast<size_t>(i)];
				if (it.played) {
					it.played = false;
					changed = true;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return changed;
	}

	bool move_items_to_block(const std::vector<std::string> &item_ids, const std::string &target_block_id)
	{
		bool moved = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			moved = sm_playlist_move_items_to_block(&settings_.playlist, item_ids, target_block_id);
			if (moved)
				recompute_active_block_locked();
		}
		if (moved) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return moved;
	}

	bool move_playlist_item(const std::string &item_id, int direction)
	{
		bool moved = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int count = static_cast<int>(settings_.playlist.size());
			for (int i = 0; i < count; ++i) {
				if (settings_.playlist[static_cast<size_t>(i)].id != item_id)
					continue;
				if (settings_.playlist[static_cast<size_t>(i)].item_type ==
				    sm_item_type_t::SM_ITEM_HEADER) {
					moved = sm_playlist_move_block(&settings_.playlist, item_id, direction, true);
				} else {
					const int target = i + (direction < 0 ? -1 : 1);
					if (target >= 0 && target < count) {
						std::swap(settings_.playlist[static_cast<size_t>(i)],
							  settings_.playlist[static_cast<size_t>(target)]);
						moved = true;
					}
				}
				break;
			}
			if (moved)
				recompute_active_block_locked();
		}
		if (moved) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return moved;
	}

	bool clear_playlist()
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.playlist.clear();
			settings_.active_item_id.clear();
			settings_.queued_next_item_id.clear();
			active_block_id_.clear();
		}
		reset_active_playback_and_restore_base_overlay();
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool restore_playlist_snapshot(const std::vector<sm_playlist_item_t> &playlist,
				       const std::string &queued_next_item_id)
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.playlist = playlist;
			const auto has_playable_id = [&](const std::string &id) {
				if (id.empty())
					return false;
				return std::any_of(settings_.playlist.begin(), settings_.playlist.end(),
						   [&](const sm_playlist_item_t &it) {
							   return it.id == id &&
								  it.item_type != sm_item_type_t::SM_ITEM_HEADER;
						   });
			};
			if (!has_playable_id(settings_.active_item_id))
				settings_.active_item_id.clear();
			settings_.queued_next_item_id =
				has_playable_id(queued_next_item_id) ? queued_next_item_id : std::string();
			recompute_active_block_locked();
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool play_playlist_item_by_id(const std::string &item_id, bool keep_replaying_opener_flag = false,
				       int64_t start_ms = -1)
	{
		sm_playlist_item_t item;
		bool found = false;
		const bool already_in_program = video_.is_owner_active();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			int found_idx = -1;
			for (int i = 0; i < static_cast<int>(settings_.playlist.size()); ++i) {
				auto &it = settings_.playlist[static_cast<size_t>(i)];
				if (it.id == item_id) {
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						return false;
					if (already_in_program)
						it.played = true;
					item = it;
					found = true;
					found_idx = i;
					break;
				}
			}
			if (found) {
				settings_.active_item_id = item.id;
				if (settings_.queued_next_item_id == item.id)
					settings_.queued_next_item_id.clear();
				const sm_block_range_t r = sm_playlist_find_block_range(settings_.playlist, found_idx);
				active_block_id_ = (r.header_index >= 0)
							   ? settings_.playlist[static_cast<size_t>(r.header_index)].id
							   : std::string();
				if (!keep_replaying_opener_flag)
					block_replaying_opener_once_ = false;
				cue_fired_for_playback_ = false;
			}
		}
		if (!found)
			return false;

		if (start_ms >= 0) {
			int64_t clamped_start = start_ms;
			if (item.trim_in_ms > 0)
				clamped_start = std::max(clamped_start, item.trim_in_ms);
			if (item.trim_out_ms > 0)
				clamped_start = std::min(clamped_start, item.trim_out_ms);
			video_.set_pending_start_seek_ms(clamped_start);
		}

		const bool ok = apply_item_runtime_config(item, true);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return ok;
	}

	bool cue_playlist_item_by_index(int index)
	{
		sm_playlist_item_t item;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (index < 0 || index >= static_cast<int>(settings_.playlist.size()))
				return false;
			const auto &it = settings_.playlist[static_cast<size_t>(index)];
			if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
				return false;
			item = it;
			settings_.active_item_id = item.id;
			const sm_block_range_t r = sm_playlist_find_block_range(settings_.playlist, index);
			active_block_id_ = (r.header_index >= 0)
						   ? settings_.playlist[static_cast<size_t>(r.header_index)].id
						   : std::string();
			block_replaying_opener_once_ = false;
			cue_fired_for_playback_ = false;
		}
		apply_item_runtime_config(item, false);
		video_.stop();
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool play_playlist_item_by_index(int index)
	{
		std::string id;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (index < 0 || index >= static_cast<int>(settings_.playlist.size()))
				return false;
			id = settings_.playlist[static_cast<size_t>(index)].id;
		}
		return play_playlist_item_by_id(id);
	}

	bool play_pause_toggle()
	{
		const auto st = video_.get_status().state;
		if (st == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
		    st == sm_playback_state_t::SM_MEDIA_STATE_OPENING) {
			return ws_pause();
		}
		return ws_play();
	}

	bool toggle_overlay_visible()
	{
		return toggle_overlay_smart();
	}

	// sm_ws_target_t implementation
	std::string uuid() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.instance_uuid;
	}

	std::string obs_uuid() const override
	{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		const char *u = owner_ ? obs_source_get_uuid(owner_) : nullptr;
		return u ? std::string(u) : std::string();
#else
		return {};
#endif
	}

	std::string source_name() const override
	{
		const char *n = owner_ ? obs_source_get_name(owner_) : nullptr;
		return n ? std::string(n) : std::string(SM_SOURCE_DISPLAY_NAME);
	}

	bool ws_play() override
	{
		std::string fallback_first_id;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (settings_.video.file_path.empty() && !settings_.playlist.empty()) {
				if (!settings_.active_item_id.empty()) {
					for (const auto &it : settings_.playlist) {
						if (it.id == settings_.active_item_id &&
						    it.item_type != sm_item_type_t::SM_ITEM_HEADER) {
							fallback_first_id = it.id;
							break;
						}
					}
				}
				if (fallback_first_id.empty()) {
					for (const auto &it : settings_.playlist) {
						if (it.item_type != sm_item_type_t::SM_ITEM_HEADER) {
							fallback_first_id = it.id;
							break;
						}
					}
				}
			}
		}
		if (!fallback_first_id.empty())
			return play_playlist_item_by_id(fallback_first_id);

		automation_.on_resumed();
		const int anti_pop_ms = sm_global_config_get().audio_anti_pop_ms;
		audio_.begin_fade_in(anti_pop_ms);
		video_.trigger_audio_fade_in(anti_pop_ms);
		const bool ok = video_.play();
		if (ok)
			restore_active_item_overlay_if_pending();
		schedule_dock_refresh();
		return ok;
	}

	bool ws_pause() override
	{
		automation_.on_paused();
		const bool ok = video_.pause();
		schedule_dock_refresh();
		return ok;
	}

	bool ws_stop() override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			active_block_id_.clear();
			block_replaying_opener_once_ = false;
		}
		automation_.on_manual_stop();
		audio_.reset_peak();
		const bool ok = video_.stop();
		hide_overlay_on_playback_stop();
		schedule_dock_refresh();
		return ok;
	}

	bool ws_restart() override
	{
		automation_.on_restarting();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			cue_fired_for_playback_ = false;
		}
		const int anti_pop_ms = sm_global_config_get().audio_anti_pop_ms;
		audio_.begin_fade_in(anti_pop_ms);
		video_.trigger_audio_fade_in(anti_pop_ms);
		const bool ok = video_.restart();
		if (ok)
			restore_active_item_overlay_if_pending();
		schedule_dock_refresh();
		return ok;
	}

	bool ws_seek(int64_t position_ms) override { return video_.seek(position_ms); }

	bool ws_set_video(const std::string &file_path, bool has_autoplay, bool autoplay) override
	{
		automation_.reset_for_new_playback();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.file_path = file_path;
			cue_fired_for_playback_ = false;
			overlay_reset_on_stop_ = false;
			if (has_autoplay)
				settings_.video.autoplay = autoplay;
		}
		sync_settings_to_obs_data();
		bool ok = false;
		if (has_autoplay) {
			sm_video_settings_t vs;
			{
				std::lock_guard<std::mutex> lock(state_mutex_);
				vs = settings_.video;
			}
			const int anti_pop_ms = sm_global_config_get().audio_anti_pop_ms;
			audio_.begin_fade_in(anti_pop_ms);
			video_.trigger_audio_fade_in(anti_pop_ms);
			video_.apply_settings(vs);
			ok = video_.get_status().state != sm_playback_state_t::SM_MEDIA_STATE_ERROR;
		} else {
			const int anti_pop_ms = sm_global_config_get().audio_anti_pop_ms;
			audio_.begin_fade_in(anti_pop_ms);
			video_.trigger_audio_fade_in(anti_pop_ms);
			ok = video_.set_file(file_path);
		}
		schedule_dock_refresh();
		return ok;
	}

	bool ws_set_volume(double volume_percent) override
	{
		const double clamped = sm_clamp_volume_percent(volume_percent);
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.volume_percent = clamped;
			if (!settings_.active_item_id.empty()) {
				for (auto &it : settings_.playlist) {
					if (it.id == settings_.active_item_id) {
						it.volume_percent = clamped;
						break;
					}
				}
			}
		}
		audio_.set_video_volume_percent(clamped);
		video_.set_volume(clamped);
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_set_looping(bool looping) override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.loop = looping;
			if (!settings_.active_item_id.empty()) {
				for (auto &it : settings_.playlist) {
					if (it.id == settings_.active_item_id) {
						it.loop = looping;
						break;
					}
				}
			}
		}
		automation_.set_looping(looping);
		video_.set_loop(looping);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	sm_video_status_t ws_get_media_status() const override { return video_.get_status(); }

	bool ws_set_overlay_visible(bool visible) override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.browser.visible = visible;
			base_browser_settings_.visible = visible;
			overlay_reset_on_stop_ = false;
		}
		browser_.set_visible(visible);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_set_overlay_url(const std::string &url, bool has_is_local, bool is_local_file) override
	{
		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (has_is_local)
				settings_.browser.is_local_file = is_local_file;
			else
				settings_.browser.is_local_file = !sm_browser_looks_like_url(url);

			if (settings_.browser.is_local_file)
				settings_.browser.local_file = url;
			else
				settings_.browser.url = url;
			base_browser_settings_ = settings_.browser;
			bs = settings_.browser;
		}
		apply_browser_runtime_settings(bs);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_reload_overlay() override
	{
		const bool ok = browser_.reload();
		if (ok)
			dispatch_template_event(true);
		return ok;
	}

	sm_browser_status_t ws_get_overlay_status() const override { return browser_.get_status(); }

	bool ws_set_stop_stream_on_video_end(bool enabled) override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.automation.stop_stream_on_video_end = enabled;
		}
		automation_.set_stop_stream_on_video_end(enabled);
		sync_settings_to_obs_data();
		return true;
	}

	bool ws_set_stop_stream_on_playlist_end(bool enabled) override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.stop_stream_on_playlist_end = enabled;
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	sm_stream_media_state_t ws_get_full_state() const override
	{
		sm_stream_media_state_t st;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			st.instance_uuid = settings_.instance_uuid;
			st.stop_stream_on_video_end = settings_.automation.stop_stream_on_video_end;
			st.stop_stream_on_playlist_end = settings_.stop_stream_on_playlist_end;
			st.playlist = settings_.playlist;
			st.active_item_id = settings_.active_item_id;
			st.active_block_id = active_block_id_;
			st.queued_next_item_id = settings_.queued_next_item_id;
			st.sequential_playback = settings_.sequential_playback;
			st.playlist_loop = settings_.playlist_loop;
			if (base_browser_settings_.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
				st.source_template_id = base_browser_settings_.template_id;
			resolve_next_item_locked(&st.resolved_next_item_id, &st.resolved_next_title);
		}
		st.in_program = in_program();
		st.in_preview = in_preview();
		st.source_name = source_name();
		st.canvas_width = canvas_.width();
		st.canvas_height = canvas_.height();
		st.media = video_.get_status();
		st.overlay = browser_.get_status();
		return st;
	}

	std::vector<sm_playlist_item_t> ws_get_playlist() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.playlist;
	}

	std::string ws_get_active_item_id() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.active_item_id;
	}

	std::string ws_get_queued_next_item_id() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.queued_next_item_id;
	}

	bool ws_get_sequential_playback() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.sequential_playback;
	}

	bool ws_get_playlist_loop() const override
	{
		std::lock_guard<std::mutex> lock(state_mutex_);
		return settings_.playlist_loop;
	}

	bool ws_play_playlist_item(const std::string &item_id, int index) override
	{
		if (!item_id.empty())
			return play_playlist_item_by_id(item_id);
		if (index >= 0)
			return play_playlist_item_by_index(index);
		return false;
	}

	bool ws_play_playlist_item_to_program(const std::string &item_id, int index) override
	{
		const bool ok = ws_play_playlist_item(item_id, index);
		if (ok)
			ws_send_to_program();
		return ok;
	}

	bool ws_send_to_program() override
	{
		struct pgm_task_t {
			std::string source_uuid;
		};
		auto *payload = new pgm_task_t{uuid()};
		obs_queue_task(
			OBS_TASK_UI,
			[](void *opaque) {
				std::unique_ptr<pgm_task_t> task(static_cast<pgm_task_t *>(opaque));
				std::string owning_scene;
				for (const std::string &sc : sm_automation_list_obs_scenes()) {
					for (const auto &entry : sm_scene_list_stream_media_sources(sc)) {
						if (entry.source_uuid == task->source_uuid) {
							owning_scene = sc;
							break;
						}
					}
					if (!owning_scene.empty())
						break;
				}
				sm_target_send_to_program(sm_dock_target_t{owning_scene, task->source_uuid});
			},
			payload, false);
		return true;
	}

	bool ws_next_playlist_item() override
	{
		int next_idx = -1;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int total = static_cast<int>(settings_.playlist.size());
			if (total <= 0)
				return false;
			if (!settings_.queued_next_item_id.empty()) {
				for (int i = 0; i < total; ++i) {
					const auto &it = settings_.playlist[static_cast<size_t>(i)];
					if (it.id == settings_.queued_next_item_id &&
					    it.item_type != sm_item_type_t::SM_ITEM_HEADER &&
					    sm_video_validate_media_file(it.file_path, true).valid) {
						next_idx = i;
						break;
					}
				}
			}
			if (next_idx < 0) {
				int cur = -1;
				for (int i = 0; i < total; ++i) {
					if (settings_.playlist[static_cast<size_t>(i)].id == settings_.active_item_id) {
						cur = i;
						break;
					}
				}
				auto file_valid = [](const std::string &path) {
					return sm_video_validate_media_file(path, true).valid;
				};
				if (settings_.isolate_blocks && cur >= 0) {
					const sm_block_range_t br = sm_playlist_find_block_range(settings_.playlist, cur);
					if (br.header_index >= 0) {
						next_idx = sm_playlist_find_next_in_block(
							settings_.playlist, cur, true, true, false, file_valid);
						if (next_idx < 0) {
							next_idx = sm_playlist_find_first_playable_in_block(
								settings_.playlist, br.header_index, file_valid);
						}
					}
				}
				if (next_idx < 0) {
					next_idx = sm_playlist_find_next_playable_index(
						settings_.playlist, cur, true, true, file_valid);
				}
			}
		}
		return (next_idx >= 0) ? play_playlist_item_by_index(next_idx) : false;
	}

	bool ws_previous_playlist_item() override
	{
		int prev_idx = -1;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			const int total = static_cast<int>(settings_.playlist.size());
			if (total <= 0)
				return false;
			int cur = 0;
			for (int i = 0; i < total; ++i) {
				if (settings_.playlist[static_cast<size_t>(i)].id == settings_.active_item_id) {
					cur = i;
					break;
				}
			}
			int range_start = 0;
			int range_end = total;
			if (settings_.isolate_blocks) {
				const sm_block_range_t br = sm_playlist_find_block_range(settings_.playlist, cur);
				if (br.header_index >= 0 && br.end_index > br.start_index) {
					range_start = br.start_index;
					range_end = br.end_index;
				}
			}
			const int span = std::max(1, range_end - range_start);
			for (int step = 1; step <= span; ++step) {
				const int rel = ((cur - range_start) - step + span * 2) % span;
				const int candidate = range_start + rel;
				const auto &it = settings_.playlist[static_cast<size_t>(candidate)];
				if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
					continue;
				if (sm_video_validate_media_file(it.file_path, true).valid) {
					prev_idx = candidate;
					break;
				}
			}
		}
		return (prev_idx >= 0) ? play_playlist_item_by_index(prev_idx) : false;
	}

	bool ws_set_playlist_modes(bool has_sequential, bool sequential, bool has_loop, bool playlist_loop) override
	{
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (has_sequential)
				settings_.sequential_playback = sequential;
			if (has_loop)
				settings_.playlist_loop = playlist_loop;
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_set_item_played(const std::string &item_id, bool played) override
	{
		if (item_id.empty())
			return false;
		bool found = false;
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					found = true;
					if (it.played != played) {
						it.played = played;
						changed = true;
					}
					break;
				}
			}
		}
		if (changed) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return found;
	}

	bool ws_reset_played() override
	{
		reset_played_items();
		return true;
	}

	bool ws_set_item_color(const std::string &item_id, sm_item_color_t color_tag) override
	{
		if (item_id.empty())
			return false;
		bool found = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					it.color_tag = color_tag;
					found = true;
					break;
				}
			}
		}
		if (found) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return found;
	}

	bool ws_set_item_note(const std::string &item_id, const std::string &note) override
	{
		if (item_id.empty())
			return false;
		bool found = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					it.note = note;
					found = true;
					break;
				}
			}
		}
		if (found) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return found;
	}

	bool ws_reorder_item(const std::string &item_id, int target_index) override
	{
		return reorder_playlist_item(item_id, target_index);
	}

	bool ws_set_next_item(const std::string &item_id) override
	{
		return set_queued_next_item(item_id);
	}

	bool ws_set_item_speed(const std::string &item_id, int speed_percent) override
	{
		if (item_id.empty())
			return false;
		const int clamped = sm_clamp_speed_percent(speed_percent);
		bool found = false;
		bool apply_live = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					found = true;
					if (it.item_type == sm_item_type_t::SM_ITEM_VIDEO) {
						it.speed_percent = clamped;
						if (settings_.active_item_id == item_id) {
							settings_.video.speed_percent = clamped;
							apply_live = true;
						}
					}
					break;
				}
			}
		}
		if (apply_live)
			video_.set_speed_percent(clamped);
		if (found) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return found;
	}

	bool ws_set_item_transition(const std::string &item_id, bool has_type, sm_transition_type_t transition_type,
				    bool has_duration_ms, int duration_ms) override
	{
		if (item_id.empty())
			return false;
		bool found = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			for (auto &it : settings_.playlist) {
				if (it.id == item_id) {
					found = true;
					if (has_type)
						it.transition_type = transition_type;
					if (has_duration_ms)
						it.crossfade_ms = sm_clamp_crossfade_ms(duration_ms);
					if (settings_.active_item_id == item_id) {
						if (has_type)
							settings_.video.transition_type = transition_type;
						if (has_duration_ms)
							settings_.video.crossfade_ms =
								sm_clamp_crossfade_ms(duration_ms);
					}
					break;
				}
			}
		}
		if (found) {
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return found;
	}

	bool ws_play_block(const std::string &block_id) override { return play_block(block_id); }

	bool ws_play_block_to_program(const std::string &block_id) override
	{
		const bool ok = play_block(block_id);
		if (ok)
			ws_send_to_program();
		return ok;
	}

	bool ws_duplicate_item(const std::string &item_id) override { return duplicate_playlist_item(item_id); }

	bool set_source_overlay_template(sm_overlay_mode_t mode, const std::string &template_id)
	{
		sm_browser_settings_t bs_copy;
		const auto reg = sm_get_all_overlay_templates();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			base_browser_settings_.enabled = true;
			base_browser_settings_.overlay_mode = mode;
			if (!template_id.empty())
				base_browser_settings_.template_id = template_id;
			if (overlay_reset_on_stop_ || settings_.active_item_id.empty()) {
				settings_.browser = base_browser_settings_;
				materialize_browser_for_template(&settings_.browser, reg);
			} else {
				settings_.browser = active_item_browser_settings_locked(reg);
			}
			bs_copy = settings_.browser;
		}
		const uint64_t gen_before = browser_.content_generation();
		apply_browser_runtime_settings(bs_copy);
		dispatch_template_event(browser_.content_generation() != gen_before);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool reload_if_using_template(const std::string &template_id)
	{
		if (template_id.empty())
			return false;
		const auto reg = sm_get_all_overlay_templates();
		bool uses_template = false;
		bool should_reload_browser = false;
		sm_browser_settings_t bs_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (base_browser_settings_.template_id == template_id ||
			    settings_.browser.template_id == template_id) {
				uses_template = true;
			} else {
				for (const auto &it : settings_.playlist) {
					if (it.overlay_template_id == template_id) {
						uses_template = true;
						break;
					}
				}
			}
			if (!uses_template)
				return false;

			if (overlay_reset_on_stop_ || settings_.active_item_id.empty()) {
				settings_.browser = base_browser_settings_;
				materialize_browser_for_template(&settings_.browser, reg);
			} else {
				settings_.browser = active_item_browser_settings_locked(reg);
			}
			bs_copy = settings_.browser;
			should_reload_browser =
				(bs_copy.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE &&
				 bs_copy.template_id == template_id);
		}
		if (should_reload_browser) {
			apply_browser_runtime_settings(bs_copy);
			browser_.reload();
			dispatch_template_event(true);
		}
		return true;
	}

	bool click_template_entry(const std::string &item_id, const std::string &slot_key, const std::string &entry_id,
				  bool respect_links, bool allow_toggle_off)
	{
		if (slot_key.empty() || entry_id.empty())
			return false;
		const auto reg = sm_get_all_overlay_templates();
		bool is_live_target = false;
		bool changed = false;
		bool ensure_browser_loaded = false;
		sm_browser_settings_t bs_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (item_id.empty()) {
				// Source/scene-level default template entries
				changed = sm_template_activate_entry(&base_browser_settings_.template_data, slot_key,
								     entry_id, respect_links, allow_toggle_off);
				if (changed) {
					is_live_target = true;
					settings_.browser = base_browser_settings_;
					settings_.browser.enabled = true;
					settings_.browser.visible = true;
					materialize_browser_for_template(&settings_.browser, reg);
					bs_copy = settings_.browser;
					ensure_browser_loaded = true;
					template_auto_hide_ms_ = 0.0;
				}
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id != item_id)
						continue;
					is_live_target = (!settings_.active_item_id.empty() &&
							  settings_.active_item_id == item_id);
					if (is_live_target) {
						changed = sm_template_activate_entry(&it.overlay_template_data,
										     slot_key, entry_id, respect_links,
										     allow_toggle_off);
						if (changed) {
							overlay_reset_on_stop_ = false;
							bs_copy = active_item_browser_settings_locked(reg);
							bs_copy.enabled = true;
							bs_copy.visible = true;
							settings_.browser = bs_copy;
							ensure_browser_loaded = true;
							template_auto_show_pending_ = false;
							template_auto_show_delay_ms_ = 0.0;
							template_auto_hide_ms_ = 0.0;
						}
					} else {
						// Safe pre-arming for non-active items: never disturbs currently live overlay
						changed = sm_template_arm_entry(&it.overlay_template_data, slot_key,
										entry_id, respect_links);
					}
					break;
				}
			}
		}
		if (!changed)
			return false;
		if (is_live_target) {
			uint64_t gen_before = browser_.content_generation();
			if (ensure_browser_loaded)
				apply_browser_runtime_settings(bs_copy);
			dispatch_template_event(browser_.content_generation() != gen_before);
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool set_template_links_enabled(const std::string &item_id, bool enabled)
	{
		bool found = false;
		bool is_live = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (item_id.empty()) {
				base_browser_settings_.template_data.links_enabled = enabled;
				found = true;
				is_live = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == item_id) {
						it.overlay_template_data.links_enabled = enabled;
						found = true;
						is_live = (settings_.active_item_id == item_id);
						break;
					}
				}
			}
		}
		if (!found)
			return false;
		if (is_live)
			dispatch_template_event(false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool clear_template_overlay(const std::string &item_id, const std::string &optional_slot_key)
	{
		bool found = false;
		bool is_live = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (item_id.empty()) {
				sm_template_clear_slots(&base_browser_settings_.template_data, optional_slot_key);
				template_auto_hide_ms_ = 0.0;
				found = true;
				is_live = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == item_id) {
						sm_template_clear_slots(&it.overlay_template_data, optional_slot_key);
						found = true;
						is_live = (settings_.active_item_id == item_id);
						if (is_live) {
							template_auto_show_pending_ = false;
							template_auto_show_delay_ms_ = 0.0;
							template_auto_hide_ms_ = 0.0;
						}
						break;
					}
				}
			}
		}
		if (!found)
			return false;
		if (is_live)
			dispatch_template_event(false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool show_template_overlay(const std::string &item_id)
	{
		const auto reg = sm_get_all_overlay_templates();
		bool found = false;
		bool is_live = false;
		bool ensure_browser_loaded = false;
		sm_browser_settings_t bs_copy;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (item_id.empty()) {
				const bool activated =
					sm_template_show_armed_or_first(
						&base_browser_settings_.template_data,
						base_browser_settings_.template_data.links_enabled) ||
					sm_template_data_has_visible_slot(base_browser_settings_.template_data);
				found = true;
				is_live = true;
				if (activated) {
					overlay_reset_on_stop_ = false;
					settings_.browser = base_browser_settings_;
					settings_.browser.enabled = true;
					settings_.browser.visible = true;
					materialize_browser_for_template(&settings_.browser, reg);
					bs_copy = settings_.browser;
					ensure_browser_loaded = true;
					template_auto_show_pending_ = false;
					template_auto_show_delay_ms_ = 0.0;
				}
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id != item_id)
						continue;
					const bool activated =
						sm_template_show_armed_or_first(
							&it.overlay_template_data,
							it.overlay_template_data.links_enabled) ||
						sm_template_data_has_visible_slot(it.overlay_template_data);
					found = true;
					is_live = (!settings_.active_item_id.empty() &&
						   settings_.active_item_id == item_id);
					if (is_live) {
						template_auto_show_pending_ = false;
						template_auto_show_delay_ms_ = 0.0;
						if (activated) {
							overlay_reset_on_stop_ = false;
							bs_copy = active_item_browser_settings_locked(reg);
							bs_copy.enabled = true;
							bs_copy.visible = true;
							settings_.browser = bs_copy;
							ensure_browser_loaded = true;
						}
					}
					break;
				}
			}
		}
		if (!found)
			return false;
		if (is_live) {
			const uint64_t gen_before = browser_.content_generation();
			if (ensure_browser_loaded)
				apply_browser_runtime_settings(bs_copy);
			dispatch_template_event(ensure_browser_loaded && browser_.content_generation() != gen_before);
		}
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool toggle_overlay_smart()
	{
		bool handled_by_template = false;
		bool should_show = false;
		std::string active_id;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			active_id = settings_.active_item_id;
			const sm_playlist_item_t *item = nullptr;
			for (const auto &it : settings_.playlist) {
				if (it.id == active_id) {
					item = &it;
					break;
				}
			}
			const auto reg = sm_get_all_overlay_templates();
			const sm_browser_settings_t bs = active_item_browser_settings_locked(reg);
			if (bs.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE && !bs.template_id.empty() &&
			    resolve_template_def_in_registry(reg, bs.template_id)) {
				const sm_template_data_t &tdata =
					item ? item->overlay_template_data : base_browser_settings_.template_data;
				if (sm_template_data_total_entries(tdata) > 0) {
					handled_by_template = true;
					should_show = !sm_template_data_has_visible_slot(tdata);
				}
			}
		}
		if (handled_by_template) {
			return should_show ? show_template_overlay(active_id) : clear_template_overlay(active_id, "");
		}
		bool cur = true;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			cur = settings_.browser.visible;
		}
		return ws_set_overlay_visible(!cur);
	}

	std::vector<sm_overlay_template_def_t> ws_get_overlay_templates() const override
	{
		return sm_get_all_overlay_templates();
	}

	std::string ws_get_item_template_state_json(const std::string &item_id) const override
	{
		const auto reg = sm_get_all_overlay_templates();
		std::lock_guard<std::mutex> lock(state_mutex_);
		const std::string target_id = item_id.empty() ? settings_.active_item_id : item_id;
		const sm_playlist_item_t *found_item = nullptr;
		for (const auto &it : settings_.playlist) {
			if (it.id == target_id) {
				found_item = &it;
				break;
			}
		}
		sm_item_overlay_mode_t mode =
			found_item ? found_item->overlay_mode : sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
		std::string eff_tpl_id = base_browser_settings_.template_id;
		if (found_item && mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE &&
		    !found_item->overlay_template_id.empty()) {
			eff_tpl_id = found_item->overlay_template_id;
		}
		const sm_overlay_template_def_t *tpl_def = resolve_template_def_in_registry(reg, eff_tpl_id);
		const sm_template_data_t &data =
			found_item ? found_item->overlay_template_data : base_browser_settings_.template_data;
		const auto resolved_opts = sm_template_resolve_options(
			tpl_def, &base_browser_settings_.template_data, found_item ? &found_item->overlay_template_data : nullptr);

		std::ostringstream oss;
		oss.imbue(std::locale::classic());
		oss << "{"
		    << "\"itemId\":\"" << sm_template_json_escape(target_id) << "\","
		    << "\"isActiveItem\":" << ((!target_id.empty() && target_id == settings_.active_item_id) ? "true" : "false")
		    << ","
		    << "\"sourceOverlayMode\":\"" << sm_overlay_mode_to_string(base_browser_settings_.overlay_mode)
		    << "\","
		    << "\"itemOverlayMode\":\"" << sm_item_overlay_mode_to_string(mode) << "\","
		    << "\"templateId\":\"" << sm_template_json_escape(tpl_def ? tpl_def->id : eff_tpl_id) << "\","
		    << "\"templateName\":\"" << sm_template_json_escape(tpl_def ? tpl_def->name : "") << "\","
		    << "\"revision\":" << template_revision_ << ","
		    << "\"data\":" << sm_template_data_to_json(data) << ","
		    << "\"resolvedOptions\":{";
		for (size_t i = 0; i < resolved_opts.size(); ++i) {
			if (i > 0)
				oss << ",";
			oss << "\"" << sm_template_json_escape(resolved_opts[i].first) << "\":\""
			    << sm_template_json_escape(resolved_opts[i].second) << "\"";
		}
		oss << "}}";
		return oss.str();
	}

	bool ws_activate_template_entry(const std::string &item_id, const std::string &slot_key,
					const std::string &entry_id, bool respect_links, bool allow_toggle_off) override
	{
		std::string target_id = item_id;
		if (target_id.empty()) {
			std::lock_guard<std::mutex> lock(state_mutex_);
			target_id = settings_.active_item_id;
		}
		return click_template_entry(target_id, slot_key, entry_id, respect_links, allow_toggle_off);
	}

	bool ws_set_template_links_enabled(const std::string &item_id, bool enabled) override
	{
		std::string target_id = item_id;
		if (target_id.empty()) {
			std::lock_guard<std::mutex> lock(state_mutex_);
			target_id = settings_.active_item_id;
		}
		return set_template_links_enabled(target_id, enabled);
	}

	bool ws_clear_template_overlay(const std::string &item_id, const std::string &optional_slot_key) override
	{
		std::string target_id = item_id;
		if (target_id.empty()) {
			std::lock_guard<std::mutex> lock(state_mutex_);
			target_id = settings_.active_item_id;
		}
		return clear_template_overlay(target_id, optional_slot_key);
	}

	bool ws_upsert_template_entry(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id, const std::string &label_override,
				      const std::vector<std::pair<std::string, std::string>> &values, bool activate,
				      std::string *out_entry_id, bool *out_created) override
	{
		if (slot_key.empty())
			return false;

		std::string target_id = item_id;
		std::string resolved_entry_id = entry_id;
		bool created = false;
		bool found_target = false;
		bool is_live_visible = false;
		bool links_enabled_copy = true;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (target_id.empty())
				target_id = settings_.active_item_id;

			sm_template_data_t *td = nullptr;
			bool is_active_item = false;
			if (target_id.empty()) {
				td = &base_browser_settings_.template_data;
				is_active_item = true;
				found_target = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == target_id) {
						td = &it.overlay_template_data;
						is_active_item = (!settings_.active_item_id.empty() &&
								  settings_.active_item_id == target_id);
						found_target = true;
						break;
					}
				}
			}
			if (!found_target || !td)
				return false;

			links_enabled_copy = td->links_enabled;
			sm_template_slot_data_t *slot = nullptr;
			for (auto &s : td->slot_list) {
				if (s.slot_key == slot_key) {
					slot = &s;
					break;
				}
			}
			if (!slot) {
				sm_template_slot_data_t created_slot;
				created_slot.slot_key = slot_key;
				td->slot_list.push_back(std::move(created_slot));
				slot = &td->slot_list.back();
			}

			sm_template_entry_t *entry = nullptr;
			if (!resolved_entry_id.empty()) {
				for (auto &e : slot->entries) {
					if (e.id == resolved_entry_id) {
						entry = &e;
						break;
					}
				}
			}
			if (!entry) {
				sm_template_entry_t ne;
				ne.id = resolved_entry_id.empty() ? sm_generate_uuid() : resolved_entry_id;
				resolved_entry_id = ne.id;
				slot->entries.push_back(std::move(ne));
				entry = &slot->entries.back();
				created = true;
			}
			entry->label_override = label_override;
			entry->values = values;

			if (created && sm_global_config_get().overlay_auto_link_on_create)
				sm_template_auto_link_new_entry(td, slot_key, resolved_entry_id);

			if (is_active_item && slot->visible && slot->active_entry_id == resolved_entry_id)
				is_live_visible = true;
		}

		if (out_entry_id)
			*out_entry_id = resolved_entry_id;
		if (out_created)
			*out_created = created;

		if (activate) {
			click_template_entry(target_id, slot_key, resolved_entry_id, links_enabled_copy, false);
		} else {
			if (is_live_visible)
				dispatch_template_event(false);
			sync_settings_to_obs_data();
			schedule_dock_refresh();
		}
		return true;
	}

	bool ws_delete_template_entry(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id) override
	{
		if (slot_key.empty() || entry_id.empty())
			return false;

		bool removed = false;
		bool was_live_visible = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			std::string target_id = item_id.empty() ? settings_.active_item_id : item_id;
			sm_template_data_t *td = nullptr;
			bool is_active_item = false;
			if (target_id.empty()) {
				td = &base_browser_settings_.template_data;
				is_active_item = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == target_id) {
						td = &it.overlay_template_data;
						is_active_item = (!settings_.active_item_id.empty() &&
								  settings_.active_item_id == target_id);
						break;
					}
				}
			}
			if (!td)
				return false;

			for (auto &slot : td->slot_list) {
				if (slot.slot_key != slot_key)
					continue;
				const auto before = slot.entries.size();
				slot.entries.erase(
					std::remove_if(slot.entries.begin(), slot.entries.end(),
						       [&](const sm_template_entry_t &e) { return e.id == entry_id; }),
					slot.entries.end());
				if (slot.entries.size() != before) {
					removed = true;
					if (slot.active_entry_id == entry_id) {
						if (is_active_item && slot.visible)
							was_live_visible = true;
						slot.active_entry_id.clear();
						slot.visible = false;
					}
				}
				break;
			}
			if (removed)
				sm_template_cleanup_dangling_links(td);
		}
		if (!removed)
			return false;

		if (was_live_visible)
			dispatch_template_event(false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_adjust_overlay_counter(const std::string &item_id, const std::string &slot_key,
				       const std::string &entry_id, const std::string &field_key, int delta,
				       int *out_new_value) override
	{
		bool changed = false;
		bool need_dispatch = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			std::string target_id = item_id.empty() ? settings_.active_item_id : item_id;
			sm_template_data_t *td = nullptr;
			if (target_id.empty()) {
				td = &base_browser_settings_.template_data;
				need_dispatch = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == target_id) {
						td = &it.overlay_template_data;
						need_dispatch = (!overlay_reset_on_stop_ &&
								 settings_.active_item_id == target_id);
						break;
					}
				}
			}
			if (td) {
				changed = sm_template_adjust_counter(td, slot_key, entry_id, field_key, delta, 0,
								     9999, out_new_value);
			}
		}
		if (!changed)
			return false;
		if (need_dispatch)
			dispatch_template_event(false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_control_overlay_timer(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id, const std::string &field_key,
				      const std::string &action, int seconds_arg, const std::string &direction_arg,
				      std::string *out_new_raw) override
	{
		const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
					       std::chrono::system_clock::now().time_since_epoch())
					       .count();
		bool changed = false;
		bool need_dispatch = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			std::string target_id = item_id.empty() ? settings_.active_item_id : item_id;
			sm_template_data_t *td = nullptr;
			if (target_id.empty()) {
				td = &base_browser_settings_.template_data;
				need_dispatch = true;
			} else {
				for (auto &it : settings_.playlist) {
					if (it.id == target_id) {
						td = &it.overlay_template_data;
						need_dispatch = (!overlay_reset_on_stop_ &&
								 settings_.active_item_id == target_id);
						break;
					}
				}
			}
			if (td) {
				changed = sm_template_control_timer(td, slot_key, entry_id, field_key, action, now_ms,
								    seconds_arg, direction_arg, out_new_raw);
			}
		}
		if (!changed)
			return false;
		if (need_dispatch)
			dispatch_template_event(false);
		sync_settings_to_obs_data();
		schedule_dock_refresh();
		return true;
	}

	bool ws_preview_overlay_html(const std::string &html_content, const std::string &event_payload_json,
				     std::string *out_error) override
	{
		const std::string dir = sm_get_user_templates_dir_utf8();
		std::string preview_path;
		if (!sm_overlay_write_preview_file(dir, "sm_" + instance_uuid_, html_content, &preview_path, out_error))
			return false;

		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			browser_preview_active_ = true;
			browser_preview_file_path_ = preview_path;
			browser_preview_payload_ = event_payload_json;
			bs = settings_.browser;
			bs.enabled = true;
			bs.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER;
			bs.is_local_file = true;
			bs.local_file = preview_path;
			bs.visible = true;
		}
		const uint64_t gen_before = browser_.content_generation();
		apply_browser_runtime_settings(bs);
		browser_.set_visible(true);
		if (gen_before == browser_.content_generation() && !event_payload_json.empty())
			browser_.dispatch_js_event("streammedia:template", event_payload_json);
		if (!event_payload_json.empty()) {
			std::lock_guard<std::mutex> lock(state_mutex_);
			last_template_payload_ = event_payload_json;
			template_replay_1_ms_ = 250.0;
			template_replay_2_ms_ = 800.0;
			template_replay_3_ms_ = 1500.0;
		}
		return true;
	}

	bool ws_clear_overlay_preview() override
	{
		sm_browser_settings_t bs;
		bool was_active = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			was_active = browser_preview_active_;
			browser_preview_active_ = false;
			sm_overlay_remove_preview_file(browser_preview_file_path_);
			browser_preview_file_path_.clear();
			browser_preview_payload_.clear();
			bs = settings_.browser;
			materialize_browser_for_template(&bs, sm_get_all_overlay_templates());
		}
		if (was_active) {
			const uint64_t gen_before = browser_.content_generation();
			apply_browser_runtime_settings(bs);
			dispatch_template_event(browser_.content_generation() != gen_before);
		}
		return true;
	}

	obs_media_state media_state_for_obs() const { return to_obs_media_state(video_.get_status().state); }
	int64_t media_duration_ms() const { return video_.get_status().duration_ms; }
	int64_t media_position_ms() const { return video_.get_status().position_ms; }

private:
	void recompute_active_block_locked()
	{
		if (settings_.active_item_id.empty()) {
			active_block_id_.clear();
			return;
		}
		int act_idx = -1;
		for (int i = 0; i < static_cast<int>(settings_.playlist.size()); ++i) {
			if (settings_.playlist[static_cast<size_t>(i)].id == settings_.active_item_id) {
				act_idx = i;
				break;
			}
		}
		if (act_idx < 0) {
			active_block_id_.clear();
			return;
		}
		const sm_block_range_t br = sm_playlist_find_block_range(settings_.playlist, act_idx);
		active_block_id_ =
			(br.header_index >= 0) ? settings_.playlist[static_cast<size_t>(br.header_index)].id : std::string();
	}

	void resolve_next_item_locked(std::string *out_id, std::string *out_title) const
	{
		if (out_id)
			out_id->clear();
		if (out_title)
			out_title->clear();
		if (!settings_.queued_next_item_id.empty()) {
			for (const auto &it : settings_.playlist) {
				if (it.id == settings_.queued_next_item_id &&
				    it.item_type != sm_item_type_t::SM_ITEM_HEADER) {
					if (out_id)
						*out_id = it.id;
					if (out_title)
						*out_title = it.title;
					return;
				}
			}
		}
		if (!settings_.playlist.empty()) {
			int cur_idx = -1;
			for (int i = 0; i < static_cast<int>(settings_.playlist.size()); ++i) {
				if (settings_.playlist[static_cast<size_t>(i)].id == settings_.active_item_id) {
					cur_idx = i;
					break;
				}
			}
			bool eff_seq = settings_.sequential_playback;
			if (cur_idx >= 0) {
				const sm_block_range_t br = sm_playlist_find_block_range(settings_.playlist, cur_idx);
				if (br.header_index >= 0 &&
				    settings_.playlist[static_cast<size_t>(br.header_index)].block_sequential) {
					eff_seq = true;
				}
			}
			const int next_idx = sm_playlist_find_next_in_block(
				settings_.playlist, cur_idx, settings_.isolate_blocks, eff_seq, settings_.playlist_loop,
				[](const std::string &p) {
					return sm_media_probe_cache_t::instance().cached_state(p) !=
					       sm_probe_state_t::Missing;
				});
			if (next_idx >= 0 && next_idx < static_cast<int>(settings_.playlist.size())) {
				const auto &nxt = settings_.playlist[static_cast<size_t>(next_idx)];
				if (out_id)
					*out_id = nxt.id;
				if (out_title)
					*out_title = nxt.title;
			}
		}
	}

	std::string resolve_next_title_locked() const
	{
		std::string title;
		resolve_next_item_locked(nullptr, &title);
		return title;
	}

	sm_browser_js_event_t build_js_payload(const sm_video_status_t &vst, const std::string &item_id,
					       const std::string &title, const std::string &note,
					       sm_item_color_t color_tag, const std::string &next_title,
					       int64_t remaining_ms) const
	{
		sm_browser_js_event_t evt;
		evt.item_id = item_id;
		evt.title = title;
		evt.file_path = vst.file_path;
		evt.state = sm_playback_state_to_string(vst.state);
		evt.position_ms = vst.position_ms;
		evt.duration_ms = vst.duration_ms;
		evt.remaining_ms = remaining_ms;
		evt.trim_in_ms = vst.trim_in_ms;
		evt.trim_out_ms = vst.trim_out_ms;
		evt.loop = vst.looping;
		evt.note = note;
		evt.color_tag = static_cast<int>(color_tag);
		evt.color_hex = sm_item_color_hex(color_tag);
		evt.in_program = in_program();
		evt.next_title = next_title;
		return evt;
	}

	void dispatch_browser_state_event(const sm_video_status_t &vst)
	{
		std::string item_id;
		std::string title;
		std::string note;
		sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_NONE;
		std::string next_title;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			item_id = settings_.active_item_id;
			for (const auto &it : settings_.playlist) {
				if (it.id == item_id) {
					title = it.title;
					note = it.note;
					color_tag = it.color_tag;
					break;
				}
			}
			next_title = resolve_next_title_locked();
		}
		const sm_trim_eval_t trim = sm_video_evaluate_trim(
			vst.position_ms, vst.duration_ms, vst.trim_in_ms, vst.trim_out_ms, vst.looping);
		const sm_browser_js_event_t payload =
			build_js_payload(vst, item_id, title, note, color_tag, next_title, trim.effective_remaining_ms);
		browser_.dispatch_js_event("streammedia:state", sm_browser_build_js_event_json(payload));
	}

	void sync_active_item_audio_dsp(const sm_playlist_item_t &item, const sm_global_config_t &gcfg,
					uint64_t probe_rev)
	{
		last_dsp_probe_rev_ = probe_rev;
		last_dsp_norm_enabled_ = gcfg.audio_normalize_enabled;
		last_dsp_target_lufs_ = gcfg.audio_target_lufs;
		last_dsp_max_gain_db_ = gcfg.audio_max_gain_db;

		double gain_db = 0.0;
		bool norm_enabled = false;
		double target_lufs = -16.0;
		double max_gain_db = 12.0;
		sm_resolve_item_audio_policy(item, gcfg, &gain_db, &norm_enabled, &target_lufs, &max_gain_db, nullptr);

		const float manual_lin = static_cast<float>(sm_db_to_linear(gain_db));
		if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE || item.file_path.empty() || !norm_enabled) {
			audio_mixer_.set_active_gain(manual_lin, 1.0f);
			audio_mixer_.set_realtime_lufs(false, static_cast<float>(target_lufs),
						       static_cast<float>(max_gain_db));
			return;
		}

		double measured_lufs = 0.0;
		bool attempted = false;
		if (sm_media_probe_cache_t::instance().cached_lufs(item.file_path, &measured_lufs, &attempted)) {
			const double corr_db = sm_compute_lufs_gain_db(measured_lufs, target_lufs, max_gain_db);
			audio_mixer_.set_active_gain(manual_lin, static_cast<float>(sm_db_to_linear(corr_db)));
			audio_mixer_.set_realtime_lufs(false, static_cast<float>(target_lufs),
						       static_cast<float>(max_gain_db));
		} else {
			if (!attempted)
				sm_media_probe_cache_t::instance().request_or_get(item.file_path, item.trim_in_ms,
										  false);
			audio_mixer_.set_active_gain(manual_lin, 1.0f);
			audio_mixer_.set_realtime_lufs(true, static_cast<float>(target_lufs),
						       static_cast<float>(max_gain_db));
		}
	}

	void evaluate_active_item_overlay_for_stage_locked(const std::vector<sm_overlay_template_def_t> &reg,
							    bool in_program, bool trigger_stage_enter)
	{
		if (overlay_reset_on_stop_ || settings_.active_item_id.empty())
			return;
		sm_playlist_item_t *pit = nullptr;
		for (auto &it : settings_.playlist) {
			if (it.id == settings_.active_item_id) {
				pit = &it;
				break;
			}
		}
		if (!pit || !settings_.browser.enabled ||
		    pit->overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED) {
			template_auto_show_pending_ = false;
			template_auto_show_delay_ms_ = 0.0;
			return;
		}

		const auto *tpl_def = resolve_template_def_in_registry(reg, settings_.browser.template_id);
		const auto start_b = sm_template_resolve_start_behavior(
			tpl_def, &base_browser_settings_.template_data, &pit->overlay_template_data);
		const int delay_ms = sm_template_resolve_start_delay_ms(
			tpl_def, &base_browser_settings_.template_data, &pit->overlay_template_data);
		const int hide_sec = sm_template_resolve_auto_hide_sec(
			tpl_def, &base_browser_settings_.template_data, &pit->overlay_template_data);
		const sm_overlay_stage_decision_t dec =
			sm_template_decide_stage_overlay(start_b, delay_ms, hide_sec, in_program, trigger_stage_enter);

		if (settings_.browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE) {
			if (sm_template_data_total_entries(pit->overlay_template_data) == 0) {
				settings_.browser.visible = false;
				template_auto_show_pending_ = false;
				template_auto_show_delay_ms_ = 0.0;
				template_auto_hide_ms_ = 0.0;
				return;
			}
			if (dec.show_immediately) {
				template_auto_show_pending_ = false;
				template_auto_show_delay_ms_ = 0.0;
				if (sm_template_show_armed_or_first(&pit->overlay_template_data,
								    pit->overlay_template_data.links_enabled)) {
					settings_.browser.visible = true;
					template_auto_hide_ms_ = (dec.auto_hide_sec > 0)
									 ? (static_cast<double>(dec.auto_hide_sec) * 1000.0)
									 : 0.0;
				} else {
					settings_.browser.visible = false;
					template_auto_hide_ms_ = 0.0;
				}
			} else {
				sm_template_clear_slots(&pit->overlay_template_data);
				settings_.browser.visible = false;
				template_auto_show_pending_ = dec.arm_delay_timer;
				template_auto_show_delay_ms_ =
					dec.arm_delay_timer ? static_cast<double>(dec.delay_ms) : 0.0;
				template_auto_show_for_browser_ = false;
				template_auto_hide_ms_ = 0.0;
			}
			return;
		}

		// Custom per-video Browser HTML / URL overlay
		const bool item_has_browser =
			(pit->overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER ||
			 pit->use_custom_overlay) &&
			pit->overlay_visible &&
			(!pit->overlay_url.empty() || !pit->overlay_local_file.empty());
		if (!item_has_browser)
			return;

		if (dec.show_immediately) {
			settings_.browser.visible = true;
			template_auto_show_pending_ = false;
			template_auto_show_delay_ms_ = 0.0;
			template_auto_hide_ms_ =
				(dec.auto_hide_sec > 0) ? (static_cast<double>(dec.auto_hide_sec) * 1000.0) : 0.0;
		} else {
			settings_.browser.visible = false;
			template_auto_show_pending_ = dec.arm_delay_timer;
			template_auto_show_delay_ms_ = dec.arm_delay_timer ? static_cast<double>(dec.delay_ms) : 0.0;
			template_auto_show_for_browser_ = true;
			template_auto_hide_ms_ = 0.0;
		}
	}

	void arm_active_item_auto_hide_if_configured()
	{
		const auto reg = sm_get_all_overlay_templates();
		std::lock_guard<std::mutex> lock(state_mutex_);
		for (const auto &pit : settings_.playlist) {
			if (pit.id != settings_.active_item_id)
				continue;
			const auto *tpl_def = resolve_template_def_in_registry(reg, settings_.browser.template_id);
			const int hide_sec = sm_template_resolve_auto_hide_sec(
				tpl_def, &base_browser_settings_.template_data, &pit.overlay_template_data);
			if (hide_sec > 0)
				template_auto_hide_ms_ = static_cast<double>(hide_sec) * 1000.0;
			break;
		}
	}

	void trigger_active_item_overlay_on_stage_change(bool entering_program)
	{
		const sm_video_status_t vst = video_.get_status();
		const auto reg = sm_get_all_overlay_templates();
		bool has_item = false;
		bool visible_after = false;
		bool is_tpl = false;
		bool is_custom_browser = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (!overlay_reset_on_stop_ && !settings_.active_item_id.empty()) {
				const bool active_is_image =
					(settings_.video.item_type == sm_item_type_t::SM_ITEM_IMAGE);
				const bool playing_or_cued =
					(!entering_program) || active_is_image ||
					(vst.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
					 vst.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING ||
					 vst.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
				if (playing_or_cued) {
					has_item = true;
					evaluate_active_item_overlay_for_stage_locked(reg, entering_program, true);
					visible_after = settings_.browser.visible;
					is_tpl = (settings_.browser.overlay_mode ==
						  sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE);
					for (const auto &it : settings_.playlist) {
						if (it.id == settings_.active_item_id) {
							is_custom_browser =
								(it.overlay_mode ==
									 sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER ||
								 it.use_custom_overlay);
							break;
						}
					}
				}
			}
		}
		if (!has_item)
			return;
		if (is_custom_browser || is_tpl)
			browser_.set_visible(visible_after);
		if (is_tpl)
			dispatch_template_event(false);
		schedule_dock_refresh();
	}

	bool apply_item_runtime_config(const sm_playlist_item_t &item, bool start_playback)
	{
		sm_video_settings_t vs;
		sm_browser_settings_t bs;
		const bool in_program = video_.is_owner_active();
		const sm_audio_monitoring_t live_mon = audio_monitoring();
		const auto reg = sm_get_all_overlay_templates();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.video.file_path = item.file_path;
			settings_.video.item_type = item.item_type;
			settings_.video.still_duration_ms = std::max<int64_t>(0, item.still_duration_ms);
			settings_.video.speed_percent = sm_clamp_speed_percent(item.speed_percent);
			settings_.video.transition_type = item.transition_type;
			// Main playback volume and audio monitoring are controlled natively in OBS's Audio Mixer
			// and Advanced Audio Properties (unity gain on internal children; never clobber owner_ monitoring).
			settings_.video.volume_percent = 100.0;
			settings_.video.audio_monitoring = live_mon;
			settings_.video.loop = item.loop;
			settings_.video.scale_mode = item.scale_mode;
			settings_.video.end_behavior = item.end_behavior;
			settings_.video.trim_in_ms = std::max<int64_t>(0, item.trim_in_ms);
			settings_.video.trim_out_ms = std::max<int64_t>(0, item.trim_out_ms);
			settings_.video.crossfade_ms = sm_clamp_crossfade_ms(item.crossfade_ms);
			settings_.video.audio_gain_db = item.audio_gain_db;
			settings_.video.audio_norm_mode = item.audio_norm_mode;
			settings_.video.audio_fade_out_ms = item.audio_fade_out_ms;
			settings_.automation.stop_stream_on_video_end = item.stop_stream_on_end;

			// Never poison persisted settings_.video.autoplay with runtime playback;
			// pass start_playback only on the transient video settings copy.
			vs = settings_.video;
			vs.autoplay = start_playback;

			settings_.browser = active_item_browser_settings_locked(reg);
			cue_fired_for_playback_ = false;
			overlay_reset_on_stop_ = false;
			template_auto_show_pending_ = false;
			template_auto_show_delay_ms_ = 0.0;
			template_auto_show_for_browser_ = false;
			template_auto_hide_ms_ = 0.0;
			preloaded_item_id_.clear();

			evaluate_active_item_overlay_for_stage_locked(reg, in_program, start_playback);
			bs = settings_.browser;
		}

		automation_.reset_for_new_playback();
		automation_.set_stop_stream_on_video_end(item.stop_stream_on_end);
		automation_.set_looping(item.loop);

		if (start_playback) {
			const sm_global_config_t gcfg = sm_global_config_get();
			const int fade_ms = gcfg.audio_anti_pop_ms;
			audio_.begin_fade_in(fade_ms);
			video_.trigger_audio_fade_in(fade_ms);
		}

		const uint64_t gen_before = browser_.content_generation();
		video_.apply_settings(vs, start_playback);
		sync_active_item_audio_dsp(item, sm_global_config_get(),
					   sm_media_probe_cache_t::instance().revision());
		browser_.apply_settings(bs);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		dispatch_template_event(browser_.content_generation() != gen_before);

		audio_.set_video_volume_percent(vs.volume_percent);
		audio_.set_monitoring_mode(vs.audio_monitoring);
		audio_.set_browser_audio_enabled(bs.audio_enabled);
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());

		if (start_playback)
			return video_.get_status().state != sm_playback_state_t::SM_MEDIA_STATE_ERROR;
		return true;
	}

	void handle_natural_video_end(const sm_video_status_t &)
	{
		// Never run end-of-video automations (Stop Stream, Switch Scene, Next Item, Block End) while only in Preview
		if (!video_.is_owner_active()) {
			schedule_dock_refresh();
			return;
		}

		sm_end_decision_input_t dec{};
		int cur_idx = -1;
		int next_idx = -1;
		bool consumed_queued_next = false;
		bool isolate_blocks = true;
		bool has_block_header = false;
		sm_playlist_item_t block_hdr_copy;
		int block_first_playable_idx = -1;
		bool replaying_opener = false;
		bool playlist_loop = false;
		bool playlist_stop_stream_enabled = false;
		bool is_last_playable = false;
		sm_stop_stream_target_t item_stop_target;
		sm_stop_stream_target_t playlist_stop_target;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			dec.natural_end_reached = true;
			dec.stop_stream_on_end = settings_.automation.stop_stream_on_video_end;
			dec.already_triggered_for_playback = automation_.has_triggered_for_current_playback();
			dec.sequential_playback = settings_.sequential_playback;
			dec.is_item_looping = settings_.video.loop;
			isolate_blocks = settings_.isolate_blocks;
			replaying_opener = block_replaying_opener_once_;
			playlist_loop = settings_.playlist_loop;
			playlist_stop_stream_enabled = settings_.stop_stream_on_playlist_end;
			playlist_stop_target = settings_.playlist_stop_stream_target;

			const int total = static_cast<int>(settings_.playlist.size());
			for (int i = 0; i < total; ++i) {
				if (settings_.playlist[static_cast<size_t>(i)].id == settings_.active_item_id) {
					cur_idx = i;
					dec.target_scene_on_end =
						settings_.playlist[static_cast<size_t>(i)].target_scene_on_end;
					dec.is_item_looping = settings_.playlist[static_cast<size_t>(i)].loop;
					dec.stop_stream_on_end =
						settings_.playlist[static_cast<size_t>(i)].stop_stream_on_end;
					item_stop_target =
						settings_.playlist[static_cast<size_t>(i)].stop_stream_target;
					break;
				}
			}

			if (!settings_.queued_next_item_id.empty() && total > 0) {
				for (int i = 0; i < total; ++i) {
					const auto &it = settings_.playlist[static_cast<size_t>(i)];
					if (it.id == settings_.queued_next_item_id &&
					    it.item_type != sm_item_type_t::SM_ITEM_HEADER &&
					    sm_video_validate_media_file(it.file_path, true).valid) {
						next_idx = i;
						dec.has_queued_next_item = true;
						consumed_queued_next = true;
						break;
					}
				}
			}

			auto file_valid = [](const std::string &path) {
				return sm_video_validate_media_file(path, true).valid;
			};

			if (cur_idx >= 0 && total > 0) {
				const int last_playable_idx =
					sm_playlist_find_last_playable_index(settings_.playlist, file_valid);
				is_last_playable = (last_playable_idx >= 0 && cur_idx == last_playable_idx);

				const sm_block_range_t range = sm_playlist_find_block_range(settings_.playlist, cur_idx);
				if (range.header_index >= 0) {
					has_block_header = true;
					block_hdr_copy = settings_.playlist[static_cast<size_t>(range.header_index)];
					block_first_playable_idx = sm_playlist_find_first_playable_in_block(
						settings_.playlist, range.header_index, file_valid);
					if (block_hdr_copy.block_sequential)
						dec.sequential_playback = true;
				}
			}

			if (next_idx < 0 && !replaying_opener && total > 0) {
				next_idx = sm_playlist_find_next_in_block(
					settings_.playlist, cur_idx, isolate_blocks, dec.sequential_playback,
					playlist_loop, file_valid);
			}
		}

		// Evaluate active streams outside state_mutex_ so libobs output enumeration never locks with state_mutex_
		if (dec.stop_stream_on_end)
			dec.is_streaming_active = sm_automation_has_matching_active_stream(item_stop_target);

		const sm_end_action_t action = sm_automation_decide_end_action(dec);

		if (action == sm_end_action_t::SM_END_ACTION_STOP_STREAM) {
			std::vector<std::string> stopped_names;
			if (automation_.on_natural_video_end(false, &item_stop_target, &stopped_names)) {
				sm_automation_notify_streams_stopped(stopped_names, "VIDEO_END");
				sm_websocket_emit_automation_triggered(instance_uuid_, source_name(), "VIDEO_END",
								       stopped_names);
			}
			schedule_dock_refresh();
			return;
		}

		if (action == sm_end_action_t::SM_END_ACTION_SWITCH_SCENE) {
			sm_automation_switch_to_scene(dec.target_scene_on_end);
			schedule_dock_refresh();
			return;
		}

		if (action == sm_end_action_t::SM_END_ACTION_NEXT_PLAYLIST_ITEM && next_idx >= 0) {
			if (consumed_queued_next) {
				std::lock_guard<std::mutex> lock(state_mutex_);
				settings_.queued_next_item_id.clear();
			}
			struct next_task_t {
				std::weak_ptr<std::atomic_bool> alive;
				sm_source_instance_t *inst;
				int idx;
			};
			auto *payload = new next_task_t{alive_, this, next_idx};
			obs_queue_task(
				OBS_TASK_UI,
				[](void *opaque) {
					std::unique_ptr<next_task_t> task(static_cast<next_task_t *>(opaque));
					auto flag = task->alive.lock();
					if (!flag || !flag->load())
						return;
					task->inst->play_playlist_item_by_index(task->idx);
				},
				payload, false);
			return;
		}

		// Reached end of an isolated block (no next item inside the block)
		if (isolate_blocks && has_block_header && !dec.is_item_looping) {
			sm_block_end_decision_input_t bdec;
			bdec.configured_action = block_hdr_copy.block_end_action;
			bdec.replaying_opener_once = replaying_opener;
			bdec.is_streaming_active =
				(block_hdr_copy.block_end_action == sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM)
					? sm_automation_has_matching_active_stream(block_hdr_copy.stop_stream_target)
					: false;
			bdec.already_triggered_stop_stream = dec.already_triggered_for_playback;
			bdec.target_scene = block_hdr_copy.block_end_target_scene;
			bdec.target_id = block_hdr_copy.block_end_target_id;

			const sm_block_end_action_t b_action = sm_automation_decide_block_end(bdec);
			if (b_action == sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM) {
				std::vector<std::string> stopped_names;
				if (automation_.on_natural_video_end(true, &block_hdr_copy.stop_stream_target,
								     &stopped_names)) {
					sm_automation_notify_streams_stopped(stopped_names, "BLOCK_END");
					sm_websocket_emit_automation_triggered(instance_uuid_, source_name(),
									       "BLOCK_END", stopped_names);
				}
				schedule_dock_refresh();
				return;
			}
			if (b_action == sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE) {
				sm_automation_switch_to_scene(block_hdr_copy.block_end_target_scene);
				schedule_dock_refresh();
				return;
			}
			if ((b_action == sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK ||
			     b_action == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE) &&
			    block_first_playable_idx >= 0) {
				const bool once_flag =
					(b_action == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE);
				{
					std::lock_guard<std::mutex> lock(state_mutex_);
					block_replaying_opener_once_ = once_flag;
				}
				struct blk_task_t {
					std::weak_ptr<std::atomic_bool> alive;
					sm_source_instance_t *inst;
					int idx;
					bool keep_once;
				};
				auto *payload = new blk_task_t{alive_, this, block_first_playable_idx, once_flag};
				obs_queue_task(
					OBS_TASK_UI,
					[](void *opaque) {
						std::unique_ptr<blk_task_t> task(static_cast<blk_task_t *>(opaque));
						auto flag = task->alive.lock();
						if (!flag || !flag->load())
							return;
						std::string id;
						{
							std::lock_guard<std::mutex> lock(task->inst->state_mutex_);
							if (task->idx >= 0 &&
							    task->idx < static_cast<int>(
										task->inst->settings_.playlist.size())) {
								id = task->inst->settings_
									     .playlist[static_cast<size_t>(task->idx)]
									     .id;
							}
						}
						if (!id.empty())
							task->inst->play_playlist_item_by_id(id, task->keep_once);
					},
					payload, false);
				return;
			}
			if (b_action == sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM &&
			    block_first_playable_idx >= 0) {
				struct cue_task_t {
					std::weak_ptr<std::atomic_bool> alive;
					sm_source_instance_t *inst;
					int idx;
				};
				auto *payload = new cue_task_t{alive_, this, block_first_playable_idx};
				obs_queue_task(
					OBS_TASK_UI,
					[](void *opaque) {
						std::unique_ptr<cue_task_t> task(static_cast<cue_task_t *>(opaque));
						auto flag = task->alive.lock();
						if (!flag || !flag->load())
							return;
						task->inst->cue_playlist_item_by_index(task->idx);
					},
					payload, false);
				return;
			}
			if (b_action == sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET &&
			    !block_hdr_copy.block_end_target_id.empty()) {
				struct tgt_task_t {
					std::weak_ptr<std::atomic_bool> alive;
					sm_source_instance_t *inst;
					std::string target_id;
				};
				auto *payload = new tgt_task_t{alive_, this, block_hdr_copy.block_end_target_id};
				obs_queue_task(
					OBS_TASK_UI,
					[](void *opaque) {
						std::unique_ptr<tgt_task_t> task(static_cast<tgt_task_t *>(opaque));
						auto flag = task->alive.lock();
						if (!flag || !flag->load())
							return;
						if (!task->inst->play_block(task->target_id))
							task->inst->play_playlist_item_by_id(task->target_id);
					},
					payload, false);
				return;
			}

			// Default SM_BLOCK_END_STOP (or post-PLAY_FIRST_ONCE guard): stop cleanly & apply block_end_screen
			{
				std::lock_guard<std::mutex> lock(state_mutex_);
				block_replaying_opener_once_ = false;
				active_block_id_.clear();
				settings_.video.end_behavior = block_hdr_copy.block_end_screen;
				if (block_hdr_copy.block_end_screen == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
					settings_.active_item_id.clear();
			}
			video_.set_end_behavior(block_hdr_copy.block_end_screen);
			if (block_hdr_copy.block_end_screen == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
				video_.stop();
		}

		// End of playlist / last playable video automation (applies sequentially or directly, unless looping)
		if (playlist_stop_stream_enabled && is_last_playable && !replaying_opener && !dec.is_item_looping &&
		    next_idx < 0) {
			sm_playlist_end_decision_input_t pdec;
			pdec.stop_stream_on_playlist_end = playlist_stop_stream_enabled;
			pdec.is_last_playable_item = is_last_playable;
			pdec.has_next_item = (next_idx >= 0);
			pdec.is_item_looping = dec.is_item_looping;
			pdec.is_playlist_looping = playlist_loop;
			pdec.already_triggered_stop_stream = automation_.has_triggered_for_current_playback();
			pdec.is_streaming_active = sm_automation_has_matching_active_stream(playlist_stop_target);
			if (sm_automation_decide_playlist_end_stop_stream(pdec)) {
				std::vector<std::string> stopped_names;
				if (automation_.on_natural_video_end(true, &playlist_stop_target, &stopped_names)) {
					sm_automation_notify_streams_stopped(stopped_names, "PLAYLIST_END");
					sm_websocket_emit_automation_triggered(instance_uuid_, source_name(),
									       "PLAYLIST_END", stopped_names);
				}
			}
		}

		schedule_dock_refresh();
	}

	void apply_all_settings(const sm_source_settings_t &next, bool sync_global_drop)
	{
		sm_source_settings_t normalized = next;
		// Main playback volume and audio monitoring are controlled natively in OBS's Audio Mixer
		// and Advanced Audio Properties (unity gain on internal children; never clobber owner_ monitoring).
		normalized.video.volume_percent = 100.0;
		if (owner_)
			normalized.video.audio_monitoring =
				from_obs_monitoring_type(obs_source_get_monitoring_type(owner_));
		materialize_browser_for_template(&normalized.browser, sm_get_all_overlay_templates());

		bool file_changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			file_changed = (normalized.video.file_path != settings_.video.file_path);
			settings_ = normalized;
			if (file_changed)
				cue_fired_for_playback_ = false;
		}

		if (file_changed) {
			automation_.reset_for_new_playback();
			const int anti_pop_ms = sm_global_config_get().audio_anti_pop_ms;
			audio_.begin_fade_in(anti_pop_ms);
			video_.trigger_audio_fade_in(anti_pop_ms);
		}

		automation_.set_stop_stream_on_video_end(normalized.automation.stop_stream_on_video_end);
		automation_.set_safety_strict_mode(normalized.automation.safety_strict_mode);
		automation_.set_looping(normalized.video.loop);

		video_.set_scene_leave_action(normalized.scene_leave_action);
		video_.apply_settings(normalized.video);
		browser_.apply_settings(normalized.browser);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());

		audio_.set_video_volume_percent(normalized.video.volume_percent);
		audio_.set_monitoring_mode(normalized.video.audio_monitoring);
		audio_.set_browser_audio_enabled(normalized.browser.audio_enabled);
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());
		{
			sm_playlist_item_t synth;
			synth.file_path = normalized.video.file_path;
			synth.item_type = normalized.video.item_type;
			synth.trim_in_ms = normalized.video.trim_in_ms;
			synth.audio_gain_db = normalized.video.audio_gain_db;
			synth.audio_norm_mode = normalized.video.audio_norm_mode;
			synth.audio_fade_out_ms = normalized.video.audio_fade_out_ms;
			sync_active_item_audio_dsp(synth, sm_global_config_get(),
						   sm_media_probe_cache_t::instance().revision());
		}

		if (sync_global_drop) {
			sm_global_config_t cfg = sm_global_config_get();
			cfg.drop_mode = normalized.automation.drop_mode;
			cfg.prefer_stream_media = normalized.automation.prefer_stream_media;
			cfg.safety_strict_mode = normalized.automation.safety_strict_mode;
			sm_global_config_set(cfg);
			sm_global_config_save_default();
			if (g_refresh_drop_ui_cb)
				g_refresh_drop_ui_cb();
		}
	}

	sm_browser_settings_t
	active_item_browser_settings_locked(const std::vector<sm_overlay_template_def_t> &reg) const
	{
		sm_browser_settings_t bs = base_browser_settings_;
		if (!settings_.active_item_id.empty()) {
			for (const auto &it : settings_.playlist) {
				if (it.id != settings_.active_item_id)
					continue;
				switch (it.overlay_mode) {
				case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE:
					bs.enabled = true;
					bs.visible = it.overlay_visible;
					bs.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
					if (!it.overlay_template_id.empty())
						bs.template_id = it.overlay_template_id;
					break;
				case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER:
					bs.enabled = true;
					bs.visible = it.overlay_visible;
					bs.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER;
					bs.is_local_file = it.overlay_is_local_file;
					if (it.overlay_is_local_file)
						bs.local_file = it.overlay_local_file;
					else
						bs.url = it.overlay_url;
					break;
				case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED:
					bs.visible = false;
					break;
				case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT:
				default:
					if (it.use_custom_overlay) {
						bs.enabled = true;
						bs.visible = it.overlay_visible;
						bs.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER;
						bs.is_local_file = it.overlay_is_local_file;
						if (it.overlay_is_local_file)
							bs.local_file = it.overlay_local_file;
						else
							bs.url = it.overlay_url;
					}
					break;
				}
				break;
			}
		}
		materialize_browser_for_template(&bs, reg);
		return bs;
	}

	void dispatch_template_event(bool schedule_replay_burst)
	{
		const auto reg = sm_get_all_overlay_templates();
		std::string payload;
		std::string emit_uuid;
		std::string emit_item_id;
		std::string emit_tpl_id;
		uint64_t emit_rev = 0;
		const bool in_program = video_.is_owner_active();
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (browser_preview_active_) {
				payload = browser_preview_payload_;
				last_template_payload_ = payload;
				if (schedule_replay_burst && !payload.empty()) {
					template_replay_1_ms_ = 250.0;
					template_replay_2_ms_ = 800.0;
					template_replay_3_ms_ = 1500.0;
				}
			} else if (settings_.browser.overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE ||
				   !settings_.browser.enabled) {
				last_template_payload_.clear();
				template_replay_1_ms_ = 0.0;
				template_replay_2_ms_ = 0.0;
				template_replay_3_ms_ = 0.0;
				return;
			} else {
				const sm_playlist_item_t *active_item = nullptr;
				if (!overlay_reset_on_stop_ && !settings_.active_item_id.empty()) {
					for (const auto &it : settings_.playlist) {
						if (it.id == settings_.active_item_id) {
							active_item = &it;
							break;
						}
					}
				}
				const auto *tpl_def = resolve_template_def_in_registry(reg, settings_.browser.template_id);
				const sm_template_data_t &eff_data = active_item ? active_item->overlay_template_data
										 : base_browser_settings_.template_data;
				const auto resolved_opts = sm_template_resolve_options(
					tpl_def, &base_browser_settings_.template_data,
					active_item ? &active_item->overlay_template_data : nullptr);
				const bool active = settings_.browser.visible &&
						    (!active_item ||
						     active_item->overlay_mode !=
							     sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED);
				emit_rev = ++template_revision_;
				emit_uuid = settings_.instance_uuid;
				emit_item_id = active_item ? active_item->id : std::string();
				emit_tpl_id = tpl_def ? tpl_def->id : settings_.browser.template_id;
				payload = sm_template_build_js_event_json(emit_rev, emit_tpl_id, emit_item_id, active,
									  in_program, tpl_def, eff_data, resolved_opts);
				last_template_payload_ = payload;
				if (schedule_replay_burst) {
					template_replay_1_ms_ = 250.0;
					template_replay_2_ms_ = 800.0;
					template_replay_3_ms_ = 1500.0;
				}
			}
		}
		if (!payload.empty()) {
			browser_.dispatch_js_event("streammedia:template", payload);
			if (!emit_uuid.empty())
				sm_websocket_emit_template_state(emit_uuid, source_name(), emit_item_id, emit_tpl_id,
								 emit_rev);
		}
	}

	void apply_browser_runtime_settings(const sm_browser_settings_t &bs)
	{
		browser_.apply_settings(bs);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		audio_.set_browser_audio_enabled(bs.audio_enabled);
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());
	}

	// Shows/hides the Browser Layer for the current playback without touching the persisted base overlay.
	void set_overlay_visible_runtime(bool visible)
	{
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			changed = (settings_.browser.visible != visible);
			settings_.browser.visible = visible;
		}
		if (changed)
			browser_.set_visible(visible);
	}

	// When playback stops (manual Stop or scene-leave auto-stop), drop any item/cue overlay and
	// return to the source's base Browser Layer so nothing lingers on the scene.
	void hide_overlay_on_playback_stop()
	{
		const auto reg = sm_get_all_overlay_templates();
		sm_browser_settings_t bs;
		bool hide_tpl_slots = false;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (!settings_.active_item_id.empty()) {
				for (auto &it : settings_.playlist) {
					if (it.id != settings_.active_item_id)
						continue;
					const auto *tpl_def =
						resolve_template_def_in_registry(reg, settings_.browser.template_id);
					if (sm_template_resolve_hide_on_stop(tpl_def,
									     &base_browser_settings_.template_data,
									     &it.overlay_template_data)) {
						sm_template_clear_slots(&it.overlay_template_data);
						hide_tpl_slots = true;
					}
					break;
				}
			}
			settings_.browser = base_browser_settings_;
			materialize_browser_for_template(&settings_.browser, reg);
			cue_fired_for_playback_ = false;
			overlay_reset_on_stop_ = true;
			template_auto_show_pending_ = false;
			template_auto_show_delay_ms_ = 0.0;
			template_auto_show_for_browser_ = false;
			template_auto_hide_ms_ = 0.0;
			bs = settings_.browser;
		}
		const uint64_t gen_before = browser_.content_generation();
		apply_browser_runtime_settings(bs);
		if (hide_tpl_slots || bs.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
			dispatch_template_event(browser_.content_generation() != gen_before);
	}

	// Re-applies the active item's overlay when playback resumes after a stop.
	void restore_active_item_overlay_if_pending()
	{
		const auto reg = sm_get_all_overlay_templates();
		const bool in_program = video_.is_owner_active();
		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			if (!overlay_reset_on_stop_)
				return;
			overlay_reset_on_stop_ = false;
			settings_.browser = active_item_browser_settings_locked(reg);
			evaluate_active_item_overlay_for_stage_locked(reg, in_program, true);
			bs = settings_.browser;
		}
		const uint64_t gen_before = browser_.content_generation();
		apply_browser_runtime_settings(bs);
		dispatch_template_event(browser_.content_generation() != gen_before);
		schedule_dock_refresh();
	}

	void reset_active_playback_and_restore_base_overlay()
	{
		sm_video_settings_t vs;
		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			settings_.active_item_id.clear();
			active_block_id_.clear();
			block_replaying_opener_once_ = false;
			settings_.video.file_path.clear();
			settings_.video.autoplay = false;
			settings_.video.loop = false;
			settings_.video.trim_in_ms = 0;
			settings_.video.trim_out_ms = 0;
			settings_.automation.stop_stream_on_video_end = false;
			settings_.browser = base_browser_settings_;
			cue_fired_for_playback_ = false;
			overlay_reset_on_stop_ = false;
			vs = settings_.video;
			bs = base_browser_settings_;
		}

		automation_.on_manual_stop();
		automation_.set_stop_stream_on_video_end(false);
		automation_.set_looping(false);

		video_.stop();
		video_.apply_settings(vs);
		browser_.apply_settings(bs);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		audio_.set_browser_audio_enabled(bs.audio_enabled);
		audio_.sync_sources(video_.child_source(), video_.fading_child_source(), browser_.child_source());
	}

	void sync_settings_to_obs_data()
	{
		if (!owner_)
			return;
		obs_data_t *data = obs_source_get_settings(owner_);
		if (!data)
			return;
		const sm_audio_monitoring_t live_mon = audio_monitoring();
		std::string emit_uuid;
		size_t item_count = 0;
		{
			std::lock_guard<std::mutex> lock(state_mutex_);
			sm_source_settings_t to_save = settings_;
			to_save.video.audio_monitoring = live_mon;
			to_save.browser = base_browser_settings_;
			if (!to_save.playlist.empty()) {
				to_save.video.autoplay = false;
				to_save.video.restart_on_activate = false;
			}
			sm_settings_save_to_data(to_save, data);
			emit_uuid = settings_.instance_uuid;
			item_count = settings_.playlist.size();
		}
		obs_data_release(data);

		const uint64_t rev = ++playlist_revision_;
		if (!emit_uuid.empty())
			sm_websocket_emit_playlist_changed(emit_uuid, source_name(), item_count, rev);
	}

	obs_source_t *owner_ = nullptr;
	std::shared_ptr<std::atomic_bool> alive_;
	mutable std::mutex state_mutex_;
	sm_source_settings_t settings_;
	sm_browser_settings_t base_browser_settings_;
	sm_canvas_manager_t canvas_;
	sm_audio_mixer_t audio_mixer_;
	sm_video_engine_t video_;
	sm_browser_layer_t browser_;
	sm_audio_manager_t audio_;
	sm_compositor_t compositor_;
	sm_stream_automation_t automation_;

	bool cue_fired_for_playback_ = false;
	bool overlay_reset_on_stop_ = false;
	double time_event_accum_ms_ = 0.0;
	uint64_t template_revision_ = 0;
	std::string last_template_payload_;
	double template_replay_1_ms_ = 0.0;
	double template_replay_2_ms_ = 0.0;
	double template_replay_3_ms_ = 0.0;
	bool template_auto_show_pending_ = false;
	double template_auto_show_delay_ms_ = 0.0;
	bool template_auto_show_for_browser_ = false;
	double template_auto_hide_ms_ = 0.0;
	std::string active_block_id_;
	bool block_replaying_opener_once_ = false;
	std::string preloaded_item_id_;
	std::string instance_uuid_;
	std::atomic<uint64_t> playlist_revision_{0};
	uint64_t last_dsp_probe_rev_ = 0;
	bool last_dsp_norm_enabled_ = false;
	double last_dsp_target_lufs_ = -16.0;
	double last_dsp_max_gain_db_ = 12.0;
	bool browser_preview_active_ = false;
	std::string browser_preview_file_path_;
	std::string browser_preview_payload_;
};

std::string build_unique_scene_source_name(const std::string &scene_name)
{
	const std::string base = std::string(SM_SOURCE_DISPLAY_NAME);
	obs_source_t *existing = obs_get_source_by_name(base.c_str());
	if (!existing)
		return base;
	obs_source_release(existing);

	if (!scene_name.empty()) {
		const std::string scoped = base + " - " + scene_name;
		existing = obs_get_source_by_name(scoped.c_str());
		if (!existing)
			return scoped;
		obs_source_release(existing);
	}

	for (int i = 2; i < 1000; ++i) {
		const std::string numbered = base + " (" + std::to_string(i) + ")";
		existing = obs_get_source_by_name(numbered.c_str());
		if (!existing)
			return numbered;
		obs_source_release(existing);
	}
	return base + "-" + sm_generate_uuid().substr(0, 8);
}

struct collect_sm_ctx_t {
	std::vector<sm_scene_source_entry_t> entries;
};

bool enum_collect_stream_media_cb(obs_scene_t *, obs_sceneitem_t *item, void *opaque)
{
	auto *ctx = static_cast<collect_sm_ctx_t *>(opaque);
	if (!item || !ctx)
		return true;
	obs_source_t *src = obs_sceneitem_get_source(item);
	if (!src)
		return true;
	const char *id = obs_source_get_id(src);
	if (id && std::strcmp(id, SM_SOURCE_ID) == 0) {
		std::string uuid;
		obs_data_t *s = obs_source_get_settings(src);
		if (s) {
			const char *u = obs_data_get_string(s, "instance_uuid");
			if (u && u[0] != '\0')
				uuid = u;
			obs_data_release(s);
		}
		if (!uuid.empty()) {
			const bool exists = std::any_of(
				ctx->entries.begin(), ctx->entries.end(),
				[&uuid](const sm_scene_source_entry_t &e) { return e.source_uuid == uuid; });
			if (!exists) {
				const char *name = obs_source_get_name(src);
				ctx->entries.push_back(sm_scene_source_entry_t{uuid, name ? name : SM_SOURCE_DISPLAY_NAME});
			}
		}
	}
	return true;
}

obs_source_t *get_editable_scene_source()
{
	if (obs_frontend_preview_program_mode_active()) {
		obs_source_t *preview = obs_frontend_get_current_preview_scene();
		if (preview)
			return preview;
	}
	return obs_frontend_get_current_scene();
}

obs_source_t *resolve_target_scene_source(const std::string &scene_name)
{
	if (scene_name.empty())
		return get_editable_scene_source();

	obs_source_t *src = obs_get_source_by_name(scene_name.c_str());
	if (!src)
		return nullptr;
	if (!obs_scene_from_source(src)) {
		obs_source_release(src);
		return nullptr;
	}
	return src;
}

void transition_target_scene_to_program(const std::string &scene_name)
{
	obs_source_t *target_scene = resolve_target_scene_source(scene_name);
	if (!target_scene)
		return;

	if (obs_frontend_preview_program_mode_active()) {
		obs_source_t *cur_preview = obs_frontend_get_current_preview_scene();
		const bool same_preview = (cur_preview == target_scene);
		if (cur_preview)
			obs_source_release(cur_preview);
		if (!same_preview)
			obs_frontend_set_current_preview_scene(target_scene);
		obs_frontend_preview_program_trigger_transition();
	} else {
		obs_source_t *cur_program = obs_frontend_get_current_scene();
		const bool same_program = (cur_program == target_scene);
		if (cur_program)
			obs_source_release(cur_program);
		if (!same_program)
			obs_frontend_set_current_scene(target_scene);
	}

	obs_source_release(target_scene);
}

sm_instance_lease_t acquire_instance_lease_by_uuid(const std::string &uuid)
{
	if (uuid.empty())
		return {};
	std::lock_guard<std::mutex> lock(g_instance_map_mutex);
	const auto it = g_instance_map.find(uuid);
	if (it == g_instance_map.end() || !it->second)
		return {};
	obs_source_t *owner = it->second->owner_source();
	obs_source_t *ref = owner ? obs_source_get_ref(owner) : nullptr;
	if (!ref)
		return {};
	return sm_instance_lease_t(it->second, ref);
}

sm_instance_lease_t find_or_create_target_instance(const sm_dock_target_t &target, bool create_if_missing,
						   std::string *out_scene_name = nullptr)
{
	obs_source_t *scene_src = resolve_target_scene_source(target.scene_name);
	if (!scene_src) {
		// Resilient UUID fallback when a pinned tab's scene was renamed in OBS
		if (!target.source_uuid.empty() && !create_if_missing) {
			sm_instance_lease_t direct = acquire_instance_lease_by_uuid(target.source_uuid);
			if (direct && out_scene_name) {
				for (const std::string &sc : sm_automation_list_obs_scenes()) {
					for (const auto &entry : sm_scene_list_stream_media_sources(sc)) {
						if (entry.source_uuid == target.source_uuid) {
							*out_scene_name = sc;
							break;
						}
					}
					if (!out_scene_name->empty())
						break;
				}
			}
			return direct;
		}
		return {};
	}

	const char *sn = obs_source_get_name(scene_src);
	const std::string scene_name = sn ? sn : "";
	if (out_scene_name)
		*out_scene_name = scene_name;

	obs_scene_t *scene = obs_scene_from_source(scene_src);
	if (!scene) {
		obs_source_release(scene_src);
		return {};
	}

	collect_sm_ctx_t collect_ctx;
	obs_scene_enum_items(scene, enum_collect_stream_media_cb, &collect_ctx);

	std::string chosen_uuid;
	if (!target.source_uuid.empty()) {
		for (const auto &entry : collect_ctx.entries) {
			if (entry.source_uuid == target.source_uuid) {
				chosen_uuid = entry.source_uuid;
				break;
			}
		}
	}
	if (chosen_uuid.empty() && !collect_ctx.entries.empty())
		chosen_uuid = collect_ctx.entries.front().source_uuid;

	if (chosen_uuid.empty() && create_if_missing) {
		const std::string new_uuid = sm_generate_uuid();
		const std::string new_name = build_unique_scene_source_name(scene_name);

		obs_data_t *settings = obs_data_create();
		sm_settings_apply_defaults(settings);
		obs_data_set_string(settings, "instance_uuid", new_uuid.c_str());

		obs_source_t *new_source = obs_source_create(SM_SOURCE_ID, new_name.c_str(), settings, nullptr);
		obs_data_release(settings);

		if (new_source) {
			obs_scene_add(scene, new_source);
			obs_source_release(new_source);
			chosen_uuid = new_uuid;
		}
	}

	obs_source_release(scene_src);

	if (chosen_uuid.empty())
		return {};

	return acquire_instance_lease_by_uuid(chosen_uuid);
}

const char *sm_get_name(void *)
{
	return obs_module_text("SourceName");
}

void *sm_create(obs_data_t *settings, obs_source_t *source)
{
	return new sm_source_instance_t(settings, source);
}

void sm_destroy(void *data)
{
	delete static_cast<sm_source_instance_t *>(data);
}

void sm_update(void *data, obs_data_t *settings)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->update(settings);
}

void sm_load(void *data, obs_data_t *settings)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->on_load(settings);
}

void sm_get_defaults(obs_data_t *settings)
{
	sm_settings_apply_defaults(settings);
}

bool sm_prop_local_file_toggled(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool is_browser =
		(sm_overlay_mode_from_int(static_cast<int>(obs_data_get_int(settings, "browser_overlay_mode"))) ==
		 sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER);
	const bool is_local = obs_data_get_bool(settings, "browser_is_local_file");
	if (obs_property_t *p = obs_properties_get(props, "browser_template_id"))
		obs_property_set_visible(p, !is_browser);
	if (obs_property_t *p = obs_properties_get(props, "browser_template_preset"))
		obs_property_set_visible(p, is_browser);
	if (obs_property_t *p = obs_properties_get(props, "browser_is_local_file"))
		obs_property_set_visible(p, is_browser);
	if (obs_property_t *p = obs_properties_get(props, "browser_url"))
		obs_property_set_visible(p, is_browser && !is_local);
	if (obs_property_t *p = obs_properties_get(props, "browser_local_file"))
		obs_property_set_visible(p, is_browser && is_local);
	return true;
}

bool sm_prop_auto_res_toggled(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool auto_res = obs_data_get_bool(settings, "browser_auto_resolution");
	if (obs_property_t *p = obs_properties_get(props, "browser_width"))
		obs_property_set_enabled(p, !auto_res);
	if (obs_property_t *p = obs_properties_get(props, "browser_height"))
		obs_property_set_enabled(p, !auto_res);
	return true;
}

bool sm_prop_template_preset_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const char *tpl = obs_data_get_string(settings, "browser_template_preset");
	if (!tpl || tpl[0] == '\0')
		return false;
	const std::string rel = std::string("templates/") + tpl;
	char *resolved = obs_module_file(rel.c_str());
	if (!resolved)
		return false;
	obs_data_set_bool(settings, "browser_enabled", true);
	obs_data_set_bool(settings, "browser_visible", true);
	obs_data_set_bool(settings, "browser_is_local_file", true);
	obs_data_set_string(settings, "browser_local_file", resolved);
	obs_data_set_string(settings, "browser_template_preset", "");
	bfree(resolved);
	return sm_prop_local_file_toggled(props, nullptr, settings);
}

bool sm_prop_reload_clicked(obs_properties_t *, obs_property_t *, void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->ws_reload_overlay();
	return false;
}

bool sm_prop_source_role_changed(obs_properties_t *, obs_property_t *, obs_data_t *settings)
{
	const sm_source_role_t role = sm_source_role_from_int(static_cast<int>(obs_data_get_int(settings, "source_role")));
	if (role == sm_source_role_t::SM_ROLE_CUSTOM)
		return false;
	sm_source_settings_t tmp;
	sm_source_apply_role_preset(&tmp, role);
	obs_data_set_bool(settings, "sequential_playback", tmp.sequential_playback);
	obs_data_set_bool(settings, "playlist_loop", tmp.playlist_loop);
	obs_data_set_bool(settings, "isolate_blocks", tmp.isolate_blocks);
	obs_data_set_int(settings, "duplicate_policy", static_cast<long long>(tmp.duplicate_policy));
	obs_data_set_int(settings, "default_item_end_behavior", static_cast<long long>(tmp.default_item_end_behavior));
	return true;
}

obs_properties_t *sm_get_properties(void *)
{
	obs_properties_t *props = obs_properties_create();

	// 0. Perfil da Fonte & Comportamento (sincronizado com a Dock)
	obs_properties_t *profile_group = obs_properties_create();
	obs_property_t *role_prop = obs_properties_add_list(profile_group, "source_role",
							    obs_module_text("SourceProfileRoleLabel"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(role_prop, obs_module_text("SourceProfileRoleSegments"),
				  static_cast<long long>(sm_source_role_t::SM_ROLE_INDIVIDUAL));
	obs_property_list_add_int(role_prop, obs_module_text("SourceProfileRoleIntervals"),
				  static_cast<long long>(sm_source_role_t::SM_ROLE_SEQUENCES));
	obs_property_list_add_int(role_prop, obs_module_text("SourceProfileRoleCustom"),
				  static_cast<long long>(sm_source_role_t::SM_ROLE_CUSTOM));
	obs_property_set_modified_callback(role_prop, sm_prop_source_role_changed);

	obs_properties_add_bool(profile_group, "sequential_playback", obs_module_text("DockSequentialPlayback"));
	obs_properties_add_bool(profile_group, "playlist_loop", obs_module_text("DockPlaylistLoop"));
	obs_properties_add_bool(profile_group, "isolate_blocks", obs_module_text("SourceProfileIsolateBlocksCheck"));

	obs_property_t *leave_prop = obs_properties_add_list(profile_group, "scene_leave_action",
							     obs_module_text("SourceProfileSceneLeaveLabel"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(leave_prop, obs_module_text("SceneLeaveInherit"),
				  static_cast<long long>(sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL));
	obs_property_list_add_int(leave_prop, obs_module_text("SceneLeaveStop"),
				  static_cast<long long>(sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP));
	obs_property_list_add_int(leave_prop, obs_module_text("SceneLeavePause"),
				  static_cast<long long>(sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE));
	obs_property_list_add_int(leave_prop, obs_module_text("SceneLeaveContinue"),
				  static_cast<long long>(sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE));

	obs_property_t *dup_prop = obs_properties_add_list(profile_group, "duplicate_policy",
							   obs_module_text("SourceProfileDupPolicyLabel"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(dup_prop, obs_module_text("DupPolicyAsk"),
				  static_cast<long long>(sm_duplicate_policy_t::SM_DUP_ASK));
	obs_property_list_add_int(dup_prop, obs_module_text("DupPolicyBlock"),
				  static_cast<long long>(sm_duplicate_policy_t::SM_DUP_BLOCK));
	obs_property_list_add_int(dup_prop, obs_module_text("DupPolicyAllow"),
				  static_cast<long long>(sm_duplicate_policy_t::SM_DUP_ALLOW));

	obs_properties_add_group(props, "group_profile", obs_module_text("GroupSourceProfile"), OBS_GROUP_NORMAL,
				 profile_group);

	// 1. Reprodução de vídeo
	obs_properties_t *video_group = obs_properties_create();
	obs_properties_add_path(video_group, "video_file", obs_module_text("VideoFile"), OBS_PATH_FILE,
				obs_module_text("VideoFileFilter"), nullptr);
	obs_properties_add_bool(video_group, "video_autoplay", obs_module_text("VideoAutoplay"));
	obs_properties_add_bool(video_group, "video_loop", obs_module_text("VideoLoop"));

	obs_property_t *scale_prop = obs_properties_add_list(video_group, "video_scale_mode",
							     obs_module_text("VideoScaleMode"), OBS_COMBO_TYPE_LIST,
							     OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(scale_prop, obs_module_text("ScaleModeFit"),
				  static_cast<long long>(sm_scale_mode_t::SM_SCALE_FIT));
	obs_property_list_add_int(scale_prop, obs_module_text("ScaleModeCover"),
				  static_cast<long long>(sm_scale_mode_t::SM_SCALE_COVER));
	obs_property_list_add_int(scale_prop, obs_module_text("ScaleModeStretch"),
				  static_cast<long long>(sm_scale_mode_t::SM_SCALE_STRETCH));

	obs_property_t *end_prop = obs_properties_add_list(video_group, "video_end_behavior",
							   obs_module_text("VideoEndBehavior"), OBS_COMBO_TYPE_LIST,
							   OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(end_prop, obs_module_text("EndBehaviorFreeze"),
				  static_cast<long long>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
	obs_property_list_add_int(end_prop, obs_module_text("EndBehaviorClear"),
				  static_cast<long long>(sm_end_behavior_t::SM_END_CLEAR_SCREEN));

	obs_properties_add_bool(video_group, "video_restart_on_activate", obs_module_text("VideoRestartOnActivate"));
	obs_properties_add_group(props, "group_video", obs_module_text("GroupVideo"), OBS_GROUP_NORMAL, video_group);

	// 2. Browser Layer / Overlay Template
	obs_properties_t *browser_group = obs_properties_create();
	obs_properties_add_bool(browser_group, "browser_enabled", obs_module_text("BrowserEnabled"));

	obs_property_t *ov_mode_prop = obs_properties_add_list(browser_group, "browser_overlay_mode",
							       obs_module_text("OverlayModeLabel"), OBS_COMBO_TYPE_LIST,
							       OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(ov_mode_prop, obs_module_text("OverlayModeTemplate"),
				  static_cast<long long>(sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
	obs_property_list_add_int(ov_mode_prop, obs_module_text("OverlayModeBrowser"),
				  static_cast<long long>(sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER));
	obs_property_set_modified_callback(ov_mode_prop, sm_prop_local_file_toggled);

	obs_property_t *tpl_id_prop = obs_properties_add_list(browser_group, "browser_template_id",
							      obs_module_text("OverlayTemplateSelectLabel"),
							      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	const auto all_tpls = sm_get_all_overlay_templates();
	for (const auto &tpl : all_tpls)
		obs_property_list_add_string(tpl_id_prop, tpl.name.c_str(), tpl.id.c_str());

	obs_property_t *tpl_prop = obs_properties_add_list(browser_group, "browser_template_preset",
							   obs_module_text("BrowserTemplatePresetLabel"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(tpl_prop, obs_module_text("BrowserTemplateSelectPlaceholder"), "");
	obs_property_list_add_string(tpl_prop, obs_module_text("BrowserTemplateLowerThird"), "lower-third.html");
	obs_property_list_add_string(tpl_prop, obs_module_text("BrowserTemplateProgressBar"), "progress-bar.html");
	obs_property_list_add_string(tpl_prop, obs_module_text("BrowserTemplateCueCountdown"), "cue-countdown.html");
	obs_property_set_modified_callback(tpl_prop, sm_prop_template_preset_changed);

	obs_property_t *local_toggle = obs_properties_add_bool(browser_group, "browser_is_local_file",
							       obs_module_text("BrowserIsLocalFile"));
	obs_property_set_modified_callback(local_toggle, sm_prop_local_file_toggled);

	obs_properties_add_text(browser_group, "browser_url", obs_module_text("BrowserUrl"), OBS_TEXT_DEFAULT);
	obs_properties_add_path(browser_group, "browser_local_file", obs_module_text("BrowserLocalFile"), OBS_PATH_FILE,
				obs_module_text("BrowserLocalFileFilter"), nullptr);

	obs_property_t *auto_res = obs_properties_add_bool(browser_group, "browser_auto_resolution",
							   obs_module_text("BrowserAutoResolution"));
	obs_property_set_modified_callback(auto_res, sm_prop_auto_res_toggled);

	obs_properties_add_int(browser_group, "browser_width", obs_module_text("BrowserWidth"), 16, 8192, 1);
	obs_properties_add_int(browser_group, "browser_height", obs_module_text("BrowserHeight"), 16, 8192, 1);
	obs_properties_add_bool(browser_group, "browser_transparent", obs_module_text("BrowserTransparent"));
	obs_properties_add_int_slider(browser_group, "browser_fps", obs_module_text("BrowserFps"), 1, 120, 1);
	obs_properties_add_bool(browser_group, "browser_visible", obs_module_text("BrowserVisible"));
	obs_properties_add_bool(browser_group, "browser_audio_enabled", obs_module_text("BrowserAudioEnabled"));
	obs_properties_add_button(browser_group, "browser_reload", obs_module_text("BrowserReload"),
				  sm_prop_reload_clicked);
	obs_properties_add_group(props, "group_browser", obs_module_text("GroupBrowser"), OBS_GROUP_NORMAL,
				 browser_group);

	// 3. Automação
	obs_properties_t *auto_group = obs_properties_create();
	obs_properties_add_bool(auto_group, "auto_stop_stream_on_end", obs_module_text("AutoStopStreamOnVideoEnd"));

	obs_property_t *drop_prop = obs_properties_add_list(auto_group, "drop_mode", obs_module_text("DropMode"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(drop_prop, obs_module_text("DropModeStreamMediaDefault"),
				  static_cast<long long>(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT));
	obs_property_list_add_int(drop_prop, obs_module_text("DropModePreserveObs"),
				  static_cast<long long>(sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS));
	obs_property_list_add_int(drop_prop, obs_module_text("DropModeAsk"),
				  static_cast<long long>(sm_drop_mode_t::SM_DROP_MODE_ASK));

	obs_properties_add_bool(auto_group, "prefer_stream_media", obs_module_text("PreferStreamMedia"));
	obs_properties_add_bool(auto_group, "safety_strict_mode", obs_module_text("SafetyStrictMode"));
	obs_property_t *uuid_prop =
		obs_properties_add_text(auto_group, "instance_uuid", "UUID (WebSocket)", OBS_TEXT_DEFAULT);
	obs_property_set_enabled(uuid_prop, false);

	obs_properties_add_group(props, "group_automation", obs_module_text("GroupAutomation"), OBS_GROUP_NORMAL,
				 auto_group);

	return props;
}

uint32_t sm_get_width(void *data)
{
	return data ? static_cast<sm_source_instance_t *>(data)->width() : SM_DEFAULT_CANVAS_WIDTH;
}

uint32_t sm_get_height(void *data)
{
	return data ? static_cast<sm_source_instance_t *>(data)->height() : SM_DEFAULT_CANVAS_HEIGHT;
}

void sm_video_tick(void *data, float seconds)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->video_tick(seconds);
}

void sm_video_render(void *data, gs_effect_t *effect)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->video_render(effect);
}

void sm_activate(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->on_activate(true);
}

void sm_deactivate(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->on_activate(false);
}

void sm_show(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->on_show(true);
}

void sm_hide(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->on_show(false);
}

void sm_enum_active(void *data, obs_source_enum_proc_t callback, void *param)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->enum_active_sources(callback, param);
}

void sm_media_play_pause(void *data, bool pause)
{
	if (!data)
		return;
	auto *inst = static_cast<sm_source_instance_t *>(data);
	if (pause)
		inst->ws_pause();
	else
		inst->ws_play();
}

void sm_media_restart(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->ws_restart();
}

void sm_media_stop(void *data)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->ws_stop();
}

int64_t sm_media_get_duration(void *data)
{
	return data ? static_cast<sm_source_instance_t *>(data)->media_duration_ms() : 0;
}

int64_t sm_media_get_time(void *data)
{
	return data ? static_cast<sm_source_instance_t *>(data)->media_position_ms() : 0;
}

void sm_media_set_time(void *data, int64_t ms)
{
	if (data)
		static_cast<sm_source_instance_t *>(data)->ws_seek(ms);
}

enum obs_media_state sm_media_get_state(void *data)
{
	return data ? static_cast<sm_source_instance_t *>(data)->media_state_for_obs() : OBS_MEDIA_STATE_NONE;
}

#endif

} // namespace

void sm_refresh_drop_ui_callback_set(void (*cb)())
{
	g_refresh_drop_ui_cb = cb;
}

void sm_register_source()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_info info{};
	info.id = SM_SOURCE_ID;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
			    OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CONTROLLABLE_MEDIA;
	info.icon_type = OBS_ICON_TYPE_MEDIA;
	info.get_name = sm_get_name;
	info.create = sm_create;
	info.destroy = sm_destroy;
	info.update = sm_update;
	info.load = sm_load;
	info.get_defaults = sm_get_defaults;
	info.get_properties = sm_get_properties;
	info.get_width = sm_get_width;
	info.get_height = sm_get_height;
	info.video_tick = sm_video_tick;
	info.video_render = sm_video_render;
	info.activate = sm_activate;
	info.deactivate = sm_deactivate;
	info.show = sm_show;
	info.hide = sm_hide;
	info.enum_active_sources = sm_enum_active;
	info.enum_all_sources = sm_enum_active;
	info.media_play_pause = sm_media_play_pause;
	info.media_restart = sm_media_restart;
	info.media_stop = sm_media_stop;
	info.media_get_duration = sm_media_get_duration;
	info.media_get_time = sm_media_get_time;
	info.media_set_time = sm_media_set_time;
	info.media_get_state = sm_media_get_state;

	obs_register_source(&info);
#endif
}

std::string sm_get_active_scene_name()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *scene_src = get_editable_scene_source();
	if (!scene_src)
		return {};
	const char *sn = obs_source_get_name(scene_src);
	std::string name = sn ? sn : "";
	obs_source_release(scene_src);
	return name;
#else
	return {};
#endif
}

std::vector<std::string> sm_list_scenes_with_stream_media()
{
	std::vector<std::string> out;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	for (const std::string &scene_name : sm_automation_list_obs_scenes()) {
		if (!sm_scene_list_stream_media_sources(scene_name).empty())
			out.push_back(scene_name);
	}
#endif
	return out;
}

std::vector<sm_scene_source_entry_t> sm_scene_list_stream_media_sources(const std::string &scene_name)
{
	std::vector<sm_scene_source_entry_t> out;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *scene_src = resolve_target_scene_source(scene_name);
	if (!scene_src)
		return out;
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	if (scene) {
		collect_sm_ctx_t ctx;
		obs_scene_enum_items(scene, enum_collect_stream_media_cb, &ctx);
		out = std::move(ctx.entries);
	}
	obs_source_release(scene_src);
#else
	(void)scene_name;
#endif
	return out;
}

sm_source_tally_info_t sm_query_source_tally(const std::string &source_uuid)
{
	sm_source_tally_info_t info;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (source_uuid.empty())
		return info;
	sm_instance_lease_t inst = acquire_instance_lease_by_uuid(source_uuid);
	if (!inst)
		return info;
	info.exists = true;
	info.in_program = inst->in_program();
	info.in_preview = inst->in_preview();
	const auto st = inst->ws_get_media_status().state;
	info.is_playing = (st == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
			   st == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
	info.source_name = inst->source_name();
	info.active_block_id = inst->active_block_id();
#else
	(void)source_uuid;
#endif
	return info;
}

std::string sm_create_named_source_in_scene(const std::string &scene_name, const std::string &source_name,
					    sm_source_role_t role)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *scene_src = resolve_target_scene_source(scene_name);
	if (!scene_src)
		return {};
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	if (!scene) {
		obs_source_release(scene_src);
		return {};
	}

	const std::string new_uuid = sm_generate_uuid();
	std::string final_name = source_name.empty() ? build_unique_scene_source_name(scene_name) : source_name;
	if (obs_source_t *existing = obs_get_source_by_name(final_name.c_str())) {
		obs_source_release(existing);
		for (int i = 2; i < 1000; ++i) {
			const std::string cand = final_name + " (" + std::to_string(i) + ")";
			obs_source_t *ex2 = obs_get_source_by_name(cand.c_str());
			if (!ex2) {
				final_name = cand;
				break;
			}
			obs_source_release(ex2);
		}
	}

	sm_source_settings_t init_settings;
	init_settings.instance_uuid = new_uuid;
	sm_source_apply_role_preset(&init_settings, role);

	obs_data_t *data = obs_data_create();
	sm_settings_apply_defaults(data);
	sm_settings_save_to_data(init_settings, data);

	obs_source_t *new_source = obs_source_create(SM_SOURCE_ID, final_name.c_str(), data, nullptr);
	obs_data_release(data);

	std::string created_uuid;
	if (new_source) {
		obs_scene_add(scene, new_source);
		obs_source_release(new_source);
		created_uuid = new_uuid;
		schedule_dock_refresh();
	}
	obs_source_release(scene_src);
	return created_uuid;
#else
	(void)scene_name;
	(void)source_name;
	(void)role;
	return {};
#endif
}

sm_scene_dock_snapshot_t sm_target_get_snapshot(const sm_dock_target_t &target)
{
	sm_scene_dock_snapshot_t snap;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#if defined(SM_HAS_FRONTEND)
	snap.studio_mode_active = obs_frontend_preview_program_mode_active();
#endif
	sm_instance_lease_t inst = find_or_create_target_instance(target, false, &snap.scene_name);
	if (!inst)
		return snap;

	snap.has_source = true;
	snap.in_program = inst->in_program();
	snap.in_preview = inst->in_preview();
	const sm_stream_media_state_t full = inst->ws_get_full_state();
	snap.source_uuid = full.instance_uuid;
	snap.source_name = full.source_name;
	snap.active_item_id = full.active_item_id;
	snap.sequential_playback = full.sequential_playback;
	snap.playlist_loop = full.playlist_loop;
	snap.audio_peak_level = inst->audio_peak_level();
	snap.audio_monitoring = inst->audio_monitoring();
	snap.source_muted = inst->is_muted();
	snap.media = full.media;
	snap.overlay = full.overlay;
	snap.playlist = full.playlist;
	inst->fill_dock_snapshot_extras(snap);
#else
	(void)target;
#endif
	return snap;
}

sm_playback_poll_t sm_target_get_playback_poll(const sm_dock_target_t &target)
{
	sm_playback_poll_t poll;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#if defined(SM_HAS_FRONTEND)
	poll.studio_mode_active = obs_frontend_preview_program_mode_active();
#endif
	sm_instance_lease_t inst = find_or_create_target_instance(target, false, &poll.scene_name);
	if (!inst)
		return poll;
	inst->fill_playback_poll(poll);
#else
	(void)target;
#endif
	return poll;
}

bool sm_target_ensure_source(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	if (inst)
		schedule_dock_refresh();
	return inst != nullptr;
#else
	(void)target;
	return false;
#endif
}

sm_add_videos_result_t sm_target_add_videos_ex(const sm_dock_target_t &target,
					       const std::vector<std::string> &file_paths, bool play_immediately)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->add_videos(file_paths, play_immediately) : sm_add_videos_result_t{};
#else
	(void)target;
	(void)file_paths;
	(void)play_immediately;
	return {};
#endif
}

sm_add_videos_result_t sm_target_add_videos_to_block(const sm_dock_target_t &target,
						     const std::vector<std::string> &file_paths, bool play_immediately,
						     bool allow_duplicates, const std::string &target_block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->add_videos(file_paths, play_immediately, allow_duplicates, target_block_id)
		    : sm_add_videos_result_t{};
#else
	(void)target;
	(void)file_paths;
	(void)play_immediately;
	(void)allow_duplicates;
	(void)target_block_id;
	return {};
#endif
}

bool sm_target_update_source_profile(const sm_dock_target_t &target, const sm_source_profile_t &profile)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->update_source_profile(profile) : false;
#else
	(void)target;
	(void)profile;
	return false;
#endif
}

bool sm_target_duplicate_item(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->duplicate_playlist_item(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_duplicate_block(const sm_dock_target_t &target, const std::string &block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->duplicate_block(block_id) : false;
#else
	(void)target;
	(void)block_id;
	return false;
#endif
}

bool sm_target_rename_item(const sm_dock_target_t &target, const std::string &item_id, const std::string &new_title)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->rename_playlist_item(item_id, new_title) : false;
#else
	(void)target;
	(void)item_id;
	(void)new_title;
	return false;
#endif
}

bool sm_target_play_block(const sm_dock_target_t &target, const std::string &block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->play_block(block_id) : false;
#else
	(void)target;
	(void)block_id;
	return false;
#endif
}

bool sm_target_play_block_to_program(const sm_dock_target_t &target, const std::string &block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::string resolved_scene;
	sm_instance_lease_t inst = find_or_create_target_instance(target, false, &resolved_scene);
	if (!inst || !inst->play_block(block_id))
		return false;
	transition_target_scene_to_program(resolved_scene.empty() ? target.scene_name : resolved_scene);
	schedule_dock_refresh();
	return true;
#else
	(void)target;
	(void)block_id;
	return false;
#endif
}

bool sm_target_insert_block_from_template(const sm_dock_target_t &target, const sm_block_template_t &tpl,
					  const std::string &override_title)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->insert_block_from_template(tpl, override_title) : false;
#else
	(void)target;
	(void)tpl;
	(void)override_title;
	return false;
#endif
}

bool sm_target_add_videos(const sm_dock_target_t &target, const std::vector<std::string> &file_paths,
			  bool play_immediately)
{
	return sm_target_add_videos_ex(target, file_paths, play_immediately).added_count > 0;
}

bool sm_target_upsert_item(const sm_dock_target_t &target, const sm_playlist_item_t &item, bool play_now)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->upsert_playlist_item(item, play_now) : false;
#else
	(void)target;
	(void)item;
	(void)play_now;
	return false;
#endif
}

bool sm_target_remove_item(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->remove_playlist_item(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_remove_items(const sm_dock_target_t &target, const std::vector<std::string> &item_ids)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->remove_playlist_items(item_ids) : false;
#else
	(void)target;
	(void)item_ids;
	return false;
#endif
}

bool sm_target_batch_update_items(const sm_dock_target_t &target, const std::vector<std::string> &item_ids,
				  const sm_batch_item_patch_t &patch)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->batch_update_playlist_items(item_ids, patch) : false;
#else
	(void)target;
	(void)item_ids;
	(void)patch;
	return false;
#endif
}

bool sm_target_set_item_played(const sm_dock_target_t &target, const std::string &item_id, bool played)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_item_played(item_id, played) : false;
#else
	(void)target;
	(void)item_id;
	(void)played;
	return false;
#endif
}

bool sm_target_reset_played_items(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->reset_played_items() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_reset_block_played_items(const sm_dock_target_t &target, const std::string &block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->reset_block_played_items(block_id) : false;
#else
	(void)target;
	(void)block_id;
	return false;
#endif
}

bool sm_target_set_queued_next_item(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_queued_next_item(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_insert_header_item(const sm_dock_target_t &target, const std::string &title, sm_item_color_t color,
				  int insert_index)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->insert_header_item(title, color, insert_index) : false;
#else
	(void)target;
	(void)title;
	(void)color;
	(void)insert_index;
	return false;
#endif
}

bool sm_target_toggle_header_collapsed(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->toggle_header_collapsed(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

int sm_target_relocate_items_batch(const sm_dock_target_t &target, const std::vector<sm_relocate_match_t> &matches)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->relocate_items_batch(matches) : 0;
#else
	(void)target;
	(void)matches;
	return 0;
#endif
}

bool sm_target_set_watch_folder(const sm_dock_target_t &target, bool enabled, const std::string &folder_path,
				bool include_images, bool auto_remove_missing)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->set_watch_folder(enabled, folder_path, include_images, auto_remove_missing) : false;
#else
	(void)target;
	(void)enabled;
	(void)folder_path;
	(void)include_images;
	(void)auto_remove_missing;
	return false;
#endif
}

bool sm_target_move_item(const sm_dock_target_t &target, const std::string &item_id, int direction)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->move_playlist_item(item_id, direction) : false;
#else
	(void)target;
	(void)item_id;
	(void)direction;
	return false;
#endif
}

bool sm_target_reorder_item(const sm_dock_target_t &target, const std::string &item_id, int target_index)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->reorder_playlist_item(item_id, target_index) : false;
#else
	(void)target;
	(void)item_id;
	(void)target_index;
	return false;
#endif
}

bool sm_target_move_items_to_block(const sm_dock_target_t &target, const std::vector<std::string> &item_ids,
				   const std::string &target_block_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->move_items_to_block(item_ids, target_block_id) : false;
#else
	(void)target;
	(void)item_ids;
	(void)target_block_id;
	return false;
#endif
}

bool sm_target_clear_playlist(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->clear_playlist() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_play_item(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->play_playlist_item_by_id(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_play_item_by_index(const sm_dock_target_t &target, int index)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->play_playlist_item_by_index(index) : false;
#else
	(void)target;
	(void)index;
	return false;
#endif
}

bool sm_target_play_item_to_program(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::string resolved_scene;
	sm_instance_lease_t inst = find_or_create_target_instance(target, false, &resolved_scene);
	if (!inst)
		return false;
	const bool ok = inst->play_playlist_item_by_id(item_id);
	if (ok)
		transition_target_scene_to_program(resolved_scene.empty() ? target.scene_name : resolved_scene);
	return ok;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_send_to_program(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::string resolved_scene;
	sm_instance_lease_t inst = find_or_create_target_instance(target, true, &resolved_scene);
	transition_target_scene_to_program(resolved_scene.empty() ? target.scene_name : resolved_scene);
	schedule_dock_refresh();
	return inst != nullptr;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_next_item(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_next_playlist_item() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_previous_item(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_previous_playlist_item() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_play_pause_toggle(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->play_pause_toggle() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_stop(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_stop() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_restart(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_restart() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_seek(const sm_dock_target_t &target, int64_t position_ms)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_seek(position_ms) : false;
#else
	(void)target;
	(void)position_ms;
	return false;
#endif
}

bool sm_target_set_volume(const sm_dock_target_t &target, double volume_percent)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_set_volume(volume_percent) : false;
#else
	(void)target;
	(void)volume_percent;
	return false;
#endif
}

bool sm_target_set_muted(const sm_dock_target_t &target, bool muted)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_muted(muted) : false;
#else
	(void)target;
	(void)muted;
	return false;
#endif
}

bool sm_target_set_audio_monitoring(const sm_dock_target_t &target, sm_audio_monitoring_t mode)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_audio_monitoring(mode) : false;
#else
	(void)target;
	(void)mode;
	return false;
#endif
}

bool sm_target_restore_playlist(const sm_dock_target_t &target, const std::vector<sm_playlist_item_t> &playlist,
				const std::string &queued_next_item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->restore_playlist_snapshot(playlist, queued_next_item_id) : false;
#else
	(void)target;
	(void)playlist;
	(void)queued_next_item_id;
	return false;
#endif
}

bool sm_target_set_overlay_visible(const sm_dock_target_t &target, bool visible)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_set_overlay_visible(visible) : false;
#else
	(void)target;
	(void)visible;
	return false;
#endif
}

bool sm_target_toggle_overlay_visible(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->toggle_overlay_visible() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_reload_overlay(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->ws_reload_overlay() : false;
#else
	(void)target;
	return false;
#endif
}

std::vector<sm_overlay_template_def_t> sm_get_all_overlay_templates()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	const std::string dir = resolve_templates_dir_utf8();
	auto builtins = sm_template_discover_builtins(dir);
	for (auto &b : builtins)
		sm_template_localize_builtin(&b);
	const auto cfg = sm_global_config_get();
	return sm_template_merge_registry(builtins, cfg.overlay_templates);
#else
	const auto cfg = sm_global_config_get();
	return cfg.overlay_templates;
#endif
}

std::string sm_get_builtin_templates_dir_utf8()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	return resolve_templates_dir_utf8();
#else
	return {};
#endif
}

std::string sm_get_user_templates_dir_utf8()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	char *dir = obs_module_config_path("templates");
	if (!dir)
		return {};
	os_mkdirs(dir);
	std::string out(dir);
	bfree(dir);
	return out;
#else
	return {};
#endif
}

int sm_reload_sources_using_template(const std::string &template_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (template_id.empty())
		return 0;
	std::vector<std::string> uuids;
	{
		std::lock_guard<std::mutex> lock(g_instance_map_mutex);
		uuids.reserve(g_instance_map.size());
		for (const auto &kv : g_instance_map)
			uuids.push_back(kv.first);
	}
	int reloaded = 0;
	for (const std::string &uuid : uuids) {
		if (sm_instance_lease_t inst = acquire_instance_lease_by_uuid(uuid)) {
			if (inst->reload_if_using_template(template_id))
				++reloaded;
		}
	}
	if (reloaded > 0)
		schedule_dock_refresh();
	return reloaded;
#else
	(void)template_id;
	return 0;
#endif
}

bool sm_target_set_source_overlay_template(const sm_dock_target_t &target, sm_overlay_mode_t mode,
					   const std::string &template_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_source_overlay_template(mode, template_id) : false;
#else
	(void)target;
	(void)mode;
	(void)template_id;
	return false;
#endif
}

bool sm_target_click_template_entry(const sm_dock_target_t &target, const std::string &item_id,
				    const std::string &slot_key, const std::string &entry_id, bool respect_links,
				    bool allow_toggle_off)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->click_template_entry(item_id, slot_key, entry_id, respect_links, allow_toggle_off) : false;
#else
	(void)target;
	(void)item_id;
	(void)slot_key;
	(void)entry_id;
	(void)respect_links;
	(void)allow_toggle_off;
	return false;
#endif
}

bool sm_target_set_template_links_enabled(const sm_dock_target_t &target, const std::string &item_id, bool enabled)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->set_template_links_enabled(item_id, enabled) : false;
#else
	(void)target;
	(void)item_id;
	(void)enabled;
	return false;
#endif
}

bool sm_target_clear_template_overlay(const sm_dock_target_t &target, const std::string &item_id,
				      const std::string &optional_slot_key)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->clear_template_overlay(item_id, optional_slot_key) : false;
#else
	(void)target;
	(void)item_id;
	(void)optional_slot_key;
	return false;
#endif
}

bool sm_target_show_template_overlay(const sm_dock_target_t &target, const std::string &item_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->show_template_overlay(item_id) : false;
#else
	(void)target;
	(void)item_id;
	return false;
#endif
}

bool sm_target_toggle_overlay_smart(const sm_dock_target_t &target)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->toggle_overlay_smart() : false;
#else
	(void)target;
	return false;
#endif
}

bool sm_target_play_item_at(const sm_dock_target_t &target, const std::string &item_id, int64_t start_ms,
			    bool to_program)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::string resolved_scene;
	sm_instance_lease_t inst = find_or_create_target_instance(target, false, &resolved_scene);
	if (!inst)
		return false;
	const bool ok = inst->play_playlist_item_by_id(item_id, false, start_ms);
	if (ok && to_program)
		transition_target_scene_to_program(resolved_scene.empty() ? target.scene_name : resolved_scene);
	return ok;
#else
	(void)target;
	(void)item_id;
	(void)start_ms;
	(void)to_program;
	return false;
#endif
}

bool sm_target_set_playlist_modes(const sm_dock_target_t &target, bool has_sequential, bool sequential, bool has_loop,
				  bool playlist_loop)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->ws_set_playlist_modes(has_sequential, sequential, has_loop, playlist_loop) : false;
#else
	(void)target;
	(void)has_sequential;
	(void)sequential;
	(void)has_loop;
	(void)playlist_loop;
	return false;
#endif
}

bool sm_target_set_stop_stream_on_playlist_end(const sm_dock_target_t &target, bool enabled)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->ws_set_stop_stream_on_playlist_end(enabled) : false;
#else
	(void)target;
	(void)enabled;
	return false;
#endif
}

bool sm_target_relocate_item_file(const sm_dock_target_t &target, const std::string &item_id,
				  const std::string &new_file_path)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->relocate_item_file(item_id, new_file_path) : false;
#else
	(void)target;
	(void)item_id;
	(void)new_file_path;
	return false;
#endif
}

bool sm_target_export_playlist(const sm_dock_target_t &target, const std::string &file_path)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->export_playlist(file_path) : false;
#else
	(void)target;
	(void)file_path;
	return false;
#endif
}

sm_portable_package_result_t sm_target_export_portable_package(const sm_dock_target_t &target,
							       const std::string &dest_dir_utf8)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, false);
	return inst ? inst->export_portable_package(dest_dir_utf8) : sm_portable_package_result_t{};
#else
	(void)target;
	(void)dest_dir_utf8;
	return {};
#endif
}

bool sm_target_import_playlist(const sm_dock_target_t &target, const std::string &file_path, bool append)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(target, true);
	return inst ? inst->import_playlist(file_path, append) : false;
#else
	(void)target;
	(void)file_path;
	(void)append;
	return false;
#endif
}

sm_scene_dock_snapshot_t sm_active_scene_get_snapshot()
{
	return sm_target_get_snapshot(sm_dock_target_t{});
}

sm_add_videos_result_t sm_active_scene_add_videos_ex(const std::vector<std::string> &file_paths, bool play_immediately)
{
	return sm_target_add_videos_ex(sm_dock_target_t{}, file_paths, play_immediately);
}

bool sm_active_scene_add_videos(const std::vector<std::string> &file_paths, bool play_immediately)
{
	return sm_target_add_videos(sm_dock_target_t{}, file_paths, play_immediately);
}

bool sm_active_scene_upsert_item(const sm_playlist_item_t &item, bool play_now)
{
	return sm_target_upsert_item(sm_dock_target_t{}, item, play_now);
}

bool sm_active_scene_remove_item(const std::string &item_id)
{
	return sm_target_remove_item(sm_dock_target_t{}, item_id);
}

bool sm_active_scene_move_item(const std::string &item_id, int direction)
{
	return sm_target_move_item(sm_dock_target_t{}, item_id, direction);
}

bool sm_active_scene_clear_playlist()
{
	return sm_target_clear_playlist(sm_dock_target_t{});
}

bool sm_active_scene_play_item(const std::string &item_id)
{
	return sm_target_play_item(sm_dock_target_t{}, item_id);
}

bool sm_active_scene_play_item_by_index(int index)
{
	return sm_target_play_item_by_index(sm_dock_target_t{}, index);
}

bool sm_active_scene_play_item_by_index_to_program(int index)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_instance_lease_t inst = find_or_create_target_instance(sm_dock_target_t{}, false);
	if (!inst)
		return false;
	const bool ok = inst->play_playlist_item_by_index(index);
	if (ok)
		transition_target_scene_to_program("");
	return ok;
#else
	(void)index;
	return false;
#endif
}

bool sm_active_scene_play_item_to_program(const std::string &item_id)
{
	return sm_target_play_item_to_program(sm_dock_target_t{}, item_id);
}

bool sm_active_scene_send_to_program()
{
	return sm_target_send_to_program(sm_dock_target_t{});
}

bool sm_active_scene_next_item()
{
	return sm_target_next_item(sm_dock_target_t{});
}

bool sm_active_scene_previous_item()
{
	return sm_target_previous_item(sm_dock_target_t{});
}

bool sm_active_scene_play_pause_toggle()
{
	return sm_target_play_pause_toggle(sm_dock_target_t{});
}

bool sm_active_scene_stop()
{
	return sm_target_stop(sm_dock_target_t{});
}

bool sm_active_scene_restart()
{
	return sm_target_restart(sm_dock_target_t{});
}

bool sm_active_scene_seek(int64_t position_ms)
{
	return sm_target_seek(sm_dock_target_t{}, position_ms);
}

bool sm_active_scene_set_volume(double volume_percent)
{
	return sm_target_set_volume(sm_dock_target_t{}, volume_percent);
}

bool sm_active_scene_set_audio_monitoring(sm_audio_monitoring_t mode)
{
	return sm_target_set_audio_monitoring(sm_dock_target_t{}, mode);
}

bool sm_active_scene_set_overlay_visible(bool visible)
{
	return sm_target_set_overlay_visible(sm_dock_target_t{}, visible);
}

bool sm_active_scene_toggle_overlay_visible()
{
	return sm_target_toggle_overlay_visible(sm_dock_target_t{});
}

bool sm_active_scene_reload_overlay()
{
	return sm_target_reload_overlay(sm_dock_target_t{});
}

bool sm_active_scene_set_playlist_modes(bool has_sequential, bool sequential, bool has_loop, bool playlist_loop)
{
	return sm_target_set_playlist_modes(sm_dock_target_t{}, has_sequential, sequential, has_loop, playlist_loop);
}

bool sm_active_scene_relocate_item_file(const std::string &item_id, const std::string &new_file_path)
{
	return sm_target_relocate_item_file(sm_dock_target_t{}, item_id, new_file_path);
}

bool sm_active_scene_export_playlist(const std::string &file_path)
{
	return sm_target_export_playlist(sm_dock_target_t{}, file_path);
}

bool sm_active_scene_import_playlist(const std::string &file_path, bool append)
{
	return sm_target_import_playlist(sm_dock_target_t{}, file_path, append);
}

bool sm_active_scene_toggle_gc_slot_by_index(int slot_index)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (slot_index < 0)
		return false;
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(sm_dock_target_t{});
	if (!snap.has_source)
		return false;
	const sm_template_data_t *td = &snap.base_browser.template_data;
	std::string target_item_id;
	if (!snap.active_item_id.empty()) {
		for (const auto &it : snap.playlist) {
			if (it.id == snap.active_item_id && sm_template_data_total_entries(it.overlay_template_data) > 0) {
				td = &it.overlay_template_data;
				target_item_id = it.id;
				break;
			}
		}
	}
	if (static_cast<size_t>(slot_index) >= td->slot_list.size())
		return false;
	const auto &slot = td->slot_list[static_cast<size_t>(slot_index)];
	if (slot.entries.empty())
		return false;
	const std::string entry_id = !slot.active_entry_id.empty() ? slot.active_entry_id : slot.entries.front().id;
	return sm_target_click_template_entry(sm_dock_target_t{}, target_item_id, slot.slot_key, entry_id, true, true);
#else
	(void)slot_index;
	return false;
#endif
}

bool sm_active_scene_clear_gc_overlay()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(sm_dock_target_t{});
	if (!snap.has_source)
		return false;
	return sm_target_clear_template_overlay(sm_dock_target_t{}, snap.active_item_id, "");
#else
	return false;
#endif
}

bool sm_active_scene_toggle_gc_links()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(sm_dock_target_t{});
	if (!snap.has_source)
		return false;
	std::string target_item_id;
	bool cur_links = snap.base_browser.template_data.links_enabled;
	if (!snap.active_item_id.empty()) {
		for (const auto &it : snap.playlist) {
			if (it.id == snap.active_item_id) {
				target_item_id = it.id;
				cur_links = it.overlay_template_data.links_enabled;
				break;
			}
		}
	}
	return sm_target_set_template_links_enabled(sm_dock_target_t{}, target_item_id, !cur_links);
#else
	return false;
#endif
}

} // namespace sm
