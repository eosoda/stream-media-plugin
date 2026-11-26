/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "browser/browser-layer.h"
#include "audio/audio-mixer.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <media-io/audio-io.h>
#include <obs-module.h>
#endif

namespace sm {

namespace {

std::string to_lower_prefix(const std::string &s, size_t n)
{
	std::string out = s.substr(0, std::min(s.size(), n));
	std::transform(out.begin(), out.end(), out.begin(),
		       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return out;
}

std::string js_json_escape(const std::string &in)
{
	std::string out;
	out.reserve(in.size() + 8);
	for (unsigned char c : in) {
		switch (c) {
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if (c < 0x20) {
				char buf[8]{};
				std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
				out += buf;
			} else {
				out.push_back(static_cast<char>(c));
			}
			break;
		}
	}
	return out;
}

} // namespace

std::string sm_browser_build_css(bool transparent)
{
	if (transparent) {
		return "html, body { background-color: rgba(0, 0, 0, 0) !important; "
		       "margin: 0 !important; padding: 0 !important; overflow: hidden !important; }";
	}
	return "html, body { margin: 0 !important; padding: 0 !important; overflow: hidden !important; }";
}

bool sm_browser_looks_like_url(const std::string &value)
{
	if (value.empty())
		return false;
	const std::string low8 = to_lower_prefix(value, 8);
	return low8.rfind("http://", 0) == 0 || low8.rfind("https://", 0) == 0 || low8.rfind("file://", 0) == 0 ||
	       low8.rfind("about:", 0) == 0 || low8.rfind("data:", 0) == 0;
}

std::string sm_browser_build_js_event_json(const sm_browser_js_event_t &payload)
{
	const int64_t effective_end =
		(payload.trim_out_ms > payload.trim_in_ms) ? payload.trim_out_ms : payload.duration_ms;
	const int64_t span = std::max<int64_t>(0, effective_end - payload.trim_in_ms);
	const int64_t elapsed = std::max<int64_t>(0, payload.position_ms - payload.trim_in_ms);
	const double progress = (span > 0) ? std::clamp(static_cast<double>(elapsed) / static_cast<double>(span), 0.0, 1.0)
					   : 0.0;

	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "{"
	    << "\"itemId\":\"" << js_json_escape(payload.item_id) << "\","
	    << "\"title\":\"" << js_json_escape(payload.title) << "\","
	    << "\"filePath\":\"" << js_json_escape(payload.file_path) << "\","
	    << "\"state\":\"" << js_json_escape(payload.state) << "\","
	    << "\"positionMs\":" << payload.position_ms << ","
	    << "\"durationMs\":" << payload.duration_ms << ","
	    << "\"remainingMs\":" << std::max<int64_t>(0, payload.remaining_ms) << ","
	    << "\"trimInMs\":" << std::max<int64_t>(0, payload.trim_in_ms) << ","
	    << "\"trimOutMs\":" << std::max<int64_t>(0, payload.trim_out_ms) << ","
	    << "\"loop\":" << (payload.loop ? "true" : "false") << ","
	    << "\"progress\":" << std::fixed << std::setprecision(4) << progress << ","
	    << "\"note\":\"" << js_json_escape(payload.note) << "\","
	    << "\"colorTag\":" << payload.color_tag << ","
	    << "\"colorHex\":\"" << js_json_escape(payload.color_hex) << "\","
	    << "\"inProgram\":" << (payload.in_program ? "true" : "false") << ","
	    << "\"nextTitle\":\"" << js_json_escape(payload.next_title) << "\""
	    << "}";
	return oss.str();
}

sm_browser_layer_t::~sm_browser_layer_t()
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	shutdown();
#endif
}

void sm_browser_layer_t::set_on_state_changed(std::function<void(const sm_browser_status_t &)> cb)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	on_state_changed_ = std::move(cb);
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

bool sm_browser_layer_t::initialize(obs_source_t *owner)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	owner_ = owner;
	if (child_)
		return true;

	if (obs_get_source_output_flags("browser_source") == 0) {
		available_ = false;
		blog(LOG_WARNING, "[StreamMedia] obs-browser (browser_source) not available; browser layer disabled");
		return false;
	}

	available_ = true;
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", settings_.is_local_file);
	obs_data_set_string(s, "url", settings_.url.empty() ? "about:blank" : settings_.url.c_str());
	obs_data_set_string(s, "local_file", settings_.local_file.c_str());
	obs_data_set_int(s, "width", effective_width());
	obs_data_set_int(s, "height", effective_height());
	obs_data_set_bool(s, "fps_custom", true);
	obs_data_set_int(s, "fps", sm_clamp_fps(settings_.fps));
	obs_data_set_string(s, "css", sm_browser_build_css(settings_.transparent).c_str());
	obs_data_set_bool(s, "shutdown", false);
	obs_data_set_bool(s, "restart_when_active", false);
	obs_data_set_bool(s, "reroute_audio", true);

	child_ = obs_source_create_private("browser_source", nullptr, s);
	obs_data_release(s);

	if (!child_) {
		available_ = false;
		return false;
	}

	obs_source_set_muted(child_, !settings_.audio_enabled);
	sync_audio_capture_locked();
	return true;
}

void sm_browser_layer_t::shutdown()
{
	obs_source_t *to_release = nullptr;
	obs_source_t *owner = nullptr;
	bool active = false;
	bool showing = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (child_ && audio_capture_connected_) {
			obs_source_remove_audio_capture_callback(child_, on_obs_browser_audio_capture, this);
			audio_capture_connected_ = false;
		}
		to_release = child_;
		child_ = nullptr;
		owner = owner_;
		active = owner_active_;
		showing = owner_showing_;
	}
	if (!to_release)
		return;
	if (showing)
		obs_source_dec_showing(to_release);
	if (active && owner)
		obs_source_remove_active_child(owner, to_release);
	obs_source_release(to_release);
}

obs_source_t *sm_browser_layer_t::child_source() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return child_;
}

void sm_browser_layer_t::on_owner_activate(bool active)
{
	obs_source_t *child = nullptr;
	obs_source_t *owner = nullptr;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_active_ == active)
			return;
		owner_active_ = active;
		child = child_;
		owner = owner_;
	}
	if (!child || !owner)
		return;
	if (active)
		obs_source_add_active_child(owner, child);
	else
		obs_source_remove_active_child(owner, child);
}

void sm_browser_layer_t::on_owner_show(bool showing)
{
	obs_source_t *child = nullptr;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		if (owner_showing_ == showing)
			return;
		owner_showing_ = showing;
		child = child_;
	}
	if (!child)
		return;
	if (showing)
		obs_source_inc_showing(child);
	else
		obs_source_dec_showing(child);
}

void sm_browser_layer_t::sync_obs_child_locked()
{
	if (!child_)
		return;

	const uint32_t target_w = settings_.auto_resolution ? canvas_width_ : settings_.width;
	const uint32_t target_h = settings_.auto_resolution ? canvas_height_ : settings_.height;

	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", settings_.is_local_file);
	obs_data_set_string(s, "url", settings_.url.empty() ? "about:blank" : settings_.url.c_str());
	obs_data_set_string(s, "local_file", settings_.local_file.c_str());
	obs_data_set_int(s, "width", target_w > 0 ? target_w : SM_DEFAULT_CANVAS_WIDTH);
	obs_data_set_int(s, "height", target_h > 0 ? target_h : SM_DEFAULT_CANVAS_HEIGHT);
	obs_data_set_bool(s, "fps_custom", true);
	obs_data_set_int(s, "fps", sm_clamp_fps(settings_.fps));
	obs_data_set_string(s, "css", sm_browser_build_css(settings_.transparent).c_str());
	obs_data_set_bool(s, "shutdown", false);
	obs_data_set_bool(s, "restart_when_active", false);
	obs_data_set_bool(s, "reroute_audio", true);
	obs_source_update(child_, s);
	obs_data_release(s);

	obs_source_set_muted(child_, !settings_.audio_enabled);
	sync_audio_capture_locked();
}

void sm_browser_layer_t::sync_audio_capture_locked()
{
	if (!child_)
		return;
	const bool want = settings_.audio_enabled;
	if (want && !audio_capture_connected_) {
		obs_source_add_audio_capture_callback(child_, on_obs_browser_audio_capture, this);
		audio_capture_connected_ = true;
	} else if (!want && audio_capture_connected_) {
		obs_source_remove_audio_capture_callback(child_, on_obs_browser_audio_capture, this);
		audio_capture_connected_ = false;
	}
}

void sm_browser_layer_t::on_obs_browser_audio_capture(void *param, obs_source_t *source,
						      const struct audio_data *audio_data, bool muted)
{
	(void)source;
	auto *self = static_cast<sm_browser_layer_t *>(param);
	if (!self || !self->owner_ || !audio_data || audio_data->frames == 0 || muted)
		return;
	if (!sm_global_audio_forward_browser_fast())
		return;

	const struct audio_output_info *oai = audio_output_get_info(obs_get_audio());
	if (!oai)
		return;

	if (self->audio_mixer_) {
		const size_t ch = get_audio_channels(oai->speakers);
		self->audio_mixer_->on_browser_audio(self->owner_, audio_data, oai->speakers, oai->samples_per_sec, ch);
		return;
	}

	struct obs_source_audio out {};
	for (size_t ch = 0; ch < MAX_AV_PLANES; ++ch)
		out.data[ch] = audio_data->data[ch];
	out.frames = audio_data->frames;
	out.speakers = oai->speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = oai->samples_per_sec;
	out.timestamp = audio_data->timestamp;
	obs_source_output_audio(self->owner_, &out);
}

#endif

void sm_browser_layer_t::apply_settings(const sm_browser_settings_t &settings)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	sm_browser_settings_t next = settings;
	next.fps = sm_clamp_fps(next.fps);
	if (next.width == 0)
		next.width = SM_DEFAULT_CANVAS_WIDTH;
	if (next.height == 0)
		next.height = SM_DEFAULT_CANVAS_HEIGHT;

	const bool needs_sync =
		(next.is_local_file != settings_.is_local_file || next.url != settings_.url ||
		 next.local_file != settings_.local_file || next.auto_resolution != settings_.auto_resolution ||
		 next.width != settings_.width || next.height != settings_.height ||
		 next.transparent != settings_.transparent || next.fps != settings_.fps);
	const bool audio_changed = (next.audio_enabled != settings_.audio_enabled);

	settings_ = next;
	if (needs_sync)
		++content_generation_;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (needs_sync) {
		sync_obs_child_locked();
	} else if (audio_changed && child_) {
		obs_source_set_muted(child_, !settings_.audio_enabled);
		sync_audio_capture_locked();
	}
#else
	(void)needs_sync;
	(void)audio_changed;
#endif
	notify_changed_locked();
}

void sm_browser_layer_t::sync_canvas_size(uint32_t canvas_width, uint32_t canvas_height)
{
	if (canvas_width == 0 || canvas_height == 0)
		return;
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (canvas_width_ == canvas_width && canvas_height_ == canvas_height)
		return;
	canvas_width_ = canvas_width;
	canvas_height_ = canvas_height;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (settings_.auto_resolution)
		sync_obs_child_locked();
#endif
	if (settings_.auto_resolution)
		notify_changed_locked();
}

void sm_browser_layer_t::set_enabled(bool enabled)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (settings_.enabled == enabled)
		return;
	settings_.enabled = enabled;
	notify_changed_locked();
}

void sm_browser_layer_t::set_visible(bool visible)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (settings_.visible == visible)
		return;
	settings_.visible = visible;
	notify_changed_locked();
}

void sm_browser_layer_t::set_url(const std::string &url_or_path, bool force_local_file)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	if (force_local_file || (!url_or_path.empty() && !sm_browser_looks_like_url(url_or_path))) {
		settings_.is_local_file = true;
		settings_.local_file = url_or_path;
	} else {
		settings_.is_local_file = false;
		settings_.url = url_or_path;
	}
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sync_obs_child_locked();
#endif
	notify_changed_locked();
}

void sm_browser_layer_t::set_local_file(const std::string &local_file)
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	settings_.is_local_file = true;
	settings_.local_file = local_file;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	sync_obs_child_locked();
#endif
	notify_changed_locked();
}

bool sm_browser_layer_t::reload()
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	++reload_count_;
	++content_generation_;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!child_)
		return false;
	obs_properties_t *props = obs_source_properties(child_);
	if (props) {
		obs_property_t *refresh = obs_properties_get(props, "refreshnocache");
		if (refresh)
			obs_property_button_clicked(refresh, child_);
		obs_properties_destroy(props);
	}
#endif
	notify_changed_locked();
	return true;
}

bool sm_browser_layer_t::dispatch_js_event(const std::string &event_name, const std::string &json_payload)
{
	if (event_name.empty())
		return false;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	obs_source_t *child_ref = nullptr;
#endif
	bool enabled = false;
	{
		std::lock_guard<std::recursive_mutex> lock(mutex_);
		enabled = settings_.enabled;
		if (!enabled)
			return false;
		++dispatched_event_count_;
		last_event_name_ = event_name;
		last_event_payload_ = json_payload.empty() ? "null" : json_payload;
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		if (child_)
			child_ref = obs_source_get_ref(child_);
#endif
	}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!child_ref)
		return false;
	proc_handler_t *ph = obs_source_get_proc_handler(child_ref);
	bool called = false;
	if (ph) {
		calldata_t cd{};
		calldata_set_string(&cd, "eventName", event_name.c_str());
		calldata_set_string(&cd, "jsonString", json_payload.empty() ? "null" : json_payload.c_str());
		called = proc_handler_call(ph, "javascript_event", &cd);
		calldata_free(&cd);
	}
	obs_source_release(child_ref);
	return called;
#else
	return true;
#endif
}

uint32_t sm_browser_layer_t::effective_width() const
{
	if (settings_.auto_resolution)
		return canvas_width_;
	return settings_.width > 0 ? settings_.width : canvas_width_;
}

uint32_t sm_browser_layer_t::effective_height() const
{
	if (settings_.auto_resolution)
		return canvas_height_;
	return settings_.height > 0 ? settings_.height : canvas_height_;
}

uint64_t sm_browser_layer_t::dispatched_event_count() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return dispatched_event_count_;
}

uint64_t sm_browser_layer_t::content_generation() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return content_generation_;
}

std::string sm_browser_layer_t::last_dispatched_event_name() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return last_event_name_;
}

std::string sm_browser_layer_t::last_dispatched_event_payload() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return last_event_payload_;
}

sm_browser_status_t sm_browser_layer_t::build_status_snapshot_locked() const
{
	sm_browser_status_t st;
	st.available = available_;
	st.enabled = settings_.enabled;
	st.visible = settings_.visible;
	st.overlay_mode = settings_.overlay_mode;
	st.template_id = settings_.template_id;
	st.is_local_file = settings_.is_local_file;
	st.url = settings_.url;
	st.local_file = settings_.local_file;
	st.auto_resolution = settings_.auto_resolution;
	st.width = effective_width();
	st.height = effective_height();
	st.transparent = settings_.transparent;
	st.fps = settings_.fps;
	st.audio_enabled = settings_.audio_enabled;
	st.reload_count = reload_count_;
	st.css = sm_browser_build_css(settings_.transparent);
	return st;
}

sm_browser_status_t sm_browser_layer_t::get_status() const
{
	std::lock_guard<std::recursive_mutex> lock(mutex_);
	return build_status_snapshot_locked();
}

void sm_browser_layer_t::notify_changed_locked()
{
	if (!on_state_changed_)
		return;
	on_state_changed_(build_status_snapshot_locked());
}

} // namespace sm
