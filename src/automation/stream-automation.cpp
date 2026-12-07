/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "automation/stream-automation.h"
#include "settings/settings.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <unordered_set>

#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.h>
#include <util/platform.h>
#endif

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QApplication>
#include <QMetaObject>
#include <QThread>
#endif

namespace sm {

namespace {

std::string to_lower_trim_ascii(std::string s)
{
	auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
	while (!s.empty() && is_ws(static_cast<unsigned char>(s.front())))
		s.erase(s.begin());
	while (!s.empty() && is_ws(static_cast<unsigned char>(s.back())))
		s.pop_back();
	std::transform(s.begin(), s.end(), s.begin(),
		       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

bool iequals_trimmed(const std::string &a, const std::string &b)
{
	return to_lower_trim_ascii(a) == to_lower_trim_ascii(b);
}

#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
std::string join_names(const std::vector<std::string> &names)
{
	std::string out;
	for (size_t i = 0; i < names.size(); ++i) {
		if (i > 0)
			out += ", ";
		out += names[i];
	}
	return out;
}
#endif

std::mutex g_stream_stopped_cb_mutex;
std::function<void(const std::vector<std::string> &, const std::string &)> g_stream_stopped_cb;
std::atomic<bool> g_frontend_ready{false};

bool default_is_streaming_active(const sm_stop_stream_target_t &override_policy)
{
	return sm_automation_has_matching_active_stream(override_policy);
}

std::vector<std::string> default_stop_streaming_targets(const sm_stop_stream_target_t &override_policy)
{
	return sm_automation_stop_matching_streams(override_policy);
}

std::mutex g_scene_history_mutex;
std::string g_current_program_scene;
std::string g_previous_program_scene;

#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
void collect_aitum_profile_outputs(obs_data_t *container, std::vector<std::string> *out_names)
{
	if (!container || !out_names)
		return;
	obs_data_array_t *arr = obs_data_get_array(container, "outputs");
	if (!arr)
		return;
	const size_t count = obs_data_array_count(arr);
	for (size_t i = 0; i < count; ++i) {
		obs_data_t *entry = obs_data_array_item(arr, i);
		if (!entry)
			continue;
		const char *nm = obs_data_get_string(entry, "name");
		if (nm && nm[0] != '\0')
			out_names->emplace_back(nm);
		obs_data_release(entry);
	}
	obs_data_array_release(arr);
}

std::vector<std::string> discover_aitum_configured_output_names()
{
	std::vector<std::string> names;
	char *mod_cfg = obs_module_config_path("");
	if (!mod_cfg)
		return names;
	std::filesystem::path cfg_dir = sm_path_from_utf8(mod_cfg);
	bfree(mod_cfg);

	if (cfg_dir.filename().empty() && cfg_dir.has_parent_path())
		cfg_dir = cfg_dir.parent_path();
	const std::filesystem::path aitum_cfg = cfg_dir.parent_path() / "aitum-multistream" / "config.json";
	std::error_code ec;
	if (!std::filesystem::exists(aitum_cfg, ec))
		return names;

	obs_data_t *cfg = obs_data_create_from_json_file(sm_path_to_utf8(aitum_cfg).c_str());
	if (!cfg)
		return names;

	std::string cur_profile;
	if (sm_automation_is_frontend_ready()) {
		if (char *cur_profile_c = obs_frontend_get_current_profile()) {
			cur_profile = cur_profile_c;
			bfree(cur_profile_c);
		}
	}

	bool matched_profile = false;
	obs_data_array_t *profiles = obs_data_get_array(cfg, "profiles");
	if (profiles) {
		const size_t pcount = obs_data_array_count(profiles);
		for (size_t i = 0; i < pcount; ++i) {
			obs_data_t *prof = obs_data_array_item(profiles, i);
			if (!prof)
				continue;
			const char *pname = obs_data_get_string(prof, "name");
			if (!cur_profile.empty() && pname && cur_profile == pname) {
				collect_aitum_profile_outputs(prof, &names);
				matched_profile = true;
			}
			obs_data_release(prof);
		}
		if (!matched_profile) {
			for (size_t i = 0; i < pcount; ++i) {
				obs_data_t *prof = obs_data_array_item(profiles, i);
				if (!prof)
					continue;
				collect_aitum_profile_outputs(prof, &names);
				obs_data_release(prof);
			}
		}
		obs_data_array_release(profiles);
	}
	collect_aitum_profile_outputs(cfg, &names);
	obs_data_release(cfg);
	return names;
}
#endif

} // namespace

bool sm_automation_should_stop_stream(const sm_automation_eval_t &eval)
{
	if (!eval.option_enabled)
		return false;
	if (!eval.natural_end_reached)
		return false;
	if (eval.is_paused)
		return false;
	if (eval.was_manually_stopped)
		return false;
	if (eval.is_restarting)
		return false;
	if (eval.is_looping)
		return false;
	if (eval.already_triggered_for_playback)
		return false;
	if (!eval.is_streaming_active)
		return false;
	return true;
}

sm_end_action_t sm_automation_decide_end_action(const sm_end_decision_input_t &in)
{
	if (!in.natural_end_reached || in.is_paused || in.was_manually_stopped || in.is_restarting ||
	    in.is_item_looping) {
		return sm_end_action_t::SM_END_ACTION_NONE;
	}

	sm_automation_eval_t stop_eval;
	stop_eval.option_enabled = in.stop_stream_on_end;
	stop_eval.natural_end_reached = true;
	stop_eval.is_paused = in.is_paused;
	stop_eval.was_manually_stopped = in.was_manually_stopped;
	stop_eval.is_restarting = in.is_restarting;
	stop_eval.is_looping = in.is_item_looping;
	stop_eval.already_triggered_for_playback = in.already_triggered_for_playback;
	stop_eval.is_streaming_active = in.is_streaming_active;

	if (sm_automation_should_stop_stream(stop_eval))
		return sm_end_action_t::SM_END_ACTION_STOP_STREAM;

	if (!in.target_scene_on_end.empty())
		return sm_end_action_t::SM_END_ACTION_SWITCH_SCENE;

	if (in.has_queued_next_item || in.sequential_playback)
		return sm_end_action_t::SM_END_ACTION_NEXT_PLAYLIST_ITEM;

	return sm_end_action_t::SM_END_ACTION_NONE;
}

sm_block_end_action_t sm_automation_decide_block_end(const sm_block_end_decision_input_t &in)
{
	if (in.replaying_opener_once)
		return sm_block_end_action_t::SM_BLOCK_END_STOP;

	switch (in.configured_action) {
	case sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM: {
		sm_automation_eval_t stop_eval;
		stop_eval.option_enabled = true;
		stop_eval.natural_end_reached = true;
		stop_eval.already_triggered_for_playback = in.already_triggered_stop_stream;
		stop_eval.is_streaming_active = in.is_streaming_active;
		return sm_automation_should_stop_stream(stop_eval) ? sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM
								   : sm_block_end_action_t::SM_BLOCK_END_STOP;
	}
	case sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE:
		return in.target_scene.empty() ? sm_block_end_action_t::SM_BLOCK_END_STOP
					       : sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE;
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET:
		return in.target_id.empty() ? sm_block_end_action_t::SM_BLOCK_END_STOP
					    : sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET;
	case sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK:
	case sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM:
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE:
	case sm_block_end_action_t::SM_BLOCK_END_STOP:
	default:
		return in.configured_action;
	}
}

std::string sm_stream_normalize_display_name(const std::string &raw_name, std::string *out_provider)
{
	auto set_prov = [&](const char *p) {
		if (out_provider)
			*out_provider = p;
	};
	if (raw_name == SM_STREAM_TARGET_OBS_MAIN) {
		set_prov("obs");
		return "OBS";
	}
	struct prefix_map_t {
		const char *prefix;
		const char *provider;
	};
	static constexpr prefix_map_t kPrefixes[] = {
		{"aitum_multi_output_", "aitum-multistream"},
		{"aitum_vertical_", "aitum-vertical"},
		{"multi_rtmp_", "multistream"},
		{"rtmp_multi_", "multistream"},
	};
	for (const auto &entry : kPrefixes) {
		const size_t len = std::strlen(entry.prefix);
		if (raw_name.size() > len && raw_name.compare(0, len, entry.prefix) == 0) {
			set_prov(entry.provider);
			return raw_name.substr(len);
		}
	}
	set_prov("multistream");
	return raw_name;
}

sm_stop_stream_target_t sm_stream_resolve_target_policy(const sm_stop_stream_target_t &override_policy,
							const sm_stop_stream_target_t &global_default)
{
	if (override_policy.scope != sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL)
		return override_policy;
	if (global_default.scope != sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL)
		return global_default;
	sm_stop_stream_target_t fallback;
	fallback.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
	return fallback;
}

std::vector<sm_stream_output_info_t> sm_stream_filter_matching_outputs(const std::vector<sm_stream_output_info_t> &outputs,
								       const sm_stop_stream_target_t &resolved_policy,
								       bool active_only)
{
	std::vector<sm_stream_output_info_t> matched;
	for (const auto &o : outputs) {
		if (active_only && !(o.is_active || o.is_reconnecting))
			continue;
		bool ok = false;
		switch (resolved_policy.scope) {
		case sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY:
			ok = o.is_obs_main;
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY:
			ok = !o.is_obs_main;
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS:
			for (const auto &t : resolved_policy.targets) {
				if (to_lower_trim_ascii(t).empty())
					continue;
				if (o.is_obs_main && iequals_trimmed(t, SM_STREAM_TARGET_OBS_MAIN)) {
					ok = true;
					break;
				}
				if (iequals_trimmed(t, o.raw_name) || iequals_trimmed(t, o.display_name)) {
					ok = true;
					break;
				}
			}
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL:
		case sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE:
		default:
			ok = true;
			break;
		}
		if (ok)
			matched.push_back(o);
	}
	return matched;
}

bool sm_automation_decide_playlist_end_stop_stream(const sm_playlist_end_decision_input_t &in)
{
	if (!in.stop_stream_on_playlist_end)
		return false;
	if (!in.is_last_playable_item)
		return false;
	if (in.has_next_item)
		return false;
	if (in.is_item_looping || in.is_playlist_looping)
		return false;
	if (!in.is_streaming_active)
		return false;
	if (in.already_triggered_stop_stream)
		return false;
	return true;
}

void sm_automation_set_frontend_ready(bool ready)
{
	g_frontend_ready.store(ready, std::memory_order_release);
}

bool sm_automation_is_frontend_ready()
{
	return g_frontend_ready.load(std::memory_order_acquire);
}

bool sm_stream_is_obs_builtin_main_output_name(const std::string &raw_name)
{
	const std::string low = to_lower_trim_ascii(raw_name);
	static constexpr const char *kObsMainNames[] = {
		"simple_stream",
		"adv_stream",
		"simple_stream_multitrack",
		"adv_stream_multitrack",
		"multitrack_video_stream",
		"default_service",
	};
	for (const char *n : kObsMainNames) {
		if (low == n)
			return true;
	}
	return false;
}

std::vector<sm_stream_output_info_t> sm_automation_list_stream_outputs(bool include_configured_offline)
{
	std::vector<sm_stream_output_info_t> out;
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	const bool frontend_ready = sm_automation_is_frontend_ready();
	const bool main_streaming_active = frontend_ready && obs_frontend_streaming_active();
	obs_output_t *main_out = main_streaming_active ? obs_frontend_get_streaming_output() : nullptr;
	{
		sm_stream_output_info_t main_info;
		main_info.raw_name = SM_STREAM_TARGET_OBS_MAIN;
		const char *loc = obs_module_text("StopStreamObsMainName");
		main_info.display_name = (loc && loc[0] != '\0') ? std::string(loc) : std::string("OBS");
		main_info.provider = "obs";
		main_info.is_obs_main = true;
		main_info.is_active = main_streaming_active;
		if (main_out)
			main_info.is_reconnecting = obs_output_reconnecting(main_out);
		out.push_back(std::move(main_info));
	}

	if (!frontend_ready) {
		if (main_out)
			obs_output_release(main_out);
		return out;
	}

	struct enum_ctx_t {
		obs_output_t *main_out;
		std::vector<sm_stream_output_info_t> *out;
	} ctx{main_out, &out};

	obs_enum_outputs(
		[](void *param, obs_output_t *o) -> bool {
			auto *c = static_cast<enum_ctx_t *>(param);
			if (!o || o == c->main_out)
				return true;
			if ((obs_output_get_flags(o) & OBS_OUTPUT_SERVICE) == 0)
				return true;
			const char *nm = obs_output_get_name(o);
			if (!nm || nm[0] == '\0' || sm_stream_is_obs_builtin_main_output_name(nm))
				return true;
			sm_stream_output_info_t info;
			info.raw_name = nm;
			info.display_name = sm_stream_normalize_display_name(info.raw_name, &info.provider);
			info.is_obs_main = false;
			info.is_active = obs_output_active(o);
			info.is_reconnecting = obs_output_reconnecting(o);
			c->out->push_back(std::move(info));
			return true;
		},
		&ctx);

	if (main_out)
		obs_output_release(main_out);

	if (include_configured_offline) {
		std::unordered_set<std::string> seen;
		for (const auto &info : out) {
			seen.insert(to_lower_trim_ascii(info.raw_name));
			seen.insert(to_lower_trim_ascii(info.display_name));
		}
		for (const std::string &nm : discover_aitum_configured_output_names()) {
			const std::string key = to_lower_trim_ascii(nm);
			const std::string prefixed = "aitum_multi_output_" + nm;
			if (key.empty() || seen.count(key) || seen.count(to_lower_trim_ascii(prefixed)))
				continue;
			seen.insert(key);
			sm_stream_output_info_t off;
			off.raw_name = prefixed;
			off.display_name = nm;
			off.provider = "aitum-multistream";
			off.is_obs_main = false;
			off.is_active = false;
			off.is_reconnecting = false;
			out.push_back(std::move(off));
		}
	}
#else
	(void)include_configured_offline;
#endif
	return out;
}

bool sm_automation_has_matching_active_stream(const sm_stop_stream_target_t &override_policy)
{
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	const sm_stop_stream_target_t resolved =
		sm_stream_resolve_target_policy(override_policy, sm_global_config_get().stop_stream_default_target);
	const auto outputs = sm_automation_list_stream_outputs(false);
	return !sm_stream_filter_matching_outputs(outputs, resolved, true).empty();
#else
	(void)override_policy;
	return false;
#endif
}

std::vector<std::string> sm_automation_stop_matching_streams(const sm_stop_stream_target_t &override_policy)
{
	std::vector<std::string> stopped_names;
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	if (!sm_automation_is_frontend_ready())
		return stopped_names;
	const sm_stop_stream_target_t resolved =
		sm_stream_resolve_target_policy(override_policy, sm_global_config_get().stop_stream_default_target);
	const auto outputs = sm_automation_list_stream_outputs(false);
	const auto matched = sm_stream_filter_matching_outputs(outputs, resolved, true);
	if (matched.empty())
		return stopped_names;

	bool stop_obs_main = false;
	std::unordered_set<std::string> extra_raw_names;
	for (const auto &m : matched) {
		if (m.is_obs_main)
			stop_obs_main = true;
		else
			extra_raw_names.insert(m.raw_name);
		stopped_names.push_back(m.display_name);
	}

	if (stop_obs_main) {
#if defined(SM_HAS_QT)
		if (QApplication::instance()) {
			QMetaObject::invokeMethod(
				QApplication::instance(),
				[]() {
					if (obs_frontend_streaming_active())
						obs_frontend_streaming_stop();
				},
				Qt::QueuedConnection);
		} else if (obs_frontend_streaming_active()) {
			obs_frontend_streaming_stop();
		}
#else
		if (obs_frontend_streaming_active())
			obs_frontend_streaming_stop();
#endif
	}

	if (!extra_raw_names.empty()) {
		obs_output_t *main_out =
			obs_frontend_streaming_active() ? obs_frontend_get_streaming_output() : nullptr;
		std::vector<obs_output_t *> to_stop;
		struct collect_ctx_t {
			obs_output_t *main_out;
			const std::unordered_set<std::string> *targets;
			std::vector<obs_output_t *> *to_stop;
		} cctx{main_out, &extra_raw_names, &to_stop};

		obs_enum_outputs(
			[](void *param, obs_output_t *o) -> bool {
				auto *c = static_cast<collect_ctx_t *>(param);
				if (!o || o == c->main_out)
					return true;
				if ((obs_output_get_flags(o) & OBS_OUTPUT_SERVICE) == 0)
					return true;
				if (!(obs_output_active(o) || obs_output_reconnecting(o)))
					return true;
				const char *nm = obs_output_get_name(o);
				if (nm && !sm_stream_is_obs_builtin_main_output_name(nm) && c->targets->count(nm)) {
					if (obs_output_t *ref = obs_output_get_ref(o))
						c->to_stop->push_back(ref);
				}
				return true;
			},
			&cctx);

		if (main_out)
			obs_output_release(main_out);

		for (obs_output_t *ref : to_stop) {
			obs_queue_task(
				OBS_TASK_GRAPHICS,
				[](void *param) {
					auto *o = static_cast<obs_output_t *>(param);
					if (!o)
						return;
					if (obs_output_active(o) || obs_output_reconnecting(o))
						obs_output_stop(o);
					obs_output_release(o);
				},
				ref, false);
		}
	}

	if (!stopped_names.empty()) {
		blog(LOG_INFO, "[StreamMedia] Stop Stream automation stopped: %s",
		     join_names(stopped_names).c_str());
	}
#else
	(void)override_policy;
#endif
	return stopped_names;
}

void sm_automation_set_stream_stopped_callback(
	std::function<void(const std::vector<std::string> &stopped_names, const std::string &trigger_reason)> cb)
{
	std::lock_guard<std::mutex> lock(g_stream_stopped_cb_mutex);
	g_stream_stopped_cb = std::move(cb);
}

void sm_automation_notify_streams_stopped(const std::vector<std::string> &stopped_names,
					  const std::string &trigger_reason)
{
	if (stopped_names.empty())
		return;
	std::function<void(const std::vector<std::string> &, const std::string &)> cb;
	{
		std::lock_guard<std::mutex> lock(g_stream_stopped_cb_mutex);
		cb = g_stream_stopped_cb;
	}
	if (cb)
		cb(stopped_names, trigger_reason);
}

bool sm_automation_should_fire_cue(int64_t position_ms, int64_t effective_end_ms, int64_t cue_remaining_ms,
				   bool already_fired)
{
	if (already_fired || cue_remaining_ms <= 0 || effective_end_ms <= 0 || position_ms < 0)
		return false;
	const int64_t remaining = effective_end_ms - position_ms;
	return remaining >= 0 && remaining <= cue_remaining_ms;
}

std::vector<std::string> sm_automation_list_obs_scenes()
{
	std::vector<std::string> out;
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	char **names = obs_frontend_get_scene_names();
	if (!names)
		return out;
	for (int i = 0; names[i] != nullptr; ++i) {
		if (names[i][0] != '\0')
			out.emplace_back(names[i]);
	}
	bfree(names);
#endif
	return out;
}

void sm_automation_record_program_scene(const std::string &scene_name)
{
	if (scene_name.empty())
		return;
	std::lock_guard<std::mutex> lock(g_scene_history_mutex);
	if (g_current_program_scene.empty()) {
		g_current_program_scene = scene_name;
		return;
	}
	if (g_current_program_scene != scene_name) {
		g_previous_program_scene = g_current_program_scene;
		g_current_program_scene = scene_name;
	}
}

std::string sm_automation_previous_program_scene()
{
	std::lock_guard<std::mutex> lock(g_scene_history_mutex);
	return g_previous_program_scene;
}

std::string sm_automation_current_program_scene()
{
	std::lock_guard<std::mutex> lock(g_scene_history_mutex);
	return g_current_program_scene;
}

std::string sm_automation_resolve_target_scene(const std::string &configured_target)
{
	if (configured_target.empty())
		return {};
	if (configured_target == SM_TARGET_SCENE_PREVIOUS) {
		std::lock_guard<std::mutex> lock(g_scene_history_mutex);
		if (g_previous_program_scene.empty() || g_previous_program_scene == g_current_program_scene)
			return {};
		return g_previous_program_scene;
	}
	return configured_target;
}

void sm_automation_reset_scene_history_for_test()
{
	std::lock_guard<std::mutex> lock(g_scene_history_mutex);
	g_current_program_scene.clear();
	g_previous_program_scene.clear();
}

bool sm_automation_switch_to_scene(const std::string &scene_name)
{
	const std::string resolved_name = sm_automation_resolve_target_scene(scene_name);
	if (resolved_name.empty())
		return false;
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	auto do_switch = [resolved_name]() {
		obs_source_t *scene = obs_get_source_by_name(resolved_name.c_str());
		if (!scene)
			return false;
		obs_frontend_set_current_scene(scene);
		obs_source_release(scene);
		return true;
	};
#if defined(SM_HAS_QT)
	if (QApplication::instance() && QApplication::instance()->thread() != QThread::currentThread()) {
		QMetaObject::invokeMethod(
			QApplication::instance(), [resolved_name]() {
				obs_source_t *scene = obs_get_source_by_name(resolved_name.c_str());
				if (scene) {
					obs_frontend_set_current_scene(scene);
					obs_source_release(scene);
				}
			},
			Qt::QueuedConnection);
		return true;
	}
#endif
	return do_switch();
#else
	return false;
#endif
}

void sm_stream_automation_t::set_stop_stream_on_video_end(bool enabled)
{
	std::lock_guard<std::mutex> lock(mutex_);
	stop_stream_on_video_end_ = enabled;
}

bool sm_stream_automation_t::stop_stream_on_video_end() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stop_stream_on_video_end_;
}

void sm_stream_automation_t::set_safety_strict_mode(bool strict)
{
	std::lock_guard<std::mutex> lock(mutex_);
	safety_strict_mode_ = strict;
}

bool sm_stream_automation_t::safety_strict_mode() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return safety_strict_mode_;
}

void sm_stream_automation_t::set_looping(bool looping)
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_looping_ = looping;
}

void sm_stream_automation_t::reset_for_new_playback()
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_paused_ = false;
	was_manually_stopped_ = false;
	is_restarting_ = false;
	triggered_for_playback_ = false;
}

void sm_stream_automation_t::on_paused()
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_paused_ = true;
}

void sm_stream_automation_t::on_resumed()
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_paused_ = false;
	was_manually_stopped_ = false;
	is_restarting_ = false;
}

void sm_stream_automation_t::on_manual_stop()
{
	std::lock_guard<std::mutex> lock(mutex_);
	was_manually_stopped_ = true;
	is_paused_ = false;
}

void sm_stream_automation_t::on_restarting()
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_restarting_ = true;
	was_manually_stopped_ = false;
	is_paused_ = false;
	triggered_for_playback_ = false;
}

bool sm_stream_automation_t::on_natural_video_end(bool force_option_enabled,
						 const sm_stop_stream_target_t *target_override,
						 std::vector<std::string> *out_stopped_names)
{
	std::function<void()> stop_fn;
	std::function<void()> on_trig;
	bool should_stop = false;
	bool used_custom_hook = false;
	const sm_stop_stream_target_t effective_override =
		target_override ? *target_override : sm_stop_stream_target_t{};

	{
		std::lock_guard<std::mutex> lock(mutex_);
		used_custom_hook = static_cast<bool>(stop_stream_fn_);
		const bool streaming_now = is_streaming_fn_ ? is_streaming_fn_()
							    : default_is_streaming_active(effective_override);

		sm_automation_eval_t eval;
		eval.option_enabled = force_option_enabled || stop_stream_on_video_end_;
		eval.natural_end_reached = true;
		eval.is_paused = is_paused_;
		eval.was_manually_stopped = was_manually_stopped_;
		eval.is_restarting = is_restarting_;
		eval.is_looping = is_looping_;
		eval.already_triggered_for_playback = triggered_for_playback_;
		eval.is_streaming_active = streaming_now;

		should_stop = sm_automation_should_stop_stream(eval);
		if (should_stop) {
			triggered_for_playback_ = true;
			stop_fn = stop_stream_fn_;
			on_trig = on_triggered_cb_;
		}
	}

	if (!should_stop)
		return false;

	if (used_custom_hook && stop_fn) {
		stop_fn();
		if (out_stopped_names)
			out_stopped_names->clear();
	} else {
		const std::vector<std::string> stopped = default_stop_streaming_targets(effective_override);
		if (out_stopped_names)
			*out_stopped_names = stopped;
	}
	if (on_trig)
		on_trig();
	return true;
}

bool sm_stream_automation_t::has_triggered_for_current_playback() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return triggered_for_playback_;
}

void sm_stream_automation_t::set_stream_hooks(std::function<bool()> is_streaming_fn,
					      std::function<void()> stop_stream_fn)
{
	std::lock_guard<std::mutex> lock(mutex_);
	is_streaming_fn_ = std::move(is_streaming_fn);
	stop_stream_fn_ = std::move(stop_stream_fn);
}

void sm_stream_automation_t::set_on_triggered_callback(std::function<void()> on_triggered)
{
	std::lock_guard<std::mutex> lock(mutex_);
	on_triggered_cb_ = std::move(on_triggered);
}

} // namespace sm
