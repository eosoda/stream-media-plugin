/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "overlay/overlay-template.h"

#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QWidget>

class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace sm {

struct sm_overlay_source_snapshot_t;

// Dedicated standalone dialog to edit a StreamMedia Overlay source (template, GC entries, links, options, audio)
// completely independently of any media playlist item.
bool sm_open_overlay_source_editor_dialog(const std::string &overlay_uuid, QWidget *parent = nullptr);

// Prompt to create a new StreamMedia Overlay source in the active editable scene.
std::string sm_prompt_create_overlay_source_dialog(QWidget *parent = nullptr);

enum class sm_overlay_dock_filter_t : int {
	All = 0,
	Global = 1,
	Scene = 2,
	Live = 3,
};

// Dedicated OBS Dock ("SM Overlays") for multi-overlay organization, live operation & quick editing
// independently of media playback.
class sm_overlay_dock_widget_t : public QWidget {
public:
	explicit sm_overlay_dock_widget_t(QWidget *parent = nullptr);
	~sm_overlay_dock_widget_t() override;

	void request_refresh();
	void refresh_theme();
	void shutdown_ui();

private:
	struct sm_live_timer_label_t {
		QLabel *label = nullptr;
		sm_timer_state_t state;
	};

	void set_filter_mode(sm_overlay_dock_filter_t mode);
	void rebuild_cards();
	void poll_tick();
	void update_header_controls(int total_count, int live_count, bool all_collapsed);
	QWidget *build_card_widget(const sm_overlay_source_snapshot_t &s,
				   const std::vector<sm_overlay_template_def_t> &templates,
				   const std::vector<std::string> &visible_ordered_uuids,
				   bool is_pinned, bool is_collapsed);
	void open_card_menu(const sm_overlay_source_snapshot_t &s,
			    const std::vector<std::string> &visible_ordered_uuids,
			    bool is_pinned, const QPoint &global_pos);
	void add_entry_to_slot(const std::string &uuid, const std::string &slot_key);
	void open_chip_menu(const std::string &uuid, const std::string &slot_key,
			    const std::string &entry_id, bool is_live_on, const QPoint &global_pos);

	sm_overlay_dock_filter_t filter_mode_ = sm_overlay_dock_filter_t::All;
	std::string search_text_;
	bool all_collapsed_state_ = false;
	bool shutting_down_ = false;
	int modal_depth_ = 0;
	int last_live_count_ = -1;
	std::string last_render_sig_;
	std::vector<sm_live_timer_label_t> live_timers_;

	QPushButton *scope_scene_btn_ = nullptr;
	QPushButton *scope_global_btn_ = nullptr;
	QPushButton *scope_all_btn_ = nullptr;
	QPushButton *scope_live_btn_ = nullptr;
	QPushButton *new_overlay_btn_ = nullptr;
	QPushButton *templates_btn_ = nullptr;
	QPushButton *studio_btn_ = nullptr;
	QPushButton *collapse_all_btn_ = nullptr;
	QLineEdit *search_edit_ = nullptr;

	QFrame *live_bar_ = nullptr;
	QLabel *live_bar_lbl_ = nullptr;
	QPushButton *hide_all_btn_ = nullptr;

	QScrollArea *scroll_area_ = nullptr;
	QWidget *cards_host_ = nullptr;
	QVBoxLayout *cards_layout_ = nullptr;
	QLabel *empty_lbl_ = nullptr;
	QTimer *poll_timer_ = nullptr;
};

} // namespace sm

#endif
