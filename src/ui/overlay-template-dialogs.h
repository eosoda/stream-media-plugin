/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "overlay/overlay-template.h"
#include "settings/settings.h"

#include <functional>
#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QDialog>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QVBoxLayout;

namespace sm {

// Reusable dynamic editor for Template Overlay data (slots, entries, optional bidirectional links,
// visual option overrides, and playback start/stop behavior). Used by both Source Profile and Item Dialog.
class sm_template_data_editor_widget_t : public QWidget {
public:
	explicit sm_template_data_editor_widget_t(bool is_source_level, QWidget *parent = nullptr);

	void set_template_and_data(const sm_overlay_template_def_t *tpl_def, const sm_template_data_t &data);
	sm_template_data_t collect_data() const;
	void set_advanced_collapsed(bool collapsed);
	void set_video_start_delay_visible(bool visible);

private:
	void rebuild_slots_ui();
	void rebuild_options_ui();
	void refresh_slot_list(const std::string &slot_key, int select_row = -1);
	void open_entry_editor(const std::string &slot_key, int edit_index);
	void update_behavior_controls_enabled();

	bool is_source_level_ = false;
	sm_overlay_template_def_t tpl_def_;
	bool has_tpl_def_ = false;
	sm_template_data_t data_;

	// Linking & CSV toolbar
	QWidget *links_bar_ = nullptr;
	QWidget *links_row_ = nullptr;
	QWidget *csv_row_ = nullptr;
	QPushButton *link_by_order_btn_ = nullptr;
	QPushButton *edit_pairs_btn_ = nullptr;
	QPushButton *clear_links_btn_ = nullptr;
	QCheckBox *auto_link_check_ = nullptr;

	QComboBox *start_behavior_combo_ = nullptr;
	QLabel *start_delay_label_ = nullptr;
	QWidget *start_delay_row_ = nullptr;
	QCheckBox *delay_inherit_check_ = nullptr;
	QDoubleSpinBox *start_delay_spin_ = nullptr;
	QCheckBox *auto_hide_inherit_check_ = nullptr;
	QSpinBox *auto_hide_spin_ = nullptr;
	QCheckBox *hide_on_stop_inherit_check_ = nullptr;
	QCheckBox *hide_on_stop_check_ = nullptr;
	QCheckBox *links_enabled_check_ = nullptr;

	QPushButton *adv_toggle_btn_ = nullptr;
	QWidget *adv_container_ = nullptr;
	QGroupBox *beh_group_ = nullptr;

	QWidget *slots_container_ = nullptr;
	QVBoxLayout *slots_layout_ = nullptr;
	struct slot_ui_t {
		std::string slot_key;
		QListWidget *list = nullptr;
		QPushButton *edit_btn = nullptr;
		QPushButton *arm_btn = nullptr;
		QPushButton *up_btn = nullptr;
		QPushButton *down_btn = nullptr;
		QPushButton *del_btn = nullptr;
	};
	std::vector<slot_ui_t> slot_uis_;

	QGroupBox *options_group_ = nullptr;
	QVBoxLayout *options_layout_ = nullptr;
	struct option_ui_t {
		std::string key;
		sm_template_field_type_t type = sm_template_field_type_t::Text;
		QLineEdit *line_edit = nullptr;
		QComboBox *combo = nullptr;
		QCheckBox *check = nullptr;
		QPushButton *color_btn = nullptr;
	};
	std::vector<option_ui_t> option_uis_;
};

// Opens the reusable dialog to add or edit a single entry within a template slot.
bool sm_open_template_entry_editor_dialog(const sm_overlay_template_def_t &tpl_def,
					  const std::string &slot_key,
					  const sm_template_entry_t &initial_entry,
					  const sm_template_data_t &all_data,
					  sm_template_entry_t *out_entry,
					  std::vector<std::pair<std::string, std::string>> *out_links = nullptr,
					  QWidget *parent = nullptr);

// Opens the offline-first StreamMedia Template Studio web app in the user's default browser.
// Optionally pre-loads an existing templateId (?template=...) or opens the New Preset picker (?mode=new).
bool sm_open_template_studio(QWidget *parent = nullptr, const std::string &template_id = "",
			     bool create_new = false);

// Global Overlay Template Manager dialog: register HTML templates (auto-reading sm-template-manifest),
// clone built-ins/customs, edit/override slot schemas, reload manifests, and open browser previews.
class sm_overlay_templates_dialog_t : public QDialog {
public:
	explicit sm_overlay_templates_dialog_t(QWidget *parent = nullptr);

	std::string selected_template_id() const { return selected_id_; }

private:
	void reload_registry(const std::string &select_id = "");
	void load_selected_into_editor();
	void save_current_custom_template();
	void register_html_template();
	void clone_selected_template();
	void reload_selected_manifest();
	void open_selected_preview();
	void remove_selected_template();
	void add_or_edit_slot(int edit_index);

	std::vector<sm_overlay_template_def_t> registry_;
	std::string selected_id_;
	int current_row_ = -1;
	sm_overlay_template_def_t editing_def_;
	bool editing_is_custom_ = false;

	QListWidget *tpl_list_ = nullptr;
	QPushButton *register_btn_ = nullptr;
	QPushButton *clone_btn_ = nullptr;
	QPushButton *reload_manifest_btn_ = nullptr;
	QPushButton *preview_btn_ = nullptr;
	QPushButton *remove_btn_ = nullptr;
	QPushButton *create_studio_btn_ = nullptr;
	QPushButton *edit_studio_btn_ = nullptr;

	QLabel *badge_lbl_ = nullptr;
	QLineEdit *name_edit_ = nullptr;
	QLineEdit *path_edit_ = nullptr;
	QPushButton *browse_path_btn_ = nullptr;
	QPlainTextEdit *desc_edit_ = nullptr;
	QListWidget *slots_list_ = nullptr;
	QPushButton *add_slot_btn_ = nullptr;
	QPushButton *edit_slot_btn_ = nullptr;
	QPushButton *del_slot_btn_ = nullptr;
	QPushButton *save_tpl_btn_ = nullptr;
};

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
