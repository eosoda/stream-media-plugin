/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "settings/settings.h"

#include "audio/audio-loudness.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <random>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-module.h>
#include <util/platform.h>
#endif

namespace sm {

namespace {

std::mutex g_config_mutex;
sm_global_config_t g_global_config;

std::string to_lower_ascii(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(),
		       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return value;
}

std::string json_escape(const std::string &in)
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
		case '\b':
			out += "\\b";
			break;
		case '\f':
			out += "\\f";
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

void skip_ws(const std::string &s, size_t &pos)
{
	while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
		++pos;
}

bool parse_json_string_at(const std::string &s, size_t &pos, std::string *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '"')
		return false;
	++pos;
	std::string result;
	while (pos < s.size()) {
		const char ch = s[pos++];
		if (ch == '"') {
			if (out)
				*out = result;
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
				result.push_back(esc);
				break;
			case 'b':
				result.push_back('\b');
				break;
			case 'f':
				result.push_back('\f');
				break;
			case 'n':
				result.push_back('\n');
				break;
			case 'r':
				result.push_back('\r');
				break;
			case 't':
				result.push_back('\t');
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
					result.push_back(static_cast<char>(cp));
				} else if (cp < 0x800u) {
					result.push_back(static_cast<char>(0xC0u | (cp >> 6)));
					result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				} else if (cp < 0x10000u) {
					result.push_back(static_cast<char>(0xE0u | (cp >> 12)));
					result.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				} else {
					result.push_back(static_cast<char>(0xF0u | (cp >> 18)));
					result.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
					result.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				}
				break;
			}
			default:
				result.push_back(esc);
				break;
			}
		} else {
			result.push_back(ch);
		}
	}
	return false;
}

bool skip_json_value(const std::string &s, size_t &pos)
{
	skip_ws(s, pos);
	if (pos >= s.size())
		return false;
	const char ch = s[pos];
	if (ch == '"') {
		return parse_json_string_at(s, pos, nullptr);
	}
	if (ch == '{' || ch == '[') {
		const char open = ch;
		const char close = (open == '{') ? '}' : ']';
		int depth = 0;
		while (pos < s.size()) {
			if (s[pos] == '"') {
				if (!parse_json_string_at(s, pos, nullptr))
					return false;
				continue;
			}
			if (s[pos] == open)
				++depth;
			else if (s[pos] == close) {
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
	while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
	       !std::isspace(static_cast<unsigned char>(s[pos]))) {
		++pos;
	}
	return true;
}

std::vector<std::string> parse_string_array_json(const std::string &arr_json)
{
	std::vector<std::string> out;
	size_t pos = 0;
	skip_ws(arr_json, pos);
	if (pos >= arr_json.size() || arr_json[pos] != '[')
		return out;
	++pos;
	while (pos < arr_json.size()) {
		skip_ws(arr_json, pos);
		if (pos >= arr_json.size() || arr_json[pos] == ']')
			break;
		if (arr_json[pos] == ',') {
			++pos;
			continue;
		}
		std::string s;
		if (!parse_json_string_at(arr_json, pos, &s))
			break;
		if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end())
			out.push_back(std::move(s));
	}
	return out;
}

void write_string_array_json(std::ostringstream &oss, const std::vector<std::string> &items)
{
	oss << "[";
	for (size_t i = 0; i < items.size(); ++i) {
		if (i > 0)
			oss << ",";
		oss << "\"" << json_escape(items[i]) << "\"";
	}
	oss << "]";
}

bool parse_json_bool(const std::string &json, const std::string &key, bool default_val)
{
	const std::string token = "\"" + key + "\"";
	const size_t key_pos = json.find(token);
	if (key_pos == std::string::npos)
		return default_val;
	const size_t colon = json.find(':', key_pos + token.size());
	if (colon == std::string::npos)
		return default_val;
	size_t val_start = colon + 1;
	skip_ws(json, val_start);
	if (json.compare(val_start, 4, "true") == 0)
		return true;
	if (json.compare(val_start, 5, "false") == 0)
		return false;
	return default_val;
}

int parse_json_int(const std::string &json, const std::string &key, int default_val)
{
	const std::string token = "\"" + key + "\"";
	const size_t key_pos = json.find(token);
	if (key_pos == std::string::npos)
		return default_val;
	const size_t colon = json.find(':', key_pos + token.size());
	if (colon == std::string::npos)
		return default_val;
	size_t val_start = colon + 1;
	skip_ws(json, val_start);
	if (val_start >= json.size())
		return default_val;
	try {
		return std::stoi(json.substr(val_start));
	} catch (...) {
		return default_val;
	}
}

double parse_json_double(const std::string &json, const std::string &key, double default_val)
{
	const std::string token = "\"" + key + "\"";
	const size_t key_pos = json.find(token);
	if (key_pos == std::string::npos)
		return default_val;
	const size_t colon = json.find(':', key_pos + token.size());
	if (colon == std::string::npos)
		return default_val;
	size_t val_start = colon + 1;
	skip_ws(json, val_start);
	if (val_start >= json.size())
		return default_val;
	try {
		return std::stod(json.substr(val_start));
	} catch (...) {
		return default_val;
	}
}

std::string parse_json_string(const std::string &json, const std::string &key, const std::string &default_val = "")
{
	const std::string token = "\"" + key + "\"";
	const size_t key_pos = json.find(token);
	if (key_pos == std::string::npos)
		return default_val;
	const size_t colon = json.find(':', key_pos + token.size());
	if (colon == std::string::npos)
		return default_val;
	size_t val_start = colon + 1;
	std::string parsed;
	if (!parse_json_string_at(json, val_start, &parsed))
		return default_val;
	return parsed;
}

} // namespace

std::string sm_generate_uuid()
{
	std::random_device rd;
	std::mt19937_64 gen(rd());
	std::uniform_int_distribution<uint32_t> dist(0, 0xFFFFFFFFu);

	std::array<uint8_t, 16> bytes{};
	for (size_t i = 0; i < 16; i += 4) {
		const uint32_t v = dist(gen);
		bytes[i] = static_cast<uint8_t>((v >> 24) & 0xFF);
		bytes[i + 1] = static_cast<uint8_t>((v >> 16) & 0xFF);
		bytes[i + 2] = static_cast<uint8_t>((v >> 8) & 0xFF);
		bytes[i + 3] = static_cast<uint8_t>(v & 0xFF);
	}

	// RFC 4122 version 4 UUID bits
	bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
	bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);

	char buf[40]{};
	std::snprintf(buf, sizeof(buf),
		      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
		      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
		      bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
	return std::string(buf);
}

const char *sm_scale_mode_to_string(sm_scale_mode_t mode)
{
	switch (mode) {
	case sm_scale_mode_t::SM_SCALE_COVER:
		return "COVER";
	case sm_scale_mode_t::SM_SCALE_STRETCH:
		return "STRETCH";
	case sm_scale_mode_t::SM_SCALE_FIT:
	default:
		return "FIT";
	}
}

sm_scale_mode_t sm_scale_mode_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_scale_mode_t::SM_SCALE_COVER;
	case 2:
		return sm_scale_mode_t::SM_SCALE_STRETCH;
	case 0:
	default:
		return sm_scale_mode_t::SM_SCALE_FIT;
	}
}

sm_scale_mode_t sm_scale_mode_from_string(const std::string &value)
{
	const std::string lower = to_lower_ascii(value);
	if (lower == "cover")
		return sm_scale_mode_t::SM_SCALE_COVER;
	if (lower == "stretch")
		return sm_scale_mode_t::SM_SCALE_STRETCH;
	return sm_scale_mode_t::SM_SCALE_FIT;
}

const char *sm_end_behavior_to_string(sm_end_behavior_t behavior)
{
	switch (behavior) {
	case sm_end_behavior_t::SM_END_CLEAR_SCREEN:
		return "CLEAR";
	case sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME:
	default:
		return "FREEZE";
	}
}

sm_end_behavior_t sm_end_behavior_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_end_behavior_t::SM_END_CLEAR_SCREEN;
	case 0:
	default:
		return sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
	}
}

sm_end_behavior_t sm_end_behavior_from_string(const std::string &value)
{
	const std::string lower = to_lower_ascii(value);
	if (lower == "clear" || lower == "clear_screen")
		return sm_end_behavior_t::SM_END_CLEAR_SCREEN;
	return sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
}

const char *sm_drop_mode_to_string(sm_drop_mode_t mode)
{
	switch (mode) {
	case sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS:
		return "preserve_obs";
	case sm_drop_mode_t::SM_DROP_MODE_ASK:
		return "ask";
	case sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT:
	default:
		return "stream_media_default";
	}
}

sm_drop_mode_t sm_drop_mode_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS;
	case 2:
		return sm_drop_mode_t::SM_DROP_MODE_ASK;
	case 0:
	default:
		return sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT;
	}
}

sm_preview_drop_action_t sm_preview_drop_action_from_int(int value)
{
	switch (value) {
	case 0:
		return sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY;
	case 1:
	default:
		return sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY;
	}
}

sm_audio_monitoring_t sm_audio_monitoring_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY;
	case 2:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT;
	case 0:
	default:
		return sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF;
	}
}

sm_dock_density_t sm_dock_density_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_dock_density_t::SM_DOCK_DENSITY_COMPACT;
	case 0:
	default:
		return sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE;
	}
}

sm_item_color_t sm_item_color_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_item_color_t::SM_COLOR_BLUE;
	case 2:
		return sm_item_color_t::SM_COLOR_PURPLE;
	case 3:
		return sm_item_color_t::SM_COLOR_RED;
	case 4:
		return sm_item_color_t::SM_COLOR_GREEN;
	case 5:
		return sm_item_color_t::SM_COLOR_AMBER;
	case 0:
	default:
		return sm_item_color_t::SM_COLOR_NONE;
	}
}

const char *sm_item_color_hex(sm_item_color_t color)
{
	switch (color) {
	case sm_item_color_t::SM_COLOR_BLUE:
		return "#3b82f6";
	case sm_item_color_t::SM_COLOR_PURPLE:
		return "#8b5cf6";
	case sm_item_color_t::SM_COLOR_RED:
		return "#ef4444";
	case sm_item_color_t::SM_COLOR_GREEN:
		return "#22c55e";
	case sm_item_color_t::SM_COLOR_AMBER:
		return "#f59e0b";
	case sm_item_color_t::SM_COLOR_NONE:
	default:
		return "";
	}
}

sm_item_type_t sm_item_type_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_item_type_t::SM_ITEM_IMAGE;
	case 2:
		return sm_item_type_t::SM_ITEM_HEADER;
	case 0:
	default:
		return sm_item_type_t::SM_ITEM_VIDEO;
	}
}

const char *sm_item_type_to_string(sm_item_type_t type)
{
	switch (type) {
	case sm_item_type_t::SM_ITEM_IMAGE:
		return "image";
	case sm_item_type_t::SM_ITEM_HEADER:
		return "header";
	case sm_item_type_t::SM_ITEM_VIDEO:
	default:
		return "video";
	}
}

sm_scene_leave_action_t sm_scene_leave_action_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP;
	case 2:
		return sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE;
	case 3:
		return sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE;
	case 0:
	default:
		return sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL;
	}
}

sm_duplicate_policy_t sm_duplicate_policy_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_duplicate_policy_t::SM_DUP_BLOCK;
	case 2:
		return sm_duplicate_policy_t::SM_DUP_ALLOW;
	case 0:
	default:
		return sm_duplicate_policy_t::SM_DUP_ASK;
	}
}

sm_source_role_t sm_source_role_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_source_role_t::SM_ROLE_INDIVIDUAL;
	case 2:
		return sm_source_role_t::SM_ROLE_SEQUENCES;
	case 0:
	default:
		return sm_source_role_t::SM_ROLE_CUSTOM;
	}
}

sm_block_end_action_t sm_block_end_action_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK;
	case 2:
		return sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM;
	case 3:
		return sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE;
	case 4:
		return sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE;
	case 5:
		return sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET;
	case 6:
		return sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM;
	case 0:
	default:
		return sm_block_end_action_t::SM_BLOCK_END_STOP;
	}
}

const char *sm_block_end_action_to_string(sm_block_end_action_t action)
{
	switch (action) {
	case sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK:
		return "loop_block";
	case sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM:
		return "cue_first_item";
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE:
		return "play_first_once";
	case sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE:
		return "switch_scene";
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET:
		return "play_target";
	case sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM:
		return "stop_stream";
	case sm_block_end_action_t::SM_BLOCK_END_STOP:
	default:
		return "stop";
	}
}

sm_dock_mode_t sm_dock_mode_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_dock_mode_t::SM_DOCK_MODE_FIXED;
	case 2:
		return sm_dock_mode_t::SM_DOCK_MODE_TABS;
	case 0:
	default:
		return sm_dock_mode_t::SM_DOCK_MODE_AUTO;
	}
}

sm_audio_norm_mode_t sm_audio_norm_mode_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_ON;
	case 2:
		return sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF;
	case 0:
	default:
		return sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT;
	}
}

sm_stop_stream_scope_t sm_stop_stream_scope_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
	case 2:
		return sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY;
	case 3:
		return sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY;
	case 4:
		return sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS;
	case 0:
	default:
		return sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL;
	}
}

void sm_resolve_item_audio_policy(const sm_playlist_item_t &item, const sm_global_config_t &gcfg, double *out_gain_db,
				  bool *out_norm_enabled, double *out_target_lufs, double *out_max_gain_db,
				  int *out_fade_out_ms)
{
	if (out_gain_db)
		*out_gain_db = sm_clamp_gain_db(item.audio_gain_db);
	if (out_norm_enabled) {
		switch (item.audio_norm_mode) {
		case sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_ON:
			*out_norm_enabled = true;
			break;
		case sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF:
			*out_norm_enabled = false;
			break;
		case sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT:
		default:
			*out_norm_enabled = gcfg.audio_normalize_enabled;
			break;
		}
	}
	if (out_target_lufs)
		*out_target_lufs = sm_clamp_target_lufs(gcfg.audio_target_lufs);
	if (out_max_gain_db)
		*out_max_gain_db = sm_clamp_max_gain_db(gcfg.audio_max_gain_db);
	if (out_fade_out_ms) {
		*out_fade_out_ms = (item.audio_fade_out_ms >= 0) ? sm_clamp_fade_out_ms(item.audio_fade_out_ms)
								 : sm_clamp_fade_out_ms(gcfg.audio_fade_out_ms);
	}
}

int64_t sm_compute_item_effective_duration_ms(int64_t raw_duration_ms, int64_t trim_in_ms, int64_t trim_out_ms,
					      int speed_percent, sm_item_type_t item_type, int64_t still_duration_ms)
{
	if (item_type == sm_item_type_t::SM_ITEM_HEADER)
		return 0;
	if (item_type == sm_item_type_t::SM_ITEM_IMAGE)
		return std::max<int64_t>(0, still_duration_ms);

	int64_t base_ms = 0;
	if (raw_duration_ms <= 0) {
		if (trim_out_ms > 0 && trim_out_ms > std::max<int64_t>(0, trim_in_ms))
			base_ms = trim_out_ms - std::max<int64_t>(0, trim_in_ms);
		else
			return 0;
	} else {
		const int64_t start = std::clamp<int64_t>(trim_in_ms, 0, raw_duration_ms);
		const int64_t end =
			(trim_out_ms > start) ? std::min<int64_t>(trim_out_ms, raw_duration_ms) : raw_duration_ms;
		base_ms = std::max<int64_t>(0, end - start);
	}

	const int clamped_speed = sm_clamp_speed_percent(speed_percent);
	if (clamped_speed == 100 || base_ms <= 0)
		return base_ms;
	return std::max<int64_t>(1, static_cast<int64_t>(std::llround(static_cast<double>(base_ms) * 100.0 /
								      static_cast<double>(clamped_speed))));
}

sm_rundown_summary_t sm_compute_rundown_summary(
	const std::vector<sm_playlist_item_t> &items,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup)
{
	sm_rundown_summary_t out;
	for (const auto &it : items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		++out.total_items;
		if (it.played)
			++out.played_items;
		const int64_t raw_ms = (it.item_type == sm_item_type_t::SM_ITEM_IMAGE)
					       ? 0
					       : (duration_lookup ? std::max<int64_t>(0, duration_lookup(it.file_path))
								  : 0);
		const int64_t eff_ms = sm_compute_item_effective_duration_ms(
			raw_ms, it.trim_in_ms, it.trim_out_ms, it.speed_percent, it.item_type, it.still_duration_ms);
		if (eff_ms > 0) {
			++out.known_duration_items;
			out.total_effective_ms += eff_ms;
			if (!it.played)
				out.remaining_effective_ms += eff_ms;
		}
	}
	return out;
}

sm_transition_type_t sm_transition_type_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK;
	case 2:
		return sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT;
	case 3:
		return sm_transition_type_t::SM_TRANSITION_WIPE_LEFT;
	case 0:
	default:
		return sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	}
}

sm_transition_type_t sm_transition_type_from_string(const std::string &value)
{
	const std::string lower = to_lower_ascii(value);
	if (lower == "dip_to_black" || lower == "diptoblack" || lower == "dip")
		return sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK;
	if (lower == "slide_left" || lower == "slideleft" || lower == "slide")
		return sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT;
	if (lower == "wipe_left" || lower == "wipeleft" || lower == "wipe")
		return sm_transition_type_t::SM_TRANSITION_WIPE_LEFT;
	return sm_transition_type_t::SM_TRANSITION_CROSSFADE;
}

const char *sm_transition_type_to_string(sm_transition_type_t type)
{
	switch (type) {
	case sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK:
		return "dip_to_black";
	case sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT:
		return "slide_left";
	case sm_transition_type_t::SM_TRANSITION_WIPE_LEFT:
		return "wipe_left";
	case sm_transition_type_t::SM_TRANSITION_CROSSFADE:
	default:
		return "crossfade";
	}
}

bool sm_is_supported_image_extension(const std::string &file_path)
{
	if (file_path.empty())
		return false;
	static constexpr std::array<const char *, 5> kImageExts = {
		".png", ".jpg", ".jpeg", ".webp", ".bmp",
	};
	const std::filesystem::path p = sm_path_from_utf8(file_path);
	const std::string ext = to_lower_ascii(sm_path_to_utf8(p.extension()));
	return std::find(kImageExts.begin(), kImageExts.end(), ext) != kImageExts.end();
}

double sm_clamp_volume_percent(double volume_percent)
{
	return std::clamp(volume_percent, 0.0, 100.0);
}

int sm_clamp_fps(int fps)
{
	return std::clamp(fps, 1, 120);
}

int sm_clamp_crossfade_ms(int ms)
{
	return std::clamp(ms, 0, 2000);
}

int sm_clamp_speed_percent(int speed_percent)
{
	return std::clamp(speed_percent, 50, 200);
}

int sm_clamp_anti_pop_ms(int ms)
{
	return std::clamp(ms, 0, 300);
}

int sm_clamp_countdown_sec(int sec)
{
	return std::clamp(sec, 0, 300);
}

sm_dock_appearance_t sm_dock_appearance_preset_full()
{
	return sm_dock_appearance_t{};
}

sm_dock_appearance_t sm_dock_appearance_preset_compact_live()
{
	sm_dock_appearance_t a;
	a.density = sm_dock_density_t::SM_DOCK_DENSITY_COMPACT;
	a.show_player_card = true;
	a.show_send_program_btn = true;
	a.show_volume_row = false;
	a.show_overlay_row = false;
	a.show_vu_meter = true;
	a.show_countdown = true;
	a.show_list_modes = true;
	a.show_search_bar = false;
	a.show_import_export = false;
	a.show_row_index = true;
	a.show_row_pgm_btn = false;
	a.show_row_metadata = false;
	a.show_cue_preview = false;
	a.show_row_duration = true;
	a.show_rundown_footer = true;
	a.show_row_thumbnails = false;
	a.show_played_state = true;
	a.show_color_tags = true;
	a.show_row_actions_on_hover = true;
	a.show_next_indicator = true;
	a.expand_show_thumbnail = false;
	a.expand_full_title = true;
	a.expand_show_tech_info = false;
	a.expand_show_timing_audio = true;
	a.expand_show_automations = true;
	a.expand_show_note = true;
	a.expand_show_filename = false;
	a.expand_show_queue_status = false;
	a.expand_hide_compact_meta = true;
	a.expand_show_overlay_controls = true;
	return a;
}

sm_item_edit_validation_t sm_validate_playlist_item_edit(const std::string &file_path, bool is_supported_ext,
							 int64_t trim_in_ms, int64_t trim_out_ms, bool loop,
							 bool stop_stream_on_end)
{
	sm_item_edit_validation_t out;
	if (file_path.empty() || !is_supported_ext) {
		out.valid = false;
		out.error_invalid_file = true;
	}
	if (trim_out_ms > 0 && trim_out_ms <= std::max<int64_t>(0, trim_in_ms)) {
		out.valid = false;
		out.error_invalid_trim_range = true;
	}
	if (loop && stop_stream_on_end) {
		out.warn_loop_overrides_stop_stream = true;
	}
	return out;
}

sm_playlist_item_t sm_playlist_make_item_from_path(const std::string &file_path)
{
	sm_playlist_item_t item;
	item.id = sm_generate_uuid();
	item.file_path = file_path;
	if (sm_is_supported_image_extension(file_path))
		item.item_type = sm_item_type_t::SM_ITEM_IMAGE;

	const std::filesystem::path p = sm_path_from_utf8(file_path);
	std::string stem = sm_path_to_utf8(p.stem());
	if (stem.empty())
		stem = sm_path_to_utf8(p.filename());
	item.title = stem.empty() ? std::string("Vídeo") : stem;
	return item;
}

sm_playlist_item_t sm_playlist_make_header_item(const std::string &title, sm_item_color_t color)
{
	sm_playlist_item_t item;
	item.id = sm_generate_uuid();
	item.item_type = sm_item_type_t::SM_ITEM_HEADER;
	item.title = title.empty() ? std::string("Bloco") : title;
	item.color_tag = color;
	item.header_collapsed = false;
	return item;
}

int64_t sm_playlist_compute_block_duration_ms(
	const std::vector<sm_playlist_item_t> &items, size_t header_index,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup)
{
	if (header_index >= items.size() || items[header_index].item_type != sm_item_type_t::SM_ITEM_HEADER)
		return 0;
	int64_t total_ms = 0;
	for (size_t i = header_index + 1; i < items.size(); ++i) {
		const auto &it = items[i];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			break;
		const int64_t raw_ms = (it.item_type == sm_item_type_t::SM_ITEM_IMAGE)
					       ? 0
					       : (duration_lookup ? std::max<int64_t>(0, duration_lookup(it.file_path))
								  : 0);
		total_ms += sm_compute_item_effective_duration_ms(raw_ms, it.trim_in_ms, it.trim_out_ms,
								  it.speed_percent, it.item_type, it.still_duration_ms);
	}
	return total_ms;
}

std::vector<sm_relocate_match_t> sm_playlist_resolve_relocate_siblings(
	const std::vector<sm_playlist_item_t> &items, const std::string &exclude_item_id,
	const std::function<bool(const std::string &file_path)> &is_missing_fn, const std::string &new_dir_utf8,
	const std::function<bool(const std::string &candidate_path)> &candidate_exists_fn)
{
	std::vector<sm_relocate_match_t> matches;
	if (new_dir_utf8.empty() || !is_missing_fn || !candidate_exists_fn)
		return matches;

	const std::filesystem::path base_dir = sm_path_from_utf8(new_dir_utf8);
	for (const auto &it : items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER || it.id == exclude_item_id || it.file_path.empty())
			continue;
		if (!is_missing_fn(it.file_path))
			continue;
		const std::filesystem::path old_path = sm_path_from_utf8(it.file_path);
		const std::filesystem::path filename = old_path.filename();
		if (filename.empty())
			continue;
		std::filesystem::path candidate = base_dir / filename;
		const std::u8string u8 = candidate.generic_u8string();
		const std::string candidate_utf8(reinterpret_cast<const char *>(u8.data()), u8.size());
		if (candidate_exists_fn(candidate_utf8))
			matches.push_back({it.id, candidate_utf8});
	}
	return matches;
}

void sm_settings_sanitize_for_startup(sm_source_settings_t *settings)
{
	if (!settings || settings->playlist.empty())
		return;
	settings->video.autoplay = false;
	settings->video.restart_on_activate = false;
	settings->video.file_path.clear();
	settings->active_item_id.clear();
	settings->queued_next_item_id.clear();
}

std::string sm_playlist_normalize_path_key(const std::string &file_path)
{
	if (file_path.empty())
		return {};
	const std::u8string norm_u8 = sm_path_from_utf8(file_path).lexically_normal().generic_u8string();
	std::string normalized(reinterpret_cast<const char *>(norm_u8.data()), norm_u8.size());
#if defined(_WIN32)
	normalized = to_lower_ascii(std::move(normalized));
#endif
	return normalized;
}

bool sm_playlist_contains_file(const std::vector<sm_playlist_item_t> &items, const std::string &file_path)
{
	const std::string needle = sm_playlist_normalize_path_key(file_path);
	if (needle.empty())
		return false;
	for (const auto &it : items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		if (sm_playlist_normalize_path_key(it.file_path) == needle)
			return true;
	}
	return false;
}

std::string sm_playlist_serialize_json(const std::vector<sm_playlist_item_t> &items)
{
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "[";
	for (size_t i = 0; i < items.size(); ++i) {
		const auto &it = items[i];
		if (i > 0)
			oss << ",";
		oss << "{"
		    << "\"id\":\"" << json_escape(it.id) << "\","
		    << "\"title\":\"" << json_escape(it.title) << "\","
		    << "\"file_path\":\"" << json_escape(it.file_path) << "\","
		    << "\"volume_percent\":" << std::fixed << std::setprecision(2)
		    << sm_clamp_volume_percent(it.volume_percent) << ","
		    << "\"loop\":" << (it.loop ? "true" : "false") << ","
		    << "\"scale_mode\":" << static_cast<int>(it.scale_mode) << ","
		    << "\"end_behavior\":" << static_cast<int>(it.end_behavior) << ","
		    << "\"stop_stream_on_end\":" << (it.stop_stream_on_end ? "true" : "false") << ","
		    << "\"trim_in_ms\":" << std::max<int64_t>(0, it.trim_in_ms) << ","
		    << "\"trim_out_ms\":" << std::max<int64_t>(0, it.trim_out_ms) << ","
		    << "\"crossfade_ms\":" << sm_clamp_crossfade_ms(it.crossfade_ms) << ","
		    << "\"target_scene_on_end\":\"" << json_escape(it.target_scene_on_end) << "\","
		    << "\"cue_remaining_ms\":" << std::max<int64_t>(0, it.cue_remaining_ms) << ","
		    << "\"cue_show_overlay\":" << (it.cue_show_overlay ? "true" : "false") << ","
		    << "\"use_custom_overlay\":" << (it.use_custom_overlay ? "true" : "false") << ","
		    << "\"overlay_visible\":" << (it.overlay_visible ? "true" : "false") << ","
		    << "\"overlay_is_local_file\":" << (it.overlay_is_local_file ? "true" : "false") << ","
		    << "\"overlay_url\":\"" << json_escape(it.overlay_url) << "\","
		    << "\"overlay_local_file\":\"" << json_escape(it.overlay_local_file) << "\","
		    << "\"overlay_mode\":" << static_cast<int>(it.overlay_mode) << ","
		    << "\"overlay_template_id\":\"" << json_escape(it.overlay_template_id) << "\","
		    << "\"overlay_template_data\":" << sm_template_data_to_json(it.overlay_template_data) << ","
		    << "\"played\":" << (it.played ? "true" : "false") << ","
		    << "\"color_tag\":" << static_cast<int>(it.color_tag) << ","
		    << "\"note\":\"" << json_escape(it.note) << "\","
		    << "\"item_type\":" << static_cast<int>(it.item_type) << ","
		    << "\"header_collapsed\":" << (it.header_collapsed ? "true" : "false") << ","
		    << "\"still_duration_ms\":" << std::max<int64_t>(0, it.still_duration_ms) << ","
		    << "\"speed_percent\":" << sm_clamp_speed_percent(it.speed_percent) << ","
		    << "\"transition_type\":" << static_cast<int>(it.transition_type) << ","
		    << "\"block_end_action\":" << static_cast<int>(it.block_end_action) << ","
		    << "\"block_end_screen\":" << static_cast<int>(it.block_end_screen) << ","
		    << "\"block_end_target_scene\":\"" << json_escape(it.block_end_target_scene) << "\","
		    << "\"block_end_target_id\":\"" << json_escape(it.block_end_target_id) << "\","
		    << "\"block_sequential\":" << (it.block_sequential ? "true" : "false") << ","
		    << "\"audio_gain_db\":" << std::fixed << std::setprecision(2) << sm_clamp_gain_db(it.audio_gain_db)
		    << ","
		    << "\"audio_norm_mode\":" << static_cast<int>(it.audio_norm_mode) << ","
		    << "\"audio_fade_out_ms\":"
		    << ((it.audio_fade_out_ms < 0) ? -1 : sm_clamp_fade_out_ms(it.audio_fade_out_ms)) << ","
		    << "\"stop_stream_scope\":" << static_cast<int>(it.stop_stream_target.scope) << ","
		    << "\"stop_stream_targets\":";
		write_string_array_json(oss, it.stop_stream_target.targets);
		oss << "}";
	}
	oss << "]";
	return oss.str();
}

bool sm_playlist_deserialize_json(const std::string &json, std::vector<sm_playlist_item_t> *out_items)
{
	if (!out_items)
		return false;
	out_items->clear();

	size_t pos = 0;
	skip_ws(json, pos);
	if (pos >= json.size())
		return true;
	if (json[pos] != '[')
		return false;
	++pos;

	while (pos < json.size()) {
		skip_ws(json, pos);
		if (pos >= json.size())
			return false;
		if (json[pos] == ']') {
			++pos;
			return true;
		}
		if (json[pos] == ',') {
			++pos;
			continue;
		}
		if (json[pos] != '{')
			return false;
		++pos;

		sm_playlist_item_t item;
		bool has_explicit_overlay_mode = false;
		while (pos < json.size()) {
			skip_ws(json, pos);
			if (pos >= json.size())
				return false;
			if (json[pos] == '}') {
				++pos;
				break;
			}
			if (json[pos] == ',') {
				++pos;
				continue;
			}

			std::string key;
			if (!parse_json_string_at(json, pos, &key))
				return false;
			skip_ws(json, pos);
			if (pos >= json.size() || json[pos] != ':')
				return false;
			++pos;
			skip_ws(json, pos);
			if (pos >= json.size())
				return false;

			if (json[pos] == '"') {
				std::string val;
				if (!parse_json_string_at(json, pos, &val))
					return false;
				if (key == "id")
					item.id = val;
				else if (key == "title")
					item.title = val;
				else if (key == "file_path")
					item.file_path = val;
				else if (key == "target_scene_on_end")
					item.target_scene_on_end = val;
				else if (key == "overlay_url")
					item.overlay_url = val;
				else if (key == "overlay_local_file")
					item.overlay_local_file = val;
				else if (key == "overlay_template_id")
					item.overlay_template_id = val;
				else if (key == "note")
					item.note = val;
				else if (key == "block_end_target_scene")
					item.block_end_target_scene = val;
				else if (key == "block_end_target_id")
					item.block_end_target_id = val;
			} else if (json.compare(pos, 4, "true") == 0) {
				pos += 4;
				if (key == "loop")
					item.loop = true;
				else if (key == "stop_stream_on_end")
					item.stop_stream_on_end = true;
				else if (key == "cue_show_overlay")
					item.cue_show_overlay = true;
				else if (key == "use_custom_overlay")
					item.use_custom_overlay = true;
				else if (key == "overlay_visible")
					item.overlay_visible = true;
				else if (key == "overlay_is_local_file")
					item.overlay_is_local_file = true;
				else if (key == "played")
					item.played = true;
				else if (key == "header_collapsed")
					item.header_collapsed = true;
				else if (key == "block_sequential")
					item.block_sequential = true;
			} else if (json.compare(pos, 5, "false") == 0) {
				pos += 5;
				if (key == "loop")
					item.loop = false;
				else if (key == "stop_stream_on_end")
					item.stop_stream_on_end = false;
				else if (key == "cue_show_overlay")
					item.cue_show_overlay = false;
				else if (key == "use_custom_overlay")
					item.use_custom_overlay = false;
				else if (key == "overlay_visible")
					item.overlay_visible = false;
				else if (key == "overlay_is_local_file")
					item.overlay_is_local_file = false;
				else if (key == "played")
					item.played = false;
				else if (key == "header_collapsed")
					item.header_collapsed = false;
				else if (key == "block_sequential")
					item.block_sequential = false;
			} else if (std::isdigit(static_cast<unsigned char>(json[pos])) || json[pos] == '-') {
				size_t end_pos = pos;
				while (end_pos < json.size() &&
				       (std::isdigit(static_cast<unsigned char>(json[end_pos])) ||
					json[end_pos] == '.' || json[end_pos] == '-' || json[end_pos] == '+')) {
					++end_pos;
				}
				const std::string num_str = json.substr(pos, end_pos - pos);
				pos = end_pos;
				try {
					if (key == "volume_percent")
						item.volume_percent = sm_clamp_volume_percent(std::stod(num_str));
					else if (key == "scale_mode")
						item.scale_mode = sm_scale_mode_from_int(std::stoi(num_str));
					else if (key == "end_behavior")
						item.end_behavior = sm_end_behavior_from_int(std::stoi(num_str));
					else if (key == "trim_in_ms")
						item.trim_in_ms = std::max<int64_t>(0, std::stoll(num_str));
					else if (key == "trim_out_ms")
						item.trim_out_ms = std::max<int64_t>(0, std::stoll(num_str));
					else if (key == "crossfade_ms")
						item.crossfade_ms = sm_clamp_crossfade_ms(std::stoi(num_str));
					else if (key == "cue_remaining_ms")
						item.cue_remaining_ms = std::max<int64_t>(0, std::stoll(num_str));
					else if (key == "color_tag")
						item.color_tag = sm_item_color_from_int(std::stoi(num_str));
					else if (key == "item_type")
						item.item_type = sm_item_type_from_int(std::stoi(num_str));
					else if (key == "still_duration_ms")
						item.still_duration_ms = std::max<int64_t>(0, std::stoll(num_str));
					else if (key == "speed_percent")
						item.speed_percent = sm_clamp_speed_percent(std::stoi(num_str));
					else if (key == "transition_type")
						item.transition_type = sm_transition_type_from_int(std::stoi(num_str));
					else if (key == "block_end_action")
						item.block_end_action = sm_block_end_action_from_int(std::stoi(num_str));
					else if (key == "block_end_screen")
						item.block_end_screen = sm_end_behavior_from_int(std::stoi(num_str));
					else if (key == "overlay_mode") {
						item.overlay_mode = sm_item_overlay_mode_from_int(std::stoi(num_str));
						has_explicit_overlay_mode = true;
					} else if (key == "audio_gain_db")
						item.audio_gain_db = sm_clamp_gain_db(std::stod(num_str));
					else if (key == "audio_norm_mode")
						item.audio_norm_mode = sm_audio_norm_mode_from_int(std::stoi(num_str));
					else if (key == "audio_fade_out_ms") {
						const int v = std::stoi(num_str);
						item.audio_fade_out_ms = (v < 0) ? -1 : sm_clamp_fade_out_ms(v);
					} else if (key == "stop_stream_scope") {
						item.stop_stream_target.scope =
							sm_stop_stream_scope_from_int(std::stoi(num_str));
					}
				} catch (...) {
				}
			} else if (key == "stop_stream_targets" && json[pos] == '[') {
				const size_t arr_start = pos;
				if (!skip_json_value(json, pos))
					return false;
				item.stop_stream_target.targets =
					parse_string_array_json(json.substr(arr_start, pos - arr_start));
			} else if (key == "overlay_template_data" && json[pos] == '{') {
				const size_t obj_start = pos;
				if (!skip_json_value(json, pos))
					return false;
				sm_template_data_from_json(json.substr(obj_start, pos - obj_start),
							   &item.overlay_template_data);
			} else {
				if (!skip_json_value(json, pos))
					return false;
			}
		}

		if (!has_explicit_overlay_mode && item.use_custom_overlay)
			item.overlay_mode = sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER;
		if (item.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER)
			item.use_custom_overlay = true;
		if (item.id.empty())
			item.id = sm_generate_uuid();
		if (item.title.empty() && !item.file_path.empty())
			item.title = sm_path_to_utf8(sm_path_from_utf8(item.file_path).stem());
		out_items->push_back(std::move(item));
	}

	return false;
}

namespace {

bool write_text_file_atomic(const std::filesystem::path &target, const std::string &content)
{
	std::error_code ec;
	const std::filesystem::path tmp = std::filesystem::path(target.native() + std::filesystem::path(".tmp").native());
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.is_open())
			return false;
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
		out.flush();
		if (!out.good()) {
			out.close();
			std::filesystem::remove(tmp, ec);
			return false;
		}
	}
	std::filesystem::rename(tmp, target, ec);
	if (ec) {
		// Fallback on Windows when target exists and rename reports EEXIST/EACCES
		ec.clear();
		std::filesystem::copy_file(tmp, target, std::filesystem::copy_options::overwrite_existing, ec);
		std::error_code rm_ec;
		std::filesystem::remove(tmp, rm_ec);
		return !ec;
	}
	return true;
}

} // namespace

bool sm_playlist_export_to_file(const std::string &path, const std::vector<sm_playlist_item_t> &items)
{
	if (path.empty())
		return false;
	return write_text_file_atomic(sm_path_from_utf8(path), sm_playlist_serialize_json(items));
}

bool sm_playlist_import_from_file(const std::string &path, std::vector<sm_playlist_item_t> *out_items)
{
	if (path.empty() || !out_items)
		return false;
	const std::filesystem::path manifest_path = sm_path_from_utf8(path);
	std::ifstream in(manifest_path);
	if (!in.is_open())
		return false;
	std::ostringstream ss;
	ss << in.rdbuf();
	if (!sm_playlist_deserialize_json(ss.str(), out_items))
		return false;

	// Resolve relative paths (e.g. from Portable Package / Collect Files) against manifest folder,
	// rejecting path traversal attempts that escape base_dir or use root/drive-relative prefixes.
	const std::filesystem::path base_dir = manifest_path.parent_path();
	if (!base_dir.empty()) {
		const std::filesystem::path base_norm = base_dir.lexically_normal();
		auto resolve_safe_relative = [&base_norm](std::string &raw_path) {
			if (raw_path.empty())
				return;
			const std::filesystem::path fp = sm_path_from_utf8(raw_path);
			if (!fp.is_relative())
				return;
			// A Windows root-relative path also remains rooted when read on Linux.
			if (fp.has_root_directory() || fp.has_root_name() || raw_path.front() == '\\') {
				raw_path.clear();
				return;
			}
			const std::filesystem::path resolved = (base_norm / fp).lexically_normal();
			const std::filesystem::path rel = resolved.lexically_relative(base_norm);
			if (rel.empty() || *rel.begin() == "..") {
				raw_path.clear();
				return;
			}
			raw_path = sm_path_to_utf8(resolved);
		};
		for (auto &it : *out_items) {
			resolve_safe_relative(it.file_path);
			resolve_safe_relative(it.overlay_local_file);
		}
	}
	return true;
}

namespace {

std::string make_unique_package_filename(const std::filesystem::path &src_path, const std::string &sub_dir,
					 std::unordered_map<std::string, std::string> &used_names)
{
	std::string stem = sm_path_to_utf8(src_path.stem());
	std::string ext = sm_path_to_utf8(src_path.extension());
	if (stem.empty())
		stem = "file";
	std::string candidate = stem + ext;
	auto lower_key = [](const std::string &s) {
		std::string out = s;
		std::transform(out.begin(), out.end(), out.begin(),
			       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return out;
	};
	int suffix = 2;
	while (used_names.find(lower_key(sub_dir + "/" + candidate)) != used_names.end()) {
		candidate = stem + "_" + std::to_string(suffix++) + ext;
	}
	const std::string rel = sub_dir + "/" + candidate;
	used_names[lower_key(rel)] = rel;
	return rel;
}

} // namespace

sm_portable_package_result_t
sm_playlist_export_portable_package(const std::string &dest_dir_utf8, const std::vector<sm_playlist_item_t> &items,
				    const std::vector<sm_overlay_template_def_t> &all_templates,
				    const std::string &source_default_template_id)
{
	sm_portable_package_result_t res;
	if (dest_dir_utf8.empty()) {
		res.error_message = "Pasta de destino inválida.";
		return res;
	}

	std::error_code ec;
	const std::filesystem::path dest_dir = sm_path_from_utf8(dest_dir_utf8);
	std::filesystem::create_directories(dest_dir, ec);
	if (ec) {
		res.error_message = "Não foi possível criar a pasta de destino.";
		return res;
	}

	std::vector<sm_playlist_item_t> export_items = items;
	std::unordered_map<std::string, std::string> copied_media_map;    // norm_src -> rel_path
	std::unordered_map<std::string, std::string> copied_template_map; // norm_src -> rel_path
	std::unordered_map<std::string, std::string> used_rel_names;
	std::unordered_set<std::string> referenced_template_ids;

	if (!source_default_template_id.empty())
		referenced_template_ids.insert(source_default_template_id);

	auto copy_asset = [&](const std::string &src_utf8, const std::string &sub_dir,
			      std::unordered_map<std::string, std::string> &dedup_map, int &copied_counter,
			      int &missing_counter, std::string *out_rel_path) {
		if (src_utf8.empty())
			return;
		const std::string key = sm_playlist_normalize_path_key(src_utf8);
		if (const auto it = dedup_map.find(key); it != dedup_map.end()) {
			if (out_rel_path)
				*out_rel_path = it->second;
			return;
		}
		const std::filesystem::path src_path = sm_path_from_utf8(src_utf8);
		std::error_code f_ec;
		if (!std::filesystem::exists(src_path, f_ec) || !std::filesystem::is_regular_file(src_path, f_ec)) {
			++missing_counter;
			return;
		}
		const std::filesystem::path sub_path = dest_dir / sm_path_from_utf8(sub_dir);
		std::filesystem::create_directories(sub_path, f_ec);
		if (f_ec) {
			++missing_counter;
			return;
		}
		const std::string rel_path = make_unique_package_filename(src_path, sub_dir, used_rel_names);
		const std::filesystem::path dst_path = dest_dir / sm_path_from_utf8(rel_path);
		std::filesystem::copy_file(src_path, dst_path, std::filesystem::copy_options::overwrite_existing, f_ec);
		if (f_ec) {
			++missing_counter;
			return;
		}
		dedup_map[key] = rel_path;
		++copied_counter;
		if (out_rel_path)
			*out_rel_path = rel_path;
	};

	for (auto &it : export_items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;

		if (!it.file_path.empty()) {
			std::string rel_media;
			copy_asset(it.file_path, "media", copied_media_map, res.media_copied, res.media_missing,
				   &rel_media);
			if (!rel_media.empty())
				it.file_path = rel_media;
		}

		if (it.overlay_is_local_file && !it.overlay_local_file.empty()) {
			std::string rel_ovl;
			copy_asset(it.overlay_local_file, "templates", copied_template_map, res.templates_copied,
				   res.templates_missing, &rel_ovl);
			if (!rel_ovl.empty())
				it.overlay_local_file = rel_ovl;
		}

		if (!it.overlay_template_id.empty())
			referenced_template_ids.insert(it.overlay_template_id);
	}

	// Copy custom (non-builtin) overlay templates referenced by the source or items
	for (const auto &tpl_id : referenced_template_ids) {
		const sm_overlay_template_def_t *def = sm_template_find_by_id(all_templates, tpl_id);
		if (!def || def->is_builtin || def->html_path.empty())
			continue;
		copy_asset(def->html_path, "templates", copied_template_map, res.templates_copied,
			   res.templates_missing, nullptr);
	}

	const std::filesystem::path manifest_path = dest_dir / "playlist.json";
	res.manifest_path = sm_path_to_utf8(manifest_path);
	if (!sm_playlist_export_to_file(res.manifest_path, export_items)) {
		res.error_message = "Falha ao gravar playlist.json no pacote portátil.";
		return res;
	}

	res.ok = true;
	return res;
}

int sm_playlist_register_package_templates(const std::string &json_file_path_utf8)
{
	if (json_file_path_utf8.empty())
		return 0;
	const std::filesystem::path templates_dir = sm_path_from_utf8(json_file_path_utf8).parent_path() / "templates";
	std::error_code ec;
	if (!std::filesystem::exists(templates_dir, ec) || !std::filesystem::is_directory(templates_dir, ec))
		return 0;

	sm_global_config_t cfg = sm_global_config_get();
	int registered = 0;
	for (const auto &entry : std::filesystem::directory_iterator(templates_dir, ec)) {
		if (ec)
			break;
		std::error_code entry_ec;
		if (!entry.is_regular_file(entry_ec) || entry_ec)
			continue;
		std::string ext = sm_path_to_utf8(entry.path().extension());
		std::transform(ext.begin(), ext.end(), ext.begin(),
			       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (ext != ".html" && ext != ".htm")
			continue;
		sm_overlay_template_def_t def;
		if (!sm_template_load_from_file(sm_path_to_utf8(entry.path()), &def))
			continue;
		if (def.id.empty() || def.id == SM_BUILTIN_NEWS_GC_TEMPLATE_ID)
			continue;
		const bool already_exists =
			std::any_of(cfg.overlay_templates.begin(), cfg.overlay_templates.end(),
				    [&](const sm_overlay_template_def_t &t) { return t.id == def.id; });
		if (!already_exists) {
			def.is_builtin = false;
			cfg.overlay_templates.push_back(std::move(def));
			++registered;
		}
	}
	if (registered > 0) {
		sm_global_config_set(cfg);
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
		sm_global_config_save_default();
#endif
	}
	return registered;
}

int sm_playlist_compute_next_index(int current_index, int total_count, bool sequential_playback, bool playlist_loop)
{
	if (!sequential_playback || total_count <= 0)
		return -1;
	if (current_index < 0)
		return 0;
	if (current_index + 1 < total_count)
		return current_index + 1;
	if (playlist_loop)
		return 0;
	return -1;
}

int sm_playlist_find_next_playable_index(const std::vector<sm_playlist_item_t> &items, int current_index,
					 bool sequential_playback, bool playlist_loop,
					 const std::function<bool(const std::string &)> &file_valid_fn)
{
	const int total = static_cast<int>(items.size());
	if (!sequential_playback || total <= 0)
		return -1;

	int probe = current_index;
	for (int step = 0; step < total; ++step) {
		const int candidate = sm_playlist_compute_next_index(probe, total, true, playlist_loop);
		if (candidate < 0)
			return -1;
		const auto &it = items[static_cast<size_t>(candidate)];
		if (it.item_type != sm_item_type_t::SM_ITEM_HEADER && (!file_valid_fn || file_valid_fn(it.file_path)))
			return candidate;
		probe = candidate;
	}
	return -1;
}

sm_block_range_t sm_playlist_find_block_range(const std::vector<sm_playlist_item_t> &items, int item_index)
{
	sm_block_range_t r;
	const int total = static_cast<int>(items.size());
	if (total <= 0)
		return r;

	const int clamped = std::clamp(item_index, 0, total - 1);
	if (items[static_cast<size_t>(clamped)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
		r.header_index = clamped;
		r.start_index = clamped + 1;
	} else {
		r.header_index = -1;
		for (int i = clamped - 1; i >= 0; --i) {
			if (items[static_cast<size_t>(i)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
				r.header_index = i;
				break;
			}
		}
		r.start_index = (r.header_index >= 0) ? (r.header_index + 1) : 0;
	}

	r.end_index = total;
	for (int i = r.start_index; i < total; ++i) {
		if (items[static_cast<size_t>(i)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
			r.end_index = i;
			break;
		}
	}
	return r;
}

int sm_playlist_find_block_index_by_id(const std::vector<sm_playlist_item_t> &items, const std::string &block_id)
{
	if (block_id.empty())
		return -1;
	for (int i = 0; i < static_cast<int>(items.size()); ++i) {
		const auto &it = items[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER && it.id == block_id)
			return i;
	}
	return -1;
}

bool sm_playlist_move_block(std::vector<sm_playlist_item_t> *playlist, const std::string &block_id, int target_or_dir,
			    bool by_block_step)
{
	if (!playlist || playlist->size() <= 1 || block_id.empty())
		return false;

	const int total = static_cast<int>(playlist->size());
	const int blk_idx = sm_playlist_find_block_index_by_id(*playlist, block_id);
	if (blk_idx < 0)
		return false;

	const sm_block_range_t br = sm_playlist_find_block_range(*playlist, blk_idx);
	const int blk_end = br.end_index;
	const int blk_len = blk_end - blk_idx;
	if (blk_len <= 0 || blk_len >= total)
		return false;

	struct seg_t {
		int start = 0;
		int end = 0;
	};
	std::vector<seg_t> segs;
	int pos = 0;
	while (pos < total) {
		if ((*playlist)[static_cast<size_t>(pos)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
			const sm_block_range_t r = sm_playlist_find_block_range(*playlist, pos);
			segs.push_back({pos, r.end_index});
			pos = r.end_index;
		} else {
			int next_hdr = pos + 1;
			while (next_hdr < total &&
			       (*playlist)[static_cast<size_t>(next_hdr)].item_type != sm_item_type_t::SM_ITEM_HEADER) {
				++next_hdr;
			}
			segs.push_back({pos, next_hdr});
			pos = next_hdr;
		}
	}

	int cur_seg = -1;
	for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
		if (segs[static_cast<size_t>(i)].start == blk_idx) {
			cur_seg = i;
			break;
		}
	}
	if (cur_seg < 0)
		return false;

	int insert_pos = -1;
	if (by_block_step) {
		const int dst_seg = cur_seg + (target_or_dir < 0 ? -1 : 1);
		if (dst_seg < 0 || dst_seg >= static_cast<int>(segs.size()))
			return false;
		insert_pos = (target_or_dir < 0) ? segs[static_cast<size_t>(dst_seg)].start
						 : (segs[static_cast<size_t>(dst_seg)].end - blk_len);
	} else {
		const int clamped = std::clamp(target_or_dir, 0, total - 1);
		if (clamped >= blk_idx && clamped < blk_end)
			return false;
		int dst_seg = -1;
		for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
			if (clamped >= segs[static_cast<size_t>(i)].start && clamped < segs[static_cast<size_t>(i)].end) {
				dst_seg = i;
				break;
			}
		}
		if (dst_seg < 0 || dst_seg == cur_seg)
			return false;
		insert_pos = (dst_seg < cur_seg) ? segs[static_cast<size_t>(dst_seg)].start
						 : (segs[static_cast<size_t>(dst_seg)].end - blk_len);
	}

	if (insert_pos < 0 || insert_pos == blk_idx)
		return false;

	std::vector<sm_playlist_item_t> slice;
	slice.reserve(static_cast<size_t>(blk_len));
	for (int i = blk_idx; i < blk_end; ++i)
		slice.push_back(std::move((*playlist)[static_cast<size_t>(i)]));
	playlist->erase(playlist->begin() + blk_idx, playlist->begin() + blk_end);
	const int clamped_insert = std::clamp(insert_pos, 0, static_cast<int>(playlist->size()));
	playlist->insert(playlist->begin() + clamped_insert, std::make_move_iterator(slice.begin()),
			 std::make_move_iterator(slice.end()));
	return true;
}

bool sm_playlist_move_items_to_block(std::vector<sm_playlist_item_t> *playlist, const std::vector<std::string> &item_ids,
				     const std::string &target_block_id)
{
	if (!playlist || playlist->empty() || item_ids.empty())
		return false;
	if (!target_block_id.empty() && sm_playlist_find_block_index_by_id(*playlist, target_block_id) < 0)
		return false;

	std::unordered_set<std::string> move_set(item_ids.begin(), item_ids.end());
	std::vector<std::string> before_ids;
	before_ids.reserve(playlist->size());
	for (const auto &it : *playlist)
		before_ids.push_back(it.id);

	std::vector<sm_playlist_item_t> moved;
	std::vector<sm_playlist_item_t> remaining;
	moved.reserve(item_ids.size());
	remaining.reserve(playlist->size());

	for (auto &it : *playlist) {
		if (it.item_type != sm_item_type_t::SM_ITEM_HEADER && move_set.find(it.id) != move_set.end())
			moved.push_back(std::move(it));
		else
			remaining.push_back(std::move(it));
	}
	if (moved.empty())
		return false;

	int insert_idx = static_cast<int>(remaining.size());
	if (target_block_id.empty()) {
		for (int i = 0; i < static_cast<int>(remaining.size()); ++i) {
			if (remaining[static_cast<size_t>(i)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
				insert_idx = i;
				break;
			}
		}
	} else {
		const int blk_idx = sm_playlist_find_block_index_by_id(remaining, target_block_id);
		if (blk_idx < 0)
			return false;
		const sm_block_range_t br = sm_playlist_find_block_range(remaining, blk_idx);
		insert_idx = br.end_index;
	}

	remaining.insert(remaining.begin() + insert_idx, std::make_move_iterator(moved.begin()),
			 std::make_move_iterator(moved.end()));

	bool changed = false;
	if (remaining.size() == before_ids.size()) {
		for (size_t i = 0; i < remaining.size(); ++i) {
			if (remaining[i].id != before_ids[i]) {
				changed = true;
				break;
			}
		}
	} else {
		changed = true;
	}
	if (!changed)
		return false;

	*playlist = std::move(remaining);
	return true;
}

int sm_playlist_find_first_playable_in_block(const std::vector<sm_playlist_item_t> &items, int header_index,
					     const std::function<bool(const std::string &)> &file_valid_fn)
{
	const int total = static_cast<int>(items.size());
	if (total <= 0)
		return -1;
	const int start = (header_index >= 0) ? (header_index + 1) : 0;
	for (int i = start; i < total; ++i) {
		const auto &it = items[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			break;
		if (!file_valid_fn || file_valid_fn(it.file_path))
			return i;
	}
	return -1;
}

int sm_playlist_find_last_playable_index(const std::vector<sm_playlist_item_t> &playlist,
					 const std::function<bool(const std::string &)> &is_file_valid)
{
	for (int i = static_cast<int>(playlist.size()) - 1; i >= 0; --i) {
		const auto &it = playlist[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		if (!is_file_valid || is_file_valid(it.file_path))
			return i;
	}
	return -1;
}

int sm_playlist_find_next_in_block(const std::vector<sm_playlist_item_t> &items, int current_index,
				   bool isolate_blocks, bool sequential_playback, bool playlist_loop,
				   const std::function<bool(const std::string &)> &file_valid_fn)
{
	if (!isolate_blocks)
		return sm_playlist_find_next_playable_index(items, current_index, sequential_playback, playlist_loop,
							    file_valid_fn);
	const int total = static_cast<int>(items.size());
	if (total <= 0 || current_index < 0 || current_index >= total)
		return -1;

	const sm_block_range_t range = sm_playlist_find_block_range(items, current_index);
	// Check if sequential is allowed for this range:
	// - Inside a header block: allowed if block.block_sequential || sequential_playback
	// - Above all headers: allowed if sequential_playback
	bool allow_seq = sequential_playback;
	if (range.header_index >= 0 && items[static_cast<size_t>(range.header_index)].block_sequential)
		allow_seq = true;
	if (!allow_seq)
		return -1;

	for (int i = current_index + 1; i < range.end_index; ++i) {
		const auto &it = items[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			break;
		if (!file_valid_fn || file_valid_fn(it.file_path))
			return i;
	}
	return -1;
}

bool sm_playlist_contains_file_in_range(const std::vector<sm_playlist_item_t> &items, const std::string &file_path,
					int start_index, int end_index)
{
	const std::string needle = sm_playlist_normalize_path_key(file_path);
	if (needle.empty() || items.empty())
		return false;
	const int total = static_cast<int>(items.size());
	const int lo = std::clamp(start_index, 0, total);
	const int hi = std::clamp(end_index, lo, total);
	for (int i = lo; i < hi; ++i) {
		const auto &it = items[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		if (sm_playlist_normalize_path_key(it.file_path) == needle)
			return true;
	}
	return false;
}

sm_occurrence_info_t sm_playlist_get_occurrence_info(const std::vector<sm_playlist_item_t> &items, size_t item_index,
						     bool scope_to_block)
{
	sm_occurrence_info_t info;
	if (item_index >= items.size())
		return info;
	const auto &target = items[item_index];
	if (target.item_type == sm_item_type_t::SM_ITEM_HEADER || target.file_path.empty())
		return info;
	const std::string needle = sm_playlist_normalize_path_key(target.file_path);
	if (needle.empty())
		return info;

	int lo = 0;
	int hi = static_cast<int>(items.size());
	if (scope_to_block) {
		const sm_block_range_t r = sm_playlist_find_block_range(items, static_cast<int>(item_index));
		lo = r.start_index;
		hi = r.end_index;
	}
	for (int i = lo; i < hi; ++i) {
		const auto &it = items[static_cast<size_t>(i)];
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		if (sm_playlist_normalize_path_key(it.file_path) == needle) {
			++info.total_occurrences;
			if (static_cast<size_t>(i) == item_index)
				info.occurrence_index = info.total_occurrences;
		}
	}
	return info;
}

std::vector<sm_unique_media_entry_t> sm_playlist_collect_unique_media(const std::vector<sm_playlist_item_t> &items)
{
	std::vector<sm_unique_media_entry_t> out;
	std::vector<std::string> seen_keys;
	for (const auto &it : items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER || it.file_path.empty())
			continue;
		const std::string key = sm_playlist_normalize_path_key(it.file_path);
		if (key.empty())
			continue;
		bool found = false;
		for (size_t k = 0; k < seen_keys.size(); ++k) {
			if (seen_keys[k] == key) {
				++out[k].occurrence_count;
				found = true;
				break;
			}
		}
		if (!found) {
			seen_keys.push_back(key);
			sm_unique_media_entry_t entry;
			entry.file_path = it.file_path;
			entry.title = it.title.empty() ? sm_path_to_utf8(sm_path_from_utf8(it.file_path).stem())
						       : it.title;
			entry.item_type = it.item_type;
			entry.occurrence_count = 1;
			out.push_back(std::move(entry));
		}
	}
	return out;
}

void sm_source_apply_role_preset(sm_source_settings_t *settings, sm_source_role_t role)
{
	if (!settings)
		return;
	settings->source_role = role;
	if (role == sm_source_role_t::SM_ROLE_INDIVIDUAL) {
		settings->sequential_playback = false;
		settings->playlist_loop = false;
		settings->isolate_blocks = true;
		settings->scene_leave_action = sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP;
		settings->duplicate_policy = sm_duplicate_policy_t::SM_DUP_ASK;
	} else if (role == sm_source_role_t::SM_ROLE_SEQUENCES) {
		settings->sequential_playback = true;
		settings->playlist_loop = false;
		settings->isolate_blocks = true;
		settings->scene_leave_action = sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP;
		settings->duplicate_policy = sm_duplicate_policy_t::SM_DUP_ASK;
	}
}

sm_block_template_t sm_block_extract_template(const std::vector<sm_playlist_item_t> &items, size_t header_index,
					      const std::string &template_name)
{
	sm_block_template_t tpl;
	tpl.id = sm_generate_uuid();
	if (header_index >= items.size() || items[header_index].item_type != sm_item_type_t::SM_ITEM_HEADER)
		return tpl;

	const auto &hdr = items[header_index];
	tpl.name = template_name.empty() ? hdr.title : template_name;
	tpl.color_tag = hdr.color_tag;
	tpl.block_end_action = hdr.block_end_action;
	tpl.block_end_screen = hdr.block_end_screen;
	tpl.block_end_target_scene = hdr.block_end_target_scene;
	tpl.block_sequential = hdr.block_sequential;

	for (size_t i = header_index + 1; i < items.size(); ++i) {
		if (items[i].item_type == sm_item_type_t::SM_ITEM_HEADER)
			break;
		sm_playlist_item_t copy = items[i];
		copy.id.clear();
		copy.played = false;
		tpl.items.push_back(std::move(copy));
	}
	return tpl;
}

std::vector<sm_playlist_item_t> sm_block_instantiate_from_template(const sm_block_template_t &tpl,
								   const std::string &override_title)
{
	std::vector<sm_playlist_item_t> out;
	sm_playlist_item_t hdr = sm_playlist_make_header_item(override_title.empty() ? tpl.name : override_title,
							      tpl.color_tag);
	hdr.block_end_action = tpl.block_end_action;
	hdr.block_end_screen = tpl.block_end_screen;
	hdr.block_end_target_scene = tpl.block_end_target_scene;
	hdr.block_sequential = tpl.block_sequential;
	out.push_back(std::move(hdr));

	for (const auto &src_item : tpl.items) {
		if (src_item.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		sm_playlist_item_t inst = src_item;
		inst.id = sm_generate_uuid();
		inst.played = false;
		out.push_back(std::move(inst));
	}
	return out;
}

sm_preflight_summary_t sm_playlist_compute_preflight_summary(
	const std::vector<sm_playlist_item_t> &items, const std::string &active_item_id, int64_t active_remaining_ms,
	const std::function<bool(const std::string &file_path)> &is_missing_fn,
	const std::function<int64_t(const std::string &file_path)> &duration_lookup)
{
	sm_preflight_summary_t out;
	for (const auto &it : items) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			continue;
		++out.total_playable;
		if (!it.played)
			++out.unplayed_count;
		if (it.stop_stream_on_end)
			++out.stop_stream_count;
		if (sm_template_data_total_entries(it.overlay_template_data) > 0)
			++out.gc_configured_count;
		const bool missing = (is_missing_fn && !it.file_path.empty() && is_missing_fn(it.file_path));
		if (missing)
			++out.offline_count;

		if (!active_item_id.empty() && it.id == active_item_id) {
			if (active_remaining_ms > 0)
				out.remaining_duration_ms += active_remaining_ms;
		} else if (!it.played && !missing) {
			const int64_t raw_dur = duration_lookup ? duration_lookup(it.file_path) : 0;
			const int64_t eff = sm_compute_item_effective_duration_ms(
				raw_dur, it.trim_in_ms, it.trim_out_ms, it.speed_percent, it.item_type,
				it.still_duration_ms);
			if (eff > 0)
				out.remaining_duration_ms += eff;
		}
	}
	return out;
}

std::atomic<bool> g_audio_forward_browser_fast{false};

sm_global_config_t sm_global_config_get()
{
	std::lock_guard<std::mutex> lock(g_config_mutex);
	return g_global_config;
}

void sm_global_config_set(const sm_global_config_t &config)
{
	std::lock_guard<std::mutex> lock(g_config_mutex);
	g_global_config = config;
	g_audio_forward_browser_fast.store(config.audio_forward_browser, std::memory_order_relaxed);
}

bool sm_global_audio_forward_browser_fast()
{
	return g_audio_forward_browser_fast.load(std::memory_order_relaxed);
}

namespace {

bool extract_json_array_for_key(const std::string &json, const std::string &key, std::string *out_arr)
{
	const std::string token = "\"" + key + "\"";
	const size_t key_pos = json.find(token);
	if (key_pos == std::string::npos)
		return false;
	size_t pos = json.find(':', key_pos + token.size());
	if (pos == std::string::npos)
		return false;
	++pos;
	skip_ws(json, pos);
	if (pos >= json.size() || json[pos] != '[')
		return false;
	const size_t start = pos;
	if (!skip_json_value(json, pos))
		return false;
	if (out_arr)
		*out_arr = json.substr(start, pos - start);
	return true;
}

std::vector<sm_dock_tab_t> parse_dock_tabs_json(const std::string &arr_json)
{
	std::vector<sm_dock_tab_t> out;
	size_t pos = 0;
	skip_ws(arr_json, pos);
	if (pos >= arr_json.size() || arr_json[pos] != '[')
		return out;
	++pos;
	while (pos < arr_json.size()) {
		skip_ws(arr_json, pos);
		if (pos >= arr_json.size() || arr_json[pos] == ']')
			break;
		if (arr_json[pos] == ',') {
			++pos;
			continue;
		}
		if (arr_json[pos] != '{')
			break;
		const size_t obj_start = pos;
		if (!skip_json_value(arr_json, pos))
			break;
		const std::string obj = arr_json.substr(obj_start, pos - obj_start);
		sm_dock_tab_t tab;
		tab.id = parse_json_string(obj, "id", "");
		tab.title = parse_json_string(obj, "title", "");
		tab.scene_name = parse_json_string(obj, "scene_name", "");
		tab.source_uuid = parse_json_string(obj, "source_uuid", "");
		tab.block_id = parse_json_string(obj, "block_id", "");
		tab.color_tag = sm_item_color_from_int(parse_json_int(obj, "color_tag", 0));
		if (tab.id.empty())
			tab.id = sm_generate_uuid();
		if (!tab.source_uuid.empty() || !tab.scene_name.empty())
			out.push_back(std::move(tab));
	}
	return out;
}

std::vector<sm_block_template_t> parse_block_templates_json(const std::string &arr_json)
{
	std::vector<sm_block_template_t> out;
	size_t pos = 0;
	skip_ws(arr_json, pos);
	if (pos >= arr_json.size() || arr_json[pos] != '[')
		return out;
	++pos;
	while (pos < arr_json.size()) {
		skip_ws(arr_json, pos);
		if (pos >= arr_json.size() || arr_json[pos] == ']')
			break;
		if (arr_json[pos] == ',') {
			++pos;
			continue;
		}
		if (arr_json[pos] != '{')
			break;
		const size_t obj_start = pos;
		if (!skip_json_value(arr_json, pos))
			break;
		const std::string obj = arr_json.substr(obj_start, pos - obj_start);

		sm_block_template_t tpl;
		// Parse top-level template fields (items array is at the end, so keys before "items" match safely)
		const size_t items_pos = obj.find("\"items\"");
		const std::string header_part = (items_pos != std::string::npos) ? obj.substr(0, items_pos) : obj;
		tpl.id = parse_json_string(header_part, "id", "");
		tpl.name = parse_json_string(header_part, "name", "");
		tpl.color_tag = sm_item_color_from_int(parse_json_int(header_part, "color_tag", 1));
		tpl.block_end_action = sm_block_end_action_from_int(parse_json_int(header_part, "block_end_action", 0));
		tpl.block_end_screen = sm_end_behavior_from_int(parse_json_int(header_part, "block_end_screen", 0));
		tpl.block_end_target_scene = parse_json_string(header_part, "block_end_target_scene", "");
		tpl.block_sequential = parse_json_bool(header_part, "block_sequential", true);

		std::string items_arr;
		if (extract_json_array_for_key(obj, "items", &items_arr))
			sm_playlist_deserialize_json(items_arr, &tpl.items);

		if (tpl.id.empty())
			tpl.id = sm_generate_uuid();
		if (!tpl.name.empty())
			out.push_back(std::move(tpl));
	}
	return out;
}

} // namespace

std::string sm_global_config_serialize_json(const sm_global_config_t &config)
{
	const auto &a = config.dock_appearance;
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "{\n"
	    << "  \"drop_mode\": " << static_cast<int>(config.drop_mode) << ",\n"
	    << "  \"preview_drop_action\": " << static_cast<int>(config.preview_drop_action) << ",\n"
	    << "  \"prefer_stream_media\": " << (config.prefer_stream_media ? "true" : "false") << ",\n"
	    << "  \"safety_strict_mode\": " << (config.safety_strict_mode ? "true" : "false") << ",\n"
	    << "  \"confirm_destructive_actions\": " << (config.confirm_destructive_actions ? "true" : "false") << ",\n"
	    << "  \"stop_on_scene_leave\": " << (config.stop_on_scene_leave ? "true" : "false") << ",\n"
	    << "  \"preload_next_video\": " << (config.preload_next_video ? "true" : "false") << ",\n"
	    << "  \"dock_keyboard_shortcuts\": " << (config.dock_keyboard_shortcuts ? "true" : "false") << ",\n"
	    << "  \"hotkey_play_to_program\": " << (config.hotkey_play_to_program ? "true" : "false") << ",\n"
	    << "  \"countdown_warn_sec\": " << sm_clamp_countdown_sec(config.countdown_warn_sec) << ",\n"
	    << "  \"countdown_critical_sec\": " << sm_clamp_countdown_sec(config.countdown_critical_sec) << ",\n"
	    << "  \"audio_anti_pop_enabled\": " << (config.audio_anti_pop_enabled ? "true" : "false") << ",\n"
	    << "  \"audio_anti_pop_ms\": " << sm_clamp_anti_pop_ms(config.audio_anti_pop_ms) << ",\n"
	    << "  \"audio_forward_browser\": " << (config.audio_forward_browser ? "true" : "false") << ",\n"
	    << "  \"audio_normalize_enabled\": " << (config.audio_normalize_enabled ? "true" : "false") << ",\n"
	    << "  \"audio_target_lufs\": " << std::fixed << std::setprecision(1)
	    << sm_clamp_target_lufs(config.audio_target_lufs) << ",\n"
	    << "  \"audio_max_gain_db\": " << std::fixed << std::setprecision(1)
	    << sm_clamp_max_gain_db(config.audio_max_gain_db) << ",\n"
	    << "  \"audio_fade_out_ms\": " << sm_clamp_fade_out_ms(config.audio_fade_out_ms) << ",\n"
	    << "  \"cue_preview_volume\": " << static_cast<int>(sm_clamp_volume_percent(config.cue_preview_volume))
	    << ",\n"
	    << "  \"dock_density\": " << static_cast<int>(a.density) << ",\n"
	    << "  \"dock_show_player_card\": " << (a.show_player_card ? "true" : "false") << ",\n"
	    << "  \"dock_show_send_program_btn\": " << (a.show_send_program_btn ? "true" : "false") << ",\n"
	    << "  \"dock_show_volume_row\": " << (a.show_volume_row ? "true" : "false") << ",\n"
	    << "  \"dock_show_overlay_row\": " << (a.show_overlay_row ? "true" : "false") << ",\n"
	    << "  \"dock_show_vu_meter\": " << (a.show_vu_meter ? "true" : "false") << ",\n"
	    << "  \"dock_show_countdown\": " << (a.show_countdown ? "true" : "false") << ",\n"
	    << "  \"dock_show_list_modes\": " << (a.show_list_modes ? "true" : "false") << ",\n"
	    << "  \"dock_show_search_bar\": " << (a.show_search_bar ? "true" : "false") << ",\n"
	    << "  \"dock_show_import_export\": " << (a.show_import_export ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_index\": " << (a.show_row_index ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_pgm_btn\": " << (a.show_row_pgm_btn ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_metadata\": " << (a.show_row_metadata ? "true" : "false") << ",\n"
	    << "  \"dock_show_cue_preview\": " << (a.show_cue_preview ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_duration\": " << (a.show_row_duration ? "true" : "false") << ",\n"
	    << "  \"dock_show_rundown_footer\": " << (a.show_rundown_footer ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_thumbnails\": " << (a.show_row_thumbnails ? "true" : "false") << ",\n"
	    << "  \"dock_show_played_state\": " << (a.show_played_state ? "true" : "false") << ",\n"
	    << "  \"dock_show_color_tags\": " << (a.show_color_tags ? "true" : "false") << ",\n"
	    << "  \"dock_show_row_actions_on_hover\": " << (a.show_row_actions_on_hover ? "true" : "false") << ",\n"
	    << "  \"dock_show_next_indicator\": " << (a.show_next_indicator ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_thumbnail\": " << (a.expand_show_thumbnail ? "true" : "false") << ",\n"
	    << "  \"dock_expand_full_title\": " << (a.expand_full_title ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_tech_info\": " << (a.expand_show_tech_info ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_timing_audio\": " << (a.expand_show_timing_audio ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_automations\": " << (a.expand_show_automations ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_note\": " << (a.expand_show_note ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_filename\": " << (a.expand_show_filename ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_queue_status\": " << (a.expand_show_queue_status ? "true" : "false") << ",\n"
	    << "  \"dock_expand_hide_compact_meta\": " << (a.expand_hide_compact_meta ? "true" : "false") << ",\n"
	    << "  \"dock_expand_show_overlay_controls\": " << (a.expand_show_overlay_controls ? "true" : "false") << ",\n"
	    << "  \"dock_scene_name\": \"" << json_escape(config.dock_scene_name) << "\",\n"
	    << "  \"dock_source_uuid\": \"" << json_escape(config.dock_source_uuid) << "\",\n"
	    << "  \"dock_mode\": " << static_cast<int>(config.dock_mode) << ",\n"
	    << "  \"dock_tabs_include_auto\": " << (config.dock_tabs_include_auto ? "true" : "false") << ",\n"
	    << "  \"dock_active_tab_id\": \"" << json_escape(config.dock_active_tab_id) << "\",\n"
	    << "  \"overlay_auto_link_on_create\": " << (config.overlay_auto_link_on_create ? "true" : "false") << ",\n"
	    << "  \"stop_stream_default_scope\": " << static_cast<int>(config.stop_stream_default_target.scope) << ",\n"
	    << "  \"dock_tabs\": [";
	for (size_t i = 0; i < config.dock_tabs.size(); ++i) {
		const auto &t = config.dock_tabs[i];
		if (i > 0)
			oss << ",";
		oss << "{\"id\":\"" << json_escape(t.id) << "\","
		    << "\"title\":\"" << json_escape(t.title) << "\","
		    << "\"scene_name\":\"" << json_escape(t.scene_name) << "\","
		    << "\"source_uuid\":\"" << json_escape(t.source_uuid) << "\","
		    << "\"block_id\":\"" << json_escape(t.block_id) << "\","
		    << "\"color_tag\":" << static_cast<int>(t.color_tag) << "}";
	}
	oss << "],\n  \"block_templates\": [";
	for (size_t i = 0; i < config.block_templates.size(); ++i) {
		const auto &tpl = config.block_templates[i];
		if (i > 0)
			oss << ",";
		oss << "{\"id\":\"" << json_escape(tpl.id) << "\","
		    << "\"name\":\"" << json_escape(tpl.name) << "\","
		    << "\"color_tag\":" << static_cast<int>(tpl.color_tag) << ","
		    << "\"block_end_action\":" << static_cast<int>(tpl.block_end_action) << ","
		    << "\"block_end_screen\":" << static_cast<int>(tpl.block_end_screen) << ","
		    << "\"block_end_target_scene\":\"" << json_escape(tpl.block_end_target_scene) << "\","
		    << "\"block_sequential\":" << (tpl.block_sequential ? "true" : "false") << ","
		    << "\"items\":" << sm_playlist_serialize_json(tpl.items) << "}";
	}
	oss << "],\n  \"overlay_templates\": " << sm_template_defs_to_json_array(config.overlay_templates) << ",\n"
	    << "  \"overlay_dock_order\": ";
	write_string_array_json(oss, config.overlay_dock_order);
	oss << ",\n  \"overlay_dock_pinned\": ";
	write_string_array_json(oss, config.overlay_dock_pinned);
	oss << ",\n  \"overlay_dock_collapsed\": ";
	write_string_array_json(oss, config.overlay_dock_collapsed);
	oss << ",\n  \"stop_stream_default_targets\": ";
	write_string_array_json(oss, config.stop_stream_default_target.targets);
	oss << "\n}\n";
	return oss.str();
}

bool sm_global_config_deserialize_json(const std::string &json, sm_global_config_t *out_config)
{
	if (!out_config || json.find('{') == std::string::npos)
		return false;

	// Restrict top-level scalar lookups to the prefix before nested arrays ("dock_tabs" / "block_templates" / "overlay_templates")
	size_t nested_pos = json.find("\"dock_tabs\"");
	const size_t tpl_pos = json.find("\"block_templates\"");
	if (tpl_pos != std::string::npos && (nested_pos == std::string::npos || tpl_pos < nested_pos))
		nested_pos = tpl_pos;
	const size_t ov_tpl_pos = json.find("\"overlay_templates\"");
	if (ov_tpl_pos != std::string::npos && (nested_pos == std::string::npos || ov_tpl_pos < nested_pos))
		nested_pos = ov_tpl_pos;
	const std::string top = (nested_pos != std::string::npos) ? json.substr(0, nested_pos) : json;

	sm_global_config_t parsed;
	parsed.drop_mode = sm_drop_mode_from_int(parse_json_int(top, "drop_mode", 0));
	parsed.preview_drop_action =
		sm_preview_drop_action_from_int(parse_json_int(top, "preview_drop_action", 1));
	parsed.prefer_stream_media = parse_json_bool(top, "prefer_stream_media", true);
	parsed.safety_strict_mode = parse_json_bool(top, "safety_strict_mode", true);
	parsed.confirm_destructive_actions = parse_json_bool(top, "confirm_destructive_actions", true);
	parsed.stop_on_scene_leave = parse_json_bool(top, "stop_on_scene_leave", true);
	parsed.preload_next_video = parse_json_bool(top, "preload_next_video", true);
	parsed.dock_keyboard_shortcuts = parse_json_bool(top, "dock_keyboard_shortcuts", true);
	parsed.hotkey_play_to_program = parse_json_bool(top, "hotkey_play_to_program", false);
	parsed.countdown_warn_sec = sm_clamp_countdown_sec(parse_json_int(top, "countdown_warn_sec", 15));
	parsed.countdown_critical_sec = sm_clamp_countdown_sec(parse_json_int(top, "countdown_critical_sec", 5));
	parsed.audio_anti_pop_enabled = parse_json_bool(top, "audio_anti_pop_enabled", true);
	parsed.audio_anti_pop_ms = sm_clamp_anti_pop_ms(parse_json_int(top, "audio_anti_pop_ms", 120));
	parsed.audio_forward_browser = parse_json_bool(top, "audio_forward_browser", true);
	parsed.audio_normalize_enabled = parse_json_bool(top, "audio_normalize_enabled", false);
	parsed.audio_target_lufs = sm_clamp_target_lufs(parse_json_double(top, "audio_target_lufs", -16.0));
	parsed.audio_max_gain_db = sm_clamp_max_gain_db(parse_json_double(top, "audio_max_gain_db", 12.0));
	parsed.audio_fade_out_ms = sm_clamp_fade_out_ms(parse_json_int(top, "audio_fade_out_ms", 250));
	parsed.cue_preview_volume =
		static_cast<int>(sm_clamp_volume_percent(parse_json_int(top, "cue_preview_volume", 100)));

	parsed.dock_appearance.density = sm_dock_density_from_int(parse_json_int(top, "dock_density", 0));
	parsed.dock_appearance.show_player_card = parse_json_bool(top, "dock_show_player_card", true);
	parsed.dock_appearance.show_send_program_btn = parse_json_bool(top, "dock_show_send_program_btn", true);
	parsed.dock_appearance.show_volume_row = parse_json_bool(top, "dock_show_volume_row", true);
	parsed.dock_appearance.show_overlay_row = parse_json_bool(top, "dock_show_overlay_row", true);
	parsed.dock_appearance.show_vu_meter = parse_json_bool(top, "dock_show_vu_meter", true);
	parsed.dock_appearance.show_countdown = parse_json_bool(top, "dock_show_countdown", true);
	parsed.dock_appearance.show_list_modes = parse_json_bool(top, "dock_show_list_modes", true);
	parsed.dock_appearance.show_search_bar = parse_json_bool(top, "dock_show_search_bar", true);
	parsed.dock_appearance.show_import_export = parse_json_bool(top, "dock_show_import_export", true);
	parsed.dock_appearance.show_row_index = parse_json_bool(top, "dock_show_row_index", true);
	parsed.dock_appearance.show_row_pgm_btn = parse_json_bool(top, "dock_show_row_pgm_btn", true);
	parsed.dock_appearance.show_row_metadata = parse_json_bool(top, "dock_show_row_metadata", true);
	parsed.dock_appearance.show_cue_preview = parse_json_bool(top, "dock_show_cue_preview", true);
	parsed.dock_appearance.show_row_duration = parse_json_bool(top, "dock_show_row_duration", true);
	parsed.dock_appearance.show_rundown_footer = parse_json_bool(top, "dock_show_rundown_footer", true);
	parsed.dock_appearance.show_row_thumbnails = parse_json_bool(top, "dock_show_row_thumbnails", true);
	parsed.dock_appearance.show_played_state = parse_json_bool(top, "dock_show_played_state", true);
	parsed.dock_appearance.show_color_tags = parse_json_bool(top, "dock_show_color_tags", true);
	parsed.dock_appearance.show_row_actions_on_hover = parse_json_bool(top, "dock_show_row_actions_on_hover", true);
	parsed.dock_appearance.show_next_indicator = parse_json_bool(top, "dock_show_next_indicator", true);
	parsed.dock_appearance.expand_show_thumbnail = parse_json_bool(top, "dock_expand_show_thumbnail", true);
	parsed.dock_appearance.expand_full_title = parse_json_bool(top, "dock_expand_full_title", true);
	parsed.dock_appearance.expand_show_tech_info = parse_json_bool(top, "dock_expand_show_tech_info", false);
	parsed.dock_appearance.expand_show_timing_audio = parse_json_bool(top, "dock_expand_show_timing_audio", true);
	parsed.dock_appearance.expand_show_automations = parse_json_bool(top, "dock_expand_show_automations", true);
	parsed.dock_appearance.expand_show_note = parse_json_bool(top, "dock_expand_show_note", true);
	parsed.dock_appearance.expand_show_filename = parse_json_bool(top, "dock_expand_show_filename", true);
	parsed.dock_appearance.expand_show_queue_status = parse_json_bool(top, "dock_expand_show_queue_status", true);
	parsed.dock_appearance.expand_hide_compact_meta = parse_json_bool(top, "dock_expand_hide_compact_meta", true);
	parsed.dock_appearance.expand_show_overlay_controls =
		parse_json_bool(top, "dock_expand_show_overlay_controls", true);

	parsed.dock_scene_name = parse_json_string(top, "dock_scene_name", "");
	parsed.dock_source_uuid = parse_json_string(top, "dock_source_uuid", "");

	if (top.find("\"dock_mode\"") != std::string::npos) {
		parsed.dock_mode = sm_dock_mode_from_int(parse_json_int(top, "dock_mode", 0));
	} else {
		// Safe legacy migration: fixed if user previously pinned a scene, otherwise auto
		parsed.dock_mode = parsed.dock_scene_name.empty() ? sm_dock_mode_t::SM_DOCK_MODE_AUTO
								  : sm_dock_mode_t::SM_DOCK_MODE_FIXED;
	}
	parsed.dock_tabs_include_auto = parse_json_bool(top, "dock_tabs_include_auto", true);
	parsed.dock_active_tab_id = parse_json_string(top, "dock_active_tab_id", "");

	std::string tabs_arr;
	if (extract_json_array_for_key(json, "dock_tabs", &tabs_arr))
		parsed.dock_tabs = parse_dock_tabs_json(tabs_arr);

	std::string tpl_arr;
	if (extract_json_array_for_key(json, "block_templates", &tpl_arr))
		parsed.block_templates = parse_block_templates_json(tpl_arr);

	std::string ov_tpl_arr;
	if (extract_json_array_for_key(json, "overlay_templates", &ov_tpl_arr))
		sm_template_defs_from_json_array(ov_tpl_arr, &parsed.overlay_templates);

	parsed.overlay_auto_link_on_create = parse_json_bool(top, "overlay_auto_link_on_create", false);

	std::string ov_order_arr;
	if (extract_json_array_for_key(json, "overlay_dock_order", &ov_order_arr))
		parsed.overlay_dock_order = parse_string_array_json(ov_order_arr);

	std::string ov_pinned_arr;
	if (extract_json_array_for_key(json, "overlay_dock_pinned", &ov_pinned_arr))
		parsed.overlay_dock_pinned = parse_string_array_json(ov_pinned_arr);

	std::string ov_collapsed_arr;
	if (extract_json_array_for_key(json, "overlay_dock_collapsed", &ov_collapsed_arr))
		parsed.overlay_dock_collapsed = parse_string_array_json(ov_collapsed_arr);

	parsed.stop_stream_default_target.scope =
		sm_stop_stream_scope_from_int(parse_json_int(top, "stop_stream_default_scope", 1));
	if (parsed.stop_stream_default_target.scope == sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL)
		parsed.stop_stream_default_target.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
	std::string stop_targets_arr;
	if (extract_json_array_for_key(json, "stop_stream_default_targets", &stop_targets_arr))
		parsed.stop_stream_default_target.targets = parse_string_array_json(stop_targets_arr);

	*out_config = parsed;
	return true;
}

bool sm_global_config_load_from_file(const std::string &path)
{
	std::ifstream file(sm_path_from_utf8(path));
	if (!file.is_open())
		return false;
	std::ostringstream ss;
	ss << file.rdbuf();
	sm_global_config_t parsed;
	if (!sm_global_config_deserialize_json(ss.str(), &parsed))
		return false;
	sm_global_config_set(parsed);
	return true;
}

bool sm_global_config_save_to_file(const std::string &path)
{
	if (path.empty())
		return false;
	const sm_global_config_t cfg = sm_global_config_get();
	static std::mutex save_mutex;
	std::lock_guard<std::mutex> lock(save_mutex);
	return write_text_file_atomic(sm_path_from_utf8(path), sm_global_config_serialize_json(cfg));
}

bool sm_dock_tabs_reorder(std::vector<sm_dock_tab_t> *tabs, const std::string &dragged_id, const std::string &target_id,
			  bool insert_after)
{
	if (!tabs || dragged_id.empty() || target_id.empty() || dragged_id == target_id)
		return false;
	auto drag_it = std::find_if(tabs->begin(), tabs->end(),
				    [&](const sm_dock_tab_t &t) { return t.id == dragged_id; });
	auto targ_it = std::find_if(tabs->begin(), tabs->end(),
				    [&](const sm_dock_tab_t &t) { return t.id == target_id; });
	if (drag_it == tabs->end() || targ_it == tabs->end())
		return false;
	const size_t drag_idx = static_cast<size_t>(std::distance(tabs->begin(), drag_it));
	sm_dock_tab_t moved = *drag_it;
	tabs->erase(drag_it);
	targ_it = std::find_if(tabs->begin(), tabs->end(),
			       [&](const sm_dock_tab_t &t) { return t.id == target_id; });
	if (targ_it == tabs->end()) {
		tabs->push_back(std::move(moved));
		return false;
	}
	if (insert_after)
		++targ_it;
	const size_t dest_idx = static_cast<size_t>(std::distance(tabs->begin(), targ_it));
	tabs->insert(targ_it, std::move(moved));
	return dest_idx != drag_idx;
}

bool sm_overlay_dock_contains_uuid(const std::vector<std::string> &list, const std::string &uuid)
{
	if (uuid.empty())
		return false;
	return std::find(list.begin(), list.end(), uuid) != list.end();
}

bool sm_overlay_dock_toggle_uuid(std::vector<std::string> *list, const std::string &uuid)
{
	if (!list || uuid.empty())
		return false;
	auto it = std::find(list->begin(), list->end(), uuid);
	if (it != list->end()) {
		list->erase(it);
		return false;
	}
	list->push_back(uuid);
	return true;
}

std::vector<size_t> sm_overlay_dock_sort_indices(const std::vector<std::string> &uuids,
						 const std::vector<std::string> &order,
						 const std::vector<std::string> &pinned)
{
	std::vector<size_t> indices(uuids.size());
	for (size_t i = 0; i < uuids.size(); ++i)
		indices[i] = i;

	auto rank_in_order = [&](const std::string &u) -> size_t {
		auto it = std::find(order.begin(), order.end(), u);
		return (it != order.end()) ? static_cast<size_t>(std::distance(order.begin(), it)) : order.size();
	};

	std::stable_sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
		const bool pin_a = sm_overlay_dock_contains_uuid(pinned, uuids[a]);
		const bool pin_b = sm_overlay_dock_contains_uuid(pinned, uuids[b]);
		if (pin_a != pin_b)
			return pin_a;
		const size_t ra = rank_in_order(uuids[a]);
		const size_t rb = rank_in_order(uuids[b]);
		if (ra != rb)
			return ra < rb;
		return a < b;
	});
	return indices;
}

bool sm_overlay_dock_move_order(std::vector<std::string> *order, const std::vector<std::string> &visible_ordered_uuids,
				const std::vector<std::string> &pinned, const std::string &uuid, int delta)
{
	if (!order || uuid.empty() || delta == 0 || visible_ordered_uuids.size() < 2)
		return false;
	const bool is_pinned = sm_overlay_dock_contains_uuid(pinned, uuid);
	std::vector<std::string> group;
	group.reserve(visible_ordered_uuids.size());
	for (const std::string &u : visible_ordered_uuids) {
		if (!u.empty() && sm_overlay_dock_contains_uuid(pinned, u) == is_pinned)
			group.push_back(u);
	}
	auto it = std::find(group.begin(), group.end(), uuid);
	if (it == group.end())
		return false;
	const size_t cur = static_cast<size_t>(std::distance(group.begin(), it));
	if (delta < 0) {
		if (cur == 0)
			return false;
		std::swap(group[cur], group[cur - 1]);
	} else {
		if (cur + 1 >= group.size())
			return false;
		std::swap(group[cur], group[cur + 1]);
	}

	std::vector<std::string> merged;
	merged.reserve(visible_ordered_uuids.size() + order->size());
	size_t group_cursor = 0;
	for (const std::string &u : visible_ordered_uuids) {
		if (u.empty())
			continue;
		if (sm_overlay_dock_contains_uuid(pinned, u) == is_pinned) {
			if (group_cursor < group.size())
				merged.push_back(group[group_cursor++]);
		} else {
			merged.push_back(u);
		}
	}
	for (const std::string &u : *order) {
		if (!u.empty() && std::find(merged.begin(), merged.end(), u) == merged.end())
			merged.push_back(u);
	}
	*order = std::move(merged);
	return true;
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

void sm_settings_apply_defaults(obs_data_t *settings)
{
	if (!settings)
		return;

	const sm_global_config_t global_cfg = sm_global_config_get();

	// Reprodução de vídeo
	obs_data_set_default_string(settings, "video_file", "");
	obs_data_set_default_bool(settings, "video_autoplay", false);
	obs_data_set_default_bool(settings, "video_loop", false);
	obs_data_set_default_double(settings, "video_volume", 100.0);
	obs_data_set_default_int(settings, "video_scale_mode", static_cast<int>(sm_scale_mode_t::SM_SCALE_FIT));
	obs_data_set_default_int(settings, "video_end_behavior",
				 static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
	obs_data_set_default_bool(settings, "video_restart_on_activate", false);
	obs_data_set_default_int(settings, "video_trim_in_ms", 0);
	obs_data_set_default_int(settings, "video_trim_out_ms", 0);
	obs_data_set_default_int(settings, "video_crossfade_ms", 0);
	obs_data_set_default_int(settings, "video_audio_monitoring",
				 static_cast<int>(sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF));
	obs_data_set_default_double(settings, "video_audio_gain_db", 0.0);
	obs_data_set_default_int(settings, "video_audio_norm_mode",
				 static_cast<int>(sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT));
	obs_data_set_default_int(settings, "video_audio_fade_out_ms", -1);

	// Browser Layer
	obs_data_set_default_bool(settings, "browser_enabled", true);
	obs_data_set_default_int(settings, "browser_overlay_mode",
				 static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
	obs_data_set_default_string(settings, "browser_template_id", "");
	obs_data_set_default_string(settings, "browser_template_data_json", "");
	obs_data_set_default_bool(settings, "browser_is_local_file", false);
	obs_data_set_default_string(settings, "browser_url", "");
	obs_data_set_default_string(settings, "browser_local_file", "");
	obs_data_set_default_bool(settings, "browser_auto_resolution", true);
	obs_data_set_default_int(settings, "browser_width", SM_DEFAULT_CANVAS_WIDTH);
	obs_data_set_default_int(settings, "browser_height", SM_DEFAULT_CANVAS_HEIGHT);
	obs_data_set_default_bool(settings, "browser_transparent", true);
	obs_data_set_default_int(settings, "browser_fps", 30);
	obs_data_set_default_bool(settings, "browser_visible", true);
	obs_data_set_default_bool(settings, "browser_audio_enabled", false);

	// Automação
	obs_data_set_default_bool(settings, "auto_stop_stream_on_end", false);
	obs_data_set_default_int(settings, "drop_mode", static_cast<int>(global_cfg.drop_mode));
	obs_data_set_default_bool(settings, "prefer_stream_media", global_cfg.prefer_stream_media);
	obs_data_set_default_bool(settings, "safety_strict_mode", global_cfg.safety_strict_mode);

	// Lista de vídeos por cena/fonte (desativados por padrão: sequência e loop da lista)
	obs_data_set_default_string(settings, "playlist_json", "[]");
	obs_data_set_default_string(settings, "active_item_id", "");
	obs_data_set_default_bool(settings, "sequential_playback", false);
	obs_data_set_default_bool(settings, "playlist_loop", false);

	// Watch Folder por fonte (auto_remove_missing sempre desativado por segurança)
	obs_data_set_default_bool(settings, "watch_folder_enabled", false);
	obs_data_set_default_string(settings, "watch_folder_path", "");
	obs_data_set_default_bool(settings, "watch_folder_include_images", true);
	obs_data_set_default_bool(settings, "watch_folder_auto_remove_missing", false);

	// v1.4.0 Perfil e padrões por fonte
	obs_data_set_default_int(settings, "source_role", static_cast<int>(sm_source_role_t::SM_ROLE_CUSTOM));
	obs_data_set_default_bool(settings, "isolate_blocks", true);
	obs_data_set_default_int(settings, "scene_leave_action",
				 static_cast<int>(sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL));
	obs_data_set_default_int(settings, "duplicate_policy", static_cast<int>(sm_duplicate_policy_t::SM_DUP_ASK));
	obs_data_set_default_int(settings, "default_item_scale", static_cast<int>(sm_scale_mode_t::SM_SCALE_FIT));
	obs_data_set_default_int(settings, "default_item_end_behavior",
				 static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
	obs_data_set_default_int(settings, "default_item_crossfade_ms", 0);
	obs_data_set_default_int(settings, "default_item_transition",
				 static_cast<int>(sm_transition_type_t::SM_TRANSITION_CROSSFADE));
	obs_data_set_default_string(settings, "default_item_target_scene", "");
	obs_data_set_default_bool(settings, "stop_stream_on_playlist_end", false);
	obs_data_set_default_int(settings, "playlist_stop_stream_scope",
				 static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL));
	obs_data_set_default_string(settings, "playlist_stop_stream_targets", "");
}

sm_source_settings_t sm_settings_load_from_data(obs_data_t *settings)
{
	sm_source_settings_t out;
	if (!settings) {
		out.instance_uuid = sm_generate_uuid();
		return out;
	}

	const char *uuid_str = obs_data_get_string(settings, "instance_uuid");
	if (uuid_str && uuid_str[0] != '\0') {
		out.instance_uuid = uuid_str;
	} else {
		out.instance_uuid = sm_generate_uuid();
		obs_data_set_string(settings, "instance_uuid", out.instance_uuid.c_str());
	}

	const char *video_file = obs_data_get_string(settings, "video_file");
	out.video.file_path = video_file ? video_file : "";
	out.video.autoplay = obs_data_get_bool(settings, "video_autoplay");
	out.video.loop = obs_data_get_bool(settings, "video_loop");
	out.video.volume_percent = sm_clamp_volume_percent(obs_data_get_double(settings, "video_volume"));
	out.video.scale_mode = sm_scale_mode_from_int(static_cast<int>(obs_data_get_int(settings, "video_scale_mode")));
	out.video.end_behavior =
		sm_end_behavior_from_int(static_cast<int>(obs_data_get_int(settings, "video_end_behavior")));
	out.video.restart_on_activate = obs_data_get_bool(settings, "video_restart_on_activate");
	out.video.trim_in_ms = std::max<int64_t>(0, obs_data_get_int(settings, "video_trim_in_ms"));
	out.video.trim_out_ms = std::max<int64_t>(0, obs_data_get_int(settings, "video_trim_out_ms"));
	out.video.crossfade_ms = sm_clamp_crossfade_ms(static_cast<int>(obs_data_get_int(settings, "video_crossfade_ms")));
	out.video.audio_monitoring =
		sm_audio_monitoring_from_int(static_cast<int>(obs_data_get_int(settings, "video_audio_monitoring")));
	out.video.audio_gain_db = sm_clamp_gain_db(obs_data_get_double(settings, "video_audio_gain_db"));
	out.video.audio_norm_mode =
		sm_audio_norm_mode_from_int(static_cast<int>(obs_data_get_int(settings, "video_audio_norm_mode")));
	{
		const int fo = static_cast<int>(obs_data_get_int(settings, "video_audio_fade_out_ms"));
		out.video.audio_fade_out_ms = (fo < 0) ? -1 : sm_clamp_fade_out_ms(fo);
	}

	out.browser.enabled = obs_data_get_bool(settings, "browser_enabled");
	out.browser.is_local_file = obs_data_get_bool(settings, "browser_is_local_file");
	const char *url = obs_data_get_string(settings, "browser_url");
	out.browser.url = url ? url : "";
	const char *local_file = obs_data_get_string(settings, "browser_local_file");
	out.browser.local_file = local_file ? local_file : "";
	if (obs_data_has_user_value(settings, "browser_overlay_mode")) {
		out.browser.overlay_mode =
			sm_overlay_mode_from_int(static_cast<int>(obs_data_get_int(settings, "browser_overlay_mode")));
	} else if (!out.browser.url.empty() || !out.browser.local_file.empty()) {
		// Safe legacy migration: preserve existing custom URL/HTML Browser Source
		out.browser.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER;
	} else {
		out.browser.overlay_mode = sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
	}
	const char *tpl_id = obs_data_get_string(settings, "browser_template_id");
	out.browser.template_id = (tpl_id && tpl_id[0] != '\0') ? tpl_id : "";
	const char *tpl_data_json = obs_data_get_string(settings, "browser_template_data_json");
	if (tpl_data_json && tpl_data_json[0] != '\0') {
		sm_template_data_from_json(tpl_data_json, &out.browser.template_data);
		if (out.browser.template_data.start_behavior == sm_template_start_behavior_t::SM_TPL_START_INHERIT)
			out.browser.template_data.start_behavior = sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW;
		if (out.browser.template_data.start_delay_ms < 0)
			out.browser.template_data.start_delay_ms = SM_TPL_DEFAULT_START_DELAY_MS;
	} else {
		out.browser.template_data.start_behavior = sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW;
		out.browser.template_data.start_delay_ms = SM_TPL_DEFAULT_START_DELAY_MS;
	}
	out.browser.auto_resolution = obs_data_get_bool(settings, "browser_auto_resolution");
	out.browser.width = static_cast<uint32_t>(
		std::max<long long>(16, obs_data_get_int(settings, "browser_width")));
	out.browser.height = static_cast<uint32_t>(
		std::max<long long>(16, obs_data_get_int(settings, "browser_height")));
	out.browser.transparent = obs_data_get_bool(settings, "browser_transparent");
	out.browser.fps = sm_clamp_fps(static_cast<int>(obs_data_get_int(settings, "browser_fps")));
	out.browser.visible = obs_data_get_bool(settings, "browser_visible");
	out.browser.audio_enabled = obs_data_get_bool(settings, "browser_audio_enabled");

	out.automation.stop_stream_on_video_end = obs_data_get_bool(settings, "auto_stop_stream_on_end");
	out.automation.drop_mode = sm_drop_mode_from_int(static_cast<int>(obs_data_get_int(settings, "drop_mode")));
	out.automation.prefer_stream_media = obs_data_get_bool(settings, "prefer_stream_media");
	out.automation.safety_strict_mode = obs_data_get_bool(settings, "safety_strict_mode");

	const char *playlist_json = obs_data_get_string(settings, "playlist_json");
	if (playlist_json && playlist_json[0] != '\0')
		sm_playlist_deserialize_json(playlist_json, &out.playlist);

	const char *active_id = obs_data_get_string(settings, "active_item_id");
	out.active_item_id = active_id ? active_id : "";
	out.sequential_playback = obs_data_get_bool(settings, "sequential_playback");
	out.playlist_loop = obs_data_get_bool(settings, "playlist_loop");

	out.watch_folder_enabled = obs_data_get_bool(settings, "watch_folder_enabled");
	const char *wf_path = obs_data_get_string(settings, "watch_folder_path");
	out.watch_folder_path = wf_path ? wf_path : "";
	out.watch_folder_include_images = obs_data_get_bool(settings, "watch_folder_include_images");
	out.watch_folder_auto_remove_missing = obs_data_get_bool(settings, "watch_folder_auto_remove_missing");

	out.source_role = sm_source_role_from_int(static_cast<int>(obs_data_get_int(settings, "source_role")));
	out.isolate_blocks = obs_data_get_bool(settings, "isolate_blocks");
	out.scene_leave_action =
		sm_scene_leave_action_from_int(static_cast<int>(obs_data_get_int(settings, "scene_leave_action")));
	out.duplicate_policy =
		sm_duplicate_policy_from_int(static_cast<int>(obs_data_get_int(settings, "duplicate_policy")));
	out.default_item_scale =
		sm_scale_mode_from_int(static_cast<int>(obs_data_get_int(settings, "default_item_scale")));
	out.default_item_end_behavior =
		sm_end_behavior_from_int(static_cast<int>(obs_data_get_int(settings, "default_item_end_behavior")));
	out.default_item_crossfade_ms =
		sm_clamp_crossfade_ms(static_cast<int>(obs_data_get_int(settings, "default_item_crossfade_ms")));
	out.default_item_transition =
		sm_transition_type_from_int(static_cast<int>(obs_data_get_int(settings, "default_item_transition")));
	const char *def_scene = obs_data_get_string(settings, "default_item_target_scene");
	out.default_item_target_scene = def_scene ? def_scene : "";
	out.stop_stream_on_playlist_end = obs_data_get_bool(settings, "stop_stream_on_playlist_end");
	out.playlist_stop_stream_target.scope =
		sm_stop_stream_scope_from_int(static_cast<int>(obs_data_get_int(settings, "playlist_stop_stream_scope")));
	const char *pl_stop_targets = obs_data_get_string(settings, "playlist_stop_stream_targets");
	if (pl_stop_targets && pl_stop_targets[0] != '\0')
		out.playlist_stop_stream_target.targets = parse_string_array_json(pl_stop_targets);

	return out;
}

void sm_settings_save_to_data(const sm_source_settings_t &settings, obs_data_t *data)
{
	if (!data)
		return;

	obs_data_set_string(data, "instance_uuid", settings.instance_uuid.c_str());

	obs_data_set_string(data, "video_file", settings.video.file_path.c_str());
	obs_data_set_bool(data, "video_autoplay", settings.video.autoplay);
	obs_data_set_bool(data, "video_loop", settings.video.loop);
	obs_data_set_double(data, "video_volume", sm_clamp_volume_percent(settings.video.volume_percent));
	obs_data_set_int(data, "video_scale_mode", static_cast<int>(settings.video.scale_mode));
	obs_data_set_int(data, "video_end_behavior", static_cast<int>(settings.video.end_behavior));
	obs_data_set_bool(data, "video_restart_on_activate", settings.video.restart_on_activate);
	obs_data_set_int(data, "video_trim_in_ms", settings.video.trim_in_ms);
	obs_data_set_int(data, "video_trim_out_ms", settings.video.trim_out_ms);
	obs_data_set_int(data, "video_crossfade_ms", sm_clamp_crossfade_ms(settings.video.crossfade_ms));
	obs_data_set_int(data, "video_audio_monitoring", static_cast<int>(settings.video.audio_monitoring));
	obs_data_set_double(data, "video_audio_gain_db", sm_clamp_gain_db(settings.video.audio_gain_db));
	obs_data_set_int(data, "video_audio_norm_mode", static_cast<int>(settings.video.audio_norm_mode));
	obs_data_set_int(data, "video_audio_fade_out_ms",
			 (settings.video.audio_fade_out_ms < 0) ? -1
								: sm_clamp_fade_out_ms(settings.video.audio_fade_out_ms));

	obs_data_set_bool(data, "browser_enabled", settings.browser.enabled);
	obs_data_set_int(data, "browser_overlay_mode", static_cast<int>(settings.browser.overlay_mode));
	obs_data_set_string(data, "browser_template_id", settings.browser.template_id.c_str());
	obs_data_set_string(data, "browser_template_data_json",
			    sm_template_data_to_json(settings.browser.template_data).c_str());
	obs_data_set_bool(data, "browser_is_local_file", settings.browser.is_local_file);
	obs_data_set_string(data, "browser_url", settings.browser.url.c_str());
	obs_data_set_string(data, "browser_local_file", settings.browser.local_file.c_str());
	obs_data_set_bool(data, "browser_auto_resolution", settings.browser.auto_resolution);
	obs_data_set_int(data, "browser_width", settings.browser.width);
	obs_data_set_int(data, "browser_height", settings.browser.height);
	obs_data_set_bool(data, "browser_transparent", settings.browser.transparent);
	obs_data_set_int(data, "browser_fps", sm_clamp_fps(settings.browser.fps));
	obs_data_set_bool(data, "browser_visible", settings.browser.visible);
	obs_data_set_bool(data, "browser_audio_enabled", settings.browser.audio_enabled);

	obs_data_set_bool(data, "auto_stop_stream_on_end", settings.automation.stop_stream_on_video_end);
	obs_data_set_int(data, "drop_mode", static_cast<int>(settings.automation.drop_mode));
	obs_data_set_bool(data, "prefer_stream_media", settings.automation.prefer_stream_media);
	obs_data_set_bool(data, "safety_strict_mode", settings.automation.safety_strict_mode);

	obs_data_set_string(data, "playlist_json", sm_playlist_serialize_json(settings.playlist).c_str());
	obs_data_set_string(data, "active_item_id", settings.active_item_id.c_str());
	obs_data_set_bool(data, "sequential_playback", settings.sequential_playback);
	obs_data_set_bool(data, "playlist_loop", settings.playlist_loop);

	obs_data_set_bool(data, "watch_folder_enabled", settings.watch_folder_enabled);
	obs_data_set_string(data, "watch_folder_path", settings.watch_folder_path.c_str());
	obs_data_set_bool(data, "watch_folder_include_images", settings.watch_folder_include_images);
	obs_data_set_bool(data, "watch_folder_auto_remove_missing", settings.watch_folder_auto_remove_missing);

	obs_data_set_int(data, "source_role", static_cast<int>(settings.source_role));
	obs_data_set_bool(data, "isolate_blocks", settings.isolate_blocks);
	obs_data_set_int(data, "scene_leave_action", static_cast<int>(settings.scene_leave_action));
	obs_data_set_int(data, "duplicate_policy", static_cast<int>(settings.duplicate_policy));
	obs_data_set_int(data, "default_item_scale", static_cast<int>(settings.default_item_scale));
	obs_data_set_int(data, "default_item_end_behavior", static_cast<int>(settings.default_item_end_behavior));
	obs_data_set_int(data, "default_item_crossfade_ms", sm_clamp_crossfade_ms(settings.default_item_crossfade_ms));
	obs_data_set_int(data, "default_item_transition", static_cast<int>(settings.default_item_transition));
	obs_data_set_string(data, "default_item_target_scene", settings.default_item_target_scene.c_str());
	obs_data_set_bool(data, "stop_stream_on_playlist_end", settings.stop_stream_on_playlist_end);
	obs_data_set_int(data, "playlist_stop_stream_scope",
			 static_cast<int>(settings.playlist_stop_stream_target.scope));
	{
		std::ostringstream toss;
		write_string_array_json(toss, settings.playlist_stop_stream_target.targets);
		obs_data_set_string(data, "playlist_stop_stream_targets", toss.str().c_str());
	}
}

void sm_global_config_load_default()
{
	char *config_dir = obs_module_config_path("");
	if (config_dir) {
		os_mkdirs(config_dir);
		bfree(config_dir);
	}
	char *config_file = obs_module_config_path("stream-media-config.json");
	if (config_file) {
		sm_global_config_load_from_file(config_file);
		bfree(config_file);
	}
}

void sm_global_config_save_default()
{
	char *config_dir = obs_module_config_path("");
	if (config_dir) {
		os_mkdirs(config_dir);
		bfree(config_dir);
	}
	char *config_file = obs_module_config_path("stream-media-config.json");
	if (config_file) {
		sm_global_config_save_to_file(config_file);
		bfree(config_file);
	}
}

#endif

} // namespace sm
