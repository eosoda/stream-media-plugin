/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"
#include "stream-media.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTimer;
class QWidget;

namespace sm {

class sm_trim_preview_panel_t;
class sm_template_data_editor_widget_t;
class sm_stop_stream_target_picker_t;

using sm_item_nav_cb_t = std::function<bool(int delta, const sm_playlist_item_t &saved_item,
					    sm_playlist_item_t *out_next, bool *out_has_prev, bool *out_has_next)>;

class sm_playlist_item_dialog_t : public QDialog {
public:
	explicit sm_playlist_item_dialog_t(const sm_playlist_item_t &item, QWidget *parent = nullptr,
					   bool has_prev = false, bool has_next = false,
					   sm_item_nav_cb_t on_navigate = {}, int initial_tab = 0,
					   const sm_browser_settings_t &source_browser = {});
	~sm_playlist_item_dialog_t() override;

	void done(int r) override;
	sm_playlist_item_t result_item() const { return item_; }

private:
	int64_t current_trim_in_ms() const;
	int64_t current_trim_out_ms() const;
	int64_t current_cue_remaining_ms() const;
	sm_playlist_item_t build_live_overlay_item_snapshot() const;
#if defined(SM_ENABLE_CUE_PREVIEW)
	void load_trim_preview_if_ready();
#endif
	void update_tab_indicators();
	void update_file_status();
	bool is_current_file_image() const;
	int64_t current_still_duration_ms() const;
	void update_media_type_ui();
	void update_audio_lufs_label();
	void update_effective_duration_label();
	sm_item_edit_validation_t update_live_validation();
	void restore_item_defaults();
	bool validate_and_collect();
	void update_overlay_fields();
	void refresh_overlay_template_combo(const std::string &select_id);
	void sync_overlay_mode_ui(bool preserve_editor_edits = false);
	void navigate_relative(int delta);
	void load_item_into_ui(const sm_playlist_item_t &next_item, bool has_prev, bool has_next);

	sm_playlist_item_t item_;
	sm_browser_settings_t source_browser_;
	std::vector<sm_overlay_template_def_t> overlay_registry_;
	sm_item_nav_cb_t on_navigate_;
	int64_t known_duration_ms_ = 0;
	uint64_t last_probe_rev_ = 0;
	QTimer *probe_poll_timer_ = nullptr;

	QTabWidget *tabs_ = nullptr;
	QLabel *header_thumb_label_ = nullptr;
	QLabel *file_status_label_ = nullptr;
	QLabel *file_meta_label_ = nullptr;
	QPushButton *open_folder_btn_ = nullptr;
	QLabel *validation_banner_ = nullptr;
	QPushButton *prev_item_btn_ = nullptr;
	QPushButton *next_item_btn_ = nullptr;
	QPushButton *save_btn_ = nullptr;

	QLineEdit *title_edit_ = nullptr;
	QLineEdit *file_edit_ = nullptr;
	QButtonGroup *scale_group_ = nullptr;
	QButtonGroup *end_group_ = nullptr;
	QComboBox *transition_combo_ = nullptr;
	QSpinBox *crossfade_spin_ = nullptr;
	QLabel *speed_row_label_ = nullptr;
	QWidget *speed_row_widget_ = nullptr;
	QSpinBox *speed_spin_ = nullptr;
	QLabel *still_row_label_ = nullptr;
	QWidget *still_row_widget_ = nullptr;
	QDoubleSpinBox *still_dur_spin_ = nullptr;
	QGroupBox *audio_group_ = nullptr;
	QDoubleSpinBox *audio_gain_spin_ = nullptr;
	QComboBox *audio_norm_combo_ = nullptr;
	QLabel *audio_lufs_status_lbl_ = nullptr;
	QSpinBox *audio_fade_out_spin_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QLineEdit *note_edit_ = nullptr;
	QCheckBox *loop_check_ = nullptr;

#if defined(SM_ENABLE_CUE_PREVIEW)
	std::unique_ptr<sm_trim_preview_panel_t> trim_preview_;
#endif
	QDoubleSpinBox *trim_in_spin_ = nullptr;
	QDoubleSpinBox *trim_out_spin_ = nullptr;
	QLabel *effective_dur_label_ = nullptr;
	QDoubleSpinBox *cue_remaining_spin_ = nullptr;
	QCheckBox *cue_overlay_check_ = nullptr;

	QComboBox *scene_combo_ = nullptr;
	QCheckBox *stop_stream_check_ = nullptr;
	sm_stop_stream_target_picker_t *stop_stream_picker_ = nullptr;
	QComboBox *ov_mode_combo_ = nullptr;
	QLabel *ov_inherit_hint_lbl_ = nullptr;
	QWidget *ov_tpl_picker_row_widget_ = nullptr;
	QComboBox *ov_tpl_combo_ = nullptr;
	QWidget *ov_cta_panel_ = nullptr;
	sm_template_data_editor_widget_t *ov_tpl_editor_ = nullptr;
	QPushButton *ov_adv_toggle_btn_ = nullptr;
	QWidget *ov_adv_container_ = nullptr;
	QWidget *ov_browser_panel_ = nullptr;
	QGroupBox *overlay_group_ = nullptr;
	QCheckBox *ov_visible_check_ = nullptr;
	QCheckBox *ov_local_check_ = nullptr;
	QLineEdit *ov_url_edit_ = nullptr;
	QLineEdit *ov_file_edit_ = nullptr;
	QPushButton *ov_open_html_btn_ = nullptr;
	QComboBox *ov_br_start_combo_ = nullptr;
	QCheckBox *ov_br_delay_inherit_check_ = nullptr;
	QDoubleSpinBox *ov_br_delay_spin_ = nullptr;
};

class sm_batch_edit_dialog_t : public QDialog {
public:
	explicit sm_batch_edit_dialog_t(int selected_count, QWidget *parent = nullptr);
	sm_batch_item_patch_t patch() const;

private:
	QCheckBox *chk_scale_ = nullptr;
	QComboBox *scale_combo_ = nullptr;
	QCheckBox *chk_end_ = nullptr;
	QComboBox *end_combo_ = nullptr;
	QCheckBox *chk_crossfade_ = nullptr;
	QSpinBox *crossfade_spin_ = nullptr;
	QCheckBox *chk_transition_ = nullptr;
	QComboBox *transition_combo_ = nullptr;
	QCheckBox *chk_speed_ = nullptr;
	QSpinBox *speed_spin_ = nullptr;
	QCheckBox *chk_target_scene_ = nullptr;
	QComboBox *target_scene_combo_ = nullptr;
	QCheckBox *chk_color_ = nullptr;
	QWidget *color_pills_widget_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QCheckBox *chk_note_ = nullptr;
	QLineEdit *note_edit_ = nullptr;
	QCheckBox *chk_played_ = nullptr;
	QComboBox *played_combo_ = nullptr;
};

bool confirm_duplicate_media_add(QWidget *parent, const std::vector<std::string> &paths,
				 const std::vector<sm_playlist_item_t> &playlist, const std::string &target_block_id,
				 sm_duplicate_policy_t policy, std::vector<std::string> &out_filtered_paths,
				 bool &out_allow_duplicates);
void show_duplicate_videos_notice(QWidget *parent, const sm_add_videos_result_t &res);

class sm_block_header_dialog_t : public QDialog {
public:
	sm_block_header_dialog_t(const sm_playlist_item_t &initial_item,
				 const std::vector<sm_playlist_item_t> &playlist,
				 std::function<void()> on_save_template = nullptr, QWidget *parent = nullptr);
	sm_playlist_item_t result_item() const;

private:
	sm_playlist_item_t item_;
	QLineEdit *title_edit_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QCheckBox *seq_check_ = nullptr;
	QComboBox *end_action_combo_ = nullptr;
	QLabel *end_screen_lbl_ = nullptr;
	QComboBox *end_screen_combo_ = nullptr;
	QLabel *end_scene_lbl_ = nullptr;
	QComboBox *end_scene_combo_ = nullptr;
	QLabel *end_target_lbl_ = nullptr;
	QComboBox *end_target_combo_ = nullptr;
	sm_stop_stream_target_picker_t *stop_stream_picker_ = nullptr;
};

class sm_source_profile_dialog_t : public QDialog {
public:
	sm_source_profile_dialog_t(const sm_source_profile_t &initial, std::function<void()> on_reload_browser,
				   int initial_tab = 0, QWidget *parent = nullptr);
	sm_source_profile_t result_profile() const;

private:
	sm_source_profile_t profile_;
	QLineEdit *name_edit_ = nullptr;
	QButtonGroup *role_group_ = nullptr;
	QLabel *role_desc_lbl_ = nullptr;
	QCheckBox *seq_check_ = nullptr;
	QCheckBox *loop_check_ = nullptr;
	QCheckBox *stop_playlist_end_check_ = nullptr;
	QLabel *stop_playlist_conflict_lbl_ = nullptr;
	sm_stop_stream_target_picker_t *stop_playlist_picker_ = nullptr;
	QCheckBox *isolate_check_ = nullptr;
	QComboBox *leave_combo_ = nullptr;
	QComboBox *dup_combo_ = nullptr;
	QButtonGroup *scale_group_ = nullptr;
	QButtonGroup *end_group_ = nullptr;
	QComboBox *trans_combo_ = nullptr;
	QSpinBox *xfade_spin_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QCheckBox *apply_existing_check_ = nullptr;

	QCheckBox *wf_enable_check_ = nullptr;
	QLineEdit *wf_path_edit_ = nullptr;
	QCheckBox *wf_images_check_ = nullptr;
	QCheckBox *wf_autoremove_check_ = nullptr;

	QGroupBox *br_group_ = nullptr;
	QButtonGroup *br_mode_group_ = nullptr;
	QWidget *br_tpl_panel_ = nullptr;
	QComboBox *br_tpl_combo_ = nullptr;
	sm_template_data_editor_widget_t *br_tpl_editor_ = nullptr;
	QWidget *br_browser_panel_ = nullptr;
	std::vector<sm_overlay_template_def_t> br_registry_;
	QCheckBox *br_visible_check_ = nullptr;
	QCheckBox *br_local_check_ = nullptr;
	QLineEdit *br_url_edit_ = nullptr;
	QLineEdit *br_file_edit_ = nullptr;
	QComboBox *br_br_start_combo_ = nullptr;
	QDoubleSpinBox *br_br_delay_spin_ = nullptr;
	QCheckBox *br_auto_res_check_ = nullptr;
	QSpinBox *br_width_spin_ = nullptr;
	QSpinBox *br_height_spin_ = nullptr;
	QSpinBox *br_fps_spin_ = nullptr;
	QCheckBox *br_transparent_check_ = nullptr;
	QCheckBox *br_audio_check_ = nullptr;
};

class sm_block_templates_dialog_t : public QDialog {
public:
	explicit sm_block_templates_dialog_t(std::function<void(const sm_block_template_t &)> on_insert,
					     QWidget *parent = nullptr);

private:
	void move_template_item(int dir);
	void remove_template_item();
	void update_preview(int row, int select_item = 0);
	void reload_list(int select_row = 0);

	std::function<void(const sm_block_template_t &)> on_insert_;
	QListWidget *list_ = nullptr;
	QGroupBox *preview_group_ = nullptr;
	QListWidget *preview_list_ = nullptr;
	QPushButton *item_up_btn_ = nullptr;
	QPushButton *item_down_btn_ = nullptr;
	QPushButton *item_del_btn_ = nullptr;
	QLabel *empty_lbl_ = nullptr;
	QPushButton *insert_btn_ = nullptr;
	QPushButton *duplicate_btn_ = nullptr;
	QPushButton *rename_btn_ = nullptr;
	QPushButton *delete_btn_ = nullptr;
};

class sm_create_source_dialog_t : public QDialog {
public:
	explicit sm_create_source_dialog_t(const QString &default_scene, bool show_pin_check, QWidget *parent = nullptr);

	std::string source_name() const;
	std::string scene_name() const;
	sm_source_role_t role() const;
	bool pin_as_tab() const;

private:
	QLineEdit *name_edit_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QButtonGroup *role_group_ = nullptr;
	QLabel *role_desc_lbl_ = nullptr;
	QCheckBox *pin_check_ = nullptr;
};

class sm_global_settings_dialog_t : public QDialog {
public:
	explicit sm_global_settings_dialog_t(bool preview_hook_active, QWidget *parent = nullptr);

private:
	void refresh_tabs_list_widget(int select_row = 0);
	void apply_appearance_to_checks(const sm_dock_appearance_t &a);
	void load_config_into_ui(const sm_global_config_t &cfg);

	std::vector<sm_dock_tab_t> working_tabs_;
	QGroupBox *tabs_mgr_group_ = nullptr;
	QListWidget *tabs_list_ = nullptr;
	QPushButton *tab_ren_btn_ = nullptr;
	QPushButton *tab_up_btn_ = nullptr;
	QPushButton *tab_down_btn_ = nullptr;
	QPushButton *tab_del_btn_ = nullptr;

	QComboBox *dock_mode_combo_ = nullptr;
	QCheckBox *dock_tabs_auto_check_ = nullptr;
	QComboBox *mode_combo_ = nullptr;
	QComboBox *preview_action_combo_ = nullptr;
	QCheckBox *prefer_sm_check_ = nullptr;
	QComboBox *hotkey_action_combo_ = nullptr;
	QCheckBox *dock_shortcuts_check_ = nullptr;
	QCheckBox *confirm_destructive_check_ = nullptr;
	QCheckBox *stop_on_leave_check_ = nullptr;
	QCheckBox *preload_next_check_ = nullptr;
	QCheckBox *safety_strict_check_ = nullptr;
	sm_stop_stream_target_picker_t *stop_stream_picker_ = nullptr;
	QLabel *stop_stream_live_lbl_ = nullptr;
	QSpinBox *countdown_warn_spin_ = nullptr;
	QSpinBox *countdown_crit_spin_ = nullptr;
	QCheckBox *anti_pop_check_ = nullptr;
	QSpinBox *anti_pop_spin_ = nullptr;
	QCheckBox *forward_browser_audio_check_ = nullptr;
	QCheckBox *audio_norm_check_ = nullptr;
	QComboBox *audio_target_lufs_combo_ = nullptr;
	QDoubleSpinBox *audio_max_gain_spin_ = nullptr;
	QSpinBox *audio_fade_out_spin_ = nullptr;

	QComboBox *density_combo_ = nullptr;
	QCheckBox *chk_show_player_ = nullptr;
	QCheckBox *chk_show_send_pgm_ = nullptr;
	QCheckBox *chk_show_overlay_ = nullptr;
	QCheckBox *chk_show_vu_ = nullptr;
	QCheckBox *chk_show_countdown_ = nullptr;
	QCheckBox *chk_show_list_modes_ = nullptr;
	QCheckBox *chk_show_search_ = nullptr;
	QCheckBox *chk_show_io_ = nullptr;
	QCheckBox *chk_show_row_index_ = nullptr;
	QCheckBox *chk_show_row_pgm_ = nullptr;
	QCheckBox *chk_show_row_meta_ = nullptr;
	QCheckBox *chk_show_row_duration_ = nullptr;
	QCheckBox *chk_show_rundown_footer_ = nullptr;
	QCheckBox *chk_show_played_state_ = nullptr;
	QCheckBox *chk_show_color_tags_ = nullptr;
	QCheckBox *chk_show_next_indicator_ = nullptr;
	QCheckBox *chk_expand_thumb_ = nullptr;
	QCheckBox *chk_expand_full_title_ = nullptr;
	QCheckBox *chk_expand_tech_ = nullptr;
	QCheckBox *chk_expand_timing_ = nullptr;
	QCheckBox *chk_expand_auto_ = nullptr;
	QCheckBox *chk_expand_note_ = nullptr;
	QCheckBox *chk_expand_filename_ = nullptr;
	QCheckBox *chk_expand_queue_ = nullptr;
	QCheckBox *chk_expand_hide_meta_ = nullptr;
	QCheckBox *chk_expand_overlay_controls_ = nullptr;
#if defined(SM_ENABLE_CUE_PREVIEW)
	QCheckBox *chk_show_cue_preview_ = nullptr;
#endif
};

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
