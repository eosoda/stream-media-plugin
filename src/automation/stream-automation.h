/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace sm {

enum class sm_end_action_t : int {
	SM_END_ACTION_NONE = 0,
	SM_END_ACTION_STOP_STREAM = 1,
	SM_END_ACTION_SWITCH_SCENE = 2,
	SM_END_ACTION_NEXT_PLAYLIST_ITEM = 3,
};

struct sm_end_decision_input_t {
	bool natural_end_reached = false;
	bool is_paused = false;
	bool was_manually_stopped = false;
	bool is_restarting = false;
	bool is_item_looping = false;
	bool stop_stream_on_end = false;
	bool already_triggered_for_playback = false;
	bool is_streaming_active = false;
	std::string target_scene_on_end;
	bool has_queued_next_item = false;
	bool sequential_playback = false;
};

struct sm_automation_eval_t {
	bool option_enabled = false;
	bool natural_end_reached = false;
	bool is_paused = false;
	bool was_manually_stopped = false;
	bool is_restarting = false;
	bool is_looping = false;
	bool already_triggered_for_playback = false;
	bool is_streaming_active = false;
};

// Pure safety decision function enforcing all 7 safety rules.
bool sm_automation_should_stop_stream(const sm_automation_eval_t &eval);

// Priority decision at natural video end: Stop Stream > Switch Scene > Next Sequential Item
sm_end_action_t sm_automation_decide_end_action(const sm_end_decision_input_t &in);

struct sm_block_end_decision_input_t {
	sm_block_end_action_t configured_action = sm_block_end_action_t::SM_BLOCK_END_STOP;
	bool replaying_opener_once = false;
	bool is_streaming_active = false;
	bool already_triggered_stop_stream = false;
	std::string target_scene;
	std::string target_id;
};

// Evaluates which block-end action should execute when reaching the end of an isolated block.
sm_block_end_action_t sm_automation_decide_block_end(const sm_block_end_decision_input_t &in);

// Pure Cue Point detector: triggers once when remaining_ms <= cue_remaining_ms
bool sm_automation_should_fire_cue(int64_t position_ms, int64_t effective_end_ms, int64_t cue_remaining_ms,
				   bool already_fired);

std::vector<std::string> sm_automation_list_obs_scenes();
bool sm_automation_switch_to_scene(const std::string &scene_name);
void sm_automation_record_program_scene(const std::string &scene_name);
std::string sm_automation_previous_program_scene();
std::string sm_automation_current_program_scene();
std::string sm_automation_resolve_target_scene(const std::string &configured_target);
void sm_automation_reset_scene_history_for_test();

class sm_stream_automation_t {
public:
	sm_stream_automation_t() = default;

	void set_stop_stream_on_video_end(bool enabled);
	bool stop_stream_on_video_end() const;

	void set_safety_strict_mode(bool strict);
	bool safety_strict_mode() const;

	void set_looping(bool looping);
	void reset_for_new_playback();

	void on_paused();
	void on_resumed();
	void on_manual_stop();
	void on_restarting();

	// Evaluates whether streaming should be stopped on natural end and invokes stop_fn at most once.
	// Never touches local recordings. Pass force_option_enabled = true for block-level SM_BLOCK_END_STOP_STREAM.
	bool on_natural_video_end(bool force_option_enabled = false);

	bool has_triggered_for_current_playback() const;

	// Hook overrides for testing or custom dispatch
	void set_stream_hooks(std::function<bool()> is_streaming_fn, std::function<void()> stop_stream_fn);
	void set_on_triggered_callback(std::function<void()> on_triggered);

private:
	mutable std::mutex mutex_;
	bool stop_stream_on_video_end_ = false;
	bool safety_strict_mode_ = true;
	bool is_looping_ = false;
	bool is_paused_ = false;
	bool was_manually_stopped_ = false;
	bool is_restarting_ = false;
	bool triggered_for_playback_ = false;

	std::function<bool()> is_streaming_fn_;
	std::function<void()> stop_stream_fn_;
	std::function<void()> on_triggered_cb_;
};

} // namespace sm
