/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "browser/browser-layer.h"
#include "overlay/overlay-template.h"
#include "settings/settings.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

inline constexpr const char *SM_OVERLAY_SOURCE_ID = "stream_media_overlay";
inline constexpr const char *SM_OVERLAY_SOURCE_DISPLAY_NAME = "StreamMedia Overlay";
inline constexpr const char *SM_OVERLAY_DEFAULT_INSTANCE_NAME = "SM Overlay";
inline constexpr const char *SM_OVERLAY_DOCK_ID = "stream_media_overlay_dock";
inline constexpr const char *SM_OVERLAY_DOCK_TITLE = "SM Overlays";

struct sm_overlay_source_snapshot_t {
	bool found = false;
	std::string uuid;
	std::string obs_uuid;
	std::string source_name;
	std::string scene_name;
	bool in_program = false;
	bool in_preview = false;
	bool visible = true;
	bool has_visible_slot = false;
	sm_overlay_mode_t overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
	std::string template_id;
	bool is_local_file = true;
	std::string url;
	std::string local_file;
	bool audio_enabled = false;
	bool preview_active = false;
	bool is_global = false;
	bool suppressed_by_scene = false;
	std::vector<std::string> excluded_scenes;
	int64_t auto_hide_remaining_ms = 0;
	sm_template_data_t template_data;
	uint64_t revision = 0;
};

struct sm_global_overlay_record_t {
	std::string uuid;
	std::string name;
	std::string template_id;
	bool audio_enabled = false;
	bool visible = true;
	sm_template_data_t template_data;
	std::vector<std::string> excluded_scenes;
};

bool sm_overlay_is_scene_excluded(const std::vector<std::string> &excluded_scenes, const std::string &scene_name);
std::string sm_global_overlays_serialize_json(const std::vector<sm_global_overlay_record_t> &records);
bool sm_global_overlays_deserialize_json(const std::string &json,
					 std::vector<sm_global_overlay_record_t> *out_records);

std::string sm_overlay_snapshot_to_json(const sm_overlay_source_snapshot_t &snap,
					const std::vector<sm_overlay_template_def_t> &registry);
bool sm_overlay_write_preview_file(const std::string &dir_utf8, const std::string &prefix_id,
				   const std::string &html_content, std::string *out_path_utf8,
				   std::string *out_error = nullptr);
void sm_overlay_remove_preview_file(const std::string &path_utf8);

void sm_register_overlay_source();
void sm_overlay_refresh_ui_callback_set(void (*cb)());

std::vector<sm_overlay_source_snapshot_t> sm_overlay_list_sources(bool current_scene_only = false);
std::string sm_overlay_create_in_editable_scene(const std::string &display_name, const std::string &template_id);
std::string sm_overlay_create_global(const std::string &display_name, const std::string &template_id);
bool sm_overlay_delete_global(const std::string &uuid);
bool sm_overlay_update_excluded_scenes(const std::string &uuid, const std::vector<std::string> &excluded_scenes);
void sm_overlay_sync_global_z_order();
void sm_overlay_on_program_scene_changed(const std::string &program_scene_name);
void sm_overlay_global_shutdown();
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
void sm_overlay_global_save_callback(obs_data_t *save_data, bool saving, void *private_data);
#endif
sm_overlay_source_snapshot_t sm_overlay_get_snapshot(const std::string &uuid);

bool sm_overlay_click_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			    bool respect_links = true, bool allow_toggle_off = true);
bool sm_overlay_set_links_enabled(const std::string &uuid, bool enabled);
bool sm_overlay_set_visible(const std::string &uuid, bool visible);
bool sm_overlay_clear(const std::string &uuid, const std::string &optional_slot_key = "");
bool sm_overlay_reload(const std::string &uuid);
int sm_overlay_reload_all_using_template(const std::string &template_id);
bool sm_overlay_update_config(const std::string &uuid, const std::string &template_id, bool audio_enabled,
			      const sm_template_data_t &data);
bool sm_overlay_upsert_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			     const std::string &label_override,
			     const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
			     std::string *out_entry_id = nullptr);
bool sm_overlay_delete_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id);
bool sm_overlay_toggle_first_in_active_scene();
bool sm_overlay_adjust_counter(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			       const std::string &field_key, int delta, int *out_new_value = nullptr);
bool sm_overlay_control_timer(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			      const std::string &field_key, const std::string &action, int seconds_arg = 0,
			      const std::string &direction_arg = "", std::string *out_new_raw = nullptr);
bool sm_overlay_preview_html(const std::string &uuid, const std::string &html_content,
			     const std::string &event_payload_json, std::string *out_error = nullptr);
bool sm_overlay_clear_preview(const std::string &uuid);
bool sm_overlay_rename_source(const std::string &uuid, const std::string &new_name);
bool sm_overlay_remove_from_editable_scene(const std::string &uuid);
int sm_overlay_clear_all(bool current_scene_only = false);
void sm_overlay_cleanup_all_previews();

} // namespace sm
