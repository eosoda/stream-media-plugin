/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include <obs-frontend-api.h>
#include <obs-hotkey.h>
#include <obs-module.h>
#include <obs.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "automation/stream-automation.h"
#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "overlay/overlay-source.h"
#include "plugin-support.h"
#include "settings/settings.h"
#include "stream-media.h"
#include "websocket/websocket-api.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("stream-media-plugin", "en-US")

namespace {

sm::sm_drop_handler_t *g_drop_handler = nullptr;
std::atomic<bool> g_frontend_loaded{false};
std::atomic<bool> g_frontend_shutting_down{false};
std::atomic<bool> g_unload_started{false};
std::vector<obs_hotkey_id> g_hotkey_ids;
std::mutex g_template_store_mutex;

void sm_queue_ui_refresh()
{
	if (g_unload_started || g_frontend_shutting_down)
		return;
	obs_queue_task(
		OBS_TASK_UI,
		[](void *) {
			if (!g_unload_started && !g_frontend_shutting_down && g_drop_handler)
				g_drop_handler->refresh_mode_from_config();
		},
		nullptr, false);
}

sm::sm_ws_template_store_hooks_t make_template_store_hooks()
{
	sm::sm_ws_template_store_hooks_t hooks;
	hooks.list_all = []() {
		std::lock_guard<std::mutex> lock(g_template_store_mutex);
		return sm::sm_get_all_overlay_templates();
	};
	hooks.read_source = [](const std::string &id, std::string *out_html, sm::sm_overlay_template_def_t *out_def,
			       std::string *out_err) {
		std::lock_guard<std::mutex> lock(g_template_store_mutex);
		const auto reg = sm::sm_get_all_overlay_templates();
		return sm::sm_template_read_source_html(reg, id, out_html, out_def, out_err);
	};
	hooks.save_custom = [](const std::string &target_id, const std::string &html, bool overwrite,
			       int *out_reloaded) {
		sm::sm_template_save_result_t res;
		{
			std::lock_guard<std::mutex> lock(g_template_store_mutex);
			const std::string builtins_dir = sm::sm_get_builtin_templates_dir_utf8();
			const std::string user_dir = sm::sm_get_user_templates_dir_utf8();
			const auto builtins = sm::sm_template_discover_builtins(builtins_dir);
			sm::sm_global_config_t cfg = sm::sm_global_config_get();
			res = sm::sm_template_save_custom_html(user_dir, builtins_dir, builtins,
								&cfg.overlay_templates, target_id, html, overwrite);
			if (res.ok) {
				sm::sm_global_config_set(cfg);
				sm::sm_global_config_save_default();
			}
		}
		if (res.ok) {
			int reloaded = sm::sm_reload_sources_using_template(res.def.id);
			reloaded += sm::sm_overlay_reload_all_using_template(res.def.id);
			if (out_reloaded)
				*out_reloaded = reloaded;
			sm_queue_ui_refresh();
		}
		return res;
	};
	hooks.duplicate_custom = [](const std::string &src_id, const std::string &new_id, const std::string &new_name) {
		sm::sm_template_save_result_t res;
		{
			std::lock_guard<std::mutex> lock(g_template_store_mutex);
			const std::string builtins_dir = sm::sm_get_builtin_templates_dir_utf8();
			const std::string user_dir = sm::sm_get_user_templates_dir_utf8();
			const auto builtins = sm::sm_template_discover_builtins(builtins_dir);
			sm::sm_global_config_t cfg = sm::sm_global_config_get();
			res = sm::sm_template_duplicate_to_custom(user_dir, builtins_dir, builtins,
								   &cfg.overlay_templates, src_id, new_id, new_name);
			if (res.ok) {
				sm::sm_global_config_set(cfg);
				sm::sm_global_config_save_default();
			}
		}
		if (res.ok)
			sm_queue_ui_refresh();
		return res;
	};
	hooks.delete_custom = [](const std::string &id, bool delete_file, bool *out_deleted_file,
				 std::string *out_err) {
		bool ok = false;
		{
			std::lock_guard<std::mutex> lock(g_template_store_mutex);
			const std::string user_dir = sm::sm_get_user_templates_dir_utf8();
			sm::sm_global_config_t cfg = sm::sm_global_config_get();
			ok = sm::sm_template_delete_custom(user_dir, &cfg.overlay_templates, id, delete_file,
							   out_deleted_file, out_err);
			if (ok) {
				sm::sm_global_config_set(cfg);
				sm::sm_global_config_save_default();
			}
		}
		if (ok)
			sm_queue_ui_refresh();
		return ok;
	};
	return hooks;
}

sm::sm_ws_overlay_source_hooks_t make_overlay_source_hooks()
{
	sm::sm_ws_overlay_source_hooks_t hooks;
	hooks.list_sources = [](bool current_scene_only) { return sm::sm_overlay_list_sources(current_scene_only); };
	hooks.get_snapshot = [](const std::string &uuid) { return sm::sm_overlay_get_snapshot(uuid); };
	hooks.activate_entry = [](const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
				  bool respect_links, bool allow_toggle_off) {
		return sm::sm_overlay_click_entry(uuid, slot_key, entry_id, respect_links, allow_toggle_off);
	};
	hooks.clear_source = [](const std::string &uuid, const std::string &optional_slot_key) {
		return sm::sm_overlay_clear(uuid, optional_slot_key);
	};
	hooks.upsert_entry = [](const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
				const std::string &label_override,
				const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
				std::string *out_entry_id) {
		return sm::sm_overlay_upsert_entry(uuid, slot_key, entry_id, label_override, values, activate_now,
						   out_entry_id);
	};
	hooks.delete_entry = [](const std::string &uuid, const std::string &slot_key, const std::string &entry_id) {
		return sm::sm_overlay_delete_entry(uuid, slot_key, entry_id);
	};
	hooks.adjust_counter = [](const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
				  const std::string &field_key, int delta, int *out_new_value) {
		return sm::sm_overlay_adjust_counter(uuid, slot_key, entry_id, field_key, delta, out_new_value);
	};
	hooks.control_timer = [](const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
				 const std::string &field_key, const std::string &action, int seconds_arg,
				 const std::string &direction_arg, std::string *out_new_raw) {
		return sm::sm_overlay_control_timer(uuid, slot_key, entry_id, field_key, action, seconds_arg,
						    direction_arg, out_new_raw);
	};
	hooks.preview_html = [](const std::string &uuid, const std::string &html_content,
				const std::string &event_payload_json, std::string *out_error) {
		return sm::sm_overlay_preview_html(uuid, html_content, event_payload_json, out_error);
	};
	hooks.clear_preview = [](const std::string &uuid) { return sm::sm_overlay_clear_preview(uuid); };
	return hooks;
}

enum sm_hotkey_action_t : intptr_t {
	SM_HK_PLAY_PAUSE = -1,
	SM_HK_STOP = -2,
	SM_HK_RESTART = -3,
	SM_HK_NEXT = -4,
	SM_HK_PREVIOUS = -5,
	SM_HK_TOGGLE_OVERLAY = -6,
	SM_HK_RELOAD_OVERLAY = -7,
	SM_HK_GC_CLEAR_ALL = -8,
	SM_HK_GC_TOGGLE_LINKS = -9,
	SM_HK_OVERLAY_SOURCE_TOGGLE = -10,
	SM_HK_GC_SLOT_1 = -11,
	SM_HK_GC_SLOT_2 = -12,
	SM_HK_GC_SLOT_3 = -13,
	SM_HK_GC_SLOT_4 = -14,
	SM_HK_GC_SLOT_5 = -15,
	// Non-negative values 0..9 map directly to playlist item index
};

void sm_hotkey_ui_task(void *param)
{
	if (g_unload_started || g_frontend_shutting_down)
		return;

	const intptr_t action = reinterpret_cast<intptr_t>(param);
	if (action >= 0) {
		if (sm::sm_global_config_get().hotkey_play_to_program)
			sm::sm_active_scene_play_item_by_index_to_program(static_cast<int>(action));
		else
			sm::sm_active_scene_play_item_by_index(static_cast<int>(action));
		return;
	}

	switch (static_cast<sm_hotkey_action_t>(action)) {
	case SM_HK_PLAY_PAUSE:
		sm::sm_active_scene_play_pause_toggle();
		break;
	case SM_HK_STOP:
		sm::sm_active_scene_stop();
		break;
	case SM_HK_RESTART:
		sm::sm_active_scene_restart();
		break;
	case SM_HK_NEXT:
		sm::sm_active_scene_next_item();
		break;
	case SM_HK_PREVIOUS:
		sm::sm_active_scene_previous_item();
		break;
	case SM_HK_TOGGLE_OVERLAY:
		sm::sm_active_scene_toggle_overlay_visible();
		break;
	case SM_HK_RELOAD_OVERLAY:
		sm::sm_active_scene_reload_overlay();
		break;
	case SM_HK_GC_CLEAR_ALL:
		sm::sm_active_scene_clear_gc_overlay();
		break;
	case SM_HK_GC_TOGGLE_LINKS:
		sm::sm_active_scene_toggle_gc_links();
		break;
	case SM_HK_OVERLAY_SOURCE_TOGGLE:
		sm::sm_overlay_toggle_first_in_active_scene();
		break;
	case SM_HK_GC_SLOT_1:
		sm::sm_active_scene_toggle_gc_slot_by_index(0);
		break;
	case SM_HK_GC_SLOT_2:
		sm::sm_active_scene_toggle_gc_slot_by_index(1);
		break;
	case SM_HK_GC_SLOT_3:
		sm::sm_active_scene_toggle_gc_slot_by_index(2);
		break;
	case SM_HK_GC_SLOT_4:
		sm::sm_active_scene_toggle_gc_slot_by_index(3);
		break;
	case SM_HK_GC_SLOT_5:
		sm::sm_active_scene_toggle_gc_slot_by_index(4);
		break;
	}
}

void sm_hotkey_cb(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed || g_unload_started || g_frontend_shutting_down)
		return;
	obs_queue_task(OBS_TASK_UI, sm_hotkey_ui_task, data, false);
}

void sm_register_hotkeys()
{
	if (!g_hotkey_ids.empty())
		return;

	struct hk_entry_t {
		const char *name;
		const char *locale_key;
		intptr_t action;
	};
	static constexpr hk_entry_t kEntries[] = {
		{"sm_play_pause", "HotkeyPlayPause", SM_HK_PLAY_PAUSE},
		{"sm_stop", "HotkeyStop", SM_HK_STOP},
		{"sm_restart", "HotkeyRestart", SM_HK_RESTART},
		{"sm_next", "HotkeyNext", SM_HK_NEXT},
		{"sm_previous", "HotkeyPrevious", SM_HK_PREVIOUS},
		{"sm_toggle_overlay", "HotkeyToggleOverlay", SM_HK_TOGGLE_OVERLAY},
		{"sm_reload_overlay", "HotkeyReloadOverlay", SM_HK_RELOAD_OVERLAY},
		{"sm_gc_clear_all", "HotkeyGcClearAll", SM_HK_GC_CLEAR_ALL},
		{"sm_gc_toggle_links", "HotkeyGcToggleLinks", SM_HK_GC_TOGGLE_LINKS},
		{"sm_overlay_source_toggle", "HotkeyOverlaySourceToggle", SM_HK_OVERLAY_SOURCE_TOGGLE},
		{"sm_gc_slot_1", "HotkeyGcSlot1", SM_HK_GC_SLOT_1},
		{"sm_gc_slot_2", "HotkeyGcSlot2", SM_HK_GC_SLOT_2},
		{"sm_gc_slot_3", "HotkeyGcSlot3", SM_HK_GC_SLOT_3},
		{"sm_gc_slot_4", "HotkeyGcSlot4", SM_HK_GC_SLOT_4},
		{"sm_gc_slot_5", "HotkeyGcSlot5", SM_HK_GC_SLOT_5},
	};

	for (const auto &entry : kEntries) {
		const obs_hotkey_id id = obs_hotkey_register_frontend(
			entry.name, obs_module_text(entry.locale_key), sm_hotkey_cb,
			reinterpret_cast<void *>(entry.action));
		if (id != OBS_INVALID_HOTKEY_ID)
			g_hotkey_ids.push_back(id);
	}

	const char *raw_fmt = obs_module_text("HotkeyPlayItemFormat");
	const std::string fmt_tpl = raw_fmt ? raw_fmt : "StreamMedia: Play video #%d";
	for (int i = 0; i < 10; ++i) {
		const std::string num_str = std::to_string(i + 1);
		const std::string name = "sm_play_item_" + num_str;
		std::string desc = fmt_tpl;
		const size_t pos = desc.find("%d");
		if (pos != std::string::npos)
			desc.replace(pos, 2, num_str);
		else
			desc += " #" + num_str;
		const obs_hotkey_id id = obs_hotkey_register_frontend(
			name.c_str(), desc.c_str(), sm_hotkey_cb,
			reinterpret_cast<void *>(static_cast<intptr_t>(i)));
		if (id != OBS_INVALID_HOTKEY_ID)
			g_hotkey_ids.push_back(id);
	}
}

void sm_unregister_hotkeys()
{
	for (obs_hotkey_id id : g_hotkey_ids) {
		if (id != OBS_INVALID_HOTKEY_ID)
			obs_hotkey_unregister(id);
	}
	g_hotkey_ids.clear();
}

void sm_refresh_drop_ui()
{
	if (g_drop_handler)
		g_drop_handler->refresh_mode_from_config();
}

void sm_record_current_program_scene()
{
	obs_source_t *prog = obs_frontend_get_current_scene();
	if (!prog)
		return;
	const char *name = obs_source_get_name(prog);
	if (name && name[0] != '\0') {
		sm::sm_automation_record_program_scene(name);
		sm::sm_overlay_on_program_scene_changed(name);
	}
	obs_source_release(prog);
}

void sm_frontend_event_cb(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		g_frontend_loaded = true;
		sm::sm_automation_set_frontend_ready(true);
		sm_record_current_program_scene();
		if (g_drop_handler) {
			g_drop_handler->initialize_ui();
			g_drop_handler->refresh_scene_playlist();
		}
		return;
	}

	if (event == OBS_FRONTEND_EVENT_PROFILE_CHANGING) {
		sm::sm_automation_set_frontend_ready(false);
		return;
	}

	if (event == OBS_FRONTEND_EVENT_PROFILE_CHANGED) {
		if (g_frontend_loaded && !g_frontend_shutting_down) {
			sm::sm_automation_set_frontend_ready(true);
			if (g_drop_handler)
				g_drop_handler->refresh_scene_playlist();
		}
		return;
	}

	if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP) {
		sm::sm_overlay_global_shutdown();
		if (g_drop_handler)
			g_drop_handler->refresh_scene_playlist();
		return;
	}

	if (event == OBS_FRONTEND_EVENT_SCENE_CHANGED || event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED) {
		sm_record_current_program_scene();
	}

	if (event == OBS_FRONTEND_EVENT_SCENE_CHANGED || event == OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED ||
	    event == OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED || event == OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED ||
	    event == OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED || event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED) {
		if (g_drop_handler)
			g_drop_handler->refresh_scene_playlist();
		return;
	}

	if (event == OBS_FRONTEND_EVENT_THEME_CHANGED) {
		if (g_drop_handler)
			g_drop_handler->refresh_theme();
		return;
	}

	if (event == OBS_FRONTEND_EVENT_EXIT) {
		g_frontend_shutting_down = true;
		g_frontend_loaded = false;
		sm::sm_automation_set_frontend_ready(false);
		sm::sm_overlay_global_shutdown();
		if (g_drop_handler)
			g_drop_handler->shutdown_ui(true);
	}
}

} // namespace

const char *obs_module_name(void)
{
	return "StreamMedia Engine";
}

const char *obs_module_description(void)
{
	return "Advanced video player source with integrated transparent browser layer, "
	       "stream automation, WebSocket 5.x control, and Drag & Drop integration.";
}

bool obs_module_load(void)
{
	g_frontend_loaded = false;
	g_frontend_shutting_down = false;
	g_unload_started = false;
	sm::sm_automation_set_frontend_ready(false);

	if (obs_get_version() < MAKE_SEMANTIC_VERSION(30, 0, 0)) {
		obs_log(LOG_WARNING, "StreamMedia Engine was designed for OBS Studio 30.0 or newer");
	}

	if (obs_get_source_output_flags("ffmpeg_source") == 0) {
		obs_log(LOG_WARNING, "obs-ffmpeg (ffmpeg_source) not detected; video playback will be disabled");
	}
	if (obs_get_source_output_flags("browser_source") == 0) {
		obs_log(LOG_WARNING, "obs-browser (browser_source) not detected; browser layer will be disabled");
	}

	sm::sm_global_config_load_default();
	if (char *thumb_cache_dir = obs_module_config_path("thumb_cache")) {
		sm::sm_media_probe_cache_t::instance().set_disk_cache_directory(thumb_cache_dir);
		bfree(thumb_cache_dir);
	}
	sm::sm_register_source();
	sm::sm_register_overlay_source();

	g_drop_handler = new sm::sm_drop_handler_t();
	sm::sm_refresh_drop_ui_callback_set(&sm_refresh_drop_ui);
	sm::sm_overlay_refresh_ui_callback_set(&sm_refresh_drop_ui);
	sm::sm_websocket_router_t::instance().set_template_store_hooks(make_template_store_hooks());
	sm::sm_websocket_router_t::instance().set_overlay_source_hooks(make_overlay_source_hooks());

	obs_frontend_add_event_callback(sm_frontend_event_cb, nullptr);
	obs_frontend_add_save_callback(sm::sm_overlay_global_save_callback, nullptr);

	obs_log(LOG_INFO, "StreamMedia Engine loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_post_load(void)
{
	sm::sm_websocket_api_register();
	sm_register_hotkeys();
	// Register the Dock before OBS runs restoreState() so docked position and visibility persist across restarts
	if (g_drop_handler)
		g_drop_handler->initialize_ui();
}

void obs_module_unload(void)
{
	if (g_unload_started)
		return;
	g_unload_started = true;
	sm::sm_automation_set_frontend_ready(false);

	sm_unregister_hotkeys();
	sm::sm_overlay_cleanup_all_previews();
	sm::sm_websocket_router_t::instance().set_overlay_source_hooks({});
	sm::sm_websocket_router_t::instance().set_template_store_hooks({});
	sm::sm_websocket_api_unregister();
	sm::sm_refresh_drop_ui_callback_set(nullptr);
	sm::sm_overlay_refresh_ui_callback_set(nullptr);

	sm::sm_overlay_global_shutdown();

	if (!g_frontend_shutting_down) {
		obs_frontend_remove_save_callback(sm::sm_overlay_global_save_callback, nullptr);
		obs_frontend_remove_event_callback(sm_frontend_event_cb, nullptr);
	}

	sm::sm_media_probe_cache_t::instance().shutdown();

	if (g_drop_handler) {
		g_drop_handler->shutdown_ui(g_frontend_shutting_down);
		delete g_drop_handler;
		g_drop_handler = nullptr;
	}

	obs_log(LOG_INFO, "StreamMedia Engine unloaded");
}
