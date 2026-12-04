/*
StreamMedia Engine - Drop Handler Unit Tests
*/

#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "media/watch-folder.h"
#include "overlay/overlay-source.h"
#include "settings/settings.h"
#include "ui/theme.h"
#include "ui/undo-stack.h"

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

	// 5. Global config persistence round-trip (including destructive confirmation & appearance)
	const auto cfg_path = std::filesystem::temp_directory_path() / "sm_drop_config_test.json";
	sm_global_config_t cfg;
	cfg.drop_mode = sm_drop_mode_t::SM_DROP_MODE_ASK;
	cfg.preview_drop_action = sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY;
	cfg.prefer_stream_media = true;
	cfg.safety_strict_mode = true;
	cfg.confirm_destructive_actions = false;
	cfg.stop_on_scene_leave = false;
	cfg.preload_next_video = false;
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
	SM_CHECK(!loaded.confirm_destructive_actions);
	SM_CHECK(!loaded.stop_on_scene_leave);
	SM_CHECK(!loaded.preload_next_video);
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

	// 6. Legacy global config JSON backwards compatibility (missing new keys & obsolete double_click_action ignored)
	const std::string legacy_json = "{\n"
					"  \"drop_mode\": 0,\n"
					"  \"preview_drop_action\": 1,\n"
					"  \"prefer_stream_media\": true,\n"
					"  \"safety_strict_mode\": true,\n"
					"  \"double_click_action\": 0\n"
					"}\n";
	sm_global_config_t legacy_parsed;
	legacy_parsed.confirm_destructive_actions = false;
	legacy_parsed.stop_on_scene_leave = false;
	legacy_parsed.dock_appearance = sm_dock_appearance_preset_compact_live();
	legacy_parsed.dock_appearance.show_row_index = false;
	SM_CHECK(sm_global_config_deserialize_json(legacy_json, &legacy_parsed));
	SM_CHECK(legacy_parsed.confirm_destructive_actions);
	SM_CHECK(legacy_parsed.stop_on_scene_leave);
	SM_CHECK(legacy_parsed.preload_next_video);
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
		SM_CHECK(h1.size() == 16);
#if defined(_WIN32)
		const std::string h2 = sm_probe_disk_cache_hash("c:\\videos\\show.mp4");
		SM_CHECK(h1 == h2);
#endif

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

		// Pre-allocated file (constant size, changing mtime_ms) must NOT be emitted until mtime stabilizes too
		ready = tracker.evaluate_samples({sm_watch_file_sample_t{"C:\\Watch\\prealloc.mp4", 50000, 100}}, 6000,
						 1500);
		SM_CHECK(ready.empty());
		ready = tracker.evaluate_samples({sm_watch_file_sample_t{"C:\\Watch\\prealloc.mp4", 50000, 200}}, 7600,
						 1500);
		SM_CHECK(ready.empty()); // mtime changed -> timer reset
		ready = tracker.evaluate_samples({sm_watch_file_sample_t{"C:\\Watch\\prealloc.mp4", 50000, 200}}, 9100,
						 1500);
		SM_CHECK(ready.size() == 1);
		SM_CHECK(ready[0] == "C:\\Watch\\prealloc.mp4");

		// Deleted from both disk and playlist -> forget_absent_paths allows re-import on re-export
		tracker.forget_absent_paths({}, {});
		ready = tracker.evaluate_samples({sm_watch_file_sample_t{"C:\\Watch\\new_clip.mp4", 2000, 300}}, 10000,
						 1500);
		SM_CHECK(ready.empty());
		ready = tracker.evaluate_samples({sm_watch_file_sample_t{"C:\\Watch\\new_clip.mp4", 2000, 300}}, 11500,
						 1500);
		SM_CHECK(ready.size() == 1);
		SM_CHECK(ready[0] == "C:\\Watch\\new_clip.mp4");

		// Zero-byte file is ignored until non-empty
		ready = tracker.evaluate_snapshot({{"C:\\Watch\\empty.mp4", 0}}, 5000, 1500);
		SM_CHECK(ready.empty());
		SM_CHECK(!tracker.has_pending());

		// Direct-child folder check
#if defined(_WIN32)
		SM_CHECK(sm_watch_path_is_inside_folder("C:\\Watch\\clip.mp4", "C:\\Watch"));
		SM_CHECK(sm_watch_path_is_inside_folder("c:/watch/clip.mp4", "C:\\Watch\\"));
		SM_CHECK(!sm_watch_path_is_inside_folder("C:\\Watch\\Sub\\clip.mp4", "C:\\Watch"));
		SM_CHECK(!sm_watch_path_is_inside_folder("C:\\Other\\clip.mp4", "C:\\Watch"));
#else
		SM_CHECK(sm_watch_path_is_inside_folder("/watch/clip.mp4", "/watch"));
		SM_CHECK(sm_watch_path_is_inside_folder("/watch/clip.mp4", "/watch/"));
		SM_CHECK(!sm_watch_path_is_inside_folder("/watch/sub/clip.mp4", "/watch"));
		SM_CHECK(!sm_watch_path_is_inside_folder("/other/clip.mp4", "/watch"));
#endif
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

	// 18. Theme luminance detection & adaptive Dark/Light token palettes
	SM_CHECK(sm_theme_is_dark_luminance(0, 0, 0));
	SM_CHECK(sm_theme_is_dark_luminance(39, 42, 52));
	SM_CHECK(!sm_theme_is_dark_luminance(239, 241, 245));
	SM_CHECK(!sm_theme_is_dark_luminance(255, 255, 255));
	{
		const sm_theme_tokens_t dark_th = sm_theme_tokens_for_mode(true);
		const sm_theme_tokens_t light_th = sm_theme_tokens_for_mode(false);
		SM_CHECK(dark_th.is_dark);
		SM_CHECK(!light_th.is_dark);
		SM_CHECK(!dark_th.surface_card.empty());
		SM_CHECK(!light_th.surface_card.empty());
		SM_CHECK(dark_th.surface_card != light_th.surface_card);
		SM_CHECK(dark_th.text_primary != light_th.text_primary);
		SM_CHECK(!dark_th.pgm.empty() && !light_th.pgm.empty());
		SM_CHECK(!dark_th.accent.empty() && !light_th.accent.empty());
	}

	// 19. Contextual "-> Program" enablement across Studio Mode / Program combinations
	SM_CHECK(!sm_compute_send_program_enabled(false, false));
	SM_CHECK(!sm_compute_send_program_enabled(true, false));
	SM_CHECK(!sm_compute_send_program_enabled(true, true));
	SM_CHECK(sm_compute_send_program_enabled(false, true));

	// 20. Session Undo Stack: LIFO order, per-source isolation, depth cap=20, clear_source
	{
		sm_undo_stack_t stack;
		SM_CHECK(!stack.can_undo("src-a"));
		SM_CHECK(stack.depth("src-a") == 0);
		SM_CHECK(stack.peek_description("src-a").empty());

		sm_undo_entry_t popped;
		SM_CHECK(!stack.pop("src-a", &popped));

		sm_playlist_item_t b_item;
		b_item.id = "b1";
		b_item.title = "Source B Clip";
		stack.push("src-b", "B op", {b_item}, "b1");
		SM_CHECK(stack.depth("src-b") == 1);

		for (int i = 1; i <= 21; ++i) {
			sm_playlist_item_t it;
			it.id = "a" + std::to_string(i);
			it.title = "Item #" + std::to_string(i);
			stack.push("src-a", "op-" + std::to_string(i), {it}, it.id);
		}
		SM_CHECK(stack.can_undo("src-a"));
		SM_CHECK(stack.depth("src-a") == sm_undo_stack_t::kMaxDepthPerSource);
		SM_CHECK(stack.peek_description("src-a") == "op-21");

		// Popping 20 entries must yield op-21 down to op-2 (op-1 evicted by FIFO cap)
		for (int i = 21; i >= 2; --i) {
			SM_CHECK(stack.pop("src-a", &popped));
			SM_CHECK(popped.description == "op-" + std::to_string(i));
			SM_CHECK(popped.playlist.size() == 1);
			SM_CHECK(popped.playlist[0].id == "a" + std::to_string(i));
			SM_CHECK(popped.queued_next_item_id == "a" + std::to_string(i));
		}
		SM_CHECK(!stack.can_undo("src-a"));
		SM_CHECK(!stack.pop("src-a", &popped));

		// Source B remains intact when Source A is cleared/emptied
		SM_CHECK(stack.can_undo("src-b"));
		stack.clear_source("src-a");
		SM_CHECK(stack.can_undo("src-b"));
		SM_CHECK(stack.pop("src-b", &popped));
		SM_CHECK(popped.playlist.size() == 1 && popped.playlist[0].id == "b1");
		stack.clear_all();
		SM_CHECK(!stack.can_undo("src-b"));
	}

#if defined(SM_ENABLE_CUE_PREVIEW)
	// 21. Cue Preview adaptive 16:9 canvas height clamping (110..220 px, fallback 136 for <=0)
	SM_CHECK(sm_cue_compute_canvas_height_16_9(0) == 136);
	SM_CHECK(sm_cue_compute_canvas_height_16_9(100) == 110);
	SM_CHECK(sm_cue_compute_canvas_height_16_9(320) == 180);
	SM_CHECK(sm_cue_compute_canvas_height_16_9(600) == 220);
#endif

	// 22. Playlist row visible metadata suppression (omit default FIT line when empty)
	{
		sm_dock_appearance_t appear_all;
		appear_all.show_row_metadata = true;
		appear_all.show_color_tags = true;

		sm_dock_appearance_t appear_no_meta = appear_all;
		appear_no_meta.show_row_metadata = false;

		sm_dock_appearance_t appear_none;
		appear_none.show_row_metadata = false;
		appear_none.show_color_tags = false;

		sm_playlist_item_t base_item;
		base_item.id = "m1";
		base_item.title = "Default Clip";
		base_item.item_type = sm_item_type_t::SM_ITEM_VIDEO;
		base_item.scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
		base_item.end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
		base_item.speed_percent = 100;
		base_item.trim_in_ms = 0;
		base_item.trim_out_ms = 0;
		base_item.crossfade_ms = 0;
		base_item.loop = false;
		base_item.use_custom_overlay = false;
		base_item.stop_stream_on_end = false;
		base_item.target_scene_on_end.clear();
		base_item.note.clear();

		SM_CHECK(!sm_playlist_item_has_visible_metadata(base_item, appear_all));

		{
			sm_playlist_item_t with_note = base_item;
			with_note.note = "Open cold";
			SM_CHECK(sm_playlist_item_has_visible_metadata(with_note, appear_all));
			SM_CHECK(sm_playlist_item_has_visible_metadata(with_note, appear_no_meta));
			SM_CHECK(!sm_playlist_item_has_visible_metadata(with_note, appear_none));
		}

		auto check_meta_flag = [&](auto mutate_fn) -> bool {
			sm_playlist_item_t modified = base_item;
			mutate_fn(modified);
			return sm_playlist_item_has_visible_metadata(modified, appear_all) &&
			       !sm_playlist_item_has_visible_metadata(modified, appear_no_meta);
		};

		SM_CHECK(check_meta_flag(
			[](sm_playlist_item_t &it) { it.item_type = sm_item_type_t::SM_ITEM_IMAGE; }));
		SM_CHECK(check_meta_flag(
			[](sm_playlist_item_t &it) { it.scale_mode = sm_scale_mode_t::SM_SCALE_COVER; }));
		SM_CHECK(check_meta_flag(
			[](sm_playlist_item_t &it) { it.scale_mode = sm_scale_mode_t::SM_SCALE_STRETCH; }));
		SM_CHECK(check_meta_flag(
			[](sm_playlist_item_t &it) { it.end_behavior = sm_end_behavior_t::SM_END_CLEAR_SCREEN; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.target_scene_on_end = "Interview"; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.speed_percent = 125; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.trim_in_ms = 1000; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.trim_out_ms = 5000; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.crossfade_ms = 300; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.loop = true; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.use_custom_overlay = true; }));
		SM_CHECK(check_meta_flag([](sm_playlist_item_t &it) { it.stop_stream_on_end = true; }));
	}

	// 23. Accordion expansion toggle state transitions
	{
		// Clicking an item when none is expanded expands that item
		SM_CHECK(sm_accordion_next_expanded_id("", "item-1", false) == "item-1");

		// Clicking the currently expanded item collapses it
		SM_CHECK(sm_accordion_next_expanded_id("item-1", "item-1", false) == "");

		// Clicking a different item collapses previous and expands the new item
		SM_CHECK(sm_accordion_next_expanded_id("item-1", "item-2", false) == "item-2");

		// Multi-selection (Ctrl / Shift) always collapses drawer
		SM_CHECK(sm_accordion_next_expanded_id("item-1", "item-2", true) == "");
		SM_CHECK(sm_accordion_next_expanded_id("item-1", "item-1", true) == "");
		SM_CHECK(sm_accordion_next_expanded_id("", "item-1", true) == "");

		// Empty clicked ID collapses
		SM_CHECK(sm_accordion_next_expanded_id("item-1", "", false) == "");
		SM_CHECK(sm_accordion_next_expanded_id("", "", false) == "");
	}

	// 24. Expanded-card appearance settings JSON round-trip, legacy defaults, and presets
	{
		const sm_dock_appearance_t full = sm_dock_appearance_preset_full();
		SM_CHECK(full.expand_show_thumbnail);
		SM_CHECK(full.expand_full_title);
		SM_CHECK(!full.expand_show_tech_info);
		SM_CHECK(full.expand_show_timing_audio);
		SM_CHECK(full.expand_show_automations);
		SM_CHECK(full.expand_show_note);
		SM_CHECK(full.expand_show_filename);
		SM_CHECK(full.expand_show_queue_status);
		SM_CHECK(full.expand_hide_compact_meta);

		const sm_dock_appearance_t compact = sm_dock_appearance_preset_compact_live();
		SM_CHECK(!compact.expand_show_thumbnail);
		SM_CHECK(compact.expand_full_title);
		SM_CHECK(!compact.expand_show_tech_info);
		SM_CHECK(compact.expand_show_timing_audio);
		SM_CHECK(compact.expand_show_automations);
		SM_CHECK(compact.expand_show_note);
		SM_CHECK(!compact.expand_show_filename);
		SM_CHECK(!compact.expand_show_queue_status);
		SM_CHECK(compact.expand_hide_compact_meta);

		sm_global_config_t cfg_custom;
		cfg_custom.dock_appearance.expand_show_thumbnail = false;
		cfg_custom.dock_appearance.expand_full_title = false;
		cfg_custom.dock_appearance.expand_show_tech_info = false;
		cfg_custom.dock_appearance.expand_show_timing_audio = true;
		cfg_custom.dock_appearance.expand_show_automations = false;
		cfg_custom.dock_appearance.expand_show_note = true;
		cfg_custom.dock_appearance.expand_show_filename = false;
		cfg_custom.dock_appearance.expand_show_queue_status = false;
		cfg_custom.dock_appearance.expand_hide_compact_meta = false;

		const std::string json = sm_global_config_serialize_json(cfg_custom);
		sm_global_config_t parsed;
		SM_CHECK(sm_global_config_deserialize_json(json, &parsed));
		SM_CHECK(!parsed.dock_appearance.expand_show_thumbnail);
		SM_CHECK(!parsed.dock_appearance.expand_full_title);
		SM_CHECK(!parsed.dock_appearance.expand_show_tech_info);
		SM_CHECK(parsed.dock_appearance.expand_show_timing_audio);
		SM_CHECK(!parsed.dock_appearance.expand_show_automations);
		SM_CHECK(parsed.dock_appearance.expand_show_note);
		SM_CHECK(!parsed.dock_appearance.expand_show_filename);
		SM_CHECK(!parsed.dock_appearance.expand_show_queue_status);
		SM_CHECK(!parsed.dock_appearance.expand_hide_compact_meta);

		// Legacy JSON without dock_expand_* keys defaults all to true
		sm_global_config_t legacy;
		SM_CHECK(sm_global_config_deserialize_json("{\"drop_mode\": 0}", &legacy));
		SM_CHECK(legacy.dock_appearance.expand_show_thumbnail);
		SM_CHECK(legacy.dock_appearance.expand_full_title);
		SM_CHECK(!legacy.dock_appearance.expand_show_tech_info);
		SM_CHECK(legacy.dock_appearance.expand_show_timing_audio);
		SM_CHECK(legacy.dock_appearance.expand_show_automations);
		SM_CHECK(legacy.dock_appearance.expand_show_note);
		SM_CHECK(legacy.dock_appearance.expand_show_filename);
		SM_CHECK(legacy.dock_appearance.expand_show_queue_status);
		SM_CHECK(legacy.dock_appearance.expand_hide_compact_meta);
	}

	// 25. Probe disk-cache v2 metadata round-trip (width, height, fps_x100, cache_ver)
	{
		const std::filesystem::path probe_dir =
			std::filesystem::temp_directory_path() / "sm_probe_v2_meta_test";
		std::error_code pec;
		std::filesystem::remove_all(probe_dir, pec);
		const std::string dir_utf8 = sm_path_to_utf8(probe_dir);
		const std::string hkey = sm_probe_disk_cache_hash("C:\\Videos\\broadcast_clip.mp4");

		sm_probe_disk_meta_t wmeta;
		wmeta.file_size = 987654321ULL;
		wmeta.mtime_sec = 1700000123LL;
		wmeta.duration_ms = 65400LL;
		wmeta.video_width = 1920;
		wmeta.video_height = 1080;
		wmeta.fps_x100 = 2997;
		wmeta.cache_ver = 2;
		wmeta.last_access_sec = 1700000999LL;
		SM_CHECK(sm_probe_disk_cache_write_meta(dir_utf8, hkey, wmeta));

		sm_probe_disk_meta_t rmeta;
		SM_CHECK(sm_probe_disk_cache_read_meta(dir_utf8, hkey, rmeta));
		SM_CHECK(rmeta.file_size == wmeta.file_size);
		SM_CHECK(rmeta.mtime_sec == wmeta.mtime_sec);
		SM_CHECK(rmeta.duration_ms == wmeta.duration_ms);
		SM_CHECK(rmeta.video_width == 1920U);
		SM_CHECK(rmeta.video_height == 1080U);
		SM_CHECK(rmeta.fps_x100 == 2997U);
		SM_CHECK(rmeta.cache_ver == 2);
		std::filesystem::remove_all(probe_dir, pec);
	}

	// 26. Expanded-card pure formatting & modularity helpers
	{
		SM_CHECK(sm_format_media_tech_info(1920, 1080, 3000, false) == "1920\xC3\x97" "1080 \xC2\xB7 30 fps");
		SM_CHECK(sm_format_media_tech_info(1920, 1080, 2997, false) == "1920\xC3\x97" "1080 \xC2\xB7 29.97 fps");
		SM_CHECK(sm_format_media_tech_info(1280, 720, 2950, false) == "1280\xC3\x97" "720 \xC2\xB7 29.5 fps");
		SM_CHECK(sm_format_media_tech_info(1920, 1080, 3000, true) == "1920\xC3\x97" "1080");
		SM_CHECK(sm_format_media_tech_info(0, 0, 6000, false) == "60 fps");
		SM_CHECK(sm_format_media_tech_info(0, 0, 0, false).empty());

		// Filename shown only when renamed
		SM_CHECK(!sm_should_show_expanded_filename("intro", "C:\\Videos\\intro.mp4"));
		SM_CHECK(!sm_should_show_expanded_filename("INTRO", "C:\\Videos\\intro.mp4"));
		SM_CHECK(!sm_should_show_expanded_filename("intro.mp4", "C:\\Videos\\intro.mp4"));
		SM_CHECK(sm_should_show_expanded_filename("Abertura Jornal", "C:\\Videos\\intro.mp4"));
		SM_CHECK(!sm_should_show_expanded_filename("Abertura Jornal", ""));

		// Modularity helpers
		sm_dock_appearance_t only_thumb;
		only_thumb.expand_show_thumbnail = true;
		only_thumb.expand_show_tech_info = false;
		only_thumb.expand_show_timing_audio = false;
		only_thumb.expand_show_automations = false;
		only_thumb.expand_show_note = false;
		only_thumb.expand_show_filename = false;
		only_thumb.expand_show_queue_status = false;
		SM_CHECK(!sm_expanded_card_has_text_details(only_thumb));
		SM_CHECK(sm_expanded_card_has_any_details(only_thumb));

		sm_dock_appearance_t none_expanded = only_thumb;
		none_expanded.expand_show_thumbnail = false;
		SM_CHECK(!sm_expanded_card_has_text_details(none_expanded));
		SM_CHECK(!sm_expanded_card_has_any_details(none_expanded));
	}

	// 27. Dock tabs color_tag serialization & standalone drag-and-drop reorder
	{
		sm_global_config_t tab_cfg = sm_global_config_get();
		tab_cfg.dock_tabs.clear();

		sm_dock_tab_t t1;
		t1.id = "tab-1";
		t1.title = "Comerciais";
		t1.scene_name = "Cena 1";
		t1.source_uuid = "src-1";
		t1.block_id = "blk-1";
		t1.color_tag = sm_item_color_t::SM_COLOR_BLUE;

		sm_dock_tab_t t2;
		t2.id = "tab-2";
		t2.title = "Vinhetas";
		t2.scene_name = "Cena 1";
		t2.source_uuid = "src-1";
		t2.block_id = "blk-2";
		t2.color_tag = sm_item_color_t::SM_COLOR_GREEN;

		sm_dock_tab_t t3;
		t3.id = "tab-3";
		t3.title = "Jornal";
		t3.scene_name = "Cena 2";
		t3.source_uuid = "src-2";
		t3.color_tag = sm_item_color_t::SM_COLOR_AMBER;

		tab_cfg.dock_tabs = {t1, t2, t3};
		const std::string json = sm_global_config_serialize_json(tab_cfg);
		sm_global_config_t roundtrip;
		SM_CHECK(sm_global_config_deserialize_json(json, &roundtrip));
		SM_CHECK(roundtrip.dock_tabs.size() == 3);
		SM_CHECK(roundtrip.dock_tabs[0].color_tag == sm_item_color_t::SM_COLOR_BLUE);
		SM_CHECK(roundtrip.dock_tabs[1].color_tag == sm_item_color_t::SM_COLOR_GREEN);
		SM_CHECK(roundtrip.dock_tabs[2].color_tag == sm_item_color_t::SM_COLOR_AMBER);

		// Backward compatibility: omitted color_tag defaults to SM_COLOR_NONE
		const std::string legacy_tabs_json =
			"{\"dock_tabs\":[{\"id\":\"t-old\",\"title\":\"Antiga\",\"scene_name\":\"Cena\","
			"\"source_uuid\":\"u1\",\"block_id\":\"\"}]}";
		sm_global_config_t legacy_tabs;
		SM_CHECK(sm_global_config_deserialize_json(legacy_tabs_json, &legacy_tabs));
		SM_CHECK(legacy_tabs.dock_tabs.size() == 1);
		SM_CHECK(legacy_tabs.dock_tabs[0].color_tag == sm_item_color_t::SM_COLOR_NONE);

		// Reorder behavior: move right after target, move left before target, no-ops
		std::vector<sm_dock_tab_t> order = {t1, t2, t3};
		SM_CHECK(!sm_dock_tabs_reorder(&order, "tab-1", "tab-1", false));
		SM_CHECK(!sm_dock_tabs_reorder(&order, "tab-1", "missing", false));
		SM_CHECK(!sm_dock_tabs_reorder(&order, "tab-1", "tab-2", false)); // already right before tab-2
		SM_CHECK(sm_dock_tabs_reorder(&order, "tab-1", "tab-3", true));
		SM_CHECK(order[0].id == "tab-2" && order[1].id == "tab-3" && order[2].id == "tab-1");
		SM_CHECK(sm_dock_tabs_reorder(&order, "tab-1", "tab-2", false));
		SM_CHECK(order[0].id == "tab-1" && order[1].id == "tab-2" && order[2].id == "tab-3");
	}

	// 28. Overlay Dock order/pinned/collapsed helpers & global config JSON round-trip
	{
		sm_global_config_t ov_cfg = sm_global_config_get();
		ov_cfg.overlay_dock_order = {"ov-2", "ov-1", "ov-3"};
		ov_cfg.overlay_dock_pinned = {"ov-3"};
		ov_cfg.overlay_dock_collapsed = {"ov-1"};
		const std::string json = sm_global_config_serialize_json(ov_cfg);
		sm_global_config_t parsed;
		SM_CHECK(sm_global_config_deserialize_json(json, &parsed));
		SM_CHECK(parsed.overlay_dock_order.size() == 3);
		SM_CHECK(parsed.overlay_dock_order[0] == "ov-2" && parsed.overlay_dock_order[2] == "ov-3");
		SM_CHECK(parsed.overlay_dock_pinned.size() == 1 && parsed.overlay_dock_pinned[0] == "ov-3");
		SM_CHECK(parsed.overlay_dock_collapsed.size() == 1 && parsed.overlay_dock_collapsed[0] == "ov-1");

		// Legacy JSON without overlay_dock_* fields keeps empty defaults
		sm_global_config_t legacy;
		SM_CHECK(sm_global_config_deserialize_json("{\"drop_mode\":0}", &legacy));
		SM_CHECK(legacy.overlay_dock_order.empty());
		SM_CHECK(legacy.overlay_dock_pinned.empty());
		SM_CHECK(legacy.overlay_dock_collapsed.empty());

		// Toggle UUID on/off
		std::vector<std::string> set_list;
		SM_CHECK(sm_overlay_dock_toggle_uuid(&set_list, "ov-a"));
		SM_CHECK(sm_overlay_dock_contains_uuid(set_list, "ov-a"));
		SM_CHECK(!sm_overlay_dock_toggle_uuid(&set_list, "ov-a"));
		SM_CHECK(!sm_overlay_dock_contains_uuid(set_list, "ov-a"));

		// Sort puts pinned first, then respects saved order, then fallback index
		const std::vector<std::string> raw_uuids = {"u1", "u2", "u3", "u4"};
		std::vector<std::string> order = {"u3", "u1"};
		std::vector<std::string> pinned = {"u4"};
		const std::vector<size_t> sorted = sm_overlay_dock_sort_indices(raw_uuids, order, pinned);
		// Expected display order: u4 (pinned, idx 3), u3 (order 0, idx 2), u1 (order 1, idx 0), u2 (unlisted, idx 1)
		SM_CHECK(sorted.size() == 4);
		SM_CHECK(raw_uuids[sorted[0]] == "u4");
		SM_CHECK(raw_uuids[sorted[1]] == "u3");
		SM_CHECK(raw_uuids[sorted[2]] == "u1");
		SM_CHECK(raw_uuids[sorted[3]] == "u2");

		// Move within unpinned group: u1 up swaps with u3; moving pinned u4 out of boundary fails
		const std::vector<std::string> vis = {"u4", "u3", "u1", "u2"};
		SM_CHECK(!sm_overlay_dock_move_order(&order, vis, pinned, "u4", -1));
		SM_CHECK(!sm_overlay_dock_move_order(&order, vis, pinned, "u3", -1)); // top of unpinned group
		SM_CHECK(sm_overlay_dock_move_order(&order, vis, pinned, "u1", -1));
		const std::vector<size_t> sorted_after = sm_overlay_dock_sort_indices(raw_uuids, order, pinned);
		SM_CHECK(raw_uuids[sorted_after[0]] == "u4");
		SM_CHECK(raw_uuids[sorted_after[1]] == "u1");
		SM_CHECK(raw_uuids[sorted_after[2]] == "u3");
		SM_CHECK(raw_uuids[sorted_after[3]] == "u2");
	}

	// Global Overlays (DSK): scene exclusions, Scene Collection JSON round-trip & snapshot JSON
	{
		const std::vector<std::string> excl = {"Vinheta", "Câmera Estúdio", "Intervalo"};
		SM_CHECK(!sm_overlay_is_scene_excluded({}, "Vinheta"));
		SM_CHECK(!sm_overlay_is_scene_excluded(excl, ""));
		SM_CHECK(sm_overlay_is_scene_excluded(excl, "Vinheta"));
		SM_CHECK(sm_overlay_is_scene_excluded(excl, "Câmera Estúdio"));
		SM_CHECK(!sm_overlay_is_scene_excluded(excl, "Principal"));

		std::vector<sm_global_overlay_record_t> empty_recs;
		const std::string empty_json = sm_global_overlays_serialize_json(empty_recs);
		std::vector<sm_global_overlay_record_t> empty_parsed;
		SM_CHECK(sm_global_overlays_deserialize_json(empty_json, &empty_parsed));
		SM_CHECK(empty_parsed.empty());

		sm_global_overlay_record_t r1;
		r1.uuid = "glob-1";
		r1.name = "SM Plantão \"Ao Vivo\" \\ Studio";
		r1.template_id = "builtin_breaking_news";
		r1.audio_enabled = true;
		r1.visible = true;
		r1.excluded_scenes = {"Vinheta", "Câmera Estúdio"};

		sm_template_slot_data_t slot;
		slot.slot_key = "headline";
		slot.visible = true;
		slot.active_entry_id = "e1";
		sm_template_entry_t entry;
		entry.id = "e1";
		entry.label_override = "Última Hora";
		entry.values = {{"title", "Transmissão especial"}, {"subtitle", "Canal 1"}};
		slot.entries.push_back(entry);
		r1.template_data.links_enabled = false;
		r1.template_data.slot_list.push_back(slot);

		sm_global_overlay_record_t r2;
		r2.uuid = "glob-2";
		r2.name = "SM Placar";
		r2.template_id = "builtin_scoreboard";
		r2.audio_enabled = false;
		r2.visible = false;

		const std::string serialized = sm_global_overlays_serialize_json({r1, r2});
		std::vector<sm_global_overlay_record_t> parsed;
		SM_CHECK(sm_global_overlays_deserialize_json(serialized, &parsed));
		SM_CHECK(parsed.size() == 2);
		SM_CHECK(parsed[0].uuid == "glob-1");
		SM_CHECK(parsed[0].name == r1.name);
		SM_CHECK(parsed[0].template_id == "builtin_breaking_news");
		SM_CHECK(parsed[0].audio_enabled == true);
		SM_CHECK(parsed[0].visible == true);
		SM_CHECK(parsed[0].excluded_scenes.size() == 2);
		SM_CHECK(parsed[0].excluded_scenes[0] == "Vinheta");
		SM_CHECK(parsed[0].excluded_scenes[1] == "Câmera Estúdio");
		SM_CHECK(parsed[0].template_data.links_enabled == false);
		SM_CHECK(parsed[0].template_data.slot_list.size() == 1);
		SM_CHECK(parsed[0].template_data.slot_list[0].slot_key == "headline");
		SM_CHECK(parsed[0].template_data.slot_list[0].visible == true);
		SM_CHECK(parsed[0].template_data.slot_list[0].active_entry_id == "e1");
		SM_CHECK(parsed[0].template_data.slot_list[0].entries.size() == 1);
		SM_CHECK(parsed[0].template_data.slot_list[0].entries[0].label_override == "Última Hora");

		SM_CHECK(parsed[1].uuid == "glob-2");
		SM_CHECK(parsed[1].name == "SM Placar");
		SM_CHECK(parsed[1].audio_enabled == false);
		SM_CHECK(parsed[1].visible == false);
		SM_CHECK(parsed[1].excluded_scenes.empty());

		std::vector<sm_global_overlay_record_t> bad_out;
		SM_CHECK(!sm_global_overlays_deserialize_json("{not valid json", &bad_out));
		SM_CHECK(!sm_global_overlays_deserialize_json("{\"version\":1}", &bad_out));
		SM_CHECK(!sm_global_overlays_deserialize_json(serialized, nullptr));

		sm_overlay_source_snapshot_t snap;
		snap.found = true;
		snap.uuid = "glob-1";
		snap.source_name = "SM Plantão";
		snap.is_global = true;
		snap.suppressed_by_scene = true;
		snap.excluded_scenes = {"Vinheta", "Intervalo"};
		const std::string snap_json = sm_overlay_snapshot_to_json(snap, {});
		SM_CHECK(snap_json.find("\"isGlobal\":true") != std::string::npos);
		SM_CHECK(snap_json.find("\"suppressedByScene\":true") != std::string::npos);
		SM_CHECK(snap_json.find("\"excludedScenes\":[\"Vinheta\",\"Intervalo\"]") != std::string::npos);
	}

	std::error_code ec;
	std::filesystem::remove(cfg_path, ec);

	std::cout << "[PASS] dragdrop-tests\n";
	return 0;
}
