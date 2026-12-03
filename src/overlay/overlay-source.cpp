/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "overlay/overlay-source.h"

#include "canvas/canvas-manager.h"
#include "plugin-support.h"
#include "stream-media.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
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

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

class sm_overlay_source_instance_t;

std::mutex g_overlay_map_mutex;
std::unordered_map<std::string, sm_overlay_source_instance_t *> g_overlay_map;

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

std::string build_unique_overlay_source_name(const std::string &requested)
{
	const std::string base = requested.empty() ? std::string(SM_OVERLAY_SOURCE_DISPLAY_NAME) : requested;
	obs_source_t *existing = obs_get_source_by_name(base.c_str());
	if (!existing)
		return base;
	obs_source_release(existing);

	for (int i = 2; i < 1000; ++i) {
		const std::string cand = base + " (" + std::to_string(i) + ")";
		existing = obs_get_source_by_name(cand.c_str());
		if (!existing)
			return cand;
		obs_source_release(existing);
	}
	return base + "-" + sm_generate_uuid().substr(0, 6);
}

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
			browser_cfg_.overlay_mode = sm_overlay_mode_from_int(
				static_cast<int>(obs_data_get_int(settings, "overlay_mode")));
			const char *tid = obs_data_get_string(settings, "template_id");
			browser_cfg_.template_id = tid ? tid : "";
			browser_cfg_.is_local_file = obs_data_get_bool(settings, "is_local_file");
			const char *u = obs_data_get_string(settings, "url");
			browser_cfg_.url = u ? u : "";
			const char *lf = obs_data_get_string(settings, "local_file");
			browser_cfg_.local_file = lf ? lf : "";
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
			vis = browser_cfg_.visible;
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

	bool update_config(sm_overlay_mode_t mode, const std::string &template_id, const std::string &url,
			   const std::string &local_file, bool is_local_file, bool audio_enabled,
			   const sm_template_data_t &data)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			browser_cfg_.overlay_mode = mode;
			browser_cfg_.template_id = template_id;
			browser_cfg_.url = url;
			browser_cfg_.local_file = local_file;
			browser_cfg_.is_local_file = is_local_file;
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
		return true;
	}

private:
	void load_from_obs_data(obs_data_t *settings)
	{
		if (settings) {
			const char *u = obs_data_get_string(settings, "instance_uuid");
			instance_uuid_ = (u && u[0]) ? std::string(u) : sm_generate_uuid();
			obs_data_set_string(settings, "instance_uuid", instance_uuid_.c_str());

			browser_cfg_.overlay_mode = sm_overlay_mode_from_int(
				static_cast<int>(obs_data_get_int(settings, "overlay_mode")));
			const char *tid = obs_data_get_string(settings, "template_id");
			browser_cfg_.template_id = (tid && tid[0]) ? std::string(tid)
								   : std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
			browser_cfg_.is_local_file = obs_data_get_bool(settings, "is_local_file");
			const char *url = obs_data_get_string(settings, "url");
			browser_cfg_.url = url ? url : "";
			const char *lf = obs_data_get_string(settings, "local_file");
			browser_cfg_.local_file = lf ? lf : "";
			browser_cfg_.audio_enabled = obs_data_get_bool(settings, "audio_enabled");
			browser_cfg_.visible = obs_data_get_bool(settings, "visible");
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
			obs_data_set_int(s, "overlay_mode", static_cast<int>(browser_cfg_.overlay_mode));
			obs_data_set_string(s, "template_id", browser_cfg_.template_id.c_str());
			obs_data_set_bool(s, "is_local_file", browser_cfg_.is_local_file);
			obs_data_set_string(s, "url", browser_cfg_.url.c_str());
			obs_data_set_string(s, "local_file", browser_cfg_.local_file.c_str());
			obs_data_set_bool(s, "audio_enabled", browser_cfg_.audio_enabled);
			obs_data_set_bool(s, "visible", browser_cfg_.visible);
			const std::string td_json = sm_template_data_to_json(browser_cfg_.template_data);
			obs_data_set_string(s, "template_data_json", td_json.c_str());
		}
		obs_data_release(s);
	}

	void apply_browser_state(bool force_replay)
	{
		const auto reg = sm_get_all_overlay_templates();
		sm_browser_settings_t bs;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			materialize_overlay_browser(&browser_cfg_, reg);
			bs = browser_cfg_;
		}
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
			if (browser_cfg_.overlay_mode != sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
				return;
			const auto *tpl = sm_template_find_by_id(reg, browser_cfg_.template_id);
			const auto opts = sm_template_resolve_options(tpl, &browser_cfg_.template_data, nullptr);
			++template_event_rev_;
			payload = sm_template_build_js_event_json(
				template_event_rev_, browser_cfg_.template_id, "", browser_cfg_.visible,
				in_program_.load(std::memory_order_relaxed), tpl, browser_cfg_.template_data, opts);
			if (schedule_replay) {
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
};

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
	obs_data_set_default_int(settings, "overlay_mode", static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
	obs_data_set_default_string(settings, "template_id", SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
	obs_data_set_default_bool(settings, "is_local_file", true);
	obs_data_set_default_string(settings, "url", "");
	obs_data_set_default_string(settings, "local_file", "");
	obs_data_set_default_bool(settings, "audio_enabled", false);
	obs_data_set_default_bool(settings, "visible", true);
	obs_data_set_default_string(settings, "template_data_json", "");
}

obs_properties_t *sm_ovl_properties(void *)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *mode = obs_properties_add_list(props, "overlay_mode", obs_module_text("OverlayMode"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(mode, obs_module_text("OverlayModeTemplate"),
				  static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
	obs_property_list_add_int(mode, obs_module_text("OverlayModeBrowser"),
				  static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER));

	obs_property_t *tpl = obs_properties_add_list(props, "template_id", obs_module_text("OverlayTemplateLabel"),
						      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const auto &def : sm_get_all_overlay_templates())
		obs_property_list_add_string(tpl, def.name.c_str(), def.id.c_str());

	obs_properties_add_text(props, "url", obs_module_text("BrowserUrl"), OBS_TEXT_DEFAULT);
	obs_properties_add_path(props, "local_file", obs_module_text("BrowserLocalFile"), OBS_PATH_FILE,
				"HTML (*.html *.htm);;All Files (*.*)", nullptr);
	obs_properties_add_bool(props, "is_local_file", obs_module_text("BrowserIsLocalFile"));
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
			if (!current_scene_only || scene_ctx.uuids.count(kv.first) > 0)
				uuids.push_back(kv.first);
		}
	}

	for (const std::string &u : uuids) {
		if (sm_overlay_lease_t lease = acquire_overlay_lease(u)) {
			sm_overlay_source_snapshot_t snap = lease->get_snapshot();
			if (current_scene_only)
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

bool sm_overlay_update_config(const std::string &uuid, sm_overlay_mode_t mode, const std::string &template_id,
			      const std::string &url, const std::string &local_file, bool is_local_file,
			      bool audio_enabled, const sm_template_data_t &data)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (sm_overlay_lease_t lease = acquire_overlay_lease(uuid))
		return lease->update_config(mode, template_id, url, local_file, is_local_file, audio_enabled, data);
#else
	(void)uuid;
	(void)mode;
	(void)template_id;
	(void)url;
	(void)local_file;
	(void)is_local_file;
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

} // namespace sm
