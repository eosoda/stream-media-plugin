/*
StreamMedia Engine - Stream Automation & Safety Unit Tests
*/

#include "automation/stream-automation.h"
#include "settings/settings.h"

#include <iostream>

using namespace sm;

#define SM_CHECK(expr)                                                                                               \
	do {                                                                                                         \
		if (!(expr)) {                                                                                       \
			std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";           \
			return 1;                                                                                    \
		}                                                                                                    \
	} while (false)

int main()
{
	// 1. Pure decision table verification for all 7 safety rules
	{
		sm_automation_eval_t base{};
		base.option_enabled = true;
		base.natural_end_reached = true;
		base.is_streaming_active = true;
		SM_CHECK(sm_automation_should_stop_stream(base));

		// Rule 1: Never stop when option disabled
		auto e = base;
		e.option_enabled = false;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 2: Never stop on pause
		e = base;
		e.is_paused = true;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 3: Never stop on manual stop
		e = base;
		e.was_manually_stopped = true;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 4: Never stop on restart
		e = base;
		e.is_restarting = true;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 5: Never stop during loop playback
		e = base;
		e.is_looping = true;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 6: Never execute more than once per playback
		e = base;
		e.already_triggered_for_playback = true;
		SM_CHECK(!sm_automation_should_stop_stream(e));

		// Rule 7: Never execute if stream is inactive
		e = base;
		e.is_streaming_active = false;
		SM_CHECK(!sm_automation_should_stop_stream(e));
	}

	// 2. Stateful automation integration
	bool streaming_active = true;
	int stop_stream_calls = 0;
	int trigger_notifications = 0;

	sm_stream_automation_t automation;
	automation.set_stream_hooks([&]() { return streaming_active; }, [&]() { ++stop_stream_calls; });
	automation.set_on_triggered_callback([&]() { ++trigger_notifications; });

	// Option disabled -> never triggers
	automation.set_stop_stream_on_video_end(false);
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 0);

	// Enabled + paused -> never triggers
	automation.set_stop_stream_on_video_end(true);
	automation.on_paused();
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 0);

	// Resumed + manual stop -> never triggers
	automation.on_resumed();
	automation.on_manual_stop();
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 0);

	// Restarting -> resets manual stop, but restarting flag blocks spurious end
	automation.on_restarting();
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 0);

	// Looping -> never triggers
	automation.on_resumed();
	automation.set_looping(true);
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 0);

	// Natural end with option enabled, active stream, not looping, not paused/stopped -> triggers ONCE
	automation.set_looping(false);
	SM_CHECK(automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 1);
	SM_CHECK(trigger_notifications == 1);
	SM_CHECK(automation.has_triggered_for_current_playback());

	// Duplicate end event for same playback must NOT trigger a second stop request
	SM_CHECK(!automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 1);

	// New playback resets latch cleanly
	automation.reset_for_new_playback();
	SM_CHECK(!automation.has_triggered_for_current_playback());
	SM_CHECK(automation.on_natural_video_end());
	SM_CHECK(stop_stream_calls == 2);

	// 3. End action priority matrix: Stop Stream > Switch Scene > Sequential Next
	{
		sm_end_decision_input_t in;
		in.natural_end_reached = true;
		in.stop_stream_on_end = true;
		in.is_streaming_active = true;
		in.target_scene_on_end = "Cena Outro";
		in.sequential_playback = true;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_STOP_STREAM);

		in.is_streaming_active = false;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_SWITCH_SCENE);

		in.target_scene_on_end.clear();
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_NEXT_PLAYLIST_ITEM);

		// Play Next manual override triggers even when sequential_playback is OFF
		in.sequential_playback = false;
		in.has_queued_next_item = false;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_NONE);

		in.has_queued_next_item = true;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_NEXT_PLAYLIST_ITEM);

		// Priority: Switch Scene still beats Queued Next
		in.target_scene_on_end = SM_TARGET_SCENE_PREVIOUS;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_SWITCH_SCENE);

		// Priority: Stop Stream still beats Switch Scene and Queued Next
		in.is_streaming_active = true;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_STOP_STREAM);

		in.is_item_looping = true;
		SM_CHECK(sm_automation_decide_end_action(in) == sm_end_action_t::SM_END_ACTION_NONE);
	}

	// 4. Cue Point threshold checks
	{
		SM_CHECK(!sm_automation_should_fire_cue(18000, 20000, 0, false));
		SM_CHECK(!sm_automation_should_fire_cue(18000, 0, 5000, false));
		SM_CHECK(!sm_automation_should_fire_cue(14000, 20000, 5000, false));
		SM_CHECK(sm_automation_should_fire_cue(15000, 20000, 5000, false));
		SM_CHECK(!sm_automation_should_fire_cue(15000, 20000, 5000, true));
	}

	// 5. Previous Program scene tracking & SM_TARGET_SCENE_PREVIOUS resolution
	{
		sm_automation_reset_scene_history_for_test();
		SM_CHECK(sm_automation_previous_program_scene().empty());
		SM_CHECK(sm_automation_resolve_target_scene(SM_TARGET_SCENE_PREVIOUS).empty());

		sm_automation_record_program_scene("Estudio Principal");
		SM_CHECK(sm_automation_current_program_scene() == "Estudio Principal");
		SM_CHECK(sm_automation_previous_program_scene().empty());
		SM_CHECK(sm_automation_resolve_target_scene(SM_TARGET_SCENE_PREVIOUS).empty());

		// Repeating same scene must not overwrite previous
		sm_automation_record_program_scene("Estudio Principal");
		SM_CHECK(sm_automation_previous_program_scene().empty());

		sm_automation_record_program_scene("Materias");
		SM_CHECK(sm_automation_current_program_scene() == "Materias");
		SM_CHECK(sm_automation_previous_program_scene() == "Estudio Principal");
		SM_CHECK(sm_automation_resolve_target_scene(SM_TARGET_SCENE_PREVIOUS) == "Estudio Principal");
		SM_CHECK(sm_automation_resolve_target_scene("Cena Fixa") == "Cena Fixa");

		sm_automation_record_program_scene("Encerramento");
		SM_CHECK(sm_automation_previous_program_scene() == "Materias");
		SM_CHECK(sm_automation_resolve_target_scene(SM_TARGET_SCENE_PREVIOUS) == "Materias");
	}

	// 7. v1.4.0: Executable Block ranges, isolation barrier & all 7 block end actions + anti-loop guard
	{
		sm_playlist_item_t b1 = sm_playlist_make_header_item("INTERVALO 1", sm_item_color_t::SM_COLOR_BLUE);
		sm_playlist_item_t v1 = sm_playlist_make_item_from_path("C:/breaks/open.mp4");
		sm_playlist_item_t v2 = sm_playlist_make_item_from_path("C:/breaks/vt1.mp4");
		sm_playlist_item_t b2 = sm_playlist_make_header_item("INTERVALO 2", sm_item_color_t::SM_COLOR_RED);
		sm_playlist_item_t v3 = sm_playlist_make_item_from_path("C:/breaks/vt2.mp4");
		std::vector<sm_playlist_item_t> list = {b1, v1, v2, b2, v3};

		// Block range resolution
		const sm_block_range_t r1 = sm_playlist_find_block_range(list, 1);
		SM_CHECK(r1.header_index == 0 && r1.start_index == 1 && r1.end_index == 3);
		const sm_block_range_t r2 = sm_playlist_find_block_range(list, 4);
		SM_CHECK(r2.header_index == 3 && r2.start_index == 4 && r2.end_index == 5);

		// Isolation barrier: Intervalo 1 ends at v2 (index 2) and NEVER bleeds into Intervalo 2 (index 4)
		SM_CHECK(sm_playlist_find_next_in_block(list, 1, true, true, false, nullptr) == 2);
		SM_CHECK(sm_playlist_find_next_in_block(list, 2, true, true, false, nullptr) == -1);
		SM_CHECK(sm_playlist_find_first_playable_in_block(list, 0, nullptr) == 1);
		SM_CHECK(sm_playlist_find_first_playable_in_block(list, 3, nullptr) == 4);

		// Decision helper tests for all 7 sm_block_end_action_t values
		sm_block_end_decision_input_t in;
		in.is_streaming_active = true;

		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_STOP;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);

		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK);

		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM);

		// PLAY_FIRST_ONCE triggers once, then anti-loop guard forces STOP on second end
		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE;
		in.replaying_opener_once = false;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE);
		in.replaying_opener_once = true;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);
		in.replaying_opener_once = false;

		// SWITCH_SCENE requires non-empty scene
		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE;
		in.target_scene = "";
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);
		in.target_scene = "Estudio";
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE);

		// PLAY_TARGET requires non-empty target id
		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET;
		in.target_id = "";
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);
		in.target_id = b2.id;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET);

		// STOP_STREAM enforces is_streaming_active & !already_triggered_stop_stream
		in.configured_action = sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM;
		in.is_streaming_active = false;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);
		in.is_streaming_active = true;
		in.already_triggered_stop_stream = false;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM);
		in.already_triggered_stop_stream = true;
		SM_CHECK(sm_automation_decide_block_end(in) == sm_block_end_action_t::SM_BLOCK_END_STOP);
	}

	// Block-level SM_BLOCK_END_STOP_STREAM: force_option_enabled=true stops stream even when individual item flag is false,
	// while still enforcing all safety rules (streaming active, not paused, not looping, at most once per playback).
	{
		sm_stream_automation_t block_auto;
		bool streaming = true;
		int stop_count = 0;
		block_auto.set_stream_hooks([&]() { return streaming; }, [&]() { ++stop_count; });
		block_auto.set_stop_stream_on_video_end(false); // individual item flag off
		block_auto.reset_for_new_playback();

		// Default call with option disabled must NOT stop
		SM_CHECK(!block_auto.on_natural_video_end(false));
		SM_CHECK(stop_count == 0);

		// Block-level force_option_enabled=true stops once while streaming
		SM_CHECK(block_auto.on_natural_video_end(true));
		SM_CHECK(stop_count == 1);

		// Second call for same playback must NOT stop again
		SM_CHECK(!block_auto.on_natural_video_end(true));
		SM_CHECK(stop_count == 1);

		// Reset playback, but pause -> must NOT stop even with force_option_enabled=true
		block_auto.reset_for_new_playback();
		block_auto.on_paused();
		SM_CHECK(!block_auto.on_natural_video_end(true));
		SM_CHECK(stop_count == 1);
	}

	std::cout << "[PASS] automation-tests\n";
	return 0;
}
