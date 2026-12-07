/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "overlay/overlay-template.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

inline constexpr const char *SM_SOURCE_ID = "stream_media";
inline constexpr const char *SM_SOURCE_DISPLAY_NAME = "StreamMedia";
inline constexpr const char *SM_DOCK_TITLE = "SM Media";
inline constexpr const char *SM_VENDOR_NAME = "stream_media";
inline constexpr const char *SM_DOCK_ID = "stream_media_dock";
inline constexpr const char *SM_TARGET_SCENE_PREVIOUS = "__previous_scene__";

inline constexpr uint32_t SM_DEFAULT_CANVAS_WIDTH = 1920;
inline constexpr uint32_t SM_DEFAULT_CANVAS_HEIGHT = 1080;

enum class sm_scale_mode_t : int {
	SM_SCALE_FIT = 0,
	SM_SCALE_COVER = 1,
	SM_SCALE_STRETCH = 2,
};

enum class sm_end_behavior_t : int {
	SM_END_FREEZE_LAST_FRAME = 0,
	SM_END_CLEAR_SCREEN = 1,
};

enum class sm_drop_mode_t : int {
	SM_DROP_MODE_STREAM_MEDIA_DEFAULT = 0,
	SM_DROP_MODE_PRESERVE_OBS = 1,
	SM_DROP_MODE_ASK = 2,
};

enum class sm_preview_drop_action_t : int {
	SM_PREVIEW_DROP_ADD_AND_PLAY = 0,
	SM_PREVIEW_DROP_ADD_ONLY = 1,
};

enum class sm_audio_monitoring_t : int {
	SM_AUDIO_MONITOR_OFF = 0,
	SM_AUDIO_MONITOR_ONLY = 1,
	SM_AUDIO_MONITOR_AND_OUTPUT = 2,
};

enum class sm_dock_density_t : int {
	SM_DOCK_DENSITY_COMFORTABLE = 0,
	SM_DOCK_DENSITY_COMPACT = 1,
};

enum class sm_item_color_t : int {
	SM_COLOR_NONE = 0,
	SM_COLOR_BLUE = 1,   // Matéria
	SM_COLOR_PURPLE = 2, // Vinheta
	SM_COLOR_RED = 3,    // Comercial
	SM_COLOR_GREEN = 4,  // Ao Vivo / Link
	SM_COLOR_AMBER = 5,  // Destaque
};

enum class sm_item_type_t : int {
	SM_ITEM_VIDEO = 0,
	SM_ITEM_IMAGE = 1,
	SM_ITEM_HEADER = 2,
};

enum class sm_transition_type_t : int {
	SM_TRANSITION_CROSSFADE = 0,
	SM_TRANSITION_DIP_TO_BLACK = 1,
	SM_TRANSITION_SLIDE_LEFT = 2,
	SM_TRANSITION_WIPE_LEFT = 3,
};

// v1.4.0 Multi-Source Profiles, Executable Blocks & Dock Tabs
enum class sm_scene_leave_action_t : int {
	SM_SCENE_LEAVE_INHERIT_GLOBAL = 0,
	SM_SCENE_LEAVE_STOP = 1,
	SM_SCENE_LEAVE_PAUSE = 2,
	SM_SCENE_LEAVE_CONTINUE = 3,
};

enum class sm_duplicate_policy_t : int {
	SM_DUP_ASK = 0,
	SM_DUP_BLOCK = 1,
	SM_DUP_ALLOW = 2,
};

enum class sm_source_role_t : int {
	SM_ROLE_CUSTOM = 0,
	SM_ROLE_INDIVIDUAL = 1, // e.g. Matérias (single play, no auto-sequential)
	SM_ROLE_SEQUENCES = 2,  // e.g. Intervalos (isolated block sequences)
};

enum class sm_block_end_action_t : int {
	SM_BLOCK_END_STOP = 0,
	SM_BLOCK_END_LOOP_BLOCK = 1,
	SM_BLOCK_END_CUE_FIRST_ITEM = 2,
	SM_BLOCK_END_PLAY_FIRST_ONCE = 3,
	SM_BLOCK_END_SWITCH_SCENE = 4,
	SM_BLOCK_END_PLAY_TARGET = 5,
	SM_BLOCK_END_STOP_STREAM = 6,
};

enum class sm_dock_mode_t : int {
	SM_DOCK_MODE_AUTO = 0,
	SM_DOCK_MODE_FIXED = 1,
	SM_DOCK_MODE_TABS = 2,
};

enum class sm_audio_norm_mode_t : int {
	SM_AUDIO_NORM_INHERIT = 0,
	SM_AUDIO_NORM_FORCE_ON = 1,
	SM_AUDIO_NORM_FORCE_OFF = 2,
};

enum class sm_stop_stream_scope_t : int {
	SM_STOP_STREAM_INHERIT_GLOBAL = 0,
	SM_STOP_STREAM_ALL_ACTIVE = 1,
	SM_STOP_STREAM_OBS_MAIN_ONLY = 2,
	SM_STOP_STREAM_MULTISTREAM_ONLY = 3,
	SM_STOP_STREAM_SPECIFIC_TARGETS = 4,
};

inline constexpr const char *SM_STREAM_TARGET_OBS_MAIN = "__obs_main__";

struct sm_stop_stream_target_t {
	sm_stop_stream_scope_t scope = sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL;
	std::vector<std::string> targets;
};

struct sm_video_settings_t {
	std::string file_path;
	sm_item_type_t item_type = sm_item_type_t::SM_ITEM_VIDEO;
	int64_t still_duration_ms = 0; // 0 = manual/infinite for SM_ITEM_IMAGE
	int speed_percent = 100;       // 50..200 for SM_ITEM_VIDEO
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	bool autoplay = false;
	bool loop = false;
	double volume_percent = 100.0;
	sm_scale_mode_t scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	bool restart_on_activate = false;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int crossfade_ms = 0;
	sm_audio_monitoring_t audio_monitoring = sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF;
	double audio_gain_db = 0.0;
	sm_audio_norm_mode_t audio_norm_mode = sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT;
	int audio_fade_out_ms = -1; // -1 = inherit global, 0..2000 ms
};

struct sm_browser_settings_t {
	bool enabled = true;
	sm_overlay_mode_t overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
	std::string template_id;
	sm_template_data_t template_data;
	bool is_local_file = false;
	std::string url;
	std::string local_file;
	bool auto_resolution = true;
	uint32_t width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t height = SM_DEFAULT_CANVAS_HEIGHT;
	bool transparent = true;
	int fps = 30;
	bool visible = true;
	bool audio_enabled = false;
};

struct sm_automation_settings_t {
	bool stop_stream_on_video_end = false;
	sm_drop_mode_t drop_mode = sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT;
	bool prefer_stream_media = true;
	bool safety_strict_mode = true;
};

struct sm_playlist_item_t {
	std::string id;
	std::string title;
	std::string file_path;
	double volume_percent = 100.0;
	bool loop = false;
	sm_scale_mode_t scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	bool stop_stream_on_end = false;

	// Eixo 1 & 2: Trim, Crossfade, Troca de Cena e Cue Point
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int crossfade_ms = 0;
	std::string target_scene_on_end;
	int64_t cue_remaining_ms = 0;
	bool cue_show_overlay = false;

	// Optional per-video Browser Layer / Overlay Template override
	bool use_custom_overlay = false;
	bool overlay_visible = true;
	bool overlay_is_local_file = false;
	std::string overlay_url;
	std::string overlay_local_file;
	sm_item_overlay_mode_t overlay_mode = sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
	std::string overlay_template_id;
	sm_template_data_t overlay_template_data;

	// v1.2.5 Broadcast Rundown Pro fields
	bool played = false;
	sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_NONE;
	std::string note;

	// v1.3.0 Playout, Images/Stills, GPU Transitions & Speed
	sm_item_type_t item_type = sm_item_type_t::SM_ITEM_VIDEO;
	bool header_collapsed = false;
	int64_t still_duration_ms = 0;
	int speed_percent = 100;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;

	// v1.4.0 Executable Block / Sequence fields (used when item_type == SM_ITEM_HEADER)
	sm_block_end_action_t block_end_action = sm_block_end_action_t::SM_BLOCK_END_STOP;
	sm_end_behavior_t block_end_screen = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	std::string block_end_target_scene;
	std::string block_end_target_id;
	bool block_sequential = true;

	// v1.7.0 Broadcast Audio per-item controls
	double audio_gain_db = 0.0;
	sm_audio_norm_mode_t audio_norm_mode = sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT;
	int audio_fade_out_ms = -1; // -1 = inherit global, 0..2000 ms

	// v1.7.3 Per-item / per-block Stop Stream target override
	sm_stop_stream_target_t stop_stream_target;
};

struct sm_source_settings_t {
	std::string instance_uuid;
	sm_video_settings_t video;
	sm_browser_settings_t browser;
	sm_automation_settings_t automation;

	std::vector<sm_playlist_item_t> playlist;
	std::string active_item_id;
	std::string queued_next_item_id;
	bool sequential_playback = false;
	bool playlist_loop = false;

	// v1.3.0 Per-source Watch Folder (safe: auto_remove_missing defaults false)
	bool watch_folder_enabled = false;
	std::string watch_folder_path;
	bool watch_folder_include_images = true;
	bool watch_folder_auto_remove_missing = false;

	// v1.4.0 Per-source Profile & Defaults
	sm_source_role_t source_role = sm_source_role_t::SM_ROLE_CUSTOM;
	bool isolate_blocks = true;
	sm_scene_leave_action_t scene_leave_action = sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL;
	sm_duplicate_policy_t duplicate_policy = sm_duplicate_policy_t::SM_DUP_ASK;
	sm_scale_mode_t default_item_scale = sm_scale_mode_t::SM_SCALE_FIT;
	sm_end_behavior_t default_item_end_behavior = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	int default_item_crossfade_ms = 0;
	sm_transition_type_t default_item_transition = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	std::string default_item_target_scene;

	// v1.7.3 Stop Stream on playlist/last playable item end (per-source)
	bool stop_stream_on_playlist_end = false;
	sm_stop_stream_target_t playlist_stop_stream_target;
};

struct sm_dock_tab_t {
	std::string id;
	std::string title;
	std::string scene_name;
	std::string source_uuid;
	std::string block_id; // Optional: filter & target a specific SM_ITEM_HEADER block
	sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_NONE;
};

struct sm_block_template_t {
	std::string id;
	std::string name;
	sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_BLUE;
	sm_block_end_action_t block_end_action = sm_block_end_action_t::SM_BLOCK_END_STOP;
	sm_end_behavior_t block_end_screen = sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	std::string block_end_target_scene;
	bool block_sequential = true;
	std::vector<sm_playlist_item_t> items;
};

struct sm_dock_appearance_t {
	sm_dock_density_t density = sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE;
	bool show_player_card = true;
	bool show_send_program_btn = true;
	bool show_volume_row = true;
	bool show_overlay_row = true;
	bool show_vu_meter = true;
	bool show_countdown = true;
	bool show_list_modes = true;
	bool show_search_bar = true;
	bool show_import_export = true;
	bool show_row_index = true;
	bool show_row_pgm_btn = true;
	bool show_row_metadata = true;
	bool show_cue_preview = true;
	bool show_row_duration = true;
	bool show_rundown_footer = true;
	bool show_row_thumbnails = true;
	bool show_played_state = true;
	bool show_color_tags = true;
	bool show_row_actions_on_hover = true;
	bool show_next_indicator = true;

	// Granular expanded-card details (shown when clicking a playlist item)
	bool expand_show_thumbnail = true;
	bool expand_full_title = true;
	bool expand_show_tech_info = false;
	bool expand_show_timing_audio = true;
	bool expand_show_automations = true;
	bool expand_show_note = true;
	bool expand_show_filename = true;
	bool expand_show_queue_status = true;
	bool expand_hide_compact_meta = true;
	bool expand_show_overlay_controls = true;
};

struct sm_global_config_t {
	sm_drop_mode_t drop_mode = sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT;
	sm_preview_drop_action_t preview_drop_action = sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY;
	bool prefer_stream_media = true;
	bool safety_strict_mode = true;
	bool confirm_destructive_actions = true;
	bool stop_on_scene_leave = true;
	bool preload_next_video = true;
	bool dock_keyboard_shortcuts = true;
	bool hotkey_play_to_program = false;
	int countdown_warn_sec = 15;
	int countdown_critical_sec = 5;
	bool audio_anti_pop_enabled = true;
	int audio_anti_pop_ms = 120;
	bool audio_forward_browser = true;
	bool audio_normalize_enabled = false;
	double audio_target_lufs = -16.0;
	double audio_max_gain_db = 12.0;
	int audio_fade_out_ms = 250;
	int cue_preview_volume = 100;
	sm_dock_appearance_t dock_appearance;
	std::string dock_scene_name;
	std::string dock_source_uuid;

	// v1.4.0 Dock Mode, Pinned Tabs & Reusable Block Templates
	sm_dock_mode_t dock_mode = sm_dock_mode_t::SM_DOCK_MODE_AUTO;
	bool dock_tabs_include_auto = true;
	std::string dock_active_tab_id;
	std::vector<sm_dock_tab_t> dock_tabs;
	std::vector<sm_block_template_t> block_templates;
	std::vector<sm_overlay_template_def_t> overlay_templates;
	bool overlay_auto_link_on_create = false;
	std::vector<std::string> overlay_dock_order;
	std::vector<std::string> overlay_dock_pinned;
	std::vector<std::string> overlay_dock_collapsed;

	// v1.7.3 Global default Stop Stream scope (OBS default + Multistream)
	sm_stop_stream_target_t stop_stream_default_target{sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE, {}};
};

inline std::filesystem::path sm_path_from_utf8(const std::string &utf8)
{
	return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

inline std::string sm_path_to_utf8(const std::filesystem::path &p)
{
	const std::u8string u8 = p.u8string();
	return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

std::string sm_generate_uuid();
const char *sm_scale_mode_to_string(sm_scale_mode_t mode);
sm_scale_mode_t sm_scale_mode_from_int(int value);
sm_scale_mode_t sm_scale_mode_from_string(const std::string &value);

const char *sm_end_behavior_to_string(sm_end_behavior_t behavior);
sm_end_behavior_t sm_end_behavior_from_int(int value);
sm_end_behavior_t sm_end_behavior_from_string(const std::string &value);

const char *sm_drop_mode_to_string(sm_drop_mode_t mode);
sm_drop_mode_t sm_drop_mode_from_int(int value);

sm_preview_drop_action_t sm_preview_drop_action_from_int(int value);
sm_audio_monitoring_t sm_audio_monitoring_from_int(int value);
sm_dock_density_t sm_dock_density_from_int(int value);
sm_item_color_t sm_item_color_from_int(int value);
const char *sm_item_color_hex(sm_item_color_t color);
sm_item_type_t sm_item_type_from_int(int value);
const char *sm_item_type_to_string(sm_item_type_t type);
sm_transition_type_t sm_transition_type_from_int(int value);
sm_transition_type_t sm_transition_type_from_string(const std::string &value);
const char *sm_transition_type_to_string(sm_transition_type_t type);
bool sm_is_supported_image_extension(const std::string &file_path);

sm_scene_leave_action_t sm_scene_leave_action_from_int(int value);
sm_duplicate_policy_t sm_duplicate_policy_from_int(int value);
sm_source_role_t sm_source_role_from_int(int value);
sm_block_end_action_t sm_block_end_action_from_int(int value);
const char *sm_block_end_action_to_string(sm_block_end_action_t action);
sm_dock_mode_t sm_dock_mode_from_int(int value);
bool sm_dock_tabs_reorder(std::vector<sm_dock_tab_t> *tabs, const std::string &dragged_id, const std::string &target_id,
			  bool insert_after);
bool sm_overlay_dock_contains_uuid(const std::vector<std::string> &list, const std::string &uuid);
bool sm_overlay_dock_toggle_uuid(std::vector<std::string> *list, const std::string &uuid);
std::vector<size_t> sm_overlay_dock_sort_indices(const std::vector<std::string> &uuids,
						 const std::vector<std::string> &order,
						 const std::vector<std::string> &pinned);
bool sm_overlay_dock_move_order(std::vector<std::string> *order, const std::vector<std::string> &visible_ordered_uuids,
				const std::vector<std::string> &pinned, const std::string &uuid, int delta);
sm_audio_norm_mode_t sm_audio_norm_mode_from_int(int value);
sm_stop_stream_scope_t sm_stop_stream_scope_from_int(int value);
void sm_resolve_item_audio_policy(const sm_playlist_item_t &item, const sm_global_config_t &gcfg, double *out_gain_db,
				  bool *out_norm_enabled, double *out_target_lufs, double *out_max_gain_db,
				  int *out_fade_out_ms);

struct sm_block_range_t {
	int header_index = -1; // -1 if item is above the first SM_ITEM_HEADER
	int start_index = 0;   // first playable candidate index inside range
	int end_index = 0;     // exclusive end index
};

struct sm_unique_media_entry_t {
	std::string file_path;
	std::string title;
	sm_item_type_t item_type = sm_item_type_t::SM_ITEM_VIDEO;
	int occurrence_count = 0;
};

struct sm_occurrence_info_t {
	int occurrence_index = 0; // 1-based ordinal among occurrences of same file
	int total_occurrences = 0;
};

sm_block_range_t sm_playlist_find_block_range(const std::vector<sm_playlist_item_t> &items, int item_index);
int sm_playlist_find_block_index_by_id(const std::vector<sm_playlist_item_t> &items, const std::string &block_id);
int sm_playlist_find_next_in_block(const std::vector<sm_playlist_item_t> &items, int current_index,
				   bool isolate_blocks, bool sequential_playback, bool playlist_loop,
				   const std::function<bool(const std::string &)> &file_valid_fn);
int sm_playlist_find_first_playable_in_block(const std::vector<sm_playlist_item_t> &items, int header_index,
					     const std::function<bool(const std::string &)> &file_valid_fn);
bool sm_playlist_contains_file_in_range(const std::vector<sm_playlist_item_t> &items, const std::string &file_path,
					int start_index, int end_index);
sm_occurrence_info_t sm_playlist_get_occurrence_info(const std::vector<sm_playlist_item_t> &items, size_t item_index,
						     bool scope_to_block = false);
std::vector<sm_unique_media_entry_t> sm_playlist_collect_unique_media(const std::vector<sm_playlist_item_t> &items);
void sm_source_apply_role_preset(sm_source_settings_t *settings, sm_source_role_t role);
sm_block_template_t sm_block_extract_template(const std::vector<sm_playlist_item_t> &items, size_t header_index,
					      const std::string &template_name);
std::vector<sm_playlist_item_t> sm_block_instantiate_from_template(const sm_block_template_t &tpl,
								   const std::string &override_title = "");

struct sm_relocate_match_t {
	std::string item_id;
	std::string new_file_path;
};

struct sm_rundown_summary_t {
	int64_t total_effective_ms = 0;
	int64_t remaining_effective_ms = 0;
	int total_items = 0;
	int played_items = 0;
	int known_duration_items = 0;
};

int64_t sm_compute_item_effective_duration_ms(int64_t raw_duration_ms, int64_t trim_in_ms, int64_t trim_out_ms,
					      int speed_percent = 100,
					      sm_item_type_t item_type = sm_item_type_t::SM_ITEM_VIDEO,
					      int64_t still_duration_ms = 0);
sm_rundown_summary_t sm_compute_rundown_summary(
	const std::vector<sm_playlist_item_t> &items,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup);

double sm_clamp_volume_percent(double volume_percent);
int sm_clamp_fps(int fps);
int sm_clamp_crossfade_ms(int ms);
int sm_clamp_speed_percent(int speed_percent);
int sm_clamp_anti_pop_ms(int ms);
int sm_clamp_countdown_sec(int sec);

sm_dock_appearance_t sm_dock_appearance_preset_full();
sm_dock_appearance_t sm_dock_appearance_preset_compact_live();

struct sm_item_edit_validation_t {
	bool valid = true;
	bool error_invalid_file = false;
	bool error_invalid_trim_range = false;
	bool warn_loop_overrides_stop_stream = false;
};

sm_item_edit_validation_t sm_validate_playlist_item_edit(const std::string &file_path, bool is_supported_ext,
							 int64_t trim_in_ms, int64_t trim_out_ms, bool loop,
							 bool stop_stream_on_end);

sm_playlist_item_t sm_playlist_make_item_from_path(const std::string &file_path);
sm_playlist_item_t sm_playlist_make_header_item(const std::string &title,
						sm_item_color_t color = sm_item_color_t::SM_COLOR_NONE);
int64_t sm_playlist_compute_block_duration_ms(
	const std::vector<sm_playlist_item_t> &items, size_t header_index,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup);
std::vector<sm_relocate_match_t> sm_playlist_resolve_relocate_siblings(
	const std::vector<sm_playlist_item_t> &items, const std::string &exclude_item_id,
	const std::function<bool(const std::string &file_path)> &is_missing_fn, const std::string &new_dir_utf8,
	const std::function<bool(const std::string &candidate_path)> &candidate_exists_fn);
void sm_settings_sanitize_for_startup(sm_source_settings_t *settings);
std::string sm_playlist_normalize_path_key(const std::string &file_path);
bool sm_playlist_contains_file(const std::vector<sm_playlist_item_t> &items, const std::string &file_path);
std::string sm_playlist_serialize_json(const std::vector<sm_playlist_item_t> &items);
bool sm_playlist_deserialize_json(const std::string &json, std::vector<sm_playlist_item_t> *out_items);
struct sm_portable_package_result_t {
	bool ok = false;
	std::string manifest_path;
	int media_copied = 0;
	int media_missing = 0;
	int templates_copied = 0;
	int templates_missing = 0;
	std::string error_message;
};

bool sm_playlist_export_to_file(const std::string &path, const std::vector<sm_playlist_item_t> &items);
bool sm_playlist_import_from_file(const std::string &path, std::vector<sm_playlist_item_t> *out_items);
sm_portable_package_result_t
sm_playlist_export_portable_package(const std::string &dest_dir_utf8, const std::vector<sm_playlist_item_t> &items,
				    const std::vector<sm_overlay_template_def_t> &all_templates,
				    const std::string &source_default_template_id = "");
int sm_playlist_register_package_templates(const std::string &json_file_path_utf8);
int sm_playlist_compute_next_index(int current_index, int total_count, bool sequential_playback, bool playlist_loop);
int sm_playlist_find_next_playable_index(const std::vector<sm_playlist_item_t> &items, int current_index,
					 bool sequential_playback, bool playlist_loop,
					 const std::function<bool(const std::string &)> &file_valid_fn);
int sm_playlist_find_last_playable_index(const std::vector<sm_playlist_item_t> &playlist,
					 const std::function<bool(const std::string &)> &is_file_valid);
bool sm_playlist_move_block(std::vector<sm_playlist_item_t> *playlist, const std::string &block_id, int target_or_dir,
			    bool by_block_step);
bool sm_playlist_move_items_to_block(std::vector<sm_playlist_item_t> *playlist, const std::vector<std::string> &item_ids,
				     const std::string &target_block_id);

struct sm_preflight_summary_t {
	int total_playable = 0;
	int unplayed_count = 0;
	int offline_count = 0;
	int stop_stream_count = 0;
	int gc_configured_count = 0;
	int64_t remaining_duration_ms = 0;
};

sm_preflight_summary_t sm_playlist_compute_preflight_summary(
	const std::vector<sm_playlist_item_t> &items, const std::string &active_item_id, int64_t active_remaining_ms,
	const std::function<bool(const std::string &file_path)> &is_missing_fn,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup);

sm_global_config_t sm_global_config_get();
void sm_global_config_set(const sm_global_config_t &config);
bool sm_global_audio_forward_browser_fast();
bool sm_global_config_load_from_file(const std::string &path);
bool sm_global_config_save_to_file(const std::string &path);

std::string sm_global_config_serialize_json(const sm_global_config_t &config);
bool sm_global_config_deserialize_json(const std::string &json, sm_global_config_t *out_config);

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
void sm_settings_apply_defaults(obs_data_t *settings);
sm_source_settings_t sm_settings_load_from_data(obs_data_t *settings);
void sm_settings_save_to_data(const sm_source_settings_t &settings, obs_data_t *data);
void sm_global_config_load_default();
void sm_global_config_save_default();
#endif

} // namespace sm
