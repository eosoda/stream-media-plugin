/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"
#include "websocket/websocket-api.h"

#include <string>
#include <vector>

namespace sm {

struct sm_dock_target_t {
	std::string scene_name;  // Empty = follow active/editable OBS scene
	std::string source_uuid; // Empty = first StreamMedia source in target scene
};

struct sm_scene_source_entry_t {
	std::string source_uuid;
	std::string source_name;
};

struct sm_add_videos_result_t {
	int added_count = 0;
	int duplicate_count = 0;
	std::vector<std::string> duplicate_paths;
};

struct sm_scene_dock_snapshot_t {
	std::string scene_name;
	bool has_source = false;
	bool in_program = false;
	bool in_preview = false;
	std::string source_uuid;
	std::string source_name;
	std::string active_item_id;
	std::string queued_next_item_id;
	std::string resolved_next_item_id;
	std::string resolved_next_title;
	bool has_configured_overlay = false;
	bool sequential_playback = false;
	bool playlist_loop = false;
	bool stop_stream_on_playlist_end = false;
	sm_stop_stream_target_t playlist_stop_stream_target;
	bool watch_folder_enabled = false;
	std::string watch_folder_path;
	bool watch_folder_include_images = true;
	bool watch_folder_auto_remove_missing = false;
	sm_source_role_t source_role = sm_source_role_t::SM_ROLE_CUSTOM;
	bool isolate_blocks = true;
	sm_scene_leave_action_t scene_leave_action = sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL;
	sm_duplicate_policy_t duplicate_policy = sm_duplicate_policy_t::SM_DUP_ASK;
	sm_scale_mode_t default_item_scale = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t default_item_end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	int default_item_crossfade_ms = 0;
	sm_transition_type_t default_item_transition = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	std::string default_item_target_scene;
	std::string active_block_id;
	float audio_peak_level = 0.0f;
	sm_audio_monitoring_t audio_monitoring = sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF;
	bool source_muted = false;
	bool studio_mode_active = false;
	sm_video_status_t media;
	sm_browser_status_t overlay;
	sm_browser_settings_t base_browser;
	uint64_t playlist_revision = 0;
	std::vector<sm_playlist_item_t> playlist;
};

// Lightweight 10 Hz playback polling payload (avoids deep-copying playlist/templates)
struct sm_playback_poll_t {
	bool has_source = false;
	bool in_program = false;
	bool in_preview = false;
	bool studio_mode_active = false;
	bool has_configured_overlay = false;
	bool source_muted = false;
	bool overlay_is_lit = false;
	float audio_peak_level = 0.0f;
	uint64_t playlist_revision = 0;
	size_t playlist_size = 0;
	int64_t active_cue_remaining_ms = 0;
	std::string scene_name;
	std::string source_uuid;
	std::string active_item_id;
	std::string active_item_title;
	std::string active_block_id;
	std::string queued_next_item_id;
	std::string resolved_next_item_id;
	std::string resolved_next_title;
	sm_video_status_t media;
	sm_browser_status_t overlay;
};

void sm_register_source();
void sm_refresh_drop_ui_callback_set(void (*cb)());

struct sm_source_profile_t {
	std::string source_name;
	sm_source_role_t source_role = sm_source_role_t::SM_ROLE_CUSTOM;
	bool sequential_playback = false;
	bool playlist_loop = false;
	bool isolate_blocks = true;
	sm_scene_leave_action_t scene_leave_action = sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL;
	sm_duplicate_policy_t duplicate_policy = sm_duplicate_policy_t::SM_DUP_ASK;
	sm_scale_mode_t default_item_scale = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t default_item_end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	int default_item_crossfade_ms = 0;
	sm_transition_type_t default_item_transition = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	std::string default_item_target_scene;
	bool stop_stream_on_playlist_end = false;
	sm_stop_stream_target_t playlist_stop_stream_target;
	bool update_watch_folder = false;
	bool watch_folder_enabled = false;
	std::string watch_folder_path;
	bool watch_folder_include_images = true;
	bool watch_folder_auto_remove_missing = false;
	bool update_browser = false;
	sm_browser_settings_t browser;
	bool apply_defaults_to_existing = false;
};

struct sm_source_tally_info_t {
	bool exists = false;
	bool in_program = false;
	bool in_preview = false;
	bool is_playing = false;
	std::string source_name;
	std::string active_block_id;
};

// Scene & source discovery for the Dock target selector & Tabs
std::string sm_get_active_scene_name();
std::vector<std::string> sm_list_scenes_with_stream_media();
std::vector<sm_scene_source_entry_t> sm_scene_list_stream_media_sources(const std::string &scene_name);
sm_source_tally_info_t sm_query_source_tally(const std::string &source_uuid);
std::string sm_create_named_source_in_scene(const std::string &scene_name, const std::string &source_name,
					    sm_source_role_t role);

// Target-aware orchestration helpers for the StreamMedia Dock
sm_scene_dock_snapshot_t sm_target_get_snapshot(const sm_dock_target_t &target);
sm_playback_poll_t sm_target_get_playback_poll(const sm_dock_target_t &target);
bool sm_target_ensure_source(const sm_dock_target_t &target);
sm_add_videos_result_t sm_target_add_videos_ex(const sm_dock_target_t &target,
					       const std::vector<std::string> &file_paths, bool play_immediately);
sm_add_videos_result_t sm_target_add_videos_to_block(const sm_dock_target_t &target,
						     const std::vector<std::string> &file_paths, bool play_immediately,
						     bool allow_duplicates, const std::string &target_block_id = "");
bool sm_target_update_source_profile(const sm_dock_target_t &target, const sm_source_profile_t &profile);
bool sm_target_duplicate_item(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_duplicate_block(const sm_dock_target_t &target, const std::string &block_id);
bool sm_target_rename_item(const sm_dock_target_t &target, const std::string &item_id, const std::string &new_title);
bool sm_target_play_block(const sm_dock_target_t &target, const std::string &block_id);
bool sm_target_play_block_to_program(const sm_dock_target_t &target, const std::string &block_id);
bool sm_target_insert_block_from_template(const sm_dock_target_t &target, const sm_block_template_t &tpl,
					  const std::string &override_title = "");
bool sm_target_add_videos(const sm_dock_target_t &target, const std::vector<std::string> &file_paths,
			  bool play_immediately);
bool sm_target_upsert_item(const sm_dock_target_t &target, const sm_playlist_item_t &item, bool play_now);
struct sm_batch_item_patch_t {
	bool set_volume = false;
	double volume_percent = 100.0;
	bool set_scale_mode = false;
	sm_scale_mode_t scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	bool set_end_behavior = false;
	sm_end_behavior_t end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	bool set_crossfade = false;
	int crossfade_ms = 0;
	bool set_transition_type = false;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	bool set_speed_percent = false;
	int speed_percent = 100;
	bool set_target_scene = false;
	std::string target_scene_on_end;
	bool set_color_tag = false;
	sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_NONE;
	bool set_note = false;
	std::string note;
	bool set_played = false;
	bool played = false;
};

bool sm_target_remove_item(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_remove_items(const sm_dock_target_t &target, const std::vector<std::string> &item_ids);
bool sm_target_batch_update_items(const sm_dock_target_t &target, const std::vector<std::string> &item_ids,
				  const sm_batch_item_patch_t &patch);
bool sm_target_set_item_played(const sm_dock_target_t &target, const std::string &item_id, bool played);
bool sm_target_reset_played_items(const sm_dock_target_t &target);
bool sm_target_reset_block_played_items(const sm_dock_target_t &target, const std::string &block_id);
bool sm_target_set_queued_next_item(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_insert_header_item(const sm_dock_target_t &target, const std::string &title, sm_item_color_t color,
				  int insert_index = -1);
bool sm_target_toggle_header_collapsed(const sm_dock_target_t &target, const std::string &item_id);
int sm_target_relocate_items_batch(const sm_dock_target_t &target, const std::vector<sm_relocate_match_t> &matches);
bool sm_target_set_watch_folder(const sm_dock_target_t &target, bool enabled, const std::string &folder_path,
				bool include_images, bool auto_remove_missing);
bool sm_target_move_item(const sm_dock_target_t &target, const std::string &item_id, int direction);
bool sm_target_reorder_item(const sm_dock_target_t &target, const std::string &item_id, int target_index);
bool sm_target_move_items_to_block(const sm_dock_target_t &target, const std::vector<std::string> &item_ids,
				   const std::string &target_block_id);
bool sm_target_clear_playlist(const sm_dock_target_t &target);
bool sm_target_play_item(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_play_item_by_index(const sm_dock_target_t &target, int index);
bool sm_target_play_item_to_program(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_send_to_program(const sm_dock_target_t &target);
bool sm_target_next_item(const sm_dock_target_t &target);
bool sm_target_previous_item(const sm_dock_target_t &target);
bool sm_target_play_pause_toggle(const sm_dock_target_t &target);
bool sm_target_stop(const sm_dock_target_t &target);
bool sm_target_restart(const sm_dock_target_t &target);
bool sm_target_seek(const sm_dock_target_t &target, int64_t position_ms);
bool sm_target_set_volume(const sm_dock_target_t &target, double volume_percent);
bool sm_target_set_muted(const sm_dock_target_t &target, bool muted);
bool sm_target_set_audio_monitoring(const sm_dock_target_t &target, sm_audio_monitoring_t mode);
bool sm_target_restore_playlist(const sm_dock_target_t &target, const std::vector<sm_playlist_item_t> &playlist,
				const std::string &queued_next_item_id);
bool sm_target_set_overlay_visible(const sm_dock_target_t &target, bool visible);
bool sm_target_toggle_overlay_visible(const sm_dock_target_t &target);
bool sm_target_reload_overlay(const sm_dock_target_t &target);
std::vector<sm_overlay_template_def_t> sm_get_all_overlay_templates();
std::string sm_get_builtin_templates_dir_utf8();
std::string sm_get_user_templates_dir_utf8();
int sm_reload_sources_using_template(const std::string &template_id);
bool sm_target_set_source_overlay_template(const sm_dock_target_t &target, sm_overlay_mode_t mode,
					   const std::string &template_id);
bool sm_target_click_template_entry(const sm_dock_target_t &target, const std::string &item_id,
				    const std::string &slot_key, const std::string &entry_id,
				    bool respect_links = true, bool allow_toggle_off = true);
bool sm_target_set_template_links_enabled(const sm_dock_target_t &target, const std::string &item_id, bool enabled);
bool sm_target_clear_template_overlay(const sm_dock_target_t &target, const std::string &item_id,
				      const std::string &optional_slot_key = "");
bool sm_target_show_template_overlay(const sm_dock_target_t &target, const std::string &item_id);
bool sm_target_toggle_overlay_smart(const sm_dock_target_t &target);
bool sm_target_play_item_at(const sm_dock_target_t &target, const std::string &item_id, int64_t start_ms,
			    bool to_program);
bool sm_target_set_playlist_modes(const sm_dock_target_t &target, bool has_sequential, bool sequential, bool has_loop,
				  bool playlist_loop);
bool sm_target_set_stop_stream_on_playlist_end(const sm_dock_target_t &target, bool enabled);
bool sm_target_relocate_item_file(const sm_dock_target_t &target, const std::string &item_id,
				  const std::string &new_file_path);
bool sm_target_export_playlist(const sm_dock_target_t &target, const std::string &file_path);
sm_portable_package_result_t sm_target_export_portable_package(const sm_dock_target_t &target,
							       const std::string &dest_dir_utf8);
bool sm_target_import_playlist(const sm_dock_target_t &target, const std::string &file_path, bool append);

// Active-scene orchestration helpers (Hotkeys and Preview Drop Handler)
sm_scene_dock_snapshot_t sm_active_scene_get_snapshot();
sm_add_videos_result_t sm_active_scene_add_videos_ex(const std::vector<std::string> &file_paths, bool play_immediately);
bool sm_active_scene_add_videos(const std::vector<std::string> &file_paths, bool play_immediately);
bool sm_active_scene_upsert_item(const sm_playlist_item_t &item, bool play_now);
bool sm_active_scene_remove_item(const std::string &item_id);
bool sm_active_scene_move_item(const std::string &item_id, int direction);
bool sm_active_scene_clear_playlist();
bool sm_active_scene_play_item(const std::string &item_id);
bool sm_active_scene_play_item_by_index(int index);
bool sm_active_scene_play_item_by_index_to_program(int index);
bool sm_active_scene_play_item_to_program(const std::string &item_id);
bool sm_active_scene_send_to_program();
bool sm_active_scene_next_item();
bool sm_active_scene_previous_item();
bool sm_active_scene_play_pause_toggle();
bool sm_active_scene_stop();
bool sm_active_scene_restart();
bool sm_active_scene_seek(int64_t position_ms);
bool sm_active_scene_set_volume(double volume_percent);
bool sm_active_scene_set_audio_monitoring(sm_audio_monitoring_t mode);
bool sm_active_scene_set_overlay_visible(bool visible);
bool sm_active_scene_toggle_overlay_visible();
bool sm_active_scene_reload_overlay();
bool sm_active_scene_set_playlist_modes(bool has_sequential, bool sequential, bool has_loop, bool playlist_loop);
bool sm_active_scene_relocate_item_file(const std::string &item_id, const std::string &new_file_path);
bool sm_active_scene_export_playlist(const std::string &file_path);
bool sm_active_scene_import_playlist(const std::string &file_path, bool append);

// Active-scene GC / Overlay hotkey helpers
bool sm_active_scene_toggle_gc_slot_by_index(int slot_index);
bool sm_active_scene_clear_gc_overlay();
bool sm_active_scene_toggle_gc_links();

} // namespace sm
