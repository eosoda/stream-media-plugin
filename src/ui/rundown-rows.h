/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "settings/settings.h"

#include <QFrame>
#include <QPoint>
#include <QString>

#include <functional>
#include <string>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

class QContextMenuEvent;
class QEnterEvent;
class QEvent;
class QLabel;
class QMouseEvent;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QWidget;

namespace sm {

class sm_elided_label_t;

enum class sm_drop_insert_pos_t : int {
	None = 0,
	Above = 1,
	Below = 2,
};

class sm_rundown_entry_widget_t : public QFrame {
public:
	using QFrame::QFrame;
	virtual const std::string &item_id() const = 0;
	virtual bool is_header() const = 0;
	virtual void set_selected(bool selected) = 0;
	virtual void set_expanded(bool expanded) = 0;
	virtual void set_drop_insert_pos(sm_drop_insert_pos_t pos) = 0;
	virtual void refresh_theme() = 0;
};

struct sm_row_overlay_callbacks_t {
	const sm_overlay_template_def_t *resolved_template = nullptr;
	bool is_active_item = false;
	std::function<void()> on_edit_gc;
	std::function<void(const std::string &slot_key, const std::string &entry_id)> on_click_entry;
	std::function<void(bool enabled)> on_toggle_links;
	std::function<void()> on_clear_overlay;
	std::function<void(bool show)> on_toggle_overlay_visible;
};

class sm_playlist_row_widget_t : public sm_rundown_entry_widget_t {
public:
	sm_playlist_row_widget_t(const sm_playlist_item_t &item, int row_number, sm_occurrence_info_t occ_info,
				 bool inside_block, sm_item_color_t block_color, bool want_thumbs,
				 sm_row_tally_state_t tally_state, bool is_playing, bool is_next, bool is_queued_next,
				 bool is_selected, bool is_expanded, const sm_dock_appearance_t &appear,
				 const sm_media_probe_result_t &probe,
				 std::function<void(Qt::KeyboardModifiers)> on_select,
				 std::function<void()> on_double_click, std::function<void()> on_play_program,
				 std::function<void()> on_cue_preview, std::function<void()> on_rename,
				 std::function<void()> on_edit, std::function<void()> on_relocate,
				 std::function<void()> on_remove, std::function<void(const QPoint &)> on_context_menu,
				 const sm_row_overlay_callbacks_t &overlay_cbs = {}, QWidget *parent = nullptr);

	const std::string &item_id() const override { return item_id_; }
	bool is_header() const override { return false; }

	void apply_incremental_update(const sm_playlist_item_t &item, int row_number, sm_occurrence_info_t occ_info,
				      sm_row_tally_state_t tally_state, bool is_playing, bool is_next,
				      bool is_queued_next, bool is_selected, bool is_expanded,
				      const sm_media_probe_result_t &probe);
	void set_live_state(sm_row_tally_state_t tally_state, bool is_playing, bool is_next, int permille,
			    const QString &accent_color);
	void set_selected(bool selected) override;
	void set_expanded(bool expanded) override;
	void set_drop_insert_pos(sm_drop_insert_pos_t pos) override;
	void refresh_theme() override;
	void set_progress_permille(int permille, const QString &accent_color);

protected:
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;

private:
	void update_drawer_style();
	void update_expanded_visuals();
	void update_expanded_details(const sm_playlist_item_t &item, sm_occurrence_info_t occ_info,
				     bool is_queued_next, const sm_media_probe_result_t &probe);
	void rebuild_overlay_controls(const sm_playlist_item_t &item);
	void update_tally_visuals();
	void apply_frame_style();
	void update_secondary_icons();

	std::string item_id_;
	QString base_title_;
	sm_dock_appearance_t appear_;
	bool item_played_ = false;
	bool show_played_state_ = false;
	bool show_next_indicator_ = true;
	bool show_row_duration_ = true;
	bool compact_density_ = false;
	bool inside_block_ = false;
	bool want_thumbs_ = false;
	bool has_cue_preview_ = false;
	sm_row_tally_state_t tally_state_ = sm_row_tally_state_t::SM_ROW_TALLY_IDLE;
	bool is_playing_ = false;
	bool is_next_ = false;
	bool is_queued_next_ = false;
	bool is_selected_ = false;
	bool is_expanded_ = false;
	sm_drop_insert_pos_t drop_insert_pos_ = sm_drop_insert_pos_t::None;
	bool file_missing_ = false;
	bool thumb_loaded_ = false;
	bool drag_armed_ = false;
	bool did_drag_ = false;
	sm_item_color_t color_tag_ = sm_item_color_t::SM_COLOR_NONE;
	sm_item_color_t block_color_ = sm_item_color_t::SM_COLOR_NONE;
	QLabel *idx_lbl_ = nullptr;
	QLabel *played_chk_lbl_ = nullptr;
	sm_elided_label_t *title_label_ = nullptr;
	QLabel *occ_chip_ = nullptr;
	QLabel *next_chip_ = nullptr;
	QLabel *dur_lbl_ = nullptr;
	QWidget *meta_row_widget_ = nullptr;
	QLabel *note_chip_ = nullptr;
	QLabel *base_meta_lbl_ = nullptr;
	QWidget *details_section_ = nullptr;
	QPushButton *expand_thumb_btn_ = nullptr;
	QWidget *details_col_widget_ = nullptr;
	QLabel *detail_tech_lbl_ = nullptr;
	QLabel *detail_timing_lbl_ = nullptr;
	QLabel *detail_auto_lbl_ = nullptr;
	sm_elided_label_t *detail_file_lbl_ = nullptr;
	QLabel *detail_note_lbl_ = nullptr;
	QLabel *detail_queue_lbl_ = nullptr;
	QPushButton *pgm_btn_ = nullptr;
	QPushButton *cue_btn_ = nullptr;
	QPushButton *ovl_toggle_btn_ = nullptr;
	QPushButton *cfg_btn_ = nullptr;
	QPushButton *del_btn_ = nullptr;
	QWidget *overlay_controls_section_ = nullptr;
	bool overlay_is_active_item_ = false;
	sm_overlay_template_def_t resolved_tpl_def_;
	bool has_resolved_tpl_def_ = false;
	std::function<void()> on_edit_gc_;
	std::function<void(const std::string &, const std::string &)> on_click_tpl_entry_;
	std::function<void(bool)> on_toggle_tpl_links_;
	std::function<void()> on_clear_tpl_overlay_;
	std::function<void(bool)> on_toggle_tpl_overlay_visible_;
	QWidget *actions_drawer_ = nullptr;
	QProgressBar *row_progress_bar_ = nullptr;
	QString last_progress_color_;
	QPoint drag_start_pos_;
	std::function<void(Qt::KeyboardModifiers)> on_select_;
	std::function<void()> on_double_click_;
	std::function<void(const QPoint &)> on_context_menu_;
};

class sm_header_row_widget_t : public sm_rundown_entry_widget_t {
public:
	sm_header_row_widget_t(const sm_playlist_item_t &item, int64_t block_duration_ms, int block_item_count,
			       int block_active_pos, bool is_selected, bool is_expanded, bool is_active_block,
			       bool has_playable_items, const sm_dock_appearance_t &appear,
			       std::function<void()> on_toggle_collapse, std::function<void()> on_toggle_expand,
			       std::function<void()> on_play_block, std::function<void()> on_play_block_program,
			       std::function<void()> on_add_to_block, std::function<void()> on_edit,
			       std::function<void()> on_remove, std::function<void(const QPoint &)> on_context_menu,
			       QWidget *parent = nullptr);

	const std::string &item_id() const override { return item_id_; }
	bool is_header() const override { return true; }

	void apply_incremental_update(const sm_playlist_item_t &item, int64_t block_duration_ms, int block_item_count,
				      int block_active_pos, bool is_selected, bool is_expanded, bool is_active_block,
				      bool has_playable_items);
	void set_selected(bool selected) override;
	void set_expanded(bool expanded) override;
	void set_drop_insert_pos(sm_drop_insert_pos_t pos) override;
	void refresh_theme() override;

protected:
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;

private:
	void update_end_badge(const sm_playlist_item_t &item);
	void update_duration_label(int64_t block_duration_ms, int block_item_count, int block_active_pos,
				   bool is_active_block);
	void apply_frame_style();
	void update_drawer_style();
	void update_icons();

	std::string item_id_;
	bool collapsed_ = false;
	bool is_selected_ = false;
	bool is_expanded_ = false;
	bool is_active_block_ = false;
	bool compact_density_ = false;
	sm_drop_insert_pos_t drop_insert_pos_ = sm_drop_insert_pos_t::None;
	bool drag_armed_ = false;
	bool did_drag_ = false;
	int64_t last_block_duration_ms_ = 0;
	int last_block_item_count_ = 0;
	int last_block_active_pos_ = 0;
	sm_item_color_t color_tag_ = sm_item_color_t::SM_COLOR_NONE;
	QPushButton *chevron_btn_ = nullptr;
	QPushButton *play_btn_ = nullptr;
	QPushButton *pgm_btn_ = nullptr;
	sm_elided_label_t *title_lbl_ = nullptr;
	QLabel *end_badge_lbl_ = nullptr;
	QLabel *dur_lbl_ = nullptr;
	QPushButton *add_btn_ = nullptr;
	QPushButton *edit_btn_ = nullptr;
	QPushButton *del_btn_ = nullptr;
	QWidget *actions_drawer_ = nullptr;
	QPoint drag_start_pos_;
	std::function<void()> on_toggle_expand_;
	std::function<void(const QPoint &)> on_context_menu_;
};

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
