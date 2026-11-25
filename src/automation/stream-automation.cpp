/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "automation/stream-automation.h"
#include "settings/settings.h"

#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
#include <obs-frontend-api.h>
#include <obs-module.h>
#endif

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QApplication>
#include <QMetaObject>
#include <QThread>
#endif

namespace sm {

namespace {

bool default_is_streaming_active()
{
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	return obs_frontend_streaming_active();
#else
	return false;
#endif
}

void default_stop_streaming_only()
{
#if defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
#if defined(SM_HAS_QT)
	if (QApplication::instance()) {
		QMetaObject::invokeMethod(
			QApplication::instance(),
			[]() {
				if (obs_frontend_streaming_active())
					obs_frontend_streaming_stop();
			},
			Qt::QueuedConnection);
		return;
	}
#endif
	if (obs_frontend_streaming_active())
		obs_frontend_streaming_stop();
#endif
}

std::mutex g_scene_history_mutex;
std::string g_current_program_scene;
std::string g_previous_program_scene;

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

bool sm_stream_automation_t::on_natural_video_end(bool force_option_enabled)
{
	std::function<void()> stop_fn;
	std::function<void()> on_trig;
	bool should_stop = false;

	{
		std::lock_guard<std::mutex> lock(mutex_);
		const bool streaming_now = is_streaming_fn_ ? is_streaming_fn_() : default_is_streaming_active();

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

	if (stop_fn) {
		stop_fn();
	} else {
		default_stop_streaming_only();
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
