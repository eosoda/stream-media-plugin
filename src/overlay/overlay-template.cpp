/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "overlay/overlay-template.h"

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-module.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <unordered_set>

namespace sm {

namespace {

std::filesystem::path path_from_utf8(const std::string &utf8)
{
	return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string path_to_utf8(const std::filesystem::path &p)
{
	const std::u8string u8 = p.u8string();
	return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

std::string to_lower_ascii(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(),
		       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

std::string trim_ascii(const std::string &s)
{
	size_t b = 0;
	while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
		++b;
	size_t e = s.size();
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
		--e;
	return s.substr(b, e - b);
}

void skip_ws(const std::string &s, size_t &pos)
{
	while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
		++pos;
}

bool parse_json_string(const std::string &s, size_t &pos, std::string *out)
{
	skip_ws(s, pos);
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

bool parse_json_bool(const std::string &s, size_t &pos, bool *out)
{
	skip_ws(s, pos);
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

bool parse_json_int(const std::string &s, size_t &pos, int *out)
{
	skip_ws(s, pos);
	const size_t start = pos;
	if (pos < s.size() && (s[pos] == '-' || s[pos] == '+'))
		++pos;
	while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])))
		++pos;
	if (pos < s.size() && s[pos] == '.') {
		++pos;
		while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])))
			++pos;
	}
	if (pos == start)
		return false;
	try {
		const int val = static_cast<int>(std::stod(s.substr(start, pos - start)));
		if (out)
			*out = val;
		return true;
	} catch (...) {
		return false;
	}
}

bool skip_json_value(const std::string &s, size_t &pos)
{
	skip_ws(s, pos);
	if (pos >= s.size())
		return false;
	const char ch = s[pos];
	if (ch == '"')
		return parse_json_string(s, pos, nullptr);
	if (ch == '{' || ch == '[') {
		const char open = ch;
		const char close = (open == '{') ? '}' : ']';
		int depth = 0;
		while (pos < s.size()) {
			if (s[pos] == '"') {
				if (!parse_json_string(s, pos, nullptr))
					return false;
				continue;
			}
			if (s[pos] == open) {
				++depth;
			} else if (s[pos] == close) {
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

bool parse_string_array(const std::string &s, size_t &pos, std::vector<std::string> *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '[')
		return false;
	++pos;
	out->clear();
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == ']') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == '"') {
			std::string item;
			if (!parse_json_string(s, pos, &item))
				return false;
			out->push_back(std::move(item));
		} else if (pos < s.size() && s[pos] == '{') {
			// Also support {"value":"...", "label":"..."} shorthand in manifests
			++pos;
			std::string val;
			std::string lbl;
			skip_ws(s, pos);
			if (pos < s.size() && s[pos] == '}') {
				++pos;
			} else {
				while (pos < s.size()) {
					std::string k;
					if (!parse_json_string(s, pos, &k))
						return false;
					skip_ws(s, pos);
					if (pos >= s.size() || s[pos] != ':')
						return false;
					++pos;
					skip_ws(s, pos);
					if (k == "value" && pos < s.size() && s[pos] == '"') {
						if (!parse_json_string(s, pos, &val))
							return false;
					} else if (k == "label" && pos < s.size() && s[pos] == '"') {
						if (!parse_json_string(s, pos, &lbl))
							return false;
					} else {
						if (!skip_json_value(s, pos))
							return false;
					}
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < s.size() && s[pos] == '}') {
						++pos;
						break;
					}
					return false;
				}
			}
			if (!val.empty()) {
				out->push_back(lbl.empty() ? val : (val + "|" + lbl));
			}
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}
		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == ']') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_subfield_obj(const std::string &s, size_t &pos, sm_template_subfield_def_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_template_subfield_def_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if (key == "key" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->key))
				return false;
		} else if (key == "label" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->label))
				return false;
		} else if (key == "type" && s[pos] == '"') {
			std::string t;
			if (!parse_json_string(s, pos, &t))
				return false;
			out->type = sm_template_field_type_from_string(t);
		} else if (key == "placeholder" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->placeholder))
				return false;
		} else if ((key == "default" || key == "defaultValue" || key == "default_value") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->default_value))
				return false;
		} else if ((key == "default" || key == "defaultValue" || key == "default_value") &&
			   (s[pos] == 't' || s[pos] == 'f')) {
			bool b = false;
			if (!parse_json_bool(s, pos, &b))
				return false;
			out->default_value = b ? "true" : "false";
		} else if (key == "required" && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->required))
				return false;
		} else if ((key == "options" || key == "selectOptions" || key == "select_options") && s[pos] == '[') {
			if (!parse_string_array(s, pos, &out->select_options))
				return false;
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			if (out->label.empty())
				out->label = out->key;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_subfield_array(const std::string &s, size_t &pos, std::vector<sm_template_subfield_def_t> *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '[')
		return false;
	++pos;
	out->clear();
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == ']') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		sm_template_subfield_def_t sf;
		if (!parse_subfield_obj(s, pos, &sf))
			return false;
		if (!sf.key.empty())
			out->push_back(std::move(sf));
		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == ']') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_slot_def_obj(const std::string &s, size_t &pos, sm_template_slot_def_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_template_slot_def_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if (key == "key" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->key))
				return false;
		} else if (key == "label" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->label))
				return false;
		} else if ((key == "displayFormat" || key == "display_format") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->display_format))
				return false;
		} else if ((key == "allowMultiple" || key == "allow_multiple") && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->allow_multiple))
				return false;
		} else if (key == "clearable" && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->clearable))
				return false;
		} else if ((key == "subfields" || key == "fields") && s[pos] == '[') {
			if (!parse_subfield_array(s, pos, &out->subfields))
				return false;
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			if (out->label.empty())
				out->label = out->key;
			// If a slot has no explicit subfields, give it a single default "text" subfield
			if (out->subfields.empty() && !out->key.empty()) {
				sm_template_subfield_def_t def_sf;
				def_sf.key = "text";
				def_sf.label = out->label;
				def_sf.type = sm_template_field_type_t::Text;
				out->subfields.push_back(std::move(def_sf));
			}
			return true;
		}
		return false;
	}
	return false;
}

bool parse_template_def_at(const std::string &s, size_t &pos, sm_overlay_template_def_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_overlay_template_def_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if (key == "id" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->id))
				return false;
		} else if (key == "name" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->name))
				return false;
		} else if (key == "description" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->description))
				return false;
		} else if (key == "version" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->version))
				return false;
		} else if (key == "author" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->author))
				return false;
		} else if ((key == "htmlPath" || key == "html_path") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->html_path))
				return false;
		} else if ((key == "isBuiltin" || key == "is_builtin") && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->is_builtin))
				return false;
		} else if (key == "defaultStartBehavior" || key == "default_start_behavior") {
			if (s[pos] == '"') {
				std::string v;
				if (!parse_json_string(s, pos, &v))
					return false;
				out->default_start_behavior = sm_template_start_behavior_from_string(v);
			} else {
				int iv = 0;
				if (!parse_json_int(s, pos, &iv))
					return false;
				out->default_start_behavior = sm_template_start_behavior_from_int(iv);
			}
			if (out->default_start_behavior == sm_template_start_behavior_t::SM_TPL_START_INHERIT)
				out->default_start_behavior = sm_template_start_behavior_t::SM_TPL_START_MANUAL;
		} else if (key == "defaultAutoHideSec" || key == "default_auto_hide_sec") {
			int iv = 0;
			if (!parse_json_int(s, pos, &iv))
				return false;
			out->default_auto_hide_sec = std::clamp(iv, 0, 3600);
		} else if ((key == "defaultHideOnStop" || key == "default_hide_on_stop") &&
			   (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->default_hide_on_stop))
				return false;
		} else if (key == "slots" && s[pos] == '[') {
			++pos;
			out->slot_list.clear();
			skip_ws(s, pos);
			if (pos < s.size() && s[pos] == ']') {
				++pos;
			} else {
				while (pos < s.size()) {
					sm_template_slot_def_t slot;
					if (!parse_slot_def_obj(s, pos, &slot))
						return false;
					if (!slot.key.empty())
						out->slot_list.push_back(std::move(slot));
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < s.size() && s[pos] == ']') {
						++pos;
						break;
					}
					return false;
				}
			}
		} else if (key == "options" && s[pos] == '[') {
			if (!parse_subfield_array(s, pos, &out->options))
				return false;
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_kv_object(const std::string &s, size_t &pos, std::vector<std::pair<std::string, std::string>> *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	out->clear();
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string k;
		if (!parse_json_string(s, pos, &k))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		std::string v;
		if (s[pos] == '"') {
			if (!parse_json_string(s, pos, &v))
				return false;
		} else if (s[pos] == 't' || s[pos] == 'f') {
			bool b = false;
			if (!parse_json_bool(s, pos, &b))
				return false;
			v = b ? "true" : "false";
		} else {
			const size_t start = pos;
			if (!skip_json_value(s, pos))
				return false;
			v = trim_ascii(s.substr(start, pos - start));
			if (v == "null")
				v.clear();
		}
		out->emplace_back(std::move(k), std::move(v));

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_entry_obj(const std::string &s, size_t &pos, sm_template_entry_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_template_entry_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if (key == "id" && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->id))
				return false;
		} else if ((key == "label_override" || key == "labelOverride") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->label_override))
				return false;
		} else if (key == "values" && s[pos] == '{') {
			if (!parse_kv_object(s, pos, &out->values))
				return false;
		} else if (key == "links" && s[pos] == '[') {
			++pos;
			out->links.clear();
			skip_ws(s, pos);
			if (pos < s.size() && s[pos] == ']') {
				++pos;
			} else {
				while (pos < s.size()) {
					skip_ws(s, pos);
					if (pos >= s.size() || s[pos] != '{')
						return false;
					++pos;
					sm_template_entry_link_t lk;
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == '}') {
						++pos;
					} else {
						while (pos < s.size()) {
							std::string lk_key;
							if (!parse_json_string(s, pos, &lk_key))
								return false;
							skip_ws(s, pos);
							if (pos >= s.size() || s[pos] != ':')
								return false;
							++pos;
							skip_ws(s, pos);
							if ((lk_key == "target_slot_key" || lk_key == "slotKey") &&
							    pos < s.size() && s[pos] == '"') {
								if (!parse_json_string(s, pos, &lk.target_slot_key))
									return false;
							} else if ((lk_key == "target_entry_id" || lk_key == "entryId") &&
								   pos < s.size() && s[pos] == '"') {
								if (!parse_json_string(s, pos, &lk.target_entry_id))
									return false;
							} else {
								if (!skip_json_value(s, pos))
									return false;
							}
							skip_ws(s, pos);
							if (pos < s.size() && s[pos] == ',') {
								++pos;
								continue;
							}
							if (pos < s.size() && s[pos] == '}') {
								++pos;
								break;
							}
							return false;
						}
					}
					if (!lk.target_slot_key.empty() && !lk.target_entry_id.empty())
						out->links.push_back(std::move(lk));
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < s.size() && s[pos] == ']') {
						++pos;
						break;
					}
					return false;
				}
			}
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_slot_data_obj(const std::string &s, size_t &pos, sm_template_slot_data_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_template_slot_data_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if ((key == "slot_key" || key == "slotKey") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->slot_key))
				return false;
		} else if ((key == "active_entry_id" || key == "activeEntryId") && s[pos] == '"') {
			if (!parse_json_string(s, pos, &out->active_entry_id))
				return false;
		} else if (key == "visible" && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->visible))
				return false;
		} else if (key == "entries" && s[pos] == '[') {
			++pos;
			out->entries.clear();
			skip_ws(s, pos);
			if (pos < s.size() && s[pos] == ']') {
				++pos;
			} else {
				while (pos < s.size()) {
					sm_template_entry_t entry;
					if (!parse_entry_obj(s, pos, &entry))
						return false;
					if (!entry.id.empty())
						out->entries.push_back(std::move(entry));
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < s.size() && s[pos] == ']') {
						++pos;
						break;
					}
					return false;
				}
			}
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

bool parse_template_data_at(const std::string &s, size_t &pos, sm_template_data_t *out)
{
	skip_ws(s, pos);
	if (pos >= s.size() || s[pos] != '{')
		return false;
	++pos;
	*out = sm_template_data_t{};
	skip_ws(s, pos);
	if (pos < s.size() && s[pos] == '}') {
		++pos;
		return true;
	}
	while (pos < s.size()) {
		std::string key;
		if (!parse_json_string(s, pos, &key))
			return false;
		skip_ws(s, pos);
		if (pos >= s.size() || s[pos] != ':')
			return false;
		++pos;
		skip_ws(s, pos);
		if (pos >= s.size())
			return false;

		if (key == "slots" && s[pos] == '[') {
			++pos;
			out->slot_list.clear();
			skip_ws(s, pos);
			if (pos < s.size() && s[pos] == ']') {
				++pos;
			} else {
				while (pos < s.size()) {
					sm_template_slot_data_t sd;
					if (!parse_slot_data_obj(s, pos, &sd))
						return false;
					if (!sd.slot_key.empty())
						out->slot_list.push_back(std::move(sd));
					skip_ws(s, pos);
					if (pos < s.size() && s[pos] == ',') {
						++pos;
						continue;
					}
					if (pos < s.size() && s[pos] == ']') {
						++pos;
						break;
					}
					return false;
				}
			}
		} else if ((key == "option_values" || key == "options") && s[pos] == '{') {
			if (!parse_kv_object(s, pos, &out->option_values))
				return false;
		} else if ((key == "links_enabled" || key == "linksEnabled") && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->links_enabled))
				return false;
		} else if (key == "start_behavior" || key == "startBehavior") {
			if (s[pos] == '"') {
				std::string v;
				if (!parse_json_string(s, pos, &v))
					return false;
				out->start_behavior = sm_template_start_behavior_from_string(v);
			} else {
				int iv = -1;
				if (!parse_json_int(s, pos, &iv))
					return false;
				out->start_behavior = sm_template_start_behavior_from_int(iv);
			}
		} else if (key == "start_delay_ms" || key == "startDelayMs") {
			int iv = -1;
			if (!parse_json_int(s, pos, &iv))
				return false;
			out->start_delay_ms = (iv < 0) ? -1 : std::clamp(iv, 0, 60000);
		} else if (key == "auto_hide_sec" || key == "autoHideSec") {
			int iv = -1;
			if (!parse_json_int(s, pos, &iv))
				return false;
			out->auto_hide_sec = (iv < 0) ? -1 : std::clamp(iv, 0, 3600);
		} else if ((key == "override_hide_on_stop" || key == "overrideHideOnStop") &&
			   (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->override_hide_on_stop))
				return false;
		} else if ((key == "hide_on_stop" || key == "hideOnStop") && (s[pos] == 't' || s[pos] == 'f')) {
			if (!parse_json_bool(s, pos, &out->hide_on_stop))
				return false;
		} else {
			if (!skip_json_value(s, pos))
				return false;
		}

		skip_ws(s, pos);
		if (pos < s.size() && s[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < s.size() && s[pos] == '}') {
			++pos;
			return true;
		}
		return false;
	}
	return false;
}

void write_subfield_json(std::ostringstream &oss, const sm_template_subfield_def_t &sf)
{
	oss << "{"
	    << "\"key\":\"" << sm_template_json_escape(sf.key) << "\","
	    << "\"label\":\"" << sm_template_json_escape(sf.label) << "\","
	    << "\"type\":\"" << sm_template_field_type_to_string(sf.type) << "\","
	    << "\"placeholder\":\"" << sm_template_json_escape(sf.placeholder) << "\","
	    << "\"default\":\"" << sm_template_json_escape(sf.default_value) << "\","
	    << "\"required\":" << (sf.required ? "true" : "false") << ","
	    << "\"options\":[";
	for (size_t i = 0; i < sf.select_options.size(); ++i) {
		if (i > 0)
			oss << ",";
		oss << "\"" << sm_template_json_escape(sf.select_options[i]) << "\"";
	}
	oss << "]}";
}

sm_template_slot_data_t *find_slot_mut(sm_template_data_t *data, const std::string &slot_key)
{
	if (!data)
		return nullptr;
	for (auto &s : data->slot_list) {
		if (s.slot_key == slot_key)
			return &s;
	}
	return nullptr;
}

const sm_template_slot_data_t *find_slot_const(const sm_template_data_t &data, const std::string &slot_key)
{
	for (const auto &s : data.slot_list) {
		if (s.slot_key == slot_key)
			return &s;
	}
	return nullptr;
}

const sm_template_entry_t *find_entry_const(const sm_template_slot_data_t &slot, const std::string &entry_id)
{
	for (const auto &e : slot.entries) {
		if (e.id == entry_id)
			return &e;
	}
	return nullptr;
}

sm_template_entry_t *find_entry_mut(sm_template_slot_data_t &slot, const std::string &entry_id)
{
	for (auto &e : slot.entries) {
		if (e.id == entry_id)
			return &e;
	}
	return nullptr;
}

void set_or_append_kv(std::vector<std::pair<std::string, std::string>> *vec, const std::string &key,
		      const std::string &value)
{
	if (!vec)
		return;
	for (auto &kv : *vec) {
		if (kv.first == key) {
			kv.second = value;
			return;
		}
	}
	vec->emplace_back(key, value);
}

} // namespace

sm_overlay_mode_t sm_overlay_mode_from_int(int value)
{
	return (value == 1) ? sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER : sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
}

const char *sm_overlay_mode_to_string(sm_overlay_mode_t mode)
{
	return (mode == sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER) ? "browser" : "template";
}

sm_item_overlay_mode_t sm_item_overlay_mode_from_int(int value)
{
	switch (value) {
	case 1:
		return sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE;
	case 2:
		return sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER;
	case 3:
		return sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED;
	case 0:
	default:
		return sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
	}
}

const char *sm_item_overlay_mode_to_string(sm_item_overlay_mode_t mode)
{
	switch (mode) {
	case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE:
		return "template";
	case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER:
		return "browser";
	case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED:
		return "disabled";
	case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT:
	default:
		return "inherit";
	}
}

sm_template_start_behavior_t sm_template_start_behavior_from_int(int value)
{
	switch (value) {
	case -1:
		return sm_template_start_behavior_t::SM_TPL_START_INHERIT;
	case 1:
		return sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW;
	case 2:
		return sm_template_start_behavior_t::SM_TPL_START_ON_CUE;
	case 0:
	default:
		return sm_template_start_behavior_t::SM_TPL_START_MANUAL;
	}
}

const char *sm_template_start_behavior_to_string(sm_template_start_behavior_t behavior)
{
	switch (behavior) {
	case sm_template_start_behavior_t::SM_TPL_START_INHERIT:
		return "inherit";
	case sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW:
		return "auto_show";
	case sm_template_start_behavior_t::SM_TPL_START_ON_CUE:
		return "on_cue";
	case sm_template_start_behavior_t::SM_TPL_START_MANUAL:
	default:
		return "manual";
	}
}

sm_template_start_behavior_t sm_template_start_behavior_from_string(const std::string &value)
{
	const std::string low = to_lower_ascii(trim_ascii(value));
	if (low == "inherit")
		return sm_template_start_behavior_t::SM_TPL_START_INHERIT;
	if (low == "auto_show" || low == "autoshow" || low == "auto")
		return sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW;
	if (low == "on_cue" || low == "cue")
		return sm_template_start_behavior_t::SM_TPL_START_ON_CUE;
	return sm_template_start_behavior_t::SM_TPL_START_MANUAL;
}

sm_template_field_type_t sm_template_field_type_from_string(const std::string &value)
{
	const std::string low = to_lower_ascii(trim_ascii(value));
	if (low == "color")
		return sm_template_field_type_t::Color;
	if (low == "image" || low == "image_url" || low == "imageurl" || low == "url")
		return sm_template_field_type_t::ImageUrl;
	if (low == "bool" || low == "boolean" || low == "checkbox")
		return sm_template_field_type_t::Bool;
	if (low == "select" || low == "enum" || low == "list")
		return sm_template_field_type_t::Select;
	if (low == "counter" || low == "score" || low == "number" || low == "int")
		return sm_template_field_type_t::Counter;
	if (low == "timer" || low == "stopwatch" || low == "countdown" || low == "clock")
		return sm_template_field_type_t::Timer;
	return sm_template_field_type_t::Text;
}

const char *sm_template_field_type_to_string(sm_template_field_type_t type)
{
	switch (type) {
	case sm_template_field_type_t::Color:
		return "color";
	case sm_template_field_type_t::ImageUrl:
		return "image";
	case sm_template_field_type_t::Bool:
		return "bool";
	case sm_template_field_type_t::Select:
		return "select";
	case sm_template_field_type_t::Counter:
		return "counter";
	case sm_template_field_type_t::Timer:
		return "timer";
	case sm_template_field_type_t::Text:
	default:
		return "text";
	}
}

std::string sm_template_json_escape(const std::string &in)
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

bool sm_template_parse_manifest_from_html(const std::string &html_content, sm_overlay_template_def_t *out_def,
					  std::string *out_error)
{
	if (!out_def)
		return false;
	const std::string lower = to_lower_ascii(html_content);

	size_t search_pos = 0;
	while (search_pos < lower.size()) {
		const size_t script_pos = lower.find("<script", search_pos);
		if (script_pos == std::string::npos)
			break;
		const size_t open_end = lower.find('>', script_pos);
		if (open_end == std::string::npos)
			break;
		const std::string open_tag = lower.substr(script_pos, open_end - script_pos + 1);
		if (open_tag.find("sm-template-manifest") != std::string::npos) {
			const size_t close_pos = lower.find("</script", open_end + 1);
			if (close_pos == std::string::npos) {
				if (out_error)
					*out_error = "Unclosed <script id=\"sm-template-manifest\"> tag";
				return false;
			}
			const std::string json_block =
				trim_ascii(html_content.substr(open_end + 1, close_pos - (open_end + 1)));
			if (json_block.empty()) {
				if (out_error)
					*out_error = "Empty sm-template-manifest JSON block";
				return false;
			}
			sm_overlay_template_def_t parsed;
			if (!sm_template_def_from_json(json_block, &parsed)) {
				if (out_error)
					*out_error = "Malformed JSON inside sm-template-manifest";
				return false;
			}
			if (parsed.id.empty() && parsed.name.empty()) {
				if (out_error)
					*out_error = "Manifest missing both 'id' and 'name'";
				return false;
			}
			if (parsed.name.empty())
				parsed.name = parsed.id;
			*out_def = std::move(parsed);
			return true;
		}
		search_pos = open_end + 1;
	}

	if (out_error)
		*out_error = "No <script id=\"sm-template-manifest\"> found in HTML";
	return false;
}

bool sm_template_load_from_file(const std::string &html_path_utf8, sm_overlay_template_def_t *out_def,
				std::string *out_error)
{
	if (!out_def || html_path_utf8.empty()) {
		if (out_error)
			*out_error = "Empty template path";
		return false;
	}
	std::ifstream in(path_from_utf8(html_path_utf8), std::ios::binary);
	if (!in) {
		if (out_error)
			*out_error = "Unable to open template HTML file";
		return false;
	}
	std::ostringstream buf;
	buf << in.rdbuf();
	const std::string html = buf.str();
	if (!sm_template_parse_manifest_from_html(html, out_def, out_error))
		return false;
	out_def->html_path = html_path_utf8;
	if (out_def->id.empty()) {
		const std::string stem = path_to_utf8(path_from_utf8(html_path_utf8).stem());
		out_def->id = "tpl_" + stem;
	}
	return true;
}

std::vector<sm_overlay_template_def_t> sm_template_discover_builtins(const std::string &templates_dir_utf8)
{
	std::vector<sm_overlay_template_def_t> result;
	if (templates_dir_utf8.empty())
		return result;

	std::error_code ec;
	const std::filesystem::path dir = path_from_utf8(templates_dir_utf8);
	if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec))
		return result;

	std::vector<std::filesystem::path> html_files;
	for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
		if (!entry.is_regular_file(ec))
			continue;
		const std::string fname = to_lower_ascii(path_to_utf8(entry.path().filename()));
		if (fname.rfind("_live_preview_", 0) == 0)
			continue;
		const std::string ext = to_lower_ascii(path_to_utf8(entry.path().extension()));
		if (ext == ".html" || ext == ".htm")
			html_files.push_back(entry.path());
	}
	std::sort(html_files.begin(), html_files.end());

	for (const auto &fp : html_files) {
		sm_overlay_template_def_t def;
		if (sm_template_load_from_file(path_to_utf8(fp), &def, nullptr)) {
			def.is_builtin = true;
			result.push_back(std::move(def));
		}
	}
	return result;
}

void sm_template_localize_builtin(sm_overlay_template_def_t *def)
{
#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	if (!def || !def->is_builtin || def->id.empty())
		return;

	auto sanitize_token = [](const std::string &s) -> std::string {
		std::string out;
		out.reserve(s.size());
		for (unsigned char c : s) {
			if (std::isalnum(c))
				out.push_back(static_cast<char>(c));
			else
				out.push_back('_');
		}
		return out;
	};

	auto apply_if_found = [](const std::string &key, std::string *target) -> bool {
		if (!target)
			return false;
		const char *txt = obs_module_text(key.c_str());
		if (txt && txt[0] && key != txt) {
			*target = txt;
			return true;
		}
		return false;
	};

	auto localize_select_options = [&](const std::string &primary_prefix, const std::string &fallback_prefix,
					   std::vector<std::string> *opts) {
		if (!opts)
			return;
		for (std::string &raw : *opts) {
			const size_t sep = raw.find('|');
			const std::string val = (sep == std::string::npos) ? raw : raw.substr(0, sep);
			std::string disp = (sep == std::string::npos) ? raw : raw.substr(sep + 1);
			const std::string tok = sanitize_token(val);
			if (!apply_if_found(primary_prefix + tok, &disp) && !fallback_prefix.empty())
				apply_if_found(fallback_prefix + tok, &disp);
			raw = val + "|" + disp;
		}
	};

	const std::string id = sanitize_token(def->id);
	apply_if_found("Tpl_" + id + "_Name", &def->name);
	apply_if_found("Tpl_" + id + "_Desc", &def->description);

	for (auto &sl : def->slot_list) {
		const std::string sk = sanitize_token(sl.key);
		apply_if_found("Tpl_" + id + "_Slot_" + sk + "_Label", &sl.label);
		for (auto &sf : sl.subfields) {
			const std::string fk = sanitize_token(sf.key);
			const std::string fbase = "Tpl_" + id + "_Slot_" + sk + "_Field_" + fk;
			apply_if_found(fbase + "_Label", &sf.label);
			apply_if_found(fbase + "_Placeholder", &sf.placeholder);
			if (sf.type == sm_template_field_type_t::Select)
				localize_select_options(fbase + "_Val_", "", &sf.select_options);
		}
	}

	for (auto &opt : def->options) {
		const std::string ok = sanitize_token(opt.key);
		const std::string tpl_opt_base = "Tpl_" + id + "_Opt_" + ok;
		const std::string common_opt_base = "Tpl_Common_Opt_" + ok;
		if (!apply_if_found(tpl_opt_base + "_Label", &opt.label))
			apply_if_found(common_opt_base + "_Label", &opt.label);
		if (opt.type == sm_template_field_type_t::Select)
			localize_select_options(tpl_opt_base + "_Val_", common_opt_base + "_Val_", &opt.select_options);
	}
#else
	(void)def;
#endif
}

std::vector<sm_overlay_template_def_t>
sm_template_merge_registry(const std::vector<sm_overlay_template_def_t> &builtins,
			   const std::vector<sm_overlay_template_def_t> &user_templates)
{
	std::vector<sm_overlay_template_def_t> merged;
	merged.reserve(builtins.size() + user_templates.size());
	std::unordered_set<std::string> seen;

	for (const auto &b : builtins) {
		if (b.id.empty() || !seen.insert(b.id).second)
			continue;
		sm_overlay_template_def_t copy = b;
		copy.is_builtin = true;
		merged.push_back(std::move(copy));
	}
	for (const auto &u : user_templates) {
		if (u.id.empty())
			continue;
		if (seen.count(u.id) > 0) {
			// User override for a builtin ID: preserve builtin html_path if user left it blank
			for (auto &m : merged) {
				if (m.id == u.id) {
					const std::string fallback_path = m.html_path;
					m = u;
					if (m.html_path.empty())
						m.html_path = fallback_path;
					m.is_builtin = true;
					break;
				}
			}
		} else {
			seen.insert(u.id);
			sm_overlay_template_def_t copy = u;
			copy.is_builtin = false;
			merged.push_back(std::move(copy));
		}
	}
	return merged;
}

const sm_overlay_template_def_t *sm_template_find_by_id(const std::vector<sm_overlay_template_def_t> &registry,
							const std::string &template_id)
{
	if (template_id.empty())
		return nullptr;
	for (const auto &tpl : registry) {
		if (tpl.id == template_id)
			return &tpl;
	}
	return nullptr;
}

std::string sm_template_entry_get_value(const sm_template_entry_t &entry, const std::string &key,
					const std::string &fallback)
{
	for (const auto &kv : entry.values) {
		if (kv.first == key)
			return kv.second;
	}
	return fallback;
}

void sm_template_entry_set_value(sm_template_entry_t *entry, const std::string &key, const std::string &value)
{
	if (!entry || key.empty())
		return;
	set_or_append_kv(&entry->values, key, value);
}

std::string sm_template_format_entry_label(const sm_template_slot_def_t *slot_def, const sm_template_entry_t &entry)
{
	const std::string ov = trim_ascii(entry.label_override);
	if (!ov.empty())
		return ov;

	if (slot_def && !slot_def->display_format.empty()) {
		const std::string &fmt = slot_def->display_format;
		std::string out;
		out.reserve(fmt.size() + 32);
		bool any_substituted = false;
		size_t i = 0;
		while (i < fmt.size()) {
			if (fmt[i] == '{') {
				const size_t close = fmt.find('}', i + 1);
				if (close != std::string::npos) {
					const std::string key = fmt.substr(i + 1, close - i - 1);
					const std::string val = trim_ascii(sm_template_entry_get_value(entry, key));
					if (!val.empty())
						any_substituted = true;
					out += val;
					i = close + 1;
					continue;
				}
			}
			out.push_back(fmt[i++]);
		}
		if (any_substituted) {
			// Clean leading/trailing separators if an optional subfield was empty (e.g. "José — " -> "José")
			std::string cleaned = trim_ascii(out);
			const std::vector<std::string> seps = {"—", "-", "·", "|", ":", "/"};
			bool changed = true;
			while (changed && !cleaned.empty()) {
				changed = false;
				for (const auto &sep : seps) {
					if (cleaned.size() >= sep.size() &&
					    cleaned.compare(0, sep.size(), sep) == 0) {
						cleaned = trim_ascii(cleaned.substr(sep.size()));
						changed = true;
					}
					if (cleaned.size() >= sep.size() &&
					    cleaned.compare(cleaned.size() - sep.size(), sep.size(), sep) == 0) {
						cleaned = trim_ascii(cleaned.substr(0, cleaned.size() - sep.size()));
						changed = true;
					}
				}
			}
			if (!cleaned.empty())
				return cleaned;
		}
	}

	// Fallback: join non-empty subfield values in schema order (or entry order)
	std::string joined;
	if (slot_def && !slot_def->subfields.empty()) {
		for (const auto &sf : slot_def->subfields) {
			if (sf.type == sm_template_field_type_t::Color || sf.type == sm_template_field_type_t::Bool ||
			    sf.type == sm_template_field_type_t::Timer)
				continue;
			const std::string val = trim_ascii(sm_template_entry_get_value(entry, sf.key));
			if (val.empty())
				continue;
			if (!joined.empty())
				joined += " — ";
			joined += val;
		}
	}
	if (joined.empty()) {
		for (const auto &kv : entry.values) {
			const std::string val = trim_ascii(kv.second);
			if (val.empty())
				continue;
			if (!joined.empty())
				joined += " — ";
			joined += val;
		}
	}
	return joined.empty() ? entry.id : joined;
}

std::vector<sm_template_entry_link_t> sm_template_collect_bidirectional_links(const sm_template_data_t &data,
									      const std::string &slot_key,
									      const std::string &entry_id)
{
	std::vector<sm_template_entry_link_t> links;
	std::unordered_set<std::string> seen;

	auto add_unique = [&](const std::string &target_slot, const std::string &target_id) {
		if (target_slot.empty() || target_id.empty() || target_slot == slot_key)
			return;
		// Verify target still exists
		const sm_template_slot_data_t *ts = find_slot_const(data, target_slot);
		if (!ts || !find_entry_const(*ts, target_id))
			return;
		const std::string key = target_slot + "\x1f" + target_id;
		if (seen.insert(key).second)
			links.push_back({target_slot, target_id});
	};

	// 1. Direct links stored on (slot_key, entry_id)
	if (const sm_template_slot_data_t *src_slot = find_slot_const(data, slot_key)) {
		if (const sm_template_entry_t *src_entry = find_entry_const(*src_slot, entry_id)) {
			for (const auto &lk : src_entry->links)
				add_unique(lk.target_slot_key, lk.target_entry_id);
		}
	}

	// 2. Reverse links stored on entries in other slots pointing back to (slot_key, entry_id)
	for (const auto &other_slot : data.slot_list) {
		if (other_slot.slot_key == slot_key)
			continue;
		for (const auto &other_entry : other_slot.entries) {
			for (const auto &lk : other_entry.links) {
				if (lk.target_slot_key == slot_key && lk.target_entry_id == entry_id) {
					add_unique(other_slot.slot_key, other_entry.id);
					break;
				}
			}
		}
	}

	return links;
}

bool sm_template_entry_has_links(const sm_template_data_t &data, const std::string &slot_key,
				 const std::string &entry_id)
{
	return !sm_template_collect_bidirectional_links(data, slot_key, entry_id).empty();
}

bool sm_template_data_has_any_links(const sm_template_data_t &data)
{
	for (const auto &slot : data.slot_list) {
		for (const auto &entry : slot.entries) {
			for (const auto &lk : entry.links) {
				const sm_template_slot_data_t *ts = find_slot_const(data, lk.target_slot_key);
				if (ts && find_entry_const(*ts, lk.target_entry_id))
					return true;
			}
		}
	}
	return false;
}

size_t sm_template_data_total_entries(const sm_template_data_t &data)
{
	size_t total = 0;
	for (const auto &slot : data.slot_list)
		total += slot.entries.size();
	return total;
}

bool sm_template_data_has_visible_slot(const sm_template_data_t &data)
{
	for (const auto &slot : data.slot_list) {
		if (slot.visible && !slot.active_entry_id.empty())
			return true;
	}
	return false;
}

void sm_template_cleanup_dangling_links(sm_template_data_t *data)
{
	if (!data)
		return;
	for (auto &slot : data->slot_list) {
		// Validate active_entry_id
		if (!slot.active_entry_id.empty() && !find_entry_const(slot, slot.active_entry_id)) {
			slot.active_entry_id.clear();
			slot.visible = false;
		}
		for (auto &entry : slot.entries) {
			entry.links.erase(
				std::remove_if(entry.links.begin(), entry.links.end(),
					       [&](const sm_template_entry_link_t &lk) {
						       if (lk.target_slot_key == slot.slot_key)
							       return true;
						       const sm_template_slot_data_t *ts =
							       find_slot_const(*data, lk.target_slot_key);
						       return !ts || !find_entry_const(*ts, lk.target_entry_id);
					       }),
				entry.links.end());
		}
	}
}

int sm_template_link_by_order(sm_template_data_t *data, const std::string &slot_a, const std::string &slot_b)
{
	if (!data || slot_a.empty() || slot_b.empty() || slot_a == slot_b)
		return 0;
	sm_template_slot_data_t *sa = find_slot_mut(data, slot_a);
	sm_template_slot_data_t *sb = find_slot_mut(data, slot_b);
	if (!sa || !sb)
		return 0;

	// Clear existing links between slot_a and slot_b
	for (auto &ea : sa->entries) {
		ea.links.erase(std::remove_if(ea.links.begin(), ea.links.end(),
					      [&](const sm_template_entry_link_t &lk) {
						      return lk.target_slot_key == slot_b;
					      }),
			       ea.links.end());
	}
	for (auto &eb : sb->entries) {
		eb.links.erase(std::remove_if(eb.links.begin(), eb.links.end(),
					      [&](const sm_template_entry_link_t &lk) {
						      return lk.target_slot_key == slot_a;
					      }),
			       eb.links.end());
	}

	const size_t count = std::min(sa->entries.size(), sb->entries.size());
	for (size_t i = 0; i < count; ++i) {
		sa->entries[i].links.push_back({slot_b, sb->entries[i].id});
		sb->entries[i].links.push_back({slot_a, sa->entries[i].id});
	}
	return static_cast<int>(count);
}

void sm_template_clear_all_links(sm_template_data_t *data)
{
	if (!data)
		return;
	for (auto &slot : data->slot_list) {
		for (auto &entry : slot.entries)
			entry.links.clear();
	}
}

bool sm_template_auto_link_new_entry(sm_template_data_t *data, const std::string &slot_key,
				     const std::string &entry_id)
{
	if (!data || slot_key.empty() || entry_id.empty())
		return false;
	sm_template_slot_data_t *src_slot = find_slot_mut(data, slot_key);
	if (!src_slot)
		return false;

	size_t idx = static_cast<size_t>(-1);
	for (size_t i = 0; i < src_slot->entries.size(); ++i) {
		if (src_slot->entries[i].id == entry_id) {
			idx = i;
			break;
		}
	}
	if (idx == static_cast<size_t>(-1))
		return false;

	bool created = false;
	for (auto &other_slot : data->slot_list) {
		if (other_slot.slot_key == slot_key)
			continue;
		if (idx < other_slot.entries.size()) {
			const std::string &target_id = other_slot.entries[idx].id;
			auto &src_entry = src_slot->entries[idx];
			auto &dst_entry = other_slot.entries[idx];

			bool has_dst = false;
			for (const auto &lk : src_entry.links) {
				if (lk.target_slot_key == other_slot.slot_key && lk.target_entry_id == target_id) {
					has_dst = true;
					break;
				}
			}
			if (!has_dst) {
				src_entry.links.push_back({other_slot.slot_key, target_id});
				created = true;
			}

			bool has_src = false;
			for (const auto &lk : dst_entry.links) {
				if (lk.target_slot_key == slot_key && lk.target_entry_id == entry_id) {
					has_src = true;
					break;
				}
			}
			if (!has_src) {
				dst_entry.links.push_back({slot_key, entry_id});
				created = true;
			}
		}
	}
	return created;
}

std::vector<sm_template_pair_t> sm_template_collect_pairs(const sm_template_data_t &data, const std::string &slot_a,
							  const std::string &slot_b)
{
	std::vector<sm_template_pair_t> pairs;
	if (slot_a.empty() || slot_b.empty() || slot_a == slot_b)
		return pairs;

	const sm_template_slot_data_t *sa = find_slot_const(data, slot_a);
	const sm_template_slot_data_t *sb = find_slot_const(data, slot_b);
	if (!sa || !sb)
		return pairs;

	std::unordered_set<std::string> seen_a;
	for (const auto &ea : sa->entries) {
		const auto links = sm_template_collect_bidirectional_links(data, slot_a, ea.id);
		for (const auto &lk : links) {
			if (lk.target_slot_key == slot_b) {
				if (seen_a.insert(ea.id).second)
					pairs.push_back({ea.id, lk.target_entry_id});
				break;
			}
		}
	}
	return pairs;
}

void sm_template_apply_pairs(sm_template_data_t *data, const std::string &slot_a, const std::string &slot_b,
			     const std::vector<sm_template_pair_t> &pairs)
{
	if (!data || slot_a.empty() || slot_b.empty() || slot_a == slot_b)
		return;
	sm_template_slot_data_t *sa = find_slot_mut(data, slot_a);
	sm_template_slot_data_t *sb = find_slot_mut(data, slot_b);
	if (!sa || !sb)
		return;

	// Clear existing links between slot_a and slot_b
	for (auto &ea : sa->entries) {
		ea.links.erase(std::remove_if(ea.links.begin(), ea.links.end(),
					      [&](const sm_template_entry_link_t &lk) {
						      return lk.target_slot_key == slot_b;
					      }),
			       ea.links.end());
	}
	for (auto &eb : sb->entries) {
		eb.links.erase(std::remove_if(eb.links.begin(), eb.links.end(),
					      [&](const sm_template_entry_link_t &lk) {
						      return lk.target_slot_key == slot_a;
					      }),
			       eb.links.end());
	}

	for (const auto &p : pairs) {
		if (p.slot_a_entry_id.empty() || p.slot_b_entry_id.empty())
			continue;
		sm_template_entry_t *ea = find_entry_mut(*sa, p.slot_a_entry_id);
		sm_template_entry_t *eb = find_entry_mut(*sb, p.slot_b_entry_id);
		if (ea && eb) {
			ea->links.push_back({slot_b, p.slot_b_entry_id});
			eb->links.push_back({slot_a, p.slot_a_entry_id});
		}
	}
}

bool sm_template_activate_entry(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				bool respect_links, bool allow_toggle_off)
{
	if (!data)
		return false;
	sm_template_slot_data_t *slot = find_slot_mut(data, slot_key);
	if (!slot || !find_entry_const(*slot, entry_id))
		return false;

	// Clicking an already active & visible entry toggles this slot OFF smoothly
	if (allow_toggle_off && slot->visible && slot->active_entry_id == entry_id) {
		slot->visible = false;
		return true;
	}

	slot->active_entry_id = entry_id;
	slot->visible = true;

	if (respect_links && data->links_enabled) {
		std::unordered_set<std::string> visited_slots;
		visited_slots.insert(slot_key);
		std::vector<std::pair<std::string, std::string>> queue;
		queue.emplace_back(slot_key, entry_id);

		for (size_t qi = 0; qi < queue.size(); ++qi) {
			const auto [cur_slot, cur_entry] = queue[qi];
			const auto linked = sm_template_collect_bidirectional_links(*data, cur_slot, cur_entry);
			for (const auto &lk : linked) {
				if (visited_slots.count(lk.target_slot_key) > 0)
					continue;
				sm_template_slot_data_t *target_slot = find_slot_mut(data, lk.target_slot_key);
				if (!target_slot || !find_entry_const(*target_slot, lk.target_entry_id))
					continue;
				target_slot->active_entry_id = lk.target_entry_id;
				target_slot->visible = true;
				visited_slots.insert(lk.target_slot_key);
				queue.emplace_back(lk.target_slot_key, lk.target_entry_id);
			}
		}
	}

	return true;
}

bool sm_template_arm_entry(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
			   bool respect_links)
{
	if (!data)
		return false;
	sm_template_slot_data_t *slot = find_slot_mut(data, slot_key);
	if (!slot || !find_entry_const(*slot, entry_id))
		return false;

	// Toggle pre-armed selection off if clicked again while already pre-armed
	if (slot->active_entry_id == entry_id) {
		slot->active_entry_id.clear();
		slot->visible = false;
		return true;
	}

	slot->active_entry_id = entry_id;
	slot->visible = false;

	if (respect_links && data->links_enabled) {
		std::unordered_set<std::string> visited_slots;
		visited_slots.insert(slot_key);
		std::vector<std::pair<std::string, std::string>> queue;
		queue.emplace_back(slot_key, entry_id);

		for (size_t qi = 0; qi < queue.size(); ++qi) {
			const auto [cur_slot, cur_entry] = queue[qi];
			const auto linked = sm_template_collect_bidirectional_links(*data, cur_slot, cur_entry);
			for (const auto &lk : linked) {
				if (visited_slots.count(lk.target_slot_key) > 0)
					continue;
				sm_template_slot_data_t *target_slot = find_slot_mut(data, lk.target_slot_key);
				if (!target_slot || !find_entry_const(*target_slot, lk.target_entry_id))
					continue;
				target_slot->active_entry_id = lk.target_entry_id;
				target_slot->visible = false;
				visited_slots.insert(lk.target_slot_key);
				queue.emplace_back(lk.target_slot_key, lk.target_entry_id);
			}
		}
	}

	return true;
}

bool sm_template_show_armed_or_first(sm_template_data_t *data, bool respect_links)
{
	if (!data)
		return false;

	bool any_armed = false;
	for (const auto &slot : data->slot_list) {
		if (!slot.active_entry_id.empty() && find_entry_const(slot, slot.active_entry_id)) {
			any_armed = true;
			break;
		}
	}

	bool showed_any = false;
	if (any_armed) {
		for (auto &slot : data->slot_list) {
			if (!slot.active_entry_id.empty() && find_entry_const(slot, slot.active_entry_id)) {
				slot.visible = true;
				showed_any = true;
			} else {
				slot.visible = false;
			}
		}
		return showed_any;
	}

	// No pre-armed selection: pick first entry of first non-empty slot (activating linked entries if enabled),
	// and fall back to first entry of any remaining unvisited slot.
	for (auto &slot : data->slot_list) {
		if (slot.entries.empty())
			continue;
		if (slot.visible && !slot.active_entry_id.empty())
			continue;
		if (sm_template_activate_entry(data, slot.slot_key, slot.entries.front().id, respect_links, false))
			showed_any = true;
	}
	return showed_any;
}

bool sm_template_clear_slots(sm_template_data_t *data, const std::string &optional_slot_key)
{
	if (!data)
		return false;
	bool changed = false;
	for (auto &slot : data->slot_list) {
		if (!optional_slot_key.empty() && slot.slot_key != optional_slot_key)
			continue;
		if (slot.visible) {
			slot.visible = false;
			changed = true;
		}
	}
	return changed;
}

sm_timer_state_t sm_timer_state_parse(const std::string &raw)
{
	sm_timer_state_t st;
	const std::string s = trim_ascii(raw);
	if (s.empty())
		return st;

	if (s.find('|') != std::string::npos) {
		std::vector<std::string> parts;
		size_t start = 0;
		while (start <= s.size()) {
			const size_t bar = s.find('|', start);
			if (bar == std::string::npos) {
				parts.push_back(trim_ascii(s.substr(start)));
				break;
			}
			parts.push_back(trim_ascii(s.substr(start, bar - start)));
			start = bar + 1;
		}
		try {
			if (!parts.empty() && !parts[0].empty())
				st.base_sec = std::clamp(std::stoi(parts[0]), 0, 359999);
		} catch (...) {
		}
		if (parts.size() >= 2)
			st.running = (parts[1] == "1" || to_lower_ascii(parts[1]) == "true");
		if (parts.size() >= 3)
			st.count_down = (to_lower_ascii(parts[2]) == "down");
		try {
			if (parts.size() >= 4 && !parts[3].empty())
				st.started_epoch_ms = std::max<int64_t>(0, std::stoll(parts[3]));
		} catch (...) {
		}
		return st;
	}

	const size_t colon = s.find(':');
	if (colon != std::string::npos) {
		try {
			const int m = std::max(0, std::stoi(s.substr(0, colon)));
			const int sec = std::clamp(std::stoi(s.substr(colon + 1)), 0, 59);
			st.base_sec = std::clamp(m * 60 + sec, 0, 359999);
		} catch (...) {
		}
		return st;
	}

	try {
		st.base_sec = std::clamp(std::stoi(s), 0, 359999);
	} catch (...) {
	}
	return st;
}

std::string sm_timer_state_format(const sm_timer_state_t &st)
{
	const int sec = std::clamp(st.base_sec, 0, 359999);
	const int64_t started = st.running ? std::max<int64_t>(0, st.started_epoch_ms) : 0;
	return std::to_string(sec) + "|" + (st.running ? "1" : "0") + "|" + (st.count_down ? "down" : "up") + "|" +
	       std::to_string(started);
}

int sm_timer_effective_seconds(const sm_timer_state_t &st, int64_t now_epoch_ms)
{
	if (!st.running || st.started_epoch_ms <= 0 || now_epoch_ms <= st.started_epoch_ms)
		return std::clamp(st.base_sec, 0, 359999);
	const int64_t elapsed_sec = (now_epoch_ms - st.started_epoch_ms) / 1000LL;
	if (st.count_down)
		return static_cast<int>(std::max<int64_t>(0, static_cast<int64_t>(st.base_sec) - elapsed_sec));
	return static_cast<int>(std::min<int64_t>(359999, static_cast<int64_t>(st.base_sec) + elapsed_sec));
}

std::string sm_timer_format_mmss(int total_seconds)
{
	const int s = std::clamp(total_seconds, 0, 359999);
	const int hrs = s / 3600;
	const int mins = (s % 3600) / 60;
	const int secs = s % 60;
	char buf[32]{};
	if (hrs > 0)
		std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", hrs, mins, secs);
	else
		std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
	return std::string(buf);
}

namespace {
sm_template_entry_t *resolve_widget_target_entry(sm_template_data_t *data, const std::string &slot_key,
						 const std::string &entry_id, const std::string &field_key)
{
	if (!data || field_key.empty())
		return nullptr;
	sm_template_slot_data_t *slot = slot_key.empty() ? nullptr : find_slot_mut(data, slot_key);
	if (!slot) {
		for (auto &cand : data->slot_list) {
			if (cand.entries.empty())
				continue;
			const sm_template_entry_t *e = cand.active_entry_id.empty()
							       ? &cand.entries.front()
							       : find_entry_const(cand, cand.active_entry_id);
			if (!e)
				e = &cand.entries.front();
			for (const auto &kv : e->values) {
				if (kv.first == field_key) {
					slot = &cand;
					break;
				}
			}
			if (slot)
				break;
		}
	}
	if (!slot || slot->entries.empty())
		return nullptr;
	if (!entry_id.empty()) {
		if (sm_template_entry_t *exact = find_entry_mut(*slot, entry_id))
			return exact;
	}
	if (!slot->active_entry_id.empty()) {
		if (sm_template_entry_t *act = find_entry_mut(*slot, slot->active_entry_id))
			return act;
	}
	return &slot->entries.front();
}
} // namespace

bool sm_template_adjust_counter(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				  const std::string &field_key, int delta, int min_val, int max_val, int *out_new_value)
{
	sm_template_entry_t *entry = resolve_widget_target_entry(data, slot_key, entry_id, field_key);
	if (!entry)
		return false;
	int cur = 0;
	const std::string raw = trim_ascii(sm_template_entry_get_value(*entry, field_key, "0"));
	if (!raw.empty()) {
		try {
			cur = std::stoi(raw);
		} catch (...) {
			cur = 0;
		}
	}
	const int lo = std::min(min_val, max_val);
	const int hi = std::max(min_val, max_val);
	const int next_val = std::clamp(cur + delta, lo, hi);
	sm_template_entry_set_value(entry, field_key, std::to_string(next_val));
	if (out_new_value)
		*out_new_value = next_val;
	return true;
}

bool sm_template_control_timer(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				 const std::string &field_key, const std::string &action, int64_t now_epoch_ms,
				 int seconds_arg, const std::string &direction_arg, std::string *out_new_raw)
{
	sm_template_entry_t *entry = resolve_widget_target_entry(data, slot_key, entry_id, field_key);
	if (!entry)
		return false;
	sm_timer_state_t st = sm_timer_state_parse(sm_template_entry_get_value(*entry, field_key, "0|0|up|0"));
	const std::string dir_low = to_lower_ascii(trim_ascii(direction_arg));
	if (dir_low == "down")
		st.count_down = true;
	else if (dir_low == "up")
		st.count_down = false;

	const std::string act = to_lower_ascii(trim_ascii(action));
	if (act == "start") {
		if (!st.running) {
			st.started_epoch_ms = now_epoch_ms;
			st.running = true;
		}
	} else if (act == "pause" || act == "stop") {
		st.base_sec = sm_timer_effective_seconds(st, now_epoch_ms);
		st.running = false;
		st.started_epoch_ms = 0;
	} else if (act == "toggle") {
		if (st.running) {
			st.base_sec = sm_timer_effective_seconds(st, now_epoch_ms);
			st.running = false;
			st.started_epoch_ms = 0;
		} else {
			st.started_epoch_ms = now_epoch_ms;
			st.running = true;
		}
	} else if (act == "reset") {
		st.running = false;
		st.started_epoch_ms = 0;
		st.base_sec = std::clamp(seconds_arg, 0, 359999);
	} else if (act == "set") {
		st.base_sec = std::clamp(seconds_arg, 0, 359999);
		if (st.running)
			st.started_epoch_ms = now_epoch_ms;
	} else if (act == "add") {
		const int eff = sm_timer_effective_seconds(st, now_epoch_ms);
		st.base_sec = std::clamp(eff + seconds_arg, 0, 359999);
		if (st.running)
			st.started_epoch_ms = now_epoch_ms;
	} else {
		return false;
	}

	const std::string formatted = sm_timer_state_format(st);
	sm_template_entry_set_value(entry, field_key, formatted);
	if (out_new_raw)
		*out_new_raw = formatted;
	return true;
}

std::vector<std::pair<std::string, std::string>>
sm_template_resolve_options(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
			    const sm_template_data_t *item_data)
{
	std::vector<std::pair<std::string, std::string>> resolved;
	if (tpl_def) {
		for (const auto &opt : tpl_def->options)
			set_or_append_kv(&resolved, opt.key, opt.default_value);
	}
	if (source_data) {
		for (const auto &kv : source_data->option_values) {
			if (!kv.second.empty())
				set_or_append_kv(&resolved, kv.first, kv.second);
		}
	}
	if (item_data) {
		for (const auto &kv : item_data->option_values) {
			if (!kv.second.empty())
				set_or_append_kv(&resolved, kv.first, kv.second);
		}
	}
	return resolved;
}

sm_template_start_behavior_t sm_template_resolve_start_behavior(const sm_overlay_template_def_t *tpl_def,
								const sm_template_data_t *source_data,
								const sm_template_data_t *item_data)
{
	if (item_data && item_data->start_behavior != sm_template_start_behavior_t::SM_TPL_START_INHERIT)
		return item_data->start_behavior;
	if (source_data && source_data->start_behavior != sm_template_start_behavior_t::SM_TPL_START_INHERIT)
		return source_data->start_behavior;
	if (tpl_def && tpl_def->default_start_behavior != sm_template_start_behavior_t::SM_TPL_START_INHERIT)
		return tpl_def->default_start_behavior;
	return sm_template_start_behavior_t::SM_TPL_START_MANUAL;
}

int sm_template_resolve_start_delay_ms(const sm_overlay_template_def_t *tpl_def,
				       const sm_template_data_t *source_data, const sm_template_data_t *item_data)
{
	(void)tpl_def;
	if (item_data && item_data->start_delay_ms >= 0)
		return std::clamp(item_data->start_delay_ms, 0, 60000);
	if (source_data && source_data->start_delay_ms >= 0)
		return std::clamp(source_data->start_delay_ms, 0, 60000);
	return SM_TPL_DEFAULT_START_DELAY_MS;
}

int sm_template_resolve_auto_hide_sec(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
				      const sm_template_data_t *item_data)
{
	if (item_data && item_data->auto_hide_sec >= 0)
		return item_data->auto_hide_sec;
	if (source_data && source_data->auto_hide_sec >= 0)
		return source_data->auto_hide_sec;
	if (tpl_def && tpl_def->default_auto_hide_sec >= 0)
		return tpl_def->default_auto_hide_sec;
	return 0;
}

bool sm_template_resolve_hide_on_stop(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
				      const sm_template_data_t *item_data)
{
	if (item_data && item_data->override_hide_on_stop)
		return item_data->hide_on_stop;
	if (source_data && source_data->override_hide_on_stop)
		return source_data->hide_on_stop;
	if (tpl_def)
		return tpl_def->default_hide_on_stop;
	return true;
}

sm_overlay_stage_decision_t sm_template_decide_stage_overlay(sm_template_start_behavior_t start_behavior, int delay_ms,
							     int auto_hide_sec, bool in_program,
							     bool trigger_stage_enter)
{
	sm_overlay_stage_decision_t dec;
	const int clamped_delay = std::clamp(delay_ms, 0, 60000);
	const int clamped_hide = std::max(0, auto_hide_sec);

	if (start_behavior == sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW) {
		if (clamped_delay > 0) {
			dec.show_immediately = false;
			dec.browser_visible = false;
			if (in_program && trigger_stage_enter) {
				dec.arm_delay_timer = true;
				dec.delay_ms = clamped_delay;
			}
			dec.auto_hide_sec = 0;
		} else if (trigger_stage_enter || !in_program) {
			dec.show_immediately = true;
			dec.browser_visible = true;
			dec.auto_hide_sec = (in_program && trigger_stage_enter) ? clamped_hide : 0;
		} else {
			dec.show_immediately = false;
			dec.browser_visible = false;
		}
	}
	return dec;
}

std::string sm_template_def_to_json(const sm_overlay_template_def_t &def)
{
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "{"
	    << "\"id\":\"" << sm_template_json_escape(def.id) << "\","
	    << "\"name\":\"" << sm_template_json_escape(def.name) << "\","
	    << "\"description\":\"" << sm_template_json_escape(def.description) << "\","
	    << "\"version\":\"" << sm_template_json_escape(def.version) << "\","
	    << "\"author\":\"" << sm_template_json_escape(def.author) << "\","
	    << "\"html_path\":\"" << sm_template_json_escape(def.html_path) << "\","
	    << "\"is_builtin\":" << (def.is_builtin ? "true" : "false") << ","
	    << "\"default_start_behavior\":\"" << sm_template_start_behavior_to_string(def.default_start_behavior)
	    << "\","
	    << "\"default_auto_hide_sec\":" << def.default_auto_hide_sec << ","
	    << "\"default_hide_on_stop\":" << (def.default_hide_on_stop ? "true" : "false") << ","
	    << "\"slots\":[";
	for (size_t i = 0; i < def.slot_list.size(); ++i) {
		const auto &sl = def.slot_list[i];
		if (i > 0)
			oss << ",";
		oss << "{"
		    << "\"key\":\"" << sm_template_json_escape(sl.key) << "\","
		    << "\"label\":\"" << sm_template_json_escape(sl.label) << "\","
		    << "\"displayFormat\":\"" << sm_template_json_escape(sl.display_format) << "\","
		    << "\"allowMultiple\":" << (sl.allow_multiple ? "true" : "false") << ","
		    << "\"clearable\":" << (sl.clearable ? "true" : "false") << ","
		    << "\"subfields\":[";
		for (size_t j = 0; j < sl.subfields.size(); ++j) {
			if (j > 0)
				oss << ",";
			write_subfield_json(oss, sl.subfields[j]);
		}
		oss << "]}";
	}
	oss << "],\"options\":[";
	for (size_t i = 0; i < def.options.size(); ++i) {
		if (i > 0)
			oss << ",";
		write_subfield_json(oss, def.options[i]);
	}
	oss << "]}";
	return oss.str();
}

bool sm_template_def_from_json(const std::string &json, sm_overlay_template_def_t *out_def)
{
	if (!out_def)
		return false;
	size_t pos = 0;
	return parse_template_def_at(json, pos, out_def);
}

std::string sm_template_defs_to_json_array(const std::vector<sm_overlay_template_def_t> &defs)
{
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "[";
	for (size_t i = 0; i < defs.size(); ++i) {
		if (i > 0)
			oss << ",";
		oss << sm_template_def_to_json(defs[i]);
	}
	oss << "]";
	return oss.str();
}

bool sm_template_defs_from_json_array(const std::string &json, std::vector<sm_overlay_template_def_t> *out_defs)
{
	if (!out_defs)
		return false;
	size_t pos = 0;
	skip_ws(json, pos);
	if (pos >= json.size() || json[pos] != '[')
		return false;
	++pos;
	std::vector<sm_overlay_template_def_t> parsed;
	skip_ws(json, pos);
	if (pos < json.size() && json[pos] == ']') {
		*out_defs = std::move(parsed);
		return true;
	}
	while (pos < json.size()) {
		sm_overlay_template_def_t def;
		if (!parse_template_def_at(json, pos, &def))
			return false;
		if (!def.id.empty() || !def.name.empty())
			parsed.push_back(std::move(def));
		skip_ws(json, pos);
		if (pos < json.size() && json[pos] == ',') {
			++pos;
			continue;
		}
		if (pos < json.size() && json[pos] == ']') {
			*out_defs = std::move(parsed);
			return true;
		}
		return false;
	}
	return false;
}

std::string sm_template_data_to_json(const sm_template_data_t &data)
{
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "{"
	    << "\"links_enabled\":" << (data.links_enabled ? "true" : "false") << ","
	    << "\"start_behavior\":" << static_cast<int>(data.start_behavior) << ","
	    << "\"start_delay_ms\":" << data.start_delay_ms << ","
	    << "\"auto_hide_sec\":" << data.auto_hide_sec << ","
	    << "\"override_hide_on_stop\":" << (data.override_hide_on_stop ? "true" : "false") << ","
	    << "\"hide_on_stop\":" << (data.hide_on_stop ? "true" : "false") << ","
	    << "\"option_values\":{";
	for (size_t i = 0; i < data.option_values.size(); ++i) {
		if (i > 0)
			oss << ",";
		oss << "\"" << sm_template_json_escape(data.option_values[i].first) << "\":\""
		    << sm_template_json_escape(data.option_values[i].second) << "\"";
	}
	oss << "},\"slots\":[";
	for (size_t i = 0; i < data.slot_list.size(); ++i) {
		const auto &sl = data.slot_list[i];
		if (i > 0)
			oss << ",";
		oss << "{"
		    << "\"slot_key\":\"" << sm_template_json_escape(sl.slot_key) << "\","
		    << "\"active_entry_id\":\"" << sm_template_json_escape(sl.active_entry_id) << "\","
		    << "\"visible\":" << (sl.visible ? "true" : "false") << ","
		    << "\"entries\":[";
		for (size_t j = 0; j < sl.entries.size(); ++j) {
			const auto &e = sl.entries[j];
			if (j > 0)
				oss << ",";
			oss << "{"
			    << "\"id\":\"" << sm_template_json_escape(e.id) << "\","
			    << "\"label_override\":\"" << sm_template_json_escape(e.label_override) << "\","
			    << "\"values\":{";
			for (size_t k = 0; k < e.values.size(); ++k) {
				if (k > 0)
					oss << ",";
				oss << "\"" << sm_template_json_escape(e.values[k].first) << "\":\""
				    << sm_template_json_escape(e.values[k].second) << "\"";
			}
			oss << "},\"links\":[";
			for (size_t k = 0; k < e.links.size(); ++k) {
				if (k > 0)
					oss << ",";
				oss << "{"
				    << "\"target_slot_key\":\"" << sm_template_json_escape(e.links[k].target_slot_key)
				    << "\","
				    << "\"target_entry_id\":\"" << sm_template_json_escape(e.links[k].target_entry_id)
				    << "\"}";
			}
			oss << "]}";
		}
		oss << "]}";
	}
	oss << "]}";
	return oss.str();
}

bool sm_template_data_from_json(const std::string &json, sm_template_data_t *out_data)
{
	if (!out_data)
		return false;
	size_t pos = 0;
	return parse_template_data_at(json, pos, out_data);
}

std::string sm_template_build_js_event_json(uint64_t revision, const std::string &template_id,
					    const std::string &item_id, bool active, bool in_program,
					    const sm_overlay_template_def_t *tpl_def,
					    const sm_template_data_t &effective_data,
					    const std::vector<std::pair<std::string, std::string>> &resolved_options)
{
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "{"
	    << "\"revision\":" << revision << ","
	    << "\"templateId\":\"" << sm_template_json_escape(template_id) << "\","
	    << "\"itemId\":\"" << sm_template_json_escape(item_id) << "\","
	    << "\"active\":" << (active ? "true" : "false") << ","
	    << "\"inProgram\":" << (in_program ? "true" : "false") << ","
	    << "\"linksEnabled\":" << (effective_data.links_enabled ? "true" : "false") << ","
	    << "\"options\":{";
	for (size_t i = 0; i < resolved_options.size(); ++i) {
		if (i > 0)
			oss << ",";
		oss << "\"" << sm_template_json_escape(resolved_options[i].first) << "\":\""
		    << sm_template_json_escape(resolved_options[i].second) << "\"";
	}
	oss << "},\"slots\":{";

	// Emit every slot defined in the template schema PLUS any extra slot present in effective_data
	std::vector<std::string> slot_keys;
	std::unordered_set<std::string> seen;
	if (tpl_def) {
		for (const auto &sd : tpl_def->slot_list) {
			if (!sd.key.empty() && seen.insert(sd.key).second)
				slot_keys.push_back(sd.key);
		}
	}
	for (const auto &sd : effective_data.slot_list) {
		if (!sd.slot_key.empty() && seen.insert(sd.slot_key).second)
			slot_keys.push_back(sd.slot_key);
	}

	for (size_t i = 0; i < slot_keys.size(); ++i) {
		const std::string &skey = slot_keys[i];
		if (i > 0)
			oss << ",";

		const sm_template_slot_def_t *slot_def = nullptr;
		if (tpl_def) {
			for (const auto &sd : tpl_def->slot_list) {
				if (sd.key == skey) {
					slot_def = &sd;
					break;
				}
			}
		}

		const sm_template_slot_data_t *slot_data = find_slot_const(effective_data, skey);
		const sm_template_entry_t *active_entry =
			(slot_data && !slot_data->active_entry_id.empty())
				? find_entry_const(*slot_data, slot_data->active_entry_id)
				: nullptr;
		const bool is_visible = (active && slot_data && slot_data->visible && active_entry != nullptr);

		oss << "\"" << sm_template_json_escape(skey) << "\":{"
		    << "\"visible\":" << (is_visible ? "true" : "false") << ","
		    << "\"entryId\":\"" << sm_template_json_escape(active_entry ? active_entry->id : "") << "\","
		    << "\"label\":\""
		    << sm_template_json_escape(active_entry ? sm_template_format_entry_label(slot_def, *active_entry)
							    : "")
		    << "\","
		    << "\"values\":{";

		if (active_entry) {
			std::vector<std::pair<std::string, std::string>> emitted_vals;
			if (slot_def) {
				for (const auto &sf : slot_def->subfields) {
					const std::string v =
						sm_template_entry_get_value(*active_entry, sf.key, sf.default_value);
					set_or_append_kv(&emitted_vals, sf.key, v);
				}
			}
			for (const auto &kv : active_entry->values)
				set_or_append_kv(&emitted_vals, kv.first, kv.second);

			for (size_t j = 0; j < emitted_vals.size(); ++j) {
				if (j > 0)
					oss << ",";
				oss << "\"" << sm_template_json_escape(emitted_vals[j].first) << "\":\""
				    << sm_template_json_escape(emitted_vals[j].second) << "\"";
			}
		}
		oss << "}}";
	}

	oss << "}}";
	return oss.str();
}

std::string sm_template_data_signature(const sm_template_data_t &data)
{
	std::ostringstream oss;
	oss << (data.links_enabled ? '1' : '0') << '|' << static_cast<int>(data.start_behavior) << '|'
	    << data.start_delay_ms << '|' << data.auto_hide_sec << '|' << (data.override_hide_on_stop ? '1' : '0')
	    << (data.hide_on_stop ? '1' : '0') << '|';
	for (const auto &ov : data.option_values)
		oss << ov.first << '=' << ov.second << ',';
	oss << '|';
	for (const auto &sl : data.slot_list) {
		oss << sl.slot_key << '=' << sl.active_entry_id << ':' << (sl.visible ? '1' : '0') << '[';
		for (const auto &e : sl.entries) {
			oss << e.id << '(' << e.label_override << ';';
			for (const auto &kv : e.values)
				oss << kv.first << '=' << kv.second << ',';
			oss << 'L';
			for (const auto &lk : e.links)
				oss << lk.target_slot_key << ':' << lk.target_entry_id << ',';
			oss << ')';
		}
		oss << "];";
	}
	return oss.str();
}

namespace {

std::string csv_escape_field(const std::string &s)
{
	const bool needs_quote = (s.find_first_of(",;\"\r\n\t") != std::string::npos);
	if (!needs_quote)
		return s;
	std::string out = "\"";
	for (char ch : s) {
		if (ch == '"')
			out += "\"\"";
		else
			out.push_back(ch);
	}
	out.push_back('"');
	return out;
}

std::vector<std::string> parse_csv_line(const std::string &line, char delim)
{
	std::vector<std::string> cols;
	std::string cur;
	bool in_quotes = false;
	for (size_t i = 0; i < line.size(); ++i) {
		const char ch = line[i];
		if (in_quotes) {
			if (ch == '"') {
				if (i + 1 < line.size() && line[i + 1] == '"') {
					cur.push_back('"');
					++i;
				} else {
					in_quotes = false;
				}
			} else {
				cur.push_back(ch);
			}
		} else {
			if (ch == '"') {
				in_quotes = true;
			} else if (ch == delim) {
				cols.push_back(cur);
				cur.clear();
			} else if (ch != '\r') {
				cur.push_back(ch);
			}
		}
	}
	cols.push_back(cur);
	return cols;
}

char detect_csv_delimiter(const std::string &first_line)
{
	size_t tabs = 0, semis = 0, commas = 0;
	bool in_q = false;
	for (char ch : first_line) {
		if (ch == '"')
			in_q = !in_q;
		else if (!in_q) {
			if (ch == '\t')
				++tabs;
			else if (ch == ';')
				++semis;
			else if (ch == ',')
				++commas;
		}
	}
	if (tabs >= semis && tabs >= commas && tabs > 0)
		return '\t';
	if (semis > commas)
		return ';';
	return ',';
}

} // namespace

std::string sm_template_export_csv(const sm_overlay_template_def_t &tpl_def, const sm_template_data_t &data)
{
	size_t max_subfields = 0;
	for (const auto &sd : tpl_def.slot_list)
		max_subfields = std::max(max_subfields, sd.subfields.size());

	std::ostringstream oss;
	oss << "slot,label";
	for (size_t i = 0; i < max_subfields; ++i)
		oss << ",field" << (i + 1);
	oss << "\n";

	for (const auto &sdef : tpl_def.slot_list) {
		const sm_template_slot_data_t *sdata = find_slot_const(data, sdef.key);
		if (!sdata)
			continue;
		for (const auto &e : sdata->entries) {
			oss << csv_escape_field(sdef.key) << "," << csv_escape_field(e.label_override);
			for (size_t i = 0; i < max_subfields; ++i) {
				std::string val;
				if (i < sdef.subfields.size())
					val = sm_template_entry_get_value(e, sdef.subfields[i].key);
				oss << "," << csv_escape_field(val);
			}
			oss << "\n";
		}
	}
	return oss.str();
}

int sm_template_import_csv(const sm_overlay_template_def_t &tpl_def, const std::string &csv_text,
			   sm_template_data_t *in_out_data, bool auto_link_rows)
{
	if (!in_out_data || csv_text.empty() || tpl_def.slot_list.empty())
		return 0;

	std::istringstream iss(csv_text);
	std::string line;
	char delim = ',';
	bool first_non_empty = true;
	int imported = 0;
	int seq = 0;

	while (std::getline(iss, line)) {
		// Strip UTF-8 BOM if present on first line
		if (first_non_empty && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
		    static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
			line.erase(0, 3);
		}
		std::string trimmed = line;
		while (!trimmed.empty() &&
		       (trimmed.back() == '\r' || trimmed.back() == '\n' || trimmed.back() == ' ')) {
			trimmed.pop_back();
		}
		if (trimmed.empty())
			continue;
		if (first_non_empty) {
			delim = detect_csv_delimiter(trimmed);
			first_non_empty = false;
			const auto hdr = parse_csv_line(trimmed, delim);
			if (!hdr.empty()) {
				std::string h0 = hdr[0];
				std::transform(h0.begin(), h0.end(), h0.begin(),
					       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (h0 == "slot" || h0 == "slot_key" || h0 == "campo")
					continue;
			}
		}

		const auto cols = parse_csv_line(trimmed, delim);
		if (cols.size() < 2)
			continue;

		const std::string &slot_key = cols[0];
		const sm_template_slot_def_t *sdef = nullptr;
		for (const auto &sd : tpl_def.slot_list) {
			if (sd.key == slot_key) {
				sdef = &sd;
				break;
			}
		}
		if (!sdef)
			continue;

		sm_template_entry_t entry;
		entry.id = "csv_" + std::to_string(++seq) + "_" + std::to_string(imported + 1);
		entry.label_override = cols[1];
		bool any_value = !entry.label_override.empty();
		for (size_t i = 0; i < sdef->subfields.size(); ++i) {
			const size_t col_idx = i + 2;
			const std::string val = (col_idx < cols.size()) ? cols[col_idx] : sdef->subfields[i].default_value;
			if (!val.empty())
				any_value = true;
			sm_template_entry_set_value(&entry, sdef->subfields[i].key, val);
		}
		if (!any_value)
			continue;

		sm_template_slot_data_t *sdata = find_slot_mut(in_out_data, sdef->key);
		if (!sdata) {
			in_out_data->slot_list.push_back(sm_template_slot_data_t{sdef->key, {}, "", false});
			sdata = &in_out_data->slot_list.back();
		}
		const std::string eid = entry.id;
		sdata->entries.push_back(std::move(entry));
		if (auto_link_rows)
			sm_template_auto_link_new_entry(in_out_data, sdef->key, eid);
		++imported;
	}
	return imported;
}

namespace {

bool write_html_atomic(const std::filesystem::path &target, const std::string &content, std::string *out_error)
{
	std::error_code ec;
	if (target.has_parent_path())
		std::filesystem::create_directories(target.parent_path(), ec);

	const std::filesystem::path tmp =
		std::filesystem::path(target.native() + std::filesystem::path(".tmp").native());
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) {
			if (out_error)
				*out_error = "Failed to open temporary template file for writing";
			return false;
		}
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
		out.flush();
		if (!out.good()) {
			out.close();
			std::filesystem::remove(tmp, ec);
			if (out_error)
				*out_error = "Failed while writing template HTML";
			return false;
		}
	}
	std::filesystem::rename(tmp, target, ec);
	if (ec) {
		ec.clear();
		std::filesystem::copy_file(tmp, target, std::filesystem::copy_options::overwrite_existing, ec);
		std::error_code rm_ec;
		std::filesystem::remove(tmp, rm_ec);
		if (ec) {
			if (out_error)
				*out_error = "Failed to commit template HTML file";
			return false;
		}
	}
	return true;
}

bool is_valid_html_extension(const std::filesystem::path &p)
{
	const std::string ext = to_lower_ascii(path_to_utf8(p.extension()));
	return ext == ".html" || ext == ".htm";
}

bool id_exists_in(const std::vector<sm_overlay_template_def_t> &list, const std::string &id)
{
	return std::any_of(list.begin(), list.end(), [&](const sm_overlay_template_def_t &t) { return t.id == id; });
}

std::string make_unique_custom_id(const std::string &base_raw, const std::vector<sm_overlay_template_def_t> &builtins,
				  const std::vector<sm_overlay_template_def_t> &user_templates)
{
	std::string base = sm_template_sanitize_id(base_raw);
	if (base.empty())
		base = "custom_template";
	if (base.rfind("custom_", 0) != 0 && id_exists_in(builtins, base))
		base = sm_template_sanitize_id("custom_" + base);
	if (base.empty())
		base = "custom_template";

	if (!id_exists_in(builtins, base) && !id_exists_in(user_templates, base))
		return base;

	for (int i = 1; i <= 9999; ++i) {
		const std::string suffix = "_" + std::to_string(i);
		std::string trimmed = base;
		if (trimmed.size() + suffix.size() > 64)
			trimmed.resize(64 - suffix.size());
		const std::string candidate = trimmed + suffix;
		if (!id_exists_in(builtins, candidate) && !id_exists_in(user_templates, candidate))
			return candidate;
	}
	return "custom_tpl_fallback";
}

bool find_manifest_json_span(const std::string &html, size_t *out_json_start, size_t *out_json_end,
			     std::string *out_error)
{
	const std::string lower = to_lower_ascii(html);
	size_t search_pos = 0;
	while (search_pos < lower.size()) {
		const size_t script_pos = lower.find("<script", search_pos);
		if (script_pos == std::string::npos)
			break;
		const size_t open_end = lower.find('>', script_pos);
		if (open_end == std::string::npos)
			break;
		const std::string open_tag = lower.substr(script_pos, open_end - script_pos + 1);
		if (open_tag.find("sm-template-manifest") != std::string::npos) {
			const size_t close_pos = lower.find("</script", open_end + 1);
			if (close_pos == std::string::npos) {
				if (out_error)
					*out_error = "Unclosed <script id=\"sm-template-manifest\"> tag";
				return false;
			}
			*out_json_start = open_end + 1;
			*out_json_end = close_pos;
			return true;
		}
		search_pos = open_end + 1;
	}
	if (out_error)
		*out_error = "No <script id=\"sm-template-manifest\"> found in HTML";
	return false;
}

} // namespace

std::string sm_template_sanitize_id(const std::string &raw_id)
{
	std::string out;
	out.reserve(std::min<size_t>(raw_id.size(), 64));
	bool prev_underscore = true;
	for (unsigned char ch : raw_id) {
		if (std::isalnum(ch)) {
			out.push_back(static_cast<char>(std::tolower(ch)));
			prev_underscore = false;
		} else if (ch == '_' || ch == '-' || ch == ' ' || ch == '.' || ch == '/' || ch == '\\') {
			if (!prev_underscore && !out.empty()) {
				out.push_back('_');
				prev_underscore = true;
			}
		}
		if (out.size() >= 64)
			break;
	}
	while (!out.empty() && out.back() == '_')
		out.pop_back();
	if (out == "con" || out == "prn" || out == "aux" || out == "nul")
		out = "tpl_" + out;
	return out;
}

bool sm_template_is_path_inside_dir(const std::string &file_path_utf8, const std::string &dir_utf8)
{
	if (file_path_utf8.empty() || dir_utf8.empty())
		return false;

	std::error_code ec;
	std::filesystem::path f_canon = std::filesystem::weakly_canonical(path_from_utf8(file_path_utf8), ec);
	if (ec) {
		ec.clear();
		f_canon = path_from_utf8(file_path_utf8).lexically_normal();
	}
	std::filesystem::path d_canon = std::filesystem::weakly_canonical(path_from_utf8(dir_utf8), ec);
	if (ec) {
		ec.clear();
		d_canon = path_from_utf8(dir_utf8).lexically_normal();
	}

	std::vector<std::string> f_parts;
	for (const auto &part : f_canon) {
		std::string s = path_to_utf8(part);
		if (!s.empty() && s != "." && s != "\\" && s != "/")
			f_parts.push_back(std::move(s));
	}
	std::vector<std::string> d_parts;
	for (const auto &part : d_canon) {
		std::string s = path_to_utf8(part);
		if (!s.empty() && s != "." && s != "\\" && s != "/")
			d_parts.push_back(std::move(s));
	}
	if (d_parts.empty() || f_parts.size() <= d_parts.size())
		return false;

	auto eq_part = [](const std::string &a, const std::string &b) {
#if defined(_WIN32)
		return to_lower_ascii(a) == to_lower_ascii(b);
#else
		return a == b;
#endif
	};
	if (f_canon.root_name() != d_canon.root_name()) {
#if defined(_WIN32)
		if (to_lower_ascii(path_to_utf8(f_canon.root_name())) !=
		    to_lower_ascii(path_to_utf8(d_canon.root_name())))
			return false;
#else
		return false;
#endif
	}
	for (size_t i = 0; i < d_parts.size(); ++i) {
		if (!eq_part(f_parts[i], d_parts[i]))
			return false;
	}
	return true;
}

bool sm_template_rewrite_manifest_identity(const std::string &html, const std::string &new_id,
					   const std::string &new_name, std::string *out_html,
					   std::string *out_error)
{
	if (!out_html)
		return false;
	size_t json_start = 0;
	size_t json_end = 0;
	if (!find_manifest_json_span(html, &json_start, &json_end, out_error))
		return false;

	const std::string json_raw = html.substr(json_start, json_end - json_start);
	size_t pos = 0;
	skip_ws(json_raw, pos);
	if (pos >= json_raw.size() || json_raw[pos] != '{') {
		if (out_error)
			*out_error = "Manifest block is not a JSON object";
		return false;
	}
	const size_t open_brace_pos = pos;
	++pos;
	skip_ws(json_raw, pos);

	struct replacement_t {
		size_t start = 0;
		size_t end = 0;
		std::string text;
	};
	std::vector<replacement_t> edits;
	bool found_id = false;
	bool found_name = false;
	bool empty_obj = (pos < json_raw.size() && json_raw[pos] == '}');

	if (!empty_obj) {
		while (pos < json_raw.size()) {
			std::string key;
			if (!parse_json_string(json_raw, pos, &key)) {
				if (out_error)
					*out_error = "Malformed JSON key in sm-template-manifest";
				return false;
			}
			skip_ws(json_raw, pos);
			if (pos >= json_raw.size() || json_raw[pos] != ':') {
				if (out_error)
					*out_error = "Malformed JSON separator in sm-template-manifest";
				return false;
			}
			++pos;
			skip_ws(json_raw, pos);
			if (pos >= json_raw.size()) {
				if (out_error)
					*out_error = "Unexpected end of sm-template-manifest";
				return false;
			}
			const size_t val_start = pos;
			if (!skip_json_value(json_raw, pos)) {
				if (out_error)
					*out_error = "Malformed JSON value in sm-template-manifest";
				return false;
			}
			const size_t val_end = pos;

			if (key == "id" && !new_id.empty()) {
				found_id = true;
				edits.push_back({val_start, val_end, "\"" + sm_template_json_escape(new_id) + "\""});
			} else if (key == "name" && !new_name.empty()) {
				found_name = true;
				edits.push_back({val_start, val_end, "\"" + sm_template_json_escape(new_name) + "\""});
			}

			skip_ws(json_raw, pos);
			if (pos < json_raw.size() && json_raw[pos] == ',') {
				++pos;
				continue;
			}
			if (pos < json_raw.size() && json_raw[pos] == '}') {
				++pos;
				break;
			}
			if (out_error)
				*out_error = "Malformed JSON structure in sm-template-manifest";
			return false;
		}
	}

	std::string insert_prefix;
	if (!new_id.empty() && !found_id)
		insert_prefix += "\n  \"id\": \"" + sm_template_json_escape(new_id) + "\"" + (empty_obj ? "" : ",");
	if (!new_name.empty() && !found_name) {
		const bool need_comma = !(empty_obj && insert_prefix.empty());
		insert_prefix += "\n  \"name\": \"" + sm_template_json_escape(new_name) + "\"" +
				 (need_comma && empty_obj ? "" : (empty_obj ? "" : ","));
	}
	if (!insert_prefix.empty()) {
		if (empty_obj && !new_id.empty() && !found_id && !new_name.empty() && !found_name) {
			insert_prefix = "\n  \"id\": \"" + sm_template_json_escape(new_id) + "\",\n  \"name\": \"" +
					sm_template_json_escape(new_name) + "\"\n";
		}
		edits.push_back({open_brace_pos + 1, open_brace_pos + 1, insert_prefix});
	}

	std::sort(edits.begin(), edits.end(), [](const replacement_t &a, const replacement_t &b) {
		if (a.start != b.start)
			return a.start > b.start;
		return a.end > b.end;
	});

	std::string updated_json = json_raw;
	for (const auto &ed : edits)
		updated_json.replace(ed.start, ed.end - ed.start, ed.text);

	std::string candidate_html = html;
	candidate_html.replace(json_start, json_end - json_start, updated_json);

	sm_overlay_template_def_t check_def;
	if (!sm_template_parse_manifest_from_html(candidate_html, &check_def, out_error))
		return false;

	*out_html = std::move(candidate_html);
	return true;
}

bool sm_template_read_source_html(const std::vector<sm_overlay_template_def_t> &registry,
				  const std::string &template_id, std::string *out_html,
				  sm_overlay_template_def_t *out_def, std::string *out_error)
{
	if (!out_html || template_id.empty()) {
		if (out_error)
			*out_error = "Template ID is empty";
		return false;
	}
	const sm_overlay_template_def_t *def = sm_template_find_by_id(registry, template_id);
	if (!def) {
		if (out_error)
			*out_error = "Template not found in registry";
		return false;
	}
	if (def->html_path.empty()) {
		if (out_error)
			*out_error = "Template has no associated HTML path";
		return false;
	}
	std::ifstream in(path_from_utf8(def->html_path), std::ios::binary);
	if (!in.is_open()) {
		if (out_error)
			*out_error = "Unable to open template HTML file";
		return false;
	}
	std::ostringstream buf;
	buf << in.rdbuf();
	std::string content = buf.str();
	if (content.size() > SM_TEMPLATE_MAX_HTML_BYTES) {
		if (out_error)
			*out_error = "Template HTML exceeds 5 MiB limit";
		return false;
	}
	*out_html = std::move(content);
	if (out_def)
		*out_def = *def;
	return true;
}

sm_template_save_result_t sm_template_save_custom_html(const std::string &user_templates_dir_utf8,
						       const std::string &builtins_dir_utf8,
						       const std::vector<sm_overlay_template_def_t> &builtins,
						       std::vector<sm_overlay_template_def_t> *in_out_user_templates,
						       const std::string &target_id, const std::string &html_content,
						       bool overwrite_existing)
{
	sm_template_save_result_t res;
	if (!in_out_user_templates || user_templates_dir_utf8.empty()) {
		res.error = "Invalid template store directory";
		return res;
	}
	if (html_content.empty()) {
		res.error = "Template HTML is empty";
		return res;
	}
	if (html_content.size() > SM_TEMPLATE_MAX_HTML_BYTES) {
		res.error = "Template HTML exceeds 5 MiB limit";
		return res;
	}

	sm_overlay_template_def_t parsed;
	std::string parse_err;
	if (!sm_template_parse_manifest_from_html(html_content, &parsed, &parse_err)) {
		res.error = parse_err.empty() ? "Invalid sm-template-manifest" : parse_err;
		return res;
	}

	const std::string raw_req_id = target_id.empty() ? parsed.id : target_id;
	std::string sanitized_req = sm_template_sanitize_id(raw_req_id);
	const bool matches_builtin =
		(!raw_req_id.empty() && id_exists_in(builtins, raw_req_id)) ||
		(!sanitized_req.empty() && id_exists_in(builtins, sanitized_req)) ||
		(!parsed.id.empty() && id_exists_in(builtins, parsed.id));

	std::string final_id;
	size_t existing_idx = in_out_user_templates->size();
	if (matches_builtin || sanitized_req.empty()) {
		res.cloned_from_builtin = matches_builtin;
		const std::string seed = sanitized_req.empty() ? parsed.name : sanitized_req;
		final_id = make_unique_custom_id(matches_builtin ? ("custom_" + seed) : seed, builtins,
						 *in_out_user_templates);
	} else {
		for (size_t i = 0; i < in_out_user_templates->size(); ++i) {
			if ((*in_out_user_templates)[i].id == raw_req_id ||
			    (*in_out_user_templates)[i].id == sanitized_req) {
				existing_idx = i;
				break;
			}
		}
		if (existing_idx < in_out_user_templates->size()) {
			if (!overwrite_existing) {
				res.error = "Template ID already exists";
				return res;
			}
			final_id = (*in_out_user_templates)[existing_idx].id;
		} else {
			final_id = sanitized_req;
		}
	}

	std::string final_html = html_content;
	if (parsed.id != final_id) {
		std::string rw_err;
		if (!sm_template_rewrite_manifest_identity(html_content, final_id, "", &final_html, &rw_err)) {
			res.error = rw_err.empty() ? "Failed to update template ID in manifest" : rw_err;
			return res;
		}
		if (!sm_template_parse_manifest_from_html(final_html, &parsed, &parse_err)) {
			res.error = parse_err;
			return res;
		}
	}

	std::string dest_path;
	if (existing_idx < in_out_user_templates->size()) {
		const std::string &cur_path = (*in_out_user_templates)[existing_idx].html_path;
		if (!cur_path.empty() && is_valid_html_extension(path_from_utf8(cur_path)) &&
		    !sm_template_is_path_inside_dir(cur_path, builtins_dir_utf8)) {
			dest_path = cur_path;
		}
	}
	if (dest_path.empty()) {
		const std::string file_stem = sm_template_sanitize_id(final_id);
		const std::string safe_name = file_stem.empty() ? "custom_template" : file_stem;
		dest_path = path_to_utf8(path_from_utf8(user_templates_dir_utf8) / path_from_utf8(safe_name + ".html"));
	}

	if (sm_template_is_path_inside_dir(dest_path, builtins_dir_utf8)) {
		res.error = "Refusing to write inside built-in templates directory";
		return res;
	}

	std::string write_err;
	if (!write_html_atomic(path_from_utf8(dest_path), final_html, &write_err)) {
		res.error = write_err;
		return res;
	}

	parsed.id = final_id;
	parsed.html_path = dest_path;
	parsed.is_builtin = false;
	if (parsed.name.empty())
		parsed.name = final_id;

	if (existing_idx < in_out_user_templates->size()) {
		(*in_out_user_templates)[existing_idx] = parsed;
		res.created = false;
	} else {
		in_out_user_templates->push_back(parsed);
		res.created = true;
	}
	res.def = std::move(parsed);
	res.ok = true;
	return res;
}

sm_template_save_result_t sm_template_duplicate_to_custom(
	const std::string &user_templates_dir_utf8, const std::string &builtins_dir_utf8,
	const std::vector<sm_overlay_template_def_t> &builtins,
	std::vector<sm_overlay_template_def_t> *in_out_user_templates, const std::string &source_template_id,
	const std::string &requested_new_id, const std::string &requested_new_name)
{
	sm_template_save_result_t res;
	if (!in_out_user_templates || source_template_id.empty()) {
		res.error = "Source template ID is empty";
		return res;
	}

	const auto merged = sm_template_merge_registry(builtins, *in_out_user_templates);
	std::string src_html;
	sm_overlay_template_def_t src_def;
	std::string read_err;
	if (!sm_template_read_source_html(merged, source_template_id, &src_html, &src_def, &read_err)) {
		res.error = read_err;
		return res;
	}

	const std::string id_seed =
		requested_new_id.empty() ? ("custom_" + src_def.id) : requested_new_id;
	const std::string final_id = make_unique_custom_id(id_seed, builtins, *in_out_user_templates);
	const std::string final_name =
		requested_new_name.empty() ? (src_def.name + " (Custom)") : requested_new_name;

	std::string rewritten_html;
	std::string rw_err;
	if (!sm_template_rewrite_manifest_identity(src_html, final_id, final_name, &rewritten_html, &rw_err)) {
		res.error = rw_err;
		return res;
	}

	res = sm_template_save_custom_html(user_templates_dir_utf8, builtins_dir_utf8, builtins,
					   in_out_user_templates, final_id, rewritten_html, false);
	if (res.ok)
		res.cloned_from_builtin = src_def.is_builtin;
	return res;
}

bool sm_template_delete_custom(const std::string &user_templates_dir_utf8,
			       std::vector<sm_overlay_template_def_t> *in_out_user_templates,
			       const std::string &template_id, bool delete_managed_file, bool *out_deleted_file,
			       std::string *out_error)
{
	if (out_deleted_file)
		*out_deleted_file = false;
	if (!in_out_user_templates || template_id.empty()) {
		if (out_error)
			*out_error = "Template ID is empty";
		return false;
	}

	auto it = std::find_if(in_out_user_templates->begin(), in_out_user_templates->end(),
			       [&](const sm_overlay_template_def_t &t) { return t.id == template_id; });
	if (it == in_out_user_templates->end()) {
		if (out_error)
			*out_error = "Custom template not found";
		return false;
	}
	if (it->is_builtin) {
		if (out_error)
			*out_error = "Built-in templates cannot be deleted";
		return false;
	}

	const std::string html_path = it->html_path;
	in_out_user_templates->erase(it);

	if (delete_managed_file && !html_path.empty() && !user_templates_dir_utf8.empty() &&
	    sm_template_is_path_inside_dir(html_path, user_templates_dir_utf8)) {
		std::error_code ec;
		if (std::filesystem::remove(path_from_utf8(html_path), ec) && out_deleted_file)
			*out_deleted_file = true;
	}
	return true;
}

} // namespace sm
