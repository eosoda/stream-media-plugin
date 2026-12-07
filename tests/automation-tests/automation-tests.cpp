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

	// Multistream output normalization, target policy inheritance & filtering (Aitum Multistream, Vertical, etc.)
	{
		std::string prov;
		SM_CHECK(sm_stream_normalize_display_name(SM_STREAM_TARGET_OBS_MAIN, &prov) == "OBS" && prov == "obs");
		SM_CHECK(sm_stream_normalize_display_name("aitum_multi_output_Instagram", &prov) == "Instagram" &&
			 prov == "aitum-multistream");
		SM_CHECK(sm_stream_normalize_display_name("aitum_vertical_TikTok", &prov) == "TikTok" &&
			 prov == "aitum-vertical");
		SM_CHECK(sm_stream_normalize_display_name("multi_rtmp_YouTube", &prov) == "YouTube" &&
			 prov == "multistream");
		SM_CHECK(sm_stream_normalize_display_name("CustomRTMP", &prov) == "CustomRTMP" &&
			 prov == "multistream");

		sm_stop_stream_target_t g_def;
		g_def.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY;
		sm_stop_stream_target_t inherit;
		inherit.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL;
		SM_CHECK(sm_stream_resolve_target_policy(inherit, g_def).scope ==
			 sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY);

		sm_stop_stream_target_t ovr;
		ovr.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS;
		ovr.targets = {"instagram"};
		const sm_stop_stream_target_t res_ovr = sm_stream_resolve_target_policy(ovr, g_def);
		SM_CHECK(res_ovr.scope == sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS &&
			 res_ovr.targets.size() == 1 && res_ovr.targets[0] == "instagram");

		sm_stop_stream_target_t double_inherit;
		SM_CHECK(sm_stream_resolve_target_policy(double_inherit, double_inherit).scope ==
			 sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE);

		// Scenario A: OBS default OFF, Aitum Instagram ON (real user case!), YouTube offline
		std::vector<sm_stream_output_info_t> outs;
		outs.push_back({SM_STREAM_TARGET_OBS_MAIN, "OBS Padrão", "obs", true, false, false});
		outs.push_back({"aitum_multi_output_Instagram", "Instagram", "aitum-multistream", false, true, false});
		outs.push_back({"aitum_multi_output_YouTube", "YouTube", "aitum-multistream", false, false, false});

		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.size() == 1 && m[0].display_name == "Instagram");
		}
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY;
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.empty());
		}
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY;
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.size() == 1 && m[0].display_name == "Instagram");
		}
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS;
			p.targets = {"instagram", "YouTube"};
			const auto active_only = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(active_only.size() == 1 && active_only[0].display_name == "Instagram");
			const auto incl_off = sm_stream_filter_matching_outputs(outs, p, false);
			SM_CHECK(incl_off.size() == 2);
		}

		// Scenario B: Both OBS Main ON + Aitum Instagram ON
		outs[0].is_active = true;
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS;
			p.targets = {SM_STREAM_TARGET_OBS_MAIN};
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.size() == 1 && m[0].is_obs_main);
		}
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY;
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.size() == 1 && m[0].display_name == "Instagram");
		}
		{
			sm_stop_stream_target_t p;
			p.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
			const auto m = sm_stream_filter_matching_outputs(outs, p, true);
			SM_CHECK(m.size() == 2);
		}
	}

	// Playlist end decision matrix & last playable item lookup
	{
		sm_playlist_item_t hdr = sm_playlist_make_header_item("Bloco 1");
		sm_playlist_item_t v1 = sm_playlist_make_item_from_path("C:\\media\\v1.mp4");
		sm_playlist_item_t v2 = sm_playlist_make_item_from_path("C:\\media\\v2.mp4");
		sm_playlist_item_t missing = sm_playlist_make_item_from_path("C:\\media\\missing.mp4");
		sm_playlist_item_t hdr2 = sm_playlist_make_header_item("Rodapé Vazio");
		std::vector<sm_playlist_item_t> pl = {hdr, v1, v2, missing, hdr2};
		auto valid_fn = [](const std::string &p) { return p.find("missing") == std::string::npos; };
		SM_CHECK(sm_playlist_find_last_playable_index(pl, valid_fn) == 2);
		SM_CHECK(sm_playlist_find_last_playable_index({hdr, hdr2}, valid_fn) == -1);

		sm_playlist_end_decision_input_t pin;
		pin.stop_stream_on_playlist_end = true;
		pin.is_last_playable_item = true;
		pin.has_next_item = false;
		pin.is_item_looping = false;
		pin.is_playlist_looping = false;
		pin.is_streaming_active = true;
		pin.already_triggered_stop_stream = false;
		SM_CHECK(sm_automation_decide_playlist_end_stop_stream(pin));

		auto p_off = pin;
		p_off.stop_stream_on_playlist_end = false;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_off));

		auto p_not_last = pin;
		p_not_last.is_last_playable_item = false;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_not_last));

		auto p_has_next = pin;
		p_has_next.has_next_item = true;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_has_next));

		auto p_loop_list = pin;
		p_loop_list.is_playlist_looping = true;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_loop_list));

		auto p_loop_item = pin;
		p_loop_item.is_item_looping = true;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_loop_item));

		auto p_no_stream = pin;
		p_no_stream.is_streaming_active = false;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_no_stream));

		auto p_dup = pin;
		p_dup.already_triggered_stop_stream = true;
		SM_CHECK(!sm_automation_decide_playlist_end_stop_stream(p_dup));
	}

	// JSON round-trip for Global default & Playlist item Stop Stream target policies
	{
		sm_global_config_t cfg;
		cfg.stop_stream_default_target.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS;
		cfg.stop_stream_default_target.targets = {SM_STREAM_TARGET_OBS_MAIN, "Instagram"};
		const std::string gjson = sm_global_config_serialize_json(cfg);
		sm_global_config_t parsed;
		SM_CHECK(sm_global_config_deserialize_json(gjson, &parsed));
		SM_CHECK(parsed.stop_stream_default_target.scope ==
			 sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS);
		SM_CHECK(parsed.stop_stream_default_target.targets.size() == 2);
		SM_CHECK(parsed.stop_stream_default_target.targets[0] == SM_STREAM_TARGET_OBS_MAIN);
		SM_CHECK(parsed.stop_stream_default_target.targets[1] == "Instagram");

		sm_playlist_item_t item = sm_playlist_make_item_from_path("C:\\media\\show.mp4");
		item.stop_stream_on_end = true;
		item.stop_stream_target.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY;
		item.stop_stream_target.targets = {"Instagram", "TikTok"};
		const std::string pjson = sm_playlist_serialize_json({item});
		std::vector<sm_playlist_item_t> parsed_pl;
		SM_CHECK(sm_playlist_deserialize_json(pjson, &parsed_pl));
		SM_CHECK(parsed_pl.size() == 1);
		SM_CHECK(parsed_pl[0].stop_stream_on_end);
		SM_CHECK(parsed_pl[0].stop_stream_target.scope ==
			 sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY);
		SM_CHECK(parsed_pl[0].stop_stream_target.targets.size() == 2);
		SM_CHECK(parsed_pl[0].stop_stream_target.targets[0] == "Instagram");
		SM_CHECK(parsed_pl[0].stop_stream_target.targets[1] == "TikTok");
	}

	// Regression checks for OBS startup/shutdown frontend guard & built-in main output name filter
	{
		SM_CHECK(!sm_automation_is_frontend_ready());
		SM_CHECK(sm_automation_list_stream_outputs(false).empty());
		sm_automation_set_frontend_ready(true);
		SM_CHECK(sm_automation_is_frontend_ready());
		sm_automation_set_frontend_ready(false);
		SM_CHECK(!sm_automation_is_frontend_ready());

		SM_CHECK(sm_stream_is_obs_builtin_main_output_name("simple_stream"));
		SM_CHECK(sm_stream_is_obs_builtin_main_output_name("adv_stream"));
		SM_CHECK(sm_stream_is_obs_builtin_main_output_name("ADV_STREAM"));
		SM_CHECK(sm_stream_is_obs_builtin_main_output_name("simple_stream_multitrack"));
		SM_CHECK(sm_stream_is_obs_builtin_main_output_name("adv_stream_multitrack"));
		SM_CHECK(!sm_stream_is_obs_builtin_main_output_name("aitum_multi_output_Instagram"));
		SM_CHECK(!sm_stream_is_obs_builtin_main_output_name("Instagram"));
	}

	std::cout << "[PASS] automation-tests\n";
	return 0;
}
