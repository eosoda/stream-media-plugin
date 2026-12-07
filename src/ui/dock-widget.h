/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"
#include "stream-media.h"
#include "ui/undo-stack.h"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QObject;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace sm {

class sm_clickable_label_t;
class sm_click_slider_t;
class sm_cue_preview_panel_t;
class sm_dock_tab_chip_t;
class sm_elided_label_t;
class sm_rundown_entry_widget_t;
class sm_tab_scroll_area_t;
class sm_watch_folder_monitor_t;

class sm_drop_dock_widget_t : public QWidget {
public:
	explicit sm_drop_dock_widget_t(bool preview_hook_active, QWidget *parent = nullptr);
	~sm_drop_dock_widget_t() override;

	void shutdown_preview();
	void sync_mode_from_config();
	void apply_appearance_from_config();
	void update_hook_status(bool active);
	void request_refresh();
	void refresh_scene_playlist();
	void refresh_theme();

protected:
	void resizeEvent(QResizeEvent *event) override;
	void changeEvent(QEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dragLeaveEvent(QDragLeaveEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;

private:
	struct sm_modal_guard_t {
		sm_drop_dock_widget_t *dock = nullptr;
		explicit sm_modal_guard_t(sm_drop_dock_widget_t *d) : dock(d)
		{
			if (dock)
				++dock->modal_depth_;
		}
		~sm_modal_guard_t()
		{
			if (dock) {
				dock->modal_depth_ = std::max(0, dock->modal_depth_ - 1);
				if (dock->modal_depth_ == 0 && dock->deferred_refresh_pending_)
					dock->request_refresh();
			}
		}
		sm_modal_guard_t(const sm_modal_guard_t &) = delete;
		sm_modal_guard_t &operator=(const sm_modal_guard_t &) = delete;
	};

	sm_dock_target_t current_target() const { return sm_dock_target_t{selected_scene_name_, selected_source_uuid_}; }
	bool any_filter_active_now() const;
	void clear_all_filters();
	void push_undo_snapshot(const sm_scene_dock_snapshot_t &before, const QString &toast_msg);
	void show_toast(const QString &msg, bool show_undo, int timeout_ms = 6000);
	void hide_toast();
	void perform_undo();

	void play_or_toggle_item(std::string id);
	bool find_playlist_item(const std::string &id, sm_playlist_item_t &out) const;
#if defined(SM_ENABLE_CUE_PREVIEW)
	void cue_preview_item_by_id(std::string id);
#endif
	void relocate_item_by_id(std::string id);
	void confirm_and_remove_item_by_id(std::string id);
	void open_row_context_menu_by_id(std::string id, const QPoint &global_pos);
	void switch_active_block_tab_if_scoped(const std::string &new_block_id, const std::string &new_block_title);
	QString format_source_profile_tooltip(const sm_scene_dock_snapshot_t &snap) const;
	void prompt_and_insert_header(int insert_index = -1, const std::vector<std::string> &move_ids_after = {});
	void edit_header_by_id(std::string id);
	void open_header_context_menu(std::string id, const QPoint &global_pos);
	void update_color_filter_btn_visual();
	void open_color_filter_menu();
	void relocate_item(std::string id, std::string cur_path);
	void add_media_files_with_policy(const std::vector<std::string> &paths,
					 const std::string &override_block_id = "");
	void prompt_and_add_videos(const std::string &target_block_id = "");
	void persist_target_selection();
	void sync_target_selectors();
	bool is_item_selected(const std::string &id) const;
	void select_single_item(const std::string &id);
	void handle_row_click(const std::string &id, Qt::KeyboardModifiers mods);
	void toggle_expanded_item(const std::string &id);
	void collapse_expanded_item();
	void select_all_visible_playable();
	void navigate_selection_vertical(int dir, bool extend_shift);
	void update_row_selection_visuals();
	void update_batch_bar();
	void update_rundown_footer(const sm_scene_dock_snapshot_t &snap);
	void open_batch_editor();
	void confirm_and_remove_selected_items();
	void confirm_and_clear_playlist();
	void move_item_with_undo(const std::string &item_id, int direction);
	void reorder_item_with_undo(const std::string &item_id, int target_index);
	void move_items_to_block_with_undo(const std::vector<std::string> &item_ids, const std::string &target_block_id);
	void open_list_empty_context_menu(const QPoint &global_pos);
	void open_row_context_menu(sm_playlist_item_t item, const QPoint &global_pos);
	void clear_drop_highlights();
	void update_drop_highlight(const QPoint &dock_pos);
	void highlight_block_header(const std::string &header_id);
	void update_external_drop_overlay(bool show, const QString &text = QString());
	std::string resolve_drop_target_block_id(const QPoint &dock_pos,
						 std::string *out_highlight_header_id = nullptr,
						 std::string *out_highlight_block_title = nullptr) const;
	void maybe_auto_scroll_to_active_item(const std::string &active_id);
	void toggle_compact_timer_mode();
	void update_time_label_visibility();
	void open_quick_dock_mode_menu(QPushButton *anchor);
	QString resolve_tally_accent(const sm_scene_dock_snapshot_t &snap) const;
	void apply_countdown_style(int tier);
	void apply_static_theme_styles();
	void update_stop_stream_end_btn_visual();
	void open_list_overflow_menu(QPushButton *anchor);
	bool confirm_destructive_action(const QString &title, const QString &message);
	void confirm_and_remove_item(std::string id, std::string item_title);
	void confirm_and_remove_block_by_id(const std::string &block_id);
	void open_web_remote_panel();
	void open_watch_folder_dialog();
	void configure_watch_monitor_for_snapshot(const std::string &scene_name, const sm_scene_dock_snapshot_t &snap);
	void sync_all_background_watch_folders();
	void sync_watch_folder_monitor(const sm_scene_dock_snapshot_t &snap);
	void open_global_settings();
	static bool find_adjacent_playable_info(const std::vector<sm_playlist_item_t> &playlist,
						const std::string &current_id, int delta,
						sm_playlist_item_t *out_target, bool *out_has_prev, bool *out_has_next);
	void open_item_editor(sm_playlist_item_t item, int initial_tab = 0);
	void open_item_editor_by_id(std::string id, int initial_tab = 0);
	void open_overlay_templates_dialog();
	void open_quick_source_overlay_menu(QPushButton *anchor);
	QString resolve_tally_accent_from_flags(bool in_program, bool in_preview, sm_playback_state_t state) const;
	void update_player_from_poll(const sm_playback_poll_t &poll);
	void update_player_from_snapshot(const sm_scene_dock_snapshot_t &snap);
	void poll_playback_ui();
	bool is_on_pinned_tab() const;
	void sync_tab_bar_and_mode_visibility();
	void update_tab_scroll_buttons();
	void refresh_tab_tallies();
	void select_dock_tab(const std::string &tab_id);
	void pin_tab_for_target(const std::string &label, const std::string &scene_name,
				const std::string &source_uuid, const std::string &block_id, bool switch_to_tabs_mode,
				sm_item_color_t color_tag = sm_item_color_t::SM_COLOR_NONE);
	void prompt_and_create_playlist_tab();
	void pin_all_existing_sources_as_tabs();
	void open_add_tab_menu(QPushButton *anchor);
	void open_tab_context_menu(const std::string &tab_id, const QPoint &global_pos);
	void rename_pinned_tab(const std::string &tab_id);
	void set_pinned_tab_color(const std::string &tab_id, sm_item_color_t color);
	void reorder_pinned_tab(const std::string &dragged_id, const std::string &target_id, bool insert_after);
	void close_pinned_tab(const std::string &tab_id);
	void reconnect_pinned_tab(const std::string &tab_id);
	void open_create_source_dialog();
	void open_source_profile_dialog(int initial_tab = 0);
	void open_add_dropdown_menu(QPushButton *anchor);
	void rename_occurrence_by_id(const std::string &id);
	void save_block_as_template(const std::string &block_id);
	void open_block_templates_dialog();

	QVBoxLayout *root_layout_ = nullptr;
	QWidget *tab_bar_widget_ = nullptr;
	sm_tab_scroll_area_t *tab_scroll_ = nullptr;
	QPushButton *tab_scroll_left_btn_ = nullptr;
	QPushButton *tab_scroll_right_btn_ = nullptr;
	QWidget *tab_strip_container_ = nullptr;
	QHBoxLayout *tab_strip_layout_ = nullptr;
	QPushButton *add_tab_btn_ = nullptr;
	QPushButton *tab_source_cfg_btn_ = nullptr;
	QPushButton *tab_mode_btn_ = nullptr;
	QPushButton *tab_settings_btn_ = nullptr;
	QWidget *scene_row_widget_ = nullptr;
	QPushButton *src_cfg_btn_ = nullptr;
	QPushButton *scene_mode_btn_ = nullptr;
	QPushButton *scene_settings_btn_ = nullptr;
	QPointer<QPushButton> auto_tab_btn_;
	std::vector<std::pair<std::string, QPointer<sm_dock_tab_chip_t>>> tab_buttons_;
	std::string active_tab_id_;
	std::string active_tab_block_id_;
	std::string last_tab_bar_key_;
	int tab_tally_poll_counter_ = 0;
	QVBoxLayout *controls_root_ = nullptr;
	QVBoxLayout *player_layout_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QComboBox *source_combo_ = nullptr;
	QWidget *deck_controls_widget_ = nullptr;
	QFrame *player_card_ = nullptr;
#if defined(SM_ENABLE_CUE_PREVIEW)
	std::unique_ptr<sm_cue_preview_panel_t> cue_preview_;
#endif
	QPushButton *muted_badge_btn_ = nullptr;
	QPushButton *send_program_btn_ = nullptr;
	QPushButton *idle_play_btn_ = nullptr;
	QWidget *player_active_row_widget_ = nullptr;
	QWidget *next_up_row_widget_ = nullptr;
	QLabel *next_prefix_lbl_ = nullptr;
	sm_elided_label_t *next_up_label_ = nullptr;
	QLabel *block_rem_label_ = nullptr;
	QPushButton *next_clear_btn_ = nullptr;
	QWidget *overlay_row_widget_ = nullptr;
	QPushButton *overlay_menu_btn_ = nullptr;
	QPushButton *overlay_reload_btn_ = nullptr;
	QPushButton *add_btn_ = nullptr;
	QPushButton *add_menu_btn_ = nullptr;
	QPushButton *prev_btn_ = nullptr;
	QPushButton *stop_btn_ = nullptr;
	QPushButton *restart_btn_ = nullptr;
	QPushButton *next_btn_ = nullptr;
	QPushButton *more_btn_ = nullptr;
	QWidget *toolbar_spacer_ = nullptr;
	QLineEdit *search_edit_ = nullptr;
	QLabel *filter_count_lbl_ = nullptr;
	QPushButton *unplayed_filter_btn_ = nullptr;
	QPushButton *color_filter_btn_ = nullptr;
	bool filter_unplayed_only_ = false;
	bool filter_color_active_ = false;
	sm_item_color_t filter_color_ = sm_item_color_t::SM_COLOR_NONE;
	sm_elided_label_t *now_playing_label_ = nullptr;
	sm_click_slider_t *progress_slider_ = nullptr;
	sm_clickable_label_t *time_label_ = nullptr;
	sm_clickable_label_t *countdown_label_ = nullptr;
	bool compact_timer_mode_ = false;
	bool last_player_active_state_ = false;
	QString last_elapsed_total_text_;
	QPushButton *play_pause_btn_ = nullptr;
	QPushButton *overlay_vis_btn_ = nullptr;
	QProgressBar *vu_meter_ = nullptr;
	int displayed_vu_ = 0;
	int last_tally_key_ = -1;
	int last_countdown_tier_ = -1;

	QPushButton *sequential_btn_ = nullptr;
	QPushButton *playlist_loop_btn_ = nullptr;
	QPushButton *stop_stream_end_btn_ = nullptr;
	bool last_stop_stream_on_playlist_end_ = false;
	bool last_playlist_loop_ = false;
	sm_stop_stream_target_t last_playlist_stop_target_;
	int stream_status_poll_counter_ = 0;
	QFrame *batch_bar_widget_ = nullptr;
	QLabel *batch_count_label_ = nullptr;
	QPushButton *batch_edit_btn_ = nullptr;
	bool has_copied_gc_ = false;
	sm_item_overlay_mode_t copied_gc_mode_ = sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
	std::string copied_gc_template_id_;
	sm_template_data_t copied_gc_data_;
	QPushButton *batch_del_btn_ = nullptr;
	QPushButton *batch_clr_btn_ = nullptr;
	QScrollArea *list_scroll_ = nullptr;
	QWidget *list_container_ = nullptr;
	QVBoxLayout *list_layout_ = nullptr;
	QLabel *drop_overlay_lbl_ = nullptr;
	QFrame *toast_bar_ = nullptr;
	sm_elided_label_t *toast_msg_lbl_ = nullptr;
	QPushButton *toast_undo_btn_ = nullptr;
	QPushButton *toast_close_btn_ = nullptr;
	QTimer *toast_timer_ = nullptr;
	QLabel *rundown_footer_label_ = nullptr;
	QPushButton *watch_badge_btn_ = nullptr;
	std::unordered_map<std::string, std::unique_ptr<sm_watch_folder_monitor_t>> watch_monitors_;
	std::unordered_map<std::string, std::string> watch_config_keys_;
	int watch_bg_poll_counter_ = 0;
	bool last_narrow_dock_ = false;
	bool shutting_down_ = false;
	QTimer *poll_timer_ = nullptr;

	sm_undo_stack_t undo_stack_;
	std::vector<QPointer<sm_rundown_entry_widget_t>> row_widgets_;
	std::string last_structure_key_;
	std::string selected_scene_name_;
	std::string selected_source_uuid_;
	std::string selected_item_id_;
	std::unordered_set<std::string> selected_item_ids_;
	std::string last_clicked_item_id_;
	std::string expanded_item_id_;
	uint64_t last_probe_revision_ = 0;
	uint64_t last_playlist_revision_ = 0;
	int64_t cached_block_following_ms_ = 0;
	bool cached_in_active_block_ = false;
	std::string last_active_item_id_;
	std::string last_scrolled_active_id_;
	std::string last_queued_next_item_id_;
	std::string last_resolved_next_item_id_;
	bool last_has_configured_overlay_ = false;
	std::string last_scene_name_;
	std::string last_source_uuid_;
	size_t cached_playlist_size_ = 0;
	int64_t cached_duration_ms_ = 0;
	int modal_depth_ = 0;
	bool deferred_refresh_pending_ = false;
	bool refresh_queued_ = false;
	bool preview_hook_active_ = false;
	bool seeking_ = false;
	bool syncing_ui_ = false;
};

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
