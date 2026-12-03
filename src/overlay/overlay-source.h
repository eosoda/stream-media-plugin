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

namespace sm {

inline constexpr const char *SM_OVERLAY_SOURCE_ID = "stream_media_overlay";
inline constexpr const char *SM_OVERLAY_SOURCE_DISPLAY_NAME = "StreamMedia Overlay";
inline constexpr const char *SM_OVERLAY_DOCK_ID = "stream_media_overlay_dock";
inline constexpr const char *SM_OVERLAY_DOCK_TITLE = "StreamMedia Overlays";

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
	int64_t auto_hide_remaining_ms = 0;
	sm_template_data_t template_data;
	uint64_t revision = 0;
};

void sm_register_overlay_source();
void sm_overlay_refresh_ui_callback_set(void (*cb)());

std::vector<sm_overlay_source_snapshot_t> sm_overlay_list_sources(bool current_scene_only = false);
std::string sm_overlay_create_in_editable_scene(const std::string &display_name, const std::string &template_id);
sm_overlay_source_snapshot_t sm_overlay_get_snapshot(const std::string &uuid);

bool sm_overlay_click_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			    bool respect_links = true, bool allow_toggle_off = true);
bool sm_overlay_set_links_enabled(const std::string &uuid, bool enabled);
bool sm_overlay_set_visible(const std::string &uuid, bool visible);
bool sm_overlay_clear(const std::string &uuid, const std::string &optional_slot_key = "");
bool sm_overlay_reload(const std::string &uuid);
int sm_overlay_reload_all_using_template(const std::string &template_id);
bool sm_overlay_update_config(const std::string &uuid, sm_overlay_mode_t mode, const std::string &template_id,
			      const std::string &url, const std::string &local_file, bool is_local_file,
			      bool audio_enabled, const sm_template_data_t &data);
bool sm_overlay_upsert_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			     const std::string &label_override,
			     const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
			     std::string *out_entry_id = nullptr);
bool sm_overlay_delete_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id);
bool sm_overlay_toggle_first_in_active_scene();

} // namespace sm
