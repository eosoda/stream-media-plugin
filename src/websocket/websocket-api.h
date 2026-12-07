/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "automation/stream-automation.h"
#include "browser/browser-layer.h"
#include "canvas/canvas-manager.h"
#include "overlay/overlay-source.h"
#include "overlay/overlay-template.h"
#include "settings/settings.h"
#include "video/video-engine.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace sm {

struct sm_stream_media_state_t {
	std::string instance_uuid;
	std::string source_name;
	uint32_t canvas_width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t canvas_height = SM_DEFAULT_CANVAS_HEIGHT;
	bool stop_stream_on_video_end = false;
	bool stop_stream_on_playlist_end = false;
	sm_video_status_t media;
	sm_browser_status_t overlay;

	std::vector<sm_playlist_item_t> playlist;
	std::string active_item_id;
	std::string active_block_id;
	std::string queued_next_item_id;
	std::string resolved_next_item_id;
	std::string resolved_next_title;
	std::string source_template_id;
	bool in_program = false;
	bool in_preview = false;
	bool sequential_playback = false;
	bool playlist_loop = false;
};

class sm_ws_target_t {
public:
	virtual ~sm_ws_target_t() = default;

	virtual std::string uuid() const = 0;
	virtual std::string obs_uuid() const { return {}; }
	virtual std::string source_name() const = 0;

	// Video commands
	virtual bool ws_play() = 0;
	virtual bool ws_pause() = 0;
	virtual bool ws_stop() = 0;
	virtual bool ws_restart() = 0;
	virtual bool ws_seek(int64_t position_ms) = 0;
	virtual bool ws_set_video(const std::string &file_path, bool has_autoplay, bool autoplay) = 0;
	virtual bool ws_set_volume(double volume_percent) = 0;
	virtual bool ws_set_looping(bool looping) = 0;
	virtual sm_video_status_t ws_get_media_status() const = 0;

	// Browser Layer commands
	virtual bool ws_set_overlay_visible(bool visible) = 0;
	virtual bool ws_set_overlay_url(const std::string &url, bool has_is_local, bool is_local_file) = 0;
	virtual bool ws_reload_overlay() = 0;
	virtual sm_browser_status_t ws_get_overlay_status() const = 0;

	// Automation & full state commands
	virtual bool ws_set_stop_stream_on_video_end(bool enabled) = 0;
	virtual bool ws_set_stop_stream_on_playlist_end(bool enabled)
	{
		(void)enabled;
		return false;
	}
	virtual sm_stream_media_state_t ws_get_full_state() const = 0;

	// Playlist commands
	virtual std::vector<sm_playlist_item_t> ws_get_playlist() const = 0;
	virtual std::string ws_get_active_item_id() const = 0;
	virtual std::string ws_get_queued_next_item_id() const { return {}; }
	virtual bool ws_get_sequential_playback() const = 0;
	virtual bool ws_get_playlist_loop() const = 0;
	virtual bool ws_play_playlist_item(const std::string &item_id, int index) = 0;
	virtual bool ws_play_playlist_item_to_program(const std::string &item_id, int index)
	{
		return ws_play_playlist_item(item_id, index);
	}
	virtual bool ws_send_to_program() { return false; }
	virtual bool ws_next_playlist_item() = 0;
	virtual bool ws_previous_playlist_item() = 0;
	virtual bool ws_set_playlist_modes(bool has_sequential, bool sequential, bool has_loop,
					   bool playlist_loop) = 0;
	virtual bool ws_set_item_played(const std::string &item_id, bool played)
	{
		(void)item_id;
		(void)played;
		return false;
	}
	virtual bool ws_reset_played() { return false; }
	virtual bool ws_set_item_color(const std::string &item_id, sm_item_color_t color_tag)
	{
		(void)item_id;
		(void)color_tag;
		return false;
	}
	virtual bool ws_set_item_note(const std::string &item_id, const std::string &note)
	{
		(void)item_id;
		(void)note;
		return false;
	}
	virtual bool ws_reorder_item(const std::string &item_id, int target_index)
	{
		(void)item_id;
		(void)target_index;
		return false;
	}
	virtual bool ws_set_next_item(const std::string &item_id)
	{
		(void)item_id;
		return false;
	}
	virtual bool ws_set_item_speed(const std::string &item_id, int speed_percent)
	{
		(void)item_id;
		(void)speed_percent;
		return false;
	}
	virtual bool ws_set_item_transition(const std::string &item_id, bool has_type,
					    sm_transition_type_t transition_type, bool has_duration_ms,
					    int duration_ms)
	{
		(void)item_id;
		(void)has_type;
		(void)transition_type;
		(void)has_duration_ms;
		(void)duration_ms;
		return false;
	}
	virtual bool ws_play_block(const std::string &block_id)
	{
		(void)block_id;
		return false;
	}
	virtual bool ws_play_block_to_program(const std::string &block_id)
	{
		return ws_play_block(block_id);
	}
	virtual bool ws_duplicate_item(const std::string &item_id)
	{
		(void)item_id;
		return false;
	}

	// Overlay Template commands
	virtual std::vector<sm_overlay_template_def_t> ws_get_overlay_templates() const { return {}; }
	virtual std::string ws_get_item_template_state_json(const std::string &item_id) const
	{
		(void)item_id;
		return "{}";
	}
	virtual bool ws_activate_template_entry(const std::string &item_id, const std::string &slot_key,
						const std::string &entry_id, bool respect_links, bool allow_toggle_off)
	{
		(void)item_id;
		(void)slot_key;
		(void)entry_id;
		(void)respect_links;
		(void)allow_toggle_off;
		return false;
	}
	virtual bool ws_set_template_links_enabled(const std::string &item_id, bool enabled)
	{
		(void)item_id;
		(void)enabled;
		return false;
	}
	virtual bool ws_clear_template_overlay(const std::string &item_id, const std::string &optional_slot_key)
	{
		(void)item_id;
		(void)optional_slot_key;
		return false;
	}
	virtual bool ws_upsert_template_entry(const std::string &item_id, const std::string &slot_key,
					      const std::string &entry_id, const std::string &label_override,
					      const std::vector<std::pair<std::string, std::string>> &values,
					      bool activate, std::string *out_entry_id, bool *out_created)
	{
		(void)item_id;
		(void)slot_key;
		(void)entry_id;
		(void)label_override;
		(void)values;
		(void)activate;
		(void)out_entry_id;
		(void)out_created;
		return false;
	}
	virtual bool ws_delete_template_entry(const std::string &item_id, const std::string &slot_key,
					      const std::string &entry_id)
	{
		(void)item_id;
		(void)slot_key;
		(void)entry_id;
		return false;
	}
	virtual bool ws_adjust_overlay_counter(const std::string &item_id, const std::string &slot_key,
					       const std::string &entry_id, const std::string &field_key, int delta,
					       int *out_new_value)
	{
		(void)item_id;
		(void)slot_key;
		(void)entry_id;
		(void)field_key;
		(void)delta;
		(void)out_new_value;
		return false;
	}
	virtual bool ws_control_overlay_timer(const std::string &item_id, const std::string &slot_key,
					      const std::string &entry_id, const std::string &field_key,
					      const std::string &action, int seconds_arg,
					      const std::string &direction_arg, std::string *out_new_raw)
	{
		(void)item_id;
		(void)slot_key;
		(void)entry_id;
		(void)field_key;
		(void)action;
		(void)seconds_arg;
		(void)direction_arg;
		(void)out_new_raw;
		return false;
	}
	virtual bool ws_preview_overlay_html(const std::string &html_content, const std::string &event_payload_json,
					     std::string *out_error)
	{
		(void)html_content;
		(void)event_payload_json;
		if (out_error)
			*out_error = "Live preview indisponível nesta fonte.";
		return false;
	}
	virtual bool ws_clear_overlay_preview() { return false; }
};

struct sm_ws_instance_info_t {
	std::string uuid;
	std::string obs_uuid;
	std::string source_name;
	bool in_program = false;
	bool in_preview = false;
	int item_count = 0;
};

struct sm_ws_request_t {
	std::string command;
	std::string uuid;
	std::string source_name;

	int64_t position_ms = 0;
	double volume_percent = 100.0;
	int index_arg = -1;
	std::string string_arg;
	std::string secondary_string_arg;
	bool has_secondary_string_arg = false;
	std::string tertiary_string_arg;
	bool has_tertiary_string_arg = false;
	int secondary_int_arg = -1;
	bool has_secondary_int_arg = false;
	bool bool_arg = false;
	bool has_bool_arg = false;
	bool has_extra_bool = false;
	bool extra_bool = false;
	std::string label_override;
	std::vector<std::pair<std::string, std::string>> key_values;
	std::string overlay_uuid;
	std::string field_key;
	std::string action_arg;
	int delta_arg = 0;
	int seconds_arg = 0;
	std::string direction_arg;
};

struct sm_ws_response_t {
	bool ok = false;
	std::string error;
	std::string command;
	std::string uuid;
	std::string source_name;
	bool has_instances = false;
	std::vector<sm_ws_instance_info_t> instances;
	std::string entry_id;
	bool entry_created = false;
	bool has_media_status = false;
	sm_video_status_t media_status;
	bool has_overlay_status = false;
	sm_browser_status_t overlay_status;
	bool has_full_state = false;
	sm_stream_media_state_t full_state;
	bool has_playlist = false;
	std::vector<sm_playlist_item_t> playlist_items;
	std::string active_item_id;
	std::string queued_next_item_id;
	bool sequential_playback = false;
	bool playlist_loop = false;
	bool stop_stream_on_playlist_end = false;
	bool has_stream_outputs = false;
	std::vector<sm_stream_output_info_t> stream_outputs;
	bool has_overlay_templates = false;
	std::vector<sm_overlay_template_def_t> overlay_templates;
	bool has_template_def = false;
	sm_overlay_template_def_t template_def;
	bool has_template_html = false;
	std::string template_html;
	std::string template_id;
	bool template_is_builtin = false;
	bool template_created = false;
	bool template_cloned_from_builtin = false;
	bool template_deleted_file = false;
	int reloaded_sources = 0;
	bool has_raw_json = false;
	std::string raw_json;
	bool has_overlay_sources_json = false;
	std::string overlay_sources_json;
	bool has_counter_value = false;
	int counter_value = 0;
	bool has_timer_raw = false;
	std::string timer_raw;
	std::string timer_display;
	bool preview_active = false;
};

struct sm_ws_overlay_source_hooks_t {
	std::function<std::vector<sm_overlay_source_snapshot_t>(bool current_scene_only)> list_sources;
	std::function<sm_overlay_source_snapshot_t(const std::string &uuid)> get_snapshot;
	std::function<bool(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			   bool respect_links, bool allow_toggle_off)>
		activate_entry;
	std::function<bool(const std::string &uuid, const std::string &optional_slot_key)> clear_source;
	std::function<bool(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			   const std::string &label_override,
			   const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
			   std::string *out_entry_id)>
		upsert_entry;
	std::function<bool(const std::string &uuid, const std::string &slot_key, const std::string &entry_id)>
		delete_entry;
	std::function<bool(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			   const std::string &field_key, int delta, int *out_new_value)>
		adjust_counter;
	std::function<bool(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			   const std::string &field_key, const std::string &action, int seconds_arg,
			   const std::string &direction_arg, std::string *out_new_raw)>
		control_timer;
	std::function<bool(const std::string &uuid, const std::string &html_content,
			   const std::string &event_payload_json, std::string *out_error)>
		preview_html;
	std::function<bool(const std::string &uuid)> clear_preview;
};

struct sm_ws_template_store_hooks_t {
	std::function<std::vector<sm_overlay_template_def_t>()> list_all;
	std::function<bool(const std::string &id, std::string *out_html, sm_overlay_template_def_t *out_def,
			   std::string *out_err)>
		read_source;
	std::function<sm_template_save_result_t(const std::string &target_id, const std::string &html, bool overwrite,
						int *out_reloaded)>
		save_custom;
	std::function<sm_template_save_result_t(const std::string &src_id, const std::string &new_id,
						const std::string &new_name)>
		duplicate_custom;
	std::function<bool(const std::string &id, bool delete_file, bool *out_deleted_file, std::string *out_err)>
		delete_custom;
};

struct sm_ws_event_t {
	std::string event_name;
	std::string uuid;
	std::string source_name;
	std::string state;
	std::string message;
	bool bool_value = false;
	std::string trigger_reason;
	std::vector<std::string> stopped_outputs;
};

class sm_websocket_router_t {
public:
	static sm_websocket_router_t &instance();

	void register_instance(const std::string &uuid, sm_ws_target_t *target);
	void unregister_instance(const std::string &uuid);
	std::vector<std::string> registered_uuids() const;

	sm_ws_response_t dispatch(const sm_ws_request_t &req);

	void emit_event(const sm_ws_event_t &evt);
	void set_event_sink(std::function<void(const sm_ws_event_t &)> sink);
	void set_template_store_hooks(sm_ws_template_store_hooks_t hooks);
	void set_overlay_source_hooks(sm_ws_overlay_source_hooks_t hooks);

	static const std::vector<std::string> &supported_commands();

private:
	sm_ws_target_t *resolve_target_locked(const sm_ws_request_t &req) const;

	mutable std::shared_mutex instances_mutex_;
	std::unordered_map<std::string, sm_ws_target_t *> instances_;
	mutable std::mutex sink_mutex_;
	std::function<void(const sm_ws_event_t &)> event_sink_;
	mutable std::mutex template_hooks_mutex_;
	sm_ws_template_store_hooks_t template_hooks_;
	mutable std::mutex overlay_hooks_mutex_;
	sm_ws_overlay_source_hooks_t overlay_hooks_;
};

// OBS WebSocket 5.x lifecycle hooks
bool sm_websocket_api_register();
void sm_websocket_api_unregister();
bool sm_websocket_api_is_available();
void sm_websocket_emit_media_state(const std::string &uuid, const std::string &source_name,
				   sm_playback_state_t state, const std::string &file_path);
void sm_websocket_emit_overlay_state(const std::string &uuid, const std::string &source_name,
				     const sm_browser_status_t &status);
void sm_websocket_emit_automation_triggered(const std::string &uuid, const std::string &source_name,
					     const std::string &trigger_reason = "VIDEO_END",
					     const std::vector<std::string> &stopped_outputs = {});
void sm_websocket_emit_cue_point(const std::string &uuid, const std::string &source_name, const std::string &item_id,
				 int64_t remaining_ms);
void sm_websocket_emit_error(const std::string &uuid, const std::string &source_name, const std::string &message);
void sm_websocket_emit_template_state(const std::string &uuid, const std::string &source_name,
				      const std::string &item_id, const std::string &template_id, uint64_t revision);
void sm_websocket_emit_playlist_changed(const std::string &uuid, const std::string &source_name, size_t item_count,
					uint64_t revision);
void sm_websocket_emit_templates_changed(const std::string &template_id, const std::string &action, size_t total_count);
void sm_websocket_emit_overlay_sources_changed(const std::string &overlay_uuid, const std::string &source_name,
					       const std::string &action);

} // namespace sm
