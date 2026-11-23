/*
StreamMedia Engine - Drop Handler Unit Tests
*/

#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "media/watch-folder.h"
#include "settings/settings.h"

#if defined(SM_ENABLE_CUE_PREVIEW)
#include "preview/cue-preview-widget.h"
#endif

#include <filesystem>
#include <iostream>
#include <vector>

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
	// 1. Priority video extensions vs preserved OBS types (images, text, audio, HTML)
	SM_CHECK(sm_drop_is_compatible_video_file("C:\\Videos\\show.mp4"));
	SM_CHECK(sm_drop_is_compatible_video_file("C:\\Videos\\SHOW.MOV"));
	SM_CHECK(sm_drop_is_compatible_video_file("/home/user/movie.mkv"));
	SM_CHECK(sm_drop_is_compatible_video_file("capture.avi"));
	SM_CHECK(sm_drop_is_compatible_video_file("broadcast.mpeg"));
	SM_CHECK(sm_drop_is_compatible_video_file("broadcast.mpg"));

	SM_CHECK(!sm_drop_is_compatible_video_file("banner.png"));
	SM_CHECK(!sm_drop_is_compatible_video_file("photo.jpg"));
	SM_CHECK(!sm_drop_is_compatible_video_file("script.txt"));
	SM_CHECK(!sm_drop_is_compatible_video_file("overlay.html"));
	SM_CHECK(!sm_drop_is_compatible_video_file("song.mp3"));

	// 2. Filtering mixed drop payload
	const std::vector<std::string> mixed = {
		"logo.png",
		"intro.mp4",
		"notes.txt",
		"outro.mkv",
	};
	const auto filtered = sm_drop_filter_compatible_videos(mixed);
	SM_CHECK(filtered.size() == 2);
	SM_CHECK(filtered[0] == "intro.mp4");
	SM_CHECK(filtered[1] == "outro.mkv");

	// 3. Decision matrix for all 3 modes
	SM_CHECK(sm_drop_decide_action(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT, true, true) ==
		 sm_drop_action_t::SM_DROP_ACTION_CREATE_STREAM_MEDIA);
	SM_CHECK(sm_drop_decide_action(sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS, true, true) ==
		 sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH);
	SM_CHECK(sm_drop_decide_action(sm_drop_mode_t::SM_DROP_MODE_ASK, true, true) ==
		 sm_drop_action_t::SM_DROP_ACTION_ASK_USER);
	SM_CHECK(sm_drop_decide_action(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT, false, true) ==
		 sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH);
	SM_CHECK(sm_drop_decide_action(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT, true, false) ==
		 sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH);

	// 4. Preview widget descriptor detection
	SM_CHECK(sm_drop_is_preview_widget_descriptor("OBSBasicPreview", "preview"));
	SM_CHECK(sm_drop_is_preview_widget_descriptor("OBSQTDisplay", "programPreview"));
	SM_CHECK(!sm_drop_is_preview_widget_descriptor("QDockWidget", "sourcesDock"));

	// 5. Global config persistence round-trip (including double-click action & destructive confirmation)
	SM_CHECK(sm_double_click_action_from_int(0) == sm_double_click_action_t::SM_DBLCLICK_PLAY_PROGRAM);
	SM_CHECK(sm_double_click_action_from_int(1) == sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW);
	SM_CHECK(sm_double_click_action_from_int(99) == sm_double_click_action_t::SM_DBLCLICK_PLAY_PROGRAM);

	const auto cfg_path = std::filesystem::temp_directory_path() / "sm_drop_config_test.json";
	sm_global_config_t cfg;
	cfg.drop_mode = sm_drop_mode_t::SM_DROP_MODE_ASK;
	cfg.preview_drop_action = sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY;
	cfg.prefer_stream_media = true;
	cfg.safety_strict_mode = true;
	cfg.double_click_action = sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW;
	cfg.confirm_destructive_actions = false;
	cfg.stop_on_scene_leave = false;
	cfg.dock_keyboard_shortcuts = false;
	cfg.hotkey_play_to_program = true;
	cfg.countdown_warn_sec = 20;
	cfg.countdown_critical_sec = 8;
	cfg.audio_anti_pop_enabled = false;
	cfg.audio_anti_pop_ms = 180;
	cfg.audio_forward_browser = false;
	cfg.cue_preview_volume = 65;
	cfg.dock_appearance = sm_dock_appearance_preset_compact_live();
	cfg.dock_appearance.show_row_index = false;
	cfg.dock_scene_name = "materias";
	cfg.dock_source_uuid = "uuid-source-123";
	sm_global_config_set(cfg);
	SM_CHECK(sm_global_config_save_to_file(cfg_path.string()));

	SM_CHECK(sm_dock_density_from_int(0) == sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE);
	SM_CHECK(sm_dock_density_from_int(1) == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);
	SM_CHECK(sm_dock_density_from_int(99) == sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE);

	sm_global_config_t reset_cfg;
	reset_cfg.preview_drop_action = sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY;
	reset_cfg.double_click_action = sm_double_click_action_t::SM_DBLCLICK_PLAY_PROGRAM;
	reset_cfg.confirm_destructive_actions = true;
	reset_cfg.stop_on_scene_leave = true;
	reset_cfg.dock_appearance = sm_dock_appearance_preset_full();
	sm_global_config_set(reset_cfg); // reset in memory before reloading
	SM_CHECK(sm_global_config_load_from_file(cfg_path.string()));
	const auto loaded = sm_global_config_get();
	SM_CHECK(loaded.drop_mode == sm_drop_mode_t::SM_DROP_MODE_ASK);
	SM_CHECK(loaded.preview_drop_action == sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY);
	SM_CHECK(loaded.prefer_stream_media);
	SM_CHECK(loaded.safety_strict_mode);
	SM_CHECK(loaded.double_click_action == sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW);
	SM_CHECK(!loaded.confirm_destructive_actions);
	SM_CHECK(!loaded.stop_on_scene_leave);
	SM_CHECK(!loaded.dock_keyboard_shortcuts);
	SM_CHECK(loaded.hotkey_play_to_program);
	SM_CHECK(loaded.countdown_warn_sec == 20);
	SM_CHECK(loaded.countdown_critical_sec == 8);
	SM_CHECK(!loaded.audio_anti_pop_enabled);
	SM_CHECK(loaded.audio_anti_pop_ms == 180);
	SM_CHECK(!loaded.audio_forward_browser);
	SM_CHECK(loaded.cue_preview_volume == 65);
	SM_CHECK(loaded.dock_appearance.show_player_card);
	SM_CHECK(!loaded.dock_appearance.show_volume_row);
	SM_CHECK(!loaded.dock_appearance.show_row_pgm_btn);
	SM_CHECK(!loaded.dock_appearance.show_row_metadata);
	SM_CHECK(loaded.dock_appearance.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);
	SM_CHECK(!loaded.dock_appearance.show_row_index);
	SM_CHECK(!loaded.dock_appearance.show_cue_preview);
	SM_CHECK(loaded.dock_appearance.show_row_duration);
	SM_CHECK(loaded.dock_appearance.show_rundown_footer);
	SM_CHECK(!loaded.dock_appearance.show_row_thumbnails);
	SM_CHECK(loaded.dock_appearance.show_played_state);
	SM_CHECK(loaded.dock_appearance.show_color_tags);
	SM_CHECK(loaded.dock_scene_name == "materias");
	SM_CHECK(loaded.dock_source_uuid == "uuid-source-123");

	// 6. Legacy global config JSON backwards compatibility (missing new keys -> safe defaults)
	const std::string legacy_json = "{\n"
					"  \"drop_mode\": 0,\n"
					"  \"preview_drop_action\": 1,\n"
					"  \"prefer_stream_media\": true,\n"
					"  \"safety_strict_mode\": true\n"
					"}\n";
	sm_global_config_t legacy_parsed;
	legacy_parsed.double_click_action = sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW;
	legacy_parsed.confirm_destructive_actions = false;
	legacy_parsed.stop_on_scene_leave = false;
	legacy_parsed.dock_appearance = sm_dock_appearance_preset_compact_live();
	legacy_parsed.dock_appearance.show_row_index = false;
	SM_CHECK(sm_global_config_deserialize_json(legacy_json, &legacy_parsed));
	SM_CHECK(legacy_parsed.double_click_action == sm_double_click_action_t::SM_DBLCLICK_PLAY_PROGRAM);
	SM_CHECK(legacy_parsed.confirm_destructive_actions);
	SM_CHECK(legacy_parsed.stop_on_scene_leave);
	SM_CHECK(legacy_parsed.dock_keyboard_shortcuts);
	SM_CHECK(!legacy_parsed.hotkey_play_to_program);
	SM_CHECK(legacy_parsed.countdown_warn_sec == 15);
	SM_CHECK(legacy_parsed.countdown_critical_sec == 5);
	SM_CHECK(legacy_parsed.audio_anti_pop_enabled);
	SM_CHECK(legacy_parsed.audio_anti_pop_ms == 120);
	SM_CHECK(legacy_parsed.audio_forward_browser);
	SM_CHECK(legacy_parsed.cue_preview_volume == 100);
	SM_CHECK(legacy_parsed.dock_appearance.show_volume_row);
	SM_CHECK(legacy_parsed.dock_appearance.show_row_pgm_btn);
	SM_CHECK(legacy_parsed.dock_appearance.density == sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE);
	SM_CHECK(legacy_parsed.dock_appearance.show_row_index);
	SM_CHECK(legacy_parsed.dock_appearance.show_cue_preview);
	SM_CHECK(legacy_parsed.dock_appearance.show_row_duration);
	SM_CHECK(legacy_parsed.dock_appearance.show_rundown_footer);
	SM_CHECK(legacy_parsed.dock_appearance.show_row_thumbnails);
	SM_CHECK(legacy_parsed.dock_appearance.show_played_state);
	SM_CHECK(legacy_parsed.dock_appearance.show_color_tags);

#if defined(SM_ENABLE_CUE_PREVIEW)
	// 7. Cue Preview audio safety invariants: NEVER route to live/recording tracks 1-6 (mixers == 0)
	{
		const sm_cue_audio_config_t muted_cfg = sm_cue_compute_audio_config(false);
		SM_CHECK(muted_cfg.audio_mixers == 0);
		SM_CHECK(muted_cfg.muted);
		SM_CHECK(!muted_cfg.monitor_only);

		const sm_cue_audio_config_t mon_cfg = sm_cue_compute_audio_config(true, 65);
		SM_CHECK(mon_cfg.audio_mixers == 0);
		SM_CHECK(!mon_cfg.muted);
		SM_CHECK(mon_cfg.monitor_only);
		SM_CHECK(mon_cfg.volume_scalar > 0.64f && mon_cfg.volume_scalar < 0.66f);
	}
#endif

	// 8. Item editor validation helper (file compatibility, trim range, loop vs stop stream warning)
	{
		const auto bad_file = sm_validate_playlist_item_edit("", false, 0, 0, false, false);
		SM_CHECK(!bad_file.valid);
		SM_CHECK(bad_file.error_invalid_file);
		SM_CHECK(!bad_file.error_invalid_trim_range);

		const auto bad_trim = sm_validate_playlist_item_edit("C:/videos/a.mp4", true, 10000, 10000, false, false);
		SM_CHECK(!bad_trim.valid);
		SM_CHECK(!bad_trim.error_invalid_file);
		SM_CHECK(bad_trim.error_invalid_trim_range);

		const auto bad_trim_less = sm_validate_playlist_item_edit("C:/videos/a.mp4", true, 15000, 5000, false, false);
		SM_CHECK(!bad_trim_less.valid);
		SM_CHECK(bad_trim_less.error_invalid_trim_range);

		const auto ok_until_end = sm_validate_playlist_item_edit("C:/videos/a.mp4", true, 5000, 0, false, false);
		SM_CHECK(ok_until_end.valid);
		SM_CHECK(!ok_until_end.error_invalid_trim_range);
		SM_CHECK(!ok_until_end.warn_loop_overrides_stop_stream);

		const auto warn_loop = sm_validate_playlist_item_edit("C:/videos/a.mp4", true, 1000, 5000, true, true);
		SM_CHECK(warn_loop.valid);
		SM_CHECK(warn_loop.warn_loop_overrides_stop_stream);
	}

	// 9. Row Play/Pause button decision helper
	{
		// Inactive row -> always starts playing that item
		SM_CHECK(sm_decide_row_play_action(false, true, false) == sm_row_play_action_t::SM_ROW_ACTION_PLAY_ITEM);
		SM_CHECK(sm_decide_row_play_action(false, false, true) == sm_row_play_action_t::SM_ROW_ACTION_PLAY_ITEM);
		// Active + playing/opening -> toggle (pause) instead of restarting
		SM_CHECK(sm_decide_row_play_action(true, true, false) ==
			 sm_row_play_action_t::SM_ROW_ACTION_TOGGLE_PLAY_PAUSE);
		// Active + paused -> toggle (resume) instead of restarting
		SM_CHECK(sm_decide_row_play_action(true, false, true) ==
			 sm_row_play_action_t::SM_ROW_ACTION_TOGGLE_PLAY_PAUSE);
		// Active + stopped/ended -> start playing from Trim In / 00:00
		SM_CHECK(sm_decide_row_play_action(true, false, false) == sm_row_play_action_t::SM_ROW_ACTION_PLAY_ITEM);
	}

	// 10. Row broadcast tally state (ON AIR only when active + playing/paused + in Program)
	{
		// Inactive items are always idle regardless of source state
		SM_CHECK(sm_compute_row_tally_state(false, true, false, true) == sm_row_tally_state_t::SM_ROW_TALLY_IDLE);
		SM_CHECK(sm_compute_row_tally_state(false, false, true, false) == sm_row_tally_state_t::SM_ROW_TALLY_IDLE);

		// Stopped / ended / none items are NEVER marked ON AIR or PRV (even if active_item_id matches)
		SM_CHECK(sm_compute_row_tally_state(true, false, false, false) == sm_row_tally_state_t::SM_ROW_TALLY_IDLE);
		SM_CHECK(sm_compute_row_tally_state(true, false, false, true) == sm_row_tally_state_t::SM_ROW_TALLY_IDLE);

		// Playing or paused in Preview -> SM_ROW_TALLY_PREVIEW (never ON AIR)
		SM_CHECK(sm_compute_row_tally_state(true, true, false, false) ==
			 sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW);
		SM_CHECK(sm_compute_row_tally_state(true, false, true, false) ==
			 sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW);

		// Playing or paused in Program -> SM_ROW_TALLY_PROGRAM (ON AIR)
		SM_CHECK(sm_compute_row_tally_state(true, true, false, true) ==
			 sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM);
		SM_CHECK(sm_compute_row_tally_state(true, false, true, true) ==
			 sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM);
	}

	// 11. Startup sanitization: playlist sources never auto-start leftover playback on OBS launch
	{
		sm_source_settings_t pl_src;
		pl_src.playlist.push_back(sm_playlist_make_item_from_path("C:/videos/intro.mp4"));
		pl_src.active_item_id = pl_src.playlist.front().id;
		pl_src.video.file_path = "C:/videos/intro.mp4";
		pl_src.video.autoplay = true;
		pl_src.video.restart_on_activate = true;

		sm_settings_sanitize_for_startup(&pl_src);
		SM_CHECK(!pl_src.video.autoplay);
		SM_CHECK(!pl_src.video.restart_on_activate);
		SM_CHECK(pl_src.video.file_path.empty());
		SM_CHECK(pl_src.active_item_id.empty());
		SM_CHECK(pl_src.playlist.size() == 1);

		// Non-playlist single-video source preserves explicit Source Properties
		sm_source_settings_t single_src;
		single_src.video.file_path = "C:/videos/bg.mp4";
		single_src.video.autoplay = true;
		sm_settings_sanitize_for_startup(&single_src);
		SM_CHECK(single_src.video.autoplay);
		SM_CHECK(single_src.video.file_path == "C:/videos/bg.mp4");
	}

	// 12. Rundown Block Headers: skipped in playback, summed duration, JSON round-trip
	{
		std::vector<sm_playlist_item_t> list;
		sm_playlist_item_t h1 = sm_playlist_make_header_item("BLOCO 1", sm_item_color_t::SM_COLOR_BLUE);
		h1.header_collapsed = true;
		sm_playlist_item_t v1 = sm_playlist_make_item_from_path("C:/media/a.mp4");
		sm_playlist_item_t v2 = sm_playlist_make_item_from_path("C:/media/b.mp4");
		v2.trim_in_ms = 2000;
		v2.trim_out_ms = 12000;
		sm_playlist_item_t h2 = sm_playlist_make_header_item("BLOCO 2", sm_item_color_t::SM_COLOR_RED);
		sm_playlist_item_t v3 = sm_playlist_make_item_from_path("C:/media/c.mp4");
		list = {h1, v1, v2, h2, v3};

		auto dur_lookup = [](const std::string &path) -> int64_t {
			if (path.find("a.mp4") != std::string::npos)
				return 30000;
			if (path.find("b.mp4") != std::string::npos)
				return 20000;
			if (path.find("c.mp4") != std::string::npos)
				return 45000;
			return 0;
		};

		// Block 1 sums v1 (30s) + v2 trimmed (10s) = 40s; stops at h2
		SM_CHECK(sm_playlist_compute_block_duration_ms(list, 0, dur_lookup) == 40000);
		// Block 2 sums v3 (45s)
		SM_CHECK(sm_playlist_compute_block_duration_ms(list, 3, dur_lookup) == 45000);
		// Non-header index returns 0
		SM_CHECK(sm_playlist_compute_block_duration_ms(list, 1, dur_lookup) == 0);

		// Sequential next skips SM_ITEM_HEADER automatically
		SM_CHECK(sm_playlist_find_next_playable_index(list, -1, true, false, nullptr) == 1);
		SM_CHECK(sm_playlist_find_next_playable_index(list, 2, true, false, nullptr) == 4);
		SM_CHECK(sm_playlist_find_next_playable_index(list, 4, true, true, nullptr) == 1);

		// Rundown summary ignores headers
		const sm_rundown_summary_t sum = sm_compute_rundown_summary(list, dur_lookup);
		SM_CHECK(sum.total_items == 3);
		SM_CHECK(sum.total_effective_ms == 85000);

		// JSON round-trip preserves item_type & header_collapsed
		const std::string json = sm_playlist_serialize_json(list);
		std::vector<sm_playlist_item_t> parsed;
		SM_CHECK(sm_playlist_deserialize_json(json, &parsed));
		SM_CHECK(parsed.size() == 5);
		SM_CHECK(parsed[0].item_type == sm_item_type_t::SM_ITEM_HEADER);
		SM_CHECK(parsed[0].header_collapsed);
		SM_CHECK(parsed[1].item_type == sm_item_type_t::SM_ITEM_VIDEO);
		SM_CHECK(parsed[3].item_type == sm_item_type_t::SM_ITEM_HEADER);
		SM_CHECK(!parsed[3].header_collapsed);
	}

	// 13. Smart Batch Relocate sibling matcher
	{
		sm_playlist_item_t hdr = sm_playlist_make_header_item("BLK", sm_item_color_t::SM_COLOR_NONE);
		sm_playlist_item_t ok_item = sm_playlist_make_item_from_path("D:/ok/existing.mp4");
		sm_playlist_item_t miss1 = sm_playlist_make_item_from_path("C:/old/v1.mp4");
		sm_playlist_item_t miss2 = sm_playlist_make_item_from_path("C:/old/v2.mp4");
		sm_playlist_item_t miss3 = sm_playlist_make_item_from_path("C:/old/not_found.mp4");
		std::vector<sm_playlist_item_t> list = {hdr, ok_item, miss1, miss2, miss3};

		const auto matches = sm_playlist_resolve_relocate_siblings(
			list, ok_item.id, [](const std::string &p) { return p.find("C:/old/") != std::string::npos; },
			"E:/moved", [](const std::string &cand) {
				return cand.find("v1.mp4") != std::string::npos ||
				       cand.find("v2.mp4") != std::string::npos;
			});
		SM_CHECK(matches.size() == 2);
		SM_CHECK(matches[0].item_id == miss1.id);
		SM_CHECK(matches[1].item_id == miss2.id);
	}

	// 14. Persistent disk probe cache meta round-trip, pruning, and clear
	{
		const auto cache_dir = std::filesystem::temp_directory_path() / "sm_probe_disk_cache_test";
		const std::string dir_utf8 = sm_path_to_utf8(cache_dir);
		sm_probe_disk_cache_clear(dir_utf8);

		const std::string h1 = sm_probe_disk_cache_hash("C:/Videos/Show.MP4");
		const std::string h2 = sm_probe_disk_cache_hash("c:\\videos\\show.mp4");
		SM_CHECK(h1.size() == 16);
		SM_CHECK(h1 == h2);

		sm_probe_disk_meta_t w1{123456, 1700000100, 42000, 100};
		sm_probe_disk_meta_t w2{222222, 1700000200, 15000, 200};
		sm_probe_disk_meta_t w3{333333, 1700000300, 90000, 300};
		SM_CHECK(sm_probe_disk_cache_write_meta(dir_utf8, "aaaa000000000001", w1));
		SM_CHECK(sm_probe_disk_cache_write_meta(dir_utf8, "aaaa000000000002", w2));
		SM_CHECK(sm_probe_disk_cache_write_meta(dir_utf8, "aaaa000000000003", w3));

		sm_probe_disk_meta_t r1;
		SM_CHECK(sm_probe_disk_cache_read_meta(dir_utf8, "aaaa000000000001", r1));
		SM_CHECK(r1.file_size == 123456 && r1.mtime_sec == 1700000100 && r1.duration_ms == 42000);

		// Prune to max 2 entries -> evicts oldest (accessed=100)
		const size_t evicted = sm_probe_disk_cache_prune(dir_utf8, 2);
		SM_CHECK(evicted == 1);
		SM_CHECK(!sm_probe_disk_cache_read_meta(dir_utf8, "aaaa000000000001", r1));
		SM_CHECK(sm_probe_disk_cache_read_meta(dir_utf8, "aaaa000000000002", r1));
		SM_CHECK(sm_probe_disk_cache_read_meta(dir_utf8, "aaaa000000000003", r1));

		sm_probe_disk_cache_clear(dir_utf8);
		SM_CHECK(!sm_probe_disk_cache_read_meta(dir_utf8, "aaaa000000000002", r1));
		std::error_code rm_ec;
		std::filesystem::remove_all(cache_dir, rm_ec);
	}

	// 15. Phase 2: Media vs Video-only filtering (OBS Preview stays video-only; Dock accepts videos + images)
	{
		const std::vector<std::string> mixed_media = {
			"C:\\media\\intro.mp4",
			"C:\\media\\card.png",
			"C:\\media\\photo.JPG",
			"C:\\media\\banner.webp",
			"C:\\media\\notes.txt",
		};
		const auto only_videos = sm_drop_filter_compatible_videos(mixed_media);
		SM_CHECK(only_videos.size() == 1);
		SM_CHECK(only_videos[0] == "C:\\media\\intro.mp4");

		const auto all_media = sm_drop_filter_compatible_media(mixed_media);
		SM_CHECK(all_media.size() == 4);
		SM_CHECK(sm_drop_is_compatible_image_file("C:\\media\\card.png"));
		SM_CHECK(!sm_drop_is_compatible_image_file("C:\\media\\intro.mp4"));
		SM_CHECK(sm_drop_is_compatible_media_file("C:\\media\\banner.webp"));
	}

	// 16. Phase 2: Watch Folder stability state machine & direct-child path check
	{
		sm_watch_stability_tracker_t tracker;
		tracker.mark_known_paths({"C:\\Watch\\existing.mp4"});

		// T=0: existing is skipped, new_clip.mp4 starts growing (1000 bytes)
		auto ready = tracker.evaluate_snapshot(
			{{"C:\\Watch\\existing.mp4", 5000}, {"C:\\Watch\\new_clip.mp4", 1000}}, 0, 1500);
		SM_CHECK(ready.empty());
		SM_CHECK(tracker.has_pending());

		// T=1000: size grew to 2000 -> stability clock resets
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\new_clip.mp4", 2000}}, 1000, 1500);
		SM_CHECK(ready.empty());

		// T=2000: stable for 1000 ms (< 1500 ms) -> still waiting
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\new_clip.mp4", 2000}}, 2000, 1500);
		SM_CHECK(ready.empty());

		// T=2500: stable for 1500 ms -> emitted once and promoted to known
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\new_clip.mp4", 2000}}, 2500, 1500);
		SM_CHECK(ready.size() == 1);
		SM_CHECK(ready[0] == "C:\\Watch\\new_clip.mp4");
		SM_CHECK(!tracker.has_pending());

		// T=4000: same file is already known -> not re-emitted
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\new_clip.mp4", 2000}}, 4000, 1500);
		SM_CHECK(ready.empty());

		// Zero-byte file is ignored until non-empty
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\empty.mp4", 0}}, 5000, 1500);
		SM_CHECK(ready.empty());
		SM_CHECK(!tracker.has_pending());

		// Direct-child folder check
		SM_CHECK(sm_watch_path_is_inside_folder("C:\\Watch\\clip.mp4", "C:\\Watch"));
		SM_CHECK(sm_watch_path_is_inside_folder("c:/watch/clip.mp4", "C:\\Watch\\"));
		SM_CHECK(!sm_watch_path_is_inside_folder("C:\\Watch\\Sub\\clip.mp4", "C:\\Watch"));
		SM_CHECK(!sm_watch_path_is_inside_folder("C:\\Other\\clip.mp4", "C:\\Watch"));
	}

	// 17. v1.4.0: Global config dock_mode, dock_tabs, block_templates JSON round-trip & legacy migration
	{
		sm_global_config_t v14;
		v14.dock_mode = sm_dock_mode_t::SM_DOCK_MODE_TABS;
		v14.dock_tabs_include_auto = false;
		v14.dock_active_tab_id = "tab-1";

		sm_dock_tab_t t1;
		t1.id = "tab-1";
		t1.title = "Intervalos";
		t1.scene_name = "Cena Breaks";
		t1.source_uuid = "uuid-breaks";
		t1.block_id = "blk-1";
		v14.dock_tabs.push_back(t1);

		sm_block_template_t tpl;
		tpl.id = "tpl-1";
		tpl.name = "Comercial 30s";
		tpl.color_tag = sm_item_color_t::SM_COLOR_AMBER;
		tpl.block_end_action = sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE;
		tpl.block_end_target_scene = SM_TARGET_SCENE_PREVIOUS;
		tpl.items.push_back(sm_playlist_make_item_from_path("C:\\breaks\\abertura.mp4"));
		v14.block_templates.push_back(tpl);

		const std::string json = sm_global_config_serialize_json(v14);
		sm_global_config_t parsed;
		SM_CHECK(sm_global_config_deserialize_json(json, &parsed));
		SM_CHECK(parsed.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS);
		SM_CHECK(!parsed.dock_tabs_include_auto);
		SM_CHECK(parsed.dock_active_tab_id == "tab-1");
		SM_CHECK(parsed.dock_tabs.size() == 1);
		SM_CHECK(parsed.dock_tabs[0].title == "Intervalos");
		SM_CHECK(parsed.dock_tabs[0].block_id == "blk-1");
		SM_CHECK(parsed.block_templates.size() == 1);
		SM_CHECK(parsed.block_templates[0].name == "Comercial 30s");
		SM_CHECK(parsed.block_templates[0].block_end_action ==
			 sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE);
		SM_CHECK(parsed.block_templates[0].items.size() == 1);

		// Legacy migration: no dock_mode + non-empty dock_scene_name -> SM_DOCK_MODE_FIXED
		sm_global_config_t migrated_fixed;
		SM_CHECK(sm_global_config_deserialize_json("{\"dock_scene_name\":\"Materias\"}", &migrated_fixed));
		SM_CHECK(migrated_fixed.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED);

		// Legacy migration: no dock_mode + empty dock_scene_name -> SM_DOCK_MODE_AUTO
		sm_global_config_t migrated_auto;
		SM_CHECK(sm_global_config_deserialize_json("{\"dock_scene_name\":\"\"}", &migrated_auto));
		SM_CHECK(migrated_auto.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_AUTO);
	}

	std::error_code ec;
	std::filesystem::remove(cfg_path, ec);

	std::cout << "[PASS] dragdrop-tests\n";
	return 0;
}
