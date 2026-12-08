/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sm {

inline constexpr const char *SM_BUILTIN_NEWS_GC_TEMPLATE_ID = "builtin_news_gc_lower_third";
inline constexpr const char *SM_BUILTIN_NEWS_GC_REL_PATH = "templates/news-gc-lower-third.html";
inline constexpr int SM_TPL_DEFAULT_START_DELAY_MS = 1000;

enum class sm_overlay_mode_t : int {
	SM_OVERLAY_MODE_TEMPLATE = 0, // Default: Overlay Template (Lower Third / GC)
	SM_OVERLAY_MODE_BROWSER = 1,  // Free Browser Source (URL / Local HTML)
};

enum class sm_item_overlay_mode_t : int {
	SM_ITEM_OVERLAY_INHERIT = 0,  // Inherit Source's overlay mode/template (item supplies its own data)
	SM_ITEM_OVERLAY_TEMPLATE = 1, // Override with another Overlay Template
	SM_ITEM_OVERLAY_BROWSER = 2,  // Override with custom Browser Source URL/HTML
	SM_ITEM_OVERLAY_DISABLED = 3, // Disable overlay for this item
};

enum class sm_template_start_behavior_t : int {
	SM_TPL_START_INHERIT = -1,  // (Items) Inherit default behavior from Source/Template
	SM_TPL_START_MANUAL = 0,    // Start hidden, wait for operator click (safe default)
	SM_TPL_START_AUTO_SHOW = 1, // Auto-show pre-selected (or first) entries on playback start
	SM_TPL_START_ON_CUE = 2,    // Auto-show pre-selected (or first) entries at Cue Point
};

enum class sm_template_field_type_t : int {
	Text = 0,
	Color = 1,
	ImageUrl = 2,
	Bool = 3,
	Select = 4,
	Counter = 5,
	Timer = 6,
};

struct sm_template_subfield_def_t {
	std::string key;
	std::string label;
	sm_template_field_type_t type = sm_template_field_type_t::Text;
	std::string placeholder;
	std::string default_value;
	std::vector<std::string> select_options; // "value" or "value|Display Label"
	bool required = false;
};

struct sm_template_slot_def_t {
	std::string key;            // e.g. "entrevistado", "materia"
	std::string label;          // e.g. "Entrevistado", "Título da Matéria"
	std::string display_format; // e.g. "{nome} — {profissao}"
	bool allow_multiple = true;
	bool clearable = true;
	std::vector<sm_template_subfield_def_t> subfields;
};

struct sm_overlay_template_def_t {
	std::string id;
	std::string name;
	std::string description;
	std::string version;
	std::string author;
	std::string html_path;
	bool is_builtin = false;
	sm_template_start_behavior_t default_start_behavior = sm_template_start_behavior_t::SM_TPL_START_MANUAL;
	int default_auto_hide_sec = 0;
	bool default_hide_on_stop = true;
	std::vector<sm_template_slot_def_t> slot_list;
	std::vector<sm_template_subfield_def_t> options; // Visual options (accentColor, align, scale, style...)
};

struct sm_template_entry_link_t {
	std::string target_slot_key;
	std::string target_entry_id;
};

struct sm_template_pair_t {
	std::string slot_a_entry_id;
	std::string slot_b_entry_id;
};

struct sm_template_entry_t {
	std::string id;
	std::string label_override;
	std::vector<std::pair<std::string, std::string>> values; // subfield_key -> value
	std::vector<sm_template_entry_link_t> links;             // optional links to other slots
};

struct sm_template_slot_data_t {
	std::string slot_key;
	std::vector<sm_template_entry_t> entries;
	std::string active_entry_id; // selected / pre-armed entry ID
	bool visible = false;        // currently visible on air
};

struct sm_template_data_t {
	std::vector<sm_template_slot_data_t> slot_list;
	std::vector<std::pair<std::string, std::string>> option_values; // local visual option overrides
	bool links_enabled = true;
	sm_template_start_behavior_t start_behavior = sm_template_start_behavior_t::SM_TPL_START_INHERIT;
	int start_delay_ms = -1; // -1 = inherit from Source (default 1000 ms); 0..60000 ms explicit Program delay
	int auto_hide_sec = -1;  // -1 = inherit from Source/Template; 0 = hold; >0 = auto-hide seconds
	bool override_hide_on_stop = false;
	bool hide_on_stop = true;
};

// Enum conversions
sm_overlay_mode_t sm_overlay_mode_from_int(int value);
const char *sm_overlay_mode_to_string(sm_overlay_mode_t mode);
sm_item_overlay_mode_t sm_item_overlay_mode_from_int(int value);
const char *sm_item_overlay_mode_to_string(sm_item_overlay_mode_t mode);
sm_template_start_behavior_t sm_template_start_behavior_from_int(int value);
const char *sm_template_start_behavior_to_string(sm_template_start_behavior_t behavior);
sm_template_start_behavior_t sm_template_start_behavior_from_string(const std::string &value);
sm_template_field_type_t sm_template_field_type_from_string(const std::string &value);
const char *sm_template_field_type_to_string(sm_template_field_type_t type);

// Manifest parsing & discovery
bool sm_template_parse_manifest_from_html(const std::string &html_content, sm_overlay_template_def_t *out_def,
					  std::string *out_error = nullptr);
bool sm_template_load_from_file(const std::string &html_path_utf8, sm_overlay_template_def_t *out_def,
				std::string *out_error = nullptr);
std::vector<sm_overlay_template_def_t> sm_template_discover_builtins(const std::string &templates_dir_utf8);
void sm_template_localize_builtin(sm_overlay_template_def_t *def);
std::vector<sm_overlay_template_def_t>
sm_template_merge_registry(const std::vector<sm_overlay_template_def_t> &builtins,
			   const std::vector<sm_overlay_template_def_t> &user_templates);
const sm_overlay_template_def_t *sm_template_find_by_id(const std::vector<sm_overlay_template_def_t> &registry,
							const std::string &template_id);

// Entry & slot helpers
std::string sm_template_entry_get_value(const sm_template_entry_t &entry, const std::string &key,
					const std::string &fallback = "");
void sm_template_entry_set_value(sm_template_entry_t *entry, const std::string &key, const std::string &value);
std::string sm_template_format_entry_label(const sm_template_slot_def_t *slot_def, const sm_template_entry_t &entry);
std::vector<sm_template_entry_link_t> sm_template_collect_bidirectional_links(const sm_template_data_t &data,
									      const std::string &slot_key,
									      const std::string &entry_id);
bool sm_template_entry_has_links(const sm_template_data_t &data, const std::string &slot_key,
				 const std::string &entry_id);
bool sm_template_data_has_any_links(const sm_template_data_t &data);
size_t sm_template_data_total_entries(const sm_template_data_t &data);
bool sm_template_data_has_visible_slot(const sm_template_data_t &data);
void sm_template_cleanup_dangling_links(sm_template_data_t *data);
int sm_template_link_by_order(sm_template_data_t *data, const std::string &slot_a, const std::string &slot_b);
void sm_template_clear_all_links(sm_template_data_t *data);
bool sm_template_auto_link_new_entry(sm_template_data_t *data, const std::string &slot_key,
				     const std::string &entry_id);
std::vector<sm_template_pair_t> sm_template_collect_pairs(const sm_template_data_t &data, const std::string &slot_a,
							  const std::string &slot_b);
void sm_template_apply_pairs(sm_template_data_t *data, const std::string &slot_a, const std::string &slot_b,
			     const std::vector<sm_template_pair_t> &pairs);

// Live & pre-arm state transitions
bool sm_template_activate_entry(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				bool respect_links, bool allow_toggle_off);
bool sm_template_arm_entry(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
			   bool respect_links);
bool sm_template_show_armed_or_first(sm_template_data_t *data, bool respect_links);
bool sm_template_clear_slots(sm_template_data_t *data, const std::string &optional_slot_key = "");

// Live interactive widget state helpers (Scoreboard Counter & Live Timer)
struct sm_timer_state_t {
	int base_sec = 0;
	bool running = false;
	bool count_down = false;
	int64_t started_epoch_ms = 0;
};

sm_timer_state_t sm_timer_state_parse(const std::string &raw);
std::string sm_timer_state_format(const sm_timer_state_t &st);
int sm_timer_effective_seconds(const sm_timer_state_t &st, int64_t now_epoch_ms);
std::string sm_timer_format_mmss(int total_seconds);

bool sm_template_adjust_counter(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				  const std::string &field_key, int delta, int min_val = 0, int max_val = 9999,
				  int *out_new_value = nullptr);
bool sm_template_control_timer(sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
				 const std::string &field_key, const std::string &action, int64_t now_epoch_ms,
				 int seconds_arg = 0, const std::string &direction_arg = "",
				 std::string *out_new_raw = nullptr);

// Inheritance resolvers (Item -> Source -> Template Manifest)
std::vector<std::pair<std::string, std::string>>
sm_template_resolve_options(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
			    const sm_template_data_t *item_data);
sm_template_start_behavior_t sm_template_resolve_start_behavior(const sm_overlay_template_def_t *tpl_def,
								const sm_template_data_t *source_data,
								const sm_template_data_t *item_data);
int sm_template_resolve_start_delay_ms(const sm_overlay_template_def_t *tpl_def,
				       const sm_template_data_t *source_data, const sm_template_data_t *item_data);
int sm_template_resolve_auto_hide_sec(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
				      const sm_template_data_t *item_data);
bool sm_template_resolve_hide_on_stop(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t *source_data,
				      const sm_template_data_t *item_data);

struct sm_overlay_stage_decision_t {
	bool show_immediately = false;
	bool browser_visible = false;
	bool arm_delay_timer = false;
	int delay_ms = 0;
	int auto_hide_sec = 0;
};

sm_overlay_stage_decision_t sm_template_decide_stage_overlay(sm_template_start_behavior_t start_behavior, int delay_ms,
							     int auto_hide_sec, bool in_program,
							     bool trigger_stage_enter);

// JSON serialization / deserialization (zero-dependency)
std::string sm_template_json_escape(const std::string &in);
std::string sm_template_def_to_json(const sm_overlay_template_def_t &def);
bool sm_template_def_from_json(const std::string &json, sm_overlay_template_def_t *out_def);
std::string sm_template_defs_to_json_array(const std::vector<sm_overlay_template_def_t> &defs);
bool sm_template_defs_from_json_array(const std::string &json, std::vector<sm_overlay_template_def_t> *out_defs);

std::string sm_template_data_to_json(const sm_template_data_t &data);
bool sm_template_data_from_json(const std::string &json, sm_template_data_t *out_data);

// JS DOM event payload builder ("streammedia:template")
std::string sm_template_build_js_event_json(uint64_t revision, const std::string &template_id,
					    const std::string &item_id, bool active, bool in_program,
					    const sm_overlay_template_def_t *tpl_def,
					    const sm_template_data_t &effective_data,
					    const std::vector<std::pair<std::string, std::string>> &resolved_options);

// Stable UI signature for Dock incremental updates
std::string sm_template_data_signature(const sm_template_data_t &data);

// CSV / TSV import & export for GC entries (standalone-testable).
// Format: slot_key,label_override,field1,field2,... (auto-detects ',' or ';' or '\t').
std::string sm_template_export_csv(const sm_overlay_template_def_t &tpl_def, const sm_template_data_t &data);
int sm_template_import_csv(const sm_overlay_template_def_t &tpl_def, const std::string &csv_text,
			   sm_template_data_t *in_out_data, bool auto_link_rows = false);

// Sandboxed Template File Store (standalone-testable)
inline constexpr size_t SM_TEMPLATE_MAX_HTML_BYTES = 5u * 1024u * 1024u;

struct sm_template_save_result_t {
	bool ok = false;
	std::string error;
	sm_overlay_template_def_t def;
	bool created = false;
	bool cloned_from_builtin = false;
};

std::string sm_template_sanitize_id(const std::string &raw_id);
bool sm_template_is_path_inside_dir(const std::string &file_path_utf8, const std::string &dir_utf8);
bool sm_template_rewrite_manifest_identity(const std::string &html, const std::string &new_id,
					   const std::string &new_name, std::string *out_html,
					   std::string *out_error = nullptr);
bool sm_template_read_source_html(const std::vector<sm_overlay_template_def_t> &registry,
				  const std::string &template_id, std::string *out_html,
				  sm_overlay_template_def_t *out_def = nullptr, std::string *out_error = nullptr);
sm_template_save_result_t sm_template_save_custom_html(const std::string &user_templates_dir_utf8,
						       const std::string &builtins_dir_utf8,
						       const std::vector<sm_overlay_template_def_t> &builtins,
						       std::vector<sm_overlay_template_def_t> *in_out_user_templates,
						       const std::string &target_id, const std::string &html_content,
						       bool overwrite_existing = true);
sm_template_save_result_t sm_template_duplicate_to_custom(
	const std::string &user_templates_dir_utf8, const std::string &builtins_dir_utf8,
	const std::vector<sm_overlay_template_def_t> &builtins,
	std::vector<sm_overlay_template_def_t> *in_out_user_templates, const std::string &source_template_id,
	const std::string &requested_new_id = "", const std::string &requested_new_name = "");
bool sm_template_delete_custom(const std::string &user_templates_dir_utf8,
			       std::vector<sm_overlay_template_def_t> *in_out_user_templates,
			       const std::string &template_id, bool delete_managed_file = true,
			       bool *out_deleted_file = nullptr, std::string *out_error = nullptr);

} // namespace sm
