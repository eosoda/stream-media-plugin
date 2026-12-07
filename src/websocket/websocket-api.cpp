/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "websocket/websocket-api.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cstring>
#include <sstream>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-module.h>
#include <util/platform.h>
#endif
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include "media/media-probe-cache.h"
#endif

namespace sm {

namespace {

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

using sm_obs_ws_vendor_t = void *;
using sm_obs_ws_req_cb_t = void (*)(obs_data_t *request_data, obs_data_t *response_data, void *priv_data);

struct sm_obs_ws_callback_wrapper_t {
	sm_obs_ws_req_cb_t callback;
	void *priv_data;
};

std::mutex g_obs_ws_mutex;
proc_handler_t *g_obs_ws_ph = nullptr;
sm_obs_ws_vendor_t g_obs_ws_vendor = nullptr;
std::atomic<bool> g_ws_shutting_down{false};

proc_handler_t *obs_ws_get_ph()
{
	if (g_obs_ws_ph)
		return g_obs_ws_ph;

	proc_handler_t *global_ph = obs_get_proc_handler();
	if (!global_ph)
		return nullptr;

	calldata_t cd{};
	if (!proc_handler_call(global_ph, "obs_websocket_api_get_ph", &cd)) {
		calldata_free(&cd);
		return nullptr;
	}
	g_obs_ws_ph = static_cast<proc_handler_t *>(calldata_ptr(&cd, "ph"));
	calldata_free(&cd);
	return g_obs_ws_ph;
}

bool obs_ws_run_simple_proc(sm_obs_ws_vendor_t vendor, const char *proc_name, calldata_t *cd)
{
	proc_handler_t *ph = obs_ws_get_ph();
	if (!ph || !vendor || !proc_name || !cd)
		return false;
	calldata_set_ptr(cd, "vendor", vendor);
	proc_handler_call(ph, proc_name, cd);
	return calldata_bool(cd, "success");
}

sm_obs_ws_vendor_t obs_ws_register_vendor(const char *vendor_name)
{
	proc_handler_t *ph = obs_ws_get_ph();
	if (!ph || !vendor_name)
		return nullptr;
	calldata_t cd{};
	calldata_set_string(&cd, "name", vendor_name);
	proc_handler_call(ph, "vendor_register", &cd);
	sm_obs_ws_vendor_t vendor = calldata_ptr(&cd, "vendor");
	calldata_free(&cd);
	return vendor;
}

bool obs_ws_register_request(sm_obs_ws_vendor_t vendor, const char *request_type, sm_obs_ws_req_cb_t cb_fn,
			     void *priv_data)
{
	calldata_t cd{};
	sm_obs_ws_callback_wrapper_t cb{cb_fn, priv_data};
	calldata_set_string(&cd, "type", request_type);
	calldata_set_ptr(&cd, "callback", &cb);
	const bool ok = obs_ws_run_simple_proc(vendor, "vendor_request_register", &cd);
	calldata_free(&cd);
	return ok;
}

bool obs_ws_emit_event_raw(sm_obs_ws_vendor_t vendor, const char *event_name, obs_data_t *event_data)
{
	if (!vendor || !event_name || !event_data)
		return false;
	calldata_t cd{};
	calldata_set_string(&cd, "type", event_name);
	calldata_set_ptr(&cd, "data", static_cast<void *>(event_data));
	const bool ok = obs_ws_run_simple_proc(vendor, "vendor_event_emit", &cd);
	calldata_free(&cd);
	return ok;
}

void write_playlist_to_obs_data(const std::vector<sm_playlist_item_t> &items, const std::string &active_id,
				const std::string &queued_next_id, bool sequential, bool loop_list, obs_data_t *out)
{
	if (!out)
		return;
	obs_data_set_string(out, "activeItemId", active_id.c_str());
	obs_data_set_string(out, "queuedNextItemId", queued_next_id.c_str());
	obs_data_set_bool(out, "sequentialPlayback", sequential);
	obs_data_set_bool(out, "playlistLoop", loop_list);

	obs_data_array_t *arr = obs_data_array_create();
	for (const auto &it : items) {
		obs_data_t *obj = obs_data_create();
		obs_data_set_string(obj, "id", it.id.c_str());
		obs_data_set_string(obj, "title", it.title.c_str());
		obs_data_set_string(obj, "filePath", it.file_path.c_str());
		obs_data_set_int(obj, "itemType", static_cast<long long>(it.item_type));
		obs_data_set_bool(obj, "headerCollapsed", it.header_collapsed);
		obs_data_set_int(obj, "blockEndAction", static_cast<long long>(it.block_end_action));
		obs_data_set_string(obj, "blockEndActionName", sm_block_end_action_to_string(it.block_end_action));
		obs_data_set_string(obj, "blockEndTargetScene", it.block_end_target_scene.c_str());
		obs_data_set_string(obj, "blockEndTargetId", it.block_end_target_id.c_str());
		obs_data_set_bool(obj, "blockSequential", it.block_sequential);
		obs_data_set_bool(obj, "played", it.played);
		obs_data_set_int(obj, "colorTag", static_cast<long long>(it.color_tag));
		obs_data_set_string(obj, "colorHex", sm_item_color_hex(it.color_tag));
		obs_data_set_string(obj, "note", it.note.c_str());
		obs_data_set_double(obj, "volume", it.volume_percent);
		obs_data_set_bool(obj, "loop", it.loop);
		obs_data_set_string(obj, "scaleMode", sm_scale_mode_to_string(it.scale_mode));
		obs_data_set_string(obj, "endBehavior", sm_end_behavior_to_string(it.end_behavior));
		obs_data_set_bool(obj, "stopStreamOnEnd", it.stop_stream_on_end);
		obs_data_set_int(obj, "trimInMs", it.trim_in_ms);
		obs_data_set_int(obj, "trimOutMs", it.trim_out_ms);
		obs_data_set_int(obj, "crossfadeMs", it.crossfade_ms);
		obs_data_set_double(obj, "audioGainDb", it.audio_gain_db);
		obs_data_set_int(obj, "audioNormMode", static_cast<int>(it.audio_norm_mode));
		obs_data_set_int(obj, "audioFadeOutMs", it.audio_fade_out_ms);
		obs_data_set_string(obj, "transitionType", sm_transition_type_to_string(it.transition_type));
		obs_data_set_int(obj, "speedPercent", sm_clamp_speed_percent(it.speed_percent));
		obs_data_set_int(obj, "stillDurationMs", std::max<int64_t>(0, it.still_duration_ms));
		int64_t raw_dur_ms = 0;
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		if (it.item_type == sm_item_type_t::SM_ITEM_VIDEO && !it.file_path.empty())
			raw_dur_ms = sm_media_probe_cache_t::instance().cached_duration_ms(it.file_path);
#endif
		const int64_t eff_ms = sm_compute_item_effective_duration_ms(
			raw_dur_ms, it.trim_in_ms, it.trim_out_ms, it.speed_percent, it.item_type,
			it.still_duration_ms);
		obs_data_set_int(obj, "effectiveDurationMs", eff_ms);
		obs_data_set_string(obj, "targetSceneOnEnd", it.target_scene_on_end.c_str());
		obs_data_set_int(obj, "cueRemainingMs", it.cue_remaining_ms);
		obs_data_set_bool(obj, "cueShowOverlay", it.cue_show_overlay);
		obs_data_set_bool(obj, "useCustomOverlay", it.use_custom_overlay);
		obs_data_set_bool(obj, "overlayVisible", it.overlay_visible);
		obs_data_set_bool(obj, "overlayIsLocalFile", it.overlay_is_local_file);
		obs_data_set_string(obj, "overlayUrl", it.overlay_url.c_str());
		obs_data_set_string(obj, "overlayLocalFile", it.overlay_local_file.c_str());
		obs_data_set_string(obj, "overlayMode", sm_item_overlay_mode_to_string(it.overlay_mode));
		obs_data_set_string(obj, "overlayTemplateId", it.overlay_template_id.c_str());
		const size_t entry_count = sm_template_data_total_entries(it.overlay_template_data);
		obs_data_set_bool(obj, "hasTemplateEntries", entry_count > 0);
		obs_data_set_int(obj, "templateEntryCount", static_cast<long long>(entry_count));
		if (entry_count > 0) {
			obs_data_t *td = obs_data_create_from_json(
				sm_template_data_to_json(it.overlay_template_data).c_str());
			if (td) {
				obs_data_set_obj(obj, "templateData", td);
				obs_data_release(td);
			}
		}
		obs_data_array_push_back(arr, obj);
		obs_data_release(obj);
	}
	obs_data_set_array(out, "items", arr);
	obs_data_array_release(arr);
}

void write_media_status_to_obs_data(const sm_video_status_t &st, obs_data_t *out)
{
	if (!out)
		return;
	obs_data_set_string(out, "filePath", st.file_path.c_str());
	obs_data_set_string(out, "state", sm_playback_state_to_string(st.state));
	obs_data_set_int(out, "itemType", static_cast<long long>(st.item_type));
	obs_data_set_int(out, "durationMs", st.duration_ms);
	obs_data_set_int(out, "positionMs", st.position_ms);
	obs_data_set_int(out, "trimInMs", st.trim_in_ms);
	obs_data_set_int(out, "trimOutMs", st.trim_out_ms);
	obs_data_set_int(out, "crossfadeMs", st.crossfade_ms);
	obs_data_set_string(out, "transitionType", sm_transition_type_to_string(st.transition_type));
	obs_data_set_int(out, "speedPercent", sm_clamp_speed_percent(st.speed_percent));
	obs_data_set_int(out, "stillDurationMs", std::max<int64_t>(0, st.still_duration_ms));
	obs_data_set_double(out, "volume", st.volume_percent);
	obs_data_set_bool(out, "looping", st.looping);
	obs_data_set_bool(out, "autoplay", st.autoplay);
	obs_data_set_bool(out, "restartOnActivate", st.restart_on_activate);
	obs_data_set_string(out, "scaleMode", sm_scale_mode_to_string(st.scale_mode));
	obs_data_set_string(out, "endBehavior", sm_end_behavior_to_string(st.end_behavior));
	obs_data_set_int(out, "width", st.width);
	obs_data_set_int(out, "height", st.height);
	obs_data_set_string(out, "errorMessage", st.error_message.c_str());
}

void write_overlay_status_to_obs_data(const sm_browser_status_t &st, obs_data_t *out)
{
	if (!out)
		return;
	obs_data_set_bool(out, "available", st.available);
	obs_data_set_bool(out, "enabled", st.enabled);
	obs_data_set_bool(out, "visible", st.visible);
	obs_data_set_string(out, "overlayMode", sm_overlay_mode_to_string(st.overlay_mode));
	obs_data_set_string(out, "templateId", st.template_id.c_str());
	obs_data_set_bool(out, "isLocalFile", st.is_local_file);
	obs_data_set_string(out, "url", st.url.c_str());
	obs_data_set_string(out, "localFile", st.local_file.c_str());
	obs_data_set_bool(out, "autoResolution", st.auto_resolution);
	obs_data_set_int(out, "width", st.width);
	obs_data_set_int(out, "height", st.height);
	obs_data_set_bool(out, "transparent", st.transparent);
	obs_data_set_int(out, "fps", st.fps);
	obs_data_set_bool(out, "audioEnabled", st.audio_enabled);
	obs_data_set_int(out, "reloadCount", static_cast<long long>(st.reload_count));
}

void extract_key_values_from_obs_data(obs_data_t *vals, std::vector<std::pair<std::string, std::string>> *out)
{
	if (!vals || !out)
		return;
	for (obs_data_item_t *di = obs_data_first(vals); di != nullptr; obs_data_item_next(&di)) {
		const char *k = obs_data_item_get_name(di);
		if (!k || !k[0])
			continue;
		std::string v;
		switch (obs_data_item_gettype(di)) {
		case OBS_DATA_STRING:
			if (const char *sv = obs_data_item_get_string(di))
				v = sv;
			break;
		case OBS_DATA_BOOLEAN:
			v = obs_data_item_get_bool(di) ? "true" : "false";
			break;
		case OBS_DATA_NUMBER:
			if (obs_data_item_numtype(di) == OBS_DATA_NUM_INT)
				v = std::to_string(obs_data_item_get_int(di));
			else
				v = std::to_string(obs_data_item_get_double(di));
			break;
		default:
			break;
		}
		out->emplace_back(k, v);
	}
}

void handle_obs_ws_request(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	if (g_ws_shutting_down.load(std::memory_order_acquire)) {
		if (response_data) {
			obs_data_set_bool(response_data, "ok", false);
			obs_data_set_string(response_data, "error", "StreamMedia is shutting down.");
		}
		return;
	}
	const char *cmd = static_cast<const char *>(priv_data);
	sm_ws_request_t req;
	req.command = cmd ? cmd : "";

	if (request_data) {
		if (const char *u = obs_data_get_string(request_data, "uuid"))
			req.uuid = u;
		if (const char *sn = obs_data_get_string(request_data, "sourceName"))
			req.source_name = sn;

		if (obs_data_has_user_value(request_data, "positionMs"))
			req.position_ms = obs_data_get_int(request_data, "positionMs");
		else if (obs_data_has_user_value(request_data, "timeMs"))
			req.position_ms = obs_data_get_int(request_data, "timeMs");

		if (obs_data_has_user_value(request_data, "volume"))
			req.volume_percent = obs_data_get_double(request_data, "volume");
		else if (obs_data_has_user_value(request_data, "volumePercent"))
			req.volume_percent = obs_data_get_double(request_data, "volumePercent");

		if (req.command == "SetVideo") {
			if (const char *fp = obs_data_get_string(request_data, "filePath"); fp && fp[0])
				req.string_arg = fp;
			else if (const char *f = obs_data_get_string(request_data, "file"); f && f[0])
				req.string_arg = f;
			else if (const char *vf = obs_data_get_string(request_data, "videoFile"); vf && vf[0])
				req.string_arg = vf;
			if (obs_data_has_user_value(request_data, "autoplay")) {
				req.has_extra_bool = true;
				req.extra_bool = obs_data_get_bool(request_data, "autoplay");
			}
		} else if (req.command == "SetOverlayUrl") {
			if (const char *u = obs_data_get_string(request_data, "url"); u && u[0])
				req.string_arg = u;
			else if (const char *lf = obs_data_get_string(request_data, "localFile"); lf && lf[0])
				req.string_arg = lf;
			if (obs_data_has_user_value(request_data, "isLocalFile")) {
				req.has_extra_bool = true;
				req.extra_bool = obs_data_get_bool(request_data, "isLocalFile");
			}
		} else if (req.command == "SetLooping") {
			req.has_bool_arg = true;
			req.bool_arg = obs_data_has_user_value(request_data, "looping")
					       ? obs_data_get_bool(request_data, "looping")
					       : obs_data_get_bool(request_data, "loop");
		} else if (req.command == "SetOverlayVisible") {
			req.has_bool_arg = true;
			req.bool_arg = obs_data_get_bool(request_data, "visible");
		} else if (req.command == "SetStopStreamOnVideoEnd") {
			req.has_bool_arg = true;
			req.bool_arg = obs_data_has_user_value(request_data, "enabled")
					       ? obs_data_get_bool(request_data, "enabled")
					       : obs_data_get_bool(request_data, "stopStreamOnVideoEnd");
		} else if (req.command == "SetStopStreamOnPlaylistEnd") {
			req.has_bool_arg = true;
			req.bool_arg = obs_data_has_user_value(request_data, "enabled")
					       ? obs_data_get_bool(request_data, "enabled")
					       : obs_data_get_bool(request_data, "stopStreamOnPlaylistEnd");
		} else if (req.command == "GetStreamOutputs") {
			req.has_bool_arg = true;
			req.bool_arg = obs_data_has_user_value(request_data, "includeOffline")
					       ? obs_data_get_bool(request_data, "includeOffline")
					       : true;
		} else if (req.command == "PlayPlaylistItem" || req.command == "PlayItemToProgram") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (obs_data_has_user_value(request_data, "index"))
				req.index_arg = static_cast<int>(obs_data_get_int(request_data, "index"));
		} else if (req.command == "SetPlaylistModes") {
			if (obs_data_has_user_value(request_data, "sequentialPlayback")) {
				req.has_bool_arg = true;
				req.bool_arg = obs_data_get_bool(request_data, "sequentialPlayback");
			}
			if (obs_data_has_user_value(request_data, "playlistLoop")) {
				req.has_extra_bool = true;
				req.extra_bool = obs_data_get_bool(request_data, "playlistLoop");
			}
		} else if (req.command == "SetItemPlayed") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			req.has_bool_arg = true;
			req.bool_arg = obs_data_get_bool(request_data, "played");
		} else if (req.command == "SetItemColor") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (const char *cstr = obs_data_get_string(request_data, "colorTag"); cstr && cstr[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = cstr;
			} else if (obs_data_has_user_value(request_data, "colorTag")) {
				req.has_secondary_int_arg = true;
				req.secondary_int_arg = static_cast<int>(obs_data_get_int(request_data, "colorTag"));
			}
		} else if (req.command == "SetItemNote") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (const char *n = obs_data_get_string(request_data, "note")) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = n;
			}
		} else if (req.command == "ReorderItem") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (obs_data_has_user_value(request_data, "targetIndex"))
				req.index_arg = static_cast<int>(obs_data_get_int(request_data, "targetIndex"));
			else if (obs_data_has_user_value(request_data, "index"))
				req.index_arg = static_cast<int>(obs_data_get_int(request_data, "index"));
		} else if (req.command == "SetNextItem") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
		} else if (req.command == "SetItemSpeed") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (obs_data_has_user_value(request_data, "speedPercent")) {
				req.has_secondary_int_arg = true;
				req.secondary_int_arg =
					static_cast<int>(obs_data_get_int(request_data, "speedPercent"));
			}
		} else if (req.command == "SetItemTransition") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
			if (const char *tstr = obs_data_get_string(request_data, "transitionType"); tstr && tstr[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = tstr;
			} else if (obs_data_has_user_value(request_data, "transitionType")) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sm_transition_type_to_string(sm_transition_type_from_int(
					static_cast<int>(obs_data_get_int(request_data, "transitionType"))));
			}
			if (obs_data_has_user_value(request_data, "durationMs")) {
				req.has_secondary_int_arg = true;
				req.secondary_int_arg = static_cast<int>(obs_data_get_int(request_data, "durationMs"));
			} else if (obs_data_has_user_value(request_data, "crossfadeMs")) {
				req.has_secondary_int_arg = true;
				req.secondary_int_arg =
					static_cast<int>(obs_data_get_int(request_data, "crossfadeMs"));
			}
		} else if (req.command == "PlayBlock" || req.command == "PlayBlockToProgram") {
			if (const char *id = obs_data_get_string(request_data, "blockId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "itemId"); id2 && id2[0])
				req.string_arg = id2;
			else if (const char *id3 = obs_data_get_string(request_data, "id"); id3 && id3[0])
				req.string_arg = id3;
		} else if (req.command == "DuplicateItem") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
		} else if (req.command == "GetItemTemplateState") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
		} else if (req.command == "ActivateTemplateEntry") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
			if (const char *eid = obs_data_get_string(request_data, "entryId"); eid && eid[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = eid;
			}
			req.has_bool_arg = obs_data_has_user_value(request_data, "respectLinks");
			req.bool_arg = req.has_bool_arg ? obs_data_get_bool(request_data, "respectLinks") : true;
			req.has_extra_bool = obs_data_has_user_value(request_data, "toggleOff");
			req.extra_bool = req.has_extra_bool ? obs_data_get_bool(request_data, "toggleOff") : true;
		} else if (req.command == "SetTemplateLinksEnabled") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			req.has_bool_arg = true;
			req.bool_arg = obs_data_get_bool(request_data, "enabled");
		} else if (req.command == "ClearTemplateOverlay") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
		} else if (req.command == "UpsertTemplateEntry") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
			if (const char *eid = obs_data_get_string(request_data, "entryId"); eid && eid[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = eid;
			}
			if (const char *lo = obs_data_get_string(request_data, "labelOverride"); lo && lo[0])
				req.label_override = lo;
			if (obs_data_has_user_value(request_data, "activate")) {
				req.has_bool_arg = true;
				req.bool_arg = obs_data_get_bool(request_data, "activate");
			}
			if (obs_data_t *vals = obs_data_get_obj(request_data, "values")) {
				extract_key_values_from_obs_data(vals, &req.key_values);
				obs_data_release(vals);
			}
		} else if (req.command == "DeleteTemplateEntry") {
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
			if (const char *eid = obs_data_get_string(request_data, "entryId"); eid && eid[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = eid;
			}
		} else if (req.command == "GetOverlayTemplateSource") {
			if (const char *tid = obs_data_get_string(request_data, "templateId"); tid && tid[0])
				req.string_arg = tid;
			else if (const char *id2 = obs_data_get_string(request_data, "id"); id2 && id2[0])
				req.string_arg = id2;
		} else if (req.command == "SaveOverlayTemplate") {
			if (const char *tid = obs_data_get_string(request_data, "templateId"); tid && tid[0])
				req.string_arg = tid;
			if (const char *html = obs_data_get_string(request_data, "html")) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = html;
			}
			req.has_bool_arg = obs_data_has_user_value(request_data, "overwrite");
			req.bool_arg = req.has_bool_arg ? obs_data_get_bool(request_data, "overwrite") : true;
		} else if (req.command == "DuplicateOverlayTemplate") {
			if (const char *sid = obs_data_get_string(request_data, "sourceTemplateId"); sid && sid[0])
				req.string_arg = sid;
			else if (const char *tid = obs_data_get_string(request_data, "templateId"); tid && tid[0])
				req.string_arg = tid;
			if (const char *nid = obs_data_get_string(request_data, "newId"); nid && nid[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = nid;
			}
			if (const char *nn = obs_data_get_string(request_data, "newName"); nn && nn[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = nn;
			}
		} else if (req.command == "DeleteOverlayTemplate") {
			if (const char *tid = obs_data_get_string(request_data, "templateId"); tid && tid[0])
				req.string_arg = tid;
			req.has_bool_arg = obs_data_has_user_value(request_data, "deleteFile");
			req.bool_arg = req.has_bool_arg ? obs_data_get_bool(request_data, "deleteFile") : true;
		} else if (req.command == "ListOverlaySources") {
			req.has_bool_arg = obs_data_has_user_value(request_data, "currentSceneOnly");
			req.bool_arg = req.has_bool_arg ? obs_data_get_bool(request_data, "currentSceneOnly") : false;
		} else if (req.command == "GetOverlaySourceState") {
			if (const char *ou = obs_data_get_string(request_data, "overlayUuid"); ou && ou[0])
				req.overlay_uuid = ou;
			else if (const char *u = obs_data_get_string(request_data, "uuid"); u && u[0])
				req.overlay_uuid = u;
		} else if (req.command == "ActivateOverlayEntry" || req.command == "ClearOverlaySource" ||
			   req.command == "UpsertOverlayEntry" || req.command == "DeleteOverlayEntry") {
			if (const char *ou = obs_data_get_string(request_data, "overlayUuid"); ou && ou[0])
				req.overlay_uuid = ou;
			else if (const char *u = obs_data_get_string(request_data, "uuid"); u && u[0])
				req.overlay_uuid = u;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
			if (const char *eid = obs_data_get_string(request_data, "entryId"); eid && eid[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = eid;
			}
			if (const char *lo = obs_data_get_string(request_data, "labelOverride"); lo && lo[0])
				req.label_override = lo;
			if (req.command == "ActivateOverlayEntry") {
				req.has_bool_arg = obs_data_has_user_value(request_data, "respectLinks");
				req.bool_arg = req.has_bool_arg ? obs_data_get_bool(request_data, "respectLinks") : true;
				req.has_extra_bool = obs_data_has_user_value(request_data, "toggleOff");
				req.extra_bool = req.has_extra_bool ? obs_data_get_bool(request_data, "toggleOff") : true;
			} else if (req.command == "UpsertOverlayEntry") {
				req.has_bool_arg = obs_data_has_user_value(request_data, "activate");
				req.bool_arg = req.has_bool_arg && obs_data_get_bool(request_data, "activate");
				if (obs_data_t *vals = obs_data_get_obj(request_data, "values")) {
					extract_key_values_from_obs_data(vals, &req.key_values);
					obs_data_release(vals);
				}
			}
		} else if (req.command == "AdjustOverlayCounter" || req.command == "ControlOverlayTimer") {
			if (const char *ou = obs_data_get_string(request_data, "overlayUuid"); ou && ou[0])
				req.overlay_uuid = ou;
			if (const char *id = obs_data_get_string(request_data, "itemId"); id && id[0])
				req.string_arg = id;
			if (const char *sk = obs_data_get_string(request_data, "slotKey"); sk && sk[0]) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = sk;
			}
			if (const char *eid = obs_data_get_string(request_data, "entryId"); eid && eid[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = eid;
			}
			if (const char *fk = obs_data_get_string(request_data, "fieldKey"); fk && fk[0])
				req.field_key = fk;
			if (obs_data_has_user_value(request_data, "delta"))
				req.delta_arg = static_cast<int>(obs_data_get_int(request_data, "delta"));
			if (const char *act = obs_data_get_string(request_data, "action"); act && act[0])
				req.action_arg = act;
			if (obs_data_has_user_value(request_data, "seconds"))
				req.seconds_arg = static_cast<int>(obs_data_get_int(request_data, "seconds"));
			if (const char *dir = obs_data_get_string(request_data, "direction"); dir && dir[0])
				req.direction_arg = dir;
		} else if (req.command == "PreviewOverlayTemplate" || req.command == "ClearOverlayPreview") {
			if (const char *ou = obs_data_get_string(request_data, "overlayUuid"); ou && ou[0])
				req.overlay_uuid = ou;
			if (const char *html = obs_data_get_string(request_data, "html")) {
				req.has_secondary_string_arg = true;
				req.secondary_string_arg = html;
			}
			if (obs_data_t *pl = obs_data_get_obj(request_data, "payload")) {
				if (const char *pj = obs_data_get_json(pl)) {
					req.has_tertiary_string_arg = true;
					req.tertiary_string_arg = pj;
				}
				obs_data_release(pl);
			} else if (const char *pj = obs_data_get_string(request_data, "payloadJson"); pj && pj[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = pj;
			} else if (const char *ej = obs_data_get_string(request_data, "eventJson"); ej && ej[0]) {
				req.has_tertiary_string_arg = true;
				req.tertiary_string_arg = ej;
			}
		}
	}

	const sm_ws_response_t res = sm_websocket_router_t::instance().dispatch(req);
	if (!response_data)
		return;

	obs_data_set_bool(response_data, "ok", res.ok);
	obs_data_set_string(response_data, "command", res.command.c_str());
	if (!res.uuid.empty())
		obs_data_set_string(response_data, "uuid", res.uuid.c_str());
	if (!res.source_name.empty())
		obs_data_set_string(response_data, "sourceName", res.source_name.c_str());
	if (!res.error.empty())
		obs_data_set_string(response_data, "error", res.error.c_str());
	if (!res.entry_id.empty()) {
		obs_data_set_string(response_data, "entryId", res.entry_id.c_str());
		obs_data_set_bool(response_data, "created", res.entry_created);
	}
	if (res.has_instances) {
		obs_data_array_t *arr = obs_data_array_create();
		for (const auto &inst : res.instances) {
			obs_data_t *obj = obs_data_create();
			obs_data_set_string(obj, "uuid", inst.uuid.c_str());
			obs_data_set_string(obj, "obsUuid", inst.obs_uuid.c_str());
			obs_data_set_string(obj, "sourceName", inst.source_name.c_str());
			obs_data_set_bool(obj, "inProgram", inst.in_program);
			obs_data_set_bool(obj, "inPreview", inst.in_preview);
			obs_data_set_int(obj, "itemCount", inst.item_count);
			obs_data_array_push_back(arr, obj);
			obs_data_release(obj);
		}
		obs_data_set_array(response_data, "instances", arr);
		obs_data_array_release(arr);
	}

	if (res.has_media_status) {
		obs_data_t *media_obj = obs_data_create();
		write_media_status_to_obs_data(res.media_status, media_obj);
		obs_data_set_obj(response_data, "media", media_obj);
		obs_data_release(media_obj);
	}
	if (res.has_overlay_status) {
		obs_data_t *overlay_obj = obs_data_create();
		write_overlay_status_to_obs_data(res.overlay_status, overlay_obj);
		obs_data_set_obj(response_data, "overlay", overlay_obj);
		obs_data_release(overlay_obj);
	}
	if (res.has_playlist) {
		write_playlist_to_obs_data(res.playlist_items, res.active_item_id, res.queued_next_item_id,
					   res.sequential_playback, res.playlist_loop, response_data);
		obs_data_set_bool(response_data, "stopStreamOnPlaylistEnd", res.stop_stream_on_playlist_end);
	}
	if (res.has_stream_outputs) {
		bool any_active = false;
		obs_data_array_t *arr = obs_data_array_create();
		for (const auto &out_info : res.stream_outputs) {
			if (out_info.is_active || out_info.is_reconnecting)
				any_active = true;
			obs_data_t *obj = obs_data_create();
			obs_data_set_string(obj, "rawName", out_info.raw_name.c_str());
			obs_data_set_string(obj, "displayName", out_info.display_name.c_str());
			obs_data_set_string(obj, "provider", out_info.provider.c_str());
			obs_data_set_bool(obj, "isObsMain", out_info.is_obs_main);
			obs_data_set_bool(obj, "isActive", out_info.is_active);
			obs_data_set_bool(obj, "isReconnecting", out_info.is_reconnecting);
			obs_data_array_push_back(arr, obj);
			obs_data_release(obj);
		}
		obs_data_set_bool(response_data, "hasAnyActiveStream", any_active);
		obs_data_set_array(response_data, "outputs", arr);
		obs_data_array_release(arr);
	}
	if (res.has_overlay_templates) {
		const std::string wrapped = "{\"templates\":" + sm_template_defs_to_json_array(res.overlay_templates) + "}";
		obs_data_t *parsed = obs_data_create_from_json(wrapped.c_str());
		if (parsed) {
			obs_data_array_t *arr = obs_data_get_array(parsed, "templates");
			if (arr) {
				obs_data_set_array(response_data, "templates", arr);
				obs_data_array_release(arr);
			}
			obs_data_release(parsed);
		}
	}
	if (!res.template_id.empty())
		obs_data_set_string(response_data, "templateId", res.template_id.c_str());
	if (res.has_template_def || res.has_template_html)
		obs_data_set_bool(response_data, "isBuiltin", res.template_is_builtin);
	if (res.command == "SaveOverlayTemplate" || res.command == "DuplicateOverlayTemplate") {
		obs_data_set_bool(response_data, "created", res.template_created);
		obs_data_set_bool(response_data, "clonedFromBuiltin", res.template_cloned_from_builtin);
		obs_data_set_int(response_data, "reloadedSources", res.reloaded_sources);
	}
	if (res.command == "DeleteOverlayTemplate")
		obs_data_set_bool(response_data, "deletedFile", res.template_deleted_file);
	if (res.has_template_def) {
		const std::string def_json = sm_template_def_to_json(res.template_def);
		obs_data_t *parsed = obs_data_create_from_json(def_json.c_str());
		if (parsed) {
			obs_data_set_obj(response_data, "template", parsed);
			obs_data_release(parsed);
		}
	}
	if (res.has_template_html)
		obs_data_set_string(response_data, "html", res.template_html.c_str());
	if (res.has_raw_json && !res.raw_json.empty()) {
		obs_data_t *parsed = obs_data_create_from_json(res.raw_json.c_str());
		if (parsed) {
			obs_data_set_obj(response_data,
					 res.command == "GetOverlaySourceState" ? "overlaySource" : "templateState",
					 parsed);
			obs_data_release(parsed);
		}
	}
	if (res.has_overlay_sources_json && !res.overlay_sources_json.empty()) {
		const std::string wrapped = "{\"sources\":" + res.overlay_sources_json + "}";
		obs_data_t *parsed = obs_data_create_from_json(wrapped.c_str());
		if (parsed) {
			obs_data_array_t *arr = obs_data_get_array(parsed, "sources");
			if (arr) {
				obs_data_set_array(response_data, "sources", arr);
				obs_data_array_release(arr);
			}
			obs_data_release(parsed);
		}
	}
	if (res.has_counter_value)
		obs_data_set_int(response_data, "value", res.counter_value);
	if (res.has_timer_raw) {
		obs_data_set_string(response_data, "timerRaw", res.timer_raw.c_str());
		obs_data_set_string(response_data, "timerDisplay", res.timer_display.c_str());
	}
	if (res.command == "PreviewOverlayTemplate" || res.command == "ClearOverlayPreview")
		obs_data_set_bool(response_data, "previewActive", res.preview_active);
	if (res.has_full_state) {
		obs_data_set_int(response_data, "canvasWidth", res.full_state.canvas_width);
		obs_data_set_int(response_data, "canvasHeight", res.full_state.canvas_height);
		obs_data_set_bool(response_data, "stopStreamOnVideoEnd", res.full_state.stop_stream_on_video_end);
		obs_data_set_bool(response_data, "stopStreamOnPlaylistEnd",
				  res.full_state.stop_stream_on_playlist_end);
		obs_data_set_bool(response_data, "inProgram", res.full_state.in_program);
		obs_data_set_bool(response_data, "inPreview", res.full_state.in_preview);
		obs_data_set_string(response_data, "activeBlockId", res.full_state.active_block_id.c_str());
		obs_data_set_string(response_data, "queuedNextItemId", res.full_state.queued_next_item_id.c_str());
		obs_data_set_string(response_data, "resolvedNextItemId", res.full_state.resolved_next_item_id.c_str());
		obs_data_set_string(response_data, "resolvedNextTitle", res.full_state.resolved_next_title.c_str());
		obs_data_set_string(response_data, "sourceTemplateId", res.full_state.source_template_id.c_str());

		obs_data_t *media_obj = obs_data_create();
		write_media_status_to_obs_data(res.full_state.media, media_obj);
		obs_data_set_obj(response_data, "media", media_obj);
		obs_data_release(media_obj);

		obs_data_t *overlay_obj = obs_data_create();
		write_overlay_status_to_obs_data(res.full_state.overlay, overlay_obj);
		obs_data_set_obj(response_data, "overlay", overlay_obj);
		obs_data_release(overlay_obj);

		obs_data_t *pl_obj = obs_data_create();
		write_playlist_to_obs_data(res.full_state.playlist, res.full_state.active_item_id,
					   res.full_state.queued_next_item_id, res.full_state.sequential_playback,
					   res.full_state.playlist_loop, pl_obj);
		obs_data_set_obj(response_data, "playlist", pl_obj);
		obs_data_release(pl_obj);
	}
}

#endif

sm_item_color_t parse_item_color_arg(const sm_ws_request_t &req)
{
	if (req.has_secondary_string_arg) {
		std::string low = req.secondary_string_arg;
		std::transform(low.begin(), low.end(), low.begin(),
			       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (low == "blue" || low == "1")
			return sm_item_color_t::SM_COLOR_BLUE;
		if (low == "purple" || low == "2")
			return sm_item_color_t::SM_COLOR_PURPLE;
		if (low == "red" || low == "3")
			return sm_item_color_t::SM_COLOR_RED;
		if (low == "green" || low == "4")
			return sm_item_color_t::SM_COLOR_GREEN;
		if (low == "amber" || low == "yellow" || low == "5")
			return sm_item_color_t::SM_COLOR_AMBER;
		return sm_item_color_t::SM_COLOR_NONE;
	}
	if (req.has_secondary_int_arg)
		return sm_item_color_from_int(req.secondary_int_arg);
	return sm_item_color_t::SM_COLOR_NONE;
}

} // namespace

sm_websocket_router_t &sm_websocket_router_t::instance()
{
	static sm_websocket_router_t singleton;
	return singleton;
}

const std::vector<std::string> &sm_websocket_router_t::supported_commands()
{
	static const std::vector<std::string> cmds = {
		"Play",
		"Pause",
		"Stop",
		"Restart",
		"Seek",
		"SetVideo",
		"SetVolume",
		"SetLooping",
		"GetMediaStatus",
		"SetOverlayVisible",
		"SetOverlayUrl",
		"ReloadOverlay",
		"GetOverlayStatus",
		"SetStopStreamOnVideoEnd",
		"SetStopStreamOnPlaylistEnd",
		"GetStreamOutputs",
		"GetStreamMediaState",
		"GetPlaylist",
		"PlayPlaylistItem",
		"PlayItemToProgram",
		"SendToProgram",
		"NextPlaylistItem",
		"PreviousPlaylistItem",
		"SetPlaylistModes",
		"SetItemPlayed",
		"ResetPlayed",
		"SetItemColor",
		"SetItemNote",
		"ReorderItem",
		"SetNextItem",
		"SetItemSpeed",
		"SetItemTransition",
		"PlayBlock",
		"PlayBlockToProgram",
		"DuplicateItem",
		"GetOverlayTemplates",
		"GetOverlayTemplateSource",
		"SaveOverlayTemplate",
		"DuplicateOverlayTemplate",
		"DeleteOverlayTemplate",
		"GetItemTemplateState",
		"ActivateTemplateEntry",
		"SetTemplateLinksEnabled",
		"ClearTemplateOverlay",
		"UpsertTemplateEntry",
		"DeleteTemplateEntry",
		"ListInstances",
		"ListOverlaySources",
		"GetOverlaySourceState",
		"ActivateOverlayEntry",
		"ClearOverlaySource",
		"UpsertOverlayEntry",
		"DeleteOverlayEntry",
		"AdjustOverlayCounter",
		"ControlOverlayTimer",
		"PreviewOverlayTemplate",
		"ClearOverlayPreview",
	};
	return cmds;
}

void sm_websocket_router_t::register_instance(const std::string &uuid, sm_ws_target_t *target)
{
	if (uuid.empty() || !target)
		return;
	std::unique_lock<std::shared_mutex> lock(instances_mutex_);
	instances_[uuid] = target;
}

void sm_websocket_router_t::unregister_instance(const std::string &uuid)
{
	if (uuid.empty())
		return;
	std::unique_lock<std::shared_mutex> lock(instances_mutex_);
	instances_.erase(uuid);
}

std::vector<std::string> sm_websocket_router_t::registered_uuids() const
{
	std::shared_lock<std::shared_mutex> lock(instances_mutex_);
	std::vector<std::string> out;
	out.reserve(instances_.size());
	for (const auto &kv : instances_)
		out.push_back(kv.first);
	return out;
}

sm_ws_target_t *sm_websocket_router_t::resolve_target_locked(const sm_ws_request_t &req) const
{
	if (!req.uuid.empty()) {
		if (const auto it = instances_.find(req.uuid); it != instances_.end())
			return it->second;
		// Also accept OBS's native source UUID (returned by GetInputList -> inputUuid)
		for (const auto &kv : instances_) {
			if (kv.second && !kv.second->obs_uuid().empty() && kv.second->obs_uuid() == req.uuid)
				return kv.second;
		}
	}
	if (!req.source_name.empty()) {
		for (const auto &kv : instances_) {
			if (kv.second && kv.second->source_name() == req.source_name)
				return kv.second;
		}
		return nullptr;
	}
	if (!req.uuid.empty())
		return nullptr;
	if (instances_.size() == 1)
		return instances_.begin()->second;
	return nullptr;
}

sm_ws_response_t sm_websocket_router_t::dispatch(const sm_ws_request_t &req)
{
	sm_ws_response_t res;
	res.command = req.command;

	sm_ws_template_store_hooks_t hooks;
	{
		std::lock_guard<std::mutex> hlock(template_hooks_mutex_);
		hooks = template_hooks_;
	}

	if (req.command == "GetOverlayTemplates" && hooks.list_all) {
		res.ok = true;
		res.has_overlay_templates = true;
		res.overlay_templates = hooks.list_all();
		return res;
	}
	if (req.command == "GetOverlayTemplateSource") {
		if (!hooks.read_source) {
			res.error = "Leitura de código de template indisponível.";
			return res;
		}
		std::string html;
		sm_overlay_template_def_t def;
		std::string err;
		if (!hooks.read_source(req.string_arg, &html, &def, &err)) {
			res.error = err.empty() ? "Template não encontrado." : err;
			return res;
		}
		res.ok = true;
		res.template_id = def.id;
		res.template_is_builtin = def.is_builtin;
		res.has_template_def = true;
		res.template_def = std::move(def);
		res.has_template_html = true;
		res.template_html = std::move(html);
		return res;
	}
	if (req.command == "SaveOverlayTemplate") {
		if (!hooks.save_custom) {
			res.error = "Gravação de template indisponível.";
			return res;
		}
		const bool overwrite = req.has_bool_arg ? req.bool_arg : true;
		int reloaded = 0;
		const sm_template_save_result_t save_res =
			hooks.save_custom(req.string_arg, req.secondary_string_arg, overwrite, &reloaded);
		if (!save_res.ok) {
			res.error = save_res.error.empty() ? "Falha ao salvar template." : save_res.error;
			return res;
		}
		res.ok = true;
		res.template_id = save_res.def.id;
		res.template_is_builtin = false;
		res.template_created = save_res.created;
		res.template_cloned_from_builtin = save_res.cloned_from_builtin;
		res.reloaded_sources = reloaded;
		res.has_template_def = true;
		res.template_def = save_res.def;
		const size_t total = hooks.list_all ? hooks.list_all().size() : 0;
		sm_websocket_emit_templates_changed(res.template_id, "saved", total);
		return res;
	}
	if (req.command == "DuplicateOverlayTemplate") {
		if (!hooks.duplicate_custom) {
			res.error = "Duplicação de template indisponível.";
			return res;
		}
		const sm_template_save_result_t dup_res =
			hooks.duplicate_custom(req.string_arg, req.secondary_string_arg, req.tertiary_string_arg);
		if (!dup_res.ok) {
			res.error = dup_res.error.empty() ? "Falha ao duplicar template." : dup_res.error;
			return res;
		}
		res.ok = true;
		res.template_id = dup_res.def.id;
		res.template_is_builtin = false;
		res.template_created = true;
		res.template_cloned_from_builtin = dup_res.cloned_from_builtin;
		res.has_template_def = true;
		res.template_def = dup_res.def;
		if (hooks.read_source) {
			std::string html;
			if (hooks.read_source(dup_res.def.id, &html, nullptr, nullptr)) {
				res.has_template_html = true;
				res.template_html = std::move(html);
			}
		}
		const size_t total = hooks.list_all ? hooks.list_all().size() : 0;
		sm_websocket_emit_templates_changed(res.template_id, "duplicated", total);
		return res;
	}
	if (req.command == "DeleteOverlayTemplate") {
		if (!hooks.delete_custom) {
			res.error = "Exclusão de template indisponível.";
			return res;
		}
		const bool delete_file = req.has_bool_arg ? req.bool_arg : true;
		bool deleted_file = false;
		std::string err;
		if (!hooks.delete_custom(req.string_arg, delete_file, &deleted_file, &err)) {
			res.error = err.empty() ? "Não foi possível remover o template." : err;
			return res;
		}
		res.ok = true;
		res.template_id = req.string_arg;
		res.template_deleted_file = deleted_file;
		const size_t total = hooks.list_all ? hooks.list_all().size() : 0;
		sm_websocket_emit_templates_changed(res.template_id, "deleted", total);
		return res;
	}

	sm_ws_overlay_source_hooks_t ov_hooks;
	{
		std::lock_guard<std::mutex> olock(overlay_hooks_mutex_);
		ov_hooks = overlay_hooks_;
	}
	const std::vector<sm_overlay_template_def_t> reg_cache =
		hooks.list_all ? hooks.list_all() : std::vector<sm_overlay_template_def_t>{};

	if (req.command == "ListOverlaySources") {
		if (!ov_hooks.list_sources) {
			res.error = "Fontes StreamMedia Overlay indisponíveis.";
			return res;
		}
		const auto list = ov_hooks.list_sources(req.has_bool_arg && req.bool_arg);
		std::ostringstream oss;
		oss << "[";
		for (size_t i = 0; i < list.size(); ++i) {
			if (i > 0)
				oss << ",";
			oss << sm_overlay_snapshot_to_json(list[i], reg_cache);
		}
		oss << "]";
		res.ok = true;
		res.has_overlay_sources_json = true;
		res.overlay_sources_json = oss.str();
		return res;
	}
	if (req.command == "GetOverlaySourceState") {
		if (!ov_hooks.get_snapshot) {
			res.error = "Fonte StreamMedia Overlay indisponível.";
			return res;
		}
		const std::string ou = !req.overlay_uuid.empty() ? req.overlay_uuid : req.uuid;
		const auto snap = ov_hooks.get_snapshot(ou);
		if (!snap.found) {
			res.error = "Fonte StreamMedia Overlay não encontrada.";
			return res;
		}
		res.ok = true;
		res.uuid = snap.uuid;
		res.source_name = snap.source_name;
		res.has_raw_json = true;
		res.raw_json = sm_overlay_snapshot_to_json(snap, reg_cache);
		return res;
	}
	if (req.command == "ActivateOverlayEntry") {
		const std::string ou = !req.overlay_uuid.empty() ? req.overlay_uuid : req.uuid;
		const bool respect = req.has_bool_arg ? req.bool_arg : true;
		const bool toggle = req.has_extra_bool ? req.extra_bool : true;
		res.ok = ov_hooks.activate_entry &&
			 ov_hooks.activate_entry(ou, req.secondary_string_arg, req.tertiary_string_arg, respect, toggle);
		if (!res.ok)
			res.error = "Fonte Overlay, slot ou entrada não encontrada.";
		return res;
	}
	if (req.command == "ClearOverlaySource") {
		const std::string ou = !req.overlay_uuid.empty() ? req.overlay_uuid : req.uuid;
		res.ok = ov_hooks.clear_source && ov_hooks.clear_source(ou, req.secondary_string_arg);
		if (!res.ok)
			res.error = "Fonte StreamMedia Overlay não encontrada.";
		return res;
	}
	if (req.command == "UpsertOverlayEntry") {
		const std::string ou = !req.overlay_uuid.empty() ? req.overlay_uuid : req.uuid;
		const bool act = req.has_bool_arg && req.bool_arg;
		std::string eid;
		res.ok = ov_hooks.upsert_entry &&
			 ov_hooks.upsert_entry(ou, req.secondary_string_arg, req.tertiary_string_arg,
					       req.label_override, req.key_values, act, &eid);
		if (res.ok)
			res.entry_id = eid;
		else
			res.error = "Falha ao atualizar entrada na fonte StreamMedia Overlay.";
		return res;
	}
	if (req.command == "DeleteOverlayEntry") {
		const std::string ou = !req.overlay_uuid.empty() ? req.overlay_uuid : req.uuid;
		res.ok = ov_hooks.delete_entry &&
			 ov_hooks.delete_entry(ou, req.secondary_string_arg, req.tertiary_string_arg);
		if (!res.ok)
			res.error = "Entrada ou fonte StreamMedia Overlay não encontrada.";
		return res;
	}
	if (req.command == "AdjustOverlayCounter" && !req.overlay_uuid.empty()) {
		int next_val = 0;
		res.ok = ov_hooks.adjust_counter &&
			 ov_hooks.adjust_counter(req.overlay_uuid, req.secondary_string_arg, req.tertiary_string_arg,
						 req.field_key, req.delta_arg, &next_val);
		if (res.ok) {
			res.uuid = req.overlay_uuid;
			res.has_counter_value = true;
			res.counter_value = next_val;
		} else {
			res.error = "Não foi possível ajustar o contador na fonte Overlay.";
		}
		return res;
	}
	if (req.command == "ControlOverlayTimer" && !req.overlay_uuid.empty()) {
		std::string next_raw;
		res.ok = ov_hooks.control_timer &&
			 ov_hooks.control_timer(req.overlay_uuid, req.secondary_string_arg, req.tertiary_string_arg,
						req.field_key, req.action_arg, req.seconds_arg, req.direction_arg,
						&next_raw);
		if (res.ok) {
			res.uuid = req.overlay_uuid;
			res.has_timer_raw = true;
			res.timer_raw = next_raw;
			const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
						       std::chrono::system_clock::now().time_since_epoch())
						       .count();
			res.timer_display =
				sm_timer_format_mmss(sm_timer_effective_seconds(sm_timer_state_parse(next_raw), now_ms));
		} else {
			res.error = "Não foi possível controlar o cronômetro na fonte Overlay.";
		}
		return res;
	}
	if (req.command == "PreviewOverlayTemplate" && !req.overlay_uuid.empty()) {
		std::string err;
		res.ok = ov_hooks.preview_html &&
			 ov_hooks.preview_html(req.overlay_uuid, req.secondary_string_arg, req.tertiary_string_arg,
					       &err);
		res.uuid = req.overlay_uuid;
		res.preview_active = res.ok;
		if (!res.ok)
			res.error = err.empty() ? "Falha ao enviar Live Preview para a fonte Overlay." : err;
		return res;
	}
	if (req.command == "ClearOverlayPreview" && !req.overlay_uuid.empty()) {
		res.ok = ov_hooks.clear_preview && ov_hooks.clear_preview(req.overlay_uuid);
		res.uuid = req.overlay_uuid;
		res.preview_active = false;
		if (!res.ok)
			res.error = "Fonte Overlay não encontrada.";
		return res;
	}

	if (req.command == "GetStreamOutputs") {
		const bool include_offline = req.has_bool_arg ? req.bool_arg : true;
		res.ok = true;
		res.has_stream_outputs = true;
		res.stream_outputs = sm_automation_list_stream_outputs(include_offline);
		return res;
	}

	// Hold shared lock across target invocation so unregister_instance() waits for in-flight requests to drain
	std::shared_lock<std::shared_mutex> lock(instances_mutex_);

	if (req.command == "ListInstances") {
		res.ok = true;
		res.has_instances = true;
		res.instances.reserve(instances_.size());
		for (const auto &kv : instances_) {
			sm_ws_target_t *t = kv.second;
			if (!t)
				continue;
			const sm_stream_media_state_t st = t->ws_get_full_state();
			sm_ws_instance_info_t info;
			info.uuid = t->uuid();
			info.obs_uuid = t->obs_uuid();
			info.source_name = t->source_name();
			info.in_program = st.in_program;
			info.in_preview = st.in_preview;
			info.item_count = static_cast<int>(st.playlist.size());
			res.instances.push_back(std::move(info));
		}
		std::sort(res.instances.begin(), res.instances.end(),
			  [](const sm_ws_instance_info_t &a, const sm_ws_instance_info_t &b) {
				  return a.source_name < b.source_name;
			  });
		return res;
	}

	sm_ws_target_t *target = resolve_target_locked(req);
	if (!target) {
		if (req.uuid.empty() && req.source_name.empty() && instances_.size() > 1)
			res.error = "Campo 'uuid' obrigatório quando há múltiplas fontes StreamMedia.";
		else
			res.error = "Instância StreamMedia não encontrada para o UUID informado.";
		return res;
	}
	res.uuid = target->uuid();
	res.source_name = target->source_name();

	if (req.command == "Play") {
		res.ok = target->ws_play();
		if (!res.ok)
			res.error = target->ws_get_media_status().error_message;
	} else if (req.command == "Pause") {
		res.ok = target->ws_pause();
	} else if (req.command == "Stop") {
		res.ok = target->ws_stop();
	} else if (req.command == "Restart") {
		res.ok = target->ws_restart();
	} else if (req.command == "Seek") {
		res.ok = target->ws_seek(req.position_ms);
	} else if (req.command == "SetVideo") {
		res.ok = target->ws_set_video(req.string_arg, req.has_extra_bool, req.extra_bool);
		if (!res.ok)
			res.error = target->ws_get_media_status().error_message;
	} else if (req.command == "SetVolume") {
		res.ok = target->ws_set_volume(req.volume_percent);
	} else if (req.command == "SetLooping") {
		res.ok = target->ws_set_looping(req.bool_arg);
	} else if (req.command == "GetMediaStatus") {
		res.ok = true;
		res.has_media_status = true;
		res.media_status = target->ws_get_media_status();
	} else if (req.command == "SetOverlayVisible") {
		res.ok = target->ws_set_overlay_visible(req.bool_arg);
	} else if (req.command == "SetOverlayUrl") {
		res.ok = target->ws_set_overlay_url(req.string_arg, req.has_extra_bool, req.extra_bool);
	} else if (req.command == "ReloadOverlay") {
		res.ok = target->ws_reload_overlay();
	} else if (req.command == "GetOverlayStatus") {
		res.ok = true;
		res.has_overlay_status = true;
		res.overlay_status = target->ws_get_overlay_status();
	} else if (req.command == "SetStopStreamOnVideoEnd") {
		res.ok = target->ws_set_stop_stream_on_video_end(req.bool_arg);
	} else if (req.command == "SetStopStreamOnPlaylistEnd") {
		res.ok = target->ws_set_stop_stream_on_playlist_end(req.bool_arg);
	} else if (req.command == "GetStreamMediaState") {
		res.ok = true;
		res.has_full_state = true;
		res.full_state = target->ws_get_full_state();
	} else if (req.command == "GetPlaylist") {
		res.ok = true;
		res.has_playlist = true;
		res.playlist_items = target->ws_get_playlist();
		res.active_item_id = target->ws_get_active_item_id();
		res.queued_next_item_id = target->ws_get_queued_next_item_id();
		res.sequential_playback = target->ws_get_sequential_playback();
		res.playlist_loop = target->ws_get_playlist_loop();
		res.stop_stream_on_playlist_end = target->ws_get_full_state().stop_stream_on_playlist_end;
	} else if (req.command == "PlayPlaylistItem") {
		res.ok = target->ws_play_playlist_item(req.string_arg, req.index_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado ou arquivo inválido.";
	} else if (req.command == "PlayItemToProgram") {
		res.ok = target->ws_play_playlist_item_to_program(req.string_arg, req.index_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado ou arquivo inválido.";
	} else if (req.command == "SendToProgram") {
		res.ok = target->ws_send_to_program();
	} else if (req.command == "NextPlaylistItem") {
		res.ok = target->ws_next_playlist_item();
	} else if (req.command == "PreviousPlaylistItem") {
		res.ok = target->ws_previous_playlist_item();
	} else if (req.command == "SetPlaylistModes") {
		res.ok = target->ws_set_playlist_modes(req.has_bool_arg, req.bool_arg, req.has_extra_bool,
						       req.extra_bool);
	} else if (req.command == "SetItemPlayed") {
		res.ok = target->ws_set_item_played(req.string_arg, req.bool_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "ResetPlayed") {
		res.ok = target->ws_reset_played();
	} else if (req.command == "SetItemColor") {
		res.ok = target->ws_set_item_color(req.string_arg, parse_item_color_arg(req));
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "SetItemNote") {
		res.ok = target->ws_set_item_note(req.string_arg, req.secondary_string_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "ReorderItem") {
		res.ok = target->ws_reorder_item(req.string_arg, req.index_arg);
		if (!res.ok)
			res.error = "Não foi possível reordenar o item.";
	} else if (req.command == "SetNextItem") {
		res.ok = target->ws_set_next_item(req.string_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "SetItemSpeed") {
		const int spd = req.has_secondary_int_arg ? req.secondary_int_arg : 100;
		res.ok = target->ws_set_item_speed(req.string_arg, spd);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "SetItemTransition") {
		const sm_transition_type_t tt = req.has_secondary_string_arg
							? sm_transition_type_from_string(req.secondary_string_arg)
							: sm_transition_type_t::SM_TRANSITION_CROSSFADE;
		res.ok = target->ws_set_item_transition(req.string_arg, req.has_secondary_string_arg, tt,
							req.has_secondary_int_arg, req.secondary_int_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "PlayBlock") {
		res.ok = target->ws_play_block(req.string_arg);
		if (!res.ok)
			res.error = "Bloco não encontrado ou sem mídia válida.";
	} else if (req.command == "PlayBlockToProgram") {
		res.ok = target->ws_play_block_to_program(req.string_arg);
		if (!res.ok)
			res.error = "Bloco não encontrado ou sem mídia válida.";
	} else if (req.command == "DuplicateItem") {
		res.ok = target->ws_duplicate_item(req.string_arg);
		if (!res.ok)
			res.error = "Item da playlist não encontrado.";
	} else if (req.command == "GetOverlayTemplates") {
		res.ok = true;
		res.has_overlay_templates = true;
		res.overlay_templates = target->ws_get_overlay_templates();
	} else if (req.command == "GetItemTemplateState") {
		res.ok = true;
		res.has_raw_json = true;
		res.raw_json = target->ws_get_item_template_state_json(req.string_arg);
	} else if (req.command == "ActivateTemplateEntry") {
		const bool respect_links = req.has_bool_arg ? req.bool_arg : true;
		const bool toggle_off = req.has_extra_bool ? req.extra_bool : true;
		res.ok = target->ws_activate_template_entry(req.string_arg, req.secondary_string_arg,
							    req.tertiary_string_arg, respect_links, toggle_off);
		if (!res.ok)
			res.error = "Slot ou registro do template não encontrado.";
	} else if (req.command == "SetTemplateLinksEnabled") {
		res.ok = target->ws_set_template_links_enabled(req.string_arg, req.bool_arg);
		if (!res.ok)
			res.error = "Item ou fonte não encontrado.";
	} else if (req.command == "ClearTemplateOverlay") {
		res.ok = target->ws_clear_template_overlay(req.string_arg, req.secondary_string_arg);
		if (!res.ok)
			res.error = "Item ou fonte não encontrado.";
	} else if (req.command == "UpsertTemplateEntry") {
		std::string out_id;
		bool out_created = false;
		const bool activate = req.has_bool_arg && req.bool_arg;
		res.ok = target->ws_upsert_template_entry(req.string_arg, req.secondary_string_arg,
							  req.tertiary_string_arg, req.label_override, req.key_values,
							  activate, &out_id, &out_created);
		if (res.ok) {
			res.entry_id = out_id;
			res.entry_created = out_created;
		} else {
			res.error = "Não foi possível salvar o registro de GC (verifique itemId e slotKey).";
		}
	} else if (req.command == "DeleteTemplateEntry") {
		res.ok = target->ws_delete_template_entry(req.string_arg, req.secondary_string_arg,
							  req.tertiary_string_arg);
		if (!res.ok)
			res.error = "Registro de GC não encontrado.";
	} else if (req.command == "AdjustOverlayCounter") {
		int next_val = 0;
		res.ok = target->ws_adjust_overlay_counter(req.string_arg, req.secondary_string_arg,
							   req.tertiary_string_arg, req.field_key, req.delta_arg,
							   &next_val);
		if (res.ok) {
			res.has_counter_value = true;
			res.counter_value = next_val;
		} else {
			res.error = "Contador não encontrado no GC desta fonte.";
		}
	} else if (req.command == "ControlOverlayTimer") {
		std::string next_raw;
		res.ok = target->ws_control_overlay_timer(req.string_arg, req.secondary_string_arg,
							  req.tertiary_string_arg, req.field_key, req.action_arg,
							  req.seconds_arg, req.direction_arg, &next_raw);
		if (res.ok) {
			res.has_timer_raw = true;
			res.timer_raw = next_raw;
			const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
						       std::chrono::system_clock::now().time_since_epoch())
						       .count();
			res.timer_display =
				sm_timer_format_mmss(sm_timer_effective_seconds(sm_timer_state_parse(next_raw), now_ms));
		} else {
			res.error = "Cronômetro não encontrado no GC desta fonte.";
		}
	} else if (req.command == "PreviewOverlayTemplate") {
		std::string err;
		res.ok = target->ws_preview_overlay_html(req.secondary_string_arg, req.tertiary_string_arg, &err);
		res.preview_active = res.ok;
		if (!res.ok)
			res.error = err.empty() ? "Falha ao aplicar Live Preview na fonte StreamMedia." : err;
	} else if (req.command == "ClearOverlayPreview") {
		res.ok = target->ws_clear_overlay_preview();
		res.preview_active = false;
	} else {
		res.ok = false;
		res.error = "Comando WebSocket desconhecido: " + req.command;
	}

	return res;
}

void sm_websocket_router_t::emit_event(const sm_ws_event_t &evt)
{
	std::function<void(const sm_ws_event_t &)> sink;
	{
		std::lock_guard<std::mutex> lock(sink_mutex_);
		sink = event_sink_;
	}
	if (sink)
		sink(evt);

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::lock_guard<std::mutex> ws_lock(g_obs_ws_mutex);
	if (!g_obs_ws_vendor)
		return;
	obs_data_t *data = obs_data_create();
	obs_data_set_string(data, "uuid", evt.uuid.c_str());
	obs_data_set_string(data, "sourceName", evt.source_name.c_str());
	if (!evt.state.empty())
		obs_data_set_string(data, "state", evt.state.c_str());
	if (!evt.message.empty())
		obs_data_set_string(data, "message", evt.message.c_str());
	if (!evt.trigger_reason.empty())
		obs_data_set_string(data, "triggerReason", evt.trigger_reason.c_str());
	if (!evt.stopped_outputs.empty()) {
		obs_data_array_t *arr = obs_data_array_create();
		for (const auto &nm : evt.stopped_outputs) {
			obs_data_t *obj = obs_data_create();
			obs_data_set_string(obj, "name", nm.c_str());
			obs_data_array_push_back(arr, obj);
			obs_data_release(obj);
		}
		obs_data_set_array(data, "stoppedOutputs", arr);
		obs_data_array_release(arr);
	}
	obs_data_set_bool(data, "value", evt.bool_value);
	obs_ws_emit_event_raw(g_obs_ws_vendor, evt.event_name.c_str(), data);
	obs_data_release(data);
#endif
}

void sm_websocket_router_t::set_event_sink(std::function<void(const sm_ws_event_t &)> sink)
{
	std::lock_guard<std::mutex> lock(sink_mutex_);
	event_sink_ = std::move(sink);
}

void sm_websocket_router_t::set_template_store_hooks(sm_ws_template_store_hooks_t hooks)
{
	std::lock_guard<std::mutex> lock(template_hooks_mutex_);
	template_hooks_ = std::move(hooks);
}

void sm_websocket_router_t::set_overlay_source_hooks(sm_ws_overlay_source_hooks_t hooks)
{
	std::lock_guard<std::mutex> lock(overlay_hooks_mutex_);
	overlay_hooks_ = std::move(hooks);
}

bool sm_websocket_api_register()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::lock_guard<std::mutex> lock(g_obs_ws_mutex);
	g_ws_shutting_down.store(false, std::memory_order_release);
	if (g_obs_ws_vendor)
		return true;

	g_obs_ws_vendor = obs_ws_register_vendor(SM_VENDOR_NAME);
	if (!g_obs_ws_vendor) {
		blog(LOG_INFO, "[StreamMedia] obs-websocket vendor API unavailable; remote WebSocket disabled");
		return false;
	}

	for (const std::string &cmd : sm_websocket_router_t::supported_commands()) {
		obs_ws_register_request(g_obs_ws_vendor, cmd.c_str(), handle_obs_ws_request,
					const_cast<char *>(cmd.c_str()));
	}
	blog(LOG_INFO, "[StreamMedia] Registered obs-websocket vendor '%s' (%zu commands)", SM_VENDOR_NAME,
	     sm_websocket_router_t::supported_commands().size());
	return true;
#else
	return false;
#endif
}

void sm_websocket_api_unregister()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	g_ws_shutting_down.store(true, std::memory_order_release);
	std::lock_guard<std::mutex> lock(g_obs_ws_mutex);
	g_obs_ws_vendor = nullptr;
	g_obs_ws_ph = nullptr;
#endif
}

bool sm_websocket_api_is_available()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::lock_guard<std::mutex> lock(g_obs_ws_mutex);
	return g_obs_ws_vendor != nullptr;
#else
	return false;
#endif
}

void sm_websocket_emit_media_state(const std::string &uuid, const std::string &source_name,
				   sm_playback_state_t state, const std::string &file_path)
{
	sm_ws_event_t evt;
	evt.event_name = "MediaStateChanged";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = sm_playback_state_to_string(state);
	evt.message = file_path;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_overlay_state(const std::string &uuid, const std::string &source_name,
				     const sm_browser_status_t &status)
{
	sm_ws_event_t evt;
	evt.event_name = "OverlayStateChanged";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = (status.enabled && status.visible) ? "VISIBLE" : "HIDDEN";
	evt.message = status.is_local_file ? status.local_file : status.url;
	evt.bool_value = status.visible;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_automation_triggered(const std::string &uuid, const std::string &source_name,
					     const std::string &trigger_reason,
					     const std::vector<std::string> &stopped_outputs)
{
	sm_ws_event_t evt;
	evt.event_name = "AutomationTriggered";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = "STOP_STREAM_REQUESTED";
	evt.bool_value = true;
	evt.trigger_reason = trigger_reason;
	evt.stopped_outputs = stopped_outputs;
	if (!stopped_outputs.empty()) {
		std::string joined;
		for (size_t i = 0; i < stopped_outputs.size(); ++i) {
			if (i > 0)
				joined += ", ";
			joined += stopped_outputs[i];
		}
		evt.message = joined;
	}
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_cue_point(const std::string &uuid, const std::string &source_name, const std::string &item_id,
				 int64_t remaining_ms)
{
	sm_ws_event_t evt;
	evt.event_name = "MediaCuePointReached";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = item_id;
	evt.message = std::to_string(remaining_ms);
	evt.bool_value = true;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_error(const std::string &uuid, const std::string &source_name, const std::string &message)
{
	sm_ws_event_t evt;
	evt.event_name = "MediaError";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = "ERROR";
	evt.message = message;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_template_state(const std::string &uuid, const std::string &source_name,
				      const std::string &item_id, const std::string &template_id, uint64_t revision)
{
	sm_ws_event_t evt;
	evt.event_name = "TemplateStateChanged";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = item_id;
	evt.message = template_id + "|" + std::to_string(revision);
	evt.bool_value = true;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_playlist_changed(const std::string &uuid, const std::string &source_name, size_t item_count,
					uint64_t revision)
{
	sm_ws_event_t evt;
	evt.event_name = "PlaylistChanged";
	evt.uuid = uuid;
	evt.source_name = source_name;
	evt.state = std::to_string(item_count);
	evt.message = std::to_string(revision);
	evt.bool_value = true;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_templates_changed(const std::string &template_id, const std::string &action, size_t total_count)
{
	sm_ws_event_t evt;
	evt.event_name = "OverlayTemplatesChanged";
	evt.uuid = template_id;
	evt.source_name = std::to_string(total_count);
	evt.state = action;
	evt.message = template_id;
	evt.bool_value = true;
	sm_websocket_router_t::instance().emit_event(evt);
}

void sm_websocket_emit_overlay_sources_changed(const std::string &overlay_uuid, const std::string &source_name,
					       const std::string &action)
{
	sm_ws_event_t evt;
	evt.event_name = "OverlaySourcesChanged";
	evt.uuid = overlay_uuid;
	evt.source_name = source_name;
	evt.state = action;
	evt.message = overlay_uuid;
	evt.bool_value = true;
	sm_websocket_router_t::instance().emit_event(evt);
}

} // namespace sm
