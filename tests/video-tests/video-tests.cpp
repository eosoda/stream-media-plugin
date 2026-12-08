/*
StreamMedia Engine - Video Engine Unit Tests
*/

#include "media/media-probe-cache.h"
#include "video/video-engine.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace sm;

#define SM_CHECK(expr)                                                                                               \
	do {                                                                                                         \
		if (!(expr)) {                                                                                       \
			std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";           \
			return 1;                                                                                    \
		}                                                                                                    \
	} while (false)

namespace {

std::filesystem::path create_temp_video_file(const std::string &filename)
{
	const auto dir = std::filesystem::temp_directory_path() / "stream_media_test_video";
	std::filesystem::create_directories(dir);
	const auto file_path = dir / filename;
	std::ofstream out(file_path, std::ios::binary);
	out << "dummy-video-bytes";
	out.close();
	return file_path;
}

} // namespace

int main()
{
	// 1. Extension checks
	SM_CHECK(sm_video_is_supported_extension("clip.mp4"));
	SM_CHECK(sm_video_is_supported_extension("CLIP.MOV"));
	SM_CHECK(sm_video_is_supported_extension("C:\\media\\intro.mkv"));
	SM_CHECK(sm_video_is_supported_extension("/tmp/demo.avi"));
	SM_CHECK(sm_video_is_supported_extension("broadcast.mpeg"));
	SM_CHECK(sm_video_is_supported_extension("broadcast.mpg"));
	SM_CHECK(!sm_video_is_supported_extension("image.png"));
	SM_CHECK(!sm_video_is_supported_extension("overlay.html"));
	SM_CHECK(!sm_video_is_supported_extension("notes.txt"));
	SM_CHECK(!sm_video_is_supported_extension(""));

	// 2. Disk validation & error reporting
	{
		const auto bad_ext = sm_video_validate_file("photo.jpg", false);
		SM_CHECK(!bad_ext.valid);
		SM_CHECK(!bad_ext.error_message.empty());

		const auto missing = sm_video_validate_file("C:\\nonexistent_path_xyz\\missing.mp4", true);
		SM_CHECK(!missing.valid);
	}

	// 3. Playback controls, volume, loop, seek, and natural end
	const auto temp_file = create_temp_video_file("sample_intro.mp4");
	const std::string temp_path = temp_file.string();

	sm_video_engine_t engine;
	int state_events = 0;
	int natural_end_events = 0;
	int error_events = 0;

	engine.set_callbacks({
		[&](sm_playback_state_t, const sm_video_status_t &) { ++state_events; },
		[&](const sm_video_status_t &) { ++natural_end_events; },
		[&](const std::string &) { ++error_events; },
	});

	SM_CHECK(!engine.set_file("invalid.png"));
	SM_CHECK(error_events == 1);
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ERROR);

	SM_CHECK(engine.set_file(temp_path));
	engine.set_media_dimensions_for_test(1920, 1080, 60000);
	// Non-disruptive default: autoplay is false, so set_file stays STOPPED until play()
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
	SM_CHECK(engine.play());
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	SM_CHECK(engine.get_status().duration_ms == 60000);

	SM_CHECK(engine.pause());
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);

	SM_CHECK(engine.play());
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

	SM_CHECK(engine.seek(25000));
	SM_CHECK(engine.get_status().position_ms == 25000);
	SM_CHECK(engine.seek(999999));
	SM_CHECK(engine.get_status().position_ms == 60000);

	engine.set_volume(135.0);
	SM_CHECK(engine.get_status().volume_percent == 100.0);
	engine.set_volume(-10.0);
	SM_CHECK(engine.get_status().volume_percent == 0.0);
	engine.set_volume(75.0);
	SM_CHECK(engine.get_status().volume_percent == 75.0);

	// Looping prevents natural end trigger
	engine.set_loop(true);
	engine.simulate_natural_end_for_test();
	SM_CHECK(natural_end_events == 0);
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

	// Manual stop prevents natural end trigger
	engine.set_loop(false);
	SM_CHECK(engine.stop());
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
	engine.simulate_natural_end_for_test();
	SM_CHECK(natural_end_events == 0);

	// Restart clears manual stop and allows natural end
	SM_CHECK(engine.restart());
	SM_CHECK(engine.get_status().position_ms == 0);
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	engine.simulate_natural_end_for_test();
	SM_CHECK(natural_end_events == 1);
	SM_CHECK(engine.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ENDED);
	SM_CHECK(state_events > 0);

	std::error_code ec;
	std::filesystem::remove_all(temp_file.parent_path(), ec);

	// 4. Playlist serialization round-trip (Windows paths & per-item settings) + sequential/loop index math
	{
		sm_playlist_item_t a = sm_playlist_make_item_from_path("C:\\Videos\\Abertura \"Live\".mp4");
		a.volume_percent = 85.0;
		a.scale_mode = sm_scale_mode_t::SM_SCALE_COVER;
		a.end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
		a.stop_stream_on_end = false;
		a.use_custom_overlay = true;
		a.overlay_visible = true;
		a.overlay_url = "https://overlay.local/hud?id=1";
		a.trim_in_ms = 2500;
		a.trim_out_ms = 18500;
		a.crossfade_ms = sm_clamp_crossfade_ms(650);
		a.target_scene_on_end = "Cena Principal";
		a.cue_remaining_ms = 4000;
		a.cue_show_overlay = true;

		sm_playlist_item_t b = sm_playlist_make_item_from_path("D:\\Media\\Encerramento.mkv");
		b.volume_percent = 100.0;
		b.loop = true;
		b.scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
		b.end_behavior = sm_end_behavior_t::SM_END_CLEAR_SCREEN;
		b.stop_stream_on_end = true;

		const std::string json = sm_playlist_serialize_json({a, b});
		std::vector<sm_playlist_item_t> parsed;
		SM_CHECK(sm_playlist_deserialize_json(json, &parsed));
		SM_CHECK(parsed.size() == 2);
		SM_CHECK(parsed[0].id == a.id);
		SM_CHECK(parsed[0].file_path == a.file_path);
		SM_CHECK(parsed[0].scale_mode == sm_scale_mode_t::SM_SCALE_COVER);
		SM_CHECK(parsed[0].end_behavior == sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME);
		SM_CHECK(parsed[0].use_custom_overlay);
		SM_CHECK(parsed[0].overlay_url == "https://overlay.local/hud?id=1");
		SM_CHECK(parsed[0].trim_in_ms == 2500);
		SM_CHECK(parsed[0].trim_out_ms == 18500);
		SM_CHECK(parsed[0].crossfade_ms == 650);
		SM_CHECK(parsed[0].target_scene_on_end == "Cena Principal");
		SM_CHECK(parsed[0].cue_remaining_ms == 4000);
		SM_CHECK(parsed[0].cue_show_overlay);
		SM_CHECK(parsed[1].loop);
		SM_CHECK(parsed[1].end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN);
		SM_CHECK(parsed[1].stop_stream_on_end);

		// Export / Import JSON file round-trip
		const auto export_path = std::filesystem::temp_directory_path() / "sm_playlist_export_test.json";
		SM_CHECK(sm_playlist_export_to_file(export_path.string(), {a, b}));
		std::vector<sm_playlist_item_t> imported;
		SM_CHECK(sm_playlist_import_from_file(export_path.string(), &imported));
		SM_CHECK(imported.size() == 2);
		SM_CHECK(imported[0].trim_in_ms == 2500);
		SM_CHECK(imported[0].crossfade_ms == 650);
		SM_CHECK(imported[0].target_scene_on_end == "Cena Principal");
		std::filesystem::remove(export_path, ec);

		// Sequential off (default): never advances
		SM_CHECK(sm_playlist_compute_next_index(0, 3, false, false) == -1);
		SM_CHECK(sm_playlist_compute_next_index(0, 3, false, true) == -1);

		// Sequential on without playlist loop: stops at last item
		SM_CHECK(sm_playlist_compute_next_index(0, 3, true, false) == 1);
		SM_CHECK(sm_playlist_compute_next_index(2, 3, true, false) == -1);

		// Sequential on with playlist loop: wraps around from last to 0
		SM_CHECK(sm_playlist_compute_next_index(2, 3, true, true) == 0);

		// Resilient next-playable search skipping missing files and preventing infinite loop
		sm_playlist_item_t c = sm_playlist_make_item_from_path("D:\\Media\\Terceiro.mp4");
		const std::vector<sm_playlist_item_t> list3 = {a, b, c};
		SM_CHECK(sm_playlist_find_next_playable_index(
				 list3, 0, true, false,
				 [&](const std::string &p) { return p != b.file_path; }) == 2);
		SM_CHECK(sm_playlist_find_next_playable_index(
				 list3, 2, true, true,
				 [&](const std::string &p) { return p == a.file_path; }) == 0);
		SM_CHECK(sm_playlist_find_next_playable_index(
				 list3, 0, true, true, [](const std::string &) { return false; }) == -1);

		// Duplicate file detection (normalizing slashes and Windows case-insensitivity)
		SM_CHECK(sm_playlist_contains_file(list3, "D:\\Media\\Terceiro.mp4"));
#if defined(_WIN32)
		SM_CHECK(sm_playlist_contains_file(list3, "D:/Media/Terceiro.mp4"));
		SM_CHECK(sm_playlist_contains_file(list3, "d:/media/terceiro.mp4"));
#endif
		SM_CHECK(!sm_playlist_contains_file(list3, "D:\\Media\\Quarto.mp4"));

		// Unicode \uXXXX and UTF-16 surrogate pair decoding in playlist JSON
		{
			const std::string esc_json =
				"[{\"id\":\"u1\",\"title\":\"Mat\\u00e9ria \\uD83C\\uDFAC\",\"file_path\":\"/tmp/v\\u00eddeo.mp4\"}]";
			std::vector<sm_playlist_item_t> parsed_u;
			SM_CHECK(sm_playlist_deserialize_json(esc_json, &parsed_u));
			SM_CHECK(parsed_u.size() == 1);
			SM_CHECK(parsed_u[0].title == "Mat\xC3\xA9ria \xF0\x9F\x8E\xAC");
			SM_CHECK(parsed_u[0].file_path == "/tmp/v\xC3\xAD" "deo.mp4");
		}
	}

	// 5. Trim In / Out evaluation & trim-aware looping
	{
		const auto before_in = sm_video_evaluate_trim(1000, 60000, 5000, 25000, false);
		SM_CHECK(before_in.effective_start_ms == 5000);
		SM_CHECK(before_in.effective_end_ms == 25000);
		SM_CHECK(before_in.should_seek_to_in);
		SM_CHECK(!before_in.should_loop_to_in);
		SM_CHECK(!before_in.should_end_at_out);

		const auto inside = sm_video_evaluate_trim(10000, 60000, 5000, 25000, false);
		SM_CHECK(!inside.should_seek_to_in);
		SM_CHECK(!inside.should_loop_to_in);
		SM_CHECK(!inside.should_end_at_out);
		SM_CHECK(inside.effective_remaining_ms == 15000);

		const auto loop_at_out = sm_video_evaluate_trim(25000, 60000, 5000, 25000, true);
		SM_CHECK(loop_at_out.should_loop_to_in);
		SM_CHECK(!loop_at_out.should_end_at_out);

		const auto end_at_out = sm_video_evaluate_trim(25000, 60000, 5000, 25000, false);
		SM_CHECK(!end_at_out.should_loop_to_in);
		SM_CHECK(end_at_out.should_end_at_out);
		SM_CHECK(sm_clamp_crossfade_ms(5000) == 2000);
		SM_CHECK(sm_clamp_crossfade_ms(-50) == 0);
	}

	// 6. Preview vs Program lifecycle: auto-stop on leaving Program/Preview & no infinite loop in Preview
	{
		sm_global_config_t cfg = sm_global_config_get();
		cfg.stop_on_scene_leave = true;
		sm_global_config_set(cfg);

		const auto lifecycle_file = create_temp_video_file("lifecycle_clip.mp4");
		sm_video_engine_t lc;
		int lc_end_events = 0;
		lc.set_callbacks({
			nullptr,
			[&](const sm_video_status_t &) { ++lc_end_events; },
			nullptr,
		});

		SM_CHECK(lc.set_file(lifecycle_file.string()));
		lc.set_media_dimensions_for_test(1920, 1080, 30000);
		SM_CHECK(lc.play());
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

		// 6a. Cutting away from Program stops immediately (even if scene stays in Preview)
		SM_CHECK(lc.on_owner_activate(false));
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
		SM_CHECK(lc_end_events == 0);

		// 6b. Playing in Preview (active=false, showing=true) with loop=true does NOT loop infinitely
		lc.set_loop(true);
		SM_CHECK(lc.restart());
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		lc.simulate_natural_end_for_test();
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ENDED);

		// 6c. Leaving Preview (showing: true -> false) stops immediately
		SM_CHECK(lc.restart());
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		SM_CHECK(lc.on_owner_show(false));
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);

		// 6d. When stop_on_scene_leave is disabled, leaving Program/Preview does not stop playback
		cfg.stop_on_scene_leave = false;
		sm_global_config_set(cfg);
		SM_CHECK(!lc.on_owner_show(true));
		SM_CHECK(!lc.on_owner_activate(true));
		SM_CHECK(lc.restart());
		SM_CHECK(!lc.on_owner_activate(false));
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		SM_CHECK(!lc.on_owner_show(false));
		SM_CHECK(lc.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

		// Restore default
		cfg.stop_on_scene_leave = true;
		sm_global_config_set(cfg);
		std::error_code lc_ec;
		std::filesystem::remove(lifecycle_file, lc_ec);
	}

	// 7. UTF-8 Unicode filenames (Korean / non-ASCII) on Windows filesystem
	{
		const std::u8string u8_name =
			u8"[\uc548\ubc291\uc5f4 \uc9c1\ucea04K] \ud2b8\uc640\uc774\uc2a4 \ub2e4\ud604 'Talk that Talk'.mp4";
		const std::filesystem::path unicode_dir =
			std::filesystem::temp_directory_path() / "stream_media_utf8_test";
		std::filesystem::create_directories(unicode_dir);
		const std::filesystem::path unicode_file = unicode_dir / std::filesystem::path(u8_name);
		{
			std::ofstream ofs(unicode_file, std::ios::binary | std::ios::trunc);
			ofs << "fake-mp4";
		}
		const std::string utf8_path = sm_path_to_utf8(unicode_file);
		SM_CHECK(sm_video_validate_file(utf8_path, true).valid);
		const sm_playlist_item_t item = sm_playlist_make_item_from_path(utf8_path);
		SM_CHECK(!item.title.empty());
		SM_CHECK(sm_playlist_contains_file({item}, utf8_path));
		std::error_code u_ec;
		std::filesystem::remove_all(unicode_dir, u_ec);
	}

	// 8. v1.2.5 Broadcast Rundown Pro: played/color_tag/note JSON round-trip + effective duration + rundown summary
	{
		sm_playlist_item_t r1 = sm_playlist_make_item_from_path("C:\\Videos\\Materia1.mp4");
		r1.played = true;
		r1.color_tag = sm_item_color_t::SM_COLOR_BLUE;
		r1.note = "Bloco 1";
		r1.trim_in_ms = 5000;
		r1.trim_out_ms = 25000; // effective 20s

		sm_playlist_item_t r2 = sm_playlist_make_item_from_path("C:\\Videos\\Vinheta.mp4");
		r2.played = false;
		r2.color_tag = sm_item_color_t::SM_COLOR_PURPLE;
		r2.note = "Abertura";

		const std::string json = sm_playlist_serialize_json({r1, r2});
		std::vector<sm_playlist_item_t> parsed;
		SM_CHECK(sm_playlist_deserialize_json(json, &parsed));
		SM_CHECK(parsed.size() == 2);
		SM_CHECK(parsed[0].played);
		SM_CHECK(parsed[0].color_tag == sm_item_color_t::SM_COLOR_BLUE);
		SM_CHECK(parsed[0].note == "Bloco 1");
		SM_CHECK(!parsed[1].played);
		SM_CHECK(parsed[1].color_tag == sm_item_color_t::SM_COLOR_PURPLE);
		SM_CHECK(parsed[1].note == "Abertura");

		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 0, 0) == 60000);
		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 10000, 0) == 50000);
		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 5000, 25000) == 20000);
		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 5000, 999999) == 55000);

		const sm_rundown_summary_t sum = sm_compute_rundown_summary(parsed, [](const std::string &p) -> int64_t {
			if (p.find("Materia1") != std::string::npos)
				return 60000;
			if (p.find("Vinheta") != std::string::npos)
				return 15000;
			return 0;
		});
		SM_CHECK(sum.total_items == 2);
		SM_CHECK(sum.played_items == 1);
		SM_CHECK(sum.known_duration_items == 2);
		SM_CHECK(sum.total_effective_ms == 35000);     // 20s + 15s
		SM_CHECK(sum.remaining_effective_ms == 15000); // only unplayed Vinheta (15s)
	}

	// 9. v1.3.0 Phase 2: Stills / Images, Speed adjustment, Transitions & Still timer
	{
		SM_CHECK(sm_is_supported_image_extension("slide.png"));
		SM_CHECK(sm_is_supported_image_extension("C:\\Cards\\COVER.JPG"));
		SM_CHECK(sm_is_supported_image_extension("banner.jpeg"));
		SM_CHECK(sm_is_supported_image_extension("graphic.webp"));
		SM_CHECK(sm_is_supported_image_extension("still.bmp"));
		SM_CHECK(!sm_is_supported_image_extension("clip.mp4"));
		SM_CHECK(!sm_is_supported_image_extension("notes.txt"));

		SM_CHECK(sm_video_validate_media_file("photo.png", false).valid);
		SM_CHECK(sm_video_validate_media_file("clip.mp4", false).valid);
		SM_CHECK(!sm_video_validate_media_file("doc.pdf", false).valid);

		SM_CHECK(sm_clamp_speed_percent(10) == 50);
		SM_CHECK(sm_clamp_speed_percent(100) == 100);
		SM_CHECK(sm_clamp_speed_percent(150) == 150);
		SM_CHECK(sm_clamp_speed_percent(500) == 200);

		// Effective duration math with speed & stills
		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 0, 0, 150, sm_item_type_t::SM_ITEM_VIDEO, 0) ==
			 40000);
		SM_CHECK(sm_compute_item_effective_duration_ms(60000, 0, 0, 50, sm_item_type_t::SM_ITEM_VIDEO, 0) ==
			 120000);
		SM_CHECK(sm_compute_item_effective_duration_ms(0, 0, 0, 100, sm_item_type_t::SM_ITEM_IMAGE, 7500) ==
			 7500);
		SM_CHECK(sm_compute_item_effective_duration_ms(0, 0, 0, 100, sm_item_type_t::SM_ITEM_IMAGE, 0) == 0);

		// Auto-detection & JSON round-trip of Phase 2 fields
		sm_playlist_item_t img = sm_playlist_make_item_from_path("C:\\Cards\\Intervalo.png");
		SM_CHECK(img.item_type == sm_item_type_t::SM_ITEM_IMAGE);
		img.still_duration_ms = 10000;
		img.crossfade_ms = 500;
		img.transition_type = sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT;

		sm_playlist_item_t fast_vid = sm_playlist_make_item_from_path("C:\\Videos\\Timelapse.mp4");
		SM_CHECK(fast_vid.item_type == sm_item_type_t::SM_ITEM_VIDEO);
		fast_vid.speed_percent = 150;
		fast_vid.transition_type = sm_transition_type_t::SM_TRANSITION_WIPE_LEFT;

		const std::string p2_json = sm_playlist_serialize_json({img, fast_vid});
		std::vector<sm_playlist_item_t> p2_parsed;
		SM_CHECK(sm_playlist_deserialize_json(p2_json, &p2_parsed));
		SM_CHECK(p2_parsed.size() == 2);
		SM_CHECK(p2_parsed[0].item_type == sm_item_type_t::SM_ITEM_IMAGE);
		SM_CHECK(p2_parsed[0].still_duration_ms == 10000);
		SM_CHECK(p2_parsed[0].transition_type == sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT);
		SM_CHECK(p2_parsed[1].speed_percent == 150);
		SM_CHECK(p2_parsed[1].transition_type == sm_transition_type_t::SM_TRANSITION_WIPE_LEFT);

		// Still image playback engine timer (fixed duration vs manual 0)
		const auto temp_img = create_temp_video_file("card_still.png");
		sm_video_engine_t still_eng;
		int still_ends = 0;
		still_eng.set_callbacks({
			nullptr,
			[&](const sm_video_status_t &) { ++still_ends; },
			nullptr,
		});

		sm_video_settings_t still_cfg;
		still_cfg.file_path = temp_img.string();
		still_cfg.item_type = sm_item_type_t::SM_ITEM_IMAGE;
		still_cfg.still_duration_ms = 3000;
		still_cfg.autoplay = true;
		still_eng.apply_settings(still_cfg);
		SM_CHECK(still_eng.set_file(temp_img.string()));
		SM_CHECK(still_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		SM_CHECK(still_eng.get_status().item_type == sm_item_type_t::SM_ITEM_IMAGE);
		SM_CHECK(still_eng.get_status().duration_ms == 3000);

		still_eng.tick(1.5f);
		SM_CHECK(still_eng.get_status().position_ms >= 1490 && still_eng.get_status().position_ms <= 1510);
		SM_CHECK(still_ends == 0);

		// Pause freezes still timer
		SM_CHECK(still_eng.pause());
		still_eng.tick(2.0f);
		SM_CHECK(still_eng.get_status().position_ms >= 1490 && still_eng.get_status().position_ms <= 1510);
		SM_CHECK(still_ends == 0);

		// Resume + finish triggers natural end
		SM_CHECK(still_eng.play());
		still_eng.tick(2.0f);
		SM_CHECK(still_ends == 1);
		SM_CHECK(still_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ENDED);

		// Manual still (0 ms) never ends automatically
		still_cfg.still_duration_ms = 0;
		still_eng.apply_settings(still_cfg);
		SM_CHECK(still_eng.restart());
		SM_CHECK(still_eng.get_status().duration_ms == 0);
		still_eng.tick(10.0f);
		SM_CHECK(still_ends == 1);
		SM_CHECK(still_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

		std::error_code p2_ec;
		std::filesystem::remove_all(temp_img.parent_path(), p2_ec);
	}

	// 10. v1.4.0: Per-source scene_leave_action (STOP / PAUSE / CONTINUE), occurrences & block templates
	{
		const auto sl_file = create_temp_video_file("scene_leave_clip.mp4");
		sm_video_engine_t sl_eng;
		SM_CHECK(sl_eng.set_file(sl_file.string()));
		sl_eng.set_media_dimensions_for_test(1920, 1080, 20000);
		SM_CHECK(sl_eng.play());
		SM_CHECK(sl_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

		// PAUSE policy pauses playback without stopping
		sl_eng.set_scene_leave_action(sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE);
		sl_eng.on_owner_activate(true);
		SM_CHECK(!sl_eng.on_owner_activate(false));
		SM_CHECK(sl_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);

		// CONTINUE policy leaves playback running
		SM_CHECK(sl_eng.play());
		sl_eng.set_scene_leave_action(sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE);
		sl_eng.on_owner_activate(true);
		SM_CHECK(!sl_eng.on_owner_activate(false));
		SM_CHECK(sl_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		sl_eng.on_owner_show(true);
		SM_CHECK(!sl_eng.on_owner_show(false));
		SM_CHECK(sl_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

		// STOP policy stops playback immediately
		sl_eng.set_scene_leave_action(sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP);
		sl_eng.on_owner_activate(true);
		SM_CHECK(sl_eng.on_owner_activate(false));
		SM_CHECK(sl_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);

		std::error_code sl_ec;
		std::filesystem::remove_all(sl_file.parent_path(), sl_ec);

		// Occurrences & unique media collection
		sm_playlist_item_t h1 = sm_playlist_make_header_item("INTERVALO 1", sm_item_color_t::SM_COLOR_AMBER);
		h1.block_end_action = sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE;
		sm_playlist_item_t open1 = sm_playlist_make_item_from_path("C:\\Media\\Vinheta.mp4");
		open1.title = "Abertura";
		sm_playlist_item_t vt1 = sm_playlist_make_item_from_path("C:\\Media\\VT1.mp4");
		sm_playlist_item_t close1 = sm_playlist_make_item_from_path("C:\\Media\\Vinheta.mp4");
		close1.title = "Encerramento";
		close1.played = true;

		std::vector<sm_playlist_item_t> seq = {h1, open1, vt1, close1};
		const sm_occurrence_info_t o1 = sm_playlist_get_occurrence_info(seq, 1);
		const sm_occurrence_info_t o2 = sm_playlist_get_occurrence_info(seq, 2);
		const sm_occurrence_info_t o3 = sm_playlist_get_occurrence_info(seq, 3);
		SM_CHECK(o1.occurrence_index == 1 && o1.total_occurrences == 2);
		SM_CHECK(o2.occurrence_index == 1 && o2.total_occurrences == 1);
		SM_CHECK(o3.occurrence_index == 2 && o3.total_occurrences == 2);

		const auto uniq = sm_playlist_collect_unique_media(seq);
		SM_CHECK(uniq.size() == 2);
		SM_CHECK(uniq[0].occurrence_count == 2);
		SM_CHECK(uniq[1].occurrence_count == 1);

		// Block template extract & instantiate with fresh UUIDs and played=false
		const sm_block_template_t tpl = sm_block_extract_template(seq, 0, "Padrao Comercial");
		SM_CHECK(tpl.name == "Padrao Comercial");
		SM_CHECK(tpl.items.size() == 3);
		SM_CHECK(tpl.block_end_action == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE);

		const auto inst = sm_block_instantiate_from_template(tpl, "INTERVALO 2");
		SM_CHECK(inst.size() == 4);
		SM_CHECK(inst[0].item_type == sm_item_type_t::SM_ITEM_HEADER);
		SM_CHECK(inst[0].title == "INTERVALO 2");
		SM_CHECK(inst[0].id != h1.id);
		SM_CHECK(inst[1].id != open1.id);
		SM_CHECK(inst[3].id != close1.id);
		SM_CHECK(!inst[3].played);

		// Atomic block move (step down, step up, drag-reorder preserving all children)
		std::vector<sm_playlist_item_t> two_blocks = seq;
		two_blocks.insert(two_blocks.end(), inst.begin(), inst.end());
		const std::string b1_id = two_blocks[0].id;
		const std::string b2_id = two_blocks[4].id;
		SM_CHECK(sm_playlist_move_block(&two_blocks, b1_id, +1, true));
		SM_CHECK(two_blocks[0].id == b2_id);
		SM_CHECK(two_blocks[4].id == b1_id);
		SM_CHECK(two_blocks[5].title == "Abertura");
		SM_CHECK(two_blocks[7].title == "Encerramento");
		SM_CHECK(sm_playlist_move_block(&two_blocks, b1_id, 1, false));
		SM_CHECK(two_blocks[0].id == b1_id);
		SM_CHECK(two_blocks[4].id == b2_id);

		// Move items between blocks and outside blocks (headers are ignored)
		const std::string move_open_id = two_blocks[1].id;
		const std::string move_close_id = two_blocks[3].id;
		SM_CHECK(sm_playlist_move_items_to_block(&two_blocks, {b1_id, move_open_id, move_close_id}, b2_id));
		SM_CHECK(two_blocks[0].id == b1_id);
		SM_CHECK(two_blocks.size() == 8);
		SM_CHECK(two_blocks[two_blocks.size() - 2].id == move_open_id);
		SM_CHECK(two_blocks[two_blocks.size() - 1].id == move_close_id);
		// Move back outside any block (before first header)
		SM_CHECK(sm_playlist_move_items_to_block(&two_blocks, {move_open_id}, ""));
		SM_CHECK(two_blocks[0].id == move_open_id);
		SM_CHECK(two_blocks[1].id == b1_id);
		// Moving header alone is a no-op
		SM_CHECK(!sm_playlist_move_items_to_block(&two_blocks, {b1_id}, b2_id));

		// Role preset application
		sm_source_settings_t seg_s;
		sm_source_apply_role_preset(&seg_s, sm_source_role_t::SM_ROLE_INDIVIDUAL);
		SM_CHECK(!seg_s.sequential_playback);
		SM_CHECK(seg_s.isolate_blocks);

		sm_source_settings_t int_s;
		sm_source_apply_role_preset(&int_s, sm_source_role_t::SM_ROLE_SEQUENCES);
		SM_CHECK(int_s.sequential_playback);
		SM_CHECK(int_s.isolate_blocks);
		SM_CHECK(int_s.duplicate_policy == sm_duplicate_policy_t::SM_DUP_ASK);

		// Re-entrancy regression test: calling is_owner_active / get_status / video_width inside
		// on_state_changed (triggered while apply_settings / play / pause / stop holds mutex_) must never deadlock/throw
		const auto reent_file = create_temp_video_file("reentrant_cb.mp4");
		sm_video_engine_t reent_eng;
		int reent_cb_count = 0;
		reent_eng.set_callbacks({
			[&](sm_playback_state_t, const sm_video_status_t &) {
				++reent_cb_count;
				(void)reent_eng.is_owner_active();
				(void)reent_eng.is_owner_showing();
				(void)reent_eng.get_status();
				(void)reent_eng.video_width();
			},
			nullptr,
			nullptr,
		});
		sm_video_settings_t rvs;
		rvs.file_path = reent_file.string();
		rvs.autoplay = true;
		reent_eng.apply_settings(rvs);
		SM_CHECK(reent_eng.pause());
		SM_CHECK(reent_eng.play());
		SM_CHECK(reent_eng.restart());
		SM_CHECK(reent_eng.stop());
		SM_CHECK(reent_cb_count >= 5);
		std::error_code re_ec;
		std::filesystem::remove_all(reent_file.parent_path(), re_ec);
	}

	// 11. v1.4.8: Preload next video slot & Portable Package (Collect Files) export/import
	{
		const auto v1 = create_temp_video_file("preload_a.mp4");
		const auto v2 = create_temp_video_file("preload_b.mp4");
		sm_video_engine_t pre_eng;
		sm_video_settings_t s1;
		s1.file_path = v1.string();
		s1.autoplay = true;
		pre_eng.apply_settings(s1);
		SM_CHECK(pre_eng.preloaded_file_path().empty());

		sm_video_settings_t s2;
		s2.file_path = v2.string();
		s2.trim_in_ms = 1500;
		s2.speed_percent = 125;
		SM_CHECK(pre_eng.preload_next(s2));
		SM_CHECK(pre_eng.preloaded_file_path() == v2.string());

		// Promoting preloaded file consumes and clears preloaded state
		s2.autoplay = true;
		pre_eng.apply_settings(s2);
		SM_CHECK(pre_eng.preloaded_file_path().empty());
		SM_CHECK(pre_eng.get_status().file_path == v2.string());

		// Clearing preload explicitly
		SM_CHECK(pre_eng.preload_next(s1));
		SM_CHECK(pre_eng.preloaded_file_path() == v1.string());
		pre_eng.clear_preloaded();
		SM_CHECK(pre_eng.preloaded_file_path().empty());

		// Portable Package (Collect Files) export + relative-path import
		const auto pkg_dir = std::filesystem::temp_directory_path() / "sm_portable_pkg_test";
		const auto tpl_file = v1.parent_path() / "custom_gc_pkg.html";
		{
			std::ofstream tf(tpl_file);
			tf << "<html><head><script type=\"application/json\" id=\"sm-template-manifest\">"
			   << "{\"id\":\"custom_pkg_tpl\",\"name\":\"Custom Pkg\",\"slots\":[{\"key\":\"main\",\"label\":\"Main\",\"subfields\":[{\"key\":\"t\",\"label\":\"T\",\"type\":\"text\"}]}]}"
			   << "</script></head><body></body></html>";
		}
		sm_overlay_template_def_t custom_tpl;
		SM_CHECK(sm_template_load_from_file(tpl_file.string(), &custom_tpl));
		custom_tpl.is_builtin = false;

		sm_playlist_item_t p1 = sm_playlist_make_item_from_path(v1.string());
		p1.overlay_mode = sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE;
		p1.overlay_template_id = "custom_pkg_tpl";
		sm_playlist_item_t p2 = sm_playlist_make_item_from_path(v1.string()); // duplicate source file -> deduplicated
		sm_playlist_item_t p3 = sm_playlist_make_item_from_path("C:\\nonexistent\\missing_clip.mp4");

		std::error_code pkg_ec;
		std::filesystem::remove_all(pkg_dir, pkg_ec);
		const sm_portable_package_result_t pkg_res =
			sm_playlist_export_portable_package(pkg_dir.string(), {p1, p2, p3}, {custom_tpl}, "");
		SM_CHECK(pkg_res.ok);
		SM_CHECK(pkg_res.media_copied == 1);
		SM_CHECK(pkg_res.media_missing == 1);
		SM_CHECK(pkg_res.templates_copied == 1);
		SM_CHECK(std::filesystem::exists(pkg_dir / "playlist.json"));
		SM_CHECK(std::filesystem::exists(pkg_dir / "media" / "preload_a.mp4"));
		SM_CHECK(std::filesystem::exists(pkg_dir / "templates" / "custom_gc_pkg.html"));

		// Import must automatically resolve relative paths to absolute paths inside pkg_dir
		std::vector<sm_playlist_item_t> imported;
		SM_CHECK(sm_playlist_import_from_file(pkg_res.manifest_path, &imported));
		SM_CHECK(imported.size() == 3);
		SM_CHECK(std::filesystem::exists(sm_path_from_utf8(imported[0].file_path)));
		SM_CHECK(imported[0].file_path == imported[1].file_path);

		// Register custom templates bundled in pkg_dir/templates
		SM_CHECK(sm_playlist_register_package_templates(pkg_res.manifest_path) >= 0);

		// Path traversal rejection in sm_playlist_import_from_file
		{
			const auto trav_manifest = pkg_dir / "traversal.json";
			std::vector<sm_playlist_item_t> bad_items;
			sm_playlist_item_t esc_item = sm_playlist_make_item_from_path("../../outside_secret.mp4");
			esc_item.overlay_local_file = "../../../outside_overlay.html";
			bad_items.push_back(esc_item);

			sm_playlist_item_t root_rel = sm_playlist_make_item_from_path("/etc/passwd.mp4");
			root_rel.overlay_local_file = "\\Windows\\win.ini";
			bad_items.push_back(root_rel);

			sm_playlist_item_t ok_rel = sm_playlist_make_item_from_path("media/preload_a.mp4");
			ok_rel.overlay_local_file = "templates/custom_gc_pkg.html";
			bad_items.push_back(ok_rel);

			SM_CHECK(sm_playlist_export_to_file(trav_manifest.string(), bad_items));
			std::vector<sm_playlist_item_t> loaded_trav;
			SM_CHECK(sm_playlist_import_from_file(trav_manifest.string(), &loaded_trav));
			SM_CHECK(loaded_trav.size() == 3);
			// Escaping relative paths must be cleared
			SM_CHECK(loaded_trav[0].file_path.empty());
			SM_CHECK(loaded_trav[0].overlay_local_file.empty());
			// Root-relative Windows path must be cleared
			SM_CHECK(loaded_trav[1].overlay_local_file.empty());
			// Valid relative paths inside pkg_dir must still resolve cleanly
			SM_CHECK(std::filesystem::exists(sm_path_from_utf8(loaded_trav[2].file_path)));
			SM_CHECK(std::filesystem::exists(sm_path_from_utf8(loaded_trav[2].overlay_local_file)));
		}

		std::filesystem::remove_all(pkg_dir, pkg_ec);
		std::filesystem::remove_all(v1.parent_path(), pkg_ec);
	}

	// Pre-flight summary computation (offline files, stop stream, durations, backtiming)
	{
		const auto pf_dir = std::filesystem::temp_directory_path() / "sm_preflight_test";
		std::error_code pf_ec;
		std::filesystem::remove_all(pf_dir, pf_ec);
		std::filesystem::create_directories(pf_dir, pf_ec);
		const auto existing_vid = pf_dir / "ok_clip.mp4";
		{
			std::ofstream ofs(existing_vid, std::ios::binary);
			ofs << "dummy";
		}

		std::vector<sm_playlist_item_t> pl;
		sm_playlist_item_t hdr = sm_playlist_make_header_item("Bloco 1", sm_item_color_t::SM_COLOR_BLUE);
		pl.push_back(hdr);

		sm_playlist_item_t ok_it = sm_playlist_make_item_from_path(existing_vid.string());
		ok_it.played = false;
		ok_it.stop_stream_on_end = true;
		pl.push_back(ok_it);

		sm_playlist_item_t miss_it = sm_playlist_make_item_from_path((pf_dir / "missing_clip.mp4").string());
		miss_it.played = true;
		pl.push_back(miss_it);

		const sm_preflight_summary_t pf = sm_playlist_compute_preflight_summary(
			pl, "", 0,
			[&](const std::string &p) -> bool {
				return !p.empty() && !std::filesystem::exists(sm_path_from_utf8(p));
			},
			[&](const std::string &p) -> int64_t {
				return (p == existing_vid.string()) ? 12000 : 8000;
			});
		SM_CHECK(pf.total_playable == 2);
		SM_CHECK(pf.unplayed_count == 1);
		SM_CHECK(pf.offline_count == 1);
		SM_CHECK(pf.stop_stream_count == 1);
		SM_CHECK(pf.remaining_duration_ms == 12000);

		std::filesystem::remove_all(pf_dir, pf_ec);
	}

	// Broadcast Audio v1.7.0: per-item JSON round-trip, policy resolver, probe disk cache v3 LUFS, and Stop fade-out
	{
		sm_global_config_t gcfg;
		gcfg.audio_normalize_enabled = true;
		gcfg.audio_target_lufs = -14.0;
		gcfg.audio_max_gain_db = 9.0;
		gcfg.audio_fade_out_ms = 300;

		sm_playlist_item_t it = sm_playlist_make_item_from_path("C:\\Videos\\BroadcastMix.mp4");
		it.audio_gain_db = 3.5;
		it.audio_norm_mode = sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF;
		it.audio_fade_out_ms = 600;

		const std::string json = sm_playlist_serialize_json({it});
		std::vector<sm_playlist_item_t> parsed;
		SM_CHECK(sm_playlist_deserialize_json(json, &parsed));
		SM_CHECK(parsed.size() == 1);
		SM_CHECK(parsed[0].audio_gain_db == 3.5);
		SM_CHECK(parsed[0].audio_norm_mode == sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF);
		SM_CHECK(parsed[0].audio_fade_out_ms == 600);

		double out_gain = 0.0;
		bool out_norm = true;
		double out_lufs = 0.0;
		double out_max = 0.0;
		int out_fade = 0;
		sm_resolve_item_audio_policy(parsed[0], gcfg, &out_gain, &out_norm, &out_lufs, &out_max, &out_fade);
		SM_CHECK(out_gain == 3.5);
		SM_CHECK(!out_norm);
		SM_CHECK(out_fade == 600);

		parsed[0].audio_norm_mode = sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT;
		parsed[0].audio_fade_out_ms = -1;
		sm_resolve_item_audio_policy(parsed[0], gcfg, &out_gain, &out_norm, &out_lufs, &out_max, &out_fade);
		SM_CHECK(out_norm);
		SM_CHECK(out_lufs == -14.0);
		SM_CHECK(out_max == 9.0);
		SM_CHECK(out_fade == 300);

		// Probe disk cache v3 LUFS metadata round-trip
		const auto probe_dir = std::filesystem::temp_directory_path() / "sm_probe_v3_test";
		std::error_code pr_ec;
		std::filesystem::remove_all(probe_dir, pr_ec);
		std::filesystem::create_directories(probe_dir, pr_ec);
		const std::string hash_k = sm_probe_disk_cache_hash("C:\\Media\\ClipLUFS.mp4");
		sm_probe_disk_meta_t meta;
		meta.file_size = 123456;
		meta.mtime_sec = 1700000000;
		meta.duration_ms = 42000;
		meta.video_width = 1920;
		meta.video_height = 1080;
		meta.fps_x100 = 5994;
		meta.lufs_valid = true;
		meta.lufs_attempted = true;
		meta.lufs_x100 = -1825;
		SM_CHECK(sm_probe_disk_cache_write_meta(probe_dir.string(), hash_k, meta));
		sm_probe_disk_meta_t read_meta;
		SM_CHECK(sm_probe_disk_cache_read_meta(probe_dir.string(), hash_k, read_meta));
		SM_CHECK(read_meta.lufs_valid && read_meta.lufs_attempted && read_meta.lufs_x100 == -1825);
		std::filesystem::remove_all(probe_dir, pr_ec);

		// Graceful Stop fade-out: 1st stop enters fade (still PLAYING until audio ramps or 2nd stop cuts immediately)
		const auto f_vid = create_temp_video_file("fade_stop_test.mp4");
		sm_video_engine_t eng;
		int nat_ends = 0;
		eng.set_callbacks({{}, [&](const sm_video_status_t &) { ++nat_ends; }, {}});
		SM_CHECK(eng.set_file(f_vid.string()));
		eng.set_media_dimensions_for_test(1920, 1080, 10000);
		eng.set_audio_fade_out_ms(400);
		SM_CHECK(eng.play());
		SM_CHECK(eng.stop()); // 1st click: starts stop fade-out
		SM_CHECK(eng.stop()); // 2nd click: immediate cut to STOPPED
		SM_CHECK(eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
		eng.simulate_natural_end_for_test();
		SM_CHECK(nat_ends == 0);
		std::filesystem::remove_all(f_vid.parent_path(), pr_ec);
	}

	// 12. Repeated same-file playback, preloaded repeat [A, A], and played-items block replay
	{
		const auto rep_file = create_temp_video_file("repeat_same_clip.mp4");
		sm_video_engine_t rep_eng;
		int rep_ends = 0;
		rep_eng.set_callbacks({{}, [&](const sm_video_status_t &) { ++rep_ends; }, {}});

		sm_video_settings_t rs;
		rs.file_path = rep_file.string();
		rs.autoplay = true;
		rs.trim_in_ms = 500;
		rep_eng.apply_settings(rs, true);
		rep_eng.set_media_dimensions_for_test(1920, 1080, 5000);
		rep_eng.set_position_for_test(4900);
		rep_eng.simulate_natural_end_for_test();
		SM_CHECK(rep_ends == 1);
		SM_CHECK(rep_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ENDED);

		// Repeating the exact same file path with force_restart=true resets state, position, and end guard
		SM_CHECK(!sm_video_slot_needs_fresh_source(true, "", "a.mp4"));
		SM_CHECK(sm_video_slot_needs_fresh_source(true, "a.mp4", "a.mp4"));
		SM_CHECK(sm_video_slot_needs_fresh_source(true, "b.mp4", "a.mp4"));
		SM_CHECK(!sm_video_slot_needs_fresh_source(false, "a.mp4", "a.mp4"));
		SM_CHECK(!sm_video_slot_needs_fresh_source(true, "a.mp4", ""));

		SM_CHECK(rep_eng.preload_next(rs));
		SM_CHECK(rep_eng.preloaded_file_path() == rep_file.string());
		rep_eng.apply_settings(rs, true);
		const auto st2 = rep_eng.get_status();
		SM_CHECK(st2.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		SM_CHECK(st2.position_ms == 500);
		SM_CHECK(rep_eng.preloaded_file_path().empty());
		rep_eng.simulate_natural_end_for_test();
		SM_CHECK(rep_ends == 2);

		// Consecutive replays after both SM_END_CLEAR_SCREEN and SM_END_FREEZE_LAST_FRAME
		for (auto eb : {sm_end_behavior_t::SM_END_CLEAR_SCREEN, sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME}) {
			rs.end_behavior = eb;
			rep_eng.apply_settings(rs, true);
			SM_CHECK(rep_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
			SM_CHECK(rep_eng.get_status().position_ms == 500);
			rep_eng.simulate_natural_end_for_test();
			SM_CHECK(rep_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_ENDED);

			SM_CHECK(rep_eng.play());
			SM_CHECK(rep_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
			rep_eng.simulate_natural_end_for_test();

			SM_CHECK(rep_eng.restart());
			SM_CHECK(rep_eng.get_status().state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
			SM_CHECK(rep_eng.get_status().position_ms == 500);
			rep_eng.simulate_natural_end_for_test();
		}
		SM_CHECK(rep_ends == 8);

		// Block replay & sequential traversal must NEVER skip items marked played=true
		sm_playlist_item_t blk_hdr = sm_playlist_make_header_item("Bloco Replay");
		blk_hdr.block_sequential = true;
		sm_playlist_item_t blk_a = sm_playlist_make_item_from_path(rep_file.string());
		blk_a.played = true;
		sm_playlist_item_t blk_b = sm_playlist_make_item_from_path(rep_file.string());
		blk_b.played = true;
		sm_playlist_item_t blk_c = sm_playlist_make_item_from_path(rep_file.string());
		blk_c.played = false;
		const std::vector<sm_playlist_item_t> blk_list{blk_hdr, blk_a, blk_b, blk_c};

		SM_CHECK(sm_playlist_find_first_playable_in_block(blk_list, 0, nullptr) == 1);
		SM_CHECK(sm_playlist_find_next_in_block(blk_list, 1, true, true, false, nullptr) == 2);
		SM_CHECK(sm_playlist_find_next_in_block(blk_list, 2, true, true, false, nullptr) == 3);
		SM_CHECK(sm_playlist_find_next_in_block(blk_list, 3, true, true, false, nullptr) == -1);

		std::error_code rep_ec;
		std::filesystem::remove_all(rep_file.parent_path(), rep_ec);
	}

	std::cout << "[PASS] video-tests\n";
	return 0;
}
