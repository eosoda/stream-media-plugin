/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "overlay/overlay-source.h"

#include "canvas/canvas-manager.h"
#include "plugin-support.h"
#include "stream-media.h"
#include "websocket/websocket-api.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <graphics/graphics.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#endif

namespace sm {

namespace {

void (*g_refresh_overlay_ui_cb)() = nullptr;

void ovl_skip_ws(const std::string &s, size_t &pos)
{
	while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
		++pos;
}

bool ovl_parse_json_string(const std::string &s, size_t &pos, std::string *out)
{
	ovl_skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '"')
		return false;
	++pos;
	std::string res;
	while (pos < s.size()) {
		const char ch = s[pos++];
		if (ch == '"') {
			if (out)
				*out = res;
			return true;
		}
		if (ch == '\\') {
			if (pos >= s.size())
				return false;
			const char esc = s[pos++];
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				res.push_back(esc);
				break;
			case 'b':
				res.push_back('\b');
				break;
			case 'f':
				res.push_back('\f');
				break;
			case 'n':
				res.push_back('\n');
				break;
			case 'r':
				res.push_back('\r');
				break;
			case 't':
				res.push_back('\t');
				break;
			case 'u': {
				auto parse_hex4 = [&](size_t at, uint32_t *out_cp) -> bool {
					if (at + 4 > s.size())
						return false;
					uint32_t v = 0;
					for (size_t k = 0; k < 4; ++k) {
						const char hc = s[at + k];
						uint32_t d = 0;
						if (hc >= '0' && hc <= '9')
							d = static_cast<uint32_t>(hc - '0');
						else if (hc >= 'a' && hc <= 'f')
							d = static_cast<uint32_t>(10 + (hc - 'a'));
						else if (hc >= 'A' && hc <= 'F')
							d = static_cast<uint32_t>(10 + (hc - 'A'));
						else
							return false;
						v = (v << 4) | d;
					}
					*out_cp = v;
					return true;
				};
				uint32_t cp = 0;
				if (!parse_hex4(pos, &cp))
					return false;
				pos += 4;
				if (cp >= 0xD800u && cp <= 0xDBFFu) {
					uint32_t lo = 0;
					if (pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u' &&
					    parse_hex4(pos + 2, &lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
						pos += 6;
						cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
					}
				}
				if (cp < 0x80u) {
					res.push_back(static_cast<char>(cp));
				} else if (cp < 0x800u) {
					res.push_back(static_cast<char>(0xC0u | (cp >> 6)));
					res.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				} else if (cp < 0x10000u) {
					res.push_back(static_cast<char>(0xE0u | (cp >> 12)));
					res.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					res.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				} else {
					res.push_back(static_cast<char>(0xF0u | (cp >> 18)));
					res.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
					res.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					res.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				}
				break;
			}
			default:
				res.push_back(esc);
				break;
			}
		} else {
			res.push_back(ch);
		}
	}
	return false;
}

bool ovl_parse_json_bool(const std::string &s, size_t &pos, bool *out)
{
	ovl_skip_ws(s, pos);
	if (s.compare(pos, 4, "true") == 0) {
		pos += 4;
		if (out)
			*out = true;
		return true;
	}
	if (s.compare(pos, 5, "false") == 0) {
		pos += 5;
		if (out)
			*out = false;
		return true;
	}
	return false;
}

bool ovl_skip_json_value(const std::string &s, size_t &pos)
{
	ovl_skip_ws(s, pos);
	if (pos >= s.size())
		return false;
	const char ch = s[pos];
	if (ch == '"')
		return ovl_parse_json_string(s, pos, nullptr);
	if (ch == '{' || ch == '[') {
		const char close_ch = (ch == '{') ? '}' : ']';
		int depth = 0;
		while (pos < s.size()) {
			const char c = s[pos];
			if (c == '"') {
				if (!ovl_parse_json_string(s, pos, nullptr))
					return false;
				continue;
			}
			if (c == ch)
				++depth;
			else if (c == close_ch) {
				--depth;
				++pos;
				if (depth == 0)
					return true;
				continue;
			}
			++pos;
		}
		return false;
	}
	const size_t start = pos;
	while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
	       !std::isspace(static_cast<unsigned char>(s[pos]))) {
		++pos;
	}
	return pos > start;
}

bool ovl_extract_json_object_slice(const std::string &s, size_t &pos, std::string *out)
{
	ovl_skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	const size_t start = pos;
	if (!ovl_skip_json_value(s, pos))
		return false;
	if (out)
		*out = s.substr(start, pos - start);
	return true;
}

bool ovl_parse_json_string_array(const std::string &s, size_t &pos, std::vector<std::string> *out)
{
	ovl_skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '[')
		return false;
	++pos;
	std::vector<std::string> items;
	ovl_skip_ws(s, pos);
	if (pos < s.size() && s[pos] == ']') {
		++pos;
		if (out)
			*out = std::move(items);
		return true;
	}
	while (pos < s.size()) {
		std::string item;
		if (!ovl_parse_json_string(s, pos, &item))
			return false;
		if (!item.empty())
			items.push_back(std::move(item));
		ovl_skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == ']') {
			++pos;
			if (out)
				*out = std::move(items);
			return true;
		}
		return false;
	}
	return false;
}

bool ovl_parse_global_record(const std::string &s, size_t &pos, sm_global_overlay_record_t *out)
{
	ovl_skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	sm_global_overlay_record_t rec;
	ovl_skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		if (out)
			*out = std::move(rec);
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!ovl_parse_json_string(s, pos, &key))
			return false;
		ovl_skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		ovl_skip_ws(s, pos);

		if (key == "uuid") {
			if (!ovl_parse_json_string(s, pos, &rec.uuid))
				return false;
		} else if (key == "name") {
			if (!ovl_parse_json_string(s, pos, &rec.name))
				return false;
		} else if (key == "template_id") {
			if (!ovl_parse_json_string(s, pos, &rec.template_id))
				return false;
		} else if (key == "audio_enabled") {
			if (!ovl_parse_json_bool(s, pos, &rec.audio_enabled))
				return false;
		} else if (key == "visible") {
			if (!ovl_parse_json_bool(s, pos, &rec.visible))
				return false;
		} else if (key == "template_data") {
			std::string obj_json;
			if (!ovl_extract_json_object_slice(s, pos, &obj_json))
				return false;
			sm_template_data_t parsed;
			if (sm_template_data_from_json(obj_json, &parsed))
				rec.template_data = std::move(parsed);
		} else if (key == "excluded_scenes") {
			if (!ovl_parse_json_string_array(s, pos, &rec.excluded_scenes))
				return false;
		} else {
			if (!ovl_skip_json_value(s, pos))
				return false;
		}

		ovl_skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			if (out)
				*out = std::move(rec);
			return true;
		}
		return false;
	}
	return false;
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

class sm_overlay_source_instance_t;

std::mutex g_overlay_map_mutex;
std::unordered_map<std::string, sm_overlay_source_instance_t *> g_overlay_map;

constexpr uint32_t SM_DSK_INVALID_CHANNEL = UINT32_MAX;
constexpr uint32_t SM_DSK_MIN_CHANNEL = 7; // 0=Program, 1..6=Desktop/Mic audio

struct sm_dsk_entry_t {
	std::string uuid;
	obs_sceneitem_t *item = nullptr; // held via obs_sceneitem_addref
};

std::mutex g_dsk_mutex;
obs_scene_t *g_dsk_scene = nullptr;
uint32_t g_dsk_channel = SM_DSK_INVALID_CHANNEL;
std::string g_last_program_scene_name;
std::vector<sm_dsk_entry_t> g_dsk_entries;

struct sm_overlay_lease_t {
	sm_overlay_source_instance_t *ptr = nullptr;
	obs_source_t *source_ref = nullptr;

	sm_overlay_lease_t() = default;
	sm_overlay_lease_t(sm_overlay_source_instance_t *p, obs_source_t *ref) : ptr(p), source_ref(ref) {}
	~sm_overlay_lease_t()
	{
		if (source_ref)
			obs_source_release(source_ref);
	}
	sm_overlay_lease_t(const sm_overlay_lease_t &) = delete;
	sm_overlay_lease_t &operator=(const sm_overlay_lease_t &) = delete;
	sm_overlay_lease_t(sm_overlay_lease_t &&other) noexcept : ptr(other.ptr), source_ref(other.source_ref)
	{
		other.ptr = nullptr;
		other.source_ref = nullptr;
	}
	sm_overlay_lease_t &operator=(sm_overlay_lease_t &&other) noexcept
	{
		if (this != &other) {
			if (source_ref)
				obs_source_release(source_ref);
			ptr = other.ptr;
			source_ref = other.source_ref;
			other.ptr = nullptr;
			other.source_ref = nullptr;
		}
		return *this;
	}
	explicit operator bool() const { return ptr != nullptr; }
	sm_overlay_source_instance_t *operator->() const { return ptr; }
};

void schedule_overlay_ui_refresh()
{
	if (!g_refresh_overlay_ui_cb)
		return;
	if (obs_in_task_thread(OBS_TASK_UI)) {
		g_refresh_overlay_ui_cb();
		return;
	}
	obs_queue_task(
		OBS_TASK_UI,
		[](void *) {
			if (g_refresh_overlay_ui_cb)
				g_refresh_overlay_ui_cb();
		},
		nullptr, false);
}

obs_source_t *get_editable_scene_source_ovl()
{
	if (obs_frontend_preview_program_mode_active()) {
		obs_source_t *preview = obs_frontend_get_current_preview_scene();
		if (preview)
			return preview;
	}
	return obs_frontend_get_current_scene();
}

std::string build_unique_overlay_source_name(const std::string &requested);

void materialize_overlay_browser(sm_browser_settings_t *bs, const std::vector<sm_overlay_template_def_t> &reg)
{
	if (!bs || bs->overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
		return;
	const sm_overlay_template_def_t *tpl = sm_template_find_by_id(reg, bs->template_id);
	if (!tpl && !reg.empty())
		tpl = &reg.front();
	if (tpl && !tpl->html_path.empty()) {
		bs->template_id = tpl->id;
		bs->is_local_file = true;
		bs->local_file = tpl->html_path;
	}
}

class sm_overlay_source_instance_t {
public:
	sm_overlay_source_instance_t(obs_data_t *settings, obs_source_t *owner) : owner_(owner)
	{
		load_from_obs_data(settings);
		canvas_.sync_with_obs();
		browser_.initialize(owner_);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		apply_browser_state(true);

		{
			std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
			g_overlay_map[instance_uuid_] = this;
		}
		schedule_overlay_ui_refresh();
	}

	~sm_overlay_source_instance_t()
	{
		{
			std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
			g_overlay_map.erase(instance_uuid_);
		}
		{
			std::lock_guard<std::mutex> lock(mutex_);
			preview_active_ = false;
			sm_overlay_remove_preview_file(preview_file_path_);
			preview_file_path_.clear();
			preview_event_payload_.clear();
		}
		browser_.set_on_state_changed({});
		browser_.shutdown();
		schedule_overlay_ui_refresh();
	}

	obs_source_t *owner_source() const { return owner_; }
	const std::string &uuid() const { return instance_uuid_; }

	std::string obs_uuid() const
	{
		if (!owner_)
			return {};
		const char *u = obs_source_get_uuid(owner_);
		return u ? std::string(u) : std::string();
	}

	std::string source_name() const
	{
		if (!owner_)
			return SM_OVERLAY_SOURCE_DISPLAY_NAME;
		const char *n = obs_source_get_name(owner_);
		return (n && n[0]) ? std::string(n) : std::string(SM_OVERLAY_SOURCE_DISPLAY_NAME);
	}

	uint64_t revision() const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return revision_;
	}

	bool is_global() const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return is_global_;
	}

	bool suppressed_by_scene() const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return suppressed_by_scene_;
	}

	std::vector<std::string> excluded_scenes_copy() const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return excluded_scenes_;
	}

	void set_excluded_scenes(const std::vector<std::string> &scenes)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (excluded_scenes_ == scenes)
				return;
			excluded_scenes_ = scenes;
			++revision_;
		}
	}

	bool set_suppressed_by_scene(bool suppressed)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (suppressed_by_scene_ == suppressed)
			return false;
		suppressed_by_scene_ = suppressed;
		++revision_;
		return true;
	}

	sm_global_overlay_record_t to_global_record() const
	{
		sm_global_overlay_record_t rec;
		rec.uuid = instance_uuid_;
		rec.name = source_name();
		std::lock_guard<std::mutex> lock(mutex_);
		rec.template_id = browser_cfg_.template_id;
		rec.audio_enabled = browser_cfg_.audio_enabled;
		rec.visible = browser_cfg_.visible;
		rec.template_data = browser_cfg_.template_data;
		rec.excluded_scenes = excluded_scenes_;
		return rec;
	}

	void on_load(obs_data_t *settings)
	{
		if (!owner_ || !settings)
			return;
		if (!obs_data_get_bool(settings, "audio_mixers_initialized")) {
			if (obs_source_get_audio_mixers(owner_) == 0)
				obs_source_set_audio_mixers(owner_, 0x3Fu);
			obs_data_set_bool(settings, "audio_mixers_initialized", true);
		}
	}

	void update(obs_data_t *settings)
	{
		if (!settings)
			return;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			browser_cfg_.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
			const char *tid = obs_data_get_string(settings, "template_id");
			browser_cfg_.template_id =
				(tid && tid[0]) ? std::string(tid) : std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
			browser_cfg_.is_local_file = true;
			browser_cfg_.url.clear();
			browser_cfg_.local_file.clear();
			browser_cfg_.audio_enabled = obs_data_get_bool(settings, "audio_enabled");
			browser_cfg_.visible = obs_data_get_bool(settings, "visible");
			browser_cfg_.enabled = true;
			browser_cfg_.transparent = true;
			browser_cfg_.auto_resolution = true;
			if (const char *td_json = obs_data_get_string(settings, "template_data_json");
			    td_json && td_json[0]) {
				sm_template_data_t parsed;
				if (sm_template_data_from_json(td_json, &parsed))
					browser_cfg_.template_data = std::move(parsed);
			}
			++revision_;
		}
		apply_browser_state(false);
		schedule_overlay_ui_refresh();
	}

	void on_activate(bool active)
	{
		in_program_.store(active, std::memory_order_relaxed);
		browser_.on_owner_activate(active);
		if (active)
			dispatch_template_event(false);
	}

	void on_show(bool showing)
	{
		in_showing_.store(showing, std::memory_order_relaxed);
		browser_.on_owner_show(showing);
	}

	void enum_active_sources(obs_source_enum_proc_t callback, void *param)
	{
		if (obs_source_t *b = browser_.child_source())
			callback(owner_, b, param);
	}

	uint32_t width() const { return canvas_.width(); }
	uint32_t height() const { return canvas_.height(); }

	void video_tick(float seconds)
	{
		if (canvas_.sync_with_obs())
			browser_.sync_canvas_size(canvas_.width(), canvas_.height());

		const double dt_ms = static_cast<double>(seconds) * 1000.0;
		bool fire_replay = false;
		bool fire_auto_hide = false;
		std::string replay_payload;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (replay_1_ms_ > 0.0) {
				replay_1_ms_ -= dt_ms;
				if (replay_1_ms_ <= 0.0) {
					replay_1_ms_ = 0.0;
					fire_replay = true;
					replay_payload = pending_replay_payload_;
				}
			}
			if (replay_2_ms_ > 0.0) {
				replay_2_ms_ -= dt_ms;
				if (replay_2_ms_ <= 0.0) {
					replay_2_ms_ = 0.0;
					if (!fire_replay) {
						fire_replay = true;
						replay_payload = pending_replay_payload_;
					}
				}
			}
			if (replay_3_ms_ > 0.0) {
				replay_3_ms_ -= dt_ms;
				if (replay_3_ms_ <= 0.0) {
					replay_3_ms_ = 0.0;
					if (!fire_replay) {
						fire_replay = true;
						replay_payload = pending_replay_payload_;
					}
					pending_replay_payload_.clear();
				}
			}
			if (auto_hide_ms_ > 0.0) {
				auto_hide_ms_ -= dt_ms;
				if (auto_hide_ms_ <= 0.0) {
					auto_hide_ms_ = 0.0;
					sm_template_clear_slots(&browser_cfg_.template_data);
					++revision_;
					fire_auto_hide = true;
				}
			}
		}

		if (fire_replay && !replay_payload.empty())
			browser_.dispatch_js_event("streammedia:template", replay_payload);

		if (fire_auto_hide) {
			dispatch_template_event(false);
			sync_to_obs_data();
			schedule_overlay_ui_refresh();
		}
	}

	void video_render(gs_effect_t *)
	{
		bool vis = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			vis = preview_active_ || browser_cfg_.visible;
		}
		if (!vis)
			return;
		obs_source_t *child = browser_.child_source();
		if (!child)
			return;
		const uint32_t cw = canvas_.width();
		const uint32_t ch = canvas_.height();
		const uint32_t bw = obs_source_get_width(child);
		const uint32_t bh = obs_source_get_height(child);
		if (bw == 0 || bh == 0 || cw == 0 || ch == 0) {
			obs_source_video_render(child);
			return;
		}
		gs_matrix_push();
		gs_matrix_scale3f(static_cast<float>(cw) / static_cast<float>(bw),
				  static_cast<float>(ch) / static_cast<float>(bh), 1.0f);
		obs_source_video_render(child);
		gs_matrix_pop();
	}

	sm_overlay_source_snapshot_t get_snapshot() const
	{
		sm_overlay_source_snapshot_t snap;
		snap.found = true;
		snap.uuid = instance_uuid_;
		snap.obs_uuid = obs_uuid();
		snap.source_name = source_name();
		snap.in_program = in_program_.load(std::memory_order_relaxed);
		snap.in_preview = in_showing_.load(std::memory_order_relaxed) && !snap.in_program;
		std::lock_guard<std::mutex> lock(mutex_);
		snap.visible = browser_cfg_.visible;
		snap.overlay_mode = browser_cfg_.overlay_mode;
		snap.template_id = browser_cfg_.template_id;
		snap.is_local_file = browser_cfg_.is_local_file;
		snap.url = browser_cfg_.url;
		snap.local_file = browser_cfg_.local_file;
		snap.audio_enabled = browser_cfg_.audio_enabled;
		snap.preview_active = preview_active_;
		snap.is_global = is_global_;
		snap.suppressed_by_scene = suppressed_by_scene_;
		snap.excluded_scenes = excluded_scenes_;
		snap.template_data = browser_cfg_.template_data;
		snap.has_visible_slot = sm_template_data_has_visible_slot(browser_cfg_.template_data);
		snap.auto_hide_remaining_ms = auto_hide_ms_ > 0.0 ? static_cast<int64_t>(auto_hide_ms_) : 0;
		snap.revision = revision_;
		return snap;
	}

	bool click_entry(const std::string &slot_key, const std::string &entry_id, bool respect_links,
			 bool allow_toggle_off)
	{
		const auto reg = sm_get_all_overlay_templates();
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			changed = sm_template_activate_entry(&browser_cfg_.template_data, slot_key, entry_id,
							     respect_links, allow_toggle_off);
			if (changed) {
				browser_cfg_.visible = true;
				const auto *tpl = sm_template_find_by_id(reg, browser_cfg_.template_id);
				const int hide_sec = sm_template_resolve_auto_hide_sec(
					tpl, &browser_cfg_.template_data, nullptr);
				if (sm_template_data_has_visible_slot(browser_cfg_.template_data) && hide_sec > 0)
					auto_hide_ms_ = static_cast<double>(hide_sec) * 1000.0;
				else
					auto_hide_ms_ = 0.0;
				++revision_;
			}
		}
		if (!changed)
			return false;
		apply_browser_state(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "click_entry");
		return true;
	}

	bool set_links_enabled(bool enabled)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			browser_cfg_.template_data.links_enabled = enabled;
			++revision_;
		}
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "links_toggled");
		return true;
	}

	bool set_visible(bool visible)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			browser_cfg_.visible = visible;
			if (!visible)
				auto_hide_ms_ = 0.0;
			++revision_;
		}
		browser_.set_visible(visible);
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "visibility");
		return true;
	}

	bool clear(const std::string &optional_slot_key)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			sm_template_clear_slots(&browser_cfg_.template_data, optional_slot_key);
			auto_hide_ms_ = 0.0;
			++revision_;
		}
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "clear");
		return true;
	}

	bool reload()
	{
		const bool ok = browser_.reload();
		dispatch_template_event(true);
		return ok;
	}

	bool reload_if_using_template(const std::string &template_id)
	{
		if (template_id.empty())
			return false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (browser_cfg_.overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE ||
			    browser_cfg_.template_id != template_id)
				return false;
		}
		apply_browser_state(true);
		browser_.reload();
		dispatch_template_event(true);
		return true;
	}

	bool update_config(const std::string &template_id, bool audio_enabled, const sm_template_data_t &data)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			browser_cfg_.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
			browser_cfg_.template_id =
				template_id.empty() ? std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID) : template_id;
			browser_cfg_.url.clear();
			browser_cfg_.local_file.clear();
			browser_cfg_.is_local_file = true;
			browser_cfg_.audio_enabled = audio_enabled;
			browser_cfg_.template_data = data;
			++revision_;
		}
		apply_browser_state(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		return true;
	}

	bool upsert_entry(const std::string &slot_key, const std::string &entry_id, const std::string &label_override,
			  const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
			  std::string *out_entry_id)
	{
		if (slot_key.empty())
			return false;
		std::string resolved_id;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			sm_template_slot_data_t *slot = nullptr;
			for (auto &s : browser_cfg_.template_data.slot_list) {
				if (s.slot_key == slot_key) {
					slot = &s;
					break;
				}
			}
			if (!slot) {
				browser_cfg_.template_data.slot_list.push_back(
					sm_template_slot_data_t{slot_key, {}, "", false});
				slot = &browser_cfg_.template_data.slot_list.back();
			}
			sm_template_entry_t *target = nullptr;
			if (!entry_id.empty()) {
				for (auto &e : slot->entries) {
					if (e.id == entry_id) {
						target = &e;
						break;
					}
				}
			}
			if (target) {
				if (!label_override.empty())
					target->label_override = label_override;
				for (const auto &kv : values)
					sm_template_entry_set_value(target, kv.first, kv.second);
				resolved_id = target->id;
			} else {
				sm_template_entry_t ne;
				ne.id = entry_id.empty() ? sm_generate_uuid() : entry_id;
				ne.label_override = label_override;
				ne.values = values;
				resolved_id = ne.id;
				slot->entries.push_back(std::move(ne));
			}
			++revision_;
		}
		if (out_entry_id)
			*out_entry_id = resolved_id;
		if (activate_now)
			return click_entry(slot_key, resolved_id, true, false);
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		return true;
	}

	bool delete_entry(const std::string &slot_key, const std::string &entry_id)
	{
		bool removed = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (auto &s : browser_cfg_.template_data.slot_list) {
				if (s.slot_key != slot_key)
					continue;
				auto it = std::remove_if(s.entries.begin(), s.entries.end(),
							 [&](const sm_template_entry_t &e) { return e.id == entry_id; });
				if (it != s.entries.end()) {
					s.entries.erase(it, s.entries.end());
					if (s.active_entry_id == entry_id) {
						s.active_entry_id.clear();
						s.visible = false;
					}
					removed = true;
				}
				break;
			}
			if (removed) {
				sm_template_cleanup_dangling_links(&browser_cfg_.template_data);
				++revision_;
			}
		}
		if (!removed)
			return false;
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "delete_entry");
		return true;
	}

	bool adjust_counter(const std::string &slot_key, const std::string &entry_id, const std::string &field_key,
			    int delta, int *out_new_value)
	{
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			changed = sm_template_adjust_counter(&browser_cfg_.template_data, slot_key, entry_id,
							     field_key, delta, 0, 9999, out_new_value);
			if (changed)
				++revision_;
		}
		if (!changed)
			return false;
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "counter");
		return true;
	}

	bool control_timer(const std::string &slot_key, const std::string &entry_id, const std::string &field_key,
			   const std::string &action, int seconds_arg, const std::string &direction_arg,
			   std::string *out_new_raw)
	{
		const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
					       std::chrono::system_clock::now().time_since_epoch())
					       .count();
		bool changed = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			changed = sm_template_control_timer(&browser_cfg_.template_data, slot_key, entry_id,
							    field_key, action, now_ms, seconds_arg, direction_arg,
							    out_new_raw);
			if (changed)
				++revision_;
		}
		if (!changed)
			return false;
		dispatch_template_event(false);
		sync_to_obs_data();
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "timer");
		return true;
	}

	bool start_preview(const std::string &html_content, const std::string &event_payload_json,
			   std::string *out_error)
	{
		const std::string dir = sm_get_user_templates_dir_utf8();
		std::string preview_path;
		if (!sm_overlay_write_preview_file(dir, instance_uuid_, html_content, &preview_path, out_error))
			return false;

		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			preview_active_ = true;
			preview_file_path_ = preview_path;
			preview_event_payload_ = event_payload_json;
			bs = browser_cfg_;
			bs.enabled = true;
			bs.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER;
			bs.is_local_file = true;
			bs.local_file = preview_path;
			bs.visible = true;
			++revision_;
		}

		const uint64_t gen_before = browser_.content_generation();
		browser_.apply_settings(bs);
		browser_.set_visible(true);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		if (gen_before == browser_.content_generation() && !event_payload_json.empty())
			browser_.dispatch_js_event("streammedia:template", event_payload_json);
		if (!event_payload_json.empty()) {
			std::lock_guard<std::mutex> lock(mutex_);
			pending_replay_payload_ = event_payload_json;
			replay_1_ms_ = 250.0;
			replay_2_ms_ = 800.0;
			replay_3_ms_ = 1500.0;
		}
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "preview_started");
		return true;
	}

	bool clear_preview()
	{
		bool was_active = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			was_active = preview_active_;
			preview_active_ = false;
			sm_overlay_remove_preview_file(preview_file_path_);
			preview_file_path_.clear();
			preview_event_payload_.clear();
			pending_replay_payload_.clear();
			if (was_active)
				++revision_;
		}
		if (was_active) {
			apply_browser_state(true);
			schedule_overlay_ui_refresh();
			sm_websocket_emit_overlay_sources_changed(instance_uuid_, source_name(), "preview_cleared");
		}
		return true;
	}

	bool rename_source(const std::string &new_name)
	{
		size_t b = 0;
		while (b < new_name.size() && std::isspace(static_cast<unsigned char>(new_name[b])))
			++b;
		size_t e = new_name.size();
		while (e > b && std::isspace(static_cast<unsigned char>(new_name[e - 1])))
			--e;
		const std::string trimmed = new_name.substr(b, e - b);
		if (trimmed.empty() || !owner_)
			return false;
		if (source_name() == trimmed)
			return true;
		const std::string final_name = build_unique_overlay_source_name(trimmed);
		obs_source_set_name(owner_, final_name.c_str());
		{
			std::lock_guard<std::mutex> lock(mutex_);
			++revision_;
		}
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(instance_uuid_, final_name, "renamed");
		return true;
	}

private:
	void load_from_obs_data(obs_data_t *settings)
	{
		if (settings) {
			const char *u = obs_data_get_string(settings, "instance_uuid");
			instance_uuid_ = (u && u[0]) ? std::string(u) : sm_generate_uuid();
			obs_data_set_string(settings, "instance_uuid", instance_uuid_.c_str());

			browser_cfg_.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
			const char *tid = obs_data_get_string(settings, "template_id");
			browser_cfg_.template_id = (tid && tid[0]) ? std::string(tid)
								   : std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
			browser_cfg_.is_local_file = true;
			browser_cfg_.url.clear();
			browser_cfg_.local_file.clear();
			browser_cfg_.audio_enabled = obs_data_get_bool(settings, "audio_enabled");
			browser_cfg_.visible = obs_data_get_bool(settings, "visible");
			is_global_ = obs_data_get_bool(settings, "is_global");
			if (const char *td_json = obs_data_get_string(settings, "template_data_json");
			    td_json && td_json[0]) {
				sm_template_data_t parsed;
				if (sm_template_data_from_json(td_json, &parsed))
					browser_cfg_.template_data = std::move(parsed);
			}
		} else {
			instance_uuid_ = sm_generate_uuid();
			browser_cfg_.template_id = SM_BUILTIN_NEWS_GC_TEMPLATE_ID;
		}
		browser_cfg_.enabled = true;
		browser_cfg_.transparent = true;
		browser_cfg_.auto_resolution = true;
	}

	void sync_to_obs_data()
	{
		if (!owner_)
			return;
		obs_data_t *s = obs_source_get_settings(owner_);
		if (!s)
			return;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			obs_data_set_string(s, "instance_uuid", instance_uuid_.c_str());
			obs_data_set_string(s, "template_id", browser_cfg_.template_id.c_str());
			obs_data_set_bool(s, "audio_enabled", browser_cfg_.audio_enabled);
			obs_data_set_bool(s, "visible", browser_cfg_.visible);
			obs_data_set_bool(s, "is_global", is_global_);
			const std::string td_json = sm_template_data_to_json(browser_cfg_.template_data);
			obs_data_set_string(s, "template_data_json", td_json.c_str());
		}
		obs_data_release(s);
	}

	void apply_browser_state(bool force_replay)
	{
		const auto reg = sm_get_all_overlay_templates();
		sm_browser_settings_t bs;
		bool in_preview = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			in_preview = preview_active_;
			if (!in_preview) {
				materialize_overlay_browser(&browser_cfg_, reg);
				bs = browser_cfg_;
			}
		}
		if (in_preview)
			return;
		const uint64_t gen_before = browser_.content_generation();
		browser_.apply_settings(bs);
		browser_.sync_canvas_size(canvas_.width(), canvas_.height());
		dispatch_template_event(force_replay || browser_.content_generation() != gen_before);
	}

	void dispatch_template_event(bool schedule_replay)
	{
		const auto reg = sm_get_all_overlay_templates();
		std::string payload;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (preview_active_) {
				payload = preview_event_payload_;
			} else {
				if (browser_cfg_.overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
					return;
				const auto *tpl = sm_template_find_by_id(reg, browser_cfg_.template_id);
				const auto opts = sm_template_resolve_options(tpl, &browser_cfg_.template_data, nullptr);
				++template_event_rev_;
				payload = sm_template_build_js_event_json(
					template_event_rev_, browser_cfg_.template_id, "", browser_cfg_.visible,
					in_program_.load(std::memory_order_relaxed), tpl, browser_cfg_.template_data,
					opts);
			}
			if (schedule_replay && !payload.empty()) {
				pending_replay_payload_ = payload;
				replay_1_ms_ = 250.0;
				replay_2_ms_ = 800.0;
				replay_3_ms_ = 1500.0;
			}
		}
		if (!payload.empty())
			browser_.dispatch_js_event("streammedia:template", payload);
	}

	obs_source_t *owner_ = nullptr;
	std::string instance_uuid_;
	mutable std::mutex mutex_;
	sm_browser_settings_t browser_cfg_;
	sm_browser_layer_t browser_;
	sm_canvas_manager_t canvas_;
	std::atomic<bool> in_program_{false};
	std::atomic<bool> in_showing_{false};
	uint64_t revision_ = 0;
	uint64_t template_event_rev_ = 0;
	std::string pending_replay_payload_;
	double replay_1_ms_ = 0.0;
	double replay_2_ms_ = 0.0;
	double replay_3_ms_ = 0.0;
	double auto_hide_ms_ = 0.0;
	bool preview_active_ = false;
	bool is_global_ = false;
	bool suppressed_by_scene_ = false;
	std::vector<std::string> excluded_scenes_;
	std::string preview_file_path_;
	std::string preview_event_payload_;
};

std::string build_unique_overlay_source_name(const std::string &requested)
{
	auto is_name_taken = [](const std::string &cand) -> bool {
		if (obs_source_t *existing = obs_get_source_by_name(cand.c_str())) {
			obs_source_release(existing);
			return true;
		}
		// Private OBS sources (used by Global Overlays DSK) are excluded from obs_get_source_by_name
		std::vector<obs_source_t *> refs;
		{
			std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
			refs.reserve(g_overlay_map.size());
			for (const auto &kv : g_overlay_map) {
				if (kv.second && kv.second->owner_source()) {
					if (obs_source_t *r = obs_source_get_ref(kv.second->owner_source()))
						refs.push_back(r);
				}
			}
		}
		bool found = false;
		for (obs_source_t *r : refs) {
			const char *nm = obs_source_get_name(r);
			if (nm && cand == nm)
				found = true;
			obs_source_release(r);
		}
		return found;
	};

	const std::string base = requested.empty() ? std::string(SM_OVERLAY_DEFAULT_INSTANCE_NAME) : requested;
	if (!is_name_taken(base))
		return base;

	for (int i = 2; i < 1000; ++i) {
		const std::string cand = base + " (" + std::to_string(i) + ")";
		if (!is_name_taken(cand))
			return cand;
	}
	return base + "-" + sm_generate_uuid().substr(0, 6);
}

sm_overlay_lease_t acquire_overlay_lease(const std::string &uuid)
{
	if (uuid.empty())
		return {};
	std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
	auto it = g_overlay_map.find(uuid);
	if (it == g_overlay_map.end() || !it->second)
		return {};
	obs_source_t *owner = it->second->owner_source();
	obs_source_t *ref = owner ? obs_source_get_ref(owner) : nullptr;
	if (!ref)
		return {};
	return sm_overlay_lease_t(it->second, ref);
}

const char *sm_ovl_get_name(void *)
{
	return obs_module_text("OverlaySourceName");
}

void *sm_ovl_create(obs_data_t *settings, obs_source_t *source)
{
	return new sm_overlay_source_instance_t(settings, source);
}

void sm_ovl_destroy(void *data)
{
	delete static_cast<sm_overlay_source_instance_t *>(data);
}

void sm_ovl_load(void *data, obs_data_t *settings)
{
	static_cast<sm_overlay_source_instance_t *>(data)->on_load(settings);
}

void sm_ovl_update(void *data, obs_data_t *settings)
{
	static_cast<sm_overlay_source_instance_t *>(data)->update(settings);
}

void sm_ovl_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "template_id", SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
	obs_data_set_default_bool(settings, "audio_enabled", false);
	obs_data_set_default_bool(settings, "visible", true);
	obs_data_set_default_string(settings, "template_data_json", "");
}

obs_properties_t *sm_ovl_properties(void *)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *tpl = obs_properties_add_list(props, "template_id", obs_module_text("OverlayTemplateLabel"),
						      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const auto &def : sm_get_all_overlay_templates())
		obs_property_list_add_string(tpl, def.name.c_str(), def.id.c_str());

	obs_properties_add_bool(props, "visible", obs_module_text("BrowserVisible"));
	obs_properties_add_bool(props, "audio_enabled", obs_module_text("BrowserAudioEnabled"));
	return props;
}

uint32_t sm_ovl_width(void *data)
{
	return static_cast<sm_overlay_source_instance_t *>(data)->width();
}

uint32_t sm_ovl_height(void *data)
{
	return static_cast<sm_overlay_source_instance_t *>(data)->height();
}

void sm_ovl_tick(void *data, float seconds)
{
	static_cast<sm_overlay_source_instance_t *>(data)->video_tick(seconds);
}

void sm_ovl_render(void *data, gs_effect_t *effect)
{
	static_cast<sm_overlay_source_instance_t *>(data)->video_render(effect);
}

void sm_ovl_activate(void *data)
{
	static_cast<sm_overlay_source_instance_t *>(data)->on_activate(true);
}

void sm_ovl_deactivate(void *data)
{
	static_cast<sm_overlay_source_instance_t *>(data)->on_activate(false);
}

void sm_ovl_show(void *data)
{
	static_cast<sm_overlay_source_instance_t *>(data)->on_show(true);
}

void sm_ovl_hide(void *data)
{
	static_cast<sm_overlay_source_instance_t *>(data)->on_show(false);
}

void sm_ovl_enum_active(void *data, obs_source_enum_proc_t callback, void *param)
{
	static_cast<sm_overlay_source_instance_t *>(data)->enum_active_sources(callback, param);
}

struct collect_ovl_ctx_t {
	std::unordered_set<std::string> uuids;
};

bool enum_scene_overlays_cb(obs_scene_t *, obs_sceneitem_t *item, void *opaque)
{
	auto *ctx = static_cast<collect_ovl_ctx_t *>(opaque);
	if (!item || !ctx)
		return true;
	obs_source_t *src = obs_sceneitem_get_source(item);
	if (!src)
		return true;
	const char *id = obs_source_get_id(src);
	if (id && std::strcmp(id, SM_OVERLAY_SOURCE_ID) == 0) {
		obs_data_t *s = obs_source_get_settings(src);
		if (s) {
			const char *u = obs_data_get_string(s, "instance_uuid");
			if (u && u[0])
				ctx->uuids.insert(u);
			obs_data_release(s);
		}
	}
	return true;
}

bool ensure_dsk_scene_ready()
{
	obs_scene_t *existing_scene = nullptr;
	uint32_t existing_ch = SM_DSK_INVALID_CHANNEL;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		existing_scene = g_dsk_scene;
		existing_ch = g_dsk_channel;
	}
	if (existing_scene && existing_ch != SM_DSK_INVALID_CHANNEL)
		return true;

	uint32_t chosen_channel = SM_DSK_INVALID_CHANNEL;
	for (uint32_t ch = static_cast<uint32_t>(MAX_CHANNELS); ch-- > SM_DSK_MIN_CHANNEL;) {
		obs_source_t *cur = obs_get_output_source(ch);
		if (!cur) {
			chosen_channel = ch;
			break;
		}
		obs_source_release(cur);
	}
	if (chosen_channel == SM_DSK_INVALID_CHANNEL) {
		obs_log(LOG_WARNING, "No free OBS output channel available for StreamMedia Global Overlays DSK");
		return false;
	}

	obs_scene_t *scene = obs_scene_create_private("__sm_global_dsk__");
	if (!scene) {
		obs_log(LOG_WARNING, "Failed to create private DSK scene for StreamMedia Global Overlays");
		return false;
	}

	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		if (g_dsk_scene && g_dsk_channel != SM_DSK_INVALID_CHANNEL) {
			obs_scene_release(scene);
			return true;
		}
		g_dsk_scene = scene;
		g_dsk_channel = chosen_channel;
	}

	obs_set_output_source(chosen_channel, obs_scene_get_source(scene));
	obs_log(LOG_INFO, "StreamMedia Global Overlays DSK attached to output channel %u", chosen_channel);
	return true;
}

std::string resolve_effective_program_scene_name()
{
	std::string cached;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		cached = g_last_program_scene_name;
	}
	if (!cached.empty())
		return cached;
	if (obs_source_t *prog = obs_frontend_get_current_scene()) {
		const char *nm = obs_source_get_name(prog);
		const std::string res = nm ? std::string(nm) : std::string();
		obs_source_release(prog);
		return res;
	}
	return {};
}

std::string attach_global_overlay_record(const sm_global_overlay_record_t &rec)
{
	if (!ensure_dsk_scene_ready())
		return {};

	obs_scene_t *scene_ref = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		scene_ref = g_dsk_scene ? obs_scene_get_ref(g_dsk_scene) : nullptr;
	}
	if (!scene_ref)
		return {};

	const std::string final_uuid = rec.uuid.empty() ? sm_generate_uuid() : rec.uuid;
	const std::string final_name = build_unique_overlay_source_name(rec.name);
	const std::string td_json = sm_template_data_to_json(rec.template_data);

	obs_data_t *settings = obs_data_create();
	sm_ovl_defaults(settings);
	obs_data_set_string(settings, "instance_uuid", final_uuid.c_str());
	obs_data_set_string(settings, "template_id",
			    rec.template_id.empty() ? SM_BUILTIN_NEWS_GC_TEMPLATE_ID : rec.template_id.c_str());
	obs_data_set_bool(settings, "audio_enabled", rec.audio_enabled);
	obs_data_set_bool(settings, "visible", rec.visible);
	obs_data_set_bool(settings, "is_global", true);
	obs_data_set_string(settings, "template_data_json", td_json.c_str());

	obs_source_t *src = obs_source_create_private(SM_OVERLAY_SOURCE_ID, final_name.c_str(), settings);
	obs_data_release(settings);
	if (!src) {
		obs_scene_release(scene_ref);
		return {};
	}

	// Private OBS sources bypass obs_source_load(), so initialize audio mixers explicitly for tracks 1-6.
	if (obs_source_get_audio_mixers(src) == 0)
		obs_source_set_audio_mixers(src, 0x3Fu);

	obs_sceneitem_t *item = obs_scene_add(scene_ref, src);
	if (!item) {
		obs_source_release(src);
		obs_scene_release(scene_ref);
		return {};
	}

	const std::string active_scene = resolve_effective_program_scene_name();
	const bool excluded = sm_overlay_is_scene_excluded(rec.excluded_scenes, active_scene);

	if (sm_overlay_lease_t lease = acquire_overlay_lease(final_uuid)) {
		lease->set_excluded_scenes(rec.excluded_scenes);
		lease->set_suppressed_by_scene(excluded);
	}
	obs_sceneitem_set_visible(item, !excluded);

	obs_sceneitem_addref(item);
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		g_dsk_entries.push_back(sm_dsk_entry_t{final_uuid, item});
	}

	obs_source_release(src);
	obs_scene_release(scene_ref);
	return final_uuid;
}

#endif // SM_HAS_OBS && !SM_STANDALONE_TESTS

} // namespace

void sm_register_overlay_source()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	struct obs_source_info info {};
	info.id = SM_OVERLAY_SOURCE_ID;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE;
	info.icon_type = OBS_ICON_TYPE_BROWSER;
	info.get_name = sm_ovl_get_name;
	info.create = sm_ovl_create;
	info.destroy = sm_ovl_destroy;
	info.load = sm_ovl_load;
	info.update = sm_ovl_update;
	info.get_defaults = sm_ovl_defaults;
	info.get_properties = sm_ovl_properties;
	info.get_width = sm_ovl_width;
	info.get_height = sm_ovl_height;
	info.video_tick = sm_ovl_tick;
	info.video_render = sm_ovl_render;
	info.activate = sm_ovl_activate;
	info.deactivate = sm_ovl_deactivate;
	info.show = sm_ovl_show;
	info.hide = sm_ovl_hide;
	info.enum_active_sources = sm_ovl_enum_active;
	obs_register_source(&info);
#endif
}

void sm_overlay_refresh_ui_callback_set(void (*cb)())
{
	g_refresh_overlay_ui_cb = cb;
}

std::vector<sm_overlay_source_snapshot_t> sm_overlay_list_sources(bool current_scene_only)
{
	std::vector<sm_overlay_source_snapshot_t> out;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	collect_ovl_ctx_t scene_ctx;
	std::string editable_scene_name;
	if (current_scene_only) {
		if (obs_source_t *scene_src = get_editable_scene_source_ovl()) {
			const char *sn = obs_source_get_name(scene_src);
			editable_scene_name = sn ? sn : "";
			if (obs_scene_t *sc = obs_scene_from_source(scene_src))
				obs_scene_enum_items(sc, enum_scene_overlays_cb, &scene_ctx);
			obs_source_release(scene_src);
		}
	}

	std::vector<std::string> uuids;
	{
		std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
		uuids.reserve(g_overlay_map.size());
		for (const auto &kv : g_overlay_map) {
			const bool is_glob = kv.second && kv.second->is_global();
			const bool is_suppr = kv.second && kv.second->suppressed_by_scene();
			if (!current_scene_only || scene_ctx.uuids.count(kv.first) > 0 || (is_glob && !is_suppr))
				uuids.push_back(kv.first);
		}
	}

	for (const std::string &u : uuids) {
		if (sm_overlay_lease_t lease = acquire_overlay_lease(u)) {
			sm_overlay_source_snapshot_t snap = lease->get_snapshot();
			if (current_scene_only && !snap.is_global)
				snap.scene_name = editable_scene_name;
			out.push_back(std::move(snap));
		}
	}
	std::sort(out.begin(), out.end(),
		  [](const sm_overlay_source_snapshot_t &a, const sm_overlay_source_snapshot_t &b) {
			  return a.source_name < b.source_name;
		  });
#else
	(void)current_scene_only;
#endif
	return out;
}

std::string sm_overlay_create_in_editable_scene(const std::string &display_name, const std::string &template_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *scene_src = get_editable_scene_source_ovl();
	if (!scene_src)
		return {};
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	if (!scene) {
		obs_source_release(scene_src);
		return {};
	}

	const std::string new_uuid = sm_generate_uuid();
	const std::string final_name = build_unique_overlay_source_name(display_name);
	obs_data_t *settings = obs_data_create();
	sm_ovl_defaults(settings);
	obs_data_set_string(settings, "instance_uuid", new_uuid.c_str());
	if (!template_id.empty())
		obs_data_set_string(settings, "template_id", template_id.c_str());

	obs_source_t *src = obs_source_create(SM_OVERLAY_SOURCE_ID, final_name.c_str(), settings, nullptr);
	obs_data_release(settings);
	if (src) {
		obs_scene_add(scene, src);
		obs_source_release(src);
		obs_source_release(scene_src);
		schedule_overlay_ui_refresh();
		return new_uuid;
	}
	obs_source_release(scene_src);
	return {};
#else
	(void)display_name;
	(void)template_id;
	return {};
#endif
}

std::string sm_overlay_create_global(const std::string &display_name, const std::string &template_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sm_global_overlay_record_t rec;
	rec.uuid = sm_generate_uuid();
	rec.name = display_name;
	rec.template_id = template_id.empty() ? std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID) : template_id;
	rec.audio_enabled = false;
	rec.visible = true;
	const std::string created_uuid = attach_global_overlay_record(rec);
	if (created_uuid.empty())
		return {};
	sm_overlay_sync_global_z_order();
	const sm_overlay_source_snapshot_t snap = sm_overlay_get_snapshot(created_uuid);
	schedule_overlay_ui_refresh();
	sm_websocket_emit_overlay_sources_changed(created_uuid, snap.source_name, "created");
	return created_uuid;
#else
	(void)display_name;
	(void)template_id;
	return {};
#endif
}

bool sm_overlay_delete_global(const std::string &uuid)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (uuid.empty())
		return false;
	obs_sceneitem_t *removed_item = nullptr;
	bool became_empty = false;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		for (auto it = g_dsk_entries.begin(); it != g_dsk_entries.end(); ++it) {
			if (it->uuid == uuid) {
				removed_item = it->item;
				g_dsk_entries.erase(it);
				break;
			}
		}
		became_empty = g_dsk_entries.empty();
	}
	if (!removed_item)
		return false;

	obs_sceneitem_remove(removed_item);
	obs_sceneitem_release(removed_item);
	if (became_empty)
		sm_overlay_global_shutdown();

	schedule_overlay_ui_refresh();
	sm_websocket_emit_overlay_sources_changed(uuid, "", "deleted");
	return true;
#else
	(void)uuid;
	return false;
#endif
}

bool sm_overlay_update_excluded_scenes(const std::string &uuid, const std::vector<std::string> &excluded_scenes)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (uuid.empty())
		return false;
	std::string src_name;
	bool suppressed = false;
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid)) {
		if (!lease->is_global())
			return false;
		lease->set_excluded_scenes(excluded_scenes);
		const std::string active_scene = resolve_effective_program_scene_name();
		suppressed = sm_overlay_is_scene_excluded(excluded_scenes, active_scene);
		lease->set_suppressed_by_scene(suppressed);
		src_name = lease->source_name();
	} else {
		return false;
	}

	obs_sceneitem_t *item_ref = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		for (const auto &e : g_dsk_entries) {
			if (e.uuid == uuid && e.item) {
				obs_sceneitem_addref(e.item);
				item_ref = e.item;
				break;
			}
		}
	}
	if (item_ref) {
		obs_sceneitem_set_visible(item_ref, !suppressed);
		obs_sceneitem_release(item_ref);
	}

	schedule_overlay_ui_refresh();
	sm_websocket_emit_overlay_sources_changed(uuid, src_name, "scene_rules");
	return true;
#else
	(void)uuid;
	(void)excluded_scenes;
	return false;
#endif
}

void sm_overlay_sync_global_z_order()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::vector<sm_dsk_entry_t> snapshot;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		if (g_dsk_entries.size() < 2)
			return;
		snapshot.reserve(g_dsk_entries.size());
		for (const auto &e : g_dsk_entries) {
			if (e.item) {
				obs_sceneitem_addref(e.item);
				snapshot.push_back(e);
			}
		}
	}
	if (snapshot.size() < 2) {
		for (auto &e : snapshot)
			obs_sceneitem_release(e.item);
		return;
	}

	std::vector<std::string> uuids;
	uuids.reserve(snapshot.size());
	for (const auto &e : snapshot)
		uuids.push_back(e.uuid);

	const sm_global_config_t cfg = sm_global_config_get();
	const std::vector<size_t> ordered_idx =
		sm_overlay_dock_sort_indices(uuids, cfg.overlay_dock_order, cfg.overlay_dock_pinned);

	// Higher OBS sceneitem order position renders LAST (on top): dock index 0 (top card) -> N - 1.
	const size_t n = ordered_idx.size();
	for (size_t pos_from_top = 0; pos_from_top < n; ++pos_from_top) {
		obs_sceneitem_t *it = snapshot[ordered_idx[pos_from_top]].item;
		const int obs_pos = static_cast<int>(n - 1 - pos_from_top);
		obs_sceneitem_set_order_position(it, obs_pos);
	}
	for (auto &e : snapshot)
		obs_sceneitem_release(e.item);
#endif
}

void sm_overlay_on_program_scene_changed(const std::string &program_scene_name)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::string scene_name = program_scene_name;
	if (scene_name.empty()) {
		if (obs_source_t *prog = obs_frontend_get_current_scene()) {
			const char *nm = obs_source_get_name(prog);
			if (nm)
				scene_name = nm;
			obs_source_release(prog);
		}
	}

	std::vector<sm_dsk_entry_t> entries;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		g_last_program_scene_name = scene_name;
		entries.reserve(g_dsk_entries.size());
		for (const auto &e : g_dsk_entries) {
			if (e.item) {
				obs_sceneitem_addref(e.item);
				entries.push_back(e);
			}
		}
	}

	bool any_changed = false;
	for (auto &e : entries) {
		if (sm_overlay_lease_t lease = acquire_overlay_lease(e.uuid)) {
			const auto excl = lease->excluded_scenes_copy();
			const bool suppressed = sm_overlay_is_scene_excluded(excl, scene_name);
			if (lease->set_suppressed_by_scene(suppressed))
				any_changed = true;
			obs_sceneitem_set_visible(e.item, !suppressed);
		}
		obs_sceneitem_release(e.item);
	}

	if (any_changed) {
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed("", "", "scene_rules");
	}
#else
	(void)program_scene_name;
#endif
}

void sm_overlay_global_shutdown()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::vector<sm_dsk_entry_t> old_entries;
	obs_scene_t *old_scene = nullptr;
	uint32_t old_channel = SM_DSK_INVALID_CHANNEL;
	{
		std::lock_guard<std::mutex> lock(g_dsk_mutex);
		old_entries.swap(g_dsk_entries);
		old_scene = g_dsk_scene;
		g_dsk_scene = nullptr;
		old_channel = g_dsk_channel;
		g_dsk_channel = SM_DSK_INVALID_CHANNEL;
	}

	for (auto &e : old_entries) {
		if (e.item) {
			obs_sceneitem_remove(e.item);
			obs_sceneitem_release(e.item);
		}
	}
	if (old_channel != SM_DSK_INVALID_CHANNEL) {
		obs_source_t *cur = obs_get_output_source(old_channel);
		const bool matches = (old_scene && cur == obs_scene_get_source(old_scene));
		if (cur)
			obs_source_release(cur);
		if (matches || !old_scene)
			obs_set_output_source(old_channel, nullptr);
	}
	if (old_scene)
		obs_scene_release(old_scene);
#endif
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
void sm_overlay_global_save_callback(obs_data_t *save_data, bool saving, void *)
{
	if (!save_data)
		return;
	if (saving) {
		std::vector<std::string> uuids;
		{
			std::lock_guard<std::mutex> lock(g_dsk_mutex);
			uuids.reserve(g_dsk_entries.size());
			for (const auto &e : g_dsk_entries)
				uuids.push_back(e.uuid);
		}
		const sm_global_config_t cfg = sm_global_config_get();
		const std::vector<size_t> ordered =
			sm_overlay_dock_sort_indices(uuids, cfg.overlay_dock_order, cfg.overlay_dock_pinned);

		std::vector<sm_global_overlay_record_t> records;
		records.reserve(ordered.size());
		for (size_t idx : ordered) {
			if (sm_overlay_lease_t lease = acquire_overlay_lease(uuids[idx]))
				records.push_back(lease->to_global_record());
		}
		const std::string json = sm_global_overlays_serialize_json(records);
		obs_data_set_string(save_data, "stream_media_global_overlays", json.c_str());
		return;
	}

	sm_overlay_global_shutdown();
	const char *raw_json = obs_data_get_string(save_data, "stream_media_global_overlays");
	if (!raw_json || raw_json[0] == '\0') {
		schedule_overlay_ui_refresh();
		return;
	}
	std::vector<sm_global_overlay_record_t> records;
	if (!sm_global_overlays_deserialize_json(raw_json, &records) || records.empty()) {
		schedule_overlay_ui_refresh();
		return;
	}
	for (const auto &rec : records)
		attach_global_overlay_record(rec);
	sm_overlay_sync_global_z_order();
	sm_overlay_on_program_scene_changed("");
	schedule_overlay_ui_refresh();
}
#endif

sm_overlay_source_snapshot_t sm_overlay_get_snapshot(const std::string &uuid)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->get_snapshot();
#else
	(void)uuid;
#endif
	return {};
}

bool sm_overlay_click_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			    bool respect_links, bool allow_toggle_off)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->click_entry(slot_key, entry_id, respect_links, allow_toggle_off);
#else
	(void)uuid;
	(void)slot_key;
	(void)entry_id;
	(void)respect_links;
	(void)allow_toggle_off;
#endif
	return false;
}

bool sm_overlay_set_links_enabled(const std::string &uuid, bool enabled)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->set_links_enabled(enabled);
#else
	(void)uuid;
	(void)enabled;
#endif
	return false;
}

bool sm_overlay_set_visible(const std::string &uuid, bool visible)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->set_visible(visible);
#else
	(void)uuid;
	(void)visible;
#endif
	return false;
}

bool sm_overlay_clear(const std::string &uuid, const std::string &optional_slot_key)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->clear(optional_slot_key);
#else
	(void)uuid;
	(void)optional_slot_key;
#endif
	return false;
}

bool sm_overlay_reload(const std::string &uuid)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->reload();
#else
	(void)uuid;
#endif
	return false;
}

int sm_overlay_reload_all_using_template(const std::string &template_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (template_id.empty())
		return 0;
	std::vector<std::string> uuids;
	{
		std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
		uuids.reserve(g_overlay_map.size());
		for (const auto &kv : g_overlay_map)
			uuids.push_back(kv.first);
	}
	int reloaded = 0;
	for (const std::string &uuid : uuids) {
		if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid)) {
			if (lease->reload_if_using_template(template_id))
				++reloaded;
		}
	}
	if (reloaded > 0)
		schedule_overlay_ui_refresh();
	return reloaded;
#else
	(void)template_id;
	return 0;
#endif
}

bool sm_overlay_update_config(const std::string &uuid, const std::string &template_id, bool audio_enabled,
			      const sm_template_data_t &data)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->update_config(template_id, audio_enabled, data);
#else
	(void)uuid;
	(void)template_id;
	(void)audio_enabled;
	(void)data;
#endif
	return false;
}

bool sm_overlay_upsert_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			     const std::string &label_override,
			     const std::vector<std::pair<std::string, std::string>> &values, bool activate_now,
			     std::string *out_entry_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->upsert_entry(slot_key, entry_id, label_override, values, activate_now, out_entry_id);
#else
	(void)uuid;
	(void)slot_key;
	(void)entry_id;
	(void)label_override;
	(void)values;
	(void)activate_now;
	(void)out_entry_id;
#endif
	return false;
}

bool sm_overlay_delete_entry(const std::string &uuid, const std::string &slot_key, const std::string &entry_id)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->delete_entry(slot_key, entry_id);
#else
	(void)uuid;
	(void)slot_key;
	(void)entry_id;
#endif
	return false;
}

bool sm_overlay_toggle_first_in_active_scene()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	auto list = sm_overlay_list_sources(true);
	if (list.empty())
		list = sm_overlay_list_sources(false);
	if (list.empty())
		return false;
	return sm_overlay_set_visible(list.front().uuid, !list.front().visible);
#else
	return false;
#endif
}

bool sm_overlay_adjust_counter(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			       const std::string &field_key, int delta, int *out_new_value)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->adjust_counter(slot_key, entry_id, field_key, delta, out_new_value);
#else
	(void)uuid;
	(void)slot_key;
	(void)entry_id;
	(void)field_key;
	(void)delta;
	(void)out_new_value;
#endif
	return false;
}

bool sm_overlay_control_timer(const std::string &uuid, const std::string &slot_key, const std::string &entry_id,
			      const std::string &field_key, const std::string &action, int seconds_arg,
			      const std::string &direction_arg, std::string *out_new_raw)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->control_timer(slot_key, entry_id, field_key, action, seconds_arg, direction_arg,
					    out_new_raw);
#else
	(void)uuid;
	(void)slot_key;
	(void)entry_id;
	(void)field_key;
	(void)action;
	(void)seconds_arg;
	(void)direction_arg;
	(void)out_new_raw;
#endif
	return false;
}

bool sm_overlay_preview_html(const std::string &uuid, const std::string &html_content,
			     const std::string &event_payload_json, std::string *out_error)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->start_preview(html_content, event_payload_json, out_error);
	if (out_error)
		*out_error = "Fonte StreamMedia Overlay não encontrada.";
#else
	(void)uuid;
	(void)html_content;
	(void)event_payload_json;
	if (out_error)
		*out_error = "Preview OBS indisponível em testes standalone.";
#endif
	return false;
}

bool sm_overlay_clear_preview(const std::string &uuid)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->clear_preview();
#else
	(void)uuid;
#endif
	return false;
}

bool sm_overlay_rename_source(const std::string &uuid, const std::string &new_name)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->rename_source(new_name);
#else
	(void)uuid;
	(void)new_name;
#endif
	return false;
}

bool sm_overlay_remove_from_editable_scene(const std::string &uuid)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (uuid.empty())
		return false;
	obs_source_t *scene_src = get_editable_scene_source_ovl();
	if (!scene_src)
		return false;
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	if (!scene) {
		obs_source_release(scene_src);
		return false;
	}
	struct rm_ctx_t {
		std::string target_uuid;
		std::vector<obs_sceneitem_t *> items;
	} ctx{uuid, {}};
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *opaque) -> bool {
			auto *c = static_cast<rm_ctx_t *>(opaque);
			obs_source_t *src = item ? obs_sceneitem_get_source(item) : nullptr;
			const char *id = src ? obs_source_get_id(src) : nullptr;
			if (id && std::strcmp(id, SM_OVERLAY_SOURCE_ID) == 0) {
				obs_data_t *s = obs_source_get_settings(src);
				if (s) {
					const char *u = obs_data_get_string(s, "instance_uuid");
					if (u && c->target_uuid == u) {
						obs_sceneitem_addref(item);
						c->items.push_back(item);
					}
					obs_data_release(s);
				}
			}
			return true;
		},
		&ctx);
	obs_source_release(scene_src);
	for (obs_sceneitem_t *it : ctx.items) {
		obs_sceneitem_remove(it);
		obs_sceneitem_release(it);
	}
	if (!ctx.items.empty()) {
		schedule_overlay_ui_refresh();
		sm_websocket_emit_overlay_sources_changed(uuid, "", "removed");
		return true;
	}
#else
	(void)uuid;
#endif
	return false;
}

int sm_overlay_clear_all(bool current_scene_only)
{
	int cleared = 0;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	const auto sources = sm_overlay_list_sources(current_scene_only);
	for (const auto &s : sources) {
		bool did = false;
		if (s.preview_active)
			did = sm_overlay_clear_preview(s.uuid) || did;
		if (s.visible && s.has_visible_slot)
			did = sm_overlay_clear(s.uuid) || did;
		if (did)
			++cleared;
	}
#else
	(void)current_scene_only;
#endif
	return cleared;
}

void sm_overlay_cleanup_all_previews()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	std::vector<std::string> uuids;
	{
		std::lock_guard<std::mutex> lock(g_overlay_map_mutex);
		uuids.reserve(g_overlay_map.size());
		for (const auto &kv : g_overlay_map)
			uuids.push_back(kv.first);
	}
	for (const std::string &u : uuids) {
		if (sm_overlay_lease_t lease = acquire_overlay_lease(u))
			lease->clear_preview();
	}
	const std::string dir = sm_get_user_templates_dir_utf8();
	if (!dir.empty()) {
		std::error_code ec;
		const std::filesystem::path dp = sm_path_from_utf8(dir);
		if (std::filesystem::exists(dp, ec) && !ec) {
			for (const auto &it : std::filesystem::directory_iterator(dp, ec)) {
				if (ec)
					break;
				const std::string fname = sm_path_to_utf8(it.path().filename());
				if (fname.rfind("_live_preview_", 0) == 0) {
					std::error_code rm_ec;
					std::filesystem::remove(it.path(), rm_ec);
				}
			}
		}
	}
#endif
}

bool sm_overlay_write_preview_file(const std::string &dir_utf8, const std::string &prefix_id,
				   const std::string &html_content, std::string *out_path_utf8, std::string *out_error)
{
	if (dir_utf8.empty()) {
		if (out_error)
			*out_error = "Diretório de templates indisponível.";
		return false;
	}
	if (html_content.empty()) {
		if (out_error)
			*out_error = "HTML do preview está vazio.";
		return false;
	}
	if (html_content.size() > SM_TEMPLATE_MAX_HTML_BYTES) {
		if (out_error)
			*out_error = "HTML do preview excede o limite de 5 MiB.";
		return false;
	}
	std::string safe_id = sm_template_sanitize_id(prefix_id);
	if (safe_id.empty())
		safe_id = "default";
	std::error_code ec;
	const std::filesystem::path dir = sm_path_from_utf8(dir_utf8);
	std::filesystem::create_directories(dir, ec);
	if (ec) {
		if (out_error)
			*out_error = "Falha ao criar diretório para preview.";
		return false;
	}
	const std::filesystem::path target = dir / sm_path_from_utf8("_live_preview_" + safe_id + ".html");
	const std::filesystem::path tmp = dir / sm_path_from_utf8("_live_preview_" + safe_id + ".html.tmp");
	{
		std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
		if (!ofs.is_open()) {
			if (out_error)
				*out_error = "Falha ao gravar arquivo temporário de preview.";
			return false;
		}
		ofs.write(html_content.data(), static_cast<std::streamsize>(html_content.size()));
		ofs.flush();
		if (!ofs.good()) {
			if (out_error)
				*out_error = "Erro de E/S ao gravar preview.";
			return false;
		}
	}
	std::filesystem::rename(tmp, target, ec);
	if (ec) {
		std::error_code ec2;
		std::filesystem::remove(target, ec2);
		ec.clear();
		std::filesystem::rename(tmp, target, ec);
		if (ec) {
			std::error_code ec3;
			std::filesystem::remove(tmp, ec3);
			if (out_error)
				*out_error = "Falha ao publicar arquivo de preview.";
			return false;
		}
	}
	if (out_path_utf8)
		*out_path_utf8 = sm_path_to_utf8(target);
	return true;
}

void sm_overlay_remove_preview_file(const std::string &path_utf8)
{
	if (path_utf8.empty())
		return;
	std::error_code ec;
	std::filesystem::remove(sm_path_from_utf8(path_utf8), ec);
}

bool sm_overlay_is_scene_excluded(const std::vector<std::string> &excluded_scenes, const std::string &scene_name)
{
	if (scene_name.empty())
		return false;
	for (const auto &s : excluded_scenes) {
		if (s == scene_name)
			return true;
	}
	return false;
}

std::string sm_global_overlays_serialize_json(const std::vector<sm_global_overlay_record_t> &records)
{
	std::ostringstream oss;
	oss << "{\"version\":1,\"overlays\":[";
	for (size_t i = 0; i < records.size(); ++i) {
		const auto &r = records[i];
		if (i > 0)
			oss << ',';
		oss << "{"
		    << "\"uuid\":\"" << sm_template_json_escape(r.uuid) << "\","
		    << "\"name\":\"" << sm_template_json_escape(r.name) << "\","
		    << "\"template_id\":\"" << sm_template_json_escape(r.template_id) << "\","
		    << "\"audio_enabled\":" << (r.audio_enabled ? "true" : "false") << ","
		    << "\"visible\":" << (r.visible ? "true" : "false") << ","
		    << "\"template_data\":" << sm_template_data_to_json(r.template_data) << ","
		    << "\"excluded_scenes\":[";
		for (size_t j = 0; j < r.excluded_scenes.size(); ++j) {
			if (j > 0)
				oss << ',';
			oss << '"' << sm_template_json_escape(r.excluded_scenes[j]) << '"';
		}
		oss << "]}";
	}
	oss << "]}";
	return oss.str();
}

bool sm_global_overlays_deserialize_json(const std::string &json,
					 std::vector<sm_global_overlay_record_t> *out_records)
{
	if (!out_records)
		return false;
	out_records->clear();
	size_t pos = 0;
	ovl_skip_ws(json, pos);
	if (pos >= json.size() || json[pos] != '{')
		return false;
	++pos;

	std::vector<sm_global_overlay_record_t> parsed;
	bool saw_overlays = false;
	ovl_skip_ws(json, pos);
	if (pos < json.size() && json[pos] == '}') {
		++pos;
		return true;
	}

	while (pos < json.size()) {
		std::string key;
		if (!ovl_parse_json_string(json, pos, &key))
			return false;
		ovl_skip_ws(json, pos);
		if (pos >= json.size() || json[pos] != ':')
			return false;
		++pos;
		ovl_skip_ws(json, pos);

		if (key == "overlays") {
			saw_overlays = true;
			if (pos >= json.size() || json[pos] != '[')
				return false;
			++pos;
			ovl_skip_ws(json, pos);
			if (pos < json.size() && json[pos] == ']') {
				++pos;
			} else {
				while (pos < json.size()) {
					sm_global_overlay_record_t rec;
					if (!ovl_parse_global_record(json, pos, &rec))
						return false;
					parsed.push_back(std::move(rec));
					ovl_skip_ws(json, pos);
					if (pos < json.size() && json[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < json.size() && json[pos] == ']') {
						++pos;
						break;
					}
					return false;
				}
			}
		} else {
			if (!ovl_skip_json_value(json, pos))
				return false;
		}

		ovl_skip_ws(json, pos);
		if (pos < json.size() && json[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < json.size() && json[pos] == '}') {
			++pos;
			if (!saw_overlays)
				return false;
			*out_records = std::move(parsed);
			return true;
		}
		return false;
	}
	return false;
}

std::string sm_overlay_snapshot_to_json(const sm_overlay_source_snapshot_t &snap,
					const std::vector<sm_overlay_template_def_t> &registry)
{
	const auto *tpl_def = sm_template_find_by_id(registry, snap.template_id);
	std::ostringstream oss;
	oss << "{"
	    << "\"found\":" << (snap.found ? "true" : "false") << ","
	    << "\"uuid\":\"" << sm_template_json_escape(snap.uuid) << "\","
	    << "\"obsUuid\":\"" << sm_template_json_escape(snap.obs_uuid) << "\","
	    << "\"sourceName\":\"" << sm_template_json_escape(snap.source_name) << "\","
	    << "\"sceneName\":\"" << sm_template_json_escape(snap.scene_name) << "\","
	    << "\"inProgram\":" << (snap.in_program ? "true" : "false") << ","
	    << "\"inPreview\":" << (snap.in_preview ? "true" : "false") << ","
	    << "\"visible\":" << (snap.visible ? "true" : "false") << ","
	    << "\"hasVisibleSlot\":" << (snap.has_visible_slot ? "true" : "false") << ","
	    << "\"previewActive\":" << (snap.preview_active ? "true" : "false") << ","
	    << "\"isGlobal\":" << (snap.is_global ? "true" : "false") << ","
	    << "\"suppressedByScene\":" << (snap.suppressed_by_scene ? "true" : "false") << ","
	    << "\"excludedScenes\":[";
	for (size_t i = 0; i < snap.excluded_scenes.size(); ++i) {
		if (i > 0)
			oss << ',';
		oss << '"' << sm_template_json_escape(snap.excluded_scenes[i]) << '"';
	}
	oss << "],"
	    << "\"overlayMode\":\"" << sm_overlay_mode_to_string(snap.overlay_mode) << "\","
	    << "\"templateId\":\"" << sm_template_json_escape(snap.template_id) << "\","
	    << "\"isLocalFile\":" << (snap.is_local_file ? "true" : "false") << ","
	    << "\"url\":\"" << sm_template_json_escape(snap.url) << "\","
	    << "\"localFile\":\"" << sm_template_json_escape(snap.local_file) << "\","
	    << "\"audioEnabled\":" << (snap.audio_enabled ? "true" : "false") << ","
	    << "\"autoHideRemainingMs\":" << snap.auto_hide_remaining_ms << ","
	    << "\"revision\":" << snap.revision << ","
	    << "\"templateData\":" << sm_template_data_to_json(snap.template_data) << ","
	    << "\"template\":" << (tpl_def ? sm_template_def_to_json(*tpl_def) : "null")
	    << "}";
	return oss.str();
}

} // namespace sm
